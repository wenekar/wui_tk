/* Unit tests for wui_tk_host_yasl_translate_event() retained UI event translation. */

#include <yasl/yasl.h>
#include "wui_tk/host_yasl.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static bool near_f(float a, float b) {
    float d = a - b;
    return d >= -1e-6f && d <= 1e-6f;
}

static void null_and_unmapped_test(void) {
    wui_tk_ui_event out;
    struct yasl_event ev;
    memset(&ev, 0, sizeof(ev));

    assert(!wui_tk_host_yasl_translate_event(NULL, 100u, &out));
    assert(!wui_tk_host_yasl_translate_event(&ev, 100u, NULL));
    assert(!wui_tk_host_yasl_translate_event(NULL, 0u, NULL));

    static const enum yasl_event_type unmapped_types[] = {
        YASL_EVENT_NONE,
        YASL_EVENT_CLOSE,
        YASL_EVENT_QUIT,
        YASL_EVENT_WINDOW,
        YASL_EVENT_REFRESH,
        YASL_EVENT_PEN,
        YASL_EVENT_DROP,
        YASL_EVENT_COMPOSITION,
        YASL_EVENT_TEXT_EDIT
    };
    for (size_t i = 0u; i < sizeof(unmapped_types) / sizeof(unmapped_types[0]); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = unmapped_types[i];
        assert(!wui_tk_host_yasl_translate_event(&ev, 10u, &out));
    }

    /* Unmapped pointer action and unmapped extra mouse buttons return false. */
    memset(&ev, 0, sizeof(ev));
    ev.type = YASL_EVENT_POINTER;
    ev.action = 99u;
    assert(!wui_tk_host_yasl_translate_event(&ev, 10u, &out));

    ev.action = YASL_POINTER_DOWN;
    ev.pointer.button = YASL_BUTTON_BACK;
    assert(!wui_tk_host_yasl_translate_event(&ev, 10u, &out));
    ev.pointer.button = YASL_BUTTON_FORWARD;
    assert(!wui_tk_host_yasl_translate_event(&ev, 10u, &out));
    ev.action = YASL_POINTER_UP;
    ev.pointer.button = 99u;
    assert(!wui_tk_host_yasl_translate_event(&ev, 10u, &out));
}

