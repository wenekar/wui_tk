/* Regression tests for clipboard and drag-and-drop bugs in the Wayland
 * backend. Each sub-case verifies its preconditions before asserting the
 * expected behavior so failures isolate the bug under test. */
#include "platform/wayland/internal.h"
#include "wire.h"
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

/* Core Wayland protocol and xdg_toplevel_drag_v1 wire opcodes. */
#define DISPLAY_GET_REGISTRY 1
#define REGISTRY_GLOBAL 0
#define SEAT_CAPABILITIES 0
#define POINTER_ENTER 0
#define POINTER_BUTTON 3
#define POINTER_FRAME 5
#define DEVICE_DATA_OFFER 0
#define DEVICE_ENTER 1
#define DEVICE_LEAVE 2
#define DEVICE_SELECTION 5
#define OFFER_OFFER 0
#define OFFER_ACCEPT 0
#define OFFER_DESTROY 2
#define SOURCE_CANCELLED 2
#define SOURCE_DESTROY 1
#define TOPLEVEL_DRAG_DESTROY 0

#define OFFER_ID 0xff000000u

#define PRECONDITION(cond, fmt, ...)                                           \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "PRECONDITION FAILED (%s:%d): " fmt "\n",          \
                    __func__, __LINE__, ##__VA_ARGS__);                        \
            _exit(2);                                                          \
        }                                                                      \
    } while (0)

#define EXPECT(cond, fmt, ...)                                                 \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "FAIL (%s:%d): " fmt "\n",                         \
                    __func__, __LINE__, ##__VA_ARGS__);                        \
            _exit(1);                                                          \
        }                                                                      \
    } while (0)

struct simple_harness {
    int server;
    struct wl_display *display;
    struct yasl_loop *loop;
    struct wayland_display d;
    struct seat seat;
    struct wayland_surface w;
    uint32_t device;
    uint32_t surface;
    struct wire_inbox in;
};

static void simple_setup(struct simple_harness *t)
{
    *t = (struct simple_harness){0};
    int sockets[2];
    PRECONDITION(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0,
                 "socketpair failed");
    t->server = sockets[1];
    t->display = wl_display_connect_to_fd(sockets[0]);
    PRECONDITION(t->display != NULL, "wl_display_connect_to_fd failed");
    struct wl_data_device_manager *manager = (struct wl_data_device_manager *)
        wl_proxy_create((struct wl_proxy *)t->display, &wl_data_device_manager_interface);
    struct wl_seat *seat = (struct wl_seat *)
        wl_proxy_create((struct wl_proxy *)t->display, &wl_seat_interface);
    struct wl_surface *surface = (struct wl_surface *)
        wl_proxy_create((struct wl_proxy *)t->display, &wl_surface_interface);
    t->loop = yasl_loop_create();
    PRECONDITION(manager && seat && surface && t->loop, "object setup failed");
    t->d = (struct wayland_display){
        .base.ops = &yasl_private_wayland_backend,
        .wl = t->display,
        .data_manager = manager,
        .loop = t->loop,
    };
    t->seat = (struct seat){.conn = &t->d, .proxy = seat};
    t->w = (struct wayland_surface){
        .base.display = &t->d.base,
        .conn = &t->d,
        .scale_factor = 1,
        .surface = surface,
    };
    wl_surface_set_user_data(surface, &t->w);
    seat_clipboard_ensure(&t->seat);
    PRECONDITION(t->seat.clipboard != NULL, "seat_clipboard_ensure failed");
    PRECONDITION(yasl_private_events_open(&t->d.base), "events_open failed");
    PRECONDITION(yasl_private_events_register(&t->w.base), "events_register failed");
    t->device = wl_proxy_get_id((struct wl_proxy *)clipboard_data_device(t->seat.clipboard));
    t->surface = wl_proxy_get_id((struct wl_proxy *)surface);
}

static void simple_teardown(struct simple_harness *t)
{
    yasl_private_surface_set_drop_types(&t->w.base, NULL, 0);
    yasl_private_events_unregister(&t->w.base);
    yasl_private_events_close(&t->d.base);
    clipboard_destroy(t->seat.clipboard);
    wl_proxy_destroy((struct wl_proxy *)t->w.surface);
    wl_proxy_destroy((struct wl_proxy *)t->seat.proxy);
    wl_proxy_destroy((struct wl_proxy *)t->d.data_manager);
    wl_display_disconnect(t->display);
    close(t->server);
    input_queue_clear(&t->w.input);
    yasl_loop_destroy(t->loop);
}

