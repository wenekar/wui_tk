/* Modal dialog window manager supporting parented OS SDL3 windows and in-window card fallback. */

#include "wui_tk/dialog.h"

#include "base/grow.h"
#include "base/hash.h"
#include "wui_tk/icons.h"

#include <SDL3/SDL.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const double DLGSDL3_SETTLED_S = 0.08;
static const double DLGSDL3_SETTLE_LIMIT_S = 0.45;
#define DLGSDL3_MAX_SCOPE_DEPTH 16u

typedef struct dlgsdl3_state {
    char *id;
    size_t id_len;
    char *title;
    bool open_requested;
    bool open;
    bool close_requested;
    uint64_t open_order;

    uint64_t last_window_frame;
    uint64_t last_popup_frame;
    bool drawn_in_window_frame;

    uint32_t viewport_id;
    SDL_Window *window;
    SDL_Window *parent;
    wui_tk_imm_ctx ctx;
    wui_tk_host_sdl3_state input_state;
    wui_tk_scene scene;
    float last_dpr;

    bool resizable;
    wui_tk_vec2f min_size;
    float fitted_content_h;
    bool settling;
    int32_t stable_frames;
    float settling_h;
    double open_time_s;
    double height_change_s;
    bool window_shown;
} dlgsdl3_state;

typedef struct dlgsdl3_scope {
    size_t state_index;
    wui_tk_imm_ctx *prev_current_ctx;
    wui_tk_imm_ctx *caller_ctx;
    bool windowed;
    bool explicit_height;
    float card_start_y;
    float padding_y;
    float title_bar_h;
    bool *io_open;
} dlgsdl3_scope;

static struct {
    dlgsdl3_state *states;
    uint32_t state_count;
    uint32_t state_cap;

    dlgsdl3_scope scopes[DLGSDL3_MAX_SCOPE_DEPTH];
    uint32_t scope_depth;

    wui_tk_dialog_scene_view *views;
    uint32_t view_cap;

    uint64_t open_counter;
    uint64_t window_frame_index;
    uint32_t next_viewport_id;

    SDL_Window *main_window;
    uint64_t renderer_flags;
    wui_tk_dialog_window_hooks hooks;
    bool enabled;
    bool failed;
    bool driver_is_wayland;

    float last_dt_s;
    uint32_t last_now_ms;
    wui_tk_motion_preset last_motion;
    wui_tk_palette last_palette;
    wui_tk_metrics last_metrics;
} g_dlg = { 0 };

static float dlgsdl3_px(const wui_tk_imm_ctx *ctx, float v) {
    wui_tk_metrics m = wui_tk_imm_metrics(ctx);
    float s = m.scale > 0.0f ? m.scale : 1.0f;
    return v * s;
}

static char *dlgsdl3_dup(wui_tk_str s) {
    size_t n = s.data ? s.len : 0u;
    char *p = (char *)malloc(n + 1u);
    if (!p) {
        return NULL;
    }
    if (n > 0u) {
        memcpy(p, s.data, n);
    }
    p[n] = '\0';
    return p;
}

static uint64_t dlgsdl3_current_popup_frame(const wui_tk_imm_ctx *caller) {
    const wui_tk_imm_ctx *ctx = caller ? caller : wui_tk_imm_current();
    if (ctx) {
        return wui_tk_imm_frame_index(ctx);
    }
    return g_dlg.window_frame_index;
}

static ptrdiff_t dlgsdl3_find_index(wui_tk_str id) {
    for (uint32_t i = 0u; i < g_dlg.state_count; i++) {
        if (g_dlg.states[i].id_len == id.len &&
            (id.len == 0u || memcmp(g_dlg.states[i].id, id.data, id.len) == 0)) {
            return (ptrdiff_t)i;
        }
    }
    return -1;
}

static dlgsdl3_state *dlgsdl3_get_or_add(wui_tk_str id, size_t *out_idx) {
    ptrdiff_t idx = dlgsdl3_find_index(id);
    if (idx >= 0) {
        if (out_idx) *out_idx = (size_t)idx;
        return &g_dlg.states[idx];
    }
    if (!WUI_TK_GROW(g_dlg.states, g_dlg.state_cap, g_dlg.state_count + 1u)) {
        return NULL;
    }
    uint32_t slot = g_dlg.state_count++;
    dlgsdl3_state *st = &g_dlg.states[slot];
    memset(st, 0, sizeof(*st));
    st->id = dlgsdl3_dup(id);
    st->id_len = id.data ? id.len : 0u;
    if (out_idx) *out_idx = (size_t)slot;
    return st;
}

static bool dlgsdl3_is_window_live(const dlgsdl3_state *st) {
    return st->open && st->window != NULL &&
        (st->drawn_in_window_frame || (st->last_window_frame + 1u >= g_dlg.window_frame_index));
}

static bool dlgsdl3_is_state_open(const dlgsdl3_state *st, const wui_tk_imm_ctx *caller) {
    if (st->open_requested) {
        return true;
    }
    if (g_dlg.enabled && st->window != NULL) {
        return dlgsdl3_is_window_live(st);
    }
    uint64_t pf = dlgsdl3_current_popup_frame(caller);
    return st->open && (pf == 0u || (st->last_popup_frame + 1u >= pf));
}

