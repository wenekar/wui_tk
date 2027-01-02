#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "wui_tk/app.h"
#include "app/testing.h"
#include "../common/session_trace.h"
#if defined(WUI_TK_ENABLE_VULKAN) && defined(WUI_TK_ENABLE_CELL_GRID)
#include "render/gpu/vulkan/internal.h"
#endif

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <pthread.h>
#  include <time.h>
#endif
#ifdef WUI_TK_TEST_HAS_SDL3
#include <SDL3/SDL.h>
#endif

typedef struct retained_test {
    wui_tk_app *app;
    wui_tk_button *button;
#ifdef _WIN32
    HANDLE worker;
#else
    pthread_t worker;
#endif
    atomic_bool woken;
    bool worker_started;
    bool dispatched;
    bool stopped;
    unsigned clicks;
    unsigned starts;
    unsigned closes;
    unsigned obs_focus_calls;
    unsigned obs_focus_true;
    unsigned obs_focus_false;
    bool obs_first_focus;
    bool obs_saw_focus;
    bool obs_last_focus;
    bool obs_focus_info_live;
    unsigned obs_fullscreen_calls;
    bool obs_last_fullscreen;
    bool obs_fullscreen_info_live;
    unsigned obs_key_inputs;
    wui_tk_app_surface surface;
} retained_test;

static void obs_on_focus(void *userdata, bool focused) {
    retained_test *test = userdata;
    wui_tk_app_info info = {0};
    wui_tk_app_get_info(NULL, &info);
    assert(info.surface != WUI_TK_APP_SURFACE_AUTO && info.renderer != WUI_TK_APP_RENDERER_AUTO);
    assert(info.size.x > 0 && info.pixel_size.x > 0 && info.dpr > 0.0f);
    test->obs_focus_info_live = true;
    if (!test->obs_saw_focus) {
        test->obs_saw_focus = true;
        test->obs_first_focus = focused;
    }
    ++test->obs_focus_calls;
    if (focused) {
        ++test->obs_focus_true;
    } else {
        ++test->obs_focus_false;
    }
    test->obs_last_focus = focused;
}

static void obs_on_fullscreen(void *userdata, bool fullscreen) {
    retained_test *test = userdata;
    wui_tk_app_info info = {0};
    wui_tk_app_get_info(NULL, &info);
    assert(info.surface != WUI_TK_APP_SURFACE_AUTO && info.renderer != WUI_TK_APP_RENDERER_AUTO);
    assert(info.size.x > 0 && info.pixel_size.x > 0 && info.dpr > 0.0f);
    test->obs_fullscreen_info_live = true;
    ++test->obs_fullscreen_calls;
    test->obs_last_fullscreen = fullscreen;
}

static void obs_on_key_input(void *userdata) {
    retained_test *test = userdata;
    ++test->obs_key_inputs;
}

#ifdef _WIN32
static DWORD WINAPI request_frame(LPVOID userdata) {
    retained_test *test = userdata;
    Sleep(150);
    atomic_store(&test->woken, true);
    wui_tk_app_request_frame(test->app);
    return 0;
}
#else
static void *request_frame(void *userdata) {
    retained_test *test = userdata;
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 150000000L };
    (void)nanosleep(&ts, NULL);
    atomic_store(&test->woken, true);
    wui_tk_app_request_frame(test->app);
    return NULL;
}
#endif

static void retained_start(wui_tk_app *app, void *userdata) {
    retained_test *test = userdata;
    assert(app != NULL);
    ++test->starts;
    test->app = app;
    wui_tk_app_info info = {0};
    wui_tk_app_get_info(NULL, &info);
    assert(info.surface != WUI_TK_APP_SURFACE_AUTO && info.renderer != WUI_TK_APP_RENDERER_AUTO);
    assert(info.size.x > 0 && info.pixel_size.x > 0 && info.dpr > 0.0f);
    assert(test->obs_fullscreen_calls == 1u && test->obs_fullscreen_info_live);
    assert(test->obs_focus_calls <= 1u && test->obs_focus_false == 0u);
    if (test->obs_saw_focus) {
        assert(test->obs_first_focus && test->obs_focus_info_live);
    }
    test->surface = info.surface;
    wui_tk_app_set_title(app, "Retained runner (started)");
    wui_tk_app_set_title(NULL, "Retained runner (active)");
    wui_tk_native_window native = wui_tk_app_native_window(NULL);
    assert((unsigned)native.kind <= (unsigned)WUI_TK_NATIVE_WINDOW_HWND);
    wui_tk_font_session *fonts = wui_tk_app_fonts(app);
    assert(fonts != NULL && wui_tk_app_fonts(NULL) == fonts);
}

