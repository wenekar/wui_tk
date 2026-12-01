#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static void sync_wire(const yasl_surface *surface)
{
    assert(mc_display_roundtrip(surface) == 0);
    assert(mc_display_roundtrip(surface) == 0);
}

static yasl_surface *create_toplevel(struct mc *mc, const char *title)
{
    struct yasl_surface_options opts = {
        .title = title,
        .width = 320,
        .height = 240,
    };
    yasl_surface *s = yasl_surface_create(&opts);
    assert(s);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_DATA_DEVICE |
                               MC_SEAT_HAS_PRIMARY_DEVICE, 0, NULL));
    mc_drain_events(NULL, 0, 0);
    return s;
}

static bool offer_is_destroyed(struct mc *mc, void *ud)
{
    uint32_t offer_id = *(const uint32_t *)ud;
    struct mc_offer_info oi = {0};
    return mc_get_offer(mc, offer_id, &oi) && oi.destroy_count >= 1 && oi.destroyed;
}

static void assert_no_events_for(const yasl_surface *dead, enum yasl_event_type forbidden,
                                 const yasl_surface *keeper)
{
    sync_wire(keeper);
    yasl_event ev;
    while (yasl_wait_event(&ev, 20) > 0) {
        assert(ev.surface != dead);
        if (forbidden != YASL_EVENT_NONE)
            assert(ev.type != forbidden);
    }
}

