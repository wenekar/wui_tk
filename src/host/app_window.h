#ifndef WUI_TK_APP_WINDOW_H
#define WUI_TK_APP_WINDOW_H

#include "wui_tk/file_dialog.h"
#include "wui_tk/imm.h"
#include "wui_tk/render.h"
#include "wui_tk/view.h"

typedef struct wui_tk_app_window {
    void *state;
    wui_tk_renderer *renderer;
    wui_tk_surface *ui;
    wui_tk_surface_host ui_host;
    wui_tk_imm_clipboard_hooks clipboard;
    wui_tk_gpu_target_desc drawable;
    const char *platform;
    bool changed;
    bool close_requested;
    bool closed;
    bool retry_frame;
#ifdef __APPLE__
    bool frame_log_enabled;
    uint64_t pointer_queued_ns;
    uint64_t pointer_delivered_ns;
    uint64_t refresh_hint_ns;
    uint32_t pointer_moves;
#endif
} wui_tk_app_window;

typedef struct wui_tk_app_geometry {
    wui_tk_vec2i size;
    wui_tk_vec2i pixels;
    bool suspended;
} wui_tk_app_geometry;

typedef struct wui_tk_app_window_ops {
    wui_tk_status (*open)(wui_tk_app_window *window, const char *title, const char *app_id,
                          wui_tk_vec2i size);
    void (*close)(wui_tk_app_window *window);
    wui_tk_status (*pump)(wui_tk_app_window *window, int timeout_ms);
    void (*wake)(wui_tk_app_window *window);
    wui_tk_app_geometry (*geometry)(wui_tk_app_window *window);
    void (*begin_input)(wui_tk_app_window *window, uint32_t now_ms, wui_tk_imm_input *input);
    void (*end_input)(wui_tk_app_window *window);
    void (*cursor)(wui_tk_app_window *window, wui_tk_cursor cursor);
    void (*set_title)(wui_tk_app_window *window, const char *title);
    wui_tk_native_window (*native_window)(const wui_tk_app_window *window);
    wui_tk_status (*present_cpu)(wui_tk_app_window *window, const wui_tk_scene *scene,
                                 const wui_tk_app_geometry *geometry, float dpr,
                                 wui_tk_color clear, uint32_t now_ms);
} wui_tk_app_window_ops;

extern const wui_tk_app_window_ops wui_tk_yasl_app_window_ops;
extern const wui_tk_app_window_ops wui_tk_sdl3_app_window_ops;

#endif
