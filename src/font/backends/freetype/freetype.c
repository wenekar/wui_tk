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
    int pixel_size;
    bool monospace;
};

char **wui_tk_font_list_families(size_t *count) {
    if (!count) {
        return NULL;
    }
    *count = 0u;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!wui_tk_ft_fc_pin()) {
        return NULL;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc) {
        wui_tk_ft_fc_unpin();
        return NULL;
    }
    wui_tk_ft_fc_query_lock();
    FcPattern *pattern = fc->FcPatternCreate();
    FcObjectSet *objects = fc->FcObjectSetCreate();
    if (objects && !fc->FcObjectSetAdd(objects, "family")) {
        fc->FcObjectSetDestroy(objects);
        objects = NULL;
    }
    FcFontSet *fonts = (pattern && objects) ? fc->FcFontList(NULL, pattern, objects) : NULL;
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
    wui_tk_ft_fc_unpin();
    if (!ok) {
        for (size_t i = 0u; i < *count; i++) {
            free(names[i]);
        }
        free(names);
        names = NULL;
        *count = 0u;
    }
    return names;
#else
    return NULL;
#endif
}

static _Thread_local unsigned synced_epoch = 0u;
/* Carries the coverage mask from ft_backend_scan_run() to ft_shape_run() on a
 * run cache miss so wui_tk_ft_scan_run() runs once per window. */
static _Thread_local struct {
    const uint32_t *cps;
    uint64_t cfg_and;
    int len;
    uint16_t style;
    unsigned epoch;
} last_scan;

static const char *env_first(const char *a, const char *b) {
    const char *v = getenv(a);
    return v ? v : getenv(b);
}

static bool ft_fit_coverable(const uint32_t *cps, int len, uint16_t flags,
                             bool emoji, uint8_t phase, wui_tk_glyph *g) {
    if (!wui_tk_ft_run_coverable(cps, len)) {
        return false;
    }
    wui_tk_font_face_query q = WUI_TK_FONT_FACE_QUERY(cps[0], emoji);
    wui_tk_ft_shaped_run run;
    int i;
    while ((i = wui_tk_ft_next_face_covering(&q, cps, len)) >= 0) {
        if (wui_tk_ft_shape(i, cps, len, flags, 0u, &run) != WUI_TK_FONT_SHAPE_UNAVAILABLE &&
            wui_tk_ft_fit_single(&run, phase, g)) {
            return true;
        }
    }
    return false;
}

static bool ft_new_library(void) {
    if (FT_Init_FreeType(&wui_tk_ft_lib) != 0) {
        return false;
    }
    FT_Bool no_darken = 1;
    FT_Property_Set(wui_tk_ft_lib, "cff", "no-stem-darkening", &no_darken);
    FT_Property_Set(wui_tk_ft_lib, "type1", "no-stem-darkening", &no_darken);
    FT_Property_Set(wui_tk_ft_lib, "t1cid", "no-stem-darkening", &no_darken);
    FT_Property_Set(wui_tk_ft_lib, "autofit", "no-stem-darkening", &no_darken);
    wui_tk_font_hinting_init_library(wui_tk_ft_lib);
    return true;
}

static bool ft_init(void) {
    if (wui_tk_ft_lib) {
        return true;
    }
    if (!ft_new_library()) {
        return false;
    }
    bool pinned = wui_tk_ft_fc_pin();
    if (wui_tk_font_hinting_has_auto_axis()) {
        wui_tk_ft_apply_hinting();
    }
    wui_tk_ft_reload_family(wui_tk_font_get_family());
    if (pinned) {
        wui_tk_ft_fc_unpin();
    }
    return true;
}

static char *active_family;
static bool cell_mode = true;

bool wui_tk_ft_cell_mode(void) {
    return cell_mode;
}

static const char *family_or_default(const char *list) {
    return (list && list[0]) ? list : wui_tk_font_get_family();
}

