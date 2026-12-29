/* Unit tests for wui_tk_host_yasl_translate_event() retained UI event translation. */

#include <yasl/yasl.h>
#include "wui_tk/host_yasl.h"

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static bool near_f(float a, float b) {
    float d = a - b;
    return d >= -1e-6f && d <= 1e-6f;
}

static wui_tk_ui_event translate_key(enum yasl_key key, uint32_t codepoint,
                                     unsigned mods, unsigned action, uint64_t t) {
    struct yasl_event ev = {
        .type = YASL_EVENT_KEY,
        .action = action,
        .mods = mods,
        .key = { .key = key, .codepoint = codepoint },
    };
    wui_tk_ui_event out;
    assert(wui_tk_host_yasl_translate_event(&ev, t, &out));
    assert(out.time_ms == t && out.kind == WUI_TK_EVENT_KEY);
    return out;
}

static void null_and_unmapped_test(void) {
    wui_tk_ui_event out;
    struct yasl_event ev = {0};

    assert(!wui_tk_host_yasl_translate_event(NULL, 100u, &out));
    assert(!wui_tk_host_yasl_translate_event(&ev, 100u, NULL));
    assert(!wui_tk_host_yasl_translate_event(NULL, 0u, NULL));

    static const enum yasl_event_type unmapped_types[] = {
        YASL_EVENT_NONE, YASL_EVENT_CLOSE, YASL_EVENT_QUIT, YASL_EVENT_WINDOW,
        YASL_EVENT_REFRESH, YASL_EVENT_PEN, YASL_EVENT_DROP,
        YASL_EVENT_COMPOSITION, YASL_EVENT_TEXT_EDIT,
    };
    for (size_t i = 0u; i < sizeof(unmapped_types) / sizeof(unmapped_types[0]); i++) {
        ev = (struct yasl_event){ .type = unmapped_types[i] };
        assert(!wui_tk_host_yasl_translate_event(&ev, 10u, &out));
    }

    /* Unmapped pointer action and unmapped extra mouse buttons return false. */
    static const struct { unsigned action, button; } bad_ptr[] = {
        { 99u, 0u },
        { YASL_POINTER_DOWN, YASL_BUTTON_BACK },
        { YASL_POINTER_DOWN, YASL_BUTTON_FORWARD },
        { YASL_POINTER_UP, 99u },
    };
    for (size_t i = 0u; i < sizeof(bad_ptr) / sizeof(bad_ptr[0]); i++) {
        ev = (struct yasl_event){
            .type = YASL_EVENT_POINTER,
            .action = bad_ptr[i].action,
            .pointer = { .button = bad_ptr[i].button },
        };
        assert(!wui_tk_host_yasl_translate_event(&ev, 10u, &out));
    }
}

