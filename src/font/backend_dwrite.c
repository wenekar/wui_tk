/* DirectWrite / Win32 font adapter stub matching AutoEdit Text conventions.
 *
 * When building on Windows without FreeType/HarfBuzz, DirectWrite provides system font
 * enumeration and SFNT table discovery; when FreeType/HarfBuzz is active, the FreeType
 * backend handles shaping and outline rasterization uniformly. */

#include "font/internal.h"
#include "font/internal/backend.h"

#if defined(_WIN32) && defined(WUI_TK_USE_DIRECTWRITE)

#ifndef COBJMACROS
#  define COBJMACROS
#endif
#include <dwrite.h>
#include <stdlib.h>
#include <string.h>

typedef struct wui_tk_dw_state {
    IDWriteFactory *factory;
} wui_tk_dw_state;

static bool dw_be_init(wui_tk_font_system *sys) {
    wui_tk_dw_state *st = (wui_tk_dw_state *)calloc(1u, sizeof(*st));
    if (!st) {
        return false;
    }
    HRESULT hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        &IID_IDWriteFactory,
        (IUnknown **)&st->factory);
    if (FAILED(hr) || !st->factory) {
        free(st);
        return false;
    }
    sys->backend_state = st;
    return true;
}

static void dw_be_destroy(wui_tk_font_system *sys) {
    wui_tk_dw_state *st = (wui_tk_dw_state *)sys->backend_state;
    if (!st) {
        return;
    }
    if (st->factory) {
        IDWriteFactory_Release(st->factory);
    }
    free(st);
    sys->backend_state = NULL;
}

static void *dw_be_open_memory_face(wui_tk_font_system *sys, const uint8_t *bytes, size_t len,
                                    uint32_t face_index, wui_tk_font_source *out_meta) {
    (void)sys;
    (void)bytes;
    (void)len;
    (void)face_index;
    (void)out_meta;
    return NULL;
}

static void dw_be_close_face(wui_tk_font_system *sys, void *be_face) {
    (void)sys;
    (void)be_face;
}

static uint32_t dw_be_nominal_glyph(void *be_face, uint32_t cp) {
    (void)be_face;
    (void)cp;
    return 0u;
}

static bool dw_be_shape_run(wui_tk_font_system *sys, void *be_face, const uint32_t *cps,
                            uint32_t count, uint32_t style_flags, bool grid_mode,
                            wui_tk_be_shaped_glyph *out_glyphs, uint32_t out_cap,
                            uint32_t *out_count) {
    (void)sys;
    (void)be_face;
    (void)cps;
    (void)count;
    (void)style_flags;
    (void)grid_mode;
    (void)out_glyphs;
    (void)out_cap;
    if (out_count) {
        *out_count = 0u;
    }
    return false;
}

static bool dw_be_rasterize_glyph(wui_tk_font_system *sys, void *be_face, uint32_t glyph_index,
                                  float scale_x, float scale_y, uint8_t phase,
                                  uint32_t style_flags, wui_tk_raster_bitmap *out_bm) {
    (void)sys;
    (void)be_face;
    (void)glyph_index;
    (void)scale_x;
    (void)scale_y;
    (void)phase;
    (void)style_flags;
    (void)out_bm;
    return false;
}

static bool dw_be_find_system_font(wui_tk_font_system *sys, uint32_t cp, uint32_t weight,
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

static void dw_be_free_system_font_bytes(uint8_t *bytes) {
    free(bytes);
}

static const wui_tk_font_backend g_wui_tk_dw_backend = {
    "directwrite",
    dw_be_init,
    dw_be_destroy,
    dw_be_open_memory_face,
    dw_be_close_face,
    dw_be_nominal_glyph,
    dw_be_shape_run,
    dw_be_rasterize_glyph,
    dw_be_find_system_font,
    dw_be_free_system_font_bytes,
    NULL, /* detect_aa_mode */
    NULL  /* warmup_system_fonts */
};

const wui_tk_font_backend *wui_tk_font_dwrite_backend(void) {
    return &g_wui_tk_dw_backend;
}

static bool dw_cell_init(void) {
    return true;
}

static void dw_cell_destroy(void) {
}

static wui_tk_cell_font_handle *dw_cell_open(const wui_tk_font_instance_desc *desc) {
    (void)desc;
    return NULL;
}

static void dw_cell_close(wui_tk_cell_font_handle *face) {
    (void)face;
}

static bool dw_cell_measure(wui_tk_cell_font_handle *face, wui_tk_cell_metrics *out) {
    (void)face;
    if (!out) {
        return false;
    }
    out->cell_w = (WUI_TK_FONT_DEFAULT_PIXEL_SIZE * 3 + 4) / 5;
    out->cell_h = WUI_TK_FONT_DEFAULT_PIXEL_SIZE * 5 / 4;
    out->baseline = WUI_TK_FONT_DEFAULT_PIXEL_SIZE;
    out->pixel_size = WUI_TK_FONT_DEFAULT_PIXEL_SIZE;
    out->ink_rows = out->cell_h;
    return true;
}

static bool dw_cell_rasterize(wui_tk_cell_font_handle *face, uint32_t codepoint,
                              uint16_t style, uint8_t phase,
                              const wui_tk_cell_metrics *m, wui_tk_glyph *out) {
    (void)face;
    (void)codepoint;
    (void)style;
    (void)phase;
    (void)m;
    (void)out;
    return false;
}

static wui_tk_font_run_result dw_cell_shape_run(wui_tk_cell_font_handle *face,
                                                const wui_tk_font_window *w,
                                                const wui_tk_cell_metrics *m,
                                                wui_tk_glyph *cells) {
    (void)face;
    (void)w;
    (void)m;
    (void)cells;
    return WUI_TK_FONT_RUN_UNAVAILABLE;
}

const wui_tk_cell_font_backend wui_tk_cell_backend_dwrite = {
    .name = "directwrite",
    .init = dw_cell_init,
    .destroy = dw_cell_destroy,
    .thread_attach = NULL,
    .thread_detach = NULL,
    .open = dw_cell_open,
    .close = dw_cell_close,
    .measure = dw_cell_measure,
    .rasterize_glyph = dw_cell_rasterize,
    .scan_run = NULL,
    .shape_run = dw_cell_shape_run,
    .layout_face = NULL
};

void wui_tk_font_global_set_hint_style(wui_tk_font_hint_style style) {
    (void)style;
}

void wui_tk_font_global_set_aa_mode(wui_tk_font_aa_mode aa) {
    (void)aa;
}

char **wui_tk_font_list_families(size_t *count) {
    if (count) {
        *count = 0u;
    }
    return NULL;
}

#else

const wui_tk_font_backend *wui_tk_font_dwrite_backend(void) {
    return NULL;
}

#endif