static void retained_stop(void *userdata) {
    retained_test *test = userdata;
    if (test->worker_started) {
#ifdef _WIN32
        assert(WaitForSingleObject(test->worker, INFINITE) == WAIT_OBJECT_0);
        assert(CloseHandle(test->worker));
#else
        assert(pthread_join(test->worker, NULL) == 0);
#endif
    }
    test->stopped = true;
}

static bool retained_close(void *userdata) {
    retained_test *test = userdata;
    ++test->closes;
    return test->closes >= 2u;
}

static void activated(wui_tk_button *button, void *userdata) {
    retained_test *test = userdata;
    assert(button == test->button);
    ++test->clicks;
    wui_tk_app_request_quit(NULL);
}

static void dispatch_enter(wui_tk_surface *surface, void *userdata) {
    retained_test *test = userdata;
#ifdef WUI_TK_TEST_HAS_SDL3
    if (test->surface == WUI_TK_APP_SURFACE_SDL3) {
        SDL_Event close_ev = { .window = { .type = SDL_EVENT_WINDOW_CLOSE_REQUESTED } };
        assert(SDL_PushEvent(&close_ev));
        SDL_Event fs_on = { .window = { .type = SDL_EVENT_WINDOW_ENTER_FULLSCREEN } };
        SDL_Event fs_off = { .window = { .type = SDL_EVENT_WINDOW_LEAVE_FULLSCREEN } };
        assert(SDL_PushEvent(&fs_on));
        assert(SDL_PushEvent(&fs_off));
        SDL_Event focus_gain = { .window = { .type = SDL_EVENT_WINDOW_FOCUS_GAINED } };
        SDL_Event focus_lost = { .window = { .type = SDL_EVENT_WINDOW_FOCUS_LOST } };
        assert(SDL_PushEvent(&focus_gain));
        assert(SDL_PushEvent(&focus_gain));
        assert(SDL_PushEvent(&focus_lost));
        assert(SDL_PushEvent(&focus_lost));
        assert(SDL_PushEvent(&focus_gain));
        SDL_Event key = { .key = { .type = SDL_EVENT_KEY_DOWN, .key = SDLK_TAB, .down = true } };
        assert(SDL_PushEvent(&key));
        SDL_Event repeat_key = { .key = {
            .type = SDL_EVENT_KEY_DOWN, .key = SDLK_A, .down = true, .repeat = true,
        } };
        assert(SDL_PushEvent(&repeat_key));
        SDL_Event release_key = { .key = { .type = SDL_EVENT_KEY_UP, .key = SDLK_A, .down = false } };
        assert(SDL_PushEvent(&release_key));
        key.key.key = SDLK_RETURN;
        assert(SDL_PushEvent(&key));
        return;
    }
#endif
    assert(wui_tk_surface_focus_next(surface));
    assert(wui_tk_surface_focused(surface) == wui_tk_button_widget(test->button));
    wui_tk_ui_event event = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER, .action = WUI_TK_UI_KEY_PRESS },
        wui_tk_time_now_ns() / UINT64_C(1000000));
    assert(wui_tk_surface_dispatch(surface, &event));
}

static uint64_t retained_tick(wui_tk_widget *root, uint64_t now_ms) {
    (void)now_ms;
    retained_test *test = root->userdata;
    if (!test->worker_started) {
#ifdef _WIN32
        test->worker = CreateThread(NULL, 0, request_frame, test, 0, NULL);
        assert(test->worker != NULL);
#else
        assert(pthread_create(&test->worker, NULL, request_frame, test) == 0);
#endif
        test->worker_started = true;
    } else if (atomic_load(&test->woken) && !test->dispatched) {
        wui_tk_app_info info = {0};
        wui_tk_app_get_info(test->app, &info);
        assert(info.frame_index > 1u && info.render_ms > 0.0);
        test->dispatched = true;
        assert(wui_tk_surface_post(wui_tk_widget_surface(root), dispatch_enter, test));
    }
    return 0u;
}

