#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static yasl_surface *create_test_surface(struct mc *mc)
{
    yasl_surface *surface = yasl_surface_create(&(struct yasl_surface_options){
        .title = "clipboard-test",
        .width = 320,
        .height = 240,
    });
    assert(surface);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_KEYBOARD | MC_SEAT_HAS_DATA_DEVICE, 0, NULL));
    mc_drain_events(NULL, 0, 0);
    return surface;
}

static void focus_surface(struct mc *mc, const yasl_surface *surface)
{
    uint32_t sid = mc_surface_id(surface);
    assert(sid != 0);
    assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), sid, NULL, 0));
    mc_sync_wire(surface);
    mc_drain_events(NULL, 0, 0);
}

static uint32_t set_and_wait_source(struct mc *mc, const yasl_surface *surface,
                                    enum yasl_selection sel, const char *text)
{
    bool is_primary = (sel == YASL_PRIMARY);
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_clipboard_set(sel, text) == 0);
    mc_display_flush(surface);
    assert(mc_wait_request(mc,
                           is_primary ? MC_OBJ_PRIMARY_DEVICE : MC_OBJ_DATA_DEVICE,
                           is_primary ? MC_OP_PRIMARY_DEVICE_SET_SELECTION
                                      : MC_OP_DATA_DEVICE_SET_SELECTION,
                           seq, 0, NULL));
    struct mc_seat_info seat = {0};
    assert(mc_get_seat(mc, 0, &seat));
    uint32_t source = is_primary ? seat.primary_source_id : seat.selection_source_id;
    assert(source != 0);
    return source;
}

struct closing_receiver {
    yasl_loop *loop;
    int fd;
    int watch;
    bool fired;
};

static void noop_event(void *ud, const yasl_event *ev)
{
    (void)ud;
    (void)ev;
}

static void close_receiver(void *ud, int fd, short events)
{
    (void)fd;
    struct closing_receiver *receiver = ud;
    assert(events & POLLOUT);
    assert(close(receiver->fd) == 0);
    receiver->fd = -1;
    receiver->fired = true;
    assert(yasl_loop_del_fd(receiver->loop, receiver->watch) == 0);
}

/* Registers a POLLOUT watch ahead of the clipboard transfer watch so both report
 * writable in the same poll cycle and the transfer writes into a closed pipe. */
static void test_closed_receiver(bool pending_signal)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        struct mc *mc = mc_start(NULL);
        assert(mc);
        yasl_loop *loop = yasl_loop_create();
        assert(loop);
        struct yasl_options yopts = {
            .loop = loop,
            .on_event = noop_event,
        };
        assert(mc_init_yasl(mc, &yopts) == 0);

        struct yasl_surface_options sopts = {
            .title = "sigpipe-test",
            .width = 200,
            .height = 150,
        };
        yasl_surface *surface = yasl_surface_create(&sopts);
        assert(surface);
        assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_KEYBOARD | MC_SEAT_HAS_DATA_DEVICE, 0, NULL));

        uint32_t sid = mc_surface_id(surface);
        assert(sid != 0);
        assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), sid, NULL, 0));
        mc_sync_wire(surface);

        uint32_t source = set_and_wait_source(mc, surface, YASL_CLIPBOARD, "copy");

        int pipe_fds[2];
        assert(pipe(pipe_fds) == 0);
        struct closing_receiver receiver = {.loop = loop, .fd = pipe_fds[0]};
        receiver.watch = yasl_loop_add_fd(loop, pipe_fds[1], POLLOUT, close_receiver, &receiver);
        assert(receiver.watch > 0);

        assert(mc_send_data_source_send(mc, source, "text/plain", pipe_fds[1]));
        assert(mc_display_roundtrip(surface) == 0);

        struct sigaction action = {.sa_handler = SIG_DFL};
        sigemptyset(&action.sa_mask);
        assert(sigaction(SIGPIPE, &action, NULL) == 0);
        sigset_t pipe_signal, old_mask, pending;
        sigemptyset(&pipe_signal);
        sigaddset(&pipe_signal, SIGPIPE);
        assert(pthread_sigmask(pending_signal ? SIG_BLOCK : SIG_UNBLOCK,
                               &pipe_signal, &old_mask) == 0);
        if (pending_signal)
            assert(raise(SIGPIPE) == 0);

        assert(yasl_loop_step(loop, 0) >= 0);
        assert(receiver.fired);
        assert(sigpending(&pending) == 0);
        assert((sigismember(&pending, SIGPIPE) == 1) == pending_signal);
        if (pending_signal) {
            struct timespec timeout = {0};
            assert(sigtimedwait(&pipe_signal, NULL, &timeout) == SIGPIPE);
        }
        assert(pthread_sigmask(SIG_SETMASK, &old_mask, NULL) == 0);

        close(pipe_fds[1]);
        assert(yasl_surface_destroy(surface) == 0);
        assert(yasl_shutdown() == 0);
        assert(yasl_loop_destroy(loop) == 0);
        mc_stop(mc);
        exit(0);
    }

    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static size_t read_source_target(struct mc *mc, uint32_t source_id, bool is_primary,
                                 const char *mime, char *out, size_t cap)
{
    int fd = mc_request_source_data(mc, source_id, is_primary, mime);
    assert(fd >= 0);
    size_t len = 0;
    assert(mc_read_fd_pumping(fd, NULL, out, cap, &len, 0));
    close(fd);
    return len;
}

