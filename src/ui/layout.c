/* Two-pass flex-box, wrapping, stack, and width-sensitive layout engine. */

#include "ui_internal.h"
#include "wui_tk/css.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#if defined(__GNUC__) || defined(__clang__)
#  define WUI_TK_LAYOUT_LIKELY(x) __builtin_expect(!!(x), 1)
#  define WUI_TK_LAYOUT_UNLIKELY(x) __builtin_expect(!!(x), 0)
#  define WUI_TK_LAYOUT_NOINLINE __attribute__((noinline))
#else
#  define WUI_TK_LAYOUT_LIKELY(x) (x)
#  define WUI_TK_LAYOUT_UNLIKELY(x) (x)
#  define WUI_TK_LAYOUT_NOINLINE
#endif

#define LAYOUT_EPSILON 0.01f
#define LAYOUT_INLINE_CAP 128u
/* Available extent that the children of a scroll container receive on its growth axis, and
   available width of a child that sizes to its max-content width. */
#define LAYOUT_UNBOUNDED ((float)INT32_MAX)

typedef enum flex_kind {
    FLEX_FIXED = 0,
    FLEX_PERCENT = 1,
    FLEX_GROW = 2,
    FLEX_FIT = 3
} flex_kind;

typedef struct flex_axis {
    flex_kind kind;
    float value;
    float min;
    float max;
    float grow;
    float shrink;
} flex_axis;

typedef struct layout_node {
    wui_tk_widget *widget;
    wui_tk_box_params params;
    wui_tk_insets2i margin;
    float natural[2];
    float inner[2];
    float pos[2];
    float size[2];
    uint32_t first_child;
    uint32_t child_count;
    uint8_t container;
    uint8_t out_of_flow;
    uint8_t scroll_axes;
    uint8_t align;
} layout_node;

typedef struct layout_pass {
    layout_node *nodes;
    size_t count;
    size_t capacity;
    size_t *scratch;
    size_t scratch_capacity;
    wui_tk_flex_item *flex_items;
    size_t flex_capacity;
    bool measuring;
    bool applying;
    bool failed;
    bool has_width_sensitive;
    bool needs_measure_place;
    bool pending_scroll;
    layout_node inline_nodes[LAYOUT_INLINE_CAP];
    size_t inline_scratch[LAYOUT_INLINE_CAP];
} layout_pass;

static inline void pass_init(layout_pass *pass, bool measuring, bool applying) {
    pass->nodes = pass->inline_nodes;
    pass->count = 0u;
    pass->capacity = LAYOUT_INLINE_CAP;
    pass->scratch = pass->inline_scratch;
    pass->scratch_capacity = LAYOUT_INLINE_CAP;
    pass->flex_items = NULL;
    pass->flex_capacity = 0u;
    pass->measuring = measuring;
    pass->applying = applying;
    pass->failed = false;
    pass->has_width_sensitive = false;
    pass->needs_measure_place = false;
    pass->pending_scroll = false;
}

static inline int32_t round_edge(float value) {
    return wui_tk_css_float_to_int(value, false);
}

static inline wui_tk_vec2i raster_size(const float size[2]) {
    return wui_tk_vec2i_make(round_edge(size[0]), round_edge(size[1]));
}

static inline wui_tk_rect2i raster_rect(const float pos[2], const float size[2]) {
#if defined(__aarch64__) && defined(__ARM_NEON)
    float32x4_t v = { pos[0], pos[1], pos[0] + size[0], pos[1] + size[1] };
    uint32x4_t ok = vandq_u32(
        vcgtq_f32(v, vdupq_n_f32(-2147483648.0f)),
        vcltq_f32(v, vdupq_n_f32(2147483648.0f)));
    if (WUI_TK_LAYOUT_LIKELY(vminvq_u32(ok) != 0u)) {
        int32x4_t r = vcvtaq_s32_f32(v);
        int32_t left = vgetq_lane_s32(r, 0);
        int32_t top = vgetq_lane_s32(r, 1);
        int32_t right = vgetq_lane_s32(r, 2);
        int32_t bottom = vgetq_lane_s32(r, 3);
        return wui_tk_rect2i_make(
            left, top,
            wui_tk_sat_i32((int64_t)right - left),
            wui_tk_sat_i32((int64_t)bottom - top));
    }
#endif
    int32_t left = round_edge(pos[0]);
    int32_t top = round_edge(pos[1]);
    int32_t right = round_edge(pos[0] + size[0]);
    int32_t bottom = round_edge(pos[1] + size[1]);
    return wui_tk_rect2i_make(
        left, top,
        wui_tk_sat_i32((int64_t)right - left),
        wui_tk_sat_i32((int64_t)bottom - top));
}

static WUI_TK_LAYOUT_NOINLINE bool pass_reserve_slow(layout_pass *pass, size_t count) {
    if (count > (size_t)UINT32_MAX - pass->count) {
        pass->failed = true;
        return false;
    }
    size_t needed = pass->count + count;
    if (needed > SIZE_MAX / sizeof(layout_node)) {
        pass->failed = true;
        return false;
    }
    size_t capacity = pass->capacity ? pass->capacity : LAYOUT_INLINE_CAP;
    while (capacity < needed) {
        capacity = capacity > SIZE_MAX / 2u ? needed : capacity * 2u;
    }
    if (capacity > SIZE_MAX / sizeof(layout_node)) {
        capacity = needed;
    }
    layout_node *nodes;
    if (pass->nodes == pass->inline_nodes) {
        nodes = (layout_node *)malloc(capacity * sizeof(*nodes));
        if (!nodes) {
            pass->failed = true;
            return false;
        }
        if (pass->count > 0u) {
            memcpy(nodes, pass->inline_nodes, pass->count * sizeof(*nodes));
        }
    } else {
        nodes = (layout_node *)realloc(pass->nodes, capacity * sizeof(*nodes));
        if (!nodes) {
            pass->failed = true;
            return false;
        }
    }
    pass->nodes = nodes;
    pass->capacity = capacity;
    return true;
}

static inline bool pass_reserve(layout_pass *pass, size_t count) {
    if (WUI_TK_LAYOUT_LIKELY(count <= pass->capacity - pass->count)) {
        return true;
    }
    return pass_reserve_slow(pass, count);
}

static WUI_TK_LAYOUT_NOINLINE bool pass_reserve_scratch_slow(layout_pass *pass, size_t count) {
    if (count > SIZE_MAX / sizeof(*pass->scratch)) {
        pass->failed = true;
        return false;
    }
    size_t capacity = pass->scratch_capacity ? pass->scratch_capacity : LAYOUT_INLINE_CAP;
    while (capacity < count) {
        capacity = capacity > SIZE_MAX / 2u ? count : capacity * 2u;
    }
    if (capacity > SIZE_MAX / sizeof(*pass->scratch)) {
        capacity = count;
    }
    size_t *scratch;
    if (pass->scratch == pass->inline_scratch) {
        scratch = (size_t *)malloc(capacity * sizeof(*scratch));
    } else {
        scratch = (size_t *)realloc(pass->scratch, capacity * sizeof(*scratch));
    }
    if (!scratch) {
        pass->failed = true;
        return false;
    }
    pass->scratch = scratch;
    pass->scratch_capacity = capacity;
    return true;
}

static inline bool pass_reserve_scratch(layout_pass *pass, size_t count) {
    if (WUI_TK_LAYOUT_LIKELY(count <= pass->scratch_capacity)) {
        return true;
    }
    return pass_reserve_scratch_slow(pass, count);
}

static WUI_TK_LAYOUT_NOINLINE bool pass_reserve_flex(layout_pass *pass, size_t count) {
    if (count <= pass->flex_capacity) {
        return true;
    }
    if (count > SIZE_MAX / sizeof(*pass->flex_items)) {
        pass->failed = true;
        return false;
    }
    size_t capacity = pass->flex_capacity ? pass->flex_capacity : 32u;
    while (capacity < count) {
        capacity = capacity > SIZE_MAX / 2u ? count : capacity * 2u;
    }
    if (capacity > SIZE_MAX / sizeof(*pass->flex_items)) {
        capacity = count;
    }
    wui_tk_flex_item *items = (wui_tk_flex_item *)realloc(pass->flex_items, capacity * sizeof(*items));
    if (!items) {
        pass->failed = true;
        return false;
    }
    pass->flex_items = items;
    pass->flex_capacity = capacity;
    return true;
}

static inline void pass_destroy(layout_pass *pass) {
    if (WUI_TK_LAYOUT_UNLIKELY(pass->nodes != pass->inline_nodes)) {
        free(pass->nodes);
    }
    if (WUI_TK_LAYOUT_UNLIKELY(pass->scratch != pass->inline_scratch)) {
        free(pass->scratch);
    }
    if (WUI_TK_LAYOUT_UNLIKELY(pass->flex_items != NULL)) {
        free(pass->flex_items);
    }
}

static inline bool pass_start(layout_pass *pass) {
    pass->count = 1u;
    pass->nodes[0] = (layout_node){ 0 };
    return true;
}

static inline uint8_t widget_scroll_axes_fast(const wui_tk_widget *widget) {
    if ((widget->style.has_flags & (WUI_TK_CSS_HAS_OVERFLOW_X | WUI_TK_CSS_HAS_OVERFLOW_Y)) == 0u) {
        return 0u;
    }
    return wui_tk_widget_scroll_axes(widget);
}

static bool is_layout_container(const wui_tk_widget *widget, bool is_root) {
    if (!widget->ops) {
        return true;
    }
    if (wui_tk_widget_is_box(widget)) {
        return true;
    }
    return !wui_tk_has_layout(widget) && (!wui_tk_has_measure(widget) || is_root);
}

