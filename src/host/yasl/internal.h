#ifndef WUI_TK_HOST_YASL_INTERNAL_H
#define WUI_TK_HOST_YASL_INTERNAL_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include <yasl/yasl.h>
#include "host/yasl/present.h"
#include "wui_tk/damage.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/host_spi.h"
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_inspector.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/input.h"
#include "wui_tk/scene.h"
#include "wui_tk/session_spi.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#define WUI_TK_YASL_SCALE_UNIT 120

/* Converts a platform scale factor into the 120ths of a UI scale. */
static inline uint32_t wui_tk_yasl_scale_120_of(double scale)
{
    if (!isfinite(scale) || scale <= 0.0) {
        return WUI_TK_YASL_SCALE_UNIT;
    }
    double scaled = scale * WUI_TK_YASL_SCALE_UNIT + 0.5;
    if (scaled < 1.0) {
        return 1u;
    }
    if (scaled >= (double)UINT32_MAX) {
        return UINT32_MAX;
    }
    return (uint32_t)scaled;
}

#define WUI_TK_YASL_NATIVE_MAX 16

struct wui_tk_yasl_native {
    struct yasl_surface *surface;
    wui_tk_framebuffer_history history;
    uint64_t generation;
    /* The GPU surface of this native surface, or NULL when it draws on the
     * CPU. */
    void *gpu_layer;
    uint32_t *pixels;
    /* The allocated words of `pixels`. A resize reuses them while they fit. */
    size_t pixels_cap;
    /* The presentations of this surface, as the display reports them. It is
     * NULL for a popup surface without a GPU layer, which reports no
     * feedback. */
    wui_tk_yasl_present_watch *watch;
    /* A draw of this surface is due in the next host pass. Each native surface
     * has its own intent, so a popup refresh draws only that popup. */
    bool needs_draw;
    /* The frame of the last draw went to a drawable. */
    bool frame_drawable;
    /* The GPU or the surface submitted the frame. A drawable frame that did not
     * submit is asked for again. */
    bool frame_submitted;
    bool cpu_direct;
    bool cpu_committed;
    /* The display did not take the last frame. The next frame of this
     * surface paints every pixel. */
    bool repaint;
    bool failing;
    /* The GPU layer was detached when the display, the surface, or the GPU was
     * lost, and waits for a new one. Never fall back to CPU draws on this
     * native surface. */
    bool gpu_detached;
};

struct wui_tk_yasl_fifo {
    wui_tk_input_event *ev;
    size_t head;
    size_t len;
    size_t cap;
};

struct wui_tk_yasl_accessibility;
struct wui_tk_yasl_debug;

struct wui_tk_yasl_menu_popup {
    struct yasl_surface *surface;
    wui_tk_surface ui;
    wui_tk_widget root;
    wui_tk_rect2i anchor;
    /* Set when the popup closed while its surface was busy or while a
     * child popup was still open. wui_tk_yasl_menu_reap destroys it later. */
    bool closing;
};

/* Inputs that must still match to reuse the main surface's scene. */
struct wui_tk_yasl_scene_key {
    wui_tk_widget *root;
    struct wui_tk_surface_tooltip *tooltip;
    uint64_t generation;
    uint64_t font_epoch;
    size_t overlay_count;
    wui_tk_vec2i viewport;
    wui_tk_grid_font ui_font;
    uint32_t scale_120;
    uint32_t background;
};

struct wui_tk_yasl_ui {
    wui_tk_yasl_ui_spec spec;
    const wui_tk_css_sheet *sheet;
    const wui_tk_css_sheet *theme_sheet;
    /* Font descriptor for the UI's layout metrics and scene text. A size_pt at
     * or below 0 keeps the configured-size sentinel, so a process default
     * change reaches the next metrics query without a restyle. */
    wui_tk_grid_font ui_font;
    /* The scale that ui_font and the UI style were built for. */
    uint32_t styled_scale_120;
    struct wui_tk_yasl_debug *debug;
    struct wui_tk_yasl_accessibility *accessibility;
    wui_tk_scene *scene_scratch;
    struct wui_tk_yasl_scene_key scene_key;

    wui_tk_widget root;
    wui_tk_surface screen;

    wui_tk_menu *menu;
    wui_tk_menu_layer *menu_layer;
    struct wui_tk_yasl_menu_popup *menu_popup;
    wui_tk_damage_tracker ui_damage;

    wui_tk_vec2i menu_at;
    uint32_t background;
    int menu_popups;
    int menu_inline_from;
    uint32_t menu_shown;

    /* Last cursor the native surface accepted, shared by input and frame updates. */
    struct yasl_surface *cursor_surface;
    enum yasl_cursor cursor;
    bool mounted;
    bool scene_valid;
    bool pointer_hidden;
    bool replace_key_text;
    /* The keymap took the last key press or repeat, so its text is
     * dropped. */
    bool key_to_keymap;
    bool suspended;
    /* True while wui_tk_surface_tick() runs as part of preparing the current
     * frame, so widget invalidations for this frame do not schedule a redundant
     * follow-up redraw. */
    bool in_tick;
};

