/* Hierarchical CSS style resolution, inheritance, scale tracking, and sub-part cache. */

#include "ui_internal.h"
#include "wui_tk/platform.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void drop_owned_sheet(wui_tk_style_context *context) {
    if (!context->owned_sheet) {
        return;
    }
    wui_tk_css_sheet_clear(context->owned_sheet);
    free(context->owned_sheet);
    context->owned_sheet = NULL;
}

static void rebuild_sheet(wui_tk_style_context *context) {
    if (!context) {
        return;
    }
    const wui_tk_css_sheet *host = context->host_sheet;
    const wui_tk_css_sheet *overlay = context->overlay_sheet;
    if (!host && !overlay) {
        drop_owned_sheet(context);
        context->sheet = wui_tk_css_default_sheet();
        return;
    }
    if (host && !overlay && wui_tk_css_sheet_has_defaults(host)) {
        drop_owned_sheet(context);
        context->sheet = host;
        return;
    }

    if (!context->owned_sheet) {
        context->owned_sheet = (wui_tk_css_sheet *)calloc(1u, sizeof(*context->owned_sheet));
        if (!context->owned_sheet) {
            context->sheet = (host && wui_tk_css_sheet_has_defaults(host))
                ? host : wui_tk_css_default_sheet();
            return;
        }
    }

    wui_tk_css_sheet_clear(context->owned_sheet);
    if (host && wui_tk_css_sheet_has_defaults(host)) {
        (void)wui_tk_css_sheet_append(context->owned_sheet, host);
    } else {
        wui_tk_css_init_default(context->owned_sheet);
        if (host) {
            (void)wui_tk_css_sheet_append(context->owned_sheet, host);
        }
    }
    if (overlay) {
        (void)wui_tk_css_sheet_append(context->owned_sheet, overlay);
    }
    context->sheet = context->owned_sheet;
}

static uint64_t next_generation(uint64_t generation) {
    return generation == UINT64_MAX ? 1u : generation + 1u;
}

void wui_tk_style_context_init(wui_tk_style_context *context) {
    if (!context) {
        return;
    }
    memset(context, 0, sizeof(*context));
    context->generation = 1u;
    context->scale = wui_tk_css_scale_default();
    rebuild_sheet(context);
}

void wui_tk_style_context_destroy(wui_tk_style_context *context) {
    if (!context) {
        return;
    }
    wui_tk_css_sheet_clear(context->owned_sheet);
    free(context->owned_sheet);
    free(context->path);
    context->owned_sheet = NULL;
    context->path = NULL;
    context->path_count = 0u;
    context->path_cap = 0u;
    context->sheet = NULL;
    context->host_sheet = NULL;
    context->overlay_sheet = NULL;
}

void wui_tk_style_context_set_sheet(
    wui_tk_style_context *context,
    const wui_tk_css_sheet *sheet) {
    if (!context) {
        return;
    }
    context->host_sheet = sheet;
    rebuild_sheet(context);
    context->generation = next_generation(wui_tk_style_context_generation(context));
}

void wui_tk_style_context_set_overlay_sheet(
    wui_tk_style_context *context,
    const wui_tk_css_sheet *sheet) {
    if (!context) {
        return;
    }
    context->overlay_sheet = sheet;
    rebuild_sheet(context);
    context->generation = next_generation(wui_tk_style_context_generation(context));
}

void wui_tk_style_context_set_scale(
    wui_tk_style_context *context,
    wui_tk_css_scale_ctx scale) {
    if (!context) {
        return;
    }
    wui_tk_css_scale_ctx before = context->scale;
    wui_tk_css_scale_set(&context->scale, scale.dpi_scale, scale.cell_w, scale.cell_h);
    context->scale.font_size =
        (isfinite(scale.font_size) && scale.font_size > 0.0f) ? scale.font_size : 0.0f;
    if (!wui_tk_css_scale_eq(&before, &context->scale)) {
        context->generation = next_generation(wui_tk_style_context_generation(context));
    }
}

void wui_tk_style_context_touch(wui_tk_style_context *context) {
    if (context) {
        context->generation = next_generation(wui_tk_style_context_generation(context));
    }
}

