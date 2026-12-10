#include "wui_tk/host_sdl3.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#include <SDL3/SDL.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

struct action_probe {
    int count;
    uint32_t last_kind;
    int32_t last_id;
    uint32_t last_modifiers;
    wui_tk_vec2i last_pos;
};

static bool on_action_probe(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    (void)source;
    struct action_probe *p = (struct action_probe *)userdata;
    p->count++;
    p->last_kind = action->kind;
    p->last_id = action->id;
    p->last_modifiers = action->modifiers;
    p->last_pos = action->pos;
    return true;
}

struct event_probe {
    int window_focus_count;
    uint8_t last_window_focused;
    int composition_count;
    int32_t comp_begin;
    int32_t comp_end;
    size_t comp_len;
    int key_count;
    uint8_t last_key;
    uint32_t last_key_text;
    uint8_t last_text_deferred;
    int drop_count;
    char drop_path[64];
};

static bool on_event_probe(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata) {
    (void)widget;
    struct event_probe *p = (struct event_probe *)userdata;
    if (event->kind == WUI_TK_EVENT_WINDOW_FOCUS) {
        p->window_focus_count++;
        p->last_window_focused = event->data.window_focused;
        return true;
    }
    if (event->kind == WUI_TK_EVENT_COMPOSITION) {
        p->composition_count++;
        p->comp_begin = event->data.ime.begin;
        p->comp_end = event->data.ime.end;
        p->comp_len = event->data.ime.len;
        return true;
    }
    if (event->kind == WUI_TK_EVENT_KEY) {
        p->key_count++;
        p->last_key = event->data.key.key;
        p->last_key_text = event->data.key.text;
        p->last_text_deferred = event->data.key.text_deferred;
        return true;
    }
    if (event->kind == WUI_TK_EVENT_DROP_FILES) {
        p->drop_count++;
        size_t n = event->data.text.len < sizeof(p->drop_path) - 1u
            ? event->data.text.len : sizeof(p->drop_path) - 1u;
        if (n > 0u) {
            memcpy(p->drop_path, event->data.text.data, n);
        }
        p->drop_path[n] = '\0';
        return true;
    }
    return false;
}

static void test_null_and_unmapped_events(void) {
    wui_tk_surface_host zero_host = wui_tk_host_sdl3_surface_host(NULL, NULL);
    assert(zero_host.copy_text == NULL && zero_host.paste_text == NULL);
    assert(zero_host.set_text_input == NULL && zero_host.userdata == NULL);

    wui_tk_host_sdl3_surface_state state = {0};
    wui_tk_surface_host host = wui_tk_host_sdl3_surface_host(&state, NULL);
    assert(host.copy_text != NULL && host.paste_text != NULL);
    assert(host.set_text_input != NULL && host.double_click_interval_ms != NULL);
    assert(host.userdata == &state);
    assert(state.dpr == 1.0f);
    assert(host.double_click_interval_ms(&state) > 0u);

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, NULL);

    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_QUIT;
    assert(!wui_tk_host_sdl3_dispatch_surface_event(NULL, &surface, &ev));
    assert(!wui_tk_host_sdl3_dispatch_surface_event(&state, NULL, &ev));
    assert(!wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, NULL));
    assert(!wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));

    ev.type = SDL_EVENT_USER;
    assert(!wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));

    wui_tk_surface_destroy(&surface);
}

