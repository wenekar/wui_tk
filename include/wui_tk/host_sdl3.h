/* Optional SDL3 retained event translation, cursor, clipboard, IME, Vulkan, and resize-pacer host adapter. */

#ifndef WUI_TK_HOST_SDL3_H
#define WUI_TK_HOST_SDL3_H

#include "wui_tk/arena.h"
#include "wui_tk/geom.h"
#include "wui_tk/platform.h"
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

/* Interactive resize frame pacer coalescing resizes until an optimal cutoff in the refresh cycle.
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

/* Cached SDL3 system cursor objects owned by a host instance.
 * Zero-initialized {0} is valid; call wui_tk_host_sdl3_destroy() to release cursors. */
typedef struct wui_tk_host_sdl3_state {
    uint32_t last_cursor_applied;
    wui_tk_cursor active_cursor;
    void *sdl_cursors[9];
} wui_tk_host_sdl3_state;

/* Per-window state for dispatching SDL3 events into a caller-owned wui_tk_surface.
 * Zero-initialized {0} is valid and defaults to a device pixel ratio of 1.0 without a bound
 * SDL_Window. Borrows window and userdata; the caller owns both the window and this struct. */
typedef struct wui_tk_host_sdl3_surface_state {
    struct SDL_Window *window;
    void *userdata;
    float dpr;
    uint32_t double_click_ms;
    bool double_click_queried;
    bool paste_pending;
    bool text_input_active;
} wui_tk_host_sdl3_surface_state;

/* Wayland interactive resize presentation pacer wrapping the SDL property contract.
 * Zero-initialized {0} is valid and inactive until initialization succeeds. */
struct wui_tk_wayland_resize_impl;
typedef struct wui_tk_wayland_resize {
    struct wui_tk_wayland_resize_impl *impl;
} wui_tk_wayland_resize;

/* Releases cached SDL cursor objects in state and resets *state to zero. Ignores NULL. */
WUI_TK_EXPORT void wui_tk_host_sdl3_destroy(wui_tk_host_sdl3_state *state);

/* Initializes state for window (NULL selects headless operation at a device pixel ratio of
 * 1.0) and returns a wui_tk_surface_host wired to SDL3 clipboard, IME text-input area, and
 * platform double-click interval callbacks with userdata set to state. Keep state alive
 * while the surface uses the returned host. Custom callbacks can read their own context
 * from state->userdata. Override try_copy_text to replace the SDL3 clipboard writer.
 * Returns a zeroed host when state is NULL. */
WUI_TK_EXPORT wui_tk_surface_host wui_tk_host_sdl3_surface_host(
    wui_tk_host_sdl3_surface_state *state,
    struct SDL_Window *window);

/* Translates and dispatches a single SDL_Event into surface using per-window state.
 * Processes pointer motion, mouse buttons (with click counts and modifier flags),
 * horizontal and vertical mouse wheel scrolling, pointer leave, keyboard and keypad keys
 * (setting text_deferred while IME text input is active), committed text, IME composition
 * (SDL_EVENT_TEXT_EDITING), file drops (SDL_EVENT_DROP_FILE), window focus transitions,
 * and window resize, pixel-size, and display-scale changes. Scales logical SDL pointer and
 * drop coordinates by the device pixel ratio of state->window (or state->dpr when
 * state->window is NULL), updates surface viewport and DPI scale on geometry or scale
 * events, and flushes deferred clipboard paste requests raised through the paste_text
 * callback of wui_tk_host_sdl3_surface_host(). Multi-window hosts must route events to the
 * matching window before calling this function. Returns true when event is recognized and
 * processed for surface, or false when state, surface, or event is NULL or event has no
 * surface mapping. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_dispatch_surface_event(
    wui_tk_host_sdl3_surface_state *state,
    struct wui_tk_surface *surface,
    const union SDL_Event *event);

/* Translates a single SDL_Event into a retained wui_tk_ui_event.
 * Returns false when event or out_event is NULL or when event has no retained UI mapping. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_translate_ui_event(
    const union SDL_Event *event,
    wui_tk_ui_event *out_event);

/* Forwards SDL_EVENT_WINDOW_FOCUS_GAINED, SDL_EVENT_WINDOW_FOCUS_LOST,
 * SDL_EVENT_WINDOW_ENTER_FULLSCREEN, SDL_EVENT_WINDOW_LEAVE_FULLSCREEN, and non-repeat
 * SDL_EVENT_KEY_DOWN events to observer callbacks. Ignores NULL observer, NULL event,
 * NULL callback pointers, repeated key presses, and key releases. */
WUI_TK_EXPORT void wui_tk_host_sdl3_observe_event(
    const wui_tk_host_observer *observer,
    const union SDL_Event *event);

/* Queries logical window size and device pixel ratio from window into non-NULL output pointers.
 * Writes {0, 0} and 1.0f when window is NULL or its size query fails. */
WUI_TK_EXPORT void wui_tk_host_sdl3_update_display_scale(
    struct SDL_Window *window,
    wui_tk_vec2f *out_logical_size,
    float *out_dpr);

/* Pushes a single SDL_EVENT_USER wake event onto the SDL queue if no wake is already pending.
 * Safe to call from any thread. */
WUI_TK_EXPORT void wui_tk_host_sdl3_wake_main_loop(void);

