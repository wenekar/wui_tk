/* Lock-free per-instance glyph cache, pooled slot allocator, and cell-font lifecycle. */

#define _GNU_SOURCE
#include "font/internal/cell_font.h"
#include "font/internal/cell_resolver.h"
#include "font/internal/glyph.h"
#include "font/internal/session.h"
#include "font/internal/shared.h"

#include <wui_tk/str.h>
#include <wui_tk/unicode.h>

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <malloc.h>
static inline void *inst_alloc64(size_t sz) { return _aligned_malloc((sz + 63u) & ~(size_t)63u, 64u); }
static inline void inst_free64(void *p) { _aligned_free(p); }
#else
#  include <pthread.h>
static inline void *inst_alloc64(size_t sz) { return aligned_alloc(64u, (sz + 63u) & ~(size_t)63u); }
static inline void inst_free64(void *p) { free(p); }
#endif

static void glyph_cache_drain_stale(wui_tk_font_session *session);

void wui_tk_glyph_cache_set_parallel(wui_tk_font_session *session, bool on) {
    if (!session) {
        return;
    }
    atomic_store_explicit(&session->cache.parallel, on, memory_order_release);
    if (!on) {
        glyph_cache_drain_stale(session);
    }
}

#define TLS_POOL_MAX 128u
#define GLOBAL_POOL_MAX 256u

_Static_assert(WUI_TK_BK_RUN_DATA + 1 == WUI_TK_BUF_KIND_COUNT,
               "WUI_TK_BUF_KIND_COUNT must match the highest buffer kind");

static _Thread_local wui_tk_bufhead *tls_pool;
static _Thread_local uint32_t tls_pool_count;
static _Thread_local wui_tk_bufhead *tls_defer;
static _Thread_local uint64_t tls_defer_session_id;

#ifndef _WIN32
static pthread_once_t glyph_tls_once = PTHREAD_ONCE_INIT;
static pthread_key_t glyph_tls_key;
static bool glyph_tls_ready;
static _Thread_local bool glyph_tls_registered;

static void glyph_tls_destructor(void *ptr) {
    (void)ptr;
    glyph_tls_registered = false;
    wui_tk_glyph_cache_thread_detach();
}

static void glyph_tls_key_init(void) {
    glyph_tls_ready = (pthread_key_create(&glyph_tls_key, glyph_tls_destructor) == 0);
}

void wui_tk_glyph_cache_tls_register(void) {
    if (WUI_TK_EXPECT(glyph_tls_registered, 1)) {
        return;
    }
    (void)pthread_once(&glyph_tls_once, glyph_tls_key_init);
    if (glyph_tls_ready &&
        pthread_setspecific(glyph_tls_key, &glyph_tls_registered) == 0) {
        glyph_tls_registered = true;
    }
}

static void glyph_tls_unregister(void) {
    if (glyph_tls_registered) {
        (void)pthread_setspecific(glyph_tls_key, NULL);
        glyph_tls_registered = false;
    }
}
#else
void wui_tk_glyph_cache_tls_register(void) {}
static void glyph_tls_unregister(void) {}
#endif

static inline bool buf_cap_matches(uint8_t kind, uint32_t have, uint32_t want) {
    /* Single-glyph slots require exact capacity so they do not occupy
     * multi-cell run arrays that retain glyph buffers. */
    if (kind == WUI_TK_BK_GLYPH_ARR && want == 1u) {
        return have == 1u;
    }
    return have >= want;
}

static void bufhead_free(wui_tk_bufhead *h) {
    if (h->kind == WUI_TK_BK_GLYPH_ARR) {
        wui_tk_glyph *gs = (wui_tk_glyph *)(h + 1);
        for (uint32_t i = 0u; i < h->cap; i++) {
            wui_tk_glyph_release(&gs[i]);
        }
    }
    free(h);
}

static void bufhead_free_deep(wui_tk_bufhead *h) {
    if (h->kind == WUI_TK_BK_RUN_DATA) {
        wui_tk_run_data *rd = (wui_tk_run_data *)(h + 1);
        if (rd->cells) {
            bufhead_free((wui_tk_bufhead *)rd->cells - 1);
            rd->cells = NULL;
        }
        if (rd->tiles) {
            bufhead_free((wui_tk_bufhead *)rd->tiles - 1);
            rd->tiles = NULL;
        }
    }
    bufhead_free(h);
}

static void tls_pool_push(wui_tk_bufhead *h) {
    if (tls_pool_count >= TLS_POOL_MAX) {
        bufhead_free(h);
        return;
    }
    wui_tk_glyph_cache_tls_register();
    h->next = tls_pool;
    tls_pool = h;
    tls_pool_count++;
}

