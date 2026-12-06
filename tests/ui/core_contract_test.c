#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <string.h>

#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

static void click(wui_tk_surface *surface, wui_tk_vec2i pos) {
    wui_tk_ui_event press = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS, .pos = pos, .button = 0u,
    }, 0u);
    wui_tk_ui_event release = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_RELEASE, .pos = pos, .button = 0u,
    }, 1u);
    wui_tk_surface_dispatch(surface, &press);
    wui_tk_surface_dispatch(surface, &release);
}

static void setup_surface(
    wui_tk_surface *surface,
    wui_tk_widget *root,
    wui_tk_vec2i size) {
    wui_tk_surface_init(surface, NULL, NULL);
    assert(wui_tk_surface_set_root(surface, root));
    wui_tk_surface_set_scale(surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_surface_resize(surface, size);
}

static bool count_action(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    (void)source;
    assert(action->kind == WUI_TK_ACTION_ACTIVATE);
    (*(int *)userdata)++;
    return false;
}

static void topmost_child_receives_pointer_test(void) {
    wui_tk_box root = {0};
    wui_tk_button lower = {0}, upper = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    int lower_clicks = 0, upper_clicks = 0;
    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_STACK);
    wui_tk_button_init(&lower);
    wui_tk_button_init(&upper);
    wui_tk_widget_set_fixed_size(&lower.widget, wui_tk_vec2i_make(80, 30));
    wui_tk_widget_set_fixed_size(&upper.widget, wui_tk_vec2i_make(80, 30));
    wui_tk_widget_set_action_handler(&lower.widget, count_action, &lower_clicks);
    wui_tk_widget_set_action_handler(&upper.widget, count_action, &upper_clicks);
    assert(wui_tk_widget_add_child(&root.widget, &lower.widget));
    assert(wui_tk_widget_add_child(&root.widget, &upper.widget));
    setup_surface(&surface, &root.widget, wui_tk_vec2i_make(80, 30));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    wui_tk_ui_event motion = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_MOTION, .pos = { .x = 4, .y = 4 },
    }, 0u);
    wui_tk_surface_dispatch(&surface, &motion);
    assert((wui_tk_widget_style_pseudo(&upper.widget) & WUI_TK_CSS_PSEUDO_HOVER) != 0u);
    motion.data.pointer.pos = wui_tk_vec2i_make(90, 40);
    wui_tk_surface_dispatch(&surface, &motion);
    assert(!(wui_tk_widget_style_pseudo(&upper.widget) & WUI_TK_CSS_PSEUDO_HOVER));

    click(&surface, wui_tk_vec2i_make(4, 4));
    assert(lower_clicks == 0);
    assert(upper_clicks == 1);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_scene_destroy(&scene);
}

static void handler_survives_attachment_and_reparent_test(void) {
    wui_tk_box first_root = {0}, second_root = {0};
    wui_tk_button button = {0};
    wui_tk_surface first = {0}, second = {0};
    wui_tk_scene scene = {0};
    int activations = 0;
    wui_tk_box_init(&first_root);
    wui_tk_box_init(&second_root);
    wui_tk_box_set_direction(&first_root, WUI_TK_BOX_STACK);
    wui_tk_box_set_direction(&second_root, WUI_TK_BOX_STACK);
    wui_tk_button_init(&button);
    wui_tk_widget_set_fixed_size(&button.widget, wui_tk_vec2i_make(80, 30));
    wui_tk_widget_set_action_handler(&button.widget, count_action, &activations);
    assert(wui_tk_widget_add_child(&first_root.widget, &button.widget));

    setup_surface(&first, &first_root.widget, wui_tk_vec2i_make(80, 30));
    setup_surface(&second, &second_root.widget, wui_tk_vec2i_make(80, 30));
    assert(wui_tk_surface_build_scene(&first, &scene) == WUI_TK_OK);
    click(&first, wui_tk_vec2i_make(4, 4));
    assert(activations == 1);

    assert(wui_tk_widget_remove_child(&first_root.widget, &button.widget));
    assert(wui_tk_widget_add_child(&second_root.widget, &button.widget));
    assert(wui_tk_surface_build_scene(&second, &scene) == WUI_TK_OK);
    click(&second, wui_tk_vec2i_make(4, 4));
    assert(activations == 2);

    wui_tk_surface_destroy(&first);
    wui_tk_surface_destroy(&second);
    wui_tk_widget_destroy(&first_root.widget);
    wui_tk_widget_destroy(&second_root.widget);
    wui_tk_scene_destroy(&scene);
}

