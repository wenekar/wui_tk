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

static wui_tk_glyph *run_build_cached_payload(wui_tk_font_instance *fi, int count,
                                              uint32_t **out_tiles) {
    wui_tk_glyph *produced = (wui_tk_glyph *)wui_tk_buf_new(
        WUI_TK_BK_GLYPH_ARR, (uint32_t)count, (size_t)count * sizeof(*produced));
    if (!produced) {
        *out_tiles = NULL;
        return NULL;
    }
    memcpy(produced, priv_run_cells, (size_t)count * sizeof(*produced));
    memset(priv_run_cells, 0, (size_t)count * sizeof(*priv_run_cells));

    size_t n_pixels = (size_t)count * wui_tk_tile_pixels(fi);
    uint32_t *tiles = (uint32_t *)wui_tk_buf_new(
        WUI_TK_BK_PIX, (uint32_t)n_pixels, n_pixels * sizeof(*tiles));
    if (tiles && !wui_tk_fill_run_tiles(fi, tiles, produced, count)) {
        wui_tk_buf_retire(tiles);
        tiles = NULL;
    }
    *out_tiles = tiles;
    return produced;
}

static wui_tk_font_run_result run_shape(wui_tk_font_instance *fi,
                                        const wui_tk_font_window *w) {
    wui_tk_release_glyphs(priv_run_cells, w->core_len);
    wui_tk_font_bind_thread(fi);
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    if (!fi || !fi->face || !be->shape_run) {
        return WUI_TK_FONT_RUN_UNAVAILABLE;
    }
    return be->shape_run(fi->face, w, &fi->m, priv_run_cells);
}

static struct run_hit run_shape_and_cache(wui_tk_font_instance *fi,
                                          const wui_tk_font_window *w, uint64_t hash,
                                          wui_tk_run_slot *victim,
                                          wui_tk_run_data *victim_d) {
    wui_tk_font_run_result result = run_shape(fi, w);
    for (int i = 0; result == WUI_TK_FONT_RUN_SHAPED && i < w->core_len; i++) {
        if (priv_run_cells[i].has_color) {
            result = WUI_TK_FONT_RUN_UNAVAILABLE;
        }
    }

    wui_tk_glyph *produced = NULL;
    uint32_t *tiles = NULL;

    wui_tk_run_data *new_d = (wui_tk_run_data *)wui_tk_buf_new(
        WUI_TK_BK_RUN_DATA, 1u, sizeof(*new_d));
    if (new_d && result == WUI_TK_FONT_RUN_SHAPED) {
        produced = run_build_cached_payload(fi, w->core_len, &tiles);
        if (!produced) {
            wui_tk_buf_retire(new_d);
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
                if (atomic_load_explicit(&wui_tk_cache_parallel, memory_order_relaxed)) {
                    wui_tk_buf_retire_run(victim_d);
                } else {
                    wui_tk_buf_retire(victim_d);
                }
            }
        } else {
            wui_tk_buf_retire(new_d);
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
                                int *dead_until) {
    if (dead_until) {
        *dead_until = -1;
    }
    if (w->len < 1 || w->len > WUI_TK_RUN_CACHE_MAX) {
        return (struct run_hit){ .result = WUI_TK_FONT_RUN_UNAVAILABLE };
    }
    uint16_t style = w->style & WUI_TK_FONT_STYLE_VARIANT_MASK;
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    uint64_t hash;
    int dead_at = -1;
    if (be->scan_run) {
        be->scan_run(w->cps, w->len, style, &hash, &dead_at);
    } else {
        hash = wui_tk_hash64_step(WUI_TK_HASH64_BASIS, style);
        for (int i = 0; i < w->len; i++) {
            hash = wui_tk_hash64_step(hash, w->cps[i]);
        }
    }
    if (dead_at >= 0) {
        if (dead_until) {
            *dead_until = dead_at;
        }
        return (struct run_hit){ .result = WUI_TK_FONT_RUN_UNAVAILABLE };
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

    for (int i = 0; i < WUI_TK_RUN_CACHE_WAYS; i++) {
        wui_tk_run_data *rd = d[i];
        if (rd && rd->hash == hash && rd->flags == style && rd->count == w->len &&
            rd->core == w->core && rd->core_len == w->core_len &&
            rd->script == w->script &&
            memcmp(rd->codepoints, w->cps, (size_t)w->len * sizeof(*w->cps)) == 0) {
            atomic_store_explicit(&set[i].stamp,
                atomic_load_explicit(&fi->run_stamp, memory_order_relaxed) + 1u,
                memory_order_relaxed);
            return (struct run_hit){
                .cells = rd->cells, .tiles = rd->tiles, .id = hash, .result = rd->result
            };
        }
    }

    wui_tk_run_slot *victim = &set[0];
    wui_tk_run_data *victim_d = d[0];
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
    wui_tk_font_window key = *w;
    key.style = style;
    return run_shape_and_cache(fi, &key, hash, victim, victim_d);
}

static const wui_tk_font_layout *instance_layout(wui_tk_font_instance *fi, uint16_t style) {
    wui_tk_font_variant variant = wui_tk_font_variant_of(style);
    wui_tk_font_layout *l = atomic_load_explicit(&fi->layouts[variant], memory_order_acquire);
    if (__builtin_expect(l != NULL, 1)) {
        return l;
    }
    wui_tk_font_bind_thread(fi);
    const wui_tk_cell_font_backend *be = WUI_TK_CELL_BACKEND;
    hb_face_t *face = (fi->face && be->layout_face) ? be->layout_face(fi->face, style) : NULL;
    l = wui_tk_font_layout_build(face);
#if !defined(WUI_TK_USE_DIRECTWRITE)
    if (face) {
        hb_face_destroy(face);
    }
#endif
    if (!l) {
        return NULL;
    }
    wui_tk_font_layout *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&fi->layouts[variant], &expected, l,
            memory_order_acq_rel, memory_order_acquire)) {
        wui_tk_font_layout_free(l);
        l = expected;
    }
    return l;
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
};

