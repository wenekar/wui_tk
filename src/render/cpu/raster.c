/* Internal two-pass CPU grid row rasterizer adapted from wsap-framework. */

#include "render/cpu/raster.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "base/spi/compiler.h"

#include "render/cpu/cell_cache.h"
#include "render/cpu/decor.h"
#include "render/cpu/isa.h"
#include "render/cpu/kernels.h"
#include "render/cpu/pair_lut.h"
#include "render/internal/grid_walk.h"
#include "font/spi/cell.h"
#include "wui_tk/geom.h"
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define L0_ID_BITS \
    ((uint64_t)(WUI_TK_CELL_CACHE_L0_CPS - 1) | ((uint64_t)WUI_TK_FONT_STYLE_VARIANT_MASK << 32))

#define COV_CHUNK 256

enum glyph_kind {
    KIND_ALPHA = WUI_TK_RASTER_SPILL_ALPHA,
    KIND_SUBPX = WUI_TK_RASTER_SPILL_SUBPX,
    KIND_COLOR = WUI_TK_RASTER_SPILL_COLOR,
};

struct ink {
    int lo, hi;
    int y0, y1;
    enum glyph_kind kind;
};

#define SUBPX_CH_SETS 64u
#define SUBPX_CH_WAYS 4u

struct wui_tk_subpx_ch_cache {
    uint32_t tags[SUBPX_CH_SETS][SUBPX_CH_WAYS];
    uint8_t next[SUBPX_CH_SETS];
    uint8_t tbl[SUBPX_CH_SETS][SUBPX_CH_WAYS][256];
};

static inline uint32_t subpx_ch_tag(unsigned fg_c, unsigned bg_c) {
    return ((fg_c << 8) | bg_c) + 1u;
}

static WUI_TK_NOINLINE void subpx_ch_fill_scalar(uint8_t out[256], unsigned fg_c, unsigned bg_c) {
    wui_tk_blend_build_subpx_channel_u8_raw(out, fg_c, bg_c);
}

