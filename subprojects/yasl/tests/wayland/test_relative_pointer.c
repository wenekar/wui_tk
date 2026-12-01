#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <math.h>

static yasl_surface *create_window(void)
{
    yasl_surface *surf = yasl_surface_create(&(struct yasl_surface_options){
        .title = "relative-pointer-test",
        .width = 200,
        .height = 150,
        .type = YASL_SURFACE_CPU,
    });
    assert(surf != NULL);
    mc_drain_events(NULL, 0, 0);
    return surf;
}

static void sync_client_and_server(const yasl_surface *surf)
{
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_display_roundtrip(surf) == 0);
}

static void test_missing_protocols(void)
{
    struct mc_config configs[2] = {
        {.no_relative_pointer = true},
        {.no_pointer_constraints = true},
    };
    for (size_t i = 0; i < 2; i++) {
        struct mc *mc = mc_start(&configs[i]);
        assert(mc != NULL);
        assert(mc_init_yasl(mc, NULL) == 0);
        assert(!yasl_has_feature(YASL_FEATURE_LOCKED_CURSOR));

        yasl_surface *surf = create_window();
        struct mc_seat_info si;
        assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER, 0, &si));
        assert(yasl_surface_set_cursor(surf, YASL_CURSOR_LOCKED) < 0);
        mc_display_flush(surf);
        assert(mc_display_roundtrip(surf) == 0);

        assert(mc_get_seat(mc, 0, &si));
        assert(si.lock_create_count == 0 && si.active_lock_id == 0);

        assert(yasl_surface_destroy(surf) == 0);
        assert(yasl_shutdown() == 0);
        mc_stop(mc);
    }
}

