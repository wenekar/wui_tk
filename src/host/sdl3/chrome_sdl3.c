/* SDL3 custom title-bar window chrome: hit test, double-click maximize, and OS control buttons. */

#include "wui_tk/host_sdl3.h"

#include "base/grow.h"

#include <SDL3/SDL.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const float WCSDL3_RESIZE_BORDER = 5.0f;
static const float WCSDL3_WIN_CTRL_WIDTH = 46.0f;
static const float WCSDL3_MAC_DIAMETER = 12.0f;
static const float WCSDL3_MAC_GAP = 8.0f;
static const float WCSDL3_MAC_EDGE_PAD = 14.0f;
static const float WCSDL3_GTK_DIAMETER = 24.0f;
static const float WCSDL3_GTK_GAP = 8.0f;
static const float WCSDL3_GTK_EDGE_PAD = 10.0f;
static const float WCSDL3_QT_DIAMETER = 22.0f;
static const float WCSDL3_QT_GAP = 8.0f;
static const float WCSDL3_QT_EDGE_PAD = 12.0f;
static const double WCSDL3_TOOLTIP_DELAY_S = 0.6;

struct wui_tk_window_chrome_impl {
    SDL_Window *window;
    SDL_WindowID window_id;
    bool custom;
    wui_tk_window_decoration_layout layout;
    bool detect_double_click;
    uint64_t double_click_time_ms;
    float double_click_radius;

    wui_tk_chrome_rect *pending;
    uint32_t pending_count;
    uint32_t pending_cap;
    float pending_title_bar_h;

    SDL_Mutex *mutex;
    wui_tk_chrome_rect *interactive;
    uint32_t interactive_count;
    uint32_t interactive_cap;
    float title_bar_h;
    float resize_border;
    bool draggable;
    wui_tk_window_hit_area last_area;
    float last_x;
    float last_y;

    uint64_t last_press_ticks;
    float last_press_x;
    float last_press_y;
    int32_t pressed_control;
    int32_t hovered_control;
    double hover_start_s;
};

static SDL_HitTestResult wcsdl3_to_sdl_hit(wui_tk_window_hit_area area) {
    switch (area) {
        case WUI_TK_HIT_DRAGGABLE: return SDL_HITTEST_DRAGGABLE;
        case WUI_TK_HIT_RESIZE_TOP_LEFT: return SDL_HITTEST_RESIZE_TOPLEFT;
        case WUI_TK_HIT_RESIZE_TOP: return SDL_HITTEST_RESIZE_TOP;
        case WUI_TK_HIT_RESIZE_TOP_RIGHT: return SDL_HITTEST_RESIZE_TOPRIGHT;
        case WUI_TK_HIT_RESIZE_RIGHT: return SDL_HITTEST_RESIZE_RIGHT;
        case WUI_TK_HIT_RESIZE_BOTTOM_RIGHT: return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
        case WUI_TK_HIT_RESIZE_BOTTOM: return SDL_HITTEST_RESIZE_BOTTOM;
        case WUI_TK_HIT_RESIZE_BOTTOM_LEFT: return SDL_HITTEST_RESIZE_BOTTOMLEFT;
        case WUI_TK_HIT_RESIZE_LEFT: return SDL_HITTEST_RESIZE_LEFT;
        case WUI_TK_HIT_NORMAL:
        default:
            return SDL_HITTEST_NORMAL;
    }
}

static SDL_HitTestResult SDLCALL wcsdl3_hit_test_cb(SDL_Window *win, const SDL_Point *area, void *data) {
    (void)win;
    if (!area || !data) {
        return SDL_HITTEST_NORMAL;
    }
    wui_tk_window_chrome tmp = { (struct wui_tk_window_chrome_impl *)data };
    return wcsdl3_to_sdl_hit(wui_tk_window_chrome_hit_test(&tmp, (float)area->x, (float)area->y));
}

static int wcsdl3_read_int_hint(const char *name, int fallback) {
    const char *v = SDL_GetHint(name);
    if (!v || !*v) {
        return fallback;
    }
    char *end = NULL;
    long parsed = strtol(v, &end, 10);
    return (end != v && *end == '\0' && parsed > 0l && parsed <= 60000l) ? (int)parsed : fallback;
}

static float wcsdl3_roundf(float v) {
    return floorf(v + 0.5f);
}

static float wcsdl3_snap_center(float v) {
    return floorf(v) + 0.5f;
}

