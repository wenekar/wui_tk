#define _DEFAULT_SOURCE
#include "render/cpu/cell_cache.h"
#include "render/cpu/decor.h"
#include "render/cpu/pool.h"
#include "font/internal/cell_font.h"
#include "wui_tk/render.h"

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define CHECK(cond, ...)                                                         \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "%s:%d: check failed: %s: ", __FILE__, __LINE__,     \
                    #cond);                                                      \
            fprintf(stderr, __VA_ARGS__);                                        \
            fputc('\n', stderr);                                                 \
            exit(1);                                                             \
        }                                                                        \
    } while (0)

#define ITEMS 257
#define ROUNDS 150

struct each_log {
    _Atomic int calls;
    _Atomic int bad;
    int by_worker[WUI_TK_POOL_WORKERS_MAX + 1];
    pthread_t thread[WUI_TK_POOL_WORKERS_MAX + 1];
};

static void each_record(void *ctx, int worker) {
    struct each_log *l = (struct each_log *)ctx;
    atomic_fetch_add(&l->calls, 1);
    if (worker < 0 || worker > WUI_TK_POOL_WORKERS_MAX) {
        atomic_store(&l->bad, 1);
        return;
    }
    l->by_worker[worker]++;
    l->thread[worker] = pthread_self();
}

struct run_log {
    _Atomic int hits[ITEMS];
};

static void run_record(void *ctx, int worker, int begin, int end) {
    struct run_log *l = (struct run_log *)ctx;
    (void)worker;
    for (int i = begin; i < end; i++) {
        atomic_fetch_add(&l->hits[i], 1);
    }
}

static void check_each(struct wui_tk_pool *p, int workers, const char *what) {
    struct each_log l = {0};
    wui_tk_pool_each(p, each_record, &l);
    CHECK(!atomic_load(&l.bad), "%s: a worker number out of range", what);
    CHECK(atomic_load(&l.calls) == workers + 1, "%s: %d calls, want %d", what,
          atomic_load(&l.calls), workers + 1);
    CHECK(pthread_equal(l.thread[0], pthread_self()), "%s: worker 0 is not main thread", what);
    for (int i = 0; i <= workers; i++) {
        CHECK(l.by_worker[i] == 1, "%s: worker %d ran %d times", what, i, l.by_worker[i]);
        for (int j = 0; j < i; j++) {
            CHECK(!pthread_equal(l.thread[i], l.thread[j]),
                  "%s: workers %d and %d share a thread", what, j, i);
        }
    }
}

static void check_run(struct wui_tk_pool *p, int grain, const char *what) {
    struct run_log l = {0};
    wui_tk_pool_run(p, ITEMS, grain, run_record, &l);
    for (int i = 0; i < ITEMS; i++) {
        CHECK(atomic_load(&l.hits[i]) == 1, "%s: item %d ran %d times", what, i,
              atomic_load(&l.hits[i]));
    }
}

static void let_workers_sleep(void) {
    struct timespec t = { .tv_nsec = 200000 };
    nanosleep(&t, NULL);
}

static void pool_case(wui_tk_font_session *fonts, int want) {
    struct wui_tk_pool *p = wui_tk_pool_create(want, fonts);
    CHECK(p != NULL, "pool of %d workers", want);
    int workers = wui_tk_pool_workers(p);
    CHECK(workers == want, "%d workers started, want %d", workers, want);
    char what[64];
    for (int round = 0; round < ROUNDS; round++) {
        snprintf(what, sizeof(what), "%d workers, round %d", workers, round);
        if (round % 7 == 0) {
            let_workers_sleep();
        }
        switch (round % 3) {
        case 0:
            check_each(p, workers, what);
            check_each(p, workers, what);
            break;
        case 1:
            check_each(p, workers, what);
            check_run(p, 1, what);
            break;
        case 2:
            check_run(p, 4, what);
            check_each(p, workers, what);
            break;
        }
    }
    wui_tk_pool_destroy(p);
}

