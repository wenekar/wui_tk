#define _GNU_SOURCE
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct compose_env {
    int fd;
    char *saved_xcompose;
    char *saved_lc_all;
};

static void compose_env_setup(struct compose_env *env)
{
    static const char table[] = "<dead_acute> <e> : \"\xc3\xa9\" U00E9\n";
    const char *orig_xc = getenv("XCOMPOSEFILE");
    const char *orig_lc = getenv("LC_ALL");
    *env = (struct compose_env){
        .fd = -1,
        .saved_xcompose = orig_xc ? strdup(orig_xc) : NULL,
        .saved_lc_all = orig_lc ? strdup(orig_lc) : NULL,
    };

    /* Load a deterministic compose table via memfd so dead-key tests do not
     * depend on host locale files or user ~/.XCompose overrides. */
    env->fd = memfd_create("yasl-test-compose", MFD_CLOEXEC);
    assert(env->fd >= 0);
    size_t len = sizeof(table) - 1;
    assert(write(env->fd, table, len) == (ssize_t)len);
    assert(lseek(env->fd, 0, SEEK_SET) == 0);

    char path[64];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", env->fd);
    assert(setenv("XCOMPOSEFILE", path, 1) == 0);
    assert(setenv("LC_ALL", "C.UTF-8", 1) == 0);
}

static void compose_env_teardown(struct compose_env *env)
{
    if (env->saved_xcompose) {
        setenv("XCOMPOSEFILE", env->saved_xcompose, 1);
        free(env->saved_xcompose);
    } else {
        unsetenv("XCOMPOSEFILE");
    }
    if (env->saved_lc_all) {
        setenv("LC_ALL", env->saved_lc_all, 1);
        free(env->saved_lc_all);
    } else {
        unsetenv("LC_ALL");
    }
    if (env->fd >= 0)
        close(env->fd);
    *env = (struct compose_env){.fd = -1};
}

static uint32_t g_time_ms = 10;

static void send_key(struct mc *mc, uint32_t code, bool down)
{
    g_time_ms += 10;
    assert(mc_send_keyboard_key(
        mc, 0, mc_next_serial(mc), g_time_ms, code,
        down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED));
}

static void send_mods(struct mc *mc, uint32_t depressed, uint32_t locked)
{
    assert(mc_send_keyboard_modifiers(mc, 0, mc_next_serial(mc), depressed, 0, locked, 0));
}

static yasl_event next_input(yasl_surface *surf, enum yasl_event_type expected)
{
    yasl_event ev;
    assert(mc_wait_non_refresh(&ev, surf, expected, 0));
    return ev;
}

static void expect_no_input(yasl_surface *surf)
{
    assert(mc_display_roundtrip(surf) == 0);
    yasl_event ev;
    while (yasl_wait_event(&ev, 0) > 0)
        assert(ev.type == YASL_EVENT_REFRESH);
}

static void sync_ime_commit(struct mc *mc, yasl_surface *surf, uint64_t after_seq)
{
    assert(mc_display_roundtrip(surf) == 0);
    mc_display_flush(surf);
    assert(mc_wait_request(mc, MC_OBJ_TEXT_INPUT, MC_OP_TEXT_INPUT_COMMIT,
                           after_seq, MC_DEFAULT_TIMEOUT_MS, NULL));
}

static void expect_no_text(yasl_surface *surf)
{
    assert(mc_display_roundtrip(surf) == 0);
    yasl_event ev;
    while (yasl_wait_event(&ev, 0) > 0)
        assert(ev.type != YASL_EVENT_TEXT);
}

