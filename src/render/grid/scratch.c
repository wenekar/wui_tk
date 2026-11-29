/* Per-thread word scratch buffer for cell-grid row walks. */

#include "wui_tk/grid.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include <stdlib.h>

static _Thread_local uint32_t *g_scratch_words = NULL;
static _Thread_local int32_t g_scratch_cap = 0;

void wui_tk_grid_thread_scratch_release(void) {
    free(g_scratch_words);
    g_scratch_words = NULL;
    g_scratch_cap = 0;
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
    uint32_t *p = (uint32_t *)realloc(g_scratch_words, (size_t)cap * sizeof(*p));
    if (!p) {
        return NULL;
    }
    g_scratch_words = p;
    g_scratch_cap = cap;
    return p;
}

bool wui_tk_grid_thread_scratch_reserve(int32_t words) {
    return words <= g_scratch_cap || wui_tk_grid_thread_scratch(words) != NULL;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
