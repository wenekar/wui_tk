/* Retained widget text: CSS font resolution, measurement, fitting, caret geometry, and
 * text recording with proportional fonts or cell metrics. */

#include "ui_internal.h"

#include "font/spi/text.h"
#include "scene/spi/text_run.h"
#include "wui_tk/unicode.h"

#include <math.h>
#include <string.h>

#define ELLIPSIS "\xE2\x80\xA6"

static uint64_t key_mix(uint64_t h, const void *data, size_t len) {
    return wui_tk_fnv1a64_bytes((const uint8_t *)data, len, h);
}

static float dpi_of(const wui_tk_css_scale_ctx *scale) {
    return wui_tk_css_dpi_scale(scale ? scale->dpi_scale : 0.0f);
}

static const wui_tk_css_style *font_source(
    const wui_tk_css_style *style,
    const wui_tk_css_style *inherit,
    uint32_t flag) {
    if (style && (style->has_flags & flag) != 0u) {
        return style;
    }
    if (inherit && (inherit->has_flags & flag) != 0u) {
        return inherit;
    }
    return NULL;
}

void wui_tk_ui_font_resolve(
    wui_tk_ui_font *afont,
    wui_tk_font_session *session,
    const wui_tk_css_scale_ctx *scale,
    const wui_tk_css_style *style,
    const wui_tk_css_style *inherit,
    uint32_t flags) {
    memset(afont, 0, sizeof(*afont));
    afont->grid = wui_tk_widget_text_style(scale);
    afont->grid.flags = (flags & WUI_TK_UI_FONT_BOLD) != 0u
        ? (uint16_t)WUI_TK_GRID_TEXT_BOLD : (uint16_t)WUI_TK_GRID_TEXT_PLAIN;
    afont->line_h = afont->grid.cell_h;
    afont->cap_y = (float)afont->grid.cell_h * 0.5f;
    uint64_t key = UINT64_C(14695981039346656037);
    key = key_mix(key, &afont->grid, sizeof(afont->grid));
    afont->key = key;
    if (!session) {
        return;
    }

    float dpi = dpi_of(scale);
    /* The style pass computes em and percentage font sizes of widget styles
     * (src/ui/style_context.c), so only part styles scale the font size of the widget here. */
    float size = wui_tk_css_font_size(inherit, scale, wui_tk_css_root_font_size(scale));
    size = wui_tk_css_font_size(style, scale, size);
    /* Built-in bold, such as the title of the selected tab, yields only to a weight that
     * style itself sets, not to one that it inherits. */
    int32_t weight = 400;
    if (style && (style->has_flags & WUI_TK_CSS_HAS_FONT_WEIGHT) != 0u) {
        weight = style->font_weight;
    } else if ((flags & WUI_TK_UI_FONT_BOLD) != 0u) {
        weight = 700;
    } else if (inherit && (inherit->has_flags & WUI_TK_CSS_HAS_FONT_WEIGHT) != 0u) {
        weight = inherit->font_weight;
    }
    const wui_tk_css_style *src = font_source(style, inherit, WUI_TK_CSS_HAS_FONT_STYLE);
    bool italic = src && src->font_style != WUI_TK_CSS_FONT_NORMAL;
    src = font_source(style, inherit, WUI_TK_CSS_HAS_FONT_FAMILY);
    const char *family = (src && src->font_family[0]) ? src->font_family : NULL;
    src = font_source(style, inherit, WUI_TK_CSS_HAS_LINE_HEIGHT);
    float line = src ? wui_tk_css_resolve_line_height(src->line_height, size, scale) : 0.0f;

    wui_tk_font_text_style text = {
        .family = family,
        .role = (flags & WUI_TK_UI_FONT_ICON) != 0u && !family
            ? WUI_TK_FONT_ICON : WUI_TK_FONT_REGULAR,
        .weight = (uint32_t)wui_tk_clamp_i32(weight, 0, 1000),
        .italic = italic,
        .size_px = size,
        .device_pixel_ratio = dpi,
    };
    wui_tk_font_text_metrics metrics;
    if (wui_tk_font_get_text_metrics(session, &text, &metrics) != WUI_TK_OK) {
        return;
    }
    bool normal = line <= 0.0f;
    if (normal) {
        /* CSS line-height: normal spans the ascender and descender of the primary face. Text
         * runs center the capitals rather than seat the baseline at the ascender, so the line
         * also grows until half of its leading keeps the descender inside it. */
        line = metrics.ascent_px + metrics.descent_px;
        float descender_fit = 2.0f * (metrics.baseline_px + metrics.descent_px)
            - metrics.line_height_px;
        if (line < descender_fit) {
            line = descender_fit;
        }
        if (line < metrics.line_height_px) {
            line = metrics.line_height_px;
        }
    }
    int32_t line_h = wui_tk_css_float_to_int(ceilf(line - 1e-3f), true);
    if (line_h < 1) {
        line_h = 1;
    }
    float em = metrics.line_height_px;
    if (normal && isfinite(em) && fabsf(em - roundf(em)) < 1e-3f) {
        int32_t em_px = wui_tk_css_float_to_int(roundf(em), true);
        if (((int64_t)line_h - em_px) % 2 != 0 && line_h < INT32_MAX) {
            /* Text runs put half of the leading above the em box and round that to a whole device
             * pixel, so an odd leading would move the capitals by half a pixel depending on where
             * the line starts. */
            line_h++;
        }
    }
    uint64_t epoch = wui_tk_ui_font_epoch(session);

    afont->session = session;
    afont->style = text;
    afont->line_h = line_h;
    /* Text runs and line-centered icon faces both place half of the extra leading above each
     * line and anchor glyphs on metrics.cap_center_px. */
    afont->cap_y = ((float)line_h - metrics.line_height_px) * 0.5f + metrics.cap_center_px;
    key = key_mix(key, &session, sizeof(session));
    key = key_mix(key, &epoch, sizeof(epoch));
    key = key_mix(key, &text.role, sizeof(text.role));
    key = key_mix(key, &text.weight, sizeof(text.weight));
    key = key_mix(key, &text.italic, sizeof(text.italic));
    key = key_mix(key, &text.size_px, sizeof(text.size_px));
    key = key_mix(key, &text.device_pixel_ratio, sizeof(text.device_pixel_ratio));
    key = key_mix(key, &line_h, sizeof(line_h));
    if (family) {
        key = key_mix(key, family, strlen(family));
    }
    afont->key = key;
}