/* Consumes a wake event pushed by wui_tk_host_sdl3_wake_main_loop() and clears the wake latch.
 * Returns false when event is NULL or is not an SDL_EVENT_USER wake event. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_consume_wake_event(const union SDL_Event *event);

/* Reads UTF-8 clipboard text into scratch_arena and returns an empty slice when unavailable or
 * when scratch_arena is NULL. */
WUI_TK_EXPORT wui_tk_str wui_tk_host_sdl3_get_clipboard_text(wui_tk_arena *scratch_arena);

/* Writes UTF-8 text to the SDL3 system clipboard. Writes an empty string when utf8 is empty. */
WUI_TK_EXPORT void wui_tk_host_sdl3_set_clipboard_text(wui_tk_str utf8);

/* Updates the active IME text-input rectangle on window in logical coordinates.
 * Stops text input on window when rect is empty. Ignores NULL window. */
WUI_TK_EXPORT void wui_tk_host_sdl3_set_text_input_rect(
    struct SDL_Window *window,
    wui_tk_rect2i rect,
    int32_t cursor_offset_px);

/* Applies cursor to the SDL3 mouse cursor when changed, caching system cursor handles in state.
 * Ignores NULL state. */
WUI_TK_EXPORT void wui_tk_host_sdl3_apply_cursor(
    wui_tk_host_sdl3_state *state,
    wui_tk_cursor cursor);

/* Returns required Vulkan instance extension names from SDL3, or NULL when Vulkan is unavailable.
 * Writes the extension count to out_count when non-NULL. */
WUI_TK_EXPORT const char *const *wui_tk_host_sdl3_vk_instance_extensions(uint32_t *out_count);

/* Creates a VkSurfaceKHR for window using vk_instance (VkInstance) and vk_alloc
 * (const VkAllocationCallbacks * or NULL), writing VkSurfaceKHR into *out_vk_surface.
 * Returns false when Vulkan is unavailable, any required pointer is NULL, or creation fails. */
WUI_TK_EXPORT bool wui_tk_host_sdl3_create_vk_surface(
    struct SDL_Window *window,
    void *vk_instance,
    const void *vk_alloc,
    void *out_vk_surface);

/* Returns true when timing contains a fresh presentation sample relative to now_ns. */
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

/* Consumes the scheduled resize frame and writes the target presentation time into out_target_ns.
 * Returns false when pacer is NULL or no target timestamp was scheduled. */
WUI_TK_EXPORT bool wui_tk_resize_pacer_begin_frame(
    wui_tk_resize_pacer *pacer,
    uint64_t now_ns,
    uint64_t *out_target_ns);

/* Records measured frame draw elapsed_ns using an asymmetric moving filter. */
WUI_TK_EXPORT void wui_tk_resize_pacer_record_cost(
    wui_tk_resize_pacer *pacer,
    uint64_t elapsed_ns);

/* Advances the cutoff probe index after a missed refresh and clears the current schedule. */
WUI_TK_EXPORT void wui_tk_resize_pacer_note_missed_refresh(wui_tk_resize_pacer *pacer);

/* Resets the pacer schedule and probe counter, for example after moving to another display. */
WUI_TK_EXPORT void wui_tk_resize_pacer_reset(wui_tk_resize_pacer *pacer);

/* Initializes Wayland resize pacing for window when running on Wayland with a mailbox swapchain.
 * Errors: WUI_TK_ERR_INVALID_ARG when wr is NULL; WUI_TK_ERR_OUT_OF_MEMORY on allocation failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_wayland_resize_init(
    wui_tk_wayland_resize *wr,
    struct SDL_Window *window,
    bool mailbox);

/* Releases Wayland resize pacing properties and internal state. Ignores NULL or inactive wr. */
WUI_TK_EXPORT void wui_tk_wayland_resize_destroy(wui_tk_wayland_resize *wr);

/* Returns true when wr is attached to a Wayland window with active resize pacing properties,
 * or false when wr is NULL or inactive. */
WUI_TK_EXPORT bool wui_tk_wayland_resize_is_active(const wui_tk_wayland_resize *wr);

/* Returns whole milliseconds to wait before the next resize frame, or 0 when ready or inactive. */
WUI_TK_EXPORT int32_t wui_tk_wayland_resize_wait_ms(const wui_tk_wayland_resize *wr);

/* Polls Wayland presentation timing properties, updates the pacer, and returns wait milliseconds. */
WUI_TK_EXPORT int32_t wui_tk_wayland_resize_update(wui_tk_wayland_resize *wr, bool size_pending);

/* Invalidates cached Wayland presentation timing samples and resets the resize pacer. */
WUI_TK_EXPORT void wui_tk_wayland_resize_invalidate_timing(wui_tk_wayland_resize *wr);

/* Requests Wayland presentation feedback for the current frame and returns a static diagnostic tag
 * ("resize-vrr-frame" or "resize-fixed-frame") when scheduled, or NULL otherwise. */
WUI_TK_EXPORT const char *wui_tk_wayland_resize_begin_frame(wui_tk_wayland_resize *wr, bool size_pending);

/* Records measured frame draw duration elapsed_ns in the Wayland resize pacer. */
WUI_TK_EXPORT void wui_tk_wayland_resize_end_frame(wui_tk_wayland_resize *wr, uint64_t elapsed_ns);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HOST_SDL3_H */