static void test_pointer_dpr_clicks_and_modifiers(void) {
    wui_tk_host_sdl3_surface_state state = {0};
    wui_tk_surface_host host = wui_tk_host_sdl3_surface_host(&state, NULL);
    state.dpr = 2.0f;

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, NULL);
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".root { flex-direction: column; align-items: start; }"
        ".btn { width: 100px; height: 40px; }"
        ".in { width: 160px; height: 30px; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_scale(
        &surface, (wui_tk_css_scale_ctx){ .dpi_scale = 2.0f, .cell_w = 16.0f, .cell_h = 32.0f });

    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(root != NULL);
    assert(wui_tk_widget_set_class(root, "root") == WUI_TK_OK);
    wui_tk_button *btn = wui_tk_button_new(root, "Action");
    wui_tk_input *in = wui_tk_input_new(root, "hello world");
    assert(btn != NULL && in != NULL);
    assert(wui_tk_widget_set_class(wui_tk_button_widget(btn), "btn") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(wui_tk_input_widget(in), "in") == WUI_TK_OK);
    wui_tk_button_set_action_id(btn, 7);

    struct action_probe probe = {0};
    wui_tk_widget_set_action_handler(root, on_action_probe, &probe);
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(400, 200));
    wui_tk_surface_prepare(&surface);

    /* Button is 200x80 physical px (100x40 logical at 2x DPR). Motion at logical (50, 20)
     * lands at physical (100, 40) inside the button and sets :hover. */
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_MOTION;
    ev.motion.x = 50.0f;
    ev.motion.y = 20.0f;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert((wui_tk_widget_style_pseudo(wui_tk_button_widget(btn)) & WUI_TK_CSS_PSEUDO_HOVER) != 0u);

    /* Mouse leave clears hover. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert((wui_tk_widget_style_pseudo(wui_tk_button_widget(btn)) & WUI_TK_CSS_PSEUDO_HOVER) == 0u);

    /* Shift+click delivers WUI_TK_UI_MOD_SHIFT in the dispatched wui_tk_action. */
    SDL_SetModState(SDL_KMOD_LSHIFT);
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    ev.button.button = SDL_BUTTON_LEFT;
    ev.button.clicks = 1;
    ev.button.x = 50.0f;
    ev.button.y = 20.0f;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(probe.count == 1 && probe.last_kind == WUI_TK_ACTION_ACTIVATE);
    assert(probe.last_id == 7 && probe.last_modifiers == WUI_TK_UI_MOD_SHIFT);

    /* Alt+click delivers WUI_TK_UI_MOD_ALT. */
    SDL_SetModState(SDL_KMOD_LALT);
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(probe.count == 2 && probe.last_modifiers == WUI_TK_UI_MOD_ALT);

    /* Double-click (clicks 1 then clicks 2) on the input selects the word under the pointer. */
    SDL_SetModState(SDL_KMOD_NONE);
    wui_tk_rect2i ib = wui_tk_widget_bounds(wui_tk_input_widget(in));
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    ev.button.button = SDL_BUTTON_LEFT;
    ev.button.clicks = 1;
    ev.button.x = (float)(ib.x + wui_tk_input_text_inset(in) + 24) / 2.0f;
    ev.button.y = (float)(ib.y + ib.height / 2) / 2.0f;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    ev.button.clicks = 2;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    size_t sel_s = 0u, sel_e = 0u;
    assert(wui_tk_input_selection(in, &sel_s, &sel_e) && sel_s == 0u && sel_e == 5u);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(root);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_mouse_wheel_scrolling(void) {
    wui_tk_host_sdl3_surface_state state = {0};
    wui_tk_surface_host host = wui_tk_host_sdl3_surface_host(&state, NULL);
    state.dpr = 2.0f;

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, NULL);
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".scroller { overflow: auto; width: 100px; height: 60px; }"
        ".content { width: 300px; height: 300px; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_scale(
        &surface, (wui_tk_css_scale_ctx){ .dpi_scale = 2.0f, .cell_w = 16.0f, .cell_h = 32.0f });

    wui_tk_widget *scroller = wui_tk_column_new(NULL);
    wui_tk_widget *content = wui_tk_row_new(scroller);
    assert(scroller != NULL && content != NULL);
    assert(wui_tk_widget_set_class(scroller, "scroller") == WUI_TK_OK);
    assert(wui_tk_widget_set_class(content, "content") == WUI_TK_OK);

    struct action_probe probe = {0};
    wui_tk_widget_set_action_handler(scroller, on_action_probe, &probe);
    assert(wui_tk_surface_set_root(&surface, scroller));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 120));
    wui_tk_surface_prepare(&surface);

    /* Scroll down (negative y in SDL3). */
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_WHEEL;
    ev.wheel.y = -2.0f;
    ev.wheel.mouse_x = 40.0f;
    ev.wheel.mouse_y = 30.0f;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    wui_tk_vec2i off1 = wui_tk_widget_scroll_offset(scroller);
    assert(off1.y > 0 && probe.last_kind == WUI_TK_ACTION_SCROLL);

    /* Scroll right (positive x in SDL3). */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_WHEEL;
    ev.wheel.x = 2.0f;
    ev.wheel.mouse_x = 40.0f;
    ev.wheel.mouse_y = 30.0f;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    wui_tk_vec2i off2 = wui_tk_widget_scroll_offset(scroller);
    assert(off2.x > 0);

    /* Flipped vertical wheel with negative y scrolls back up. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_WHEEL;
    ev.wheel.y = -2.0f;
    ev.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
    ev.wheel.mouse_x = 40.0f;
    ev.wheel.mouse_y = 30.0f;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    wui_tk_vec2i off3 = wui_tk_widget_scroll_offset(scroller);
    assert(off3.y < off1.y);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(scroller);
    wui_tk_css_sheet_clear(&sheet);
}

struct wheel_capture {
    int count;
    wui_tk_pointer_event events[4];
};

static bool on_wheel_capture(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata) {
    (void)widget;
    if (event->kind == WUI_TK_EVENT_POINTER &&
        event->data.pointer.kind == WUI_TK_POINTER_SCROLL) {
        struct wheel_capture *cap = (struct wheel_capture *)userdata;
        if (cap->count < 4) {
            cap->events[cap->count] = event->data.pointer;
        }
        cap->count++;
        return true;
    }
    return false;
}

static void test_mouse_wheel_diagonal_and_nan(void) {
    wui_tk_host_sdl3_surface_state state = {0};
    wui_tk_surface_host host = wui_tk_host_sdl3_surface_host(&state, NULL);
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, NULL);

    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    struct wheel_capture cap = {0};
    wui_tk_widget_set_event_handler(&root, on_wheel_capture, &cap);
    assert(wui_tk_surface_set_root(&surface, &root));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 120));
    wui_tk_surface_prepare(&surface);

    /* Diagonal wheel emits one vertical event (scroll_x == 0) and one horizontal event
     * (scroll_y == 0) without duplicating both axes on each event. */
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_WHEEL;
    ev.wheel.x = 2.5f;
    ev.wheel.y = -3.0f;
    ev.wheel.mouse_x = 50.0f;
    ev.wheel.mouse_y = 40.0f;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(cap.count == 2);
    assert(cap.events[0].button == (uint32_t)WUI_TK_POINTER_WHEEL_DOWN);
    assert(cap.events[0].scroll_x == 0.0f && fabsf(cap.events[0].scroll_y - (-3.0f)) < 1e-6f);
    assert(cap.events[1].button == (uint32_t)WUI_TK_POINTER_WHEEL_RIGHT);
    assert(fabsf(cap.events[1].scroll_x - 2.5f) < 1e-6f && cap.events[1].scroll_y == 0.0f);

    /* NaN deltas are ignored per axis without dispatching bogus wheel events. */
    cap.count = 0;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_MOUSE_WHEEL;
    ev.wheel.x = NAN;
    ev.wheel.y = NAN;
    ev.wheel.mouse_x = 50.0f;
    ev.wheel.mouse_y = 40.0f;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(cap.count == 0);

    ev.wheel.x = NAN;
    ev.wheel.y = 1.5f;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(cap.count == 1);
    assert(cap.events[0].button == (uint32_t)WUI_TK_POINTER_WHEEL_UP);
    assert(cap.events[0].scroll_x == 0.0f && fabsf(cap.events[0].scroll_y - 1.5f) < 1e-6f);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

