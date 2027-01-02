/* CoreText + CoreGraphics + HarfBuzz backend for macOS. */

#ifdef __APPLE__

#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include "font/internal.h"
#include "font/internal/ct_fit.h"

#include <hb.h>
#include <hb-ot.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { WUI_TK_CT_SCALED_CACHE = 4 };

typedef struct wui_tk_ct_state {
    hb_buffer_t *hb_buf;
    CGColorSpaceRef rgb_space;
    CGColorSpaceRef gray_space;
} wui_tk_ct_state;

typedef struct wui_tk_ct_face {
    CTFontRef ct_font;
    CTFontRef scaled_fonts[WUI_TK_CT_SCALED_CACHE];
    CGFloat scaled_sizes[WUI_TK_CT_SCALED_CACHE];
    wui_tk_ct_metrics scaled_metrics[WUI_TK_CT_SCALED_CACHE]; /* Empty until a glyph needs them. */
    uint8_t scaled_next;
    bool is_color;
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

/* CSS weights and their Core Text weight traits in [-1, 1], with the values of the
 * NSFontWeight constants (ultralight -0.8 through black 0.62). */
static const double k_ct_weights[][2] = {
    { 0.0, -1.0 }, { 100.0, -0.8 }, { 200.0, -0.6 }, { 300.0, -0.4 }, { 400.0, 0.0 },
    { 500.0, 0.23 }, { 600.0, 0.3 }, { 700.0, 0.4 }, { 800.0, 0.56 }, { 900.0, 0.62 },
    { 1000.0, 0.7 }
};

/* Interpolates k_ct_weights from column `from` to the other column, clamping at both ends. */
static double ct_map_weight(double w, int from) {
    const size_t count = sizeof(k_ct_weights) / sizeof(k_ct_weights[0]);
    const int to = 1 - from;
    if (w <= k_ct_weights[0][from]) {
        return k_ct_weights[0][to];
    }
    for (size_t i = 1u; i < count; i++) {
        const double *lo = k_ct_weights[i - 1u];
        const double *hi = k_ct_weights[i];
        if (w <= hi[from]) {
            return lo[to] + (w - lo[from]) / (hi[from] - lo[from]) * (hi[to] - lo[to]);
        }
    }
    return k_ct_weights[count - 1u][to];
}

static uint32_t ct_font_css_weight(CTFontRef font) {
    double trait = 0.0;
    CFDictionaryRef traits = CTFontCopyTraits(font);
    if (traits) {
        CFNumberRef value = (CFNumberRef)CFDictionaryGetValue(traits, kCTFontWeightTrait);
        if (value) {
            CFNumberGetValue(value, kCFNumberDoubleType, &trait);
        }
        CFRelease(traits);
    }
    return (uint32_t)lround(ct_map_weight(trait, 1));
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
    st->rgb_space = CGColorSpaceCreateDeviceRGB();
    st->gray_space = CGColorSpaceCreateDeviceGray();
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
    if (st->rgb_space) {
        CGColorSpaceRelease(st->rgb_space);
    }
    if (st->gray_space) {
        CGColorSpaceRelease(st->gray_space);
    }
    free(st);
    sys->backend_state = NULL;
}

static uint64_t ct_family_hash(CTFontRef font) {
    CFStringRef name = CTFontCopyFamilyName(font);
    if (!name) {
        return 0u;
    }
    char buf[WUI_TK_FONT_FAMILY_NAME_MAX];
    uint64_t hash = 0u;
    if (CFStringGetCString(name, buf, (CFIndex)sizeof(buf), kCFStringEncodingUTF8)) {
        hash = wui_tk_font_family_hash(buf, strlen(buf));
    }
    CFRelease(name);
    return hash;
}

/* Reads the PostScript name of face, or returns false. */
static bool ct_postscript_name(hb_face_t *face, char *out, size_t cap) {
    unsigned int len = (unsigned int)cap;
    return hb_ot_name_get_utf8(face, HB_OT_NAME_ID_POSTSCRIPT_NAME, HB_LANGUAGE_INVALID, &len, out) > 0u;
}

/* Returns the descriptor of collection face index, or NULL. Core Text lists every named instance of
 * a variable face, so the position in descs matches the index only without such faces. */
static CTFontDescriptorRef ct_find_descriptor(CFArrayRef descs, hb_face_t *face, uint32_t index) {
    CFIndex count = descs ? CFArrayGetCount(descs) : 0;
    char want[256];
    if (ct_postscript_name(face, want, sizeof(want))) {
        for (CFIndex i = 0; i < count; i++) {
            CTFontDescriptorRef desc = (CTFontDescriptorRef)CFArrayGetValueAtIndex(descs, i);
            CFStringRef ps = (CFStringRef)CTFontDescriptorCopyAttribute(desc, kCTFontNameAttribute);
            char name[256];
            bool same = ps && CFStringGetCString(ps, name, (CFIndex)sizeof(name), kCFStringEncodingUTF8) &&
                        strcmp(name, want) == 0;
            if (ps) CFRelease(ps);
            if (same) {
                return desc;
            }
        }
    }
    return (CFIndex)index < count ? (CTFontDescriptorRef)CFArrayGetValueAtIndex(descs, (CFIndex)index) : NULL;
}

/* Opens collection face index of the font in bytes, which face already reads. path is the file of
 * bytes, or NULL. */
static CTFontRef ct_open_font(const uint8_t *bytes, size_t len, const char *path, hb_face_t *face,
                              uint32_t index) {
    CFDataRef data = CFDataCreateWithBytesNoCopy(kCFAllocatorDefault, bytes, (CFIndex)len, kCFAllocatorNull);
    if (!data) {
        return NULL;
    }
    CTFontRef font = NULL;
    /* CGFontCreateWithDataProvider() opens the first face of a collection. */
    CGDataProviderRef provider = index == 0u ? CGDataProviderCreateWithCFData(data) : NULL;
    CGFontRef cg_font = provider ? CGFontCreateWithDataProvider(provider) : NULL;
    if (cg_font) {
        font = CTFontCreateWithGraphicsFont(cg_font, (CGFloat)WUI_TK_FONT_REF_SIZE_PX, NULL, NULL);
        CGFontRelease(cg_font);
    }
    if (provider) {
        CGDataProviderRelease(provider);
    }
    if (!font) {
        CFArrayRef descs = CTFontManagerCreateFontDescriptorsFromData(data);
        if ((!descs || CFArrayGetCount(descs) == 0) && path) {
            /* Core Text opens fonts with hvgl outlines, such as PingFang, only from their file. */
            if (descs) CFRelease(descs);
            CFURLRef url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault, (const UInt8 *)path,
                                                                   (CFIndex)strlen(path), false);
            descs = url ? CTFontManagerCreateFontDescriptorsFromURL(url) : NULL;
            if (url) CFRelease(url);
        }
        CTFontDescriptorRef desc = ct_find_descriptor(descs, face, index);
        if (desc) {
            font = CTFontCreateWithFontDescriptor(desc, (CGFloat)WUI_TK_FONT_REF_SIZE_PX, NULL);
        }
        if (descs) CFRelease(descs);
    }
    CFRelease(data);
    return font;
}

