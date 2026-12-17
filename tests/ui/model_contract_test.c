#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/audit.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#define WUI_TK_TEST_NODES(...) ((const wui_tk_node_desc[]){ __VA_ARGS__ })
#define WUI_TK_TEST_CHILDREN(...) \
    .children = WUI_TK_TEST_NODES(__VA_ARGS__), \
    .child_count = sizeof((const wui_tk_node_desc[]){ __VA_ARGS__ }) / sizeof(wui_tk_node_desc)

static const wui_tk_css_scale_ctx SCALE = {
    .dpi_scale = 1,
    .cell_w = 8,
    .cell_h = 16,
};

static void show(wui_tk_surface *surface, wui_tk_widget *root, wui_tk_vec2i size) {
    wui_tk_surface_init(surface, NULL, NULL);
    wui_tk_surface_set_root(surface, root);
    wui_tk_surface_set_scale(surface, SCALE);
    wui_tk_surface_resize(surface, size);
}

static void click(wui_tk_surface *surface, wui_tk_vec2i pos) {
    wui_tk_ui_event press = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = pos,
        },
        0);
    wui_tk_ui_event release = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_RELEASE,
            .pos = pos,
        },
        1);
    wui_tk_surface_dispatch(surface, &press);
    wui_tk_surface_dispatch(surface, &release);
}

static bool record_id(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        *(int *)userdata = action->id;
    }
    return true;
}

static void hidden_child_takes_no_space_or_input_test(void) {
    wui_tk_box column = {0};
    wui_tk_button first = {0}, second = {0};
    wui_tk_surface surface = {0};
    int chosen = 0;
    wui_tk_box_init(&column);
    wui_tk_box_set_direction(&column, WUI_TK_BOX_COLUMN);
    wui_tk_button_init(&first);
    wui_tk_button_init(&second);
    wui_tk_button_set_action_id(&first, 1);
    wui_tk_button_set_action_id(&second, 2);
    wui_tk_widget_set_fixed_size(&first.widget, wui_tk_vec2i_make(40, 20));
    wui_tk_widget_set_fixed_size(&second.widget, wui_tk_vec2i_make(40, 20));
    wui_tk_widget_set_action_handler(&column.widget, record_id, &chosen);
    assert(wui_tk_widget_add_child(&column.widget, &first.widget));
    assert(wui_tk_widget_add_child(&column.widget, &second.widget));
    show(&surface, &column.widget, wui_tk_vec2i_make(100, 100));
    assert(second.widget.bounds.y == 20);

    wui_tk_surface_focus(&surface, &first.widget);
    wui_tk_widget_set_hidden(&first.widget, true);
    assert(wui_tk_widget_is_hidden(&first.widget));
    assert(!wui_tk_widget_has_focus(&first.widget));
    wui_tk_surface_prepare(&surface);
    assert(second.widget.bounds.y == 0);

    click(&surface, wui_tk_vec2i_make(4, 4));
    assert(chosen == 2);
    assert(wui_tk_surface_focus_next(&surface));
    assert(wui_tk_surface_focused(&surface) == &second.widget);
    assert(wui_tk_surface_focus_next(&surface));
    assert(wui_tk_surface_focused(&surface) == &second.widget);

    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_widget_set_hidden(&first.widget, false);
    wui_tk_surface_prepare(&surface);
    assert(second.widget.bounds.y == 20);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&column.widget);
    wui_tk_scene_destroy(&scene);
}

static void hidden_modal_restores_focus_test(void) {
    wui_tk_widget root = {0};
    wui_tk_box dialog = {0};
    wui_tk_button behind = {0}, inside = {0};
    wui_tk_surface surface = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_box_init(&dialog);
    wui_tk_button_init(&behind);
    wui_tk_button_init(&inside);
    assert(wui_tk_widget_add_child(&root, &behind.widget));
    assert(wui_tk_widget_add_child(&dialog.widget, &inside.widget));
    assert(wui_tk_widget_add_child(&root, &dialog.widget));
    wui_tk_widget_set_modal(&dialog.widget, true);
    wui_tk_widget_set_hidden(&dialog.widget, true);
    show(&surface, &root, wui_tk_vec2i_make(100, 100));
    assert(!wui_tk_surface_has_modal(&surface));

    wui_tk_surface_focus(&surface, &behind.widget);
    wui_tk_widget_set_hidden(&dialog.widget, false);
    assert(wui_tk_surface_has_modal(&surface));
    assert(wui_tk_surface_focused(&surface) == &inside.widget);

    wui_tk_widget_set_hidden(&dialog.widget, true);
    assert(!wui_tk_surface_has_modal(&surface));
    assert(wui_tk_surface_focused(&surface) == &behind.widget);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

static void placement_test(void) {
    wui_tk_widget root = {0};
    wui_tk_button child = {0};
    wui_tk_surface surface = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_button_init(&child);
    wui_tk_widget_set_fixed_size(&child.widget, wui_tk_vec2i_make(40, 20));
    assert(wui_tk_widget_add_child(&root, &child.widget));
    show(&surface, &root, wui_tk_vec2i_make(200, 100));
    assert(child.widget.bounds.width == 200 && child.widget.bounds.height == 100);

    wui_tk_widget_set_placement(
        &child.widget, (wui_tk_placement){ .kind = WUI_TK_PLACE_CENTER, .y_fraction = 0.5f });
    wui_tk_surface_prepare(&surface);
    assert(child.widget.bounds.x == 80 && child.widget.bounds.y == 40);
    assert(child.widget.bounds.width == 40);

    wui_tk_rect2i anchor = wui_tk_rect2i_make(10, 10, 30, 10);
    wui_tk_widget_set_placement(
        &child.widget, (wui_tk_placement){ .kind = WUI_TK_PLACE_BELOW, .anchor = anchor });
    wui_tk_surface_prepare(&surface);
    assert(child.widget.bounds.x == 10 && child.widget.bounds.y == 20);

    anchor.y = 85;
    wui_tk_widget_set_placement(
        &child.widget, (wui_tk_placement){ .kind = WUI_TK_PLACE_BELOW, .anchor = anchor });
    wui_tk_surface_prepare(&surface);
    assert(child.widget.bounds.y == 65);

    wui_tk_widget_set_placement(
        &child.widget, (wui_tk_placement){ .kind = WUI_TK_PLACE_RIGHT, .anchor = anchor });
    wui_tk_surface_prepare(&surface);
    assert(child.widget.bounds.x == 40 && child.widget.bounds.y == 80);

    wui_tk_widget_set_placement(
        &child.widget,
        (wui_tk_placement){
            .kind = WUI_TK_PLACE_AT,
            .anchor = wui_tk_rect2i_make(190, 5, 0, 0),
        });
    wui_tk_surface_prepare(&surface);
    assert(child.widget.bounds.x == 160 && child.widget.bounds.y == 5);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

struct timer {
    wui_tk_widget widget;
    uint64_t due;
    int ticks;
};

static uint64_t timer_tick(wui_tk_widget *widget, uint64_t now_ms) {
    struct timer *t = WUI_TK_CONTAINER_OF(widget, struct timer, widget);
    t->ticks++;
    if (t->due && now_ms >= t->due) {
        t->due = 0;
    }
    return t->due;
}

static const wui_tk_widget_ops TIMER_OPS = {
    .name = "timer",
    .tick = timer_tick,
};

static void deadline_test(void) {
    struct timer timer = {0};
    wui_tk_surface surface = {0};
    wui_tk_widget_init(&timer.widget, &TIMER_OPS, NULL);
    show(&surface, &timer.widget, wui_tk_vec2i_make(10, 10));

    timer.due = 600;
    assert(!wui_tk_surface_tick(&surface, 100));
    assert(wui_tk_surface_next_deadline(&surface) == 600);
    (void)wui_tk_surface_take_frame_request(&surface);

    assert(!wui_tk_surface_tick(&surface, 600));
    assert(wui_tk_surface_next_deadline(&surface) == 0);
    assert(!wui_tk_surface_frame_pending(&surface));

    timer.due = 700;
    int ticks = timer.ticks;
    wui_tk_widget_set_hidden(&timer.widget, true);
    assert(!wui_tk_surface_tick(&surface, 650));
    assert(timer.ticks == ticks);
    assert(wui_tk_surface_next_deadline(&surface) == 0);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&timer.widget);
}

static uint64_t animate_tick(wui_tk_widget *widget, uint64_t now_ms) {
    (void)widget;
    return now_ms;
}

static const wui_tk_widget_ops ANIMATE_OPS = { .tick = animate_tick };

static void animation_requests_next_frame_test(void) {
    wui_tk_widget widget = {0};
    wui_tk_surface surface = {0};
    wui_tk_widget_init(&widget, &ANIMATE_OPS, NULL);
    show(&surface, &widget, wui_tk_vec2i_make(10, 10));
    (void)wui_tk_surface_take_frame_request(&surface);
    assert(wui_tk_surface_tick(&surface, 5));
    assert(wui_tk_surface_frame_pending(&surface));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&widget);
}

struct key_probe {
    wui_tk_widget widget;
    int presses;
    int releases;
};

static bool key_probe_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct key_probe *p = WUI_TK_CONTAINER_OF(widget, struct key_probe, widget);
    if (event->kind != WUI_TK_EVENT_KEY) {
        return false;
    }
    if (event->data.key.action == WUI_TK_UI_KEY_RELEASE) {
        p->releases++;
    } else {
        p->presses++;
    }
    return true;
}