static void check_keypad_num_lock(struct mc *mc, yasl_surface *surf)
{
    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "us", NULL, NULL));
    uint32_t num_mask = mc_seat_mod_mask(mc, 0, "NumLock");
    assert(num_mask != 0);

    send_mods(mc, 0, 0);
    send_key(mc, KEY_KP4, true);
    yasl_event ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_PRESS && ev.key.key == YASL_KEY_KP_4);
    assert(ev.key.codepoint == 0 && ev.mods == 0);
    assert(ev.key.text_input == YASL_KEY_TEXT_NONE);
    expect_no_input(surf);
    send_key(mc, KEY_KP4, false);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_RELEASE);

    send_mods(mc, 0, num_mask);
    send_key(mc, KEY_KP4, true);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_PRESS && ev.key.key == YASL_KEY_KP_4);
    assert(ev.key.codepoint == '4' && ev.mods == YASL_MOD_NUM_LOCK);
    assert(ev.key.text_input == YASL_KEY_TEXT_COMMIT && ev.key.text_id != 0);
    uint64_t key_id = ev.key.text_id;
    yasl_event text = next_input(surf, YASL_EVENT_TEXT);
    assert(text.ime.key_id == key_id && strcmp(text.text, "4") == 0);
    send_key(mc, KEY_KP4, false);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_RELEASE);
}

static void check_ctrl_altgr_label(struct mc *mc, yasl_surface *surf)
{
    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "tr", NULL, NULL));
    uint32_t ctrl_mask = mc_seat_mod_mask(mc, 0, "Control");
    uint32_t mod5_mask = mc_seat_mod_mask(mc, 0, "Mod5");
    assert(ctrl_mask != 0 && mod5_mask != 0);

    send_mods(mc, ctrl_mask | mod5_mask, 0);
    send_key(mc, KEY_9, true);
    yasl_event ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_PRESS && ev.key.key == YASL_KEY_9);
    assert(ev.mods == YASL_MOD_CTRL && ev.key.codepoint == ']');
    assert(ev.key.text_input == YASL_KEY_TEXT_NONE);
    expect_no_input(surf);
    send_key(mc, KEY_9, false);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_RELEASE);
}

static void check_iso_level3_shift(struct mc *mc, yasl_surface *surf)
{
    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "tr", NULL, NULL));
    uint32_t mod5_mask = mc_seat_mod_mask(mc, 0, "Mod5");
    assert(mod5_mask != 0);

    send_mods(mc, 0, 0);
    send_key(mc, KEY_RIGHTALT, true);
    yasl_event ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_PRESS && ev.key.key == YASL_KEY_ISO_LEVEL3_SHIFT);
    assert((ev.mods & YASL_MOD_ALT) == 0 && ev.mods == 0);
    assert(ev.key.codepoint == 0 && ev.key.text_input == YASL_KEY_TEXT_NONE);
    expect_no_input(surf);

    send_mods(mc, mod5_mask, 0);
    send_key(mc, KEY_RIGHTALT, false);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_RELEASE && ev.key.key == YASL_KEY_ISO_LEVEL3_SHIFT);
    assert((ev.mods & YASL_MOD_ALT) == 0 && ev.mods == 0);
}

static void check_dead_key_cancel(struct mc *mc, yasl_surface *surf)
{
    static const uint32_t cancel_keys[] = { KEY_BACKSPACE, KEY_ESC };
    static const enum yasl_key cancel_names[] = { YASL_KEY_BACKSPACE, YASL_KEY_ESCAPE };

    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "us", "intl", NULL));
    send_mods(mc, 0, 0);
    for (size_t i = 0; i < sizeof(cancel_keys) / sizeof(cancel_keys[0]); i++) {
        send_key(mc, KEY_APOSTROPHE, true);
        yasl_event ev = next_input(surf, YASL_EVENT_KEY);
        assert(ev.key.text_input == YASL_KEY_TEXT_COMPOSITION);
        ev = next_input(surf, YASL_EVENT_COMPOSITION);
        assert(strcmp(ev.text, "\xc2\xb4") == 0);
        send_key(mc, KEY_APOSTROPHE, false);
        ev = next_input(surf, YASL_EVENT_KEY);
        assert(ev.action == YASL_KEY_RELEASE && ev.key.text_input == YASL_KEY_TEXT_COMPOSITION);

        send_key(mc, cancel_keys[i], true);
        ev = next_input(surf, YASL_EVENT_KEY);
        assert(ev.action == YASL_KEY_PRESS && ev.key.key == cancel_names[i]);
        assert(ev.key.text_input == YASL_KEY_TEXT_COMPOSITION && ev.key.text_id == 0);
        expect_no_text(surf);

        send_key(mc, cancel_keys[i], false);
        ev = next_input(surf, YASL_EVENT_KEY);
        assert(ev.action == YASL_KEY_RELEASE && ev.key.text_input == YASL_KEY_TEXT_COMPOSITION);
        expect_no_text(surf);
    }
}

