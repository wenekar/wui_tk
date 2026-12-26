/* OpenType GSUB/GPOS layout reach analysis for fast shaping bypass in terminal runs. */

#ifndef WUI_TK_FONT_INTERNAL_LAYOUT_H
#define WUI_TK_FONT_INTERNAL_LAYOUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if !defined(WUI_TK_USE_DIRECTWRITE)
#  include <hb.h>
#else
typedef struct hb_face_t hb_face_t;
typedef uint32_t hb_script_t;
#endif

enum wui_tk_layout_role {
    WUI_TK_LAYOUT_NEUTRAL = 0,
    WUI_TK_LAYOUT_CONTEXT = 1,
    WUI_TK_LAYOUT_INPUT = 2,
    WUI_TK_LAYOUT_COMPLEX = 3
};

#define WUI_TK_LAYOUT_CP_MASK 0x1FFFFFu
#define WUI_TK_LAYOUT_PAIR_CPS 256
#define WUI_TK_LAYOUT_ROLE_SHIFT 24

typedef struct wui_tk_layout_ascii_pair {
    uint64_t pair[2];
    uint64_t chain[2];
} wui_tk_layout_ascii_pair;

typedef struct wui_tk_font_layout {
    uint64_t trigger[WUI_TK_LAYOUT_PAIR_CPS / 64];
    uint32_t *keys;
    uint32_t *values;
    uint32_t mask;
    bool opaque;
    uint8_t reach_back;
    uint8_t reach_ahead;
    bool ascii_links_valid;
    _Alignas(64) uint32_t ascii[128];
    /* Nonzero when the ASCII code point has role INPUT or COMPLEX; kept compact
     * for 16-wide SIMD lookup in shape_segment_impl(). */
    _Alignas(64) uint8_t ascii_is_input[128];
    /* Interleaved ASCII pair and chain bitsets keep both lookups in a single
     * 32-byte entry and fit the ASCII table within 4 KiB of L1d. */
    _Alignas(64) wui_tk_layout_ascii_pair ascii_pairs[128];
    /* Reach-closure boundary adjacency for pure-ASCII runs: bit (a, b) is set
     * whenever any reachable GSUB/GPOS lookup (including ignore rules and
     * cascaded substitutions) can span across the boundary between a and b. */
    _Alignas(64) uint64_t ascii_links[128][2];
    uint64_t pair_links[WUI_TK_LAYOUT_PAIR_CPS][WUI_TK_LAYOUT_PAIR_CPS / 64];
    uint64_t pairs[WUI_TK_LAYOUT_PAIR_CPS][WUI_TK_LAYOUT_PAIR_CPS / 64];
    uint64_t chain_pairs[WUI_TK_LAYOUT_PAIR_CPS][WUI_TK_LAYOUT_PAIR_CPS / 64];
} wui_tk_font_layout;

_Static_assert(offsetof(wui_tk_font_layout, ascii) == 64,
               "metadata and trigger fit in the first cacheline");
_Static_assert(sizeof(wui_tk_layout_ascii_pair) == 32,
               "interleaved ASCII pair entry must be 32 bytes");

wui_tk_font_layout *wui_tk_font_layout_build(hb_face_t *face);
void wui_tk_font_layout_free(wui_tk_font_layout *l);

uint32_t wui_tk_font_layout_entry_slow(const wui_tk_font_layout *l, uint32_t cp);

static inline void wui_tk_font_layout_pack_ascii(wui_tk_font_layout *l) {
    const uint32_t input_thresh =
        (uint32_t)WUI_TK_LAYOUT_INPUT << WUI_TK_LAYOUT_ROLE_SHIFT;
    for (unsigned a = 0u; a < 128u; a++) {
        l->ascii_is_input[a] = l->ascii[a] >= input_thresh ? 1u : 0u;
        l->ascii_pairs[a].pair[0] = l->pairs[a][0];
        l->ascii_pairs[a].pair[1] = l->pairs[a][1];
        l->ascii_pairs[a].chain[0] = l->chain_pairs[a][0];
        l->ascii_pairs[a].chain[1] = l->chain_pairs[a][1];
    }
}

static inline uint32_t wui_tk_font_layout_entry(const wui_tk_font_layout *l, uint32_t cp) {
    return cp < 128u ? l->ascii[cp] : wui_tk_font_layout_entry_slow(l, cp);
}

static inline bool wui_tk_layout_pair(const uint64_t (*pairs)[WUI_TK_LAYOUT_PAIR_CPS / 64],
                                      uint32_t a, uint32_t b) {
    return ((pairs[a][b >> 6] >> (b & 63)) & 1u) != 0u;
}

static inline bool wui_tk_font_layout_may_change_ascii(const wui_tk_font_layout *l,
                                                       const uint32_t *cps, int len) {
    if (len <= 0) {
        return false;
    }
    bool chain = false;
    uint32_t a = cps[0];
    for (int i = 0;; i++) {
        if ((l->trigger[a >> 6] >> (a & 63u)) & 1u) {
            return true;
        }
        if (i + 1 >= len) {
            return false;
        }
        uint32_t b = cps[i + 1];
        const wui_tk_layout_ascii_pair *p = &l->ascii_pairs[a];
        uint32_t word = b >> 6;
        unsigned bit = b & 63u;
        if ((p->pair[word] >> bit) & 1u) {
            return true;
        }
        bool link = ((p->chain[word] >> bit) & 1u) != 0u;
        if (link && chain) {
            return true;
        }
        chain = link;
        a = b;
    }
}

static inline bool wui_tk_font_layout_may_change(const wui_tk_font_layout *l,
                                                 const uint32_t *cps, int len) {
    bool chain = false;
    for (int i = 0; i < len; i++) {
        uint32_t a = cps[i];
        if ((l->trigger[a >> 6] >> (a & 63)) & 1u) {
            return true;
        }
        if (i + 1 >= len) {
            break;
        }
        uint32_t b = cps[i + 1];
        if (wui_tk_layout_pair(l->pairs, a, b)) {
            return true;
        }
        bool link = wui_tk_layout_pair(l->chain_pairs, a, b);
        if (link && chain) {
            return true;
        }
        chain = link;
    }
    return false;
}

static inline bool wui_tk_font_layout_ascii_linked(const wui_tk_font_layout *l,
                                                   uint32_t a, uint32_t b) {
    return ((l->ascii_links[a][b >> 6] >> (b & 63u)) & 1u) != 0u;
}

static inline bool wui_tk_font_layout_pair_linked(const wui_tk_font_layout *l,
                                                  uint32_t a, uint32_t b) {
    return ((l->pair_links[a][b >> 6] >> (b & 63u)) & 1u) != 0u;
}

static inline enum wui_tk_layout_role wui_tk_font_layout_entry_role(uint32_t entry) {
    return (enum wui_tk_layout_role)(entry >> WUI_TK_LAYOUT_ROLE_SHIFT);
}

static inline uint32_t wui_tk_font_layout_entry_cp(uint32_t entry) {
    return entry & WUI_TK_LAYOUT_CP_MASK;
}

bool wui_tk_font_layout_script_simple(hb_script_t script);

#endif /* WUI_TK_FONT_INTERNAL_LAYOUT_H */
