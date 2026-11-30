/* CoreText + CoreGraphics + HarfBuzz backend for macOS. */

#ifdef __APPLE__

#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include "font/internal.h"

#include <hb.h>
#include <hb-ot.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct wui_tk_ct_state {
    hb_buffer_t *hb_buf;
} wui_tk_ct_state;

typedef struct wui_tk_ct_face {
    CTFontRef ct_font;
    hb_blob_t *hb_blob;
    hb_face_t *hb_face;
    hb_font_t *hb_font;
    int32_t ref_size_px;
} wui_tk_ct_face;

static uint16_t ct_read_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static int16_t ct_read_s16(const uint8_t *p) {
    return (int16_t)ct_read_be16(p);
}

static void ct_read_table_metrics(CTFontRef ct_font, hb_face_t *hb_face, wui_tk_font_source *meta) {
    int32_t upem = (int32_t)CTFontGetUnitsPerEm(ct_font);
    if (upem < 16 || upem > 16384) {
        upem = 1000;
    }
    meta->units_per_em = upem;
    meta->weight = 400u;
    meta->is_italic = false;

    hb_blob_t *hhea_blob = hb_face_reference_table(hb_face, HB_TAG('h', 'h', 'e', 'a'));
    unsigned int hhea_len = 0u;
    const uint8_t *hhea_data = (const uint8_t *)hb_blob_get_data(hhea_blob, &hhea_len);
    if (hhea_data && hhea_len >= 8u) {
        meta->hhea_ascender = (int32_t)ct_read_s16(hhea_data + 4u);
        meta->hhea_descender = (int32_t)ct_read_s16(hhea_data + 6u);
    } else {
        meta->hhea_ascender = (int32_t)lround((double)CTFontGetAscent(ct_font) * (double)upem / (double)WUI_TK_FONT_REF_SIZE_PX);
        meta->hhea_descender = -(int32_t)lround((double)CTFontGetDescent(ct_font) * (double)upem / (double)WUI_TK_FONT_REF_SIZE_PX);
    }
    hb_blob_destroy(hhea_blob);

    hb_blob_t *os2_blob = hb_face_reference_table(hb_face, HB_TAG('O', 'S', '/', '2'));
    unsigned int os2_len = 0u;
    const uint8_t *os2_data = (const uint8_t *)hb_blob_get_data(os2_blob, &os2_len);
    if (os2_data && os2_len >= 64u) {
        uint16_t weight_class = ct_read_be16(os2_data + 4u);
        if (weight_class >= 1u && weight_class <= 1000u) {
            meta->weight = weight_class;
        }
        uint16_t fs_sel = ct_read_be16(os2_data + 62u);
        meta->is_italic = (fs_sel & 1u) != 0u;
    }
    hb_blob_destroy(os2_blob);
    meta->cap_height_units = 0.0f;
}

/* Cap height must match the FreeType derivation (backend_ft.c) so both
 * backends report identical metrics for the same font: measure the ink top of
 * 'H', fall back to OS/2 sCapHeight, then to 0.72x the hhea ascender.
 * CTFontGetCapHeight is deliberately not used; CoreText derives it from a
 * different source than FreeType and the mismatch shifts baselines enough to
 * fail the centering audits. */
static void ct_refine_cap_height(wui_tk_ct_face *bf, wui_tk_font_source *meta) {
    if (!bf || !bf->hb_font || !bf->ct_font || !meta || meta->units_per_em <= 0) {
        return;
    }
    float cap_units = 0.0f;
    hb_codepoint_t gid = 0u;
    if (hb_font_get_nominal_glyph(bf->hb_font, (hb_codepoint_t)'H', &gid) && gid != 0u) {
        /* Exact ink top of 'H' in points at the reference size, mirroring
         * FreeType's outline measure. */
        CGGlyph cg = (CGGlyph)gid;
        CGRect bb = CTFontGetBoundingRectsForGlyphs(bf->ct_font, kCTFontOrientationHorizontal,
                                                    &cg, NULL, 1);
        if (!CGRectIsNull(bb) && !CGRectIsEmpty(bb) && bb.origin.y + bb.size.height > 0.0) {
            cap_units = (float)((bb.origin.y + bb.size.height) * (double)meta->units_per_em /
                                (double)WUI_TK_FONT_REF_SIZE_PX);
        }
    }
    if (!(cap_units > 0.0f)) {
        hb_blob_t *os2_blob = hb_face_reference_table(bf->hb_face, HB_TAG('O', 'S', '/', '2'));
        unsigned int os2_len = 0u;
        const uint8_t *os2_data = (const uint8_t *)hb_blob_get_data(os2_blob, &os2_len);
        if (os2_data && os2_len >= 90u) {
            int16_t s_cap = ct_read_s16(os2_data + 88u);
            if (s_cap > 0) {
                cap_units = (float)s_cap;
            }
        }
        hb_blob_destroy(os2_blob);
    }
    if (!(cap_units > 0.0f)) {
        cap_units = (float)meta->hhea_ascender * 0.72f;
    }
    meta->cap_height_units = cap_units;
}

