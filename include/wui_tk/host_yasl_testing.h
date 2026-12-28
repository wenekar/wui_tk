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
    bool unpaced;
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
/* Returns the menu layer of the mounted UI of w, or NULL when w has no mounted
 * UI. */
WUI_TK_EXPORT wui_tk_menu_layer *wui_tk_yasl_ui_menu_layer(wui_tk_yasl_window *w);
/* Returns the number of menu popup surfaces of the mounted UI of w, or 0 when w
 * has no mounted UI. */
WUI_TK_EXPORT int wui_tk_yasl_ui_menu_popups(const wui_tk_yasl_window *w);
/* Allocates the scratch scene of the mounted UI of w when the mounted UI of w
 * has no scratch scene, resets the scratch scene to an empty rectangle, and
 * returns the scratch scene. Returns NULL when w has no mounted UI, allocation
 * fails, or the scene reset fails. */
WUI_TK_EXPORT wui_tk_scene *wui_tk_yasl_ui_scene_scratch(wui_tk_yasl_window *w);
/* Routes ev through the mounted UI of w. Does nothing when w has no mounted UI. */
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
/* Translates the native event in into input queue events of w and calls the
 * drag target of w for a drag event in in. Requires non-NULL w and in. */
WUI_TK_EXPORT void wui_tk_yasl_window_native_input(
    wui_tk_yasl_window *w,
    const struct yasl_event *in);
/* Returns a pointer to the input queue of w, or NULL when w is NULL. */
WUI_TK_EXPORT wui_tk_input_queue *wui_tk_yasl_window_input_queue(
    wui_tk_yasl_window *w);
/* Returns a mutable pointer to the keymap of w, or NULL when w is NULL. */
WUI_TK_EXPORT wui_tk_keymap *wui_tk_yasl_window_keymap_mut(
    wui_tk_yasl_window *w);
/* Returns the number of native surfaces of w, or 0 when w is NULL. */
WUI_TK_EXPORT int wui_tk_yasl_window_native_count(const wui_tk_yasl_window *w);
/* Returns the native surface at index in w. Returns NULL when w is NULL or
 * index is outside the native surfaces of w. */
WUI_TK_EXPORT struct yasl_surface *wui_tk_yasl_window_native_surface_at(
    const wui_tk_yasl_window *w,
    int index);
/* Composes the native surface at index in w into target. Does nothing when w is
 * NULL or index is outside the native surfaces of w. */
WUI_TK_EXPORT void wui_tk_yasl_window_native_compose(
    wui_tk_yasl_window *w,
    int index,
    wui_tk_framebuffer target);
/* Returns the submitted state of the native surface at index in w. Returns
 * false when w is NULL or index is outside the native surfaces of w. */
WUI_TK_EXPORT bool wui_tk_yasl_window_native_submitted(
    const wui_tk_yasl_window *w,
    int index);
/* Returns the repaint flag of the native surface at index in w. Returns false
 * when w is NULL or index is outside the native surfaces of w. */
WUI_TK_EXPORT bool wui_tk_yasl_window_native_repaint(
    const wui_tk_yasl_window *w,
    int index);
/* Sets the repaint flag of the native surface at index in w to repaint. Does
 * nothing when w is NULL or index is outside the native surfaces of w. */
WUI_TK_EXPORT void wui_tk_yasl_window_native_set_repaint(
    wui_tk_yasl_window *w,
    int index,
    bool repaint);
/* Returns the present watch of the native surface at index in w. Returns NULL
 * when w is NULL or index is outside the native surfaces of w. */
WUI_TK_EXPORT wui_tk_yasl_present_watch *wui_tk_yasl_window_native_watch(
    const wui_tk_yasl_window *w,
    int index);
/* Releases the framebuffer history of the native surface at index in w. Does
 * nothing when w is NULL or index is outside the native surfaces of w. */
WUI_TK_EXPORT void wui_tk_yasl_window_native_history_release(
    wui_tk_yasl_window *w,
    int index);
/* Sets s as the main surface of w and adds s to the native surfaces of w when s
 * is non-NULL, s is not already a native surface of w, and a native surface
 * slot is available in w. Does nothing when w is NULL. */
