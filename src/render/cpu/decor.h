/* Internal cell decoration mask cache (underlines, strike, overline, cursor marks). */

#ifndef WUI_TK_RENDER_CPU_DECOR_H
#define WUI_TK_RENDER_CPU_DECOR_H

#include "font/internal/cell_font.h"
#include "wui_tk/grid.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef WUI_TK_ENABLE_CELL_GRID

#define WUI_TK_DECOR_UNDERLINE_KINDS (WUI_TK_UNDERLINE_DASHED + 1)

struct wui_tk_decor_key {
    int cw, ch;
    int baseline;
    int thickness;
};

struct wui_tk_decor_mask {
    const uint8_t *cov;
    const uint8_t *faint;
    int16_t y0, y1;
    bool solid;
};

WUI_TK_STATIC_ASSERT(sizeof(struct wui_tk_decor_mask) == 24,
                     "wui_tk_decor_mask packs to 24 bytes");

struct wui_tk_decor_set {
    struct wui_tk_decor_key key;
    struct wui_tk_decor_mask underline[WUI_TK_DECOR_UNDERLINE_KINDS];
    struct wui_tk_decor_mask strike;
    struct wui_tk_decor_mask overline;
    struct wui_tk_decor_mask cursor_bar;
    struct wui_tk_decor_mask cursor_underline;
};

struct wui_tk_decor_key wui_tk_decor_key_of(const wui_tk_cell_metrics *m);

struct wui_tk_decor_cache;

struct wui_tk_decor_cache *wui_tk_decor_cache_create(void);
void wui_tk_decor_cache_destroy(struct wui_tk_decor_cache *c);
const struct wui_tk_decor_set *wui_tk_decor_get(
    struct wui_tk_decor_cache *c, const wui_tk_cell_metrics *m);

#endif /* WUI_TK_ENABLE_CELL_GRID */

#endif /* WUI_TK_RENDER_CPU_DECOR_H */
