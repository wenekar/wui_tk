/* Retained toggle widgets (checkbox, radio button, switch). */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/unicode.h"
#include "wui_tk/widgets.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

enum {
    TOGGLE_HOVERED = 1u << 0,
    TOGGLE_FOCUSED = 1u << 1,
    TOGGLE_PRESSED = 1u << 2,
    TOGGLE_ENTER_PRESSED = 1u << 3,
    TOGGLE_SPACE_PRESSED = 1u << 4
};

#define TOGGLE_GAP_CELLS 1

static const char *const TOGGLE_CLASSES[3] = {
    "checkbox",
    "radio",
    "switch"
};

static wui_tk_toggle *toggle_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_toggle, widget);
}

static wui_tk_grid_text_style toggle_text_style(const wui_tk_toggle *toggle) {
    return wui_tk_widget_text_style(&toggle->widget.style_scale);
}

static wui_tk_vec2i toggle_indicator_size(const wui_tk_toggle *toggle) {
    wui_tk_grid_text_style style = toggle_text_style(toggle);
    int32_t side = style.cell_h > 0 ? style.cell_h : WUI_TK_DEFAULT_CELL_H;
    if (toggle->state.kind == WUI_TK_TOGGLE_SWITCH) {
        int32_t width = side + (style.advance > 0 ? style.advance : 1);
        return wui_tk_vec2i_make(width, side);
    }
    return wui_tk_vec2i_make(side, side);
}

static wui_tk_vec2i toggle_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_toggle *toggle = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_toggle, widget) : NULL;
    if (!toggle) {
        return wui_tk_vec2i_make(0, 0);
    }
    wui_tk_grid_text_style style = toggle_text_style(toggle);
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0);
    wui_tk_vec2i extent = wui_tk_insets2i_extent(pad);
    int32_t border = wui_tk_widget_border_width(widget);
    wui_tk_vec2i indicator = toggle_indicator_size(toggle);
    const char *label = wui_tk_toggle_label(toggle);
    int64_t gap = 0;
    int64_t label_w = 0;
    if (label[0]) {
        label_w = (int64_t)wui_tk_utf8_run_cells(wui_tk_cstr(label)) * style.advance;
        gap = (int64_t)TOGGLE_GAP_CELLS * (style.advance > 0 ? style.advance : 1);
    }
    int64_t row_h = indicator.y > style.cell_h ? indicator.y : style.cell_h;
    wui_tk_vec2i natural = wui_tk_vec2i_make(
        wui_tk_sat_i32((int64_t)indicator.x + gap + label_w + extent.x + 2 * (int64_t)border),
        wui_tk_sat_i32(row_h + extent.y + 2 * (int64_t)border));
    return wui_tk_constraints_clamp(constraints, natural);
}