static const wui_tk_widget_ops PLAIN_KEYS_OPS = { .event = key_probe_event };
static const wui_tk_widget_ops RELEASE_KEYS_OPS = {
    .event = key_probe_event,
    .key_release = true,
};

static void key_release_reaches_only_opted_in_widgets_test(void) {
    struct key_probe parent = {0}, child = {0};
    wui_tk_surface surface = {0};
    wui_tk_widget_init(&parent.widget, &RELEASE_KEYS_OPS, NULL);
    wui_tk_widget_init(&child.widget, &PLAIN_KEYS_OPS, NULL);
    wui_tk_widget_set_focusable(&child.widget, true);
    assert(wui_tk_widget_add_child(&parent.widget, &child.widget));
    show(&surface, &parent.widget, wui_tk_vec2i_make(10, 10));
    wui_tk_surface_focus(&surface, &child.widget);

    wui_tk_ui_event key = wui_tk_ui_event_key(
        (wui_tk_key_event){
            .key = WUI_TK_UI_KEY_CHAR,
            .text = 'a',
        },
        0);
    assert(wui_tk_surface_dispatch(&surface, &key));
    assert(child.presses == 1 && parent.presses == 0);

    key.data.key.action = WUI_TK_UI_KEY_RELEASE;
    assert(wui_tk_surface_dispatch(&surface, &key));
    assert(child.releases == 0 && parent.releases == 1);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&parent.widget);
}

static void paste_types_into_input_test(void) {
    wui_tk_input input = {0};
    wui_tk_surface surface = {0};
    wui_tk_input_init(&input);
    show(&surface, wui_tk_input_widget(&input), wui_tk_vec2i_make(200, 30));
    wui_tk_surface_focus(&surface, wui_tk_input_widget(&input));
    wui_tk_ui_event paste = wui_tk_ui_event_paste("abc", 3, 0);
    assert(wui_tk_surface_dispatch(&surface, &paste));
    assert(strcmp(wui_tk_input_text(&input), "abc") == 0);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(wui_tk_input_widget(&input));
}

static void button_sends_its_action_id_test(void) {
    wui_tk_button button = {0};
    wui_tk_surface surface = {0};
    int chosen = 0;
    wui_tk_button_init(&button);
    wui_tk_button_set_action_id(&button, 42);
    wui_tk_widget_set_action_handler(&button.widget, record_id, &chosen);
    show(&surface, &button.widget, wui_tk_vec2i_make(80, 30));
    wui_tk_surface_focus(&surface, &button.widget);
    wui_tk_ui_event enter = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 0);
    assert(wui_tk_surface_dispatch(&surface, &enter));
    assert(chosen == 42);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&button.widget);
}

static void view_diagnostic_test(void) {
    wui_tk_input *bound = NULL;
    wui_tk_node_desc children[] = {
        { .kind = WUI_TK_NODE_INPUT, .key = WUI_TK_LIT("name"), .bind.input = &bound },
        { .kind = WUI_TK_NODE_BUTTON, .key = WUI_TK_LIT("name") },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .children = children,
        .child_count = 2,
    };
    wui_tk_view_diagnostic diagnostic = {0};
    assert(!wui_tk_view_mount(&root, &diagnostic));
    assert(diagnostic.error == WUI_TK_VIEW_ERR_DUPLICATE_KEY);
    assert(diagnostic.node == &children[1]);
    assert(diagnostic.detail.data && strstr(diagnostic.detail.data, "key"));
    assert(strstr(wui_tk_view_error_message((wui_tk_view_error)diagnostic.error), "key"));
    assert(bound == NULL);

    children[1].key = WUI_TK_LIT("submit");
    children[1].bind.input = &bound;
    assert(!wui_tk_view_mount(&root, &diagnostic));
    assert(diagnostic.error == WUI_TK_VIEW_ERR_INVALID_ARG);
    assert(diagnostic.node == &children[1]);
    assert(bound == NULL);

    children[1].bind.input = NULL;
    struct wui_tk_view *view = wui_tk_view_mount(&root, &diagnostic);
    assert(view && diagnostic.error == WUI_TK_VIEW_OK && !diagnostic.node);
    assert(bound != NULL);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("name")) == wui_tk_input_widget(bound));
    assert(wui_tk_debug_find(wui_tk_view_root(view), "@name") == wui_tk_input_widget(bound));
    wui_tk_view_destroy(view);
    assert(bound == NULL);

    wui_tk_view_diagnostic null_diag = {0};
    assert(!wui_tk_view_mount(NULL, &null_diag));
    assert(null_diag.error == WUI_TK_VIEW_ERR_INVALID_ARG);
}

static void view_children_macro_test(void) {
    int calls = 0;
    const wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        WUI_TK_TEST_CHILDREN(
            { .kind = WUI_TK_NODE_LABEL, .props.label.text = WUI_TK_LIT("First") },
            { .kind = WUI_TK_NODE_BUTTON, .action_id = ++calls },
            { .kind = WUI_TK_NODE_INPUT }
        ),
    };
    assert(calls == 1);
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);
    assert(wui_tk_widget_child_count(wui_tk_view_root(view)) == 3);
    wui_tk_view_destroy(view);
}

static void view_dropdown_overlay_test(void) {
    const wui_tk_dropdown_item items[] = { { "One", "one" } };
    wui_tk_dropdown *dropdown = NULL;
    wui_tk_node_desc child = {
        .kind = WUI_TK_NODE_DROPDOWN,
        .key = WUI_TK_LIT("choice"),
        .bind.dropdown = &dropdown,
        .props.dropdown = { .items = items, .item_count = 1 },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("content"),
        .children = &child,
        .child_count = 1,
    };
    wui_tk_view_diagnostic diagnostic = {0};
    struct wui_tk_view *view = wui_tk_view_mount(&root, &diagnostic);
    assert(view && dropdown);
    assert(wui_tk_view_root(view) == wui_tk_view_find_key(view, WUI_TK_LIT("content")));
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(300, 200));
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_dropdown_open(dropdown));
    assert(wui_tk_dropdown_is_open(dropdown));
    /* The list floats above the view root, as a surface overlay. */
    assert(wui_tk_surface_overlay_count(&surface) == 1);
    wui_tk_dropdown_close(dropdown);
    assert(wui_tk_surface_overlay_count(&surface) == 0);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
}

struct supplied_control {
    wui_tk_widget widget;
    int *destroyed;
};

static bool supplied_control_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    if (event->kind != WUI_TK_EVENT_KEY ||
        event->data.key.action == WUI_TK_UI_KEY_RELEASE ||
        event->data.key.key != WUI_TK_UI_KEY_ENTER) {
        return false;
    }
    return wui_tk_widget_notify(
        widget, (wui_tk_action){ .kind = WUI_TK_ACTION_ACTIVATE, .id = 42 });
}

static void supplied_control_destroy(wui_tk_widget *widget) {
    struct supplied_control *control =
        WUI_TK_CONTAINER_OF(widget, struct supplied_control, widget);
    (*control->destroyed)++;
}

static const wui_tk_widget_ops SUPPLIED_CONTROL_OPS = {
    .name = "supplied-control",
    .event = supplied_control_event,
    .destroy = supplied_control_destroy,
};

static void view_supplied_widget_test(void) {
    int destroyed = 0, action = 0;
    struct supplied_control control = { .destroyed = &destroyed };
    wui_tk_widget_init(&control.widget, &SUPPLIED_CONTROL_OPS, NULL);
    wui_tk_widget_set_focusable(&control.widget, true);
    wui_tk_widget_set_style_identity(&control.widget, "original", NULL, "custom");
    wui_tk_node_desc children[] = {
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("custom"),
          .props.widget = &control.widget },
        { .kind = WUI_TK_NODE_LABEL, .key = WUI_TK_LIT("other") },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .children = children,
        .child_count = 2,
        .on_action = record_id,
        .action_userdata = &action,
    };
    wui_tk_view_diagnostic diagnostic = {0};

    /* A failed mount leaves the supplied widget ready for a later mount. */
    children[1].key = WUI_TK_LIT("custom");
    assert(!wui_tk_view_mount(&root, &diagnostic));
    assert(diagnostic.error == WUI_TK_VIEW_ERR_DUPLICATE_KEY);
    assert(!control.widget.parent && !wui_tk_widget_surface(&control.widget));
    assert(!destroyed);
    children[1].key = WUI_TK_LIT("other");

    struct wui_tk_view *view = wui_tk_view_mount(&root, &diagnostic);
    assert(view && wui_tk_view_find_key(view, WUI_TK_LIT("custom")) == &control.widget);
    assert(wui_tk_debug_find(wui_tk_view_root(view), "@custom") == &control.widget);
    assert(wui_tk_debug_find(wui_tk_view_root(view), ".original") == &control.widget);
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(100, 100));
    wui_tk_surface_focus(&surface, &control.widget);
    wui_tk_ui_event enter = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 0);
    assert(wui_tk_surface_dispatch(&surface, &enter));
    assert(action == 42);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
    assert(destroyed == 1);
}

