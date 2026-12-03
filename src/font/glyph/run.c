/* Lock-free shaped run cache and layout-guided segment shaping. */

#define _GNU_SOURCE
#include "font/internal/glyph.h"
#include "font/internal/layout.h"

#include <wui_tk/str.h>

#include <stdlib.h>
#include <string.h>

#define WHOLE_RUN_CHUNK 16

static _Thread_local wui_tk_glyph priv_run_cells[WUI_TK_RUN_CACHE_MAX];
static _Thread_local uint32_t *seg_canon;
static _Thread_local uint8_t *seg_roles;
static _Thread_local int seg_capacity;

struct run_hit {
    const wui_tk_glyph *cells;
    const uint32_t *tiles;
    uint64_t id;
    wui_tk_font_run_result result;
};

static bool run_cells_tile_eligible(const wui_tk_font_instance *fi,
                                    const wui_tk_glyph *cells, int count) {
    for (int i = 0; i < count; i++) {
        if (!wui_tk_glyph_tile_eligible(fi, &cells[i])) {
            return false;
        }
    }
    return true;
}

static wui_tk_glyph *run_build_cached_payload(wui_tk_font_instance *fi, int count,
                                              bool want_tiles, uint32_t **out_tiles) {
    wui_tk_glyph *produced = (wui_tk_glyph *)wui_tk_buf_new(
        fi->session, WUI_TK_BK_GLYPH_ARR, (uint32_t)count, (size_t)count * sizeof(*produced));
    if (!produced) {
        *out_tiles = NULL;
        return NULL;
    }
    /* Swap with priv_run_cells so any pooled raster and subpixel allocations on
     * produced return to priv_run_cells for reuse on the next shaping miss. */
    wui_tk_glyph_cache_tls_register();
    for (int i = 0; i < count; i++) {
        wui_tk_glyph tmp = produced[i];
        produced[i] = priv_run_cells[i];
        priv_run_cells[i] = tmp;
    }

    uint32_t *tiles = NULL;
    if (want_tiles) {
        size_t n_pixels = (size_t)count * wui_tk_tile_pixels(fi);
        tiles = (uint32_t *)wui_tk_buf_new(
            fi->session, WUI_TK_BK_PIX, (uint32_t)n_pixels, n_pixels * sizeof(*tiles));
        if (tiles && !wui_tk_fill_run_tiles(fi, tiles, produced, count)) {
            wui_tk_buf_retire(fi->session, tiles);
            tiles = NULL;
        }
    }
    *out_tiles = tiles;
    return produced;
}

static wui_tk_font_run_result run_shape(wui_tk_font_instance *fi,
                                        const wui_tk_font_window *w) {
    wui_tk_font_bind_thread(fi);
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (!fi || !fi->face || !be->shape_run) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    wui_tk_glyph_cache_tls_register();
    return be->shape_run(fi->face, w, &fi->m, priv_run_cells);
}

