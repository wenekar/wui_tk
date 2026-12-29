/* Internal composited cell tile cache adapted from wsap-framework. */

#include "render/cpu/cell_cache.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "render/internal/grid_walk.h"
#include "wui_tk/str.h"

#include <stdatomic.h>
#include <stdlib.h>

#define SLAB_BYTES ((size_t)256 << 10)
#define CELL_MAX 4096

#define SLOT_META (sizeof(struct wui_tk_cell_key) + 4 + 4 + 1 + 4 + 4 * sizeof(struct index_entry))
#define CLASS_KEEP_FRAMES 8u

#define PENDING_INDEX (2 * WUI_TK_CELL_CACHE_PENDING)
#define HIT_FILTER 512
#define SEEN_WAYS 4

WUI_TK_STATIC_ASSERT(
    (WUI_TK_CELL_CACHE_SEEN & (WUI_TK_CELL_CACHE_SEEN - 1)) == 0 &&
    WUI_TK_CELL_CACHE_SEEN >= SEEN_WAYS,
    "the seen filter is a power of two");
WUI_TK_STATIC_ASSERT(PENDING_INDEX <= UINT16_MAX, "a pending index entry fits in 16 bits");
WUI_TK_STATIC_ASSERT(WUI_TK_CELL_CACHE_L0_CPS == 128, "L0 covers ASCII");

#define L0_ID0 (WUI_TK_FONT_VARIANT_COUNT * WUI_TK_CELL_CACHE_L0_CPS)
#define L0_ENTRIES (L0_ID0 + WUI_TK_CELL_CACHE_L0_IDS)
WUI_TK_STATIC_ASSERT(L0_ENTRIES <= UINT16_MAX, "an L0 entry number fits in 16 bits");
#define L0_ASCII_BITS \
    ((uint64_t)(WUI_TK_CELL_CACHE_L0_CPS - 1) | ((uint64_t)WUI_TK_FONT_STYLE_VARIANT_MASK << 32))

enum {
    SLOT_LIVE = 1u << 0,
    SLOT_REF = 1u << 1,
    SLOT_SPILL = 1u << 2,
};

#define INDEX_SPILL_BIT (UINT32_C(1) << 31)
#define INDEX_SLOT_MASK (INDEX_SPILL_BIT - 1u)

struct index_entry {
    /* Bit 31 caches SLOT_SPILL so L1 index hits avoid touching k->flags[]. */
    uint32_t slot1;
    uint32_t tag;
};

struct wui_tk_cell_class {
    struct wui_tk_cell_class *next;
    uint32_t **slabs;
    struct wui_tk_cell_key *keys;
    uint32_t *tags;
    uint32_t *stamps;
    uint8_t *flags;
    struct index_entry *index;
    uint32_t *free;
    struct class_l0 *l0;
    size_t tile_px;
    size_t bytes;
    wui_tk_vec2i cell;
    int slab_shift;
    int n_slabs;
    int slots;
    int fresh;
    uint32_t index_mask;
    int n_free;
    int hand;
    int asked;
    uint32_t used;
    uint32_t last;
    uint32_t phase;
    bool protect;
    char pad0[64];
    _Atomic int cursor;
    char pad1[64];
};

struct wui_tk_cell_cache {
    size_t budget;
    size_t bytes;
    struct wui_tk_cell_class *classes;
    uint32_t clock;
};

struct class_l0 {
    struct wui_tk_cell_l0 t;
    uint64_t font;
    uint32_t fg, bg;
    int n_used;
    bool valid;
    uint16_t used[L0_ENTRIES];
    uint64_t listed[(L0_ENTRIES + 63) / 64];
    uint32_t slot[L0_ENTRIES];
};

struct pending {
    uint32_t slot;
    uint32_t tag;
    uint16_t pos;
    uint8_t spill;
};

struct wui_tk_cell_cache_worker {
    uint32_t phase;
    int asked;
    int n_hits;
    int n_pending;
    uint32_t hits[WUI_TK_CELL_CACHE_HIT_LOG];
    uint32_t hit_filter[HIT_FILTER];
    struct pending pending[WUI_TK_CELL_CACHE_PENDING];
    uint16_t pending_index[PENDING_INDEX];
    uint32_t seen[WUI_TK_CELL_CACHE_SEEN / SEEN_WAYS][SEEN_WAYS];
    bool hit_overflow;
};

