/* SIMD-accelerated CPU scene rasterizer for wui_tk_scene. */

#include "wui_tk/anim.h"
#include "base/spi/compiler.h"
#include "font/spi/cell.h"
#include "font/spi/scene_text.h"
#include "wui_tk/font.h"
#include "wui_tk/render.h"
#include "wui_tk/unicode.h"
#include "render/cpu/blend.h"
#include "render/cpu/image_source.h"
#include "render/internal/ink.h"
#include "render/internal/session.h"
#include "render/internal/wave.h"
#include "render/gpu/grid_build.h"
#include "render/internal/instance_image.h"
#include "render/cpu/isa.h"
#include "render/cpu/kernels.h"
#include "render/cpu/pair_lut.h"
#include "scene/spi/shape_math.h"

#include <limits.h>
#include <math.h>
#ifndef _WIN32
#include <pthread.h>
#endif
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define WUI_TK_CPU_CHUNK 256

static float clampf01(float v) {
    if (!(v > 0.0f)) {
        return 0.0f;
    }
    if (v >= 1.0f) {
        return 1.0f;
    }
    return v;
}

static uint8_t quantize_cov_f(float v) {
    if (!(v > 0.0f)) {
        return 0u;
    }
    if (v >= 1.0f) {
        return 255u;
    }
    return (uint8_t)(v * 255.0f + 0.5f);
}

static int32_t floor_i32(float v) {
    if (!isfinite(v)) {
        return 0;
    }
    double d = floor((double)v);
    if (d <= (double)INT32_MIN) {
        return INT32_MIN;
    }
    if (d >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)d;
}

static int32_t ceil_i32(float v) {
    if (!isfinite(v)) {
        return 0;
    }
    double d = ceil((double)v);
    if (d <= (double)INT32_MIN) {
        return INT32_MIN;
    }
    if (d >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)d;
}

static int32_t px_nonneg_i32(float v) {
    if (!isfinite(v) || v <= 0.0f) {
        return 0;
    }
    double d = (double)v;
    if (d >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)d;
}

static inline int32_t px_clamp_i64_i32(int64_t v, int32_t lo, int32_t hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return (int32_t)v;
}

static float select_corner_radius(float px, float py, uint8_t mask, float radius) {
    uint8_t bit = (py < 0.0f)
        ? ((px < 0.0f) ? 1u : 2u)
        : ((px < 0.0f) ? 8u : 4u);
    return (mask & bit) != 0u ? radius : 0.0f;
}

static float sd_rounded_box(float px, float py, float hx, float hy, uint8_t mask, float radius) {
    float min_h = hx < hy ? hx : hy;
    float r = select_corner_radius(px, py, mask, radius);
    if (r > min_h) {
        r = min_h;
    }
    float qx = fabsf(px) - hx + r;
    float qy = fabsf(py) - hy + r;
    float max_q = qx > qy ? qx : qy;
    float in_d = max_q < 0.0f ? max_q : 0.0f;
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    return in_d + sqrtf(ox * ox + oy * oy) - r;
}

static float sd_segment(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax;
    float pay = py - ay;
    float bax = bx - ax;
    float bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = denom > 1e-6f ? clampf01((pax * bax + pay * bay) / denom) : 0.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return sqrtf(dx * dx + dy * dy);
}

static float shadow_erf(float x) {
    float s = x < 0.0f ? -1.0f : (x > 0.0f ? 1.0f : 0.0f);
    float a = fabsf(x);
    float poly = 1.0f + (0.278393f + (0.230389f + 0.078108f * (a * a)) * a) * a;
    float sq = poly * poly;
    return s - s / (sq * sq);
}

static uint8_t sample_atlas_cov(const wui_tk_glyph_atlas_view *atlas, uint8_t corner_mask, float u, float v) {
    if (!atlas || atlas->width == 0u || atlas->height == 0u ||
        atlas->width > (uint32_t)INT32_MAX || atlas->height > (uint32_t)INT32_MAX) {
        return 0u;
    }
    double ud = isfinite(u) ? floor((double)u * (double)atlas->width) : 0.0;
    double vd = isfinite(v) ? floor((double)v * (double)atlas->height) : 0.0;
    double max_x = (double)(atlas->width - 1u);
    double max_y = (double)(atlas->height - 1u);
    if (ud < 0.0) ud = 0.0;
    if (ud > max_x) ud = max_x;
    if (vd < 0.0) vd = 0.0;
    if (vd > max_y) vd = max_y;
    int32_t ax = (int32_t)ud;
    int32_t ay = (int32_t)vd;

    if ((corner_mask == 1u || corner_mask == 2u) && atlas->rgba8_pixels.data && atlas->rgba8_pixels.len > 0u) {
        size_t row_bytes = (size_t)atlas->width * 4u;
        size_t stride = atlas->rgba8_stride_bytes >= row_bytes ? (size_t)atlas->rgba8_stride_bytes : row_bytes;
        size_t off = (size_t)ay * stride + (size_t)ax * 4u;
        if (off + 4u <= atlas->rgba8_pixels.len) {
            if (corner_mask == 2u) {
                const uint8_t *p = atlas->rgba8_pixels.data + off;
                return (uint8_t)(((unsigned int)p[0] * 77u + (unsigned int)p[1] * 150u + (unsigned int)p[2] * 29u) >> 8);
            }
            return atlas->rgba8_pixels.data[off + 3u];
        }
    }

    if (atlas->pixels.len == 0u || !atlas->pixels.data) {
        return 0u;
    }
    uint32_t bpp = atlas->format == WUI_TK_GLYPH_ATLAS_R8 ? 1u : 4u;
    size_t row_bytes = (size_t)atlas->width * (size_t)bpp;
    size_t stride = atlas->stride_bytes >= row_bytes ? (size_t)atlas->stride_bytes : row_bytes;
    size_t off = (size_t)ay * stride + (size_t)ax * (size_t)bpp;
    if (off + bpp > atlas->pixels.len) {
        return 0u;
    }
    if (bpp == 1u) {
        return atlas->pixels.data[off];
    }
    return atlas->pixels.data[off + 3u];
}

static inline uint32_t color_to_argb32(wui_tk_color c) {
    return ((uint32_t)c.a << 24) |
           ((uint32_t)c.r << 16) |
           ((uint32_t)c.g << 8) |
           (uint32_t)c.b;
}

static _Atomic(const struct wui_tk_render_kernels *) g_px_kernels_cache;

static const struct wui_tk_render_kernels *px_scene_kernels(void) {
    const struct wui_tk_render_kernels *k =
        atomic_load_explicit(&g_px_kernels_cache, memory_order_acquire);
    if (!k) {
        k = wui_tk_render_kernels_for(wui_tk_render_isa_resolve(WUI_TK_ISA_AUTO));
        atomic_store_explicit(&g_px_kernels_cache, k, memory_order_release);
    }
    return k;
}

#ifndef _WIN32
static _Thread_local wui_tk_pair_lut *g_px_luts_tls;
static pthread_key_t g_px_luts_key;
static pthread_once_t g_px_luts_once = PTHREAD_ONCE_INIT;
static bool g_px_luts_key_ok;

static void px_luts_destroy(void *p) {
    wui_tk_pair_lut_destroy((wui_tk_pair_lut *)p);
    free(p);
}

static void px_luts_key_init(void) {
    g_px_luts_key_ok = pthread_key_create(&g_px_luts_key, px_luts_destroy) == 0;
}

static wui_tk_pair_lut *px_luts_get(void) {
    if (g_px_luts_tls) {
        return g_px_luts_tls;
    }
    pthread_once(&g_px_luts_once, px_luts_key_init);
    if (!g_px_luts_key_ok) {
        return NULL;
    }
    size_t sz = (sizeof(wui_tk_pair_lut) + 63u) & ~(size_t)63u;
    wui_tk_pair_lut *luts = (wui_tk_pair_lut *)aligned_alloc(64, sz);
    if (!luts) {
        return NULL;
    }
    memset(luts, 0, sizeof(*luts));
    if (pthread_setspecific(g_px_luts_key, luts) != 0) {
        free(luts);
        return NULL;
    }
    g_px_luts_tls = luts;
    return luts;
}
#else
static wui_tk_pair_lut *px_luts_get(void) {
    return NULL;
}
#endif

struct px_text_lut_cache {
    wui_tk_pair_lut *luts;
    uint32_t alpha_fg;
    uint32_t alpha_bg;
    const uint32_t *alpha_lut;
    uint32_t subpx_fg;
    uint32_t subpx_bg;
    const wui_tk_subpx_lut *subpx_lut;
    bool luts_failed;
};

static inline WUI_TK_ALWAYS_INLINE unsigned px_div255_round(unsigned x) {
    unsigned u = x + 128u;
    return (u + (u >> 8)) >> 8;
}

static inline bool px_uniform(const uint32_t *dst, int32_t n) {
    if (n <= 1) {
        return true;
    }
#if defined(WUI_TK_KERNEL_NEON)
    uint32_t c = dst[0];
    if (n <= 8) {
        uint64_t c64 = ((uint64_t)c << 32) | c;
        uint64_t diff = 0u;
        int32_t i = 0;
        for (; i + 2 <= n; i += 2) {
            uint64_t v;
            memcpy(&v, dst + i, 8);
            diff |= v ^ c64;
        }
        if (i < n) {
            diff |= (uint32_t)(dst[i] ^ c);
        }
        return diff == 0u;
    }
    int32_t i = 0;
    uint32x4_t ref = vdupq_n_u32(c);
    for (; i <= n - 16; i += 16) {
        uint32x4_t d0 = vorrq_u32(
            veorq_u32(vld1q_u32(dst + i), ref), veorq_u32(vld1q_u32(dst + i + 4), ref));
        uint32x4_t d1 = vorrq_u32(
            veorq_u32(vld1q_u32(dst + i + 8), ref), veorq_u32(vld1q_u32(dst + i + 12), ref));
        if (vmaxvq_u32(vorrq_u32(d0, d1)) != 0u) {
            return false;
        }
    }
    for (; i <= n - 4; i += 4) {
        if (vmaxvq_u32(veorq_u32(vld1q_u32(dst + i), ref)) != 0u) {
            return false;
        }
    }
    for (; i < n; i++) {
        if (dst[i] != c) {
            return false;
        }
    }
    return true;
#else
    /* Equal overlapping spans mean every pair of neighbors matches.
     * The system comparison can inspect several pixels per instruction. */
    return memcmp(dst, dst + 1, (size_t)(n - 1) * sizeof(*dst)) == 0;
#endif
}

static WUI_TK_NOINLINE const uint32_t *px_lut_lookup_alpha_slow(
    struct px_text_lut_cache *cache, uint32_t fg, uint32_t bg) {
    if (!cache->luts) {
        if (cache->luts_failed) {
            return NULL;
        }
        cache->luts = px_luts_get();
        if (!cache->luts) {
            cache->luts_failed = true;
            return NULL;
        }
    }
    const uint32_t *lut = wui_tk_pair_lut_alpha(cache->luts, fg, bg, false);
    if (lut) {
        cache->alpha_fg = fg;
        cache->alpha_bg = bg;
        cache->alpha_lut = lut;
    }
    return lut;
}

static inline WUI_TK_ALWAYS_INLINE const uint32_t *px_lut_lookup_alpha(
    struct px_text_lut_cache *cache, uint32_t fg, uint32_t bg) {
    if (WUI_TK_EXPECT(cache->alpha_lut && cache->alpha_fg == fg && cache->alpha_bg == bg, 1)) {
        return cache->alpha_lut;
    }
    return px_lut_lookup_alpha_slow(cache, fg, bg);
}

static inline WUI_TK_ALWAYS_INLINE void px_compose_alpha_lut_inline(
    const struct wui_tk_render_kernels *k, uint32_t *dst, const uint8_t *cov,
    int32_t n, const uint32_t *lut) {
    if (n <= 16) {
        int32_t i = 0;
        for (; i + 4 <= n; i += 4) {
            uint32_t c;
            memcpy(&c, cov + i, 4);
            dst[i] = lut[c & 255u];
            dst[i + 1] = lut[(c >> 8) & 255u];
            dst[i + 2] = lut[(c >> 16) & 255u];
            dst[i + 3] = lut[c >> 24];
        }
        for (; i < n; i++) {
            dst[i] = lut[cov[i]];
        }
        return;
    }
#if defined(WUI_TK_KERNEL_NEON)
    if (k->isa == WUI_TK_ISA_NEON) {
        /* Callers ensure dst already holds bg == lut[0], so zero coverage words skip stores. */
        int32_t i = 0;
        for (; i + 8 <= n; i += 8) {
            uint64_t c;
            memcpy(&c, cov + i, 8);
            if (!c) {
                continue;
            }
            uint32_t p0[4] = {
                lut[c & 255u],
                lut[(c >> 8) & 255u],
                lut[(c >> 16) & 255u],
                lut[(c >> 24) & 255u],
            };
            uint32_t p1[4] = {
                lut[(c >> 32) & 255u],
                lut[(c >> 40) & 255u],
                lut[(c >> 48) & 255u],
                lut[c >> 56],
            };
            vst1q_u32(dst + i, vld1q_u32(p0));
            vst1q_u32(dst + i + 4, vld1q_u32(p1));
        }
        for (; i + 4 <= n; i += 4) {
            uint32_t c;
            memcpy(&c, cov + i, 4);
            if (!c) {
                continue;
            }
            uint32_t p[4] = {
                lut[c & 255u],
                lut[(c >> 8) & 255u],
                lut[(c >> 16) & 255u],
                lut[c >> 24],
            };
            vst1q_u32(dst + i, vld1q_u32(p));
        }
        for (; i < n; i++) {
            dst[i] = lut[cov[i]];
        }
        return;
    }
#endif
    k->compose_alpha_lut(dst, cov, n, lut);
}

static inline void px_blend_alpha_span(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *cache,
    uint32_t *dst, const uint8_t *cov, int32_t n, uint32_t fg) {
    if (n <= 0) {
        return;
    }
    if (px_uniform(dst, n)) {
        const uint32_t *lut = px_lut_lookup_alpha(cache, fg, dst[0]);
        if (lut) {
            px_compose_alpha_lut_inline(k, dst, cov, n, lut);
            return;
        }
    }
    k->blend_any(dst, cov, n, fg);
}

static inline void px_blend_subpx_span(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *cache,
    uint32_t *dst, const uint8_t *cov, int32_t n, uint32_t fg) {
    if (px_uniform(dst, n)) {
        uint32_t bg = dst[0];
        const wui_tk_subpx_lut *lut = NULL;
        if (cache->subpx_lut && cache->subpx_fg == fg && cache->subpx_bg == bg) {
            lut = cache->subpx_lut;
        } else {
            if (!cache->luts && !cache->luts_failed) {
                cache->luts = px_luts_get();
                if (!cache->luts) {
                    cache->luts_failed = true;
                }
            }
            if (cache->luts) {
                lut = wui_tk_pair_lut_subpx(cache->luts, fg, bg, false);
                if (lut) {
                    cache->subpx_fg = fg;
                    cache->subpx_bg = bg;
                    cache->subpx_lut = lut;
                }
            }
        }
        if (lut) {
            k->compose_subpx_lut(dst, cov, n, lut, bg);
            return;
        }
    }
    k->blend_any_subpx(dst, cov, n, fg);
}

static wui_tk_rect2i compute_instance_bounds_px(
    wui_tk_rect2f local_box, float pad, wui_tk_xform xf, bool xf_trans_only,
    wui_tk_clip_rect clip, float dpr, wui_tk_rect2i target_clip) {
    float x0 = local_box.x - pad;
    float y0 = local_box.y - pad;
    float x1 = local_box.x + local_box.width + pad;
    float y1 = local_box.y + local_box.height + pad;
    float min_x, max_x, min_y, max_y;
    if (xf_trans_only && x0 <= x1 && y0 <= y1) {
        min_x = x0 + xf.dx;
        max_x = x1 + xf.dx;
        min_y = y0 + xf.dy;
        max_y = y1 + xf.dy;
    } else {
        wui_tk_vec2f pts[4] = {
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(x0, y0)),
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(x1, y0)),
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(x1, y1)),
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(x0, y1)),
        };
        min_x = pts[0].x; max_x = pts[0].x;
        min_y = pts[0].y; max_y = pts[0].y;
        for (int i = 1; i < 4; i++) {
            if (pts[i].x < min_x) min_x = pts[i].x;
            if (pts[i].x > max_x) max_x = pts[i].x;
            if (pts[i].y < min_y) min_y = pts[i].y;
            if (pts[i].y > max_y) max_y = pts[i].y;
        }
    }
    if (min_x < clip.min_x) min_x = clip.min_x;
    if (min_y < clip.min_y) min_y = clip.min_y;
    if (max_x > clip.max_x) max_x = clip.max_x;
    if (max_y > clip.max_y) max_y = clip.max_y;
    if (!isfinite(min_x) || !isfinite(max_x) || !isfinite(min_y) || !isfinite(max_y) ||
        !(max_x > min_x && max_y > min_y) || wui_tk_rect2i_is_empty(target_clip)) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    double tx0 = (double)target_clip.x;
    double ty0 = (double)target_clip.y;
    double tx1 = (double)target_clip.x + (double)target_clip.width;
    double ty1 = (double)target_clip.y + (double)target_clip.height;
    double px0 = floor((double)min_x * (double)dpr) - 1.0;
    double py0 = floor((double)min_y * (double)dpr) - 1.0;
    double px1 = ceil((double)max_x * (double)dpr) + 1.0;
    double py1 = ceil((double)max_y * (double)dpr) + 1.0;
    if (!isfinite(px0) || !isfinite(py0) || !isfinite(px1) || !isfinite(py1)) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    if (px0 < tx0) px0 = tx0;
    if (py0 < ty0) py0 = ty0;
    if (px1 > tx1) px1 = tx1;
    if (py1 > ty1) py1 = ty1;
    if (px1 <= px0 || py1 <= py0) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    return wui_tk_rect2i_make(
        (int32_t)px0, (int32_t)py0, (int32_t)(px1 - px0), (int32_t)(py1 - py0));
}

struct px_xform_inv {
    float a;
    float b;
    float c;
    float d;
    float dx;
    float dy;
    float inv_det;
    bool invertible;
};

static inline struct px_xform_inv px_xform_inv_make(wui_tk_xform xf) {
    float a = 1.0f + xf.xx;
    float b = xf.xy;
    float c = xf.yx;
    float d = 1.0f + xf.yy;
    float det = a * d - b * c;
    bool ok = fabsf(det) > 1e-8f;
    return (struct px_xform_inv){
        .a = a,
        .b = b,
        .c = c,
        .d = d,
        .dx = xf.dx,
        .dy = xf.dy,
        .inv_det = ok ? (1.0f / det) : 0.0f,
        .invertible = ok,
    };
}

static inline wui_tk_vec2f px_xform_inv_apply(
    const struct px_xform_inv *inv, float wx, float wy) {
    if (!inv->invertible) {
        return wui_tk_vec2f_make(wx, wy);
    }
    float tx = wx - inv->dx;
    float ty = wy - inv->dy;
    return wui_tk_vec2f_make(
        (inv->d * tx - inv->b * ty) * inv->inv_det,
        (-inv->c * tx + inv->a * ty) * inv->inv_det);
}

static inline void fill_or_blend_const(
    const struct wui_tk_render_kernels *k,
    struct px_text_lut_cache *lut_cache,
    uint32_t *dst,
    int32_t n,
    uint32_t color_opaque,
    uint8_t cov) {
    if (n <= 0 || cov == 0u) {
        return;
    }
    if (cov == 255u) {
        k->fill(dst, n, color_opaque);
        return;
    }
    if (px_uniform(dst, n)) {
        uint32_t bg = dst[0];
        uint32_t blended = (lut_cache->alpha_lut &&
                            lut_cache->alpha_fg == color_opaque &&
                            lut_cache->alpha_bg == bg)
            ? lut_cache->alpha_lut[cov]
            : wui_tk_blend_px(color_opaque, bg, cov);
        k->fill(dst, n, blended);
        return;
    }
    k->blend_rect(dst, n, color_opaque, cov);
}

static inline void safe_span_px(
    float safe0, float safe1, int32_t vis0, int32_t vis1, float dpr,
    int32_t *out0, int32_t *out1) {
    *out0 = vis1;
    *out1 = vis0;
    if (!(safe0 < safe1) || vis0 >= vis1) {
        return;
    }
    float v0 = ((float)vis0 + 0.5f) / dpr;
    float v1 = ((float)(vis1 - 1) + 0.5f) / dpr;
    int32_t p0 = vis1;
    int32_t p1 = vis0;
    if (safe0 <= v0) {
        p0 = vis0;
    } else if (safe0 <= v1) {
        p0 = ceil_i32(safe0 * dpr - 0.5f + 1e-4f);
        if (p0 < vis0) p0 = vis0;
        if (p0 > vis1) p0 = vis1;
    }
    if (safe1 >= v1) {
        p1 = vis1;
    } else if (safe1 >= v0) {
        p1 = floor_i32(safe1 * dpr - 0.5f - 1e-4f) + 1;
        if (p1 < vis0) p1 = vis0;
        if (p1 > vis1) p1 = vis1;
    }
    *out0 = p0;
    *out1 = p1;
}

static inline void eval_1d_rect_cov(
    float d, float eff_dpr, float clip_alpha, float border_px,
    bool has_border, uint8_t fill_alpha, float fill_a_f, float border_a_f,
    uint8_t *out_fc, uint8_t *out_bc) {
    float outer_cov = clampf01(0.5f - d * eff_dpr) * clip_alpha;
    if (outer_cov <= 0.0f) {
        *out_fc = 0u;
        *out_bc = 0u;
        return;
    }
    if (has_border) {
        float stroke_mix = clampf01(0.5f + (d + border_px) * eff_dpr);
        *out_fc = fill_alpha > 0u
            ? quantize_cov_f(fill_a_f * (1.0f - stroke_mix) * outer_cov)
            : 0u;
        *out_bc = quantize_cov_f(border_a_f * stroke_mix * outer_cov);
    } else {
        *out_fc = fill_alpha > 0u ? quantize_cov_f(fill_a_f * outer_cov) : 0u;
        *out_bc = 0u;
    }
}

struct rect_vstrip {
    uint8_t fc[WUI_TK_CPU_CHUNK];
    uint8_t bc[WUI_TK_CPU_CHUNK];
    uint32_t opaque_px[WUI_TK_CPU_CHUNK];
    uint8_t opaque_mask[WUI_TK_CPU_CHUNK];
    int32_t x0;
    int32_t w;
    int32_t f_lo;
    int32_t f_hi;
    int32_t b_lo;
    int32_t b_hi;
    bool ready;
    bool all_binary;
};

static bool build_rect_vstrip(
    struct rect_vstrip *s,
    int32_t x0,
    int32_t x1,
    wui_tk_clip_rect clip,
    float clip_dpr,
    float eff_dpr,
    float dpr,
    float xf_dx,
    float cx,
    float hx,
    float r_top_l,
    float r_bot_l,
    float r_top_r,
    float r_bot_r,
    float border_px,
    bool has_border,
    uint8_t fill_alpha,
    float fill_a_f,
    float border_a_f,
    uint32_t fill_opaque,
    uint32_t border_opaque) {
    int32_t w = x1 - x0;
    s->ready = false;
    if (w <= 0 || w > WUI_TK_CPU_CHUNK) {
        return false;
    }
    s->x0 = x0;
    s->w = w;
    s->f_lo = w;
    s->f_hi = 0;
    s->b_lo = w;
    s->b_hi = 0;
    s->all_binary = true;

    for (int32_t j = 0; j < w; j++) {
        float wx = ((float)(x0 + j) + 0.5f) / dpr;
        if (wx < clip.min_x || wx > clip.max_x) {
            s->fc[j] = 0u;
            s->bc[j] = 0u;
            s->opaque_mask[j] = 0u;
            continue;
        }
        float dx0 = wx - clip.min_x;
        float dx1 = clip.max_x - wx;
        float min_cd_x = dx0 < dx1 ? dx0 : dx1;
        float clip_alpha = clampf01(min_cd_x * clip_dpr + 0.5f);
        if (clip_alpha <= 0.001f) {
            s->fc[j] = 0u;
            s->bc[j] = 0u;
            s->opaque_mask[j] = 0u;
            continue;
        }
        float lx = (wx - xf_dx) - cx;
        float abs_lx_m_hx = fabsf(lx) - hx;
        float r_a = lx < 0.0f ? r_top_l : r_top_r;
        float r_b = lx < 0.0f ? r_bot_l : r_bot_r;
        uint8_t fc = 0u;
        uint8_t bc = 0u;
        eval_1d_rect_cov((abs_lx_m_hx + r_a) - r_a, eff_dpr, clip_alpha, border_px,
                         has_border, fill_alpha, fill_a_f, border_a_f, &fc, &bc);
        if (r_a != r_b) {
            uint8_t fc2 = 0u;
            uint8_t bc2 = 0u;
            eval_1d_rect_cov((abs_lx_m_hx + r_b) - r_b, eff_dpr, clip_alpha, border_px,
                             has_border, fill_alpha, fill_a_f, border_a_f, &fc2, &bc2);
            if (fc != fc2 || bc != bc2) {
                /* Asymmetric top and bottom radii differed by one ULP across a quantization
                 * boundary, so defer this strip to per-row SDF evaluation. */
                return false;
            }
        }
        s->fc[j] = fc;
        s->bc[j] = bc;
        if (fc != 0u) {
            if (j < s->f_lo) s->f_lo = j;
            s->f_hi = j + 1;
        }
        if (bc != 0u) {
            if (j < s->b_lo) s->b_lo = j;
            s->b_hi = j + 1;
        }
        if ((fc != 0u && fc != 255u) || (bc != 0u && bc != 255u)) {
            s->all_binary = false;
        } else if (bc == 255u) {
            s->opaque_px[j] = border_opaque;
            s->opaque_mask[j] = 1u;
        } else if (fc == 255u) {
            s->opaque_px[j] = fill_opaque;
            s->opaque_mask[j] = 1u;
        } else {
            s->opaque_mask[j] = 0u;
        }
    }
    s->ready = true;
    return true;
}

static inline void apply_rect_vstrip(
    const struct wui_tk_render_kernels *k,
    struct px_text_lut_cache *lut_cache,
    uint32_t *row,
    const struct rect_vstrip *s,
    uint32_t fill_opaque,
    uint32_t border_opaque) {
    if (s->all_binary) {
        if (s->f_lo >= s->f_hi && s->b_lo >= s->b_hi) {
            return;
        }
        int32_t lo = s->f_lo < s->b_lo ? s->f_lo : s->b_lo;
        int32_t hi = s->f_hi > s->b_hi ? s->f_hi : s->b_hi;
        uint32_t *dst = row + s->x0;
        for (int32_t j = lo; j < hi; j++) {
            if (s->opaque_mask[j]) {
                dst[j] = s->opaque_px[j];
            }
        }
        return;
    }
    if (s->f_lo < s->f_hi) {
        px_blend_alpha_span(k, lut_cache, row + s->x0 + s->f_lo,
                            s->fc + s->f_lo, s->f_hi - s->f_lo, fill_opaque);
    }
    if (s->b_lo < s->b_hi) {
        px_blend_alpha_span(k, lut_cache, row + s->x0 + s->b_lo,
                            s->bc + s->b_lo, s->b_hi - s->b_lo, border_opaque);
    }
}

