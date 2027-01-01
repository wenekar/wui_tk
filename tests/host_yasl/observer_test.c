#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#include <yasl/yasl.h>
#include "../common/session_trace.h"
#include "host/pacer.h"
#include "host/yasl/internal.h"
#include "wui_tk/gpu.h"
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/platform.h"
#include "wui_tk/session.h"
#include "wui_tk/types.h"
#include "wui_tk/view.h"

struct observer_log {
    unsigned focus_calls;
    unsigned focus_true_calls;
    unsigned focus_false_calls;
    bool last_focus;

    unsigned fullscreen_calls;
    bool last_fullscreen;

    unsigned key_inputs;
};

static void log_focus(void *userdata, bool focused)
{
    struct observer_log *log = userdata;
    log->focus_calls++;
    if (focused) {
        log->focus_true_calls++;
    } else {
        log->focus_false_calls++;
    }
    log->last_focus = focused;
}

static void log_fullscreen(void *userdata, bool fullscreen)
{
    struct observer_log *log = userdata;
    log->fullscreen_calls++;
    log->last_fullscreen = fullscreen;
}

static void log_key_input(void *userdata)
{
    struct observer_log *log = userdata;
    log->key_inputs++;
}

struct reentrant_detach {
    wui_tk_yasl_host *host;
    unsigned calls;
};

static void detach_in_focus(void *userdata, bool focused)
{
    struct reentrant_detach *ctx = userdata;
    (void)focused;
    ctx->calls++;
    wui_tk_yasl_host_set_observer(ctx->host, NULL);
}

static struct yasl_event window_event(struct yasl_surface *surface, unsigned state)
{
    return (struct yasl_event){
        .type = YASL_EVENT_WINDOW,
        .surface = surface,
        .window = {
            .width = 640,
            .height = 480,
            .pixel_width = 640,
            .pixel_height = 480,
            .scale = 1.0,
            .state = state,
        },
    };
}

static struct yasl_event key_event(struct yasl_surface *surface, unsigned action)
{
    return (struct yasl_event){
        .type = YASL_EVENT_KEY,
        .surface = surface,
        .action = action,
        .key = {
            .key = YASL_KEY_A,
            .codepoint = 'a',
            .shifted = 'A',
            .text_input = YASL_KEY_TEXT_NONE,
        },
    };
}

/* Verifies focus edge triggering, unfocused window skipping on_focus(false),
 * fullscreen notifications, press-only key input notifications, value-copy
 * installation, replacement, and NULL detachment on wui_tk_yasl_host. */
static void test_yasl_host_observer(void)
{
    struct observer_log log1 = {0};
    struct observer_log log2 = {0};

    wui_tk_host_observer obs1 = {
        .on_focus = log_focus,
        .on_fullscreen = log_fullscreen,
        .on_key_input = log_key_input,
        .userdata = &log1,
    };

    /* NULL host safety. */
    wui_tk_yasl_host_set_observer(NULL, &obs1);
    wui_tk_yasl_host_set_observer(NULL, NULL);

    wui_tk_yasl_config config = { .tearing = true };
    wui_tk_yasl_host host = {0};
    wui_tk_yasl_host_init(&host, NULL, &config, NULL);
    wui_tk_yasl_host_test_set_destroying(&host, true);

    /* Detaching before any observer is attached is a no-op. */
    wui_tk_yasl_host_set_observer(&host, NULL);

    /* Copy by value: zeroing the caller struct after set_observer keeps callbacks alive. */
    wui_tk_yasl_host_set_observer(&host, &obs1);
    memset(&obs1, 0, sizeof(obs1));

    wui_tk_yasl_window *w = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(w != NULL);
    struct yasl_surface *surface = (struct yasl_surface *)&host;
    wui_tk_yasl_window_test_set_surface(w, surface);

    /* Unfocused window receiving unfocused state emits on_fullscreen(false) but not on_focus(false). */
    struct yasl_event ev = window_event(surface, 0u);
    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(log1.focus_calls == 0u);
    assert(log1.fullscreen_calls == 1u && !log1.last_fullscreen);

    /* Transition false -> true emits on_focus(true) once; repeated activated state does not refire. */
    ev = window_event(surface, YASL_STATE_ACTIVATED);
    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(log1.focus_calls == 1u && log1.focus_true_calls == 1u && log1.last_focus);
    assert(log1.fullscreen_calls == 2u && !log1.last_fullscreen);

    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(log1.focus_calls == 1u);
    assert(log1.fullscreen_calls == 3u && !log1.last_fullscreen);

    /* Transition true -> false plus fullscreen entry emits both; repeated state deduplicates focus. */
    ev = window_event(surface, YASL_STATE_FULLSCREEN);
    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(log1.focus_calls == 2u && log1.focus_false_calls == 1u && !log1.last_focus);
    assert(log1.fullscreen_calls == 4u && log1.last_fullscreen);

    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(log1.focus_calls == 2u);
    assert(log1.fullscreen_calls == 5u && log1.last_fullscreen);

    /* Fullscreen exit while regaining focus. */
    ev = window_event(surface, YASL_STATE_ACTIVATED);
    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(log1.focus_calls == 3u && log1.focus_true_calls == 2u && log1.last_focus);
    assert(log1.fullscreen_calls == 6u && !log1.last_fullscreen);

    /* Key input fires on YASL_KEY_PRESS only (ignores repeat and release). */
    struct yasl_event press = key_event(surface, YASL_KEY_PRESS);
    struct yasl_event repeat = key_event(surface, YASL_KEY_REPEAT);
    struct yasl_event release = key_event(surface, YASL_KEY_RELEASE);
    wui_tk_yasl_host_dispatch_event(&host, &press);
    assert(log1.key_inputs == 1u);
    wui_tk_yasl_host_dispatch_event(&host, &repeat);
    assert(log1.key_inputs == 1u);
    wui_tk_yasl_host_dispatch_event(&host, &release);
    assert(log1.key_inputs == 1u);
    wui_tk_yasl_host_dispatch_event(&host, &press);
    assert(log1.key_inputs == 2u);

    /* Replacing the observer redirects subsequent notifications to log2 without touching log1. */
    wui_tk_host_observer obs2 = {
        .on_focus = log_focus,
        .on_fullscreen = log_fullscreen,
        .on_key_input = log_key_input,
        .userdata = &log2,
    };
    wui_tk_yasl_host_set_observer(&host, &obs2);

    ev = window_event(surface, YASL_STATE_FULLSCREEN);
    wui_tk_yasl_host_dispatch_event(&host, &ev);
    wui_tk_yasl_host_dispatch_event(&host, &press);
    assert(log1.focus_calls == 3u && log1.fullscreen_calls == 6u && log1.key_inputs == 2u);
    assert(log2.focus_calls == 1u && !log2.last_focus);
    assert(log2.fullscreen_calls == 1u && log2.last_fullscreen);
    assert(log2.key_inputs == 1u);

    /* Clearing with NULL suppresses all subsequent callbacks. */
    wui_tk_yasl_host_set_observer(&host, NULL);
    ev = window_event(surface, YASL_STATE_ACTIVATED);
    wui_tk_yasl_host_dispatch_event(&host, &ev);
    wui_tk_yasl_host_dispatch_event(&host, &press);
    assert(log1.focus_calls == 3u && log1.fullscreen_calls == 6u && log1.key_inputs == 2u);
    assert(log2.focus_calls == 1u && log2.fullscreen_calls == 1u && log2.key_inputs == 1u);

    /* Re-entrant detachment from inside an observer callback must not UAF or leak. */
    struct reentrant_detach detach_ctx = { .host = &host };
    wui_tk_host_observer obs_reentrant = {
        .on_focus = detach_in_focus,
        .userdata = &detach_ctx,
    };
    wui_tk_yasl_host_set_observer(&host, &obs_reentrant);
    ev = window_event(surface, 0u);
    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(detach_ctx.calls == 1u);
    ev = window_event(surface, YASL_STATE_ACTIVATED);
    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(detach_ctx.calls == 1u);

    /* Re-installing an observer and letting host cleanup detach it must not leak under LSan. */
    wui_tk_yasl_host_set_observer(&host, &obs2);

    wui_tk_yasl_window_test_set_surface(w, NULL);
    wui_tk_yasl_window_destroy(w);
    wui_tk_yasl_host_test_cleanup(&host);
}