uint64_t wui_tk_ui_font_epoch(const wui_tk_font_session *session) {
    uint64_t epoch = 0u;
    if (session) {
        (void)wui_tk_font_get_layout_epoch(session, &epoch);
    }
    return epoch;
}

wui_tk_font_session *wui_tk_widget_fonts(const wui_tk_widget *widget) {
    const wui_tk_surface *surface = wui_tk_widget_surface(widget);
    return surface ? surface->impl.fonts : NULL;
}

void wui_tk_widget_font(
    const wui_tk_widget *widget,
    const wui_tk_css_style *part,
    uint32_t flags,
    wui_tk_ui_font *afont) {
    wui_tk_ui_font_resolve(
        afont,
        wui_tk_widget_fonts(widget),
        widget ? &widget->style_scale : NULL,
        part ? part : (widget ? &widget->style : NULL),
        part && widget ? &widget->style : NULL,
        flags);
}

/* Returns the text that a font measures: for proportional text, the text up to its first line
 * feed without a carriage return before it, as the session text helpers measure caret
 * positions; for cell metrics, the whole text, as cell-grid text draws it on one row. */
static wui_tk_str first_line(const wui_tk_ui_font *font, wui_tk_str text) {
    if (!text.data) {
        return wui_tk_str_from(NULL, 0u);
    }
    if (!font->session) {
        return text;
    }
    const char *nl = text.len > 0u ? (const char *)memchr(text.data, '\n', text.len) : NULL;
    if (!nl) {
        return text;
    }
    size_t len = (size_t)(nl - text.data);
    if (len > 0u && text.data[len - 1u] == '\r') {
        len--;
    }
    return wui_tk_str_from(text.data, len);
}

static int32_t px_up(float v) {
    return wui_tk_css_float_to_int(ceilf(v - 1e-3f), true);
}

