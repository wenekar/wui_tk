/* sRGB color packing, interpolation, and WCAG luminance/contrast math. */

#include "wui_tk/color.h"

#include <math.h>

static uint8_t float_to_u8(float v) {
    if (!(v > 0.0f)) {
        return 0u;
    }
    if (v >= 1.0f) {
        return 255u;
    }
    return (uint8_t)(v * 255.0f + 0.5f);
}

static float clamp01(float v) {
    if (!(v > 0.0f)) {
        return 0.0f;
    }
    if (v >= 1.0f) {
        return 1.0f;
    }
    return v;
}

wui_tk_color wui_tk_color_from_argb32(uint32_t argb) {
    return wui_tk_rgba(
        (uint8_t)((argb >> 16) & 0xFFu),
        (uint8_t)((argb >> 8) & 0xFFu),
        (uint8_t)(argb & 0xFFu),
        (uint8_t)((argb >> 24) & 0xFFu));
}

uint32_t wui_tk_color_to_argb32(wui_tk_color c) {
    return ((uint32_t)c.a << 24) |
           ((uint32_t)c.r << 16) |
           ((uint32_t)c.g << 8) |
           (uint32_t)c.b;
}

wui_tk_color wui_tk_color_from_rgba32_le(uint32_t rgba_le) {
    return wui_tk_rgba(
        (uint8_t)(rgba_le & 0xFFu),
        (uint8_t)((rgba_le >> 8) & 0xFFu),
        (uint8_t)((rgba_le >> 16) & 0xFFu),
        (uint8_t)((rgba_le >> 24) & 0xFFu));
}

uint32_t wui_tk_color_to_rgba32_le(wui_tk_color c) {
    return (uint32_t)c.r |
           ((uint32_t)c.g << 8) |
           ((uint32_t)c.b << 16) |
           ((uint32_t)c.a << 24);
}

float wui_tk_srgb_u8_to_linear(uint8_t channel) {
    float s = (float)channel / 255.0f;
    if (s <= 0.04045f) {
        return s / 12.92f;
    }
    return powf((s + 0.055f) / 1.055f, 2.4f);
}

uint8_t wui_tk_linear_to_srgb_u8(float linear) {
    float l = clamp01(linear);
    float s = (l <= 0.0031308f)
        ? (l * 12.92f)
        : (1.055f * powf(l, 1.0f / 2.4f) - 0.055f);
    return float_to_u8(s);
}

static uint8_t lerp_u8(uint8_t a, uint8_t b, float t) {
    float mixed = (float)a + ((float)b - (float)a) * t;
    if (mixed <= 0.0f) {
        return 0u;
    }
    if (mixed >= 255.0f) {
        return 255u;
    }
    return (uint8_t)(mixed + 0.5f);
}

wui_tk_color wui_tk_color_lerp(wui_tk_color from, wui_tk_color to, float t) {
    float u = clamp01(t);
    if (u <= 0.0f) {
        return from;
    }
    if (u >= 1.0f) {
        return to;
    }
    /* Hold the visible endpoint's RGB when interpolating to or from transparent
     * so fades do not flash dark (0, 0, 0) on intermediate frames. */
    if (from.a == 0u && to.a != 0u) {
        from.r = to.r;
        from.g = to.g;
        from.b = to.b;
    } else if (to.a == 0u && from.a != 0u) {
        to.r = from.r;
        to.g = from.g;
        to.b = from.b;
    }
    return wui_tk_rgba(
        lerp_u8(from.r, to.r, u),
        lerp_u8(from.g, to.g, u),
        lerp_u8(from.b, to.b, u),
        lerp_u8(from.a, to.a, u));
}

wui_tk_color wui_tk_color_with_alpha(wui_tk_color c, float alpha) {
    float scaled = ((float)c.a / 255.0f) * clamp01(alpha);
    return wui_tk_rgba(c.r, c.g, c.b, float_to_u8(scaled));
}

wui_tk_color wui_tk_color_scale_alpha(wui_tk_color c, float opacity) {
    if (!(opacity > 0.0f)) {
        return wui_tk_rgba(c.r, c.g, c.b, 0u);
    }
    if (opacity >= 1.0f) {
        return c;
    }
    uint8_t a = (uint8_t)((float)c.a * opacity + 0.5f);
    return wui_tk_rgba(c.r, c.g, c.b, a);
}

wui_tk_color wui_tk_color_lighten(wui_tk_color c, float amount) {
    float u = clamp01(amount);
    float r = (float)c.r / 255.0f;
    float g = (float)c.g / 255.0f;
    float b = (float)c.b / 255.0f;
    r += (1.0f - r) * u;
    g += (1.0f - g) * u;
    b += (1.0f - b) * u;
    return wui_tk_rgba(float_to_u8(r), float_to_u8(g), float_to_u8(b), c.a);
}

float wui_tk_relative_luminance(wui_tk_color c) {
    return 0.2126f * wui_tk_srgb_u8_to_linear(c.r) +
           0.7152f * wui_tk_srgb_u8_to_linear(c.g) +
           0.0722f * wui_tk_srgb_u8_to_linear(c.b);
}

float wui_tk_contrast_ratio(wui_tk_color a, wui_tk_color b) {
    float lum_a = wui_tk_relative_luminance(a);
    float lum_b = wui_tk_relative_luminance(b);
    float lighter = lum_a > lum_b ? lum_a : lum_b;
    float darker = lum_a < lum_b ? lum_a : lum_b;
    return (lighter + 0.05f) / (darker + 0.05f);
}