static wui_tk_box_params node_params(const wui_tk_widget *widget, wui_tk_vec2i basis) {
    if (widget->ops && wui_tk_widget_is_box(widget)) {
        const wui_tk_box *box = widget->userdata
            ? (const wui_tk_box *)widget->userdata
            : (const wui_tk_box *)widget;
        return wui_tk_box_params_resolve(box, basis);
    }
    wui_tk_box_params p = { 0 };
    p.direction = WUI_TK_BOX_STACK;
    p.align = WUI_TK_CSS_ALIGN_STRETCH;
    return p;
}

static flex_axis axis_fixed(float value) {
    flex_axis a = { 0 };
    a.kind = FLEX_FIXED;
    a.value = value;
    return a;
}

static flex_axis axis_weighted(flex_axis axis, const wui_tk_css_style *style) {
    axis.grow = ((style->has_flags & WUI_TK_CSS_HAS_FLEX_GROW) != 0u && isfinite(style->flex_grow))
        ? fmaxf(0.0f, style->flex_grow) : 1.0f;
    axis.shrink = ((style->has_flags & WUI_TK_CSS_HAS_FLEX_SHRINK) != 0u && isfinite(style->flex_shrink))
        ? fmaxf(0.0f, style->flex_shrink) : 1.0f;
    return axis;
}

static WUI_TK_LAYOUT_NOINLINE flex_axis axis_sizing_slow(
    const wui_tk_widget *widget,
    int axis,
    float basis,
    bool grow,
    bool placing) {
    const wui_tk_css_style *style = &widget->style;
    const wui_tk_css_scale_ctx *scale = &widget->style_scale;
    int32_t fixed = wui_tk_fixed_axis_px(widget, axis);
    wui_tk_css_value min_v = axis == 0 ? style->min_width : style->min_height;
    wui_tk_css_value max_v = axis == 0 ? style->max_width : style->max_height;
    wui_tk_css_value val = axis == 0 ? style->width : style->height;

    if (fixed > 0 &&
        (min_v.unit == WUI_TK_CSS_UNIT_AUTO || min_v.unit == WUI_TK_CSS_UNIT_NONE) &&
        (max_v.unit == WUI_TK_CSS_UNIT_AUTO || max_v.unit == WUI_TK_CSS_UNIT_NONE)) {
        return axis_weighted(axis_fixed((float)fixed), style);
    }
    flex_axis out = { 0 };
    /* A percentage of the unbounded extent inside a scroll container is indefinite, so
       it behaves as auto, as a percentage of an auto-sized CSS box does. */
    bool definite = basis < 1e9f;
    out.min = (min_v.unit != WUI_TK_CSS_UNIT_AUTO &&
               min_v.unit != WUI_TK_CSS_UNIT_NONE &&
               (definite || min_v.unit != WUI_TK_CSS_UNIT_PERCENT))
        ? wui_tk_css_value_resolve(min_v, basis, 0.0f, scale) : 0.0f;
    float max_lim = (max_v.unit != WUI_TK_CSS_UNIT_AUTO &&
                     max_v.unit != WUI_TK_CSS_UNIT_NONE &&
                     (definite || max_v.unit != WUI_TK_CSS_UNIT_PERCENT))
        ? wui_tk_css_value_resolve(max_v, basis, (float)INT32_MAX, scale) : (float)INT32_MAX;
    if (axis == 0 && min_v.unit == WUI_TK_CSS_UNIT_MAX_CONTENT) {
        out.min = widget->impl.max_content_width;
    }
    out.min = fmaxf(0.0f, out.min);
    out.max = fmaxf(out.min, max_lim);
    out = axis_weighted(out, style);
    if (fixed > 0) {
        float size = fminf(out.max, fmaxf(out.min, (float)fixed));
        return axis_weighted(axis_fixed(size), style);
    }
    if (out.max == 0.0f) {
        return axis_weighted(axis_fixed(0.0f), style);
    }
    if (val.unit == WUI_TK_CSS_UNIT_PERCENT && placing) {
        out.kind = FLEX_PERCENT;
        out.value = fminf(1.0f, fmaxf(0.0f, val.val / 100.0f));
        return out;
    }
    if (val.unit == WUI_TK_CSS_UNIT_PERCENT && !definite) {
        out.kind = FLEX_FIT;
        return out;
    }
    if (axis == 0 && val.unit == WUI_TK_CSS_UNIT_MAX_CONTENT) {
        out.kind = FLEX_FIXED;
        out.value = fminf(out.max, fmaxf(out.min, widget->impl.max_content_width));
        return out;
    }
    if (val.unit != WUI_TK_CSS_UNIT_AUTO &&
        val.unit != WUI_TK_CSS_UNIT_NONE &&
        val.unit != WUI_TK_CSS_UNIT_GROW &&
        val.unit != WUI_TK_CSS_UNIT_MAX_CONTENT) {
        float size = wui_tk_css_value_resolve(val, basis, 0.0f, scale);
        out.kind = FLEX_FIXED;
        out.value = fminf(out.max, fmaxf(out.min, size));
        return out;
    }
    out.kind = ((grow || val.unit == WUI_TK_CSS_UNIT_GROW) && placing) ? FLEX_GROW : FLEX_FIT;
    return out;
}

static inline flex_axis axis_sizing(
    const wui_tk_widget *widget,
    int axis,
    float basis,
    bool grow,
    bool placing) {
    const wui_tk_css_style *style = &widget->style;
    if (WUI_TK_LAYOUT_LIKELY((style->has_flags &
                              (WUI_TK_CSS_HAS_FLEX_GROW | WUI_TK_CSS_HAS_FLEX_SHRINK)) == 0u)) {
        int32_t fixed = wui_tk_fixed_axis_px(widget, axis);
        uint32_t min_u = axis == 0 ? style->min_width.unit : style->min_height.unit;
        uint32_t max_u = axis == 0 ? style->max_width.unit : style->max_height.unit;
        if (WUI_TK_LAYOUT_LIKELY((min_u | max_u) == 0u)) {
            if (fixed > 0) {
                return (flex_axis){
                    .kind = FLEX_FIXED,
                    .value = (float)fixed,
                    .min = 0.0f,
                    .max = 0.0f,
                    .grow = 1.0f,
                    .shrink = 1.0f
                };
            }
            uint32_t val_u = axis == 0 ? style->width.unit : style->height.unit;
            if (WUI_TK_LAYOUT_LIKELY(val_u == 0u)) {
                return (flex_axis){
                    .kind = (grow && placing) ? FLEX_GROW : FLEX_FIT,
                    .value = 0.0f,
                    .min = 0.0f,
                    .max = (float)INT32_MAX,
                    .grow = 1.0f,
                    .shrink = 1.0f
                };
            }
        }
    }
    return axis_sizing_slow(widget, axis, basis, grow, placing);
}

static float axis_clamp(const flex_axis *axis, float natural) {
    if (axis->kind == FLEX_FIXED) {
        return axis->value;
    }
    return fminf(axis->max, fmaxf(axis->min, natural));
}

static float axis_stretch(const flex_axis *axis, float content) {
    return fmaxf(axis->min, fminf(content, axis->max));
}

static wui_tk_insets2i child_margin(const wui_tk_widget *widget, const float basis[2]) {
    const wui_tk_css_box *m = &widget->style.margin;
    if ((m->edges[0].unit | m->edges[1].unit | m->edges[2].unit | m->edges[3].unit) == 0u) {
        return (wui_tk_insets2i){ 0, 0, 0, 0 };
    }
    wui_tk_vec2i parent = wui_tk_vec2i_make(round_edge(basis[0]), round_edge(basis[1]));
    return wui_tk_css_resolve_insets(*m, parent, &widget->style_scale, true);
}

static float margin_start(const wui_tk_insets2i *margin, int axis) {
    return (float)(axis == 0 ? margin->left : margin->top);
}

static float margin_end(const wui_tk_insets2i *margin, int axis) {
    return (float)(axis == 0 ? margin->right : margin->bottom);
}

static bool axis_resizable(const flex_axis *axis) {
    return axis->kind != FLEX_FIXED && axis->kind != FLEX_PERCENT && axis->shrink > 0.0f;
}

static bool axis_grows(const flex_axis *axis) {
    return axis->kind == FLEX_GROW && axis->grow > 0.0f;
}

/* Returns the WUI_TK_SCROLL_AXIS_* bit of the growth axis of a scroll container, the axis on
   which its content extends past the viewport and its children measure without the viewport
   limit, or 0 for a container that does not scroll. Items of a nowrap row or column follow
   each other on its main axis, the lines of a wrapping one stack on its cross axis, and a
   stack grows downward as a CSS block box does. On the other axis children receive the
   viewport extent, as in a container that does not scroll. */
static uint8_t scroll_growth_axis(const layout_node *node) {
    const wui_tk_box_params *p = &node->params;
    bool vertical = p->direction == WUI_TK_BOX_STACK ||
                    ((p->wrap == WUI_TK_CSS_WRAP_NONE) == (p->direction == WUI_TK_BOX_COLUMN));
    return (uint8_t)(node->scroll_axes & (vertical ? WUI_TK_SCROLL_AXIS_Y : WUI_TK_SCROLL_AXIS_X));
}

static uint8_t axis_bit(int axis) {
    return axis == 0 ? WUI_TK_SCROLL_AXIS_X : WUI_TK_SCROLL_AXIS_Y;
}

/* Returns true when the style of widget sets min-width (axis 0) or min-height (axis 1) to a
   value other than auto. */
static bool explicit_min(const wui_tk_widget *widget, int axis) {
    wui_tk_css_unit unit = (wui_tk_css_unit)(axis == 0
        ? widget->style.min_width.unit : widget->style.min_height.unit);
    return unit != WUI_TK_CSS_UNIT_AUTO && unit != WUI_TK_CSS_UNIT_NONE;
}

