/* Stateless control metrics, label parsing, and scene painting helpers. */

#include "wui_tk/ui.h"

#include "base/unicode.h"
#include "font/internal/shared.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static wui_tk_palette ui_effective_palette(const wui_tk_palette *palette) {
    return palette ? *palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
}

static wui_tk_metrics ui_effective_metrics(const wui_tk_metrics *metrics) {
    if (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f) {
        return *metrics;
    }
    return wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);
}

static float ui_px(const wui_tk_metrics *m, float logical_px) {
    return logical_px * (m->scale > 0.0f ? m->scale : 1.0f);
}

static float ui_roundf(float v) {
    return floorf(v + 0.5f);
}

static wui_tk_color ui_dim_if_disabled(wui_tk_color c, uint32_t state_flags) {
    if ((state_flags & WUI_TK_STATE_DISABLED) != 0u) {
        return wui_tk_color_with_alpha(c, 0.5f);
    }
    return c;
}

static wui_tk_vec2f ui_measure_5x7(float font_size_px, wui_tk_str utf8, float wrap_width_px) {
    float sz = font_size_px > 0.0f ? font_size_px : WUI_TK_FONT_DEFAULT_SIZE_PX;
    if (wui_tk_str_is_empty(utf8)) {
        return wui_tk_vec2f_make(0.0f, sz);
    }
    float adv = ui_roundf(sz * (6.0f / 7.0f));
    if (adv < 1.0f) {
        adv = 1.0f;
    }
    float line_h = ui_roundf(sz * 1.25f);
    if (line_h < sz) {
        line_h = sz;
    }

    float cur_x = 0.0f;
    float max_x = 0.0f;
    uint32_t lines = 1u;
    size_t i = 0u;
    while (i < utf8.len) {
        wui_tk_str rem = wui_tk_str_slice(utf8, i, utf8.len);
        uint32_t cp = 0u;
        int step = wui_tk_utf8_decode_one(rem, &cp);
        if (step <= 0) {
            i++;
            continue;
        }
        i += (size_t)step;
        if (cp == '\n') {
            if (cur_x > max_x) {
                max_x = cur_x;
            }
            cur_x = 0.0f;
            lines++;
            continue;
        }
        if (cp == '\r') {
            continue;
        }
        float gw = adv;
        if (cp >= WUI_TK_ICON_FIRST_CP && cp <= WUI_TK_ICON_LAST_CP) {
            gw = sz;
        } else {
            int w = wui_tk_unicode_width(cp);
            if (w == 2) {
                gw = adv * 2.0f;
            }
        }
        if (wrap_width_px > 0.0f && cur_x > 0.0f && cur_x + gw > wrap_width_px) {
            if (cur_x > max_x) {
                max_x = cur_x;
            }
            cur_x = 0.0f;
            lines++;
        }
        cur_x += gw;
    }
    if (cur_x > max_x) {
        max_x = cur_x;
    }
    float total_h = (lines == 1u) ? sz : ((float)(lines - 1u) * line_h + sz);
    return wui_tk_vec2f_make(max_x, total_h);
}

wui_tk_parsed_label wui_tk_split_label(wui_tk_str raw) {
    wui_tk_parsed_label out;
    memset(&out, 0, sizeof(out));
    if (wui_tk_str_is_empty(raw)) {
        return out;
    }

    size_t triple = 0u;
    if (wui_tk_str_find(raw, WUI_TK_LIT("###"), &triple)) {
        out.display = wui_tk_str_slice(raw, 0u, triple);
        out.id_text = wui_tk_str_slice(raw, triple + 3u, raw.len);
        out.global_scope = 1u;
        return out;
    }

    size_t pair = 0u;
    if (wui_tk_str_find(raw, WUI_TK_LIT("##"), &pair)) {
        out.display = wui_tk_str_slice(raw, 0u, pair);
        out.id_text = raw;
        out.global_scope = 0u;
        return out;
    }

    out.display = raw;
    out.id_text = raw;
    out.global_scope = 0u;
    return out;
}

float wui_tk_ui_cap_center(wui_tk_font_role role, float font_size_px) {
    float sz = font_size_px > 0.0f ? font_size_px : WUI_TK_FONT_DEFAULT_SIZE_PX;
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (fonts) {
        return wui_tk_font_cap_center(fonts, (uint32_t)role, sz);
    }
    return sz * 0.5f;
}

wui_tk_vec2f wui_tk_ui_measure_text(
    wui_tk_font_role role,
    float font_size_px,
    wui_tk_str utf8,
    float wrap_width_px) {
    float sz = font_size_px > 0.0f ? font_size_px : WUI_TK_FONT_DEFAULT_SIZE_PX;
    if (wui_tk_str_is_empty(utf8)) {
        return wui_tk_vec2f_make(0.0f, sz);
    }
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (fonts) {
        wui_tk_text_bounds bounds;
        memset(&bounds, 0, sizeof(bounds));
        if (wui_tk_font_measure_text(fonts, (uint32_t)role, sz, utf8, wrap_width_px, &bounds) == WUI_TK_OK) {
            return wui_tk_vec2f_make(bounds.width, bounds.height > 0.0f ? bounds.height : sz);
        }
    }
    return ui_measure_5x7(sz, utf8, wrap_width_px);
}

wui_tk_vec2f wui_tk_measure_button(
    const wui_tk_metrics *metrics,
    wui_tk_str label,
    bool primary) {
    wui_tk_metrics m = ui_effective_metrics(metrics);
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    wui_tk_font_role role = primary ? WUI_TK_FONT_BOLD : WUI_TK_FONT_REGULAR;
    float scaled_size = ui_roundf(ui_px(&m, m.body_size));
    float pad_x = primary ? ui_roundf(ui_px(&m, 16.0f)) : ui_roundf(ui_px(&m, m.frame_padding_x));
    wui_tk_vec2f text_sz = wui_tk_ui_measure_text(role, scaled_size, parsed.display, 0.0f);
    float width = ceilf(text_sz.x) + pad_x * 2.0f;
    float height = wui_tk_metrics_frame_height(&m);
    return wui_tk_vec2f_make(width, height);
}

