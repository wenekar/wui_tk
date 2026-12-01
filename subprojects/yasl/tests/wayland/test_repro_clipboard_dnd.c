#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define PRECONDITION(cond, ...)                                                   \
    do {                                                                          \
        if (!(cond)) {                                                            \
            fprintf(stderr, "PRECONDITION FAILED (%s:%d): ", __func__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                                         \
            fputc('\n', stderr);                                                  \
            _exit(2);                                                             \
        }                                                                         \
    } while (0)

#define EXPECT(cond, ...)                                                         \
    do {                                                                          \
        if (!(cond)) {                                                            \
            fprintf(stderr, "FAIL (%s:%d): ", __func__, __LINE__);                \
            fprintf(stderr, __VA_ARGS__);                                         \
            fputc('\n', stderr);                                                  \
            _exit(1);                                                             \
        }                                                                         \
    } while (0)

static void sync_wire(const yasl_surface *surface)
{
    PRECONDITION(mc_display_roundtrip(surface) == 0, "first roundtrip failed");
    PRECONDITION(mc_display_roundtrip(surface) == 0, "second roundtrip failed");
}

static yasl_surface *create_toplevel(struct mc *mc, const char *title)
{
    struct yasl_surface_options opts = {
        .title = title,
        .width = 320,
        .height = 240,
    };
    yasl_surface *s = yasl_surface_create(&opts);
    PRECONDITION(s != NULL, "yasl_surface_create(%s) failed", title);
    PRECONDITION(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_DATA_DEVICE |
                                     MC_SEAT_HAS_PRIMARY_DEVICE, 0, NULL),
                 "seat devices not bound");
    mc_drain_events(NULL, 0, 0);
    return s;
}

static uint32_t send_offer_mimes(struct mc *mc, const char *const *mimes, size_t count)
{
    uint32_t offer = mc_send_data_offer_new(mc, 0);
    PRECONDITION(offer != 0, "mc_send_data_offer_new failed");
    for (size_t i = 0; i < count; i++)
        PRECONDITION(mc_send_data_offer_offer(mc, offer, mimes[i]),
                     "mc_send_data_offer_offer(%s) failed", mimes[i]);
    return offer;
}

static void press_pointer(struct mc *mc, const yasl_surface *surface, bool send_enter)
{
    uint32_t sid = mc_surface_id(surface);
    PRECONDITION(sid != 0, "surface id missing");
    if (send_enter)
        PRECONDITION(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), sid, 10.0, 10.0),
                     "mc_send_pointer_enter failed");
    PRECONDITION(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100,
                                        BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED),
                 "mc_send_pointer_button press failed");
    PRECONDITION(mc_send_pointer_frame(mc, 0), "mc_send_pointer_frame failed");

    yasl_event ev;
    for (;;) {
        PRECONDITION(mc_wait_event(&ev, YASL_EVENT_POINTER, 0), "missing POINTER_DOWN");
        if (ev.surface == surface && ev.action == YASL_POINTER_DOWN)
            break;
    }
}

static void release_pointer(struct mc *mc, const yasl_surface *surface)
{
    PRECONDITION(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 110,
                                        BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED),
                 "mc_send_pointer_button release failed");
    PRECONDITION(mc_send_pointer_frame(mc, 0), "mc_send_pointer_frame failed");

    yasl_event ev;
    for (;;) {
        PRECONDITION(mc_wait_event(&ev, YASL_EVENT_POINTER, 0), "missing POINTER_UP");
        if (ev.surface == surface && ev.action == YASL_POINTER_UP)
            break;
    }
}

/* Verifies that a wl_data_offer carrying more than 32 MIME types retains and
 * accepts text/uri-list past index 31 and delivers its drop payload intact. */
