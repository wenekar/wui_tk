#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdint.h>

static void wait_pointer_action(yasl_surface *surface, enum yasl_pointer_action action)
{
    yasl_event ev;
    for (;;) {
        assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
        if (ev.surface == surface && ev.action == (unsigned)action)
            return;
    }
}

static void send_button(struct mc *mc, yasl_surface *surface, bool press, uint32_t serial)
{
    assert(mc_send_pointer_button(mc, 0, serial, press ? 100 : 110, BTN_LEFT,
                                  press ? WL_POINTER_BUTTON_STATE_PRESSED
                                        : WL_POINTER_BUTTON_STATE_RELEASED));
    assert(mc_send_pointer_frame(mc, 0));
    wait_pointer_action(surface, press ? YASL_POINTER_DOWN : YASL_POINTER_UP);
}

static void expect_seat_request(struct mc *mc, uint32_t toplevel_id, uint16_t opcode,
                                uint64_t seq, uint32_t seat_id, uint32_t serial, int edge)
{
    struct mc_req_view req = {0};
    assert(mc_wait_obj_request(mc, toplevel_id, opcode, seq, 0, &req));
    assert(req.args_len >= (opcode == MC_OP_XDG_TOPLEVEL_RESIZE ? 12u : 8u));
    assert(wire_u32(req.args) == seat_id);
    assert(wire_u32(req.args + 4) == serial);
    if (opcode == MC_OP_XDG_TOPLEVEL_RESIZE)
        assert(wire_u32(req.args + 8) == (uint32_t)edge);
}

static void test_move_resize_and_state_reports(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "move-resize-test",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    });
    assert(s != NULL);
    struct mc_surface_info si = {0};
    assert(mc_wait_toplevel(mc, 0, 0, &si));
    struct mc_seat_info seat = {0};
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_SEAT | MC_SEAT_HAS_POINTER, 0, &seat));
    uint32_t surface_id = mc_surface_id(s);
    assert(surface_id != 0 && si.toplevel_id != 0 && seat.seat_id != 0);
    mc_drain_events(NULL, 0, 0);

    struct yasl_surface_info info = yasl_surface_get_info(s);
    assert(info.state == YASL_STATE_CSD);

    /* Invalid edges fail before touching the backend, and calls without a held
     * press report ESTALE. */
    assert(yasl_surface_begin_move_resize(s, YASL_EDGE_TOP | YASL_EDGE_BOTTOM) == -EINVAL);
    assert(yasl_surface_begin_move_resize(s, YASL_EDGE_LEFT | YASL_EDGE_RIGHT) == -EINVAL);
    assert(yasl_surface_begin_move_resize(s, 16) == -EINVAL);
    assert(yasl_surface_begin_move_resize(s, UINT32_MAX) == -EINVAL);
    assert(yasl_surface_begin_move_resize(s, 0) == -ESTALE);
    assert(yasl_surface_begin_move_resize(s, YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT) == -ESTALE);

    /* A primary press supplies the seat and serial for move and resize requests. */
    uint32_t press_serial = mc_next_serial(mc);
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surface_id, 10.0, 10.0));
    send_button(mc, s, true, press_serial);

    uint64_t seq = mc_req_seq(mc);
    assert(yasl_surface_begin_move_resize(s, 0) == 0);
    mc_display_flush(s);
    expect_seat_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_MOVE, seq,
                        seat.seat_id, press_serial, 0);

    seq = mc_req_seq(mc);
    assert(yasl_surface_begin_move_resize(s, YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT) == 0);
    mc_display_flush(s);
    expect_seat_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_RESIZE, seq,
                        seat.seat_id, press_serial,
                        YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT);

    seq = mc_req_seq(mc);
    assert(yasl_surface_begin_move_resize(s, YASL_EDGE_TOP) == 0);
    mc_display_flush(s);
    expect_seat_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_RESIZE, seq,
                        seat.seat_id, press_serial, YASL_EDGE_TOP);

    send_button(mc, s, false, mc_next_serial(mc));
    assert(yasl_surface_begin_move_resize(s, 0) == -ESTALE);

    /* Maximized and tiled configure reports survive and requests still carry the
     * active press serial. */
    uint32_t maximized = MC_XDG_TOPLEVEL_STATE_MAXIMIZED;
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 800, 600, &maximized, 1,
                                      mc_next_serial(mc)));
    assert(mc_display_roundtrip(s) == 0);
    info = yasl_surface_get_info(s);
    assert(info.state == (YASL_STATE_CSD | YASL_STATE_MAXIMIZED));

    press_serial = mc_next_serial(mc);
    send_button(mc, s, true, press_serial);
    seq = mc_req_seq(mc);
    assert(yasl_surface_begin_move_resize(s, 0) == 0);
    mc_display_flush(s);
    expect_seat_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_MOVE, seq,
                        seat.seat_id, press_serial, 0);
    send_button(mc, s, false, mc_next_serial(mc));

    uint32_t tiled = MC_XDG_TOPLEVEL_STATE_TILED_LEFT;
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 800, 600, &tiled, 1,
                                      mc_next_serial(mc)));
    assert(mc_display_roundtrip(s) == 0);
    info = yasl_surface_get_info(s);
    assert(info.state == (YASL_STATE_CSD | YASL_STATE_TILED));

    press_serial = mc_next_serial(mc);
    send_button(mc, s, true, press_serial);
    seq = mc_req_seq(mc);
    assert(yasl_surface_begin_move_resize(s, YASL_EDGE_LEFT) == 0);
    mc_display_flush(s);
    expect_seat_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_RESIZE, seq,
                        seat.seat_id, press_serial, YASL_EDGE_LEFT);
    send_button(mc, s, false, mc_next_serial(mc));

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_move_resize_and_state_reports();
    return 0;
}
