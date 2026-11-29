/* FreeType, HarfBuzz, and dlopen-ed Fontconfig backend for wui_tk font module. */

#include "font/internal.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_LCD_FILTER_H
#include FT_MODULE_H
#include FT_OUTLINE_H
#include FT_SYNTHESIS_H
#include FT_TRUETYPE_TABLES_H

#include <hb.h>
#include <hb-ft.h>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#elif !defined(__APPLE__)
#  define WUI_TK_HAVE_FC_DLOPEN 1
#  include <dlfcn.h>
#  include <pthread.h>
#endif

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef WUI_TK_HAVE_FC_DLOPEN
typedef struct FcConfig FcConfig;
typedef struct FcPattern FcPattern;
typedef struct FcCharSet FcCharSet;
typedef unsigned char FcChar8;
typedef unsigned int FcChar32;
typedef int FcBool;

enum {
    WUI_TK_FC_MATCH_PATTERN = 0,
    WUI_TK_FC_RESULT_MATCH = 0,
    WUI_TK_FC_RESULT_NO_MATCH = 1,
    WUI_TK_FC_RGBA_UNKNOWN = 0,
    WUI_TK_FC_RGBA_RGB = 1,
    WUI_TK_FC_RGBA_BGR = 2,
    WUI_TK_FC_RGBA_VRGB = 3,
    WUI_TK_FC_RGBA_VBGR = 4,
    WUI_TK_FC_RGBA_NONE = 5,
    WUI_TK_FC_WEIGHT_REGULAR = 80,
    WUI_TK_FC_WEIGHT_BOLD = 200,
    WUI_TK_FC_SLANT_ROMAN = 0,
    WUI_TK_FC_SLANT_ITALIC = 100
};

typedef struct wui_tk_fc_api {
    void *lib;
    FcBool (*FcInit)(void);
    void (*FcFini)(void);
    FcConfig *(*FcInitLoadConfigAndFonts)(void);
    void (*FcConfigDestroy)(FcConfig *);
    FcPattern *(*FcPatternCreate)(void);
    void (*FcPatternDestroy)(FcPattern *);
    FcCharSet *(*FcCharSetCreate)(void);
    void (*FcCharSetDestroy)(FcCharSet *);
    FcBool (*FcCharSetAddChar)(FcCharSet *, FcChar32);
    FcBool (*FcCharSetHasChar)(const FcCharSet *, FcChar32);
    FcBool (*FcPatternAddCharSet)(FcPattern *, const char *, const FcCharSet *);
    FcBool (*FcPatternAddInteger)(FcPattern *, const char *, int);
    FcBool (*FcConfigSubstitute)(FcConfig *, FcPattern *, int);
    void (*FcDefaultSubstitute)(FcPattern *);
    FcPattern *(*FcFontMatch)(FcConfig *, FcPattern *, int *);
    int (*FcPatternGetString)(const FcPattern *, const char *, int, FcChar8 **);
    int (*FcPatternGetInteger)(const FcPattern *, const char *, int, int *);
    int (*FcPatternGetCharSet)(const FcPattern *, const char *, int, FcCharSet **);
    int (*FcPatternGetBool)(const FcPattern *, const char *, int, FcBool *);
} wui_tk_fc_api;
#endif

typedef struct wui_tk_ft_state {
    FT_Library ft_lib;
    hb_buffer_t *hb_buf;
    uint32_t os_aa_mode;
    uint32_t os_hint_style;
    bool os_autohint;
    FT_LcdFilter os_lcd_filter;
    bool os_prefs_cached;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    pthread_mutex_t fc_mu;
    FcConfig *fc_cfg;
    bool fc_tried;
    bool fc_pinned;
#endif
} wui_tk_ft_state;

#ifdef WUI_TK_HAVE_FC_DLOPEN
static pthread_mutex_t g_wui_tk_fc_mu = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_wui_tk_fc_refs = 0u;
static wui_tk_fc_api g_wui_tk_fc;
static bool g_wui_tk_fc_load_tried = false;

static bool ft_fc_sym(void *lib, const char *name, void *out_fn) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return false;
    }
    memcpy(out_fn, &sym, sizeof(void *));
    return true;
}