static void test_copy_text_targets(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc);
    assert(mc_init_yasl(mc, NULL) == 0);
    assert(yasl_has_feature(YASL_FEATURE_PRIMARY_SELECTION));

    yasl_surface *surface = create_test_surface(mc);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_PRIMARY_DEVICE, 0, NULL));

    assert(yasl_clipboard_set(YASL_CLIPBOARD, NULL) == -EINVAL);
    assert(yasl_clipboard_set(YASL_CLIPBOARD, "\xff") == -EILSEQ);
    assert(yasl_clipboard_set(YASL_CLIPBOARD, "before focus") == -ESTALE);

    focus_surface(mc, surface);

    static const char utf8[] = "caf\xc3\xa9 \xc2\xa3";
    static const char latin1[] = "caf\xe9 \xa3";
    char out[64];

    uint32_t source = set_and_wait_source(mc, surface, YASL_CLIPBOARD, utf8);
    assert(mc_source_has_mime(mc, source, "text/plain;charset=utf-8"));
    assert(mc_source_has_mime(mc, source, "text/plain"));
    assert(mc_source_has_mime(mc, source, "UTF8_STRING"));
    assert(mc_source_has_mime(mc, source, "STRING"));
    assert(mc_source_has_mime(mc, source, "TEXT"));

    const char *utf8_targets[] = {"UTF8_STRING", "text/plain;charset=utf-8", "text/plain"};
    for (size_t i = 0; i < sizeof(utf8_targets) / sizeof(utf8_targets[0]); i++) {
        size_t n = read_source_target(mc, source, false, utf8_targets[i], out, sizeof(out));
        assert(n == sizeof(utf8) - 1 && memcmp(out, utf8, n) == 0);
    }

    const char *latin1_targets[] = {"STRING", "TEXT"};
    for (size_t i = 0; i < sizeof(latin1_targets) / sizeof(latin1_targets[0]); i++) {
        size_t n = read_source_target(mc, source, false, latin1_targets[i], out, sizeof(out));
        assert(n == sizeof(latin1) - 1 && memcmp(out, latin1, n) == 0);
    }

    /* Text with characters outside Latin-1 omits STRING and TEXT targets because Latin-1 cannot represent them. */
    static const char cjk[] = "\xe5\xad\x97";
    source = set_and_wait_source(mc, surface, YASL_CLIPBOARD, cjk);
    assert(mc_source_has_mime(mc, source, "UTF8_STRING"));
    assert(!mc_source_has_mime(mc, source, "STRING"));
    assert(!mc_source_has_mime(mc, source, "TEXT"));
    size_t n = read_source_target(mc, source, false, "UTF8_STRING", out, sizeof(out));
    assert(n == sizeof(cjk) - 1 && memcmp(out, cjk, n) == 0);
    n = read_source_target(mc, source, false, "STRING", out, sizeof(out));
    assert(n == 0);

    source = set_and_wait_source(mc, surface, YASL_CLIPBOARD, "");
    assert(mc_source_has_mime(mc, source, "STRING"));
    n = read_source_target(mc, source, false, "text/plain;charset=utf-8", out, sizeof(out));
    assert(n == 0);

    uint64_t seq = mc_req_seq(mc);
    assert(mc_send_data_source_cancelled(mc, source));
    mc_sync_wire(surface);
    assert(mc_wait_obj_request(mc, source, MC_OP_DATA_SOURCE_DESTROY, seq, 0, NULL));

    /* Primary selection enforces the same UTF-8 and Latin-1 rules. */
    uint32_t psource = set_and_wait_source(mc, surface, YASL_PRIMARY, utf8);
    assert(mc_source_has_mime(mc, psource, "STRING"));
    assert(mc_source_has_mime(mc, psource, "TEXT"));
    assert(mc_source_has_mime(mc, psource, "UTF8_STRING"));
    n = read_source_target(mc, psource, true, "STRING", out, sizeof(out));
    assert(n == sizeof(latin1) - 1 && memcmp(out, latin1, n) == 0);
    n = read_source_target(mc, psource, true, "UTF8_STRING", out, sizeof(out));
    assert(n == sizeof(utf8) - 1 && memcmp(out, utf8, n) == 0);

    psource = set_and_wait_source(mc, surface, YASL_PRIMARY, cjk);
    assert(mc_source_has_mime(mc, psource, "UTF8_STRING"));
    assert(!mc_source_has_mime(mc, psource, "STRING"));
    assert(!mc_source_has_mime(mc, psource, "TEXT"));

    psource = set_and_wait_source(mc, surface, YASL_PRIMARY, "");
    n = read_source_target(mc, psource, true, "UTF8_STRING", out, sizeof(out));
    assert(n == 0);

    seq = mc_req_seq(mc);
    assert(mc_send_primary_source_cancelled(mc, psource));
    mc_sync_wire(surface);
    assert(mc_wait_obj_request(mc, psource, MC_OP_PRIMARY_SOURCE_DESTROY, seq, 0, NULL));

    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_no_primary_selection(void)
{
    struct mc_config cfg = {.no_primary_selection = true};
    struct mc *mc = mc_start(&cfg);
    assert(mc);
    assert(mc_init_yasl(mc, NULL) == 0);
    assert(!yasl_has_feature(YASL_FEATURE_PRIMARY_SELECTION));

    yasl_surface *surface = create_test_surface(mc);
    focus_surface(mc, surface);
    assert(yasl_clipboard_set(YASL_PRIMARY, "hello") == -ENOTSUP);
    assert(yasl_clipboard_request(surface, YASL_PRIMARY) == -ENOTSUP);

    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static uint32_t set_selection_offer(struct mc *mc, const yasl_surface *surface,
                                    bool is_primary, const char *const *mimes, size_t count)
{
    uint32_t offer = mc_send_offer_mimes(mc, 0, is_primary, mimes, count);
    assert(offer != 0);
    assert(is_primary ? mc_send_primary_selection(mc, 0, offer)
                      : mc_send_data_device_selection(mc, 0, offer));
    mc_sync_wire(surface);
    return offer;
}

static uint32_t set_clipboard_offer(struct mc *mc, const yasl_surface *surface,
                                    const char *const *mimes, size_t count)
{
    return set_selection_offer(mc, surface, false, mimes, count);
}

static uint32_t set_primary_offer(struct mc *mc, const yasl_surface *surface,
                                  const char *const *mimes, size_t count)
{
    return set_selection_offer(mc, surface, true, mimes, count);
}

static void test_paste_validation_and_ordering(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surface = create_test_surface(mc);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_PRIMARY_DEVICE, 0, NULL));

    yasl_event ev;
    assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_UNAVAILABLE && ev.length == 0);

    assert(yasl_clipboard_request(surface, YASL_PRIMARY) == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_UNAVAILABLE && ev.length == 0);

    const char *non_text[] = {"image/png"};
    (void)set_clipboard_offer(mc, surface, non_text, 1);
    assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_UNAVAILABLE && ev.length == 0);

    const char *multi_mimes[] = {"STRING", "text/plain", "text/plain;charset=utf-8"};
    uint32_t offer = set_clipboard_offer(mc, surface, multi_mimes, 3);
    assert(mc_offer_feed(mc, offer, "preferred", 9));
    assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_OK);
    assert(ev.length == 9 && ev.text && memcmp(ev.text, "preferred", 9) == 0);
    struct mc_offer_info oi = {0};
    assert(mc_get_offer(mc, offer, &oi) && oi.receive_called);
    assert(strcmp(oi.receive_mime, "text/plain;charset=utf-8") == 0);

    const struct {
        const char *bytes;
        size_t len;
        bool valid;
    } cases[] = {
        {"\xc3\xa9\xe5\xad\x97\xf0\x9f\x98\x80", 9, true},
        {"", 0, true},
        {"\xff", 1, false},
        {"\xf0\x9f\x98", 3, false},
    };
    const char *utf8_mime[] = {"text/plain;charset=utf-8"};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint32_t o = set_clipboard_offer(mc, surface, utf8_mime, 1);
        assert(mc_offer_feed(mc, o, cases[i].bytes, cases[i].len));
        assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);
        assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
        assert(ev.surface == surface);
        assert(ev.action == (cases[i].valid ? YASL_TRANSFER_OK : YASL_TRANSFER_FAILED));
        if (cases[i].valid) {
            assert(ev.length == cases[i].len);
            assert(ev.text && memcmp(ev.text, cases[i].bytes, ev.length) == 0);
            assert(ev.text[ev.length] == '\0');
        } else {
            assert(ev.length == 0);
        }
    }

    const char *string_mime[] = {"STRING"};
    offer = set_clipboard_offer(mc, surface, string_mime, 1);
    assert(mc_offer_feed(mc, offer, "ascii-string", 12));
    assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_OK);
    assert(ev.length == 12 && ev.text && memcmp(ev.text, "ascii-string", 12) == 0);
    assert(mc_get_offer(mc, offer, &oi) && strcmp(oi.receive_mime, "STRING") == 0);

    offer = set_clipboard_offer(mc, surface, string_mime, 1);
    assert(mc_offer_feed(mc, offer, "caf\xe9", 4));
    assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_FAILED && ev.length == 0);

    uint32_t poffer = set_primary_offer(mc, surface, utf8_mime, 1);
    assert(mc_offer_feed(mc, poffer, "primary-data", 12));
    assert(yasl_clipboard_request(surface, YASL_PRIMARY) == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_OK);
    assert(ev.length == 12 && ev.text && memcmp(ev.text, "primary-data", 12) == 0);

    uint32_t o1 = set_clipboard_offer(mc, surface, utf8_mime, 1);
    uint32_t p1 = set_primary_offer(mc, surface, utf8_mime, 1);
    assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);
    assert(yasl_clipboard_request(surface, YASL_PRIMARY) == 0);
    assert(mc_wait_offer_receive(mc, o1, 0, NULL));
    assert(mc_wait_offer_receive(mc, p1, 0, NULL));
    int fd1 = mc_take_offer_receive_fd(mc, o1);
    int fd2 = mc_take_offer_receive_fd(mc, p1);
    assert(fd1 >= 0 && fd2 >= 0);

    assert(mc_feed_fd(mc, fd1, "first", 5));
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_OK);
    assert(ev.length == 5 && ev.text && memcmp(ev.text, "first", 5) == 0);

    assert(mc_feed_fd(mc, fd2, "second", 6));
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_OK);
    assert(ev.length == 6 && ev.text && memcmp(ev.text, "second", 6) == 0);

    assert(mc_send_primary_selection(mc, 0, 0));
    mc_sync_wire(surface);
    uint32_t o2 = set_clipboard_offer(mc, surface, utf8_mime, 1);
    assert(mc_offer_feed(mc, o2, "after-empty", 11));
    assert(yasl_clipboard_request(surface, YASL_PRIMARY) == 0);
    assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_UNAVAILABLE);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_OK);
    assert(ev.length == 11 && ev.text && memcmp(ev.text, "after-empty", 11) == 0);

    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* A reconnect replaces native surfaces while the application's paste targets survive. */