#if defined(WUI_TK_KERNEL_X86)
WUI_TK_TARGET_AVX2
static WUI_TK_NOINLINE void subpx_ch_fill_avx2(uint8_t out[256], unsigned fg_c, unsigned bg_c) {
    if (fg_c == bg_c) {
        memset(out, (int)bg_c, 256u);
        return;
    }
    int fg_l = wui_tk_srgb_to_linear[fg_c];
    int bg_l = wui_tk_srgb_to_linear[bg_c];
    int diff = fg_l - bg_l;
    const __m256i lfg_v = WUI_TK_V8(fg_l);
    const __m256i lbg_v = WUI_TK_V8(bg_l);
    const __m256i c255 = WUI_TK_V8(255);
    const __m256i step = WUI_TK_V8(8);
    const __m256i shuf = _mm256_setr_epi8(
        0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    __m256i c = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
    if (diff > -66 && diff < 66) {
        for (int base = 0; base < 256; base += 8, c = _mm256_add_epi32(c, step)) {
            __m256i res = wui_tk_avx2_channel(lfg_v, lbg_v, c, _mm256_sub_epi32(c255, c), 8);
            __m256i p = _mm256_shuffle_epi8(res, shuf);
            uint32_t lo = (uint32_t)_mm_cvtsi128_si32(_mm256_castsi256_si128(p));
            uint32_t hi = (uint32_t)_mm_cvtsi128_si32(_mm256_extracti128_si256(p, 1));
            memcpy(out + base, &lo, 4);
            memcpy(out + base + 4, &hi, 4);
        }
        out[0] = (uint8_t)bg_c;
        out[255] = (uint8_t)fg_c;
        return;
    }
    const __m256i fg_sv = WUI_TK_V8(fg_c);
    const __m256i bg_sv = WUI_TK_V8(bg_c);
    for (int base = 0; base < 256; base += 8, c = _mm256_add_epi32(c, step)) {
        __m256i a = wui_tk_avx2_coverage(fg_sv, lfg_v, bg_sv, lbg_v, c, 8);
        __m256i res = wui_tk_avx2_channel(lfg_v, lbg_v, a, _mm256_sub_epi32(c255, a), 8);
        __m256i p = _mm256_shuffle_epi8(res, shuf);
        uint32_t lo = (uint32_t)_mm_cvtsi128_si32(_mm256_castsi256_si128(p));
        uint32_t hi = (uint32_t)_mm_cvtsi128_si32(_mm256_extracti128_si256(p, 1));
        memcpy(out + base, &lo, 4);
        memcpy(out + base + 4, &hi, 4);
    }
    out[0] = (uint8_t)bg_c;
    out[255] = (uint8_t)fg_c;
}

WUI_TK_TARGET_AVX512
static WUI_TK_NOINLINE void subpx_ch_fill_avx512(uint8_t out[256], unsigned fg_c, unsigned bg_c) {
    if (fg_c == bg_c) {
        memset(out, (int)bg_c, 256u);
        return;
    }
    int fg_l = wui_tk_srgb_to_linear[fg_c];
    int bg_l = wui_tk_srgb_to_linear[bg_c];
    int diff = fg_l - bg_l;
    const __m512i lfg_v = WUI_TK_V16(fg_l);
    const __m512i lbg_v = WUI_TK_V16(bg_l);
    const __m512i c255 = WUI_TK_V16(255);
    const __m512i step = WUI_TK_V16(16);
    __m512i c = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    if (diff > -66 && diff < 66) {
        for (int base = 0; base < 256; base += 16, c = _mm512_add_epi32(c, step)) {
            __m512i res = wui_tk_avx512_channel(lfg_v, lbg_v, c, _mm512_sub_epi32(c255, c), 16);
            _mm_storeu_si128((__m128i *)(out + base), _mm512_cvtepi32_epi8(res));
        }
        out[0] = (uint8_t)bg_c;
        out[255] = (uint8_t)fg_c;
        return;
    }
    struct wui_tk_avx512_lin lin;
    wui_tk_avx512_lin_load(&lin);
    const __m512i fg_sv = WUI_TK_V16(fg_c);
    const __m512i bg_sv = WUI_TK_V16(bg_c);
    for (int base = 0; base < 256; base += 16, c = _mm512_add_epi32(c, step)) {
        __m512i a = wui_tk_avx512_coverage(&lin, fg_sv, lfg_v, bg_sv, lbg_v, c, 16);
        __m512i res = wui_tk_avx512_channel(lfg_v, lbg_v, a, _mm512_sub_epi32(c255, a), 16);
        _mm_storeu_si128((__m128i *)(out + base), _mm512_cvtepi32_epi8(res));
    }
    out[0] = (uint8_t)bg_c;
    out[255] = (uint8_t)fg_c;
}
#endif

#if defined(WUI_TK_KERNEL_NEON)
static WUI_TK_NOINLINE void subpx_ch_fill_neon(uint8_t out[256], unsigned fg_c, unsigned bg_c) {
    if (fg_c == bg_c) {
        memset(out, (int)bg_c, 256u);
        return;
    }
    uint32_t fg_l = wui_tk_srgb_to_linear[fg_c];
    uint32_t bg_l = wui_tk_srgb_to_linear[bg_c];
    int diff = (int)fg_l - (int)bg_l;
    uint32_t adiff = (uint32_t)(diff > 0 ? diff : -diff);
    bool far = adiff >= 66u;
    uint32_t half = adiff >> 1;
    uint64_t inv = far ? wui_tk_blend_inv_u40(adiff) : 0u;
    static const uint32_t init_c[4] = { 0u, 1u, 2u, 3u };
    uint32x4_t c = vld1q_u32(init_c);
    uint32x4_t step = vdupq_n_u32(4u);
    for (int base = 0; base < 256; base += 4, c = vaddq_u32(c, step)) {
        uint32x4_t res = wui_tk_subpx_ch_4_neon(
            fg_c, fg_l, bg_c, bg_l, diff, half, inv, far, c);
        out[base] = (uint8_t)vgetq_lane_u32(res, 0);
        out[base + 1] = (uint8_t)vgetq_lane_u32(res, 1);
        out[base + 2] = (uint8_t)vgetq_lane_u32(res, 2);
        out[base + 3] = (uint8_t)vgetq_lane_u32(res, 3);
    }
    out[0] = (uint8_t)bg_c;
    out[255] = (uint8_t)fg_c;
}
#endif

#if defined(WUI_TK_KERNEL_X86)
WUI_TK_TARGET_AVX2
static inline __m256i mul_inv_u40_avx2(__m256i num, __m256i inv_lo, __m256i inv_hi) {
    __m256i pe = _mm256_add_epi64(
        _mm256_mul_epu32(num, inv_lo),
        _mm256_slli_epi64(_mm256_mul_epu32(num, inv_hi), 32));
    __m256i num_odd = _mm256_srli_epi64(num, 32);
    __m256i po = _mm256_add_epi64(
        _mm256_mul_epu32(num_odd, inv_lo),
        _mm256_slli_epi64(_mm256_mul_epu32(num_odd, inv_hi), 32));
    return _mm256_blend_epi32(_mm256_srli_epi64(pe, 40), _mm256_srli_epi64(po, 8), 0xAA);
}

WUI_TK_TARGET_AVX2
static void blend_const_bg_avx2_rows(
    uint32_t *dst, size_t ds, uint8_t *const *alpha_rows, const uint8_t *single_cov,
    int y0, int y1, int lo, int n, const struct wui_tk_blend_pair_ctx *ctx, bool faint) {
    if (ctx->bg_a != 255u) {
        for (int y = y0; y < y1; y++, dst += ds) {
            const uint8_t *cov = single_cov ? single_cov : (alpha_rows[y] + lo);
            wui_tk_blend_const_bg_scalar(dst, cov, n, ctx, faint);
        }
        return;
    }
    if (ctx->fg == ctx->bg) {
        return;
    }
    const __m256i zero = _mm256_setzero_si256();
    const __m256i v1 = WUI_TK_V8(1);
    const __m256i v127 = WUI_TK_V8(127);
    const __m256i v255 = WUI_TK_V8(255);
    const __m256i vff00 = WUI_TK_V8((int)0xFF000000u);
    const __m256i vfg = WUI_TK_V8((int)ctx->fg);
    const __m256i vlfg_r = WUI_TK_V8((int)ctx->lfg_r);
    const __m256i vlfg_g = WUI_TK_V8((int)ctx->lfg_g);
    const __m256i vlfg_b = WUI_TK_V8((int)ctx->lfg_b);
    const __m256i vlbg_r = WUI_TK_V8((int)ctx->lbg_r);
    const __m256i vlbg_g = WUI_TK_V8((int)ctx->lbg_g);
    const __m256i vlbg_b = WUI_TK_V8((int)ctx->lbg_b);
    const __m256i vfg_s = WUI_TK_V8(ctx->fg_s);
    const __m256i vbg_s = WUI_TK_V8(ctx->bg_s);
    const __m256i vbg_l = WUI_TK_V8(ctx->bg_l);
    const __m256i vhalf = WUI_TK_V8((int)ctx->half);
    const __m256i vinv_lo = _mm256_set1_epi64x((long long)(uint32_t)ctx->inv);
    const __m256i vinv_hi = _mm256_set1_epi64x((long long)(uint32_t)(ctx->inv >> 32));
    const bool need_corr = ctx->need_corr;
    const bool diff_pos = ctx->diff > 0;

    for (int y = y0; y < y1; y++, dst += ds) {
        const uint8_t *cov = single_cov ? single_cov : (alpha_rows[y] + lo);
        int i = 0;
        for (; i < n; i += 8) {
            int m = n - i < 8 ? n - i : 8;
            uint64_t w64 = 0u;
            memcpy(&w64, cov + i, (size_t)m);
            if (!w64) {
                continue;
            }
            __m256i a = _mm256_cvtepu8_epi32(_mm_cvtsi64_si128((int64_t)w64));
            if (faint) {
                a = _mm256_srli_epi32(_mm256_add_epi32(a, v1), 1);
            }
            __m256i act = _mm256_cmpgt_epi32(a, zero);
            __m256i ca = a;
            if (need_corr) {
                __m256i ia0 = _mm256_sub_epi32(v255, a);
                __m256i mix = _mm256_add_epi32(
                    _mm256_mullo_epi32(vfg_s, a), _mm256_mullo_epi32(vbg_s, ia0));
                __m256i idx = _mm256_srli_epi32(
                    _mm256_add_epi32(_mm256_add_epi32(mix, v1), _mm256_srli_epi32(mix, 8)), 8);
                __m256i f = _mm256_sub_epi32(mix, _mm256_sub_epi32(_mm256_slli_epi32(idx, 8), idx));
                __m256i lohi = wui_tk_avx2_lin_pair(idx, m);
                __m256i llo = _mm256_and_si256(lohi, WUI_TK_V8(0xFFFF));
                __m256i lhi = _mm256_srli_epi32(lohi, 16);
                __m256i delta = _mm256_mullo_epi32(_mm256_sub_epi32(lhi, llo), f);
                __m256i blend_l = _mm256_add_epi32(llo, wui_tk_avx2_div255_wide(delta));
                __m256i adiff_bl = diff_pos
                    ? _mm256_sub_epi32(blend_l, vbg_l)
                    : _mm256_sub_epi32(vbg_l, blend_l);
                __m256i num = _mm256_add_epi32(
                    _mm256_sub_epi32(_mm256_slli_epi32(adiff_bl, 8), adiff_bl), vhalf);
                __m256i c = _mm256_min_epu32(mul_inv_u40_avx2(num, vinv_lo, vinv_hi), v255);
                ca = _mm256_blendv_epi8(c, v255, _mm256_cmpeq_epi32(a, v255));
                act = _mm256_and_si256(act, _mm256_cmpgt_epi32(ca, zero));
                if (_mm256_testz_si256(act, act)) {
                    continue;
                }
            }
            __m256i ia = _mm256_sub_epi32(v255, ca);
            __m256i dr = wui_tk_avx2_div255_wide(_mm256_add_epi32(
                _mm256_add_epi32(_mm256_mullo_epi32(vlfg_r, ca), _mm256_mullo_epi32(vlbg_r, ia)), v127));
            __m256i dg = wui_tk_avx2_div255_wide(_mm256_add_epi32(
                _mm256_add_epi32(_mm256_mullo_epi32(vlfg_g, ca), _mm256_mullo_epi32(vlbg_g, ia)), v127));
            __m256i db = wui_tk_avx2_div255_wide(_mm256_add_epi32(
                _mm256_add_epi32(_mm256_mullo_epi32(vlfg_b, ca), _mm256_mullo_epi32(vlbg_b, ia)), v127));
            __m256i r = wui_tk_avx2_enc(dr, m);
            __m256i g = wui_tk_avx2_enc(dg, m);
            __m256i b = wui_tk_avx2_enc(db, m);
            __m256i px = _mm256_or_si256(
                vff00, _mm256_or_si256(_mm256_slli_epi32(r, 16),
                                       _mm256_or_si256(_mm256_slli_epi32(g, 8), b)));
            px = _mm256_blendv_epi8(px, vfg, _mm256_cmpeq_epi32(ca, v255));
            if (m == 8) {
                _mm256_maskstore_epi32((int *)(dst + i), act, px);
            } else {
                uint32_t out[8], mask_w[8];
                _mm256_storeu_si256((__m256i *)out, px);
                _mm256_storeu_si256((__m256i *)mask_w, act);
                for (int j = 0; j < m; j++) {
                    if (mask_w[j]) {
                        dst[i + j] = out[j];
                    }
                }
            }
        }
    }
}

WUI_TK_TARGET_AVX512
static inline __m512i mul_inv_u40_avx512(__m512i num, __m512i inv_lo, __m512i inv_hi) {
    __m512i pe = _mm512_add_epi64(
        _mm512_mul_epu32(num, inv_lo),
        _mm512_slli_epi64(_mm512_mul_epu32(num, inv_hi), 32));
    __m512i num_odd = _mm512_srli_epi64(num, 32);
    __m512i po = _mm512_add_epi64(
        _mm512_mul_epu32(num_odd, inv_lo),
        _mm512_slli_epi64(_mm512_mul_epu32(num_odd, inv_hi), 32));
    return _mm512_mask_blend_epi32(
        (__mmask16)0xAAAAu, _mm512_srli_epi64(pe, 40), _mm512_srli_epi64(po, 8));
}

WUI_TK_TARGET_AVX512
static void blend_const_bg_avx512_rows(
    uint32_t *dst, size_t ds, uint8_t *const *alpha_rows, const uint8_t *single_cov,
    int y0, int y1, int lo, int n, const struct wui_tk_blend_pair_ctx *ctx, bool faint) {
    if (ctx->bg_a != 255u) {
        for (int y = y0; y < y1; y++, dst += ds) {
            const uint8_t *cov = single_cov ? single_cov : (alpha_rows[y] + lo);
            wui_tk_blend_const_bg_scalar(dst, cov, n, ctx, faint);
        }
        return;
    }
    if (ctx->fg == ctx->bg) {
        return;
    }
    const __m512i v1 = WUI_TK_V16(1);
    const __m512i v127 = WUI_TK_V16(127);
    const __m512i v255 = WUI_TK_V16(255);
    const __m512i vffff = WUI_TK_V16(0xFFFF);
    const __m512i vff00 = WUI_TK_V16((int)0xFF000000u);
    const __m512i vfg = WUI_TK_V16((int)ctx->fg);
    const __m512i vlfg_r = WUI_TK_V16((int)ctx->lfg_r);
    const __m512i vlfg_g = WUI_TK_V16((int)ctx->lfg_g);
    const __m512i vlfg_b = WUI_TK_V16((int)ctx->lfg_b);
    const __m512i vlbg_r = WUI_TK_V16((int)ctx->lbg_r);
    const __m512i vlbg_g = WUI_TK_V16((int)ctx->lbg_g);
    const __m512i vlbg_b = WUI_TK_V16((int)ctx->lbg_b);
    const __m512i vfg_s = WUI_TK_V16(ctx->fg_s);
    const __m512i vbg_s = WUI_TK_V16(ctx->bg_s);
    const __m512i vbg_l = WUI_TK_V16(ctx->bg_l);
    const __m512i vhalf = WUI_TK_V16((int)ctx->half);
    const __m512i vinv_lo = _mm512_set1_epi64((long long)(uint32_t)ctx->inv);
    const __m512i vinv_hi = _mm512_set1_epi64((long long)(uint32_t)(ctx->inv >> 32));
    const bool need_corr = ctx->need_corr;
    const bool diff_pos = ctx->diff > 0;
    struct wui_tk_avx512_lin lin;
    if (need_corr) {
        wui_tk_avx512_lin_load(&lin);
    }

    for (int y = y0; y < y1; y++, dst += ds) {
        const uint8_t *cov = single_cov ? single_cov : (alpha_rows[y] + lo);
        for (int i = 0; i < n; i += 16) {
            int m = n - i < 16 ? n - i : 16;
            __m128i cb;
            if (m <= 8) {
                uint64_t w64 = 0u;
                memcpy(&w64, cov + i, (size_t)m);
                if (!w64) {
                    continue;
                }
                cb = _mm_cvtsi64_si128((int64_t)w64);
            } else if (m == 16) {
                cb = _mm_loadu_si128((const __m128i *)(const void *)(cov + i));
                if (_mm_testz_si128(cb, cb)) {
                    continue;
                }
            } else {
                uint8_t pad[16] = {0};
                memcpy(pad, cov + i, (size_t)m);
                cb = _mm_loadu_si128((const __m128i *)(const void *)pad);
                if (_mm_testz_si128(cb, cb)) {
                    continue;
                }
            }
            __m512i a = _mm512_cvtepu8_epi32(cb);
            if (faint) {
                a = _mm512_srli_epi32(_mm512_add_epi32(a, v1), 1);
            }
            __mmask16 act = _mm512_test_epi32_mask(a, a);
            __m512i ca = a;
            if (need_corr) {
                __m512i ia0 = _mm512_sub_epi32(v255, a);
                __m512i mix = _mm512_add_epi32(
                    _mm512_mullo_epi32(vfg_s, a), _mm512_mullo_epi32(vbg_s, ia0));
                __m512i idx = _mm512_srli_epi32(
                    _mm512_add_epi32(_mm512_add_epi32(mix, v1), _mm512_srli_epi32(mix, 8)), 8);
                __m512i f = _mm512_sub_epi32(mix, _mm512_sub_epi32(_mm512_slli_epi32(idx, 8), idx));
                __m512i lohi = wui_tk_avx512_lin16(
                    &lin, _mm512_or_si512(idx, _mm512_slli_epi32(_mm512_add_epi32(idx, v1), 16)));
                __m512i llo = _mm512_and_si512(lohi, vffff);
                __m512i lhi = _mm512_srli_epi32(lohi, 16);
                __m512i delta = _mm512_mullo_epi32(_mm512_sub_epi32(lhi, llo), f);
                __m512i blend_l = _mm512_add_epi32(llo, wui_tk_avx512_div255_wide(delta));
                __m512i adiff_bl = diff_pos
                    ? _mm512_sub_epi32(blend_l, vbg_l)
                    : _mm512_sub_epi32(vbg_l, blend_l);
                __m512i num = _mm512_add_epi32(
                    _mm512_sub_epi32(_mm512_slli_epi32(adiff_bl, 8), adiff_bl), vhalf);
                __m512i c = _mm512_min_epu32(mul_inv_u40_avx512(num, vinv_lo, vinv_hi), v255);
                ca = _mm512_mask_mov_epi32(c, _mm512_cmpeq_epi32_mask(a, v255), v255);
                act = _mm512_kand(act, _mm512_test_epi32_mask(ca, ca));
                if (!act) {
                    continue;
                }
            }
            __m512i ia = _mm512_sub_epi32(v255, ca);
            /* wui_tk_avx512_div255_wide matches (t * 0x808081) >> 31 over [0, 65535*255+127]. */
            __m512i dr = wui_tk_avx512_div255_wide(_mm512_add_epi32(
                _mm512_add_epi32(_mm512_mullo_epi32(vlfg_r, ca), _mm512_mullo_epi32(vlbg_r, ia)), v127));
            __m512i dg = wui_tk_avx512_div255_wide(_mm512_add_epi32(
                _mm512_add_epi32(_mm512_mullo_epi32(vlfg_g, ca), _mm512_mullo_epi32(vlbg_g, ia)), v127));
            __m512i db = wui_tk_avx512_div255_wide(_mm512_add_epi32(
                _mm512_add_epi32(_mm512_mullo_epi32(vlfg_b, ca), _mm512_mullo_epi32(vlbg_b, ia)), v127));
            __m512i r = wui_tk_avx512_enc(dr, m);
            __m512i g = wui_tk_avx512_enc(dg, m);
            __m512i b = wui_tk_avx512_enc(db, m);
            __m512i px = _mm512_or_si512(
                vff00, _mm512_or_si512(_mm512_slli_epi32(r, 16),
                                       _mm512_or_si512(_mm512_slli_epi32(g, 8), b)));
            px = _mm512_mask_mov_epi32(px, _mm512_cmpeq_epi32_mask(ca, v255), vfg);
            _mm512_mask_storeu_epi32(dst + i, act, px);
        }
    }
}
#endif

static inline void subpx_ch_fill(int isa, uint8_t out[256], unsigned fg_c, unsigned bg_c) {
#if defined(WUI_TK_KERNEL_X86)
    if (isa == WUI_TK_ISA_AVX512) {
        subpx_ch_fill_avx512(out, fg_c, bg_c);
        return;
    }
    if (isa == WUI_TK_ISA_AVX2) {
        subpx_ch_fill_avx2(out, fg_c, bg_c);
        return;
    }
#elif defined(WUI_TK_KERNEL_NEON)
    if (isa == WUI_TK_ISA_NEON) {
        subpx_ch_fill_neon(out, fg_c, bg_c);
        return;
    }
#endif
    (void)isa;
    subpx_ch_fill_scalar(out, fg_c, bg_c);
}

static inline const uint8_t *subpx_ch_get(
    int isa, struct wui_tk_subpx_ch_cache *cache, unsigned fg_c, unsigned bg_c,
    uint32_t pin0, uint32_t pin1) {
    uint32_t key = (fg_c << 8) | bg_c;
    uint32_t tag = key + 1u;
    unsigned set = ((key * 40503u) >> 10) & (SUBPX_CH_SETS - 1u);
    uint32_t *tags = cache->tags[set];
    for (unsigned w = 0u; w < SUBPX_CH_WAYS; w++) {
        if (tags[w] == tag) {
            return cache->tbl[set][w];
        }
    }
    /* Four ways with pinned tags guarantee R, G, and B never evict each other
     * even when all three channel pairs hash to the same set. */
    uint8_t way = cache->next[set];
    while ((pin0 && tags[way] == pin0) || (pin1 && tags[way] == pin1)) {
        way = (uint8_t)((way + 1u) & (SUBPX_CH_WAYS - 1u));
    }
    cache->next[set] = (uint8_t)((way + 1u) & (SUBPX_CH_WAYS - 1u));
    tags[way] = tag;
    subpx_ch_fill(isa, cache->tbl[set][way], fg_c, bg_c);
    return cache->tbl[set][way];
}

static inline bool subpx_ch_resolve(
    int isa, struct wui_tk_raster_worker *w, uint32_t fg, uint32_t bg,
    const uint8_t **out_r, const uint8_t **out_g, const uint8_t **out_b) {
    struct wui_tk_subpx_ch_cache *cache = w->subpx_ch;
    if (!cache) {
        cache = (struct wui_tk_subpx_ch_cache *)calloc(1, sizeof(*cache));
        if (!cache) {
            return false;
        }
        w->subpx_ch = cache;
    }
    wui_tk_srgb_ensure_luts();
    unsigned fr = (fg >> 16) & 0xFFu, fg_g = (fg >> 8) & 0xFFu, fb = fg & 0xFFu;
    unsigned br = (bg >> 16) & 0xFFu, bg_g = (bg >> 8) & 0xFFu, bb = bg & 0xFFu;
    uint32_t tr_tag = subpx_ch_tag(fr, br);
    uint32_t tg_tag = subpx_ch_tag(fg_g, bg_g);
    *out_r = subpx_ch_get(isa, cache, fr, br, 0u, 0u);
    *out_g = subpx_ch_get(isa, cache, fg_g, bg_g, tr_tag, 0u);
    *out_b = subpx_ch_get(isa, cache, fb, bb, tr_tag, tg_tag);
    return true;
}

static inline void compose_subpx_ch_row(
    uint32_t *dst, const uint8_t *cov, int n,
    const uint8_t *tr, const uint8_t *tg, const uint8_t *tb, uint32_t bg, bool faint) {
    unsigned bg_a = bg >> 24;
    if (bg_a == 255u) {
        if (!faint) {
            int i = 0;
            for (; i + 4 <= n; i += 4, cov += 12) {
                dst[i] = 0xFF000000u | ((uint32_t)tr[cov[0]] << 16) |
                         ((uint32_t)tg[cov[1]] << 8) | tb[cov[2]];
                dst[i + 1] = 0xFF000000u | ((uint32_t)tr[cov[3]] << 16) |
                             ((uint32_t)tg[cov[4]] << 8) | tb[cov[5]];
                dst[i + 2] = 0xFF000000u | ((uint32_t)tr[cov[6]] << 16) |
                             ((uint32_t)tg[cov[7]] << 8) | tb[cov[8]];
                dst[i + 3] = 0xFF000000u | ((uint32_t)tr[cov[9]] << 16) |
                             ((uint32_t)tg[cov[10]] << 8) | tb[cov[11]];
            }
            for (; i < n; i++, cov += 3) {
                dst[i] = 0xFF000000u | ((uint32_t)tr[cov[0]] << 16) |
                         ((uint32_t)tg[cov[1]] << 8) | tb[cov[2]];
            }
            return;
        }
        for (int i = 0; i < n; i++, cov += 3) {
            dst[i] = 0xFF000000u | ((uint32_t)tr[(cov[0] + 1u) >> 1] << 16) |
                     ((uint32_t)tg[(cov[1] + 1u) >> 1] << 8) | tb[(cov[2] + 1u) >> 1];
        }
        return;
    }
    if (!faint) {
        for (int i = 0; i < n; i++, cov += 3) {
            unsigned sr = cov[0], sg = cov[1], sb = cov[2];
            unsigned oa = wui_tk_blend_out_alpha(bg_a, wui_tk_blend_max3(sr, sg, sb));
            dst[i] = (oa << 24) | ((uint32_t)tr[sr] << 16) | ((uint32_t)tg[sg] << 8) | tb[sb];
        }
        return;
    }
    for (int i = 0; i < n; i++, cov += 3) {
        unsigned sr = (cov[0] + 1u) >> 1;
        unsigned sg = (cov[1] + 1u) >> 1;
        unsigned sb = (cov[2] + 1u) >> 1;
        unsigned oa = wui_tk_blend_out_alpha(bg_a, wui_tk_blend_max3(sr, sg, sb));
        dst[i] = (oa << 24) | ((uint32_t)tr[sr] << 16) | ((uint32_t)tg[sg] << 8) | tb[sb];
    }
}

struct row_ctx {
    struct wui_tk_raster_worker *w;
    wui_tk_font_instance *font;
    uint32_t *row;
    size_t stride;
    uint64_t font_version;
    struct wui_tk_cell_class *klass;
    struct wui_tk_cell_cache_worker *cache;
    const struct wui_tk_cell_l0 *l0;
    const struct wui_tk_decor_set *decor;

    int cw, ch;
    int cell_w;
    wui_tk_grid_line_size line_size;
    int x0, x1;
    int area, width;
    int reach;
    int run_x0, run_x1;
    uint32_t run_bg;
    uint32_t l0_fg, l0_bg;
    uint32_t margin;
    uint32_t cursor;
    const uint32_t *batch_ptrs[8];
    int batch_x0;
    int batch_k;

    _Alignas(64) uint8_t tmp[3 * COV_CHUNK];
    bool double_w;
    bool preserve_background;
};

WUI_TK_STATIC_ASSERT(offsetof(struct row_ctx, tmp) % 64 == 0,
                     "row_ctx tmp buffer aligns on a 64-byte boundary");

static inline int glyph_rows(const wui_tk_glyph *g, int ch) {
    int rows = g->height ? (int)g->height : ch;
    return rows < ch ? rows : ch;
}

static inline WUI_TK_ALWAYS_INLINE struct ink glyph_ink(const wui_tk_glyph *g, int ch) {
    struct ink k = { .lo = INT_MAX, .hi = INT_MIN };
    if (!g || !g->width || !g->row_masks || (g->has_color && !g->color)) {
        return (struct ink){0};
    }
    k.kind = g->has_color ? KIND_COLOR
           : (g->has_subpx_ink && g->subpx) ? KIND_SUBPX
           : KIND_ALPHA;
    int rows = glyph_rows(g, ch);
    int words = (int)g->mask_words;
    int y0 = -1, y1 = 0;
    if (words == 1) {
        uint64_t any = 0;
        for (int y = 0; y < rows; y++) {
            uint64_t m = g->row_masks[y];
            if (!m) {
                continue;
            }
            if (y0 < 0) {
                y0 = y;
            }
            y1 = y + 1;
            any |= m;
        }
        if (any) {
            k.lo = wui_tk_trailing_zeros64(any);
            k.hi = 64 - wui_tk_leading_zeros64(any);
        }
    } else {
        for (int y = 0; y < rows; y++) {
            const uint64_t *m = wui_tk_glyph_mask(g, y);
            bool inked = false;
            for (int i = 0; i < words; i++) {
                if (!m[i]) {
                    continue;
                }
                inked = true;
                int lo = i * 64 + wui_tk_trailing_zeros64(m[i]);
                int hi = i * 64 + 64 - wui_tk_leading_zeros64(m[i]);
                if (lo < k.lo) {
                    k.lo = lo;
                }
                if (hi > k.hi) {
                    k.hi = hi;
                }
            }
            if (!inked) {
                continue;
            }
            if (y0 < 0) {
                y0 = y;
            }
            y1 = y + 1;
        }
    }
    if (y0 < 0) {
        return (struct ink){0};
    }
    if (k.hi > (int)g->width) {
        k.hi = (int)g->width;
    }
    if (k.lo >= k.hi) {
        return (struct ink){0};
    }
    k.y0 = y0;
    k.y1 = y1;
    return k;
}

typedef void (*run_fill_fn)(const struct row_ctx *c, int a, int b, uint32_t bg);

static inline WUI_TK_ALWAYS_INLINE void run_fill_short_scalar(
    uint32_t *p, size_t stride, int n, int ch, uint32_t bg) {
    for (int y = 0; y < ch; y++, p += stride) {
        for (int i = 0; i < n; i++) {
            p[i] = bg;
        }
    }
}

#if defined(WUI_TK_KERNEL_X86)
WUI_TK_TARGET_AVX2
static inline void run_fill_short_avx2(
    uint32_t *p, size_t stride, int n, int ch, uint32_t bg) {
    if (n == 8) {
        __m256i v = WUI_TK_V8(bg);
        for (int y = 0; y < ch; y++, p += stride) {
            _mm256_storeu_si256((__m256i *)p, v);
        }
        return;
    }
    if (n > 8) {
        __m256i v = WUI_TK_V8(bg);
        int tail = n - 8;
        for (int y = 0; y < ch; y++, p += stride) {
            _mm256_storeu_si256((__m256i *)p, v);
            _mm256_storeu_si256((__m256i *)(p + tail), v);
        }
        return;
    }
    if (n >= 4) {
        __m128i v = WUI_TK_V4(bg);
        int tail = n - 4;
        for (int y = 0; y < ch; y++, p += stride) {
            _mm_storeu_si128((__m128i *)p, v);
            if (tail) {
                _mm_storeu_si128((__m128i *)(p + tail), v);
            }
        }
        return;
    }
    run_fill_short_scalar(p, stride, n, ch, bg);
}

WUI_TK_TARGET_AVX512
static inline void run_fill_short_avx512(
    uint32_t *p, size_t stride, int n, int ch, uint32_t bg) {
    if (n == 8) {
        __m256i v = WUI_TK_V8(bg);
        for (int y = 0; y < ch; y++, p += stride) {
            _mm256_storeu_si256((__m256i *)p, v);
        }
        return;
    }
    if (n == 16) {
        __m512i v = WUI_TK_V16(bg);
        for (int y = 0; y < ch; y++, p += stride) {
            _mm512_storeu_si512(p, v);
        }
        return;
    }
    if (n > 8) {
        __m256i v = WUI_TK_V8(bg);
        int tail = n - 8;
        for (int y = 0; y < ch; y++, p += stride) {
            _mm256_storeu_si256((__m256i *)p, v);
            _mm256_storeu_si256((__m256i *)(p + tail), v);
        }
        return;
    }
    if (n >= 4) {
        __m128i v = WUI_TK_V4(bg);
        int tail = n - 4;
        for (int y = 0; y < ch; y++, p += stride) {
            _mm_storeu_si128((__m128i *)p, v);
            if (tail) {
                _mm_storeu_si128((__m128i *)(p + tail), v);
            }
        }
        return;
    }
    run_fill_short_scalar(p, stride, n, ch, bg);
}
#endif

#if defined(WUI_TK_KERNEL_NEON)
static inline void run_fill_short_neon(
    uint32_t *p, size_t stride, int n, int ch, uint32_t bg) {
    if (n < 4) {
        run_fill_short_scalar(p, stride, n, ch, bg);
        return;
    }
    uint32x4_t v = vdupq_n_u32(bg);
    if (n == 8) {
        for (int y = 0; y < ch; y++, p += stride) {
            vst1q_u32(p, v);
            vst1q_u32(p + 4, v);
        }
        return;
    }
    if (n == 16) {
        for (int y = 0; y < ch; y++, p += stride) {
            vst1q_u32(p, v);
            vst1q_u32(p + 4, v);
            vst1q_u32(p + 8, v);
            vst1q_u32(p + 12, v);
        }
        return;
    }
    if (n > 12) {
        int tail = n - 4;
        for (int y = 0; y < ch; y++, p += stride) {
            vst1q_u32(p, v);
            vst1q_u32(p + 4, v);
            vst1q_u32(p + 8, v);
            vst1q_u32(p + tail, v);
        }
        return;
    }
    if (n > 8) {
        int tail = n - 4;
        for (int y = 0; y < ch; y++, p += stride) {
            vst1q_u32(p, v);
            vst1q_u32(p + 4, v);
            vst1q_u32(p + tail, v);
        }
        return;
    }
    int tail = n - 4;
    for (int y = 0; y < ch; y++, p += stride) {
        vst1q_u32(p, v);
        if (tail) {
            vst1q_u32(p + tail, v);
        }
    }
}
#endif

static inline WUI_TK_ALWAYS_INLINE void run_fill_short(
    int isa, uint32_t *p, size_t stride, int n, int ch, uint32_t bg) {
#if defined(WUI_TK_KERNEL_X86)
    if (isa == WUI_TK_ISA_AVX512) {
        run_fill_short_avx512(p, stride, n, ch, bg);
        return;
    }
    if (isa == WUI_TK_ISA_AVX2) {
        run_fill_short_avx2(p, stride, n, ch, bg);
        return;
    }
#elif defined(WUI_TK_KERNEL_NEON)
    if (isa == WUI_TK_ISA_NEON) {
        run_fill_short_neon(p, stride, n, ch, bg);
        return;
    }
#endif
    (void)isa;
    run_fill_short_scalar(p, stride, n, ch, bg);
}

static inline WUI_TK_ALWAYS_INLINE void run_fill_body(
    int isa, const struct row_ctx *c, int a, int b, uint32_t bg) {
    uint32_t *p = c->row + a;
    int n = b - a;
    if (a == 0 && b == c->width && c->stride == (size_t)c->width) {
        wui_tk_kernel_fill(isa, p, c->ch * c->width, bg);
        return;
    }
    if (n <= 16) {
        run_fill_short(isa, p, c->stride, n, c->ch, bg);
        return;
    }
    size_t stride = c->stride;
    for (int y = 0; y < c->ch; y++, p += stride) {
        wui_tk_kernel_fill(isa, p, n, bg);
    }
}

static inline WUI_TK_ALWAYS_INLINE void run_flush(
    int isa, struct row_ctx *c, run_fill_fn fill) {
    if (c->run_x1 < 0) {
        return;
    }
    int a = wui_tk_max_i32(c->run_x0, c->x0);
    int b = wui_tk_min_i32(c->run_x1, c->x1);
    uint32_t bg = c->run_bg;
    c->run_x0 = c->run_x1 = -1;
    if (a < b) {
        int n = b - a;
        if (n <= 16) {
            run_fill_short(isa, c->row + a, c->stride, n, c->ch, bg);
        } else {
            fill(c, a, b, bg);
        }
    }
}

static inline WUI_TK_ALWAYS_INLINE void run_add(
    int isa, struct row_ctx *c, int x0, int x1, uint32_t bg, run_fill_fn fill) {
    if (c->preserve_background) {
        return;
    }
    if (c->run_x1 == x0 && c->run_bg == bg) {
        c->run_x1 = x1;
        return;
    }
    run_flush(isa, c, fill);
    c->run_x0 = x0;
    c->run_x1 = x1;
    c->run_bg = bg;
}

static inline WUI_TK_ALWAYS_INLINE void tile_blit(
    int isa, uint32_t *dst, size_t ds, const uint32_t *tile, int cw, int ch) {
    if (cw == 8) {
        int y = 0;
        const uint32_t *s = tile;
        for (; y + 2 <= ch; y += 2, dst += 2u * ds, s += 16u) {
            memcpy(dst, s, 32);
            memcpy(dst + ds, s + 8u, 32);
        }
        if (y < ch) {
            memcpy(dst, s, 32);
        }
        return;
    }
    if (cw > 8 && cw <= 16) {
        const uint32_t *s = tile;
        for (int y = 0; y < ch; y++, dst += ds, s += cw) {
            memcpy(dst, s, 32);
            memcpy(dst + cw - 8, s + cw - 8, 32);
        }
        return;
    }
    wui_tk_kernel_blit_tile(isa, dst, ds, tile, cw, ch);
}

#if defined(WUI_TK_KERNEL_X86)
WUI_TK_TARGET_AVX512
static inline void tile_blit_batch_8_avx512(
    uint32_t *dst, size_t ds, const uint32_t *const *ptrs, int k, int ch) {
    for (int y = 0; y < ch; y++, dst += ds) {
        size_t off = (size_t)y * 8u;
        int j = 0;
        for (; j + 2 <= k; j += 2) {
            __m256i a = _mm256_loadu_si256((const __m256i *)(ptrs[j] + off));
            __m256i b = _mm256_loadu_si256((const __m256i *)(ptrs[j + 1] + off));
            __m512i ab = _mm512_inserti64x4(_mm512_castsi256_si512(a), b, 1);
            _mm512_storeu_si512(dst + j * 8, ab);
        }
        if (j < k) {
            _mm256_storeu_si256((__m256i *)(dst + j * 8),
                                _mm256_loadu_si256((const __m256i *)(ptrs[j] + off)));
        }
    }
}

WUI_TK_TARGET_AVX2
static inline void tile_blit_batch_8_avx2(
    uint32_t *dst, size_t ds, const uint32_t *const *ptrs, int k, int ch) {
    for (int y = 0; y < ch; y++, dst += ds) {
        size_t off = (size_t)y * 8u;
        for (int j = 0; j < k; j++) {
            _mm256_storeu_si256((__m256i *)(dst + j * 8),
                                _mm256_loadu_si256((const __m256i *)(ptrs[j] + off)));
        }
    }
}

WUI_TK_TARGET_AVX512
static inline void tile_blit_batch_9_16_avx512(
    uint32_t *dst, size_t ds, const uint32_t *const *ptrs, int k, int cw, int ch) {
    if (cw == 16) {
        for (int y = 0; y < ch; y++, dst += ds) {
            size_t off = (size_t)y * 16u;
            for (int j = 0; j < k; j++) {
                _mm512_storeu_si512(dst + j * 16, _mm512_loadu_si512(ptrs[j] + off));
            }
        }
        return;
    }
    int tail = cw - 8;
    for (int y = 0; y < ch; y++, dst += ds) {
        size_t off = (size_t)y * (size_t)cw;
        uint32_t *d = dst;
        for (int j = 0; j < k; j++, d += cw) {
            const uint32_t *s = ptrs[j] + off;
            _mm256_storeu_si256((__m256i *)d, _mm256_loadu_si256((const __m256i *)s));
            _mm256_storeu_si256((__m256i *)(d + tail),
                                _mm256_loadu_si256((const __m256i *)(s + tail)));
        }
    }
}

WUI_TK_TARGET_AVX2
static inline void tile_blit_batch_9_16_avx2(
    uint32_t *dst, size_t ds, const uint32_t *const *ptrs, int k, int cw, int ch) {
    int tail = cw - 8;
    for (int y = 0; y < ch; y++, dst += ds) {
        size_t off = (size_t)y * (size_t)cw;
        uint32_t *d = dst;
        for (int j = 0; j < k; j++, d += cw) {
            const uint32_t *s = ptrs[j] + off;
            _mm256_storeu_si256((__m256i *)d, _mm256_loadu_si256((const __m256i *)s));
            _mm256_storeu_si256((__m256i *)(d + tail),
                                _mm256_loadu_si256((const __m256i *)(s + tail)));
        }
    }
}
#endif

#if defined(WUI_TK_KERNEL_NEON)
static inline void tile_blit_batch_8_neon(
    uint32_t *dst, size_t ds, const uint32_t *const *ptrs, int k, int ch) {
    if (k == 8) {
        const uint32_t *p0 = ptrs[0];
        const uint32_t *p1 = ptrs[1];
        const uint32_t *p2 = ptrs[2];
        const uint32_t *p3 = ptrs[3];
        const uint32_t *p4 = ptrs[4];
        const uint32_t *p5 = ptrs[5];
        const uint32_t *p6 = ptrs[6];
        const uint32_t *p7 = ptrs[7];
        for (int y = 0; y < ch; y++, dst += ds) {
            size_t off = (size_t)y * 8u;
            uint32x4_t a0 = vld1q_u32(p0 + off), b0 = vld1q_u32(p0 + off + 4);
            uint32x4_t a1 = vld1q_u32(p1 + off), b1 = vld1q_u32(p1 + off + 4);
            vst1q_u32(dst, a0);      vst1q_u32(dst + 4, b0);
            vst1q_u32(dst + 8, a1);  vst1q_u32(dst + 12, b1);
            uint32x4_t a2 = vld1q_u32(p2 + off), b2 = vld1q_u32(p2 + off + 4);
            uint32x4_t a3 = vld1q_u32(p3 + off), b3 = vld1q_u32(p3 + off + 4);
            vst1q_u32(dst + 16, a2); vst1q_u32(dst + 20, b2);
            vst1q_u32(dst + 24, a3); vst1q_u32(dst + 28, b3);
            uint32x4_t a4 = vld1q_u32(p4 + off), b4 = vld1q_u32(p4 + off + 4);
            uint32x4_t a5 = vld1q_u32(p5 + off), b5 = vld1q_u32(p5 + off + 4);
            vst1q_u32(dst + 32, a4); vst1q_u32(dst + 36, b4);
            vst1q_u32(dst + 40, a5); vst1q_u32(dst + 44, b5);
            uint32x4_t a6 = vld1q_u32(p6 + off), b6 = vld1q_u32(p6 + off + 4);
            uint32x4_t a7 = vld1q_u32(p7 + off), b7 = vld1q_u32(p7 + off + 4);
            vst1q_u32(dst + 48, a6); vst1q_u32(dst + 52, b6);
            vst1q_u32(dst + 56, a7); vst1q_u32(dst + 60, b7);
        }
        return;
    }
    for (int y = 0; y < ch; y++, dst += ds) {
        size_t off = (size_t)y * 8u;
        for (int j = 0; j < k; j++) {
            const uint32_t *s = ptrs[j] + off;
            uint32x4_t a = vld1q_u32(s);
            uint32x4_t b = vld1q_u32(s + 4);
            vst1q_u32(dst + j * 8, a);
            vst1q_u32(dst + j * 8 + 4, b);
        }
    }
}

static inline void tile_blit_batch_9_16_neon(
    uint32_t *dst, size_t ds, const uint32_t *const *ptrs, int k, int cw, int ch) {
    if (cw == 16) {
        if (k == 8) {
            const uint32_t *p0 = ptrs[0], *p1 = ptrs[1], *p2 = ptrs[2], *p3 = ptrs[3];
            const uint32_t *p4 = ptrs[4], *p5 = ptrs[5], *p6 = ptrs[6], *p7 = ptrs[7];
            for (int y = 0; y < ch; y++, dst += ds) {
                size_t off = (size_t)y * 16u;
                const uint32_t *sp[8] = {
                    p0 + off, p1 + off, p2 + off, p3 + off,
                    p4 + off, p5 + off, p6 + off, p7 + off
                };
                for (int j = 0; j < 8; j++) {
                    const uint32_t *s = sp[j];
                    uint32_t *d = dst + j * 16;
                    vst1q_u32(d, vld1q_u32(s));
                    vst1q_u32(d + 4, vld1q_u32(s + 4));
                    vst1q_u32(d + 8, vld1q_u32(s + 8));
                    vst1q_u32(d + 12, vld1q_u32(s + 12));
                }
            }
            return;
        }
        for (int y = 0; y < ch; y++, dst += ds) {
            size_t off = (size_t)y * 16u;
            for (int j = 0; j < k; j++) {
                const uint32_t *s = ptrs[j] + off;
                uint32_t *d = dst + j * 16;
                vst1q_u32(d, vld1q_u32(s));
                vst1q_u32(d + 4, vld1q_u32(s + 4));
                vst1q_u32(d + 8, vld1q_u32(s + 8));
                vst1q_u32(d + 12, vld1q_u32(s + 12));
            }
        }
        return;
    }
    int tail = cw - 4;
    if (cw <= 12) {
        if (k == 8) {
            const uint32_t *p0 = ptrs[0], *p1 = ptrs[1], *p2 = ptrs[2], *p3 = ptrs[3];
            const uint32_t *p4 = ptrs[4], *p5 = ptrs[5], *p6 = ptrs[6], *p7 = ptrs[7];
            for (int y = 0; y < ch; y++, dst += ds) {
                size_t off = (size_t)y * (size_t)cw;
                const uint32_t *sp[8] = {
                    p0 + off, p1 + off, p2 + off, p3 + off,
                    p4 + off, p5 + off, p6 + off, p7 + off
                };
                uint32_t *d = dst;
                for (int j = 0; j < 8; j++, d += cw) {
                    const uint32_t *s = sp[j];
                    uint32x4_t a = vld1q_u32(s);
                    uint32x4_t b = vld1q_u32(s + 4);
                    uint32x4_t c = vld1q_u32(s + tail);
                    vst1q_u32(d, a);
                    vst1q_u32(d + 4, b);
                    vst1q_u32(d + tail, c);
                }
            }
            return;
        }
        for (int y = 0; y < ch; y++, dst += ds) {
            size_t off = (size_t)y * (size_t)cw;
            uint32_t *d = dst;
            for (int j = 0; j < k; j++, d += cw) {
                const uint32_t *s = ptrs[j] + off;
                uint32x4_t a = vld1q_u32(s);
                uint32x4_t b = vld1q_u32(s + 4);
                uint32x4_t c = vld1q_u32(s + tail);
                vst1q_u32(d, a);
                vst1q_u32(d + 4, b);
                vst1q_u32(d + tail, c);
            }
        }
        return;
    }
    for (int y = 0; y < ch; y++, dst += ds) {
        size_t off = (size_t)y * (size_t)cw;
        uint32_t *d = dst;
        for (int j = 0; j < k; j++, d += cw) {
            const uint32_t *s = ptrs[j] + off;
            uint32x4_t a = vld1q_u32(s);
            uint32x4_t b = vld1q_u32(s + 4);
            uint32x4_t c = vld1q_u32(s + 8);
            uint32x4_t e = vld1q_u32(s + tail);
            vst1q_u32(d, a);
            vst1q_u32(d + 4, b);
            vst1q_u32(d + 8, c);
            vst1q_u32(d + tail, e);
        }
    }
}
#endif

static inline WUI_TK_ALWAYS_INLINE void tile_blit_batch_8(
    int isa, uint32_t *dst, size_t ds, const uint32_t *const *ptrs, int k, int ch) {
#if defined(WUI_TK_KERNEL_X86)
    if (isa == WUI_TK_ISA_AVX512) {
        tile_blit_batch_8_avx512(dst, ds, ptrs, k, ch);
        return;
    }
    if (isa == WUI_TK_ISA_AVX2) {
        tile_blit_batch_8_avx2(dst, ds, ptrs, k, ch);
        return;
    }
#elif defined(WUI_TK_KERNEL_NEON)
    if (isa == WUI_TK_ISA_NEON) {
        tile_blit_batch_8_neon(dst, ds, ptrs, k, ch);
        return;
    }
#endif
    (void)isa;
    for (int y = 0; y < ch; y++, dst += ds) {
        size_t off = (size_t)y * 8u;
        for (int j = 0; j < k; j++) {
            memcpy(dst + j * 8, ptrs[j] + off, 32);
        }
    }
}

static inline WUI_TK_ALWAYS_INLINE void tile_blit_batch_9_16(
    int isa, uint32_t *dst, size_t ds, const uint32_t *const *ptrs, int k, int cw, int ch) {
#if defined(WUI_TK_KERNEL_X86)
    if (isa == WUI_TK_ISA_AVX512) {
        tile_blit_batch_9_16_avx512(dst, ds, ptrs, k, cw, ch);
        return;
    }
    if (isa == WUI_TK_ISA_AVX2) {
        tile_blit_batch_9_16_avx2(dst, ds, ptrs, k, cw, ch);
        return;
    }
#elif defined(WUI_TK_KERNEL_NEON)
    if (isa == WUI_TK_ISA_NEON) {
        tile_blit_batch_9_16_neon(dst, ds, ptrs, k, cw, ch);
        return;
    }
#endif
    (void)isa;
    int tail = cw - 8;
    for (int y = 0; y < ch; y++, dst += ds) {
        size_t off = (size_t)y * (size_t)cw;
        uint32_t *d = dst;
        for (int j = 0; j < k; j++, d += cw) {
            const uint32_t *s = ptrs[j] + off;
            memcpy(d, s, 32);
            memcpy(d + tail, s + tail, 32);
        }
    }
}

static inline WUI_TK_ALWAYS_INLINE void tile_blit_batch_gen(
    uint32_t *dst, size_t ds, const uint32_t *const *ptrs, int k, int cw, int ch) {
    if (cw >= 4 && cw < 8) {
        int tail = cw - 4;
        for (int y = 0; y < ch; y++, dst += ds) {
            size_t off = (size_t)y * (size_t)cw;
            uint32_t *d = dst;
            for (int j = 0; j < k; j++, d += cw) {
                const uint32_t *s = ptrs[j] + off;
#if defined(WUI_TK_KERNEL_NEON)
                uint32x4_t a = vld1q_u32(s);
                uint32x4_t b = vld1q_u32(s + tail);
                vst1q_u32(d, a);
                vst1q_u32(d + tail, b);
#else
                memcpy(d, s, 16);
                memcpy(d + tail, s + tail, 16);
#endif
            }
        }
        return;
    }
    size_t row_bytes = (size_t)cw * sizeof(*dst);
    for (int y = 0; y < ch; y++, dst += ds) {
        size_t off = (size_t)y * (size_t)cw;
        uint32_t *d = dst;
        for (int j = 0; j < k; j++, d += cw) {
            memcpy(d, ptrs[j] + off, row_bytes);
        }
    }
}

static inline WUI_TK_ALWAYS_INLINE void batch_flush(int isa, struct row_ctx *c) {
    int k = c->batch_k;
    if (!k) {
        return;
    }
    c->batch_k = 0;
    uint32_t *dst = c->row + c->batch_x0;
    int cw = c->cw, ch = c->ch;
    if (k == 1) {
        tile_blit(isa, dst, c->stride, c->batch_ptrs[0], cw, ch);
    } else if (cw == 8) {
        tile_blit_batch_8(isa, dst, c->stride, c->batch_ptrs, k, ch);
    } else if (cw > 8 && cw <= 16) {
        tile_blit_batch_9_16(isa, dst, c->stride, c->batch_ptrs, k, cw, ch);
    } else {
        tile_blit_batch_gen(dst, c->stride, c->batch_ptrs, k, cw, ch);
    }
}

static inline WUI_TK_ALWAYS_INLINE void batch_add(
    int isa, struct row_ctx *c, int sx0, const uint32_t *tile) {
    if (c->batch_k > 0 && c->batch_x0 + c->batch_k * c->cw == sx0) {
        c->batch_ptrs[c->batch_k++] = tile;
        if (c->batch_k == 8) {
            batch_flush(isa, c);
        }
        return;
    }
    if (c->batch_k > 0) {
        batch_flush(isa, c);
    }
    c->batch_x0 = sx0;
    c->batch_ptrs[0] = tile;
    c->batch_k = 1;
}

static inline WUI_TK_ALWAYS_INLINE void put_tile_w(
    int isa, const struct row_ctx *c, int sx0, const uint32_t *tile, int w) {
    if (sx0 >= c->x0 && sx0 + w <= c->x1) {
        tile_blit(isa, c->row + sx0, c->stride, tile, w, c->ch);
        return;
    }
    int a = wui_tk_max_i32(sx0, c->x0);
    int b = wui_tk_min_i32(sx0 + w, c->x1);
    if (a >= b) {
        return;
    }
    for (int y = 0; y < c->ch; y++) {
        memcpy(c->row + (size_t)y * c->stride + a,
               tile + (size_t)y * (size_t)w + (a - sx0),
               (size_t)(b - a) * sizeof(*tile));
    }
}

static inline WUI_TK_ALWAYS_INLINE void put_tile(
    int isa, const struct row_ctx *c, int sx0, const uint32_t *tile) {
    put_tile_w(isa, c, sx0, tile, c->cw);
}

static inline uint8_t faint_cov(uint8_t c) {
    return (uint8_t)((c + 1u) >> 1);
}

static inline WUI_TK_ALWAYS_INLINE void blend_alpha_cov(
    int isa, uint8_t *tmp, uint32_t *dst, const uint8_t *cov, int n, uint32_t fg, bool faint) {
    if (!faint) {
        wui_tk_kernel_blend_any(isa, dst, cov, n, fg);
        return;
    }
    for (int i = 0; i < n; i += COV_CHUNK) {
        int m = wui_tk_min_i32(n - i, COV_CHUNK);
        for (int j = 0; j < m; j++) {
            tmp[j] = faint_cov(cov[i + j]);
        }
        wui_tk_kernel_blend_any(isa, dst + i, tmp, m, fg);
    }
}

static inline WUI_TK_ALWAYS_INLINE void blend_subpx_cov(
    int isa, uint8_t *tmp, uint32_t *dst, const uint8_t *cov, int n, uint32_t fg, bool faint) {
    if (!faint) {
        wui_tk_kernel_blend_any_subpx(isa, dst, cov, n, fg);
        return;
    }
    for (int i = 0; i < n; i += COV_CHUNK) {
        int m = wui_tk_min_i32(n - i, COV_CHUNK);
        for (int j = 0; j < 3 * m; j++) {
            tmp[j] = faint_cov(cov[3 * i + j]);
        }
        wui_tk_kernel_blend_any_subpx(isa, dst + i, tmp, m, fg);
    }
}

static inline WUI_TK_ALWAYS_INLINE void mask_blend(
    int isa, uint32_t *dst, size_t ds, const struct wui_tk_decor_mask *m,
    int cw, uint32_t color, bool faint) {
    if (m->y0 >= m->y1) {
        return;
    }
    if (m->solid && !faint) {
        for (int y = m->y0; y < m->y1; y++) {
            wui_tk_kernel_fill(isa, dst + (size_t)y * ds, cw, color);
        }
        return;
    }
    const uint8_t *cov = faint ? m->faint : m->cov;
    for (int y = m->y0; y < m->y1; y++) {
        wui_tk_kernel_blend_any(isa, dst + (size_t)y * ds, cov + (size_t)y * (size_t)cw, cw, color);
    }
}

static inline WUI_TK_ALWAYS_INLINE void mask_blend_scaled(
    int isa, uint32_t *dst, size_t ds, const struct wui_tk_decor_mask *m,
    int cw, int cell_w, int ch, uint32_t color, bool faint, bool double_h, int y_off) {
    for (int y = 0; y < ch; y++) {
        int my = double_h ? (y_off + y) / 2 : y;
        if (my < m->y0 || my >= m->y1) {
            continue;
        }
        if (m->solid && !faint) {
            wui_tk_kernel_fill(isa, dst + (size_t)y * ds, cell_w, color);
            continue;
        }
        const uint8_t *cov = faint ? m->faint : m->cov;
        const uint8_t *src_row = cov + (size_t)my * (size_t)cw;
        uint32_t *row_dst = dst + (size_t)y * ds;
        uint8_t cov_exp[256];
        int rem_dst = cell_w;
        for (int off = 0; off < cw && rem_dst > 0; off += 128) {
            int n = cw - off < 128 ? cw - off : 128;
            int out_n = 2 * n < rem_dst ? 2 * n : rem_dst;
            for (int i = 0; i < n; i++) {
                cov_exp[2 * i] = src_row[off + i];
                cov_exp[2 * i + 1] = src_row[off + i];
            }
            wui_tk_kernel_blend_any(isa, row_dst + 2 * off, cov_exp, out_n, color);
            rem_dst -= out_n;
        }
    }
}

typedef void (*compose_dw_fn)(
    struct row_ctx *c, uint32_t *dst, size_t ds,
    const wui_tk_grid_cell *cell, const wui_tk_glyph *g,
    const struct ink *ink, int half);

static inline WUI_TK_ALWAYS_INLINE void compose_single(
    int isa, struct row_ctx *c, uint32_t *dst, size_t ds,
    const wui_tk_grid_cell *cell, const wui_tk_glyph *g,
    const struct ink *ink, int half) {
    const int cw = c->cw, ch = c->ch;
    const uint32_t fg = cell->fg, bg = cell->bg;
    const bool preserve = c->preserve_background;
    const uint16_t fl = cell->flags;
    const uint32_t ul = (fl & WUI_TK_CELL_UL_COLOR) ? cell->ul : fg;
    const bool faint = (fl & WUI_TK_CELL_FAINT) != 0;
    if (!preserve) {
        if (ds == (size_t)cw) {
            wui_tk_kernel_fill(isa, dst, cw * ch, bg);
        } else if (cw <= 16) {
            run_fill_short(isa, dst, ds, cw, ch, bg);
        } else {
            uint32_t *p = dst;
            for (int y = 0; y < ch; y++, p += ds) {
                wui_tk_kernel_fill(isa, p, cw, bg);
            }
        }
    }

    if (ink->lo < ink->hi) {
        int ox = g->x_offset - half * cw;
        int lo = wui_tk_max_i32(ink->lo, -ox);
        int hi = wui_tk_min_i32(ink->hi, cw - ox);
        if (lo < hi) {
            int n = hi - lo;
            uint32_t *d = dst + (ox + lo) + (size_t)ink->y0 * ds;
            switch (ink->kind) {
            case KIND_ALPHA: {
                const uint32_t *lut = preserve
                    ? NULL
                    : wui_tk_pair_lut_alpha(&c->w->lut, fg, bg, faint);
                if (lut) {
                    for (int y = ink->y0; y < ink->y1; y++, d += ds) {
                        const uint8_t *cov = g->alpha[y] + lo;
#if defined(WUI_TK_KERNEL_NEON)
                        if (isa == WUI_TK_ISA_NEON) {
                            /* dst already holds bg == lut[0], so all-zero coverage words skip writes. */
                            int i = 0;
                            for (; i + 8 <= n; i += 8) {
                                uint64_t w64;
                                memcpy(&w64, cov + i, 8);
                                if (!w64) {
                                    continue;
                                }
                                uint32_t p0[4] = {
                                    lut[w64 & 255u],
                                    lut[(w64 >> 8) & 255u],
                                    lut[(w64 >> 16) & 255u],
                                    lut[(w64 >> 24) & 255u],
                                };
                                uint32_t p1[4] = {
                                    lut[(w64 >> 32) & 255u],
                                    lut[(w64 >> 40) & 255u],
                                    lut[(w64 >> 48) & 255u],
                                    lut[w64 >> 56],
                                };
                                vst1q_u32(d + i, vld1q_u32(p0));
                                vst1q_u32(d + i + 4, vld1q_u32(p1));
                            }
                            for (; i + 4 <= n; i += 4) {
                                uint32_t w32;
                                memcpy(&w32, cov + i, 4);
                                if (!w32) {
                                    continue;
                                }
                                uint32_t p[4] = {
                                    lut[w32 & 255u],
                                    lut[(w32 >> 8) & 255u],
                                    lut[(w32 >> 16) & 255u],
                                    lut[w32 >> 24],
                                };
                                vst1q_u32(d + i, vld1q_u32(p));
                            }
                            for (; i < n; i++) {
                                d[i] = lut[cov[i]];
                            }
                        } else
#endif
                        {
                            wui_tk_kernel_compose_alpha_lut(isa, d, cov, n, lut);
                        }
                    }
                } else if (!preserve) {
                    wui_tk_srgb_ensure_luts();
                    struct wui_tk_blend_pair_ctx pctx = {0};
                    wui_tk_blend_pair_init(&pctx, fg, bg);
#if defined(WUI_TK_KERNEL_NEON)
                    if (isa == WUI_TK_ISA_NEON) {
                        for (int y = ink->y0; y < ink->y1; y++, d += ds) {
                            wui_tk_blend_const_bg_neon(d, g->alpha[y] + lo, n, &pctx, faint);
                        }
                    } else
#elif defined(WUI_TK_KERNEL_X86)
                    if (isa == WUI_TK_ISA_AVX512) {
                        blend_const_bg_avx512_rows(
                            d, ds, g->alpha, NULL, ink->y0, ink->y1, lo, n, &pctx, faint);
                    } else if (isa == WUI_TK_ISA_AVX2) {
                        blend_const_bg_avx2_rows(
                            d, ds, g->alpha, NULL, ink->y0, ink->y1, lo, n, &pctx, faint);
                    } else
#endif
                    {
                        for (int y = ink->y0; y < ink->y1; y++, d += ds) {
                            wui_tk_blend_const_bg_scalar(d, g->alpha[y] + lo, n, &pctx, faint);
                        }
                    }
                } else {
                    for (int y = ink->y0; y < ink->y1; y++, d += ds) {
                        blend_alpha_cov(isa, c->tmp, d, g->alpha[y] + lo, n, fg, faint);
                    }
                }
                break;
            }
            case KIND_SUBPX: {
                const uint8_t *tr, *tg, *tb;
                if (!preserve && subpx_ch_resolve(isa, c->w, fg, bg, &tr, &tg, &tb)) {
                    for (int y = ink->y0; y < ink->y1; y++, d += ds) {
                        compose_subpx_ch_row(
                            d, g->subpx[y] + (size_t)lo * 3u, n, tr, tg, tb, bg, faint);
                    }
                } else {
                    for (int y = ink->y0; y < ink->y1; y++, d += ds) {
                        blend_subpx_cov(
                            isa, c->tmp, d, g->subpx[y] + (size_t)lo * 3u, n, fg, faint);
                    }
                }
                break;
            }
            case KIND_COLOR:
                for (int y = ink->y0; y < ink->y1; y++, d += ds) {
                    wui_tk_kernel_compose_color(
                        isa, d, g->color + (size_t)y * (size_t)g->width + lo, n, faint);
                }
                break;
            }
        }
    }

    const struct wui_tk_decor_set *dc = c->decor;
    if (!dc || !(fl & (WUI_TK_CELL_DECOR_MASK | WUI_TK_CELL_CURSOR_MASK))) {
        return;
    }
    unsigned underline = (unsigned)wui_tk_grid_cell_underline(fl);
    if (underline && underline < WUI_TK_DECOR_UNDERLINE_KINDS) {
        mask_blend(isa, dst, ds, &dc->underline[underline], cw, ul, faint);
    }
    if (fl & WUI_TK_CELL_STRIKE) {
        mask_blend(isa, dst, ds, &dc->strike, cw, fg, faint);
    }
    if (fl & WUI_TK_CELL_OVERLINE) {
        mask_blend(isa, dst, ds, &dc->overline, cw, fg, faint);
    }
    if (fl & WUI_TK_CELL_CURSOR_BAR) {
        mask_blend(isa, dst, ds, &dc->cursor_bar, cw, c->cursor, false);
    }
    if (fl & WUI_TK_CELL_CURSOR_UNDERLINE) {
        mask_blend(isa, dst, ds, &dc->cursor_underline, cw, c->cursor, false);
    }
}

static inline WUI_TK_ALWAYS_INLINE void compose_double_w_body(
    int isa, struct row_ctx *c, uint32_t *dst, size_t ds,
    const wui_tk_grid_cell *cell, const wui_tk_glyph *g,
    const struct ink *ink, int half) {
    const int cw = c->cw, ch = c->ch;
    const int cell_w = c->cell_w;
    const uint32_t fg = cell->fg, bg = cell->bg;
    const bool preserve = c->preserve_background;
    const uint16_t fl = cell->flags;
    const uint32_t ul = (fl & WUI_TK_CELL_UL_COLOR) ? cell->ul : fg;
    const bool faint = (fl & WUI_TK_CELL_FAINT) != 0;
    if (!preserve) {
        if (ds == (size_t)cell_w) {
            wui_tk_kernel_fill(isa, dst, cell_w * ch, bg);
        } else {
            uint32_t *p = dst;
            for (int y = 0; y < ch; y++, p += ds) {
                wui_tk_kernel_fill(isa, p, cell_w, bg);
            }
        }
    }

    bool double_h = (c->line_size == WUI_TK_LINE_DOUBLE_TOP ||
                     c->line_size == WUI_TK_LINE_DOUBLE_BOTTOM);
    int y_off = (c->line_size == WUI_TK_LINE_DOUBLE_BOTTOM) ? ch : 0;
    int g_rows = g ? glyph_rows(g, ch) : 0;

    if (ink->lo < ink->hi) {
        int ox = (g->x_offset - half * cw) * 2;
        int lo = wui_tk_max_i32(ink->lo, ox < 0 ? (-ox + 1) / 2 : 0);
        int hi = wui_tk_min_i32(ink->hi, (cell_w - ox) / 2);
        if (lo < hi) {
            int n = hi - lo;
            int sx0 = ox + 2 * lo;
            uint32_t *d = dst + sx0;
            const uint32_t *lut = (!preserve && ink->kind == KIND_ALPHA)
                ? wui_tk_pair_lut_alpha(&c->w->lut, fg, bg, faint)
                : NULL;
            struct wui_tk_blend_pair_ctx pctx = {0};
            bool use_const_bg = !preserve && !lut && ink->kind == KIND_ALPHA;
            if (use_const_bg) {
                wui_tk_srgb_ensure_luts();
                wui_tk_blend_pair_init(&pctx, fg, bg);
            }
            const uint8_t *tr = NULL, *tg = NULL, *tb = NULL;
            bool have_subpx_ch = (!preserve && ink->kind == KIND_SUBPX) &&
                                 subpx_ch_resolve(isa, c->w, fg, bg, &tr, &tg, &tb);
            uint8_t a_exp[256];
            uint8_t s_exp[768];
            uint32_t c_exp[256];
            for (int y = 0; y < ch; y++) {
                int gy = double_h ? (y_off + y) / 2 : y;
                if (gy < ink->y0 || gy >= ink->y1 || gy >= g_rows) {
                    continue;
                }
                uint32_t *row_dst = d + (size_t)y * ds;
                switch (ink->kind) {
                case KIND_ALPHA: {
                    const uint8_t *a_row = g->alpha[gy] + lo;
                    for (int off = 0; off < n; off += 128) {
                        const uint8_t *a = a_row + off;
                        uint32_t *dst_chunk = row_dst + 2 * off;
                        int m = n - off < 128 ? n - off : 128;
                        for (int i = 0; i < m; i++) {
                            a_exp[2 * i] = a[i];
                            a_exp[2 * i + 1] = a[i];
                        }
                        if (lut) {
                            wui_tk_kernel_compose_alpha_lut(isa, dst_chunk, a_exp, 2 * m, lut);
                        } else if (use_const_bg) {
#if defined(WUI_TK_KERNEL_NEON)
                            if (isa == WUI_TK_ISA_NEON) {
                                wui_tk_blend_const_bg_neon(dst_chunk, a_exp, 2 * m, &pctx, faint);
                            } else
#elif defined(WUI_TK_KERNEL_X86)
                            if (isa == WUI_TK_ISA_AVX512) {
                                blend_const_bg_avx512_rows(
                                    dst_chunk, 0u, NULL, a_exp, 0, 1, 0, 2 * m, &pctx, faint);
                            } else if (isa == WUI_TK_ISA_AVX2) {
                                blend_const_bg_avx2_rows(
                                    dst_chunk, 0u, NULL, a_exp, 0, 1, 0, 2 * m, &pctx, faint);
                            } else
#endif
                            {
                                wui_tk_blend_const_bg_scalar(dst_chunk, a_exp, 2 * m, &pctx, faint);
                            }
                        } else {
                            blend_alpha_cov(isa, c->tmp, dst_chunk, a_exp, 2 * m, fg, faint);
                        }
                    }
                    break;
                }
                case KIND_SUBPX: {
                    const uint8_t *s_row = g->subpx[gy] + (size_t)lo * 3u;
                    for (int off = 0; off < n; off += 128) {
                        const uint8_t *s = s_row + (size_t)off * 3u;
                        uint32_t *dst_chunk = row_dst + 2 * off;
                        int m = n - off < 128 ? n - off : 128;
                        for (int i = 0; i < m; i++) {
                            s_exp[6 * i + 0] = s[3 * i + 0];
                            s_exp[6 * i + 1] = s[3 * i + 1];
                            s_exp[6 * i + 2] = s[3 * i + 2];
                            s_exp[6 * i + 3] = s[3 * i + 0];
                            s_exp[6 * i + 4] = s[3 * i + 1];
                            s_exp[6 * i + 5] = s[3 * i + 2];
                        }
                        if (have_subpx_ch) {
                            compose_subpx_ch_row(dst_chunk, s_exp, 2 * m, tr, tg, tb, bg, faint);
                        } else {
                            blend_subpx_cov(isa, c->tmp, dst_chunk, s_exp, 2 * m, fg, faint);
                        }
                    }
                    break;
                }
                case KIND_COLOR: {
                    const uint32_t *c_row = g->color + (size_t)gy * (size_t)g->width + lo;
                    for (int off = 0; off < n; off += 128) {
                        const uint32_t *cpx = c_row + off;
                        uint32_t *dst_chunk = row_dst + 2 * off;
                        int m = n - off < 128 ? n - off : 128;
                        for (int i = 0; i < m; i++) {
                            c_exp[2 * i] = cpx[i];
                            c_exp[2 * i + 1] = cpx[i];
                        }
                        wui_tk_kernel_compose_color(isa, dst_chunk, c_exp, 2 * m, faint);
                    }
                    break;
                }
                }
            }
        }
    }

    const struct wui_tk_decor_set *dc = c->decor;
    if (!dc || !(fl & (WUI_TK_CELL_DECOR_MASK | WUI_TK_CELL_CURSOR_MASK))) {
        return;
    }
    unsigned underline = (unsigned)wui_tk_grid_cell_underline(fl);
    if (underline && underline < WUI_TK_DECOR_UNDERLINE_KINDS) {
        mask_blend_scaled(isa, dst, ds, &dc->underline[underline], cw, cell_w, ch, ul, faint,
                          double_h, y_off);
    }
    if (fl & WUI_TK_CELL_STRIKE) {
        mask_blend_scaled(isa, dst, ds, &dc->strike, cw, cell_w, ch, fg, faint, double_h, y_off);
    }
    if (fl & WUI_TK_CELL_OVERLINE) {
        mask_blend_scaled(isa, dst, ds, &dc->overline, cw, cell_w, ch, fg, faint, double_h, y_off);
    }
    if (fl & WUI_TK_CELL_CURSOR_BAR) {
        mask_blend_scaled(isa, dst, ds, &dc->cursor_bar, cw, cell_w, ch, c->cursor, false,
                          double_h, y_off);
    }
    if (fl & WUI_TK_CELL_CURSOR_UNDERLINE) {
        mask_blend_scaled(isa, dst, ds, &dc->cursor_underline, cw, cell_w, ch, c->cursor, false,
                          double_h, y_off);
    }
}

static bool spill_grow(struct wui_tk_raster_spill_list *l, int cap, size_t size) {
    if (cap > l->cap) {
        struct wui_tk_raster_spill *items =
            (struct wui_tk_raster_spill *)realloc(l->items, (size_t)cap * sizeof(*items));
        if (!items) {
            return false;
        }
        l->items = items;
        l->cap = cap;
    }
    if (size > l->size) {
        uint8_t *cov = (uint8_t *)realloc(l->cov, size);
        if (!cov) {
            return false;
        }
        l->cov = cov;
        l->size = size;
    }
    return true;
}

static bool spill_room(struct wui_tk_raster_spill_list *l, size_t bytes) {
    if (l->n < l->cap && bytes <= l->size) {
        return true;
    }
    int cap = l->n < l->cap ? l->cap : (l->cap ? 2 * l->cap : 64);
    size_t size = l->size ? l->size : 4096u;
    while (size < bytes) {
        size *= 2u;
    }
    return spill_grow(l, cap, size);
}

static void spill_add(
    struct row_ctx *c, const wui_tk_glyph *g, const struct ink *ink,
    uint32_t fg, bool faint, int gx0, int a, int b) {
    a = wui_tk_max_i32(wui_tk_max_i32(a, 0), c->x0);
    b = wui_tk_min_i32(wui_tk_min_i32(b, c->area), c->x1);
    if (a >= b) {
        return;
    }
    int n = b - a;
    int gx = a - gx0;
    int sy0 = ink->y0, sy1 = ink->y1;
    if (g->mask_words == 1 && gx >= 0 && gx + n <= 64) {
        uint64_t smask = (n == 64 ? ~UINT64_C(0) : ((UINT64_C(1) << n) - 1u)) << gx;
        while (sy0 < sy1 && !(g->row_masks[sy0] & smask)) {
            sy0++;
        }
        while (sy1 > sy0 && !(g->row_masks[sy1 - 1] & smask)) {
            sy1--;
        }
        if (sy0 >= sy1) {
            return;
        }
    }
    struct wui_tk_raster_spill_list *l = &c->w->spill;
    size_t bpp = ink->kind == KIND_COLOR ? 4u : (ink->kind == KIND_SUBPX ? 3u : 1u);
    size_t row_bytes = (size_t)n * bpp;
    size_t off = (l->used + 3u) & ~(size_t)3u;
    size_t end = off + row_bytes * (size_t)(sy1 - sy0);
    if (!spill_room(l, end)) {
        return;
    }
    uint8_t *dst = l->cov + off;
    switch (ink->kind) {
    case KIND_ALPHA:
        if (faint) {
            for (int y = sy0; y < sy1; y++, dst += row_bytes) {
                const uint8_t *s = g->alpha[y] + gx;
                for (int i = 0; i < n; i++) {
                    dst[i] = faint_cov(s[i]);
                }
            }
        } else if (n == 1) {
            for (int y = sy0; y < sy1; y++, dst++) {
                dst[0] = g->alpha[y][gx];
            }
        } else if (n == 2) {
            for (int y = sy0; y < sy1; y++, dst += 2) {
                memcpy(dst, g->alpha[y] + gx, 2);
            }
        } else if (n == 3) {
            for (int y = sy0; y < sy1; y++, dst += 3) {
                const uint8_t *s = g->alpha[y] + gx;
                memcpy(dst, s, 2);
                dst[2] = s[2];
            }
        } else if (n == 4) {
            for (int y = sy0; y < sy1; y++, dst += 4) {
                memcpy(dst, g->alpha[y] + gx, 4);
            }
        } else {
            for (int y = sy0; y < sy1; y++, dst += row_bytes) {
                memcpy(dst, g->alpha[y] + gx, row_bytes);
            }
        }
        break;
    case KIND_SUBPX:
        if (faint) {
            int nb = 3 * n;
            for (int y = sy0; y < sy1; y++, dst += row_bytes) {
                const uint8_t *s = g->subpx[y] + (size_t)gx * 3u;
                for (int i = 0; i < nb; i++) {
                    dst[i] = faint_cov(s[i]);
                }
            }
        } else if (n == 1) {
            size_t goff = (size_t)gx * 3u;
            for (int y = sy0; y < sy1; y++, dst += 3) {
                const uint8_t *s = g->subpx[y] + goff;
                dst[0] = s[0];
                dst[1] = s[1];
                dst[2] = s[2];
            }
        } else if (n == 2) {
            size_t goff = (size_t)gx * 3u;
            for (int y = sy0; y < sy1; y++, dst += 6) {
                const uint8_t *s = g->subpx[y] + goff;
                memcpy(dst, s, 4);
                memcpy(dst + 4, s + 4, 2);
            }
        } else if (n == 3) {
            size_t goff = (size_t)gx * 3u;
            for (int y = sy0; y < sy1; y++, dst += 9) {
                const uint8_t *s = g->subpx[y] + goff;
                memcpy(dst, s, 8);
                dst[8] = s[8];
            }
        } else if (n == 4) {
            size_t goff = (size_t)gx * 3u;
            for (int y = sy0; y < sy1; y++, dst += 12) {
                memcpy(dst, g->subpx[y] + goff, 12);
            }
        } else {
            size_t goff = (size_t)gx * 3u;
            for (int y = sy0; y < sy1; y++, dst += row_bytes) {
                memcpy(dst, g->subpx[y] + goff, row_bytes);
            }
        }
        break;
    case KIND_COLOR:
        if (n == 1) {
            for (int y = sy0; y < sy1; y++, dst += 4) {
                memcpy(dst, g->color + (size_t)y * (size_t)g->width + gx, 4);
            }
        } else if (n == 2) {
            for (int y = sy0; y < sy1; y++, dst += 8) {
                memcpy(dst, g->color + (size_t)y * (size_t)g->width + gx, 8);
            }
        } else {
            for (int y = sy0; y < sy1; y++, dst += row_bytes) {
                memcpy(dst, g->color + (size_t)y * (size_t)g->width + gx, row_bytes);
            }
        }
        break;
    }
    l->items[l->n++] = (struct wui_tk_raster_spill){
        .offset = off,
        .x0 = a,
        .x1 = b,
        .y0 = sy0,
        .y1 = sy1,
        .fg = fg,
        .kind = (uint8_t)ink->kind,
        .faint = faint,
    };
    l->used = end;
}

struct overhang {
    int left, right;
};

static inline WUI_TK_ALWAYS_INLINE struct overhang cell_overhang(
    const wui_tk_glyph *g, const struct ink *ink, uint16_t flags, int half, int cw) {
    struct overhang o = {0};
    if (ink->lo >= ink->hi) {
        return o;
    }
    int ox = g->x_offset - half * cw;
    int lo = ox + ink->lo, hi = ox + ink->hi;
    if (!half && lo < 0) {
        o.left = -lo;
    }
    if ((half || !(flags & WUI_TK_CELL_WIDE)) && hi > cw) {
        o.right = hi - cw;
    }
    return o;
}

static inline WUI_TK_ALWAYS_INLINE void cell_spill(
    struct row_ctx *c, int sx0, const wui_tk_grid_cell *cell,
    const wui_tk_glyph *g, const struct ink *ink, int half, struct overhang o) {
    int r = wui_tk_max_i32(o.left, o.right);
    if (r > c->reach) {
        c->reach = r;
    }
    if (!r) {
        return;
    }
    bool faint = (cell->flags & WUI_TK_CELL_FAINT) != 0;
    int gx0 = sx0 + g->x_offset - half * c->cw;
    if (o.left) {
        spill_add(c, g, ink, cell->fg, faint, gx0, sx0 - o.left, sx0);
    }
    if (o.right) {
        spill_add(c, g, ink, cell->fg, faint, gx0, sx0 + c->cw, sx0 + c->cw + o.right);
    }
}

static inline WUI_TK_ALWAYS_INLINE void spill_blend(int isa, const struct row_ctx *c) {
    const struct wui_tk_raster_spill_list *l = &c->w->spill;
    for (int i = 0; i < l->n; i++) {
        const struct wui_tk_raster_spill *s = &l->items[i];
        int n = s->x1 - s->x0;
        const uint8_t *cov = l->cov + s->offset;
        uint32_t *d = c->row + (size_t)s->y0 * c->stride + s->x0;
        if (s->kind == WUI_TK_RASTER_SPILL_ALPHA) {
            /* Faint coverage was already scaled when copying into l->cov. */
            const uint32_t *lut = NULL;
            uint32_t lut_bg = 0u;
            bool l0_probed = false;
            struct wui_tk_blend_pair_ctx pctx = {0};
            bool have_pctx = false;
            int fg_l = 0;
            bool have_fg_l = false;
            uint32_t fg = s->fg;
            uint32_t l0_bg = c->l0_bg;
            for (int y = s->y0; y < s->y1; y++, d += c->stride, cov += n) {
                for (int j = 0; j < n; j++) {
                    uint8_t a = cov[j];
                    if (!a) {
                        continue;
                    }
                    if (a == 255u) {
                        d[j] = fg;
                        continue;
                    }
                    uint32_t bg = d[j];
                    if (lut && bg == lut_bg) {
                        d[j] = lut[a];
                        continue;
                    }
                    if (!l0_probed && bg == l0_bg) {
                        l0_probed = true;
                        const uint32_t *cand = wui_tk_pair_lut_alpha(&c->w->lut, fg, bg, false);
                        if (cand) {
                            lut = cand;
                            lut_bg = bg;
                            d[j] = cand[a];
                            continue;
                        }
                    }
                    if (!have_pctx || pctx.bg != bg) {
                        if (!have_fg_l) {
                            wui_tk_srgb_ensure_luts();
                            fg_l = (int)wui_tk_blend_lum16_raw(fg);
                            have_fg_l = true;
                        }
                        wui_tk_blend_pair_init_fg_lum(&pctx, fg, fg_l, bg);
                        have_pctx = true;
                    }
                    d[j] = wui_tk_blend_pair_eval(&pctx, a);
                }
            }
            continue;
        }
        for (int y = s->y0; y < s->y1; y++, d += c->stride) {
            switch (s->kind) {
            case WUI_TK_RASTER_SPILL_SUBPX:
                wui_tk_kernel_blend_any_subpx(isa, d, cov, n, s->fg);
                cov += (size_t)n * 3u;
                break;
            case WUI_TK_RASTER_SPILL_COLOR:
                wui_tk_kernel_compose_color(
                    isa, d, (const uint32_t *)(const void *)cov, n, s->faint);
                cov += (size_t)n * 4u;
                break;
            }
        }
    }
}

static WUI_TK_NOINLINE void text_queue_spill(
    struct row_ctx *c, int sx0, uint32_t fg, uint32_t cp, uint16_t style) {
    const wui_tk_glyph *g = wui_tk_glyph_cache_fetch(c->font, cp, style);
    struct ink ink = glyph_ink(g, c->ch);
    struct overhang o = cell_overhang(g, &ink, 0u, 0, c->cw);
    int r = wui_tk_max_i32(o.left, o.right);
    if (r > c->reach) {
        c->reach = r;
    }
    if (!r) {
        return;
    }
    int gx0 = sx0 + g->x_offset;
    if (o.left) {
        spill_add(c, g, &ink, fg, false, gx0, sx0 - o.left, sx0);
    }
    if (o.right) {
        spill_add(c, g, &ink, fg, false, gx0, sx0 + c->cw, sx0 + c->cw + o.right);
    }
}

static WUI_TK_NOINLINE void cell_queue_spill_ref(
    struct row_ctx *c, int sx0, const wui_tk_grid_cell *cell,
    const wui_tk_grid_glyph_ref *ref, int half) {
    const wui_tk_glyph *g = wui_tk_grid_glyph_ref_get(ref);
    struct ink ink = glyph_ink(g, c->ch);
    cell_spill(c, sx0, cell, g, &ink, half, cell_overhang(g, &ink, cell->flags, half, c->cw));
}

static inline WUI_TK_ALWAYS_INLINE void cell_slow(
    int isa, struct row_ctx *c, int sx0,
    const wui_tk_grid_cell *cell, const wui_tk_grid_glyph_ref *ref,
    compose_dw_fn compose_dw) {
    const int cw = c->cw;
    const int cell_w = c->cell_w;
    const uint16_t fl = cell->flags;
    const int half = (fl & WUI_TK_CELL_WIDE_TAIL) ? 1 : 0;
    const bool blank = (fl & WUI_TK_CELL_BLANK) != 0;

    if (sx0 + cell_w <= c->x0 || sx0 >= c->x1) {
        if (blank || c->double_w) {
            return;
        }
        cell_queue_spill_ref(c, sx0, cell, ref, half);
        return;
    }

    bool marks = (fl & (WUI_TK_CELL_DECOR_MASK | WUI_TK_CELL_CURSOR_MASK)) != 0;
    bool cacheable = !c->double_w && ref->id && c->klass && (c->decor || !marks) &&
                     !(fl & WUI_TK_CELL_UL_COLOR);
    struct wui_tk_cell_key key;
    uint64_t key_h = 0u;
    if (cacheable) {
        key_h = wui_tk_cell_key_make(
            &key, ref->id, c->font_version, cell->fg, cell->bg,
            (fl & WUI_TK_CELL_CURSOR_MASK) ? c->cursor : 0u,
            (uint16_t)(fl & WUI_TK_CELL_PIXEL_MASK), (uint8_t)half);
        struct wui_tk_cell_tile t = wui_tk_cell_cache_find_hashed(c->klass, c->cache, &key, key_h);
        if (t.px) {
            if (sx0 >= c->x0 && sx0 + cw <= c->x1) {
                batch_add(isa, c, sx0, t.px);
            } else {
                batch_flush(isa, c);
                put_tile(isa, c, sx0, t.px);
            }
            if (t.spill) {
                cell_queue_spill_ref(c, sx0, cell, ref, half);
            }
            return;
        }
    }
    batch_flush(isa, c);

    const wui_tk_glyph *g = blank ? NULL : wui_tk_grid_glyph_ref_get(ref);
    struct ink ink = glyph_ink(g, c->ch);
    struct overhang o = c->double_w ? (struct overhang){0} : cell_overhang(g, &ink, fl, half, cw);
    uint32_t *tile = cacheable
        ? wui_tk_cell_cache_claim_hashed(c->klass, c->cache, &key, key_h, o.left || o.right)
        : NULL;

    uint32_t *compose_dst = NULL;
    size_t compose_ds = 0u;
    int copy_kind = 0;
    if (tile) {
        compose_dst = tile;
        compose_ds = (size_t)cw;
        copy_kind = 1;
    } else if (sx0 >= c->x0 && sx0 + cell_w <= c->x1) {
        compose_dst = c->row + sx0;
        compose_ds = c->stride;
    } else if (c->w->scratch && c->ch > 0 && cell_w > 0 &&
               (size_t)cell_w <= SIZE_MAX / (size_t)c->ch &&
               c->w->scratch_px >= (size_t)cell_w * (size_t)c->ch) {
        if (c->preserve_background) {
            int lo = wui_tk_max_i32(sx0, c->x0);
            int hi = wui_tk_min_i32(sx0 + cell_w, c->x1);
            for (int y = 0; y < c->ch; y++) {
                uint32_t *scratch = c->w->scratch + (size_t)y * (size_t)cell_w;
                wui_tk_kernel_fill(isa, scratch, cell_w, cell->bg);
                memcpy(scratch + (lo - sx0), c->row + (size_t)y * c->stride + lo,
                       (size_t)(hi - lo) * sizeof(*scratch));
            }
        }
        compose_dst = c->w->scratch;
        compose_ds = (size_t)cell_w;
        copy_kind = 2;
    }
    if (compose_dst) {
        if (c->double_w) {
            compose_dw(c, compose_dst, compose_ds, cell, g, &ink, half);
        } else {
            compose_single(isa, c, compose_dst, compose_ds, cell, g, &ink, half);
        }
        if (copy_kind == 1) {
            put_tile(isa, c, sx0, tile);
        } else if (copy_kind == 2) {
            put_tile_w(isa, c, sx0, c->w->scratch, cell_w);
        }
    }
    if (!c->double_w) {
        cell_spill(c, sx0, cell, g, &ink, half, o);
    }
}

typedef void (*cell_slow_fn)(
    struct row_ctx *c, int sx0, const wui_tk_grid_cell *cell,
    const wui_tk_grid_glyph_ref *ref);

static inline WUI_TK_ALWAYS_INLINE void run_body(
    int isa, void *ctx, int32_t c0, int32_t c1, uint32_t bg, run_fill_fn fill) {
    struct row_ctx *c = (struct row_ctx *)ctx;
    batch_flush(isa, c);
    run_add(isa, c, c0 * c->cell_w, c1 * c->cell_w, bg, fill);
}

static inline WUI_TK_ALWAYS_INLINE int32_t text_body_batch(
    int isa, struct row_ctx *c, int32_t c0, int32_t lim, uint32_t fg, uint16_t style,
    const uint32_t *text, int32_t stride, const uintptr_t *tiles, int cw, int ch, int cw_kind) {
    const uint32_t *ptrs[8];
    int32_t col = c0;
    while (col < lim) {
        int32_t base = col;
        int k = 0;
        while (k < 8 && col < lim) {
            uint32_t cp = *text;
            uintptr_t raw = tiles[cp];
            if (!raw) {
                break;
            }
            ptrs[k++] = (const uint32_t *)(raw & ~WUI_TK_CELL_L0_SPILL);
            if (WUI_TK_EXPECT((raw & WUI_TK_CELL_L0_SPILL) != 0u, 0)) {
                text_queue_spill(c, col * cw, fg, cp, style);
            }
            col++;
            text += stride;
        }
        if (!k) {
            break;
        }
        uint32_t *dst = c->row + base * cw;
        if (cw_kind == 0) {
            tile_blit_batch_8(isa, dst, c->stride, ptrs, k, ch);
        } else if (cw_kind == 1) {
            tile_blit_batch_9_16(isa, dst, c->stride, ptrs, k, cw, ch);
        } else {
            tile_blit_batch_gen(dst, c->stride, ptrs, k, cw, ch);
        }
        if (k < 8) {
            break;
        }
    }
    return col;
}

static inline WUI_TK_ALWAYS_INLINE int32_t text_body(
    int isa, void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg,
    uint16_t style, const uint32_t *text, int32_t stride, run_fill_fn fill) {
    struct row_ctx *c = (struct row_ctx *)ctx;
    if (c->double_w || !c->klass || fg != c->l0_fg || bg != c->l0_bg) {
        return -1;
    }
    batch_flush(isa, c);
    run_flush(isa, c, fill);
    const int cw = c->cw, ch = c->ch;
    if (c0 * cw < c->x0) {
        return c0;
    }
    int32_t lim = c->x1 / cw;
    if (lim > c1) {
        lim = c1;
    }
    if (lim <= c0) {
        return c0;
    }
    const unsigned v = style & WUI_TK_FONT_STYLE_VARIANT_MASK;
    const uintptr_t *tiles = c->l0->px[v];
    if (cw == 8) {
        return text_body_batch(isa, c, c0, lim, fg, style, text, stride, tiles, 8, ch, 0);
    }
    if (cw > 8 && cw <= 16) {
        return text_body_batch(isa, c, c0, lim, fg, style, text, stride, tiles, cw, ch, 1);
    }
    return text_body_batch(isa, c, c0, lim, fg, style, text, stride, tiles, cw, ch, 2);
}

static inline WUI_TK_ALWAYS_INLINE int32_t span_body_batch(
    int isa, struct row_ctx *c, int32_t c0, int32_t lim, const uint64_t *ids,
    int cw, int ch, int cw_kind) {
    const uint32_t *ptrs[8];
    const struct wui_tk_cell_l0 *l0 = c->l0;
    int32_t col = c0;
    while (col < lim) {
        int32_t base = col;
        int k = 0;
        while (k < 8 && col < lim) {
            uintptr_t raw = wui_tk_cell_l0_find_id_raw(l0, ids[col - c0]);
            if (!raw || (raw & WUI_TK_CELL_L0_SPILL)) {
                break;
            }
            ptrs[k++] = (const uint32_t *)raw;
            col++;
        }
        if (!k) {
            break;
        }
        uint32_t *dst = c->row + base * cw;
        if (cw_kind == 0) {
            tile_blit_batch_8(isa, dst, c->stride, ptrs, k, ch);
        } else if (cw_kind == 1) {
            tile_blit_batch_9_16(isa, dst, c->stride, ptrs, k, cw, ch);
        } else {
            tile_blit_batch_gen(dst, c->stride, ptrs, k, cw, ch);
        }
        if (k < 8) {
            break;
        }
    }
    return col;
}

static inline WUI_TK_ALWAYS_INLINE int32_t span_body(
    int isa, void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg,
    const uint64_t *ids, run_fill_fn fill) {
    struct row_ctx *c = (struct row_ctx *)ctx;
    if (c->double_w || !c->klass || fg != c->l0_fg || bg != c->l0_bg) {
        return -1;
    }
    batch_flush(isa, c);
    run_flush(isa, c, fill);
    const int cw = c->cw, ch = c->ch;
    if (c0 * cw < c->x0) {
        return c0;
    }
    int32_t lim = c->x1 / cw;
    if (lim > c1) {
        lim = c1;
    }
    if (lim <= c0) {
        return c0;
    }
    if (cw == 8) {
        return span_body_batch(isa, c, c0, lim, ids, 8, ch, 0);
    }
    if (cw > 8 && cw <= 16) {
        return span_body_batch(isa, c, c0, lim, ids, cw, ch, 1);
    }
    return span_body_batch(isa, c, c0, lim, ids, cw, ch, 2);
}

static inline WUI_TK_ALWAYS_INLINE void cell_body(
    int isa, void *ctx, int32_t col, const wui_tk_grid_cell *cell,
    const wui_tk_grid_glyph_ref *ref, cell_slow_fn slow, run_fill_fn fill) {
    struct row_ctx *c = (struct row_ctx *)ctx;
    const int cell_w = c->cell_w;
    const int sx0 = col * cell_w;
    const uint16_t fl = cell->flags;
    if ((fl & (WUI_TK_CELL_BLANK | WUI_TK_CELL_DECOR_MASK | WUI_TK_CELL_CURSOR_MASK)) ==
        WUI_TK_CELL_BLANK) {
        batch_flush(isa, c);
        run_add(isa, c, sx0, sx0 + cell_w, cell->bg, fill);
        return;
    }
    run_flush(isa, c, fill);
    if (!c->double_w && c->klass && !(fl & WUI_TK_CELL_PIXEL_MASK) &&
        ref->id && cell->fg == c->l0_fg && cell->bg == c->l0_bg &&
        sx0 >= c->x0 && sx0 + c->cw <= c->x1) {
        const int half = (fl & WUI_TK_CELL_WIDE_TAIL) ? 1 : 0;
        uintptr_t raw = 0u;
        if (!half) {
            raw = !(ref->id & ~L0_ID_BITS)
                ? wui_tk_cell_l0_find_raw(c->l0, cell->text, cell->style)
                : wui_tk_cell_l0_find_id_raw(c->l0, ref->id);
        } else if ((ref->id & (WUI_TK_GLYPH_ID_SHAPED | WUI_TK_CELL_L0_HALF_BIT)) == 0u) {
            raw = wui_tk_cell_l0_find_id_raw(c->l0, ref->id | WUI_TK_CELL_L0_HALF_BIT);
        }
        if (raw) {
            batch_add(isa, c, sx0, (const uint32_t *)(raw & ~WUI_TK_CELL_L0_SPILL));
            if (raw & WUI_TK_CELL_L0_SPILL) {
                cell_queue_spill_ref(c, sx0, cell, ref, half);
            }
            return;
        }
    }
    slow(c, sx0, cell, ref);
}

static bool scratch_room(struct wui_tk_raster_worker *w, size_t px) {
    if (px <= w->scratch_px) {
        return true;
    }
    if (px > SIZE_MAX / sizeof(*w->scratch)) {
        return false;
    }
    uint32_t *p = (uint32_t *)realloc(w->scratch, px * sizeof(*p));
    if (!p) {
        return false;
    }
    w->scratch = p;
    w->scratch_px = px;
    return true;
}

static inline WUI_TK_ALWAYS_INLINE int row_body(
    int isa, const struct wui_tk_raster_frame *f, struct wui_tk_raster_worker *w,
    const struct wui_tk_raster_job *job, const wui_tk_grid_walk_sink *sink, run_fill_fn fill) {
    const wui_tk_grid_view *grid = f->grid;
    const int cw = f->cw;
    if (!grid || cw <= 0 || f->ch <= 0 || f->width <= 0) {
        return 0;
    }
    wui_tk_grid_line_size line = grid->ops->line_size
        ? grid->ops->line_size(grid->source, job->row)
        : WUI_TK_LINE_SINGLE;
    bool double_w = (line != WUI_TK_LINE_SINGLE);
    if (double_w && cw > INT32_MAX / 2) {
        return -1;
    }
    int cell_w = double_w ? 2 * cw : cw;
    int row_cols = double_w ? (f->cols / 2 > 0 ? f->cols / 2 : (f->cols > 0 ? 1 : 0)) : f->cols;
    int64_t area64 = (int64_t)row_cols * cell_w;
    int area = area64 > f->width ? f->width : (int)area64;
    struct row_ctx c = {
        .w = w,
        .font = f->font,
        .row = f->origin + ((ptrdiff_t)job->row - (ptrdiff_t)f->row0) * (ptrdiff_t)f->ch * (ptrdiff_t)f->stride,
        .stride = (size_t)f->stride,
        .font_version = f->font_version,
        .klass = f->cache,
        .cache = f->cache ? w->cache : NULL,
        .l0 = wui_tk_cell_class_l0(f->cache),
        .decor = f->decor,
        .cw = cw,
        .ch = f->ch,
        .cell_w = cell_w,
        .line_size = line,
        .x0 = wui_tk_max_i32(job->x0, 0),
        .x1 = wui_tk_min_i32(job->x1, f->width),
        .area = area,
        .width = f->width,
        .run_x0 = -1,
        .run_x1 = -1,
        .l0_fg = grid->reverse_video ? grid->default_bg : grid->default_fg,
        .l0_bg = grid->reverse_video ? grid->default_fg : grid->default_bg,
        .margin = grid->default_bg,
        .cursor = grid->cursor_color,
        .double_w = double_w,
        .preserve_background = f->preserve_background,
    };
    if (c.x0 >= c.x1) {
        return 0;
    }
    w->spill.n = 0;
    w->spill.used = 0;

    bool full = c.x0 == 0 && c.x1 == c.width;
    int c0 = 0, c1 = row_cols;
    if (!full) {
        int reach = job->reach > 0 ? job->reach : 0;
        int64_t lo = (int64_t)c.x0 - reach, hi = (int64_t)c.x1 + reach;
        c0 = lo <= 0 ? 0 : (int)(lo / cell_w);
        c1 = (int)((hi + cell_w - 1) / cell_w < row_cols
                   ? (hi + cell_w - 1) / cell_w
                   : row_cols);
    }
    if (!full || double_w) {
        if ((size_t)cell_w > SIZE_MAX / (size_t)f->ch ||
            !scratch_room(w, (size_t)cell_w * (size_t)f->ch)) {
            return -1;
        }
    }
    if (c0 < c1) {
        wui_tk_grid_walk_sink k = *sink;
        k.ctx = &c;
        if (c.double_w || !c.klass) {
            k.text = NULL;
            k.span = NULL;
        } else {
            k.l0_fg = c.l0_fg;
            k.l0_bg = c.l0_bg;
            k.l0_only = true;
        }
        if (!wui_tk_grid_walk_row_cols(f->font, grid, job->row, row_cols, c0, c1,
                                       WUI_TK_GRID_WALK_PEEK, &k)) {
            /* The row buffer failed to grow, so the row painted nothing and
             * stays eligible for repaint. */
            return -1;
        }
    }

    if (c.width > c.area) {
        batch_flush(isa, &c);
        run_add(isa, &c, c.area, c.width, c.margin, fill);
    }
    batch_flush(isa, &c);
    run_flush(isa, &c, fill);
    spill_blend(isa, &c);
    return c.reach;
}

#define RASTER_LEVEL(sfx, level, target)                                                        \
    target static WUI_TK_NOINLINE void fill_##sfx(                                              \
        const struct row_ctx *c, int a, int b, uint32_t bg) {                                   \
        run_fill_body(level, c, a, b, bg);                                                      \
    }                                                                                           \
    target static WUI_TK_NOINLINE void compose_dw_##sfx(                                        \
        struct row_ctx *c, uint32_t *dst, size_t ds,                                            \
        const wui_tk_grid_cell *cell, const wui_tk_glyph *g,                                    \
        const struct ink *ink, int half) {                                                      \
        compose_double_w_body(level, c, dst, ds, cell, g, ink, half);                           \
    }                                                                                           \
    target static WUI_TK_NOINLINE void slow_##sfx(                                              \
        struct row_ctx *c, int sx0, const wui_tk_grid_cell *cell,                               \
        const wui_tk_grid_glyph_ref *ref) {                                                     \
        cell_slow(level, c, sx0, cell, ref, compose_dw_##sfx);                                  \
    }                                                                                           \
    target static WUI_TK_NOINLINE void cell_##sfx(                                              \
        void *ctx, int32_t col, const wui_tk_grid_cell *cell,                                   \
        const wui_tk_grid_glyph_ref *ref) {                                                     \
        cell_body(level, ctx, col, cell, ref, slow_##sfx, fill_##sfx);                          \
    }                                                                                           \
    target static WUI_TK_NOINLINE void run_##sfx(                                               \
        void *ctx, int32_t c0, int32_t c1, uint32_t bg) {                                       \
        run_body(level, ctx, c0, c1, bg, fill_##sfx);                                           \
    }                                                                                           \
    target static WUI_TK_NOINLINE int32_t text_##sfx(                                           \
        void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg, uint16_t style,            \
        const uint32_t *text, int32_t stride) {                                                 \
        return text_body(level, ctx, c0, c1, fg, bg, style, text, stride, fill_##sfx);          \
    }                                                                                           \
    target static WUI_TK_NOINLINE int32_t span_##sfx(                                           \
        void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg, const uint64_t *ids) {     \
        return span_body(level, ctx, c0, c1, fg, bg, ids, fill_##sfx);                          \
    }                                                                                           \
    target static WUI_TK_NOINLINE int row_##sfx(                                                \
        const struct wui_tk_raster_frame *f, struct wui_tk_raster_worker *w,                    \
        const struct wui_tk_raster_job *job) {                                                  \
        static const wui_tk_grid_walk_sink sink = {                                             \
            .cell = cell_##sfx,                                                                 \
            .run = run_##sfx,                                                                   \
            .text = text_##sfx,                                                                 \
            .span = span_##sfx,                                                                 \
        };                                                                                      \
        return row_body(level, f, w, job, &sink, fill_##sfx);                                   \
    }

#define RASTER_NO_TARGET

RASTER_LEVEL(scalar, WUI_TK_ISA_SCALAR, RASTER_NO_TARGET)
#if defined(WUI_TK_KERNEL_X86)
RASTER_LEVEL(avx2, WUI_TK_ISA_AVX2, WUI_TK_TARGET_AVX2)
RASTER_LEVEL(avx512, WUI_TK_ISA_AVX512, WUI_TK_TARGET_AVX512)
#endif
#if defined(WUI_TK_KERNEL_NEON)
RASTER_LEVEL(neon, WUI_TK_ISA_NEON, RASTER_NO_TARGET)
#endif

wui_tk_raster_row_fn wui_tk_raster_row_for(int isa) {
    switch (isa) {
#if defined(WUI_TK_KERNEL_X86)
    case WUI_TK_ISA_AVX512:
        return row_avx512;
    case WUI_TK_ISA_AVX2:
        return row_avx2;
#endif
#if defined(WUI_TK_KERNEL_NEON)
    case WUI_TK_ISA_NEON:
        return row_neon;
#endif
    default:
        return row_scalar;
    }
}

bool wui_tk_raster_worker_init(
    struct wui_tk_raster_worker *w, struct wui_tk_cell_cache *cache) {
    if (!w) {
        return false;
    }
    if (cache) {
        w->cache = wui_tk_cell_cache_worker_create();
        if (!w->cache) {
            return false;
        }
    }
    return true;
}

void wui_tk_raster_workers_balance(struct wui_tk_raster_worker *w, int n) {
    int cap = 0;
    size_t size = 0u, scratch = 0u;
    for (int i = 0; i < n; i++) {
        cap = wui_tk_max_i32(cap, w[i].spill.cap);
        size = w[i].spill.size > size ? w[i].spill.size : size;
        scratch = w[i].scratch_px > scratch ? w[i].scratch_px : scratch;
    }
    for (int i = 0; i < n; i++) {
        (void)spill_grow(&w[i].spill, cap, size);
        (void)scratch_room(&w[i], scratch);
    }
}

void wui_tk_raster_worker_release(struct wui_tk_raster_worker *w) {
    if (!w) {
        return;
    }
    wui_tk_pair_lut_destroy(&w->lut);
    wui_tk_cell_cache_worker_destroy(w->cache);
    free(w->subpx_ch);
    free(w->spill.items);
    free(w->spill.cov);
    free(w->scratch);
    w->cache = NULL;
    w->subpx_ch = NULL;
    w->spill = (struct wui_tk_raster_spill_list){0};
    w->scratch = NULL;
    w->scratch_px = 0u;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