int32_t wui_tk_widget_line_height(const wui_tk_widget *widget) {
    wui_tk_ui_font font;
    wui_tk_widget_font(widget, NULL, 0u, &font);
    if (font.session || !widget) {
        return font.line_h;
    }
    /* Cell-grid text ignores line-height, but scroll containers derive the wheel step from
     * this line height, so a line-height that resolves to a positive height scrolls by the
     * same distance with and without a font session. A line height of 0 or less acts as
     * normal on both, and normal differs between them. */
    float line = wui_tk_css_line_height(&widget->style, &widget->style_scale, 0.0f);
    if (line <= 0.0f) {
        return font.line_h;
    }
    int32_t line_h = px_up(line);
    return line_h < 1 ? 1 : line_h;
}

float wui_tk_ui_text_advance(const wui_tk_ui_font *font, wui_tk_str text) {
    text = first_line(font, text);
    if (text.len == 0u) {
        return 0.0f;
    }
    if (font->session) {
        wui_tk_font_text_extent extent;
        if (wui_tk_font_measure_text_px(font->session, &font->style, text, 0.0f, &extent) ==
            WUI_TK_OK) {
            return extent.width_px;
        }
        return 0.0f;
    }
    return (float)wui_tk_sat_i32((int64_t)wui_tk_utf8_run_cells(text) * font->grid.advance);
}

int32_t wui_tk_ui_text_width(const wui_tk_ui_font *font, wui_tk_str text) {
    if (!font->session) {
        text = first_line(font, text);
        if (text.len == 0u) {
            return 0;
        }
        return wui_tk_sat_i32((int64_t)wui_tk_utf8_run_cells(text) * font->grid.advance);
    }
    return px_up(wui_tk_ui_text_advance(font, text));
}

size_t wui_tk_ui_text_fit(
    const wui_tk_ui_font *font, wui_tk_str text, int32_t max_w, int32_t *awidth) {
    text = first_line(font, text);
    size_t len = 0u;
    int32_t width = 0;
    if (font->session) {
        float w = 0.0f;
        if (max_w > 0 &&
            wui_tk_font_fit_text(font->session, &font->style, text, (float)max_w, &len, &w) ==
                WUI_TK_OK) {
            width = px_up(w);
        } else {
            len = 0u;
        }
    } else if (font->grid.advance > 0 && max_w > 0) {
        int32_t cells = 0;
        len = wui_tk_utf8_fit_cells_ex(text, max_w / font->grid.advance, awidth ? &cells : NULL);
        if (awidth) {
            width = wui_tk_sat_i32((int64_t)cells * font->grid.advance);
        }
    }
    if (awidth) {
        *awidth = width;
    }
    return len;
}

size_t wui_tk_ui_text_fit_ellipsis(
    const wui_tk_ui_font *font, wui_tk_str text, int32_t max_w,
    int32_t *awidth, int32_t *aellipsis_w) {
    text = first_line(font, text);
    int32_t width = 0;
    int32_t ellipsis = 0;
    size_t len = wui_tk_ui_text_fit(font, text, max_w, &width);
    if (len < text.len) {
        ellipsis = wui_tk_ui_text_width(font, WUI_TK_LIT(ELLIPSIS));
        len = max_w > ellipsis ? wui_tk_ui_text_fit(font, text, max_w - ellipsis, &width) : 0u;
        if (len == 0u) {
            width = 0;
        }
        if (ellipsis > max_w) {
            ellipsis = 0;
        }
    }
    if (awidth) {
        *awidth = width;
    }
    if (aellipsis_w) {
        *aellipsis_w = ellipsis;
    }
    return len;
}

int32_t wui_tk_ui_text_caret_x(const wui_tk_ui_font *font, wui_tk_str text, size_t offset) {
    text = first_line(font, text);
    if (offset > text.len) {
        offset = text.len;
    }
    if (offset == 0u) {
        return 0;
    }
    if (font->session) {
        float x = 0.0f;
        if (wui_tk_font_get_caret_x(font->session, &font->style, text, offset, &x) != WUI_TK_OK) {
            return 0;
        }
        return wui_tk_css_float_to_int(x, true);
    }
    return wui_tk_sat_i32(
        (int64_t)wui_tk_utf8_run_cells(wui_tk_str_from(text.data, offset)) * font->grid.advance);
}

