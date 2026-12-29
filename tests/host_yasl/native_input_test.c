#define _GNU_SOURCE

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <yasl/yasl.h>
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/input.h"
#include "../common/temp_path.h"

/* The window is zeroed for each case. It has no surface and no popups, so
 * native input only queues events. */
static wui_tk_yasl_window *w;

static void fresh_window(void)
{
    if (w) {
        wui_tk_yasl_window_destroy(w);
    }
    w = wui_tk_yasl_window_create(NULL, &(wui_tk_yasl_open_spec){0});
    assert(w);
}

static struct yasl_event yasl_pointer(unsigned action, unsigned button, unsigned buttons)
{
    struct yasl_event e = { .type = YASL_EVENT_POINTER, .action = action };
    e.pointer.button = button;
    e.pointer.buttons = buttons;
    return e;
}

static struct yasl_event yasl_pen(unsigned action)
{
    struct yasl_event e = { .type = YASL_EVENT_PEN, .action = action };
    e.pen.tool = YASL_PEN_PEN;
    return e;
}

/* Sends one native event. Returns the single mouse event it queued. */
static wui_tk_input_mouse_event feed(const struct yasl_event *e)
{
    wui_tk_yasl_window_native_input(w, e);
    wui_tk_input_event out;
    bool queued = wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out);
    assert(queued);
    assert(out.kind == WUI_TK_INPUT_KIND_MOUSE);
    return out.mouse;
}

static const unsigned primary = YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY);
static const unsigned secondary = YASL_BUTTON_BIT(YASL_BUTTON_SECONDARY);

static void expect_ptr(unsigned action, unsigned button, unsigned buttons,
                       enum wui_tk_ptr_kind want_kind, int want_button)
{
    struct yasl_event e = yasl_pointer(action, button, buttons);
    wui_tk_input_mouse_event m = feed(&e);
    assert(m.kind == want_kind && m.button == want_button);
}

/* A left drag keeps the left button held after a right press and release. */
static void drag_survives_second_button_test(void)
{
    fresh_window();
    expect_ptr(YASL_POINTER_DOWN, YASL_BUTTON_PRIMARY, primary,
               WUI_TK_PTR_PRESS, WUI_TK_POINTER_BUTTON_PRIMARY);
    expect_ptr(YASL_POINTER_DOWN, YASL_BUTTON_SECONDARY, primary | secondary,
               WUI_TK_PTR_PRESS, WUI_TK_POINTER_BUTTON_SECONDARY);
    expect_ptr(YASL_POINTER_UP, YASL_BUTTON_SECONDARY, primary,
               WUI_TK_PTR_RELEASE, WUI_TK_POINTER_BUTTON_SECONDARY);
    expect_ptr(YASL_POINTER_MOVE, 0, primary,
               WUI_TK_PTR_MOTION, WUI_TK_POINTER_BUTTON_PRIMARY);
    expect_ptr(YASL_POINTER_UP, YASL_BUTTON_PRIMARY, 0,
               WUI_TK_PTR_RELEASE, WUI_TK_POINTER_BUTTON_PRIMARY);
    expect_ptr(YASL_POINTER_MOVE, 0, 0,
               WUI_TK_PTR_MOTION, WUI_TK_POINTER_BUTTON_NONE);
}

/* When the drag button goes up, the other button still held takes the drag. */
static void drag_moves_to_other_held_button_test(void)
{
    fresh_window();
    expect_ptr(YASL_POINTER_DOWN, YASL_BUTTON_PRIMARY, primary,
               WUI_TK_PTR_PRESS, WUI_TK_POINTER_BUTTON_PRIMARY);
    expect_ptr(YASL_POINTER_DOWN, YASL_BUTTON_SECONDARY, primary | secondary,
               WUI_TK_PTR_PRESS, WUI_TK_POINTER_BUTTON_SECONDARY);
    expect_ptr(YASL_POINTER_UP, YASL_BUTTON_PRIMARY, secondary,
               WUI_TK_PTR_RELEASE, WUI_TK_POINTER_BUTTON_PRIMARY);
    expect_ptr(YASL_POINTER_MOVE, 0, secondary,
               WUI_TK_PTR_MOTION, WUI_TK_POINTER_BUTTON_SECONDARY);
    expect_ptr(YASL_POINTER_UP, YASL_BUTTON_SECONDARY, 0,
               WUI_TK_PTR_RELEASE, WUI_TK_POINTER_BUTTON_SECONDARY);
    expect_ptr(YASL_POINTER_MOVE, 0, 0,
               WUI_TK_PTR_MOTION, WUI_TK_POINTER_BUTTON_NONE);
}