struct present_log {
    unsigned begins;
    /* Value that the next begin_present call returns, incremented after each call when
     * count_tokens is set. */
    uint64_t token;
    bool count_tokens;
    unsigned reports;
    wui_tk_host_presentation last;
};

static uint64_t log_begin_present(void *userdata)
{
    struct present_log *log = userdata;
    log->begins++;
    return log->count_tokens ? log->token++ : log->token;
}

static void log_presented(void *userdata, const wui_tk_host_presentation *info)
{
    struct present_log *log = userdata;
    log->reports++;
    log->last = *info;
}

static wui_tk_host_observer present_observer(struct present_log *log)
{
    return (wui_tk_host_observer){
        .begin_present = log_begin_present,
        .on_presented = log_presented,
        .userdata = log,
    };
}

#define TIMER_REFRESH_NS 10000000u

static struct yasl_event presented_event_with_refresh(
    struct yasl_surface *surface, uint64_t token, unsigned action,
    uint64_t presented_ns, uint32_t refresh_ns, unsigned flags)
{
    return (struct yasl_event){
        .type = YASL_EVENT_PRESENTED,
        .surface = surface,
        .time_ns = presented_ns ? presented_ns + 300000u : 777u,
        .action = action,
        .present = {
            .token = token,
            .presented_ns = action == YASL_PRESENTED_SHOWN ? presented_ns : 0u,
            .refresh_ns = refresh_ns,
            .flags = action == YASL_PRESENTED_SHOWN ? flags : 0u,
        },
    };
}

static struct yasl_event presented_event(struct yasl_surface *surface, uint64_t token,
                                         unsigned action, uint64_t presented_ns, unsigned flags)
{
    return presented_event_with_refresh(surface, token, action, presented_ns, 20000000u, flags);
}

/* A host and a window with a stand-in main surface. Without a loop, the host schedules no pass.
 * YASL is not initialized, so YASL calls on the stand-in surface fail before they read it. */
struct present_fixture {
    wui_tk_yasl_config config;
    wui_tk_yasl_host host;
    wui_tk_yasl_window *w;
    struct yasl_surface *surface;
};

static void fixture_init(struct present_fixture *f, struct yasl_loop *loop)
{
    f->config = (wui_tk_yasl_config){0};
    wui_tk_yasl_host_init(&f->host, loop, &f->config, NULL);
    wui_tk_yasl_host_test_set_destroying(&f->host, loop == NULL);
    f->w = wui_tk_yasl_window_create(&f->host, &(wui_tk_yasl_open_spec){0});
    assert(f->w != NULL);
    f->surface = (struct yasl_surface *)(void *)&f->host;
    wui_tk_yasl_window_test_set_surface(f->w, f->surface);
}

static void fixture_dispatch(struct present_fixture *f, struct yasl_event ev)
{
    wui_tk_yasl_host_dispatch_event(&f->host, &ev);
}

static void fixture_done(struct present_fixture *f)
{
    if (f->w) {
        wui_tk_yasl_window_test_set_surface(f->w, NULL);
        wui_tk_yasl_window_destroy(f->w);
    }
    if (f->host.loop && f->host.service) {
        yasl_loop_del_timer(f->host.loop, f->host.service);
    }
    wui_tk_yasl_host_test_cleanup(&f->host);
}

/* Verifies that a shown frame reports the begin_present token, the times, the refresh
 * interval, and the presentation kinds exactly once, and that the window's present watch
 * counts it. */
static void test_present_round_trip(void)
{
    struct present_log log = { .token = 0xABCDEF };
    struct present_fixture f;
    fixture_init(&f, NULL);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);

    uint64_t token = wui_tk_yasl_window_test_mark_present(f.w);
    assert(token != 0u && log.begins == 1u && log.reports == 0u);
    unsigned kinds = YASL_PRESENT_VSYNC | YASL_PRESENT_HW_CLOCK | YASL_PRESENT_HW_COMPLETION |
                     YASL_PRESENT_ZERO_COPY;
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 5000000u, kinds));
    assert(log.reports == 1u);
    assert(log.last.token == 0xABCDEF);
    assert(log.last.presented_ns == 5000000u && log.last.received_ns == 5300000u);
    assert(log.last.refresh_ns == 20000000u && !log.last.discarded);
    assert(log.last.flags == (WUI_TK_HOST_PRESENT_VSYNC | WUI_TK_HOST_PRESENT_HW_CLOCK |
                              WUI_TK_HOST_PRESENT_HW_COMPLETION | WUI_TK_HOST_PRESENT_ZERO_COPY));
    assert(wui_tk_yasl_window_stats(f.w)->frames_presented == 1u);

    /* A repeated event for a resolved token reports nothing. */
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 5000000u, kinds));
    assert(log.reports == 1u);
    assert(wui_tk_yasl_window_stats(f.w)->frames_presented == 1u);

    /* Discarded frames do not count as presented. */
    token = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_DISCARDED, 0u, 0u));
    assert(log.reports == 2u && wui_tk_yasl_window_stats(f.w)->frames_presented == 1u);
    fixture_done(&f);
}

/* Verifies that frames still report when begin_present returns 0, when it is NULL, and when no
 * observer is installed. */
static void test_present_token_zero(void)
{
    struct present_log log = { .token = 0u };
    struct present_fixture f;
    fixture_init(&f, NULL);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);
    uint64_t token = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 7000000u, 0u));
    assert(log.begins == 1u && log.reports == 1u && log.last.token == 0u);

    obs.begin_present = NULL;
    wui_tk_yasl_host_set_observer(&f.host, &obs);
    token = wui_tk_yasl_window_test_mark_present(f.w);
    assert(token != 0u);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 7000000u, 0u));
    assert(log.begins == 1u && log.reports == 2u && log.last.token == 0u);

    /* Without an observer the frame still feeds the pacer and the watch. */
    wui_tk_yasl_host_set_observer(&f.host, NULL);
    token = wui_tk_yasl_window_test_mark_present(f.w);
    assert(token != 0u);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 7000000u, 0u));
    assert(log.reports == 2u && wui_tk_yasl_window_stats(f.w)->frames_presented == 3u);
    fixture_done(&f);
}

/* Verifies the flags and the discarded field of dropped, untracked, estimated, and rate-flagged
 * frames, and that an event with a token the window does not track reports nothing. */
static void test_present_outcomes(void)
{
    struct present_log log = { .token = 11u, .count_tokens = true };
    struct present_fixture f;
    fixture_init(&f, NULL);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);

    uint64_t token = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_DISCARDED, 0u, 0u));
    assert(log.reports == 1u && log.last.token == 11u && log.last.discarded);
    assert(log.last.presented_ns == 0u && log.last.flags == 0u && log.last.received_ns == 777u);

    token = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_UNTRACKED, 0u, 0u));
    assert(log.reports == 2u && log.last.token == 12u && log.last.discarded);
    assert(log.last.presented_ns == 0u && log.last.flags == WUI_TK_HOST_PRESENT_UNTRACKED);

    token = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 9000000u,
                                         YASL_PRESENT_ESTIMATED | YASL_PRESENT_FIXED_RATE));
    assert(log.reports == 3u && !log.last.discarded);
    assert(log.last.flags == (WUI_TK_HOST_PRESENT_ESTIMATED | WUI_TK_HOST_PRESENT_FIXED_RATE));

    /* Bits outside the presentation kinds and ESTIMATED do not reach the report. */
    token = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 9000000u,
                                         YASL_PRESENT_VARIABLE_RATE | 64u | 128u | 512u));
    assert(log.reports == 4u && log.last.flags == WUI_TK_HOST_PRESENT_VARIABLE_RATE);

    /* Unknown tokens, token 0, and events of other surfaces report nothing. */
    token = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event(f.surface, token + 1u, YASL_PRESENTED_SHOWN, 9000000u, 0u));
    fixture_dispatch(&f, presented_event(f.surface, 0u, YASL_PRESENTED_SHOWN, 9000000u, 0u));
    fixture_dispatch(&f, presented_event((struct yasl_surface *)(void *)&log, token,
                                         YASL_PRESENTED_SHOWN, 9000000u, 0u));
    assert(log.reports == 4u);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 9000000u, 0u));
    assert(log.reports == 5u && log.last.token == 15u);
    fixture_done(&f);
}

