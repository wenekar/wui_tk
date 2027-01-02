/* Optional YASL native window host adapter and window/UI bridge. */

#ifndef WUI_TK_HOST_YASL_H
#define WUI_TK_HOST_YASL_H

#include "wui_tk/css.h"
#include "wui_tk/damage.h"
#include "wui_tk/font.h"
#include "wui_tk/geom.h"
#include "wui_tk/grid.h"
#include "wui_tk/input.h"
#include "wui_tk/palette.h"
#include "wui_tk/platform.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct yasl_loop;
struct yasl_surface;
struct yasl_event;
struct yasl_surface_info;

typedef struct wui_tk_yasl_window wui_tk_yasl_window;
typedef struct wui_tk_yasl_ui wui_tk_yasl_ui;
typedef struct wui_tk_yasl_present_watch wui_tk_yasl_present_watch;
typedef struct wui_tk_yasl_observer_box wui_tk_yasl_observer_box;

/* Selection clipboard kind matching yasl_selection 1:1. */
typedef enum wui_tk_yasl_selection {
    WUI_TK_YASL_CLIPBOARD = 0,
    WUI_TK_YASL_PRIMARY = 1
} wui_tk_yasl_selection;

/* Titlebar overlay style matching yasl_titlebar_style 1:1. */
typedef enum wui_tk_yasl_titlebar_style {
    WUI_TK_YASL_TITLEBAR_SYSTEM = 0,
    WUI_TK_YASL_TITLEBAR_TRANSPARENT = 1,
    WUI_TK_YASL_TITLEBAR_BUTTONS = 2
} wui_tk_yasl_titlebar_style;

/* Drag action kind matching yasl_drop_action 1:1. */
typedef enum wui_tk_yasl_drop_action {
    WUI_TK_YASL_DROP_OVER = 0,
    WUI_TK_YASL_DROP_LEAVE = 1,
    WUI_TK_YASL_DROP_RELEASE = 2,
    WUI_TK_YASL_DROP_CANCEL = 3
} wui_tk_yasl_drop_action;

/* Surface geometry and state snapshot matching yasl_surface_info 1:1. */
typedef struct wui_tk_yasl_geometry_info {
    int width;
    int height;
    int pixel_width;
    int pixel_height;
    double scale;
    unsigned state;
    int titlebar_height;
    int controls_x;
    int controls_y;
    int controls_width;
    int controls_height;
} wui_tk_yasl_geometry_info;


struct wui_tk_loop_worker;

/* Runs on the worker thread and returns one result pointer. */
typedef void *(*wui_tk_loop_work_fn)(void *arg);

/* Runs on the loop thread after the work is done. */
typedef void (*wui_tk_loop_work_done_fn)(void *arg, void *result);

/* Runs on the loop thread for work whose result is never delivered. */
typedef void (*wui_tk_loop_work_cancel_fn)(void *arg, void *result);

typedef struct wui_tk_loop_work {
    wui_tk_loop_work_fn run;
    wui_tk_loop_work_done_fn done;
    wui_tk_loop_work_cancel_fn cancel;
    void *arg;
} wui_tk_loop_work;

/* Creates a worker for loop; returns NULL on failure (errno set). */
WUI_TK_EXPORT struct wui_tk_loop_worker *wui_tk_loop_worker_create(struct yasl_loop *loop);

/* Stops the worker on the loop thread, cancelling pending items, and frees it. */
WUI_TK_EXPORT void wui_tk_loop_worker_destroy(struct wui_tk_loop_worker *worker);

/* Queues work and wakes the worker without waiting; returns 0 or -1 with errno. */
WUI_TK_EXPORT int wui_tk_loop_worker_submit(
    struct wui_tk_loop_worker *worker,
    const wui_tk_loop_work *work);


struct wui_tk_fs_watch;

typedef enum wui_tk_fs_watch_event {
    WUI_TK_FS_WATCH_CREATED = 1u << 0,
    WUI_TK_FS_WATCH_MODIFIED = 1u << 1,
    WUI_TK_FS_WATCH_DELETED = 1u << 2,
    WUI_TK_FS_WATCH_MOVED_FROM = 1u << 3,
    WUI_TK_FS_WATCH_MOVED_TO = 1u << 4
} wui_tk_fs_watch_event;

/* Runs on the loop thread. path is valid until the callback returns. */
typedef void (*wui_tk_fs_watch_fn)(void *context, const char *path, unsigned events);

/* Watches a file or directory on the loop thread; returns NULL with errno on failure. */
WUI_TK_EXPORT struct wui_tk_fs_watch *wui_tk_fs_watch_add(
    struct yasl_loop *loop,
    const char *path,
    wui_tk_fs_watch_fn callback,
    void *context);

/* Watches the Linux desktop color file across atomic replacements, including its
 * first creation. Creates its XDG configuration directory if needed. Register on
 * the loop thread before loading the initial palette. The callback runs on that
 * thread and borrows path for the call. Keep context alive until removing the
 * watch with wui_tk_fs_watch_remove(). Returns NULL with errno on failure or
 * when the platform lacks support. */
WUI_TK_EXPORT struct wui_tk_fs_watch *wui_tk_yasl_watch_desktop_theme(
    struct yasl_loop *loop, wui_tk_fs_watch_fn callback, void *context);

/* Stops the watch and frees it (safe to call from inside a watch callback). */
WUI_TK_EXPORT void wui_tk_fs_watch_remove(struct wui_tk_fs_watch *watch);


