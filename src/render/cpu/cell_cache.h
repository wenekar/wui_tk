/* Internal composited cell tile cache adapted from wsap-framework. */

#ifndef WUI_TK_RENDER_CPU_CELL_CACHE_H
#define WUI_TK_RENDER_CPU_CELL_CACHE_H

#include "font/internal/cell_font.h"
#include "render/cpu/isa.h"
#include "wui_tk/geom.h"
#include "wui_tk/grid.h"
#include "wui_tk/str.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef WUI_TK_ENABLE_CELL_GRID

#define WUI_TK_CELL_CACHE_SEEN 4096
#define WUI_TK_CELL_CACHE_HIT_LOG 4096
#define WUI_TK_CELL_CACHE_PENDING 2048
#define WUI_TK_CELL_CACHE_MIN_TILES 16
#define WUI_TK_CELL_CACHE_REFILL_MIN 64
#define WUI_TK_CELL_CACHE_L0_CPS 128
#define WUI_TK_CELL_CACHE_L0_ID_BITS 11
#define WUI_TK_CELL_CACHE_L0_IDS (1 << WUI_TK_CELL_CACHE_L0_ID_BITS)
#define WUI_TK_CELL_CACHE_L0_WAYS 4
#define WUI_TK_CELL_CACHE_L0_SETS (WUI_TK_CELL_CACHE_L0_IDS / WUI_TK_CELL_CACHE_L0_WAYS)

#define WUI_TK_CELL_L0_SPILL ((uintptr_t)1u)
#define WUI_TK_CELL_L0_HALF_BIT (UINT64_C(1) << 47)

WUI_TK_STATIC_ASSERT(WUI_TK_CELL_CACHE_L0_WAYS == 4, "L0 associative set width is 4 ways");

struct wui_tk_cell_key {
    uint64_t glyph;
    uint64_t font_version;
    uint32_t fg, bg;
    uint32_t cursor;
    uint16_t flags;
    uint8_t half;
    uint8_t zero;
};

WUI_TK_STATIC_ASSERT(sizeof(struct wui_tk_cell_key) == 32, "a cell key is 32 bytes");

static inline WUI_TK_ALWAYS_INLINE uint64_t wui_tk_cell_key_hash_words(
    uint64_t w0, uint64_t w1, uint64_t w2, uint64_t w3) {
    uint64_t h = w0 * UINT64_C(0x9E3779B97F4A7C15) ^ w1 * UINT64_C(0xC2B2AE3D27D4EB4F) ^
                 w2 * UINT64_C(0x165667B19E3779F9) ^ w3 * UINT64_C(0xD6E8FEB86659FD93);
    return wui_tk_hash64_finish(h);
}

static inline WUI_TK_ALWAYS_INLINE uint64_t wui_tk_cell_key_hash(
    const struct wui_tk_cell_key *key) {
    uint64_t w[4];
    memcpy(w, key, sizeof(w));
    return wui_tk_cell_key_hash_words(w[0], w[1], w[2], w[3]);
}

static inline WUI_TK_ALWAYS_INLINE uint64_t wui_tk_cell_key_make(
    struct wui_tk_cell_key *key, uint64_t glyph, uint64_t font_version,
    uint32_t fg, uint32_t bg, uint32_t cursor, uint16_t flags, uint8_t half) {
    /* Pack the 32-byte key as four 64-bit words so subsequent 64-bit key
     * equality loads forward cleanly without store-to-load stalls. */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint64_t w[4];
    w[0] = glyph;
    w[1] = font_version;
    w[2] = (uint64_t)fg | ((uint64_t)bg << 32);
    w[3] = (uint64_t)cursor | ((uint64_t)flags << 32) | ((uint64_t)half << 48);
    memcpy(key, w, sizeof(*key));
    return wui_tk_cell_key_hash_words(w[0], w[1], w[2], w[3]);
#else
    *key = (struct wui_tk_cell_key){
        .glyph = glyph,
        .font_version = font_version,
        .fg = fg,
        .bg = bg,
        .cursor = cursor,
        .flags = flags,
        .half = half,
    };
    return wui_tk_cell_key_hash(key);
#endif
}

static inline WUI_TK_ALWAYS_INLINE bool wui_tk_cell_key_eq(
    const struct wui_tk_cell_key *a, const struct wui_tk_cell_key *b) {
    /* Compare via scalar 64-bit loads rather than stack arrays so GCC avoids
     * emitting a stack protector frame inside wui_tk_cell_cache_find_hashed(). */
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    uint64_t a0, a1, a2, a3, b0, b1, b2, b3;
    memcpy(&a0, pa + 0, 8);
    memcpy(&b0, pb + 0, 8);
    memcpy(&a1, pa + 8, 8);
    memcpy(&b1, pb + 8, 8);
    memcpy(&a2, pa + 16, 8);
    memcpy(&b2, pb + 16, 8);
    memcpy(&a3, pa + 24, 8);
    memcpy(&b3, pb + 24, 8);
    return ((a0 ^ b0) | (a1 ^ b1) | (a2 ^ b2) | (a3 ^ b3)) == 0u;
}

struct wui_tk_cell_tile {
    const uint32_t *px;
    bool spill;
};