static void case_offer_mime_limit(void)
{
    struct mc *mc = mc_start(NULL);
    PRECONDITION(mc != NULL, "mc_start failed");
    PRECONDITION(mc_init_yasl(mc, NULL) == 0, "mc_init_yasl failed");

    yasl_surface *surface = create_toplevel(mc, "repro-mime-limit");
    uint32_t sid = mc_surface_id(surface);

    char dummy[34][32];
    const char *mimes_32[32];
    for (size_t i = 0; i < 31; i++) {
        snprintf(dummy[i], sizeof(dummy[i]), "application/x-dummy-%zu", i);
        mimes_32[i] = dummy[i];
    }
    mimes_32[31] = "text/uri-list";

    /* Precondition: 31 dummy types + text/uri-list (32 total) is accepted. */
    uint32_t offer1 = send_offer_mimes(mc, mimes_32, 32);
    PRECONDITION(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 5.0, 6.0, offer1),
                 "enter offer1 failed");
    yasl_event ev;
    PRECONDITION(mc_wait_event(&ev, YASL_EVENT_DROP, 0) &&
                 ev.surface == surface && ev.action == YASL_DROP_OVER &&
                 strcmp(ev.drop.mime, "text/uri-list") == 0,
                 "32nd MIME type did not emit DROP OVER");
    sync_wire(surface);
    struct mc_offer_info oi = {0};
    PRECONDITION(mc_get_offer(mc, offer1, &oi) && oi.accepted &&
                 strcmp(oi.accept_mime, "text/uri-list") == 0,
                 "32nd MIME type was not accepted on wire");

    PRECONDITION(mc_send_data_device_leave(mc, 0), "leave offer1 failed");
    PRECONDITION(mc_wait_event(&ev, YASL_EVENT_DROP, 0) &&
                 ev.surface == surface && ev.action == YASL_DROP_LEAVE,
                 "leave did not emit DROP LEAVE");

    /* Regression check: 32 dummy types + text/uri-list as the 33rd MIME type. */
    const char *mimes_34[34];
    for (size_t i = 0; i < 32; i++) {
        snprintf(dummy[i], sizeof(dummy[i]), "application/x-dummy-%zu", i);
        mimes_34[i] = dummy[i];
    }
    mimes_34[32] = "text/uri-list";
    snprintf(dummy[33], sizeof(dummy[33]), "application/x-dummy-tail");
    mimes_34[33] = dummy[33];

    uint32_t offer2 = send_offer_mimes(mc, mimes_34, 34);
    PRECONDITION(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 5.0, 6.0, offer2),
                 "enter offer2 failed");
    sync_wire(surface);

    oi = (struct mc_offer_info){0};
    PRECONDITION(mc_get_offer(mc, offer2, &oi), "mc_get_offer(offer2) failed");
    EXPECT(oi.accept_called && oi.accepted && strcmp(oi.accept_mime, "text/uri-list") == 0,
           "33rd MIME type 'text/uri-list' dropped (accepted=%d mime='%s')",
           oi.accepted, oi.accept_mime);

    EXPECT(mc_wait_event(&ev, YASL_EVENT_DROP, 0) &&
           ev.surface == surface && ev.action == YASL_DROP_OVER &&
           strcmp(ev.drop.mime, "text/uri-list") == 0,
           "missing DROP OVER for 33rd MIME type");

    static const char payload[] = "file:///tmp/repro33.txt\r\n";
    PRECONDITION(mc_offer_feed(mc, offer2, payload, sizeof(payload) - 1), "mc_offer_feed failed");
    PRECONDITION(mc_send_data_device_drop(mc, 0), "drop offer2 failed");

    EXPECT(mc_wait_event(&ev, YASL_EVENT_DROP, 0) &&
           ev.surface == surface && ev.action == YASL_DROP_LEAVE,
           "missing DROP LEAVE before payload delivery");
    EXPECT(mc_wait_event(&ev, YASL_EVENT_DROP, 0) &&
           ev.surface == surface && ev.action == YASL_DROP_RELEASE &&
           strcmp(ev.drop.mime, "text/uri-list") == 0 &&
           ev.length == sizeof(payload) - 1 &&
           ev.text && memcmp(ev.text, payload, ev.length) == 0,
           "DROP RELEASE payload mismatch for 33rd MIME type");

    PRECONDITION(yasl_surface_destroy(surface) == 0, "surface destroy failed");
    PRECONDITION(yasl_shutdown() == 0, "yasl_shutdown failed");
    mc_stop(mc);
}