static wui_tk_status run_retained(void) {
    static const wui_tk_widget_ops ops = { .name = "AppTestRoot", .tick = retained_tick };
    retained_test test = {0};
    atomic_init(&test.woken, false);
    wui_tk_widget root;
    wui_tk_widget_init(&root, &ops, &test);
    test.button = wui_tk_button_new(&root, "Retained runner");
    assert(test.button);
    wui_tk_button_on_click(test.button, activated, &test);
    wui_tk_host_observer observer = {
        .on_focus = obs_on_focus,
        .on_fullscreen = obs_on_fullscreen,
        .on_key_input = obs_on_key_input,
        .userdata = &test,
    };
    wui_tk_status status = wui_tk_app_run(&(wui_tk_app_desc){
        .title = "Retained runner",
        .root = &root,
        .observer = &observer,
        .userdata = &test,
        .start = retained_start,
        .stop = retained_stop,
        .close = retained_close,
    });
    assert(test.starts == (status == WUI_TK_OK ? 1u : 0u));
    assert(test.clicks == (status == WUI_TK_OK ? 1u : 0u));
    if (status == WUI_TK_OK) {
        assert(test.worker_started && test.stopped);
        assert(test.obs_fullscreen_calls >= 1u && test.obs_fullscreen_info_live);
        if (test.obs_saw_focus) {
            assert(test.obs_first_focus && test.obs_focus_info_live);
        }
#ifdef WUI_TK_TEST_HAS_SDL3
        if (test.surface == WUI_TK_APP_SURFACE_SDL3) {
            assert(test.closes == 1u);
            assert(test.obs_fullscreen_calls == 3u && !test.obs_last_fullscreen);
            assert(test.obs_focus_true == 2u && test.obs_focus_false == 1u && test.obs_last_focus);
            assert(test.obs_key_inputs == 2u);
        }
#endif
    } else {
        assert(test.obs_fullscreen_calls == 0u);
        assert(test.obs_focus_calls == 0u);
        assert(test.obs_key_inputs == 0u);
    }
    return status;
}

static void borrowed_fonts_start(wui_tk_app *app, void *userdata) {
    wui_tk_font_session *expected = userdata;
    assert(wui_tk_app_fonts(app) == expected);
    assert(wui_tk_app_fonts(NULL) == expected);
    wui_tk_app_request_quit(app);
}

static wui_tk_status run_borrowed_fonts(void) {
    wui_tk_font_session *caller_fonts = NULL;
    assert(wui_tk_font_new_session(&caller_fonts) == WUI_TK_OK);
    const wui_tk_font_settings want = { .cell_size_pt = 13 };
    assert(wui_tk_font_set_settings(caller_fonts, &want) == WUI_TK_OK);

    wui_tk_widget root;
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_status status = wui_tk_app_run(&(wui_tk_app_desc){
        .title = "Borrowed fonts",
        .root = &root,
        .fonts = caller_fonts,
        .userdata = caller_fonts,
        .start = borrowed_fonts_start,
    });
    /* Caller's borrowed session must stay alive and keep its settings after app exit. */
    wui_tk_font_settings after = {0};
    assert(wui_tk_font_get_settings(caller_fonts, &after) == WUI_TK_OK);
    assert(after.cell_size_pt == 13);
    assert(wui_tk_app_fonts(NULL) == NULL);
    wui_tk_font_done_session(caller_fonts);
    return status;
}

/* WUI_TK_TEST_PRESENTED selects the reports that the window host and renderer under test
 * deliver: "shown" requires tracked frames, and on Wayland a shown frame within
 * PRESENTED_FRAMES frames, shown frames at most 3 refreshes apart on average, and a mean frame
 * start to display time below 3 refreshes; "none" requires that no frame is tracked; "any" or
 * an unset value accepts any number of tracked frames. WUI_TK_TEST_REFRESH_NS, when set, is the
 * refresh interval that every shown frame reports. Every tracked frame reports exactly once
 * before wui_tk_app_run() returns. */
