/* Internal SIMD row pixel kernels (Scalar, AVX2, AVX-512, NEON) adapted from wsap-framework. */

#ifndef WUI_TK_RENDER_CPU_KERNELS_H
#define WUI_TK_RENDER_CPU_KERNELS_H

#include "base/spi/compiler.h"
#include "render/cpu/blend.h"
#include "render/cpu/isa.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(WUI_TK_KERNEL_X86)
#include <immintrin.h>
#endif
#if defined(WUI_TK_KERNEL_NEON)
#include <arm_neon.h>
#endif

static inline uint32_t wui_tk_blend_premul_px(uint32_t premul, uint32_t bg, bool faint) {
    unsigned a = premul >> 24;
    if (!a) {
        return bg;
    }
    unsigned coverage = faint ? (a + 1u) / 2u : a;
    uint32_t result = 0xFF000000u;
    for (int shift = 0; shift <= 16; shift += 8) {
        unsigned channel = (((premul >> shift) & 255u) * 255u + a / 2u) / a;
        if (channel > 255u) {
            channel = 255u;
        }
        result |= wui_tk_blend_channel(channel, (bg >> shift) & 255u, coverage) << shift;
    }
    return result;
}

static inline uint32_t wui_tk_div255_wide(uint32_t t) {
    return wui_tk_blend_div255_wide(t);
}

static inline uint32_t wui_tk_div255_narrow(uint32_t x) {
    return (x + 1u + (x >> 8)) >> 8;
}

static inline uint32_t wui_tk_div10000(uint32_t x) {
    return (uint32_t)(((uint64_t)x * 3518437209u) >> 45);
}

static inline int wui_tk_div_f64(int num, int den) {
    return (int)((double)num / (double)den);
}

static inline int wui_tk_div_f32(int x, int a) {
    return (int)((float)x / (float)a);
}

static inline uint8_t wui_tk_srgb_coverage_lanes(int fg_s, int bg_s, uint8_t a) {
    int mix = fg_s * (int)a + bg_s * (255 - (int)a);
    int i = (int)wui_tk_div255_narrow((uint32_t)mix);
    int f = mix - i * 255;
    int lo = wui_tk_srgb_to_linear[i];
    int hi = wui_tk_srgb_to_linear[i + 1];
    int blend_l = lo + (int)wui_tk_div255_wide((uint32_t)((hi - lo) * f));
    int bg_l = wui_tk_srgb_to_linear[bg_s];
    int diff = wui_tk_srgb_to_linear[fg_s] - bg_l;
    if (!diff) {
        return a;
    }
    int c = wui_tk_div_f64((blend_l - bg_l) * 255 + diff / 2, diff);
    return (uint8_t)(c < 0 ? 0 : c > 255 ? 255 : c);
}

static inline unsigned wui_tk_lum16_lanes(uint32_t rgb) {
    return wui_tk_div10000(
        2126u * wui_tk_srgb_to_linear[(rgb >> 16) & 255u] +
        7152u * wui_tk_srgb_to_linear[(rgb >> 8) & 255u] +
         722u * wui_tk_srgb_to_linear[rgb & 255u] + 5000u);
}

static inline uint64_t wui_tk_load_bytes(const uint8_t *p, int n) {
    if (n >= 8) {
        uint64_t v;
        memcpy(&v, p, 8);
        return v;
    }
    if (n >= 4) {
        uint32_t lo;
        uint32_t hi;
        memcpy(&lo, p, 4);
        memcpy(&hi, p + n - 4, 4);
        return lo | ((uint64_t)hi << ((n - 4) * 8));
    }
    if (n <= 0) {
        return 0u;
    }
    return (uint64_t)p[0] | ((uint64_t)p[n >> 1] << ((n >> 1) * 8)) |
           ((uint64_t)p[n - 1] << ((n - 1) * 8));
}

/* ---- Scalar ---------------------------------------------------------- */

static inline void wui_tk_fill_scalar(uint32_t *dst, int n, uint32_t color) {
    for (int i = 0; i < n; i++) {
        dst[i] = color;
    }
}

static inline void wui_tk_blit_tile_scalar(uint32_t *dst, size_t dst_stride_px,
                                           const uint32_t *tile, int cw, int ch) {
    if (cw <= 0) {
        return;
    }
    for (int y = 0; y < ch; y++) {
        memcpy(dst + (size_t)y * dst_stride_px, tile + (size_t)y * (size_t)cw,
               (size_t)cw * sizeof(*dst));
    }
}

static inline void wui_tk_compose_alpha_lut_scalar(uint32_t *dst, const uint8_t *cov,
                                                   int n, const uint32_t *lut256) {
    for (int i = 0; i < n; i++) {
        dst[i] = lut256[cov[i]];
    }
}

static inline void wui_tk_compose_subpx_lut_scalar(uint32_t *dst, const uint8_t *cov, int n,
                                                   const struct wui_tk_subpx_lut *lut, uint32_t bg) {
    unsigned bg_a = bg >> 24;
    if (bg_a == 255u) {
        for (int i = 0; i < n; i++) {
            uint8_t sr = cov[3 * i];
            uint8_t sg = cov[3 * i + 1];
            uint8_t sb = cov[3 * i + 2];
            dst[i] = (sr | sg | sb)
                ? (0xFF000000u | lut->r[sr] | lut->g[sg] | lut->b[sb])
                : bg;
        }
        return;
    }
    for (int i = 0; i < n; i++) {
        uint8_t sr = cov[3 * i];
        uint8_t sg = cov[3 * i + 1];
        uint8_t sb = cov[3 * i + 2];
        if (!(sr | sg | sb)) {
            dst[i] = bg;
            continue;
        }
        unsigned rgb = lut->r[sr] | lut->g[sg] | lut->b[sb];
        unsigned out_a = wui_tk_blend_out_alpha(bg_a, wui_tk_blend_max3(sr, sg, sb));
        dst[i] = (out_a << 24) | rgb;
    }
}

static inline void wui_tk_compose_color_scalar(uint32_t *dst, const uint32_t *premul,
                                               int n, bool faint) {
    for (int i = 0; i < n; i++) {
        dst[i] = wui_tk_blend_premul_px(premul[i], dst[i], faint);
    }
}

static inline void wui_tk_blend_any_scalar(uint32_t *dst, const uint8_t *cov, int n,
                                           uint32_t fg) {
    if (n <= 0) {
        return;
    }
    wui_tk_srgb_ensure_luts();
    int fg_l = 0;
    int fg_s = 0;
    uint32_t lfg_r = 0u, lfg_g = 0u, lfg_b = 0u;
    bool have_fg = false;

    uint32_t last_bg = 0u;
    int bg_s = 0, s_bg_l = 0, s_diff = 0;
    uint64_t inv = 0u;
    uint32_t lbg_r = 0u, lbg_g = 0u, lbg_b = 0u, bg_a = 0u;
    bool have_bg = false;
    bool far = false;

    const bool opaque_fg = (fg >> 24) == 255u;
    for (int i = 0; i < n; i++) {
        uint8_t a = cov[i];
        if (!a) {
            continue;
        }
        if (a == 255u) {
            dst[i] = fg;
            continue;
        }
        uint32_t bg = dst[i];
        if (opaque_fg && bg == fg) {
            continue;
        }
        if (!have_bg || bg != last_bg) {
            if (!have_fg) {
                fg_l = (int)wui_tk_blend_lum16_raw(fg);
                fg_s = wui_tk_srgb_from_linear[fg_l];
                lfg_r = wui_tk_srgb_to_linear[(fg >> 16) & 0xFFu];
                lfg_g = wui_tk_srgb_to_linear[(fg >> 8) & 0xFFu];
                lfg_b = wui_tk_srgb_to_linear[fg & 0xFFu];
                have_fg = true;
            }
            last_bg = bg;
            have_bg = true;
            int bg_l = (int)wui_tk_blend_lum16_raw(bg);
            int diff_l = fg_l - bg_l;
            far = diff_l <= -66 || diff_l >= 66;
            if (far) {
                bg_s = wui_tk_srgb_from_linear[bg_l];
                s_bg_l = wui_tk_srgb_to_linear[bg_s];
                s_diff = (int)wui_tk_srgb_to_linear[fg_s] - s_bg_l;
                if (s_diff) {
                    uint32_t adiff = (uint32_t)(s_diff > 0 ? s_diff : -s_diff);
                    inv = wui_tk_blend_inv_u40(adiff);
                } else {
                    far = false;
                }
            }
            lbg_r = wui_tk_srgb_to_linear[(bg >> 16) & 0xFFu];
            lbg_g = wui_tk_srgb_to_linear[(bg >> 8) & 0xFFu];
            lbg_b = wui_tk_srgb_to_linear[bg & 0xFFu];
            bg_a = bg >> 24;
        }
        uint8_t ca = far
            ? wui_tk_srgb_coverage_inv(fg_s, bg_s, s_bg_l, s_diff, inv, a)
            : a;
        if (!ca) {
            continue;
        }
        if (ca == 255u) {
            dst[i] = fg;
            continue;
        }
        uint32_t r = wui_tk_blend_channel_lin_raw(lfg_r, lbg_r, ca);
        uint32_t g = wui_tk_blend_channel_lin_raw(lfg_g, lbg_g, ca);
        uint32_t b = wui_tk_blend_channel_lin_raw(lfg_b, lbg_b, ca);
        uint32_t oa = wui_tk_blend_out_alpha(bg_a, ca);
        dst[i] = (oa << 24) | (r << 16) | (g << 8) | b;
    }
}

static inline uint8_t wui_tk_subpx_ch_cached(
    unsigned fg_c, uint32_t lfg, unsigned bg_c, uint32_t lbg,
    int diff, uint64_t inv, bool far, uint8_t cov) {
    if (!cov) {
        return (uint8_t)bg_c;
    }
    if (cov == 255u) {
        return (uint8_t)fg_c;
    }
    uint8_t a = far
        ? wui_tk_srgb_coverage_inv((int)fg_c, (int)bg_c, (int)lbg, diff, inv, cov)
        : cov;
    return wui_tk_blend_channel_lin_raw(lfg, lbg, a);
}

static inline void wui_tk_blend_any_subpx_scalar(uint32_t *dst, const uint8_t *cov, int n,
                                                 uint32_t fg) {
    if (n <= 0) {
        return;
    }
    wui_tk_srgb_ensure_luts();
    unsigned fg_r = (fg >> 16) & 0xFFu;
    unsigned fg_g = (fg >> 8) & 0xFFu;
    unsigned fg_b = fg & 0xFFu;
    uint32_t lfg_r = wui_tk_srgb_to_linear[fg_r];
    uint32_t lfg_g = wui_tk_srgb_to_linear[fg_g];
    uint32_t lfg_b = wui_tk_srgb_to_linear[fg_b];

    bool have_bg = false;
    uint32_t prev_bg = 0u;
    unsigned bg_r = 0u, bg_g = 0u, bg_b = 0u, bg_a = 0u;
    uint32_t lbg_r = 0u, lbg_g = 0u, lbg_b = 0u;
    int diff_r = 0, diff_g = 0, diff_b = 0;
    uint64_t inv_r = 0u, inv_g = 0u, inv_b = 0u;
    bool far_r = false, far_g = false, far_b = false;

    for (int i = 0; i < n; i++) {
        uint8_t sr = cov[3 * i];
        uint8_t sg = cov[3 * i + 1];
        uint8_t sb = cov[3 * i + 2];
        if (!(sr | sg | sb)) {
            continue;
        }
        uint32_t bg = dst[i];
        if (!have_bg || bg != prev_bg) {
            prev_bg = bg;
            have_bg = true;
            bg_a = bg >> 24;
            bg_r = (bg >> 16) & 0xFFu;
            bg_g = (bg >> 8) & 0xFFu;
            bg_b = bg & 0xFFu;
            lbg_r = wui_tk_srgb_to_linear[bg_r];
            lbg_g = wui_tk_srgb_to_linear[bg_g];
            lbg_b = wui_tk_srgb_to_linear[bg_b];
            diff_r = (int)lfg_r - (int)lbg_r;
            diff_g = (int)lfg_g - (int)lbg_g;
            diff_b = (int)lfg_b - (int)lbg_b;
            uint32_t ar = (uint32_t)(diff_r > 0 ? diff_r : -diff_r);
            uint32_t ag = (uint32_t)(diff_g > 0 ? diff_g : -diff_g);
            uint32_t ab = (uint32_t)(diff_b > 0 ? diff_b : -diff_b);
            far_r = ar >= 66u;
            far_g = ag >= 66u;
            far_b = ab >= 66u;
            if (far_r) {
                inv_r = wui_tk_blend_inv_u40(ar);
            }
            if (far_g) {
                inv_g = wui_tk_blend_inv_u40(ag);
            }
            if (far_b) {
                inv_b = wui_tk_blend_inv_u40(ab);
            }
        }
        uint32_t r = wui_tk_subpx_ch_cached(fg_r, lfg_r, bg_r, lbg_r, diff_r, inv_r, far_r, sr);
        uint32_t g = wui_tk_subpx_ch_cached(fg_g, lfg_g, bg_g, lbg_g, diff_g, inv_g, far_g, sg);
        uint32_t b = wui_tk_subpx_ch_cached(fg_b, lfg_b, bg_b, lbg_b, diff_b, inv_b, far_b, sb);
        uint32_t oa = bg_a == 255u
            ? 255u
            : wui_tk_blend_out_alpha(bg_a, wui_tk_blend_max3(sr, sg, sb));
        dst[i] = (oa << 24) | (r << 16) | (g << 8) | b;
    }
}

static inline void wui_tk_blend_rect_scalar(uint32_t *dst, int n, uint32_t color, uint8_t a) {
    if (n <= 0 || !a) {
        return;
    }
    if (a == 255u) {
        wui_tk_fill_scalar(dst, n, color);
        return;
    }
    wui_tk_srgb_ensure_luts();
    int fg_l = (int)wui_tk_blend_lum16_raw(color);
    uint32_t last_bg = dst[0];
    uint32_t last = wui_tk_blend_px_lum_raw(
        color, last_bg, fg_l, (int)wui_tk_blend_lum16_raw(last_bg), a);
    for (int i = 0; i < n; i++) {
        uint32_t bg = dst[i];
        if (bg != last_bg) {
            last_bg = bg;
            last = wui_tk_blend_px_lum_raw(color, bg, fg_l, (int)wui_tk_blend_lum16_raw(bg), a);
        }
        dst[i] = last;
    }
}

/* ---- x86-64: AVX2 and AVX-512 --------------------------------------- */

#if defined(WUI_TK_KERNEL_X86)

#define WUI_TK_V4(x) _mm_set1_epi32((int)(x))
#define WUI_TK_V8(x) _mm256_set1_epi32((int)(x))
#define WUI_TK_V16(x) _mm512_set1_epi32((int)(x))

struct wui_tk_bg_lum {
    uint32_t bg;
    int bg_l;
};

static inline WUI_TK_ALWAYS_INLINE uint32_t wui_tk_blend_px_cached(
    uint32_t fg, int fg_l, uint32_t bg, uint8_t a, struct wui_tk_bg_lum *c) {
    if (c->bg != bg) {
        c->bg = bg;
        c->bg_l = (int)wui_tk_blend_lum16_raw(bg);
    }
    return wui_tk_blend_px_lum_raw(fg, bg, fg_l, c->bg_l, a);
}

#define WUI_TK_SCALAR_LANES 3

static const uint32_t wui_tk_avx2_pack[256] = {
    0x000000, 0x000000, 0x000001, 0x000008, 0x000002, 0x000010, 0x000011, 0x000088,
    0x000003, 0x000018, 0x000019, 0x0000c8, 0x00001a, 0x0000d0, 0x0000d1, 0x000688,
    0x000004, 0x000020, 0x000021, 0x000108, 0x000022, 0x000110, 0x000111, 0x000888,
    0x000023, 0x000118, 0x000119, 0x0008c8, 0x00011a, 0x0008d0, 0x0008d1, 0x004688,
    0x000005, 0x000028, 0x000029, 0x000148, 0x00002a, 0x000150, 0x000151, 0x000a88,
    0x00002b, 0x000158, 0x000159, 0x000ac8, 0x00015a, 0x000ad0, 0x000ad1, 0x005688,
    0x00002c, 0x000160, 0x000161, 0x000b08, 0x000162, 0x000b10, 0x000b11, 0x005888,
    0x000163, 0x000b18, 0x000b19, 0x0058c8, 0x000b1a, 0x0058d0, 0x0058d1, 0x02c688,
    0x000006, 0x000030, 0x000031, 0x000188, 0x000032, 0x000190, 0x000191, 0x000c88,
    0x000033, 0x000198, 0x000199, 0x000cc8, 0x00019a, 0x000cd0, 0x000cd1, 0x006688,
    0x000034, 0x0001a0, 0x0001a1, 0x000d08, 0x0001a2, 0x000d10, 0x000d11, 0x006888,
    0x0001a3, 0x000d18, 0x000d19, 0x0068c8, 0x000d1a, 0x0068d0, 0x0068d1, 0x034688,
    0x000035, 0x0001a8, 0x0001a9, 0x000d48, 0x0001aa, 0x000d50, 0x000d51, 0x006a88,
    0x0001ab, 0x000d58, 0x000d59, 0x006ac8, 0x000d5a, 0x006ad0, 0x006ad1, 0x035688,
    0x0001ac, 0x000d60, 0x000d61, 0x006b08, 0x000d62, 0x006b10, 0x006b11, 0x035888,
    0x000d63, 0x006b18, 0x006b19, 0x0358c8, 0x006b1a, 0x0358d0, 0x0358d1, 0x1ac688,
    0x000007, 0x000038, 0x000039, 0x0001c8, 0x00003a, 0x0001d0, 0x0001d1, 0x000e88,
    0x00003b, 0x0001d8, 0x0001d9, 0x000ec8, 0x0001da, 0x000ed0, 0x000ed1, 0x007688,
    0x00003c, 0x0001e0, 0x0001e1, 0x000f08, 0x0001e2, 0x000f10, 0x000f11, 0x007888,
    0x0001e3, 0x000f18, 0x000f19, 0x0078c8, 0x000f1a, 0x0078d0, 0x0078d1, 0x03c688,
    0x00003d, 0x0001e8, 0x0001e9, 0x000f48, 0x0001ea, 0x000f50, 0x000f51, 0x007a88,
    0x0001eb, 0x000f58, 0x000f59, 0x007ac8, 0x000f5a, 0x007ad0, 0x007ad1, 0x03d688,
    0x0001ec, 0x000f60, 0x000f61, 0x007b08, 0x000f62, 0x007b10, 0x007b11, 0x03d888,
    0x000f63, 0x007b18, 0x007b19, 0x03d8c8, 0x007b1a, 0x03d8d0, 0x03d8d1, 0x1ec688,
    0x00003e, 0x0001f0, 0x0001f1, 0x000f88, 0x0001f2, 0x000f90, 0x000f91, 0x007c88,
    0x0001f3, 0x000f98, 0x000f99, 0x007cc8, 0x000f9a, 0x007cd0, 0x007cd1, 0x03e688,
    0x0001f4, 0x000fa0, 0x000fa1, 0x007d08, 0x000fa2, 0x007d10, 0x007d11, 0x03e888,
    0x000fa3, 0x007d18, 0x007d19, 0x03e8c8, 0x007d1a, 0x03e8d0, 0x03e8d1, 0x1f4688,
    0x0001f5, 0x000fa8, 0x000fa9, 0x007d48, 0x000faa, 0x007d50, 0x007d51, 0x03ea88,
    0x000fab, 0x007d58, 0x007d59, 0x03eac8, 0x007d5a, 0x03ead0, 0x03ead1, 0x1f5688,
    0x000fac, 0x007d60, 0x007d61, 0x03eb08, 0x007d62, 0x03eb10, 0x03eb11, 0x1f5888,
    0x007d63, 0x03eb18, 0x03eb19, 0x1f58c8, 0x03eb1a, 0x1f58d0, 0x1f58d1, 0xfac688,
};

