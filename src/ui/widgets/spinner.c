/* Retained spinner widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/widgets.h"

#include <math.h>
#include <stdlib.h>

#define SPINNER_TICK_MS 90u
#define SPINNER_STEPS 8

static wui_tk_spinner *spinner_of(wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF(widget, wui_tk_spinner, widget);
}

static int32_t spinner_span(const wui_tk_spinner *spinner) {
    return spinner->state.cell_span > 0 ? spinner->state.cell_span : 1;
}

static bool spinner_definite_size(wui_tk_css_value v, int32_t basis) {
    return v.unit == WUI_TK_CSS_UNIT_PX ||
           v.unit == WUI_TK_CSS_UNIT_EM ||
           v.unit == WUI_TK_CSS_UNIT_REM ||
           v.unit == WUI_TK_CSS_UNIT_CH ||
           (v.unit == WUI_TK_CSS_UNIT_PERCENT && basis < INT32_MAX / 2);
}

static int32_t spinner_axis_px(
    wui_tk_css_value v,
    int32_t lo,
    int32_t hi,
    const wui_tk_css_scale_ctx *scale) {
    if (lo == hi) {
        return hi;
    }
    int32_t resolved = wui_tk_css_resolve_int(v, (float)hi, 0.0f, scale, true);
    return wui_tk_clamp_i32(resolved, lo, wui_tk_max_i32(hi, lo));
}

static wui_tk_vec2i spinner_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_spinner *spinner = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_spinner, widget) : NULL;
    if (!spinner) {
        return wui_tk_vec2i_make(0, 0);
    }
    const wui_tk_css_style *style = &widget->style;
    const wui_tk_css_scale_ctx *scale = &widget->style_scale;
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(scale, style->padding, 0);
    wui_tk_vec2i extent = wui_tk_insets2i_extent(pad);
    wui_tk_vec2i border = wui_tk_insets2i_extent(wui_tk_widget_border_insets(widget));
    int64_t chrome_x = (int64_t)extent.x + border.x;
    int64_t chrome_y = (int64_t)extent.y + border.y;

    bool has_w = spinner_definite_size(style->width, constraints.max.x);
    bool has_h = spinner_definite_size(style->height, constraints.max.y);
    wui_tk_vec2i natural;
    if (has_w || has_h) {
        int32_t css_w = has_w
            ? spinner_axis_px(style->width, constraints.min.x, constraints.max.x, scale)
            : 0;
        int32_t css_h = has_h
            ? spinner_axis_px(style->height, constraints.min.y, constraints.max.y, scale)
            : 0;
        if (has_w && has_h) {
            natural = wui_tk_vec2i_make(css_w, css_h);
        } else if (has_w) {
            int64_t inner = (int64_t)css_w > chrome_x ? (int64_t)css_w - chrome_x : 0;
            natural = wui_tk_vec2i_make(css_w, wui_tk_sat_i32(inner + chrome_y));
        } else {
            int64_t inner = (int64_t)css_h > chrome_y ? (int64_t)css_h - chrome_y : 0;
            natural = wui_tk_vec2i_make(wui_tk_sat_i32(inner + chrome_x), css_h);
        }
    } else {
        int32_t side = spinner_span(spinner);
        if ((style->has_flags & WUI_TK_CSS_HAS_FONT_SIZE) != 0u) {
            float font_px = wui_tk_css_font_size(
                style, scale, wui_tk_css_root_font_size(scale));
            int32_t px = wui_tk_css_float_to_int(font_px, true);
            if (px < 1) {
                px = 1;
            }
            natural = wui_tk_vec2i_make(
                wui_tk_sat_i32((int64_t)px * side + chrome_x),
                wui_tk_sat_i32((int64_t)px * side + chrome_y));
        } else {
            int32_t advance = wui_tk_widget_cell_w(widget);
            int32_t cell_h = wui_tk_widget_cell_h(widget);
            natural = wui_tk_vec2i_make(
                wui_tk_sat_i32((int64_t)advance * side + chrome_x),
                wui_tk_sat_i32((int64_t)cell_h * side + chrome_y));
        }
    }
    return wui_tk_constraints_clamp(constraints, natural);
}

static void spinner_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_spinner *spinner = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_spinner, widget) : NULL;
    if (!spinner || !paint) {
        return;
    }
    wui_tk_rect2i bounds = wui_tk_paint_bounds(paint);
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(&widget->style, &widget->style_scale);
    wui_tk_rect2i content = bounds;
    wui_tk_rect2i fill = {0};
    if (wui_tk_paint_box(paint, bounds, &box, &fill)) {
        content = fill;
    }
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0);
    content = wui_tk_rect2i_apply_insets(content, pad);
    if (wui_tk_rect2i_is_empty(content)) {
        return;
    }
    wui_tk_color base_fg = (widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? widget->style.text_color : wui_tk_rgba(255u, 255u, 255u, 255u);
    wui_tk_color color = wui_tk_color_opacity(base_fg, wui_tk_css_effective_opacity(&widget->style));
    int32_t side = content.width < content.height ? content.width : content.height;
    int32_t dot = side / 5;
    if (dot < 1) {
        dot = 1;
    }
    int32_t radius = (side - dot) / 2;
    wui_tk_vec2i center = wui_tk_vec2i_make(
        wui_tk_sat_i32((int64_t)content.x + content.width / 2),
        wui_tk_sat_i32((int64_t)content.y + content.height / 2));
    for (int32_t i = 0; i < SPINNER_STEPS; i++) {
        int32_t step = (spinner->state.phase + i) % SPINNER_STEPS;
        float angle = (float)step * 6.2831853f / (float)SPINNER_STEPS;
        float opacity = 0.15f + 0.85f * (float)(SPINNER_STEPS - i) / (float)SPINNER_STEPS;
        double dx = round((double)center.x + (double)cosf(angle) * (double)radius) - (double)(dot / 2);
        double dy = round((double)center.y + (double)sinf(angle) * (double)radius) - (double)(dot / 2);
        int32_t rx = !isfinite(dx) ? 0 : (dx >= (double)INT32_MAX ? INT32_MAX : (dx <= (double)INT32_MIN ? INT32_MIN : (int32_t)dx));
        int32_t ry = !isfinite(dy) ? 0 : (dy >= (double)INT32_MAX ? INT32_MAX : (dy <= (double)INT32_MIN ? INT32_MIN : (int32_t)dy));
        wui_tk_rect2i rect = wui_tk_rect2i_make(rx, ry, dot, dot);
        wui_tk_paint_rounded_rect(paint, rect, dot / 2, wui_tk_color_opacity(color, opacity));
    }
}

static uint64_t spinner_tick(wui_tk_widget *widget, uint64_t now_ms) {
    wui_tk_spinner *spinner = spinner_of(widget);
    if (!spinner->state.running) {
        return 0u;
    }
    if (spinner->state.next_tick == 0u) {
        spinner->state.next_tick = now_ms > UINT64_MAX - SPINNER_TICK_MS
            ? UINT64_MAX : now_ms + SPINNER_TICK_MS;
    } else if (now_ms >= spinner->state.next_tick) {
        spinner->state.phase = (spinner->state.phase + 1) % SPINNER_STEPS;
        uint64_t cur = spinner->state.next_tick;
        uint64_t steps = (now_ms - cur) / SPINNER_TICK_MS + 1u;
        spinner->state.next_tick = steps > (UINT64_MAX - cur) / SPINNER_TICK_MS
            ? UINT64_MAX : cur + steps * SPINNER_TICK_MS;
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
    return spinner->state.next_tick;
}

static bool spinner_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    (void)widget;
    out->role = WUI_TK_ACCESSIBILITY_ROLE_PROGRESS_INDICATOR;
    out->states |= WUI_TK_ACCESSIBILITY_STATE_BUSY;
    return true;
}

static const wui_tk_widget_ops SPINNER_OPS = {
    .name = "spinner",
    .measure_px = spinner_measure,
    .paint_px = spinner_paint,
    .tick = spinner_tick,
    .accessibility = spinner_accessibility
};

void wui_tk_spinner_init(wui_tk_spinner *spinner) {
    if (!spinner) {
        return;
    }
    *spinner = (wui_tk_spinner){0};
    spinner->state.running = true;
    spinner->state.cell_span = 1;
    wui_tk_widget_init(&spinner->widget, &SPINNER_OPS, NULL);
    wui_tk_widget_set_builtin_identity(&spinner->widget, "spinner", "spinner");
}

wui_tk_widget *wui_tk_spinner_widget(wui_tk_spinner *spinner) {
    return spinner ? &spinner->widget : NULL;
}

wui_tk_spinner *wui_tk_spinner_new(wui_tk_widget *parent) {
    wui_tk_spinner *widget = malloc(sizeof(*widget));
    if (!widget) {
        return NULL;
    }
    wui_tk_spinner_init(widget);
    return wui_tk_widget_finish_new(&widget->widget, parent, true) ? widget : NULL;
}

void wui_tk_spinner_set_cell_span(wui_tk_spinner *spinner, int32_t cells) {
    if (!spinner) {
        return;
    }
    if (cells < 1) {
        cells = 1;
    }
    if (spinner->state.cell_span == cells) {
        return;
    }
    spinner->state.cell_span = cells;
    wui_tk_widget_invalidate(&spinner->widget);
}

int32_t wui_tk_spinner_cell_span(const wui_tk_spinner *spinner) {
    return spinner ? spinner_span(spinner) : 1;
}

void wui_tk_spinner_set_running(wui_tk_spinner *spinner, bool running) {
    if (!spinner) {
        return;
    }
    if (spinner->state.running == running) {
        return;
    }
    spinner->state.running = running;
    spinner->state.next_tick = 0u;
    wui_tk_widget_invalidate_flags(&spinner->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

bool wui_tk_spinner_is_running(const wui_tk_spinner *spinner) {
    return spinner && spinner->state.running;
}
