/* Test-only hooks for YASL window host, native input, GPU surface, and popup routing. */

#ifndef WUI_TK_HOST_YASL_TESTING_H
#define WUI_TK_HOST_YASL_TESTING_H

#include "wui_tk/geom.h"
#include "wui_tk/grid.h"
#include "wui_tk/host_yasl.h"
#include "wui_tk/input.h"
#include "wui_tk/scene.h"
#include "wui_tk/types.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef WUI_TK_ENABLE_YASL

typedef struct wui_tk_yasl_gpu_frame {
    void *drawable;
    wui_tk_vec2i size;
    void *(*acquire)(void *ud);
    void *acquire_ud;
    bool transaction;
} wui_tk_yasl_gpu_frame;

typedef void (*wui_tk_yasl_gpu_draw_fn)(
    const wui_tk_yasl_gpu_frame *frame,
    void *ud);

typedef struct wui_tk_yasl_gpu_watch {
    wui_tk_yasl_present_watch *presents;
    wui_tk_yasl_observer_box *observer;
    bool sample;
} wui_tk_yasl_gpu_watch;

/* Window UI & geometry testing helpers */
WUI_TK_EXPORT wui_tk_menu *wui_tk_yasl_ui_menu(wui_tk_yasl_window *w);
WUI_TK_EXPORT wui_tk_menu_layer *wui_tk_yasl_ui_menu_layer(wui_tk_yasl_window *w);
WUI_TK_EXPORT int wui_tk_yasl_ui_menu_popups(const wui_tk_yasl_window *w);
WUI_TK_EXPORT wui_tk_scene *wui_tk_yasl_ui_scene_scratch(wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_ui_test_route(
    wui_tk_yasl_window *w,
    wui_tk_input_event *ev);
/* Routes a popup mouse event with a synthetic native origin in logical units. */
WUI_TK_EXPORT void wui_tk_yasl_ui_test_route_popup_pointer(
    wui_tk_yasl_window *w,
    wui_tk_input_event *ev,
    wui_tk_vec2i popup_offset);

/* Applies titlebar to w as a WINDOW event of the platform would. */
WUI_TK_EXPORT void wui_tk_yasl_window_test_set_titlebar(
    wui_tk_yasl_window *w,
    wui_tk_yasl_titlebar titlebar);

/* Applies the size, scale, and title bar in info to w as a WINDOW event would. */
WUI_TK_EXPORT void wui_tk_yasl_window_test_apply_geometry(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_geometry_info *info);

/* Window/host internal accessors exposed cleanly for unit & integration tests */
WUI_TK_EXPORT void wui_tk_yasl_window_destroy(wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_window_native_input(
    wui_tk_yasl_window *w,
    const struct yasl_event *in);
WUI_TK_EXPORT wui_tk_input_queue *wui_tk_yasl_window_input_queue(
    wui_tk_yasl_window *w);
WUI_TK_EXPORT wui_tk_keymap *wui_tk_yasl_window_keymap_mut(
    wui_tk_yasl_window *w);
WUI_TK_EXPORT int wui_tk_yasl_window_native_count(const wui_tk_yasl_window *w);
WUI_TK_EXPORT struct yasl_surface *wui_tk_yasl_window_native_surface_at(
    const wui_tk_yasl_window *w,
    int index);
WUI_TK_EXPORT void wui_tk_yasl_window_native_compose(
    wui_tk_yasl_window *w,
    int index,
    wui_tk_framebuffer target);
WUI_TK_EXPORT bool wui_tk_yasl_window_native_submitted(
    const wui_tk_yasl_window *w,
    int index);
WUI_TK_EXPORT bool wui_tk_yasl_window_native_repaint(
    const wui_tk_yasl_window *w,
    int index);
WUI_TK_EXPORT void wui_tk_yasl_window_native_set_repaint(
    wui_tk_yasl_window *w,
    int index,
    bool repaint);
WUI_TK_EXPORT wui_tk_yasl_present_watch *wui_tk_yasl_window_native_watch(
    const wui_tk_yasl_window *w,
    int index);
WUI_TK_EXPORT void wui_tk_yasl_window_native_history_release(
    wui_tk_yasl_window *w,
    int index);
WUI_TK_EXPORT void wui_tk_yasl_window_test_set_surface(
    wui_tk_yasl_window *w,
    struct yasl_surface *s);
WUI_TK_EXPORT bool wui_tk_yasl_window_test_open_fake_popup(wui_tk_yasl_window *w);
WUI_TK_EXPORT void wui_tk_yasl_window_test_close_fake_popup(wui_tk_yasl_window *w);
/* Starts a frame of the main surface of w and tags it for presentation feedback as a
 * successful CPU frame commit does, without committing a frame through YASL. Returns the YASL
 * token that a YASL_EVENT_PRESENTED event for the frame carries, or 0 when w is NULL, w has no
 * main surface, or the frame is not tracked. Call it on the UI thread. */
WUI_TK_EXPORT uint64_t wui_tk_yasl_window_test_mark_present(wui_tk_yasl_window *w);

/* Host registry and event injection helpers for headless tests */
WUI_TK_EXPORT int wui_tk_yasl_host_registry_count(void);
WUI_TK_EXPORT wui_tk_yasl_host *wui_tk_yasl_host_registry_at(int index);
WUI_TK_EXPORT wui_tk_yasl_host *wui_tk_yasl_host_registry_first(void);
WUI_TK_EXPORT void wui_tk_yasl_host_registry_remove(wui_tk_yasl_host *host);
WUI_TK_EXPORT void wui_tk_yasl_host_dispatch_event(
    wui_tk_yasl_host *host,
    const struct yasl_event *ev);
WUI_TK_EXPORT void wui_tk_yasl_host_test_set_destroying(
    wui_tk_yasl_host *host,
    bool destroying);
WUI_TK_EXPORT void wui_tk_yasl_host_test_cleanup(wui_tk_yasl_host *host);

/* Input translation helpers */
WUI_TK_EXPORT wui_tk_key_event wui_tk_yasl_ui_key_from_input(
    const wui_tk_input_key_event *ev);
WUI_TK_EXPORT wui_tk_pointer_event wui_tk_yasl_ui_pointer_from_input(
    const wui_tk_input_mouse_event *ev);
WUI_TK_EXPORT int wui_tk_yasl_input_modifiers_from_yasl(uint32_t mods);

/* Returns true for a letter key, judged from its unshifted and shifted labels. */
static inline bool wui_tk_yasl_input_key_is_letter(uint32_t codepoint, uint32_t shifted) {
    return (codepoint >= 'a' && codepoint <= 'z') ||
           (codepoint >= 0x80 && shifted >= 0x80 && codepoint != shifted);
}

/* Returns true when a key types its shifted symbol. */
static inline bool wui_tk_yasl_input_key_selects_shifted(bool letter, bool shift, bool caps) {
    return shift != (letter && caps);
}

/* GPU surface test helpers */
WUI_TK_EXPORT void *wui_tk_yasl_gpu_attach(struct yasl_surface *s, void *device);
WUI_TK_EXPORT void wui_tk_yasl_gpu_detach(void *layer, struct yasl_surface *s);
WUI_TK_EXPORT bool wui_tk_yasl_gpu_draw(
    void *layer,
    struct yasl_surface *s,
    wui_tk_yasl_gpu_watch watch,
    bool transaction,
    wui_tk_yasl_gpu_draw_fn draw,
    void *ud);

#endif /* WUI_TK_ENABLE_YASL */

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HOST_YASL_TESTING_H */
