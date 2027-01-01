/* Public font API: per-session lifecycle, settings, the installed family list, attached
 * fonts, and the text epoch. Each function forwards to the session's cell-font stack,
 * its role-based font system, or both. */

#include "font/internal/cell_font.h"
#include "font/internal/cell_resolver.h"
#include "font/internal/session.h"
#include "font/internal/shared.h"
#include "font/spi/text.h"

#include "wui_tk/font.h"
#include "wui_tk/str.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#  include <strings.h>
#endif

/* Process-unique monotonic identifier generator for font sessions (0 is reserved as unused). */
static _Atomic uint64_t next_session_id = 1u;

wui_tk_status wui_tk_font_new_session(wui_tk_font_session **asession) {
    if (!asession) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    *asession = NULL;
    wui_tk_font_session *session = (wui_tk_font_session *)calloc(1u, sizeof(*session));
    if (!session) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    session->id = atomic_fetch_add_explicit(&next_session_id, 1u, memory_order_relaxed);
    session->applied_hinting = WUI_TK_FONT_HINT_AUTO;
    session->applied_antialias = WUI_TK_FONT_AA_AUTO;
    session->configured_size_pt = WUI_TK_FONT_DEFAULT_SIZE_PT;
    atomic_init(&session->wake_fn, NULL);
    atomic_init(&session->generation, 1u);
    atomic_init(&session->test_stage_family_fail, 0);

    wui_tk_font_mutex_init(&session->intern.mu);
    atomic_init(&session->intern.epoch, 0u);

    atomic_init(&session->cache.parallel, false);
    wui_tk_font_mutex_init(&session->cache.pool_mu);
    for (int k = 0; k < WUI_TK_BUF_KIND_COUNT; k++) {
        atomic_init(&session->cache.global_pool_nonempty[k], false);
    }
    wui_tk_font_mutex_init(&session->cache.retire_mu);
    atomic_init(&session->cache.retire_pending, NULL);
    session->cache.next_instance_id = 1u;

    wui_tk_font_mutex_init(&session->tile.mu);
    atomic_init(&session->tile.default_lut_ready, false);
    atomic_init(&session->tile.default_lut_fg, 0u);
    atomic_init(&session->tile.default_lut_bg, 0u);
    atomic_init(&session->tile.tile_fg, 0xFFFFFFFFu);
    atomic_init(&session->tile.tile_bg, 0xFF1E1E2Eu);

    session->hinting.current_style = WUI_TK_FONT_HINT_AUTO;
    session->hinting.current_aa = WUI_TK_FONT_AA_AUTO;
    session->hinting.lcd_filter = 1; /* FT_LCD_FILTER_DEFAULT */

    wui_tk_font_mutex_init(&session->backend_mu);
#if defined(__APPLE__) && defined(WUI_TK_USE_CORETEXT)
    atomic_init(&session->ct, NULL);
#else
    atomic_init(&session->ft, NULL);
#endif

    *asession = session;
    return WUI_TK_OK;
}

void wui_tk_font_done_session(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    /* Teardown order matters: release retained resolver instances before freeing
     * cache instances, destroy the role-based system so it drops its FcConfig
     * reference before the backend frees the session FcConfig, then tear down the
     * cell backend and session mutexes. */
    wui_tk_grid_font_release_all(session);
    wui_tk_glyph_cache_destroy(session);
    wui_tk_font_shared_system_destroy(session);
    wui_tk_font_backend_shutdown(session);

    free(session->text_damage);
    free(session->configured_family);
    session->configured_family = NULL;
    wui_tk_font_mutex_destroy(&session->intern.mu);
    wui_tk_font_mutex_destroy(&session->cache.pool_mu);
    wui_tk_font_mutex_destroy(&session->cache.retire_mu);
    wui_tk_font_mutex_destroy(&session->tile.mu);
    wui_tk_font_mutex_destroy(&session->backend_mu);
    free(session);
}

wui_tk_font_system *wui_tk_font_shared_system_peek(const wui_tk_font_session *session) {
    return session ? session->role_system : NULL;
}