static void test_keyboard_keypad_deferred_text_and_ime(void) {
    wui_tk_host_sdl3_surface_state state = {0};
    wui_tk_surface_host host = wui_tk_host_sdl3_surface_host(&state, NULL);

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, NULL);
    wui_tk_widget *root = wui_tk_column_new(NULL);
    wui_tk_input *in = wui_tk_input_new(root, "");
    assert(root != NULL && in != NULL);
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 60));
    wui_tk_surface_prepare(&surface);

    /* Focusing the input activates IME text input in state. */
    wui_tk_surface_focus(&surface, wui_tk_input_widget(in));
    assert(state.text_input_active);

    /* Keydown while IME text input is active marks text_deferred = 1 so the input waits
     * for SDL_EVENT_TEXT_INPUT instead of double-inserting the character. */
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_KEY_DOWN;
    ev.key.key = SDLK_A;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(strcmp(wui_tk_input_text(in), "") == 0);

    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_TEXT_INPUT;
    ev.text.text = "a";
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(strcmp(wui_tk_input_text(in), "a") == 0);

    /* Unfocusing clears text_input_active. */
    wui_tk_surface_focus(&surface, NULL);
    assert(!state.text_input_active);

    /* Attach an event probe to a focusable custom widget to inspect keypad and IME events. */
    wui_tk_widget custom = {0};
    wui_tk_widget_init(&custom, NULL, NULL);
    wui_tk_widget_set_focusable(&custom, true);
    struct event_probe ep = {0};
    wui_tk_widget_set_event_handler(&custom, on_event_probe, &ep);
    assert(wui_tk_widget_add_child(root, &custom));
    wui_tk_surface_focus(&surface, &custom);

    /* Keypad operators and digits. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_KEY_DOWN;
    ev.key.key = SDLK_KP_PLUS;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(ep.last_key == WUI_TK_UI_KEY_CHAR && ep.last_key_text == '+');
    assert(ep.last_text_deferred == 0u);

    ev.key.key = SDLK_KP_MINUS;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(ep.last_key == WUI_TK_UI_KEY_CHAR && ep.last_key_text == '-');

    ev.key.key = SDLK_KP_0;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(ep.last_key == WUI_TK_UI_KEY_CHAR && ep.last_key_text == '0');

    ev.key.key = SDLK_KP_5;
    ev.key.mod = SDL_KMOD_NUM;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(ep.last_key == WUI_TK_UI_KEY_CHAR && ep.last_key_text == '5');

    ev.key.mod = SDL_KMOD_NONE;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(ep.last_key == WUI_TK_UI_KEY_NONE && ep.last_key_text == 0u);

    /* IME composition converts UTF-8 character offsets to byte offsets ("café": 4 chars, 5 bytes). */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_TEXT_EDITING;
    ev.edit.text = "caf\xC3\xA9";
    ev.edit.start = 3;
    ev.edit.length = 1;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(ep.composition_count == 1);
    assert(ep.comp_len == 5u && ep.comp_begin == 3 && ep.comp_end == 5);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(root);
}