static const struct wui_tk_cell_l0 empty_l0 = {0};

static inline uint32_t *tile_at(const struct wui_tk_cell_class *k, uint32_t slot) {
    uint32_t mask = (1u << k->slab_shift) - 1u;
    return k->slabs[slot >> k->slab_shift] + (size_t)(slot & mask) * k->tile_px;
}

static inline size_t slot_cost(const struct wui_tk_cell_class *k) {
    return k->tile_px * sizeof(uint32_t) + SLOT_META;
}

static inline uint32_t index_find_raw(
    const struct wui_tk_cell_class *k, uint32_t tag, const struct wui_tk_cell_key *key) {
    if (!k->index) {
        return 0u;
    }
    for (uint32_t i = tag & k->index_mask;; i = (i + 1u) & k->index_mask) {
        const struct index_entry *e = &k->index[i];
        uint32_t s1 = e->slot1;
        if (!s1) {
            return 0u;
        }
        uint32_t slot = (s1 & INDEX_SLOT_MASK) - 1u;
        if (e->tag == tag && wui_tk_cell_key_eq(&k->keys[slot], key)) {
            return s1;
        }
    }
}

static void index_insert(struct wui_tk_cell_class *k, uint32_t slot, uint32_t tag, bool spill) {
    uint32_t i = tag & k->index_mask;
    while (k->index[i].slot1) {
        i = (i + 1u) & k->index_mask;
    }
    k->index[i] = (struct index_entry){
        .slot1 = (slot + 1u) | (spill ? INDEX_SPILL_BIT : 0u),
        .tag = tag,
    };
}

static void index_remove(struct wui_tk_cell_class *k, uint32_t slot) {
    uint32_t mask = k->index_mask;
    uint32_t i = k->tags[slot] & mask;
    while ((k->index[i].slot1 & INDEX_SLOT_MASK) != slot + 1u) {
        i = (i + 1u) & mask;
    }
    for (uint32_t j = (i + 1u) & mask; k->index[j].slot1; j = (j + 1u) & mask) {
        uint32_t home = k->index[j].tag & mask;
        if (((j - home) & mask) >= ((j - i) & mask)) {
            k->index[i] = k->index[j];
            i = j;
        }
    }
    k->index[i] = (struct index_entry){0};
}

static inline bool l0_domain(
    const struct wui_tk_cell_class *k, const struct wui_tk_cell_key *key) {
    const struct class_l0 *z = k->l0;
    if (!z->valid || !key->glyph || key->font_version != z->font ||
        key->fg != z->fg || key->bg != z->bg || key->cursor || key->flags) {
        return false;
    }
    if (key->half) {
        /* Wide-tail L0 entries fold half into bit 47, which is unused on unshaped IDs. */
        return (key->glyph & (WUI_TK_GLYPH_ID_SHAPED | WUI_TK_CELL_L0_HALF_BIT)) == 0u;
    }
    return true;
}

static inline uint64_t l0_id_of(const struct wui_tk_cell_key *key) {
    return key->half ? (key->glyph | WUI_TK_CELL_L0_HALF_BIT) : key->glyph;
}

static inline bool l0_ascii(const struct wui_tk_cell_key *key) {
    return !key->half && !(key->glyph & ~L0_ASCII_BITS);
}

static inline unsigned l0_ascii_entry(const struct wui_tk_cell_key *key) {
    unsigned cp = (unsigned)(key->glyph & (WUI_TK_CELL_CACHE_L0_CPS - 1u));
    unsigned v = (unsigned)(key->glyph >> 32) & WUI_TK_FONT_STYLE_VARIANT_MASK;
    return v * WUI_TK_CELL_CACHE_L0_CPS + cp;
}

static void l0_list(struct class_l0 *z, unsigned e, uint32_t slot) {
    uint64_t bit = UINT64_C(1) << (e & 63u);
    if (!(z->listed[e >> 6] & bit)) {
        z->listed[e >> 6] |= bit;
        z->used[z->n_used++] = (uint16_t)e;
    }
    z->slot[e] = slot;
}