/* Emits a logical WUI_TK_OP_TEXT_RUN together with shaped WUI_TK_PRIM_GLYPH
 * instances and glyph audit entries for text anchored at origin. */
static wui_tk_status ui_emit_text_run_with_glyphs(
    wui_tk_slice *slice,
    wui_tk_vec2f origin,
    wui_tk_str text,
    wui_tk_font_role role,
    float font_px,
    float wrap_width_px,
    wui_tk_color color) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (wui_tk_str_is_empty(text) || color.a == 0u) {
        return WUI_TK_OK;
    }

    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (!fonts) {
        wui_tk_vec2f measured = wui_tk_ui_measure_text(role, font_px, text, wrap_width_px);
        wui_tk_rect2f text_bounds = wui_tk_rect2f_make(origin.x, origin.y, measured.x, measured.y);
        return wui_tk_slice_add_text_run(
            slice, text_bounds, text, role, font_px, wrap_width_px, color);
    }

    float eff_px = font_px > 0.0f ? font_px : WUI_TK_FONT_DEFAULT_SIZE_PX;
    wui_tk_glyph_atlas atlas_before = {0};
    wui_tk_glyph_atlas atlas_after = {0};
    (void)wui_tk_font_get_atlas(fonts, &atlas_before);
    uint32_t prev_inst_count = slice->instance_count;

    wui_tk_shaped_glyph stack_glyphs[128];
    wui_tk_shaped_glyph *glyphs = stack_glyphs;
    uint32_t cap = (uint32_t)(sizeof(stack_glyphs) / sizeof(stack_glyphs[0]));
    uint32_t total = 0u;
    wui_tk_text_bounds tb;
    memset(&tb, 0, sizeof(tb));
    wui_tk_status st = wui_tk_font_shape_run(
        fonts, (uint32_t)role, font_px, origin, text, wrap_width_px, glyphs, cap, &total, &tb);
    if (st == WUI_TK_ERR_OVERFLOW && total > cap) {
        glyphs = (wui_tk_shaped_glyph *)malloc((size_t)total * sizeof(wui_tk_shaped_glyph));
        if (glyphs) {
            st = wui_tk_font_shape_run(
                fonts, (uint32_t)role, font_px, origin, text, wrap_width_px, glyphs, total, &total, &tb);
        } else {
            st = WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }

    (void)wui_tk_font_get_atlas(fonts, &atlas_after);
    if (atlas_before.width > 0u && atlas_before.height > 0u &&
        (atlas_after.width != atlas_before.width || atlas_after.height != atlas_before.height)) {
        wui_tk_font_rescale_glyph_uvs(
            slice->instances, prev_inst_count,
            atlas_before.width, atlas_before.height,
            atlas_after.width, atlas_after.height);
    }

    wui_tk_vec2f measured = (st == WUI_TK_OK)
        ? wui_tk_vec2f_make(tb.width, tb.height > 0.0f ? tb.height : eff_px)
        : wui_tk_ui_measure_text(role, font_px, text, wrap_width_px);
    wui_tk_rect2f text_bounds = wui_tk_rect2f_make(origin.x, origin.y, measured.x, measured.y);
    wui_tk_status out_st = wui_tk_slice_add_text_run(
        slice, text_bounds, text, role, font_px, wrap_width_px, color);
    if (out_st == WUI_TK_OK && st == WUI_TK_OK && glyphs && total > 0u) {
        uint32_t first_inst = slice->instance_count;
        if (wui_tk_slice_add_shaped_glyphs(slice, glyphs, total, color) == WUI_TK_OK) {
            uint32_t inst_idx = first_inst;
            for (uint32_t i = 0u; i < total; i++) {
                const wui_tk_shaped_glyph *sg = &glyphs[i];
                if ((sg->flags & WUI_TK_GLYPH_VISIBLE) == 0u ||
                    sg->quad.width <= 0.0f || sg->quad.height <= 0.0f) {
                    continue;
                }
                if (!wui_tk_rect2f_is_empty(sg->local_ink)) {
                    bool is_ic = (sg->codepoint >= WUI_TK_ICON_FIRST_CP &&
                                  sg->codepoint <= WUI_TK_ICON_LAST_CP);
                    wui_tk_rect2f ink = wui_tk_rect2f_make(
                        sg->quad.x + sg->local_ink.x,
                        sg->quad.y + sg->local_ink.y,
                        sg->local_ink.width,
                        sg->local_ink.height);
                    wui_tk_rect2f vis = ink;
                    float ltop = sg->quad.y - sg->offset_y;
                    if (!is_ic && sg->cap_bottom_offset > sg->cap_top_offset) {
                        vis.y = ltop + sg->cap_top_offset;
                        vis.height = sg->cap_bottom_offset - sg->cap_top_offset;
                    }
                    wui_tk_slice_glyph_audit aud = {0};
                    aud.instance_index = inst_idx;
                    aud.codepoint = sg->codepoint;
                    aud.font_role = (uint32_t)role;
                    aud.font_size = font_px;
                    aud.ink_rect = ink;
                    aud.visual_rect = vis;
                    aud.is_icon = is_ic ? 1u : 0u;
                    (void)wui_tk_slice_add_glyph_audit(slice, aud);
                }
                inst_idx++;
            }
        }
    }
    if (glyphs && glyphs != stack_glyphs) {
        free(glyphs);
    }
    return out_st;
}

