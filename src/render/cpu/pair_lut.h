/* Internal per-thread two-hit color pair blend lookup cache. */

#ifndef WUI_TK_RENDER_CPU_PAIR_LUT_H
#define WUI_TK_RENDER_CPU_PAIR_LUT_H

#include "render/cpu/blend.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WUI_TK_PAIR_LUT_SLOTS 16

struct wui_tk_pair_lut_tag {
    uint32_t fg;
    uint32_t bg;
    bool faint;
    bool used;
};

struct wui_tk_pair_lut {
    _Alignas(64) uint32_t alpha[WUI_TK_PAIR_LUT_SLOTS][256];
    struct wui_tk_subpx_lut *subpx;
    struct wui_tk_pair_lut_tag alpha_tags[WUI_TK_PAIR_LUT_SLOTS];
    struct wui_tk_pair_lut_tag alpha_pending[WUI_TK_PAIR_LUT_SLOTS];
    struct wui_tk_pair_lut_tag subpx_tags[WUI_TK_PAIR_LUT_SLOTS];
    struct wui_tk_pair_lut_tag subpx_pending[WUI_TK_PAIR_LUT_SLOTS];
};

void wui_tk_pair_lut_destroy(struct wui_tk_pair_lut *c);

const uint32_t *wui_tk_pair_lut_alpha(
    struct wui_tk_pair_lut *c, uint32_t fg, uint32_t bg, bool faint);

const struct wui_tk_subpx_lut *wui_tk_pair_lut_subpx(
    struct wui_tk_pair_lut *c, uint32_t fg, uint32_t bg, bool faint);

#endif /* WUI_TK_RENDER_CPU_PAIR_LUT_H */
