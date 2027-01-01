/* FreeType cell-font backend vtable and system family enumeration. */

#define _GNU_SOURCE
#include "font/internal/backend.h"
#include "font/internal/freetype.h"

#include <wui_tk/str.h>
#include <wui_tk/unicode.h>

#include <hb-ft.h>
#include FT_MODULE_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FT_LAST_RESORT_FAMILY
#  define FT_LAST_RESORT_FAMILY "JetBrainsMono Nerd Font,JetBrainsMono,JetBrains Mono"
#endif

struct wui_tk_cell_font_handle {
    wui_tk_font_session *session;
    int pixel_size;
    bool monospace;
};

char **wui_tk_font_list_families(wui_tk_font_session *session, size_t *count) {
    if (!count) {
        return NULL;
    }
    *count = 0u;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!session || !wui_tk_ft_fc_pin(session)) {
        return NULL;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    FcConfig *cfg = wui_tk_ft_fc_config(session);
    if (!fc || !cfg) {
        wui_tk_ft_fc_unpin(session);
        return NULL;
    }
    wui_tk_ft_fc_query_lock();
    FcPattern *pattern = fc->FcPatternCreate();
    FcObjectSet *objects = fc->FcObjectSetCreate();
    if (objects && !fc->FcObjectSetAdd(objects, "family")) {
        fc->FcObjectSetDestroy(objects);
        objects = NULL;
    }
    FcFontSet *fonts = (pattern && objects) ? fc->FcFontList(cfg, pattern, objects) : NULL;
    char **names = fonts ? (char **)calloc((size_t)fonts->nfont + 1u, sizeof(*names)) : NULL;
    bool ok = names != NULL;
    for (int i = 0; ok && i < fonts->nfont; i++) {
        FcChar8 *family = NULL;
        if (fc->FcPatternGetString(fonts->fonts[i], "family", 0, &family) != WUI_TK_FC_RESULT_MATCH ||
            !family) {
            continue;
        }
        bool duplicate = false;
        for (size_t j = 0u; j < *count; j++) {
            if (strcmp(names[j], (const char *)family) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }
        names[*count] = strdup((const char *)family);
        if (!names[*count]) {
            ok = false;
        } else {
            (*count)++;
        }
    }
    if (fonts) fc->FcFontSetDestroy(fonts);
    if (objects) fc->FcObjectSetDestroy(objects);
    if (pattern) fc->FcPatternDestroy(pattern);
    wui_tk_ft_fc_query_unlock();
    wui_tk_ft_fc_unpin(session);
    if (!ok) {
        for (size_t i = 0u; i < *count; i++) {
            free(names[i]);
        }
        free(names);
        names = NULL;
        *count = 0u;
    }
    return names;
#elif defined(_WIN32)
    return wui_tk_ft_dw_list_families(session, count);
#else
    (void)session;
    return NULL;
#endif
}

static const char *env_first(const char *a, const char *b) {
    const char *v = getenv(a);
    return v ? v : getenv(b);
}

static bool ft_fit_coverable(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                             wui_tk_ft_tls_slot *ts, const uint32_t *cps, int len,
                             uint16_t flags, bool emoji, uint8_t phase, wui_tk_glyph *g) {
    if (!wui_tk_ft_run_coverable(session, ft, ts, cps, len)) {
        return false;
    }
    wui_tk_font_face_query q = WUI_TK_FONT_FACE_QUERY(cps[0], emoji);
    wui_tk_ft_shaped_run run;
    int i;
    while ((i = wui_tk_ft_next_face_covering(session, ft, ts, &q, cps, len)) >= 0) {
        if (wui_tk_ft_shape(session, ft, ts, i, cps, len, flags, 0u, &run) !=
                WUI_TK_FONT_SHAPE_UNAVAILABLE &&
            wui_tk_ft_fit_single(session, ts, &run, phase, g)) {
            return true;
        }
    }
    return false;
}

static bool ft_new_library(const wui_tk_font_session *session, wui_tk_ft_tls_slot *ts) {
    if (FT_Init_FreeType(&ts->ft_lib) != 0) {
        return false;
    }
    FT_Bool no_darken = 1;
    FT_Property_Set(ts->ft_lib, "cff", "no-stem-darkening", &no_darken);
    FT_Property_Set(ts->ft_lib, "type1", "no-stem-darkening", &no_darken);
    FT_Property_Set(ts->ft_lib, "t1cid", "no-stem-darkening", &no_darken);
    FT_Property_Set(ts->ft_lib, "autofit", "no-stem-darkening", &no_darken);
    wui_tk_font_hinting_init_library(session, ts->ft_lib);
    return true;
}

static bool ft_thread_attach(wui_tk_font_session *session);

static wui_tk_ft_tls_slot *ft_thread_ready(wui_tk_font_session *session) {
    if (!session) {
        return NULL;
    }
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    if (!ft || !ft->initialized) {
        return NULL;
    }
    unsigned e = atomic_load_explicit(&ft->sync_epoch, memory_order_acquire);
    wui_tk_ft_tls_slot *ts = wui_tk_ft_tls_find(session->id);
    if (ts && ts->ft_lib && ts->synced_epoch == e) {
        return ts;
    }
    if (!ft_thread_attach(session)) {
        return NULL;
    }
    return wui_tk_ft_tls_find(session->id);
}

static bool ft_init(wui_tk_font_session *session) {
    if (!session) {
        return false;
    }
    struct wui_tk_ft_session *ft = wui_tk_ft_session_ensure(session);
    if (!ft) {
        return false;
    }
    if (ft->initialized) {
        return ft_thread_ready(session) != NULL;
    }
    wui_tk_ft_tls_slot *ts = wui_tk_ft_tls_get(session->id);
    if (!ts) {
        return false;
    }
    if (!ts->ft_lib && !ft_new_library(session, ts)) {
        return false;
    }
    ft->initialized = true;
    bool pinned = wui_tk_ft_fc_pin(session);
    if (wui_tk_font_hinting_has_auto_axis(session)) {
        wui_tk_ft_apply_hinting(session);
    }
    wui_tk_ft_reload_family(session, wui_tk_font_get_family(session));
    if (pinned) {
        wui_tk_ft_fc_unpin(session);
    }
    return true;
}

bool wui_tk_ft_cell_mode(const struct wui_tk_ft_session *ft) {
    return ft ? ft->cell_mode : true;
}

static const char *family_or_default(const wui_tk_font_session *session, const char *list) {
    return (list && list[0]) ? list : wui_tk_font_get_family(session);
}

bool wui_tk_ft_family_ensure(wui_tk_font_session *session, const char *family_list) {
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    if (!ft) {
        return false;
    }
    const char *want = family_or_default(session, family_list);
    if (ft->active_family && strcmp(ft->active_family, want) == 0) {
        return true;
    }
    wui_tk_ft_reload_family(session, want);
    return ft->active_family && strcmp(ft->active_family, want) == 0;
}

void wui_tk_ft_reload_family(wui_tk_font_session *session, const char *family_list) {
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    if (!ft || !ft->initialized) {
        return;
    }
    wui_tk_ft_tls_slot *ts = wui_tk_ft_tls_get(session->id);
    if (!ts) {
        return;
    }
    if (!ts->ft_lib && !ft_new_library(session, ts)) {
        return;
    }
    const char *want = family_or_default(session, family_list);
    char *next = strdup(want);
    if (!next) {
        return;
    }
    free(ft->active_family);
    ft->active_family = next;
    bool pinned = wui_tk_ft_fc_pin(session);
    ts->last_scan.cps = NULL;
    wui_tk_ft_shape_slot_reset(ts);
    wui_tk_ft_fallback_destroy(ft);
    wui_tk_ft_fallback_slot_reset(ts);
    wui_tk_ft_release_all_faces(ts);
    wui_tk_ft_fallback_coverage_reset(ft, ts);
    wui_tk_ft_load_named_face(session, ft, ts, want);
    if (!ts->num_faces) wui_tk_ft_load_named_face(session, ft, ts, FT_LAST_RESORT_FAMILY);
    if (!ts->num_faces) wui_tk_ft_load_named_face(session, ft, ts, "monospace");
#ifdef __APPLE__
    if (!ts->num_faces) wui_tk_ft_load_named_face(session, ft, ts, "/System/Library/Fonts/Menlo.ttc");
#endif
    if (ts->num_faces) {
        int px = wui_tk_font_size_px(session, (wui_tk_font_size){0});
        wui_tk_ft_size_face(ts->faces[0].styles[0], px);
        ts->faces[0].applied_px = px;
        wui_tk_cell_metrics m = wui_tk_ft_measure_cell(session, ts->faces[0].styles[0], px, true);
        wui_tk_font_thread_metrics_set(&m);
    }

    const char *unicode_env = env_first("WUI_TK_ALL_UNICODE", "WUI_TK_ALL_UNICODE_FONT");
    wui_tk_ft_load_named_face(session, ft, ts, unicode_env);
#ifdef _WIN32
    wui_tk_ft_defer_named_face(session, ft, ts, "Segoe UI Emoji");
    wui_tk_ft_defer_named_face(session, ft, ts, "Segoe UI Symbol");
    wui_tk_ft_defer_named_face(session, ft, ts, "Segoe UI");
#else
    wui_tk_ft_defer_named_face(session, ft, ts, "Noto Color Emoji");
#endif
    wui_tk_ft_face_snapshot_configured(ft, ts);
    wui_tk_ft_build_cfg_usable(ft, ts);
    ts->synced_epoch = atomic_fetch_add_explicit(&ft->sync_epoch, 1u,
                                                 memory_order_release) + 1u;
    if (pinned) {
        wui_tk_ft_fc_unpin(session);
    }
}

static void ft_destroy(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    wui_tk_ft_tls_evict(session->id);
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    if (!ft) {
        return;
    }
    ft->initialized = false;
    wui_tk_ft_fallback_destroy(ft);
    wui_tk_ft_fallback_coverage_reset(ft, NULL);
    wui_tk_ft_face_cfg_specs_destroy(ft);
    wui_tk_ft_fc_fini(ft);
    free(ft->active_family);
    ft->active_family = NULL;
    wui_tk_ft_session_free(session);
}

static bool ft_thread_attach(wui_tk_font_session *session) {
    if (!session) {
        return false;
    }
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    if (!ft || !ft->initialized) {
        return false;
    }
    wui_tk_ft_tls_slot *ts = wui_tk_ft_tls_get(session->id);
    if (!ts) {
        return false;
    }
    unsigned e = atomic_load_explicit(&ft->sync_epoch, memory_order_acquire);
    if (ts->ft_lib && ts->synced_epoch == e) {
        return true;
    }
    ts->last_scan.cps = NULL;
    wui_tk_ft_shape_slot_reset(ts);
    wui_tk_ft_fallback_slot_reset(ts);
    wui_tk_ft_release_all_faces(ts);
    if (ts->ft_lib) {
        FT_Done_FreeType(ts->ft_lib);
        ts->ft_lib = NULL;
    }
    if (!ft_new_library(session, ts)) {
        return false;
    }
    wui_tk_ft_face_reload_configured(ft, ts);
    if (!ts->num_faces) {
        wui_tk_ft_faces_release_table(ts);
        FT_Done_FreeType(ts->ft_lib);
        ts->ft_lib = NULL;
        ts->synced_epoch = 0u;
        return false;
    }
    ts->synced_epoch = e;
    return true;
}

static void ft_thread_detach(void) {
    wui_tk_ft_tls_detach_all();
}

static wui_tk_cell_font_handle *ft_face_open(wui_tk_font_session *session,
                                             const wui_tk_font_instance_desc *desc) {
    if (!session || !desc) {
        return NULL;
    }
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    if (!ft || !ft_thread_ready(session)) {
        return NULL;
    }
    if (!wui_tk_ft_family_ensure(session, desc->family_list)) {
        return NULL;
    }
    wui_tk_cell_font_handle *face = (wui_tk_cell_font_handle *)calloc(1u, sizeof(*face));
    if (!face) {
        return NULL;
    }
    face->session = session;
    face->pixel_size = wui_tk_font_size_px(session, desc->size);
    face->monospace = !desc->proportional;
    ft->cell_mode = !desc->proportional;
    return face;
}

static void ft_face_close(wui_tk_cell_font_handle *face) {
    free(face);
}

static bool ft_face_metrics(wui_tk_cell_font_handle *face, wui_tk_cell_metrics *out) {
    if (!face || !face->session || !out) {
        return false;
    }
    wui_tk_ft_tls_slot *ts = ft_thread_ready(face->session);
    if (!ts || !ts->num_faces) {
        return false;
    }
    wui_tk_ft_ensure_primary_face(ts, 0);
    if (!ts->faces[0].styles[0]) {
        return false;
    }

    wui_tk_ft_size_faces(ts, face->pixel_size);
    wui_tk_cell_metrics m = wui_tk_ft_measure_cell(face->session, ts->faces[0].styles[0],
                                                   face->pixel_size, face->monospace);
    m.pixel_size = face->pixel_size;
    wui_tk_font_thread_metrics_set(&m);
    *out = m;
    return true;
}

static bool ft_rasterize_glyph(wui_tk_cell_font_handle *face, uint32_t codepoint,
                               uint16_t style, uint8_t phase,
                               const wui_tk_cell_metrics *m, wui_tk_glyph *out) {
    if (!face || !face->session) {
        return false;
    }
    wui_tk_font_session *session = face->session;
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    wui_tk_ft_tls_slot *ts = ft_thread_ready(session);
    if (!ft || !ts) {
        return false;
    }
    wui_tk_ft_cell_aligned = face->monospace;
    wui_tk_cell_face_activate(session, m);

    uint32_t cps[WUI_TK_GRAPHEME_MAX_LEN];
    int len = wui_tk_glyph_intern_expand(session, codepoint, cps, WUI_TK_GRAPHEME_MAX_LEN);
    if (len > 1) {
        bool emoji = wui_tk_font_prefers_emoji(cps[0], style) ||
                     wui_tk_font_prefers_emoji(cps[len - 1], style);
        if (ft_fit_coverable(session, ft, ts, cps, len, style, emoji, phase, out)) {
            return true;
        }
    }

    uint32_t fallback_cp = len > 0 ? cps[0] : codepoint;
    return ft_fit_coverable(session, ft, ts, &fallback_cp, 1, style,
                            wui_tk_font_prefers_emoji(fallback_cp, style), phase, out);
}

static bool core_unchanged(wui_tk_ft_tls_slot *ts, const wui_tk_ft_shaped_run *run,
                           const wui_tk_font_window *w) {
    FT_Face ft_face = ts->faces[run->slot].styles[run->variant];
    if (!ft_face) {
        return false;
    }
    const uint32_t *ascii_gid = NULL;
    int seen = 0;
    for (int k = 0; k < run->count; k++) {
        const wui_tk_ft_shaped_glyph *g = &run->glyphs[k];
        int c = (int)g->cluster - w->core;
        if (c < 0 || c >= w->core_len) {
            continue;
        }
        if (g->x_off || g->y_off) {
            return false;
        }
        uint32_t cp = w->cps[g->cluster];
        uint32_t gid;
        if (WUI_TK_EXPECT(cp < 128u, 1)) {
            if (WUI_TK_EXPECT(!ascii_gid, 0)) {
                ascii_gid = wui_tk_ft_ascii_gids(
                    ts, run->slot, (wui_tk_font_variant)run->variant, ft_face);
            }
            gid = ascii_gid[cp];
        } else {
            gid = (uint32_t)FT_Get_Char_Index(ft_face, cp);
        }
        if (g->gid != gid) {
            return false;
        }
        seen++;
    }
    return seen == w->core_len;
}

static void keep_core(wui_tk_ft_shaped_run *run, const wui_tk_font_window *w) {
    int n = 0;
    for (int k = 0; k < run->count; k++) {
        wui_tk_ft_shaped_glyph g = run->glyphs[k];
        int c = (int)g.cluster - w->core;
        if (c < 0 || c >= w->core_len) {
            continue;
        }
        g.cluster = (uint16_t)c;
        run->glyphs[n++] = g;
    }
    run->count = n;
}

static wui_tk_font_run_result ft_shape_run(wui_tk_cell_font_handle *face,
                                           const wui_tk_font_window *w,
                                           const wui_tk_cell_metrics *m,
                                           wui_tk_glyph *cells) {
    if (!face || !face->session) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    wui_tk_font_session *session = face->session;
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    wui_tk_ft_tls_slot *ts = ft_thread_ready(session);
    if (!ft || !ts) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    wui_tk_ft_cell_aligned = face->monospace;
    wui_tk_cell_face_activate(session, m);
    const uint32_t *cps = w->cps;
    int len = w->len;
    uint16_t style = w->style;

    uint16_t vstyle = style & WUI_TK_FONT_STYLE_VARIANT_MASK;
    uint64_t cfg_and;
    if (ts->last_scan.cps == cps && ts->last_scan.len == len &&
        ts->last_scan.style == vstyle && ts->last_scan.epoch == ts->synced_epoch) {
        cfg_and = ts->last_scan.cfg_and;
        ts->last_scan.cps = NULL;
    } else {
        ts->last_scan.cps = NULL;
        int dead_at = -1;
        cfg_and = wui_tk_ft_scan_run(session, ft, ts, cps, len, vstyle, NULL, &dead_at);
        if (dead_at >= 0) {
            return WUI_TK_FONT_RUN_UNAVAILABLE;
        }
    }

    wui_tk_font_face_query q = WUI_TK_FONT_FACE_QUERY(cps[0], false);
    q.cfg_mask = cfg_and;
    if (!cfg_and && !wui_tk_ft_fallback_run_covered(session, ft, ts, cps, len)) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }

    bool retry_suffix = false;
    wui_tk_ft_shaped_run run;
    int i;
    while ((i = wui_tk_ft_next_face_for_run(session, ft, ts, &q, cps, len, style)) >= 0) {
        if (ts->faces[i].is_emoji) {
            continue;
        }
        if (q.vfail) {
            retry_suffix = true;
        }
        wui_tk_font_shape_result r = wui_tk_ft_shape(session, ft, ts, i, cps, len, style,
                                                     w->script, &run);
        if (r == WUI_TK_FONT_SHAPE_UNAVAILABLE) {
            retry_suffix = true;
            continue;
        }
        if (r == WUI_TK_FONT_SHAPE_NO_SUBST || core_unchanged(ts, &run, w)) {
            return retry_suffix ? WUI_TK_FONT_RUN_UNAVAILABLE : WUI_TK_FONT_RUN_UNCHANGED;
        }
        keep_core(&run, w);
        if (run.count && wui_tk_ft_fit_cells(session, ts, &run, w->core_len, cells)) {
            return WUI_TK_FONT_RUN_SHAPED;
        }
        retry_suffix = true;
    }
    return WUI_TK_FONT_RUN_UNAVAILABLE;
}

