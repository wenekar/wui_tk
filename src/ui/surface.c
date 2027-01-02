/* Retained UI surface: overlays, modal focus stack, DND hover, key capture, tick, and scene build. */

#include "ui_internal.h"
#include "font/spi/scene_text.h"
#include "wui_tk/css.h"
#include "wui_tk/input.h"
#include "wui_tk/scene.h"
#include "wui_tk/session_spi.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

static uint64_t sooner(uint64_t a, uint64_t b) {
    if (!a) return b;
    if (!b) return a;
    return a < b ? a : b;
}

void wui_tk_surface_init(
    wui_tk_surface *surface,
    const wui_tk_surface_host *host,
    void *host_userdata) {
    if (!surface) {
        return;
    }
    memset(surface, 0, sizeof(*surface));
    if (host) {
        surface->impl.host = *host;
    }
    if (host_userdata) {
        surface->impl.host.userdata = host_userdata;
    }
    surface->impl.palette = wui_tk_palette_preset(WUI_TK_THEME_DARK);
    surface->impl.metrics = wui_tk_metrics_default(1.0f);
    wui_tk_style_context_init(&surface->impl.style);
}

wui_tk_surface *wui_tk_surface_create(const wui_tk_surface_host *host) {
    wui_tk_surface *surface = (wui_tk_surface *)calloc(1u, sizeof(*surface));
    if (!surface) {
        return NULL;
    }
    wui_tk_surface_init(surface, host, NULL);
    surface->impl.owns_storage = true;
    return surface;
}

bool wui_tk_surface_can_copy(const wui_tk_surface *surface) {
    return surface && (surface->impl.host.try_copy_text || surface->impl.host.copy_text);
}

bool wui_tk_surface_can_paste(const wui_tk_surface *surface) {
    return surface && surface->impl.host.paste_text != NULL;
}

bool wui_tk_surface_copy_text(wui_tk_surface *surface, const char *text) {
    if (!text || !wui_tk_surface_can_copy(surface)) {
        return false;
    }
    const wui_tk_surface_host *host = &surface->impl.host;
    if (host->try_copy_text) {
        return host->try_copy_text(host->userdata, text);
    }
    host->copy_text(host->userdata, wui_tk_cstr(text));
    return true;
}

static bool request_paste(wui_tk_surface *surface, void (*request)(void *)) {
    if (!request) {
        return false;
    }
    if (surface->impl.paste_count == surface->impl.paste_cap) {
        if (surface->impl.paste_cap > SIZE_MAX / sizeof(wui_tk_widget *) / 2u) {
            return false;
        }
        size_t cap = surface->impl.paste_cap ? surface->impl.paste_cap * 2u : 4u;
        wui_tk_widget **targets = realloc(surface->impl.paste_targets, cap * sizeof(*targets));
        if (!targets) {
            return false;
        }
        surface->impl.paste_targets = targets;
        surface->impl.paste_cap = cap;
    }
    surface->impl.paste_targets[surface->impl.paste_count++] = surface->impl.focused;
    request(surface->impl.host.userdata);
    return true;
}

static void cancel_paste(wui_tk_surface *surface, const wui_tk_widget *widget) {
    /* Keep the slot until its reply arrives so it cannot reach another target. */
    for (size_t i = 0; i < surface->impl.paste_count; ++i) {
        if (wui_tk_widget_is_ancestor(widget, surface->impl.paste_targets[i])) {
            surface->impl.paste_targets[i] = NULL;
        }
    }
}

void wui_tk_widget_cancel_paste(wui_tk_widget *widget) {
    wui_tk_surface *surface = wui_tk_widget_surface(widget);
    if (surface) {
        cancel_paste(surface, widget);
    }
}

bool wui_tk_widget_paste_pending(const wui_tk_widget *widget) {
    const wui_tk_surface *surface = wui_tk_widget_surface(widget);
    for (size_t i = 0; surface && i < surface->impl.paste_count; ++i) {
        if (surface->impl.paste_targets[i] == widget) {
            return true;
        }
    }
    return false;
}

bool wui_tk_surface_paste_text(wui_tk_surface *surface) {
    return surface && surface->impl.focused && request_paste(surface, surface->impl.host.paste_text);
}

bool wui_tk_surface_can_copy_primary(const wui_tk_surface *surface) {
    return surface && surface->impl.host.copy_primary != NULL;
}

bool wui_tk_surface_can_paste_primary(const wui_tk_surface *surface) {
    return surface && surface->impl.host.paste_primary != NULL;
}

bool wui_tk_surface_copy_primary(wui_tk_surface *surface, const char *text) {
    if (!surface || !text || !surface->impl.host.copy_primary) {
        return false;
    }
    surface->impl.host.copy_primary(surface->impl.host.userdata, wui_tk_cstr(text));
    return true;
}

bool wui_tk_surface_paste_primary(wui_tk_surface *surface) {
    return surface && request_paste(surface, surface->impl.host.paste_primary);
}

bool wui_tk_surface_set_text_input(
    wui_tk_surface *surface,
    const wui_tk_text_input *input) {
    if (!surface || !surface->impl.host.set_text_input) {
        return false;
    }
    surface->impl.host.set_text_input(surface->impl.host.userdata, input);
    return true;
}

bool wui_tk_surface_open_url(wui_tk_surface *surface, const char *target) {
    if (!surface || !target || !*target || !surface->impl.host.open_url) {
        return false;
    }
    surface->impl.host.open_url(surface->impl.host.userdata, target);
    return true;
}

uint32_t wui_tk_surface_double_click_interval_ms(const wui_tk_surface *surface) {
    if (!surface || !surface->impl.host.double_click_interval_ms) {
        return WUI_TK_DOUBLE_CLICK_FALLBACK_MS;
    }
    return surface->impl.host.double_click_interval_ms(surface->impl.host.userdata);
}

void wui_tk_surface_request_frame(wui_tk_surface *surface) {
    if (!surface) {
        return;
    }
    /* A dispatch can change the frame that an earlier event already requested. */
    if (surface->impl.timing && surface->impl.timing->dispatch) {
        wui_tk_session_note_redraw(surface->impl.timing);
    }
    if (surface->impl.frame_requested) {
        return;
    }
    surface->impl.frame_requested = true;
    if (surface->impl.host.request_frame) {
        surface->impl.host.request_frame(surface->impl.host.userdata);
    }
}

bool wui_tk_surface_frame_pending(const wui_tk_surface *surface) {
    return surface && surface->impl.frame_requested;
}

static bool post_push(wui_tk_surface *surface, wui_tk_post_fn fn, void *userdata) {
    if (surface->impl.post_count == surface->impl.post_cap) {
        size_t cap = surface->impl.post_cap ? surface->impl.post_cap * 2u : 4u;
        wui_tk_surface_post_entry *grown = (wui_tk_surface_post_entry *)realloc(
            surface->impl.post, cap * sizeof(*grown));
        if (!grown) {
            return false;
        }
        surface->impl.post = grown;
        surface->impl.post_cap = cap;
    }
    wui_tk_surface_post_entry *slot = &surface->impl.post[surface->impl.post_count++];
    slot->fn = fn;
    slot->userdata = userdata;
    return true;
}

bool wui_tk_surface_post(wui_tk_surface *surface, wui_tk_post_fn fn, void *userdata) {
    if (!fn) {
        return false;
    }
    if (!surface) {
        fn(NULL, userdata);
        return true;
    }
    if (!surface->impl.busy) {
        fn(surface, userdata);
        return true;
    }
    return post_push(surface, fn, userdata);
}

/* A post can finish a surface and free its enclosing window. Keep cancellation
 * state on the UI thread's stack, including across nested dispatches. */
struct post_drain {
    wui_tk_surface *surface;
    struct post_drain *previous;
};

static _Thread_local struct post_drain *g_post_drain;

static void run_posts(wui_tk_surface *surface, wui_tk_surface_post_entry *posts, size_t count) {
    if (!count) {
        return;
    }
    struct post_drain drain = { surface, g_post_drain };
    g_post_drain = &drain;
    for (size_t i = 0u; i < count && drain.surface; i++) {
        posts[i].fn(drain.surface, posts[i].userdata);
    }
    g_post_drain = drain.previous;
    free(posts);
}

bool wui_tk_surface_begin_work(wui_tk_surface *surface) {
    if (!surface || surface->impl.busy) {
        return false;
    }
    surface->impl.busy = true;
    wui_tk_widget_storage_enter();
    return true;
}

void wui_tk_surface_end_work(wui_tk_surface *surface) {
    surface->impl.busy = false;
    wui_tk_surface_post_entry *posts = surface->impl.post;
    size_t count = surface->impl.post_count;
    surface->impl.post = NULL;
    surface->impl.post_count = 0u;
    surface->impl.post_cap = 0u;
    run_posts(surface, posts, count);
    wui_tk_widget_storage_leave();
}

bool wui_tk_surface_take_frame_request(wui_tk_surface *surface) {
    if (!surface) {
        return false;
    }
    bool pending = surface->impl.frame_requested;
    surface->impl.frame_requested = false;
    return pending;
}

static wui_tk_constraints viewport_constraints(const wui_tk_surface *s) {
    wui_tk_constraints c = { 0 };
    c.max = s->impl.viewport;
    return c;
}

static bool overlay_live(const wui_tk_widget *overlay) {
    return overlay && !overlay->impl.destroyed && !overlay->impl.hidden;
}

static void drop_overlay_at(wui_tk_surface *surface, size_t index) {
    if (index >= surface->impl.overlay_count) {
        return;
    }
    for (size_t i = index; i + 1u < surface->impl.overlay_count; i++) {
        surface->impl.overlays[i] = surface->impl.overlays[i + 1u];
    }
    surface->impl.overlay_count--;
    surface->impl.overlays[surface->impl.overlay_count] = NULL;
}

