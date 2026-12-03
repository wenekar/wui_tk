/* Multi-codepoint grapheme cluster interning table with per-session epoch invalidation. */

#include "font/internal/cell_font.h"
#include "font/internal/session.h"

#include "wui_tk/font.h"
#include "wui_tk/str.h"
#include "wui_tk/unicode.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define MAX_CLUSTERS 65536u
#define INDEX_INIT_SIZE (2u * MAX_CLUSTERS)

static void grapheme_reset(wui_tk_font_session *session) {
    session->intern.arena_len = 0u;
    session->intern.num_entries = 0u;
    if (session->intern.index_table) {
        memset(session->intern.index_table, 0,
               session->intern.index_size * sizeof(*session->intern.index_table));
    }
    atomic_fetch_add_explicit(&session->intern.epoch, 1u, memory_order_release);
}

static uint64_t hash_cps(const uint32_t *cps, int len) {
    uint64_t h = WUI_TK_HASH64_BASIS;
    for (int i = 0; i < len; i++) {
        h = wui_tk_hash64_step(h, cps[i]);
    }
    return wui_tk_hash64_finish(h);
}

static inline bool entry_matches(const wui_tk_font_session *session,
                                 const wui_tk_intern_entry *e,
                                 const uint32_t *cps, int len, uint64_t h) {
    if (e->hash != h || (int)e->len != len) {
        return false;
    }
    if (e->cp0 != cps[0] || e->cp1 != cps[1]) {
        return false;
    }
    if (len == 2) {
        return true;
    }
    return memcmp(&session->intern.arena[e->offset], &cps[2],
                  (size_t)(len - 2) * sizeof(*cps)) == 0;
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

static uint32_t lookup_locked(const wui_tk_font_session *session, const uint32_t *cps,
                              int len, uint64_t h) {
    if (!session->intern.index_table) {
        return 0u;
    }
    size_t mask = session->intern.index_size - 1u;
    size_t slot = (size_t)(h & mask);
    uint32_t idx;
    while ((idx = session->intern.index_table[slot]) != 0u) {
        if (entry_matches(session, &session->intern.entries[idx - 1u], cps, len, h)) {
            return WUI_TK_GRAPHEME_HANDLE_BASE + (idx - 1u);
        }
        slot = (slot + 1u) & mask;
    }
    return 0u;
}

static uint32_t glyph_intern_locked(wui_tk_font_session *session,
                                    const uint32_t *cps, int len) {
    if (!cps || len <= 0) {
        return 0u;
    }
    if (len == 1) {
        return cps[0];
    }
    if (len > WUI_TK_GRAPHEME_MAX_LEN) {
        len = WUI_TK_GRAPHEME_MAX_LEN;
    }

    if (!session->intern.index_table) {
        session->intern.index_size = INDEX_INIT_SIZE;
        session->intern.index_table =
            (uint32_t *)calloc(session->intern.index_size, sizeof(*session->intern.index_table));
        if (!session->intern.index_table) {
            session->intern.index_size = 0u;
            return cps[0];
        }
    }

    uint64_t h = hash_cps(cps, len);
    /* Existing sequences keep their ID even when the table is full. */
    uint32_t found = lookup_locked(session, cps, len, h);
    if (found) {
        return found;
    }

    if (session->intern.num_entries >= MAX_CLUSTERS) {
        grapheme_reset(session);
    }
    size_t slot;
    for (;;) {
        slot = (size_t)(h & (session->intern.index_size - 1u));
        uint32_t idx;
        while ((idx = session->intern.index_table[slot]) != 0u) {
            uint32_t entry_idx = idx - 1u;
            const wui_tk_intern_entry *e = &session->intern.entries[entry_idx];
            if (entry_matches(session, e, cps, len, h)) {
                return WUI_TK_GRAPHEME_HANDLE_BASE + entry_idx;
            }
            slot = (slot + 1u) & (session->intern.index_size - 1u);
        }
        if ((session->intern.num_entries + 1u) * 2u < session->intern.index_size) {
            break;
        }
        size_t want = session->intern.index_size * 2u;
        uint32_t *next = (uint32_t *)calloc(want, sizeof(*next));
        if (!next) {
            return cps[0];
        }
        for (size_t s = 0u; s < session->intern.index_size; s++) {
            uint32_t eidx = session->intern.index_table[s];
            if (!eidx) {
                continue;
            }
            const wui_tk_intern_entry *e = &session->intern.entries[eidx - 1u];
            size_t ns = (size_t)(e->hash & (want - 1u));
            while (next[ns]) {
                ns = (ns + 1u) & (want - 1u);
            }
            next[ns] = eidx;
        }
        free(session->intern.index_table);
        session->intern.index_table = next;
        session->intern.index_size = want;
    }

    void *entries_buf = session->intern.entries;
    if (!grow_buf(&entries_buf, &session->intern.entries_cap,
                  session->intern.num_entries + 1u, sizeof(*session->intern.entries))) {
        return cps[0];
    }
    session->intern.entries = (wui_tk_intern_entry *)entries_buf;

    uint32_t offset = 0u;
    if (len > 2) {
        size_t extra = (size_t)(len - 2);
        void *arena_buf = session->intern.arena;
        if (!grow_buf(&arena_buf, &session->intern.arena_cap,
                      session->intern.arena_len + extra, sizeof(*session->intern.arena))) {
            return cps[0];
        }
        session->intern.arena = (uint32_t *)arena_buf;
        memcpy(&session->intern.arena[session->intern.arena_len], &cps[2],
               extra * sizeof(*cps));
        offset = (uint32_t)session->intern.arena_len;
        session->intern.arena_len += extra;
    }

    session->intern.entries[session->intern.num_entries] = (wui_tk_intern_entry){
        .hash = h,
        .offset = offset,
        .len = (uint32_t)len,
        .cp0 = cps[0],
        .cp1 = cps[1]
    };
    session->intern.index_table[slot] = (uint32_t)(session->intern.num_entries + 1u);
    return WUI_TK_GRAPHEME_HANDLE_BASE + (uint32_t)session->intern.num_entries++;
}

uint32_t wui_tk_glyph_intern(wui_tk_font_session *session, const uint32_t *cps, int len) {
    if (!cps || len <= 0) {
        return 0u;
    }
    if (!session) {
        return cps[0];
    }
    wui_tk_font_mutex_lock(&session->intern.mu);
    uint32_t r = glyph_intern_locked(session, cps, len);
    wui_tk_font_mutex_unlock(&session->intern.mu);
    return r;
}

static int glyph_intern_expand_locked(const wui_tk_font_session *session, uint32_t c,
                                      uint32_t *out, size_t out_cap) {
    if (!out || !out_cap) {
        return 0;
    }
    if (!wui_tk_grapheme_is_handle(c)) {
        out[0] = c;
        return 1;
    }
    uint32_t i = c - WUI_TK_GRAPHEME_HANDLE_BASE;
    if (i >= session->intern.num_entries) {
        out[0] = 0xFFFDu;
        return 1;
    }
    const wui_tk_intern_entry *e = &session->intern.entries[i];
    if (e->len > out_cap) {
        out[0] = 0xFFFDu;
        return 1;
    }
    out[0] = e->cp0;
    if (e->len > 1u) {
        out[1] = e->cp1;
    }
    if (e->len > 2u) {
        memcpy(&out[2], &session->intern.arena[e->offset],
               (size_t)(e->len - 2u) * sizeof(*out));
    }
    return (int)e->len;
}

int wui_tk_glyph_intern_expand(wui_tk_font_session *session, uint32_t c,
                               uint32_t *out, size_t out_cap) {
    if (!out || !out_cap) {
        return 0;
    }
    if (!wui_tk_grapheme_is_handle(c)) {
        out[0] = c;
        return 1;
    }
    if (!session) {
        out[0] = 0xFFFDu;
        return 1;
    }
    wui_tk_font_mutex_lock(&session->intern.mu);
    int r = glyph_intern_expand_locked(session, c, out, out_cap);
    wui_tk_font_mutex_unlock(&session->intern.mu);
    return r;
}

uint32_t wui_tk_glyph_intern_epoch(const wui_tk_font_session *session) {
    return session ? atomic_load_explicit(&session->intern.epoch, memory_order_acquire) : 0u;
}

void wui_tk_glyph_intern_reset(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    wui_tk_font_mutex_lock(&session->intern.mu);
    free(session->intern.arena);
    session->intern.arena = NULL;
    session->intern.arena_len = 0u;
    session->intern.arena_cap = 0u;
    free(session->intern.entries);
    session->intern.entries = NULL;
    session->intern.num_entries = 0u;
    session->intern.entries_cap = 0u;
    free(session->intern.index_table);
    session->intern.index_table = NULL;
    session->intern.index_size = 0u;
    atomic_fetch_add_explicit(&session->intern.epoch, 1u, memory_order_release);
    wui_tk_font_mutex_unlock(&session->intern.mu);
}