int main(void)
{
    struct compose_env cenv;
    compose_env_setup(&cenv);

    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = yasl_surface_create(&(struct yasl_surface_options){
        .title = "keyboard",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    });
    assert(surf != NULL);

    struct mc_seat_info seat;
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_KEYBOARD | MC_SEAT_HAS_TEXT_INPUT,
                        MC_DEFAULT_TIMEOUT_MS, &seat));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);
    mc_drain_events(NULL, 0, 0);

    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "us", NULL, NULL));
    assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), surf_id, NULL, 0));

    send_key(mc, KEY_A, true);
    yasl_event ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_PRESS);
    assert(ev.key.key == YASL_KEY_A && ev.key.native_code == KEY_A);
    assert(ev.key.codepoint == 'a' && ev.key.shifted == 'A' && ev.mods == 0);
    assert(ev.key.text_input == YASL_KEY_TEXT_COMMIT && ev.key.text_id != 0);
    assert(ev.key.consumed_mods == 0);
    uint64_t key_id = ev.key.text_id;
    yasl_event text = next_input(surf, YASL_EVENT_TEXT);
    assert(text.ime.key_id == key_id && text.length == 1 && strcmp(text.text, "a") == 0);

    uint32_t shift_mask = mc_seat_mod_mask(mc, 0, "Shift");
    assert(shift_mask != 0);
    send_mods(mc, shift_mask, 0);
    send_key(mc, KEY_A, false);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.key.key == YASL_KEY_A && ev.action == YASL_KEY_RELEASE);
    assert(ev.mods == YASL_MOD_SHIFT && ev.key.text_id == 0);
    assert(ev.key.text_input == YASL_KEY_TEXT_COMMIT && ev.key.consumed_mods == 0);
    expect_no_input(surf);

    send_key(mc, KEY_A, true);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_PRESS && ev.mods == YASL_MOD_SHIFT);
    assert(ev.key.text_input == YASL_KEY_TEXT_COMMIT && ev.key.text_id != 0);
    assert(ev.key.text_id != key_id);
    key_id = ev.key.text_id;
    text = next_input(surf, YASL_EVENT_TEXT);
    assert(text.ime.key_id == key_id && strcmp(text.text, "A") == 0);
    send_key(mc, KEY_A, false);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_RELEASE);

    uint32_t caps_mask = mc_seat_mod_mask(mc, 0, "Lock");
    assert(caps_mask != 0);
    send_mods(mc, 0, caps_mask);
    send_key(mc, KEY_A, true);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.mods == YASL_MOD_CAPS);
    assert(ev.key.text_input == YASL_KEY_TEXT_COMMIT && ev.key.text_id != 0);
    key_id = ev.key.text_id;
    text = next_input(surf, YASL_EVENT_TEXT);
    assert(text.ime.key_id == key_id && strcmp(text.text, "A") == 0);
    send_key(mc, KEY_A, false);
    (void)next_input(surf, YASL_EVENT_KEY);

    static const struct {
        const char *name;
        unsigned mod;
    } shortcuts[] = {
        {"Control", YASL_MOD_CTRL},
        {"Mod1", YASL_MOD_ALT},
        {"Mod4", YASL_MOD_SUPER},
    };
    for (size_t i = 0; i < sizeof(shortcuts) / sizeof(shortcuts[0]); i++) {
        uint32_t mask = mc_seat_mod_mask(mc, 0, shortcuts[i].name);
        assert(mask != 0);
        send_mods(mc, mask, 0);
        send_key(mc, KEY_A, true);
        ev = next_input(surf, YASL_EVENT_KEY);
        assert(ev.mods == shortcuts[i].mod);
        assert(ev.key.text_input == YASL_KEY_TEXT_NONE && ev.key.text_id == 0);
        expect_no_input(surf);
        send_key(mc, KEY_A, false);
        ev = next_input(surf, YASL_EVENT_KEY);
        assert(ev.action == YASL_KEY_RELEASE && ev.key.text_input == YASL_KEY_TEXT_NONE);
    }

    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "fr", NULL, NULL));
    send_mods(mc, 0, 0);
    send_key(mc, KEY_A, true);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.key.key == YASL_KEY_A && ev.key.codepoint == 'q' && ev.key.shifted == 'Q');
    assert(ev.key.text_input == YASL_KEY_TEXT_COMMIT && ev.key.text_id != 0);
    key_id = ev.key.text_id;
    text = next_input(surf, YASL_EVENT_TEXT);
    assert(text.ime.key_id == key_id && strcmp(text.text, "q") == 0);
    send_key(mc, KEY_A, false);
    (void)next_input(surf, YASL_EVENT_KEY);

    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "de", NULL, NULL));
    uint32_t mod5_mask = mc_seat_mod_mask(mc, 0, "Mod5");
    assert(mod5_mask != 0);
    send_mods(mc, mod5_mask, 0);
    send_key(mc, KEY_E, true);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.key.key == YASL_KEY_E && ev.key.text_input == YASL_KEY_TEXT_COMMIT);
    assert(ev.key.text_id != 0 && ev.key.consumed_mods == 0);
    key_id = ev.key.text_id;
    text = next_input(surf, YASL_EVENT_TEXT);
    assert(text.ime.key_id == key_id && strcmp(text.text, "\xe2\x82\xac") == 0);
    send_key(mc, KEY_E, false);
    (void)next_input(surf, YASL_EVENT_KEY);

    static const char alt_consumed_keymap[] =
        "xkb_keymap {\n"
        "  xkb_keycodes \"test\" {\n"
        "    minimum = 8; maximum = 255;\n"
        "    <AD03> = 26;\n"
        "  };\n"
        "  xkb_types \"test\" {\n"
        "    type \"ALT_LEVEL\" {\n"
        "      modifiers = Mod1;\n"
        "      map[Mod1] = Level2;\n"
        "      level_name[Level1] = \"Base\";\n"
        "      level_name[Level2] = \"Alt\";\n"
        "    };\n"
        "  };\n"
        "  xkb_compatibility \"test\" {\n"
        "    interpret Any+AnyOf(all) { action = SetMods(modifiers=modMapMods); };\n"
        "  };\n"
        "  xkb_symbols \"test\" {\n"
        "    name[Group1] = \"Test\";\n"
        "    key <AD03> { type = \"ALT_LEVEL\", [ e, EuroSign ] };\n"
        "  };\n"
        "};\n";
    assert(mc_send_keyboard_keymap_str(mc, 0, alt_consumed_keymap));
    uint32_t alt_mask = mc_seat_mod_mask(mc, 0, "Mod1");
    assert(alt_mask != 0);
    send_mods(mc, alt_mask, 0);
    send_key(mc, KEY_E, true);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.key.key == YASL_KEY_E && ev.mods == YASL_MOD_ALT);
    assert(ev.key.text_input == YASL_KEY_TEXT_COMMIT);
    assert(ev.key.consumed_mods == YASL_MOD_ALT && ev.key.text_id != 0);
    key_id = ev.key.text_id;
    text = next_input(surf, YASL_EVENT_TEXT);
    assert(text.ime.key_id == key_id && strcmp(text.text, "\xe2\x82\xac") == 0);
    send_key(mc, KEY_E, false);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_RELEASE && ev.key.text_input == YASL_KEY_TEXT_COMMIT);
    assert(ev.key.consumed_mods == YASL_MOD_ALT && ev.key.text_id == 0);

    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "us", "intl", NULL));
    send_mods(mc, 0, 0);
    send_key(mc, KEY_APOSTROPHE, true);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_PRESS);
    assert(ev.key.text_input == YASL_KEY_TEXT_COMPOSITION && ev.key.text_id == 0);
    ev = next_input(surf, YASL_EVENT_COMPOSITION);
    assert(ev.length == 2 && strcmp(ev.text, "\xc2\xb4") == 0);
    assert(ev.ime.begin == ev.length && ev.ime.end == ev.length);
    send_key(mc, KEY_APOSTROPHE, false);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_RELEASE && ev.key.text_input == YASL_KEY_TEXT_COMPOSITION);

    assert(mc_send_keyboard_repeat_info(mc, 0, 50, 10));
    send_key(mc, KEY_E, true);
    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_PRESS && ev.key.text_input == YASL_KEY_TEXT_COMMIT);
    assert(ev.key.text_id != 0);
    key_id = ev.key.text_id;
    text = next_input(surf, YASL_EVENT_TEXT);
    assert(text.ime.key_id == key_id && strcmp(text.text, "\xc3\xa9") == 0);
    ev = next_input(surf, YASL_EVENT_COMPOSITION);
    assert(ev.length == 0 && strcmp(ev.text, "") == 0);

    ev = next_input(surf, YASL_EVENT_KEY);
    assert(ev.action == YASL_KEY_REPEAT && ev.key.key == YASL_KEY_E);
    assert(ev.key.text_input == YASL_KEY_TEXT_COMMIT);
    assert(ev.key.text_id != 0 && ev.key.text_id != key_id);
    key_id = ev.key.text_id;
    text = next_input(surf, YASL_EVENT_TEXT);
    assert(text.ime.key_id == key_id && strcmp(text.text, "e") == 0);

    assert(mc_send_keyboard_repeat_info(mc, 0, 0, 0));
    send_key(mc, KEY_E, false);
    for (;;) {
        assert(yasl_wait_event(&ev, MC_DEFAULT_TIMEOUT_MS) == 1);
        if (ev.type == YASL_EVENT_KEY && ev.action == YASL_KEY_RELEASE) {
            assert(ev.key.key == YASL_KEY_E);
            break;
        }
        assert(ev.type == YASL_EVENT_KEY || ev.type == YASL_EVENT_TEXT ||
               ev.type == YASL_EVENT_REFRESH);
    }
    expect_no_input(surf);

    send_key(mc, KEY_APOSTROPHE, true);
    (void)next_input(surf, YASL_EVENT_KEY);
    ev = next_input(surf, YASL_EVENT_COMPOSITION);
    assert(strcmp(ev.text, "\xc2\xb4") == 0);
    assert(mc_send_keyboard_leave(mc, 0, mc_next_serial(mc), surf_id));
    ev = next_input(surf, YASL_EVENT_COMPOSITION);
    assert(ev.length == 0 && strcmp(ev.text, "") == 0);
    (void)next_input(surf, YASL_EVENT_INPUT_RESET);

    assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), surf_id, NULL, 0));
    send_key(mc, KEY_E, true);
    (void)next_input(surf, YASL_EVENT_KEY);
    text = next_input(surf, YASL_EVENT_TEXT);
    assert(strcmp(text.text, "e") == 0);
    send_key(mc, KEY_E, false);
    (void)next_input(surf, YASL_EVENT_KEY);

    assert(yasl_has_feature(YASL_FEATURE_TEXT_INPUT));
    const char *surrounding = "hello world";
    struct yasl_text_input ti = {
        .purpose = YASL_TEXT_NORMAL,
        .text = surrounding,
        .length = strlen(surrounding),
        .selection_begin = 5,
        .selection_end = 5,
        .revision = 42,
        .caret_x = 12.0,
        .caret_y = 24.0,
        .caret_width = 2.0,
        .caret_height = 18.0,
    };
    assert(yasl_surface_set_text_input(surf, &ti) == 0);
    uint64_t seq = mc_req_seq(mc);
    assert(mc_send_text_input_enter(mc, 0, surf_id));
    sync_ime_commit(mc, surf, seq);

    assert(mc_get_seat(mc, 0, &seat));
    assert(seat.ime_enabled);
    assert(seat.ime_enable_count == 1 && seat.ime_commit_count == 1);
    assert(strcmp(seat.ime_surrounding, "hello world") == 0);
    assert(seat.ime_cursor == 5 && seat.ime_anchor == 5);
    assert(seat.ime_rect_x == 12 && seat.ime_rect_y == 24);
    assert(seat.ime_rect_w == 2 && seat.ime_rect_h == 18);

    send_key(mc, KEY_APOSTROPHE, true);
    (void)next_input(surf, YASL_EVENT_KEY);
    ev = next_input(surf, YASL_EVENT_COMPOSITION);
    assert(strcmp(ev.text, "\xc2\xb4") == 0);
    send_key(mc, KEY_APOSTROPHE, false);
    (void)next_input(surf, YASL_EVENT_KEY);

    assert(mc_send_text_input_commit_string(mc, 0, "\xe5\xad\x97"));
    assert(mc_send_text_input_done(mc, 0, 0));
    ev = next_input(surf, YASL_EVENT_COMPOSITION);
    assert(ev.length == 0 && strcmp(ev.text, "") == 0);
    text = next_input(surf, YASL_EVENT_TEXT);
    assert(text.ime.key_id == 0 && strcmp(text.text, "\xe5\xad\x97") == 0);

    send_key(mc, KEY_E, true);
    (void)next_input(surf, YASL_EVENT_KEY);
    text = next_input(surf, YASL_EVENT_TEXT);
    assert(strcmp(text.text, "e") == 0);
    send_key(mc, KEY_E, false);
    (void)next_input(surf, YASL_EVENT_KEY);

    assert(mc_send_text_input_preedit(mc, 0, "nihon", 2, 5));
    assert(mc_send_text_input_done(mc, 0, 1));
    ev = next_input(surf, YASL_EVENT_COMPOSITION);
    assert(ev.length == 5 && strcmp(ev.text, "nihon") == 0);
    assert(ev.ime.begin == 2 && ev.ime.end == 5 && ev.ime.revision == 42);

    assert(mc_send_text_input_delete_surrounding(mc, 0, 5, 1));
    assert(mc_send_text_input_commit_string(mc, 0, "hi "));
    assert(mc_send_text_input_preedit(mc, 0, NULL, 0, 0));
    assert(mc_send_text_input_done(mc, 0, 1));
    ev = next_input(surf, YASL_EVENT_TEXT_EDIT);
    assert(ev.length == 3 && strcmp(ev.text, "hi ") == 0);
    assert(ev.ime.begin == 0 && ev.ime.end == 6);
    assert(ev.ime.revision == 42 && ev.ime.key_id == 0);
    ev = next_input(surf, YASL_EVENT_COMPOSITION);
    assert(ev.length == 0 && strcmp(ev.text, "") == 0 && ev.ime.revision == 42);

    assert(mc_send_text_input_preedit(mc, 0, "kanji", 0, 5));
    assert(mc_send_text_input_done(mc, 0, 1));
    ev = next_input(surf, YASL_EVENT_COMPOSITION);
    assert(strcmp(ev.text, "kanji") == 0);

    seq = mc_req_seq(mc);
    assert(mc_send_text_input_leave(mc, 0, surf_id));
    ev = next_input(surf, YASL_EVENT_COMPOSITION);
    assert(ev.length == 0 && strcmp(ev.text, "") == 0);
    mc_display_flush(surf);
    assert(mc_wait_request(mc, MC_OBJ_TEXT_INPUT, MC_OP_TEXT_INPUT_COMMIT,
                           seq, MC_DEFAULT_TIMEOUT_MS, NULL));
    assert(mc_count_kind_requests(mc, MC_OBJ_TEXT_INPUT, MC_OP_TEXT_INPUT_DISABLE, seq) == 1);
    assert(mc_get_seat(mc, 0, &seat));
    assert(!seat.ime_enabled);

    assert(yasl_surface_set_text_input(surf, NULL) == 0);
    expect_no_input(surf);

    check_keypad_num_lock(mc, surf);
    check_ctrl_altgr_label(mc, surf);
    check_iso_level3_shift(mc, surf);
    check_dead_key_cancel(mc, surf);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
    compose_env_teardown(&cenv);
    return 0;
}