const wui_tk_css_sheet *wui_tk_style_context_sheet(const wui_tk_style_context *context) {
    return (context && context->sheet) ? context->sheet : wui_tk_css_default_sheet();
}

static inline size_t style_cstr_len(const char *s) {
    if (!s) {
        return 0u;
    }
    for (size_t i = 0u; i < 24u; i++) {
        if (s[i] == '\0') {
            return i;
        }
    }
    return 24u + strlen(s + 24u);
}

wui_tk_css_style wui_tk_style_context_style(
    const wui_tk_style_context *context,
    const char *class_name,
    unsigned pseudo_flags) {
    wui_tk_css_style style;
    wui_tk_css_element el = { 0 };
    el.class_name = wui_tk_str_from(class_name, style_cstr_len(class_name));
    wui_tk_css_style_resolve_node(
        wui_tk_style_context_sheet(context),
        &el,
        (uint32_t)pseudo_flags,
        NULL,
        0u,
        &style);
    return style;
}

uint64_t wui_tk_style_context_generation(const wui_tk_style_context *context) {
    if (!context) {
        return 0u;
    }
    return context->generation ? context->generation : 1u;
}

#define FONT_FLAGS (WUI_TK_CSS_HAS_FONT_FAMILY | WUI_TK_CSS_HAS_FONT_SIZE | \
                    WUI_TK_CSS_HAS_FONT_WEIGHT | WUI_TK_CSS_HAS_FONT_STYLE | \
                    WUI_TK_CSS_HAS_LINE_HEIGHT)

/* Copies each font property that style does not set from parent, as CSS inheritance does
 * for font-family, font-size, font-weight, font-style, and line-height. */
static void inherit_font(wui_tk_css_style *style, const wui_tk_css_style *parent) {
    uint32_t missing = parent->has_flags & ~style->has_flags & FONT_FLAGS;
    if ((missing & WUI_TK_CSS_HAS_FONT_FAMILY) != 0u) {
        memcpy(style->font_family, parent->font_family, sizeof(style->font_family));
    }
    if ((missing & WUI_TK_CSS_HAS_FONT_SIZE) != 0u) {
        style->font_size = parent->font_size;
    }
    if ((missing & WUI_TK_CSS_HAS_FONT_WEIGHT) != 0u) {
        style->font_weight = parent->font_weight;
    }
    if ((missing & WUI_TK_CSS_HAS_FONT_STYLE) != 0u) {
        style->font_style = parent->font_style;
    }
    if ((missing & WUI_TK_CSS_HAS_LINE_HEIGHT) != 0u) {
        style->line_height = parent->line_height;
    }
    style->has_flags |= missing;
}

/* Returns the computed font-size of style as a length in px, rem, or ch, which resolve
 * without an element font size. A style without such a font-size computes to 1 rem, which
 * resolves to the font size of the scale context. */
static wui_tk_css_value computed_font_size(const wui_tk_css_style *style) {
    if (style && (style->has_flags & WUI_TK_CSS_HAS_FONT_SIZE) != 0u) {
        wui_tk_css_value v = style->font_size;
        if (v.unit == WUI_TK_CSS_UNIT_PX || v.unit == WUI_TK_CSS_UNIT_REM ||
            v.unit == WUI_TK_CSS_UNIT_CH) {
            return v;
        }
    }
    return wui_tk_css_val(1.0f, WUI_TK_CSS_UNIT_REM);
}

/* Returns k times the computed font size em, in the unit of em. */
static wui_tk_css_value scale_font_length(wui_tk_css_value em, float k) {
    return wui_tk_css_val(em.val * k, em.unit);
}

/* Returns the factor of the font size that the em or percentage value v specifies, or -1 for
 * other units. */
static float font_relative_factor(wui_tk_css_value v) {
    return v.unit == WUI_TK_CSS_UNIT_EM ? v.val
         : v.unit == WUI_TK_CSS_UNIT_PERCENT ? v.val / 100.0f : -1.0f;
}