static bool ft_fc_load_locked(void) {
    if (g_wui_tk_fc.lib) {
        return true;
    }
    if (g_wui_tk_fc_load_tried) {
        return false;
    }
    g_wui_tk_fc_load_tried = true;

    void *lib = dlopen("libfontconfig.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) {
        lib = dlopen("libfontconfig.so", RTLD_LAZY | RTLD_LOCAL);
    }
    if (!lib) {
        return false;
    }

    wui_tk_fc_api api;
    memset(&api, 0, sizeof(api));
    api.lib = lib;
    bool ok = ft_fc_sym(lib, "FcInit", &api.FcInit) &&
              ft_fc_sym(lib, "FcFini", &api.FcFini) &&
              ft_fc_sym(lib, "FcInitLoadConfigAndFonts", &api.FcInitLoadConfigAndFonts) &&
              ft_fc_sym(lib, "FcConfigDestroy", &api.FcConfigDestroy) &&
              ft_fc_sym(lib, "FcPatternCreate", &api.FcPatternCreate) &&
              ft_fc_sym(lib, "FcPatternDestroy", &api.FcPatternDestroy) &&
              ft_fc_sym(lib, "FcCharSetCreate", &api.FcCharSetCreate) &&
              ft_fc_sym(lib, "FcCharSetDestroy", &api.FcCharSetDestroy) &&
              ft_fc_sym(lib, "FcCharSetAddChar", &api.FcCharSetAddChar) &&
              ft_fc_sym(lib, "FcCharSetHasChar", &api.FcCharSetHasChar) &&
              ft_fc_sym(lib, "FcPatternAddCharSet", &api.FcPatternAddCharSet) &&
              ft_fc_sym(lib, "FcPatternAddInteger", &api.FcPatternAddInteger) &&
              ft_fc_sym(lib, "FcConfigSubstitute", &api.FcConfigSubstitute) &&
              ft_fc_sym(lib, "FcDefaultSubstitute", &api.FcDefaultSubstitute) &&
              ft_fc_sym(lib, "FcFontMatch", &api.FcFontMatch) &&
              ft_fc_sym(lib, "FcPatternGetString", &api.FcPatternGetString) &&
              ft_fc_sym(lib, "FcPatternGetInteger", &api.FcPatternGetInteger) &&
              ft_fc_sym(lib, "FcPatternGetCharSet", &api.FcPatternGetCharSet);
    if (!ok) {
        dlclose(lib);
        return false;
    }
    ft_fc_sym(lib, "FcPatternGetBool", &api.FcPatternGetBool);
    g_wui_tk_fc = api;
    return true;
}

static FcConfig *ft_fc_acquire(void) {
    pthread_mutex_lock(&g_wui_tk_fc_mu);
    if (!ft_fc_load_locked()) {
        pthread_mutex_unlock(&g_wui_tk_fc_mu);
        return NULL;
    }
    if (!g_wui_tk_fc.FcInit()) {
        pthread_mutex_unlock(&g_wui_tk_fc_mu);
        return NULL;
    }
    FcConfig *cfg = g_wui_tk_fc.FcInitLoadConfigAndFonts();
    if (cfg) {
        g_wui_tk_fc_refs++;
    } else if (g_wui_tk_fc_refs == 0u) {
        g_wui_tk_fc.FcFini();
    }
    pthread_mutex_unlock(&g_wui_tk_fc_mu);
    return cfg;
}

static void ft_fc_release(FcConfig *cfg) {
    pthread_mutex_lock(&g_wui_tk_fc_mu);
    if (g_wui_tk_fc.lib) {
        if (cfg && g_wui_tk_fc.FcConfigDestroy) {
            g_wui_tk_fc.FcConfigDestroy(cfg);
        }
        if (g_wui_tk_fc_refs > 0u) {
            g_wui_tk_fc_refs--;
            if (g_wui_tk_fc_refs == 0u && g_wui_tk_fc.FcFini) {
                g_wui_tk_fc.FcFini();
            }
        }
    }
    pthread_mutex_unlock(&g_wui_tk_fc_mu);
}

