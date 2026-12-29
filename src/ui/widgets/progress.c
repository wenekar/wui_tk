/* Retained progress indicator widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/widgets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define PROGRESS_CELLS 12
#define PROGRESS_H 6
#define PROGRESS_TICK_MS 80u
#define PROGRESS_BUSY_SHARE 4

static wui_tk_progress *progress_of(wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF(widget, wui_tk_progress, widget);
}

static wui_tk_vec2i progress_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_progress *progress = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_progress, widget) : NULL;
    if (!progress) {
        return wui_tk_vec2i_make(0, 0);
    }
    int32_t advance = wui_tk_widget_cell_w(widget);
    int32_t cell_h = wui_tk_widget_cell_h(widget);
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0);
    wui_tk_vec2i extent = wui_tk_insets2i_extent(pad);
    wui_tk_vec2i border = wui_tk_insets2i_extent(wui_tk_widget_border_insets(widget));
    int64_t width = advance > 0 ? (int64_t)PROGRESS_CELLS * advance : 160;
    int32_t height = cell_h > 0 ? cell_h / 2 : PROGRESS_H;
    if (height < PROGRESS_H) {
        height = PROGRESS_H;
    }
    wui_tk_vec2i natural = wui_tk_vec2i_make(
        wui_tk_sat_i32(width + extent.x + border.x),
        wui_tk_sat_i32((int64_t)height + extent.y + border.y));
    return wui_tk_constraints_clamp(constraints, natural);
}

static void progress_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_progress *progress = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_progress, widget) : NULL;
    if (!progress || !paint) {
        return;
    }
    wui_tk_rect2i bounds = wui_tk_paint_bounds(paint);
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(&widget->style, &widget->style_scale);
    wui_tk_rect2i fill = {0};
    wui_tk_rect2i content = bounds;
    if (wui_tk_paint_box(paint, bounds, &box, &fill)) {
        content = fill;
    }
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0);
    content = wui_tk_rect2i_apply_insets(content, pad);
    if (wui_tk_rect2i_is_empty(content)) {
        return;
    }
    wui_tk_color track_color = (widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
        ? widget->style.bg_color : wui_tk_rgba(58u, 64u, 78u, 255u);
    wui_tk_color bar_color = (widget->style.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u
        ? widget->style.border_color : wui_tk_rgba(76u, 141u, 255u, 255u);
    int32_t radius = content.height / 2;
    wui_tk_paint_rounded_rect(paint, content, radius, track_color);
    wui_tk_rect2i bar = content;
    if (progress->state.indeterminate) {
        int32_t span = content.width / PROGRESS_BUSY_SHARE;
        if (span < 1) {
            span = content.width;
        }
        int64_t travel = (int64_t)content.width - span;
        int64_t phase = progress->state.phase;
        if (phase < 0) {
            phase = -phase;
        }
        int64_t period = travel > 0 ? 2 * travel : 1;
        int64_t offset = travel > 0 ? (phase * travel / 40) % period : 0;
        if (offset > travel) {
            offset = period - offset;
        }
        bar.x = wui_tk_sat_i32((int64_t)content.x + offset);
        bar.width = span;
    } else {
        double w = (double)content.width * (double)wui_tk_progress_value(progress);
        if (!isfinite(w) || w <= 0.0) {
            bar.width = 0;
        } else if (w >= (double)content.width) {
            bar.width = content.width;
        } else {
            bar.width = (int32_t)w;
        }
    }
    if (bar.width <= 0) {
        return;
    }
    wui_tk_paint_rounded_rect(paint, bar, radius, bar_color);
}

static uint64_t progress_tick(wui_tk_widget *widget, uint64_t now_ms) {
    wui_tk_progress *progress = progress_of(widget);
    if (!progress->state.indeterminate) {
        return 0u;
    }
    if (progress->state.next_tick == 0u) {
        progress->state.next_tick = now_ms > UINT64_MAX - PROGRESS_TICK_MS
            ? UINT64_MAX : now_ms + PROGRESS_TICK_MS;
    } else if (now_ms >= progress->state.next_tick) {
        progress->state.phase = (progress->state.phase + 1) % 80;
        uint64_t cur = progress->state.next_tick;
        uint64_t steps = (now_ms - cur) / PROGRESS_TICK_MS + 1u;
        progress->state.next_tick = steps > (UINT64_MAX - cur) / PROGRESS_TICK_MS
            ? UINT64_MAX : cur + steps * PROGRESS_TICK_MS;
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
    return progress->state.next_tick;
}

static bool progress_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    static _Thread_local char value[32];
    const wui_tk_progress *progress = WUI_TK_CONTAINER_OF(widget, const wui_tk_progress, widget);
    float v = wui_tk_progress_value(progress);
    if (!isfinite(v) || v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    snprintf(value, sizeof(value), "%d%%", (int)(v * 100.0f + 0.5f));
    out->role = WUI_TK_ACCESSIBILITY_ROLE_PROGRESS_INDICATOR;
    out->value = value;
    if (progress->state.indeterminate) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_BUSY;
    } else {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_READ_ONLY;
    }
    return true;
}

static const wui_tk_widget_ops PROGRESS_OPS = {
    .name = "progress",
    .measure_px = progress_measure,
    .paint_px = progress_paint,
    .tick = progress_tick,
    .accessibility = progress_accessibility
};

void wui_tk_progress_init(wui_tk_progress *progress) {
    if (!progress) {
        return;
    }
    *progress = (wui_tk_progress){0};
    wui_tk_widget_init(&progress->widget, &PROGRESS_OPS, NULL);
    wui_tk_widget_set_builtin_identity(&progress->widget, "progress", "progress");
}

wui_tk_widget *wui_tk_progress_widget(wui_tk_progress *progress) {
    return progress ? &progress->widget : NULL;
}

wui_tk_progress *wui_tk_progress_new(wui_tk_widget *parent) {
    wui_tk_progress *widget = malloc(sizeof(*widget));
    if (!widget) {
        return NULL;
    }
    wui_tk_progress_init(widget);
    return wui_tk_widget_finish_new(&widget->widget, parent, true) ? widget : NULL;
}

void wui_tk_progress_set_value(wui_tk_progress *progress, float value) {
    if (!progress) {
        return;
    }
    wui_tk_progress_widget(progress);
    if (!isfinite(value) || value < 0.0f) value = 0.0f;
    if (value > 1.0f) value = 1.0f;
    if (value == progress->state.value) {
        return;
    }
    progress->state.value = value;
    wui_tk_widget_invalidate_flags(&progress->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

float wui_tk_progress_value(const wui_tk_progress *progress) {
    return progress ? progress->state.value : 0.0f;
}

void wui_tk_progress_set_indeterminate(wui_tk_progress *progress, bool indeterminate) {
    if (!progress) {
        return;
    }
    wui_tk_progress_widget(progress);
    if (progress->state.indeterminate == indeterminate) {
        return;
    }
    progress->state.indeterminate = indeterminate;
    progress->state.next_tick = 0u;
    wui_tk_widget_invalidate_flags(&progress->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

bool wui_tk_progress_is_indeterminate(const wui_tk_progress *progress) {
    return progress && progress->state.indeterminate;
}