struct wui_tk_cell_l0_set {
    uint64_t id[WUI_TK_CELL_CACHE_L0_WAYS];
    uintptr_t px[WUI_TK_CELL_CACHE_L0_WAYS];
};

struct wui_tk_cell_l0 {
    /* Tile pointers are 4-byte aligned, so bit 0 encodes the spill flag inline. */
    uintptr_t px[WUI_TK_FONT_VARIANT_COUNT][WUI_TK_CELL_CACHE_L0_CPS];
    struct wui_tk_cell_l0_set id_sets[WUI_TK_CELL_CACHE_L0_SETS];
};

static inline WUI_TK_ALWAYS_INLINE uintptr_t wui_tk_cell_l0_pack(
    const uint32_t *px, bool spill) {
    return (uintptr_t)px | (spill ? WUI_TK_CELL_L0_SPILL : (uintptr_t)0u);
}

static inline WUI_TK_ALWAYS_INLINE struct wui_tk_cell_tile wui_tk_cell_l0_unpack(
    uintptr_t tagged) {
    return (struct wui_tk_cell_tile){
        .px = (const uint32_t *)(tagged & ~WUI_TK_CELL_L0_SPILL),
        .spill = (tagged & WUI_TK_CELL_L0_SPILL) != 0u,
    };
}

static inline WUI_TK_ALWAYS_INLINE uintptr_t wui_tk_cell_l0_find_raw(
    const struct wui_tk_cell_l0 *l0, uint32_t cp, uint16_t style) {
    unsigned v = style & WUI_TK_FONT_STYLE_VARIANT_MASK;
    return l0->px[v][cp];
}

static inline WUI_TK_ALWAYS_INLINE struct wui_tk_cell_tile wui_tk_cell_l0_find(
    const struct wui_tk_cell_l0 *l0, uint32_t cp, uint16_t style) {
    return wui_tk_cell_l0_unpack(wui_tk_cell_l0_find_raw(l0, cp, style));
}

static inline WUI_TK_ALWAYS_INLINE unsigned wui_tk_cell_l0_set_index(uint64_t id) {
    return (unsigned)((id * UINT64_C(0x9E3779B97F4A7C15)) >>
                      (64 - (WUI_TK_CELL_CACHE_L0_ID_BITS - 2)));
}

static inline WUI_TK_ALWAYS_INLINE uintptr_t wui_tk_cell_l0_find_id_raw(
    const struct wui_tk_cell_l0 *l0, uint64_t id) {
    const struct wui_tk_cell_l0_set *s = &l0->id_sets[wui_tk_cell_l0_set_index(id)];
    const uint64_t *set = s->id;
    for (unsigned w = 0; w < WUI_TK_CELL_CACHE_L0_WAYS; w++) {
        if (set[w] == id) {
            return s->px[w];
        }
    }
    return 0u;
}

static inline WUI_TK_ALWAYS_INLINE struct wui_tk_cell_tile wui_tk_cell_l0_find_id(
    const struct wui_tk_cell_l0 *l0, uint64_t id) {
    return wui_tk_cell_l0_unpack(wui_tk_cell_l0_find_id_raw(l0, id));
}

struct wui_tk_cell_cache;
struct wui_tk_cell_class;
struct wui_tk_cell_cache_worker;

struct wui_tk_cell_cache *wui_tk_cell_cache_create(size_t budget);
void wui_tk_cell_cache_destroy(struct wui_tk_cell_cache *c);

struct wui_tk_cell_cache_worker *wui_tk_cell_cache_worker_create(void);
void wui_tk_cell_cache_worker_destroy(struct wui_tk_cell_cache_worker *w);

const struct wui_tk_cell_l0 *wui_tk_cell_class_l0(const struct wui_tk_cell_class *k);

struct wui_tk_cell_class *wui_tk_cell_cache_begin(
    struct wui_tk_cell_cache *c, wui_tk_vec2i cell,
    uint64_t font_version, uint32_t default_fg, uint32_t default_bg, int cells,
    struct wui_tk_cell_cache_worker *const *workers, int n_workers);

struct wui_tk_cell_tile wui_tk_cell_cache_find(
    const struct wui_tk_cell_class *k, struct wui_tk_cell_cache_worker *w,
    const struct wui_tk_cell_key *key);

struct wui_tk_cell_tile wui_tk_cell_cache_find_hashed(
    const struct wui_tk_cell_class *k, struct wui_tk_cell_cache_worker *w,
    const struct wui_tk_cell_key *key, uint64_t hash);

uint32_t *wui_tk_cell_cache_claim(
    struct wui_tk_cell_class *k, struct wui_tk_cell_cache_worker *w,
    const struct wui_tk_cell_key *key, bool spill);

uint32_t *wui_tk_cell_cache_claim_hashed(
    struct wui_tk_cell_class *k, struct wui_tk_cell_cache_worker *w,
    const struct wui_tk_cell_key *key, uint64_t hash, bool spill);

void wui_tk_cell_cache_publish(
    struct wui_tk_cell_cache *c, struct wui_tk_cell_class *k,
    struct wui_tk_cell_cache_worker *const *workers, int n_workers);

#endif /* WUI_TK_ENABLE_CELL_GRID */

#endif /* WUI_TK_RENDER_CPU_CELL_CACHE_H */