static struct run_hit run_shape_and_cache(wui_tk_font_instance *fi,
                                          const wui_tk_font_window *w, uint64_t hash,
                                          wui_tk_run_slot *victim,
                                          wui_tk_run_data *victim_d,
                                          bool want_tiles) {
    wui_tk_font_run_result result = run_shape(fi, w);
    for (int i = 0; result == WUI_TK_FONT_RUN_SHAPED && i < w->core_len; i++) {
        if (priv_run_cells[i].has_color) {
            result = WUI_TK_FONT_RUN_UNAVAILABLE;
        }
    }

    wui_tk_glyph *produced = NULL;
    uint32_t *tiles = NULL;

    wui_tk_run_data *new_d = (wui_tk_run_data *)wui_tk_buf_new(
        fi->session, WUI_TK_BK_RUN_DATA, 1u, sizeof(*new_d));
    if (new_d && result == WUI_TK_FONT_RUN_SHAPED) {
        produced = run_build_cached_payload(fi, w->core_len, want_tiles, &tiles);
        if (!produced) {
            wui_tk_buf_retire(fi->session, new_d);
            new_d = NULL;
        }
    }

    if (new_d) {
        *new_d = (wui_tk_run_data){
            .hash = hash,
            .cells = produced,
            .tiles = tiles,
            .script = w->script,
            .result = result,
            .flags = w->style,
            .count = (uint8_t)w->len,
            .core = (uint8_t)w->core,
            .core_len = (uint8_t)w->core_len
        };
        memcpy(new_d->codepoints, w->cps, (size_t)w->len * sizeof(*w->cps));

        wui_tk_run_data *expected = victim_d;
        if (atomic_compare_exchange_strong_explicit(&victim->data, &expected, new_d,
                memory_order_release, memory_order_acquire)) {
            atomic_store_explicit(&victim->stamp,
                atomic_fetch_add_explicit(&fi->run_stamp, 1u, memory_order_relaxed) + 1u,
                memory_order_relaxed);
            if (victim_d) {
                if (fi->session &&
                    atomic_load_explicit(&fi->session->cache.parallel, memory_order_relaxed)) {
                    wui_tk_buf_retire_run(fi->session, victim_d);
                } else {
                    wui_tk_buf_retire(fi->session, victim_d);
                }
            }
        } else {
            wui_tk_buf_retire(fi->session, new_d);
        }
    }

    return (struct run_hit){
        .cells = produced ? produced : priv_run_cells,
        .tiles = tiles,
        .id = hash,
        .result = result
    };
}

static struct run_hit run_fetch(wui_tk_font_instance *fi, const wui_tk_font_window *w,
                                bool want_tiles, int *dead_until) {
    if (dead_until) {
        *dead_until = -1;
    }
    if (w->len < 1 || w->len > WUI_TK_RUN_CACHE_MAX) {
        return (struct run_hit){ .result = WUI_TK_FONT_RUN_UNAVAILABLE };
    }
    uint16_t style = w->style & WUI_TK_FONT_STYLE_VARIANT_MASK;
    uint64_t hash = wui_tk_hash64_step(WUI_TK_HASH64_BASIS, style);
    for (int i = 0; i < w->len; i++) {
        hash = wui_tk_hash64_step(hash, w->cps[i]);
    }
    hash = wui_tk_hash64_finish(wui_tk_hash64_step(wui_tk_hash64_step(hash,
        (uint32_t)w->core | ((uint32_t)w->core_len << 8)), w->script));
    uint32_t set_idx = (uint32_t)((hash * UINT64_C(0x9E3779B97F4A7C15)) >>
                                  (64u - WUI_TK_RUN_CACHE_SETS_BITS));
    wui_tk_run_slot *set = &fi->runs[(size_t)set_idx * WUI_TK_RUN_CACHE_WAYS];

    wui_tk_run_data *d[WUI_TK_RUN_CACHE_WAYS];
    for (int i = 0; i < WUI_TK_RUN_CACHE_WAYS; i++) {
        d[i] = atomic_load_explicit(&set[i].data, memory_order_acquire);
    }

    int replace_way = -1;
    for (int i = 0; i < WUI_TK_RUN_CACHE_WAYS; i++) {
        wui_tk_run_data *rd = d[i];
        if (rd && rd->hash == hash && rd->flags == style && rd->count == w->len &&
            rd->core == w->core && rd->core_len == w->core_len &&
            rd->script == w->script &&
            memcmp(rd->codepoints, w->cps, (size_t)w->len * sizeof(*w->cps)) == 0) {
            if (want_tiles && rd->result == WUI_TK_FONT_RUN_SHAPED &&
                !rd->tiles && rd->cells &&
                run_cells_tile_eligible(fi, rd->cells, rd->core_len)) {
                replace_way = i;
                break;
            }
            /* Skip the store when the slot already carries the latest stamp to
             * avoid dirtying shared run-cache lines across paint workers. */
            uint64_t want = atomic_load_explicit(&fi->run_stamp, memory_order_relaxed) + 1u;
            if (atomic_load_explicit(&set[i].stamp, memory_order_relaxed) != want) {
                atomic_store_explicit(&set[i].stamp, want, memory_order_relaxed);
            }
            return (struct run_hit){
                .cells = rd->cells, .tiles = rd->tiles, .id = hash, .result = rd->result
            };
        }
    }

    /* Probe the cache before calling scan_run() so read hits avoid per-codepoint
     * coverage lookups, because runs containing an uncoverable code point are
     * never cached. */
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (be->scan_run) {
        int dead_at = -1;
        be->scan_run(fi->session, w->cps, w->len, style, NULL, &dead_at);
        if (dead_at >= 0) {
            if (dead_until) {
                *dead_until = dead_at;
            }
            return (struct run_hit){ .result = WUI_TK_FONT_RUN_UNAVAILABLE };
        }
    }

    wui_tk_run_slot *victim;
    wui_tk_run_data *victim_d;
    if (replace_way >= 0) {
        victim = &set[replace_way];
        victim_d = d[replace_way];
    } else {
        victim = &set[0];
        victim_d = d[0];
        uint64_t victim_stamp = victim_d
            ? atomic_load_explicit(&set[0].stamp, memory_order_relaxed) : 0u;
        if (victim_d) {
            for (int i = 1; i < WUI_TK_RUN_CACHE_WAYS; i++) {
                if (!d[i]) {
                    victim = &set[i];
                    victim_d = NULL;
                    break;
                }
                uint64_t st = atomic_load_explicit(&set[i].stamp, memory_order_relaxed);
                if (st < victim_stamp) {
                    victim = &set[i];
                    victim_d = d[i];
                    victim_stamp = st;
                }
            }
        }
    }
    wui_tk_font_window key = *w;
    key.style = style;
    return run_shape_and_cache(fi, &key, hash, victim, victim_d, want_tiles);
}

