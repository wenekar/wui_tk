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
bool wui_tk_cell_font_register_file(const char *path);
wui_tk_status wui_tk_cell_font_register_dir(const char *path);
const char *wui_tk_font_dev_fonts_dir(void);

/* Stages the owned copy of the configured family list for a settings update and
 * returns it; the caller passes the copy to wui_tk_font_set_family_owned() or
 * frees it. Returns NULL when allocation fails, or when the test hook
 * wui_tk_font_test_stage_family_fail() forces the next copies to fail. */
char *wui_tk_font_stage_family(const char *name);

/* Installs the staged family list copy and reloads the family set, taking ownership. */
void wui_tk_font_set_family_owned(char *owned);

/* Test hook for the staged settings update: makes the next count staged family
 * copies fail with an allocation failure. */
void wui_tk_font_test_stage_family_fail(int count);

/* Releases the grapheme intern table and invalidates every ID issued this session. */
void wui_tk_glyph_intern_reset(void);

#endif /* WUI_TK_FONT_INTERNAL_CELL_FONT_H */
