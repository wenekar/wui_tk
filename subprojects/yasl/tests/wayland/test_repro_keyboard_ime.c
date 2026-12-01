/* Regression tests for Wayland keyboard, XKB modifier, and IME (text-input-v3)
 * findings. Each sub-case runs in a forked child with an alarm timeout so a
 * deadlock never hangs the runner and all sub-cases report independently. */
#include "platform/wayland/internal.h"
#include "common/loop.h"
#include "wire.h"

#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static void check_cond(bool cond, const char *expr, const char *file, int line)
{
    if (!cond) {
        fprintf(stderr, "  ASSERT FAILED at %s:%d: %s\n", file, line, expr);
        fflush(stderr);
        _exit(2);
    }
}

#define CHECK(cond) check_cond((cond), #cond, __FILE__, __LINE__)

static size_t count_ti_requests(const struct wire_inbox *in, uint32_t ti_id, uint16_t opcode)
{
    size_t pos = 0, count = 0;
    struct wire_message m;
    while (wire_next(in, &pos, &m)) {
        if (m.object == ti_id && m.opcode == opcode)
            count++;
    }
    return count;
}

static void send_ti_done(int sock, uint32_t ti_id, uint32_t serial)
{
    uint8_t args[4];
    wire_put_u32(args, serial);
    wire_event(sock, ti_id, 5 /* done */, args, sizeof(args), -1);
}

static void send_ti_enter(int sock, uint32_t ti_id, uint32_t surf_id)
{
    uint8_t args[4];
    wire_put_u32(args, surf_id);
    wire_event(sock, ti_id, 0 /* enter */, args, sizeof(args), -1);
}

static void send_ti_commit_string(int sock, uint32_t ti_id, const char *text)
{
    uint8_t args[128];
    size_t len = wire_put_string(args, text);
    wire_event(sock, ti_id, 3 /* commit_string */, args, len, -1);
}

static void send_ti_delete_surrounding(int sock, uint32_t ti_id, uint32_t before, uint32_t after)
{
    uint8_t args[8];
    wire_put_u32(args, before);
    wire_put_u32(args + 4, after);
    wire_event(sock, ti_id, 4 /* delete_surrounding_text */, args, sizeof(args), -1);
}

/* Finding 1: ime_wait_matching permanently blocks updates when a compositor
 * sends done(1) without sending done(2) for a subsequent commit. */
