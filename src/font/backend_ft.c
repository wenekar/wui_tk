/* FreeType, HarfBuzz, and optional Fontconfig backend for wui_tk font module. */

#include "font/internal.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_MODULE_H
#include FT_OUTLINE_H
#include FT_SYNTHESIS_H
#include FT_TRUETYPE_TABLES_H

#include <hb.h>
#include <hb-ft.h>

#if defined(__has_include)
#  if __has_include(<fontconfig/fontconfig.h>) && !defined(_WIN32) && !defined(__APPLE__)
#    define WUI_TK_HAVE_FONTCONFIG 1
#    include <fontconfig/fontconfig.h>
#    include <pthread.h>
#  endif
#endif

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct wui_tk_ft_state {
    FT_Library ft_lib;
    hb_buffer_t *hb_buf;
#ifdef WUI_TK_HAVE_FONTCONFIG
    FcConfig *fc_cfg;
    bool fc_tried;
    bool fc_pinned;
#endif
} wui_tk_ft_state;

#ifdef WUI_TK_HAVE_FONTCONFIG
static pthread_mutex_t g_wui_tk_fc_mu = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_wui_tk_fc_refs = 0u;

static FcConfig *ft_fc_acquire(void) {
    pthread_mutex_lock(&g_wui_tk_fc_mu);
    if (!FcInit()) {
        pthread_mutex_unlock(&g_wui_tk_fc_mu);
        return NULL;
    }
    FcConfig *cfg = FcInitLoadConfigAndFonts();
    if (cfg) {
        g_wui_tk_fc_refs++;
    } else if (g_wui_tk_fc_refs == 0u) {
        FcFini();
    }
    pthread_mutex_unlock(&g_wui_tk_fc_mu);
    return cfg;
}

static void ft_fc_release(FcConfig *cfg) {
    pthread_mutex_lock(&g_wui_tk_fc_mu);
    if (cfg) {
        FcConfigDestroy(cfg);
    }
    if (g_wui_tk_fc_refs > 0u) {
        g_wui_tk_fc_refs--;
        if (g_wui_tk_fc_refs == 0u) {
            FcFini();
        }
    }
    pthread_mutex_unlock(&g_wui_tk_fc_mu);
}
#endif

typedef struct wui_tk_ft_face {
    FT_Face ft_face;
    hb_blob_t *hb_blob;
    hb_face_t *hb_face;
    hb_font_t *hb_font;
    int32_t ref_size_px;
    bool is_scalable;
} wui_tk_ft_face;

static uint16_t read_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static int16_t read_s16(const uint8_t *p) {
    return (int16_t)read_be16(p);
}

static bool ft_load_sfnt_table(FT_Face face, uint32_t tag, uint8_t *buf, size_t buf_cap, size_t *out_len) {
    FT_ULong len = 0u;
    if (FT_Load_Sfnt_Table(face, (FT_ULong)tag, 0, NULL, &len) != 0 || len == 0u) {
        if (out_len) {
            *out_len = 0u;
        }
        return false;
    }
    size_t copy_len = (size_t)len < buf_cap ? (size_t)len : buf_cap;
    FT_ULong ft_len = (FT_ULong)copy_len;
    if (FT_Load_Sfnt_Table(face, (FT_ULong)tag, 0, buf, &ft_len) != 0) {
        if (out_len) {
            *out_len = 0u;
        }
        return false;
    }
    if (out_len) {
        *out_len = copy_len;
    }
    return true;
}

