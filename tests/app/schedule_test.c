/* White-box tests of the application runner's frame scheduling with a fake window host that
 * commits CPU frames to a model display. The display shows a frame at the first refresh at
 * least LATCH_NS after its commit and reports it after a configurable delay. The cases cover
 * an animation whose reports arrive more than 2 refreshes after its frames start, bursts of
 * window events while a frame is outstanding, frames after idle with a withheld report, and
 * the damage that the runner passes with each CPU frame, which must contain every pixel that
 * differs from the previous committed frame. The fake host runs on the run-loop thread and
 * sleeps in real time. */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "../font/fc_pin.h"
#include "app/testing.h"
#include "font/internal.h"
#include "font/internal/shared.h"
#include "../common/session_trace.h"
#include "wui_tk/app.h"
#ifdef __linux__
#  include "../common/temp_path.h"
#  include "wui_tk/desktop.h"
#endif
#include "wui_tk/damage.h"
#include "wui_tk/font.h"
#include "wui_tk/render.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MS UINT64_C(1000000)
/* Refresh interval for MODE_WITHHELD (4 * 10 ms < 100 ms, so the runner still exercises the
 * 100 ms guard floor in src/app/app.c) and shorter interval for the other real-time modes. */
#define REFRESH_NS (10u * MS)
#define FAST_REFRESH_NS (5u * MS)
#define DAMAGE_REFRESH_NS UINT64_C(500000)
#define LATCH_NS (1u * MS)
#define GUARD_NS (100u * MS)
#define MAX_FRAMES 64u
#define DAMAGE_W 320
#define DAMAGE_H 200
/* Frame counts and failed present index for the real-time scheduling modes. */
#define LATE_REPORT_FRAMES 6u
#define EVENT_BURST_COUNT 6u
#define DAMAGE_FRAMES 12u
#define DAMAGE_FAILED_FRAME 4u

typedef enum fake_mode {
    /* Reports arrive 2.2 refreshes after each frame is shown, while the UI animates. */
    MODE_LATE_REPORTS,
    /* A window event follows 1 ms after each commit, while the UI does not animate. */
    MODE_EVENT_BURST,
    /* The display withholds the report of the second frame; window events follow at set times
     * after the commits. */
    MODE_WITHHELD,
    /* The UI animates a label and a moving block, and the host renders each frame and checks
     * the frame's damage against the pixels that differ from the previous committed frame. */
    MODE_DAMAGE,
    /* Exercises every full-repaint trigger of track_cpu_damage() and the glyph-atlas overflow
     * tracker reset in run_loop(). */
    MODE_DAMAGE_TRIGGERS,
    /* Exercises UI-thread task posts and timers while the window is suspended. */
    MODE_TASKS,
    /* Exercises idle pointer motion, cursor decoupling, duplicate-resize guard,
     * and empty-damage present skip on CPU. */
    MODE_IDLE_HOVER_AND_CURSOR,
    /* Draws from inside pump(), as a host does while the system blocks the pump. */
    MODE_BLOCKED_PUMP,
#ifdef WUI_TK_ENABLE_CELL_GRID
    /* Exercises idle pointer motion, cursor decoupling, and empty-damage present
     * skip on the GPU presentation path. */
    MODE_GPU_EMPTY_DAMAGE,
#endif
} fake_mode;

typedef struct fake_frame {
    uint64_t start;
    uint64_t target;
    uint64_t token;
    uint64_t submit;
    uint64_t presented;
    uint64_t deliver;
    bool withheld;
    bool reported;
} fake_frame;

typedef struct fake_host {
    fake_mode mode;
    wui_tk_app_window *window;
    uint64_t refresh_ns;
    uint64_t phase;
    uint64_t report_delay;
    fake_frame frames[MAX_FRAMES];
    unsigned count;
    /* Time of the next window event that the host injects, or 0 for none. */
    uint64_t event_at;
    uint64_t event_times[MAX_FRAMES];
    unsigned events;
    unsigned burst_left;
    /* Frames committed while an earlier frame waited for a report that the display does not
     * withhold. */
    unsigned overlaps;
    /* MODE_DAMAGE: present calls, frames with partial damage, frames with full damage, pixels
     * that differ outside the damage, and whether the frame after the failed present carried
     * full damage. */
    unsigned presents;
    unsigned partial;
    unsigned full;
    unsigned uncovered;
    bool full_after_failure;
    bool have_prev;
    wui_tk_label *label;
    wui_tk_widget block;
    unsigned step;
    /* MODE_DAMAGE_TRIGGERS state: scripted geometry, optional CPU image, and per-frame full
     * damage observations. */
    wui_tk_vec2i geom_size;
    wui_tk_vec2i geom_pixels;
    bool paint_cpu_image;
    uint64_t cpu_image_gen;
    bool trigger_full[20];
    bool saw_atlas_overflow;
    /* MODE_IDLE_HOVER_AND_CURSOR and MODE_GPU_EMPTY_DAMAGE state. */
    wui_tk_app *app;
    wui_tk_label *plain_a;
    wui_tk_label *plain_b;
    wui_tk_widget *empty_box;
    wui_tk_input *input;
    wui_tk_label *sel_label;
    wui_tk_button *button;
    wui_tk_cursor last_cursor;
    unsigned script_stage;
    unsigned root_prepares;
    unsigned prepares_after_dispatch;
    uint64_t tick_frame_index;
    unsigned gpu_presents;
    bool idle_done;
    /* MODE_BLOCKED_PUMP: the result of the next present, whether the UI animates, and the
     * size of the newest frame. */
    wui_tk_status present_status;
    bool animate;
    bool blocked_done;
    wui_tk_vec2i presented_size;
} fake_host;

static fake_host g_host;
static wui_tk_font_session *g_shared_fonts;
static uint32_t g_pixels[2][DAMAGE_W * DAMAGE_H];
static uint32_t g_cpu_img_px[4 * 4] = {
    0xFF2080E0u, 0xFF2080E0u, 0xFF2080E0u, 0xFF2080E0u,
    0xFF2080E0u, 0xFFE08020u, 0xFFE08020u, 0xFF2080E0u,
    0xFF2080E0u, 0xFFE08020u, 0xFFE08020u, 0xFF2080E0u,
    0xFF2080E0u, 0xFF2080E0u, 0xFF2080E0u, 0xFF2080E0u,
};

static uint64_t now_ns(void) {
    return wui_tk_time_now_ns();
}

static void sleep_until(uint64_t t) {
    uint64_t now = now_ns();
    if (t <= now) {
        return;
    }
    uint64_t d = t - now;
    struct timespec ts = {
        .tv_sec = (time_t)(d / 1000000000u),
        .tv_nsec = (long)(d % 1000000000u),
    };
    nanosleep(&ts, NULL);
}

static bool is_idle_mode(fake_mode mode) {
#ifdef WUI_TK_ENABLE_CELL_GRID
    return mode == MODE_IDLE_HOVER_AND_CURSOR || mode == MODE_GPU_EMPTY_DAMAGE;
#else
    return mode == MODE_IDLE_HOVER_AND_CURSOR;
#endif
}

static bool is_damage_mode(fake_mode mode) {
    return mode == MODE_DAMAGE || mode == MODE_DAMAGE_TRIGGERS;
}

