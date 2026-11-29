#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <yasl/yasl.h>
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"

/* The hooks count the requests. They cancel first and allow later, so the
 * test shows that the host asks again. */
struct veto_state {
    int close_asks;
    int quit_asks;
    bool close_allowed;
    bool quit_allowed;
};

static bool on_close(void *ud, wui_tk_yasl_window *w)
{
    (void)w;
    struct veto_state *state = ud;
    state->close_asks++;
    return state->close_allowed;
}

static bool on_quit_request(void *ud)
{
    struct veto_state *state = ud;
    state->quit_asks++;
    return state->quit_allowed;
}

static void on_quit(void *ud)
{
    struct veto_state *state = ud;
    assert(state->quit_allowed);
}

/* A canceled close keeps the window open. The host asks again on the next
 * request, and the close runs when the handler allows it. */
static void close_veto_test(void)
{
    struct veto_state state = {0};
    wui_tk_yasl_host host = {0};
    wui_tk_yasl_host_init(&host, NULL, NULL, &(wui_tk_yasl_host_hooks){
        .close = on_close,
        .quit_request = on_quit_request,
        .quit = on_quit,
        .ud = &state,
    });
    wui_tk_yasl_window *w = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(w);
    struct yasl_surface *surface = (struct yasl_surface *)&host;
    wui_tk_yasl_window_test_set_surface(w, surface);
    wui_tk_yasl_host_test_set_destroying(&host, true);

    assert(!wui_tk_yasl_host_request_close(w));
    assert(state.close_asks == 1);
    assert(!wui_tk_yasl_window_closed(w));

    struct yasl_event ev = { .type = YASL_EVENT_CLOSE, .surface = surface };
    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(state.close_asks == 2);
    assert(!wui_tk_yasl_window_closed(w));

    state.close_allowed = true;
    assert(wui_tk_yasl_host_request_close(w));
    assert(state.close_asks == 3);
    wui_tk_yasl_window_test_set_surface(w, NULL);
    wui_tk_yasl_window_destroy(w);
    wui_tk_yasl_host_test_cleanup(&host);
}

/* A canceled quit runs no action. A later allowed request runs it once. */
static void quit_veto_test(void)
{
    struct veto_state state = {0};
    wui_tk_yasl_host host = {0};
    wui_tk_yasl_host_init(&host, NULL, NULL, &(wui_tk_yasl_host_hooks){
        .quit_request = on_quit_request,
        .quit = on_quit,
        .ud = &state,
    });
    wui_tk_yasl_host_test_set_destroying(&host, true);
    struct yasl_event ev = { .type = YASL_EVENT_QUIT };

    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(state.quit_asks == 1);

    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(state.quit_asks == 2);

    state.quit_allowed = true;
    wui_tk_yasl_host_dispatch_event(&host, &ev);
    assert(state.quit_asks == 3);
    wui_tk_yasl_host_test_cleanup(&host);
}

/* Without hooks the host allows both requests. */
static void no_hook_test(void)
{
    wui_tk_yasl_host host = {0};
    wui_tk_yasl_host_init(&host, NULL, NULL, NULL);
    wui_tk_yasl_window *w = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(w);
    assert(wui_tk_yasl_host_request_close(w));
    assert(wui_tk_yasl_host_request_quit(&host));
    wui_tk_yasl_window_destroy(w);
    wui_tk_yasl_host_test_cleanup(&host);
}

int main(void)
{
    close_veto_test();
    quit_veto_test();
    no_hook_test();
    return 0;
}
