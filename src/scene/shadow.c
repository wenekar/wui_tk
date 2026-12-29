/* Analytical Gaussian box shadow mask generator adapted from wsap-framework. */

#include "wui_tk/scene.h"
#include "scene/spi/shape_math.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#  include <pthread.h>
#endif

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
    bool tls_registered;
};

static WUI_TK_THREAD_LOCAL struct wui_tk_shadow_cache g_shadow_cache;

static void shadow_cache_clear_ptr(struct wui_tk_shadow_cache *cache) {
    if (!cache) {
        return;
    }
    for (int i = 0; i < WUI_TK_SHADOW_CACHE_SLOTS; i++) {
        free(cache->slots[i].tile);
        memset(&cache->slots[i], 0, sizeof(cache->slots[i]));
    }
    cache->next = 0;
    cache->tls_registered = false;
}

#if !defined(_WIN32)
static pthread_once_t g_shadow_tls_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_shadow_tls_key;

static void shadow_tls_destructor(void *ptr) {
    shadow_cache_clear_ptr((struct wui_tk_shadow_cache *)ptr);
}

static void shadow_tls_init_key(void) {
    (void)pthread_key_create(&g_shadow_tls_key, shadow_tls_destructor);
}

static void shadow_register_tls_cleanup(struct wui_tk_shadow_cache *cache) {
    if (cache->tls_registered) {
        return;
    }
    (void)pthread_once(&g_shadow_tls_once, shadow_tls_init_key);
    (void)pthread_setspecific(g_shadow_tls_key, cache);
    cache->tls_registered = true;
}
#else
static void shadow_register_tls_cleanup(struct wui_tk_shadow_cache *cache) {
    (void)cache;
}
#endif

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
    shadow_register_tls_cleanup(&g_shadow_cache);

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
#if !defined(_WIN32)
    if (g_shadow_cache.tls_registered) {
        (void)pthread_setspecific(g_shadow_tls_key, NULL);
    }
#endif
    shadow_cache_clear_ptr(&g_shadow_cache);
}

int32_t wui_tk_shadow_blur_extent(int32_t blur) {
    return wui_tk_shadow_extent(blur);
}

uint8_t wui_tk_shadow_box_alpha(wui_tk_rect2i box, int32_t radius, int32_t blur,
                                wui_tk_vec2i p) {
    if (box.width <= 0 || box.height <= 0) {
        return 0u;
    }
    const wui_tk_shadow_mask *mask = wui_tk_shadow_mask_shape(radius, blur);
    if (!mask) {
        return wui_tk_rect2i_contains(box, p) ? 255u : 0u;
    }
    return wui_tk_shadow_coverage(mask, box, p);
}

void wui_tk_shadow_box_row(wui_tk_rect2i box, int32_t radius, int32_t blur,
                           int32_t y, int32_t x0, int32_t count, uint8_t *out_alpha) {
    if (!out_alpha || count <= 0) {
        return;
    }
    if (box.width <= 0 || box.height <= 0) {
        memset(out_alpha, 0, (size_t)count);
        return;
    }
    const wui_tk_shadow_mask *mask = wui_tk_shadow_mask_shape(radius, blur);
    if (!mask) {
        int64_t end_x = (int64_t)box.x + box.width;
        int64_t end_y = (int64_t)box.y + box.height;
        bool y_ok = ((int64_t)y >= box.y && (int64_t)y < end_y);
        for (int32_t i = 0; i < count; i++) {
            int64_t px = (int64_t)x0 + i;
            out_alpha[i] = (y_ok && px >= box.x && px < end_x) ? 255u : 0u;
        }
        return;
    }
    for (int32_t i = 0; i < count; i++) {
        out_alpha[i] = wui_tk_shadow_coverage(
            mask, box, wui_tk_vec2i_make(wui_tk_sat_i32((int64_t)x0 + i), y));
    }
}

void wui_tk_shadow_release_thread_cache(void) {
    wui_tk_shadow_cache_destroy();
}
