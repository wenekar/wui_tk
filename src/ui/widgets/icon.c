/* Retained icon widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/icons.h"
#include "wui_tk/unicode.h"
#include "wui_tk/widgets.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static wui_tk_icon *icon_of(wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF(widget, wui_tk_icon, widget);
}

/* Resolves the font of an icon label: the icon role for a label of icon font code points
 * (Private Use Area), so its metrics come from the icon face, and the text font otherwise. */
static wui_tk_ui_font icon_font(const wui_tk_widget *widget, const char *label) {
    wui_tk_str s = wui_tk_cstr(label);
    bool icons = s.len > 0u;
    for (size_t i = 0u; icons && i < s.len;) {
        uint32_t cp = 0u;
        int n = wui_tk_utf8_decode_one(wui_tk_str_slice(s, i, s.len), &cp);
        if (n <= 0) {
            icons = false;
            break;
        }
        icons = wui_tk_icon_is_pua(cp);
        i += (size_t)n;
    }
    wui_tk_ui_font font;
    wui_tk_widget_font(widget, NULL, icons ? WUI_TK_UI_FONT_ICON : 0u, &font);
    return font;
}

static wui_tk_vec2i icon_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_icon *icon = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_icon, widget) : NULL;
    if (!icon) {
        return wui_tk_vec2i_make(0, 0);
    }
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0);
    wui_tk_vec2i extent = wui_tk_insets2i_extent(pad);
    wui_tk_vec2i border = wui_tk_insets2i_extent(wui_tk_widget_border_insets(widget));
    int64_t width = 0;
    int64_t height = 0;
    if (icon->state.image.pixels && icon->state.image.size.x > 0 && icon->state.image.size.y > 0) {
        width = icon->state.image.size.x;
        height = icon->state.image.size.y;
    } else {
        const char *label = wui_tk_icon_label(icon);
        wui_tk_ui_font font = icon_font(widget, label);
        width = wui_tk_ui_text_width(&font, wui_tk_cstr(label));
        height = font.line_h;
    }
    wui_tk_vec2i natural = wui_tk_vec2i_make(
        wui_tk_sat_i32(width + extent.x + border.x),
        wui_tk_sat_i32(height + extent.y + border.y));
    return wui_tk_constraints_clamp(constraints, natural);
}

static void icon_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_icon *icon = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_icon, widget) : NULL;
    if (!icon || !paint) {
        return;
    }
    wui_tk_rect2i bounds = wui_tk_paint_bounds(paint);
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(&widget->style, &widget->style_scale);
    wui_tk_rect2i content = bounds;
    wui_tk_rect2i fill = {0};
    if (wui_tk_paint_box(paint, bounds, &box, &fill)) {
        content = fill;
    }
    if (box.border_width == 0 && box.border_color.a > 0u && wui_tk_widget_focus_visible(widget)) {
        wui_tk_paint_rect_stroke(paint, bounds, wui_tk_widget_hairline_width(widget), box.border_color);
    }
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0);
    content = wui_tk_rect2i_apply_insets(content, pad);
    if (wui_tk_rect2i_is_empty(content)) {
        return;
    }
    if (icon->state.image.pixels && icon->state.image.size.x > 0 && icon->state.image.size.y > 0) {
        if (!wui_tk_paint_push_clip(paint, content)) {
            return;
        }
        wui_tk_paint_image(paint, wui_tk_rect2i_pos(content), &icon->state.image);
        wui_tk_paint_pop_clip(paint);
        return;
    }
    const char *label = wui_tk_icon_label(icon);
    if (!label[0]) {
        return;
    }
    wui_tk_ui_font font = icon_font(widget, label);
    wui_tk_color base_fg = (widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? widget->style.text_color : wui_tk_rgba(255u, 255u, 255u, 255u);
    wui_tk_color fg = wui_tk_color_opacity(base_fg, wui_tk_css_effective_opacity(&widget->style));
    int32_t width = 0;
    size_t len = wui_tk_ui_text_fit(&font, wui_tk_cstr(label), content.width, &width);
    if (len == 0u) {
        return;
    }
    float y_off = 0.0f;
    wui_tk_rect2i trect = wui_tk_rect2i_make(
        wui_tk_sat_i32((int64_t)content.x + wui_tk_half_up((int64_t)content.width - width)),
        wui_tk_ui_text_center_y_offset(&font, content.y, content.height, true, &y_off),
        width,
        font.line_h);
    wui_tk_ui_text_draw_offset(&font, paint->scene, trect, fg, wui_tk_str_from(label, len), y_off);
}

/* The surface sets the hover and focus pseudo-classes, so the icon manages
   only the active state of its press. */
static void icon_set_pressed(wui_tk_icon *icon, bool pressed) {
    icon->state.pressed = pressed;
    unsigned pseudo = wui_tk_widget_style_pseudo(&icon->widget);
    wui_tk_widget_set_style_pseudo(&icon->widget, pressed
        ? pseudo | WUI_TK_CSS_PSEUDO_ACTIVE : pseudo & ~WUI_TK_CSS_PSEUDO_ACTIVE);
}

static bool icon_hit_test(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    const wui_tk_icon *icon = WUI_TK_CONTAINER_OF(widget, const wui_tk_icon, widget);
    /* An icon without an action or an event handler is decoration, so the
       widget behind it takes the hover state and the pointer cursor. */
    return (icon->state.action_id != 0 || widget->impl.event_fn != NULL) &&
           wui_tk_rect2i_contains(widget->bounds, pos);
}