static void send_offer(int server, uint32_t device, uint32_t offer_id,
                       const char *const *mimes, size_t count)
{
    uint8_t args[128];
    wire_put_u32(args, offer_id);
    wire_event(server, device, DEVICE_DATA_OFFER, args, 4, -1);
    for (size_t i = 0; i < count; i++) {
        size_t n = wire_put_string(args, mimes[i]);
        wire_event(server, offer_id, OFFER_OFFER, args, n, -1);
    }
}

static void send_enter(int server, uint32_t device, uint32_t serial,
                       uint32_t surface_id, uint32_t offer_id)
{
    uint8_t args[20];
    wire_put_u32(args, serial);
    wire_put_u32(args + 4, surface_id);
    wire_put_u32(args + 8, (uint32_t)wl_fixed_from_int(5));
    wire_put_u32(args + 12, (uint32_t)wl_fixed_from_int(6));
    wire_put_u32(args + 16, offer_id);
    wire_event(server, device, DEVICE_ENTER, args, sizeof(args), -1);
}

static void send_selection(int server, uint32_t device, uint32_t offer_id)
{
    uint8_t args[4];
    wire_put_u32(args, offer_id);
    wire_event(server, device, DEVICE_SELECTION, args, sizeof(args), -1);
}

static void pump_and_read(struct wl_display *display, int server, struct wire_inbox *in)
{
    wire_pump(display);
    wire_flush(display);
    wire_read(server, in);
}

static bool accepted_by(const struct wire_inbox *in, size_t start_pos,
                        uint32_t offer_id, const char **mime)
{
    struct wire_message m;
    size_t pos = start_pos;
    bool found = false;
    while (wire_next(in, &pos, &m)) {
        if (m.object != offer_id || m.opcode != OFFER_ACCEPT)
            continue;
        size_t offset = 4;
        found = true;
        *mime = wire_u32(m.args + 4) ? wire_get_string(m.args, &offset) : NULL;
    }
    return found;
}

static bool has_request(const struct wire_inbox *in, size_t start_pos,
                        uint32_t object, uint16_t opcode)
{
    struct wire_message m;
    size_t pos = start_pos;
    while (wire_next(in, &pos, &m)) {
        if (m.object == object && m.opcode == opcode)
            return true;
    }
    return false;
}

/* Registry-backed harness so libwayland objects carry real protocol versions. */
struct registry_harness {
    int server;
    struct yasl_loop *loop;
    struct wayland_display d;
    struct wayland_surface w;
    uint32_t surface_id;
    uint32_t pointer_id;
    struct wire_inbox in;
};

static void send_global(int server, uint32_t registry_id, uint32_t name,
                        const char *iface, uint32_t version)
{
    uint8_t args[128];
    wire_put_u32(args, name);
    size_t n = 4 + wire_put_string(args + 4, iface);
    wire_put_u32(args + n, version);
    wire_event(server, registry_id, REGISTRY_GLOBAL, args, n + 4, -1);
}

static void send_pointer_click(int server, uint32_t pointer_id, uint32_t serial,
                               uint32_t surface_id, bool send_enter_ev)
{
    if (send_enter_ev) {
        uint8_t enter_args[16];
        wire_put_u32(enter_args, serial - 1);
        wire_put_u32(enter_args + 4, surface_id);
        wire_put_u32(enter_args + 8, (uint32_t)wl_fixed_from_int(10));
        wire_put_u32(enter_args + 12, (uint32_t)wl_fixed_from_int(10));
        wire_event(server, pointer_id, POINTER_ENTER, enter_args, sizeof(enter_args), -1);
    }
    uint8_t btn_args[16];
    wire_put_u32(btn_args, serial);
    wire_put_u32(btn_args + 4, 100);
    wire_put_u32(btn_args + 8, BTN_LEFT);
    wire_put_u32(btn_args + 12, WL_POINTER_BUTTON_STATE_PRESSED);
    wire_event(server, pointer_id, POINTER_BUTTON, btn_args, sizeof(btn_args), -1);
    wire_event(server, pointer_id, POINTER_FRAME, NULL, 0, -1);
}

