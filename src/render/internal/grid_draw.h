/* Internal lazy cell-grid frame renderer attached to wui_tk_renderer. */

#ifndef WUI_TK_RENDER_INTERNAL_GRID_DRAW_H
#define WUI_TK_RENDER_INTERNAL_GRID_DRAW_H

#include "wui_tk/grid.h"
#include "wui_tk/render.h"

#include <stddef.h>

#ifdef WUI_TK_ENABLE_CELL_GRID

struct wui_tk_grid_renderer;
struct wui_tk_cpu_image_source;

struct wui_tk_grid_renderer *wui_tk_grid_renderer_create(
    wui_tk_font_session *fonts, int isa, int cpu_threads, ptrdiff_t cache_bytes);
void wui_tk_grid_renderer_destroy(struct wui_tk_grid_renderer *gr);

/* Syncs live renderer images to r->gpu before a GPU grid draw. */
void wui_tk_renderer_sync_gpu_images(wui_tk_renderer *r);

/* A recording borrows these static labels through the end of the draw. */
struct wui_tk_grid_trace {
    const char *renderer;
    const char *skip_reason;
};

#ifdef WUI_TK_ENABLE_VULKAN
/* Returns the static reason for the immediately preceding dropped GPU frame. */
const char *wui_tk_vk_grid_drop_reason(const wui_tk_grid_surface *surface);
#endif

wui_tk_grid_result wui_tk_grid_draw_exec(
    wui_tk_renderer *r, struct wui_tk_grid_renderer *gr,
    const struct wui_tk_cpu_image_source *images,
    wui_tk_framebuffer *fb, const wui_tk_grid_frame *frame, struct wui_tk_grid_trace *trace);

bool wui_tk_grid_cursor_band_exec(
    struct wui_tk_grid_renderer *gr, const wui_tk_grid_view *grid,
    int32_t row, int32_t span_begin, int32_t span_cols,
    uint32_t *out, size_t max_px, int32_t *out_w, int32_t *out_h);

#endif /* WUI_TK_ENABLE_CELL_GRID */

#endif /* WUI_TK_RENDER_INTERNAL_GRID_DRAW_H */