#ifdef WUI_TK_ENABLE_YASL
/* Translates a yasl_event into a wui_tk_ui_event; returns true when translated. */
WUI_TK_EXPORT bool wui_tk_host_yasl_translate_event(
    const struct yasl_event *event,
    uint64_t time_ms,
    wui_tk_ui_event *out_event);
#endif


#ifdef WUI_TK_ENABLE_YASL

#define WUI_TK_YASL_DEFAULT_COLS 132
#define WUI_TK_YASL_DEFAULT_ROWS 42

typedef struct wui_tk_yasl_config {
    char *font_family;
    wui_tk_vec2i size;
    int font_size;
    int menu_hover_delay_ms;
    bool fullscreen;
    bool tearing;
} wui_tk_yasl_config;

typedef struct wui_tk_yasl_host_hooks {
    void (*empty)(void *ud, wui_tk_yasl_window *last);
    /* The close request of one window. Return false to keep it open. The
     * host asks again on the next request. Without this hook the window
     * closes. */
    bool (*close)(void *ud, wui_tk_yasl_window *w);
    /* A quit request. Return false to cancel the quit. The host asks again
     * on the next request. Without this hook the quit runs. */
    bool (*quit_request)(void *ud);
    /* The quit action. It runs after a quit request is allowed. */
    void (*quit)(void *ud);
    void (*reopen)(void *ud);
    bool (*command)(void *ud, wui_tk_yasl_window *w, wui_tk_command_id action);
    /*
     * The service step of a host pass. The owner applies its deferred model
     * changes here, such as the destruction of closed content. No frame, no
     * input event, and no content callback is on the stack. `now_ms` is the
     * frame time of the pass. The frames that follow in the same pass use
     * the same time.
     *
     * A modal step runs while the platform blocks the loop, as during a
     * macOS live resize. The platform then refuses to create or destroy a
     * surface. A modal step must not open or close a window.
     */
    void (*service)(void *ud, uint64_t now_ms, bool modal);
    /* Called when a window wake deadline fires. Returning true skips a full
     * window redraw (e.g. when only an overlay cursor toggled visibility). */
    bool (*wake)(void *ud, wui_tk_yasl_window *w, uint64_t now_ms);
    void *ud;
} wui_tk_yasl_host_hooks;

typedef struct wui_tk_yasl_host {
    struct yasl_loop *loop;
    const wui_tk_yasl_config *config;
    wui_tk_yasl_host_hooks hooks;
    uint64_t service;
    uint64_t wake;
    uint64_t wake_at_ms;
    /* The frame time of the running host pass, or 0 outside a pass. */
    uint64_t frame_ms;
    /* The inspector server runs and captures each window scene. */
    bool debug_capture;

    wui_tk_yasl_window **windows;
    int count;
    int cap;
    wui_tk_yasl_window *primary;
    wui_tk_yasl_window *closing;
    int holds;
    bool destroying;
    /* The keymap that each window copies. The host loads input.conf into it
     * once, before its first window and at each reload. */
    wui_tk_keymap keymap;
    bool keymap_loaded;
    wui_tk_yasl_observer_box *observer;
    /* Borrowed font session attached via wui_tk_yasl_host_set_fonts(), or NULL. */
    wui_tk_font_session *fonts;
} wui_tk_yasl_host;

typedef struct wui_tk_yasl_frame {
    struct yasl_surface *surface;
    uint64_t generation;
    wui_tk_framebuffer target;
} wui_tk_yasl_frame;

typedef struct wui_tk_yasl_geometry {
    wui_tk_vec2i size;
    uint32_t scale_120;
} wui_tk_yasl_geometry;

/* The system title bar over the top of a window that has a title bar
 * overlay, in device pixels from the top left of the window. All zero
 * without the overlay, in fullscreen, and on a platform without it. */
typedef struct wui_tk_yasl_titlebar {
    /* The height of the band that the system title bar covers. */
    int height;
    /* The area of the system window buttons in the band. */
    wui_tk_rect2i controls;
} wui_tk_yasl_titlebar;

typedef void (*wui_tk_yasl_frame_composer)(
    wui_tk_yasl_window *w,
    wui_tk_yasl_frame *frame,
    void *ud);

typedef struct wui_tk_yasl_open_spec {
    const char *title;
    /* Borrowed wui_tk_gpu_native_handles for the main surface, or NULL. Without
     * acquire_device, the window stays detached after the device is lost. */
    void *graphics_device;
    /* Supplies those handles when graphics_device is NULL. The host calls it while the window
     * opens and each time it attaches the surface again after a loss. Return NULL for no GPU. */
    void *(*acquire_device)(void *ud);
    /* Destroys the GPU context behind the last acquire_device result, for example with
     * wui_tk_renderer_drop_gpu(). The host calls it after a device loss, once no window holds a
     * surface of that context, and then calls acquire_device for a new one. Windows can share a
     * context, so a repeated call must do nothing. At least one window must release a
     * shared context before the others can acquire its replacement. */
    void (*release_device)(void *ud);
    void *device_ud;
    wui_tk_yasl_frame_composer compose;
    void *compose_ud;
    wui_tk_vec2i size;
    bool windowed;
    /* Asks the platform to extend the content under a transparent system
     * title bar. The window then draws its own title bar: see
     * wui_tk_yasl_window_titlebar(). The size includes the title bar. */
    bool titlebar_overlay;
    /* Requests a window without a system frame. Check YASL_STATE_CSD before
     * drawing controls: the compositor decides which decoration mode applies. */
    bool client_decorations;
    /* Allows the main CPU surface to defer restoring pixels until the renderer
     * has planned the frame. Enable only when the compose callback passes the
     * main target directly to wui_tk_renderer_draw_grid() before presenting. */
    bool defer_cpu_restore;
} wui_tk_yasl_open_spec;

