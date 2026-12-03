#include <assert.h>

#include "wui_tk/host_yasl_testing.h"

static void key_test(void)
{
    wui_tk_input_key_event ev = {0};
    assert(wui_tk_yasl_ui_key_from_input(NULL).key == WUI_TK_UI_KEY_NONE);
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_NONE);

    ev.key = WUI_TK_INPUT_KEY_RETURN;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_ENTER);
    ev.key = WUI_TK_INPUT_KEY_ESCAPE;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_ESCAPE);
    ev.key = WUI_TK_INPUT_KEY_BACKSPACE;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_BACKSPACE);
    ev.key = WUI_TK_INPUT_KEY_DELETE;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_DELETE);
    ev.key = WUI_TK_INPUT_KEY_TAB;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_TAB);
    ev.key = WUI_TK_INPUT_KEY_LEFT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_LEFT);
    ev.key = WUI_TK_INPUT_KEY_RIGHT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_RIGHT);
    ev.key = WUI_TK_INPUT_KEY_UP;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_UP);
    ev.key = WUI_TK_INPUT_KEY_DOWN;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_DOWN);
    ev.key = WUI_TK_INPUT_KEY_HOME;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_HOME);
    ev.key = WUI_TK_INPUT_KEY_END;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_END);
    ev.key = WUI_TK_INPUT_KEY_PAGE_UP;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_PAGE_UP);
    ev.key = WUI_TK_INPUT_KEY_PAGE_DOWN;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_PAGE_DOWN);

    ev.key = WUI_TK_INPUT_KEY_NONE;
    ev.codepoint = 'q';
    ev.mods = WUI_TK_INPUT_MOD_SHIFT;
    wui_tk_key_event uk = wui_tk_yasl_ui_key_from_input(&ev);
    assert(uk.key == WUI_TK_UI_KEY_CHAR && uk.text == 'q' &&
           uk.mods == WUI_TK_INPUT_MOD_SHIFT);

    ev.key = WUI_TK_INPUT_KEY_F5;
    ev.codepoint = 0;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_F5);
    ev.key = WUI_TK_INPUT_KEY_F35;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_F35);
    ev.key = WUI_TK_INPUT_KEY_INSERT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_INSERT);
    ev.key = WUI_TK_INPUT_KEY_KP_BEGIN;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_KP_BEGIN);
    ev.key = WUI_TK_INPUT_KEY_MEDIA_PLAY;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_MEDIA_PLAY);
    ev.key = WUI_TK_INPUT_KEY_LSUPER;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_LSUPER);
    ev.key = WUI_TK_INPUT_KEY_RALT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).key == WUI_TK_UI_KEY_RALT);

    ev.action = WUI_TK_INPUT_RELEASE;
    uk = wui_tk_yasl_ui_key_from_input(&ev);
    assert(uk.action == WUI_TK_UI_KEY_RELEASE && uk.native == &ev);
    ev.action = WUI_TK_INPUT_REPEAT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).action == WUI_TK_UI_KEY_REPEAT);
    ev.action = WUI_TK_INPUT_PRESS;
    assert(wui_tk_yasl_ui_key_from_input(&ev).action == WUI_TK_UI_KEY_PRESS);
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
    wui_tk_input_key_event ev = {
        .key = WUI_TK_INPUT_KEY_NONE,
        .action = WUI_TK_INPUT_PRESS,
        .base = '1',
        .codepoint = '1',
        .shifted = '!',
        .mods = WUI_TK_INPUT_MOD_CAPS,
    };
    assert(wui_tk_yasl_ui_key_from_input(&ev).text == '1');
    ev.mods = WUI_TK_INPUT_MOD_CAPS | WUI_TK_INPUT_MOD_SHIFT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).text == '!');
    ev.mods = WUI_TK_INPUT_MOD_SHIFT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).text == '!');

    ev = (wui_tk_input_key_event){
        .key = WUI_TK_INPUT_KEY_NONE,
        .action = WUI_TK_INPUT_PRESS,
        .base = 'a',
        .codepoint = 'a',
        .shifted = 'A',
        .mods = WUI_TK_INPUT_MOD_CAPS,
    };
    assert(wui_tk_yasl_ui_key_from_input(&ev).text == 'A');
    ev.mods = WUI_TK_INPUT_MOD_CAPS | WUI_TK_INPUT_MOD_SHIFT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).text == 'a');
    ev.mods = WUI_TK_INPUT_MOD_SHIFT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).text == 'A');
    ev.mods = 0;
    assert(wui_tk_yasl_ui_key_from_input(&ev).text == 'a');

    /* s-cedilla on a Turkish layout sits on the US ';' key. */
    ev = (wui_tk_input_key_event){
        .key = WUI_TK_INPUT_KEY_NONE,
        .action = WUI_TK_INPUT_PRESS,
        .base = ';',
        .codepoint = 0x15F,
        .shifted = 0x15E,
        .mods = WUI_TK_INPUT_MOD_CAPS,
    };
    assert(wui_tk_yasl_ui_key_from_input(&ev).text == 0x15E);
    ev.mods = WUI_TK_INPUT_MOD_CAPS | WUI_TK_INPUT_MOD_SHIFT;
    assert(wui_tk_yasl_ui_key_from_input(&ev).text == 0x15F);

    /* e-acute on an AZERTY layout has an ASCII shifted label: not a letter. */
    ev = (wui_tk_input_key_event){
        .key = WUI_TK_INPUT_KEY_NONE,
        .action = WUI_TK_INPUT_PRESS,
        .base = '2',
        .codepoint = 0xE9,
        .shifted = '2',
        .mods = WUI_TK_INPUT_MOD_CAPS,
    };
    assert(wui_tk_yasl_ui_key_from_input(&ev).text == 0xE9);
}

int main(void)
{
    key_test();
    editing_bindings_test();
    pointer_test();
    caps_lock_test();
    return 0;
}
