/* 4-byte sRGB RGBA8 color type, packing conversions, and WCAG luminance math. */

#ifndef WUI_TK_COLOR_H
#define WUI_TK_COLOR_H

#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Straight-alpha 8-bit sRGB color in byte order {r, g, b, a}.
 * Zero-initialized {0} represents transparent black (0, 0, 0, 0). */
typedef struct wui_tk_color {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
} wui_tk_color;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_color) == 4, "wui_tk_color must occupy exactly 4 bytes");

/* Constructs a wui_tk_color from RGBA channels in [0, 255]. */
static inline wui_tk_color wui_tk_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    wui_tk_color c;
    c.r = r;
    c.g = g;
    c.b = b;
    c.a = a;
    return c;
}

/* Constructs an opaque wui_tk_color (alpha = 255) from RGB channels in [0, 255]. */
static inline wui_tk_color wui_tk_rgb(uint8_t r, uint8_t g, uint8_t b) {
    return wui_tk_rgba(r, g, b, 255u);
}

/* Returns true when a and b have identical r, g, b, and a bytes. */
static inline bool wui_tk_color_eq(wui_tk_color a, wui_tk_color b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

/* Unpacks a 32-bit 0xAARRGGBB word into wui_tk_color. */
WUI_TK_EXPORT wui_tk_color wui_tk_color_from_argb32(uint32_t argb);

/* Packs c into a 32-bit 0xAARRGGBB word. */
WUI_TK_EXPORT uint32_t wui_tk_color_to_argb32(wui_tk_color c);

/* Unpacks a little-endian RGBA word (R | G<<8 | B<<16 | A<<24) into wui_tk_color. */
WUI_TK_EXPORT wui_tk_color wui_tk_color_from_rgba32_le(uint32_t rgba_le);

/* Packs c into a little-endian RGBA word matching GLSL unpackUnorm4x8(). */
WUI_TK_EXPORT uint32_t wui_tk_color_to_rgba32_le(wui_tk_color c);

/* Converts one sRGB byte in [0, 255] to linear light in [0, 1] per IEC 61966-2-1. */
WUI_TK_EXPORT float wui_tk_srgb_u8_to_linear(uint8_t channel);

/* Converts a linear-light channel in [0, 1] to an sRGB byte in [0, 255]. */
WUI_TK_EXPORT uint8_t wui_tk_linear_to_srgb_u8(float linear);

/* Interpolates linearly between from and to channel-by-channel for t clamped to [0, 1]. */
WUI_TK_EXPORT wui_tk_color wui_tk_color_lerp(wui_tk_color from, wui_tk_color to, float t);

/* Returns c with its alpha channel multiplied by alpha clamped to [0, 1]. */
WUI_TK_EXPORT wui_tk_color wui_tk_color_with_alpha(wui_tk_color c, float alpha);

/* Returns c with its alpha channel scaled by opacity clamped to [0, 1]. */
WUI_TK_EXPORT wui_tk_color wui_tk_color_scale_alpha(wui_tk_color c, float opacity);

/* Moves RGB channels of c toward white by amount clamped to [0, 1], preserving alpha. */
WUI_TK_EXPORT wui_tk_color wui_tk_color_lighten(wui_tk_color c, float amount);

/* Premultiplies RGB channels of straight-alpha color c by its alpha channel. */
WUI_TK_EXPORT wui_tk_color wui_tk_color_premul(wui_tk_color straight);

/* Returns WCAG 2.1 relative luminance in [0, 1] for the RGB channels of c. */
WUI_TK_EXPORT float wui_tk_relative_luminance(wui_tk_color c);

/* Returns WCAG 2.1 contrast ratio in [1, 21] between two opaque sRGB colors. */
WUI_TK_EXPORT float wui_tk_contrast_ratio(wui_tk_color a, wui_tk_color b);

/* Global IEC 61966-2-1 sRGB/linear lookup tables initialized by wui_tk_srgb_build_luts(). */
WUI_TK_EXPORT extern uint16_t wui_tk_srgb_to_linear[258];
/* Global table mapping 16-bit linear-light values to sRGB bytes, initialized by wui_tk_srgb_build_luts(). */
WUI_TK_EXPORT extern uint8_t wui_tk_srgb_from_linear[65540];

/* Initializes the global IEC 61966-2-1 sRGB/linear lookup tables idempotently and thread-safely. */
WUI_TK_EXPORT void wui_tk_srgb_build_luts(void);

/* Linear-light blends 8-bit foreground channel fg over background channel bg at coverage alpha [0, 255].
 * Caller must have ensured wui_tk_srgb_build_luts() ran before calling. */
static inline uint8_t wui_tk_blend_channel_lut(uint8_t fg, uint8_t bg, uint8_t alpha) {
    uint32_t t = (uint32_t)wui_tk_srgb_to_linear[fg] * (uint32_t)alpha +
                 (uint32_t)wui_tk_srgb_to_linear[bg] * (255u - (uint32_t)alpha) + 127u;
    uint32_t d = (uint32_t)(((uint64_t)t * UINT64_C(0x808081)) >> 31);
    return wui_tk_srgb_from_linear[d];
}

/* Returns max(a, b, c). */
static inline uint32_t wui_tk_blend_max3(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t m = a > b ? a : b;
    return m > c ? m : c;
}

/* Computes Porter-Duff Over output alpha for background alpha bg_a and coverage alpha a. */
static inline uint32_t wui_tk_blend_out_alpha(uint32_t bg_a, uint32_t a) {
    return bg_a == 255u ? 255u : a + (bg_a * (255u - a) + 127u) / 255u;
}

/* Linear-light blends 8-bit foreground channel fg over background channel bg at coverage alpha [0, 255]. */
WUI_TK_EXPORT uint8_t wui_tk_blend_channel_u8(uint8_t fg, uint8_t bg, uint8_t alpha);

/* Returns 16-bit linear luminance [0, 65535] for packed 0xAARRGGBB color rgb. */
WUI_TK_EXPORT uint32_t wui_tk_blend_lum16_u32(uint32_t rgb);

/* Adjusts alpha coverage to compensate for sRGB gamma perception between linear fg_l and bg_l. */
WUI_TK_EXPORT uint8_t wui_tk_blend_correct_coverage_u8(int32_t fg_l, int32_t bg_l, uint8_t alpha);

/* Adjusts coverage cov to compensate for sRGB gamma perception between 8-bit sRGB channels fg_c and bg_c. */
WUI_TK_EXPORT uint8_t wui_tk_blend_correct_channel_u8(int32_t fg_c, int32_t bg_c, uint8_t cov);

/* Linear-light blends packed 0xAARRGGBB fg over bg using RGB subpixel coverages. */
WUI_TK_EXPORT uint32_t wui_tk_blend_subpx_u32(
    uint32_t fg, uint32_t bg, uint8_t subpx_r, uint8_t subpx_g, uint8_t subpx_b);

/* Linear-light blends packed 0xAARRGGBB fg over bg using precomputed linear luminances and alpha. */
WUI_TK_EXPORT uint32_t wui_tk_blend_px_lum_u32(
    uint32_t fg, uint32_t bg, int32_t fg_l, int32_t bg_l, uint8_t alpha);

/* Linear-light blends packed 0xAARRGGBB fg over bg at scalar coverage alpha [0, 255]. */
WUI_TK_EXPORT uint32_t wui_tk_blend_px_u32(uint32_t fg, uint32_t bg, uint8_t alpha);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_COLOR_H */