/* A drag keeps the button that started it while another button is held. */
static void drag_keeps_starting_button_test(void)
{
    fresh_window();
    expect_ptr(YASL_POINTER_DOWN, YASL_BUTTON_SECONDARY, secondary,
               WUI_TK_PTR_PRESS, WUI_TK_POINTER_BUTTON_SECONDARY);
    expect_ptr(YASL_POINTER_DOWN, YASL_BUTTON_PRIMARY, primary | secondary,
               WUI_TK_PTR_PRESS, WUI_TK_POINTER_BUTTON_PRIMARY);
    expect_ptr(YASL_POINTER_MOVE, 0, primary | secondary,
               WUI_TK_PTR_MOTION, WUI_TK_POINTER_BUTTON_SECONDARY);
}

/* Pen contact reports the primary button until the pen lifts. */
static void pen_contact_test(void)
{
    fresh_window();
    struct yasl_event e = yasl_pen(YASL_PEN_DOWN);
    wui_tk_input_mouse_event m = feed(&e);
    assert(m.kind == WUI_TK_PTR_PRESS && m.button == WUI_TK_POINTER_BUTTON_PRIMARY);
    assert(m.device == WUI_TK_POINTER_DEVICE_PEN);

    e = yasl_pen(YASL_PEN_MOVE);
    m = feed(&e);
    assert(m.kind == WUI_TK_PTR_MOTION && m.button == WUI_TK_POINTER_BUTTON_PRIMARY);

    e = yasl_pen(YASL_PEN_UP);
    m = feed(&e);
    assert(m.kind == WUI_TK_PTR_RELEASE && m.button == WUI_TK_POINTER_BUTTON_PRIMARY);

    e = yasl_pen(YASL_PEN_MOVE);
    m = feed(&e);
    assert(m.kind == WUI_TK_PTR_MOTION && m.button == WUI_TK_POINTER_BUTTON_NONE);
}

/* Sends one key press that carries no native text. Returns the queued key. */
static wui_tk_input_key_event feed_key(
    enum yasl_key key,
    uint32_t codepoint,
    uint32_t shifted,
    unsigned mods)
{
    struct yasl_event e = { .type = YASL_EVENT_KEY, .action = YASL_KEY_PRESS, .mods = mods };
    e.key.key = key;
    e.key.codepoint = codepoint;
    e.key.shifted = shifted;
    e.key.text_input = YASL_KEY_TEXT_UNSPECIFIED;
    wui_tk_yasl_window_native_input(w, &e);
    wui_tk_input_event out;
    bool queued = wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out);
    assert(queued);
    assert(out.kind == WUI_TK_INPUT_KIND_KEY);
    return out.key;
}

/* A key that the global map binds still reaches the focused widget. Step 1 of
 * the input path queues the key only, so the widget sees the key before the
 * app command. */
