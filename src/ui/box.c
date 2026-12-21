/* Retained flex container box widget (row / column / stack). */

#include "ui_internal.h"
#include "wui_tk/audit.h"

#include <limits.h>
#include <stdlib.h>

wui_tk_box_params wui_tk_box_params_resolve(const wui_tk_box *box, wui_tk_vec2i basis) {
    wui_tk_box_params out = { 0 };
    out.direction = box ? box->direction : (uint8_t)WUI_TK_BOX_ROW;
    out.align = WUI_TK_CSS_ALIGN_START;
    out.justify = WUI_TK_CSS_JUSTIFY_START;
    if (!box) {
        return out;
    }
    const wui_tk_css_style *style = &box->widget.style;
    const wui_tk_css_scale_ctx *scale = &box->widget.style_scale;
    if ((style->has_flags & WUI_TK_CSS_HAS_FLEX_DIRECTION) != 0u &&
        out.direction != WUI_TK_BOX_STACK) {
        out.direction = (style->flex_direction == WUI_TK_CSS_FLEX_COLUMN)
            ? (uint8_t)WUI_TK_BOX_COLUMN
            : (uint8_t)WUI_TK_BOX_ROW;
    }
    if ((style->has_flags & WUI_TK_CSS_HAS_ALIGN_ITEMS) != 0u) {
        out.align = style->align_items;
    }
    if ((style->has_flags & WUI_TK_CSS_HAS_JUSTIFY_CONTENT) != 0u) {
        out.justify = style->justify_content;
        out.has_justify = true;
    }
    if ((style->has_flags & WUI_TK_CSS_HAS_FLEX_WRAP) != 0u) {
        out.wrap = style->flex_wrap;
    }
    out.padding = wui_tk_css_resolve_insets(style->padding, basis, scale, true);
    wui_tk_insets2i border = wui_tk_css_border_insets(style, scale);
    out.padding.top = wui_tk_sat_i32((int64_t)out.padding.top + border.top);
    out.padding.right = wui_tk_sat_i32((int64_t)out.padding.right + border.right);
    out.padding.bottom = wui_tk_sat_i32((int64_t)out.padding.bottom + border.bottom);
    out.padding.left = wui_tk_sat_i32((int64_t)out.padding.left + border.left);
    float main_basis = (float)(out.direction == WUI_TK_BOX_COLUMN ? basis.y : basis.x);
    out.gap = wui_tk_css_resolve_int(style->gap, main_basis, 0.0f, scale, true);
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
    .paint = box_paint,
    .measure = box_measure,
    .layout = box_layout,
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