/* Verifies that client-side yasl_drag_cancel() sends xdg_toplevel_drag_v1.destroy
 * on the wire rather than only destroying the local proxy. */
static void case_drag_cancel_wire_destroy(void)
{
    struct mc *mc = mc_start(NULL);
    PRECONDITION(mc != NULL, "mc_start failed");
    PRECONDITION(mc_init_yasl(mc, NULL) == 0, "mc_init_yasl failed");
    PRECONDITION(yasl_has_feature(YASL_FEATURE_DRAG), "YASL_FEATURE_DRAG missing");
    PRECONDITION(yasl_has_feature(YASL_FEATURE_DRAG_CARRY), "YASL_FEATURE_DRAG_CARRY missing");

    yasl_surface *origin = create_toplevel(mc, "repro-drag-origin");
    yasl_surface *carried = create_toplevel(mc, "repro-drag-carried");

    /* Precondition: compositor-side cancel sends xdg_toplevel_drag_v1.destroy. */
    press_pointer(mc, origin, true);
    uint64_t seq = mc_req_seq(mc);
    PRECONDITION(yasl_drag_start(origin, NULL) == 0, "first yasl_drag_start failed");
    PRECONDITION(mc_wait_request(mc, MC_OBJ_DATA_DEVICE, MC_OP_DATA_DEVICE_START_DRAG,
                                 seq, 0, NULL),
                 "first start_drag missing");

    struct mc_seat_info seat = {0};
    PRECONDITION(mc_get_seat(mc, 0, &seat) && seat.drag_source_id && seat.toplevel_drag_id,
                 "first drag wire objects missing");
    uint32_t src1 = seat.drag_source_id;
    uint32_t td1 = seat.toplevel_drag_id;
    uint32_t before_destroy = seat.toplevel_drag_destroy_count;

    seq = mc_req_seq(mc);
    PRECONDITION(mc_send_data_source_cancelled(mc, src1), "send source cancelled failed");
    yasl_event ev;
    PRECONDITION(mc_wait_event(&ev, YASL_EVENT_DRAG, 0) &&
                 ev.surface == origin && ev.action == YASL_DROP_CANCEL,
                 "missing DRAG CANCEL on compositor cancel");
    mc_display_flush(origin);
    PRECONDITION(mc_wait_obj_request(mc, td1, MC_OP_TOPLEVEL_DRAG_DESTROY, seq, 0, NULL),
                 "xdg_toplevel_drag_v1.destroy missing on compositor cancel");
    PRECONDITION(mc_get_seat(mc, 0, &seat) &&
                 seat.toplevel_drag_destroy_count == before_destroy + 1,
                 "toplevel_drag_destroy_count did not increment on compositor cancel");
    release_pointer(mc, origin);

    /* Regression check: yasl_drag_start + yasl_drag_carry + yasl_drag_cancel. */
    press_pointer(mc, origin, false);
    seq = mc_req_seq(mc);
    PRECONDITION(yasl_drag_start(origin, NULL) == 0, "second yasl_drag_start failed");
    PRECONDITION(mc_wait_request(mc, MC_OBJ_DATA_DEVICE, MC_OP_DATA_DEVICE_START_DRAG,
                                 seq, 0, NULL),
                 "second start_drag missing");
    PRECONDITION(mc_get_seat(mc, 0, &seat) && seat.drag_source_id && seat.toplevel_drag_id,
                 "second drag wire objects missing");
    uint32_t src2 = seat.drag_source_id;
    uint32_t td2 = seat.toplevel_drag_id;

    uint64_t attach_seq = mc_req_seq(mc);
    PRECONDITION(yasl_drag_carry(carried, 12.0, 16.0) == 0, "yasl_drag_carry failed");
    mc_display_flush(origin);
    PRECONDITION(mc_wait_obj_request(mc, td2, MC_OP_TOPLEVEL_DRAG_ATTACH, attach_seq, 0, NULL),
                 "xdg_toplevel_drag_v1.attach missing");
    PRECONDITION(mc_get_seat(mc, 0, &seat) && seat.toplevel_drag_attach_count >= 1,
                 "toplevel_drag_attach_count not incremented");

    uint64_t cancel_seq = mc_req_seq(mc);
    before_destroy = seat.toplevel_drag_destroy_count;
    PRECONDITION(yasl_drag_cancel() == 0, "yasl_drag_cancel failed");
    mc_display_flush(origin);

    PRECONDITION(mc_wait_event(&ev, YASL_EVENT_DRAG, 0) &&
                 ev.surface == origin && ev.action == YASL_DROP_CANCEL,
                 "missing DRAG CANCEL on yasl_drag_cancel");
    PRECONDITION(mc_wait_obj_request(mc, src2, MC_OP_DATA_SOURCE_DESTROY, cancel_seq, 0, NULL),
                 "wl_data_source.destroy missing on yasl_drag_cancel");

    EXPECT(mc_wait_obj_request(mc, td2, MC_OP_TOPLEVEL_DRAG_DESTROY, cancel_seq, 0, NULL),
           "xdg_toplevel_drag_v1.destroy (opcode 0) not sent on wire by yasl_drag_cancel");
    PRECONDITION(mc_get_seat(mc, 0, &seat), "mc_get_seat failed");
    EXPECT(seat.toplevel_drag_destroy_count >= before_destroy + 1,
           "toplevel_drag_destroy_count=%u expected >= %u",
           seat.toplevel_drag_destroy_count, before_destroy + 1);

    PRECONDITION(yasl_surface_destroy(carried) == 0, "carried destroy failed");
    PRECONDITION(yasl_surface_destroy(origin) == 0, "origin destroy failed");
    PRECONDITION(yasl_shutdown() == 0, "yasl_shutdown failed");
    mc_stop(mc);
}