static const wui_tk_font_layout *
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
instance_layout_slow(wui_tk_font_instance *fi, uint16_t style, wui_tk_font_variant variant) {
    wui_tk_font_bind_thread(fi);
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    hb_face_t *face = (fi->face && be->layout_face) ? be->layout_face(fi->face, style) : NULL;
    wui_tk_font_layout *l = wui_tk_font_layout_build(face);
#if !defined(WUI_TK_USE_DIRECTWRITE)
    if (face) {
        hb_face_destroy(face);
    }
#endif
    if (!l) {
        return NULL;
    }
    wui_tk_font_layout_pack_ascii(l);
    wui_tk_font_layout *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&fi->layouts[variant], &expected, l,
            memory_order_acq_rel, memory_order_acquire)) {
        wui_tk_font_layout_free(l);
        l = expected;
    }
    return l;
}

static inline const wui_tk_font_layout *instance_layout(wui_tk_font_instance *fi,
                                                        uint16_t style) {
    wui_tk_font_variant variant = wui_tk_font_variant_of(style);
    const wui_tk_font_layout *l =
        atomic_load_explicit(&fi->layouts[variant], memory_order_acquire);
    return WUI_TK_EXPECT(l != NULL, 1) ? l : instance_layout_slow(fi, style, variant);
}

void wui_tk_instance_drop_layouts(wui_tk_font_instance *fi) {
    for (int i = 0; i < WUI_TK_FONT_VARIANT_COUNT; i++) {
        wui_tk_font_layout_free(atomic_exchange_explicit(&fi->layouts[i], NULL,
                                                         memory_order_acq_rel));
    }
}

struct segment {
    wui_tk_font_instance *fi;
    const wui_tk_font_layout *layout;
    const uint32_t *cps;
    const uint32_t *canon;
    const uint8_t *roles;
    wui_tk_glyph_span_fn emit;
    void *ctx;
    uint32_t script;
    uint16_t style;
    bool want_tiles;
    bool pure_ascii;
};

