/* Lock-free per-instance glyph cache, pooled slot allocator, and cell-font lifecycle. */

#define _GNU_SOURCE
#include "font/internal/cell_font.h"
#include "font/internal/cell_resolver.h"
#include "font/internal/glyph.h"
#include "font/internal/shared.h"

#include <wui_tk/str.h>

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <malloc.h>
typedef SRWLOCK wui_tk_cache_mutex;
#  define WUI_TK_CACHE_MUTEX_INIT SRWLOCK_INIT
static inline void cache_lock(wui_tk_cache_mutex *m) { AcquireSRWLockExclusive(m); }
static inline void cache_unlock(wui_tk_cache_mutex *m) { ReleaseSRWLockExclusive(m); }
static inline void *inst_alloc64(size_t sz) { return _aligned_malloc((sz + 63u) & ~(size_t)63u, 64u); }
static inline void inst_free64(void *p) { _aligned_free(p); }
#else
#  include <pthread.h>
typedef pthread_mutex_t wui_tk_cache_mutex;
#  define WUI_TK_CACHE_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
static inline void cache_lock(wui_tk_cache_mutex *m) { pthread_mutex_lock(m); }
static inline void cache_unlock(wui_tk_cache_mutex *m) { pthread_mutex_unlock(m); }
static inline void *inst_alloc64(size_t sz) { return aligned_alloc(64u, (sz + 63u) & ~(size_t)63u); }
static inline void inst_free64(void *p) { free(p); }
#endif

_Atomic bool wui_tk_cache_parallel;

static void glyph_cache_drain_stale(void);

void wui_tk_glyph_cache_set_parallel(bool on) {
    atomic_store_explicit(&wui_tk_cache_parallel, on, memory_order_release);
    if (!on) {
        glyph_cache_drain_stale();
    }
}

static _Thread_local wui_tk_bufhead *tls_pool;
static _Thread_local wui_tk_bufhead *tls_defer;

void *wui_tk_buf_new(uint8_t kind, uint32_t cap, size_t size) {
    if (kind > 7u || cap > ((1u << 29) - 1u)) {
        return NULL;
    }
    for (wui_tk_bufhead **pp = &tls_pool; *pp; pp = &(*pp)->next) {
        if ((*pp)->kind == kind && (*pp)->cap >= cap) {
            wui_tk_bufhead *h = *pp;
            *pp = h->next;
            return h + 1;
        }
    }
    wui_tk_bufhead *h = (wui_tk_bufhead *)malloc(sizeof(*h) + size);
    if (!h) {
        return NULL;
    }
    h->kind = kind & 7u;
    h->cap = cap & ((1u << 29) - 1u);
    return h + 1;
}

static void bufhead_teardown(wui_tk_bufhead *h) {
    if (h->kind == WUI_TK_BK_GLYPH_ARR) {
        for (uint32_t i = 0u; i < h->cap; i++) {
            wui_tk_glyph_release(&((wui_tk_glyph *)(h + 1))[i]);
        }
    } else if (h->kind == WUI_TK_BK_RUN_DATA) {
        wui_tk_run_data *rd = (wui_tk_run_data *)(h + 1);
        wui_tk_buf_retire(rd->cells);
        wui_tk_buf_retire(rd->tiles);
        rd->cells = NULL;
        rd->tiles = NULL;
    }
}

void wui_tk_buf_retire(void *p) {
    if (!p) {
        return;
    }
    wui_tk_bufhead *h = (wui_tk_bufhead *)p - 1;
    if (atomic_load_explicit(&wui_tk_cache_parallel, memory_order_relaxed)) {
        h->next = tls_defer;
        tls_defer = h;
        return;
    }
    bufhead_teardown(h);
    h->next = tls_pool;
    tls_pool = h;
}

void wui_tk_glyph_cache_flush_deferred(void) {
    while (tls_defer) {
        wui_tk_bufhead *h = tls_defer;
        tls_defer = h->next;
        bufhead_teardown(h);
        h->next = tls_pool;
        tls_pool = h;
    }
}

static wui_tk_cache_mutex retire_mu = WUI_TK_CACHE_MUTEX_INIT;
static wui_tk_bufhead *retire_pending;

void wui_tk_buf_retire_run(void *p) {
    if (!p) {
        return;
    }
    wui_tk_bufhead *h = (wui_tk_bufhead *)p - 1;
    cache_lock(&retire_mu);
    h->next = retire_pending;
    retire_pending = h;
    cache_unlock(&retire_mu);
}

