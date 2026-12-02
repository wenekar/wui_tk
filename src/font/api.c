/* Public font API: process-wide settings, the installed family list, attached fonts, and the
 * text epoch. Each function forwards to the cell-font stack, the shared role-based font
 * system, or both. */

#include "font/internal/cell_font.h"
#include "font/internal/shared.h"

#include "wui_tk/font.h"
#include "wui_tk/str.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#  include <strings.h>
#endif

static wui_tk_font_system *shared_system;
static _Atomic(wui_tk_font_wake_fn) shared_wake;

/* Epoch of shared systems destroyed earlier, so that wui_tk_font_get_epoch() never decreases
 * when a new shared system starts counting from zero. */
static uint64_t retired_epoch;

/* Raster settings last applied through wui_tk_font_set_settings(). The family and size are
 * read back from the cell-font stack instead, because wui_tk_font_set_family() and
 * wui_tk_font_set_configured_size() also change them. */
static wui_tk_font_hint_style applied_hinting = WUI_TK_FONT_HINT_AUTO;
static wui_tk_font_aa_mode applied_antialias = WUI_TK_FONT_AA_AUTO;
static bool applied_smoothing;

wui_tk_font_system *wui_tk_font_shared_system_peek(void) {
    return shared_system;
}

static void shared_scan_finished(void *userdata) {
    (void)userdata;
    wui_tk_font_wake_fn wake = atomic_load_explicit(&shared_wake, memory_order_acquire);
    if (wake) {
        wake();
    }
}

wui_tk_font_system *wui_tk_font_shared_system(void) {
    if (shared_system) {
        return shared_system;
    }
    const wui_tk_font_system_desc desc = {
        .device_pixel_ratio = 1.0f,
        .hint_style = (uint32_t)applied_hinting,
        .aa_mode = (uint32_t)applied_antialias,
    };
    shared_system = wui_tk_font_system_create(&desc);
    if (shared_system) {
        (void)wui_tk_font_enable_system_fallback(shared_system, WUI_TK_FONT_REGULAR, 400u);
        (void)wui_tk_font_enable_system_fallback(shared_system, WUI_TK_FONT_BOLD, 700u);
        (void)wui_tk_font_enable_system_fallback(shared_system, WUI_TK_FONT_MONO, 400u);
        /* Resolve fallback faces lazily on first miss instead of spawning a boot scan thread;
         * keep shared_scan_finished wired for callers that opt in to wui_tk_font_start_system_scan(). */
        wui_tk_font_set_scan_wake(shared_system, shared_scan_finished, NULL);
    }
    return shared_system;
}

void wui_tk_font_shared_set_wake(wui_tk_font_wake_fn wake) {
    atomic_store_explicit(&shared_wake, wake, memory_order_release);
}

void wui_tk_font_shared_begin_frame(float dpr) {
    wui_tk_font_system *sys = wui_tk_font_shared_system();
    if (!sys) {
        return;
    }
    if (dpr > 0.0f) {
        wui_tk_font_system_set_dpr(sys, dpr);
    }
    (void)wui_tk_font_poll_system_scan(sys);
}

void wui_tk_font_shared_system_destroy(void) {
    if (!shared_system) {
        return;
    }
    retired_epoch += wui_tk_font_system_epoch(shared_system) +
                     wui_tk_font_fallback_epoch(shared_system) + 1u;
    wui_tk_font_system_destroy(shared_system);
    shared_system = NULL;
}

static bool hint_style_valid(wui_tk_font_hint_style style) {
    return style >= WUI_TK_FONT_HINT_AUTO && style <= WUI_TK_FONT_HINT_FULL;
}

static bool aa_mode_valid(wui_tk_font_aa_mode aa) {
    return aa >= WUI_TK_FONT_AA_AUTO && aa <= WUI_TK_FONT_AA_MONO;
}