/* Verifies that a frame whose ring slot a newer frame takes reports UNTRACKED at once, and
 * that its late event reports nothing. */
static void test_present_eviction(void)
{
    struct present_log log = { .token = 1u, .count_tokens = true };
    struct present_fixture f;
    fixture_init(&f, NULL);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);

    uint64_t first = wui_tk_yasl_window_test_mark_present(f.w);
    for (int i = 0; i < 15; i++) {
        assert(wui_tk_yasl_window_test_mark_present(f.w) != 0u);
    }
    assert(log.begins == 16u && log.reports == 0u);
    uint64_t newest = wui_tk_yasl_window_test_mark_present(f.w);
    assert(log.begins == 17u && log.reports == 1u);
    assert(log.last.token == 1u && log.last.discarded);
    assert(log.last.flags == WUI_TK_HOST_PRESENT_UNTRACKED);
    fixture_dispatch(&f, presented_event(f.surface, first, YASL_PRESENTED_SHOWN, 9000000u, 0u));
    assert(log.reports == 1u);
    fixture_dispatch(&f, presented_event(f.surface, newest, YASL_PRESENTED_SHOWN, 9000000u, 0u));
    assert(log.reports == 2u && log.last.token == 17u && !log.last.discarded);
    fixture_done(&f);
    /* Destroying the window reports the 15 frames that remain. */
    assert(log.reports == 17u);
}

/* Verifies that a report goes to the observer that was current when the frame was tagged:
 * a replaced or detached observer drops it, and the new observer receives later frames. */
static void test_present_observer_replaced(void)
{
    struct present_log log1 = { .token = 1u };
    struct present_log log2 = { .token = 2u };
    struct present_fixture f;
    fixture_init(&f, NULL);
    wui_tk_host_observer obs1 = present_observer(&log1);
    wui_tk_host_observer obs2 = present_observer(&log2);
    wui_tk_yasl_host_set_observer(&f.host, &obs1);

    uint64_t token = wui_tk_yasl_window_test_mark_present(f.w);
    wui_tk_yasl_host_set_observer(&f.host, &obs2);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 9000000u, 0u));
    assert(log1.begins == 1u && log1.reports == 0u);
    assert(log2.begins == 0u && log2.reports == 0u);

    token = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 9000000u, 0u));
    assert(log2.begins == 1u && log2.reports == 1u && log2.last.token == 2u);

    /* Detaching drops reports of frames tagged before, including the ones a flush resolves. */
    token = wui_tk_yasl_window_test_mark_present(f.w);
    (void)wui_tk_yasl_window_test_mark_present(f.w);
    wui_tk_yasl_host_set_observer(&f.host, NULL);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, 9000000u, 0u));
    fixture_done(&f);
    assert(log1.reports == 0u && log2.begins == 3u && log2.reports == 1u);
}

/* Verifies that DISPLAY_LOST and closing a window report the tracked frames UNTRACKED once,
 * and that later events of those frames report nothing. */
static void test_present_flush(void)
{
    struct present_log log = { .token = 1u, .count_tokens = true };
    struct present_fixture f;
    fixture_init(&f, NULL);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);

    uint64_t a = wui_tk_yasl_window_test_mark_present(f.w);
    uint64_t b = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, (struct yasl_event){
        .type = YASL_EVENT_DISPLAY_LOST, .action = YASL_LOST_RECONNECTING,
    });
    assert(log.reports == 2u && log.last.discarded);
    assert(log.last.flags == WUI_TK_HOST_PRESENT_UNTRACKED);
    fixture_dispatch(&f, presented_event(f.surface, a, YASL_PRESENTED_SHOWN, 9000000u, 0u));
    fixture_dispatch(&f, presented_event(f.surface, b, YASL_PRESENTED_UNTRACKED, 0u, 0u));
    assert(log.reports == 2u);

    /* Reports resume after the display returns. */
    fixture_dispatch(&f, (struct yasl_event){ .type = YASL_EVENT_DISPLAY_RESTORED });
    a = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event(f.surface, a, YASL_PRESENTED_SHOWN, 9000000u, 0u));
    assert(log.reports == 3u && !log.last.discarded && log.last.token == 3u);

    (void)wui_tk_yasl_window_test_mark_present(f.w);
    wui_tk_yasl_window_close(f.w);
    assert(log.reports == 4u && log.last.token == 4u && log.last.discarded);
    assert(log.last.flags == WUI_TK_HOST_PRESENT_UNTRACKED);
    wui_tk_yasl_host_reap(&f.host);
    f.w = NULL;
    fixture_done(&f);
    assert(log.reports == 4u);
}

static void slow_service(void *ud, uint64_t now_ms, bool modal)
{
    (void)now_ms;
    if (modal) {
        wui_tk_yasl_host_set_observer(ud, NULL);
        return;
    }
#ifdef _WIN32
    Sleep(25);
#else
    assert(nanosleep(&(struct timespec){.tv_nsec = 25000000}, NULL) == 0);
#endif
}

static void test_session_service(void)
{
    struct present_fixture f;
    fixture_init(&f, NULL);
    f.host.hooks.service = slow_service;
    f.host.hooks.ud = &f.host;
    wui_tk_session *session = wui_tk_session_create();
    assert(session && wui_tk_session_start(session, 16) == WUI_TK_OK);
    wui_tk_yasl_host_set_observer(&f.host, wui_tk_session_observer(session));
    wui_tk_yasl_host_run_service(&f.host, 0, false);
    wui_tk_yasl_host_run_service(&f.host, 0, true);
    assert(!f.host.observer);
    char *trace = read_session_trace(session);
    assert(strstr(trace, "Host service") && strstr(trace, "\"cat\":\"stall\""));
    assert(!strstr(trace, "frame") && !strstr(trace, "window"));
    free(trace);
    wui_tk_session_destroy(session);
    fixture_done(&f);
}

static void test_session_detach_before_reap(void)
{
    struct present_fixture f;
    fixture_init(&f, NULL);
    wui_tk_session *session = wui_tk_session_create();
    assert(session && wui_tk_session_start(session, 16) == WUI_TK_OK);
    wui_tk_yasl_host_set_observer(&f.host, wui_tk_session_observer(session));

    wui_tk_session_input input;
    assert(wui_tk_session_input_begin(&f.w->timing, &input));
    wui_tk_yasl_window_redraw(f.w);
    wui_tk_session_input_end(&f.w->timing, &input, WUI_TK_SESSION_KEY_PRESS);
    assert(f.w->timing.input_ns);
    size_t before_close = wui_tk_session_get_stats(session).count;
    wui_tk_yasl_window_close(f.w);
    assert(!f.host.count && f.host.closing == f.w);
    wui_tk_yasl_host_set_observer(&f.host, NULL);
    wui_tk_session_stats stats = wui_tk_session_get_stats(session);
    wui_tk_session_destroy(session);

    /* A display disconnect also visits closed windows that the host has yet to reap. */
    fixture_dispatch(&f, (struct yasl_event){
        .type = YASL_EVENT_DISPLAY_LOST, .action = YASL_LOST_RECONNECTING,
    });
    assert(!f.w->timing.session && !f.w->timing.input_ns);
    assert(stats.count == before_close + 1u); /* Closing cancels the pending redraw once. */
    wui_tk_yasl_host_reap(&f.host);
    f.w = NULL;
    fixture_done(&f);
}

/* Steps loop until w draws a frame or timeout_ms passes. Returns the milliseconds it waited,
 * or -1 when no frame drew. */
#ifndef __APPLE__
static int wait_for_frame(struct yasl_loop *loop, wui_tk_yasl_window *w, int timeout_ms)
{
    uint64_t drawn = wui_tk_yasl_window_stats(w)->frames_drawn;
    uint64_t begin = wui_tk_time_now_ns();
    for (;;) {
        uint64_t waited = (wui_tk_time_now_ns() - begin) / 1000000u;
        if (wui_tk_yasl_window_stats(w)->frames_drawn != drawn) {
            return (int)waited;
        }
        if (waited >= (uint64_t)timeout_ms) {
            return -1;
        }
        (void)yasl_loop_step(loop, timeout_ms - (int)waited);
    }
}

/* Gives the pacer of the fixture window a refresh phase 1 ms in the past from a shown frame,
 * then dispatches a REFRESH that the window answers with a continuous frame, which targets the
 * refresh TIMER_REFRESH_NS after the phase. */