static void global_pool_push_locked(wui_tk_font_session *session, wui_tk_bufhead *h,
                                    wui_tk_bufhead **overflow) {
    uint32_t k = h->kind;
    if (k >= WUI_TK_BUF_KIND_COUNT || session->cache.global_pool_count[k] >= GLOBAL_POOL_MAX) {
        h->next = *overflow;
        *overflow = h;
        return;
    }
    h->next = session->cache.global_pool[k];
    session->cache.global_pool[k] = h;
    session->cache.global_pool_count[k]++;
    atomic_store_explicit(&session->cache.global_pool_nonempty[k], true, memory_order_release);
}

static void global_pool_clear(wui_tk_font_session *session) {
    wui_tk_bufhead *lists[WUI_TK_BUF_KIND_COUNT];
    wui_tk_font_mutex_lock(&session->cache.pool_mu);
    for (int k = 0; k < WUI_TK_BUF_KIND_COUNT; k++) {
        lists[k] = session->cache.global_pool[k];
        session->cache.global_pool[k] = NULL;
        session->cache.global_pool_count[k] = 0u;
        atomic_store_explicit(&session->cache.global_pool_nonempty[k], false, memory_order_relaxed);
    }
    wui_tk_font_mutex_unlock(&session->cache.pool_mu);
    for (int k = 0; k < WUI_TK_BUF_KIND_COUNT; k++) {
        while (lists[k]) {
            wui_tk_bufhead *h = lists[k];
            lists[k] = h->next;
            bufhead_free(h);
        }
    }
}

void *wui_tk_buf_new(wui_tk_font_session *session, uint8_t kind, uint32_t cap, size_t size) {
    if (kind >= WUI_TK_BUF_KIND_COUNT || cap > ((1u << 29) - 1u)) {
        return NULL;
    }
    for (wui_tk_bufhead **pp = &tls_pool; *pp; pp = &(*pp)->next) {
        if ((*pp)->kind == kind && buf_cap_matches(kind, (*pp)->cap, cap)) {
            wui_tk_bufhead *h = *pp;
            *pp = h->next;
            tls_pool_count--;
            return h + 1;
        }
    }
    if (session &&
        atomic_load_explicit(&session->cache.global_pool_nonempty[kind], memory_order_acquire)) {
        wui_tk_font_mutex_lock(&session->cache.pool_mu);
        for (wui_tk_bufhead **pp = &session->cache.global_pool[kind]; *pp; pp = &(*pp)->next) {
            if (buf_cap_matches(kind, (*pp)->cap, cap)) {
                wui_tk_bufhead *h = *pp;
                *pp = h->next;
                session->cache.global_pool_count[kind]--;
                if (!session->cache.global_pool[kind]) {
                    atomic_store_explicit(&session->cache.global_pool_nonempty[kind], false,
                                          memory_order_relaxed);
                }
                wui_tk_font_mutex_unlock(&session->cache.pool_mu);
                return h + 1;
            }
        }
        wui_tk_font_mutex_unlock(&session->cache.pool_mu);
    }
    wui_tk_bufhead *h = (wui_tk_bufhead *)malloc(sizeof(*h) + size);
    if (!h) {
        return NULL;
    }
    h->kind = kind & 7u;
    h->cap = cap & ((1u << 29) - 1u);
    if (kind == WUI_TK_BK_GLYPH_ARR || kind == WUI_TK_BK_RUN_DATA) {
        memset(h + 1, 0, size);
    }
    return h + 1;
}

/* Returns h (and any child cells/tiles buffers of a run entry) directly to the
 * calling thread's buffer pool without touching any session pointer. */
static void bufhead_teardown_to_pool(wui_tk_bufhead *h) {
    if (h->kind == WUI_TK_BK_RUN_DATA) {
        wui_tk_run_data *rd = (wui_tk_run_data *)(h + 1);
        if (rd->cells) {
            tls_pool_push((wui_tk_bufhead *)rd->cells - 1);
            rd->cells = NULL;
        }
        if (rd->tiles) {
            tls_pool_push((wui_tk_bufhead *)rd->tiles - 1);
            rd->tiles = NULL;
        }
    }
    tls_pool_push(h);
}

void wui_tk_buf_retire(wui_tk_font_session *session, void *p) {
    if (!p) {
        return;
    }
    wui_tk_bufhead *h = (wui_tk_bufhead *)p - 1;
    if (session && atomic_load_explicit(&session->cache.parallel, memory_order_relaxed)) {
        if (tls_defer && tls_defer_session_id != session->id) {
            wui_tk_glyph_cache_flush_deferred();
        }
        wui_tk_glyph_cache_tls_register();
        tls_defer_session_id = session->id;
        h->next = tls_defer;
        tls_defer = h;
        return;
    }
    bufhead_teardown_to_pool(h);
}

