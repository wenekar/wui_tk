#ifndef WUI_TK_RENDER_INTERNAL_WAVE_H
#define WUI_TK_RENDER_INTERNAL_WAVE_H

#include "wui_tk/scene.h"

/* Traverses the visible steps of a pixel-space underline from left to right. */
struct wui_tk_wave_walk {
    int64_t base;
    int32_t x, end, top, bottom, y;
    int32_t half, steps, step, thickness;
    bool descending;
};

/* Starts at the first visible column. The caller intersects the operation
 * with the framebuffer and the active clip to obtain vis. */
static inline bool wui_tk_wave_begin(
    struct wui_tk_wave_walk *w, const wui_tk_scene_op *op, wui_tk_rect2i vis) {
    int32_t half = op->wave.half_period;
    int32_t steps = op->wave.steps;
    if (wui_tk_rect2i_is_empty(vis) || steps < 1 || steps > half || steps > op->bounds_px.height) {
        return false;
    }
    int64_t dx = (int64_t)vis.x - op->bounds_px.x;
    int64_t phase = dx / half;
    int64_t offset = dx % half;
    *w = (struct wui_tk_wave_walk){
        .base = vis.x - offset, .x = vis.x, .end = vis.x + vis.width,
        .top = vis.y, .bottom = vis.y + vis.height, .y = op->bounds_px.y,
        .half = half, .steps = steps, .thickness = op->bounds_px.height - steps + 1,
        /* Invert the rounded-down boundary of the next step. */
        .step = (int32_t)(((offset + 1) * steps - 1) / half),
        .descending = (phase & 1) != 0
    };
    return true;
}

/* Returns the next nonempty rectangle inside the clip, or false at the end. */
static inline bool wui_tk_wave_next(struct wui_tk_wave_walk *w, wui_tk_rect2i *rect) {
    while (w->x < w->end) {
        int32_t x = w->x;
        int64_t y = (int64_t)w->y + (w->descending ? w->step : w->steps - 1 - w->step);
        int64_t right = w->base + (int64_t)(++w->step) * w->half / w->steps;
        w->x = right < w->end ? (int32_t)right : w->end;
        if (w->step == w->steps) {
            w->base += w->half;
            w->step = 0;
            w->descending = !w->descending;
        }
        int64_t bottom = y + w->thickness;
        if (y < w->bottom && bottom > w->top) {
            int32_t y0 = y > w->top ? (int32_t)y : w->top;
            int32_t y1 = bottom < w->bottom ? (int32_t)bottom : w->bottom;
            *rect = wui_tk_rect2i_make(x, y0, w->x - x, y1 - y0);
            return true;
        }
    }
    return false;
}

#endif