bool wui_tk_ft_family_ensure(const char *family_list) {
    const char *want = family_or_default(family_list);
    if (active_family && strcmp(active_family, want) == 0) {
        return true;
    }
    wui_tk_ft_reload_family(want);
    return active_family && strcmp(active_family, want) == 0;
}

void wui_tk_ft_reload_family(const char *family_list) {
    if (!wui_tk_ft_lib) {
        return;
    }
    const char *want = family_or_default(family_list);
    char *next = strdup(want);
    if (!next) {
        return;
    }
    free(active_family);
    active_family = next;
    bool pinned = wui_tk_ft_fc_pin();
    last_scan.cps = NULL;
    wui_tk_ft_shape_thread_reset();
    wui_tk_ft_fallback_destroy();
    wui_tk_ft_release_all_faces();
    wui_tk_ft_fallback_coverage_reset();
    wui_tk_ft_load_named_face(want);
    if (!wui_tk_ft_num_faces) wui_tk_ft_load_named_face(FT_LAST_RESORT_FAMILY);
    if (!wui_tk_ft_num_faces) wui_tk_ft_load_named_face("monospace");
#ifdef __APPLE__
    if (!wui_tk_ft_num_faces) wui_tk_ft_load_named_face("/System/Library/Fonts/Menlo.ttc");
#endif
    if (wui_tk_ft_num_faces) {
        int px = wui_tk_font_size_px((wui_tk_font_size){0});
        wui_tk_ft_size_face(wui_tk_ft_faces[0].styles[0], px);
        wui_tk_ft_faces[0].applied_px = px;
        wui_tk_cell_metrics m = wui_tk_ft_measure_cell(wui_tk_ft_faces[0].styles[0], px, true);
        wui_tk_font_thread_metrics_set(&m);
    }

    const char *unicode_env = env_first("WUI_TK_ALL_UNICODE", "WUI_TK_ALL_UNICODE_FONT");
    wui_tk_ft_load_named_face(unicode_env);
    wui_tk_ft_defer_named_face("Noto Color Emoji");
    wui_tk_ft_face_snapshot_configured();
    wui_tk_ft_build_cfg_usable();
    synced_epoch = atomic_fetch_add_explicit(&wui_tk_ft_sync_epoch, 1u,
                                             memory_order_release) + 1u;
    if (pinned) {
        wui_tk_ft_fc_unpin();
    }
}

static void ft_destroy(void) {
    if (!wui_tk_ft_lib && !wui_tk_ft_shape_buffer_live() && !wui_tk_ft_num_faces &&
        !wui_tk_ft_fallback_ready() &&
        !atomic_load_explicit(&wui_tk_ft_fc_ready, memory_order_relaxed) &&
        !wui_tk_ft_app_fonts_retained()) {
        return;
    }
    last_scan.cps = NULL;
    wui_tk_ft_shape_thread_reset();
    wui_tk_ft_face_stamp = 0u;
    wui_tk_ft_fallback_destroy();
    wui_tk_ft_fallback_coverage_reset();
    wui_tk_ft_release_all_faces();
    wui_tk_ft_faces_release_table();
    wui_tk_ft_face_cfg_specs_destroy();

    if (wui_tk_ft_lib) {
        FT_Done_FreeType(wui_tk_ft_lib);
        wui_tk_ft_lib = NULL;
    }
    wui_tk_ft_fc_fini();
    free(active_family);
    active_family = NULL;
    synced_epoch = 0u;
    atomic_fetch_add_explicit(&wui_tk_ft_sync_epoch, 1u, memory_order_release);
}

