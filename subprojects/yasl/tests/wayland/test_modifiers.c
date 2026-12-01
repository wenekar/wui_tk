/* Verify that one XKB keyboard state produces identical modifier masks on both
 * key and pointer events, including virtual modifiers and shared real-bit masking. */
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <linux/input-event-codes.h>

static uint32_t g_time_ms = 10;

static yasl_event wait_event_action(yasl_surface *surf, enum yasl_event_type type,
                                    unsigned action)
{
    yasl_event ev;
    for (;;) {
        assert(yasl_wait_event(&ev, MC_DEFAULT_TIMEOUT_MS) == 1);
        if (ev.surface == surf && ev.type == type && ev.action == action)
            return ev;
    }
}

static void expect_mods(struct mc *mc, yasl_surface *surf, uint32_t keycode,
                        uint32_t depressed, uint32_t locked, unsigned expected)
{
    assert(mc_send_keyboard_modifiers(mc, 0, mc_next_serial(mc), depressed, 0, locked, 0));

    g_time_ms += 10;
    assert(mc_send_keyboard_key(mc, 0, mc_next_serial(mc), g_time_ms, keycode,
                                WL_KEYBOARD_KEY_STATE_PRESSED));
    yasl_event key_ev = wait_event_action(surf, YASL_EVENT_KEY, YASL_KEY_PRESS);

    g_time_ms += 10;
    assert(mc_send_keyboard_key(mc, 0, mc_next_serial(mc), g_time_ms, keycode,
                                WL_KEYBOARD_KEY_STATE_RELEASED));
    (void)wait_event_action(surf, YASL_EVENT_KEY, YASL_KEY_RELEASE);

    g_time_ms += 10;
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), g_time_ms, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_frame(mc, 0));
    yasl_event ptr_ev = wait_event_action(surf, YASL_EVENT_POINTER, YASL_POINTER_DOWN);

    g_time_ms += 10;
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), g_time_ms, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_RELEASED));
    assert(mc_send_pointer_frame(mc, 0));
    (void)wait_event_action(surf, YASL_EVENT_POINTER, YASL_POINTER_UP);

    assert(key_ev.mods == expected);
    assert(ptr_ev.mods == expected);
}

static void test_rmlvo_keymap(struct mc *mc, yasl_surface *surf, const char *options)
{
    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "us", NULL, options));

    uint32_t shift = mc_seat_mod_mask(mc, 0, "Shift");
    uint32_t ctrl = mc_seat_mod_mask(mc, 0, "Control");
    uint32_t alt = mc_seat_mod_mask(mc, 0, "Mod1");
    uint32_t super = mc_seat_mod_mask(mc, 0, "Mod4");
    uint32_t caps = mc_seat_mod_mask(mc, 0, "Lock");
    uint32_t num = mc_seat_mod_mask(mc, 0, "NumLock");
    uint32_t scroll = mc_seat_mod_mask(mc, 0, "ScrollLock");
    uint32_t hyper = mc_seat_mod_mask(mc, 0, "Hyper");
    assert(shift && ctrl && alt && super && caps && num && scroll);

    expect_mods(mc, surf, KEY_A, 0, 0, 0);
    expect_mods(mc, surf, KEY_A, shift, 0, YASL_MOD_SHIFT);
    expect_mods(mc, surf, KEY_A, ctrl, 0, YASL_MOD_CTRL);
    expect_mods(mc, surf, KEY_A, alt, 0, YASL_MOD_ALT);
    expect_mods(mc, surf, KEY_A, super, 0, YASL_MOD_SUPER);
    expect_mods(mc, surf, KEY_A, 0, caps, YASL_MOD_CAPS);
    expect_mods(mc, surf, KEY_A, 0, num, YASL_MOD_NUM_LOCK);
    expect_mods(mc, surf, KEY_A, 0, scroll, YASL_MOD_SCROLL_LOCK);
    expect_mods(mc, surf, KEY_A, ctrl | alt, 0, YASL_MOD_CTRL | YASL_MOD_ALT);
    expect_mods(mc, surf, KEY_A, alt | super, 0, YASL_MOD_ALT | YASL_MOD_SUPER);

    /* xkeyboard-config maps Hyper to an independent bit on some layouts and to
     * Mod4 on older releases; test standalone Hyper when it does not alias Mod4. */
    uint32_t known = shift | ctrl | alt | super | caps | num | scroll;
    if (hyper != 0 && (hyper & known) == 0)
        expect_mods(mc, surf, KEY_A, hyper, 0, YASL_MOD_HYPER);
}