/* Converts the relative font lengths that style declares to computed lengths, as CSS does
 * before descendants inherit them: em and percentage font sizes scale the font size of
 * parent (NULL for the scale context font size), and em and percentage line heights scale
 * the font size of style. A unitless line-height (WUI_TK_CSS_UNIT_NUMBER) stays a factor,
 * which each descendant applies to its own font size. */
static void compute_font_lengths(wui_tk_css_style *style, const wui_tk_css_style *parent) {
    if ((style->has_flags & WUI_TK_CSS_HAS_FONT_SIZE) != 0u) {
        float k = font_relative_factor(style->font_size);
        if (isfinite(k) && k > 0.0f) {
            style->font_size = scale_font_length(computed_font_size(parent), k);
        }
    }
    if ((style->has_flags & WUI_TK_CSS_HAS_LINE_HEIGHT) != 0u) {
        float k = font_relative_factor(style->line_height);
        if (isfinite(k) && k > 0.0f) {
            const wui_tk_css_style *sized =
                (style->has_flags & WUI_TK_CSS_HAS_FONT_SIZE) != 0u ? style : parent;
            style->line_height = scale_font_length(computed_font_size(sized), k);
        }
    }
}

static uint64_t font_key_mix(uint64_t h, const void *data, size_t len) {
    return wui_tk_fnv1a64_bytes((const uint8_t *)data, len, h);
}

/* Returns a hash of the font properties that a widget without a parent inherits from style,
 * or 0 when style is NULL. */
static uint64_t inherited_font_key(const wui_tk_css_style *style) {
    if (!style) {
        return 0u;
    }
    uint32_t flags = style->has_flags & FONT_FLAGS;
    uint64_t h = font_key_mix(WUI_TK_FNV1A64_BASIS, &flags, sizeof(flags));
    if ((flags & WUI_TK_CSS_HAS_FONT_FAMILY) != 0u) {
        const char *end = (const char *)memchr(style->font_family, '\0', sizeof(style->font_family));
        size_t len = end ? (size_t)(end - style->font_family) : sizeof(style->font_family);
        h = font_key_mix(h, style->font_family, len);
    }
    if ((flags & WUI_TK_CSS_HAS_FONT_SIZE) != 0u) {
        h = font_key_mix(h, &style->font_size, sizeof(style->font_size));
    }
    if ((flags & WUI_TK_CSS_HAS_FONT_WEIGHT) != 0u) {
        h = font_key_mix(h, &style->font_weight, sizeof(style->font_weight));
    }
    if ((flags & WUI_TK_CSS_HAS_FONT_STYLE) != 0u) {
        h = font_key_mix(h, &style->font_style, sizeof(style->font_style));
    }
    if ((flags & WUI_TK_CSS_HAS_LINE_HEIGHT) != 0u) {
        h = font_key_mix(h, &style->line_height, sizeof(style->line_height));
    }
    return h ? h : 1u;
}

static bool font_value_eq(wui_tk_css_value a, wui_tk_css_value b) {
    return a.unit == b.unit && a.val == b.val;
}

/* Returns true when a and b carry the same inheritable font properties. */
static bool font_eq(const wui_tk_css_style *a, const wui_tk_css_style *b) {
    uint32_t flags = a->has_flags & FONT_FLAGS;
    return flags == (b->has_flags & FONT_FLAGS) &&
           ((flags & WUI_TK_CSS_HAS_FONT_FAMILY) == 0u ||
            strncmp(a->font_family, b->font_family, sizeof(a->font_family)) == 0) &&
           ((flags & WUI_TK_CSS_HAS_FONT_SIZE) == 0u || font_value_eq(a->font_size, b->font_size)) &&
           ((flags & WUI_TK_CSS_HAS_FONT_WEIGHT) == 0u || a->font_weight == b->font_weight) &&
           ((flags & WUI_TK_CSS_HAS_FONT_STYLE) == 0u || a->font_style == b->font_style) &&
           ((flags & WUI_TK_CSS_HAS_LINE_HEIGHT) == 0u ||
            font_value_eq(a->line_height, b->line_height));
}

static void element_from_widget(const wui_tk_widget *widget, wui_tk_css_element *element) {
    element->class_name = wui_tk_cstr(widget->impl.style_class);
    element->id_name = wui_tk_cstr(widget->impl.style_id);
    element->tag_name = wui_tk_cstr(widget->impl.style_tag);
}