static FcConfig *ft_fc_ensure_state(wui_tk_ft_state *st) {
    if (!st) {
        return NULL;
    }
    pthread_mutex_lock(&st->fc_mu);
    if (!st->fc_cfg && !st->fc_tried) {
        st->fc_tried = true;
        st->fc_cfg = ft_fc_acquire();
        st->fc_pinned = (st->fc_cfg != NULL);
    }
    FcConfig *cfg = st->fc_cfg;
    pthread_mutex_unlock(&st->fc_mu);
    return cfg;
}
#endif

typedef struct wui_tk_ft_face {
    FT_Face ft_face;
    hb_blob_t *hb_blob;
    hb_face_t *hb_face;
    hb_font_t *hb_font;
    int32_t ref_size_px;
    int32_t applied_ppem_26;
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
    FT_Bool no_darken = 1;
    FT_Property_Set(st->ft_lib, "cff", "no-stem-darkening", &no_darken);
    FT_Property_Set(st->ft_lib, "type1", "no-stem-darkening", &no_darken);
    FT_Property_Set(st->ft_lib, "t1cid", "no-stem-darkening", &no_darken);
    FT_Property_Set(st->ft_lib, "autofit", "no-stem-darkening", &no_darken);
    st->os_aa_mode = WUI_TK_FONT_AA_RGB;
    st->os_hint_style = WUI_TK_FONT_HINT_SLIGHT;
    st->os_lcd_filter = FT_LCD_FILTER_DEFAULT;
    FT_Library_SetLcdFilter(st->ft_lib, st->os_lcd_filter);

    st->hb_buf = hb_buffer_create();
    if (!st->hb_buf) {
        FT_Done_FreeType(st->ft_lib);
        free(st);
        return false;
    }
#ifdef WUI_TK_HAVE_FC_DLOPEN
    pthread_mutex_init(&st->fc_mu, NULL);
#endif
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
#ifdef WUI_TK_HAVE_FC_DLOPEN
    pthread_mutex_lock(&st->fc_mu);
    if (st->fc_pinned) {
        ft_fc_release(st->fc_cfg);
        st->fc_cfg = NULL;
        st->fc_pinned = false;
    }
    pthread_mutex_unlock(&st->fc_mu);
    pthread_mutex_destroy(&st->fc_mu);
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
    bf->applied_ppem_26 = 0;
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

static void ft_ensure_os_prefs(wui_tk_ft_state *st) {
    if (!st || st->os_prefs_cached) {
        return;
    }
    uint32_t mode = WUI_TK_FONT_AA_RGB;
    uint32_t hint_style = WUI_TK_FONT_HINT_SLIGHT;
    bool autohint = false;
    FT_LcdFilter lcd_filter = FT_LCD_FILTER_DEFAULT;
#if defined(_WIN32)
    BOOL smoothing = FALSE;
    UINT smoothing_type = 0u;
    UINT orient = 1u;
    if (SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0u, &smoothing, 0u) && smoothing) {
        if (SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0u, &smoothing_type, 0u) &&
            smoothing_type == 0x0002u) {
            if (SystemParametersInfoW(0x2012u, 0u, &orient, 0u) && orient == 0u) {
                mode = WUI_TK_FONT_AA_BGR;
            } else {
                mode = WUI_TK_FONT_AA_RGB;
            }
        } else {
            mode = WUI_TK_FONT_AA_GRAYSCALE;
        }
    } else {
        mode = WUI_TK_FONT_AA_GRAYSCALE;
    }
#elif defined(__APPLE__)
    mode = WUI_TK_FONT_AA_GRAYSCALE;
    hint_style = WUI_TK_FONT_HINT_NONE;