void wui_tk_glyph_cache_flush_frame(void) {
    cache_lock(&retire_mu);
    wui_tk_bufhead *list = retire_pending;
    retire_pending = NULL;
    cache_unlock(&retire_mu);
    while (list) {
        wui_tk_bufhead *h = list;
        list = h->next;
        bufhead_teardown(h);
        h->next = tls_pool;
        tls_pool = h;
    }
    wui_tk_glyph_cache_flush_deferred();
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
    wui_tk_release_glyphs(&glyph_scratch, 1);
    wui_tk_font_instance_render_glyph(fi, cp, style, &glyph_scratch);
    return &glyph_scratch;
}

void *wui_tk_cache_slot_fill(wui_tk_cache_slot *slot, uint32_t key, uint32_t cp,
                             uint16_t flags, const wui_tk_slot_fill_ops *ops) {
    void *old = atomic_load_explicit(&wui_tk_cache_parallel, memory_order_relaxed)
        ? NULL : atomic_load_explicit(&slot->payload, memory_order_relaxed);
    void *p = ops->produce(cp, flags, old, ops->ctx);
    if (!p) {
        return ops->slow(cp, flags, ops->ctx);
    }
    ((wui_tk_bufhead *)p - 1)->key = key;
    void *prev = atomic_exchange_explicit(&slot->payload, p, memory_order_acq_rel);
    if (prev != p) {
        wui_tk_buf_retire(prev);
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
    wui_tk_glyph *g = (wui_tk_glyph *)old;
    if (!g) {
        g = (wui_tk_glyph *)wui_tk_buf_new(WUI_TK_BK_GLYPH_ARR, 1u, sizeof(*g));
        if (!g) {
            return NULL;
        }
        *g = (wui_tk_glyph){0};
    }
    wui_tk_font_instance_render_glyph_at(fi, cp, flags, phase, g);
    return g;
}

static void *glyph_slot_slow(uint32_t cp, uint16_t flags, void *ctx) {
    wui_tk_font_instance *fi = NULL;
    uint8_t phase = 0u;
    glyph_fill_args(flags, ctx, &phase, &fi);
    if (!phase) {
        return (void *)wui_tk_glyph_scratch_fill(fi, cp, flags);
    }
    wui_tk_release_glyphs(&glyph_scratch, 1);
    wui_tk_font_instance_render_glyph_at(fi, cp, flags, phase, &glyph_scratch);
    return &glyph_scratch;
}

static inline const wui_tk_glyph *slot_fill(wui_tk_font_instance *fi, wui_tk_cache_slot *slot,
                                            uint32_t cp, uint16_t flags, uint8_t phase) {
    uint32_t key = wui_tk_glyph_key_at(cp, flags, phase);
    void *p = wui_tk_cache_slot_lookup(slot, key);
    if (__builtin_expect(p != NULL, 1)) {
        return (const wui_tk_glyph *)p;
    }

    struct glyph_fill_ctx ctx = { .fi = fi, .phase = phase };
    const wui_tk_slot_fill_ops ops = { glyph_slot_produce, glyph_slot_slow, &ctx };
    return (const wui_tk_glyph *)wui_tk_cache_slot_fill(slot, key, cp, flags, &ops);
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

const wui_tk_glyph *wui_tk_glyph_cache_fetch_at(wui_tk_font_instance *fi, uint32_t cp,
                                                uint16_t style, uint8_t phase) {
    if (!fi) {
        return NULL;
    }
    style = wui_tk_instance_style(fi, style);
    if (__builtin_expect(cp > WUI_TK_GLYPH_KEY_CP_MAX, 0)) {
        return wui_tk_glyph_scratch_fill(fi, cp, style);
    }

    wui_tk_cache_slot *slot;
    if (__builtin_expect(phase == 0u && cp < 128u && !style, 1)) {
        slot = &fi->ascii[cp];
    } else if (phase == 0u && cp < 128u && style == WUI_TK_FONT_STYLE_ITALIC) {
        slot = &fi->ascii_italic[cp];
    } else if (__builtin_expect(phase == 0u && cp < WUI_TK_LATIN_CACHE_SIZE && !style, 1)) {
        wui_tk_cache_slot *latin = wui_tk_slot_cache_ensure(&fi->latin, WUI_TK_LATIN_CACHE_SIZE);
        if (!latin) {
            return wui_tk_glyph_scratch_fill(fi, cp, style);
        }
        slot = &latin[cp];
    } else {
        wui_tk_cache_slot *cjk = wui_tk_slot_cache_ensure(&fi->cjk, WUI_TK_CJK_CACHE_SIZE);
        if (!cjk) {
            return wui_tk_glyph_scratch_fill(fi, cp, style);
        }
        slot = &cjk[(wui_tk_glyph_key_at(cp, style, phase) * WUI_TK_KNUTH_HASH_MULT) >> 20];
    }
    return slot_fill(fi, slot, cp, style, phase);
}

const wui_tk_glyph *wui_tk_glyph_cache_fetch(wui_tk_font_instance *fi, uint32_t cp,
                                             uint16_t style) {
    return wui_tk_glyph_cache_fetch_at(fi, cp, style, 0u);
}

static wui_tk_font_instance *instances;
static wui_tk_font_instance *default_instance;
static uint32_t next_instance_id = 1u;

_Static_assert(offsetof(struct wui_tk_font_instance, m) == 0,
               "wui_tk_font_instance_metrics() reads the metrics at the start");

void wui_tk_font_bind_thread(const wui_tk_font_instance *fi) {
    if (fi) {
        wui_tk_cell_face_activate(&fi->m);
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

static void drop_glyph_slots(wui_tk_cache_slot *slots, int n) {
    for (int i = 0; i < n; i++) {
        wui_tk_glyph *g = (wui_tk_glyph *)atomic_load_explicit(&slots[i].payload, memory_order_relaxed);
        if (g) {
            wui_tk_buf_retire(g);
        }
    }
    memset(slots, 0, sizeof(*slots) * (size_t)n);
}

static void drop_all(wui_tk_font_instance *fi) {
    drop_glyph_slots(fi->ascii, 128);
    drop_glyph_slots(fi->ascii_italic, 128);
    wui_tk_cache_slot *latin = atomic_load_explicit(&fi->latin, memory_order_acquire);
    if (latin) {
        drop_glyph_slots(latin, WUI_TK_LATIN_CACHE_SIZE);
    }
    wui_tk_cache_slot *cjk = atomic_load_explicit(&fi->cjk, memory_order_acquire);
    if (cjk) {
        drop_glyph_slots(cjk, WUI_TK_CJK_CACHE_SIZE);
    }
    for (int i = 0; i < WUI_TK_RUN_CACHE_SIZE; i++) {
        wui_tk_run_data *d = atomic_load_explicit(&fi->runs[i].data, memory_order_relaxed);
        if (d) {
            wui_tk_buf_retire(d);
        }
    }
    wui_tk_cache_slot *tiles = atomic_load_explicit(&fi->tiles, memory_order_acquire);
    if (tiles) {
        for (int i = 0; i < WUI_TK_TILE_CACHE_SIZE; i++) {
            uint32_t *px = (uint32_t *)atomic_load_explicit(&tiles[i].payload, memory_order_relaxed);
            if (px) {
                wui_tk_buf_retire(px);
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
    if (atomic_load_explicit(&fi->built_gen, memory_order_relaxed) == wui_tk_font_generation()) {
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
        fi->face = be->open(&desc);
    }
    if (fi->face && be->measure) {
        be->measure(fi->face, &fi->m);
    } else {
        wui_tk_cell_font_measure_desc(&desc, &fi->m);
    }
}

void wui_tk_glyph_cache_rebuild(wui_tk_font_instance *fi) {
    if (!fi) {
        return;
    }
    instance_reopen_if_stale(fi);
    atomic_store_explicit(&fi->built_gen, wui_tk_font_generation(), memory_order_release);
    wui_tk_build_default_lut();
    atomic_store_explicit(&fi->built_fg, wui_tk_glyph_tile_fg(), memory_order_relaxed);
    atomic_store_explicit(&fi->built_bg, wui_tk_glyph_tile_bg(), memory_order_relaxed);
    drop_all(fi);
}

/* Rebuilds every registered instance whose built_gen lags the current font
 * generation. Called when parallel mode ends: the flag is already cleared and
 * workers are idle, so this is a serial context where rebuild() is safe per the
 * documented contract. The sweep is cheap when nothing is stale (one atomic
 * load per instance) and no-ops before init while the instance list is empty. */
static void glyph_cache_drain_stale(void) {
    for (wui_tk_font_instance *fi = instances; fi; fi = fi->next) {
        if (atomic_load_explicit(&fi->built_gen, memory_order_acquire) !=
            wui_tk_font_generation()) {
            wui_tk_glyph_cache_rebuild(fi);
        }
    }
}

static void instance_refresh(wui_tk_font_instance *fi) {
    if (atomic_load_explicit(&wui_tk_cache_parallel, memory_order_relaxed)) {
        return;
    }
    if (atomic_load_explicit(&fi->built_gen, memory_order_acquire) != wui_tk_font_generation() ||
        atomic_load_explicit(&fi->built_fg, memory_order_relaxed) != wui_tk_glyph_tile_fg() ||
        atomic_load_explicit(&fi->built_bg, memory_order_relaxed) != wui_tk_glyph_tile_bg()) {
        wui_tk_glyph_cache_rebuild(fi);
    }
}

void wui_tk_glyph_cache_refresh(wui_tk_font_instance *fi) {
    if (fi && !atomic_load_explicit(&wui_tk_cache_parallel, memory_order_relaxed) &&
        atomic_load_explicit(&fi->built_gen, memory_order_acquire) != wui_tk_font_generation()) {
        wui_tk_glyph_cache_rebuild(fi);
    }
}

void wui_tk_glyph_cache_begin_frame(wui_tk_font_instance *fi, uint32_t default_fg,
                                    uint32_t default_bg) {
    wui_tk_glyph_tile_set_colors(default_fg, default_bg);
    if (fi) {
        instance_refresh(fi);
    }
}

static bool instance_matches(const wui_tk_font_instance *fi,
                             const wui_tk_font_instance_desc *desc,
                             int size_pt, uint32_t scale_120) {
    return fi->size_pt == size_pt && fi->scale_120 == scale_120 &&
           fi->weight == wui_tk_font_instance_desc_weight(desc) &&
           fi->slant == desc->slant &&
           fi->proportional == desc->proportional;
}

wui_tk_font_instance *wui_tk_font_instance_acquire(const wui_tk_font_instance_desc *desc) {
    if (!desc) {
        return NULL;
    }
    int size_pt = clamp_size(wui_tk_font_size_resolve(desc->size).pt);
    uint32_t scale_120 = desc->size.scale_120 ? desc->size.scale_120 : 120u;
    for (wui_tk_font_instance *fi = instances; fi; fi = fi->next) {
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
    fi->weight = wui_tk_font_instance_desc_weight(desc);
    fi->slant = desc->slant;
    fi->proportional = desc->proportional;
    fi->base_style = wui_tk_font_instance_desc_base_style(desc);
    fi->size_pt = size_pt;
    fi->scale_120 = scale_120;
    wui_tk_font_instance_desc made = instance_desc(fi);
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    wui_tk_cell_font_handle *face = be->open ? be->open(&made) : NULL;
    if (face) {
        if (!be->measure || !be->measure(face, &fi->m)) {
            if (be->close) {
                be->close(face);
            }
            goto fail;
        }
        fi->face = face;
    } else if (!wui_tk_cell_font_measure_desc(&made, &fi->m)) {
        goto fail;
    }
    atomic_store_explicit(&fi->built_gen, wui_tk_font_generation(), memory_order_relaxed);
    fi->id = next_instance_id++;
    fi->refs = 1;
    fi->next = instances;
    instances = fi;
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
    for (wui_tk_font_instance **p = &instances; *p; p = &(*p)->next) {
        if (*p == fi) {
            *p = fi->next;
            break;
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
    free(atomic_load_explicit(&fi->tiles, memory_order_relaxed));
    inst_free64(fi);
}

void wui_tk_font_instance_unref(wui_tk_font_instance *fi) {
    if (fi && --fi->refs == 0) {
        instance_free(fi);
    }
}

wui_tk_font_instance *wui_tk_font_instance_default(void) {
    if (default_instance) {
        instance_refresh(default_instance);
    }
    return default_instance;
}

int wui_tk_font_instance_size_pt(const wui_tk_font_instance *fi) {
    return fi ? fi->size_pt : 0;
}

uint32_t wui_tk_font_instance_scale_120(const wui_tk_font_instance *fi) {
    return fi ? fi->scale_120 : 120u;
}

uint64_t wui_tk_font_instance_cache_key(const wui_tk_font_instance *fi) {
    return fi ? (((uint64_t)fi->id << 32) | (uint32_t)wui_tk_font_generation()) : 0u;
}

bool wui_tk_cell_font_init(void) {
    if (default_instance) {
        return true;
    }
    if (!wui_tk_font_backend_init()) {
        return false;
    }
    const wui_tk_font_instance_desc desc = { .size = { .pt = wui_tk_font_configured_size() } };
    default_instance = wui_tk_font_instance_acquire(&desc);
    if (!default_instance) {
        wui_tk_font_backend_shutdown();
        return false;
    }
    return true;
}

void wui_tk_glyph_cache_thread_detach(void) {
    wui_tk_glyph_cache_flush_deferred();
    while (tls_pool) {
        wui_tk_bufhead *h = tls_pool;
        tls_pool = h->next;
        free(h);
    }
    wui_tk_release_glyphs(&glyph_scratch, 1);
    wui_tk_run_worker_cleanup();
    wui_tk_tile_worker_cleanup();
}

void wui_tk_cell_font_shutdown(void) {
    /* The resolver's retained references go before the instance list frees. */
    wui_tk_grid_font_release_all();
    while (instances) {
        instance_free(instances);
    }
    default_instance = NULL;
    wui_tk_glyph_intern_reset();
    wui_tk_glyph_cache_thread_detach();
    wui_tk_glyph_cache_flush_frame();
    wui_tk_font_shared_system_destroy();
    wui_tk_font_backend_shutdown();
}