static void wcsdl3_draw_cross(
    wui_tk_imm_ctx *imm, float cx, float cy, float half, wui_tk_color col, float thick) {
    (void)wui_tk_imm_add_line(
        imm, wui_tk_vec2f_make(cx - half, cy - half),
        wui_tk_vec2f_make(cx + half, cy + half), col, thick);
    (void)wui_tk_imm_add_line(
        imm, wui_tk_vec2f_make(cx - half, cy + half),
        wui_tk_vec2f_make(cx + half, cy - half), col, thick);
}

static void wcsdl3_draw_restore_squares(
    wui_tk_imm_ctx *imm, float cx, float cy, float half, float offset, wui_tk_color col, float thick) {
    float rx0 = cx - half;
    float ry0 = cy - half + offset;
    float rw = (cx + half - offset) - rx0;
    float rh = (cy + half) - ry0;
    (void)wui_tk_imm_add_solid_rect(
        imm, wui_tk_rect2f_make(rx0, ry0, rw, rh), wui_tk_rgba(0u, 0u, 0u, 0u),
        0.0f, col, thick, WUI_TK_CORNER_NONE);
    (void)wui_tk_imm_add_line(
        imm, wui_tk_vec2f_make(cx - half + offset, cy - half + offset),
        wui_tk_vec2f_make(cx - half + offset, cy - half), col, thick);
    (void)wui_tk_imm_add_line(
        imm, wui_tk_vec2f_make(cx - half + offset, cy - half),
        wui_tk_vec2f_make(cx + half, cy - half), col, thick);
    (void)wui_tk_imm_add_line(
        imm, wui_tk_vec2f_make(cx + half, cy - half),
        wui_tk_vec2f_make(cx + half, cy + half - offset), col, thick);
    (void)wui_tk_imm_add_line(
        imm, wui_tk_vec2f_make(cx + half, cy + half - offset),
        wui_tk_vec2f_make(cx + half - offset, cy + half - offset), col, thick);
}