/* Returns the CSS automatic minimum size on axis of a child of a scroll container, the
   size below which it does not shrink: the explicit min-width or min-height when set, 0
   for a child that is itself a scroll container, and otherwise the natural size, which
   stands in for the CSS min-content size that wui_tk does not compute. rule supplies the
   sizing of the child on axis. */
static float auto_minimum(const layout_node *child, const flex_axis *rule, int axis) {
    if (child->scroll_axes || explicit_min(child->widget, axis)) {
        return rule->min;
    }
    return axis_clamp(rule, child->natural[axis]);
}

static WUI_TK_LAYOUT_NOINLINE void distribute_space(
    layout_pass *pass,
    size_t first,
    size_t count,
    int axis,
    float inner_axis,
    bool floors,
    float *remaining) {
    if (!pass_reserve_scratch(pass, count)) {
        return;
    }
    wui_tk_flex_item stack_items[64];
    wui_tk_flex_item *items = stack_items;
    if (count > sizeof(stack_items) / sizeof(stack_items[0])) {
        if (!pass_reserve_flex(pass, count)) {
            return;
        }
        items = pass->flex_items;
    }
    for (size_t i = 0u; i < count; i++) {
        const layout_node *child = &pass->nodes[first + i];
        flex_axis rule = axis_sizing(child->widget, axis, inner_axis, false, true);
        items[i] = (wui_tk_flex_item){
            .size = child->size[axis],
            .min_size = floors ? auto_minimum(child, &rule, axis) : rule.min,
            .max_size = rule.max,
            .grow = rule.grow,
            .shrink = rule.shrink,
            .can_grow = axis_grows(&rule) ? 1u : 0u,
            .can_shrink = axis_resizable(&rule) ? 1u : 0u,
            .reserved = { 0u, 0u }
        };
    }
    *remaining = wui_tk_flex_distribute_space(items, count, *remaining, pass->scratch);
    for (size_t i = 0u; i < count; i++) {
        pass->nodes[first + i].size[axis] = items[i].size;
    }
}

static void place_node(
    layout_pass *pass,
    size_t index,
    const float pos[2],
    const float size[2]);

static float child_gap(const wui_tk_box_params *params, size_t count) {
    return count > 1u ? (float)params->gap * (float)(count - 1u) : 0.0f;
}

static void content_extent(
    const wui_tk_box_params *params,
    const float available[2],
    float out[2]) {
    out[0] = fmaxf(0.0f, available[0] - ((float)params->padding.left + (float)params->padding.right));
    out[1] = fmaxf(0.0f, available[1] - ((float)params->padding.top + (float)params->padding.bottom));
}

static wui_tk_css_align child_align(const wui_tk_widget *widget, wui_tk_css_align parent) {
    const wui_tk_css_style *style = &widget->style;
    return (style->has_flags & WUI_TK_CSS_HAS_ALIGN_SELF) != 0u
        ? (wui_tk_css_align)style->align_self
        : parent;
}

static float flow_percent_basis(
    const layout_node *child,
    int axis,
    const float inner[2],
    float gaps) {
    float start = margin_start(&child->margin, axis);
    float end = margin_end(&child->margin, axis);
    return fmaxf(0.0f, inner[axis] - start - end - gaps);
}

static float flow_hypothetical(
    const layout_node *child,
    int axis,
    const float inner[2],
    bool placing) {
    flex_axis rule = axis_sizing(child->widget, axis, inner[axis], false, placing);
    if (rule.kind == FLEX_PERCENT) {
        float percent_basis = flow_percent_basis(child, axis, inner, 0.0f);
        return fminf(rule.max, fmaxf(rule.min, rule.value * percent_basis));
    }
    return axis_clamp(&rule, child->natural[axis]);
}

static void place_flow_line(
    layout_pass *pass,
    layout_node *node,
    size_t first,
    size_t count,
    const float content[2],
    const float inner[2],
    int main,
    int cross,
    float cross_pos,
    float cross_size) {
    wui_tk_box_params p = node->params;
    float gaps = child_gap(&p, count);
    float total = 0.0f;
    bool can_grow = false;
    bool can_shrink = false;
    layout_node *children = pass->nodes + first;
    for (size_t i = 0u; i < count; i++) {
        layout_node *child = &children[i];
        wui_tk_css_align align = child_align(child->widget, (wui_tk_css_align)p.align);
        child->align = (uint8_t)align;
        bool stretch = align == WUI_TK_CSS_ALIGN_STRETCH;
        flex_axis main_axis = axis_sizing(child->widget, main, inner[main], false, true);
        if (WUI_TK_LAYOUT_UNLIKELY(main_axis.kind == FLEX_PERCENT)) {
            float percent_basis = flow_percent_basis(child, main, inner, gaps);
            float sz = main_axis.value * percent_basis;
            child->size[main] = fminf(main_axis.max, fmaxf(main_axis.min, sz));
        } else {
            child->size[main] = axis_clamp(&main_axis, child->natural[main]);
        }
        flex_axis cross_axis = axis_sizing(child->widget, cross, inner[cross], stretch, true);
        if (WUI_TK_LAYOUT_UNLIKELY(cross_axis.kind == FLEX_PERCENT)) {
            float percent_basis = flow_percent_basis(child, cross, inner, 0.0f);
            float sz = cross_axis.value * percent_basis;
            child->size[cross] = fminf(cross_axis.max, fmaxf(cross_axis.min, sz));
        } else {
            child->size[cross] = axis_clamp(&cross_axis, child->natural[cross]);
        }
        if (axis_grows(&main_axis) && child->size[main] < main_axis.max) {
            can_grow = true;
        }
        if (axis_resizable(&main_axis) && child->size[main] > main_axis.min) {
            can_shrink = true;
        }
        if (cross_axis.kind != FLEX_FIXED && cross_axis.kind != FLEX_PERCENT) {
            float content_cross = cross_size - margin_start(&child->margin, cross) -
                                  margin_end(&child->margin, cross);
            /* Per CSS Flexbox, flex-shrink applies only on the main axis; an auto cross
               size stretches regardless of flex-shrink: 0. */
            if (stretch) {
                child->size[cross] = axis_stretch(&cross_axis, content_cross);
            } else if (cross_axis.shrink > 0.0f) {
                child->size[cross] = fminf(
                    cross_axis.max, fmaxf(cross_axis.min, fminf(child->size[cross], content_cross)));
            }
        }
        total += child->size[main] + margin_start(&child->margin, main) +
                 margin_end(&child->margin, main);
    }

    float remaining = inner[main] - total - gaps;
    if (WUI_TK_LAYOUT_UNLIKELY((remaining > LAYOUT_EPSILON && can_grow) ||
                               (remaining < -LAYOUT_EPSILON && can_shrink))) {
        bool floors = (scroll_growth_axis(node) & axis_bit(main)) != 0u;
        distribute_space(pass, first, count, main, inner[main], floors, &remaining);
        if (pass->failed) {
            return;
        }
        children = pass->nodes + first;
        total = 0.0f;
        for (size_t i = 0u; i < count; i++) {
            const layout_node *child = &children[i];
            total += child->size[main] + margin_start(&child->margin, main) +
                     margin_end(&child->margin, main);
        }
    }

    float lead = 0.0f;
    float between = 0.0f;
    if (WUI_TK_LAYOUT_UNLIKELY(p.justify != WUI_TK_CSS_JUSTIFY_START)) {
        float extra = inner[main] - total - gaps;
        if (extra < 0.0f) {
            extra = 0.0f;
        }
        switch ((wui_tk_css_justify)p.justify) {
        case WUI_TK_CSS_JUSTIFY_CENTER: lead = extra / 2.0f; break;
        case WUI_TK_CSS_JUSTIFY_END: lead = extra; break;
        case WUI_TK_CSS_JUSTIFY_SPACE_BETWEEN:
            if (count > 1u) between = extra / (float)(count - 1u);
            break;
        case WUI_TK_CSS_JUSTIFY_SPACE_AROUND:
            between = extra / (float)count;
            lead = between / 2.0f;
            break;
        case WUI_TK_CSS_JUSTIFY_SPACE_EVENLY:
            between = extra / (float)(count + 1u);
            lead = between;
            break;
        case WUI_TK_CSS_JUSTIFY_START:
        default:
            break;
        }
    }

    float cursor = content[main] + lead;
    float step_gap = (float)p.gap + between;
    bool applying = pass->applying;
    for (size_t i = 0u; i < count; i++) {
        size_t index = first + i;
        layout_node *child = &pass->nodes[index];
        wui_tk_css_align align = (wui_tk_css_align)child->align;
        float pos[2];
        float ms = margin_start(&child->margin, main);
        float cs = margin_start(&child->margin, cross);
        pos[main] = cursor + ms;
        pos[cross] = cross_pos + cs;
        if (WUI_TK_LAYOUT_UNLIKELY(align == WUI_TK_CSS_ALIGN_CENTER ||
                                   align == WUI_TK_CSS_ALIGN_END)) {
            float free_cross = cross_size - cs -
                               margin_end(&child->margin, cross) - child->size[cross];
            pos[cross] += align == WUI_TK_CSS_ALIGN_CENTER ? free_cross / 2.0f : free_cross;
        }
        float cmain = child->size[main];
        float me = margin_end(&child->margin, main);
        if (child->container && child->child_count == 0u &&
            child->scroll_axes == 0u && !child->widget->impl.scroll) {
            child->pos[0] = pos[0];
            child->pos[1] = pos[1];
            if (applying) {
                wui_tk_widget *w = child->widget;
                w->bounds = raster_rect(pos, child->size);
                w->layout_bounds = wui_tk_rect2f_make(pos[0], pos[1], child->size[0], child->size[1]);
                w->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_INVALIDATE_LAYOUT;
            }
        } else {
            place_node(pass, index, pos, child->size);
        }
        cursor += ms + cmain + me + step_gap;
    }
}