static void bound_key_reaches_widget_test(void)
{
    fresh_window();
    struct yasl_event e = {
        .type = YASL_EVENT_KEY,
        .action = YASL_KEY_PRESS,
        .mods = YASL_MOD_CTRL | YASL_MOD_SHIFT,
    };
    e.key.key = YASL_KEY_T;
    e.key.codepoint = 't';
    e.key.text_input = YASL_KEY_TEXT_UNSPECIFIED;
    wui_tk_yasl_window_native_input(w, &e);

    wui_tk_input_event out;
    assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
    assert(out.kind == WUI_TK_INPUT_KIND_KEY);
    assert(out.key.key == WUI_TK_INPUT_KEY_NONE && out.key.codepoint == 't');
    assert(out.key.mods == (WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT));
    assert(!wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
}

/* An unconsumed Alt press inserts no native text, and no TEXT event comes.
 * The key label must reach the terminal encoder, which adds ESC. */
static void alt_key_label_test(void)
{
    fresh_window();
    struct yasl_event e = {
        .type = YASL_EVENT_KEY,
        .action = YASL_KEY_PRESS,
        .mods = YASL_MOD_ALT,
    };
    e.key.key = YASL_KEY_A;
    e.key.codepoint = 'a';
    e.key.shifted = 'A';
    e.key.text_input = YASL_KEY_TEXT_NONE;
    wui_tk_yasl_window_native_input(w, &e);
    wui_tk_input_event out;
    assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
    assert(out.kind == WUI_TK_INPUT_KIND_KEY);
    assert(out.key.text == 'a');
    assert(!out.key.text_deferred);
}

/* A key that native text input commits defers its label. The key goes out
 * with the TEXT event that follows it, and that event carries the text. */
static void commit_key_text_deferred_test(void)
{
    fresh_window();
    struct yasl_event e = { .type = YASL_EVENT_KEY, .action = YASL_KEY_PRESS };
    e.key.key = YASL_KEY_A;
    e.key.codepoint = 'a';
    e.key.shifted = 'A';
    e.key.text_input = YASL_KEY_TEXT_COMMIT;
    e.key.text_id = 7;
    wui_tk_yasl_window_native_input(w, &e);
    wui_tk_input_event out;
    assert(!wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));

    struct yasl_event text = {
        .type = YASL_EVENT_TEXT,
        .text = "a",
        .length = 1,
        .ime = { .key_id = 7 },
    };
    wui_tk_yasl_window_native_input(w, &text);
    assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
    assert(out.kind == WUI_TK_INPUT_KIND_KEY);
    assert(out.key.text == 0);
    assert(out.key.text_deferred);
    assert(out.key.text_len == 1 && !memcmp(out.key.text_utf8, "a", 1));
    wui_tk_input_event_release(&out);
}

/* Keypad Clear keeps its identity. */
static void keypad_clear_test(void)
{
    fresh_window();
    wui_tk_input_key_event k = feed_key(YASL_KEY_KP_CLEAR, 0, 0, 0);
    assert(k.key == WUI_TK_INPUT_KEY_KP_BEGIN);
    assert(k.keypad == WUI_TK_INPUT_KEY_KP_BEGIN);
}

/* Without a character label, keypad digits and decimal navigate. With a label,
 * each key preserves its digit or decimal identity. */
static void keypad_navigation_test(void)
{
    static const struct {
        enum yasl_key native;
        uint32_t digit;
        wui_tk_key nav;
        wui_tk_key num;
    } cases[] = {
        { YASL_KEY_KP_0, '0', WUI_TK_INPUT_KEY_KP_INSERT,    WUI_TK_INPUT_KEY_KP_0 },
        { YASL_KEY_KP_1, '1', WUI_TK_INPUT_KEY_KP_END,       WUI_TK_INPUT_KEY_KP_1 },
        { YASL_KEY_KP_2, '2', WUI_TK_INPUT_KEY_KP_DOWN,      WUI_TK_INPUT_KEY_KP_2 },
        { YASL_KEY_KP_3, '3', WUI_TK_INPUT_KEY_KP_PAGE_DOWN, WUI_TK_INPUT_KEY_KP_3 },
        { YASL_KEY_KP_4, '4', WUI_TK_INPUT_KEY_KP_LEFT,      WUI_TK_INPUT_KEY_KP_4 },
        { YASL_KEY_KP_5, '5', WUI_TK_INPUT_KEY_KP_BEGIN,     WUI_TK_INPUT_KEY_KP_5 },
        { YASL_KEY_KP_6, '6', WUI_TK_INPUT_KEY_KP_RIGHT,     WUI_TK_INPUT_KEY_KP_6 },
        { YASL_KEY_KP_7, '7', WUI_TK_INPUT_KEY_KP_HOME,      WUI_TK_INPUT_KEY_KP_7 },
        { YASL_KEY_KP_8, '8', WUI_TK_INPUT_KEY_KP_UP,        WUI_TK_INPUT_KEY_KP_8 },
        { YASL_KEY_KP_9, '9', WUI_TK_INPUT_KEY_KP_PAGE_UP,   WUI_TK_INPUT_KEY_KP_9 },
        { YASL_KEY_KP_DECIMAL, '.', WUI_TK_INPUT_KEY_KP_DELETE, WUI_TK_INPUT_KEY_KP_DECIMAL },
    };
    fresh_window();
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_input_key_event k = feed_key(cases[i].native, 0, 0, 0);
        assert(k.key == cases[i].nav);
        assert(k.keypad == cases[i].nav);
        assert(k.text == 0 && k.text_len == 0);

        k = feed_key(cases[i].native, cases[i].digit, 0, 0);
        assert(k.key == cases[i].num);
        assert(k.keypad == cases[i].num);
        assert(k.text == cases[i].digit);
    }
}

