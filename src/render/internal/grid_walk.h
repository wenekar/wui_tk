/* Internal row-walk types for the cell-grid renderers and the walk entry points
 * that consume read_row adapters. */

#ifndef WUI_TK_RENDER_INTERNAL_GRID_WALK_H
#define WUI_TK_RENDER_INTERNAL_GRID_WALK_H

#include "font/internal/cell_font.h"
#include "wui_tk/grid.h"
#include "wui_tk/str.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef WUI_TK_ENABLE_CELL_GRID

#define WUI_TK_GLYPH_ID_SHAPED (UINT64_C(1) << 63)
#define WUI_TK_GLYPH_ID_BLANK ((uint64_t)' ')
#define WUI_TK_GLYPH_EPOCH_MASK 0x7FFFu

/* Computes a stable cell-cache glyph identifier for an unshaped cell. */
static inline uint64_t wui_tk_grid_glyph_id_unshaped(
    uint32_t text, uint16_t style, uint32_t epoch) {
    uint64_t e = text > 0x10FFFFu ? (uint64_t)(epoch & WUI_TK_GLYPH_EPOCH_MASK) : 0u;
    return (uint64_t)text | ((uint64_t)style << 32) | (e << 48);
}

/* Computes a stable cell-cache glyph identifier for a glyph inside a shaped span. */
static inline uint64_t wui_tk_grid_glyph_id_shaped(uint64_t span_id, int index) {
    return wui_tk_hash64_finish(span_id ^ (uint64_t)(uint32_t)index) | WUI_TK_GLYPH_ID_SHAPED;
}

/* Lazy glyph reference passed to walk cell callbacks. */
typedef struct wui_tk_grid_glyph_ref {
    const wui_tk_glyph *g;
    uint64_t id;
    wui_tk_font_instance *font_;
    uint32_t text_;
    uint16_t style_;
    bool blank_;
    uint8_t reserved;
} wui_tk_grid_glyph_ref;

/* Resolves the rasterized glyph for ref, fetching unshaped glyphs on cache miss. */
static inline const wui_tk_glyph *wui_tk_grid_glyph_ref_get(const wui_tk_grid_glyph_ref *ref) {
    if (!ref || ref->g || ref->blank_) {
        return ref ? ref->g : NULL;
    }
    return wui_tk_glyph_cache_fetch(ref->font_, ref->text_, ref->style_);
}

typedef void (*wui_tk_grid_cell_fn)(
    void *ctx, int32_t col, const wui_tk_grid_cell *cell,
    const wui_tk_grid_glyph_ref *glyph);
typedef void (*wui_tk_grid_run_fn)(void *ctx, int32_t c0, int32_t c1, uint32_t bg);
typedef int32_t (*wui_tk_grid_text_fn)(
    void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg,
    uint16_t style, const uint32_t *text, int32_t stride);
typedef int32_t (*wui_tk_grid_span_fn)(
    void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg,
    const uint64_t *ids);

/* Structured row-walk consumer callbacks. cell is required; run, text, and span
 * are optional. A text or span callback returns the first column it did not
 * draw, or a negative value to abort batching for the rest of the current run.
 * When l0_only is true, text and span batching runs only on cells matching
 * l0_fg and l0_bg. */
typedef struct wui_tk_grid_walk_sink {
    wui_tk_grid_cell_fn cell;
    wui_tk_grid_run_fn run;
    wui_tk_grid_text_fn text;
    wui_tk_grid_span_fn span;
    void *ctx;
    uint32_t l0_fg;
    uint32_t l0_bg;
    bool l0_only;
} wui_tk_grid_walk_sink;

/* Flags passed to wui_tk_grid_walk_row() and wui_tk_grid_walk_row_cols(). */
typedef enum wui_tk_grid_walk_flag {
    /* Leaves unshaped glyphs unfetched; the cell callback fetches them lazily
     * through the glyph reference. */
    WUI_TK_GRID_WALK_PEEK = 1u << 0,
    /* Skips text shaping and segment expansion when only cell backgrounds are
     * needed. */
    WUI_TK_GRID_WALK_NO_SHAPE = 1u << 1
} wui_tk_grid_walk_flag;

/* Walks one row of grid over bounded read_row slices covering [c0, c1) and any
 * intersecting shaping segments or leading wide head, restricting output to
 * [c0, c1). Returns false when the thread row buffer cannot be allocated. */
bool wui_tk_grid_walk_row(wui_tk_font_instance *font, const wui_tk_grid_view *grid,
                          int32_t row, int32_t c0, int32_t c1, uint32_t flags,
                          const wui_tk_grid_walk_sink *sink);

/* Walks one row of grid with a caller-supplied logical column count cols to
 * avoid querying line_size() a second time. Returns false when the thread row
 * buffer cannot be allocated. */
bool wui_tk_grid_walk_row_cols(wui_tk_font_instance *font, const wui_tk_grid_view *grid,
                               int32_t row, int32_t cols, int32_t c0, int32_t c1,
                               uint32_t flags, const wui_tk_grid_walk_sink *sink);

/* Reserves the thread row buffer and the shaping scratch for cols columns on the
 * calling thread. Returns false when allocation fails. */
bool wui_tk_grid_walk_reserve(int32_t cols);

/* Test hook: makes the next count row-buffer growths fail with an allocation
 * failure. */
void wui_tk_grid_thread_row_test_fail(int count);

/* Returns the thread row buffer with room for cols resolved cells, or NULL when
 * allocation fails. Row walks call it once per row. */
wui_tk_grid_cell *wui_tk_grid_thread_row_cells(int32_t cols);

/* Reserves the thread row buffer for cols resolved cells. */
bool wui_tk_grid_thread_row_reserve(int32_t cols);

#endif /* WUI_TK_ENABLE_CELL_GRID */

#endif /* WUI_TK_RENDER_INTERNAL_GRID_WALK_H */