wui_tk_status wui_tk_paint_aligned_text(
    wui_tk_slice *slice,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f frame,
    wui_tk_str text,
    wui_tk_font_role role,
    float font_size_px,
    wui_tk_color color,
    bool center_x) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (wui_tk_str_is_empty(text) || color.a == 0u) {
        return WUI_TK_OK;
    }

    wui_tk_metrics m = ui_effective_metrics(metrics);
    float sz = font_size_px > 0.0f ? font_size_px : ui_roundf(ui_px(&m, m.body_size));
    float cap_center = wui_tk_ui_cap_center(role, sz);
    wui_tk_vec2f measured = wui_tk_vec2f_make(0.0f, sz);

    float min_ink_x = 1e9f;
    float max_ink_x = -1e9f;
    float min_ink_y = 1e9f;
    float max_ink_y = -1e9f;
    bool has_icon = false;
    bool has_text = false;

    wui_tk_shaped_glyph stack_glyphs[128];
    wui_tk_shaped_glyph *glyphs = NULL;
    uint32_t total = 0u;

    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (fonts) {
        wui_tk_glyph_atlas atlas_before = {0};
        wui_tk_glyph_atlas atlas_after = {0};
        (void)wui_tk_font_get_atlas(fonts, &atlas_before);
        uint32_t prev_inst_count = slice->instance_count;
        glyphs = stack_glyphs;
        uint32_t cap = (uint32_t)(sizeof(stack_glyphs) / sizeof(stack_glyphs[0]));
        wui_tk_text_bounds tb;
        memset(&tb, 0, sizeof(tb));
        wui_tk_status st = wui_tk_font_shape_run(
            fonts, (uint32_t)role, sz, wui_tk_vec2f_make(0.0f, 0.0f),
            text, 0.0f, glyphs, cap, &total, &tb);
        if (st == WUI_TK_ERR_OVERFLOW && total > cap) {
            glyphs = (wui_tk_shaped_glyph *)malloc((size_t)total * sizeof(wui_tk_shaped_glyph));
            if (glyphs) {
                st = wui_tk_font_shape_run(
                    fonts, (uint32_t)role, sz, wui_tk_vec2f_make(0.0f, 0.0f),
                    text, 0.0f, glyphs, total, &total, &tb);
            } else {
                st = WUI_TK_ERR_OUT_OF_MEMORY;
            }
        }
        (void)wui_tk_font_get_atlas(fonts, &atlas_after);
        if (atlas_before.width > 0u && atlas_before.height > 0u &&
            (atlas_after.width != atlas_before.width || atlas_after.height != atlas_before.height)) {
            wui_tk_font_rescale_glyph_uvs(
                slice->instances, prev_inst_count,
                atlas_before.width, atlas_before.height,
                atlas_after.width, atlas_after.height);
        }
        if (st == WUI_TK_OK) {
            measured = wui_tk_vec2f_make(tb.width, tb.height > 0.0f ? tb.height : sz);
            for (uint32_t i = 0u; i < total; i++) {
                const wui_tk_shaped_glyph *g = &glyphs[i];
                if ((g->flags & WUI_TK_GLYPH_VISIBLE) == 0u || wui_tk_rect2f_is_empty(g->local_ink)) {
                    continue;
                }
                float ix0 = g->quad.x + g->local_ink.x;
                float ix1 = ix0 + g->local_ink.width;
                float iy0 = g->quad.y + g->local_ink.y;
                float iy1 = iy0 + g->local_ink.height;
                if (ix0 < min_ink_x) min_ink_x = ix0;
                if (ix1 > max_ink_x) max_ink_x = ix1;
                if (iy0 < min_ink_y) min_ink_y = iy0;
                if (iy1 > max_ink_y) max_ink_y = iy1;
                if (g->codepoint >= WUI_TK_ICON_FIRST_CP && g->codepoint <= WUI_TK_ICON_LAST_CP) {
                    has_icon = true;
                } else {
                    has_text = true;
                }
            }
        } else {
            if (glyphs && glyphs != stack_glyphs) {
                free(glyphs);
            }
            glyphs = NULL;
            total = 0u;
            measured = wui_tk_ui_measure_text(role, sz, text, 0.0f);
        }
    } else {
        measured = ui_measure_5x7(sz, text, 0.0f);
        /* 5x7 fallback: glyphs span [0, sz] vertically and [0, adv - 1px] horizontally. */
        float adv = ui_roundf(sz * (6.0f / 7.0f));
        float tail_pad = adv > 1.0f ? (adv / 6.0f) : 0.0f;
        if (measured.x > tail_pad) {
            min_ink_x = 0.0f;
            max_ink_x = measured.x - tail_pad;
        }
        min_ink_y = 0.0f;
        max_ink_y = sz;
    }

    wui_tk_vec2f center = wui_tk_rect2f_center(frame);
    float origin_x = frame.x;
    if (center_x) {
        if (min_ink_x < max_ink_x) {
            origin_x = center.x - (min_ink_x + max_ink_x) * 0.5f;
        } else {
            origin_x = center.x - measured.x * 0.5f;
        }
    }

    float line_top = center.y - cap_center;
    if (has_icon && !has_text && min_ink_y < max_ink_y) {
        line_top = center.y - (min_ink_y + max_ink_y) * 0.5f;
    }

    wui_tk_rect2f text_bounds = wui_tk_rect2f_make(origin_x, line_top, measured.x, measured.y);
    wui_tk_status out_st = wui_tk_slice_add_text_run(slice, text_bounds, text, role, sz, 0.0f, color);
    if (glyphs && total > 0u) {
        for (uint32_t i = 0u; i < total; i++) {
            glyphs[i].quad.x += origin_x;
            glyphs[i].quad.y += line_top;
        }
        uint32_t first_inst = slice->instance_count;
        if (wui_tk_slice_add_shaped_glyphs(slice, glyphs, total, color) == WUI_TK_OK) {
            uint32_t inst_idx = first_inst;
            for (uint32_t i = 0u; i < total; i++) {
                const wui_tk_shaped_glyph *sg = &glyphs[i];
                if ((sg->flags & WUI_TK_GLYPH_VISIBLE) == 0u ||
                    sg->quad.width <= 0.0f || sg->quad.height <= 0.0f) {
                    continue;
                }
                if (!wui_tk_rect2f_is_empty(sg->local_ink)) {
                    bool is_ic = (sg->codepoint >= WUI_TK_ICON_FIRST_CP && sg->codepoint <= WUI_TK_ICON_LAST_CP);
                    wui_tk_rect2f ink = wui_tk_rect2f_make(
                        sg->quad.x + sg->local_ink.x,
                        sg->quad.y + sg->local_ink.y,
                        sg->local_ink.width,
                        sg->local_ink.height);
                    wui_tk_rect2f vis = ink;
                    float ltop = sg->quad.y - sg->offset_y;
                    if (!is_ic && sg->cap_bottom_offset > sg->cap_top_offset) {
                        vis.y = ltop + sg->cap_top_offset;
                        vis.height = sg->cap_bottom_offset - sg->cap_top_offset;
                    }
                    wui_tk_slice_glyph_audit aud = {0};
                    aud.instance_index = inst_idx;
                    aud.codepoint = sg->codepoint;
                    aud.font_role = (uint32_t)role;
                    aud.font_size = sz;
                    aud.ink_rect = ink;
                    aud.visual_rect = vis;
                    aud.is_icon = is_ic ? 1u : 0u;
                    (void)wui_tk_slice_add_glyph_audit(slice, aud);
                }
                inst_idx++;
            }
        }
    }
    if (glyphs && glyphs != stack_glyphs) {
        free(glyphs);
    }
    return out_st;
}