struct wui_tk_yasl_window {
    wui_tk_yasl_host *host;
    char *title;
    const wui_tk_yasl_drag_target *drag_target;
    void *drag_ud;
    struct yasl_surface *surface;
    wui_tk_yasl_frame_composer compose;
    void *compose_ud;
    wui_tk_yasl_window *next_closing;
    char *ime_preedit;
    uint64_t wake_ms;

    struct wui_tk_yasl_native natives[WUI_TK_YASL_NATIVE_MAX];
    wui_tk_input_keyboard_state keyboard;
    /* The key bindings of this window. Each window holds its own copy of the
     * host keymap, so a change to one window never changes another. */
    wui_tk_keymap keymap;
    wui_tk_input_queue input;
    wui_tk_input_shortcut_state sc_state;
    struct yasl_event native_key;
    struct wui_tk_yasl_fifo inject;
    struct wui_tk_yasl_ui ui;
    wui_tk_yasl_frame_stats stats;

    /* Presentation feedback and pacing of the main surface. A renderer can report
     * on its feedback thread, so the report callbacks read only pacer,
     * main_watch, and x11, which live as long as the window. */
    wui_tk_yasl_present_ring present;
    /* The hook of the renderer, whose reports mark X11 times as fixed-rate
     * estimates, and the hook of the YASL ring, whose reports YASL already
     * classifies. */
    wui_tk_gpu_present_hook hook;
    wui_tk_gpu_present_hook cpu_hook;
    wui_tk_host_pacer pacer;
    wui_tk_host_frame_plan plan;
    wui_tk_host_frame_plan active_plan;
    uint64_t frame_start_ns;
    wui_tk_session_track timing;
    /* The one-shot timer that starts a planned frame, or 0. It exists only
     * while a frame waits for its start. */
    uint64_t frame_timer;
    wui_tk_yasl_present_watch *main_watch;
    uint32_t present_caps;
    bool x11;
    /* plan belongs to the next frame of the main surface. */
    bool plan_fresh;
    /* Input other than pointer motion and scrolling, or a state change, arrived
     * since the last frame of the main surface, so the next frame starts at
     * once. */
    bool input_since_frame;
    /* The pointer moved or scrolled since the last frame of the main surface.
     * A mouse can report this many times per refresh, and the display shows
     * only one of those frames, so a GPU surface paces them like an animation.
     * A CPU surface already waits for a REFRESH and then draws at once. */
    bool motion_since_frame;

    wui_tk_yasl_pointer pointer;
    uint32_t bg;
    wui_tk_yasl_titlebar titlebar;
    unsigned chrome_state;
    wui_tk_yasl_titlebar_style titlebar_style;
    /* The yasl refresh callback is drawing: its frame shows together with the
     * change of the native surface that asked for it. */
    bool refreshing;
    wui_tk_rect2i *titlebar_areas;
    int titlebar_area_count;

    int native_count;
    /* The button that owns the mouse drag. It counts only while yasl
     * reports that button held. */
    wui_tk_pointer_button held_button;
    uint32_t double_click_ms;
    uint32_t frame;
    int ime_begin;
    int ime_end;
    /* The revision of the text that the input method edits. */
    uint64_t ime_revision;
    uint32_t scale_120;
    int modifiers;

    /* The GPU device handles of the last attach, and the callbacks of the
     * owner that replace them. */
    wui_tk_gpu_native_handles gpu_device;
    bool has_gpu_device;
    void *(*acquire_device)(void *ud);
    void (*release_device)(void *ud);
    void *device_ud;
    /* What the renderer lost since the last successful attach. */
    wui_tk_gpu_loss gpu_loss;
    /* Attach attempts since the GPU last took a frame of the main surface. */
    unsigned gpu_attempts;
    /* The one-shot timer that attaches the GPU again, or 0. */
    uint64_t gpu_timer;
    /* The one-shot timer that redraws a frame which the display scales, or 0. */
    uint64_t settle_timer;
    bool display_lost;
    bool key_text_pending;
    /* The pen tip touches the surface. Pen events carry no button mask. */
    bool pen_contact;
    bool closed;
    bool suspended;
    bool repaint;
    bool focused;
    /* The configuration permits unpaced presentation: draw at once. */
    bool unpaced;
    bool has_bg;
    bool cursor_overlay_active;
};

bool wui_tk_yasl_host_add(wui_tk_yasl_host *host, wui_tk_yasl_window *w);
void wui_tk_yasl_host_remove(wui_tk_yasl_host *host, wui_tk_yasl_window *w);
void wui_tk_yasl_host_observe_focus(wui_tk_yasl_host *host, bool focused);
void wui_tk_yasl_host_observe_fullscreen(wui_tk_yasl_host *host, bool fullscreen);
void wui_tk_yasl_host_observe_key_input(wui_tk_yasl_host *host);
bool wui_tk_yasl_inject_pop(wui_tk_yasl_window *w, wui_tk_input_event *ev);
void wui_tk_yasl_host_report_empty(wui_tk_yasl_host *host, wui_tk_yasl_window *last);
/* Runs the service step of the owner. See wui_tk_yasl_host_hooks.service. */
void wui_tk_yasl_host_run_service(wui_tk_yasl_host *host, uint64_t now_ms, bool modal);
/* Configures the window's pacer for the active YASL backend: X11 resets with
 * WUI_TK_HOST_PACER_FIXED_RATE_ONLY, while other backends use default flags. */
