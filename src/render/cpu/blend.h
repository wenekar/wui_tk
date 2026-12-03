/* Internal 8-bit sRGB linear-light blending tables and pixel helpers. */

#ifndef WUI_TK_RENDER_CPU_BLEND_H
#define WUI_TK_RENDER_CPU_BLEND_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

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

#endif /* WUI_TK_RENDER_CPU_BLEND_H */