static void paint_cpu_solid_rect_sdf_span(
    const struct wui_tk_render_kernels *k,
    struct px_text_lut_cache *lut_cache,
    uint32_t *row,
    int32_t span_x0,
    int32_t span_x1,
    float wy,
    float min_cd_y,
    wui_tk_clip_rect clip,
    float clip_dpr,
    float clip_margin,
    float eff_dpr,
    float dpr,
    float xf_dx,
    float xf_dy,
    float cx,
    float cy,
    float hx,
    float hy,
    uint8_t corner_mask,
    float radius_px,
    float border_px,
    bool has_border,
    uint8_t fill_alpha,
    float fill_a_f,
    float border_a_f,
    uint32_t fill_opaque,
    uint32_t border_opaque) {
    if (span_x0 >= span_x1) {
        return;
    }
    uint8_t cov_buf[WUI_TK_CPU_CHUNK];
    uint8_t border_cov_buf[WUI_TK_CPU_CHUNK];
    float ly = (wy - xf_dy) - cy;
    float wx_first = ((float)span_x0 + 0.5f) / dpr;
    float wx_last = ((float)(span_x1 - 1) + 0.5f) / dpr;
    bool span_unclipped = (min_cd_y >= clip_margin &&
                           wx_first >= clip.min_x + clip_margin &&
                           wx_last <= clip.max_x - clip_margin);

    for (int32_t px0 = span_x0; px0 < span_x1; px0 += WUI_TK_CPU_CHUNK) {
        int32_t n = span_x1 - px0;
        if (n > WUI_TK_CPU_CHUNK) {
            n = WUI_TK_CPU_CHUNK;
        }
        int32_t f_lo = n;
        int32_t f_hi = 0;
        int32_t b_lo = n;
        int32_t b_hi = 0;

        if (span_unclipped) {
            for (int32_t j = 0; j < n; j++) {
                float wx = ((float)(px0 + j) + 0.5f) / dpr;
                float lx = (wx - xf_dx) - cx;
                float d = sd_rounded_box(lx, ly, hx, hy, corner_mask, radius_px);
                float outer_cov = clampf01(0.5f - d * eff_dpr);
                if (outer_cov <= 0.0f) {
                    cov_buf[j] = 0u;
                    border_cov_buf[j] = 0u;
                    continue;
                }
                if (has_border) {
                    float stroke_mix = clampf01(0.5f + (d + border_px) * eff_dpr);
                    uint8_t fc = fill_alpha > 0u
                        ? quantize_cov_f(fill_a_f * (1.0f - stroke_mix) * outer_cov)
                        : 0u;
                    uint8_t bc = quantize_cov_f(border_a_f * stroke_mix * outer_cov);
                    cov_buf[j] = fc;
                    border_cov_buf[j] = bc;
                    if (fc > 0u) {
                        if (j < f_lo) f_lo = j;
                        f_hi = j + 1;
                    }
                    if (bc > 0u) {
                        if (j < b_lo) b_lo = j;
                        b_hi = j + 1;
                    }
                } else {
                    uint8_t fc = fill_alpha > 0u ? quantize_cov_f(fill_a_f * outer_cov) : 0u;
                    cov_buf[j] = fc;
                    if (fc > 0u) {
                        if (j < f_lo) f_lo = j;
                        f_hi = j + 1;
                    }
                }
            }
        } else {
            for (int32_t j = 0; j < n; j++) {
                float wx = ((float)(px0 + j) + 0.5f) / dpr;
                cov_buf[j] = 0u;
                border_cov_buf[j] = 0u;

                if (wx < clip.min_x || wx > clip.max_x) {
                    continue;
                }
                float dx0 = wx - clip.min_x;
                float dx1 = clip.max_x - wx;
                float min_cd = dx0 < dx1 ? dx0 : dx1;
                if (min_cd_y < min_cd) min_cd = min_cd_y;
                float clip_alpha = clampf01(min_cd * clip_dpr + 0.5f);
                if (clip_alpha <= 0.001f) {
                    continue;
                }

                float lx = (wx - xf_dx) - cx;
                float d = sd_rounded_box(lx, ly, hx, hy, corner_mask, radius_px);
                float outer_cov = clampf01(0.5f - d * eff_dpr) * clip_alpha;
                if (outer_cov <= 0.0f) {
                    continue;
                }
                if (has_border) {
                    float stroke_mix = clampf01(0.5f + (d + border_px) * eff_dpr);
                    uint8_t fc = fill_alpha > 0u
                        ? quantize_cov_f(fill_a_f * (1.0f - stroke_mix) * outer_cov)
                        : 0u;
                    uint8_t bc = quantize_cov_f(border_a_f * stroke_mix * outer_cov);
                    cov_buf[j] = fc;
                    border_cov_buf[j] = bc;
                    if (fc > 0u) {
                        if (j < f_lo) f_lo = j;
                        f_hi = j + 1;
                    }
                    if (bc > 0u) {
                        if (j < b_lo) b_lo = j;
                        b_hi = j + 1;
                    }
                } else {
                    uint8_t fc = fill_alpha > 0u ? quantize_cov_f(fill_a_f * outer_cov) : 0u;
                    cov_buf[j] = fc;
                    if (fc > 0u) {
                        if (j < f_lo) f_lo = j;
                        f_hi = j + 1;
                    }
                }
            }
        }

        if (f_lo < f_hi) {
            int32_t fn = f_hi - f_lo;
            if (fn <= 16) {
                k->blend_any(row + px0 + f_lo, cov_buf + f_lo, fn, fill_opaque);
            } else {
                px_blend_alpha_span(k, lut_cache, row + px0 + f_lo,
                                    cov_buf + f_lo, fn, fill_opaque);
            }
        }
        if (b_lo < b_hi) {
            int32_t bn = b_hi - b_lo;
            if (bn <= 16) {
                k->blend_any(row + px0 + b_lo, border_cov_buf + b_lo, bn, border_opaque);
            } else {
                px_blend_alpha_span(k, lut_cache, row + px0 + b_lo,
                                    border_cov_buf + b_lo, bn, border_opaque);
            }
        }
    }
}

static void paint_cpu_solid_rect_cap_row(
    const struct wui_tk_render_kernels *k,
    struct px_text_lut_cache *lut_cache,
    uint32_t *row,
    int32_t vis_x,
    int32_t x_end,
    int32_t sx0,
    int32_t sx1,
    float wy,
    float ly,
    float min_cd_y,
    float clip_alpha_y,
    wui_tk_clip_rect clip,
    float clip_dpr,
    float clip_margin,
    float eff_dpr,
    float dpr,
    float xf_dx,
    float xf_dy,
    float cx,
    float cy,
    float hx,
    float hy,
    uint8_t corner_mask,
    float radius_px,
    float r_l,
    float r_r,
    float border_px,
    bool has_border,
    uint8_t fill_alpha,
    float fill_a_f,
    float border_a_f,
    uint32_t fill_opaque,
    uint32_t border_opaque) {
    if (sx0 >= sx1) {
        paint_cpu_solid_rect_sdf_span(
            k, lut_cache, row, vis_x, x_end, wy, min_cd_y, clip, clip_dpr, clip_margin,
            eff_dpr, dpr, xf_dx, xf_dy, cx, cy, hx, hy, corner_mask, radius_px, border_px,
            has_border, fill_alpha, fill_a_f, border_a_f, fill_opaque, border_opaque);
        return;
    }

    if (vis_x < sx0) {
        paint_cpu_solid_rect_sdf_span(
            k, lut_cache, row, vis_x, sx0, wy, min_cd_y, clip, clip_dpr, clip_margin,
            eff_dpr, dpr, xf_dx, xf_dy, cx, cy, hx, hy, corner_mask, radius_px, border_px,
            has_border, fill_alpha, fill_a_f, border_a_f, fill_opaque, border_opaque);
    }

    float abs_ly_m_hy = fabsf(ly) - hy;
    uint8_t fc_l = 0u;
    uint8_t bc_l = 0u;
    eval_1d_rect_cov((abs_ly_m_hy + r_l) - r_l, eff_dpr, clip_alpha_y, border_px,
                     has_border, fill_alpha, fill_a_f, border_a_f, &fc_l, &bc_l);
    bool split_center = false;
    uint8_t fc_r = fc_l;
    uint8_t bc_r = bc_l;
    if (r_l != r_r) {
        eval_1d_rect_cov((abs_ly_m_hy + r_r) - r_r, eff_dpr, clip_alpha_y, border_px,
                         has_border, fill_alpha, fill_a_f, border_a_f, &fc_r, &bc_r);
        split_center = (fc_l != fc_r || bc_l != bc_r);
    }
    if (!split_center) {
        if (fc_l > 0u) {
            fill_or_blend_const(k, lut_cache, row + sx0, sx1 - sx0, fill_opaque, fc_l);
        }
        if (bc_l > 0u) {
            fill_or_blend_const(k, lut_cache, row + sx0, sx1 - sx0, border_opaque, bc_l);
        }
    } else {
        int32_t split = sx0;
        while (split < sx1 && (((float)split + 0.5f) / dpr - xf_dx) - cx < 0.0f) {
            split++;
        }
        if (sx0 < split) {
            if (fc_l > 0u) {
                fill_or_blend_const(k, lut_cache, row + sx0, split - sx0, fill_opaque, fc_l);
            }
            if (bc_l > 0u) {
                fill_or_blend_const(k, lut_cache, row + sx0, split - sx0, border_opaque, bc_l);
            }
        }
        if (split < sx1) {
            if (fc_r > 0u) {
                fill_or_blend_const(k, lut_cache, row + split, sx1 - split, fill_opaque, fc_r);
            }
            if (bc_r > 0u) {
                fill_or_blend_const(k, lut_cache, row + split, sx1 - split, border_opaque, bc_r);
            }
        }
    }

    if (sx1 < x_end) {
        paint_cpu_solid_rect_sdf_span(
            k, lut_cache, row, sx1, x_end, wy, min_cd_y, clip, clip_dpr, clip_margin,
            eff_dpr, dpr, xf_dx, xf_dy, cx, cy, hx, hy, corner_mask, radius_px, border_px,
            has_border, fill_alpha, fill_a_f, border_a_f, fill_opaque, border_opaque);
    }
}

static bool paint_cpu_glyph_fast(
    const struct wui_tk_render_kernels *k,
    struct px_text_lut_cache *lut_cache,
    const wui_tk_glyph_atlas_view *atlas,
    uint32_t *px,
    int32_t stride_px,
    wui_tk_rect2i target_clip,
    float dpr,
    float clip_dpr,
    const wui_tk_instance *inst,
    uint8_t corner_mask,
    wui_tk_xform xf,
    wui_tk_clip_rect clip,
    wui_tk_color fill,
    float box_x,
    float box_y,
    float box_w,
    float box_h,
    float hx,
    float hy,
    float cx,
    float cy) {
    if (atlas->width > 65536u || atlas->height > 65536u) {
        return false;
    }
    float gx0 = box_x + xf.dx;
    float gx1 = box_x + box_w + xf.dx;
    float gy0 = box_y + xf.dy;
    float gy1 = box_y + box_h + xf.dy;

    float min_x = gx0 > clip.min_x ? gx0 : clip.min_x;
    float max_x = gx1 < clip.max_x ? gx1 : clip.max_x;
    float min_y = gy0 > clip.min_y ? gy0 : clip.min_y;
    float max_y = gy1 < clip.max_y ? gy1 : clip.max_y;
    if (!(max_x > min_x && max_y > min_y)) {
        return true;
    }

    int32_t tc_x1 = target_clip.x + target_clip.width;
    int32_t tc_y1 = target_clip.y + target_clip.height;
    float sx0 = min_x * dpr;
    float sx1 = max_x * dpr;
    float sy0 = min_y * dpr;
    float sy1 = max_y * dpr;
    int32_t px_x0 = (sx0 <= (float)target_clip.x) ? target_clip.x
        : (sx0 >= (float)tc_x1 ? tc_x1 : floor_i32(sx0));
    int32_t px_x1 = (sx1 >= (float)tc_x1) ? tc_x1
        : (sx1 <= (float)target_clip.x ? target_clip.x : ceil_i32(sx1));
    int32_t px_y0 = (sy0 <= (float)target_clip.y) ? target_clip.y
        : (sy0 >= (float)tc_y1 ? tc_y1 : floor_i32(sy0));
    int32_t px_y1 = (sy1 >= (float)tc_y1) ? tc_y1
        : (sy1 <= (float)target_clip.y ? target_clip.y : ceil_i32(sy1));

    while (px_x0 < px_x1) {
        float wx = ((float)px_x0 + 0.5f) / dpr;
        float lx = (wx - xf.dx) - cx;
        if (wx >= clip.min_x && wx <= clip.max_x && lx >= -hx && lx <= hx) {
            break;
        }
        px_x0++;
    }
    while (px_x1 > px_x0) {
        float wx = ((float)(px_x1 - 1) + 0.5f) / dpr;
        float lx = (wx - xf.dx) - cx;
        if (wx >= clip.min_x && wx <= clip.max_x && lx >= -hx && lx <= hx) {
            break;
        }
        px_x1--;
    }
    while (px_y0 < px_y1) {
        float wy = ((float)px_y0 + 0.5f) / dpr;
        float ly = (wy - xf.dy) - cy;
        if (wy >= clip.min_y && wy <= clip.max_y && ly >= -hy && ly <= hy) {
            break;
        }
        px_y0++;
    }
    while (px_y1 > px_y0) {
        float wy = ((float)(px_y1 - 1) + 0.5f) / dpr;
        float ly = (wy - xf.dy) - cy;
        if (wy >= clip.min_y && wy <= clip.max_y && ly >= -hy && ly <= hy) {
            break;
        }
        px_y1--;
    }

    int32_t span_w = px_x1 - px_x0;
    int32_t span_h = px_y1 - px_y0;
    if (span_w <= 0 || span_h <= 0) {
        return true;
    }

    float wx0 = ((float)px_x0 + 0.5f) / dpr;
    float wx1 = ((float)(px_x1 - 1) + 0.5f) / dpr;
    float wy0 = ((float)px_y0 + 0.5f) / dpr;
    float wy1 = ((float)(px_y1 - 1) + 0.5f) / dpr;

    float min_cd = wx0 - clip.min_x;
    float cd = clip.max_x - wx1;
    if (cd < min_cd) min_cd = cd;
    cd = wy0 - clip.min_y;
    if (cd < min_cd) min_cd = cd;
    cd = clip.max_y - wy1;
    if (cd < min_cd) min_cd = cd;
    if (min_cd * clip_dpr + 0.5f < 1.0f) {
        return false;
    }

    float uv_min_x = wui_tk_from_unorm16(inst->uv_min_x);
    float uv_min_y = wui_tk_from_unorm16(inst->uv_min_y);
    float uv_max_x = wui_tk_from_unorm16(inst->uv_max_x);
    float uv_max_y = wui_tk_from_unorm16(inst->uv_max_y);
    float atlas_wf = (float)atlas->width;
    float atlas_hf = (float)atlas->height;

    /* Guard band around integer texel edges absorbs IEEE 754 rounding so 1:1 stepping
     * matches per-pixel floor_i32(u * width) bit-for-bit across atlases up to 4096 px. */
    const float eps = 2e-3f;
    float nx0 = (((wx0 - xf.dx) - cx) + hx) / box_w;
    float u0 = (uv_min_x + (uv_max_x - uv_min_x) * nx0) * atlas_wf;
    if (!(u0 >= 0.0f && u0 < atlas_wf)) {
        return false;
    }
    int32_t ax0 = floor_i32(u0);
    if (ax0 < 0 || ax0 + span_w > (int32_t)atlas->width) {
        return false;
    }
    if (span_w > 1) {
        float fx0 = u0 - (float)ax0;
        float nx1 = (((wx1 - xf.dx) - cx) + hx) / box_w;
        float u1 = (uv_min_x + (uv_max_x - uv_min_x) * nx1) * atlas_wf;
        float fx1 = u1 - (float)(ax0 + (span_w - 1));
        if (!(fx0 > eps && fx0 < 1.0f - eps && fx1 > eps && fx1 < 1.0f - eps)) {
            return false;
        }
    }

    float ny0 = (((wy0 - xf.dy) - cy) + hy) / box_h;
    float v0 = (uv_min_y + (uv_max_y - uv_min_y) * ny0) * atlas_hf;
    if (!(v0 >= 0.0f && v0 < atlas_hf)) {
        return false;
    }
    int32_t ay0 = floor_i32(v0);
    if (ay0 < 0 || ay0 + span_h > (int32_t)atlas->height) {
        return false;
    }
    if (span_h > 1) {
        float fy0 = v0 - (float)ay0;
        float ny1 = (((wy1 - xf.dy) - cy) + hy) / box_h;
        float v1 = (uv_min_y + (uv_max_y - uv_min_y) * ny1) * atlas_hf;
        float fy1 = v1 - (float)(ay0 + (span_h - 1));
        if (!(fy0 > eps && fy0 < 1.0f - eps && fy1 > eps && fy1 < 1.0f - eps)) {
            return false;
        }
    }

    uint32_t fill_opaque = color_to_argb32(fill) | 0xFF000000u;
    uint8_t cov_buf[WUI_TK_CPU_CHUNK];

    bool use_rgba8 = (corner_mask == 1u || corner_mask == 2u) &&
                     atlas->rgba8_pixels.data && atlas->rgba8_pixels.len > 0u;
    const uint8_t *rgba_base = NULL;
    size_t rgba_stride = 0u;

    if (use_rgba8) {
        size_t row_bytes = (size_t)atlas->width * 4u;
        size_t stride = atlas->rgba8_stride_bytes >= row_bytes
            ? (size_t)atlas->rgba8_stride_bytes
            : row_bytes;
        size_t last_end = (size_t)(ay0 + span_h - 1) * stride + (size_t)(ax0 + span_w) * 4u;
        if (last_end > atlas->rgba8_pixels.len) {
            return false;
        }
        const uint8_t *base = atlas->rgba8_pixels.data +
            (size_t)ay0 * stride + (size_t)ax0 * 4u;

        if (corner_mask == 2u) {
            const uint32_t *lut = (lut_cache->alpha_lut && lut_cache->alpha_fg == fill_opaque)
                ? lut_cache->alpha_lut
                : NULL;
            uint32_t lut_bg = lut ? lut_cache->alpha_bg : 0u;
            for (int32_t ry = 0; ry < span_h; ry++) {
                uint32_t *dst = px + (size_t)(px_y0 + ry) * (size_t)stride_px + px_x0;
                const uint8_t *src = base + (size_t)ry * stride;
                if (!lut || (dst[0] != lut_bg && dst[span_w - 1] != lut_bg)) {
                    if (px_uniform(dst, span_w)) {
                        const uint32_t *nlut = px_lut_lookup_alpha(lut_cache, fill_opaque, dst[0]);
                        if (nlut) {
                            lut = nlut;
                            lut_bg = dst[0];
                        }
                    }
                }
                if (lut) {
                    const uint8_t *p = src;
                    if (fill.a == 255u) {
                        for (int32_t j = 0; j < span_w; j++, p += 4) {
                            unsigned r = p[0], g = p[1], b = p[2];
                            if ((r | g | b) == 0u) {
                                continue;
                            }
                            unsigned gcov = (r * 77u + g * 150u + b * 29u) >> 8;
                            if (gcov != 0u) {
                                uint32_t d = dst[j];
                                if (d == lut_bg) {
                                    dst[j] = lut[gcov];
                                } else if (gcov == 255u) {
                                    dst[j] = fill_opaque;
                                } else {
                                    dst[j] = wui_tk_blend_px(fill_opaque, d, (uint8_t)gcov);
                                }
                            }
                        }
                    } else {
                        unsigned fa = fill.a;
                        for (int32_t j = 0; j < span_w; j++, p += 4) {
                            unsigned r = p[0], g = p[1], b = p[2];
                            if ((r | g | b) == 0u) {
                                continue;
                            }
                            unsigned gcov = (r * 77u + g * 150u + b * 29u) >> 8;
                            unsigned c = (fa * gcov + 127u) / 255u;
                            if (c != 0u) {
                                uint32_t d = dst[j];
                                if (d == lut_bg) {
                                    dst[j] = lut[c];
                                } else if (c == 255u) {
                                    dst[j] = fill_opaque;
                                } else {
                                    dst[j] = wui_tk_blend_px(fill_opaque, d, (uint8_t)c);
                                }
                            }
                        }
                    }
                    continue;
                }
                for (int32_t s = 0; s < span_w; s += WUI_TK_CPU_CHUNK) {
                    int32_t n = span_w - s;
                    if (n > WUI_TK_CPU_CHUNK) {
                        n = WUI_TK_CPU_CHUNK;
                    }
                    int32_t lo = n;
                    int32_t hi = 0;
                    const uint8_t *p = src + (size_t)s * 4u;
                    if (fill.a == 255u) {
                        for (int32_t j = 0; j < n; j++, p += 4) {
                            uint8_t c = (uint8_t)(((unsigned)p[0] * 77u +
                                                   (unsigned)p[1] * 150u +
                                                   (unsigned)p[2] * 29u) >> 8);
                            cov_buf[j] = c;
                            if (c != 0u) {
                                if (j < lo) lo = j;
                                hi = j + 1;
                            }
                        }
                    } else {
                        unsigned fa = fill.a;
                        for (int32_t j = 0; j < n; j++, p += 4) {
                            unsigned gcov = ((unsigned)p[0] * 77u +
                                             (unsigned)p[1] * 150u +
                                             (unsigned)p[2] * 29u) >> 8;
                            uint8_t c = (uint8_t)((fa * gcov + 127u) / 255u);
                            cov_buf[j] = c;
                            if (c != 0u) {
                                if (j < lo) lo = j;
                                hi = j + 1;
                            }
                        }
                    }
                    if (lo < hi) {
                        k->blend_any(dst + s + lo, cov_buf + lo, hi - lo, fill_opaque);
                    }
                }
            }
            return true;
        }

        rgba_base = base;
        rgba_stride = stride;
    } else {
        if (!atlas->pixels.data || atlas->pixels.len == 0u) {
            return true;
        }
        uint32_t bpp = atlas->format == WUI_TK_GLYPH_ATLAS_R8 ? 1u : 4u;
        size_t row_bytes = (size_t)atlas->width * (size_t)bpp;
        size_t stride = atlas->stride_bytes >= row_bytes
            ? (size_t)atlas->stride_bytes
            : row_bytes;
        size_t last_end = (size_t)(ay0 + span_h - 1) * stride +
            (size_t)(ax0 + span_w) * (size_t)bpp;
        if (last_end > atlas->pixels.len) {
            return false;
        }
        const uint8_t *base = atlas->pixels.data +
            (size_t)ay0 * stride + (size_t)ax0 * (size_t)bpp;

        if (bpp == 1u) {
            const uint32_t *lut = (lut_cache->alpha_lut && lut_cache->alpha_fg == fill_opaque)
                ? lut_cache->alpha_lut
                : NULL;
            uint32_t lut_bg = lut ? lut_cache->alpha_bg : 0u;
            for (int32_t ry = 0; ry < span_h; ry++) {
                uint32_t *dst = px + (size_t)(px_y0 + ry) * (size_t)stride_px + px_x0;
                const uint8_t *src = base + (size_t)ry * stride;
                if (fill.a == 255u) {
                    px_blend_alpha_span(k, lut_cache, dst, src, span_w, fill_opaque);
                    continue;
                }
                if (!lut || (dst[0] != lut_bg && dst[span_w - 1] != lut_bg)) {
                    if (px_uniform(dst, span_w)) {
                        const uint32_t *nlut = px_lut_lookup_alpha(lut_cache, fill_opaque, dst[0]);
                        if (nlut) {
                            lut = nlut;
                            lut_bg = dst[0];
                        }
                    }
                }
                if (lut) {
                    unsigned fa = fill.a;
                    for (int32_t j = 0; j < span_w; j++) {
                        unsigned gcov = src[j];
                        if (gcov != 0u) {
                            unsigned c = (fa * gcov + 127u) / 255u;
                            if (c != 0u) {
                                uint32_t d = dst[j];
                                if (d == lut_bg) {
                                    dst[j] = lut[c];
                                } else if (c == 255u) {
                                    dst[j] = fill_opaque;
                                } else {
                                    dst[j] = wui_tk_blend_px(fill_opaque, d, (uint8_t)c);
                                }
                            }
                        }
                    }
                    continue;
                }
                for (int32_t s = 0; s < span_w; s += WUI_TK_CPU_CHUNK) {
                    int32_t n = span_w - s;
                    if (n > WUI_TK_CPU_CHUNK) {
                        n = WUI_TK_CPU_CHUNK;
                    }
                    int32_t lo = n;
                    int32_t hi = 0;
                    unsigned fa = fill.a;
                    for (int32_t j = 0; j < n; j++) {
                        uint8_t c = (uint8_t)((fa * (unsigned)src[s + j] + 127u) / 255u);
                        cov_buf[j] = c;
                        if (c != 0u) {
                            if (j < lo) lo = j;
                            hi = j + 1;
                        }
                    }
                    if (lo < hi) {
                        k->blend_any(dst + s + lo, cov_buf + lo, hi - lo, fill_opaque);
                    }
                }
            }
            return true;
        }

        rgba_base = base;
        rgba_stride = stride;
    }

    const uint32_t *lut = (lut_cache->alpha_lut && lut_cache->alpha_fg == fill_opaque)
        ? lut_cache->alpha_lut
        : NULL;
    uint32_t lut_bg = lut ? lut_cache->alpha_bg : 0u;
    for (int32_t ry = 0; ry < span_h; ry++) {
        uint32_t *dst = px + (size_t)(px_y0 + ry) * (size_t)stride_px + px_x0;
        const uint8_t *src = rgba_base + (size_t)ry * rgba_stride;
        if (!lut || (dst[0] != lut_bg && dst[span_w - 1] != lut_bg)) {
            if (px_uniform(dst, span_w)) {
                const uint32_t *nlut = px_lut_lookup_alpha(lut_cache, fill_opaque, dst[0]);
                if (nlut) {
                    lut = nlut;
                    lut_bg = dst[0];
                }
            }
        }
        if (lut) {
            const uint8_t *p = src + 3;
            if (fill.a == 255u) {
                for (int32_t j = 0; j < span_w; j++, p += 4) {
                    unsigned gcov = *p;
                    if (gcov != 0u) {
                        uint32_t d = dst[j];
                        if (d == lut_bg) {
                            dst[j] = lut[gcov];
                        } else if (gcov == 255u) {
                            dst[j] = fill_opaque;
                        } else {
                            dst[j] = wui_tk_blend_px(fill_opaque, d, (uint8_t)gcov);
                        }
                    }
                }
            } else {
                unsigned fa = fill.a;
                for (int32_t j = 0; j < span_w; j++, p += 4) {
                    unsigned gcov = *p;
                    if (gcov != 0u) {
                        unsigned c = (fa * gcov + 127u) / 255u;
                        if (c != 0u) {
                            uint32_t d = dst[j];
                            if (d == lut_bg) {
                                dst[j] = lut[c];
                            } else if (c == 255u) {
                                dst[j] = fill_opaque;
                            } else {
                                dst[j] = wui_tk_blend_px(fill_opaque, d, (uint8_t)c);
                            }
                        }
                    }
                }
            }
            continue;
        }
        for (int32_t s = 0; s < span_w; s += WUI_TK_CPU_CHUNK) {
            int32_t n = span_w - s;
            if (n > WUI_TK_CPU_CHUNK) {
                n = WUI_TK_CPU_CHUNK;
            }
            int32_t lo = n;
            int32_t hi = 0;
            const uint8_t *p = src + (size_t)s * 4u + 3u;
            if (fill.a == 255u) {
                for (int32_t j = 0; j < n; j++, p += 4) {
                    uint8_t c = *p;
                    cov_buf[j] = c;
                    if (c != 0u) {
                        if (j < lo) lo = j;
                        hi = j + 1;
                    }
                }
            } else {
                unsigned fa = fill.a;
                for (int32_t j = 0; j < n; j++, p += 4) {
                    uint8_t c = (uint8_t)((fa * (unsigned)(*p) + 127u) / 255u);
                    cov_buf[j] = c;
                    if (c != 0u) {
                        if (j < lo) lo = j;
                        hi = j + 1;
                    }
                }
            }
            if (lo < hi) {
                k->blend_any(dst + s + lo, cov_buf + lo, hi - lo, fill_opaque);
            }
        }
    }
    return true;
}

/* Samples straight-alpha RGBA8 pixels with bilinear filtering and clamp-to-edge addressing,
 * matching the GPU scene sampler, and writes channels scaled to [0, 1] into out. */
static void sample_image_bilinear(const wui_tk_cpu_image *img, float u, float v, float out[4]) {
    if (!img || !img->rgba || img->width == 0u || img->height == 0u ||
        img->width > (uint32_t)INT32_MAX || img->height > (uint32_t)INT32_MAX) {
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        return;
    }
    int32_t max_x = (int32_t)img->width - 1;
    int32_t max_y = (int32_t)img->height - 1;
    double x = isfinite(u) ? (double)u * (double)img->width - 0.5 : 0.0;
    double y = isfinite(v) ? (double)v * (double)img->height - 0.5 : 0.0;
    if (x < 0.0) x = 0.0;
    if (x > (double)max_x) x = (double)max_x;
    if (y < 0.0) y = 0.0;
    if (y > (double)max_y) y = (double)max_y;
    double fx = floor(x);
    double fy = floor(y);
    float tx = (float)(x - fx);
    float ty = (float)(y - fy);
    int32_t x0 = (int32_t)fx;
    int32_t y0 = (int32_t)fy;
    int32_t x1 = x0 < max_x ? x0 + 1 : max_x;
    int32_t y1 = y0 < max_y ? y0 + 1 : max_y;
    const uint8_t *r0 = img->rgba + (size_t)y0 * img->stride_bytes;
    const uint8_t *r1 = img->rgba + (size_t)y1 * img->stride_bytes;
    size_t bx0 = (size_t)x0 * 4u;
    size_t bx1 = (size_t)x1 * 4u;
    for (int c = 0; c < 4; c++) {
        float top = (float)r0[bx0 + (size_t)c] +
                    ((float)r0[bx1 + (size_t)c] - (float)r0[bx0 + (size_t)c]) * tx;
        float bot = (float)r1[bx0 + (size_t)c] +
                    ((float)r1[bx1 + (size_t)c] - (float)r1[bx0 + (size_t)c]) * tx;
        out[c] = (top + (bot - top) * ty) * (1.0f / 255.0f);
    }
}

/* Writes the channels of the texel that contains (u, v), scaled to [0, 1], into out. */
static void sample_image_nearest(const wui_tk_cpu_image *img, float u, float v, float out[4]) {
    if (!img || !img->rgba || img->width == 0u || img->height == 0u ||
        img->width > (uint32_t)INT32_MAX || img->height > (uint32_t)INT32_MAX) {
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        return;
    }
    int32_t max_x = (int32_t)img->width - 1;
    int32_t max_y = (int32_t)img->height - 1;
    double xd = isfinite(u) ? floor((double)u * (double)img->width) : 0.0;
    double yd = isfinite(v) ? floor((double)v * (double)img->height) : 0.0;
    if (xd < 0.0) xd = 0.0;
    if (xd > (double)max_x) xd = (double)max_x;
    if (yd < 0.0) yd = 0.0;
    if (yd > (double)max_y) yd = (double)max_y;
    int32_t x = (int32_t)xd;
    int32_t y = (int32_t)yd;
    const uint8_t *p = img->rgba + (size_t)y * img->stride_bytes + (size_t)x * 4u;
    for (int c = 0; c < 4; c++) {
        out[c] = (float)p[c] * (1.0f / 255.0f);
    }
}