static void view_supplied_widget_validation_test(void) {
    wui_tk_widget widget = {0};
    wui_tk_node_desc node = { .kind = WUI_TK_NODE_WIDGET, .props.widget = &widget };
    wui_tk_view_diagnostic diagnostic = {0};
    assert(!wui_tk_view_mount(&node, &diagnostic));
    assert(diagnostic.error == WUI_TK_VIEW_ERR_INVALID_ARG);

    wui_tk_widget_init(&widget, NULL, NULL);
    wui_tk_node_desc children[] = { node, node };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .children = children,
        .child_count = 2,
    };
    assert(!wui_tk_view_mount(&root, &diagnostic));
    assert(diagnostic.node == &children[1]);
    assert(!widget.parent);

    wui_tk_widget parent = {0};
    wui_tk_widget_init(&parent, NULL, NULL);
    assert(wui_tk_widget_add_child(&parent, &widget));
    assert(!wui_tk_view_mount(&node, &diagnostic));
    assert(widget.parent == &parent);
    assert(wui_tk_widget_remove_child(&parent, &widget));
    struct wui_tk_view *view = wui_tk_view_mount(&node, &diagnostic);
    assert(view && wui_tk_view_root(view) == &widget);
    wui_tk_view_destroy(view);
    wui_tk_widget_destroy(&parent);
}

static const wui_tk_widget_ops SINGLE_CHILD_OPS = {
    .name = "single-child",
    .child_limit = 1,
};

static void view_supplied_container_test(void) {
    wui_tk_widget container = {0};
    wui_tk_widget_init(&container, &SINGLE_CHILD_OPS, NULL);
    wui_tk_node_desc child = {
        .kind = WUI_TK_NODE_BUTTON,
        .key = WUI_TK_LIT("button"),
        .props.button = { .text = WUI_TK_LIT("Apply") },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("container"),
        .props.widget = &container,
        .children = &child,
        .child_count = 1,
    };
    wui_tk_view_diagnostic diagnostic = {0};
    struct wui_tk_view *view = wui_tk_view_mount(&root, &diagnostic);
    assert(view);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("container")) == &container);
    assert(wui_tk_widget_child_count(&container) == 1);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("button")) ==
           wui_tk_widget_child_at(&container, 0));
    wui_tk_view_destroy(view);

    wui_tk_widget old_child = {0};
    wui_tk_widget_init(&container, &SINGLE_CHILD_OPS, NULL);
    wui_tk_widget_init(&old_child, NULL, NULL);
    assert(wui_tk_widget_add_child(&container, &old_child));
    assert(!wui_tk_view_mount(&root, &diagnostic));
    assert(diagnostic.error == WUI_TK_VIEW_ERR_INVALID_CHILDREN);
    assert(diagnostic.node == &child);
    assert(wui_tk_widget_child_count(&container) == 1);
    assert(wui_tk_widget_child_at(&container, 0) == &old_child);
    assert(!container.parent);
    wui_tk_widget_destroy(&container);
}

static void view_supplied_root_with_popup_test(void) {
    int destroyed = 0;
    struct supplied_control control = { .destroyed = &destroyed };
    wui_tk_widget_init(&control.widget, &SUPPLIED_CONTROL_OPS, NULL);
    const wui_tk_dropdown_item items[] = { { "One", "one" } };
    wui_tk_dropdown *dropdown = NULL;
    wui_tk_node_desc child = {
        .kind = WUI_TK_NODE_DROPDOWN,
        .bind.dropdown = &dropdown,
        .props.dropdown = { .items = items, .item_count = 1 },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("content"),
        .props.widget = &control.widget,
        .children = &child,
        .child_count = 1,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && dropdown);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("content")) == &control.widget);
    assert(wui_tk_view_root(view) == &control.widget);
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(300, 200));
    assert(wui_tk_dropdown_open(dropdown));
    wui_tk_view_destroy(view);
    assert(!wui_tk_surface_root(&surface));
    assert(!wui_tk_surface_has_modal(&surface));
    assert(destroyed == 1);
    wui_tk_surface_destroy(&surface);
}

static bool view_root_event(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    (void)widget;
    if (event->kind != WUI_TK_EVENT_KEY || event->data.key.key != WUI_TK_UI_KEY_ESCAPE) {
        return false;
    }
    (*(int *)userdata)++;
    return true;
}

static void view_root_keyboard_test(void) {
    int calls = 0;
    wui_tk_node_desc child = { .kind = WUI_TK_NODE_DROPDOWN };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("content"),
        .children = &child,
        .child_count = 1,
        .on_event = view_root_event,
        .event_userdata = &calls,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);
    wui_tk_widget *content = wui_tk_view_root(view);
    assert(content == wui_tk_view_find_key(view, WUI_TK_LIT("content")));
    wui_tk_surface surface = {0};
    show(&surface, content, wui_tk_vec2i_make(300, 200));
    wui_tk_ui_event escape = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ESCAPE }, 0);
    assert(wui_tk_surface_dispatch(&surface, &escape));
    assert(calls == 1);
    wui_tk_surface_set_default_focus(&surface, content);
    assert(wui_tk_surface_dispatch(&surface, &escape));
    assert(calls == 2);
    assert(wui_tk_widget_event(content, &escape));
    assert(calls == 3);
    wui_tk_surface_focus(&surface, content);
    assert(wui_tk_surface_focused(&surface) == content);
    assert(wui_tk_surface_dispatch(&surface, &escape));
    assert(calls == 4);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
}

static void view_update_keeps_keyed_widgets_test(void) {
    wui_tk_button *apply = NULL;
    wui_tk_label *first = NULL;
    wui_tk_node_desc items[3] = {
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("first"),
          .bind.label = &first,
          .props.label = { .text = WUI_TK_LIT("First") } },
        { .kind = WUI_TK_NODE_BUTTON,
          .key = WUI_TK_LIT("apply"),
          .bind.button = &apply,
          .props.button = { .text = WUI_TK_LIT("Apply") } },
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("last"),
          .props.label = { .text = WUI_TK_LIT("Last") } },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("content"),
        .children = items,
        .child_count = 3,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(200, 120));
    wui_tk_surface_focus(&surface, &apply->widget);
    wui_tk_widget *last = wui_tk_view_find_key(view, WUI_TK_LIT("last"));

    /* The same keys in a new order keep the widgets. */
    wui_tk_node_desc reordered[3] = { items[2], items[1], items[0] };
    root.children = reordered;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("first")) == &first->widget);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("apply")) == &apply->widget);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("last")) == last);
    assert(wui_tk_widget_child_count(wui_tk_view_root(view)) == 3);
    assert(wui_tk_widget_child_at(wui_tk_view_root(view), 0) == last);
    assert(wui_tk_widget_child_at(wui_tk_view_root(view), 2) == &first->widget);
    assert(wui_tk_surface_focused(&surface) == &apply->widget);

    /* A new node gets a new widget. */
    wui_tk_node_desc added = {
        .kind = WUI_TK_NODE_LABEL,
        .key = WUI_TK_LIT("added"),
        .props.label = { .text = WUI_TK_LIT("Added") },
    };
    wui_tk_node_desc grown[4] = { items[2], items[1], items[0], added };
    root.children = grown;
    root.child_count = 4;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("added")) != NULL);
    assert(wui_tk_widget_child_count(wui_tk_view_root(view)) == 4);

    /* A removed node loses its widget and its handle. */
    wui_tk_node_desc shrunk[2] = { items[1], items[0] };
    root.children = shrunk;
    root.child_count = 2;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("last")) == NULL);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("apply")) == &apply->widget);
    assert(wui_tk_widget_child_count(wui_tk_view_root(view)) == 2);

    /* The new properties show on the widgets that stayed. */
    items[0].props.label.text = WUI_TK_LIT("Renamed");
    items[1].props.button.text = WUI_TK_LIT("Send");
    items[1].props.button.disabled = true;
    wui_tk_node_desc updated[2] = { items[1], items[0] };
    root.children = updated;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(!strcmp(wui_tk_label_text(first), "Renamed"));
    assert(!strcmp(wui_tk_button_text(apply), "Send"));
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
}

static void view_update_releases_removed_node_test(void) {
    wui_tk_label *note = NULL;
    wui_tk_node_desc child = {
        .kind = WUI_TK_NODE_LABEL,
        .key = WUI_TK_LIT("note"),
        .bind.label = &note,
    };
    wui_tk_node_desc row = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("row"),
        .children = &child,
        .child_count = 1,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&row, NULL);
    assert(view && note);
    assert(wui_tk_view_update(view, &row, NULL));
    assert(wui_tk_widget_child_count(wui_tk_view_root(view)) == 1);

    /* A tree without the node releases the node and its handle. */
    row.children = NULL;
    row.child_count = 0;
    assert(wui_tk_view_update(view, &row, NULL));
    assert(note == NULL);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("note")) == NULL);
    assert(wui_tk_widget_child_count(wui_tk_view_root(view)) == 0);
    wui_tk_view_destroy(view);
}

struct view_update_probe {
    struct wui_tk_view *view;
    const wui_tk_node_desc *next;
    int updates;
};

static bool view_update_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct view_update_probe *probe = userdata;
    if (action->kind != WUI_TK_ACTION_ACTIVATE) {
        return false;
    }
    probe->updates += wui_tk_view_update(probe->view, probe->next, NULL) ? 1 : 0;
    return true;
}

