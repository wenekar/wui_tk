/* Cell-grid font style flags, cell metrics, and grapheme interning API. */

#ifndef WUI_TK_CELL_FONT_H
#define WUI_TK_CELL_FONT_H

#include "wui_tk/font.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Style bit flags carried in wui_tk_grid_cell.style. Bold and italic select the
 * face variant, emoji and text request emoji or text presentation, and wide rasterizes
 * the glyph two cells wide. */
typedef enum wui_tk_grid_cell_style {
    WUI_TK_CELL_STYLE_PLAIN = 0,
    WUI_TK_CELL_STYLE_BOLD = 1 << 0,
    WUI_TK_CELL_STYLE_ITALIC = 1 << 1,
    WUI_TK_CELL_STYLE_EMOJI = 1 << 6,
    WUI_TK_CELL_STYLE_TEXT = 1 << 7,
    WUI_TK_CELL_STYLE_WIDE = 1 << 8
} wui_tk_grid_cell_style;

/* Bitmask covering the bold and italic face-variant bits of wui_tk_grid_cell_style. */
#define WUI_TK_CELL_STYLE_VARIANT_MASK (WUI_TK_CELL_STYLE_BOLD | WUI_TK_CELL_STYLE_ITALIC)

/* Cell dimensions and raster size in pixels for a resolved cell font. */
typedef struct wui_tk_grid_cell_metrics {
    int32_t cell_w;
    int32_t cell_h;
    /* Baseline offset from the top of the cell in pixels. */
    int32_t baseline;
    int32_t pixel_size;
} wui_tk_grid_cell_metrics;

/* Computes pixel cell metrics for the resolved cell font of session and writes them to
 * ametrics. Call on the main thread between frames. Zero-initialized font fields select the
 * configured default point size of session and 1x display scale. On failure, leaves ametrics
 * unchanged.
 * Errors: WUI_TK_ERR_INVALID_ARG when session or ametrics is NULL, WUI_TK_ERR_OUT_OF_MEMORY
 * when font instance allocation fails, WUI_TK_ERR_UNSUPPORTED when cell metrics are
 * unavailable. */
WUI_TK_EXPORT wui_tk_status wui_tk_grid_get_cell_metrics(
    wui_tk_font_session *session, wui_tk_grid_font font,
    wui_tk_grid_cell_metrics *ametrics);

/* Copies a grapheme of Unicode scalar values into session and returns a 32-bit cell text
 * value valid until wui_tk_font_done_session(session) or a grapheme table reset. Returns 0
 * when cps is NULL or len is not positive, and returns cps[0] directly when len is 1,
 * session is NULL, or allocation fails. Truncates sequences longer than
 * WUI_TK_GRAPHEME_MAX_LEN scalar values. Identical multi-codepoint sequences return the same
 * handle within a grapheme epoch of session. Safe to call concurrently from worker threads,
 * including inside read_row callbacks. */
WUI_TK_EXPORT uint32_t wui_tk_grid_intern_grapheme(
    wui_tk_font_session *session, const uint32_t *cps, int len);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_CELL_FONT_H */
