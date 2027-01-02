/* Retained widget lifecycle, tree management, measure/place, dispatch, and CSS transitions. */

#include "ui_internal.h"
#include "wui_tk/anim.h"
#include "wui_tk/color.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static _Atomic uint_fast64_t g_next_accessibility_id = 1u;
static _Thread_local unsigned g_widget_storage_depth;
static _Thread_local wui_tk_widget *g_widget_storage_retired;
static _Thread_local struct wui_tk_retired_storage *g_retired_storage;
static _Thread_local wui_tk_widget_watch *g_widget_watch;

void wui_tk_widget_watch_push(wui_tk_widget_watch *watch, const wui_tk_widget *widget) {
    watch->widget = widget;
    watch->previous = g_widget_watch;
    g_widget_watch = watch;
}

void wui_tk_widget_watch_pop(wui_tk_widget_watch *watch) {
    g_widget_watch = watch->previous;
}

void wui_tk_widget_storage_retire(wui_tk_retired_storage *storage) {
    if (!storage || !storage->release) {
        return;
    }
    if (!g_widget_storage_depth) {
        storage->release(storage);
        return;
    }
    storage->next = g_retired_storage;
    g_retired_storage = storage;
}

void wui_tk_widget_storage_enter(void) {
    g_widget_storage_depth++;
}

void wui_tk_widget_storage_leave(void) {
    if (g_widget_storage_depth > 1u) {
        g_widget_storage_depth--;
        return;
    }
    /* Releasing a view can destroy menu widgets and reenter this function. */
    while (g_retired_storage) {
        struct wui_tk_retired_storage *storage = g_retired_storage;
        g_retired_storage = storage->next;
        storage->release(storage);
    }
    while (g_widget_storage_retired) {
        wui_tk_widget *widget = g_widget_storage_retired;
        g_widget_storage_retired = widget->impl.destroy_observer_userdata;
        free(widget);
    }
    g_widget_storage_depth = 0u;
}

bool wui_tk_widget_finish_new(wui_tk_widget *widget, wui_tk_widget *parent, bool initialized) {
    widget->impl.owns_storage = true;
    if (initialized && (!parent || wui_tk_widget_add_child(parent, widget))) {
        return true;
    }
    wui_tk_widget_destroy(widget);
    return false;
}

#define WUI_TK_LEAF_MEASURE_SETS 512u
#define WUI_TK_LEAF_MEASURE_WAYS 4u

typedef struct widget_measure_slot {
    const wui_tk_widget *widget;
    const wui_tk_surface *surface;
    const wui_tk_font_session *fonts;
    uint64_t a11y_id;
    uint64_t surf_gen;
    uint64_t surf_style_gen;
    uint64_t widget_style_gen;
    uint64_t font_epoch;
    wui_tk_constraints constraints;
    wui_tk_vec2i measured;
    float metrics_scale;
    float metrics_body;
} widget_measure_slot;

static widget_measure_slot g_leaf_measure_cache[WUI_TK_LEAF_MEASURE_SETS][WUI_TK_LEAF_MEASURE_WAYS];
static uint8_t g_leaf_measure_lru[WUI_TK_LEAF_MEASURE_SETS];

static inline uint8_t leaf_plru4_touch(uint8_t bits, uint32_t way) {
    static const uint8_t clear_mask[4] = { 0x00u, 0x02u, 0x01u, 0x05u };
    static const uint8_t set_mask[4]   = { 0x03u, 0x01u, 0x04u, 0x00u };
    return (uint8_t)((bits & (uint8_t)~clear_mask[way]) | set_mask[way]);
}

static inline uint32_t leaf_plru4_victim(uint8_t bits) {
    if ((bits & 1u) == 0u) {
        return (bits & 2u) != 0u ? 1u : 0u;
    }
    return (bits & 4u) != 0u ? 3u : 2u;
}

static inline uint32_t leaf_measure_set(const wui_tk_widget *widget) {
    uint64_t k = (uint64_t)(uintptr_t)widget;
    k ^= k >> 33;
    k *= UINT64_C(0xFF51AFD7ED558CCD);
    k ^= k >> 33;
    return (uint32_t)(k & (WUI_TK_LEAF_MEASURE_SETS - 1u));
}

void wui_tk_widget_forget_measurements(const wui_tk_widget *widget) {
    uint32_t set = leaf_measure_set(widget);
    for (uint32_t w = 0u; w < WUI_TK_LEAF_MEASURE_WAYS; w++) {
        if (g_leaf_measure_cache[set][w].widget == widget) {
            g_leaf_measure_cache[set][w].widget = NULL;
        }
    }
}

void wui_tk_widget_shutdown(void) {
    atomic_store_explicit(&g_next_accessibility_id, 1u, memory_order_relaxed);
    memset(g_leaf_measure_cache, 0, sizeof(g_leaf_measure_cache));
    memset(g_leaf_measure_lru, 0, sizeof(g_leaf_measure_lru));
}

uint64_t wui_tk_widget_accessibility_id_allocate(void) {
    uint64_t id;
    do {
        id = (uint64_t)atomic_fetch_add_explicit(&g_next_accessibility_id, 1u, memory_order_relaxed);
    } while (!id);
    return id;
}

static char *wdg_dup_str(wui_tk_str s) {
    char *copy = (char *)malloc(s.len + 1u);
    if (!copy) {
        return NULL;
    }
    if (s.len > 0u && s.data) {
        memcpy(copy, s.data, s.len);
    }
    copy[s.len] = '\0';
    return copy;
}

static char *wdg_strdup(const char *s) {
    return s ? wdg_dup_str(wui_tk_cstr(s)) : NULL;
}

static void free_owned_identity(wui_tk_widget *widget) {
    free(widget->impl.owned_class);
    free(widget->impl.owned_id);
    free(widget->impl.owned_tag);
    widget->impl.owned_class = NULL;
    widget->impl.owned_id = NULL;
    widget->impl.owned_tag = NULL;
}

bool wui_tk_widget_is_ancestor(const wui_tk_widget *ancestor, const wui_tk_widget *widget) {
    for (const wui_tk_widget *p = widget; p; p = p->parent) {
        if (p == ancestor) {
            return true;
        }
    }
    return false;
}

bool wui_tk_widget_stale(const wui_tk_surface *surface, const wui_tk_widget *widget) {
    return !widget || widget->impl.destroyed || widget->impl.surface != surface ||
           !wui_tk_widget_visible(widget);
}

bool wui_tk_widget_visible(const wui_tk_widget *widget) {
    for (const wui_tk_widget *p = widget; p; p = p->parent) {
        if (p->impl.destroyed || p->impl.hidden) {
            return false;
        }
    }
    return widget != NULL;
}

/* Subtree summary bits stored in the unused bits 3..6 of widget->impl.invalidation so
 * per-frame prepare, tick, modal lookup, and CSS style transition passes skip inactive
 * subtrees in O(1) without touching public struct layouts. */
#define WUI_TK_WIDGET_SUBTREE_PREPARE    ((uint8_t)(1u << 3))
#define WUI_TK_WIDGET_SUBTREE_TICK       ((uint8_t)(1u << 4))
#define WUI_TK_WIDGET_SUBTREE_MODAL      ((uint8_t)(1u << 5))
#define WUI_TK_WIDGET_SUBTREE_STYLE_ANIM ((uint8_t)(1u << 6))
#define WUI_TK_WIDGET_SUBTREE_PROPAGATE_MASK \
    ((uint8_t)(WUI_TK_WIDGET_SUBTREE_PREPARE | WUI_TK_WIDGET_SUBTREE_TICK | \
               WUI_TK_WIDGET_SUBTREE_MODAL | WUI_TK_WIDGET_SUBTREE_STYLE_ANIM))

static void propagate_subtree_flags(wui_tk_widget *widget, uint8_t flags) {
    if (!flags) {
        return;
    }
    for (wui_tk_widget *p = widget; p; p = p->parent) {
        uint8_t prev = p->impl.invalidation;
        if ((prev & flags) == flags) {
            break;
        }
        p->impl.invalidation = (uint8_t)(prev | flags);
    }
}

static void recompute_subtree_modal(wui_tk_widget *widget) {
    for (wui_tk_widget *p = widget; p; p = p->parent) {
        bool has = p->impl.modal;
        if (!has) {
            for (wui_tk_widget *c = p->first_child; c; c = c->next_sibling) {
                if ((c->impl.invalidation & WUI_TK_WIDGET_SUBTREE_MODAL) != 0u) {
                    has = true;
                    break;
                }
            }
        }
        if (has) {
            p->impl.invalidation |= WUI_TK_WIDGET_SUBTREE_MODAL;
            break;
        }
        if ((p->impl.invalidation & WUI_TK_WIDGET_SUBTREE_MODAL) == 0u) {
            break;
        }
        p->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_SUBTREE_MODAL;
    }
}

void wui_tk_widget_mark_style_dirty(wui_tk_widget *widget) {
    /* Walk all the way to the root because a newly inserted or unhidden child may
     * already carry the bit while its ancestors cleared theirs in an earlier pass. */
    uint8_t bits = (uint8_t)(WUI_TK_WIDGET_INVALIDATE_SUBTREE_STYLE |
                             WUI_TK_WIDGET_SUBTREE_STYLE_ANIM);
    for (wui_tk_widget *p = widget; p; p = p->parent) {
        p->impl.invalidation |= bits;
    }
}

