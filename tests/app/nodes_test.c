#include "wui_tk/app.h"

#include <assert.h>
#include <string.h>

typedef struct node_test {
    unsigned clicks;
    wui_tk_label *label;
} node_test;

static void remove_button(wui_tk_button *button, void *userdata) {
    node_test *test = userdata;
    wui_tk_widget *widget = wui_tk_button_widget(button);
    ++test->clicks;
    assert(wui_tk_label_set_textf(test->label, "%u", test->clicks) == WUI_TK_OK);
    assert(wui_tk_widget_remove_child(widget->parent, widget));
    wui_tk_widget_destroy(widget);
}

static void release_node(wui_tk_widget *widget, void *userdata) {
    (void)widget;
    unsigned *released = userdata;
    ++*released;
}

static void exercise_nodes(void) {
    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(root);
    node_test test = { .label = wui_tk_label_new(root, "0") };
    wui_tk_button *button = wui_tk_button_new(root, "Remove");
    assert(test.label && button);
    wui_tk_widget uninitialized = {0};
    assert(!wui_tk_widget_add_child(root, &uninitialized));

    wui_tk_widget embedded;
    wui_tk_widget_init(&embedded, NULL, NULL);
    assert(wui_tk_widget_add_child(root, &embedded));
    wui_tk_button_on_click(button, remove_button, &test);
    wui_tk_surface surface;
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(320, 240));
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_surface_focus(&surface, wui_tk_button_widget(button));
    wui_tk_ui_event enter = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER, .action = WUI_TK_UI_KEY_PRESS }, 10u);
    assert(wui_tk_surface_dispatch(&surface, &enter));
    assert(test.clicks == 1u && strcmp(wui_tk_label_text(test.label), "1") == 0);
    assert(wui_tk_surface_focused(&surface) == NULL);

    wui_tk_widget_destroy(root);
    assert(wui_tk_surface_root(&surface) == NULL);
    assert(wui_tk_widget_surface(&embedded) == NULL);
    assert(wui_tk_surface_finish(&surface));
}

static void exercise_runner_ownership(void) {
    unsigned released = 0u;
    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(root);
    wui_tk_widget_set_destroy_observer(root, release_node, &released);
    wui_tk_app_desc desc = { .root = root, .size.x = -1 };
    assert(wui_tk_app_run(&desc) == WUI_TK_ERR_INVALID_ARG);
    assert(released == 0u);
    wui_tk_widget_destroy(root);
    assert(released == 1u);
}

int main(void) {
    exercise_nodes();
    exercise_runner_ownership();
    return 0;
}
