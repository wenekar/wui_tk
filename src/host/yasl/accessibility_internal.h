#ifndef WUI_TK_HOST_YASL_ACCESSIBILITY_INTERNAL_H
#define WUI_TK_HOST_YASL_ACCESSIBILITY_INTERNAL_H

#include "wui_tk/accessibility.h"

struct yasl_loop;
struct yasl_surface;

const wui_tk_accessibility_provider_ops *wui_tk_yasl_accessibility_provider_ops(void);
void wui_tk_yasl_accessibility_set_loop(struct yasl_loop *loop);
void *wui_tk_yasl_accessibility_native_handle(struct yasl_surface *s);
void wui_tk_yasl_accessibility_set_menu_popup_depth(
    const wui_tk_accessibility_provider *provider,
    int depth);

#endif /* WUI_TK_HOST_YASL_ACCESSIBILITY_INTERNAL_H */