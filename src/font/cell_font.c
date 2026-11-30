/* Cell-font configuration, lifecycle, and single-glyph rasterization entrypoints. */

#define _GNU_SOURCE
#include "font/internal/backend.h"
#include "font/internal/cell_font.h"
#include "font/internal/glyph.h"
#if !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
#  include "font/internal/freetype.h"
#endif

#include <wui_tk/unicode.h>

#include <stdlib.h>
#include <string.h>

_Thread_local wui_tk_cell_metrics wui_tk_font_thread_metrics = {
    .cell_w = (WUI_TK_FONT_DEFAULT_PIXEL_SIZE * 3 + 4) / 5,
    .cell_h = WUI_TK_FONT_DEFAULT_PIXEL_SIZE * 5 / 4,
    .baseline = WUI_TK_FONT_DEFAULT_PIXEL_SIZE,
    .pixel_size = WUI_TK_FONT_DEFAULT_PIXEL_SIZE,
    .ink_rows = 0
};

/* Owned copy of the configured family list and optional dev fonts dir. */
static char *configured_family;
static char *dev_fonts_dir;
static int configured_size_pt = WUI_TK_FONT_DEFAULT_SIZE_PT;
static _Atomic uint64_t font_generation_counter = 1;

/* Test hook: how many more staged family copies fail with an allocation failure.
 * Negative values and zero disable the hook. */
static _Atomic int test_stage_family_fail;

wui_tk_cell_metrics wui_tk_font_thread_cell_metrics(void) {
    return wui_tk_font_thread_metrics;
}

const char *wui_tk_font_get_family(void) {
    return configured_family ? configured_family : WUI_TK_FONT_DEFAULT_FAMILY;
}

void wui_tk_font_set_dev_fonts_dir(const char *dir) {
    char *next = (dir && dir[0] != '\0') ? strdup(dir) : NULL;
    if (dir && dir[0] != '\0' && !next) {
        return;
    }
    char *prev = dev_fonts_dir;
    dev_fonts_dir = next;
    free(prev);
}

const char *wui_tk_font_dev_fonts_dir(void) {
    return dev_fonts_dir;
}

/* Resets g to the cell size of metrics m; a wide style doubles the width. */
static bool reset_glyph(const wui_tk_cell_metrics *m, wui_tk_glyph *g, uint16_t style) {
    if (!g) {
        return false;
    }
    int w = m->cell_w * ((style & WUI_TK_FONT_STYLE_WIDE) ? 2 : 1);
    if (!wui_tk_glyph_reset(g, (unsigned)w, (unsigned)m->cell_h)) {
        return false;
    }
    /* A glyph that does not report a pen advance fills its columns. */
    g->advance = (int16_t)w;
    return true;
}

uint16_t wui_tk_font_instance_weight(const wui_tk_font_instance *fi) {
    return fi ? fi->weight : WUI_TK_FONT_WEIGHT_REGULAR;
}

bool wui_tk_font_instance_monospace(const wui_tk_font_instance *fi) {
    return fi ? !fi->proportional : true;
}

bool wui_tk_font_prefers_emoji(uint32_t cp, uint16_t style) {
    if (style & WUI_TK_FONT_STYLE_EMOJI) {
        return true;
    }
    if (style & WUI_TK_FONT_STYLE_TEXT) {
        return false;
    }
    return wui_tk_unicode_emoji_presentation(cp);
}

bool wui_tk_font_instance_render_glyph(const wui_tk_font_instance *fi, uint32_t cp,
                                        uint16_t style, wui_tk_glyph *g) {
    return wui_tk_font_instance_render_glyph_at(fi, cp, style, 0u, g);
}

bool wui_tk_font_instance_render_glyph_at(const wui_tk_font_instance *fi, uint32_t cp,
                                           uint16_t style, uint8_t phase, wui_tk_glyph *g) {
    if (!fi || !g) {
        return false;
    }
    wui_tk_font_bind_thread(fi);
    style |= wui_tk_instance_base_style(fi);
    if (!reset_glyph(&fi->m, g, style)) {
        return false;
    }
    if (cp <= (uint32_t)' ') {
        return true;
    }

    uint32_t cps[WUI_TK_GRAPHEME_MAX_LEN];
    int len = wui_tk_glyph_intern_expand(cp, cps, WUI_TK_GRAPHEME_MAX_LEN);

    uint32_t base = cps[0];
    if (wui_tk_grapheme_regional_indicator(base) && !(style & WUI_TK_FONT_STYLE_EMOJI)) {
        base = (uint32_t)'A' + (base - 0x1F1E6u);
    }
    /* A cell symbol and the 5x7 fallback belong to the cell path, so only a
     * monospace instance uses them. */
    bool cell_aligned = !fi->proportional;
    if (cell_aligned && wui_tk_draw_cell_aligned_symbol(base, g)) {
        return true;
    }

    uint32_t target = len > 1 ? cp : base;

    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (fi->face && be->rasterize_glyph &&
        be->rasterize_glyph(fi->face, target, style, phase, &fi->m, g)) {
        return true;
    }

    if (!reset_glyph(&fi->m, g, style)) {
        return false;
    }
    if (!cell_aligned) {
        /* Leave the glyph empty. It keeps its advance. */
        return true;
    }
    if (base < 128u) {
        wui_tk_glyph_render_5x7(base, g);
        return true;
    }
    wui_tk_glyph_render_unknown_box(g);
    return true;
}

