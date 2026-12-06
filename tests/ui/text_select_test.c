#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <string.h>

#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#define WORD_X 60

typedef struct select_fixture {
    wui_tk_surface surface;
    wui_tk_label label;
    wui_tk_input input;
} select_fixture;

typedef struct selected_text {
    char text[64];
    bool empty;
} selected_text;

typedef struct click_gestures {
    selected_text one;
    selected_text two;
    selected_text three;
} click_gestures;

static void init_fixture(
    select_fixture *f,
    wui_tk_widget *root,
    const wui_tk_surface_host *host) {
    wui_tk_surface_init(&f->surface, host, NULL);
    wui_tk_surface_set_scale(&f->surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    assert(wui_tk_surface_set_root(&f->surface, root));
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(240, 48));
}

static void destroy_fixture(select_fixture *f) {
    wui_tk_surface_set_root(&f->surface, NULL);
    wui_tk_surface_destroy(&f->surface);
    if (f->label.widget.ops) {
        wui_tk_widget_destroy(wui_tk_label_widget(&f->label));
    }
    if (f->input.widget.ops) {
        wui_tk_widget_destroy(wui_tk_input_widget(&f->input));
    }
}

static selected_text label_selected(const wui_tk_label *label) {
    selected_text out = { .empty = true };
    size_t lo = 0u, hi = 0u;
    if (!wui_tk_label_selection(label, &lo, &hi) || hi - lo >= sizeof(out.text)) {
        return out;
    }
    memcpy(out.text, wui_tk_label_text(label) + lo, hi - lo);
    out.empty = false;
    return out;
}

static selected_text input_selected(const wui_tk_input *in) {
    selected_text out = { .empty = true };
    size_t lo = 0u, hi = 0u;
    if (!wui_tk_input_selection(in, &lo, &hi) || hi - lo >= sizeof(out.text)) {
        return out;
    }
    memcpy(out.text, wui_tk_input_text(in) + lo, hi - lo);
    out.empty = false;
    return out;
}

static bool pointer_ev_ex(
    select_fixture *f,
    wui_tk_pointer_kind kind,
    wui_tk_vec2i pos,
    uint64_t time,
    uint32_t button,
    uint8_t clicks) {
    wui_tk_ui_event event = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = (uint32_t)kind,
        .pos = pos,
        .button = button,
        .clicks = clicks,
    }, time);
    return wui_tk_surface_dispatch(&f->surface, &event);
}

static bool pointer_ev(
    select_fixture *f,
    wui_tk_pointer_kind kind,
    wui_tk_vec2i pos,
    uint64_t time) {
    return pointer_ev_ex(f, kind, pos, time, WUI_TK_POINTER_BUTTON_PRIMARY, 0u);
}

static void click_at_ex(
    select_fixture *f,
    wui_tk_vec2i pos,
    uint64_t time,
    uint32_t button,
    uint8_t clicks) {
    assert(pointer_ev_ex(f, WUI_TK_POINTER_PRESS, pos, time, button, clicks));
    assert(pointer_ev_ex(f, WUI_TK_POINTER_RELEASE, pos, time + 1u, button, clicks));
}

static void click_at(select_fixture *f, wui_tk_vec2i pos, uint64_t time) {
    click_at_ex(f, pos, time, WUI_TK_POINTER_BUTTON_PRIMARY, 0u);
}

static click_gestures run_clicks(
    select_fixture *f,
    int32_t x,
    selected_text (*selected)(select_fixture *)) {
    wui_tk_vec2i word = { .x = x, .y = 8 };
    click_gestures g;
    click_at(f, word, 100u);
    g.one = selected(f);
    click_at(f, word, 200u);
    g.two = selected(f);
    click_at(f, word, 300u);
    g.three = selected(f);
    return g;
}

static selected_text label_of(select_fixture *f) {
    return label_selected(&f->label);
}

static selected_text input_of(select_fixture *f) {
    return input_selected(&f->input);
}