static void test_window_focus_resize_scale_and_file_drop(void) {
    wui_tk_host_sdl3_surface_state state = {0};
    wui_tk_surface_host host = wui_tk_host_sdl3_surface_host(&state, NULL);
    state.dpr = 2.0f;

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, NULL);
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    struct event_probe ep = {0};
    wui_tk_widget_set_event_handler(&root, on_event_probe, &ep);
    assert(wui_tk_surface_set_root(&surface, &root));

    /* Window resize scales logical size by DPR when window is NULL. */
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_WINDOW_RESIZED;
    ev.window.data1 = 400;
    ev.window.data2 = 300;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    wui_tk_vec2i vp = wui_tk_surface_viewport(&surface);
    assert(vp.x == 800 && vp.y == 600);

    /* Pixel size change applies physical pixels directly. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
    ev.window.data1 = 640;
    ev.window.data2 = 480;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    vp = wui_tk_surface_viewport(&surface);
    assert(vp.x == 640 && vp.y == 480);

    /* Display scale change updates surface DPI scale. */
    state.dpr = 1.5f;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(fabsf(wui_tk_surface_scale(&surface).dpi_scale - 1.5f) < 1e-5f);

    /* Window focus gained and lost. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(ep.window_focus_count == 1 && ep.last_window_focused == 1u);

    ev.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(ep.window_focus_count == 2 && ep.last_window_focused == 0u);

    /* File drop scales logical coordinates by DPR and delivers WUI_TK_EVENT_DROP_FILES. */
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_DROP_FILE;
    ev.drop.data = "/media/clip.mp4";
    ev.drop.x = 100.0f;
    ev.drop.y = 80.0f;
    assert(wui_tk_host_sdl3_dispatch_surface_event(&state, &surface, &ev));
    assert(ep.drop_count == 1 && strcmp(ep.drop_path, "/media/clip.mp4") == 0);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

int main(void) {
    test_null_and_unmapped_events();
    test_pointer_dpr_clicks_and_modifiers();
    test_mouse_wheel_scrolling();
    test_mouse_wheel_diagonal_and_nan();
    test_keyboard_keypad_deferred_text_and_ime();
    test_window_focus_resize_scale_and_file_drop();
    wui_tk_ui_shutdown();
    puts("PASS: host_sdl3 surface dispatch tests");
    return 0;
}