typedef struct destroy_action_state {
    int calls;
} destroy_action_state;

static bool destroy_on_action(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    destroy_action_state *state = (destroy_action_state *)userdata;
    assert(action->kind == WUI_TK_ACTION_ACTIVATE);
    state->calls++;
    wui_tk_widget_destroy(source);
    return true;
}

static void action_bubbles_and_can_destroy_source_test(void) {
    wui_tk_box root = {0};
    wui_tk_button button = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    destroy_action_state state = {0};
    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_STACK);
    wui_tk_button_init(&button);
    wui_tk_widget_set_fixed_size(&button.widget, wui_tk_vec2i_make(80, 30));
    wui_tk_widget_set_action_handler(&root.widget, destroy_on_action, &state);
    assert(wui_tk_widget_add_child(&root.widget, &button.widget));
    setup_surface(&surface, &root.widget, wui_tk_vec2i_make(80, 30));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    click(&surface, wui_tk_vec2i_make(4, 4));
    assert(state.calls == 1);
    assert(wui_tk_widget_is_destroyed(&button.widget));
    assert(wui_tk_widget_child_count(&root.widget) == 0u);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_scene_destroy(&scene);
}

static void container_child_limit_test(void) {
    wui_tk_scrollview scroll = {0};
    wui_tk_label first = {0}, second = {0};
    wui_tk_scrollview_init(&scroll);
    wui_tk_label_init(&first);
    wui_tk_label_init(&second);
    assert(wui_tk_widget_add_child(&scroll.widget, &first.widget));
    assert(wui_tk_scrollview_child(&scroll) == &first.widget);
    assert(!wui_tk_widget_add_child(&scroll.widget, &second.widget));
    assert(wui_tk_widget_child_count(&scroll.widget) == 2u);
    wui_tk_widget_destroy(&scroll.widget);
    wui_tk_widget_destroy(&second.widget);
}

static void content_change_appears_on_next_frame_test(void) {
    wui_tk_box root = {0};
    wui_tk_label label = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_box_init(&root);
    wui_tk_label_init(&label);
    assert(wui_tk_widget_add_child(&root.widget, &label.widget));
    setup_surface(&surface, &root.widget, wui_tk_vec2i_make(80, 30));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(wui_tk_surface_take_frame_request(&surface));
    assert(!wui_tk_surface_frame_pending(&surface));

    wui_tk_label_set_text(&label, "next frame");
    assert(wui_tk_surface_frame_pending(&surface));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    bool found = false;
    for (uint32_t i = 0u; i < scene.op_count; i++) {
        const wui_tk_scene_op *op = &scene.ops[i];
        wui_tk_str t = wui_tk_scene_op_text(&scene, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && t.len == 10u &&
            memcmp(t.data, "next frame", 10u) == 0) {
            found = true;
        }
    }
    assert(found);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_scene_destroy(&scene);
}

static void unchanged_input_and_list_stay_idle_test(void) {
    static const wui_tk_list_item items[] = {
        { .label = "Open", .action = 1 },
        { .label = "Close", .action = 2 },
    };
    wui_tk_box root = {0};
    wui_tk_input input = {0};
    wui_tk_list list = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_COLUMN);
    wui_tk_input_init(&input);
    wui_tk_list_init(&list);
    assert(wui_tk_list_set_items(&list, items, 2) == WUI_TK_OK);
    assert(wui_tk_widget_add_child(&root.widget, &input.widget));
    assert(wui_tk_widget_add_child(&root.widget, wui_tk_list_widget(&list)));
    setup_surface(&surface, &root.widget, wui_tk_vec2i_make(160, 80));

    assert(wui_tk_surface_take_frame_request(&surface));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(!wui_tk_surface_frame_pending(&surface));

    for (int i = 0; i < 3; i++) {
        wui_tk_surface_prepare(&surface);
        assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
        assert(!wui_tk_surface_frame_pending(&surface));
    }

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_scene_destroy(&scene);
}