static void l0_fill(struct wui_tk_cell_class *k, uint32_t slot) {
    struct class_l0 *z = k->l0;
    const struct wui_tk_cell_key *key = &k->keys[slot];
    uintptr_t packed = wui_tk_cell_l0_pack(tile_at(k, slot), (k->flags[slot] & SLOT_SPILL) != 0u);
    if (l0_ascii(key)) {
        unsigned e = l0_ascii_entry(key);
        uintptr_t *p = &z->t.px[e / WUI_TK_CELL_CACHE_L0_CPS][e % WUI_TK_CELL_CACHE_L0_CPS];
        if (*p) {
            return;
        }
        *p = packed;
        l0_list(z, e, slot);
        return;
    }
    uint64_t id = l0_id_of(key);
    unsigned s = wui_tk_cell_l0_set_index(id);
    struct wui_tk_cell_l0_set *set = &z->t.id_sets[s];
    for (unsigned w = 0; w < WUI_TK_CELL_CACHE_L0_WAYS; w++) {
        if (set->id[w] == id) {
            return;
        }
    }
    unsigned base = s * WUI_TK_CELL_CACHE_L0_WAYS;
    unsigned empty = WUI_TK_CELL_CACHE_L0_WAYS - 1u;
    for (unsigned w = 0u; w < WUI_TK_CELL_CACHE_L0_WAYS; w++) {
        if (!set->id[w]) {
            empty = w;
            break;
        }
    }
    for (unsigned w = empty; w > 0u; w--) {
        set->id[w] = set->id[w - 1u];
        set->px[w] = set->px[w - 1u];
        l0_list(z, L0_ID0 + base + w, z->slot[L0_ID0 + base + w - 1u]);
    }
    set->id[0] = id;
    set->px[0] = packed;
    l0_list(z, L0_ID0 + base, slot);
}

static void l0_forget(struct wui_tk_cell_class *k, uint32_t slot) {
    struct class_l0 *z = k->l0;
    const struct wui_tk_cell_key *key = &k->keys[slot];
    if (!l0_domain(k, key)) {
        return;
    }
    if (l0_ascii(key)) {
        unsigned e = l0_ascii_entry(key);
        uintptr_t *p = &z->t.px[e / WUI_TK_CELL_CACHE_L0_CPS][e % WUI_TK_CELL_CACHE_L0_CPS];
        if (*p && z->slot[e] == slot) {
            *p = 0u;
        }
        return;
    }
    uint64_t id = l0_id_of(key);
    unsigned s = wui_tk_cell_l0_set_index(id);
    struct wui_tk_cell_l0_set *set = &z->t.id_sets[s];
    unsigned base = s * WUI_TK_CELL_CACHE_L0_WAYS;
    for (unsigned w = 0; w < WUI_TK_CELL_CACHE_L0_WAYS; w++) {
        if (set->id[w] == id && z->slot[L0_ID0 + base + w] == slot) {
            set->id[w] = 0u;
            set->px[w] = 0u;
        }
    }
}

static void l0_clear(struct class_l0 *z) {
    for (int i = 0; i < z->n_used; i++) {
        unsigned e = z->used[i];
        if (e < L0_ID0) {
            z->t.px[e / WUI_TK_CELL_CACHE_L0_CPS][e % WUI_TK_CELL_CACHE_L0_CPS] = 0u;
        } else {
            unsigned idx = e - L0_ID0;
            struct wui_tk_cell_l0_set *set = &z->t.id_sets[idx / WUI_TK_CELL_CACHE_L0_WAYS];
            unsigned w = idx % WUI_TK_CELL_CACHE_L0_WAYS;
            set->id[w] = 0u;
            set->px[w] = 0u;
        }
    }
    z->n_used = 0;
    memset(z->listed, 0, sizeof(z->listed));
}

static void l0_domain_set(struct class_l0 *z, uint64_t font, uint32_t fg, uint32_t bg) {
    if (z->valid && z->font == font && z->fg == fg && z->bg == bg) {
        return;
    }
    l0_clear(z);
    z->valid = true;
    z->font = font;
    z->fg = fg;
    z->bg = bg;
}

