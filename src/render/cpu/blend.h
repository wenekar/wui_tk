/* Internal 8-bit sRGB linear-light blending tables and pixel helpers. */

#ifndef WUI_TK_RENDER_CPU_BLEND_H
#define WUI_TK_RENDER_CPU_BLEND_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "render/cpu/pair_lut.h"
#include "wui_tk/render.h"

extern _Atomic bool wui_tk_srgb_luts_ready;

static inline void wui_tk_srgb_ensure_luts(void) {
    if (!atomic_load_explicit(&wui_tk_srgb_luts_ready, memory_order_acquire)) {
        wui_tk_srgb_build_luts();
    }
}

static inline uint32_t wui_tk_blend_div255_wide(uint32_t t) {
    uint32_t h = t >> 8;
    uint32_t z = h + (t & 255u) + 1u;
    return h + ((z + (z << 8)) >> 16);
}

static inline uint64_t wui_tk_blend_inv_u40(uint32_t adiff) {
    /* The ceiling reciprocal at 2^40 is exact for a numerator up to
     * 65535 * 255 + 32767 and a denominator in [1, 65535]. */
    return (((uint64_t)1u << 40) + (uint64_t)adiff - 1u) / (uint64_t)adiff;
}

static inline uint8_t wui_tk_blend_channel_lin_raw(uint32_t lfg, uint32_t lbg, uint32_t alpha) {
    uint32_t t = lfg * alpha + lbg * (255u - alpha) + 127u;
    uint32_t d = (uint32_t)(((uint64_t)t * UINT64_C(0x808081)) >> 31);
    return wui_tk_srgb_from_linear[d];
}

static inline unsigned wui_tk_blend_channel(unsigned fg, unsigned bg, unsigned a) {
    wui_tk_srgb_ensure_luts();
    return wui_tk_blend_channel_lut((uint8_t)fg, (uint8_t)bg, (uint8_t)a);
}

static inline unsigned wui_tk_blend_lum16_raw(uint32_t rgb) {
    uint32_t n = 2126u * wui_tk_srgb_to_linear[(rgb >> 16) & 0xFFu] +
                 7152u * wui_tk_srgb_to_linear[(rgb >> 8) & 0xFFu] +
                  722u * wui_tk_srgb_to_linear[rgb & 0xFFu] + 5000u;
    return (unsigned)(((uint64_t)n * UINT64_C(3518437209)) >> 45);
}

static inline unsigned wui_tk_blend_lum16(uint32_t rgb) {
    wui_tk_srgb_ensure_luts();
    return wui_tk_blend_lum16_raw(rgb);
}

static inline uint8_t wui_tk_srgb_coverage_inv(
    int fg_s, int bg_s, int bg_l, int diff, uint64_t inv, uint8_t a) {
    int mix = fg_s * (int)a + bg_s * (255 - (int)a);
    int i = (mix + 1 + (mix >> 8)) >> 8;
    int f = mix - i * 255;
    int lo = wui_tk_srgb_to_linear[i];
    int hi = wui_tk_srgb_to_linear[i + 1];
    int delta = (hi - lo) * f;
    int blend_l = lo + (delta >= 0
        ? (int)wui_tk_blend_div255_wide((uint32_t)delta)
        : -(int)wui_tk_blend_div255_wide((uint32_t)(-delta)));
    uint32_t adiff = (uint32_t)(diff > 0 ? diff : -diff);
    uint32_t adiff_bl = (uint32_t)(diff > 0 ? (blend_l - bg_l) : (bg_l - blend_l));
    uint32_t c = (uint32_t)((((uint64_t)adiff_bl * 255u + (adiff >> 1)) * inv) >> 40);
    return (uint8_t)(c > 255u ? 255u : c);
}

static inline uint8_t wui_tk_srgb_coverage_raw(int fg_s, int bg_s, uint8_t a) {
    int bg_l = wui_tk_srgb_to_linear[bg_s];
    int diff = (int)wui_tk_srgb_to_linear[fg_s] - bg_l;
    if (!diff) {
        return a;
    }
    uint32_t adiff = (uint32_t)(diff > 0 ? diff : -diff);
    return wui_tk_srgb_coverage_inv(fg_s, bg_s, bg_l, diff, wui_tk_blend_inv_u40(adiff), a);
}

static inline uint8_t wui_tk_srgb_coverage(int fg_s, int bg_s, uint8_t a) {
    return wui_tk_srgb_coverage_raw(fg_s, bg_s, a);
}