static void pointer_and_scroll_test(void) {
    wui_tk_ui_event out;
    struct yasl_event ev;

    /* Pointer motion translates coordinates, modifiers, time_ms, and clears stale output. */
    memset(&out, 0xAA, sizeof(out));
    memset(&ev, 0, sizeof(ev));
    ev.type = YASL_EVENT_POINTER;
    ev.action = YASL_POINTER_MOVE;
    ev.x = 123.75;
    ev.y = -45.25;
    ev.mods = YASL_MOD_SHIFT | YASL_MOD_CTRL;
    assert(wui_tk_host_yasl_translate_event(&ev, 42u, &out));
    assert(out.time_ms == 42u);
    assert(out.kind == WUI_TK_EVENT_POINTER);
    assert(out.data.pointer.kind == WUI_TK_POINTER_MOTION);
    assert(out.data.pointer.pos.x == 123 && out.data.pointer.pos.y == -45);
    assert(out.data.pointer.mods == (WUI_TK_UI_MOD_SHIFT | WUI_TK_UI_MOD_CTRL));
    assert(out.data.pointer.button == 0u);

    /* Primary, middle, and secondary mouse buttons map distinctly to press and release. */
    static const struct {
        unsigned yasl_btn;
        unsigned yasl_action;
        uint32_t want_kind;
        uint32_t want_btn;
    } button_cases[] = {
        { YASL_BUTTON_PRIMARY, YASL_POINTER_DOWN, WUI_TK_POINTER_PRESS, WUI_TK_POINTER_BUTTON_PRIMARY },
        { YASL_BUTTON_PRIMARY, YASL_POINTER_UP, WUI_TK_POINTER_RELEASE, WUI_TK_POINTER_BUTTON_PRIMARY },
        { YASL_BUTTON_MIDDLE, YASL_POINTER_DOWN, WUI_TK_POINTER_PRESS, WUI_TK_POINTER_BUTTON_MIDDLE },
        { YASL_BUTTON_MIDDLE, YASL_POINTER_UP, WUI_TK_POINTER_RELEASE, WUI_TK_POINTER_BUTTON_MIDDLE },
        { YASL_BUTTON_SECONDARY, YASL_POINTER_DOWN, WUI_TK_POINTER_PRESS, WUI_TK_POINTER_BUTTON_SECONDARY },
        { YASL_BUTTON_SECONDARY, YASL_POINTER_UP, WUI_TK_POINTER_RELEASE, WUI_TK_POINTER_BUTTON_SECONDARY }
    };
    assert(WUI_TK_POINTER_BUTTON_MIDDLE != WUI_TK_POINTER_BUTTON_SECONDARY);
    for (size_t i = 0u; i < sizeof(button_cases) / sizeof(button_cases[0]); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = YASL_EVENT_POINTER;
        ev.action = button_cases[i].yasl_action;
        ev.pointer.button = button_cases[i].yasl_btn;
        ev.pointer.click_count = (unsigned)(i + 1u);
        ev.x = 18.0;
        ev.y = 34.0;
        ev.mods = YASL_MOD_ALT;
        assert(wui_tk_host_yasl_translate_event(&ev, (uint64_t)(100u + i), &out));
        assert(out.time_ms == (uint64_t)(100u + i));
        assert(out.kind == WUI_TK_EVENT_POINTER);
        assert(out.data.pointer.kind == button_cases[i].want_kind);
        assert(out.data.pointer.button == button_cases[i].want_btn);
        assert(out.data.pointer.clicks == (uint8_t)(i + 1u));
        assert(out.data.pointer.pos.x == 18 && out.data.pointer.pos.y == 34);
        assert(out.data.pointer.mods == WUI_TK_UI_MOD_ALT);
    }

    /* Click count clamps to UINT8_MAX and remains 0 on motion and leave. */
    memset(&ev, 0, sizeof(ev));
    ev.type = YASL_EVENT_POINTER;
    ev.action = YASL_POINTER_DOWN;
    ev.pointer.button = YASL_BUTTON_PRIMARY;
    ev.pointer.click_count = 300u;
    assert(wui_tk_host_yasl_translate_event(&ev, 110u, &out));
    assert(out.data.pointer.clicks == UINT8_MAX);

    ev.action = YASL_POINTER_UP;
    ev.pointer.click_count = 4u;
    assert(wui_tk_host_yasl_translate_event(&ev, 111u, &out));
    assert(out.data.pointer.clicks == 4u);

    ev.action = YASL_POINTER_MOVE;
    ev.pointer.click_count = 3u;
    assert(wui_tk_host_yasl_translate_event(&ev, 112u, &out));
    assert(out.data.pointer.clicks == 0u);

    /* Pointer leave translates kind, position, and modifiers. */
    memset(&ev, 0, sizeof(ev));
    ev.type = YASL_EVENT_POINTER;
    ev.action = YASL_POINTER_LEAVE;
    ev.x = 10.0;
    ev.y = 20.0;
    ev.mods = YASL_MOD_SUPER;
    assert(wui_tk_host_yasl_translate_event(&ev, 77u, &out));
    assert(out.time_ms == 77u);
    assert(out.kind == WUI_TK_EVENT_POINTER);
    assert(out.data.pointer.kind == WUI_TK_POINTER_LEAVE);
    assert(out.data.pointer.pos.x == 10 && out.data.pointer.pos.y == 20);
    assert(out.data.pointer.mods == WUI_TK_UI_MOD_SUPER);

    /* Scroll prefers pixel deltas when non-zero and falls back to lines * 24 otherwise. */
    memset(&ev, 0, sizeof(ev));
    ev.type = YASL_EVENT_SCROLL;
    ev.x = 50.0;
    ev.y = 60.0;
    ev.mods = YASL_MOD_SHIFT;
    ev.scroll.pixels_x = 12.5;
    ev.scroll.pixels_y = -30.25;
    ev.scroll.lines_x = 2.0;
    ev.scroll.lines_y = -4.0;
    assert(wui_tk_host_yasl_translate_event(&ev, 88u, &out));
    assert(out.time_ms == 88u);
    assert(out.kind == WUI_TK_EVENT_POINTER);
    assert(out.data.pointer.kind == WUI_TK_POINTER_SCROLL);
    assert(near_f(out.data.pointer.scroll_x, 12.5f));
    assert(near_f(out.data.pointer.scroll_y, -30.25f));
    assert(out.data.pointer.pos.x == 50 && out.data.pointer.pos.y == 60);
    assert(out.data.pointer.mods == WUI_TK_UI_MOD_SHIFT);

    ev.scroll.pixels_x = 0.0;
    ev.scroll.pixels_y = 0.0;
    ev.scroll.lines_x = -1.5;
    ev.scroll.lines_y = 2.0;
    assert(wui_tk_host_yasl_translate_event(&ev, 89u, &out));
    assert(near_f(out.data.pointer.scroll_x, -36.0f));
    assert(near_f(out.data.pointer.scroll_y, 48.0f));

    ev.scroll.pixels_x = 5.0;
    ev.scroll.pixels_y = 0.0;
    ev.scroll.lines_x = 9.0;
    ev.scroll.lines_y = -1.0;
    assert(wui_tk_host_yasl_translate_event(&ev, 90u, &out));
    assert(near_f(out.data.pointer.scroll_x, 5.0f));
    assert(near_f(out.data.pointer.scroll_y, -24.0f));
}

