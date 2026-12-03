#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <yasl/yasl.h>
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/platform.h"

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

int main(void)
{
    test_yasl_host_observer();
    return 0;
}