typedef struct wui_tk_yasl_drag_target {
    void (*drag)(wui_tk_yasl_window *w, wui_tk_yasl_drop_action ev, wui_tk_vec2i pos, void *ud);
    void (*drop_hover)(wui_tk_yasl_window *w, bool over, void *ud);
} wui_tk_yasl_drag_target;

typedef struct wui_tk_yasl_pointer {
    /* Device coordinates in the main window, also when a popup receives input. */
    wui_tk_vec2i pos;
    bool inside;
} wui_tk_yasl_pointer;

typedef struct wui_tk_yasl_logical_point {
    double x;
    double y;
} wui_tk_yasl_logical_point;

typedef struct wui_tk_yasl_cursor_overlay {
    bool active;
    bool visible;
    wui_tk_rect2i rect;
    uint32_t color;
    const uint32_t *pixels;
    uint64_t key;
} wui_tk_yasl_cursor_overlay;

/* Frame statistics for one window. */
typedef struct wui_tk_yasl_frame_stats {
    uint64_t frames_drawn;
    uint64_t frames_submitted;
    uint64_t frames_dropped;
    uint64_t frames_presented;
    double frame_min_ms;
    double frame_max_ms;
    double frame_sum_ms;
    uint64_t frame_n;
    double render_sum_us;
    double render_max_us;
    uint64_t render_n;
    uint64_t started_ns;
    uint64_t render_started_ns;
    uint64_t last_frame_ns;
} wui_tk_yasl_frame_stats;

typedef struct wui_tk_yasl_ui_frame {
    wui_tk_scene *scene;
    wui_tk_damage damage;
    /* Font descriptor for the frame's UI scene text; {0} selects the
     * configured default. */
    wui_tk_grid_font font;
    uint32_t background;
    bool repaint;
    bool gpu_off;
    bool suspended;
} wui_tk_yasl_ui_frame;

typedef struct wui_tk_yasl_ui_spec {
    const char *name;
    const void *kind;
    struct wui_tk_widget *root;
    void (*restyle)(wui_tk_yasl_window *w);
    void (*resize)(wui_tk_yasl_window *w, wui_tk_vec2i size);
    void (*suspended)(wui_tk_yasl_window *w, bool suspended);
    void (*debug_state)(wui_tk_yasl_window *w, wui_tk_json_writer *j);
    void (*destroy)(wui_tk_yasl_window *w);
    void *content;
    int ui_font_size;
} wui_tk_yasl_ui_spec;

/* Host lifecycle and input binding API */
WUI_TK_EXPORT void wui_tk_yasl_host_init(
    wui_tk_yasl_host *host,
    struct yasl_loop *loop,
    const wui_tk_yasl_config *config,
    const wui_tk_yasl_host_hooks *hooks);
/* Installs or replaces the host telemetry observer by copying *observer by value.
 * Call on the UI thread. Pass NULL to detach the current observer. Detaching or replacing
 * waits for any in-flight display-thread presentation callback before returning.
 * A timing session must also outlive its UI callbacks and save workers, as described
 * in wui_tk/session.h. Ignores a NULL host. */
WUI_TK_EXPORT void wui_tk_yasl_host_set_observer(
    wui_tk_yasl_host *host,
    const wui_tk_host_observer *observer);
/* Associates a borrowed font session with host for window sizing, UI scaling, and
 * inspector font queries. Pass NULL to detach the session. Keep fonts alive until every
 * window of host closes and wui_tk_yasl_host_destroy() returns, or until replaced with
 * NULL. Ignores a NULL host. */
WUI_TK_EXPORT void wui_tk_yasl_host_set_fonts(
    wui_tk_yasl_host *host,
    wui_tk_font_session *fonts);
/* Returns the borrowed font session associated with host, or NULL when host is NULL or no
 * session is attached. */
WUI_TK_EXPORT wui_tk_font_session *wui_tk_yasl_host_fonts(
    const wui_tk_yasl_host *host);
/* Asks the close hook of the host of w, when the host of w and the close hook
 * exist, whether w can close, and returns the result of the hook. Returns true
 * when w has no host or the host of w has no close hook. */
WUI_TK_EXPORT bool wui_tk_yasl_host_request_close(wui_tk_yasl_window *w);
/* Asks the quit_request hook of host, when the hook exists, whether the quit
 * can run, and returns the result of the hook. Returns true when host has no
 * quit_request hook. */
WUI_TK_EXPORT bool wui_tk_yasl_host_request_quit(wui_tk_yasl_host *host);
/* Sets the destroying flag of host, closes every window of host, destroys every
 * closed window of host, detaches the observer of host, cancels the service and
 * wake timers of host, shuts down YASL, removes host from the host registry,
 * and zeroes *host. Does not free the storage of host. */
WUI_TK_EXPORT void wui_tk_yasl_host_destroy(wui_tk_yasl_host *host);
/* Destroys every window on the closing list of host and empties the closing
 * list of host. */
WUI_TK_EXPORT void wui_tk_yasl_host_reap(wui_tk_yasl_host *host);
/* Schedules a host service pass on the loop of host with a delay of zero. Does
 * nothing when host is NULL, host has no loop, host is destroying, or a host
 * service pass is already scheduled. */
WUI_TK_EXPORT void wui_tk_yasl_host_schedule(wui_tk_yasl_host *host);
/* Calls the command hook of the host of w with action when the host of w and
 * the command hook exist, and returns the result of the hook. Returns false
 * when w has no host or the host of w has no command hook. */
