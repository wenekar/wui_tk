/* Retained flex container box widget (row / column / stack). */

#include "ui_internal.h"
#include "wui_tk/audit.h"

#include <limits.h>
#include <stdlib.h>

#if defined(__GNUC__) || defined(__clang__)
#  define WUI_TK_BOX_NOINLINE __attribute__((noinline))
#  define WUI_TK_BOX_LIKELY(x) __builtin_expect(!!(x), 1)
#  define WUI_TK_BOX_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#  define WUI_TK_BOX_NOINLINE
#  define WUI_TK_BOX_LIKELY(x) (x)
#  define WUI_TK_BOX_UNLIKELY(x) (x)
#endif

static WUI_TK_BOX_NOINLINE void box_params_resolve_padding_slow(
    const wui_tk_css_style *style,
    wui_tk_vec2i basis,
    const wui_tk_css_scale_ctx *scale,
    wui_tk_box_params *out) {
    out->padding = wui_tk_css_resolve_insets(style->padding, basis, scale, true);
}

static WUI_TK_BOX_NOINLINE void box_params_add_border_slow(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale,
    wui_tk_box_params *out) {
    wui_tk_insets2i border = wui_tk_css_border_insets(style, scale);
    out->padding.top = wui_tk_sat_i32((int64_t)out->padding.top + border.top);
    out->padding.right = wui_tk_sat_i32((int64_t)out->padding.right + border.right);
    out->padding.bottom = wui_tk_sat_i32((int64_t)out->padding.bottom + border.bottom);
    out->padding.left = wui_tk_sat_i32((int64_t)out->padding.left + border.left);
}

static WUI_TK_BOX_NOINLINE int32_t box_params_resolve_gap_slow(
    const wui_tk_css_style *style,
    wui_tk_vec2i basis,
    const wui_tk_css_scale_ctx *scale,
    uint8_t direction) {
    float main_basis = (float)(direction == WUI_TK_BOX_COLUMN ? basis.y : basis.x);
    return wui_tk_css_resolve_int(style->gap, main_basis, 0.0f, scale, true);
}

wui_tk_box_params wui_tk_box_params_resolve(const wui_tk_box *box, wui_tk_vec2i basis) {
    wui_tk_box_params out = { 0 };
    out.direction = box ? box->direction : (uint8_t)WUI_TK_BOX_ROW;
    out.align = WUI_TK_CSS_ALIGN_START;
    out.justify = WUI_TK_CSS_JUSTIFY_START;
    if (WUI_TK_BOX_UNLIKELY(!box)) {
        return out;
    }
    const wui_tk_css_style *style = &box->widget.style;
    const wui_tk_css_scale_ctx *scale = &box->widget.style_scale;
    uint32_t flags = style->has_flags;
    if (WUI_TK_BOX_UNLIKELY((flags & (WUI_TK_CSS_HAS_FLEX_DIRECTION |
                                      WUI_TK_CSS_HAS_ALIGN_ITEMS |
                                      WUI_TK_CSS_HAS_JUSTIFY_CONTENT |
                                      WUI_TK_CSS_HAS_FLEX_WRAP)) != 0u)) {
        if ((flags & WUI_TK_CSS_HAS_FLEX_DIRECTION) != 0u &&
            out.direction != WUI_TK_BOX_STACK) {
            out.direction = (style->flex_direction == WUI_TK_CSS_FLEX_COLUMN)
                ? (uint8_t)WUI_TK_BOX_COLUMN
                : (uint8_t)WUI_TK_BOX_ROW;
        }
        if ((flags & WUI_TK_CSS_HAS_ALIGN_ITEMS) != 0u) {
            out.align = style->align_items;
        }
        if ((flags & WUI_TK_CSS_HAS_JUSTIFY_CONTENT) != 0u) {
            out.justify = style->justify_content;
            out.has_justify = true;
        }
        if ((flags & WUI_TK_CSS_HAS_FLEX_WRAP) != 0u) {
            out.wrap = style->flex_wrap;
        }
    }
    float dpi = wui_tk_css_dpi_scale(scale->dpi_scale);
    const wui_tk_css_box *pad = &style->padding;
    uint32_t pad_units = pad->edges[0].unit | pad->edges[1].unit |
                         pad->edges[2].unit | pad->edges[3].unit;
    if (pad_units != 0u) {
        if (WUI_TK_BOX_LIKELY(pad_units == WUI_TK_CSS_UNIT_PX)) {
            out.padding.top = pad->edges[0].unit == WUI_TK_CSS_UNIT_PX
                ? wui_tk_css_float_to_int(pad->edges[0].val * dpi, true) : 0;
            out.padding.right = pad->edges[1].unit == WUI_TK_CSS_UNIT_PX
                ? wui_tk_css_float_to_int(pad->edges[1].val * dpi, true) : 0;
            out.padding.bottom = pad->edges[2].unit == WUI_TK_CSS_UNIT_PX
                ? wui_tk_css_float_to_int(pad->edges[2].val * dpi, true) : 0;
            out.padding.left = pad->edges[3].unit == WUI_TK_CSS_UNIT_PX
                ? wui_tk_css_float_to_int(pad->edges[3].val * dpi, true) : 0;
        } else {
            box_params_resolve_padding_slow(style, basis, scale, &out);
        }
    }
    if (WUI_TK_BOX_UNLIKELY((flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u)) {
        box_params_add_border_slow(style, scale, &out);
    }
    uint32_t gap_unit = style->gap.unit;
    if (gap_unit == WUI_TK_CSS_UNIT_PX) {
        out.gap = wui_tk_css_float_to_int(style->gap.val * dpi, true);
    } else if (WUI_TK_BOX_UNLIKELY(gap_unit != WUI_TK_CSS_UNIT_AUTO)) {
        out.gap = box_params_resolve_gap_slow(style, basis, scale, out.direction);
    }
    return out;
}

static const wui_tk_box *box_of(const wui_tk_widget *widget) {
    if (!widget) {
        return NULL;
    }
    return widget->userdata ? (const wui_tk_box *)widget->userdata : (const wui_tk_box *)widget;
}

static wui_tk_vec2i box_measure(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    return wui_tk_layout_measure((wui_tk_widget *)widget, constraints);
}

static void box_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    wui_tk_layout_place(widget, bounds);
}

