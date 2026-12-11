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

/* Copies *hooks into the inspector hook storage when hooks is non-NULL and
 * clears the inspector hook storage when hooks is NULL; when hooks is non-NULL,
 * keep the user data referenced by hooks->ud alive while the copied hooks are
 * installed. */
WUI_TK_EXPORT void wui_tk_yasl_debug_set_hooks(const wui_tk_yasl_debug_hooks *hooks);

/* Binds a listening Unix socket at path on loop for host, starts the inspector
 * server for host, and sets debug_capture in host; pass a non-NULL host.
 * Returns false when the inspector server is already running, path is NULL or
 * empty, path is too long, clearing a stale socket at path fails, socket
 * creation or binding with listen fails, or adding the socket to loop fails. */
WUI_TK_EXPORT bool wui_tk_yasl_debug_server_start(
    struct yasl_loop *loop,
    wui_tk_yasl_host *host,
    const char *path);
/* Stops the inspector server, closes the clients and pending requests of the
 * inspector server, cancels the timers and the loop watch of the inspector
 * server, closes the listening socket of the inspector server, unlinks the
 * socket path of the inspector server, and clears debug_capture in the host of
 * the inspector server. Does nothing when the inspector server is not running. */
WUI_TK_EXPORT void wui_tk_yasl_debug_server_stop(void);

/* Copies scene into the debug capture slot surface of w and appends the debug
 * overlay of w to scene when the debug overlay of w is enabled. Does nothing
 * when surface is negative or beyond the debug surface range of w, w is not
 * being captured, or debug state allocation for w fails. */
WUI_TK_EXPORT void wui_tk_yasl_debug_end_scene(
    wui_tk_yasl_window *w,
    int surface,
    wui_tk_scene *scene);
/* Completes each pending inspector request that matches w and surface and
 * answers each pending client request that matches w and surface with frame.
 * Does nothing when no pending inspector request matches w and surface. */
WUI_TK_EXPORT void wui_tk_yasl_debug_presented(
    wui_tk_yasl_window *w,
    int surface,
    const wui_tk_yasl_frame *frame);
/* Returns true when a pending screenshot request matches w and surface. Returns
 * false when no pending screenshot request matches w and surface. */
WUI_TK_EXPORT bool wui_tk_yasl_debug_wants_pixels(
    const wui_tk_yasl_window *w,
    int surface);

/* Toggles the debug overlay of w between disabled and the default debug overlay
 * flags and requests a redraw of each existing debug surface of w. Does nothing
 * when w has no mounted UI or debug state allocation for w fails. */
WUI_TK_EXPORT void wui_tk_yasl_debug_toggle_overlay(wui_tk_yasl_window *w);

/* Answers each pending inspector client request for w with a window closed
 * error, completes each pending inspector request for w, and frees the debug
 * state of w. Leaves pending inspector requests for other windows unchanged. */
WUI_TK_EXPORT void wui_tk_yasl_debug_destroy(wui_tk_yasl_window *w);

/* Evaluates line as an inspector command in process and returns the output
 * string produced for line. The caller owns a non-NULL returned string and
 * releases the string with free(); returns NULL when line is NULL or blank,
 * when the command produces no output, or when output allocation fails. */
WUI_TK_EXPORT char *wui_tk_yasl_debug_eval(const char *line);

#endif /* WUI_TK_ENABLE_YASL */

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HOST_YASL_INSPECTOR_H */