void wui_tk_glyph_cache_flush_deferred(void) {
    while (tls_defer) {
        wui_tk_bufhead *h = tls_defer;
        tls_defer = h->next;
        bufhead_teardown_to_pool(h);
    }
    tls_defer_session_id = 0u;
}

void wui_tk_buf_retire_run(wui_tk_font_session *session, void *p) {
    if (!session || !p) {
        return;
    }
    wui_tk_bufhead *h = (wui_tk_bufhead *)p - 1;
    wui_tk_bufhead *head = atomic_load_explicit(&session->cache.retire_pending,
                                                memory_order_relaxed);
    do {
        h->next = head;
    } while (!atomic_compare_exchange_weak_explicit(
        &session->cache.retire_pending, &head, h,
        memory_order_acq_rel, memory_order_relaxed));
}

void wui_tk_glyph_cache_flush_frame(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    if (atomic_load_explicit(&session->cache.retire_pending, memory_order_relaxed)) {
        wui_tk_bufhead *list = atomic_exchange_explicit(
            &session->cache.retire_pending, NULL, memory_order_acquire);
        wui_tk_bufhead *overflow = NULL;
        if (list) {
            wui_tk_font_mutex_lock(&session->cache.pool_mu);
            while (list) {
                wui_tk_bufhead *h = list;
                list = h->next;
                if (h->kind == WUI_TK_BK_RUN_DATA) {
                    wui_tk_run_data *rd = (wui_tk_run_data *)(h + 1);
                    if (rd->cells) {
                        global_pool_push_locked(session, (wui_tk_bufhead *)rd->cells - 1, &overflow);
                        rd->cells = NULL;
                    }
                    if (rd->tiles) {
                        global_pool_push_locked(session, (wui_tk_bufhead *)rd->tiles - 1, &overflow);
                        rd->tiles = NULL;
                    }
                }
                global_pool_push_locked(session, h, &overflow);
            }
            wui_tk_font_mutex_unlock(&session->cache.pool_mu);
        }
        while (overflow) {
            wui_tk_bufhead *h = overflow;
            overflow = h->next;
            bufhead_free(h);
        }
    }
    if (tls_defer && tls_defer_session_id == session->id) {
        wui_tk_glyph_cache_flush_deferred();
    }
}

void wui_tk_release_glyphs(wui_tk_glyph *gs, int n) {
    for (int i = 0; i < n; i++) {
        wui_tk_glyph_release(&gs[i]);
        gs[i] = (wui_tk_glyph){0};
    }
}

static _Thread_local wui_tk_glyph glyph_scratch;

const wui_tk_glyph *wui_tk_glyph_scratch_fill(const wui_tk_font_instance *fi,
                                              uint32_t cp, uint16_t style) {
    wui_tk_glyph_cache_tls_register();
    wui_tk_release_glyphs(&glyph_scratch, 1);
    wui_tk_font_instance_render_glyph(fi, cp, style, &glyph_scratch);
    return &glyph_scratch;
}

void *wui_tk_cache_slot_fill(wui_tk_font_session *session, wui_tk_cache_slot *slot,
                             uint32_t key, uint32_t cp, uint16_t flags,
                             const wui_tk_slot_fill_ops *ops) {
    bool parallel = session &&
        atomic_load_explicit(&session->cache.parallel, memory_order_relaxed);
    void *old = parallel ? NULL : atomic_load_explicit(&slot->payload, memory_order_relaxed);
    void *p = ops->produce(cp, flags, old, ops->ctx);
    if (!p) {
        return ops->slow(cp, flags, ops->ctx);
    }
    ((wui_tk_bufhead *)p - 1)->key = key;
    void *prev = atomic_exchange_explicit(&slot->payload, p, memory_order_acq_rel);
    if (prev != p) {
        wui_tk_buf_retire(session, prev);
    }
    return p;
}

struct glyph_fill_ctx {
    wui_tk_font_instance *fi;
    uint8_t phase;
};

static inline void glyph_fill_args(uint16_t flags, void *ctx, uint8_t *phase,
                                   wui_tk_font_instance **fi) {
    const struct glyph_fill_ctx *c = (const struct glyph_fill_ctx *)ctx;
    *phase = c ? c->phase : 0u;
    *fi = c ? c->fi : NULL;
    (void)flags;
}

static void *glyph_slot_produce(uint32_t cp, uint16_t flags, void *old, void *ctx) {
    wui_tk_font_instance *fi = NULL;
    uint8_t phase = 0u;
    glyph_fill_args(flags, ctx, &phase, &fi);
    if (!fi) {
        return NULL;
    }
    wui_tk_glyph *g = (wui_tk_glyph *)old;
    if (!g) {
        g = (wui_tk_glyph *)wui_tk_buf_new(fi->session, WUI_TK_BK_GLYPH_ARR, 1u, sizeof(*g));
        if (!g) {
            return NULL;
        }
    }
    wui_tk_font_instance_render_glyph_at(fi, cp, flags, phase, g);
    return g;
}