static void decor_and_cell_cache_sanity(void) {
    struct wui_tk_decor_cache *dc = wui_tk_decor_cache_create();
    assert(dc != NULL);
    wui_tk_cell_metrics m = {
        .cell_w = 9,
        .cell_h = 18,
        .baseline = 14,
        .pixel_size = 14,
    };
    const struct wui_tk_decor_set *ds = wui_tk_decor_get(dc, &m);
    assert(ds != NULL);
    assert(ds->underline[WUI_TK_UNDERLINE_SINGLE].y1 > ds->underline[WUI_TK_UNDERLINE_SINGLE].y0);
    assert(ds->underline[WUI_TK_UNDERLINE_CURLY].cov != NULL);
    assert(ds->underline[WUI_TK_UNDERLINE_DOTTED].cov != NULL);
    assert(ds->underline[WUI_TK_UNDERLINE_DASHED].cov != NULL);
    assert(ds->cursor_bar.y1 == 18 && ds->cursor_bar.y0 == 0);

    bool any_curly = false;
    int cy0 = ds->underline[WUI_TK_UNDERLINE_CURLY].y0;
    int cy1 = ds->underline[WUI_TK_UNDERLINE_CURLY].y1;
    for (int y = cy0; y < cy1; y++) {
        for (int x = 0; x < m.cell_w; x++) {
            if (ds->underline[WUI_TK_UNDERLINE_CURLY].cov[y * m.cell_w + x] > 0u) {
                any_curly = true;
                break;
            }
        }
    }
    assert(any_curly);
    wui_tk_decor_cache_destroy(dc);

    struct wui_tk_cell_cache *cc = wui_tk_cell_cache_create((size_t)(256u * 1024u));
    assert(cc != NULL);
    struct wui_tk_cell_cache_worker *cw = wui_tk_cell_cache_worker_create();
    assert(cw != NULL);

    struct wui_tk_cell_class *cls = wui_tk_cell_cache_begin(
        cc, (wui_tk_vec2i){ m.cell_w, m.cell_h }, 1u, 0xFFFFFFFFu, 0xFF000000u, 8, &cw, 1);
    assert(cls != NULL);

    struct wui_tk_cell_key key = {
        .glyph = 'A',
        .font_version = 1u,
        .fg = 0xFFFFFFFFu,
        .bg = 0xFF000000u,
    };
    /* First observation records key in the 2-hit seen filter and returns NULL. */
    assert(wui_tk_cell_cache_claim(cls, cw, &key, false) == NULL);
    wui_tk_cell_cache_publish(cc, cls, &cw, 1);

    /* Second frame promotes the key and allocates a tile slot. */
    cls = wui_tk_cell_cache_begin(
        cc, (wui_tk_vec2i){ m.cell_w, m.cell_h }, 1u, 0xFFFFFFFFu, 0xFF000000u, 8, &cw, 1);
    assert(cls != NULL);
    uint32_t *claimed = wui_tk_cell_cache_claim(cls, cw, &key, false);
    assert(claimed != NULL);
    for (int i = 0; i < m.cell_w * m.cell_h; i++) {
        claimed[i] = 0xFF112233u;
    }
    wui_tk_cell_cache_publish(cc, cls, &cw, 1);

    /* Third frame resolves the published tile. */
    cls = wui_tk_cell_cache_begin(
        cc, (wui_tk_vec2i){ m.cell_w, m.cell_h }, 1u, 0xFFFFFFFFu, 0xFF000000u, 8, &cw, 1);
    assert(cls != NULL);
    struct wui_tk_cell_tile hit = wui_tk_cell_cache_find(cls, cw, &key);
    assert(hit.px != NULL && hit.px[0] == 0xFF112233u);
    assert(!hit.spill);
    wui_tk_cell_cache_publish(cc, cls, &cw, 1);

    wui_tk_cell_cache_worker_destroy(cw);
    wui_tk_cell_cache_destroy(cc);
}

int main(void) {
    wui_tk_srgb_build_luts();
    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    assert(wui_tk_cell_font_init(fonts));
    assert(wui_tk_font_instance_default(fonts) != NULL);
    check_each(NULL, 0, "no pool");
    static const int counts[] = { 0, 1, 3, WUI_TK_POOL_WORKERS_MAX };
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
        pool_case(fonts, counts[i]);
    }
    decor_and_cell_cache_sanity();
    wui_tk_font_done_session(fonts);
    puts("PASS: render cpu pool, decor, and cell_cache");
    return 0;
}
