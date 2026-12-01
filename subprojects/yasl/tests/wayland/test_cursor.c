#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <errno.h>

static yasl_surface *create_window(void)
{
    yasl_surface *surf = yasl_surface_create(&(struct yasl_surface_options){
        .title = "cursor-test",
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

static void test_cursor_without_shape_protocol(void)
{
    struct mc_config cfg = {.no_cursor_shape = true};
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = create_window();
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_TABLET_SEAT, 0, &si));
    assert(si.pointer_shape_dev_id == 0);
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);

    uint32_t tab_id = mc_send_tablet_added(mc, 0, "Test Tablet", 0, 0, "/dev/input/event0");
    uint32_t tool_id = mc_send_tablet_tool_added(mc, 0, MC_TABLET_TOOL_PEN, 1, 0, NULL, 0);
    assert(tab_id != 0 && tool_id != 0);
    assert(mc_display_roundtrip(surf) == 0);

    /* A hidden cursor chosen before either device enters must not send requests
     * yet and must apply when each device enters. */
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_TEXT) == 0);
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_HIDDEN) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);

    struct mc_tool_info ti;
    assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
    assert(si.cursor_hide_count == 0 && ti.cursor_hide_count == 0);
    assert(si.cursor_shape_count == 0 && ti.cursor_shape_count == 0);

    assert(mc_send_pointer_enter(mc, 0, 10, surf_id, 0.0, 0.0));
    assert(mc_send_tablet_proximity_in(mc, tool_id, 11, tab_id, surf_id));
    sync_client_and_server(surf);

    assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
    assert(si.cursor_hide_count == 1 && si.last_cursor_serial == 10 &&
           si.last_cursor_surface_id == 0);
    assert(ti.cursor_hide_count == 1 && ti.last_cursor_serial == 11 &&
           ti.last_cursor_surface_id == 0);

    /* Hiding without cursor-shape-v1 must preserve pointer and tablet input. */
    assert(mc_send_pointer_motion(mc, 0, 100, 12.0, 34.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_tablet_motion(mc, tool_id, 56.0, 78.0));
    assert(mc_send_tablet_frame(mc, tool_id, 100));

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_MOVE);
    assert(ev.surface == surf && ev.x == 12.0 && ev.y == 34.0);

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_PEN && ev.action == YASL_PEN_ENTER);
    assert(ev.surface == surf && ev.x == 56.0 && ev.y == 78.0);

    assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
    assert(ev.type == YASL_EVENT_POINTER && ev.action == YASL_POINTER_MOVE);
    assert(ev.surface == surf && ev.x == 56.0 && ev.y == 78.0);

    assert(mc_display_roundtrip(surf) == 0);
    assert(yasl_wait_event(&ev, 0) == 0);

    /* Each new entry must send a hide request carrying the new enter serial. */
    assert(mc_send_pointer_leave(mc, 0, 12, surf_id));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_tablet_proximity_out(mc, tool_id));
    assert(mc_send_pointer_enter(mc, 0, 13, surf_id, 0.0, 0.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_tablet_tool_type(mc, tool_id, MC_TABLET_TOOL_ERASER));
    assert(mc_send_tablet_proximity_in(mc, tool_id, 14, tab_id, surf_id));
    assert(mc_send_tablet_frame(mc, tool_id, 200));
    sync_client_and_server(surf);
    mc_drain_events(NULL, 0, 0);

    assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
    assert(si.cursor_hide_count == 2 && si.last_cursor_serial == 13);
    assert(ti.cursor_hide_count == 2 && ti.last_cursor_serial == 14);

    /* Visible cursor fallback without cursor-shape-v1 uses wl_pointer.set_cursor. */
    uint32_t prev_set_count = si.cursor_set_count;
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_ARROW) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);

    assert(mc_get_seat(mc, 0, &si));
    assert(si.cursor_shape_count == 0);
    assert(si.cursor_hide_count == 2);
    assert(si.cursor_set_count == prev_set_count + 1);
    assert(si.last_cursor_serial == 13 && si.last_cursor_surface_id != 0);

    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_HIDDEN) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);

    assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
    assert(si.cursor_hide_count == 3 && si.last_cursor_surface_id == 0);
    assert(ti.cursor_hide_count == 3 && ti.last_cursor_surface_id == 0);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_cursor_with_shape_protocol(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = create_window();
    yasl_surface *other = create_window();
    struct mc_seat_info si;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_CURSOR_SHAPE |
                               MC_SEAT_HAS_TABLET_SEAT, 0, &si));
    uint32_t surf_id = mc_surface_id(surf);
    uint32_t other_id = mc_surface_id(other);
    assert(surf_id != 0 && other_id != 0);

    uint32_t tab_id = mc_send_tablet_added(mc, 0, "Test Tablet", 0, 0, "/dev/input/event0");
    uint32_t tool_id = mc_send_tablet_tool_added(mc, 0, MC_TABLET_TOOL_PEN, 2, 0, NULL, 0);
    assert(tab_id != 0 && tool_id != 0);
    assert(mc_display_roundtrip(surf) == 0);

    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_HIDDEN) == 0);
    assert(mc_send_pointer_enter(mc, 0, 20, surf_id, 0.0, 0.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_tablet_proximity_in(mc, tool_id, 21, tab_id, surf_id));
    assert(mc_send_tablet_frame(mc, tool_id, 100));
    sync_client_and_server(surf);
    mc_drain_events(NULL, 0, 0);

    struct mc_tool_info ti;
    assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
    assert(si.cursor_hide_count == 1 && si.last_cursor_serial == 20);
    assert(ti.cursor_hide_count == 1 && ti.last_cursor_serial == 21);
    assert(ti.shape_dev_id != 0);

    /* Re-entering updates both devices with their fresh enter serials. */
    assert(mc_send_pointer_leave(mc, 0, 22, surf_id));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_tablet_proximity_out(mc, tool_id));
    assert(mc_send_pointer_enter(mc, 0, 23, surf_id, 0.0, 0.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_tablet_proximity_in(mc, tool_id, 24, tab_id, surf_id));
    assert(mc_send_tablet_frame(mc, tool_id, 200));
    sync_client_and_server(surf);
    mc_drain_events(NULL, 0, 0);

    assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
    assert(si.cursor_hide_count == 2 && si.last_cursor_serial == 23);
    assert(ti.cursor_hide_count == 2 && ti.last_cursor_serial == 24);

    static const struct {
        enum yasl_cursor cursor;
        uint32_t wire_shape;
    } shapes[] = {
        {YASL_CURSOR_ARROW, MC_CURSOR_SHAPE_DEFAULT},
        {YASL_CURSOR_TEXT, MC_CURSOR_SHAPE_TEXT},
        {YASL_CURSOR_LINK, MC_CURSOR_SHAPE_POINTER},
        {YASL_CURSOR_CROSSHAIR, MC_CURSOR_SHAPE_CROSSHAIR},
        {YASL_CURSOR_MOVE, MC_CURSOR_SHAPE_MOVE},
        {YASL_CURSOR_RESIZE_NWSE, MC_CURSOR_SHAPE_NWSE_RESIZE},
        {YASL_CURSOR_RESIZE_NESW, MC_CURSOR_SHAPE_NESW_RESIZE},
        {YASL_CURSOR_RESIZE_EW, MC_CURSOR_SHAPE_EW_RESIZE},
        {YASL_CURSOR_RESIZE_NS, MC_CURSOR_SHAPE_NS_RESIZE},
    };
    const uint32_t nshapes = (uint32_t)(sizeof(shapes) / sizeof(shapes[0]));

    for (uint32_t i = 0; i < nshapes; i++) {
        uint64_t seq = mc_req_seq(mc);
        assert(yasl_surface_set_cursor(surf, shapes[i].cursor) == 0);
        mc_display_flush(surf);
        assert(mc_wait_request(mc, MC_OBJ_CURSOR_SHAPE_DEV, MC_OP_CURSOR_SHAPE_SET_SHAPE,
                               seq, 0, NULL));
        assert(mc_display_roundtrip(surf) == 0);

        assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
        assert(si.cursor_shape_count == i + 1);
        assert(si.last_cursor_shape == shapes[i].wire_shape);
        assert(si.last_cursor_shape_serial == 23);
        assert(ti.cursor_shape_count == i + 1);
        assert(ti.last_cursor_shape == shapes[i].wire_shape);
        assert(ti.last_cursor_shape_serial == 24);
    }

    /* Repeating the active shape on the pointer must not resend set_shape. */
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_RESIZE_NS) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
    assert(si.cursor_shape_count == nshapes);
    uint32_t tool_shapes_before_hide = ti.cursor_shape_count;

    /* Hiding again sends set_cursor(NULL) on both devices without shape calls. */
    assert(yasl_surface_set_cursor(surf, YASL_CURSOR_HIDDEN) == 0);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);
    assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
    assert(si.cursor_hide_count == 3 && ti.cursor_hide_count == 3);
    assert(si.cursor_shape_count == nshapes && ti.cursor_shape_count == tool_shapes_before_hide);

    /* Updating an unfocused surface or passing out-of-range values must not
     * alter the active cursor on the focused surface. */
    assert(yasl_surface_set_cursor(other, YASL_CURSOR_CROSSHAIR) == 0);
    assert(yasl_surface_set_cursor(surf, (enum yasl_cursor)-1) == -EINVAL);
    assert(yasl_surface_set_cursor(surf, (enum yasl_cursor)(YASL_CURSOR_LOCKED + 1)) == -EINVAL);
    mc_display_flush(surf);
    assert(mc_display_roundtrip(surf) == 0);

    assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
    assert(si.cursor_hide_count == 3 && ti.cursor_hide_count == 3);
    assert(si.cursor_shape_count == nshapes && ti.cursor_shape_count == tool_shapes_before_hide);

    /* Entering the other surface applies its stored visible shape to both devices. */
    assert(mc_send_pointer_leave(mc, 0, 25, surf_id));
    assert(mc_send_pointer_enter(mc, 0, 26, other_id, 10.0, 10.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_tablet_proximity_out(mc, tool_id));
    assert(mc_send_tablet_proximity_in(mc, tool_id, 27, tab_id, other_id));
    assert(mc_send_tablet_frame(mc, tool_id, 300));
    sync_client_and_server(surf);
    mc_drain_events(NULL, 0, 0);

    assert(mc_get_seat(mc, 0, &si) && mc_get_tool(mc, tool_id, &ti));
    assert(si.cursor_shape_count == nshapes + 1);
    assert(si.last_cursor_shape == MC_CURSOR_SHAPE_CROSSHAIR);
    assert(si.last_cursor_shape_serial == 26);
    assert(ti.cursor_shape_count == tool_shapes_before_hide + 1);
    assert(ti.last_cursor_shape == MC_CURSOR_SHAPE_CROSSHAIR);
    assert(ti.last_cursor_shape_serial == 27);

    assert(yasl_surface_destroy(other) == 0);
    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_cursor_without_shape_protocol();
    test_cursor_with_shape_protocol();
    return 0;
}
