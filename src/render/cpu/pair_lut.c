/* Two-hit color pair blend table cache implementation. */

#include "render/cpu/pair_lut.h"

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

static inline uint8_t faint_cov(unsigned c, bool faint) {
    return (uint8_t)(faint ? (c + 1u) >> 1 : c);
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
    int fg_l = (int)wui_tk_blend_lum16(fg);
    int bg_l = (int)wui_tk_blend_lum16(bg);
    for (unsigned a = 0u; a < 256u; a++) {
        lut[a] = wui_tk_blend_px_lum(fg, bg, fg_l, bg_l, faint_cov(a, faint));
    }
    *tag = *pending;
    memset(pending, 0, sizeof(*pending));
    return lut;
}

static void faint_channel(uint32_t *t) {
    for (unsigned c = 255u; c > 0u; c--) {
        t[c] = t[(c + 1u) >> 1];
    }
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
    wui_tk_blend_build_subpx_lut(lut, fg, bg);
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
