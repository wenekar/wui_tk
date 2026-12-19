/* Retained widget paint helpers and recursive scene emission. */

#include "ui_internal.h"

#include <string.h>

bool wui_tk_paint_shadow_style_of(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale,
    int32_t radius,
    wui_tk_paint_box_style *out) {
    (void)radius;
    if (!style || !out || (style->has_flags & WUI_TK_CSS_HAS_SHADOW) == 0u) {
        return false;
    }
    out->shadow_offset = wui_tk_vec2i_make(
        wui_tk_css_resolve_int(style->shadow_x, 0.0f, 0.0f, scale, false),
        wui_tk_css_resolve_int(style->shadow_y, 0.0f, 0.0f, scale, false));
    out->shadow_blur = wui_tk_css_resolve_int(style->shadow_blur, 0.0f, 0.0f, scale, true);
    out->shadow_color = style->shadow_color;
    return out->shadow_color.a > 0u;
}

bool wui_tk_paint_box_shadow(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    const wui_tk_paint_box_style *style) {
    if (!paint || !style || style->shadow_color.a == 0u) {
        return true;
    }
    return wui_tk_paint_shadow(
        paint,
        wui_tk_rect2i_translate(local, style->shadow_offset),
        style->radius,
        style->shadow_blur,
        style->shadow_color);
}

