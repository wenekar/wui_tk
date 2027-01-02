/* Retained button widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/unicode.h"
#include "wui_tk/widgets.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

enum {
    BUTTON_PRESSED  = 1u << 1,
    BUTTON_HOVERED  = 1u << 2,
    BUTTON_FOCUSED  = 1u << 3,
    BUTTON_ENTER_PRESSED = 1u << 4,
    BUTTON_SPACE_PRESSED = 1u << 5,
    BUTTON_CHECKED = 1u << 6
};

static const wui_tk_css_scale_ctx *button_scale_ctx(const wui_tk_button *button) {
    return &button->widget.style_scale;
}

/* Detaches the automatic tooltip when a caller replaced or cleared it. */
static void button_release_external_tooltip(wui_tk_button *button) {
    if (!button->state.auto_tooltip) {
        return;
    }
    const char *tip = wui_tk_widget_tooltip(&button->widget);
    if (!tip || strcmp(tip, wui_tk_button_text(button)) != 0) {
        button->state.auto_tooltip = false;
    }
}

/* Reconciles the automatic tooltip with the text and centered icon of button. When the
 * button owns its tooltip, the tooltip follows the text; a tooltip the caller set is kept. */
static void button_sync_tooltip(wui_tk_button *button) {
    const char *text = wui_tk_button_text(button);
    if (button->state.icon == WUI_TK_SVG_NONE || !text[0]) {
        if (button->state.auto_tooltip) {
            (void)wui_tk_widget_set_tooltip(&button->widget, NULL);
            button->state.auto_tooltip = false;
        }
        return;
    }
    if (button->state.auto_tooltip || !wui_tk_widget_tooltip(&button->widget)) {
        button->state.auto_tooltip =
            wui_tk_widget_set_tooltip(&button->widget, text) == WUI_TK_OK;
    }
}

/* Writes the width of the trailing icon and its distance from the text, or 0 for a button
 * without one. */
static int32_t trailing_icon_width(
    const wui_tk_button *button, const wui_tk_ui_font *font, int32_t *agap) {
    int32_t width = wui_tk_svg_icon_width(
        (wui_tk_svg_icon_id)button->state.trailing_icon, font->line_h);
    *agap = width > 0 ? font->line_h / 2 + font->line_h % 2 : 0;
    return width;
}

static wui_tk_vec2i button_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_button *button = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_button, widget) : NULL;
    if (!button) {
        return wui_tk_vec2i_make(0, 0);
    }
    wui_tk_ui_font font;
    wui_tk_widget_font(widget, NULL, 0u, &font);
    const wui_tk_css_scale_ctx *ctx = button_scale_ctx(button);
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(ctx, widget->style.padding, 0);
    wui_tk_vec2i extent = wui_tk_insets2i_extent(pad);
    wui_tk_vec2i border = wui_tk_insets2i_extent(wui_tk_widget_border_insets(widget));
    int32_t content_w = 0;
    if (button->state.icon != WUI_TK_SVG_NONE) {
        content_w = wui_tk_svg_icon_width(button->state.icon, font.line_h);
    } else {
        const char *text = wui_tk_button_text(button);
        int32_t icon_gap = 0;
        int32_t icon_w = trailing_icon_width(button, &font, &icon_gap);
        content_w = wui_tk_sat_i32((int64_t)wui_tk_ui_text_width(&font, wui_tk_cstr(text)) +
                                   icon_gap + icon_w);
    }
    wui_tk_vec2i natural = wui_tk_vec2i_make(
        wui_tk_sat_i32((int64_t)content_w + extent.x + border.x),
        wui_tk_sat_i32((int64_t)font.line_h + extent.y + border.y));
    return wui_tk_constraints_clamp(constraints, natural);
}