static void ft_read_table_metrics(FT_Face ft_face, wui_tk_font_source *meta) {
    uint8_t head_buf[64];
    size_t head_len = 0u;
    ft_load_sfnt_table(ft_face, FT_MAKE_TAG('h', 'e', 'a', 'd'), head_buf, sizeof(head_buf), &head_len);

    int32_t upem = head_len >= 20u ? (int32_t)read_be16(head_buf + 18u) : (int32_t)ft_face->units_per_EM;
    if (upem < 16 || upem > 16384) {
        upem = 1000;
    }
    uint16_t mac_style = head_len >= 46u ? read_be16(head_buf + 44u) : 0u;

    uint8_t hhea_buf[16];
    size_t hhea_len = 0u;
    ft_load_sfnt_table(ft_face, FT_MAKE_TAG('h', 'h', 'e', 'a'), hhea_buf, sizeof(hhea_buf), &hhea_len);
    bool has_hhea = hhea_len >= 8u;
    int32_t hhea_asc = has_hhea ? (int32_t)read_s16(hhea_buf + 4u) : 0;
    int32_t hhea_desc = has_hhea ? (int32_t)read_s16(hhea_buf + 6u) : 0;

    uint8_t os2_buf[96];
    size_t os2_len = 0u;
    ft_load_sfnt_table(ft_face, FT_MAKE_TAG('O', 'S', '/', '2'), os2_buf, sizeof(os2_buf), &os2_len);
    bool has_os2 = os2_len >= 64u;
    uint16_t fs_selection = has_os2 ? read_be16(os2_buf + 62u) : 0u;
    bool has_typo = os2_len >= 72u;
    int32_t typo_asc = has_typo ? (int32_t)read_s16(os2_buf + 68u) : 0;
    int32_t typo_desc = has_typo ? (int32_t)read_s16(os2_buf + 70u) : 0;

    meta->units_per_em = upem;
    if (has_hhea && (hhea_asc - hhea_desc) > 0) {
        meta->hhea_ascender = hhea_asc;
        meta->hhea_descender = hhea_desc;
    } else if (has_typo && (typo_asc - typo_desc) > 0) {
        meta->hhea_ascender = typo_asc;
        meta->hhea_descender = typo_desc;
    } else if (ft_face->ascender - ft_face->descender > 0) {
        meta->hhea_ascender = (int32_t)ft_face->ascender;
        meta->hhea_descender = (int32_t)ft_face->descender;
    } else {
        meta->hhea_ascender = (upem * 4) / 5;
        meta->hhea_descender = meta->hhea_ascender - upem;
    }

    bool bold = has_os2 ? ((fs_selection & (1u << 5)) != 0u) : ((mac_style & 1u) != 0u);
    meta->is_italic = has_os2 ? ((fs_selection & 1u) != 0u) : ((mac_style & 2u) != 0u);
    meta->weight = bold ? 700u : 400u;
    if (os2_len >= 6u) {
        uint16_t weight_class = read_be16(os2_buf + 4u);
        if (weight_class >= 1u && weight_class <= 1000u) {
            meta->weight = weight_class;
        }
    }

    float cap_units = 0.0f;
    FT_UInt cap_gid = FT_Get_Char_Index(ft_face, (FT_ULong)'H');
    if (cap_gid != 0u && FT_IS_SCALABLE(ft_face)) {
        if (FT_Load_Glyph(ft_face, cap_gid, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) == 0 &&
            ft_face->glyph->format == FT_GLYPH_FORMAT_OUTLINE &&
            ft_face->glyph->outline.n_points > 0) {
            FT_Pos top_y = 0;
            const FT_Outline *ol = &ft_face->glyph->outline;
            for (int i = 0; i < ol->n_points; i++) {
                if (ol->points[i].y > top_y) {
                    top_y = ol->points[i].y;
                }
            }
            if (top_y > 0) {
                cap_units = ((float)top_y / 64.0f) * (float)upem / (float)WUI_TK_FONT_REF_SIZE_PX;
            }
        }
    }
    if (!(cap_units > 0.0f) && os2_len >= 90u) {
        int16_t s_cap = read_s16(os2_buf + 88u);
        if (s_cap > 0) {
            cap_units = (float)s_cap;
        }
    }
    if (!(cap_units > 0.0f)) {
        cap_units = (float)meta->hhea_ascender * 0.72f;
    }
    meta->cap_height_units = cap_units;
}