typedef struct responsive_container {
    wui_tk_widget widget;
    wui_tk_surface *surface;
    wui_tk_label compact;
    wui_tk_label wide;
} responsive_container;

static void responsive_prepare(wui_tk_widget *widget) {
    responsive_container *container = (responsive_container *)widget->userdata;
    bool use_compact = wui_tk_surface_viewport(container->surface).x < 100;
    wui_tk_widget *desired = use_compact
        ? &container->compact.widget : &container->wide.widget;
    wui_tk_widget *current = wui_tk_widget_child_at(widget, 0u);
    if (current == desired) {
        return;
    }
    if (current) {
        assert(wui_tk_widget_remove_child(widget, current));
    }
    assert(wui_tk_widget_add_child(widget, desired));
}

static const wui_tk_widget_ops RESPONSIVE_OPS = {
    .name = "responsive-test-container",
    .prepare = responsive_prepare,
};

static bool scene_has_text(const wui_tk_scene *scene, const char *text) {
    size_t len = strlen(text);
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        wui_tk_str t = wui_tk_scene_op_text(scene, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && t.len == len &&
            memcmp(t.data, text, len) == 0) {
            return true;
        }
    }
    return false;
}

static void resize_prepares_current_content_before_layout_test(void) {
    responsive_container container = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(120, 40));
    container.surface = &surface;
    wui_tk_widget_init(&container.widget, &RESPONSIVE_OPS, &container);
    wui_tk_label_init(&container.compact);
    wui_tk_label_init(&container.wide);
    wui_tk_label_set_text(&container.compact, "compact");
    wui_tk_label_set_text(&container.wide, "wide");
    assert(wui_tk_surface_set_root(&surface, &container.widget));
    assert(wui_tk_widget_child_count(&container.widget) == 1u);
    assert(wui_tk_widget_child_at(&container.widget, 0u) == &container.wide.widget);
    assert(container.wide.widget.bounds.width == 120);

    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_text(&scene, "wide"));
    assert(!scene_has_text(&scene, "compact"));

    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(60, 40));
    assert(wui_tk_widget_child_count(&container.widget) == 1u);
    assert(wui_tk_widget_child_at(&container.widget, 0u) == &container.compact.widget);
    assert(container.compact.widget.bounds.width == 60);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_text(&scene, "compact"));
    assert(!scene_has_text(&scene, "wide"));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&container.widget);
    wui_tk_widget_destroy(&container.compact.widget);
    wui_tk_widget_destroy(&container.wide.widget);
    wui_tk_scene_destroy(&scene);
}

static void tab_and_text_dispatch_test(void) {
    wui_tk_box root = {0};
    wui_tk_input input = {0};
    wui_tk_button first = {0}, second = {0};
    wui_tk_surface surface = {0};
    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_COLUMN);
    wui_tk_input_init(&input);
    wui_tk_button_init(&first);
    wui_tk_button_init(&second);
    assert(wui_tk_widget_add_child(&root.widget, &input.widget));
    assert(wui_tk_widget_add_child(&root.widget, &first.widget));
    assert(wui_tk_widget_add_child(&root.widget, &second.widget));
    setup_surface(&surface, &root.widget, wui_tk_vec2i_make(120, 60));

    wui_tk_ui_event tab = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_TAB,
    }, 0u);
    assert(wui_tk_surface_dispatch(&surface, &tab));
    assert(wui_tk_surface_focused(&surface) == &input.widget);
    const char commit[] = "\xc3\xa9";
    wui_tk_ui_event text = wui_tk_ui_event_text(commit, sizeof(commit) - 1u, 1u);
    assert(wui_tk_surface_dispatch(&surface, &text));
    assert(strcmp(wui_tk_input_text(&input), commit) == 0);
    assert(wui_tk_surface_dispatch(&surface, &tab));
    assert(wui_tk_surface_focused(&surface) == &first.widget);
    tab.data.key.mods = WUI_TK_UI_MOD_SHIFT;
    assert(wui_tk_surface_dispatch(&surface, &tab));
    assert(wui_tk_surface_focused(&surface) == &input.widget);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
}

