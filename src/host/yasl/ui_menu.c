#define _GNU_SOURCE
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>

#include "host/yasl/internal.h"
#include "wui_tk/host_yasl_inspector.h"

static bool popup_root_event(wui_tk_widget *widget, const wui_tk_ui_event *event)
{
    wui_tk_yasl_window *w = widget->userdata;
    if (event->kind == WUI_TK_EVENT_POINTER &&
        event->data.pointer.kind == WUI_TK_POINTER_PRESS) {
        wui_tk_menu_close(wui_tk_yasl_ui_ptr(w)->menu);
    }
    return event->kind == WUI_TK_EVENT_POINTER;
}

static bool popup_root_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out)
{
    (void)widget;
    out->role = WUI_TK_ACCESSIBILITY_ROLE_MENU;
    out->name = "Menu";
    return true;
}

static const wui_tk_widget_ops POPUP_ROOT_OPS = {
    .name = "menu-popup-root",
    .event_px = popup_root_event,
    .accessibility = popup_root_accessibility,
    .child_limit = 1,
};

static bool popup_open(const struct wui_tk_yasl_menu_popup *p)
{
    return p->surface != NULL;
}

/* Frees the popup array when it holds no open, closing, or busy popup. */
static void menu_popup_maybe_free(struct wui_tk_yasl_ui *ui)
{
    if (!ui->menu_popup || ui->menu_popups > 0) {
        return;
    }
    for (int d = 0; d < WUI_TK_MENU_MAX_LEVELS; d++) {
        if (popup_open(&ui->menu_popup[d]) ||
            ui->menu_popup[d].closing ||
            wui_tk_surface_busy(&ui->menu_popup[d].ui)) {
            return;
        }
    }
    free(ui->menu_popup);
    ui->menu_popup = NULL;
}

/* True when a popup deeper than depth still holds its surface. Each such
 * popup descends from depth. yasl destroys descendants with their parent. */
static bool descendant_open(const struct wui_tk_yasl_ui *ui, int depth)
{
    for (int d = depth + 1; d < WUI_TK_MENU_MAX_LEVELS; d++) {
        if (popup_open(&ui->menu_popup[d])) {
            return true;
        }
    }
    return false;
}

static void close_popup_now(wui_tk_yasl_window *w, int depth);

/* Closes the popup that `surface` belongs to, after its dispatch ends.
 *
 * The popup only gets the closing mark here. wui_tk_yasl_menu_reap destroys it
 * after the caller of wui_tk_surface_dispatch returns, because that caller still
 * reads the surface it dispatched to. */
static void close_popup_post(wui_tk_surface *surface, void *userdata)
{
    wui_tk_yasl_window *w = userdata;
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    if (!ui->menu_popup) {
        return;
    }
    for (int d = 0; d < WUI_TK_MENU_MAX_LEVELS; d++) {
        if (&ui->menu_popup[d].ui == surface) {
            if (popup_open(&ui->menu_popup[d])) {
                ui->menu_popup[d].closing = true;
            }
            return;
        }
    }
}

/* Closes the popup at depth. A popup that closes from its own dispatch is
 * marked and destroyed by wui_tk_yasl_menu_reap. A popup with an open descendant
 * waits for it in the same way. */
static void close_popup(wui_tk_yasl_window *w, int depth)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    if (!ui->menu_popup) {
        return;
    }
    struct wui_tk_yasl_menu_popup *p = &ui->menu_popup[depth];
    if (!popup_open(p)) {
        return;
    }
    if (wui_tk_surface_busy(&p->ui)) {
        /* The dispatch still reads this surface, and the caller of the
         * dispatch still reads it after the busy section. A queued close
         * marks the popup; a full queue marks it here. */
        if (!wui_tk_surface_post(&p->ui, close_popup_post, w)) {
            p->closing = true;
        }
        return;
    }
    if (descendant_open(ui, depth)) {
        /* A parent waits for its children, because destroying it would free
         * them. The deepest popup then closes first, in wui_tk_yasl_menu_reap. */
        p->closing = true;
        return;
    }
    close_popup_now(w, depth);
}