/* The Num Lock modifier reaches the queued key event as WUI_TK_INPUT_MOD_NUM. */
static void num_lock_modifier_test(void)
{
    fresh_window();
    wui_tk_input_key_event k = feed_key(YASL_KEY_KP_1, '1', 0, YASL_MOD_NUM_LOCK);
    assert(k.mods == WUI_TK_INPUT_MOD_NUM);
}

/* YASL_KEY_ISO_LEVEL3_SHIFT maps to WUI_TK_INPUT_KEY_ISO_LEVEL3_SHIFT without Alt. */
static void iso_level3_shift_test(void)
{
    fresh_window();
    wui_tk_input_key_event k = feed_key(YASL_KEY_ISO_LEVEL3_SHIFT, 0, 0, 0);
    assert(k.key == WUI_TK_INPUT_KEY_ISO_LEVEL3_SHIFT);
    assert(k.keypad == WUI_TK_INPUT_KEY_NONE);
    assert((k.mods & WUI_TK_INPUT_MOD_ALT) == 0);
}

/* Scroll source determines whether notches is set on input and pointer events. */
static void scroll_notches_test(void)
{
    static const struct {
        enum yasl_scroll_source source;
        bool want;
    } cases[] = {
        { YASL_SCROLL_WHEEL, true },
        { YASL_SCROLL_FINGER, false },
        { YASL_SCROLL_CONTINUOUS, false },
        { YASL_SCROLL_UNKNOWN, false },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        fresh_window();
        struct yasl_event event = {
            .type = YASL_EVENT_SCROLL,
            .scroll = { .lines_y = 0.125, .source = cases[i].source },
        };
        wui_tk_yasl_window_native_input(w, &event);
        wui_tk_input_event out;
        assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
        assert(out.kind == WUI_TK_INPUT_KIND_MOUSE && out.mouse.kind == WUI_TK_PTR_SCROLL);
        assert(out.mouse.notches == cases[i].want);
        wui_tk_pointer_event ptr = wui_tk_yasl_ui_pointer_from_input(&out.mouse);
        assert(ptr.notches == cases[i].want && !ptr.scroll_is_distance);
        assert(ptr.scroll_y == -0.125f && ptr.scroll_delta == -0.125f);
        assert(wui_tk_scroll_delta_px(&ptr, wui_tk_vec2f_splat(24)).y == 3.0f);
        wui_tk_input_event_release(&out);
    }
}