static bool reserve_path(wui_tk_style_context *context, size_t count) {
    if (count <= context->path_cap) {
        return true;
    }
    if (count > SIZE_MAX / sizeof(*context->path)) {
        return false;
    }
    size_t cap = context->path_cap ? context->path_cap : 16u;
    while (cap < count) {
        cap = cap > SIZE_MAX / 2u ? count : cap * 2u;
    }
    if (cap > SIZE_MAX / sizeof(*context->path)) {
        cap = count;
    }
    wui_tk_css_element *next = (wui_tk_css_element *)realloc(context->path, cap * sizeof(*next));
    if (!next) {
        return false;
    }
    context->path = next;
    context->path_cap = cap;
    return true;
}

static void apply_widget_subtree(
    wui_tk_style_context *context,
    wui_tk_widget *widget,
    bool parent_changed,
    size_t depth,
    const wui_tk_css_style *font_parent) {
    if (!widget) {
        return;
    }

    /* A widget without a parent, such as an overlay, inherits font properties from
     * font_parent, and a change of those properties restyles it like a parent change. */
    const wui_tk_css_style *font_src = font_parent;
    uint64_t font_key = 0u;
    if (widget->parent) {
        font_src = widget->parent->impl.style_valid ? &widget->parent->style : NULL;
    } else {
        font_key = inherited_font_key(font_parent);
        parent_changed = parent_changed || font_key != widget->impl.inherited_font_key;
    }

    uint64_t generation = wui_tk_style_context_generation(context);
    wui_tk_css_scale_ctx target_scale = context ? context->scale : (wui_tk_css_scale_ctx){ 0 };
    /* Independent style contexts can have the same generation at different scales. */
    bool context_changed = widget->impl.style_generation != generation ||
                           !wui_tk_css_scale_eq(&widget->style_scale, &target_scale);
    bool changed = parent_changed || !widget->impl.style_valid || context_changed;
    if (!changed &&
        (widget->impl.invalidation & WUI_TK_WIDGET_INVALIDATE_SUBTREE_STYLE) == 0u) {
        return;
    }
    /* Clear before style_changed and child recursion so a restyle triggered by a
     * callback re-sets the bit for the next pass. */
    widget->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_INVALIDATE_SUBTREE_STYLE;

    bool child_parent_changed = false;
    if (changed) {
        wui_tk_css_style before = widget->style;
        wui_tk_css_element element;
        element_from_widget(widget, &element);
        const wui_tk_css_element *ancestors = NULL;
        size_t ancestor_count = 0u;
        if (context && depth > 0u && depth <= context->path_count) {
            ancestors = context->path;
            ancestor_count = depth;
        }
        wui_tk_css_style_resolve_node(
            wui_tk_style_context_sheet(context),
            &element,
            wui_tk_widget_style_pseudo(widget),
            ancestors,
            ancestor_count,
            &widget->style);

        if ((widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) == 0u &&
            widget->parent &&
            widget->parent->impl.style_valid &&
            (widget->parent->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u) {
            widget->style.text_color = widget->parent->style.text_color;
            widget->style.has_flags |= WUI_TK_CSS_HAS_TEXT_COLOR;
        }
        compute_font_lengths(&widget->style, font_src);
        if (font_src) {
            inherit_font(&widget->style, font_src);
        }
        if (!widget->parent) {
            widget->impl.inherited_font_key = font_key;
        }
        if (widget->parent && widget->parent->impl.style_valid) {
            float parent_opacity = wui_tk_clamp_f(widget->parent->style.opacity, 0.0f, 1.0f);
            widget->style.opacity *= parent_opacity;
            if ((widget->parent->style.has_flags & WUI_TK_CSS_HAS_OPACITY) != 0u) {
                widget->style.has_flags |= WUI_TK_CSS_HAS_OPACITY;
            }
        }
        widget->impl.style_generation = generation;
        widget->impl.style_valid = true;
        widget->style_scale = target_scale;

        bool style_changed = context_changed || !wui_tk_css_style_eq(&before, &widget->style);
        if (widget->impl.style_anim.valid) {
            wui_tk_widget_style_anim *a = &widget->impl.style_anim;
            float opacity = wui_tk_css_effective_opacity(&widget->style);
            bool target_changed =
                !wui_tk_color_eq(a->to[WUI_TK_STYLE_CHANNEL_BG], widget->style.bg_color) ||
                !wui_tk_color_eq(a->to[WUI_TK_STYLE_CHANNEL_BORDER], widget->style.border_color) ||
                !wui_tk_color_eq(a->to[WUI_TK_STYLE_CHANNEL_TEXT], widget->style.text_color) ||
                fabsf(a->opacity_to - opacity) >= 1e-6f;
            /* Record target changes explicitly so animate_style() does not miss a
             * CSS revert that happens to match the in-flight interpolated value. */
            a->target_dirty = target_changed;
            if (!style_changed) {
                style_changed = target_changed;
            }
        }
        if (style_changed) {
            bool layout = context_changed || !wui_tk_css_style_layout_eq(&before, &widget->style);
            wui_tk_widget_invalidate_flags(
                widget,
                layout ? WUI_TK_WIDGET_INVALIDATE_MEASURE : WUI_TK_WIDGET_INVALIDATE_PAINT);
            if (widget->ops && widget->ops->style_changed) {
                widget->ops->style_changed(widget);
            }
        }
        /* Only text color, opacity, and font properties inherit across unchanged
         * stylesheets. */
        bool text_color_changed =
            ((before.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) !=
             (widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR)) ||
            ((widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u &&
             !wui_tk_color_eq(before.text_color, widget->style.text_color));
        bool opacity_changed =
            ((before.has_flags & WUI_TK_CSS_HAS_OPACITY) !=
             (widget->style.has_flags & WUI_TK_CSS_HAS_OPACITY)) ||
            fabsf(before.opacity - widget->style.opacity) >= 1e-6f;
        child_parent_changed = context_changed || text_color_changed || opacity_changed ||
                               !font_eq(&before, &widget->style);
    }

    if (!widget->first_child) {
        return;
    }
    if (context && reserve_path(context, depth + 1u)) {
        element_from_widget(widget, &context->path[depth]);
        context->path_count = depth + 1u;
    }

    for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        if (!c->impl.hidden) {
            apply_widget_subtree(context, c, child_parent_changed, depth + 1u, NULL);
        }
    }
}

void wui_tk_style_context_apply(wui_tk_style_context *context, wui_tk_widget *root) {
    wui_tk_style_context_apply_inherit(context, root, NULL);
}

void wui_tk_style_context_apply_inherit(
    wui_tk_style_context *context,
    wui_tk_widget *root,
    const wui_tk_css_style *font_parent) {
    if (context) {
        context->path_count = 0u;
    }
    if (root) {
        apply_widget_subtree(context, root, false, 0u, font_parent);
    }
}

#define PART_ANCESTOR_STACK 32

typedef struct css_element_list {
    wui_tk_css_element stack[PART_ANCESTOR_STACK];
    wui_tk_css_element *heap;
    size_t count;
} css_element_list;

static wui_tk_css_element *element_list_items(css_element_list *list) {
    return list->heap ? list->heap : list->stack;
}

static bool element_list_fill(css_element_list *list, const wui_tk_widget *widget) {
    size_t count = 0u;
    for (const wui_tk_widget *p = widget; p; p = p->parent) {
        count++;
    }
    if (count > PART_ANCESTOR_STACK) {
        list->heap = (wui_tk_css_element *)malloc(count * sizeof(*list->heap));
        if (!list->heap) {
            return false;
        }
    }
    wui_tk_css_element *items = element_list_items(list);
    size_t i = count;
    for (const wui_tk_widget *p = widget; p; p = p->parent) {
        element_from_widget(p, &items[--i]);
    }
    list->count = count;
    return true;
}

static void resolve_part_style(
    const wui_tk_widget *widget,
    const char *class_name,
    unsigned pseudo_flags,
    wui_tk_css_style *out) {
    wui_tk_css_element element = { 0 };
    element.class_name = wui_tk_cstr(class_name);
    css_element_list list = { 0 };
    const wui_tk_css_element *ancestors = NULL;
    size_t ancestor_count = 0u;
    if (widget && element_list_fill(&list, widget)) {
        ancestors = element_list_items(&list);
        ancestor_count = list.count;
    }
    wui_tk_css_style_resolve_node(
        wui_tk_widget_sheet(widget),
        &element,
        (uint32_t)pseudo_flags,
        ancestors,
        ancestor_count,
        out);
    free(list.heap);
}

wui_tk_css_style wui_tk_widget_part_style(
    const wui_tk_widget *widget,
    const char *class_name,
    unsigned pseudo_flags) {
    wui_tk_css_style style;
    resolve_part_style(widget, class_name, pseudo_flags, &style);
    return style;
}

typedef struct part_table {
    char **names;
    uint32_t count;
    uint32_t name_cap;
    uint32_t *buckets;
    uint32_t bucket_cap;
} part_table;

static part_table g_part_table = { 0 };
static uint32_t g_part_epoch = 1u;

static uint32_t part_hash(const char *name) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        h ^= *p;
        h *= 16777619u;
    }
    return h;
}

