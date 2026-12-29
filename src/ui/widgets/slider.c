/* Retained slider widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/widgets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum {
    SLIDER_HOVERED = 1u << 0,
    SLIDER_PRESSED = 1u << 1
};

#define SLIDER_TRACK_CELLS 8
#define SLIDER_TRACK_H 4

static wui_tk_slider *slider_of(wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF(widget, wui_tk_slider, widget);
}

static float clampf(float v, float lo, float hi) {
    if (!isfinite(v)) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float slider_quantize(const wui_tk_slider *slider, float value) {
    float lo = slider->state.min;
    float hi = slider->state.max;
    if (!isfinite(lo) || !isfinite(hi)) {
        return 0.0f;
    }
    if (hi < lo) {
        float t = lo;
        lo = hi;
        hi = t;
    }
    value = clampf(value, lo, hi);
    float step = slider->state.step;
    if (isfinite(step) && step > 0.0f) {
        double steps = round(((double)value - (double)lo) / (double)step);
        double snapped = (double)lo + steps * (double)step;
        if (isfinite(snapped)) {
            value = clampf((float)snapped, lo, hi);
        }
    }
    return value;
}

static float slider_ratio(const wui_tk_slider *slider) {
    double lo = (double)slider->state.min;
    double hi = (double)slider->state.max;
    double span = hi - lo;
    if (!isfinite(span) || span <= 0.0) {
        return 0.0f;
    }
    double r = ((double)slider->state.value - lo) / span;
    if (!isfinite(r) || r <= 0.0) {
        return 0.0f;
    }
    if (r >= 1.0) {
        return 1.0f;
    }
    return (float)r;
}

static wui_tk_vec2i slider_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_slider *slider = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_slider, widget) : NULL;
    if (!slider) {
        return wui_tk_vec2i_make(0, 0);
    }
    int32_t advance = wui_tk_widget_cell_w(widget);
    int32_t cell_h = wui_tk_widget_cell_h(widget);
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0);
    wui_tk_vec2i extent = wui_tk_insets2i_extent(pad);
    wui_tk_vec2i border = wui_tk_insets2i_extent(wui_tk_widget_border_insets(widget));
    int64_t track = advance > 0 ? (int64_t)SLIDER_TRACK_CELLS * advance : 120;
    wui_tk_vec2i natural = wui_tk_vec2i_make(
        wui_tk_sat_i32(track + extent.x + border.x),
        wui_tk_sat_i32((int64_t)cell_h + extent.y + border.y));
    return wui_tk_constraints_clamp(constraints, natural);
}

static void slider_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_slider *slider = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_slider, widget) : NULL;
    if (!slider || !paint) {
        return;
    }
    wui_tk_rect2i bounds = wui_tk_paint_bounds(paint);
    wui_tk_rect2i content = bounds;
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(&widget->style, &widget->style_scale);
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
    wui_tk_color fg = wui_tk_color_opacity(base_fg, wui_tk_css_effective_opacity(&widget->style));
    wui_tk_color track_color = (widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
        ? widget->style.bg_color : wui_tk_rgba(58u, 64u, 78u, 255u);
    wui_tk_color accent = (widget->style.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u
        ? widget->style.border_color : wui_tk_rgba(76u, 141u, 255u, 255u);
    int32_t height = content.height / 3;
    if (height < SLIDER_TRACK_H) height = SLIDER_TRACK_H;
    if (height > content.height) height = content.height;
    wui_tk_rect2i track = wui_tk_rect2i_make(
        content.x,
        wui_tk_sat_i32((int64_t)content.y + wui_tk_half_up((int64_t)content.height - height)),
        content.width,
        height);
    int32_t radius = height / 2;
    wui_tk_paint_rounded_rect(paint, track, radius, track_color);
    double filled_d = (double)track.width * (double)slider_ratio(slider);
    int32_t filled = (!isfinite(filled_d) || filled_d <= 0.0)
        ? 0
        : (filled_d >= (double)track.width ? track.width : (int32_t)filled_d);
    if (filled > 0) {
        wui_tk_rect2i done = track;
        done.width = filled;
        wui_tk_paint_rounded_rect(paint, done, radius, accent);
    }
    int32_t knob = content.height;
    if (knob > 2 * height && knob > 8) knob = height * 2;
    if (knob < 4) knob = 4;
    wui_tk_rect2i thumb = wui_tk_rect2i_make(
        wui_tk_sat_i32((int64_t)content.x + filled - knob / 2),
        wui_tk_sat_i32((int64_t)content.y + wui_tk_half_up((int64_t)content.height - knob)),
        knob,
        knob);
    if (thumb.x < content.x) thumb.x = content.x;
    int64_t max_thumb_x = (int64_t)content.x + content.width - thumb.width;
    if ((int64_t)thumb.x > max_thumb_x) {
        thumb.x = wui_tk_sat_i32(max_thumb_x);
    }
    if (thumb.x < content.x) thumb.x = content.x;
    wui_tk_paint_rounded_rect(
        paint, thumb, knob / 2,
        (slider->state.flags & SLIDER_PRESSED) != 0u ? accent : fg);
    if (!wui_tk_widget_is_disabled(&slider->widget) && wui_tk_widget_focus_visible(widget)) {
        wui_tk_paint_rect_stroke(paint, bounds, wui_tk_widget_hairline_width(widget), fg);
    }
}

static void slider_sync_pseudo(wui_tk_slider *slider) {
    unsigned pseudo = slider->widget.impl.style_pseudo & WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE;
    if ((slider->state.flags & SLIDER_HOVERED) != 0u) pseudo |= WUI_TK_CSS_PSEUDO_HOVER;
    if ((slider->state.flags & SLIDER_PRESSED) != 0u) pseudo |= WUI_TK_CSS_PSEUDO_ACTIVE;
    if (slider->state.focused) pseudo |= WUI_TK_CSS_PSEUDO_FOCUS;
    wui_tk_widget_set_style_pseudo(&slider->widget, pseudo);
}

static void slider_sync(wui_tk_slider *slider) {
    slider_sync_pseudo(slider);
    wui_tk_widget_invalidate_flags(&slider->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static void slider_commit(wui_tk_slider *slider, float value, uint32_t modifiers) {
    float next = slider_quantize(slider, value);
    if (next == slider->state.value) {
        return;
    }
    slider->state.value = next;
    wui_tk_widget_invalidate_flags(&slider->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    wui_tk_action act = {0};
    act.kind = WUI_TK_ACTION_CHANGE;
    act.id = slider->state.action_id;
    double scaled = round((double)next * 1000.0);
    if (!isfinite(scaled)) {
        act.arg = 0;
    } else if (scaled >= (double)INT32_MAX) {
        act.arg = INT32_MAX;
    } else if (scaled <= (double)INT32_MIN) {
        act.arg = INT32_MIN;
    } else {
        act.arg = (int32_t)scaled;
    }
    act.modifiers = modifiers;
    wui_tk_widget_notify(&slider->widget, act);
}

static void slider_set_from_x(wui_tk_slider *slider, int32_t x, uint32_t modifiers) {
    wui_tk_rect2i bounds = slider->widget.bounds;
    if (bounds.width <= 0) {
        return;
    }
    double ratio = (double)((int64_t)x - bounds.x) / (double)bounds.width;
    if (!isfinite(ratio) || ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    double lo = (double)slider->state.min;
    double hi = (double)slider->state.max;
    double value = lo + ratio * (hi - lo);
    slider_commit(slider, (float)value, modifiers);
}

static bool slider_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_slider *slider = widget
        ? WUI_TK_CONTAINER_OF(widget, wui_tk_slider, widget) : NULL;
    if (!slider || !event) {
        return false;
    }
    if (event->kind == WUI_TK_EVENT_CAPTURE_LOST) {
        slider->state.flags &= ~SLIDER_PRESSED;
        slider_sync(slider);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_IN) {
        slider->state.focused = true;
        slider_sync(slider);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        slider->state.focused = false;
        slider->state.flags &= ~SLIDER_PRESSED;
        slider_sync(slider);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_KEY) {
        const wui_tk_key_event *key = &event->data.key;
        if (key->action != WUI_TK_UI_KEY_PRESS) {
            return key->key == WUI_TK_UI_KEY_LEFT || key->key == WUI_TK_UI_KEY_RIGHT ||
                   key->key == WUI_TK_UI_KEY_HOME || key->key == WUI_TK_UI_KEY_END;
        }
        float step = slider->state.step > 0.0f ? slider->state.step : 0.01f;
        switch (key->key) {
        case WUI_TK_UI_KEY_LEFT:
            slider_commit(slider, slider->state.value - step, key->mods);
            return true;
        case WUI_TK_UI_KEY_RIGHT:
            slider_commit(slider, slider->state.value + step, key->mods);
            return true;
        case WUI_TK_UI_KEY_HOME:
            slider_commit(slider, slider->state.min, key->mods);
            return true;
        case WUI_TK_UI_KEY_END:
            slider_commit(slider, slider->state.max, key->mods);
            return true;
        default:
            return false;
        }
    }
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    const wui_tk_pointer_event *pointer = &event->data.pointer;
    bool inside = wui_tk_rect2i_contains(widget->bounds, pointer->pos);
    switch (pointer->kind) {
    case WUI_TK_POINTER_MOTION:
        if ((slider->state.flags & SLIDER_PRESSED) != 0u) {
            slider_set_from_x(slider, pointer->pos.x, pointer->mods);
            return true;
        }
        if (inside == ((slider->state.flags & SLIDER_HOVERED) != 0u)) {
            return false;
        }
        if (inside) slider->state.flags |= SLIDER_HOVERED;
        else slider->state.flags &= ~SLIDER_HOVERED;
        slider_sync_pseudo(slider);
        return false;
    case WUI_TK_POINTER_LEAVE:
        if ((slider->state.flags & SLIDER_HOVERED) == 0u) {
            return false;
        }
        slider->state.flags &= ~SLIDER_HOVERED;
        slider_sync_pseudo(slider);
        return false;
    case WUI_TK_POINTER_PRESS:
        if (!inside || pointer->button != 0u) {
            return false;
        }
        slider->state.flags |= SLIDER_PRESSED;
        slider_sync(slider);
        wui_tk_widget_focus(widget);
        wui_tk_widget_capture_pointer(widget);
        slider_set_from_x(slider, pointer->pos.x, pointer->mods);
        return true;
    case WUI_TK_POINTER_RELEASE: {
        if (pointer->button != 0u) {
            return false;
        }
        bool was = (slider->state.flags & SLIDER_PRESSED) != 0u;
        slider->state.flags &= ~SLIDER_PRESSED;
        wui_tk_widget_release_pointer(widget);
        slider_sync(slider);
        return was;
    }
    default:
        return false;
    }
}

static bool slider_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    const wui_tk_slider *slider = WUI_TK_CONTAINER_OF(widget, const wui_tk_slider, widget);
    static _Thread_local char value[32];
    snprintf(value, sizeof(value), "%g", (double)slider->state.value);
    out->role = WUI_TK_ACCESSIBILITY_ROLE_SLIDER;
    out->value = value;
    if (wui_tk_widget_is_disabled(&slider->widget)) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_DISABLED;
    } else {
        out->actions |= WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE |
                        WUI_TK_ACCESSIBILITY_ACTION_INCREMENT |
                        WUI_TK_ACCESSIBILITY_ACTION_DECREMENT;
    }
    return true;
}

static bool slider_accessibility_action(
    wui_tk_widget *widget,
    uint64_t node_id,
    const wui_tk_accessibility_action_request *request) {
    wui_tk_slider *slider = slider_of(widget);
    if (node_id != wui_tk_widget_accessibility_id(widget) ||
        wui_tk_widget_is_disabled(&slider->widget)) {
        return false;
    }
    float step = slider->state.step > 0.0f ? slider->state.step : 0.01f;
    switch (request->action) {
    case WUI_TK_ACCESSIBILITY_ACTION_INCREMENT:
        slider_commit(slider, slider->state.value + step, 0u);
        return true;
    case WUI_TK_ACCESSIBILITY_ACTION_DECREMENT:
        slider_commit(slider, slider->state.value - step, 0u);
        return true;
    case WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE: {
        if (!request->value) {
            return false;
        }
        char *end = NULL;
        float value = strtof(request->value, &end);
        if (end == request->value || !isfinite(value)) {
            return false;
        }
        slider_commit(slider, value, 0u);
        return true;
    }
    default:
        return false;
    }
}

static void slider_cancel_interaction(wui_tk_widget *widget) {
    wui_tk_slider *slider = WUI_TK_CONTAINER_OF(widget, wui_tk_slider, widget);
    slider->state.flags &= ~(SLIDER_HOVERED | SLIDER_PRESSED);
    slider->state.focused = false;
    slider_sync(slider);
}

static const wui_tk_widget_ops SLIDER_OPS = {
    .cancel_interaction = slider_cancel_interaction,
    .name = "slider",
    .measure_px = slider_measure,
    .event_px = slider_event,
    .paint_px = slider_paint,
    .accessibility = slider_accessibility,
    .accessibility_action = slider_accessibility_action
};

void wui_tk_slider_init(wui_tk_slider *slider) {
    if (!slider) {
        return;
    }
    *slider = (wui_tk_slider){0};
    slider->state.min = 0.0f;
    slider->state.max = 1.0f;
    slider->state.step = 0.05f;
    wui_tk_widget_init(&slider->widget, &SLIDER_OPS, NULL);
    wui_tk_widget_set_focusable(&slider->widget, true);
    wui_tk_widget_set_builtin_identity(&slider->widget, "slider", "slider");
    slider_sync(slider);
}

wui_tk_widget *wui_tk_slider_widget(wui_tk_slider *slider) {
    return slider ? &slider->widget : NULL;
}

wui_tk_slider *wui_tk_slider_new(wui_tk_widget *parent) {
    wui_tk_slider *widget = malloc(sizeof(*widget));
    if (!widget) {
        return NULL;
    }
    wui_tk_slider_init(widget);
    return wui_tk_widget_finish_new(&widget->widget, parent, true) ? widget : NULL;
}

void wui_tk_slider_set_range(wui_tk_slider *slider, float min, float max) {
    if (!slider || !isfinite(min) || !isfinite(max)) {
        return;
    }
    wui_tk_slider_widget(slider);
    if (max < min) {
        float t = min;
        min = max;
        max = t;
    }
    slider->state.min = min;
    slider->state.max = max;
    wui_tk_slider_set_value(slider, slider->state.value);
    wui_tk_widget_invalidate_flags(&slider->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

void wui_tk_slider_set_step(wui_tk_slider *slider, float step) {
    if (!slider) {
        return;
    }
    wui_tk_slider_widget(slider);
    slider->state.step = (isfinite(step) && step > 0.0f) ? step : 0.0f;
    wui_tk_slider_set_value(slider, slider->state.value);
}

void wui_tk_slider_set_value(wui_tk_slider *slider, float value) {
    if (!slider || !isfinite(value)) {
        return;
    }
    wui_tk_slider_widget(slider);
    float next = slider_quantize(slider, value);
    if (next == slider->state.value) {
        return;
    }
    slider->state.value = next;
    wui_tk_widget_invalidate_flags(&slider->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

float wui_tk_slider_value(const wui_tk_slider *slider) {
    return slider ? slider->state.value : 0.0f;
}

float wui_tk_slider_min(const wui_tk_slider *slider) {
    return slider ? slider->state.min : 0.0f;
}

float wui_tk_slider_max(const wui_tk_slider *slider) {
    return slider ? slider->state.max : 0.0f;
}

void wui_tk_slider_set_action_id(wui_tk_slider *slider, int32_t id) {
    if (!slider) {
        return;
    }
    wui_tk_slider_widget(slider);
    slider->state.action_id = id;
}