static uint64_t ft_backend_scan_run(wui_tk_font_session *session, const uint32_t *cps,
                                    int len, uint16_t style, uint64_t *hash, int *dead_at) {
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    wui_tk_ft_tls_slot *ts = ft_thread_ready(session);
    if (ft && ts) {
        ts->last_scan.cps = NULL;
        int dead = -1;
        uint64_t cfg_and = wui_tk_ft_scan_run(session, ft, ts, cps, len, style, hash, &dead);
        if (dead_at) {
            *dead_at = dead;
        }
        if (dead < 0) {
            ts->last_scan.cps = cps;
            ts->last_scan.cfg_and = cfg_and;
            ts->last_scan.len = len;
            ts->last_scan.style = style;
            ts->last_scan.epoch = ts->synced_epoch;
        }
        return cfg_and;
    }
    uint64_t h = wui_tk_hash64_step(WUI_TK_HASH64_BASIS, style);
    for (int k = 0; cps && k < len; k++) {
        h = wui_tk_hash64_step(h, cps[k]);
    }
    if (hash) {
        *hash = h;
    }
    if (dead_at) {
        *dead_at = len > 0 ? 0 : -1;
    }
    return 0u;
}

static hb_face_t *ft_layout_face(wui_tk_cell_font_handle *face, uint16_t style) {
    if (!face || !face->session) {
        return NULL;
    }
    wui_tk_font_session *session = face->session;
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    wui_tk_ft_tls_slot *ts = ft_thread_ready(session);
    if (!ft || !ts || !ts->num_faces) {
        return NULL;
    }
    wui_tk_ft_ensure_primary_face(ts, 0);
    wui_tk_font_variant want = wui_tk_font_variant_of(style);
    if (want) {
        wui_tk_ft_ensure_styled_face(session, ft, ts, 0, want);
    }
    FT_Face ft_face = ts->faces[0].styles[want]
        ? ts->faces[0].styles[want]
        : ts->faces[0].styles[0];
    return ft_face ? hb_ft_face_create_referenced(ft_face) : NULL;
}

const wui_tk_cell_font_backend wui_tk_cell_backend_freetype = {
    .name = "freetype",
    .init = ft_init,
    .destroy = ft_destroy,
    .thread_attach = ft_thread_attach,
    .thread_detach = ft_thread_detach,
    .open = ft_face_open,
    .close = ft_face_close,
    .measure = ft_face_metrics,
    .rasterize_glyph = ft_rasterize_glyph,
    .scan_run = ft_backend_scan_run,
    .shape_run = ft_shape_run,
    .layout_face = ft_layout_face,
    .register_file = wui_tk_ft_app_font_add,
    .register_dir = wui_tk_ft_app_dir_add
};