static void pointer_and_scroll_test(void) {
    wui_tk_ui_event out;

    /* Pointer motion translates coordinates, modifiers, time_ms, and clears stale output. */
    memset(&out, 0xAA, sizeof(out));
    struct yasl_event ev = {
        .type = YASL_EVENT_POINTER,
        .action = YASL_POINTER_MOVE,
        .x = 123.75,
        .y = -45.25,
        .mods = YASL_MOD_SHIFT | YASL_MOD_CTRL,
    };
    assert(wui_tk_host_yasl_translate_event(&ev, 42u, &out));
    assert(out.time_ms == 42u && out.kind == WUI_TK_EVENT_POINTER);
    assert(out.data.pointer.kind == WUI_TK_POINTER_MOTION);
    assert(out.data.pointer.pos.x == 123 && out.data.pointer.pos.y == -45);
    assert(out.data.pointer.mods == (WUI_TK_UI_MOD_SHIFT | WUI_TK_UI_MOD_CTRL));
    assert(out.data.pointer.button == 0u);

    /* Primary, middle, and secondary mouse buttons map distinctly to press and release. */
    static const struct {
        unsigned yasl_btn, yasl_action;
        uint32_t want_kind, want_btn;
    } button_cases[] = {
        { YASL_BUTTON_PRIMARY, YASL_POINTER_DOWN, WUI_TK_POINTER_PRESS, WUI_TK_POINTER_BUTTON_PRIMARY },
        { YASL_BUTTON_PRIMARY, YASL_POINTER_UP, WUI_TK_POINTER_RELEASE, WUI_TK_POINTER_BUTTON_PRIMARY },
        { YASL_BUTTON_MIDDLE, YASL_POINTER_DOWN, WUI_TK_POINTER_PRESS, WUI_TK_POINTER_BUTTON_MIDDLE },
        { YASL_BUTTON_MIDDLE, YASL_POINTER_UP, WUI_TK_POINTER_RELEASE, WUI_TK_POINTER_BUTTON_MIDDLE },
        { YASL_BUTTON_SECONDARY, YASL_POINTER_DOWN, WUI_TK_POINTER_PRESS, WUI_TK_POINTER_BUTTON_SECONDARY },
        { YASL_BUTTON_SECONDARY, YASL_POINTER_UP, WUI_TK_POINTER_RELEASE, WUI_TK_POINTER_BUTTON_SECONDARY },
    };
    assert(WUI_TK_POINTER_BUTTON_MIDDLE != WUI_TK_POINTER_BUTTON_SECONDARY);
    for (size_t i = 0u; i < sizeof(button_cases) / sizeof(button_cases[0]); i++) {
        ev = (struct yasl_event){
            .type = YASL_EVENT_POINTER,
            .action = button_cases[i].yasl_action,
            .x = 18.0, .y = 34.0,
            .mods = YASL_MOD_ALT,
            .pointer = { .button = button_cases[i].yasl_btn, .click_count = (unsigned)(i + 1u) },
        };
        assert(wui_tk_host_yasl_translate_event(&ev, (uint64_t)(100u + i), &out));
        assert(out.time_ms == (uint64_t)(100u + i) && out.kind == WUI_TK_EVENT_POINTER);
        assert(out.data.pointer.kind == button_cases[i].want_kind);
        assert(out.data.pointer.button == button_cases[i].want_btn);
        assert(out.data.pointer.clicks == (uint8_t)(i + 1u));
        assert(out.data.pointer.pos.x == 18 && out.data.pointer.pos.y == 34);
        assert(out.data.pointer.mods == WUI_TK_UI_MOD_ALT);
    }

    /* Click count clamps to UINT8_MAX and remains 0 on motion and leave. */
    static const struct { unsigned action, raw; uint8_t want; } click_cases[] = {
        { YASL_POINTER_DOWN, 300u, UINT8_MAX },
        { YASL_POINTER_UP, 4u, 4u },
        { YASL_POINTER_MOVE, 3u, 0u },
    };
    for (size_t i = 0u; i < sizeof(click_cases) / sizeof(click_cases[0]); i++) {
        ev = (struct yasl_event){
            .type = YASL_EVENT_POINTER,
            .action = click_cases[i].action,
            .pointer = { .button = YASL_BUTTON_PRIMARY, .click_count = click_cases[i].raw },
        };
        assert(wui_tk_host_yasl_translate_event(&ev, 110u + i, &out));
        assert(out.data.pointer.clicks == click_cases[i].want);
    }

    /* Pointer leave translates kind, position, and modifiers. */
    ev = (struct yasl_event){
        .type = YASL_EVENT_POINTER, .action = YASL_POINTER_LEAVE,
        .x = 10.0, .y = 20.0, .mods = YASL_MOD_SUPER,
    };
    assert(wui_tk_host_yasl_translate_event(&ev, 77u, &out));
    assert(out.time_ms == 77u && out.kind == WUI_TK_EVENT_POINTER);
    assert(out.data.pointer.kind == WUI_TK_POINTER_LEAVE);
    assert(out.data.pointer.pos.x == 10 && out.data.pointer.pos.y == 20);
    assert(out.data.pointer.mods == WUI_TK_UI_MOD_SUPER);

    /* Axes share a unit. Never fill a zero pixel axis from the line vector. */
    static const struct {
        enum yasl_scroll_source source;
        double px_x, px_y, ln_x, ln_y;
        float want_x, want_y, delta;
        uint32_t button;
        bool distance, notches;
    } scroll_cases[] = {
        { YASL_SCROLL_UNKNOWN, 12.5, -30.25, 2, -4, 12.5f, 30.25f, 30.25f,
          WUI_TK_POINTER_WHEEL_UP, true, false },
        { YASL_SCROLL_FINGER, 0, 0, -0.125, 0.25, -0.125f, -0.25f, -0.25f,
          WUI_TK_POINTER_WHEEL_DOWN, false, false },
        { YASL_SCROLL_CONTINUOUS, 5, 0, 9, -1, 5, 0, 5,
          WUI_TK_POINTER_WHEEL_RIGHT, true, false },
        { YASL_SCROLL_WHEEL, -10, 5, -0.5, 0.25, -0.5f, -0.25f, -0.5f,
          WUI_TK_POINTER_WHEEL_LEFT, false, true },
        { YASL_SCROLL_WHEEL, 0, 0, 0.125, 0, 0.125f, 0, 0.125f,
          WUI_TK_POINTER_WHEEL_RIGHT, false, true },
        { YASL_SCROLL_WHEEL, 0, 0, 20, 32, WUI_TK_INPUT_SCROLL_MAX_LINES,
          -WUI_TK_INPUT_SCROLL_MAX_LINES, -WUI_TK_INPUT_SCROLL_MAX_LINES,
          WUI_TK_POINTER_WHEEL_DOWN, false, true },
    };
    for (size_t i = 0u; i < sizeof(scroll_cases) / sizeof(scroll_cases[0]); i++) {
        ev = (struct yasl_event){
            .type = YASL_EVENT_SCROLL, .x = 50.0, .y = 60.0, .mods = YASL_MOD_SHIFT,
            .scroll = {
                .source = scroll_cases[i].source,
                .pixels_x = scroll_cases[i].px_x, .pixels_y = scroll_cases[i].px_y,
                .lines_x = scroll_cases[i].ln_x, .lines_y = scroll_cases[i].ln_y,
            },
        };
        assert(wui_tk_host_yasl_translate_event(&ev, 88u + i, &out));
        assert(out.time_ms == 88u + i && out.kind == WUI_TK_EVENT_POINTER);
        assert(out.data.pointer.kind == WUI_TK_POINTER_SCROLL);
        assert(near_f(out.data.pointer.scroll_x, scroll_cases[i].want_x));
        assert(near_f(out.data.pointer.scroll_y, scroll_cases[i].want_y));
        assert(near_f(out.data.pointer.scroll_delta, scroll_cases[i].delta));
        assert(out.data.pointer.button == scroll_cases[i].button);
        assert(out.data.pointer.scroll_is_distance == scroll_cases[i].distance);
        assert(out.data.pointer.notches == scroll_cases[i].notches);
        assert(out.data.pointer.pos.x == 50 && out.data.pointer.pos.y == 60);
        assert(out.data.pointer.mods == WUI_TK_UI_MOD_SHIFT);
    }
    ev.scroll = (struct yasl_scroll_event){ .source = YASL_SCROLL_FINGER, .phase = YASL_SCROLL_END };
    assert(!wui_tk_host_yasl_translate_event(&ev, 90u, &out));
}

