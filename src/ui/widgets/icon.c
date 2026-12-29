/* Retained icon widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/icons.h"
#include "wui_tk/scene.h"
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

static bool icon_definite_size(wui_tk_css_value v, int32_t basis) {
    return v.unit == WUI_TK_CSS_UNIT_PX ||
           v.unit == WUI_TK_CSS_UNIT_EM ||
           v.unit == WUI_TK_CSS_UNIT_REM ||
           v.unit == WUI_TK_CSS_UNIT_CH ||
           (v.unit == WUI_TK_CSS_UNIT_PERCENT && basis < INT32_MAX / 2);
}

static int32_t icon_axis_px(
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

static wui_tk_rect2i icon_fit_centered(
    wui_tk_rect2i box,
    int32_t src_w,
    int32_t src_h) {
    if (box.width <= 0 || box.height <= 0 || src_w <= 0 || src_h <= 0) {
        return wui_tk_rect2i_make(box.x, box.y, 0, 0);
    }
    int64_t fit_w = box.width;
    int64_t fit_h = box.height;
    if ((int64_t)src_w * box.height > (int64_t)src_h * box.width) {
        fit_h = ((int64_t)box.width * src_h + src_w / 2) / src_w;
    } else {
        fit_w = ((int64_t)box.height * src_w + src_h / 2) / src_h;
    }
    if (fit_w < 1) {
        fit_w = 1;
    }
    if (fit_h < 1) {
        fit_h = 1;
    }
    if (fit_w > box.width) {
        fit_w = box.width;
    }
    if (fit_h > box.height) {
        fit_h = box.height;
    }
    return wui_tk_rect2i_make(
        wui_tk_sat_i32((int64_t)box.x + wui_tk_half_up((int64_t)box.width - fit_w)),
        wui_tk_sat_i32((int64_t)box.y + wui_tk_half_up((int64_t)box.height - fit_h)),
        (int32_t)fit_w,
        (int32_t)fit_h);
}

static wui_tk_vec2i icon_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_icon *icon = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_icon, widget) : NULL;
    if (!icon) {
        return wui_tk_vec2i_make(0, 0);
    }
    const wui_tk_css_style *style = &widget->style;
    const wui_tk_css_scale_ctx *scale = &widget->style_scale;
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(scale, style->padding, 0);
    wui_tk_vec2i extent = wui_tk_insets2i_extent(pad);
    wui_tk_vec2i border = wui_tk_insets2i_extent(wui_tk_widget_border_insets(widget));
    int64_t chrome_x = (int64_t)extent.x + border.x;
    int64_t chrome_y = (int64_t)extent.y + border.y;
    wui_tk_vec2i natural;
    if (wui_tk_icon_has_image(icon)) {
        int32_t img_w = icon->state.intrinsic_size.x;
        int32_t img_h = icon->state.intrinsic_size.y;
        bool has_w = icon_definite_size(style->width, constraints.max.x);
        bool has_h = icon_definite_size(style->height, constraints.max.y);
        if (has_w && has_h) {
            natural = wui_tk_vec2i_make(
                icon_axis_px(style->width, constraints.min.x, constraints.max.x, scale),
                icon_axis_px(style->height, constraints.min.y, constraints.max.y, scale));
        } else if (has_w) {
            int32_t css_w = icon_axis_px(style->width, constraints.min.x, constraints.max.x, scale);
            int64_t inner_w = (int64_t)css_w > chrome_x ? (int64_t)css_w - chrome_x : 0;
            int64_t inner_h = (inner_w * img_h + img_w / 2) / img_w;
            natural = wui_tk_vec2i_make(css_w, wui_tk_sat_i32(inner_h + chrome_y));
        } else if (has_h) {
            int32_t css_h = icon_axis_px(style->height, constraints.min.y, constraints.max.y, scale);
            int64_t inner_h = (int64_t)css_h > chrome_y ? (int64_t)css_h - chrome_y : 0;
            int64_t inner_w = (inner_h * img_w + img_h / 2) / img_h;
            natural = wui_tk_vec2i_make(wui_tk_sat_i32(inner_w + chrome_x), css_h);
        } else {
            int64_t width = wui_tk_ctx_px(scale, img_w);
            int64_t height = wui_tk_ctx_px(scale, img_h);
            natural = wui_tk_vec2i_make(
                wui_tk_sat_i32(width + chrome_x),
                wui_tk_sat_i32(height + chrome_y));
        }
    } else {
        const char *label = wui_tk_icon_label(icon);
        wui_tk_ui_font font = icon_font(widget, label);
        int64_t width = wui_tk_ui_text_width(&font, wui_tk_cstr(label));
        int64_t height = font.line_h;
        natural = wui_tk_vec2i_make(
            wui_tk_sat_i32(width + chrome_x),
            wui_tk_sat_i32(height + chrome_y));
    }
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
    if (wui_tk_icon_has_image(icon)) {
        if (!wui_tk_paint_push_clip(paint, content)) {
            return;
        }
        float opacity = wui_tk_css_effective_opacity(&widget->style);
        if (opacity <= 0.0f) {
            wui_tk_paint_pop_clip(paint);
            return;
        }
        int32_t img_w = icon->state.intrinsic_size.x;
        int32_t img_h = icon->state.intrinsic_size.y;
        bool has_css_size =
            icon_definite_size(widget->style.width, content.width) ||
            icon_definite_size(widget->style.height, content.height);
        int32_t target_w = wui_tk_ctx_px(&widget->style_scale, img_w);
        int32_t target_h = wui_tk_ctx_px(&widget->style_scale, img_h);
        wui_tk_rect2i dst;
        if (!has_css_size && content.width >= target_w && content.height >= target_h) {
            dst = wui_tk_rect2i_make(
                wui_tk_sat_i32((int64_t)content.x + wui_tk_half_up((int64_t)content.width - target_w)),
                wui_tk_sat_i32((int64_t)content.y + wui_tk_half_up((int64_t)content.height - target_h)),
                target_w,
                target_h);
        } else {
            /* Explicit CSS bounds and smaller HiDPI fixed-size boxes fit preserving aspect ratio. */
            dst = icon_fit_centered(content, img_w, img_h);
        }
        wui_tk_image_ref image = icon->state.image;
        if (icon->state.image_source) {
            if (wui_tk_rect2i_is_empty(dst) ||
                !icon->state.image_source(icon->state.image_userdata, wui_tk_rect2i_size(dst), &image) ||
                !image.pixels || image.size.x <= 0 || image.size.y <= 0) {
                wui_tk_paint_pop_clip(paint);
                return;
            }
        }
        bool scaled = (dst.width != image.size.x || dst.height != image.size.y);
        if (!scaled && opacity >= 1.0f) {
            wui_tk_paint_image(paint, wui_tk_rect2i_pos(dst), &image);
        } else {
            uint32_t a = 255u;
            if (opacity < 1.0f) {
                a = (uint32_t)(opacity * 255.0f + 0.5f);
                if (a == 0u) {
                    wui_tk_paint_pop_clip(paint);
                    return;
                }
                if (a > 255u) {
                    a = 255u;
                }
            }
            wui_tk_cpu_image_options opt = {
                .opacity = (uint8_t)a,
                .flags = scaled ? (uint16_t)WUI_TK_OP_FLAG_IMAGE_LINEAR : 0u,
            };
            wui_tk_scene_add_cpu_image_rect_px(paint->scene, dst, &image, &opt);
        }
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
    if (wui_tk_widget_is_disabled(widget)) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_DISABLED;
    } else if (icon->state.action_id != 0) {
        out->actions |= WUI_TK_ACCESSIBILITY_ACTION_INVOKE;
    }
    return true;
}