static void emit_span(const struct segment *s, const struct run_hit *hit,
                      int core_start, int start, int count) {
    int offset = start - core_start;
    const wui_tk_glyph_span span = {
        .start = start,
        .count = count,
        .cells = hit->cells + offset,
        .tiles = hit->tiles ? hit->tiles + (size_t)offset * wui_tk_tile_pixels(s->fi) : NULL,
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
        struct run_hit hit = run_fetch(s->fi, &w, &dead);
        if (hit.result == WUI_TK_FONT_RUN_SHAPED) {
            emit_span(s, &hit, c, c, n);
        }
        c += dead >= 0 ? dead + 1 : n;
    }
}

static bool is_input(const struct segment *s, int i) {
    return s->roles[i] == WUI_TK_LAYOUT_INPUT;
}

static void shape_window(const struct segment *s, int ws, int we, int cs, int ce) {
    while (cs < ce && !is_input(s, cs)) cs++;
    while (ce > cs && !is_input(s, ce - 1)) ce--;
    if (cs >= ce || we - ws < 2) {
        return;
    }
    const uint32_t *canon = s->canon + ws;
    uint32_t top = 0u;
    for (int t = 0; t < we - ws; t++) {
        top |= canon[t];
    }
    if (top < WUI_TK_LAYOUT_PAIR_CPS &&
        !wui_tk_font_layout_may_change(s->layout, canon, we - ws)) {
        return;
    }
    const wui_tk_font_window w = {
        .cps = canon,
        .len = we - ws,
        .core = cs - ws,
        .core_len = ce - cs,
        .script = s->script,
        .style = s->style
    };
    struct run_hit hit = run_fetch(s->fi, &w, NULL);
    if (hit.result != WUI_TK_FONT_RUN_SHAPED) {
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
                          int a, int b) {
    int back = l->reach_back;
    int ahead = l->reach_ahead;
    int j = a;
    for (;;) {
        while (j < b && !is_input(s, j)) j++;
        if (j >= b) {
            return;
        }
        int first = j, last = j;
        while (last < b && is_input(s, last)) last++;
        int ws = first - back > a ? first - back : a;
        int we = last + ahead < b ? last + ahead : b;
        for (int q = last; q < we;) {
            if (!is_input(s, q)) {
                q++;
                continue;
            }
            while (q < b && is_input(s, q)) q++;
            last = q;
            we = last + ahead < b ? last + ahead : b;
        }
        if (we - ws <= WUI_TK_RUN_CACHE_MAX) {
            shape_window(s, ws, we, first, last);
        } else {
            int step = WUI_TK_RUN_CACHE_MAX - back - ahead;
            for (int cs = first; cs < last; cs += step) {
                int ce = cs + step < last ? cs + step : last;
                shape_window(s, cs - back > ws ? cs - back : ws,
                             ce + ahead < we ? ce + ahead : we, cs, ce);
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
    if (!canon || !roles) {
        return false;
    }
    seg_capacity = count;
    return true;
}

bool wui_tk_glyph_cache_reserve_segment(int count) {
    return count < 2 || ensure_segment(count);
}

void wui_tk_glyph_cache_shape_segment(wui_tk_font_instance *fi, const uint32_t *cps,
                                      int count, uint16_t style,
                                      wui_tk_glyph_span_fn emit, void *ctx) {
    if (!fi || !cps || !emit || count < 2 || !ensure_segment(count)) {
        return;
    }
    style = wui_tk_instance_style(fi, style) & WUI_TK_FONT_STYLE_VARIANT_MASK;
    const wui_tk_font_layout *l = instance_layout(fi, style);
    if (!l) {
        return;
    }

    uint32_t *canon = seg_canon;
    uint8_t *roles = seg_roles;
    bool any = l->opaque, letter = false;
    uint32_t top = 0u;
    for (int i = 0; i < count; i++) {
        uint32_t cp = cps[i], e = wui_tk_font_layout_entry(l, cp);
        canon[i] = wui_tk_font_layout_entry_cp(e);
        roles[i] = (uint8_t)wui_tk_font_layout_entry_role(e);
        any |= roles[i] >= WUI_TK_LAYOUT_INPUT;
        top |= cp;
        letter |= (cp | 0x20u) - 'a' < 26u;
    }
    if (!any) {
        return;
    }

    struct segment s = {
        .fi = fi,
        .layout = l,
        .cps = cps,
        .canon = canon,
        .roles = roles,
        .emit = emit,
        .ctx = ctx,
        .script = 0u,
        .style = style
    };
    if (top < 128u && !l->opaque) {
        s.script = letter ? (uint32_t)HB_SCRIPT_LATIN : (uint32_t)HB_SCRIPT_COMMON;
        shape_islands(&s, l, 0, count);
        return;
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
                shape_islands(&s, l, a, b);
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

void wui_tk_run_worker_cleanup(void) {
    wui_tk_release_glyphs(priv_run_cells, WUI_TK_RUN_CACHE_MAX);
    free(seg_canon);
    free(seg_roles);
    seg_canon = NULL;
    seg_roles = NULL;
    seg_capacity = 0;
}
