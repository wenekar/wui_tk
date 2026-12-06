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

/* ---------------------------------------------------------------------------
 * Background worker attached to a yasl_loop
 * --------------------------------------------------------------------------- */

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

/* ---------------------------------------------------------------------------
 * File and directory watch attached to a yasl_loop
 * --------------------------------------------------------------------------- */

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

/* Stops the watch and frees it (safe to call from inside a watch callback). */
WUI_TK_EXPORT void wui_tk_fs_watch_remove(struct wui_tk_fs_watch *watch);

/* ---------------------------------------------------------------------------
 * YASL event translation
 * --------------------------------------------------------------------------- */

#ifdef WUI_TK_ENABLE_YASL
/* Translates a yasl_event into a wui_tk_ui_event; returns true when translated. */
WUI_TK_EXPORT bool wui_tk_host_yasl_translate_event(
    const struct yasl_event *event,
    uint64_t time_ms,
    wui_tk_ui_event *out_event);
#endif

/* ---------------------------------------------------------------------------
 * Multi-window host, native surfaces, UI mounting, and statistics
 * --------------------------------------------------------------------------- */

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
    void *graphics_device;
    void *(*acquire_device)(void *ud);
    void *device_ud;
    wui_tk_yasl_frame_composer compose;
    void *compose_ud;
    wui_tk_vec2i size;
    bool windowed;
    /* Asks the platform to extend the content under a transparent system
     * title bar. The window then draws its own title bar: see
     * wui_tk_yasl_window_titlebar(). The size includes the title bar. */
    bool titlebar_overlay;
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
 * blocks until any in-flight display-thread presentation callback returns, so the caller
 * can release the previous observer's userdata immediately after this call returns.
 * Ignores a NULL host. */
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
WUI_TK_EXPORT bool wui_tk_yasl_host_request_close(wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_host_request_quit(wui_tk_yasl_host *host);
WUI_TK_EXPORT void wui_tk_yasl_host_destroy(wui_tk_yasl_host *host);
WUI_TK_EXPORT void wui_tk_yasl_host_reap(wui_tk_yasl_host *host);
WUI_TK_EXPORT void wui_tk_yasl_host_schedule(wui_tk_yasl_host *host);
WUI_TK_EXPORT bool wui_tk_yasl_host_command(wui_tk_yasl_window *w, wui_tk_command_id action);
WUI_TK_EXPORT void wui_tk_yasl_host_hold(wui_tk_yasl_host *host);
WUI_TK_EXPORT void wui_tk_yasl_host_release(wui_tk_yasl_host *host);
WUI_TK_EXPORT bool wui_tk_yasl_host_destroying(const wui_tk_yasl_host *host);
WUI_TK_EXPORT void wui_tk_yasl_host_reload_input(wui_tk_yasl_host *host);
WUI_TK_EXPORT bool wui_tk_yasl_host_bind_scope(
    wui_tk_yasl_host *host,
    const wui_tk_command_registry *reg,
    uint8_t scope,
    const char *spec);
WUI_TK_EXPORT void wui_tk_yasl_host_release_scope(wui_tk_yasl_host *host, uint8_t scope);

/* Window lifecycle, composition, presentation, and platform surface queries */
/* Computes the default initial window pixel size from config and fonts. Falls back to
 * built-in 8x16 cell metrics when fonts is NULL or cell metrics are unavailable. */
WUI_TK_EXPORT wui_tk_vec2i wui_tk_yasl_default_size(
    const wui_tk_yasl_config *config,
    wui_tk_font_session *fonts);
WUI_TK_EXPORT wui_tk_yasl_window *wui_tk_yasl_window_open(
    wui_tk_yasl_host *host,
    const wui_tk_yasl_open_spec *spec);
WUI_TK_EXPORT wui_tk_yasl_window *wui_tk_yasl_window_create(
    wui_tk_yasl_host *host,
    const wui_tk_yasl_open_spec *spec);
WUI_TK_EXPORT void wui_tk_yasl_window_close(wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_window_set_background(wui_tk_yasl_window *w, uint32_t bg);
WUI_TK_EXPORT uint32_t wui_tk_yasl_window_background(const wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_window_has_gpu(const wui_tk_yasl_window *w);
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
WUI_TK_EXPORT bool wui_tk_yasl_window_native_add(
    wui_tk_yasl_window *w,
    struct yasl_surface *s);
WUI_TK_EXPORT void wui_tk_yasl_window_native_request_draw(
    wui_tk_yasl_window *w,
    struct yasl_surface *s);
WUI_TK_EXPORT void wui_tk_yasl_window_native_remove(
    wui_tk_yasl_window *w,
    struct yasl_surface *s);
WUI_TK_EXPORT void wui_tk_yasl_window_native_draw(
    wui_tk_yasl_window *w,
    struct yasl_surface *s);
WUI_TK_EXPORT void wui_tk_yasl_window_set_drag_target(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_drag_target *t,
    void *ud);
WUI_TK_EXPORT uint64_t wui_tk_yasl_window_frame_time_ms(wui_tk_yasl_window *w);
WUI_TK_EXPORT uint32_t wui_tk_yasl_window_scale_120(const wui_tk_yasl_window *w);
WUI_TK_EXPORT double wui_tk_yasl_window_scale(const wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_window_redraw(wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_window_set_title(wui_tk_yasl_window *w, const char *title);
WUI_TK_EXPORT const char *wui_tk_yasl_window_title(const wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_window_drain_input(wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_window_inject_input(
    wui_tk_yasl_window *w,
    const wui_tk_input_event *ev);
WUI_TK_EXPORT wui_tk_yasl_host *wui_tk_yasl_window_host(const wui_tk_yasl_window *w);
WUI_TK_EXPORT struct yasl_surface *wui_tk_yasl_window_surface(const wui_tk_yasl_window *w);
WUI_TK_EXPORT uint32_t wui_tk_yasl_window_double_click_ms(const wui_tk_yasl_window *w);
WUI_TK_EXPORT wui_tk_yasl_frame_stats *wui_tk_yasl_window_stats(wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_window_closed(const wui_tk_yasl_window *w);
WUI_TK_EXPORT wui_tk_vec2i wui_tk_yasl_window_size(const wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_window_suspended(const wui_tk_yasl_window *w);
WUI_TK_EXPORT uint32_t wui_tk_yasl_window_frame_count(const wui_tk_yasl_window *w);
WUI_TK_EXPORT wui_tk_yasl_pointer wui_tk_yasl_window_pointer(const wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_window_repaint_all(wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_window_take_repaint(wui_tk_yasl_window *w);
WUI_TK_EXPORT const wui_tk_input_keyboard_state *wui_tk_yasl_window_keyboard(
    const wui_tk_yasl_window *w);
WUI_TK_EXPORT const wui_tk_keymap *wui_tk_yasl_window_keymap(const wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_window_copy(
    wui_tk_yasl_window *w,
    wui_tk_yasl_selection sel,
    const char *text);
WUI_TK_EXPORT void wui_tk_yasl_window_paste(wui_tk_yasl_window *w, wui_tk_yasl_selection sel);
WUI_TK_EXPORT int wui_tk_yasl_window_modifiers(const wui_tk_yasl_window *w);
WUI_TK_EXPORT wui_tk_yasl_logical_point wui_tk_yasl_window_logical(
    const wui_tk_yasl_window *w,
    wui_tk_vec2i device);
WUI_TK_EXPORT bool wui_tk_yasl_window_place_under_pointer(
    wui_tk_yasl_window *w,
    wui_tk_yasl_logical_point at);
WUI_TK_EXPORT wui_tk_yasl_titlebar wui_tk_yasl_window_titlebar(const wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_window_set_titlebar_style(
    wui_tk_yasl_window *w,
    wui_tk_yasl_titlebar_style style);
WUI_TK_EXPORT wui_tk_yasl_titlebar_style wui_tk_yasl_window_titlebar_style(
    const wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_window_set_titlebar_areas(
    wui_tk_yasl_window *w,
    const wui_tk_rect2i *areas,
    int count);
WUI_TK_EXPORT const wui_tk_rect2i *wui_tk_yasl_window_titlebar_areas(
    const wui_tk_yasl_window *w,
    int *count);
WUI_TK_EXPORT bool wui_tk_yasl_window_drag_carry(
    wui_tk_yasl_window *w,
    wui_tk_yasl_logical_point at);
WUI_TK_EXPORT const char *wui_tk_yasl_window_ime_preedit(const wui_tk_yasl_window *w);
WUI_TK_EXPORT int wui_tk_yasl_window_ime_preedit_begin(const wui_tk_yasl_window *w);
WUI_TK_EXPORT int wui_tk_yasl_window_ime_preedit_end(const wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_window_cursor_overlay_supported(const wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_window_set_cursor_overlay(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_cursor_overlay *ov);
WUI_TK_EXPORT bool wui_tk_yasl_window_cursor_overlay_visible(
    wui_tk_yasl_window *w,
    bool visible);
WUI_TK_EXPORT bool wui_tk_yasl_window_cursor_overlay_active(const wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_window_has_popup(const wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_window_wake_at(wui_tk_yasl_window *w, uint64_t at_ms);

/* Mounted UI tree & popup menu API */
WUI_TK_EXPORT bool wui_tk_yasl_ui_mount(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_ui_spec *spec);
WUI_TK_EXPORT const void *wui_tk_yasl_ui_kind(const wui_tk_yasl_window *w);
WUI_TK_EXPORT wui_tk_yasl_ui *wui_tk_yasl_ui_of(const wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_ui_prepare_frame(wui_tk_yasl_window *w, uint64_t now_ms);
WUI_TK_EXPORT bool wui_tk_yasl_ui_build_frame(
    wui_tk_yasl_window *w,
    struct yasl_surface *surface,
    uint64_t now_ms,
    wui_tk_yasl_ui_frame *out);
WUI_TK_EXPORT void wui_tk_yasl_ui_frame_done(
    wui_tk_yasl_window *w,
    wui_tk_yasl_frame *frame,
    uint64_t now_ms);
WUI_TK_EXPORT struct wui_tk_surface *wui_tk_yasl_ui_key_surface(wui_tk_yasl_window *w);
WUI_TK_EXPORT wui_tk_css_scale_ctx wui_tk_yasl_ui_scale(const wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_ui_restyle(wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_ui_set_style(
    wui_tk_yasl_window *w,
    const wui_tk_css_sheet *sheet,
    const wui_tk_css_sheet *theme_sheet,
    uint32_t background);
WUI_TK_EXPORT void wui_tk_yasl_ui_relayout(wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_ui_hide_pointer(wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_ui_update_cursor(wui_tk_yasl_window *w);
WUI_TK_EXPORT bool wui_tk_yasl_menu_open(
    wui_tk_yasl_window *w,
    const wui_tk_menu_item *items,
    int n,
    wui_tk_vec2i at,
    wui_tk_action_fn fn,
    wui_tk_menu_submenu_provider_fn submenu,
    void *userdata);
WUI_TK_EXPORT void wui_tk_yasl_menu_close(wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_menu_sync(wui_tk_yasl_window *w);
WUI_TK_EXPORT struct wui_tk_surface *wui_tk_yasl_ui_surface(wui_tk_yasl_window *w);
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_yasl_ui_root(wui_tk_yasl_window *w);
WUI_TK_EXPORT void *wui_tk_yasl_ui_content(const wui_tk_yasl_window *w);

/* Frame statistics & present watch */
WUI_TK_EXPORT wui_tk_yasl_present_watch *wui_tk_yasl_present_watch_new(void);
WUI_TK_EXPORT wui_tk_yasl_present_watch *wui_tk_yasl_present_watch_ref(
    wui_tk_yasl_present_watch *w);
WUI_TK_EXPORT void wui_tk_yasl_present_watch_unref(wui_tk_yasl_present_watch *w);
WUI_TK_EXPORT void wui_tk_yasl_present_watch_note_presented(
    wui_tk_yasl_present_watch *w);
WUI_TK_EXPORT uint64_t wui_tk_yasl_present_watch_take_presented(
    wui_tk_yasl_present_watch *w);
WUI_TK_EXPORT void wui_tk_yasl_frame_stats_print(wui_tk_yasl_frame_stats *st);
WUI_TK_EXPORT void wui_tk_yasl_frame_stats_tick(wui_tk_yasl_frame_stats *st);
WUI_TK_EXPORT void wui_tk_yasl_render_begin(wui_tk_yasl_frame_stats *st);
WUI_TK_EXPORT void wui_tk_yasl_render_end_and_count_frame(wui_tk_yasl_frame_stats *st);

/* Drag and drop memory payload helpers */
WUI_TK_EXPORT const char *wui_tk_yasl_drop_save_image(
    const char *mime,
    const char *data,
    size_t len);
WUI_TK_EXPORT void wui_tk_yasl_drop_cleanup(void);

#endif /* WUI_TK_ENABLE_YASL */

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HOST_YASL_H */