static bool ft_thread_attach(void) {
    unsigned e = atomic_load_explicit(&wui_tk_ft_sync_epoch, memory_order_acquire);
    if (wui_tk_ft_lib && synced_epoch == e) {
        return true;
    }
    last_scan.cps = NULL;
    wui_tk_ft_release_all_faces();
    wui_tk_ft_shape_thread_reset();
    wui_tk_ft_fallback_thread_reset();
    if (wui_tk_ft_lib) {
        FT_Done_FreeType(wui_tk_ft_lib);
    }
    wui_tk_ft_lib = NULL;
    if (!ft_new_library()) {
        return false;
    }
    wui_tk_ft_face_reload_configured();
    if (!wui_tk_ft_num_faces) {
        wui_tk_ft_faces_release_table();
        FT_Done_FreeType(wui_tk_ft_lib);
        wui_tk_ft_lib = NULL;
        synced_epoch = 0u;
        return false;
    }
    synced_epoch = e;
    return true;
}

static void ft_thread_detach(void) {
    last_scan.cps = NULL;
    wui_tk_ft_release_all_faces();
    wui_tk_ft_faces_release_table();
    wui_tk_ft_shape_thread_reset();
    wui_tk_ft_face_stamp = 0u;
    wui_tk_ft_fallback_thread_reset();
    if (wui_tk_ft_lib) {
        FT_Done_FreeType(wui_tk_ft_lib);
        wui_tk_ft_lib = NULL;
    }
    synced_epoch = 0u;
}

static bool ft_thread_ready(void) {
    unsigned e = atomic_load_explicit(&wui_tk_ft_sync_epoch, memory_order_acquire);
    if (wui_tk_ft_lib && synced_epoch == e) {
        return true;
    }
    return ft_thread_attach();
}

static wui_tk_cell_font_handle *ft_face_open(const wui_tk_font_instance_desc *desc) {
    if (!desc || !ft_thread_ready()) {
        return NULL;
    }
    if (!wui_tk_ft_family_ensure(desc->family_list)) {
        return NULL;
    }
    wui_tk_cell_font_handle *face = (wui_tk_cell_font_handle *)calloc(1u, sizeof(*face));
    if (!face) {
        return NULL;
    }
    face->pixel_size = wui_tk_font_size_px(desc->size);
    face->monospace = !desc->proportional;
    cell_mode = !desc->proportional;
    return face;
}

static void ft_face_close(wui_tk_cell_font_handle *face) {
    free(face);
}

static bool ft_face_metrics(wui_tk_cell_font_handle *face, wui_tk_cell_metrics *out) {
    if (!face || !out) {
        return false;
    }
    if (!ft_thread_ready() || !wui_tk_ft_num_faces) {
        return false;
    }
    wui_tk_ft_ensure_primary_face(0);
    if (!wui_tk_ft_faces[0].styles[0]) {
        return false;
    }

    wui_tk_ft_size_faces(face->pixel_size);
    wui_tk_cell_metrics m = wui_tk_ft_measure_cell(wui_tk_ft_faces[0].styles[0],
                                                   face->pixel_size, face->monospace);
    m.pixel_size = face->pixel_size;
    wui_tk_font_thread_metrics_set(&m);
    *out = m;
    return true;
}

static bool ft_rasterize_glyph(wui_tk_cell_font_handle *face, uint32_t codepoint,
                               uint16_t style, uint8_t phase,
                               const wui_tk_cell_metrics *m, wui_tk_glyph *out) {
    if (!ft_thread_ready()) {
        return false;
    }
    wui_tk_ft_cell_aligned = !face || face->monospace;
    wui_tk_cell_face_activate(m);

    uint32_t cps[WUI_TK_GRAPHEME_MAX_LEN];
    int len = wui_tk_glyph_intern_expand(codepoint, cps, WUI_TK_GRAPHEME_MAX_LEN);
    if (len > 1) {
        bool emoji = wui_tk_font_prefers_emoji(cps[0], style) ||
                     wui_tk_font_prefers_emoji(cps[len - 1], style);
        if (ft_fit_coverable(cps, len, style, emoji, phase, out)) {
            return true;
        }
    }

    return ft_fit_coverable(&codepoint, 1, style,
                            wui_tk_font_prefers_emoji(codepoint, style), phase, out);
}

