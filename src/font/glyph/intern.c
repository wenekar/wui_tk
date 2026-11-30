/* Multi-codepoint grapheme cluster interning table with epoch invalidation. */

#include "font/internal/cell_font.h"

#include "wui_tk/font.h"
#include "wui_tk/str.h"
#include "wui_tk/unicode.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
typedef SRWLOCK wui_tk_intern_mutex;
#  define WUI_TK_INTERN_MUTEX_INIT SRWLOCK_INIT
static inline void intern_lock(wui_tk_intern_mutex *m) { AcquireSRWLockExclusive(m); }
static inline void intern_unlock(wui_tk_intern_mutex *m) { ReleaseSRWLockExclusive(m); }
#else
#  include <pthread.h>
typedef pthread_mutex_t wui_tk_intern_mutex;
#  define WUI_TK_INTERN_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
static inline void intern_lock(wui_tk_intern_mutex *m) { pthread_mutex_lock(m); }
static inline void intern_unlock(wui_tk_intern_mutex *m) { pthread_mutex_unlock(m); }
#endif

#define MAX_CLUSTERS 65536u
#define INDEX_INIT_SIZE (2u * MAX_CLUSTERS)

struct intern_entry {
    uint64_t hash;
    uint32_t offset;
    uint32_t len;
    uint32_t cp0;
    uint32_t cp1;
};

_Static_assert(sizeof(struct intern_entry) == 24,
               "struct intern_entry must stay 24 bytes");

static uint32_t *arena;
static size_t arena_len;
static size_t arena_cap;
static struct intern_entry *entries;
static size_t num_entries;
static size_t entries_cap;
static uint32_t *index_table;
static size_t index_size;
static _Atomic uint32_t intern_epoch;

static wui_tk_intern_mutex grapheme_mu = WUI_TK_INTERN_MUTEX_INIT;

static void grapheme_reset(void) {
    arena_len = 0u;
    num_entries = 0u;
    if (index_table) {
        memset(index_table, 0, index_size * sizeof(*index_table));
    }
    atomic_fetch_add_explicit(&intern_epoch, 1u, memory_order_release);
}

static uint64_t hash_cps(const uint32_t *cps, int len) {
    uint64_t h = WUI_TK_HASH64_BASIS;
    for (int i = 0; i < len; i++) {
        h = wui_tk_hash64_step(h, cps[i]);
    }
    return wui_tk_hash64_finish(h);
}

static inline bool entry_matches(const struct intern_entry *e, const uint32_t *cps,
                                 int len, uint64_t h) {
    if (e->hash != h || (int)e->len != len) {
        return false;
    }
    if (e->cp0 != cps[0] || e->cp1 != cps[1]) {
        return false;
    }
    if (len == 2) {
        return true;
    }
    return memcmp(&arena[e->offset], &cps[2], (size_t)(len - 2) * sizeof(*cps)) == 0;
}

static bool grow_buf(void **buf, size_t *cap, size_t need, size_t item) {
    if (need <= *cap) {
        return true;
    }
    size_t want = *cap ? *cap * 2u : 256u;
    while (want < need) {
        want *= 2u;
    }
    void *next = realloc(*buf, want * item);
    if (!next) {
        return false;
    }
    *buf = next;
    *cap = want;
    return true;
}

static uint32_t lookup_locked(const uint32_t *cps, int len, uint64_t h) {
    if (!index_table) {
        return 0u;
    }
    size_t mask = index_size - 1u;
    size_t slot = (size_t)(h & mask);
    uint32_t idx;
    while ((idx = index_table[slot]) != 0u) {
        if (entry_matches(&entries[idx - 1u], cps, len, h)) {
            return WUI_TK_GRAPHEME_HANDLE_BASE + (idx - 1u);
        }
        slot = (slot + 1u) & mask;
    }
    return 0u;
}