static void test_paste_during_reconnect(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);
    yasl_surface *first = create_test_surface(mc);
    yasl_surface *second = create_test_surface(mc);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_PRIMARY_DEVICE, 0, NULL));
    const char *mimes[] = {"text/plain;charset=utf-8"};
    uint32_t clipboard = set_clipboard_offer(mc, first, mimes, 1);
    uint32_t primary = set_primary_offer(mc, second, mimes, 1);
    assert(yasl_clipboard_request(first, YASL_CLIPBOARD) == 0);
    assert(yasl_clipboard_request(second, YASL_PRIMARY) == 0);
    assert(mc_wait_offer_receive(mc, clipboard, 0, NULL));
    assert(mc_wait_offer_receive(mc, primary, 0, NULL));

    /* Keep the source pipes open past the disconnect. EOF would complete a paste. */
    int fd = mc_take_offer_receive_fd(mc, clipboard);
    int pfd = mc_take_offer_receive_fd(mc, primary);
    assert(fd >= 0 && pfd >= 0);
    assert(write(fd, "partial", 7) == 7);
    mc_drain_events(NULL, 0, 0);
    mc_disconnect(mc);
    yasl_event ev;
    unsigned failed = 0;
    for (;;) {
        assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
        if (ev.type == YASL_EVENT_DISPLAY_LOST) break;
        if (ev.type != YASL_EVENT_CLIPBOARD) continue;
        assert(ev.action == YASL_TRANSFER_FAILED && ev.length == 0);
        assert(ev.surface == (failed == 0 ? first : second));
        ++failed;
    }
    assert(failed == 2 && ev.action == YASL_LOST_RECONNECTING);
    assert(yasl_clipboard_request(first, YASL_CLIPBOARD) == -ENOTCONN);

    assert(mc_prepare_reconnect(mc) >= 0);
    /* A retry after consuming WAYLAND_SOCKET must never use a live display. */
    assert(setenv("WAYLAND_DISPLAY", "yasl-test-no-such-display", 1) == 0);
    do {
        assert(mc_wait_event(&ev, YASL_EVENT_NONE, 0));
        assert(ev.type != YASL_EVENT_CLIPBOARD);
    } while (ev.type != YASL_EVENT_DISPLAY_RESTORED);
    assert(close(fd) == 0 && close(pfd) == 0);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_DATA_DEVICE, 0, NULL));
    clipboard = set_clipboard_offer(mc, first, mimes, 1);
    assert(mc_offer_feed(mc, clipboard, "new", 3));
    assert(yasl_clipboard_request(first, YASL_CLIPBOARD) == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == first && ev.action == YASL_TRANSFER_OK);
    assert(ev.length == 3 && memcmp(ev.text, "new", 3) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Destroying the target surface from inside a failed clipboard callback must not
 * trigger use-after-free or double-free while the transfer cleans up. */
struct destroy_on_paste {
    yasl_surface *surface;
    int clipboard_events;
    unsigned last_action;
};

static void on_event_destroy_surface(void *ud, const yasl_event *ev)
{
    struct destroy_on_paste *st = ud;
    if (ev->type == YASL_EVENT_CLIPBOARD && ev->surface == st->surface) {
        st->clipboard_events++;
        st->last_action = ev->action;
        yasl_surface *target = st->surface;
        st->surface = NULL;
        assert(yasl_surface_destroy(target) == 0);
    }
}

static void test_destroy_in_failed_paste_callback(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc);
    yasl_loop *loop = yasl_loop_create();
    assert(loop);
    struct destroy_on_paste st = {0};
    struct yasl_options yopts = {
        .loop = loop,
        .on_event = on_event_destroy_surface,
        .userdata = &st,
    };
    assert(mc_init_yasl(mc, &yopts) == 0);

    struct yasl_surface_options sopts = {
        .title = "reentrant-paste",
        .width = 200,
        .height = 150,
    };
    st.surface = yasl_surface_create(&sopts);
    assert(st.surface);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_DATA_DEVICE, 0, NULL));

    const char *mimes[] = {"text/plain;charset=utf-8"};
    uint32_t offer = set_clipboard_offer(mc, st.surface, mimes, 1);
    assert(mc_offer_feed(mc, offer, "\xff", 1));
    assert(yasl_clipboard_request(st.surface, YASL_CLIPBOARD) == 0);

    for (int i = 0; i < 200 && st.clipboard_events == 0; i++)
        assert(yasl_loop_step(loop, 10) >= 0);

    assert(st.clipboard_events == 1);
    assert(st.last_action == YASL_TRANSFER_FAILED);
    assert(st.surface == NULL);

    assert(yasl_shutdown() == 0);
    assert(yasl_loop_destroy(loop) == 0);
    mc_stop(mc);
}

