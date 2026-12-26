/* Two-hit color pair blend table cache implementation. */

#include "render/cpu/pair_lut.h"
#include "render/cpu/blend.h"

#include <stdlib.h>
#include <string.h>

static unsigned pair_set(uint32_t fg, uint32_t bg, bool faint) {
    uint64_t tag = ((uint64_t)fg << 32) | bg;
    tag ^= faint ? UINT64_C(0xA5A5A5A5DEADBEEF) : 0u;
    return (unsigned)((tag * UINT64_C(0x9E3779B97F4A7C15)) >> 59) & (WUI_TK_PAIR_LUT_SETS - 1u);
}

static bool tag_is(const struct wui_tk_pair_lut_tag *t, uint32_t fg, uint32_t bg, bool faint) {
    return t->used && t->fg == fg && t->bg == bg && t->faint == faint;
}

static void faint_channel(uint32_t *t) {
    for (unsigned c = 255u; c > 0u; c--) {
        t[c] = t[(c + 1u) >> 1];
    }
}

const uint32_t *wui_tk_pair_lut_alpha(
    struct wui_tk_pair_lut *c, uint32_t fg, uint32_t bg, bool faint) {
    unsigned set = pair_set(fg, bg, faint);
    unsigned base = set * WUI_TK_PAIR_LUT_WAYS;
    if (tag_is(&c->alpha_tags[base], fg, bg, faint)) {
        return c->alpha[base];
    }
    if (tag_is(&c->alpha_tags[base + 1u], fg, bg, faint)) {
        return c->alpha[base + 1u];
    }
    struct wui_tk_pair_lut_tag *pending = &c->alpha_pending[set];
    if (!tag_is(pending, fg, bg, faint)) {
        *pending = (struct wui_tk_pair_lut_tag){
            .fg = fg, .bg = bg, .faint = faint, .used = true, .hits = 1u
        };
        return NULL;
    }
    if (++pending->hits < WUI_TK_PAIR_LUT_PROMOTE_HITS) {
        return NULL;
    }
    unsigned way;
    if (!c->alpha_tags[base].used) {
        way = 0u;
    } else if (!c->alpha_tags[base + 1u].used) {
        way = 1u;
    } else {
        way = c->alpha_next[set] & 1u;
        c->alpha_next[set] = (uint8_t)(way ^ 1u);
    }
    unsigned slot = base + way;
    struct wui_tk_pair_lut_tag *tag = &c->alpha_tags[slot];
    uint32_t *lut = c->alpha[slot];
    if (fg == bg && (bg >> 24) == 255u) {
#if defined(__aarch64__)
        uint32x4_t vbg = vdupq_n_u32(bg);
        for (unsigned i = 0u; i < 256u; i += 16u) {
            vst1q_u32(lut + i, vbg);
            vst1q_u32(lut + i + 4u, vbg);
            vst1q_u32(lut + i + 8u, vbg);
            vst1q_u32(lut + i + 12u, vbg);
        }
#else
        for (unsigned i = 0u; i < 256u; i++) {
            lut[i] = bg;
        }
#endif
    } else {
        wui_tk_srgb_ensure_luts();
        struct wui_tk_blend_pair_ctx ctx;
        wui_tk_blend_pair_init(&ctx, fg, bg);
#if defined(__aarch64__)
        static const uint32_t init_a[4] = { 0u, 1u, 2u, 3u };
        uint32x4_t a = vld1q_u32(init_a);
        uint32x4_t step = vdupq_n_u32(4u);
        if (faint) {
            for (unsigned i = 0u; i < 128u; i += 4u, a = vaddq_u32(a, step)) {
                wui_tk_blend_const_bg_4_neon(lut + i, a, &ctx);
            }
            lut[128] = wui_tk_blend_pair_eval(&ctx, 128u);
            faint_channel(lut);
        } else {
            for (unsigned i = 0u; i < 256u; i += 4u, a = vaddq_u32(a, step)) {
                wui_tk_blend_const_bg_4_neon(lut + i, a, &ctx);
            }
        }
#else
        unsigned limit = faint ? 128u : 254u;
        lut[0] = bg;
        for (unsigned i = 1u; i <= limit; i++) {
            lut[i] = wui_tk_blend_pair_eval(&ctx, (uint8_t)i);
        }
        if (faint) {
            faint_channel(lut);
        } else {
            lut[255] = fg;
        }
#endif
    }
    *tag = *pending;
    memset(pending, 0, sizeof(*pending));
    return lut;
}

const struct wui_tk_subpx_lut *wui_tk_pair_lut_subpx(
    struct wui_tk_pair_lut *c, uint32_t fg, uint32_t bg, bool faint) {
    if (!c->subpx) {
        c->subpx = (struct wui_tk_subpx_lut *)calloc(WUI_TK_PAIR_LUT_SLOTS, sizeof(*c->subpx));
        if (!c->subpx) {
            return NULL;
        }
    }
    unsigned set = pair_set(fg, bg, faint);
    unsigned base = set * WUI_TK_PAIR_LUT_WAYS;
    if (tag_is(&c->subpx_tags[base], fg, bg, faint)) {
        return &c->subpx[base];
    }
    if (tag_is(&c->subpx_tags[base + 1u], fg, bg, faint)) {
        return &c->subpx[base + 1u];
    }
    struct wui_tk_pair_lut_tag *pending = &c->subpx_pending[set];
    if (!tag_is(pending, fg, bg, faint)) {
        *pending = (struct wui_tk_pair_lut_tag){ .fg = fg, .bg = bg, .faint = faint, .used = true };
        return NULL;
    }
    unsigned way;
    if (!c->subpx_tags[base].used) {
        way = 0u;
    } else if (!c->subpx_tags[base + 1u].used) {
        way = 1u;
    } else {
        way = c->subpx_next[set] & 1u;
        c->subpx_next[set] = (uint8_t)(way ^ 1u);
    }
    unsigned slot = base + way;
    struct wui_tk_pair_lut_tag *tag = &c->subpx_tags[slot];
    struct wui_tk_subpx_lut *lut = &c->subpx[slot];
    wui_tk_srgb_ensure_luts();
    int limit = faint ? 128 : 255;
    wui_tk_blend_build_subpx_channel_range_raw(
        lut->r, 16, (fg >> 16) & 0xFFu, (bg >> 16) & 0xFFu, limit);
    wui_tk_blend_build_subpx_channel_range_raw(
        lut->g, 8, (fg >> 8) & 0xFFu, (bg >> 8) & 0xFFu, limit);
    wui_tk_blend_build_subpx_channel_range_raw(
        lut->b, 0, fg & 0xFFu, bg & 0xFFu, limit);
    if (faint) {
        faint_channel(lut->r);
        faint_channel(lut->g);
        faint_channel(lut->b);
    }
    *tag = *pending;
    memset(pending, 0, sizeof(*pending));
    return lut;
}

void wui_tk_pair_lut_destroy(struct wui_tk_pair_lut *c) {
    if (!c) {
        return;
    }
    free(c->subpx);
    c->subpx = NULL;
    memset(c->subpx_tags, 0, sizeof(c->subpx_tags));
    memset(c->subpx_pending, 0, sizeof(c->subpx_pending));
    memset(c->subpx_next, 0, sizeof(c->subpx_next));
}