static void registry_setup(struct registry_harness *t)
{
    *t = (struct registry_harness){0};
    int sockets[2];
    PRECONDITION(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0,
                 "socketpair failed");
    t->server = sockets[1];
    t->loop = yasl_loop_create();
    PRECONDITION(t->loop != NULL, "yasl_loop_create failed");
    t->d.base.ops = &yasl_private_wayland_backend;
    t->d.loop = t->loop;
    t->d.wl = wl_display_connect_to_fd(sockets[0]);
    PRECONDITION(t->d.wl != NULL, "wl_display_connect_to_fd failed");
    t->d.registry = wl_display_get_registry(t->d.wl);
    PRECONDITION(t->d.registry != NULL, "wl_display_get_registry failed");
    wl_registry_add_listener(t->d.registry, &registry_listener, &t->d);
    wire_flush(t->d.wl);
    wire_read(t->server, &t->in);

    uint32_t registry_id = wl_proxy_get_id((struct wl_proxy *)t->d.registry);
    PRECONDITION(has_request(&t->in, 0, 1, DISPLAY_GET_REGISTRY),
                 "wl_display.get_registry missing");

    send_global(t->server, registry_id, 1, wl_compositor_interface.name, 4);
    send_global(t->server, registry_id, 2, wl_data_device_manager_interface.name, 3);
    send_global(t->server, registry_id, 3, wl_seat_interface.name, 5);
    send_global(t->server, registry_id, 4, xdg_toplevel_drag_manager_v1_interface.name, 1);
    wire_pump(t->d.wl);
    wire_flush(t->d.wl);
    wire_read(t->server, &t->in);

    PRECONDITION(t->d.compositor && t->d.data_manager && t->d.seats,
                 "registry failed to bind globals");
    PRECONDITION(t->d.toplevel_drag_mgr != NULL,
                 "registry failed to bind xdg_toplevel_drag_manager_v1");

    uint32_t seat_id = wl_proxy_get_id((struct wl_proxy *)t->d.seats->proxy);
    uint8_t cap_args[4];
    wire_put_u32(cap_args, WL_SEAT_CAPABILITY_POINTER);
    wire_event(t->server, seat_id, SEAT_CAPABILITIES, cap_args, sizeof(cap_args), -1);
    wire_pump(t->d.wl);
    wire_flush(t->d.wl);
    wire_read(t->server, &t->in);

    PRECONDITION(t->d.seats->pointer && t->d.seats->clipboard,
                 "seat capabilities did not create pointer and clipboard");
    t->pointer_id = wl_proxy_get_id((struct wl_proxy *)t->d.seats->pointer);
    PRECONDITION(wl_data_device_get_version(clipboard_data_device(t->d.seats->clipboard)) >= 3,
                 "data_device version < 3");

    struct wl_surface *surface = wl_compositor_create_surface(t->d.compositor);
    PRECONDITION(surface != NULL, "wl_compositor_create_surface failed");
    t->w = (struct wayland_surface){
        .base.display = &t->d.base,
        .conn = &t->d,
        .scale_factor = 1,
        .surface = surface,
    };
    wl_surface_set_user_data(surface, &t->w);
    t->surface_id = wl_proxy_get_id((struct wl_proxy *)surface);
    PRECONDITION(yasl_private_events_open(&t->d.base), "events_open failed");
    PRECONDITION(yasl_private_events_register(&t->w.base), "events_register failed");
}

static void registry_teardown(struct registry_harness *t)
{
    yasl_private_events_unregister(&t->w.base);
    yasl_private_events_close(&t->d.base);
    while (t->d.seats)
        seat_destroy(t->d.seats);
    if (t->w.surface)
        wl_surface_destroy(t->w.surface);
    input_queue_clear(&t->w.input);
    if (t->d.toplevel_drag_mgr)
        xdg_toplevel_drag_manager_v1_destroy(t->d.toplevel_drag_mgr);
    if (t->d.data_manager)
        wl_data_device_manager_destroy(t->d.data_manager);
    if (t->d.compositor)
        wl_compositor_destroy(t->d.compositor);
    if (t->d.registry)
        wl_registry_destroy(t->d.registry);
    wl_display_disconnect(t->d.wl);
    close(t->server);
    yasl_loop_destroy(t->loop);
}

