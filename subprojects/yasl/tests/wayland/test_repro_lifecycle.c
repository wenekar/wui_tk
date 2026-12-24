/* Regression tests for Wayland display initialization and read-loop lifecycle. */
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

struct lifecycle_ctx {
    yasl_surface *first;
    yasl_surface *second;
    bool create_second_in_callback;
    int events_seen;
};

static void lifecycle_on_event(void *userdata, const yasl_event *event)
{
    struct lifecycle_ctx *ctx = userdata;
    ctx->events_seen++;
    if (ctx->create_second_in_callback && !ctx->second &&
        event->type == YASL_EVENT_WINDOW && event->surface == ctx->first) {
        ctx->create_second_in_callback = false;
        struct yasl_surface_options opts = {
            .title = "repro3-callback-second",
            .width = 240,
            .height = 180,
            .type = YASL_SURFACE_CPU,
        };
        ctx->second = yasl_surface_create(&opts);
        assert(ctx->second != NULL);
    }
}

static void assert_ping_pong(struct mc *mc, yasl_loop *loop, uint32_t serial)
{
    uint64_t seq = mc_req_seq(mc);
    assert(mc_send_wm_ping(mc, serial));

    /* One loop step reads and dispatches xdg_wm_base.ping (queueing pong); a
     * following zero-timeout prepare step flushes the queued pong immediately. */
    for (int i = 0; i < 10 && mc_last_pong_serial(mc) != serial; i++) {
        assert(yasl_loop_step(loop, i == 0 ? 200 : 10) >= 0);
        if (mc_last_pong_serial(mc) == serial)
            break;
        assert(yasl_loop_step(loop, 0) >= 0);
        if (mc_wait_request(mc, MC_OBJ_XDG_WM_BASE, MC_OP_XDG_WM_BASE_PONG, seq, 20, NULL))
            break;
    }
    assert(mc_last_pong_serial(mc) == serial);
}

/* Finding 1: yasl_init() runs a second roundtrip so initial outputs and seat
 * devices are bound before the first event wait or loop step. */
static void test_finding_1_initial_roundtrip(void)
{
    struct mc_config cfg = {
        .seat_count = 1,
        .seat_caps = {WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD},
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    /* Immediately after yasl_init(), before any wait or loop step, the initial
     * output must be populated and drag capability must be available. */
    assert(yasl_get_monitor_count() == 1);
    struct yasl_monitor_info mi = {0};
    assert(yasl_get_monitor(0, &mi) == 0);
    assert(mi.width == 1920 && mi.height == 1080);
    assert((yasl_get_features() & YASL_FEATURE_DRAG) != 0);

    struct mc_seat_info seat = {0};
    assert(mc_get_seat(mc, 0, &seat));
    assert(seat.seat_id != 0);

    /* wl_seat.capabilities ran during the second roundtrip in yasl_init(), queueing
     * wl_seat.get_pointer and wl_seat.get_keyboard in libwayland's client buffer.
     * A single zero-timeout poll flushes those outbound requests without triggering
     * any new registry bind or roundtrip. */
    uint64_t seq_after_init = mc_req_seq(mc);
    if (seat.pointer_id == 0 || seat.keyboard_id == 0) {
        yasl_event ev;
        (void)yasl_wait_event(&ev, 0);
        assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_KEYBOARD, 0, &seat));
    }
    assert(seat.pointer_id != 0 && seat.keyboard_id != 0);
    assert(mc_count_kind_requests(mc, MC_OBJ_REGISTRY, 0, seq_after_init) == 0);

    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Finding 3: creating a toplevel while an explicit loop drives the Wayland display
 * (internally cancelling and re-arming read preparation across its roundtrip) must
 * not stall subsequent xdg_wm_base.ping handling. */
static void test_finding_3_toplevel_create_read_loop(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);

    yasl_loop *loop = yasl_loop_create();
    assert(loop != NULL);

    struct lifecycle_ctx ctx = {0};
    struct yasl_options opts = {
        .backend = YASL_BACKEND_WAYLAND,
        .loop = loop,
        .on_event = lifecycle_on_event,
        .userdata = &ctx,
    };
    assert(mc_init_yasl(mc, &opts) == 0);

    struct yasl_surface_options s1_opts = {
        .title = "repro3-first",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    };
    ctx.first = yasl_surface_create(&s1_opts);
    assert(ctx.first != NULL);

    /* Step once so the explicit loop prepares and checks the Wayland descriptor
     * and creates a second toplevel from inside on_event during the step. */
    ctx.create_second_in_callback = true;
    assert(yasl_loop_step(loop, 50) >= 0);
    assert(ctx.second != NULL);
    assert_ping_pong(mc, loop, 4242);

    /* Also create another toplevel directly between loop steps and verify ping/pong
     * still completes without stalling. */
    struct yasl_surface_options s3_opts = {
        .title = "repro3-third",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *third = yasl_surface_create(&s3_opts);
    assert(third != NULL);
    assert_ping_pong(mc, loop, 4243);

    assert(yasl_surface_destroy(third) == 0);
    assert(yasl_surface_destroy(ctx.second) == 0);
    assert(yasl_surface_destroy(ctx.first) == 0);
    assert(yasl_shutdown() == 0);
    assert(yasl_loop_destroy(loop) == 0);
    mc_stop(mc);
}

int main(void)
{
    test_finding_1_initial_roundtrip();
    test_finding_3_toplevel_create_read_loop();
    return 0;
}