static uint32_t glyph_intern_locked(const uint32_t *cps, int len) {
    if (!cps || len <= 0) {
        return 0u;
    }
    if (len == 1) {
        return cps[0];
    }
    if (len > WUI_TK_GRAPHEME_MAX_LEN) {
        len = WUI_TK_GRAPHEME_MAX_LEN;
    }

    if (!index_table) {
        index_size = INDEX_INIT_SIZE;
        index_table = (uint32_t *)calloc(index_size, sizeof(*index_table));
        if (!index_table) {
            return cps[0];
        }
    }

    uint64_t h = hash_cps(cps, len);
    /* Existing sequences keep their ID even when the table is full. */
    uint32_t found = lookup_locked(cps, len, h);
    if (found) {
        return found;
    }

    if (num_entries >= MAX_CLUSTERS) {
        grapheme_reset();
    }
    size_t slot;
    for (;;) {
        slot = (size_t)(h & (index_size - 1u));
        uint32_t idx;
        while ((idx = index_table[slot]) != 0u) {
            uint32_t entry_idx = idx - 1u;
            const struct intern_entry *e = &entries[entry_idx];
            if (entry_matches(e, cps, len, h)) {
                return WUI_TK_GRAPHEME_HANDLE_BASE + entry_idx;
            }
            slot = (slot + 1u) & (index_size - 1u);
        }
        if ((num_entries + 1u) * 2u < index_size) {
            break;
        }
        size_t want = index_size * 2u;
        uint32_t *next = (uint32_t *)calloc(want, sizeof(*next));
        if (!next) {
            return cps[0];
        }
        for (size_t s = 0u; s < index_size; s++) {
            uint32_t eidx = index_table[s];
            if (!eidx) {
                continue;
            }
            const struct intern_entry *e = &entries[eidx - 1u];
            size_t ns = (size_t)(e->hash & (want - 1u));
            while (next[ns]) {
                ns = (ns + 1u) & (want - 1u);
            }
            next[ns] = eidx;
        }
        free(index_table);
        index_table = next;
        index_size = want;
    }

    void *entries_buf = entries;
    if (!grow_buf(&entries_buf, &entries_cap, num_entries + 1u, sizeof(*entries))) {
        return cps[0];
    }
    entries = (struct intern_entry *)entries_buf;

    uint32_t offset = 0u;
    if (len > 2) {
        size_t extra = (size_t)(len - 2);
        void *arena_buf = arena;
        if (!grow_buf(&arena_buf, &arena_cap, arena_len + extra, sizeof(*arena))) {
            return cps[0];
        }
        arena = (uint32_t *)arena_buf;
        memcpy(&arena[arena_len], &cps[2], extra * sizeof(*cps));
        offset = (uint32_t)arena_len;
        arena_len += extra;
    }

    entries[num_entries] = (struct intern_entry){
        .hash = h,
        .offset = offset,
        .len = (uint32_t)len,
        .cp0 = cps[0],
        .cp1 = cps[1]
    };
    index_table[slot] = (uint32_t)(num_entries + 1u);
    return WUI_TK_GRAPHEME_HANDLE_BASE + (uint32_t)num_entries++;
}

uint32_t wui_tk_glyph_intern(const uint32_t *cps, int len) {
    intern_lock(&grapheme_mu);
    uint32_t r = glyph_intern_locked(cps, len);
    intern_unlock(&grapheme_mu);
    return r;
}

static int glyph_intern_expand_locked(uint32_t c, uint32_t *out, size_t out_cap) {
    if (!out || !out_cap) {
        return 0;
    }
    if (!wui_tk_grapheme_is_handle(c)) {
        out[0] = c;
        return 1;
    }
    uint32_t i = c - WUI_TK_GRAPHEME_HANDLE_BASE;
    if (i >= num_entries) {
        out[0] = 0xFFFDu;
        return 1;
    }
    const struct intern_entry *e = &entries[i];
    if (e->len > out_cap) {
        out[0] = 0xFFFDu;
        return 1;
    }
    out[0] = e->cp0;
    if (e->len > 1u) {
        out[1] = e->cp1;
    }
    if (e->len > 2u) {
        memcpy(&out[2], &arena[e->offset], (size_t)(e->len - 2u) * sizeof(*out));
    }
    return (int)e->len;
}

int wui_tk_glyph_intern_expand(uint32_t c, uint32_t *out, size_t out_cap) {
    intern_lock(&grapheme_mu);
    int r = glyph_intern_expand_locked(c, out, out_cap);
    intern_unlock(&grapheme_mu);
    return r;
}

uint32_t wui_tk_glyph_intern_epoch(void) {
    return atomic_load_explicit(&intern_epoch, memory_order_acquire);
}

void wui_tk_glyph_intern_reset(void) {
    intern_lock(&grapheme_mu);
    free(arena);
    arena = NULL;
    arena_len = 0u;
    arena_cap = 0u;
    free(entries);
    entries = NULL;
    num_entries = 0u;
    entries_cap = 0u;
    free(index_table);
    index_table = NULL;
    index_size = 0u;
    atomic_fetch_add_explicit(&intern_epoch, 1u, memory_order_release);
    intern_unlock(&grapheme_mu);
}