/* Finding 1: OFFER_MIME_MAX = 32 drops the 33rd MIME type ("text/uri-list"). */
static void case_offer_mime_limit(void)
{
    struct simple_harness t;
    simple_setup(&t);

    char dummy[32][32];
    const char *mimes_32[32];
    for (size_t i = 0; i < 31; i++) {
        snprintf(dummy[i], sizeof(dummy[i]), "application/x-dummy-%zu", i);
        mimes_32[i] = dummy[i];
    }
    mimes_32[31] = "text/uri-list";

    /* Precondition: 31 dummy types + text/uri-list (32 total) is accepted. */
    send_offer(t.server, t.device, OFFER_ID, mimes_32, 32);
    send_enter(t.server, t.device, 1, t.surface, OFFER_ID);
    pump_and_read(t.display, t.server, &t.in);
    const char *mime = NULL;
    PRECONDITION(accepted_by(&t.in, 0, OFFER_ID, &mime) && mime &&
                 strcmp(mime, "text/uri-list") == 0,
                 "32nd MIME type was not accepted");
    struct yasl_private_event ev;
    PRECONDITION(yasl_private_display_poll_event(&t.d.base, &ev) &&
                 ev.type == YASL_PRIVATE_EVENT_DROP_HOVER &&
                 ev.drop.action == YASL_PRIVATE_DROP_OVER &&
                 strcmp(ev.drop.mime, "text/uri-list") == 0,
                 "32nd MIME type did not emit DROP_HOVER");

    wire_event(t.server, t.device, DEVICE_LEAVE, NULL, 0, -1);
    wire_pump(t.display);
    PRECONDITION(yasl_private_display_poll_event(&t.d.base, &ev) &&
                 ev.type == YASL_PRIVATE_EVENT_DROP_HOVER &&
                 ev.drop.action == YASL_PRIVATE_DROP_LEAVE,
                 "leave did not emit DROP_LEAVE");

    /* Bug check: 32 dummy types + text/uri-list as the 33rd MIME type. */
    const char *mimes_33[33];
    for (size_t i = 0; i < 32; i++) {
        snprintf(dummy[i], sizeof(dummy[i]), "application/x-dummy-%zu", i);
        mimes_33[i] = dummy[i];
    }
    mimes_33[32] = "text/uri-list";

    size_t pos = t.in.len;
    uint32_t offer2 = OFFER_ID + 1;
    send_offer(t.server, t.device, offer2, mimes_33, 33);
    send_enter(t.server, t.device, 2, t.surface, offer2);
    pump_and_read(t.display, t.server, &t.in);

    mime = "unset";
    bool saw_accept = accepted_by(&t.in, pos, offer2, &mime);
    EXPECT(saw_accept && mime != NULL && strcmp(mime, "text/uri-list") == 0,
           "33rd MIME type 'text/uri-list' dropped (accepted mime=%s)",
           mime ? mime : "NULL");
    EXPECT(yasl_private_display_poll_event(&t.d.base, &ev) &&
           ev.type == YASL_PRIVATE_EVENT_DROP_HOVER &&
           strcmp(ev.drop.mime, "text/uri-list") == 0,
           "missing DROP_HOVER for 33rd MIME type");

    simple_teardown(&t);
}

struct drag_state {
    int ended;
    enum yasl_private_drag_end how;
};

static void on_drag_end(void *ud, enum yasl_private_drag_end how)
{
    struct drag_state *st = ud;
    st->ended++;
    st->how = how;
}

/* Finding 3: wayland_display_drag_cancel uses wl_proxy_destroy instead of
 * xdg_toplevel_drag_v1_destroy, sending no destroy request on the wire. */