static void view_update_from_a_handler_test(void) {
    wui_tk_label *status = NULL;
    wui_tk_node_desc children[2] = {
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("status"),
          .bind.label = &status,
          .props.label = { .text = WUI_TK_LIT("Idle") } },
        { .kind = WUI_TK_NODE_BUTTON,
          .key = WUI_TK_LIT("go"),
          .action_id = 1,
          .props.button = { .text = WUI_TK_LIT("Go") } },
    };
    wui_tk_node_desc shorter = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = &children[1],
        .child_count = 1,
    };
    struct view_update_probe probe = { .next = &shorter };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = children,
        .child_count = 2,
        .on_action = view_update_action,
        .action_userdata = &probe,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && status);
    probe.view = view;
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(200, 120));
    wui_tk_widget *button = wui_tk_view_find_key(view, WUI_TK_LIT("go"));
    wui_tk_surface_focus(&surface, button);

    /* A handler updates the view while the surface is busy. */
    wui_tk_ui_event enter = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 0);
    assert(wui_tk_surface_dispatch(&surface, &enter));
    assert(probe.updates == 1);
    assert(!wui_tk_surface_busy(&surface));
    assert(status == NULL);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("status")) == NULL);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("go")) == button);
    assert(wui_tk_widget_child_count(wui_tk_view_root(view)) == 1);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
}

static void view_observer_clears_a_destroyed_widget_test(void) {
    wui_tk_button *button = NULL;
    wui_tk_node_desc child = {
        .kind = WUI_TK_NODE_BUTTON,
        .key = WUI_TK_LIT("go"),
        .bind.button = &button,
        .props.button = { .text = WUI_TK_LIT("Go") },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = &child,
        .child_count = 1,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && button);
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(200, 120));

    wui_tk_widget_destroy(&button->widget);
    assert(button == NULL);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("go")) == NULL);
    assert(wui_tk_widget_child_count(wui_tk_view_root(view)) == 0);

    assert(wui_tk_view_update(view, &root, NULL));
    assert(button != NULL);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("go")) == &button->widget);
    assert(wui_tk_widget_child_count(wui_tk_view_root(view)) == 1);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
}

static void view_list_and_menu_node_test(void) {
    const wui_tk_list_item items[] = {
        { .label = "One", .action = 1 },
        { .label = "Two", .action = 2 },
    };
    const wui_tk_menu_item menu_items[] = {
        { .label = "Open", .action = 10 },
        { .label = "Quit", .action = 11 },
    };
    wui_tk_list *list = NULL;
    wui_tk_menu *menu = NULL;
    wui_tk_node_desc children[] = {
        { .kind = WUI_TK_NODE_LIST,
          .key = WUI_TK_LIT("choices"),
          .bind.list = &list,
          .class_name = WUI_TK_LIT("choices"),
          .props.list = { .items = items, .count = 2, .selected = 1 } },
        { .kind = WUI_TK_NODE_MENU,
          .key = WUI_TK_LIT("commands"),
          .bind.menu = &menu,
          .props.menu = { .items = menu_items, .count = 2 } },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = children,
        .child_count = 2,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && list && menu);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("choices")) == wui_tk_list_widget(list));
    wui_tk_widget *layer = wui_tk_view_find_key(view, WUI_TK_LIT("commands"));
    assert(layer && layer == wui_tk_widget_child_at(wui_tk_view_root(view), 1));
    assert(wui_tk_list_count(list) == 2);
    assert(wui_tk_list_selected(list) == 1);
    assert(wui_tk_menu_is_open(menu));
    assert(wui_tk_menu_level_count(menu) == 1);
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(300, 200));
    assert(wui_tk_widget_child_at(layer, 0) == wui_tk_menu_level_widget(menu, 0));

    wui_tk_node_desc shrunk = {
        .kind = WUI_TK_NODE_LIST,
        .key = WUI_TK_LIT("choices"),
        .bind.list = &list,
        .props.list = { .items = items, .count = 1 },
    };
    children[0] = shrunk;
    children[1].props.menu.count = 0;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(wui_tk_list_count(list) == 1);
    assert(menu && !wui_tk_menu_is_open(menu));
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("commands")) == layer);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
    assert(!list && !menu);
}

static void view_menu_node_frees_its_items_test(void) {
    const wui_tk_menu_item items[] = {
        { .label = "Open", .action = 10 },
        { .label = "Quit", .action = 11 },
    };
    wui_tk_menu *menu = NULL;
    wui_tk_node_desc child = {
        .kind = WUI_TK_NODE_MENU,
        .key = WUI_TK_LIT("commands"),
        .bind.menu = &menu,
        .props.menu = { .items = items, .count = 2 },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = &child,
        .child_count = 1,
    };
    wui_tk_node_desc empty = { .kind = WUI_TK_NODE_COLUMN, .key = WUI_TK_LIT("root") };

    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && menu && wui_tk_menu_is_open(menu));
    assert(wui_tk_view_update(view, &empty, NULL));
    assert(menu == NULL);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("commands")) == NULL);
    assert(wui_tk_view_update(view, &root, NULL));
    assert(menu && wui_tk_menu_is_open(menu));
    wui_tk_view_destroy(view);
    assert(menu == NULL);
}

static void view_list_update_to_empty_test(void) {
    const wui_tk_list_item items[] = {
        { .label = "One", .action = 1 },
        { .label = "Two", .action = 2 },
    };
    wui_tk_list *list = NULL;
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_LIST,
        .key = WUI_TK_LIT("choices"),
        .bind.list = &list,
        .props.list = { .items = items, .count = 2 },
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && list && wui_tk_list_count(list) == 2);

    root.props.list.items = NULL;
    root.props.list.count = 0;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(wui_tk_list_count(list) == 0);
    assert(wui_tk_list_item_at(list, 0) == NULL);
    wui_tk_view_destroy(view);
}

static void view_failed_update_keeps_widgets_test(void) {
    wui_tk_label *label = NULL;
    wui_tk_node_desc status = {
        .kind = WUI_TK_NODE_LABEL,
        .key = WUI_TK_LIT("status"),
        .class_name = WUI_TK_LIT("status-label"),
        .bind.label = &label,
        .props.label = { .text = WUI_TK_LIT("x") },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .class_name = WUI_TK_LIT("root-box"),
        .children = &status,
        .child_count = 1,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && label);
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(200, 100));
    wui_tk_surface_prepare(&surface);

    wui_tk_widget full = {0}, old_child = {0};
    wui_tk_widget_init(&full, &SINGLE_CHILD_OPS, NULL);
    wui_tk_widget_init(&old_child, NULL, NULL);
    assert(wui_tk_widget_add_child(&full, &old_child));
    wui_tk_node_desc inner = {
        .kind = WUI_TK_NODE_LABEL,
        .key = WUI_TK_LIT("inner"),
        .props.label = { .text = WUI_TK_LIT("y") },
    };
    wui_tk_node_desc changed = status;
    changed.class_name = WUI_TK_LIT("changed-label");
    changed.props.label.text = WUI_TK_LIT("changed");
    wui_tk_node_desc kids[] = {
        changed,
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("full"),
          .props.widget = &full,
          .children = &inner,
          .child_count = 1 },
    };
    wui_tk_node_desc bad = root;
    bad.class_name = WUI_TK_LIT("changed-box");
    bad.children = kids;
    bad.child_count = 2;
    wui_tk_view_diagnostic diagnostic = {0};
    assert(!wui_tk_view_update(view, &bad, &diagnostic));
    assert(diagnostic.error == WUI_TK_VIEW_ERR_INVALID_CHILDREN);
    assert(diagnostic.node == &inner);

    wui_tk_surface_prepare(&surface);
    wui_tk_widget *view_root = wui_tk_view_root(view);
    assert(wui_tk_debug_find(view_root, ".root-box") == view_root);
    assert(wui_tk_debug_find(view_root, ".status-label") == &label->widget);
    assert(wui_tk_debug_find(view_root, "@status") == &label->widget);
    assert(!strcmp(wui_tk_label_text(label), "x"));
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("full")) == NULL);
    assert(!full.parent && wui_tk_widget_child_count(&full) == 1);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
    wui_tk_widget_destroy(&full);
}

struct menu_close_probe {
    struct wui_tk_view *view;
    const wui_tk_node_desc *next;
    bool destroy;
    int closes;
    bool nested_ok;
    wui_tk_view_diagnostic nested;
};

static bool menu_close_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct menu_close_probe *probe = userdata;
    if (action->kind != WUI_TK_ACTION_CLOSE) {
        return true;
    }
    probe->closes++;
    struct wui_tk_view *view = probe->view;
    if (!view) {
        return true;
    }
    if (probe->destroy) {
        probe->view = NULL;
        wui_tk_view_destroy(view);
    } else {
        probe->nested_ok = wui_tk_view_update(view, probe->next, &probe->nested);
    }
    return true;
}

static const wui_tk_menu_item CLOSE_PROBE_ITEMS[] = {
    { .label = "Open", .action = 10 },
    { .label = "More", .action = 12, .flags = WUI_TK_LIST_ITEM_SUBMENU },
};

static const wui_tk_menu_item CLOSE_PROBE_SUBMENU[] = {
    { .label = "Alpha", .action = 21 },
};

static const wui_tk_menu_item *close_probe_submenu(void *userdata, int32_t action, int32_t *n) {
    (void)userdata;
    *n = action == 12 ? 1 : 0;
    return action == 12 ? CLOSE_PROBE_SUBMENU : NULL;
}

