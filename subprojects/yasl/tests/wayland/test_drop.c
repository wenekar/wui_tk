#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Larger than a single Linux pipe buffer and containing embedded NUL bytes. */
#define IMAGE_BYTES (300u * 1024u)

static uint8_t image_payload[IMAGE_BYTES];
static const char *const image_types[] = {
    "image/*",
    "text/uri-list",
    "text/plain;charset=utf-8",
};

static void fill_image(void)
{
    static const uint8_t signature[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    memcpy(image_payload, signature, sizeof(signature));
    for (size_t i = sizeof(signature); i < sizeof(image_payload); i++)
        image_payload[i] = (uint8_t)((i * 2654435761u) >> 13);
    assert(memchr(image_payload, 0, sizeof(image_payload)) != NULL);
}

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
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_DATA_DEVICE, 0, NULL));
    mc_drain_events(NULL, 0, 0);
    return s;
}

static uint32_t send_offer_mimes(struct mc *mc, const char *const *mimes, size_t count)
{
    uint32_t offer = mc_send_data_offer_new(mc, 0);
    assert(offer != 0);
    for (size_t i = 0; i < count; i++)
        assert(mc_send_data_offer_offer(mc, offer, mimes[i]));
    return offer;
}

static bool has_no_drop_or_drag_events(void)
{
    yasl_event ev;
    while (yasl_wait_event(&ev, 0) > 0) {
        if (ev.type == YASL_EVENT_DROP || ev.type == YASL_EVENT_DRAG)
            return false;
    }
    return true;
}

static void expect_drop_hover(const yasl_surface *surface, enum yasl_drop_action action,
                              const char *mime, double x, double y)
{
    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_DROP, 0));
    assert(ev.surface == surface);
    assert(ev.action == (unsigned)action);
    assert(ev.x == x && ev.y == y);
    assert(strcmp(ev.drop.mime, mime ? mime : "") == 0);
}

static void press_pointer(struct mc *mc, const yasl_surface *surface, bool send_enter)
{
    uint32_t sid = mc_surface_id(surface);
    assert(sid != 0);
    if (send_enter)
        assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), sid, 10.0, 10.0));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100,
                                  BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    for (;;) {
        assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
        if (ev.surface == surface && ev.action == YASL_POINTER_DOWN)
            break;
    }
}

static void release_pointer(struct mc *mc, const yasl_surface *surface)
{
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 110,
                                  BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED));
    assert(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    for (;;) {
        assert(mc_wait_event(&ev, YASL_EVENT_POINTER, 0));
        if (ev.surface == surface && ev.action == YASL_POINTER_UP)
            break;
    }
}

static void read_source_first_mime(struct mc *mc, uint32_t source_id, uint64_t after_seq,
                                   char *out, size_t cap)
{
    struct mc_req_view req = {0};
    assert(mc_wait_obj_request(mc, source_id, MC_OP_DATA_SOURCE_OFFER, after_seq, 0, &req));
    size_t off = 0;
    const char *mime = wire_get_nullable_string(req.args, req.args_len, &off);
    assert(mime && mime[0] != '\0' && strlen(mime) < cap);
    memcpy(out, mime, strlen(mime) + 1);
}

/* A drag that offers no accepted type is refused with no hover and no data request. */
static void test_unlisted_drag_is_refused(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);
    yasl_surface *surface = create_toplevel(mc, "drop-refused");
    uint32_t sid = mc_surface_id(surface);

    const char *const mimes[] = {"text/plain;charset=utf-8"};
    uint32_t offer = send_offer_mimes(mc, mimes, 1);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 3.0, 4.0, offer));
    sync_wire(surface);
    assert(has_no_drop_or_drag_events());

    assert(mc_send_data_device_drop(mc, 0));
    sync_wire(surface);
    struct mc_offer_info oi = {0};
    assert(mc_get_offer(mc, offer, &oi));
    assert(oi.accept_called && !oi.accepted && oi.accept_mime[0] == '\0');
    assert(!oi.receive_called);
    assert(has_no_drop_or_drag_events());

    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Wildcard MIME matching preserves surface priority order and binary NUL payloads. */