/* Returns the number of children of node, from index first, that share a line wrapped at
   the main extent of inner, and stores the cross extent of that line in line_cross. */
static size_t wrap_line(
    const layout_pass *pass,
    const layout_node *node,
    size_t first,
    const float inner[2],
    int main,
    int cross,
    float *line_cross) {
    float gap = (float)node->params.gap;
    float extent = 0.0f;
    float line = 0.0f;
    size_t count = 0u;
    for (size_t i = first; i < node->child_count; i++) {
        const layout_node *child = &pass->nodes[node->first_child + i];
        float child_main =
            flow_hypothetical(child, main, inner, true) +
            margin_start(&child->margin, main) +
            margin_end(&child->margin, main);
        if (count > 0u && extent + gap + child_main > inner[main] + LAYOUT_EPSILON) {
            break;
        }
        float child_cross =
            flow_hypothetical(child, cross, inner, true) +
            margin_start(&child->margin, cross) +
            margin_end(&child->margin, cross);
        extent += (count > 0u ? gap : 0.0f) + child_main;
        line = fmaxf(line, child_cross);
        count++;
    }
    *line_cross = line;
    return count;
}

static WUI_TK_LAYOUT_NOINLINE void place_flow_wrapped(
    layout_pass *pass,
    layout_node *node,
    const float content[2],
    const float inner[2],
    int main,
    int cross) {
    float gap = (float)node->params.gap;
    bool reverse = node->params.wrap == WUI_TK_CSS_WRAP_REVERSE;
    float span = inner[cross];
    if (reverse && scroll_growth_axis(node) != 0u) {
        /* wrap-reverse stacks lines from the cross end. In a scroll container that end moves
           past the viewport to the end of the lines, so scrolling reaches lines that overflow
           instead of leaving them above the content origin, where no offset reaches. */
        float lines = 0.0f;
        size_t count = 0u;
        for (size_t i = 0u; i < node->child_count; i += count) {
            float line_cross = 0.0f;
            count = wrap_line(pass, node, i, inner, main, cross, &line_cross);
            lines += (i > 0u ? gap : 0.0f) + line_cross;
        }
        span = fmaxf(span, lines);
    }
    float cross_cursor = reverse ? content[cross] + span : content[cross];
    size_t count = 0u;
    for (size_t i = 0u; i < node->child_count; i += count) {
        float line_cross = 0.0f;
        count = wrap_line(pass, node, i, inner, main, cross, &line_cross);
        float line_pos = reverse ? cross_cursor - line_cross : cross_cursor;
        place_flow_line(pass, node, node->first_child + i, count,
                        content, inner, main, cross, line_pos, line_cross);
        cross_cursor += reverse ? -(line_cross + gap) : (line_cross + gap);
    }
}

/* Stores the content origin and the content extent (inner) of a container, its content box,
   which children lay out over and resolve percentages against on both axes, also in a
   scroll container. */
static void content_box(const layout_node *node, float content[2], float inner[2]) {
    wui_tk_box_params p = node->params;
    content[0] = node->pos[0] + (float)p.padding.left;
    content[1] = node->pos[1] + (float)p.padding.top;
    inner[0] = node->size[0] - ((float)p.padding.left + (float)p.padding.right);
    inner[1] = node->size[1] - ((float)p.padding.top + (float)p.padding.bottom);
}

/* Stores in extent the size that ops->content_size of widget reports (0 without the
   callback) plus the border of widget, so that the size compares with the border box. */
static WUI_TK_LAYOUT_NOINLINE void virtual_extent(const wui_tk_widget *widget, float extent[2]) {
    wui_tk_vec2i size = wui_tk_custom_content_px(widget);
    wui_tk_insets2i border = wui_tk_css_border_insets(&widget->style, &widget->style_scale);
    extent[0] = (float)size.x + (float)border.left + (float)border.right;
    extent[1] = (float)size.y + (float)border.top + (float)border.bottom;
}

/* Returns the offset at which the applying pass places the children of the scroll container
   node, before their placement determines its scroll range. Estimates the maximum offset
   from the natural size of node, or from virtual_ext (see virtual_extent()) when larger, and
   lets wui_tk_scroll_placement_offset() limit the requested offset with that estimate. */
static WUI_TK_LAYOUT_NOINLINE wui_tk_vec2i placement_offset(const layout_node *node, const float virtual_ext[2]) {
    wui_tk_vec2i estimate = wui_tk_vec2i_make(
        round_edge(fmaxf(node->natural[0], virtual_ext[0]) - node->size[0]),
        round_edge(fmaxf(node->natural[1], virtual_ext[1]) - node->size[1]));
    return wui_tk_scroll_placement_offset(node->widget, node->scroll_axes, estimate);
}

static void grow_end(float end[2], float x, float y) {
    end[0] = fmaxf(end[0], x);
    end[1] = fmaxf(end[1], y);
}

/* Grows end to the end edges of the bounds of the visible descendants of widget, without
   descending below a descendant that clips. Covers the widgets that a custom layout callback
   or a separate layout pass placed, for which the current pass has no margins. */
static void widget_content_end(const wui_tk_widget *widget, float end[2]) {
    for (const wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        if (c->impl.hidden || c->impl.destroyed) {
            continue;
        }
        wui_tk_vec2i e = wui_tk_rect2i_end(c->bounds);
        grow_end(end, (float)e.x, (float)e.y);
        if (!wui_tk_widget_clips(c)) {
            widget_content_end(c, end);
        }
    }
}

/* Grows end to the end edges of the margin boxes of the in-flow children of node and of their
   descendants, without descending below a descendant that clips: that descendant's own box
   counts, the content it clips does not. */
static void node_content_end(const layout_pass *pass, const layout_node *node, float end[2]) {
    for (size_t i = 0u; i < node->child_count; i++) {
        const layout_node *child = &pass->nodes[node->first_child + i];
        if (child->out_of_flow) {
            continue;
        }
        grow_end(end,
                 child->pos[0] + child->size[0] + margin_end(&child->margin, 0),
                 child->pos[1] + child->size[1] + margin_end(&child->margin, 1));
        if (wui_tk_widget_clips(child->widget)) {
            continue;
        }
        if (child->container) {
            node_content_end(pass, child, end);
        } else {
            widget_content_end(child->widget, end);
        }
    }
}

/* Computes the maximum offset of a scroll container, its scroll extent minus its viewport,
   from the children that layout placed at offset placed. The scroll extent reaches the end
   of their content plus the end padding, or virtual_ext (see virtual_extent()) when larger.
   Then clamps the requested offset to the maximum and moves the children when the clamped
   offset differs from placed. */
static WUI_TK_LAYOUT_NOINLINE void settle_scroll(
    layout_pass *pass,
    const layout_node *node,
    wui_tk_vec2i placed,
    const float virtual_ext[2]) {
    wui_tk_box_params p = node->params;
    float end[2] = { -FLT_MAX, -FLT_MAX };
    node_content_end(pass, node, end);
    const float end_inset[2] = { (float)p.padding.right, (float)p.padding.bottom };
    const float start[2] = { node->pos[0] - (float)placed.x, node->pos[1] - (float)placed.y };
    int32_t max[2];
    for (int axis = 0; axis < 2; axis++) {
        float extent = virtual_ext[axis];
        if (end[axis] > -FLT_MAX) {
            extent = fmaxf(extent, end[axis] - start[axis] + end_inset[axis]);
        }
        max[axis] = round_edge(extent - node->size[axis]);
    }
    wui_tk_widget_scroll *scroll = node->widget->impl.scroll;
    wui_tk_vec2i requested = scroll ? scroll->offset : wui_tk_vec2i_make(0, 0);
    wui_tk_scroll_settle(node->widget, node->scroll_axes, wui_tk_vec2i_make(max[0], max[1]), placed);
    /* Wrapping at the assigned width can increase the range on a later attempt. */
    if (pass->has_width_sensitive && scroll && !wui_tk_vec2i_eq(scroll->applied, requested)) {
        scroll->offset = requested;
        pass->pending_scroll = true;
    }
}

static void place_flow_children(
    layout_pass *pass,
    layout_node *node,
    const float content[2],
    const float inner[2]) {
    wui_tk_box_params p = node->params;
    int main = p.direction == WUI_TK_BOX_COLUMN ? 1 : 0;
    int cross = 1 - main;
    if (p.wrap == WUI_TK_CSS_WRAP_NONE) {
        place_flow_line(pass, node, node->first_child, node->child_count,
                        content, inner, main, cross, content[cross], inner[cross]);
        return;
    }
    place_flow_wrapped(pass, node, content, inner, main, cross);
}

static float stack_child_size(
    const flex_axis *axis,
    float basis,
    float fill,
    float natural,
    bool plain,
    bool stretch) {
    if (plain) {
        return fill;
    }
    switch (axis->kind) {
    case FLEX_FIXED: return axis->value;
    case FLEX_PERCENT: return axis_clamp(axis, axis->value * basis);
    case FLEX_GROW: return axis_stretch(axis, fill);
    case FLEX_FIT:
    default: break;
    }
    float size = axis_clamp(axis, natural);
    return stretch ? axis_stretch(axis, fill) : size;
}

/* Returns the extent that the in-flow children of a stack scroll container stretch to or
   align within on its growth axis: the larger of the content extent inner and the largest
   size, plus margins, that a child requires there. A child with an automatic size that
   grows, stretches, or belongs to a stack that is not a box (plain) fills the extent and
   requires its automatic minimum. Any other child requires its fixed or percentage size, or
   its clamped natural size when it does not stretch, the size at which a box stack places
   it, so that center and end alignment never start it above the content origin, which no
   scroll offset reaches. */