bool wui_tk_font_backend_init(void) {
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    return be->init ? be->init() : true;
}

void wui_tk_font_backend_shutdown(void) {
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (be->destroy) {
        be->destroy();
    }
    atomic_fetch_add_explicit(&font_generation_counter, 1u, memory_order_relaxed);
}

bool wui_tk_font_thread_attach(void) {
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    return be->thread_attach ? be->thread_attach() : true;
}

void wui_tk_font_thread_detach(void) {
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (be->thread_detach) {
        be->thread_detach();
    }
}

void wui_tk_font_set_family_owned(char *owned) {
    char *prev = configured_family;
    configured_family = owned;
    free(prev);
#if !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
    wui_tk_ft_reload_family(wui_tk_font_get_family());
#endif
    atomic_fetch_add_explicit(&font_generation_counter, 1u, memory_order_relaxed);
}

char *wui_tk_font_stage_family(const char *name) {
    if (atomic_load_explicit(&test_stage_family_fail, memory_order_relaxed) > 0) {
        atomic_fetch_sub_explicit(&test_stage_family_fail, 1u, memory_order_relaxed);
        return NULL;
    }
    return strdup(name ? name : "");
}

void wui_tk_font_test_stage_family_fail(int count) {
    atomic_store_explicit(&test_stage_family_fail, count, memory_order_relaxed);
}

void wui_tk_font_set_family(const char *name) {
    char *next = wui_tk_font_stage_family(name && name[0] ? name : WUI_TK_FONT_DEFAULT_FAMILY);
    if (!next) {
        return;
    }
    wui_tk_font_set_family_owned(next);
}

bool wui_tk_cell_font_register_file(const char *path) {
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (!be->register_file || !be->register_file(path)) {
        return false;
    }
    /* The configured family list can now resolve to the registered file, so
     * the family set reloads and every instance rebuilds at the next frame. */
#if !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
    wui_tk_ft_reload_family(wui_tk_font_get_family());
#endif
    atomic_fetch_add_explicit(&font_generation_counter, 1u, memory_order_relaxed);
    return true;
}

wui_tk_status wui_tk_cell_font_register_dir(const char *path) {
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (!be || !be->register_dir) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    bool changed = false;
    wui_tk_status st = be->register_dir(path, &changed);
    if (changed) {
        /* The registered faces extend the configured family list, so the family set
         * reloads and every instance rebuilds at the next frame. */
#if !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
        wui_tk_ft_reload_family(wui_tk_font_get_family());
#endif
        atomic_fetch_add_explicit(&font_generation_counter, 1u, memory_order_relaxed);
    }
    return st;
}

void wui_tk_font_set_configured_size(int size_pt) {
    configured_size_pt = size_pt;
}

int wui_tk_font_configured_size(void) {
    return configured_size_pt;
}

uint64_t wui_tk_font_generation(void) {
    return atomic_load_explicit(&font_generation_counter, memory_order_acquire);
}

void wui_tk_font_bump_generation(void) {
    atomic_fetch_add_explicit(&font_generation_counter, 1u, memory_order_relaxed);
}

int wui_tk_font_size_px(wui_tk_font_size size) {
    wui_tk_font_size r = wui_tk_font_size_resolve(size);
    int64_t px = ((int64_t)WUI_TK_FONT_PT_TO_PX(r.pt) * (int64_t)r.scale_120 + 60) / 120;
    if (px < 1) {
        px = 1;
    }
    if (px > UINT16_MAX / 4) {
        px = UINT16_MAX / 4;
    }
    return (int)px;
}

bool wui_tk_cell_font_measure_desc(const wui_tk_font_instance_desc *desc,
                                   wui_tk_cell_metrics *out) {
    if (!desc) {
        return false;
    }
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    wui_tk_cell_font_handle *face = be->open ? be->open(desc) : NULL;
    if (!face) {
        return false;
    }
    bool ok = be->measure ? be->measure(face, out) : false;
    if (be->close) {
        be->close(face);
    }
    return ok;
}

void wui_tk_font_thread_metrics_set(const wui_tk_cell_metrics *m) {
    wui_tk_font_thread_metrics = *m;
}

#if !defined(WUI_TK_USE_CORETEXT)
void wui_tk_font_set_smoothing(bool enabled) {
    (void)enabled;
}
#endif

#if defined(WUI_TK_USE_CORETEXT) || defined(WUI_TK_USE_DIRECTWRITE)
void wui_tk_cell_face_activate(const wui_tk_cell_metrics *m) {
    if (m) {
        wui_tk_font_thread_metrics_set(m);
    }
}
#endif