/* A paste larger than 256 KiB reaches the application intact. */
static void test_large_paste(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surface = create_test_surface(mc);
    const char *mimes[] = {"text/plain;charset=utf-8"};
    uint32_t offer = set_clipboard_offer(mc, surface, mimes, 1);

    size_t total = 1024u * 1024u;
    char *payload = malloc(total);
    assert(payload);
    memset(payload, 'x', total);
    payload[0] = 'A';
    payload[total - 1] = 'Z';

    assert(mc_offer_feed(mc, offer, payload, total));
    assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 5000));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_OK);
    assert(ev.length == total && ev.text != NULL);
    assert(ev.text[0] == 'A' && ev.text[total - 1] == 'Z');
    assert(memcmp(ev.text, payload, total) == 0);

    free(payload);
    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Copying over a stale external offer and pasting immediately returns the local text. */
static void test_immediate_self_paste_over_stale_offer(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surface = create_test_surface(mc);
    focus_surface(mc, surface);

    const char *mimes[] = {"text/plain;charset=utf-8"};
    uint32_t stale = set_clipboard_offer(mc, surface, mimes, 1);
    assert(mc_offer_feed(mc, stale, "stale-external", 14));

    assert(yasl_clipboard_set(YASL_CLIPBOARD, "fresh-local") == 0);
    assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);

    yasl_event ev;
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_OK);
    assert(ev.length == 11 && ev.text && memcmp(ev.text, "fresh-local", 11) == 0);

    /* Once the compositor cancels our source, pasting falls back to the external offer. */
    mc_display_flush(surface);
    struct mc_seat_info seat = {0};
    assert(mc_wait_request(mc, MC_OBJ_DATA_DEVICE, MC_OP_DATA_DEVICE_SET_SELECTION, 0, 0, NULL));
    assert(mc_get_seat(mc, 0, &seat) && seat.selection_source_id != 0);
    assert(mc_send_data_source_cancelled(mc, seat.selection_source_id));
    uint32_t next = set_clipboard_offer(mc, surface, mimes, 1);
    assert(mc_offer_feed(mc, next, "other-client", 12));

    assert(yasl_clipboard_request(surface, YASL_CLIPBOARD) == 0);
    assert(mc_wait_event(&ev, YASL_EVENT_CLIPBOARD, 0));
    assert(ev.surface == surface && ev.action == YASL_TRANSFER_OK);
    assert(ev.length == 12 && ev.text && memcmp(ev.text, "other-client", 12) == 0);

    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_closed_receiver(false);
    test_closed_receiver(true);
    test_copy_text_targets();
    test_no_primary_selection();
    test_paste_validation_and_ordering();
    test_paste_during_reconnect();
    test_destroy_in_failed_paste_callback();
    test_large_paste();
    test_immediate_self_paste_over_stale_offer();
    return 0;
}