/* Verifies that an internal tab drag entering a popup surface is refused on the
 * wire with wl_data_offer.accept(serial, NULL) and emits no DRAG OVER event. */
static void case_tab_drag_on_popup(void)
{
    struct mc *mc = mc_start(NULL);
    PRECONDITION(mc != NULL, "mc_start failed");
    PRECONDITION(mc_init_yasl(mc, NULL) == 0, "mc_init_yasl failed");

    yasl_surface *parent = create_toplevel(mc, "repro-popup-parent");
    uint32_t parent_sid = mc_surface_id(parent);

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
    PRECONDITION(popup != NULL, "yasl_popup_create failed");
    sync_wire(parent);
    PRECONDITION(mc_wait_popup(mc, 0, 0, NULL), "popup not created on wire");
    uint32_t popup_sid = mc_surface_id(popup);
    PRECONDITION(popup_sid != 0, "popup surface id missing");
    mc_drain_events(NULL, 0, 0);

    uint64_t seq = mc_req_seq(mc);
    PRECONDITION(yasl_drag_start(parent, NULL) == 0, "yasl_drag_start failed");
    PRECONDITION(mc_wait_request(mc, MC_OBJ_DATA_DEVICE, MC_OP_DATA_DEVICE_START_DRAG,
                                 seq, 0, NULL),
                 "start_drag missing");
    struct mc_seat_info seat = {0};
    PRECONDITION(mc_get_seat(mc, 0, &seat) && seat.drag_source_id != 0,
                 "drag source missing");

    struct mc_req_view offer_req = {0};
    PRECONDITION(mc_wait_obj_request(mc, seat.drag_source_id, MC_OP_DATA_SOURCE_OFFER,
                                     seq, 0, &offer_req),
                 "drag source offered no MIME");
    size_t off = 0;
    const char *offered = wire_get_nullable_string(offer_req.args, offer_req.args_len, &off);
    PRECONDITION(offered && offered[0] != '\0', "empty drag MIME");
    char tab_mime[128];
    snprintf(tab_mime, sizeof(tab_mime), "%s", offered);
    const char *const mimes[] = {tab_mime};

    /* Precondition: tab drag entering the parent toplevel accepts tab_mime and emits DRAG OVER. */
    uint32_t offer1 = send_offer_mimes(mc, mimes, 1);
    PRECONDITION(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), parent_sid, 5.0, 6.0, offer1),
                 "enter parent failed");
    yasl_event ev;
    PRECONDITION(mc_wait_event(&ev, YASL_EVENT_DRAG, 0) &&
                 ev.surface == parent && ev.action == YASL_DROP_OVER,
                 "parent did not emit DRAG OVER");
    sync_wire(parent);
    struct mc_offer_info oi = {0};
    PRECONDITION(mc_get_offer(mc, offer1, &oi) && oi.accepted &&
                 strcmp(oi.accept_mime, tab_mime) == 0,
                 "parent did not accept tab drag on wire");

    PRECONDITION(mc_send_data_device_leave(mc, 0), "leave parent failed");
    PRECONDITION(mc_wait_event(&ev, YASL_EVENT_DRAG, 0) &&
                 ev.surface == parent && ev.action == YASL_DROP_LEAVE,
                 "parent did not emit DRAG LEAVE");

    /* Regression check: tab drag enters popup surface and must be refused on wire. */
    uint32_t offer2 = send_offer_mimes(mc, mimes, 1);
    PRECONDITION(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), popup_sid, 5.0, 6.0, offer2),
                 "enter popup failed");
    sync_wire(parent);

    while (yasl_wait_event(&ev, 0) > 0) {
        PRECONDITION(!(ev.type == YASL_EVENT_DRAG && ev.action == YASL_DROP_OVER),
                     "unexpected DRAG OVER on popup");
    }

    oi = (struct mc_offer_info){0};
    PRECONDITION(mc_get_offer(mc, offer2, &oi), "mc_get_offer(offer2) failed");
    EXPECT(oi.accept_called && !oi.accepted && oi.accept_mime[0] == '\0',
           "popup accepted tab drag on wire (accepted=%d mime='%s')",
           oi.accepted, oi.accept_mime);

    PRECONDITION(mc_send_data_device_leave(mc, 0), "leave popup failed");
    PRECONDITION(yasl_drag_cancel() == 0, "yasl_drag_cancel failed");
    sync_wire(parent);

    PRECONDITION(yasl_surface_destroy(popup) == 0, "popup destroy failed");
    PRECONDITION(yasl_surface_destroy(parent) == 0, "parent destroy failed");
    PRECONDITION(yasl_shutdown() == 0, "yasl_shutdown failed");
    mc_stop(mc);
}