static void keys_mods_actions_and_editing_test(void) {
    /* Navigation, control, KP_Enter, and Menu keys. */
    static const struct { enum yasl_key yasl_key; wui_tk_ui_key want_key; } nav_cases[] = {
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
        { YASL_KEY_MENU, WUI_TK_UI_KEY_MENU },
    };
    for (size_t i = 0u; i < sizeof(nav_cases) / sizeof(nav_cases[0]); i++) {
        wui_tk_ui_event out = translate_key(nav_cases[i].yasl_key, 0u, 0u, YASL_KEY_PRESS, 1u);
        assert(out.data.key.key == (uint8_t)nav_cases[i].want_key && out.data.key.text == 0u);
    }

    /* Non-zero codepoint does not override a named navigation key. */
    wui_tk_ui_event out = translate_key(YASL_KEY_ENTER, '\r', 0u, YASL_KEY_PRESS, 2u);
    assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_ENTER && out.data.key.text == 0u);

    /* F1..F25 and F26..F35 function keys (spanning the non-contiguous enum split). */
    for (int i = 0; i <= (YASL_KEY_F25 - YASL_KEY_F1); i++) {
        out = translate_key((enum yasl_key)(YASL_KEY_F1 + i), 0u, 0u, YASL_KEY_PRESS, 3u);
        assert(out.data.key.key == (uint8_t)(WUI_TK_UI_KEY_F1 + i) && out.data.key.text == 0u);
    }
    for (int i = 0; i <= (YASL_KEY_F35 - YASL_KEY_F26); i++) {
        out = translate_key((enum yasl_key)(YASL_KEY_F26 + i), 0u, 0u, YASL_KEY_PRESS, 4u);
        assert(out.data.key.key == (uint8_t)(WUI_TK_UI_KEY_F26 + i) && out.data.key.text == 0u);
    }

    /* YASL_KEY_A..Z lowercase fallback when codepoint is 0. */
    for (int i = 0; i < 26; i++) {
        out = translate_key((enum yasl_key)(YASL_KEY_A + i), 0u, 0u, YASL_KEY_PRESS, 5u);
        assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_CHAR);
        assert(out.data.key.text == (uint32_t)('a' + i));
    }

    /* Printable ASCII physical keys fall back to their ASCII scalar when codepoint is 0. */
    static const enum yasl_key ascii_keys[] = {
        YASL_KEY_SPACE, YASL_KEY_0, YASL_KEY_SLASH, YASL_KEY_GRAVE,
    };
    for (size_t i = 0u; i < sizeof(ascii_keys) / sizeof(ascii_keys[0]); i++) {
        out = translate_key(ascii_keys[i], 0u, 0u, YASL_KEY_PRESS, 6u);
        assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_CHAR);
        assert(out.data.key.text == (uint32_t)ascii_keys[i]);
    }

    /* Non-zero codepoint overrides both physical letter keys and YASL_KEY_UNKNOWN. */
    out = translate_key(YASL_KEY_A, 'Q', 0u, YASL_KEY_PRESS, 7u);
    assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_CHAR && out.data.key.text == 'Q');
    out = translate_key(YASL_KEY_UNKNOWN, 0x00E9u, 0u, YASL_KEY_PRESS, 8u);
    assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_CHAR && out.data.key.text == 0x00E9u);
    out = translate_key(YASL_KEY_UNKNOWN, 0u, 0u, YASL_KEY_PRESS, 9u);
    assert(out.data.key.key == (uint8_t)WUI_TK_UI_KEY_NONE && out.data.key.text == 0u);

    /* Modifiers: Shift, Alt, Ctrl, Super individually, combined, and ignored extra bits. */
    static const struct { unsigned yasl_mod; uint32_t want_mod; } mod_cases[] = {
        { YASL_MOD_SHIFT, WUI_TK_UI_MOD_SHIFT },
        { YASL_MOD_ALT, WUI_TK_UI_MOD_ALT },
        { YASL_MOD_CTRL, WUI_TK_UI_MOD_CTRL },
        { YASL_MOD_SUPER, WUI_TK_UI_MOD_SUPER },
        { YASL_MOD_SHIFT | YASL_MOD_ALT | YASL_MOD_CTRL | YASL_MOD_SUPER,
          WUI_TK_UI_MOD_SHIFT | WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SUPER },
        { YASL_MOD_CAPS | YASL_MOD_HYPER | YASL_MOD_META | YASL_MOD_NUM_LOCK | YASL_MOD_SCROLL_LOCK, 0u },
    };
    for (size_t i = 0u; i < sizeof(mod_cases) / sizeof(mod_cases[0]); i++) {
        out = translate_key(YASL_KEY_LEFT, 0u, mod_cases[i].yasl_mod, YASL_KEY_PRESS, 10u);
        assert(out.data.key.mods == mod_cases[i].want_mod);
    }

    /* Press, repeat, and release actions. */
    static const struct { unsigned action; uint8_t want_act, pressed, repeat; } act_cases[] = {
        { YASL_KEY_PRESS, WUI_TK_UI_KEY_PRESS, 1u, 0u },
        { YASL_KEY_REPEAT, WUI_TK_UI_KEY_REPEAT, 1u, 1u },
        { YASL_KEY_RELEASE, WUI_TK_UI_KEY_RELEASE, 0u, 0u },
    };
    for (size_t i = 0u; i < sizeof(act_cases) / sizeof(act_cases[0]); i++) {
        out = translate_key(YASL_KEY_A, 0u, 0u, act_cases[i].action, 11u + i);
        assert(out.data.key.action == act_cases[i].want_act);
        assert(out.data.key.pressed == act_cases[i].pressed);
        assert(out.data.key.repeat == act_cases[i].repeat);
    }

    /* Platform-aware edit_unit and edit_command derivation. */
    static const struct {
        enum yasl_key key;
        uint32_t cp;
        unsigned mods;
        wui_tk_edit_unit unit;
        wui_tk_edit_command cmd;
    } edit_cases[] = {
#ifdef __APPLE__
        { YASL_KEY_RIGHT, 0u, YASL_MOD_ALT, WUI_TK_EDIT_WORD_END, WUI_TK_EDIT_NONE },
        { YASL_KEY_RIGHT, 0u, YASL_MOD_SUPER, WUI_TK_EDIT_LINE, WUI_TK_EDIT_NONE },
        { YASL_KEY_C, 0u, YASL_MOD_SUPER, WUI_TK_EDIT_LINE, WUI_TK_EDIT_COPY },
        { YASL_KEY_Z, 0u, YASL_MOD_SUPER, WUI_TK_EDIT_LINE, WUI_TK_EDIT_UNDO },
        { YASL_KEY_Z, 0u, YASL_MOD_SUPER | YASL_MOD_SHIFT, WUI_TK_EDIT_LINE, WUI_TK_EDIT_REDO },
        { YASL_KEY_K, 0u, YASL_MOD_CTRL, WUI_TK_EDIT_CHARACTER, WUI_TK_EDIT_KILL_END },
#else
        { YASL_KEY_RIGHT, 0u, YASL_MOD_CTRL, WUI_TK_EDIT_WORD, WUI_TK_EDIT_NONE },
        { YASL_KEY_RIGHT, 0u, YASL_MOD_SUPER, WUI_TK_EDIT_CHARACTER, WUI_TK_EDIT_NONE },
        { YASL_KEY_A, 0u, YASL_MOD_CTRL, WUI_TK_EDIT_WORD, WUI_TK_EDIT_SELECT_ALL },
        { YASL_KEY_C, 0u, YASL_MOD_CTRL, WUI_TK_EDIT_WORD, WUI_TK_EDIT_COPY },
        { YASL_KEY_X, 0u, YASL_MOD_CTRL, WUI_TK_EDIT_WORD, WUI_TK_EDIT_CUT },
        { YASL_KEY_V, 0u, YASL_MOD_CTRL, WUI_TK_EDIT_WORD, WUI_TK_EDIT_PASTE },
        { YASL_KEY_Z, 0u, YASL_MOD_CTRL, WUI_TK_EDIT_WORD, WUI_TK_EDIT_UNDO },
        { YASL_KEY_Z, 0u, YASL_MOD_CTRL | YASL_MOD_SHIFT, WUI_TK_EDIT_WORD, WUI_TK_EDIT_REDO },
        { YASL_KEY_Y, 0u, YASL_MOD_CTRL, WUI_TK_EDIT_WORD, WUI_TK_EDIT_REDO },
        /* Layout codepoint override governs edit_command resolution. */
        { YASL_KEY_Q, 'c', YASL_MOD_CTRL, WUI_TK_EDIT_WORD, WUI_TK_EDIT_COPY },
#endif
    };
    for (size_t i = 0u; i < sizeof(edit_cases) / sizeof(edit_cases[0]); i++) {
        out = translate_key(edit_cases[i].key, edit_cases[i].cp, edit_cases[i].mods,
                            YASL_KEY_PRESS, 20u + i);
        assert(out.data.key.edit_unit == (uint8_t)edit_cases[i].unit);
        assert(out.data.key.edit_command == (uint8_t)edit_cases[i].cmd);
    }
}