static void deliver(fake_host *h, fake_frame *f, bool discarded) {
    const wui_tk_gpu_present_hook *hook = h->window->cpu_present;
    wui_tk_gpu_present_report report = {
        .info = {
            .token = f->token,
            .presented_ns = discarded ? 0u : f->presented,
            .received_ns = now_ns(),
            .refresh_ns = (uint32_t)h->refresh_ns,
            .flags = discarded ? WUI_TK_HOST_PRESENT_UNTRACKED
                               : WUI_TK_HOST_PRESENT_VSYNC | WUI_TK_HOST_PRESENT_FIXED_RATE,
            .discarded = discarded,
        },
        .frame_start_ns = f->start,
        .target_ns = f->target,
        .submit_ns = f->submit,
    };
    f->reported = true;
    hook->report(hook->userdata, &report);
}

static wui_tk_status fake_open(wui_tk_app_window *window, const char *title, const char *app_id,
                               wui_tk_vec2i size) {
    (void)title;
    (void)app_id;
    (void)size;
    window->state = &g_host;
    window->platform = "Fake";
    g_host.window = window;
    g_host.phase = now_ns();
    return WUI_TK_OK;
}

static void fake_close(wui_tk_app_window *window) {
    fake_host *h = window->state;
    for (unsigned i = 0u; i < h->count; i++) {
        if (!h->frames[i].reported) {
            deliver(h, &h->frames[i], true);
        }
    }
}

static void fake_inject(fake_host *h) {
    h->window->changed = true;
    h->event_times[h->events++] = now_ns();
    h->event_at = 0u;
}

static void dispatch_fake_motion(wui_tk_surface *surface, int32_t x, int32_t y, uint64_t t) {
    wui_tk_ui_event ev = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_MOTION,
        .pos = wui_tk_vec2i_make(x, y),
    }, t);
    (void)wui_tk_surface_dispatch(surface, &ev);
}

static void dispatch_fake_leave(wui_tk_surface *surface, uint64_t t) {
    wui_tk_ui_event ev = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_LEAVE,
    }, t);
    (void)wui_tk_surface_dispatch(surface, &ev);
}

static bool request_on_key(wui_tk_widget *root, const wui_tk_custom_event *event) {
    if (event->raw->kind != WUI_TK_EVENT_KEY) {
        return false;
    }
    wui_tk_surface_request_frame(wui_tk_widget_surface(root));
    return true;
}

static void dispatch_fake_key(wui_tk_surface *ui) {
    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){
        .action = WUI_TK_UI_KEY_REPEAT, .key = WUI_TK_UI_KEY_CHAR, .text = 'a',
    }, 155u);
    assert(wui_tk_surface_dispatch(ui, &key));
}

static void advance_idle_script(fake_host *h) {
    wui_tk_surface *ui = h->window->ui;
    bool gpu = false;
#ifdef WUI_TK_ENABLE_CELL_GRID
    gpu = (h->mode == MODE_GPU_EMPTY_DAMAGE);
#endif
    unsigned presents = gpu ? h->gpu_presents : h->presents;
    wui_tk_app_info info = {0};
    wui_tk_app_get_info(h->app, &info);

    wui_tk_rect2i ba = wui_tk_widget_bounds(wui_tk_label_widget(h->plain_a));
    wui_tk_rect2i bb = wui_tk_widget_bounds(wui_tk_label_widget(h->plain_b));
    wui_tk_rect2i be = wui_tk_widget_bounds(h->empty_box);
    wui_tk_rect2i bi = wui_tk_widget_bounds(wui_tk_input_widget(h->input));
    wui_tk_rect2i bs = wui_tk_widget_bounds(wui_tk_label_widget(h->sel_label));
    wui_tk_rect2i bbtn = wui_tk_widget_bounds(wui_tk_button_widget(h->button));

    switch (h->script_stage++) {
    case 0u: {
        assert(presents == 1u && info.frame_index == 1u);
        wui_tk_ui_event focus = wui_tk_ui_event_window_focus(true, 0);
        (void)wui_tk_surface_dispatch(ui, &focus);
        wui_tk_ui_event drop = wui_tk_ui_event_drop_files("private", 7, 0);
        (void)wui_tk_surface_drop_event(ui, wui_tk_surface_root(ui), &drop);
        assert(ba.width >= 200);
        int32_t ya = ba.y + ba.height / 2;
        int32_t yb = bb.y + bb.height / 2;
        int32_t ye = be.y + be.height / 2;
        for (int i = 0; i < 20; i++) {
            dispatch_fake_motion(ui, ba.x + 4 + (i % 16), ya, (uint64_t)(i + 1));
        }
        for (int i = 0; i < 20; i++) {
            dispatch_fake_motion(ui, ba.x + ba.width - 10 - (i % 16), ya, (uint64_t)(30 + i));
        }
        for (int i = 0; i < 20; i++) {
            dispatch_fake_motion(ui, ba.x + 8, (i & 1) ? yb : ya, (uint64_t)(60 + i));
        }
        for (int i = 0; i < 20; i++) {
            dispatch_fake_motion(ui, be.x + 8 + (i % 10), (i & 1) ? ye : ya, (uint64_t)(90 + i));
        }
        dispatch_fake_leave(ui, 120u);
        break;
    }
    case 1u:
        assert(presents == 1u && info.frame_index == 1u);
        dispatch_fake_motion(ui, bi.x + bi.width / 2, bi.y + bi.height / 2, 130u);
        break;
    case 2u:
        assert(presents == 1u && info.frame_index == 1u);
        assert(h->last_cursor == WUI_TK_CURSOR_TEXT_INPUT);
        dispatch_fake_motion(ui, ba.x + 8, ba.y + ba.height / 2, 140u);
        break;
    case 3u:
        assert(presents == 1u && info.frame_index == 1u);
        assert(h->last_cursor == WUI_TK_CURSOR_ARROW);
        dispatch_fake_motion(ui, bs.x + bs.width / 2, bs.y + bs.height / 2, 150u);
        break;
    case 4u:
        assert(presents == 1u && info.frame_index == 1u);
        assert(h->last_cursor == WUI_TK_CURSOR_TEXT_INPUT);
        /* Empty-damage UI frame request #1 must skip present() and keep frame_index. */
        wui_tk_surface_request_frame(ui);
        break;
    case 5u:
        assert(presents == 1u && info.frame_index == 1u);
        /* A key shares this pending frame request and leaves the scene unchanged. */
        wui_tk_surface_request_frame(ui);
        dispatch_fake_key(ui);
        break;
    case 6u:
        assert(presents == 1u && info.frame_index == 1u);
        dispatch_fake_motion(ui, bbtn.x + bbtn.width / 2, bbtn.y + bbtn.height / 2, 160u);
        h->prepares_after_dispatch = h->root_prepares;
        break;
    case 7u:
        assert(presents == 2u && info.frame_index == 2u);
        /* The UI-driven hover frame must report frame_index == 2 during tick(). */
        assert(h->tick_frame_index == 2u);
        /* Unchanged viewport skips redundant wui_tk_surface_resize(), so build_scene()
         * runs prepare() once rather than twice. */
        assert(h->root_prepares == h->prepares_after_dispatch + 1u);
        /* Explicit wui_tk_app_request_frame() forces a present even with empty damage. */
        wui_tk_app_request_frame(h->app);
        break;
    case 8u:
        assert(presents == 3u && info.frame_index == 3u);
        assert(h->tick_frame_index == 3u);
        h->idle_done = true;
        wui_tk_app_request_quit(h->app);
        break;
    default:
        wui_tk_app_request_quit(h->app);
        break;
    }
}

