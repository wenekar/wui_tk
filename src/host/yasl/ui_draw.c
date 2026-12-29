#include <stdlib.h>

#include "host/yasl/internal.h"
#include "wui_tk/font.h"
#include "wui_tk/host_yasl_inspector.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/scene.h"

#define YASL_SCENE_CACHE_SLOTS 16u

struct yasl_scene_cache_entry {
    struct wui_tk_yasl_ui *ui;
    wui_tk_scene *scene;
    wui_tk_widget *root;
    struct wui_tk_surface_tooltip *tooltip;
    uint64_t generation;
    uint64_t font_epoch;
    uint64_t overlay_count;
    wui_tk_vec2i viewport;
    wui_tk_grid_font ui_font;
    uint32_t scale_120;
    uint32_t background;
    bool valid;
    bool dirty;
};

static _Thread_local struct yasl_scene_cache_entry g_scene_cache[YASL_SCENE_CACHE_SLOTS];
static _Thread_local uint32_t g_scene_cache_next;

static struct yasl_scene_cache_entry *scene_cache_find(struct wui_tk_yasl_ui *ui)
{
    for (uint32_t i = 0u; i < YASL_SCENE_CACHE_SLOTS; i++) {
        if (g_scene_cache[i].ui == ui) {
            return &g_scene_cache[i];
        }
    }
    return NULL;
}

static struct yasl_scene_cache_entry *scene_cache_slot(struct wui_tk_yasl_ui *ui)
{
    struct yasl_scene_cache_entry *e = scene_cache_find(ui);
    if (e) {
        return e;
    }
    for (uint32_t i = 0u; i < YASL_SCENE_CACHE_SLOTS; i++) {
        if (!g_scene_cache[i].ui) {
            return &g_scene_cache[i];
        }
    }
    uint32_t idx = g_scene_cache_next++ % YASL_SCENE_CACHE_SLOTS;
    return &g_scene_cache[idx];
}

static void scene_cache_invalidate(struct wui_tk_yasl_ui *ui)
{
    struct yasl_scene_cache_entry *e = scene_cache_find(ui);
    if (e) {
        e->valid = false;
        e->dirty = true;
    }
}

void wui_tk_yasl_ui_scene_cache_drop(struct wui_tk_yasl_ui *ui)
{
    struct yasl_scene_cache_entry *e = scene_cache_find(ui);
    if (e) {
        *e = (struct yasl_scene_cache_entry){0};
    }
}

static bool grid_font_eq_ui(wui_tk_grid_font a, wui_tk_grid_font b)
{
    bool same_pt = (a.size_pt == b.size_pt) || (a.size_pt <= 0 && b.size_pt <= 0);
    uint32_t sa = a.scale_120 ? a.scale_120 : 120u;
    uint32_t sb = b.scale_120 ? b.scale_120 : 120u;
    return same_pt && sa == sb;
}

static bool ui_scene_cache_hit(
    struct wui_tk_yasl_ui *state,
    wui_tk_surface *ui,
    uint64_t font_epoch)
{
    struct yasl_scene_cache_entry *e = scene_cache_find(state);
    if (!e || !e->valid || e->dirty || !state->scene_scratch || e->scene != state->scene_scratch ||
        !wui_tk_scene_is_valid(state->scene_scratch)) {
        return false;
    }
    if (wui_tk_surface_frame_pending(ui) ||
        e->root != ui->impl.root ||
        e->tooltip != ui->impl.tooltip ||
        e->generation != ui->impl.generation ||
        e->font_epoch != font_epoch ||
        e->overlay_count != (uint64_t)ui->impl.overlay_count ||
        !wui_tk_vec2i_eq(e->viewport, ui->impl.viewport) ||
        !grid_font_eq_ui(e->ui_font, state->ui_font) ||
        e->scale_120 != state->styled_scale_120 ||
        e->background != state->background) {
        return false;
    }
    if (ui->impl.root && ui->impl.root->impl.invalidation != 0u) {
        return false;
    }
    for (size_t i = 0u; i < ui->impl.overlay_count; i++) {
        if (ui->impl.overlays[i] && ui->impl.overlays[i]->impl.invalidation != 0u) {
            return false;
        }
    }
    return true;
}

static void ui_scene_cache_store(
    struct wui_tk_yasl_ui *state,
    wui_tk_surface *ui,
    wui_tk_scene *scene,
    uint64_t font_epoch)
{
    struct yasl_scene_cache_entry *e = scene_cache_slot(state);
    *e = (struct yasl_scene_cache_entry){
        .ui = state,
        .scene = scene,
        .root = ui->impl.root,
        .tooltip = ui->impl.tooltip,
        .generation = ui->impl.generation,
        .font_epoch = font_epoch,
        .overlay_count = (uint64_t)ui->impl.overlay_count,
        .viewport = ui->impl.viewport,
        .ui_font = state->ui_font,
        .scale_120 = state->styled_scale_120,
        .background = state->background,
        .valid = scene != NULL,
        .dirty = false,
    };
}