static void close_popup_now(wui_tk_yasl_window *w, int depth)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    struct wui_tk_yasl_menu_popup *p = &ui->menu_popup[depth];
    wui_tk_yasl_accessibility_menu_popup_close(w, depth);
    wui_tk_surface_destroy(&p->ui);
    while (p->root.first_child) {
        wui_tk_widget_remove_child(&p->root, p->root.first_child);
    }
    wui_tk_widget_destroy(&p->root);
    wui_tk_yasl_window_native_remove(w, p->surface);
    yasl_surface_destroy(p->surface);
    *p = (struct wui_tk_yasl_menu_popup){0};
    menu_popup_maybe_free(ui);
}

static void close_popups_from(wui_tk_yasl_window *w, int depth)
{
    while (wui_tk_yasl_ui_ptr(w)->menu_popups > depth) {
        close_popup(w, --wui_tk_yasl_ui_ptr(w)->menu_popups);
    }
}

/* Destroys the popups that closed while they waited. Call it when no popup
 * is busy. The deepest popup goes first, so a child closes before its parent.
 * The lowest level goes last. Its close can free the popup array, so the
 * loop must not read the array after that. */
void wui_tk_yasl_menu_reap(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    if (!ui->menu_popup) {
        return;
    }
    bool reaped = false;
    for (int d = WUI_TK_MENU_MAX_LEVELS - 1; d >= 0 && ui->menu_popup; d--) {
        if (ui->menu_popup[d].closing && !wui_tk_surface_busy(&ui->menu_popup[d].ui)) {
            ui->menu_popup[d].closing = false;
            close_popup(w, d);
            reaped = true;
        }
    }
    if (reaped) {
        wui_tk_yasl_menu_sync(w);
        wui_tk_yasl_window_redraw(w);
    }
}

static wui_tk_vec2i measure_popup(wui_tk_yasl_window *w, int depth)
{
    struct wui_tk_yasl_menu_popup *p = &wui_tk_yasl_ui_ptr(w)->menu_popup[depth];
    wui_tk_widget *level = wui_tk_menu_level_widget(wui_tk_yasl_ui_ptr(w)->menu, depth);
    wui_tk_surface_resize(&p->ui, wui_tk_yasl_window_size(w));
    wui_tk_insets2i shadow = wui_tk_menu_level_shadow(wui_tk_yasl_ui_ptr(w)->menu, depth);
    wui_tk_vec2i size = wui_tk_vec2i_add(
        level->measured_size, wui_tk_insets2i_extent(shadow));
    wui_tk_widget_set_placement(level, (wui_tk_placement){
        .kind = WUI_TK_PLACE_AT,
        .anchor = { .x = shadow.left, .y = shadow.top },
    });
    wui_tk_surface_resize(&p->ui, size);
    return size;
}

static int popup_ceil_dim(double v)
{
    if (!isfinite(v) || v <= 0.0) {
        return 0;
    }
    double c = ceil(v);
    if (!isfinite(c) || c <= 0.0) {
        return 0;
    }
    if (c >= (double)INT_MAX) {
        return INT_MAX;
    }
    return (int)c;
}

/* The UI works in device pixels. The yasl popup API takes logical units. The
 * size rounds up, so that the popup canvas always holds the content. */
static struct yasl_popup_options popup_options(
    wui_tk_yasl_window *w,
    int depth,
    wui_tk_vec2i size,
    wui_tk_rect2i anchor)
{
    wui_tk_widget *level = wui_tk_menu_level_widget(wui_tk_yasl_ui_ptr(w)->menu, depth);
    wui_tk_insets2i shadow = wui_tk_menu_level_shadow(wui_tk_yasl_ui_ptr(w)->menu, depth);
    wui_tk_yasl_logical_point at = wui_tk_yasl_window_logical(w, wui_tk_rect2i_pos(anchor));
    wui_tk_yasl_logical_point extent = wui_tk_yasl_window_logical(w, wui_tk_rect2i_size(anchor));
    wui_tk_yasl_logical_point logical_size = wui_tk_yasl_window_logical(w, size);
    wui_tk_yasl_logical_point content_pos = wui_tk_yasl_window_logical(
        w, (wui_tk_vec2i){ .x = shadow.left, .y = shadow.top });
    wui_tk_yasl_logical_point content_size = wui_tk_yasl_window_logical(w, level->measured_size);
    return (struct yasl_popup_options){
        .width = popup_ceil_dim(logical_size.x - 1e-6),
        .height = popup_ceil_dim(logical_size.y - 1e-6),
        .x = at.x,
        .y = at.y,
        .anchor_width = extent.x,
        .anchor_height = extent.y,
        .anchor = depth > 0
            ? (YASL_EDGE_TOP | YASL_EDGE_RIGHT)
            : (YASL_EDGE_BOTTOM | YASL_EDGE_LEFT),
        .gravity = YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT,
        .adjust = YASL_ADJUST_SLIDE_X | YASL_ADJUST_SLIDE_Y |
                  YASL_ADJUST_FLIP_X | YASL_ADJUST_FLIP_Y,
        .userdata = w,
        .content_x = content_pos.x,
        .content_y = content_pos.y,
        .content_width = content_size.x,
        .content_height = content_size.y,
    };
}

