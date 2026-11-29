/* Optional SDL3 window, chrome, Wayland resize pacer, IME, Vulkan, and MenuPopup host adapter. */

#ifndef WUI_TK_HOST_SDL3_H
#define WUI_TK_HOST_SDL3_H

#include "wui_tk/arena.h"
#include "wui_tk/chrome.h"
#include "wui_tk/geom.h"
#include "wui_tk/imm.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Forward declarations avoid pulling SDL3 or Vulkan headers into callers. */
struct SDL_Window;
union SDL_Event;

/* Presentation timing sample in the event loop's nanosecond clock domain. */
typedef struct wui_tk_resize_timing {
    uint64_t presented_ns;
    uint64_t period_ns;
    uint64_t sampled_ns;
    uint8_t variable;
    uint8_t reserved[7];
} wui_tk_resize_timing;

/* Coalesces interactive resize changes until an optimal cutoff in the refresh cycle.
 * Zero-initialized {0} is a valid unscheduled pacer. */
typedef struct wui_tk_resize_pacer {
    uint64_t cutoff_ns;
    uint64_t target_ns;
    uint64_t previous_cutoff_ns;
    uint64_t period_ns;
    uint64_t frame_cost_ns;
    uint64_t last_draw_ns;
    uint64_t last_sample_ns;
    uint32_t cutoff_attempt;
    uint8_t has_cutoff;
    uint8_t has_target;
    uint8_t has_previous_cutoff;
    uint8_t has_last_draw;
    uint8_t variable;
    uint8_t drew_first_size;
    uint8_t reserved[2];
} wui_tk_resize_pacer;

/* Menu popup item descriptor for SDL3/native or custom GPU menu hooks. */
typedef struct wui_tk_menu_item_desc {
    wui_tk_str label;
    wui_tk_str shortcut;
    void (*on_activate)(void *userdata);
    void *userdata;
    uint8_t checked;
    uint8_t enabled;
    uint8_t separator;
    uint8_t reserved[5];
} wui_tk_menu_item_desc;

/* Platform menu host callback table bridging simple flat popup triggers. */
typedef struct wui_tk_host_sdl3_menu_hooks {
    void *userdata;
    bool (*show_popup)(
        void *userdata,
        struct SDL_Window *window,
        wui_tk_vec2f anchor_pos,
        const wui_tk_menu_item_desc *items,
        size_t item_count);
} wui_tk_host_sdl3_menu_hooks;

/* Presentation style for wui_tk_menu_popup (system native OS controls vs. custom GPU popup). */
typedef enum wui_tk_menu_style {
    WUI_TK_MENU_STYLE_SYSTEM = 0,
    WUI_TK_MENU_STYLE_CUSTOM = 1
} wui_tk_menu_style;

/* Entry kind in a normalized native menu tree passed to host native-menu hooks. */
typedef enum wui_tk_native_menu_item_kind {
    WUI_TK_NATIVE_MENU_COMMAND = 0,
    WUI_TK_NATIVE_MENU_SUBMENU = 1,
    WUI_TK_NATIVE_MENU_SEPARATOR = 2,
    WUI_TK_NATIVE_MENU_LABEL = 3
} wui_tk_native_menu_item_kind;

/* Normalized hierarchical menu entry with PUA glyphs stripped for OS native menu bars/popups. */
typedef struct wui_tk_native_menu_item {
    wui_tk_native_menu_item_kind kind;
    int32_t command_id;
    const char *label;
    const char *shortcut;
    uint8_t checked;
    uint8_t enabled;
    uint8_t reserved[2];
    const struct wui_tk_native_menu_item *children;
    size_t child_count;
} wui_tk_native_menu_item;

/* Native menu platform bridge installed once at application startup (Win32 / AppKit). */
typedef struct wui_tk_host_sdl3_native_menu_hooks {
    void *userdata;
    bool (*uses_native_controls)(void *userdata);
    int32_t (*show_native_menu)(
        void *userdata,
        struct SDL_Window *window,
        const wui_tk_native_menu_item *items,
        size_t item_count,
        const float *optional_anchor_xy);
} wui_tk_host_sdl3_native_menu_hooks;

