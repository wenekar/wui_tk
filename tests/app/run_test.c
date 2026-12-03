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

typedef struct retained_test {
    wui_tk_app *app;
    wui_tk_button *button;
    thrd_t worker;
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

static int request_frame(void *userdata) {
    retained_test *test = userdata;
    thrd_sleep(&(struct timespec){ .tv_nsec = 150000000L }, NULL);
    atomic_store(&test->woken, true);
    wui_tk_app_request_frame(test->app);
    return 0;
}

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
        assert(thrd_join(test->worker, NULL) == thrd_success);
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
        assert(thrd_create(&test->worker, request_frame, test) == thrd_success);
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

int main(void) {
    assert(wui_tk_app_fonts(NULL) == NULL);
    assert(wui_tk_app_run(&(wui_tk_app_desc){ .title = "Missing root" }) == WUI_TK_ERR_INVALID_ARG);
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
    return 0;
}