/* Draws from inside pump() in every case that wui_tk_app_window.draw describes. */
static void run_blocked_pump(fake_host *h) {
    wui_tk_app_window *w = h->window;
    assert(w->draw);
    assert(w->draw(w, false) == -1 && h->count == 1u);
    assert(w->draw(w, true) == -1 && h->count == 2u);

    h->geom_size = h->geom_pixels = wui_tk_vec2i_make(200, 100);
    assert(w->draw(w, true) == -1 && h->count == 3u);
    assert(h->presented_size.x == 200 && h->presented_size.y == 100);

    w->changed = true;
    assert(w->draw(w, false) == -1 && h->count == 4u && !w->changed);
    wui_tk_app_request_frame(h->app);
    assert(w->draw(w, false) == -1 && h->count == 5u);

    /* The return value is the time until the deadline of the UI. */
    h->animate = true;
    int wait = w->draw(w, true);
    assert(wait > 0 && wait <= 12 && h->count == 6u);
    assert(w->draw(w, false) >= 0 && h->count == 6u);
    sleep_until(now_ns() + 14u * MS);
    h->animate = false;
    assert(w->draw(w, false) == -1 && h->count == 7u);

    /* The redraw cannot run while suspended. Its input must expire before the retry. */
    dispatch_fake_key(w->ui);
    h->geom_pixels.x = 0;
    assert(w->draw(w, true) == -1 && h->count == 7u);
    h->geom_pixels.x = 200;
    assert(w->draw(w, true) == -1 && h->count == 8u);

    /* A transient failure retries. Any other failure ends the run after this pump. */
    dispatch_fake_key(w->ui);
    h->present_status = WUI_TK_ERR_IO;
    wait = w->draw(w, true);
    assert(wait > 0 && wait <= 16 && h->count == 8u);
    sleep_until(now_ns() + 20u * MS);
    assert(w->draw(w, false) == -1 && h->count == 9u);
    h->present_status = WUI_TK_ERR_OUT_OF_MEMORY;
    assert(w->draw(w, true) == -1 && w->draw(w, true) == -1 && h->count == 9u);
    h->blocked_done = true;
}

static wui_tk_status fake_pump(wui_tk_app_window *window, int timeout_ms) {
    fake_host *h = window->state;
    if (h->mode == MODE_BLOCKED_PUMP) {
        assert(!h->blocked_done);
        run_blocked_pump(h);
        return WUI_TK_OK;
    }
    if (is_idle_mode(h->mode)) {
        for (unsigned i = 0u; i < h->count; i++) {
            if (!h->frames[i].reported) {
                deliver(h, &h->frames[i], false);
            }
        }
        if (timeout_ms > 0) {
            sleep_until(now_ns() + (uint64_t)timeout_ms * MS);
            return WUI_TK_OK;
        }
        advance_idle_script(h);
        return WUI_TK_OK;
    }
    if (is_damage_mode(h->mode)) {
        /* Damage tests verify pixel coverage and tracker triggers rather than pacing intervals,
         * so report delivery completes immediately; only explicit retry deadlines sleep. */
        bool delivered = false;
        for (unsigned i = 0u; i < h->count; i++) {
            if (!h->frames[i].reported) {
                deliver(h, &h->frames[i], false);
                delivered = true;
            }
        }
        if (!delivered && timeout_ms > 0) {
            sleep_until(now_ns() + (uint64_t)timeout_ms * MS);
        }
        return WUI_TK_OK;
    }
    uint64_t now = now_ns();
    uint64_t until = timeout_ms < 0 ? UINT64_MAX : now + (uint64_t)timeout_ms * MS;
    for (unsigned i = 0u; i < h->count; i++) {
        const fake_frame *f = &h->frames[i];
        if (!f->reported && !f->withheld && f->deliver < until) {
            until = f->deliver;
        }
    }
    if (h->event_at && h->event_at < until) {
        until = h->event_at;
    }
    if (until == UINT64_MAX) {
        until = now + 5u * MS;
    }
    sleep_until(until);
    now = now_ns();
    for (unsigned i = 0u; i < h->count; i++) {
        fake_frame *f = &h->frames[i];
        if (!f->reported && !f->withheld && f->deliver <= now) {
            deliver(h, f, false);
        }
    }
    if (h->event_at && h->event_at <= now) {
        fake_inject(h);
    }
    return WUI_TK_OK;
}

static void fake_wake(wui_tk_app_window *window) {
    (void)window;
}

static wui_tk_app_geometry fake_geometry(wui_tk_app_window *window) {
    fake_host *h = window->state;
    if (h->mode == MODE_DAMAGE_TRIGGERS || h->mode == MODE_BLOCKED_PUMP) {
        return (wui_tk_app_geometry){ .size = h->geom_size, .pixels = h->geom_pixels };
    }
    bool large = h->mode == MODE_DAMAGE || is_idle_mode(h->mode);
    wui_tk_vec2i size = large ? (wui_tk_vec2i){ DAMAGE_W, DAMAGE_H }
                              : (wui_tk_vec2i){ 64, 48 };
    return (wui_tk_app_geometry){ .size = size, .pixels = size, .suspended = h->mode == MODE_TASKS };
}

/* Saturates the font session's glyph atlas on one frame (growing to 4096 px, reclaiming once,
 * and filling it again so the next frame starts with overflowed + saturated), then on the next
 * frame drops one new glyph so wui_tk_font_needs_frame() returns true. */
static void saturate_atlas(wui_tk_app_window *window) {
    static uint32_t scratch[16 * 16];
    wui_tk_font_text_metrics metrics = {0};
    assert(wui_tk_font_get_text_metrics(window->fonts, NULL, &metrics) == WUI_TK_OK);
    wui_tk_font_system *sys = wui_tk_font_shared_system_peek(window->fonts);
    assert(sys != NULL);
    uint64_t epoch0 = 0u;
    assert(wui_tk_font_get_epoch(window->fonts, &epoch0) == WUI_TK_OK);
    wui_tk_scene fill = {0};
    wui_tk_color fg = { .r = 255, .g = 255, .b = 255, .a = 255 };
    wui_tk_color bg = { .r = 0, .g = 0, .b = 0, .a = 255 };
    uint64_t epoch = epoch0;
    for (unsigned round = 0u; round < 160u; round++) {
        assert(wui_tk_scene_reset(&fill, wui_tk_rect2f_make(0.0f, 0.0f, 2000.0f, 2000.0f)) ==
               WUI_TK_OK);
        wui_tk_scene_text_style st = {
            .size_px = 1024.0f + (float)round * 4.0f,
            .color = fg,
        };
        assert(wui_tk_scene_add_text_run_px(&fill, wui_tk_rect2i_make(0, 0, 2000, 2000),
                                            WUI_TK_LIT("ABCDEFGH"), &st) == WUI_TK_OK);
        assert(wui_tk_renderer_render_xrgb(window->renderer, &fill, scratch, 16, 16, 16,
                                           wui_tk_rect2i_make(0, 0, 16, 16), bg, 1.0f, 0u) ==
               WUI_TK_OK);
        assert(wui_tk_font_get_epoch(window->fonts, &epoch) == WUI_TK_OK);
        /* Stop once the 3 grows plus mid-frame reclaim complete and the reclaimed 4096 px atlas
         * saturates on this frame. */
        if (epoch >= epoch0 + 4u && sys->atlas.frame_saturated) {
            break;
        }
    }
    wui_tk_scene_destroy(&fill);
    assert(epoch >= epoch0 + 4u && sys->atlas.frame_saturated &&
           !wui_tk_font_needs_frame(window->fonts));
}

