/* Contract tests for the public cell-grid font API: metrics queries before and
 * after initialization, descriptor cache sharing, grapheme interning under
 * concurrency and capacity exhaustion, and teardown after interning. */

#include "font/internal/cell_resolver.h"
#include "wui_tk/font.h"
#include "wui_tk/grid.h"
#include "wui_tk/unicode.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ThreadSanitizer intercepts pthread_create but not glibc's thrd_create, so POSIX builds use
 * pthreads for the concurrent interning workers. */
#ifdef _WIN32
#include <threads.h>
typedef thrd_t test_thread;
#else
#include <pthread.h>
typedef pthread_t test_thread;
#endif

/* Queries the default metrics before any explicit initialization: the resolver
 * initializes the cell-font backend on demand. */
static void test_metrics_before_init(wui_tk_font_session *session) {
    wui_tk_grid_cell_metrics m = {0};
    assert(wui_tk_grid_get_cell_metrics(NULL, (wui_tk_grid_font){0}, &m) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_grid_get_cell_metrics(session, (wui_tk_grid_font){0}, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_grid_get_cell_metrics(session, (wui_tk_grid_font){0}, &m) == WUI_TK_OK);
    assert(m.cell_w > 0 && m.cell_h > 0);
    assert(m.baseline > 0 && m.pixel_size > 0);
    /* The explicit descriptor at the configured default size resolves the same
     * font. */
    wui_tk_grid_cell_metrics named = {0};
    assert(wui_tk_grid_get_cell_metrics(
               session,
               (wui_tk_grid_font){
                   .size_pt = WUI_TK_FONT_DEFAULT_SIZE_PT,
                   .scale_120 = 120u,
               },
               &named) == WUI_TK_OK);
    assert(named.pixel_size == m.pixel_size);
}

/* A configured-size change reaches the zero descriptor, and equivalent
 * descriptors share one retained instance. */
static void test_configured_size_and_sharing(wui_tk_font_session *session) {
    const wui_tk_font_settings size11 = { .cell_size_pt = 11 };
    assert(wui_tk_font_set_settings(session, &size11) == WUI_TK_OK);
    wui_tk_grid_cell_metrics a = {0};
    assert(wui_tk_grid_get_cell_metrics(session, (wui_tk_grid_font){0}, &a) == WUI_TK_OK);
    int retained = wui_tk_grid_font_test_retained(session);
    assert(retained >= 1);

    /* The same descriptor again shares the entry. */
    assert(wui_tk_grid_get_cell_metrics(session, (wui_tk_grid_font){0}, &a) == WUI_TK_OK);
    assert(wui_tk_grid_font_test_retained(session) == retained);

    /* A size change re-resolves the zero descriptor at the new size, while the
     * explicit descriptor at the old size keeps its own entry. */
    const wui_tk_font_settings size13 = { .cell_size_pt = 13 };
    assert(wui_tk_font_set_settings(session, &size13) == WUI_TK_OK);
    wui_tk_grid_cell_metrics b = {0};
    assert(wui_tk_grid_get_cell_metrics(session, (wui_tk_grid_font){0}, &b) == WUI_TK_OK);
    assert(b.pixel_size == WUI_TK_FONT_PT_TO_PX(13));
    assert(b.pixel_size != a.pixel_size);
    assert(wui_tk_grid_font_test_retained(session) == retained + 1);
    wui_tk_grid_cell_metrics old = {0};
    assert(wui_tk_grid_get_cell_metrics(
               session,
               (wui_tk_grid_font){ .size_pt = 11, .scale_120 = 120u }, &old) == WUI_TK_OK);
    assert(old.pixel_size == a.pixel_size);
    assert(wui_tk_grid_font_test_retained(session) == retained + 1);
    assert(wui_tk_font_set_settings(session, NULL) == WUI_TK_OK);
}

enum { INTERN_THREADS = 4, INTERN_PER_THREAD = 2000 };

struct intern_worker_ctx {
    wui_tk_font_session *session;
    _Atomic uint32_t mismatches;
    /* The sequence every thread shares, and the ID the main thread saw. */
    uint32_t shared[2];
    uint32_t shared_id;
};

static void intern_worker_run(struct intern_worker_ctx *ctx) {
    /* The shared sequence interns to the same ID on every thread. */
    if (wui_tk_grid_intern_grapheme(ctx->session, ctx->shared, 2) != ctx->shared_id) {
        atomic_fetch_add(&ctx->mismatches, 1u);
    }
    for (int i = 0; i < INTERN_PER_THREAD; i++) {
        const uint32_t seq[2] = {
            'a' + (uint32_t)(i % 26u),
            0x0300u + (uint32_t)(i % 16u),
        };
        uint32_t id = wui_tk_grid_intern_grapheme(ctx->session, seq, 2);
        if (id == 0u || !wui_tk_grapheme_is_handle(id)) {
            atomic_fetch_add(&ctx->mismatches, 1u);
            continue;
        }
        /* The same sequence interns to the same ID on every repeat. */
        if (wui_tk_grid_intern_grapheme(ctx->session, seq, 2) != id) {
            atomic_fetch_add(&ctx->mismatches, 1u);
        }
        uint32_t out[8] = { 0 };
        int len = wui_tk_glyph_intern_expand(ctx->session, id, out, 8);
        if (len != 2 || out[0] != seq[0] || out[1] != seq[1]) {
            atomic_fetch_add(&ctx->mismatches, 1u);
        }
    }
}

#ifdef _WIN32
static int intern_worker(void *ud) {
    intern_worker_run((struct intern_worker_ctx *)ud);
    return 0;
}
#else
static void *intern_worker(void *ud) {
    intern_worker_run((struct intern_worker_ctx *)ud);
    return NULL;
}
#endif

/* Interning runs concurrently, keeps IDs stable, and expands every ID. */
static void test_concurrent_interning(wui_tk_font_session *session) {
    test_thread threads[INTERN_THREADS];
    struct intern_worker_ctx ctx[INTERN_THREADS];
    const uint32_t shared[2] = { 'e', 0x0301u };
    assert(wui_tk_grid_intern_grapheme(NULL, shared, 2) == shared[0]);
    uint32_t shared_id = wui_tk_grid_intern_grapheme(session, shared, 2);
    for (int i = 0; i < INTERN_THREADS; i++) {
        memset(&ctx[i], 0, sizeof(ctx[i]));
        ctx[i].session = session;
        memcpy(ctx[i].shared, shared, sizeof(shared));
        ctx[i].shared_id = shared_id;
#ifdef _WIN32
        assert(thrd_create(&threads[i], intern_worker, &ctx[i]) == thrd_success);
#else
        assert(pthread_create(&threads[i], NULL, intern_worker, &ctx[i]) == 0);
#endif
    }
    for (int i = 0; i < INTERN_THREADS; i++) {
#ifdef _WIN32
        int r = 0;
        assert(thrd_join(threads[i], &r) == thrd_success);
#else
        assert(pthread_join(threads[i], NULL) == 0);
#endif
        assert(atomic_load(&ctx[i].mismatches) == 0u);
    }
}

/* Interning past capacity resets the table once; the ended ID is retired and
 * the sequence interns again with a fresh ID, while a new sequence still
 * interns successfully afterwards. */
static void test_intern_capacity_exhaustion(wui_tk_font_session *session) {
    const uint32_t survivor[2] = { 's', 0x0301u };
    uint32_t survivor_id = wui_tk_grid_intern_grapheme(session, survivor, 2);
    assert(wui_tk_grapheme_is_handle(survivor_id));
    for (uint32_t i = 0; i < 70000u; i++) {
        const uint32_t seq[2] = { 'a' + (i % 26u), 0x0300u + (i / 26u) };
        (void)wui_tk_grid_intern_grapheme(session, seq, 2);
    }
    /* The reset retired the ID; the sequence interns again with a fresh one. */
    uint32_t again = wui_tk_grid_intern_grapheme(session, survivor, 2);
    assert(wui_tk_grapheme_is_handle(again));
    assert(again != survivor_id);
    uint32_t out[8] = { 0 };
    assert(wui_tk_glyph_intern_expand(session, again, out, 8) == 2);
    assert(out[0] == 's' && out[1] == 0x0301u);

    const uint32_t fresh[2] = { 'z', 0x0301u };
    uint32_t fresh_id = wui_tk_grid_intern_grapheme(session, fresh, 2);
    assert(wui_tk_grapheme_is_handle(fresh_id));
    assert(wui_tk_glyph_intern_expand(session, fresh_id, out, 8) == 2);
    assert(out[0] == 'z' && out[1] == 0x0301u);
}

/* Teardown after interning without rendering releases the table, and a fresh
 * session does not expand IDs from the destroyed session. */
static void test_teardown_after_interning(void) {
    wui_tk_font_session *first = NULL;
    assert(wui_tk_font_new_session(&first) == WUI_TK_OK);
    const uint32_t seq[3] = { 'a', 0x0301u, 0x0323u };
    uint32_t id = wui_tk_grid_intern_grapheme(first, seq, 3);
    assert(wui_tk_grapheme_is_handle(id));
    wui_tk_font_done_session(first);

    wui_tk_font_session *second = NULL;
    assert(wui_tk_font_new_session(&second) == WUI_TK_OK);
    uint32_t out[8] = { 0 };
    assert(wui_tk_glyph_intern_expand(second, id, out, 8) == 1);
    assert(out[0] == 0xFFFDu);
    /* The next session interns the sequence again with a fresh ID. */
    uint32_t again = wui_tk_grid_intern_grapheme(second, seq, 3);
    assert(wui_tk_grapheme_is_handle(again));
    assert(wui_tk_glyph_intern_expand(second, again, out, 8) == 3);
    wui_tk_font_done_session(second);
    wui_tk_font_done_session(NULL);
}

int main(void) {
    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    test_metrics_before_init(session);
    test_configured_size_and_sharing(session);
    test_concurrent_interning(session);
    test_intern_capacity_exhaustion(session);
    wui_tk_font_done_session(session);
    test_teardown_after_interning();
    puts("PASS: cell-grid font metrics and interning");
    return 0;
}
