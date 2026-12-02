/* Optional single-window application runner for immediate and retained UI. */

#ifndef WUI_TK_APP_H
#define WUI_TK_APP_H

#include "wui_tk/file_dialog.h"
#include "wui_tk/imm.h"
#include "wui_tk/widgets.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Native window host selection. AUTO tries the available hosts in platform order. */
typedef enum wui_tk_app_surface {
    WUI_TK_APP_SURFACE_AUTO = 0,
    WUI_TK_APP_SURFACE_YASL,
    WUI_TK_APP_SURFACE_SDL3
} wui_tk_app_surface;

/* Frame presentation backend selection. AUTO prefers GPU presentation with CPU fallback. */
typedef enum wui_tk_app_renderer {
    WUI_TK_APP_RENDERER_AUTO = 0,
    WUI_TK_APP_RENDERER_CPU,
    WUI_TK_APP_RENDERER_VULKAN,
    WUI_TK_APP_RENDERER_METAL
} wui_tk_app_renderer;

/* Active application context. The handle expires when wui_tk_app_run() returns. */
typedef struct wui_tk_app wui_tk_app;

/* Records the immediate-mode UI for one frame. The root slice is already open.
 * The runner calls the function on the UI thread with the descriptor's userdata. */
typedef void (*wui_tk_app_frame_fn)(wui_tk_app *app, wui_tk_imm_ctx *imm, void *userdata);

/* Options for the window and its UI. Supply either frame or a detached root.
 * The runner consumes a valid root once it accepts the descriptor, including on startup failure.
 * Title, app_id, sheet, and userdata are borrowed for the duration of the run.
 * Zero width and height select 800 and 600 logical pixels respectively. A NULL title selects "wui_tk" and
 * a NULL app_id derives the window identity from the title. The theme defaults to dark. */
typedef struct wui_tk_app_desc {
    const char *title;
    const char *app_id;
    wui_tk_vec2i size;
    wui_tk_app_surface surface;
    wui_tk_app_renderer renderer;
    wui_tk_theme_preset theme;
    wui_tk_app_frame_fn frame;
    wui_tk_widget *root;
    const wui_tk_css_sheet *sheet;
    void *userdata;
    /* Runs on the UI thread once the window and UI are ready, before the first frame. */
    void (*start)(wui_tk_app *app, void *userdata);
    /* Runs on the UI thread when the window receives a close or quit request.
     * Return true to allow the loop to exit, or false to keep the window open.
     * NULL allows the close immediately. */
    bool (*close)(void *userdata);
    /* Runs on the UI thread when a started loop finishes, before the runner releases resources. */
    void (*stop)(void *userdata);
} wui_tk_app_desc;

/* Resolved host, renderer, and geometry for the current frame. The platform string
 * is borrowed until wui_tk_app_run() returns. render_ms measures the previous presentation. */
typedef struct wui_tk_app_info {
    wui_tk_app_surface surface;
    wui_tk_app_renderer renderer;
    wui_tk_str platform;
    wui_tk_vec2i size;
    wui_tk_vec2i pixel_size;
    float dpr;
    uint64_t frame_index;
    double render_ms;
} wui_tk_app_info;

/* Opens one window and runs its UI until close or a quit request. Call on the main thread.
 * WUI_TK_SURFACE and WUI_TK_RENDERER override the descriptor for this run.
 * Returns WUI_TK_ERR_INVALID_ARG for an invalid descriptor, unrecognized override, or nested run,
 * WUI_TK_ERR_UNSUPPORTED when no requested presentation path is available,
 * WUI_TK_ERR_OUT_OF_MEMORY on allocation failure, or WUI_TK_ERR_IO on a host failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_app_run(const wui_tk_app_desc *desc);

/* Copies the current frame information into ainfo. Call on the UI thread. Pass NULL
 * for app to query the active run from a retained widget callback. */
WUI_TK_EXPORT void wui_tk_app_get_info(const wui_tk_app *app, wui_tk_app_info *ainfo);

/* Updates the window title text. Call on the UI thread. Pass NULL for app to update
 * the active run from a retained widget callback. Ignores a NULL title. */
WUI_TK_EXPORT void wui_tk_app_set_title(wui_tk_app *app, const char *title);

/* Returns a borrowed native window handle for attaching modal dialogs such as
 * wui_tk_file_dialog_show(). Call on the UI thread. Pass NULL for app to query the
 * active run from a retained widget callback. Returns a zeroed handle when no native
 * handle is available or no run is active. The handle expires when wui_tk_app_run() returns. */
WUI_TK_EXPORT wui_tk_native_window wui_tk_app_native_window(const wui_tk_app *app);

/* Requests that the runner exit after the current callback. Pass NULL on the UI thread
 * to quit the active run from a retained widget callback. */
WUI_TK_EXPORT void wui_tk_app_request_quit(wui_tk_app *app);

/* Requests a frame and wakes an idle window. Can be called from any thread while app is
 * active. When a worker retains the handle, join the worker in the stop callback. */
WUI_TK_EXPORT void wui_tk_app_request_frame(wui_tk_app *app);

#ifdef __cplusplus
}
#endif

#endif
