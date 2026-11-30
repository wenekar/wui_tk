/* Internal cell style flags and font variant indices, with the compile-time checks that
 * keep them identical to the public WUI_TK_CELL_STYLE_* (grid.h) and WUI_TK_GRID_TEXT_*
 * (scene.h) bits and to the scene font system's WUI_TK_GRID_* grid shaping flags. */

#ifndef WUI_TK_FONT_INTERNAL_STYLE_H
#define WUI_TK_FONT_INTERNAL_STYLE_H

#include "font/internal/font_system.h"
#include "wui_tk/grid.h"
#include "wui_tk/scene.h"
#include "wui_tk/types.h"

#include <stdint.h>

/* Style bitflags for monospace cell glyph caching and shaping. */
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

/* Extracts the bold/italic variant index from cell style flags. */
static inline wui_tk_font_variant wui_tk_font_variant_of(uint16_t style) {
    return (wui_tk_font_variant)(style & WUI_TK_FONT_STYLE_VARIANT_MASK);
}

#ifdef WUI_TK_ENABLE_CELL_GRID
WUI_TK_STATIC_ASSERT((unsigned)WUI_TK_CELL_STYLE_BOLD == (unsigned)WUI_TK_FONT_STYLE_BOLD &&
                     (unsigned)WUI_TK_CELL_STYLE_ITALIC == (unsigned)WUI_TK_FONT_STYLE_ITALIC &&
                     (unsigned)WUI_TK_CELL_STYLE_EMOJI == (unsigned)WUI_TK_FONT_STYLE_EMOJI &&
                     (unsigned)WUI_TK_CELL_STYLE_TEXT == (unsigned)WUI_TK_FONT_STYLE_TEXT &&
                     (unsigned)WUI_TK_CELL_STYLE_WIDE == (unsigned)WUI_TK_FONT_STYLE_WIDE &&
                     (unsigned)WUI_TK_CELL_STYLE_VARIANT_MASK == (unsigned)WUI_TK_FONT_STYLE_VARIANT_MASK,
                     "public cell style flags must match wui_tk_font_style_flag");
#endif /* WUI_TK_ENABLE_CELL_GRID */

WUI_TK_STATIC_ASSERT((unsigned)WUI_TK_GRID_BOLD == (unsigned)WUI_TK_FONT_STYLE_BOLD &&
                     (unsigned)WUI_TK_GRID_ITALIC == (unsigned)WUI_TK_FONT_STYLE_ITALIC &&
                     (unsigned)WUI_TK_GRID_EMOJI == (unsigned)WUI_TK_FONT_STYLE_EMOJI &&
                     (unsigned)WUI_TK_GRID_TEXT == (unsigned)WUI_TK_FONT_STYLE_TEXT &&
                     (unsigned)WUI_TK_GRID_WIDE == (unsigned)WUI_TK_FONT_STYLE_WIDE,
                     "wui_tk_grid_style_flag must match wui_tk_font_style_flag");

WUI_TK_STATIC_ASSERT((unsigned)WUI_TK_GRID_TEXT_BOLD == (unsigned)WUI_TK_FONT_STYLE_BOLD &&
                     (unsigned)WUI_TK_GRID_TEXT_ITALIC == (unsigned)WUI_TK_FONT_STYLE_ITALIC,
                     "scene grid text style bits must match the font variant bits");

/* Returns the WUI_TK_FONT_STYLE_* flags of wui_tk_grid_text flags: the bold and italic
 * bits, which the check above keeps identical, with every other bit cleared. */
static inline uint16_t wui_tk_font_style_of_grid_text(uint16_t grid_text_flags) {
    return (uint16_t)(grid_text_flags & WUI_TK_FONT_STYLE_VARIANT_MASK);
}

#endif /* WUI_TK_FONT_INTERNAL_STYLE_H */