static inline uint8_t wui_tk_blend_correct_coverage_raw(int fg_l, int bg_l, uint8_t a) {
    int diff = fg_l - bg_l;
    if (diff > -66 && diff < 66) {
        return a;
    }
    return wui_tk_srgb_coverage_raw(wui_tk_srgb_from_linear[fg_l],
                                    wui_tk_srgb_from_linear[bg_l], a);
}

static inline uint8_t wui_tk_blend_correct_coverage(int fg_l, int bg_l, uint8_t a) {
    int diff = fg_l - bg_l;
    if (diff > -66 && diff < 66) {
        return a;
    }
    wui_tk_srgb_ensure_luts();
    return wui_tk_srgb_coverage_raw(wui_tk_srgb_from_linear[fg_l],
                                    wui_tk_srgb_from_linear[bg_l], a);
}

static inline uint8_t wui_tk_blend_correct_channel_raw(int fg_c, int bg_c, uint8_t cov) {
    if (!cov || cov == 255u || fg_c == bg_c) {
        return cov;
    }
    int fg_l = wui_tk_srgb_to_linear[fg_c & 0xFF];
    int bg_l = wui_tk_srgb_to_linear[bg_c & 0xFF];
    int diff = fg_l - bg_l;
    if (diff > -66 && diff < 66) {
        return cov;
    }
    uint32_t adiff = (uint32_t)(diff > 0 ? diff : -diff);
    return wui_tk_srgb_coverage_inv(
        fg_c & 0xFF, bg_c & 0xFF, bg_l, diff, wui_tk_blend_inv_u40(adiff), cov);
}

static inline uint8_t wui_tk_blend_correct_channel(int fg_c, int bg_c, uint8_t cov) {
    if (!cov || cov == 255u || fg_c == bg_c) {
        return cov;
    }
    wui_tk_srgb_ensure_luts();
    return wui_tk_blend_correct_channel_raw(fg_c, bg_c, cov);
}