WUI_TK_EXPORT bool wui_tk_yasl_host_command(wui_tk_yasl_window *w, wui_tk_command_id action);
/* Increments the hold count of host. */
WUI_TK_EXPORT void wui_tk_yasl_host_hold(wui_tk_yasl_host *host);
/* Decrements the hold count of host when the hold count is greater than zero.
 * Calls the empty hook of host through the empty report when host then has no
 * windows, no holds, is not destroying, and has an empty hook. */
WUI_TK_EXPORT void wui_tk_yasl_host_release(wui_tk_yasl_host *host);
/* Returns the destroying flag of host. */
WUI_TK_EXPORT bool wui_tk_yasl_host_destroying(const wui_tk_yasl_host *host);
/* Reloads the input configuration into the keymap of host and copies the app
 * scope of the keymap of host to every window of host. Does nothing when host
 * is NULL and preserves the shortcut state of each window of host. */
WUI_TK_EXPORT void wui_tk_yasl_host_reload_input(wui_tk_yasl_host *host);
/* Applies spec for scope to the keymap of host through reg and copies scope
 * from the keymap of host to every window of host. Returns false when host is
 * NULL, scope is the app scope, the spec application fails, or a window copy
 * fails. */
WUI_TK_EXPORT bool wui_tk_yasl_host_bind_scope(
    wui_tk_yasl_host *host,
    const wui_tk_command_registry *reg,
    uint8_t scope,
    const char *spec);
/* Clears scope from the keymap of host and from the keymap of every window of
 * host when host is non-NULL, and releases the command scope. Does nothing for
 * the app scope and for a scope at or beyond WUI_TK_COMMAND_SCOPE_COUNT. */
WUI_TK_EXPORT void wui_tk_yasl_host_release_scope(wui_tk_yasl_host *host, uint8_t scope);

/* Window lifecycle, composition, presentation, and platform surface queries */
/* Computes the default initial window pixel size from config and fonts. Falls back to
 * built-in 8x16 cell metrics when fonts is NULL or cell metrics are unavailable. */
WUI_TK_EXPORT wui_tk_vec2i wui_tk_yasl_default_size(
    const wui_tk_yasl_config *config,
    wui_tk_font_session *fonts);
/* Creates a window with wui_tk_yasl_window_create(), initializes YASL, and
 * creates the main surface of the window from spec and the config of host,
 * taking each size component from spec when the component is greater than zero
 * and from the default size otherwise. Returns NULL when window creation, YASL
 * initialization, or main surface creation fails, and destroys the partially
 * created window after a successful window creation. */
WUI_TK_EXPORT wui_tk_yasl_window *wui_tk_yasl_window_open(
    wui_tk_yasl_host *host,
    const wui_tk_yasl_open_spec *spec);
/* Allocates a window, stores a copy of the title and the compose callback from
 * spec in the window when spec is non-NULL, adds the window to host, and copies
 * the keymap scopes of host to the window when host is non-NULL. Returns NULL
 * when allocation, title duplication, or addition to host fails. */
WUI_TK_EXPORT wui_tk_yasl_window *wui_tk_yasl_window_create(
    wui_tk_yasl_host *host,
    const wui_tk_yasl_open_spec *spec);
/* Marks w closed, removes w from the host of w, destroys the main surface of w,
 * and queues w for destruction by the host of w. Destroys w at once when w has
 * no host and does nothing when w is NULL or w is already closed. */
WUI_TK_EXPORT void wui_tk_yasl_window_close(wui_tk_yasl_window *w);
/* Stores bg as the background color of w and applies bg to the main surface of
 * w when w has a main surface. Does nothing when w is NULL. */
WUI_TK_EXPORT void wui_tk_yasl_window_set_background(wui_tk_yasl_window *w, uint32_t bg);
/* Returns the stored background color of w, or 0 when w is NULL. */
WUI_TK_EXPORT uint32_t wui_tk_yasl_window_background(const wui_tk_yasl_window *w);
/* Returns true when a native surface of w has a GPU layer, and false otherwise,
 * including when w is NULL. */
WUI_TK_EXPORT bool wui_tk_yasl_window_has_gpu(const wui_tk_yasl_window *w);
/* Calls the compose callback of w with frame when w is not closed and w has a
 * compose callback. Otherwise presents frame with full damage when w and frame
 * are non-NULL. */
WUI_TK_EXPORT void wui_tk_yasl_window_compose_frame(
    wui_tk_yasl_window *w,
    wui_tk_yasl_frame *frame);
/* Commits a CPU frame of a native surface, or records the result of a GPU present. For the
 * main surface of a CPU window, the call invokes the host observer's begin_present before
 * the commit and, when the commit fails, on_presented with an UNTRACKED report before it
 * returns. Call on the UI thread without holding a lock that on_presented takes. */
WUI_TK_EXPORT bool wui_tk_yasl_window_present(
    wui_tk_yasl_window *w,
    wui_tk_yasl_frame *frame,
    const wui_tk_damage *damage,
    bool presented);
/* Appends s to the native surfaces of w as an entry with no GPU layer and no
 * present watch. Returns false when the native surface list of w is full and
 * true otherwise. */
WUI_TK_EXPORT bool wui_tk_yasl_window_native_add(
    wui_tk_yasl_window *w,
    struct yasl_surface *s);
/* Marks the native surface s of w as needing a draw. Does nothing when s is not
 * a native surface of w. */
WUI_TK_EXPORT void wui_tk_yasl_window_native_request_draw(
    wui_tk_yasl_window *w,
    struct yasl_surface *s);