static void keys_mods_actions_and_editing_test(void) {
    wui_tk_ui_event out;
    struct yasl_event ev;

    /* Navigation, control, KP_Enter, and Menu keys. */
    static const struct {
        enum yasl_key yasl_key;
        wui_tk_ui_key want_key;
    } nav_cases[] = {
        { YASL_KEY_LEFT, WUI_TK_UI_KEY_LEFT },
        { YASL_KEY_RIGHT, WUI_TK_UI_KEY_RIGHT },
        { YASL_KEY_UP, WUI_TK_UI_KEY_UP },
        { YASL_KEY_DOWN, WUI_TK_UI_KEY_DOWN },
        { YASL_KEY_PAGE_UP, WUI_TK_UI_KEY_PAGE_UP },
        { YASL_KEY_PAGE_DOWN, WUI_TK_UI_KEY_PAGE_DOWN },
        { YASL_KEY_HOME, WUI_TK_UI_KEY_HOME },
        { YASL_KEY_END, WUI_TK_UI_KEY_END },
        { YASL_KEY_BACKSPACE, WUI_TK_UI_KEY_BACKSPACE },
        { YASL_KEY_DELETE, WUI_TK_UI_KEY_DELETE },
        { YASL_KEY_INSERT, WUI_TK_UI_KEY_INSERT },
        { YASL_KEY_ENTER, WUI_TK_UI_KEY_ENTER },
        { YASL_KEY_KP_ENTER, WUI_TK_UI_KEY_ENTER },
        { YASL_KEY_ESCAPE, WUI_TK_UI_KEY_ESCAPE },
        { YASL_KEY_TAB, WUI_TK_UI_KEY_TAB },
        { YASL_KEY_MENU, WUI_TK_UI_KEY_MENU }
    };
    for (size_t i = 0u; i < sizeof(nav_cases) / sizeof(nav_cases[0]); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = YASL_EVENT_KEY;
        ev.action = YASL_KEY_PRESS;
        ev.key.key = nav_cases[i].yasl_key;
        assert(wui_tk_host_yasl_translate_event(&ev, 1u, &out));
        assert(out.kind == WUI_TK_EVENT_KEY);
        assert(out.data.key.key == (uint8_t)nav_cases[i].want_key);
        assert(out.data.key.text == 0u);
    }

    /* Non-zero codepoint does not override a named navigation key. */
    memset(&ev, 0, sizeof(ev));
    ev.type = YASL_EVENT_KEY;
    ev.action = YASL_KEY_PRESS;
    ev.key.key = YASL_KEY_ENTER;
    ev.key.codepoint = '\r';
    assert(wui_tk_host_yasl_translate_event(&ev, 2u, &out));
    assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_ENTER);
    assert(out.data.key.text == 0u);

    /* F1..F25 and F26..F35 function keys (spanning the non-contiguous enum split). */
    for (int i = 0; i <= (YASL_KEY_F25 - YASL_KEY_F1); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = YASL_EVENT_KEY;
        ev.action = YASL_KEY_PRESS;
        ev.key.key = (enum yasl_key)(YASL_KEY_F1 + i);
        assert(wui_tk_host_yasl_translate_event(&ev, 3u, &out));
        assert(out.data.key.key == (uint8_t)(WUI_TK_UI_KEY_F1 + i));
        assert(out.data.key.text == 0u);
    }
    for (int i = 0; i <= (YASL_KEY_F35 - YASL_KEY_F26); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = YASL_EVENT_KEY;
        ev.action = YASL_KEY_PRESS;
        ev.key.key = (enum yasl_key)(YASL_KEY_F26 + i);
        assert(wui_tk_host_yasl_translate_event(&ev, 4u, &out));
        assert(out.data.key.key == (uint8_t)(WUI_TK_UI_KEY_F26 + i));
        assert(out.data.key.text == 0u);
    }

    /* YASL_KEY_A..Z lowercase fallback when codepoint is 0. */
    for (int i = 0; i < 26; i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = YASL_EVENT_KEY;
        ev.action = YASL_KEY_PRESS;
        ev.key.key = (enum yasl_key)(YASL_KEY_A + i);
        ev.key.codepoint = 0u;
        assert(wui_tk_host_yasl_translate_event(&ev, 5u, &out));
        assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_CHAR);
        assert(out.data.key.text == (uint32_t)('a' + i));
    }

    /* Printable ASCII physical keys fall back to their ASCII scalar when codepoint is 0. */
    static const enum yasl_key ascii_keys[] = {
        YASL_KEY_SPACE, YASL_KEY_0, YASL_KEY_SLASH, YASL_KEY_GRAVE
    };
    for (size_t i = 0u; i < sizeof(ascii_keys) / sizeof(ascii_keys[0]); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = YASL_EVENT_KEY;
        ev.action = YASL_KEY_PRESS;
        ev.key.key = ascii_keys[i];
        assert(wui_tk_host_yasl_translate_event(&ev, 6u, &out));
        assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_CHAR);
        assert(out.data.key.text == (uint32_t)ascii_keys[i]);
    }

    /* Non-zero codepoint overrides both physical letter keys and YASL_KEY_UNKNOWN. */
    memset(&ev, 0, sizeof(ev));
    ev.type = YASL_EVENT_KEY;
    ev.action = YASL_KEY_PRESS;
    ev.key.key = YASL_KEY_A;
    ev.key.codepoint = 'Q';
    assert(wui_tk_host_yasl_translate_event(&ev, 7u, &out));
    assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_CHAR && out.data.key.text == 'Q');

    ev.key.key = YASL_KEY_UNKNOWN;
    ev.key.codepoint = 0x00E9u;
    assert(wui_tk_host_yasl_translate_event(&ev, 8u, &out));
    assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_CHAR && out.data.key.text == 0x00E9u);

    ev.key.key = YASL_KEY_UNKNOWN;
    ev.key.codepoint = 0u;
    assert(wui_tk_host_yasl_translate_event(&ev, 9u, &out));
    assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_NONE && out.data.key.text == 0u);

    /* Modifiers: Shift, Alt, Ctrl, Super individually, combined, and ignored extra bits. */
    static const struct {
        unsigned yasl_mod;
        uint32_t want_mod;
    } mod_cases[] = {
        { YASL_MOD_SHIFT, WUI_TK_UI_MOD_SHIFT },
        { YASL_MOD_ALT, WUI_TK_UI_MOD_ALT },
        { YASL_MOD_CTRL, WUI_TK_UI_MOD_CTRL },
        { YASL_MOD_SUPER, WUI_TK_UI_MOD_SUPER },
        { YASL_MOD_SHIFT | YASL_MOD_ALT | YASL_MOD_CTRL | YASL_MOD_SUPER,
          WUI_TK_UI_MOD_SHIFT | WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SUPER },
        { YASL_MOD_CAPS | YASL_MOD_HYPER | YASL_MOD_META | YASL_MOD_NUM_LOCK | YASL_MOD_SCROLL_LOCK, 0u }
    };
    for (size_t i = 0u; i < sizeof(mod_cases) / sizeof(mod_cases[0]); i++) {
        memset(&ev, 0, sizeof(ev));
        ev.type = YASL_EVENT_KEY;
        ev.action = YASL_KEY_PRESS;
        ev.key.key = YASL_KEY_LEFT;
        ev.mods = mod_cases[i].yasl_mod;
        assert(wui_tk_host_yasl_translate_event(&ev, 10u, &out));
        assert(out.data.key.mods == mod_cases[i].want_mod);
    }

    /* Press, repeat, and release actions. */
    memset(&ev, 0, sizeof(ev));
    ev.type = YASL_EVENT_KEY;
    ev.key.key = YASL_KEY_A;
    ev.action = YASL_KEY_PRESS;
    assert(wui_tk_host_yasl_translate_event(&ev, 11u, &out));
    assert(out.data.key.action == (uint8_t)WUI_TK_UI_KEY_PRESS);
    assert(out.data.key.pressed == 1u && out.data.key.repeat == 0u);

    ev.action = YASL_KEY_REPEAT;
    assert(wui_tk_host_yasl_translate_event(&ev, 12u, &out));
    assert(out.data.key.action == (uint8_t)WUI_TK_UI_KEY_REPEAT);
    assert(out.data.key.pressed == 1u && out.data.key.repeat == 1u);

    ev.action = YASL_KEY_RELEASE;
    assert(wui_tk_host_yasl_translate_event(&ev, 13u, &out));
    assert(out.data.key.action == (uint8_t)WUI_TK_UI_KEY_RELEASE);
    assert(out.data.key.pressed == 0u && out.data.key.repeat == 0u);

    /* Platform-aware edit_unit and edit_command derivation. */
    memset(&ev, 0, sizeof(ev));
    ev.type = YASL_EVENT_KEY;
    ev.action = YASL_KEY_PRESS;
    ev.key.key = YASL_KEY_RIGHT;