static void case_drag_cancel_wire_destroy(void)
{
    struct registry_harness t;
    registry_setup(&t);

    send_pointer_click(t.server, t.pointer_id, 50, t.surface_id, true);
    wire_pump(t.d.wl);
    PRECONDITION(seat_held_press_serial(t.d.seats) == 50, "held press serial missing");

    struct drag_state st = {0};
    struct yasl_private_drag_listener listener = {.end = on_drag_end};

    /* Precondition: compositor-side cancel calls ended=true and sends xdg_toplevel_drag_v1.destroy. */
    PRECONDITION(wayland_display_drag_start(&t.d, &t.w, NULL, &listener, &st),
                 "first drag_start failed (errno=%d)", errno);
    PRECONDITION(t.d.drag.source && t.d.drag.toplevel, "drag objects missing");
    uint32_t source1 = wl_proxy_get_id((struct wl_proxy *)t.d.drag.source);
    uint32_t toplevel_drag1 = wl_proxy_get_id((struct wl_proxy *)t.d.drag.toplevel);

    size_t pos = t.in.len;
    wire_event(t.server, source1, SOURCE_CANCELLED, NULL, 0, -1);
    wire_pump(t.d.wl);
    wire_flush(t.d.wl);
    wire_read(t.server, &t.in);
    PRECONDITION(st.ended == 1 && st.how == YASL_PRIVATE_DRAG_CANCELLED,
                 "drag end callback not invoked on source.cancelled");
    PRECONDITION(has_request(&t.in, pos, toplevel_drag1, TOPLEVEL_DRAG_DESTROY),
                 "xdg_toplevel_drag_v1.destroy missing on compositor cancel");

    /* Bug check: client-side wayland_display_drag_cancel. */
    st = (struct drag_state){0};
    send_pointer_click(t.server, t.pointer_id, 51, t.surface_id, false);
    wire_pump(t.d.wl);
    PRECONDITION(wayland_display_drag_start(&t.d, &t.w, NULL, &listener, &st),
                 "second drag_start failed (errno=%d)", errno);
    PRECONDITION(t.d.drag.source && t.d.drag.toplevel, "second drag objects missing");
    uint32_t source2 = wl_proxy_get_id((struct wl_proxy *)t.d.drag.source);
    uint32_t toplevel_drag2 = wl_proxy_get_id((struct wl_proxy *)t.d.drag.toplevel);

    pos = t.in.len;
    wayland_display_drag_cancel(&t.d);
    wire_flush(t.d.wl);
    wire_read(t.server, &t.in);

    PRECONDITION(st.ended == 1 && st.how == YASL_PRIVATE_DRAG_CANCELLED,
                 "drag end callback not invoked on drag_cancel");
    PRECONDITION(has_request(&t.in, pos, source2, SOURCE_DESTROY),
                 "wl_data_source.destroy missing on drag_cancel");

    EXPECT(has_request(&t.in, pos, toplevel_drag2, TOPLEVEL_DRAG_DESTROY),
           "xdg_toplevel_drag_v1.destroy (opcode 0) not sent on wire by wayland_display_drag_cancel");

    registry_teardown(&t);
}

/* Finding 4: tab drag entering a popup sends accept(clipboard_drag_mime()) on
 * the wire while conn_drag_target silently drops YASL_PRIVATE_DRAG_OVER. */
static void case_tab_drag_on_popup(void)
{
    struct simple_harness t;
    simple_setup(&t);

    struct wl_surface *popup_proxy = (struct wl_surface *)
        wl_proxy_create((struct wl_proxy *)t.display, &wl_surface_interface);
    PRECONDITION(popup_proxy != NULL, "popup wl_surface create failed");
    struct wayland_surface popup = {
        .base.display = &t.d.base,
        .conn = &t.d,
        .scale_factor = 1,
        .surface = popup_proxy,
        .parent = &t.w,
    };
    wl_surface_set_user_data(popup_proxy, &popup);
    uint32_t popup_id = wl_proxy_get_id((struct wl_proxy *)popup_proxy);

    const char *tab_mime = clipboard_drag_mime();
    const char *mimes[] = {tab_mime};

    /* Precondition: tab drag entering root window accepts tab_mime and emits DRAG_OVER. */
    send_offer(t.server, t.device, OFFER_ID, mimes, 1);
    send_enter(t.server, t.device, 10, t.surface, OFFER_ID);
    pump_and_read(t.display, t.server, &t.in);
    const char *mime = NULL;
    PRECONDITION(accepted_by(&t.in, 0, OFFER_ID, &mime) && mime &&
                 strcmp(mime, tab_mime) == 0,
                 "root window did not accept tab drag");
    struct yasl_private_event ev;
    PRECONDITION(yasl_private_display_poll_event(&t.d.base, &ev) &&
                 ev.type == YASL_PRIVATE_EVENT_DRAG &&
                 ev.drag.action == YASL_PRIVATE_DRAG_OVER &&
                 ev.surface == &t.w.base,
                 "root window did not emit DRAG_OVER");

    wire_event(t.server, t.device, DEVICE_LEAVE, NULL, 0, -1);
    wire_pump(t.display);
    PRECONDITION(yasl_private_display_poll_event(&t.d.base, &ev) &&
                 ev.type == YASL_PRIVATE_EVENT_DRAG &&
                 ev.drag.action == YASL_PRIVATE_DRAG_LEAVE,
                 "root window did not emit DRAG_LEAVE");

    /* Bug check: tab drag enters popup surface. */
    size_t pos = t.in.len;
    uint32_t offer2 = OFFER_ID + 1;
    send_offer(t.server, t.device, offer2, mimes, 1);
    send_enter(t.server, t.device, 11, popup_id, offer2);
    pump_and_read(t.display, t.server, &t.in);

    bool got_drag_over = yasl_private_display_poll_event(&t.d.base, &ev) &&
                         ev.type == YASL_PRIVATE_EVENT_DRAG &&
                         ev.drag.action == YASL_PRIVATE_DRAG_OVER;
    PRECONDITION(!got_drag_over, "conn_drag_target unexpectedly emitted DRAG_OVER on popup");

    mime = "unset";
    bool saw_accept = accepted_by(&t.in, pos, offer2, &mime);
    EXPECT(saw_accept && mime == NULL,
           "popup accepted tab drag on wire (%s) while conn_drag_target dropped DRAG_OVER",
           mime ? mime : "NULL");

    wl_proxy_destroy((struct wl_proxy *)popup_proxy);
    simple_teardown(&t);
}

