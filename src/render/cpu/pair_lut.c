/* Two-hit color pair blend table cache implementation. */

#include "render/cpu/pair_lut.h"
#include "render/cpu/blend.h"

#include <stdlib.h>
#include <string.h>

static unsigned pair_slot(uint32_t fg, uint32_t bg, bool faint) {
    uint64_t tag = ((uint64_t)fg << 32) | bg;
    tag ^= faint ? UINT64_C(0xA5A5A5A5DEADBEEF) : 0u;
    return (unsigned)((tag * UINT64_C(0x9E3779B97F4A7C15)) >> 60) & (WUI_TK_PAIR_LUT_SLOTS - 1);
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
    unsigned slot = pair_slot(fg, bg, faint);
    struct wui_tk_pair_lut_tag *tag = &c->alpha_tags[slot];
    uint32_t *lut = c->alpha[slot];
    if (tag_is(tag, fg, bg, faint)) {
        return lut;
    }
    struct wui_tk_pair_lut_tag *pending = &c->alpha_pending[slot];
    if (!tag_is(pending, fg, bg, faint)) {
        *pending = (struct wui_tk_pair_lut_tag){ .fg = fg, .bg = bg, .faint = faint, .used = true };
        return NULL;
    }
    wui_tk_srgb_ensure_luts();
    int fg_l = (int)wui_tk_blend_lum16_raw(fg);
    int bg_l = (int)wui_tk_blend_lum16_raw(bg);
    int diff_l = fg_l - bg_l;
    bool far = diff_l <= -66 || diff_l >= 66;
    int fg_s = 0, bg_s = 0, s_bg_l = 0, s_diff = 0;
    uint64_t inv = 0u;
    if (far) {
        fg_s = wui_tk_srgb_from_linear[fg_l];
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
    uint32_t lfg_r = wui_tk_srgb_to_linear[(fg >> 16) & 0xFFu];
    uint32_t lfg_g = wui_tk_srgb_to_linear[(fg >> 8) & 0xFFu];
    uint32_t lfg_b = wui_tk_srgb_to_linear[fg & 0xFFu];
    uint32_t lbg_r = wui_tk_srgb_to_linear[(bg >> 16) & 0xFFu];
    uint32_t lbg_g = wui_tk_srgb_to_linear[(bg >> 8) & 0xFFu];
    uint32_t lbg_b = wui_tk_srgb_to_linear[bg & 0xFFu];
    uint32_t bg_a = bg >> 24;
    unsigned limit = faint ? 128u : 254u;
    lut[0] = bg;
    for (unsigned i = 1u; i <= limit; i++) {
        uint8_t a = far
            ? wui_tk_srgb_coverage_inv(fg_s, bg_s, s_bg_l, s_diff, inv, (uint8_t)i)
            : (uint8_t)i;
        if (!a) {
            lut[i] = bg;
        } else if (a == 255u) {
            lut[i] = fg;
        } else {
            uint32_t r = wui_tk_blend_channel_lin_raw(lfg_r, lbg_r, a);
            uint32_t g = wui_tk_blend_channel_lin_raw(lfg_g, lbg_g, a);
            uint32_t b = wui_tk_blend_channel_lin_raw(lfg_b, lbg_b, a);
            uint32_t oa = wui_tk_blend_out_alpha(bg_a, a);
            lut[i] = (oa << 24) | (r << 16) | (g << 8) | b;
        }
    }
    if (faint) {
        faint_channel(lut);
    } else {
        lut[255] = fg;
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
    unsigned slot = pair_slot(fg, bg, faint);
    struct wui_tk_pair_lut_tag *tag = &c->subpx_tags[slot];
    struct wui_tk_subpx_lut *lut = &c->subpx[slot];
    if (tag_is(tag, fg, bg, faint)) {
        return lut;
    }
    struct wui_tk_pair_lut_tag *pending = &c->subpx_pending[slot];
    if (!tag_is(pending, fg, bg, faint)) {
        *pending = (struct wui_tk_pair_lut_tag){ .fg = fg, .bg = bg, .faint = faint, .used = true };
        return NULL;
    }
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
}