static void modal_focus_traps_and_restores_test(void) {
    wui_tk_box root = {0}, modal = {0};
    wui_tk_input input = {0};
    wui_tk_button popup_button = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_COLUMN);
    wui_tk_input_init(&input);
    assert(wui_tk_widget_add_child(&root.widget, &input.widget));
    setup_surface(&surface, &root.widget, wui_tk_vec2i_make(120, 60));

    wui_tk_ui_event tab = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_TAB,
    }, 0u);
    assert(wui_tk_surface_dispatch(&surface, &tab));
    assert(wui_tk_surface_focused(&surface) == &input.widget);

    wui_tk_box_init(&modal);
    wui_tk_widget_set_modal(&modal.widget, true);
    wui_tk_button_init(&popup_button);
    assert(wui_tk_widget_add_child(&modal.widget, &popup_button.widget));
    assert(wui_tk_widget_add_child(&root.widget, &modal.widget));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    assert(wui_tk_surface_dispatch(&surface, &tab));
    assert(wui_tk_surface_focused(&surface) == &popup_button.widget);
    tab.data.key.mods = WUI_TK_UI_MOD_SHIFT;
    assert(wui_tk_surface_dispatch(&surface, &tab));
    assert(wui_tk_surface_focused(&surface) == &popup_button.widget);

    assert(wui_tk_widget_remove_child(&root.widget, &modal.widget));
    wui_tk_ui_event escape = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_ESCAPE,
    }, 1u);
    wui_tk_surface_dispatch(&surface, &escape);
    assert(wui_tk_surface_focused(&surface) == &input.widget);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_widget_destroy(&modal.widget);
    wui_tk_scene_destroy(&scene);
}

static void modal_cancels_pressed_capture_test(void) {
    wui_tk_box root = {0}, modal = {0};
    wui_tk_button covered = {0}, popup_button = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    int activations = 0;
    wui_tk_box_init(&root);
    wui_tk_box_set_direction(&root, WUI_TK_BOX_STACK);
    wui_tk_button_init(&covered);
    wui_tk_widget_set_fixed_size(&covered.widget, wui_tk_vec2i_make(80, 30));
    wui_tk_widget_set_action_handler(&covered.widget, count_action, &activations);
    assert(wui_tk_widget_add_child(&root.widget, &covered.widget));
    setup_surface(&surface, &root.widget, wui_tk_vec2i_make(80, 30));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    wui_tk_ui_event press = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS, .pos = { .x = 4, .y = 4 }, .button = 0u,
    }, 0u);
    assert(wui_tk_surface_dispatch(&surface, &press));
    assert(wui_tk_button_is_pressed(&covered));

    wui_tk_box_init(&modal);
    wui_tk_box_set_direction(&modal, WUI_TK_BOX_STACK);
    wui_tk_widget_set_modal(&modal.widget, true);
    wui_tk_button_init(&popup_button);
    wui_tk_widget_set_fixed_size(&popup_button.widget, wui_tk_vec2i_make(80, 30));
    assert(wui_tk_widget_add_child(&modal.widget, &popup_button.widget));
    assert(wui_tk_widget_add_child(&root.widget, &modal.widget));

    wui_tk_ui_event release = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_RELEASE, .pos = { .x = 4, .y = 4 }, .button = 0u,
    }, 1u);
    wui_tk_surface_dispatch(&surface, &release);
    assert(activations == 0);
    assert(!wui_tk_button_is_pressed(&covered));

    assert(wui_tk_widget_remove_child(&root.widget, &modal.widget));
    click(&surface, wui_tk_vec2i_make(4, 4));
    assert(activations == 1);
    assert(!wui_tk_button_is_pressed(&covered));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_widget_destroy(&modal.widget);
    wui_tk_scene_destroy(&scene);
}

typedef struct capture_probe {
    int events;
} capture_probe;

static bool capture_and_decline(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event) {
    capture_probe *probe = (capture_probe *)widget->userdata;
    if (event->kind == WUI_TK_EVENT_POINTER) {
        probe->events++;
        if (event->data.pointer.kind == WUI_TK_POINTER_PRESS) {
            wui_tk_widget_capture_pointer(widget);
        }
    }
    return false;
}

static const wui_tk_widget_ops CAPTURE_OPS = {
    .name = "capture-probe",
    .event = capture_and_decline,
};