static void scroll_vector_test(void)
{
    fresh_window();
    wui_tk_yasl_window_test_apply_geometry(w, &(wui_tk_yasl_geometry_info){ .scale = 1.5 });
    wui_tk_input_queue *queue = wui_tk_yasl_window_input_queue(w);
    struct yasl_event e = {
        .type = YASL_EVENT_SCROLL, .x = 7, .y = 14, .mods = YASL_MOD_CTRL | YASL_MOD_SHIFT,
        .scroll = {
            .source = YASL_SCROLL_FINGER, .phase = YASL_SCROLL_END, .momentum = true,
            .lines_x = 0.25, .lines_y = -0.125, .pixels_x = 0.75, .pixels_y = -0.25,
        },
    };
    wui_tk_input_mouse_event m = feed(&e);
    wui_tk_input_event extra;
    assert(!wui_tk_input_queue_take(queue, &extra));
    assert(m.scroll_is_distance && !m.notches);
    assert(m.scroll_x == 1.125f && m.scroll_y == 0.375f);
    assert(m.button == WUI_TK_POINTER_WHEEL_RIGHT && m.scroll_delta == m.scroll_x);
    wui_tk_pointer_event p = wui_tk_yasl_ui_pointer_from_input(&m);
    assert(p.kind == WUI_TK_POINTER_SCROLL && p.device == WUI_TK_POINTER_DEVICE_MOUSE);
    assert(p.pos.x == 11 && p.pos.y == 21);
    assert(p.mods == (WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SHIFT));
    assert(p.scroll_is_distance && !p.notches);
    wui_tk_vec2f step = wui_tk_vec2f_make(12, 24);
    wui_tk_vec2f delta = wui_tk_scroll_delta_px(&p, step);
    assert(delta.x == 1.125f && delta.y == -0.375f);

    e.scroll.source = YASL_SCROLL_WHEEL;
    e.scroll.momentum = false;
    e.scroll.phase = YASL_SCROLL_PHASE_NONE;
    m = feed(&e);
    assert(!wui_tk_input_queue_take(queue, &extra));
    assert(!m.scroll_is_distance && m.notches);
    assert(m.scroll_x == 0.25f && m.scroll_y == 0.125f);
    p = wui_tk_yasl_ui_pointer_from_input(&m);
    delta = wui_tk_scroll_delta_px(&p, step);
    assert(delta.x == 3 && delta.y == -3);

    e.scroll = (struct yasl_scroll_event){ .source = YASL_SCROLL_FINGER, .phase = YASL_SCROLL_END };
    wui_tk_yasl_window_native_input(w, &e);
    assert(!wui_tk_input_queue_take(queue, &extra));
}

/* Caps Lock changes letter keys only. Shift cancels it on letters. */
static void caps_lock_key_text_test(void)
{
    fresh_window();
    static const struct {
        enum yasl_key key;
        uint32_t cp, shifted;
        unsigned mods;
        uint32_t want;
    } cases[] = {
        { YASL_KEY_1, '1', '!', YASL_MOD_CAPS, '1' },
        { YASL_KEY_A, 'a', 'A', YASL_MOD_CAPS, 'A' },
        { YASL_KEY_A, 'a', 'A', YASL_MOD_CAPS | YASL_MOD_SHIFT, 'a' },
        /* s-cedilla on a Turkish layout sits on the US ';' key. */
        { YASL_KEY_SEMICOLON, 0x15Fu, 0x15Eu, YASL_MOD_CAPS, 0x15Eu },
        { YASL_KEY_SEMICOLON, 0x15Fu, 0x15Eu, YASL_MOD_CAPS | YASL_MOD_SHIFT, 0x15Fu },
        /* e-acute on an AZERTY layout sits on the '2' key. Its shifted label is ASCII. */
        { YASL_KEY_2, 0xE9u, '2', YASL_MOD_CAPS, 0xE9u },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_input_key_event k = feed_key(cases[i].key, cases[i].cp, cases[i].shifted, cases[i].mods);
        assert(k.text == cases[i].want);
        assert(wui_tk_yasl_ui_key_from_input(&k).text == cases[i].want);
    }
}

/* Builds a DROP RELEASE event with `length` bytes of `text` and type `mime`. */
static struct yasl_event drop_release(
    const char *mime,
    const char *text,
    size_t length)
{
    struct yasl_event e = {
        .type = YASL_EVENT_DROP,
        .action = YASL_DROP_RELEASE,
        .x = 12,
        .y = 34,
        .text = text,
        .length = length,
    };
    snprintf(e.drop.mime, sizeof(e.drop.mime), "%s", mime);
    return e;
}

