/* White-box tests of the application runner's frame scheduling with a fake window host that
 * commits CPU frames to a model display. The display shows a frame at the first refresh at
 * least LATCH_NS after its commit and reports it after a configurable delay. The cases cover
 * an animation whose reports arrive more than 2 refreshes after its frames start, bursts of
 * window events while a frame is outstanding, frames after idle with a withheld report, and
 * the damage that the runner passes with each CPU frame, which must contain every pixel that
 * differs from the previous committed frame. The fake host runs on the run-loop thread and
 * sleeps in real time. */

#include "app/testing.h"
#include "wui_tk/app.h"
#include "wui_tk/damage.h"
#include "wui_tk/render.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MS UINT64_C(1000000)
/* Refresh interval of the model display. */
#define REFRESH_NS (20u * MS)
#define LATCH_NS (2u * MS)
#define GUARD_NS (100u * MS)
#define MAX_FRAMES 64u
#define DAMAGE_W 320
#define DAMAGE_H 200
/* Frame whose present fails in MODE_DAMAGE, as when no buffer is free. */
#define DAMAGE_FAILED_FRAME 10u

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
    MODE_TASKS,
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
} fake_host;

static fake_host g_host;
static uint32_t g_pixels[2][DAMAGE_W * DAMAGE_H];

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

