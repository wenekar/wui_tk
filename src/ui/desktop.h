#ifndef WUI_TK_UI_DESKTOP_H
#define WUI_TK_UI_DESKTOP_H

#include "wui_tk/css.h"
#include "wui_tk/desktop.h"

#define WUI_TK_DESKTOP_FILE "desktop.css"
#define WUI_TK_DESKTOP_PATH "wui_tk/" WUI_TK_DESKTOP_FILE

/* Appends the desktop's color variables to a sheet owned by the caller. */
wui_tk_status wui_tk_desktop_theme_append(wui_tk_css_sheet *sheet, const wui_tk_desktop_theme *theme);

#endif
