#ifndef WUI_TK_RENDER_INTERNAL_INK_H
#define WUI_TK_RENDER_INTERNAL_INK_H

#include "wui_tk/geom.h"

/* Tests a nonempty ink box against a nonempty repaint clipped to the
 * framebuffer. Its right and bottom edges fit in int32_t. Ink can extend
 * beyond those limits, so widen its sums before comparing them. */
static inline bool wui_tk_render_ink_outside(wui_tk_rect2i ink, wui_tk_rect2i repaint) {
    return ink.y >= repaint.y + repaint.height || (int64_t)ink.y + ink.height <= repaint.y ||
           ink.x >= repaint.x + repaint.width || (int64_t)ink.x + ink.width <= repaint.x;
}

#endif