static bool check_offer_destroyed(struct mc *mc, uint32_t offer_id, const char *label)
{
    struct mc_offer_info oi = {0};
    if (!mc_get_offer(mc, offer_id, &oi) || oi.destroy_count < 1 || !oi.destroyed) {
        fprintf(stderr, "FAIL (%s): offer %u not destroyed on wire (destroy_count=%u)\n",
                label, offer_id, oi.destroy_count);
        return false;
    }
    return true;
}

/* Verifies that pending data and primary offers orphaned by selection(NULL),
 * selection(newer), enter(newer), or enter(NULL) are destroyed on the wire. */
static void case_orphaned_pending_offers(void)
{
    struct mc *mc = mc_start(NULL);
    PRECONDITION(mc != NULL, "mc_start failed");
    PRECONDITION(mc_init_yasl(mc, NULL) == 0, "mc_init_yasl failed");

    yasl_surface *surface = create_toplevel(mc, "repro-orphan-offers");
    uint32_t sid = mc_surface_id(surface);
    const char *const text_mimes[] = {"text/plain"};
    const char *const uri_mimes[] = {"text/uri-list"};

    /* Precondition: active selection offers are destroyed when replaced or cleared. */
    uint32_t o1 = send_offer_mimes(mc, text_mimes, 1);
    PRECONDITION(mc_send_data_device_selection(mc, 0, o1), "selection(o1) failed");
    sync_wire(surface);

    uint32_t o2 = send_offer_mimes(mc, text_mimes, 1);
    PRECONDITION(mc_send_data_device_selection(mc, 0, o2), "selection(o2) failed");
    sync_wire(surface);
    struct mc_offer_info oi = {0};
    PRECONDITION(mc_get_offer(mc, o1, &oi) && oi.destroy_count >= 1,
                 "replaced selection offer o1 was not destroyed");

    PRECONDITION(mc_send_data_device_selection(mc, 0, 0), "selection(NULL) failed");
    sync_wire(surface);
    PRECONDITION(mc_get_offer(mc, o2, &oi) && oi.destroy_count >= 1,
                 "cleared selection offer o2 was not destroyed");

    bool ok = true;

    /* 5a: data_offer(o3) followed by selection(NULL). */
    uint32_t o3 = send_offer_mimes(mc, text_mimes, 1);
    PRECONDITION(mc_send_data_device_selection(mc, 0, 0), "selection(NULL) after o3 failed");
    sync_wire(surface);
    if (!check_offer_destroyed(mc, o3, "5a:selection(NULL)"))
        ok = false;

    /* 5b: data_offer(o4) superseded by data_offer(o5) + selection(o5). */
    uint32_t o4 = send_offer_mimes(mc, text_mimes, 1);
    uint32_t o5 = send_offer_mimes(mc, text_mimes, 1);
    PRECONDITION(mc_send_data_device_selection(mc, 0, o5), "selection(o5) failed");
    sync_wire(surface);
    if (!check_offer_destroyed(mc, o4, "5b:selection(o5)"))
        ok = false;
    PRECONDITION(mc_send_data_device_selection(mc, 0, 0), "clear o5 failed");
    sync_wire(surface);

    /* 5c: data_offer(o6) superseded by data_offer(o7) + enter(o7), and o8 before enter(NULL). */
    uint32_t o6 = send_offer_mimes(mc, uri_mimes, 1);
    uint32_t o7 = send_offer_mimes(mc, uri_mimes, 1);
    PRECONDITION(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 5.0, 6.0, o7),
                 "enter(o7) failed");
    sync_wire(surface);
    if (!check_offer_destroyed(mc, o6, "5c:enter(o7)"))
        ok = false;
    PRECONDITION(mc_send_data_device_leave(mc, 0), "leave(o7) failed");
    sync_wire(surface);

    uint32_t o8 = send_offer_mimes(mc, uri_mimes, 1);
    PRECONDITION(mc_send_data_device_enter(mc, 0, mc_next_serial(mc), sid, 5.0, 6.0, 0),
                 "enter(NULL) failed");
    sync_wire(surface);
    if (!check_offer_destroyed(mc, o8, "5c:enter(NULL)"))
        ok = false;

    /* 5d: primary selection offers orphaned by primary_selection(NULL) and primary_selection(newer). */
    uint32_t p1 = mc_send_primary_offer_new(mc, 0);
    PRECONDITION(p1 != 0 && mc_send_primary_offer_offer(mc, p1, "text/plain"), "p1 failed");
    PRECONDITION(mc_send_primary_selection(mc, 0, 0), "primary_selection(NULL) failed");
    sync_wire(surface);
    if (!check_offer_destroyed(mc, p1, "5d:primary_selection(NULL)"))
        ok = false;

    uint32_t p2 = mc_send_primary_offer_new(mc, 0);
    uint32_t p3 = mc_send_primary_offer_new(mc, 0);
    PRECONDITION(p2 != 0 && mc_send_primary_offer_offer(mc, p2, "text/plain"), "p2 failed");
    PRECONDITION(p3 != 0 && mc_send_primary_offer_offer(mc, p3, "text/plain"), "p3 failed");
    PRECONDITION(mc_send_primary_selection(mc, 0, p3), "primary_selection(p3) failed");
    sync_wire(surface);
    if (!check_offer_destroyed(mc, p2, "5d:primary_selection(p3)"))
        ok = false;
    PRECONDITION(mc_send_primary_selection(mc, 0, 0), "clear p3 failed");
    sync_wire(surface);

    PRECONDITION(yasl_surface_destroy(surface) == 0, "surface destroy failed");
    PRECONDITION(yasl_shutdown() == 0, "yasl_shutdown failed");
    mc_stop(mc);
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
        alarm(10);
        sc->fn();
        exit(0);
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
