/* White-box test of how the YASL window host of the application runner draws while the system
 * blocks a pump. The test replaces the YASL loop: a step runs scripted passes, and each pass
 * delivers an event and then fires the due timer, as a YASL loop step and each service of a
 * blocked wait do. */

#include <yasl/yasl.h>
#include "wui_tk/view.h"

static int fake_step(yasl_loop *loop, int timeout_ms);
static uint64_t fake_add_timer(yasl_loop *loop, uint64_t delay_ns,
                               uint64_t (*callback)(void *, uint64_t, uint64_t), void *userdata);
static bool fake_del_timer(yasl_loop *loop, uint64_t id);
static void *fake_get_userdata(const yasl_surface *surface);
static struct yasl_surface_info fake_get_info(const yasl_surface *surface);
static bool fake_dispatch(wui_tk_surface *surface, const wui_tk_ui_event *event);

#define yasl_loop_step fake_step
#define yasl_loop_add_timer fake_add_timer
#define yasl_loop_del_timer fake_del_timer
#define yasl_surface_get_userdata fake_get_userdata
#define yasl_surface_get_info fake_get_info
#define wui_tk_surface_dispatch fake_dispatch
#include "../../src/host/yasl/app_window.c"

#include <assert.h>

#define MS UINT64_C(1000000)

static wui_tk_app_window window;
static yasl_app_window state;

static struct {
    uint64_t id;
    uint64_t delay_ns;
    uint64_t (*callback)(void *, uint64_t, uint64_t);
    void *userdata;
} timer;

static struct {
    unsigned passes;
    bool event;   /* The first pass delivers an event. */
    bool refresh; /* The first pass calls the refresh callback, as a live resize does. */
} script;

static unsigned draws;
static unsigned forced;
static int next_wait;

static int draw(wui_tk_app_window *w, bool force) {
    assert(w == &window && !state.dispatching);
    draws++;
    forced += force;
    return next_wait;
}

static uint64_t fake_add_timer(yasl_loop *loop, uint64_t delay_ns,
                               uint64_t (*callback)(void *, uint64_t, uint64_t), void *userdata) {
    static uint64_t last_id;
    (void)loop;
    assert(!timer.id);
    timer.id = ++last_id;
    timer.delay_ns = delay_ns;
    timer.callback = callback;
    timer.userdata = userdata;
    return timer.id;
}

static bool fake_del_timer(yasl_loop *loop, uint64_t id) {
    (void)loop;
    assert(timer.id && timer.id == id);
    timer.id = 0u;
    return true;
}

static void *fake_get_userdata(const yasl_surface *surface) {
    (void)surface;
    return &window;
}

static struct yasl_surface_info fake_get_info(const yasl_surface *surface) {
    (void)surface;
    return (struct yasl_surface_info){ .scale = 2.0 };
}

static unsigned dispatches;
static wui_tk_ui_event dispatched;

static bool fake_dispatch(wui_tk_surface *surface, const wui_tk_ui_event *event) {
    (void)surface;
    dispatches++;
    dispatched = *event;
    return true;
}

static void scroll_dispatch_test(void) {
    yasl_event event = {
        .type = YASL_EVENT_SCROLL, .x = 3.5, .y = 6, .mods = YASL_MOD_ALT,
        .scroll = {
            .source = YASL_SCROLL_CONTINUOUS,
            .pixels_x = -0.25, .pixels_y = 12.5, .lines_x = -0.125, .lines_y = 0.5,
        },
    };
    yasl_app_dispatch(&window, &event, 42u);
    assert(dispatches == 1 && dispatched.time_ms == 42u && dispatched.kind == WUI_TK_EVENT_POINTER);
    const wui_tk_pointer_event *p = &dispatched.data.pointer;
    assert(p->kind == WUI_TK_POINTER_SCROLL && p->mods == WUI_TK_UI_MOD_ALT);
    assert(p->pos.x == 7 && p->pos.y == 12 && p->scroll_is_distance && !p->notches);
    assert(p->scroll_x == -0.5f && p->scroll_y == -25.0f);

    event.scroll.source = YASL_SCROLL_WHEEL;
    yasl_app_dispatch(&window, &event, 43u);
    assert(dispatches == 2 && p->notches && !p->scroll_is_distance);
    assert(p->scroll_x == -0.125f && p->scroll_y == -0.5f);
    event.scroll = (struct yasl_scroll_event){ .phase = YASL_SCROLL_END };
    yasl_app_dispatch(&window, &event, 44u);
    assert(dispatches == 2);
}

static int fake_step(yasl_loop *loop, int timeout_ms) {
    (void)loop;
    (void)timeout_ms;
    for (unsigned i = 0u; i < script.passes; i++) {
        if (i == 0u && script.event) {
            yasl_app_on_event(&window, &(yasl_event){.type = YASL_EVENT_REFRESH});
        }
        if (i == 0u && script.refresh) {
            yasl_app_refresh(NULL);
        }
        if (timer.id) {
            uint64_t next = timer.callback(timer.userdata, timer.id, timer.delay_ns);
            timer.delay_ns = next;
            if (!next) {
                timer.id = 0u;
            }
        }
    }
    return 0;
}

static void pump(int timeout_ms, unsigned passes, bool event, bool refresh) {
    draws = 0u;
    forced = 0u;
    script.passes = passes;
    script.event = event;
    script.refresh = refresh;
    assert(yasl_app_pump(&window, timeout_ms) == WUI_TK_OK);
    assert(!timer.id && !state.frame_timer);
}

int main(void) {
    window.state = &state;
    window.draw = draw;
    scroll_dispatch_test();

    /* A pump that returns after one pass leaves the frame to the runner. */
    next_wait = -1;
    pump(-1, 1u, true, false);
    assert(!draws && window.changed);
    pump(20, 1u, false, false);
    assert(!draws);

    /* A blocked pump draws after an event, and at the deadline that it waits for. */
    pump(-1, 4u, true, false);
    assert(draws == 1u && !forced);
    pump(20, 4u, false, false);
    assert(draws == 1u && !forced);

    /* It continues while the runner schedules frames, and it does not spin at 0. */
    next_wait = 0;
    pump(-1, 4u, true, false);
    assert(draws == 3u);
    assert(timer.delay_ns == MS);
    next_wait = 25;
    pump(-1, 4u, true, false);
    assert(draws == 3u && timer.delay_ns == 25u * MS);

    /* Without an event or a deadline, a blocked pump arms no timer. */
    pump(-1, 4u, false, false);
    assert(!draws);

    /* A refresh draws at once, and it waits when an event callback is on the stack. */
    next_wait = -1;
    pump(-1, 1u, false, true);
    assert(draws == 1u && forced == 1u);
    window.changed = false;
    draws = 0u;
    state.dispatching = true;
    yasl_app_refresh(NULL);
    state.dispatching = false;
    assert(!draws && window.changed);

    /* No run loop is active before the first pump. */
    window.draw = NULL;
    window.changed = false;
    yasl_app_refresh(NULL);
    assert(!draws && window.changed);
    return 0;
}