wui_tk_status wui_tk_paint_button(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    wui_tk_str label,
    uint32_t state_flags) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette pal = ui_effective_palette(palette);
    wui_tk_metrics m = ui_effective_metrics(metrics);
    wui_tk_parsed_label parsed = wui_tk_split_label(label);

    bool primary = (state_flags & WUI_TK_STATE_PRIMARY) != 0u;
    bool hovered = (state_flags & WUI_TK_STATE_HOVERED) != 0u;
    bool held = (state_flags & WUI_TK_STATE_ACTIVE) != 0u;
    bool disabled = (state_flags & WUI_TK_STATE_DISABLED) != 0u;

    wui_tk_color fill = wui_tk_rgba(0u, 0u, 0u, 0u);
    wui_tk_color border = wui_tk_rgba(0u, 0u, 0u, 0u);
    float border_w = 0.0f;
    wui_tk_color text_color = wui_tk_rgba(0u, 0u, 0u, 0u);

    if (primary) {
        fill = held ? pal.action_active : (hovered ? pal.action_hover : pal.action);
        fill = ui_dim_if_disabled(fill, state_flags);
        text_color = ui_dim_if_disabled(wui_tk_rgb(255u, 255u, 255u), state_flags);
    } else {
        fill = held
            ? wui_tk_color_lighten(pal.surface_hover, 0.12f)
            : (hovered ? wui_tk_color_lighten(pal.surface_hover, 0.07f) : pal.surface_hover);
        fill = ui_dim_if_disabled(fill, state_flags);
        if (!disabled) {
            border = hovered ? wui_tk_color_lighten(pal.border_strong, 0.12f) : pal.border_strong;
            border_w = wui_tk_max_f(1.0f, ui_roundf(m.scale));
        }
        text_color = disabled ? pal.text_muted : pal.text_primary;
    }

    if (!disabled && (state_flags & WUI_TK_STATE_FOCUSED) != 0u) {
        border = pal.accent_hover;
        border_w = wui_tk_max_f(1.0f, ui_roundf(m.scale));
    }
    float rounding = ui_px(&m, 3.0f);
    wui_tk_status st = wui_tk_slice_add_rect(
        slice, rect, fill, rounding, border, border_w, WUI_TK_CORNER_ALL);
    if (st != WUI_TK_OK) {
        return st;
    }

    wui_tk_font_role role = primary ? WUI_TK_FONT_BOLD : WUI_TK_FONT_REGULAR;
    float font_px = ui_roundf(ui_px(&m, m.body_size));
    return wui_tk_paint_aligned_text(
        slice, &m, rect, parsed.display, role, font_px, text_color, true);
}

wui_tk_status wui_tk_paint_icon_button(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    wui_tk_str icon_utf8,
    uint32_t state_flags) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette pal = ui_effective_palette(palette);
    wui_tk_metrics m = ui_effective_metrics(metrics);

    bool hovered = (state_flags & WUI_TK_STATE_HOVERED) != 0u;
    bool held = (state_flags & WUI_TK_STATE_ACTIVE) != 0u;
    bool disabled = (state_flags & WUI_TK_STATE_DISABLED) != 0u;
    bool selected = (state_flags & WUI_TK_STATE_SELECTED) != 0u;
    bool solid_selected = (state_flags & WUI_TK_STATE_SOLID_SELECTED) != 0u;

    wui_tk_color fill = wui_tk_rgba(0u, 0u, 0u, 0u);
    if (selected && solid_selected) {
        fill = held ? pal.action_active : (hovered ? pal.action_hover : pal.action);
    } else if (selected) {
        fill = held ? wui_tk_color_lighten(pal.accent_soft, 0.14f)
            : (hovered ? wui_tk_color_lighten(pal.accent_soft, 0.07f) : pal.accent_soft);
    } else if (hovered || held) {
        fill = held ? wui_tk_color_lighten(pal.surface_hover, 0.06f) : pal.surface_hover;
    }
    fill = ui_dim_if_disabled(fill, state_flags);

    bool focused = !disabled && (state_flags & WUI_TK_STATE_FOCUSED) != 0u;
    wui_tk_color border = focused ? pal.accent_hover : wui_tk_rgba(0u, 0u, 0u, 0u);
    float border_w = focused ? wui_tk_max_f(1.0f, ui_roundf(m.scale)) : 0.0f;
    wui_tk_status st = wui_tk_slice_add_rect(
        slice, rect, fill, ui_px(&m, 3.0f), border, border_w, WUI_TK_CORNER_ALL);
    if (st != WUI_TK_OK) {
        return st;
    }

    wui_tk_color icon_color = disabled
        ? pal.text_muted
        : (selected ? (solid_selected ? wui_tk_rgb(255u, 255u, 255u) : pal.accent_hover) : pal.text_primary);
    float side = wui_tk_min_f(rect.width, rect.height);
    float exact_px = wui_tk_min_f(m.body_size * 1.2f, (side / m.scale) * 0.55f) * m.scale;
    float icon_px = ui_roundf(exact_px);
    if (fmodf(fabsf(ui_roundf(side) - icon_px), 2.0f) == 1.0f) {
        icon_px += (exact_px > icon_px) ? 1.0f : -1.0f;
    }
    if (icon_px < 1.0f) {
        icon_px = 1.0f;
    }

    return wui_tk_paint_aligned_text(
        slice, &m, rect, icon_utf8, WUI_TK_FONT_REGULAR, icon_px, icon_color, true);
}