static void click_gestures_match_test(void) {
    select_fixture f = {0};
    click_gestures label, input;
    wui_tk_label_init(&f.label);
    assert(wui_tk_label_set_text(&f.label, "Hello caf\xC3\xA9 world") == WUI_TK_OK);
    wui_tk_label_set_selectable(&f.label, true);
    init_fixture(&f, wui_tk_label_widget(&f.label), NULL);
    label = run_clicks(&f, WORD_X, label_of);
    destroy_fixture(&f);

    wui_tk_input_init(&f.input);
    assert(wui_tk_input_set_text(&f.input, "Hello caf\xC3\xA9 world") == WUI_TK_OK);
    init_fixture(&f, wui_tk_input_widget(&f.input), NULL);
    input = run_clicks(&f, wui_tk_input_text_inset(&f.input) + WORD_X, input_of);
    destroy_fixture(&f);

    assert(label.one.empty && input.one.empty);
    assert(!label.two.empty && strcmp(label.two.text, "caf\xC3\xA9") == 0);
    assert(strcmp(label.two.text, input.two.text) == 0);
    assert(!label.three.empty && strcmp(label.three.text, "Hello caf\xC3\xA9 world") == 0);
    assert(strcmp(label.three.text, input.three.text) == 0);
}

static void single_line_wraps_on_fourth_click_test(void) {
    select_fixture f = {0};
    wui_tk_vec2i word = { .x = WORD_X, .y = 8 };

    wui_tk_label_init(&f.label);
    assert(wui_tk_label_set_text(&f.label, "Hello caf\xC3\xA9 world") == WUI_TK_OK);
    wui_tk_label_set_selectable(&f.label, true);
    init_fixture(&f, wui_tk_label_widget(&f.label), NULL);
    click_at(&f, word, 100u);
    assert(label_selected(&f.label).empty);
    click_at(&f, word, 200u);
    assert(strcmp(label_selected(&f.label).text, "caf\xC3\xA9") == 0);
    click_at(&f, word, 300u);
    assert(strcmp(label_selected(&f.label).text, "Hello caf\xC3\xA9 world") == 0);
    click_at(&f, word, 400u);
    assert(label_selected(&f.label).empty);
    destroy_fixture(&f);

    wui_tk_input_init(&f.input);
    assert(wui_tk_input_set_text(&f.input, "Hello caf\xC3\xA9 world") == WUI_TK_OK);
    init_fixture(&f, wui_tk_input_widget(&f.input), NULL);
    wui_tk_vec2i in_word = { .x = wui_tk_input_text_inset(&f.input) + WORD_X, .y = 8 };
    click_at(&f, in_word, 100u);
    assert(input_selected(&f.input).empty);
    click_at(&f, in_word, 200u);
    assert(strcmp(input_selected(&f.input).text, "caf\xC3\xA9") == 0);
    click_at(&f, in_word, 300u);
    assert(strcmp(input_selected(&f.input).text, "Hello caf\xC3\xA9 world") == 0);
    click_at(&f, in_word, 400u);
    assert(input_selected(&f.input).empty);
    destroy_fixture(&f);
}

