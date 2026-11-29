/* Internal Unicode display width and property lookup helpers. */

#ifndef WUI_TK_BASE_UNICODE_WIDTH_H
#define WUI_TK_BASE_UNICODE_WIDTH_H

#include <stdbool.h>
#include <stdint.h>

/* Returns -1 for nonprintable, 0 for zero-width, 1 for narrow, or 2 for wide code points. */
int wui_tk_unicode_width(uint32_t cp);

/* Returns true when cp has the Unicode Extended_Pictographic property. */
bool wui_tk_unicode_extended_pictographic(uint32_t cp);

/* Returns true when cp has the Unicode Emoji_Presentation property. */
bool wui_tk_unicode_emoji_presentation(uint32_t cp);

/* Returns true when cp is a spacing combining mark. */
bool wui_tk_unicode_spacing_mark(uint32_t cp);

#endif /* WUI_TK_BASE_UNICODE_WIDTH_H */