static void button_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_button *button = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_button, widget) : NULL;
    if (!button || !paint) {
        return;
    }
    wui_tk_rect2i bounds = wui_tk_paint_bounds(paint);
    const wui_tk_css_scale_ctx *ctx = button_scale_ctx(button);
    wui_tk_color base_fg = (widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? widget->style.text_color
        : wui_tk_rgba(255u, 255u, 255u, 255u);
    wui_tk_color fg = wui_tk_color_opacity(base_fg, wui_tk_css_effective_opacity(&widget->style));
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(&widget->style, ctx);
    wui_tk_rect2i fill = {0};
    if (!wui_tk_paint_box(paint, bounds, &box, &fill)) {
        return;
    }
    bool bordered = box.border_width > 0 && box.border_color.a > 0u;
    if (!bordered && wui_tk_widget_focus_visible(widget)) {
        wui_tk_paint_rect_stroke(paint, bounds, wui_tk_widget_hairline_width(widget), fg);
    }

    if (wui_tk_rect2i_is_empty(fill)) {
        return;
    }
    wui_tk_ui_font font;
    wui_tk_widget_font(widget, NULL, 0u, &font);
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(ctx, widget->style.padding, 0);
    wui_tk_rect2i content = wui_tk_rect2i_apply_insets(fill, pad);
    if (button->state.icon != WUI_TK_SVG_NONE) {
        wui_tk_svg_icon_draw(paint->scene, button->state.icon, content, font.line_h, fg);
        return;
    }
    const char *text = wui_tk_button_text(button);
    if (!text[0] && !button->state.trailing_icon) {
        return;
    }
    int32_t icon_gap = 0;
    int32_t icon_w = trailing_icon_width(button, &font, &icon_gap);
    if (icon_w > 0) {
        wui_tk_rect2i icon = wui_tk_rect2i_make(
            wui_tk_rect2i_end(content).x - icon_w, fill.y, icon_w, fill.height);
        wui_tk_svg_icon_draw(
            paint->scene, (wui_tk_svg_icon_id)button->state.trailing_icon, icon, font.line_h, fg);
        content.width = content.width > icon_w + icon_gap ? content.width - icon_w - icon_gap : 0;
    }
    int32_t width = 0;
    size_t len = wui_tk_ui_text_fit(&font, wui_tk_cstr(text), content.width, &width);
    if (len == 0u) {
        return;
    }
    float y_off = 0.0f;
    /* Text beside an icon starts at the left edge, like the text of an input field. */
    int64_t indent = icon_w > 0 ? 0 : wui_tk_half_up((int64_t)content.width - width);
    wui_tk_rect2i trect = wui_tk_rect2i_make(
        wui_tk_sat_i32((int64_t)content.x + indent),
        wui_tk_ui_text_center_y_offset(&font, content.y, content.height, true, &y_off),
        width,
        font.line_h);
    wui_tk_ui_text_draw_offset(&font, paint->scene, trect, fg, wui_tk_str_from(text, len), y_off);
}