static void multiline_label_quad_click_and_drags_test(void) {
    static const char sample[] = "alpha beta\ngamma delta\nepsilon";
    select_fixture f = {0};
    wui_tk_label_init(&f.label);
    assert(wui_tk_label_set_text(&f.label, sample) == WUI_TK_OK);
    wui_tk_label_set_selectable(&f.label, true);
    init_fixture(&f, wui_tk_label_widget(&f.label), NULL);
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(240, 64));

    /* Row 1 ("gamma delta\n") starts at y = 16; "gamma" is around x = 16, "delta" around x = 64. */
    wui_tk_vec2i row0_word1 = { .x = 16, .y = 8 };
    wui_tk_vec2i row1_word1 = { .x = 16, .y = 24 };
    wui_tk_vec2i row1_word2 = { .x = 64, .y = 24 };
    wui_tk_vec2i row2_word1 = { .x = 16, .y = 40 };

    /* 1: caret, 2: word, 3: line including '\n', 4: all [0, len], 5: wraps to caret. */
    click_at(&f, row1_word1, 100u);
    assert(label_selected(&f.label).empty);
    click_at(&f, row1_word1, 200u);
    assert(strcmp(label_selected(&f.label).text, "gamma") == 0);
    click_at(&f, row1_word1, 300u);
    assert(strcmp(label_selected(&f.label).text, "gamma delta\n") == 0);
    click_at(&f, row1_word1, 400u);
    assert(strcmp(label_selected(&f.label).text, sample) == 0);
    click_at(&f, row1_word1, 500u);
    assert(label_selected(&f.label).empty);

    /* Native host-reported clicks bypass timing intervals. */
    click_at_ex(&f, row1_word1, 1000u, WUI_TK_POINTER_BUTTON_PRIMARY, 1u);
    assert(label_selected(&f.label).empty);
    click_at_ex(&f, row1_word1, 5000u, WUI_TK_POINTER_BUTTON_PRIMARY, 2u);
    assert(strcmp(label_selected(&f.label).text, "gamma") == 0);
    click_at_ex(&f, row1_word1, 9000u, WUI_TK_POINTER_BUTTON_PRIMARY, 3u);
    assert(strcmp(label_selected(&f.label).text, "gamma delta\n") == 0);
    click_at_ex(&f, row1_word1, 13000u, WUI_TK_POINTER_BUTTON_PRIMARY, 4u);
    assert(strcmp(label_selected(&f.label).text, sample) == 0);
    click_at_ex(&f, row1_word1, 17000u, WUI_TK_POINTER_BUTTON_PRIMARY, 5u);
    assert(label_selected(&f.label).empty);

    /* Drag after double-click extends by whole words. */
    assert(pointer_ev_ex(&f, WUI_TK_POINTER_PRESS, row1_word1, 20000u, WUI_TK_POINTER_BUTTON_PRIMARY, 2u));
    assert(strcmp(label_selected(&f.label).text, "gamma") == 0);
    assert(pointer_ev_ex(&f, WUI_TK_POINTER_MOTION, row1_word2, 20010u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u));
    assert(strcmp(label_selected(&f.label).text, "gamma delta") == 0);
    assert(pointer_ev_ex(&f, WUI_TK_POINTER_RELEASE, row1_word2, 20020u, WUI_TK_POINTER_BUTTON_PRIMARY, 2u));

    /* Drag after triple-click extends by whole lines forward and backward. */
    assert(pointer_ev_ex(&f, WUI_TK_POINTER_PRESS, row1_word1, 21000u, WUI_TK_POINTER_BUTTON_PRIMARY, 3u));
    assert(strcmp(label_selected(&f.label).text, "gamma delta\n") == 0);
    assert(pointer_ev_ex(&f, WUI_TK_POINTER_MOTION, row2_word1, 21010u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u));
    assert(strcmp(label_selected(&f.label).text, "gamma delta\nepsilon") == 0);
    assert(pointer_ev_ex(&f, WUI_TK_POINTER_MOTION, row0_word1, 21020u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u));
    assert(strcmp(label_selected(&f.label).text, "alpha beta\ngamma delta\n") == 0);
    assert(pointer_ev_ex(&f, WUI_TK_POINTER_RELEASE, row0_word1, 21030u, WUI_TK_POINTER_BUTTON_PRIMARY, 3u));

    /* Drag after quadruple-click keeps the entire string selected. */
    assert(pointer_ev_ex(&f, WUI_TK_POINTER_PRESS, row1_word1, 22000u, WUI_TK_POINTER_BUTTON_PRIMARY, 4u));
    assert(strcmp(label_selected(&f.label).text, sample) == 0);
    assert(pointer_ev_ex(&f, WUI_TK_POINTER_MOTION, row0_word1, 22010u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u));
    assert(strcmp(label_selected(&f.label).text, sample) == 0);
    assert(pointer_ev_ex(&f, WUI_TK_POINTER_RELEASE, row0_word1, 22020u, WUI_TK_POINTER_BUTTON_PRIMARY, 4u));

    destroy_fixture(&f);
}

