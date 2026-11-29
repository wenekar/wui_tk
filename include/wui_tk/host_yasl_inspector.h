/* Optional YASL window UI inspector server, overlay, and scene capture API. */

#ifndef WUI_TK_HOST_YASL_INSPECTOR_H
#define WUI_TK_HOST_YASL_INSPECTOR_H

#include "wui_tk/host_yasl.h"
#include "wui_tk/scene.h"
#include "wui_tk/types.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WUI_TK_YASL_DEBUG_MAIN 0

typedef struct wui_tk_yasl_debug_hooks {
    bool (*option_set)(void *ud, const char *key, const char *value);
    void *ud;
} wui_tk_yasl_debug_hooks;

#ifdef WUI_TK_ENABLE_YASL

WUI_TK_EXPORT void wui_tk_yasl_debug_set_hooks(const wui_tk_yasl_debug_hooks *hooks);

WUI_TK_EXPORT bool wui_tk_yasl_debug_server_start(
    struct yasl_loop *loop,
    wui_tk_yasl_host *host,
    const char *path);
WUI_TK_EXPORT void wui_tk_yasl_debug_server_stop(void);

WUI_TK_EXPORT void wui_tk_yasl_debug_end_scene(
    wui_tk_yasl_window *w,
    int surface,
    wui_tk_scene *scene);
WUI_TK_EXPORT void wui_tk_yasl_debug_presented(
    wui_tk_yasl_window *w,
    int surface,
    const wui_tk_yasl_frame *frame);
WUI_TK_EXPORT bool wui_tk_yasl_debug_wants_pixels(
    const wui_tk_yasl_window *w,
    int surface);

WUI_TK_EXPORT void wui_tk_yasl_debug_toggle_overlay(wui_tk_yasl_window *w);

WUI_TK_EXPORT void wui_tk_yasl_debug_destroy(wui_tk_yasl_window *w);

WUI_TK_EXPORT char *wui_tk_yasl_debug_eval(const char *line);

#endif /* WUI_TK_ENABLE_YASL */

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HOST_YASL_INSPECTOR_H */