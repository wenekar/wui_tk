#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "host/yasl/internal.h"
#include "wui_tk/cell_font.h"
#include "wui_tk/font.h"
#include "wui_tk/host_yasl_inspector.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/scene.h"

wui_tk_yasl_ui *wui_tk_yasl_ui_of(const wui_tk_yasl_window *w)
{
    return (w && w->ui.mounted) ? wui_tk_yasl_ui_ptr(w) : NULL;
}

static void update_ui_font(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    wui_tk_yasl_host *host = wui_tk_yasl_window_host(w);
    int font_size = ui->spec.ui_font_size > 0
        ? ui->spec.ui_font_size
        : (host && host->config ? host->config->font_size : 0);
    /* A size at or below the sentinel keeps the configured-size sentinel, so a
     * process default change reaches the next metrics query and frame. */
    ui->ui_font = (wui_tk_grid_font){
        .size_pt = font_size,
        .scale_120 = wui_tk_yasl_window_scale_120(w),
    };
}

float wui_tk_yasl_ui_display_scale(
    const wui_tk_yasl_window *w,
    wui_tk_vec2i *viewport_px)
{
    if (wui_tk_yasl_window_surface(w)) {
        if (viewport_px) {
            *viewport_px = wui_tk_yasl_window_size(w);
        }
        return (float)wui_tk_yasl_window_scale(w);
    }
    const wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (viewport_px) {
        *viewport_px = ui ? wui_tk_surface_viewport(&ui->screen) : (wui_tk_vec2i){0};
    }
    return ui ? wui_tk_surface_scale(&ui->screen).dpi_scale : 1.0f;
}

wui_tk_css_scale_ctx wui_tk_yasl_ui_scale(const wui_tk_yasl_window *w)
{
    const struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui) {
        return (wui_tk_css_scale_ctx){0};
    }
    wui_tk_yasl_host *host = wui_tk_yasl_window_host(w);
    wui_tk_font_session *fonts = wui_tk_yasl_host_fonts(host);
    wui_tk_grid_cell_metrics m = {0};
    bool ok = fonts != NULL && wui_tk_grid_get_cell_metrics(fonts, ui->ui_font, &m) == WUI_TK_OK;
    wui_tk_css_scale_ctx scale = wui_tk_css_scale_default();
    wui_tk_css_scale_set(&scale, (float)wui_tk_yasl_window_scale(w),
                         ok ? (float)m.cell_w : 0.0f, ok ? (float)m.cell_h : 0.0f);
    if (ok && m.pixel_size > 0) scale.font_size = (float)m.pixel_size;
    return scale;
}

bool wui_tk_yasl_ui_mount(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_ui_spec *spec)
{
    if (!w || !spec || wui_tk_yasl_ui_of(w) ||
        (spec->root && (spec->root->parent || wui_tk_widget_surface(spec->root)))) {
        return false;
    }
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    ui->mounted = true;
    ui->spec = *spec;
    update_ui_font(w);
    /* Mount initializes the cell-font backend on demand when a font session is
     * attached. Missing or failing fonts leave the window mounted with the
     * built-in fallback metrics. */
    wui_tk_font_session *fonts = wui_tk_yasl_host_fonts(wui_tk_yasl_window_host(w));
    wui_tk_grid_cell_metrics m = {0};
    if (fonts && wui_tk_grid_get_cell_metrics(fonts, ui->ui_font, &m) != WUI_TK_OK) {
        fprintf(stderr, "wui_tk_yasl_ui: cell font init failed; using fallback metrics\n");
    }
    if (!wui_tk_yasl_ui_root_init(w)) {
        ui->mounted = false;
        ui->spec = (wui_tk_yasl_ui_spec){0};
        return false;
    }
    struct yasl_surface *surface = wui_tk_yasl_window_surface(w);
    if (surface) {
        wui_tk_yasl_ui_relayout(w);
        wui_tk_yasl_accessibility_create(w);
        wui_tk_yasl_ui_state_changed(w);
        wui_tk_yasl_window_redraw(w);
    }
    return true;
}

const void *wui_tk_yasl_ui_kind(const wui_tk_yasl_window *w)
{
    const struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    return ui ? ui->spec.kind : NULL;
}

void wui_tk_yasl_ui_restyle(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui) {
        return;
    }
    update_ui_font(w);
    ui->styled_scale_120 = wui_tk_yasl_window_scale_120(w);
    wui_tk_css_scale_ctx scale = wui_tk_yasl_ui_scale(w);
    wui_tk_surface_set_scale(&ui->screen, scale);
    struct yasl_surface *surface = wui_tk_yasl_window_surface(w);
    if (surface) {
        wui_tk_surface_resize(&ui->screen, wui_tk_yasl_window_size(w));
    }
    wui_tk_surface_set_sheet(&ui->screen, ui->sheet);
    wui_tk_surface_set_overlay_sheet(&ui->screen, ui->theme_sheet);
    for (int i = 0; i < ui->menu_popups; i++) {
        wui_tk_surface_set_sheet(&ui->menu_popup[i].ui, ui->sheet);
        wui_tk_surface_set_overlay_sheet(&ui->menu_popup[i].ui, ui->theme_sheet);
        wui_tk_surface_set_scale(&ui->menu_popup[i].ui, scale);
    }
    wui_tk_yasl_menu_relayout(w);
    if (ui->spec.restyle) {
        ui->spec.restyle(w);
    }
    wui_tk_yasl_window_set_background(w, ui->background);
    wui_tk_yasl_window_repaint_all(w);
}