#define PRESENTED_FRAMES 60u
/* Shown frames after which the run ends early; later frames start from a refresh phase. */
#define PRESENTED_SHOWN 8u

typedef struct presented_test {
    uint64_t frame_start_ns;
    uint64_t refresh_ns;
    unsigned frames;
    unsigned begins;
    bool wayland;
    bool x11_vulkan;
    bool x11_cpu;
    bool rendered_vulkan;
    bool feedback;
    atomic_uint reports;
    atomic_uint shown;
    _Atomic uint64_t display_ns;
    /* Presentation times of the first and the newest shown frame, and the refresh interval
     * of the newest one. */
    _Atomic uint64_t first_presented_ns;
    _Atomic uint64_t last_presented_ns;
    _Atomic uint64_t shown_refresh_ns;
} presented_test;

/* Tags each frame with its start time, which the frame's report returns as its token. */
static uint64_t presented_begin(void *userdata) {
    presented_test *test = userdata;
    ++test->begins;
    assert(test->frame_start_ns != 0u);
    return test->frame_start_ns;
}

static void presented_report(void *userdata, const wui_tk_host_presentation *info) {
    presented_test *test = userdata;
    assert(info->token != 0u && info->received_ns != 0u);
    assert(info->discarded == (info->presented_ns == 0u));
    if (!info->discarded) {
        assert(info->presented_ns >= info->token);
        assert(info->received_ns + UINT64_C(1000000) >= info->presented_ns);
        assert(!test->refresh_ns || info->refresh_ns == test->refresh_ns);
        if (test->x11_vulkan) {
            /* U6=a: X11 hosts rewrite Vulkan reports to ESTIMATED + FIXED_RATE and clear
             * VSYNC, VARIABLE_RATE, and hardware timing bits. */
            const uint32_t want = WUI_TK_HOST_PRESENT_ESTIMATED | WUI_TK_HOST_PRESENT_FIXED_RATE;
            const uint32_t forbid = WUI_TK_HOST_PRESENT_VSYNC |
                                    WUI_TK_HOST_PRESENT_VARIABLE_RATE |
                                    WUI_TK_HOST_PRESENT_HW_CLOCK |
                                    WUI_TK_HOST_PRESENT_HW_COMPLETION;
            assert((info->flags & want) == want);
            assert((info->flags & forbid) == 0u);
        } else if (test->x11_cpu) {
            /* X11 CPU PresentPixmap uses SHM copies, which report ESTIMATED without VSYNC
             * or hardware timing flags. */
            const uint32_t forbid = WUI_TK_HOST_PRESENT_VSYNC |
                                    WUI_TK_HOST_PRESENT_HW_CLOCK |
                                    WUI_TK_HOST_PRESENT_HW_COMPLETION;
            assert((info->flags & WUI_TK_HOST_PRESENT_ESTIMATED) != 0u);
            assert((info->flags & forbid) == 0u);
        }
        atomic_fetch_add(&test->display_ns, info->presented_ns - info->token);
        uint64_t none = 0u;
        (void)atomic_compare_exchange_strong(&test->first_presented_ns, &none, info->presented_ns);
        atomic_store(&test->last_presented_ns, info->presented_ns);
        atomic_store(&test->shown_refresh_ns, info->refresh_ns);
        atomic_fetch_add(&test->shown, 1u);
    }
    atomic_fetch_add(&test->reports, 1u);
}