static void slot_unlink(struct wui_tk_cell_class *k, uint32_t slot) {
    l0_forget(k, slot);
    index_remove(k, slot);
}

static void free_compact(struct wui_tk_cell_class *k) {
    int taken = atomic_load_explicit(&k->cursor, memory_order_relaxed);
    if (taken > k->n_free) {
        taken = k->n_free;
    }
    if (taken > 0) {
        k->n_free -= taken;
    }
    atomic_store_explicit(&k->cursor, 0, memory_order_relaxed);
}

static void class_free(struct wui_tk_cell_class *k) {
    for (int i = 0; i < k->n_slabs; i++) {
        free(k->slabs[i]);
    }
    free(k->slabs);
    free(k->keys);
    free(k->tags);
    free(k->stamps);
    free(k->flags);
    free(k->index);
    free(k->free);
    free(k->l0);
    free(k);
}

static void class_drop(struct wui_tk_cell_cache *c, struct wui_tk_cell_class *k) {
    for (struct wui_tk_cell_class **pp = &c->classes; *pp; pp = &(*pp)->next) {
        if (*pp == k) {
            *pp = k->next;
            break;
        }
    }
    c->bytes -= k->bytes;
    class_free(k);
}

static struct wui_tk_cell_class *class_idle(
    const struct wui_tk_cell_cache *c, const struct wui_tk_cell_class *k) {
    struct wui_tk_cell_class *best = NULL;
    for (struct wui_tk_cell_class *o = c->classes; o; o = o->next) {
        if (o == k || c->clock - o->used < CLASS_KEEP_FRAMES) {
            continue;
        }
        if (!best || c->clock - o->used > c->clock - best->used) {
            best = o;
        }
    }
    return best;
}

static inline size_t slab_cost(const struct wui_tk_cell_class *k) {
    return ((size_t)1 << k->slab_shift) * slot_cost(k) + sizeof(uint32_t *);
}

static struct wui_tk_cell_class *class_donor(
    const struct wui_tk_cell_cache *c, const struct wui_tk_cell_class *k,
    size_t has, size_t need) {
    struct wui_tk_cell_class *best = NULL;
    for (struct wui_tk_cell_class *o = c->classes; o; o = o->next) {
        if (o != k && o->n_slabs && (!best || o->bytes > best->bytes)) {
            best = o;
        }
    }
    if (best && best->bytes - slab_cost(best) >= has + need) {
        return best;
    }
    return NULL;
}

static bool grow_array(void *arr, size_t n, size_t elem) {
    void *old = NULL;
    memcpy(&old, arr, sizeof(old));
    void *p = realloc(old, n * elem);
    if (!p) {
        return false;
    }
    memcpy(arr, &p, sizeof(p));
    return true;
}

static bool index_resize(struct wui_tk_cell_class *k, uint32_t size) {
    struct index_entry *index = (struct index_entry *)calloc(size, sizeof(*index));
    if (!index) {
        return false;
    }
    struct index_entry *old = k->index;
    uint32_t old_size = old ? k->index_mask + 1u : 0u;
    k->index = index;
    k->index_mask = size - 1u;
    for (uint32_t i = 0; i < old_size; i++) {
        if (old[i].slot1) {
            uint32_t slot = (old[i].slot1 & INDEX_SLOT_MASK) - 1u;
            bool spill = (old[i].slot1 & INDEX_SPILL_BIT) != 0u;
            index_insert(k, slot, old[i].tag, spill);
        }
    }
    free(old);
    return true;
}