wui_tk_status wui_tk_paint_checkbox(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    wui_tk_str label,
    uint32_t state_flags) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette pal = ui_effective_palette(palette);
    wui_tk_metrics m = ui_effective_metrics(metrics);
    wui_tk_parsed_label parsed = wui_tk_split_label(label);

    bool hovered = (state_flags & WUI_TK_STATE_HOVERED) != 0u;
    bool held = (state_flags & WUI_TK_STATE_ACTIVE) != 0u;
    bool focused = (state_flags & WUI_TK_STATE_FOCUSED) != 0u;
    bool checked = (state_flags & WUI_TK_STATE_CHECKED) != 0u;
    bool disabled = (state_flags & WUI_TK_STATE_DISABLED) != 0u;

    float box_side = wui_tk_min_f(rect.height, ui_roundf(ui_px(&m, 18.0f)));
    float box_top = rect.y + (rect.height - box_side) * 0.5f;
    wui_tk_rect2f box_rect = wui_tk_rect2f_make(rect.x, box_top, box_side, box_side);

    wui_tk_color fill = checked
        ? (held ? pal.action_active : (hovered ? pal.action_hover : pal.action))
        : (held ? wui_tk_color_lighten(pal.field, 0.12f)
                : (hovered ? wui_tk_color_lighten(pal.field, 0.05f) : pal.field));
    fill = ui_dim_if_disabled(fill, state_flags);
    wui_tk_color border = disabled
        ? wui_tk_rgba(0u, 0u, 0u, 0u)
        : (focused ? pal.accent_hover : (checked ? pal.accent : pal.border_strong));
    float border_w = disabled ? 0.0f : wui_tk_max_f(1.0f, ui_roundf(m.scale));

    wui_tk_status st = wui_tk_slice_add_rect(
        slice, box_rect, fill, ui_px(&m, 3.0f), border, border_w, WUI_TK_CORNER_ALL);
    if (st != WUI_TK_OK) {
        return st;
    }

    if (checked) {
        float icon_px = ui_roundf(ui_px(&m, m.small_size));
        wui_tk_color check_col = ui_dim_if_disabled(wui_tk_rgb(255u, 255u, 255u), state_flags);
        st = wui_tk_paint_aligned_text(
            slice, &m, box_rect, WUI_TK_LIT(WUI_TK_ICON_CHECK),
            WUI_TK_FONT_REGULAR, icon_px, check_col, true);
        if (st != WUI_TK_OK) {
            return st;
        }
    }

    if (!wui_tk_str_is_empty(parsed.display)) {
        float gap = ui_px(&m, 8.0f);
        wui_tk_rect2f label_frame = wui_tk_rect2f_make(
            box_rect.x + box_rect.width + gap,
            rect.y,
            wui_tk_max_f(0.0f, rect.width - box_side - gap),
            rect.height);
        wui_tk_color text_col = disabled ? pal.text_muted : pal.text_primary;
        float font_px = ui_roundf(ui_px(&m, m.body_size));
        st = wui_tk_paint_aligned_text(
            slice, &m, label_frame, parsed.display,
            WUI_TK_FONT_REGULAR, font_px, text_col, false);
    }
    return st;
}

