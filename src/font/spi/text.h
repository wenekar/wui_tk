/* Core-to-core font SPI for proportional text shaping and cap-metric prewarming. */

#ifndef WUI_TK_FONT_SPI_TEXT_H
#define WUI_TK_FONT_SPI_TEXT_H

#include "font/spi/atlas.h"
#include "wui_tk/arena.h"
#include "wui_tk/geom.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Default base UI font size in logical pixels when a caller passes 0. */
#define WUI_TK_FONT_DEFAULT_SIZE_PX 13.0f

/* Generational handle identifying a registered font source inside a font system.
 * Zero-initialized {0, 0} represents the nil font face sentinel. */
typedef struct wui_tk_font_face {
    uint32_t index;
    uint32_t generation;
} wui_tk_font_face;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_font_face) == 8, "wui_tk_font_face must be 8 bytes");

/* Bit flags describing shaped or rasterized glyphs in wui_tk_shaped_glyph.flags. */
typedef enum wui_tk_glyph_flag {
    WUI_TK_GLYPH_NONE = 0,
    WUI_TK_GLYPH_VISIBLE = 1 << 0,
    WUI_TK_GLYPH_MISSING = 1 << 1,
    WUI_TK_GLYPH_COLOR = 1 << 2,
    WUI_TK_GLYPH_SUBPX = 1 << 3,
    WUI_TK_GLYPH_FALLBACK_5X7 = 1 << 4
} wui_tk_glyph_flag;

/* Bounding box and line statistics computed by proportional measurement and shaping. */
typedef struct wui_tk_text_bounds {
    float width;
    float height;
    float ink_min_x;
    float ink_min_y;
    float ink_max_x;
    float ink_max_y;
    float cap_center_y;
    uint32_t line_count;
    uint32_t glyph_count;
} wui_tk_text_bounds;

/* Placed and atlas-backed shaped glyph produced by proportional or grid shaping.
 * Zero-initialized {0} represents an empty invisible glyph. */
typedef struct wui_tk_shaped_glyph {
    uint32_t codepoint;
    uint32_t glyph_index;
    uint32_t byte_offset;
    uint32_t cluster;
    wui_tk_font_face face;
    wui_tk_rect2f quad;
    wui_tk_rect2f local_ink;
    float advance_x;
    float offset_x;
    float offset_y;
    float cap_top_offset;
    float cap_bottom_offset;
    int16_t atlas_x;
    int16_t atlas_y;
    uint16_t atlas_width;
    uint16_t atlas_height;
    uint16_t uv_min_x;
    uint16_t uv_min_y;
    uint16_t uv_max_x;
    uint16_t uv_max_y;
    uint16_t flags;
    uint8_t source_index;
    uint8_t phase;
} wui_tk_shaped_glyph;

/* Prewarms cap-center and baseline metrics for standard UI sizes (Small, Body, Title, Hero)
 * scaled by scale across all roles that have registered explicit font sources. */
void wui_tk_font_prepare_cap_metrics(wui_tk_font_system *sys, float scale);

/* Shapes and places UTF-8 text into storage allocated from arena.
 * Returned *out_glyphs stays valid until arena is reset, rewound, or destroyed.
 * Never reads utf8.data when utf8.len == 0. */
wui_tk_status wui_tk_font_shape_run_arena(
    wui_tk_font_system *sys,
    uint32_t role,
    float size_px,
    wui_tk_vec2f origin,
    wui_tk_str utf8,
    float wrap_width_px,
    wui_tk_arena *arena,
    wui_tk_shaped_glyph **out_glyphs,
    uint32_t *out_count,
    wui_tk_text_bounds *out_bounds);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FONT_SPI_TEXT_H */