#ifdef __APPLE__
    ev.mods = YASL_MOD_ALT;
    assert(wui_tk_host_yasl_translate_event(&ev, 20u, &out));
    assert(out.data.key.edit_unit == (uint8_t)WUI_TK_EDIT_WORD_END);
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_NONE);

    ev.mods = YASL_MOD_SUPER;
    assert(wui_tk_host_yasl_translate_event(&ev, 21u, &out));
    assert(out.data.key.edit_unit == (uint8_t)WUI_TK_EDIT_LINE);

    ev.key.key = YASL_KEY_C;
    ev.mods = YASL_MOD_SUPER;
    assert(wui_tk_host_yasl_translate_event(&ev, 22u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_COPY);

    ev.key.key = YASL_KEY_Z;
    ev.mods = YASL_MOD_SUPER;
    assert(wui_tk_host_yasl_translate_event(&ev, 23u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_UNDO);

    ev.mods = YASL_MOD_SUPER | YASL_MOD_SHIFT;
    assert(wui_tk_host_yasl_translate_event(&ev, 24u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_REDO);

    ev.key.key = YASL_KEY_K;
    ev.mods = YASL_MOD_CTRL;
    assert(wui_tk_host_yasl_translate_event(&ev, 25u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_KILL_END);
#else
    ev.mods = YASL_MOD_CTRL;
    assert(wui_tk_host_yasl_translate_event(&ev, 20u, &out));
    assert(out.data.key.edit_unit == (uint8_t)WUI_TK_EDIT_WORD);
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_NONE);

    ev.mods = YASL_MOD_SUPER;
    assert(wui_tk_host_yasl_translate_event(&ev, 21u, &out));
    assert(out.data.key.edit_unit == (uint8_t)WUI_TK_EDIT_CHARACTER);

    ev.key.key = YASL_KEY_A;
    ev.mods = YASL_MOD_CTRL;
    assert(wui_tk_host_yasl_translate_event(&ev, 22u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_SELECT_ALL);

    ev.key.key = YASL_KEY_C;
    assert(wui_tk_host_yasl_translate_event(&ev, 23u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_COPY);

    ev.key.key = YASL_KEY_X;
    assert(wui_tk_host_yasl_translate_event(&ev, 24u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_CUT);

    ev.key.key = YASL_KEY_V;
    assert(wui_tk_host_yasl_translate_event(&ev, 25u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_PASTE);

    ev.key.key = YASL_KEY_Z;
    assert(wui_tk_host_yasl_translate_event(&ev, 26u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_UNDO);

    ev.mods = YASL_MOD_CTRL | YASL_MOD_SHIFT;
    assert(wui_tk_host_yasl_translate_event(&ev, 27u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_REDO);

    ev.key.key = YASL_KEY_Y;
    ev.mods = YASL_MOD_CTRL;
    assert(wui_tk_host_yasl_translate_event(&ev, 28u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_REDO);

    /* Layout codepoint override governs edit_command resolution. */
    ev.key.key = YASL_KEY_Q;
    ev.key.codepoint = 'c';
    ev.mods = YASL_MOD_CTRL;
    assert(wui_tk_host_yasl_translate_event(&ev, 29u, &out));
    assert(out.data.key.edit_command == (uint8_t)WUI_TK_EDIT_COPY);
#endif
}

static void text_event_test(void) {
    wui_tk_ui_event out;
    struct yasl_event ev;
    static const char sample[] = "caf\xC3\xA9";

    memset(&ev, 0, sizeof(ev));
    ev.type = YASL_EVENT_TEXT;
    ev.text = sample;
    ev.length = sizeof(sample) - 1u;
    assert(wui_tk_host_yasl_translate_event(&ev, 99u, &out));
    assert(out.time_ms == 99u);
    assert(out.kind == WUI_TK_EVENT_TEXT);
    assert(out.data.text.data == sample && out.data.text.len == 5u);

    ev.text = NULL;
    ev.length = 0u;
    assert(wui_tk_host_yasl_translate_event(&ev, 100u, &out));
    assert(out.time_ms == 100u);
    assert(out.kind == WUI_TK_EVENT_TEXT);
    assert(out.data.text.len == 0u);
}

int main(void) {
    null_and_unmapped_test();
    pointer_and_scroll_test();
    keys_mods_actions_and_editing_test();
    text_event_test();
    return 0;
}