void wui_tk_yasl_window_configure_pacer(
    wui_tk_yasl_window *w,
    bool x11,
    uint64_t refresh_hint_ns);
/* Deletes the frame timer of w and discards its pending plan, if any. */
void wui_tk_yasl_window_plan_discard(wui_tk_yasl_window *w);
void wui_tk_yasl_window_frame_timer_stop(wui_tk_yasl_window *w);
/* Deletes every timer of w, discards any pending plan, and reports every
 * tracked frame of w that has no report yet as untracked. */
void wui_tk_yasl_window_present_stop(wui_tk_yasl_window *w);
bool wui_tk_yasl_surface_offline(const struct yasl_surface *s);
bool wui_tk_yasl_window_native_gpu_detached(
    const wui_tk_yasl_window *w,
    const struct yasl_surface *s);
/* Tears down renderer targets and GPU surfaces of w while YASL still keeps the
 * lost display open, before reconnect disconnects the display. */
void wui_tk_yasl_window_display_lost(wui_tk_yasl_window *w);
void wui_tk_yasl_window_display_restored(wui_tk_yasl_window *w);
/* Plans the frame that a REFRESH of the main surface of w answers, unless a draw
 * of the main surface is already due. Returns true when the frame timer of w
 * starts the draw later. */
bool wui_tk_yasl_window_defer_refresh(wui_tk_yasl_window *w);

/* The live hosts in start order. The debugger reads this registry. A host
 * enters on init and leaves on destroy, so the array holds no stale pointer. */
#define WUI_TK_YASL_HOST_REGISTRY_MAX 8
extern wui_tk_yasl_host *wui_tk_yasl_host_registry[];
extern int wui_tk_yasl_host_registry_num;
void wui_tk_yasl_host_registry_add(wui_tk_yasl_host *host);

static inline struct wui_tk_yasl_ui *wui_tk_yasl_ui_ptr(const wui_tk_yasl_window *w)
{
    return (struct wui_tk_yasl_ui *)&w->ui;
}

static inline bool wui_tk_yasl_window_mounted(const wui_tk_yasl_window *w)
{
    return w->ui.mounted;
}

enum wui_tk_yasl_input_result {
    WUI_TK_YASL_INPUT_UNHANDLED = 0,
    WUI_TK_YASL_INPUT_HANDLED,
    WUI_TK_YASL_INPUT_REPLACE_TEXT
};

void wui_tk_yasl_window_native_compose_ptr(
    wui_tk_yasl_window *w,
    struct wui_tk_yasl_native *n,
    wui_tk_framebuffer target);

void wui_tk_yasl_ui_route(wui_tk_yasl_window *w, wui_tk_input_event *ev);
void wui_tk_yasl_ui_configure(
    wui_tk_yasl_window *w,
    wui_tk_yasl_geometry g,
    bool retitled);
void wui_tk_yasl_ui_state_changed(wui_tk_yasl_window *w);
void wui_tk_yasl_apply_geometry(
    wui_tk_yasl_window *w,
    const struct yasl_surface_info *info);
wui_tk_yasl_titlebar wui_tk_yasl_titlebar_of(const struct yasl_surface_info *info);
void wui_tk_yasl_ui_closing(wui_tk_yasl_window *w);
void wui_tk_yasl_ui_destroy(wui_tk_yasl_window *w);
void wui_tk_yasl_menu_relayout(wui_tk_yasl_window *w);
void wui_tk_yasl_menu_reap(wui_tk_yasl_window *w);
wui_tk_surface *wui_tk_yasl_ui_surface_of(
    wui_tk_yasl_window *w,
    const struct yasl_surface *s);
wui_tk_surface *wui_tk_yasl_ui_surface_at(wui_tk_yasl_window *w, int popup);
bool wui_tk_yasl_ui_root_init(wui_tk_yasl_window *w);
void wui_tk_yasl_ui_arm(wui_tk_yasl_window *w, uint64_t now_ms);
void wui_tk_yasl_ui_root_destroy(wui_tk_yasl_window *w);
void wui_tk_yasl_accessibility_create(wui_tk_yasl_window *w);
void wui_tk_yasl_accessibility_stop(wui_tk_yasl_window *w);
void wui_tk_yasl_accessibility_destroy(wui_tk_yasl_window *w);
void wui_tk_yasl_accessibility_publish(wui_tk_yasl_window *w);
void wui_tk_yasl_accessibility_menu_popup_open(wui_tk_yasl_window *w, int depth);
void wui_tk_yasl_accessibility_menu_popup_close(wui_tk_yasl_window *w, int depth);
extern const wui_tk_surface_host wui_tk_yasl_surface_host;
void wui_tk_yasl_menu_destroy(wui_tk_yasl_window *w);

#endif /* WUI_TK_HOST_YASL_INTERNAL_H */
