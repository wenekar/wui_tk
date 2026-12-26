/* Internal glyph, tile, and run cache structures for wui_tk cell font instances. */

#ifndef WUI_TK_FONT_INTERNAL_GLYPH_H
#define WUI_TK_FONT_INTERNAL_GLYPH_H

#include "base/spi/compiler.h"

#include "font/internal/backend.h"
#include "font/internal/cell_font.h"
#include "font/internal/session.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WUI_TK_LATIN_CACHE_SIZE 4096
#define WUI_TK_CJK_CACHE_SETS_BITS 13
#define WUI_TK_CJK_CACHE_SETS (1 << WUI_TK_CJK_CACHE_SETS_BITS)
#define WUI_TK_CJK_CACHE_WAYS 2
#define WUI_TK_CJK_CACHE_SIZE (WUI_TK_CJK_CACHE_SETS * WUI_TK_CJK_CACHE_WAYS)
#define WUI_TK_CLUSTER_CACHE_BITS 11
#define WUI_TK_CLUSTER_CACHE_SIZE (1 << WUI_TK_CLUSTER_CACHE_BITS)
#define WUI_TK_RUN_CACHE_SETS_BITS 8
#define WUI_TK_RUN_CACHE_WAYS 4
#define WUI_TK_RUN_CACHE_SIZE ((1 << WUI_TK_RUN_CACHE_SETS_BITS) * WUI_TK_RUN_CACHE_WAYS)
#define WUI_TK_RUN_CACHE_MAX WUI_TK_FONT_RUN_MAX
#define WUI_TK_TILE_CACHE_BITS 11
#define WUI_TK_TILE_CACHE_SIZE (1 << WUI_TK_TILE_CACHE_BITS)

#define WUI_TK_GLYPH_KEY_CP_BITS 21
#define WUI_TK_GLYPH_KEY_CP_MAX 0x10FFFFu
#define WUI_TK_GLYPH_KEY_PHASE_BITS 2
#define WUI_TK_GLYPH_KEY_PHASE_MAX ((1u << WUI_TK_GLYPH_KEY_PHASE_BITS) - 1u)
#define WUI_TK_GLYPH_KEY_PHASE_SHIFT (32u - WUI_TK_GLYPH_KEY_PHASE_BITS)

_Static_assert(((uint64_t)WUI_TK_FONT_STYLE_WIDE << WUI_TK_GLYPH_KEY_CP_BITS) <=
               (UINT64_C(1) << WUI_TK_GLYPH_KEY_PHASE_SHIFT),
               "glyph_key() style bits reach the phase bits");

/* Returns the cache key of code point cp with style at phase quarter pixels. */
static inline uint32_t wui_tk_glyph_key_at(uint32_t cp, uint16_t style, uint8_t phase) {
    return cp | ((uint32_t)style << WUI_TK_GLYPH_KEY_CP_BITS) |
           ((uint32_t)(phase & WUI_TK_GLYPH_KEY_PHASE_MAX) << WUI_TK_GLYPH_KEY_PHASE_SHIFT);
}

static inline uint32_t wui_tk_glyph_key(uint32_t cp, uint16_t style) {
    return wui_tk_glyph_key_at(cp, style, 0u);
}

static inline uint16_t wui_tk_glyph_style(uint16_t style) {
    return style & (WUI_TK_FONT_STYLE_BOLD | WUI_TK_FONT_STYLE_ITALIC |
                    WUI_TK_FONT_STYLE_EMOJI | WUI_TK_FONT_STYLE_TEXT |
                    WUI_TK_FONT_STYLE_WIDE);
}

typedef struct wui_tk_bufhead {
    _Alignas(16) struct wui_tk_bufhead *next;
    uint32_t key;
    uint32_t cap : 29;
    uint32_t kind : 3;
} wui_tk_bufhead;

enum {
    WUI_TK_BK_GLYPH_ARR = 0,
    WUI_TK_BK_PIX = 1,
    WUI_TK_BK_RUN_DATA = 2
};

_Static_assert(sizeof(wui_tk_bufhead) == 16, "wui_tk_bufhead fits in one 16-byte block");
_Static_assert(WUI_TK_BK_RUN_DATA <= 7, "buffer kinds fit in 3 bits");

void *wui_tk_buf_new(wui_tk_font_session *session, uint8_t kind, uint32_t cap, size_t size);
void wui_tk_buf_retire(wui_tk_font_session *session, void *p);
void wui_tk_buf_retire_run(wui_tk_font_session *session, void *p);

typedef struct wui_tk_cache_slot {
    _Atomic(void *) payload;
} wui_tk_cache_slot;

static inline void *wui_tk_cache_slot_lookup(wui_tk_cache_slot *slot, uint32_t key) {
    void *p = atomic_load_explicit(&slot->payload, memory_order_acquire);
    if (WUI_TK_EXPECT(p && ((const wui_tk_bufhead *)p - 1)->key == key, 1)) {
        return p;
    }
    return NULL;
}

typedef struct wui_tk_slot_fill_ops {
    void *(*produce)(uint32_t cp, uint16_t flags, void *old, void *ctx);
    void *(*slow)(uint32_t cp, uint16_t flags, void *ctx);
    void *ctx;
} wui_tk_slot_fill_ops;