void wui_tk_yasl_ui_set_style(
    wui_tk_yasl_window *w,
    const wui_tk_css_sheet *sheet,
    const wui_tk_css_sheet *theme_sheet,
    uint32_t background)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui) {
        return;
    }
    ui->sheet = sheet;
    ui->theme_sheet = theme_sheet;
    ui->background = background;
    wui_tk_yasl_ui_restyle(w);
    wui_tk_yasl_window_redraw(w);
}

static void ui_resize(wui_tk_yasl_window *w, wui_tk_vec2i size)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    wui_tk_yasl_window_repaint_all(w);
    wui_tk_surface_set_scale(&ui->screen, wui_tk_yasl_ui_scale(w));
    wui_tk_surface_resize(&ui->screen, size);
    if (ui->spec.resize) {
        ui->spec.resize(w, size);
    }
    wui_tk_yasl_window_redraw(w);
}

void wui_tk_yasl_ui_relayout(wui_tk_yasl_window *w)
{
    if (!wui_tk_yasl_ui_of(w)) {
        return;
    }
    wui_tk_yasl_ui_restyle(w);
    struct yasl_surface *surface = wui_tk_yasl_window_surface(w);
    if (surface) {
        ui_resize(w, wui_tk_yasl_window_size(w));
    }
}

void wui_tk_yasl_ui_configure(
    wui_tk_yasl_window *w,
    wui_tk_yasl_geometry g,
    bool retitled)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    /* Compare with the scale of the fonts, not of the UI surface: a layout
     * since the scale changed can have set the surface scale already. */
    uint32_t old = ui->styled_scale_120;
    bool rescaled = g.scale_120 != old;
    if (!rescaled && !retitled &&
        wui_tk_vec2i_eq(g.size, wui_tk_surface_viewport(&ui->screen))) {
        return;
    }
    /* A new title bar changes the layout even when the viewport stays. */
    if (retitled && ui->spec.root) {
        wui_tk_widget_invalidate_flags(ui->spec.root, WUI_TK_WIDGET_INVALIDATE_MEASURE);
    }
    if (rescaled) {
        if (old > 0) {
            double ratio = (double)g.scale_120 / (double)old;
            double mx = (double)ui->menu_at.x * ratio;
            double my = (double)ui->menu_at.y * ratio;
            ui->menu_at = (wui_tk_vec2i){
                .x = !isfinite(mx) ? 0
                    : (mx <= (double)INT32_MIN ? INT32_MIN
                    : (mx >= (double)INT32_MAX ? INT32_MAX : (int32_t)llround(mx))),
                .y = !isfinite(my) ? 0
                    : (my <= (double)INT32_MIN ? INT32_MIN
                    : (my >= (double)INT32_MAX ? INT32_MAX : (int32_t)llround(my))),
            };
        }
        wui_tk_yasl_ui_restyle(w);
    }
    ui_resize(w, g.size);
}

void wui_tk_yasl_ui_state_changed(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    bool suspended = wui_tk_yasl_window_suspended(w);
    if (suspended == ui->suspended) {
        return;
    }
    ui->suspended = suspended;
    if (ui->spec.suspended) {
        ui->spec.suspended(w, suspended);
    }
}

void wui_tk_yasl_ui_closing(wui_tk_yasl_window *w)
{
    wui_tk_yasl_menu_close(w);
    wui_tk_yasl_accessibility_stop(w);
}

void wui_tk_yasl_ui_destroy(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    wui_tk_yasl_accessibility_destroy(w);
    wui_tk_yasl_debug_destroy(w);
    wui_tk_yasl_menu_destroy(w);
    wui_tk_yasl_ui_root_destroy(w);
    if (ui->spec.destroy) {
        ui->spec.destroy(w);
    }
    wui_tk_yasl_ui_scene_cache_drop(ui);
    wui_tk_scene_destroy(ui->scene_scratch);
    free(ui->scene_scratch);
    wui_tk_damage_tracker_destroy(&ui->ui_damage);
}

wui_tk_surface *wui_tk_yasl_ui_surface(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    return ui ? &ui->screen : NULL;
}

wui_tk_widget *wui_tk_yasl_ui_root(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    return ui ? &ui->root : NULL;
}

void *wui_tk_yasl_ui_content(const wui_tk_yasl_window *w)
{
    const struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    return ui ? ui->spec.content : NULL;
}

wui_tk_menu *wui_tk_yasl_ui_menu(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    return ui ? ui->menu : NULL;
}

wui_tk_menu_layer *wui_tk_yasl_ui_menu_layer(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    return ui ? ui->menu_layer : NULL;
}

int wui_tk_yasl_ui_menu_popups(const wui_tk_yasl_window *w)
{
    const struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    return ui ? ui->menu_popups : 0;
}

void wui_tk_yasl_ui_test_route(
    wui_tk_yasl_window *w,
    wui_tk_input_event *ev)
{
    if (wui_tk_yasl_ui_of(w)) {
        wui_tk_yasl_ui_route(w, ev);
    }
}