static void trigger_atlas_needs_frame(wui_tk_app_window *window) {
    static uint32_t scratch[16 * 16];
    wui_tk_scene one = {0};
    wui_tk_color fg = { .r = 255, .g = 255, .b = 255, .a = 255 };
    wui_tk_color bg = { .r = 0, .g = 0, .b = 0, .a = 255 };
    assert(wui_tk_scene_reset(&one, wui_tk_rect2f_make(0.0f, 0.0f, 2000.0f, 2000.0f)) ==
           WUI_TK_OK);
    wui_tk_scene_text_style st = { .size_px = 1200.0f, .color = fg };
    assert(wui_tk_scene_add_text_run_px(&one, wui_tk_rect2i_make(0, 0, 2000, 2000),
                                        WUI_TK_LIT("Z"), &st) == WUI_TK_OK);
    assert(wui_tk_renderer_render_xrgb(window->renderer, &one, scratch, 16, 16, 16,
                                       wui_tk_rect2i_make(0, 0, 16, 16), bg, 1.0f, 0u) ==
           WUI_TK_OK);
    wui_tk_scene_destroy(&one);
    assert(wui_tk_font_needs_frame(window->fonts));
}

/* Renders scene, which the runner passes with damage, and counts the pixels that differ from
 * the previous committed frame outside damage. Returns false for the frame whose present
 * fails, which leaves the committed frame unchanged. */
static bool check_damage(fake_host *h, const wui_tk_scene *scene, wui_tk_color clear,
                         float dpr, uint32_t now_ms) {
    const wui_tk_damage *damage = h->window->cpu_damage;
    unsigned index = h->presents++;
    if (index == DAMAGE_FAILED_FRAME) {
        return false;
    }
    if (index == DAMAGE_FAILED_FRAME + 1u) {
        h->full_after_failure = damage == NULL;
    }
    uint32_t *cur = g_pixels[index & 1u];
    uint32_t *prev = g_pixels[(index & 1u) ^ 1u];
    if (index == DAMAGE_FAILED_FRAME + 1u) {
        /* The failed frame rendered nothing, so the committed frame is two presents back,
         * in the same buffer as this one. */
        memcpy(prev, cur, sizeof(g_pixels[0]));
    }
    assert(wui_tk_renderer_render_xrgb(h->window->renderer, scene, cur, DAMAGE_W, DAMAGE_H,
                                       DAMAGE_W, wui_tk_rect2i_make(0, 0, DAMAGE_W, DAMAGE_H),
                                       clear, dpr, now_ms) == WUI_TK_OK);
    if (!damage) {
        ++h->full;
    } else {
        assert(!wui_tk_damage_is_all(damage) && damage->count > 0);
        ++h->partial;
        for (int32_t y = 0; y < DAMAGE_H; y++) {
            for (int32_t x = 0; x < DAMAGE_W; x++) {
                size_t i = (size_t)y * DAMAGE_W + (size_t)x;
                if (cur[i] != prev[i] &&
                    !wui_tk_damage_intersects(damage, wui_tk_rect2i_make(x, y, 1, 1))) {
                    ++h->uncovered;
                }
            }
        }
    }
    return true;
}

static void fake_cursor(wui_tk_app_window *window, wui_tk_cursor cursor) {
    fake_host *h = window->state;
    if (h) {
        h->last_cursor = cursor;
    }
}

static uint64_t fake_interval(wui_tk_app_window *window) {
    fake_host *h = window->state;
    return h ? h->refresh_ns : REFRESH_NS;
}