typedef struct parent_probe {
    int events;
} parent_probe;

static bool bubble_probe(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    parent_probe *probe = (parent_probe *)widget->userdata;
    if (event->kind == WUI_TK_EVENT_POINTER) {
        probe->events++;
    }
    return false;
}

static const wui_tk_widget_ops PARENT_OPS = {
    .name = "bubble-probe",
    .event = bubble_probe,
};

static void capture_bubbles_without_sibling_fallback_test(void) {
    wui_tk_widget root = {0}, target = {0}, sibling = {0};
    capture_probe target_probe = {0}, sibling_probe = {0};
    parent_probe root_probe = {0};
    wui_tk_surface surface = {0};
    wui_tk_widget_init(&root, &PARENT_OPS, &root_probe);
    wui_tk_widget_init(&target, &CAPTURE_OPS, &target_probe);
    wui_tk_widget_init(&sibling, &CAPTURE_OPS, &sibling_probe);
    wui_tk_widget_set_pointer_transparent(&sibling, true);
    assert(wui_tk_widget_add_child(&root, &target));
    assert(wui_tk_widget_add_child(&root, &sibling));
    setup_surface(&surface, &root, wui_tk_vec2i_make(40, 20));

    wui_tk_ui_event press = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS, .pos = { .x = 4, .y = 4 },
    }, 0u);
    assert(!wui_tk_surface_dispatch(&surface, &press));
    assert(target_probe.events == 1);
    assert(root_probe.events == 1);
    assert(sibling_probe.events == 0);

    press.data.pointer.pos = wui_tk_vec2i_make(80, 80);
    assert(!wui_tk_surface_dispatch(&surface, &press));
    assert(target_probe.events == 2);
    assert(root_probe.events == 2);
    assert(sibling_probe.events == 0);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

typedef struct nested_build_probe {
    wui_tk_surface *surface;
    bool event_blocked;
    bool paint_blocked;
} nested_build_probe;

static bool nested_build_event(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event) {
    nested_build_probe *probe = (nested_build_probe *)widget->userdata;
    if (event->kind == WUI_TK_EVENT_KEY) {
        wui_tk_scene nested = {0};
        probe->event_blocked =
            (wui_tk_surface_build_scene(probe->surface, &nested) != WUI_TK_OK);
        wui_tk_scene_destroy(&nested);
    }
    return false;
}

static void nested_build_paint(
    const wui_tk_widget *widget,
    wui_tk_paint_context *paint) {
    (void)paint;
    nested_build_probe *probe = (nested_build_probe *)widget->userdata;
    wui_tk_scene nested = {0};
    probe->paint_blocked =
        (wui_tk_surface_build_scene(probe->surface, &nested) != WUI_TK_OK);
    wui_tk_scene_destroy(&nested);
}

static const wui_tk_widget_ops NESTED_BUILD_OPS = {
    .name = "nested-build-probe",
    .event = nested_build_event,
    .paint = nested_build_paint,
};

static void nested_scene_build_is_rejected_test(void) {
    nested_build_probe probe = {0};
    wui_tk_widget root = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    probe.surface = &surface;
    wui_tk_widget_init(&root, &NESTED_BUILD_OPS, &probe);
    assert(wui_tk_surface_set_root(&surface, &root));
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(40, 20));

    wui_tk_ui_event key = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_ESCAPE,
    }, 0u);
    wui_tk_surface_dispatch(&surface, &key);
    assert(probe.event_blocked);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(probe.paint_blocked);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
    wui_tk_scene_destroy(&scene);
}

int main(void) {
    topmost_child_receives_pointer_test();
    handler_survives_attachment_and_reparent_test();
    action_bubbles_and_can_destroy_source_test();
    container_child_limit_test();
    content_change_appears_on_next_frame_test();
    unchanged_input_and_list_stay_idle_test();
    resize_prepares_current_content_before_layout_test();
    tab_and_text_dispatch_test();
    modal_focus_traps_and_restores_test();
    modal_cancels_pressed_capture_test();
    capture_bubbles_without_sibling_fallback_test();
    nested_scene_build_is_rejected_test();
    wui_tk_ui_shutdown();
    return 0;
}