static bool open_popup(wui_tk_yasl_window *w, int depth, wui_tk_rect2i anchor)
{
    if (!yasl_has_feature(YASL_FEATURE_POPUPS)) {
        return false;
    }
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    if (!ui->menu_popup) {
        ui->menu_popup = calloc(WUI_TK_MENU_MAX_LEVELS, sizeof(*ui->menu_popup));
        if (!ui->menu_popup) {
            return false;
        }
    }
    struct wui_tk_yasl_menu_popup *p = &ui->menu_popup[depth];
    wui_tk_widget *level = wui_tk_menu_level_widget(ui->menu, depth);
    if (level->parent) {
        wui_tk_widget_remove_child(level->parent, level);
    }
    wui_tk_widget_init(&p->root, &POPUP_ROOT_OPS, w);
    wui_tk_widget_set_modal(&p->root, true);
    wui_tk_widget_add_child(&p->root, level);
    wui_tk_surface_init(&p->ui, &wui_tk_yasl_surface_host, w);
    wui_tk_surface_set_fonts(&p->ui, wui_tk_surface_fonts(&ui->screen));
    wui_tk_surface_set_sheet(&p->ui, ui->sheet);
    wui_tk_surface_set_overlay_sheet(&p->ui, ui->theme_sheet);
    wui_tk_surface_set_scale(&p->ui, wui_tk_yasl_ui_scale(w));
    if (!wui_tk_surface_set_root(&p->ui, &p->root)) {
        wui_tk_surface_destroy(&p->ui);
        wui_tk_widget_remove_child(&p->root, level);
        wui_tk_widget_destroy(&p->root);
        *p = (struct wui_tk_yasl_menu_popup){0};
        menu_popup_maybe_free(ui);
        return false;
    }

    wui_tk_vec2i size = measure_popup(w, depth);
    struct yasl_surface *parent = depth == 0
        ? wui_tk_yasl_window_surface(w)
        : ui->menu_popup[depth - 1].surface;
    struct yasl_popup_options options = popup_options(w, depth, size, anchor);
    p->surface = yasl_popup_create(parent, &options);
    if (p->surface && !wui_tk_yasl_window_native_add(w, p->surface)) {
        yasl_surface_destroy(p->surface);
        p->surface = NULL;
    }
    if (!p->surface) {
        wui_tk_surface_destroy(&p->ui);
        wui_tk_widget_remove_child(&p->root, level);
        wui_tk_widget_destroy(&p->root);
        *p = (struct wui_tk_yasl_menu_popup){0};
        menu_popup_maybe_free(ui);
        return false;
    }
    wui_tk_yasl_accessibility_menu_popup_open(w, depth);
    p->anchor = anchor;
    return true;
}

static wui_tk_rect2i level_anchor(wui_tk_yasl_window *w, int depth)
{
    return depth == 0
        ? (wui_tk_rect2i){
            .x = wui_tk_yasl_ui_ptr(w)->menu_at.x,
            .y = wui_tk_yasl_ui_ptr(w)->menu_at.y,
            .width = 1,
            .height = 1,
        }
        : wui_tk_menu_level_anchor(wui_tk_yasl_ui_ptr(w)->menu, depth);
}

