/* Retained spinner widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/widgets.h"

#include <stdlib.h>
#include <math.h>
#include <stdio.h>

#define SPINNER_TICK_MS 90u
#define SPINNER_STEPS 8

static wui_tk_spinner *spinner_of(wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF(widget, wui_tk_spinner, widget);
}

static int32_t spinner_span(const wui_tk_spinner *spinner) {
    return spinner->state.cell_span > 0 ? spinner->state.cell_span : 1;
}

static wui_tk_vec2i spinner_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_spinner *spinner = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_spinner, widget) : NULL;
    if (!spinner) {
        return wui_tk_vec2i_make(0, 0);
    }
    int32_t advance = wui_tk_widget_cell_w(widget);
    int32_t cell_h = wui_tk_widget_cell_h(widget);
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0);
    wui_tk_vec2i extent = wui_tk_insets2i_extent(pad);
    int32_t border = wui_tk_widget_border_width(widget);
    int32_t side = spinner_span(spinner);
    wui_tk_vec2i natural = wui_tk_vec2i_make(
        advance * side + extent.x + 2 * border,
        cell_h * side + extent.y + 2 * border);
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
        content.x + content.width / 2,
        content.y + content.height / 2);
    for (int32_t i = 0; i < SPINNER_STEPS; i++) {
        int32_t step = (spinner->state.phase + i) % SPINNER_STEPS;
        float angle = (float)step * 6.2831853f / (float)SPINNER_STEPS;
        float opacity = 0.15f + 0.85f * (float)(SPINNER_STEPS - i) / (float)SPINNER_STEPS;
        wui_tk_rect2i rect = wui_tk_rect2i_make(
            (int32_t)lroundf((float)center.x + cosf(angle) * (float)radius) - dot / 2,
            (int32_t)lroundf((float)center.y + sinf(angle) * (float)radius) - dot / 2,
            dot,
            dot);
        wui_tk_paint_rounded_rect(paint, rect, dot / 2, wui_tk_color_opacity(color, opacity));
    }
}

static uint64_t spinner_tick(wui_tk_widget *widget, uint64_t now_ms) {
    wui_tk_spinner *spinner = spinner_of(widget);
    if (!spinner->state.running) {
        return 0u;
    }
    if (spinner->state.next_tick == 0u) {
        spinner->state.next_tick = now_ms + SPINNER_TICK_MS;
    } else if (now_ms >= spinner->state.next_tick) {
        spinner->state.phase = (spinner->state.phase + 1) % SPINNER_STEPS;
        while (now_ms >= spinner->state.next_tick) {
            spinner->state.next_tick += SPINNER_TICK_MS;
        }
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
    .measure = spinner_measure,
    .paint = spinner_paint,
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
    wui_tk_spinner_widget(spinner);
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
    wui_tk_spinner_widget(spinner);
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