/* Takes the next queued event. It must be a paste of `text`. */
static void expect_paste(const char *text)
{
    wui_tk_input_event out;
    assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
    assert(out.kind == WUI_TK_INPUT_KIND_PASTE);
    assert(out.paste.len == strlen(text));
    assert(memcmp(out.paste.data, text, out.paste.len) == 0);
    wui_tk_input_event_release(&out);
}

/* Takes the next queued event. It must be a drop of type `mime` with
 * payload `data`. No paste is queued. */
static void expect_drop(const char *mime, const char *data, size_t len)
{
    wui_tk_input_event out;
    assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
    assert(out.kind == WUI_TK_INPUT_KIND_DROP);
    assert(!strcmp(out.drop_type.mime, mime));
    assert(out.drop_type.len == len);
    assert(out.drop_type.pos.x == 12 && out.drop_type.pos.y == 34);
    assert(!memcmp(out.drop_type.data, data, len));
    wui_tk_input_event_release(&out);
    assert(!wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
}

/* An image drop writes no file. It stays a drop of its own type. */
static void image_drop_writes_no_file_test(void)
{
    static const char image_bytes[] = { 'P', 'N', 'G', 0, 1, 0, 2, 'x' };
    char runtime[PATH_MAX];
    assert(wui_tk_test_temp_dir(runtime, sizeof(runtime), "wui-tk-drop-XXXXXX"));
    assert(setenv("XDG_RUNTIME_DIR", runtime, 1) == 0);

    fresh_window();
    struct yasl_event e = drop_release("image/png", image_bytes, sizeof(image_bytes));
    wui_tk_yasl_window_native_input(w, &e);
    expect_drop("image/png", image_bytes, sizeof(image_bytes));
    assert(wui_tk_yasl_drop_save_image("image/png", image_bytes, sizeof(image_bytes)) == NULL);
    wui_tk_yasl_drop_cleanup();

    char drops[PATH_MAX + 32];
    snprintf(drops, sizeof(drops), "%s/wui_tk", runtime);
    assert(access(drops, F_OK) != 0);
    assert(rmdir(runtime) == 0);
}

/* Text drops paste like clipboard text, for each text type. */
static void text_drop_pastes_test(void)
{
    static const char text[] = "caf\xc3\xa9 \xe2\x9c\x93\n";
    static const char *const types[] = {
        "text/plain;charset=utf-8", "UTF8_STRING", "text/plain",
    };
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        fresh_window();
        struct yasl_event e = drop_release(types[i], text, sizeof(text) - 1);
        wui_tk_yasl_window_native_input(w, &e);
        expect_paste(text);
    }
}

/* A uri list with no local file stays a uri list drop. It is not text, so it
 * never becomes a paste. */
static void web_uri_list_stays_a_uri_list_test(void)
{
    fresh_window();
    static const char link[] = "https://example.com/a.png\r\n";
    struct yasl_event e = drop_release("text/uri-list", link, sizeof(link) - 1);
    wui_tk_yasl_window_native_input(w, &e);
    expect_drop("text/uri-list", link, sizeof(link) - 1);

    fresh_window();
    static const char list[] = "# copied from a browser\r\n"
                               "https://example.com/a.png\r\n"
                               "\r\n"
                               "https://example.com/b.png\r\n";
    e = drop_release("text/uri-list", list, sizeof(list) - 1);
    wui_tk_yasl_window_native_input(w, &e);
    expect_drop("text/uri-list", list, sizeof(list) - 1);
}

/* A uri list with a local file queues the list as a file drop. */
static void local_uri_list_drops_files_test(void)
{
    fresh_window();
    static const char list[] = "file:///tmp/x\r\n";
    struct yasl_event e = drop_release("text/uri-list", list, sizeof(list) - 1);
    wui_tk_yasl_window_native_input(w, &e);
    wui_tk_input_event out;
    assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
    assert(out.kind == WUI_TK_INPUT_KIND_DROP_FILES);
    assert(out.drop.len == sizeof(list) - 1);
    assert(memcmp(out.drop.data, list, out.drop.len) == 0);
    wui_tk_input_event_release(&out);
}