size_t wui_tk_ui_text_offset_at(const wui_tk_ui_font *font, wui_tk_str text, int32_t x) {
    text = first_line(font, text);
    if (font->session) {
        size_t offset = 0u;
        if (wui_tk_font_hit_test_text(font->session, &font->style, text, (float)x, &offset, NULL) !=
            WUI_TK_OK) {
            return 0u;
        }
        return offset;
    }
    return wui_tk_utf8_offset_at_x(text, x, font->grid.advance);
}

int32_t wui_tk_ui_text_center_y_offset(
    const wui_tk_ui_font *font, int32_t y, int32_t h, bool half_up, float *acenter_y_offset) {
    if (font->session) {
        double ideal_rel = (double)h * 0.5 - (double)font->cap_y;
        int64_t rel = 0;
        if (isfinite(ideal_rel)) {
            const double limit = (double)INT32_MAX * 2.0;
            if (ideal_rel >= limit) {
                rel = (int64_t)INT32_MAX * 2;
            } else if (ideal_rel <= -limit) {
                rel = -(int64_t)INT32_MAX * 2;
            } else {
                rel = (int64_t)llround(ideal_rel);
            }
        }
        /* Rounding the cap center must not move a line that fits the span out of it. */
        if (h >= font->line_h) {
            int64_t last = (int64_t)h - font->line_h;
            rel = rel < 0 ? 0 : (rel > last ? last : rel);
        }
        if (acenter_y_offset) {
            float offset = (float)(ideal_rel - (double)rel);
            *acenter_y_offset = isfinite(offset) ? offset : 0.0f;
        }
        return wui_tk_sat_i32((int64_t)y + rel);
    }
    if (acenter_y_offset) {
        *acenter_y_offset = 0.0f;
    }
    int64_t free_h = (int64_t)h - font->grid.cell_h;
    return wui_tk_sat_i32((int64_t)y + (half_up ? wui_tk_half_up(free_h) : free_h / 2));
}

int32_t wui_tk_ui_text_center_y(const wui_tk_ui_font *font, int32_t y, int32_t h, bool half_up) {
    return wui_tk_ui_text_center_y_offset(font, y, h, half_up, NULL);
}

bool wui_tk_ui_text_draw_offset(
    const wui_tk_ui_font *font,
    wui_tk_scene *scene,
    wui_tk_rect2i box,
    wui_tk_color color,
    wui_tk_str text,
    float center_y_offset_px) {
    if (!scene) {
        return false;
    }
    if (!font->session) {
        return wui_tk_scene_add_grid_text_px(scene, box, font->grid, color, text) == WUI_TK_OK;
    }
    if (text.len == 0u) {
        return true;
    }
    box.height = font->line_h;
    if (box.width < 1) {
        box.width = 1;
    }
    const wui_tk_scene_text_style style = {
        .family = font->style.family,
        .role = font->style.role,
        .weight = font->style.weight,
        .italic = font->style.italic,
        .size_px = font->style.size_px,
        .line_height_px = (float)font->line_h,
        .color = color,
    };
    return wui_tk_scene_add_text_run_px_aligned(
        scene, box, text, &style, center_y_offset_px) == WUI_TK_OK;
}

bool wui_tk_ui_text_draw(
    const wui_tk_ui_font *font,
    wui_tk_scene *scene,
    wui_tk_rect2i box,
    wui_tk_color color,
    wui_tk_str text) {
    return wui_tk_ui_text_draw_offset(font, scene, box, color, text, 0.0f);
}

wui_tk_status wui_tk_widget_get_font_style(
    const wui_tk_widget *widget,
    const wui_tk_css_style *style,
    wui_tk_font_text_style *astyle,
    float *aline_height_px) {
    if (astyle) {
        memset(astyle, 0, sizeof(*astyle));
    }
    if (aline_height_px) {
        *aline_height_px = 0.0f;
    }
    if (!widget || !astyle) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_ui_font font;
    wui_tk_widget_font(widget, style, 0u, &font);
    if (!font.session) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    *astyle = font.style;
    if (aline_height_px) {
        *aline_height_px = (float)font.line_h;
    }
    return WUI_TK_OK;
}
