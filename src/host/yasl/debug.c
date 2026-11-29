#define _GNU_SOURCE
#include <stdlib.h>

#include "host/yasl/debug_internal.h"

struct wui_tk_yasl_debug *wui_tk_yasl_dbg_state(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui) {
        return NULL;
    }
    if (!ui->debug) {
        ui->debug = calloc(1, sizeof(*ui->debug));
    }
    return ui->debug;
}

bool wui_tk_yasl_dbg_surface_exists(const wui_tk_yasl_window *w, int surface)
{
    if (surface == WUI_TK_YASL_DEBUG_MAIN) {
        return true;
    }
    const struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    int level = surface - 1;
    return ui && level >= 0 && level < ui->menu_popups;
}

wui_tk_debug_view wui_tk_yasl_dbg_view(wui_tk_yasl_window *w, int surface)
{
    wui_tk_debug_view view = { .name = "window" };
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui) {
        return view;
    }
    if (surface == WUI_TK_YASL_DEBUG_MAIN) {
        view.root = &ui->root;
        view.surface = &ui->screen;
    } else if (wui_tk_yasl_dbg_surface_exists(w, surface)) {
        wui_tk_surface *popup = &ui->menu_popup[surface - 1].ui;
        view.name = "popup";
        view.root = wui_tk_surface_root(popup);
        view.surface = popup;
    }
    if (ui->debug && surface >= 0 && surface < WUI_TK_YASL_DBG_SURFACES &&
        ui->debug->captured[surface]) {
        view.scene = &ui->debug->scene[surface];
    }
    return view;
}

void wui_tk_yasl_dbg_redraw(wui_tk_yasl_window *w, int surface)
{
    (void)surface;
    wui_tk_yasl_window_redraw(w);
}

bool wui_tk_yasl_dbg_inject(wui_tk_yasl_window *w, const wui_tk_input_event *ev)
{
    return wui_tk_yasl_window_inject_input(w, ev);
}

bool wui_tk_yasl_dbg_inject_scratch(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_debug *dbg = wui_tk_yasl_dbg_state(w);
    if (!dbg) {
        return false;
    }
    bool ok = true;
    wui_tk_input_event ev;
    while (wui_tk_input_queue_take(&dbg->scratch, &ev)) {
        if (!wui_tk_yasl_window_inject_input(w, &ev)) {
            ok = false;
        }
    }
    return ok;
}

static bool capturing(const wui_tk_yasl_window *w)
{
    const struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    return (w->host && w->host->debug_capture) ||
           (ui && ui->debug && ui->debug->overlay.flags);
}

void wui_tk_yasl_debug_end_scene(
    wui_tk_yasl_window *w,
    int surface,
    wui_tk_scene *scene)
{
    if (surface < 0 || surface >= WUI_TK_YASL_DBG_SURFACES || !capturing(w)) {
        return;
    }
    struct wui_tk_yasl_debug *dbg = wui_tk_yasl_dbg_state(w);
    if (!dbg) {
        return;
    }
    dbg->captured[surface] =
        (wui_tk_scene_copy(&dbg->scene[surface], scene) == WUI_TK_OK);
    if (!dbg->overlay.flags) {
        return;
    }
    wui_tk_debug_overlay overlay = dbg->overlay;
    if (surface == WUI_TK_YASL_DEBUG_MAIN) {
        wui_tk_yasl_pointer pointer = wui_tk_yasl_window_pointer(w);
        overlay.pointer = pointer.pos;
        overlay.has_pointer = pointer.inside;
    }
    wui_tk_debug_view view = wui_tk_yasl_dbg_view(w, surface);
    wui_tk_debug_overlay_append(scene, &view, &overlay);
}

void wui_tk_yasl_debug_toggle_overlay(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_debug *dbg = wui_tk_yasl_dbg_state(w);
    if (!dbg) {
        return;
    }
    dbg->overlay.flags = dbg->overlay.flags ? 0 : WUI_TK_DEBUG_OVERLAY_DEFAULT;
    for (int s = 0; s < WUI_TK_YASL_DBG_SURFACES; s++) {
        if (wui_tk_yasl_dbg_surface_exists(w, s)) {
            wui_tk_yasl_dbg_redraw(w, s);
        }
    }
}

void wui_tk_yasl_debug_free(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    struct wui_tk_yasl_debug *dbg = ui ? ui->debug : NULL;
    if (!dbg) {
        return;
    }
    for (int i = 0; i < WUI_TK_YASL_DBG_SURFACES; i++) {
        wui_tk_scene_destroy(&dbg->scene[i]);
    }
    free(dbg);
    ui->debug = NULL;
}