static void box_debug_parts(const wui_tk_widget *widget, wui_tk_debug_parts *out) {
    const wui_tk_box *box = box_of(widget);
    if (!box) {
        return;
    }
    wui_tk_box_params p = wui_tk_box_params_resolve(box, wui_tk_rect2i_size(widget->bounds));
    wui_tk_debug_part(out, "content", -1, wui_tk_rect2i_apply_insets(widget->bounds, p.padding));
}

static void box_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    wui_tk_paint_box_style style = wui_tk_paint_box_style_of(&widget->style, &widget->style_scale);
    (void)wui_tk_paint_box(paint, wui_tk_paint_bounds(paint), &style, NULL);
}

static const wui_tk_widget_ops BOX_OPS = {
    .name = "box",
    .paint_px = box_paint,
    .measure_px = box_measure,
    .layout_px = box_layout,
    .debug_parts = box_debug_parts,
};

bool wui_tk_widget_is_box(const wui_tk_widget *widget) {
    return widget && widget->ops == &BOX_OPS;
}

static void box_ensure_init(wui_tk_box *box) {
    if (box && !box->widget.ops) {
        wui_tk_box_init(box);
    }
}

void wui_tk_box_init(wui_tk_box *box) {
    if (!box) {
        return;
    }
    wui_tk_widget_init(&box->widget, &BOX_OPS, box);
    box->direction = WUI_TK_BOX_ROW;
}

wui_tk_widget *wui_tk_box_widget(wui_tk_box *box) {
    return box ? &box->widget : NULL;
}

static wui_tk_widget *box_new(wui_tk_widget *parent, wui_tk_box_direction direction) {
    wui_tk_box *box = malloc(sizeof(*box));
    if (!box) {
        return NULL;
    }
    wui_tk_box_init(box);
    wui_tk_box_set_direction(box, direction);
    return wui_tk_widget_finish_new(&box->widget, parent, true) ? &box->widget : NULL;
}

wui_tk_widget *wui_tk_row_new(wui_tk_widget *parent) {
    return box_new(parent, WUI_TK_BOX_ROW);
}

wui_tk_widget *wui_tk_column_new(wui_tk_widget *parent) {
    return box_new(parent, WUI_TK_BOX_COLUMN);
}

wui_tk_widget *wui_tk_stack_new(wui_tk_widget *parent) {
    return box_new(parent, WUI_TK_BOX_STACK);
}

void wui_tk_box_set_direction(wui_tk_box *box, wui_tk_box_direction direction) {
    if (!box) {
        return;
    }
    box_ensure_init(box);
    if (box->direction == (uint8_t)direction) {
        return;
    }
    box->direction = (uint8_t)direction;
    wui_tk_widget_invalidate_flags(&box->widget, WUI_TK_WIDGET_INVALIDATE_MEASURE);
}