enum { WUI_TK_CT_MAX_AXES = 16 };

/* Returns a copy of font at the named instance of face, or NULL when the instance does not
 * exist or Core Text cannot apply it. */
static CTFontRef ct_font_at_instance(CTFontRef font, hb_face_t *face, unsigned int instance) {
    hb_ot_var_axis_info_t axes[WUI_TK_CT_MAX_AXES];
    float coords[WUI_TK_CT_MAX_AXES];
    unsigned int axis_count = WUI_TK_CT_MAX_AXES;
    unsigned int coord_count = WUI_TK_CT_MAX_AXES;
    if (instance >= hb_ot_var_get_named_instance_count(face)) {
        return NULL;
    }
    hb_ot_var_get_axis_infos(face, 0u, &axis_count, axes);
    hb_ot_var_named_instance_get_design_coords(face, instance, &coord_count, coords);
    CFMutableDictionaryRef variation = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    for (unsigned int i = 0u; variation && i < axis_count && i < coord_count; i++) {
        int64_t tag = (int64_t)axes[i].tag;
        CFNumberRef key = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &tag);
        CFNumberRef value = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloatType, &coords[i]);
        if (key && value) {
            CFDictionarySetValue(variation, key, value);
        }
        if (key) CFRelease(key);
        if (value) CFRelease(value);
    }
    const void *keys[] = { kCTFontVariationAttribute };
    const void *values[] = { variation };
    CFDictionaryRef attrs = variation
        ? CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                             &kCFTypeDictionaryValueCallBacks)
        : NULL;
    CTFontDescriptorRef desc = attrs ? CTFontDescriptorCreateWithAttributes(attrs) : NULL;
    CTFontRef styled = desc ? CTFontCreateCopyWithAttributes(font, 0.0, NULL, desc) : NULL;
    if (desc) CFRelease(desc);
    if (attrs) CFRelease(attrs);
    if (variation) CFRelease(variation);
    return styled;
}