static void text_event_test(void) {
    wui_tk_ui_event out;
    static const char sample[] = "caf\xC3\xA9";

    struct yasl_event ev = { .type = YASL_EVENT_TEXT, .text = sample, .length = sizeof(sample) - 1u };
    assert(wui_tk_host_yasl_translate_event(&ev, 99u, &out));
    assert(out.time_ms == 99u && out.kind == WUI_TK_EVENT_TEXT);
    assert(out.data.text.data == sample && out.data.text.len == 5u);

    ev = (struct yasl_event){ .type = YASL_EVENT_TEXT };
    assert(wui_tk_host_yasl_translate_event(&ev, 100u, &out));
    assert(out.time_ms == 100u && out.kind == WUI_TK_EVENT_TEXT && out.data.text.len == 0u);
}

static void nonfinite_pointer_coords_test(void) {
    wui_tk_ui_event out;
    struct yasl_event ev = {
        .type = YASL_EVENT_POINTER,
        .action = YASL_POINTER_MOVE,
        .x = NAN,
        .y = INFINITY,
    };
    assert(wui_tk_host_yasl_translate_event(&ev, 1u, &out));
    assert(out.data.pointer.pos.x == 0 && out.data.pointer.pos.y == 0);

    ev.x = 1e30;
    ev.y = -1e30;
    assert(wui_tk_host_yasl_translate_event(&ev, 2u, &out));
    assert(out.data.pointer.pos.x == INT32_MAX && out.data.pointer.pos.y == INT32_MIN);
}

int main(void) {
    null_and_unmapped_test();
    pointer_and_scroll_test();
    keys_mods_actions_and_editing_test();
    text_event_test();
    nonfinite_pointer_coords_test();
    return 0;
}