static void class_shrink(struct wui_tk_cell_cache *c, struct wui_tk_cell_class *k) {
    uint32_t tiles = 1u << k->slab_shift;
    uint32_t first = (uint32_t)k->slots - tiles;
    for (uint32_t s = first; s < (uint32_t)k->slots; s++) {
        if (k->flags[s] & SLOT_LIVE) {
            slot_unlink(k, s);
        }
    }
    int n = 0;
    for (int i = 0; i < k->n_free; i++) {
        if (k->free[i] < first) {
            k->free[n++] = k->free[i];
        }
    }
    k->n_free = n;
    free(k->slabs[--k->n_slabs]);
    k->slots = (int)first;
    if (k->fresh > k->slots) {
        k->fresh = k->slots;
    }
    if (k->hand >= k->fresh) {
        k->hand = 0;
    }
    size_t cost = slab_cost(k);
    k->bytes -= cost;
    c->bytes -= cost;
    if (!k->n_slabs) {
        class_drop(c, k);
        return;
    }
    size_t slots = (size_t)k->slots;
    (void)grow_array(&k->slabs, (size_t)k->n_slabs, sizeof(*k->slabs));
    (void)grow_array(&k->keys, slots, sizeof(*k->keys));
    (void)grow_array(&k->tags, slots, sizeof(*k->tags));
    (void)grow_array(&k->stamps, slots, sizeof(*k->stamps));
    (void)grow_array(&k->flags, slots, sizeof(*k->flags));
    (void)grow_array(&k->free, slots, sizeof(*k->free));
    uint32_t size = k->index_mask + 1u;
    while (size > 64u && size / 2u >= 2u * slots) {
        size /= 2u;
    }
    if (size != k->index_mask + 1u) {
        (void)index_resize(k, size);
    }
}

static bool make_room(
    struct wui_tk_cell_cache *c, const struct wui_tk_cell_class *k,
    size_t has, size_t need) {
    while (c->bytes + need > c->budget) {
        struct wui_tk_cell_class *o = class_idle(c, k);
        if (o) {
            class_drop(c, o);
            continue;
        }
        o = class_donor(c, k, has, need);
        if (!o) {
            return false;
        }
        class_shrink(c, o);
    }
    return true;
}

static bool class_grow(struct wui_tk_cell_cache *c, struct wui_tk_cell_class *k) {
    size_t tiles = (size_t)1 << k->slab_shift;
    size_t need = slab_cost(k);
    if ((size_t)k->slots + tiles > (size_t)(INT32_MAX / 4) ||
        !make_room(c, k, k->bytes, need)) {
        return false;
    }

    size_t slots = (size_t)k->slots + tiles;
    if (!grow_array(&k->slabs, (size_t)k->n_slabs + 1u, sizeof(*k->slabs)) ||
        !grow_array(&k->keys, slots, sizeof(*k->keys)) ||
        !grow_array(&k->tags, slots, sizeof(*k->tags)) ||
        !grow_array(&k->stamps, slots, sizeof(*k->stamps)) ||
        !grow_array(&k->flags, slots, sizeof(*k->flags)) ||
        !grow_array(&k->free, slots, sizeof(*k->free))) {
        return false;
    }
    uint32_t index_size = k->index ? k->index_mask + 1u : 64u;
    while (index_size < 2u * slots) {
        index_size *= 2u;
    }
    if ((!k->index || index_size != k->index_mask + 1u) && !index_resize(k, index_size)) {
        return false;
    }
    uint32_t *slab = (uint32_t *)malloc(tiles * k->tile_px * sizeof(uint32_t));
    if (!slab) {
        return false;
    }

    k->slabs[k->n_slabs++] = slab;
    memset(k->stamps + k->slots, 0, tiles * sizeof(*k->stamps));
    memset(k->flags + k->slots, 0, tiles * sizeof(*k->flags));
    k->slots = (int)slots;
    k->bytes += need;
    c->bytes += need;
    return true;
}

static void take_fresh(struct wui_tk_cell_class *k, int target) {
    while (k->n_free < target && k->fresh < k->slots) {
        k->free[k->n_free++] = (uint32_t)k->fresh++;
    }
}

static void clock_evict(struct wui_tk_cell_class *k, int want) {
    int got = 0;
    for (int scan = 0, limit = 2 * k->fresh; got < want && scan < limit; scan++) {
        if (k->hand >= k->fresh) {
            k->hand = 0;
        }
        uint32_t s = (uint32_t)k->hand++;
        uint8_t f = k->flags[s];
        if (!(f & SLOT_LIVE) || k->stamps[s] == k->last) {
            continue;
        }
        if (f & SLOT_REF) {
            k->flags[s] = (uint8_t)(f & ~SLOT_REF);
            continue;
        }
        slot_unlink(k, s);
        k->flags[s] = 0;
        k->free[k->n_free++] = s;
        got++;
    }
}

