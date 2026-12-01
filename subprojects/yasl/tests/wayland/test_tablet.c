#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <math.h>

static yasl_surface *create_window(void)
{
    yasl_surface *surf = yasl_surface_create(&(struct yasl_surface_options){
        .title = "tablet-test",
        .width = 300,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    });
    assert(surf != NULL);
    mc_drain_events(NULL, 0, 0);
    return surf;
}

static void test_tablet_capability_absent(void)
{
    struct mc_config cfg = {.no_tablet = true};
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    assert(!yasl_has_feature(YASL_FEATURE_TABLET));
    assert(!(yasl_get_features() & YASL_FEATURE_TABLET));
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_pointer_frame_many_buttons(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = create_window();
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER, 0, &si));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);

    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf_id, 10.0, 10.0));
    assert(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);

    /* Deliver 12 button transitions in one pointer frame to grow the press queue. */
    for (int i = 0; i < 12; i++) {
        uint32_t state = (i % 2) ? WL_POINTER_BUTTON_STATE_RELEASED
                                 : WL_POINTER_BUTTON_STATE_PRESSED;
        assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), (uint32_t)(100 + i),
                                      BTN_LEFT, state));
    }
    assert(mc_send_pointer_frame(mc, 0));

    for (int i = 0; i < 12; i++) {
        assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
        assert(ev.surface == surf);
        assert(ev.action == (unsigned)((i % 2) ? YASL_POINTER_UP : YASL_POINTER_DOWN));
        assert(ev.pointer.button == YASL_BUTTON_PRIMARY);
    }
    assert(mc_display_roundtrip(surf) == 0);
    assert(yasl_wait_event(&ev, 0) == 0);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_tablet_tool_and_scroll(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    assert(yasl_has_feature(YASL_FEATURE_TABLET));

    yasl_surface *surf = create_window();
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_TABLET_SEAT, 0, &si));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);

    /* Apply 1.5x fractional scale to verify logical coordinate conversion. */
    struct mc_surface_info sinfo;
    assert(mc_get_surface(mc, surf_id, &sinfo));
    assert(sinfo.frac_scale_id != 0);
    assert(mc_send_fractional_scale(mc, sinfo.frac_scale_id, 180));
    yasl_event ev;
    do {
        assert(mc_wait_event(&ev, YASL_EVENT_WINDOW, 0));
    } while (fabs(ev.window.scale - 1.5) > 1e-6);
    mc_drain_events(NULL, 0, 0);

    uint32_t tab_id = mc_send_tablet_added(mc, 0, "Test Stylus Tablet", 0x056a, 0x0357,
                                           "/dev/input/event0");
    assert(tab_id != 0);
    const uint32_t caps[] = {
        MC_TABLET_CAP_PRESSURE,
        MC_TABLET_CAP_TILT,
        MC_TABLET_CAP_DISTANCE,
        MC_TABLET_CAP_ROTATION,
        MC_TABLET_CAP_SLIDER,
    };
    uint32_t tool_id = mc_send_tablet_tool_added(mc, 0, MC_TABLET_TOOL_PEN, 88ull, 0x1234ull,
                                                 caps, sizeof(caps) / sizeof(caps[0]));
    assert(tool_id != 0);
    assert(mc_display_roundtrip(surf) == 0);

    /* Proximity in with full axis payload and contact down in one tablet frame. */
    assert(mc_send_tablet_proximity_in(mc, tool_id, mc_next_serial(mc), tab_id, surf_id));
    assert(mc_send_tablet_motion(mc, tool_id, 100.0, 120.0));
    assert(mc_send_tablet_pressure(mc, tool_id, 32768));
    assert(mc_send_tablet_tilt(mc, tool_id, -35.0, 42.0));
    assert(mc_send_tablet_distance(mc, tool_id, 16384));
    assert(mc_send_tablet_rotation(mc, tool_id, 17.0));
    assert(mc_send_tablet_slider(mc, tool_id, -32768));
    assert(mc_send_tablet_down(mc, tool_id, mc_next_serial(mc)));
    assert(mc_send_tablet_frame(mc, tool_id, 1000));

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_PEN && ev.surface == surf);
    assert(ev.action == YASL_PEN_ENTER && !ev.pen.in_contact);
    assert(ev.pen.device_id != 0 && ev.pen.tool_id == 88ull);
    assert(ev.pen.tool == YASL_PEN_PEN);
    assert(fabs(ev.x - 100.0) < 1e-3 && fabs(ev.y - 120.0) < 1e-3);

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_PEN && ev.surface == surf);
    assert(ev.action == YASL_PEN_DOWN && ev.pen.in_contact);
    assert(ev.pen.buttons == YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY));
    assert(fabs(ev.x - 100.0) < 1e-3 && fabs(ev.y - 120.0) < 1e-3);
    assert(fabs(ev.pen.pressure - (32768.0 / 65535.0)) < 1e-5);
    assert(fabs(ev.pen.tilt_x - (-35.0)) < 1e-3 && fabs(ev.pen.tilt_y - 42.0) < 1e-3);
    assert(fabs(ev.pen.distance - (16384.0 / 65535.0)) < 1e-5);
    assert(fabs(ev.pen.rotation - 17.0) < 1e-3);
    assert(fabs(ev.pen.tangential - (-32768.0 / 65535.0)) < 1e-5);
    assert(ev.pen.axes == (YASL_PEN_PRESSURE | YASL_PEN_TILT | YASL_PEN_DISTANCE |
                           YASL_PEN_ROTATION | YASL_PEN_TANGENTIAL));

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_MOVE);
    assert(fabs(ev.x - 100.0) < 1e-3 && fabs(ev.y - 120.0) < 1e-3);

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_DOWN);
    assert(ev.pointer.button == YASL_BUTTON_PRIMARY);

    /* Stationary pressure and tilt changes still emit pen and pointer motion. */
    assert(mc_send_tablet_pressure(mc, tool_id, 100000));
    assert(mc_send_tablet_tilt(mc, tool_id, -120.0, 120.0));
    assert(mc_send_tablet_frame(mc, tool_id, 1010));

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_PEN && ev.action == YASL_PEN_MOVE);
    assert(fabs(ev.pen.pressure - 1.0) < 1e-6);
    assert(fabs(ev.pen.tilt_x - (-120.0)) < 1e-3 && fabs(ev.pen.tilt_y - 120.0) < 1e-3);
    assert(fabs(ev.x - 100.0) < 1e-3 && fabs(ev.y - 120.0) < 1e-3);

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_MOVE);
    assert(fabs(ev.x - 100.0) < 1e-3 && fabs(ev.y - 120.0) < 1e-3);

    /* Stylus barrel buttons update pen.button, pen.buttons, and pointer buttons. */
    assert(mc_send_tablet_button(mc, tool_id, mc_next_serial(mc), BTN_STYLUS,
                                 MC_TABLET_BUTTON_PRESSED));
    assert(mc_send_tablet_frame(mc, tool_id, 1015));

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_PEN && ev.action == YASL_PEN_BUTTON);
    assert(ev.pen.button == YASL_BUTTON_SECONDARY && ev.pen.in_contact);
    assert(ev.pen.buttons == (YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY) |
                              YASL_BUTTON_BIT(YASL_BUTTON_SECONDARY)));

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_DOWN);
    assert(ev.pointer.button == YASL_BUTTON_SECONDARY);

    assert(mc_send_tablet_button(mc, tool_id, mc_next_serial(mc), BTN_STYLUS,
                                 MC_TABLET_BUTTON_RELEASED));
    assert(mc_send_tablet_frame(mc, tool_id, 1016));

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_PEN && ev.action == YASL_PEN_BUTTON);
    assert(ev.pen.button == YASL_BUTTON_SECONDARY);
    assert(ev.pen.buttons == YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY));

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_UP);
    assert(ev.pointer.button == YASL_BUTTON_SECONDARY);

    /* Tip lift clears contact and resets pressure to zero. */
    assert(mc_send_tablet_up(mc, tool_id));
    assert(mc_send_tablet_frame(mc, tool_id, 1020));

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_PEN && ev.action == YASL_PEN_UP);
    assert(!ev.pen.in_contact && ev.pen.pressure == 0.0);

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_UP);
    assert(ev.pointer.button == YASL_BUTTON_PRIMARY);

    /* Eraser tool type and wheel clicks report through pen and scroll events. */
    assert(mc_send_tablet_tool_type(mc, tool_id, MC_TABLET_TOOL_ERASER));
    assert(mc_send_tablet_pressure(mc, tool_id, 22000));
    assert(mc_send_tablet_frame(mc, tool_id, 1030));

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_PEN && ev.pen.tool == YASL_PEN_ERASER);
    assert(fabs(ev.pen.pressure - (22000.0 / 65535.0)) < 1e-5);
    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_MOVE);

    assert(mc_send_tablet_wheel(mc, tool_id, 15.0, 1));
    assert(mc_send_tablet_frame(mc, tool_id, 1040));

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_PEN && (ev.pen.axes & YASL_PEN_WHEEL) != 0);
    assert(fabs(ev.pen.wheel_degrees - 15.0) < 1e-3);

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_SCROLL);
    assert(ev.scroll.lines_x == 0.0 && ev.scroll.lines_y == 1.0);

    /* Verify brush, airbrush, and pencil tool type mappings. */
    static const struct {
        uint32_t wire_type;
        enum yasl_pen_tool expected;
    } tool_types[] = {
        {MC_TABLET_TOOL_BRUSH, YASL_PEN_BRUSH},
        {MC_TABLET_TOOL_AIRBRUSH, YASL_PEN_AIRBRUSH},
        {MC_TABLET_TOOL_PENCIL, YASL_PEN_PENCIL},
    };
    for (size_t i = 0; i < sizeof(tool_types) / sizeof(tool_types[0]); i++) {
        assert(mc_send_tablet_tool_type(mc, tool_id, tool_types[i].wire_type));
        assert(mc_send_tablet_motion(mc, tool_id, 101.0 + (double)i, 121.0 + (double)i));
        assert(mc_send_tablet_frame(mc, tool_id, 1050 + (uint32_t)i));

        assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
        assert(ev.type == YASL_EVENT_PEN && ev.action == YASL_PEN_MOVE);
        assert(ev.pen.tool == tool_types[i].expected);
        assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
        assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_MOVE);
    }

    assert(mc_send_tablet_proximity_out(mc, tool_id));
    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_PEN && ev.action == YASL_PEN_LEAVE);
    assert(!ev.pen.in_contact && ev.pen.pressure == 0.0 && ev.pen.buttons == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_LEAVE);

    assert(mc_send_tablet_tool_removed(mc, tool_id));
    assert(mc_send_tablet_removed(mc, tab_id));
    assert(mc_display_roundtrip(surf) == 0);

    /* Pointer scroll: value120 takes precedence over discrete and axis on both axes. */
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf_id, 50.0, 60.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.action == YASL_POINTER_MOVE);

    assert(mc_send_pointer_axis(mc, 0, 2000, WL_POINTER_AXIS_VERTICAL_SCROLL, 10.0));
    assert(mc_send_pointer_axis_discrete(mc, 0, WL_POINTER_AXIS_VERTICAL_SCROLL, 1));
    assert(mc_send_pointer_axis_value120(mc, 0, WL_POINTER_AXIS_VERTICAL_SCROLL, 30));
    assert(mc_send_pointer_axis_value120(mc, 0, WL_POINTER_AXIS_HORIZONTAL_SCROLL, -60));
    assert(mc_send_pointer_frame(mc, 0));

    assert(mc_wait_event(&ev, YASL_EVENT_SCROLL, 0));
    assert(ev.surface == surf);
    assert(fabs(ev.scroll.lines_x - (-0.5)) < 1e-6 && fabs(ev.scroll.lines_y - 0.25) < 1e-6);
    assert(ev.scroll.pixels_x == 0.0 && ev.scroll.pixels_y == 0.0);
    assert(ev.scroll.source == YASL_SCROLL_WHEEL && ev.scroll.phase == YASL_SCROLL_PHASE_NONE);

    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_display_roundtrip(surf) == 0);
    assert(yasl_wait_event(&ev, 0) == 0);

    /* Finger scrolling carries logical pixel offsets and begin/update/end phases. */
    assert(mc_send_pointer_axis_source(mc, 0, WL_POINTER_AXIS_SOURCE_FINGER));
    assert(mc_send_pointer_axis(mc, 0, 2010, WL_POINTER_AXIS_VERTICAL_SCROLL, 1.25));
    assert(mc_send_pointer_axis(mc, 0, 2010, WL_POINTER_AXIS_HORIZONTAL_SCROLL, -2.5));
    assert(mc_send_pointer_frame(mc, 0));

    assert(mc_wait_event(&ev, YASL_EVENT_SCROLL, 0));
    assert(ev.scroll.source == YASL_SCROLL_FINGER && ev.scroll.phase == YASL_SCROLL_BEGIN);
    assert(fabs(ev.scroll.lines_x - (-0.25)) < 1e-6 && fabs(ev.scroll.lines_y - 0.125) < 1e-6);
    assert(fabs(ev.scroll.pixels_x - (-2.5)) < 1e-6 && fabs(ev.scroll.pixels_y - 1.25) < 1e-6);

    assert(mc_send_pointer_axis(mc, 0, 2020, WL_POINTER_AXIS_VERTICAL_SCROLL, 1.25));
    assert(mc_send_pointer_frame(mc, 0));

    assert(mc_wait_event(&ev, YASL_EVENT_SCROLL, 0));
    assert(ev.scroll.source == YASL_SCROLL_FINGER && ev.scroll.phase == YASL_SCROLL_UPDATE);
    assert(fabs(ev.scroll.lines_y - 0.125) < 1e-6 && fabs(ev.scroll.pixels_y - 1.25) < 1e-6);

    assert(mc_send_pointer_axis_stop(mc, 0, 2030, WL_POINTER_AXIS_VERTICAL_SCROLL));
    assert(mc_send_pointer_frame(mc, 0));

    assert(mc_wait_event(&ev, YASL_EVENT_SCROLL, 0));
    assert(ev.scroll.source == YASL_SCROLL_FINGER && ev.scroll.phase == YASL_SCROLL_END);
    assert(ev.scroll.lines_x == 0.0 && ev.scroll.lines_y == 0.0);

    /* Axis stop preserves offsets from the same frame across repeated tiny moves. */
    for (int i = 0; i < 3; i++) {
        assert(mc_send_pointer_axis_source(mc, 0, WL_POINTER_AXIS_SOURCE_FINGER));
        assert(mc_send_pointer_axis(mc, 0, 2040 + (uint32_t)i,
                                    WL_POINTER_AXIS_VERTICAL_SCROLL, 1.25));
        assert(mc_send_pointer_axis(mc, 0, 2040 + (uint32_t)i,
                                    WL_POINTER_AXIS_HORIZONTAL_SCROLL, -2.5));
        assert(mc_send_pointer_axis_stop(mc, 0, 2040 + (uint32_t)i,
                                         WL_POINTER_AXIS_VERTICAL_SCROLL));
        assert(mc_send_pointer_frame(mc, 0));

        assert(mc_wait_event(&ev, YASL_EVENT_SCROLL, 0));
        assert(ev.scroll.source == YASL_SCROLL_FINGER && ev.scroll.phase == YASL_SCROLL_END);
        assert(fabs(ev.scroll.lines_x - (-0.25)) < 1e-6 && fabs(ev.scroll.lines_y - 0.125) < 1e-6);
        assert(fabs(ev.scroll.pixels_x - (-2.5)) < 1e-6 && fabs(ev.scroll.pixels_y - 1.25) < 1e-6);
    }

    assert(mc_send_pointer_axis_source(mc, 0, WL_POINTER_AXIS_SOURCE_WHEEL));
    assert(mc_send_pointer_axis_discrete(mc, 0, WL_POINTER_AXIS_HORIZONTAL_SCROLL, 2));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_SCROLL, 0));
    assert(ev.scroll.source == YASL_SCROLL_WHEEL);
    assert(ev.scroll.lines_x == 2.0 && ev.scroll.lines_y == 0.0);

    assert(mc_send_pointer_axis_source(mc, 0, WL_POINTER_AXIS_SOURCE_CONTINUOUS));
    assert(mc_send_pointer_axis(mc, 0, 2060, WL_POINTER_AXIS_VERTICAL_SCROLL, 5.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_SCROLL, 0));
    assert(ev.scroll.source == YASL_SCROLL_CONTINUOUS && ev.scroll.phase == YASL_SCROLL_BEGIN);
    assert(fabs(ev.scroll.lines_y - 0.5) < 1e-6 && fabs(ev.scroll.pixels_y - 5.0) < 1e-6);

    assert(mc_send_pointer_axis_stop(mc, 0, 2070, WL_POINTER_AXIS_VERTICAL_SCROLL));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_SCROLL, 0));
    assert(ev.scroll.source == YASL_SCROLL_CONTINUOUS && ev.scroll.phase == YASL_SCROLL_END);

    /* Leaving the surface discards uncommitted axis state. */
    assert(mc_send_pointer_axis_value120(mc, 0, WL_POINTER_AXIS_VERTICAL_SCROLL, 60));
    assert(mc_send_pointer_leave(mc, 0, mc_next_serial(mc), surf_id));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_LEAVE);

    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_display_roundtrip(surf) == 0);
    assert(yasl_wait_event(&ev, 0) == 0);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_tablet_capability_absent();
    test_pointer_frame_many_buttons();
    test_tablet_tool_and_scroll();
    return 0;
}
