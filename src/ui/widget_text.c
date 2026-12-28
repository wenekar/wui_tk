/* Logical widget text and the corresponding device-pixel operations. */

#include "wui_tk/widget_text.h"

#include "ui_internal.h"
#include "font/spi/text.h"
#include "wui_tk/dpi.h"
#include "wui_tk/unicode.h"

wui_tk_font_text_style wui_tk_widget_text_font(
    const wui_tk_widget *widget, wui_tk_text_spec spec) {
    float scale = wui_tk_widget_scale(widget);
    return (wui_tk_font_text_style){
        .family = spec.family,
        .role = spec.role,
        .weight = spec.weight,
        .italic = spec.italic,
        .size_px = (spec.size > 0.0f ? spec.size : WUI_TK_FONT_DEFAULT_SIZE_PX) * scale,
        .device_pixel_ratio = scale,
    };
}

bool wui_tk_paint_font_px(
    wui_tk_paint_context *paint, wui_tk_rect2i rect, wui_tk_str text,
    wui_tk_color color, const wui_tk_font_text_style *font, wui_tk_grid_text_style fallback) {
    if (!paint || (!text.data && text.len > 0u)) {
        return false;
    }
    if (text.len == 0u || wui_tk_rect2i_is_empty(rect) || color.a == 0u) {
        return true;
    }
    if (!font) {
        return wui_tk_paint_text(paint, rect, fallback, color, text);
    }
    const wui_tk_scene_text_style style = {
        .family = font->family,
        .role = font->role,
        .weight = font->weight,
        .italic = font->italic,
        .size_px = font->size_px,
        .line_height_px = (float)rect.height,
        .color = color,
    };
    return wui_tk_scene_add_text_run_px(paint->scene, rect, text, &style) == WUI_TK_OK;
}

static wui_tk_str first_line(wui_tk_str text) {
    size_t end;
    if (wui_tk_str_find_char(text, '\n', &end)) {
        text.len = end > 0u && text.data[end - 1u] == '\r' ? end - 1u : end;
    }
    return text;
}

static wui_tk_font_session *resolve_font(
    const wui_tk_widget *widget, wui_tk_text_spec spec, wui_tk_font_text_style *font) {
    *font = wui_tk_widget_text_font(widget, spec);
    /* The scene limits the physical size, while the session limits the logical size. */
    return font->size_px <= WUI_TK_SCENE_TEXT_MAX_SIZE_PX ? wui_tk_widget_fonts(widget) : NULL;
}

wui_tk_vec2f wui_tk_measure_font_px(
    wui_tk_font_session *session, wui_tk_str text, const wui_tk_font_text_style *font,
    wui_tk_grid_text_style fallback) {
    if (!text.data && text.len) {
        return wui_tk_vec2f_splat(0.0f);
    }
    wui_tk_font_text_extent extent;
    if (session && font && wui_tk_font_measure_text_px(session, font, text, 0.0f, &extent) == WUI_TK_OK) {
        return wui_tk_vec2f_make(extent.width_px, extent.height_px);
    }
    return wui_tk_vec2f_make((float)wui_tk_utf8_run_cells(text) * (float)fallback.advance,
                             (float)fallback.cell_h);
}

wui_tk_vec2f wui_tk_widget_measure_text(
    const wui_tk_widget *widget, wui_tk_text_spec spec, wui_tk_str text) {
    if (!text.data && text.len) {
        return wui_tk_vec2f_splat(0.0f);
    }
    wui_tk_font_text_style font;
    wui_tk_font_session *session = resolve_font(widget, spec, &font);
    wui_tk_grid_text_style grid = wui_tk_widget_text_style(widget ? &widget->style_scale : NULL);
    wui_tk_vec2f size = wui_tk_measure_font_px(session, first_line(text), &font, grid);
    return wui_tk_vec2f_make(size.x / font.device_pixel_ratio, size.y / font.device_pixel_ratio);
}

bool wui_tk_paint_font(
    wui_tk_paint_context *paint, wui_tk_rect2f rect, wui_tk_str text,
    wui_tk_color color, wui_tk_text_spec spec) {
    if (!paint || (!text.data && text.len)) {
        return false;
    }
    const wui_tk_widget *widget = paint->widget;
    wui_tk_font_text_style font;
    wui_tk_font_session *session = resolve_font(widget, spec, &font);
    wui_tk_font_text_metrics metrics;
    bool use_font = session && wui_tk_font_get_text_metrics(session, &font, &metrics) == WUI_TK_OK;
    wui_tk_grid_text_style grid = wui_tk_widget_text_style(widget ? &widget->style_scale : NULL);
    if (spec.weight >= 600u || spec.role == WUI_TK_FONT_BOLD || spec.role == WUI_TK_FONT_MONO_BOLD) {
        grid.flags |= WUI_TK_GRID_TEXT_BOLD;
    }
    if (spec.italic) {
        grid.flags |= WUI_TK_GRID_TEXT_ITALIC;
    }
    return wui_tk_paint_font_px(paint, wui_tk_rect_to_px(font.device_pixel_ratio, rect),
                                first_line(text), color, use_font ? &font : NULL, grid);
}