static void cross_widget_click_guard_test(void) {
    wui_tk_surface surface;
    wui_tk_box root;
    wui_tk_label first;
    wui_tk_label second;

    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_COLUMN);
    wui_tk_label_init(&first);
    wui_tk_label_init(&second);
    assert(wui_tk_label_set_text(&first, "alpha beta") == WUI_TK_OK);
    assert(wui_tk_label_set_text(&second, "gamma delta") == WUI_TK_OK);
    wui_tk_label_set_selectable(&first, true);
    wui_tk_label_set_selectable(&second, true);
    wui_tk_widget_set_fixed_size(wui_tk_label_widget(&first), wui_tk_vec2i_make(200, 24));
    wui_tk_widget_set_fixed_size(wui_tk_label_widget(&second), wui_tk_vec2i_make(200, 24));
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&root), wui_tk_label_widget(&first)));
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&root), wui_tk_label_widget(&second)));

    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    assert(wui_tk_surface_set_root(&surface, wui_tk_box_widget(&root)));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(240, 80));
    wui_tk_surface_prepare(&surface);

    wui_tk_rect2i b1 = wui_tk_widget_bounds(wui_tk_label_widget(&first));
    wui_tk_rect2i b2 = wui_tk_widget_bounds(wui_tk_label_widget(&second));
    wui_tk_vec2i p1 = { .x = b1.x + 16, .y = b1.y + 8 };
    wui_tk_vec2i p2 = { .x = b2.x + 16, .y = b2.y + 8 };

    /* Press on first widget with clicks=1, then rapidly press second with host clicks=2:
     * the surface clamps clicks to 1 so second does not select a word. */
    wui_tk_ui_event ev = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS, .pos = p1, .button = WUI_TK_POINTER_BUTTON_PRIMARY, .clicks = 1u,
    }, 100u);
    assert(wui_tk_surface_dispatch(&surface, &ev));
    ev.data.pointer.kind = WUI_TK_POINTER_RELEASE;
    assert(wui_tk_surface_dispatch(&surface, &ev));

    ev = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS, .pos = p2, .button = WUI_TK_POINTER_BUTTON_PRIMARY, .clicks = 2u,
    }, 150u);
    assert(wui_tk_surface_dispatch(&surface, &ev));
    ev.data.pointer.kind = WUI_TK_POINTER_RELEASE;
    assert(wui_tk_surface_dispatch(&surface, &ev));
    assert(label_selected(&second).empty);

    /* A subsequent press on the same widget with clicks=2 now succeeds. */
    ev = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS, .pos = p2, .button = WUI_TK_POINTER_BUTTON_PRIMARY, .clicks = 2u,
    }, 200u);
    assert(wui_tk_surface_dispatch(&surface, &ev));
    ev.data.pointer.kind = WUI_TK_POINTER_RELEASE;
    assert(wui_tk_surface_dispatch(&surface, &ev));
    assert(strcmp(label_selected(&second).text, "gamma") == 0);

    /* Window focus loss clears last_press_widget so the next press with clicks=2 clamps to 1. */
    wui_tk_ui_event blur = wui_tk_ui_event_window_focus(false, 220u);
    (void)wui_tk_surface_dispatch(&surface, &blur);
    ev = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS, .pos = p2, .button = WUI_TK_POINTER_BUTTON_PRIMARY, .clicks = 2u,
    }, 250u);
    assert(wui_tk_surface_dispatch(&surface, &ev));
    ev.data.pointer.kind = WUI_TK_POINTER_RELEASE;
    assert(wui_tk_surface_dispatch(&surface, &ev));
    assert(label_selected(&second).empty);

    wui_tk_surface_set_root(&surface, NULL);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(wui_tk_box_widget(&root));
}

static bool consume_press_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    (void)widget;
    return event->kind == WUI_TK_EVENT_POINTER &&
           (event->data.pointer.kind == WUI_TK_POINTER_PRESS ||
            event->data.pointer.kind == WUI_TK_POINTER_RELEASE);
}

static const wui_tk_widget_ops KEEPER_OPS = {
    .name = "keeper",
    .event = consume_press_event,
};

static void surface_click(
    wui_tk_surface *surface,
    wui_tk_vec2i pos,
    uint64_t time_ms,
    uint32_t button,
    uint32_t mods,
    uint8_t clicks,
    bool expect_handled) {
    wui_tk_ui_event ev = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS,
        .pos = pos,
        .button = button,
        .mods = mods,
        .clicks = clicks,
    }, time_ms);
    bool handled = wui_tk_surface_dispatch(surface, &ev);
    assert(handled == expect_handled);
    ev.data.pointer.kind = WUI_TK_POINTER_RELEASE;
    ev.time_ms = time_ms + 1u;
    (void)wui_tk_surface_dispatch(surface, &ev);
}