static void view_update_from_an_update_test(void) {
    wui_tk_menu *menu = NULL;
    struct menu_close_probe probe = {0};
    wui_tk_node_desc child = {
        .kind = WUI_TK_NODE_MENU,
        .key = WUI_TK_LIT("commands"),
        .bind.menu = &menu,
        .on_action = menu_close_action,
        .action_userdata = &probe,
        .props.menu = { .items = CLOSE_PROBE_ITEMS, .count = 2 },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = &child,
        .child_count = 1,
    };
    wui_tk_node_desc other = {
        .kind = WUI_TK_NODE_LABEL,
        .key = WUI_TK_LIT("status"),
        .props.label = { .text = WUI_TK_LIT("x") },
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && menu && wui_tk_menu_is_open(menu));
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(300, 200));
    wui_tk_surface_prepare(&surface);
    wui_tk_menu *original_menu = menu;
    wui_tk_widget *layer = wui_tk_view_find_key(view, WUI_TK_LIT("commands"));
    assert(layer && wui_tk_widget_child_at(layer, 0) == wui_tk_menu_level_widget(menu, 0));
    probe.view = view;
    probe.next = &other;

    child.props.menu.count = 0;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(probe.closes == 1);
    assert(!probe.nested_ok);
    assert(probe.nested.error == WUI_TK_VIEW_ERR_BUSY);
    assert(menu && !wui_tk_menu_is_open(menu));
    assert(menu == original_menu);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("commands")) == layer);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("status")) == NULL);
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
}

static void view_destroy_from_an_update_test(void) {
    wui_tk_menu *menu = NULL;
    struct menu_close_probe probe = { .destroy = true };
    wui_tk_node_desc child = {
        .kind = WUI_TK_NODE_MENU,
        .key = WUI_TK_LIT("commands"),
        .bind.menu = &menu,
        .on_action = menu_close_action,
        .action_userdata = &probe,
        .props.menu = { .items = CLOSE_PROBE_ITEMS, .count = 2 },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = &child,
        .child_count = 1,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && menu);
    probe.view = view;

    child.props.menu.count = 0;
    wui_tk_view_diagnostic diagnostic = {0};
    assert(!wui_tk_view_update(view, &root, &diagnostic));
    assert(diagnostic.error == WUI_TK_VIEW_ERR_BUSY);
    assert(probe.closes == 1);
    assert(probe.view == NULL);
    assert(menu == NULL);
}

static void view_update_keeps_an_open_menu_test(void) {
    wui_tk_menu *menu = NULL;
    struct menu_close_probe probe = {0};
    wui_tk_node_desc child = {
        .kind = WUI_TK_NODE_MENU,
        .key = WUI_TK_LIT("commands"),
        .bind.menu = &menu,
        .on_action = menu_close_action,
        .action_userdata = &probe,
        .props.menu = {
            .items = CLOSE_PROBE_ITEMS,
            .count = 2,
            .on_submenu = close_probe_submenu,
        },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = &child,
        .child_count = 1,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && menu);
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(300, 200));
    wui_tk_surface_prepare(&surface);
    wui_tk_widget *top = wui_tk_menu_level_widget(menu, 0);
    assert(top && wui_tk_widget_surface(top) == &surface);
    wui_tk_surface_focus(&surface, top);
    const wui_tk_ui_key keys[] = { WUI_TK_UI_KEY_END, WUI_TK_UI_KEY_RIGHT };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){ .key = keys[i] }, 0);
        wui_tk_surface_dispatch(&surface, &key);
    }
    assert(wui_tk_menu_level_count(menu) == 2);

    assert(wui_tk_view_update(view, &root, NULL));
    assert(probe.closes == 0);
    assert(wui_tk_menu_is_open(menu));
    assert(wui_tk_menu_level_count(menu) == 2);

    int other_userdata = 0;
    child.props.menu.submenu_userdata = &other_userdata;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(probe.closes == 0);
    assert(wui_tk_menu_is_open(menu));
    assert(wui_tk_menu_level_count(menu) == 1);

    child.props.menu.count = 1;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(probe.closes == 1);
    assert(wui_tk_menu_is_open(menu));
    assert(wui_tk_menu_level_count(menu) == 1);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
}

static void view_update_keeps_a_supplied_widget_test(void) {
    int destroyed = 0;
    struct supplied_control control = { .destroyed = &destroyed };
    wui_tk_widget_init(&control.widget, &SUPPLIED_CONTROL_OPS, NULL);
    wui_tk_node_desc custom = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("custom"),
        .props.widget = &control.widget,
    };
    wui_tk_node_desc boxes[] = {
        { .kind = WUI_TK_NODE_ROW,
          .key = WUI_TK_LIT("a"),
          .children = &custom,
          .child_count = 1 },
        { .kind = WUI_TK_NODE_ROW, .key = WUI_TK_LIT("b") },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = boxes,
        .child_count = 2,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);
    wui_tk_widget *a = wui_tk_view_find_key(view, WUI_TK_LIT("a"));
    wui_tk_widget *b = wui_tk_view_find_key(view, WUI_TK_LIT("b"));
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(200, 100));
    wui_tk_surface_prepare(&surface);

    assert(wui_tk_view_update(view, &root, NULL));
    assert(control.widget.parent == a);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("custom")) == &control.widget);

    wui_tk_widget full = {0}, old_child = {0};
    wui_tk_widget_init(&full, &SINGLE_CHILD_OPS, NULL);
    wui_tk_widget_init(&old_child, NULL, NULL);
    assert(wui_tk_widget_add_child(&full, &old_child));
    wui_tk_node_desc inner = { .kind = WUI_TK_NODE_LABEL, .key = WUI_TK_LIT("inner") };
    wui_tk_node_desc moved[] = {
        { .kind = WUI_TK_NODE_ROW, .key = WUI_TK_LIT("a") },
        { .kind = WUI_TK_NODE_ROW,
          .key = WUI_TK_LIT("b"),
          .children = &custom,
          .child_count = 1 },
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("full"),
          .props.widget = &full,
          .children = &inner,
          .child_count = 1 },
    };
    wui_tk_node_desc bad = root;
    bad.children = moved;
    bad.child_count = 3;
    assert(!wui_tk_view_update(view, &bad, NULL));
    assert(control.widget.parent == a);
    assert(wui_tk_widget_surface(&control.widget) == &surface);
    assert(!destroyed);
    wui_tk_widget_destroy(&full);

    root.children = moved;
    root.child_count = 2;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(control.widget.parent == b);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("custom")) == &control.widget);
    assert(!destroyed);
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
    assert(destroyed == 1);

    destroyed = 0;
    wui_tk_widget_init(&control.widget, &SUPPLIED_CONTROL_OPS, NULL);
    view = wui_tk_view_mount(&custom, NULL);
    assert(view && wui_tk_view_root(view) == &control.widget);
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(100, 100));
    assert(wui_tk_view_update(view, &custom, NULL));
    assert(wui_tk_view_root(view) == &control.widget);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
    assert(destroyed == 1);
}

struct supplied_set {
    int destroyed[4];
    struct supplied_control w[4];
};

static void supplied_set_init(struct supplied_set *set) {
    for (int i = 0; i < 4; i++) {
        set->destroyed[i] = 0;
        set->w[i] = (struct supplied_control){ .destroyed = &set->destroyed[i] };
        wui_tk_widget_init(&set->w[i].widget, &SUPPLIED_CONTROL_OPS, NULL);
    }
}

static int supplied_set_destroyed(const struct supplied_set *set) {
    int total = 0;
    for (int i = 0; i < 4; i++) {
        total += set->destroyed[i];
    }
    return total;
}

