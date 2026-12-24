#include <assert.h>

#include "wui_tk/host_yasl_testing.h"

static void key_test(void)
{
    wui_tk_input_key_event ev = {0};
    assert(wui_tk_yasl_ui_key_from_input(NULL).key == WUI_TK_UI_KEY_NONE);
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_NONE);

    static const struct { wui_tk_key in; wui_tk_ui_key out; } key_cases[] = {
        { WUI_TK_INPUT_KEY_RETURN, WUI_TK_UI_KEY_ENTER },
        { WUI_TK_INPUT_KEY_ESCAPE, WUI_TK_UI_KEY_ESCAPE },
        { WUI_TK_INPUT_KEY_BACKSPACE, WUI_TK_UI_KEY_BACKSPACE },
        { WUI_TK_INPUT_KEY_DELETE, WUI_TK_UI_KEY_DELETE },
        { WUI_TK_INPUT_KEY_TAB, WUI_TK_UI_KEY_TAB },
        { WUI_TK_INPUT_KEY_LEFT, WUI_TK_UI_KEY_LEFT },
        { WUI_TK_INPUT_KEY_RIGHT, WUI_TK_UI_KEY_RIGHT },
        { WUI_TK_INPUT_KEY_UP, WUI_TK_UI_KEY_UP },
        { WUI_TK_INPUT_KEY_DOWN, WUI_TK_UI_KEY_DOWN },
        { WUI_TK_INPUT_KEY_HOME, WUI_TK_UI_KEY_HOME },
        { WUI_TK_INPUT_KEY_END, WUI_TK_UI_KEY_END },
        { WUI_TK_INPUT_KEY_PAGE_UP, WUI_TK_UI_KEY_PAGE_UP },
        { WUI_TK_INPUT_KEY_PAGE_DOWN, WUI_TK_UI_KEY_PAGE_DOWN },
        { WUI_TK_INPUT_KEY_F5, WUI_TK_UI_KEY_F5 },
        { WUI_TK_INPUT_KEY_F35, WUI_TK_UI_KEY_F35 },
        { WUI_TK_INPUT_KEY_INSERT, WUI_TK_UI_KEY_INSERT },
        { WUI_TK_INPUT_KEY_KP_BEGIN, WUI_TK_UI_KEY_KP_BEGIN },
        { WUI_TK_INPUT_KEY_MEDIA_PLAY, WUI_TK_UI_KEY_MEDIA_PLAY },
        { WUI_TK_INPUT_KEY_LSUPER, WUI_TK_UI_KEY_LSUPER },
        { WUI_TK_INPUT_KEY_RALT, WUI_TK_UI_KEY_RALT },
    };
    for (size_t i = 0; i < sizeof(key_cases) / sizeof(key_cases[0]); i++) {
        ev = (wui_tk_input_key_event){ .key = key_cases[i].in };
        assert(wui_tk_yasl_ui_key_from_input(&ev).key == key_cases[i].out);
    }

    ev = (wui_tk_input_key_event){ .codepoint = 'q', .mods = WUI_TK_INPUT_MOD_SHIFT };
    wui_tk_key_event uk = wui_tk_yasl_ui_key_from_input(&ev);
    assert(uk.key == WUI_TK_UI_KEY_CHAR && uk.text == 'q' &&
           uk.mods == WUI_TK_INPUT_MOD_SHIFT);

    static const struct { wui_tk_input_action in; wui_tk_ui_key_action out; } action_cases[] = {
        { WUI_TK_INPUT_RELEASE, WUI_TK_UI_KEY_RELEASE },
        { WUI_TK_INPUT_REPEAT, WUI_TK_UI_KEY_REPEAT },
        { WUI_TK_INPUT_PRESS, WUI_TK_UI_KEY_PRESS },
    };
    for (size_t i = 0; i < sizeof(action_cases) / sizeof(action_cases[0]); i++) {
        ev = (wui_tk_input_key_event){ .key = WUI_TK_INPUT_KEY_RALT, .action = action_cases[i].in };
        uk = wui_tk_yasl_ui_key_from_input(&ev);
        assert(uk.action == action_cases[i].out && uk.native == &ev);
    }
}