void wui_tk_yasl_menu_sync(wui_tk_yasl_window *w)
{
    if (!wui_tk_yasl_ui_of(w)) {
        return;
    }
    uint32_t gen = wui_tk_menu_generation(wui_tk_yasl_ui_ptr(w)->menu);
    if (wui_tk_yasl_ui_ptr(w)->menu_shown == gen) {
        return;
    }
    wui_tk_yasl_ui_ptr(w)->menu_shown = gen;
    int levels = wui_tk_menu_level_count(wui_tk_yasl_ui_ptr(w)->menu);
    for (int d = 0; d < wui_tk_yasl_ui_ptr(w)->menu_popups; d++) {
        if (d >= levels ||
            !wui_tk_rect2i_eq(wui_tk_yasl_ui_ptr(w)->menu_popup[d].anchor, level_anchor(w, d))) {
            close_popups_from(w, d);
            break;
        }
    }
    while (wui_tk_yasl_ui_ptr(w)->menu_popups < levels &&
           wui_tk_yasl_ui_ptr(w)->menu_popups < wui_tk_yasl_ui_ptr(w)->menu_inline_from) {
        if (wui_tk_yasl_ui_ptr(w)->menu_popup &&
            popup_open(&wui_tk_yasl_ui_ptr(w)->menu_popup[wui_tk_yasl_ui_ptr(w)->menu_popups])) {
            /* A closing popup still holds this slot. Retry after it is gone. */
            wui_tk_yasl_ui_ptr(w)->menu_shown = gen - 1;
            break;
        }
        if (!wui_tk_yasl_window_surface(w) ||
            !open_popup(
                w,
                wui_tk_yasl_ui_ptr(w)->menu_popups,
                level_anchor(w, wui_tk_yasl_ui_ptr(w)->menu_popups))) {
            wui_tk_yasl_ui_ptr(w)->menu_inline_from = wui_tk_yasl_ui_ptr(w)->menu_popups;
            break;
        }
        wui_tk_yasl_ui_ptr(w)->menu_popups++;
    }
    wui_tk_menu_layer_set_first_level(
        wui_tk_yasl_ui_ptr(w)->menu_layer,
        wui_tk_yasl_ui_ptr(w)->menu_popups);
}

void wui_tk_yasl_menu_relayout(wui_tk_yasl_window *w)
{
    /* The menu can close a level before the next sync. Close the popups of
     * that level first, so that every open popup has a level to measure. */
    int levels = wui_tk_menu_level_count(wui_tk_yasl_ui_ptr(w)->menu);
    if (wui_tk_yasl_ui_ptr(w)->menu_popups > levels) {
        close_popups_from(w, levels);
        wui_tk_menu_layer_set_first_level(wui_tk_yasl_ui_ptr(w)->menu_layer, levels);
    }
    for (int d = 0; d < wui_tk_yasl_ui_ptr(w)->menu_popups; d++) {
        struct wui_tk_yasl_menu_popup *p = &wui_tk_yasl_ui_ptr(w)->menu_popup[d];
        wui_tk_rect2i anchor = level_anchor(w, d);
        wui_tk_vec2i size = measure_popup(w, d);
        struct yasl_popup_options options = popup_options(w, d, size, anchor);
        if (yasl_popup_reposition(p->surface, &options) != 0) {
            close_popups_from(w, d);
            wui_tk_yasl_ui_ptr(w)->menu_inline_from = d;
            wui_tk_menu_layer_set_first_level(wui_tk_yasl_ui_ptr(w)->menu_layer, d);
            break;
        }
        p->anchor = anchor;
    }
}

void wui_tk_yasl_menu_close(wui_tk_yasl_window *w)
{
    if (!wui_tk_yasl_ui_of(w)) {
        return;
    }
    wui_tk_menu_close(wui_tk_yasl_ui_ptr(w)->menu);
    wui_tk_yasl_menu_sync(w);
}

bool wui_tk_yasl_menu_is_open(const wui_tk_yasl_window *w)
{
    const struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    return ui && wui_tk_menu_is_open(ui->menu);
}

void wui_tk_yasl_menu_set_escape(
    wui_tk_yasl_window *w,
    wui_tk_menu_escape_fn fn,
    void *userdata)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui || !ui->menu) {
        return;
    }
    wui_tk_menu_set_escape_handler(ui->menu, fn, userdata);
}