static dlgsdl3_state *dlgsdl3_find_top_window(uint64_t below_order) {
    dlgsdl3_state *top = NULL;
    for (uint32_t i = 0u; i < g_dlg.state_count; i++) {
        dlgsdl3_state *st = &g_dlg.states[i];
        if (dlgsdl3_is_window_live(st) && st->open_order < below_order &&
            (!top || st->open_order > top->open_order)) {
            top = st;
        }
    }
    return top;
}

static dlgsdl3_state *dlgsdl3_find_by_window_id(SDL_WindowID wid) {
    if (wid == 0u) {
        return NULL;
    }
    for (uint32_t i = 0u; i < g_dlg.state_count; i++) {
        dlgsdl3_state *st = &g_dlg.states[i];
        if (st->open && st->window && SDL_GetWindowID(st->window) == wid) {
            return st;
        }
    }
    return NULL;
}

static void dlgsdl3_destroy_window_state(dlgsdl3_state *st) {
    wui_tk_imm_ctx *saved = wui_tk_imm_current();
    if (saved == &st->ctx) {
        saved = NULL;
    }
    if (st->window) {
        if (g_dlg.hooks.on_window_releasing) {
            g_dlg.hooks.on_window_releasing(g_dlg.hooks.userdata, st->window);
        }
        SDL_DestroyWindow(st->window);
        st->window = NULL;
    }
    st->parent = NULL;
    st->viewport_id = 0u;
    st->window_shown = false;
    wui_tk_host_sdl3_destroy(&st->input_state);
    wui_tk_scene_destroy(&st->scene);
    wui_tk_imm_destroy(&st->ctx);
    wui_tk_imm_set_current(saved);
}

static wui_tk_vec2f dlgsdl3_work_size(const wui_tk_imm_ctx *fallback) {
    SDL_Rect bounds = {0};
    SDL_DisplayID display = g_dlg.main_window ? SDL_GetDisplayForWindow(g_dlg.main_window) : 0u;
    if (display && SDL_GetDisplayUsableBounds(display, &bounds) && bounds.w > 0 && bounds.h > 0) {
        return wui_tk_vec2f_make((float)bounds.w, (float)bounds.h);
    }
    if (fallback) {
        wui_tk_vec2f ds = wui_tk_imm_display_size(fallback);
        if (ds.x > 0.0f && ds.y > 0.0f) {
            return ds;
        }
    }
    return wui_tk_vec2f_make(1280.0f, 800.0f);
}

static void dlgsdl3_center_on_parent(SDL_Window *win, SDL_Window *parent, int w, int h) {
    if (!win || !parent || g_dlg.driver_is_wayland) {
        return;
    }
    int px = 0, py = 0, pw = 0, ph = 0;
    if (SDL_GetWindowPosition(parent, &px, &py) && SDL_GetWindowSize(parent, &pw, &ph) && pw > 0 && ph > 0) {
        SDL_SetWindowPosition(win, px + (pw - w) / 2, py + (ph - h) / 2);
    }
}

static bool dlgsdl3_create_secondary_window(
    dlgsdl3_state *st,
    wui_tk_str title,
    const wui_tk_dialog_options *opt,
    int init_w,
    int init_h) {
    SDL_Window *parent = g_dlg.main_window;
    dlgsdl3_state *below = dlgsdl3_find_top_window(st->open_order);
    if (below && below->window) {
        parent = below->window;
    }

    SDL_WindowFlags flags = SDL_WINDOW_HIDDEN | (SDL_WindowFlags)g_dlg.renderer_flags;
    if (g_dlg.main_window) {
        flags |= (SDL_GetWindowFlags(g_dlg.main_window) & SDL_WINDOW_HIGH_PIXEL_DENSITY);
    }
    if (opt->resizable != 0u) {
        flags |= SDL_WINDOW_RESIZABLE;
    }

    SDL_PropertiesID props = SDL_CreateProperties();
    char *tstr = !wui_tk_str_is_empty(title) ? dlgsdl3_dup(title) : dlgsdl3_dup(WUI_TK_LIT("Dialog"));
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, tstr ? tstr : "Dialog");
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, init_w > 1 ? init_w : 1);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, init_h > 1 ? init_h : 1);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, (Sint64)flags);
    if (parent) {
        SDL_SetPointerProperty(props, SDL_PROP_WINDOW_CREATE_PARENT_POINTER, parent);
        SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_MODAL_BOOLEAN, true);
    }
    SDL_Window *created = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    free(tstr);

    if (!created) {
        g_dlg.failed = true;
        return false;
    }

    st->window = created;
    st->parent = parent;
    st->window_shown = false;
    if (opt->resizable != 0u) {
        int mw = (int)st->min_size.x;
        int mh = (int)st->min_size.y;
        SDL_SetWindowMinimumSize(created, mw > 1 ? mw : 1, mh > 1 ? mh : 1);
    }

    dlgsdl3_center_on_parent(created, parent, init_w, init_h);
    if (g_dlg.hooks.on_window_attached) {
        g_dlg.hooks.on_window_attached(g_dlg.hooks.userdata, created);
    }

    uint32_t wid = (uint32_t)SDL_GetWindowID(created);
    if (g_dlg.next_viewport_id < 2u) {
        g_dlg.next_viewport_id = 2u;
    }
    st->viewport_id = wid > 1u ? wid : g_dlg.next_viewport_id++;

    const wui_tk_palette *pal = g_dlg.last_metrics.body_size > 0.0f ? &g_dlg.last_palette : NULL;
    const wui_tk_metrics *met = g_dlg.last_metrics.body_size > 0.0f ? &g_dlg.last_metrics : NULL;
    wui_tk_palette fallback_pal = wui_tk_theme_get();
    wui_tk_metrics fallback_met = wui_tk_theme_metrics();
    (void)wui_tk_imm_init(
        &st->ctx, pal ? pal : &fallback_pal, met ? met : &fallback_met);
    wui_tk_imm_set_viewport_id(&st->ctx, st->viewport_id);
    wui_tk_imm_set_clipboard(&st->ctx, &(wui_tk_imm_clipboard_hooks){0});
    wui_tk_imm_clipboard_hooks clip = wui_tk_host_sdl3_clipboard_hooks();
    wui_tk_imm_set_clipboard(&st->ctx, &clip);

    wui_tk_vec2f logical = wui_tk_vec2f_make((float)init_w, (float)init_h);
    float dpr = 1.0f;
    wui_tk_host_sdl3_update_display_scale(created, &st->ctx, &logical, &dpr);
    st->last_dpr = dpr;
    wui_tk_imm_set_motion_preset(&st->ctx, g_dlg.last_motion);

    wui_tk_imm_input inp = {0};
    wui_tk_host_sdl3_begin_frame(&st->input_state, created, g_dlg.last_now_ms, &inp);
    inp.dt_seconds = g_dlg.last_dt_s > 0.0f ? g_dlg.last_dt_s : (1.0f / 60.0f);
    (void)wui_tk_imm_begin_frame(
        &st->ctx, &st->scene, wui_tk_rect2f_make(0.0f, 0.0f, logical.x, logical.y), &inp);
    return true;
}