static void emit_span(const struct segment *s, const struct run_hit *hit,
                      int core_start, int start, int count) {
    int offset = start - core_start;
    const wui_tk_glyph_span span = {
        .start = start,
        .count = count,
        .cells = hit->cells + offset,
        .tiles = (s->want_tiles && hit->tiles)
            ? hit->tiles + (size_t)offset * wui_tk_tile_pixels(s->fi) : NULL,
        .id = wui_tk_hash64_finish(hit->id ^ ((uint64_t)offset << 48))
    };
    s->emit(s->ctx, &span);
}

static void shape_whole(const struct segment *s, int a, int b) {
    for (int c = a; c + 1 < b;) {
        int n = b - c < WHOLE_RUN_CHUNK ? b - c : WHOLE_RUN_CHUNK;
        const wui_tk_font_window w = {
            .cps = s->cps + c,
            .len = n,
            .core = 0,
            .core_len = n,
            .script = s->script,
            .style = s->style
        };
        int dead = -1;
        struct run_hit hit = run_fetch(s->fi, &w, s->want_tiles, &dead);
        if (hit.result == WUI_TK_FONT_RUN_SHAPED) {
            emit_span(s, &hit, c, c, n);
        }
        c += dead >= 0 ? dead + 1 : n;
    }
}

static bool is_input(const struct segment *s, int i) {
    return s->roles[i] == WUI_TK_LAYOUT_INPUT;
}

static void shape_window(const struct segment *s, int ws, int we, int cs, int ce,
                         bool trimmed, bool single_run) {
    if (!trimmed) {
        while (cs < ce && !is_input(s, cs)) cs++;
        while (ce > cs && !is_input(s, ce - 1)) ce--;
        if (cs >= ce) {
            return;
        }
    }
    if (we - ws < 2) {
        return;
    }
    const uint32_t *canon = s->canon + ws;
    if (s->pure_ascii) {
        /* Every ASCII entry maps to a stand-in code point below 128, so the
         * packed ASCII pair table covers the window without scanning for a
         * maximum code point. */
        if (!wui_tk_font_layout_may_change_ascii(s->layout, canon, we - ws)) {
            return;
        }
    } else {
        uint32_t top = 0u;
        for (int t = 0; t < we - ws; t++) {
            top |= canon[t];
        }
        if (top < 128u) {
            if (!wui_tk_font_layout_may_change_ascii(s->layout, canon, we - ws)) {
                return;
            }
        } else if (top < WUI_TK_LAYOUT_PAIR_CPS &&
                   !wui_tk_font_layout_may_change(s->layout, canon, we - ws)) {
            return;
        }
    }
    const wui_tk_font_window w = {
        .cps = canon,
        .len = we - ws,
        .core = cs - ws,
        .core_len = ce - cs,
        .script = s->script,
        .style = s->style
    };
    struct run_hit hit = run_fetch(s->fi, &w, s->want_tiles, NULL);
    if (hit.result != WUI_TK_FONT_RUN_SHAPED) {
        return;
    }
    if (single_run) {
        emit_span(s, &hit, cs, cs, ce - cs);
        return;
    }
    for (int t = cs; t < ce;) {
        if (!is_input(s, t)) {
            t++;
            continue;
        }
        int end = t;
        while (end < ce && is_input(s, end)) end++;
        emit_span(s, &hit, cs, t, end - t);
        t = end;
    }
}

static void shape_islands(const struct segment *s, const wui_tk_font_layout *l,
                          int a, int b, int j_start) {
    int back = l->reach_back;
    int ahead = l->reach_ahead;
    int j = j_start;
    for (;;) {
        while (j < b && !is_input(s, j)) j++;
        if (j >= b) {
            return;
        }
        int first = j, last = j;
        while (last < b && is_input(s, last)) last++;
        int ws = first - back > a ? first - back : a;
        int we = last + ahead < b ? last + ahead : b;
        bool single_run = true;
        for (int q = last; q < we;) {
            if (!is_input(s, q)) {
                q++;
                continue;
            }
            single_run = false;
            while (q < b && is_input(s, q)) q++;
            last = q;
            we = last + ahead < b ? last + ahead : b;
        }
        if (we - ws <= WUI_TK_RUN_CACHE_MAX) {
            shape_window(s, ws, we, first, last, true, single_run);
        } else {
            int step = WUI_TK_RUN_CACHE_MAX - back - ahead;
            for (int cs = first; cs < last; cs += step) {
                int ce = cs + step < last ? cs + step : last;
                shape_window(s, cs - back > ws ? cs - back : ws,
                             ce + ahead < we ? ce + ahead : we, cs, ce,
                             single_run, single_run);
            }
        }
        j = we;
    }
}