/* A drop of another data type keeps that type. A drop with no payload
 * queues no payload. It queues only a LEAVE, which ends the drag. */
static void other_drops_keep_their_type_test(void)
{
    static const char json[] = "{}";

    fresh_window();
    struct yasl_event e = drop_release("application/json", json, sizeof(json) - 1);
    wui_tk_yasl_window_native_input(w, &e);
    expect_drop("application/json", json, sizeof(json) - 1);

    fresh_window();
    e = drop_release("image/png", json, 0);
    wui_tk_yasl_window_native_input(w, &e);
    wui_tk_input_event out;
    assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
    assert(out.kind == WUI_TK_INPUT_KIND_DRAG && out.drop_type.leave);
    wui_tk_input_event_release(&out);
    assert(!wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
}

/* A composition event keeps its range and its revision. */
static void composition_keeps_revision_test(void)
{
    fresh_window();
    struct yasl_event e = {
        .type = YASL_EVENT_COMPOSITION,
        .text = "\xe6\xbc\xa2",
        .length = 3,
        .ime = { .begin = 1, .end = 2, .revision = 7 },
    };
    wui_tk_yasl_window_native_input(w, &e);
    wui_tk_input_event out;
    assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
    assert(out.kind == WUI_TK_INPUT_KIND_IME);
    assert(!out.ime.edit);
    assert(out.ime.len == 3 && !memcmp(out.ime.data, "\xe6\xbc\xa2", 3));
    assert(out.ime.begin == 1 && out.ime.end == 2);
    assert(out.ime.revision == 7);
    wui_tk_input_event_release(&out);

    /* A text edit with a nonzero revision queues only the range-bearing IME
     * edit (no duplicate TEXT event); a zero revision falls back to TEXT. */
    struct yasl_event edit = {
        .type = YASL_EVENT_TEXT_EDIT,
        .text = "\xe6\xbc\xa2\xe5\xad\x97",
        .length = 6,
        .ime = { .begin = 0, .end = 3, .revision = 9 },
    };
    wui_tk_yasl_window_native_input(w, &edit);
    int ime_count = 0;
    int text_count = 0;
    while (wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out)) {
        if (out.kind == WUI_TK_INPUT_KIND_IME) {
            ime_count++;
            assert(out.ime.edit);
            assert(out.ime.end == 3 && out.ime.revision == 9);
        } else if (out.kind == WUI_TK_INPUT_KIND_TEXT) {
            text_count++;
        }
        wui_tk_input_event_release(&out);
    }
    assert(ime_count == 1 && text_count == 0);

    edit.ime.revision = 0;
    wui_tk_yasl_window_native_input(w, &edit);
    assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
    assert(out.kind == WUI_TK_INPUT_KIND_TEXT && out.text.len == 6);
    wui_tk_input_event_release(&out);
    assert(!wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
}

static void pointer_click_count_test(void)
{
    fresh_window();
    struct yasl_event e = yasl_pointer(YASL_POINTER_DOWN, YASL_BUTTON_PRIMARY, primary);
    e.pointer.click_count = 3u;
    wui_tk_input_mouse_event m = feed(&e);
    assert(m.kind == WUI_TK_PTR_PRESS && m.clicks == 3u);

    e = yasl_pointer(YASL_POINTER_UP, YASL_BUTTON_PRIMARY, 0u);
    e.pointer.click_count = 300u;
    m = feed(&e);
    assert(m.kind == WUI_TK_PTR_RELEASE && m.clicks == UINT8_MAX);

    e = yasl_pointer(YASL_POINTER_MOVE, 0u, 0u);
    e.pointer.click_count = 2u;
    m = feed(&e);
    assert(m.kind == WUI_TK_PTR_MOTION && m.clicks == 0u);
}

/* A paste of copied files keeps its content type. Copied text has none. */
static void file_paste_keeps_type_test(void)
{
    static const char paths[] = "/tmp/a b\n/tmp/c";
    for (int files = 0; files < 2; files++) {
        struct yasl_event event = {
            .type = YASL_EVENT_CLIPBOARD, .action = YASL_TRANSFER_OK,
            .text = paths, .length = sizeof paths - 1,
            .clipboard.content = files ? YASL_CLIPBOARD_FILE_PATHS : YASL_CLIPBOARD_TEXT,
        };
        wui_tk_yasl_window_native_input(w, &event);
        wui_tk_input_event out;
        assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
        assert(out.kind == WUI_TK_INPUT_KIND_PASTE && !out.paste.dropped);
        assert(out.paste.file_paths == (files != 0));
        assert(out.paste.len == sizeof paths - 1 && !memcmp(out.paste.data, paths, out.paste.len));
        wui_tk_input_event_release(&out);
    }
}

static void nonfinite_and_invalid_native_input_test(void)
{
    fresh_window();
    struct yasl_event ptr = {
        .type = YASL_EVENT_POINTER,
        .action = YASL_POINTER_MOVE,
        .x = NAN,
        .y = 1e30,
    };
    wui_tk_input_mouse_event m = feed(&ptr);
    assert(m.pos.x == 0 && m.pos.y == INT32_MAX);

    struct yasl_event pen = {
        .type = YASL_EVENT_PEN,
        .action = YASL_PEN_MOVE,
        .x = -1e30,
        .y = INFINITY,
        .pen = { .pressure = NAN, .tilt_x = NAN, .tilt_y = INFINITY },
    };
    m = feed(&pen);
    assert(m.pos.x == INT32_MIN && m.pos.y == 0);
    assert(m.pen.pressure == 0u && m.pen.tilt_x == 0 && m.pen.tilt_y == 0);

    struct yasl_event comp = {
        .type = YASL_EVENT_COMPOSITION,
        .text = "ab",
        .length = 2u,
        .ime = { .begin = SIZE_MAX, .end = SIZE_MAX, .revision = 3u },
    };
    wui_tk_yasl_window_native_input(w, &comp);
    wui_tk_input_event out;
    assert(wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
    assert(out.kind == WUI_TK_INPUT_KIND_IME);
    assert(out.ime.begin == INT_MAX && out.ime.end == INT_MAX);
    wui_tk_input_event_release(&out);

    /* Key + NULL text payload with non-zero length must not dereference NULL in memcpy. */
    struct yasl_event key = {
        .type = YASL_EVENT_KEY,
        .action = YASL_KEY_PRESS,
        .key = { .key = YASL_KEY_A, .text_id = 42u },
    };
    wui_tk_yasl_window_native_input(w, &key);
    struct yasl_event bad_text = {
        .type = YASL_EVENT_TEXT,
        .text = NULL,
        .length = 5u,
        .ime = { .key_id = 42u },
    };
    wui_tk_yasl_window_native_input(w, &bad_text);
    assert(!wui_tk_input_queue_take(wui_tk_yasl_window_input_queue(w), &out));
}

int main(void)
{
    drag_survives_second_button_test();
    drag_moves_to_other_held_button_test();
    drag_keeps_starting_button_test();
    pen_contact_test();
    caps_lock_key_text_test();
    bound_key_reaches_widget_test();
    alt_key_label_test();
    commit_key_text_deferred_test();
    keypad_clear_test();
    image_drop_writes_no_file_test();
    text_drop_pastes_test();
    file_paste_keeps_type_test();
    web_uri_list_stays_a_uri_list_test();
    local_uri_list_drops_files_test();
    other_drops_keep_their_type_test();
    composition_keeps_revision_test();
    pointer_click_count_test();
    keypad_navigation_test();
    num_lock_modifier_test();
    iso_level3_shift_test();
    scroll_notches_test();
    scroll_vector_test();
    nonfinite_and_invalid_native_input_test();
    if (w) {
        wui_tk_yasl_window_destroy(w);
        w = NULL;
    }
    return 0;
}