static void arm_frame_timer(struct present_fixture *f)
{
    uint64_t token = wui_tk_yasl_window_test_mark_present(f->w);
    uint64_t now = wui_tk_time_now_ns();
    fixture_dispatch(f, presented_event_with_refresh(
        f->surface, token, YASL_PRESENTED_SHOWN, now - 1000000u, TIMER_REFRESH_NS, 0u));
    fixture_dispatch(f, (struct yasl_event){ .type = YASL_EVENT_REFRESH, .surface = f->surface });
}

/* Verifies that a report schedules no host pass, that a continuous frame of a CPU window with a
 * refresh phase starts from the frame timer just in time for its refresh instead of at once, that
 * input starts the next frame at once, that a draw from another cause or a REFRESH while a draw
 * is due adds no duplicate frame, and that DISPLAY_LOST and closing the window delete the
 * timer. */
static void test_present_frame_timer(void)
{
    struct yasl_loop *loop = yasl_loop_create();
    assert(loop != NULL);
    struct present_log log = { .token = 1u };
    struct present_fixture f;
    fixture_init(&f, loop);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);

    uint64_t token = wui_tk_yasl_window_test_mark_present(f.w);
    assert(f.host.service == 0u);
    fixture_dispatch(&f, presented_event_with_refresh(
        f.surface, token, YASL_PRESENTED_SHOWN, wui_tk_time_now_ns(), TIMER_REFRESH_NS, 0u));
    assert(log.reports == 1u && f.host.service == 0u);

    /* The frame starts about 8 ms after the REFRESH, just in time for its 10 ms refresh. */
    arm_frame_timer(&f);
    assert(f.host.service != 0u);
    int waited = wait_for_frame(loop, f.w, 200);
    assert(waited >= 3 && waited <= 40);

    /* The frame timer is gone after DISPLAY_LOST, so no frame draws. */
    arm_frame_timer(&f);
    (void)yasl_loop_step(loop, 0);
    assert(wui_tk_yasl_window_stats(f.w)->frames_drawn == 1u);
    fixture_dispatch(&f, (struct yasl_event){
        .type = YASL_EVENT_DISPLAY_LOST, .action = YASL_LOST_RECONNECTING,
    });
    assert(f.w->frame_timer == 0u && wait_for_frame(loop, f.w, 20) == -1);

    /* Input since the last frame starts the next frame at once. */
    fixture_dispatch(&f, (struct yasl_event){ .type = YASL_EVENT_DISPLAY_RESTORED });
    assert(wait_for_frame(loop, f.w, 20) >= 0);
    token = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event_with_refresh(
        f.surface, token, YASL_PRESENTED_SHOWN, wui_tk_time_now_ns() - 1000000u,
        TIMER_REFRESH_NS, 0u));
    fixture_dispatch(&f, key_event(f.surface, YASL_KEY_PRESS));
    fixture_dispatch(&f, (struct yasl_event){ .type = YASL_EVENT_REFRESH, .surface = f.surface });
    waited = wait_for_frame(loop, f.w, 200);
    assert(waited >= 0 && waited <= 5);

    /* A draw that another cause starts before the frame timer deletes the timer, so the frame
     * draws once. */
    uint64_t drawn = wui_tk_yasl_window_stats(f.w)->frames_drawn;
    arm_frame_timer(&f);
    (void)yasl_loop_step(loop, 0);
    assert(wui_tk_yasl_window_stats(f.w)->frames_drawn == drawn);
    fixture_dispatch(&f, (struct yasl_event){ .type = YASL_EVENT_DISPLAY_RESTORED });
    assert(wait_for_frame(loop, f.w, 20) >= 0);
    assert(f.w->frame_timer == 0u && wait_for_frame(loop, f.w, 20) == -1);
    assert(wui_tk_yasl_window_stats(f.w)->frames_drawn == drawn + 1u);

    /* A REFRESH that arrives while a draw is due adds no later frame. */
    token = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event_with_refresh(
        f.surface, token, YASL_PRESENTED_SHOWN, wui_tk_time_now_ns() - 1000000u,
        TIMER_REFRESH_NS, 0u));
    fixture_dispatch(&f, (struct yasl_event){ .type = YASL_EVENT_DISPLAY_RESTORED });
    fixture_dispatch(&f, (struct yasl_event){ .type = YASL_EVENT_REFRESH, .surface = f.surface });
    assert(wait_for_frame(loop, f.w, 20) >= 0);
    assert(f.w->frame_timer == 0u && wait_for_frame(loop, f.w, 20) == -1);

    /* Closing the window deletes its frame timer: with the reap held back, nothing runs at the
     * time the timer would have started the frame. */
    drawn = wui_tk_yasl_window_stats(f.w)->frames_drawn;
    arm_frame_timer(&f);
    (void)yasl_loop_step(loop, 0);
    assert(wui_tk_yasl_window_stats(f.w)->frames_drawn == drawn);
    wui_tk_yasl_host_test_set_destroying(&f.host, true);
    wui_tk_yasl_window_close(f.w);
    assert(f.host.closing == f.w);
    assert(f.w->frame_timer == 0u && yasl_loop_step(loop, 20) == 0);
    wui_tk_yasl_host_test_set_destroying(&f.host, false);
    wui_tk_yasl_host_reap(&f.host);
    f.w = NULL;
    fixture_done(&f);
    assert(yasl_loop_destroy(loop) == 0);
}

/* Verifies that a failed CPU commit in wui_tk_yasl_window_present() invokes begin_present
 * before the commit and delivers an UNTRACKED report synchronously before returning, while
 * non-main surfaces are not tracked. */
static void test_present_failed_commit(void)
{
    struct present_log log = { .token = 0x55AAu };
    struct present_fixture f;
    fixture_init(&f, NULL);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);

    /* YASL is not initialized, so yasl_cpu_commit fails on the stand-in surface. */
    wui_tk_yasl_frame frame = { .surface = f.surface };
    assert(!wui_tk_yasl_window_present(f.w, &frame, NULL, false));
    assert(log.begins == 1u && log.reports == 1u);
    assert(log.last.token == 0x55AAu && log.last.discarded);
    assert(log.last.flags == WUI_TK_HOST_PRESENT_UNTRACKED);
    assert(wui_tk_yasl_window_stats(f.w)->frames_presented == 0u);

    /* A non-main surface commit never invokes begin_present or on_presented. */
    struct yasl_surface *other = (struct yasl_surface *)(void *)&log;
    assert(wui_tk_yasl_window_native_add(f.w, other));
    wui_tk_yasl_frame other_frame = { .surface = other };
    assert(!wui_tk_yasl_window_present(f.w, &other_frame, NULL, false));
    assert(log.begins == 1u && log.reports == 1u);
    wui_tk_yasl_window_native_remove(f.w, other);
    fixture_done(&f);
}

static void seed_continuous_report(struct present_fixture *f)
{
    uint64_t now = wui_tk_time_now_ns();
    wui_tk_gpu_present_report shown_rep = {
        .info = {
            .token = 1u,
            .presented_ns = now - 1000000u,
            .received_ns = now,
            .refresh_ns = TIMER_REFRESH_NS,
            .flags = WUI_TK_HOST_PRESENT_VSYNC | WUI_TK_HOST_PRESENT_FIXED_RATE,
        },
        .frame_start_ns = now - 3000000u,
        .submit_ns = now - 2000000u,
    };
    f->w->hook.report(f->w->hook.userdata, &shown_rep);
    f->w->frame_start_ns = now - 3000000u;
    f->w->input_since_frame = false;
}

static void assert_replanned_after_recovery(struct yasl_loop *loop, struct present_fixture *f,
                                            const wui_tk_pacer_state *ps)
{
    uint64_t tok = wui_tk_yasl_window_test_mark_present(f->w);
    assert(f->w->active_plan.target_ns == 0u);
    uint64_t now = wui_tk_time_now_ns();
    fixture_dispatch(f, presented_event_with_refresh(
        f->surface, tok, YASL_PRESENTED_SHOWN, now - 1000000u, TIMER_REFRESH_NS,
        YASL_PRESENT_FIXED_RATE));
    fixture_dispatch(f, (struct yasl_event){ .type = YASL_EVENT_REFRESH, .surface = f->surface });
    assert(ps->last_miss_ns == 0u);
    int waited = wait_for_frame(loop, f->w, 200);
    assert(waited >= 3 && waited <= 45);
}