static void test_ime_wait_matching_deadlock(void)
{
    int sockets[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    struct wl_display *wl = wl_display_connect_to_fd(sockets[0]);
    CHECK(wl != NULL);

    struct wayland_display display = {.wl = wl};
    display.text_input_mgr = (struct zwp_text_input_manager_v3 *)&display;
    struct seat seat = {.conn = &display};
    seat.text_input = (struct zwp_text_input_v3 *)wl_proxy_create(
        (struct wl_proxy *)wl, &zwp_text_input_v3_interface);
    CHECK(seat.text_input != NULL);
    CHECK(zwp_text_input_v3_add_listener(seat.text_input, &text_input_listener, &seat) == 0);
    uint32_t ti_id = wl_proxy_get_id((struct wl_proxy *)seat.text_input);

    struct wayland_surface w = {.conn = &display, .ime_seat = &seat};
    w.base.text_input_active = true;
    w.base.text_surrounding = "abc";
    w.base.text_length = 3;
    w.base.text_begin = 3;
    w.base.text_end = 3;
    w.base.text_revision = 1;
    w.base.text_generation = 1;
    seat.ime_focus = &w;

    /* Precondition: two commits send serial 1 and serial 2 over the wire. */
    CHECK(wayland_surface_update_text_input(&w));
    CHECK(seat.ime_serial == 1);
    wayland_surface_set_ime_caret(&w, (struct yasl_private_rect2i){10, 20, 1, 16});
    CHECK(seat.ime_serial == 2);

    wire_flush(wl);
    struct wire_inbox inbox = {0};
    wire_read(sockets[1], &inbox);
    CHECK(count_ti_requests(&inbox, ti_id, ZWP_TEXT_INPUT_V3_COMMIT) == 2);

    /* Compositor sends done(1) and omits done(2) (e.g. cursor-only commit). */
    send_ti_done(sockets[1], ti_id, 1);
    wire_pump(wl);

    /* Expected: future state updates must still commit over the wire instead of
     * remaining permanently blocked in ime_wait_matching. */
    inbox.len = 0;
    w.base.text_surrounding = "abcd";
    w.base.text_length = 4;
    w.base.text_begin = 4;
    w.base.text_end = 4;
    w.base.text_revision = 2;
    CHECK(wayland_surface_update_text_input(&w));
    wire_flush(wl);
    wire_read(sockets[1], &inbox);

    size_t commits_after = count_ti_requests(&inbox, ti_id, ZWP_TEXT_INPUT_V3_COMMIT);
    fprintf(stderr, "  ime_wait_matching=%d ime_deferred=%d commits_after=%zu\n",
            seat.ime_wait_matching, seat.ime_deferred, commits_after);
    CHECK(!seat.ime_wait_matching);
    CHECK(commits_after == 1);

    free(seat.ime_snapshots);
    wl_proxy_destroy((struct wl_proxy *)seat.text_input);
    wl_display_disconnect(wl);
    close(sockets[1]);
}

/* Finding 2: text_input_done drops delete_surrounding_text when snapshot is
 * NULL (serial mismatch or NULL text_surrounding). */
static void test_ime_delete_surrounding_dropped(void)
{
    int sockets[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    struct wl_display *wl = wl_display_connect_to_fd(sockets[0]);
    CHECK(wl != NULL);

    struct wayland_display display = {.wl = wl};
    display.text_input_mgr = (struct zwp_text_input_manager_v3 *)&display;
    struct seat seat = {.conn = &display};
    seat.text_input = (struct zwp_text_input_v3 *)wl_proxy_create(
        (struct wl_proxy *)wl, &zwp_text_input_v3_interface);
    CHECK(seat.text_input != NULL);
    CHECK(zwp_text_input_v3_add_listener(seat.text_input, &text_input_listener, &seat) == 0);
    uint32_t ti_id = wl_proxy_get_id((struct wl_proxy *)seat.text_input);

    struct wayland_surface w = {.conn = &display, .ime_seat = &seat};
    w.base.text_input_active = true;
    w.base.text_surrounding = "hello";
    w.base.text_length = 5;
    w.base.text_begin = 5;
    w.base.text_end = 5;
    w.base.text_revision = 1;
    w.base.text_generation = 1;
    seat.ime_focus = &w;

    /* Commit serial 1 records snapshot slot 1; serial 0 has no snapshot. */
    CHECK(wayland_surface_update_text_input(&w));
    CHECK(seat.ime_serial == 1);

    send_ti_delete_surrounding(sockets[1], ti_id, 2, 0);
    send_ti_commit_string(sockets[1], ti_id, "!");
    send_ti_done(sockets[1], ti_id, 0);
    wire_pump(wl);

    struct yasl_private_event ev = {0};
    CHECK(input_queue_pop(&w.input, &ev));
    fprintf(stderr, "  event_type=%d (TEXT=%d TEXT_EDIT=%d)\n",
            ev.type, YASL_PRIVATE_EVENT_TEXT, YASL_PRIVATE_EVENT_TEXT_EDIT);
    CHECK(ev.type == YASL_PRIVATE_EVENT_TEXT_EDIT);
    CHECK(ev.text_edit.begin == 3 && ev.text_edit.end == 5);
    CHECK(strcmp(ev.text_edit.data, "!") == 0);

    input_queue_clear(&w.input);
    free(seat.ime_snapshots);
    wl_proxy_destroy((struct wl_proxy *)seat.text_input);
    wl_display_disconnect(wl);
    close(sockets[1]);
}

/* Finding 2b: text_input_done drops delete_surrounding_text when
 * w->base.text_surrounding == NULL even on a matching serial. */
static void test_ime_delete_surrounding_null_text(void)
{
    int sockets[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    struct wl_display *wl = wl_display_connect_to_fd(sockets[0]);
    CHECK(wl != NULL);

    struct wayland_display display = {.wl = wl};
    display.text_input_mgr = (struct zwp_text_input_manager_v3 *)&display;
    struct seat seat = {.conn = &display};
    seat.text_input = (struct zwp_text_input_v3 *)wl_proxy_create(
        (struct wl_proxy *)wl, &zwp_text_input_v3_interface);
    CHECK(seat.text_input != NULL);
    CHECK(zwp_text_input_v3_add_listener(seat.text_input, &text_input_listener, &seat) == 0);
    uint32_t ti_id = wl_proxy_get_id((struct wl_proxy *)seat.text_input);

    struct wayland_surface w = {.conn = &display, .ime_seat = &seat};
    w.base.text_input_active = true;
    w.base.text_surrounding = NULL;
    w.base.text_revision = 1;
    w.base.text_generation = 1;
    seat.ime_focus = &w;

    CHECK(wayland_surface_update_text_input(&w));
    CHECK(seat.ime_serial == 1);

    send_ti_delete_surrounding(sockets[1], ti_id, 2, 0);
    send_ti_commit_string(sockets[1], ti_id, "!");
    send_ti_done(sockets[1], ti_id, 1);
    wire_pump(wl);

    struct yasl_private_event ev = {0};
    CHECK(input_queue_pop(&w.input, &ev));
    fprintf(stderr, "  null text_surrounding: event_type=%d (TEXT=%d TEXT_EDIT=%d)\n",
            ev.type, YASL_PRIVATE_EVENT_TEXT, YASL_PRIVATE_EVENT_TEXT_EDIT);
    CHECK(ev.type == YASL_PRIVATE_EVENT_TEXT_EDIT);

    input_queue_clear(&w.input);
    free(seat.ime_snapshots);
    wl_proxy_destroy((struct wl_proxy *)seat.text_input);
    wl_display_disconnect(wl);
    close(sockets[1]);
}

/* Finding 3: seat_forget_surface clears s->ime_enabled without sending
 * zwp_text_input_v3.disable + commit over the wire. */
static void test_seat_forget_surface_disables_ime(void)
{
    int sockets[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    struct wl_display *wl = wl_display_connect_to_fd(sockets[0]);
    CHECK(wl != NULL);

    struct wayland_display display = {.wl = wl};
    display.text_input_mgr = (struct zwp_text_input_manager_v3 *)&display;
    struct seat seat = {.conn = &display};
    seat.text_input = (struct zwp_text_input_v3 *)wl_proxy_create(
        (struct wl_proxy *)wl, &zwp_text_input_v3_interface);
    CHECK(seat.text_input != NULL);
    CHECK(zwp_text_input_v3_add_listener(seat.text_input, &text_input_listener, &seat) == 0);
    uint32_t ti_id = wl_proxy_get_id((struct wl_proxy *)seat.text_input);

    struct wayland_surface w = {.conn = &display};
    w.surface = (struct wl_surface *)wl_proxy_create(
        (struct wl_proxy *)wl, &wl_surface_interface);
    CHECK(w.surface != NULL);
    wl_surface_set_user_data(w.surface, &w);
    uint32_t surf_id = wl_proxy_get_id((struct wl_proxy *)w.surface);

    w.base.text_input_active = true;
    w.base.text_surrounding = "hi";
    w.base.text_length = 2;
    w.base.text_begin = 2;
    w.base.text_end = 2;

    /* Precondition: enter enables text_input on the wire. */
    send_ti_enter(sockets[1], ti_id, surf_id);
    wire_pump(wl);
    wire_flush(wl);
    CHECK(seat.ime_focus == &w);
    CHECK(seat.ime_enabled);

    struct wire_inbox inbox = {0};
    wire_read(sockets[1], &inbox);
    CHECK(count_ti_requests(&inbox, ti_id, ZWP_TEXT_INPUT_V3_ENABLE) == 1);
    CHECK(count_ti_requests(&inbox, ti_id, ZWP_TEXT_INPUT_V3_COMMIT) == 1);

    /* Forget surface while IME is enabled on this seat. */
    inbox.len = 0;
    seat_forget_surface(&seat, &w);
    wire_flush(wl);
    wire_read(sockets[1], &inbox);

    CHECK(seat.ime_focus == NULL);
    CHECK(!seat.ime_enabled);
    size_t disables = count_ti_requests(&inbox, ti_id, ZWP_TEXT_INPUT_V3_DISABLE);
    size_t commits = count_ti_requests(&inbox, ti_id, ZWP_TEXT_INPUT_V3_COMMIT);
    fprintf(stderr, "  after seat_forget_surface: disables=%zu commits=%zu\n",
            disables, commits);
    CHECK(disables == 1);
    CHECK(commits == 1);

    free(seat.ime_snapshots);
    wl_proxy_destroy((struct wl_proxy *)w.surface);
    wl_proxy_destroy((struct wl_proxy *)seat.text_input);
    wl_display_disconnect(wl);
    close(sockets[1]);
}

static void load_xkb_keymap_from_string(struct seat *s, const char *str)
{
    size_t len = strlen(str);
    int fd = memfd_create("repro-keymap", MFD_CLOEXEC);
    CHECK(fd >= 0);
    CHECK(write(fd, str, len) == (ssize_t)len);
    keyboard_listener.keymap(s, NULL, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)len);
    CHECK(s->xkb_keymap != NULL && s->xkb_state != NULL);
}

/* Finding 4a: resolve_input_mod_masks only probes real modifiers 0..7, dropping
 * modifiers at index >= 8 (Hyper and ScrollLock in the standard "us" keymap). */
static void test_xkb_virtual_modifiers(void)
{
    struct wayland_display d = {.base.ops = &yasl_private_wayland_backend};
    d.xkb_ctx = xkb_context_new(0);
    CHECK(d.xkb_ctx != NULL);

    struct wayland_surface w = {.base.display = &d.base, .conn = &d};
    struct seat s = {.conn = &d, .keyboard_focus = &w, .repeat_fd = -1,
                     .compose_attempted = true};

    struct xkb_rule_names names = {.layout = "us"};
    struct xkb_keymap *km = xkb_keymap_new_from_names(d.xkb_ctx, &names, 0);
    CHECK(km != NULL);
    char *km_str = xkb_keymap_get_as_string(km, XKB_KEYMAP_FORMAT_TEXT_V1);
    CHECK(km_str != NULL);
    load_xkb_keymap_from_string(&s, km_str);
    free(km_str);
    xkb_keymap_unref(km);

    xkb_mod_index_t hyper_idx = xkb_keymap_mod_get_index(s.xkb_keymap, "Hyper");
    xkb_mod_index_t scroll_idx = xkb_keymap_mod_get_index(s.xkb_keymap, "ScrollLock");
    CHECK(hyper_idx != XKB_MOD_INVALID && hyper_idx >= 8);
    CHECK(scroll_idx != XKB_MOD_INVALID && scroll_idx >= 8);

    /* Case 4a: Hyper and ScrollLock at index >= 8 in the standard "us" keymap. */
    xkb_mod_mask_t hyper_mask = xkb_keymap_mod_get_mask(s.xkb_keymap, "Hyper");
    xkb_mod_mask_t scroll_mask = xkb_keymap_mod_get_mask(s.xkb_keymap, "ScrollLock");
    CHECK(hyper_mask != 0 && scroll_mask != 0);
    keyboard_listener.modifiers(&s, NULL, 1, hyper_mask, 0, scroll_mask, 0);
    CHECK(xkb_state_mod_name_is_active(s.xkb_state, "Hyper", XKB_STATE_MODS_EFFECTIVE) > 0);
    CHECK(xkb_state_mod_name_is_active(s.xkb_state, "ScrollLock", XKB_STATE_MODS_EFFECTIVE) > 0);
    int mods_hyper = seat_modifiers(&s);
    fprintf(stderr, "  Hyper (idx=%u mask=0x%x) + ScrollLock (idx=%u mask=0x%x) -> seat_modifiers=0x%x (expected 0x%x)\n",
            hyper_idx, hyper_mask, scroll_idx, scroll_mask, mods_hyper,
            YASL_PRIVATE_MOD_HYPER | YASL_PRIVATE_MOD_SCROLL_LOCK);
    CHECK((mods_hyper & YASL_PRIVATE_MOD_HYPER) != 0);
    CHECK((mods_hyper & YASL_PRIVATE_MOD_SCROLL_LOCK) != 0);

    xkb_state_unref(s.xkb_state);
    xkb_keymap_unref(s.xkb_keymap);
    xkb_context_unref(d.xkb_ctx);
}

/* Finding 4b: A keymap string with virtual_modifiers Meta, Hyper at indices
 * >= 8 is ignored by resolve_input_mod_masks (real < 8). */
static void test_xkb_custom_vmod_keymap(void)
{
    static const char custom_keymap[] =
        "xkb_keymap {\n"
        "  xkb_keycodes \"test\" {\n"
        "    minimum = 8; maximum = 255;\n"
        "    <AD01> = 24;\n"
        "  };\n"
        "  xkb_types \"test\" {\n"
        "    virtual_modifiers Meta=0x100, Hyper=0x200;\n"
        "    type \"ONE_LEVEL\" {\n"
        "      modifiers = none;\n"
        "      level_name[Level1] = \"Any\";\n"
        "    };\n"
        "  };\n"
        "  xkb_compatibility \"test\" {\n"
        "    virtual_modifiers Meta=0x100, Hyper=0x200;\n"
        "    interpret Any+AnyOf(all) { action = SetMods(modifiers=modMapMods); };\n"
        "  };\n"
        "  xkb_symbols \"test\" {\n"
        "    name[Group1] = \"Test\";\n"
        "    key <AD01> { [ q, Q ] };\n"
        "  };\n"
        "};\n";

    struct wayland_display d = {.base.ops = &yasl_private_wayland_backend};
    d.xkb_ctx = xkb_context_new(0);
    CHECK(d.xkb_ctx != NULL);

    struct wayland_surface w = {.base.display = &d.base, .conn = &d};
    struct seat s = {.conn = &d, .keyboard_focus = &w, .repeat_fd = -1,
                     .compose_attempted = true};

    load_xkb_keymap_from_string(&s, custom_keymap);
    xkb_mod_index_t meta_idx = xkb_keymap_mod_get_index(s.xkb_keymap, "Meta");
    xkb_mod_index_t hyper_idx = xkb_keymap_mod_get_index(s.xkb_keymap, "Hyper");
    CHECK(meta_idx != XKB_MOD_INVALID && meta_idx >= 8);
    CHECK(hyper_idx != XKB_MOD_INVALID && hyper_idx >= 8);

    xkb_mod_mask_t mask = xkb_keymap_mod_get_mask(s.xkb_keymap, "Meta") |
                          xkb_keymap_mod_get_mask(s.xkb_keymap, "Hyper");
    CHECK(mask != 0);
    keyboard_listener.modifiers(&s, NULL, 1, mask, 0, 0, 0);
    CHECK(xkb_state_mod_name_is_active(s.xkb_state, "Meta", XKB_STATE_MODS_EFFECTIVE) > 0);
    CHECK(xkb_state_mod_name_is_active(s.xkb_state, "Hyper", XKB_STATE_MODS_EFFECTIVE) > 0);

    int mods = seat_modifiers(&s);
    fprintf(stderr, "  custom vmod (Meta idx=%u Hyper idx=%u mask=0x%x) -> seat_modifiers=0x%x (expected 0x%x)\n",
            meta_idx, hyper_idx, mask, mods, YASL_PRIVATE_MOD_META | YASL_PRIVATE_MOD_HYPER);
    CHECK(mods == (YASL_PRIVATE_MOD_META | YASL_PRIVATE_MOD_HYPER));

    xkb_state_unref(s.xkb_state);
    xkb_keymap_unref(s.xkb_keymap);
    xkb_context_unref(d.xkb_ctx);
}

/* Finding 5: YASL_KEY_REPEAT on a composing dead key feeds s->compose again,
 * cancelling or prematurely ending the dead-key composition. */
static void test_dead_key_repeat_compose(void)
{
    struct wayland_display d = {.base.ops = &yasl_private_wayland_backend};
    d.loop = yasl_loop_create();
    CHECK(d.loop != NULL);
    d.xkb_ctx = xkb_context_new(0);
    CHECK(d.xkb_ctx != NULL);

    struct wayland_surface w = {.base.display = &d.base, .conn = &d};
    struct seat s = {.conn = &d, .keyboard_focus = &w, .repeat_fd = -1,
                     .compose_attempted = true};
    CHECK(keyboard_repeat_init(&s) == 0);

    const char compose[] = "<dead_acute> <e> : \"\xc3\xa9\" U00E9\n";
    struct xkb_compose_table *table = xkb_compose_table_new_from_buffer(
        d.xkb_ctx, compose, sizeof(compose) - 1, "C.UTF-8",
        XKB_COMPOSE_FORMAT_TEXT_V1, 0);
    CHECK(table != NULL);
    s.compose = xkb_compose_state_new(table, 0);
    CHECK(s.compose != NULL);
    xkb_compose_table_unref(table);

    struct xkb_rule_names names = {.layout = "us", .variant = "intl"};
    struct xkb_keymap *km = xkb_keymap_new_from_names(d.xkb_ctx, &names, 0);
    CHECK(km != NULL);
    char *km_str = xkb_keymap_get_as_string(km, XKB_KEYMAP_FORMAT_TEXT_V1);
    CHECK(km_str != NULL);
    load_xkb_keymap_from_string(&s, km_str);
    free(km_str);
    xkb_keymap_unref(km);

    keyboard_listener.repeat_info(&s, NULL, 100, 1);

    /* Press dead_acute (KEY_APOSTROPHE in us(intl)). */
    keyboard_listener.key(&s, NULL, 1, 0, KEY_APOSTROPHE, WL_KEYBOARD_KEY_STATE_PRESSED);
    struct yasl_private_event ev;
    CHECK(input_queue_pop(&w.input, &ev));
    CHECK(ev.type == YASL_PRIVATE_EVENT_KEY && ev.key.action == YASL_KEY_PRESS);
    CHECK(ev.key.text_input == YASL_KEY_TEXT_COMPOSITION);
    CHECK(input_queue_pop(&w.input, &ev));
    CHECK(ev.type == YASL_PRIVATE_EVENT_COMPOSITION && ev.composition.active);
    CHECK(xkb_compose_state_get_status(s.compose) == XKB_COMPOSE_COMPOSING);

    /* Let timerfd deliver at least one YASL_KEY_REPEAT for KEY_APOSTROPHE. */
    bool saw_repeat = false;
    for (int i = 0; i < 20 && !saw_repeat; i++) {
        CHECK(yasl_loop_step(d.loop, 20) >= 0);
        while (input_queue_pop(&w.input, &ev)) {
            if (ev.type == YASL_PRIVATE_EVENT_KEY && ev.key.action == YASL_KEY_REPEAT)
                saw_repeat = true;
        }
    }
    CHECK(saw_repeat);
    keyboard_listener.key(&s, NULL, 2, 10, KEY_APOSTROPHE, WL_KEYBOARD_KEY_STATE_RELEASED);
    input_queue_clear(&w.input);

    /* Expected: repeating the held dead key must preserve the composing state
     * so pressing 'e' next still commits "é". */
    enum xkb_compose_status status_after_repeat = xkb_compose_state_get_status(s.compose);
    fprintf(stderr, "  compose status after dead-key repeat=%d (COMPOSING=%d CANCELLED=%d)\n",
            status_after_repeat, XKB_COMPOSE_COMPOSING, XKB_COMPOSE_CANCELLED);
    CHECK(status_after_repeat == XKB_COMPOSE_COMPOSING);

    keyboard_listener.key(&s, NULL, 3, 20, KEY_E, WL_KEYBOARD_KEY_STATE_PRESSED);
    CHECK(input_queue_pop(&w.input, &ev) && ev.type == YASL_PRIVATE_EVENT_KEY);
    CHECK(input_queue_pop(&w.input, &ev) && ev.type == YASL_PRIVATE_EVENT_TEXT);
    CHECK(strcmp(ev.text.data, "\xc3\xa9") == 0);

    keyboard_repeat_stop(&s);
    yasl_loop_del_fd(d.loop, s.repeat_watch);
    close(s.repeat_fd);
    input_queue_clear(&w.input);
    xkb_compose_state_unref(s.compose);
    xkb_state_unref(s.xkb_state);
    xkb_keymap_unref(s.xkb_keymap);
    xkb_context_unref(d.xkb_ctx);
    yasl_loop_destroy(d.loop);
}

static int run_subcase(const char *name, void (*fn)(void))
{
    printf("RUN  %s\n", name);
    fflush(stdout);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        alarm(2);
        fn();
        _exit(0);
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        printf("PASS %s\n", name);
        return 0;
    }
    if (WIFSIGNALED(status)) {
        printf("FAIL %s (signal %d)\n", name, WTERMSIG(status));
        return 1;
    }
    printf("FAIL %s (exit %d)\n", name, WEXITSTATUS(status));
    return 1;
}

int main(void)
{
    int failures = 0;
    failures += run_subcase("1_ime_wait_matching_deadlock", test_ime_wait_matching_deadlock);
    failures += run_subcase("2a_ime_delete_surrounding_serial_mismatch", test_ime_delete_surrounding_dropped);
    failures += run_subcase("2b_ime_delete_surrounding_null_text", test_ime_delete_surrounding_null_text);
    failures += run_subcase("3_seat_forget_surface_disables_ime", test_seat_forget_surface_disables_ime);
    failures += run_subcase("4a_xkb_hyper_idx_ge_8", test_xkb_virtual_modifiers);
    failures += run_subcase("4b_xkb_custom_vmod_keymap", test_xkb_custom_vmod_keymap);
    failures += run_subcase("5_dead_key_repeat_compose", test_dead_key_repeat_compose);
    printf("SUMMARY: %d/7 subcases failed\n", failures);
    return failures ? 1 : 0;
}
