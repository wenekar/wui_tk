/* Internal two-pass CPU grid row rasterizer adapted from wsap-framework. */

#ifndef WUI_TK_RENDER_CPU_RASTER_H
#define WUI_TK_RENDER_CPU_RASTER_H

#include "font/spi/cell.h"
#include "render/cpu/pair_lut.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef WUI_TK_ENABLE_CELL_GRID

struct wui_tk_cell_cache;
struct wui_tk_cell_cache_worker;
struct wui_tk_cell_class;
struct wui_tk_decor_set;
struct wui_tk_subpx_ch_cache;

enum wui_tk_raster_spill_kind {
    WUI_TK_RASTER_SPILL_ALPHA = 0,
    WUI_TK_RASTER_SPILL_SUBPX = 1,
    WUI_TK_RASTER_SPILL_COLOR = 2,
};

struct wui_tk_raster_spill {
    size_t offset;
    int x0, x1;
    int y0, y1;
    uint32_t fg;
    uint8_t kind;
    bool faint;
};

struct wui_tk_raster_spill_list {
    struct wui_tk_raster_spill *items;
    int n, cap;
    uint8_t *cov;
    size_t used, size;
};

#if defined(__aarch64__)
#define WUI_TK_RASTER_WORKER_ALIGN 128
#else
#define WUI_TK_RASTER_WORKER_ALIGN 64
#endif

struct wui_tk_raster_worker {
    _Alignas(WUI_TK_RASTER_WORKER_ALIGN) wui_tk_pair_lut lut;
    struct wui_tk_cell_cache_worker *cache;
    struct wui_tk_subpx_ch_cache *subpx_ch;
    struct wui_tk_raster_spill_list spill;
    uint32_t *scratch;
    size_t scratch_px;
};

WUI_TK_STATIC_ASSERT(sizeof(struct wui_tk_raster_worker) % WUI_TK_RASTER_WORKER_ALIGN == 0,
                     "wui_tk_raster_worker stride stays a multiple of cache-line alignment");

bool wui_tk_raster_worker_init(
    struct wui_tk_raster_worker *w, struct wui_tk_cell_cache *cache);
void wui_tk_raster_worker_release(struct wui_tk_raster_worker *w);
void wui_tk_raster_workers_balance(struct wui_tk_raster_worker *w, int n);

struct wui_tk_raster_frame {
    wui_tk_font_instance *font;
    const wui_tk_grid_view *grid;
    const struct wui_tk_decor_set *decor;
    struct wui_tk_cell_class *cache;
    uint64_t font_version;
    uint32_t *origin;
    int stride;
    int cw, ch;
    int cols;
    int width;
    int row0;
    bool preserve_background;
};

struct wui_tk_raster_job {
    int row;
    int x0, x1;
    int reach;
};

typedef int (*wui_tk_raster_row_fn)(
    const struct wui_tk_raster_frame *f, struct wui_tk_raster_worker *w,
    const struct wui_tk_raster_job *job);
/* A row function returns the row's ink reach in pixels, or -1 when the row walk
 * could not allocate its row buffer and painted nothing. */

wui_tk_raster_row_fn wui_tk_raster_row_for(int isa);

#endif /* WUI_TK_ENABLE_CELL_GRID */

#endif /* WUI_TK_RENDER_CPU_RASTER_H */
