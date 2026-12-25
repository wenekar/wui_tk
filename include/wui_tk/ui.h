/* Shared UI scene helpers and module teardown entry points. */

#ifndef WUI_TK_UI_H
#define WUI_TK_UI_H

#include "wui_tk/anim.h"
#include "wui_tk/geom.h"
#include "wui_tk/scene.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Appends an active ripple circle into scene clipped to clip with uniform corner radius
 * radius_px in physical pixels (sharp corners when radius_px <= 0).
 * Performs no drawing and returns true when now_ms is 0, ripple is NULL or inactive, or
 * the evaluated radius or alpha is 0.
 * Returns false if scene is NULL while the ripple draws or if appending scene operations fails. */
static inline bool wui_tk_scene_ripple(
    wui_tk_scene *scene,
    wui_tk_rect2i clip,
    int32_t radius_px,
    const wui_tk_ripple *ripple,
    uint64_t now_ms) {
    int32_t radius = 0;
    uint8_t alpha = 0;
    if (!now_ms || !ripple || !ripple->active ||
        !wui_tk_ripple_eval(ripple, now_ms, &radius, &alpha) ||
        radius <= 0 || alpha == 0u) {
        return true;
    }
    if (!scene) {
        return false;
    }
    return wui_tk_scene_push_rounded_clip_px(scene, clip, radius_px) == WUI_TK_OK &&
           wui_tk_scene_add_circle_px(scene, ripple->origin, radius, ripple->color, alpha) == WUI_TK_OK &&
           wui_tk_scene_pop_clip_px(scene) == WUI_TK_OK;
}

/* Releases process-scoped UI caches, including the default stylesheet, sub-part intern table,
 * and widget defaults. Call during shutdown after destroying all surfaces and widgets. */
WUI_TK_EXPORT void wui_tk_ui_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_UI_H */
