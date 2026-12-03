/* Core-to-core font SPI for cell-font instances, cell glyphs, and the glyph cache. */

#ifndef WUI_TK_FONT_SPI_CELL_H
#define WUI_TK_FONT_SPI_CELL_H

#include "wui_tk/cell_font.h"
#include "wui_tk/scene.h"
#include "wui_tk/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Style bit flags for monospace cell glyph caching and shaping. */
typedef enum wui_tk_font_style_flag {
    WUI_TK_FONT_STYLE_NONE = 0,
    WUI_TK_FONT_STYLE_BOLD = 1 << 0,
    WUI_TK_FONT_STYLE_ITALIC = 1 << 1,
    WUI_TK_FONT_STYLE_EMOJI = 1 << 6,
    WUI_TK_FONT_STYLE_TEXT = 1 << 7,
    WUI_TK_FONT_STYLE_WIDE = 1 << 8
} wui_tk_font_style_flag;

#define WUI_TK_FONT_STYLE_VARIANT_MASK (WUI_TK_FONT_STYLE_BOLD | WUI_TK_FONT_STYLE_ITALIC)

/* Font face style variant index matching WUI_TK_FONT_STYLE_VARIANT_MASK. */
typedef enum wui_tk_font_variant {
    WUI_TK_FONT_VARIANT_REGULAR = 0,
    WUI_TK_FONT_VARIANT_BOLD = 1,
    WUI_TK_FONT_VARIANT_ITALIC = 2,
    WUI_TK_FONT_VARIANT_BOLD_ITALIC = 3,
    WUI_TK_FONT_VARIANT_COUNT = 4
} wui_tk_font_variant;

WUI_TK_STATIC_ASSERT((unsigned)WUI_TK_FONT_VARIANT_BOLD == (unsigned)WUI_TK_FONT_STYLE_BOLD &&
                     (unsigned)WUI_TK_FONT_VARIANT_ITALIC == (unsigned)WUI_TK_FONT_STYLE_ITALIC &&
                     (unsigned)WUI_TK_FONT_VARIANT_BOLD_ITALIC == (unsigned)WUI_TK_FONT_STYLE_VARIANT_MASK &&
                     WUI_TK_FONT_VARIANT_COUNT == WUI_TK_FONT_STYLE_VARIANT_MASK + 1,
                     "wui_tk_font_variant must match wui_tk_font_style_flag variant bits");

WUI_TK_STATIC_ASSERT((unsigned)WUI_TK_CELL_STYLE_BOLD == (unsigned)WUI_TK_FONT_STYLE_BOLD &&
                     (unsigned)WUI_TK_CELL_STYLE_ITALIC == (unsigned)WUI_TK_FONT_STYLE_ITALIC &&
                     (unsigned)WUI_TK_CELL_STYLE_EMOJI == (unsigned)WUI_TK_FONT_STYLE_EMOJI &&
                     (unsigned)WUI_TK_CELL_STYLE_TEXT == (unsigned)WUI_TK_FONT_STYLE_TEXT &&
                     (unsigned)WUI_TK_CELL_STYLE_WIDE == (unsigned)WUI_TK_FONT_STYLE_WIDE &&
                     (unsigned)WUI_TK_CELL_STYLE_VARIANT_MASK == (unsigned)WUI_TK_FONT_STYLE_VARIANT_MASK,
                     "public cell style flags must match wui_tk_font_style_flag");

WUI_TK_STATIC_ASSERT((unsigned)WUI_TK_GRID_TEXT_BOLD == (unsigned)WUI_TK_FONT_STYLE_BOLD &&
                     (unsigned)WUI_TK_GRID_TEXT_ITALIC == (unsigned)WUI_TK_FONT_STYLE_ITALIC,
                     "scene grid text style bits must match the font variant bits");

static inline wui_tk_font_variant wui_tk_font_variant_of(uint16_t style) {
    return (wui_tk_font_variant)(style & WUI_TK_FONT_STYLE_VARIANT_MASK);
}

static inline uint16_t wui_tk_font_style_of_grid_text(uint16_t grid_text_flags) {
    return (uint16_t)(grid_text_flags & WUI_TK_FONT_STYLE_VARIANT_MASK);
}

/* Cell dimensions and baseline metrics in device pixels for a font instance. */
typedef struct wui_tk_cell_metrics {
    int cell_w;
    int cell_h;
    int baseline;
    int pixel_size;
    int ink_rows;
} wui_tk_cell_metrics;

/* Opaque handle representing a reference-counted cell/text font instance with cached glyphs. */
typedef struct wui_tk_font_instance wui_tk_font_instance;

static inline const wui_tk_cell_metrics *wui_tk_font_instance_metrics(const wui_tk_font_instance *fi) {
    return (const wui_tk_cell_metrics *)fi;
}

/* One 64-byte rasterized cell glyph holding alpha, optional subpixel RGB coverage, optional ARGB color,
 * and per-row 64-column ink bitmasks. Zero-initialized {0} is empty. */
typedef struct wui_tk_glyph {
    uint64_t *row_masks;
    uint8_t **alpha;
    uint8_t **subpx;
    uint32_t *color;
    void *raster;
    uint32_t raster_capacity;
    uint32_t color_capacity;
    uint32_t subpx_capacity;
    uint16_t width;
    uint16_t height;
    uint16_t mask_words : 11;
    uint16_t has_color : 1;
    uint16_t has_subpx_ink : 1;
    int16_t x_offset;
    int16_t y_offset;
    int16_t advance;
} wui_tk_glyph;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_glyph) == 64, "wui_tk_glyph must fit in one 64-byte cacheline");

static inline uint64_t *wui_tk_glyph_mask(const wui_tk_glyph *g, int y) {
    return g->row_masks + (size_t)y * (size_t)g->mask_words;
}

/* Borrowed shaped cell run emitted by wui_tk_glyph_cache_shape_segment_notiles(). */
typedef struct wui_tk_glyph_span {
    int start;
    int count;
    const wui_tk_glyph *cells;
    const uint32_t *tiles;
    uint64_t id;
} wui_tk_glyph_span;

typedef void (*wui_tk_glyph_span_fn)(void *ctx, const wui_tk_glyph_span *span);

wui_tk_font_instance *wui_tk_grid_font_resolve(
    wui_tk_font_session *session,
    const wui_tk_grid_font *font);
wui_tk_font_session *wui_tk_font_instance_session(const wui_tk_font_instance *fi);
uint64_t wui_tk_font_instance_cache_key(const wui_tk_font_instance *fi);

bool wui_tk_font_thread_attach(wui_tk_font_session *session);
void wui_tk_font_thread_detach(void);

void wui_tk_glyph_cache_set_parallel(wui_tk_font_session *session, bool on);
void wui_tk_glyph_cache_flush_deferred(void);
void wui_tk_glyph_cache_flush_frame(wui_tk_font_session *session);
void wui_tk_glyph_cache_thread_detach(void);

const wui_tk_glyph *wui_tk_glyph_cache_fetch(
    wui_tk_font_instance *fi,
    uint32_t cp,
    uint16_t style);
void wui_tk_glyph_cache_shape_segment_notiles(
    wui_tk_font_instance *fi,
    const uint32_t *cps,
    int count,
    uint16_t style,
    wui_tk_glyph_span_fn emit,
    void *ctx);
bool wui_tk_glyph_cache_reserve_segment(int count);

uint32_t wui_tk_glyph_intern_epoch(const wui_tk_font_session *session);
bool wui_tk_is_cell_aligned_symbol(uint32_t cp);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_SPI_CELL_H */
