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

/* Callback invoked on the UI thread by the application runner between host event dispatches. */
typedef void (*wui_tk_app_task_fn)(wui_tk_app *app, void *userdata);

/* Timer ID scoped to a single run. Zero represents no timer. */
typedef uint64_t wui_tk_app_timer_id;

/* Configuration descriptor for the window and its retained widget tree. Pass a detached root
 * widget in root. The runner takes ownership of a valid root once it accepts the descriptor,
 * including on startup failure. Title, app_id, sheet, fonts, userdata, and observer->userdata
 * are borrowed for the duration of the run. The runner copies *observer when non-NULL. When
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
    /* Optional compiled stylesheet. The runner generates theme rules when sheet is NULL. */
    const wui_tk_css_sheet *sheet;
    /* Optional NUL-terminated CSS borrowed for the run. The runner applies the rules after
     * core and theme rules or the supplied stylesheet, including when the theme changes. */
    const char *css;
    /* Receives CSS diagnostics during startup with userdata. NULL reports them to stderr. */
    wui_tk_css_diagnostic_fn css_diagnostic;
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
 * requested presentation path is available, WUI_TK_ERR_OUT_OF_MEMORY on allocation failure,
 * WUI_TK_ERR_VALIDATION for a CSS syntax error, or WUI_TK_ERR_IO on a host failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_app_run(const wui_tk_app_desc *desc);

/* Copies the current frame information into ainfo. Call on the UI thread. Pass NULL
 * for app to query the active run from a retained widget callback. */
WUI_TK_EXPORT void wui_tk_app_get_info(const wui_tk_app *app, wui_tk_app_info *ainfo);

/* Updates the window title text. Call on the UI thread. Pass NULL for app to update
 * the active run from a retained widget callback. Ignores a NULL title. */
WUI_TK_EXPORT void wui_tk_app_set_title(wui_tk_app *app, const char *title);

/* Uses the Linux desktop colors until the next successful wui_tk_app_set_theme().
 * Call on the UI thread, usually from start. NULL selects the current run.
 * A missing palette restores the last explicit theme or the initial preset.
 * The YASL host watches for updates when available. Other hosts and runs without
 * a watch can call again to refresh. Returns WUI_TK_OK on success, including
 * a missing palette, WUI_TK_ERR_INVALID_ARG outside a run, or the load or CSS
 * error on failure. Invalid updates leave the last good colors in place. */
WUI_TK_EXPORT wui_tk_status wui_tk_app_follow_desktop_theme(wui_tk_app *app);

/* Stops following the desktop and resolves application CSS against theme. A compiled
 * stylesheet supplies the CSS theme rules when present. Call on the UI thread and pass
 * NULL for app to use the current run. Returns WUI_TK_ERR_INVALID_ARG for an inactive
 * run or invalid theme, WUI_TK_ERR_OUT_OF_MEMORY on allocation failure, or
 * WUI_TK_ERR_VALIDATION for invalid CSS. The previous theme survives failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_app_set_theme(wui_tk_app *app, wui_tk_theme_preset theme);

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

/* Queues fn on the UI thread and wakes the runner even when the window is suspended.
 * Queued callbacks run in enqueue order. Pass NULL for app on the UI thread to use
 * the current run. Workers must pass the handle from start and join in stop. Keep
 * userdata valid through the callback or until stop if the run ends first. Returns
 * WUI_TK_ERR_INVALID_ARG for a missing callback or inactive run, or
 * WUI_TK_ERR_OUT_OF_MEMORY if the callback cannot be queued. */
WUI_TK_EXPORT wui_tk_status wui_tk_app_post(
    wui_tk_app *app, wui_tk_app_task_fn fn, void *userdata);

/* Schedules fn once on the UI thread, at least delay_ms after the call. Call on the
 * UI thread and pass NULL for app to use the current run. The runner borrows userdata
 * through the callback, cancellation, or stop. Writes the ID to atimer when non-NULL
 * and clears it on failure. Returns WUI_TK_ERR_INVALID_ARG for a missing callback or
 * inactive run, WUI_TK_ERR_OUT_OF_MEMORY if the timer cannot be allocated, or
 * WUI_TK_ERR_OVERFLOW if the run has exhausted its timer IDs. */
WUI_TK_EXPORT wui_tk_status wui_tk_app_timer(
    wui_tk_app *app, uint32_t delay_ms, wui_tk_app_task_fn fn, void *userdata,
    wui_tk_app_timer_id *atimer);

/* Cancels a pending timer on the UI thread. Pass NULL for app to use the current run.
 * Returns false when the run has no pending timer with that ID. */
WUI_TK_EXPORT bool wui_tk_app_cancel_timer(wui_tk_app *app, wui_tk_app_timer_id timer);

#ifdef __cplusplus
}
#endif

#endif
