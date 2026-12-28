#ifndef WUI_TK_CHROME_INTERNAL_H
#define WUI_TK_CHROME_INTERNAL_H

#include "wui_tk/chrome.h"
#include "wui_tk/str.h"

typedef struct wui_tk_platform_decoration_env {
    wui_tk_str xdg_current_desktop;
    wui_tk_str xdg_session_desktop;
    wui_tk_str desktop_session;
    wui_tk_str kde_full_session;
    wui_tk_str qt_platform_theme;
    wui_tk_str qt_style_override;
    wui_tk_str gtk_theme;
    wui_tk_str gtk_decoration_layout;
    wui_tk_str kwin_buttons_on_left;
    wui_tk_str kwin_buttons_on_right;
} wui_tk_platform_decoration_env;

/* Resolves a snapshot without reading the process environment or configuration files. */
wui_tk_window_decoration_layout wui_tk_chrome_resolve_layout(
    wui_tk_host_platform platform,
    const wui_tk_platform_decoration_env *env);

#endif