static void view_update_rearranges_supplied_widgets_test(void) {
    struct supplied_set set;
    supplied_set_init(&set);
    wui_tk_widget *p = &set.w[0].widget;
    wui_tk_widget *c = &set.w[1].widget;
    wui_tk_widget *q = &set.w[2].widget;

    wui_tk_node_desc p0 = { .kind = WUI_TK_NODE_WIDGET, .key = WUI_TK_LIT("p"), .props.widget = p };
    wui_tk_node_desc k0[] = {
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("q"),
          .props.widget = q,
          .children = &p0,
          .child_count = 1 },
        { .kind = WUI_TK_NODE_WIDGET, .key = WUI_TK_LIT("c"), .props.widget = c },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = k0,
        .child_count = 2,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);
    wui_tk_widget *top = wui_tk_view_root(view);
    wui_tk_surface surface = {0};
    show(&surface, top, wui_tk_vec2i_make(200, 100));

    wui_tk_node_desc q1 = { .kind = WUI_TK_NODE_WIDGET, .key = WUI_TK_LIT("q"), .props.widget = q };
    wui_tk_node_desc n1 = {
        .kind = WUI_TK_NODE_ROW,
        .key = WUI_TK_LIT("n"),
        .children = &q1,
        .child_count = 1,
    };
    wui_tk_node_desc c1 = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("c"),
        .props.widget = c,
        .children = &n1,
        .child_count = 1,
    };
    wui_tk_widget full = {0}, old_child = {0};
    wui_tk_widget_init(&full, &SINGLE_CHILD_OPS, NULL);
    wui_tk_widget_init(&old_child, NULL, NULL);
    assert(wui_tk_widget_add_child(&full, &old_child));
    wui_tk_node_desc inner = { .kind = WUI_TK_NODE_LABEL, .key = WUI_TK_LIT("inner") };
    wui_tk_node_desc k1[] = {
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("p"),
          .props.widget = p,
          .children = &c1,
          .child_count = 1 },
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("full"),
          .props.widget = &full,
          .children = &inner,
          .child_count = 1 },
    };
    wui_tk_node_desc next = root;
    next.children = k1;
    next.child_count = 2;
    assert(!wui_tk_view_update(view, &next, NULL));
    assert(q->parent == top && p->parent == q && c->parent == top);
    assert(wui_tk_widget_child_at(top, 0) == q && wui_tk_widget_child_at(top, 1) == c);
    assert(!full.parent);
    assert(supplied_set_destroyed(&set) == 0);
    wui_tk_widget_destroy(&full);

    next.child_count = 1;
    assert(wui_tk_view_update(view, &next, NULL));
    wui_tk_widget *n = wui_tk_view_find_key(view, WUI_TK_LIT("n"));
    assert(p->parent == top && c->parent == p && n->parent == c && q->parent == n);
    assert(supplied_set_destroyed(&set) == 0);

    wui_tk_node_desc d3 = { .kind = WUI_TK_NODE_WIDGET, .key = WUI_TK_LIT("w3"), .props.widget = q };
    wui_tk_node_desc d2 = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("w2"),
        .props.widget = c,
        .children = &d3,
        .child_count = 1,
    };
    wui_tk_node_desc d1 = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("w1"),
        .props.widget = p,
        .children = &d2,
        .child_count = 1,
    };
    root = (wui_tk_node_desc){
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = &d1,
        .child_count = 1,
    };
    assert(wui_tk_view_update(view, &root, NULL));
    assert(p->parent == top && c->parent == p && q->parent == c);
    wui_tk_node_desc e1 = { .kind = WUI_TK_NODE_WIDGET, .key = WUI_TK_LIT("w1"), .props.widget = p };
    wui_tk_node_desc e[] = {
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("w3"),
          .props.widget = q,
          .children = &e1,
          .child_count = 1 },
        { .kind = WUI_TK_NODE_WIDGET, .key = WUI_TK_LIT("w2"), .props.widget = c },
    };
    root.children = e;
    root.child_count = 2;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(q->parent == top && p->parent == q && c->parent == top);
    assert(wui_tk_widget_child_at(top, 0) == q && wui_tk_widget_child_at(top, 1) == c);
    assert(supplied_set_destroyed(&set) == 0);
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
    assert(set.destroyed[0] == 1 && set.destroyed[1] == 1 && set.destroyed[2] == 1);
    wui_tk_widget_destroy(&set.w[3].widget);
}

static void view_update_makes_a_supplied_widget_the_root_test(void) {
    int destroyed = 0;
    struct supplied_control control = { .destroyed = &destroyed };
    wui_tk_widget_init(&control.widget, &SUPPLIED_CONTROL_OPS, NULL);
    wui_tk_node_desc w = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("w"),
        .props.widget = &control.widget,
    };
    wui_tk_node_desc row = {
        .kind = WUI_TK_NODE_ROW,
        .key = WUI_TK_LIT("c"),
        .children = &w,
        .child_count = 1,
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = &row,
        .child_count = 1,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);

    assert(wui_tk_view_update(view, &w, NULL));
    assert(wui_tk_view_root(view) == &control.widget);
    assert(!control.widget.parent);
    assert(!destroyed);

    assert(wui_tk_view_update(view, &root, NULL));
    assert(control.widget.parent == wui_tk_view_find_key(view, WUI_TK_LIT("c")));
    assert(!destroyed);
    wui_tk_view_destroy(view);
    assert(destroyed == 1);
}

static void view_update_counts_only_planned_children_test(void) {
    struct supplied_set set;
    supplied_set_init(&set);
    wui_tk_widget box = {0};
    wui_tk_widget_init(&box, &SINGLE_CHILD_OPS, NULL);
    wui_tk_node_desc w = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("w"),
        .props.widget = &set.w[0].widget,
    };
    wui_tk_node_desc k0[] = {
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("box"),
          .props.widget = &box,
          .children = &w,
          .child_count = 1 },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = k0,
        .child_count = 1,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);
    wui_tk_node_desc label = { .kind = WUI_TK_NODE_LABEL, .key = WUI_TK_LIT("label") };
    wui_tk_node_desc k1[] = {
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("box"),
          .props.widget = &box,
          .children = &label,
          .child_count = 1 },
        w,
    };
    root.children = k1;
    root.child_count = 2;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(set.w[0].widget.parent == wui_tk_view_root(view));
    assert(wui_tk_widget_child_at(&box, 0) == wui_tk_view_find_key(view, WUI_TK_LIT("label")));
    wui_tk_view_destroy(view);
    assert(set.destroyed[0] == 1);
    for (int i = 1; i < 4; i++) {
        wui_tk_widget_destroy(&set.w[i].widget);
    }

    wui_tk_node_desc a = {
        .kind = WUI_TK_NODE_LABEL,
        .props.label = { .text = WUI_TK_LIT("a") },
    };
    wui_tk_node_desc scroll = {
        .kind = WUI_TK_NODE_SCROLLVIEW,
        .key = WUI_TK_LIT("sv"),
        .children = &a,
        .child_count = 1,
    };
    view = wui_tk_view_mount(&scroll, NULL);
    assert(view);
    wui_tk_node_desc b = {
        .kind = WUI_TK_NODE_BUTTON,
        .key = WUI_TK_LIT("b"),
        .props.button = { .text = WUI_TK_LIT("b") },
    };
    scroll.children = &b;
    assert(wui_tk_view_update(view, &scroll, NULL));
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("b"))->parent == wui_tk_view_root(view));
    wui_tk_view_destroy(view);
}

static void view_update_rejects_the_owner_of_the_root_test(void) {
    for (int deep = 0; deep < 2; deep++) {
        int destroyed = 0;
        struct supplied_control owner = { .destroyed = &destroyed };
        wui_tk_widget_init(&owner.widget, &SUPPLIED_CONTROL_OPS, NULL);
        static const wui_tk_menu_item items[] = { { .label = "Open", .action = 1 } };
        wui_tk_label *label = NULL;
        wui_tk_menu *menu = NULL;
        wui_tk_node_desc kids[] = {
            { .kind = WUI_TK_NODE_LABEL,
              .key = WUI_TK_LIT("l"),
              .bind.label = &label,
              .props.label = { .text = WUI_TK_LIT("Idle") } },
            { .kind = WUI_TK_NODE_MENU,
              .key = WUI_TK_LIT("m"),
              .bind.menu = &menu,
              .props.menu = { .items = items, .count = 1 } },
        };
        wui_tk_node_desc root = {
            .kind = WUI_TK_NODE_COLUMN,
            .key = WUI_TK_LIT("root"),
            .children = kids,
            .child_count = 2,
        };
        struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
        assert(view && label && menu);
        wui_tk_widget *top = wui_tk_view_root(view);
        assert(wui_tk_widget_add_child(&owner.widget, top));

        wui_tk_node_desc x = {
            .kind = WUI_TK_NODE_WIDGET,
            .key = WUI_TK_LIT("x"),
            .props.widget = &owner.widget,
        };
        wui_tk_node_desc row = {
            .kind = WUI_TK_NODE_ROW,
            .key = WUI_TK_LIT("row"),
            .children = &x,
            .child_count = 1,
        };
        wui_tk_node_desc k2[] = { kids[0], kids[1], deep ? row : x };
        k2[0].props.label.text = WUI_TK_LIT("Busy");
        k2[1].props.menu.count = 0;
        wui_tk_node_desc next = root;
        next.children = k2;
        next.child_count = 3;
        wui_tk_view_diagnostic diagnostic = {0};
        assert(!wui_tk_view_update(view, &next, &diagnostic));
        assert(diagnostic.error == WUI_TK_VIEW_ERR_INVALID_CHILDREN);
        assert(wui_tk_view_root(view) == top && top->parent == &owner.widget);
        assert(!owner.widget.parent && !destroyed);
        assert(!strcmp(wui_tk_label_text(label), "Idle"));
        assert(wui_tk_menu_is_open(menu));
        assert(wui_tk_view_find_key(view, WUI_TK_LIT("x")) == NULL);
        assert(wui_tk_widget_child_count(top) == 2);
        wui_tk_view_destroy(view);
        wui_tk_widget_destroy(&owner.widget);
        assert(destroyed == 1);
    }
}

struct focus_out_control {
    wui_tk_widget widget;
    wui_tk_widget *container;
    wui_tk_widget *child;
    int added;
};

static bool focus_out_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct focus_out_control *control =
        WUI_TK_CONTAINER_OF(widget, struct focus_out_control, widget);
    if (event->kind == WUI_TK_EVENT_FOCUS_OUT && control->container &&
        wui_tk_widget_add_child(control->container, control->child)) {
        control->added++;
    }
    return false;
}

static const wui_tk_widget_ops FOCUS_OUT_OPS = {
    .name = "focus-out",
    .event = focus_out_event,
};

