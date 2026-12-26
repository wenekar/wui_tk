/* Internal per-thread two-hit color pair blend lookup cache. */

#ifndef WUI_TK_RENDER_CPU_PAIR_LUT_H
#define WUI_TK_RENDER_CPU_PAIR_LUT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WUI_TK_PAIR_LUT_SETS 32
#define WUI_TK_PAIR_LUT_WAYS 2
#define WUI_TK_PAIR_LUT_SLOTS (WUI_TK_PAIR_LUT_SETS * WUI_TK_PAIR_LUT_WAYS)
#define WUI_TK_PAIR_LUT_PROMOTE_HITS 8u

typedef struct wui_tk_subpx_lut {
    uint32_t r[256];
    uint32_t g[256];
    uint32_t b[256];
} wui_tk_subpx_lut;

typedef struct wui_tk_pair_lut_tag {
    uint32_t fg;
    uint32_t bg;
    bool faint;
    bool used;
    uint8_t hits;
} wui_tk_pair_lut_tag;

typedef struct wui_tk_pair_lut {
    uint32_t alpha[WUI_TK_PAIR_LUT_SLOTS][256];
    wui_tk_subpx_lut *subpx;
    wui_tk_pair_lut_tag alpha_tags[WUI_TK_PAIR_LUT_SLOTS];
    wui_tk_pair_lut_tag alpha_pending[WUI_TK_PAIR_LUT_SETS];
    wui_tk_pair_lut_tag subpx_tags[WUI_TK_PAIR_LUT_SLOTS];
    wui_tk_pair_lut_tag subpx_pending[WUI_TK_PAIR_LUT_SETS];
    uint8_t alpha_next[WUI_TK_PAIR_LUT_SETS];
    uint8_t subpx_next[WUI_TK_PAIR_LUT_SETS];
} wui_tk_pair_lut;

const uint32_t *wui_tk_pair_lut_alpha(
    wui_tk_pair_lut *c, uint32_t fg, uint32_t bg, bool faint);

const wui_tk_subpx_lut *wui_tk_pair_lut_subpx(
    wui_tk_pair_lut *c, uint32_t fg, uint32_t bg, bool faint);

void wui_tk_pair_lut_destroy(wui_tk_pair_lut *c);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_RENDER_CPU_PAIR_LUT_H */
