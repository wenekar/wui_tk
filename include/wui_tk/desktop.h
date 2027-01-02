/* Shared desktop colors for toolkit applications. */
#ifndef WUI_TK_DESKTOP_H
#define WUI_TK_DESKTOP_H

#include "wui_tk/css.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Published palette relative to the Linux user configuration directory. */
#define WUI_TK_DESKTOP_PATH "wui_tk/desktop.css"

/* A complete desktop palette, copied by value. The desktop supplies opaque
 * window colors. Light themes use light backgrounds and dark text. */
typedef struct wui_tk_desktop_theme {
    wui_tk_palette palette;
    wui_tk_color accent_fg;
    wui_tk_color surface_active;
    wui_tk_color selection_bg;
    bool light;
} wui_tk_desktop_theme;

/* Appends the desktop color variables and resolves existing CSS against them.
 * Borrows theme for this call. Pass a caller-owned sheet. Returns a CSS error
 * on failure or WUI_TK_ERR_INVALID_ARG for a NULL argument. */
WUI_TK_EXPORT wui_tk_status wui_tk_css_append_desktop_theme(
    wui_tk_css_sheet *sheet, const wui_tk_desktop_theme *theme);

/* Reads the Linux user's published colors into atheme. Returns WUI_TK_ERR_NOT_FOUND
 * before the first publication, WUI_TK_ERR_VALIDATION for an invalid file,
 * WUI_TK_ERR_IO for a read failure,
 * WUI_TK_ERR_OUT_OF_MEMORY for an allocation failure, WUI_TK_ERR_INVALID_ARG for NULL, or
 * WUI_TK_ERR_UNSUPPORTED on other platforms. Failure preserves *atheme. */
WUI_TK_EXPORT wui_tk_status wui_tk_desktop_theme_load(wui_tk_desktop_theme *atheme);

/* Atomically publishes the Linux user's colors in the XDG configuration directory.
 * Borrows theme for this call. Unchanged colors leave the file intact. Returns
 * WUI_TK_ERR_INVALID_ARG for NULL, WUI_TK_ERR_IO on failure to replace the file,
 * or WUI_TK_ERR_UNSUPPORTED on other platforms. */
WUI_TK_EXPORT wui_tk_status wui_tk_desktop_theme_publish(const wui_tk_desktop_theme *theme);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_DESKTOP_H */
