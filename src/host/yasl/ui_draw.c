#include <stdlib.h>

#include "host/yasl/internal.h"
#include "wui_tk/chrome.h"
#include "wui_tk/font.h"
#include "wui_tk/host_yasl_inspector.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/scene.h"

#define WUI_TK_YASL_CURSOR_CACHE_SLOTS 8

/* Per-window cursor cache avoiding redundant yasl_surface_set_cursor() / WindowServer
 * Mach IPC calls on every frame when the effective cursor has not changed. */
struct cursor_cache_entry {
    wui_tk_yasl_window *window;
    struct yasl_surface *surface;
    uint64_t screen_gen;
    uint64_t root_a11y_id;
    uint32_t last_frame;
    wui_tk_cursor cursor;
    wui_tk_window_hit_area hit;
    bool pointer_hidden;
    bool valid;
};

static struct cursor_cache_entry g_cursor_cache[WUI_TK_YASL_CURSOR_CACHE_SLOTS];
static unsigned g_cursor_cache_next;

static wui_tk_window_hit_area frame_resize_hit(
    wui_tk_yasl_window *w,
    const struct wui_tk_yasl_ui *ui)
{
    if (!w->titlebar_area_count || !(w->chrome_state & YASL_STATE_CSD) ||
        (w->chrome_state & (YASL_STATE_FULLSCREEN | YASL_STATE_TILED | YASL_STATE_MAXIMIZED)) ||
        wui_tk_menu_is_open(ui->menu) ||
        wui_tk_surface_has_modal(&ui->screen) ||
        wui_tk_surface_captured(&ui->screen)) {
        return WUI_TK_HIT_NORMAL;
    }
    wui_tk_vec2i size = wui_tk_surface_viewport(&ui->screen);
    wui_tk_window_hit_test_input input = {
        .width = (float)size.x,
        .height = (float)size.y,
        .resize_border = 4.0f * (float)wui_tk_yasl_window_scale(w),
    };
    return wui_tk_chrome_compute_hit_area(&input, (float)w->pointer.pos.x, (float)w->pointer.pos.y);
}

static void maybe_update_cursor(wui_tk_yasl_window *w, struct yasl_surface *surface)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui || !surface) {
        return;
    }
    struct cursor_cache_entry *slot = NULL;
    for (int i = 0; i < WUI_TK_YASL_CURSOR_CACHE_SLOTS; i++) {
        if (g_cursor_cache[i].window == w) {
            slot = &g_cursor_cache[i];
            break;
        }
    }
    if (!wui_tk_yasl_window_pointer(w).inside) {
        if (slot) {
            slot->valid = false;
        }
        return;
    }
    wui_tk_cursor cursor = wui_tk_surface_cursor(&ui->screen);
    wui_tk_window_hit_area hit = frame_resize_hit(w, ui);
    uint64_t screen_gen = ui->screen.impl.generation;
    uint64_t root_id = wui_tk_widget_accessibility_id(&ui->root);
    if (slot && slot->valid &&
        slot->surface == surface &&
        slot->screen_gen == screen_gen &&
        slot->root_a11y_id == root_id &&
        w->frame >= slot->last_frame &&
        slot->pointer_hidden == ui->pointer_hidden &&
        slot->cursor == cursor &&
        slot->hit == hit) {
        slot->last_frame = w->frame;
        return;
    }
    wui_tk_yasl_ui_update_cursor(w);
    if (!slot) {
        for (int i = 0; i < WUI_TK_YASL_CURSOR_CACHE_SLOTS; i++) {
            if (!g_cursor_cache[i].valid) {
                slot = &g_cursor_cache[i];
                break;
            }
        }
        if (!slot) {
            slot = &g_cursor_cache[g_cursor_cache_next++ & (WUI_TK_YASL_CURSOR_CACHE_SLOTS - 1)];
        }
    }
    *slot = (struct cursor_cache_entry){
        .window = w,
        .surface = surface,
        .screen_gen = screen_gen,
        .root_a11y_id = root_id,
        .last_frame = w->frame,
        .cursor = cursor,
        .hit = hit,
        .pointer_hidden = ui->pointer_hidden,
        .valid = true,
    };
}

wui_tk_scene *wui_tk_yasl_ui_scene_scratch(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui) {
        return NULL;
    }
    if (!ui->scene_scratch) {
        ui->scene_scratch = calloc(1, sizeof(*ui->scene_scratch));
        if (!ui->scene_scratch) {
            return NULL;
        }
    }
    if (wui_tk_scene_reset(ui->scene_scratch, wui_tk_rect2f_make(0, 0, 0, 0)) != WUI_TK_OK) {
        return NULL;
    }
    return ui->scene_scratch;
}

static wui_tk_scene *build_ui(
    wui_tk_yasl_window *w,
    wui_tk_surface *ui,
    int surface_id)
{
    wui_tk_scene *scene = wui_tk_yasl_ui_scene_scratch(w);
    if (!scene || wui_tk_surface_build_scene(ui, scene) != WUI_TK_OK) {
        return NULL;
    }
    wui_tk_yasl_debug_end_scene(w, surface_id, scene);
    return wui_tk_scene_is_valid(scene) ? scene : NULL;
}

