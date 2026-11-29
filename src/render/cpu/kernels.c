/* Out-of-line SIMD kernel dispatch table wrappers. */

#include "render/cpu/kernels.h"

#define WUI_TK_KERNEL_WRAPPERS(sfx, level, target)                                           \
    target static WUI_TK_NOINLINE void fill_##sfx(uint32_t *dst, int n, uint32_t color) {    \
        wui_tk_kernel_fill(level, dst, n, color);                                            \
    }                                                                                        \
    target static WUI_TK_NOINLINE void blit_tile_##sfx(                                      \
        uint32_t *dst, size_t stride, const uint32_t *tile, int cw, int ch) {                \
        wui_tk_kernel_blit_tile(level, dst, stride, tile, cw, ch);                           \
    }                                                                                        \
    target static WUI_TK_NOINLINE void compose_alpha_lut_##sfx(                              \
        uint32_t *dst, const uint8_t *cov, int n, const uint32_t *lut256) {                  \
        wui_tk_kernel_compose_alpha_lut(level, dst, cov, n, lut256);                         \
    }                                                                                        \
    target static WUI_TK_NOINLINE void compose_subpx_lut_##sfx(                              \
        uint32_t *dst, const uint8_t *cov, int n,                                            \
        const struct wui_tk_subpx_lut *lut, uint32_t bg) {                                   \
        wui_tk_kernel_compose_subpx_lut(level, dst, cov, n, lut, bg);                        \
    }                                                                                        \
    target static WUI_TK_NOINLINE void compose_color_##sfx(                                  \
        uint32_t *dst, const uint32_t *premul, int n, bool faint) {                          \
        wui_tk_kernel_compose_color(level, dst, premul, n, faint);                           \
    }                                                                                        \
    target static WUI_TK_NOINLINE void blend_any_##sfx(                                      \
        uint32_t *dst, const uint8_t *cov, int n, uint32_t fg) {                             \
        wui_tk_kernel_blend_any(level, dst, cov, n, fg);                                     \
    }                                                                                        \
    target static WUI_TK_NOINLINE void blend_any_subpx_##sfx(                                \
        uint32_t *dst, const uint8_t *cov, int n, uint32_t fg) {                             \
        wui_tk_kernel_blend_any_subpx(level, dst, cov, n, fg);                               \
    }                                                                                        \
    target static WUI_TK_NOINLINE void blend_rect_##sfx(                                     \
        uint32_t *dst, int n, uint32_t color, uint8_t a) {                                   \
        wui_tk_kernel_blend_rect(level, dst, n, color, a);                                   \
    }                                                                                        \
    static const struct wui_tk_render_kernels kernels_##sfx = {                              \
        .fill = fill_##sfx,                                                                  \
        .blit_tile = blit_tile_##sfx,                                                        \
        .compose_alpha_lut = compose_alpha_lut_##sfx,                                        \
        .compose_subpx_lut = compose_subpx_lut_##sfx,                                        \
        .compose_color = compose_color_##sfx,                                                \
        .blend_any = blend_any_##sfx,                                                        \
        .blend_any_subpx = blend_any_subpx_##sfx,                                            \
        .blend_rect = blend_rect_##sfx,                                                      \
        .isa = level,                                                                        \
    };

#define WUI_TK_NO_TARGET

WUI_TK_KERNEL_WRAPPERS(scalar, WUI_TK_ISA_SCALAR, WUI_TK_NO_TARGET)
#if defined(WUI_TK_KERNEL_X86)
WUI_TK_KERNEL_WRAPPERS(avx2, WUI_TK_ISA_AVX2, WUI_TK_TARGET_AVX2)
WUI_TK_KERNEL_WRAPPERS(avx512, WUI_TK_ISA_AVX512, WUI_TK_TARGET_AVX512)
#endif
#if defined(WUI_TK_KERNEL_NEON)
WUI_TK_KERNEL_WRAPPERS(neon, WUI_TK_ISA_NEON, WUI_TK_NO_TARGET)
#endif

const struct wui_tk_render_kernels *wui_tk_render_kernels_for(int isa) {
    switch (isa) {
#if defined(WUI_TK_KERNEL_X86)
    case WUI_TK_ISA_AVX512:
        return &kernels_avx512;
    case WUI_TK_ISA_AVX2:
        return &kernels_avx2;
#endif
#if defined(WUI_TK_KERNEL_NEON)
    case WUI_TK_ISA_NEON:
        return &kernels_neon;
#endif
    default:
        return &kernels_scalar;
    }
}