WUI_TK_EXPORT void wui_tk_yasl_window_test_set_surface(
    wui_tk_yasl_window *w,
    struct yasl_surface *s);
/* Allocates the menu popup array of the mounted UI of w, initializes the first
 * fake popup UI surface of w, and sets the popup count of the mounted UI of w
 * to 1. Returns false when w has no mounted UI, the popup array of the mounted
 * UI of w already exists, or allocation fails. */
WUI_TK_EXPORT bool wui_tk_yasl_window_test_open_fake_popup(wui_tk_yasl_window *w);
/* Sets the popup count of the mounted UI of w to zero, destroys the first fake
 * popup UI surface of w, and frees the popup array of the mounted UI of w. Does
 * nothing when w has no mounted UI or the mounted UI of w has no popup array. */
WUI_TK_EXPORT void wui_tk_yasl_window_test_close_fake_popup(wui_tk_yasl_window *w);
/* Starts a frame of the main surface of w and tags it for presentation feedback as a
 * successful CPU frame commit does, without committing a frame through YASL. Returns the YASL
 * token that a YASL_EVENT_PRESENTED event for the frame carries, or 0 when w is NULL, w has no
 * main surface, or the frame is not tracked. Call it on the UI thread. */
WUI_TK_EXPORT uint64_t wui_tk_yasl_window_test_mark_present(wui_tk_yasl_window *w);

/* Host registry and event injection helpers for headless tests */
WUI_TK_EXPORT int wui_tk_yasl_host_registry_count(void);
/* Returns the host stored at index in the host registry. Returns NULL when
 * index is negative or index is at or beyond the host registry count. */
WUI_TK_EXPORT wui_tk_yasl_host *wui_tk_yasl_host_registry_at(int index);
/* Returns the first host in the host registry. Returns NULL when the host
 * registry is empty. */
WUI_TK_EXPORT wui_tk_yasl_host *wui_tk_yasl_host_registry_first(void);
/* Removes the first entry that matches host from the host registry and shifts
 * the later entries down. Does nothing when host is not in the host registry. */
WUI_TK_EXPORT void wui_tk_yasl_host_registry_remove(wui_tk_yasl_host *host);
/* Dispatches the YASL event ev through host and schedules host when the
 * dispatch of ev can change what a window of host shows. Requires non-NULL host
 * and ev. */
WUI_TK_EXPORT void wui_tk_yasl_host_dispatch_event(
    wui_tk_yasl_host *host,
    const struct yasl_event *ev);
/* Sets the destroying flag of host to destroying. Does nothing when host is
 * NULL. */
WUI_TK_EXPORT void wui_tk_yasl_host_test_set_destroying(
    wui_tk_yasl_host *host,
    bool destroying);
/* Detaches the observer of host, removes host from the host registry, frees the
 * windows array and the keymap of host, and zeroes *host. Does nothing when
 * host is NULL. */
WUI_TK_EXPORT void wui_tk_yasl_host_test_cleanup(wui_tk_yasl_host *host);

/* Input translation helpers */
WUI_TK_EXPORT wui_tk_key_event wui_tk_yasl_ui_key_from_input(
    const wui_tk_input_key_event *ev);
/* Converts the input mouse event in ev to a pointer event, copying the
 * position, button, scroll, modifier, device, click, and pen fields of ev.
 * Returns a zero pointer event when ev is NULL. */
WUI_TK_EXPORT wui_tk_pointer_event wui_tk_yasl_ui_pointer_from_input(
    const wui_tk_input_mouse_event *ev);
/* Translates the YASL modifier bits in mods to WUI_TK modifier bits, preserving
 * the shift, alt, ctrl, and super bits, mapping the caps lock bit to
 * WUI_TK_INPUT_MOD_CAPS, and omitting all other modifier bits in mods. */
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
/* Releases the GPU attachment layer for the surface s. */
WUI_TK_EXPORT void wui_tk_yasl_gpu_detach(void *layer, struct yasl_surface *s);
/* Invokes draw once with a GPU frame for layer and s and with ud as the user
 * data of draw when the GPU backend accepts layer, s, and the size of s.
 * Returns false without invoking draw when the GPU backend rejects layer, s,
 * or the size of s. */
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