/* Attaches the font session of the host to the UI surfaces of w, which follow a session
 * that the host receives after mounting, and starts a frame of that session at the window
 * scale. A frame can start more than once before rendering, because no scene text holds
 * glyph atlas coordinates until a renderer draws it. */
static void begin_font_frame(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    wui_tk_font_session *fonts = wui_tk_yasl_host_fonts(wui_tk_yasl_window_host(w));
    wui_tk_surface_set_fonts(&ui->screen, fonts);
    for (int i = 0; i < ui->menu_popups; i++) {
        wui_tk_surface_set_fonts(&ui->menu_popup[i].ui, fonts);
    }
    wui_tk_font_begin_frame(fonts, (float)wui_tk_yasl_window_scale(w));
}

void wui_tk_yasl_ui_prepare_frame(wui_tk_yasl_window *w, uint64_t now_ms)
{
    begin_font_frame(w);
    struct wui_tk_yasl_ui *state = wui_tk_yasl_ui_ptr(w);
    wui_tk_surface *ui = &state->screen;
    (void)wui_tk_surface_take_frame_request(ui);
    state->in_tick = true;
    bool animating = wui_tk_surface_tick(ui, now_ms);
    /* Animation ticks request the next frame through wui_tk_yasl_window_redraw() below; clear
     * the surface flag so passive pointer motion before that frame does not trigger an extra
     * on-demand redraw and cancel the paced frame timer. */
    (void)wui_tk_surface_take_frame_request(ui);
    for (int i = 0; i < state->menu_popups; i++) {
        wui_tk_surface *p_ui = &state->menu_popup[i].ui;
        (void)wui_tk_surface_take_frame_request(p_ui);
        if (wui_tk_surface_tick(p_ui, now_ms)) {
            animating = true;
        }
        (void)wui_tk_surface_take_frame_request(p_ui);
    }
    state->in_tick = false;
    wui_tk_yasl_menu_reap(w);
    wui_tk_yasl_menu_sync(w);
    if (animating) {
        wui_tk_yasl_window_redraw(w);
    }
}

bool wui_tk_yasl_ui_build_frame(
    wui_tk_yasl_window *w,
    struct yasl_surface *surface,
    uint64_t now_ms,
    wui_tk_yasl_ui_frame *out)
{
    if (!w || !surface || !out) {
        return false;
    }
    *out = (wui_tk_yasl_ui_frame){0};
    bool is_main = (surface == wui_tk_yasl_window_surface(w));
    int surface_id = WUI_TK_YASL_DEBUG_MAIN;
    wui_tk_surface *ui = wui_tk_yasl_ui_surface_of(w, surface);
    if (!ui) {
        return false;
    }
    begin_font_frame(w);
    if (!is_main) {
        bool found = false;
        struct wui_tk_yasl_ui *state = wui_tk_yasl_ui_of(w);
        for (int i = 0; i < state->menu_popups; i++) {
            if (state->menu_popup[i].surface == surface) {
                surface_id = i + 1;
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
        (void)wui_tk_surface_take_frame_request(ui);
        state->in_tick = true;
        (void)wui_tk_surface_tick(ui, now_ms);
        state->in_tick = false;
        (void)wui_tk_surface_take_frame_request(ui);
    }
    out->font = wui_tk_yasl_ui_of(w)->ui_font;
    out->background = is_main ? wui_tk_yasl_ui_of(w)->background : 0;
    out->gpu_off = wui_tk_yasl_debug_wants_pixels(w, surface_id);
    if (wui_tk_yasl_window_suspended(w) && is_main) {
        out->suspended = true;
        out->repaint = true;
        return true;
    }
    wui_tk_scene *scene = build_ui(w, ui, surface_id);
    if (is_main) {
        maybe_update_cursor(w, surface);
        wui_tk_damage_track(&wui_tk_yasl_ui_of(w)->ui_damage, scene, &out->damage);
        wui_tk_yasl_accessibility_publish(w);
    }
    out->scene = scene;
    out->repaint = is_main && (wui_tk_yasl_window_take_repaint(w) || !scene);
    return true;
}

void wui_tk_yasl_ui_frame_done(
    wui_tk_yasl_window *w,
    wui_tk_yasl_frame *frame,
    uint64_t now_ms)
{
    if (!w || !frame) {
        return;
    }
    int surface_id = WUI_TK_YASL_DEBUG_MAIN;
    if (frame->surface != wui_tk_yasl_window_surface(w)) {
        struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
        for (int i = 0; i < ui->menu_popups; i++) {
            if (ui->menu_popup[i].surface == frame->surface) {
                surface_id = i + 1;
            }
        }
    }
    wui_tk_yasl_debug_presented(w, surface_id, frame);
    struct wui_tk_yasl_ui *state = wui_tk_yasl_ui_of(w);
    if (state && wui_tk_font_needs_frame(wui_tk_yasl_host_fonts(wui_tk_yasl_window_host(w)))) {
        /* The frame omitted glyphs because the glyph atlas was full, and the next font frame
         * empties the atlas. The next scene can match this one, so the next frame repaints
         * every pixel. */
        wui_tk_damage_tracker_reset(&state->ui_damage);
        wui_tk_yasl_window_repaint_all(w);
        wui_tk_yasl_window_redraw(w);
    }
    wui_tk_yasl_ui_arm(w, now_ms);
}
