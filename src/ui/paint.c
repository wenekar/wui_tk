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

static wui_tk_insets2i resolved_border_insets(const wui_tk_paint_box_style *style) {
    wui_tk_insets2i b = style->border_insets;
    if (b.top < 0) b.top = 0;
    if (b.right < 0) b.right = 0;
    if (b.bottom < 0) b.bottom = 0;
    if (b.left < 0) b.left = 0;
    if (b.top == 0 && b.right == 0 && b.bottom == 0 && b.left == 0 && style->border_width > 0) {
        b.top = b.right = b.bottom = b.left = style->border_width;
    }
    return b;
}

static bool border_insets_has_any(wui_tk_insets2i b) {
    return b.top > 0 || b.right > 0 || b.bottom > 0 || b.left > 0;
}

static bool border_insets_uniform(wui_tk_insets2i b) {
    return b.top == b.right && b.top == b.bottom && b.top == b.left;
}

static int32_t border_insets_max(wui_tk_insets2i b) {
    int32_t m = b.top > b.right ? b.top : b.right;
    if (b.bottom > m) m = b.bottom;
    if (b.left > m) m = b.left;
    return m;
}

static bool paint_box_border(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    const wui_tk_paint_box_style *style,
    bool behind_fill) {
    wui_tk_insets2i b = resolved_border_insets(style);
    if (!border_insets_has_any(b) || style->border_color.a == 0u) {
        return true;
    }
    int32_t radius = style->radius > 0 ? style->radius : 0;
    if (border_insets_uniform(b)) {
        if (radius > 0) {
            /* Let the opaque inset cover the border color. Blending a hollow
             * stroke and a fill separately exposes the backdrop along the arc. */
            if (behind_fill && style->bg_color.a == 255u && radius > b.top) {
                return wui_tk_paint_rounded_rect(paint, local, radius, style->border_color);
            }
            return wui_tk_scene_add_rounded_rect_stroke_px(
                paint->scene, local, radius, b.top, style->border_color) == WUI_TK_OK;
        }
        return wui_tk_paint_rect_stroke(paint, local, b.top, style->border_color);
    }
    return wui_tk_scene_add_rect_border_px(paint->scene, local, b, style->border_color) == WUI_TK_OK;
}

static bool paint_box_fill(
    wui_tk_paint_context *paint,
    wui_tk_rect2i local,
    const wui_tk_paint_box_style *style,
    wui_tk_rect2i *out_fill) {
    wui_tk_insets2i b = resolved_border_insets(style);
    bool has_border = border_insets_has_any(b) && style->border_color.a > 0u;
    int32_t radius = style->radius > 0 ? style->radius : 0;
    wui_tk_rect2i fill = has_border
        ? wui_tk_rect2i_apply_insets(local, b)
        : local;
    if (wui_tk_rect2i_is_empty(fill)) {
        return true;
    }
    if (style->bg_color.a > 0u) {
        int32_t max_b = has_border ? border_insets_max(b) : 0;
        int32_t fill_radius = radius > max_b ? radius - max_b : 0;
        if (!wui_tk_paint_rounded_rect(paint, fill, fill_radius, style->bg_color)) {
            return false;
        }
    }
    if (out_fill) {
        *out_fill = fill;
    }
    return true;
}