static float stack_growth_extent(
    const layout_pass *pass,
    const layout_node *node,
    const float inner[2],
    int axis,
    bool plain) {
    float extent = inner[axis];
    for (size_t i = 0u; i < node->child_count; i++) {
        const layout_node *child = &pass->nodes[node->first_child + i];
        if (child->out_of_flow) {
            continue;
        }
        bool stretch = (axis == 0 && node->params.has_justify)
            ? false
            : child_align(child->widget, (wui_tk_css_align)node->params.align) ==
              WUI_TK_CSS_ALIGN_STRETCH;
        float start = margin_start(&child->margin, axis);
        float end = margin_end(&child->margin, axis);
        float percent = fmaxf(0.0f, inner[axis] - start - end);
        flex_axis rule = axis_sizing(child->widget, axis, inner[axis], stretch, true);
        bool fills = rule.kind == FLEX_GROW || (rule.kind == FLEX_FIT && (stretch || plain));
        float need = fills
            ? auto_minimum(child, &rule, axis)
            : stack_child_size(&rule, percent, 0.0f, child->natural[axis], false, false);
        extent = fmaxf(extent, need + start + end);
    }
    return extent;
}

/* Places the out-of-flow children of the stack node by their placement
   (wui_tk_widget_place_child()) inside its bounds. place_node() calls it after
   settle_scroll(), so that clamping the scroll offset, which moves every child, does not
   move them away from their placement. */
static WUI_TK_LAYOUT_NOINLINE void place_out_of_flow(const layout_pass *pass, const layout_node *node) {
    for (size_t i = 0u; i < node->child_count; i++) {
        const layout_node *child = &pass->nodes[node->first_child + i];
        if (child->out_of_flow) {
            wui_tk_widget_place_child(child->widget, node->widget->bounds);
        }
    }
}

static WUI_TK_LAYOUT_NOINLINE void place_stack_children(
    layout_pass *pass,
    layout_node *node,
    const float content[2],
    const float inner[2]) {
    wui_tk_box_params p = node->params;
    bool plain = !wui_tk_widget_is_box(node->widget);
    float extent[2] = { inner[0], inner[1] };
    uint8_t growth = scroll_growth_axis(node);
    for (int axis = 0; axis < 2; axis++) {
        if ((growth & axis_bit(axis)) != 0u) {
            extent[axis] = stack_growth_extent(pass, node, inner, axis, plain);
        }
    }
    for (size_t i = 0u; i < node->child_count; i++) {
        size_t index = node->first_child + i;
        layout_node *child = &pass->nodes[index];
        if (child->out_of_flow) {
            continue;
        }
        wui_tk_css_align align = child_align(child->widget, (wui_tk_css_align)p.align);
        float size[2];
        float pos[2] = { content[0], content[1] };
        for (int axis = 0; axis < 2; axis++) {
            bool use_justify = (axis == 0 && p.has_justify);
            bool stretch = !use_justify && align == WUI_TK_CSS_ALIGN_STRETCH;
            float start = margin_start(&child->margin, axis);
            float end = margin_end(&child->margin, axis);
            float fill = fmaxf(0.0f, extent[axis] - start - end);
            float percent = fmaxf(0.0f, inner[axis] - start - end);
            flex_axis rule = axis_sizing(child->widget, axis, inner[axis], stretch, true);
            size[axis] = stack_child_size(&rule, percent, fill, child->natural[axis], plain, stretch);
            float free_space = extent[axis] - start - end - size[axis];
            pos[axis] += start;
            if (use_justify) {
                switch ((wui_tk_css_justify)p.justify) {
                case WUI_TK_CSS_JUSTIFY_CENTER:
                case WUI_TK_CSS_JUSTIFY_SPACE_AROUND:
                case WUI_TK_CSS_JUSTIFY_SPACE_EVENLY:
                    pos[axis] += free_space / 2.0f;
                    break;
                case WUI_TK_CSS_JUSTIFY_END:
                    pos[axis] += free_space;
                    break;
                case WUI_TK_CSS_JUSTIFY_START:
                case WUI_TK_CSS_JUSTIFY_SPACE_BETWEEN:
                default:
                    break;
                }
            } else if (align == WUI_TK_CSS_ALIGN_CENTER) {
                pos[axis] += free_space / 2.0f;
            } else if (align == WUI_TK_CSS_ALIGN_END) {
                pos[axis] += free_space;
            }
        }
        place_node(pass, index, pos, size);
    }
}

static void place_node(
    layout_pass *pass,
    size_t index,
    const float pos[2],
    const float size[2]) {
    layout_node *node = &pass->nodes[index];
    node->pos[0] = pos[0];
    node->pos[1] = pos[1];
    node->size[0] = size[0];
    node->size[1] = size[1];
    wui_tk_widget *widget = node->widget;
    if (!node->container) {
        if (pass->applying) {
            wui_tk_widget_place(widget, raster_rect(pos, size));
            widget->layout_bounds = wui_tk_rect2f_make(pos[0], pos[1], size[0], size[1]);
        }
        return;
    }
    if (pass->applying) {
        widget->bounds = raster_rect(pos, size);
        widget->layout_bounds = wui_tk_rect2f_make(pos[0], pos[1], size[0], size[1]);
        widget->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_INVALIDATE_LAYOUT;
    }
    if (node->child_count == 0u &&
        (!pass->applying || (node->scroll_axes == 0u && !widget->impl.scroll))) {
        return;
    }
    float content[2];
    float inner[2];
    content_box(node, content, inner);
    bool scrolls = pass->applying && node->scroll_axes != 0u;
    float virtual_ext[2] = { 0.0f, 0.0f };
    wui_tk_vec2i offset = wui_tk_vec2i_make(0, 0);
    if (scrolls) {
        virtual_extent(widget, virtual_ext);
        offset = placement_offset(node, virtual_ext);
        content[0] -= (float)offset.x;
        content[1] -= (float)offset.y;
    } else if (pass->applying && widget->impl.scroll) {
        wui_tk_scroll_settle(widget, 0u, wui_tk_vec2i_make(0, 0), wui_tk_vec2i_make(0, 0));
    }
    bool stack = node->params.direction == WUI_TK_BOX_STACK;
    if (node->child_count > 0u) {
        if (stack) {
            place_stack_children(pass, node, content, inner);
        } else {
            place_flow_children(pass, node, content, inner);
        }
    }
    if (scrolls) {
        settle_scroll(pass, &pass->nodes[index], offset, virtual_ext);
    }
    if (pass->applying && stack) {
        place_out_of_flow(pass, &pass->nodes[index]);
    }
}

static wui_tk_vec2f flow_natural(layout_pass *pass, layout_node *node) {
    const float *inner = node->inner;
    wui_tk_box_params p = node->params;
    int main = p.direction == WUI_TK_BOX_COLUMN ? 1 : 0;
    int cross = 1 - main;
    bool wrap = p.wrap != WUI_TK_CSS_WRAP_NONE;
    bool measuring = pass->measuring;
    float line_main = 0.0f;
    float line_cross = 0.0f;
    float main_extent = 0.0f;
    float cross_extent = 0.0f;
    size_t line_count = 0u;
    size_t lines_done = 0u;
    float gap = (float)p.gap;
    layout_node *children = pass->nodes + node->first_child;
    size_t n = node->child_count;
    for (size_t i = 0u; i < n; i++) {
        layout_node *child = &children[i];
        wui_tk_widget *cw = child->widget;
        flex_axis ax0 = axis_sizing(cw, 0, inner[0], false, false);
        flex_axis ax1 = axis_sizing(cw, 1, inner[1], false, false);
        child->size[0] = axis_clamp(&ax0, child->natural[0]);
        child->size[1] = axis_clamp(&ax1, child->natural[1]);
        if (measuring) {
            if (child->container) {
                cw->measured_size = raster_size(child->size);
                if (child->child_count > 0u &&
                    (child->size[0] != child->natural[0] || child->size[1] != child->natural[1])) {
                    pass->needs_measure_place = true;
                }
            }
            if (WUI_TK_LAYOUT_UNLIKELY(
                    ((cw->style.has_flags & WUI_TK_CSS_HAS_ALIGN_SELF) != 0u &&
                     cw->style.align_self == WUI_TK_CSS_ALIGN_STRETCH) ||
                    cw->style.width.unit == WUI_TK_CSS_UNIT_PERCENT ||
                    cw->style.width.unit == WUI_TK_CSS_UNIT_GROW ||
                    cw->style.height.unit == WUI_TK_CSS_UNIT_PERCENT ||
                    cw->style.height.unit == WUI_TK_CSS_UNIT_GROW)) {
                pass->needs_measure_place = true;
            }
        } else if (child->container) {
            cw->measured_size = raster_size(child->size);
        }
        float child_main = child->size[main] +
            margin_start(&child->margin, main) + margin_end(&child->margin, main);
        float child_cross = child->size[cross] +
            margin_start(&child->margin, cross) + margin_end(&child->margin, cross);
        if (WUI_TK_LAYOUT_UNLIKELY(wrap && line_count > 0u &&
                                   line_main + gap + child_main > inner[main] + LAYOUT_EPSILON)) {
            main_extent = fmaxf(main_extent, line_main);
            cross_extent += (lines_done ? gap : 0.0f) + line_cross;
            lines_done++;
            line_main = 0.0f;
            line_cross = 0.0f;
            line_count = 0u;
        }
        line_main += (line_count > 0u ? gap : 0.0f) + child_main;
        line_cross = fmaxf(line_cross, child_cross);
        line_count++;
    }
    if (line_count > 0u) {
        main_extent = fmaxf(main_extent, line_main);
        cross_extent += (lines_done ? gap : 0.0f) + line_cross;
    }
    if (main == 0) {
        return wui_tk_vec2f_make(
            main_extent + (float)p.padding.left + (float)p.padding.right,
            cross_extent + (float)p.padding.top + (float)p.padding.bottom);
    }
    return wui_tk_vec2f_make(
        cross_extent + (float)p.padding.left + (float)p.padding.right,
        main_extent + (float)p.padding.top + (float)p.padding.bottom);
}