wui_tk_status wui_tk_paint_input(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    wui_tk_str text,
    wui_tk_str placeholder,
    size_t cursor_byte,
    size_t sel_anchor_byte,
    float scroll_x,
    uint32_t state_flags) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette pal = ui_effective_palette(palette);
    wui_tk_metrics m = ui_effective_metrics(metrics);

    bool hovered = (state_flags & WUI_TK_STATE_HOVERED) != 0u;
    bool focused = (state_flags & WUI_TK_STATE_FOCUSED) != 0u;
    bool disabled = (state_flags & WUI_TK_STATE_DISABLED) != 0u;

    wui_tk_color fill = disabled
        ? wui_tk_color_with_alpha(pal.field, 0.5f)
        : ((hovered || focused) ? wui_tk_color_lighten(pal.field, 0.04f) : pal.field);
    wui_tk_color border = disabled
        ? wui_tk_rgba(0u, 0u, 0u, 0u)
        : (focused ? pal.accent : pal.border_strong);
    float border_w = disabled ? 0.0f : wui_tk_max_f(1.0f, ui_roundf(m.scale));

    wui_tk_status st = wui_tk_slice_add_rect(
        slice, rect, fill, ui_px(&m, 3.0f), border, border_w, WUI_TK_CORNER_ALL);
    if (st != WUI_TK_OK) {
        return st;
    }

    float pad_x = ui_roundf(ui_px(&m, 8.0f));
    float clip_w = wui_tk_max_f(1.0f, rect.width - pad_x * 2.0f);
    wui_tk_rect2f text_clip = wui_tk_rect2f_make(rect.x + pad_x, rect.y, clip_w, rect.height);
    st = wui_tk_slice_push_clip(slice, text_clip, true);
    if (st != WUI_TK_OK) {
        return st;
    }

    float font_px = ui_roundf(ui_px(&m, m.body_size));
    float cap_center = wui_tk_ui_cap_center(WUI_TK_FONT_REGULAR, font_px);
    float origin_x = text_clip.x - scroll_x;
    float line_top = (rect.y + rect.height * 0.5f) - cap_center;

    if (focused && !disabled && cursor_byte != sel_anchor_byte && !wui_tk_str_is_empty(text)) {
        size_t s0 = cursor_byte < sel_anchor_byte ? cursor_byte : sel_anchor_byte;
        size_t s1 = cursor_byte > sel_anchor_byte ? cursor_byte : sel_anchor_byte;
        if (s0 > text.len) s0 = text.len;
        if (s1 > text.len) s1 = text.len;
        float x0 = origin_x + wui_tk_ui_measure_text(
            WUI_TK_FONT_REGULAR, font_px, wui_tk_str_slice(text, 0u, s0), 0.0f).x;
        float x1 = origin_x + wui_tk_ui_measure_text(
            WUI_TK_FONT_REGULAR, font_px, wui_tk_str_slice(text, 0u, s1), 0.0f).x;
        if (x1 > x0) {
            wui_tk_rect2f sel_rect = wui_tk_rect2f_make(
                x0, rect.y + ui_px(&m, 3.0f), x1 - x0, wui_tk_max_f(1.0f, rect.height - ui_px(&m, 6.0f)));
            (void)wui_tk_slice_add_rect(
                slice, sel_rect, pal.accent_soft, 0.0f,
                wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
        }
    }

    if (wui_tk_str_is_empty(text)) {
        if (!wui_tk_str_is_empty(placeholder)) {
            (void)ui_emit_text_run_with_glyphs(
                slice, wui_tk_vec2f_make(origin_x, line_top),
                placeholder, WUI_TK_FONT_REGULAR, font_px, 0.0f, pal.text_muted);
        }
    } else {
        wui_tk_color tcol = disabled ? pal.text_muted : pal.text_primary;
        (void)ui_emit_text_run_with_glyphs(
            slice, wui_tk_vec2f_make(origin_x, line_top),
            text, WUI_TK_FONT_REGULAR, font_px, 0.0f, tcol);
    }

    if (focused && !disabled) {
        size_t clamped = cursor_byte <= text.len ? cursor_byte : text.len;
        float cx = origin_x + (clamped > 0u
            ? wui_tk_ui_measure_text(WUI_TK_FONT_REGULAR, font_px, wui_tk_str_slice(text, 0u, clamped), 0.0f).x
            : 0.0f);
        float caret_w = wui_tk_max_f(1.0f, ui_roundf(m.scale));
        float caret_top = rect.y + ui_px(&m, 4.0f);
        float caret_h = wui_tk_max_f(1.0f, rect.height - ui_px(&m, 8.0f));
        (void)wui_tk_slice_add_rect(
            slice, wui_tk_rect2f_make(cx, caret_top, caret_w, caret_h),
            pal.text_primary, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
    }

    return wui_tk_slice_pop_clip(slice);
}

wui_tk_status wui_tk_paint_tab(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    wui_tk_str label,
    uint32_t state_flags) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette pal = ui_effective_palette(palette);
    wui_tk_metrics m = ui_effective_metrics(metrics);
    wui_tk_parsed_label parsed = wui_tk_split_label(label);

    bool selected = (state_flags & WUI_TK_STATE_SELECTED) != 0u;
    bool hovered = (state_flags & WUI_TK_STATE_HOVERED) != 0u;
    bool disabled = (state_flags & WUI_TK_STATE_DISABLED) != 0u;

    bool held = (state_flags & WUI_TK_STATE_ACTIVE) != 0u;
    bool focused = !disabled && (state_flags & WUI_TK_STATE_FOCUSED) != 0u;
    wui_tk_color fill = selected
        ? wui_tk_color_with_alpha(pal.accent, held ? 0.46f : (hovered ? 0.34f : 0.24f))
        : (held ? wui_tk_color_lighten(pal.surface_hover, 0.10f)
                : (hovered ? pal.surface_hover : pal.surface_raised));
    fill = ui_dim_if_disabled(fill, state_flags);
    wui_tk_color border = focused ? pal.accent_hover : wui_tk_rgba(0u, 0u, 0u, 0u);
    float border_width = focused ? wui_tk_max_f(1.0f, ui_roundf(m.scale)) : 0.0f;
    uint8_t top_corners = WUI_TK_CORNER_TOP_LEFT | WUI_TK_CORNER_TOP_RIGHT;
    wui_tk_status st = wui_tk_slice_add_rect(
        slice, rect, fill, ui_px(&m, 3.0f), border, border_width, top_corners);
    if (st != WUI_TK_OK) {
        return st;
    }

    if (selected) {
        float bar_h = wui_tk_max_f(2.0f, ui_roundf(ui_px(&m, 2.0f)));
        wui_tk_rect2f bar = wui_tk_rect2f_make(rect.x, rect.y + rect.height - bar_h, rect.width, bar_h);
        st = wui_tk_slice_add_rect(
            slice, bar, pal.accent, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
        if (st != WUI_TK_OK) {
            return st;
        }
    }

    wui_tk_color text_col = disabled
        ? pal.text_muted
        : (selected ? pal.text_primary : pal.text_secondary);
    float font_px = ui_roundf(ui_px(&m, m.body_size));
    return wui_tk_paint_aligned_text(
        slice, &m, rect, parsed.display, WUI_TK_FONT_REGULAR, font_px, text_col, true);
}

wui_tk_status wui_tk_paint_menu_item(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    wui_tk_str label,
    wui_tk_str shortcut,
    uint32_t state_flags) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette pal = ui_effective_palette(palette);
    wui_tk_metrics m = ui_effective_metrics(metrics);
    wui_tk_parsed_label parsed = wui_tk_split_label(label);

    bool hovered = (state_flags & WUI_TK_STATE_HOVERED) != 0u;
    bool checked = (state_flags & WUI_TK_STATE_CHECKED) != 0u;
    bool disabled = (state_flags & WUI_TK_STATE_DISABLED) != 0u;

    bool held = !disabled && (state_flags & WUI_TK_STATE_ACTIVE) != 0u;
    bool focused = !disabled && (state_flags & WUI_TK_STATE_FOCUSED) != 0u;
    wui_tk_color clear = wui_tk_rgba(0u, 0u, 0u, 0u);
    wui_tk_color fill = held ? wui_tk_color_lighten(pal.surface_hover, 0.12f)
        : (!disabled && hovered ? pal.surface_hover : clear);
    wui_tk_color border = focused ? pal.accent_hover : clear;
    float border_width = focused ? wui_tk_max_f(1.0f, ui_roundf(m.scale)) : 0.0f;
    wui_tk_status st = wui_tk_slice_add_rect(
        slice, rect, fill, ui_px(&m, 4.0f), border, border_width, WUI_TK_CORNER_ALL);
    if (st != WUI_TK_OK) {
        return st;
    }

    float check_gutter = checked ? ui_px(&m, 22.0f) : ui_px(&m, 8.0f);
    if (checked) {
        wui_tk_rect2f check_frame = wui_tk_rect2f_make(rect.x, rect.y, check_gutter, rect.height);
        st = wui_tk_paint_aligned_text(
            slice, &m, check_frame, WUI_TK_LIT(WUI_TK_ICON_CHECK),
            WUI_TK_FONT_REGULAR, ui_roundf(ui_px(&m, m.small_size)), pal.accent, true);
        if (st != WUI_TK_OK) {
            return st;
        }
    }

    float font_px = ui_roundf(ui_px(&m, m.body_size));
    float right_pad = ui_px(&m, 8.0f);
    wui_tk_color text_col = disabled ? pal.text_muted : pal.text_primary;
    wui_tk_rect2f label_frame = wui_tk_rect2f_make(
        rect.x + check_gutter,
        rect.y,
        wui_tk_max_f(0.0f, rect.width - check_gutter - right_pad),
        rect.height);
    st = wui_tk_paint_aligned_text(
        slice, &m, label_frame, parsed.display, WUI_TK_FONT_REGULAR, font_px, text_col, false);
    if (st != WUI_TK_OK) {
        return st;
    }

    if (!wui_tk_str_is_empty(shortcut)) {
        wui_tk_vec2f sc_sz = wui_tk_ui_measure_text(WUI_TK_FONT_REGULAR, font_px, shortcut, 0.0f);
        wui_tk_rect2f sc_frame = wui_tk_rect2f_make(
            rect.x + rect.width - right_pad - sc_sz.x,
            rect.y,
            sc_sz.x,
            rect.height);
        st = wui_tk_paint_aligned_text(
            slice, &m, sc_frame, shortcut, WUI_TK_FONT_REGULAR, font_px, pal.text_muted, false);
    }
    return st;
}

