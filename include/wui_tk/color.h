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

/* Moves RGB channels of c toward white by amount clamped to [0, 1], preserving alpha. */
WUI_TK_EXPORT wui_tk_color wui_tk_color_lighten(wui_tk_color c, float amount);

/* Premultiplies RGB channels of straight-alpha color c by its alpha channel. */
WUI_TK_EXPORT wui_tk_color wui_tk_color_premul(wui_tk_color straight);

/* Returns WCAG 2.1 relative luminance in [0, 1] for the RGB channels of c. */
WUI_TK_EXPORT float wui_tk_relative_luminance(wui_tk_color c);

/* Returns WCAG 2.1 contrast ratio in [1, 21] between two opaque sRGB colors. */
WUI_TK_EXPORT float wui_tk_contrast_ratio(wui_tk_color a, wui_tk_color b);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_COLOR_H */