wui_tk_scene *wui_tk_yasl_ui_scene_scratch(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_of(w);
    if (!ui) {
        return NULL;
    }
    scene_cache_invalidate(ui);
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

static bool tick_for_frame(wui_tk_surface *ui, uint64_t now_ms, bool *out_dirty)
{
    bool before = wui_tk_surface_take_frame_request(ui);
    bool due = wui_tk_surface_tick(ui, now_ms);
    bool after = wui_tk_surface_take_frame_request(ui);
    if (out_dirty && (before || due || after)) {
        *out_dirty = true;
    }
    /* This frame consumes any CSS step that is due. Layout schedules its next
     * deadline. Only a widget requesting continuous ticks needs an immediate redraw. */
    return due && ui->impl.tick_deadline && ui->impl.tick_deadline <= now_ms;
}

void wui_tk_yasl_ui_prepare_frame(wui_tk_yasl_window *w, uint64_t now_ms)
{
    begin_font_frame(w);
    struct wui_tk_yasl_ui *state = wui_tk_yasl_ui_ptr(w);
    bool screen_dirty = false;
    state->in_tick = true;
    bool animating = tick_for_frame(&state->screen, now_ms, &screen_dirty);
    for (int i = 0; i < state->menu_popups; i++) {
        if (tick_for_frame(&state->menu_popup[i].ui, now_ms, NULL)) {
            animating = true;
        }
    }
    state->in_tick = false;
    if (screen_dirty) {
        scene_cache_invalidate(state);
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
    struct wui_tk_yasl_ui *state = wui_tk_yasl_ui_of(w);
    if (!state) {
        return false;
    }
    bool is_main = (surface == wui_tk_yasl_window_surface(w));
    int surface_id = WUI_TK_YASL_DEBUG_MAIN;
    wui_tk_surface *ui = wui_tk_yasl_ui_surface_of(w, surface);
    if (!ui) {
        return false;
    }
    begin_font_frame(w);
    if (!is_main) {
        bool found = false;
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
        state->in_tick = true;
        (void)tick_for_frame(ui, now_ms, NULL);
        state->in_tick = false;
        scene_cache_invalidate(state);
    }
    out->font = state->ui_font;
    out->background = is_main ? state->background : 0;
    out->gpu_off = wui_tk_yasl_debug_wants_pixels(w, surface_id);
    if (wui_tk_yasl_window_suspended(w) && is_main) {
        out->suspended = true;
        out->repaint = true;
        return true;
    }
    uint64_t font_epoch = 0u;
    wui_tk_font_session *fonts = wui_tk_yasl_host_fonts(wui_tk_yasl_window_host(w));
    if (fonts) {
        (void)wui_tk_font_get_epoch(fonts, &font_epoch);
    }
    wui_tk_scene *scene = NULL;
    if (is_main && ui_scene_cache_hit(state, ui, font_epoch)) {
        scene = state->scene_scratch;
        wui_tk_yasl_debug_end_scene(w, surface_id, scene);
        wui_tk_yasl_ui_update_cursor(w);
        wui_tk_yasl_accessibility_publish(w);
    } else {
        scene = build_ui(w, ui, surface_id);
        if (is_main) {
            ui_scene_cache_store(state, ui, scene, font_epoch);
            wui_tk_yasl_ui_update_cursor(w);
            wui_tk_damage_track(&state->ui_damage, scene, &out->damage);
            wui_tk_yasl_accessibility_publish(w);
        }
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
    struct wui_tk_yasl_ui *state = wui_tk_yasl_ui_of(w);
    if (state && frame->surface != wui_tk_yasl_window_surface(w)) {
        for (int i = 0; i < state->menu_popups; i++) {
            if (state->menu_popup[i].surface == frame->surface) {
                surface_id = i + 1;
            }
        }
    }
    wui_tk_yasl_debug_presented(w, surface_id, frame);
    if (state && wui_tk_font_needs_frame(wui_tk_yasl_host_fonts(wui_tk_yasl_window_host(w)))) {
        /* The frame omitted glyphs because the glyph atlas was full, and the next font frame
         * empties the atlas. The next scene can match this one, so the next frame repaints
         * every pixel. */
        scene_cache_invalidate(state);
        wui_tk_damage_tracker_reset(&state->ui_damage);
        wui_tk_yasl_window_repaint_all(w);
        wui_tk_yasl_window_redraw(w);
    }
    wui_tk_yasl_ui_arm(w, now_ms);
}