#if !defined(WUI_TK_USE_DIRECTWRITE)
static hb_script_t cp_script(uint32_t cp) {
    if (cp < 128u) {
        return (cp | 0x20u) - 'a' < 26u ? HB_SCRIPT_LATIN : HB_SCRIPT_COMMON;
    }
    return hb_unicode_script(hb_unicode_funcs_get_default(), cp);
}

static bool script_strong(hb_script_t s) {
    return s != HB_SCRIPT_COMMON && s != HB_SCRIPT_INHERITED && s != HB_SCRIPT_UNKNOWN;
}
#else
#  define HB_SCRIPT_COMMON 0u
#  define HB_SCRIPT_LATIN 1u
static hb_script_t cp_script(uint32_t cp) {
    return (cp < 128u && ((cp | 0x20u) - 'a' < 26u)) ? HB_SCRIPT_LATIN : HB_SCRIPT_COMMON;
}
static bool script_strong(hb_script_t s) { return s != HB_SCRIPT_COMMON; }
#endif

static bool ensure_segment(int count) {
    if (count <= seg_capacity) {
        return true;
    }
    uint32_t *canon = (uint32_t *)realloc(seg_canon, (size_t)count * sizeof(*canon));
    if (canon) {
        seg_canon = canon;
    }
    uint8_t *roles = (uint8_t *)realloc(seg_roles, (size_t)count);
    if (roles) {
        seg_roles = roles;
    }
    if (canon || roles) {
        wui_tk_glyph_cache_tls_register();
    }
    if (!canon || !roles) {
        return false;
    }
    seg_capacity = count;
    return true;
}

bool wui_tk_glyph_cache_reserve_segment(int count) {
    return count < 2 || ensure_segment(count);
}

static void
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
shape_segment_slow(wui_tk_font_instance *fi, const wui_tk_font_layout *l,
                   const uint32_t *cps, int count, uint16_t style,
                   wui_tk_glyph_span_fn emit, void *ctx,
                   bool want_tiles, int hit) {
    struct segment s = {
        .fi = fi,
        .layout = l,
        .cps = cps,
        .canon = NULL,
        .roles = NULL,
        .emit = emit,
        .ctx = ctx,
        .script = 0u,
        .style = style,
        .want_tiles = want_tiles,
        .pure_ascii = false
    };

    uint8_t *roles = NULL;
    if (!l->opaque) {
        if (!ensure_segment(count)) {
            return;
        }
        const uint32_t *ascii = l->ascii;
        uint32_t *canon = seg_canon;
        roles = seg_roles;
        uint32_t top = 0u;
        bool any = false;
        bool letter = false;
        for (int i = hit; i < count; i++) {
            uint32_t cp = cps[i];
            uint32_t e = wui_tk_font_layout_entry(l, cp);
            canon[i] = wui_tk_font_layout_entry_cp(e);
            uint8_t role = (uint8_t)wui_tk_font_layout_entry_role(e);
            roles[i] = role;
            any |= role >= WUI_TK_LAYOUT_INPUT;
            top |= cp;
            letter |= (cp | 0x20u) - 'a' < 26u;
        }
        if (!any) {
            return;
        }
        s.canon = canon;
        s.roles = roles;
        if (top < 128u) {
            int start = hit > l->reach_back ? hit - l->reach_back : 0;
            for (int i = start; i < hit; i++) {
                uint32_t cp = cps[i];
                uint32_t e = ascii[cp];
                canon[i] = wui_tk_font_layout_entry_cp(e);
                roles[i] = (uint8_t)wui_tk_font_layout_entry_role(e);
                letter |= (cp | 0x20u) - 'a' < 26u;
            }
            for (int i = 0; !letter && i < start; i++) {
                letter |= (cps[i] | 0x20u) - 'a' < 26u;
            }
            s.script = letter ? (uint32_t)HB_SCRIPT_LATIN : (uint32_t)HB_SCRIPT_COMMON;
            s.pure_ascii = true;
            shape_islands(&s, l, 0, count, hit);
            return;
        }
        for (int i = 0; i < hit; i++) {
            uint32_t e = ascii[cps[i]];
            canon[i] = wui_tk_font_layout_entry_cp(e);
            roles[i] = (uint8_t)wui_tk_font_layout_entry_role(e);
        }
    }

    for (int i = 0; i < count;) {
        hb_script_t script = HB_SCRIPT_COMMON;
        int e = i;
        for (; e < count; e++) {
            hb_script_t sc = cp_script(cps[e]);
            if (!script_strong(sc)) {
                continue;
            }
            if (script == HB_SCRIPT_COMMON) {
                script = sc;
            } else if (sc != script) {
                break;
            }
        }
        s.script = (uint32_t)script;
        if (l->opaque || !wui_tk_font_layout_script_simple(script)) {
            shape_whole(&s, i, e);
        } else {
            for (int a = i; a < e;) {
                int b = a;
                while (b < e && roles[b] != WUI_TK_LAYOUT_COMPLEX) b++;
                shape_islands(&s, l, a, b, a);
                int c = b;
                while (c < e && roles[c] == WUI_TK_LAYOUT_COMPLEX) c++;
                if (c - b > 1) {
                    shape_whole(&s, b, c);
                }
                a = c;
            }
        }
        i = e;
    }
}

