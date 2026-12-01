/* Thread-safe IEC 61966-2-1 sRGB lookup table builder and linear-light pixel blend helpers. */

#include "wui_tk/color.h"

#include <math.h>
#include <stdalign.h>
#include <stdatomic.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <pthread.h>
#endif

uint16_t wui_tk_srgb_to_linear[258];
alignas(64) uint8_t wui_tk_srgb_from_linear[65540];
_Atomic bool wui_tk_srgb_luts_ready;

static inline void srgb_ensure_luts(void) {
    if (!atomic_load_explicit(&wui_tk_srgb_luts_ready, memory_order_acquire)) {
        wui_tk_srgb_build_luts();
    }
}

void wui_tk_srgb_build_luts(void) {
    if (atomic_load_explicit(&wui_tk_srgb_luts_ready, memory_order_acquire)) {
        return;
    }
#ifdef _WIN32
    static SRWLOCK mu = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&mu);
#else
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mu);
#endif
    if (!atomic_load_explicit(&wui_tk_srgb_luts_ready, memory_order_relaxed)) {
        for (int i = 0; i < 256; i++) {
            double c = (double)i / 255.0;
            double l = c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
            wui_tk_srgb_to_linear[i] = (uint16_t)(l * 65535.0 + 0.5);
        }
        for (int i = 0; i < 65536; i++) {
            double l = (double)i / 65535.0;
            double c = l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1.0 / 2.4) - 0.055;
            wui_tk_srgb_from_linear[i] = (uint8_t)(c * 255.0 + 0.5);
        }
        atomic_store_explicit(&wui_tk_srgb_luts_ready, true, memory_order_release);
    }
#ifdef _WIN32
    ReleaseSRWLockExclusive(&mu);
#else
    pthread_mutex_unlock(&mu);
#endif
}

static uint8_t srgb_coverage_raw(int32_t fg_s, int32_t bg_s, uint8_t a) {
    int32_t mix = fg_s * (int32_t)a + bg_s * (255 - (int32_t)a);
    int32_t i = (mix + 1 + (mix >> 8)) >> 8;
    int32_t f = mix - i * 255;
    int32_t lo = wui_tk_srgb_to_linear[i];
    int32_t hi = wui_tk_srgb_to_linear[i + 1];
    int32_t blend_l = lo + (hi - lo) * f / 255;
    int32_t bg_l = wui_tk_srgb_to_linear[bg_s];
    int32_t diff = (int32_t)wui_tk_srgb_to_linear[fg_s] - bg_l;
    if (!diff) {
        return a;
    }
    int32_t c = ((blend_l - bg_l) * 255 + diff / 2) / diff;
    if (c < 0) {
        return 0u;
    }
    if (c > 255) {
        return 255u;
    }
    return (uint8_t)c;
}

uint8_t wui_tk_blend_channel_u8(uint8_t fg, uint8_t bg, uint8_t alpha) {
    srgb_ensure_luts();
    return wui_tk_blend_channel_lut(fg, bg, alpha);
}

uint32_t wui_tk_blend_lum16_u32(uint32_t rgb) {
    srgb_ensure_luts();
    return (2126u * wui_tk_srgb_to_linear[(rgb >> 16) & 0xFFu] +
            7152u * wui_tk_srgb_to_linear[(rgb >> 8) & 0xFFu] +
             722u * wui_tk_srgb_to_linear[rgb & 0xFFu] + 5000u) / 10000u;
}

uint8_t wui_tk_blend_correct_coverage_u8(int32_t fg_l, int32_t bg_l, uint8_t alpha) {
    int32_t diff = fg_l - bg_l;
    if (diff > -66 && diff < 66) {
        return alpha;
    }
    srgb_ensure_luts();
    return srgb_coverage_raw(wui_tk_srgb_from_linear[fg_l],
                             wui_tk_srgb_from_linear[bg_l], alpha);
}

uint8_t wui_tk_blend_correct_channel_u8(int32_t fg_c, int32_t bg_c, uint8_t cov) {
    if (!cov || cov == 255u) {
        return cov;
    }
    if (fg_c == bg_c) {
        return cov;
    }
    srgb_ensure_luts();
    int32_t fg_l = wui_tk_srgb_to_linear[fg_c & 0xFF];
    int32_t bg_l = wui_tk_srgb_to_linear[bg_c & 0xFF];
    int32_t diff = fg_l - bg_l;
    if (diff > -66 && diff < 66) {
        return cov;
    }
    return srgb_coverage_raw(fg_c & 0xFF, bg_c & 0xFF, cov);
}

uint32_t wui_tk_blend_subpx_u32(
    uint32_t fg, uint32_t bg, uint8_t subpx_r, uint8_t subpx_g, uint8_t subpx_b) {
    if (!subpx_r && !subpx_g && !subpx_b) {
        return bg;
    }
    uint8_t fg_r = (uint8_t)((fg >> 16) & 0xFFu);
    uint8_t fg_g = (uint8_t)((fg >> 8) & 0xFFu);
    uint8_t fg_b = (uint8_t)(fg & 0xFFu);
    uint8_t bg_r = (uint8_t)((bg >> 16) & 0xFFu);
    uint8_t bg_g = (uint8_t)((bg >> 8) & 0xFFu);
    uint8_t bg_b = (uint8_t)(bg & 0xFFu);

    uint8_t ar = wui_tk_blend_correct_channel_u8((int32_t)fg_r, (int32_t)bg_r, subpx_r);
    uint8_t ag = wui_tk_blend_correct_channel_u8((int32_t)fg_g, (int32_t)bg_g, subpx_g);
    uint8_t ab = wui_tk_blend_correct_channel_u8((int32_t)fg_b, (int32_t)bg_b, subpx_b);

    uint32_t r = wui_tk_blend_channel_lut(fg_r, bg_r, ar);
    uint32_t g = wui_tk_blend_channel_lut(fg_g, bg_g, ag);
    uint32_t b = wui_tk_blend_channel_lut(fg_b, bg_b, ab);

    uint32_t out_a = wui_tk_blend_out_alpha(
        bg >> 24, wui_tk_blend_max3(subpx_r, subpx_g, subpx_b));
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

uint32_t wui_tk_blend_px_lum_u32(
    uint32_t fg, uint32_t bg, int32_t fg_l, int32_t bg_l, uint8_t alpha) {
    if (!alpha) {
        return bg;
    }
    if (alpha == 255u) {
        return fg;
    }
    alpha = wui_tk_blend_correct_coverage_u8(fg_l, bg_l, alpha);
    if (!alpha) {
        return bg;
    }
    if (alpha == 255u) {
        return fg;
    }
    uint32_t r = wui_tk_blend_channel_lut((uint8_t)((fg >> 16) & 0xFFu), (uint8_t)((bg >> 16) & 0xFFu), alpha);
    uint32_t g = wui_tk_blend_channel_lut((uint8_t)((fg >> 8) & 0xFFu), (uint8_t)((bg >> 8) & 0xFFu), alpha);
    uint32_t b = wui_tk_blend_channel_lut((uint8_t)(fg & 0xFFu), (uint8_t)(bg & 0xFFu), alpha);
    uint32_t out_a = wui_tk_blend_out_alpha(bg >> 24, alpha);
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

uint32_t wui_tk_blend_px_u32(uint32_t fg, uint32_t bg, uint8_t alpha) {
    return wui_tk_blend_px_lum_u32(
        fg, bg, (int32_t)wui_tk_blend_lum16_u32(fg), (int32_t)wui_tk_blend_lum16_u32(bg), alpha);
}
