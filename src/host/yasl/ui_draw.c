#include <stdlib.h>

#include "host/yasl/internal.h"
#include "wui_tk/host_yasl_inspector.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/scene.h"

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

void wui_tk_yasl_ui_prepare_frame(wui_tk_yasl_window *w, uint64_t now_ms)
{
    wui_tk_surface *ui = &wui_tk_yasl_ui_ptr(w)->screen;
    (void)wui_tk_surface_take_frame_request(ui);
    bool animating = wui_tk_surface_tick(&wui_tk_yasl_ui_ptr(w)->screen, now_ms);
    for (int i = 0; i < wui_tk_yasl_ui_ptr(w)->menu_popups; i++) {
        wui_tk_surface *p_ui = &wui_tk_yasl_ui_ptr(w)->menu_popup[i].ui;
        (void)wui_tk_surface_take_frame_request(p_ui);
        if (wui_tk_surface_tick(p_ui, now_ms)) {
            animating = true;
        }
    }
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
        (void)wui_tk_surface_tick(ui, now_ms);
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
        wui_tk_yasl_ui_update_cursor(w);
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
    wui_tk_yasl_ui_arm(w, now_ms);
}