wui_tk_paint_box_style wui_tk_paint_box_style_of(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale) {
    wui_tk_paint_box_style out = { 0 };
    if (!style) {
        return out;
    }
    float opacity = wui_tk_css_effective_opacity(style);
    if ((style->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u) {
        out.bg_color = wui_tk_color_opacity(style->bg_color, opacity);
    }
    if ((style->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u) {
        out.border_color = wui_tk_color_opacity(style->border_color, opacity);
    }
    out.border_width = wui_tk_css_border_width(style, scale);
    out.radius = wui_tk_css_resolve_int(style->border_radius, 0.0f, 0.0f, scale, true);
    (void)wui_tk_paint_shadow_style_of(style, scale, out.radius, &out);
    out.shadow_color = wui_tk_color_opacity(out.shadow_color, opacity);
    return out;
}

bool wui_tk_paint_box(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    const wui_tk_paint_box_style *style,
    wui_tk_rect2i *out_fill) {
    if (out_fill) {
        *out_fill = wui_tk_rect2i_make(0, 0, 0, 0);
    }
    if (!paint || !style || !paint->scene || paint->scene->overflow) {
        return false;
    }
    if (wui_tk_rect2i_is_empty(local)) {
        return true;
    }
    int32_t border = style->border_width > 0 ? style->border_width : 0;
    int32_t radius = style->radius > 0 ? style->radius : 0;
    if (border > 0 && style->border_color.a > 0u) {
        bool ok = radius > 0
            ? wui_tk_paint_rounded_rect(paint, local, radius, style->border_color)
            : wui_tk_paint_rect_stroke(paint, local, border, style->border_color);
        if (!ok) {
            return false;
        }
    }
    wui_tk_rect2i fill = border > 0 ? wui_tk_rect2i_inset(local, border) : local;
    if (wui_tk_rect2i_is_empty(fill)) {
        return true;
    }
    if (style->bg_color.a > 0u) {
        int32_t fill_radius = radius > border ? radius - border : 0;
        if (!wui_tk_paint_rounded_rect(paint, fill, fill_radius, style->bg_color)) {
            return false;
        }
    }
    if (out_fill) {
        *out_fill = fill;
    }
    return true;
}

wui_tk_rect2i wui_tk_paint_bounds(const wui_tk_paint_context *paint) {
    if (!paint) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    return wui_tk_rect2i_from_pos_size(wui_tk_vec2i_make(0, 0), paint->size);
}

bool wui_tk_paint_push_clip(wui_tk_paint_context *paint, wui_tk_rect2i local) {
    return paint && wui_tk_scene_push_clip_px(paint->scene, local) == WUI_TK_OK;
}

bool wui_tk_paint_pop_clip(wui_tk_paint_context *paint) {
    return paint && wui_tk_scene_pop_clip_px(paint->scene) == WUI_TK_OK;
}

bool wui_tk_paint_rect(wui_tk_paint_context *paint, wui_tk_rect2i local, wui_tk_color color) {
    return paint && wui_tk_scene_add_rect_px(paint->scene, local, color) == WUI_TK_OK;
}

bool wui_tk_paint_rect_stroke(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    int32_t width,
    wui_tk_color color) {
    return paint && wui_tk_scene_add_rect_stroke_px(paint->scene, local, width, color) == WUI_TK_OK;
}

bool wui_tk_paint_rounded_rect(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    int32_t radius,
    wui_tk_color color) {
    return paint && wui_tk_scene_add_rounded_rect_px(paint->scene, local, radius, color) == WUI_TK_OK;
}

bool wui_tk_paint_shadow(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    int32_t radius,
    int32_t blur,
    wui_tk_color color) {
    return paint && wui_tk_scene_add_shadow_px(paint->scene, local, radius, blur, color) == WUI_TK_OK;
}

bool wui_tk_paint_image(
    wui_tk_paint_context *paint,
    wui_tk_vec2i local,
    const wui_tk_image_ref *image) {
    return paint && wui_tk_scene_add_cpu_image_px(paint->scene, local, image) == WUI_TK_OK;
}

bool wui_tk_paint_text(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    wui_tk_grid_text_style style,
    wui_tk_color color,
    wui_tk_str text) {
    return paint && wui_tk_scene_add_grid_text_px(paint->scene, local, style, color, text) == WUI_TK_OK;
}

bool wui_tk_paint_text_run(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    const wui_tk_css_style *style,
    wui_tk_color color,
    wui_tk_str text) {
    if (!paint || (!text.data && text.len > 0u)) {
        return false;
    }
    if (text.len == 0u || wui_tk_rect2i_is_empty(local) || color.a == 0u) {
        return true;
    }
    wui_tk_ui_font font;
    if (paint->widget) {
        wui_tk_widget_font(paint->widget, style, 0u, &font);
    } else {
        wui_tk_ui_font_resolve(&font, NULL, NULL, style, NULL, 0u);
    }
    bool multiline = memchr(text.data, '\n', text.len) != NULL;
    float y_off = 0.0f;
    int32_t y = multiline
        ? local.y
        : wui_tk_ui_text_center_y_offset(&font, local.y, local.height, true, &y_off);
    size_t start = 0u;
    while (start <= text.len) {
        const char *nl = start < text.len
            ? (const char *)memchr(text.data + start, '\n', text.len - start) : NULL;
        size_t end = nl ? (size_t)(nl - text.data) : text.len;
        size_t stop = (end > start && text.data[end - 1u] == '\r') ? end - 1u : end;
        wui_tk_str line = wui_tk_str_from(text.data + start, stop - start);
        if (line.len > 0u) {
            wui_tk_rect2i box = wui_tk_rect2i_make(
                local.x, y, wui_tk_ui_text_width(&font, line), font.line_h);
            if (!wui_tk_ui_text_draw_offset(&font, paint->scene, box, color, line, y_off)) {
                return false;
            }
        }
        if (!nl) {
            break;
        }
        y = wui_tk_sat_i32((int64_t)y + font.line_h);
        start = end + 1u;
    }
    return true;
}

static bool visible_children(const struct wui_tk_widget *widget) {
    for (const struct wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        if (!c->impl.destroyed && !c->impl.hidden) {
            return true;
        }
    }
    return false;
}

static void paint_tree(const struct wui_tk_widget *widget, wui_tk_scene *scene) {
    if (!widget || widget->impl.destroyed || widget->impl.hidden || !scene ||
        wui_tk_scene_begin_node(scene, widget, wui_tk_rect2i_pos(widget->bounds)) != WUI_TK_OK) {
        return;
    }
    wui_tk_paint_context paint = {
        .scene = scene,
        .size = wui_tk_rect2i_size(widget->bounds),
        .widget = widget
    };
    if (widget->ops && widget->ops->paint) {
        widget->ops->paint(widget, &paint);
    }
    bool clip = wui_tk_widget_clips(widget) && visible_children(widget);
    wui_tk_rect2i clip_rect = wui_tk_widget_clip_rect(widget);
    if (clip && !wui_tk_paint_push_clip(
            &paint,
            wui_tk_rect2i_translate(
                clip_rect, wui_tk_vec2i_sub(wui_tk_vec2i_make(0, 0), wui_tk_rect2i_pos(widget->bounds))))) {
        return;
    }
    /* A scroll container skips children outside its viewport, so a long scrolled list emits
       scene operations only for the rows on screen. */
    bool cull = clip && widget->impl.scroll && wui_tk_widget_scroll_axes(widget) != 0u;
    for (struct wui_tk_widget *c = widget->first_child; c && !scene->overflow; c = c->next_sibling) {
        if (cull && !wui_tk_rect2i_is_empty(c->bounds) &&
            !wui_tk_rect2i_overlaps(c->bounds, clip_rect)) {
            continue;
        }
        paint_tree(c, scene);
    }
    if (widget->impl.scroll && !scene->overflow) {
        wui_tk_scroll_paint_bars(widget, &paint);
    }
    if (clip) {
        (void)wui_tk_paint_pop_clip(&paint);
    }
    wui_tk_scene_end_scope(scene);
}

bool wui_tk_widget_append_scene(const struct wui_tk_widget *root, wui_tk_scene *scene) {
    if (!scene) {
        return false;
    }
    paint_tree(root, scene);
    return !scene->overflow;
}
