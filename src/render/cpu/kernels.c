/* Out-of-line SIMD kernel dispatch table wrappers. */

#include "render/cpu/kernels.h"

#if defined(WUI_TK_KERNEL_NEON)
/* Exact ceiling reciprocals ceil(2^24 / a) for a in [1, 255]; index 0 is unused. */
const uint32_t wui_tk_premul_recip24[256] = {
    0u, 16777216u, 8388608u, 5592406u, 4194304u, 3355444u, 2796203u, 2396746u,
    2097152u, 1864136u, 1677722u, 1525202u, 1398102u, 1290556u, 1198373u, 1118482u,
    1048576u, 986896u, 932068u, 883012u, 838861u, 798916u, 762601u, 729445u,
    699051u, 671089u, 645278u, 621379u, 599187u, 578525u, 559241u, 541201u,
    524288u, 508401u, 493448u, 479350u, 466034u, 453439u, 441506u, 430186u,
    419431u, 409201u, 399458u, 390168u, 381301u, 372828u, 364723u, 356963u,
    349526u, 342393u, 335545u, 328966u, 322639u, 316552u, 310690u, 305041u,
    299594u, 294338u, 289263u, 284360u, 279621u, 275037u, 270601u, 266306u,
    262144u, 258112u, 254201u, 250407u, 246724u, 243149u, 239675u, 236299u,
    233017u, 229825u, 226720u, 223697u, 220753u, 217886u, 215093u, 212370u,
    209716u, 207127u, 204601u, 202136u, 199729u, 197380u, 195084u, 192842u,
    190651u, 188509u, 186414u, 184366u, 182362u, 180401u, 178482u, 176603u,
    174763u, 172961u, 171197u, 169467u, 167773u, 166112u, 164483u, 162886u,
    161320u, 159784u, 158276u, 156797u, 155345u, 153920u, 152521u, 151147u,
    149797u, 148471u, 147169u, 145889u, 144632u, 143396u, 142180u, 140986u,
    139811u, 138655u, 137519u, 136401u, 135301u, 134218u, 133153u, 132105u,
    131072u, 130056u, 129056u, 128071u, 127101u, 126145u, 125204u, 124276u,
    123362u, 122462u, 121575u, 120700u, 119838u, 118988u, 118150u, 117324u,
    116509u, 115705u, 114913u, 114131u, 113360u, 112599u, 111849u, 111108u,
    110377u, 109656u, 108943u, 108241u, 107547u, 106862u, 106185u, 105518u,
    104858u, 104207u, 103564u, 102928u, 102301u, 101681u, 101068u, 100463u,
    99865u, 99274u, 98690u, 98113u, 97542u, 96979u, 96421u, 95870u,
    95326u, 94787u, 94255u, 93728u, 93207u, 92692u, 92183u, 91679u,
    91181u, 90688u, 90201u, 89718u, 89241u, 88769u, 88302u, 87839u,
    87382u, 86929u, 86481u, 86038u, 85599u, 85164u, 84734u, 84308u,
    83887u, 83469u, 83056u, 82647u, 82242u, 81841u, 81443u, 81050u,
    80660u, 80274u, 79892u, 79513u, 79138u, 78767u, 78399u, 78034u,
    77673u, 77315u, 76960u, 76609u, 76261u, 75916u, 75574u, 75235u,
    74899u, 74566u, 74236u, 73909u, 73585u, 73263u, 72945u, 72629u,
    72316u, 72006u, 71698u, 71393u, 71090u, 70790u, 70493u, 70198u,
    69906u, 69616u, 69328u, 69043u, 68760u, 68479u, 68201u, 67924u,
    67651u, 67379u, 67109u, 66842u, 66577u, 66314u, 66053u, 65794u,
};
#endif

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