/* Finding 5: pending offers orphaned by selection(NULL) or a superseded
 * data_offer are never destroyed. */
static void case_orphaned_pending_offers(void)
{
    struct simple_harness t;
    simple_setup(&t);

    const char *mimes[] = {"text/plain"};
    uint32_t o1 = OFFER_ID;
    uint32_t o2 = OFFER_ID + 1;
    uint32_t o3 = OFFER_ID + 2;
    uint32_t o4 = OFFER_ID + 3;
    uint32_t o5 = OFFER_ID + 4;

    /* Precondition: a referenced selection offer is destroyed when replaced or cleared. */
    send_offer(t.server, t.device, o1, mimes, 1);
    send_selection(t.server, t.device, o1);
    wire_pump(t.display);

    size_t pos = t.in.len;
    send_offer(t.server, t.device, o2, mimes, 1);
    send_selection(t.server, t.device, o2);
    pump_and_read(t.display, t.server, &t.in);
    PRECONDITION(has_request(&t.in, pos, o1, OFFER_DESTROY),
                 "replaced selection offer o1 was not destroyed");

    pos = t.in.len;
    send_selection(t.server, t.device, 0);
    pump_and_read(t.display, t.server, &t.in);
    PRECONDITION(has_request(&t.in, pos, o2, OFFER_DESTROY),
                 "selection(NULL) did not destroy previous selection o2");

    /* Bug check 5a: data_offer(o3) followed by selection(NULL). */
    bool ok = true;
    pos = t.in.len;
    send_offer(t.server, t.device, o3, mimes, 1);
    send_selection(t.server, t.device, 0);
    pump_and_read(t.display, t.server, &t.in);
    if (!has_request(&t.in, pos, o3, OFFER_DESTROY)) {
        fprintf(stderr, "FAIL (%s:%d): pending offer o3 orphaned by selection(NULL); wl_data_offer.destroy not sent\n",
                __func__, __LINE__);
        ok = false;
    }

    /* Bug check 5b: data_offer(o4) superseded by data_offer(o5) + selection(o5). */
    pos = t.in.len;
    send_offer(t.server, t.device, o4, mimes, 1);
    send_offer(t.server, t.device, o5, mimes, 1);
    send_selection(t.server, t.device, o5);
    pump_and_read(t.display, t.server, &t.in);
    if (!has_request(&t.in, pos, o4, OFFER_DESTROY)) {
        fprintf(stderr, "FAIL (%s:%d): pending offer o4 orphaned by selection(o5); wl_data_offer.destroy not sent\n",
                __func__, __LINE__);
        ok = false;
    }

    simple_teardown(&t);
    if (!ok)
        _exit(1);
}

struct subcase {
    const char *name;
    void (*fn)(void);
};

static int run_subcase(const struct subcase *sc)
{
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 2;
    }
    if (pid == 0) {
        alarm(2);
        sc->fn();
        _exit(0);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        perror("waitpid");
        return 2;
    }
    if (WIFEXITED(status)) {
        int code = WEXITSTATUS(status);
        if (code == 0) {
            printf("[PASS] %s\n", sc->name);
            return 0;
        }
        printf("[FAIL] %s (exit=%d)\n", sc->name, code);
        return code;
    }
    printf("[FAIL] %s (signal=%d)\n", sc->name, WTERMSIG(status));
    return 1;
}

int main(void)
{
    const struct subcase cases[] = {
        {"1_offer_mime_max_32", case_offer_mime_limit},
        {"3_drag_cancel_wire_destroy", case_drag_cancel_wire_destroy},
        {"4_tab_drag_on_popup", case_tab_drag_on_popup},
        {"5_orphaned_pending_offers", case_orphaned_pending_offers},
    };
    int overall = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int rc = run_subcase(&cases[i]);
        if (rc == 2)
            overall = 2;
        else if (rc != 0 && overall == 0)
            overall = 1;
    }
    return overall;
}