static void paint_cpu_image_instance(
    uint32_t *px,
    int32_t stride_px,
    wui_tk_rect2i vis,
    wui_tk_clip_rect clip,
    float dpr,
    float clip_dpr,
    float eff_dpr,
    const struct px_xform_inv *xf_inv,
    float cx,
    float cy,
    float hx,
    float hy,
    uint8_t corner_mask,
    float radius_px,
    const wui_tk_instance *inst,
    wui_tk_color tint,
    const wui_tk_cpu_image *img,
    bool nearest) {
    float uv_min_x = wui_tk_from_unorm16(inst->uv_min_x);
    float uv_min_y = wui_tk_from_unorm16(inst->uv_min_y);
    float uv_max_x = wui_tk_from_unorm16(inst->uv_max_x);
    float uv_max_y = wui_tk_from_unorm16(inst->uv_max_y);
    float box_w = hx * 2.0f;
    float box_h = hy * 2.0f;
    float tint_r = (float)tint.r / 255.0f;
    float tint_g = (float)tint.g / 255.0f;
    float tint_b = (float)tint.b / 255.0f;
    float tint_a = (float)tint.a / 255.0f;
    for (int32_t py = vis.y; py < vis.y + vis.height; py++) {
        float wy = ((float)py + 0.5f) / dpr;
        if (wy < clip.min_y || wy > clip.max_y) {
            continue;
        }
        float min_cd_y = fminf(wy - clip.min_y, clip.max_y - wy);
        uint32_t *row = px + (size_t)py * (size_t)stride_px;
        for (int32_t pxx = vis.x; pxx < vis.x + vis.width; pxx++) {
            float wx = ((float)pxx + 0.5f) / dpr;
            if (wx < clip.min_x || wx > clip.max_x) {
                continue;
            }
            float min_cd = fminf(fminf(wx - clip.min_x, clip.max_x - wx), min_cd_y);
            float clip_alpha = clampf01(min_cd * clip_dpr + 0.5f);
            if (clip_alpha <= 0.001f) {
                continue;
            }
            wui_tk_vec2f pre = px_xform_inv_apply(xf_inv, wx, wy);
            float lx = pre.x - cx;
            float ly = pre.y - cy;
            float d = sd_rounded_box(lx, ly, hx, hy, corner_mask, radius_px);
            float cov = clampf01(0.5f - d * eff_dpr) * clip_alpha;
            if (cov <= 0.0f) {
                continue;
            }
            float nx = box_w > 1e-5f ? (lx + hx) / box_w : 0.0f;
            float ny = box_h > 1e-5f ? (ly + hy) / box_h : 0.0f;
            float u = uv_min_x + (uv_max_x - uv_min_x) * nx;
            float v = uv_min_y + (uv_max_y - uv_min_y) * ny;
            float texel[4];
            if (nearest) {
                sample_image_nearest(img, u, v, texel);
            } else {
                sample_image_bilinear(img, u, v, texel);
            }
            uint8_t a = quantize_cov_f(texel[3] * tint_a * cov);
            if (!a) {
                continue;
            }
            uint32_t fg = 0xFF000000u |
                          ((uint32_t)lroundf(clampf01(texel[0] * tint_r) * 255.0f) << 16) |
                          ((uint32_t)lroundf(clampf01(texel[1] * tint_g) * 255.0f) << 8) |
                          (uint32_t)lroundf(clampf01(texel[2] * tint_b) * 255.0f);
            row[pxx] = wui_tk_blend_px(fg, row[pxx], a);
        }
    }
}

static void paint_cpu_instance(
    const struct wui_tk_render_kernels *k,
    struct px_text_lut_cache *lut_cache,
    const wui_tk_scene *scene,
    const wui_tk_glyph_atlas_view *atlas,
    const wui_tk_cpu_image_source *images,
    uint32_t *px,
    int32_t stride_px,
    wui_tk_rect2i target_clip,
    float dpr,
    uint32_t frame_time_ms,
    const wui_tk_instance *inst) {
    uint8_t kind = (uint8_t)wui_tk_unpack_primitive_kind(inst->kind_and_corners);
    uint8_t corner_mask = wui_tk_unpack_corner_mask(inst->kind_and_corners);

    /* An image the source cannot resolve keeps the solid tint, which matches the GPU's white
     * fallback texture. */
    wui_tk_cpu_image image_px;
    const wui_tk_cpu_image *image = NULL;
    if (wui_tk_instance_is_textured(inst) && images && images->lookup &&
        inst->anim_duration_ms == 0u && inst->anim_start_ms != 0u &&
        images->lookup(images->user, wui_tk_instance_image(inst), &image_px) &&
        image_px.rgba && image_px.width > 0u && image_px.height > 0u &&
        image_px.width <= (uint32_t)INT32_MAX && image_px.height <= (uint32_t)INT32_MAX) {
        image = &image_px;
    }

    wui_tk_color fill;
    wui_tk_color border;
    float eased = 1.0f;
    float box_x = inst->x;
    float box_y = inst->y;
    if (inst->anim_duration_ms == 0u) {
        fill = inst->fill_to;
        border = inst->border_to;
    } else {
        int32_t elapsed = (int32_t)(frame_time_ms - inst->anim_start_ms);
        if (elapsed < 0) elapsed = 0;
        if (elapsed >= (int32_t)inst->anim_duration_ms) {
            fill = inst->fill_to;
            border = inst->border_to;
        } else {
            wui_tk_easing easing = wui_tk_unpack_easing(inst->easing_and_texture);
            float t = clampf01((float)elapsed / (float)inst->anim_duration_ms);
            eased = wui_tk_easing_eval(easing, t);
            float color_t = clampf01(eased);
            fill = wui_tk_color_lerp(inst->fill_from, inst->fill_to, color_t);
            border = wui_tk_color_lerp(inst->border_from, inst->border_to, color_t);
            box_x += inst->delta_x * (1.0f - eased);
            box_y += inst->delta_y * (1.0f - eased);
        }
    }

    wui_tk_xform xf = inst->transform_slot < scene->xform_count
        ? scene->xforms[inst->transform_slot]
        : (wui_tk_xform){0};
    wui_tk_clip_rect clip = inst->clip_slot < scene->clip_count
        ? scene->clips[inst->clip_slot]
        : (wui_tk_clip_rect){ 0.0f, 0.0f, 32768.0f, 32768.0f };

    if (!(xf.fade <= 0.0f)) {
        float opacity = wui_tk_xform_opacity(xf);
        fill = wui_tk_color_scale_alpha(fill, opacity);
        border = wui_tk_color_scale_alpha(border, opacity);
    }
    if (fill.a == 0u && border.a == 0u) {
        return;
    }

    float box_w = inst->width > 0.0f ? inst->width : 0.0f;
    float box_h = inst->height > 0.0f ? inst->height : 0.0f;
    float hx = box_w * 0.5f;
    float hy = box_h * 0.5f;
    float cx = box_x + hx;
    float cy = box_y + hy;

    bool xf_trans_only = (xf.xx == 0.0f && xf.xy == 0.0f && xf.yx == 0.0f && xf.yy == 0.0f);
    float clip_dpr = dpr > 0.5f ? dpr : 0.5f;

    if (kind == WUI_TK_PRIM_GLYPH) {
        if (fill.a == 0u) {
            return;
        }
        if (xf_trans_only && atlas && atlas->width > 0u && atlas->height > 0u &&
            box_w > 1e-5f && box_h > 1e-5f &&
            paint_cpu_glyph_fast(
                k, lut_cache, atlas, px, stride_px, target_clip, dpr, clip_dpr,
                inst, corner_mask, xf, clip, fill, box_x, box_y, box_w, box_h,
                hx, hy, cx, cy)) {
            return;
        }
    }

    float radius_px = wui_tk_from_fixed_q4(inst->radius_q4);
    float border_px = wui_tk_from_fixed_q4(inst->border_width_q4);
    float angle_deg = (eased == 1.0f)
        ? ((float)inst->angle_to_deg2 * 2.0f)
        : ((float)inst->angle_from_deg2 * 2.0f +
           ((float)inst->angle_to_deg2 * 2.0f - (float)inst->angle_from_deg2 * 2.0f) * eased);

    float pad = 0.0f;
    if (kind == WUI_TK_PRIM_SHADOW) {
        pad = (border_px > 1.0f ? border_px : 1.0f) * 2.5f;
    } else if (kind == WUI_TK_PRIM_SOLID_RECT || kind == WUI_TK_PRIM_CHEVRON ||
               kind == WUI_TK_PRIM_SPINNER) {
        pad = 1.0f;
    }

    wui_tk_rect2i vis = compute_instance_bounds_px(
        wui_tk_rect2f_make(box_x, box_y, box_w, box_h), pad, xf, xf_trans_only,
        clip, dpr, target_clip);
    if (wui_tk_rect2i_is_empty(vis)) {
        return;
    }

    float min_scale = 1.0f;
    if (!xf_trans_only) {
        float a00 = 1.0f + xf.xx;
        float a01 = xf.xy;
        float a10 = xf.yx;
        float a11 = 1.0f + xf.yy;
        float sx = sqrtf(a00 * a00 + a10 * a10);
        float sy = sqrtf(a01 * a01 + a11 * a11);
        min_scale = sx < sy ? sx : sy;
        if (min_scale < 0.001f) min_scale = 0.001f;
    }
    float eff_dpr = clip_dpr * min_scale;

    /* Fast path: unrotated axis-aligned opaque/translucent rect with no border or radius. */
    if (kind == WUI_TK_PRIM_SOLID_RECT && radius_px <= 0.0f && border_px <= 0.0f &&
        fabsf(angle_deg) <= 0.01f && xf.xy == 0.0f && xf.yx == 0.0f) {
        wui_tk_vec2f p0 = xf_trans_only
            ? wui_tk_vec2f_make(box_x + xf.dx, box_y + xf.dy)
            : wui_tk_xform_apply(xf, wui_tk_vec2f_make(box_x, box_y));
        wui_tk_vec2f p1 = xf_trans_only
            ? wui_tk_vec2f_make(box_x + box_w + xf.dx, box_y + box_h + xf.dy)
            : wui_tk_xform_apply(xf, wui_tk_vec2f_make(box_x + box_w, box_y + box_h));
        if (p0.x >= clip.min_x && p0.y >= clip.min_y && p1.x <= clip.max_x && p1.y <= clip.max_y &&
            isfinite(p0.x) && isfinite(p0.y) && isfinite(p1.x) && isfinite(p1.y)) {
            double tx0 = (double)target_clip.x;
            double ty0 = (double)target_clip.y;
            double tx1 = (double)target_clip.x + (double)target_clip.width;
            double ty1 = (double)target_clip.y + (double)target_clip.height;
            double dx0 = floor((double)p0.x * (double)dpr + 0.5);
            double dy0 = floor((double)p0.y * (double)dpr + 0.5);
            double dx1 = floor((double)p1.x * (double)dpr + 0.5);
            double dy1 = floor((double)p1.y * (double)dpr + 0.5);
            if (isfinite(dx0) && isfinite(dy0) && isfinite(dx1) && isfinite(dy1)) {
                bool snapped_visible = dx1 > dx0 && dy1 > dy0;
                if (dx0 < tx0) dx0 = tx0;
                if (dy0 < ty0) dy0 = ty0;
                if (dx1 > tx1) dx1 = tx1;
                if (dy1 > ty1) dy1 = ty1;
                if (dx1 > dx0 && dy1 > dy0) {
                    wui_tk_rect2i r = wui_tk_rect2i_make(
                        (int32_t)dx0, (int32_t)dy0, (int32_t)(dx1 - dx0), (int32_t)(dy1 - dy0));
                    uint32_t opaque_argb = color_to_argb32(fill) | 0xFF000000u;
                    struct wui_tk_blend_rect_cache rc;
                    wui_tk_blend_rect_cache_init(&rc);
                    for (int32_t y = r.y; y < r.y + r.height; y++) {
                        uint32_t *row = px + (size_t)y * (size_t)stride_px + r.x;
                        if (fill.a == 255u) {
                            k->fill(row, r.width, opaque_argb);
#if defined(WUI_TK_KERNEL_NEON)
                        } else if (k->isa == WUI_TK_ISA_NEON) {
                            wui_tk_blend_rect_row_cached_neon(row, r.width, opaque_argb, fill.a, &rc);
#endif
                        } else if (k->isa == WUI_TK_ISA_SCALAR) {
                            wui_tk_blend_rect_row_cached_scalar(row, r.width, opaque_argb, fill.a, &rc);
                        } else {
                            k->blend_rect(row, r.width, opaque_argb, fill.a);
                        }
                    }
                    return;
                }
                if (snapped_visible) {
                    return;
                }
            }
        }
    }

    float fill_a_f = (float)fill.a / 255.0f;
    float border_a_f = (float)border.a / 255.0f;
    bool rect_rotated = (kind == WUI_TK_PRIM_SOLID_RECT && fabsf(angle_deg) > 0.01f);
    uint32_t fill_opaque = color_to_argb32(fill) | 0xFF000000u;
    uint32_t border_opaque = color_to_argb32(border) | 0xFF000000u;
    int32_t y_end = vis.y + vis.height;
    int32_t x_end = vis.x + vis.width;

    /* Axis-aligned translation-only solid rects decompose into four small corner tiles,
     * 1D constant top and bottom strips, precomputed 1D left and right strips, and a flat
     * interior band so 2D SDF evaluation runs only on corner pixels. */
    if (kind == WUI_TK_PRIM_SOLID_RECT && !rect_rotated && xf_trans_only) {
        bool has_border = border_px > 0.0f && border.a > 0u;
        float eff_border = has_border ? border_px : 0.0f;
        float aa_margin = 0.5f / eff_dpr + 0.02f;
        float clip_margin = 0.5f / clip_dpr + 0.02f;
        float edge_margin = eff_border + aa_margin;

        float min_h = hx < hy ? hx : hy;
        float r_clamped = radius_px < min_h ? radius_px : min_h;
        if (r_clamped < 0.0f) {
            r_clamped = 0.0f;
        }
        float r_tl = (corner_mask & WUI_TK_CORNER_TOP_LEFT) ? r_clamped : 0.0f;
        float r_tr = (corner_mask & WUI_TK_CORNER_TOP_RIGHT) ? r_clamped : 0.0f;
        float r_br = (corner_mask & WUI_TK_CORNER_BOTTOM_RIGHT) ? r_clamped : 0.0f;
        float r_bl = (corner_mask & WUI_TK_CORNER_BOTTOM_LEFT) ? r_clamped : 0.0f;

        float lt_m = r_tl > 0.0f ? fmaxf(r_tl + 0.02f, edge_margin) : edge_margin;
        float rt_m = r_tr > 0.0f ? fmaxf(r_tr + 0.02f, edge_margin) : edge_margin;
        float lb_m = r_bl > 0.0f ? fmaxf(r_bl + 0.02f, edge_margin) : edge_margin;
        float rb_m = r_br > 0.0f ? fmaxf(r_br + 0.02f, edge_margin) : edge_margin;
        float top_margin = fmaxf(lt_m, rt_m);
        float bot_margin = fmaxf(lb_m, rb_m);

        float w_x0 = box_x + xf.dx;
        float w_x1 = box_x + box_w + xf.dx;
        float w_y0 = box_y + xf.dy;
        float w_y1 = box_y + box_h + xf.dy;

        int32_t iy0, iy1, ix0, ix1, tx0, tx1, bx0, bx1;
        safe_span_px(fmaxf(w_y0 + top_margin, clip.min_y + clip_margin),
                     fminf(w_y1 - bot_margin, clip.max_y - clip_margin),
                     vis.y, y_end, dpr, &iy0, &iy1);
        safe_span_px(fmaxf(w_x0 + edge_margin, clip.min_x + clip_margin),
                     fminf(w_x1 - edge_margin, clip.max_x - clip_margin),
                     vis.x, x_end, dpr, &ix0, &ix1);
        safe_span_px(fmaxf(w_x0 + lt_m, clip.min_x + clip_margin),
                     fminf(w_x1 - rt_m, clip.max_x - clip_margin),
                     vis.x, x_end, dpr, &tx0, &tx1);
        safe_span_px(fmaxf(w_x0 + lb_m, clip.min_x + clip_margin),
                     fminf(w_x1 - rb_m, clip.max_x - clip_margin),
                     vis.x, x_end, dpr, &bx0, &bx1);

        if (iy0 >= iy1) {
            iy0 = y_end;
            iy1 = y_end;
        }

        for (int32_t py = vis.y; py < iy0; py++) {
            float wy = ((float)py + 0.5f) / dpr;
            if (wy < clip.min_y || wy > clip.max_y) {
                continue;
            }
            float dy0 = wy - clip.min_y;
            float dy1 = clip.max_y - wy;
            float min_cd_y = dy0 < dy1 ? dy0 : dy1;
            float clip_alpha_y = clampf01(min_cd_y * clip_dpr + 0.5f);
            if (clip_alpha_y <= 0.001f) {
                continue;
            }
            uint32_t *row = px + (size_t)py * (size_t)stride_px;
            float ly = (wy - xf.dy) - cy;
            if (ly < 0.0f) {
                paint_cpu_solid_rect_cap_row(
                    k, lut_cache, row, vis.x, x_end, tx0, tx1, wy, ly, min_cd_y, clip_alpha_y,
                    clip, clip_dpr, clip_margin, eff_dpr, dpr, xf.dx, xf.dy, cx, cy, hx, hy,
                    corner_mask, radius_px, r_tl, r_tr, border_px, has_border, fill.a,
                    fill_a_f, border_a_f, fill_opaque, border_opaque);
            } else {
                paint_cpu_solid_rect_cap_row(
                    k, lut_cache, row, vis.x, x_end, bx0, bx1, wy, ly, min_cd_y, clip_alpha_y,
                    clip, clip_dpr, clip_margin, eff_dpr, dpr, xf.dx, xf.dy, cx, cy, hx, hy,
                    corner_mask, radius_px, r_bl, r_br, border_px, has_border, fill.a,
                    fill_a_f, border_a_f, fill_opaque, border_opaque);
            }
        }

        if (iy0 < iy1) {
            if (ix0 < ix1) {
                struct rect_vstrip left_strip;
                struct rect_vstrip right_strip;
                left_strip.ready = false;
                right_strip.ready = false;
                if (vis.x < ix0) {
                    (void)build_rect_vstrip(
                        &left_strip, vis.x, ix0, clip, clip_dpr, eff_dpr, dpr,
                        xf.dx, cx, hx, r_tl, r_bl, r_tr, r_br, border_px, has_border,
                        fill.a, fill_a_f, border_a_f, fill_opaque, border_opaque);
                }
                if (ix1 < x_end) {
                    (void)build_rect_vstrip(
                        &right_strip, ix1, x_end, clip, clip_dpr, eff_dpr, dpr,
                        xf.dx, cx, hx, r_tl, r_bl, r_tr, r_br, border_px, has_border,
                        fill.a, fill_a_f, border_a_f, fill_opaque, border_opaque);
                }
                int32_t mid_w = ix1 - ix0;
                for (int32_t py = iy0; py < iy1; py++) {
                    uint32_t *row = px + (size_t)py * (size_t)stride_px;
                    if (vis.x < ix0) {
                        if (left_strip.ready) {
                            apply_rect_vstrip(k, lut_cache, row, &left_strip,
                                              fill_opaque, border_opaque);
                        } else {
                            float wy = ((float)py + 0.5f) / dpr;
                            float dy0 = wy - clip.min_y;
                            float dy1 = clip.max_y - wy;
                            float min_cd_y = dy0 < dy1 ? dy0 : dy1;
                            paint_cpu_solid_rect_sdf_span(
                                k, lut_cache, row, vis.x, ix0, wy, min_cd_y, clip, clip_dpr,
                                clip_margin, eff_dpr, dpr, xf.dx, xf.dy, cx, cy, hx, hy,
                                corner_mask, radius_px, border_px, has_border, fill.a,
                                fill_a_f, border_a_f, fill_opaque, border_opaque);
                        }
                    }
                    if (fill.a > 0u) {
                        fill_or_blend_const(k, lut_cache, row + ix0, mid_w, fill_opaque, fill.a);
                    }
                    if (ix1 < x_end) {
                        if (right_strip.ready) {
                            apply_rect_vstrip(k, lut_cache, row, &right_strip,
                                              fill_opaque, border_opaque);
                        } else {
                            float wy = ((float)py + 0.5f) / dpr;
                            float dy0 = wy - clip.min_y;
                            float dy1 = clip.max_y - wy;
                            float min_cd_y = dy0 < dy1 ? dy0 : dy1;
                            paint_cpu_solid_rect_sdf_span(
                                k, lut_cache, row, ix1, x_end, wy, min_cd_y, clip, clip_dpr,
                                clip_margin, eff_dpr, dpr, xf.dx, xf.dy, cx, cy, hx, hy,
                                corner_mask, radius_px, border_px, has_border, fill.a,
                                fill_a_f, border_a_f, fill_opaque, border_opaque);
                        }
                    }
                }
            } else {
                struct rect_vstrip mid_strip;
                mid_strip.ready = false;
                (void)build_rect_vstrip(
                    &mid_strip, vis.x, x_end, clip, clip_dpr, eff_dpr, dpr,
                    xf.dx, cx, hx, r_tl, r_bl, r_tr, r_br, border_px, has_border,
                    fill.a, fill_a_f, border_a_f, fill_opaque, border_opaque);
                for (int32_t py = iy0; py < iy1; py++) {
                    uint32_t *row = px + (size_t)py * (size_t)stride_px;
                    if (mid_strip.ready) {
                        apply_rect_vstrip(k, lut_cache, row, &mid_strip,
                                          fill_opaque, border_opaque);
                    } else {
                        float wy = ((float)py + 0.5f) / dpr;
                        float dy0 = wy - clip.min_y;
                        float dy1 = clip.max_y - wy;
                        float min_cd_y = dy0 < dy1 ? dy0 : dy1;
                        paint_cpu_solid_rect_sdf_span(
                            k, lut_cache, row, vis.x, x_end, wy, min_cd_y, clip, clip_dpr,
                            clip_margin, eff_dpr, dpr, xf.dx, xf.dy, cx, cy, hx, hy,
                            corner_mask, radius_px, border_px, has_border, fill.a,
                            fill_a_f, border_a_f, fill_opaque, border_opaque);
                    }
                }
            }
        }

        for (int32_t py = iy1; py < y_end; py++) {
            float wy = ((float)py + 0.5f) / dpr;
            if (wy < clip.min_y || wy > clip.max_y) {
                continue;
            }
            float dy0 = wy - clip.min_y;
            float dy1 = clip.max_y - wy;
            float min_cd_y = dy0 < dy1 ? dy0 : dy1;
            float clip_alpha_y = clampf01(min_cd_y * clip_dpr + 0.5f);
            if (clip_alpha_y <= 0.001f) {
                continue;
            }
            uint32_t *row = px + (size_t)py * (size_t)stride_px;
            float ly = (wy - xf.dy) - cy;
            if (ly >= 0.0f) {
                paint_cpu_solid_rect_cap_row(
                    k, lut_cache, row, vis.x, x_end, bx0, bx1, wy, ly, min_cd_y, clip_alpha_y,
                    clip, clip_dpr, clip_margin, eff_dpr, dpr, xf.dx, xf.dy, cx, cy, hx, hy,
                    corner_mask, radius_px, r_bl, r_br, border_px, has_border, fill.a,
                    fill_a_f, border_a_f, fill_opaque, border_opaque);
            } else {
                paint_cpu_solid_rect_cap_row(
                    k, lut_cache, row, vis.x, x_end, tx0, tx1, wy, ly, min_cd_y, clip_alpha_y,
                    clip, clip_dpr, clip_margin, eff_dpr, dpr, xf.dx, xf.dy, cx, cy, hx, hy,
                    corner_mask, radius_px, r_tl, r_tr, border_px, has_border, fill.a,
                    fill_a_f, border_a_f, fill_opaque, border_opaque);
            }
        }
        return;
    }

    struct px_xform_inv xf_inv = px_xform_inv_make(xf);
    if (image) {
        paint_cpu_image_instance(
            px, stride_px, vis, clip, dpr, clip_dpr, eff_dpr, &xf_inv, cx, cy, hx, hy,
            corner_mask, radius_px, inst, fill, image, kind == WUI_TK_PRIM_TEXTURED_NEAREST);
        return;
    }
    float rot_cs = 1.0f;
    float rot_sn = 0.0f;
    if (rect_rotated || kind == WUI_TK_PRIM_CHEVRON) {
        float rad = angle_deg * (3.14159265f / 180.0f);
        rot_cs = cosf(rad);
        rot_sn = sinf(rad);
    } else if (kind == WUI_TK_PRIM_SPINNER) {
        float phase = (float)(frame_time_ms % 1000u) * 0.0062831853f;
        rot_cs = cosf(phase);
        rot_sn = sinf(phase);
    }
    float shadow_denom = 1.0f;
    if (kind == WUI_TK_PRIM_SHADOW) {
        float blur_sigma = border_px * 0.5f;
        if (blur_sigma < 0.5f) blur_sigma = 0.5f;
        shadow_denom = blur_sigma * 1.41421356f;
    }
    float chevron_arm = (hx < hy ? hx : hy) * 0.72f;
    float chevron_stroke_half = (border_px > 1.2f ? border_px : 1.2f) * 0.5f;
    float spinner_sw = border_px > 1.8f ? border_px : 1.8f;
    float spinner_ring_r = (hx < hy ? hx : hy) - spinner_sw * 0.5f;
    if (spinner_ring_r < 1.0f) spinner_ring_r = 1.0f;

    float uv_min_x = wui_tk_from_unorm16(inst->uv_min_x);
    float uv_min_y = wui_tk_from_unorm16(inst->uv_min_y);
    float uv_max_x = wui_tk_from_unorm16(inst->uv_max_x);
    float uv_max_y = wui_tk_from_unorm16(inst->uv_max_y);

    uint8_t cov_buf[WUI_TK_CPU_CHUNK];
    uint8_t border_cov_buf[WUI_TK_CPU_CHUNK];

    for (int32_t py = vis.y; py < y_end; py++) {
        float wy = ((float)py + 0.5f) / dpr;
        if (wy < clip.min_y || wy > clip.max_y) {
            continue;
        }
        uint32_t *row = px + (size_t)py * (size_t)stride_px;
        float dy0 = wy - clip.min_y;
        float dy1 = clip.max_y - wy;
        float min_cd_y = dy0 < dy1 ? dy0 : dy1;

        for (int32_t px0 = vis.x; px0 < x_end; px0 += WUI_TK_CPU_CHUNK) {
            int32_t n = x_end - px0;
            if (n > WUI_TK_CPU_CHUNK) {
                n = WUI_TK_CPU_CHUNK;
            }
            bool any_fill = false;
            bool any_border = false;

            for (int32_t j = 0; j < n; j++) {
                float wx = ((float)(px0 + j) + 0.5f) / dpr;
                cov_buf[j] = 0u;
                border_cov_buf[j] = 0u;

                if (wx < clip.min_x || wx > clip.max_x) {
                    continue;
                }
                float dx0 = wx - clip.min_x;
                float dx1 = clip.max_x - wx;
                float min_cd = dx0 < dx1 ? dx0 : dx1;
                if (min_cd_y < min_cd) min_cd = min_cd_y;
                float clip_alpha = clampf01(min_cd * clip_dpr + 0.5f);
                if (clip_alpha <= 0.001f) {
                    continue;
                }

                wui_tk_vec2f pre = px_xform_inv_apply(&xf_inv, wx, wy);
                float lx = pre.x - cx;
                float ly = pre.y - cy;

                if (kind == WUI_TK_PRIM_SOLID_RECT || kind == WUI_TK_PRIM_TEXTURED ||
                    kind == WUI_TK_PRIM_TEXTURED_NEAREST) {
                    float rx = lx, ry = ly;
                    if (rect_rotated) {
                        rx = rot_cs * lx + rot_sn * ly;
                        ry = -rot_sn * lx + rot_cs * ly;
                    }
                    float d = sd_rounded_box(rx, ry, hx, hy, corner_mask, radius_px);
                    float outer_cov = clampf01(0.5f - d * eff_dpr) * clip_alpha;
                    if (outer_cov <= 0.0f) {
                        continue;
                    }
                    if (border_px > 0.0f && border.a > 0u) {
                        float stroke_mix = clampf01(0.5f + (d + border_px) * eff_dpr);
                        float fill_a = fill_a_f * (1.0f - stroke_mix) * outer_cov;
                        float bord_a = border_a_f * stroke_mix * outer_cov;
                        cov_buf[j] = quantize_cov_f(fill_a);
                        border_cov_buf[j] = quantize_cov_f(bord_a);
                        if (cov_buf[j] > 0u) {
                            any_fill = true;
                        }
                        if (border_cov_buf[j] > 0u) {
                            any_border = true;
                        }
                    } else {
                        cov_buf[j] = quantize_cov_f(fill_a_f * outer_cov);
                        if (cov_buf[j] > 0u) {
                            any_fill = true;
                        }
                    }
                } else if (kind == WUI_TK_PRIM_GLYPH) {
                    if (lx < -hx || lx > hx || ly < -hy || ly > hy) {
                        continue;
                    }
                    float nx = box_w > 1e-5f ? ((lx + hx) / box_w) : 0.0f;
                    float ny = box_h > 1e-5f ? ((ly + hy) / box_h) : 0.0f;
                    float u = uv_min_x + (uv_max_x - uv_min_x) * nx;
                    float v = uv_min_y + (uv_max_y - uv_min_y) * ny;
                    uint8_t gcov = sample_atlas_cov(atlas, corner_mask, u, v);
                    cov_buf[j] = quantize_cov_f(
                        fill_a_f * ((float)gcov / 255.0f) * clip_alpha);
                    if (cov_buf[j] > 0u) {
                        any_fill = true;
                    }
                } else if (kind == WUI_TK_PRIM_SHADOW) {
                    float d = sd_rounded_box(lx, ly, hx, hy, corner_mask, radius_px);
                    float falloff = clampf01(0.5f * (1.0f - shadow_erf(d / shadow_denom)));
                    cov_buf[j] = quantize_cov_f(fill_a_f * falloff * clip_alpha);
                    if (cov_buf[j] > 0u) {
                        any_fill = true;
                    }
                } else if (kind == WUI_TK_PRIM_CHEVRON) {
                    float rx = rot_cs * lx + rot_sn * ly;
                    float ry = -rot_sn * lx + rot_cs * ly;
                    float d0 = sd_segment(rx, ry, -chevron_arm * 0.48f, -chevron_arm * 0.88f,
                                          chevron_arm * 0.48f, 0.0f);
                    float d1 = sd_segment(rx, ry, chevron_arm * 0.48f, 0.0f,
                                          -chevron_arm * 0.48f, chevron_arm * 0.88f);
                    float d = (d0 < d1 ? d0 : d1) - chevron_stroke_half;
                    float cov = clampf01(0.5f - d * eff_dpr) * clip_alpha;
                    cov_buf[j] = quantize_cov_f(fill_a_f * cov);
                    if (cov_buf[j] > 0u) {
                        any_fill = true;
                    }
                } else if (kind == WUI_TK_PRIM_SPINNER) {
                    float rx = fabsf(rot_cs * lx + rot_sn * ly);
                    float ry = -rot_sn * lx + rot_cs * ly;
                    const float ax = 0.81915204f;
                    const float ay = -0.57357644f;
                    float d_ring;
                    if (ay * rx > ax * ry) {
                        float dx = rx - ax * spinner_ring_r;
                        float dy = ry - ay * spinner_ring_r;
                        d_ring = sqrtf(dx * dx + dy * dy);
                    } else {
                        d_ring = fabsf(sqrtf(rx * rx + ry * ry) - spinner_ring_r);
                    }
                    float d = d_ring - spinner_sw * 0.5f;
                    float cov = clampf01(0.5f - d * eff_dpr) * clip_alpha;
                    cov_buf[j] = quantize_cov_f(fill_a_f * cov);
                    if (cov_buf[j] > 0u) {
                        any_fill = true;
                    }
                }
            }

            if (any_fill) {
                px_blend_alpha_span(k, lut_cache, row + px0, cov_buf, n, fill_opaque);
            }
            if (any_border) {
                px_blend_alpha_span(k, lut_cache, row + px0, border_cov_buf, n, border_opaque);
            }
        }
    }
}