static void shared_scan_finished(void *userdata) {
    wui_tk_font_session *session = (wui_tk_font_session *)userdata;
    if (!session) {
        return;
    }
    wui_tk_font_wake_fn wake = atomic_load_explicit(&session->wake_fn, memory_order_acquire);
    if (wake) {
        wake();
    }
}

wui_tk_font_system *wui_tk_font_shared_system(wui_tk_font_session *session) {
    if (!session) {
        return NULL;
    }
    if (session->role_system) {
        return session->role_system;
    }
    const wui_tk_font_system_desc desc = {
        .device_pixel_ratio = 1.0f,
        .hint_style = (uint32_t)session->applied_hinting,
        .aa_mode = (uint32_t)session->applied_antialias,
        .session = session,
    };
    session->role_system = wui_tk_font_system_create(&desc);
    if (session->role_system) {
        (void)wui_tk_font_enable_system_fallback(session->role_system, WUI_TK_FONT_REGULAR, 400u);
        (void)wui_tk_font_enable_system_fallback(session->role_system, WUI_TK_FONT_BOLD, 700u);
        (void)wui_tk_font_enable_system_fallback(session->role_system, WUI_TK_FONT_MONO, 400u);
        (void)wui_tk_font_enable_system_fallback(session->role_system, WUI_TK_FONT_MONO_BOLD, 700u);
        /* Resolve fallback faces lazily on first miss instead of spawning a boot scan thread;
         * keep shared_scan_finished wired for callers that opt in to wui_tk_font_start_system_scan(). */
        wui_tk_font_set_scan_wake(session->role_system, shared_scan_finished, session);
    }
    return session->role_system;
}

void wui_tk_font_shared_set_wake(wui_tk_font_session *session, wui_tk_font_wake_fn wake) {
    if (!session) {
        return;
    }
    atomic_store_explicit(&session->wake_fn, wake, memory_order_release);
}

void wui_tk_font_begin_frame(wui_tk_font_session *session, float dpr) {
    if (!session) {
        return;
    }
    wui_tk_font_system *sys = wui_tk_font_shared_system(session);
    if (!sys) {
        return;
    }
    if (dpr > 0.0f) {
        wui_tk_font_system_set_dpr(sys, dpr);
    }
    (void)wui_tk_font_poll_system_scan(sys);
    /* Layout has not started, so no frame holds atlas coordinates that reclaiming would
     * invalidate. */
    (void)wui_tk_font_atlas_begin_frame(sys);
}

bool wui_tk_font_needs_frame(const wui_tk_font_session *session) {
    return wui_tk_font_atlas_frame_pending(wui_tk_font_shared_system_peek(session));
}

void wui_tk_font_shared_system_destroy(wui_tk_font_session *session) {
    if (!session || !session->role_system) {
        return;
    }
    session->retired_epoch += wui_tk_font_system_epoch(session->role_system) +
                              wui_tk_font_fallback_epoch(session->role_system) + 1u;
    wui_tk_font_system_destroy(session->role_system);
    session->role_system = NULL;
}

static bool hint_style_valid(wui_tk_font_hint_style style) {
    return style >= WUI_TK_FONT_HINT_AUTO && style <= WUI_TK_FONT_HINT_FULL;
}

static bool aa_mode_valid(wui_tk_font_aa_mode aa) {
    return aa >= WUI_TK_FONT_AA_AUTO && aa <= WUI_TK_FONT_AA_MONO;
}

