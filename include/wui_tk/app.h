/* Optional single-window application runner for retained UI. */

#ifndef WUI_TK_APP_H
#define WUI_TK_APP_H

#include "wui_tk/file_dialog.h"
#include "wui_tk/font.h"
#include "wui_tk/platform.h"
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

/* Configuration descriptor for the window and its retained widget tree. Pass a detached root
 * widget in root. The runner takes ownership of a valid root once it accepts the descriptor,
 * including on startup failure. Title, app_id, sheet, fonts, userdata, and observer->userdata
 * are borrowed for the duration of the run; *observer is copied by value when non-NULL. When
 * fonts is NULL, wui_tk_app_run() creates a session for the run and destroys it after the
 * window and renderer close; when fonts is non-NULL, the runner borrows it without destroying
 * it on exit. Zero width and height select 800 and 600 logical pixels respectively. A NULL
 * title selects "wui_tk", a NULL app_id derives the window identity from the title, and theme
 * defaults to WUI_TK_THEME_DARK. */
typedef struct wui_tk_app_desc {
    const char *title;
    const char *app_id;
    wui_tk_vec2i size;
    wui_tk_app_surface surface;
    wui_tk_app_renderer renderer;
    wui_tk_theme_preset theme;
    wui_tk_widget *root;
    const wui_tk_css_sheet *sheet;
    /* Optional borrowed font session for the run, or NULL to let wui_tk_app_run() own one. */
    wui_tk_font_session *fonts;
    /* Optional host telemetry observer copied by value for the run, or NULL to disable. */
    const wui_tk_host_observer *observer;
    void *userdata;
    /* Runs on the UI thread once the window and UI are ready, before the first frame. */
    void (*start)(wui_tk_app *app, void *userdata);
    /* Runs on the UI thread when the window receives a close or quit request.
     * Return true to allow the loop to exit, or false to keep the window open.
     * A NULL callback allows the close immediately. */
    bool (*close)(void *userdata);
    /* Runs on the UI thread when a started loop finishes, before the runner releases resources. */
    void (*stop)(void *userdata);
} wui_tk_app_desc;

/* Resolved host, renderer, and geometry for the current frame. The platform string is borrowed
 * until wui_tk_app_run() returns. render_ms measures the previous presentation in milliseconds. */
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

/* Opens a single window and runs its retained UI until close or a quit request. Call on the main
 * thread. WUI_TK_SURFACE and WUI_TK_RENDERER override the descriptor for this run.
 * Errors: WUI_TK_ERR_INVALID_ARG when desc or desc->root is NULL, root is attached or destroyed,
 * an override is unrecognized, or a run is already active; WUI_TK_ERR_UNSUPPORTED when no
 * requested presentation path is available; WUI_TK_ERR_OUT_OF_MEMORY on allocation failure;
 * WUI_TK_ERR_IO on a host failure. */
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

/* Returns the borrowed font session of app, or NULL when no run is active. Call on the UI
 * thread. Pass NULL for app to query the active run from a retained widget callback. The
 * returned session stays valid until wui_tk_app_run() returns. */
WUI_TK_EXPORT wui_tk_font_session *wui_tk_app_fonts(const wui_tk_app *app);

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
