/* Glyph raster, color, and subpixel buffer allocation and cleanup. */

#define _GNU_SOURCE
#include "font/internal/cell_font.h"

#include <stdlib.h>
#include <string.h>

bool wui_tk_glyph_reset(wui_tk_glyph *g, unsigned width, unsigned rows) {
    if (!g) {
        return false;
    }
    void *r = g->raster;
    void *c = g->color;
    uint8_t **s = g->subpx;
    uint32_t rc = g->raster_capacity;
    uint32_t cc = g->color_capacity;
    uint32_t sc = g->subpx_capacity;
    *g = (wui_tk_glyph){
        .raster = r,
        .raster_capacity = rc,
        .color = c,
        .color_capacity = cc,
        .subpx = s,
        .subpx_capacity = sc
    };
    return wui_tk_glyph_prepare(g, width, rows);
}

bool wui_tk_glyph_color_plane(wui_tk_glyph *g) {
    if (!g || !g->width || !wui_tk_glyph_rows(g)) {
        return false;
    }
    size_t needed = (size_t)wui_tk_glyph_rows(g) * (size_t)g->width * sizeof(*g->color);
    if (needed > g->color_capacity) {
        if (needed > UINT32_MAX) {
            return false;
        }
        void *p = realloc(g->color, needed);
        if (!p) {
            return false;
        }
        g->color = (uint32_t *)p;
        g->color_capacity = (uint32_t)needed;
    }
    memset(g->color, 0, needed);
    return true;
}

bool wui_tk_glyph_subpx_plane(wui_tk_glyph *g) {
    if (!g || !g->width || !wui_tk_glyph_rows(g)) {
        return false;
    }
    size_t rows = (size_t)wui_tk_glyph_rows(g);
    size_t ptr_bytes = rows * sizeof(*g->subpx);
    size_t data_bytes = rows * (size_t)g->width * 3u;
    size_t needed = ptr_bytes + data_bytes;
    if (needed > g->subpx_capacity) {
        if (needed > UINT32_MAX) {
            return false;
        }
        void *p = realloc(g->subpx, needed);
        if (!p) {
            return false;
        }
        g->subpx = (uint8_t **)p;
        g->subpx_capacity = (uint32_t)needed;
    }
    uint8_t *pixels = (uint8_t *)(g->subpx + rows);
    memset(pixels, 0, data_bytes);
    for (size_t y = 0u; y < rows; y++) {
        g->subpx[y] = pixels + y * (size_t)g->width * 3u;
    }
    g->has_subpx_ink = 1u;
    return true;
}

bool wui_tk_glyph_prepare(wui_tk_glyph *g, unsigned width, unsigned rows) {
    if (!g || !width || width > UINT16_MAX || !rows || rows > UINT16_MAX) {
        return false;
    }
    g->width = (uint16_t)width;
    g->height = (uint16_t)rows;
    g->mask_words = (uint16_t)((width + 63u) / 64u);
    size_t nrows = g->height;
    size_t mask_bytes = nrows * (size_t)g->mask_words * sizeof(*g->row_masks);
    size_t needed = mask_bytes + nrows * sizeof(*g->alpha) + nrows * (size_t)g->width;
    if (needed > g->raster_capacity) {
        if (needed > UINT32_MAX) {
            g->width = 0u;
            return false;
        }
        void *p = realloc(g->raster, needed);
        if (!p) {
            g->width = 0u;
            return false;
        }
        g->raster = p;
        g->raster_capacity = (uint32_t)needed;
    }
    memset(g->raster, 0, needed);
    g->row_masks = (uint64_t *)g->raster;
    g->alpha = (uint8_t **)((char *)g->raster + mask_bytes);
    uint8_t *pixels = (uint8_t *)(g->alpha + nrows);
    for (size_t y = 0u; y < nrows; y++) {
        g->alpha[y] = pixels + y * (size_t)g->width;
    }
    /* Leave any retained subpixel allocation uninitialized until an LCD blit
     * calls wui_tk_glyph_subpx_plane(); every reader gates access on
     * has_subpx_ink. */
    g->has_subpx_ink = 0u;
    if (g->color && !wui_tk_glyph_color_plane(g)) {
        g->width = 0u;
        return false;
    }
    return true;
}

void wui_tk_glyph_release(wui_tk_glyph *g) {
    if (!g) {
        return;
    }
    free(g->raster);
    free(g->color);
    free(g->subpx);
    *g = (wui_tk_glyph){0};
}