wui_tk_status wui_tk_font_set_settings(const wui_tk_font_settings *settings) {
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
    if (strcmp(family, wui_tk_font_get_family()) != 0) {
        char *owned = wui_tk_font_stage_family(family);
        if (!owned) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        wui_tk_font_set_family_owned(owned);
    }
    int size_pt = s->cell_size_pt > 0 ? s->cell_size_pt : WUI_TK_FONT_DEFAULT_SIZE_PT;
    if (size_pt != wui_tk_font_configured_size()) {
        /* The configured size does not invalidate anything by itself, but instances and
         * cached layout that use the default size measure differently afterward. */
        wui_tk_font_set_configured_size(size_pt);
        wui_tk_font_bump_generation();
    }
    if (s->hinting != applied_hinting) {
        applied_hinting = s->hinting;
        wui_tk_font_global_set_hint_style(s->hinting);
        if (shared_system) {
            wui_tk_font_set_hint_style(shared_system, s->hinting);
        }
    }
    if (s->antialias != applied_antialias) {
        applied_antialias = s->antialias;
        wui_tk_font_global_set_aa_mode(s->antialias);
        if (shared_system) {
            wui_tk_font_set_aa_mode(shared_system, s->antialias);
        }
    }
    if (s->smoothing != applied_smoothing) {
        applied_smoothing = s->smoothing;
        wui_tk_font_set_smoothing(s->smoothing);
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_get_settings(wui_tk_font_settings *asettings) {
    if (!asettings) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    *asettings = (wui_tk_font_settings){
        .cell_family = wui_tk_font_get_family(),
        .cell_size_pt = wui_tk_font_configured_size(),
        .hinting = applied_hinting,
        .antialias = applied_antialias,
        .smoothing = applied_smoothing,
    };
    return WUI_TK_OK;
}

static int family_name_order(const void *a, const void *b) {
#ifdef _WIN32
    return _stricmp(*(const char *const *)a, *(const char *const *)b);
#else
    return strcasecmp(*(const char *const *)a, *(const char *const *)b);
#endif
}

wui_tk_status wui_tk_font_new_family_list(wui_tk_font_family_list **alist) {
    if (!alist) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    *alist = NULL;
    wui_tk_font_family_list *list = (wui_tk_font_family_list *)calloc(1u, sizeof(*list));
    if (!list) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    size_t count = 0u;
    char **names = wui_tk_font_list_families(&count);
    if (names && count > 1u) {
        qsort(names, count, sizeof(*names), family_name_order);
    }
    list->count = names ? count : 0u;
    list->names = (const char *const *)names;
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

wui_tk_status wui_tk_font_attach_file(const char *path, const wui_tk_font_attach_args *args) {
    if (!path || path[0] == '\0') {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_source_desc desc;
    uint32_t role;
    wui_tk_status st = attach_source_desc(args, &desc, &role);
    if (st != WUI_TK_OK) {
        return st;
    }
    wui_tk_font_system *sys = wui_tk_font_shared_system();
    if (!sys) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    st = wui_tk_font_add_file(sys, role, wui_tk_str_from(path, strlen(path)), &desc, NULL);
    if (st != WUI_TK_OK) {
        return st;
    }
    /* Scene text already uses the face. Cell-font registration only extends family
     * resolution, and platforms without single-file registration simply do not offer it. */
    (void)wui_tk_cell_font_register_file(path);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_font_attach_memory(const void *base, size_t size,
                                        const wui_tk_font_attach_args *args) {
    if (!base || size == 0u) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_source_desc desc;
    uint32_t role;
    wui_tk_status st = attach_source_desc(args, &desc, &role);
    if (st != WUI_TK_OK) {
        return st;
    }
    wui_tk_font_system *sys = wui_tk_font_shared_system();
    if (!sys) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    desc.flags |= WUI_TK_FONT_SOURCE_BORROW_BYTES;
    return wui_tk_font_add_bytes(sys, role, wui_tk_bytes_from((const uint8_t *)base, size),
                                 &desc, NULL);
}

wui_tk_status wui_tk_font_attach_dir(const char *path) {
    if (!path || path[0] == '\0') {
        return WUI_TK_ERR_INVALID_ARG;
    }
    /* Directory registration serves cell-font family resolution only, so it never
     * creates the shared role-based font system. */
    return wui_tk_cell_font_register_dir(path);
}

void wui_tk_font_done(void) {
    wui_tk_cell_font_shutdown();
}

wui_tk_status wui_tk_font_get_epoch(uint64_t *aepoch) {
    if (!aepoch) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint64_t epoch = retired_epoch + wui_tk_font_generation();
    if (shared_system) {
        epoch += wui_tk_font_system_epoch(shared_system) +
                 wui_tk_font_fallback_epoch(shared_system);
    }
    *aepoch = epoch;
    return WUI_TK_OK;
}
