/* Internal grapheme cluster constants and code-point predicates. */

#ifndef WUI_TK_BASE_UNICODE_GRAPHEME_H
#define WUI_TK_BASE_UNICODE_GRAPHEME_H

#include <stdbool.h>
#include <stdint.h>

#define WUI_TK_GRAPHEME_MAX_LEN 20
#define WUI_TK_GRAPHEME_HANDLE_BASE 0x7F000000u

static inline bool wui_tk_grapheme_is_handle(uint32_t cp) {
    return cp >= WUI_TK_GRAPHEME_HANDLE_BASE;
}

static inline bool wui_tk_grapheme_regional_indicator(uint32_t cp) {
    return cp >= 0x1F1E6u && cp <= 0x1F1FFu;
}

static inline bool wui_tk_grapheme_emoji_modifier(uint32_t cp) {
    return cp >= 0x1F3FBu && cp <= 0x1F3FFu;
}

#endif /* WUI_TK_BASE_UNICODE_GRAPHEME_H */