static void stamp(struct wui_tk_cell_class *k, uint32_t slot, uint32_t now) {
    if (slot < (uint32_t)k->slots && (k->flags[slot] & SLOT_LIVE)) {
        k->stamps[slot] = now;
        k->flags[slot] |= SLOT_REF;
    }
}

static void l0_stamp(struct wui_tk_cell_class *k) {
    const struct class_l0 *z = k->l0;
    for (int i = 0; i < z->n_used; i++) {
        stamp(k, z->slot[z->used[i]], k->last);
    }
}

static void refill(struct wui_tk_cell_cache *c, struct wui_tk_cell_class *k) {
    int asked = k->asked;
    int target = asked > WUI_TK_CELL_CACHE_REFILL_MIN ? asked : WUI_TK_CELL_CACHE_REFILL_MIN;
    take_fresh(k, target);
    while (k->n_free < target && class_grow(c, k)) {
        take_fresh(k, target);
    }
    bool protect = k->protect;
    k->protect = false;
    int want = target - k->n_free;
    if (want > asked) {
        want = asked;
    }
    if (!protect && want > 0) {
        l0_stamp(k);
        clock_evict(k, want);
    }
}

static struct wui_tk_cell_class *class_get(struct wui_tk_cell_cache *c, wui_tk_vec2i cell) {
    for (struct wui_tk_cell_class *k = c->classes; k; k = k->next) {
        if (wui_tk_vec2i_eq(k->cell, cell)) {
            return k;
        }
    }
    if (cell.x <= 0 || cell.y <= 0 || cell.x > CELL_MAX || cell.y > CELL_MAX) {
        return NULL;
    }

    size_t tile_px = (size_t)cell.x * (size_t)cell.y;
    size_t cost = tile_px * sizeof(uint32_t) + SLOT_META;
    size_t fixed = sizeof(struct wui_tk_cell_class) + sizeof(uint32_t *);
    if (c->budget < fixed || (c->budget - fixed) / cost < WUI_TK_CELL_CACHE_MIN_TILES) {
        return NULL;
    }
    size_t max_tiles = (c->budget - fixed) / cost;
    size_t want = SLAB_BYTES / (tile_px * sizeof(uint32_t));
    if (want < WUI_TK_CELL_CACHE_MIN_TILES) {
        want = WUI_TK_CELL_CACHE_MIN_TILES;
    }
    if (want > max_tiles) {
        want = max_tiles;
    }
    int shift = 0;
    while (((size_t)2 << shift) <= want) {
        shift++;
    }
    if (!make_room(c, NULL, 0,
                   sizeof(struct wui_tk_cell_class) + ((size_t)1 << shift) * cost +
                       sizeof(uint32_t *))) {
        return NULL;
    }

    struct wui_tk_cell_class *k =
        (struct wui_tk_cell_class *)calloc(1, sizeof(*k));
    if (!k) {
        return NULL;
    }
    k->l0 = (struct class_l0 *)calloc(1, sizeof(*k->l0));
    if (!k->l0) {
        free(k);
        return NULL;
    }
    k->cell = cell;
    k->tile_px = tile_px;
    k->slab_shift = shift;
    k->bytes = sizeof(*k);
    c->bytes += k->bytes;
    k->next = c->classes;
    c->classes = k;
    return k;
}

static void worker_reset(struct wui_tk_cell_cache_worker *w, const struct wui_tk_cell_class *k) {
    for (int i = 0; i < w->n_pending; i++) {
        w->pending_index[w->pending[i].pos] = 0;
    }
    w->n_pending = 0;
    if (w->hit_overflow || w->n_hits >= 64) {
        memset(w->hit_filter, 0, sizeof(w->hit_filter));
    } else {
        for (int i = 0; i < w->n_hits; i++) {
            w->hit_filter[w->hits[i] & (HIT_FILTER - 1u)] = 0u;
        }
    }
    w->n_hits = 0;
    w->hit_overflow = false;
    w->asked = 0;
    w->phase = k ? k->phase : 0u;
}

static void clock_tick(struct wui_tk_cell_cache *c) {
    if (++c->clock < 2u) {
        c->clock = 2u;
    }
}

