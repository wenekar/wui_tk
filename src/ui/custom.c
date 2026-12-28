/* Logical widget callbacks over the retained tree's device-pixel protocol. */

#include "ui_internal.h"

#include <math.h>

static wui_tk_vec2f logical_size(float scale, wui_tk_vec2i size) {
    return wui_tk_vec2f_make((float)size.x / scale, (float)size.y / scale);
}

static int32_t extent_px(float scale, float length) {
    if (!(length > 0.0f)) {
        return 0;
    }
    return length >= (float)INT32_MAX / scale ? INT32_MAX : wui_tk_snap_px(scale, length);
}

static wui_tk_vec2i size_px(float scale, wui_tk_vec2f size) {
    return wui_tk_vec2i_make(extent_px(scale, size.x), extent_px(scale, size.y));
}

wui_tk_rect2f wui_tk_custom_bounds(const wui_tk_widget *widget) {
    wui_tk_rect2i rect = wui_tk_widget_bounds(widget);
    rect.x = rect.y = 0;
    return wui_tk_rect_from_px(wui_tk_widget_scale(widget), rect);
}

wui_tk_insets2f wui_tk_custom_padding(const wui_tk_widget *widget) {
    if (!widget) return wui_tk_insets2f_splat(0.0f);
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0);
    float scale = wui_tk_widget_scale(widget);
    return wui_tk_insets2f_make((float)pad.top / scale, (float)pad.right / scale,
                                (float)pad.bottom / scale, (float)pad.left / scale);
}

wui_tk_vec2f wui_tk_custom_scroll_offset(const wui_tk_widget *widget) {
    return logical_size(wui_tk_widget_scale(widget), wui_tk_widget_scroll_offset(widget));
}

wui_tk_vec2f wui_tk_custom_measure_child(wui_tk_widget *child, wui_tk_constraintsf limits) {
    float scale = wui_tk_widget_scale(child);
    wui_tk_constraints px = { .min = size_px(scale, limits.min), .max = size_px(scale, limits.max) };
    return logical_size(scale, wui_tk_widget_measure(child, px));
}

void wui_tk_custom_place_child(wui_tk_widget *child, wui_tk_rect2f bounds) {
    if (!child || !child->parent || child->impl.hidden) {
        return;
    }
    const wui_tk_widget *parent = child->parent;
    wui_tk_rect2i local = wui_tk_rect_to_px(wui_tk_widget_scale(parent), bounds);
    wui_tk_widget_place(child, wui_tk_widget_rect_to_surface(parent, local));
}

bool wui_tk_custom_contains(const wui_tk_widget *widget, wui_tk_rect2f bounds, wui_tk_vec2f pos) {
    float scale = wui_tk_widget_scale(widget);
    wui_tk_vec2i pixel = wui_tk_vec2i_make(wui_tk_snap_px(scale, pos.x), wui_tk_snap_px(scale, pos.y));
    return wui_tk_rect2i_contains(wui_tk_rect_to_px(scale, bounds), pixel);
}

wui_tk_vec2i wui_tk_custom_measure_px(const wui_tk_widget *widget, wui_tk_constraints px) {
    float scale = wui_tk_widget_scale(widget);
    wui_tk_constraintsf limits = {
        .min = logical_size(scale, px.min),
        .max = logical_size(scale, px.max),
    };
    if (px.max.x == INT32_MAX) limits.max.x = INFINITY;
    if (px.max.y == INT32_MAX) limits.max.y = INFINITY;
    return size_px(scale, widget->ops->measure(widget, limits));
}

wui_tk_vec2i wui_tk_custom_content_px(const wui_tk_widget *widget) {
    if (widget->ops && widget->ops->content_size) {
        return size_px(wui_tk_widget_scale(widget), widget->ops->content_size(widget));
    }
    return widget->ops && widget->ops->content_size_px
        ? widget->ops->content_size_px(widget) : wui_tk_vec2i_make(0, 0);
}

wui_tk_cursor wui_tk_custom_cursor_at(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    if (widget->ops && widget->ops->cursor) {
        return widget->ops->cursor(widget, wui_tk_widget_local(widget, pos));
    }
    return widget->ops && widget->ops->cursor_px
        ? widget->ops->cursor_px(widget, pos) : WUI_TK_CURSOR_AUTO;
}