/* Callback invoked when a MenuPopup item is activated (deferred via wui_tk_imm_defer_action). */
typedef void (*wui_tk_menu_action_fn)(void *userdata);

struct wui_tk_menu_popup_impl;

/* Retained/immediate builder bridging context, button, and title-bar dropdown menus.
 * Zero-initialized {0} is valid; call wui_tk_menu_popup_init() / destroy() or stack usage. */
typedef struct wui_tk_menu_popup {
    struct wui_tk_menu_popup_impl *impl;
} wui_tk_menu_popup;

typedef void (*wui_tk_menu_submenu_fn)(wui_tk_menu_popup *submenu, wui_tk_imm_ctx *imm, void *userdata);

/* Maximum key presses queued per frame by wui_tk_host_sdl3_push_event(). */
#define WUI_TK_SDL3_MAX_FRAME_KEYS 32u

/* Opaque-friendly SDL3 input accumulator translating SDL_Event records to wui_tk_imm_input.
 * Zero-initialized {0} is valid. */
typedef struct wui_tk_host_sdl3_state {
    wui_tk_vec2f mouse_pos;
    wui_tk_vec2f prev_mouse_pos;
    wui_tk_vec2f mouse_click_origin[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_down[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_clicked[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_double_clicked[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_released[WUI_TK_MOUSE_COUNT];
    float wheel_x;
    float wheel_y;
    uint32_t mods;
    wui_tk_imm_key_event keys_pressed[WUI_TK_SDL3_MAX_FRAME_KEYS];
    size_t keys_pressed_count;
    char text_buf[256];
    size_t text_len;
    uint8_t quit_requested;
    uint8_t window_resized;
    uint8_t window_exposed;
    uint8_t window_focused;
    uint32_t last_cursor_applied;
    wui_tk_cursor active_cursor;
    void *sdl_cursors[9];
    uint32_t keys_down[WUI_TK_SDL3_MAX_FRAME_KEYS];
    size_t keys_down_count;
    char ime_comp_buf[256];
    size_t ime_comp_len;
    int32_t ime_cursor;
    int32_t ime_selection_len;
} wui_tk_host_sdl3_state;

/* Wayland interactive resize presentation pacer wrapping SDL property contract.
 * Zero-initialized {0} is valid (inactive until init succeeds). */
struct wui_tk_wayland_resize_impl;
typedef struct wui_tk_wayland_resize {
    struct wui_tk_wayland_resize_impl *impl;
} wui_tk_wayland_resize;

/* SDL3 custom title-bar chrome helper managing hit testing, platform controls, and double-click maximize.
 * Zero-initialized {0} is valid. */
struct wui_tk_window_chrome_impl;
typedef struct wui_tk_window_chrome {
    struct wui_tk_window_chrome_impl *impl;
} wui_tk_window_chrome;

/* ---- Core SDL3 Input, Wake Latch, Display Scale, Clipboard, IME, Vulkan ---- */

/* Releases cached SDL cursor objects in state and resets *state to zero. */
WUI_TK_EXPORT void wui_tk_host_sdl3_destroy(wui_tk_host_sdl3_state *state);

/* Translates one SDL_Event into state and returns true when the event is a wake event
 * or UI input event. Thread-affine: call on the SDL main thread. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_push_event(
    wui_tk_host_sdl3_state *state,
    const union SDL_Event *event);

/* Alias matching ProcessSdlEvent terminology; forwards to wui_tk_host_sdl3_push_event(). */
WUI_TK_EXPORT bool wui_tk_host_sdl3_process_event(
    wui_tk_host_sdl3_state *state,
    const union SDL_Event *event);

/* Translates one SDL_Event into a retained wui_tk_ui_event; returns true when translated. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_translate_ui_event(
    const union SDL_Event *event,
    wui_tk_ui_event *out_event);

/* Queries logical window size and device pixel ratio (DPR) from window, optionally updating imm. */
WUI_TK_EXPORT void wui_tk_host_sdl3_update_display_scale(
    struct SDL_Window *window,
    wui_tk_imm_ctx *optional_imm,
    wui_tk_vec2f *out_logical_size,
    float *out_dpr);

/* Populates out_input from accumulated per-frame state at now_ms. */
WUI_TK_EXPORT void wui_tk_host_sdl3_begin_frame(
    wui_tk_host_sdl3_state *state,
    struct SDL_Window *window,
    uint32_t now_ms,
    wui_tk_imm_input *out_input);

/* Clears transient per-frame edges (clicks, wheel, keys, text) after a frame completes. */
WUI_TK_EXPORT void wui_tk_host_sdl3_end_frame(wui_tk_host_sdl3_state *state);

/* Thread-safe wake latch pushing one SDL_EVENT_USER event until consumed on the main loop. */
WUI_TK_EXPORT void wui_tk_host_sdl3_wake_main_loop(void);

/* Returns true when event is the wake event pushed by wui_tk_host_sdl3_wake_main_loop()
 * and atomically clears the wake latch so subsequent wakes can enqueue another event. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_consume_wake_event(const union SDL_Event *event);

/* Reads UTF-8 clipboard text into scratch_arena (empty when unavailable). */
WUI_TK_EXPORT wui_tk_str wui_tk_host_sdl3_get_clipboard_text(wui_tk_arena *scratch_arena);

/* Writes UTF-8 text to the SDL3 system clipboard. */
WUI_TK_EXPORT void wui_tk_host_sdl3_set_clipboard_text(wui_tk_str utf8);

/* Returns clipboard hooks bound to SDL3 system clipboard calls. */
WUI_TK_EXPORT wui_tk_imm_clipboard_hooks wui_tk_host_sdl3_clipboard_hooks(void);

/* Updates the active IME text-input rectangle on window in logical coordinates.
 * Passing an empty rect disables text input on window. */
WUI_TK_EXPORT void wui_tk_host_sdl3_set_text_input_rect(
    struct SDL_Window *window,
    wui_tk_rect2i rect,
    int32_t cursor_offset_px);

/* Applies a logical wui_tk_cursor shape to SDL3 mouse cursor when changed. */
WUI_TK_EXPORT void wui_tk_host_sdl3_apply_cursor(
    wui_tk_host_sdl3_state *state,
    wui_tk_cursor cursor);

/* Returns required Vulkan instance extension names from SDL3, or NULL when unsupported. */
WUI_TK_EXPORT const char *const *wui_tk_host_sdl3_vk_instance_extensions(uint32_t *out_count);

/* Creates a VkSurfaceKHR for window using vk_instance (VkInstance) and vk_alloc
 * (const VkAllocationCallbacks * or NULL), writing VkSurfaceKHR into *out_vk_surface. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_create_vk_surface(
    struct SDL_Window *window,
    void *vk_instance,
    const void *vk_alloc,
    void *out_vk_surface);

/* Presents a menu popup at anchor_pos using custom hooks when provided, or fallback rendering. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_show_menu(
    const wui_tk_host_sdl3_menu_hooks *hooks,
    struct SDL_Window *window,
    wui_tk_vec2f anchor_pos,
    const wui_tk_menu_item_desc *items,
    size_t item_count);

/* ---- ResizeFramePacer & WaylandResize ---- */

/* Returns true when timing holds a usable, fresh presentation sample relative to now_ns. */
WUI_TK_EXPORT bool wui_tk_resize_timing_is_fresh(
    wui_tk_resize_timing timing,
    uint64_t now_ns);

/* Returns true when smoothed frame cost fits inside period_ns with scheduling margin. */
WUI_TK_EXPORT bool wui_tk_resize_pacer_has_budget(
    const wui_tk_resize_pacer *pacer,
    uint64_t period_ns);

/* Returns true while cutoff probe attempts remain before scheduling disables itself. */
WUI_TK_EXPORT bool wui_tk_resize_pacer_can_schedule(const wui_tk_resize_pacer *pacer);

/* Updates resize pacer cutoff timing for an interactive resize cycle at now_ns. */
WUI_TK_EXPORT void wui_tk_resize_pacer_update(
    wui_tk_resize_pacer *pacer,
    uint64_t now_ns,
    wui_tk_resize_timing timing,
    bool interactive,
    bool size_pending);

/* Returns whole milliseconds to wait before drawing, or 0 when ready to draw. */
WUI_TK_EXPORT int32_t wui_tk_resize_pacer_wait_ms(
    const wui_tk_resize_pacer *pacer,
    uint64_t now_ns);

/* Consumes the scheduled resize frame and returns targeted presentation time in *out_target_ns. */
WUI_TK_EXPORT bool wui_tk_resize_pacer_begin_frame(
    wui_tk_resize_pacer *pacer,
    uint64_t now_ns,
    uint64_t *out_target_ns);

/* Records measured frame draw elapsed_ns using an asymmetric moving filter. */
WUI_TK_EXPORT void wui_tk_resize_pacer_record_cost(
    wui_tk_resize_pacer *pacer,
    uint64_t elapsed_ns);

/* Advances cutoff probe index after a missed refresh. */
WUI_TK_EXPORT void wui_tk_resize_pacer_note_missed_refresh(wui_tk_resize_pacer *pacer);

/* Resets pacer schedule and probe counter (for example after moving to another display). */
WUI_TK_EXPORT void wui_tk_resize_pacer_reset(wui_tk_resize_pacer *pacer);

/* Initializes Wayland resize pacing for window (only active on wayland + mailbox swapchains). */
WUI_TK_EXPORT wui_tk_status wui_tk_wayland_resize_init(
    wui_tk_wayland_resize *wr,
    struct SDL_Window *window,
    bool mailbox);

/* Releases Wayland resize pacing properties and internal state. */
WUI_TK_EXPORT void wui_tk_wayland_resize_destroy(wui_tk_wayland_resize *wr);

WUI_TK_EXPORT bool wui_tk_wayland_resize_is_active(const wui_tk_wayland_resize *wr);
WUI_TK_EXPORT int32_t wui_tk_wayland_resize_wait_ms(const wui_tk_wayland_resize *wr);
WUI_TK_EXPORT int32_t wui_tk_wayland_resize_update(wui_tk_wayland_resize *wr, bool size_pending);
WUI_TK_EXPORT void wui_tk_wayland_resize_invalidate_timing(wui_tk_wayland_resize *wr);
WUI_TK_EXPORT const char *wui_tk_wayland_resize_begin_frame(wui_tk_wayland_resize *wr, bool size_pending);
WUI_TK_EXPORT void wui_tk_wayland_resize_end_frame(wui_tk_wayland_resize *wr, uint64_t elapsed_ns);

/* ---- SDL3 Window Chrome ---- */

WUI_TK_EXPORT wui_tk_status wui_tk_window_chrome_init(
    wui_tk_window_chrome *wc,
    struct SDL_Window *window,
    bool custom_decorations,
    const wui_tk_window_decoration_layout *optional_layout);

WUI_TK_EXPORT void wui_tk_window_chrome_destroy(wui_tk_window_chrome *wc);
WUI_TK_EXPORT bool wui_tk_window_chrome_is_custom(const wui_tk_window_chrome *wc);
WUI_TK_EXPORT wui_tk_window_decoration_layout wui_tk_window_chrome_layout(const wui_tk_window_chrome *wc);
WUI_TK_EXPORT bool wui_tk_window_chrome_controls_on_left(const wui_tk_window_chrome *wc);

WUI_TK_EXPORT void wui_tk_window_chrome_begin_frame(wui_tk_window_chrome *wc, float title_bar_height);
WUI_TK_EXPORT void wui_tk_window_chrome_add_interactive_item(wui_tk_window_chrome *wc, const wui_tk_imm_ctx *imm);
WUI_TK_EXPORT void wui_tk_window_chrome_add_interactive_rect(wui_tk_window_chrome *wc, wui_tk_vec2f min, wui_tk_vec2f max);
WUI_TK_EXPORT void wui_tk_window_chrome_end_frame(wui_tk_window_chrome *wc, bool draggable, float ui_scale);
WUI_TK_EXPORT wui_tk_window_hit_area wui_tk_window_chrome_hit_test(wui_tk_window_chrome *wc, float x, float y);

WUI_TK_EXPORT float wui_tk_window_chrome_controls_width(const wui_tk_window_chrome *wc, float ui_scale);
WUI_TK_EXPORT bool wui_tk_window_chrome_draw_controls(
    wui_tk_window_chrome *wc,
    wui_tk_imm_ctx *imm,
    wui_tk_vec2f origin,
    float height,
    wui_tk_str minimize_tooltip,
    wui_tk_str maximize_tooltip,
    wui_tk_str restore_tooltip,
    wui_tk_str close_tooltip);

WUI_TK_EXPORT bool wui_tk_window_chrome_is_maximized(const wui_tk_window_chrome *wc);
WUI_TK_EXPORT void wui_tk_window_chrome_toggle_maximized(wui_tk_window_chrome *wc);
WUI_TK_EXPORT bool wui_tk_window_chrome_is_fullscreen(const wui_tk_window_chrome *wc);
WUI_TK_EXPORT void wui_tk_window_chrome_toggle_fullscreen(wui_tk_window_chrome *wc);
WUI_TK_EXPORT bool wui_tk_window_chrome_has_pending_tooltip(const wui_tk_window_chrome *wc, double now_seconds);
WUI_TK_EXPORT void wui_tk_window_chrome_process_event(wui_tk_window_chrome *wc, const union SDL_Event *event);

/* ---- MenuPopup Controller (System Native Menus or Custom GPU Menus) ---- */

WUI_TK_EXPORT void wui_tk_menu_set_native_hooks(const wui_tk_host_sdl3_native_menu_hooks *hooks);
WUI_TK_EXPORT void wui_tk_menu_set_native_replay(bool replay);
WUI_TK_EXPORT void wui_tk_menu_set_style(wui_tk_menu_style style);
WUI_TK_EXPORT bool wui_tk_menu_uses_native(void);

WUI_TK_EXPORT wui_tk_status wui_tk_menu_popup_init(wui_tk_menu_popup *menu, wui_tk_str id);
WUI_TK_EXPORT void wui_tk_menu_popup_destroy(wui_tk_menu_popup *menu);
WUI_TK_EXPORT bool wui_tk_menu_popup_begin_item(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm);
WUI_TK_EXPORT bool wui_tk_menu_popup_begin_at(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm, bool open);
WUI_TK_EXPORT bool wui_tk_menu_popup_begin_title(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm, bool open);
WUI_TK_EXPORT bool wui_tk_menu_popup_is_native(const wui_tk_menu_popup *menu);
WUI_TK_EXPORT void wui_tk_menu_popup_item(
    wui_tk_menu_popup *menu,
    wui_tk_imm_ctx *imm,
    wui_tk_str label,
    wui_tk_menu_action_fn action,
    void *userdata,
    wui_tk_str shortcut,
    bool checked,
    bool enabled,
    wui_tk_str tooltip);
WUI_TK_EXPORT void wui_tk_menu_popup_submenu(
    wui_tk_menu_popup *menu,
    wui_tk_imm_ctx *imm,
    wui_tk_str label,
    wui_tk_menu_submenu_fn build,
    void *userdata,
    bool enabled);
WUI_TK_EXPORT void wui_tk_menu_popup_separator(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm);
WUI_TK_EXPORT void wui_tk_menu_popup_label(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm, wui_tk_str text);
WUI_TK_EXPORT void wui_tk_menu_popup_info(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm, wui_tk_str text);
WUI_TK_EXPORT void wui_tk_menu_popup_end(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HOST_SDL3_H */