struct wui_tk_cell_cache *wui_tk_cell_cache_create(size_t budget) {
    if (!budget) {
        return NULL;
    }
    struct wui_tk_cell_cache *c = (struct wui_tk_cell_cache *)calloc(1, sizeof(*c));
    if (!c) {
        return NULL;
    }
    c->budget = budget;
    c->clock = 2u;
    return c;
}

void wui_tk_cell_cache_destroy(struct wui_tk_cell_cache *c) {
    if (!c) {
        return;
    }
    while (c->classes) {
        struct wui_tk_cell_class *k = c->classes;
        c->classes = k->next;
        class_free(k);
    }
    free(c);
}

struct wui_tk_cell_cache_worker *wui_tk_cell_cache_worker_create(void) {
    return (struct wui_tk_cell_cache_worker *)calloc(1, sizeof(struct wui_tk_cell_cache_worker));
}

void wui_tk_cell_cache_worker_destroy(struct wui_tk_cell_cache_worker *w) {
    free(w);
}

const struct wui_tk_cell_l0 *wui_tk_cell_class_l0(const struct wui_tk_cell_class *k) {
    return k ? &k->l0->t : &empty_l0;
}

struct wui_tk_cell_class *wui_tk_cell_cache_begin(
    struct wui_tk_cell_cache *c, wui_tk_vec2i cell,
    uint64_t font_version, uint32_t default_fg, uint32_t default_bg, int cells,
    struct wui_tk_cell_cache_worker *const *workers, int n_workers) {
    (void)cells;
    struct wui_tk_cell_class *k = c ? class_get(c, cell) : NULL;
    if (k) {
        k->used = c->clock;
        l0_domain_set(k->l0, font_version, default_fg, default_bg);
        free_compact(k);
        refill(c, k);
        if (k->slots < WUI_TK_CELL_CACHE_MIN_TILES) {
            k = NULL;
        } else {
            k->phase = c->clock;
        }
    }
    if (c && !k) {
        clock_tick(c);
    }
    for (int i = 0; i < n_workers; i++) {
        if (workers[i]) {
            worker_reset(workers[i], k);
        }
    }
    return k;
}

struct wui_tk_cell_tile wui_tk_cell_cache_find_hashed(
    const struct wui_tk_cell_class *k, struct wui_tk_cell_cache_worker *w,
    const struct wui_tk_cell_key *key, uint64_t hash) {
    if (!k || !w || !key->glyph || !k->phase || w->phase != k->phase) {
        return (struct wui_tk_cell_tile){0};
    }
    uint32_t tag = (uint32_t)hash;
    uint32_t s1 = index_find_raw(k, tag, key);
    if (s1) {
        uint32_t slot = (s1 & INDEX_SLOT_MASK) - 1u;
        uint32_t *f = &w->hit_filter[slot & (HIT_FILTER - 1u)];
        if (*f != slot + 1u) {
            *f = slot + 1u;
            if (w->n_hits < WUI_TK_CELL_CACHE_HIT_LOG) {
                w->hits[w->n_hits++] = slot;
            } else {
                w->hit_overflow = true;
            }
        }
        return (struct wui_tk_cell_tile){
            .px = tile_at(k, slot),
            .spill = (s1 & INDEX_SPILL_BIT) != 0u,
        };
    }
    if (w->n_pending) {
        for (uint32_t i = tag & (PENDING_INDEX - 1u);; i = (i + 1u) & (PENDING_INDEX - 1u)) {
            uint16_t e = w->pending_index[i];
            if (!e) {
                break;
            }
            const struct pending *p = &w->pending[e - 1u];
            if (p->tag == tag && wui_tk_cell_key_eq(&k->keys[p->slot], key)) {
                return (struct wui_tk_cell_tile){
                    .px = tile_at(k, p->slot),
                    .spill = p->spill != 0u,
                };
            }
        }
    }
    return (struct wui_tk_cell_tile){0};
}