static void *glyph_slot_slow(uint32_t cp, uint16_t flags, void *ctx) {
    wui_tk_font_instance *fi = NULL;
    uint8_t phase = 0u;
    glyph_fill_args(flags, ctx, &phase, &fi);
    if (!fi) {
        return NULL;
    }
    if (!phase) {
        return (void *)wui_tk_glyph_scratch_fill(fi, cp, flags);
    }
    wui_tk_glyph_cache_tls_register();
    wui_tk_release_glyphs(&glyph_scratch, 1);
    wui_tk_font_instance_render_glyph_at(fi, cp, flags, phase, &glyph_scratch);
    return &glyph_scratch;
}

static inline const wui_tk_glyph *slot_fill(wui_tk_font_instance *fi, wui_tk_cache_slot *slot,
                                            uint32_t cp, uint16_t flags, uint8_t phase) {
    uint32_t key = wui_tk_glyph_key_at(cp, flags, phase);
    void *p = wui_tk_cache_slot_lookup(slot, key);
    if (WUI_TK_EXPECT(p != NULL, 1)) {
        return (const wui_tk_glyph *)p;
    }

    struct glyph_fill_ctx ctx = { .fi = fi, .phase = phase };
    const wui_tk_slot_fill_ops ops = { glyph_slot_produce, glyph_slot_slow, &ctx };
    return (const wui_tk_glyph *)wui_tk_cache_slot_fill(fi->session, slot, key, cp, flags, &ops);
}

wui_tk_cache_slot *wui_tk_slot_cache_ensure(_Atomic(wui_tk_cache_slot *) *ptr, int count) {
    wui_tk_cache_slot *cache = atomic_load_explicit(ptr, memory_order_acquire);
    if (cache) {
        return cache;
    }
    cache = (wui_tk_cache_slot *)calloc((size_t)count, sizeof(*cache));
    if (!cache) {
        return NULL;
    }
    wui_tk_cache_slot *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(ptr, &expected, cache,
            memory_order_release, memory_order_acquire)) {
        free(cache);
        cache = expected;
    }
    return cache;
}

_Static_assert(WUI_TK_FONT_STYLE_BOLD == (1u << 0) &&
               WUI_TK_FONT_STYLE_ITALIC == (1u << 1) &&
               WUI_TK_FONT_STYLE_EMOJI == (1u << 6) &&
               WUI_TK_FONT_STYLE_TEXT == (1u << 7) &&
               WUI_TK_FONT_STYLE_WIDE == (1u << 8),
               "cluster_cache_key() bit packing assumes style flag positions");

static _Thread_local uint32_t cjk_victim;

static inline uint32_t cluster_cache_key(uint32_t handle_idx, uint16_t style,
                                         uint8_t phase, uint32_t epoch) {
    uint32_t s5 = (uint32_t)(style & 3u) | (((uint32_t)style >> 4) & 0x1Cu);
    return (handle_idx & 0xFFFFu) |
           (s5 << 16) |
           ((uint32_t)(phase & WUI_TK_GLYPH_KEY_PHASE_MAX) << 21) |
           ((epoch & 0x1FFu) << 23);
}

static const wui_tk_glyph *cluster_cache_fetch(wui_tk_font_instance *fi, uint32_t cp,
                                               uint16_t style, uint8_t phase) {
    uint32_t handle_idx = cp - WUI_TK_GRAPHEME_HANDLE_BASE;
    struct glyph_fill_ctx ctx = { .fi = fi, .phase = phase };
    if (handle_idx >= 65536u) {
        return (const wui_tk_glyph *)glyph_slot_slow(cp, style, &ctx);
    }
    wui_tk_cache_slot *clusters =
        wui_tk_slot_cache_ensure(&fi->clusters, WUI_TK_CLUSTER_CACHE_SIZE);
    if (!clusters) {
        return (const wui_tk_glyph *)glyph_slot_slow(cp, style, &ctx);
    }
    uint32_t epoch = wui_tk_glyph_intern_epoch(fi->session);
    uint32_t key = cluster_cache_key(handle_idx, style, phase, epoch);
    uint32_t idx = (key * WUI_TK_KNUTH_HASH_MULT) >> (32u - WUI_TK_CLUSTER_CACHE_BITS);
    wui_tk_cache_slot *slot = &clusters[idx];
    void *p = wui_tk_cache_slot_lookup(slot, key);
    if (WUI_TK_EXPECT(p != NULL, 1)) {
        return (const wui_tk_glyph *)p;
    }

    bool parallel = atomic_load_explicit(&fi->session->cache.parallel, memory_order_relaxed);
    void *old = parallel ? NULL : atomic_load_explicit(&slot->payload, memory_order_relaxed);
    void *produced = glyph_slot_produce(cp, style, old, &ctx);
    if (!produced) {
        return (const wui_tk_glyph *)glyph_slot_slow(cp, style, &ctx);
    }
    /* Avoid publishing a cluster glyph if the intern table reset while rendering. */
    if (wui_tk_glyph_intern_epoch(fi->session) != epoch) {
        if (produced == old) {
            atomic_store_explicit(&slot->payload, NULL, memory_order_release);
        }
        wui_tk_buf_retire(fi->session, produced);
        return (const wui_tk_glyph *)glyph_slot_slow(cp, style, &ctx);
    }
    ((wui_tk_bufhead *)produced - 1)->key = key;
    void *prev = atomic_exchange_explicit(&slot->payload, produced, memory_order_acq_rel);
    if (prev != produced) {
        wui_tk_buf_retire(fi->session, prev);
    }
    return (const wui_tk_glyph *)produced;
}