static void test_pending_paste(bool destroy, enum yasl_selection sel)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);

    yasl_surface *keeper = create_toplevel(mc, "paste-keeper");
    yasl_surface *target = create_toplevel(mc, "paste-target");

    uint32_t offer = 0;
    if (sel == YASL_PRIMARY) {
        offer = mc_send_primary_offer_new(mc, 0);
        assert(offer != 0);
        assert(mc_send_primary_offer_offer(mc, offer, "text/plain;charset=utf-8"));
        assert(mc_send_primary_selection(mc, 0, offer));
    } else {
        offer = mc_send_data_offer_new(mc, 0);
        assert(offer != 0);
        assert(mc_send_data_offer_offer(mc, offer, "text/plain;charset=utf-8"));
        assert(mc_send_data_device_selection(mc, 0, offer));
    }
    sync_wire(keeper);

    assert(yasl_clipboard_request(target, sel) == 0);
    assert(mc_wait_offer_receive(mc, offer, 0, NULL));
    int fd = mc_take_offer_receive_fd(mc, offer);
    assert(fd >= 0);

    yasl_event ev;
    assert(yasl_wait_event(&ev, 0) == 0);

    if (destroy)
        assert(yasl_surface_destroy(target) == 0);

    assert(mc_feed_fd(mc, fd, "payload", 7));

    if (!destroy) {
        assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
        assert(ev.surface == target && ev.action == YASL_TRANSFER_OK);
        assert(ev.length == 7 && ev.text && memcmp(ev.text, "payload", 7) == 0);
        assert(yasl_surface_destroy(target) == 0);
    } else {
        assert_no_events_for(target, YASL_EVENT_CLIPBOARD, keeper);
    }

    assert(yasl_surface_destroy(keeper) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Destroying a surface after a paste completes but before the event is polled
 * purges the queued CLIPBOARD event without delivering it. */
static void test_queued_paste_dropped_on_destroy(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);

    yasl_surface *keeper = create_toplevel(mc, "queued-keeper");
    yasl_surface *target = create_toplevel(mc, "queued-target");
    uint32_t keeper_sid = mc_surface_id(keeper);

    uint32_t offer = mc_send_data_offer_new(mc, 0);
    assert(offer != 0);
    assert(mc_send_data_offer_offer(mc, offer, "text/plain;charset=utf-8"));
    assert(mc_send_data_device_selection(mc, 0, offer));
    sync_wire(keeper);

    assert(yasl_clipboard_request(target, YASL_CLIPBOARD) == 0);
    assert(mc_wait_offer_receive(mc, offer, 0, NULL));
    int fd = mc_take_offer_receive_fd(mc, offer);
    assert(fd >= 0);

    /* Queue a pointer event ahead of the paste so one wait pumps both but consumes only the pointer event. */
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), keeper_sid, 4.0, 5.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_feed_fd(mc, fd, "queued", 6));

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
    assert(ev.surface == keeper);

    assert(yasl_surface_destroy(target) == 0);
    assert_no_events_for(target, YASL_EVENT_CLIPBOARD, keeper);

    assert(yasl_surface_destroy(keeper) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Destroying a surface while an external drop transfer is in flight cancels the
 * transfer, destroys the wl_data_offer on the wire, and suppresses DROP delivery. */
static void test_destroy_during_external_drop_transfer(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);

    yasl_surface *keeper = create_toplevel(mc, "drop-xfer-keeper");
    yasl_surface *target = create_toplevel(mc, "drop-xfer-target");
    uint32_t target_sid = mc_surface_id(target);

    uint32_t offer = mc_send_data_offer_new(mc, 0);
    assert(offer != 0);
    assert(mc_send_data_offer_offer(mc, offer, "text/uri-list"));
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), target_sid, 10.0, 20.0, offer));

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_DROP, 0));
    assert(ev.surface == target && ev.action == YASL_DROP_OVER);

    assert(mc_send_data_device_drop(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_DROP, 0));
    assert(ev.surface == target && ev.action == YASL_DROP_LEAVE);
    assert(mc_wait_offer_receive(mc, offer, 0, NULL));
    int fd = mc_take_offer_receive_fd(mc, offer);
    assert(fd >= 0);

    assert(yasl_surface_destroy(target) == 0);
    mc_display_flush(keeper);
    assert(mc_wait_until(mc, offer_is_destroyed, &offer, 0));

    struct mc_offer_info oi = {0};
    assert(mc_get_offer(mc, offer, &oi));
    assert(oi.destroy_count >= 1 && oi.finish_count == 0);

    assert(mc_feed_fd(mc, fd, "file:///tmp/canceled.txt\r\n", 26));
    assert_no_events_for(target, YASL_EVENT_DROP, keeper);

    assert(yasl_surface_destroy(keeper) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Destroying a surface during an active external drop hover neither crashes nor
 * delivers events to the destroyed surface, and cleans up wire offers on leave or drop. */
static void test_destroy_during_external_drop_hover(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);

    yasl_surface *keeper = create_toplevel(mc, "hover-keeper");
    uint32_t keeper_sid = mc_surface_id(keeper);

    /* Case 1: destroy during hover, followed by motion and leave. */
    yasl_surface *target1 = create_toplevel(mc, "hover-target-1");
    uint32_t sid1 = mc_surface_id(target1);
    uint32_t offer1 = mc_send_data_offer_new(mc, 0);
    assert(offer1 != 0);
    assert(mc_send_data_offer_offer(mc, offer1, "text/uri-list"));
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid1, 12.0, 18.0, offer1));

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_DROP, 0));
    assert(ev.surface == target1 && ev.action == YASL_DROP_OVER);

    assert(yasl_surface_destroy(target1) == 0);
    assert(mc_send_data_device_motion(mc, 0, 10, 20.0, 30.0));
    assert(mc_send_data_device_leave(mc, 0));
    assert_no_events_for(target1, YASL_EVENT_DROP, keeper);
    assert(mc_wait_until(mc, offer_is_destroyed, &offer1, 0));

    /* Case 2: destroy during hover, followed by drop with payload. */
    yasl_surface *target2 = create_toplevel(mc, "hover-target-2");
    uint32_t sid2 = mc_surface_id(target2);
    uint32_t offer2 = mc_send_data_offer_new(mc, 0);
    assert(offer2 != 0);
    assert(mc_send_data_offer_offer(mc, offer2, "text/uri-list"));
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid2, 14.0, 16.0, offer2));
    assert(mc_wait_event(&ev, YASL_EVENT_DROP, 0));
    assert(ev.surface == target2 && ev.action == YASL_DROP_OVER);

    assert(yasl_surface_destroy(target2) == 0);
    assert(mc_offer_feed(mc, offer2, "file:///tmp/late.txt\r\n", 22));
    assert(mc_send_data_device_drop(mc, 0));
    assert_no_events_for(target2, YASL_EVENT_DROP, keeper);
    assert(mc_wait_until(mc, offer_is_destroyed, &offer2, 0));

    /* Surviving surface still receives external drops cleanly. */
    uint32_t offer3 = mc_send_data_offer_new(mc, 0);
    assert(offer3 != 0);
    assert(mc_send_data_offer_offer(mc, offer3, "text/uri-list"));
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), keeper_sid, 5.0, 7.0, offer3));
    assert(mc_wait_event(&ev, YASL_EVENT_DROP, 0));
    assert(ev.surface == keeper && ev.action == YASL_DROP_OVER);
    assert(mc_send_data_device_leave(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_DROP, 0));
    assert(ev.surface == keeper && ev.action == YASL_DROP_LEAVE);

    assert(yasl_surface_destroy(keeper) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void press_and_start_drag(struct mc *mc, yasl_surface *origin, bool send_enter,
                                 uint32_t *source_out, uint32_t *td_out,
                                 char *mime_out, size_t mime_cap)
{
    uint32_t sid = mc_surface_id(origin);
    assert(sid != 0);
    if (send_enter)
        assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), sid, 10.0, 10.0));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100,
                                  BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    for (;;) {
        assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
        if (ev.surface == origin && ev.action == YASL_POINTER_DOWN)
            break;
    }

    uint64_t seq = mc_req_seq(mc);
    assert(yasl_drag_start(origin, NULL) == 0);
    assert(mc_wait_request(mc, MC_OBJ_DATA_DEVICE, MC_OP_DATA_DEVICE_START_DRAG, seq, 0, NULL));
    struct mc_seat_info seat = {0};
    assert(mc_get_seat(mc, 0, &seat) && seat.drag_source_id != 0);
    if (source_out)
        *source_out = seat.drag_source_id;
    if (td_out)
        *td_out = seat.toplevel_drag_id;
    if (mime_out) {
        struct mc_req_view req = {0};
        assert(mc_wait_obj_request(mc, seat.drag_source_id, MC_OP_DATA_SOURCE_OFFER,
                                   seq, 0, &req));
        size_t off = 0;
        const char *mime = wire_get_nullable_string(req.args, req.args_len, &off);
        assert(mime && mime[0] != '\0' && strlen(mime) < mime_cap);
        memcpy(mime_out, mime, strlen(mime) + 1);
    }
}