static bool core_unchanged(const wui_tk_ft_shaped_run *run, const wui_tk_font_window *w) {
    FT_Face ft = wui_tk_ft_faces[run->slot].styles[run->variant];
    if (!ft) {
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
        if (__builtin_expect(cp < 128u, 1)) {
            if (__builtin_expect(!ascii_gid, 0)) {
                ascii_gid = wui_tk_ft_ascii_gids(
                    run->slot, (wui_tk_font_variant)run->variant, ft);
            }
            gid = ascii_gid[cp];
        } else {
            gid = (uint32_t)FT_Get_Char_Index(ft, cp);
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
    (void)face;
    if (!ft_thread_ready()) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    wui_tk_cell_face_activate(m);
    const uint32_t *cps = w->cps;
    int len = w->len;
    uint16_t style = w->style;

    uint16_t vstyle = style & WUI_TK_FONT_STYLE_VARIANT_MASK;
    uint64_t cfg_and;
    if (last_scan.cps == cps && last_scan.len == len &&
        last_scan.style == vstyle && last_scan.epoch == synced_epoch) {
        cfg_and = last_scan.cfg_and;
        last_scan.cps = NULL;
    } else {
        last_scan.cps = NULL;
        int dead_at = -1;
        cfg_and = wui_tk_ft_scan_run(cps, len, vstyle, NULL, &dead_at);
        if (dead_at >= 0) {
            return WUI_TK_FONT_RUN_UNAVAILABLE;
        }
    }

    wui_tk_font_face_query q = WUI_TK_FONT_FACE_QUERY(cps[0], false);
    q.cfg_mask = cfg_and;
    if (!cfg_and && !wui_tk_ft_fallback_run_covered(cps, len)) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }

    bool retry_suffix = false;
    wui_tk_ft_shaped_run run;
    int i;
    while ((i = wui_tk_ft_next_face_for_run(&q, cps, len, style)) >= 0) {
        if (wui_tk_ft_faces[i].is_emoji) {
            continue;
        }
        if (q.vfail) {
            retry_suffix = true;
        }
        wui_tk_font_shape_result r = wui_tk_ft_shape(i, cps, len, style, w->script, &run);
        if (r == WUI_TK_FONT_SHAPE_UNAVAILABLE) {
            retry_suffix = true;
            continue;
        }
        if (r == WUI_TK_FONT_SHAPE_NO_SUBST || core_unchanged(&run, w)) {
            return retry_suffix ? WUI_TK_FONT_RUN_UNAVAILABLE : WUI_TK_FONT_RUN_UNCHANGED;
        }
        keep_core(&run, w);
        if (run.count && wui_tk_ft_fit_cells(&run, w->core_len, cells)) {
            return WUI_TK_FONT_RUN_SHAPED;
        }
        retry_suffix = true;
    }
    return WUI_TK_FONT_RUN_UNAVAILABLE;
}

static uint64_t ft_backend_scan_run(const uint32_t *cps, int len, uint16_t style,
                                    uint64_t *hash, int *dead_at) {
    last_scan.cps = NULL;
    if (ft_thread_ready()) {
        int dead = -1;
        uint64_t cfg_and = wui_tk_ft_scan_run(cps, len, style, hash, &dead);
        if (dead_at) {
            *dead_at = dead;
        }
        if (dead < 0) {
            last_scan.cps = cps;
            last_scan.cfg_and = cfg_and;
            last_scan.len = len;
            last_scan.style = style;
            last_scan.epoch = synced_epoch;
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
    (void)face;
    if (!ft_thread_ready() || !wui_tk_ft_num_faces) {
        return NULL;
    }
    wui_tk_ft_ensure_primary_face(0);
    wui_tk_font_variant want = wui_tk_font_variant_of(style);
    if (want) {
        wui_tk_ft_ensure_styled_face(0, want);
    }
    FT_Face ft = wui_tk_ft_faces[0].styles[want]
        ? wui_tk_ft_faces[0].styles[want]
        : wui_tk_ft_faces[0].styles[0];
    return ft ? hb_ft_face_create_referenced(ft) : NULL;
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