static void timing_click_reset_guards_test(void) {
    wui_tk_surface surface;
    wui_tk_box root;
    wui_tk_input field;
    wui_tk_widget keeper;
    wui_tk_box modal_box;

    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_COLUMN);
    wui_tk_input_init(&field);
    assert(wui_tk_input_set_text(&field, "alpha beta") == WUI_TK_OK);
    wui_tk_widget_set_fixed_size(wui_tk_input_widget(&field), wui_tk_vec2i_make(200, 24));
    wui_tk_widget_init(&keeper, &KEEPER_OPS, NULL);
    wui_tk_widget_set_keeps_press_focus(&keeper, true);
    wui_tk_widget_set_fixed_size(&keeper, wui_tk_vec2i_make(200, 24));
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&root), wui_tk_input_widget(&field)));
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&root), &keeper));

    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    assert(wui_tk_surface_set_root(&surface, wui_tk_box_widget(&root)));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(240, 96));
    wui_tk_surface_prepare(&surface);

    wui_tk_rect2i bf = wui_tk_widget_bounds(wui_tk_input_widget(&field));
    wui_tk_rect2i bk = wui_tk_widget_bounds(&keeper);
    wui_tk_vec2i p_field = { .x = bf.x + wui_tk_input_text_inset(&field) + 16, .y = bf.y + 8 };
    wui_tk_vec2i p_keeper = { .x = bk.x + 16, .y = bk.y + 8 };
    wui_tk_vec2i p_bg = { .x = 16, .y = 80 };

    /* Widget switch with clicks=0u resets chaining even when field keeps focus. */
    surface_click(&surface, p_field, 100u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(input_selected(&field).empty);
    surface_click(&surface, p_keeper, 150u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(wui_tk_surface_focused(&surface) == wui_tk_input_widget(&field));
    surface_click(&surface, p_field, 200u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(input_selected(&field).empty);
    surface_click(&surface, p_field, 250u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(strcmp(input_selected(&field).text, "alpha") == 0);

    /* Right-click on the same widget with clicks=0u resets primary click chaining. */
    surface_click(&surface, p_field, 1000u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(input_selected(&field).empty);
    surface_click(&surface, p_field, 1050u, WUI_TK_POINTER_BUTTON_SECONDARY, 0u, 0u, true);
    surface_click(&surface, p_field, 1100u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(input_selected(&field).empty);
    surface_click(&surface, p_field, 1150u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(strcmp(input_selected(&field).text, "alpha") == 0);

    /* Window blur and refocus with clicks=0u do not chain across the focus loss. */
    surface_click(&surface, p_field, 2000u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(input_selected(&field).empty);
    wui_tk_ui_event blur = wui_tk_ui_event_window_focus(false, 2020u);
    (void)wui_tk_surface_dispatch(&surface, &blur);
    wui_tk_ui_event focus = wui_tk_ui_event_window_focus(true, 2040u);
    (void)wui_tk_surface_dispatch(&surface, &focus);
    surface_click(&surface, p_field, 2080u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(input_selected(&field).empty);
    surface_click(&surface, p_field, 2120u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(strcmp(input_selected(&field).text, "alpha") == 0);

    /* Passive background press resets chaining for both timing-based and host-reported clicks. */
    surface_click(&surface, p_field, 3000u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(input_selected(&field).empty);
    surface_click(&surface, p_bg, 3050u, WUI_TK_POINTER_BUTTON_MIDDLE, 0u, 0u, false);
    assert(wui_tk_surface_focused(&surface) == wui_tk_input_widget(&field));
    surface_click(&surface, p_field, 3100u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(input_selected(&field).empty);
    surface_click(&surface, p_bg, 3150u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, false);
    surface_click(&surface, p_field, 3200u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 2u, true);
    assert(input_selected(&field).empty);

    /* Modal transition resets chaining before the next press on field. */
    wui_tk_box_init(&modal_box);
    wui_tk_widget_set_modal(wui_tk_box_widget(&modal_box), true);
    surface_click(&surface, p_field, 4000u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 1u, true);
    assert(input_selected(&field).empty);
    assert(wui_tk_surface_add_overlay(&surface, wui_tk_box_widget(&modal_box)));
    assert(wui_tk_surface_remove_overlay(&surface, wui_tk_box_widget(&modal_box)));
    surface_click(&surface, p_field, 4050u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 2u, true);
    assert(input_selected(&field).empty);

    wui_tk_surface_set_root(&surface, NULL);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(wui_tk_box_widget(&modal_box));
    wui_tk_widget_destroy(wui_tk_box_widget(&root));
}

static void keyboard_reset_and_shift_click_test(void) {
    select_fixture f = {0};
    wui_tk_input_init(&f.input);
    assert(wui_tk_input_set_text(&f.input, "alpha beta") == WUI_TK_OK);
    init_fixture(&f, wui_tk_input_widget(&f.input), NULL);

    int32_t inset = wui_tk_input_text_inset(&f.input);
    wui_tk_vec2i p_start = { .x = inset, .y = 8 };
    wui_tk_vec2i p_word = { .x = inset + 16, .y = 8 };
    wui_tk_vec2i p_five = { .x = inset + 40, .y = 8 };
    wui_tk_vec2i p_seven = { .x = inset + 56, .y = 8 };

    /* Typing a key between rapid clicks resets timing-based (clicks=0u) chaining. */
    click_at(&f, p_word, 100u);
    assert(input_selected(&f.input).empty);
    wui_tk_ui_event key_ev = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_CHAR,
        .text = 'x',
        .action = WUI_TK_UI_KEY_PRESS,
        .pressed = 1u,
    }, 120u);
    assert(wui_tk_surface_dispatch(&f.surface, &key_ev));
    click_at(&f, p_word, 150u);
    assert(input_selected(&f.input).empty);
    click_at(&f, p_word, 200u);
    assert(strcmp(input_selected(&f.input).text, "alxpha") == 0);

    /* Typing a key or committing text also resets host-reported (clicks=2u) chaining. */
    click_at_ex(&f, p_word, 1000u, WUI_TK_POINTER_BUTTON_PRIMARY, 1u);
    assert(input_selected(&f.input).empty);
    key_ev.data.key.text = 'y';
    key_ev.time_ms = 1020u;
    assert(wui_tk_surface_dispatch(&f.surface, &key_ev));
    click_at_ex(&f, p_word, 1050u, WUI_TK_POINTER_BUTTON_PRIMARY, 2u);
    assert(input_selected(&f.input).empty);

    wui_tk_ui_event text_ev = wui_tk_ui_event_text("z", 1u, 1070u);
    assert(wui_tk_surface_dispatch(&f.surface, &text_ev));
    click_at_ex(&f, p_word, 1100u, WUI_TK_POINTER_BUTTON_PRIMARY, 2u);
    assert(input_selected(&f.input).empty);

    wui_tk_ui_event paste_ev = wui_tk_ui_event_paste("q", 1u, 1120u);
    assert(wui_tk_surface_dispatch(&f.surface, &paste_ev));
    click_at_ex(&f, p_word, 1150u, WUI_TK_POINTER_BUTTON_PRIMARY, 2u);
    assert(input_selected(&f.input).empty);

    wui_tk_ui_event sc_ev = wui_tk_ui_event_shortcut(0u, (uint8_t)WUI_TK_EDIT_START, 1170u);
    assert(wui_tk_surface_dispatch(&f.surface, &sc_ev));
    click_at_ex(&f, p_word, 1200u, WUI_TK_POINTER_BUTTON_PRIMARY, 2u);
    assert(input_selected(&f.input).empty);
    click_at_ex(&f, p_word, 1250u, WUI_TK_POINTER_BUTTON_PRIMARY, 2u);
    assert(!input_selected(&f.input).empty);

    /* Holding Shift and clicking still extends the selection cleanly. */
    assert(wui_tk_input_set_text(&f.input, "alpha beta") == WUI_TK_OK);
    surface_click(&f.surface, p_start, 2000u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    assert(input_selected(&f.input).empty);
    wui_tk_ui_event shift_down = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_LSHIFT,
        .mods = WUI_TK_UI_MOD_SHIFT,
        .action = WUI_TK_UI_KEY_PRESS,
        .pressed = 1u,
    }, 2020u);
    (void)wui_tk_surface_dispatch(&f.surface, &shift_down);
    surface_click(&f.surface, p_five, 2050u, WUI_TK_POINTER_BUTTON_PRIMARY, WUI_TK_UI_MOD_SHIFT, 0u, true);
    assert(strcmp(input_selected(&f.input).text, "alpha") == 0);

    /* Shift+click after typing extends selection from the post-typing caret. */
    surface_click(&f.surface, p_start, 3000u, WUI_TK_POINTER_BUTTON_PRIMARY, 0u, 0u, true);
    text_ev = wui_tk_ui_event_text("hi", 2u, 3020u);
    assert(wui_tk_surface_dispatch(&f.surface, &text_ev));
    shift_down.time_ms = 3030u;
    (void)wui_tk_surface_dispatch(&f.surface, &shift_down);
    surface_click(&f.surface, p_seven, 3050u, WUI_TK_POINTER_BUTTON_PRIMARY, WUI_TK_UI_MOD_SHIFT, 0u, true);
    assert(strcmp(input_selected(&f.input).text, "alpha") == 0);

    destroy_fixture(&f);
}

static void drag_selects_a_range_test(void) {
    select_fixture f = {0};
    wui_tk_vec2i start = { .x = 0, .y = 8 };
    wui_tk_vec2i end = { .x = 400, .y = 8 };
    wui_tk_label_init(&f.label);
    assert(wui_tk_label_set_text(&f.label, "Hello caf\xC3\xA9 world") == WUI_TK_OK);
    wui_tk_label_set_selectable(&f.label, true);
    init_fixture(&f, wui_tk_label_widget(&f.label), NULL);
    assert(pointer_ev(&f, WUI_TK_POINTER_PRESS, start, 0u));
    assert(pointer_ev(&f, WUI_TK_POINTER_MOTION, end, 1u));
    assert(pointer_ev(&f, WUI_TK_POINTER_RELEASE, end, 2u));
    selected_text label_sel = label_selected(&f.label);
    assert(!label_sel.empty && strcmp(label_sel.text, "Hello caf\xC3\xA9 world") == 0);
    destroy_fixture(&f);

    wui_tk_input_init(&f.input);
    assert(wui_tk_input_set_text(&f.input, "Hello caf\xC3\xA9 world") == WUI_TK_OK);
    init_fixture(&f, wui_tk_input_widget(&f.input), NULL);
    assert(pointer_ev(&f, WUI_TK_POINTER_PRESS, start, 0u));
    assert(pointer_ev(&f, WUI_TK_POINTER_MOTION, end, 1u));
    assert(pointer_ev(&f, WUI_TK_POINTER_RELEASE, end, 2u));
    selected_text input_sel = input_selected(&f.input);
    assert(!input_sel.empty && strcmp(input_sel.text, "Hello caf\xC3\xA9 world") == 0);
    destroy_fixture(&f);
}

static uint32_t short_interval(void *userdata) {
    (void)userdata;
    return 100u;
}

static void click_interval_comes_from_the_surface_test(void) {
    select_fixture f = {0};
    wui_tk_vec2i word = { .x = WORD_X, .y = 8 };
    const wui_tk_surface_host host = {
        .double_click_interval_ms = short_interval,
    };
    wui_tk_label_init(&f.label);
    assert(wui_tk_label_set_text(&f.label, "Hello caf\xC3\xA9 world") == WUI_TK_OK);
    wui_tk_label_set_selectable(&f.label, true);
    init_fixture(&f, wui_tk_label_widget(&f.label), &host);
    click_at(&f, word, 100u);
    click_at(&f, word, 250u);
    assert(label_selected(&f.label).empty);
    click_at(&f, word, 300u);
    assert(strcmp(label_selected(&f.label).text, "caf\xC3\xA9") == 0);
    destroy_fixture(&f);

    wui_tk_label_init(&f.label);
    assert(wui_tk_label_set_text(&f.label, "Hello caf\xC3\xA9 world") == WUI_TK_OK);
    wui_tk_label_set_selectable(&f.label, true);
    init_fixture(&f, wui_tk_label_widget(&f.label), NULL);
    click_at(&f, word, 100u);
    click_at(&f, word, 300u);
    assert(strcmp(label_selected(&f.label).text, "caf\xC3\xA9") == 0);
    destroy_fixture(&f);
}

int main(void) {
    click_gestures_match_test();
    single_line_wraps_on_fourth_click_test();
    multiline_label_quad_click_and_drags_test();
    cross_widget_click_guard_test();
    timing_click_reset_guards_test();
    keyboard_reset_and_shift_click_test();
    drag_selects_a_range_test();
    click_interval_comes_from_the_surface_test();
    wui_tk_ui_shutdown();
    return 0;
}