static void part_bucket_insert(uint32_t *buckets, uint32_t cap, uint32_t id, uint32_t hash) {
    uint32_t mask = cap - 1u;
    uint32_t slot = hash & mask;
    while (buckets[slot]) {
        slot = (slot + 1u) & mask;
    }
    buckets[slot] = id;
}

static void part_log(const char *message) {
    const wui_tk_app_identity *identity = wui_tk_app_identity_current();
    fprintf(stderr, "%s: %s\n", (identity && identity->id[0]) ? identity->id : "ui", message);
}

static void part_abort(const char *message) {
    part_log(message);
    abort();
}

static bool part_table_grow(void) {
    if (g_part_table.bucket_cap > UINT32_MAX / 2u) {
        return false;
    }
    uint32_t cap = g_part_table.bucket_cap ? g_part_table.bucket_cap * 2u : 64u;
    uint32_t *buckets = (uint32_t *)calloc(cap, sizeof(*buckets));
    if (!buckets) {
        return false;
    }
    for (uint32_t i = 0u; i < g_part_table.count; i++) {
        part_bucket_insert(buckets, cap, i + 1u, part_hash(g_part_table.names[i]));
    }
    free(g_part_table.buckets);
    g_part_table.buckets = buckets;
    g_part_table.bucket_cap = cap;
    return true;
}