wui_tk_status wui_tk_render_scene_cpu(
    const wui_tk_scene *scene,
    const wui_tk_glyph_atlas_view *atlas,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms) {
    struct wui_tk_render_span span = wui_tk_render_begin();
    wui_tk_status status = wui_tk_render_scene_cpu_images(
        scene, NULL, atlas, NULL, out_xrgb, width, height, stride_pixels,
        paint_clip, clear, dpr, frame_time_ms);
    return wui_tk_render_end(span, "Render XRGB", NULL, status);
}

static const char *render_scene_cpu_clipped_images(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    const wui_tk_grid_font *ui_font,
    const wui_tk_cpu_image_source *images,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i clip,
    uint32_t skip_draw_before,
    wui_tk_cpu_grid_slot_fn grid_slot_cb,
    void *grid_slot_user);

wui_tk_status wui_tk_render_scene_cpu_images(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    const wui_tk_glyph_atlas_view *atlas,
    const wui_tk_cpu_image_source *images,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms) {
    if (!scene || !out_xrgb || width <= 0 || height <= 0 || stride_pixels < width) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!wui_tk_scene_is_valid(scene)) {
        return WUI_TK_ERR_VALIDATION;
    }

    wui_tk_rect2i target = wui_tk_rect2i_make(0, 0, width, height);
    if (!wui_tk_rect2i_is_empty(paint_clip)) {
        target = wui_tk_rect2i_intersect(target, paint_clip);
        if (wui_tk_rect2i_is_empty(target)) {
            return WUI_TK_OK;
        }
    }

    float safe_dpr = (isfinite(dpr) && dpr > 0.0f) ? dpr : 1.0f;
    const struct wui_tk_render_kernels *k = px_scene_kernels();
    wui_tk_srgb_ensure_luts();
    struct px_text_lut_cache lut_cache = {0};

    uint32_t clear_word = color_to_argb32(clear);
    for (int32_t y = target.y; y < target.y + target.height; y++) {
        k->fill(out_xrgb + (size_t)y * (size_t)stride_pixels + target.x, target.width, clear_word);
    }

    for (uint32_t i = 0u; i < scene->instance_count; i++) {
        paint_cpu_instance(k, &lut_cache, scene, atlas, images, out_xrgb, stride_pixels, target,
                           safe_dpr, frame_time_ms, &scene->instances[i]);
    }

    if (wui_tk_scene_has_pixel_ops(scene)) {
        double scaled = floor((double)safe_dpr * 120.0 + 0.5);
        uint32_t scale_120 = 120u;
        if (isfinite(scaled) && scaled >= 1.0) {
            scale_120 = scaled >= (double)UINT32_MAX ? UINT32_MAX : (uint32_t)scaled;
        }
        wui_tk_grid_font ui_font = { .scale_120 = scale_120 };
        render_scene_cpu_clipped_images(
            scene, fonts, &ui_font, images, out_xrgb, width, height, stride_pixels, target,
            0u, NULL, NULL);
    }

    return WUI_TK_OK;
}

/* ---- Pixel-space scene painting (wsap-framework parity) ---- */

static inline void px_fill_span(
    const struct wui_tk_render_kernels *k, uint32_t *dst, int32_t n, uint32_t color) {
#if defined(WUI_TK_KERNEL_NEON)
    if (k->isa == WUI_TK_ISA_NEON) {
        wui_tk_fill_neon(dst, n, color);
        return;
    }
#endif
    k->fill(dst, n, color);
}

static inline void px_blend_rect_row_cached(
    const struct wui_tk_render_kernels *k, uint32_t *row, int32_t w,
    uint32_t color, uint8_t a, struct wui_tk_blend_rect_cache *cache) {
    if (w <= 0 || !a) {
        return;
    }
    if (a == 255u) {
        px_fill_span(k, row, w, color | 0xFF000000u);
        return;
    }
#if defined(WUI_TK_KERNEL_NEON)
    if (k->isa == WUI_TK_ISA_NEON) {
        wui_tk_blend_rect_row_cached_neon(row, w, color, a, cache);
        return;
    }
#endif
    if (w <= 8 || k->isa == WUI_TK_ISA_SCALAR) {
        wui_tk_blend_rect_row_cached_scalar(row, w, color, a, cache);
        return;
    }
    if (px_uniform(row, w)) {
        wui_tk_srgb_ensure_luts();
        uint32_t bg0 = row[0];
        if (!cache->have_last || bg0 != cache->last_bg) {
            cache->last_bg = bg0;
            cache->last_out = wui_tk_blend_rect_cache_lookup(cache, color, a, bg0);
            cache->have_last = true;
        }
        if (cache->last_out != bg0) {
            k->fill(row, w, cache->last_out);
        }
        return;
    }
    k->blend_rect(row, w, color, a);
}

static void px_blend_rect_2d(
    const struct wui_tk_render_kernels *k, uint32_t *dst, int32_t stride,
    int32_t w, int32_t h, uint32_t color, uint8_t a, struct wui_tk_blend_rect_cache *cache) {
    if (w <= 0 || h <= 0 || !a) {
        return;
    }
    if (a == 255u) {
        uint32_t opaque = color | 0xFF000000u;
        if (w == stride && (size_t)w * (size_t)h <= ((size_t)1u << 30)) {
            px_fill_span(k, dst, (int32_t)((size_t)w * (size_t)h), opaque);
            return;
        }
#if defined(WUI_TK_KERNEL_NEON)
        if (k->isa == WUI_TK_ISA_NEON) {
            for (int32_t y = 0; y < h; y++) {
                wui_tk_fill_neon(dst + (size_t)y * (size_t)stride, w, opaque);
            }
            return;
        }
#endif
        for (int32_t y = 0; y < h; y++) {
            k->fill(dst + (size_t)y * (size_t)stride, w, opaque);
        }
        return;
    }
    struct wui_tk_blend_rect_cache local_cache;
    struct wui_tk_blend_rect_cache *c = cache;
    if (!c) {
        wui_tk_blend_rect_cache_init(&local_cache);
        c = &local_cache;
    }
#if defined(WUI_TK_KERNEL_NEON)
    if (k->isa == WUI_TK_ISA_NEON) {
        for (int32_t y = 0; y < h; y++) {
            wui_tk_blend_rect_row_cached_neon(
                dst + (size_t)y * (size_t)stride, w, color, a, c);
        }
        return;
    }
#endif
    if (w <= 8 || k->isa == WUI_TK_ISA_SCALAR) {
        for (int32_t y = 0; y < h; y++) {
            wui_tk_blend_rect_row_cached_scalar(
                dst + (size_t)y * (size_t)stride, w, color, a, c);
        }
        return;
    }
    for (int32_t y = 0; y < h; y++) {
        px_blend_rect_row_cached(k, dst + (size_t)y * (size_t)stride, w, color, a, c);
    }
}

#define PX_BLEND_RECT_BATCH_MAX 32

struct px_batch_rect {
    int32_t x0, y0, x1, y1;
    uint32_t color;
    int fg_l;
    uint8_t a;
};

struct px_multi_blend_cache {
    uint32_t bg[16];
    uint32_t out[16];
    uint16_t valid_mask;
};

static WUI_TK_NOINLINE uint32_t px_multi_lookup_miss(
    struct px_multi_blend_cache *mc, const struct px_batch_rect *rects,
    const int *idx, int cnt, uint32_t bg, unsigned slot) {
    uint32_t cur = bg;
    for (int t = 0; t < cnt; t++) {
        const struct px_batch_rect *r = &rects[idx[t]];
        if (((cur ^ r->color) & 0x00FFFFFFu) != 0u || (cur >> 24) != 255u) {
            cur = wui_tk_blend_px_lum_raw(
                r->color, cur, r->fg_l, (int)wui_tk_blend_lum16_raw(cur), r->a);
        }
    }
    mc->bg[slot] = bg;
    mc->out[slot] = cur;
    mc->valid_mask |= (uint16_t)(1u << slot);
    return cur;
}

static inline WUI_TK_ALWAYS_INLINE uint32_t px_multi_lookup_fast(
    struct px_multi_blend_cache *mc, const struct px_batch_rect *rects,
    const int *idx, int cnt, uint32_t bg) {
    unsigned slot = (unsigned)((bg * 2654435761u) >> 28);
    uint16_t bit = (uint16_t)(1u << slot);
    if (WUI_TK_EXPECT((mc->valid_mask & bit) != 0u && mc->bg[slot] == bg, 1)) {
        return mc->out[slot];
    }
    return px_multi_lookup_miss(mc, rects, idx, cnt, bg, slot);
}

#if defined(WUI_TK_KERNEL_NEON)
static inline WUI_TK_ALWAYS_INLINE void px_multi_vec4_neon(
    uint32_t *d, uint32x4_t v, const struct px_batch_rect *rects,
    const int *idx, int cnt, struct px_multi_blend_cache *mc,
    uint32_t *last_bg, uint32_t *last_out) {
    uint32_t b0 = vgetq_lane_u32(v, 0);
    if (vmaxvq_u32(veorq_u32(v, vdupq_n_u32(b0))) == 0u) {
        if (b0 != *last_bg) {
            *last_bg = b0;
            *last_out = px_multi_lookup_fast(mc, rects, idx, cnt, b0);
        }
        if (*last_out != b0) {
            vst1q_u32(d, vdupq_n_u32(*last_out));
        }
        return;
    }
    uint32_t b[4], o[4];
    vst1q_u32(b, v);
    uint32_t lb = *last_bg;
    uint32_t lo = *last_out;
    for (int j = 0; j < 4; j++) {
        uint32_t bg = b[j];
        if (bg != lb) {
            lb = bg;
            lo = px_multi_lookup_fast(mc, rects, idx, cnt, bg);
        }
        o[j] = lo;
    }
    *last_bg = lb;
    *last_out = lo;
    vst1q_u32(d, vld1q_u32(o));
}
#endif

static void px_multi_apply_span_2d(
    const struct wui_tk_render_kernels *k, uint32_t *px, int32_t stride,
    int32_t x0, int32_t w, int32_t y0, int32_t y1,
    const struct px_batch_rect *rects, const int *idx, int cnt) {
    struct px_multi_blend_cache mc;
    mc.valid_mask = 0u;
    uint32_t last_bg = px[(size_t)y0 * (size_t)stride + x0];
    uint32_t last_out = px_multi_lookup_fast(&mc, rects, idx, cnt, last_bg);
#if defined(WUI_TK_KERNEL_NEON)
    if (k->isa == WUI_TK_ISA_NEON) {
        for (int32_t y = y0; y < y1; y++) {
            uint32_t *dst = px + (size_t)y * (size_t)stride + x0;
            uint32_t first_bg = dst[0];
            if (first_bg != last_bg) {
                last_bg = first_bg;
                last_out = px_multi_lookup_fast(&mc, rects, idx, cnt, first_bg);
            }
            int32_t i = 0;
            while (i + 16 <= w) {
                if (last_out == last_bg) {
                    uint32x4_t vref = vdupq_n_u32(last_bg);
                    for (; i + 32 <= w; i += 32) {
                        uint32_t *p = dst + i;
                        uint32x4_t d0 = vorrq_u32(
                            veorq_u32(vld1q_u32(p), vref), veorq_u32(vld1q_u32(p + 4), vref));
                        uint32x4_t d1 = vorrq_u32(
                            veorq_u32(vld1q_u32(p + 8), vref), veorq_u32(vld1q_u32(p + 12), vref));
                        uint32x4_t d2 = vorrq_u32(
                            veorq_u32(vld1q_u32(p + 16), vref), veorq_u32(vld1q_u32(p + 20), vref));
                        uint32x4_t d3 = vorrq_u32(
                            veorq_u32(vld1q_u32(p + 24), vref), veorq_u32(vld1q_u32(p + 28), vref));
                        if (WUI_TK_EXPECT(
                                vmaxvq_u32(vorrq_u32(vorrq_u32(d0, d1), vorrq_u32(d2, d3))) != 0u,
                                0)) {
                            break;
                        }
                    }
                }
                for (; i + 16 <= w; i += 16) {
                    uint32_t *p = dst + i;
                    uint32x4_t v0 = vld1q_u32(p);
                    uint32x4_t v1 = vld1q_u32(p + 4);
                    uint32x4_t v2 = vld1q_u32(p + 8);
                    uint32x4_t v3 = vld1q_u32(p + 12);
                    uint32_t bg0 = vgetq_lane_u32(v0, 0);
                    uint32x4_t ref = vdupq_n_u32(bg0);
                    uint32x4_t diff = vorrq_u32(
                        vorrq_u32(veorq_u32(v0, ref), veorq_u32(v1, ref)),
                        vorrq_u32(veorq_u32(v2, ref), veorq_u32(v3, ref)));
                    if (vmaxvq_u32(diff) == 0u) {
                        if (bg0 != last_bg) {
                            last_bg = bg0;
                            last_out = px_multi_lookup_fast(&mc, rects, idx, cnt, bg0);
                        }
                        if (last_out == bg0) {
                            i += 16;
                            break;
                        }
                        uint32x4_t ov = vdupq_n_u32(last_out);
                        vst1q_u32(p, ov);
                        vst1q_u32(p + 4, ov);
                        vst1q_u32(p + 8, ov);
                        vst1q_u32(p + 12, ov);
                        continue;
                    }
                    px_multi_vec4_neon(p, v0, rects, idx, cnt, &mc, &last_bg, &last_out);
                    px_multi_vec4_neon(p + 4, v1, rects, idx, cnt, &mc, &last_bg, &last_out);
                    px_multi_vec4_neon(p + 8, v2, rects, idx, cnt, &mc, &last_bg, &last_out);
                    px_multi_vec4_neon(p + 12, v3, rects, idx, cnt, &mc, &last_bg, &last_out);
                    if (last_out == last_bg) {
                        i += 16;
                        break;
                    }
                }
            }
            for (; i + 4 <= w; i += 4) {
                px_multi_vec4_neon(
                    dst + i, vld1q_u32(dst + i), rects, idx, cnt, &mc, &last_bg, &last_out);
            }
            for (; i < w; i++) {
                uint32_t bg = dst[i];
                if (bg != last_bg) {
                    last_bg = bg;
                    last_out = px_multi_lookup_fast(&mc, rects, idx, cnt, bg);
                }
                dst[i] = last_out;
            }
        }
        return;
    }
#endif
    for (int32_t y = y0; y < y1; y++) {
        uint32_t *dst = px + (size_t)y * (size_t)stride + x0;
        if (w > 8 && px_uniform(dst, w)) {
            if (dst[0] != last_bg) {
                last_bg = dst[0];
                last_out = px_multi_lookup_fast(&mc, rects, idx, cnt, last_bg);
            }
            if (last_out != last_bg) {
                k->fill(dst, w, last_out);
            }
            continue;
        }
        for (int32_t i = 0; i < w; i++) {
            uint32_t bg = dst[i];
            if (bg != last_bg) {
                last_bg = bg;
                last_out = px_multi_lookup_fast(&mc, rects, idx, cnt, bg);
            }
            if (last_out != bg) {
                dst[i] = last_out;
            }
        }
    }
}