static SDL_WindowID dlgsdl3_blockable_window(const SDL_Event *ev) {
    switch (ev->type) {
        case SDL_EVENT_MOUSE_MOTION: return ev->motion.windowID;
        case SDL_EVENT_MOUSE_BUTTON_DOWN: return ev->button.windowID;
        case SDL_EVENT_MOUSE_WHEEL: return ev->wheel.windowID;
        case SDL_EVENT_KEY_DOWN: return ev->key.windowID;
        case SDL_EVENT_TEXT_INPUT: return ev->text.windowID;
        case SDL_EVENT_TEXT_EDITING: return ev->edit.windowID;
        case SDL_EVENT_WINDOW_MOUSE_ENTER: return ev->window.windowID;
        case SDL_EVENT_DROP_BEGIN:
        case SDL_EVENT_DROP_POSITION:
        case SDL_EVENT_DROP_FILE:
        case SDL_EVENT_DROP_TEXT:
            return ev->drop.windowID;
        default:
            return 0u;
    }
}

wui_tk_dialog_options wui_tk_dialog_options_default(void) {
    wui_tk_dialog_options d = {0};
    d.width = 520.0f;
    d.height = 0.0f;
    d.min_width = 240.0f;
    d.min_height = 180.0f;
    d.padding_x = 24.0f;
    d.padding_y = 22.0f;
    return d;
}

void wui_tk_dialog_open(wui_tk_str id) {
    dlgsdl3_state *st = dlgsdl3_get_or_add(id, NULL);
    if (st) {
        st->open_requested = true;
    }
}