const wui_tk_glyph *wui_tk_glyph_cache_fetch_at(wui_tk_font_instance *fi, uint32_t cp,
                                                uint16_t style, uint8_t phase) {
    if (!fi || !fi->session) {
        return NULL;
    }
    style = wui_tk_instance_style(fi, style);
    if (WUI_TK_EXPECT(cp > WUI_TK_GLYPH_KEY_CP_MAX, 0)) {
        if (wui_tk_grapheme_is_handle(cp)) {
            return cluster_cache_fetch(fi, cp, style, phase);
        }
        struct glyph_fill_ctx ctx = { .fi = fi, .phase = phase };
        return (const wui_tk_glyph *)glyph_slot_slow(cp, style, &ctx);
    }

    wui_tk_cache_slot *slot;
    if (WUI_TK_EXPECT((phase | (style & ~WUI_TK_FONT_STYLE_VARIANT_MASK)) == 0u &&
                      cp < 128u, 1)) {
        slot = &fi->ascii[style][cp];
    } else if (WUI_TK_EXPECT(phase == 0u && cp < WUI_TK_LATIN_CACHE_SIZE && !style, 1)) {
        wui_tk_cache_slot *latin = wui_tk_slot_cache_ensure(&fi->latin, WUI_TK_LATIN_CACHE_SIZE);
        if (!latin) {
            return wui_tk_glyph_scratch_fill(fi, cp, style);
        }
        slot = &latin[cp];
    } else {
        wui_tk_cache_slot *cjk = wui_tk_slot_cache_ensure(&fi->cjk, WUI_TK_CJK_CACHE_SIZE);
        if (!cjk) {
            struct glyph_fill_ctx ctx = { .fi = fi, .phase = phase };
            return (const wui_tk_glyph *)glyph_slot_slow(cp, style, &ctx);
        }
        uint32_t key = wui_tk_glyph_key_at(cp, style, phase);
        uint32_t set_idx = (key * WUI_TK_KNUTH_HASH_MULT) >>
                           (32u - WUI_TK_CJK_CACHE_SETS_BITS);
        wui_tk_cache_slot *set = &cjk[(size_t)set_idx * WUI_TK_CJK_CACHE_WAYS];
        void *p0 = wui_tk_cache_slot_lookup(&set[0], key);
        if (WUI_TK_EXPECT(p0 != NULL, 1)) {
            return (const wui_tk_glyph *)p0;
        }
        void *p1 = wui_tk_cache_slot_lookup(&set[1], key);
        if (WUI_TK_EXPECT(p1 != NULL, 1)) {
            return (const wui_tk_glyph *)p1;
        }
        if (!atomic_load_explicit(&set[0].payload, memory_order_relaxed)) {
            slot = &set[0];
        } else if (!atomic_load_explicit(&set[1].payload, memory_order_relaxed)) {
            slot = &set[1];
        } else {
            slot = &set[cjk_victim++ & 1u];
        }
        struct glyph_fill_ctx ctx = { .fi = fi, .phase = phase };
        const wui_tk_slot_fill_ops ops = { glyph_slot_produce, glyph_slot_slow, &ctx };
        return (const wui_tk_glyph *)wui_tk_cache_slot_fill(
            fi->session, slot, key, cp, style, &ops);
    }
    return slot_fill(fi, slot, cp, style, phase);
}

const wui_tk_glyph *wui_tk_glyph_cache_fetch(wui_tk_font_instance *fi, uint32_t cp,
                                             uint16_t style) {
    return wui_tk_glyph_cache_fetch_at(fi, cp, style, 0u);
}

_Static_assert(offsetof(struct wui_tk_font_instance, m) == 0,
               "wui_tk_font_instance_metrics() reads the metrics at the start");