static bool icon_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_icon *icon = widget
        ? WUI_TK_CONTAINER_OF(widget, wui_tk_icon, widget) : NULL;
    if (!icon || !event) {
        return false;
    }
    if (event->kind == WUI_TK_EVENT_CAPTURE_LOST || event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        if (icon->state.pressed) {
            icon_set_pressed(icon, false);
        }
        return event->kind == WUI_TK_EVENT_CAPTURE_LOST && icon->state.action_id != 0;
    }
    if (!icon->state.action_id || event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    const wui_tk_pointer_event *pointer = &event->data.pointer;
    bool inside = wui_tk_rect2i_contains(widget->bounds, pointer->pos);
    switch (pointer->kind) {
    case WUI_TK_POINTER_PRESS:
        if (!inside || pointer->button != 0u) {
            return false;
        }
        icon_set_pressed(icon, true);
        wui_tk_widget_capture_pointer(widget);
        return true;
    case WUI_TK_POINTER_RELEASE: {
        if (pointer->button != 0u) {
            return false;
        }
        wui_tk_widget_release_pointer(widget);
        bool activate = inside && icon->state.pressed;
        icon_set_pressed(icon, false);
        if (!activate) {
            return false;
        }
        wui_tk_action act = {0};
        act.kind = WUI_TK_ACTION_ACTIVATE;
        act.id = icon->state.action_id;
        act.index = -1;
        act.modifiers = pointer->mods;
        wui_tk_widget_notify(widget, act);
        return true;
    }
    default:
        return false;
    }
}

static bool icon_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    const wui_tk_icon *icon = WUI_TK_CONTAINER_OF(widget, const wui_tk_icon, widget);
    out->role = WUI_TK_ACCESSIBILITY_ROLE_IMAGE;
    const char *label = wui_tk_icon_label(icon);
    out->name = label[0] ? label : NULL;
    out->states |= WUI_TK_ACCESSIBILITY_STATE_READ_ONLY;
    if (icon->state.action_id != 0) {
        out->actions |= WUI_TK_ACCESSIBILITY_ACTION_INVOKE;
    }
    return true;
}

static void icon_destroy(wui_tk_widget *widget) {
    wui_tk_icon *icon = icon_of(widget);
    free(icon->state.label);
    icon->state.label = NULL;
}

static const wui_tk_widget_ops ICON_OPS = {
    .name = "icon",
    .measure = icon_measure,
    .event = icon_event,
    .hit_test = icon_hit_test,
    .paint = icon_paint,
    .destroy = icon_destroy,
    .accessibility = icon_accessibility
};

void wui_tk_icon_init(wui_tk_icon *icon) {
    if (!icon) {
        return;
    }
    *icon = (wui_tk_icon){0};
    wui_tk_widget_init(&icon->widget, &ICON_OPS, NULL);
    wui_tk_widget_set_builtin_identity(&icon->widget, "icon", "icon");
    wui_tk_widget_set_keeps_press_focus(&icon->widget, true);
}

wui_tk_widget *wui_tk_icon_widget(wui_tk_icon *icon) {
    return icon ? &icon->widget : NULL;
}

wui_tk_icon *wui_tk_icon_new(wui_tk_widget *parent) {
    wui_tk_icon *widget = malloc(sizeof(*widget));
    if (!widget) {
        return NULL;
    }
    wui_tk_icon_init(widget);
    return wui_tk_widget_finish_new(&widget->widget, parent, true) ? widget : NULL;
}

void wui_tk_icon_set_image(wui_tk_icon *icon, const wui_tk_image_ref *image) {
    if (!icon) {
        return;
    }
    wui_tk_icon_widget(icon);
    wui_tk_image_ref next = image ? *image : (wui_tk_image_ref){0};
    if (memcmp(&next, &icon->state.image, sizeof(next)) == 0) {
        return;
    }
    icon->state.image = next;
    wui_tk_widget_invalidate(&icon->widget);
}

bool wui_tk_icon_has_image(const wui_tk_icon *icon) {
    return icon && icon->state.image.pixels &&
           icon->state.image.size.x > 0 && icon->state.image.size.y > 0;
}

wui_tk_status wui_tk_icon_set_label(wui_tk_icon *icon, const char *label) {
    if (!icon || icon->widget.impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_icon_widget(icon);
    if (!label) {
        label = "";
    }
    size_t len = strlen(label);
    if (len > (size_t)INT_MAX) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (strcmp(wui_tk_icon_label(icon), label) == 0) {
        return WUI_TK_OK;
    }
    char *copy = len > 0u ? (char *)malloc(len + 1u) : NULL;
    if (len > 0u && !copy) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (copy) {
        memcpy(copy, label, len + 1u);
    }
    free(icon->state.label);
    icon->state.label = copy;
    wui_tk_widget_invalidate(&icon->widget);
    return WUI_TK_OK;
}

const char *wui_tk_icon_label(const wui_tk_icon *icon) {
    return (icon && icon->state.label) ? icon->state.label : "";
}

void wui_tk_icon_set_action_id(wui_tk_icon *icon, int32_t id) {
    if (!icon) {
        return;
    }
    wui_tk_icon_widget(icon);
    icon->state.action_id = id;
    if (!id && icon->state.pressed) {
        wui_tk_widget_release_pointer(&icon->widget);
        icon_set_pressed(icon, false);
    }
}