#elif defined(WUI_TK_HAVE_FC_DLOPEN)
    FcConfig *cfg = ft_fc_ensure_state(st);
    if (cfg && g_wui_tk_fc.lib) {
        pthread_mutex_lock(&g_wui_tk_fc_mu);
        FcPattern *pat = g_wui_tk_fc.FcPatternCreate();
        if (pat) {
            g_wui_tk_fc.FcConfigSubstitute(cfg, pat, WUI_TK_FC_MATCH_PATTERN);
            g_wui_tk_fc.FcDefaultSubstitute(pat);
            int res = WUI_TK_FC_RESULT_NO_MATCH;
            FcPattern *match = g_wui_tk_fc.FcFontMatch(cfg, pat, &res);
            if (match) {
                FcBool aa = 1;
                if (g_wui_tk_fc.FcPatternGetBool &&
                    g_wui_tk_fc.FcPatternGetBool(match, "antialias", 0, &aa) == WUI_TK_FC_RESULT_MATCH &&
                    aa == 0) {
                    mode = WUI_TK_FONT_AA_MONO;
                } else {
                    int rgba = WUI_TK_FC_RGBA_UNKNOWN;
                    if (g_wui_tk_fc.FcPatternGetInteger(match, "rgba", 0, &rgba) == WUI_TK_FC_RESULT_MATCH) {
                        switch (rgba) {
                        case WUI_TK_FC_RGBA_BGR:
                            mode = WUI_TK_FONT_AA_BGR;
                            break;
                        case WUI_TK_FC_RGBA_NONE:
                        case WUI_TK_FC_RGBA_VRGB:
                        case WUI_TK_FC_RGBA_VBGR:
                            mode = WUI_TK_FONT_AA_GRAYSCALE;
                            break;
                        case WUI_TK_FC_RGBA_RGB:
                        case WUI_TK_FC_RGBA_UNKNOWN:
                        default:
                            mode = WUI_TK_FONT_AA_RGB;
                            break;
                        }
                    }
                }

                FcBool fc_hinting = 1;
                if (g_wui_tk_fc.FcPatternGetBool &&
                    g_wui_tk_fc.FcPatternGetBool(match, "hinting", 0, &fc_hinting) == WUI_TK_FC_RESULT_MATCH &&
                    fc_hinting == 0) {
                    hint_style = WUI_TK_FONT_HINT_NONE;
                } else {
                    int fc_hintstyle = 1;
                    if (g_wui_tk_fc.FcPatternGetInteger(match, "hintstyle", 0, &fc_hintstyle) ==
                        WUI_TK_FC_RESULT_MATCH) {
                        if (fc_hintstyle <= 0) {
                            hint_style = WUI_TK_FONT_HINT_NONE;
                        } else if (fc_hintstyle == 1) {
                            hint_style = WUI_TK_FONT_HINT_SLIGHT;
                        } else if (fc_hintstyle == 2) {
                            hint_style = WUI_TK_FONT_HINT_MEDIUM;
                        } else {
                            hint_style = WUI_TK_FONT_HINT_FULL;
                        }
                    }
                }

                FcBool fc_autohint = 0;
                if (g_wui_tk_fc.FcPatternGetBool &&
                    g_wui_tk_fc.FcPatternGetBool(match, "autohint", 0, &fc_autohint) == WUI_TK_FC_RESULT_MATCH) {
                    autohint = (fc_autohint != 0);
                }

                int fc_lcd = 1;
                if (g_wui_tk_fc.FcPatternGetInteger(match, "lcdfilter", 0, &fc_lcd) == WUI_TK_FC_RESULT_MATCH) {
                    switch (fc_lcd) {
                    case 0:
                        lcd_filter = FT_LCD_FILTER_NONE;
                        break;
                    case 2:
                        lcd_filter = FT_LCD_FILTER_LIGHT;
                        break;
                    case 3:
                        lcd_filter = FT_LCD_FILTER_LEGACY;
                        break;
                    case 1:
                    default:
                        lcd_filter = FT_LCD_FILTER_DEFAULT;
                        break;
                    }
                }
                g_wui_tk_fc.FcPatternDestroy(match);
            }
            g_wui_tk_fc.FcPatternDestroy(pat);
        }
        pthread_mutex_unlock(&g_wui_tk_fc_mu);
    }
#endif
    st->os_aa_mode = mode;
    st->os_hint_style = hint_style;
    st->os_autohint = autohint;
    st->os_lcd_filter = lcd_filter;
    st->os_prefs_cached = true;
    if (st->ft_lib) {
        FT_Library_SetLcdFilter(st->ft_lib, lcd_filter);
    }
}

static uint32_t ft_query_os_aa_mode(wui_tk_ft_state *st) {
    if (!st) {
        return WUI_TK_FONT_AA_RGB;
    }
    ft_ensure_os_prefs(st);
    return st->os_aa_mode;
}

