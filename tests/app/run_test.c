#include "wui_tk/app.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
#ifdef WUI_TK_TEST_HAS_SDL3
#include <SDL3/SDL.h>
#endif

typedef struct runner_test {
    wui_tk_app *app;
    thrd_t worker;
    atomic_bool woken;
    wui_tk_app_surface surface;
    bool started;
    bool stopped;
} runner_test;

static int request_frame(void *userdata) {
    runner_test *test = userdata;
    thrd_sleep(&(struct timespec){ .tv_nsec = 150000000L }, NULL);
    atomic_store(&test->woken, true);
    wui_tk_app_request_frame(test->app);
    return 0;
}

static void stop(void *userdata) {
    runner_test *test = userdata;
    assert(test->started);
    assert(thrd_join(test->worker, NULL) == thrd_success);
    test->stopped = true;
}

static void frame(wui_tk_app *app, wui_tk_imm_ctx *imm, void *userdata) {
    runner_test *test = userdata;
    wui_tk_app_info info;
    wui_tk_app_get_info(app, &info);
    assert(info.surface != WUI_TK_APP_SURFACE_AUTO && info.renderer != WUI_TK_APP_RENDERER_AUTO);
    assert(info.size.x > 0 && info.pixel_size.x > 0 && info.dpr > 0.0f);
    (void)wui_tk_imm_button(imm, wui_tk_cstr("App runner"), wui_tk_vec2f_make(120.0f, 32.0f));
    if (!test->started) {
        test->app = app;
        test->surface = info.surface;
        assert(thrd_create(&test->worker, request_frame, test) == thrd_success);
        test->started = true;
    } else if (atomic_load(&test->woken)) {
        assert(info.frame_index > 1u && info.render_ms > 0.0);
        wui_tk_app_request_quit(app);
    }
}

typedef struct retained_test {
    wui_tk_button *button;
    uint64_t deadline;
    unsigned clicks;
    unsigned starts;
    unsigned closes;
    wui_tk_app_surface surface;
} retained_test;

static void retained_start(wui_tk_app *app, void *userdata) {
    retained_test *test = userdata;
    assert(app != NULL);
    ++test->starts;
    wui_tk_app_info info = {0};
    wui_tk_app_get_info(NULL, &info);
    assert(info.surface != WUI_TK_APP_SURFACE_AUTO && info.renderer != WUI_TK_APP_RENDERER_AUTO);
    wui_tk_app_set_title(app, "Retained runner (started)");
    wui_tk_app_set_title(NULL, "Retained runner (active)");
    wui_tk_native_window native = wui_tk_app_native_window(NULL);
    assert((unsigned)native.kind <= (unsigned)WUI_TK_NATIVE_WINDOW_HWND);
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
        SDL_Event key = { .key = { .type = SDL_EVENT_KEY_DOWN, .key = SDLK_TAB, .down = true } };
        assert(SDL_PushEvent(&key));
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
    retained_test *test = root->userdata;
    if (test->deadline == 0u) {
        test->deadline = now_ms + 80u;
    }
    if (test->deadline > now_ms) {
        return test->deadline;
    }
    assert(wui_tk_surface_post(wui_tk_widget_surface(root), dispatch_enter, test));
    return 0u;
}

static wui_tk_status run_retained(wui_tk_app_surface surface) {
    static const wui_tk_widget_ops ops = { .name = "AppTestRoot", .tick = retained_tick };
    retained_test test = { .surface = surface };
    wui_tk_widget root;
    wui_tk_widget_init(&root, &ops, &test);
    test.button = wui_tk_button_new(&root, "Retained runner");
    assert(test.button);
    wui_tk_button_on_click(test.button, activated, &test);
    wui_tk_status status = wui_tk_app_run(&(wui_tk_app_desc){
        .root = &root,
        .userdata = &test,
        .start = retained_start,
        .close = retained_close,
    });
    assert(test.starts == (status == WUI_TK_OK ? 1u : 0u));
    assert(test.clicks == (status == WUI_TK_OK ? 1u : 0u));
#ifdef WUI_TK_TEST_HAS_SDL3
    if (status == WUI_TK_OK && surface == WUI_TK_APP_SURFACE_SDL3) {
        assert(test.closes == 1u);
    }
#endif
    return status;
}

int main(void) {
#ifdef __linux__
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY") && !getenv("SDL_VIDEODRIVER")) {
        return 77;
    }
#endif
    runner_test test = {0};
    atomic_init(&test.woken, false);
    wui_tk_status status = wui_tk_app_run(&(wui_tk_app_desc){
        .title = "App runner", .frame = frame, .userdata = &test, .stop = stop,
    });
    if (status == WUI_TK_ERR_UNSUPPORTED) {
        return 77;
    }
    if (status != WUI_TK_OK || !test.stopped) {
        fprintf(stderr, "Immediate runner: %s\n", wui_tk_status_string(status));
        return 1;
    }
    status = run_retained(test.surface);
    if (status != WUI_TK_OK) {
        fprintf(stderr, "Retained runner: %s\n", wui_tk_status_string(status));
        return 1;
    }
    return 0;
}