static void wcsdl3_draw_windows_btn(
    wui_tk_imm_ctx *imm, const wui_tk_palette *pal, float scale,
    wui_tk_window_control ctrl, wui_tk_vec2f bmin, wui_tk_vec2f bmax,
    bool over, bool pressed, bool maximized, bool focused) {
    wui_tk_color bg = wui_tk_rgba(0u, 0u, 0u, 0u);
    wui_tk_color fg = focused ? pal->text_secondary : pal->text_muted;
    if (ctrl == WUI_TK_WIN_CTRL_CLOSE && (over || pressed)) {
        bg = pressed ? pal->window_close_active : pal->window_close_hover;
        fg = wui_tk_rgba(255u, 255u, 255u, 255u);
    } else if (pressed) {
        bg = pal->surface_raised;
        fg = pal->text_primary;
    } else if (over) {
        bg = pal->surface_hover;
        fg = pal->text_primary;
    }
    if (bg.a != 0u) {
        (void)wui_tk_imm_add_solid_rect(
            imm, wui_tk_rect2f_make(bmin.x, bmin.y, bmax.x - bmin.x, bmax.y - bmin.y),
            bg, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
    }

    float glyph = wcsdl3_roundf(10.0f * scale);
    float thick = wui_tk_max_f(1.0f, wcsdl3_roundf(scale));
    float cx = wcsdl3_snap_center((bmin.x + bmax.x) * 0.5f);
    float cy = wcsdl3_snap_center((bmin.y + bmax.y) * 0.5f);
    float half = glyph * 0.5f;
    switch (ctrl) {
        case WUI_TK_WIN_CTRL_MINIMIZE:
            (void)wui_tk_imm_add_line(
                imm, wui_tk_vec2f_make(cx - half, cy), wui_tk_vec2f_make(cx + half, cy), fg, thick);
            break;
        case WUI_TK_WIN_CTRL_MAXIMIZE:
            if (maximized) {
                wcsdl3_draw_restore_squares(imm, cx, cy, half, wcsdl3_roundf(glyph * 0.2f), fg, thick);
            } else {
                (void)wui_tk_imm_add_solid_rect(
                    imm, wui_tk_rect2f_make(cx - half, cy - half, glyph, glyph),
                    wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, fg, thick, WUI_TK_CORNER_NONE);
            }
            break;
        case WUI_TK_WIN_CTRL_CLOSE:
            wcsdl3_draw_cross(imm, cx, cy, half, fg, thick);
            break;
    }
}

static void wcsdl3_draw_macos_btn(
    wui_tk_imm_ctx *imm, float scale,
    wui_tk_window_control ctrl, float cx, float cy, float radius,
    bool group_hovered, bool pressed, bool maximized, bool focused) {
    wui_tk_color fill = wui_tk_rgba(78u, 80u, 84u, 255u);
    wui_tk_color fg = wui_tk_rgba(30u, 30u, 32u, 220u);
    if (focused || group_hovered) {
        switch (ctrl) {
            case WUI_TK_WIN_CTRL_CLOSE:
                fill = pressed ? wui_tk_rgba(224u, 68u, 62u, 255u) : wui_tk_rgba(255u, 95u, 87u, 255u);
                fg = wui_tk_rgba(77u, 0u, 0u, 225u);
                break;
            case WUI_TK_WIN_CTRL_MINIMIZE:
                fill = pressed ? wui_tk_rgba(223u, 161u, 35u, 255u) : wui_tk_rgba(255u, 189u, 46u, 255u);
                fg = wui_tk_rgba(153u, 87u, 0u, 225u);
                break;
            case WUI_TK_WIN_CTRL_MAXIMIZE:
                fill = pressed ? wui_tk_rgba(26u, 171u, 41u, 255u) : wui_tk_rgba(40u, 200u, 64u, 255u);
                fg = wui_tk_rgba(0u, 101u, 0u, 225u);
                break;
        }
    }
    (void)wui_tk_imm_add_solid_rect(
        imm, wui_tk_rect2f_make(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f),
        fill, radius, wui_tk_rgba(0u, 0u, 0u, 64u), 1.0f, WUI_TK_CORNER_ALL);
    if (!group_hovered) {
        return;
    }

    float thick = wui_tk_max_f(1.2f, 1.25f * scale);
    switch (ctrl) {
        case WUI_TK_WIN_CTRL_CLOSE:
            wcsdl3_draw_cross(imm, cx, cy, radius * 0.44f, fg, thick);
            break;
        case WUI_TK_WIN_CTRL_MINIMIZE:
            (void)wui_tk_imm_add_line(
                imm, wui_tk_vec2f_make(cx - radius * 0.52f, cy),
                wui_tk_vec2f_make(cx + radius * 0.52f, cy), fg, thick);
            break;
        case WUI_TK_WIN_CTRL_MAXIMIZE: {
            float d = radius * 0.46f;
            if (maximized) {
                (void)wui_tk_imm_add_chevron(
                    imm, 0u, wui_tk_vec2f_make(cx + d * 0.45f, cy - d * 0.45f),
                    radius * 0.7f, 135.0f, fg, thick);
                (void)wui_tk_imm_add_chevron(
                    imm, 0u, wui_tk_vec2f_make(cx - d * 0.45f, cy + d * 0.45f),
                    radius * 0.7f, -45.0f, fg, thick);
            } else {
                (void)wui_tk_imm_add_chevron(
                    imm, 0u, wui_tk_vec2f_make(cx + d * 0.4f, cy - d * 0.4f),
                    radius * 0.7f, -45.0f, fg, thick);
                (void)wui_tk_imm_add_chevron(
                    imm, 0u, wui_tk_vec2f_make(cx - d * 0.4f, cy + d * 0.4f),
                    radius * 0.7f, 135.0f, fg, thick);
            }
            break;
        }
    }
}

static void wcsdl3_draw_gtk_btn(
    wui_tk_imm_ctx *imm, const wui_tk_palette *pal, float scale,
    wui_tk_window_control ctrl, float cx, float cy, float radius,
    bool over, bool pressed, bool maximized, bool focused) {
    wui_tk_color fill = focused ? wui_tk_rgba(255u, 255u, 255u, 18u) : wui_tk_rgba(255u, 255u, 255u, 10u);
    wui_tk_color fg = focused ? pal->text_primary : pal->text_muted;
    if (pressed) {
        fill = wui_tk_rgba(255u, 255u, 255u, 58u);
        fg = pal->text_primary;
    } else if (over) {
        fill = wui_tk_rgba(255u, 255u, 255u, 36u);
        fg = pal->text_primary;
    }
    (void)wui_tk_imm_add_solid_rect(
        imm, wui_tk_rect2f_make(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f),
        fill, radius, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);

    float half = wcsdl3_roundf(4.0f * scale);
    float thick = wui_tk_max_f(1.25f, 1.4f * scale);
    float px = wcsdl3_snap_center(cx);
    float py = wcsdl3_snap_center(cy);
    switch (ctrl) {
        case WUI_TK_WIN_CTRL_MINIMIZE: {
            float bar_y = wcsdl3_snap_center(cy + 2.0f * scale);
            (void)wui_tk_imm_add_line(
                imm, wui_tk_vec2f_make(px - half, bar_y), wui_tk_vec2f_make(px + half, bar_y), fg, thick);
            break;
        }
        case WUI_TK_WIN_CTRL_MAXIMIZE:
            if (maximized) {
                wcsdl3_draw_restore_squares(imm, px, py, half, wcsdl3_roundf(2.0f * scale), fg, thick);
            } else {
                (void)wui_tk_imm_add_solid_rect(
                    imm, wui_tk_rect2f_make(px - half, py - half, half * 2.0f, half * 2.0f),
                    wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, fg, thick, WUI_TK_CORNER_NONE);
            }
            break;
        case WUI_TK_WIN_CTRL_CLOSE:
            wcsdl3_draw_cross(imm, px, py, half, fg, thick);
            break;
    }
}

static void wcsdl3_draw_qt_btn(
    wui_tk_imm_ctx *imm, const wui_tk_palette *pal, float scale,
    wui_tk_window_control ctrl, float cx, float cy, float radius,
    bool over, bool pressed, bool maximized, bool focused) {
    wui_tk_color fill = wui_tk_rgba(0u, 0u, 0u, 0u);
    wui_tk_color fg = focused ? pal->text_primary : pal->text_muted;
    if (ctrl == WUI_TK_WIN_CTRL_CLOSE && (over || pressed)) {
        fill = pressed ? wui_tk_rgba(180u, 48u, 62u, 255u) : wui_tk_rgba(218u, 68u, 83u, 255u);
        fg = wui_tk_rgba(255u, 255u, 255u, 255u);
    } else if (pressed) {
        fill = wui_tk_rgba(189u, 195u, 199u, 255u);
        fg = wui_tk_rgba(30u, 30u, 31u, 255u);
    } else if (over) {
        fill = wui_tk_rgba(239u, 240u, 241u, 255u);
        fg = wui_tk_rgba(30u, 30u, 31u, 255u);
    }
    if (fill.a != 0u) {
        (void)wui_tk_imm_add_solid_rect(
            imm, wui_tk_rect2f_make(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f),
            fill, radius, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    }

    float half = 4.5f * scale;
    float thick = wui_tk_max_f(1.25f, 1.45f * scale);
    switch (ctrl) {
        case WUI_TK_WIN_CTRL_MINIMIZE:
            (void)wui_tk_imm_add_chevron(imm, 0u, wui_tk_vec2f_make(cx, cy), half * 2.0f, 90.0f, fg, thick);
            break;
        case WUI_TK_WIN_CTRL_MAXIMIZE:
            if (maximized) {
                (void)wui_tk_imm_add_line(imm, wui_tk_vec2f_make(cx, cy - half), wui_tk_vec2f_make(cx + half, cy), fg, thick);
                (void)wui_tk_imm_add_line(imm, wui_tk_vec2f_make(cx + half, cy), wui_tk_vec2f_make(cx, cy + half), fg, thick);
                (void)wui_tk_imm_add_line(imm, wui_tk_vec2f_make(cx, cy + half), wui_tk_vec2f_make(cx - half, cy), fg, thick);
                (void)wui_tk_imm_add_line(imm, wui_tk_vec2f_make(cx - half, cy), wui_tk_vec2f_make(cx, cy - half), fg, thick);
            } else {
                (void)wui_tk_imm_add_chevron(imm, 0u, wui_tk_vec2f_make(cx, cy), half * 2.0f, -90.0f, fg, thick);
            }
            break;
        case WUI_TK_WIN_CTRL_CLOSE:
            wcsdl3_draw_cross(imm, cx, cy, 3.75f * scale, fg, thick);
            break;
    }
}

wui_tk_status wui_tk_window_chrome_init(
    wui_tk_window_chrome *wc,
    struct SDL_Window *window,
    bool custom_decorations,
    const wui_tk_window_decoration_layout *optional_layout) {
    if (!wc) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (wc->impl) {
        wui_tk_window_chrome_destroy(wc);
    }
    struct wui_tk_window_chrome_impl *im =
        (struct wui_tk_window_chrome_impl *)calloc(1u, sizeof(*im));
    if (!im) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    im->window = window;
    im->window_id = window ? SDL_GetWindowID(window) : 0u;
    im->layout = optional_layout ? *optional_layout : wui_tk_chrome_detect_layout();
    im->draggable = true;
    im->last_area = WUI_TK_HIT_NORMAL;
    im->pressed_control = -1;
    im->hovered_control = -1;
    im->double_click_time_ms = 500u;
    im->double_click_radius = 32.0f;
    im->mutex = SDL_CreateMutex();
    if (!im->mutex) {
        free(im);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    if (window && custom_decorations) {
        if (!SDL_SetWindowHitTest(window, wcsdl3_hit_test_cb, im)) {
            SDL_SetWindowBordered(window, true);
        } else {
            im->custom = true;
            const char *driver = SDL_GetCurrentVideoDriver();
            im->detect_double_click = driver && strcmp(driver, "x11") == 0;
            im->double_click_time_ms = (uint64_t)wcsdl3_read_int_hint(SDL_HINT_MOUSE_DOUBLE_CLICK_TIME, 500);
            im->double_click_radius = (float)wcsdl3_read_int_hint(SDL_HINT_MOUSE_DOUBLE_CLICK_RADIUS, 32);
        }
    }

    wc->impl = im;
    return WUI_TK_OK;
}

void wui_tk_window_chrome_destroy(wui_tk_window_chrome *wc) {
    if (!wc || !wc->impl) {
        return;
    }
    struct wui_tk_window_chrome_impl *im = wc->impl;
    if (im->custom && im->window) {
        SDL_SetWindowHitTest(im->window, NULL, NULL);
    }
    if (im->mutex) {
        SDL_DestroyMutex(im->mutex);
    }
    free(im->pending);
    free(im->interactive);
    free(im);
    wc->impl = NULL;
}

bool wui_tk_window_chrome_is_custom(const wui_tk_window_chrome *wc) {
    return wc && wc->impl && wc->impl->custom;
}

wui_tk_window_decoration_layout wui_tk_window_chrome_layout(const wui_tk_window_chrome *wc) {
    if (!wc || !wc->impl) {
        return wui_tk_chrome_resolve_layout(wui_tk_chrome_current_platform(), NULL);
    }
    return wc->impl->layout;
}

bool wui_tk_window_chrome_controls_on_left(const wui_tk_window_chrome *wc) {
    return wc && wc->impl && wc->impl->custom && wc->impl->layout.on_left != 0u;
}

void wui_tk_window_chrome_begin_frame(wui_tk_window_chrome *wc, float title_bar_height) {
    if (!wc || !wc->impl) {
        return;
    }
    wc->impl->pending_count = 0u;
    wc->impl->pending_title_bar_h = title_bar_height;
}

void wui_tk_window_chrome_add_interactive_item(wui_tk_window_chrome *wc, const wui_tk_imm_ctx *imm) {
    if (!wc || !wc->impl || !imm) {
        return;
    }
    wui_tk_rect2f r = wui_tk_imm_last_item_rect(imm);
    wui_tk_window_chrome_add_interactive_rect(
        wc,
        wui_tk_vec2f_make(r.x, r.y),
        wui_tk_vec2f_make(r.x + r.width, r.y + r.height));
}

void wui_tk_window_chrome_add_interactive_rect(wui_tk_window_chrome *wc, wui_tk_vec2f min, wui_tk_vec2f max) {
    if (!wc || !wc->impl || !wc->impl->custom) {
        return;
    }
    struct wui_tk_window_chrome_impl *im = wc->impl;
    if (!WUI_TK_GROW(im->pending, im->pending_cap, im->pending_count + 1u)) {
        return;
    }
    im->pending[im->pending_count].min_x = min.x;
    im->pending[im->pending_count].min_y = min.y;
    im->pending[im->pending_count].max_x = max.x;
    im->pending[im->pending_count].max_y = max.y;
    im->pending_count++;
}

void wui_tk_window_chrome_end_frame(wui_tk_window_chrome *wc, bool draggable, float ui_scale) {
    if (!wc || !wc->impl || !wc->impl->custom) {
        return;
    }
    struct wui_tk_window_chrome_impl *im = wc->impl;
    float s = ui_scale > 0.0f ? ui_scale : wui_tk_theme_scale();
    if (s <= 0.0f) s = 1.0f;
    float border = WCSDL3_RESIZE_BORDER * s;

    SDL_LockMutex(im->mutex);
    wui_tk_chrome_rect *tmp_arr = im->interactive;
    uint32_t tmp_cap = im->interactive_cap;
    im->interactive = im->pending;
    im->interactive_count = im->pending_count;
    im->interactive_cap = im->pending_cap;
    im->pending = tmp_arr;
    im->pending_count = 0u;
    im->pending_cap = tmp_cap;
    im->title_bar_h = im->pending_title_bar_h;
    im->draggable = draggable;
    im->resize_border = border;
    SDL_UnlockMutex(im->mutex);
}

wui_tk_window_hit_area wui_tk_window_chrome_hit_test(wui_tk_window_chrome *wc, float x, float y) {
    if (!wc || !wc->impl || !wc->impl->window) {
        return WUI_TK_HIT_NORMAL;
    }
    struct wui_tk_window_chrome_impl *im = wc->impl;
    int width = 0;
    int height = 0;
    SDL_GetWindowSize(im->window, &width, &height);
    SDL_WindowFlags flags = SDL_GetWindowFlags(im->window);
    bool fullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
    bool resizable = !fullscreen && (flags & SDL_WINDOW_MAXIMIZED) == 0;

    SDL_LockMutex(im->mutex);
    wui_tk_window_hit_test_input in = {0};
    in.width = (float)width;
    in.height = (float)height;
    in.title_bar_height = im->title_bar_h;
    in.resize_border = resizable ? im->resize_border : 0.0f;
    in.title_bar_draggable = (im->draggable && !fullscreen) ? 1u : 0u;
    in.interactive = im->interactive;
    in.interactive_count = im->interactive_count;
    wui_tk_window_hit_area area = wui_tk_chrome_compute_hit_area(&in, x, y);
    im->last_area = area;
    im->last_x = x;
    im->last_y = y;
    SDL_UnlockMutex(im->mutex);
    return area;
}

float wui_tk_window_chrome_controls_width(const wui_tk_window_chrome *wc, float ui_scale) {
    if (!wc || !wc->impl || !wc->impl->custom) {
        return 0.0f;
    }
    float s = ui_scale > 0.0f ? ui_scale : wui_tk_theme_scale();
    if (s <= 0.0f) s = 1.0f;
    return wc->impl->layout.width * s;
}

bool wui_tk_window_chrome_draw_controls(
    wui_tk_window_chrome *wc,
    wui_tk_imm_ctx *imm,
    wui_tk_vec2f origin,
    float height,
    wui_tk_str minimize_tooltip,
    wui_tk_str maximize_tooltip,
    wui_tk_str restore_tooltip,
    wui_tk_str close_tooltip) {
    if (!wc || !wc->impl || !wc->impl->custom || !imm) {
        return false;
    }
    struct wui_tk_window_chrome_impl *im = wc->impl;
    wui_tk_metrics metrics = wui_tk_imm_metrics(imm);
    wui_tk_palette pal = wui_tk_imm_palette(imm);
    float s = metrics.scale > 0.0f ? metrics.scale : 1.0f;
    const wui_tk_imm_input *input = wui_tk_imm_input_state(imm);
    wui_tk_vec2f mouse = input ? input->mouse_pos : wui_tk_vec2f_make(-10000.0f, -10000.0f);
    bool left_clicked = input && input->mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u;
    bool left_down = input && input->mouse_down[WUI_TK_MOUSE_LEFT] != 0u;
    bool left_released = input && input->mouse_released[WUI_TK_MOUSE_LEFT] != 0u;

    SDL_WindowFlags flags = im->window ? SDL_GetWindowFlags(im->window) : 0;
    bool maximized = (flags & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN)) != 0;
    bool focused = !im->window || (flags & SDL_WINDOW_INPUT_FOCUS) != 0;
    bool close_clicked = false;
    int32_t hovered = -1;

    struct {
        wui_tk_window_control control;
        wui_tk_vec2f bmin;
        wui_tk_vec2f bmax;
        float cx;
        float cy;
        float radius;
        bool over;
        bool pressed;
    } slots[3];
    memset(slots, 0, sizeof(slots));

    wui_tk_window_decoration_style style = (wui_tk_window_decoration_style)im->layout.style;
    if (style == WUI_TK_DECOR_WINDOWS) {
        float bw = WCSDL3_WIN_CTRL_WIDTH * s;
        for (size_t i = 0u; i < 3u; i++) {
            slots[i].control = (wui_tk_window_control)im->layout.order[i];
            slots[i].bmin = wui_tk_vec2f_make(origin.x + bw * (float)i, origin.y);
            slots[i].bmax = wui_tk_vec2f_make(slots[i].bmin.x + bw, origin.y + height);
        }
    } else {
        float diameter = WCSDL3_GTK_DIAMETER * s;
        float gap = WCSDL3_GTK_GAP * s;
        float edge_pad = WCSDL3_GTK_EDGE_PAD * s;
        float hit_pad = 2.0f * s;
        if (style == WUI_TK_DECOR_MACOS) {
            diameter = WCSDL3_MAC_DIAMETER * s;
            gap = WCSDL3_MAC_GAP * s;
            edge_pad = WCSDL3_MAC_EDGE_PAD * s;
            hit_pad = 4.0f * s;
        } else if (style == WUI_TK_DECOR_QT) {
            diameter = WCSDL3_QT_DIAMETER * s;
            gap = WCSDL3_QT_GAP * s;
            edge_pad = WCSDL3_QT_EDGE_PAD * s;
            hit_pad = 3.0f * s;
        }
        float radius = diameter * 0.5f;
        float step = diameter + gap;
        float first_cx = origin.x + (im->layout.on_left != 0u ? edge_pad : 0.0f) + radius;
        float cy = origin.y + height * 0.5f;
        for (size_t i = 0u; i < 3u; i++) {
            float cx = first_cx + step * (float)i;
            slots[i].control = (wui_tk_window_control)im->layout.order[i];
            slots[i].cx = cx;
            slots[i].cy = cy;
            slots[i].radius = radius;
            slots[i].bmin = wui_tk_vec2f_make(cx - radius - hit_pad, cy - radius - hit_pad);
            slots[i].bmax = wui_tk_vec2f_make(cx + radius + hit_pad, cy + radius + hit_pad);
        }
    }

    for (size_t i = 0u; i < 3u; i++) {
        wui_tk_window_chrome_add_interactive_rect(wc, slots[i].bmin, slots[i].bmax);
        wui_tk_rect2f hr = wui_tk_rect2f_make(
            slots[i].bmin.x, slots[i].bmin.y,
            slots[i].bmax.x - slots[i].bmin.x, slots[i].bmax.y - slots[i].bmin.y);
        slots[i].over = wui_tk_rect2f_contains(hr, mouse);
        if (slots[i].over) {
            hovered = (int32_t)slots[i].control;
        }
        if (slots[i].over && left_clicked) {
            im->pressed_control = (int32_t)slots[i].control;
        }
        slots[i].pressed = (im->pressed_control == (int32_t)slots[i].control) && slots[i].over && left_down;
    }

    bool group_hovered = hovered >= 0;
    for (size_t i = 0u; i < 3u; i++) {
        switch (style) {
            case WUI_TK_DECOR_WINDOWS:
                wcsdl3_draw_windows_btn(
                    imm, &pal, s, slots[i].control, slots[i].bmin, slots[i].bmax,
                    slots[i].over, slots[i].pressed, maximized, focused);
                break;
            case WUI_TK_DECOR_MACOS:
                wcsdl3_draw_macos_btn(
                    imm, s, slots[i].control, slots[i].cx, slots[i].cy, slots[i].radius,
                    group_hovered, slots[i].pressed, maximized, focused);
                break;
            case WUI_TK_DECOR_GTK:
                wcsdl3_draw_gtk_btn(
                    imm, &pal, s, slots[i].control, slots[i].cx, slots[i].cy, slots[i].radius,
                    slots[i].over, slots[i].pressed, maximized, focused);
                break;
            case WUI_TK_DECOR_QT:
                wcsdl3_draw_qt_btn(
                    imm, &pal, s, slots[i].control, slots[i].cx, slots[i].cy, slots[i].radius,
                    slots[i].over, slots[i].pressed, maximized, focused);
                break;
        }

        if (im->pressed_control == (int32_t)slots[i].control && slots[i].over && left_released) {
            switch (slots[i].control) {
                case WUI_TK_WIN_CTRL_MINIMIZE:
                    if (im->window) SDL_MinimizeWindow(im->window);
                    break;
                case WUI_TK_WIN_CTRL_MAXIMIZE:
                    wui_tk_window_chrome_toggle_maximized(wc);
                    break;
                case WUI_TK_WIN_CTRL_CLOSE:
                    close_clicked = true;
                    break;
            }
        }
    }

    if (!left_down) {
        im->pressed_control = -1;
    }

    double now = wui_tk_imm_time_seconds(imm);
    if (hovered != im->hovered_control) {
        im->hovered_control = hovered;
        im->hover_start_s = now;
    }
    if (hovered >= 0 && im->pressed_control < 0 && (now - im->hover_start_s) >= WCSDL3_TOOLTIP_DELAY_S) {
        wui_tk_str tip = (hovered == (int32_t)WUI_TK_WIN_CTRL_MINIMIZE)
            ? minimize_tooltip
            : (hovered == (int32_t)WUI_TK_WIN_CTRL_CLOSE
                ? close_tooltip
                : (maximized ? restore_tooltip : maximize_tooltip));
        if (!wui_tk_str_is_empty(tip)) {
            wui_tk_imm_set_tooltip(imm, tip);
        }
    }
    return close_clicked;
}

bool wui_tk_window_chrome_is_maximized(const wui_tk_window_chrome *wc) {
    return wc && wc->impl && wc->impl->window &&
        (SDL_GetWindowFlags(wc->impl->window) & SDL_WINDOW_MAXIMIZED) != 0;
}

void wui_tk_window_chrome_toggle_maximized(wui_tk_window_chrome *wc) {
    if (!wc || !wc->impl || !wc->impl->window) {
        return;
    }
    SDL_WindowFlags flags = SDL_GetWindowFlags(wc->impl->window);
    if ((flags & SDL_WINDOW_FULLSCREEN) != 0) {
        SDL_SetWindowFullscreen(wc->impl->window, false);
    } else if ((flags & SDL_WINDOW_MAXIMIZED) != 0) {
        SDL_RestoreWindow(wc->impl->window);
    } else {
        SDL_MaximizeWindow(wc->impl->window);
    }
}

bool wui_tk_window_chrome_is_fullscreen(const wui_tk_window_chrome *wc) {
    return wc && wc->impl && wc->impl->window &&
        (SDL_GetWindowFlags(wc->impl->window) & SDL_WINDOW_FULLSCREEN) != 0;
}

void wui_tk_window_chrome_toggle_fullscreen(wui_tk_window_chrome *wc) {
    if (!wc || !wc->impl || !wc->impl->window) {
        return;
    }
    SDL_SetWindowFullscreen(wc->impl->window, !wui_tk_window_chrome_is_fullscreen(wc));
}

bool wui_tk_window_chrome_has_pending_tooltip(const wui_tk_window_chrome *wc, double now_seconds) {
    if (!wc || !wc->impl) {
        return false;
    }
    const struct wui_tk_window_chrome_impl *im = wc->impl;
    return im->hovered_control >= 0 && im->pressed_control < 0 &&
        (now_seconds - im->hover_start_s) < WCSDL3_TOOLTIP_DELAY_S;
}

void wui_tk_window_chrome_process_event(wui_tk_window_chrome *wc, const union SDL_Event *event) {
    if (!wc || !wc->impl || !event) {
        return;
    }
    struct wui_tk_window_chrome_impl *im = wc->impl;
    if (!im->detect_double_click || event->type != SDL_EVENT_WINDOW_HIT_TEST ||
        event->window.windowID != im->window_id) {
        return;
    }

    SDL_LockMutex(im->mutex);
    wui_tk_window_hit_area area = im->last_area;
    float x = im->last_x;
    float y = im->last_y;
    SDL_UnlockMutex(im->mutex);

    if (area != WUI_TK_HIT_DRAGGABLE) {
        return;
    }
    uint64_t now = SDL_GetTicks();
    if (im->last_press_ticks != 0u && (now - im->last_press_ticks) <= im->double_click_time_ms &&
        hypotf(x - im->last_press_x, y - im->last_press_y) <= im->double_click_radius) {
        im->last_press_ticks = 0u;
        wui_tk_window_chrome_toggle_maximized(wc);
        return;
    }
    im->last_press_ticks = now;
    im->last_press_x = x;
    im->last_press_y = y;
}