static WUI_TK_LAYOUT_NOINLINE wui_tk_vec2f stack_natural(layout_pass *pass, layout_node *node) {
    const float *inner = node->inner;
    wui_tk_box_params p = node->params;
    wui_tk_vec2f extent = wui_tk_vec2f_make(0.0f, 0.0f);
    for (size_t i = 0u; i < node->child_count; i++) {
        layout_node *child = &pass->nodes[node->first_child + i];
        if (child->out_of_flow) {
            continue;
        }
        for (int axis = 0; axis < 2; axis++) {
            flex_axis ax = axis_sizing(child->widget, axis, inner[axis], false, false);
            child->size[axis] = axis_clamp(&ax, child->natural[axis]);
        }
        if (child->container) {
            child->widget->measured_size = raster_size(child->size);
        }
        extent.x = fmaxf(extent.x, child->size[0] + (float)child->margin.left + (float)child->margin.right);
        extent.y = fmaxf(extent.y, child->size[1] + (float)child->margin.top + (float)child->margin.bottom);
    }
    return wui_tk_vec2f_make(
        extent.x + (float)p.padding.left + (float)p.padding.right,
        extent.y + (float)p.padding.top + (float)p.padding.bottom);
}

static void collect_node(
    layout_pass *pass,
    size_t index,
    wui_tk_widget *widget,
    const float available[2],
    bool is_container) {
    layout_node *node = &pass->nodes[index];
    node->widget = widget;
    node->container = is_container ? 1u : 0u;
    uint8_t s_axes = widget_scroll_axes_fast(widget);
    node->scroll_axes = s_axes;
    if (WUI_TK_LAYOUT_UNLIKELY(s_axes != 0u)) {
        pass->needs_measure_place = true;
    }
    if (!is_container) {
        if (widget->ops && widget->ops->width_sensitive) {
            pass->has_width_sensitive = true;
        }
        wui_tk_vec2i measured;
        if (pass->measuring) {
            wui_tk_constraints constraints = { 0 };
            constraints.max = wui_tk_vec2i_make(round_edge(available[0]), round_edge(available[1]));
            measured = wui_tk_widget_measure(widget, constraints);
        } else {
            measured = widget->measured_size;
        }
        node->natural[0] = (float)measured.x;
        node->natural[1] = (float)measured.y;
        return;
    }

    if (pass->measuring) {
        widget->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_INVALIDATE_MEASURE;
    }
    if (!widget->first_child) {
        node->first_child = (uint32_t)pass->count;
        node->child_count = 0u;
        if (widget->ops && wui_tk_widget_is_box(widget)) {
            wui_tk_vec2i basis = wui_tk_vec2i_make(round_edge(available[0]), round_edge(available[1]));
            const wui_tk_box *box = widget->userdata
                ? (const wui_tk_box *)widget->userdata
                : (const wui_tk_box *)widget;
            node->params = wui_tk_box_params_resolve(box, basis);
            content_extent(&node->params, available, node->inner);
            node->natural[0] = (float)node->params.padding.left + (float)node->params.padding.right;
            node->natural[1] = (float)node->params.padding.top + (float)node->params.padding.bottom;
        } else {
            node->params = (wui_tk_box_params){
                .direction = WUI_TK_BOX_STACK,
                .align = WUI_TK_CSS_ALIGN_STRETCH,
            };
            node->inner[0] = fmaxf(0.0f, available[0]);
            node->inner[1] = fmaxf(0.0f, available[1]);
            node->natural[0] = 0.0f;
            node->natural[1] = 0.0f;
        }
        return;
    }
    wui_tk_vec2i basis = wui_tk_vec2i_make(round_edge(available[0]), round_edge(available[1]));
    node->params = node_params(widget, basis);
    content_extent(&node->params, available, node->inner);
    bool stack = node->params.direction == WUI_TK_BOX_STACK;
    if (pass->measuring &&
        (stack || node->params.wrap != WUI_TK_CSS_WRAP_NONE ||
         node->params.align == WUI_TK_CSS_ALIGN_STRETCH)) {
        pass->needs_measure_place = true;
    }
    size_t count = 0u;
    for (wui_tk_widget *child = widget->first_child; child; child = child->next_sibling) {
        if (!child->impl.hidden) {
            count++;
        }
    }
    size_t first = pass->count;
    if (!pass_reserve(pass, count)) {
        return;
    }
    pass->count += count;
    node = &pass->nodes[index];
    node->first_child = (uint32_t)first;
    node->child_count = (uint32_t)count;

    float inner[2] = { node->inner[0], node->inner[1] };
    uint8_t growth = scroll_growth_axis(node);
    size_t slot = first;
    bool measuring = pass->measuring;
    for (wui_tk_widget *child = widget->first_child; child; child = child->next_sibling) {
        if (child->impl.hidden) {
            continue;
        }
        layout_node *entry = &pass->nodes[slot];
        entry->margin = child_margin(child, inner);
        bool max_content = wui_tk_widget_sizes_to_max_content(child);
        if (!stack && !child->first_child && !child->ops && !max_content) {
            uint8_t child_scroll = widget_scroll_axes_fast(child);
            if (WUI_TK_LAYOUT_LIKELY(child_scroll == 0u)) {
                entry->widget = child;
                entry->container = 1u;
                entry->out_of_flow = 0u;
                entry->scroll_axes = 0u;
                entry->first_child = (uint32_t)pass->count;
                entry->child_count = 0u;
                entry->natural[0] = 0.0f;
                entry->natural[1] = 0.0f;
                if (measuring) {
                    child->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_INVALIDATE_MEASURE;
                }
                slot++;
                continue;
            }
        }
        float child_available[2] = {
            fmaxf(0.0f, inner[0] - ((float)entry->margin.left + (float)entry->margin.right)),
            fmaxf(0.0f, inner[1] - ((float)entry->margin.top + (float)entry->margin.bottom))
        };
        if ((growth & WUI_TK_SCROLL_AXIS_X) != 0u || max_content) {
            child_available[0] = LAYOUT_UNBOUNDED;
        }
        if ((growth & WUI_TK_SCROLL_AXIS_Y) != 0u) {
            child_available[1] = LAYOUT_UNBOUNDED;
        }
        bool child_container = !stack && is_layout_container(child, false);
        collect_node(pass, slot, child, child_available, child_container);
        if (pass->failed) {
            return;
        }
        entry = &pass->nodes[slot];
        if (WUI_TK_LAYOUT_UNLIKELY(max_content) && measuring && child_container) {
            /* Remeasuring at the assigned width can widen the natural size later in the pass,
               and the placing pass starts from those sizes, so keep the width found here.
               wui_tk_widget_measure() stores the width of the other children. */
            child->impl.max_content_width = entry->natural[0];
        }
        entry->out_of_flow = (stack && child->impl.placement.kind != WUI_TK_PLACE_FILL) ? 1u : 0u;
        slot++;
    }
    node = &pass->nodes[index];
    wui_tk_vec2f natural = stack ? stack_natural(pass, node) : flow_natural(pass, node);
    node->natural[0] = natural.x;
    node->natural[1] = natural.y;
}

static WUI_TK_LAYOUT_NOINLINE void compute_naturals(layout_pass *pass) {
    for (size_t i = pass->count; i-- > 0u;) {
        layout_node *node = &pass->nodes[i];
        if (!node->container || node->child_count == 0u) {
            continue;
        }
        wui_tk_vec2f natural = node->params.direction == WUI_TK_BOX_STACK
            ? stack_natural(pass, node)
            : flow_natural(pass, node);
        node->natural[0] = natural.x;
        node->natural[1] = natural.y;
    }
}

static WUI_TK_LAYOUT_NOINLINE bool remeasure_width_sensitive(layout_pass *pass) {
    if (!pass->has_width_sensitive) {
        return false;
    }
    bool changed = false;
    for (size_t i = 0u; i < pass->count; i++) {
        layout_node *node = &pass->nodes[i];
        wui_tk_widget *widget = node->widget;
        if (node->container || !widget->ops || !widget->ops->width_sensitive) {
            continue;
        }
        wui_tk_constraints constraints = { 0 };
        if (node->out_of_flow) {
            /* Out-of-flow stack children are skipped by place_stack_children(), so node->size
             * stays 0; only remeasure if place_out_of_flow() clamped their placed width. */
            if (!pass->applying || widget->bounds.width >= widget->measured_size.x) {
                continue;
            }
            constraints.max = wui_tk_vec2i_make(widget->bounds.width, INT32_MAX);
        } else {
            int32_t width = raster_rect(node->pos, node->size).width;
            constraints.min = wui_tk_vec2i_make(width, 0);
            constraints.max = wui_tk_vec2i_make(width, INT32_MAX);
        }
        wui_tk_vec2i natural = wui_tk_widget_measure(widget, constraints);
        if (wui_tk_vec2i_eq(natural, raster_size(node->natural))) {
            continue;
        }
        node->natural[0] = (float)natural.x;
        node->natural[1] = (float)natural.y;
        changed = true;
    }
    return changed;
}

/* Fast single-pass checks for simple auto-sized flow boxes (ROW/COLUMN, no wrap,
 * align=start, justify=start, no scroll, no margins, no CSS size overrides or flex
 * weights, and only box / empty-leaf descendants). Falls back to the full layout_pass
 * on any other tree or on overflow/clamping, guaranteeing bit-exact results. */
