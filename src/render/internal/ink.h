#ifndef WUI_TK_RENDER_INTERNAL_INK_H
#define WUI_TK_RENDER_INTERNAL_INK_H

#include "wui_tk/damage.h"
#include "wui_tk/scene.h"

/* Includes the destination of a mutable image. Uploads can change sampled
 * pixels without changing the scene or the handle. */
static inline void wui_tk_render_damage_image(
    const wui_tk_scene_op *op, wui_tk_vec2i canvas, wui_tk_damage *damage) {
    if (op->flags & WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS) {
        return;
    }
    if (!(op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)) {
        wui_tk_damage_add_all(damage);
        return;
    }
    wui_tk_rect2i bounds = op->bounds_px;
    if (wui_tk_rect2i_clip(&bounds, canvas)) {
        wui_tk_damage_add(damage, bounds);
    }
}

/* Tests a nonempty ink box against a nonempty repaint clipped to the
 * framebuffer. Its right and bottom edges fit in int32_t. Ink can extend
 * beyond those limits, so widen its sums before comparing them. */
static inline bool wui_tk_render_ink_outside(wui_tk_rect2i ink, wui_tk_rect2i repaint) {
    return ink.y >= repaint.y + repaint.height || (int64_t)ink.y + ink.height <= repaint.y ||
           ink.x >= repaint.x + repaint.width || (int64_t)ink.x + ink.width <= repaint.x;
}

#endif