void wui_tk_widget_init(
    wui_tk_widget *widget,
    const wui_tk_widget_ops *ops,
    void *userdata) {
    if (!widget) {
        return;
    }
    memset(widget, 0, sizeof(*widget));
    widget->ops = ops;
    widget->userdata = userdata;
    uint8_t inv = WUI_TK_WIDGET_INVALIDATE_MEASURE |
                  WUI_TK_WIDGET_INVALIDATE_LAYOUT |
                  WUI_TK_WIDGET_INVALIDATE_SUBTREE_STYLE |
                  WUI_TK_WIDGET_SUBTREE_STYLE_ANIM;
    if (ops) {
        if (ops->prepare) {
            inv |= WUI_TK_WIDGET_SUBTREE_PREPARE;
        }
        if (ops->tick) {
            inv |= WUI_TK_WIDGET_SUBTREE_TICK;
        }
    }
    widget->impl.invalidation = inv;
    widget->impl.accessibility_id = wui_tk_widget_accessibility_id_allocate();
}

uint64_t wui_tk_widget_accessibility_id(const wui_tk_widget *widget) {
    return widget ? widget->impl.accessibility_id : 0u;
}

bool wui_tk_widget_set_accessible_name(wui_tk_widget *widget, const char *name) {
    if (!widget || widget->impl.destroyed) {
        return false;
    }
    if (name && widget->impl.accessible_name && strcmp(name, widget->impl.accessible_name) == 0) {
        return true;
    }
    char *copy = name ? wdg_strdup(name) : NULL;
    if (name && !copy) {
        return false;
    }
    free(widget->impl.accessible_name);
    widget->impl.accessible_name = copy;
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return true;
}

bool wui_tk_widget_set_accessible_description(wui_tk_widget *widget, const char *description) {
    if (!widget || widget->impl.destroyed) {
        return false;
    }
    if (description && widget->impl.accessible_description &&
        strcmp(description, widget->impl.accessible_description) == 0) {
        return true;
    }
    char *copy = description ? wdg_strdup(description) : NULL;
    if (description && !copy) {
        return false;
    }
    free(widget->impl.accessible_description);
    widget->impl.accessible_description = copy;
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return true;
}

bool wui_tk_widget_set_accessible_invalid(wui_tk_widget *widget, bool invalid) {
    if (!widget || widget->impl.destroyed) {
        return false;
    }
    if (widget->impl.accessibility_invalid == invalid) {
        return true;
    }
    widget->impl.accessibility_invalid = invalid;
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return true;
}