static void test_image_drop_keeps_bytes(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);
    yasl_surface *surface = create_toplevel(mc, "drop-image");
    uint32_t sid = mc_surface_id(surface);
    assert(yasl_surface_set_drop_types(surface, image_types, 3) == 0);

    const char *const mimes[] = {"text/uri-list", "image/png"};
    uint32_t offer = send_offer_mimes(mc, mimes, 2);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 3.0, 4.0, offer));
    expect_drop_hover(surface, YASL_DROP_OVER, "image/png", 3.0, 4.0);

    assert(mc_offer_feed(mc, offer, image_payload, sizeof(image_payload)));
    assert(mc_send_data_device_drop(mc, 0));
    expect_drop_hover(surface, YASL_DROP_LEAVE, NULL, 3.0, 4.0);

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_DROP, 5000));
    assert(ev.surface == surface && ev.action == YASL_DROP_RELEASE);
    assert(ev.x == 3.0 && ev.y == 4.0);
    assert(strcmp(ev.drop.mime, "image/png") == 0);
    assert(ev.length == sizeof(image_payload));
    assert(ev.text && memcmp(ev.text, image_payload, sizeof(image_payload)) == 0);
    assert(has_no_drop_or_drag_events());

    sync_wire(surface);
    struct mc_offer_info oi = {0};
    assert(mc_get_offer(mc, offer, &oi));
    assert(oi.accepted && strcmp(oi.accept_mime, "image/png") == 0);
    assert(oi.receive_called && strcmp(oi.receive_mime, "image/png") == 0);
    assert(oi.finish_count >= 1 && oi.destroyed);

    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Custom exact text MIME tracks hover motion and delivers UTF-8 text on drop. */
static void test_text_drop_delivers_text(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);
    yasl_surface *surface = create_toplevel(mc, "drop-text");
    uint32_t sid = mc_surface_id(surface);
    assert(yasl_surface_set_drop_types(surface, image_types, 3) == 0);

    const char *const mimes[] = {"text/plain;charset=utf-8"};
    uint32_t offer = send_offer_mimes(mc, mimes, 1);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 3.0, 4.0, offer));
    expect_drop_hover(surface, YASL_DROP_OVER, "text/plain;charset=utf-8", 3.0, 4.0);

    assert(mc_send_data_device_motion(mc, 0, 10, 7.0, 9.0));
    expect_drop_hover(surface, YASL_DROP_OVER, "text/plain;charset=utf-8", 7.0, 9.0);

    static const char text[] = "caf\xc3\xa9\n";
    assert(mc_offer_feed(mc, offer, text, sizeof(text) - 1));
    assert(mc_send_data_device_drop(mc, 0));
    expect_drop_hover(surface, YASL_DROP_LEAVE, NULL, 7.0, 9.0);

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_DROP, 0));
    assert(ev.surface == surface && ev.action == YASL_DROP_RELEASE);
    assert(ev.x == 7.0 && ev.y == 9.0);
    assert(strcmp(ev.drop.mime, "text/plain;charset=utf-8") == 0);
    assert(ev.length == sizeof(text) - 1);
    assert(ev.text && memcmp(ev.text, text, ev.length) == 0);
    assert(has_no_drop_or_drag_events());

    sync_wire(surface);
    struct mc_offer_info oi = {0};
    assert(mc_get_offer(mc, offer, &oi));
    assert(oi.accepted && strcmp(oi.accept_mime, "text/plain;charset=utf-8") == 0);
    assert(oi.receive_called && strcmp(oi.receive_mime, "text/plain;charset=utf-8") == 0);

    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Default text/uri-list delivery, yasl_drop_next_path parsing, and count-0 reset. */