static void *ct_be_open_memory_face(wui_tk_font_system *sys, const uint8_t *bytes, size_t len,
                                    const char *path, uint32_t face_index,
                                    wui_tk_font_source *out_meta) {
    (void)sys;
    if (!bytes || len == 0u) {
        return NULL;
    }
    uint32_t collection_index = face_index & 0xFFFFu;
    hb_blob_t *blob = hb_blob_create((const char *)bytes, (unsigned int)len, HB_MEMORY_MODE_READONLY, NULL, NULL);
    hb_face_t *hb_face = blob ? hb_face_create(blob, (unsigned int)collection_index) : NULL;
    hb_font_t *hb_font = hb_face ? hb_font_create(hb_face) : NULL;
    if (hb_font) {
        hb_ot_font_set_funcs(hb_font);
    }
    CTFontRef ct_font = hb_font ? ct_open_font(bytes, len, path, hb_face, collection_index) : NULL;
    if (!ct_font) {
        if (hb_font) hb_font_destroy(hb_font);
        if (hb_face) hb_face_destroy(hb_face);
        if (blob) hb_blob_destroy(blob);
        return NULL;
    }
    hb_font_set_scale(hb_font, WUI_TK_FONT_REF_SIZE_PX * 64, WUI_TK_FONT_REF_SIZE_PX * 64);

    /* Core Text rasterizes and HarfBuzz shapes, so both take the same named instance. An
     * instance that Core Text cannot open leaves both at the default one. */
    uint32_t instance = face_index >> 16;
    CTFontRef styled = instance != 0u ? ct_font_at_instance(ct_font, hb_face, instance - 1u) : NULL;
    if (styled) {
        CFRelease(ct_font);
        ct_font = styled;
        hb_font_set_var_named_instance(hb_font, instance - 1u);
    }

    if (out_meta) {
        ct_read_table_metrics(ct_font, hb_face, out_meta);
        if (styled) {
            /* The OS/2 table describes the default instance only. */
            out_meta->weight = ct_font_css_weight(ct_font);
        }
        out_meta->family_hash = ct_family_hash(ct_font);
        out_meta->has_color = (CTFontGetSymbolicTraits(ct_font) & kCTFontTraitColorGlyphs) != 0;
        out_meta->is_sfnt = true;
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
    bf->is_color = (CTFontGetSymbolicTraits(ct_font) & kCTFontTraitColorGlyphs) != 0;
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
    for (int i = 0; i < WUI_TK_CT_SCALED_CACHE; i++) {
        if (bf->scaled_fonts[i]) {
            CFRelease(bf->scaled_fonts[i]);
        }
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

static CTFontRef ct_be_scaled_font(wui_tk_ct_face *bf, CGFloat want_size) {
    for (int i = 0; i < WUI_TK_CT_SCALED_CACHE; i++) {
        if (bf->scaled_fonts[i] && bf->scaled_sizes[i] == want_size) {
            return bf->scaled_fonts[i];
        }
    }
    CTFontRef scaled = CTFontCreateCopyWithAttributes(bf->ct_font, want_size, NULL, NULL);
    if (!scaled) {
        return NULL;
    }
    int slot = bf->scaled_next % WUI_TK_CT_SCALED_CACHE;
    bf->scaled_next = (uint8_t)((slot + 1) % WUI_TK_CT_SCALED_CACHE);
    if (bf->scaled_fonts[slot]) {
        CFRelease(bf->scaled_fonts[slot]);
    }
    bf->scaled_fonts[slot] = scaled;
    bf->scaled_sizes[slot] = want_size;
    bf->scaled_metrics[slot].measured = false;
    return scaled;
}

/* Returns the shared metrics of a font that ct_be_scaled_font returned for bf. */
static const wui_tk_ct_metrics *ct_be_scaled_metrics(wui_tk_ct_face *bf, CTFontRef scaled) {
    int slot = 0;
    while (slot < WUI_TK_CT_SCALED_CACHE - 1 && bf->scaled_fonts[slot] != scaled) {
        slot++;
    }
    wui_tk_ct_metrics *metrics = &bf->scaled_metrics[slot];
    if (!metrics->measured) {
        wui_tk_ct_measure(scaled, 1.0, metrics);
    }
    return metrics;
}

static void ct_trim_bitmap(wui_tk_raster_bitmap *bm, bool color) {
    if (!bm || bm->width == 0u || bm->height == 0u || !bm->alpha) {
        return;
    }
    uint32_t w = bm->width;
    uint32_t h = bm->height;
    uint32_t min_x = w;
    uint32_t min_y = h;
    uint32_t max_x = 0u;
    uint32_t max_y = 0u;

    for (uint32_t y = 0u; y < h; y++) {
        const uint8_t *row = bm->alpha + (size_t)y * (size_t)w;
        for (uint32_t x = 0u; x < w; x++) {
            if (row[x] != 0u) {
                if (x < min_x) min_x = x;
                if (x > max_x) max_x = x;
                if (y < min_y) min_y = y;
                if (y > max_y) max_y = y;
            }
        }
    }
    if (min_x > max_x || min_y > max_y) {
        bm->width = 0u;
        bm->height = 0u;
        bm->left = 0;
        bm->top = 0;
        return;
    }
    uint32_t tw = max_x - min_x + 1u;
    uint32_t th = max_y - min_y + 1u;
    if (tw == w && th == h) {
        return;
    }
    for (uint32_t r = 0u; r < th; r++) {
        memmove(bm->alpha + (size_t)r * (size_t)tw,
                bm->alpha + (size_t)(min_y + r) * (size_t)w + min_x,
                tw);
        if (color && bm->rgba8) {
            memmove(bm->rgba8 + (size_t)r * (size_t)tw * 4u,
                    bm->rgba8 + ((size_t)(min_y + r) * (size_t)w + min_x) * 4u,
                    (size_t)tw * 4u);
        }
    }
    bm->left += (int32_t)min_x;
    bm->top -= (int32_t)min_y;
    bm->width = tw;
    bm->height = th;
}

static bool ct_be_rasterize_glyph(wui_tk_font_system *sys, void *be_face, uint32_t glyph_index,
                                  float scale_x, float scale_y, float dpr, uint8_t phase,
                                  uint32_t style_flags, wui_tk_raster_bitmap *out_bm) {
    wui_tk_ct_face *bf = (wui_tk_ct_face *)be_face;
    if (!bf || !bf->ct_font || glyph_index == 0u || !out_bm ||
        !(scale_x > 0.0f) || !(scale_y > 0.0f)) {
        return false;
    }

    wui_tk_ct_state *st = sys ? (wui_tk_ct_state *)sys->backend_state : NULL;
    CGGlyph gid = (CGGlyph)glyph_index;
    CGFloat font_size = (CGFloat)bf->ref_size_px * (CGFloat)scale_y;
    CTFontRef scaled_font = ct_be_scaled_font(bf, font_size);
    if (!scaled_font) {
        return false;
    }

    CGRect bbox = CTFontGetBoundingRectsForGlyphs(scaled_font, kCTFontOrientationHorizontal, &gid, NULL, 1);
    CGSize adv = { 0.0, 0.0 };
    CTFontGetAdvancesForGlyphs(scaled_font, kCTFontOrientationHorizontal, &gid, &adv, 1);
    CGFloat sx = (CGFloat)(scale_x / scale_y);

    if (CGRectIsEmpty(bbox)) {
        wui_tk_raster_bitmap_alloc(out_bm, 0u, 0u, false);
        out_bm->left = 0;
        out_bm->top = 0;
        out_bm->advance_x_px = (float)(adv.width * sx);
        return true;
    }

    /* Color glyphs (sbix bitmaps, COLR layers) draw into a premultiplied RGBA context and
     * enter the atlas as straight-alpha RGBA8; without an RGBA8 atlas they keep their
     * coverage as grayscale. */
    bool color = bf->is_color && sys && sys->atlas.enable_rgba8;
    bool synth_bold = !color && (style_flags & WUI_TK_GRID_BOLD) != 0u;
    bool synth_italic = !color && (style_flags & WUI_TK_GRID_ITALIC) != 0u;
    /* A 12-degree shear matches FreeType's FT_GlyphSlot_Oblique (0x0366A / 65536). */
    CGFloat shear = synth_italic ? tan(12.0 * M_PI / 180.0) : 0.0;
    CGAffineTransform glyph_xf = CGAffineTransformMake(sx, 0.0, sx * shear, 1.0, 0.0, 0.0);
    bool has_xf = synth_italic || fabs(sx - 1.0) > 1e-4;
    if (has_xf) {
        bbox = CGRectApplyAffineTransform(bbox, glyph_xf);
    }
    if (!isfinite(bbox.origin.x) || !isfinite(bbox.origin.y) ||
        !isfinite(bbox.size.width) || !isfinite(bbox.size.height)) {
        return false;
    }
    CGFloat stroke_w = synth_bold ? fmax(0.5, font_size * 0.04) : 0.0;
    double pad_d = 1.0 + (synth_bold && isfinite(stroke_w) ? ceil(stroke_w * 0.5) : 0.0);
    if (!isfinite(pad_d) || pad_d > 1024.0) {
        return false;
    }
    int32_t pad = (int32_t)pad_d;

    CGFloat subpx = (CGFloat)(phase & 3u) * 0.25;
    bool fit = dpr <= 1.0f && sys && !bf->is_color && !has_xf &&
        sys->hint_style != WUI_TK_FONT_HINT_NONE &&
        sys->aa_mode != WUI_TK_FONT_AA_MONO && !(style_flags & WUI_TK_FONT_RASTER_NO_SUBPX);
    CGPathRef path = fit ? wui_tk_ct_create_fitted_path(scaled_font, ct_be_scaled_metrics(bf, scaled_font),
                                                        gid, 1.0, subpx, 0.0,
                                                        sys->hint_style >= WUI_TK_FONT_HINT_MEDIUM) : NULL;
    if (path) {
        bbox = CGPathGetPathBoundingBox(path);
        subpx = 0.0;
    }
    double left_d = floor((double)bbox.origin.x + (double)subpx) - (double)pad;
    double bottom_d = floor((double)bbox.origin.y) - (double)pad;
    double right_d = ceil((double)bbox.origin.x + (double)subpx + (double)bbox.size.width) + (double)pad;
    double top_d = ceil((double)bbox.origin.y + (double)bbox.size.height) + (double)pad;
    if (!isfinite(left_d) || !isfinite(bottom_d) || !isfinite(right_d) || !isfinite(top_d) ||
        left_d < (double)INT32_MIN || right_d > (double)INT32_MAX ||
        bottom_d < (double)INT32_MIN || top_d > (double)INT32_MAX) {
        CGPathRelease(path);
        return false;
    }
    int32_t left = (int32_t)left_d;
    int32_t bottom = (int32_t)bottom_d;
    int32_t right = (int32_t)right_d;
    int32_t top = (int32_t)top_d;
    int64_t bw = (int64_t)right - (int64_t)left;
    int64_t bh = (int64_t)top - (int64_t)bottom;
    if (bw <= 0 || bh <= 0 || bw > 16384 || bh > 16384) {
        CGPathRelease(path);
        return false;
    }
    uint32_t w = (uint32_t)bw;
    uint32_t h = (uint32_t)bh;

    if (!wui_tk_raster_bitmap_alloc(out_bm, w, h, color)) {
        CGPathRelease(path);
        return false;
    }
    out_bm->left = left;
    out_bm->top = top;
    out_bm->advance_x_px = (float)(adv.width * sx);

    if (color) {
        CGColorSpaceRef rgb = (st && st->rgb_space) ? st->rgb_space : CGColorSpaceCreateDeviceRGB();
        bool owned_rgb = !(st && st->rgb_space);
        CGContextRef cctx = CGBitmapContextCreate(
            out_bm->rgba8, w, h, 8, (size_t)w * 4u, rgb,
            (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        if (owned_rgb && rgb) {
            CGColorSpaceRelease(rgb);
        }
        if (!cctx) {
            return false;
        }
        CGContextSetAllowsFontSmoothing(cctx, false);
        CGContextSetShouldSmoothFonts(cctx, false);
        CGContextSetAllowsAntialiasing(cctx, true);
        CGContextSetShouldAntialias(cctx, true);
        CGContextSetAllowsFontSubpixelPositioning(cctx, true);
        CGContextSetShouldSubpixelPositionFonts(cctx, true);
        CGContextSetAllowsFontSubpixelQuantization(cctx, false);
        CGContextSetShouldSubpixelQuantizeFonts(cctx, false);
        CGContextSetRGBFillColor(cctx, 1.0, 1.0, 1.0, 1.0);
        if (has_xf) {
            CGContextTranslateCTM(cctx, -(CGFloat)left + subpx, -(CGFloat)bottom);
            CGContextConcatCTM(cctx, glyph_xf);
            CGPoint zero = CGPointZero;
            CTFontDrawGlyphs(scaled_font, &gid, &zero, 1, cctx);
        } else {
            CGPoint cpt = CGPointMake(-(CGFloat)left + subpx, -(CGFloat)bottom);
            CTFontDrawGlyphs(scaled_font, &gid, &cpt, 1, cctx);
        }
        CGContextRelease(cctx);
        size_t pixels = (size_t)w * (size_t)h;
        for (size_t i = 0u; i < pixels; i++) {
            uint8_t *px = out_bm->rgba8 + i * 4u;
            uint8_t a = px[3];
            if (a > 0u && a < 255u) {
                for (int c = 0; c < 3; c++) {
                    uint32_t v = ((uint32_t)px[c] * 255u + (uint32_t)a / 2u) / (uint32_t)a;
                    px[c] = (uint8_t)(v > 255u ? 255u : v);
                }
            }
            out_bm->alpha[i] = a;
        }
        ct_trim_bitmap(out_bm, true);
        return true;
    }

    CGColorSpaceRef cs = (st && st->gray_space) ? st->gray_space : CGColorSpaceCreateDeviceGray();
    bool owned_cs = !(st && st->gray_space);
    CGContextRef ctx = CGBitmapContextCreate(out_bm->alpha, w, h, 8, w, cs, (CGBitmapInfo)kCGImageAlphaOnly);
    if (owned_cs && cs) {
        CGColorSpaceRelease(cs);
    }
    if (!ctx) {
        CGPathRelease(path);
        return false;
    }
    bool aa = !(sys && sys->aa_mode == WUI_TK_FONT_AA_MONO);
    /* Disable font smoothing so Core Graphics does not dilate stems beyond the outline,
     * and disable subpixel quantization so Core Graphics honors the caller's quarter-pixel phase. */
    CGContextSetAllowsFontSmoothing(ctx, false);
    CGContextSetShouldSmoothFonts(ctx, false);
    CGContextSetAllowsAntialiasing(ctx, aa);
    CGContextSetShouldAntialias(ctx, aa);
    CGContextSetAllowsFontSubpixelPositioning(ctx, aa);
    CGContextSetShouldSubpixelPositionFonts(ctx, aa);
    CGContextSetAllowsFontSubpixelQuantization(ctx, false);
    CGContextSetShouldSubpixelQuantizeFonts(ctx, false);
    CGContextSetGrayFillColor(ctx, 1.0, 1.0);
    if (synth_bold) {
        CGContextSetGrayStrokeColor(ctx, 1.0, 1.0);
        CGContextSetTextDrawingMode(ctx, kCGTextFillStroke);
        CGContextSetLineWidth(ctx, stroke_w);
    }
    if (path) {
        CGContextTranslateCTM(ctx, -(CGFloat)left, -(CGFloat)bottom);
        CGContextAddPath(ctx, path);
        CGContextDrawPath(ctx, synth_bold ? kCGPathFillStroke : kCGPathFill);
        CGPathRelease(path);
    } else if (has_xf) {
        CGContextTranslateCTM(ctx, -(CGFloat)left + subpx, -(CGFloat)bottom);
        CGContextConcatCTM(ctx, glyph_xf);
        CGPoint zero = CGPointZero;
        CTFontDrawGlyphs(scaled_font, &gid, &zero, 1, ctx);
    } else {
        CGPoint pt = CGPointMake(-(CGFloat)left + subpx, -(CGFloat)bottom);
        CTFontDrawGlyphs(scaled_font, &gid, &pt, 1, ctx);
    }
    CGContextRelease(ctx);
    ct_trim_bitmap(out_bm, false);
    return true;
}

/* Returns the index of the face whose PostScript name is ps_name inside the font collection
 * at path, or 0 for a single-face file or an unmatched name. A named instance, such as
 * Name-Regular, can belong to a face that the file calls Name-Default, so without an exact match
 * the first face with the same name before the hyphen counts. */
static uint32_t ct_collection_index(const char *path, const char *ps_name) {
    hb_blob_t *blob = hb_blob_create_from_file(path);
    unsigned int count = blob ? hb_face_count(blob) : 0u;
    size_t family_len = strcspn(ps_name, "-");
    uint32_t found = 0u;
    bool same_family = false;
    for (unsigned int i = 0u; count > 1u && i < count; i++) {
        hb_face_t *face = hb_face_create(blob, i);
        char name[256];
        bool named = ct_postscript_name(face, name, sizeof(name));
        hb_face_destroy(face);
        if (named && strcmp(name, ps_name) == 0) {
            found = i;
            break;
        }
        if (named && !same_family && strcspn(name, "-") == family_len &&
            strncmp(name, ps_name, family_len) == 0) {
            found = i;
            same_family = true;
        }
    }
    hb_blob_destroy(blob);
    return found;
}

/* Returns 1 plus the index of the named instance nearest to the variation of desc in face
 * collection_index of the font at path, or 0 when the default instance is at least as near.
 * Axes that desc omits are at their defaults. The nearest instance is not always exact: Core
 * Text gives the system UI font an optical size that none of its instances use. */
static uint32_t ct_nearest_instance(CTFontDescriptorRef desc, const char *path,
                                    uint32_t collection_index) {
    CFDictionaryRef variation =
        (CFDictionaryRef)CTFontDescriptorCopyAttribute(desc, kCTFontVariationAttribute);
    if (!variation || CFDictionaryGetCount(variation) == 0) {
        if (variation) CFRelease(variation);
        return 0u;
    }
    hb_blob_t *blob = hb_blob_create_from_file(path);
    hb_face_t *face = hb_face_create(blob, (unsigned int)collection_index);
    hb_ot_var_axis_info_t axes[WUI_TK_CT_MAX_AXES];
    unsigned int axis_count = WUI_TK_CT_MAX_AXES;
    hb_ot_var_get_axis_infos(face, 0u, &axis_count, axes);
    double want[WUI_TK_CT_MAX_AXES];
    double best = 0.0;
    for (unsigned int a = 0u; a < axis_count; a++) {
        want[a] = (double)axes[a].default_value;
        int64_t tag = (int64_t)axes[a].tag;
        CFNumberRef key = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &tag);
        CFNumberRef value = key ? (CFNumberRef)CFDictionaryGetValue(variation, key) : NULL;
        if (value) {
            CFNumberGetValue(value, kCFNumberDoubleType, &want[a]);
        }
        if (key) CFRelease(key);
        double range = (double)axes[a].max_value - (double)axes[a].min_value;
        best += range > 0.0 ? fabs((double)axes[a].default_value - want[a]) / range : 0.0;
    }
    uint32_t found = 0u;
    unsigned int instance_count = hb_ot_var_get_named_instance_count(face);
    for (unsigned int i = 0u; i < instance_count && i < 0x7FFFu; i++) {
        float coords[WUI_TK_CT_MAX_AXES];
        unsigned int coord_count = WUI_TK_CT_MAX_AXES;
        hb_ot_var_named_instance_get_design_coords(face, i, &coord_count, coords);
        double distance = 0.0;
        for (unsigned int a = 0u; a < axis_count && a < coord_count; a++) {
            double range = (double)axes[a].max_value - (double)axes[a].min_value;
            distance += range > 0.0 ? fabs((double)coords[a] - want[a]) / range : 0.0;
        }
        if (distance < best - 1e-6) {
            best = distance;
            found = (uint32_t)i + 1u;
        }
    }
    hb_face_destroy(face);
    hb_blob_destroy(blob);
    CFRelease(variation);
    return found;
}

/* Writes the file path and face index of a font descriptor. As in FreeType, bits 0-15 of the
 * index select the collection face and bits 16-30 hold 1 plus the named instance of a variable
 * font, or 0 for its default instance. Returns false when the font has no file URL, such as an
 * unregistered memory font. */
static bool ct_descriptor_path(CTFontDescriptorRef desc, char *out_path, size_t out_path_cap,
                               uint32_t *out_face_index) {
    CFURLRef url = (CFURLRef)CTFontDescriptorCopyAttribute(desc, kCTFontURLAttribute);
    if (!url) {
        return false;
    }
    bool ok = CFURLGetFileSystemRepresentation(url, true, (UInt8 *)out_path, (CFIndex)out_path_cap);
    CFRelease(url);
    if (!ok) {
        out_path[0] = '\0';
        return false;
    }
    *out_face_index = 0u;
    CFStringRef ps = (CFStringRef)CTFontDescriptorCopyAttribute(desc, kCTFontNameAttribute);
    if (ps) {
        char ps_name[256];
        if (CFStringGetCString(ps, ps_name, (CFIndex)sizeof(ps_name), kCFStringEncodingUTF8)) {
            *out_face_index = ct_collection_index(out_path, ps_name);
        }
        CFRelease(ps);
    }
    *out_face_index |= ct_nearest_instance(desc, out_path, *out_face_index) << 16;
    return true;
}

static CTFontSymbolicTraits ct_traits_for(uint32_t weight, bool italic) {
    CTFontSymbolicTraits traits = 0;
    if (weight >= 600u) {
        traits |= kCTFontTraitBold;
    }
    if (italic) {
        traits |= kCTFontTraitItalic;
    }
    return traits;
}

/* Writes the file of font, or of its bold or italic variant when one exists. */
static bool ct_font_path_with_traits(CTFontRef font, uint32_t weight, bool italic,
                                     char *out_path, size_t out_path_cap, uint32_t *out_face_index) {
    CTFontSymbolicTraits traits = ct_traits_for(weight, italic);
    CTFontRef styled = traits != 0
        ? CTFontCreateCopyWithSymbolicTraits(font, 0.0, NULL, traits, kCTFontTraitBold | kCTFontTraitItalic)
        : NULL;
    CTFontDescriptorRef desc = CTFontCopyFontDescriptor(styled ? styled : font);
    bool ok = desc && ct_descriptor_path(desc, out_path, out_path_cap, out_face_index);
    if (desc) {
        CFRelease(desc);
    }
    if (styled) {
        CFRelease(styled);
    }
    return ok;
}

static const char *ct_generic_family(wui_tk_font_generic generic) {
    switch (generic) {
    case WUI_TK_FONT_GENERIC_SERIF:
        return "Times";
    case WUI_TK_FONT_GENERIC_SANS_SERIF:
        return "Helvetica";
    case WUI_TK_FONT_GENERIC_MONOSPACE:
        return "Menlo";
    case WUI_TK_FONT_GENERIC_CURSIVE:
        return "Apple Chancery";
    case WUI_TK_FONT_GENERIC_FANTASY:
        return "Papyrus";
    case WUI_TK_FONT_GENERIC_EMOJI:
        return "Apple Color Emoji";
    case WUI_TK_FONT_GENERIC_MATH:
        return "STIX Two Math";
    case WUI_TK_FONT_GENERIC_SYSTEM_UI:
    case WUI_TK_FONT_GENERIC_NONE:
    default:
        return NULL;
    }
}

static bool ct_be_find_family_font(wui_tk_font_system *sys, const char *family, uint32_t weight,
                                   bool italic, char *out_path, size_t out_path_cap,
                                   uint32_t *out_face_index) {
    (void)sys;
    if (out_path && out_path_cap > 0u) {
        out_path[0] = '\0';
    }
    if (out_face_index) {
        *out_face_index = 0u;
    }
    if (!family || family[0] == '\0' || !out_path || out_path_cap == 0u || !out_face_index) {
        return false;
    }
    wui_tk_font_generic generic = wui_tk_font_css_generic(family);
    if (generic == WUI_TK_FONT_GENERIC_SYSTEM_UI) {
        CTFontRef ui = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 0.0, NULL);
        if (!ui) {
            return false;
        }
        bool ok = ct_font_path_with_traits(ui, weight, italic, out_path, out_path_cap, out_face_index);
        CFRelease(ui);
        return ok;
    }
    const char *name = ct_generic_family(generic);
    if (!name) {
        name = family;
    }
    CFStringRef cf_name = CFStringCreateWithCString(kCFAllocatorDefault, name, kCFStringEncodingUTF8);
    if (!cf_name) {
        return false;
    }
    const void *keys[] = { kCTFontFamilyNameAttribute };
    const void *values[] = { cf_name };
    CFDictionaryRef attrs = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(cf_name);
    if (!attrs) {
        return false;
    }
    CTFontDescriptorRef query = CTFontDescriptorCreateWithAttributes(attrs);
    CFRelease(attrs);
    if (!query) {
        return false;
    }
    CFSetRef mandatory = CFSetCreate(kCFAllocatorDefault, keys, 1, &kCFTypeSetCallBacks);
    CFArrayRef matches = CTFontDescriptorCreateMatchingFontDescriptors(query, mandatory);
    CFRelease(query);
    if (mandatory) {
        CFRelease(mandatory);
    }
    if (!matches) {
        return false;
    }
    /* Core Text returns every face of the family; the face that matches the slant first and
     * the weight second wins, as in CSS font matching. A face of another family (a fuzzy
     * match) never wins. */
    uint64_t want = wui_tk_font_family_hash(name, strlen(name));
    double target = ct_map_weight((double)weight, 0);
    CTFontDescriptorRef best = NULL;
    double best_score = 0.0;
    CFIndex count = CFArrayGetCount(matches);
    for (CFIndex i = 0; i < count; i++) {
        CTFontDescriptorRef desc = (CTFontDescriptorRef)CFArrayGetValueAtIndex(matches, i);
        CFStringRef fam = (CFStringRef)CTFontDescriptorCopyAttribute(desc, kCTFontFamilyNameAttribute);
        bool same_family = false;
        if (fam) {
            char buf[WUI_TK_FONT_FAMILY_NAME_MAX];
            same_family = CFStringGetCString(fam, buf, (CFIndex)sizeof(buf), kCFStringEncodingUTF8) &&
                          wui_tk_font_family_hash(buf, strlen(buf)) == want;
            CFRelease(fam);
        }
        if (!same_family) {
            continue;
        }
        double w = 0.0;
        uint32_t symbolic = 0u;
        CFDictionaryRef traits = (CFDictionaryRef)CTFontDescriptorCopyAttribute(desc, kCTFontTraitsAttribute);
        if (traits) {
            CFNumberRef wn = (CFNumberRef)CFDictionaryGetValue(traits, kCTFontWeightTrait);
            CFNumberRef sn = (CFNumberRef)CFDictionaryGetValue(traits, kCTFontSymbolicTrait);
            if (wn) {
                CFNumberGetValue(wn, kCFNumberDoubleType, &w);
            }
            if (sn) {
                CFNumberGetValue(sn, kCFNumberSInt32Type, &symbolic);
            }
            CFRelease(traits);
        }
        bool face_italic = (symbolic & kCTFontTraitItalic) != 0u;
        double score = fabs(w - target) + (face_italic != italic ? 10.0 : 0.0);
        if (!best || score < best_score) {
            best = desc;
            best_score = score;
        }
    }
    bool ok = best && ct_descriptor_path(best, out_path, out_path_cap, out_face_index);
    CFRelease(matches);
    return ok;
}

static bool ct_be_find_system_font(wui_tk_font_system *sys, uint32_t cp, uint32_t weight,
                                   bool italic, char *out_path, size_t out_path_cap,
                                   uint32_t *out_face_index) {
    (void)sys;
    if (out_path && out_path_cap > 0u) {
        out_path[0] = '\0';
    }
    if (out_face_index) {
        *out_face_index = 0u;
    }
    if (!out_path || out_path_cap == 0u || !out_face_index) {
        return false;
    }
    UniChar chars[2] = { 0, 0 };
    CFIndex count = 0;
    if (cp < 0x10000u) {
        if (cp >= 0xD800u && cp <= 0xDFFFu) {
            return false;
        }
        chars[0] = (UniChar)cp;
        count = 1;
    } else if (cp <= 0x10FFFFu) {
        uint32_t value = cp - 0x10000u;
        chars[0] = (UniChar)(0xD800u + (value >> 10));
        chars[1] = (UniChar)(0xDC00u + (value & 0x3FFu));
        count = 2;
    } else {
        return false;
    }
    CTFontRef base = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, (CGFloat)WUI_TK_FONT_REF_SIZE_PX, NULL);
    if (!base) {
        return false;
    }
    CTFontSymbolicTraits traits = ct_traits_for(weight, italic);
    if (traits != 0) {
        CTFontRef styled = CTFontCreateCopyWithSymbolicTraits(base, 0.0, NULL, traits,
                                                              kCTFontTraitBold | kCTFontTraitItalic);
        if (styled) {
            CFRelease(base);
            base = styled;
        }
    }
    CFStringRef string = CFStringCreateWithCharacters(kCFAllocatorDefault, chars, count);
    CTFontRef matched = string ? CTFontCreateForString(base, string, CFRangeMake(0, count)) : NULL;
    if (string) {
        CFRelease(string);
    }
    CFRelease(base);
    if (!matched) {
        return false;
    }
    bool ok = false;
    CGGlyph gids[2] = { 0, 0 };
    if (CTFontGetGlyphsForCharacters(matched, chars, gids, count) && gids[0] != 0) {
        CTFontDescriptorRef desc = CTFontCopyFontDescriptor(matched);
        if (desc) {
            ok = ct_descriptor_path(desc, out_path, out_path_cap, out_face_index);
            CFRelease(desc);
        }
    }
    CFRelease(matched);
    return ok;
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
    NULL, /* detect_aa_mode */
    NULL, /* warmup_system_fonts */
    ct_be_find_family_font,
    NULL, /* lookup_begin */
    NULL  /* lookup_end */
};

const wui_tk_font_backend *wui_tk_font_coretext_backend(void) {
    return &g_wui_tk_ct_backend;
}

#endif /* __APPLE__ */