static bool ct_be_init(wui_tk_font_system *sys) {
    wui_tk_ct_state *st = (wui_tk_ct_state *)calloc(1u, sizeof(*st));
    if (!st) {
        return false;
    }
    st->hb_buf = hb_buffer_create();
    if (!st->hb_buf) {
        free(st);
        return false;
    }
    sys->backend_state = st;
    return true;
}

static void ct_be_destroy(wui_tk_font_system *sys) {
    wui_tk_ct_state *st = (wui_tk_ct_state *)sys->backend_state;
    if (!st) {
        return;
    }
    if (st->hb_buf) {
        hb_buffer_destroy(st->hb_buf);
    }
    free(st);
    sys->backend_state = NULL;
}

static void *ct_be_open_memory_face(wui_tk_font_system *sys, const uint8_t *bytes, size_t len,
                                    uint32_t face_index, wui_tk_font_source *out_meta) {
    (void)sys;
    if (!bytes || len == 0u) {
        return NULL;
    }
    CFDataRef data = CFDataCreateWithBytesNoCopy(kCFAllocatorDefault, bytes, (CFIndex)len, kCFAllocatorNull);
    if (!data) {
        return NULL;
    }
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
    CFRelease(data);
    if (!provider) {
        return NULL;
    }
    CGFontRef cg_font = CGFontCreateWithDataProvider(provider);
    CGDataProviderRelease(provider);
    if (!cg_font) {
        return NULL;
    }
    CTFontRef ct_font = CTFontCreateWithGraphicsFont(cg_font, (CGFloat)WUI_TK_FONT_REF_SIZE_PX, NULL, NULL);
    CGFontRelease(cg_font);
    if (!ct_font) {
        return NULL;
    }

    hb_blob_t *blob = hb_blob_create((const char *)bytes, (unsigned int)len, HB_MEMORY_MODE_READONLY, NULL, NULL);
    hb_face_t *hb_face = blob ? hb_face_create(blob, (unsigned int)face_index) : NULL;
    hb_font_t *hb_font = hb_face ? hb_font_create(hb_face) : NULL;
    if (hb_font) {
        hb_ot_font_set_funcs(hb_font);
    }
    if (!blob || !hb_face || !hb_font) {
        if (hb_font) hb_font_destroy(hb_font);
        if (hb_face) hb_face_destroy(hb_face);
        if (blob) hb_blob_destroy(blob);
        CFRelease(ct_font);
        return NULL;
    }
    hb_font_set_scale(hb_font, WUI_TK_FONT_REF_SIZE_PX * 64, WUI_TK_FONT_REF_SIZE_PX * 64);

    if (out_meta) {
        ct_read_table_metrics(ct_font, hb_face, out_meta);
    }

    wui_tk_ct_face *bf = (wui_tk_ct_face *)calloc(1u, sizeof(*bf));
    if (!bf) {
        hb_font_destroy(hb_font);
        hb_face_destroy(hb_face);
        hb_blob_destroy(blob);
        CFRelease(ct_font);
        return NULL;
    }
    bf->ct_font = ct_font;
    bf->hb_blob = blob;
    bf->hb_face = hb_face;
    bf->hb_font = hb_font;
    bf->ref_size_px = WUI_TK_FONT_REF_SIZE_PX;
    if (out_meta) {
        ct_refine_cap_height(bf, out_meta);
    }
    return bf;
}

static void ct_be_close_face(wui_tk_font_system *sys, void *be_face) {
    (void)sys;
    wui_tk_ct_face *bf = (wui_tk_ct_face *)be_face;
    if (!bf) {
        return;
    }
    if (bf->hb_font) hb_font_destroy(bf->hb_font);
    if (bf->hb_face) hb_face_destroy(bf->hb_face);
    if (bf->hb_blob) hb_blob_destroy(bf->hb_blob);
    if (bf->ct_font) CFRelease(bf->ct_font);
    free(bf);
}

static uint32_t ct_be_nominal_glyph(void *be_face, uint32_t cp) {
    wui_tk_ct_face *bf = (wui_tk_ct_face *)be_face;
    if (!bf || !bf->hb_font) {
        return 0u;
    }
    hb_codepoint_t gid = 0u;
    if (!hb_font_get_nominal_glyph(bf->hb_font, (hb_codepoint_t)cp, &gid)) {
        return 0u;
    }
    return (uint32_t)gid;
}