static inline void shape_segment_impl(wui_tk_font_instance *fi, const uint32_t *cps,
                                      int count, uint16_t style,
                                      wui_tk_glyph_span_fn emit, void *ctx,
                                      bool want_tiles) {
    if (!fi || !cps || !emit || count < 2) {
        return;
    }
    style = wui_tk_instance_style(fi, style) & WUI_TK_FONT_STYLE_VARIANT_MASK;
    const wui_tk_font_layout *l = instance_layout(fi, style);
    if (!l) {
        return;
    }

    if (WUI_TK_EXPECT(!l->opaque, 1)) {
        /* Scan pure-ASCII neutral and context runs without touching thread
         * scratch buffers or setting up segment state. */
        const uint32_t *ascii = l->ascii;
        const uint32_t input_thresh =
            (uint32_t)WUI_TK_LAYOUT_INPUT << WUI_TK_LAYOUT_ROLE_SHIFT;
        for (int i = 0; i < count; i++) {
            uint32_t cp = cps[i];
            if (WUI_TK_EXPECT(cp >= 128u || ascii[cp] >= input_thresh, 0)) {
                shape_segment_slow(fi, l, cps, count, style, emit, ctx, want_tiles, i);
                return;
            }
        }
        return;
    }

    shape_segment_slow(fi, l, cps, count, style, emit, ctx, want_tiles, 0);
}

void wui_tk_glyph_cache_shape_segment(wui_tk_font_instance *fi, const uint32_t *cps,
                                      int count, uint16_t style,
                                      wui_tk_glyph_span_fn emit, void *ctx) {
    shape_segment_impl(fi, cps, count, style, emit, ctx, true);
}

void wui_tk_glyph_cache_shape_segment_notiles(wui_tk_font_instance *fi, const uint32_t *cps,
                                              int count, uint16_t style,
                                              wui_tk_glyph_span_fn emit, void *ctx) {
    shape_segment_impl(fi, cps, count, style, emit, ctx, false);
}

void wui_tk_run_worker_cleanup(void) {
    wui_tk_release_glyphs(priv_run_cells, WUI_TK_RUN_CACHE_MAX);
    free(seg_canon);
    free(seg_roles);
    seg_canon = NULL;
    seg_roles = NULL;
    seg_capacity = 0;
}