static bool icon_accessibility_action(
    wui_tk_widget *widget,
    uint64_t node_id,
    const wui_tk_accessibility_action_request *request) {
    wui_tk_icon *icon = icon_of(widget);
    if (node_id != wui_tk_widget_accessibility_id(widget) ||
        !icon->state.action_id ||
        wui_tk_widget_is_disabled(widget) ||
        !request ||
        request->action != WUI_TK_ACCESSIBILITY_ACTION_INVOKE) {
        return false;
    }
    wui_tk_action act = {0};
    act.kind = WUI_TK_ACTION_ACTIVATE;
    act.id = icon->state.action_id;
    act.index = -1;
    wui_tk_widget_notify(widget, act);
    return true;
}

static void icon_destroy(wui_tk_widget *widget) {
    wui_tk_icon *icon = icon_of(widget);
    free(icon->state.label);
    icon->state.label = NULL;
}

static const wui_tk_widget_ops ICON_OPS = {
    .name = "icon",
    .measure_px = icon_measure,
    .event_px = icon_event,
    .hit_test_px = icon_hit_test,
    .paint_px = icon_paint,
    .destroy = icon_destroy,
    .accessibility = icon_accessibility,
    .accessibility_action = icon_accessibility_action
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
    wui_tk_image_ref next = image ? *image : (wui_tk_image_ref){0};
    if (!icon->state.image_source && memcmp(&next, &icon->state.image, sizeof(next)) == 0) {
        return;
    }
    icon->state.intrinsic_size = next.size;
    icon->state.image = next;
    icon->state.image_source = NULL;
    icon->state.image_userdata = NULL;
    wui_tk_widget_invalidate(&icon->widget);
}

void wui_tk_icon_set_image_source(
    wui_tk_icon *icon,
    wui_tk_vec2i intrinsic_size,
    wui_tk_icon_image_source_fn source,
    void *userdata) {
    if (!icon) {
        return;
    }
    if (!source || intrinsic_size.x <= 0 || intrinsic_size.y <= 0) {
        wui_tk_icon_set_image(icon, NULL);
        return;
    }
    icon->state.intrinsic_size = intrinsic_size;
    icon->state.image = (wui_tk_image_ref){0};
    icon->state.image_source = source;
    icon->state.image_userdata = userdata;
    wui_tk_widget_invalidate(&icon->widget);
}

bool wui_tk_icon_has_image(const wui_tk_icon *icon) {
    return icon && (icon->state.image_source || icon->state.image.pixels) &&
           icon->state.intrinsic_size.x > 0 && icon->state.intrinsic_size.y > 0;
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