static bool ct_be_shape_run(wui_tk_font_system *sys, void *be_face, const uint32_t *cps,
                            uint32_t count, uint32_t style_flags, bool grid_mode,
                            wui_tk_be_shaped_glyph *out_glyphs, uint32_t out_cap,
                            uint32_t *out_count) {
    (void)style_flags;
    (void)grid_mode;
    wui_tk_ct_state *st = (wui_tk_ct_state *)sys->backend_state;
    wui_tk_ct_face *bf = (wui_tk_ct_face *)be_face;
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
    hb_shape(bf->hb_font, st->hb_buf, NULL, 0u);

    unsigned int glyph_count = 0u;
    const hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(st->hb_buf, &glyph_count);
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(st->hb_buf, &glyph_count);
    if (out_count) {
        *out_count = (uint32_t)glyph_count;
    }
    uint32_t to_copy = (uint32_t)glyph_count < out_cap ? (uint32_t)glyph_count : out_cap;
    for (uint32_t i = 0u; i < to_copy; i++) {
        out_glyphs[i].glyph_index = infos[i].codepoint;
        out_glyphs[i].cluster = infos[i].cluster;
        out_glyphs[i].x_advance_26 = (int32_t)pos[i].x_advance;
        out_glyphs[i].x_offset_26 = (int32_t)pos[i].x_offset;
        out_glyphs[i].y_offset_26 = (int32_t)pos[i].y_offset;
    }
    return true;
}

static bool ct_be_rasterize_glyph(wui_tk_font_system *sys, void *be_face, uint32_t glyph_index,
                                  float scale_x, float scale_y, uint8_t phase,
                                  uint32_t style_flags, wui_tk_raster_bitmap *out_bm) {
    (void)sys;
    (void)style_flags;
    wui_tk_ct_face *bf = (wui_tk_ct_face *)be_face;
    if (!bf || !bf->ct_font || glyph_index == 0u || !out_bm) {
        return false;
    }

    CGGlyph gid = (CGGlyph)glyph_index;
    CTFontRef scaled_font = CTFontCreateCopyWithAttributes(
        bf->ct_font, (CGFloat)bf->ref_size_px * (CGFloat)scale_y, NULL, NULL);
    if (!scaled_font) {
        return false;
    }

    CGRect bbox = CTFontGetBoundingRectsForGlyphs(scaled_font, kCTFontOrientationHorizontal, &gid, NULL, 1);
    CGSize adv = { 0.0, 0.0 };
    CTFontGetAdvancesForGlyphs(scaled_font, kCTFontOrientationHorizontal, &gid, &adv, 1);

    if (CGRectIsEmpty(bbox)) {
        wui_tk_raster_bitmap_alloc(out_bm, 0u, 0u, false);
        out_bm->left = 0;
        out_bm->top = 0;
        out_bm->advance_x_px = (float)adv.width * (scale_x / scale_y);
        CFRelease(scaled_font);
        return true;
    }

    CGFloat subpx = (CGFloat)(phase & 3u) * 0.25;
    int32_t left = (int32_t)floor(bbox.origin.x + subpx) - 1;
    int32_t bottom = (int32_t)floor(bbox.origin.y) - 1;
    int32_t right = (int32_t)ceil(bbox.origin.x + subpx + bbox.size.width) + 1;
    int32_t top = (int32_t)ceil(bbox.origin.y + bbox.size.height) + 1;
    uint32_t w = (uint32_t)(right - left);
    uint32_t h = (uint32_t)(top - bottom);

    if (!wui_tk_raster_bitmap_alloc(out_bm, w, h, false)) {
        CFRelease(scaled_font);
        return false;
    }
    out_bm->left = left;
    out_bm->top = top;
    out_bm->advance_x_px = (float)adv.width * (scale_x / scale_y);

    CGColorSpaceRef cs = CGColorSpaceCreateDeviceGray();
    CGContextRef ctx = CGBitmapContextCreate(out_bm->alpha, w, h, 8, w, cs, (CGBitmapInfo)kCGImageAlphaOnly);
    CGColorSpaceRelease(cs);
    if (!ctx) {
        CFRelease(scaled_font);
        return false;
    }
    CGContextSetAllowsAntialiasing(ctx, true);
    CGContextSetShouldAntialias(ctx, true);
    CGContextSetGrayFillColor(ctx, 1.0, 1.0);
    CGPoint pt = CGPointMake(-(CGFloat)left + subpx, -(CGFloat)bottom);
    CTFontDrawGlyphs(scaled_font, &gid, &pt, 1, ctx);
    CGContextRelease(ctx);
    CFRelease(scaled_font);
    return true;
}

static bool ct_be_find_system_font(wui_tk_font_system *sys, uint32_t cp, uint32_t weight,
                                   bool italic, uint8_t **out_bytes, size_t *out_len,
                                   uint32_t *out_face_index) {
    (void)sys;
    (void)cp;
    (void)weight;
    (void)italic;
    *out_bytes = NULL;
    *out_len = 0u;
    *out_face_index = 0u;
    return false;
}

static void ct_be_free_system_font_bytes(uint8_t *bytes) {
    free(bytes);
}

static const wui_tk_font_backend g_wui_tk_ct_backend = {
    "coretext",
    ct_be_init,
    ct_be_destroy,
    ct_be_open_memory_face,
    ct_be_close_face,
    ct_be_nominal_glyph,
    ct_be_shape_run,
    ct_be_rasterize_glyph,
    ct_be_find_system_font,
    ct_be_free_system_font_bytes,
    NULL, /* detect_aa_mode */
    NULL  /* warmup_system_fonts */
};

const wui_tk_font_backend *wui_tk_font_coretext_backend(void) {
    return &g_wui_tk_ct_backend;
}

#endif /* __APPLE__ */