bool wui_tk_surface_drop_overlay(wui_tk_surface *surface, wui_tk_widget *overlay) {
    if (!surface || !overlay) {
        return false;
    }
    for (size_t i = 0u; i < surface->impl.overlay_count; i++) {
        if (surface->impl.overlays[i] == overlay) {
            drop_overlay_at(surface, i);
            return true;
        }
    }
    return false;
}

static bool overlay_push(wui_tk_surface *surface, wui_tk_widget *overlay) {
    if (surface->impl.overlay_count == surface->impl.overlay_cap) {
        size_t cap = surface->impl.overlay_cap ? surface->impl.overlay_cap * 2u : 4u;
        wui_tk_widget **grown = (wui_tk_widget **)realloc(
            surface->impl.overlays, cap * sizeof(*grown));
        if (!grown) {
            return false;
        }
        surface->impl.overlays = grown;
        surface->impl.overlay_cap = cap;
    }
    surface->impl.overlays[surface->impl.overlay_count++] = overlay;
    return true;
}

static void prepare(wui_tk_surface *surface);

/* Focus and frame callbacks can post a window close. A nested change leaves
 * preparation and the post queue to the outer operation. */
static void end_attachment_change(wui_tk_surface *surface, bool outer, bool needs_prepare) {
    if (outer && needs_prepare) {
        prepare(surface);
    }
    wui_tk_surface_request_frame(surface);
    if (outer) {
        wui_tk_surface_end_work(surface);
    }
}

static bool can_attach(const wui_tk_widget *widget) {
    return widget && !widget->impl.destroyed && !widget->parent && !widget->impl.surface;
}