static void deliver(fake_host *h, fake_frame *f, bool discarded) {
    const wui_tk_gpu_present_hook *hook = h->window->cpu_present;
    wui_tk_gpu_present_report report = {
        .info = {
            .token = f->token,
            .presented_ns = discarded ? 0u : f->presented,
            .received_ns = now_ns(),
            .refresh_ns = (uint32_t)REFRESH_NS,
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

static wui_tk_status fake_pump(wui_tk_app_window *window, int timeout_ms) {
    fake_host *h = window->state;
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
    wui_tk_vec2i size = h->mode == MODE_DAMAGE ? (wui_tk_vec2i){ DAMAGE_W, DAMAGE_H }
                                               : (wui_tk_vec2i){ 64, 48 };
    return (wui_tk_app_geometry){ .size = size, .pixels = size, .suspended = h->mode == MODE_TASKS };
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
    (void)window;
    (void)cursor;
}

static uint64_t fake_interval(wui_tk_app_window *window) {
    (void)window;
    return REFRESH_NS;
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
    const wui_tk_gpu_present_hook *hook = window->cpu_present;
    assert(hook && h->count < MAX_FRAMES);
    wui_tk_gpu_present_info info = {
        .refresh_ns = (uint32_t)REFRESH_NS,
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
    uint64_t presented = h->phase + (at + REFRESH_NS - 1u) / REFRESH_NS * REFRESH_NS;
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
        /* Frame 0 is the first frame. A window event 20 ms after its report finds no
         * outstanding frame; one 30 ms after the commit of frame 1, whose report the display
         * withholds, waits for the guard; one 150 ms after frame 2 finds only the withheld
         * report and a commit older than the guard. */
        static const uint64_t after[] = { 0u, 30u * MS, 150u * MS };
        if (index == 0u) {
            h->event_at = presented + h->report_delay + 20u * MS;
        } else if (index < 3u) {
            h->event_at = now + after[index];
        } else {
            wui_tk_app_request_quit(NULL);
        }
    }
    return WUI_TK_OK;
}

static const wui_tk_app_window_ops fake_ops = {
    .open = fake_open,
    .close = fake_close,
    .pump = fake_pump,
    .wake = fake_wake,
    .geometry = fake_geometry,
    .cursor = fake_cursor,
    .frame_interval_ns = fake_interval,
    .present_cpu = fake_present,
};

static uint64_t schedule_tick(wui_tk_widget *root, uint64_t now_ms) {
    fake_host *h = root->userdata;
    if (h->mode == MODE_DAMAGE) {
        if (h->presents >= 32u) {
            wui_tk_app_request_quit(NULL);
            return 0u;
        }
        ++h->step;
        (void)wui_tk_label_set_textf(h->label, "Frame %u", h->step);
        wui_tk_widget_invalidate_flags(&h->block, WUI_TK_WIDGET_INVALIDATE_PAINT);
        return now_ms + 1u;
    }
    if (h->mode != MODE_LATE_REPORTS) {
        return 0u;
    }
    if (h->count >= 24u) {
        wui_tk_app_request_quit(NULL);
        return 0u;
    }
    return now_ms + 1u;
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
}

static wui_tk_status run_mode(fake_mode mode, uint64_t report_delay) {
    static const wui_tk_widget_ops ops = { .name = "ScheduleRoot", .tick = schedule_tick };
    static const wui_tk_widget_ops block_ops = {
        .name = "ScheduleBlock", .measure = measure_block, .paint = paint_block,
    };
    memset(&g_host, 0, sizeof(g_host));
    g_host.mode = mode;
    g_host.report_delay = report_delay;
    g_host.burst_left = mode == MODE_EVENT_BURST ? 15u : 0u;
    wui_tk_widget root;
    wui_tk_widget_init(&root, &ops, &g_host);
    if (mode == MODE_DAMAGE) {
        g_host.label = wui_tk_label_new(&root, "Frame 0");
        assert(g_host.label);
        wui_tk_widget_init(&g_host.block, &block_ops, &g_host);
        assert(wui_tk_widget_add_child(&root, &g_host.block));
    }
    return wui_tk_app_run(&(wui_tk_app_desc){
        .title = "Frame scheduling",
        .root = &root,
        .renderer = WUI_TK_APP_RENDERER_CPU,
    });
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
        assert(prev->deliver - prev->start > 2u * REFRESH_NS);
        targeted += f->target ? 1u : 0u;
    }
    printf("late reports: %u frames, %u targeted, %u overlaps\n", h->count, targeted, h->overlaps);
    assert(h->count >= 24u && h->overlaps == 0u);
    /* The first frame has no target, and the second frame has no phase yet. */
    assert(targeted >= h->count - 2u);
}

/* A window event 1 ms after each commit finds the previous frame outstanding; each event frame
 * waits for that report instead of queueing behind it. */
static void test_event_burst(void) {
    fake_host *h = &g_host;
    printf("event burst: %u frames, %u events, %u overlaps\n", h->count, h->events, h->overlaps);
    assert(h->count >= 16u && h->events >= 15u && h->overlaps == 0u);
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
    assert(h->presents >= 32u && h->uncovered == 0u);
    assert(h->full_after_failure && h->full >= 2u && h->partial >= 25u);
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
    g_host = (fake_host){ .mode = MODE_TASKS };
    task_case test = {.root = wui_tk_column_new(NULL)};
    assert(test.root && wui_tk_widget_set_class(test.root, "task-root") == WUI_TK_OK);
    assert(wui_tk_app_run(&(wui_tk_app_desc){
        .root = test.root,
        .renderer = WUI_TK_APP_RENDERER_CPU,
        .theme = WUI_TK_THEME_LIGHT,
        .css = ".task-root { color: var(--text); }",
        .userdata = &test,
        .start = start_tasks,
        .stop = stop_tasks,
    }) == WUI_TK_OK);
    assert(test.calls == 4u);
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

int main(void) {
    wui_tk_app_set_test_window_ops(&fake_ops);
    wui_tk_status status = run_mode(MODE_LATE_REPORTS, 44u * MS);
    if (status == WUI_TK_ERR_UNSUPPORTED) {
        fputs("frame scheduling: the CPU renderer is unavailable\n", stderr);
        return 77;
    }
    assert(status == WUI_TK_OK);
    test_late_reports();
    assert(run_mode(MODE_EVENT_BURST, 10u * MS) == WUI_TK_OK);
    test_event_burst();
    assert(run_mode(MODE_WITHHELD, 10u * MS) == WUI_TK_OK);
    test_withheld();
    assert(run_mode(MODE_DAMAGE, 2u * MS) == WUI_TK_OK);
    test_damage();
    run_tasks_while_suspended();
    invalid_app_css_test();
    wui_tk_app_set_test_window_ops(NULL);
    return 0;
}
