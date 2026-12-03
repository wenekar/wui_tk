/* Compile-time check keeping internal grid shaping flags aligned with cell-font style flags. */

#ifndef WUI_TK_FONT_INTERNAL_STYLE_H
#define WUI_TK_FONT_INTERNAL_STYLE_H

#include "font/internal/font_system.h"
#include "font/spi/cell.h"

WUI_TK_STATIC_ASSERT((unsigned)WUI_TK_GRID_BOLD == (unsigned)WUI_TK_FONT_STYLE_BOLD &&
                     (unsigned)WUI_TK_GRID_ITALIC == (unsigned)WUI_TK_FONT_STYLE_ITALIC &&
                     (unsigned)WUI_TK_GRID_EMOJI == (unsigned)WUI_TK_FONT_STYLE_EMOJI &&
                     (unsigned)WUI_TK_GRID_TEXT == (unsigned)WUI_TK_FONT_STYLE_TEXT &&
                     (unsigned)WUI_TK_GRID_WIDE == (unsigned)WUI_TK_FONT_STYLE_WIDE,
                     "wui_tk_grid_style_flag must match wui_tk_font_style_flag");

#endif /* WUI_TK_FONT_INTERNAL_STYLE_H */
