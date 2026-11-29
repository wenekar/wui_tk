#ifndef WUI_TK_HOST_YASL_DEBUG_INTERNAL_H
#define WUI_TK_HOST_YASL_DEBUG_INTERNAL_H

#include "wui_tk/audit.h"
#include "wui_tk/host_yasl_inspector.h"
#include "wui_tk/input.h"
#include "wui_tk/platform.h"
#include "wui_tk/scene.h"
#include "host/yasl/internal.h"

#define WUI_TK_YASL_DBG_SURFACES (1 + WUI_TK_MENU_MAX_LEVELS)

struct wui_tk_yasl_debug {
    wui_tk_scene scene[WUI_TK_YASL_DBG_SURFACES];
    wui_tk_debug_overlay overlay;
    wui_tk_input_shortcut_state keys;
    wui_tk_input_queue scratch;
    bool captured[WUI_TK_YASL_DBG_SURFACES];
};

struct wui_tk_yasl_dbg_client {
    struct wui_tk_yasl_dbg_client *next;
    int fd;
    int watch;              /* yasl watch ID; 0 when the client has no watch */
    char *in;
    size_t in_len;
    size_t in_cap;
    char *out;
    size_t out_len;
    size_t out_cap;
    size_t out_off;         /* out[out_off..out_len) waits to be sent */
    bool waiting;           /* a command awaits a frame */
    bool read_closed;       /* the client sent EOF and sends no more input */
    bool dead;
};

enum wui_tk_yasl_dbg_pending_kind {
    WUI_TK_YASL_DBG_PENDING_FRAME,
    WUI_TK_YASL_DBG_PENDING_SHOT
};

void wui_tk_yasl_debug_free(wui_tk_yasl_window *w);
struct wui_tk_yasl_debug *wui_tk_yasl_dbg_state(wui_tk_yasl_window *w);
bool wui_tk_yasl_dbg_surface_exists(const wui_tk_yasl_window *w, int surface);
wui_tk_debug_view wui_tk_yasl_dbg_view(wui_tk_yasl_window *w, int surface);
void wui_tk_yasl_dbg_redraw(wui_tk_yasl_window *w, int surface);
bool wui_tk_yasl_dbg_inject(wui_tk_yasl_window *w, const wui_tk_input_event *ev);
bool wui_tk_yasl_dbg_inject_scratch(wui_tk_yasl_window *w);

bool wui_tk_yasl_dbg_run_line(struct wui_tk_yasl_dbg_client *c, char *line);

const wui_tk_yasl_debug_hooks *wui_tk_yasl_dbg_hooks(void);
void wui_tk_yasl_dbg_reply_ok(
    struct wui_tk_yasl_dbg_client *c,
    wui_tk_json_writer *result);
void wui_tk_yasl_dbg_reply_err(
    struct wui_tk_yasl_dbg_client *c,
    const char *msg);
bool wui_tk_yasl_dbg_pending_add(
    struct wui_tk_yasl_dbg_client *c,
    wui_tk_yasl_window *w,
    int surface,
    enum wui_tk_yasl_dbg_pending_kind kind,
    const char *path,
    char *err,
    size_t err_size);

#endif /* WUI_TK_HOST_YASL_DEBUG_INTERNAL_H */