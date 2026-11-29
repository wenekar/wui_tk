/* Optional SDL3 window, event, wake-latch, resize-pacer, clipboard, IME, Vulkan, and menu host adapter. */

#ifndef WUI_TK_HOST_SDL3_H
#define WUI_TK_HOST_SDL3_H

#include "wui_tk/arena.h"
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

/* Platform menu host callback table bridging MenuPopup triggers. */
typedef struct wui_tk_host_sdl3_menu_hooks {
    void *userdata;
    bool (*show_popup)(
        void *userdata,
        struct SDL_Window *window,
        wui_tk_vec2f anchor_pos,
        const wui_tk_menu_item_desc *items,
        size_t item_count);
} wui_tk_host_sdl3_menu_hooks;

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
} wui_tk_host_sdl3_state;

/* Releases cached SDL cursor objects in state and resets *state to zero. */
WUI_TK_EXPORT void wui_tk_host_sdl3_destroy(wui_tk_host_sdl3_state *state);

/* Translates one SDL_Event into state and returns true when the event is a wake event
 * or UI input event. Thread-affine: call on the SDL main thread. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_push_event(
    wui_tk_host_sdl3_state *state,
    const union SDL_Event *event);

/* Translates one SDL_Event into a retained wui_tk_ui_event; returns true when translated. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_translate_ui_event(
    const union SDL_Event *event,
    wui_tk_ui_event *out_event);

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

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HOST_SDL3_H */
