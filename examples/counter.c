#include <stdio.h>
#include <stdlib.h>

#include <wui_tk/app.h>

typedef struct counter {
    wui_tk_label *count;
    wui_tk_input *name;
    wui_tk_label *greeting;
    unsigned value;
    bool doubled;
} counter;

static void update_count(const counter *state) {
    (void)wui_tk_label_set_textf(state->count, "Count: %u", state->value * (state->doubled ? 2u : 1u));
}

static void increment(wui_tk_button *button, void *userdata) {
    (void)button;
    counter *state = userdata;
    ++state->value;
    update_count(state);
}

static void set_doubled(wui_tk_toggle *checkbox, bool checked, void *userdata) {
    (void)checkbox;
    counter *state = userdata;
    state->doubled = checked;
    update_count(state);
}

static void set_name(wui_tk_input *input, void *userdata) {
    counter *state = userdata;
    const char *name = wui_tk_input_text(input);
    (void)wui_tk_label_set_textf(state->greeting, "Hello, %s", *name ? name : "world");
}

int main(void) {
    wui_tk_widget *root = wui_tk_column_new(NULL);
    wui_tk_widget *row = root ? wui_tk_row_new(root) : NULL;
    if (!row) {
        wui_tk_widget_destroy(root);
        return EXIT_FAILURE;
    }
    counter state = {
        .count = wui_tk_label_new(row, "Count: 0"),
        .name = wui_tk_input_new(root, ""),
        .greeting = wui_tk_label_new(root, "Hello, world"),
    };
    wui_tk_button *plus = wui_tk_button_new(row, "+1");
    wui_tk_toggle *doubled = wui_tk_checkbox_new(root, "Double the count", false);
    if (!state.count || !state.name || !state.greeting || !plus || !doubled) {
        wui_tk_widget_destroy(root);
        return EXIT_FAILURE;
    }
    (void)wui_tk_input_set_placeholder(state.name, "Name");
    wui_tk_button_on_click(plus, increment, &state);
    wui_tk_checkbox_on_toggle(doubled, set_doubled, &state);
    wui_tk_input_on_change(state.name, set_name, &state);

    wui_tk_status status = wui_tk_app_run(&(wui_tk_app_desc){
        .title = "Counter", .size = { .x = 380, .y = 220 }, .root = root,
    });
    if (status != WUI_TK_OK) {
        fprintf(stderr, "Counter: %s\n", wui_tk_status_string(status));
    }
    return status == WUI_TK_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