static uint32_t ft_effective_aa_mode(wui_tk_font_system *sys) {
    if (!sys) {
        return WUI_TK_FONT_AA_GRAYSCALE;
    }
    uint32_t mode = sys->aa_mode;
    if (mode == WUI_TK_FONT_AA_AUTO) {
        if (fabsf(sys->dpr - 1.0f) <= 0.05f && sys->atlas.enable_rgba8) {
            mode = ft_query_os_aa_mode((wui_tk_ft_state *)sys->backend_state);
        } else {
            mode = WUI_TK_FONT_AA_GRAYSCALE;
        }
    }
    if ((mode == WUI_TK_FONT_AA_RGB || mode == WUI_TK_FONT_AA_BGR) &&
        !sys->atlas.enable_rgba8) {
        mode = WUI_TK_FONT_AA_GRAYSCALE;
    }
    return mode;
}

static uint32_t ft_be_detect_aa_mode(wui_tk_font_system *sys) {
    return ft_effective_aa_mode(sys);
}

static void ft_copy_bitmap(const FT_Bitmap *bm, int32_t left, int32_t top,
                           float advance_x_px, bool subpx_bgr,
                           wui_tk_raster_bitmap *out_bm) {
    uint32_t w = (uint32_t)bm->width;
    uint32_t h = (uint32_t)bm->rows;
    bool color = bm->pixel_mode == FT_PIXEL_MODE_BGRA;
    bool subpx = !color && (bm->pixel_mode == FT_PIXEL_MODE_LCD || bm->pixel_mode == FT_PIXEL_MODE_LCD_V);
    if (bm->pixel_mode == FT_PIXEL_MODE_LCD) {
        w /= 3u;
    } else if (bm->pixel_mode == FT_PIXEL_MODE_LCD_V) {
        h /= 3u;
    }

    out_bm->left = left;
    out_bm->top = top;
    out_bm->advance_x_px = advance_x_px;
    if (!wui_tk_raster_bitmap_alloc(out_bm, w, h, color || subpx)) {
        out_bm->width = 0u;
        out_bm->height = 0u;
        out_bm->is_color = false;
        out_bm->is_subpx = false;
        return;
    }
    out_bm->is_color = color;
    out_bm->is_subpx = subpx;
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
            uint8_t *dst_rgba = out_bm->rgba8 + (size_t)r * (size_t)w * 4u;
            for (uint32_t c = 0u; c < w; c++) {
                const uint8_t *p = src + (size_t)c * 3u;
                uint8_t cr = p[subpx_bgr ? 2u : 0u];
                uint8_t cg = p[1u];
                uint8_t cb = p[subpx_bgr ? 0u : 2u];
                uint8_t luma = (uint8_t)(((unsigned int)cr * 77u + (unsigned int)cg * 150u + (unsigned int)cb * 29u) >> 8);
                if (luma == 0u && (cr | cg | cb) != 0u) {
                    luma = 1u;
                }
                dst_rgba[c * 4u + 0u] = cr;
                dst_rgba[c * 4u + 1u] = cg;
                dst_rgba[c * 4u + 2u] = cb;
                dst_rgba[c * 4u + 3u] = luma;
                dst_a[c] = luma;
            }
        } else if (bm->pixel_mode == FT_PIXEL_MODE_LCD_V) {
            uint8_t *dst_rgba = out_bm->rgba8 + (size_t)r * (size_t)w * 4u;
            uint32_t row0_idx = pitch >= 0 ? (r * 3u + 0u) : ((uint32_t)bm->rows - 1u - (r * 3u + 0u));
            uint32_t row2_idx = pitch >= 0 ? (r * 3u + 2u) : ((uint32_t)bm->rows - 1u - (r * 3u + 2u));
            const uint8_t *src0 = bm->buffer + (size_t)row0_idx * apitch;
            const uint8_t *src2 = bm->buffer + (size_t)row2_idx * apitch;
            for (uint32_t c = 0u; c < w; c++) {
                uint8_t cr = src0[c];
                uint8_t cg = src[c];
                uint8_t cb = src2[c];
                uint8_t luma = (uint8_t)(((unsigned int)cr * 77u + (unsigned int)cg * 150u + (unsigned int)cb * 29u) >> 8);
                if (luma == 0u && (cr | cg | cb) != 0u) {
                    luma = 1u;
                }
                dst_rgba[c * 4u + 0u] = cr;
                dst_rgba[c * 4u + 1u] = cg;
                dst_rgba[c * 4u + 2u] = cb;
                dst_rgba[c * 4u + 3u] = luma;
                dst_a[c] = luma;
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

    uint32_t aa = ft_effective_aa_mode(sys);
    bool subpx_bgr = (aa == WUI_TK_FONT_AA_BGR);
    FT_Render_Mode render_mode = FT_RENDER_MODE_NORMAL;
    if (aa == WUI_TK_FONT_AA_MONO) {
        render_mode = FT_RENDER_MODE_MONO;
    } else if (aa == WUI_TK_FONT_AA_RGB || aa == WUI_TK_FONT_AA_BGR) {
        render_mode = FT_RENDER_MODE_LCD;
    }

    if (bf->is_scalable) {
        float target_ppem_y = scale_y * (float)bf->ref_size_px;
        FT_F26Dot6 want_ppem_26 = (FT_F26Dot6)llround((double)target_ppem_y * 64.0);
        if (want_ppem_26 < 64) {
            want_ppem_26 = 64;
        }
        if (want_ppem_26 != bf->applied_ppem_26) {
            if (FT_Set_Char_Size(ft_face, 0, want_ppem_26, 72u, 72u) == 0) {
                bf->applied_ppem_26 = want_ppem_26;
            }
        }

        ft_ensure_os_prefs(st);
        uint32_t hint_style = sys->hint_style;
        if (hint_style == WUI_TK_FONT_HINT_AUTO) {
            hint_style = st->os_hint_style;
        }

        FT_Int32 load_flags = FT_LOAD_NO_BITMAP;
        switch (hint_style) {
        case WUI_TK_FONT_HINT_NONE:
            load_flags |= FT_LOAD_NO_HINTING;
            break;
        case WUI_TK_FONT_HINT_MEDIUM:
        case WUI_TK_FONT_HINT_FULL:
            if (render_mode == FT_RENDER_MODE_LCD) {
                load_flags |= FT_LOAD_TARGET_LCD;
            } else if (render_mode == FT_RENDER_MODE_LCD_V) {
                load_flags |= FT_LOAD_TARGET_LCD_V;
            } else if (render_mode == FT_RENDER_MODE_MONO) {
                load_flags |= FT_LOAD_TARGET_MONO;
            } else {
                load_flags |= FT_LOAD_DEFAULT;
            }
            if (sys->hint_style == WUI_TK_FONT_HINT_AUTO && st->os_autohint) {
                load_flags |= FT_LOAD_FORCE_AUTOHINT;
            }
            break;
        case WUI_TK_FONT_HINT_SLIGHT:
        default:
            load_flags |= FT_LOAD_TARGET_LIGHT;
            if (sys->hint_style == WUI_TK_FONT_HINT_AUTO && st->os_autohint) {
                load_flags |= FT_LOAD_FORCE_AUTOHINT;
            }
            break;
        }

        if (FT_Load_Glyph(ft_face, glyph_index, load_flags) == 0 &&
            ft_face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
            if (ft_face->glyph->outline.n_points == 0) {
                wui_tk_raster_bitmap_alloc(out_bm, 0u, 0u, false);
                out_bm->left = 0;
                out_bm->top = 0;
                out_bm->advance_x_px = adv_px;
                out_bm->is_color = false;
                out_bm->is_subpx = false;
                return true;
            }
            if ((style_flags & WUI_TK_GRID_BOLD) != 0u) {
                FT_GlyphSlot_Embolden(ft_face->glyph);
            }
            if ((style_flags & WUI_TK_GRID_ITALIC) != 0u) {
                FT_GlyphSlot_Oblique(ft_face->glyph);
            }

            FT_Outline *ol = &ft_face->glyph->outline;
            if (fabsf(scale_x - scale_y) > 1e-4f) {
                FT_Matrix matrix;
                matrix.xx = (FT_Fixed)lround(((double)scale_x / (double)scale_y) * 65536.0);
                matrix.xy = 0;
                matrix.yx = 0;
                matrix.yy = 65536;
                FT_Outline_Transform(ol, &matrix);
            }

            FT_Pos shift_x = (FT_Pos)((uint32_t)(phase & 3u) * 16u);
            if (shift_x != 0) {
                FT_Outline_Translate(ol, shift_x, 0);
            }

            if (FT_Render_Glyph(ft_face->glyph, render_mode) != 0) {
                return false;
            }
            ft_copy_bitmap(&ft_face->glyph->bitmap,
                           (int32_t)ft_face->glyph->bitmap_left,
                           (int32_t)ft_face->glyph->bitmap_top,
                           adv_px, subpx_bgr, out_bm);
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
                   false, out_bm);
    return true;
}

#ifdef WUI_TK_HAVE_FC_DLOPEN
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
#endif

static bool ft_be_find_system_font(wui_tk_font_system *sys, uint32_t cp, uint32_t weight,
                                   bool italic, uint8_t **out_bytes, size_t *out_len,
                                   uint32_t *out_face_index) {
    *out_bytes = NULL;
    *out_len = 0u;
    *out_face_index = 0u;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    FcConfig *cfg = ft_fc_ensure_state(st);
    if (!cfg || !g_wui_tk_fc.lib) {
        return false;
    }
    pthread_mutex_lock(&g_wui_tk_fc_mu);

    FcPattern *pat = g_wui_tk_fc.FcPatternCreate();
    FcCharSet *cs = g_wui_tk_fc.FcCharSetCreate();
    if (!pat || !cs) {
        if (cs) g_wui_tk_fc.FcCharSetDestroy(cs);
        if (pat) g_wui_tk_fc.FcPatternDestroy(pat);
        pthread_mutex_unlock(&g_wui_tk_fc_mu);
        return false;
    }
    g_wui_tk_fc.FcCharSetAddChar(cs, (FcChar32)cp);
    g_wui_tk_fc.FcPatternAddCharSet(pat, "charset", cs);
    g_wui_tk_fc.FcPatternAddInteger(
        pat, "weight", weight >= 600u ? WUI_TK_FC_WEIGHT_BOLD : WUI_TK_FC_WEIGHT_REGULAR);
    g_wui_tk_fc.FcPatternAddInteger(
        pat, "slant", italic ? WUI_TK_FC_SLANT_ITALIC : WUI_TK_FC_SLANT_ROMAN);
    g_wui_tk_fc.FcConfigSubstitute(cfg, pat, WUI_TK_FC_MATCH_PATTERN);
    g_wui_tk_fc.FcDefaultSubstitute(pat);

    int res = WUI_TK_FC_RESULT_NO_MATCH;
    FcPattern *match = g_wui_tk_fc.FcFontMatch(cfg, pat, &res);
    bool ok = false;
    if (match) {
        FcChar8 *file = NULL;
        int idx = 0;
        FcCharSet *match_cs = NULL;
        if (g_wui_tk_fc.FcPatternGetString(match, "file", 0, &file) == WUI_TK_FC_RESULT_MATCH && file) {
            g_wui_tk_fc.FcPatternGetInteger(match, "index", 0, &idx);
            if (g_wui_tk_fc.FcPatternGetCharSet(match, "charset", 0, &match_cs) != WUI_TK_FC_RESULT_MATCH ||
                !match_cs || g_wui_tk_fc.FcCharSetHasChar(match_cs, (FcChar32)cp)) {
                if (ft_read_file_bytes((const char *)file, out_bytes, out_len)) {
                    *out_face_index = idx >= 0 ? (uint32_t)idx : 0u;
                    ok = true;
                }
            }
        }
        g_wui_tk_fc.FcPatternDestroy(match);
    }
    g_wui_tk_fc.FcCharSetDestroy(cs);
    g_wui_tk_fc.FcPatternDestroy(pat);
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

static bool ft_be_warmup_system_fonts(wui_tk_font_system *sys) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!sys || !sys->backend_state) {
        return false;
    }
    wui_tk_ft_state *st = (wui_tk_ft_state *)sys->backend_state;
    return ft_fc_ensure_state(st) != NULL;
#else
    (void)sys;
    return false;
#endif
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
    ft_be_free_system_font_bytes,
    ft_be_detect_aa_mode,
    ft_be_warmup_system_fonts
};

const wui_tk_font_backend *wui_tk_font_freetype_backend(void) {
    return &g_wui_tk_ft_backend;
}