static bool ft_be_init(wui_tk_font_system *sys) {
    wui_tk_ft_state *st = (wui_tk_ft_state *)calloc(1u, sizeof(*st));
    if (!st) {
        return false;
    }
    if (FT_Init_FreeType(&st->ft_lib) != 0) {
        free(st);
        return false;
    }
    FT_Bool no_darken = 0;
    FT_Property_Set(st->ft_lib, "cff", "no-stem-darkening", &no_darken);
    FT_Property_Set(st->ft_lib, "autofit", "no-stem-darkening", &no_darken);

    st->hb_buf = hb_buffer_create();
    if (!st->hb_buf) {
        FT_Done_FreeType(st->ft_lib);
        free(st);
        return false;
    }
    sys->backend_state = st;
    return true;
}

static void ft_be_destroy(wui_tk_font_system *sys) {
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    if (!st) {
        return;
    }
    if (st->hb_buf) {
        hb_buffer_destroy(st->hb_buf);
    }
#ifdef WUI_TK_HAVE_FONTCONFIG
    if (st->fc_pinned) {
        ft_fc_release(st->fc_cfg);
        st->fc_cfg = NULL;
        st->fc_pinned = false;
    }
#endif
    if (st->ft_lib) {
        FT_Done_FreeType(st->ft_lib);
    }
    free(st);
    sys->backend_state = NULL;
}

static void *ft_be_open_memory_face(wui_tk_font_system *sys, const uint8_t *bytes, size_t len,
                                    uint32_t face_index, wui_tk_font_source *out_meta) {
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    if (!st || !st->ft_lib || !bytes || len == 0u || len > (size_t)LONG_MAX || len > (size_t)UINT_MAX) {
        return NULL;
    }

    FT_Face ft_face = NULL;
    if (FT_New_Memory_Face(st->ft_lib, (const FT_Byte *)bytes, (FT_Long)len, (FT_Long)face_index, &ft_face) != 0) {
        return NULL;
    }

    bool scalable = FT_IS_SCALABLE(ft_face) != 0;
    if (scalable) {
        if (FT_Set_Pixel_Sizes(ft_face, 0u, (FT_UInt)WUI_TK_FONT_REF_SIZE_PX) != 0) {
            FT_Done_Face(ft_face);
            return NULL;
        }
    } else if (ft_face->num_fixed_sizes > 0) {
        FT_Select_Size(ft_face, 0);
    } else {
        FT_Done_Face(ft_face);
        return NULL;
    }

    hb_blob_t *blob = hb_blob_create((const char *)bytes, (unsigned int)len, HB_MEMORY_MODE_READONLY, NULL, NULL);
    hb_face_t *hb_face = blob ? hb_face_create(blob, (unsigned int)face_index) : NULL;
    hb_font_t *hb_font = hb_face ? hb_font_create(hb_face) : NULL;
    if (!blob || !hb_face || !hb_font) {
        if (hb_font) hb_font_destroy(hb_font);
        if (hb_face) hb_face_destroy(hb_face);
        if (blob) hb_blob_destroy(blob);
        FT_Done_Face(ft_face);
        return NULL;
    }

    hb_font_set_scale(hb_font, WUI_TK_FONT_REF_SIZE_PX * 64, WUI_TK_FONT_REF_SIZE_PX * 64);

    if (out_meta) {
        ft_read_table_metrics(ft_face, out_meta);
    }

    wui_tk_ft_face *bf = (wui_tk_ft_face *)calloc(1u, sizeof(*bf));
    if (!bf) {
        hb_font_destroy(hb_font);
        hb_face_destroy(hb_face);
        hb_blob_destroy(blob);
        FT_Done_Face(ft_face);
        return NULL;
    }
    bf->ft_face = ft_face;
    bf->hb_blob = blob;
    bf->hb_face = hb_face;
    bf->hb_font = hb_font;
    bf->ref_size_px = WUI_TK_FONT_REF_SIZE_PX;
    bf->is_scalable = scalable;
    return bf;
}