void *wui_tk_cache_slot_fill(wui_tk_font_session *session, wui_tk_cache_slot *slot,
                             uint32_t key, uint32_t cp, uint16_t flags,
                             const wui_tk_slot_fill_ops *ops);

typedef struct wui_tk_run_data {
    uint64_t hash;
    wui_tk_glyph *cells;
    uint32_t *tiles;
    uint32_t codepoints[WUI_TK_RUN_CACHE_MAX];
    uint32_t script;
    wui_tk_font_run_result result;
    uint16_t flags;
    uint8_t count;
    uint8_t core;
    uint8_t core_len;
    bool self_contained;
} wui_tk_run_data;

/* Set by a backend's shape_run() when the shaped core fits strictly within
 * [0, core_len * cell_w] x [0, cell_h] without scaling, vertical clamping,
 * or cross-cell horizontal bleed. Cleared before each shape_run() call. */
extern _Thread_local bool wui_tk_run_last_self_contained;

typedef struct wui_tk_run_slot {
    _Atomic(wui_tk_run_data *) data;
    _Atomic uint64_t stamp;
} wui_tk_run_slot;

struct wui_tk_font_layout;

struct wui_tk_font_instance {
    wui_tk_cell_metrics m;
    int size_pt;
    uint32_t scale_120;
    uint16_t weight;
    uint16_t base_style;
    uint32_t id;
    uint8_t slant;
    bool proportional;
    int refs;
    _Atomic uint32_t built_fg;
    wui_tk_font_session *session;
    struct wui_tk_font_instance *next;
    wui_tk_cell_font_handle *face;
    _Atomic uint64_t built_gen;
    _Atomic(wui_tk_cache_slot *) cjk;
    _Atomic uint64_t run_stamp;
    _Atomic(struct wui_tk_font_layout *) layouts[WUI_TK_FONT_VARIANT_COUNT];
    _Atomic uint32_t built_bg;

    _Alignas(64) wui_tk_cache_slot ascii[WUI_TK_FONT_VARIANT_COUNT][128];
    _Atomic(wui_tk_cache_slot *) latin;
    _Atomic(wui_tk_cache_slot *) clusters;
    _Atomic(wui_tk_cache_slot *) tiles;
    _Alignas(64) wui_tk_run_slot runs[WUI_TK_RUN_CACHE_SIZE];
};

_Static_assert(offsetof(struct wui_tk_font_instance, ascii) % 64 == 0,
               "cache arrays start on a 64-byte boundary");
_Static_assert(offsetof(struct wui_tk_font_instance, runs) % 64 == 0,
               "run cache sets align on 64-byte boundaries");
_Static_assert(sizeof(wui_tk_run_slot) * WUI_TK_RUN_CACHE_SIZE <= 16u * 1024u,
               "run cache stays within 16 KiB per font instance");

static inline uint16_t wui_tk_instance_base_style(const wui_tk_font_instance *fi) {
    return fi ? fi->base_style : 0u;
}

static inline uint16_t wui_tk_instance_style(const wui_tk_font_instance *fi, uint16_t style) {
    return wui_tk_glyph_style(style) | wui_tk_instance_base_style(fi);
}

static inline size_t wui_tk_tile_pixels(const wui_tk_font_instance *fi) {
    return (size_t)fi->m.cell_w * (size_t)fi->m.cell_h;
}

void wui_tk_build_default_lut(wui_tk_font_session *session);
void wui_tk_glyph_tile_set_colors(wui_tk_font_session *session, uint32_t fg, uint32_t bg);
uint32_t wui_tk_glyph_tile_fg(const wui_tk_font_session *session);
uint32_t wui_tk_glyph_tile_bg(const wui_tk_font_session *session);
bool wui_tk_glyph_tile_eligible(const wui_tk_font_instance *fi, const wui_tk_glyph *g);
void wui_tk_fill_tile(const wui_tk_font_instance *fi, uint32_t *px, const wui_tk_glyph *g);
bool wui_tk_fill_run_tiles(const wui_tk_font_instance *fi, uint32_t *tiles,
                           const wui_tk_glyph *cells, int count);
wui_tk_cache_slot *wui_tk_slot_cache_ensure(_Atomic(wui_tk_cache_slot *) *ptr, int count);
void wui_tk_tile_worker_cleanup(void);

void wui_tk_run_worker_cleanup(void);
void wui_tk_instance_drop_layouts(wui_tk_font_instance *fi);

void wui_tk_glyph_cache_tls_register(void);
void wui_tk_release_glyphs(wui_tk_glyph *gs, int n);
const wui_tk_glyph *wui_tk_glyph_scratch_fill(const wui_tk_font_instance *fi,
                                              uint32_t cp, uint16_t style);

#if defined(__APPLE__) && defined(WUI_TK_USE_CORETEXT)
uint64_t wui_tk_ct_scan_run_face(wui_tk_cell_font_handle *face, const uint32_t *cps, int len,
                                 uint16_t style, uint64_t *hash, int *dead_at);
#endif

#endif /* WUI_TK_FONT_INTERNAL_GLYPH_H */