static void view_update_fails_when_a_handler_fills_a_container_test(void) {
    struct focus_out_control control = {0};
    wui_tk_widget_init(&control.widget, &FOCUS_OUT_OPS, NULL);
    wui_tk_widget_set_focusable(&control.widget, true);
    wui_tk_widget box = {0}, foreign = {0};
    wui_tk_widget_init(&box, &SINGLE_CHILD_OPS, NULL);
    wui_tk_widget_init(&foreign, NULL, NULL);
    wui_tk_label *status = NULL;
    wui_tk_node_desc w = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("w"),
        .props.widget = &control.widget,
    };
    wui_tk_node_desc a_kids[] = {
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("l1"),
          .props.label = { .text = WUI_TK_LIT("1") } },
        w,
    };
    wui_tk_node_desc kids[] = {
        { .kind = WUI_TK_NODE_ROW,
          .key = WUI_TK_LIT("a"),
          .children = a_kids,
          .child_count = 2 },
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("status"),
          .bind.label = &status,
          .props.label = { .text = WUI_TK_LIT("Idle") } },
        { .kind = WUI_TK_NODE_WIDGET, .key = WUI_TK_LIT("box"), .props.widget = &box },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = kids,
        .child_count = 3,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && status);
    wui_tk_widget *a = wui_tk_view_find_key(view, WUI_TK_LIT("a"));
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(200, 100));
    wui_tk_surface_focus(&surface, &control.widget);

    control.container = &box;
    control.child = &foreign;
    wui_tk_node_desc k2[] = { kids[0], kids[1], kids[2] };
    k2[0].child_count = 1;
    k2[1].props.label.text = WUI_TK_LIT("Busy");
    k2[2].children = &w;
    k2[2].child_count = 1;
    wui_tk_node_desc next = root;
    next.children = k2;
    wui_tk_view_diagnostic diagnostic = {0};
    assert(!wui_tk_view_update(view, &next, &diagnostic));
    assert(diagnostic.error == WUI_TK_VIEW_ERR_INVALID_CHILDREN);
    assert(control.added == 1);
    assert(control.widget.parent == a && wui_tk_widget_child_at(a, 1) == &control.widget);
    assert(!strcmp(wui_tk_label_text(status), "Idle"));
    assert(wui_tk_widget_child_count(&box) == 1 && foreign.parent == &box);

    control.container = NULL;
    assert(wui_tk_widget_remove_child(&box, &foreign));
    assert(wui_tk_view_update(view, &next, NULL));
    assert(control.widget.parent == &box);
    assert(!strcmp(wui_tk_label_text(status), "Busy"));
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
    wui_tk_widget_destroy(&foreign);
}

struct fill_on_close {
    wui_tk_widget *container;
    wui_tk_widget *child;
    int closes;
    bool added;
};

static bool fill_on_close_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct fill_on_close *probe = userdata;
    if (action->kind == WUI_TK_ACTION_CLOSE) {
        probe->closes++;
        probe->added = wui_tk_widget_add_child(probe->container, probe->child);
    }
    return true;
}

static void view_update_places_before_handlers_run_test(void) {
    int destroyed = 0;
    struct supplied_control control = { .destroyed = &destroyed };
    wui_tk_widget_init(&control.widget, &SUPPLIED_CONTROL_OPS, NULL);
    wui_tk_widget box = {0}, foreign = {0};
    wui_tk_widget_init(&box, &SINGLE_CHILD_OPS, NULL);
    wui_tk_widget_init(&foreign, NULL, NULL);
    struct fill_on_close probe = { .container = &box, .child = &foreign };
    static const wui_tk_menu_item items[] = { { .label = "Open", .action = 1 } };
    wui_tk_node_desc w = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("w"),
        .props.widget = &control.widget,
    };
    wui_tk_node_desc kids[] = {
        w,
        { .kind = WUI_TK_NODE_WIDGET, .key = WUI_TK_LIT("box"), .props.widget = &box },
        { .kind = WUI_TK_NODE_MENU,
          .key = WUI_TK_LIT("m"),
          .on_action = fill_on_close_action,
          .action_userdata = &probe,
          .props.menu = { .items = items, .count = 1 } },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = kids,
        .child_count = 3,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);

    wui_tk_node_desc k2[] = { kids[1], kids[2] };
    k2[0].children = &w;
    k2[0].child_count = 1;
    k2[1].props.menu.count = 0;
    wui_tk_node_desc next = root;
    next.children = k2;
    next.child_count = 2;
    assert(wui_tk_view_update(view, &next, NULL));
    assert(probe.closes == 1 && !probe.added);
    assert(control.widget.parent == &box && !foreign.parent);
    wui_tk_view_destroy(view);
    assert(destroyed == 1);
    wui_tk_widget_destroy(&foreign);
}

static void view_update_reorders_parents_with_children_test(void) {
    wui_tk_node_desc a_kids[] = {
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("l1"),
          .props.label = { .text = WUI_TK_LIT("1") } },
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("l2"),
          .props.label = { .text = WUI_TK_LIT("2") } },
    };
    wui_tk_node_desc kids[] = {
        { .kind = WUI_TK_NODE_ROW,
          .key = WUI_TK_LIT("a"),
          .children = a_kids,
          .child_count = 2 },
        { .kind = WUI_TK_NODE_ROW, .key = WUI_TK_LIT("b") },
        { .kind = WUI_TK_NODE_ROW, .key = WUI_TK_LIT("c") },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = kids,
        .child_count = 3,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);
    wui_tk_widget *a = wui_tk_view_find_key(view, WUI_TK_LIT("a"));
    wui_tk_widget *l1 = wui_tk_view_find_key(view, WUI_TK_LIT("l1"));
    wui_tk_widget *l2 = wui_tk_view_find_key(view, WUI_TK_LIT("l2"));

    wui_tk_node_desc reordered[] = { kids[2], kids[1], kids[0] };
    root.children = reordered;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("a")) == a &&
           wui_tk_view_find_key(view, WUI_TK_LIT("l1")) == l1);
    assert(l1->parent == a && l2->parent == a);
    assert(wui_tk_widget_child_at(a, 0) == l1 && wui_tk_widget_child_at(a, 1) == l2);
    assert(wui_tk_widget_child_at(wui_tk_view_root(view), 2) == a);
    assert(wui_tk_widget_child_count(wui_tk_view_find_key(view, WUI_TK_LIT("c"))) == 0);

    assert(wui_tk_view_update(view, &root, NULL));
    assert(l1->parent == a && l2->parent == a);
    wui_tk_view_destroy(view);
}

struct destroy_on_close {
    wui_tk_widget *victim;
    bool free_it;
};

static bool destroy_on_close_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct destroy_on_close *probe = userdata;
    if (action->kind != WUI_TK_ACTION_CLOSE || !probe->victim) {
        return true;
    }
    wui_tk_widget *victim = probe->victim;
    probe->victim = NULL;
    wui_tk_widget_destroy(victim);
    if (probe->free_it) {
        free(victim);
    }
    return true;
}

static void view_update_drops_a_widget_that_a_handler_destroys_test(void) {
    static const wui_tk_menu_item items[] = { { .label = "Open", .action = 1 } };
    wui_tk_label *label = NULL;
    struct destroy_on_close probe = {0};
    wui_tk_node_desc kids[] = {
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("l"),
          .bind.label = &label,
          .props.label = { .text = WUI_TK_LIT("Idle") } },
        { .kind = WUI_TK_NODE_MENU,
          .key = WUI_TK_LIT("m"),
          .on_action = destroy_on_close_action,
          .action_userdata = &probe,
          .props.menu = { .items = items, .count = 1 } },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = kids,
        .child_count = 2,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && label);
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(200, 100));

    probe.victim = wui_tk_label_widget(label);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("l")) == probe.victim);
    assert(wui_tk_debug_find(wui_tk_view_root(view), "@l") == probe.victim);
    kids[0].props.label.text = WUI_TK_LIT("Busy");
    kids[1].props.menu.count = 0;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(label == NULL);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("l")) == NULL);
    assert(wui_tk_debug_find(wui_tk_view_root(view), "@l") == NULL);
    assert(wui_tk_widget_child_count(wui_tk_view_root(view)) == 1);
    wui_tk_surface_prepare(&surface);

    kids[1].props.menu.count = 1;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(label && wui_tk_view_find_key(view, WUI_TK_LIT("l")) == wui_tk_label_widget(label));
    assert(label->widget.parent == wui_tk_view_root(view));
    assert(!strcmp(wui_tk_label_text(label), "Busy"));
    assert(wui_tk_view_update(view, &root, NULL));
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
}

static void view_update_forgets_a_supplied_widget_that_a_handler_frees_test(void) {
    static const wui_tk_menu_item items[] = { { .label = "Open", .action = 1 } };
    int destroyed = 0;
    struct supplied_control *control = calloc(1, sizeof(*control));
    assert(control);
    control->destroyed = &destroyed;
    wui_tk_widget_init(&control->widget, &SUPPLIED_CONTROL_OPS, NULL);
    struct destroy_on_close probe = {0};
    wui_tk_node_desc kids[] = {
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("w"),
          .props.widget = &control->widget },
        { .kind = WUI_TK_NODE_MENU,
          .key = WUI_TK_LIT("m"),
          .on_action = destroy_on_close_action,
          .action_userdata = &probe,
          .props.menu = { .items = items, .count = 1 } },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = kids,
        .child_count = 2,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);

    probe.victim = &control->widget;
    probe.free_it = true;
    kids[1].props.menu.count = 0;
    assert(wui_tk_view_update(view, &root, NULL));
    assert(destroyed == 1);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("w")) == NULL);
    wui_tk_node_desc menu_only = root;
    menu_only.children = &kids[1];
    menu_only.child_count = 1;
    assert(wui_tk_view_update(view, &menu_only, NULL));
    wui_tk_view_destroy(view);
    assert(destroyed == 1);
}