/* Destroying either the hover target or the origin surface during an internal drag
 * cleans up wire objects without delivering events to the destroyed surface. */
static void test_destroy_during_internal_drag(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);

    yasl_surface *keeper = create_toplevel(mc, "drag-keeper");
    yasl_surface *origin = create_toplevel(mc, "drag-origin");
    yasl_surface *target = create_toplevel(mc, "drag-target");
    uint32_t target_sid = mc_surface_id(target);

    /* Case 1: destroy drag hover target while internal drag hovers over it. */
    uint32_t src1 = 0;
    char drag_mime[128];
    press_and_start_drag(mc, origin, true, &src1, NULL, drag_mime, sizeof(drag_mime));

    uint32_t offer = mc_send_data_offer_new(mc, 0);
    assert(offer != 0);
    assert(mc_send_data_offer_offer(mc, offer, drag_mime));
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), target_sid, 8.0, 9.0, offer));

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_DRAG, 0));
    assert(ev.surface == target && ev.action == YASL_DROP_OVER);

    assert(yasl_surface_destroy(target) == 0);
    assert(mc_send_data_device_motion(mc, 0, 20, 12.0, 14.0));
    assert(mc_send_data_device_leave(mc, 0));
    assert_no_events_for(target, YASL_EVENT_DRAG, origin);
    assert(mc_wait_until(mc, offer_is_destroyed, &offer, 0));

    assert(yasl_drag_cancel() == 0);
    mc_display_flush(origin);
    assert(mc_wait_event(&ev, YASL_EVENT_DRAG, 0));
    assert(ev.surface == origin && ev.action == YASL_DROP_CANCEL);

    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 120,
                                  BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_pointer_leave(mc, 0, mc_next_serial(mc), mc_surface_id(origin)));
    sync_wire(origin);
    mc_drain_events(NULL, 0, 0);

    /* Case 2: destroy drag origin while drag is active, then compositor cancels drag. */
    uint32_t src2 = 0, td2 = 0;
    press_and_start_drag(mc, origin, true, &src2, &td2, NULL, 0);
    assert(yasl_surface_destroy(origin) == 0);

    uint64_t seq = mc_req_seq(mc);
    assert(mc_send_data_source_cancelled(mc, src2));
    assert_no_events_for(origin, YASL_EVENT_DRAG, keeper);
    assert(mc_wait_obj_request(mc, src2, MC_OP_DATA_SOURCE_DESTROY, seq, 0, NULL));
    if (td2 != 0)
        assert(mc_wait_obj_request(mc, td2, MC_OP_TOPLEVEL_DRAG_DESTROY, seq, 0, NULL));

    assert(yasl_surface_destroy(keeper) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_pending_paste(false, YASL_CLIPBOARD);
    test_pending_paste(true, YASL_CLIPBOARD);
    test_pending_paste(false, YASL_PRIMARY);
    test_pending_paste(true, YASL_PRIMARY);
    test_queued_paste_dropped_on_destroy();
    test_destroy_during_external_drop_transfer();
    test_destroy_during_external_drop_hover();
    test_destroy_during_internal_drag();
    return 0;
}