/* Removes s from the native surfaces of w, releases the framebuffer history of
 * the removed entry, detaches the GPU layer of the removed entry, and releases
 * the present watch of the removed entry. Does nothing when s is not a native
 * surface of w. */
WUI_TK_EXPORT void wui_tk_yasl_window_native_remove(
    wui_tk_yasl_window *w,
    struct yasl_surface *s);
/* Draws the native surface s of w through the GPU layer of s when s has a GPU
 * layer and through a CPU frame otherwise. Does nothing when s is not a native
 * surface of w or w is closed. */
WUI_TK_EXPORT void wui_tk_yasl_window_native_draw(
    wui_tk_yasl_window *w,
    struct yasl_surface *s);
/* Stores t and ud as the drag target pointer and drag user data of w; when t is
 * non-NULL, keep the object referenced by t alive while w can receive drag
 * events through t. */
WUI_TK_EXPORT void wui_tk_yasl_window_set_drag_target(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_drag_target *t,
    void *ud);
/* Returns the frame time of the current host pass through the host of w when a
 * host pass is running. Returns the current time in milliseconds otherwise. */
WUI_TK_EXPORT uint64_t wui_tk_yasl_window_frame_time_ms(wui_tk_yasl_window *w);
/* Returns the scale of w in units of 1/120. Returns 120 when w is NULL, w has
 * no stored scale, or w has no main surface. */
WUI_TK_EXPORT uint32_t wui_tk_yasl_window_scale_120(const wui_tk_yasl_window *w);
/* Returns the scale of w as a multiplier derived from the scale of w in 1/120
 * units. Returns 1.0 when w is NULL. */
WUI_TK_EXPORT double wui_tk_yasl_window_scale(const wui_tk_yasl_window *w);
/* Requests a draw of the native surfaces of w. Does nothing when w is NULL, w
 * has no main surface, w is closed, or w is suspended. */
WUI_TK_EXPORT void wui_tk_yasl_window_redraw(wui_tk_yasl_window *w);
/* Copies title into the title storage of w, replaces the previous stored title
 * of w, and applies the stored title to the main surface of w when w has a main
 * surface. Stores NULL as the title of w when title is NULL and does nothing
 * when title cannot be copied. */
WUI_TK_EXPORT void wui_tk_yasl_window_set_title(wui_tk_yasl_window *w, const char *title);
/* Returns the stored title of w, or NULL when w is NULL or w has no stored
 * title. */
WUI_TK_EXPORT const char *wui_tk_yasl_window_title(const wui_tk_yasl_window *w);
/* Routes the injected input events and queued input events of w until the
 * injected queue and the input queue of w are empty or w closes. Does nothing
 * when w has no main surface or w is closed. */
WUI_TK_EXPORT void wui_tk_yasl_window_drain_input(wui_tk_yasl_window *w);
/* Queues a copy of *ev in the injected input queue of w and schedules the host
 * of w. Returns false after releasing the copied event when the injected input
 * queue cannot grow, and true otherwise. */
WUI_TK_EXPORT bool wui_tk_yasl_window_inject_input(
    wui_tk_yasl_window *w,
    const wui_tk_input_event *ev);
/* Returns the host of w, or NULL when w is NULL or w has no host. */
WUI_TK_EXPORT wui_tk_yasl_host *wui_tk_yasl_window_host(const wui_tk_yasl_window *w);
/* Returns the main surface of w, or NULL when w is NULL or w has no main
 * surface. */
WUI_TK_EXPORT struct yasl_surface *wui_tk_yasl_window_surface(const wui_tk_yasl_window *w);
/* Returns the double-click interval of w in milliseconds when w has a stored
 * interval. Returns the platform double-click interval when w is NULL or w has
 * no stored interval. */
WUI_TK_EXPORT uint32_t wui_tk_yasl_window_double_click_ms(const wui_tk_yasl_window *w);
/* Collects presented counts reported for w since the last read into the frame
 * statistics of w and returns a pointer to the frame statistics of w. Returns
 * NULL when w is NULL. */
WUI_TK_EXPORT wui_tk_yasl_frame_stats *wui_tk_yasl_window_stats(wui_tk_yasl_window *w);
/* Returns true when w is closed or w is NULL, and false otherwise. */
WUI_TK_EXPORT bool wui_tk_yasl_window_closed(const wui_tk_yasl_window *w);
/* Returns the pixel size of the main surface of w. Returns {0} when w is NULL
 * or w has no main surface. */
WUI_TK_EXPORT wui_tk_vec2i wui_tk_yasl_window_size(const wui_tk_yasl_window *w);
/* Returns the suspended state of w. */
WUI_TK_EXPORT bool wui_tk_yasl_window_suspended(const wui_tk_yasl_window *w);
/* Returns the frame counter of w. */
WUI_TK_EXPORT uint32_t wui_tk_yasl_window_frame_count(const wui_tk_yasl_window *w);
/* Returns the pointer state of w by value. */
WUI_TK_EXPORT wui_tk_yasl_pointer wui_tk_yasl_window_pointer(const wui_tk_yasl_window *w);
/* Sets the repaint flag of w. Does nothing when w is NULL. */
WUI_TK_EXPORT void wui_tk_yasl_window_repaint_all(wui_tk_yasl_window *w);
/* Returns the repaint flag of w and clears the repaint flag of w. Returns false
 * when w is NULL or the repaint flag of w is false. */
WUI_TK_EXPORT bool wui_tk_yasl_window_take_repaint(wui_tk_yasl_window *w);
/* Returns a pointer to the keyboard state of w. The returned pointer stays
 * valid while w exists. */