static int popup_level_of(const wui_tk_yasl_window *w, const struct yasl_surface *s)
{
    for (int i = 0; s && i < wui_tk_yasl_ui_ptr(w)->menu_popups; i++) {
        if (wui_tk_yasl_ui_ptr(w)->menu_popup[i].surface == s) {
            return i;
        }
    }
    return -1;
}

wui_tk_surface *wui_tk_yasl_ui_surface_of(
    wui_tk_yasl_window *w,
    const struct yasl_surface *s)
{
    int depth = popup_level_of(w, s);
    return depth >= 0
        ? &wui_tk_yasl_ui_ptr(w)->menu_popup[depth].ui
        : &wui_tk_yasl_ui_ptr(w)->screen;
}

wui_tk_surface *wui_tk_yasl_ui_surface_at(wui_tk_yasl_window *w, int popup)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    if (popup == 0) {
        return &ui->screen;
    }
    if (popup > 0 && ui->menu_popup && popup <= ui->menu_popups) {
        return &ui->menu_popup[popup - 1].ui;
    }
    return NULL;
}

wui_tk_surface *wui_tk_yasl_ui_key_surface(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui) {
        return NULL;
    }
    return ui->menu_popups > 0
        ? &ui->menu_popup[ui->menu_popups - 1].ui
        : &ui->screen;
}

bool wui_tk_yasl_menu_open(
    wui_tk_yasl_window *w,
    const wui_tk_menu_item *items,
    int n,
    wui_tk_vec2i at,
    wui_tk_action_fn fn,
    wui_tk_menu_submenu_provider_fn submenu,
    void *userdata)
{
    /* A window with no native surface shows the menu inline. The menu layer
     * is a widget of the window root, so the menu still opens and draws. */
    if (!wui_tk_yasl_ui_of(w) || !items || n <= 0) {
        return false;
    }
    wui_tk_yasl_menu_close(w);
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui || wui_tk_menu_is_open(ui->menu)) {
        return false;
    }
    wui_tk_yasl_host *host = wui_tk_yasl_window_host(w);
    int delay = (host && host->config) ? host->config->menu_hover_delay_ms : 0;
    ui->menu_at = at;
    ui->menu_inline_from = WUI_TK_MENU_MAX_LEVELS;
    if (!wui_tk_menu_show(
            ui->menu_layer,
            &(wui_tk_menu_desc){
                .pos = at,
                .items = items,
                .count = n,
                .on_action = fn,
                .on_submenu = submenu,
                .userdata = userdata,
                .hover_delay_ms = delay > 0 ? (uint32_t)delay : 0,
            })) {
        return false;
    }
    wui_tk_yasl_menu_sync(w);
    wui_tk_yasl_window_redraw(w);
    return true;
}

void wui_tk_yasl_menu_destroy(wui_tk_yasl_window *w)
{
    wui_tk_menu_close(wui_tk_yasl_ui_ptr(w)->menu);
    close_popups_from(w, 0);
    wui_tk_yasl_menu_reap(w);
    free(wui_tk_yasl_ui_ptr(w)->menu_popup);
    wui_tk_yasl_ui_ptr(w)->menu_popup = NULL;
    wui_tk_widget_destroy(wui_tk_menu_layer_widget(wui_tk_yasl_ui_ptr(w)->menu_layer));
    wui_tk_yasl_ui_ptr(w)->menu_layer = NULL;
    wui_tk_yasl_ui_ptr(w)->menu = NULL;
}

bool wui_tk_yasl_window_test_open_fake_popup(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui || ui->menu_popup) {
        return false;
    }
    ui->menu_popup = calloc(WUI_TK_MENU_MAX_LEVELS, sizeof(*ui->menu_popup));
    if (!ui->menu_popup) {
        return false;
    }
    wui_tk_surface_init(&ui->menu_popup[0].ui, NULL, NULL);
    ui->menu_popups = 1;
    return true;
}

void wui_tk_yasl_window_test_close_fake_popup(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui || !ui->menu_popup) {
        return;
    }
    ui->menu_popups = 0;
    wui_tk_surface_destroy(&ui->menu_popup[0].ui);
    free(ui->menu_popup);
    ui->menu_popup = NULL;
}