/* Verifies that DISPLAY_LOST and YASL_STATE_SUSPENDED delete a pending frame timer and clear
 * plan_fresh so the next frame after recovery re-plans ON_DEMAND instead of reusing a stale
 * target and recording a false miss. */
static void test_present_stale_plan_cleared(void)
{
    struct yasl_loop *loop = yasl_loop_create();
    assert(loop != NULL);
    struct present_log log = { .token = 1u };
    struct present_fixture f;
    fixture_init(&f, loop);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);
    const wui_tk_pacer_state *ps = (const wui_tk_pacer_state *)(const void *)&f.w->pacer;

    /* Case 1: DISPLAY_LOST deletes frame_timer and clears plan_fresh. */
    arm_frame_timer(&f);
    assert(f.w->frame_timer != 0u && f.w->plan_fresh && f.w->plan.target_ns != 0u);
    fixture_dispatch(&f, (struct yasl_event){
        .type = YASL_EVENT_DISPLAY_LOST, .action = YASL_LOST_RECONNECTING,
    });
    assert(!f.w->plan_fresh && f.w->frame_timer == 0u);
    assert(wait_for_frame(loop, f.w, 20) == -1);
    assert_replanned_after_recovery(loop, &f, ps);

    /* Case 1b: DISPLAY_LOST also clears a pending plan when no frame_timer was armed. */
    f.w->plan_fresh = true;
    f.w->plan.target_ns = wui_tk_time_now_ns() + 20000000u;
    assert(f.w->frame_timer == 0u);
    fixture_dispatch(&f, (struct yasl_event){
        .type = YASL_EVENT_DISPLAY_LOST, .action = YASL_LOST_RECONNECTING,
    });
    assert(!f.w->plan_fresh && f.w->frame_timer == 0u);

    /* Case 2: YASL_STATE_SUSPENDED stops frame_timer, ignores redraw while suspended, and
     * clears plan_fresh so resuming re-plans ON_DEMAND without a false miss. */
    arm_frame_timer(&f);
    assert(f.w->frame_timer != 0u && f.w->plan_fresh && f.w->plan.target_ns != 0u);
    fixture_dispatch(&f, (struct yasl_event){
        .type = YASL_EVENT_WINDOW,
        .surface = f.surface,
        .window = { .width = 320, .height = 200, .pixel_width = 320, .pixel_height = 200,
                    .scale = 1.0, .state = YASL_STATE_SUSPENDED },
    });
    assert(!f.w->plan_fresh && f.w->frame_timer == 0u);
    wui_tk_yasl_window_redraw(f.w);
    assert(!f.w->plan_fresh && f.w->frame_timer == 0u);
    assert(wait_for_frame(loop, f.w, 20) == -1);
    fixture_dispatch(&f, (struct yasl_event){
        .type = YASL_EVENT_WINDOW,
        .surface = f.surface,
        .window = { .width = 320, .height = 200, .pixel_width = 320, .pixel_height = 200,
                    .scale = 1.0, .state = 0 },
    });
    assert_replanned_after_recovery(loop, &f, ps);

    fixture_done(&f);
    assert(yasl_loop_destroy(loop) == 0);
}

/* Verifies the direct-host NATIVE GPU pacing path: ON_DEMAND immediate draw without a timer,
 * CONTINUOUS JIT frame_timer scheduling and firing, input + redraw cancelling an armed timer,
 * defer_refresh() behavior on a GPU surface, and active_plan preservation across mid-draw
 * redraws and hook.prepare() flag masking. */
