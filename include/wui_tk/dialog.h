/* Modal dialog window manager supporting parented OS SDL3 windows and in-window card fallback. */

#ifndef WUI_TK_DIALOG_H
#define WUI_TK_DIALOG_H

#include "wui_tk/geom.h"
#include "wui_tk/host_sdl3.h"
#include "wui_tk/imm.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

struct SDL_Window;
union SDL_Event;

/* Optional Escape key gate callback invoked by modal card mode.
 * Returns true while content consumes Escape directly (e.g. shortcut capture). */
typedef bool (*wui_tk_dialog_escape_fn)(void *userdata);

/* Modal dialog dimensions and behavior in unscaled logical pixels.
 * Zero-initialized {0} uses standard defaults (520 px wide, 24x22 padding, compact spacing). */
typedef struct wui_tk_dialog_options {
    float width;
    float height;
    float min_width;
    float min_height;
    float padding_x;
    float padding_y;
    uint8_t resizable;
    uint8_t disable_compact_spacing;
    uint8_t popup_title_bar;
    uint8_t reserved[5];
    wui_tk_dialog_escape_fn escape_handled;
    void *escape_userdata;
} wui_tk_dialog_options;

/* Host callbacks invoked when secondary dialog SDL windows attach or tear down GPU swapchains/drops. */
typedef struct wui_tk_dialog_window_hooks {
    void *userdata;
    void (*on_window_attached)(void *userdata, struct SDL_Window *window);
    void (*on_window_releasing)(void *userdata, struct SDL_Window *window);
} wui_tk_dialog_window_hooks;

/* Logical position and size of the topmost interactive viewport. */
typedef struct wui_tk_ui_viewport_info {
    uint32_t viewport_id;
    struct SDL_Window *window;
    wui_tk_vec2f pos;
    wui_tk_vec2f size;
} wui_tk_ui_viewport_info;

/* Built secondary dialog window scene ready for multi-window GPU swapchain presentation. */
typedef struct wui_tk_dialog_scene_view {
    uint32_t viewport_id;
    struct SDL_Window *window;
    const wui_tk_scene *scene;
    wui_tk_color clear_color;
    float dpr;
} wui_tk_dialog_scene_view;

/* Returns standard DialogOptions matching AutoEdit defaults. */
WUI_TK_EXPORT wui_tk_dialog_options wui_tk_dialog_options_default(void);

/* Marks dialog id open for subsequent wui_tk_dialog_begin() calls. */
WUI_TK_EXPORT void wui_tk_dialog_open(wui_tk_str id);

/* Begins modal dialog id while open. Creates a parented modal SDL window when enabled,
 * or renders a centered scrim + modal card inside caller_ctx (or wui_tk_imm_current()). */
WUI_TK_EXPORT bool wui_tk_dialog_begin(
    wui_tk_imm_ctx *caller_ctx,
    wui_tk_str id,
    wui_tk_str title,
    const wui_tk_dialog_options *options,
    bool *io_open);

/* Completes the current dialog scope started by a true wui_tk_dialog_begin(). */
WUI_TK_EXPORT void wui_tk_dialog_end(wui_tk_imm_ctx *caller_ctx);

/* Requests closing the innermost active dialog scope. */
WUI_TK_EXPORT void wui_tk_dialog_close(void);

WUI_TK_EXPORT bool wui_tk_dialog_is_open(wui_tk_str id);
WUI_TK_EXPORT bool wui_tk_dialog_is_any_open(void);

/* Enables secondary modal OS windows on supported video drivers (x11, wayland, windows, cocoa). */
WUI_TK_EXPORT bool wui_tk_dialog_enable_windows(
    struct SDL_Window *main_window,
    uint64_t renderer_window_flags,
    const wui_tk_dialog_window_hooks *hooks);

/* Tears down secondary dialog windows (invoking release hooks) and falls back to modal cards. */
WUI_TK_EXPORT void wui_tk_dialog_disable_windows(void);
WUI_TK_EXPORT bool wui_tk_dialog_windows_enabled(void);
WUI_TK_EXPORT bool wui_tk_dialog_window_failed(void);

/* Releases all internal dialog states and cached windows (call at shutdown). */
WUI_TK_EXPORT void wui_tk_dialog_shutdown(void);

/* Advances per-dialog window contexts at the start of each main-thread frame. */
WUI_TK_EXPORT void wui_tk_dialog_begin_windows_frame(
    float dt_seconds,
    uint32_t now_ms,
    wui_tk_motion_preset motion_preset,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts);

/* Completes live dialog frames and writes built secondary window scenes sorted front-to-back.
 * Returned array pointer remains valid until the next frame call or shutdown. */
WUI_TK_EXPORT void wui_tk_dialog_end_windows_frame(
    const wui_tk_dialog_scene_view **out_views,
    size_t *out_count);

/* Routes SDL events to open dialog windows and blocks parent input when a modal dialog is open. */
WUI_TK_EXPORT bool wui_tk_dialog_filter_event(const union SDL_Event *event);

WUI_TK_EXPORT wui_tk_ui_viewport_info wui_tk_dialog_input_viewport(
    struct SDL_Window *main_window,
    const wui_tk_imm_ctx *fallback_ctx);
WUI_TK_EXPORT wui_tk_imm_ctx *wui_tk_dialog_active_context(void);
WUI_TK_EXPORT struct SDL_Window *wui_tk_dialog_parent_window(struct SDL_Window *window);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_DIALOG_H */