static void scroll_event(wui_tk_custom_event *local, const wui_tk_widget *widget,
                         const wui_tk_pointer_event *p) {
    /* The surface derives a dominant-axis delta for raw axis events.
     * Direct widget dispatch can also receive the original axes alone. */
    bool axes_only = !p->scroll_lines && p->scroll_delta == 0.0f;
    local->scroll_is_distance = !p->notches && (p->scroll_is_distance ||
        (axes_only && (p->scroll_x != 0.0f || p->scroll_y != 0.0f)));
    float scale = local->scroll_is_distance ? wui_tk_widget_scale(widget) : 1.0f;
    if ((axes_only || local->scroll_is_distance || p->notches) &&
        (p->scroll_x != 0.0f || p->scroll_y != 0.0f)) {
        local->scroll = wui_tk_vec2f_make(p->scroll_x / scale, p->scroll_y / scale);
    } else if (wui_tk_pointer_is_horizontal_wheel(p)) {
        local->scroll.x = wui_tk_wheel_delta(p) / scale;
    } else {
        local->scroll.y = wui_tk_wheel_delta(p) / scale;
    }
}

bool wui_tk_custom_deliver(wui_tk_widget *widget, const wui_tk_ui_event *raw) {
    if (!widget->ops->event) {
        return widget->ops->event_px(widget, raw);
    }
    wui_tk_custom_event local = { .raw = raw };
    if (raw->kind == WUI_TK_EVENT_POINTER) {
        const wui_tk_pointer_event *p = &raw->data.pointer;
        local.pos = wui_tk_widget_local(widget, p->pos);
        if (p->kind == WUI_TK_POINTER_SCROLL) {
            scroll_event(&local, widget, p);
        }
    } else if (raw->kind >= WUI_TK_EVENT_DRAG_ENTER && raw->kind <= WUI_TK_EVENT_DROP) {
        local.pos = wui_tk_widget_local(widget, raw->data.drag.pos);
    }
    return widget->ops->event(widget, &local);
}

static float canvas_scale(const wui_tk_canvas *canvas) {
    return wui_tk_widget_scale(canvas->pixels->widget);
}

bool wui_tk_canvas_push_clip(wui_tk_canvas *canvas, wui_tk_rect2f rect) {
    return wui_tk_paint_push_clip(canvas->pixels, wui_tk_rect_to_px(canvas_scale(canvas), rect));
}

bool wui_tk_canvas_pop_clip(wui_tk_canvas *canvas) {
    return wui_tk_paint_pop_clip(canvas->pixels);
}

bool wui_tk_canvas_rect(wui_tk_canvas *canvas, wui_tk_rect2f rect, wui_tk_color color) {
    return wui_tk_paint_rect(canvas->pixels, wui_tk_rect_to_px(canvas_scale(canvas), rect), color);
}

bool wui_tk_canvas_rounded_rect(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, float radius, wui_tk_color color) {
    float scale = canvas_scale(canvas);
    return wui_tk_paint_rounded_rect(canvas->pixels, wui_tk_rect_to_px(scale, rect),
                                     extent_px(scale, radius), color);
}

bool wui_tk_canvas_stroke(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, float radius, float width, wui_tk_color color) {
    float scale = canvas_scale(canvas);
    int32_t stroke = width > 0.0f ? wui_tk_max_i32(1, extent_px(scale, width)) : 0;
    return wui_tk_scene_add_rounded_rect_stroke_px(
        canvas->pixels->scene, wui_tk_rect_to_px(scale, rect), extent_px(scale, radius),
        stroke, color) == WUI_TK_OK;
}

bool wui_tk_canvas_shadow(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, float radius, float blur, wui_tk_color color) {
    float scale = canvas_scale(canvas);
    return wui_tk_paint_shadow(canvas->pixels, wui_tk_rect_to_px(scale, rect),
                               extent_px(scale, radius), extent_px(scale, blur), color);
}

bool wui_tk_canvas_circle(
    wui_tk_canvas *canvas, wui_tk_vec2f center, float radius, wui_tk_color color) {
    float scale = canvas_scale(canvas);
    wui_tk_vec2i pos = wui_tk_vec2i_make(wui_tk_snap_px(scale, center.x), wui_tk_snap_px(scale, center.y));
    return wui_tk_scene_add_circle_px(canvas->pixels->scene, pos, extent_px(scale, radius),
                                       color, color.a) == WUI_TK_OK;
}

bool wui_tk_canvas_text(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, wui_tk_str text, wui_tk_color color, wui_tk_text_spec spec) {
    return wui_tk_paint_font(canvas->pixels, rect, text, color, spec);
}

bool wui_tk_canvas_image(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, const wui_tk_image_ref *image, uint8_t opacity) {
    /* The scene uses zero as the default (opaque) option. */
    if (opacity == 0) return true;
    wui_tk_rect2i dst = wui_tk_rect_to_px(canvas_scale(canvas), rect);
    wui_tk_cpu_image_options opt = { .opacity = opacity };
    if (image && !wui_tk_vec2i_eq(wui_tk_rect2i_size(dst), image->size)) {
        opt.flags = WUI_TK_OP_FLAG_IMAGE_LINEAR;
    }
    return wui_tk_scene_add_cpu_image_rect_px(canvas->pixels->scene, dst, image, &opt) == WUI_TK_OK;
}