bool wui_tk_surface_add_overlay(wui_tk_surface *surface, wui_tk_widget *overlay) {
    if (!surface || !can_attach(overlay) || !overlay_push(surface, overlay)) {
        return false;
    }
    bool outer = wui_tk_surface_begin_work(surface);
    wui_tk_widget_attach(overlay, surface);
    wui_tk_widget_invalidate_flags(overlay, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    wui_tk_surface_sync_modal(surface);
    end_attachment_change(surface, outer, true);
    return true;
}

static void detach_tree(wui_tk_surface *surface) {
    while (surface->impl.overlay_count || surface->impl.root) {
        wui_tk_widget *top = surface->impl.overlay_count
            ? surface->impl.overlays[surface->impl.overlay_count - 1u]
            : surface->impl.root;
        wui_tk_widget_detach(top);
    }
}

static void clear_surface_refs(wui_tk_surface *surface) {
    surface->impl.focused = NULL;
    surface->impl.captured = NULL;
    surface->impl.hovered = NULL;
    surface->impl.drop_hover = (wui_tk_drop_hover){ 0 };
    surface->impl.modal = NULL;
    surface->impl.focus_count = 0u;
    surface->impl.default_focus = NULL;
    surface->impl.context_target = NULL;
    surface->impl.last_press_widget = NULL;
    surface->impl.last_press_button = 0u;
    surface->impl.scroll_hover = NULL;
    surface->impl.scroll_drag = NULL;
    surface->impl.reveal = NULL;
}

bool wui_tk_surface_remove_overlay(wui_tk_surface *surface, wui_tk_widget *overlay) {
    if (!wui_tk_surface_drop_overlay(surface, overlay)) {
        return false;
    }
    bool outer = wui_tk_surface_begin_work(surface);
    wui_tk_widget_detach(overlay);
    wui_tk_surface_sync_modal(surface);
    end_attachment_change(surface, outer, true);
    return true;
}

size_t wui_tk_surface_overlay_count(const wui_tk_surface *surface) {
    return surface ? surface->impl.overlay_count : 0u;
}

wui_tk_widget *wui_tk_surface_overlay_at(const wui_tk_surface *surface, size_t index) {
    return (surface && index < surface->impl.overlay_count)
        ? surface->impl.overlays[index]
        : NULL;
}

static void measure_overlays(wui_tk_surface *surface) {
    wui_tk_rect2i viewport = wui_tk_rect2i_from_pos_size(
        wui_tk_vec2i_make(0, 0), surface->impl.viewport);
    for (size_t i = surface->impl.overlay_count; i > 0u; i--) {
        if (i > surface->impl.overlay_count) {
            continue;
        }
        wui_tk_widget *overlay = surface->impl.overlays[i - 1u];
        if (!overlay_live(overlay)) {
            continue;
        }
        if ((overlay->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_MEASURE) != 0u) {
            (void)wui_tk_widget_measure(overlay, viewport_constraints(surface));
        }
        wui_tk_widget_place_child(overlay, viewport);
    }
    wui_tk_surface_tooltip_layout(surface);
}

static void measure_and_layout(wui_tk_surface *surface) {
    wui_tk_widget *root = surface->impl.root;
    if (!root) {
        measure_overlays(surface);
        return;
    }
    if ((root->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_MEASURE) != 0u) {
        (void)wui_tk_widget_measure(root, viewport_constraints(surface));
    }
    if ((root->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_MEASURE) != 0u) {
        measure_overlays(surface);
        wui_tk_surface_request_frame(surface);
        return;
    }
    wui_tk_vec2i size = surface->impl.viewport;
    if ((root->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_LAYOUT) != 0u &&
        size.x > 0 && size.y > 0) {
        wui_tk_widget_layout(root, wui_tk_rect2i_from_pos_size(wui_tk_vec2i_make(0, 0), size));
    }
    measure_overlays(surface);
}

static bool sync_widget_state_pseudo(wui_tk_surface *surface, wui_tk_widget *widget) {
    if (!widget || widget->impl.destroyed) {
        return false;
    }
    unsigned current = widget->impl.style_pseudo;
    unsigned own = current & ~(unsigned)widget->impl.style_pseudo_auto;
    unsigned bits = 0u;
    if (widget->impl.surface == surface) {
        /* The stylesheet syntax has no :not(), so a :hover rule cannot exclude
           disabled controls; a disabled widget therefore never takes the hover
           state from the pointer. */
        if (surface->impl.hovered && (own & WUI_TK_CSS_PSEUDO_DISABLED) == 0u &&
            !wui_tk_widget_is_disabled(widget) &&
            wui_tk_widget_is_ancestor(widget, surface->impl.hovered)) {
            bits |= WUI_TK_CSS_PSEUDO_HOVER;
        }
        if (surface->impl.focused && wui_tk_widget_is_ancestor(widget, surface->impl.focused)) {
            bits |= WUI_TK_CSS_PSEUDO_FOCUS;
        }
        if (wui_tk_widget_focus_visible(widget)) {
            bits |= WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE;
        }
    }
    unsigned next = own | bits;
    widget->impl.style_pseudo_auto = (uint16_t)bits;
    if (next == current) {
        return false;
    }
    wui_tk_widget_set_style_pseudo(widget, next);
    return !widget->impl.style_valid;
}

void wui_tk_surface_sync_pseudo_chain(wui_tk_surface *surface, wui_tk_widget *leaf) {
    if (!surface) {
        return;
    }
    for (wui_tk_widget *w = leaf; w; w = w->parent) {
        (void)sync_widget_state_pseudo(surface, w);
    }
}

static bool subtree_needs_style_apply(
    const wui_tk_style_context *ctx,
    const wui_tk_widget *root) {
    if (!root) {
        return false;
    }
    uint64_t generation = wui_tk_style_context_generation(ctx);
    return !root->impl.style_valid ||
           root->impl.style_generation != generation ||
           !wui_tk_css_scale_eq(&root->style_scale, &ctx->scale) ||
           root->impl.inherited_font_key != 0u ||
           (root->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_SUBTREE_STYLE) != 0u;
}

/* Returns the style whose font properties overlay inherits: the style of its owner widget
 * on the same surface, such as the dropdown that opened it, or the style of the root. */
static const wui_tk_css_style *overlay_font_parent(
    const wui_tk_surface *surface,
    const wui_tk_widget *overlay) {
    const wui_tk_widget *owner = overlay->impl.style_owner;
    if (!owner || owner->impl.destroyed || owner->impl.surface != surface) {
        owner = surface->impl.root;
    }
    return (owner && owner->impl.style_valid) ? &owner->style : NULL;
}

static void apply_overlay_styles(wui_tk_surface *surface, wui_tk_widget *overlay) {
    wui_tk_style_context_apply_inherit(
        &surface->impl.style, overlay, overlay_font_parent(surface, overlay));
}

/* Restyles each live overlay in the order the overlays were added, then the visible tooltip,
 * which has no owner widget and so inherits the font properties of the root. The pass has no
 * subtree_needs_style_apply() guard, because that guard checks only the widget's own style
 * state and so misses a font change of the owner or root made through a class or
 * pseudo-class change. apply_widget_subtree() detects that change through the inherited font key, and it
 * returns early when the key, the style generation, and the scale are unchanged and no
 * descendant needs a restyle. Styling in adding order lets the popup of a dropdown that sits
 * in an earlier overlay inherit the font that the dropdown receives in the same pass. */
static void apply_overlay_and_tooltip_styles(wui_tk_surface *surface) {
    for (size_t i = 0u; i < surface->impl.overlay_count; i++) {
        wui_tk_widget *overlay = surface->impl.overlays[i];
        if (overlay && !overlay->impl.destroyed) {
            apply_overlay_styles(surface, overlay);
        }
    }
    wui_tk_widget *tooltip = wui_tk_surface_tooltip_widget(surface);
    if (tooltip) {
        apply_overlay_styles(surface, tooltip);
    }
}

static void apply_dirty_styles(wui_tk_surface *surface) {
    if (surface->impl.root &&
        subtree_needs_style_apply(&surface->impl.style, surface->impl.root)) {
        wui_tk_style_context_apply(&surface->impl.style, surface->impl.root);
    }
    apply_overlay_and_tooltip_styles(surface);
}

static void animate_styles(wui_tk_surface *surface) {
    uint64_t next = 0u;
    /* Sync only the active hovered and focused ancestor chains rather than
       walking the entire tree; state transitions already clear retired chains. */
    wui_tk_surface_sync_pseudo_chain(surface, surface->impl.hovered);
    if (surface->impl.focused != surface->impl.hovered) {
        wui_tk_surface_sync_pseudo_chain(surface, surface->impl.focused);
    }
    if (surface->impl.root) {
        if (subtree_needs_style_apply(&surface->impl.style, surface->impl.root)) {
            wui_tk_style_context_apply(&surface->impl.style, surface->impl.root);
        }
        next = wui_tk_widget_animate_style(surface->impl.root, surface->impl.now_ms);
    }
    apply_overlay_and_tooltip_styles(surface);
    for (size_t i = 0u; i < surface->impl.overlay_count; i++) {
        wui_tk_widget *overlay = surface->impl.overlays[i];
        if (!overlay || overlay->impl.destroyed) {
            continue;
        }
        uint64_t child = wui_tk_widget_animate_style(overlay, surface->impl.now_ms);
        if (child && (!next || child < next)) {
            next = child;
        }
    }
    wui_tk_widget *tooltip = wui_tk_surface_tooltip_widget(surface);
    if (tooltip) {
        next = sooner(next, wui_tk_widget_animate_style(tooltip, surface->impl.now_ms));
    }
    surface->impl.anim_deadline = next;
}

static void prepare_overlays(wui_tk_surface *surface) {
    /* Topmost first, because a prepare callback can remove its own overlay, as the popup of
       a dropdown that left the tree does. The count check skips slots that a callback
       emptied by removing more than one overlay. */
    for (size_t i = surface->impl.overlay_count; i > 0u; i--) {
        if (i <= surface->impl.overlay_count) {
            wui_tk_widget_prepare(surface->impl.overlays[i - 1u]);
        }
    }
    apply_overlay_and_tooltip_styles(surface);
}

static void invalidate_text(wui_tk_surface *surface) {
    wui_tk_style_context_touch(&surface->impl.style);
    if (surface->impl.root) {
        wui_tk_widget_invalidate_flags(surface->impl.root, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    }
    for (size_t i = 0u; i < surface->impl.overlay_count; i++) {
        wui_tk_widget_invalidate_flags(surface->impl.overlays[i], WUI_TK_WIDGET_INVALIDATE_MEASURE);
    }
    wui_tk_widget *tooltip = wui_tk_surface_tooltip_widget(surface);
    if (tooltip) {
        wui_tk_widget_invalidate_flags(tooltip, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    }
    wui_tk_surface_request_frame(surface);
}

/* A layout epoch change can change every text measurement, so it restyles the whole
 * surface: the new style generation re-measures every widget and refreshes the
 * font-dependent state that widgets compute in their style_changed callbacks. The full font
 * epoch also changes on device pixel ratio switches and glyph atlas changes, which surfaces
 * that share a session at different ratios cause on every frame. */
static void sync_font_epoch(wui_tk_surface *surface) {
    if (!surface->impl.fonts) {
        return;
    }
    uint64_t epoch = wui_tk_ui_font_epoch(surface->impl.fonts);
    if (epoch == surface->impl.font_epoch) {
        return;
    }
    surface->impl.font_epoch = epoch;
    invalidate_text(surface);
}

static void prepare(wui_tk_surface *surface) {
    sync_font_epoch(surface);
    wui_tk_surface_tooltip_prepare(surface);
    wui_tk_widget *root = surface->impl.root;
    if (!root) {
        prepare_overlays(surface);
        measure_and_layout(surface);
        animate_styles(surface);
        wui_tk_surface_sync_modal(surface);
        return;
    }
    wui_tk_widget_prepare(root);
    if (subtree_needs_style_apply(&surface->impl.style, root)) {
        wui_tk_style_context_apply(&surface->impl.style, root);
    }
    prepare_overlays(surface);
    root = surface->impl.root;
    if (!root) {
        measure_and_layout(surface);
        animate_styles(surface);
        return;
    }
    measure_and_layout(surface);
    wui_tk_scroll_flush_reveal(surface);
    animate_styles(surface);
    wui_tk_surface_sync_modal(surface);
}

void wui_tk_surface_prepare(wui_tk_surface *surface) {
    if (!wui_tk_surface_begin_work(surface)) {
        return;
    }
    prepare(surface);
    wui_tk_surface_end_work(surface);
}

bool wui_tk_surface_set_root(wui_tk_surface *surface, wui_tk_widget *root) {
    if (!surface || (root && surface->impl.root != root && !can_attach(root))) {
        return false;
    }
    bool outer = wui_tk_surface_begin_work(surface);
    if (surface->impl.root != root) {
        detach_tree(surface);
        clear_surface_refs(surface);
        wui_tk_surface_tooltip_cancel(surface);
        /* A focus callback on the retiring tree can attach or destroy the new root. */
        if (root && !can_attach(root)) {
            end_attachment_change(surface, outer, false);
            return false;
        }
    }
    surface->impl.root = root;
    if (root) {
        wui_tk_widget_attach(root, surface);
        wui_tk_widget_invalidate_flags(root, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    }
    end_attachment_change(surface, outer, root != NULL);
    return true;
}

wui_tk_widget *wui_tk_surface_root(const wui_tk_surface *surface) {
    return surface ? surface->impl.root : NULL;
}

void wui_tk_surface_set_sheet(wui_tk_surface *surface, const wui_tk_css_sheet *sheet) {
    if (!surface) {
        return;
    }
    wui_tk_style_context_set_sheet(&surface->impl.style, sheet);
    if (surface->impl.root) {
        wui_tk_widget_invalidate_flags(surface->impl.root, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    }
}

void wui_tk_surface_set_overlay_sheet(wui_tk_surface *surface, const wui_tk_css_sheet *sheet) {
    if (!surface) {
        return;
    }
    wui_tk_style_context_set_overlay_sheet(&surface->impl.style, sheet);
    if (surface->impl.root) {
        wui_tk_widget_invalidate_flags(surface->impl.root, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    }
}

void wui_tk_surface_set_theme(
    wui_tk_surface *surface,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics) {
    if (!surface) {
        return;
    }
    surface->impl.palette = palette ? *palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
    surface->impl.metrics = (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f)
        ? *metrics : wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);
    if (surface->impl.root) {
        wui_tk_widget_invalidate_flags(surface->impl.root, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    }
    wui_tk_surface_request_frame(surface);
}

void wui_tk_surface_set_fonts(wui_tk_surface *surface, wui_tk_font_session *fonts) {
    if (!surface || surface->impl.fonts == fonts) {
        return;
    }
    surface->impl.fonts = fonts;
    surface->impl.font_epoch = wui_tk_ui_font_epoch(fonts);
    invalidate_text(surface);
}

wui_tk_font_session *wui_tk_surface_fonts(const wui_tk_surface *surface) {
    return surface ? surface->impl.fonts : NULL;
}

void wui_tk_surface_set_scale(wui_tk_surface *surface, wui_tk_css_scale_ctx scale) {
    if (!surface) {
        return;
    }
    uint64_t before = wui_tk_style_context_generation(&surface->impl.style);
    wui_tk_style_context_set_scale(&surface->impl.style, scale);
    if (before != wui_tk_style_context_generation(&surface->impl.style) &&
        surface->impl.root) {
        wui_tk_widget_invalidate_flags(surface->impl.root, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    }
    wui_tk_surface_prepare(surface);
}

wui_tk_css_scale_ctx wui_tk_surface_scale(const wui_tk_surface *surface) {
    if (!surface) {
        return (wui_tk_css_scale_ctx){ 0 };
    }
    wui_tk_css_scale_ctx defaults = wui_tk_css_scale_default();
    wui_tk_css_scale_ctx scale = surface->impl.style.scale;
    wui_tk_css_scale_ctx out;
    out.dpi_scale = wui_tk_css_positive_or(scale.dpi_scale, defaults.dpi_scale);
    out.cell_w = wui_tk_css_positive_or(scale.cell_w, defaults.cell_w);
    out.cell_h = wui_tk_css_positive_or(scale.cell_h, defaults.cell_h);
    out.font_size = wui_tk_css_positive_or(scale.font_size, 0.0f);
    return out;
}

void wui_tk_surface_resize(wui_tk_surface *surface, wui_tk_vec2i viewport) {
    if (!surface) {
        return;
    }
    if (!wui_tk_vec2i_eq(surface->impl.viewport, viewport)) {
        surface->impl.viewport = viewport;
        wui_tk_surface_tooltip_cancel(surface);
        if (surface->impl.root) {
            wui_tk_widget_invalidate_flags(surface->impl.root, WUI_TK_WIDGET_INVALIDATE_MEASURE);
        }
        for (size_t i = 0u; i < surface->impl.overlay_count; i++) {
            wui_tk_widget_invalidate_flags(surface->impl.overlays[i], WUI_TK_WIDGET_INVALIDATE_MEASURE);
        }
    }
    wui_tk_surface_prepare(surface);
}

wui_tk_vec2i wui_tk_surface_viewport(const wui_tk_surface *surface) {
    return surface ? surface->impl.viewport : wui_tk_vec2i_make(0, 0);
}

static void send(wui_tk_widget *widget, wui_tk_ui_event event) {
    if (widget && !widget->impl.destroyed) {
        (void)wui_tk_widget_deliver(widget, &event);
    }
}

static void send_leave(wui_tk_widget *widget) {
    wui_tk_pointer_event pe = { 0 };
    pe.kind = WUI_TK_POINTER_LEAVE;
    send(widget, wui_tk_ui_event_pointer(pe, 0u));
}

wui_tk_widget *wui_tk_surface_drag_hover(
    wui_tk_surface *surface,
    wui_tk_widget *target,
    bool *enter) {
    if (enter) {
        *enter = false;
    }
    if (!surface) {
        return NULL;
    }
    wui_tk_drop_hover *hover = &surface->impl.drop_hover;
    wui_tk_widget *previous = hover->target;
    bool moved = previous != target;
    bool left = hover->active && moved;
    hover->previous = moved ? previous : NULL;
    hover->entered = moved ? false : hover->active;
    hover->target = target;
    hover->active = target != NULL;
    if (enter) {
        *enter = !hover->entered;
    }
    return left ? hover->previous : NULL;
}

wui_tk_widget *wui_tk_surface_drag_target(const wui_tk_surface *surface) {
    return surface ? surface->impl.drop_hover.target : NULL;
}

void wui_tk_surface_cancel_capture(wui_tk_surface *surface) {
    if (!surface) {
        return;
    }
    wui_tk_widget *captured = surface->impl.captured;
    surface->impl.captured = NULL;
    if (captured && captured->impl.surface == surface) {
        wui_tk_ui_event ev = { 0 };
        ev.kind = WUI_TK_EVENT_CAPTURE_LOST;
        send(captured, ev);
    }
}

static bool destroying(const wui_tk_widget *widget, const wui_tk_widget *subtree) {
    for (const wui_tk_widget *w = widget; w; w = w->parent) {
        if (w->impl.destroyed) {
            return true;
        }
        if (w == subtree) {
            break;
        }
    }
    return false;
}

void wui_tk_surface_forget(wui_tk_surface *surface, wui_tk_widget *subtree) {
    wui_tk_widget_storage_enter();
    wui_tk_widget_watch subtree_watch;
    wui_tk_widget_watch_push(&subtree_watch, subtree);
    wui_tk_surface_tooltip_forget(surface, subtree);
    wui_tk_scroll_forget(surface, subtree);
    wui_tk_widget *captured = surface->impl.captured;
    if (captured && wui_tk_widget_is_ancestor(subtree, captured)) {
        wui_tk_surface_cancel_capture(surface);
    }
    if (!subtree_watch.widget) {
        goto done;
    }
    wui_tk_widget *hovered = surface->impl.hovered;
    if (hovered && wui_tk_widget_is_ancestor(subtree, hovered)) {
        surface->impl.hovered = NULL;
        /* Sync before send_leave() while hovered is guaranteed live. */
        wui_tk_surface_sync_pseudo_chain(surface, hovered);
        if (!destroying(hovered, subtree)) {
            send_leave(hovered);
        }
    }
    if (!subtree_watch.widget) {
        goto done;
    }
    wui_tk_drop_hover *drag = &surface->impl.drop_hover;
    if (drag->target && wui_tk_widget_is_ancestor(subtree, drag->target)) {
        wui_tk_widget *target = drag->target;
        bool active = drag->active;
        drag->target = NULL;
        drag->active = false;
        drag->entered = false;
        if (active && !destroying(target, subtree)) {
            wui_tk_drag_event leave_drag = { 0 };
            wui_tk_ui_event leave_ev = wui_tk_ui_event_drag(WUI_TK_EVENT_DRAG_LEAVE, &leave_drag, 0u);
            (void)wui_tk_widget_bubble_to(target, subtree, &leave_ev);
        }
    }
    if (!subtree_watch.widget) {
        goto done;
    }
    if (drag->previous && wui_tk_widget_is_ancestor(subtree, drag->previous)) {
        drag->previous = NULL;
    }
    for (int pass = 0; pass < 2; pass++) {
        wui_tk_widget *focused = surface->impl.focused;
        if (!focused || !wui_tk_widget_is_ancestor(subtree, focused)) {
            break;
        }
        surface->impl.focused = NULL;
        /* Sync before send() while focused is guaranteed live. */
        wui_tk_surface_sync_pseudo_chain(surface, focused);
        send(focused, wui_tk_ui_event_focus(false, 0u));
        if (!subtree_watch.widget) {
            goto done;
        }
    }
    cancel_paste(surface, subtree);
    wui_tk_widget **refs[] = {
        &surface->impl.focused, &surface->impl.captured,
        &surface->impl.hovered, &surface->impl.modal,
        &surface->impl.default_focus,
        &surface->impl.context_target,
        &surface->impl.last_press_widget,
        &surface->impl.reveal
    };
    for (size_t i = 0u; i < sizeof(refs) / sizeof(refs[0]); i++) {
        if (*refs[i] && wui_tk_widget_is_ancestor(subtree, *refs[i])) {
            wui_tk_widget *old = *refs[i];
            *refs[i] = NULL;
            if (refs[i] == &surface->impl.focused || refs[i] == &surface->impl.hovered) {
                wui_tk_surface_sync_pseudo_chain(surface, old);
            }
        }
    }
    if (!surface->impl.last_press_widget) {
        surface->impl.last_press_button = 0u;
    }
    for (size_t i = 0u; i < surface->impl.focus_count; i++) {
        wui_tk_surface_focus_frame *frame = &surface->impl.focus_stack[i];
        if (frame->modal && wui_tk_widget_is_ancestor(subtree, frame->modal)) {
            frame->modal = NULL;
        }
        if (frame->focus && wui_tk_widget_is_ancestor(subtree, frame->focus)) {
            frame->focus = NULL;
        }
    }
    size_t kept = 0u;
    for (size_t i = 0u; i < surface->impl.focus_count; i++) {
        wui_tk_surface_focus_frame frame = surface->impl.focus_stack[i];
        if (!frame.modal && i + 1u < surface->impl.focus_count) {
            /* Collapse retired background modals into the next frame so the saved
             * pre-modal focus survives without holding a dead modal pointer. */
            if (frame.focus) {
                surface->impl.focus_stack[i + 1u].focus = frame.focus;
            }
            continue;
        }
        surface->impl.focus_stack[kept++] = frame;
    }
    surface->impl.focus_count = kept;
done:
    wui_tk_widget_watch_pop(&subtree_watch);
    wui_tk_widget_storage_leave();
}

static wui_tk_widget *first_focusable(wui_tk_widget *root) {
    if (!root || root->impl.destroyed || root->impl.hidden || root->impl.disabled) {
        return NULL;
    }
    if (root->impl.focusable) {
        return root;
    }
    for (wui_tk_widget *c = root->first_child; c; c = c->next_sibling) {
        wui_tk_widget *found = first_focusable(c);
        if (found) {
            return found;
        }
    }
    return NULL;
}

static wui_tk_widget *surface_modal(wui_tk_surface *surface) {
    for (size_t i = surface->impl.overlay_count; i > 0u; i--) {
        wui_tk_widget *modal = wui_tk_widget_modal(surface->impl.overlays[i - 1u]);
        if (modal) {
            return modal;
        }
    }
    return wui_tk_widget_modal(surface->impl.root);
}

static bool surface_holds(const wui_tk_surface *surface, const wui_tk_widget *widget) {
    if (!widget) {
        return false;
    }
    if (widget == surface->impl.root) {
        return true;
    }
    for (size_t i = 0u; i < surface->impl.overlay_count; i++) {
        if (surface->impl.overlays[i] == widget) {
            return true;
        }
    }
    return false;
}

static bool modal_live(const wui_tk_surface *surface, const wui_tk_widget *widget) {
    if (!widget || widget->impl.destroyed || !widget->impl.modal ||
        widget->impl.surface != surface || !wui_tk_widget_visible(widget)) {
        return false;
    }
    for (const wui_tk_widget *w = widget; w; w = w->parent) {
        if (surface_holds(surface, w)) {
            return true;
        }
    }
    return false;
}

static wui_tk_widget *focus_top(const wui_tk_surface *surface) {
    return surface->impl.focus_count
        ? surface->impl.focus_stack[surface->impl.focus_count - 1u].modal
        : NULL;
}

static bool focus_push(
    wui_tk_surface *surface,
    wui_tk_widget *modal,
    wui_tk_widget *focus) {
    if (surface->impl.focus_count == surface->impl.focus_cap) {
        size_t cap = surface->impl.focus_cap ? surface->impl.focus_cap * 2u : 4u;
        wui_tk_surface_focus_frame *grown = (wui_tk_surface_focus_frame *)realloc(
            surface->impl.focus_stack, cap * sizeof(*grown));
        if (!grown) {
            return false;
        }
        surface->impl.focus_stack = grown;
        surface->impl.focus_cap = cap;
    }
    wui_tk_surface_focus_frame *f = &surface->impl.focus_stack[surface->impl.focus_count++];
    f->modal = modal;
    f->focus = focus;
    return true;
}

static wui_tk_widget *pop_retired_frames(wui_tk_surface *surface) {
    wui_tk_widget *restore = NULL;
    while (surface->impl.focus_count) {
        const wui_tk_surface_focus_frame *frame =
            &surface->impl.focus_stack[surface->impl.focus_count - 1u];
        if (modal_live(surface, frame->modal)) {
            break;
        }
        wui_tk_widget *focus = frame->focus;
        surface->impl.focus_count--;
        if (focus && !wui_tk_widget_stale(surface, focus)) {
            restore = focus;
        }
    }
    return restore;
}

static void clear_last_press(wui_tk_surface *surface) {
    surface->impl.last_press_widget = NULL;
    surface->impl.last_press_button = 0u;
}

void wui_tk_surface_sync_modal(wui_tk_surface *surface) {
    wui_tk_widget *prev_modal = surface->impl.modal;
    wui_tk_widget *modal = surface_modal(surface);
    if (modal != prev_modal) {
        clear_last_press(surface);
    }
    if (modal ? (modal == focus_top(surface)) : (surface->impl.focus_count == 0u)) {
        surface->impl.modal = modal;
        if (modal && !wui_tk_widget_is_ancestor(modal, surface->impl.focused)) {
            wui_tk_surface_focus(surface, first_focusable(modal));
        }
        return;
    }
    wui_tk_widget *restore = pop_retired_frames(surface);
    wui_tk_widget *focused = surface->impl.focused;
    wui_tk_widget_watch modal_watch, restore_watch;
    wui_tk_widget_watch_push(&modal_watch, modal);
    wui_tk_widget_watch_push(&restore_watch, restore);
    if (modal) {
        if (modal != focus_top(surface)) {
            bool inside = focused && wui_tk_widget_is_ancestor(modal, focused);
            (void)focus_push(surface, modal, inside ? NULL : focused);
        }
        surface->impl.modal = modal;
        if (surface->impl.captured && !wui_tk_widget_is_ancestor(modal, surface->impl.captured)) {
            wui_tk_surface_cancel_capture(surface);
        }
        if (!modal_watch.widget || !modal_live(surface, modal)) {
            modal = NULL;
        }
        if (modal) {
            wui_tk_surface_tooltip_sync_modal(surface, modal);
            wui_tk_widget *hovered = surface->impl.hovered;
            if (hovered && !wui_tk_widget_is_ancestor(modal, hovered)) {
                surface->impl.hovered = NULL;
                wui_tk_surface_sync_pseudo_chain(surface, hovered);
                send_leave(hovered);
            }
            if (!modal_watch.widget || !modal_live(surface, modal)) {
                modal = NULL;
            }
        }
    } else {
        surface->impl.modal = NULL;
    }
    if (!restore_watch.widget) {
        restore = NULL;
    }
    wui_tk_widget_watch_pop(&restore_watch);
    wui_tk_widget_watch_pop(&modal_watch);
    if (restore && (!modal || wui_tk_widget_is_ancestor(modal, restore)) &&
        !wui_tk_widget_stale(surface, restore)) {
        wui_tk_surface_focus(surface, restore);
        return;
    }
    if (modal && !wui_tk_widget_is_ancestor(modal, surface->impl.focused)) {
        wui_tk_surface_focus(surface, first_focusable(modal));
    }
}

wui_tk_cursor wui_tk_surface_cursor(const wui_tk_surface *surface) {
    if (!surface) {
        return WUI_TK_CURSOR_ARROW;
    }
    const wui_tk_widget *w = surface->impl.captured ? surface->impl.captured : surface->impl.hovered;
    /* A visible widget already has a visible ancestor chain. */
    if (!wui_tk_widget_visible(w)) {
        return WUI_TK_CURSOR_ARROW;
    }
    for (; w; w = w->parent) {
        wui_tk_cursor c = wui_tk_custom_cursor_at(w, surface->impl.pointer);
        if (c == WUI_TK_CURSOR_AUTO && (w->style.has_flags & WUI_TK_CSS_HAS_CURSOR) != 0u) {
            c = (wui_tk_cursor)w->style.cursor;
        }
        if (c != WUI_TK_CURSOR_AUTO) {
            return c;
        }
    }
    return WUI_TK_CURSOR_ARROW;
}

bool wui_tk_surface_has_modal(const wui_tk_surface *surface) {
    return surface && surface_modal((wui_tk_surface *)surface) != NULL;
}

static void drop_retired(wui_tk_surface *surface) {
    if (surface->impl.focused && wui_tk_widget_stale(surface, surface->impl.focused)) {
        wui_tk_widget *focused = surface->impl.focused;
        surface->impl.focused = NULL;
        wui_tk_surface_sync_pseudo_chain(surface, focused);
    }
    if (surface->impl.captured && wui_tk_widget_stale(surface, surface->impl.captured)) {
        surface->impl.captured = NULL;
    }
    if (surface->impl.hovered && wui_tk_widget_stale(surface, surface->impl.hovered)) {
        wui_tk_widget *hovered = surface->impl.hovered;
        surface->impl.hovered = NULL;
        wui_tk_surface_sync_pseudo_chain(surface, hovered);
    }
    if (surface->impl.last_press_widget &&
        wui_tk_widget_stale(surface, surface->impl.last_press_widget)) {
        clear_last_press(surface);
    }
}

static bool is_interactive_widget(const wui_tk_widget *widget) {
    for (const wui_tk_widget *w = widget; w; w = w->parent) {
        if (w->impl.keeps_press_focus || w->impl.focusable) {
            return true;
        }
    }
    return false;
}

static wui_tk_widget *hit_test_bar(wui_tk_surface *surface, wui_tk_vec2i pos, wui_tk_scroll_hit *bar) {
    for (size_t i = surface->impl.overlay_count; i > 0u; i--) {
        if (i > surface->impl.overlay_count) {
            continue;
        }
        wui_tk_widget *overlay = surface->impl.overlays[i - 1u];
        if (!overlay_live(overlay)) {
            continue;
        }
        wui_tk_widget *hit = wui_tk_widget_hit_test_ex(overlay, pos, bar);
        if (hit) {
            return hit;
        }
    }
    return surface->impl.root ? wui_tk_widget_hit_test_ex(surface->impl.root, pos, bar) : NULL;
}

wui_tk_widget *wui_tk_surface_hit_test(wui_tk_surface *surface, wui_tk_vec2i pos) {
    return surface ? hit_test_bar(surface, pos, NULL) : NULL;
}

static wui_tk_widget *wheel_target(wui_tk_surface *surface, wui_tk_vec2i pos) {
    for (size_t i = surface->impl.overlay_count; i > 0u; i--) {
        wui_tk_widget *overlay = surface->impl.overlays[i - 1u];
        wui_tk_widget *hit = overlay_live(overlay) ? wui_tk_widget_wheel_target(overlay, pos) : NULL;
        if (hit) {
            return hit;
        }
    }
    return surface->impl.root ? wui_tk_widget_wheel_target(surface->impl.root, pos) : NULL;
}

wui_tk_widget *wui_tk_surface_drop_target(wui_tk_surface *surface, wui_tk_vec2i pos) {
    wui_tk_widget *hit = wui_tk_surface_hit_test(surface, pos);
    wui_tk_widget *modal = hit ? surface_modal(surface) : NULL;
    if (modal && (!wui_tk_widget_is_ancestor(modal, hit) ||
                  (hit == modal && !wui_tk_rect2i_contains(modal->bounds, pos)))) {
        return NULL;
    }
    return hit;
}

static wui_tk_session_input_kind input_kind(const wui_tk_ui_event *event) {
    switch ((wui_tk_event_kind)event->kind) {
    case WUI_TK_EVENT_KEY:
        if (event->data.key.action == WUI_TK_UI_KEY_REPEAT) return WUI_TK_SESSION_KEY_REPEAT;
        return event->data.key.action == WUI_TK_UI_KEY_RELEASE
            ? WUI_TK_SESSION_KEY_RELEASE : WUI_TK_SESSION_KEY_PRESS;
    case WUI_TK_EVENT_POINTER:
        switch (event->data.pointer.kind) {
        case WUI_TK_POINTER_PRESS:   return WUI_TK_SESSION_POINTER_PRESS;
        case WUI_TK_POINTER_RELEASE: return WUI_TK_SESSION_POINTER_RELEASE;
        case WUI_TK_POINTER_MOTION:  return WUI_TK_SESSION_POINTER_MOVE;
        case WUI_TK_POINTER_SCROLL:  return WUI_TK_SESSION_SCROLL;
        case WUI_TK_POINTER_LEAVE:   return WUI_TK_SESSION_POINTER_LEAVE;
        default:                     return WUI_TK_SESSION_OTHER_INPUT;
        }
    case WUI_TK_EVENT_TEXT:        return WUI_TK_SESSION_TEXT;
    case WUI_TK_EVENT_COMPOSITION:
    case WUI_TK_EVENT_TEXT_EDIT:   return WUI_TK_SESSION_IME;
    case WUI_TK_EVENT_SHORTCUT:    return WUI_TK_SESSION_COMMAND;
    case WUI_TK_EVENT_PASTE:       return WUI_TK_SESSION_PASTE;
    case WUI_TK_EVENT_DRAG_ENTER:
    case WUI_TK_EVENT_DRAG_OVER:
    case WUI_TK_EVENT_DRAG_LEAVE:  return WUI_TK_SESSION_DRAG;
    case WUI_TK_EVENT_DROP_FILES:
    case WUI_TK_EVENT_DROP:        return WUI_TK_SESSION_DROP;
    default:                       return WUI_TK_SESSION_OTHER_INPUT;
    }
}

/* Focus and capture notifications do not initiate an input sample. */
static bool begin_input(wui_tk_session_track *track, const wui_tk_ui_event *event,
                        wui_tk_session_input *input, wui_tk_session_input_kind *kind) {
    if (!track || track->dispatch) return false;
    *kind = input_kind(event);
    return *kind != WUI_TK_SESSION_OTHER_INPUT && wui_tk_session_input_begin(track, input);
}

bool wui_tk_surface_drop_event(
    wui_tk_surface *surface,
    wui_tk_widget *target,
    const wui_tk_ui_event *event) {
    if (!surface || !target || !event) {
        return false;
    }
    wui_tk_session_track *track = surface->impl.timing;
    wui_tk_session_input input;
    wui_tk_session_input_kind kind;
    bool timed = begin_input(track, event, &input, &kind);
    wui_tk_widget *modal = surface_modal(surface);
    bool handled = wui_tk_widget_bubble_to(
        target, (modal && wui_tk_widget_is_ancestor(modal, target)) ? modal : NULL, event);
    if (timed) wui_tk_session_input_end(track, &input, kind);
    return handled;
}

/* Keep the vector intact for scrolling and supply the dominant component
   to handlers that inspect only the wheel button or scalar delta. */
static bool normalize_scroll(wui_tk_pointer_event *p) {
    bool distance;
    wui_tk_vec2f axes = wui_tk_scroll_axes_raw(p, &distance);
    if (axes.x == 0.0f && axes.y == 0.0f) return false;
    if (p->scroll_x != 0.0f || p->scroll_y != 0.0f) {
        p->scroll_is_distance = distance;
        p->scroll_x = axes.x;
        p->scroll_y = axes.y;
        bool horizontal = fabsf(axes.x) > fabsf(axes.y);
        p->button = horizontal
            ? (axes.x > 0.0f ? WUI_TK_POINTER_WHEEL_RIGHT : WUI_TK_POINTER_WHEEL_LEFT)
            : (axes.y > 0.0f ? WUI_TK_POINTER_WHEEL_UP : WUI_TK_POINTER_WHEEL_DOWN);
        p->scroll_delta = horizontal ? axes.x : axes.y;
        if (!p->scroll_lines) p->scroll_lines = p->scroll_delta > 0.0f ? 1 : -1;
    }
    return true;
}

/* A pointer press hides focus rings and a navigation or typing key shows
   them again, so a control focused by a click shows no ring until the user
   switches to the keyboard. */
static void set_pointer_modality(wui_tk_surface *surface, bool pointer) {
    if (surface->impl.pointer_modality == pointer) {
        return;
    }
    surface->impl.pointer_modality = pointer;
    if (surface->impl.focused) {
        wui_tk_surface_sync_pseudo_chain(surface, surface->impl.focused);
        wui_tk_widget_invalidate_flags(surface->impl.focused, WUI_TK_WIDGET_INVALIDATE_PAINT);
        wui_tk_surface_request_frame(surface);
    }
}

static bool key_shows_focus(const wui_tk_ui_event *event) {
    if (event->kind != WUI_TK_EVENT_KEY) {
        return false;
    }
    const wui_tk_key_event *key = &event->data.key;
    if (key->action == WUI_TK_UI_KEY_RELEASE ||
        (key->mods & (WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SUPER)) != 0u) {
        return false;
    }
    /* A shortcut or a modifier, lock, or media key is not keyboard
       navigation, so it leaves focus rings as they are. */
    return key->key != WUI_TK_UI_KEY_NONE &&
           (key->key < WUI_TK_UI_KEY_CAPS_LOCK || key->key > WUI_TK_UI_KEY_ISO_LEVEL5_SHIFT ||
            key->key == WUI_TK_UI_KEY_MENU);
}

static bool key_resets_click_chain(const wui_tk_ui_event *event) {
    if (event->kind != WUI_TK_EVENT_KEY) {
        return false;
    }
    const wui_tk_key_event *key = &event->data.key;
    if (key->action == WUI_TK_UI_KEY_RELEASE) {
        return false;
    }
    if (key->edit_command != WUI_TK_EDIT_NONE) {
        return true;
    }
    return key->key != WUI_TK_UI_KEY_NONE &&
           (key->key < WUI_TK_UI_KEY_CAPS_LOCK || key->key > WUI_TK_UI_KEY_ISO_LEVEL5_SHIFT ||
            key->key == WUI_TK_UI_KEY_MENU);
}

static bool event_resets_click_chain(const wui_tk_ui_event *event) {
    switch ((wui_tk_event_kind)event->kind) {
    case WUI_TK_EVENT_TEXT:
    case WUI_TK_EVENT_PASTE:
    case WUI_TK_EVENT_TEXT_EDIT:
    case WUI_TK_EVENT_COMPOSITION:
    case WUI_TK_EVENT_SHORTCUT:
        return true;
    case WUI_TK_EVENT_KEY:
        return key_resets_click_chain(event);
    default:
        return false;
    }
}

/* Scrolls for a wheel event that no widget consumed, never past an open modal. The search
   runs after event delivery because a handler can change the tree. */
static bool scroll_wheel(wui_tk_surface *surface, const wui_tk_pointer_event *pe) {
    wui_tk_widget *start = wheel_target(surface, pe->pos);
    wui_tk_widget *modal = surface_modal(surface);
    return start && !wui_tk_widget_stale(surface, start) &&
           (!modal || wui_tk_widget_is_ancestor(modal, start)) &&
           wui_tk_scroll_wheel(start, modal, pe);
}

static bool dispatch_pointer(wui_tk_surface *surface, const wui_tk_ui_event *event);

/* Content moved under a resting pointer, so a motion at the same position updates hover
   state the way the web does after a scroll. */
static void refresh_hover(wui_tk_surface *surface, const wui_tk_ui_event *event) {
    wui_tk_ui_event motion = *event;
    motion.data.pointer = (wui_tk_pointer_event){
        .pos = event->data.pointer.pos,
        .kind = WUI_TK_POINTER_MOTION,
        .mods = event->data.pointer.mods,
        .device = event->data.pointer.device,
    };
    (void)dispatch_pointer(surface, &motion);
}

static bool dispatch_pointer(wui_tk_surface *surface, const wui_tk_ui_event *event) {
    const wui_tk_pointer_event *pe = &event->data.pointer;
    if (pe->kind != WUI_TK_POINTER_LEAVE) {
        surface->impl.pointer = pe->pos;
    }
    if (pe->kind == WUI_TK_POINTER_PRESS) {
        set_pointer_modality(surface, true);
    }
    if (pe->kind == WUI_TK_POINTER_PRESS || pe->kind == WUI_TK_POINTER_SCROLL) {
        wui_tk_surface_tooltip_dismiss(surface);
    }
    if (wui_tk_scroll_drag_event(surface, pe)) {
        return true;
    }
    wui_tk_scroll_hit bar = { 0 };
    wui_tk_widget *target = surface->impl.captured
        ? surface->impl.captured
        : hit_test_bar(surface, pe->pos, &bar);
    if (pe->kind == WUI_TK_POINTER_LEAVE) {
        target = NULL;
        bar.widget = NULL;
    }
    if (!surface->impl.captured &&
        (pe->kind == WUI_TK_POINTER_MOTION || pe->kind == WUI_TK_POINTER_LEAVE)) {
        wui_tk_scroll_set_hover(surface, bar.widget ? &bar : NULL);
    }
    if (bar.widget && pe->kind == WUI_TK_POINTER_PRESS && pe->button == 0u) {
        clear_last_press(surface);
        wui_tk_scroll_bar_press(surface, &bar, pe->pos, pe->mods);
        return true;
    }
    if (pe->kind == WUI_TK_POINTER_PRESS && pe->button == 0u &&
        !surface->impl.modal && !is_interactive_widget(target)) {
        wui_tk_surface_focus(surface, NULL);
        wui_tk_surface_sync_modal(surface);
        target = surface->impl.captured
            ? surface->impl.captured
            : wui_tk_surface_hit_test(surface, pe->pos);
    }
    bool hover_changed = false;
    if (pe->kind == WUI_TK_POINTER_MOTION || pe->kind == WUI_TK_POINTER_LEAVE) {
        wui_tk_widget *previous = surface->impl.hovered;
        if (previous != target) {
            hover_changed = true;
            surface->impl.hovered = NULL;
            if (previous) {
                wui_tk_widget_watch target_watch;
                wui_tk_widget_watch_push(&target_watch, target);
                /* Sync the departing chain before send() while previous is live;
                   a caller-owned widget might destroy and free itself inside LEAVE. */
                wui_tk_surface_sync_pseudo_chain(surface, previous);
                wui_tk_ui_event out = *event;
                out.data.pointer.kind = WUI_TK_POINTER_LEAVE;
                send(previous, out);
                if (!target_watch.widget) {
                    target = NULL;
                }
                wui_tk_widget_watch_pop(&target_watch);
            }
            if (target && !wui_tk_widget_stale(surface, target)) {
                surface->impl.hovered = target;
            }
        }
    }
    wui_tk_ui_event dispatched = *event;
    if (pe->kind == WUI_TK_POINTER_PRESS) {
        wui_tk_widget *live = (target && !wui_tk_widget_stale(surface, target)) ? target : NULL;
        if (live != surface->impl.last_press_widget ||
            pe->button != surface->impl.last_press_button) {
            dispatched.data.pointer.clicks = 1u;
        }
        surface->impl.last_press_widget = live;
        surface->impl.last_press_button = pe->button;
    }
    bool handled = false;
    if (target && !wui_tk_widget_stale(surface, target)) {
        /* Stop pointer bubbling at the active modal so parent-attached modals
           isolate background widgets even when motion/leave handlers return false. */
        wui_tk_widget *modal = surface_modal(surface);
        wui_tk_widget *stop = (modal && wui_tk_widget_is_ancestor(modal, target)) ? modal : NULL;
        handled = wui_tk_widget_bubble_to(target, stop, &dispatched);
    }
    if (pe->kind == WUI_TK_POINTER_PRESS && !handled) {
        surface->impl.last_press_widget = NULL;
        surface->impl.last_press_button = pe->button;
    }
    if (pe->kind == WUI_TK_POINTER_SCROLL && !handled && scroll_wheel(surface, pe)) {
        handled = true;
        refresh_hover(surface, event);
    }
    if (hover_changed) {
        /* Sync only surface->impl.hovered (cleared by forget() if destroyed or
           detached during callbacks) and apply any resulting style updates. */
        if (surface->impl.hovered) {
            wui_tk_surface_sync_pseudo_chain(surface, surface->impl.hovered);
        }
    }
    if (pe->kind == WUI_TK_POINTER_MOTION || pe->kind == WUI_TK_POINTER_LEAVE) {
        wui_tk_surface_tooltip_pointer(surface, event->time_ms);
    }
    if (hover_changed) {
        apply_dirty_styles(surface);
    }
    return handled;
}

#define UI_CAPTURE_PATH_MAX 64u

wui_tk_widget *wui_tk_surface_key_target(const wui_tk_surface *surface) {
    if (!surface) {
        return NULL;
    }
    if (surface->impl.focused) {
        return surface->impl.focused;
    }
    if (surface->impl.modal) {
        return surface->impl.modal;
    }
    wui_tk_widget *fallback = surface->impl.default_focus;
    if (fallback && !wui_tk_widget_stale(surface, fallback)) {
        return fallback;
    }
    return surface->impl.root;
}

uint8_t wui_tk_surface_command_scope(const wui_tk_surface *surface) {
    for (wui_tk_widget *w = wui_tk_surface_key_target(surface); w; w = w->parent) {
        if (w->command_scope != WUI_TK_COMMAND_SCOPE_APP &&
            w->command_scope < WUI_TK_COMMAND_SCOPE_COUNT) {
            return w->command_scope;
        }
    }
    return WUI_TK_COMMAND_SCOPE_APP;
}

static bool capture_keyboard(
    wui_tk_surface *surface,
    wui_tk_widget *target,
    const wui_tk_ui_event *event) {
    wui_tk_widget *start = target;
    if (surface->impl.modal && wui_tk_widget_is_ancestor(surface->impl.modal, target)) {
        start = surface->impl.modal;
    } else {
        while (start && start->parent) {
            start = start->parent;
        }
    }
    wui_tk_widget *path[UI_CAPTURE_PATH_MAX];
    size_t depth = 0u;
    wui_tk_widget *w = target;
    for (; w; w = w->parent) {
        if (depth == UI_CAPTURE_PATH_MAX) {
            return false;
        }
        path[depth++] = w;
        if (w == start) {
            break;
        }
    }
    if (!w) {
        return false;
    }
    for (size_t i = depth; i > 0u; i--) {
        wui_tk_widget *c = path[i - 1u];
        if (c->impl.destroyed || c->impl.surface != surface) {
            break;
        }
        if (c->impl.key_capture &&
            c->impl.key_capture(c, event, c->impl.key_capture_userdata)) {
            return true;
        }
    }
    return false;
}

static bool dispatch_keyboard(wui_tk_surface *surface, const wui_tk_ui_event *event) {
    if (event_resets_click_chain(event)) {
        clear_last_press(surface);
    }
    /* A host can deliver a keymap shortcut or input-method text without a key press event,
       so every keyboard input except a key release dismisses the tooltip. */
    if (event->kind == WUI_TK_EVENT_KEY
            ? event->data.key.action != WUI_TK_UI_KEY_RELEASE
            : event->kind != WUI_TK_EVENT_DROP_FILES) {
        wui_tk_surface_tooltip_dismiss(surface);
    }
    if (key_shows_focus(event)) {
        set_pointer_modality(surface, false);
    }
    wui_tk_widget *target = wui_tk_surface_key_target(surface);
    wui_tk_widget_watch target_watch;
    wui_tk_widget_watch_push(&target_watch, target);
    bool handled = capture_keyboard(surface, target, event);
    if (!handled && target_watch.widget) {
        handled = wui_tk_widget_bubble(target, event);
    }
    if (!target_watch.widget) {
        target = NULL;
    }
    wui_tk_widget_watch_pop(&target_watch);
    if (handled) {
        return true;
    }
    if (event->kind != WUI_TK_EVENT_KEY) {
        return false;
    }
    const wui_tk_key_event *key = &event->data.key;
    int page = (key->key == WUI_TK_UI_KEY_PAGE_UP || key->key == WUI_TK_UI_KEY_KP_PAGE_UP) ? -1
             : (key->key == WUI_TK_UI_KEY_PAGE_DOWN || key->key == WUI_TK_UI_KEY_KP_PAGE_DOWN) ? 1
             : 0;
    if (page != 0 && key->action != WUI_TK_UI_KEY_RELEASE &&
        (key->mods & (WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SUPER)) == 0u &&
        target && !wui_tk_widget_stale(surface, target) &&
        wui_tk_scroll_page(target, surface->impl.modal, page, key->mods)) {
        return true;
    }
    if (key->key != WUI_TK_UI_KEY_TAB || key->action == WUI_TK_UI_KEY_RELEASE ||
        (key->mods & (WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SUPER)) != 0u) {
        return false;
    }
    return (key->mods & WUI_TK_UI_MOD_SHIFT) != 0u
        ? wui_tk_surface_focus_prev(surface)
        : wui_tk_surface_focus_next(surface);
}

static bool dispatch_paste(wui_tk_surface *surface, const wui_tk_ui_event *event) {
    clear_last_press(surface);
    bool text = event->data.text.data && event->data.text.len;
    if (!surface->impl.paste_count) {
        return text && surface->impl.root && dispatch_keyboard(surface, event);
    }
    wui_tk_widget **targets = surface->impl.paste_targets;
    wui_tk_widget *target = targets[0];
    surface->impl.paste_count--;
    memmove(targets, targets + 1, surface->impl.paste_count * sizeof(*targets));
    return text && !wui_tk_widget_stale(surface, target) &&
           (!surface->impl.modal || wui_tk_widget_is_ancestor(surface->impl.modal, target)) &&
           wui_tk_widget_bubble(target, event);
}

static bool keyboard_path(uint32_t kind) {
    switch ((wui_tk_event_kind)kind) {
    case WUI_TK_EVENT_KEY:
    case WUI_TK_EVENT_TEXT:
    case WUI_TK_EVENT_PASTE:
    case WUI_TK_EVENT_SHORTCUT:
    case WUI_TK_EVENT_DROP_FILES:
    case WUI_TK_EVENT_COMPOSITION:
    case WUI_TK_EVENT_TEXT_EDIT:
        return true;
    default:
        return false;
    }
}

static void window_focus_lost(wui_tk_surface *surface) {
    clear_last_press(surface);
    wui_tk_surface_tooltip_cancel(surface);
    /* The button release can go to another window. */
    wui_tk_surface_cancel_capture(surface);
}

bool wui_tk_surface_dispatch(wui_tk_surface *surface, const wui_tk_ui_event *raw_event) {
    if (!raw_event || !wui_tk_surface_begin_work(surface)) {
        return false;
    }
    wui_tk_ui_event normalized = *raw_event;
    if (normalized.kind == WUI_TK_EVENT_POINTER &&
        normalized.data.pointer.kind == WUI_TK_POINTER_SCROLL &&
        !normalize_scroll(&normalized.data.pointer)) {
        wui_tk_surface_end_work(surface);
        return false;
    }
    const wui_tk_ui_event *event = &normalized;

    wui_tk_session_track *track = surface->impl.timing;
    wui_tk_session_input input;
    wui_tk_session_input_kind kind;
    bool timed = begin_input(track, event, &input, &kind);
    surface->impl.key_text_kept = false;
    prepare(surface);
    bool handled = false;
    if (surface->impl.root) {
        drop_retired(surface);
        wui_tk_surface_sync_modal(surface);
        switch ((wui_tk_event_kind)event->kind) {
        case WUI_TK_EVENT_POINTER:
            handled = dispatch_pointer(surface, event);
            break;
        case WUI_TK_EVENT_KEY:
        case WUI_TK_EVENT_TEXT:
        case WUI_TK_EVENT_SHORTCUT:
        case WUI_TK_EVENT_DROP_FILES:
        case WUI_TK_EVENT_COMPOSITION:
        case WUI_TK_EVENT_TEXT_EDIT:
            handled = dispatch_keyboard(surface, event);
            break;
        case WUI_TK_EVENT_PASTE:
            handled = dispatch_paste(surface, event);
            break;
        case WUI_TK_EVENT_WINDOW_FOCUS:
            if (!event->data.window_focused) {
                window_focus_lost(surface);
            }
            handled = wui_tk_widget_bubble(
                surface->impl.focused ? surface->impl.focused : surface->impl.root, event);
            break;
        default:
            handled = wui_tk_widget_bubble(
                surface->impl.focused ? surface->impl.focused : surface->impl.root, event);
            break;
        }
        wui_tk_surface_sync_modal(surface);
    } else if (event->kind == WUI_TK_EVENT_PASTE) {
        /* A canceled reply can arrive between detaching and mounting roots. */
        (void)dispatch_paste(surface, event);
    }
    bool passive_pointer = event->kind == WUI_TK_EVENT_POINTER &&
                           (event->data.pointer.kind == WUI_TK_POINTER_MOTION ||
                            event->data.pointer.kind == WUI_TK_POINTER_LEAVE);
    if (handled && !keyboard_path(event->kind) && !passive_pointer) {
        wui_tk_surface_request_frame(surface);
    }
    wui_tk_surface_end_work(surface);
    if (timed) wui_tk_session_input_end(track, &input, kind);
    return handled;
}

static bool on_window_focus_path(wui_tk_widget *root, const wui_tk_widget *widget) {
    wui_tk_widget *modal = root ? wui_tk_widget_modal(root) : NULL;
    for (const wui_tk_widget *p = modal ? modal : root; p; p = p->parent) {
        if (p == widget) {
            return true;
        }
    }
    return false;
}

void wui_tk_surface_deliver_window_focus(
    wui_tk_surface *surface,
    wui_tk_widget *root,
    const wui_tk_ui_event *event) {
    if (!event) {
        return;
    }
    bool outer = wui_tk_surface_begin_work(surface);
    if (root && root->impl.destroyed) {
        root = NULL;
    }
    bool attached = surface && root && root->impl.surface == surface;
    wui_tk_widget_watch root_watch;
    wui_tk_widget_watch_push(&root_watch, root);
    if (surface && event->kind == WUI_TK_EVENT_WINDOW_FOCUS && !event->data.window_focused) {
        window_focus_lost(surface);
    }
    if (root && (!root_watch.widget || (attached && root->impl.surface != surface))) {
        root = NULL;
    }
    wui_tk_widget *focused = surface ? wui_tk_surface_focused(surface) : NULL;
    if (focused && !on_window_focus_path(root, focused)) {
        (void)wui_tk_widget_deliver(focused, event);
    }
    if (root && (!root_watch.widget || (attached && root->impl.surface != surface))) {
        root = NULL;
    }
    if (root) {
        (void)wui_tk_widget_event(root, event);
    }
    wui_tk_widget_watch_pop(&root_watch);
    if (outer) {
        wui_tk_surface_end_work(surface);
    }
}

void wui_tk_surface_set_default_focus(wui_tk_surface *surface, wui_tk_widget *widget) {
    if (surface) {
        surface->impl.default_focus = widget;
    }
}

void wui_tk_surface_keep_key_text(wui_tk_surface *surface) {
    if (surface) {
        surface->impl.key_text_kept = true;
    }
}

bool wui_tk_surface_key_text_kept(const wui_tk_surface *surface) {
    return surface && surface->impl.key_text_kept;
}

void wui_tk_surface_focus(wui_tk_surface *surface, wui_tk_widget *widget) {
    if (!surface) {
        return;
    }
    if (widget && (wui_tk_widget_stale(surface, widget) || wui_tk_widget_is_disabled(widget))) {
        widget = NULL;
    }
    if (surface->impl.focused == widget) {
        return;
    }
    bool outer = wui_tk_surface_begin_work(surface);
    wui_tk_widget_watch target_watch;
    wui_tk_widget_watch_push(&target_watch, widget);
    wui_tk_surface_request_frame(surface);
    wui_tk_widget *previous = surface->impl.focused;
    surface->impl.focused = NULL;
    /* Sync before send() while previous is live; a caller-owned widget might
       destroy and free itself inside FOCUS_OUT. */
    wui_tk_surface_sync_pseudo_chain(surface, previous);
    send(previous, wui_tk_ui_event_focus(false, 0u));
    if (surface->impl.focused) {
        goto done;
    }
    if (!target_watch.widget) {
        widget = NULL;
    }
    if (widget && (wui_tk_widget_stale(surface, widget) || wui_tk_widget_is_disabled(widget))) {
        widget = NULL;
    }
    surface->impl.focused = widget;
    wui_tk_surface_sync_pseudo_chain(surface, surface->impl.focused);
    send(widget, wui_tk_ui_event_focus(true, 0u));
    if (!target_watch.widget) {
        widget = NULL;
    }
    if (widget && surface->impl.focused == widget && wui_tk_widget_stale(surface, widget)) {
        surface->impl.focused = NULL;
    }
    if (surface->impl.focused) {
        wui_tk_surface_sync_pseudo_chain(surface, surface->impl.focused);
    }
    if (widget && surface->impl.focused == widget) {
        wui_tk_scroll_request_reveal(surface, widget);
    }
done:
    wui_tk_widget_watch_pop(&target_watch);
    if (outer) {
        wui_tk_surface_end_work(surface);
    }
}

wui_tk_widget *wui_tk_surface_focused(const wui_tk_surface *surface) {
    return surface ? surface->impl.focused : NULL;
}

wui_tk_widget *wui_tk_surface_captured(const wui_tk_surface *surface) {
    return surface ? surface->impl.captured : NULL;
}

wui_tk_widget *wui_tk_surface_context_target(const wui_tk_surface *surface) {
    return surface ? surface->impl.context_target : NULL;
}

void wui_tk_surface_set_context_target(wui_tk_surface *surface, wui_tk_widget *target) {
    if (!surface) {
        return;
    }
    surface->impl.context_target = (target && target->impl.surface == surface) ? target : NULL;
}

typedef struct focus_walk {
    const wui_tk_widget *focused;
    wui_tk_widget *first;
    wui_tk_widget *last;
    wui_tk_widget *before;
    wui_tk_widget *after;
    bool seen;
} focus_walk;

static void walk_focusable(wui_tk_widget *widget, focus_walk *fw) {
    if (!widget || widget->impl.destroyed || widget->impl.hidden || widget->impl.disabled) {
        return;
    }
    if (widget->impl.focusable) {
        if (!fw->first) {
            fw->first = widget;
        }
        fw->last = widget;
        if (widget == fw->focused) {
            fw->seen = true;
        } else if (!fw->seen) {
            fw->before = widget;
        } else if (!fw->after) {
            fw->after = widget;
        }
    }
    for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        walk_focusable(c, fw);
    }
}

static bool focus_step(wui_tk_surface *surface, int direction) {
    if (!surface || !surface->impl.root) {
        return false;
    }
    bool outer = wui_tk_surface_begin_work(surface);
    wui_tk_surface_sync_modal(surface);
    focus_walk fw = { 0 };
    fw.focused = surface->impl.focused;
    walk_focusable(surface->impl.modal ? surface->impl.modal : surface->impl.root, &fw);
    wui_tk_widget *next = NULL;
    if (!fw.seen) {
        next = direction > 0 ? fw.first : fw.last;
    } else if (direction > 0) {
        next = fw.after ? fw.after : fw.first;
    } else {
        next = fw.before ? fw.before : fw.last;
    }
    bool found = next != NULL;
    if (found) {
        wui_tk_surface_focus(surface, next);
    }
    if (outer) {
        wui_tk_surface_end_work(surface);
    }
    return found;
}

bool wui_tk_surface_focus_next(wui_tk_surface *surface) {
    return focus_step(surface, 1);
}

bool wui_tk_surface_focus_prev(wui_tk_surface *surface) {
    return focus_step(surface, -1);
}

bool wui_tk_surface_tick(wui_tk_surface *surface, uint64_t now_ms) {
    if (!wui_tk_surface_begin_work(surface)) {
        return false;
    }
    surface->impl.now_ms = now_ms;
    uint64_t deadline = surface->impl.root ? wui_tk_widget_tick(surface->impl.root, now_ms) : 0u;
    for (size_t i = surface->impl.overlay_count; i > 0u; i--) {
        if (i > surface->impl.overlay_count) {
            continue;
        }
        wui_tk_widget *overlay = surface->impl.overlays[i - 1u];
        deadline = sooner(deadline, wui_tk_widget_tick(overlay, now_ms));
    }
    surface->impl.tick_deadline = deadline;
    wui_tk_surface_tooltip_tick(surface, now_ms);
    uint64_t next = wui_tk_surface_next_deadline(surface);
    bool next_frame = next && next <= now_ms;
    if (next_frame) {
        wui_tk_surface_request_frame(surface);
    }
    wui_tk_surface_end_work(surface);
    return next_frame;
}

uint64_t wui_tk_surface_next_deadline(const wui_tk_surface *surface) {
    if (!surface) {
        return 0u;
    }
    /* A CSS transition or tooltip can finish between ticks. Keep the widget
     * deadline intact so a later caret blink or autoscroll still runs. */
    return sooner(sooner(surface->impl.tick_deadline, surface->impl.anim_deadline),
                  wui_tk_surface_tooltip_deadline(surface));
}

wui_tk_status wui_tk_surface_build_scene(wui_tk_surface *surface, wui_tk_scene *scene) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!surface) {
        return wui_tk_scene_reset(scene, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f));
    }
    if (!wui_tk_surface_begin_work(surface)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    prepare(surface);
    if (wui_tk_scene_reset(scene, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) != WUI_TK_OK) {
        wui_tk_surface_end_work(surface);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    bool valid = true;
    if (surface->impl.root) {
        valid = wui_tk_widget_append_scene(surface->impl.root, scene);
    }
    for (size_t i = 0u; valid && i < surface->impl.overlay_count; i++) {
        valid = wui_tk_widget_append_scene(surface->impl.overlays[i], scene);
    }
    wui_tk_widget *tooltip = wui_tk_surface_tooltip_widget(surface);
    if (valid && tooltip) {
        valid = wui_tk_widget_append_scene(tooltip, scene);
    }
    valid = valid && wui_tk_scene_is_valid(scene);
    if (valid && surface->impl.fonts && scene->text_run_count) {
        wui_tk_font_prepare_text_damage(surface->impl.fonts, scene);
    }
    wui_tk_surface_end_work(surface);
    return valid ? WUI_TK_OK : WUI_TK_ERR_OVERFLOW;
}

bool wui_tk_surface_busy(const wui_tk_surface *surface) {
    return surface && surface->impl.busy;
}

static bool finish_surface(wui_tk_surface *surface, bool destroy) {
    if (!wui_tk_surface_begin_work(surface)) {
        return false;
    }
    for (struct post_drain *drain = g_post_drain; drain; drain = drain->previous) {
        if (drain->surface == surface) {
            drain->surface = NULL;
        }
    }
    surface->impl.host.request_frame = NULL;
    detach_tree(surface);
    wui_tk_surface_tooltip_finish(surface);
    free(surface->impl.overlays);
    free(surface->impl.focus_stack);
    free(surface->impl.paste_targets);
    wui_tk_style_context_destroy(&surface->impl.style);
    uint64_t generation = surface->impl.generation;
    bool heap = surface->impl.owns_storage;
    wui_tk_surface_post_entry *posts = surface->impl.post;
    size_t count = surface->impl.post_count;
    memset(surface, 0, sizeof(*surface));
    surface->impl.generation = generation + 1u;
    /* A teardown post can call destroy again. Only the outer destroy frees storage. */
    surface->impl.owns_storage = heap && !destroy;
    run_posts(surface, posts, count);
    wui_tk_widget_storage_leave();
    if (destroy && heap) {
        free(surface);
    }
    return true;
}

bool wui_tk_surface_finish(wui_tk_surface *surface) {
    return finish_surface(surface, false);
}

void wui_tk_surface_destroy(wui_tk_surface *surface) {
    (void)finish_surface(surface, true);
}

void wui_tk_ui_shutdown(void) {
    wui_tk_css_shutdown();
    wui_tk_part_shutdown();
    wui_tk_widget_shutdown();
}