static inline bool widget_is_simple_sizing(const wui_tk_widget *w) {
    const wui_tk_css_style *s = &w->style;
    if ((s->has_flags & (WUI_TK_CSS_HAS_FLEX_GROW | WUI_TK_CSS_HAS_FLEX_SHRINK |
                         WUI_TK_CSS_HAS_ALIGN_SELF |
                         WUI_TK_CSS_HAS_OVERFLOW_X | WUI_TK_CSS_HAS_OVERFLOW_Y)) != 0u) {
        return false;
    }
    if ((s->width.unit | s->height.unit | s->min_width.unit | s->max_width.unit |
         s->min_height.unit | s->max_height.unit) != 0u) {
        return false;
    }
    const wui_tk_css_box *m = &s->margin;
    if ((m->edges[0].unit | m->edges[1].unit | m->edges[2].unit | m->edges[3].unit) != 0u) {
        return false;
    }
    return true;
}

static inline bool box_fast_params(
    const wui_tk_widget *widget,
    wui_tk_vec2i basis,
    wui_tk_box_params *out) {
    if (!wui_tk_widget_is_box(widget)) {
        return false;
    }
    const wui_tk_box *box = widget->userdata
        ? (const wui_tk_box *)widget->userdata
        : (const wui_tk_box *)widget;
    *out = wui_tk_box_params_resolve(box, basis);
    return out->direction != WUI_TK_BOX_STACK &&
           out->wrap == WUI_TK_CSS_WRAP_NONE &&
           out->align == WUI_TK_CSS_ALIGN_START &&
           out->justify == WUI_TK_CSS_JUSTIFY_START;
}

static bool measure_box_fast(
    wui_tk_widget *widget,
    int32_t avail_w,
    int32_t avail_h,
    int32_t *out_w,
    int32_t *out_h) {
    if (WUI_TK_LAYOUT_UNLIKELY(widget_scroll_axes_fast(widget) != 0u)) {
        return false;
    }
    wui_tk_box_params p;
    if (WUI_TK_LAYOUT_UNLIKELY(!box_fast_params(widget, wui_tk_vec2i_make(avail_w, avail_h), &p))) {
        return false;
    }
    int64_t pad_w = (int64_t)p.padding.left + p.padding.right;
    int64_t pad_h = (int64_t)p.padding.top + p.padding.bottom;
    int64_t inner_w = (int64_t)avail_w - pad_w;
    int64_t inner_h = (int64_t)avail_h - pad_h;
    if (WUI_TK_LAYOUT_UNLIKELY(inner_w < 0 || inner_h < 0 ||
                               inner_w >= 1000000 || inner_h >= 1000000)) {
        return false;
    }
    bool is_col = (p.direction == WUI_TK_BOX_COLUMN);
    int32_t gap = p.gap;
    int64_t main_ext = 0;
    int32_t cross_ext = 0;
    uint32_t count = 0u;
    for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        if (WUI_TK_LAYOUT_UNLIKELY(c->impl.hidden)) {
            continue;
        }
        if (WUI_TK_LAYOUT_UNLIKELY(!widget_is_simple_sizing(c))) {
            return false;
        }
        int32_t cw, ch;
        if (!c->first_child && !c->ops) {
            cw = wui_tk_fixed_axis_px(c, 0);
            ch = wui_tk_fixed_axis_px(c, 1);
            c->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_INVALIDATE_MEASURE;
            c->measured_size = wui_tk_vec2i_make(cw, ch);
        } else {
            if (WUI_TK_LAYOUT_UNLIKELY(c->impl.fixed_size.x > 0 || c->impl.fixed_size.y > 0)) {
                return false;
            }
            if (WUI_TK_LAYOUT_UNLIKELY(!measure_box_fast(c, (int32_t)inner_w, (int32_t)inner_h, &cw, &ch))) {
                return false;
            }
            c->measured_size = wui_tk_vec2i_make(cw, ch);
        }
        int32_t cm = is_col ? ch : cw;
        int32_t cc = is_col ? cw : ch;
        if (count > 0u) {
            main_ext += gap;
        }
        main_ext += cm;
        if (cc > cross_ext) {
            cross_ext = cc;
        }
        if (WUI_TK_LAYOUT_UNLIKELY(main_ext >= 1000000 || cross_ext >= 1000000)) {
            return false;
        }
        count++;
    }
    int64_t total_w = (is_col ? (int64_t)cross_ext : main_ext) + pad_w;
    int64_t total_h = (is_col ? main_ext : (int64_t)cross_ext) + pad_h;
    if (WUI_TK_LAYOUT_UNLIKELY(total_w > avail_w || total_h > avail_h ||
                               total_w >= 1000000 || total_h >= 1000000)) {
        return false;
    }
    widget->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_INVALIDATE_MEASURE;
    *out_w = (int32_t)total_w;
    *out_h = (int32_t)total_h;
    return true;
}

static inline void set_widget_bounds_int(
    wui_tk_widget *w,
    int32_t x,
    int32_t y,
    int32_t width,
    int32_t height) {
    w->bounds = wui_tk_rect2i_make(x, y, width, height);
    w->layout_bounds = wui_tk_rect2f_make((float)x, (float)y, (float)width, (float)height);
    w->impl.invalidation &= (uint8_t)~WUI_TK_WIDGET_INVALIDATE_LAYOUT;
}

static bool place_box_fast(
    wui_tk_widget *widget,
    int32_t x,
    int32_t y,
    int32_t avail_w,
    int32_t avail_h,
    bool is_root,
    int32_t *out_w,
    int32_t *out_h) {
    if (WUI_TK_LAYOUT_UNLIKELY(widget_scroll_axes_fast(widget) != 0u || widget->impl.scroll != NULL)) {
        return false;
    }
    wui_tk_box_params p;
    if (WUI_TK_LAYOUT_UNLIKELY(!box_fast_params(widget, wui_tk_vec2i_make(avail_w, avail_h), &p))) {
        return false;
    }
    int64_t pad_w = (int64_t)p.padding.left + p.padding.right;
    int64_t pad_h = (int64_t)p.padding.top + p.padding.bottom;
    int64_t inner_w = (int64_t)avail_w - pad_w;
    int64_t inner_h = (int64_t)avail_h - pad_h;
    if (WUI_TK_LAYOUT_UNLIKELY(inner_w < 0 || inner_h < 0 ||
                               inner_w >= 1000000 || inner_h >= 1000000)) {
        return false;
    }
    bool is_col = (p.direction == WUI_TK_BOX_COLUMN);
    int32_t gap = p.gap;
    int64_t cx = (int64_t)x + p.padding.left;
    int64_t cy = (int64_t)y + p.padding.top;
    if (WUI_TK_LAYOUT_UNLIKELY(cx <= -1000000 || cx >= 1000000 ||
                               cy <= -1000000 || cy >= 1000000)) {
        return false;
    }
    int64_t main_ext = 0;
    int32_t cross_ext = 0;
    uint32_t count = 0u;
    int64_t cursor = is_col ? cy : cx;
    for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        if (WUI_TK_LAYOUT_UNLIKELY(c->impl.hidden)) {
            continue;
        }
        if (WUI_TK_LAYOUT_UNLIKELY(!widget_is_simple_sizing(c))) {
            return false;
        }
        if (WUI_TK_LAYOUT_UNLIKELY(cursor <= -1000000 || cursor >= 1000000)) {
            return false;
        }
        int32_t child_x = (int32_t)(is_col ? cx : cursor);
        int32_t child_y = (int32_t)(is_col ? cursor : cy);
        int32_t cw, ch;
        if (!c->first_child && !c->ops) {
            if (WUI_TK_LAYOUT_UNLIKELY(c->impl.scroll != NULL)) {
                return false;
            }
            cw = wui_tk_fixed_axis_px(c, 0);
            ch = wui_tk_fixed_axis_px(c, 1);
            c->measured_size = wui_tk_vec2i_make(cw, ch);
            set_widget_bounds_int(c, child_x, child_y, cw, ch);
        } else {
            if (WUI_TK_LAYOUT_UNLIKELY(c->impl.fixed_size.x > 0 || c->impl.fixed_size.y > 0)) {
                return false;
            }
            if (WUI_TK_LAYOUT_UNLIKELY(
                    !place_box_fast(c, child_x, child_y, (int32_t)inner_w, (int32_t)inner_h, false, &cw, &ch))) {
                return false;
            }
            c->measured_size = wui_tk_vec2i_make(cw, ch);
        }
        int32_t cm = is_col ? ch : cw;
        int32_t cc = is_col ? cw : ch;
        if (count > 0u) {
            main_ext += gap;
        }
        main_ext += cm;
        if (cc > cross_ext) {
            cross_ext = cc;
        }
        if (WUI_TK_LAYOUT_UNLIKELY(main_ext >= 1000000 || cross_ext >= 1000000)) {
            return false;
        }
        cursor += (int64_t)cm + gap;
        count++;
    }
    int64_t total_w = (is_col ? (int64_t)cross_ext : main_ext) + pad_w;
    int64_t total_h = (is_col ? main_ext : (int64_t)cross_ext) + pad_h;
    if (WUI_TK_LAYOUT_UNLIKELY(total_w > avail_w || total_h > avail_h ||
                               total_w >= 1000000 || total_h >= 1000000)) {
        return false;
    }
    if (is_root) {
        set_widget_bounds_int(widget, x, y, avail_w, avail_h);
    } else {
        set_widget_bounds_int(widget, x, y, (int32_t)total_w, (int32_t)total_h);
    }
    *out_w = (int32_t)total_w;
    *out_h = (int32_t)total_h;
    return true;
}

