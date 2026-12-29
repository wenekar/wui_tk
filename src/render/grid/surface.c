/* Persistent cell-grid surface key and row state tracking. */

#include "wui_tk/grid.h"
#include "wui_tk/gpu.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include <stdlib.h>
#include <string.h>

bool wui_tk_grid_surface_key_eq(
    const wui_tk_grid_surface_key *a, const wui_tk_grid_surface_key *b) {
    if (!a || !b) {
        return false;
    }
    return wui_tk_vec2i_eq(a->canvas, b->canvas) &&
           wui_tk_rect2i_eq(a->grid, b->grid) &&
           wui_tk_vec2i_eq(a->cells, b->cells) &&
           wui_tk_vec2i_eq(a->cell, b->cell) &&
           a->font_version == b->font_version &&
           a->palette_gen == b->palette_gen &&
           a->default_fg == b->default_fg &&
           a->default_bg == b->default_bg &&
           a->cursor_color == b->cursor_color &&
           a->selection_fg == b->selection_fg &&
           a->selection_bg == b->selection_bg &&
           a->base == b->base &&
           a->reverse_video == b->reverse_video &&
           a->blink_on == b->blink_on;
}

void wui_tk_grid_surface_init(wui_tk_grid_surface *s) {
    if (s) {
        memset(s, 0, sizeof(*s));
    }
}

void wui_tk_grid_surface_release(wui_tk_grid_surface *s) {
    if (!s) {
        return;
    }
    if (s->gpu) {
        wui_tk_gpu_grid_surface_free(s->gpu);
    }
    free(s->keys);
    free(s->ui);
    free(s->reach);
    memset(s, 0, sizeof(*s));
}

bool wui_tk_grid_surface_reserve(wui_tk_grid_surface *s, int32_t rows) {
    if (!s || rows < 0) {
        return false;
    }
    if (rows <= s->cap && s->keys && s->ui && s->reach) {
        return true;
    }
    int32_t cap = rows > s->cap ? rows : s->cap;
    size_t n = cap > 0 ? (size_t)cap : 1u;
    if (n > SIZE_MAX / sizeof(*s->keys) ||
        n > SIZE_MAX / sizeof(*s->ui) - 1u ||
        n > SIZE_MAX / sizeof(*s->reach)) {
        s->valid = false;
        return false;
    }
    uint64_t *keys = (uint64_t *)realloc(s->keys, n * sizeof(*keys));
    if (!keys) {
        s->valid = false;
        return false;
    }
    s->keys = keys;
    wui_tk_plan_span *ui = (wui_tk_plan_span *)realloc(s->ui, (n + 1u) * sizeof(*ui));
    if (!ui) {
        s->valid = false;
        return false;
    }
    s->ui = ui;
    uint16_t *reach = (uint16_t *)realloc(s->reach, n * sizeof(*reach));
    if (!reach) {
        s->valid = false;
        return false;
    }
    s->reach = reach;
    s->cap = cap;
    return true;
}

void wui_tk_grid_surface_invalidate(wui_tk_grid_surface *s) {
    if (s) {
        s->valid = false;
    }
}

void wui_tk_grid_surface_commit(
    wui_tk_grid_surface *s, const wui_tk_grid_surface_key *key,
    int32_t rows, const uint64_t *keys, const wui_tk_plan_span *ui,
    const uint16_t *reach) {
    if (!s) {
        return;
    }
    if (!key || rows < 0 || rows > s->cap || !s->keys || !s->ui || !s->reach) {
        s->valid = false;
        return;
    }
    size_t n = (size_t)rows;
    if (n > 0u) {
        if (keys) {
            memmove(s->keys, keys, n * sizeof(*keys));
        } else {
            memset(s->keys, 0, n * sizeof(*s->keys));
        }
    }
    if (ui) {
        memmove(s->ui, ui, (n + 1u) * sizeof(*ui));
    } else {
        memset(s->ui, 0, (n + 1u) * sizeof(*s->ui));
    }
    if (n > 0u) {
        if (reach) {
            memmove(s->reach, reach, n * sizeof(*reach));
        } else {
            memset(s->reach, 0, n * sizeof(*s->reach));
        }
    }
    s->key = *key;
    s->rows = rows;
    s->valid = true;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