static void test_uri_list_default_and_reset(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);
    yasl_surface *surface = create_toplevel(mc, "drop-uri-list");
    uint32_t sid = mc_surface_id(surface);

    const char *const uri_mimes[] = {"text/uri-list"};
    uint32_t offer = send_offer_mimes(mc, uri_mimes, 1);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 3.0, 4.0, offer));
    expect_drop_hover(surface, YASL_DROP_OVER, "text/uri-list", 3.0, 4.0);

    static const char list[] =
        "# comment\r\n"
        "file:///tmp/a.txt\r\n"
        "file:///dir/my%20file.txt\r\n"
        "http://example.com/skip\r\n";
    assert(mc_offer_feed(mc, offer, list, sizeof(list) - 1));
    assert(mc_send_data_device_drop(mc, 0));
    expect_drop_hover(surface, YASL_DROP_LEAVE, NULL, 3.0, 4.0);

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_DROP, 0));
    assert(ev.surface == surface && ev.action == YASL_DROP_RELEASE);
    assert(ev.x == 3.0 && ev.y == 4.0);
    assert(strcmp(ev.drop.mime, "text/uri-list") == 0);
    assert(ev.length == sizeof(list) - 1);
    assert(ev.text && memcmp(ev.text, list, ev.length) == 0);

    const char *cursor = ev.text;
    const char *saved = cursor;
    char small[4];
    size_t needed = yasl_drop_next_path(&cursor, small, sizeof(small));
    assert(needed == strlen("/tmp/a.txt"));
    assert(cursor == saved);

    char path[64];
    assert(yasl_drop_next_path(&cursor, path, sizeof(path)) == strlen("/tmp/a.txt"));
    assert(strcmp(path, "/tmp/a.txt") == 0);
    assert(yasl_drop_next_path(&cursor, path, sizeof(path)) == strlen("/dir/my file.txt"));
    assert(strcmp(path, "/dir/my file.txt") == 0);
    assert(yasl_drop_next_path(&cursor, path, sizeof(path)) == 0);

    /* Restricting to text/plain refuses text/uri-list; count 0 restores text/uri-list. */
    const char *const only_text[] = {"text/plain;charset=utf-8"};
    assert(yasl_surface_set_drop_types(surface, only_text, 1) == 0);
    uint32_t offer2 = send_offer_mimes(mc, uri_mimes, 1);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 3.0, 4.0, offer2));
    sync_wire(surface);
    struct mc_offer_info oi = {0};
    assert(mc_get_offer(mc, offer2, &oi) && oi.accept_called && !oi.accepted);
    assert(has_no_drop_or_drag_events());
    assert(mc_send_data_device_leave(mc, 0));
    sync_wire(surface);

    assert(yasl_surface_set_drop_types(surface, NULL, 0) == 0);
    uint32_t offer3 = send_offer_mimes(mc, only_text, 1);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 3.0, 4.0, offer3));
    sync_wire(surface);
    assert(mc_get_offer(mc, offer3, &oi) && oi.accept_called && !oi.accepted);
    assert(mc_send_data_device_leave(mc, 0));
    sync_wire(surface);

    uint32_t offer4 = send_offer_mimes(mc, uri_mimes, 1);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 3.0, 4.0, offer4));
    expect_drop_hover(surface, YASL_DROP_OVER, "text/uri-list", 3.0, 4.0);
    assert(mc_send_data_device_leave(mc, 0));
    expect_drop_hover(surface, YASL_DROP_LEAVE, NULL, 3.0, 4.0);

    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Popups refuse external drops and do not emit hover or forward drops to the parent. */
