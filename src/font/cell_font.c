/* Cell-font configuration, lifecycle, and single-glyph rasterization entrypoints. */

#define _GNU_SOURCE
#include "font/internal/backend.h"
#include "font/internal/cell_font.h"
#include "font/internal/glyph.h"
#include "font/internal/session.h"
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

wui_tk_cell_metrics wui_tk_font_thread_cell_metrics(void) {
    return wui_tk_font_thread_metrics;
}

const char *wui_tk_font_get_family(const wui_tk_font_session *session) {
    return (session && session->configured_family)
        ? session->configured_family : WUI_TK_FONT_DEFAULT_FAMILY;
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
    int len = wui_tk_glyph_intern_expand(fi->session, cp, cps, WUI_TK_GRAPHEME_MAX_LEN);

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

bool wui_tk_font_backend_init(wui_tk_font_session *session) {
    if (!session) {
        return false;
    }
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    return be->init ? be->init(session) : true;
}

void wui_tk_font_backend_shutdown(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (be->destroy) {
        be->destroy(session);
    }
    atomic_fetch_add_explicit(&session->generation, 1u, memory_order_relaxed);
}

bool wui_tk_font_thread_attach(wui_tk_font_session *session) {
    if (!session) {
        return true;
    }
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    return be->thread_attach ? be->thread_attach(session) : true;
}

void wui_tk_font_thread_detach(void) {
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (be->thread_detach) {
        be->thread_detach();
    }
}

void wui_tk_font_set_family_owned(wui_tk_font_session *session, char *owned) {
    if (!session) {
        free(owned);
        return;
    }
    char *prev = session->configured_family;
    session->configured_family = owned;
    free(prev);
#if !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
    wui_tk_ft_reload_family(session, wui_tk_font_get_family(session));
#endif
    atomic_fetch_add_explicit(&session->generation, 1u, memory_order_relaxed);
}

char *wui_tk_font_stage_family(wui_tk_font_session *session, const char *name) {
    if (session &&
        atomic_load_explicit(&session->test_stage_family_fail, memory_order_relaxed) > 0) {
        atomic_fetch_sub_explicit(&session->test_stage_family_fail, 1u, memory_order_relaxed);
        return NULL;
    }
    return strdup(name ? name : "");
}

void wui_tk_font_test_stage_family_fail(wui_tk_font_session *session, int count) {
    if (!session) {
        return;
    }
    atomic_store_explicit(&session->test_stage_family_fail, count, memory_order_relaxed);
}

void wui_tk_font_set_family(wui_tk_font_session *session, const char *name) {
    if (!session) {
        return;
    }
    char *next = wui_tk_font_stage_family(
        session, name && name[0] ? name : WUI_TK_FONT_DEFAULT_FAMILY);
    if (!next) {
        return;
    }
    wui_tk_font_set_family_owned(session, next);
}

bool wui_tk_cell_font_register_file(wui_tk_font_session *session, const char *path) {
    if (!session) {
        return false;
    }
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (!be->register_file || !be->register_file(session, path)) {
        return false;
    }
    /* The configured family list can now resolve to the registered file, so
     * the family set reloads and every instance rebuilds at the next frame. */
#if !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
    wui_tk_ft_reload_family(session, wui_tk_font_get_family(session));
#endif
    atomic_fetch_add_explicit(&session->generation, 1u, memory_order_relaxed);
    return true;
}

wui_tk_status wui_tk_cell_font_register_dir(wui_tk_font_session *session, const char *path) {
    if (!session) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (!be || !be->register_dir) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    bool changed = false;
    wui_tk_status st = be->register_dir(session, path, &changed);
    if (changed) {
        /* The registered faces extend the configured family list, so the family set
         * reloads and every instance rebuilds at the next frame. */
#if !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
        wui_tk_ft_reload_family(session, wui_tk_font_get_family(session));
#endif
        atomic_fetch_add_explicit(&session->generation, 1u, memory_order_relaxed);
    }
    return st;
}

void wui_tk_font_set_configured_size(wui_tk_font_session *session, int size_pt) {
    if (!session) {
        return;
    }
    session->configured_size_pt = size_pt;
}

int wui_tk_font_configured_size(const wui_tk_font_session *session) {
    return session ? session->configured_size_pt : WUI_TK_FONT_DEFAULT_SIZE_PT;
}

uint64_t wui_tk_font_generation(const wui_tk_font_session *session) {
    return session ? atomic_load_explicit(&session->generation, memory_order_acquire) : 0u;
}

void wui_tk_font_bump_generation(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    atomic_fetch_add_explicit(&session->generation, 1u, memory_order_relaxed);
}

int wui_tk_font_size_px(const wui_tk_font_session *session, wui_tk_font_size size) {
    wui_tk_font_size r = wui_tk_font_size_resolve(session, size);
    int64_t px = ((int64_t)WUI_TK_FONT_PT_TO_PX(r.pt) * (int64_t)r.scale_120 + 60) / 120;
    if (px < 1) {
        px = 1;
    }
    if (px > UINT16_MAX / 4) {
        px = UINT16_MAX / 4;
    }
    return (int)px;
}

bool wui_tk_cell_font_measure_desc(wui_tk_font_session *session,
                                   const wui_tk_font_instance_desc *desc,
                                   wui_tk_cell_metrics *out) {
    if (!session || !desc) {
        return false;
    }
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    wui_tk_cell_font_handle *face = be->open ? be->open(session, desc) : NULL;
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
void wui_tk_font_set_smoothing(wui_tk_font_session *session, bool enabled) {
    (void)session;
    (void)enabled;
}
#endif

#if defined(WUI_TK_USE_CORETEXT) || defined(WUI_TK_USE_DIRECTWRITE)
void wui_tk_cell_face_activate(wui_tk_font_session *session, const wui_tk_cell_metrics *m) {
    (void)session;
    if (m) {
        wui_tk_font_thread_metrics_set(m);
    }
}
#endif