void wui_tk_font_bind_thread(const wui_tk_font_instance *fi) {
    if (fi) {
        wui_tk_cell_face_activate(fi->session, &fi->m);
    }
}

static int clamp_size(int size_pt) {
    if (size_pt < WUI_TK_FONT_MIN_SIZE_PT) {
        return WUI_TK_FONT_MIN_SIZE_PT;
    }
    if (size_pt > WUI_TK_FONT_MAX_SIZE_PT) {
        return WUI_TK_FONT_MAX_SIZE_PT;
    }
    return size_pt;
}

static void drop_glyph_slots(wui_tk_font_session *session, wui_tk_cache_slot *slots, int n) {
    for (int i = 0; i < n; i++) {
        wui_tk_glyph *g = (wui_tk_glyph *)atomic_load_explicit(&slots[i].payload, memory_order_relaxed);
        if (g) {
            wui_tk_buf_retire(session, g);
        }
    }
    memset(slots, 0, sizeof(*slots) * (size_t)n);
}

static void drop_all(wui_tk_font_instance *fi) {
    wui_tk_font_session *session = fi->session;
    for (int v = 0; v < WUI_TK_FONT_VARIANT_COUNT; v++) {
        drop_glyph_slots(session, fi->ascii[v], 128);
    }
    wui_tk_cache_slot *latin = atomic_load_explicit(&fi->latin, memory_order_acquire);
    if (latin) {
        drop_glyph_slots(session, latin, WUI_TK_LATIN_CACHE_SIZE);
    }
    wui_tk_cache_slot *cjk = atomic_load_explicit(&fi->cjk, memory_order_acquire);
    if (cjk) {
        drop_glyph_slots(session, cjk, WUI_TK_CJK_CACHE_SIZE);
    }
    wui_tk_cache_slot *clusters = atomic_load_explicit(&fi->clusters, memory_order_acquire);
    if (clusters) {
        drop_glyph_slots(session, clusters, WUI_TK_CLUSTER_CACHE_SIZE);
    }
    for (int i = 0; i < WUI_TK_RUN_CACHE_SIZE; i++) {
        wui_tk_run_data *d = atomic_load_explicit(&fi->runs[i].data, memory_order_relaxed);
        if (d) {
            wui_tk_buf_retire(session, d);
        }
    }
    wui_tk_cache_slot *tiles = atomic_load_explicit(&fi->tiles, memory_order_acquire);
    if (tiles) {
        for (int i = 0; i < WUI_TK_TILE_CACHE_SIZE; i++) {
            uint32_t *px = (uint32_t *)atomic_load_explicit(&tiles[i].payload, memory_order_relaxed);
            if (px) {
                wui_tk_buf_retire(session, px);
            }
        }
        memset(tiles, 0, sizeof(*tiles) * WUI_TK_TILE_CACHE_SIZE);
    }
    memset(fi->runs, 0, sizeof(fi->runs));
    atomic_store_explicit(&fi->run_stamp, 0u, memory_order_relaxed);
}

static wui_tk_font_instance_desc instance_desc(const wui_tk_font_instance *fi) {
    return (wui_tk_font_instance_desc){
        .size = { .pt = fi->size_pt, .scale_120 = fi->scale_120 },
        .weight = fi->weight,
        .slant = fi->slant,
        .proportional = fi->proportional
    };
}

static void instance_reopen_if_stale(wui_tk_font_instance *fi) {
    wui_tk_font_session *session = fi->session;
    if (atomic_load_explicit(&fi->built_gen, memory_order_relaxed) ==
        wui_tk_font_generation(session)) {
        return;
    }
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    wui_tk_font_instance_desc desc = instance_desc(fi);
    wui_tk_instance_drop_layouts(fi);
    if (fi->face && be->close) {
        be->close(fi->face);
        fi->face = NULL;
    }
    if (be->open) {
        fi->face = be->open(session, &desc);
    }
    if (fi->face && be->measure) {
        be->measure(fi->face, &fi->m);
    } else {
        wui_tk_cell_font_measure_desc(session, &desc, &fi->m);
    }
}

void wui_tk_glyph_cache_rebuild(wui_tk_font_instance *fi) {
    if (!fi || !fi->session) {
        return;
    }
    wui_tk_font_session *session = fi->session;
    instance_reopen_if_stale(fi);
    atomic_store_explicit(&fi->built_gen, wui_tk_font_generation(session), memory_order_release);
    wui_tk_build_default_lut(session);
    atomic_store_explicit(&fi->built_fg, wui_tk_glyph_tile_fg(session), memory_order_relaxed);
    atomic_store_explicit(&fi->built_bg, wui_tk_glyph_tile_bg(session), memory_order_relaxed);
    drop_all(fi);
}