bool wui_tk_dialog_begin(
    wui_tk_imm_ctx *caller_ctx,
    wui_tk_str id,
    wui_tk_str title,
    const wui_tk_dialog_options *options,
    bool *io_open) {
    if (g_dlg.scope_depth >= DLGSDL3_MAX_SCOPE_DEPTH) {
        return false;
    }

    wui_tk_imm_ctx *caller = caller_ctx ? caller_ctx : wui_tk_imm_current();
    wui_tk_dialog_options opt = options ? *options : wui_tk_dialog_options_default();
    if (opt.width <= 0.0f) opt.width = 520.0f;
    if (opt.min_width <= 0.0f) opt.min_width = 240.0f;
    if (opt.min_height <= 0.0f) opt.min_height = 180.0f;
    if (opt.padding_x <= 0.0f) opt.padding_x = 24.0f;
    if (opt.padding_y <= 0.0f) opt.padding_y = 22.0f;

    size_t st_idx = 0u;
    dlgsdl3_state *st = dlgsdl3_get_or_add(id, &st_idx);
    if (!st) {
        return false;
    }
    free(st->title);
    st->title = dlgsdl3_dup(title);
    st->resizable = (opt.resizable != 0u);

    wui_tk_vec2f work = dlgsdl3_work_size(caller);
    wui_tk_vec2f max_sz = wui_tk_vec2f_make(
        wui_tk_max_f(dlgsdl3_px(caller, 160.0f), work.x - dlgsdl3_px(caller, 32.0f)),
        wui_tk_max_f(dlgsdl3_px(caller, 120.0f), work.y - dlgsdl3_px(caller, 32.0f)));
    float width = wui_tk_min_f(dlgsdl3_px(caller, opt.width), max_sz.x - dlgsdl3_px(caller, 8.0f));
    st->min_size = st->resizable
        ? wui_tk_vec2f_make(
              wui_tk_min_f(dlgsdl3_px(caller, opt.min_width), max_sz.x),
              wui_tk_min_f(dlgsdl3_px(caller, opt.min_height), max_sz.y))
        : wui_tk_vec2f_make(0.0f, 0.0f);

    float pad_x = dlgsdl3_px(caller, opt.padding_x);
    float pad_y = dlgsdl3_px(caller, opt.padding_y);
    bool explicit_h = opt.height > 0.0f;
    float target_h = explicit_h
        ? wui_tk_min_f(dlgsdl3_px(caller, opt.height), max_sz.y)
        : wui_tk_clamp_f(
              st->fitted_content_h > 0.0f ? st->fitted_content_h : dlgsdl3_px(caller, 260.0f),
              dlgsdl3_px(caller, 120.0f), max_sz.y);

    bool want_windowed = g_dlg.enabled && !g_dlg.failed;
    if (st->open_requested) {
        st->open_requested = false;
        st->close_requested = false;
        st->open = true;
        st->open_order = ++g_dlg.open_counter;
        /* Clear the frame stamps of the previous opening. A stale stamp reads
         * as a dialog that stopped drawing frames ago, so the checks below
         * would close the dialog again in the frame that reopens it. */
        st->last_window_frame = 0u;
        st->last_popup_frame = 0u;
        double now_s = caller ? wui_tk_imm_time_seconds(caller) : (double)g_dlg.last_now_ms * 0.001;
        st->open_time_s = now_s;
        st->height_change_s = now_s;
        st->settling = !explicit_h;
        st->stable_frames = 0;
        st->settling_h = 0.0f;

        if (want_windowed && !st->window) {
            if (!dlgsdl3_create_secondary_window(
                    st, title, &opt, (int)llround((double)width), (int)llround((double)target_h))) {
                want_windowed = false;
            }
        }
    }

    if (want_windowed && st->window && st->ctx.impl) {
        if (st->open && !st->drawn_in_window_frame && st->last_window_frame > 0u &&
            st->last_window_frame + 1u < g_dlg.window_frame_index) {
            st->open = false;
        }
        if (st->close_requested || (io_open && !(*io_open))) {
            st->close_requested = false;
            st->open = false;
            if (io_open) *io_open = false;
        }
        if (!st->open) {
            return false;
        }

        st->last_window_frame = g_dlg.window_frame_index;
        st->drawn_in_window_frame = true;
        SDL_SetWindowTitle(st->window, (st->title && *st->title) ? st->title : "Dialog");

        wui_tk_imm_ctx *prev_cur = wui_tk_imm_current();
        wui_tk_imm_set_current(&st->ctx);
        wui_tk_vec2f win_sz = wui_tk_imm_display_size(&st->ctx);
        wui_tk_rect2f root_b = wui_tk_rect2f_make(0.0f, 0.0f, win_sz.x, win_sz.y);
        wui_tk_slice *sl = wui_tk_imm_begin_named_slice(&st->ctx, WUI_TK_LIT("##DialogWindowRoot"), root_b, true);
        if (sl) {
            wui_tk_palette pal = wui_tk_imm_palette(&st->ctx);
            (void)wui_tk_imm_add_solid_rect(
                &st->ctx, root_b, pal.surface_raised, 0.0f,
                wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
            wui_tk_imm_push_padding(&st->ctx, wui_tk_vec2f_make(pad_x, pad_y));
            if (opt.disable_compact_spacing == 0u) {
                wui_tk_imm_push_item_spacing(
                    &st->ctx, wui_tk_vec2f_make(dlgsdl3_px(&st->ctx, 8.0f), dlgsdl3_px(&st->ctx, 10.0f)));
            }
        }

        dlgsdl3_scope *sc = &g_dlg.scopes[g_dlg.scope_depth++];
        memset(sc, 0, sizeof(*sc));
        sc->state_index = st_idx;
        sc->prev_current_ctx = prev_cur;
        sc->caller_ctx = caller;
        sc->windowed = true;
        sc->explicit_height = explicit_h;
        sc->padding_y = pad_y;
        sc->io_open = io_open;
        return true;
    }

    if (!caller) {
        return false;
    }
    uint64_t cur_pf = wui_tk_imm_frame_index(caller);
    if (st->open && st->last_popup_frame > 0u && cur_pf > st->last_popup_frame + 1u) {
        st->open = false;
    }
    if (io_open && !(*io_open)) {
        st->open = false;
    }
    if (!st->open) {
        return false;
    }

    const wui_tk_imm_input *inp = wui_tk_imm_input_state(caller);
    bool esc = false;
    if (inp && inp->keys_pressed) {
        for (size_t k = 0u; k < inp->keys_pressed_count; k++) {
            if (inp->keys_pressed[k].keycode == WUI_TK_KEY_ESCAPE && inp->keys_pressed[k].repeat == 0u) {
                esc = true;
                break;
            }
        }
    }
    if (io_open && esc && wui_tk_imm_popup_depth(caller) == 0 &&
        !(opt.escape_handled && opt.escape_handled(opt.escape_userdata))) {
        *io_open = false;
        st->open = false;
        return false;
    }

    st->last_popup_frame = cur_pf;

    wui_tk_vec2f disp = wui_tk_imm_display_size(caller);
    wui_tk_rect2f full_b = wui_tk_rect2f_make(0.0f, 0.0f, disp.x, disp.y);
    float card_w = wui_tk_min_f(width, wui_tk_max_f(dlgsdl3_px(caller, 160.0f), disp.x - dlgsdl3_px(caller, 24.0f)));
    float card_h = wui_tk_min_f(target_h, wui_tk_max_f(dlgsdl3_px(caller, 100.0f), disp.y - dlgsdl3_px(caller, 24.0f)));
    float card_x = floorf((disp.x - card_w) * 0.5f + 0.5f);
    float card_y = floorf((disp.y - card_h) * 0.5f + 0.5f);
    wui_tk_rect2f card_rect = wui_tk_rect2f_make(card_x, card_y, card_w, card_h);

    char slice_name[256];
    int sn = snprintf(slice_name, sizeof(slice_name), "##Popup_Modal_%.*s_%llu",
                      (int)id.len, id.data ? id.data : "", (unsigned long long)st->open_order);
    wui_tk_str sname = wui_tk_str_from(slice_name, sn > 0 ? (size_t)sn : 0u);
    (void)wui_tk_imm_begin_named_slice(caller, sname, full_b, true);

    wui_tk_palette pal = wui_tk_imm_palette(caller);
    wui_tk_metrics met = wui_tk_imm_metrics(caller);
    float s = met.scale > 0.0f ? met.scale : 1.0f;

    /* Opaque-hit backdrop scrim so pointer events never reach underlying panels. */
    (void)wui_tk_imm_add_solid_rect(
        caller, full_b, wui_tk_rgba(0u, 0u, 0u, 158u), 0.0f,
        wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
    wui_tk_id scrim_id = wui_tk_fnv1a64_bytes(
        (const uint8_t *)sname.data, sname.len, UINT64_C(0x5343524D));
    wui_tk_imm_submit_hit_box(caller, full_b, scrim_id, WUI_TK_CURSOR_ARROW);

    float rounding = dlgsdl3_px(caller, 14.0f);
    (void)wui_tk_imm_add_shadow(
        caller, card_rect, rounding, dlgsdl3_px(caller, 24.0f), wui_tk_rgba(0u, 0u, 0u, 175u));
    (void)wui_tk_imm_add_solid_rect(
        caller, card_rect, pal.surface_raised, rounding, pal.border_strong, 1.0f, WUI_TK_CORNER_ALL);

    float title_h = 0.0f;
    if (opt.popup_title_bar != 0u && !wui_tk_str_is_empty(title)) {
        title_h = wui_tk_metrics_frame_height(&met) + dlgsdl3_px(caller, 10.0f);
        wui_tk_rect2f bar = wui_tk_rect2f_make(card_rect.x, card_rect.y, card_rect.width, title_h);
        wui_tk_imm_push_font(caller, WUI_TK_FONT_BOLD, met.body_size);
        float fsz = floorf(met.body_size * s + 0.5f);
        wui_tk_slice *msl = wui_tk_imm_active_slice(caller);
        if (msl) {
            (void)wui_tk_paint_aligned_text(
                msl, &met,
                wui_tk_rect2f_make(bar.x + pad_x, bar.y, wui_tk_max_f(1.0f, bar.width - pad_x * 2.0f), bar.height),
                title, WUI_TK_FONT_BOLD, fsz, pal.text_primary, false);
        }
        wui_tk_imm_pop_font(caller);
        (void)wui_tk_imm_add_line(
            caller,
            wui_tk_vec2f_make(bar.x, bar.y + bar.height),
            wui_tk_vec2f_make(bar.x + bar.width, bar.y + bar.height),
            pal.border, 1.0f);
        if (io_open) {
            float close_side = wui_tk_metrics_frame_height(&met);
            wui_tk_imm_set_cursor_pos(caller, wui_tk_vec2f_make(
                bar.x + bar.width - pad_x - close_side,
                bar.y + bar.height * 0.5f - close_side * 0.5f));
            if (wui_tk_imm_icon_button(
                    caller, WUI_TK_LIT("##ModalClose"), WUI_TK_LIT(WUI_TK_ICON_X),
                    WUI_TK_LIT("Close"), close_side, false, false)) {
                *io_open = false;
                st->open = false;
            }
        }
    }

    wui_tk_rect2f body_rect = wui_tk_rect2f_make(
        card_rect.x, card_rect.y + title_h,
        card_rect.width, wui_tk_max_f(1.0f, card_rect.height - title_h));
    wui_tk_imm_set_cursor_pos(caller, wui_tk_vec2f_make(body_rect.x, body_rect.y));
    (void)wui_tk_imm_begin_child(
        caller, WUI_TK_LIT("##ModalBody"),
        wui_tk_vec2f_make(body_rect.width, body_rect.height), false, explicit_h);
    wui_tk_imm_push_padding(caller, wui_tk_vec2f_make(pad_x, pad_y));
    if (opt.disable_compact_spacing == 0u) {
        wui_tk_imm_push_item_spacing(caller, wui_tk_vec2f_make(dlgsdl3_px(caller, 8.0f), dlgsdl3_px(caller, 10.0f)));
    }

    dlgsdl3_scope *sc = &g_dlg.scopes[g_dlg.scope_depth++];
    memset(sc, 0, sizeof(*sc));
    sc->state_index = st_idx;
    sc->prev_current_ctx = wui_tk_imm_current();
    sc->caller_ctx = caller;
    sc->windowed = false;
    sc->explicit_height = explicit_h;
    sc->card_start_y = body_rect.y;
    sc->padding_y = pad_y;
    sc->title_bar_h = title_h;
    sc->io_open = io_open;
    return true;
}

void wui_tk_dialog_end(wui_tk_imm_ctx *caller_ctx) {
    if (g_dlg.scope_depth == 0u) {
        return;
    }
    dlgsdl3_scope sc = g_dlg.scopes[--g_dlg.scope_depth];
    if (sc.state_index >= g_dlg.state_count) {
        return;
    }
    dlgsdl3_state *st = &g_dlg.states[sc.state_index];

    if (sc.windowed && st->ctx.impl) {
        float cpos_y = wui_tk_imm_cursor_pos(&st->ctx).y;
        float sp_y = wui_tk_imm_item_spacing(&st->ctx).y;
        float content_bot = wui_tk_max_f(sc.padding_y, cpos_y - sp_y);
        float desired_h = ceilf(content_bot + sc.padding_y);

        if (!sc.explicit_height && st->window) {
            wui_tk_vec2f work = dlgsdl3_work_size(sc.caller_ctx);
            float clamped_h = wui_tk_clamp_f(
                desired_h, dlgsdl3_px(&st->ctx, 100.0f),
                wui_tk_max_f(dlgsdl3_px(&st->ctx, 120.0f), work.y - dlgsdl3_px(&st->ctx, 32.0f)));
            st->fitted_content_h = clamped_h;

            int cw = 0, ch = 0;
            SDL_GetWindowSize(st->window, &cw, &ch);
            int target_h = (int)llround((double)clamped_h);
            if (abs(ch - target_h) >= 2) {
                SDL_SetWindowSize(st->window, cw > 1 ? cw : 1, target_h > 1 ? target_h : 1);
                if (st->settling) {
                    dlgsdl3_center_on_parent(st->window, st->parent, cw, target_h);
                }
            }

            double now = wui_tk_imm_time_seconds(&st->ctx);
            if (fabsf(clamped_h - st->settling_h) <= 1.0f) {
                st->stable_frames++;
            } else {
                st->stable_frames = 0;
                st->height_change_s = now;
            }
            st->settling_h = clamped_h;
            bool settled = (st->stable_frames >= 2) && ((now - st->height_change_s) >= DLGSDL3_SETTLED_S);
            if (settled || ((now - st->open_time_s) >= DLGSDL3_SETTLE_LIMIT_S)) {
                st->settling = false;
            } else {
                wui_tk_imm_request_redraw_in(16);
            }
        } else {
            st->settling = false;
        }

        if (!st->settling && !st->window_shown && st->window && st->open) {
            SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "1");
            SDL_ShowWindow(st->window);
            (void)SDL_SetWindowModal(st->window, true);
            st->window_shown = true;
        }

        (void)wui_tk_imm_commit_slice(&st->ctx);
        wui_tk_imm_set_current(sc.prev_current_ctx);
        return;
    }

    wui_tk_imm_ctx *ctx = caller_ctx ? caller_ctx : sc.caller_ctx;
    if (!ctx) {
        return;
    }
    float cpos_y = wui_tk_imm_cursor_pos(ctx).y;
    float sp_y = wui_tk_imm_item_spacing(ctx).y;
    float content_bot = wui_tk_max_f(sc.card_start_y + sc.padding_y, cpos_y - sp_y);
    float measured_h = ceilf((content_bot - sc.card_start_y) + sc.padding_y + sc.title_bar_h);
    if (!sc.explicit_height && fabsf(measured_h - st->fitted_content_h) > 1.0f) {
        st->fitted_content_h = measured_h;
        wui_tk_imm_request_redraw();
    }

    wui_tk_imm_end_child(ctx);
    (void)wui_tk_imm_commit_slice(ctx);
}

void wui_tk_dialog_close(void) {
    if (g_dlg.scope_depth == 0u) {
        return;
    }
    dlgsdl3_scope *sc = &g_dlg.scopes[g_dlg.scope_depth - 1u];
    if (sc->state_index < g_dlg.state_count) {
        dlgsdl3_state *st = &g_dlg.states[sc->state_index];
        st->open = false;
        st->open_requested = false;
    }
    if (sc->io_open) {
        *sc->io_open = false;
    }
    wui_tk_imm_request_redraw();
}

bool wui_tk_dialog_is_open(wui_tk_str id) {
    ptrdiff_t idx = dlgsdl3_find_index(id);
    if (idx < 0) {
        return false;
    }
    return dlgsdl3_is_state_open(&g_dlg.states[idx], NULL);
}

bool wui_tk_dialog_is_any_open(void) {
    for (uint32_t i = 0u; i < g_dlg.state_count; i++) {
        if (dlgsdl3_is_state_open(&g_dlg.states[i], NULL)) {
            return true;
        }
    }
    return false;
}

bool wui_tk_dialog_enable_windows(
    struct SDL_Window *main_window,
    uint64_t renderer_window_flags,
    const wui_tk_dialog_window_hooks *hooks) {
    static const char *const k_drivers[4] = { "x11", "wayland", "windows", "cocoa" };
    const char *driver = SDL_GetCurrentVideoDriver();
    bool supported = false;
    if (driver) {
        for (size_t i = 0u; i < 4u; i++) {
            if (strcmp(driver, k_drivers[i]) == 0) {
                supported = true;
                break;
            }
        }
    }
    if (!supported || !main_window) {
        return false;
    }
    if (hooks) {
        g_dlg.hooks = *hooks;
    } else {
        memset(&g_dlg.hooks, 0, sizeof(g_dlg.hooks));
    }
    if (g_dlg.enabled) {
        return true;
    }
    g_dlg.main_window = main_window;
    g_dlg.renderer_flags = renderer_window_flags;
    g_dlg.driver_is_wayland = (strcmp(driver, "wayland") == 0);
    g_dlg.failed = false;
    g_dlg.enabled = true;
    return true;
}

void wui_tk_dialog_disable_windows(void) {
    if (!g_dlg.enabled) {
        return;
    }
    for (uint32_t i = 0u; i < g_dlg.state_count; i++) {
        dlgsdl3_state *st = &g_dlg.states[i];
        bool was_open = st->open;
        dlgsdl3_destroy_window_state(st);
        if (was_open) {
            st->open_requested = true;
        }
        st->open = false;
    }
    g_dlg.enabled = false;
    g_dlg.main_window = NULL;
}

bool wui_tk_dialog_windows_enabled(void) {
    return g_dlg.enabled && !g_dlg.failed;
}

bool wui_tk_dialog_window_failed(void) {
    return g_dlg.failed;
}

void wui_tk_dialog_shutdown(void) {
    wui_tk_dialog_disable_windows();
    for (uint32_t i = 0u; i < g_dlg.state_count; i++) {
        dlgsdl3_destroy_window_state(&g_dlg.states[i]);
        free(g_dlg.states[i].id);
        free(g_dlg.states[i].title);
    }
    free(g_dlg.states);
    g_dlg.states = NULL;
    g_dlg.state_count = 0u;
    g_dlg.state_cap = 0u;
    free(g_dlg.views);
    g_dlg.views = NULL;
    g_dlg.view_cap = 0u;
    g_dlg.scope_depth = 0u;
    g_dlg.open_counter = 0u;
    g_dlg.window_frame_index = 0u;
}

void wui_tk_dialog_begin_windows_frame(
    float dt_seconds,
    uint32_t now_ms,
    wui_tk_motion_preset motion_preset,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics) {
    g_dlg.window_frame_index++;
    g_dlg.last_dt_s = dt_seconds;
    g_dlg.last_now_ms = now_ms;
    g_dlg.last_motion = motion_preset;
    if (palette) g_dlg.last_palette = *palette;
    else g_dlg.last_palette = wui_tk_theme_get();
    if (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f) g_dlg.last_metrics = *metrics;
    else g_dlg.last_metrics = wui_tk_theme_metrics();

    if (!g_dlg.enabled) {
        return;
    }

    wui_tk_imm_ctx *saved = wui_tk_imm_current();
    for (uint32_t i = 0u; i < g_dlg.state_count; i++) {
        dlgsdl3_state *st = &g_dlg.states[i];
        if (st->window && (!st->open || !st->drawn_in_window_frame)) {
            st->open = false;
            dlgsdl3_destroy_window_state(st);
            continue;
        }
        st->drawn_in_window_frame = false;
        if (st->open && st->window && st->ctx.impl) {
            wui_tk_vec2f lsz = wui_tk_imm_display_size(&st->ctx);
            float dpr = st->last_dpr > 0.0f ? st->last_dpr : 1.0f;
            wui_tk_host_sdl3_update_display_scale(st->window, &st->ctx, &lsz, &dpr);
            st->last_dpr = dpr;
            wui_tk_imm_set_palette(&st->ctx, &g_dlg.last_palette);
            wui_tk_imm_set_metrics(&st->ctx, &g_dlg.last_metrics);
            wui_tk_imm_set_motion_preset(&st->ctx, motion_preset);

            wui_tk_imm_input inp = {0};
            wui_tk_host_sdl3_begin_frame(&st->input_state, st->window, now_ms, &inp);
            inp.dt_seconds = dt_seconds;
            (void)wui_tk_imm_begin_frame(
                &st->ctx, &st->scene, wui_tk_rect2f_make(0.0f, 0.0f, lsz.x, lsz.y), &inp);
        }
    }
    wui_tk_imm_set_current(saved);
}

typedef struct dlgsdl3_sort_entry {
    dlgsdl3_state *st;
} dlgsdl3_sort_entry;

static int dlgsdl3_cmp_order(const void *a, const void *b) {
    const dlgsdl3_sort_entry *ea = (const dlgsdl3_sort_entry *)a;
    const dlgsdl3_sort_entry *eb = (const dlgsdl3_sort_entry *)b;
    if (ea->st->open_order < eb->st->open_order) return -1;
    if (ea->st->open_order > eb->st->open_order) return 1;
    return 0;
}

void wui_tk_dialog_end_windows_frame(
    const wui_tk_dialog_scene_view **out_views,
    size_t *out_count) {
    if (out_views) *out_views = NULL;
    if (out_count) *out_count = 0u;
    if (!g_dlg.enabled) {
        return;
    }

    wui_tk_imm_ctx *saved = wui_tk_imm_current();
    dlgsdl3_sort_entry *live = g_dlg.state_count > 0u
        ? (dlgsdl3_sort_entry *)calloc(g_dlg.state_count, sizeof(*live))
        : NULL;
    uint32_t live_count = 0u;

    for (uint32_t i = 0u; i < g_dlg.state_count; i++) {
        dlgsdl3_state *st = &g_dlg.states[i];
        if (!st->window || !st->ctx.impl) {
            continue;
        }
        if (!st->open || !st->drawn_in_window_frame) {
            st->open = false;
            continue;
        }
        wui_tk_imm_set_current(&st->ctx);
        (void)wui_tk_imm_end_frame(&st->ctx);
        wui_tk_host_sdl3_apply_cursor(&st->input_state, wui_tk_imm_cursor(&st->ctx));
        wui_tk_host_sdl3_end_frame(&st->input_state);
        if (st->window_shown && live) {
            live[live_count++].st = st;
        }
    }

    if (live_count > 1u) {
        qsort(live, live_count, sizeof(*live), dlgsdl3_cmp_order);
    }
    if (live_count > 0u && WUI_TK_GROW(g_dlg.views, g_dlg.view_cap, live_count)) {
        for (uint32_t i = 0u; i < live_count; i++) {
            dlgsdl3_state *st = live[i].st;
            wui_tk_dialog_scene_view *v = &g_dlg.views[i];
            v->viewport_id = st->viewport_id;
            v->window = st->window;
            v->scene = &st->scene;
            v->clear_color = wui_tk_imm_palette(&st->ctx).surface_raised;
            v->dpr = st->last_dpr > 0.0f ? st->last_dpr : 1.0f;
        }
        if (out_views) *out_views = g_dlg.views;
        if (out_count) *out_count = live_count;
    }

    free(live);
    wui_tk_imm_set_current(saved);
}

bool wui_tk_dialog_filter_event(const union SDL_Event *event) {
    if (!g_dlg.enabled || !event) {
        return false;
    }
    SDL_WindowID wid = dlgsdl3_blockable_window(event);
    if (wid == 0u) {
        if (event->type == SDL_EVENT_MOUSE_BUTTON_UP) wid = event->button.windowID;
        else if (event->type == SDL_EVENT_KEY_UP) wid = event->key.windowID;
        else if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
                 event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE ||
                 event->type == SDL_EVENT_WINDOW_RESIZED ||
                 event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            wid = event->window.windowID;
        }
    }

    dlgsdl3_state *top = dlgsdl3_find_top_window(UINT64_MAX);
    dlgsdl3_state *target = dlgsdl3_find_by_window_id(wid);
    if (target) {
        if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            target->close_requested = true;
            wui_tk_imm_request_redraw();
            return true;
        }
        if (top && target != top && dlgsdl3_blockable_window(event) != 0u) {
            if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && top->window) {
                SDL_RaiseWindow(top->window);
            }
            return true;
        }
        (void)wui_tk_host_sdl3_push_event(&target->input_state, event);
        wui_tk_imm_request_redraw();
        return true;
    }

    if (!top) {
        return false;
    }
    SDL_WindowID blockable = dlgsdl3_blockable_window(event);
    if (blockable == 0u) {
        return false;
    }
    if (g_dlg.main_window && blockable == SDL_GetWindowID(g_dlg.main_window)) {
        if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && top->window) {
            SDL_RaiseWindow(top->window);
        }
        return true;
    }
    return false;
}