static void test_present_native_gpu_pacing(void)
{
    struct yasl_loop *loop = yasl_loop_create();
    assert(loop != NULL);
    struct present_log log = { .token = 0x100u };
    struct present_fixture f;
    fixture_init(&f, loop);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);

    /* Mark the main surface as a native GPU surface with a stand-in pointer; clear it before
     * teardown so destroy never calls wui_tk_yasl_gpu_detach() on the sentinel. */
    int gpu_sentinel = 1;
    assert(f.w->native_count == 1 && f.w->natives[0].surface == f.surface);
    f.w->natives[0].gpu_layer = &gpu_sentinel;
    f.w->present_caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;

    /* (a) ON_DEMAND (first frame after idle): sets needs_draw immediately without frame_timer. */
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer == 0u);
    assert(f.w->natives[0].needs_draw);
    assert(f.w->plan_fresh && f.w->plan.target_ns == 0u);
    assert(f.host.service != 0u);
    int waited = wait_for_frame(loop, f.w, 50);
    assert(waited >= 0 && waited <= 15);
    assert(f.w->active_plan.target_ns == 0u);
    assert(!f.w->natives[0].needs_draw && !f.w->plan_fresh);

    /* (b) CONTINUOUS with fresh phase: arms frame_timer with nonzero target_ns and fires into
     * a draw that carries the planned target in active_plan. */
    seed_continuous_report(&f);

    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer != 0u);
    assert(!f.w->natives[0].needs_draw);
    assert(f.w->plan_fresh && f.w->plan.target_ns != 0u);
    assert((f.w->plan.flags & WUI_TK_GPU_PRESENT_NEAREST) != 0u);
    uint64_t armed_timer = f.w->frame_timer;
    uint64_t planned_target = f.w->plan.target_ns;

    /* Redundant continuous redraw while timer is armed does not re-plan or replace the timer. */
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer == armed_timer && f.w->plan.target_ns == planned_target);

    waited = wait_for_frame(loop, f.w, 120);
    assert(waited >= 3 && waited <= 45);
    assert(f.w->frame_timer == 0u);
    assert(f.w->active_plan.target_ns == planned_target);
    assert((f.w->active_plan.flags & WUI_TK_GPU_PRESENT_NEAREST) != 0u);

    /* Input inside the last FIFO refresh shares one timer. A key after a
     * pause starts an immediate frame even if an old timer is pending. */
    seed_continuous_report(&f);
    uint64_t period = yasl_surface_frame_interval_ns(f.surface);
    if (!period) period = WUI_TK_HOST_DEFAULT_REFRESH_NS;
    f.w->present_caps |= WUI_TK_GPU_PRESENT_CAP_FIFO;
    fixture_dispatch(&f, key_event(f.surface, YASL_KEY_PRESS));
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer != 0u && !f.w->natives[0].needs_draw);
    armed_timer = f.w->frame_timer;
    f.w->frame_start_ns = wui_tk_time_now_ns() - period;
    fixture_dispatch(&f, key_event(f.surface, YASL_KEY_PRESS));
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer == armed_timer && !f.w->natives[0].needs_draw);
    f.w->frame_start_ns = wui_tk_time_now_ns() - 10u * period;
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer == 0u && f.w->natives[0].needs_draw);
    assert(wait_for_frame(loop, f.w, 50) >= 0);
    f.w->frame_start_ns = wui_tk_time_now_ns() - period;
    fixture_dispatch(&f, key_event(f.surface, YASL_KEY_PRESS));
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer == 0u && f.w->natives[0].needs_draw);
    assert(wait_for_frame(loop, f.w, 50) >= 0);
    /* Once the draw pass consumes needs_draw, a withheld FIFO draw still
     * owns its plan. More input must join it until REFRESH releases it. */
    f.w->frame_start_ns = 0;
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->plan_fresh && f.w->natives[0].needs_draw && !f.w->frame_timer);
    uint64_t deferred_start = f.w->plan.start_ns;
    f.w->natives[0].needs_draw = false;
    for (int i = 0; i < 100; ++i) {
        wui_tk_yasl_window_redraw(f.w);
    }
    assert(!f.w->frame_timer && !f.w->natives[0].needs_draw);
    assert(f.w->plan.start_ns == deferred_start);
    fixture_dispatch(&f, (struct yasl_event){ .type = YASL_EVENT_REFRESH, .surface = f.surface });
    assert(wait_for_frame(loop, f.w, 50) >= 0);
    assert(f.w->active_plan.start_ns == deferred_start && !f.w->plan_fresh);
    f.w->present_caps &= ~WUI_TK_GPU_PRESENT_CAP_FIFO;

    /* (c) Input + redraw cancels an armed frame_timer and switches to immediate ON_DEMAND. */
    seed_continuous_report(&f);

    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer != 0u && !f.w->natives[0].needs_draw && f.w->plan.target_ns != 0u);
    fixture_dispatch(&f, key_event(f.surface, YASL_KEY_PRESS));
    assert(f.w->input_since_frame);
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer == 0u);
    assert(f.w->natives[0].needs_draw);
    assert(f.w->plan_fresh && f.w->plan.target_ns == 0u);
    waited = wait_for_frame(loop, f.w, 50);
    assert(waited >= 0 && waited <= 15);
    assert(f.w->active_plan.target_ns == 0u);

    /* (d) defer_refresh() returns false for a GPU surface without a timer, and true while a
     * frame_timer is already armed. */
    assert(f.w->frame_timer == 0u);
    assert(!wui_tk_yasl_window_defer_refresh(f.w));
    assert(f.w->frame_timer == 0u);

    seed_continuous_report(&f);
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer != 0u);
    armed_timer = f.w->frame_timer;
    assert(wui_tk_yasl_window_defer_refresh(f.w));
    assert(f.w->frame_timer == armed_timer);
    wui_tk_yasl_window_frame_timer_stop(f.w);
    assert(f.w->frame_timer == 0u && !f.w->plan_fresh);

    /* (e) Pointer motion soon after a frame shares one just-in-time frame. Motion after a pause, a
     * click, and a key start a frame at once. */
    const struct yasl_event motion = {
        .type = YASL_EVENT_POINTER, .surface = f.surface, .action = YASL_POINTER_MOVE,
    };
    const struct yasl_event click = {
        .type = YASL_EVENT_POINTER, .surface = f.surface, .action = YASL_POINTER_DOWN,
    };
    seed_continuous_report(&f);
    fixture_dispatch(&f, motion);
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer != 0u && !f.w->natives[0].needs_draw);
    armed_timer = f.w->frame_timer;
    fixture_dispatch(&f, motion);
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer == armed_timer);
    fixture_dispatch(&f, key_event(f.surface, YASL_KEY_PRESS));
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer == 0u && f.w->natives[0].needs_draw);
    assert(wait_for_frame(loop, f.w, 50) >= 0);
    seed_continuous_report(&f);
    fixture_dispatch(&f, motion);
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer != 0u);
    fixture_dispatch(&f, click);
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer == 0u && f.w->natives[0].needs_draw);
    assert(wait_for_frame(loop, f.w, 50) >= 0);
    f.w->frame_start_ns = wui_tk_time_now_ns() - 10u * TIMER_REFRESH_NS;
    fixture_dispatch(&f, motion);
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer == 0u && f.w->natives[0].needs_draw);
    assert(wait_for_frame(loop, f.w, 50) >= 0);
    /* (f) Mid-draw redraw updates w->plan while preserving w->active_plan for hook.prepare(). */
    wui_tk_host_reset_pacer(&f.w->pacer, TIMER_REFRESH_NS, 0u);
    seed_continuous_report(&f);
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer != 0u && f.w->plan.target_ns != 0u);
    uint64_t active_target = f.w->plan.target_ns;
    waited = wait_for_frame(loop, f.w, 120);
    assert(waited >= 3 && waited <= 45);
    assert(f.w->active_plan.target_ns == active_target);

    /* Trigger a mid-compose redraw before prepare runs: plan advances, active_plan stays intact. */
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->plan.target_ns > active_target);
    assert(f.w->active_plan.target_ns == active_target);

    wui_tk_gpu_present_info pinfo = {
        .chain = 1u,
        .refresh_ns = 20000000u,
        .rate = WUI_TK_HOST_PRESENT_FIXED_RATE,
        .caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET,
    };
    wui_tk_gpu_present_request req = {0};
    f.w->hook.prepare(f.w->hook.userdata, &pinfo, &req);
    assert(req.target_ns == active_target);
    assert((req.flags & (WUI_TK_GPU_PRESENT_TRACK | WUI_TK_GPU_PRESENT_NEAREST)) ==
           (WUI_TK_GPU_PRESENT_TRACK | WUI_TK_GPU_PRESENT_NEAREST));
    wui_tk_gpu_present_report drop_rep = {
        .info = { .token = req.token, .received_ns = wui_tk_time_now_ns(), .discarded = true },
        .cookie = req.cookie,
    };
    f.w->hook.report(f.w->hook.userdata, &drop_rep);

    /* Without CAP_TARGET, hook.prepare() masks NEAREST while keeping TRACK and target_ns. */
    pinfo.caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK;
    req = (wui_tk_gpu_present_request){0};
    f.w->hook.prepare(f.w->hook.userdata, &pinfo, &req);
    assert(req.target_ns == active_target);
    assert((req.flags & WUI_TK_GPU_PRESENT_TRACK) != 0u);
    assert((req.flags & WUI_TK_GPU_PRESENT_NEAREST) == 0u);
    drop_rep.info.token = req.token;
    drop_rep.cookie = req.cookie;
    f.w->hook.report(f.w->hook.userdata, &drop_rep);

    wui_tk_yasl_window_frame_timer_stop(f.w);
    f.w->natives[0].gpu_layer = NULL;
    fixture_done(&f);
    assert(yasl_loop_destroy(loop) == 0);
}

/* Verifies that configuring the YASL host window pacer for X11 sets
 * WUI_TK_HOST_PACER_FIXED_RATE_ONLY, lets ESTIMATED CPU reports provide a FIXED-rate
 * refresh phase, and rewrites X11 renderer reports to FIXED_RATE | ESTIMATED, whereas
 * non-X11 windows reset with flags 0 and treat ESTIMATED-only reports as phase-less. */
static void test_present_x11_fixed_rate_only(void)
{
    struct present_log log = { .token = 0x200u, .count_tokens = true };
    struct present_fixture f;
    fixture_init(&f, NULL);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);
    const wui_tk_pacer_state *ps = (const wui_tk_pacer_state *)(const void *)&f.w->pacer;

    /* X11 configuration sets w->x11 and resets the pacer with FIXED_RATE_ONLY. */
    wui_tk_yasl_window_configure_pacer(f.w, true, 16666667u);
    assert(f.w->x11);
    assert(ps->flags == WUI_TK_HOST_PACER_FIXED_RATE_ONLY);

    /* An ESTIMATED X11 CPU report feeds the pacer's FIXED-rate phase under FIXED_RATE_ONLY. */
    uint64_t tok = wui_tk_yasl_window_test_mark_present(f.w);
    uint64_t now = wui_tk_time_now_ns();
    fixture_dispatch(&f, presented_event(f.surface, tok, YASL_PRESENTED_SHOWN, now - 1000000u,
                                         YASL_PRESENT_ESTIMATED));
    assert(log.reports == 1u && !log.last.discarded);
    assert(log.last.flags == WUI_TK_HOST_PRESENT_ESTIMATED);

    wui_tk_host_frame_plan plan = {0};
    wui_tk_host_plan_frame(&f.w->pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS,
                           WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET,
                           20000000u, &plan);
    assert(plan.target_ns != 0u);
    assert((plan.flags & WUI_TK_GPU_PRESENT_NEAREST) != 0u);

    /* X11 renderer reports rewrite VARIABLE_RATE/VSYNC/HW flags to FIXED_RATE | ESTIMATED
     * and still produce a FIXED-rate plan. */
    wui_tk_yasl_window_configure_pacer(f.w, true, 20000000u);
    wui_tk_gpu_present_info pinfo = {
        .chain = 1u,
        .refresh_ns = 20000000u,
        .rate = WUI_TK_HOST_PRESENT_VARIABLE_RATE,
        .caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET,
    };
    wui_tk_gpu_present_request req = {0};
    f.w->hook.prepare(f.w->hook.userdata, &pinfo, &req);
    wui_tk_gpu_present_report vrr_rep = {
        .info = {
            .token = req.token,
            .presented_ns = now - 1000000u,
            .received_ns = now,
            .refresh_ns = 20000000u,
            .flags = WUI_TK_HOST_PRESENT_VARIABLE_RATE | WUI_TK_HOST_PRESENT_VSYNC |
                     WUI_TK_HOST_PRESENT_HW_CLOCK | WUI_TK_HOST_PRESENT_HW_COMPLETION,
        },
        .cookie = req.cookie,
        .frame_start_ns = now - 3000000u,
        .submit_ns = now - 2000000u,
    };
    f.w->hook.report(f.w->hook.userdata, &vrr_rep);
    assert(log.reports == 2u && !log.last.discarded);
    assert(log.last.flags == (WUI_TK_HOST_PRESENT_FIXED_RATE | WUI_TK_HOST_PRESENT_ESTIMATED));
    plan = (wui_tk_host_frame_plan){0};
    wui_tk_host_plan_frame(&f.w->pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS,
                           WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET,
                           20000000u, &plan);
    assert(plan.target_ns != 0u);
    assert((plan.flags & WUI_TK_GPU_PRESENT_NEAREST) != 0u);

    /* Non-X11 configuration resets the pacer without FIXED_RATE_ONLY, so ESTIMATED-only
     * reports do not establish a grid phase. */
    wui_tk_yasl_window_configure_pacer(f.w, false, 20000000u);
    assert(!f.w->x11);
    assert(ps->flags == 0u);
    tok = wui_tk_yasl_window_test_mark_present(f.w);
    fixture_dispatch(&f, presented_event(f.surface, tok, YASL_PRESENTED_SHOWN, now - 1000000u,
                                         YASL_PRESENT_ESTIMATED));
    plan = (wui_tk_host_frame_plan){0};
    wui_tk_host_plan_frame(&f.w->pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS,
                           WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET,
                           20000000u, &plan);
    assert(plan.target_ns == 0u);

    fixture_done(&f);
}
static uint64_t anim_test_tick(wui_tk_widget *widget, uint64_t now_ms)
{
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return now_ms;
}