WUI_TK_EXPORT const wui_tk_input_keyboard_state *wui_tk_yasl_window_keyboard(
    const wui_tk_yasl_window *w);
/* Returns a pointer to the keymap of w, or NULL when w is NULL. The returned
 * pointer stays valid while w exists. */
WUI_TK_EXPORT const wui_tk_keymap *wui_tk_yasl_window_keymap(const wui_tk_yasl_window *w);
/* Sets the text of the clipboard selection sel to text through YASL. Ignores w.
 * Returns WUI_TK_ERR_IO when the platform does not accept the text, for example while another
 * program keeps the Windows clipboard open. Keep the source of a cut in that case. */
WUI_TK_EXPORT wui_tk_status wui_tk_yasl_window_copy(
    wui_tk_yasl_window *w,
    wui_tk_yasl_selection sel,
    const char *text);
/* Requests the text of the clipboard selection sel for the main surface of w
 * through YASL. Does nothing when w is NULL or w has no main surface. */
WUI_TK_EXPORT void wui_tk_yasl_window_paste(wui_tk_yasl_window *w, wui_tk_yasl_selection sel);
/* Returns the modifier mask stored for w, or 0 when w is NULL. */
WUI_TK_EXPORT int wui_tk_yasl_window_modifiers(const wui_tk_yasl_window *w);
/* Converts device coordinates in the space of w to logical coordinates by
 * dividing each component of device by the scale of w. */
WUI_TK_EXPORT wui_tk_yasl_logical_point wui_tk_yasl_window_logical(
    const wui_tk_yasl_window *w,
    wui_tk_vec2i device);
/* Places the main surface of w under the pointer at the logical point at
 * through YASL. Returns false when w is NULL, w has no main surface, or the
 * YASL placement call fails. */
WUI_TK_EXPORT bool wui_tk_yasl_window_place_under_pointer(
    wui_tk_yasl_window *w,
    wui_tk_yasl_logical_point at);
/* Returns the titlebar geometry stored for w by value, or a zero titlebar when
 * w is NULL. */
WUI_TK_EXPORT wui_tk_yasl_titlebar wui_tk_yasl_window_titlebar(const wui_tk_yasl_window *w);
/* Stores style as the titlebar style of w and applies style to the main surface
 * of w when w has a main surface. Does nothing when w is NULL or style equals
 * the stored titlebar style of w. */
WUI_TK_EXPORT void wui_tk_yasl_window_set_titlebar_style(
    wui_tk_yasl_window *w,
    wui_tk_yasl_titlebar_style style);
/* Returns the titlebar style stored for w, or WUI_TK_YASL_TITLEBAR_SYSTEM when
 * w is NULL. */
WUI_TK_EXPORT wui_tk_yasl_titlebar_style wui_tk_yasl_window_titlebar_style(
    const wui_tk_yasl_window *w);
/* Copies count draggable title bar rectangles in device pixels. On a mounted
 * client-decorated Linux window, a nonempty list also enables double-click
 * maximize and edge resizing. Pass count 0 to disable these gestures. Other
 * windows forward the areas in logical units to YASL. Returns false for invalid
 * arguments, allocation failure, rejected areas, or changed areas without a
 * main surface. */
WUI_TK_EXPORT bool wui_tk_yasl_window_set_titlebar_areas(
    wui_tk_yasl_window *w,
    const wui_tk_rect2i *areas,
    int count);
/* Returns a pointer to the titlebar areas stored for w and stores the number of
 * stored areas in *count when count is non-NULL. Returns NULL when w is NULL or
 * no areas are stored for w and stores 0 in *count when count is non-NULL and w
 * is NULL. */
WUI_TK_EXPORT const wui_tk_rect2i *wui_tk_yasl_window_titlebar_areas(
    const wui_tk_yasl_window *w,
    int *count);
/* Carries a drag with the main surface of w at the logical point at through
 * YASL. Returns false when w is NULL, w has no main surface, or the YASL drag
 * call fails. */
WUI_TK_EXPORT bool wui_tk_yasl_window_drag_carry(
    wui_tk_yasl_window *w,
    wui_tk_yasl_logical_point at);
/* Returns the IME preedit string stored for w, or NULL when w is NULL or w has
 * no IME preedit string. */
WUI_TK_EXPORT const char *wui_tk_yasl_window_ime_preedit(const wui_tk_yasl_window *w);
/* Returns the start offset of the IME preedit range stored for w, or 0 when w
 * is NULL. */
WUI_TK_EXPORT int wui_tk_yasl_window_ime_preedit_begin(const wui_tk_yasl_window *w);
/* Returns the end offset of the IME preedit range stored for w, or 0 when w is
 * NULL. */
WUI_TK_EXPORT int wui_tk_yasl_window_ime_preedit_end(const wui_tk_yasl_window *w);
/* Returns true when w has a main surface that supports a cursor overlay, and
 * false otherwise. */
WUI_TK_EXPORT bool wui_tk_yasl_window_cursor_overlay_supported(const wui_tk_yasl_window *w);
/* Applies the cursor overlay in ov to the main surface of w through the GPU
 * platform code and records whether an active cursor overlay is in effect for
 * w. Returns false when w is NULL, w has no main surface, ov is NULL, ov is
 * inactive, or the GPU platform set call fails. */
WUI_TK_EXPORT bool wui_tk_yasl_window_set_cursor_overlay(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_cursor_overlay *ov);
/* Changes the visibility of the active cursor overlay of the main surface of w
 * through the GPU platform code and returns the result of the GPU platform
 * visibility call. Returns false when w is NULL, w has no main surface, or w
 * has no active cursor overlay. */