static void toggle_paint_checkbox(
    const wui_tk_toggle *toggle,
    wui_tk_paint_context *paint,
    wui_tk_rect2i box,
    int32_t border,
    wui_tk_color fg) {
    const wui_tk_widget *widget = &toggle->widget;
    wui_tk_color fill = (widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
        ? widget->style.bg_color : wui_tk_rgba(32u, 36u, 46u, 255u);
    wui_tk_color edge = (widget->style.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u
        ? widget->style.border_color : fg;
    int32_t radius = wui_tk_css_resolve_int(
        widget->style.border_radius, 0.0f, 0.0f, &widget->style_scale, true);
    if (radius <= 0) {
        radius = 3;
    }
    wui_tk_paint_rounded_rect(paint, box, radius, fill);
    wui_tk_paint_rect_stroke(paint, box, border > 0 ? border : wui_tk_widget_hairline_width(widget), edge);
    if (!toggle->state.checked) {
        return;
    }
    int32_t inset = box.width / 3;
    if (inset < 1) {
        inset = 1;
    }
    wui_tk_rect2i mark = wui_tk_rect2i_inset(box, inset);
    wui_tk_paint_rounded_rect(
        paint, mark, radius > inset ? radius - inset : 0, fg);
}

static void toggle_paint_radio(
    const wui_tk_toggle *toggle,
    wui_tk_paint_context *paint,
    wui_tk_rect2i box,
    int32_t border,
    wui_tk_color fg) {
    const wui_tk_widget *widget = &toggle->widget;
    wui_tk_color fill = (widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
        ? widget->style.bg_color : wui_tk_rgba(32u, 36u, 46u, 255u);
    wui_tk_color edge = (widget->style.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u
        ? widget->style.border_color : fg;
    int32_t radius = box.height / 2;
    wui_tk_paint_rounded_rect(paint, box, radius, fill);
    wui_tk_paint_rect_stroke(paint, box, border > 0 ? border : wui_tk_widget_hairline_width(widget), edge);
    if (!toggle->state.checked) {
        return;
    }
    int32_t inset = box.width / 4;
    if (inset < 1) {
        inset = 1;
    }
    wui_tk_rect2i dot = wui_tk_rect2i_inset(box, inset);
    wui_tk_paint_rounded_rect(
        paint, dot, dot.height / 2, fg);
}

static void toggle_paint_switch(
    const wui_tk_toggle *toggle,
    wui_tk_paint_context *paint,
    wui_tk_rect2i track,
    wui_tk_color fg) {
    const wui_tk_widget *widget = &toggle->widget;
    bool on = toggle->state.checked;
    wui_tk_color off = (widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
        ? widget->style.bg_color : wui_tk_rgba(58u, 64u, 78u, 255u);
    wui_tk_color accent = (widget->style.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u
        ? widget->style.border_color : wui_tk_rgba(76u, 141u, 255u, 255u);
    int32_t radius = track.height / 2;
    if (!on && (widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u) {
        /* The CSS background also fills the row behind the label, so an
           outline keeps the off track visible against it. */
        int32_t edge = wui_tk_widget_hairline_width(widget);
        wui_tk_paint_rounded_rect(paint, track, radius, fg);
        wui_tk_paint_rounded_rect(
            paint, wui_tk_rect2i_inset(track, edge), radius > edge ? radius - edge : 0, off);
    } else {
        wui_tk_paint_rounded_rect(paint, track, radius, on ? accent : off);
    }
    if (track.height <= 0) {
        return;
    }
    int32_t knob = track.height - 4;
    if (knob < 2) {
        knob = track.height;
    }
    wui_tk_rect2i thumb = wui_tk_rect2i_make(
        on ? track.x + track.width - knob - 2 : track.x + 2,
        track.y + (track.height - knob) / 2,
        knob,
        knob);
    wui_tk_paint_rounded_rect(paint, thumb, knob / 2, fg);
}

static void toggle_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_toggle *toggle = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_toggle, widget) : NULL;
    if (!toggle || !paint) {
        return;
    }
    wui_tk_rect2i bounds = wui_tk_paint_bounds(paint);
    wui_tk_paint_box_style box_style = wui_tk_paint_box_style_of(&widget->style, &widget->style_scale);
    wui_tk_rect2i fill = {0};
    wui_tk_rect2i content = bounds;
    if (wui_tk_paint_box(paint, bounds, &box_style, &fill)) {
        content = fill;
    }
    wui_tk_color base_fg = (widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? widget->style.text_color : wui_tk_rgba(255u, 255u, 255u, 255u);
    wui_tk_color fg = wui_tk_color_opacity(base_fg, wui_tk_css_effective_opacity(&widget->style));
    if (!wui_tk_widget_is_disabled(&toggle->widget) && wui_tk_widget_focus_visible(widget)) {
        wui_tk_paint_rect_stroke(paint, content, wui_tk_widget_hairline_width(widget), fg);
    }

    wui_tk_insets2i pad = wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0);
    wui_tk_rect2i inner = wui_tk_rect2i_apply_insets(content, pad);
    wui_tk_vec2i indicator = toggle_indicator_size(toggle);
    if (indicator.x > inner.width) indicator.x = inner.width;
    if (indicator.y > inner.height) indicator.y = inner.height;
    if (indicator.x <= 0 || indicator.y <= 0) {
        return;
    }
    wui_tk_rect2i box = wui_tk_rect2i_make(
        inner.x,
        wui_tk_sat_i32((int64_t)inner.y + wui_tk_half_up((int64_t)inner.height - (int64_t)indicator.y)),
        indicator.x,
        indicator.y);
    int32_t border = wui_tk_widget_border_width(widget);
    switch ((wui_tk_toggle_kind)toggle->state.kind) {
    case WUI_TK_TOGGLE_RADIO:
        toggle_paint_radio(toggle, paint, box, border, fg);
        break;
    case WUI_TK_TOGGLE_SWITCH:
        toggle_paint_switch(toggle, paint, box, fg);
        break;
    case WUI_TK_TOGGLE_CHECKBOX:
    default:
        toggle_paint_checkbox(toggle, paint, box, border, fg);
        break;
    }

    const char *label = wui_tk_toggle_label(toggle);
    if (!label[0]) {
        return;
    }
    wui_tk_grid_text_style style = toggle_text_style(toggle);
    int32_t gap = TOGGLE_GAP_CELLS * (style.advance > 0 ? style.advance : 1);
    wui_tk_vec2i origin = wui_tk_vec2i_make(box.x + box.width + gap, box.y);
    int32_t room = inner.x + inner.width - origin.x;
    int32_t cap = (style.advance > 0 && room > 0) ? (room / style.advance) : 0;
    size_t len = wui_tk_utf8_fit_cells(wui_tk_cstr(label), cap);
    if (len == 0u) {
        return;
    }
    wui_tk_vec2i extent = wui_tk_vec2i_make(
        (int32_t)((int64_t)wui_tk_utf8_run_cells(wui_tk_str_from(label, len)) * style.advance),
        style.cell_h);
    int64_t y = (int64_t)content.y + wui_tk_half_up((int64_t)content.height - (int64_t)extent.y);
    if (y < inner.y) {
        y = inner.y;
    }
    wui_tk_paint_text(
        paint,
        wui_tk_rect2i_make(origin.x, wui_tk_sat_i32(y), extent.x, extent.y),
        style, fg, wui_tk_str_from(label, len));
}

static void toggle_sync_pseudo(wui_tk_toggle *toggle) {
    unsigned pseudo = toggle->widget.impl.style_pseudo & WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE;
    if ((toggle->state.flags & TOGGLE_HOVERED) != 0u) pseudo |= WUI_TK_CSS_PSEUDO_HOVER;
    if ((toggle->state.flags & (TOGGLE_PRESSED | TOGGLE_ENTER_PRESSED | TOGGLE_SPACE_PRESSED)) != 0u) pseudo |= WUI_TK_CSS_PSEUDO_ACTIVE;
    if (toggle->state.focused) pseudo |= WUI_TK_CSS_PSEUDO_FOCUS;
    if (toggle->state.checked) pseudo |= WUI_TK_CSS_PSEUDO_CHECKED;
    wui_tk_widget_set_style_pseudo(&toggle->widget, pseudo);
}

static void toggle_sync(wui_tk_toggle *toggle) {
    toggle_sync_pseudo(toggle);
    wui_tk_widget_invalidate_flags(&toggle->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static void toggle_flip(wui_tk_toggle *toggle) {
    bool checked = (toggle->state.kind == WUI_TK_TOGGLE_RADIO) ? true : !toggle->state.checked;
    if (checked != toggle->state.checked) {
        toggle->state.checked = checked;
        toggle_sync(toggle);
    }
    wui_tk_action act = {0};
    act.kind = WUI_TK_ACTION_ACTIVATE;
    act.id = toggle->state.action_id;
    act.index = toggle->state.checked ? 1 : 0;
    wui_tk_widget_notify(&toggle->widget, act);
}

static bool toggle_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_toggle *toggle = widget
        ? WUI_TK_CONTAINER_OF(widget, wui_tk_toggle, widget) : NULL;
    if (!toggle || !event) {
        return false;
    }
    if (event->kind == WUI_TK_EVENT_CAPTURE_LOST) {
        toggle->state.flags &= ~TOGGLE_PRESSED;
        toggle_sync(toggle);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_WINDOW_FOCUS) {
        /* A key held while the window deactivates releases in another
           window, so its press must not keep the toggle pressed. */
        if (!event->data.window_focused &&
            (toggle->state.flags & (TOGGLE_ENTER_PRESSED | TOGGLE_SPACE_PRESSED)) != 0u) {
            toggle->state.flags &= ~(TOGGLE_ENTER_PRESSED | TOGGLE_SPACE_PRESSED);
            toggle_sync(toggle);
        }
        return false;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_IN) {
        toggle->state.focused = true;
        toggle_sync(toggle);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        toggle->state.focused = false;
        toggle->state.flags &= ~(TOGGLE_PRESSED | TOGGLE_ENTER_PRESSED | TOGGLE_SPACE_PRESSED);
        toggle_sync(toggle);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_KEY) {
        const wui_tk_key_event *key = &event->data.key;
        if (key->key != WUI_TK_UI_KEY_ENTER &&
            !(key->key == WUI_TK_UI_KEY_CHAR && key->text == ' ')) {
            return false;
        }
        unsigned key_flag = key->key == WUI_TK_UI_KEY_ENTER
            ? TOGGLE_ENTER_PRESSED : TOGGLE_SPACE_PRESSED;
        if (key->action == WUI_TK_UI_KEY_PRESS) {
            toggle->state.flags |= key_flag;
            toggle_sync(toggle);
            toggle_flip(toggle);
        } else if (key->action == WUI_TK_UI_KEY_RELEASE) {
            toggle->state.flags &= ~key_flag;
            toggle_sync(toggle);
        }
        return true;
    }
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    const wui_tk_pointer_event *pointer = &event->data.pointer;
    bool inside = wui_tk_rect2i_contains(widget->bounds, pointer->pos);
    switch (pointer->kind) {
    case WUI_TK_POINTER_MOTION: {
        bool hovered = inside;
        if (hovered == ((toggle->state.flags & TOGGLE_HOVERED) != 0u)) {
            return false;
        }
        toggle->state.flags = hovered
            ? (toggle->state.flags | TOGGLE_HOVERED)
            : (toggle->state.flags & ~TOGGLE_HOVERED);
        toggle_sync_pseudo(toggle);
        return false;
    }
    case WUI_TK_POINTER_LEAVE:
        if ((toggle->state.flags & TOGGLE_HOVERED) == 0u) {
            return false;
        }
        toggle->state.flags &= ~TOGGLE_HOVERED;
        toggle_sync_pseudo(toggle);
        return false;
    case WUI_TK_POINTER_PRESS:
        if (!inside || pointer->button != 0u) {
            return false;
        }
        toggle->state.flags |= TOGGLE_PRESSED;
        toggle_sync(toggle);
        wui_tk_widget_focus(widget);
        wui_tk_widget_capture_pointer(widget);
        return true;
    case WUI_TK_POINTER_RELEASE: {
        if (pointer->button != 0u) {
            return false;
        }
        wui_tk_widget_release_pointer(widget);
        bool activate = inside && (toggle->state.flags & TOGGLE_PRESSED) != 0u;
        toggle->state.flags &= ~TOGGLE_PRESSED;
        toggle_sync(toggle);
        if (activate) {
            toggle_flip(toggle);
        }
        return activate;
    }
    default:
        return false;
    }
}

static bool toggle_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    const wui_tk_toggle *toggle = WUI_TK_CONTAINER_OF(widget, const wui_tk_toggle, widget);
    out->role = (toggle->state.kind == WUI_TK_TOGGLE_RADIO)
        ? WUI_TK_ACCESSIBILITY_ROLE_RADIO_BUTTON
        : WUI_TK_ACCESSIBILITY_ROLE_CHECKBOX;
    const char *label = wui_tk_toggle_label(toggle);
    out->name = label[0] ? label : NULL;
    if (toggle->state.checked) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_CHECKED;
    }
    if (wui_tk_widget_is_disabled(&toggle->widget)) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_DISABLED;
    } else {
        out->actions |= WUI_TK_ACCESSIBILITY_ACTION_INVOKE;
    }
    return true;
}

static bool toggle_accessibility_action(
    wui_tk_widget *widget,
    uint64_t node_id,
    const wui_tk_accessibility_action_request *request) {
    wui_tk_toggle *toggle = toggle_of(widget);
    if (node_id != wui_tk_widget_accessibility_id(widget) ||
        request->action != WUI_TK_ACCESSIBILITY_ACTION_INVOKE ||
        wui_tk_widget_is_disabled(&toggle->widget)) {
        return false;
    }
    toggle_flip(toggle);
    return true;
}

static void toggle_destroy(wui_tk_widget *widget) {
    wui_tk_toggle *toggle = toggle_of(widget);
    free(toggle->state.label);
    toggle->state.label = NULL;
}

static void toggle_cancel_interaction(wui_tk_widget *widget) {
    wui_tk_toggle *toggle = WUI_TK_CONTAINER_OF(widget, wui_tk_toggle, widget);
    toggle->state.flags &= ~(TOGGLE_HOVERED | TOGGLE_PRESSED | TOGGLE_ENTER_PRESSED | TOGGLE_SPACE_PRESSED);
    toggle->state.focused = false;
    toggle_sync(toggle);
}

static const wui_tk_widget_ops TOGGLE_OPS = {
    .cancel_interaction = toggle_cancel_interaction,
    .name = "toggle",
    .measure = toggle_measure,
    .event = toggle_event,
    .key_release = true,
    .paint = toggle_paint,
    .destroy = toggle_destroy,
    .accessibility = toggle_accessibility,
    .accessibility_action = toggle_accessibility_action
};

void wui_tk_toggle_init(wui_tk_toggle *toggle, wui_tk_toggle_kind kind) {
    if (!toggle) {
        return;
    }
    *toggle = (wui_tk_toggle){0};
    if (kind != WUI_TK_TOGGLE_RADIO && kind != WUI_TK_TOGGLE_SWITCH) {
        kind = WUI_TK_TOGGLE_CHECKBOX;
    }
    toggle->state.kind = (uint8_t)kind;
    wui_tk_widget_init(&toggle->widget, &TOGGLE_OPS, NULL);
    wui_tk_widget_set_focusable(&toggle->widget, true);
    wui_tk_widget_set_builtin_identity(
        &toggle->widget, TOGGLE_CLASSES[kind], TOGGLE_CLASSES[kind]);
    toggle_sync(toggle);
}

wui_tk_widget *wui_tk_toggle_widget(wui_tk_toggle *toggle) {
    return toggle ? &toggle->widget : NULL;
}

void wui_tk_checkbox_init(wui_tk_toggle *toggle) {
    wui_tk_toggle_init(toggle, WUI_TK_TOGGLE_CHECKBOX);
}


wui_tk_toggle *wui_tk_toggle_new(
    wui_tk_widget *parent, wui_tk_toggle_kind kind, const char *label, bool checked) {
    if ((unsigned)kind > WUI_TK_TOGGLE_SWITCH) {
        return NULL;
    }
    wui_tk_toggle *control = malloc(sizeof(*control));
    if (!control) {
        return NULL;
    }
    wui_tk_toggle_init(control, kind);
    wui_tk_toggle_set_checked(control, checked);
    bool initialized = wui_tk_toggle_set_label(control, label) == WUI_TK_OK;
    return wui_tk_widget_finish_new(&control->widget, parent, initialized) ? control : NULL;
}

wui_tk_toggle *wui_tk_checkbox_new(wui_tk_widget *parent, const char *label, bool checked) {
    return wui_tk_toggle_new(parent, WUI_TK_TOGGLE_CHECKBOX, label, checked);
}

static bool checkbox_dispatch_toggle(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    wui_tk_toggle *control = userdata;
    if (source != &control->widget || action->kind != WUI_TK_ACTION_ACTIVATE) {
        return false;
    }
    control->state.on_toggle(control, wui_tk_toggle_is_checked(control), control->state.toggle_userdata);
    return true;
}

void wui_tk_checkbox_on_toggle(wui_tk_toggle *toggle, wui_tk_checkbox_toggle_fn fn, void *userdata) {
    if (!toggle || toggle->widget.impl.destroyed || wui_tk_toggle_kind_of(toggle) != WUI_TK_TOGGLE_CHECKBOX) {
        return;
    }
    wui_tk_toggle_widget(toggle);
    toggle->state.on_toggle = fn;
    toggle->state.toggle_userdata = userdata;
    wui_tk_widget_set_action_handler(&toggle->widget, fn ? checkbox_dispatch_toggle : NULL, toggle);
}

void wui_tk_radio_init(wui_tk_toggle *toggle) {
    wui_tk_toggle_init(toggle, WUI_TK_TOGGLE_RADIO);
}

void wui_tk_switch_init(wui_tk_toggle *toggle) {
    wui_tk_toggle_init(toggle, WUI_TK_TOGGLE_SWITCH);
}

wui_tk_toggle_kind wui_tk_toggle_kind_of(const wui_tk_toggle *toggle) {
    return toggle ? (wui_tk_toggle_kind)toggle->state.kind : WUI_TK_TOGGLE_CHECKBOX;
}

wui_tk_status wui_tk_toggle_set_label(wui_tk_toggle *toggle, const char *label) {
    if (!toggle || toggle->widget.impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_toggle_widget(toggle);
    if (!label) {
        label = "";
    }
    size_t len = strlen(label);
    if (len > (size_t)INT_MAX) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (strcmp(wui_tk_toggle_label(toggle), label) == 0) {
        return WUI_TK_OK;
    }
    char *copy = len > 0u ? (char *)malloc(len + 1u) : NULL;
    if (len > 0u && !copy) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (copy) {
        memcpy(copy, label, len + 1u);
    }
    free(toggle->state.label);
    toggle->state.label = copy;
    wui_tk_widget_invalidate(&toggle->widget);
    return WUI_TK_OK;
}

const char *wui_tk_toggle_label(const wui_tk_toggle *toggle) {
    return (toggle && toggle->state.label) ? toggle->state.label : "";
}

void wui_tk_toggle_set_checked(wui_tk_toggle *toggle, bool checked) {
    if (!toggle) {
        return;
    }
    wui_tk_toggle_widget(toggle);
    if (toggle->state.checked == checked) {
        return;
    }
    toggle->state.checked = checked;
    toggle_sync(toggle);
}

bool wui_tk_toggle_is_checked(const wui_tk_toggle *toggle) {
    return toggle && toggle->state.checked;
}

void wui_tk_toggle_set_disabled(wui_tk_toggle *toggle, bool disabled) {
    wui_tk_widget_set_disabled(wui_tk_toggle_widget(toggle), disabled);
}

bool wui_tk_toggle_is_disabled(const wui_tk_toggle *toggle) {
    return toggle && wui_tk_widget_is_disabled(&toggle->widget);
}

void wui_tk_toggle_set_action_id(wui_tk_toggle *toggle, int32_t id) {
    if (!toggle) {
        return;
    }
    wui_tk_toggle_widget(toggle);
    toggle->state.action_id = id;
}