static WUI_TK_LAYOUT_NOINLINE wui_tk_vec2i layout_measure_full(
    wui_tk_widget *root,
    wui_tk_constraints constraints) {
    layout_pass pass;
    pass_init(&pass, true, false);
    float available[2] = { (float)constraints.max.x, (float)constraints.max.y };
    float size[2] = { 0.0f, 0.0f };
    if (!pass_start(&pass)) {
        pass_destroy(&pass);
        return wui_tk_vec2i_make(0, 0);
    }
    collect_node(&pass, 0u, root, available, true);
    if (!pass.failed) {
        size[0] = fminf(fmaxf(pass.nodes[0].natural[0], 0.0f), available[0]);
        size[1] = fminf(fmaxf(pass.nodes[0].natural[1], 0.0f), available[1]);
        bool skip_place = !pass.needs_measure_place &&
                          !pass.has_width_sensitive &&
                          available[0] >= 0.0f && available[1] >= 0.0f &&
                          size[0] == pass.nodes[0].natural[0] &&
                          size[1] == pass.nodes[0].natural[1] &&
                          size[0] < 1e6f && size[1] < 1e6f;
        if (skip_place) {
            root->measured_size = raster_size(size);
        } else {
            for (int attempt = 0; !pass.failed && attempt < 4; attempt++) {
                if (attempt > 0) {
                    compute_naturals(&pass);
                    size[0] = fminf(fmaxf(pass.nodes[0].natural[0], 0.0f), available[0]);
                    size[1] = fminf(fmaxf(pass.nodes[0].natural[1], 0.0f), available[1]);
                }
                float origin[2] = { 0.0f, 0.0f };
                place_node(&pass, 0u, origin, size);
                if (!pass.has_width_sensitive || !remeasure_width_sensitive(&pass)) {
                    break;
                }
                if (attempt == 3) {
                    wui_tk_widget_invalidate_flags(root, WUI_TK_WIDGET_INVALIDATE_MEASURE);
                }
            }
            for (size_t i = 0u; !pass.failed && i < pass.count; i++) {
                layout_node *node = &pass.nodes[i];
                if (node->container) {
                    node->widget->measured_size = raster_size(node->size);
                }
            }
        }
    }
    bool failed = pass.failed;
    pass_destroy(&pass);
    if (failed) {
        return wui_tk_vec2i_make(0, 0);
    }
    wui_tk_vec2i natural = wui_tk_vec2i_make(round_edge(size[0]), round_edge(size[1]));
    wui_tk_vec2i hi = wui_tk_vec2i_max(constraints.max, constraints.min);
    return wui_tk_vec2i_clamp(natural, constraints.min, hi);
}

static WUI_TK_LAYOUT_NOINLINE void layout_place_full(
    wui_tk_widget *root,
    wui_tk_rect2i bounds) {
    layout_pass pass;
    pass_init(&pass, false, true);
    float size[2] = { (float)bounds.width, (float)bounds.height };
    float pos[2] = { (float)bounds.x, (float)bounds.y };
    if (!pass_start(&pass)) {
        pass_destroy(&pass);
        return;
    }
    collect_node(&pass, 0u, root, size, is_layout_container(root, true));
    for (int attempt = 0; !pass.failed && attempt < 4; attempt++) {
        if (attempt > 0) {
            compute_naturals(&pass);
        }
        pass.pending_scroll = false;
        place_node(&pass, 0u, pos, size);
        if (!pass.has_width_sensitive || !remeasure_width_sensitive(&pass)) {
            break;
        }
        if (attempt == 3) {
            wui_tk_widget_invalidate_flags(root, WUI_TK_WIDGET_INVALIDATE_MEASURE);
        }
    }
    if (pass.pending_scroll) {
        for (size_t i = 0; i < pass.count; i++) {
            const layout_node *node = &pass.nodes[i];
            if (node->container && node->scroll_axes && node->widget->impl.scroll) {
                wui_tk_widget_scroll *scroll = node->widget->impl.scroll;
                scroll->offset = scroll->applied;
            }
        }
    }
    pass_destroy(&pass);
}

wui_tk_vec2i wui_tk_layout_measure(wui_tk_widget *root, wui_tk_constraints constraints) {
    if (!root) {
        return wui_tk_vec2i_make(0, 0);
    }
    if (WUI_TK_LAYOUT_LIKELY(constraints.max.x >= 0 && constraints.max.y >= 0 &&
                             constraints.max.x < 1000000 && constraints.max.y < 1000000)) {
        int32_t fw = 0, fh = 0;
        if (WUI_TK_LAYOUT_LIKELY(measure_box_fast(root, constraints.max.x, constraints.max.y, &fw, &fh))) {
            wui_tk_vec2i natural = wui_tk_vec2i_make(fw, fh);
            root->measured_size = natural;
            wui_tk_vec2i hi = wui_tk_vec2i_max(constraints.max, constraints.min);
            return wui_tk_vec2i_clamp(natural, constraints.min, hi);
        }
    }
    return layout_measure_full(root, constraints);
}

void wui_tk_layout_place(wui_tk_widget *root, wui_tk_rect2i bounds) {
    if (!root) {
        return;
    }
    if (WUI_TK_LAYOUT_LIKELY(bounds.width >= 0 && bounds.height >= 0 &&
                             bounds.width < 1000000 && bounds.height < 1000000 &&
                             bounds.x > -1000000 && bounds.x < 1000000 &&
                             bounds.y > -1000000 && bounds.y < 1000000)) {
        int32_t fw = 0, fh = 0;
        if (WUI_TK_LAYOUT_LIKELY(place_box_fast(root, bounds.x, bounds.y,
                                                bounds.width, bounds.height, true, &fw, &fh))) {
            return;
        }
    }
    layout_place_full(root, bounds);
}

static bool flex_feq(float a, float b) {
    float d = a - b;
    return d < 0.01f && d > -0.01f;
}

float wui_tk_flex_distribute_space(
    wui_tk_flex_item *items,
    size_t count,
    float remaining_space,
    size_t *scratch_indices) {
    if (!items || count == 0u) {
        return remaining_space;
    }
    size_t stack_idx[64];
    size_t *idx_buf = scratch_indices ? scratch_indices : stack_idx;
    if (!scratch_indices && count > 64u) {
        idx_buf = (size_t *)malloc(count * sizeof(size_t));
        if (!idx_buf) {
            return remaining_space;
        }
    }

    float rem = remaining_space;
    if (rem > 0.01f) {
        size_t growing = 0u;
        for (size_t i = 0u; i < count; i++) {
            if (items[i].can_grow != 0u && items[i].grow > 0.0f &&
                items[i].size < items[i].max_size) {
                idx_buf[growing++] = i;
            }
        }
        while (rem > 0.01f && growing > 0u) {
            float lowest = FLT_MAX;
            float second = FLT_MAX;
            for (size_t i = 0u; i < growing; i++) {
                const wui_tk_flex_item *c = &items[idx_buf[i]];
                float lvl = c->size / c->grow;
                if (flex_feq(lvl, lowest)) continue;
                if (lvl < lowest) {
                    second = lowest;
                    lowest = lvl;
                } else {
                    second = wui_tk_min_f(second, lvl);
                }
            }
            float wsum = 0.0f;
            for (size_t i = 0u; i < growing; i++) {
                const wui_tk_flex_item *c = &items[idx_buf[i]];
                if (flex_feq(c->size / c->grow, lowest)) {
                    wsum += c->grow;
                }
            }
            if (!(wsum > 0.0f)) break;
            float delta = rem / wsum;
            if (second < FLT_MAX) {
                delta = wui_tk_min_f(delta, second - lowest);
            }
            bool moved = false;
            for (size_t i = 0u; i < growing; i++) {
                wui_tk_flex_item *c = &items[idx_buf[i]];
                if (!flex_feq(c->size / c->grow, lowest)) continue;
                float before = c->size;
                float target = wui_tk_min_f(c->max_size, (lowest + delta) * c->grow);
                if (target < before) target = before;
                c->size = target;
                rem -= (target - before);
                if (target >= c->max_size) {
                    idx_buf[i--] = idx_buf[--growing];
                }
                if (target != before) moved = true;
            }
            if (!moved) break;
        }
    } else if (rem < -0.01f) {
        size_t resizable = 0u;
        for (size_t i = 0u; i < count; i++) {
            if (items[i].can_shrink != 0u && items[i].shrink > 0.0f &&
                items[i].size > items[i].min_size) {
                idx_buf[resizable++] = i;
            }
        }
        while (rem < -0.01f && resizable > 0u) {
            float wsum = 0.0f;
            for (size_t i = 0u; i < resizable; i++) {
                wsum += items[idx_buf[i]].shrink;
            }
            if (!(wsum > 0.0f)) break;
            float mean_w = wsum / (float)resizable;
            float largest = 0.0f;
            float second = 0.0f;
            float delta = rem;
            for (size_t i = 0u; i < resizable; i++) {
                float sz = items[idx_buf[i]].size;
                if (flex_feq(sz, largest)) continue;
                if (sz > largest) {
                    second = largest;
                    largest = sz;
                }
                if (sz < largest) {
                    second = wui_tk_max_f(second, sz);
                    delta = second - largest;
                }
            }
            float step_min = rem / (float)resizable;
            if (step_min > delta) delta = step_min;
            bool moved = false;
            for (size_t i = 0u; i < resizable; i++) {
                wui_tk_flex_item *c = &items[idx_buf[i]];
                if (!flex_feq(c->size, largest)) continue;
                float before = c->size;
                float share = delta * (c->shrink / mean_w);
                float next_sz = wui_tk_max_f(c->min_size, before + share);
                c->size = next_sz;
                rem -= (next_sz - before);
                if (next_sz <= c->min_size) {
                    idx_buf[i--] = idx_buf[--resizable];
                }
                if (next_sz != before) moved = true;
            }
            if (!moved) break;
        }
    }

    if (!scratch_indices && idx_buf != stack_idx) {
        free(idx_buf);
    }
    return rem;
}