WUI_TK_EXPORT bool wui_tk_yasl_window_cursor_overlay_visible(
    wui_tk_yasl_window *w,
    bool visible);
/* Returns the active state of the cursor overlay of w, and false when w is
 * NULL. */
WUI_TK_EXPORT bool wui_tk_yasl_window_cursor_overlay_active(const wui_tk_yasl_window *w);
/* Returns true when the mounted UI of w has a menu popup. Returns false when w
 * is NULL, w has no mounted UI, or the mounted UI of w has no menu popup. */
WUI_TK_EXPORT bool wui_tk_yasl_window_has_popup(const wui_tk_yasl_window *w);
/* Stores at_ms as the wake deadline of w and rearms the wake timer of the host
 * of w. */
WUI_TK_EXPORT void wui_tk_yasl_window_wake_at(wui_tk_yasl_window *w, uint64_t at_ms);

/* Mounts a UI on w and borrows the optional, detached spec->root until window teardown.
 * Returns false for a NULL argument, an already mounted window, or a failure to create
 * or attach the tree. Rejected content stays with its caller and retains its attachments. */
WUI_TK_EXPORT bool wui_tk_yasl_ui_mount(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_ui_spec *spec);
/* Returns the kind pointer stored in the spec of the mounted UI of w, or NULL
 * when w has no mounted UI. */
WUI_TK_EXPORT const void *wui_tk_yasl_ui_kind(const wui_tk_yasl_window *w);
/* Returns a pointer to the mounted UI state of w, or NULL when w is NULL or no
 * UI is mounted on w. */
WUI_TK_EXPORT wui_tk_yasl_ui *wui_tk_yasl_ui_of(const wui_tk_yasl_window *w);
/* Attaches the font session of the host of w to the UI surfaces of w, ticks the
 * main UI surface and the popup UI surfaces of w at now_ms, reaps and syncs the
 * menus of w, and requests a redraw of w when a ticked surface animates. */
WUI_TK_EXPORT void wui_tk_yasl_ui_prepare_frame(wui_tk_yasl_window *w, uint64_t now_ms);
/* Builds the UI scene for surface of w into the frame in *out and zeroes *out
 * first, or marks *out as suspended for a suspended main surface. Returns false
 * when w, surface, or out is NULL, when surface has no UI surface in w, or when
 * surface is neither the main surface nor a menu popup surface of w. */
WUI_TK_EXPORT bool wui_tk_yasl_ui_build_frame(
    wui_tk_yasl_window *w,
    struct yasl_surface *surface,
    uint64_t now_ms,
    wui_tk_yasl_ui_frame *out);
/* Reports frame as presented for debug capture of w, requests a full repaint
 * and a redraw of w when the font session of the host of w needs another frame,
 * and sets the wake deadline of w to the next UI deadline after now_ms. Does
 * nothing when w or frame is NULL. */
WUI_TK_EXPORT void wui_tk_yasl_ui_frame_done(
    wui_tk_yasl_window *w,
    wui_tk_yasl_frame *frame,
    uint64_t now_ms);
/* Returns the UI surface of the last menu popup of w when w has a menu popup
 * and the main UI surface of w otherwise. Returns NULL when w has no mounted
 * UI. */
WUI_TK_EXPORT struct wui_tk_surface *wui_tk_yasl_ui_key_surface(wui_tk_yasl_window *w);
/* Returns the number of device pixels per logical pixel and, when viewport_px
 * is non-NULL, stores the viewport size in device pixels. The native window
 * takes precedence over the mounted UI surface. With neither surface, including
 * when w is NULL, returns 1 and stores a zero size. */
WUI_TK_EXPORT float wui_tk_yasl_ui_display_scale(
    const wui_tk_yasl_window *w,
    wui_tk_vec2i *viewport_px);
/* Returns the CSS scale context for the mounted UI of w from the scale of w and
 * the cell metrics of the font session of the host of w. Returns a zero context
 * when w has no mounted UI and substitutes 8x16 logical pixels when font cell
 * metrics are unavailable for w. */
WUI_TK_EXPORT wui_tk_css_scale_ctx wui_tk_yasl_ui_scale(const wui_tk_yasl_window *w);
/* Recomputes the UI font and the UI scale of the mounted UI of w, applies the
 * stored style sheets of the mounted UI to the main and popup UI surfaces of w,
 * calls the restyle callback in the spec of the mounted UI of w when the
 * callback exists, sets the background color of w, and requests a full repaint
 * for w. Does nothing when w has no mounted UI. */
WUI_TK_EXPORT void wui_tk_yasl_ui_restyle(wui_tk_yasl_window *w);
/* Stores sheet, theme_sheet, and background in the mounted UI of w, restyles
 * the mounted UI of w, and requests a redraw of w. Does nothing when w has no
 * mounted UI; keep sheet and theme_sheet alive while the mounted UI of w stores
 * the sheets. */
WUI_TK_EXPORT void wui_tk_yasl_ui_set_style(
    wui_tk_yasl_window *w,
    const wui_tk_css_sheet *sheet,
    const wui_tk_css_sheet *theme_sheet,
    uint32_t background);
/* Restyles the mounted UI of w and resizes the main UI surface of w to the
 * current size of w when w has a main surface. Does nothing when w has no
 * mounted UI. */
WUI_TK_EXPORT void wui_tk_yasl_ui_relayout(wui_tk_yasl_window *w);
/* Marks the pointer as hidden in the mounted UI of w and updates the cursor of
 * the main surface of w. Does nothing when w has no mounted UI. */