struct focus_out_hook {
    wui_tk_widget widget;
    void (*fn)(struct focus_out_hook *hook);
    wui_tk_widget *victim;
    wui_tk_widget *container;
    wui_tk_widget *child;
};

static bool focus_out_hook_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    struct focus_out_hook *hook = WUI_TK_CONTAINER_OF(widget, struct focus_out_hook, widget);
    if (event->kind == WUI_TK_EVENT_FOCUS_OUT && hook->fn) {
        void (*fn)(struct focus_out_hook *) = hook->fn;
        hook->fn = NULL;
        fn(hook);
    }
    return true;
}

static const wui_tk_widget_ops FOCUS_OUT_HOOK_OPS = {
    .name = "focus-out-hook",
    .event = focus_out_hook_event,
};

static void free_victim_and_fill(struct focus_out_hook *hook) {
    wui_tk_widget_destroy(hook->victim);
    free(hook->victim);
    hook->victim = NULL;
    assert(wui_tk_widget_add_child(hook->container, hook->child));
}

static void view_rollback_survives_a_freed_foreign_sibling_test(void) {
    struct focus_out_hook x = {0};
    wui_tk_widget_init(&x.widget, &FOCUS_OUT_HOOK_OPS, NULL);
    wui_tk_widget_set_focusable(&x.widget, true);
    wui_tk_widget owner = {0}, box = {0}, before = {0}, filler = {0};
    wui_tk_widget_init(&owner, NULL, NULL);
    wui_tk_widget_init(&box, &SINGLE_CHILD_OPS, NULL);
    wui_tk_widget_init(&before, NULL, NULL);
    wui_tk_widget_init(&filler, NULL, NULL);
    wui_tk_node_desc xd = {
        .kind = WUI_TK_NODE_WIDGET,
        .key = WUI_TK_LIT("x"),
        .props.widget = &x.widget,
    };
    wui_tk_node_desc kids[] = {
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("owner"),
          .props.widget = &owner,
          .children = &xd,
          .child_count = 1 },
        { .kind = WUI_TK_NODE_WIDGET, .key = WUI_TK_LIT("box"), .props.widget = &box },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = kids,
        .child_count = 2,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);
    wui_tk_widget *after = calloc(1, sizeof(*after));
    assert(after);
    wui_tk_widget_init(after, NULL, NULL);
    assert(wui_tk_widget_insert_child(&owner, &before, &x.widget));
    assert(wui_tk_widget_add_child(&owner, after));
    wui_tk_surface surface = {0};
    show(&surface, wui_tk_view_root(view), wui_tk_vec2i_make(200, 100));
    wui_tk_surface_focus(&surface, &x.widget);
    assert(wui_tk_surface_focused(&surface) == &x.widget);

    x.fn = free_victim_and_fill;
    x.victim = after;
    x.container = &box;
    x.child = &filler;
    wui_tk_node_desc in = { .kind = WUI_TK_NODE_LABEL, .key = WUI_TK_LIT("in") };
    wui_tk_node_desc k2[] = { kids[0], kids[1] };
    k2[0].children = NULL;
    k2[0].child_count = 0;
    k2[1].children = &in;
    k2[1].child_count = 1;
    wui_tk_node_desc next = root;
    next.children = k2;
    wui_tk_view_diagnostic diagnostic = {0};
    assert(!wui_tk_view_update(view, &next, &diagnostic));
    assert(diagnostic.error == WUI_TK_VIEW_ERR_INVALID_CHILDREN);
    assert(!x.victim);
    assert(wui_tk_widget_child_count(&owner) == 2);
    assert(wui_tk_widget_child_at(&owner, 0) == &before);
    assert(wui_tk_widget_child_at(&owner, 1) == &x.widget);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("x")) == &x.widget);

    assert(wui_tk_widget_remove_child(&box, &filler));
    assert(wui_tk_widget_remove_child(&owner, &before));
    wui_tk_surface_destroy(&surface);
    wui_tk_view_destroy(view);
    wui_tk_widget_destroy(&before);
    wui_tk_widget_destroy(&filler);
}

struct destroy_hook {
    wui_tk_widget widget;
    struct supplied_control *victim;
};

static void destroy_hook_destroy(wui_tk_widget *widget) {
    struct destroy_hook *hook = WUI_TK_CONTAINER_OF(widget, struct destroy_hook, widget);
    struct supplied_control *victim = hook->victim;
    hook->victim = NULL;
    if (victim) {
        wui_tk_widget_destroy(&victim->widget);
        free(victim);
    }
}

static const wui_tk_widget_ops DESTROY_HOOK_OPS = {
    .name = "destroy-hook",
    .destroy = destroy_hook_destroy,
};

static void view_destroy_skips_a_widget_that_a_hook_frees_test(void) {
    int destroyed = 0;
    struct destroy_hook hook = {0};
    wui_tk_widget_init(&hook.widget, &DESTROY_HOOK_OPS, NULL);
    hook.victim = calloc(1, sizeof(*hook.victim));
    assert(hook.victim);
    hook.victim->destroyed = &destroyed;
    wui_tk_widget_init(&hook.victim->widget, &SUPPLIED_CONTROL_OPS, NULL);
    wui_tk_node_desc kids[] = {
        { .kind = WUI_TK_NODE_WIDGET, .key = WUI_TK_LIT("hook"), .props.widget = &hook.widget },
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("victim"),
          .props.widget = &hook.victim->widget },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = kids,
        .child_count = 2,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);
    wui_tk_view_destroy(view);
    assert(!hook.victim);
    assert(destroyed == 1);
}

static void count_destroy(wui_tk_widget *widget, void *userdata) {
    (void)widget;
    (*(int *)userdata)++;
}

static void view_failed_update_keeps_the_caller_observer_test(void) {
    int destroyed = 0, observed = 0;
    struct supplied_control control = { .destroyed = &destroyed };
    wui_tk_widget_init(&control.widget, &SUPPLIED_CONTROL_OPS, NULL);
    wui_tk_widget_set_destroy_observer(&control.widget, count_destroy, &observed);
    wui_tk_widget full = {0}, own = {0};
    wui_tk_widget_init(&full, &SINGLE_CHILD_OPS, NULL);
    wui_tk_widget_init(&own, NULL, NULL);
    assert(wui_tk_widget_add_child(&full, &own));
    wui_tk_node_desc kids[] = {
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("l"),
          .props.label = { .text = WUI_TK_LIT("1") } },
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("root"),
        .children = kids,
        .child_count = 1,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view);

    wui_tk_node_desc inner = { .kind = WUI_TK_NODE_LABEL, .key = WUI_TK_LIT("inner") };
    wui_tk_node_desc k2[] = {
        kids[0],
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("w"),
          .props.widget = &control.widget },
        { .kind = WUI_TK_NODE_WIDGET,
          .key = WUI_TK_LIT("full"),
          .props.widget = &full,
          .children = &inner,
          .child_count = 1 },
    };
    wui_tk_node_desc next = root;
    next.children = k2;
    next.child_count = 3;
    assert(!wui_tk_view_update(view, &next, NULL));
    assert(!control.widget.parent && !destroyed && !observed);

    wui_tk_view_destroy(view);
    wui_tk_widget_destroy(&control.widget);
    assert(destroyed == 1 && observed == 1);
    wui_tk_widget_destroy(&full);
}

int main(void) {
    view_diagnostic_test();
    view_children_macro_test();
    view_dropdown_overlay_test();
    view_supplied_widget_test();
    view_supplied_widget_validation_test();
    view_supplied_container_test();
    view_supplied_root_with_popup_test();
    view_update_keeps_keyed_widgets_test();
    view_update_releases_removed_node_test();
    view_update_from_a_handler_test();
    view_observer_clears_a_destroyed_widget_test();
    view_list_and_menu_node_test();
    view_menu_node_frees_its_items_test();
    view_list_update_to_empty_test();
    view_failed_update_keeps_widgets_test();
    view_update_from_an_update_test();
    view_destroy_from_an_update_test();
    view_update_keeps_an_open_menu_test();
    view_update_keeps_a_supplied_widget_test();
    view_update_rearranges_supplied_widgets_test();
    view_update_makes_a_supplied_widget_the_root_test();
    view_update_counts_only_planned_children_test();
    view_update_rejects_the_owner_of_the_root_test();
    view_update_fails_when_a_handler_fills_a_container_test();
    view_update_places_before_handlers_run_test();
    view_update_reorders_parents_with_children_test();
    view_update_drops_a_widget_that_a_handler_destroys_test();
    view_update_forgets_a_supplied_widget_that_a_handler_frees_test();
    view_rollback_survives_a_freed_foreign_sibling_test();
    view_destroy_skips_a_widget_that_a_hook_frees_test();
    view_failed_update_keeps_the_caller_observer_test();
    view_root_keyboard_test();
    hidden_child_takes_no_space_or_input_test();
    hidden_modal_restores_focus_test();
    placement_test();
    deadline_test();
    animation_requests_next_frame_test();
    key_release_reaches_only_opted_in_widgets_test();
    paste_types_into_input_test();
    button_sends_its_action_id_test();
    wui_tk_ui_shutdown();
    return 0;
}