static void test_relative_lock_lifecycle(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    assert(yasl_has_feature(YASL_FEATURE_LOCKED_CURSOR));

    yasl_surface *surf = create_window();
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_REL_POINTER |
                               MC_SEAT_HAS_CURSOR_SHAPE, 0, &si));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);

    /* Apply 2x fractional scale so logical/device scaling is exercised. */
    struct mc_surface_info sinfo;
    assert(mc_get_surface(mc, surf_id, &sinfo));
    assert(sinfo.frac_scale_id != 0);
    assert(mc_send_fractional_scale(mc, sinfo.frac_scale_id, 240));
    yasl_event ev;
    do {
        assert(mc_wait_event(&ev, YASL_EVENT_WINDOW, 0));
    } while (fabs(ev.window.scale - 2.0) > 1e-6);
    assert(fabs(yasl_surface_get_info(surf).scale - 2.0) < 1e-6);
    mc_drain_events(NULL, 0, 0);

    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_TEXT) == 0);
    assert(mc_send_pointer_enter(mc, 0, 10, surf_id, 5.0, 5.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE && ev.x == 5.0 && ev.y == 5.0);

    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si));
    assert(si.cursor_shape_count == 1 && si.last_cursor_shape == MC_CURSOR_SHAPE_TEXT);

    /* Locking creates a persistent lock on the seat's pointer and hides the cursor. */
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_LOCKED) == 0);
    mc_display_flush(surf);
    assert(mc_wait_request(mc, MC_OBJ_PTR_CONSTRAINTS, MC_OP_PTR_CONSTRAINTS_LOCK_POINTER,
                           seq, 0, NULL));
    assert(mc_display_roundtrip(surf) == 0);

    assert(mc_get_seat(mc, 0, &si));
    assert(si.lock_create_count == 1 && si.active_lock_id != 0);
    assert(si.last_lock_surface_id == surf_id);
    assert(si.last_lock_lifetime == MC_LOCK_LIFETIME_PERSISTENT);
    assert(si.cursor_hide_count == 1 && si.last_cursor_surface_id == 0);
    uint32_t lock1 = si.active_lock_id;

    /* Before locked arrives, relative samples are ignored and motion stays absolute. */
    assert(mc_send_relative_motion(mc, 0, 1000, 3.0, 3.0, 3.0, 3.0));
    assert(mc_send_pointer_motion(mc, 0, 20, 7.0, 5.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.x == 7.0 && ev.y == 5.0);
    assert(ev.pointer.dx == 2.0 && ev.pointer.dy == 0.0);
    assert(mc_display_roundtrip(surf) == 0);
    assert(yasl_wait_event(&ev, 0) == 0);

    /* Once locked, relative motion uses unaccelerated deltas with frozen position. */
    assert(mc_send_locked_pointer_locked(mc, lock1));
    uint64_t t_before = yasl_time_ns();
    assert(mc_send_relative_motion(mc, 0, 2000, 3.5, -2.0, 3.5, -2.0));
    assert(mc_send_relative_motion(mc, 0, 3000, 1000.0, 0.0, 1000.0, 0.0));
    assert(mc_send_relative_motion(mc, 0, 4000, 9.0, 4.0, 1.5, -2.5));

    yasl_event ev1, ev2, ev3;
    assert(mc_wait_event(&ev1, YASL_EVENT_POINTER, 0));
    assert(ev1.action == YASL_POINTER_MOVE);
    assert(ev1.x == 7.0 && ev1.y == 5.0);
    assert(ev1.pointer.dx == 3.5 && ev1.pointer.dy == -2.0);
    assert(ev1.time_ns >= t_before && ev1.time_ns <= yasl_time_ns());

    assert(mc_wait_event(&ev2, YASL_EVENT_POINTER, 0));
    assert(ev2.action == YASL_POINTER_MOVE);
    assert(ev2.x == 7.0 && ev2.y == 5.0);
    assert(ev2.pointer.dx == 1000.0 && ev2.pointer.dy == 0.0);
    assert(ev2.time_ns - ev1.time_ns == 1000000ull);

    assert(mc_wait_event(&ev3, YASL_EVENT_POINTER, 0));
    assert(ev3.action == YASL_POINTER_MOVE);
    assert(ev3.x == 7.0 && ev3.y == 5.0);
    assert(ev3.pointer.dx == 1.5 && ev3.pointer.dy == -2.5);
    assert(ev3.time_ns - ev2.time_ns == 1000000ull);

    /* Deactivation returns to absolute motion without destroying the lock object. */
    assert(mc_send_locked_pointer_unlocked(mc, lock1));
    assert(mc_send_relative_motion(mc, 0, 5000, 5.0, 5.0, 5.0, 5.0));
    assert(mc_send_pointer_motion(mc, 0, 30, 8.0, 5.0));
    assert(mc_send_pointer_frame(mc, 0));

    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.x == 8.0 && ev.y == 5.0);
    assert(ev.pointer.dx == 1.0 && ev.pointer.dy == 0.0);
    assert(mc_display_roundtrip(surf) == 0);
    assert(yasl_wait_event(&ev, 0) == 0);

    assert(mc_get_seat(mc, 0, &si));
    assert(si.lock_destroy_count == 0 && si.active_lock_id == lock1);

    assert(mc_send_locked_pointer_locked(mc, lock1));
    assert(mc_display_roundtrip(surf) == 0);

    /* Unlocking destroys the lock and restores the chosen cursor shape. */
    seq = mc_req_seq(mc);
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_TEXT) == 0);
    mc_display_flush(surf);
    assert(mc_wait_request(mc, MC_OBJ_LOCKED_PTR, MC_OP_LOCKED_POINTER_DESTROY, seq, 0, NULL));
    assert(mc_display_roundtrip(surf) == 0);

    assert(mc_get_seat(mc, 0, &si));
    assert(si.lock_destroy_count == 1 && si.active_lock_id == 0);
    assert(si.cursor_shape_count == 2 && si.last_cursor_shape == MC_CURSOR_SHAPE_TEXT);

    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_TEXT) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si));
    assert(si.lock_destroy_count == 1 && si.cursor_shape_count == 2);

    /* Re-locking and unlocking with YASL_CURSOR_ARROW restores default shape. */
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_LOCKED) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si));
    assert(si.lock_create_count == 2 && si.active_lock_id != 0 && si.cursor_hide_count == 2);

    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_ARROW) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si));
    assert(si.lock_destroy_count == 2 && si.active_lock_id == 0);
    assert(si.last_cursor_shape == MC_CURSOR_SHAPE_DEFAULT);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_two_seat_lock_transfer(void)
{
    struct mc_config cfg = {.seat_count = 2};
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = create_window();
    struct mc_seat_info s0, s1;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_REL_POINTER, 0, &s0));
    assert(mc_wait_seat(mc, 1, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_REL_POINTER, 0, &s1));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);

    /* Send a button press on seat 0 so seat 0 becomes the active seat before locking. */
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf_id, 20.0, 20.0));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 110, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_RELEASED));
    assert(mc_send_pointer_frame(mc, 0));

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0) && ev.action == YASL_POINTER_MOVE);
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0) && ev.action == YASL_POINTER_DOWN);
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0) && ev.action == YASL_POINTER_UP);

    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_LOCKED) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);

    assert(mc_get_seat(mc, 0, &s0) && mc_get_seat(mc, 1, &s1));
    assert(s0.lock_create_count == 1 && s0.active_lock_id != 0);
    assert(s0.last_lock_surface_id == surf_id);
    assert(s1.lock_create_count == 0 && s1.active_lock_id == 0);

    assert(mc_send_locked_pointer_locked(mc, s0.active_lock_id));
    assert(mc_send_relative_motion(mc, 1, 1000, 99.0, 99.0, 99.0, 99.0));
    assert(mc_send_relative_motion(mc, 0, 2000, 2.5, -1.5, 2.5, -1.5));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(fabs(ev.pointer.dx - 2.5) < 1e-3 && fabs(ev.pointer.dy - (-1.5)) < 1e-3);

    /* Removing seat 0's pointer destroys its lock and transfers locking to seat 1. */
    assert(mc_send_seat_capabilities(mc, 0, WL_SEAT_CAPABILITY_KEYBOARD));
    sync_client_and_server(surf);

    assert(mc_get_seat(mc, 0, &s0) && mc_get_seat(mc, 1, &s1));
    assert(s0.pointer_id == 0 && s0.lock_destroy_count == 1 && s0.active_lock_id == 0);
    assert(s1.lock_create_count == 1 && s1.active_lock_id != 0);
    assert(s1.last_lock_surface_id == surf_id);

    /* The transferred lock starts inactive until the compositor sends locked on seat 1. */
    assert(mc_send_pointer_enter(mc, 1, mc_next_serial(mc), surf_id, 10.0, 10.0));
    assert(mc_send_pointer_frame(mc, 1));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE && ev.x == 10.0 && ev.y == 10.0);

    assert(mc_send_relative_motion(mc, 1, 3000, 8.0, 8.0, 8.0, 8.0));
    assert(mc_send_pointer_motion(mc, 1, 200, 12.0, 10.0));
    assert(mc_send_pointer_frame(mc, 1));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE && ev.x == 12.0 && ev.y == 10.0);
    assert(ev.pointer.dx == 2.0 && ev.pointer.dy == 0.0);

    assert(mc_send_locked_pointer_locked(mc, s1.active_lock_id));
    assert(mc_send_relative_motion(mc, 1, 4000, 4.0, -3.0, 4.0, -3.0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE && ev.x == 12.0 && ev.y == 10.0);
    assert(fabs(ev.pointer.dx - 4.0) < 1e-3 && fabs(ev.pointer.dy - (-3.0)) < 1e-3);

    /* Unlocking releases seat 1's lock cleanly. */
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_ARROW) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);

    assert(mc_get_seat(mc, 1, &s1));
    assert(s1.lock_destroy_count == 1 && s1.active_lock_id == 0);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_fractional_scale_unaccel_exact(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = create_window();
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_REL_POINTER, 0, &si));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);

    /* Apply a non-power-of-two fractional scale (4/3) to verify that YASL
     * preserves exact unaccelerated deltas without scaling and ignores
     * accelerated dx/dy values. */
    struct mc_surface_info sinfo;
    assert(mc_get_surface(mc, surf_id, &sinfo));
    assert(sinfo.frac_scale_id != 0);
    assert(mc_send_fractional_scale(mc, sinfo.frac_scale_id, 160));
    yasl_event ev;
    double expected_scale = 160.0 / 120.0;
    do {
        assert(mc_wait_event(&ev, YASL_EVENT_WINDOW, 0));
    } while (fabs(ev.window.scale - expected_scale) > 1e-6);
    assert(fabs(yasl_surface_get_info(surf).scale - expected_scale) < 1e-6);
    mc_drain_events(NULL, 0, 0);

    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf_id, 9.0, 12.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);

    uint64_t seq = mc_req_seq(mc);
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_LOCKED) == 0);
    mc_display_flush(surf);
    assert(mc_wait_request(mc, MC_OBJ_PTR_CONSTRAINTS, MC_OP_PTR_CONSTRAINTS_LOCK_POINTER,
                           seq, 0, NULL));
    assert(mc_display_roundtrip(surf) == 0);

    assert(mc_get_seat(mc, 0, &si));
    assert(si.active_lock_id != 0);
    assert(mc_send_locked_pointer_locked(mc, si.active_lock_id));

    assert(mc_send_relative_motion(mc, 0, 10000, 11.5, -6.25, 3.25, -1.75));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.pointer.dx == 3.25 && ev.pointer.dy == -1.75);

    assert(mc_send_relative_motion(mc, 0, 11000, 0.0, 0.0, 0.0, 0.0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);
    assert(ev.pointer.dx == 0.0 && ev.pointer.dy == 0.0);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_missing_protocols();
    test_relative_lock_lifecycle();
    test_two_seat_lock_transfer();
    test_fractional_scale_unaccel_exact();
    return 0;
}