wui_tk_ui_viewport_info wui_tk_dialog_input_viewport(
    struct SDL_Window *main_window,
    const wui_tk_imm_ctx *fallback_ctx) {
    if (wui_tk_dialog_windows_enabled()) {
        dlgsdl3_state *top = dlgsdl3_find_top_window(UINT64_MAX);
        if (top && top->window && top->window_shown) {
            int x = 0, y = 0, w = 0, h = 0;
            SDL_GetWindowPosition(top->window, &x, &y);
            SDL_GetWindowSize(top->window, &w, &h);
            wui_tk_ui_viewport_info out = {
                top->viewport_id, top->window,
                wui_tk_vec2f_make((float)x, (float)y),
                wui_tk_vec2f_make((float)w, (float)h)
            };
            return out;
        }
    }

    SDL_Window *win = main_window ? main_window : g_dlg.main_window;
    wui_tk_ui_viewport_info info = {0};
    info.viewport_id = 1u;
    info.window = win;
    if (win) {
        int x = 0, y = 0, w = 0, h = 0;
        SDL_GetWindowPosition(win, &x, &y);
        SDL_GetWindowSize(win, &w, &h);
        info.pos = wui_tk_vec2f_make((float)x, (float)y);
        info.size = wui_tk_vec2f_make((float)w, (float)h);
    } else {
        const wui_tk_imm_ctx *ctx = fallback_ctx ? fallback_ctx : wui_tk_imm_current();
        if (ctx) {
            info.viewport_id = wui_tk_imm_viewport_id(ctx);
            info.size = wui_tk_imm_display_size(ctx);
        }
    }
    return info;
}

wui_tk_imm_ctx *wui_tk_dialog_active_context(void) {
    if (!wui_tk_dialog_windows_enabled()) {
        return NULL;
    }
    dlgsdl3_state *top = dlgsdl3_find_top_window(UINT64_MAX);
    if (top && top->window && top->window_shown && top->ctx.impl) {
        return &top->ctx;
    }
    return NULL;
}

struct SDL_Window *wui_tk_dialog_parent_window(struct SDL_Window *window) {
    if (!wui_tk_dialog_windows_enabled()) {
        return window;
    }
    dlgsdl3_state *top = dlgsdl3_find_top_window(UINT64_MAX);
    if (top && top->window && top->window_shown) {
        return top->window;
    }
    return window;
}