wui_tk_status wui_tk_widget_set_tooltip_str(wui_tk_widget *widget, wui_tk_str text) {
    if (!widget || widget->impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    size_t len = text.data ? text.len : 0u;
    const char *old = widget->impl.tooltip;
    if (old ? (strlen(old) == len && (len == 0u || memcmp(old, text.data, len) == 0)) : len == 0u) {
        return WUI_TK_OK;
    }
    char *copy = NULL;
    if (len > 0u) {
        copy = wdg_dup_str(wui_tk_str_from(text.data, len));
        if (!copy) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }
    free(widget->impl.tooltip);
    widget->impl.tooltip = copy;
    /* The accessibility tree reads the tooltip as a fallback description, so a frame
       republishes it. */
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    if (widget->impl.surface) {
        wui_tk_surface_tooltip_changed(widget->impl.surface, widget);
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_widget_set_tooltip(wui_tk_widget *widget, const char *text) {
    return wui_tk_widget_set_tooltip_str(widget, wui_tk_cstr(text));
}

const char *wui_tk_widget_tooltip(const wui_tk_widget *widget) {
    return widget ? widget->impl.tooltip : NULL;
}

void wui_tk_widget_set_accessibility_ignored(wui_tk_widget *widget, bool ignored) {
    if (!widget || widget->impl.destroyed || widget->impl.accessibility_ignored == ignored) {
        return;
    }
    widget->impl.accessibility_ignored = ignored;
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

wui_tk_surface *wui_tk_widget_surface(const wui_tk_widget *widget) {
    return widget ? widget->impl.surface : NULL;
}

const wui_tk_palette *wui_tk_widget_palette(const wui_tk_widget *widget) {
    const wui_tk_surface *surface = wui_tk_widget_surface(widget);
    return surface ? &surface->impl.palette : NULL;
}

static void invalidate_subtree_style(wui_tk_widget *widget, bool reset_generation) {
    widget->impl.style_valid = false;
    if (reset_generation) {
        widget->impl.style_generation = 0u;
    }
    widget->impl.invalidation |= WUI_TK_WIDGET_SUBTREE_STYLE_ANIM;
    if (widget->first_child) {
        widget->impl.invalidation |= WUI_TK_WIDGET_INVALIDATE_SUBTREE_STYLE;
        for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
            invalidate_subtree_style(c, reset_generation);
        }
    }
}

static bool pseudo_affects_widget(const wui_tk_widget *widget, unsigned diff) {
    if (!widget || diff == 0u) {
        return false;
    }
    const wui_tk_css_sheet *sheet = wui_tk_widget_sheet(widget);
    wui_tk_css_element element = {
        .class_name = wui_tk_cstr(widget->impl.style_class),
        .id_name = wui_tk_cstr(widget->impl.style_id),
        .tag_name = wui_tk_cstr(widget->impl.style_tag),
    };
    if (wui_tk_css_sheet_has_pseudo(sheet, &element, (uint32_t)diff)) {
        return true;
    }
    return wui_tk_label_observes_pseudo(widget, sheet, (uint32_t)diff);
}

static void identity_changed(wui_tk_widget *widget) {
    /* Descendant selectors and style_changed hooks depend on ancestor identity,
       so invalidate the entire subtree and force a fresh style pass. */
    invalidate_subtree_style(widget, true);
    wui_tk_widget_mark_style_dirty(widget);
    wui_tk_widget_part_cache_stale_subtree(widget);
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_MEASURE);
}

void wui_tk_widget_borrow_style_identity(
    wui_tk_widget *widget,
    const char *class_name,
    const char *id_name,
    const char *tag_name) {
    if (!widget) {
        return;
    }
    /* Keep any owned string pointers safe if caller passes pointers back into them. */
    char *old_c = widget->impl.owned_class;
    char *old_i = widget->impl.owned_id;
    char *old_t = widget->impl.owned_tag;
    widget->impl.owned_class = NULL;
    widget->impl.owned_id = NULL;
    widget->impl.owned_tag = NULL;

    widget->impl.style_class = class_name;
    widget->impl.style_id = id_name;
    widget->impl.style_tag = tag_name;
    if (old_c && old_c != class_name) free(old_c);
    else if (old_c == class_name) widget->impl.owned_class = old_c;
    if (old_i && old_i != id_name) free(old_i);
    else if (old_i == id_name) widget->impl.owned_id = old_i;
    if (old_t && old_t != tag_name) free(old_t);
    else if (old_t == tag_name) widget->impl.owned_tag = old_t;

    identity_changed(widget);
}

void wui_tk_widget_set_builtin_identity(
    wui_tk_widget *widget, const char *class_name, const char *tag_name) {
    widget->impl.builtin_class = class_name;
    widget->impl.builtin_tag = tag_name;
    wui_tk_widget_borrow_style_identity(widget, class_name, NULL, tag_name);
}

wui_tk_status wui_tk_widget_copy_classes(const char *builtin, wui_tk_str classes, char **acopy) {
    *acopy = NULL;
    size_t base_len = builtin ? strlen(builtin) : 0u;
    size_t class_len = classes.data ? classes.len : 0u;
    if (!base_len && !class_len) {
        return WUI_TK_OK;
    }
    if (class_len > SIZE_MAX - base_len - 2u) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    char *copy = malloc(base_len + class_len + 2u);
    if (!copy) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    size_t length = base_len;
    if (base_len) {
        memcpy(copy, builtin, base_len);
    }
    if (class_len) {
        if (base_len) {
            copy[length++] = ' ';
        }
        memcpy(copy + length, classes.data, class_len);
        length += class_len;
    }
    copy[length] = '\0';
    *acopy = copy;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_widget_set_style_identity(
    wui_tk_widget *widget,
    const char *class_names,
    const char *id_name,
    const char *tag_name) {
    if (!widget || widget->impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    char *classes = NULL;
    if (class_names && *class_names) {
        wui_tk_status status = wui_tk_widget_copy_classes(
            widget->impl.builtin_class, wui_tk_cstr(class_names), &classes);
        if (status != WUI_TK_OK) {
            return status;
        }
    }
    const bool has_id = id_name && *id_name;
    const bool has_tag = tag_name && *tag_name;
    char *id = has_id ? wdg_strdup(id_name) : NULL;
    char *tag = has_tag ? wdg_strdup(tag_name) : NULL;
    if ((has_id && !id) || (has_tag && !tag)) {
        free(classes);
        free(id);
        free(tag);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    free_owned_identity(widget);
    widget->impl.owned_class = classes;
    widget->impl.owned_id = id;
    widget->impl.owned_tag = tag;
    widget->impl.style_class = classes ? classes : widget->impl.builtin_class;
    widget->impl.style_id = id;
    widget->impl.style_tag = tag ? tag : widget->impl.builtin_tag;
    identity_changed(widget);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_widget_set_class(wui_tk_widget *widget, const char *class_names) {
    if (!widget || widget->impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    const char *builtin = widget->impl.builtin_class;
    const char *current = widget->impl.style_class;
    bool has_extra = class_names && *class_names;
    if (!has_extra) {
        if (current == builtin || (current && builtin && strcmp(current, builtin) == 0)) {
            return WUI_TK_OK;
        }
    } else if (current) {
        size_t base_len = builtin ? strlen(builtin) : 0u;
        size_t extra_len = strlen(class_names);
        size_t cur_len = strlen(current);
        if (base_len == 0u) {
            if (cur_len == extra_len && memcmp(current, class_names, extra_len) == 0) {
                return WUI_TK_OK;
            }
        } else if (cur_len == base_len + 1u + extra_len &&
                   memcmp(current, builtin, base_len) == 0 &&
                   current[base_len] == ' ' &&
                   memcmp(current + base_len + 1u, class_names, extra_len) == 0) {
            return WUI_TK_OK;
        }
    }
    char *classes = NULL;
    if (has_extra) {
        wui_tk_status status = wui_tk_widget_copy_classes(
            builtin, wui_tk_cstr(class_names), &classes);
        if (status != WUI_TK_OK) {
            return status;
        }
    }
    free(widget->impl.owned_class);
    widget->impl.owned_class = classes;
    widget->impl.style_class = classes ? classes : builtin;
    identity_changed(widget);
    return WUI_TK_OK;
}

void wui_tk_widget_set_debug_key(wui_tk_widget *widget, const char *key) {
    if (widget) {
        widget->impl.debug_key = key;
    }
}

void wui_tk_widget_set_style_pseudo(wui_tk_widget *widget, unsigned pseudo_flags) {
    if (!widget || widget->impl.style_pseudo == (uint16_t)pseudo_flags) {
        return;
    }
    unsigned diff = (unsigned)widget->impl.style_pseudo ^ pseudo_flags;
    widget->impl.style_pseudo = (uint16_t)pseudo_flags;
    if (!widget->impl.surface || !widget->impl.style_valid ||
        pseudo_affects_widget(widget, diff)) {
        widget->impl.style_valid = false;
        wui_tk_widget_mark_style_dirty(widget);
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
}

unsigned wui_tk_widget_style_pseudo(const wui_tk_widget *widget) {
    if (!widget) {
        return 0u;
    }
    return widget->impl.style_pseudo |
           (wui_tk_widget_is_disabled(widget) ? WUI_TK_CSS_PSEUDO_DISABLED : 0u);
}

void wui_tk_widget_restyle(wui_tk_widget *widget) {
    if (widget) {
        /* Explicit restyle requests reset style_generation so ops->style_changed
           runs even when the resolved widget style matches the cached style. */
        invalidate_subtree_style(widget, true);
        wui_tk_widget_mark_style_dirty(widget);
    }
}

void wui_tk_widget_set_action_handler(
    wui_tk_widget *widget,
    wui_tk_action_fn fn,
    void *userdata) {
    if (widget && !widget->impl.destroyed) {
        widget->impl.actions.fn = fn;
        widget->impl.actions.userdata = userdata;
    }
}

void wui_tk_widget_set_event_handler(
    wui_tk_widget *widget,
    wui_tk_event_fn fn,
    void *userdata) {
    if (widget && !widget->impl.destroyed) {
        widget->impl.event_fn = fn;
        widget->impl.event_userdata = userdata;
    }
}

void wui_tk_widget_set_key_capture(
    wui_tk_widget *widget,
    wui_tk_capture_fn fn,
    void *userdata) {
    if (widget && !widget->impl.destroyed) {
        widget->impl.key_capture = fn;
        widget->impl.key_capture_userdata = userdata;
    }
}

void wui_tk_widget_set_destroy_observer(
    wui_tk_widget *widget,
    void (*fn)(wui_tk_widget *widget, void *userdata),
    void *userdata) {
    if (widget && !widget->impl.destroyed) {
        widget->impl.destroy_observer = fn;
        widget->impl.destroy_observer_userdata = userdata;
    }
}

bool wui_tk_widget_notify(wui_tk_widget *widget, wui_tk_action action) {
    return wui_tk_widget_notify_with_fallback(widget, action, NULL);
}

bool wui_tk_widget_notify_with_fallback(
    wui_tk_widget *widget,
    wui_tk_action action,
    bool (*fallback)(wui_tk_widget *source, const wui_tk_action *action)) {
    if (!widget || widget->impl.destroyed) {
        return false;
    }
    bool handled = false;
    wui_tk_widget_storage_enter();
    wui_tk_widget_watch source_watch, next_watch;
    wui_tk_widget_watch_push(&source_watch, widget);
    wui_tk_widget_watch_push(&next_watch, NULL);
    for (wui_tk_widget *w = widget; w && source_watch.widget;) {
        wui_tk_widget *parent = w->parent && !w->parent->impl.destroyed ? w->parent : NULL;
        next_watch.widget = parent;
        if (!w->impl.destroyed && w->impl.actions.fn &&
            w->impl.actions.fn(widget, &action, w->impl.actions.userdata)) {
            handled = true;
            break;
        }
        if (w == widget && fallback && source_watch.widget && fallback(widget, &action)) {
            handled = true;
            break;
        }
        w = next_watch.widget ? parent : NULL;
    }
    wui_tk_widget_watch_pop(&next_watch);
    wui_tk_widget_watch_pop(&source_watch);
    wui_tk_widget_storage_leave();
    return handled;
}

bool wui_tk_widget_is_focusable(const wui_tk_widget *widget) {
    return widget && widget->impl.focusable && !wui_tk_widget_is_disabled(widget);
}

void wui_tk_widget_set_focusable(wui_tk_widget *widget, bool focusable) {
    if (!widget || widget->impl.focusable == focusable) {
        return;
    }
    widget->impl.focusable = focusable;
    if (!focusable && wui_tk_widget_has_focus(widget)) {
        wui_tk_surface_focus(widget->impl.surface, NULL);
    }
}

void wui_tk_widget_set_modal(wui_tk_widget *widget, bool modal) {
    if (!widget || widget->impl.modal == modal) {
        return;
    }
    widget->impl.modal = modal;
    if (modal) {
        propagate_subtree_flags(widget, WUI_TK_WIDGET_SUBTREE_MODAL);
    } else {
        recompute_subtree_modal(widget);
    }
    if (widget->impl.surface) {
        wui_tk_surface_sync_modal(widget->impl.surface);
    }
}

void wui_tk_widget_set_pointer_transparent(wui_tk_widget *widget, bool transparent) {
    if (widget) {
        widget->impl.pointer_transparent = transparent;
    }
}

void wui_tk_widget_set_keeps_press_focus(wui_tk_widget *widget, bool keeps) {
    if (widget) {
        widget->impl.keeps_press_focus = keeps;
    }
}

void wui_tk_widget_set_hidden(wui_tk_widget *widget, bool hidden) {
    if (!widget || widget->impl.destroyed || widget->impl.hidden == hidden) {
        return;
    }
    widget->impl.hidden = hidden;
    if (hidden) {
        widget->impl.style_valid = false;
    } else {
        /* Children are skipped while hidden and might have missed inherited updates. */
        invalidate_subtree_style(widget, false);
    }
    wui_tk_widget_mark_style_dirty(widget);
    /* Invalidate before forget() because LEAVE/FOCUS_OUT callbacks might destroy
       and free a caller-owned widget. */
    wui_tk_widget_invalidate_flags(
        widget->parent ? widget->parent : widget,
        WUI_TK_WIDGET_INVALIDATE_MEASURE);
    wui_tk_surface *surface = widget->impl.surface;
    if (hidden && !widget->parent && surface) {
        /* Hiding a visible root or overlay skips request_frame inside invalidate_flags
           because widget->impl.hidden is already set; schedule one frame to clear it. */
        wui_tk_surface_request_frame(surface);
    }
    if (hidden && surface) {
        wui_tk_surface_forget(surface, widget);
    }
    if (surface) {
        wui_tk_surface_sync_modal(surface);
    }
}

bool wui_tk_widget_is_hidden(const wui_tk_widget *widget) {
    return widget && widget->impl.hidden;
}

bool wui_tk_widget_is_disabled(const wui_tk_widget *widget) {
    for (const wui_tk_widget *w = widget; w; w = w->parent) {
        if (w->impl.disabled) {
            return true;
        }
    }
    return false;
}

static void cancel_subtree_interaction(wui_tk_widget *widget) {
    if (widget->impl.destroyed || !wui_tk_widget_is_disabled(widget)) {
        return;
    }
    wui_tk_widget_watch widget_watch, next_watch;
    wui_tk_widget_watch_push(&widget_watch, widget);
    wui_tk_widget_watch_push(&next_watch, NULL);
    if (widget->ops && widget->ops->cancel_interaction) {
        widget->ops->cancel_interaction(widget);
    }
    for (wui_tk_widget *child = widget_watch.widget ? widget->first_child : NULL;
         child && widget_watch.widget;) {
        wui_tk_widget *next = child->next_sibling;
        next_watch.widget = next;
        if (child->parent == widget) {
            cancel_subtree_interaction(child);
        }
        child = next_watch.widget ? next : NULL;
    }
    wui_tk_widget_watch_pop(&next_watch);
    wui_tk_widget_watch_pop(&widget_watch);
}

void wui_tk_widget_set_disabled(wui_tk_widget *widget, bool disabled) {
    if (!widget || widget->impl.destroyed || widget->impl.disabled == disabled) {
        return;
    }
    wui_tk_widget_storage_enter();
    wui_tk_widget_watch watch;
    wui_tk_widget_watch_push(&watch, widget);
    widget->impl.disabled = disabled;
    /* Descendants inherit the disabled state, so their :disabled rules must re-resolve. */
    invalidate_subtree_style(widget, false);
    wui_tk_widget_mark_style_dirty(widget);
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    wui_tk_surface *surface = widget->impl.surface;
    if (disabled) {
        if (surface) {
            wui_tk_surface_forget(surface, widget);
        }
        if (watch.widget) {
            cancel_subtree_interaction(widget);
        }
    }
    if (surface) {
        wui_tk_surface_sync_modal(surface);
    }
    wui_tk_widget_watch_pop(&watch);
    wui_tk_widget_storage_leave();
}

bool wui_tk_widget_is_destroyed(const wui_tk_widget *widget) {
    return widget && widget->impl.destroyed;
}

static bool placement_eq(wui_tk_placement a, wui_tk_placement b) {
    return wui_tk_rect2i_eq(a.anchor, b.anchor) &&
           a.gap == b.gap &&
           a.y_fraction == b.y_fraction &&
           a.kind == b.kind;
}

void wui_tk_widget_set_placement(wui_tk_widget *widget, wui_tk_placement placement) {
    if (!widget || placement_eq(widget->impl.placement, placement)) {
        return;
    }
    widget->impl.placement = placement;
    wui_tk_widget_invalidate_flags(
        widget->parent ? widget->parent : widget,
        WUI_TK_WIDGET_INVALIDATE_LAYOUT);
}

wui_tk_placement wui_tk_widget_placement(const wui_tk_widget *widget) {
    return widget ? widget->impl.placement : (wui_tk_placement){ 0 };
}

bool wui_tk_widget_needs_layout(const wui_tk_widget *widget) {
    uint8_t dirty = (uint8_t)(WUI_TK_WIDGET_INVALIDATE_MEASURE | WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    return widget && (widget->impl.invalidation & dirty) != 0u;
}

bool wui_tk_widget_needs_measure(const wui_tk_widget *widget) {
    return widget && (widget->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_MEASURE) != 0u;
}

bool wui_tk_widget_is_style_current(const wui_tk_widget *widget) {
    if (!widget || !widget->impl.style_valid) {
        return false;
    }
    const wui_tk_surface *surface = widget->impl.surface;
    return !surface ||
           widget->impl.style_generation == wui_tk_style_context_generation(&surface->impl.style);
}

static void set_fixed_size(wui_tk_widget *widget, wui_tk_vec2i size, bool device_pixels) {
    if (!widget) {
        return;
    }
    size = wui_tk_vec2i_max(size, wui_tk_vec2i_make(0, 0));
    if (widget->impl.fixed_device_pixels == device_pixels && wui_tk_vec2i_eq(widget->impl.fixed_size, size)) {
        return;
    }
    widget->impl.fixed_device_pixels = device_pixels;
    widget->impl.fixed_size = size;
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_MEASURE);
}

void wui_tk_widget_set_fixed_size(wui_tk_widget *widget, wui_tk_vec2i size) {
    set_fixed_size(widget, size, false);
}

void wui_tk_widget_set_fixed_size_px(wui_tk_widget *widget, wui_tk_vec2i size) {
    set_fixed_size(widget, size, true);
}

void wui_tk_widget_focus(wui_tk_widget *widget) {
    if (widget && widget->impl.surface) {
        wui_tk_surface_focus(widget->impl.surface, widget);
    }
}

bool wui_tk_widget_has_focus(const wui_tk_widget *widget) {
    return widget && widget->impl.surface && widget->impl.surface->impl.focused == widget;
}

bool wui_tk_widget_focus_visible(const wui_tk_widget *widget) {
    return wui_tk_widget_has_focus(widget) && !widget->impl.surface->impl.pointer_modality;
}

int32_t wui_tk_widget_hairline_width(const wui_tk_widget *widget) {
    int32_t width = widget ? wui_tk_css_resolve_int(
        wui_tk_css_val(1.0f, WUI_TK_CSS_UNIT_PX), 0.0f, 1.0f, &widget->style_scale, true) : 1;
    return width > 0 ? width : 1;
}

void wui_tk_widget_capture_pointer(wui_tk_widget *widget) {
    if (widget && widget->impl.surface && wui_tk_widget_visible(widget) &&
        !wui_tk_widget_is_disabled(widget)) {
        widget->impl.surface->impl.captured = widget;
        wui_tk_surface_tooltip_dismiss(widget->impl.surface);
    }
}

void wui_tk_widget_release_pointer(wui_tk_widget *widget) {
    if (wui_tk_widget_is_captured(widget)) {
        widget->impl.surface->impl.captured = NULL;
    }
}

bool wui_tk_widget_is_captured(const wui_tk_widget *widget) {
    return widget && widget->impl.surface && widget->impl.surface->impl.captured == widget;
}

void wui_tk_widget_prepare(wui_tk_widget *widget) {
    if (!widget || widget->impl.destroyed ||
        (widget->impl.invalidation & WUI_TK_WIDGET_SUBTREE_PREPARE) == 0u) {
        return;
    }
    bool has_prepare = (widget->ops && widget->ops->prepare != NULL);
    if (has_prepare) {
        widget->ops->prepare(widget);
    }
    wui_tk_widget *child = widget->first_child;
    while (!widget->impl.destroyed && child) {
        wui_tk_widget *next = child->next_sibling;
        if (child->parent == widget &&
            (child->impl.invalidation & WUI_TK_WIDGET_SUBTREE_PREPARE) != 0u) {
            wui_tk_widget_prepare(child);
            if ((child->impl.invalidation & WUI_TK_WIDGET_SUBTREE_PREPARE) != 0u) {
                has_prepare = true;
            }
        }
        child = next;
    }
    if (!widget->impl.destroyed && !has_prepare) {
        for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
            if ((c->impl.invalidation & WUI_TK_WIDGET_SUBTREE_PREPARE) != 0u) {
                has_prepare = true;
                break;
            }
        }
        if (!has_prepare) {
            widget->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_SUBTREE_PREPARE;
        }
    }
}

static void unlink_child(wui_tk_widget *parent, wui_tk_widget *child) {
    if (child->prev_sibling) {
        child->prev_sibling->next_sibling = child->next_sibling;
    } else {
        parent->first_child = child->next_sibling;
    }
    if (child->next_sibling) {
        child->next_sibling->prev_sibling = child->prev_sibling;
    } else {
        parent->last_child = child->prev_sibling;
    }
    child->prev_sibling = NULL;
    child->next_sibling = NULL;
}

static void link_child(wui_tk_widget *parent, wui_tk_widget *child, wui_tk_widget *before) {
    child->prev_sibling = before ? before->prev_sibling : parent->last_child;
    child->next_sibling = before;
    if (child->prev_sibling) {
        child->prev_sibling->next_sibling = child;
    } else {
        parent->first_child = child;
    }
    if (before) {
        before->prev_sibling = child;
    } else {
        parent->last_child = child;
    }
}

bool wui_tk_widget_insert_child(
    wui_tk_widget *parent,
    wui_tk_widget *child,
    wui_tk_widget *before) {
    if (!parent || !child || !parent->impl.accessibility_id || !child->impl.accessibility_id ||
        parent == child || parent->impl.destroyed || child->impl.destroyed || before == child ||
        (before && before->parent != parent)) {
        return false;
    }
    if (child->parent == parent) {
        if (child->next_sibling == before) {
            return true;
        }
        unlink_child(parent, child);
        link_child(parent, child, before);
        wui_tk_widget_invalidate_flags(parent, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
        return true;
    }
    if (child->parent || child->impl.surface || wui_tk_widget_is_ancestor(child, parent)) {
        return false;
    }
    if (parent->ops && parent->ops->child_limit &&
        parent->impl.child_count >= parent->ops->child_limit) {
        return false;
    }
    child->parent = parent;
    link_child(parent, child, before);
    parent->impl.child_count++;
    uint8_t propagate = (uint8_t)((child->impl.invalidation & WUI_TK_WIDGET_SUBTREE_PROPAGATE_MASK) |
                                  (child->impl.modal ? WUI_TK_WIDGET_SUBTREE_MODAL : 0u));
    propagate_subtree_flags(parent, propagate);
    invalidate_subtree_style(child, true);
    wui_tk_widget_mark_style_dirty(child);
    wui_tk_widget_part_cache_stale_subtree(child);

    wui_tk_widget_attach(child, parent->impl.surface);
    wui_tk_widget_invalidate_flags(parent, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    if (parent->impl.surface) {
        wui_tk_surface_sync_modal(parent->impl.surface);
    }
    return true;
}

bool wui_tk_widget_add_child(wui_tk_widget *parent, wui_tk_widget *child) {
    if (child && child->parent) {
        return false;
    }
    return wui_tk_widget_insert_child(parent, child, NULL);
}

void wui_tk_widget_attach(wui_tk_widget *widget, wui_tk_surface *surface) {
    if (!widget || widget->impl.surface == surface) {
        return;
    }
    wui_tk_widget_part_cache_stale(widget);
    widget->impl.surface = surface;
    for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        wui_tk_widget_attach(c, surface);
    }
}

bool wui_tk_widget_remove_child(wui_tk_widget *parent, wui_tk_widget *child) {
    if (!parent || !child || child->parent != parent) {
        return false;
    }
    wui_tk_widget_watch parent_watch;
    wui_tk_widget_watch_push(&parent_watch, parent);
    unlink_child(parent, child);
    child->parent = NULL;
    parent->impl.child_count--;
    if ((child->impl.invalidation & WUI_TK_WIDGET_SUBTREE_MODAL) != 0u || child->impl.modal) {
        recompute_subtree_modal(parent);
    }
    wui_tk_widget_part_cache_stale_subtree(child);

    wui_tk_widget_detach(child);
    bool parent_live = parent_watch.widget != NULL;
    wui_tk_widget_watch_pop(&parent_watch);
    if (parent_live && !parent->impl.destroyed) {
        wui_tk_widget_invalidate_flags(parent, WUI_TK_WIDGET_INVALIDATE_MEASURE);
        if (parent->impl.surface) {
            wui_tk_surface_sync_pseudo_chain(parent->impl.surface, parent);
            wui_tk_surface_sync_modal(parent->impl.surface);
        }
    }
    return true;
}

bool wui_tk_widget_add_children(
    wui_tk_widget *parent,
    wui_tk_widget *const children[],
    size_t count) {
    if (!parent || !parent->impl.accessibility_id || parent->impl.destroyed) {
        return false;
    }
    if (count == 0u) {
        return true;
    }
    if (!children) {
        return false;
    }
    if (parent->ops && parent->ops->child_limit > 0u) {
        if (count > parent->ops->child_limit ||
            parent->impl.child_count > parent->ops->child_limit - count) {
            return false;
        }
    }
    for (size_t i = 0u; i < count; i++) {
        wui_tk_widget *child = children[i];
        if (!child || !child->impl.accessibility_id || child->impl.destroyed || child->parent ||
            child->impl.surface || wui_tk_widget_is_ancestor(child, parent)) {
            return false;
        }
        for (size_t j = 0u; j < i; j++) {
            if (children[j] == child) {
                return false;
            }
        }
    }
    for (size_t i = 0u; i < count; i++) {
        if (!wui_tk_widget_add_child(parent, children[i])) {
            for (size_t j = i; j > 0u; j--) {
                (void)wui_tk_widget_remove_child(parent, children[j - 1u]);
            }
            return false;
        }
    }
    return true;
}

static void clear_surface(wui_tk_widget *widget, wui_tk_surface *origin) {
    wui_tk_widget_forget_measurements(widget);
    if (widget->impl.surface == origin) {
        widget->impl.surface = NULL;
    }
    widget->impl.style_valid = false;
    widget->impl.style_generation = 0u;
    widget->impl.invalidation |= (uint8_t)(WUI_TK_WIDGET_INVALIDATE_SUBTREE_STYLE |
                                           WUI_TK_WIDGET_SUBTREE_STYLE_ANIM);
    wui_tk_widget_part_cache_stale(widget);
    for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        if (!c->impl.surface || c->impl.surface == origin) {
            clear_surface(c, origin);
        }
    }
}

void wui_tk_widget_detach(wui_tk_widget *widget) {
    if (!widget) {
        return;
    }
    wui_tk_surface *surface = widget->impl.surface;
    wui_tk_widget_watch watch;
    wui_tk_widget_watch_push(&watch, widget);
    if (surface) {
        if (surface->impl.root == widget) {
            surface->impl.root = NULL;
        }
        (void)wui_tk_surface_drop_overlay(surface, widget);
        wui_tk_surface_forget(surface, widget);
    }
    if (watch.widget) {
        clear_surface(widget, surface);
    }
    wui_tk_widget_watch_pop(&watch);
}

size_t wui_tk_widget_child_count(const wui_tk_widget *widget) {
    return widget ? widget->impl.child_count : 0u;
}

wui_tk_widget *wui_tk_widget_child_at(const wui_tk_widget *widget, size_t index) {
    if (!widget || index >= widget->impl.child_count) {
        return NULL;
    }
    wui_tk_widget *c = widget->first_child;
    while (index-- && c) {
        c = c->next_sibling;
    }
    return c;
}

static void measure_axis_limits(
    const wui_tk_widget *widget,
    int axis,
    wui_tk_constraints *limits) {
    int32_t parent_min = axis == 0 ? limits->min.x : limits->min.y;
    int32_t parent_max = axis == 0 ? limits->max.x : limits->max.y;
    if (parent_min == parent_max) {
        return;
    }
    const wui_tk_css_style *style = &widget->style;
    const wui_tk_css_scale_ctx *scale = &widget->style_scale;
    float basis = (float)parent_max;
    wui_tk_css_value min_v = axis == 0 ? style->min_width : style->min_height;
    wui_tk_css_value max_v = axis == 0 ? style->max_width : style->max_height;
    wui_tk_css_value val = axis == 0 ? style->width : style->height;

    int32_t max_content = wui_tk_css_float_to_int(widget->impl.max_content_width, true);
    int32_t style_min = axis == 0 && min_v.unit == WUI_TK_CSS_UNIT_MAX_CONTENT
        ? max_content : wui_tk_css_resolve_int(min_v, basis, 0.0f, scale, true);
    int32_t style_max = wui_tk_css_resolve_int(max_v, basis, (float)parent_max, scale, true);
    if (style_min > style_max) {
        style_max = style_min;
    }
    int32_t fixed = wui_tk_fixed_axis_px(widget, axis);
    bool percent = val.unit == WUI_TK_CSS_UNIT_PERCENT && basis < 1e9f;
    bool fits_content = axis == 0 && val.unit == WUI_TK_CSS_UNIT_MAX_CONTENT;
    bool definite = fixed > 0 || percent || fits_content ||
                    val.unit == WUI_TK_CSS_UNIT_PX ||
                    val.unit == WUI_TK_CSS_UNIT_EM ||
                    val.unit == WUI_TK_CSS_UNIT_REM ||
                    val.unit == WUI_TK_CSS_UNIT_CH;
    int32_t lo, hi;
    if (definite) {
        int32_t size = fixed > 0 ? fixed
            : fits_content ? max_content
            : wui_tk_css_resolve_int(val, basis, (float)parent_max, scale, true);
        size = wui_tk_clamp_i32(size, style_min, style_max);
        lo = hi = wui_tk_clamp_i32(size, parent_min, wui_tk_max_i32(parent_max, parent_min));
    } else {
        lo = wui_tk_max_i32(parent_min, style_min);
        hi = wui_tk_max_i32(lo, wui_tk_min_i32(parent_max, style_max));
    }
    if (axis == 0) {
        limits->min.x = lo;
        limits->max.x = hi;
    } else {
        limits->min.y = lo;
        limits->max.y = hi;
    }
}

static wui_tk_vec2i measure_within(wui_tk_widget *widget, wui_tk_constraints limits) {
    if (widget->ops && widget->ops->measure) {
        return wui_tk_custom_measure_px(widget, limits);
    }
    if (widget->ops && widget->ops->measure_px) {
        return widget->ops->measure_px(widget, limits);
    }
    return wui_tk_layout_measure(widget, limits);
}

wui_tk_vec2i wui_tk_widget_measure(wui_tk_widget *widget, wui_tk_constraints constraints) {
    if (!widget || widget->impl.destroyed) {
        return wui_tk_vec2i_make(0, 0);
    }
    const wui_tk_surface *surface = widget->impl.surface;
    bool leaf_cacheable = surface != NULL &&
                          widget->impl.style_valid &&
                          !widget->first_child &&
                          widget->ops != NULL &&
                          widget->ops->measure_px != NULL &&
                          widget->ops->measure == NULL;
    uint32_t cache_set = 0u;
    uint64_t surf_style_gen = 0u;
    if (leaf_cacheable) {
        surf_style_gen = wui_tk_style_context_generation(&surface->impl.style);
        if (widget->impl.style_generation != surf_style_gen) {
            leaf_cacheable = false;
        }
    }
    if (leaf_cacheable) {
        cache_set = leaf_measure_set(widget);
        if ((widget->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_MEASURE) == 0u) {
            uint64_t a11y_id = widget->impl.accessibility_id;
            uint64_t surf_gen = surface->impl.generation;
            uint64_t font_epoch = surface->impl.font_epoch;
            const wui_tk_font_session *fonts = surface->impl.fonts;
            float m_scale = surface->impl.metrics.scale;
            float m_body = surface->impl.metrics.body_size;
            for (uint32_t w = 0u; w < WUI_TK_LEAF_MEASURE_WAYS; w++) {
                const widget_measure_slot *sl = &g_leaf_measure_cache[cache_set][w];
                if (sl->widget == widget &&
                    sl->a11y_id == a11y_id &&
                    sl->surface == surface &&
                    sl->surf_gen == surf_gen &&
                    sl->surf_style_gen == surf_style_gen &&
                    sl->widget_style_gen == surf_style_gen &&
                    sl->fonts == fonts &&
                    sl->font_epoch == font_epoch &&
                    sl->metrics_scale == m_scale &&
                    sl->metrics_body == m_body &&
                    wui_tk_vec2i_eq(sl->constraints.min, constraints.min) &&
                    wui_tk_vec2i_eq(sl->constraints.max, constraints.max)) {
                    g_leaf_measure_lru[cache_set] = leaf_plru4_touch(g_leaf_measure_lru[cache_set], w);
                    widget->measured_size = sl->measured;
                    return sl->measured;
                }
            }
        }
    }
    widget->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_INVALIDATE_MEASURE;
    wui_tk_constraints limits = constraints;
    if (limits.min.x != limits.max.x &&
        (limits.min.x < 0 || widget->impl.fixed_size.x > 0 ||
         (widget->style.min_width.unit | widget->style.max_width.unit | widget->style.width.unit) != 0u)) {
        if (wui_tk_widget_sizes_to_max_content(widget)) {
            wui_tk_constraints unlimited = {
                .max = wui_tk_vec2i_make(INT32_MAX, wui_tk_max_i32(constraints.max.y, 0)),
            };
            widget->impl.max_content_width = (float)measure_within(widget, unlimited).x;
        }
        measure_axis_limits(widget, 0, &limits);
    }
    if (limits.min.y != limits.max.y &&
        (limits.min.y < 0 || widget->impl.fixed_size.y > 0 ||
         (widget->style.min_height.unit | widget->style.max_height.unit | widget->style.height.unit) != 0u)) {
        measure_axis_limits(widget, 1, &limits);
    }
    wui_tk_vec2i size = measure_within(widget, limits);
    widget->measured_size = wui_tk_vec2i_clamp(size, limits.min, limits.max);
    if (leaf_cacheable && !widget->impl.destroyed && !widget->first_child &&
        widget->impl.surface == surface &&
        (widget->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_MEASURE) == 0u) {
        uint32_t way = WUI_TK_LEAF_MEASURE_WAYS;
        for (uint32_t w = 0u; w < WUI_TK_LEAF_MEASURE_WAYS; w++) {
            const widget_measure_slot *sl = &g_leaf_measure_cache[cache_set][w];
            if (sl->widget == NULL ||
                (sl->widget == widget &&
                 wui_tk_vec2i_eq(sl->constraints.min, constraints.min) &&
                 wui_tk_vec2i_eq(sl->constraints.max, constraints.max))) {
                way = w;
                break;
            }
        }
        if (way == WUI_TK_LEAF_MEASURE_WAYS) {
            way = leaf_plru4_victim(g_leaf_measure_lru[cache_set]);
        }
        g_leaf_measure_cache[cache_set][way] = (widget_measure_slot){
            .widget = widget,
            .surface = surface,
            .fonts = surface->impl.fonts,
            .a11y_id = widget->impl.accessibility_id,
            .surf_gen = surface->impl.generation,
            .surf_style_gen = surf_style_gen,
            .widget_style_gen = widget->impl.style_generation,
            .font_epoch = surface->impl.font_epoch,
            .constraints = constraints,
            .measured = widget->measured_size,
            .metrics_scale = surface->impl.metrics.scale,
            .metrics_body = surface->impl.metrics.body_size,
        };
        g_leaf_measure_lru[cache_set] = leaf_plru4_touch(g_leaf_measure_lru[cache_set], way);
    }
    return widget->measured_size;
}

static int32_t clamp_axis(int32_t v, int32_t lo, int32_t hi) {
    return v > hi ? hi : (v < lo ? lo : v);
}

static wui_tk_rect2i placed_rect(const wui_tk_widget *child, wui_tk_rect2i bounds) {
    const wui_tk_placement *p = &child->impl.placement;
    if (p->kind == WUI_TK_PLACE_FILL) {
        return bounds;
    }
    wui_tk_vec2i size = wui_tk_vec2i_min(child->measured_size, wui_tk_rect2i_size(bounds));
    wui_tk_vec2i end = wui_tk_rect2i_end(bounds);
    switch (p->kind) {
    case WUI_TK_PLACE_BELOW: {
        wui_tk_vec2i at = wui_tk_vec2i_make(
            p->anchor.x,
            wui_tk_sat_i32((int64_t)p->anchor.y + p->anchor.height));
        return wui_tk_anchor_place_below(
            at, size, p->gap, wui_tk_sat_i32((int64_t)p->anchor.y - p->gap), bounds);
    }
    case WUI_TK_PLACE_RIGHT: {
        wui_tk_vec2i at = wui_tk_vec2i_sub(
            wui_tk_vec2i_make(
                wui_tk_sat_i32((int64_t)p->anchor.x + p->anchor.width),
                p->anchor.y),
            wui_tk_rect2i_pos(bounds));
        wui_tk_rect2i r = wui_tk_anchor_place_right(
            at, size, p->gap,
            wui_tk_sat_i32((int64_t)p->anchor.x - bounds.x - p->gap),
            wui_tk_rect2i_size(bounds));
        return wui_tk_rect2i_translate(r, wui_tk_rect2i_pos(bounds));
    }
    case WUI_TK_PLACE_AT:
        return wui_tk_rect2i_make(
            clamp_axis(p->anchor.x, bounds.x, wui_tk_sat_i32((int64_t)end.x - size.x)),
            clamp_axis(p->anchor.y, bounds.y, wui_tk_sat_i32((int64_t)end.y - size.y)),
            size.x,
            size.y);
    case WUI_TK_PLACE_CENTER: {
        int64_t free_h = (int64_t)bounds.height - size.y;
        double raw_top = (double)free_h * (double)p->y_fraction;
        int32_t top = 0;
        if (isfinite(raw_top)) {
            if (raw_top >= (double)INT32_MAX) {
                top = INT32_MAX;
            } else if (raw_top <= (double)INT32_MIN) {
                top = INT32_MIN;
            } else {
                top = (int32_t)raw_top;
            }
        }
        top = clamp_axis(top, p->gap, wui_tk_sat_i32(free_h - p->gap));
        return wui_tk_rect2i_make(
            wui_tk_sat_i32((int64_t)bounds.x + ((int64_t)bounds.width - size.x) / 2),
            wui_tk_sat_i32((int64_t)bounds.y + (top > 0 ? top : 0)),
            size.x,
            size.y);
    }
    default:
        break;
    }
    return bounds;
}

void wui_tk_widget_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    if (!widget || widget->impl.destroyed) {
        return;
    }
    widget->bounds = bounds;
    widget->layout_bounds = wui_tk_rect2f_make(
        (float)bounds.x, (float)bounds.y, (float)bounds.width, (float)bounds.height);
    widget->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_INVALIDATE_LAYOUT;
    if (wui_tk_widget_is_box(widget)) {
        widget->ops->layout_px(widget, bounds);
    } else if (widget->first_child && !wui_tk_has_layout(widget)) {
        wui_tk_layout_place(widget, bounds);
    } else {
        wui_tk_scroll_custom_layout(widget, bounds);
    }
}

void wui_tk_widget_place_child(wui_tk_widget *child, wui_tk_rect2i parent_bounds) {
    if (child && !child->impl.hidden) {
        wui_tk_widget_place(child, placed_rect(child, parent_bounds));
    }
}

void wui_tk_widget_place(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    if (!widget || widget->impl.destroyed) {
        return;
    }
    if (!wui_tk_rect2i_eq(widget->bounds, bounds) ||
        (widget->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_LAYOUT) != 0u) {
        wui_tk_widget_layout(widget, bounds);
    }
}

static wui_tk_widget *widget_modal_rec(wui_tk_widget *root) {
    if (!root || root->impl.destroyed || root->impl.hidden || root->impl.pointer_transparent ||
        root->impl.disabled) {
        return NULL;
    }
    if ((root->impl.invalidation & WUI_TK_WIDGET_SUBTREE_MODAL) == 0u && !root->impl.modal) {
        return NULL;
    }
    for (wui_tk_widget *c = root->last_child; c; c = c->prev_sibling) {
        if ((c->impl.invalidation & WUI_TK_WIDGET_SUBTREE_MODAL) != 0u || c->impl.modal) {
            wui_tk_widget *modal = widget_modal_rec(c);
            if (modal) {
                return modal;
            }
        }
    }
    return root->impl.modal ? root : NULL;
}

wui_tk_widget *wui_tk_widget_modal(wui_tk_widget *root) {
    if (!root || root->impl.destroyed || root->impl.hidden || root->impl.pointer_transparent) {
        return NULL;
    }
    if ((root->impl.invalidation & WUI_TK_WIDGET_SUBTREE_MODAL) == 0u && !root->impl.modal) {
        return NULL;
    }
    if (wui_tk_widget_is_disabled(root)) {
        return NULL;
    }
    return widget_modal_rec(root);
}

static bool takes_pointer(const wui_tk_widget *widget) {
    return wui_tk_has_event(widget) || wui_tk_has_tooltip(widget) ||
           widget->impl.event_fn != NULL || widget->impl.tooltip != NULL;
}

static bool reaches_children(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    return !wui_tk_widget_clips(widget) ||
           wui_tk_rect2i_contains(wui_tk_widget_clip_rect(widget), pos);
}

/* Scrollbars paint above the children of their container, so a bar under pos ends the
   search with the container as the hit and the bar recorded in bar. A wheel search also
   ends at a container that the user scrolls, because such a container needs no event
   handler to use the wheel. */
static wui_tk_widget *hit_tree(
    wui_tk_widget *widget, wui_tk_vec2i pos, bool wheel, wui_tk_scroll_hit *bar) {
    if (!widget || widget->impl.destroyed || widget->impl.hidden || widget->impl.pointer_transparent) {
        return NULL;
    }
    bool inside = wui_tk_rect2i_contains(widget->bounds, pos);
    if ((widget->last_child || widget->impl.scroll) && reaches_children(widget, pos)) {
        if (widget->impl.scroll && wui_tk_scroll_bar_at(widget, pos, bar)) {
            return widget;
        }
        for (wui_tk_widget *c = widget->last_child; c; c = c->prev_sibling) {
            wui_tk_widget *hit = hit_tree(c, pos, wheel, bar);
            if (hit) {
                return hit;
            }
        }
    }
    if (wheel && inside && wui_tk_widget_user_scroll_axes(widget) != 0u) {
        return widget;
    }
    if (!takes_pointer(widget)) {
        return NULL;
    }
    bool hit = inside;
    if (widget->ops && widget->ops->hit_test) {
        hit = widget->ops->hit_test(widget, wui_tk_widget_local(widget, pos));
    } else if (widget->ops && widget->ops->hit_test_px) {
        hit = widget->ops->hit_test_px(widget, pos);
    }
    /* A passive widget, such as a plain label or a decorative icon, lets the pointer through
       to the widget behind it; a tooltip makes its whole box a hover target instead. */
    if (!hit && inside && widget->impl.tooltip) {
        hit = true;
    }
    return hit ? widget : NULL;
}

wui_tk_widget *wui_tk_widget_hit_test_ex(
    wui_tk_widget *root,
    wui_tk_vec2i pos,
    wui_tk_scroll_hit *bar) {
    if (bar) {
        *bar = (wui_tk_scroll_hit){ 0 };
    }
    wui_tk_widget *modal = wui_tk_widget_modal(root);
    wui_tk_widget *hit = hit_tree(modal ? modal : root, pos, false, bar);
    return hit ? hit : modal;
}

wui_tk_widget *wui_tk_widget_hit_test_tree(wui_tk_widget *root, wui_tk_vec2i pos) {
    return wui_tk_widget_hit_test_ex(root, pos, NULL);
}

wui_tk_widget *wui_tk_widget_wheel_target(wui_tk_widget *root, wui_tk_vec2i pos) {
    wui_tk_widget *modal = wui_tk_widget_modal(root);
    return hit_tree(modal ? modal : root, pos, true, NULL);
}

static bool wants(const wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (!wui_tk_has_event(widget) && !widget->impl.event_fn) {
        return false;
    }
    return event->kind != WUI_TK_EVENT_KEY ||
           event->data.key.action != WUI_TK_UI_KEY_RELEASE ||
           widget->impl.event_fn != NULL ||
           (widget->ops && widget->ops->key_release);
}

static bool can_deliver(const wui_tk_widget *widget, const wui_tk_ui_event *event) {
    return event->kind == WUI_TK_EVENT_FOCUS_OUT || event->kind == WUI_TK_EVENT_CAPTURE_LOST ||
        event->kind == WUI_TK_EVENT_WINDOW_FOCUS || event->kind == WUI_TK_EVENT_DRAG_LEAVE ||
        (event->kind == WUI_TK_EVENT_POINTER && event->data.pointer.kind == WUI_TK_POINTER_LEAVE) ||
        !wui_tk_widget_is_disabled(widget);
}

bool wui_tk_widget_deliver(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (!widget || !event || widget->impl.destroyed || !wants(widget, event) ||
        !can_deliver(widget, event)) {
        return false;
    }
    bool key_release = event->kind == WUI_TK_EVENT_KEY &&
                       event->data.key.action == WUI_TK_UI_KEY_RELEASE;
    wui_tk_widget_watch watch;
    wui_tk_widget_watch_push(&watch, widget);
    bool handled = wui_tk_has_event(widget) && (!key_release || widget->ops->key_release) &&
                   wui_tk_custom_deliver(widget, event);
    /* A control updates its caret or style on focus changes. Its owner still
     * requires the notification to route commands to the focused control. */
    bool focus = event->kind == WUI_TK_EVENT_FOCUS_IN || event->kind == WUI_TK_EVENT_FOCUS_OUT;
    if ((!handled || focus) && watch.widget && widget->impl.event_fn) {
        handled |= widget->impl.event_fn(widget, event, widget->impl.event_userdata);
    }
    wui_tk_widget_watch_pop(&watch);
    return handled;
}

static bool bubble_to(
    wui_tk_widget *target,
    const wui_tk_widget *last,
    const wui_tk_ui_event *event) {
    if (!target || !event || target->impl.destroyed || !can_deliver(target, event)) {
        return false;
    }
    wui_tk_surface *surface = target->impl.surface;
    bool handled = false;
    wui_tk_widget_storage_enter();
    wui_tk_widget_watch target_watch, last_watch, next_watch;
    wui_tk_widget_watch_push(&target_watch, target);
    wui_tk_widget_watch_push(&last_watch, (last && !last->impl.destroyed) ? last : NULL);
    wui_tk_widget_watch_push(&next_watch, NULL);
    for (wui_tk_widget *w = target; w;) {
        wui_tk_widget *parent = w->parent && !w->parent->impl.destroyed ? w->parent : NULL;
        next_watch.widget = parent;
        if (w->impl.surface == surface && wui_tk_widget_deliver(w, event)) {
            handled = true;
            break;
        }
        if (w == last || !target_watch.widget || target->impl.surface != surface) {
            break;
        }
        if (last && (!last_watch.widget || last->impl.surface != surface)) {
            break;
        }
        w = next_watch.widget ? parent : NULL;
    }
    wui_tk_widget_watch_pop(&next_watch);
    wui_tk_widget_watch_pop(&last_watch);
    wui_tk_widget_watch_pop(&target_watch);
    wui_tk_widget_storage_leave();
    return handled;
}

bool wui_tk_widget_bubble(wui_tk_widget *target, const wui_tk_ui_event *event) {
    return bubble_to(target, NULL, event);
}

bool wui_tk_widget_bubble_to(
    wui_tk_widget *target,
    const wui_tk_widget *last,
    const wui_tk_ui_event *event) {
    return bubble_to(target, last, event);
}

bool wui_tk_widget_route_pointer(wui_tk_widget *root, const wui_tk_ui_event *event) {
    if (!root || !event || event->kind != WUI_TK_EVENT_POINTER || !wui_tk_widget_visible(root)) {
        return false;
    }
    wui_tk_widget *modal = wui_tk_widget_modal(root);
    wui_tk_widget *target = wui_tk_widget_hit_test_tree(root, event->data.pointer.pos);
    wui_tk_widget *stop = (modal && target && wui_tk_widget_is_ancestor(modal, target))
        ? modal : root;
    return bubble_to(target, stop, event);
}

bool wui_tk_widget_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (!widget || !event || widget->impl.destroyed) {
        return false;
    }
    if (event->kind == WUI_TK_EVENT_POINTER) {
        wui_tk_widget *modal = wui_tk_widget_modal(widget);
        wui_tk_widget *target = wui_tk_widget_hit_test_tree(widget, event->data.pointer.pos);
        wui_tk_widget *stop = (modal && target && wui_tk_widget_is_ancestor(modal, target))
            ? modal : NULL;
        return wui_tk_widget_bubble_to(target, stop, event);
    }
    wui_tk_widget *modal = wui_tk_widget_modal(widget);
    return wui_tk_widget_bubble(modal ? modal : widget, event);
}

uint64_t wui_tk_widget_tick(wui_tk_widget *widget, uint64_t now_ms) {
    if (!widget || widget->impl.destroyed || widget->impl.hidden ||
        (widget->impl.invalidation & WUI_TK_WIDGET_SUBTREE_TICK) == 0u) {
        return 0u;
    }
    bool has_tick = (widget->ops && widget->ops->tick != NULL);
    uint64_t next = has_tick ? widget->ops->tick(widget, now_ms) : 0u;
    widget->impl.deadline = next;
    wui_tk_widget *c = widget->first_child;
    while (!widget->impl.destroyed && c) {
        wui_tk_widget *following = c->next_sibling;
        if ((c->impl.invalidation & WUI_TK_WIDGET_SUBTREE_TICK) != 0u) {
            if (!c->impl.hidden) {
                uint64_t child = wui_tk_widget_tick(c, now_ms);
                if (child && (!next || child < next)) {
                    next = child;
                }
            }
            if ((c->impl.invalidation & WUI_TK_WIDGET_SUBTREE_TICK) != 0u) {
                has_tick = true;
            }
        }
        c = following;
    }
    if (!widget->impl.destroyed && !has_tick) {
        for (wui_tk_widget *k = widget->first_child; k; k = k->next_sibling) {
            if ((k->impl.invalidation & WUI_TK_WIDGET_SUBTREE_TICK) != 0u) {
                has_tick = true;
                break;
            }
        }
        if (!has_tick) {
            widget->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_SUBTREE_TICK;
        }
    }
    return next;
}

/* Step at <= 4 ms so style transitions wake before the next refresh on
 * high-refresh displays (100/120/144/240 Hz) instead of quantizing to 50/40 FPS. */
#define UI_STYLE_ANIM_STEP_MS 4u

static wui_tk_color style_channel(const wui_tk_css_style *style, wui_tk_style_channel ch) {
    switch (ch) {
    case WUI_TK_STYLE_CHANNEL_BORDER: return style->border_color;
    case WUI_TK_STYLE_CHANNEL_TEXT: return style->text_color;
    case WUI_TK_STYLE_CHANNEL_BG:
    default: return style->bg_color;
    }
}

static void style_channel_set(
    wui_tk_css_style *style,
    wui_tk_style_channel ch,
    wui_tk_color color) {
    switch (ch) {
    case WUI_TK_STYLE_CHANNEL_BORDER: style->border_color = color; break;
    case WUI_TK_STYLE_CHANNEL_TEXT: style->text_color = color; break;
    case WUI_TK_STYLE_CHANNEL_BG:
    default: style->bg_color = color; break;
    }
}

uint64_t wui_tk_widget_animate_style(wui_tk_widget *widget, uint64_t now_ms) {
    if (!widget || widget->impl.destroyed ||
        (widget->impl.invalidation & WUI_TK_WIDGET_SUBTREE_STYLE_ANIM) == 0u) {
        return 0u;
    }
    uint64_t next = 0u;
    wui_tk_css_style *style = &widget->style;
    wui_tk_widget_style_anim *a = &widget->impl.style_anim;
    uint32_t duration = 0u;
    if ((style->has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) != 0u &&
        isfinite(style->transition_duration) &&
        style->transition_duration >= 1.0f) {
        duration = style->transition_duration >= 4294967296.0f
            ? UINT32_MAX
            : (uint32_t)style->transition_duration;
    }
    if (duration == 0u) {
        a->valid = false;
        a->target_dirty = false;
    } else {
        float opacity = wui_tk_css_effective_opacity(style);
        bool changed = a->target_dirty;
        a->target_dirty = false;
        if (!a->valid) {
            for (int i = 0; i < WUI_TK_STYLE_CHANNEL_COUNT; i++) {
                wui_tk_color c = style_channel(style, (wui_tk_style_channel)i);
                a->from[i] = a->to[i] = a->current[i] = c;
            }
            a->opacity_from = a->opacity_to = a->opacity_current = opacity;
            a->start_ms = now_ms;
            a->valid = true;
        } else {
            for (int i = 0; i < WUI_TK_STYLE_CHANNEL_COUNT; i++) {
                if (!wui_tk_color_eq(a->current[i], style_channel(style, (wui_tk_style_channel)i))) {
                    changed = true;
                }
            }
            if ((style->has_flags & WUI_TK_CSS_HAS_OPACITY) != 0u &&
                a->opacity_current != style->opacity) {
                changed = true;
            }
            if (changed) {
                for (int i = 0; i < WUI_TK_STYLE_CHANNEL_COUNT; i++) {
                    a->from[i] = a->current[i];
                    a->to[i] = style_channel(style, (wui_tk_style_channel)i);
                }
                a->opacity_from = a->opacity_current;
                a->opacity_to = opacity;
                a->start_ms = now_ms;
            }
        }
        a->duration_ms = duration;
        bool settled = (style->has_flags & WUI_TK_CSS_HAS_OPACITY) == 0u ||
                       a->opacity_from == a->opacity_to;
        for (int i = 0; i < WUI_TK_STYLE_CHANNEL_COUNT; i++) {
            if (!wui_tk_color_eq(a->from[i], a->to[i])) {
                settled = false;
                break;
            }
        }
        if (!settled) {
            float progress = 1.0f;
            if (now_ms < a->start_ms) {
                progress = 0.0f;
            } else if (now_ms - a->start_ms < a->duration_ms) {
                progress = (float)(now_ms - a->start_ms) / (float)a->duration_ms;
            }
            float eased = wui_tk_easing_eval(WUI_TK_EASING_EASE_OUT_CUBIC, progress);
            for (int i = 0; i < WUI_TK_STYLE_CHANNEL_COUNT; i++) {
                a->current[i] = wui_tk_color_lerp(a->from[i], a->to[i], eased);
                style_channel_set(style, (wui_tk_style_channel)i, a->current[i]);
            }
            a->opacity_current = a->opacity_from + (a->opacity_to - a->opacity_from) * eased;
            if ((style->has_flags & WUI_TK_CSS_HAS_OPACITY) != 0u) {
                style->opacity = a->opacity_current;
            }
            if (progress < 1.0f) {
                uint64_t end_ms = a->start_ms + a->duration_ms;
                uint64_t step_ms = now_ms + UI_STYLE_ANIM_STEP_MS;
                next = step_ms < end_ms ? step_ms : end_ms;
            } else {
                for (int i = 0; i < WUI_TK_STYLE_CHANNEL_COUNT; i++) {
                    a->from[i] = a->to[i];
                }
                a->opacity_from = a->opacity_to;
            }
        }
    }

    bool keep_bit = (next != 0u);
    for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        if ((c->impl.invalidation & WUI_TK_WIDGET_SUBTREE_STYLE_ANIM) != 0u) {
            uint64_t child = wui_tk_widget_animate_style(c, now_ms);
            if (child && (!next || child < next)) {
                next = child;
            }
            if ((c->impl.invalidation & WUI_TK_WIDGET_SUBTREE_STYLE_ANIM) != 0u) {
                keep_bit = true;
            }
        }
    }
    if (!keep_bit) {
        widget->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_SUBTREE_STYLE_ANIM;
    }
    return next;
}

void wui_tk_widget_invalidate_flags(wui_tk_widget *widget, uint32_t flags) {
    if (!widget || widget->impl.destroyed || flags == WUI_TK_WIDGET_INVALIDATE_NONE) {
        return;
    }
    if ((flags & WUI_TK_WIDGET_INVALIDATE_MEASURE) != 0u) {
        flags |= WUI_TK_WIDGET_INVALIDATE_LAYOUT;
        wui_tk_widget_forget_measurements(widget);
    }
    uint8_t mask = (uint8_t)(flags & (WUI_TK_WIDGET_INVALIDATE_MEASURE | WUI_TK_WIDGET_INVALIDATE_LAYOUT));
    if ((widget->style.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) != 0u ||
        widget->impl.style_anim.valid) {
        const wui_tk_widget_style_anim *a = &widget->impl.style_anim;
        bool needs_anim = !a->valid || a->target_dirty ||
            (widget->style.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) == 0u ||
            widget->style.transition_duration < 1.0f ||
            !wui_tk_color_eq(a->current[WUI_TK_STYLE_CHANNEL_BG], widget->style.bg_color) ||
            !wui_tk_color_eq(a->current[WUI_TK_STYLE_CHANNEL_BORDER], widget->style.border_color) ||
            !wui_tk_color_eq(a->current[WUI_TK_STYLE_CHANNEL_TEXT], widget->style.text_color) ||
            ((widget->style.has_flags & WUI_TK_CSS_HAS_OPACITY) != 0u &&
             a->opacity_current != widget->style.opacity);
        if (needs_anim) {
            mask |= WUI_TK_WIDGET_SUBTREE_STYLE_ANIM;
        }
    }
    bool visible = true;
    for (wui_tk_widget *p = widget; p; p = p->parent) {
        p->impl.invalidation |= mask;
        if (p->impl.hidden) {
            visible = false;
        }
    }
    if (visible && widget->impl.surface) {
        wui_tk_surface_request_frame(widget->impl.surface);
    }
}

void wui_tk_widget_invalidate(wui_tk_widget *widget) {
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_MEASURE);
}

const wui_tk_css_sheet *wui_tk_widget_sheet(const wui_tk_widget *widget) {
    const wui_tk_surface *surface = wui_tk_widget_surface(widget);
    return surface ? wui_tk_style_context_sheet(&surface->impl.style)
                   : wui_tk_css_default_sheet();
}

void wui_tk_widget_destroy(wui_tk_widget *widget) {
    if (!widget || widget->impl.destroyed) {
        return;
    }
    wui_tk_widget_storage_enter();
    wui_tk_widget_forget_measurements(widget);
    widget->impl.destroyed = true;
    for (wui_tk_widget_watch *watch = g_widget_watch; watch; watch = watch->previous) {
        if (watch->widget == widget) {
            watch->widget = NULL;
        }
    }
    if (widget->parent) {
        (void)wui_tk_widget_remove_child(widget->parent, widget);
    } else {
        wui_tk_widget_detach(widget);
    }
    while (widget->first_child) {
        wui_tk_widget *child = widget->first_child;
        (void)wui_tk_widget_remove_child(widget, child);
        wui_tk_widget_destroy(child);
    }
    if (widget->ops && widget->ops->destroy) {
        widget->ops->destroy(widget);
    }
    void (*observer)(wui_tk_widget *, void *) = widget->impl.destroy_observer;
    void *observer_userdata = widget->impl.destroy_observer_userdata;
    widget->impl.destroy_observer = NULL;
    widget->impl.destroy_observer_userdata = NULL;
    if (observer) {
        observer(widget, observer_userdata);
    }
    wui_tk_widget_part_cache_free(widget);
    wui_tk_widget_scroll_free(widget);
    free_owned_identity(widget);
    free(widget->impl.accessible_name);
    widget->impl.accessible_name = NULL;
    free(widget->impl.accessible_description);
    widget->impl.accessible_description = NULL;
    free(widget->impl.tooltip);
    widget->impl.tooltip = NULL;
    if (widget->impl.owns_storage) {
        /* Reuse the cleared observer slot so dispatch can still inspect the tree links. */
        widget->impl.destroy_observer_userdata = g_widget_storage_retired;
        g_widget_storage_retired = widget;
    }
    wui_tk_widget_storage_leave();
}

wui_tk_rect2i wui_tk_widget_bounds(const wui_tk_widget *widget) {
    return widget ? widget->bounds : wui_tk_rect2i_make(0, 0, 0, 0);
}

const wui_tk_css_style *wui_tk_widget_style(const wui_tk_widget *widget) {
    return widget ? &widget->style : NULL;
}