WUI_TK_EXPORT void wui_tk_yasl_ui_hide_pointer(wui_tk_yasl_window *w);
/* Sets the cursor of the main surface of w from the cursor of the main UI
 * surface of w, using a hidden cursor when the pointer-hidden state of the
 * mounted UI of w is set. Does nothing when w has no mounted UI, w has no main
 * surface, or the pointer of w is outside the window of w. */
WUI_TK_EXPORT void wui_tk_yasl_ui_update_cursor(wui_tk_yasl_window *w);
/* Opens a menu in window w at the supplied point. Copies n items and borrows
 * userdata for fn and submenu until the menu closes. Returns false if the
 * window has no mounted UI, the current menu's close handler opens another
 * menu, or the new menu cannot open. */
WUI_TK_EXPORT bool wui_tk_yasl_menu_open(
    wui_tk_yasl_window *w,
    const wui_tk_menu_item *items,
    int n,
    wui_tk_vec2i at,
    wui_tk_action_fn fn,
    wui_tk_menu_submenu_provider_fn submenu,
    void *userdata);
/* Closes the menu of the mounted UI of w and syncs the popup menu surfaces of
 * w. Does nothing when w has no mounted UI. */
WUI_TK_EXPORT void wui_tk_yasl_menu_close(wui_tk_yasl_window *w);
/* Returns true when the menu of the mounted UI of w is open, including when it
 * is rendered inline without a native popup surface. Returns false when w is
 * NULL or has no mounted UI. */
WUI_TK_EXPORT bool wui_tk_yasl_menu_is_open(const wui_tk_yasl_window *w);
/* Sets the horizontal-escape handler and its borrowed userdata on the menu of
 * the mounted UI of w (invoked on Left at root depth or Right on a non-submenu
 * item). Pass NULL fn to clear the handler. Does nothing when w has no mounted
 * UI. */
WUI_TK_EXPORT void wui_tk_yasl_menu_set_escape(
    wui_tk_yasl_window *w,
    wui_tk_menu_escape_fn fn,
    void *userdata);
/* Syncs the popup menu surfaces of w with the levels and anchors of the current
 * menu of w, opening and closing popup surfaces to match the menu. Does nothing
 * when w has no mounted UI or the menu generation is unchanged since the last
 * sync. */
WUI_TK_EXPORT void wui_tk_yasl_menu_sync(wui_tk_yasl_window *w);
/* Returns a pointer to the main UI surface of w, or NULL when w has no mounted
 * UI. */
WUI_TK_EXPORT struct wui_tk_surface *wui_tk_yasl_ui_surface(wui_tk_yasl_window *w);
/* Returns a pointer to the root widget of the mounted UI of w, or NULL when w
 * has no mounted UI. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_yasl_ui_root(wui_tk_yasl_window *w);
/* Returns the content pointer stored in the spec of the mounted UI of w, or
 * NULL when w has no mounted UI. */
WUI_TK_EXPORT void *wui_tk_yasl_ui_content(const wui_tk_yasl_window *w);

/* Frame statistics & present watch */
WUI_TK_EXPORT wui_tk_yasl_present_watch *wui_tk_yasl_present_watch_new(void);
/* Increments the reference count of w when w is non-NULL and returns w. */
WUI_TK_EXPORT wui_tk_yasl_present_watch *wui_tk_yasl_present_watch_ref(
    wui_tk_yasl_present_watch *w);
/* Decrements the reference count of w when w is non-NULL and frees w when the
 * decrement releases the last reference to w. */
WUI_TK_EXPORT void wui_tk_yasl_present_watch_unref(wui_tk_yasl_present_watch *w);
/* Increments the presented count of w when w is non-NULL. */
WUI_TK_EXPORT void wui_tk_yasl_present_watch_note_presented(
    wui_tk_yasl_present_watch *w);
/* Exchanges the presented count of w with zero and returns the previous
 * presented count of w. Returns 0 when w is NULL. */
WUI_TK_EXPORT uint64_t wui_tk_yasl_present_watch_take_presented(
    wui_tk_yasl_present_watch *w);
/* Prints the frame and render statistics in st to stdout, resets render_max_us
 * in st to zero, and flushes stdout. */
WUI_TK_EXPORT void wui_tk_yasl_frame_stats_print(wui_tk_yasl_frame_stats *st);
/* Records the interval since the last frame recorded in st in the frame time
 * statistics in st and stores the current time in last_frame_ns in st. Records
 * no interval when last_frame_ns in st is zero. */
WUI_TK_EXPORT void wui_tk_yasl_frame_stats_tick(wui_tk_yasl_frame_stats *st);
/* Stores the current time in render_started_ns in st. */
WUI_TK_EXPORT void wui_tk_yasl_render_begin(wui_tk_yasl_frame_stats *st);
/* Adds the elapsed time since render_started_ns in st to the render time sum in
 * st, updates the render maximum in st, increments the render count in st, and
 * increments frames_drawn in st. */
WUI_TK_EXPORT void wui_tk_yasl_render_end_and_count_frame(wui_tk_yasl_frame_stats *st);

/* Drag and drop memory payload helpers */
WUI_TK_EXPORT const char *wui_tk_yasl_drop_save_image(
    const char *mime,
    const char *data,
    size_t len);
/* Performs no cleanup because a drop writes no file. */
WUI_TK_EXPORT void wui_tk_yasl_drop_cleanup(void);

#endif /* WUI_TK_ENABLE_YASL */

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HOST_YASL_H */