/* Rebuilds every registered instance whose built_gen lags the current font
 * generation. Called when parallel mode ends: the flag is already cleared and
 * workers are idle, so this is a serial context where rebuild() is safe per the
 * documented contract. */
static void glyph_cache_drain_stale(wui_tk_font_session *session) {
    uint64_t gen = wui_tk_font_generation(session);
    if (gen == session->cache.last_clean_gen) {
        return;
    }
    for (wui_tk_font_instance *fi = session->cache.instances; fi; fi = fi->next) {
        if (atomic_load_explicit(&fi->built_gen, memory_order_acquire) != gen) {
            wui_tk_glyph_cache_rebuild(fi);
        }
    }
    if (wui_tk_font_generation(session) == gen) {
        session->cache.last_clean_gen = gen;
    }
}

static void instance_refresh(wui_tk_font_instance *fi) {
    wui_tk_font_session *session = fi->session;
    if (!session || atomic_load_explicit(&session->cache.parallel, memory_order_relaxed)) {
        return;
    }
    if (atomic_load_explicit(&fi->built_gen, memory_order_acquire) != wui_tk_font_generation(session) ||
        atomic_load_explicit(&fi->built_fg, memory_order_relaxed) != wui_tk_glyph_tile_fg(session) ||
        atomic_load_explicit(&fi->built_bg, memory_order_relaxed) != wui_tk_glyph_tile_bg(session)) {
        wui_tk_glyph_cache_rebuild(fi);
    }
}

void wui_tk_glyph_cache_refresh(wui_tk_font_instance *fi) {
    if (!fi || !fi->session) {
        return;
    }
    wui_tk_font_session *session = fi->session;
    if (!atomic_load_explicit(&session->cache.parallel, memory_order_relaxed) &&
        atomic_load_explicit(&fi->built_gen, memory_order_acquire) != wui_tk_font_generation(session)) {
        wui_tk_glyph_cache_rebuild(fi);
    }
}

void wui_tk_glyph_cache_begin_frame(wui_tk_font_instance *fi, uint32_t default_fg,
                                    uint32_t default_bg) {
    if (!fi || !fi->session) {
        return;
    }
    wui_tk_glyph_tile_set_colors(fi->session, default_fg, default_bg);
    instance_refresh(fi);
}

static bool instance_matches(const wui_tk_font_instance *fi,
                             const wui_tk_font_instance_desc *desc,
                             int size_pt, uint32_t scale_120) {
    return fi->size_pt == size_pt && fi->scale_120 == scale_120 &&
           fi->weight == wui_tk_font_instance_desc_weight(desc) &&
           fi->slant == desc->slant &&
           fi->proportional == desc->proportional;
}

wui_tk_font_instance *wui_tk_font_instance_acquire(wui_tk_font_session *session,
                                                   const wui_tk_font_instance_desc *desc) {
    if (!session || !desc) {
        return NULL;
    }
    int size_pt = clamp_size(wui_tk_font_size_resolve(session, desc->size).pt);
    uint32_t scale_120 = desc->size.scale_120 ? desc->size.scale_120 : 120u;
    for (wui_tk_font_instance *fi = session->cache.instances; fi; fi = fi->next) {
        if (instance_matches(fi, desc, size_pt, scale_120)) {
            instance_refresh(fi);
            fi->refs++;
            return fi;
        }
    }
    wui_tk_font_instance *fi = (wui_tk_font_instance *)inst_alloc64(sizeof(*fi));
    if (!fi) {
        return NULL;
    }
    memset(fi, 0, sizeof(*fi));
    fi->session = session;
    fi->weight = wui_tk_font_instance_desc_weight(desc);
    fi->slant = desc->slant;
    fi->proportional = desc->proportional;
    fi->base_style = wui_tk_font_instance_desc_base_style(desc);
    fi->size_pt = size_pt;
    fi->scale_120 = scale_120;
    wui_tk_font_instance_desc made = instance_desc(fi);
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    wui_tk_cell_font_handle *face = be->open ? be->open(session, &made) : NULL;
    if (face) {
        if (!be->measure || !be->measure(face, &fi->m)) {
            if (be->close) {
                be->close(face);
            }
            goto fail;
        }
        fi->face = face;
    } else if (!wui_tk_cell_font_measure_desc(session, &made, &fi->m)) {
        goto fail;
    }
    atomic_store_explicit(&fi->built_gen, wui_tk_font_generation(session), memory_order_relaxed);
    fi->id = session->cache.next_instance_id++;
    fi->refs = 1;
    fi->next = session->cache.instances;
    session->cache.instances = fi;
    session->cache.last_clean_gen = 0u;
    wui_tk_glyph_cache_rebuild(fi);
    return fi;
fail:
    inst_free64(fi);
    return NULL;
}