static const wui_tk_widget_ops ANIM_TEST_OPS = {
    .name = "anim-test",
    .tick = anim_test_tick,
};

/* Verifies that cancelling an armed native GPU frame_timer on input does not ratchet
 * w->plan.target_ns across repeated input bursts, and that wui_tk_yasl_ui_prepare_frame()
 * clears surface frame_requested after an animating tick so passive input does not force
 * unpaced ON_DEMAND draws. */
static void test_present_native_gpu_cancel_and_ui_frame_request(void)
{
    struct yasl_loop *loop = yasl_loop_create();
    assert(loop != NULL);
    struct present_log log = { .token = 0x300u };
    struct present_fixture f;
    fixture_init(&f, loop);
    wui_tk_host_observer obs = present_observer(&log);
    wui_tk_yasl_host_set_observer(&f.host, &obs);

    int gpu_sentinel = 1;
    assert(f.w->native_count == 1 && f.w->natives[0].surface == f.surface);
    f.w->natives[0].gpu_layer = &gpu_sentinel;
    f.w->present_caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;

    /* Repeated input cancelling an armed frame_timer must not push target_ns far ahead. */
    seed_continuous_report(&f);
    wui_tk_yasl_window_redraw(f.w);
    assert(f.w->frame_timer != 0u && f.w->plan.target_ns != 0u);

    for (unsigned i = 0u; i < 25u; i++) {
        fixture_dispatch(&f, key_event(f.surface, YASL_KEY_PRESS));
        assert(f.w->input_since_frame);
        wui_tk_yasl_window_redraw(f.w);
        assert(f.w->frame_timer == 0u && f.w->natives[0].needs_draw);
        int waited = wait_for_frame(loop, f.w, 50);
        assert(waited >= 0 && waited <= 25);
        wui_tk_yasl_window_redraw(f.w);
        assert(f.w->frame_timer != 0u && f.w->plan.target_ns != 0u);
    }
    uint64_t now = wui_tk_time_now_ns();
    assert(f.w->plan.target_ns <= now + 80000000u);

    /* prepare_frame() drains frame_requested produced by surface_tick() while animating. */
    wui_tk_surface *screen = &f.w->ui.screen;
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, &ANIM_TEST_OPS, NULL);
    wui_tk_surface_set_root(screen, &root);
    wui_tk_yasl_ui_prepare_frame(f.w, 1000u);
    assert(wui_tk_surface_next_deadline(screen) == 1000u);
    assert(!wui_tk_surface_take_frame_request(screen));
    wui_tk_surface_set_root(screen, NULL);
    wui_tk_widget_destroy(&root);
    wui_tk_surface_destroy(screen);

    wui_tk_yasl_window_frame_timer_stop(f.w);
    f.w->natives[0].gpu_layer = NULL;
    fixture_done(&f);
    assert(yasl_loop_destroy(loop) == 0);
}
#endif /* !__APPLE__ */

static void count_scene_paints(const wui_tk_widget *widget, wui_tk_canvas *canvas)
{
    (void)canvas;
    ++*(unsigned *)widget->userdata;
}

static void test_window_scene_reuse(void)
{
    /* Opening more windows than the old per-thread cache held must not make
     * the first window rebuild a clean scene. */
    enum { count = 17 };
    static const wui_tk_widget_ops ops = { .name = "paint", .paint = count_scene_paints };
    struct present_fixture *f = calloc(count, sizeof(*f));
    assert(f);
    wui_tk_widget roots[count];
    unsigned paints[count] = {0};
    wui_tk_yasl_ui_frame frame;
    for (int i = 0; i < count; ++i) {
        fixture_init(&f[i], NULL);
        wui_tk_yasl_window *w = f[i].w;
        wui_tk_yasl_window_test_set_surface(w, NULL);
        wui_tk_widget_init(&roots[i], &ops, &paints[i]);
        assert(wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){ .root = &roots[i] }));
        wui_tk_yasl_window_test_set_surface(w, f[i].surface);
        wui_tk_surface_resize(&w->ui.screen, wui_tk_vec2i_make(320, 200));
        wui_tk_yasl_ui_prepare_frame(w, 1u);
        assert(wui_tk_yasl_ui_build_frame(w, f[i].surface, 1u, &frame));
        assert(frame.scene && paints[i] == 1u);
    }

    wui_tk_yasl_window *w = f[0].w;
    wui_tk_yasl_ui_prepare_frame(w, 2u);
    assert(wui_tk_yasl_ui_build_frame(w, f[0].surface, 2u, &frame));
    assert(paints[0] == 1u);
    wui_tk_scene *scratch = wui_tk_yasl_ui_scene_scratch(w);
    assert(scratch == frame.scene && !scratch->op_count);
    assert(wui_tk_yasl_ui_build_frame(w, f[0].surface, 3u, &frame));
    assert(frame.scene == scratch && paints[0] == 2u);
    wui_tk_widget_invalidate_flags(&roots[0], WUI_TK_WIDGET_INVALIDATE_PAINT);
    /* Pointer routing can take this request before frame preparation. */
    assert(wui_tk_surface_take_frame_request(&w->ui.screen));
    wui_tk_yasl_ui_prepare_frame(w, 4u);
    assert(wui_tk_yasl_ui_build_frame(w, f[0].surface, 4u, &frame));
    assert(paints[0] == 3u);

    /* A hidden overlay keeps its pending layout until it becomes visible. */
    unsigned overlay_paints = 0;
    wui_tk_widget overlay;
    wui_tk_widget_init(&overlay, &ops, &overlay_paints);
    wui_tk_widget_set_hidden(&overlay, true);
    assert(wui_tk_surface_add_overlay(&w->ui.screen, &overlay));
    wui_tk_yasl_ui_prepare_frame(w, 5u);
    assert(wui_tk_yasl_ui_build_frame(w, f[0].surface, 5u, &frame));
    wui_tk_yasl_ui_prepare_frame(w, 6u);
    assert(wui_tk_yasl_ui_build_frame(w, f[0].surface, 6u, &frame));
    assert(paints[0] == 4u && !overlay_paints);
    wui_tk_widget_set_hidden(&overlay, false);
    wui_tk_yasl_ui_prepare_frame(w, 7u);
    assert(wui_tk_yasl_ui_build_frame(w, f[0].surface, 7u, &frame));
    assert(paints[0] == 5u && overlay_paints == 1u);
    wui_tk_surface_remove_overlay(&w->ui.screen, &overlay);
    wui_tk_widget_destroy(&overlay);
    for (int i = 0; i < count; ++i) {
        fixture_done(&f[i]);
        wui_tk_widget_destroy(&roots[i]);
    }
    free(f);
}