wui_tk_part_id wui_tk_part_intern(const char *name) {
    if (!name || !name[0]) {
        return 0u;
    }
    uint32_t hash = part_hash(name);
    if (g_part_table.bucket_cap) {
        uint32_t mask = g_part_table.bucket_cap - 1u;
        for (uint32_t slot = hash & mask; g_part_table.buckets[slot]; slot = (slot + 1u) & mask) {
            wui_tk_part_id id = g_part_table.buckets[slot];
            if (strcmp(g_part_table.names[id - 1u], name) == 0) {
                return id;
            }
        }
    }
    if (g_part_table.count >= UINT32_MAX / 2u ||
        ((g_part_table.count + 1u) * 2u > g_part_table.bucket_cap && !part_table_grow())) {
        part_log("out of memory growing the UI part table");
        return 0u;
    }
    if (g_part_table.count == g_part_table.name_cap) {
        if (g_part_table.name_cap > UINT32_MAX / 2u) {
            part_log("out of memory growing the UI part names");
            return 0u;
        }
        uint32_t cap = g_part_table.name_cap ? g_part_table.name_cap * 2u : 32u;
        char **names = (char **)realloc(g_part_table.names, cap * sizeof(*names));
        if (!names) {
            part_log("out of memory growing the UI part names");
            return 0u;
        }
        g_part_table.names = names;
        g_part_table.name_cap = cap;
    }
    size_t len = strlen(name);
    char *copy = (char *)malloc(len + 1u);
    if (!copy) {
        part_log("out of memory copying a UI part name");
        return 0u;
    }
    memcpy(copy, name, len + 1u);
    g_part_table.names[g_part_table.count++] = copy;
    wui_tk_part_id id = g_part_table.count;
    part_bucket_insert(g_part_table.buckets, g_part_table.bucket_cap, id, hash);
    return id;
}

