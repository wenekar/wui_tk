#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <string.h>

int main(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = yasl_surface_create(&(struct yasl_surface_options){
        .title = "timestamp-test",
        .width = 240,
        .height = 180,
        .type = YASL_SURFACE_CPU,
    });
    assert(surf != NULL);
    mc_drain_events(NULL, 0, 0);

    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_KEYBOARD |
                               MC_SEAT_HAS_TOUCH | MC_SEAT_HAS_TABLET_SEAT |
                               MC_SEAT_HAS_REL_POINTER, 0, &si));

    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);
    struct mc_surface_info sinfo;
    assert(mc_get_surface(mc, surf_id, &sinfo));
    assert(sinfo.toplevel_id != 0);

    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf_id, 1.0, 2.0));
    assert(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);

    /* The first millisecond timestamp anchors the seat stream to CLOCK_MONOTONIC. */
    uint64_t before = yasl_time_ns();
    assert(mc_send_pointer_motion(mc, 0, 1234, 3.0, 4.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    uint64_t after = yasl_time_ns();
    assert(ev.surface == surf && ev.action == YASL_POINTER_MOVE);
    assert(ev.time_ns >= before && ev.time_ns <= after);
    const uint64_t base_ns = ev.time_ns;

    /* A press and release in the same frame preserve their individual deltas. */
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 2000, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 3000, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_RELEASED));
    assert(mc_send_pointer_frame(mc, 0));

    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_DOWN);
    assert(ev.time_ns - base_ns == (2000ull - 1234ull) * 1000000ull);
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_UP);
    assert(ev.time_ns - base_ns == (3000ull - 1234ull) * 1000000ull);

    /* Scroll offsets preserve the compositor axis timestamp delta. */
    assert(mc_send_pointer_axis(mc, 0, 4000, WL_POINTER_AXIS_VERTICAL_SCROLL, 10.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_SCROLL, 0));
    assert(ev.surface == surf);
    assert(ev.time_ns - base_ns == (4000ull - 1234ull) * 1000000ull);

    /* Keyboard key and text events preserve compositor inter-event deltas. */
    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "us", NULL, NULL));
    assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), surf_id, NULL, 0));
    assert(mc_send_keyboard_key(mc, 0, mc_next_serial(mc), 5500, KEY_A,
                                WL_KEYBOARD_KEY_STATE_PRESSED));
    assert(mc_send_keyboard_key(mc, 0, mc_next_serial(mc), 5600, KEY_A,
                                WL_KEYBOARD_KEY_STATE_RELEASED));

    assert(mc_wait_event(&ev, YASL_EVENT_KEY, 0));
    assert(ev.surface == surf && ev.action == YASL_KEY_PRESS);
    assert(ev.time_ns - base_ns == (5500ull - 1234ull) * 1000000ull);

    assert(mc_wait_event(&ev, YASL_EVENT_TEXT, 0));
    assert(ev.surface == surf && ev.text != NULL && strcmp(ev.text, "a") == 0);
    assert(ev.time_ns - base_ns == (5500ull - 1234ull) * 1000000ull);

    assert(mc_wait_event(&ev, YASL_EVENT_KEY, 0));
    assert(ev.surface == surf && ev.action == YASL_KEY_RELEASE);
    assert(ev.time_ns - base_ns == (5600ull - 1234ull) * 1000000ull);

    /* Touch down, motion, and up preserve compositor inter-event deltas. */
    assert(mc_send_touch_down(mc, 0, mc_next_serial(mc), 6100, surf_id, 0, 10.0, 20.0));
    assert(mc_send_touch_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_DOWN);
    assert(ev.time_ns - base_ns == (6100ull - 1234ull) * 1000000ull);

    assert(mc_send_touch_motion(mc, 0, 6200, 0, 12.0, 22.0));
    assert(mc_send_touch_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.time_ns - base_ns == (6200ull - 1234ull) * 1000000ull);

    assert(mc_send_touch_up(mc, 0, mc_next_serial(mc), 6300, 0));
    assert(mc_send_touch_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_UP);
    assert(ev.time_ns - base_ns == (6300ull - 1234ull) * 1000000ull);

    /* Tablet frames apply their normalized timestamp to pen and pointer samples. */
    uint32_t tab_id = mc_send_tablet_added(mc, 0, "Timestamp Tablet", 0, 0, "/dev/input/event0");
    uint32_t tool_id = mc_send_tablet_tool_added(mc, 0, MC_TABLET_TOOL_PEN, 1, 0, NULL, 0);
    assert(tab_id != 0 && tool_id != 0);
    assert(mc_display_roundtrip(surf) == 0);

    assert(mc_send_tablet_proximity_in(mc, tool_id, mc_next_serial(mc), tab_id, surf_id));
    assert(mc_send_tablet_motion(mc, tool_id, 20.0, 30.0));
    assert(mc_send_tablet_frame(mc, tool_id, 7400));

    assert(mc_wait_event(&ev, YASL_EVENT_PEN, 0));
    assert(ev.action == YASL_PEN_ENTER);
    assert(ev.time_ns - base_ns == (7400ull - 1234ull) * 1000000ull);
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.time_ns - base_ns == (7400ull - 1234ull) * 1000000ull);

    assert(mc_send_tablet_proximity_out(mc, tool_id));
    assert(mc_wait_event(&ev, YASL_EVENT_PEN, 0) && ev.action == YASL_PEN_LEAVE);
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0) && ev.action == YASL_POINTER_LEAVE);

    /* Clock discontinuities re-anchor near CLOCK_MONOTONIC; wraparound across
     * 2^32 ms preserves the exact +31 ms delta. */
    uint64_t before_jump = yasl_time_ns();
    assert(mc_send_pointer_motion(mc, 0, 0x80000000u, 4.0, 5.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    uint64_t after_jump = yasl_time_ns();
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.time_ns >= before_jump && ev.time_ns <= after_jump);

    const uint32_t high_ms = 0xfffffff0u;
    uint64_t before_wrap = yasl_time_ns();
    assert(mc_send_pointer_motion(mc, 0, high_ms, 5.0, 6.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    uint64_t after_wrap = yasl_time_ns();
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.time_ns >= before_wrap && ev.time_ns <= after_wrap);
    const uint64_t t_before_wrap = ev.time_ns;

    assert(mc_send_pointer_motion(mc, 0, 15u, 6.0, 7.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);
    const uint64_t t_after_wrap = ev.time_ns;
    assert(t_after_wrap - t_before_wrap == 31000000ull);

    /* Relative pointer motion anchors 64-bit microsecond timestamps to
     * CLOCK_MONOTONIC and preserves exact inter-event microsecond deltas. */
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_LOCKED) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si) && si.active_lock_id != 0);

    const uint64_t rel_us = 0x100000001ull;
    assert(mc_send_locked_pointer_locked(mc, si.active_lock_id));
    uint64_t before_rel = yasl_time_ns();
    assert(mc_send_relative_motion(mc, 0, rel_us, 1.0, 2.0, 1.0, 2.0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    uint64_t after_rel = yasl_time_ns();
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.time_ns >= before_rel && ev.time_ns <= after_rel);
    const uint64_t rel_base_ns = ev.time_ns;

    assert(mc_send_relative_motion(mc, 0, rel_us + 2500ull, 2.0, 3.0, 2.0, 3.0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.time_ns - rel_base_ns == 2500000ull);

    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_ARROW) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);

    /* Events without a compositor source time receive the monotonic queue clock. */
    before = yasl_time_ns();
    assert(mc_send_keyboard_leave(mc, 0, mc_next_serial(mc), surf_id));
    assert(mc_wait_event(&ev, YASL_EVENT_INPUT_RESET, 0));
    assert(ev.surface == surf);
    assert(ev.time_ns >= before && ev.time_ns <= yasl_time_ns());

    before = yasl_time_ns();
    assert(mc_send_pointer_motion(mc, 0, 0, 9.0, 10.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.time_ns >= before && ev.time_ns <= yasl_time_ns());

    before = yasl_time_ns();
    assert(mc_send_toplevel_close(mc, sinfo.toplevel_id));
    assert(mc_wait_event(&ev, YASL_EVENT_CLOSE, 0));
    assert(ev.surface == surf);
    assert(ev.time_ns >= before && ev.time_ns <= yasl_time_ns());

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
    return 0;
}