wui_tk_font_instance *wui_tk_font_instance_ref(wui_tk_font_instance *fi) {
    if (fi) {
        fi->refs++;
    }
    return fi;
}

static void instance_free(wui_tk_font_instance *fi) {
    wui_tk_font_session *session = fi->session;
    if (session) {
        for (wui_tk_font_instance **p = &session->cache.instances; *p; p = &(*p)->next) {
            if (*p == fi) {
                *p = fi->next;
                break;
            }
        }
    }
    drop_all(fi);
    wui_tk_instance_drop_layouts(fi);
    if (fi->face) {
        const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
        if (be->close) {
            be->close(fi->face);
        }
        fi->face = NULL;
    }
    free(atomic_load_explicit(&fi->latin, memory_order_relaxed));
    free(atomic_load_explicit(&fi->cjk, memory_order_relaxed));
    free(atomic_load_explicit(&fi->clusters, memory_order_relaxed));
    free(atomic_load_explicit(&fi->tiles, memory_order_relaxed));
    inst_free64(fi);
}

void wui_tk_font_instance_unref(wui_tk_font_instance *fi) {
    if (fi && --fi->refs == 0) {
        instance_free(fi);
    }
}

wui_tk_font_instance *wui_tk_font_instance_default(wui_tk_font_session *session) {
    if (!session) {
        return NULL;
    }
    if (session->cache.default_instance) {
        instance_refresh(session->cache.default_instance);
    }
    return session->cache.default_instance;
}

wui_tk_font_session *wui_tk_font_instance_session(const wui_tk_font_instance *fi) {
    return fi ? fi->session : NULL;
}

int wui_tk_font_instance_size_pt(const wui_tk_font_instance *fi) {
    return fi ? fi->size_pt : 0;
}

uint32_t wui_tk_font_instance_scale_120(const wui_tk_font_instance *fi) {
    return fi ? fi->scale_120 : 120u;
}

uint64_t wui_tk_font_instance_cache_key(const wui_tk_font_instance *fi) {
    if (!fi || !fi->session) {
        return 0u;
    }
    /* Mix session ID into the upper 32 bits so keys never collide across sessions
     * while preserving per-session instance uniqueness and generation invalidation. */
    uint32_t salt = (uint32_t)(wui_tk_hash64_finish(fi->session->id) & 0xFFFFFFFFu);
    uint32_t tag = salt ^ fi->id;
    return ((uint64_t)tag << 32) | (uint32_t)wui_tk_font_generation(fi->session);
}

bool wui_tk_cell_font_init(wui_tk_font_session *session) {
    if (!session) {
        return false;
    }
    if (session->cache.default_instance) {
        return true;
    }
    if (!wui_tk_font_backend_init(session)) {
        return false;
    }
    const wui_tk_font_instance_desc desc = {
        .size = { .pt = wui_tk_font_configured_size(session) }
    };
    session->cache.default_instance = wui_tk_font_instance_acquire(session, &desc);
    if (!session->cache.default_instance) {
        wui_tk_font_backend_shutdown(session);
        return false;
    }
    return true;
}

static void drain_tls_pools_and_scratch(void) {
    while (tls_pool) {
        wui_tk_bufhead *h = tls_pool;
        tls_pool = h->next;
        bufhead_free(h);
    }
    tls_pool_count = 0u;
    wui_tk_release_glyphs(&glyph_scratch, 1);
    wui_tk_run_worker_cleanup();
    wui_tk_tile_worker_cleanup();
}

void wui_tk_glyph_cache_thread_detach(void) {
    /* Free deferred buffers directly instead of routing through tls_pool_push(),
     * which would re-register the pthread key during thread-exit teardown. */
    while (tls_defer) {
        wui_tk_bufhead *h = tls_defer;
        tls_defer = h->next;
        bufhead_free_deep(h);
    }
    tls_defer_session_id = 0u;
    drain_tls_pools_and_scratch();
    glyph_tls_unregister();
}

void wui_tk_glyph_cache_destroy(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    atomic_store_explicit(&session->cache.parallel, false, memory_order_release);
    while (session->cache.instances) {
        instance_free(session->cache.instances);
    }
    session->cache.default_instance = NULL;
    session->cache.last_clean_gen = 0u;
    wui_tk_glyph_intern_reset(session);
    wui_tk_glyph_cache_flush_frame(session);
    /* Preserve deferred buffers that belong to a different live session on this thread;
     * keeping the pthread key registered ensures thread exit still reclaims them. */
    if (!tls_defer || tls_defer_session_id == session->id) {
        wui_tk_glyph_cache_thread_detach();
    } else {
        drain_tls_pools_and_scratch();
        wui_tk_glyph_cache_tls_register();
    }
    global_pool_clear(session);
}