static bool button_set_state(wui_tk_button *button, unsigned state) {
    if (button->state.flags == state) {
        return false;
    }
    button->state.flags = state;
    unsigned pseudo = 0u;
    if ((state & BUTTON_HOVERED) != 0u) pseudo |= WUI_TK_CSS_PSEUDO_HOVER;
    if ((state & (BUTTON_PRESSED | BUTTON_ENTER_PRESSED | BUTTON_SPACE_PRESSED)) != 0u) pseudo |= WUI_TK_CSS_PSEUDO_ACTIVE;
    if ((state & BUTTON_FOCUSED) != 0u) pseudo |= WUI_TK_CSS_PSEUDO_FOCUS;
    if ((state & BUTTON_CHECKED) != 0u) pseudo |= WUI_TK_CSS_PSEUDO_CHECKED;
    wui_tk_widget_set_style_pseudo(&button->widget, pseudo);
    wui_tk_widget_invalidate_flags(&button->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return true;
}

void wui_tk_button_set_checked_internal(wui_tk_button *button, bool checked) {
    unsigned state = button->state.flags;
    button_set_state(button, checked ? state | BUTTON_CHECKED : state & ~BUTTON_CHECKED);
}

static bool button_dispatch_click(wui_tk_widget *source, const wui_tk_action *action) {
    (void)action;
    wui_tk_button *button = WUI_TK_CONTAINER_OF(source, wui_tk_button, widget);
    if (!button->state.on_click) {
        return false;
    }
    button->state.on_click(button, button->state.click_userdata);
    return true;
}

static void button_clicked(wui_tk_button *button, uint32_t modifiers) {
    wui_tk_action act = {0};
    act.kind = WUI_TK_ACTION_ACTIVATE;
    act.id = button->state.action_id;
    act.index = -1;
    act.modifiers = modifiers;
    wui_tk_widget_notify_with_fallback(&button->widget, act, button_dispatch_click);
}

static bool button_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_button *button = widget
        ? WUI_TK_CONTAINER_OF(widget, wui_tk_button, widget) : NULL;
    if (!button || !event) {
        return false;
    }

    if (event->kind == WUI_TK_EVENT_CAPTURE_LOST) {
        button_set_state(button, button->state.flags & ~BUTTON_PRESSED);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_WINDOW_FOCUS) {
        /* A key held while the window deactivates releases in another
           window, so its press must not keep the button pressed. */
        if (!event->data.window_focused) {
            button_set_state(button, button->state.flags & ~(BUTTON_ENTER_PRESSED | BUTTON_SPACE_PRESSED));
        }
        return false;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_IN) {
        button_set_state(button, button->state.flags | BUTTON_FOCUSED);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        button_set_state(button, button->state.flags & ~(BUTTON_FOCUSED | BUTTON_PRESSED | BUTTON_ENTER_PRESSED | BUTTON_SPACE_PRESSED));
        return true;
    }
    if (event->kind == WUI_TK_EVENT_KEY) {
        const wui_tk_key_event *key = &event->data.key;
        if (key->key != WUI_TK_UI_KEY_ENTER &&
            !(key->key == WUI_TK_UI_KEY_CHAR && key->text == ' ')) {
            return false;
        }
        unsigned key_flag = key->key == WUI_TK_UI_KEY_ENTER
            ? BUTTON_ENTER_PRESSED : BUTTON_SPACE_PRESSED;
        if (key->action == WUI_TK_UI_KEY_PRESS) {
            button_set_state(button, button->state.flags | key_flag);
            button_clicked(button, key->mods);
        } else if (key->action == WUI_TK_UI_KEY_RELEASE) {
            button_set_state(button, button->state.flags & ~key_flag);
        }
        return true;
    }
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }

    const wui_tk_pointer_event *pointer = &event->data.pointer;
    bool inside = wui_tk_rect2i_contains(button->widget.bounds, pointer->pos);
    switch (pointer->kind) {
    case WUI_TK_POINTER_MOTION: {
        unsigned state = button->state.flags;
        if (inside) state |= BUTTON_HOVERED;
        else state &= ~BUTTON_HOVERED;
        button_set_state(button, state);
        return false;
    }
    case WUI_TK_POINTER_LEAVE:
        button_set_state(button, button->state.flags & ~BUTTON_HOVERED);
        return false;
    case WUI_TK_POINTER_PRESS:
        if (!inside || pointer->button != 0u) {
            return false;
        }
        button_set_state(button, button->state.flags | BUTTON_PRESSED);
        wui_tk_widget_focus(widget);
        wui_tk_widget_capture_pointer(widget);
        return true;
    case WUI_TK_POINTER_RELEASE: {
        if (pointer->button != 0u) {
            return false;
        }
        wui_tk_widget_release_pointer(widget);
        bool activate = inside && (button->state.flags & BUTTON_PRESSED) != 0u;
        button_set_state(button, button->state.flags & ~BUTTON_PRESSED);
        if (activate) {
            button_clicked(button, pointer->mods);
        }
        return activate;
    }
    default:
        return false;
    }
}

static bool button_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    const wui_tk_button *button = WUI_TK_CONTAINER_OF(widget, const wui_tk_button, widget);
    out->role = WUI_TK_ACCESSIBILITY_ROLE_BUTTON;
    const char *text = wui_tk_button_text(button);
    out->name = text[0] ? text : NULL;
    if (wui_tk_widget_is_disabled(widget)) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_DISABLED;
    } else {
        out->actions |= WUI_TK_ACCESSIBILITY_ACTION_INVOKE;
    }
    return true;
}

static bool button_accessibility_action(
    wui_tk_widget *widget,
    uint64_t node_id,
    const wui_tk_accessibility_action_request *request) {
    wui_tk_button *button = WUI_TK_CONTAINER_OF(widget, wui_tk_button, widget);
    if (node_id != wui_tk_widget_accessibility_id(widget) ||
        request->action != WUI_TK_ACCESSIBILITY_ACTION_INVOKE ||
        wui_tk_widget_is_disabled(widget)) {
        return false;
    }
    button_clicked(button, 0u);
    return true;
}

static void button_destroy(wui_tk_widget *widget) {
    wui_tk_button *button = WUI_TK_CONTAINER_OF(widget, wui_tk_button, widget);
    free(button->state.text);
    button->state.text = NULL;
}

