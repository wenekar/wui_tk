/* Internal composited cell tile cache adapted from wsap-framework. */

#ifndef WUI_TK_RENDER_CPU_CELL_CACHE_H
#define WUI_TK_RENDER_CPU_CELL_CACHE_H

#include "font/internal/cell_font.h"
#include "wui_tk/geom.h"
#include "wui_tk/grid.h"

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

static inline bool wui_tk_cell_key_eq(
    const struct wui_tk_cell_key *a, const struct wui_tk_cell_key *b) {
    return memcmp(a, b, sizeof(*a)) == 0;
}

struct wui_tk_cell_tile {
    const uint32_t *px;
    bool spill;
};

struct wui_tk_cell_l0_id {
    uint64_t id;
    const uint32_t *px;
};

struct wui_tk_cell_l0 {
    const uint32_t *px[WUI_TK_FONT_VARIANT_COUNT][WUI_TK_CELL_CACHE_L0_CPS];
    uint64_t spill[WUI_TK_FONT_VARIANT_COUNT][WUI_TK_CELL_CACHE_L0_CPS / 64];
    struct wui_tk_cell_l0_id ids[WUI_TK_CELL_CACHE_L0_IDS];
    uint64_t id_spill[WUI_TK_CELL_CACHE_L0_IDS / 64];
};

static inline struct wui_tk_cell_tile wui_tk_cell_l0_find(
    const struct wui_tk_cell_l0 *l0, uint32_t cp, uint16_t style) {
    unsigned v = style & WUI_TK_FONT_STYLE_VARIANT_MASK;
    return (struct wui_tk_cell_tile){
        .px = l0->px[v][cp],
        .spill = ((l0->spill[v][cp >> 6] >> (cp & 63)) & 1u) != 0u,
    };
}

static inline unsigned wui_tk_cell_l0_index(uint64_t id) {
    id ^= id >> 33;
    id *= UINT64_C(0xFF51AFD7ED558CCD);
    id ^= id >> 33;
    id *= UINT64_C(0xC4CEB9FE1A85EC53);
    return (unsigned)(id >> (64 - WUI_TK_CELL_CACHE_L0_ID_BITS)) &
           ~(unsigned)(WUI_TK_CELL_CACHE_L0_WAYS - 1);
}

static inline struct wui_tk_cell_tile wui_tk_cell_l0_find_id(
    const struct wui_tk_cell_l0 *l0, uint64_t id) {
    unsigned i = wui_tk_cell_l0_index(id);
    for (unsigned j = i; j < i + WUI_TK_CELL_CACHE_L0_WAYS; j++) {
        if (l0->ids[j].id == id) {
            return (struct wui_tk_cell_tile){
                .px = l0->ids[j].px,
                .spill = ((l0->id_spill[j >> 6] >> (j & 63)) & 1u) != 0u,
            };
        }
    }
    return (struct wui_tk_cell_tile){0};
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

uint32_t *wui_tk_cell_cache_claim(
    struct wui_tk_cell_class *k, struct wui_tk_cell_cache_worker *w,
    const struct wui_tk_cell_key *key, bool spill);

void wui_tk_cell_cache_publish(
    struct wui_tk_cell_cache *c, struct wui_tk_cell_class *k,
    struct wui_tk_cell_cache_worker *const *workers, int n_workers);

#endif /* WUI_TK_ENABLE_CELL_GRID */

#endif /* WUI_TK_RENDER_CPU_CELL_CACHE_H */
