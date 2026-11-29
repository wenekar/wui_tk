/* Internal analytical Gaussian box shadow mask cache adapted from wsap-framework. */

#ifndef WUI_TK_SCENE_SHADOW_H
#define WUI_TK_SCENE_SHADOW_H

#include "wui_tk/geom.h"

#include <stdint.h>

#define WUI_TK_SHADOW_MAX_BLUR 64
#define WUI_TK_SHADOW_MAX_RADIUS 48
#define WUI_TK_SHADOW_MAX_EXTENT ((WUI_TK_SHADOW_MAX_BLUR * 3 + 1) / 2)

static inline int32_t wui_tk_shadow_extent(int32_t blur) {
    if (blur <= 0) {
        return 0;
    }
    blur = wui_tk_min_i32(blur, WUI_TK_SHADOW_MAX_BLUR);
    return (blur * 3 + 1) / 2;
}

typedef struct wui_tk_shadow_mask {
    int32_t radius;
    int32_t blur;
    int32_t extent;
    int32_t corner;
    const uint8_t *tile;
    const uint8_t *edge;
} wui_tk_shadow_mask;

/* Builds or returns a cached shadow mask for (radius, blur) on the calling thread.
 * Returns NULL when blur <= 0. */
const wui_tk_shadow_mask *wui_tk_shadow_mask_shape(int32_t radius, int32_t blur);

/* Frees cached shadow masks owned by the calling thread. */
void wui_tk_shadow_cache_destroy(void);

static inline uint8_t wui_tk_shadow_edge_at(const wui_tk_shadow_mask *m, int32_t p) {
    int32_t i = p + m->extent;
    if (i < 0) {
        return 0u;
    }
    if (i > 2 * m->extent) {
        return 255u;
    }
    return m->edge[i];
}

static inline uint8_t wui_tk_shadow_slab(const wui_tk_shadow_mask *m, int32_t p, int32_t len) {
    uint32_t near_cov = wui_tk_shadow_edge_at(m, p);
    uint32_t far_cov = wui_tk_shadow_edge_at(m, len - 1 - p);
    return (near_cov + far_cov > 255u) ? (uint8_t)(near_cov + far_cov - 255u) : 0u;
}

static inline uint8_t wui_tk_shadow_coverage(const wui_tk_shadow_mask *m,
                                             wui_tk_rect2i box,
                                             wui_tk_vec2i p) {
    int32_t px = p.x - box.x;
    int32_t py = p.y - box.y;
    int32_t span = 2 * (m->radius + m->extent);
    if (m->tile && box.width >= span && box.height >= span) {
        int32_t cx = px + m->extent;
        int32_t cy = py + m->extent;
        int32_t mx = box.width - 1 - px + m->extent;
        int32_t my = box.height - 1 - py + m->extent;
        if (mx < cx) {
            cx = mx;
        }
        if (my < cy) {
            cy = my;
        }
        if (cx < m->corner && cy < m->corner) {
            return (cx < 0 || cy < 0) ? 0u : m->tile[(size_t)cy * (size_t)m->corner + (size_t)cx];
        }
    }
    uint32_t sx = wui_tk_shadow_slab(m, px, box.width);
    uint32_t sy = wui_tk_shadow_slab(m, py, box.height);
    return (uint8_t)((sx * sy + 127u) / 255u);
}

#endif /* WUI_TK_SCENE_SHADOW_H */
