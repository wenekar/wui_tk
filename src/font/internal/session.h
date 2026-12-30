/* Per-session font state isolating settings, caches, grapheme interning, and backends. */

#ifndef WUI_TK_FONT_INTERNAL_SESSION_H
#define WUI_TK_FONT_INTERNAL_SESSION_H

#include "font/internal/mutex.h"
#include "font/spi/atlas.h"
#include "font/spi/cell.h"
#include "wui_tk/font.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WUI_TK_GRID_FONT_SLOTS 8
#define WUI_TK_BUF_KIND_COUNT 3

struct wui_tk_bufhead;
struct wui_tk_ft_session;
struct wui_tk_ct_session;

/* Thread-safe function that wakes the host's main loop. */
typedef void (*wui_tk_font_wake_fn)(void);

typedef struct wui_tk_grid_font_slot {
    wui_tk_font_instance *fi;
    int32_t size_pt;
    uint32_t scale_120;
    uint64_t stamp;
} wui_tk_grid_font_slot;

typedef struct wui_tk_intern_entry {
    uint64_t hash;
    uint32_t offset;
    uint32_t len;
    uint32_t cp0;
    uint32_t cp1;
} wui_tk_intern_entry;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_intern_entry) == 24,
                     "wui_tk_intern_entry must stay 24 bytes");

typedef struct wui_tk_font_tile_lut {
    uint32_t r[256];
    uint32_t g[256];
    uint32_t b[256];
} wui_tk_font_tile_lut;

struct wui_tk_font_session {
    /* Process-unique monotonic identifier (>= 1) used to tag per-thread caches without
     * retaining raw session pointers past teardown. */
    uint64_t id;

    /* Role-based font system facade (api.c). */
    wui_tk_font_system *role_system;
    struct wui_tk_text_damage_cache *text_damage;
    _Atomic(wui_tk_font_wake_fn) wake_fn;
    uint64_t retired_epoch;
    wui_tk_font_hint_style applied_hinting;
    wui_tk_font_aa_mode applied_antialias;
    bool applied_smoothing;

    /* Cell-font configuration and generation (cell_font.c). */
    char *configured_family;
    int configured_size_pt;
    _Atomic uint64_t generation;
    _Atomic int test_stage_family_fail;

    /* Retained cell-font instance LRU (cell_resolver.c). */
    wui_tk_grid_font_slot resolver_slots[WUI_TK_GRID_FONT_SLOTS];
    uint64_t resolver_stamp;

    /* Multi-codepoint grapheme cluster interning table (glyph/intern.c). */
    struct {
        wui_tk_font_mutex mu;
        uint32_t *arena;
        size_t arena_len;
        size_t arena_cap;
        wui_tk_intern_entry *entries;
        size_t num_entries;
        size_t entries_cap;
        uint32_t *index_table;
        size_t index_size;
        _Atomic uint32_t epoch;
    } intern;

    /* Glyph instance list and pooled buffer allocators (glyph/cache.c). */
    struct {
        _Atomic bool parallel;
        wui_tk_font_mutex pool_mu;
        struct wui_tk_bufhead *global_pool[WUI_TK_BUF_KIND_COUNT];
        uint32_t global_pool_count[WUI_TK_BUF_KIND_COUNT];
        _Atomic bool global_pool_nonempty[WUI_TK_BUF_KIND_COUNT];
        wui_tk_font_mutex retire_mu;
        _Atomic(struct wui_tk_bufhead *) retire_pending;
        wui_tk_font_instance *instances;
        wui_tk_font_instance *default_instance;
        uint32_t next_instance_id;
        uint64_t last_clean_gen;
    } cache;

    /* Default pre-blended tile LUT state (glyph/tile.c). */
    struct {
        wui_tk_font_mutex mu;
        uint32_t default_lut[256];
        wui_tk_font_tile_lut default_subpx_lut;
        _Atomic bool default_lut_ready;
        _Atomic uint32_t default_lut_fg;
        _Atomic uint32_t default_lut_bg;
        _Atomic uint32_t tile_fg;
        _Atomic uint32_t tile_bg;
    } tile;

    /* Rasterizer hinting and antialiasing state (hinting.c). */
    struct {
        wui_tk_font_hint_style current_style;
        wui_tk_font_aa_mode current_aa;
        int lcd_filter;
    } hinting;

    /* Lazily allocated platform cell-font backend state. */
    wui_tk_font_mutex backend_mu;
#if defined(__APPLE__) && defined(WUI_TK_USE_CORETEXT)
    _Atomic(struct wui_tk_ct_session *) ct;
#elif !defined(WUI_TK_USE_DIRECTWRITE)
    _Atomic(struct wui_tk_ft_session *) ft;
#endif
};

/* Tears down all cached font instances, intern entries, and buffer pools owned by session. */
void wui_tk_glyph_cache_destroy(wui_tk_font_session *session);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_INTERNAL_SESSION_H */
