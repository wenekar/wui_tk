/* Internal 8-bit sRGB linear-light blending tables and pixel helpers. */

#ifndef WUI_TK_RENDER_CPU_BLEND_H
#define WUI_TK_RENDER_CPU_BLEND_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

extern uint16_t wui_tk_srgb_to_linear[258];
extern uint8_t wui_tk_srgb_from_linear[65540];
extern _Atomic bool wui_tk_srgb_luts_ready;

void wui_tk_srgb_build_luts(void);

static inline void wui_tk_srgb_ensure_luts(void) {
    if (!atomic_load_explicit(&wui_tk_srgb_luts_ready, memory_order_acquire)) {
        wui_tk_srgb_build_luts();
    }
}

static inline unsigned wui_tk_blend_channel(unsigned fg, unsigned bg, unsigned a) {
    fg &= 0xFFu;
    bg &= 0xFFu;
    wui_tk_srgb_ensure_luts();
    unsigned t = wui_tk_srgb_to_linear[fg] * a +
                 wui_tk_srgb_to_linear[bg] * (255u - a) + 127u;
    unsigned d = (unsigned)(((uint64_t)t * 0x808081ull) >> 31);
    return wui_tk_srgb_from_linear[d];
}

static inline unsigned wui_tk_blend_lum16(uint32_t rgb) {
    wui_tk_srgb_ensure_luts();
    return (2126u * wui_tk_srgb_to_linear[(rgb >> 16) & 0xFFu] +
            7152u * wui_tk_srgb_to_linear[(rgb >> 8) & 0xFFu] +
             722u * wui_tk_srgb_to_linear[rgb & 0xFFu] + 5000u) / 10000u;
}

static inline uint8_t wui_tk_srgb_coverage(int fg_s, int bg_s, uint8_t a) {
    int mix = fg_s * a + bg_s * (255 - a);
    int i = (mix + 1 + (mix >> 8)) >> 8;
    int f = mix - i * 255;
    int lo = wui_tk_srgb_to_linear[i];
    int hi = wui_tk_srgb_to_linear[i + 1];
    int blend_l = lo + (hi - lo) * f / 255;
    int bg_l = wui_tk_srgb_to_linear[bg_s];
    int diff = wui_tk_srgb_to_linear[fg_s] - bg_l;
    if (!diff) {
        return a;
    }
    int c = ((blend_l - bg_l) * 255 + diff / 2) / diff;
    if (c < 0) {
        return 0u;
    }
    if (c > 255) {
        return 255u;
    }
    return (uint8_t)c;
}

static inline uint8_t wui_tk_blend_correct_coverage(int fg_l, int bg_l, uint8_t a) {
    int diff = fg_l - bg_l;
    if (diff > -66 && diff < 66) {
        return a;
    }
    wui_tk_srgb_ensure_luts();
    return wui_tk_srgb_coverage(wui_tk_srgb_from_linear[fg_l],
                                wui_tk_srgb_from_linear[bg_l], a);
}

static inline uint8_t wui_tk_blend_correct_channel(int fg_c, int bg_c, uint8_t cov) {
    if (!cov || cov == 255u) {
        return cov;
    }
    if (fg_c == bg_c) {
        return cov;
    }
    wui_tk_srgb_ensure_luts();
    int fg_l = wui_tk_srgb_to_linear[fg_c & 0xFF];
    int bg_l = wui_tk_srgb_to_linear[bg_c & 0xFF];
    int diff = fg_l - bg_l;
    if (diff > -66 && diff < 66) {
        return cov;
    }
    return wui_tk_srgb_coverage(fg_c & 0xFF, bg_c & 0xFF, cov);
}

static inline unsigned wui_tk_blend_max3(unsigned a, unsigned b, unsigned c) {
    unsigned m = a > b ? a : b;
    return m > c ? m : c;
}

static inline unsigned wui_tk_blend_out_alpha(unsigned bg_a, unsigned a) {
    return bg_a == 255u ? 255u : a + (bg_a * (255u - a) + 127u) / 255u;
}

static inline uint32_t wui_tk_blend_subpx(uint32_t fg, uint32_t bg,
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

    uint8_t ar = wui_tk_blend_correct_channel((int)fg_r, (int)bg_r, subpx_r);
    uint8_t ag = wui_tk_blend_correct_channel((int)fg_g, (int)bg_g, subpx_g);
    uint8_t ab = wui_tk_blend_correct_channel((int)fg_b, (int)bg_b, subpx_b);

    unsigned r = wui_tk_blend_channel(fg_r, bg_r, ar);
    unsigned g = wui_tk_blend_channel(fg_g, bg_g, ag);
    unsigned b = wui_tk_blend_channel(fg_b, bg_b, ab);

    unsigned out_a = wui_tk_blend_out_alpha(
        bg >> 24, wui_tk_blend_max3(subpx_r, subpx_g, subpx_b));
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

struct wui_tk_subpx_lut {
    uint32_t r[256];
    uint32_t g[256];
    uint32_t b[256];
};

static inline void wui_tk_blend_build_subpx_channel(uint32_t *out, int shift,
                                                    unsigned fg_c, unsigned bg_c) {
    uint32_t bg_s = (uint32_t)bg_c << shift;
    if (fg_c == bg_c) {
        for (int c = 0; c < 256; c++) {
            out[c] = bg_s;
        }
        return;
    }
    out[0] = bg_s;
    for (int c = 1; c < 255; c++) {
        uint8_t a = wui_tk_blend_correct_channel((int)fg_c, (int)bg_c, (uint8_t)c);
        out[c] = (uint32_t)wui_tk_blend_channel(fg_c, bg_c, a) << shift;
    }
    out[255] = (uint32_t)fg_c << shift;
}

static inline void wui_tk_blend_build_subpx_lut(struct wui_tk_subpx_lut *lut,
                                                uint32_t fg, uint32_t bg) {
    wui_tk_blend_build_subpx_channel(lut->r, 16, (fg >> 16) & 0xFFu, (bg >> 16) & 0xFFu);
    wui_tk_blend_build_subpx_channel(lut->g, 8, (fg >> 8) & 0xFFu, (bg >> 8) & 0xFFu);
    wui_tk_blend_build_subpx_channel(lut->b, 0, fg & 0xFFu, bg & 0xFFu);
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

static inline uint32_t wui_tk_blend_px_lum(uint32_t fg, uint32_t bg,
                                           int fg_l, int bg_l, uint8_t a) {
    if (!a) {
        return bg;
    }
    if (a == 255u) {
        return fg;
    }
    a = wui_tk_blend_correct_coverage(fg_l, bg_l, a);
    if (!a) {
        return bg;
    }
    if (a == 255u) {
        return fg;
    }
    unsigned r = wui_tk_blend_channel((fg >> 16) & 0xFFu, (bg >> 16) & 0xFFu, a);
    unsigned g = wui_tk_blend_channel((fg >> 8) & 0xFFu, (bg >> 8) & 0xFFu, a);
    unsigned b = wui_tk_blend_channel(fg & 0xFFu, bg & 0xFFu, a);
    unsigned out_a = wui_tk_blend_out_alpha(bg >> 24, a);
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

static inline uint32_t wui_tk_blend_px(uint32_t fg, uint32_t bg, uint8_t a) {
    return wui_tk_blend_px_lum(fg, bg, (int)wui_tk_blend_lum16(fg),
                               (int)wui_tk_blend_lum16(bg), a);
}

#endif /* WUI_TK_RENDER_CPU_BLEND_H */