wui_tk_paint_box_style wui_tk_paint_box_style_of(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale) {
    wui_tk_paint_box_style out = { 0 };
    if (!style) {
        return out;
    }
    if (style->border_radius.val != 0.0f) {
        out.radius = wui_tk_css_resolve_int(style->border_radius, 0.0f, 0.0f, scale, true);
    }
    if (!(style->has_flags & (WUI_TK_CSS_HAS_BG_COLOR | WUI_TK_CSS_HAS_BORDER_COLOR |
                              WUI_TK_CSS_HAS_SHADOW))) {
        return out;
    }
    float opacity = wui_tk_css_effective_opacity(style);
    if ((style->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u) {
        out.bg_color = wui_tk_color_opacity(style->bg_color, opacity);
    }
    if ((style->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u) {
        out.border_color = wui_tk_color_opacity(style->border_color, opacity);
        out.border_insets = wui_tk_css_border_insets(style, scale);
        out.border_width = border_insets_max(out.border_insets);
    }
    if (style->has_flags & WUI_TK_CSS_HAS_SHADOW) {
        (void)wui_tk_paint_shadow_style_of(style, scale, out.radius, &out);
        out.shadow_color = wui_tk_color_opacity(out.shadow_color, opacity);
    }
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
    if (wui_tk_rect2i_is_empty(local) ||
        (!out_fill && !style->border_color.a && !style->bg_color.a)) {
        return true;
    }
    if (!paint_box_border(paint, local, style, true)) {
        return false;
    }
    return paint_box_fill(paint, local, style, out_fill);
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
    bool clip = wui_tk_widget_clips(widget) && visible_children(widget);
    wui_tk_paint_box_style box_style = { 0 };
    wui_tk_insets2i border_insets = { 0 };
    bool clipped_box = clip && wui_tk_widget_is_box(widget);
    bool defer_box_border = false;
    if (clip) {
        box_style = wui_tk_paint_box_style_of(&widget->style, &widget->style_scale);
        border_insets = resolved_border_insets(&box_style);
        bool has_border = border_insets_has_any(border_insets) && box_style.border_color.a > 0u;
        defer_box_border = clipped_box && has_border && box_style.radius > 0;
    }
    if (defer_box_border) {
        (void)paint_box_fill(&paint, wui_tk_paint_bounds(&paint), &box_style, NULL);
    } else if (clipped_box) {
        (void)wui_tk_paint_box(&paint, wui_tk_paint_bounds(&paint), &box_style, NULL);
    } else if (widget->ops && widget->ops->paint) {
        wui_tk_canvas canvas = { .bounds = wui_tk_custom_bounds(widget), .pixels = &paint };
        widget->ops->paint(widget, &canvas);
    } else if (widget->ops && widget->ops->paint_px) {
        widget->ops->paint_px(widget, &paint);
    }
    wui_tk_rect2i clip_rect = { 0 };
    if (clip) {
        clip_rect = wui_tk_widget_clip_rect(widget);
        wui_tk_rect2i local_clip = wui_tk_rect2i_translate(
            clip_rect,
            wui_tk_vec2i_sub(wui_tk_vec2i_make(0, 0), wui_tk_rect2i_pos(widget->bounds)));
        bool pushed = false;
        bool ov_x = wui_tk_widget_overflow(widget, 0) != WUI_TK_CSS_OVERFLOW_VISIBLE;
        bool ov_y = wui_tk_widget_overflow(widget, 1) != WUI_TK_CSS_OVERFLOW_VISIBLE;
        bool ops_clip = widget->ops && widget->ops->clip_children;
        if (box_style.radius > 0 && (ov_x || ops_clip) && (ov_y || ops_clip)) {
            int32_t r = box_style.radius;
            int32_t radii[4] = { r, r, r, r };
            if (ov_x || ov_y) {
                /* Overflow clips already inset to the padding box; subtract adjacent border
                   widths so child corners follow the inner edge of the rounded border. */
                int32_t tl = wui_tk_max_i32(border_insets.top, border_insets.left);
                int32_t tr = wui_tk_max_i32(border_insets.top, border_insets.right);
                int32_t br = wui_tk_max_i32(border_insets.bottom, border_insets.right);
                int32_t bl = wui_tk_max_i32(border_insets.bottom, border_insets.left);
                radii[0] = r > tl ? r - tl : 0;
                radii[1] = r > tr ? r - tr : 0;
                radii[2] = r > br ? r - br : 0;
                radii[3] = r > bl ? r - bl : 0;
            }
            if (radii[0] > 0 || radii[1] > 0 || radii[2] > 0 || radii[3] > 0) {
                pushed = wui_tk_scene_push_rounded_clip_radii_px(
                    paint.scene, local_clip, radii) == WUI_TK_OK;
            } else {
                pushed = wui_tk_paint_push_clip(&paint, local_clip);
            }
        } else {
            pushed = wui_tk_paint_push_clip(&paint, local_clip);
        }
        if (!pushed) {
            return;
        }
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
    if (defer_box_border && !scene->overflow) {
        (void)paint_box_border(&paint, wui_tk_paint_bounds(&paint), &box_style, false);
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