static inline uint32_t wui_tk_blend_subpx_raw(uint32_t fg, uint32_t bg,
                                              uint8_t subpx_r, uint8_t subpx_g, uint8_t subpx_b) {
    if (!subpx_r && !subpx_g && !subpx_b) {
        return bg;
    }
    unsigned fg_r = (fg >> 16) & 0xFFu;
    unsigned fg_g = (fg >> 8) & 0xFFu;
    unsigned fg_b = fg & 0xFFu;
    unsigned bg_r = (bg >> 16) & 0xFFu;
    unsigned bg_g = (bg >> 8) & 0xFFu;
    unsigned bg_b = bg & 0xFFu;

    uint8_t ar = wui_tk_blend_correct_channel_raw((int)fg_r, (int)bg_r, subpx_r);
    uint8_t ag = wui_tk_blend_correct_channel_raw((int)fg_g, (int)bg_g, subpx_g);
    uint8_t ab = wui_tk_blend_correct_channel_raw((int)fg_b, (int)bg_b, subpx_b);

    unsigned r = wui_tk_blend_channel_lut((uint8_t)fg_r, (uint8_t)bg_r, ar);
    unsigned g = wui_tk_blend_channel_lut((uint8_t)fg_g, (uint8_t)bg_g, ag);
    unsigned b = wui_tk_blend_channel_lut((uint8_t)fg_b, (uint8_t)bg_b, ab);

    unsigned out_a = wui_tk_blend_out_alpha(
        bg >> 24, wui_tk_blend_max3(subpx_r, subpx_g, subpx_b));
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

static inline uint32_t wui_tk_blend_subpx(uint32_t fg, uint32_t bg,
                                          uint8_t subpx_r, uint8_t subpx_g, uint8_t subpx_b) {
    if (!subpx_r && !subpx_g && !subpx_b) {
        return bg;
    }
    wui_tk_srgb_ensure_luts();
    return wui_tk_blend_subpx_raw(fg, bg, subpx_r, subpx_g, subpx_b);
}

static inline void wui_tk_blend_build_subpx_channel_u8_raw(
    uint8_t out[256], unsigned fg_c, unsigned bg_c) {
    if (fg_c == bg_c) {
        for (int c = 0; c < 256; c++) {
            out[c] = (uint8_t)bg_c;
        }
        return;
    }
    int fg_l = wui_tk_srgb_to_linear[fg_c];
    int bg_l = wui_tk_srgb_to_linear[bg_c];
    int diff = fg_l - bg_l;
    uint32_t adiff = (uint32_t)(diff > 0 ? diff : -diff);
    out[0] = (uint8_t)bg_c;
    if (adiff < 66u) {
        for (int c = 1; c < 255; c++) {
            out[c] = wui_tk_blend_channel_lin_raw((uint32_t)fg_l, (uint32_t)bg_l, (uint32_t)c);
        }
    } else {
        uint64_t inv = wui_tk_blend_inv_u40(adiff);
        int fg_s = (int)fg_c;
        int bg_s = (int)bg_c;
        uint32_t half = adiff >> 1;
        for (int c = 1; c < 255; c++) {
            int mix = fg_s * c + bg_s * (255 - c);
            int i = (mix + 1 + (mix >> 8)) >> 8;
            int f = mix - i * 255;
            int lo = wui_tk_srgb_to_linear[i];
            int hi = wui_tk_srgb_to_linear[i + 1];
            int blend_l = lo + (int)wui_tk_blend_div255_wide((uint32_t)((hi - lo) * f));
            uint32_t adiff_bl = (uint32_t)(diff > 0 ? (blend_l - bg_l) : (bg_l - blend_l));
            uint32_t a = (uint32_t)((((uint64_t)adiff_bl * 255u + half) * inv) >> 40);
            if (a > 255u) {
                a = 255u;
            }
            out[c] = wui_tk_blend_channel_lin_raw((uint32_t)fg_l, (uint32_t)bg_l, a);
        }
    }
    out[255] = (uint8_t)fg_c;
}

static inline void wui_tk_blend_build_subpx_channel_range_raw(
    uint32_t *out, int shift, unsigned fg_c, unsigned bg_c, int limit) {
    uint32_t bg_s = (uint32_t)bg_c << shift;
    if (fg_c == bg_c) {
        for (int c = 0; c <= limit; c++) {
            out[c] = bg_s;
        }
        return;
    }
    int fg_l = wui_tk_srgb_to_linear[fg_c];
    int bg_l = wui_tk_srgb_to_linear[bg_c];
    int diff = fg_l - bg_l;
    uint32_t adiff = (uint32_t)(diff > 0 ? diff : -diff);
    int end = limit < 255 ? limit : 254;
    out[0] = bg_s;
    if (adiff < 66u) {
        for (int c = 1; c <= end; c++) {
            out[c] = (uint32_t)wui_tk_blend_channel_lin_raw(
                (uint32_t)fg_l, (uint32_t)bg_l, (uint32_t)c) << shift;
        }
    } else {
        uint64_t inv = wui_tk_blend_inv_u40(adiff);
        int fg_s = (int)fg_c;
        int bg_s_i = (int)bg_c;
        uint32_t half = adiff >> 1;
        for (int c = 1; c <= end; c++) {
            int mix = fg_s * c + bg_s_i * (255 - c);
            int i = (mix + 1 + (mix >> 8)) >> 8;
            int f = mix - i * 255;
            int lo = wui_tk_srgb_to_linear[i];
            int hi = wui_tk_srgb_to_linear[i + 1];
            int blend_l = lo + (int)wui_tk_blend_div255_wide((uint32_t)((hi - lo) * f));
            uint32_t adiff_bl = (uint32_t)(diff > 0 ? (blend_l - bg_l) : (bg_l - blend_l));
            uint32_t a = (uint32_t)((((uint64_t)adiff_bl * 255u + half) * inv) >> 40);
            if (a > 255u) {
                a = 255u;
            }
            out[c] = (uint32_t)wui_tk_blend_channel_lin_raw(
                (uint32_t)fg_l, (uint32_t)bg_l, a) << shift;
        }
    }
    if (limit == 255) {
        out[255] = (uint32_t)fg_c << shift;
    }
}

static inline void wui_tk_blend_build_subpx_channel(uint32_t *out, int shift,
                                                    unsigned fg_c, unsigned bg_c) {
    wui_tk_srgb_ensure_luts();
    wui_tk_blend_build_subpx_channel_range_raw(out, shift, fg_c, bg_c, 255);
}

static inline void wui_tk_blend_build_subpx_lut(struct wui_tk_subpx_lut *lut,
                                                uint32_t fg, uint32_t bg) {
    wui_tk_srgb_ensure_luts();
    wui_tk_blend_build_subpx_channel_range_raw(lut->r, 16, (fg >> 16) & 0xFFu, (bg >> 16) & 0xFFu, 255);
    wui_tk_blend_build_subpx_channel_range_raw(lut->g, 8, (fg >> 8) & 0xFFu, (bg >> 8) & 0xFFu, 255);
    wui_tk_blend_build_subpx_channel_range_raw(lut->b, 0, fg & 0xFFu, bg & 0xFFu, 255);
}

static inline uint32_t wui_tk_blend_subpx_lut(const struct wui_tk_subpx_lut *lut,
                                              uint32_t bg,
                                              uint8_t subpx_r, uint8_t subpx_g, uint8_t subpx_b) {
    if (!subpx_r && !subpx_g && !subpx_b) {
        return bg;
    }
    unsigned bg_a = bg >> 24;
    unsigned rgb = lut->r[subpx_r] | lut->g[subpx_g] | lut->b[subpx_b];
    if (bg_a == 255u) {
        return 0xFF000000u | rgb;
    }
    unsigned out_a = wui_tk_blend_out_alpha(
        bg_a, wui_tk_blend_max3(subpx_r, subpx_g, subpx_b));
    return (out_a << 24) | rgb;
}

static inline uint32_t wui_tk_blend_px_lum_raw(uint32_t fg, uint32_t bg,
                                               int fg_l, int bg_l, uint8_t a) {
    if (!a) {
        return bg;
    }
    if (a == 255u) {
        return fg;
    }
    a = wui_tk_blend_correct_coverage_raw(fg_l, bg_l, a);
    if (!a) {
        return bg;
    }
    if (a == 255u) {
        return fg;
    }
    unsigned r = wui_tk_blend_channel_lut((uint8_t)((fg >> 16) & 0xFFu), (uint8_t)((bg >> 16) & 0xFFu), a);
    unsigned g = wui_tk_blend_channel_lut((uint8_t)((fg >> 8) & 0xFFu), (uint8_t)((bg >> 8) & 0xFFu), a);
    unsigned b = wui_tk_blend_channel_lut((uint8_t)(fg & 0xFFu), (uint8_t)(bg & 0xFFu), a);
    unsigned out_a = wui_tk_blend_out_alpha(bg >> 24, a);
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

static inline uint32_t wui_tk_blend_px_lum(uint32_t fg, uint32_t bg,
                                           int fg_l, int bg_l, uint8_t a) {
    if (!a) {
        return bg;
    }
    if (a == 255u) {
        return fg;
    }
    wui_tk_srgb_ensure_luts();
    return wui_tk_blend_px_lum_raw(fg, bg, fg_l, bg_l, a);
}

static inline uint32_t wui_tk_blend_px(uint32_t fg, uint32_t bg, uint8_t a) {
    if (!a) {
        return bg;
    }
    if (a == 255u) {
        return fg;
    }
    wui_tk_srgb_ensure_luts();
    return wui_tk_blend_px_lum_raw(fg, bg, (int)wui_tk_blend_lum16_raw(fg),
                                   (int)wui_tk_blend_lum16_raw(bg), a);
}

static inline uint32_t wui_tk_blend_out_alpha_fast(uint32_t bg_a, uint32_t a) {
    if (bg_a == 255u) {
        return 255u;
    }
    uint32_t x = bg_a * (255u - a) + 127u;
    return a + ((x + 1u + (x >> 8)) >> 8);
}

/* Precomputed linear-light and sRGB gamma-correction parameters for one (fg, bg) pair. */
struct wui_tk_blend_pair_ctx {
    uint32_t fg;
    uint32_t bg;
    int fg_s;
    int bg_s;
    int bg_l;
    int diff;
    uint32_t adiff;
    uint32_t half;
    uint32_t lfg_r;
    uint32_t lfg_g;
    uint32_t lfg_b;
    uint32_t lbg_r;
    uint32_t lbg_g;
    uint32_t lbg_b;
    uint64_t inv;
    uint32_t bg_a;
    bool need_corr;
};

/* Initializes ctx for (fg, bg) using a precomputed fg linear luminance.
 * Caller must have ensured wui_tk_srgb_ensure_luts() ran before calling. */
static inline void wui_tk_blend_pair_init_fg_lum(
    struct wui_tk_blend_pair_ctx *ctx, uint32_t fg, int fg_l, uint32_t bg) {
    int bg_l_lum = (int)wui_tk_blend_lum16_raw(bg);
    int diff_l = fg_l - bg_l_lum;
    bool need_corr = diff_l <= -66 || diff_l >= 66;
    int fg_s = 0, bg_s = 0, s_bg_l = 0, s_diff = 0;
    uint32_t adiff = 0u, half = 0u;
    uint64_t inv = 0u;
    if (need_corr) {
        fg_s = wui_tk_srgb_from_linear[fg_l];
        bg_s = wui_tk_srgb_from_linear[bg_l_lum];
        s_bg_l = wui_tk_srgb_to_linear[bg_s];
        s_diff = (int)wui_tk_srgb_to_linear[fg_s] - s_bg_l;
        if (s_diff) {
            adiff = (uint32_t)(s_diff > 0 ? s_diff : -s_diff);
            half = adiff >> 1;
            inv = wui_tk_blend_inv_u40(adiff);
        } else {
            need_corr = false;
        }
    }
    ctx->fg = fg;
    ctx->bg = bg;
    ctx->fg_s = fg_s;
    ctx->bg_s = bg_s;
    ctx->bg_l = s_bg_l;
    ctx->diff = s_diff;
    ctx->adiff = adiff;
    ctx->half = half;
    ctx->lfg_r = wui_tk_srgb_to_linear[(fg >> 16) & 0xFFu];
    ctx->lfg_g = wui_tk_srgb_to_linear[(fg >> 8) & 0xFFu];
    ctx->lfg_b = wui_tk_srgb_to_linear[fg & 0xFFu];
    ctx->lbg_r = wui_tk_srgb_to_linear[(bg >> 16) & 0xFFu];
    ctx->lbg_g = wui_tk_srgb_to_linear[(bg >> 8) & 0xFFu];
    ctx->lbg_b = wui_tk_srgb_to_linear[bg & 0xFFu];
    ctx->inv = inv;
    ctx->bg_a = bg >> 24;
    ctx->need_corr = need_corr;
}

/* Initializes ctx for (fg, bg). Caller must have ensured wui_tk_srgb_ensure_luts() ran. */
static inline void wui_tk_blend_pair_init(
    struct wui_tk_blend_pair_ctx *ctx, uint32_t fg, uint32_t bg) {
    wui_tk_blend_pair_init_fg_lum(ctx, fg, (int)wui_tk_blend_lum16_raw(fg), bg);
}

/* Evaluates ctx at coverage cov [0, 255] with zero divisions, matching wui_tk_blend_px() bit-for-bit. */
static inline uint32_t wui_tk_blend_pair_eval(
    const struct wui_tk_blend_pair_ctx *ctx, uint8_t cov) {
    if (!cov) {
        return ctx->bg;
    }
    if (cov == 255u) {
        return ctx->fg;
    }
    uint8_t ca = cov;
    if (ctx->need_corr) {
        int mix = ctx->fg_s * (int)cov + ctx->bg_s * (255 - (int)cov);
        int i = (mix + 1 + (mix >> 8)) >> 8;
        int f = mix - i * 255;
        int lo = wui_tk_srgb_to_linear[i];
        int hi = wui_tk_srgb_to_linear[i + 1];
        int delta = (hi - lo) * f;
        int blend_l = lo + (int)wui_tk_blend_div255_wide((uint32_t)delta);
        uint32_t adiff_bl = (uint32_t)(ctx->diff > 0
            ? (blend_l - ctx->bg_l)
            : (ctx->bg_l - blend_l));
        uint32_t c = (uint32_t)((((uint64_t)adiff_bl * 255u + ctx->half) * ctx->inv) >> 40);
        ca = (uint8_t)(c > 255u ? 255u : c);
        if (!ca) {
            return ctx->bg;
        }
        if (ca == 255u) {
            return ctx->fg;
        }
    }
    uint32_t r = wui_tk_blend_channel_lin_raw(ctx->lfg_r, ctx->lbg_r, ca);
    uint32_t g = wui_tk_blend_channel_lin_raw(ctx->lfg_g, ctx->lbg_g, ca);
    uint32_t b = wui_tk_blend_channel_lin_raw(ctx->lfg_b, ctx->lbg_b, ca);
    uint32_t oa = wui_tk_blend_out_alpha_fast(ctx->bg_a, ca);
    return (oa << 24) | (r << 16) | (g << 8) | b;
}

/* Blends n coverage bytes over a constant background using precomputed ctx.
 * Caller must ensure dst[0..n-1] already holds ctx->bg because zero coverages are skipped. */
static inline void wui_tk_blend_const_bg_scalar(
    uint32_t *dst, const uint8_t *cov, int n,
    const struct wui_tk_blend_pair_ctx *ctx, bool faint) {
    if (ctx->fg == ctx->bg && ctx->bg_a == 255u) {
        return;
    }
    if (!faint) {
        for (int i = 0; i < n; i++) {
            uint8_t a = cov[i];
            if (!a) {
                continue;
            }
            dst[i] = wui_tk_blend_pair_eval(ctx, a);
        }
        return;
    }
    for (int i = 0; i < n; i++) {
        uint8_t a = cov[i];
        if (!a) {
            continue;
        }
        dst[i] = wui_tk_blend_pair_eval(ctx, (uint8_t)((a + 1u) >> 1));
    }
}

#if defined(__aarch64__)

static inline uint32x4_t wui_tk_srgb_lin_pairs_neon(uint32x4_t idx) {
    uint32_t i0 = vgetq_lane_u32(idx, 0);
    uint32_t i1 = vgetq_lane_u32(idx, 1);
    uint32_t i2 = vgetq_lane_u32(idx, 2);
    uint32_t i3 = vgetq_lane_u32(idx, 3);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint32_t p0, p1, p2, p3;
    memcpy(&p0, &wui_tk_srgb_to_linear[i0], 4);
    memcpy(&p1, &wui_tk_srgb_to_linear[i1], 4);
    memcpy(&p2, &wui_tk_srgb_to_linear[i2], 4);
    memcpy(&p3, &wui_tk_srgb_to_linear[i3], 4);
    uint32_t arr[4] = { p0, p1, p2, p3 };
    return vld1q_u32(arr);
#else
    uint32_t arr[4] = {
        (uint32_t)wui_tk_srgb_to_linear[i0] | ((uint32_t)wui_tk_srgb_to_linear[i0 + 1u] << 16),
        (uint32_t)wui_tk_srgb_to_linear[i1] | ((uint32_t)wui_tk_srgb_to_linear[i1 + 1u] << 16),
        (uint32_t)wui_tk_srgb_to_linear[i2] | ((uint32_t)wui_tk_srgb_to_linear[i2 + 1u] << 16),
        (uint32_t)wui_tk_srgb_to_linear[i3] | ((uint32_t)wui_tk_srgb_to_linear[i3 + 1u] << 16),
    };
    return vld1q_u32(arr);
#endif
}

/* Evaluates four gamma-corrected coverage lanes in NEON using a precomputed reciprocal. */
static inline uint32x4_t wui_tk_srgb_coverage_4_neon(
    int fg_s, int bg_s, int bg_l, int diff, uint32_t half, uint64_t inv, uint32x4_t a) {
    uint32x4_t v0 = vdupq_n_u32(0u);
    uint32x4_t v1 = vdupq_n_u32(1u);
    uint32x4_t v255 = vdupq_n_u32(255u);
    int32x4_t mix_s = vmlaq_n_s32(
        vdupq_n_s32(bg_s * 255), vreinterpretq_s32_u32(a), fg_s - bg_s);
    uint32x4_t mix = vreinterpretq_u32_s32(mix_s);
    uint32x4_t idx = vshrq_n_u32(vaddq_u32(vaddq_u32(mix, v1), vshrq_n_u32(mix, 8)), 8);
    uint32x4_t f = vsubq_u32(mix, vsubq_u32(vshlq_n_u32(idx, 8), idx));
    uint32x4_t pairs = wui_tk_srgb_lin_pairs_neon(idx);
    uint32x4_t lo = vandq_u32(pairs, vdupq_n_u32(0xFFFFu));
    uint32x4_t hi = vshrq_n_u32(pairs, 16);
    /* When idx == 255, f == 0, so signed (hi - lo) * f stays non-negative. */
    int32x4_t delta_s = vmulq_s32(
        vsubq_s32(vreinterpretq_s32_u32(hi), vreinterpretq_s32_u32(lo)),
        vreinterpretq_s32_u32(f));
    uint32x4_t delta = vreinterpretq_u32_s32(delta_s);
    uint32x4_t h = vshrq_n_u32(delta, 8);
    uint32x4_t z = vaddq_u32(vaddq_u32(h, vandq_u32(delta, v255)), v1);
    uint32x4_t d255 = vaddq_u32(h, vshrq_n_u32(vaddq_u32(z, vshlq_n_u32(z, 8)), 16));
    uint32x4_t blend_l = vaddq_u32(lo, d255);
    uint32x4_t vbg_l = vdupq_n_u32((uint32_t)bg_l);
    uint32x4_t adiff_bl = diff > 0
        ? vsubq_u32(blend_l, vbg_l)
        : vsubq_u32(vbg_l, blend_l);
    uint32x4_t num = vaddq_u32(
        vsubq_u32(vshlq_n_u32(adiff_bl, 8), adiff_bl), vdupq_n_u32(half));
    uint32_t c_arr[4] = {
        (uint32_t)(((uint64_t)vgetq_lane_u32(num, 0) * inv) >> 40),
        (uint32_t)(((uint64_t)vgetq_lane_u32(num, 1) * inv) >> 40),
        (uint32_t)(((uint64_t)vgetq_lane_u32(num, 2) * inv) >> 40),
        (uint32_t)(((uint64_t)vgetq_lane_u32(num, 3) * inv) >> 40),
    };
    uint32x4_t ca = vminq_u32(vld1q_u32(c_arr), v255);
    ca = vbslq_u32(vceqq_u32(a, v0), v0, ca);
    return vbslq_u32(vceqq_u32(a, v255), v255, ca);
}

/* Evaluates four subpixel channel lanes over constant (fg_c, bg_c) in NEON. */
static inline uint32x4_t wui_tk_subpx_ch_4_neon(
    unsigned fg_c, uint32_t lfg, unsigned bg_c, uint32_t lbg,
    int diff, uint32_t half, uint64_t inv, bool far, uint32x4_t cov) {
    if (fg_c == bg_c || vmaxvq_u32(cov) == 0u) {
        return vdupq_n_u32(bg_c);
    }
    if (vminvq_u32(cov) == 255u) {
        return vdupq_n_u32(fg_c);
    }
    uint32x4_t v255 = vdupq_n_u32(255u);
    uint32x4_t ca = far
        ? wui_tk_srgb_coverage_4_neon((int)fg_c, (int)bg_c, (int)lbg, diff, half, inv, cov)
        : cov;
    uint32x4_t ica = vsubq_u32(v255, ca);
    uint32x4_t t = vmlaq_n_u32(vmlaq_n_u32(vdupq_n_u32(127u), ca, lfg), ica, lbg);
    uint32x4_t d = vcombine_u32(
        vshrn_n_u64(vmull_u32(vget_low_u32(t), vdup_n_u32(0x808081u)), 31),
        vshrn_n_u64(vmull_high_u32(t, vdupq_n_u32(0x808081u)), 31));
    uint32_t out_arr[4] = {
        wui_tk_srgb_from_linear[vgetq_lane_u32(d, 0)],
        wui_tk_srgb_from_linear[vgetq_lane_u32(d, 1)],
        wui_tk_srgb_from_linear[vgetq_lane_u32(d, 2)],
        wui_tk_srgb_from_linear[vgetq_lane_u32(d, 3)],
    };
    return vld1q_u32(out_arr);
}

/* Blends four coverage lanes over a constant background into dst[0..3].
 * Caller must ensure dst[0..3] already holds ctx->bg because all-zero lanes are skipped. */
static inline void wui_tk_blend_const_bg_4_neon(
    uint32_t *dst, uint32x4_t a, const struct wui_tk_blend_pair_ctx *ctx) {
    if (vmaxvq_u32(a) == 0u) {
        return;
    }
    uint32x4_t vfg = vdupq_n_u32(ctx->fg);
    if (vminvq_u32(a) == 255u) {
        vst1q_u32(dst, vfg);
        return;
    }
    uint32x4_t v0 = vdupq_n_u32(0u);
    uint32x4_t v255 = vdupq_n_u32(255u);
    uint32x4_t ca = ctx->need_corr
        ? wui_tk_srgb_coverage_4_neon(
            ctx->fg_s, ctx->bg_s, ctx->bg_l, ctx->diff, ctx->half, ctx->inv, a)
        : a;
    uint32x4_t m0 = vceqq_u32(ca, v0);
    uint32x4_t m255 = vceqq_u32(ca, v255);
    uint32x4_t ica = vsubq_u32(v255, ca);
    uint32x4_t v127 = vdupq_n_u32(127u);
    uint32x2_t mul_lo = vdup_n_u32(0x808081u);
    uint32x4_t mul_hi = vdupq_n_u32(0x808081u);

    uint32x4_t tr = vmlaq_n_u32(vmlaq_n_u32(v127, ca, ctx->lfg_r), ica, ctx->lbg_r);
    uint32x4_t tg = vmlaq_n_u32(vmlaq_n_u32(v127, ca, ctx->lfg_g), ica, ctx->lbg_g);
    uint32x4_t tb = vmlaq_n_u32(vmlaq_n_u32(v127, ca, ctx->lfg_b), ica, ctx->lbg_b);

    uint32x4_t dr = vcombine_u32(
        vshrn_n_u64(vmull_u32(vget_low_u32(tr), mul_lo), 31),
        vshrn_n_u64(vmull_high_u32(tr, mul_hi), 31));
    uint32x4_t dg = vcombine_u32(
        vshrn_n_u64(vmull_u32(vget_low_u32(tg), mul_lo), 31),
        vshrn_n_u64(vmull_high_u32(tg, mul_hi), 31));
    uint32x4_t db = vcombine_u32(
        vshrn_n_u64(vmull_u32(vget_low_u32(tb), mul_lo), 31),
        vshrn_n_u64(vmull_high_u32(tb, mul_hi), 31));

    uint32x4_t oa_sh;
    if (ctx->bg_a == 255u) {
        oa_sh = vdupq_n_u32(0xFF000000u);
    } else {
        uint32x4_t x = vmlaq_n_u32(v127, ica, ctx->bg_a);
        uint32x4_t oa = vaddq_u32(
            ca, vshrq_n_u32(vaddq_u32(vaddq_u32(x, vdupq_n_u32(1u)), vshrq_n_u32(x, 8)), 8));
        oa_sh = vshlq_n_u32(oa, 24);
    }
    uint32_t rgb_arr[4] = {
        ((uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(dr, 0)] << 16) |
        ((uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(dg, 0)] << 8) |
        (uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(db, 0)],
        ((uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(dr, 1)] << 16) |
        ((uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(dg, 1)] << 8) |
        (uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(db, 1)],
        ((uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(dr, 2)] << 16) |
        ((uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(dg, 2)] << 8) |
        (uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(db, 2)],
        ((uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(dr, 3)] << 16) |
        ((uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(dg, 3)] << 8) |
        (uint32_t)wui_tk_srgb_from_linear[vgetq_lane_u32(db, 3)],
    };
    uint32x4_t res = vorrq_u32(oa_sh, vld1q_u32(rgb_arr));
    res = vbslq_u32(m0, vdupq_n_u32(ctx->bg), res);
    res = vbslq_u32(m255, vfg, res);
    vst1q_u32(dst, res);
}

/* Blends n coverage bytes over a constant background in 4-wide NEON with zero divisions.
 * Caller must ensure dst[0..n-1] already holds ctx->bg because zero coverages are skipped. */
static inline void wui_tk_blend_const_bg_neon(
    uint32_t *dst, const uint8_t *cov, int n,
    const struct wui_tk_blend_pair_ctx *ctx, bool faint) {
    if (ctx->fg == ctx->bg && ctx->bg_a == 255u) {
        return;
    }
    int i = 0;
    uint32x4_t vfg = vdupq_n_u32(ctx->fg);
    while (i + 4 <= n) {
        if ((i & 15) == 0 && i + 16 <= n) {
            uint8x16_t c16 = vld1q_u8(cov + i);
            if (vmaxvq_u8(c16) == 0u) {
                i += 16;
                continue;
            }
            if (!faint && vminvq_u8(c16) == 255u) {
                vst1q_u32(dst + i, vfg);
                vst1q_u32(dst + i + 4, vfg);
                vst1q_u32(dst + i + 8, vfg);
                vst1q_u32(dst + i + 12, vfg);
                i += 16;
                continue;
            }
        }
        uint32_t c4;
        memcpy(&c4, cov + i, 4);
        if (!c4) {
            i += 4;
            continue;
        }
        if (!faint && c4 == 0xFFFFFFFFu) {
            vst1q_u32(dst + i, vfg);
            i += 4;
            continue;
        }
        uint32_t a_arr[4] = {
            c4 & 255u,
            (c4 >> 8) & 255u,
            (c4 >> 16) & 255u,
            c4 >> 24,
        };
        uint32x4_t a = vld1q_u32(a_arr);
        if (faint) {
            a = vshrq_n_u32(vaddq_u32(a, vdupq_n_u32(1u)), 1);
        }
        wui_tk_blend_const_bg_4_neon(dst + i, a, ctx);
        i += 4;
    }
    if (i < n) {
        wui_tk_blend_const_bg_scalar(dst + i, cov + i, n - i, ctx, faint);
    }
}

#endif /* __aarch64__ */

#endif /* WUI_TK_RENDER_CPU_BLEND_H */