static void ft_be_close_face(wui_tk_font_system *sys, void *be_face) {
    (void)sys;
    wui_tk_ft_face *bf = (wui_tk_ft_face *)be_face;
    if (!bf) {
        return;
    }
    if (bf->hb_font) hb_font_destroy(bf->hb_font);
    if (bf->hb_face) hb_face_destroy(bf->hb_face);
    if (bf->hb_blob) hb_blob_destroy(bf->hb_blob);
    if (bf->ft_face) FT_Done_Face(bf->ft_face);
    free(bf);
}

static uint32_t ft_be_nominal_glyph(void *be_face, uint32_t cp) {
    wui_tk_ft_face *bf = (wui_tk_ft_face *)be_face;
    if (!bf || !bf->ft_face) {
        return 0u;
    }
    return (uint32_t)FT_Get_Char_Index(bf->ft_face, (FT_ULong)cp);
}

static bool ft_be_shape_run(wui_tk_font_system *sys, void *be_face, const uint32_t *cps,
                            uint32_t count, uint32_t style_flags, bool grid_mode,
                            wui_tk_be_shaped_glyph *out_glyphs, uint32_t out_cap,
                            uint32_t *out_count) {
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    wui_tk_ft_face *bf = (wui_tk_ft_face *)be_face;
    if (out_count) {
        *out_count = 0u;
    }
    if (!st || !st->hb_buf || !bf || !bf->hb_font || !cps || count == 0u) {
        return false;
    }

    hb_buffer_clear_contents(st->hb_buf);
    hb_buffer_set_cluster_level(st->hb_buf, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    hb_buffer_add_utf32(st->hb_buf, cps, (int)count, 0u, (int)count);
    hb_buffer_guess_segment_properties(st->hb_buf);
    if (hb_buffer_get_direction(st->hb_buf) == HB_DIRECTION_INVALID) {
        hb_buffer_set_direction(st->hb_buf, HB_DIRECTION_LTR);
    }
    hb_buffer_set_flags(st->hb_buf, HB_BUFFER_FLAG_REMOVE_DEFAULT_IGNORABLES);

    /* Suppress OpenType ligatures inside long runs of '=' in terminal/code grid mode. */
    hb_feature_t stack_feats[40];
    hb_feature_t *feats = stack_feats;
    unsigned int feat_count = 0u;
    (void)style_flags;
    if (grid_mode) {
        static const hb_tag_t tags[5] = {
            HB_TAG('c', 'a', 'l', 't'),
            HB_TAG('l', 'i', 'g', 'a'),
            HB_TAG('c', 'l', 'i', 'g'),
            HB_TAG('d', 'l', 'i', 'g'),
            HB_TAG('c', 'c', 'm', 'p')
        };
        for (uint32_t i = 0u; i < count && feat_count + 5u <= 40u;) {
            if (cps[i] != (uint32_t)'=') {
                i++;
                continue;
            }
            uint32_t start = i;
            while (i < count && cps[i] == (uint32_t)'=') {
                i++;
            }
            if (i - start >= 4u) {
                for (unsigned int k = 0u; k < 5u; k++) {
                    feats[feat_count].tag = tags[k];
                    feats[feat_count].value = 0u;
                    feats[feat_count].start = start;
                    feats[feat_count].end = i;
                    feat_count++;
                }
            }
        }
    }

    hb_shape(bf->hb_font, st->hb_buf, feat_count > 0u ? feats : NULL, feat_count);

    unsigned int glyph_count = 0u;
    const hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(st->hb_buf, &glyph_count);
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(st->hb_buf, &glyph_count);
    if (out_count) {
        *out_count = (uint32_t)glyph_count;
    }

    uint32_t to_copy = (uint32_t)glyph_count;
    if (to_copy > out_cap) {
        to_copy = out_cap;
    }
    for (uint32_t i = 0u; i < to_copy; i++) {
        out_glyphs[i].glyph_index = infos[i].codepoint;
        out_glyphs[i].cluster = infos[i].cluster;
        out_glyphs[i].x_advance_26 = (int32_t)pos[i].x_advance;
        out_glyphs[i].x_offset_26 = (int32_t)pos[i].x_offset;
        out_glyphs[i].y_offset_26 = (int32_t)pos[i].y_offset;
    }
    return true;
}

static uint8_t ft_bitmap_alpha(const FT_Bitmap *bm, const uint8_t *row, uint32_t c) {
    switch (bm->pixel_mode) {
    case FT_PIXEL_MODE_GRAY:
        return (bm->num_grays == 256 || bm->num_grays <= 1)
            ? row[c]
            : (uint8_t)(((unsigned int)row[c] * 255u) / (unsigned int)(bm->num_grays - 1));
    case FT_PIXEL_MODE_MONO:
        return (row[c >> 3] & (0x80u >> (c & 7u))) ? 255u : 0u;
    case FT_PIXEL_MODE_GRAY2:
        return (uint8_t)(((row[c >> 2] >> (6u - 2u * (c & 3u))) & 3u) * 85u);
    case FT_PIXEL_MODE_GRAY4:
        return (uint8_t)(((row[c >> 1] >> ((c & 1u) ? 0u : 4u)) & 15u) * 17u);
    default:
        return 0u;
    }
}

static void ft_copy_bitmap(const FT_Bitmap *bm, int32_t left, int32_t top,
                           float advance_x_px, wui_tk_raster_bitmap *out_bm) {
    uint32_t w = (uint32_t)bm->width;
    uint32_t h = (uint32_t)bm->rows;
    bool color = bm->pixel_mode == FT_PIXEL_MODE_BGRA;
    if (bm->pixel_mode == FT_PIXEL_MODE_LCD) {
        w /= 3u;
    } else if (bm->pixel_mode == FT_PIXEL_MODE_LCD_V) {
        h /= 3u;
    }

    out_bm->left = left;
    out_bm->top = top;
    out_bm->advance_x_px = advance_x_px;
    if (!wui_tk_raster_bitmap_alloc(out_bm, w, h, color)) {
        out_bm->width = 0u;
        out_bm->height = 0u;
        return;
    }
    if (w == 0u || h == 0u || !bm->buffer) {
        return;
    }

    for (uint32_t r = 0u; r < h; r++) {
        uint32_t src_r = (bm->pixel_mode == FT_PIXEL_MODE_LCD_V) ? (r * 3u + 1u) : r;
        int pitch = bm->pitch;
        size_t apitch = (size_t)(pitch < 0 ? -(int64_t)pitch : pitch);
        uint32_t row_idx = pitch >= 0 ? src_r : ((uint32_t)bm->rows - 1u - src_r);
        const uint8_t *src = bm->buffer + (size_t)row_idx * apitch;
        uint8_t *dst_a = out_bm->alpha + (size_t)r * (size_t)w;

        if (color) {
            uint8_t *dst_rgba = out_bm->rgba8 + (size_t)r * (size_t)w * 4u;
            for (uint32_t c = 0u; c < w; c++) {
                uint8_t b = src[c * 4u + 0u];
                uint8_t g = src[c * 4u + 1u];
                uint8_t red = src[c * 4u + 2u];
                uint8_t a = src[c * 4u + 3u];
                if (a > 0u && a < 255u) {
                    uint32_t r_s = ((uint32_t)red * 255u) / a;
                    uint32_t g_s = ((uint32_t)g * 255u) / a;
                    uint32_t b_s = ((uint32_t)b * 255u) / a;
                    red = (uint8_t)(r_s > 255u ? 255u : r_s);
                    g = (uint8_t)(g_s > 255u ? 255u : g_s);
                    b = (uint8_t)(b_s > 255u ? 255u : b_s);
                }
                dst_rgba[c * 4u + 0u] = red;
                dst_rgba[c * 4u + 1u] = g;
                dst_rgba[c * 4u + 2u] = b;
                dst_rgba[c * 4u + 3u] = a;
                dst_a[c] = a;
            }
        } else if (bm->pixel_mode == FT_PIXEL_MODE_LCD) {
            for (uint32_t c = 0u; c < w; c++) {
                const uint8_t *p = src + (size_t)c * 3u;
                dst_a[c] = (uint8_t)(((unsigned int)p[0] * 77u + (unsigned int)p[1] * 150u + (unsigned int)p[2] * 29u) >> 8);
            }
        } else {
            for (uint32_t c = 0u; c < w; c++) {
                dst_a[c] = ft_bitmap_alpha(bm, src, c);
            }
        }
    }
}

static bool ft_be_rasterize_glyph(wui_tk_font_system *sys, void *be_face, uint32_t glyph_index,
                                  float scale_x, float scale_y, uint8_t phase,
                                  uint32_t style_flags, wui_tk_raster_bitmap *out_bm) {
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    wui_tk_ft_face *bf = (wui_tk_ft_face *)be_face;
    if (!st || !st->ft_lib || !bf || !bf->ft_face || glyph_index == 0u || !out_bm) {
        return false;
    }
    if (!(scale_x > 0.0f) || !(scale_y > 0.0f)) {
        return false;
    }

    FT_Face ft_face = bf->ft_face;
    FT_Pos hb_adv_26 = (FT_Pos)hb_font_get_glyph_h_advance(bf->hb_font, glyph_index);
    float adv_px = ((float)hb_adv_26 / 64.0f) * scale_x;

    FT_Render_Mode render_mode = (sys->aa_mode == WUI_TK_FONT_AA_MONO) ? FT_RENDER_MODE_MONO : FT_RENDER_MODE_NORMAL;

    if (bf->is_scalable) {
        FT_Int32 load_flags = FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP;
        if (FT_Load_Glyph(ft_face, glyph_index, load_flags) == 0 &&
            ft_face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
            if (ft_face->glyph->outline.n_points == 0) {
                wui_tk_raster_bitmap_alloc(out_bm, 0u, 0u, false);
                out_bm->left = 0;
                out_bm->top = 0;
                out_bm->advance_x_px = adv_px;
                return true;
            }
            if ((style_flags & WUI_TK_GRID_BOLD) != 0u) {
                FT_GlyphSlot_Embolden(ft_face->glyph);
            }
            if ((style_flags & WUI_TK_GRID_ITALIC) != 0u) {
                FT_GlyphSlot_Oblique(ft_face->glyph);
            }

            FT_Glyph glyph = NULL;
            if (FT_Get_Glyph(ft_face->glyph, &glyph) != 0 || !glyph) {
                return false;
            }
            FT_Outline *ol = &((FT_OutlineGlyph)glyph)->outline;
            FT_Matrix matrix;
            matrix.xx = (FT_Fixed)lround((double)scale_x * 65536.0);
            matrix.xy = 0;
            matrix.yx = 0;
            matrix.yy = (FT_Fixed)lround((double)scale_y * 65536.0);
            FT_Outline_Transform(ol, &matrix);

            FT_Pos shift_x = (FT_Pos)((uint32_t)(phase & 3u) * 16u);
            if (shift_x != 0) {
                FT_Outline_Translate(ol, shift_x, 0);
            }

            if (FT_Glyph_To_Bitmap(&glyph, render_mode, NULL, 1) != 0) {
                FT_Done_Glyph(glyph);
                return false;
            }
            const FT_BitmapGlyph bg = (FT_BitmapGlyph)glyph;
            ft_copy_bitmap(&bg->bitmap, (int32_t)bg->left, (int32_t)bg->top, adv_px, out_bm);
            FT_Done_Glyph(glyph);
            return true;
        }
    }

    /* Color / bitmap glyph fallback (e.g. CBDT/sbix emoji). */
    FT_Vector zero_vec = { 0, 0 };
    FT_Set_Transform(ft_face, NULL, &zero_vec);
    if (FT_Load_Glyph(ft_face, glyph_index, FT_LOAD_COLOR | FT_LOAD_RENDER) != 0) {
        return false;
    }
    ft_copy_bitmap(&ft_face->glyph->bitmap,
                   (int32_t)ft_face->glyph->bitmap_left,
                   (int32_t)ft_face->glyph->bitmap_top,
                   adv_px > 0.0f ? adv_px : ((float)ft_face->glyph->advance.x / 64.0f),
                   out_bm);
    return true;
}

static bool ft_read_file_bytes(const char *path, uint8_t **out_bytes, size_t *out_len) {
    *out_bytes = NULL;
    *out_len = 0u;
    if (!path || path[0] == '\0') {
        return false;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long sz = ftell(fp);
    if (sz <= 0 || (uint64_t)sz > (uint64_t)(256u * 1024u * 1024u)) {
        fclose(fp);
        return false;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(fp);
        return false;
    }
    size_t got = fread(buf, 1u, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) {
        free(buf);
        return false;
    }
    *out_bytes = buf;
    *out_len = got;
    return true;
}

static bool ft_be_find_system_font(wui_tk_font_system *sys, uint32_t cp, uint32_t weight,
                                   bool italic, uint8_t **out_bytes, size_t *out_len,
                                   uint32_t *out_face_index) {
    *out_bytes = NULL;
    *out_len = 0u;
    *out_face_index = 0u;
#ifdef WUI_TK_HAVE_FONTCONFIG
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    if (!st) {
        return false;
    }
    if (!st->fc_cfg && !st->fc_tried) {
        st->fc_tried = true;
        st->fc_cfg = ft_fc_acquire();
        st->fc_pinned = (st->fc_cfg != NULL);
    }
    if (!st->fc_cfg) {
        return false;
    }
    pthread_mutex_lock(&g_wui_tk_fc_mu);

    FcPattern *pat = FcPatternCreate();
    FcCharSet *cs = FcCharSetCreate();
    if (!pat || !cs) {
        if (cs) FcCharSetDestroy(cs);
        if (pat) FcPatternDestroy(pat);
        pthread_mutex_unlock(&g_wui_tk_fc_mu);
        return false;
    }
    FcCharSetAddChar(cs, (FcChar32)cp);
    FcPatternAddCharSet(pat, FC_CHARSET, cs);
    FcPatternAddInteger(pat, FC_WEIGHT, weight >= 600u ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
    FcPatternAddInteger(pat, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    FcConfigSubstitute(st->fc_cfg, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);

    FcResult res = FcResultNoMatch;
    FcPattern *match = FcFontMatch(st->fc_cfg, pat, &res);
    bool ok = false;
    if (match) {
        FcChar8 *file = NULL;
        int idx = 0;
        FcCharSet *match_cs = NULL;
        if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file) {
            FcPatternGetInteger(match, FC_INDEX, 0, &idx);
            if (FcPatternGetCharSet(match, FC_CHARSET, 0, &match_cs) != FcResultMatch ||
                !match_cs || FcCharSetHasChar(match_cs, (FcChar32)cp)) {
                if (ft_read_file_bytes((const char *)file, out_bytes, out_len)) {
                    *out_face_index = idx >= 0 ? (uint32_t)idx : 0u;
                    ok = true;
                }
            }
        }
        FcPatternDestroy(match);
    }
    FcCharSetDestroy(cs);
    FcPatternDestroy(pat);
    pthread_mutex_unlock(&g_wui_tk_fc_mu);
    return ok;
#else
    (void)sys;
    (void)cp;
    (void)weight;
    (void)italic;
    return false;
#endif
}

static void ft_be_free_system_font_bytes(uint8_t *bytes) {
    free(bytes);
}

static const wui_tk_font_backend g_wui_tk_ft_backend = {
    "freetype",
    ft_be_init,
    ft_be_destroy,
    ft_be_open_memory_face,
    ft_be_close_face,
    ft_be_nominal_glyph,
    ft_be_shape_run,
    ft_be_rasterize_glyph,
    ft_be_find_system_font,
    ft_be_free_system_font_bytes
};

const wui_tk_font_backend *wui_tk_font_freetype_backend(void) {
    return &g_wui_tk_ft_backend;
}
