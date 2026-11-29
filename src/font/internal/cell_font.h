/* Internal helpers shared across cell-font, glyph cache, cell_draw, and backends. */

#ifndef WUI_TK_FONT_INTERNAL_CELL_FONT_H
#define WUI_TK_FONT_INTERNAL_CELL_FONT_H

#include "wui_tk/font.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Cell metrics of the font that the calling thread rasterizes with. */
extern _Thread_local wui_tk_cell_metrics wui_tk_font_thread_metrics;

typedef struct wui_tk_font_box {
    int x;
    int y;
    int w;
    int h;
} wui_tk_font_box;

bool wui_tk_glyph_reset(wui_tk_glyph *g, unsigned width, unsigned rows);
void wui_tk_font_thread_metrics_set(const wui_tk_cell_metrics *m);
void wui_tk_cell_face_activate(const wui_tk_cell_metrics *m);
bool wui_tk_cell_font_measure_desc(const wui_tk_font_instance_desc *desc, wui_tk_cell_metrics *out);
void wui_tk_cell_font_apply_desc_family(const wui_tk_font_instance_desc *desc);
const char *wui_tk_font_dev_fonts_dir(void);

#endif /* WUI_TK_FONT_INTERNAL_CELL_FONT_H */
