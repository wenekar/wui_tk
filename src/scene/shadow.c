/* Analytical Gaussian box shadow mask generator adapted from wsap-framework. */

#include "scene/shadow.h"
#include "scene/shape_math.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define WUI_TK_SHADOW_CACHE_SLOTS 4

#if defined(_MSC_VER)
#  define WUI_TK_THREAD_LOCAL __declspec(thread)
#else
#  define WUI_TK_THREAD_LOCAL _Thread_local
#endif

struct wui_tk_shadow_slot {
    wui_tk_shadow_mask mask;
    uint8_t *tile;
    uint8_t edge[2 * WUI_TK_SHADOW_MAX_EXTENT + 1];
    bool ready;
};

struct wui_tk_shadow_cache {
    struct wui_tk_shadow_slot slots[WUI_TK_SHADOW_CACHE_SLOTS];
    int next;
};

static WUI_TK_THREAD_LOCAL struct wui_tk_shadow_cache g_shadow_cache;

static uint8_t *shadow_build_tile_shape(int32_t radius, int32_t extent, float sigma) {
    int32_t c = radius + 2 * extent;
    int32_t n = wui_tk_max_i32(radius * 4, 32);
    float r = (float)radius;
    uint8_t *tile = (uint8_t *)malloc((size_t)c * (size_t)c);
    float *rows = (float *)malloc((size_t)c * (size_t)n * sizeof(*rows));
    float *cols = (float *)malloc((size_t)c * (size_t)n * sizeof(*cols));
    if (!tile || !rows || !cols) {
        free(tile);
        free(rows);
        free(cols);
        return NULL;
    }
    for (int32_t i = 0; i < c; i++) {
        float p = (float)(i - extent) + 0.5f;
        for (int32_t k = 0; k < n; k++) {
            float v = wui_tk_shape_shadow_slice(r, k, n);
            rows[(size_t)i * (size_t)n + (size_t)k] =
                wui_tk_shape_shadow_row_term(p, v, r, n, sigma);
            cols[(size_t)i * (size_t)n + (size_t)k] =
                wui_tk_shape_shadow_col_term(p, v, r, sigma);
        }
    }
    for (int32_t dy = 0; dy < c; dy++) {
        float y = (float)(dy - extent) + 0.5f;
        const float *rv = rows + (size_t)dy * (size_t)n;
        for (int32_t dx = 0; dx < c; dx++) {
            const float *cv = cols + (size_t)dx * (size_t)n;
            float sum = 0.0f;
            for (int32_t k = 0; k < n; k++) {
                sum += rv[k] * cv[k];
            }
            float x = (float)(dx - extent) + 0.5f;
            tile[(size_t)dy * (size_t)c + (size_t)dx] =
                (uint8_t)wui_tk_shape_shadow_tile(sum, x, y, r, sigma);
        }
    }
    free(rows);
    free(cols);
    return tile;
}

const wui_tk_shadow_mask *wui_tk_shadow_mask_shape(int32_t radius, int32_t blur) {
    if (blur <= 0) {
        return NULL;
    }
    blur = wui_tk_min_i32(blur, WUI_TK_SHADOW_MAX_BLUR);
    radius = wui_tk_clamp_i32(radius, 0, WUI_TK_SHADOW_MAX_RADIUS);

    for (int i = 0; i < WUI_TK_SHADOW_CACHE_SLOTS; i++) {
        struct wui_tk_shadow_slot *hit = &g_shadow_cache.slots[i];
        if (hit->ready && hit->mask.radius == radius && hit->mask.blur == blur) {
            return &hit->mask;
        }
    }

    struct wui_tk_shadow_slot *s = &g_shadow_cache.slots[g_shadow_cache.next];
    g_shadow_cache.next = (g_shadow_cache.next + 1) % WUI_TK_SHADOW_CACHE_SLOTS;
    free(s->tile);
    s->tile = NULL;
    s->ready = false;

    int32_t extent = wui_tk_shadow_extent(blur);
    float sigma = (float)blur * 0.5f;
    for (int32_t i = 0; i <= 2 * extent; i++) {
        s->edge[i] = (uint8_t)wui_tk_shape_shadow_edge(i - extent, sigma);
    }
    if (radius > 0) {
        s->tile = shadow_build_tile_shape(radius, extent, sigma);
    }

    s->mask.radius = radius;
    s->mask.blur = blur;
    s->mask.extent = extent;
    s->mask.corner = radius + 2 * extent;
    s->mask.tile = s->tile;
    s->mask.edge = s->edge;
    s->ready = true;
    return &s->mask;
}

void wui_tk_shadow_cache_destroy(void) {
    for (int i = 0; i < WUI_TK_SHADOW_CACHE_SLOTS; i++) {
        free(g_shadow_cache.slots[i].tile);
        memset(&g_shadow_cache.slots[i], 0, sizeof(g_shadow_cache.slots[i]));
    }
    g_shadow_cache.next = 0;
}