static wui_tk_status fake_present(wui_tk_app_window *window, const wui_tk_scene *scene,
                                  const wui_tk_app_geometry *geometry, float dpr,
                                  wui_tk_color clear, uint32_t now_ms) {
    (void)geometry;
    fake_host *h = window->state;
    if (h->mode == MODE_DAMAGE && !check_damage(h, scene, clear, dpr, now_ms)) {
        window->retry_frame = true;
        return WUI_TK_ERR_IO;
    }
    if (h->mode == MODE_DAMAGE_TRIGGERS) {
        unsigned idx = h->presents++;
        assert(idx < 20u);
        h->trigger_full[idx] = (window->cpu_damage == NULL);
        int32_t w = geometry->pixels.x;
        int32_t ht = geometry->pixels.y;
        assert(w > 0 && w <= DAMAGE_W && ht > 0 && ht <= DAMAGE_H);
        assert(wui_tk_renderer_render_xrgb(window->renderer, scene, g_pixels[0], w, ht, w,
                                           wui_tk_rect2i_make(0, 0, w, ht), clear, dpr, now_ms) ==
               WUI_TK_OK);
        /* Frame 11 saturates the glyph atlas; frame 12 drops one new glyph so
         * wui_tk_font_needs_frame() triggers run_loop() to reset cpu_tracker for frame 13. */
        if (idx == 11u) {
            saturate_atlas(window);
        } else if (idx == 12u) {
            trigger_atlas_needs_frame(window);
            h->saw_atlas_overflow = true;
        }
        /* Pre-stage geometry changes before the next loop pass reads fake_geometry(). */
        if (idx == 3u) {
            /* Pixel-size change with constant dpr = 1.0 (320x200 -> 300x200). */
            h->geom_size = wui_tk_vec2i_make(300, 200);
            h->geom_pixels = wui_tk_vec2i_make(300, 200);
        } else if (idx == 5u) {
            /* Scale/dpr change with fixed pixels = 300x200 (dpr 1.0 -> 2.0). */
            h->geom_size = wui_tk_vec2i_make(150, 100);
            h->geom_pixels = wui_tk_vec2i_make(300, 200);
        }
    }
    if (h->mode == MODE_IDLE_HOVER_AND_CURSOR) {
        ++h->presents;
    }
    if (h->mode == MODE_BLOCKED_PUMP) {
        /* A frame inside a frame does nothing. */
        assert(window->draw(window, true) == -1);
        window->changed = false;
        wui_tk_status status = h->present_status;
        h->present_status = WUI_TK_OK;
        if (status != WUI_TK_OK) {
            window->retry_frame = status == WUI_TK_ERR_IO;
            return status;
        }
        h->presented_size = geometry->pixels;
    }
    const wui_tk_gpu_present_hook *hook = window->cpu_present;
    assert(hook && h->count < MAX_FRAMES);
    wui_tk_gpu_present_info info = {
        .refresh_ns = (uint32_t)h->refresh_ns,
        .rate = WUI_TK_HOST_PRESENT_FIXED_RATE,
        .caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK,
    };
    wui_tk_gpu_present_request req = {0};
    hook->prepare(hook->userdata, &info, &req);
    assert(req.flags & WUI_TK_GPU_PRESENT_TRACK);
    uint64_t now = now_ns();
    for (unsigned i = 0u; i < h->count; i++) {
        if (!h->frames[i].reported && !h->frames[i].withheld) {
            ++h->overlaps;
            break;
        }
    }
    uint64_t at = now + LATCH_NS - h->phase;
    uint64_t presented = h->phase + (at + h->refresh_ns - 1u) / h->refresh_ns * h->refresh_ns;
    unsigned index = h->count;
    h->frames[h->count++] = (fake_frame){
        .start = req.frame_start_ns,
        .target = req.target_ns,
        .token = req.token,
        .submit = now,
        .presented = presented,
        .deliver = presented + h->report_delay,
        .withheld = h->mode == MODE_WITHHELD && index == 1u,
    };
    if (h->mode == MODE_EVENT_BURST) {
        if (h->burst_left) {
            --h->burst_left;
            h->event_at = now + 1u * MS;
        } else {
            wui_tk_app_request_quit(NULL);
        }
    } else if (h->mode == MODE_WITHHELD) {
        /* Frame 0 is the first frame. A window event 5 ms after its report finds no
         * outstanding frame; one 30 ms after the commit of frame 1, whose report the display
         * withholds, waits for the guard; one 115 ms after frame 2 finds only the withheld
         * report and a commit older than the guard. */
        static const uint64_t after[] = { 0u, 30u * MS, 115u * MS };
        if (index == 0u) {
            h->event_at = presented + h->report_delay + 5u * MS;
        } else if (index < 3u) {
            h->event_at = now + after[index];
        } else {
            wui_tk_app_request_quit(NULL);
        }
    }
    return WUI_TK_OK;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static wui_tk_grid_result fake_present_gpu(
    wui_tk_app_window *window,
    wui_tk_framebuffer_history *history,
    const wui_tk_grid_frame *frame,
    const wui_tk_app_geometry *geometry) {
    (void)history;
    (void)frame;
    (void)geometry;
    fake_host *h = window->state;
    ++h->gpu_presents;
    return (wui_tk_grid_result){ .presented = true };
}
#endif

static const wui_tk_app_window_ops fake_ops = {
    .open = fake_open,
    .close = fake_close,
    .pump = fake_pump,
    .wake = fake_wake,
    .geometry = fake_geometry,
    .cursor = fake_cursor,
    .frame_interval_ns = fake_interval,
    .present_cpu = fake_present,
#ifdef WUI_TK_ENABLE_CELL_GRID
    .present_gpu = fake_present_gpu,
#endif
};

static uint64_t schedule_tick(wui_tk_widget *root, uint64_t now_ms) {
    fake_host *h = root->userdata;
    if (h->mode == MODE_DAMAGE) {
        if (h->presents >= DAMAGE_FRAMES) {
            wui_tk_app_request_quit(NULL);
            return 0u;
        }
        ++h->step;
        (void)wui_tk_label_set_textf(h->label, "Frame %u", h->step);
        wui_tk_widget_invalidate_flags(&h->block, WUI_TK_WIDGET_INVALIDATE_PAINT);
        return now_ms ? now_ms : 1u;
    }
    if (h->mode == MODE_DAMAGE_TRIGGERS) {
        unsigned next = h->presents;
        if (next >= 15u) {
            wui_tk_app_request_quit(NULL);
            return 0u;
        }
        if (next == 2u) {
            /* Empty-damage rule: keep the scene identical to frame 1. */
            return now_ms ? now_ms : 1u;
        }
        /* Every other frame moves the block so scene damage is non-empty, ensuring each full
         * repaint comes from its own trigger rather than from the empty-damage rule. */
        ++h->step;
        wui_tk_widget_invalidate_flags(&h->block, WUI_TK_WIDGET_INVALIDATE_PAINT);
        if (next == 8u) {
            wui_tk_palette light = wui_tk_palette_preset(WUI_TK_THEME_LIGHT);
            wui_tk_metrics metrics = wui_tk_metrics_default(2.0f);
            wui_tk_surface_set_theme(wui_tk_widget_surface(root), &light, &metrics);
        } else if (next == 10u) {
            h->paint_cpu_image = true;
            h->cpu_image_gen = 0u;
        } else if (next == 11u) {
            h->paint_cpu_image = true;
            h->cpu_image_gen = 1u;
        } else if (next == 12u) {
            h->paint_cpu_image = false;
        }
        return now_ms ? now_ms : 1u;
    }
    if (h->mode == MODE_BLOCKED_PUMP) {
        return h->animate ? now_ms + 10u : 0u;
    }
    if (h->mode != MODE_LATE_REPORTS) {
        return 0u;
    }
    if (h->count >= LATE_REPORT_FRAMES) {
        wui_tk_app_request_quit(NULL);
        return 0u;
    }
    return now_ms ? now_ms : 1u;
}

static wui_tk_vec2i measure_block(const wui_tk_widget *widget, wui_tk_constraints constraints) {
    (void)widget;
    (void)constraints;
    return wui_tk_vec2i_make(280, 40);
}

/* Paints a 24 x 24 square that moves 7 pixels per step across the block. */
static void paint_block(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const fake_host *h = widget->userdata;
    int32_t x = (int32_t)(h->step * 7u % 250u);
    (void)wui_tk_paint_rect(paint, wui_tk_rect2i_make(x, 8, 24, 24),
                            (wui_tk_color){ .r = 220, .g = 40, .b = 40, .a = 255 });
    if (h->paint_cpu_image) {
        wui_tk_image_ref img = {
            .pixels = g_cpu_img_px,
            .size = wui_tk_vec2i_make(4, 4),
            .gen = h->cpu_image_gen,
        };
        (void)wui_tk_paint_image(paint, wui_tk_vec2i_make(4, 4), &img);
    }
}

static void store_app(wui_tk_app *app, void *userdata) {
    fake_host *h = userdata;
    h->app = app;
}

static unsigned count_matches(const char *trace, const char *needle) {
    unsigned count = 0u;
    while ((trace = strstr(trace, needle))) {
        trace += strlen(needle);
        ++count;
    }
    return count;
}

static wui_tk_status run_mode(fake_mode mode, uint64_t refresh_ns, uint64_t report_delay) {
    static const wui_tk_widget_ops ops = {
        .name = "ScheduleRoot", .tick = schedule_tick, .event = request_on_key,
    };
    static const wui_tk_widget_ops block_ops = {
        .name = "ScheduleBlock", .measure_px = measure_block, .paint_px = paint_block,
    };
    memset(&g_host, 0, sizeof(g_host));
    g_host.mode = mode;
    g_host.refresh_ns = refresh_ns;
    g_host.report_delay = report_delay;
    g_host.burst_left = mode == MODE_EVENT_BURST ? EVENT_BURST_COUNT : 0u;
    g_host.geom_size = wui_tk_vec2i_make(DAMAGE_W, DAMAGE_H);
    g_host.geom_pixels = wui_tk_vec2i_make(DAMAGE_W, DAMAGE_H);
    wui_tk_widget root;
    wui_tk_widget_init(&root, &ops, &g_host);
    if (mode == MODE_DAMAGE || mode == MODE_DAMAGE_TRIGGERS) {
        g_host.label = wui_tk_label_new(&root, "Frame 0");
        assert(g_host.label);
        wui_tk_widget_init(&g_host.block, &block_ops, &g_host);
        assert(wui_tk_widget_add_child(&root, &g_host.block));
    }
    wui_tk_session *session = NULL;
    if (mode == MODE_BLOCKED_PUMP) {
        session = wui_tk_session_create();
        assert(session && wui_tk_session_start(session, 128) == WUI_TK_OK);
    }
    wui_tk_status status = wui_tk_app_run(&(wui_tk_app_desc){
        .title = "Frame scheduling",
        .root = &root,
        .observer = wui_tk_session_observer(session),
        /* MODE_DAMAGE_TRIGGERS saturates its own atlas and keeps the runner-owned
         * font session path covered; all other modes borrow g_shared_fonts to avoid
         * redundant Fontconfig initialization. */
        .fonts = mode == MODE_DAMAGE_TRIGGERS ? NULL : g_shared_fonts,
        .start = store_app,
        .userdata = &g_host,
        .renderer = WUI_TK_APP_RENDERER_CPU,
    });
    if (session) {
        char *trace = read_session_trace(session);
        /* The retry and the final error each finish a frame without submitting one. */
        assert(count_matches(trace, "\"cat\":\"frame\"") == g_host.count + 2u);
        assert(count_matches(trace, "\"cat\":\"present\"") == g_host.count);
        assert(count_matches(trace, "\"reason\":\"Presentation failed\"") == 2u);
        assert(count_matches(trace, "\"reason\":\"Window suspended\"") == 1u);
        assert(count_matches(trace, "\"name\":\"Key repeat\"") == 2u);
        assert(count_matches(trace, "\"input_to_present_us\":") == 1u);
        assert(count_matches(trace, "\"name\":\"Retry scheduled\"") == 1u);
        /* Only the first frame passed through the pacer before pump took over. */
        assert(count_matches(trace, "\"planned_start_us\":") == 1u);
        assert(!strstr(trace, "Submitted without feedback"));
        free(trace);
        wui_tk_session_destroy(session);
    }
    return status;
}

/* Reports arrive 2.2 refreshes after each frame is shown, so more than 2 refreshes after its
 * start. Every frame waits for the previous report, and every animation frame after the first
 * report stays CONTINUOUS, so it carries a display target. */
static void test_late_reports(void) {
    fake_host *h = &g_host;
    unsigned targeted = 0u;
    for (unsigned i = 1u; i < h->count; i++) {
        const fake_frame *f = &h->frames[i];
        const fake_frame *prev = &h->frames[i - 1u];
        assert(f->start >= prev->deliver);
        assert(prev->deliver - prev->start > 2u * h->refresh_ns);
        targeted += f->target ? 1u : 0u;
    }
    printf("late reports: %u frames, %u targeted, %u overlaps\n", h->count, targeted, h->overlaps);
    assert(h->count >= LATE_REPORT_FRAMES && h->overlaps == 0u);
    /* The first frame has no target, and the second frame has no phase yet. */
    assert(targeted >= h->count - 2u);
}

/* A window event 1 ms after each commit finds the previous frame outstanding; each event frame
 * waits for that report instead of queueing behind it. */
static void test_event_burst(void) {
    fake_host *h = &g_host;
    printf("event burst: %u frames, %u events, %u overlaps\n", h->count, h->events, h->overlaps);
    assert(h->count >= EVENT_BURST_COUNT + 1u && h->events >= EVENT_BURST_COUNT && h->overlaps == 0u);
    for (unsigned i = 1u; i < h->count; i++) {
        assert(h->frames[i].start >= h->frames[i - 1u].deliver);
        assert(h->frames[i].target == 0u);
    }
}

/* Without an outstanding frame, an event frame starts at once. With the report of frame 1
 * withheld, an event 30 ms after its commit starts its frame max(4 refreshes, 100 ms) after
 * the commit, and an event more than that after the newest commit starts at once. */
static void test_withheld(void) {
    fake_host *h = &g_host;
    printf("withheld: %u frames, %u events\n", h->count, h->events);
    assert(h->count >= 4u && h->events >= 3u);
    uint64_t at_once = 20u * MS;
    assert(h->frames[1].start - h->event_times[0] < at_once);
    assert(h->frames[2].start >= h->frames[1].submit + GUARD_NS - 1u * MS);
    assert(h->frames[2].start < h->frames[1].submit + GUARD_NS + at_once);
    assert(h->frames[3].start - h->event_times[2] < at_once);
}

/* Most frames carry partial damage, every pixel that differs from the previous committed frame
 * lies inside the damage, and the first frame and the frame after a failed present carry full
 * damage. */
static void test_damage(void) {
    fake_host *h = &g_host;
    printf("damage: %u presents, %u partial, %u full, %u uncovered pixels\n", h->presents,
           h->partial, h->full, h->uncovered);
    assert(h->presents >= DAMAGE_FRAMES && h->uncovered == 0u);
    assert(h->full_after_failure && h->full >= 2u && h->partial >= DAMAGE_FRAMES - 5u);
}

/* Verifies every full-repaint trigger of track_cpu_damage() and the glyph-atlas overflow
 * tracker reset, with partial-damage baselines between triggers. */
static void test_damage_triggers(void) {
    fake_host *h = &g_host;
    printf("damage triggers: %u presents, atlas_overflow=%d\n", h->presents,
           (int)h->saw_atlas_overflow);
    assert(h->presents == 15u && h->saw_atlas_overflow);
    /* Expected full-damage frames: 0 initial, 2 identical scene, 4 pixel-size change,
     * 6 DPR change, 8 clear-color change, 10 generationless CPU image (gen == 0), and
     * 13 frame after wui_tk_font_needs_frame() resets cpu_tracker. Frame 11 (gen == 1)
     * and every alternating baseline stay partial. */
    static const bool expect_full[15] = {
        true, false, true, false, true, false, true, false,
        true, false, true, false, false, true, false,
    };
    for (unsigned i = 0u; i < 15u; i++) {
        assert(h->trigger_full[i] == expect_full[i]);
    }
}

typedef struct task_case {
    wui_tk_widget *root;
    wui_tk_app *app;
    pthread_t ui;
    unsigned calls;
    uint64_t timer_start;
} task_case;

static void unexpected_task(wui_tk_app *app, void *userdata) {
    (void)userdata;
    wui_tk_app_request_quit(app);
    assert(!"Cancelled callback ran");
}

static void timer_done(wui_tk_app *app, void *userdata) {
    task_case *test = userdata;
    assert(pthread_equal(test->ui, pthread_self()));
    assert(++test->calls == 4u);
    assert(now_ns() >= test->timer_start + 5u * MS);
    assert(g_host.count == 0u);
    wui_tk_app_request_quit(app);
}

static void nested_post(wui_tk_app *app, void *userdata) {
    task_case *test = userdata;
    assert(++test->calls == 3u);
    test->timer_start = now_ns();
    assert(wui_tk_app_timer(app, 5u, timer_done, test, NULL) == WUI_TK_OK);
    /* Work in the post delays the timer without requesting a frame. */
    sleep_until(test->timer_start + 28u * MS);
}

static void first_post(wui_tk_app *app, void *userdata) {
    task_case *test = userdata;
    assert(pthread_equal(test->ui, pthread_self()));
    assert(++test->calls == 1u);
    assert(wui_tk_app_post(app, nested_post, test) == WUI_TK_OK);
}

static void second_post(wui_tk_app *app, void *userdata) {
    (void)app;
    task_case *test = userdata;
    assert(++test->calls == 2u);
}

static void *post_from_worker(void *userdata) {
    task_case *test = userdata;
    assert(wui_tk_app_post(test->app, first_post, test) == WUI_TK_OK);
    assert(wui_tk_app_post(test->app, second_post, test) == WUI_TK_OK);
    return NULL;
}

#ifdef __linux__
static void check_root_color(wui_tk_widget *root, wui_tk_color expected) {
    wui_tk_surface_prepare(wui_tk_widget_surface(root));
    assert(wui_tk_color_to_argb32(root->style.text_color) == wui_tk_color_to_argb32(expected));
    const wui_tk_palette *palette = wui_tk_widget_palette(root);
    assert(palette && wui_tk_color_to_argb32(palette->text_primary) == wui_tk_color_to_argb32(expected));
}

static void start_desktop(wui_tk_app *app, void *userdata) {
    wui_tk_widget *root = userdata;
    const wui_tk_palette light = wui_tk_palette_preset(WUI_TK_THEME_LIGHT);
    assert(wui_tk_app_follow_desktop_theme(NULL) == WUI_TK_OK);
    check_root_color(root, light.text_primary);
    wui_tk_desktop_theme theme = {.palette = light, .light = true};
    theme.palette.text_primary = wui_tk_rgb(42, 15, 12);
    assert(wui_tk_desktop_theme_publish(&theme) == WUI_TK_OK);
    assert(wui_tk_app_follow_desktop_theme(app) == WUI_TK_OK);
    check_root_color(root, theme.palette.text_primary);
    theme.palette.text_primary = wui_tk_rgb(15, 17, 21);
    assert(wui_tk_desktop_theme_publish(&theme) == WUI_TK_OK);
    assert(wui_tk_app_follow_desktop_theme(NULL) == WUI_TK_OK);
    check_root_color(root, theme.palette.text_primary);
    assert(wui_tk_app_set_theme(app, WUI_TK_THEME_LIGHT) == WUI_TK_OK);
    check_root_color(root, light.text_primary);
    assert(wui_tk_app_follow_desktop_theme(app) == WUI_TK_OK);
    check_root_color(root, theme.palette.text_primary);

    char path[4160];
    snprintf(path, sizeof(path), "%s/wui_tk/desktop.css", getenv("XDG_CONFIG_HOME"));
    FILE *file = fopen(path, "w");
    assert(file && fputs("invalid", file) >= 0 && fclose(file) == 0);
    assert(wui_tk_app_follow_desktop_theme(app) == WUI_TK_ERR_VALIDATION);
    check_root_color(root, theme.palette.text_primary);
    assert(unlink(path) == 0);
    assert(wui_tk_app_follow_desktop_theme(app) == WUI_TK_OK);
    check_root_color(root, light.text_primary);
    wui_tk_app_request_quit(app);
}

static void test_desktop_theme(void) {
    g_host = (fake_host){ .mode = MODE_TASKS, .refresh_ns = FAST_REFRESH_NS };
    char home[4096], dir[4150];
    assert(wui_tk_test_temp_dir(home, sizeof(home), "app-desktop-XXXXXX"));
    char *old = getenv("XDG_CONFIG_HOME") ? strdup(getenv("XDG_CONFIG_HOME")) : NULL;
    assert(setenv("XDG_CONFIG_HOME", home, 1) == 0);
    assert(wui_tk_app_follow_desktop_theme(NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(!wui_tk_widget_palette(NULL) && !wui_tk_widget_palette(root));
    assert(root && wui_tk_widget_set_class(root, "task-root") == WUI_TK_OK);
    assert(wui_tk_app_run(&(wui_tk_app_desc){
        .root = root, .fonts = g_shared_fonts, .renderer = WUI_TK_APP_RENDERER_CPU,
        .theme = WUI_TK_THEME_LIGHT, .userdata = root, .start = start_desktop,
        .css = ":root { --label: var(--text); } .task-root { color: var(--label); }",
    }) == WUI_TK_OK);
    assert((old ? setenv("XDG_CONFIG_HOME", old, 1) : unsetenv("XDG_CONFIG_HOME")) == 0);
    free(old);
    snprintf(dir, sizeof(dir), "%s/wui_tk", home);
    assert(rmdir(dir) == 0 && rmdir(home) == 0);
}
#endif

static void start_tasks(wui_tk_app *app, void *userdata) {
    task_case *test = userdata;
    test->app = app;
    test->ui = pthread_self();

    wui_tk_surface *surface = wui_tk_widget_surface(test->root);
    wui_tk_surface_prepare(surface);
    wui_tk_palette light = wui_tk_palette_preset(WUI_TK_THEME_LIGHT);
    assert(wui_tk_color_to_argb32(test->root->style.text_color) == wui_tk_color_to_argb32(light.text_primary));
    assert(wui_tk_app_set_theme(NULL, WUI_TK_THEME_HIGH_CONTRAST) == WUI_TK_OK);
    wui_tk_surface_prepare(surface);
    wui_tk_palette hc = wui_tk_palette_preset(WUI_TK_THEME_HIGH_CONTRAST);
    assert(wui_tk_color_to_argb32(test->root->style.text_color) == wui_tk_color_to_argb32(hc.text_primary));

    wui_tk_app_timer_id canceled = 0u;
    assert(wui_tk_app_timer(NULL, 0u, unexpected_task, NULL, &canceled) == WUI_TK_OK);
    assert(canceled && wui_tk_app_cancel_timer(app, canceled));
    assert(!wui_tk_app_cancel_timer(app, canceled));
    pthread_t worker;
    assert(pthread_create(&worker, NULL, post_from_worker, test) == 0);
    assert(pthread_join(worker, NULL) == 0);
}

static void stop_tasks(void *userdata) {
    task_case *test = userdata;
    assert(wui_tk_app_post(test->app, unexpected_task, NULL) == WUI_TK_ERR_INVALID_ARG);
}

static void run_tasks_while_suspended(void) {
    g_host = (fake_host){ .mode = MODE_TASKS, .refresh_ns = FAST_REFRESH_NS };
    wui_tk_session *session = wui_tk_session_create();
    assert(session && wui_tk_session_start(session, 32) == WUI_TK_OK);
    task_case test = {.root = wui_tk_column_new(NULL)};
    assert(test.root && wui_tk_widget_set_class(test.root, "task-root") == WUI_TK_OK);
    assert(wui_tk_app_run(&(wui_tk_app_desc){
        .root = test.root,
        .fonts = g_shared_fonts,
        .renderer = WUI_TK_APP_RENDERER_CPU,
        .theme = WUI_TK_THEME_LIGHT,
        .css = ".task-root { color: var(--text); }",
        .userdata = &test,
        .observer = wui_tk_session_observer(session),
        .start = start_tasks,
        .stop = stop_tasks,
    }) == WUI_TK_OK);
    assert(test.calls == 4u);
    char *trace = read_session_trace(session);
    assert(strstr(trace, "UI task") && strstr(trace, "Timer overdue"));
    free(trace);
    wui_tk_session_destroy(session);
}

static void count_css_error(const wui_tk_css_diagnostic *diagnostic, void *userdata) {
    assert(diagnostic->line == 1u && diagnostic->kind == WUI_TK_CSS_DIAG_INVALID_SYNTAX);
    ++*(unsigned *)userdata;
}

static void invalid_app_css_test(void) {
    g_host = (fake_host){0};
    unsigned errors = 0;
    wui_tk_widget root;
    wui_tk_widget_init(&root, NULL, NULL);
    assert(wui_tk_app_run(&(wui_tk_app_desc){
        .root = &root,
        .renderer = WUI_TK_APP_RENDERER_CPU,
        .css = ".broken { color: red;",
        .css_diagnostic = count_css_error,
        .userdata = &errors,
    }) == WUI_TK_ERR_VALIDATION);
    assert(errors == 1u && !g_host.window && wui_tk_widget_is_destroyed(&root));
}

static void idle_prepare(wui_tk_widget *widget) {
    fake_host *h = widget->userdata;
    if (h) {
        ++h->root_prepares;
    }
}

static uint64_t idle_tick(wui_tk_widget *widget, uint64_t now_ms) {
    (void)now_ms;
    fake_host *h = widget->userdata;
    if (h) {
        wui_tk_app_info info = {0};
        wui_tk_app_get_info(h->app, &info);
        h->tick_frame_index = info.frame_index;
    }
    return 0u;
}

static void run_idle_hover_and_cursor_test(wui_tk_app_renderer renderer, fake_mode mode) {
    static const wui_tk_widget_ops ops = {
        .name = "IdleHoverRoot",
        .prepare = idle_prepare,
        .tick = idle_tick,
        .event = request_on_key,
    };
    memset(&g_host, 0, sizeof(g_host));
    g_host.mode = mode;
    g_host.refresh_ns = FAST_REFRESH_NS;

    wui_tk_widget root;
    wui_tk_widget_init(&root, &ops, &g_host);
    wui_tk_widget *col = wui_tk_column_new(&root);
    assert(col);
    assert(wui_tk_widget_set_class(col, "stretch-col") == WUI_TK_OK);
    wui_tk_widget_set_fixed_size(col, wui_tk_vec2i_make(DAMAGE_W, DAMAGE_H));

    g_host.plain_a = wui_tk_label_new(col, "Alpha");
    g_host.plain_b = wui_tk_label_new(col, "Beta");
    g_host.empty_box = wui_tk_column_new(col);
    g_host.input = wui_tk_input_new(col, "");
    g_host.sel_label = wui_tk_label_new(col, "Selectable");
    g_host.button = wui_tk_button_new(col, "Press");
    assert(g_host.plain_a && g_host.plain_b && g_host.empty_box &&
           g_host.input && g_host.sel_label && g_host.button);
    wui_tk_widget_set_fixed_size(g_host.empty_box, wui_tk_vec2i_make(DAMAGE_W, 20));
    wui_tk_widget_set_fixed_size(wui_tk_input_widget(g_host.input), wui_tk_vec2i_make(160, 24));
    wui_tk_label_set_selectable(g_host.sel_label, true);
    wui_tk_widget_set_fixed_size(wui_tk_button_widget(g_host.button), wui_tk_vec2i_make(120, 24));

    wui_tk_session *session = wui_tk_session_create();
    assert(session && wui_tk_session_start(session, 256) == WUI_TK_OK);
    wui_tk_session_set_live(session, true);
    assert(wui_tk_app_run(&(wui_tk_app_desc){
        .title = "Idle hover and empty damage",
        .root = &root,
        .observer = wui_tk_session_observer(session),
        .fonts = g_shared_fonts,
        .renderer = renderer,
        .css = ".stretch-col { align-items: stretch; }",
        .start = store_app,
        .userdata = &g_host,
    }) == WUI_TK_OK);
    assert(g_host.idle_done);
    bool feedback = renderer == WUI_TK_APP_RENDERER_CPU;
    wui_tk_session_timing timing = wui_tk_session_get_timing(session);
    assert(timing.has_input_present && timing.has_input_screen == feedback);
    char *trace = read_session_trace(session);
    assert(count_matches(trace, "\"name\":\"Pointer move\"") == 84u);
    assert(count_matches(trace, "\"cat\":\"input\"") == 87u);
    assert(strstr(trace, "\"name\":\"Drop\"") && !strstr(trace, "private"));
    assert(strstr(trace, "\"name\":\"Key repeat\""));
    assert(count_matches(trace, "No redraw requested") == 85u);
    assert(count_matches(trace, "\"reason\":\"No damage\"") == 2u);
    assert(count_matches(trace, "\"cat\":\"frame\"") == 5u);
    assert(count_matches(trace, "\"cat\":\"present\"") == 3u);
    assert(count_matches(trace, "\"planned_start_us\":") == 5u);
    assert(strstr(trace, "\"refresh_us\":5000.000"));
    /* The key repeat and button hover request frames. Only the hover reaches present. */
    assert(count_matches(trace, "\"input_us\":") == (feedback ? 4u : 3u));
    assert(count_matches(trace, "\"input_to_present_us\":") == 1u);
    assert(count_matches(trace, "\"input_to_screen_us\":") == (feedback ? 1u : 0u));
    free(trace);
    wui_tk_session_destroy(session);
}

int main(void) {
    bool fc_retained = wui_tk_test_fc_retain();
    assert(wui_tk_font_new_session(&g_shared_fonts) == WUI_TK_OK);
    bool fc_pinned = wui_tk_test_fc_pin(g_shared_fonts);
    wui_tk_app_set_test_window_ops(&fake_ops);
    wui_tk_status status = run_mode(MODE_LATE_REPORTS, FAST_REFRESH_NS, 11u * MS);
    if (status == WUI_TK_ERR_UNSUPPORTED) {
        fputs("frame scheduling: the CPU renderer is unavailable\n", stderr);
        wui_tk_app_set_test_window_ops(NULL);
        wui_tk_test_fc_unpin(g_shared_fonts, fc_pinned);
        wui_tk_font_done_session(g_shared_fonts);
        g_shared_fonts = NULL;
        wui_tk_test_fc_release(fc_retained);
        return 77;
    }
    assert(status == WUI_TK_OK);
    test_late_reports();
    assert(run_mode(MODE_EVENT_BURST, FAST_REFRESH_NS, 4u * MS) == WUI_TK_OK);
    test_event_burst();
    assert(run_mode(MODE_WITHHELD, REFRESH_NS, 2u * MS) == WUI_TK_OK);
    test_withheld();
    assert(run_mode(MODE_DAMAGE, DAMAGE_REFRESH_NS, 0u) == WUI_TK_OK);
    test_damage();
    assert(run_mode(MODE_DAMAGE_TRIGGERS, DAMAGE_REFRESH_NS, 0u) == WUI_TK_OK);
    test_damage_triggers();
    assert(run_mode(MODE_BLOCKED_PUMP, REFRESH_NS, 0u) == WUI_TK_ERR_OUT_OF_MEMORY &&
           g_host.blocked_done);
    run_tasks_while_suspended();
#ifdef __linux__
    test_desktop_theme();
#endif
    invalid_app_css_test();
    run_idle_hover_and_cursor_test(WUI_TK_APP_RENDERER_CPU, MODE_IDLE_HOVER_AND_CURSOR);
#ifdef WUI_TK_ENABLE_CELL_GRID
    run_idle_hover_and_cursor_test(WUI_TK_APP_RENDERER_VULKAN, MODE_GPU_EMPTY_DAMAGE);
#endif
    wui_tk_app_set_test_window_ops(NULL);
    wui_tk_test_fc_unpin(g_shared_fonts, fc_pinned);
    wui_tk_font_done_session(g_shared_fonts);
    g_shared_fonts = NULL;
    wui_tk_test_fc_release(fc_retained);
    return 0;
}