struct wui_tk_cell_tile wui_tk_cell_cache_find(
    const struct wui_tk_cell_class *k, struct wui_tk_cell_cache_worker *w,
    const struct wui_tk_cell_key *key) {
    if (!k || !w || !key->glyph || !k->phase || w->phase != k->phase) {
        return (struct wui_tk_cell_tile){0};
    }
    return wui_tk_cell_cache_find_hashed(k, w, key, wui_tk_cell_key_hash(key));
}

uint32_t *wui_tk_cell_cache_claim_hashed(
    struct wui_tk_cell_class *k, struct wui_tk_cell_cache_worker *w,
    const struct wui_tk_cell_key *key, uint64_t hash, bool spill) {
    if (!k || !w || !key->glyph || !k->phase || w->phase != k->phase) {
        return NULL;
    }
    uint32_t *set = w->seen[(hash >> 32) & (WUI_TK_CELL_CACHE_SEEN / SEEN_WAYS - 1u)];
    uint32_t mark = (uint32_t)(hash >> 32) | 1u;
    bool seen = false;
    for (int i = 0; i < SEEN_WAYS; i++) {
        seen |= (set[i] == mark);
    }
    if (!seen) {
        memmove(set + 1, set, (SEEN_WAYS - 1) * sizeof(*set));
        set[0] = mark;
        return NULL;
    }
    w->asked++;
    if (w->n_pending >= WUI_TK_CELL_CACHE_PENDING) {
        return NULL;
    }
    int i = atomic_fetch_add_explicit(&k->cursor, 1, memory_order_relaxed);
    if (i >= k->n_free) {
        return NULL;
    }

    uint32_t slot = k->free[k->n_free - 1 - i];
    uint32_t tag = (uint32_t)hash;
    k->keys[slot] = *key;
    k->flags[slot] = spill ? SLOT_SPILL : 0u;
    uint32_t pos = tag & (PENDING_INDEX - 1u);
    while (w->pending_index[pos]) {
        pos = (pos + 1u) & (PENDING_INDEX - 1u);
    }
    w->pending[w->n_pending] = (struct pending){
        .slot = slot,
        .tag = tag,
        .pos = (uint16_t)pos,
        .spill = spill ? 1u : 0u,
    };
    w->pending_index[pos] = (uint16_t)++w->n_pending;

    return tile_at(k, slot);
}

uint32_t *wui_tk_cell_cache_claim(
    struct wui_tk_cell_class *k, struct wui_tk_cell_cache_worker *w,
    const struct wui_tk_cell_key *key, bool spill) {
    if (!k || !w || !key->glyph || !k->phase || w->phase != k->phase) {
        return NULL;
    }
    return wui_tk_cell_cache_claim_hashed(k, w, key, wui_tk_cell_key_hash(key), spill);
}

void wui_tk_cell_cache_publish(
    struct wui_tk_cell_cache *c, struct wui_tk_cell_class *k,
    struct wui_tk_cell_cache_worker *const *workers, int n_workers) {
    if (!c || !k || !k->phase) {
        return;
    }
    uint32_t now = c->clock;
    free_compact(k);
    int asked = 0;
    bool overflow = false;
    for (int i = 0; i < n_workers; i++) {
        struct wui_tk_cell_cache_worker *w = workers[i];
        if (!w || w->phase != k->phase) {
            continue;
        }
        asked += w->asked;
        overflow |= w->hit_overflow;
        for (int j = 0; j < w->n_pending; j++) {
            uint32_t s = w->pending[j].slot, tag = w->pending[j].tag;
            if (index_find_raw(k, tag, &k->keys[s])) {
                k->flags[s] = 0;
                k->free[k->n_free++] = s;
                continue;
            }
            index_insert(k, s, tag, w->pending[j].spill != 0u);
            k->tags[s] = tag;
            k->flags[s] |= SLOT_LIVE;
            stamp(k, s, now);
            if (l0_domain(k, &k->keys[s])) {
                l0_fill(k, s);
            }
        }
        for (int j = 0; j < w->n_hits; j++) {
            uint32_t s = w->hits[j];
            stamp(k, s, now);
            if (l0_domain(k, &k->keys[s])) {
                l0_fill(k, s);
            }
        }
        w->phase = 0;
    }
    k->asked = asked;
    k->protect = overflow;
    k->last = now;
    k->phase = 0;
    clock_tick(c);
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