static void test_shared_real_bits(struct mc *mc, yasl_surface *surf)
{
    static const char shared_keymap[] =
        "xkb_keymap {\n"
        "  xkb_keycodes \"test\" {\n"
        "    minimum = 8; maximum = 255;\n"
        "    <AC01> = 38;\n"
        "  };\n"
        "  xkb_types \"test\" {\n"
        "    virtual_modifiers Meta=Mod1, Hyper=Mod4;\n"
        "    type \"ONE_LEVEL\" {\n"
        "      modifiers = none;\n"
        "      level_name[Level1] = \"Any\";\n"
        "    };\n"
        "  };\n"
        "  xkb_compatibility \"test\" {\n"
        "    virtual_modifiers Meta=Mod1, Hyper=Mod4;\n"
        "    interpret Any+AnyOf(all) { action = SetMods(modifiers=modMapMods); };\n"
        "  };\n"
        "  xkb_symbols \"test\" {\n"
        "    name[Group1] = \"Test\";\n"
        "    key <AC01> { [ a, A ] };\n"
        "  };\n"
        "};\n";
    assert(mc_send_keyboard_keymap_str(mc, 0, shared_keymap));

    uint32_t alt = mc_seat_mod_mask(mc, 0, "Mod1");
    uint32_t super = mc_seat_mod_mask(mc, 0, "Mod4");
    assert(alt != 0 && super != 0);
    assert(mc_seat_mod_mask(mc, 0, "Meta") == alt);
    assert(mc_seat_mod_mask(mc, 0, "Hyper") == super);

    expect_mods(mc, surf, KEY_A, alt, 0, YASL_MOD_ALT);
    expect_mods(mc, surf, KEY_A, super, 0, YASL_MOD_SUPER);
    expect_mods(mc, surf, KEY_A, alt | super, 0, YASL_MOD_ALT | YASL_MOD_SUPER);
}

static void test_independent_vmods(struct mc *mc, yasl_surface *surf)
{
    static const char vmod_keymap[] =
        "xkb_keymap {\n"
        "  xkb_keycodes \"test\" {\n"
        "    minimum = 8; maximum = 255;\n"
        "    <AC01> = 38;\n"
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
        "    key <AC01> { [ a, A ] };\n"
        "  };\n"
        "};\n";
    assert(mc_send_keyboard_keymap_str(mc, 0, vmod_keymap));

    uint32_t meta = mc_seat_mod_mask(mc, 0, "Meta");
    uint32_t hyper = mc_seat_mod_mask(mc, 0, "Hyper");
    assert(meta == 0x100u && hyper == 0x200u);

    expect_mods(mc, surf, KEY_A, 0, 0, 0);
    expect_mods(mc, surf, KEY_A, meta, 0, YASL_MOD_META);
    expect_mods(mc, surf, KEY_A, hyper, 0, YASL_MOD_HYPER);
    expect_mods(mc, surf, KEY_A, meta | hyper, 0, YASL_MOD_META | YASL_MOD_HYPER);
}

int main(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf = yasl_surface_create(&(struct yasl_surface_options){
        .title = "modifiers",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    });
    assert(surf != NULL);

    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_KEYBOARD | MC_SEAT_HAS_POINTER,
                        MC_DEFAULT_TIMEOUT_MS, NULL));
    uint32_t surf_id = mc_surface_id(surf);
    assert(surf_id != 0);
    mc_drain_events(NULL, 0, 0);

    assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), surf_id, NULL, 0));
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf_id, 10.0, 10.0));
    assert(mc_send_pointer_frame(mc, 0));
    (void)wait_event_action(surf, YASL_EVENT_POINTER, YASL_POINTER_MOVE);

    test_rmlvo_keymap(mc, surf, NULL);
    test_rmlvo_keymap(mc, surf, "altwin:meta_alt");
    test_rmlvo_keymap(mc, surf, "altwin:hyper_win");
    test_shared_real_bits(mc, surf);
    test_independent_vmods(mc, surf);

    assert(yasl_surface_destroy(surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
    return 0;
}