const char *wui_tk_part_name(wui_tk_part_id part) {
    if (part == 0u) {
        return NULL;
    }
    if (part > g_part_table.count) {
        part_abort("unknown UI part handle");
    }
    return g_part_table.names[part - 1u];
}

uint32_t wui_tk_part_epoch(void) {
    return g_part_epoch;
}

void wui_tk_part_shutdown(void) {
    for (uint32_t i = 0u; i < g_part_table.count; i++) {
        free(g_part_table.names[i]);
    }
    free(g_part_table.names);
    free(g_part_table.buckets);
    g_part_table = (part_table){ 0 };
    if (++g_part_epoch == 0u) {
        g_part_epoch = 1u;
    }
}

static wui_tk_part_slot *find_part_slot(
    const wui_tk_widget *widget,
    wui_tk_part_id part,
    unsigned pseudo_flags) {
    for (wui_tk_part_slot *s = widget->impl.part_slots; s; s = s->next) {
        if (s->part == part && s->pseudo == (uint32_t)pseudo_flags) {
            return s;
        }
    }
    return NULL;
}

static uint64_t part_context_generation(const wui_tk_widget *widget) {
    const wui_tk_surface *surface = wui_tk_widget_surface(widget);
    return surface ? wui_tk_style_context_generation(&surface->impl.style) : 0u;
}

static const wui_tk_css_style g_empty_part_style = { 0 };

const wui_tk_css_style *wui_tk_widget_part_ptr(
    const wui_tk_widget *widget,
    wui_tk_part_id part,
    unsigned pseudo_flags) {
    const char *name = wui_tk_part_name(part);
    if (!widget) {
        return &g_empty_part_style;
    }
    uint64_t context = part_context_generation(widget);
    uint64_t style = widget->impl.style_generation;
    wui_tk_part_slot *slot = find_part_slot(widget, part, pseudo_flags);
    if (!slot) {
        slot = (wui_tk_part_slot *)calloc(1u, sizeof(*slot));
        if (!slot) {
            return NULL;
        }
        wui_tk_widget *owner = (wui_tk_widget *)widget;
        slot->part = part;
        slot->pseudo = (uint32_t)pseudo_flags;
        slot->next = owner->impl.part_slots;
        owner->impl.part_slots = slot;
    }
    if (!slot->valid || slot->context_generation != context ||
        slot->style_generation != style) {
        resolve_part_style(widget, name, pseudo_flags, &slot->style);
        slot->context_generation = context;
        slot->style_generation = style;
        slot->valid = true;
    }
    return &slot->style;
}

wui_tk_css_style wui_tk_widget_part(
    const wui_tk_widget *widget,
    wui_tk_part_id part,
    unsigned pseudo_flags) {
    const wui_tk_css_style *cached = wui_tk_widget_part_ptr(widget, part, pseudo_flags);
    if (cached) {
        return *cached;
    }
    wui_tk_css_style out;
    if (widget) {
        resolve_part_style(widget, wui_tk_part_name(part), pseudo_flags, &out);
    } else {
        memset(&out, 0, sizeof(out));
    }
    return out;
}

void wui_tk_widget_part_cache_stale(wui_tk_widget *widget) {
    for (wui_tk_part_slot *s = widget->impl.part_slots; s; s = s->next) {
        s->valid = false;
    }
}

void wui_tk_widget_part_cache_stale_subtree(wui_tk_widget *widget) {
    wui_tk_widget_part_cache_stale(widget);
    for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        wui_tk_widget_part_cache_stale_subtree(c);
    }
}

void wui_tk_widget_part_cache_free(wui_tk_widget *widget) {
    wui_tk_part_slot *s = widget->impl.part_slots;
    while (s) {
        wui_tk_part_slot *next = s->next;
        free(s);
        s = next;
    }
    widget->impl.part_slots = NULL;
}

const wui_tk_css_style *wui_tk_widget_resolved_style(const wui_tk_widget *widget) {
    return (widget && widget->impl.style_valid) ? &widget->style : NULL;
}