static uint64_t presented_tick(wui_tk_widget *root, uint64_t now_ms) {
    presented_test *test = root->userdata;
    test->frame_start_ns = wui_tk_time_now_ns();
    wui_tk_app_info info = {0};
    wui_tk_app_get_info(NULL, &info);
    if (test->frames == 0u) {
        test->wayland = info.platform.len == 7u &&
                        (!memcmp(info.platform.data, "Wayland", 7u) ||
                         !memcmp(info.platform.data, "wayland", 7u));
        bool x11 = info.platform.len == 3u &&
                   (!memcmp(info.platform.data, "X11", 3u) ||
                    !memcmp(info.platform.data, "x11", 3u));
        test->x11_vulkan = x11 && info.renderer == WUI_TK_APP_RENDERER_VULKAN;
        test->x11_cpu = x11 && info.renderer == WUI_TK_APP_RENDERER_CPU;
    }
    test->rendered_vulkan |= info.renderer == WUI_TK_APP_RENDERER_VULKAN && info.frame_index > 0u;
    test->feedback |= wui_tk_app_test_has_gpu_feedback();
    if (++test->frames >= PRESENTED_FRAMES || atomic_load(&test->shown) >= PRESENTED_SHOWN) {
        wui_tk_app_request_quit(NULL);
        return 0u;
    }
    return now_ms + 1u;
}

static wui_tk_status run_presented(void) {
    static const wui_tk_widget_ops ops = { .name = "AppPresentedRoot", .tick = presented_tick };
    const char *expect = getenv("WUI_TK_TEST_PRESENTED");
    const char *refresh = getenv("WUI_TK_TEST_REFRESH_NS");
    presented_test test = { .refresh_ns = refresh ? strtoull(refresh, NULL, 10) : 0u };
    atomic_init(&test.reports, 0u);
    atomic_init(&test.shown, 0u);
    atomic_init(&test.display_ns, 0u);
    atomic_init(&test.first_presented_ns, 0u);
    atomic_init(&test.last_presented_ns, 0u);
    atomic_init(&test.shown_refresh_ns, 0u);
    wui_tk_widget root;
    wui_tk_widget_init(&root, &ops, &test);
    wui_tk_host_observer observer = {
        .begin_present = presented_begin,
        .on_presented = presented_report,
        .userdata = &test,
    };
    wui_tk_status status = wui_tk_app_run(&(wui_tk_app_desc){
        .title = "Presentation reports",
        .root = &root,
        .observer = &observer,
    });
    if (status != WUI_TK_OK) {
        return status;
    }
    unsigned reports = atomic_load(&test.reports);
    unsigned shown = atomic_load(&test.shown);
    uint64_t display_ns = shown ? atomic_load(&test.display_ns) / shown : 0u;
    uint64_t interval_ns = shown > 1u ? (atomic_load(&test.last_presented_ns) -
                                         atomic_load(&test.first_presented_ns)) / (shown - 1u)
                                      : 0u;
    uint64_t refresh_ns = atomic_load(&test.shown_refresh_ns);
    fprintf(stderr, "Presentation reports: %u frames, %u tracked, %u reported, %u shown, "
            "%.2f ms mean frame start to display, %.2f ms mean interval between shown frames, "
            "%.2f ms refresh\n", test.frames, test.begins, reports, shown, (double)display_ns / 1e6,
            (double)interval_ns / 1e6, (double)refresh_ns / 1e6);
    assert(reports == test.begins);
    /* A Vulkan driver without VK_EXT_present_timing can submit every frame
     * but cannot give the observer a presentation timestamp. */
    bool optional = expect && !strcmp(expect, "if-supported");
    if (optional) assert(test.rendered_vulkan);
    if (optional && !test.feedback) {
        assert(test.frames == PRESENTED_FRAMES && !test.begins && !reports && !shown);
    } else if (expect && !strcmp(expect, "none")) {
        assert(test.begins == 0u);
    } else if (optional || (expect && !strcmp(expect, "shown"))) {
        assert(test.begins > 0u);
        if (test.wayland) {
            assert(shown > 0u);
            /* Frames that wait the whole report guard, at least 4 refreshes, exceed the
             * interval bound, and a queue of 3 or more frames ahead of the display exceeds the
             * frame start to display bound. */
            assert(!refresh_ns || interval_ns < 3u * refresh_ns);
            assert(!refresh_ns || display_ns < 3u * refresh_ns);
        } else if (test.x11_vulkan || test.x11_cpu) {
            /* Ensures X11 Vulkan U6=a and X11 CPU PresentPixmap flag checks ran on at
             * least one shown frame. */
            assert(shown > 0u);
        }
    }
    return status;
}