static bool consume_input(wui_tk_widget *widget, const wui_tk_ui_event *event, void *ud)
{
    (void)ud;
    if (event->kind == WUI_TK_EVENT_KEY || event->kind == WUI_TK_EVENT_TEXT) {
        wui_tk_surface_request_frame(wui_tk_widget_surface(widget));
        return true;
    }
    return event->kind == WUI_TK_EVENT_POINTER;
}

static void test_frame_input(void)
{
    struct present_fixture f;
    fixture_init(&f, NULL);
    wui_tk_yasl_window *w = f.w;
    w->unpaced = true;
    wui_tk_yasl_window_test_set_surface(w, NULL);
    wui_tk_widget root;
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_widget_set_event_handler(&root, consume_input, NULL);
    wui_tk_widget_set_focusable(&root, true);
    assert(wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){ .root = &root }));
    wui_tk_yasl_window_test_set_surface(w, f.surface);
    wui_tk_surface_resize(&w->ui.screen, wui_tk_vec2i_make(320, 200));
    wui_tk_surface_focus(&w->ui.screen, &root);
    wui_tk_yasl_ui_prepare_frame(w, 1u);

    wui_tk_input_event motion = {
        .kind = WUI_TK_INPUT_KIND_MOUSE,
        .mouse = { .kind = WUI_TK_PTR_MOTION, .pos = { .x = 40, .y = 40 } },
    };
    wui_tk_input_event click = motion;
    click.mouse.kind = WUI_TK_PTR_PRESS;
    click.mouse.button = WUI_TK_POINTER_BUTTON_PRIMARY;
    wui_tk_yasl_ui_test_route(w, &motion);
    wui_tk_session *session = wui_tk_session_create();
    assert(session);
    wui_tk_session_set_live(session, true);
    wui_tk_yasl_host_set_observer(&f.host, wui_tk_session_observer(session));
    wui_tk_yasl_ui_prepare_frame(w, 2u);
    /* An existing redraw must not make passive hover start an input sample. */
    wui_tk_surface_request_frame(&w->ui.screen);
    wui_tk_yasl_ui_test_route(w, &motion);
    assert(!w->timing.input_ns && wui_tk_surface_frame_pending(&w->ui.screen));
    wui_tk_yasl_ui_prepare_frame(w, 2u);
    /* Hovering within the same widget does not start a timer for a future redraw. */
    for (int i = 0; i < 1000; ++i) {
        motion.mouse.pos.x = 40 + i % 100;
        wui_tk_yasl_ui_test_route(w, &motion);
    }
    wui_tk_yasl_window_redraw(w);
    uint64_t token = wui_tk_yasl_window_test_mark_present(w);
    assert(token);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN,
                                         wui_tk_time_now_ns(), 0));
    wui_tk_session_timing timing = wui_tk_session_get_timing(session);
    assert(timing.has_present_screen && !timing.has_input_present && !timing.has_input_screen);

    uint64_t start = wui_tk_time_now_ns();
    wui_tk_yasl_ui_test_route(w, &click);
    uint64_t end = wui_tk_time_now_ns();
    wui_tk_yasl_ui_test_route(w, &motion);
    assert(wui_tk_yasl_window_native_add(w, (struct yasl_surface *)(void *)&root));
    wui_tk_yasl_window_native_compose(w, 1, (wui_tk_framebuffer){0});
    token = wui_tk_yasl_window_test_mark_present(w);
    uint64_t shown = wui_tk_time_now_ns() + WUI_TK_MS_TO_NS(2100);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN, shown, 0));
    timing = wui_tk_session_get_timing(session);
    assert(timing.has_input_present && timing.has_input_screen);
    uint64_t input = shown - timing.input_to_screen_ns;
    assert(input >= start && input <= end);
    assert(timing.input_to_screen_ns >= WUI_TK_MS_TO_NS(2100));

    wui_tk_yasl_ui_prepare_frame(w, 3u);
    wui_tk_input_event key = {
        .kind = WUI_TK_INPUT_KIND_KEY,
        .key = { .action = WUI_TK_INPUT_PRESS },
    };
    /* A non-input redraw can already be pending. A key that changes the
     * same frame still starts a latency sample, even without another wake. */
    wui_tk_surface_request_frame(&w->ui.screen);
    assert(!w->timing.input_ns);
    assert(wui_tk_session_start(session, 32) == WUI_TK_OK);
    wui_tk_yasl_ui_test_route(w, &key);
    assert(w->timing.input_ns);
    char *trace = read_session_trace(session);
    const char *first = strstr(trace, "\"cat\":\"input\"");
    assert(first && !strstr(first + 1, "\"cat\":\"input\""));
    free(trace);
    token = wui_tk_yasl_window_test_mark_present(w);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN,
                                         wui_tk_time_now_ns(), YASL_PRESENT_ESTIMATED));
    timing = wui_tk_session_get_timing(session);
    assert(timing.has_input_screen && timing.input_screen_estimated);

    wui_tk_yasl_ui_test_route(w, &click);
    wui_tk_yasl_host_set_observer(&f.host, NULL);
    wui_tk_yasl_host_set_observer(&f.host, wui_tk_session_observer(session));
    token = wui_tk_yasl_window_test_mark_present(w);
    fixture_dispatch(&f, presented_event(f.surface, token, YASL_PRESENTED_SHOWN,
                                         wui_tk_time_now_ns(), 0));
    assert(wui_tk_session_get_timing(session).input_screen_estimated);
    fixture_done(&f);
    wui_tk_widget_destroy(&root);
    wui_tk_session_destroy(session);
}

static uint64_t next_widget_tick(wui_tk_widget *widget, uint64_t now_ms)
{
    (void)widget;
    return now_ms < 1500u ? 1500u : now_ms;
}

static void test_transition_frame_pacing(void)
{
    struct present_fixture f;
    fixture_init(&f, NULL);
    f.w->unpaced = true;
    static const wui_tk_widget_ops ops = { .name = "blink", .tick = next_widget_tick };
    wui_tk_widget root;
    wui_tk_widget_init(&root, &ops, NULL);
    wui_tk_widget_set_class(&root, "idle");
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".idle { background: #202020; transition-duration: 100ms; }"
        ".active { background: #eeeeee; transition-duration: 100ms; }")) == WUI_TK_OK);
    wui_tk_surface *screen = &f.w->ui.screen;
    wui_tk_surface_set_sheet(screen, &sheet);
    assert(wui_tk_surface_set_root(screen, &root));
    wui_tk_yasl_ui_prepare_frame(f.w, 1000u);
    wui_tk_surface_prepare(screen);
    wui_tk_widget_set_class(&root, "active");
    wui_tk_surface_prepare(screen);

    /* Drawing a scheduled CSS step consumes it. It must not queue another
     * immediate frame before layout computes the next step. */
    uint64_t step = wui_tk_surface_next_deadline(screen);
    assert(step > 1000u && step < 1100u);
    f.w->natives[0].needs_draw = false;
    wui_tk_yasl_ui_prepare_frame(f.w, step);
    assert(!f.w->natives[0].needs_draw);
    wui_tk_surface_prepare(screen);
    assert(wui_tk_surface_next_deadline(screen) > step);
    wui_tk_yasl_ui_prepare_frame(f.w, 1100u);
    wui_tk_surface_prepare(screen);
    assert(!f.w->natives[0].needs_draw);
    assert(wui_tk_surface_next_deadline(screen) == 1500u);

    /* A widget asking for continuous frames still gets one immediately. */
    wui_tk_yasl_ui_prepare_frame(f.w, 1500u);
    assert(f.w->natives[0].needs_draw);
    wui_tk_surface_destroy(screen);
    wui_tk_widget_destroy(&root);
    wui_tk_css_sheet_clear(&sheet);
    fixture_done(&f);
}

int main(void)
{
    test_window_scene_reuse();
    test_frame_input();
    test_transition_frame_pacing();
    test_yasl_host_observer();
    test_present_round_trip();
    test_present_token_zero();
    test_present_outcomes();
    test_present_eviction();
    test_present_observer_replaced();
    test_present_flush();
    test_session_service();
    test_session_detach_before_reap();
#ifndef __APPLE__
    test_present_frame_timer();
    test_present_failed_commit();
    test_present_stale_plan_cleared();
    test_present_native_gpu_pacing();
    test_present_native_gpu_cancel_and_ui_frame_request();
    test_present_x11_fixed_rate_only();
#endif
    return 0;
}
