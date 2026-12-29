/* Per-thread scratch buffers for cell-grid row walks: a word scratch for shaped
 * code points and a resolved-cell row buffer for the row walks. */

#include "wui_tk/grid.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "base/spi/compiler.h"

#include "render/internal/grid_walk.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#  include <pthread.h>
#endif

static _Thread_local uint32_t *g_scratch_words = NULL;
static _Thread_local int32_t g_scratch_cap = 0;
static _Thread_local wui_tk_grid_cell *g_row_cells = NULL;
static _Thread_local int32_t g_row_cap = 0;

/* Test hook: how many more row-buffer growths fail. Zero or less disables it. */
static _Atomic int row_test_alloc_fail;

#ifndef _WIN32
static pthread_once_t g_scratch_tls_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_scratch_tls_key;
static bool g_scratch_tls_ready;
static _Thread_local bool g_scratch_tls_registered;

static void scratch_tls_destructor(void *ptr) {
    (void)ptr;
    g_scratch_tls_registered = false;
    wui_tk_grid_thread_scratch_release();
}

static void scratch_tls_key_init(void) {
    g_scratch_tls_ready = (pthread_key_create(&g_scratch_tls_key, scratch_tls_destructor) == 0);
}

static void scratch_tls_register(void) {
    if (WUI_TK_EXPECT(g_scratch_tls_registered, 1)) {
        return;
    }
    (void)pthread_once(&g_scratch_tls_once, scratch_tls_key_init);
    if (g_scratch_tls_ready &&
        pthread_setspecific(g_scratch_tls_key, &g_scratch_tls_registered) == 0) {
        g_scratch_tls_registered = true;
    }
}

static void scratch_tls_unregister(void) {
    if (g_scratch_tls_registered) {
        (void)pthread_setspecific(g_scratch_tls_key, NULL);
        g_scratch_tls_registered = false;
    }
}
#else
static void scratch_tls_register(void) {}
static void scratch_tls_unregister(void) {}
#endif

void wui_tk_grid_thread_scratch_release(void) {
    free(g_scratch_words);
    g_scratch_words = NULL;
    g_scratch_cap = 0;
    free(g_row_cells);
    g_row_cells = NULL;
    g_row_cap = 0;
    scratch_tls_unregister();
}

uint32_t *wui_tk_grid_thread_scratch(int32_t words) {
    if (words <= g_scratch_cap) {
        return g_scratch_words;
    }
    int32_t cap = g_scratch_cap > 0 ? g_scratch_cap : 256;
    while (cap < words) {
        if (cap > INT32_MAX / 2) {
            cap = words;
            break;
        }
        cap *= 2;
    }
    size_t cap_sz = (size_t)cap;
    if (cap_sz > SIZE_MAX / sizeof(*g_scratch_words)) {
        return NULL;
    }
    /* Contents are overwritten on every walk, so allocate fresh memory instead
     * of copying stale data through realloc. */
    uint32_t *p = (uint32_t *)malloc(cap_sz * sizeof(*p));
    if (!p) {
        return NULL;
    }
    free(g_scratch_words);
    g_scratch_words = p;
    g_scratch_cap = cap;
    scratch_tls_register();
    return p;
}

bool wui_tk_grid_thread_scratch_reserve(int32_t words) {
    return words <= g_scratch_cap || wui_tk_grid_thread_scratch(words) != NULL;
}

/* Returns the thread row buffer with room for cols resolved cells, or NULL when
 * allocation fails or the test hook forces a failure. */
static wui_tk_grid_cell *thread_row_cells(int32_t cols) {
    if (cols <= g_row_cap) {
        return g_row_cells;
    }
    int32_t cap = g_row_cap > 0 ? g_row_cap : 256;
    while (cap < cols) {
        if (cap > INT32_MAX / 2) {
            cap = cols;
            break;
        }
        cap *= 2;
    }
    size_t cap_sz = (size_t)cap;
    if (cap_sz > SIZE_MAX / sizeof(*g_row_cells)) {
        return NULL;
    }
    wui_tk_grid_cell *p =
        (wui_tk_grid_cell *)malloc(cap_sz * sizeof(*p));
    if (!p) {
        return NULL;
    }
    free(g_row_cells);
    g_row_cells = p;
    g_row_cap = cap;
    scratch_tls_register();
    return p;
}

void wui_tk_grid_thread_row_test_fail(int count) {
    atomic_store_explicit(&row_test_alloc_fail, count, memory_order_relaxed);
}

wui_tk_grid_cell *wui_tk_grid_thread_row_cells(int32_t cols) {
    if (cols <= 0) {
        return NULL;
    }
    /* The hook fires on every request, so a test can fail a walk even when the
     * buffer already fits. */
    if (WUI_TK_EXPECT(atomic_load_explicit(&row_test_alloc_fail, memory_order_relaxed) > 0, 0)) {
        atomic_fetch_sub_explicit(&row_test_alloc_fail, 1, memory_order_relaxed);
        return NULL;
    }
    return thread_row_cells(cols);
}

bool wui_tk_grid_thread_row_reserve(int32_t cols) {
    return wui_tk_grid_thread_row_cells(cols) != NULL;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