static bool recorded_event(wui_tk_widget *root, const wui_tk_custom_event *event) {
    if (event->raw->kind != WUI_TK_EVENT_TEXT) {
        return false;
    }
    wui_tk_app_request_frame(root->userdata);
    return true;
}

static void recorded_start(wui_tk_app *app, void *userdata) {
    wui_tk_widget *root = userdata;
    root->userdata = app;
    wui_tk_ui_event event = wui_tk_ui_event_text("private", 7u, 0u);
    assert(wui_tk_surface_dispatch(wui_tk_widget_surface(root), &event));
}

static uint64_t recorded_tick(wui_tk_widget *root, uint64_t now_ms) {
    wui_tk_app_info info = {0};
    wui_tk_app_get_info(root->userdata, &info);
    if (info.frame_index >= 4u) {
        wui_tk_app_request_quit(root->userdata);
        return 0u;
    }
    return now_ms + 1u;
}

static wui_tk_status run_recorded(void) {
    static const wui_tk_widget_ops ops = {
        .name = "RecordedRoot", .event = recorded_event, .tick = recorded_tick,
    };
    wui_tk_session *session = wui_tk_session_create();
    assert(session && wui_tk_session_start(session, 256) == WUI_TK_OK);
    wui_tk_widget root;
    wui_tk_widget_init(&root, &ops, NULL);
    wui_tk_status status = wui_tk_app_run(&(wui_tk_app_desc){
        .title = "Recorded runner",
        .root = &root,
        .observer = wui_tk_session_observer(session),
        .start = recorded_start,
        .userdata = &root,
    });
    if (status == WUI_TK_OK) {
        char *trace = read_session_trace(session);
        assert(strstr(trace, "\"name\":\"Text input\"") && !strstr(trace, "private"));
        assert(strstr(trace, "\"cat\":\"frame\"") && strstr(trace, "\"cat\":\"render\""));
        assert(strstr(trace, "\"cat\":\"present\"") && strstr(trace, "\"input_us\":"));
        assert(strstr(trace, "\"reason\":\"Window closing\""));
        free(trace);
    }
    wui_tk_session_destroy(session);
    return status;
}

#if defined(WUI_TK_ENABLE_VULKAN) && defined(WUI_TK_ENABLE_CELL_GRID)
/* Reject an acquire after the first frame. A surface loss leaves the
 * dispatch table in place. A device loss must replace it. */
static PFN_vkAcquireNextImageKHR acquire_next;
static VkResult loss;
static bool injected, feedback;
static unsigned ticks, resumed;
static const void *window_state;

static VKAPI_ATTR VkResult VKAPI_CALL fail_acquire(
    VkDevice device, VkSwapchainKHR chain, uint64_t timeout, VkSemaphore sem,
    VkFence fence, uint32_t *index) {
    if (!injected) {
        injected = true;
        return loss;
    }
    return acquire_next(device, chain, timeout, sem, fence, index);
}

static uint64_t recovery_tick(wui_tk_widget *root, uint64_t now_ms) {
    (void)root;
    const wui_tk_app_window *window = wui_tk_app_test_window();
    wui_tk_gpu_context *gpu = wui_tk_renderer_gpu(window->renderer);
    if (++ticks == 1u) {
        return now_ms + 1u;
    }
    if (ticks == 2u) {
        assert(gpu && window->drawable.vk_surface);
        window_state = window->state;
        acquire_next = gpu->vk.AcquireNextImageKHR;
        gpu->vk.AcquireNextImageKHR = fail_acquire;
        /* The runner must schedule the retry without another UI request. */
        return 0u;
    }
    assert(window->state == window_state);
    if (ticks == 3u) {
        /* The next tick must never expose a retired attachment. */
        assert(injected && !window->drawable.vk_surface);
        assert((gpu != NULL) == (loss == VK_ERROR_SURFACE_LOST_KHR));
    }
    if (window->drawable.vk_surface && ++resumed == 2u) {
        assert(gpu);
        feedback = wui_tk_app_test_has_gpu_feedback();
        assert((gpu->vk.AcquireNextImageKHR == fail_acquire) == (loss == VK_ERROR_SURFACE_LOST_KHR));
        wui_tk_app_request_quit(NULL);
        return 0u;
    }
    return now_ms + 10u;
}

