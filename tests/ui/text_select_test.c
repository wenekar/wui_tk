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

static bool pointer_ev(
    select_fixture *f,
    wui_tk_pointer_kind kind,
    wui_tk_vec2i pos,
    uint64_t time) {
    wui_tk_ui_event event = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = (uint32_t)kind, .pos = pos,
    }, time);
    return wui_tk_surface_dispatch(&f->surface, &event);
}

static void click_at(select_fixture *f, wui_tk_vec2i pos, uint64_t time) {
    assert(pointer_ev(f, WUI_TK_POINTER_PRESS, pos, time));
    assert(pointer_ev(f, WUI_TK_POINTER_RELEASE, pos, time + 1u));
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
    assert(wui_tk_label_set_text(&f.label, "Hello caf\xC3\xA9 world"));
    wui_tk_label_set_selectable(&f.label, true);
    init_fixture(&f, wui_tk_label_widget(&f.label), NULL);
    label = run_clicks(&f, WORD_X, label_of);
    destroy_fixture(&f);

    wui_tk_input_init(&f.input);
    assert(wui_tk_input_set_text(&f.input, "Hello caf\xC3\xA9 world"));
    init_fixture(&f, wui_tk_input_widget(&f.input), NULL);
    input = run_clicks(&f, wui_tk_input_text_inset(&f.input) + WORD_X, input_of);
    destroy_fixture(&f);

    assert(label.one.empty && input.one.empty);
    assert(!label.two.empty && strcmp(label.two.text, "caf\xC3\xA9") == 0);
    assert(strcmp(label.two.text, input.two.text) == 0);
    assert(!label.three.empty && strcmp(label.three.text, "Hello caf\xC3\xA9 world") == 0);
    assert(strcmp(label.three.text, input.three.text) == 0);
}

static void drag_selects_a_range_test(void) {
    select_fixture f = {0};
    wui_tk_vec2i start = { .x = 0, .y = 8 };
    wui_tk_vec2i end = { .x = 400, .y = 8 };
    wui_tk_label_init(&f.label);
    assert(wui_tk_label_set_text(&f.label, "Hello caf\xC3\xA9 world"));
    wui_tk_label_set_selectable(&f.label, true);
    init_fixture(&f, wui_tk_label_widget(&f.label), NULL);
    assert(pointer_ev(&f, WUI_TK_POINTER_PRESS, start, 0u));
    assert(pointer_ev(&f, WUI_TK_POINTER_MOTION, end, 1u));
    assert(pointer_ev(&f, WUI_TK_POINTER_RELEASE, end, 2u));
    selected_text label_sel = label_selected(&f.label);
    assert(!label_sel.empty && strcmp(label_sel.text, "Hello caf\xC3\xA9 world") == 0);
    destroy_fixture(&f);

    wui_tk_input_init(&f.input);
    assert(wui_tk_input_set_text(&f.input, "Hello caf\xC3\xA9 world"));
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
    assert(wui_tk_label_set_text(&f.label, "Hello caf\xC3\xA9 world"));
    wui_tk_label_set_selectable(&f.label, true);
    init_fixture(&f, wui_tk_label_widget(&f.label), &host);
    click_at(&f, word, 100u);
    click_at(&f, word, 250u);
    assert(label_selected(&f.label).empty);
    click_at(&f, word, 300u);
    assert(strcmp(label_selected(&f.label).text, "caf\xC3\xA9") == 0);
    destroy_fixture(&f);

    wui_tk_label_init(&f.label);
    assert(wui_tk_label_set_text(&f.label, "Hello caf\xC3\xA9 world"));
    wui_tk_label_set_selectable(&f.label, true);
    init_fixture(&f, wui_tk_label_widget(&f.label), NULL);
    click_at(&f, word, 100u);
    click_at(&f, word, 300u);
    assert(strcmp(label_selected(&f.label).text, "caf\xC3\xA9") == 0);
    destroy_fixture(&f);
}

int main(void) {
    click_gestures_match_test();
    drag_selects_a_range_test();
    click_interval_comes_from_the_surface_test();
    wui_tk_ui_shutdown();
    return 0;
}