wui_tk_status wui_tk_font_set_settings(wui_tk_font_session *session,
                                       const wui_tk_font_settings *settings) {
    if (!session) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    const wui_tk_font_settings defaults = {0};
    const wui_tk_font_settings *s = settings ? settings : &defaults;
    if (!hint_style_valid(s->hinting) || !aa_mode_valid(s->antialias)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    const char *family = (s->cell_family && s->cell_family[0]) ? s->cell_family
                                                               : WUI_TK_FONT_DEFAULT_FAMILY;
    /* Stage the owned family copy before any configuration changes: every later
     * step is infallible, so a failure here preserves the previous settings and
     * epoch. */
    if (strcmp(family, wui_tk_font_get_family(session)) != 0) {
        char *owned = wui_tk_font_stage_family(session, family);
        if (!owned) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        wui_tk_font_set_family_owned(session, owned);
    }
    int size_pt = s->cell_size_pt > 0 ? s->cell_size_pt : WUI_TK_FONT_DEFAULT_SIZE_PT;
    if (size_pt != wui_tk_font_configured_size(session)) {
        /* The configured size does not invalidate anything by itself, but instances and
         * cached layout that use the default size measure differently afterward. */
        wui_tk_font_set_configured_size(session, size_pt);
        wui_tk_font_bump_generation(session);
    }
    if (s->hinting != session->applied_hinting) {
        session->applied_hinting = s->hinting;
        wui_tk_font_global_set_hint_style(session, s->hinting);
        if (session->role_system) {
            wui_tk_font_set_hint_style(session->role_system, s->hinting);
        }
    }
    if (s->antialias != session->applied_antialias) {
        session->applied_antialias = s->antialias;
        wui_tk_font_global_set_aa_mode(session, s->antialias);
        if (session->role_system) {
            wui_tk_font_set_aa_mode(session->role_system, s->antialias);
        }
    }
    if (s->smoothing != session->applied_smoothing) {
        session->applied_smoothing = s->smoothing;
        wui_tk_font_set_smoothing(session, s->smoothing);
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_get_settings(const wui_tk_font_session *session,
                                       wui_tk_font_settings *asettings) {
    if (!session || !asettings) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    *asettings = (wui_tk_font_settings){
        .cell_family = wui_tk_font_get_family(session),
        .cell_size_pt = wui_tk_font_configured_size(session),
        .hinting = session->applied_hinting,
        .antialias = session->applied_antialias,
        .smoothing = session->applied_smoothing,
    };
    return WUI_TK_OK;
}

static int family_name_order(const void *a, const void *b) {
    const char *left = *(const char *const *)a;
    const char *right = *(const char *const *)b;
#ifdef _WIN32
    int order = _stricmp(left, right);
#else
    int order = strcasecmp(left, right);
#endif
    /* Keep exact duplicates adjacent even when names differ only by case. */
    return order ? order : strcmp(left, right);
}

wui_tk_status wui_tk_font_new_family_list(wui_tk_font_session *session,
                                          wui_tk_font_family_list **alist) {
    if (!alist) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    *alist = NULL;
    if (!session) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_family_list *list = (wui_tk_font_family_list *)calloc(1u, sizeof(*list));
    if (!list) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_status status = wui_tk_font_list_families(session, list);
    if (status != WUI_TK_OK) {
        wui_tk_font_done_family_list(list);
        return status;
    }
    if (list->count > 1u) {
        char **names = (char **)(uintptr_t)list->names;
        qsort(names, list->count, sizeof(*names), family_name_order);
        size_t kept = 1u;
        for (size_t i = 1u; i < list->count; ++i) {
            if (strcmp(names[kept - 1u], names[i]) == 0) free(names[i]);
            else names[kept++] = names[i];
        }
        list->count = kept;
    }
    *alist = list;
    return WUI_TK_OK;
}

void wui_tk_font_done_family_list(wui_tk_font_family_list *list) {
    if (!list) {
        return;
    }
    char **names = (char **)(uintptr_t)list->names;
    for (size_t i = 0u; names && i < list->count; i++) {
        free(names[i]);
    }
    free(names);
    free(list);
}

static wui_tk_status attach_source_desc(const wui_tk_font_attach_args *args,
                                        wui_tk_font_source_desc *desc, uint32_t *role) {
    const wui_tk_font_attach_args defaults = {0};
    const wui_tk_font_attach_args *a = args ? args : &defaults;
    const uint32_t known_flags =
        (uint32_t)WUI_TK_FONT_ATTACH_MERGE | (uint32_t)WUI_TK_FONT_ATTACH_CENTER_ON_LINE;
    if ((uint32_t)a->role >= WUI_TK_FONT_ROLE_COUNT || a->face_index < 0 ||
        (unsigned long)a->face_index > UINT32_MAX || (a->flags & ~known_flags) != 0u ||
        (a->exclude_range_count > 0u && !a->exclude_ranges)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint32_t flags = WUI_TK_FONT_SOURCE_NONE;
    if (a->flags & WUI_TK_FONT_ATTACH_MERGE) {
        flags |= WUI_TK_FONT_SOURCE_MERGE;
    }
    if (a->flags & WUI_TK_FONT_ATTACH_CENTER_ON_LINE) {
        flags |= WUI_TK_FONT_SOURCE_CENTER_ON_LINE;
    }
    *desc = (wui_tk_font_source_desc){
        .base_size_px = a->base_size_px,
        .glyph_offset = a->glyph_offset,
        .exclude_ranges = a->exclude_ranges,
        .exclude_range_count = a->exclude_range_count,
        .face_index = (uint32_t)a->face_index,
        .flags = flags,
    };
    *role = (uint32_t)a->role;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_attach_file(wui_tk_font_session *session,
                                      const char *path,
                                      const wui_tk_font_attach_args *args) {
    if (!session || !path || path[0] == '\0') {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_source_desc desc;
    uint32_t role;
    wui_tk_status st = attach_source_desc(args, &desc, &role);
    if (st != WUI_TK_OK) {
        return st;
    }
    wui_tk_font_system *sys = wui_tk_font_shared_system(session);
    if (!sys) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    st = wui_tk_font_add_file(sys, role, wui_tk_str_from(path, strlen(path)), &desc, NULL);
    if (st != WUI_TK_OK) {
        return st;
    }
    /* Scene text already uses the face. Cell-font registration only extends family
     * resolution, and platforms without single-file registration simply do not offer it. */
    (void)wui_tk_cell_font_register_file(session, path);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_attach_memory(wui_tk_font_session *session,
                                        const void *base,
                                        size_t size,
                                        const wui_tk_font_attach_args *args) {
    if (!session || !base || size == 0u) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_source_desc desc;
    uint32_t role;
    wui_tk_status st = attach_source_desc(args, &desc, &role);
    if (st != WUI_TK_OK) {
        return st;
    }
    wui_tk_font_system *sys = wui_tk_font_shared_system(session);
    if (!sys) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    desc.flags |= WUI_TK_FONT_SOURCE_BORROW_BYTES;
    return wui_tk_font_add_bytes(sys, role, wui_tk_bytes_from((const uint8_t *)base, size),
                                 &desc, NULL);
}

wui_tk_status wui_tk_font_attach_dir(wui_tk_font_session *session, const char *path) {
    if (!session || !path || path[0] == '\0') {
        return WUI_TK_ERR_INVALID_ARG;
    }
    /* Directory registration serves cell-font family resolution only, so it never
     * creates the session's role-based font system. An existing one shares the session's
     * family resolver, so its family chains resolve again with the new families. */
    wui_tk_status st = wui_tk_cell_font_register_dir(session, path);
    if (st == WUI_TK_OK && session->role_system) {
        wui_tk_font_reset_family_chains(session->role_system);
    }
    return st;
}

wui_tk_status wui_tk_font_get_epoch(const wui_tk_font_session *session, uint64_t *aepoch) {
    if (!session || !aepoch) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint64_t epoch = session->retired_epoch + wui_tk_font_generation(session);
    if (session->role_system) {
        epoch += wui_tk_font_system_epoch(session->role_system) +
                 wui_tk_font_fallback_epoch(session->role_system);
    }
    *aepoch = epoch;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_get_layout_epoch(const wui_tk_font_session *session, uint64_t *aepoch) {
    if (!session || !aepoch) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    /* retired_epoch grows by more than the layout epoch of a destroyed font system, so the sum
     * still changes when the session replaces its font system. */
    uint64_t epoch = session->retired_epoch + wui_tk_font_generation(session);
    if (session->role_system) {
        epoch += wui_tk_font_system_layout_epoch(session->role_system) +
                 wui_tk_font_fallback_epoch(session->role_system);
    }
    *aepoch = epoch;
    return WUI_TK_OK;
}