static void test_vulkan_recovery(VkResult error) {
    static const wui_tk_widget_ops ops = { .name = "RecoveryRoot", .tick = recovery_tick };
    wui_tk_widget root;
    wui_tk_widget_init(&root, &ops, NULL);
    wui_tk_session *session = wui_tk_session_create();
    assert(session && wui_tk_session_start(session, 512) == WUI_TK_OK);
    loss = error;
    injected = false;
    ticks = resumed = 0u;
    assert(wui_tk_app_run(&(wui_tk_app_desc){
        .title = "Vulkan recovery",
        .root = &root,
        .observer = wui_tk_session_observer(session),
    }) == WUI_TK_OK);
    char *trace = read_session_trace(session);
    const char *submit = feedback ? "\"name\":\"Submit\"" : "\"name\":\"Submitted without feedback\"";
    const char *before = strstr(trace, submit);
    const char *retry = before ? strstr(before, "\"name\":\"Retry scheduled\"") : NULL;
    assert(retry && strstr(retry, submit));
    free(trace);
    wui_tk_session_destroy(session);
}
#endif

static void test_present_env_invalid(void) {
    const char *prev = getenv("WUI_TK_PRESENT");
    char saved[64] = {0};
    bool had_prev = prev != NULL;
    if (had_prev) {
        snprintf(saved, sizeof(saved), "%s", prev);
    }
#ifdef _WIN32
    assert(_putenv_s("WUI_TK_PRESENT", "bogus") == 0);
#else
    assert(setenv("WUI_TK_PRESENT", "bogus", 1) == 0);
#endif
    wui_tk_widget root;
    wui_tk_widget_init(&root, NULL, NULL);
    assert(wui_tk_app_run(&(wui_tk_app_desc){ .title = "Invalid present", .root = &root }) ==
           WUI_TK_ERR_INVALID_ARG);
#ifdef _WIN32
    assert(_putenv_s("WUI_TK_PRESENT", had_prev ? saved : "") == 0);
#else
    if (had_prev) {
        assert(setenv("WUI_TK_PRESENT", saved, 1) == 0);
    } else {
        assert(unsetenv("WUI_TK_PRESENT") == 0);
    }
#endif
}

int main(void) {
    assert(wui_tk_app_fonts(NULL) == NULL);
    assert(wui_tk_app_run(&(wui_tk_app_desc){ .title = "Missing root" }) == WUI_TK_ERR_INVALID_ARG);
    test_present_env_invalid();
#ifdef __linux__
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY") && !getenv("SDL_VIDEODRIVER")) {
        return 77;
    }
#endif
    wui_tk_status status = run_retained();
    if (status == WUI_TK_ERR_UNSUPPORTED) {
        return 77;
    }
    if (status != WUI_TK_OK) {
        fprintf(stderr, "Retained runner: %s\n", wui_tk_status_string(status));
        return 1;
    }
    assert(wui_tk_app_fonts(NULL) == NULL);
    status = run_borrowed_fonts();
    if (status != WUI_TK_OK) {
        fprintf(stderr, "Borrowed fonts runner: %s\n", wui_tk_status_string(status));
        return 1;
    }
    status = run_presented();
    if (status != WUI_TK_OK) {
        fprintf(stderr, "Presentation runner: %s\n", wui_tk_status_string(status));
        return 1;
    }
#if defined(WUI_TK_ENABLE_VULKAN) && defined(WUI_TK_ENABLE_CELL_GRID)
    const char *renderer = getenv("WUI_TK_RENDERER");
    if (renderer && !strcmp(renderer, "vulkan")) {
        test_vulkan_recovery(VK_ERROR_SURFACE_LOST_KHR);
        test_vulkan_recovery(VK_ERROR_DEVICE_LOST);
    }
#endif
    status = run_recorded();
    if (status != WUI_TK_OK) {
        fprintf(stderr, "Recorded runner: %s\n", wui_tk_status_string(status));
        return 1;
    }
    return 0;
}