wui_tk_status wui_tk_paint_zoom_scrollbar(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    float draw_x0,
    float draw_x1,
    int32_t active_part) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (rect.width <= 4.0f || rect.height <= 4.0f) {
        return WUI_TK_OK;
    }
    wui_tk_palette pal = ui_effective_palette(palette);
    wui_tk_metrics m = ui_effective_metrics(metrics);

    wui_tk_status st = wui_tk_slice_add_rect(
        slice, rect, pal.background, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
    if (st != WUI_TK_OK) {
        return st;
    }

    /* Top border divider line. */
    st = wui_tk_slice_add_rect(
        slice, wui_tk_rect2f_make(rect.x, rect.y, rect.width, 1.0f),
        pal.border, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
    if (st != WUI_TK_OK) {
        return st;
    }

    float radius = wui_tk_clamp_f(rect.height * 0.34f, ui_px(&m, 3.5f), ui_px(&m, 5.5f));
    float mid_y = rect.y + rect.height * 0.5f;
    float bar_half_h = wui_tk_max_f(ui_px(&m, 2.0f), radius * 0.58f);
    wui_tk_color bar_col = (active_part == 3) ? pal.text_muted : pal.surface_hover;

    st = wui_tk_slice_add_rect(
        slice,
        wui_tk_rect2f_make(draw_x0, mid_y - bar_half_h, wui_tk_max_f(1.0f, draw_x1 - draw_x0), bar_half_h * 2.0f),
        bar_col, bar_half_h, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    if (st != WUI_TK_OK) {
        return st;
    }

    float stroke_w = ui_px(&m, 1.5f);
    for (int h = 0; h < 2; h++) {
        float hx = (h == 0) ? draw_x0 : draw_x1;
        bool hot = (active_part == h + 1);
        wui_tk_color ring_col = hot ? pal.accent_hover : pal.text_secondary;
        wui_tk_rect2f handle_rect = wui_tk_rect2f_make(
            hx - radius, mid_y - radius, radius * 2.0f, radius * 2.0f);
        st = wui_tk_slice_add_rect(
            slice, handle_rect, pal.background, radius, ring_col, stroke_w, WUI_TK_CORNER_ALL);
        if (st != WUI_TK_OK) {
            return st;
        }
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_paint_scrub_box(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    wui_tk_str display_text,
    char axis_letter,
    uint32_t state_flags) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette pal = ui_effective_palette(palette);
    wui_tk_metrics m = ui_effective_metrics(metrics);

    bool hovered = (state_flags & WUI_TK_STATE_HOVERED) != 0u;
    bool active = (state_flags & WUI_TK_STATE_ACTIVE) != 0u;
    bool disabled = (state_flags & WUI_TK_STATE_DISABLED) != 0u;

    wui_tk_color fill = disabled
        ? wui_tk_color_with_alpha(pal.field, 0.5f)
        : (active ? wui_tk_color_lighten(pal.field, 0.08f)
                  : (hovered ? wui_tk_color_lighten(pal.field, 0.04f) : pal.field));
    wui_tk_color border = disabled
        ? wui_tk_rgba(0u, 0u, 0u, 0u)
        : (active ? pal.accent : pal.border_strong);
    float border_w = disabled ? 0.0f : wui_tk_max_f(1.0f, ui_roundf(m.scale));

    wui_tk_status st = wui_tk_slice_add_rect(
        slice, rect, fill, ui_px(&m, 3.0f), border, border_w, WUI_TK_CORNER_ALL);
    if (st != WUI_TK_OK) {
        return st;
    }

    float font_px = ui_roundf(ui_px(&m, m.body_size));
    wui_tk_color text_col = disabled ? pal.text_muted : (active ? pal.accent_hover : pal.text_primary);
    st = wui_tk_paint_aligned_text(
        slice, &m, rect, display_text, WUI_TK_FONT_REGULAR, font_px, text_col, true);
    if (st != WUI_TK_OK) {
        return st;
    }

    if (axis_letter != '\0') {
        char buf[2];
        buf[0] = axis_letter;
        buf[1] = '\0';
        wui_tk_str axis_str = wui_tk_str_from(buf, 1u);
        float letter_w = wui_tk_ui_measure_text(WUI_TK_FONT_REGULAR, font_px, axis_str, 0.0f).x;
        if (rect.width * 0.5f >= letter_w * 3.0f) {
            float pad = ui_px(&m, 5.0f);
            wui_tk_rect2f axis_frame = wui_tk_rect2f_make(
                rect.x + pad, rect.y, wui_tk_max_f(0.0f, rect.width - pad), rect.height);
            st = wui_tk_paint_aligned_text(
                slice, &m, axis_frame, axis_str, WUI_TK_FONT_REGULAR, font_px, pal.text_muted, false);
            if (st != WUI_TK_OK) {
                return st;
            }
        }
    }

    if (hovered && !active && !disabled) {
        float inset = ui_px(&m, 6.0f);
        float line_w = wui_tk_max_f(0.0f, rect.width - inset * 2.0f);
        if (line_w > 1.0f) {
            st = wui_tk_slice_add_rect(
                slice,
                wui_tk_rect2f_make(rect.x + inset, rect.y + rect.height - ui_px(&m, 2.0f), line_w, ui_px(&m, 1.0f)),
                wui_tk_color_with_alpha(pal.accent_hover, 0.65f),
                0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
        }
    }
    return st;
}

wui_tk_status wui_tk_paint_tree_row(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    wui_tk_str label,
    wui_tk_str folder_icon_utf8,
    uint32_t state_flags) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette pal = ui_effective_palette(palette);
    wui_tk_metrics m = ui_effective_metrics(metrics);
    wui_tk_parsed_label parsed = wui_tk_split_label(label);

    bool hovered = (state_flags & WUI_TK_STATE_HOVERED) != 0u;
    bool open = (state_flags & WUI_TK_STATE_OPEN) != 0u;
    bool disabled = (state_flags & WUI_TK_STATE_DISABLED) != 0u;

    wui_tk_color fill = (!disabled && hovered) ? pal.surface_hover : wui_tk_rgba(0u, 0u, 0u, 0u);
    wui_tk_status st = wui_tk_slice_add_rect(
        slice, rect, fill, ui_px(&m, 3.0f), wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    if (st != WUI_TK_OK) {
        return st;
    }

    float mid_y = rect.y + rect.height * 0.5f;
    st = wui_tk_slice_add_chevron(
        slice,
        wui_tk_vec2f_make(rect.x + ui_px(&m, 8.0f), mid_y),
        ui_px(&m, 8.0f),
        open ? 90.0f : 0.0f,
        pal.text_muted,
        ui_px(&m, 1.5f));
    if (st != WUI_TK_OK) {
        return st;
    }

    float font_px = ui_roundf(ui_px(&m, m.body_size));
    wui_tk_str icon = !wui_tk_str_is_empty(folder_icon_utf8)
        ? folder_icon_utf8
        : (open ? WUI_TK_LIT(WUI_TK_ICON_FOLDER_OPEN) : WUI_TK_LIT(WUI_TK_ICON_FOLDER));
    float icon_x = rect.x + ui_px(&m, 16.0f);
    float icon_w = ui_px(&m, 16.0f);
    st = wui_tk_paint_aligned_text(
        slice, &m,
        wui_tk_rect2f_make(icon_x, rect.y, icon_w, rect.height),
        icon, WUI_TK_FONT_REGULAR, font_px, pal.text_secondary, true);
    if (st != WUI_TK_OK) {
        return st;
    }

    float text_off = ui_px(&m, 36.0f);
    wui_tk_rect2f label_frame = wui_tk_rect2f_make(
        rect.x + text_off, rect.y, wui_tk_max_f(0.0f, rect.width - text_off), rect.height);
    wui_tk_color text_col = disabled ? pal.text_muted : pal.text_primary;
    return wui_tk_paint_aligned_text(
        slice, &m, label_frame, parsed.display, WUI_TK_FONT_REGULAR, font_px, text_col, false);
}

wui_tk_status wui_tk_paint_tooltip(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    wui_tk_str text) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_palette pal = ui_effective_palette(palette);
    wui_tk_metrics m = ui_effective_metrics(metrics);

    float rounding = ui_px(&m, 4.0f);
    wui_tk_status st = wui_tk_slice_add_shadow(
        slice, rect, rounding, ui_px(&m, 10.0f), wui_tk_rgba(0u, 0u, 0u, 110u));
    if (st != WUI_TK_OK) {
        return st;
    }
    st = wui_tk_slice_add_rect(
        slice, rect, pal.surface_raised, rounding, pal.border, wui_tk_max_f(1.0f, ui_roundf(m.scale)),
        WUI_TK_CORNER_ALL);
    if (st != WUI_TK_OK) {
        return st;
    }

    if (wui_tk_str_is_empty(text)) {
        return WUI_TK_OK;
    }

    float pad_x = ui_px(&m, 8.0f);
    float pad_y = ui_px(&m, 5.0f);
    float font_px = ui_roundf(ui_px(&m, m.small_size));
    /* Add a 0.5 px tolerance so float rounding in rect.width never triggers an
     * extra wrap on a tooltip sized directly from wui_tk_ui_measure_text(). */
    float wrap_w = wui_tk_max_f(1.0f, rect.width - pad_x * 2.0f + 0.5f);
    return ui_emit_text_run_with_glyphs(
        slice, wui_tk_vec2f_make(rect.x + pad_x, rect.y + pad_y),
        text, WUI_TK_FONT_REGULAR, font_px, wrap_w, pal.text_primary);
}