static void test_popup_refuses_the_drag(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);
    yasl_surface *parent = create_toplevel(mc, "drop-parent");
    uint32_t parent_sid = mc_surface_id(parent);
    assert(yasl_surface_set_drop_types(parent, image_types, 3) == 0);

    press_pointer(mc, parent, true);
    struct yasl_popup_options popts = {
        .width = 120,
        .height = 80,
        .x = 10.0,
        .y = 10.0,
        .anchor_width = 20.0,
        .anchor_height = 20.0,
    };
    yasl_surface *popup = yasl_popup_create(parent, &popts);
    assert(popup);
    sync_wire(parent);
    assert(mc_wait_popup(mc, 0, 0, NULL));
    uint32_t popup_sid = mc_surface_id(popup);
    assert(popup_sid != 0);
    mc_drain_events(NULL, 0, 0);

    const char *const mimes[] = {"text/uri-list"};
    uint32_t offer1 = send_offer_mimes(mc, mimes, 1);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), parent_sid, 3.0, 4.0, offer1));
    expect_drop_hover(parent, YASL_DROP_OVER, "text/uri-list", 3.0, 4.0);
    assert(mc_send_data_device_leave(mc, 0));
    expect_drop_hover(parent, YASL_DROP_LEAVE, NULL, 3.0, 4.0);

    uint32_t offer2 = send_offer_mimes(mc, mimes, 1);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), popup_sid, 5.0, 6.0, offer2));
    sync_wire(parent);
    assert(has_no_drop_or_drag_events());

    assert(mc_send_data_device_drop(mc, 0));
    sync_wire(parent);
    struct mc_offer_info oi = {0};
    assert(mc_get_offer(mc, offer2, &oi));
    assert(oi.accept_called && !oi.accepted && oi.accept_mime[0] == '\0');
    assert(!oi.receive_called);
    assert(has_no_drop_or_drag_events());

    assert(yasl_surface_destroy(popup) == 0);
    assert(yasl_surface_destroy(parent) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Internal drags with and without drag images, toplevel carry, hover, release, and cancel. */
static void test_internal_drag_lifecycle(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);
    assert(yasl_has_feature(YASL_FEATURE_DRAG));
    assert(yasl_has_feature(YASL_FEATURE_DRAG_CARRY));

    yasl_surface *origin = create_toplevel(mc, "drag-origin");
    yasl_surface *target = create_toplevel(mc, "drag-target");
    uint32_t origin_sid = mc_surface_id(origin);
    uint32_t target_sid = mc_surface_id(target);
    assert(origin_sid != 0 && target_sid != 0);

    assert(yasl_drag_start(origin, NULL) == -ESTALE);

    /* Drag without icon image, carry target toplevel, hover/leave/release on target. */
    press_pointer(mc, origin, true);
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_drag_start(origin, NULL) == 0);
    assert(mc_wait_request(mc, MC_OBJ_DATA_DEVICE, MC_OP_DATA_DEVICE_START_DRAG, seq, 0, NULL));

    struct mc_seat_info seat = {0};
    assert(mc_get_seat(mc, 0, &seat));
    assert(seat.drag_source_id != 0);
    assert(seat.drag_origin_surface_id == origin_sid);
    assert(seat.drag_icon_surface_id == 0);
    assert(seat.toplevel_drag_id != 0);

    char drag_mime[128];
    read_source_first_mime(mc, seat.drag_source_id, seq, drag_mime, sizeof(drag_mime));

    uint64_t carry_seq = mc_req_seq(mc);
    assert(yasl_drag_carry(target, 10.0, 20.0) == 0);
    mc_display_flush(origin);
    assert(mc_wait_obj_request(mc, seat.toplevel_drag_id, MC_OP_TOPLEVEL_DRAG_ATTACH,
                               carry_seq, 0, NULL));
    assert(mc_get_seat(mc, 0, &seat) && seat.toplevel_drag_attach_count >= 1);

    const char *const drag_mimes[] = {drag_mime};
    uint32_t offer1 = send_offer_mimes(mc, drag_mimes, 1);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), target_sid, 15.0, 25.0, offer1));

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_DRAG, 0));
    assert(ev.surface == target && ev.action == YASL_DROP_OVER);
    assert(ev.x == 15.0 && ev.y == 25.0);

    assert(mc_send_data_device_motion(mc, 0, 20, 30.0, 40.0));
    assert(mc_wait_event(&ev, YASL_EVENT_DRAG, 0));
    assert(ev.surface == target && ev.action == YASL_DROP_OVER);
    assert(ev.x == 30.0 && ev.y == 40.0);

    assert(mc_send_data_device_leave(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_DRAG, 0));
    assert(ev.surface == target && ev.action == YASL_DROP_LEAVE);
    assert(ev.x == 30.0 && ev.y == 40.0);

    uint32_t offer2 = send_offer_mimes(mc, drag_mimes, 1);
    assert(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), target_sid, 50.0, 60.0, offer2));
    assert(mc_wait_event(&ev, YASL_EVENT_DRAG, 0));
    assert(ev.surface == target && ev.action == YASL_DROP_OVER);
    assert(ev.x == 50.0 && ev.y == 60.0);

    assert(mc_send_data_device_drop(mc, 0));
    assert(mc_wait_event(&ev, YASL_EVENT_DRAG, 0));
    assert(ev.surface == target && ev.action == YASL_DROP_RELEASE);
    assert(ev.x == 50.0 && ev.y == 60.0);
    sync_wire(origin);
    struct mc_offer_info oi = {0};
    assert(mc_get_offer(mc, offer2, &oi) && oi.finish_count >= 1 && oi.destroyed);

    assert(mc_send_data_source_dnd_drop_performed(mc, seat.drag_source_id));
    assert(mc_send_data_source_dnd_finished(mc, seat.drag_source_id));
    sync_wire(origin);
    assert(has_no_drop_or_drag_events());
    release_pointer(mc, origin);

    /* Drag with icon image, busy check on concurrent start, and client-side cancel. */
    press_pointer(mc, origin, false);
    uint32_t pixels[4 * 4];
    for (size_t i = 0; i < 16; i++)
        pixels[i] = 0xff224466u;
    struct yasl_drag_image img = {
        .pixels = pixels,
        .pixel_width = 4,
        .pixel_height = 4,
        .hotspot_x = 1,
        .hotspot_y = 2,
    };
    seq = mc_req_seq(mc);
    assert(yasl_drag_start(origin, &img) == 0);
    assert(mc_wait_request(mc, MC_OBJ_DATA_DEVICE, MC_OP_DATA_DEVICE_START_DRAG, seq, 0, NULL));
    assert(mc_get_seat(mc, 0, &seat));
    assert(seat.drag_source_id != 0 && seat.drag_icon_surface_id != 0);
    assert(seat.toplevel_drag_id != 0);
    assert(yasl_drag_start(origin, NULL) == -EBUSY);

    uint64_t cancel_seq = mc_req_seq(mc);
    uint32_t src2 = seat.drag_source_id;
    uint32_t td2 = seat.toplevel_drag_id;
    assert(yasl_drag_cancel() == 0);
    mc_display_flush(origin);
    assert(mc_wait_event(&ev, YASL_EVENT_DRAG, 0));
    assert(ev.surface == origin && ev.action == YASL_DROP_CANCEL);
    assert(ev.x == 0.0 && ev.y == 0.0);
    assert(mc_wait_obj_request(mc, src2, MC_OP_DATA_SOURCE_DESTROY, cancel_seq, 0, NULL));
    assert(mc_wait_obj_request(mc, td2, MC_OP_TOPLEVEL_DRAG_DESTROY, cancel_seq, 0, NULL));
    release_pointer(mc, origin);

    /* Compositor-cancelled drag with no target emits CANCEL on the origin. */
    press_pointer(mc, origin, false);
    seq = mc_req_seq(mc);
    assert(yasl_drag_start(origin, NULL) == 0);
    assert(mc_wait_request(mc, MC_OBJ_DATA_DEVICE, MC_OP_DATA_DEVICE_START_DRAG, seq, 0, NULL));
    assert(mc_get_seat(mc, 0, &seat) && seat.drag_source_id != 0);
    assert(mc_send_data_source_cancelled(mc, seat.drag_source_id));
    assert(mc_wait_event(&ev, YASL_EVENT_DRAG, 0));
    assert(ev.surface == origin && ev.action == YASL_DROP_CANCEL);
    assert(ev.x == 0.0 && ev.y == 0.0);
    release_pointer(mc, origin);

    assert(yasl_surface_destroy(target) == 0);
    assert(yasl_surface_destroy(origin) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    fill_image();
    test_unlisted_drag_is_refused();
    test_image_drop_keeps_bytes();
    test_text_drop_delivers_text();
    test_uri_list_default_and_reset();
    test_popup_refuses_the_drag();
    test_internal_drag_lifecycle();
    return 0;
}