static int px_sort_unique_i32(int32_t *arr, int n) {
    for (int i = 1; i < n; i++) {
        int32_t v = arr[i];
        int j = i - 1;
        while (j >= 0 && arr[j] > v) {
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = v;
    }
    int u = 0;
    for (int i = 0; i < n; i++) {
        if (u == 0 || arr[i] != arr[u - 1]) {
            arr[u++] = arr[i];
        }
    }
    return u;
}

/* Composites k consecutive overlapping translucent premul rects in exact scene order
 * via X/Y span partitioning so each covered pixel is read and written only once. */
static void px_blend_rect_batch(
    const struct wui_tk_render_kernels *k, uint32_t *px, int32_t stride,
    const struct px_batch_rect *rects, int count) {
    int32_t ys[2 * PX_BLEND_RECT_BATCH_MAX];
    int32_t xs[2 * PX_BLEND_RECT_BATCH_MAX];
    int active_y[PX_BLEND_RECT_BATCH_MAX];
    int active_x[PX_BLEND_RECT_BATCH_MAX];
    for (int i = 0; i < count; i++) {
        ys[2 * i] = rects[i].y0;
        ys[2 * i + 1] = rects[i].y1;
    }
    int ny = px_sort_unique_i32(ys, 2 * count);
    for (int b = 0; b + 1 < ny; b++) {
        int32_t y0 = ys[b];
        int32_t y1 = ys[b + 1];
        int na = 0;
        for (int i = 0; i < count; i++) {
            if (rects[i].y0 <= y0 && rects[i].y1 >= y1) {
                active_y[na++] = i;
            }
        }
        if (na == 0) {
            continue;
        }
        if (na == 1) {
            const struct px_batch_rect *r = &rects[active_y[0]];
            px_blend_rect_2d(k, px + (size_t)y0 * (size_t)stride + r->x0, stride,
                             r->x1 - r->x0, y1 - y0, r->color, r->a, NULL);
            continue;
        }
        for (int j = 0; j < na; j++) {
            const struct px_batch_rect *r = &rects[active_y[j]];
            xs[2 * j] = r->x0;
            xs[2 * j + 1] = r->x1;
        }
        int nx = px_sort_unique_i32(xs, 2 * na);
        for (int s = 0; s + 1 < nx; s++) {
            int32_t x0 = xs[s];
            int32_t x1 = xs[s + 1];
            int nc = 0;
            for (int j = 0; j < na; j++) {
                int ri = active_y[j];
                if (rects[ri].x0 <= x0 && rects[ri].x1 >= x1) {
                    active_x[nc++] = ri;
                }
            }
            if (nc == 0) {
                continue;
            }
            if (nc == 1) {
                const struct px_batch_rect *r = &rects[active_x[0]];
                px_blend_rect_2d(k, px + (size_t)y0 * (size_t)stride + x0, stride,
                                 x1 - x0, y1 - y0, r->color, r->a, NULL);
            } else {
                px_multi_apply_span_2d(
                    k, px, stride, x0, x1 - x0, y0, y1, rects, active_x, nc);
            }
        }
    }
}

static inline uint32_t px_blend_mode_word(uint8_t mode, uint32_t src, uint32_t dst) {
    if (mode == WUI_TK_BLEND_NONE) {
        return src;
    }
    unsigned sa = src >> 24;
    if (sa == 0u) {
        if (mode == WUI_TK_BLEND_ALPHA || mode == WUI_TK_BLEND_ADDITIVE) {
            return dst;
        }
        if (mode == WUI_TK_BLEND_PREMUL && src == 0u) {
            return dst;
        }
    }
    unsigned sr = (src >> 16) & 0xFFu;
    unsigned sg = (src >> 8) & 0xFFu;
    unsigned sb = src & 0xFFu;
    unsigned da = dst >> 24;
    unsigned dr = (dst >> 16) & 0xFFu;
    unsigned dg = (dst >> 8) & 0xFFu;
    unsigned db = dst & 0xFFu;
    unsigned pr = sr, pg = sg, pb = sb;
    if (mode == WUI_TK_BLEND_ALPHA || mode == WUI_TK_BLEND_ADDITIVE ||
        mode == WUI_TK_BLEND_MULTIPLY) {
        pr = px_div255_round(sr * sa);
        pg = px_div255_round(sg * sa);
        pb = px_div255_round(sb * sa);
    }
    unsigned r, g, b, a;
    switch (mode) {
    case WUI_TK_BLEND_ADDITIVE:
        r = pr + dr; if (r > 255u) r = 255u;
        g = pg + dg; if (g > 255u) g = 255u;
        b = pb + db; if (b > 255u) b = 255u;
        a = sa + da; if (a > 255u) a = 255u;
        break;
    case WUI_TK_BLEND_MULTIPLY:
        r = px_div255_round(pr * dr);
        g = px_div255_round(pg * dg);
        b = px_div255_round(pb * db);
        a = sa + px_div255_round(da * (255u - sa));
        break;
    case WUI_TK_BLEND_PREMUL:
    case WUI_TK_BLEND_ALPHA:
    default: {
        unsigned inv = 255u - sa;
        r = pr + px_div255_round(dr * inv); if (r > 255u) r = 255u;
        g = pg + px_div255_round(dg * inv); if (g > 255u) g = 255u;
        b = pb + px_div255_round(db * inv); if (b > 255u) b = 255u;
        a = sa + px_div255_round(da * inv);
        break;
    }
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void px_paint_rect(
    const struct wui_tk_render_kernels *k, uint32_t *px, int32_t stride,
    int32_t width, int32_t height, wui_tk_rect2i r, wui_tk_rect2i clip,
    uint32_t color, int alpha) {
    r = wui_tk_rect2i_intersect(r, clip);
    r = wui_tk_rect2i_intersect(r, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(r)) {
        return;
    }
    uint8_t a = alpha >= 0 ? (uint8_t)alpha : (uint8_t)(color >> 24);
    if (!a) {
        return;
    }
    if (alpha >= 0) {
        color |= 0xFF000000u;
    }
    px_blend_rect_2d(k, px + (size_t)r.y * (size_t)stride + r.x, stride,
                     r.width, r.height, color, a, NULL);
}

static void px_paint_rect_mode(
    uint32_t *px, int32_t stride, int32_t width, int32_t height,
    wui_tk_rect2i r, wui_tk_rect2i clip, uint32_t color, int alpha, uint8_t mode) {
    r = wui_tk_rect2i_intersect(r, clip);
    r = wui_tk_rect2i_intersect(r, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(r)) {
        return;
    }
    uint32_t a = alpha >= 0 ? (uint32_t)alpha : (color >> 24);
    color = (color & 0x00FFFFFFu) | (a << 24);
    for (int32_t y = r.y; y < r.y + r.height; y++) {
        uint32_t *row = px + (size_t)y * (size_t)stride;
        for (int32_t x = r.x; x < r.x + r.width; x++) {
            row[x] = px_blend_mode_word(mode, color, row[x]);
        }
    }
}

#define PX_RRECT_CORNER_CACHE_SLOTS 8u

struct px_rrect_corner_entry {
    int32_t radius;
    unsigned alpha;
    uint8_t cov[33][33];
    uint8_t full_end[33];
    uint8_t nz_end[33];
    uint8_t row_ready[33];
    bool valid;
};

struct px_rrect_corner_cache {
    struct px_rrect_corner_entry entries[PX_RRECT_CORNER_CACHE_SLOTS];
    uint32_t next;
};

static _Thread_local struct px_rrect_corner_cache g_px_rrect_cache_tls;

static inline struct px_rrect_corner_entry *px_rrect_corner_cache_get(
    struct px_rrect_corner_cache *c, int32_t radius, unsigned alpha) {
    for (uint32_t i = 0u; i < PX_RRECT_CORNER_CACHE_SLOTS; i++) {
        if (c->entries[i].valid && c->entries[i].radius == radius &&
            c->entries[i].alpha == alpha) {
            return &c->entries[i];
        }
    }
    uint32_t slot = c->next & (PX_RRECT_CORNER_CACHE_SLOTS - 1u);
    c->next = slot + 1u;
    struct px_rrect_corner_entry *e = &c->entries[slot];
    e->radius = radius;
    e->alpha = alpha;
    memset(e->row_ready, 0, (size_t)(radius + 1));
    e->valid = true;
    return e;
}

static inline uint8_t px_scale_cov(unsigned alpha, int cov) {
    return cov == 255 ? (uint8_t)alpha
                      : (uint8_t)px_div255_round(alpha * (unsigned)cov);
}

static WUI_TK_NOINLINE void px_blend_px_opaque_slow(
    struct px_text_lut_cache *lut_cache, uint32_t *dst, uint8_t a,
    uint32_t fg, uint32_t bg, int *fg_l, bool *have_fg_l,
    const uint32_t **lut_io, uint32_t *lut_bg_io,
    uint32_t *miss_bg_io, bool *have_miss_bg_io,
    struct wui_tk_blend_pair_ctx *pctx, bool *have_pctx) {
    if (!*have_pctx || pctx->bg != bg) {
        if (lut_cache && (!*have_miss_bg_io || bg != *miss_bg_io)) {
            const uint32_t *nlut = px_lut_lookup_alpha(lut_cache, fg, bg);
            if (nlut) {
                *lut_io = nlut;
                *lut_bg_io = bg;
                *dst = nlut[a];
                return;
            }
            *miss_bg_io = bg;
            *have_miss_bg_io = true;
        }
        if (!*have_fg_l) {
            *fg_l = (int)wui_tk_blend_lum16_raw(fg);
            *have_fg_l = true;
        }
        wui_tk_blend_pair_init_fg_lum(pctx, fg, *fg_l, bg);
        *have_pctx = true;
    }
    *dst = wui_tk_blend_pair_eval(pctx, a);
}

static inline WUI_TK_ALWAYS_INLINE void px_blend_px_opaque_cached(
    struct px_text_lut_cache *lut_cache, uint32_t *dst, uint8_t a,
    uint32_t fg, int *fg_l, bool *have_fg_l,
    const uint32_t **lut_io, uint32_t *lut_bg_io,
    uint32_t *miss_bg_io, bool *have_miss_bg_io,
    struct wui_tk_blend_pair_ctx *pctx, bool *have_pctx) {
    if (!a) {
        return;
    }
    if (a == 255u) {
        *dst = fg;
        return;
    }
    uint32_t bg = *dst;
    if (bg == fg) {
        return;
    }
    const uint32_t *lut = *lut_io;
    if (WUI_TK_EXPECT(lut && bg == *lut_bg_io, 1)) {
        *dst = lut[a];
        return;
    }
    px_blend_px_opaque_slow(
        lut_cache, dst, a, fg, bg, fg_l, have_fg_l,
        lut_io, lut_bg_io, miss_bg_io, have_miss_bg_io, pctx, have_pctx);
}

static inline void px_blend_any_small(
    struct px_text_lut_cache *lut_cache,
    uint32_t *dst, const uint8_t *cov, int32_t n,
    uint32_t fg, int fg_l,
    const uint32_t **lut_io, uint32_t *lut_bg_io,
    struct wui_tk_blend_pair_ctx *pctx, bool *have_pctx) {
    const uint32_t *lut = *lut_io;
    uint32_t lut_bg = *lut_bg_io;
    uint32_t miss_bg = 0u;
    bool have_miss_bg = false;
    bool have_fg_l = true;
    for (int32_t j = 0; j < n; j++) {
        px_blend_px_opaque_cached(
            lut_cache, &dst[j], cov[j], fg, &fg_l, &have_fg_l,
            &lut, &lut_bg, &miss_bg, &have_miss_bg, pctx, have_pctx);
    }
    *lut_io = lut;
    *lut_bg_io = lut_bg;
}

static WUI_TK_NOINLINE void px_paint_rounded_rect_large_row(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *lut_cache,
    uint32_t *row, int32_t y, wui_tk_rect2i r, int32_t radius,
    int32_t x0, int32_t left_end, int32_t band_start, int32_t band_end,
    int32_t right_start, int32_t x1, uint32_t color, uint32_t opaque, unsigned alpha,
    int *opaque_fg_l, bool *have_opaque_fg_l,
    const uint32_t **corner_lut, uint32_t *corner_lut_bg,
    struct wui_tk_blend_pair_ctx *corner_pctx, bool *have_corner_pctx,
    struct wui_tk_blend_rect_cache *rect_cache) {
    uint8_t cov[WUI_TK_CPU_CHUNK];
    if (!*have_opaque_fg_l) {
        *opaque_fg_l = (int)wui_tk_blend_lum16_raw(opaque);
        *have_opaque_fg_l = true;
    }
    for (int i = 0; i < 2; i++) {
        int32_t s = i ? right_start : x0;
        int32_t e = i ? x1 : left_end;
        while (s < e) {
            int32_t n = e - s < WUI_TK_CPU_CHUNK ? e - s : WUI_TK_CPU_CHUNK;
            for (int32_t j = 0; j < n; j++) {
                cov[j] = px_scale_cov(alpha, wui_tk_shape_rrect_cov(
                    (float)(s + j), (float)y, (float)r.x, (float)r.y,
                    (float)r.width, (float)r.height, (float)radius));
            }
            if (n <= 32) {
                px_blend_any_small(lut_cache, row + s, cov, n, opaque, *opaque_fg_l,
                                   corner_lut, corner_lut_bg, corner_pctx, have_corner_pctx);
            } else {
                k->blend_any(row + s, cov, n, opaque);
            }
            s += n;
        }
    }
    if (band_end > band_start) {
        px_blend_rect_row_cached(k, row + band_start, band_end - band_start,
                                 color, (uint8_t)alpha, rect_cache);
    }
}

static void px_paint_rounded_rect(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *lut_cache,
    struct px_rrect_corner_cache *rrect_cache, uint32_t *px, int32_t stride,
    int32_t width, int32_t height, wui_tk_rect2i r, int32_t radius,
    wui_tk_rect2i clip, uint32_t color) {
    if (radius <= 0) {
        px_paint_rect(k, px, stride, width, height, r, clip, color, -1);
        return;
    }
    wui_tk_rect2i visible = wui_tk_rect2i_intersect(r, clip);
    visible = wui_tk_rect2i_intersect(visible, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(visible)) {
        return;
    }
    unsigned alpha = color >> 24;
    if (!alpha) {
        return;
    }
    if (radius > r.width / 2) {
        radius = r.width / 2;
    }
    if (radius > r.height / 2) {
        radius = r.height / 2;
    }
    int64_t ctl_x = (int64_t)r.x + radius, ctl_y = (int64_t)r.y + radius;
    int64_t ctr_x = (int64_t)r.x + r.width - radius - 1;
    int64_t cbl_y = (int64_t)r.y + r.height - radius - 1;
    int32_t x0 = visible.x, x1 = visible.x + visible.width;
    int32_t left_end = px_clamp_i64_i32(ctl_x, x0, x1);
    int32_t band_start = px_clamp_i64_i32(ctl_x, x0, x1);
    int32_t band_end = px_clamp_i64_i32(ctr_x + 1, x0, x1);
    int64_t right_start64 = ctl_x > ctr_x + 1 ? ctl_x : ctr_x + 1;
    int32_t right_start = px_clamp_i64_i32(right_start64, x0, x1);
    uint32_t opaque = color | 0xFF000000u;
    int opaque_fg_l = 0;
    bool have_opaque_fg_l = false;
    const uint32_t *corner_lut = (lut_cache && lut_cache->alpha_lut && lut_cache->alpha_fg == opaque)
        ? lut_cache->alpha_lut
        : NULL;
    uint32_t corner_lut_bg = corner_lut ? lut_cache->alpha_bg : 0u;
    uint32_t corner_miss_bg = 0u;
    bool have_corner_miss_bg = false;
    struct wui_tk_blend_pair_ctx corner_pctx;
    bool have_corner_pctx = false;
    struct wui_tk_blend_rect_cache rect_cache;
    wui_tk_blend_rect_cache_init(&rect_cache);
    struct wui_tk_blend_rect_cache corner_rect_cache;
    wui_tk_blend_rect_cache_init(&corner_rect_cache);

    /* Integer coordinates within +-2^23 convert to float exactly, so corner coverage
     * depends only on (|dx|, |dy|) and is identical across all four symmetric quadrants. */
    const int64_t exact_lim = 1 << 23;
    bool use_corner_cache = radius <= 32 &&
        r.x >= -exact_lim && r.y >= -exact_lim &&
        (int64_t)r.x + r.width <= exact_lim && (int64_t)r.y + r.height <= exact_lim;
    struct px_rrect_corner_entry local_corner;
    struct px_rrect_corner_entry *corner_entry = NULL;
    if (use_corner_cache) {
        if (rrect_cache) {
            corner_entry = px_rrect_corner_cache_get(rrect_cache, radius, alpha);
        } else {
            memset(local_corner.row_ready, 0, (size_t)(radius + 1));
            corner_entry = &local_corner;
        }
    }

    int32_t y_end = visible.y + visible.height;
    int32_t y = visible.y;
    while (y < y_end) {
        if (y >= ctl_y && y <= cbl_y) {
            int64_t mid_end64 = cbl_y + 1 < y_end ? cbl_y + 1 : y_end;
            int32_t mid_h = (int32_t)(mid_end64 - y);
            px_blend_rect_2d(k, px + (size_t)y * (size_t)stride + x0, stride,
                             x1 - x0, mid_h, color, (uint8_t)alpha, &rect_cache);
            y += mid_h;
            continue;
        }
        uint32_t *row = px + (size_t)y * (size_t)stride;
        if (use_corner_cache) {
            int32_t dy_abs = (int32_t)(y < ctl_y ? ctl_y - y : y - cbl_y);
            if (!corner_entry->row_ready[dy_abs]) {
                float dyf = (float)dy_abs - 0.5f;
                float rf = (float)radius;
                uint8_t *crow_w = corner_entry->cov[dy_abs];
                crow_w[0] = (uint8_t)alpha;
                int32_t fe = 1;
                bool all_full = true;
                int32_t ne = 1;
                for (int32_t d = 1; d <= radius; d++) {
                    uint8_t cv = px_scale_cov(
                        alpha, wui_tk_shape_corner_cov((float)d - 0.5f, dyf, rf));
                    crow_w[d] = cv;
                    if (all_full) {
                        if (cv == (uint8_t)alpha) {
                            fe = d + 1;
                        } else {
                            all_full = false;
                        }
                    }
                    if (cv != 0u) {
                        ne = d + 1;
                    }
                }
                corner_entry->full_end[dy_abs] = (uint8_t)fe;
                corner_entry->nz_end[dy_abs] = (uint8_t)ne;
                corner_entry->row_ready[dy_abs] = 1u;
            }
            const uint8_t *crow = corner_entry->cov[dy_abs];
            int32_t fe = corner_entry->full_end[dy_abs];
            int32_t ne = corner_entry->nz_end[dy_abs];
            int64_t la0 = ctl_x - ne + 1;
            int64_t la1 = ctl_x - fe + 1;
            if (la0 < x0) la0 = x0;
            if (la1 > x1) la1 = x1;
            for (int32_t x = (int32_t)la0; x < (int32_t)la1; x++) {
                px_blend_px_opaque_cached(
                    lut_cache, &row[x], crow[ctl_x - x], opaque, &opaque_fg_l, &have_opaque_fg_l,
                    &corner_lut, &corner_lut_bg, &corner_miss_bg, &have_corner_miss_bg,
                    &corner_pctx, &have_corner_pctx);
            }
            if (alpha == 255u) {
                int64_t s0 = ctl_x - fe + 1;
                int64_t s1 = ctr_x + fe;
                if (s0 < x0) s0 = x0;
                if (s1 > x1) s1 = x1;
                if (s1 > s0) {
                    px_fill_span(k, row + s0, (int32_t)(s1 - s0), opaque);
                }
            } else {
                int64_t ls0 = ctl_x - fe + 1;
                if (ls0 < x0) ls0 = x0;
                if (left_end > ls0) {
                    px_blend_rect_row_cached(k, row + ls0, (int32_t)(left_end - ls0),
                                             opaque, (uint8_t)alpha, &corner_rect_cache);
                }
                if (band_end > band_start) {
                    px_blend_rect_row_cached(k, row + band_start, band_end - band_start,
                                             color, (uint8_t)alpha, &rect_cache);
                }
                int64_t rs1 = ctr_x + fe;
                if (rs1 > x1) rs1 = x1;
                if (rs1 > right_start) {
                    px_blend_rect_row_cached(k, row + right_start, (int32_t)(rs1 - right_start),
                                             opaque, (uint8_t)alpha, &corner_rect_cache);
                }
            }
            int64_t ra0 = ctr_x + fe;
            int64_t ra1 = ctr_x + ne;
            if (ra0 < x0) ra0 = x0;
            if (ra1 > x1) ra1 = x1;
            for (int32_t x = (int32_t)ra0; x < (int32_t)ra1; x++) {
                px_blend_px_opaque_cached(
                    lut_cache, &row[x], crow[x - ctr_x], opaque, &opaque_fg_l, &have_opaque_fg_l,
                    &corner_lut, &corner_lut_bg, &corner_miss_bg, &have_corner_miss_bg,
                    &corner_pctx, &have_corner_pctx);
            }
            y++;
            continue;
        }
        px_paint_rounded_rect_large_row(
            k, lut_cache, row, y, r, radius,
            x0, left_end, band_start, band_end, right_start, x1,
            color, opaque, alpha, &opaque_fg_l, &have_opaque_fg_l,
            &corner_lut, &corner_lut_bg, &corner_pctx, &have_corner_pctx, &rect_cache);
        y++;
    }
}

static void px_paint_rounded_rect_stroke(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *lut_cache,
    struct px_rrect_corner_cache *rrect_cache, uint32_t *px, int32_t stride,
    int32_t width, int32_t height, wui_tk_rect2i r, int32_t radius, int32_t stroke,
    wui_tk_rect2i clip, uint32_t color) {
    if (stroke <= 0) {
        return;
    }
    if (radius <= 0) {
        px_paint_rect(k, px, stride, width, height, r, clip, color, -1);
        return;
    }
    wui_tk_rect2i inner = wui_tk_rect2i_inset(r, stroke);
    if (wui_tk_rect2i_is_empty(inner)) {
        px_paint_rounded_rect(k, lut_cache, rrect_cache, px, stride, width, height,
                              r, radius, clip, color);
        return;
    }
    wui_tk_rect2i visible = wui_tk_rect2i_intersect(r, clip);
    visible = wui_tk_rect2i_intersect(visible, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(visible)) {
        return;
    }
    unsigned alpha = color >> 24;
    if (!alpha) {
        return;
    }
    if (radius > r.width / 2) {
        radius = r.width / 2;
    }
    if (radius > r.height / 2) {
        radius = r.height / 2;
    }
    int32_t corner_h = radius > stroke ? radius : stroke;
    int32_t x0 = visible.x;
    int32_t x1 = visible.x + visible.width;
    int32_t y_end = visible.y + visible.height;
    int64_t mid_y0 = (int64_t)r.y + corner_h;
    int64_t mid_y1 = (int64_t)r.y + r.height - corner_h;
    int64_t left_x1 = (int64_t)r.x + stroke;
    int64_t right_x0 = (int64_t)r.x + r.width - stroke;
    int32_t l_s = x0;
    int32_t l_e = px_clamp_i64_i32(left_x1, x0, x1);
    int32_t r_s = px_clamp_i64_i32(right_x0, x0, x1);
    int32_t r_e = x1;
    uint32_t opaque = color | 0xFF000000u;
    int opaque_fg_l = (int)wui_tk_blend_lum16_raw(opaque);
    const uint32_t *corner_lut = (lut_cache && lut_cache->alpha_lut && lut_cache->alpha_fg == opaque)
        ? lut_cache->alpha_lut
        : NULL;
    uint32_t corner_lut_bg = corner_lut ? lut_cache->alpha_bg : 0u;
    struct wui_tk_blend_pair_ctx corner_pctx;
    bool have_corner_pctx = false;
    struct wui_tk_blend_rect_cache rect_cache;
    wui_tk_blend_rect_cache_init(&rect_cache);
    uint8_t cov[WUI_TK_CPU_CHUNK];

    int32_t y = visible.y;
    while (y < y_end) {
        if (y >= mid_y0 && y < mid_y1) {
            int64_t stop = mid_y1 < y_end ? mid_y1 : y_end;
            int32_t mh = (int32_t)(stop - y);
            if (l_e > l_s) {
                px_blend_rect_2d(k, px + (size_t)y * (size_t)stride + l_s, stride,
                                 l_e - l_s, mh, color, (uint8_t)alpha, &rect_cache);
            }
            if (r_e > r_s) {
                px_blend_rect_2d(k, px + (size_t)y * (size_t)stride + r_s, stride,
                                 r_e - r_s, mh, color, (uint8_t)alpha, &rect_cache);
            }
            y += mh;
            continue;
        }
        uint32_t *row = px + (size_t)y * (size_t)stride;
        for (int32_t s = x0; s < x1;) {
            int32_t n = x1 - s < WUI_TK_CPU_CHUNK ? x1 - s : WUI_TK_CPU_CHUNK;
            bool any = false;
            for (int32_t j = 0; j < n; j++) {
                int c = wui_tk_shape_rrect_ring_cov(
                    (float)(s + j), (float)y, (float)r.x, (float)r.y,
                    (float)r.width, (float)r.height, (float)radius, (float)stroke);
                cov[j] = c > 0 ? px_scale_cov(alpha, c) : 0u;
                if (cov[j]) {
                    any = true;
                }
            }
            if (any) {
                if (n <= 32) {
                    px_blend_any_small(lut_cache, row + s, cov, n, opaque, opaque_fg_l,
                                       &corner_lut, &corner_lut_bg,
                                       &corner_pctx, &have_corner_pctx);
                } else {
                    k->blend_any(row + s, cov, n, opaque);
                }
            }
            s += n;
        }
        y++;
    }
}

static void px_paint_circle(
    const struct wui_tk_render_kernels *k, uint32_t *px, int32_t stride,
    int32_t width, int32_t height, wui_tk_rect2i bounds, int32_t radius,
    wui_tk_rect2i clip, uint32_t color, uint8_t alpha) {
    if (radius <= 0 || !alpha) {
        return;
    }
    wui_tk_rect2i visible = wui_tk_rect2i_intersect(bounds, clip);
    visible = wui_tk_rect2i_intersect(visible, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(visible)) {
        return;
    }
    float cx = (float)bounds.x + (float)radius - 0.5f;
    float cy = (float)bounds.y + (float)radius - 0.5f;
    uint32_t opaque = color | 0xFF000000u;
    uint8_t cov[WUI_TK_CPU_CHUNK];
    for (int32_t y = visible.y; y < visible.y + visible.height; y++) {
        uint32_t *row = px + (size_t)y * (size_t)stride;
        for (int32_t s = visible.x; s < visible.x + visible.width;) {
            int32_t n = (visible.x + visible.width) - s < WUI_TK_CPU_CHUNK
                ? (visible.x + visible.width) - s
                : WUI_TK_CPU_CHUNK;
            for (int32_t j = 0; j < n; j++) {
                cov[j] = px_scale_cov(alpha, wui_tk_shape_circle_cov(
                    (float)(s + j), (float)y, cx, cy, (float)radius));
            }
            k->blend_any(row + s, cov, n, opaque);
            s += n;
        }
    }
}

static void px_paint_shadow(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *lut_cache,
    uint32_t *px, int32_t stride,
    int32_t width, int32_t height, wui_tk_rect2i painted, int32_t radius,
    int32_t blur, wui_tk_rect2i clip, uint32_t color) {
    uint8_t base = (uint8_t)(color >> 24);
    int32_t extent = wui_tk_shadow_extent(blur);
    if (!base || extent <= 0) {
        return;
    }
    wui_tk_rect2i box = wui_tk_rect2i_inset(painted, extent);
    if (wui_tk_rect2i_is_empty(box)) {
        return;
    }
    wui_tk_rect2i visible = wui_tk_rect2i_intersect(painted, clip);
    visible = wui_tk_rect2i_intersect(visible, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(visible)) {
        return;
    }
    uint32_t opaque = color | 0xFF000000u;
    const uint32_t *lut = (lut_cache && lut_cache->alpha_lut && lut_cache->alpha_fg == opaque)
        ? lut_cache->alpha_lut
        : NULL;
    uint32_t lut_bg = lut ? lut_cache->alpha_bg : 0u;
    uint8_t cov[WUI_TK_CPU_CHUNK];
    for (int32_t y = visible.y; y < visible.y + visible.height; y++) {
        uint32_t *row = px + (size_t)y * (size_t)stride;
        for (int32_t s = visible.x; s < visible.x + visible.width;) {
            int32_t n = (visible.x + visible.width) - s < WUI_TK_CPU_CHUNK
                ? (visible.x + visible.width) - s
                : WUI_TK_CPU_CHUNK;
            wui_tk_shadow_box_row(box, radius, blur, y, s, n, cov);
            bool any = false;
            if (base != 255u) {
                int32_t j = 0;
#if defined(WUI_TK_KERNEL_NEON)
                if (k->isa == WUI_TK_ISA_NEON) {
                    uint8x8_t vbase = vdup_n_u8(base);
                    uint16x8_t v128 = vdupq_n_u16(128u);
                    uint8x16_t vacc = vdupq_n_u8(0u);
                    for (; j + 16 <= n; j += 16) {
                        uint8x16_t v = vld1q_u8(cov + j);
                        uint16x8_t u0 = vmlal_u8(v128, vget_low_u8(v), vbase);
                        uint16x8_t u1 = vmlal_high_u8(v128, v, vdupq_n_u8(base));
                        uint8x8_t r0 = vshrn_n_u16(vaddq_u16(u0, vshrq_n_u16(u0, 8)), 8);
                        uint8x8_t r1 = vshrn_n_u16(vaddq_u16(u1, vshrq_n_u16(u1, 8)), 8);
                        uint8x16_t res = vcombine_u8(r0, r1);
                        vst1q_u8(cov + j, res);
                        vacc = vorrq_u8(vacc, res);
                    }
                    if (vmaxvq_u8(vacc) != 0u) {
                        any = true;
                    }
                }
#endif
                for (; j < n; j++) {
                    uint8_t sc = px_scale_cov(base, cov[j]);
                    cov[j] = sc;
                    if (sc) {
                        any = true;
                    }
                }
            } else {
                int32_t j = 0;
#if defined(WUI_TK_KERNEL_NEON)
                if (k->isa == WUI_TK_ISA_NEON) {
                    uint8x16_t vacc = vdupq_n_u8(0u);
                    for (; j + 16 <= n; j += 16) {
                        vacc = vorrq_u8(vacc, vld1q_u8(cov + j));
                    }
                    if (vmaxvq_u8(vacc) != 0u) {
                        any = true;
                    }
                }
#endif
                for (; !any && j < n; j++) {
                    if (cov[j]) {
                        any = true;
                    }
                }
            }
            if (any) {
                uint32_t *dst = row + s;
                if (px_uniform(dst, n)) {
                    uint32_t bg = dst[0];
                    if (bg == opaque) {
                        s += n;
                        continue;
                    }
                    if (!lut || bg != lut_bg) {
                        if (lut_cache) {
                            const uint32_t *nlut = px_lut_lookup_alpha(lut_cache, opaque, bg);
                            if (nlut) {
                                lut = nlut;
                                lut_bg = bg;
                            }
                        }
                    }
                    if (lut && bg == lut_bg) {
                        px_compose_alpha_lut_inline(k, dst, cov, n, lut);
                        s += n;
                        continue;
                    }
                }
                k->blend_any(dst, cov, n, opaque);
            }
            s += n;
        }
    }
}

static bool px_polygon_inside(const wui_tk_vec2f *p, int n, float x, float y) {
    bool inside = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        if ((p[i].y > y) != (p[j].y > y)) {
            float cross = (p[j].x - p[i].x) * (y - p[i].y) / (p[j].y - p[i].y) + p[i].x;
            if (x < cross) {
                inside = !inside;
            }
        }
    }
    return inside;
}

static float px_segment_distance2(wui_tk_vec2f a, wui_tk_vec2f b, float x, float y) {
    float vx = b.x - a.x, vy = b.y - a.y;
    float wx = x - a.x, wy = y - a.y;
    float len = vx * vx + vy * vy;
    float t = clampf01(len > 0.0f ? (wx * vx + wy * vy) / len : 0.0f);
    float dx = wx - t * vx, dy = wy - t * vy;
    return dx * dx + dy * dy;
}

static uint32_t px_gradient_color(const wui_tk_scene_op *op, float x, float y) {
    float t;
    if (op->kind == WUI_TK_OP_RADIAL_GRADIENT) {
        float dx = x - op->param0, dy = y - op->param1;
        float radius = op->param2;
        t = radius > 0.0f ? sqrtf(dx * dx + dy * dy) / radius : 1.0f;
    } else {
        float vx = op->param2 - op->param0, vy = op->param3 - op->param1;
        float len = vx * vx + vy * vy;
        t = len > 0.0f ? ((x - op->param0) * vx + (y - op->param1) * vy) / len : 0.0f;
    }
    t = clampf01(t);
    uint32_t c0 = wui_tk_color_to_argb32(op->color0);
    uint32_t c1 = wui_tk_color_to_argb32(op->color1);
    unsigned q = (unsigned)(t * 255.0f + 0.5f);
    unsigned iq = 255u - q;
    unsigned r = px_div255_round(((c0 >> 16) & 0xFFu) * iq + ((c1 >> 16) & 0xFFu) * q);
    unsigned g = px_div255_round(((c0 >> 8) & 0xFFu) * iq + ((c1 >> 8) & 0xFFu) * q);
    unsigned b = px_div255_round((c0 & 0xFFu) * iq + (c1 & 0xFFu) * q);
    unsigned a = px_div255_round(((c0 >> 24) & 0xFFu) * iq + ((c1 >> 24) & 0xFFu) * q);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void px_paint_float_op(
    uint32_t *px, int32_t stride, int32_t width, int32_t height,
    const wui_tk_scene *s, const wui_tk_scene_op *op, wui_tk_rect2i clip) {
    wui_tk_xform xf = (op->xform_slot < s->xform_count)
        ? s->xforms[op->xform_slot]
        : wui_tk_xform_identity();
    bool is_path = (op->kind == WUI_TK_OP_PATH);
    bool is_grad = (op->kind == WUI_TK_OP_LINEAR_GRADIENT ||
                    op->kind == WUI_TK_OP_RADIAL_GRADIENT);
    bool is_rect_f = (op->kind == WUI_TK_OP_RECT && (op->flags & WUI_TK_OP_FLAG_RECT_F) != 0u);
    if (!is_path && !is_grad && !is_rect_f) {
        return;
    }

    wui_tk_rect2i r = wui_tk_rect2i_intersect(op->bounds_px, clip);
    r = wui_tk_rect2i_intersect(r, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(r)) {
        return;
    }

    wui_tk_vec2f pts[64], corners[4];
    wui_tk_vec2f *p = pts;
    bool heap = false;
    int n = 0;
    bool filled = true;
    bool closed = true;
    float half = op->stroke_width > 0.0f ? op->stroke_width * 0.5f : 0.5f;

    if (is_path) {
        if (!op->data_count || op->data_offset > s->point_count ||
            op->data_count > s->point_count - op->data_offset) {
            return;
        }
        n = (int)op->data_count;
        if (n > (int)(sizeof(pts) / sizeof(pts[0]))) {
            p = (wui_tk_vec2f *)malloc((size_t)n * sizeof(*p));
            if (!p) {
                return;
            }
            heap = true;
        }
        for (int i = 0; i < n; i++) {
            p[i] = wui_tk_xform_apply(xf, s->points[op->data_offset + (uint32_t)i]);
        }
        filled = (op->flags & WUI_TK_OP_FLAG_PATH_FILLED) != 0u;
        closed = (op->flags & WUI_TK_OP_FLAG_PATH_CLOSED) != 0u || filled;
    } else {
        wui_tk_rect2f br = op->bounds;
        wui_tk_vec2f quad[4] = {
            wui_tk_vec2f_make(br.x, br.y),
            wui_tk_vec2f_make(br.x + br.width, br.y),
            wui_tk_vec2f_make(br.x + br.width, br.y + br.height),
            wui_tk_vec2f_make(br.x, br.y + br.height),
        };
        for (int i = 0; i < 4; i++) {
            corners[i] = wui_tk_xform_apply(xf, quad[i]);
        }
        p = corners;
        n = 4;
    }

    /* Straight-alpha wui_tk_color matches integer WUI_TK_OP_RECT and both GPU shaders when
     * op->blend is WUI_TK_BLEND_PREMUL. */
    uint8_t blend_mode = (op->blend == WUI_TK_BLEND_PREMUL)
        ? (uint8_t)WUI_TK_BLEND_ALPHA
        : op->blend;
    float fade_op = xf.fade > 0.0f ? clampf01(wui_tk_xform_opacity(xf)) : 1.0f;
    uint32_t solid_color = wui_tk_color_to_argb32(op->color0);
    if (xf.fade > 0.0f) {
        uint32_t a = (uint32_t)lroundf((float)(solid_color >> 24) * fade_op);
        solid_color = (solid_color & 0x00FFFFFFu) | (a << 24);
    }
    float max_d = half + 0.5f;
    float max_d2 = max_d * max_d;
    int segments = closed ? n : n - 1;

    struct px_seg {
        float ax, ay, vx, vy, len;
        float min_x, max_x, min_y, max_y;
    } segs[64];
    bool use_segs = !filled && segments > 0 && segments <= 64;
    if (use_segs) {
        for (int i = 0; i < segments; i++) {
            wui_tk_vec2f a = p[i];
            wui_tk_vec2f b = p[(i + 1) % n];
            float vx = b.x - a.x;
            float vy = b.y - a.y;
            float lo_x = a.x < b.x ? a.x : b.x;
            float hi_x = a.x > b.x ? a.x : b.x;
            float lo_y = a.y < b.y ? a.y : b.y;
            float hi_y = a.y > b.y ? a.y : b.y;
            segs[i] = (struct px_seg){
                .ax = a.x, .ay = a.y, .vx = vx, .vy = vy,
                .len = vx * vx + vy * vy,
                .min_x = lo_x - max_d, .max_x = hi_x + max_d,
                .min_y = lo_y - max_d, .max_y = hi_y + max_d,
            };
        }
    }

    for (int32_t y = r.y; y < r.y + r.height; y++) {
        float fy = (float)y + 0.5f;
        uint32_t *row = px + (size_t)y * (size_t)stride + r.x;
        for (int32_t x = 0; x < r.width; x++) {
            float fx = (float)(r.x + x) + 0.5f;
            uint8_t c;
            if (filled) {
                c = px_polygon_inside(p, n, fx, fy) ? 255u : 0u;
            } else if (use_segs) {
                float min_d2 = max_d2;
                for (int i = 0; i < segments; i++) {
                    const struct px_seg *sg = &segs[i];
                    if (fy < sg->min_y || fy > sg->max_y || fx < sg->min_x || fx > sg->max_x) {
                        continue;
                    }
                    float wx = fx - sg->ax;
                    float wy = fy - sg->ay;
                    float t = clampf01(sg->len > 0.0f ? (wx * sg->vx + wy * sg->vy) / sg->len : 0.0f);
                    float dx = wx - t * sg->vx;
                    float dy = wy - t * sg->vy;
                    float d2 = dx * dx + dy * dy;
                    if (d2 < min_d2) {
                        min_d2 = d2;
                    }
                }
                c = (min_d2 >= max_d2) ? 0u : quantize_cov_f(clampf01(max_d - sqrtf(min_d2)));
            } else {
                float min_d2 = max_d2;
                for (int i = 0; i < segments; i++) {
                    wui_tk_vec2f a = p[i];
                    wui_tk_vec2f b = p[(i + 1) % n];
                    float d2 = px_segment_distance2(a, b, fx, fy);
                    if (d2 < min_d2) {
                        min_d2 = d2;
                    }
                }
                c = (min_d2 >= max_d2) ? 0u : quantize_cov_f(clampf01(max_d - sqrtf(min_d2)));
            }
            if (!c) {
                continue;
            }
            uint32_t color = is_grad ? px_gradient_color(op, fx, fy) : solid_color;
            if (is_grad && xf.fade > 0.0f) {
                uint32_t a = (uint32_t)lroundf((float)(color >> 24) * fade_op);
                color = (color & 0x00FFFFFFu) | (a << 24);
            }
            if (c < 255u) {
                uint32_t sa = px_div255_round((color >> 24) * (uint32_t)c);
                color = (color & 0x00FFFFFFu) | (sa << 24);
            }
            row[x] = px_blend_mode_word(blend_mode, color, row[x]);
        }
    }
    if (heap) {
        free(p);
    }
}

static inline uint8_t px_scale_opacity(uint8_t c, unsigned opacity) {
    return (uint8_t)px_div255_round((unsigned)c * opacity);
}

static inline bool px_glyph_row_bounds_wide(
    const wui_tk_glyph *g, int32_t y, int32_t off, int32_t n,
    int32_t *out_lo, int32_t *out_hi) {
    const uint64_t *mw = wui_tk_glyph_mask(g, y);
    int32_t end = off + n;
    int32_t w0 = off >> 6;
    int32_t w1 = (end - 1) >> 6;
    int32_t lo = -1;
    int32_t hi = -1;
    for (int32_t w = w0; w <= w1; w++) {
        uint64_t m = mw[w];
        if (!m) {
            continue;
        }
        int32_t base = w << 6;
        if (w == w0) {
            int32_t bit = off - base;
            if (bit > 0) {
                m &= (~UINT64_C(0) << bit);
            }
        }
        if (w == w1) {
            int32_t bits = end - base;
            if (bits < 64) {
                m &= (UINT64_C(1) << bits) - 1u;
            }
        }
        if (!m) {
            continue;
        }
        if (lo < 0) {
            lo = base + wui_tk_trailing_zeros64(m);
        }
        hi = base + (64 - wui_tk_leading_zeros64(m));
    }
    if (lo < 0) {
        return false;
    }
    *out_lo = lo;
    *out_hi = hi;
    return true;
}

struct px_glyph_blend_state {
    const uint32_t *lut;
    uint32_t lut_bg;
    uint32_t miss_bg;
    bool have_miss_bg;
    struct wui_tk_blend_pair_ctx pctx;
    bool have_pctx;
    int fg_l;
    bool have_fg_l;
};

static WUI_TK_NOINLINE void px_paint_glyph_color(
    const struct wui_tk_render_kernels *k, uint32_t *px, int32_t stride,
    int64_t sx, int32_t y0, int32_t off, int32_t n, int32_t y_start, int32_t y_end,
    const wui_tk_glyph *g, bool has_single_mask, bool has_wide_mask, uint64_t vis_mask) {
    for (int32_t y = y_start; y < y_end; y++) {
        int32_t lo = off;
        int32_t hi = off + n;
        if (has_single_mask) {
            uint64_t m = g->row_masks[y] & vis_mask;
            if (!m) {
                continue;
            }
            lo = wui_tk_trailing_zeros64(m);
            hi = 64 - wui_tk_leading_zeros64(m);
        } else if (has_wide_mask) {
            if (!px_glyph_row_bounds_wide(g, y, off, n, &lo, &hi)) {
                continue;
            }
        }
        uint32_t *row = px + (size_t)((int64_t)y0 + y) * (size_t)stride + (sx + (lo - off));
        k->compose_color(row, g->color + (size_t)y * (size_t)g->width + lo, hi - lo, false);
    }
}

static WUI_TK_NOINLINE void px_paint_glyph_subpx(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *lut_cache,
    uint32_t *px, int32_t stride, int64_t sx, int32_t y0, int32_t off, int32_t n,
    int32_t y_start, int32_t y_end, const wui_tk_glyph *g, uint32_t fg,
    bool has_single_mask, bool has_wide_mask, uint64_t vis_mask) {
    for (int32_t y = y_start; y < y_end; y++) {
        int32_t lo = off;
        int32_t hi = off + n;
        if (has_single_mask) {
            uint64_t m = g->row_masks[y] & vis_mask;
            if (!m) {
                continue;
            }
            lo = wui_tk_trailing_zeros64(m);
            hi = 64 - wui_tk_leading_zeros64(m);
        } else if (has_wide_mask) {
            if (!px_glyph_row_bounds_wide(g, y, off, n, &lo, &hi)) {
                continue;
            }
        }
        uint32_t *row = px + (size_t)((int64_t)y0 + y) * (size_t)stride + (sx + (lo - off));
        px_blend_subpx_span(k, lut_cache, row, g->subpx[y] + (size_t)lo * 3u, hi - lo, fg);
    }
}

static WUI_TK_NOINLINE void px_paint_glyph_faded(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *lut_cache,
    uint32_t *px, int32_t stride, int64_t sx, int32_t y0, int32_t off, int32_t n,
    int32_t y_start, int32_t y_end, const wui_tk_glyph *g, uint32_t fg,
    unsigned opacity, bool subpx,
    bool has_single_mask, bool has_wide_mask, uint64_t vis_mask) {
    int32_t cstride = subpx ? 3 : 1;
    uint8_t buf[WUI_TK_CPU_CHUNK * 3];
    for (int32_t y = y_start; y < y_end; y++) {
        int32_t lo = off;
        int32_t hi = off + n;
        if (has_single_mask) {
            uint64_t m = g->row_masks[y] & vis_mask;
            if (!m) {
                continue;
            }
            lo = wui_tk_trailing_zeros64(m);
            hi = 64 - wui_tk_leading_zeros64(m);
        } else if (has_wide_mask) {
            if (!px_glyph_row_bounds_wide(g, y, off, n, &lo, &hi)) {
                continue;
            }
        }
        int32_t trim_n = hi - lo;
        uint32_t *row = px + (size_t)((int64_t)y0 + y) * (size_t)stride + (sx + (lo - off));
        const uint8_t *src = (subpx ? g->subpx[y] : g->alpha[y]) + (size_t)lo * (size_t)cstride;
        for (int32_t s = 0; s < trim_n; s += WUI_TK_CPU_CHUNK) {
            int32_t m = trim_n - s < WUI_TK_CPU_CHUNK ? trim_n - s : WUI_TK_CPU_CHUNK;
            for (int32_t j = 0; j < m * cstride; j++) {
                buf[j] = px_scale_opacity(src[(size_t)s * (size_t)cstride + (size_t)j], opacity);
            }
            if (subpx) {
                px_blend_subpx_span(k, lut_cache, row + s, buf, m, fg);
            } else {
                px_blend_alpha_span(k, lut_cache, row + s, buf, m, fg);
            }
        }
    }
}

static WUI_TK_NOINLINE void px_glyph_blend_unpromoted_uniform(
    const struct wui_tk_render_kernels *k, struct px_glyph_blend_state *st,
    uint32_t *row, const uint8_t *src, int32_t n, uint32_t fg, uint32_t bg) {
    if (!st->have_pctx || st->pctx.bg != bg) {
        if (!st->have_fg_l) {
            st->fg_l = (int)wui_tk_blend_lum16_raw(fg);
            st->have_fg_l = true;
        }
        wui_tk_blend_pair_init_fg_lum(&st->pctx, fg, st->fg_l, bg);
        st->have_pctx = true;
    }
#if defined(WUI_TK_KERNEL_NEON)
    if (k->isa == WUI_TK_ISA_NEON) {
        wui_tk_blend_const_bg_neon(row, src, n, &st->pctx, false);
        return;
    }
#endif
    (void)k;
    wui_tk_blend_const_bg_scalar(row, src, n, &st->pctx, false);
}

static void px_paint_glyph(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *lut_cache,
    struct px_glyph_blend_state *st,
    uint32_t *px, int32_t stride, int32_t width, int32_t height,
    int32_t x0, int32_t y0, const wui_tk_glyph *g, uint32_t fg,
    int32_t cell_h, int32_t glyph_rows, wui_tk_rect2i clip) {
    if (!g || !g->width || cell_h <= 0) {
        return;
    }
    bool subpx = g->has_subpx_ink && g->subpx;
    if (!subpx && !g->alpha && !(g->has_color && g->color)) {
        return;
    }
    int64_t gx = (int64_t)x0 + g->x_offset;
    int64_t sx = gx > clip.x ? gx : clip.x;
    int64_t ex = gx + g->width;
    if (ex > (int64_t)clip.x + clip.width) ex = (int64_t)clip.x + clip.width;
    if (ex > width) ex = width;
    if (sx < 0) sx = 0;
    if (sx >= ex) {
        return;
    }
    int32_t n = (int32_t)(ex - sx);
    int32_t off = (int32_t)(sx - gx);
    int32_t max_y = cell_h < glyph_rows ? cell_h : glyph_rows;
    if (g->height > 0 && (int32_t)g->height < max_y) {
        max_y = (int32_t)g->height;
    }
    int64_t clip_y0 = clip.y > 0 ? clip.y : 0;
    int64_t clip_y1 = (int64_t)clip.y + clip.height;
    if (clip_y1 > height) clip_y1 = height;
    int64_t y_start64 = clip_y0 - (int64_t)y0;
    if (y_start64 < 0) y_start64 = 0;
    int64_t y_end64 = clip_y1 - (int64_t)y0;
    if (y_end64 > max_y) y_end64 = max_y;
    if (y_start64 >= y_end64) {
        return;
    }
    int32_t y_start = (int32_t)y_start64;
    int32_t y_end = (int32_t)y_end64;

    bool has_single_mask = g->row_masks != NULL && g->mask_words == 1u;
    bool has_wide_mask = g->row_masks != NULL && g->mask_words > 1u;
    uint64_t vis_mask = (has_single_mask && n < 64)
        ? (((UINT64_C(1) << n) - 1u) << off)
        : ~UINT64_C(0);

    if (WUI_TK_EXPECT(g->has_color && g->color, 0)) {
        px_paint_glyph_color(
            k, px, stride, sx, y0, off, n, y_start, y_end, g,
            has_single_mask, has_wide_mask, vis_mask);
        return;
    }
    unsigned opacity = fg >> 24;
    if (!opacity) {
        return;
    }
    if (WUI_TK_EXPECT(opacity != 255u, 0)) {
        px_paint_glyph_faded(
            k, lut_cache, px, stride, sx, y0, off, n, y_start, y_end, g, fg,
            opacity, subpx, has_single_mask, has_wide_mask, vis_mask);
        return;
    }
    if (WUI_TK_EXPECT(subpx, 0)) {
        px_paint_glyph_subpx(
            k, lut_cache, px, stride, sx, y0, off, n, y_start, y_end, g, fg,
            has_single_mask, has_wide_mask, vis_mask);
        return;
    }

    st->have_miss_bg = false;
    for (int32_t y = y_start; y < y_end; y++) {
        int32_t lo = off;
        int32_t hi = off + n;
        if (has_single_mask) {
            uint64_t m = g->row_masks[y] & vis_mask;
            if (!m) {
                continue;
            }
            lo = wui_tk_trailing_zeros64(m);
            hi = 64 - wui_tk_leading_zeros64(m);
        } else if (has_wide_mask) {
            if (!px_glyph_row_bounds_wide(g, y, off, n, &lo, &hi)) {
                continue;
            }
        }
        int32_t trim_n = hi - lo;
        uint32_t *row = px + (size_t)((int64_t)y0 + y) * (size_t)stride + (sx + (lo - off));
        const uint8_t *src = g->alpha[y] + lo;
        if (px_uniform(row, trim_n)) {
            uint32_t bg = row[0];
            if (bg == fg) {
                continue;
            }
            if (st->lut && bg == st->lut_bg) {
                px_compose_alpha_lut_inline(k, row, src, trim_n, st->lut);
                continue;
            }
            if (!st->have_miss_bg || bg != st->miss_bg) {
                const uint32_t *nlut = px_lut_lookup_alpha(lut_cache, fg, bg);
                if (nlut) {
                    st->lut = nlut;
                    st->lut_bg = bg;
                    px_compose_alpha_lut_inline(k, row, src, trim_n, nlut);
                    continue;
                }
                st->miss_bg = bg;
                st->have_miss_bg = true;
            }
            px_glyph_blend_unpromoted_uniform(k, st, row, src, trim_n, fg, bg);
            continue;
        }
        if (trim_n <= 32) {
            for (int32_t j = 0; j < trim_n; j++) {
                px_blend_px_opaque_cached(
                    lut_cache, &row[j], src[j], fg, &st->fg_l, &st->have_fg_l,
                    &st->lut, &st->lut_bg, &st->miss_bg, &st->have_miss_bg,
                    &st->pctx, &st->have_pctx);
            }
            continue;
        }
        k->blend_any(row, src, trim_n, fg);
    }
}

static void px_paint_text(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *lut_cache,
    wui_tk_font_instance *fi, uint32_t *px, int32_t stride,
    int32_t width, int32_t height, const wui_tk_scene *s,
    const wui_tk_scene_op *op, wui_tk_rect2i text_clip) {
    if (!fi || op->grid_text.advance <= 0 || op->grid_text.cell_h <= 0) {
        return;
    }
    wui_tk_str text = wui_tk_scene_op_text(s, op);
    if (wui_tk_str_is_empty(text) || wui_tk_rect2i_is_empty(text_clip)) {
        return;
    }
    int32_t glyph_rows = (int32_t)wui_tk_font_instance_metrics(fi)->cell_h;
    uint16_t flags = wui_tk_font_style_of_grid_text(op->grid_text.flags);
    uint32_t fg = wui_tk_color_to_argb32(op->color0);
    struct px_glyph_blend_state st;
    st.lut = (lut_cache->alpha_lut && lut_cache->alpha_fg == fg) ? lut_cache->alpha_lut : NULL;
    st.lut_bg = st.lut ? lut_cache->alpha_bg : 0u;
    st.miss_bg = 0u;
    st.have_miss_bg = false;
    st.have_pctx = false;
    st.fg_l = 0;
    st.have_fg_l = false;
    int64_t tx = op->bounds_px.x;
    int64_t clip_right = (int64_t)text_clip.x + text_clip.width + 128;
    for (size_t i = 0u; i < text.len;) {
        uint32_t cp = 0u;
        int32_t cells = 1;
        uint8_t b0 = (uint8_t)text.data[i];
        if (b0 >= 0x20u && b0 <= 0x7Eu) {
            cp = b0;
            i++;
        } else {
            int adv = wui_tk_utf8_run_next(
                wui_tk_str_from(text.data + i, text.len - i), &cp, &cells);
            if (adv <= 0) {
                break;
            }
            i += (size_t)adv;
        }
        if (tx + 382 > text_clip.x) {
            const wui_tk_glyph *g = wui_tk_glyph_cache_fetch(fi, cp, flags);
            int32_t gx = tx > INT32_MAX ? INT32_MAX : (tx < INT32_MIN ? INT32_MIN : (int32_t)tx);
            px_paint_glyph(k, lut_cache, &st, px, stride, width, height, gx, op->bounds_px.y,
                           g, fg, op->grid_text.cell_h, glyph_rows, text_clip);
        }
        tx += (int64_t)cells * op->grid_text.advance;
        if (tx >= clip_right) {
            break;
        }
    }
}

/* Converts a straight-alpha RGBA8 texel to a premultiplied 0xAARRGGBB word whose alpha is
 * scaled by opacity. */
static inline uint32_t px_premul_rgba8(const uint8_t *p, unsigned opacity) {
    unsigned a = px_div255_round((unsigned)p[3] * opacity);
    unsigned r = px_div255_round((unsigned)p[0] * a);
    unsigned g = px_div255_round((unsigned)p[1] * a);
    unsigned b = px_div255_round((unsigned)p[2] * a);
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

#if defined(WUI_TK_KERNEL_X86)
/* Returns the number of complete rows painted before a background change. The
 * clip can end at the last texel or pixel, so mask both loads and the store. */
WUI_TK_TARGET_AVX512
static int px_alpha_rows_avx512(
    uint32_t *dst, size_t dst_stride, const uint8_t *cov, size_t cov_stride, int width, int height,
    struct px_text_lut_cache *cache, uint32_t fg) {
    uint32_t bg = dst[0];
    const uint32_t *lut = NULL;
    __mmask16 lanes = (__mmask16)((1u << width) - 1u);
    __m512i background = _mm512_set1_epi32((int)bg);
    for (int y = 0; y < height; ++y) {
        uint32_t *row = dst + (size_t)y * dst_stride;
        __m512i old = _mm512_maskz_loadu_epi32(lanes, row);
        if (_mm512_mask_cmpneq_epi32_mask(lanes, old, background)) {
            return y;
        }
        if (y == 0) {
            lut = px_lut_lookup_alpha(cache, fg, bg);
            if (!lut) {
                return 0;
            }
        }
        const uint8_t *src = cov + (size_t)y * cov_stride;
        __m128i mask = _mm_maskz_loadu_epi8(lanes, src);
        __m512i index = _mm512_cvtepu8_epi32(mask);
        __m512i pixels = _mm512_i32gather_epi32(index, lut, 4);
        _mm512_mask_storeu_epi32(row, lanes, pixels);
    }
    return height;
}
#endif

/* Blends the rows of a glyph bitmap from the role-based glyph atlas onto px with its top-left
 * corner at (gx, gy), clipped to clip. An R8 bitmap is coverage of fg; a subpixel bitmap holds
 * [R, G, B, luma] per texel in the RGBA8 plane, whose luma byte the per-channel kernels drop;
 * a color bitmap holds straight-alpha RGBA8 texels, which compose premultiplied. The alpha of
 * fg scales every bitmap kind. */
static void px_blit_atlas_glyph(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *lut_cache,
    uint32_t *px, int32_t stride, wui_tk_rect2i clip, const wui_tk_glyph_atlas *atlas,
    const wui_tk_font_run_glyph *g, int64_t gx, int64_t gy, uint32_t fg) {
    if ((uint32_t)g->atlas_x + g->width > atlas->width ||
        (uint32_t)g->atlas_y + g->height > atlas->height) {
        return;
    }
    int64_t x0 = gx > clip.x ? gx : clip.x;
    int64_t y0 = gy > clip.y ? gy : clip.y;
    int64_t x1 = gx + g->width;
    int64_t y1 = gy + g->height;
    if (x1 > (int64_t)clip.x + clip.width) x1 = (int64_t)clip.x + clip.width;
    if (y1 > (int64_t)clip.y + clip.height) y1 = (int64_t)clip.y + clip.height;
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    const int32_t n = (int32_t)(x1 - x0);
    const size_t col = (size_t)g->atlas_x + (size_t)(x0 - gx);
    const unsigned opacity = fg >> 24;
    const uint32_t fg_opaque = fg | 0xFF000000u;
    const bool color = (g->flags & WUI_TK_GLYPH_COLOR) != 0u && atlas->rgba8_pixels;
    const bool subpx = !color && (g->flags & WUI_TK_GLYPH_SUBPX) != 0u && atlas->rgba8_pixels;
#if defined(WUI_TK_KERNEL_X86)
    if (!color && !subpx && opacity == 255u && n <= 16 && k->isa == WUI_TK_ISA_AVX512) {
        uint32_t *dst = px + (size_t)y0 * (size_t)stride + (size_t)x0;
        size_t start = (size_t)g->atlas_y + (size_t)(y0 - gy);
        const uint8_t *src = atlas->r8_pixels + start * atlas->r8_stride + col;
        y0 += px_alpha_rows_avx512(dst, (size_t)stride, src, atlas->r8_stride,
                                    n, (int)(y1 - y0), lut_cache, fg_opaque);
        if (y0 == y1) {
            return;
        }
    }
#endif
    const uint32_t *lut = (!color && !subpx && lut_cache->alpha_lut &&
                           lut_cache->alpha_fg == fg_opaque)
        ? lut_cache->alpha_lut
        : NULL;
    uint32_t lut_bg = lut ? lut_cache->alpha_bg : 0u;
    for (int64_t y = y0; y < y1; y++) {
        size_t atlas_row = (size_t)g->atlas_y + (size_t)(y - gy);
        uint32_t *row = px + (size_t)y * (size_t)stride + (size_t)x0;
        if (color) {
            const uint8_t *src = atlas->rgba8_pixels + atlas_row * atlas->rgba8_stride + col * 4u;
            uint32_t buf[WUI_TK_CPU_CHUNK];
            for (int32_t s = 0; s < n; s += WUI_TK_CPU_CHUNK) {
                int32_t m = n - s < WUI_TK_CPU_CHUNK ? n - s : WUI_TK_CPU_CHUNK;
                for (int32_t j = 0; j < m; j++) {
                    buf[j] = px_premul_rgba8(src + (size_t)(s + j) * 4u, opacity);
                }
                k->compose_color(row + s, buf, m, false);
            }
        } else if (subpx) {
            const uint8_t *src = atlas->rgba8_pixels + atlas_row * atlas->rgba8_stride + col * 4u;
            uint8_t buf[WUI_TK_CPU_CHUNK * 3];
            for (int32_t s = 0; s < n; s += WUI_TK_CPU_CHUNK) {
                int32_t m = n - s < WUI_TK_CPU_CHUNK ? n - s : WUI_TK_CPU_CHUNK;
                for (int32_t j = 0; j < m; j++) {
                    const uint8_t *t = src + (size_t)(s + j) * 4u;
                    buf[3 * j] = px_scale_opacity(t[0], opacity);
                    buf[3 * j + 1] = px_scale_opacity(t[1], opacity);
                    buf[3 * j + 2] = px_scale_opacity(t[2], opacity);
                }
                px_blend_subpx_span(k, lut_cache, row + s, buf, m, fg_opaque);
            }
        } else {
            const uint8_t *src = atlas->r8_pixels + atlas_row * atlas->r8_stride + col;
            if (opacity == 255u) {
                if (px_uniform(row, n)) {
                    uint32_t bg = row[0];
                    if (!lut || bg != lut_bg) {
                        const uint32_t *nlut = px_lut_lookup_alpha(lut_cache, fg_opaque, bg);
                        if (nlut) {
                            lut = nlut;
                            lut_bg = bg;
                        }
                    }
                    if (lut && bg == lut_bg) {
                        px_compose_alpha_lut_inline(k, row, src, n, lut);
                        continue;
                    }
                }
                k->blend_any(row, src, n, fg_opaque);
                continue;
            }
            uint8_t buf[WUI_TK_CPU_CHUNK];
            for (int32_t s = 0; s < n; s += WUI_TK_CPU_CHUNK) {
                int32_t m = n - s < WUI_TK_CPU_CHUNK ? n - s : WUI_TK_CPU_CHUNK;
                for (int32_t j = 0; j < m; j++) {
                    buf[j] = px_scale_opacity(src[s + j], opacity);
                }
                px_blend_alpha_span(k, lut_cache, row + s, buf, m, fg_opaque);
            }
        }
    }
}

/* Shapes the pixel-space text run op with the role-based font system of fonts and blends its
 * glyphs onto px, clipped to clip. The atlas snapshot comes from the shaping call, because
 * shaping can grow or reclaim the atlas and free the previous pixel planes. */
static void px_paint_text_run(
    const struct wui_tk_render_kernels *k, struct px_text_lut_cache *lut_cache,
    wui_tk_font_session *fonts, uint32_t *px, int32_t stride, const wui_tk_scene *s,
    const wui_tk_scene_op *op, wui_tk_rect2i clip) {
    wui_tk_scene_text_run_info info;
    if (!wui_tk_scene_text_run_get(s, op, &info) || info.color.a == 0u) {
        return;
    }
    wui_tk_font_text_run_layout layout;
    if (wui_tk_font_shape_scene_text(fonts, &info, &layout) != WUI_TK_OK ||
        !layout.atlas.r8_pixels) {
        return;
    }
    const uint32_t fg = wui_tk_color_to_argb32(info.color);
    for (uint32_t i = 0u; i < layout.glyph_count; i++) {
        const wui_tk_font_run_glyph *g = &layout.glyphs[i];
        px_blit_atlas_glyph(k, lut_cache, px, stride, clip, &layout.atlas, g,
                            (int64_t)op->bounds_px.x + g->x, (int64_t)op->bounds_px.y + g->y, fg);
    }
}

struct px_image_tap {
    int32_t pos;
    int32_t frac;
};

static int64_t px_image_coord(int32_t i, int32_t n, int32_t src) {
    uint64_t num = (2ULL * (uint64_t)(uint32_t)i + 1ULL) * (uint64_t)(uint32_t)src;
    uint64_t denom = (uint64_t)(uint32_t)n;
    uint64_t q = num / denom;
    uint64_t rem = num % denom;
    return (int64_t)((q << 15) + ((rem << 15) / denom));
}

static struct px_image_tap px_image_tap_nearest(int32_t i, int32_t n, int32_t src) {
    return (struct px_image_tap){ .pos = (int32_t)(px_image_coord(i, n, src) >> 16), .frac = 0 };
}

static struct px_image_tap px_image_tap_linear(int32_t i, int32_t n, int32_t src) {
    int64_t u = px_image_coord(i, n, src) - 32768;
    int64_t last = (int64_t)(src - 1) << 16;
    if (u < 0) u = 0;
    if (u > last) u = last;
    return (struct px_image_tap){ .pos = (int32_t)(u >> 16), .frac = (int32_t)(u & 0xFFFF) };
}

static int32_t px_image_scale(uint32_t value, uint32_t alpha) {
    return (int32_t)((uint64_t)value * alpha * 65536u / (255u * 255u * 255u));
}

static inline uint32_t px_image_scaled(uint32_t value, int32_t scale) {
    return (value * (uint32_t)scale + 32768u) >> 16;
}

static inline uint32_t px_image_over_channel(uint32_t src, uint32_t bg, uint32_t inv) {
    uint32_t v = src + px_div255_round(bg * inv);
    return v > 255u ? 255u : v;
}

static inline uint32_t px_image_over(uint32_t src, uint32_t bg) {
    uint32_t a = src >> 24;
    if (!a) {
        return bg;
    }
    if (a == 255u) {
        return src;
    }
    uint32_t inv = 255u - a;
    uint32_t r = px_image_over_channel((src >> 16) & 0xFFu, (bg >> 16) & 0xFFu, inv);
    uint32_t g = px_image_over_channel((src >> 8) & 0xFFu, (bg >> 8) & 0xFFu, inv);
    uint32_t b = px_image_over_channel(src & 0xFFu, bg & 0xFFu, inv);
    uint32_t out_a = px_image_over_channel(a, bg >> 24, inv);
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

static void px_blit_image_over_1to1_scalar(
    uint32_t *dst, int32_t dst_stride, const uint32_t *src, int32_t src_stride,
    int32_t w, int32_t h) {
    for (int32_t y = 0; y < h; y++) {
        uint32_t *d = dst + (size_t)y * (size_t)dst_stride;
        const uint32_t *s = src + (size_t)y * (size_t)src_stride;
        for (int32_t x = 0; x < w; x++) {
            uint32_t sp = s[x];
            uint32_t a = sp >> 24;
            if (a == 255u) {
                d[x] = sp;
            } else if (a != 0u) {
                d[x] = px_image_over(sp, d[x]);
            }
        }
    }
}

#if defined(WUI_TK_KERNEL_X86)

WUI_TK_TARGET_AVX2
static void px_blit_image_over_1to1_avx2(
    uint32_t *dst, int32_t dst_stride, const uint32_t *src, int32_t src_stride,
    int32_t w, int32_t h) {
    const __m256i alpha_mask = _mm256_set1_epi32((int)0xFF000000u);
    const __m256i zero = _mm256_setzero_si256();
    const __m256i c255_8 = _mm256_set1_epi8((char)0xFF);
    const __m256i c128_16 = _mm256_set1_epi16(128);
    const __m256i a_shuf = _mm256_setr_epi8(
        3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15,
        3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15);
    const __m128i alpha_mask4 = _mm256_castsi256_si128(alpha_mask);
    const __m128i zero4 = _mm_setzero_si128();
    const __m128i c255_8_4 = _mm256_castsi256_si128(c255_8);
    const __m128i c128_16_4 = _mm256_castsi256_si128(c128_16);
    const __m128i a_shuf4 = _mm256_castsi256_si128(a_shuf);

    for (int32_t y = 0; y < h; y++) {
        uint32_t *d = dst + (size_t)y * (size_t)dst_stride;
        const uint32_t *s = src + (size_t)y * (size_t)src_stride;
        int32_t x = 0;
        for (; x + 8 <= w; x += 8) {
            __m256i sv = _mm256_loadu_si256((const __m256i *)(s + x));
            if (_mm256_testz_si256(sv, alpha_mask)) {
                continue;
            }
            if (_mm256_testc_si256(sv, alpha_mask)) {
                _mm256_storeu_si256((__m256i *)(d + x), sv);
                continue;
            }
            __m256i bg = _mm256_loadu_si256((const __m256i *)(d + x));
            __m256i ab = _mm256_shuffle_epi8(sv, a_shuf);
            /* Zero pixels with a == 0 so non-zero RGB in transparent texels cannot add to bg. */
            __m256i s_clean = _mm256_andnot_si256(_mm256_cmpeq_epi8(ab, zero), sv);
            __m256i inv_b = _mm256_xor_si256(ab, c255_8);
            __m256i bg_lo = _mm256_unpacklo_epi8(bg, zero);
            __m256i bg_hi = _mm256_unpackhi_epi8(bg, zero);
            __m256i inv_lo = _mm256_unpacklo_epi8(inv_b, zero);
            __m256i inv_hi = _mm256_unpackhi_epi8(inv_b, zero);
            __m256i u_lo = _mm256_add_epi16(_mm256_mullo_epi16(bg_lo, inv_lo), c128_16);
            __m256i u_hi = _mm256_add_epi16(_mm256_mullo_epi16(bg_hi, inv_hi), c128_16);
            __m256i q_lo = _mm256_srli_epi16(_mm256_add_epi16(u_lo, _mm256_srli_epi16(u_lo, 8)), 8);
            __m256i q_hi = _mm256_srli_epi16(_mm256_add_epi16(u_hi, _mm256_srli_epi16(u_hi, 8)), 8);
            __m256i q = _mm256_packus_epi16(q_lo, q_hi);
            _mm256_storeu_si256((__m256i *)(d + x), _mm256_adds_epu8(s_clean, q));
        }
        if (x + 4 <= w) {
            __m128i sv4 = _mm_loadu_si128((const __m128i *)(s + x));
            if (!_mm_testz_si128(sv4, alpha_mask4)) {
                if (_mm_testc_si128(sv4, alpha_mask4)) {
                    _mm_storeu_si128((__m128i *)(d + x), sv4);
                } else {
                    __m128i bg4 = _mm_loadu_si128((const __m128i *)(d + x));
                    __m128i ab4 = _mm_shuffle_epi8(sv4, a_shuf4);
                    __m128i s_clean4 = _mm_andnot_si128(_mm_cmpeq_epi8(ab4, zero4), sv4);
                    __m128i inv_b4 = _mm_xor_si128(ab4, c255_8_4);
                    __m128i bg_lo = _mm_unpacklo_epi8(bg4, zero4);
                    __m128i bg_hi = _mm_unpackhi_epi8(bg4, zero4);
                    __m128i inv_lo = _mm_unpacklo_epi8(inv_b4, zero4);
                    __m128i inv_hi = _mm_unpackhi_epi8(inv_b4, zero4);
                    __m128i u_lo = _mm_add_epi16(_mm_mullo_epi16(bg_lo, inv_lo), c128_16_4);
                    __m128i u_hi = _mm_add_epi16(_mm_mullo_epi16(bg_hi, inv_hi), c128_16_4);
                    __m128i q_lo = _mm_srli_epi16(_mm_add_epi16(u_lo, _mm_srli_epi16(u_lo, 8)), 8);
                    __m128i q_hi = _mm_srli_epi16(_mm_add_epi16(u_hi, _mm_srli_epi16(u_hi, 8)), 8);
                    __m128i q = _mm_packus_epi16(q_lo, q_hi);
                    _mm_storeu_si128((__m128i *)(d + x), _mm_adds_epu8(s_clean4, q));
                }
            }
            x += 4;
        }
        for (; x < w; x++) {
            uint32_t sp = s[x];
            uint32_t a = sp >> 24;
            if (a == 255u) {
                d[x] = sp;
            } else if (a != 0u) {
                d[x] = px_image_over(sp, d[x]);
            }
        }
    }
}

WUI_TK_TARGET_AVX512
static void px_blit_image_over_1to1_avx512(
    uint32_t *dst, int32_t dst_stride, const uint32_t *src, int32_t src_stride,
    int32_t w, int32_t h) {
    const __m512i alpha_mask = _mm512_set1_epi32((int)0xFF000000u);
    const __m512i zero = _mm512_setzero_si512();
    const __m512i c255_8 = _mm512_set1_epi8((char)0xFF);
    const __m512i c128_16 = _mm512_set1_epi16(128);
    const __m512i a_shuf = _mm512_broadcast_i32x4(_mm_setr_epi8(
        3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15));

    for (int32_t y = 0; y < h; y++) {
        uint32_t *d = dst + (size_t)y * (size_t)dst_stride;
        const uint32_t *s = src + (size_t)y * (size_t)src_stride;
        int32_t x = 0;
        for (; x + 16 <= w; x += 16) {
            __m512i sv = _mm512_loadu_si512(s + x);
            __mmask16 nz = _mm512_test_epi32_mask(sv, alpha_mask);
            if (!nz) {
                continue;
            }
            if (_mm512_cmpeq_epi32_mask(_mm512_and_si512(sv, alpha_mask), alpha_mask) == 0xFFFFu) {
                _mm512_storeu_si512(d + x, sv);
                continue;
            }
            __m512i bg = _mm512_loadu_si512(d + x);
            __m512i s_clean = _mm512_maskz_mov_epi32(nz, sv);
            __m512i ab = _mm512_shuffle_epi8(sv, a_shuf);
            __m512i inv_b = _mm512_xor_si512(ab, c255_8);
            __m512i bg_lo = _mm512_unpacklo_epi8(bg, zero);
            __m512i bg_hi = _mm512_unpackhi_epi8(bg, zero);
            __m512i inv_lo = _mm512_unpacklo_epi8(inv_b, zero);
            __m512i inv_hi = _mm512_unpackhi_epi8(inv_b, zero);
            __m512i u_lo = _mm512_add_epi16(_mm512_mullo_epi16(bg_lo, inv_lo), c128_16);
            __m512i u_hi = _mm512_add_epi16(_mm512_mullo_epi16(bg_hi, inv_hi), c128_16);
            __m512i q_lo = _mm512_srli_epi16(_mm512_add_epi16(u_lo, _mm512_srli_epi16(u_lo, 8)), 8);
            __m512i q_hi = _mm512_srli_epi16(_mm512_add_epi16(u_hi, _mm512_srli_epi16(u_hi, 8)), 8);
            __m512i q = _mm512_packus_epi16(q_lo, q_hi);
            _mm512_storeu_si512(d + x, _mm512_adds_epu8(s_clean, q));
        }
        if (x < w) {
            __mmask16 km = (__mmask16)((1u << (unsigned)(w - x)) - 1u);
            __m512i sv = _mm512_maskz_loadu_epi32(km, s + x);
            __mmask16 nz = _mm512_mask_test_epi32_mask(km, sv, alpha_mask);
            if (nz) {
                if (_mm512_mask_cmpeq_epi32_mask(
                        km, _mm512_and_si512(sv, alpha_mask), alpha_mask) == km) {
                    _mm512_mask_storeu_epi32(d + x, km, sv);
                } else {
                    __m512i bg = _mm512_maskz_loadu_epi32(km, d + x);
                    __m512i s_clean = _mm512_maskz_mov_epi32(nz, sv);
                    __m512i ab = _mm512_shuffle_epi8(sv, a_shuf);
                    __m512i inv_b = _mm512_xor_si512(ab, c255_8);
                    __m512i bg_lo = _mm512_unpacklo_epi8(bg, zero);
                    __m512i bg_hi = _mm512_unpackhi_epi8(bg, zero);
                    __m512i inv_lo = _mm512_unpacklo_epi8(inv_b, zero);
                    __m512i inv_hi = _mm512_unpackhi_epi8(inv_b, zero);
                    __m512i u_lo = _mm512_add_epi16(_mm512_mullo_epi16(bg_lo, inv_lo), c128_16);
                    __m512i u_hi = _mm512_add_epi16(_mm512_mullo_epi16(bg_hi, inv_hi), c128_16);
                    __m512i q_lo = _mm512_srli_epi16(
                        _mm512_add_epi16(u_lo, _mm512_srli_epi16(u_lo, 8)), 8);
                    __m512i q_hi = _mm512_srli_epi16(
                        _mm512_add_epi16(u_hi, _mm512_srli_epi16(u_hi, 8)), 8);
                    __m512i q = _mm512_packus_epi16(q_lo, q_hi);
                    _mm512_mask_storeu_epi32(d + x, km, _mm512_adds_epu8(s_clean, q));
                }
            }
        }
    }
}

#elif defined(WUI_TK_KERNEL_NEON)

static inline WUI_TK_ALWAYS_INLINE void px_blit_image_over_4_neon(
    uint32_t *d, uint32x4_t sv, uint8x16_t a_tbl, uint16x8_t c128) {
    if (vminvq_u32(sv) >= 0xFF000000u) {
        vst1q_u32(d, sv);
        return;
    }
    if (vmaxvq_u32(sv) < 0x01000000u) {
        return;
    }
    uint8x16_t sb = vreinterpretq_u8_u32(sv);
    uint8x16_t bgb = vreinterpretq_u8_u32(vld1q_u32(d));
    uint8x16_t ab = vqtbl1q_u8(sb, a_tbl);
    uint8x16_t nz = vtstq_u8(ab, ab);
    uint8x16_t s_clean = vandq_u8(sb, nz);
    uint8x16_t inv_b = vmvnq_u8(ab);
    uint16x8_t u_lo = vmlal_u8(c128, vget_low_u8(bgb), vget_low_u8(inv_b));
    uint16x8_t u_hi = vmlal_high_u8(c128, bgb, inv_b);
    uint8x8_t q_lo = vshrn_n_u16(vaddq_u16(u_lo, vshrq_n_u16(u_lo, 8)), 8);
    uint8x8_t q_hi = vshrn_n_u16(vaddq_u16(u_hi, vshrq_n_u16(u_hi, 8)), 8);
    uint8x16_t q = vcombine_u8(q_lo, q_hi);
    vst1q_u32(d, vreinterpretq_u32_u8(vqaddq_u8(s_clean, q)));
}

static void px_blit_image_over_1to1_neon(
    uint32_t *dst, int32_t dst_stride, const uint32_t *src, int32_t src_stride,
    int32_t w, int32_t h) {
    static const uint8_t a_idx[16] = {
        3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15
    };
    uint8x16_t a_tbl = vld1q_u8(a_idx);
    uint16x8_t c128 = vdupq_n_u16(128u);

    for (int32_t y = 0; y < h; y++) {
        uint32_t *d = dst + (size_t)y * (size_t)dst_stride;
        const uint32_t *s = src + (size_t)y * (size_t)src_stride;
        int32_t x = 0;
        for (; x + 16 <= w; x += 16) {
            uint32x4_t s0 = vld1q_u32(s + x);
            uint32x4_t s1 = vld1q_u32(s + x + 4);
            uint32x4_t s2 = vld1q_u32(s + x + 8);
            uint32x4_t s3 = vld1q_u32(s + x + 12);
            uint32x4_t all_and = vandq_u32(vandq_u32(s0, s1), vandq_u32(s2, s3));
            if (vminvq_u32(all_and) >= 0xFF000000u) {
                vst1q_u32(d + x, s0);
                vst1q_u32(d + x + 4, s1);
                vst1q_u32(d + x + 8, s2);
                vst1q_u32(d + x + 12, s3);
                continue;
            }
            uint32x4_t all_or = vorrq_u32(vorrq_u32(s0, s1), vorrq_u32(s2, s3));
            if (vmaxvq_u32(all_or) < 0x01000000u) {
                continue;
            }
            px_blit_image_over_4_neon(d + x, s0, a_tbl, c128);
            px_blit_image_over_4_neon(d + x + 4, s1, a_tbl, c128);
            px_blit_image_over_4_neon(d + x + 8, s2, a_tbl, c128);
            px_blit_image_over_4_neon(d + x + 12, s3, a_tbl, c128);
        }
        for (; x + 4 <= w; x += 4) {
            px_blit_image_over_4_neon(d + x, vld1q_u32(s + x), a_tbl, c128);
        }
        for (; x < w; x++) {
            d[x] = px_image_over(s[x], d[x]);
        }
    }
}

#endif

static void px_blit_image_over_1to1(
    int isa, uint32_t *dst, int32_t dst_stride, const uint32_t *src, int32_t src_stride,
    int32_t w, int32_t h) {
#if defined(WUI_TK_KERNEL_X86)
    if (isa == WUI_TK_ISA_AVX512) {
        px_blit_image_over_1to1_avx512(dst, dst_stride, src, src_stride, w, h);
        return;
    }
    if (isa == WUI_TK_ISA_AVX2) {
        px_blit_image_over_1to1_avx2(dst, dst_stride, src, src_stride, w, h);
        return;
    }
#elif defined(WUI_TK_KERNEL_NEON)
    if (isa == WUI_TK_ISA_NEON) {
        px_blit_image_over_1to1_neon(dst, dst_stride, src, src_stride, w, h);
        return;
    }
#else
    (void)isa;
#endif
    px_blit_image_over_1to1_scalar(dst, dst_stride, src, src_stride, w, h);
}

static inline uint32_t px_image_mix4(
    uint32_t t00, uint32_t t10, uint32_t t01, uint32_t t11, int32_t wx, int32_t wy) {
    uint64_t sx = (uint64_t)(uint32_t)(65536 - wx);
    uint64_t sy = (uint64_t)(uint32_t)(65536 - wy);
    uint64_t w00 = sx * sy;
    uint64_t w10 = (uint64_t)(uint32_t)wx * sy;
    uint64_t w01 = sx * (uint64_t)(uint32_t)wy;
    uint64_t w11 = (uint64_t)(uint32_t)wx * (uint64_t)(uint32_t)wy;
    uint32_t out = 0u;
    for (int shift = 0; shift < 32; shift += 8) {
        uint64_t v = (uint64_t)((t00 >> shift) & 0xFFu) * w00 +
                     (uint64_t)((t10 >> shift) & 0xFFu) * w10 +
                     (uint64_t)((t01 >> shift) & 0xFFu) * w01 +
                     (uint64_t)((t11 >> shift) & 0xFFu) * w11;
        out |= (uint32_t)((v + (1ULL << 31)) >> 32) << shift;
    }
    return out;
}

static inline uint32_t px_image_apply_tint(
    uint32_t texel, int32_t scale_a, int32_t scale_r, int32_t scale_g, int32_t scale_b) {
    return (px_image_scaled(texel >> 24, scale_a) << 24) |
           (px_image_scaled((texel >> 16) & 0xFFu, scale_r) << 16) |
           (px_image_scaled((texel >> 8) & 0xFFu, scale_g) << 8) |
           px_image_scaled(texel & 0xFFu, scale_b);
}

static inline uint32_t px_image_scale_cov(uint32_t premul, uint32_t cov) {
    if (cov >= 255u) {
        return premul;
    }
    if (cov == 0u) {
        return 0u;
    }
    uint32_t a = px_div255_round((premul >> 24) * cov);
    uint32_t r = px_div255_round(((premul >> 16) & 0xFFu) * cov);
    uint32_t g = px_div255_round(((premul >> 8) & 0xFFu) * cov);
    uint32_t b = px_div255_round((premul & 0xFFu) * cov);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static bool px_paint_image(
    int isa, uint32_t *px, int32_t stride, int32_t width, int32_t height,
    const wui_tk_scene *s, const wui_tk_scene_op *op, wui_tk_rect2i clip) {
    const wui_tk_image_ref *image = wui_tk_scene_op_cpu_image(s, op);
    if (!image || !image->pixels || image->size.x <= 0 || image->size.y <= 0) {
        return true;
    }
    wui_tk_rect2i dst = op->bounds_px, uv = op->uv_px;
    wui_tk_rect2i r = wui_tk_rect2i_intersect(dst, clip);
    r = wui_tk_rect2i_intersect(r, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(r) || dst.width <= 0 || dst.height <= 0 ||
        uv.width <= 0 || uv.height <= 0 || uv.x < 0 || uv.y < 0 ||
        (int64_t)uv.x + uv.width > image->size.x ||
        (int64_t)uv.y + uv.height > image->size.y) {
        return true;
    }

    int32_t radius = px_nonneg_i32(op->corner_radii[0]);
    if (radius > dst.width / 2) radius = dst.width / 2;
    if (radius > dst.height / 2) radius = dst.height / 2;

    uint32_t tint_word = wui_tk_color_to_argb32(op->color0);
    uint32_t tint = tint_word ? tint_word : 0xFFFFFFFFu;
    bool plain = op->opacity >= 255u && tint == 0xFFFFFFFFu;
    bool linear = (op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) != 0u;

    if (dst.width == uv.width && dst.height == uv.height && !linear && plain && radius == 0) {
        int64_t sx0 = (int64_t)uv.x + ((int64_t)r.x - dst.x);
        int64_t sy0 = (int64_t)uv.y + ((int64_t)r.y - dst.y);
        px_blit_image_over_1to1(
            isa,
            px + (size_t)r.y * (size_t)stride + r.x, stride,
            image->pixels + (size_t)sy0 * (size_t)image->size.x + (size_t)sx0, image->size.x,
            r.width, r.height);
        return true;
    }

    uint32_t tint_alpha = (tint >> 24) * (uint32_t)op->opacity;
    int32_t scale_a = (int32_t)((uint64_t)tint_alpha * 65536u / (255u * 255u));
    if (!plain && scale_a == 0) {
        return true;
    }
    int32_t scale_r = px_image_scale((tint >> 16) & 0xFFu, tint_alpha);
    int32_t scale_g = px_image_scale((tint >> 8) & 0xFFu, tint_alpha);
    int32_t scale_b = px_image_scale(tint & 0xFFu, tint_alpha);

    struct px_image_tap inline_taps[WUI_TK_CPU_CHUNK];
    struct px_image_tap *taps = inline_taps;
    if (r.width > WUI_TK_CPU_CHUNK) {
        taps = (struct px_image_tap *)malloc((size_t)r.width * sizeof(*taps));
        if (!taps) {
            return false;
        }
    }
    for (int32_t i = 0; i < r.width; i++) {
        int32_t step = (int32_t)((int64_t)r.x - dst.x + i);
        struct px_image_tap t = linear ? px_image_tap_linear(step, dst.width, uv.width)
                                       : px_image_tap_nearest(step, dst.width, uv.width);
        t.pos += uv.x;
        taps[i] = t;
    }

    int32_t last_x = (int32_t)((int64_t)uv.x + uv.width - 1);
    int32_t last_y = (int32_t)((int64_t)uv.y + uv.height - 1);
    int64_t corner_top = (int64_t)dst.y + radius;
    int64_t corner_bot = (int64_t)dst.y + dst.height - radius;
    if (!linear) {
        for (int32_t j = 0; j < r.height; j++) {
            int32_t py = r.y + j;
            bool corner_row = radius > 0 && ((int64_t)py < corner_top || (int64_t)py >= corner_bot);
            struct px_image_tap ty = px_image_tap_nearest(
                (int32_t)((int64_t)r.y - dst.y + j), dst.height, uv.height);
            const uint32_t *row0 = image->pixels + (size_t)(uv.y + ty.pos) * (size_t)image->size.x;
            uint32_t *out = px + (size_t)py * (size_t)stride + r.x;
            if (!corner_row) {
                if (plain) {
                    for (int32_t i = 0; i < r.width; i++) {
                        out[i] = px_image_over(row0[taps[i].pos], out[i]);
                    }
                } else {
                    for (int32_t i = 0; i < r.width; i++) {
                        uint32_t texel = px_image_apply_tint(
                            row0[taps[i].pos], scale_a, scale_r, scale_g, scale_b);
                        out[i] = px_image_over(texel, out[i]);
                    }
                }
            } else {
                for (int32_t i = 0; i < r.width; i++) {
                    int cov = wui_tk_shape_rrect_cov(
                        (float)(r.x + i), (float)py, (float)dst.x, (float)dst.y,
                        (float)dst.width, (float)dst.height, (float)radius);
                    if (cov <= 0) {
                        continue;
                    }
                    uint32_t texel = row0[taps[i].pos];
                    if (!plain) {
                        texel = px_image_apply_tint(texel, scale_a, scale_r, scale_g, scale_b);
                    }
                    if (cov < 255) {
                        texel = px_image_scale_cov(texel, (uint32_t)cov);
                    }
                    out[i] = px_image_over(texel, out[i]);
                }
            }
        }
    } else {
        for (int32_t j = 0; j < r.height; j++) {
            int32_t py = r.y + j;
            bool corner_row = radius > 0 && ((int64_t)py < corner_top || (int64_t)py >= corner_bot);
            struct px_image_tap ty = px_image_tap_linear(
                (int32_t)((int64_t)r.y - dst.y + j), dst.height, uv.height);
            int32_t sy0 = uv.y + ty.pos, sy1 = sy0 < last_y ? sy0 + 1 : sy0;
            const uint32_t *row0 = image->pixels + (size_t)sy0 * (size_t)image->size.x;
            const uint32_t *row1 = image->pixels + (size_t)sy1 * (size_t)image->size.x;
            uint32_t *out = px + (size_t)py * (size_t)stride + r.x;
            if (!corner_row) {
                if (plain) {
                    for (int32_t i = 0; i < r.width; i++) {
                        int32_t tx0 = taps[i].pos, tx1 = tx0 < last_x ? tx0 + 1 : tx0;
                        uint32_t texel = px_image_mix4(
                            row0[tx0], row0[tx1], row1[tx0], row1[tx1], taps[i].frac, ty.frac);
                        out[i] = px_image_over(texel, out[i]);
                    }
                } else {
                    for (int32_t i = 0; i < r.width; i++) {
                        int32_t tx0 = taps[i].pos, tx1 = tx0 < last_x ? tx0 + 1 : tx0;
                        uint32_t texel = px_image_mix4(
                            row0[tx0], row0[tx1], row1[tx0], row1[tx1], taps[i].frac, ty.frac);
                        texel = px_image_apply_tint(texel, scale_a, scale_r, scale_g, scale_b);
                        out[i] = px_image_over(texel, out[i]);
                    }
                }
            } else {
                for (int32_t i = 0; i < r.width; i++) {
                    int cov = wui_tk_shape_rrect_cov(
                        (float)(r.x + i), (float)py, (float)dst.x, (float)dst.y,
                        (float)dst.width, (float)dst.height, (float)radius);
                    if (cov <= 0) {
                        continue;
                    }
                    int32_t tx0 = taps[i].pos, tx1 = tx0 < last_x ? tx0 + 1 : tx0;
                    uint32_t texel = px_image_mix4(
                        row0[tx0], row0[tx1], row1[tx0], row1[tx1], taps[i].frac, ty.frac);
                    if (!plain) {
                        texel = px_image_apply_tint(texel, scale_a, scale_r, scale_g, scale_b);
                    }
                    if (cov < 255) {
                        texel = px_image_scale_cov(texel, (uint32_t)cov);
                    }
                    out[i] = px_image_over(texel, out[i]);
                }
            }
        }
    }
    if (taps != inline_taps) {
        free(taps);
    }
    return true;
}

static void px_sample_cpu_image_cropped(
    const wui_tk_cpu_image *img, float u, float v,
    int32_t lo_x, int32_t lo_y, int32_t hi_x, int32_t hi_y,
    bool linear, float out[4]) {
    if (!linear) {
        double xd = isfinite(u) ? floor((double)u * (double)img->width) : (double)lo_x;
        double yd = isfinite(v) ? floor((double)v * (double)img->height) : (double)lo_y;
        if (xd < (double)lo_x) xd = (double)lo_x;
        if (xd > (double)hi_x) xd = (double)hi_x;
        if (yd < (double)lo_y) yd = (double)lo_y;
        if (yd > (double)hi_y) yd = (double)hi_y;
        int32_t x = (int32_t)xd;
        int32_t y = (int32_t)yd;
        const uint8_t *p = img->rgba + (size_t)y * img->stride_bytes + (size_t)x * 4u;
        for (int c = 0; c < 4; c++) {
            out[c] = (float)p[c] * (1.0f / 255.0f);
        }
        return;
    }
    double px = isfinite(u) ? (double)u * (double)img->width - 0.5 : (double)lo_x;
    double py = isfinite(v) ? (double)v * (double)img->height - 0.5 : (double)lo_y;
    if (px < (double)lo_x) px = (double)lo_x;
    if (px > (double)hi_x) px = (double)hi_x;
    if (py < (double)lo_y) py = (double)lo_y;
    if (py > (double)hi_y) py = (double)hi_y;
    double fx = floor(px);
    double fy = floor(py);
    int32_t x0 = (int32_t)fx;
    int32_t y0 = (int32_t)fy;
    float tx = (float)(px - fx);
    float ty = (float)(py - fy);
    int32_t x1 = x0 < hi_x ? x0 + 1 : hi_x;
    int32_t y1 = y0 < hi_y ? y0 + 1 : hi_y;
    if (x0 < lo_x) x0 = lo_x;
    if (y0 < lo_y) y0 = lo_y;
    const uint8_t *r0 = img->rgba + (size_t)y0 * img->stride_bytes;
    const uint8_t *r1 = img->rgba + (size_t)y1 * img->stride_bytes;
    size_t bx0 = (size_t)x0 * 4u;
    size_t bx1 = (size_t)x1 * 4u;
    for (int c = 0; c < 4; c++) {
        float top = (float)r0[bx0 + (size_t)c] +
                    ((float)r0[bx1 + (size_t)c] - (float)r0[bx0 + (size_t)c]) * tx;
        float bot = (float)r1[bx0 + (size_t)c] +
                    ((float)r1[bx1 + (size_t)c] - (float)r1[bx0 + (size_t)c]) * tx;
        out[c] = (top + (bot - top) * ty) * (1.0f / 255.0f);
    }
}

static void px_paint_gpu_image(
    uint32_t *px, int32_t stride, int32_t width, int32_t height,
    const wui_tk_cpu_image_source *images, const wui_tk_scene_op *op, wui_tk_rect2i clip) {
    if (wui_tk_image_handle_is_nil(op->image)) {
        return;
    }
    wui_tk_rect2i dst = op->bounds_px;
    wui_tk_rect2i vis = wui_tk_rect2i_intersect(dst, clip);
    vis = wui_tk_rect2i_intersect(vis, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(vis) || dst.width <= 0 || dst.height <= 0) {
        return;
    }
    wui_tk_color tint = op->color0;
    if (tint.a == 0u) {
        return;
    }

    wui_tk_cpu_image cpu_img;
    const wui_tk_cpu_image *img = NULL;
    if (images && images->lookup &&
        images->lookup(images->user, op->image, &cpu_img) &&
        cpu_img.rgba && cpu_img.width > 0u && cpu_img.height > 0u &&
        cpu_img.width <= (uint32_t)INT32_MAX && cpu_img.height <= (uint32_t)INT32_MAX) {
        img = &cpu_img;
    }

    int32_t radius = px_nonneg_i32(op->corner_radii[0]);
    if (radius > dst.width / 2) radius = dst.width / 2;
    if (radius > dst.height / 2) radius = dst.height / 2;

    wui_tk_rect2f uv = wui_tk_rect2f_is_empty(op->uv)
        ? wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f)
        : op->uv;
    bool linear = (op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) != 0u;
    float tint_r = (float)tint.r / 255.0f;
    float tint_g = (float)tint.g / 255.0f;
    float tint_b = (float)tint.b / 255.0f;
    float tint_a = (float)tint.a / 255.0f;

    int32_t lo_x = 0, lo_y = 0, hi_x = 0, hi_y = 0;
    if (img) {
        int32_t max_x = (int32_t)img->width - 1;
        int32_t max_y = (int32_t)img->height - 1;
        double lo_xd = isfinite(uv.x) ? floor((double)uv.x * (double)img->width) : 0.0;
        double lo_yd = isfinite(uv.y) ? floor((double)uv.y * (double)img->height) : 0.0;
        if (lo_xd < 0.0) lo_xd = 0.0;
        if (lo_xd > (double)max_x) lo_xd = (double)max_x;
        if (lo_yd < 0.0) lo_yd = 0.0;
        if (lo_yd > (double)max_y) lo_yd = (double)max_y;
        lo_x = (int32_t)lo_xd;
        lo_y = (int32_t)lo_yd;
        double hi_xd = (isfinite(uv.x) && isfinite(uv.width))
            ? ceil(((double)uv.x + (double)uv.width) * (double)img->width) - 1.0
            : (double)max_x;
        double hi_yd = (isfinite(uv.y) && isfinite(uv.height))
            ? ceil(((double)uv.y + (double)uv.height) * (double)img->height) - 1.0
            : (double)max_y;
        if (hi_xd < (double)lo_x) hi_xd = (double)lo_x;
        if (hi_xd > (double)max_x) hi_xd = (double)max_x;
        if (hi_yd < (double)lo_y) hi_yd = (double)lo_y;
        if (hi_yd > (double)max_y) hi_yd = (double)max_y;
        hi_x = (int32_t)hi_xd;
        hi_y = (int32_t)hi_yd;
    }

    for (int32_t py = vis.y; py < vis.y + vis.height; py++) {
        uint32_t *row = px + (size_t)py * (size_t)stride;
        float ny = ((float)(py - dst.y) + 0.5f) / (float)dst.height;
        float v = uv.y + uv.height * ny;
        for (int32_t pxx = vis.x; pxx < vis.x + vis.width; pxx++) {
            float cov = 1.0f;
            if (radius > 0) {
                int c_u8 = wui_tk_shape_rrect_cov(
                    (float)pxx, (float)py, (float)dst.x, (float)dst.y,
                    (float)dst.width, (float)dst.height, (float)radius);
                if (c_u8 <= 0) {
                    continue;
                }
                cov = (float)c_u8 * (1.0f / 255.0f);
            }
            float texel[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            if (img) {
                float nx = ((float)(pxx - dst.x) + 0.5f) / (float)dst.width;
                float u = uv.x + uv.width * nx;
                px_sample_cpu_image_cropped(img, u, v, lo_x, lo_y, hi_x, hi_y, linear, texel);
            }
            uint8_t a = quantize_cov_f(texel[3] * tint_a * cov);
            if (!a) {
                continue;
            }
            uint32_t fg = 0xFF000000u |
                          ((uint32_t)lroundf(clampf01(texel[0] * tint_r) * 255.0f) << 16) |
                          ((uint32_t)lroundf(clampf01(texel[1] * tint_g) * 255.0f) << 8) |
                          (uint32_t)lroundf(clampf01(texel[2] * tint_b) * 255.0f);
            row[pxx] = wui_tk_blend_px(fg, row[pxx], a);
        }
    }
}

/* The clipped painter cannot report allocation failure. If the stack cannot grow,
 * reconstruct the parent from unmatched pixel clip pushes rather than widening the clip. */
static wui_tk_rect2i px_clip_after_pop(
    const wui_tk_scene *scene, uint32_t pop_index, wui_tk_rect2i target) {
    uint32_t closed = 1u;
    while (pop_index > 0u) {
        const wui_tk_scene_op *op = &scene->ops[--pop_index];
        if (!(op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)) {
            continue;
        }
        if (op->kind == WUI_TK_OP_POP_CLIP) {
            closed++;
        } else if (op->kind == WUI_TK_OP_PUSH_CLIP) {
            if (closed > 0u) {
                closed--;
            } else {
                target = wui_tk_rect2i_intersect(target, op->bounds_px);
            }
        }
    }
    return target;
}

static bool px_op_outside_clip(const wui_tk_scene_op *op, wui_tk_rect2i clip) {
    return wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(op->bounds_px, clip));
}

struct px_rclip {
    wui_tk_rect2i box;
    float radii[4];
    uint32_t push_depth;
};

struct px_rclip_save {
    wui_tk_rect2i rects[4];
    size_t offsets[4];
    int count;
    uint32_t *buf;
    size_t cap;
    uint32_t inline_buf[2048];
};

static inline uint32_t px_lerp_argb(uint32_t fg, uint32_t bg, uint8_t m) {
    if (m == 0u || fg == bg) {
        return bg;
    }
    if (m == 255u) {
        return fg;
    }
    unsigned inv = 255u - (unsigned)m;
    unsigned a = px_div255_round((fg >> 24) * (unsigned)m + (bg >> 24) * inv);
    unsigned r = px_div255_round(((fg >> 16) & 0xFFu) * (unsigned)m + ((bg >> 16) & 0xFFu) * inv);
    unsigned g = px_div255_round(((fg >> 8) & 0xFFu) * (unsigned)m + ((bg >> 8) & 0xFFu) * inv);
    unsigned b = px_div255_round((fg & 0xFFu) * (unsigned)m + (bg & 0xFFu) * inv);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static wui_tk_rect2i px_rect_intersect_i64(
    wui_tk_rect2i vis, int64_t rx, int64_t ry, int64_t rw, int64_t rh) {
    if (rw <= 0 || rh <= 0 || wui_tk_rect2i_is_empty(vis)) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    int64_t ax0 = vis.x;
    int64_t ay0 = vis.y;
    int64_t ax1 = (int64_t)vis.x + vis.width;
    int64_t ay1 = (int64_t)vis.y + vis.height;
    int64_t x0 = ax0 > rx ? ax0 : rx;
    int64_t y0 = ay0 > ry ? ay0 : ry;
    int64_t x1 = ax1 < rx + rw ? ax1 : rx + rw;
    int64_t y1 = ay1 < ry + rh ? ay1 : ry + rh;
    if (x1 <= x0 || y1 <= y0) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    return wui_tk_rect2i_make((int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0));
}

static bool px_rclip_corner_rects(
    const struct px_rclip *rc, wui_tk_rect2i vis, wui_tk_rect2i out[4], int *out_count) {
    int n = 0;
    int64_t x0 = rc->box.x;
    int64_t y0 = rc->box.y;
    int64_t x1 = (int64_t)rc->box.x + rc->box.width;
    int64_t y1 = (int64_t)rc->box.y + rc->box.height;
    int32_t tl = px_nonneg_i32(rc->radii[0]);
    int32_t tr = px_nonneg_i32(rc->radii[1]);
    int32_t br = px_nonneg_i32(rc->radii[2]);
    int32_t bl = px_nonneg_i32(rc->radii[3]);
    if (tl > 0) {
        wui_tk_rect2i c = px_rect_intersect_i64(vis, x0, y0, tl, tl);
        if (!wui_tk_rect2i_is_empty(c)) out[n++] = c;
    }
    if (tr > 0) {
        wui_tk_rect2i c = px_rect_intersect_i64(vis, x1 - tr, y0, tr, tr);
        if (!wui_tk_rect2i_is_empty(c)) out[n++] = c;
    }
    if (br > 0) {
        wui_tk_rect2i c = px_rect_intersect_i64(vis, x1 - br, y1 - br, br, br);
        if (!wui_tk_rect2i_is_empty(c)) out[n++] = c;
    }
    if (bl > 0) {
        wui_tk_rect2i c = px_rect_intersect_i64(vis, x0, y1 - bl, bl, bl);
        if (!wui_tk_rect2i_is_empty(c)) out[n++] = c;
    }
    *out_count = n;
    return n > 0;
}

static bool px_rclips_save_bg(
    struct px_rclip_save *save, const struct px_rclip *rclips, uint32_t rclip_count,
    wui_tk_rect2i vis, const uint32_t *fb, int32_t stride) {
    save->count = 0;
    if (rclip_count == 0u || wui_tk_rect2i_is_empty(vis)) {
        return false;
    }
    if (rclip_count == 1u) {
        if (!px_rclip_corner_rects(&rclips[0], vis, save->rects, &save->count)) {
            return false;
        }
    } else {
        bool any = false;
        for (uint32_t i = 0u; i < rclip_count; i++) {
            wui_tk_rect2i tmp[4];
            int tmp_n = 0;
            if (px_rclip_corner_rects(&rclips[i], vis, tmp, &tmp_n)) {
                any = true;
                break;
            }
        }
        if (!any) {
            return false;
        }
        save->rects[0] = vis;
        save->count = 1;
    }
    size_t total = 0u;
    for (int i = 0; i < save->count; i++) {
        save->offsets[i] = total;
        total += (size_t)save->rects[i].width * (size_t)save->rects[i].height;
    }
    if (total > save->cap) {
        uint32_t *next = (save->buf == save->inline_buf)
            ? (uint32_t *)malloc(total * sizeof(uint32_t))
            : (uint32_t *)realloc(save->buf, total * sizeof(uint32_t));
        if (!next) {
            save->count = 0;
            return false;
        }
        save->buf = next;
        save->cap = total;
    }
    for (int i = 0; i < save->count; i++) {
        wui_tk_rect2i r = save->rects[i];
        uint32_t *dst = save->buf + save->offsets[i];
        for (int32_t y = 0; y < r.height; y++) {
            memcpy(dst + (size_t)y * (size_t)r.width,
                   fb + (size_t)(r.y + y) * (size_t)stride + r.x,
                   (size_t)r.width * sizeof(uint32_t));
        }
    }
    return true;
}

static void px_rclips_apply_mask(
    const struct px_rclip_save *save, const struct px_rclip *rclips, uint32_t rclip_count,
    uint32_t *fb, int32_t stride) {
    for (int i = 0; i < save->count; i++) {
        wui_tk_rect2i r = save->rects[i];
        const uint32_t *saved = save->buf + save->offsets[i];
        for (int32_t y = 0; y < r.height; y++) {
            int32_t py = r.y + y;
            uint32_t *row = fb + (size_t)py * (size_t)stride + r.x;
            const uint32_t *srow = saved + (size_t)y * (size_t)r.width;
            for (int32_t x = 0; x < r.width; x++) {
                int32_t pxx = r.x + x;
                int cov = 255;
                for (uint32_t c = 0u; c < rclip_count && cov > 0; c++) {
                    const struct px_rclip *rc = &rclips[c];
                    int m = wui_tk_shape_rrect_radii_cov(
                        (float)pxx, (float)py, (float)rc->box.x, (float)rc->box.y,
                        (float)rc->box.width, (float)rc->box.height,
                        rc->radii[0], rc->radii[1], rc->radii[2], rc->radii[3]);
                    cov = (cov == 255) ? m : ((cov * m + 127) / 255);
                }
                if (cov == 0) {
                    row[x] = srow[x];
                } else if (cov < 255) {
                    row[x] = px_lerp_argb(row[x], srow[x], (uint8_t)cov);
                }
            }
        }
    }
}

static const char *render_scene_cpu_clipped_images(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    const wui_tk_grid_font *ui_font,
    const wui_tk_cpu_image_source *images,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i clip,
    uint32_t skip_draw_before,
    wui_tk_cpu_grid_slot_fn grid_slot_cb,
    void *grid_slot_user) {
    if (!out_xrgb || !wui_tk_scene_is_valid(scene) ||
        width <= 0 || height <= 0 || stride_pixels < width) {
        return "Invalid CPU scene or target";
    }
    wui_tk_rect2i full = wui_tk_rect2i_make(0, 0, width, height);
    wui_tk_rect2i active = wui_tk_rect2i_is_empty(clip)
        ? full
        : wui_tk_rect2i_intersect(clip, full);
    if (wui_tk_rect2i_is_empty(active)) {
        return "Empty clip";
    }

    wui_tk_font_instance *fi = NULL;
    bool fi_resolved = false;
    struct px_text_lut_cache lut_cache = {0};
    struct px_rrect_corner_cache *rrect_cache = &g_px_rrect_cache_tls;
    const struct wui_tk_render_kernels *k = px_scene_kernels();
    wui_tk_srgb_ensure_luts();

    const wui_tk_rect2i target = active;
    wui_tk_rect2i inline_stack[32];
    wui_tk_rect2i *stack = inline_stack;
    uint32_t stack_cap = sizeof(inline_stack) / sizeof(inline_stack[0]);
    uint32_t depth = 0u;

    struct px_rclip inline_rclips[16];
    struct px_rclip *rclips = inline_rclips;
    uint32_t rclip_cap = sizeof(inline_rclips) / sizeof(inline_rclips[0]);
    uint32_t rclip_count = 0u;
    struct px_rclip_save rclip_save;
    rclip_save.count = 0;
    rclip_save.buf = rclip_save.inline_buf;
    rclip_save.cap = sizeof(rclip_save.inline_buf) / sizeof(rclip_save.inline_buf[0]);

    /* For pixel-only scenes the compact damage keys map one-to-one to
     * operations. Reject offscreen ink before fetching the much larger op.
     * Empty keys include clip pushes and pops that must still execute. */
    const wui_tk_scene_op_key *keys = scene->op_key_count == scene->op_count
        ? scene->op_keys : NULL;
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        if (keys && keys[i].ink.width > 0 &&
            (keys[i].ink.height <= 0 || wui_tk_render_ink_outside(keys[i].ink, target))) {
            continue;
        }
        const wui_tk_scene_op *op = &scene->ops[i];
        if (!(op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)) {
            continue;
        }
        if (i < skip_draw_before &&
            op->kind != WUI_TK_OP_PUSH_CLIP && op->kind != WUI_TK_OP_POP_CLIP) {
            continue;
        }
        switch (op->kind) {
        case WUI_TK_OP_PUSH_CLIP:
            if (depth == stack_cap) {
                bool was_inline = stack == inline_stack;
                wui_tk_rect2i *heap = was_inline ? NULL : stack;
                if (WUI_TK_GROW(heap, stack_cap, depth + 1u)) {
                    if (was_inline) {
                        memcpy(heap, inline_stack, sizeof(inline_stack));
                    }
                    stack = heap;
                }
            }
            if (depth < stack_cap) {
                stack[depth] = active;
            }
            depth++;
            active = wui_tk_rect2i_intersect(active, op->bounds_px);
            if (!wui_tk_rect2i_is_empty(op->bounds_px)) {
                int32_t max_r = wui_tk_min_i32(op->bounds_px.width, op->bounds_px.height) / 2;
                float clamped[4];
                bool any_r = false;
                for (int c = 0; c < 4; c++) {
                    int32_t rv = px_nonneg_i32(op->corner_radii[c]);
                    if (rv > max_r) rv = max_r;
                    clamped[c] = (float)rv;
                    if (rv > 0) any_r = true;
                }
                if (any_r) {
                    if (rclip_count == rclip_cap) {
                        bool was_inline = rclips == inline_rclips;
                        struct px_rclip *heap = was_inline ? NULL : rclips;
                        if (WUI_TK_GROW(heap, rclip_cap, rclip_count + 1u)) {
                            if (was_inline) {
                                memcpy(heap, inline_rclips, sizeof(inline_rclips));
                            }
                            rclips = heap;
                        }
                    }
                    if (rclip_count < rclip_cap) {
                        rclips[rclip_count++] = (struct px_rclip){
                            .box = op->bounds_px,
                            .radii = { clamped[0], clamped[1], clamped[2], clamped[3] },
                            .push_depth = depth,
                        };
                    }
                }
            }
            break;
        case WUI_TK_OP_POP_CLIP:
            if (depth > 0u) {
                while (rclip_count > 0u && rclips[rclip_count - 1u].push_depth >= depth) {
                    rclip_count--;
                }
                depth--;
                active = depth < stack_cap ? stack[depth] : px_clip_after_pop(scene, i, target);
            }
            break;
        case WUI_TK_OP_RECT:
        case WUI_TK_OP_BLEND_RECT: {
            if (px_op_outside_clip(op, active)) {
                break;
            }
            if (rclip_count == 0u && op->blend == WUI_TK_BLEND_PREMUL &&
                !(op->flags & WUI_TK_OP_FLAG_RECT_F) &&
                (op->kind == WUI_TK_OP_BLEND_RECT || px_nonneg_i32(op->corner_radii[0]) <= 0)) {
                uint32_t col0 = wui_tk_color_to_argb32(op->color0);
                uint8_t a0 = (op->kind == WUI_TK_OP_BLEND_RECT)
                    ? op->opacity
                    : (uint8_t)(col0 >> 24);
                if (a0 > 0u && a0 < 255u && i + 1u < scene->op_count) {
                    struct px_batch_rect batch[PX_BLEND_RECT_BATCH_MAX];
                    int nb = 0;
                    uint32_t j = i;
                    wui_tk_rect2i fb_rect = wui_tk_rect2i_make(0, 0, width, height);
                    for (; j < scene->op_count && nb < PX_BLEND_RECT_BATCH_MAX; j++) {
                        const wui_tk_scene_op *nop = &scene->ops[j];
                        if (!(nop->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)) {
                            continue;
                        }
                        if ((nop->kind != WUI_TK_OP_BLEND_RECT && nop->kind != WUI_TK_OP_RECT) ||
                            nop->blend != WUI_TK_BLEND_PREMUL ||
                            (nop->flags & WUI_TK_OP_FLAG_RECT_F) != 0u ||
                            (nop->kind == WUI_TK_OP_RECT && px_nonneg_i32(nop->corner_radii[0]) > 0)) {
                            break;
                        }
                        uint32_t c = wui_tk_color_to_argb32(nop->color0);
                        uint8_t a = (nop->kind == WUI_TK_OP_BLEND_RECT)
                            ? nop->opacity
                            : (uint8_t)(c >> 24);
                        if (a == 255u) {
                            break;
                        }
                        if (!a) {
                            continue;
                        }
                        wui_tk_rect2i cr = wui_tk_rect2i_intersect(
                            wui_tk_rect2i_intersect(nop->bounds_px, active), fb_rect);
                        if (wui_tk_rect2i_is_empty(cr)) {
                            continue;
                        }
                        if (nop->kind == WUI_TK_OP_BLEND_RECT) {
                            c |= 0xFF000000u;
                        }
                        batch[nb++] = (struct px_batch_rect){
                            .x0 = cr.x,
                            .y0 = cr.y,
                            .x1 = cr.x + cr.width,
                            .y1 = cr.y + cr.height,
                            .color = c,
                            .fg_l = (int)wui_tk_blend_lum16_raw(c),
                            .a = a,
                        };
                    }
                    if (nb >= 2) {
                        bool overlap = false;
                        for (int a = 0; a < nb && !overlap; a++) {
                            for (int b = a + 1; b < nb; b++) {
                                if (batch[a].x0 < batch[b].x1 && batch[b].x0 < batch[a].x1 &&
                                    batch[a].y0 < batch[b].y1 && batch[b].y0 < batch[a].y1) {
                                    overlap = true;
                                    break;
                                }
                            }
                        }
                        if (overlap) {
                            px_blend_rect_batch(k, out_xrgb, stride_pixels, batch, nb);
                            i = j - 1u;
                            break;
                        }
                    }
                }
            }
            bool masked = rclip_count != 0u && px_rclips_save_bg(
                &rclip_save, rclips, rclip_count,
                wui_tk_rect2i_intersect(op->bounds_px, active), out_xrgb, stride_pixels);
            if ((op->flags & WUI_TK_OP_FLAG_RECT_F) != 0u) {
                px_paint_float_op(out_xrgb, stride_pixels, width, height, scene, op, active);
            } else {
                uint32_t col = wui_tk_color_to_argb32(op->color0);
                int32_t radius = px_nonneg_i32(op->corner_radii[0]);
                int32_t stroke = px_nonneg_i32(op->stroke_width);
                if (op->kind == WUI_TK_OP_RECT && radius > 0 &&
                    op->blend == WUI_TK_BLEND_PREMUL) {
                    if (stroke > 0) {
                        px_paint_rounded_rect_stroke(
                            k, &lut_cache, rrect_cache, out_xrgb, stride_pixels, width, height,
                            op->bounds_px, radius, stroke, active, col);
                    } else {
                        px_paint_rounded_rect(
                            k, &lut_cache, rrect_cache, out_xrgb, stride_pixels, width, height,
                            op->bounds_px, radius, active, col);
                    }
                } else {
                    int alpha = (op->kind == WUI_TK_OP_BLEND_RECT) ? (int)op->opacity : -1;
                    if (op->blend != WUI_TK_BLEND_PREMUL) {
                        px_paint_rect_mode(out_xrgb, stride_pixels, width, height,
                                           op->bounds_px, active, col, alpha, op->blend);
                    } else {
                        px_paint_rect(k, out_xrgb, stride_pixels, width, height,
                                      op->bounds_px, active, col, alpha);
                    }
                }
            }
            if (masked) {
                px_rclips_apply_mask(&rclip_save, rclips, rclip_count, out_xrgb, stride_pixels);
            }
            break;
        }
        case WUI_TK_OP_PATH:
        case WUI_TK_OP_LINEAR_GRADIENT:
        case WUI_TK_OP_RADIAL_GRADIENT:
            if (!px_op_outside_clip(op, active)) {
                bool masked = rclip_count != 0u && px_rclips_save_bg(
                    &rclip_save, rclips, rclip_count,
                    wui_tk_rect2i_intersect(op->bounds_px, active), out_xrgb, stride_pixels);
                px_paint_float_op(out_xrgb, stride_pixels, width, height, scene, op, active);
                if (masked) {
                    px_rclips_apply_mask(&rclip_save, rclips, rclip_count, out_xrgb, stride_pixels);
                }
            }
            break;
        case WUI_TK_OP_WAVY_UNDERLINE: {
            wui_tk_rect2i vis = wui_tk_rect2i_intersect(op->bounds_px, active);
            struct wui_tk_wave_walk walk;
            if (!wui_tk_wave_begin(&walk, op, vis)) {
                break;
            }
            bool masked = rclip_count != 0u && px_rclips_save_bg(
                &rclip_save, rclips, rclip_count, vis, out_xrgb, stride_pixels);
            uint32_t color = wui_tk_color_to_argb32(op->color0);
            wui_tk_rect2i r;
            while (wui_tk_wave_next(&walk, &r)) {
                if (op->blend == WUI_TK_BLEND_PREMUL) {
                    uint32_t *dst = out_xrgb + (size_t)r.y * (size_t)stride_pixels + r.x;
                    px_blend_rect_2d(k, dst, stride_pixels, r.width, r.height,
                                     color, op->color0.a, NULL);
                } else {
                    px_paint_rect_mode(out_xrgb, stride_pixels, width, height,
                                       r, active, color, -1, op->blend);
                }
            }
            if (masked) {
                px_rclips_apply_mask(&rclip_save, rclips, rclip_count, out_xrgb, stride_pixels);
            }
            break;
        }
        case WUI_TK_OP_CIRCLE:
            if (!px_op_outside_clip(op, active)) {
                bool masked = rclip_count != 0u && px_rclips_save_bg(
                    &rclip_save, rclips, rclip_count,
                    wui_tk_rect2i_intersect(op->bounds_px, active), out_xrgb, stride_pixels);
                px_paint_circle(k, out_xrgb, stride_pixels, width, height,
                                op->bounds_px, px_nonneg_i32(op->param0), active,
                                wui_tk_color_to_argb32(op->color0), op->opacity);
                if (masked) {
                    px_rclips_apply_mask(&rclip_save, rclips, rclip_count, out_xrgb, stride_pixels);
                }
            }
            break;
        case WUI_TK_OP_SHADOW:
            if (!px_op_outside_clip(op, active)) {
                bool masked = rclip_count != 0u && px_rclips_save_bg(
                    &rclip_save, rclips, rclip_count,
                    wui_tk_rect2i_intersect(op->bounds_px, active), out_xrgb, stride_pixels);
                px_paint_shadow(k, &lut_cache, out_xrgb, stride_pixels, width, height,
                                op->bounds_px, px_nonneg_i32(op->corner_radii[0]),
                                px_nonneg_i32(op->stroke_width), active,
                                wui_tk_color_to_argb32(op->color0));
                if (masked) {
                    px_rclips_apply_mask(&rclip_save, rclips, rclip_count, out_xrgb, stride_pixels);
                }
            }
            break;
        case WUI_TK_OP_GRID_SLOT:
            if (grid_slot_cb) {
                wui_tk_rect2i slot_clip = wui_tk_rect2i_intersect(active, op->bounds_px);
                if (!wui_tk_rect2i_is_empty(slot_clip)) {
                    bool masked = rclip_count != 0u && px_rclips_save_bg(
                        &rclip_save, rclips, rclip_count, slot_clip, out_xrgb, stride_pixels);
                    grid_slot_cb(grid_slot_user, op->data_offset, op->bounds_px, slot_clip,
                                 out_xrgb, width, height, stride_pixels);
                    if (masked) {
                        px_rclips_apply_mask(&rclip_save, rclips, rclip_count,
                                             out_xrgb, stride_pixels);
                    }
                }
            }
            break;
        case WUI_TK_OP_GRID_TEXT: {
            if (!fonts) {
                break;
            }
            wui_tk_rect2i text_clip =
                wui_tk_rect2i_intersect(active, keys ? keys[i].ink : wui_tk_scene_grid_text_ink(scene, op));
            if (wui_tk_rect2i_is_empty(text_clip)) {
                break;
            }
            if (!fi_resolved) {
                wui_tk_grid_font desc = ui_font ? *ui_font : (wui_tk_grid_font){0};
                fi = wui_tk_grid_font_resolve(fonts, &desc);
                lut_cache.luts = px_luts_get();
                fi_resolved = true;
            }
            if (fi) {
                bool masked = rclip_count != 0u && px_rclips_save_bg(
                    &rclip_save, rclips, rclip_count, text_clip, out_xrgb, stride_pixels);
                px_paint_text(k, &lut_cache, fi, out_xrgb, stride_pixels, width, height,
                              scene, op, text_clip);
                if (masked) {
                    px_rclips_apply_mask(&rclip_save, rclips, rclip_count, out_xrgb, stride_pixels);
                }
            }
            break;
        }
        case WUI_TK_OP_TEXT_RUN: {
            if (!fonts) {
                break;
            }
            wui_tk_rect2i text_clip =
                wui_tk_rect2i_intersect(active, keys ? keys[i].ink : wui_tk_scene_text_run_ink(op));
            if (wui_tk_rect2i_is_empty(text_clip)) {
                break;
            }
            if (!lut_cache.luts) {
                lut_cache.luts = px_luts_get();
            }
            bool masked = rclip_count != 0u && px_rclips_save_bg(
                &rclip_save, rclips, rclip_count, text_clip, out_xrgb, stride_pixels);
            px_paint_text_run(k, &lut_cache, fonts, out_xrgb, stride_pixels, scene, op, text_clip);
            if (masked) {
                px_rclips_apply_mask(&rclip_save, rclips, rclip_count, out_xrgb, stride_pixels);
            }
            break;
        }
        case WUI_TK_OP_IMAGE:
            if (!px_op_outside_clip(op, active)) {
                bool masked = rclip_count != 0u && px_rclips_save_bg(
                    &rclip_save, rclips, rclip_count,
                    wui_tk_rect2i_intersect(op->bounds_px, active), out_xrgb, stride_pixels);
                if ((op->flags & WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS) != 0u) {
                    (void)px_paint_image(
                        k->isa, out_xrgb, stride_pixels, width, height, scene, op, active);
                } else {
                    px_paint_gpu_image(
                        out_xrgb, stride_pixels, width, height, images, op, active);
                }
                if (masked) {
                    px_rclips_apply_mask(&rclip_save, rclips, rclip_count, out_xrgb, stride_pixels);
                }
            }
            break;
        default:
            break;
        }
    }
    if (rclip_save.buf != rclip_save.inline_buf) {
        free(rclip_save.buf);
    }
    if (rclips != inline_rclips) {
        free(rclips);
    }
    if (stack != inline_stack) {
        free(stack);
    }
    return NULL;
}

void wui_tk_render_scene_cpu_clipped_ex(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    const wui_tk_grid_font *ui_font,
    const wui_tk_cpu_image_source *images,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i clip,
    uint32_t skip_draw_before,
    wui_tk_cpu_grid_slot_fn grid_slot_cb,
    void *grid_slot_user) {
    render_scene_cpu_clipped_images(
        scene, fonts, ui_font, images, out_xrgb, width, height, stride_pixels, clip,
        skip_draw_before, grid_slot_cb, grid_slot_user);
}

void wui_tk_render_scene_cpu_clipped(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    const wui_tk_grid_font *ui_font,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i clip) {
    struct wui_tk_render_span span = wui_tk_render_begin();
    const char *reason = render_scene_cpu_clipped_images(
        scene, fonts, ui_font, NULL, out_xrgb, width, height, stride_pixels, clip,
        0u, NULL, NULL);
    if (span.session) {
        wui_tk_session_render(span.session, "Render clipped scene", span.start_ns, "CPU", reason);
    }
}

wui_tk_status wui_tk_render_scene_cpu_rgba8(
    const wui_tk_scene *scene,
    const wui_tk_glyph_atlas_view *atlas,
    uint8_t *out_rgba8,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms) {
    struct wui_tk_render_span span = wui_tk_render_begin();
    wui_tk_status status = wui_tk_render_scene_cpu_rgba8_images(
        scene, NULL, atlas, NULL, out_rgba8, width, height, stride_bytes,
        paint_clip, clear, dpr, frame_time_ms);
    return wui_tk_render_end(span, "Render RGBA", NULL, status);
}

wui_tk_status wui_tk_render_scene_cpu_rgba8_images(
    const wui_tk_scene *scene,
    wui_tk_font_session *fonts,
    const wui_tk_glyph_atlas_view *atlas,
    const wui_tk_cpu_image_source *images,
    uint8_t *out_rgba8,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms) {
    if (!scene || !out_rgba8 || width <= 0 || height <= 0 ||
        (int64_t)stride_bytes < (int64_t)width * 4) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!wui_tk_scene_is_valid(scene)) {
        return WUI_TK_ERR_VALIDATION;
    }

    wui_tk_rect2i target = wui_tk_rect2i_make(0, 0, width, height);
    if (!wui_tk_rect2i_is_empty(paint_clip)) {
        target = wui_tk_rect2i_intersect(target, paint_clip);
        if (wui_tk_rect2i_is_empty(target)) {
            return WUI_TK_OK;
        }
    }

    /* Always render into an owned uint32_t buffer before writing RGBA8 bytes into
     * out_rgba8 so callers backed by uint8_t[] arrays never hit strict-aliasing UB. */
    if ((size_t)width > SIZE_MAX / sizeof(uint32_t) ||
        (size_t)height > SIZE_MAX / ((size_t)width * sizeof(uint32_t))) {
        return WUI_TK_ERR_OVERFLOW;
    }
    size_t total_px = (size_t)width * (size_t)height;
    uint32_t inline_tmp[4096];
    uint32_t *tmp = total_px <= (sizeof(inline_tmp) / sizeof(inline_tmp[0]))
        ? inline_tmp
        : (uint32_t *)malloc(total_px * sizeof(uint32_t));
    if (!tmp) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_status st = wui_tk_render_scene_cpu_images(
        scene, fonts, atlas, images, tmp, width, height, width, target, clear, dpr, frame_time_ms);
    if (st == WUI_TK_OK) {
        int32_t y_end = target.y + target.height;
        int32_t x_end = target.x + target.width;
#if defined(WUI_TK_KERNEL_NEON) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        static const uint8_t swiz_idx[16] = {
            2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15
        };
        uint8x16_t swiz = vld1q_u8(swiz_idx);
        for (int32_t y = target.y; y < y_end; y++) {
            uint8_t *dst = out_rgba8 + (size_t)y * (size_t)stride_bytes;
            const uint32_t *src = tmp + (size_t)y * (size_t)width;
            int32_t x = target.x;
            for (; x + 16 <= x_end; x += 16) {
                uint8_t *p = dst + (size_t)x * 4u;
                const uint8_t *s = (const uint8_t *)(const void *)(src + x);
                vst1q_u8(p, vqtbl1q_u8(vld1q_u8(s), swiz));
                vst1q_u8(p + 16, vqtbl1q_u8(vld1q_u8(s + 16), swiz));
                vst1q_u8(p + 32, vqtbl1q_u8(vld1q_u8(s + 32), swiz));
                vst1q_u8(p + 48, vqtbl1q_u8(vld1q_u8(s + 48), swiz));
            }
            for (; x + 4 <= x_end; x += 4) {
                uint8_t *p = dst + (size_t)x * 4u;
                const uint8_t *s = (const uint8_t *)(const void *)(src + x);
                vst1q_u8(p, vqtbl1q_u8(vld1q_u8(s), swiz));
            }
            for (; x < x_end; x++) {
                uint32_t argb = src[x];
                uint8_t *p = dst + (size_t)x * 4u;
                p[0] = (uint8_t)((argb >> 16) & 0xFFu);
                p[1] = (uint8_t)((argb >> 8) & 0xFFu);
                p[2] = (uint8_t)(argb & 0xFFu);
                p[3] = (uint8_t)((argb >> 24) & 0xFFu);
            }
        }
#else
        for (int32_t y = target.y; y < y_end; y++) {
            uint8_t *dst = out_rgba8 + (size_t)y * (size_t)stride_bytes;
            const uint32_t *src = tmp + (size_t)y * (size_t)width;
            for (int32_t x = target.x; x < x_end; x++) {
                uint32_t argb = src[x];
                uint8_t *p = dst + (size_t)x * 4u;
                p[0] = (uint8_t)((argb >> 16) & 0xFFu);
                p[1] = (uint8_t)((argb >> 8) & 0xFFu);
                p[2] = (uint8_t)(argb & 0xFFu);
                p[3] = (uint8_t)((argb >> 24) & 0xFFu);
            }
        }
#endif
    }
    if (tmp != inline_tmp) {
        free(tmp);
    }
    return st;
}