static void button_cancel_interaction(wui_tk_widget *widget) {
    wui_tk_button *button = WUI_TK_CONTAINER_OF(widget, wui_tk_button, widget);
    button_set_state(button, button->state.flags &
        ~(BUTTON_PRESSED | BUTTON_ENTER_PRESSED | BUTTON_SPACE_PRESSED | BUTTON_HOVERED | BUTTON_FOCUSED));
}

static const wui_tk_widget_ops BUTTON_OPS = {
    .cancel_interaction = button_cancel_interaction,
    .name = "button",
    .measure_px = button_measure,
    .event_px = button_event,
    .key_release = true,
    .paint_px = button_paint,
    .destroy = button_destroy,
    .accessibility = button_accessibility,
    .accessibility_action = button_accessibility_action
};

static void button_ensure_init(wui_tk_button *button) {
    if (!button || button->widget.ops) {
        return;
    }
    wui_tk_widget_init(&button->widget, &BUTTON_OPS, NULL);
    wui_tk_widget_set_focusable(&button->widget, true);
    wui_tk_widget_set_builtin_identity(&button->widget, "button", "button");
}

void wui_tk_button_init(wui_tk_button *button) {
    if (!button) {
        return;
    }
    *button = (wui_tk_button){0};
    button_ensure_init(button);
}

wui_tk_widget *wui_tk_button_widget(wui_tk_button *button) {
    return button ? &button->widget : NULL;
}


wui_tk_button *wui_tk_button_new(wui_tk_widget *parent, const char *text) {
    wui_tk_button *control = malloc(sizeof(*control));
    if (!control) {
        return NULL;
    }
    wui_tk_button_init(control);
    bool initialized = wui_tk_button_set_text(control, text) == WUI_TK_OK;
    return wui_tk_widget_finish_new(&control->widget, parent, initialized) ? control : NULL;
}

void wui_tk_button_on_click(wui_tk_button *button, wui_tk_button_click_fn fn, void *userdata) {
    if (!button || button->widget.impl.destroyed) {
        return;
    }
    button->state.on_click = fn;
    button->state.click_userdata = userdata;
}

void wui_tk_button_take_text(wui_tk_button *button, char *text) {
    free(button->state.text);
    button->state.text = text;
    wui_tk_widget_invalidate(&button->widget);
}

wui_tk_status wui_tk_button_set_text(wui_tk_button *button, const char *text) {
    if (!button || button->widget.impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    button_ensure_init(button);
    if (!text) {
        text = "";
    }
    size_t len = strlen(text);
    if (len > (size_t)INT_MAX) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (strcmp(wui_tk_button_text(button), text) == 0) {
        return WUI_TK_OK;
    }
    char *copy = len > 0u ? (char *)malloc(len + 1u) : NULL;
    if (len > 0u && !copy) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (copy) {
        memcpy(copy, text, len + 1u);
    }
    button_release_external_tooltip(button);
    wui_tk_button_take_text(button, copy);
    button_sync_tooltip(button);
    return WUI_TK_OK;
}

const char *wui_tk_button_text(const wui_tk_button *button) {
    return (button && button->state.text) ? button->state.text : "";
}

void wui_tk_button_set_action_id(wui_tk_button *button, int32_t id) {
    if (!button) {
        return;
    }
    button_ensure_init(button);
    button->state.action_id = id;
}

bool wui_tk_button_is_pressed(const wui_tk_button *button) {
    return button && (button->state.flags & BUTTON_PRESSED) != 0u;
}

void wui_tk_button_set_icon(wui_tk_button *button, wui_tk_svg_icon_id icon) {
    if (!button || button->widget.impl.destroyed) {
        return;
    }
    button_ensure_init(button);
    if (icon <= WUI_TK_SVG_NONE || icon >= WUI_TK_SVG_COUNT) {
        icon = WUI_TK_SVG_NONE;
    }
    if (button->state.icon == icon) {
        return;
    }
    button_release_external_tooltip(button);
    button->state.icon = icon;
    button_sync_tooltip(button);
    wui_tk_widget_invalidate_flags(
        &button->widget, WUI_TK_WIDGET_INVALIDATE_MEASURE | WUI_TK_WIDGET_INVALIDATE_PAINT);
}