static void editing_bindings_test(void)
{
    assert(wui_tk_edit_unit_for_mods(WUI_TK_UI_MOD_CTRL, WUI_TK_EDIT_BINDINGS_DEFAULT) ==
           WUI_TK_EDIT_WORD);
    assert(wui_tk_edit_unit_for_mods(WUI_TK_UI_MOD_SUPER, WUI_TK_EDIT_BINDINGS_DEFAULT) ==
           WUI_TK_EDIT_CHARACTER);
    assert(wui_tk_edit_unit_for_mods(WUI_TK_UI_MOD_ALT, WUI_TK_EDIT_BINDINGS_MACOS) ==
           WUI_TK_EDIT_WORD_END);
    assert(wui_tk_edit_unit_for_mods(
               WUI_TK_UI_MOD_SUPER | WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_SHIFT,
               WUI_TK_EDIT_BINDINGS_MACOS) == WUI_TK_EDIT_LINE);
    wui_tk_input_key_event ev = { .key = WUI_TK_INPUT_KEY_RIGHT };
#if defined(__APPLE__)
    ev.mods = WUI_TK_INPUT_MOD_ALT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).edit_unit == WUI_TK_EDIT_WORD_END);
    ev.mods = WUI_TK_INPUT_MOD_SUPER;
    assert(wui_tk_yasl_ui_key_from_input(&ev).edit_unit == WUI_TK_EDIT_LINE);
#else
    ev.mods = WUI_TK_INPUT_MOD_CTRL;
    assert(wui_tk_yasl_ui_key_from_input(&ev).edit_unit == WUI_TK_EDIT_WORD);
#endif
    ev.mods |= WUI_TK_INPUT_MOD_SHIFT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).mods == ev.mods);
    assert(wui_tk_yasl_ui_key_from_input(&ev).native == &ev);
}

static void pointer_test(void)
{
    wui_tk_input_mouse_event ev = {
        .kind = WUI_TK_PTR_SCROLL,
        .pos = { .x = 7, .y = 9 },
        .button = -1,
        .scroll_lines = -3,
        .mods = 5,
    };
    wui_tk_pointer_event p = wui_tk_yasl_ui_pointer_from_input(&ev);
    assert(p.kind == WUI_TK_POINTER_SCROLL);
    assert(p.pos.x == 7 && p.pos.y == 9);
    assert(p.scroll_lines == -3 && p.mods == 5 && p.button == (uint32_t)-1);

    ev = (wui_tk_input_mouse_event){ .kind = WUI_TK_PTR_PRESS, .button = 1, .clicks = 3u };
    p = wui_tk_yasl_ui_pointer_from_input(&ev);
    assert(p.kind == WUI_TK_POINTER_PRESS && p.button == 1 && p.clicks == 3u);
    assert(wui_tk_yasl_ui_pointer_from_input(NULL).kind == WUI_TK_POINTER_NONE);
}

/* Caps Lock changes letter keys only. Shift and Caps Lock cancel on letters. */
static void caps_lock_test(void)
{
    static const struct {
        uint32_t base, codepoint, shifted;
        unsigned mods;
        uint32_t want;
    } cases[] = {
        { '1', '1', '!', WUI_TK_INPUT_MOD_CAPS, '1' },
        { '1', '1', '!', WUI_TK_INPUT_MOD_CAPS | WUI_TK_INPUT_MOD_SHIFT, '!' },
        { '1', '1', '!', WUI_TK_INPUT_MOD_SHIFT, '!' },
        { 'a', 'a', 'A', WUI_TK_INPUT_MOD_CAPS, 'A' },
        { 'a', 'a', 'A', WUI_TK_INPUT_MOD_CAPS | WUI_TK_INPUT_MOD_SHIFT, 'a' },
        { 'a', 'a', 'A', WUI_TK_INPUT_MOD_SHIFT, 'A' },
        { 'a', 'a', 'A', 0u, 'a' },
        /* s-cedilla on a Turkish layout sits on the US ';' key. */
        { ';', 0x15Fu, 0x15Eu, WUI_TK_INPUT_MOD_CAPS, 0x15Eu },
        { ';', 0x15Fu, 0x15Eu, WUI_TK_INPUT_MOD_CAPS | WUI_TK_INPUT_MOD_SHIFT, 0x15Fu },
        /* e-acute on an AZERTY layout has an ASCII shifted label: not a letter. */
        { '2', 0xE9u, '2', WUI_TK_INPUT_MOD_CAPS, 0xE9u },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_input_key_event ev = {
            .action = WUI_TK_INPUT_PRESS,
            .base = cases[i].base,
            .codepoint = cases[i].codepoint,
            .shifted = cases[i].shifted,
            .mods = cases[i].mods,
        };
        assert(wui_tk_yasl_ui_key_from_input(&ev).text == cases[i].want);
    }
}

int main(void)
{
    key_test();
    editing_bindings_test();
    pointer_test();
    caps_lock_test();
    return 0;
}