static const uint32_t wui_tk_avx2_unpack[256] = {
    0x000000, 0x000000, 0x000000, 0x000008, 0x000000, 0x000040, 0x000040, 0x000088,
    0x000000, 0x000200, 0x000200, 0x000408, 0x000200, 0x000440, 0x000440, 0x000688,
    0x000000, 0x001000, 0x001000, 0x002008, 0x001000, 0x002040, 0x002040, 0x003088,
    0x001000, 0x002200, 0x002200, 0x003408, 0x002200, 0x003440, 0x003440, 0x004688,
    0x000000, 0x008000, 0x008000, 0x010008, 0x008000, 0x010040, 0x010040, 0x018088,
    0x008000, 0x010200, 0x010200, 0x018408, 0x010200, 0x018440, 0x018440, 0x020688,
    0x008000, 0x011000, 0x011000, 0x01a008, 0x011000, 0x01a040, 0x01a040, 0x023088,
    0x011000, 0x01a200, 0x01a200, 0x023408, 0x01a200, 0x023440, 0x023440, 0x02c688,
    0x000000, 0x040000, 0x040000, 0x080008, 0x040000, 0x080040, 0x080040, 0x0c0088,
    0x040000, 0x080200, 0x080200, 0x0c0408, 0x080200, 0x0c0440, 0x0c0440, 0x100688,
    0x040000, 0x081000, 0x081000, 0x0c2008, 0x081000, 0x0c2040, 0x0c2040, 0x103088,
    0x081000, 0x0c2200, 0x0c2200, 0x103408, 0x0c2200, 0x103440, 0x103440, 0x144688,
    0x040000, 0x088000, 0x088000, 0x0d0008, 0x088000, 0x0d0040, 0x0d0040, 0x118088,
    0x088000, 0x0d0200, 0x0d0200, 0x118408, 0x0d0200, 0x118440, 0x118440, 0x160688,
    0x088000, 0x0d1000, 0x0d1000, 0x11a008, 0x0d1000, 0x11a040, 0x11a040, 0x163088,
    0x0d1000, 0x11a200, 0x11a200, 0x163408, 0x11a200, 0x163440, 0x163440, 0x1ac688,
    0x000000, 0x200000, 0x200000, 0x400008, 0x200000, 0x400040, 0x400040, 0x600088,
    0x200000, 0x400200, 0x400200, 0x600408, 0x400200, 0x600440, 0x600440, 0x800688,
    0x200000, 0x401000, 0x401000, 0x602008, 0x401000, 0x602040, 0x602040, 0x803088,
    0x401000, 0x602200, 0x602200, 0x803408, 0x602200, 0x803440, 0x803440, 0xa04688,
    0x200000, 0x408000, 0x408000, 0x610008, 0x408000, 0x610040, 0x610040, 0x818088,
    0x408000, 0x610200, 0x610200, 0x818408, 0x610200, 0x818440, 0x818440, 0xa20688,
    0x408000, 0x611000, 0x611000, 0x81a008, 0x611000, 0x81a040, 0x81a040, 0xa23088,
    0x611000, 0x81a200, 0x81a200, 0xa23408, 0x81a200, 0xa23440, 0xa23440, 0xc2c688,
    0x200000, 0x440000, 0x440000, 0x680008, 0x440000, 0x680040, 0x680040, 0x8c0088,
    0x440000, 0x680200, 0x680200, 0x8c0408, 0x680200, 0x8c0440, 0x8c0440, 0xb00688,
    0x440000, 0x681000, 0x681000, 0x8c2008, 0x681000, 0x8c2040, 0x8c2040, 0xb03088,
    0x681000, 0x8c2200, 0x8c2200, 0xb03408, 0x8c2200, 0xb03440, 0xb03440, 0xd44688,
    0x440000, 0x688000, 0x688000, 0x8d0008, 0x688000, 0x8d0040, 0x8d0040, 0xb18088,
    0x688000, 0x8d0200, 0x8d0200, 0xb18408, 0x8d0200, 0xb18440, 0xb18440, 0xd60688,
    0x688000, 0x8d1000, 0x8d1000, 0xb1a008, 0x8d1000, 0xb1a040, 0xb1a040, 0xd63088,
    0x8d1000, 0xb1a200, 0xb1a200, 0xd63408, 0xb1a200, 0xd63440, 0xd63440, 0xfac688,
};

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE void wui_tk_lut_rows(uint32_t *dst, const uint8_t *cov,
                                                        int n, const uint32_t *lut256) {
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        uint32_t c;
        memcpy(&c, cov + i, 4);
        dst[i] = lut256[c & 255u];
        dst[i + 1] = lut256[(c >> 8) & 255u];
        dst[i + 2] = lut256[(c >> 16) & 255u];
        dst[i + 3] = lut256[c >> 24];
    }
    for (; i < n; i++) {
        dst[i] = lut256[cov[i]];
    }
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_tail_mask(int r) {
    return _mm256_cmpgt_epi32(_mm256_set1_epi32(r), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE void wui_tk_avx2_store_part(uint32_t *dst, __m256i v, int r) {
    _mm256_maskstore_epi32((int *)dst, wui_tk_avx2_tail_mask(r), v);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_load_part(const uint32_t *src, int r) {
    return _mm256_maskload_epi32((const int *)src, wui_tk_avx2_tail_mask(r));
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_bytes(uint64_t bytes) {
    return _mm256_cvtepu8_epi32(_mm_cvtsi64_si128((long long)bytes));
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE unsigned wui_tk_avx2_bits(__m256i m) {
    return (unsigned)_mm256_movemask_ps(_mm256_castsi256_ps(m));
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE bool wui_tk_avx2_all(__m256i m) {
    return _mm256_movemask_epi8(m) == -1;
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_index(uint32_t packed) {
    return _mm256_and_si256(_mm256_srlv_epi32(WUI_TK_V8(packed),
                                              _mm256_setr_epi32(0, 3, 6, 9, 12, 15, 18, 21)),
                            WUI_TK_V8(7));
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_pack_lanes(
    __m256i v, unsigned m, __m256i front) {
    return _mm256_and_si256(
        _mm256_permutevar8x32_epi32(v, wui_tk_avx2_index(wui_tk_avx2_pack[m])), front);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_unpack_lanes(
    __m256i base, __m256i v, unsigned m, __m256i mv) {
    return _mm256_blendv_epi8(
        base, _mm256_permutevar8x32_epi32(v, wui_tk_avx2_index(wui_tk_avx2_unpack[m])), mv);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_lin_pair(__m256i idx, int w) {
    const int *base = (const int *)(const void *)wui_tk_srgb_to_linear;
    if (w <= 4) {
        return _mm256_zextsi128_si256(_mm_i32gather_epi32(base, _mm256_castsi256_si128(idx), 2));
    }
    return _mm256_i32gather_epi32(base, idx, 2);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_lin(__m256i idx, int w) {
    return _mm256_and_si256(wui_tk_avx2_lin_pair(idx, w), WUI_TK_V8(0xFFFF));
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_enc(__m256i idx, int w) {
    const int *base = (const int *)(const void *)wui_tk_srgb_from_linear;
    __m256i v = w <= 4
        ? _mm256_zextsi128_si256(_mm_i32gather_epi32(base, _mm256_castsi256_si128(idx), 1))
        : _mm256_i32gather_epi32(base, idx, 1);
    return _mm256_and_si256(v, WUI_TK_V8(0xFF));
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_div255_wide(__m256i t) {
    __m256i h = _mm256_srli_epi32(t, 8);
    __m256i z = _mm256_add_epi32(_mm256_add_epi32(h, _mm256_and_si256(t, WUI_TK_V8(255))),
                                 WUI_TK_V8(1));
    return _mm256_add_epi32(h, _mm256_srli_epi32(_mm256_add_epi32(z, _mm256_slli_epi32(z, 8)), 16));
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_div255_narrow(__m256i x) {
    return _mm256_srli_epi32(_mm256_add_epi32(_mm256_add_epi32(x, WUI_TK_V8(1)),
                                              _mm256_srli_epi32(x, 8)), 8);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_lum16(__m256i lr, __m256i lg, __m256i lb) {
    __m256i n = _mm256_add_epi32(
        _mm256_add_epi32(_mm256_mullo_epi32(lr, WUI_TK_V8(2126)),
                         _mm256_mullo_epi32(lg, WUI_TK_V8(7152))),
        _mm256_add_epi32(_mm256_mullo_epi32(lb, WUI_TK_V8(722)), WUI_TK_V8(5000)));
    const __m256i m = _mm256_set1_epi64x(3518437209LL);
    __m256i even = _mm256_srli_epi64(_mm256_mul_epu32(n, m), 45);
    __m256i odd = _mm256_srli_epi64(_mm256_mul_epu32(_mm256_srli_epi64(n, 32), m), 13);
    return _mm256_blend_epi32(even, odd, 0xAA);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_channel(
    __m256i lfg, __m256i lbg, __m256i a, __m256i ia, int w) {
    __m256i t = _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(lfg, a),
                                                  _mm256_mullo_epi32(lbg, ia)),
                                 WUI_TK_V8(127));
    return wui_tk_avx2_enc(wui_tk_avx2_div255_wide(t), w);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_coverage(
    __m256i fg_s, __m256i lfg_s, __m256i bg_s, __m256i lbg_s, __m256i a, int w) {
    __m256i ia = _mm256_sub_epi32(WUI_TK_V8(255), a);
    __m256i mix = _mm256_madd_epi16(_mm256_or_si256(fg_s, _mm256_slli_epi32(bg_s, 16)),
                                    _mm256_or_si256(a, _mm256_slli_epi32(ia, 16)));
    __m256i i = wui_tk_avx2_div255_narrow(mix);
    __m256i f = _mm256_sub_epi32(mix, _mm256_sub_epi32(_mm256_slli_epi32(i, 8), i));
    __m256i lohi = wui_tk_avx2_lin_pair(i, w);
    __m256i lo = _mm256_and_si256(lohi, WUI_TK_V8(0xFFFF));
    __m256i hi = _mm256_srli_epi32(lohi, 16);
    __m256i blend_l = _mm256_add_epi32(
        lo, wui_tk_avx2_div255_wide(_mm256_mullo_epi32(_mm256_sub_epi32(hi, lo), f)));
    __m256i diff = _mm256_sub_epi32(lfg_s, lbg_s);
    __m256i e = _mm256_sub_epi32(blend_l, lbg_s);
    __m256i half = _mm256_srai_epi32(_mm256_add_epi32(diff, _mm256_srli_epi32(diff, 31)), 1);
    __m256i num = _mm256_add_epi32(_mm256_sub_epi32(_mm256_slli_epi32(e, 8), e), half);
    __m256i flat = _mm256_cmpeq_epi32(diff, _mm256_setzero_si256());
    __m256i den = _mm256_or_si256(diff, _mm256_and_si256(flat, WUI_TK_V8(1)));
    __m128i q0 = _mm256_cvttpd_epi32(_mm256_div_pd(
        _mm256_cvtepi32_pd(_mm256_castsi256_si128(num)),
        _mm256_cvtepi32_pd(_mm256_castsi256_si128(den))));
    __m256i c;
    if (w <= 4) {
        c = _mm256_zextsi128_si256(q0);
    } else {
        __m128i q1 = _mm256_cvttpd_epi32(_mm256_div_pd(
            _mm256_cvtepi32_pd(_mm256_extracti128_si256(num, 1)),
            _mm256_cvtepi32_pd(_mm256_extracti128_si256(den, 1))));
        c = _mm256_set_m128i(q1, q0);
    }
    c = _mm256_min_epi32(_mm256_max_epi32(c, _mm256_setzero_si256()), WUI_TK_V8(255));
    return _mm256_blendv_epi8(c, a, flat);
}

struct wui_tk_avx2_blend {
    __m256i fg, lfg_r, lfg_g, lfg_b, fg_l, fg_s, lfg_s;
    __m256i lr, lg, lb, bg_s, lbg_s;
    uint32_t bg;
    int fg_lum;
    bool have_bg, bg_far;
};

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE void wui_tk_avx2_blend_init(
    struct wui_tk_avx2_blend *b, uint32_t fg, int fg_l) {
    const __m256i zero = _mm256_setzero_si256();
    int fg_s = wui_tk_srgb_from_linear[fg_l];
    b->fg = WUI_TK_V8(fg);
    b->lfg_r = WUI_TK_V8(wui_tk_srgb_to_linear[(fg >> 16) & 255u]);
    b->lfg_g = WUI_TK_V8(wui_tk_srgb_to_linear[(fg >> 8) & 255u]);
    b->lfg_b = WUI_TK_V8(wui_tk_srgb_to_linear[fg & 255u]);
    b->fg_l = WUI_TK_V8(fg_l);
    b->fg_s = WUI_TK_V8(fg_s);
    b->lfg_s = WUI_TK_V8(wui_tk_srgb_to_linear[fg_s]);
    b->lr = b->lg = b->lb = b->bg_s = b->lbg_s = zero;
    b->bg = 0u;
    b->fg_lum = fg_l;
    b->bg_far = false;
    b->have_bg = false;
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE void wui_tk_avx2_blend_set_bg(
    struct wui_tk_avx2_blend *b, uint32_t bg) {
    int bg_l = (int)wui_tk_blend_lum16_raw(bg);
    int bg_s = wui_tk_srgb_from_linear[bg_l];
    int diff = b->fg_lum - bg_l;
    b->lr = WUI_TK_V8(wui_tk_srgb_to_linear[(bg >> 16) & 255u]);
    b->lg = WUI_TK_V8(wui_tk_srgb_to_linear[(bg >> 8) & 255u]);
    b->lb = WUI_TK_V8(wui_tk_srgb_to_linear[bg & 255u]);
    b->bg_s = WUI_TK_V8(bg_s);
    b->lbg_s = WUI_TK_V8(wui_tk_srgb_to_linear[bg_s]);
    b->bg = bg;
    b->bg_far = diff <= -66 || diff >= 66;
    b->have_bg = true;
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_rgb8(const uint8_t *p) {
    /* Load two overlapping 16-byte halves spanning exactly 24 bytes [0, 23] so
     * guarded inputs ending at byte 24 cannot fault. */
    __m128i lo = _mm_loadu_si128((const __m128i *)p);
    __m128i hi = _mm_loadu_si128((const __m128i *)(p + 8));
    __m256i raw = _mm256_inserti128_si256(_mm256_castsi128_si256(lo), hi, 1);
    const __m256i shuf = _mm256_setr_epi8(
        0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1,
        4, 5, 6, -1, 7, 8, 9, -1, 10, 11, 12, -1, 13, 14, 15, -1);
    return _mm256_shuffle_epi8(raw, shuf);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m128i wui_tk_avx2_rgb4(const uint8_t *p) {
    /* Load two overlapping 8-byte halves spanning exactly 12 bytes [0, 11]. */
    __m128i lo = _mm_loadl_epi64((const __m128i *)p);
    __m128i hi = _mm_loadl_epi64((const __m128i *)(p + 4));
    __m128i raw = _mm_unpacklo_epi64(lo, hi);
    const __m128i shuf = _mm_setr_epi8(
        0, 1, 2, -1, 3, 4, 5, -1, 10, 11, 12, -1, 13, 14, 15, -1);
    return _mm_shuffle_epi8(raw, shuf);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_blend_lanes(
    struct wui_tk_avx2_blend *b, __m256i p, __m256i a, int w) {
    const __m256i c255 = WUI_TK_V8(255);
    const __m256i zero = _mm256_setzero_si256();
    __m256i front = wui_tk_avx2_tail_mask(w);
    __m256i back = _mm256_xor_si256(front, WUI_TK_V8(-1));
    bool uniform = b->have_bg &&
        wui_tk_avx2_all(_mm256_or_si256(_mm256_cmpeq_epi32(p, WUI_TK_V8(b->bg)), back));
    if (!uniform) {
        uint32_t p0 = (uint32_t)_mm256_cvtsi256_si32(p);
        if (wui_tk_avx2_all(_mm256_or_si256(_mm256_cmpeq_epi32(p, WUI_TK_V8(p0)), back))) {
            wui_tk_avx2_blend_set_bg(b, p0);
            uniform = true;
        }
    }
    __m256i edge = _mm256_or_si256(_mm256_cmpeq_epi32(a, zero), _mm256_cmpeq_epi32(a, c255));
    __m256i mid = _mm256_andnot_si256(edge, front);
    __m256i lr, lg, lb, need, bg_s = zero, lbg_s = zero;
    if (uniform) {
        lr = b->lr;
        lg = b->lg;
        lb = b->lb;
        bg_s = b->bg_s;
        lbg_s = b->lbg_s;
        need = b->bg_far ? mid : zero;
    } else {
        lr = wui_tk_avx2_lin(_mm256_and_si256(_mm256_srli_epi32(p, 16), c255), w);
        lg = wui_tk_avx2_lin(_mm256_and_si256(_mm256_srli_epi32(p, 8), c255), w);
        lb = wui_tk_avx2_lin(_mm256_and_si256(p, c255), w);
        __m256i bg_l = wui_tk_avx2_lum16(lr, lg, lb);
        need = _mm256_and_si256(mid, _mm256_cmpgt_epi32(
            _mm256_abs_epi32(_mm256_sub_epi32(b->fg_l, bg_l)), WUI_TK_V8(65)));
        if (_mm256_movemask_epi8(need)) {
            bg_s = wui_tk_avx2_enc(bg_l, w);
            lbg_s = wui_tk_avx2_lin(bg_s, w);
        }
    }
    if (_mm256_movemask_epi8(need)) {
        a = _mm256_blendv_epi8(a, wui_tk_avx2_coverage(b->fg_s, b->lfg_s, bg_s, lbg_s, a, w), need);
    }
    __m256i m0 = _mm256_cmpeq_epi32(a, zero);
    __m256i m255 = _mm256_cmpeq_epi32(a, c255);
    __m256i ia = _mm256_sub_epi32(c255, a);
    __m256i r = wui_tk_avx2_channel(b->lfg_r, lr, a, ia, w);
    __m256i g = wui_tk_avx2_channel(b->lfg_g, lg, a, ia, w);
    __m256i bl = wui_tk_avx2_channel(b->lfg_b, lb, a, ia, w);
    __m256i bg_a = _mm256_srli_epi32(p, 24);
    __m256i oa = _mm256_add_epi32(a, wui_tk_avx2_div255_narrow(
        _mm256_add_epi32(_mm256_madd_epi16(bg_a, ia), WUI_TK_V8(127))));
    __m256i res = _mm256_or_si256(_mm256_or_si256(_mm256_slli_epi32(oa, 24),
                                                  _mm256_slli_epi32(r, 16)),
                                  _mm256_or_si256(_mm256_slli_epi32(g, 8), bl));
    res = _mm256_blendv_epi8(res, p, m0);
    return _mm256_blendv_epi8(res, b->fg, m255);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_premul_channel(
    __m256i c, __m256i bgc, __m256i half, __m256 af, __m256i cov, __m256i ia, int w) {
    __m256i x = _mm256_add_epi32(_mm256_sub_epi32(_mm256_slli_epi32(c, 8), c), half);
    __m256i q = _mm256_cvttps_epi32(_mm256_div_ps(_mm256_cvtepi32_ps(x), af));
    q = _mm256_min_epi32(q, WUI_TK_V8(255));
    return wui_tk_avx2_channel(wui_tk_avx2_lin(q, w), wui_tk_avx2_lin(bgc, w), cov, ia, w);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_premul_lanes(
    __m256i p, __m256i bgp, bool faint, int w) {
    const __m256i c255 = WUI_TK_V8(255);
    __m256i a = _mm256_srli_epi32(p, 24);
    __m256i cov = faint ? _mm256_srli_epi32(_mm256_add_epi32(a, WUI_TK_V8(1)), 1) : a;
    __m256i ia = _mm256_sub_epi32(c255, cov);
    __m256 af = _mm256_cvtepi32_ps(_mm256_max_epi32(a, WUI_TK_V8(1)));
    __m256i half = _mm256_srli_epi32(a, 1);
    __m256i r = wui_tk_avx2_premul_channel(
        _mm256_and_si256(_mm256_srli_epi32(p, 16), c255),
        _mm256_and_si256(_mm256_srli_epi32(bgp, 16), c255), half, af, cov, ia, w);
    __m256i g = wui_tk_avx2_premul_channel(
        _mm256_and_si256(_mm256_srli_epi32(p, 8), c255),
        _mm256_and_si256(_mm256_srli_epi32(bgp, 8), c255), half, af, cov, ia, w);
    __m256i b = wui_tk_avx2_premul_channel(_mm256_and_si256(p, c255),
                                           _mm256_and_si256(bgp, c255), half, af, cov, ia, w);
    return _mm256_or_si256(_mm256_or_si256(WUI_TK_V8(0xFF000000u), _mm256_slli_epi32(r, 16)),
                           _mm256_or_si256(_mm256_slli_epi32(g, 8), b));
}

WUI_TK_TARGET_AVX2
static inline void wui_tk_fill_avx2(uint32_t *dst, int n, uint32_t color) {
    if (n < 8) {
        if (n >= 4) {
            __m128i v = WUI_TK_V4(color);
            _mm_storeu_si128((__m128i *)dst, v);
            _mm_storeu_si128((__m128i *)(dst + n - 4), v);
        } else if (n >= 2) {
            uint64_t v = ((uint64_t)color << 32) | color;
            memcpy(dst, &v, 8);
            memcpy(dst + n - 2, &v, 8);
        } else if (n == 1) {
            dst[0] = color;
        }
        return;
    }
    __m256i v = WUI_TK_V8(color);
    int i = 0;
    for (; i + 32 <= n; i += 32) {
        _mm256_storeu_si256((__m256i *)(dst + i), v);
        _mm256_storeu_si256((__m256i *)(dst + i + 8), v);
        _mm256_storeu_si256((__m256i *)(dst + i + 16), v);
        _mm256_storeu_si256((__m256i *)(dst + i + 24), v);
    }
    for (; i + 8 <= n; i += 8) {
        _mm256_storeu_si256((__m256i *)(dst + i), v);
    }
    if (i < n) {
        _mm256_storeu_si256((__m256i *)(dst + n - 8), v);
    }
}

WUI_TK_TARGET_AVX2
static inline void wui_tk_blit_tile_avx2(uint32_t *dst, size_t dst_stride_px,
                                         const uint32_t *tile, int cw, int ch) {
    if (cw <= 0 || ch <= 0) {
        return;
    }
    if (cw == 8) {
        for (int y = 0; y < ch; y++) {
            _mm256_storeu_si256((__m256i *)(dst + (size_t)y * dst_stride_px),
                                _mm256_loadu_si256((const __m256i *)(tile + (size_t)y * 8)));
        }
        return;
    }
    if (cw > 8) {
        for (int y = 0; y < ch; y++) {
            const uint32_t *s = tile + (size_t)y * (size_t)cw;
            uint32_t *d = dst + (size_t)y * dst_stride_px;
            int x = 0;
            for (; x + 8 <= cw; x += 8) {
                _mm256_storeu_si256((__m256i *)(d + x),
                                    _mm256_loadu_si256((const __m256i *)(s + x)));
            }
            if (x < cw) {
                _mm256_storeu_si256((__m256i *)(d + cw - 8),
                                    _mm256_loadu_si256((const __m256i *)(s + cw - 8)));
            }
        }
        return;
    }
    if (cw >= 4) {
        for (int y = 0; y < ch; y++) {
            const uint32_t *s = tile + (size_t)y * (size_t)cw;
            uint32_t *d = dst + (size_t)y * dst_stride_px;
            __m128i a = _mm_loadu_si128((const __m128i *)s);
            __m128i b = _mm_loadu_si128((const __m128i *)(s + cw - 4));
            _mm_storeu_si128((__m128i *)d, a);
            _mm_storeu_si128((__m128i *)(d + cw - 4), b);
        }
        return;
    }
    wui_tk_blit_tile_scalar(dst, dst_stride_px, tile, cw, ch);
}

WUI_TK_TARGET_AVX2
static inline void wui_tk_compose_alpha_lut_avx2(uint32_t *dst, const uint8_t *cov, int n,
                                                 const uint32_t *lut256) {
    wui_tk_lut_rows(dst, cov, n, lut256);
}

WUI_TK_TARGET_AVX2
static inline void wui_tk_compose_subpx_lut_avx2(uint32_t *dst, const uint8_t *cov, int n,
                                                 const struct wui_tk_subpx_lut *lut, uint32_t bg) {
    if (n <= 0) {
        return;
    }
    if (n < 4) {
        wui_tk_compose_subpx_lut_scalar(dst, cov, n, lut, bg);
        return;
    }
    const unsigned bg_a = bg >> 24;
    const bool opaque = bg_a == 255u;
    const __m256i vbg = WUI_TK_V8(bg);
    const __m256i c255 = WUI_TK_V8(255);
    const __m256i zero = _mm256_setzero_si256();
    const __m256i alpha_ff = WUI_TK_V8(0xFF000000u);
    const __m256i bg_av = WUI_TK_V8(bg_a);
    const int *lr_base = (const int *)(const void *)lut->r;
    const int *lg_base = (const int *)(const void *)lut->g;
    const int *lb_base = (const int *)(const void *)lut->b;
    int i = 0;
    for (; i + 8 <= n; i += 8) {
        __m256i v = wui_tk_avx2_rgb8(cov + 3 * i);
        __m256i live = _mm256_xor_si256(_mm256_cmpeq_epi32(v, zero), WUI_TK_V8(-1));
        if (_mm256_testz_si256(live, live)) {
            _mm256_storeu_si256((__m256i *)(dst + i), vbg);
            continue;
        }
        __m256i sr = _mm256_and_si256(v, c255);
        __m256i sg = _mm256_and_si256(_mm256_srli_epi32(v, 8), c255);
        __m256i sb = _mm256_srli_epi32(v, 16);
        __m256i lr = _mm256_mask_i32gather_epi32(zero, lr_base, sr, live, 4);
        __m256i lg = _mm256_mask_i32gather_epi32(zero, lg_base, sg, live, 4);
        __m256i lb = _mm256_mask_i32gather_epi32(zero, lb_base, sb, live, 4);
        __m256i rgb = _mm256_or_si256(_mm256_or_si256(lr, lg), lb);
        __m256i px;
        if (opaque) {
            px = _mm256_or_si256(alpha_ff, rgb);
        } else {
            __m256i max_a = _mm256_max_epi32(sr, _mm256_max_epi32(sg, sb));
            __m256i oa = _mm256_add_epi32(max_a, wui_tk_avx2_div255_narrow(_mm256_add_epi32(
                _mm256_madd_epi16(bg_av, _mm256_sub_epi32(c255, max_a)), WUI_TK_V8(127))));
            px = _mm256_or_si256(_mm256_slli_epi32(oa, 24), rgb);
        }
        _mm256_storeu_si256((__m256i *)(dst + i), _mm256_blendv_epi8(vbg, px, live));
    }
    if (i + 4 <= n) {
        const __m128i vbg4 = _mm256_castsi256_si128(vbg);
        const __m128i c255_4 = _mm256_castsi256_si128(c255);
        const __m128i zero4 = _mm_setzero_si128();
        __m128i v = wui_tk_avx2_rgb4(cov + 3 * i);
        __m128i live = _mm_xor_si128(_mm_cmpeq_epi32(v, zero4), WUI_TK_V4(-1));
        if (_mm_testz_si128(live, live)) {
            _mm_storeu_si128((__m128i *)(dst + i), vbg4);
        } else {
            __m128i sr = _mm_and_si128(v, c255_4);
            __m128i sg = _mm_and_si128(_mm_srli_epi32(v, 8), c255_4);
            __m128i sb = _mm_srli_epi32(v, 16);
            __m128i lr = _mm_mask_i32gather_epi32(zero4, lr_base, sr, live, 4);
            __m128i lg = _mm_mask_i32gather_epi32(zero4, lg_base, sg, live, 4);
            __m128i lb = _mm_mask_i32gather_epi32(zero4, lb_base, sb, live, 4);
            __m128i rgb = _mm_or_si128(_mm_or_si128(lr, lg), lb);
            __m128i px;
            if (opaque) {
                px = _mm_or_si128(WUI_TK_V4(0xFF000000u), rgb);
            } else {
                __m128i max_a = _mm_max_epi32(sr, _mm_max_epi32(sg, sb));
                __m128i prod = _mm_add_epi32(
                    _mm_madd_epi16(WUI_TK_V4(bg_a), _mm_sub_epi32(c255_4, max_a)), WUI_TK_V4(127));
                __m128i oa = _mm_add_epi32(
                    max_a, _mm_srli_epi32(_mm_add_epi32(_mm_add_epi32(prod, WUI_TK_V4(1)),
                                                        _mm_srli_epi32(prod, 8)), 8));
                px = _mm_or_si128(_mm_slli_epi32(oa, 24), rgb);
            }
            _mm_storeu_si128((__m128i *)(dst + i), _mm_blendv_epi8(vbg4, px, live));
        }
        i += 4;
    }
    if (i < n) {
        wui_tk_compose_subpx_lut_scalar(dst + i, cov + 3 * i, n - i, lut, bg);
    }
}

WUI_TK_TARGET_AVX2
static inline void wui_tk_compose_color_avx2(uint32_t *dst, const uint32_t *premul, int n,
                                             bool faint) {
    if (n <= 0) {
        return;
    }
    wui_tk_srgb_ensure_luts();
    const __m256i alpha = WUI_TK_V8(0xFF000000u);
    const __m256i zero = _mm256_setzero_si256();
    for (int i = 0; i < n; i += 8) {
        int r = n - i < 8 ? n - i : 8;
        __m256i p = r == 8 ? _mm256_loadu_si256((const __m256i *)(premul + i))
                           : wui_tk_avx2_load_part(premul + i, r);
        __m256i live = _mm256_xor_si256(_mm256_cmpeq_epi32(_mm256_and_si256(p, alpha), zero),
                                        WUI_TK_V8(-1));
        unsigned m = wui_tk_avx2_bits(live);
        if (!m) {
            continue;
        }
        __m256i bgp = r == 8 ? _mm256_loadu_si256((const __m256i *)(dst + i))
                             : wui_tk_avx2_load_part(dst + i, r);
        int w = __builtin_popcount(m);
        __m256i front = wui_tk_avx2_tail_mask(w);
        __m256i rc = wui_tk_avx2_premul_lanes(
            wui_tk_avx2_pack_lanes(p, m, front),
            wui_tk_avx2_pack_lanes(bgp, m, front), faint, w);
        __m256i res = wui_tk_avx2_unpack_lanes(bgp, rc, m, live);
        if (r == 8) {
            _mm256_storeu_si256((__m256i *)(dst + i), res);
        } else {
            wui_tk_avx2_store_part(dst + i, res, r);
        }
    }
}

WUI_TK_TARGET_AVX2
static inline void wui_tk_blend_any_avx2(uint32_t *dst, const uint8_t *cov, int n, uint32_t fg) {
    if (n <= 0) {
        return;
    }
    if (n <= 8) {
        wui_tk_blend_any_scalar(dst, cov, n, fg);
        return;
    }
    wui_tk_srgb_ensure_luts();
    int fg_l = (int)wui_tk_blend_lum16_raw(fg);
    struct wui_tk_avx2_blend b;
    b.have_bg = false;
    bool ready = false;
    struct wui_tk_bg_lum lum = {0};
    const __m256i zero = _mm256_setzero_si256();
    const __m256i fgv = WUI_TK_V8(fg);
    for (int i = 0; i < n; i += 8) {
        int r = n - i < 8 ? n - i : 8;
        uint64_t bytes;
        if (r == 8) {
            memcpy(&bytes, cov + i, 8);
        } else {
            bytes = wui_tk_load_bytes(cov + i, r);
        }
        if (!bytes) {
            continue;
        }
        __m256i a = wui_tk_avx2_bytes(bytes);
        __m256i full = _mm256_cmpeq_epi32(a, WUI_TK_V8(255));
        __m256i midv = _mm256_xor_si256(_mm256_or_si256(full, _mm256_cmpeq_epi32(a, zero)),
                                        WUI_TK_V8(-1));
        unsigned m = wui_tk_avx2_bits(midv);
        unsigned f = wui_tk_avx2_bits(full);
        int w = __builtin_popcount(m);
        __m256i p = zero;
        bool vector = w > WUI_TK_SCALAR_LANES;
        if (vector) {
            p = r == 8 ? _mm256_loadu_si256((const __m256i *)(dst + i))
                       : wui_tk_avx2_load_part(dst + i, r);
            __m256i first = _mm256_permutevar8x32_epi32(p, WUI_TK_V8(__builtin_ctz(m)));
            vector = wui_tk_avx2_all(_mm256_or_si256(
                _mm256_cmpeq_epi32(p, first), _mm256_xor_si256(midv, WUI_TK_V8(-1))));
        }
        if (!vector) {
            for (; m; m &= m - 1u) {
                int j = i + __builtin_ctz(m);
                dst[j] = wui_tk_blend_px_cached(fg, fg_l, dst[j], cov[j], &lum);
            }
            for (; f; f &= f - 1u) {
                dst[i + __builtin_ctz(f)] = fg;
            }
            continue;
        }
        if (!ready) {
            wui_tk_avx2_blend_init(&b, fg, fg_l);
            ready = true;
        }
        __m256i front = wui_tk_avx2_tail_mask(w);
        __m256i rc = wui_tk_avx2_blend_lanes(
            &b, wui_tk_avx2_pack_lanes(p, m, front), wui_tk_avx2_pack_lanes(a, m, front), w);
        __m256i res = wui_tk_avx2_unpack_lanes(_mm256_blendv_epi8(p, fgv, full), rc, m, midv);
        if (r == 8) {
            _mm256_storeu_si256((__m256i *)(dst + i), res);
        } else {
            wui_tk_avx2_store_part(dst + i, res, r);
        }
    }
}

struct wui_tk_avx2_subpx_ink {
    __m256i fg_r, fg_g, fg_b, lfg_r, lfg_g, lfg_b;
    __m256i br, bgg, bb, lbr, lbg, lbb;
    uint32_t bg;
    unsigned fr, fgg, fb;
    int lfr, lfgg, lfb;
    bool have_bg, opaque_bg;
    bool far_r, far_g, far_b;
    bool same_r, same_g, same_b;
};

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE void wui_tk_avx2_subpx_set_bg(
    struct wui_tk_avx2_subpx_ink *k, uint32_t bg) {
    unsigned br = (bg >> 16) & 255u;
    unsigned bgg = (bg >> 8) & 255u;
    unsigned bb = bg & 255u;
    int lbr = wui_tk_srgb_to_linear[br];
    int lbg = wui_tk_srgb_to_linear[bgg];
    int lbb = wui_tk_srgb_to_linear[bb];
    int dr = k->lfr - lbr;
    int dg = k->lfgg - lbg;
    int db = k->lfb - lbb;
    k->bg = bg;
    k->br = WUI_TK_V8(br);
    k->bgg = WUI_TK_V8(bgg);
    k->bb = WUI_TK_V8(bb);
    k->lbr = WUI_TK_V8(lbr);
    k->lbg = WUI_TK_V8(lbg);
    k->lbb = WUI_TK_V8(lbb);
    k->opaque_bg = (bg >> 24) == 255u;
    k->far_r = dr <= -66 || dr >= 66;
    k->far_g = dg <= -66 || dg >= 66;
    k->far_b = db <= -66 || db >= 66;
    k->same_r = br == k->fr;
    k->same_g = bgg == k->fgg;
    k->same_b = bb == k->fb;
    k->have_bg = true;
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_subpx_channel(
    __m256i fgc, __m256i lfg, __m256i bgc, __m256i lbg, __m256i cov, int w,
    bool uniform, bool known_far, bool same_ch) {
    if ((uniform && same_ch) || _mm256_testz_si256(cov, cov)) {
        return bgc;
    }
    const __m256i c255 = WUI_TK_V8(255);
    const __m256i zero = _mm256_setzero_si256();
    __m256i edge = _mm256_or_si256(_mm256_cmpeq_epi32(cov, zero), _mm256_cmpeq_epi32(cov, c255));
    __m256i mid = _mm256_andnot_si256(edge, WUI_TK_V8(-1));
    __m256i need;
    if (uniform) {
        need = known_far ? mid : zero;
    } else {
        need = _mm256_and_si256(mid, _mm256_cmpgt_epi32(
            _mm256_abs_epi32(_mm256_sub_epi32(lfg, lbg)), WUI_TK_V8(65)));
    }
    __m256i a = cov;
    if (_mm256_movemask_epi8(need)) {
        a = _mm256_blendv_epi8(cov, wui_tk_avx2_coverage(fgc, lfg, bgc, lbg, cov, w), need);
    }
    return wui_tk_avx2_channel(lfg, lbg, a, _mm256_sub_epi32(c255, a), w);
}

WUI_TK_TARGET_AVX2
static inline WUI_TK_ALWAYS_INLINE __m256i wui_tk_avx2_subpx_lanes(
    struct wui_tk_avx2_subpx_ink *k, __m256i p, __m256i v, int w) {
    const __m256i c255 = WUI_TK_V8(255);
    __m256i front = wui_tk_avx2_tail_mask(w);
    __m256i back = _mm256_xor_si256(front, WUI_TK_V8(-1));
    bool uniform = k->have_bg &&
        wui_tk_avx2_all(_mm256_or_si256(_mm256_cmpeq_epi32(p, WUI_TK_V8(k->bg)), back));
    if (!uniform) {
        uint32_t p0 = (uint32_t)_mm256_cvtsi256_si32(p);
        if (wui_tk_avx2_all(_mm256_or_si256(_mm256_cmpeq_epi32(p, WUI_TK_V8(p0)), back))) {
            wui_tk_avx2_subpx_set_bg(k, p0);
            uniform = true;
        }
    }
    __m256i cr = _mm256_and_si256(v, c255);
    __m256i cg = _mm256_and_si256(_mm256_srli_epi32(v, 8), c255);
    __m256i cb = _mm256_srli_epi32(v, 16);
    __m256i br, bgg, bb, lbr, lbg, lbb;
    bool far_r = false, far_g = false, far_b = false;
    bool same_r = false, same_g = false, same_b = false;
    bool opaque_bg = false;
    if (uniform) {
        br = k->br;
        bgg = k->bgg;
        bb = k->bb;
        lbr = k->lbr;
        lbg = k->lbg;
        lbb = k->lbb;
        far_r = k->far_r;
        far_g = k->far_g;
        far_b = k->far_b;
        same_r = k->same_r;
        same_g = k->same_g;
        same_b = k->same_b;
        opaque_bg = k->opaque_bg;
    } else {
        br = _mm256_and_si256(_mm256_srli_epi32(p, 16), c255);
        bgg = _mm256_and_si256(_mm256_srli_epi32(p, 8), c255);
        bb = _mm256_and_si256(p, c255);
        lbr = wui_tk_avx2_lin(br, w);
        lbg = wui_tk_avx2_lin(bgg, w);
        lbb = wui_tk_avx2_lin(bb, w);
    }
    __m256i r = wui_tk_avx2_subpx_channel(
        k->fg_r, k->lfg_r, br, lbr, cr, w, uniform, far_r, same_r);
    __m256i g = wui_tk_avx2_subpx_channel(
        k->fg_g, k->lfg_g, bgg, lbg, cg, w, uniform, far_g, same_g);
    __m256i b = wui_tk_avx2_subpx_channel(
        k->fg_b, k->lfg_b, bb, lbb, cb, w, uniform, far_b, same_b);
    __m256i oa_sh;
    if (opaque_bg) {
        oa_sh = WUI_TK_V8(0xFF000000u);
    } else {
        __m256i bg_a = _mm256_srli_epi32(p, 24);
        if (wui_tk_avx2_all(_mm256_or_si256(_mm256_cmpeq_epi32(bg_a, c255), back))) {
            oa_sh = WUI_TK_V8(0xFF000000u);
        } else {
            __m256i max_a = _mm256_max_epi32(cr, _mm256_max_epi32(cg, cb));
            __m256i oa = _mm256_add_epi32(max_a, wui_tk_avx2_div255_narrow(_mm256_add_epi32(
                _mm256_madd_epi16(bg_a, _mm256_sub_epi32(c255, max_a)), WUI_TK_V8(127))));
            oa_sh = _mm256_slli_epi32(oa, 24);
        }
    }
    return _mm256_or_si256(
        _mm256_or_si256(oa_sh, _mm256_slli_epi32(r, 16)),
        _mm256_or_si256(_mm256_slli_epi32(g, 8), b));
}

WUI_TK_TARGET_AVX2
static inline void wui_tk_blend_any_subpx_avx2(uint32_t *dst, const uint8_t *cov, int n, uint32_t fg) {
    if (n <= 0) {
        return;
    }
    if (n <= 3) {
        wui_tk_blend_any_subpx_scalar(dst, cov, n, fg);
        return;
    }
    wui_tk_srgb_ensure_luts();
    unsigned fr = (fg >> 16) & 255u, fgg = (fg >> 8) & 255u, fb = fg & 255u;
    const __m256i zero = _mm256_setzero_si256();
    struct wui_tk_avx2_subpx_ink k;
    k.fr = fr;
    k.fgg = fgg;
    k.fb = fb;
    k.lfr = wui_tk_srgb_to_linear[fr];
    k.lfgg = wui_tk_srgb_to_linear[fgg];
    k.lfb = wui_tk_srgb_to_linear[fb];
    k.fg_r = WUI_TK_V8(fr);
    k.fg_g = WUI_TK_V8(fgg);
    k.fg_b = WUI_TK_V8(fb);
    k.lfg_r = WUI_TK_V8(k.lfr);
    k.lfg_g = WUI_TK_V8(k.lfgg);
    k.lfg_b = WUI_TK_V8(k.lfb);
    k.br = k.bgg = k.bb = k.lbr = k.lbg = k.lbb = zero;
    k.bg = 0u;
    k.have_bg = false;
    k.opaque_bg = false;
    k.far_r = k.far_g = k.far_b = false;
    k.same_r = k.same_g = k.same_b = false;
    int i = 0;
    for (; i + 8 <= n; i += 8) {
        __m256i v = wui_tk_avx2_rgb8(cov + 3 * i);
        __m256i live = _mm256_xor_si256(_mm256_cmpeq_epi32(v, zero), WUI_TK_V8(-1));
        unsigned m = wui_tk_avx2_bits(live);
        if (!m) {
            continue;
        }
        __m256i p = _mm256_loadu_si256((const __m256i *)(dst + i));
        int w = __builtin_popcount(m);
        __m256i front = wui_tk_avx2_tail_mask(w);
        __m256i rc = wui_tk_avx2_subpx_lanes(
            &k, wui_tk_avx2_pack_lanes(p, m, front), wui_tk_avx2_pack_lanes(v, m, front), w);
        _mm256_storeu_si256((__m256i *)(dst + i), wui_tk_avx2_unpack_lanes(p, rc, m, live));
    }
    if (i + 4 <= n) {
        __m256i v = _mm256_zextsi128_si256(wui_tk_avx2_rgb4(cov + 3 * i));
        __m256i live = _mm256_xor_si256(_mm256_cmpeq_epi32(v, zero), WUI_TK_V8(-1));
        unsigned m = wui_tk_avx2_bits(live);
        if (m) {
            __m256i p = _mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)(dst + i)));
            int w = __builtin_popcount(m);
            __m256i front = wui_tk_avx2_tail_mask(w);
            __m256i rc = wui_tk_avx2_subpx_lanes(
                &k, wui_tk_avx2_pack_lanes(p, m, front), wui_tk_avx2_pack_lanes(v, m, front), w);
            __m256i res = wui_tk_avx2_unpack_lanes(p, rc, m, live);
            _mm_storeu_si128((__m128i *)(dst + i), _mm256_castsi256_si128(res));
        }
        i += 4;
    }
    if (i < n) {
        wui_tk_blend_any_subpx_scalar(dst + i, cov + 3 * i, n - i, fg);
    }
}

WUI_TK_TARGET_AVX2
static inline void wui_tk_blend_rect_avx2(uint32_t *dst, int n, uint32_t color, uint8_t a) {
    if (n <= 0 || !a) {
        return;
    }
    if (a == 255u) {
        wui_tk_fill_avx2(dst, n, color);
        return;
    }
    if (n < 4) {
        wui_tk_blend_rect_scalar(dst, n, color, a);
        return;
    }
    wui_tk_srgb_ensure_luts();
    int fg_l = (int)wui_tk_blend_lum16_raw(color);
    if (n == 4) {
        __m128i p = _mm_loadu_si128((const __m128i *)dst);
        uint32_t p0 = (uint32_t)_mm_cvtsi128_si32(p);
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(p, WUI_TK_V4(p0))) == 0xFFFF) {
            uint32_t res = wui_tk_blend_px_lum_raw(
                color, p0, fg_l, (int)wui_tk_blend_lum16_raw(p0), a);
            _mm_storeu_si128((__m128i *)dst, WUI_TK_V4(res));
            return;
        }
        struct wui_tk_avx2_blend b;
        wui_tk_avx2_blend_init(&b, color, fg_l);
        __m256i res = wui_tk_avx2_blend_lanes(
            &b, _mm256_zextsi128_si256(p), _mm256_zextsi128_si256(WUI_TK_V4(a)), 4);
        _mm_storeu_si128((__m128i *)dst, _mm256_castsi256_si128(res));
        return;
    }
    struct wui_tk_avx2_blend b;
    b.have_bg = false;
    bool ready = false;
    const __m256i av = WUI_TK_V8(a);
    uint32_t last_bg = 0u, last = 0u;
    bool have_last = false;
    for (int i = 0; i < n; i += 8) {
        int r = n - i < 8 ? n - i : 8;
        __m256i back = _mm256_xor_si256(wui_tk_avx2_tail_mask(r), WUI_TK_V8(-1));
        __m256i p = r == 8 ? _mm256_loadu_si256((const __m256i *)(dst + i))
                           : wui_tk_avx2_load_part(dst + i, r);
        uint32_t p0 = (uint32_t)_mm256_cvtsi256_si32(p);
        __m256i res;
        if (wui_tk_avx2_all(_mm256_or_si256(_mm256_cmpeq_epi32(p, WUI_TK_V8(p0)), back))) {
            if (!have_last || p0 != last_bg) {
                last_bg = p0;
                last = wui_tk_blend_px_lum_raw(
                    color, p0, fg_l, (int)wui_tk_blend_lum16_raw(p0), a);
                have_last = true;
            }
            res = WUI_TK_V8(last);
        } else {
            if (!ready) {
                wui_tk_avx2_blend_init(&b, color, fg_l);
                ready = true;
            }
            res = wui_tk_avx2_blend_lanes(&b, p, _mm256_andnot_si256(back, av), r);
        }
        if (r == 8) {
            _mm256_storeu_si256((__m256i *)(dst + i), res);
        } else {
            wui_tk_avx2_store_part(dst + i, res, r);
        }
    }
}

/* ---- AVX-512 ---- */

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __mmask16 wui_tk_avx512_mask(int r) {
    return (__mmask16)_bzhi_u32(0xFFFFu, (unsigned)r);
}

WUI_TK_TARGET_AVX512
static inline void wui_tk_fill_avx512(uint32_t *dst, int n, uint32_t color) {
    if (n < 16) {
        if (n >= 8) {
            __m256i v = WUI_TK_V8(color);
            _mm256_storeu_si256((__m256i *)dst, v);
            if (n > 8) {
                _mm256_storeu_si256((__m256i *)(dst + n - 8), v);
            }
        } else if (n >= 4) {
            __m128i v = WUI_TK_V4(color);
            _mm_storeu_si128((__m128i *)dst, v);
            if (n > 4) {
                _mm_storeu_si128((__m128i *)(dst + n - 4), v);
            }
        } else if (n >= 2) {
            uint64_t v = ((uint64_t)color << 32) | color;
            memcpy(dst, &v, 8);
            if (n > 2) {
                dst[2] = color;
            }
        } else if (n == 1) {
            dst[0] = color;
        }
        return;
    }
    __m512i v = WUI_TK_V16(color);
    int i = 0;
    for (; i + 64 <= n; i += 64) {
        _mm512_storeu_si512(dst + i, v);
        _mm512_storeu_si512(dst + i + 16, v);
        _mm512_storeu_si512(dst + i + 32, v);
        _mm512_storeu_si512(dst + i + 48, v);
    }
    for (; i + 16 <= n; i += 16) {
        _mm512_storeu_si512(dst + i, v);
    }
    if (i < n) {
        _mm512_storeu_si512(dst + n - 16, v);
    }
}

WUI_TK_TARGET_AVX512
static inline void wui_tk_blit_tile_avx512(uint32_t *dst, size_t dst_stride_px,
                                           const uint32_t *tile, int cw, int ch) {
    if (cw <= 0 || ch <= 0) {
        return;
    }
    if (cw <= 8) {
        __mmask8 m = (__mmask8)_bzhi_u32(0xFFu, (unsigned)cw);
        for (int y = 0; y < ch; y++) {
            _mm256_mask_storeu_epi32(dst + (size_t)y * dst_stride_px, m,
                _mm256_maskz_loadu_epi32(m, tile + (size_t)y * (size_t)cw));
        }
        return;
    }
    if (cw <= 16) {
        __mmask16 m = wui_tk_avx512_mask(cw);
        for (int y = 0; y < ch; y++) {
            _mm512_mask_storeu_epi32(dst + (size_t)y * dst_stride_px, m,
                _mm512_maskz_loadu_epi32(m, tile + (size_t)y * (size_t)cw));
        }
        return;
    }
    __mmask16 m = wui_tk_avx512_mask(cw & 15);
    for (int y = 0; y < ch; y++) {
        const uint32_t *s = tile + (size_t)y * (size_t)cw;
        uint32_t *d = dst + (size_t)y * dst_stride_px;
        int x = 0;
        for (; x + 16 <= cw; x += 16) {
            _mm512_storeu_si512(d + x, _mm512_loadu_si512(s + x));
        }
        if (x < cw) {
            _mm512_mask_storeu_epi32(d + x, m, _mm512_maskz_loadu_epi32(m, s + x));
        }
    }
}

WUI_TK_TARGET_AVX512
static inline void wui_tk_compose_alpha_lut_avx512(uint32_t *dst, const uint8_t *cov, int n,
                                                   const uint32_t *lut256) {
    wui_tk_lut_rows(dst, cov, n, lut256);
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_rgb16(const uint8_t *p, __mmask64 m) {
    __m512i raw = _mm512_maskz_loadu_epi8(m, p);
    const __m512i perm = _mm512_setr_epi32(0, 1, 2, 0, 3, 4, 5, 0, 6, 7, 8, 0, 9, 10, 11, 0);
    const __m512i shuf = _mm512_broadcast_i32x4(_mm_setr_epi8(
        0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1));
    return _mm512_shuffle_epi8(_mm512_permutexvar_epi32(perm, raw), shuf);
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __mmask64 wui_tk_avx512_rgb_mask(int r) {
    return (__mmask64)_bzhi_u64(~0ull, (unsigned)r * 3u);
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_div255_wide(__m512i t) {
    __m512i h = _mm512_srli_epi32(t, 8);
    __m512i z = _mm512_add_epi32(_mm512_add_epi32(h, _mm512_and_si512(t, WUI_TK_V16(255))),
                                 WUI_TK_V16(1));
    return _mm512_add_epi32(h, _mm512_srli_epi32(_mm512_add_epi32(z, _mm512_slli_epi32(z, 8)), 16));
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_div255_narrow(__m512i x) {
    return _mm512_srli_epi32(
        _mm512_add_epi32(_mm512_add_epi32(x, WUI_TK_V16(1)), _mm512_srli_epi32(x, 8)), 8);
}

WUI_TK_TARGET_AVX512
static inline void wui_tk_compose_subpx_lut_avx512(uint32_t *dst, const uint8_t *cov, int n,
                                                   const struct wui_tk_subpx_lut *lut, uint32_t bg) {
    if (n <= 0) {
        return;
    }
    if (n <= 3) {
        wui_tk_compose_subpx_lut_scalar(dst, cov, n, lut, bg);
        return;
    }
    const unsigned bg_a = bg >> 24;
    const bool opaque = bg_a == 255u;
    const __m512i vbg = WUI_TK_V16(bg);
    const __m512i c255 = WUI_TK_V16(255);
    const __m512i zero = _mm512_setzero_si512();
    const __m512i alpha_ff = WUI_TK_V16(0xFF000000u);
    const __m512i bg_av = WUI_TK_V16(bg_a);
    const int *lr_base = (const int *)(const void *)lut->r;
    const int *lg_base = (const int *)(const void *)lut->g;
    const int *lb_base = (const int *)(const void *)lut->b;
    for (int i = 0; i < n; i += 16) {
        int r = n - i < 16 ? n - i : 16;
        __mmask16 act = wui_tk_avx512_mask(r);
        __m512i v = wui_tk_avx512_rgb16(cov + 3 * i, wui_tk_avx512_rgb_mask(r));
        __mmask16 live = _mm512_test_epi32_mask(v, v);
        if (!live) {
            _mm512_mask_storeu_epi32(dst + i, act, vbg);
            continue;
        }
        __m512i sr = _mm512_and_si512(v, c255);
        __m512i sg = _mm512_and_si512(_mm512_srli_epi32(v, 8), c255);
        __m512i sb = _mm512_srli_epi32(v, 16);
        __m512i lr, lg, lb;
        if (r <= 8) {
            __mmask8 live8 = (__mmask8)live;
            __m256i z8 = _mm256_setzero_si256();
            lr = _mm512_zextsi256_si512(
                _mm256_mmask_i32gather_epi32(z8, live8, _mm512_castsi512_si256(sr), lr_base, 4));
            lg = _mm512_zextsi256_si512(
                _mm256_mmask_i32gather_epi32(z8, live8, _mm512_castsi512_si256(sg), lg_base, 4));
            lb = _mm512_zextsi256_si512(
                _mm256_mmask_i32gather_epi32(z8, live8, _mm512_castsi512_si256(sb), lb_base, 4));
        } else {
            lr = _mm512_mask_i32gather_epi32(zero, live, sr, lr_base, 4);
            lg = _mm512_mask_i32gather_epi32(zero, live, sg, lg_base, 4);
            lb = _mm512_mask_i32gather_epi32(zero, live, sb, lb_base, 4);
        }
        __m512i rgb = _mm512_or_si512(_mm512_or_si512(lr, lg), lb);
        __m512i px;
        if (opaque) {
            px = _mm512_or_si512(alpha_ff, rgb);
        } else {
            __m512i max_a = _mm512_max_epi32(sr, _mm512_max_epi32(sg, sb));
            __m512i oa = _mm512_add_epi32(max_a, wui_tk_avx512_div255_narrow(_mm512_add_epi32(
                _mm512_madd_epi16(bg_av, _mm512_sub_epi32(c255, max_a)), WUI_TK_V16(127))));
            px = _mm512_or_si512(_mm512_slli_epi32(oa, 24), rgb);
        }
        _mm512_mask_storeu_epi32(dst + i, act, _mm512_mask_mov_epi32(vbg, live, px));
    }
}

struct wui_tk_avx512_lin {
    __m512i t[8];
};

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE void wui_tk_avx512_lin_load(struct wui_tk_avx512_lin *l) {
    for (int k = 0; k < 8; k++) {
        l->t[k] = _mm512_loadu_si512(wui_tk_srgb_to_linear + 32 * k);
    }
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_lin16(
    const struct wui_tk_avx512_lin *l, __m512i x) {
    __m512i q0 = _mm512_permutex2var_epi16(l->t[0], x, l->t[1]);
    __m512i q1 = _mm512_permutex2var_epi16(l->t[2], x, l->t[3]);
    __m512i q2 = _mm512_permutex2var_epi16(l->t[4], x, l->t[5]);
    __m512i q3 = _mm512_permutex2var_epi16(l->t[6], x, l->t[7]);
    __mmask32 b6 = _mm512_test_epi16_mask(x, _mm512_set1_epi16(64));
    __mmask32 b7 = _mm512_test_epi16_mask(x, _mm512_set1_epi16(128));
    return _mm512_mask_blend_epi16(
        b7, _mm512_mask_blend_epi16(b6, q0, q1), _mm512_mask_blend_epi16(b6, q2, q3));
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_lin(
    const struct wui_tk_avx512_lin *l, __m512i x) {
    return _mm512_and_si512(wui_tk_avx512_lin16(l, x), WUI_TK_V16(0xFFFF));
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_lin_pair_gather(__m512i idx, int w) {
    const int *base = (const int *)(const void *)wui_tk_srgb_to_linear;
    if (w <= 4) {
        return _mm512_zextsi128_si512(
            _mm_i32gather_epi32(base, _mm512_castsi512_si128(idx), 2));
    }
    if (w <= 8) {
        return _mm512_zextsi256_si512(
            _mm256_i32gather_epi32(base, _mm512_castsi512_si256(idx), 2));
    }
    return _mm512_i32gather_epi32(idx, base, 2);
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_enc(__m512i idx, int w) {
    const int *base = (const int *)(const void *)wui_tk_srgb_from_linear;
    if (w <= 4) {
        return _mm512_zextsi128_si512(_mm_and_si128(
            _mm_i32gather_epi32(base, _mm512_castsi512_si128(idx), 1), WUI_TK_V4(255)));
    }
    if (w <= 8) {
        return _mm512_zextsi256_si512(_mm256_and_si256(
            _mm256_i32gather_epi32(base, _mm512_castsi512_si256(idx), 1), WUI_TK_V8(255)));
    }
    return _mm512_and_si512(_mm512_i32gather_epi32(idx, base, 1), WUI_TK_V16(255));
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_lum16(
    __m512i lr, __m512i lg, __m512i lb) {
    __m512i n = _mm512_add_epi32(
        _mm512_add_epi32(_mm512_mullo_epi32(lr, WUI_TK_V16(2126)),
                         _mm512_mullo_epi32(lg, WUI_TK_V16(7152))),
        _mm512_add_epi32(_mm512_mullo_epi32(lb, WUI_TK_V16(722)), WUI_TK_V16(5000)));
    const __m512i m = _mm512_set1_epi64(3518437209LL);
    __m512i even = _mm512_srli_epi64(_mm512_mul_epu32(n, m), 45);
    __m512i odd = _mm512_srli_epi64(_mm512_mul_epu32(_mm512_srli_epi64(n, 32), m), 13);
    return _mm512_mask_blend_epi32((__mmask16)0xAAAAu, even, odd);
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_channel(
    __m512i lfg, __m512i lbg, __m512i a, __m512i ia, int w) {
    __m512i t = _mm512_add_epi32(
        _mm512_add_epi32(_mm512_mullo_epi32(lfg, a), _mm512_mullo_epi32(lbg, ia)),
        WUI_TK_V16(127));
    return wui_tk_avx512_enc(wui_tk_avx512_div255_wide(t), w);
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_coverage(
    const struct wui_tk_avx512_lin *l, __m512i fg_s, __m512i lfg_s,
    __m512i bg_s, __m512i lbg_s, __m512i a, int w) {
    __m512i ia = _mm512_sub_epi32(WUI_TK_V16(255), a);
    __m512i mix = _mm512_madd_epi16(
        _mm512_or_si512(fg_s, _mm512_slli_epi32(bg_s, 16)),
        _mm512_or_si512(a, _mm512_slli_epi32(ia, 16)));
    __m512i i = wui_tk_avx512_div255_narrow(mix);
    __m512i f = _mm512_sub_epi32(mix, _mm512_sub_epi32(_mm512_slli_epi32(i, 8), i));
    __m512i lohi = l
        ? wui_tk_avx512_lin16(
            l, _mm512_or_si512(i, _mm512_slli_epi32(_mm512_add_epi32(i, WUI_TK_V16(1)), 16)))
        : wui_tk_avx512_lin_pair_gather(i, w);
    __m512i lo = _mm512_and_si512(lohi, WUI_TK_V16(0xFFFF));
    __m512i hi = _mm512_srli_epi32(lohi, 16);
    __m512i blend_l = _mm512_add_epi32(
        lo, wui_tk_avx512_div255_wide(_mm512_mullo_epi32(_mm512_sub_epi32(hi, lo), f)));
    __m512i diff = _mm512_sub_epi32(lfg_s, lbg_s);
    __m512i e = _mm512_sub_epi32(blend_l, lbg_s);
    __m512i half = _mm512_srai_epi32(_mm512_add_epi32(diff, _mm512_srli_epi32(diff, 31)), 1);
    __m512i num = _mm512_add_epi32(_mm512_sub_epi32(_mm512_slli_epi32(e, 8), e), half);
    __mmask16 flat = _mm512_cmpeq_epi32_mask(diff, _mm512_setzero_si512());
    __m512i den = _mm512_mask_mov_epi32(diff, flat, WUI_TK_V16(1));
    __m256i q0 = _mm512_cvttpd_epi32(_mm512_div_pd(
        _mm512_cvtepi32_pd(_mm512_castsi512_si256(num)),
        _mm512_cvtepi32_pd(_mm512_castsi512_si256(den))));
    __m512i c;
    if (w <= 8) {
        c = _mm512_zextsi256_si512(q0);
    } else {
        __m256i q1 = _mm512_cvttpd_epi32(_mm512_div_pd(
            _mm512_cvtepi32_pd(_mm512_extracti64x4_epi64(num, 1)),
            _mm512_cvtepi32_pd(_mm512_extracti64x4_epi64(den, 1))));
        c = _mm512_inserti64x4(_mm512_castsi256_si512(q0), q1, 1);
    }
    c = _mm512_min_epi32(_mm512_max_epi32(c, _mm512_setzero_si512()), WUI_TK_V16(255));
    return _mm512_mask_mov_epi32(c, flat, a);
}

struct wui_tk_avx512_blend {
    __m512i fg, lfg_r, lfg_g, lfg_b, fg_l, fg_s, lfg_s;
    __m512i lr, lg, lb, bg_s, lbg_s;
    uint32_t bg;
    int fg_lum;
    bool have_bg, bg_far;
};

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE void wui_tk_avx512_blend_init(
    struct wui_tk_avx512_blend *b, uint32_t fg, int fg_l) {
    int fg_s = wui_tk_srgb_from_linear[fg_l];
    b->fg = WUI_TK_V16(fg);
    b->lfg_r = WUI_TK_V16(wui_tk_srgb_to_linear[(fg >> 16) & 255u]);
    b->lfg_g = WUI_TK_V16(wui_tk_srgb_to_linear[(fg >> 8) & 255u]);
    b->lfg_b = WUI_TK_V16(wui_tk_srgb_to_linear[fg & 255u]);
    b->fg_l = WUI_TK_V16(fg_l);
    b->fg_s = WUI_TK_V16(fg_s);
    b->lfg_s = WUI_TK_V16(wui_tk_srgb_to_linear[fg_s]);
    b->fg_lum = fg_l;
    b->have_bg = false;
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE void wui_tk_avx512_blend_set_bg(
    struct wui_tk_avx512_blend *b, uint32_t bg) {
    int bg_l = (int)wui_tk_blend_lum16_raw(bg);
    int bg_s = wui_tk_srgb_from_linear[bg_l];
    int diff = b->fg_lum - bg_l;
    b->lr = WUI_TK_V16(wui_tk_srgb_to_linear[(bg >> 16) & 255u]);
    b->lg = WUI_TK_V16(wui_tk_srgb_to_linear[(bg >> 8) & 255u]);
    b->lb = WUI_TK_V16(wui_tk_srgb_to_linear[bg & 255u]);
    b->bg_s = WUI_TK_V16(bg_s);
    b->lbg_s = WUI_TK_V16(wui_tk_srgb_to_linear[bg_s]);
    b->bg = bg;
    b->bg_far = diff <= -66 || diff >= 66;
    b->have_bg = true;
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_blend_lanes(
    struct wui_tk_avx512_blend *b, const struct wui_tk_avx512_lin *lin,
    __m512i p, __m512i a, int w) {
    const __m512i c255 = WUI_TK_V16(255);
    const __m512i zero = _mm512_setzero_si512();
    __mmask16 front = wui_tk_avx512_mask(w);
    bool uniform = b->have_bg && !_mm512_mask_cmpneq_epi32_mask(front, p, WUI_TK_V16(b->bg));
    if (!uniform) {
        uint32_t p0 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(p));
        if (!_mm512_mask_cmpneq_epi32_mask(front, p, WUI_TK_V16(p0))) {
            wui_tk_avx512_blend_set_bg(b, p0);
            uniform = true;
        }
    }
    __mmask16 mid = (__mmask16)(front & _mm512_test_epi32_mask(a, a) &
                                ~_mm512_cmpeq_epi32_mask(a, c255));
    __m512i lr, lg, lb, bg_s = zero, lbg_s = zero;
    __mmask16 need;
    if (uniform) {
        lr = b->lr;
        lg = b->lg;
        lb = b->lb;
        bg_s = b->bg_s;
        lbg_s = b->lbg_s;
        need = b->bg_far ? mid : 0;
    } else {
        if (lin) {
            __m512i rg = wui_tk_avx512_lin16(lin, _mm512_or_si512(
                _mm512_and_si512(_mm512_srli_epi32(p, 16), c255),
                _mm512_and_si512(_mm512_slli_epi32(p, 8), WUI_TK_V16(0xFF0000))));
            lr = _mm512_and_si512(rg, WUI_TK_V16(0xFFFF));
            lg = _mm512_srli_epi32(rg, 16);
            lb = wui_tk_avx512_lin(lin, _mm512_and_si512(p, c255));
        } else {
            const __m512i lo16 = WUI_TK_V16(0xFFFF);
            __m512i br = _mm512_and_si512(_mm512_srli_epi32(p, 16), c255);
            __m512i bgg = _mm512_and_si512(_mm512_srli_epi32(p, 8), c255);
            __m512i bb = _mm512_and_si512(p, c255);
            lr = _mm512_and_si512(wui_tk_avx512_lin_pair_gather(br, w), lo16);
            lg = _mm512_and_si512(wui_tk_avx512_lin_pair_gather(bgg, w), lo16);
            lb = _mm512_and_si512(wui_tk_avx512_lin_pair_gather(bb, w), lo16);
        }
        __m512i bg_l = wui_tk_avx512_lum16(lr, lg, lb);
        need = (__mmask16)(mid & _mm512_cmpgt_epi32_mask(
            _mm512_abs_epi32(_mm512_sub_epi32(b->fg_l, bg_l)), WUI_TK_V16(65)));
        if (need) {
            bg_s = wui_tk_avx512_enc(bg_l, w);
            lbg_s = lin
                ? wui_tk_avx512_lin(lin, bg_s)
                : _mm512_and_si512(wui_tk_avx512_lin_pair_gather(bg_s, w), WUI_TK_V16(0xFFFF));
        }
    }
    if (need) {
        a = _mm512_mask_mov_epi32(a, need, wui_tk_avx512_coverage(
            lin, b->fg_s, b->lfg_s, bg_s, lbg_s, a, w));
    }
    __mmask16 m0 = _mm512_testn_epi32_mask(a, a);
    __mmask16 m255 = _mm512_cmpeq_epi32_mask(a, c255);
    __m512i ia = _mm512_sub_epi32(c255, a);
    __m512i r = wui_tk_avx512_channel(b->lfg_r, lr, a, ia, w);
    __m512i g = wui_tk_avx512_channel(b->lfg_g, lg, a, ia, w);
    __m512i bl = wui_tk_avx512_channel(b->lfg_b, lb, a, ia, w);
    __m512i bg_a = _mm512_srli_epi32(p, 24);
    __m512i oa = _mm512_add_epi32(a, wui_tk_avx512_div255_narrow(
        _mm512_add_epi32(_mm512_madd_epi16(bg_a, ia), WUI_TK_V16(127))));
    __m512i res = _mm512_or_si512(
        _mm512_or_si512(_mm512_slli_epi32(oa, 24), _mm512_slli_epi32(r, 16)),
        _mm512_or_si512(_mm512_slli_epi32(g, 8), bl));
    res = _mm512_mask_mov_epi32(res, m0, p);
    return _mm512_mask_mov_epi32(res, m255, b->fg);
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_subpx_channel(
    const struct wui_tk_avx512_lin *l, __m512i fgc, __m512i lfg,
    __m512i bgc, __m512i lbg, __m512i cov, int w,
    bool uniform, bool known_far, bool same_ch) {
    if ((uniform && same_ch) || !_mm512_test_epi32_mask(cov, cov)) {
        return bgc;
    }
    const __m512i c255 = WUI_TK_V16(255);
    __mmask16 mid = (__mmask16)(_mm512_test_epi32_mask(cov, cov) &
                                ~_mm512_cmpeq_epi32_mask(cov, c255));
    __mmask16 need;
    if (uniform) {
        need = known_far ? mid : 0;
    } else {
        need = (__mmask16)(mid & _mm512_cmpgt_epi32_mask(
            _mm512_abs_epi32(_mm512_sub_epi32(lfg, lbg)), WUI_TK_V16(65)));
    }
    __m512i a = cov;
    if (need) {
        a = _mm512_mask_mov_epi32(cov, need, wui_tk_avx512_coverage(l, fgc, lfg, bgc, lbg, cov, w));
    }
    return wui_tk_avx512_channel(lfg, lbg, a, _mm512_sub_epi32(c255, a), w);
}

struct wui_tk_avx512_subpx_ink {
    __m512i fg_r, fg_g, fg_b, lfg_r, lfg_g, lfg_b;
    __m512i br, bgg, bb, lbr, lbg, lbb;
    uint32_t bg;
    unsigned fr, fgg, fb;
    int lfr, lfgg, lfb;
    bool have_bg, opaque_bg;
    bool far_r, far_g, far_b;
    bool same_r, same_g, same_b;
};

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE void wui_tk_avx512_subpx_set_bg(
    struct wui_tk_avx512_subpx_ink *k, uint32_t bg) {
    unsigned br = (bg >> 16) & 255u;
    unsigned bgg = (bg >> 8) & 255u;
    unsigned bb = bg & 255u;
    int lbr = wui_tk_srgb_to_linear[br];
    int lbg = wui_tk_srgb_to_linear[bgg];
    int lbb = wui_tk_srgb_to_linear[bb];
    int dr = k->lfr - lbr;
    int dg = k->lfgg - lbg;
    int db = k->lfb - lbb;
    k->bg = bg;
    k->br = WUI_TK_V16(br);
    k->bgg = WUI_TK_V16(bgg);
    k->bb = WUI_TK_V16(bb);
    k->lbr = WUI_TK_V16(lbr);
    k->lbg = WUI_TK_V16(lbg);
    k->lbb = WUI_TK_V16(lbb);
    k->opaque_bg = (bg >> 24) == 255u;
    k->far_r = dr <= -66 || dr >= 66;
    k->far_g = dg <= -66 || dg >= 66;
    k->far_b = db <= -66 || db >= 66;
    k->same_r = br == k->fr;
    k->same_g = bgg == k->fgg;
    k->same_b = bb == k->fb;
    k->have_bg = true;
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_subpx_lanes(
    struct wui_tk_avx512_subpx_ink *k, const struct wui_tk_avx512_lin *lin,
    __m512i p, __m512i v, int w) {
    const __m512i c255 = WUI_TK_V16(255);
    __mmask16 front = wui_tk_avx512_mask(w);
    bool uniform = k->have_bg && !_mm512_mask_cmpneq_epi32_mask(front, p, WUI_TK_V16(k->bg));
    if (!uniform) {
        uint32_t p0 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(p));
        if (!_mm512_mask_cmpneq_epi32_mask(front, p, WUI_TK_V16(p0))) {
            wui_tk_avx512_subpx_set_bg(k, p0);
            uniform = true;
        }
    }
    __m512i cr = _mm512_and_si512(v, c255);
    __m512i cg = _mm512_and_si512(_mm512_srli_epi32(v, 8), c255);
    __m512i cb = _mm512_srli_epi32(v, 16);
    __m512i br, bgg, bb, lbr, lbg, lbb;
    bool far_r = false, far_g = false, far_b = false;
    bool same_r = false, same_g = false, same_b = false;
    bool opaque_bg = false;
    if (uniform) {
        br = k->br;
        bgg = k->bgg;
        bb = k->bb;
        lbr = k->lbr;
        lbg = k->lbg;
        lbb = k->lbb;
        far_r = k->far_r;
        far_g = k->far_g;
        far_b = k->far_b;
        same_r = k->same_r;
        same_g = k->same_g;
        same_b = k->same_b;
        opaque_bg = k->opaque_bg;
    } else {
        br = _mm512_and_si512(_mm512_srli_epi32(p, 16), c255);
        bgg = _mm512_and_si512(_mm512_srli_epi32(p, 8), c255);
        bb = _mm512_and_si512(p, c255);
        if (lin) {
            __m512i lrg = wui_tk_avx512_lin16(lin, _mm512_or_si512(br, _mm512_slli_epi32(bgg, 16)));
            lbr = _mm512_and_si512(lrg, WUI_TK_V16(0xFFFF));
            lbg = _mm512_srli_epi32(lrg, 16);
            lbb = wui_tk_avx512_lin(lin, bb);
        } else {
            const __m512i lo16 = WUI_TK_V16(0xFFFF);
            lbr = _mm512_and_si512(wui_tk_avx512_lin_pair_gather(br, w), lo16);
            lbg = _mm512_and_si512(wui_tk_avx512_lin_pair_gather(bgg, w), lo16);
            lbb = _mm512_and_si512(wui_tk_avx512_lin_pair_gather(bb, w), lo16);
        }
    }
    __m512i r = wui_tk_avx512_subpx_channel(
        lin, k->fg_r, k->lfg_r, br, lbr, cr, w, uniform, far_r, same_r);
    __m512i g = wui_tk_avx512_subpx_channel(
        lin, k->fg_g, k->lfg_g, bgg, lbg, cg, w, uniform, far_g, same_g);
    __m512i b = wui_tk_avx512_subpx_channel(
        lin, k->fg_b, k->lfg_b, bb, lbb, cb, w, uniform, far_b, same_b);
    __m512i oa_sh;
    if (opaque_bg) {
        oa_sh = WUI_TK_V16(0xFF000000u);
    } else {
        __m512i bg_a = _mm512_srli_epi32(p, 24);
        if (!_mm512_mask_cmpneq_epi32_mask(front, bg_a, c255)) {
            oa_sh = WUI_TK_V16(0xFF000000u);
        } else {
            __m512i max_a = _mm512_max_epi32(cr, _mm512_max_epi32(cg, cb));
            __m512i oa = _mm512_add_epi32(max_a, wui_tk_avx512_div255_narrow(_mm512_add_epi32(
                _mm512_madd_epi16(bg_a, _mm512_sub_epi32(c255, max_a)), WUI_TK_V16(127))));
            oa_sh = _mm512_slli_epi32(oa, 24);
        }
    }
    return _mm512_or_si512(
        _mm512_or_si512(oa_sh, _mm512_slli_epi32(r, 16)),
        _mm512_or_si512(_mm512_slli_epi32(g, 8), b));
}

WUI_TK_TARGET_AVX512
static inline WUI_TK_ALWAYS_INLINE __m512i wui_tk_avx512_premul_lanes(
    const struct wui_tk_avx512_lin *l, __m512i p, __m512i bgp, bool faint, int w) {
    const __m512i c255 = WUI_TK_V16(255);
    __m512i a = _mm512_srli_epi32(p, 24);
    __m512i cov = faint ? _mm512_srli_epi32(_mm512_add_epi32(a, WUI_TK_V16(1)), 1) : a;
    __m512i ia = _mm512_sub_epi32(c255, cov);
    __m512 af = _mm512_cvtepi32_ps(_mm512_max_epi32(a, WUI_TK_V16(1)));
    __m512i half = _mm512_srli_epi32(a, 1);
    __m512i q[3];
    for (int k = 0; k < 3; k++) {
        __m512i c = _mm512_and_si512(_mm512_srlv_epi32(p, WUI_TK_V16(16 - 8 * k)), c255);
        __m512i x = _mm512_add_epi32(_mm512_sub_epi32(_mm512_slli_epi32(c, 8), c), half);
        q[k] = _mm512_min_epi32(_mm512_cvttps_epi32(_mm512_div_ps(_mm512_cvtepi32_ps(x), af)),
                                c255);
    }
    __m512i br = _mm512_and_si512(_mm512_srli_epi32(bgp, 16), c255);
    __m512i bgg = _mm512_and_si512(_mm512_srli_epi32(bgp, 8), c255);
    __m512i bb = _mm512_and_si512(bgp, c255);
    __m512i lq = wui_tk_avx512_lin16(l, _mm512_or_si512(q[0], _mm512_slli_epi32(q[1], 16)));
    __m512i lx = wui_tk_avx512_lin16(l, _mm512_or_si512(q[2], _mm512_slli_epi32(br, 16)));
    __m512i lgb = wui_tk_avx512_lin16(l, _mm512_or_si512(bgg, _mm512_slli_epi32(bb, 16)));
    const __m512i lo16 = WUI_TK_V16(0xFFFF);
    __m512i r = wui_tk_avx512_channel(_mm512_and_si512(lq, lo16), _mm512_srli_epi32(lx, 16),
                                      cov, ia, w);
    __m512i g = wui_tk_avx512_channel(_mm512_srli_epi32(lq, 16), _mm512_and_si512(lgb, lo16),
                                      cov, ia, w);
    __m512i b = wui_tk_avx512_channel(_mm512_and_si512(lx, lo16), _mm512_srli_epi32(lgb, 16),
                                      cov, ia, w);
    return _mm512_or_si512(
        _mm512_or_si512(WUI_TK_V16(0xFF000000u), _mm512_slli_epi32(r, 16)),
        _mm512_or_si512(_mm512_slli_epi32(g, 8), b));
}

WUI_TK_TARGET_AVX512
static inline void wui_tk_compose_color_avx512(uint32_t *dst, const uint32_t *premul, int n,
                                               bool faint) {
    if (n <= 0) {
        return;
    }
    wui_tk_srgb_ensure_luts();
    struct wui_tk_avx512_lin l;
    wui_tk_avx512_lin_load(&l);
    const __m512i alpha = WUI_TK_V16(0xFF000000u);
    for (int i = 0; i < n; i += 16) {
        __mmask16 act = wui_tk_avx512_mask(n - i < 16 ? n - i : 16);
        __m512i p = _mm512_maskz_loadu_epi32(act, premul + i);
        __mmask16 live = _mm512_test_epi32_mask(p, alpha);
        if (!live) {
            continue;
        }
        __m512i bgp = _mm512_maskz_loadu_epi32(act, dst + i);
        int w = __builtin_popcount(live);
        __m512i rc = wui_tk_avx512_premul_lanes(&l, _mm512_maskz_compress_epi32(live, p),
                                                _mm512_maskz_compress_epi32(live, bgp), faint, w);
        _mm512_mask_storeu_epi32(dst + i, act, _mm512_mask_expand_epi32(bgp, live, rc));
    }
}

WUI_TK_TARGET_AVX512
static inline void wui_tk_blend_any_avx512(uint32_t *dst, const uint8_t *cov, int n, uint32_t fg) {
    if (n <= 0) {
        return;
    }
    if (n <= 8) {
        wui_tk_blend_any_scalar(dst, cov, n, fg);
        return;
    }
    wui_tk_srgb_ensure_luts();
    int fg_l = (int)wui_tk_blend_lum16_raw(fg);
    struct wui_tk_bg_lum lum = {0};
    const __m512i c255 = WUI_TK_V16(255);
    const __m512i fgv = WUI_TK_V16(fg);
    if (n <= 16) {
        __mmask16 act = wui_tk_avx512_mask(n);
        __m128i c = _mm_maskz_loadu_epi8(act, cov);
        if (_mm_testz_si128(c, c)) {
            return;
        }
        __m512i a = _mm512_cvtepu8_epi32(c);
        __mmask16 full = _mm512_cmpeq_epi32_mask(a, c255);
        unsigned mid = (unsigned)(_mm512_test_epi32_mask(a, a) & ~full);
        int w = __builtin_popcount(mid);
        if (w <= WUI_TK_SCALAR_LANES) {
            for (; mid; mid &= mid - 1u) {
                int j = __builtin_ctz(mid);
                dst[j] = wui_tk_blend_px_cached(fg, fg_l, dst[j], cov[j], &lum);
            }
            if (full) {
                _mm512_mask_storeu_epi32(dst, full, fgv);
            }
            return;
        }
        struct wui_tk_avx512_blend b;
        wui_tk_avx512_blend_init(&b, fg, fg_l);
        __m512i p = _mm512_maskz_loadu_epi32(act, dst);
        __m512i rc = wui_tk_avx512_blend_lanes(
            &b, NULL, _mm512_maskz_compress_epi32((__mmask16)mid, p),
            _mm512_maskz_compress_epi32((__mmask16)mid, a), w);
        __m512i res = _mm512_mask_expand_epi32(
            _mm512_mask_mov_epi32(p, full, fgv), (__mmask16)mid, rc);
        _mm512_mask_storeu_epi32(dst, act, res);
        return;
    }
    struct wui_tk_avx512_blend b;
    struct wui_tk_avx512_lin lin;
    b.have_bg = false;
    bool ready = false;
    for (int i = 0; i < n; i += 16) {
        __mmask16 act = wui_tk_avx512_mask(n - i < 16 ? n - i : 16);
        __m128i c = _mm_maskz_loadu_epi8(act, cov + i);
        if (_mm_testz_si128(c, c)) {
            continue;
        }
        __m512i a = _mm512_cvtepu8_epi32(c);
        __mmask16 full = _mm512_cmpeq_epi32_mask(a, c255);
        unsigned mid = (unsigned)(_mm512_test_epi32_mask(a, a) & ~full);
        int w = __builtin_popcount(mid);
        if (w <= WUI_TK_SCALAR_LANES) {
            for (; mid; mid &= mid - 1u) {
                int j = i + __builtin_ctz(mid);
                dst[j] = wui_tk_blend_px_cached(fg, fg_l, dst[j], cov[j], &lum);
            }
            if (full) {
                _mm512_mask_storeu_epi32(dst + i, full, fgv);
            }
            continue;
        }
        if (!ready) {
            wui_tk_avx512_lin_load(&lin);
            wui_tk_avx512_blend_init(&b, fg, fg_l);
            ready = true;
        }
        __m512i p = _mm512_maskz_loadu_epi32(act, dst + i);
        __m512i rc = wui_tk_avx512_blend_lanes(
            &b, &lin, _mm512_maskz_compress_epi32((__mmask16)mid, p),
            _mm512_maskz_compress_epi32((__mmask16)mid, a), w);
        __m512i res = _mm512_mask_expand_epi32(
            _mm512_mask_mov_epi32(p, full, fgv), (__mmask16)mid, rc);
        _mm512_mask_storeu_epi32(dst + i, act, res);
    }
}

WUI_TK_TARGET_AVX512
static inline void wui_tk_blend_any_subpx_avx512(uint32_t *dst, const uint8_t *cov, int n, uint32_t fg) {
    if (n <= 0) {
        return;
    }
    if (n <= 3) {
        wui_tk_blend_any_subpx_scalar(dst, cov, n, fg);
        return;
    }
    wui_tk_srgb_ensure_luts();
    unsigned fr = (fg >> 16) & 255u, fgg = (fg >> 8) & 255u, fb = fg & 255u;
    struct wui_tk_avx512_subpx_ink k;
    k.fr = fr;
    k.fgg = fgg;
    k.fb = fb;
    k.lfr = wui_tk_srgb_to_linear[fr];
    k.lfgg = wui_tk_srgb_to_linear[fgg];
    k.lfb = wui_tk_srgb_to_linear[fb];
    k.fg_r = WUI_TK_V16(fr);
    k.fg_g = WUI_TK_V16(fgg);
    k.fg_b = WUI_TK_V16(fb);
    k.lfg_r = WUI_TK_V16(k.lfr);
    k.lfg_g = WUI_TK_V16(k.lfgg);
    k.lfg_b = WUI_TK_V16(k.lfb);
    k.have_bg = false;
    if (n <= 16) {
        __mmask16 act = wui_tk_avx512_mask(n);
        __m512i v = wui_tk_avx512_rgb16(cov, wui_tk_avx512_rgb_mask(n));
        __mmask16 live = _mm512_test_epi32_mask(v, v);
        if (!live) {
            return;
        }
        __m512i p = _mm512_maskz_loadu_epi32(act, dst);
        int w = __builtin_popcount(live);
        __m512i rc = wui_tk_avx512_subpx_lanes(&k, NULL, _mm512_maskz_compress_epi32(live, p),
                                               _mm512_maskz_compress_epi32(live, v), w);
        _mm512_mask_storeu_epi32(dst, act, _mm512_mask_expand_epi32(p, live, rc));
        return;
    }
    struct wui_tk_avx512_lin lin;
    wui_tk_avx512_lin_load(&lin);
    const __m512i zero = _mm512_setzero_si512();
    k.br = k.bgg = k.bb = k.lbr = k.lbg = k.lbb = zero;
    k.bg = 0u;
    k.opaque_bg = false;
    k.far_r = k.far_g = k.far_b = false;
    k.same_r = k.same_g = k.same_b = false;
    for (int i = 0; i < n; i += 16) {
        int r = n - i < 16 ? n - i : 16;
        __mmask16 act = wui_tk_avx512_mask(r);
        __m512i v = wui_tk_avx512_rgb16(cov + 3 * i, wui_tk_avx512_rgb_mask(r));
        __mmask16 live = _mm512_test_epi32_mask(v, v);
        if (!live) {
            continue;
        }
        __m512i p = _mm512_maskz_loadu_epi32(act, dst + i);
        int w = __builtin_popcount(live);
        __m512i rc = wui_tk_avx512_subpx_lanes(&k, &lin, _mm512_maskz_compress_epi32(live, p),
                                               _mm512_maskz_compress_epi32(live, v), w);
        _mm512_mask_storeu_epi32(dst + i, act, _mm512_mask_expand_epi32(p, live, rc));
    }
}

WUI_TK_TARGET_AVX512
static inline void wui_tk_blend_rect_avx512(uint32_t *dst, int n, uint32_t color, uint8_t a) {
    if (n <= 8) {
        wui_tk_blend_rect_avx2(dst, n, color, a);
        return;
    }
    if (!a) {
        return;
    }
    if (a == 255u) {
        wui_tk_fill_avx512(dst, n, color);
        return;
    }
    wui_tk_srgb_ensure_luts();
    int fg_l = (int)wui_tk_blend_lum16_raw(color);
    struct wui_tk_avx512_blend b;
    struct wui_tk_avx512_lin lin;
    const struct wui_tk_avx512_lin *lin_ptr = NULL;
    b.have_bg = false;
    bool ready = false;
    uint32_t last_bg = 0, last = 0;
    bool have_last = false;
    for (int i = 0; i < n; i += 16) {
        int r = n - i < 16 ? n - i : 16;
        __mmask16 act = wui_tk_avx512_mask(r);
        __m512i p = _mm512_maskz_loadu_epi32(act, dst + i);
        uint32_t p0 = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(p));
        __m512i res;
        if (!_mm512_mask_cmpneq_epi32_mask(act, p, WUI_TK_V16(p0))) {
            if (!have_last || p0 != last_bg) {
                last_bg = p0;
                last = wui_tk_blend_px_lum_raw(
                    color, p0, fg_l, (int)wui_tk_blend_lum16_raw(p0), a);
                have_last = true;
            }
            res = WUI_TK_V16(last);
        } else {
            if (!ready) {
                if (n > 16) {
                    wui_tk_avx512_lin_load(&lin);
                    lin_ptr = &lin;
                }
                wui_tk_avx512_blend_init(&b, color, fg_l);
                ready = true;
            }
            res = wui_tk_avx512_blend_lanes(
                &b, lin_ptr, p, _mm512_maskz_mov_epi32(act, WUI_TK_V16(a)), r);
        }
        _mm512_mask_storeu_epi32(dst + i, act, res);
    }
}

#endif /* WUI_TK_KERNEL_X86 */

/* Direct-mapped 16-entry (bg -> blended) cache persisted across rows of a constant-alpha rect. */
#define WUI_TK_BLEND_RECT_CACHE_SIZE 16u

struct wui_tk_blend_rect_cache {
    uint32_t bg[WUI_TK_BLEND_RECT_CACHE_SIZE];
    uint32_t out[WUI_TK_BLEND_RECT_CACHE_SIZE];
    uint32_t last_bg;
    uint32_t last_out;
    int fg_l;
    uint16_t valid_mask;
    bool fg_ready;
    bool have_last;
};

static inline WUI_TK_ALWAYS_INLINE void wui_tk_blend_rect_cache_init(
    struct wui_tk_blend_rect_cache *c) {
    c->valid_mask = 0u;
    c->fg_ready = false;
    c->have_last = false;
}

static WUI_TK_NOINLINE uint32_t wui_tk_blend_rect_cache_lookup_miss(
    struct wui_tk_blend_rect_cache *c, uint32_t color, uint8_t a, uint32_t bg, unsigned slot) {
    if (!c->fg_ready) {
        c->fg_l = (int)wui_tk_blend_lum16_raw(color);
        c->fg_ready = true;
    }
    uint32_t out = wui_tk_blend_px_lum_raw(
        color, bg, c->fg_l, (int)wui_tk_blend_lum16_raw(bg), a);
    c->bg[slot] = bg;
    c->out[slot] = out;
    c->valid_mask |= (uint16_t)(1u << slot);
    return out;
}

static inline WUI_TK_ALWAYS_INLINE uint32_t wui_tk_blend_rect_cache_lookup(
    struct wui_tk_blend_rect_cache *c, uint32_t color, uint8_t a, uint32_t bg) {
    if (((bg ^ color) & 0x00FFFFFFu) == 0u && (bg >> 24) == 255u) {
        return bg;
    }
    unsigned slot = (unsigned)((bg * 2654435761u) >> 28);
    uint16_t bit = (uint16_t)(1u << slot);
    if (WUI_TK_EXPECT((c->valid_mask & bit) != 0u && c->bg[slot] == bg, 1)) {
        return c->out[slot];
    }
    return wui_tk_blend_rect_cache_lookup_miss(c, color, a, bg, slot);
}

static inline void wui_tk_blend_rect_row_cached_scalar(
    uint32_t *dst, int n, uint32_t color, uint8_t a, struct wui_tk_blend_rect_cache *c) {
    if (n <= 0 || !a) {
        return;
    }
    if (a == 255u) {
        wui_tk_fill_scalar(dst, n, color);
        return;
    }
    wui_tk_srgb_ensure_luts();
    uint32_t last_bg = c->last_bg;
    uint32_t last_out = c->last_out;
    bool have_last = c->have_last;
    for (int i = 0; i < n; i++) {
        uint32_t bg = dst[i];
        if (!have_last || bg != last_bg) {
            last_bg = bg;
            last_out = wui_tk_blend_rect_cache_lookup(c, color, a, bg);
            have_last = true;
        }
        dst[i] = last_out;
    }
    c->last_bg = last_bg;
    c->last_out = last_out;
    c->have_last = have_last;
}

/* ---- aarch64: NEON --------------------------------------------------- */

#if defined(WUI_TK_KERNEL_NEON)

extern const uint32_t wui_tk_premul_recip24[256];

static inline void wui_tk_fill_neon(uint32_t *dst, int n, uint32_t color) {
    if (n < 4) {
        wui_tk_fill_scalar(dst, n, color);
        return;
    }
    uint32x4_t v = vdupq_n_u32(color);
    int i = 0;
    for (; i + 32 <= n; i += 32) {
        vst1q_u32(dst + i, v);
        vst1q_u32(dst + i + 4, v);
        vst1q_u32(dst + i + 8, v);
        vst1q_u32(dst + i + 12, v);
        vst1q_u32(dst + i + 16, v);
        vst1q_u32(dst + i + 20, v);
        vst1q_u32(dst + i + 24, v);
        vst1q_u32(dst + i + 28, v);
    }
    for (; i + 16 <= n; i += 16) {
        vst1q_u32(dst + i, v);
        vst1q_u32(dst + i + 4, v);
        vst1q_u32(dst + i + 8, v);
        vst1q_u32(dst + i + 12, v);
    }
    for (; i + 4 <= n; i += 4) {
        vst1q_u32(dst + i, v);
    }
    if (i < n) {
        vst1q_u32(dst + n - 4, v);
    }
}

static inline void wui_tk_blit_tile_neon(uint32_t *dst, size_t dst_stride_px,
                                         const uint32_t *tile, int cw, int ch) {
    if (cw <= 0 || ch <= 0) {
        return;
    }
    if (cw < 4) {
        wui_tk_blit_tile_scalar(dst, dst_stride_px, tile, cw, ch);
        return;
    }
    for (int y = 0; y < ch; y++) {
        const uint32_t *s = tile + (size_t)y * (size_t)cw;
        uint32_t *d = dst + (size_t)y * dst_stride_px;
        int x = 0;
        for (; x + 4 <= cw; x += 4) {
            vst1q_u32(d + x, vld1q_u32(s + x));
        }
        if (x < cw) {
            vst1q_u32(d + cw - 4, vld1q_u32(s + cw - 4));
        }
    }
}

static inline void wui_tk_compose_alpha_lut_neon(uint32_t *dst, const uint8_t *cov, int n,
                                                 const uint32_t *lut256) {
    int i = 0;
    uint32x4_t v0 = vdupq_n_u32(lut256[0]);
    for (; i + 8 <= n; i += 8) {
        uint64_t c;
        memcpy(&c, cov + i, 8);
        if (c == 0u) {
            vst1q_u32(dst + i, v0);
            vst1q_u32(dst + i + 4, v0);
            continue;
        }
        uint32_t p0[4] = {
            lut256[c & 255u],
            lut256[(c >> 8) & 255u],
            lut256[(c >> 16) & 255u],
            lut256[(c >> 24) & 255u],
        };
        uint32_t p1[4] = {
            lut256[(c >> 32) & 255u],
            lut256[(c >> 40) & 255u],
            lut256[(c >> 48) & 255u],
            lut256[c >> 56],
        };
        vst1q_u32(dst + i, vld1q_u32(p0));
        vst1q_u32(dst + i + 4, vld1q_u32(p1));
    }
    for (; i + 4 <= n; i += 4) {
        uint32_t c;
        memcpy(&c, cov + i, 4);
        if (c == 0u) {
            vst1q_u32(dst + i, v0);
            continue;
        }
        uint32_t p[4] = {
            lut256[c & 255u],
            lut256[(c >> 8) & 255u],
            lut256[(c >> 16) & 255u],
            lut256[c >> 24],
        };
        vst1q_u32(dst + i, vld1q_u32(p));
    }
    for (; i < n; i++) {
        dst[i] = lut256[cov[i]];
    }
}

static inline void wui_tk_compose_subpx_lut_neon(uint32_t *dst, const uint8_t *cov, int n,
                                                 const struct wui_tk_subpx_lut *lut, uint32_t bg) {
    if (n <= 0) {
        return;
    }
    unsigned bg_a = bg >> 24;
    uint32x4_t vbg = vdupq_n_u32(bg);
    const uint32_t *lr = lut->r;
    const uint32_t *lg = lut->g;
    const uint32_t *lb = lut->b;
    int i = 0;

    if (bg_a == 255u) {
        for (; i + 8 <= n; i += 8) {
            uint8x8x3_t c = vld3_u8(cov + 3 * i);
            uint8x8_t any = vorr_u8(vorr_u8(c.val[0], c.val[1]), c.val[2]);
            if (vget_lane_u64(vreinterpret_u64_u8(any), 0) == 0u) {
                vst1q_u32(dst + i, vbg);
                vst1q_u32(dst + i + 4, vbg);
                continue;
            }
            const uint8_t *p = cov + 3 * i;
            uint32_t out0[4], out1[4];
            for (int j = 0; j < 4; j++, p += 3) {
                uint8_t sr = p[0], sg = p[1], sb = p[2];
                out0[j] = (sr | sg | sb)
                    ? (0xFF000000u | lr[sr] | lg[sg] | lb[sb])
                    : bg;
            }
            for (int j = 0; j < 4; j++, p += 3) {
                uint8_t sr = p[0], sg = p[1], sb = p[2];
                out1[j] = (sr | sg | sb)
                    ? (0xFF000000u | lr[sr] | lg[sg] | lb[sb])
                    : bg;
            }
            vst1q_u32(dst + i, vld1q_u32(out0));
            vst1q_u32(dst + i + 4, vld1q_u32(out1));
        }
        for (; i < n; i++) {
            uint8_t sr = cov[3 * i];
            uint8_t sg = cov[3 * i + 1];
            uint8_t sb = cov[3 * i + 2];
            dst[i] = (sr | sg | sb)
                ? (0xFF000000u | lr[sr] | lg[sg] | lb[sb])
                : bg;
        }
        return;
    }

    uint8x8_t vbg_a8 = vdup_n_u8((uint8_t)bg_a);
    uint16x8_t v127 = vdupq_n_u16(127u);
    uint16x8_t v1 = vdupq_n_u16(1u);
    for (; i + 8 <= n; i += 8) {
        uint8x8x3_t c = vld3_u8(cov + 3 * i);
        uint8x8_t max_a = vmax_u8(vmax_u8(c.val[0], c.val[1]), c.val[2]);
        if (vget_lane_u64(vreinterpret_u64_u8(max_a), 0) == 0u) {
            vst1q_u32(dst + i, vbg);
            vst1q_u32(dst + i + 4, vbg);
            continue;
        }
        uint16x8_t x = vmlal_u8(v127, vbg_a8, vmvn_u8(max_a));
        uint16x8_t oa16 = vaddq_u16(
            vmovl_u8(max_a), vshrq_n_u16(vaddq_u16(vaddq_u16(x, v1), vshrq_n_u16(x, 8)), 8));
        uint16_t oa_arr[8];
        vst1q_u16(oa_arr, oa16);
        const uint8_t *p = cov + 3 * i;
        uint32_t out0[4], out1[4];
        for (int j = 0; j < 4; j++, p += 3) {
            uint8_t sr = p[0], sg = p[1], sb = p[2];
            out0[j] = (sr | sg | sb)
                ? (((uint32_t)oa_arr[j] << 24) | lr[sr] | lg[sg] | lb[sb])
                : bg;
        }
        for (int j = 0; j < 4; j++, p += 3) {
            uint8_t sr = p[0], sg = p[1], sb = p[2];
            out1[j] = (sr | sg | sb)
                ? (((uint32_t)oa_arr[j + 4] << 24) | lr[sr] | lg[sg] | lb[sb])
                : bg;
        }
        vst1q_u32(dst + i, vld1q_u32(out0));
        vst1q_u32(dst + i + 4, vld1q_u32(out1));
    }
    for (; i < n; i++) {
        uint8_t sr = cov[3 * i];
        uint8_t sg = cov[3 * i + 1];
        uint8_t sb = cov[3 * i + 2];
        if (!(sr | sg | sb)) {
            dst[i] = bg;
            continue;
        }
        unsigned rgb = lr[sr] | lg[sg] | lb[sb];
        unsigned oa = wui_tk_blend_out_alpha_fast(bg_a, wui_tk_blend_max3(sr, sg, sb));
        dst[i] = (oa << 24) | rgb;
    }
}

static inline uint32x4_t wui_tk_compose_color_ch_4_neon(
    uint32x4_t c_raw, uint32x4_t bg_c, uint32x4_t av, uint32x4_t half,
    uint32x4_t recip, uint32x4_t cov, uint32x4_t icov) {
    uint32x4_t cc = vminq_u32(c_raw, av);
    uint32x4_t num = vaddq_u32(vsubq_u32(vshlq_n_u32(cc, 8), cc), half);
    uint32x4_t q = vshrq_n_u32(vmulq_u32(num, recip), 24);
    uint32_t lfg_arr[4] = {
        wui_tk_srgb_to_linear[vgetq_lane_u32(q, 0)],
        wui_tk_srgb_to_linear[vgetq_lane_u32(q, 1)],
        wui_tk_srgb_to_linear[vgetq_lane_u32(q, 2)],
        wui_tk_srgb_to_linear[vgetq_lane_u32(q, 3)],
    };
    uint32_t lbg_arr[4] = {
        wui_tk_srgb_to_linear[vgetq_lane_u32(bg_c, 0)],
        wui_tk_srgb_to_linear[vgetq_lane_u32(bg_c, 1)],
        wui_tk_srgb_to_linear[vgetq_lane_u32(bg_c, 2)],
        wui_tk_srgb_to_linear[vgetq_lane_u32(bg_c, 3)],
    };
    uint32x4_t t = vaddq_u32(
        vmlaq_u32(vmulq_u32(vld1q_u32(lfg_arr), cov), vld1q_u32(lbg_arr), icov),
        vdupq_n_u32(127u));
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

static inline uint32_t wui_tk_blend_premul_px_recip(uint32_t premul, uint32_t bg, bool faint) {
    unsigned a = premul >> 24;
    if (!a) {
        return bg;
    }
    if (a == 255u && !faint) {
        return premul;
    }
    unsigned cov = faint ? ((a + 1u) >> 1) : a;
    unsigned half = a >> 1;
    uint32_t recip = wui_tk_premul_recip24[a];

    unsigned sr = (premul >> 16) & 255u;
    unsigned sg = (premul >> 8) & 255u;
    unsigned sb = premul & 255u;
    unsigned qr = ((sr < a ? sr : a) * 255u + half) * recip >> 24;
    unsigned qg = ((sg < a ? sg : a) * 255u + half) * recip >> 24;
    unsigned qb = ((sb < a ? sb : a) * 255u + half) * recip >> 24;

    uint32_t r = wui_tk_blend_channel_lut((uint8_t)qr, (uint8_t)((bg >> 16) & 255u), (uint8_t)cov);
    uint32_t g = wui_tk_blend_channel_lut((uint8_t)qg, (uint8_t)((bg >> 8) & 255u), (uint8_t)cov);
    uint32_t b = wui_tk_blend_channel_lut((uint8_t)qb, (uint8_t)(bg & 255u), (uint8_t)cov);
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static inline void wui_tk_compose_color_neon(uint32_t *dst, const uint32_t *premul, int n, bool faint) {
    if (n <= 0) {
        return;
    }
    wui_tk_srgb_ensure_luts();
    uint32x4_t v0 = vdupq_n_u32(0u);
    uint32x4_t v1 = vdupq_n_u32(1u);
    uint32x4_t v255 = vdupq_n_u32(255u);
    uint32x4_t vff00 = vdupq_n_u32(0xFF000000u);
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        uint32x4_t pv = vld1q_u32(premul + i);
        uint32x4_t av = vshrq_n_u32(pv, 24);
        if (vmaxvq_u32(av) == 0u) {
            continue;
        }
        if (!faint && vminvq_u32(av) == 255u) {
            vst1q_u32(dst + i, pv);
            continue;
        }
        uint32x4_t bgv = vld1q_u32(dst + i);
        uint32_t rec_arr[4] = {
            wui_tk_premul_recip24[vgetq_lane_u32(av, 0)],
            wui_tk_premul_recip24[vgetq_lane_u32(av, 1)],
            wui_tk_premul_recip24[vgetq_lane_u32(av, 2)],
            wui_tk_premul_recip24[vgetq_lane_u32(av, 3)],
        };
        uint32x4_t recip = vld1q_u32(rec_arr);
        uint32x4_t cov = faint ? vshrq_n_u32(vaddq_u32(av, v1), 1) : av;
        uint32x4_t icov = vsubq_u32(v255, cov);
        uint32x4_t half = vshrq_n_u32(av, 1);

        uint32x4_t r = wui_tk_compose_color_ch_4_neon(
            vandq_u32(vshrq_n_u32(pv, 16), v255),
            vandq_u32(vshrq_n_u32(bgv, 16), v255), av, half, recip, cov, icov);
        uint32x4_t g = wui_tk_compose_color_ch_4_neon(
            vandq_u32(vshrq_n_u32(pv, 8), v255),
            vandq_u32(vshrq_n_u32(bgv, 8), v255), av, half, recip, cov, icov);
        uint32x4_t b = wui_tk_compose_color_ch_4_neon(
            vandq_u32(pv, v255),
            vandq_u32(bgv, v255), av, half, recip, cov, icov);

        uint32x4_t res = vorrq_u32(
            vorrq_u32(vff00, vshlq_n_u32(r, 16)),
            vorrq_u32(vshlq_n_u32(g, 8), b));
        res = vbslq_u32(vceqq_u32(av, v0), bgv, res);
        vst1q_u32(dst + i, res);
    }
    for (; i < n; i++) {
        dst[i] = wui_tk_blend_premul_px_recip(premul[i], dst[i], faint);
    }
}

static inline void wui_tk_blend_any_chunk4_neon(
    uint32_t *d, uint32_t c4, uint32_t fg, uint32x4_t vfg, bool opaque_fg,
    int *fg_l, bool *have_fg, struct wui_tk_blend_pair_ctx *pctx, bool *have_pair) {
    if (c4 == 0u) {
        return;
    }
    if (c4 == 0xFFFFFFFFu) {
        vst1q_u32(d, vfg);
        return;
    }
    uint32x4_t bgv = vld1q_u32(d);
    uint32_t bg0 = vgetq_lane_u32(bgv, 0);
    if (vmaxvq_u32(veorq_u32(bgv, vdupq_n_u32(bg0))) == 0u) {
        if (opaque_fg && bg0 == fg) {
            return;
        }
        if (!*have_pair || pctx->bg != bg0) {
            if (!*have_fg) {
                *fg_l = (int)wui_tk_blend_lum16_raw(fg);
                *have_fg = true;
            }
            wui_tk_blend_pair_init_fg_lum(pctx, fg, *fg_l, bg0);
            *have_pair = true;
        }
        uint32_t a_arr[4] = {
            c4 & 255u,
            (c4 >> 8) & 255u,
            (c4 >> 16) & 255u,
            c4 >> 24,
        };
        wui_tk_blend_const_bg_4_neon(d, vld1q_u32(a_arr), pctx);
        return;
    }
    for (int j = 0; j < 4; j++, c4 >>= 8) {
        uint8_t aj = (uint8_t)(c4 & 255u);
        if (!aj) {
            continue;
        }
        if (aj == 255u) {
            d[j] = fg;
            continue;
        }
        uint32_t bg = d[j];
        if (opaque_fg && bg == fg) {
            continue;
        }
        if (!*have_pair || pctx->bg != bg) {
            if (!*have_fg) {
                *fg_l = (int)wui_tk_blend_lum16_raw(fg);
                *have_fg = true;
            }
            wui_tk_blend_pair_init_fg_lum(pctx, fg, *fg_l, bg);
            *have_pair = true;
        }
        d[j] = wui_tk_blend_pair_eval(pctx, aj);
    }
}

static inline void wui_tk_blend_any_neon(uint32_t *dst, const uint8_t *cov, int n, uint32_t fg) {
    if (n <= 0) {
        return;
    }
    wui_tk_srgb_ensure_luts();
    const bool opaque_fg = (fg >> 24) == 255u;
    int fg_l = 0;
    bool have_fg = false;
    struct wui_tk_blend_pair_ctx pctx;
    bool have_pair = false;
    uint32x4_t vfg = vdupq_n_u32(fg);

    int i = 0;
    while (i + 4 <= n) {
        if ((i & 15) == 0 && i + 16 <= n) {
            uint8x16_t c16 = vld1q_u8(cov + i);
            if (vmaxvq_u8(c16) == 0u) {
                i += 16;
                continue;
            }
            if (vminvq_u8(c16) == 255u) {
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
        wui_tk_blend_any_chunk4_neon(
            dst + i, c4, fg, vfg, opaque_fg, &fg_l, &have_fg, &pctx, &have_pair);
        i += 4;
    }
    for (; i < n; i++) {
        uint8_t a = cov[i];
        if (!a) {
            continue;
        }
        if (a == 255u) {
            dst[i] = fg;
            continue;
        }
        uint32_t bg = dst[i];
        if (opaque_fg && bg == fg) {
            continue;
        }
        if (!have_pair || pctx.bg != bg) {
            if (!have_fg) {
                fg_l = (int)wui_tk_blend_lum16_raw(fg);
                have_fg = true;
            }
            wui_tk_blend_pair_init_fg_lum(&pctx, fg, fg_l, bg);
            have_pair = true;
        }
        dst[i] = wui_tk_blend_pair_eval(&pctx, a);
    }
}

struct wui_tk_subpx_bg_ctx {
    uint32_t bg;
    unsigned bg_r, bg_g, bg_b, bg_a;
    uint32_t lbg_r, lbg_g, lbg_b;
    int diff_r, diff_g, diff_b;
    uint32_t half_r, half_g, half_b;
    uint64_t inv_r, inv_g, inv_b;
    bool far_r, far_g, far_b;
    bool valid;
};

static inline void wui_tk_subpx_bg_ctx_set(
    struct wui_tk_subpx_bg_ctx *s, uint32_t bg,
    uint32_t lfg_r, uint32_t lfg_g, uint32_t lfg_b) {
    s->bg = bg;
    s->bg_a = bg >> 24;
    s->bg_r = (bg >> 16) & 0xFFu;
    s->bg_g = (bg >> 8) & 0xFFu;
    s->bg_b = bg & 0xFFu;
    s->lbg_r = wui_tk_srgb_to_linear[s->bg_r];
    s->lbg_g = wui_tk_srgb_to_linear[s->bg_g];
    s->lbg_b = wui_tk_srgb_to_linear[s->bg_b];
    s->diff_r = (int)lfg_r - (int)s->lbg_r;
    s->diff_g = (int)lfg_g - (int)s->lbg_g;
    s->diff_b = (int)lfg_b - (int)s->lbg_b;
    uint32_t ar = (uint32_t)(s->diff_r > 0 ? s->diff_r : -s->diff_r);
    uint32_t ag = (uint32_t)(s->diff_g > 0 ? s->diff_g : -s->diff_g);
    uint32_t ab = (uint32_t)(s->diff_b > 0 ? s->diff_b : -s->diff_b);
    s->half_r = ar >> 1;
    s->half_g = ag >> 1;
    s->half_b = ab >> 1;
    s->far_r = ar >= 66u;
    s->far_g = ag >= 66u;
    s->far_b = ab >= 66u;
    if (s->far_r) {
        s->inv_r = wui_tk_blend_inv_u40(ar);
    }
    if (s->far_g) {
        s->inv_g = wui_tk_blend_inv_u40(ag);
    }
    if (s->far_b) {
        s->inv_b = wui_tk_blend_inv_u40(ab);
    }
    s->valid = true;
}

static inline WUI_TK_ALWAYS_INLINE void wui_tk_blend_any_subpx_chunk4_neon(
    uint32_t *d, uint32x4_t sr, uint32x4_t sg, uint32x4_t sb,
    unsigned fg_r, unsigned fg_g, unsigned fg_b,
    uint32_t lfg_r, uint32_t lfg_g, uint32_t lfg_b,
    struct wui_tk_subpx_bg_ctx *sc) {
    uint32x4_t any = vorrq_u32(vorrq_u32(sr, sg), sb);
    if (vmaxvq_u32(any) == 0u) {
        return;
    }
    uint32x4_t bgv = vld1q_u32(d);
    uint32_t bg0 = vgetq_lane_u32(bgv, 0);
    if (vminvq_u32(vceqq_u32(bgv, vdupq_n_u32(bg0))) == 0xFFFFFFFFu) {
        if (!sc->valid || sc->bg != bg0) {
            wui_tk_subpx_bg_ctx_set(sc, bg0, lfg_r, lfg_g, lfg_b);
        }
        uint32x4_t r = wui_tk_subpx_ch_4_neon(
            fg_r, lfg_r, sc->bg_r, sc->lbg_r, sc->diff_r, sc->half_r, sc->inv_r, sc->far_r, sr);
        uint32x4_t g = wui_tk_subpx_ch_4_neon(
            fg_g, lfg_g, sc->bg_g, sc->lbg_g, sc->diff_g, sc->half_g, sc->inv_g, sc->far_g, sg);
        uint32x4_t b = wui_tk_subpx_ch_4_neon(
            fg_b, lfg_b, sc->bg_b, sc->lbg_b, sc->diff_b, sc->half_b, sc->inv_b, sc->far_b, sb);
        uint32x4_t oa_sh;
        if (sc->bg_a == 255u) {
            oa_sh = vdupq_n_u32(0xFF000000u);
        } else {
            uint32x4_t max_a = vmaxq_u32(vmaxq_u32(sr, sg), sb);
            uint32x4_t x = vmlaq_n_u32(vdupq_n_u32(127u), vsubq_u32(vdupq_n_u32(255u), max_a), sc->bg_a);
            uint32x4_t oa = vaddq_u32(
                max_a, vshrq_n_u32(vaddq_u32(vaddq_u32(x, vdupq_n_u32(1u)), vshrq_n_u32(x, 8)), 8));
            oa_sh = vshlq_n_u32(oa, 24);
        }
        uint32x4_t out = vorrq_u32(
            vorrq_u32(oa_sh, vshlq_n_u32(r, 16)),
            vorrq_u32(vshlq_n_u32(g, 8), b));
        vst1q_u32(d, vbslq_u32(vceqq_u32(any, vdupq_n_u32(0u)), bgv, out));
        return;
    }
    uint32_t r_arr[4], g_arr[4], b_arr[4];
    vst1q_u32(r_arr, sr);
    vst1q_u32(g_arr, sg);
    vst1q_u32(b_arr, sb);
    for (int j = 0; j < 4; j++) {
        uint8_t cr = (uint8_t)r_arr[j];
        uint8_t cg = (uint8_t)g_arr[j];
        uint8_t cb = (uint8_t)b_arr[j];
        if (!(cr | cg | cb)) {
            continue;
        }
        uint32_t bg = d[j];
        if (!sc->valid || sc->bg != bg) {
            wui_tk_subpx_bg_ctx_set(sc, bg, lfg_r, lfg_g, lfg_b);
        }
        uint32_t r = wui_tk_subpx_ch_cached(fg_r, lfg_r, sc->bg_r, sc->lbg_r, sc->diff_r, sc->inv_r, sc->far_r, cr);
        uint32_t g = wui_tk_subpx_ch_cached(fg_g, lfg_g, sc->bg_g, sc->lbg_g, sc->diff_g, sc->inv_g, sc->far_g, cg);
        uint32_t b = wui_tk_subpx_ch_cached(fg_b, lfg_b, sc->bg_b, sc->lbg_b, sc->diff_b, sc->inv_b, sc->far_b, cb);
        uint32_t oa = wui_tk_blend_out_alpha_fast(sc->bg_a, wui_tk_blend_max3(cr, cg, cb));
        d[j] = (oa << 24) | (r << 16) | (g << 8) | b;
    }
}

static inline void wui_tk_blend_any_subpx_neon(uint32_t *dst, const uint8_t *cov, int n, uint32_t fg) {
    if (n <= 0) {
        return;
    }
    wui_tk_srgb_ensure_luts();
    unsigned fg_r = (fg >> 16) & 0xFFu;
    unsigned fg_g = (fg >> 8) & 0xFFu;
    unsigned fg_b = fg & 0xFFu;
    uint32_t lfg_r = wui_tk_srgb_to_linear[fg_r];
    uint32_t lfg_g = wui_tk_srgb_to_linear[fg_g];
    uint32_t lfg_b = wui_tk_srgb_to_linear[fg_b];
    struct wui_tk_subpx_bg_ctx sc = {0};

    int i = 0;
    for (; i + 8 <= n; i += 8) {
        uint8x8x3_t c = vld3_u8(cov + 3 * i);
        uint8x8_t any = vorr_u8(vorr_u8(c.val[0], c.val[1]), c.val[2]);
        if (vget_lane_u64(vreinterpret_u64_u8(any), 0) == 0u) {
            continue;
        }
        uint16x8_t r16 = vmovl_u8(c.val[0]);
        uint16x8_t g16 = vmovl_u8(c.val[1]);
        uint16x8_t b16 = vmovl_u8(c.val[2]);
        wui_tk_blend_any_subpx_chunk4_neon(
            dst + i, vmovl_u16(vget_low_u16(r16)), vmovl_u16(vget_low_u16(g16)),
            vmovl_u16(vget_low_u16(b16)), fg_r, fg_g, fg_b, lfg_r, lfg_g, lfg_b, &sc);
        wui_tk_blend_any_subpx_chunk4_neon(
            dst + i + 4, vmovl_high_u16(r16), vmovl_high_u16(g16),
            vmovl_high_u16(b16), fg_r, fg_g, fg_b, lfg_r, lfg_g, lfg_b, &sc);
    }
    for (; i < n; i++) {
        uint8_t cr = cov[3 * i];
        uint8_t cg = cov[3 * i + 1];
        uint8_t cb = cov[3 * i + 2];
        if (!(cr | cg | cb)) {
            continue;
        }
        uint32_t bg = dst[i];
        if (!sc.valid || sc.bg != bg) {
            wui_tk_subpx_bg_ctx_set(&sc, bg, lfg_r, lfg_g, lfg_b);
        }
        uint32_t r = wui_tk_subpx_ch_cached(fg_r, lfg_r, sc.bg_r, sc.lbg_r, sc.diff_r, sc.inv_r, sc.far_r, cr);
        uint32_t g = wui_tk_subpx_ch_cached(fg_g, lfg_g, sc.bg_g, sc.lbg_g, sc.diff_g, sc.inv_g, sc.far_g, cg);
        uint32_t b = wui_tk_subpx_ch_cached(fg_b, lfg_b, sc.bg_b, sc.lbg_b, sc.diff_b, sc.inv_b, sc.far_b, cb);
        uint32_t oa = wui_tk_blend_out_alpha_fast(sc.bg_a, wui_tk_blend_max3(cr, cg, cb));
        dst[i] = (oa << 24) | (r << 16) | (g << 8) | b;
    }
}

static inline WUI_TK_ALWAYS_INLINE void wui_tk_blend_rect_vec4_neon(
    uint32_t *d, uint32x4_t v, uint32_t color, uint8_t a,
    struct wui_tk_blend_rect_cache *c,
    uint32_t *last_bg, uint32_t *last_out) {
    uint32_t b0 = vgetq_lane_u32(v, 0);
    if (vmaxvq_u32(veorq_u32(v, vdupq_n_u32(b0))) == 0u) {
        if (b0 != *last_bg) {
            *last_bg = b0;
            *last_out = wui_tk_blend_rect_cache_lookup(c, color, a, b0);
        }
        if (*last_out != b0) {
            vst1q_u32(d, vdupq_n_u32(*last_out));
        }
        return;
    }
    uint32_t b[4];
    vst1q_u32(b, v);
    uint32_t lb = *last_bg;
    uint32_t lo = *last_out;
    uint32_t o[4];
    for (int j = 0; j < 4; j++) {
        uint32_t bg = b[j];
        if (bg != lb) {
            lb = bg;
            lo = wui_tk_blend_rect_cache_lookup(c, color, a, bg);
        }
        o[j] = lo;
    }
    *last_bg = lb;
    *last_out = lo;
    vst1q_u32(d, vld1q_u32(o));
}

static inline void wui_tk_blend_rect_row_cached_neon(
    uint32_t *dst, int n, uint32_t color, uint8_t a, struct wui_tk_blend_rect_cache *c) {
    if (n <= 0 || !a) {
        return;
    }
    if (a == 255u) {
        wui_tk_fill_neon(dst, n, color);
        return;
    }
    wui_tk_srgb_ensure_luts();
    uint32_t last_bg = c->last_bg;
    uint32_t last_out = c->last_out;
    uint32_t first_bg = dst[0];
    if (!c->have_last || first_bg != last_bg) {
        last_bg = first_bg;
        last_out = wui_tk_blend_rect_cache_lookup(c, color, a, first_bg);
        c->have_last = true;
    }

    int i = 0;
    while (i + 16 <= n) {
        if (last_out == last_bg) {
            uint32x4_t vref = vdupq_n_u32(last_bg);
            for (; i + 32 <= n; i += 32) {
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
                        vmaxvq_u32(vorrq_u32(vorrq_u32(d0, d1), vorrq_u32(d2, d3))) != 0u, 0)) {
                    break;
                }
            }
        }
        for (; i + 16 <= n; i += 16) {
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
                    last_out = wui_tk_blend_rect_cache_lookup(c, color, a, bg0);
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
            wui_tk_blend_rect_vec4_neon(p, v0, color, a, c, &last_bg, &last_out);
            wui_tk_blend_rect_vec4_neon(p + 4, v1, color, a, c, &last_bg, &last_out);
            wui_tk_blend_rect_vec4_neon(p + 8, v2, color, a, c, &last_bg, &last_out);
            wui_tk_blend_rect_vec4_neon(p + 12, v3, color, a, c, &last_bg, &last_out);
            if (last_out == last_bg) {
                i += 16;
                break;
            }
        }
    }
    for (; i + 4 <= n; i += 4) {
        uint32x4_t v0 = vld1q_u32(dst + i);
        wui_tk_blend_rect_vec4_neon(dst + i, v0, color, a, c, &last_bg, &last_out);
    }
    for (; i < n; i++) {
        uint32_t bg = dst[i];
        if (bg != last_bg) {
            last_bg = bg;
            last_out = wui_tk_blend_rect_cache_lookup(c, color, a, bg);
        }
        dst[i] = last_out;
    }
    c->last_bg = last_bg;
    c->last_out = last_out;
}

static inline void wui_tk_blend_rect_neon(uint32_t *dst, int n, uint32_t color, uint8_t a) {
    if (n <= 0 || !a) {
        return;
    }
    if (a == 255u) {
        wui_tk_fill_neon(dst, n, color);
        return;
    }
    struct wui_tk_blend_rect_cache c;
    wui_tk_blend_rect_cache_init(&c);
    wui_tk_blend_rect_row_cached_neon(dst, n, color, a, &c);
}

#endif /* WUI_TK_KERNEL_NEON */

/* ---- Dispatchers ----------------------------------------------------- */

#if defined(WUI_TK_KERNEL_X86)
#define WUI_TK_KERNEL_DISPATCH(isa, name, ...)                       \
    do {                                                             \
        if ((isa) == WUI_TK_ISA_AVX512) {                            \
            wui_tk_##name##_avx512(__VA_ARGS__);                     \
            return;                                                  \
        }                                                            \
        if ((isa) == WUI_TK_ISA_AVX2) {                              \
            wui_tk_##name##_avx2(__VA_ARGS__);                       \
            return;                                                  \
        }                                                            \
        wui_tk_##name##_scalar(__VA_ARGS__);                         \
    } while (0)
#elif defined(WUI_TK_KERNEL_NEON)
#define WUI_TK_KERNEL_DISPATCH(isa, name, ...)                       \
    do {                                                             \
        if ((isa) == WUI_TK_ISA_NEON) {                              \
            wui_tk_##name##_neon(__VA_ARGS__);                       \
            return;                                                  \
        }                                                            \
        wui_tk_##name##_scalar(__VA_ARGS__);                         \
    } while (0)
#else
#define WUI_TK_KERNEL_DISPATCH(isa, name, ...)                       \
    do {                                                             \
        (void)(isa);                                                 \
        wui_tk_##name##_scalar(__VA_ARGS__);                         \
    } while (0)
#endif

static inline WUI_TK_ALWAYS_INLINE void wui_tk_kernel_fill(
    int isa, uint32_t *dst, int n, uint32_t color) {
    WUI_TK_KERNEL_DISPATCH(isa, fill, dst, n, color);
}

static inline WUI_TK_ALWAYS_INLINE void wui_tk_kernel_blit_tile(
    int isa, uint32_t *dst, size_t dst_stride_px, const uint32_t *tile, int cw, int ch) {
    WUI_TK_KERNEL_DISPATCH(isa, blit_tile, dst, dst_stride_px, tile, cw, ch);
}

static inline WUI_TK_ALWAYS_INLINE void wui_tk_kernel_compose_alpha_lut(
    int isa, uint32_t *dst, const uint8_t *cov, int n, const uint32_t *lut256) {
    WUI_TK_KERNEL_DISPATCH(isa, compose_alpha_lut, dst, cov, n, lut256);
}

static inline WUI_TK_ALWAYS_INLINE void wui_tk_kernel_compose_subpx_lut(
    int isa, uint32_t *dst, const uint8_t *cov, int n,
    const struct wui_tk_subpx_lut *lut, uint32_t bg) {
    WUI_TK_KERNEL_DISPATCH(isa, compose_subpx_lut, dst, cov, n, lut, bg);
}

static inline WUI_TK_ALWAYS_INLINE void wui_tk_kernel_compose_color(
    int isa, uint32_t *dst, const uint32_t *premul, int n, bool faint) {
    WUI_TK_KERNEL_DISPATCH(isa, compose_color, dst, premul, n, faint);
}

static inline WUI_TK_ALWAYS_INLINE void wui_tk_kernel_blend_any(
    int isa, uint32_t *dst, const uint8_t *cov, int n, uint32_t fg) {
    WUI_TK_KERNEL_DISPATCH(isa, blend_any, dst, cov, n, fg);
}

static inline WUI_TK_ALWAYS_INLINE void wui_tk_kernel_blend_any_subpx(
    int isa, uint32_t *dst, const uint8_t *cov, int n, uint32_t fg) {
    WUI_TK_KERNEL_DISPATCH(isa, blend_any_subpx, dst, cov, n, fg);
}

static inline WUI_TK_ALWAYS_INLINE void wui_tk_kernel_blend_rect(
    int isa, uint32_t *dst, int n, uint32_t color, uint8_t a) {
    WUI_TK_KERNEL_DISPATCH(isa, blend_rect, dst, n, color, a);
}

struct wui_tk_render_kernels {
    void (*fill)(uint32_t *dst, int n, uint32_t color);
    void (*blit_tile)(uint32_t *dst, size_t dst_stride_px, const uint32_t *tile, int cw, int ch);
    void (*compose_alpha_lut)(uint32_t *dst, const uint8_t *cov, int n, const uint32_t *lut256);
    void (*compose_subpx_lut)(uint32_t *dst, const uint8_t *cov, int n,
                              const struct wui_tk_subpx_lut *lut, uint32_t bg);
    void (*compose_color)(uint32_t *dst, const uint32_t *premul, int n, bool faint);
    void (*blend_any)(uint32_t *dst, const uint8_t *cov, int n, uint32_t fg);
    void (*blend_any_subpx)(uint32_t *dst, const uint8_t *cov, int n, uint32_t fg);
    void (*blend_rect)(uint32_t *dst, int n, uint32_t color, uint8_t a);
    int isa;
};

const struct wui_tk_render_kernels *wui_tk_render_kernels_for(int isa);

#endif /* WUI_TK_RENDER_CPU_KERNELS_H */
