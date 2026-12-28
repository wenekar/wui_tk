#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <limits.h>
#include <string.h>

#include "ui_test_helpers.h"
#include "wui_tk/accessibility.h"
#include "wui_tk/css.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"
#include "wui_tk/audit.h"

/* Builds the scene of `root` through a surface, as the app does. */
static bool build_scene(wui_tk_widget *root, wui_tk_scene *scene) {
    return ui_test_build_scene(root, scene);
}

static void panel_init(wui_tk_box *panel) {
    wui_tk_box_init(panel);
    wui_tk_widget_set_style_identity(&panel->widget, "panel", NULL, "panel");
}

static void button_in_surface(
    wui_tk_css_sheet *sheet,
    const char *css,
    wui_tk_surface *surface,
    wui_tk_box *box,
    wui_tk_button *button) {
    assert(wui_tk_css_parse(sheet, wui_tk_cstr(css)) == WUI_TK_OK);
    wui_tk_box_init(box);
    wui_tk_button_init(button);
    wui_tk_button_set_text(button, "OK");
    assert(wui_tk_widget_add_child(&box->widget, &button->widget));
    wui_tk_surface_init(surface, NULL, NULL);
    wui_tk_surface_set_sheet(surface, sheet);
    wui_tk_surface_set_root(surface, &box->widget);
}

static void size_200x60(wui_tk_surface *surface) {
    wui_tk_surface_set_scale(surface, UI_TEST_SCALE_1X);
    wui_tk_surface_resize(surface, wui_tk_vec2i_make(200, 60));
}

static bool activated(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    (void)action;
    int *count = userdata;
    (*count)++;
    return false;
}

static void panel_measure_and_label_test(void) {
    wui_tk_box panel = {0};
    wui_tk_label label = {0};
    panel_init(&panel);
    wui_tk_label_init(&label);
    wui_tk_label_set_text(&label, "Settings");
    wui_tk_widget_set_fixed_size(&label.widget, wui_tk_vec2i_make(64, 20));
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&panel), &label.widget));

    wui_tk_constraints constraints = {
        .min = { .x = 0, .y = 0 },
        .max = { .x = 200, .y = 100 },
    };
    assert(wui_tk_vec2i_eq(
        wui_tk_widget_measure(wui_tk_box_widget(&panel), constraints),
        wui_tk_vec2i_make(64, 20)));
    wui_tk_widget_place(wui_tk_box_widget(&panel), wui_tk_rect2i_make(8, 4, 100, 40));
    assert(label.widget.bounds.x == 8 && label.widget.bounds.y == 4);
    assert(strcmp(wui_tk_label_text(&label), "Settings") == 0);
    wui_tk_widget_destroy(wui_tk_box_widget(&panel));
}

static void label_paint_produces_text_op_test(void) {
    wui_tk_label label = {0};
    wui_tk_label_init(&label);
    wui_tk_label_set_text(&label, "Hi");
    wui_tk_widget_set_fixed_size(&label.widget, wui_tk_vec2i_make(32, 16));
    wui_tk_widget_place(&label.widget, wui_tk_rect2i_make(4, 2, 32, 16));

    wui_tk_scene scene = {0};
    assert(build_scene(&label.widget, &scene));
    assert(ui_test_scene_has_text(&scene, "Hi"));
    wui_tk_widget_destroy(&label.widget);
    wui_tk_scene_destroy(&scene);
}

static void label_empty_produces_no_text_op_test(void) {
    wui_tk_label label = {0};
    wui_tk_label_init(&label);
    wui_tk_widget_place(&label.widget, wui_tk_rect2i_make(0, 0, 0, 0));

    wui_tk_scene scene = {0};
    assert(build_scene(&label.widget, &scene));
    for (uint32_t i = 0; i < scene.op_count; i++) {
        assert(scene.ops[i].kind != WUI_TK_OP_GRID_TEXT);
    }
    wui_tk_widget_destroy(&label.widget);

    wui_tk_label raw = {0};
    wui_tk_scene raw_scene = {0};
    assert(build_scene(&raw.widget, &raw_scene));
    assert(raw_scene.op_count == 0);
    wui_tk_scene_destroy(&raw_scene);
    wui_tk_scene_destroy(&scene);
}

static void button_activation_and_disabled_test(void) {
    wui_tk_surface context = {0};
    wui_tk_box panel = {0};
    wui_tk_button button = {0};
    int count = 0;
    panel_init(&panel);
    wui_tk_button_init(&button);
    wui_tk_button_set_text(&button, "Apply");
    wui_tk_widget_set_fixed_size(&button.widget, wui_tk_vec2i_make(70, 24));
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&panel), &button.widget));
    wui_tk_surface_set_root(&context, wui_tk_box_widget(&panel));
    wui_tk_widget_set_action_handler(&button.widget, activated, &count);
    wui_tk_widget_place(&button.widget, wui_tk_rect2i_make(10, 5, 70, 24));

    wui_tk_ui_event press = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = { .x = 20, .y = 10 },
            .button = 0,
        },
        1);
    wui_tk_ui_event release = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_RELEASE,
            .pos = { .x = 20, .y = 10 },
            .button = 0,
        },
        2);
    assert(wui_tk_widget_event(&button.widget, &press));
    assert(wui_tk_button_is_pressed(&button));
    assert(wui_tk_widget_event(&button.widget, &release));
    assert(count == 1 && !wui_tk_button_is_pressed(&button));

    wui_tk_widget_set_disabled(wui_tk_button_widget(&button), true);
    assert(!wui_tk_widget_event(&button.widget, &press));
    assert(!wui_tk_button_is_pressed(&button));
    assert(count == 1);
    wui_tk_widget_destroy(wui_tk_box_widget(&panel));
    wui_tk_surface_destroy(&context);
}

static void button_long_text_test(void) {
    wui_tk_button button = {0};
    char text[512];
    memset(text, 'x', sizeof(text) - 5);
    memcpy(text + sizeof(text) - 5, "\xF0\x9F\x98\x80", 5);
    assert(wui_tk_button_set_text(&button, text) == WUI_TK_OK);
    text[0] = 'y';
    assert(strlen(wui_tk_button_text(&button)) == sizeof(text) - 1);
    assert(wui_tk_button_text(&button)[0] == 'x');
    wui_tk_vec2i size = wui_tk_widget_measure(
        &button.widget,
        (wui_tk_constraints){ .max = { .x = 10000, .y = 100 } });
    assert(size.x > 2000);

    wui_tk_accessibility_tree tree = {0};
    assert(wui_tk_accessibility_tree_build(&button.widget, &tree));
    const wui_tk_accessibility_node *node =
        wui_tk_accessibility_tree_find(&tree, wui_tk_widget_accessibility_id(&button.widget));
    assert(node && !strcmp(node->name, wui_tk_button_text(&button)));
    wui_tk_accessibility_tree_destroy(&tree);

    const char *suffix = wui_tk_button_text(&button) + 1;
    assert(wui_tk_button_set_text(&button, suffix) == WUI_TK_OK);
    assert(strlen(wui_tk_button_text(&button)) == sizeof(text) - 2);
    assert(wui_tk_button_set_text(&button, NULL) == WUI_TK_OK);
    assert(!wui_tk_button_text(&button)[0]);
    wui_tk_widget_destroy(&button.widget);
}

static void button_icon_test(void) {
    /* Existing IDs keep their numeric values after the public enum move. */
    assert(WUI_TK_SVG_NONE == 0 && WUI_TK_SVG_CHECK == 1 &&
           WUI_TK_SVG_CHEVRON_DOWN == 2 && WUI_TK_SVG_CHEVRON_RIGHT == 3 &&
           WUI_TK_SVG_CLOSE == 4 && WUI_TK_SVG_PLUS == 5);

    /* Every icon paints paths instead of the text while the label and tooltip remain. */
    for (int id = (int)WUI_TK_SVG_CHECK; id < (int)WUI_TK_SVG_COUNT; id++) {
        wui_tk_button button = {0};
        wui_tk_button_init(&button);
        assert(wui_tk_button_set_text(&button, "Tool") == WUI_TK_OK);
        wui_tk_button_set_icon(&button, (wui_tk_svg_icon_id)id);
        wui_tk_widget_set_fixed_size(&button.widget, wui_tk_vec2i_make(24, 24));
        wui_tk_widget_place(&button.widget, wui_tk_rect2i_make(4, 4, 24, 24));
        wui_tk_scene scene = {0};
        assert(build_scene(&button.widget, &scene));
        bool path = false, text = false;
        for (uint32_t i = 0; i < scene.op_count; i++) {
            path = path || scene.ops[i].kind == WUI_TK_OP_PATH;
            text = text || scene.ops[i].kind == WUI_TK_OP_GRID_TEXT;
        }
        assert(path && !text);
        assert(strcmp(wui_tk_button_text(&button), "Tool") == 0);
        assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Tool") == 0);
        wui_tk_scene_destroy(&scene);
        wui_tk_widget_destroy(&button.widget);
    }

    /* The icon is centered in the button, shrinks the natural width, and keeps its name. */
    wui_tk_button button = {0};
    wui_tk_button_init(&button);
    assert(wui_tk_button_set_text(&button, "A long button label") == WUI_TK_OK);
    wui_tk_constraints limits = { .max = { .x = 400, .y = 100 } };
    wui_tk_vec2i text_size = wui_tk_widget_measure(&button.widget, limits);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_SETTINGS);
    wui_tk_vec2i icon_size = wui_tk_widget_measure(&button.widget, limits);
    assert(icon_size.x < text_size.x && icon_size.y == text_size.y);
    assert(strcmp(wui_tk_button_text(&button), "A long button label") == 0);

    wui_tk_accessibility_tree tree = {0};
    assert(wui_tk_accessibility_tree_build(&button.widget, &tree));
    const wui_tk_accessibility_node *node =
        wui_tk_accessibility_tree_find(&tree, wui_tk_widget_accessibility_id(&button.widget));
    assert(node && !strcmp(node->name, "A long button label"));
    wui_tk_accessibility_tree_destroy(&tree);

    wui_tk_widget_set_fixed_size(&button.widget, wui_tk_vec2i_make(40, 20));
    wui_tk_widget_place(&button.widget, wui_tk_rect2i_make(5, 5, 40, 20));
    wui_tk_scene scene = {0};
    assert(build_scene(&button.widget, &scene));
    int32_t min_x = INT32_MAX, min_y = INT32_MAX;
    int32_t max_x = INT32_MIN, max_y = INT32_MIN;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        const wui_tk_scene_op *op = &scene.ops[i];
        if (op->kind != WUI_TK_OP_PATH) {
            continue;
        }
        min_x = op->bounds_px.x < min_x ? op->bounds_px.x : min_x;
        min_y = op->bounds_px.y < min_y ? op->bounds_px.y : min_y;
        max_x = op->bounds_px.x + op->bounds_px.width > max_x
            ? op->bounds_px.x + op->bounds_px.width : max_x;
        max_y = op->bounds_px.y + op->bounds_px.height > max_y
            ? op->bounds_px.y + op->bounds_px.height : max_y;
    }
    assert(max_x > min_x && max_y > min_y);
    int32_t path_center2 = min_x + max_x;
    int32_t box_center2 = button.widget.bounds.x * 2 + button.widget.bounds.width;
    assert(path_center2 - box_center2 >= -2 && path_center2 - box_center2 <= 2);
    int32_t path_center_y2 = min_y + max_y;
    int32_t box_center_y2 = button.widget.bounds.y * 2 + button.widget.bounds.height;
    assert(path_center_y2 - box_center_y2 >= -2 && path_center_y2 - box_center_y2 <= 2);
    wui_tk_scene_destroy(&scene);

    /* Restoring text clears only the automatic tooltip and paints the text again. */
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "A long button label") == 0);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_NONE);
    assert(wui_tk_widget_tooltip(&button.widget) == NULL);
    assert(build_scene(&button.widget, &scene));
    bool text = false;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        text = text || scene.ops[i].kind == WUI_TK_OP_GRID_TEXT;
    }
    assert(text);
    wui_tk_scene_destroy(&scene);

    /* A caller tooltip survives icon changes, and an out-of-range icon restores text. */
    assert(wui_tk_widget_set_tooltip(&button.widget, "Custom") == WUI_TK_OK);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_PLAY);
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Custom") == 0);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_COUNT);
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Custom") == 0);
    assert(build_scene(&button.widget, &scene));
    text = false;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        text = text || scene.ops[i].kind == WUI_TK_OP_GRID_TEXT;
    }
    assert(text);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(&button.widget);

    /* The automatic tooltip follows text updates until the caller replaces it. */
    wui_tk_button_init(&button);
    assert(wui_tk_button_set_text(&button, "Play") == WUI_TK_OK);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_PLAY);
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Play") == 0);
    assert(wui_tk_button_set_text(&button, "Run") == WUI_TK_OK);
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Run") == 0);
    assert(wui_tk_widget_set_tooltip(&button.widget, "Custom") == WUI_TK_OK);
    assert(wui_tk_button_set_text(&button, "Pause") == WUI_TK_OK);
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Custom") == 0);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_NONE);
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Custom") == 0);
    wui_tk_widget_destroy(&button.widget);

    /* An explicit tooltip set before the icon survives later icon changes. */
    wui_tk_button_init(&button);
    assert(wui_tk_button_set_text(&button, "Stop") == WUI_TK_OK);
    assert(wui_tk_widget_set_tooltip(&button.widget, "Before") == WUI_TK_OK);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_STOP);
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Before") == 0);
    assert(wui_tk_button_set_text(&button, "Halt") == WUI_TK_OK);
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Before") == 0);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_NONE);
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Before") == 0);

    /* An explicit accessible name overrides the text and survives icon changes. */
    assert(wui_tk_widget_set_accessible_name(&button.widget, "Stop control"));
    wui_tk_button_set_icon(&button, WUI_TK_SVG_STOP);
    wui_tk_accessibility_tree name_tree = {0};
    assert(wui_tk_accessibility_tree_build(&button.widget, &name_tree));
    const wui_tk_accessibility_node *name_node =
        wui_tk_accessibility_tree_find(&name_tree, wui_tk_widget_accessibility_id(&button.widget));
    assert(name_node && !strcmp(name_node->name, "Stop control"));
    wui_tk_accessibility_tree_destroy(&name_tree);
    wui_tk_widget_destroy(&button.widget);

    /* Empty text clears the automatic tooltip, and new text restores it. */
    wui_tk_button_init(&button);
    assert(wui_tk_button_set_text(&button, "Play") == WUI_TK_OK);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_PLAY);
    assert(wui_tk_button_set_text(&button, NULL) == WUI_TK_OK);
    assert(wui_tk_widget_tooltip(&button.widget) == NULL);
    assert(wui_tk_button_set_text(&button, "Resume") == WUI_TK_OK);
    assert(strcmp(wui_tk_widget_tooltip(&button.widget), "Resume") == 0);
    wui_tk_widget_destroy(&button.widget);

    /* A trailing icon keeps its text, accessible name, and no automatic tooltip. */
    wui_tk_button_init(&button);
    button.state.trailing_icon = (uint8_t)WUI_TK_SVG_CHEVRON_DOWN;
    assert(wui_tk_button_set_text(&button, "Choices") == WUI_TK_OK);
    assert(wui_tk_widget_tooltip(&button.widget) == NULL);
    wui_tk_widget_set_fixed_size(&button.widget, wui_tk_vec2i_make(80, 24));
    wui_tk_widget_place(&button.widget, wui_tk_rect2i_make(0, 0, 80, 24));
    assert(build_scene(&button.widget, &scene));
    bool trail_path = false, trail_text = false;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        trail_path = trail_path || scene.ops[i].kind == WUI_TK_OP_PATH;
        trail_text = trail_text || scene.ops[i].kind == WUI_TK_OP_GRID_TEXT;
    }
    assert(trail_path && trail_text);
    wui_tk_scene_destroy(&scene);
    name_tree = (wui_tk_accessibility_tree){0};
    assert(wui_tk_accessibility_tree_build(&button.widget, &name_tree));
    name_node = wui_tk_accessibility_tree_find(
        &name_tree, wui_tk_widget_accessibility_id(&button.widget));
    assert(name_node && !strcmp(name_node->name, "Choices"));
    wui_tk_accessibility_tree_destroy(&name_tree);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_PLAY);
    assert(button.state.trailing_icon == WUI_TK_SVG_CHEVRON_DOWN);
    wui_tk_button_set_icon(&button, WUI_TK_SVG_NONE);
    assert(build_scene(&button.widget, &scene));
    trail_path = false, trail_text = false;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        trail_path = trail_path || scene.ops[i].kind == WUI_TK_OP_PATH;
        trail_text = trail_text || scene.ops[i].kind == WUI_TK_OP_GRID_TEXT;
    }
    assert(trail_path && trail_text);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(&button.widget);
}

static void context_requests_state_redraw_test(void) {
    wui_tk_surface context = {0};
    wui_tk_button button = {0};
    wui_tk_button_init(&button);
    wui_tk_widget_place(&button.widget, wui_tk_rect2i_make(0, 0, 80, 24));
    wui_tk_surface_set_root(&context, &button.widget);
    wui_tk_surface_resize(&context, wui_tk_vec2i_make(80, 24));
    assert(wui_tk_surface_take_frame_request(&context));

    wui_tk_ui_event motion = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_MOTION,
            .pos = { .x = 10, .y = 10 },
        },
        1);
    assert(!wui_tk_surface_dispatch(&context, &motion));
    assert(wui_tk_widget_style_pseudo(&button.widget) & WUI_TK_CSS_PSEUDO_HOVER);
    assert(wui_tk_surface_frame_pending(&context));
    wui_tk_surface_destroy(&context);
}

static void explicit_focus_targets_one_control_test(void) {
    wui_tk_surface context = {0};
    wui_tk_box panel = {0};
    wui_tk_button first = {0};
    wui_tk_button second = {0};
    panel_init(&panel);
    wui_tk_button_init(&first);
    wui_tk_button_init(&second);
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&panel), &first.widget));
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&panel), &second.widget));
    wui_tk_surface_set_root(&context, wui_tk_box_widget(&panel));
    wui_tk_surface_take_frame_request(&context);

    wui_tk_surface_focus(&context, &first.widget);
    assert(wui_tk_widget_has_focus(&first.widget));
    assert(!wui_tk_widget_has_focus(&second.widget));
    assert(wui_tk_surface_frame_pending(&context));
    wui_tk_widget_destroy(wui_tk_box_widget(&panel));
    wui_tk_surface_destroy(&context);
}

static void mismatched_release_preserves_press_test(void) {
    wui_tk_surface context = {0};
    wui_tk_box panel = {0};
    wui_tk_button button = {0};
    int count = 0;
    panel_init(&panel);
    wui_tk_button_init(&button);
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&panel), &button.widget));
    wui_tk_surface_set_root(&context, wui_tk_box_widget(&panel));
    wui_tk_widget_set_action_handler(&button.widget, activated, &count);
    wui_tk_widget_place(&button.widget, wui_tk_rect2i_make(0, 0, 80, 24));
    wui_tk_ui_event press = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .button = 0,
            .pos = { .x = 5, .y = 5 },
        },
        1);
    wui_tk_ui_event wrong_release = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_RELEASE,
            .button = 1,
            .pos = { .x = 5, .y = 5 },
        },
        2);
    wui_tk_ui_event release = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_RELEASE,
            .button = 0,
            .pos = { .x = 5, .y = 5 },
        },
        3);
    assert(wui_tk_widget_event(&button.widget, &press));
    assert(!wui_tk_widget_event(&button.widget, &wrong_release));
    assert(wui_tk_button_is_pressed(&button));
    assert(wui_tk_widget_event(&button.widget, &release));
    assert(count == 1 && !wui_tk_button_is_pressed(&button));
    wui_tk_widget_destroy(wui_tk_box_widget(&panel));
    wui_tk_surface_destroy(&context);
}

static void label_natural_size_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_box box = {0};
    wui_tk_label label = {0};
    wui_tk_box_init(&box);
    wui_tk_label_init(&label);
    wui_tk_label_set_text(&label, "abcd");
    assert(wui_tk_widget_add_child(&box.widget, &label.widget));
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_root(&surface, &box.widget);
    wui_tk_surface_set_scale(&surface, UI_TEST_SCALE_1X);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(400, 200));
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(label.widget.bounds.width == 32);
    assert(label.widget.bounds.height == 16);

    wui_tk_label_set_text(&label, "\xC3\xA9\xE4\xB8\xAD");
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(label.widget.bounds.width == 24);
    assert(label.widget.bounds.height == 16);

    wui_tk_widget_destroy(&box.widget);
    wui_tk_surface_destroy(&surface);
    wui_tk_scene_destroy(&scene);
}

static void label_utf8_storage_test(void) {
    enum { test_boundary = 256 };
    wui_tk_label label = {0};
    wui_tk_label_init(&label);

    char text[test_boundary + 8];
    memset(text, 'a', test_boundary - 2);
    memcpy(text + test_boundary - 2, "\xE4\xB8\xAD", 3);
    text[test_boundary + 1] = '\0';
    wui_tk_label_set_text(&label, text);
    assert(strcmp(wui_tk_label_text(&label), text) == 0);
    for (size_t i = 0; i < test_boundary - 2; i++) {
        assert(wui_tk_label_text(&label)[i] == 'a');
    }

    memset(text, 'a', test_boundary - 3);
    memcpy(text + test_boundary - 3, "\xC3\xA9", 2);
    text[test_boundary - 1] = '\0';
    wui_tk_label_set_text(&label, text);
    assert(strlen(wui_tk_label_text(&label)) == test_boundary - 1);
    assert((unsigned char)wui_tk_label_text(&label)[test_boundary - 3] == 0xC3);

    wui_tk_widget_destroy(&label.widget);
}

static int count_color_rects(const wui_tk_scene *scene, uint32_t color) {
    int n = 0;
    for (uint32_t i = 0; i < scene->op_count; i++) {
        if (scene->ops[i].kind == WUI_TK_OP_RECT &&
            wui_tk_color_to_argb32(scene->ops[i].color0) == color) {
            n++;
        }
    }
    return n;
}

static void button_paint_and_focus_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box box = {0};
    wui_tk_button button = {0};
    button_in_surface(
        &sheet,
        ".button { background: #112233; color: #aabbcc; "
        "padding: 2px 4px; border-width: 0; border-radius: 0; } "
        ".button:focus { color: #aabbcc; }",
        &surface,
        &box,
        &button);
    size_200x60(&surface);

    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(button.widget.bounds.width == 24);
    assert(button.widget.bounds.height == 20);

    bool bg = false, text = false;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        const wui_tk_scene_op *op = &scene.ops[i];
        wui_tk_str t = wui_tk_scene_op_text(&scene, op);
        if (op->kind == WUI_TK_OP_RECT && wui_tk_color_to_argb32(op->color0) == 0xFF112233 &&
            op->bounds_px.x == button.widget.bounds.x &&
            op->bounds_px.y == button.widget.bounds.y &&
            op->bounds_px.width == button.widget.bounds.width &&
            op->bounds_px.height == button.widget.bounds.height) {
            bg = true;
        }
        if (op->kind == WUI_TK_OP_GRID_TEXT && wui_tk_color_to_argb32(op->color0) == 0xFFAABBCC &&
            t.len == 2 && !memcmp(t.data, "OK", 2)) {
            text = true;
        }
    }
    assert(bg && text);
    assert(count_color_rects(&scene, 0xFFAABBCC) == 0);

    assert(wui_tk_surface_focus_next(&surface));
    assert(wui_tk_surface_focused(&surface) == &button.widget);
    assert(wui_tk_widget_has_focus(&button.widget));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(count_color_rects(&scene, 0xFFAABBCC) == 4);

    wui_tk_widget_destroy(&box.widget);
    wui_tk_surface_destroy(&surface);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static void button_key_activation_test(void) {
    wui_tk_surface context = {0};
    wui_tk_box panel = {0};
    wui_tk_button button = {0};
    int count = 0;
    panel_init(&panel);
    wui_tk_button_init(&button);
    assert(wui_tk_widget_is_focusable(&button.widget));
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&panel), &button.widget));
    wui_tk_surface_set_root(&context, wui_tk_box_widget(&panel));
    wui_tk_widget_set_action_handler(&button.widget, activated, &count);
    assert(wui_tk_surface_focus_next(&context));
    assert(wui_tk_surface_focused(&context) == &button.widget);

    wui_tk_ui_event enter = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 1);
    assert(wui_tk_surface_dispatch(&context, &enter));
    assert(count == 1);
    wui_tk_ui_event space =
        wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_CHAR, .text = ' ' }, 2);
    assert(wui_tk_surface_dispatch(&context, &space));
    assert(count == 2);
    wui_tk_ui_event other =
        wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_CHAR, .text = 'x' }, 3);
    assert(!wui_tk_surface_dispatch(&context, &other));
    assert(count == 2);
    wui_tk_widget_destroy(wui_tk_box_widget(&panel));
    wui_tk_surface_destroy(&context);
}

static void disabling_clears_focus_test(void) {
    wui_tk_button button = {0};
    wui_tk_surface surface = {0};
    wui_tk_button_init(&button);
    wui_tk_surface_set_root(&surface, &button.widget);
    wui_tk_surface_focus(&surface, &button.widget);
    assert(wui_tk_widget_has_focus(&button.widget));
    wui_tk_widget_set_disabled(wui_tk_button_widget(&button), true);
    assert(!wui_tk_widget_has_focus(&button.widget));
    assert(!wui_tk_button_is_pressed(&button));
    assert(!(wui_tk_widget_style_pseudo(&button.widget) & WUI_TK_CSS_PSEUDO_HOVER));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&button.widget);
}

static void disabled_button_leaves_tab_order_test(void) {
    wui_tk_surface context = {0};
    wui_tk_box panel = {0};
    wui_tk_button first = {0};
    wui_tk_button second = {0};
    panel_init(&panel);
    wui_tk_button_init(&first);
    wui_tk_button_init(&second);
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&panel), &first.widget));
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&panel), &second.widget));
    wui_tk_surface_set_root(&context, wui_tk_box_widget(&panel));

    wui_tk_widget_set_disabled(wui_tk_button_widget(&first), true);
    assert(!wui_tk_widget_is_focusable(&first.widget));
    assert(wui_tk_surface_focus_next(&context));
    assert(wui_tk_surface_focused(&context) == &second.widget);

    wui_tk_widget_set_disabled(wui_tk_button_widget(&first), false);
    assert(wui_tk_widget_is_focusable(&first.widget));
    assert(wui_tk_surface_focus_next(&context));
    assert(wui_tk_surface_focused(&context) == &first.widget);
    wui_tk_widget_destroy(wui_tk_box_widget(&panel));
    wui_tk_surface_destroy(&context);
}

static void button_scale_resolves_padding_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box box = {0};
    wui_tk_button button = {0};
    button_in_surface(&sheet, ".button { padding: 10px; border-width: 0; }", &surface, &box, &button);
    size_200x60(&surface);
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(button.widget.bounds.width == 36);
    assert(button.widget.bounds.height == 36);

    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 2.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(button.widget.bounds.width == 56);
    assert(button.widget.bounds.height == 56);

    wui_tk_widget_destroy(&box.widget);
    wui_tk_surface_destroy(&surface);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static void button_text_padded_inset_test(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_surface surface = {0};
    wui_tk_box box = {0};
    wui_tk_button button = {0};
    button_in_surface(
        &sheet, ".button { padding: 2px 0px 2px 20px; border-width: 0; }", &surface, &box, &button);
    size_200x60(&surface);
    assert(button.widget.bounds.width == 36 && button.widget.bounds.height == 20);

    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    const wui_tk_scene_op *op = ui_test_find_grid_text(&scene, "OK");
    assert(op);
    assert(op->bounds_px.x == 20 && op->bounds_px.y == 2);
    assert(op->bounds_px.width == 16 && op->bounds_px.height == 16);
    wui_tk_widget_destroy(&box.widget);
    wui_tk_surface_destroy(&surface);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static void clicked(wui_tk_button *button, void *userdata) {
    assert(button);
    ++*(int *)userdata;
}

static void toggled(wui_tk_toggle *toggle, bool checked, void *userdata) {
    assert(checked && wui_tk_toggle_is_checked(toggle));
    ++*(int *)userdata;
}

static void input_callback(wui_tk_input *input, void *userdata) {
    assert(input);
    ++*(int *)userdata;
}

static bool consume_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    activated(source, action, userdata);
    return true;
}

static bool destroy_source(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    assert(action->kind == WUI_TK_ACTION_ACTIVATE);
    ++*(int *)userdata;
    wui_tk_widget_destroy(source);
    return false;
}

static void typed_action_fallback_test(void) {
    wui_tk_widget *root = wui_tk_column_new(NULL);
    wui_tk_button *button = wui_tk_button_new(root, "Accept");
    wui_tk_widget *b = wui_tk_button_widget(button);
    wui_tk_toggle *toggle = wui_tk_checkbox_new(b, "Enable", false);
    wui_tk_widget *t = wui_tk_toggle_widget(toggle);
    assert(root && b && t);
    int ancestors = 0, generic = 0, clicks = 0, toggles = 0;
    wui_tk_widget_set_action_handler(root, activated, &ancestors);
    wui_tk_widget_set_action_handler(b, activated, &generic);
    wui_tk_button_on_click(button, clicked, &clicks);
    wui_tk_ui_event enter = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 0);
    assert(wui_tk_widget_event(b, &enter));
    assert(generic == 1 && clicks == 1 && ancestors == 0);
    assert(!wui_tk_widget_notify(b, (wui_tk_action){ .kind = WUI_TK_ACTION_ACTIVATE }));
    assert(generic == 2 && clicks == 1 && ancestors == 1);

    wui_tk_checkbox_on_toggle(toggle, toggled, &toggles);
    wui_tk_widget_set_action_handler(t, activated, &generic);
    assert(wui_tk_widget_event(t, &enter));
    assert(generic == 3 && toggles == 1 && ancestors == 1);
    wui_tk_checkbox_on_toggle(toggle, NULL, NULL);
    assert(wui_tk_widget_event(t, &enter));
    assert(generic == 5 && toggles == 1 && clicks == 1 && ancestors == 2);

    wui_tk_widget_set_action_handler(b, consume_action, &generic);
    assert(wui_tk_widget_event(b, &enter));
    assert(generic == 6 && clicks == 1 && ancestors == 2);
    wui_tk_widget_set_action_handler(b, NULL, NULL);
    assert(wui_tk_widget_event(b, &enter));
    assert(generic == 6 && clicks == 2 && ancestors == 2);
    wui_tk_widget_destroy(root);
}

static void input_action_fallback_test(void) {
    wui_tk_widget *root = wui_tk_column_new(NULL);
    wui_tk_input *input = wui_tk_input_new(root, "");
    wui_tk_widget *widget = wui_tk_input_widget(input);
    assert(root && widget);
    int ancestors = 0, generic = 0, changes = 0, submits = 0;
    wui_tk_widget_set_action_handler(root, activated, &ancestors);
    wui_tk_input_on_change(input, input_callback, &changes);
    wui_tk_widget_set_action_handler(widget, activated, &generic);
    wui_tk_input_on_submit(input, input_callback, &submits);
    assert(wui_tk_input_insert_text(input, "a"));
    assert(generic == 1 && changes == 1 && submits == 0 && ancestors == 0);
    wui_tk_ui_event enter = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 0);
    assert(wui_tk_widget_event(widget, &enter));
    assert(generic == 2 && changes == 1 && submits == 1 && ancestors == 0);
    wui_tk_input_on_change(input, NULL, NULL);
    assert(wui_tk_input_insert_text(input, "b"));
    assert(generic == 3 && changes == 1 && ancestors == 1);
    assert(wui_tk_widget_event(widget, &enter));
    assert(generic == 4 && submits == 2 && ancestors == 1);
    wui_tk_input_on_change(input, input_callback, &changes);
    assert(wui_tk_input_insert_text(input, "c"));
    wui_tk_widget_set_action_handler(widget, destroy_source, &generic);
    assert(!wui_tk_widget_event(widget, &enter));
    assert(generic == 6 && changes == 2 && submits == 2 && ancestors == 1);
    assert(wui_tk_widget_child_count(root) == 0);
    wui_tk_widget_destroy(root);
}

static void public_construction_test(void) {
    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(root);
    wui_tk_label *label = wui_tk_label_new(root, "Label");
    wui_tk_button *button = wui_tk_button_new(root, "Button");
    wui_tk_input *input = wui_tk_input_new(root, "Input");
    wui_tk_scrollview *scroll = wui_tk_scrollview_new(root);
    assert(label && button && input && scroll);
    assert(wui_tk_widget_child_count(root) == 4u);
    assert(wui_tk_widget_child_at(root, 3u) == wui_tk_scrollview_widget(scroll));
    assert(wui_tk_input_widget(NULL) == NULL);

    char classes[] = "test-button";
    assert(wui_tk_widget_set_class(wui_tk_button_widget(button), classes) == WUI_TK_OK);
    memset(classes, 'x', sizeof(classes) - 1u);
    assert(wui_tk_debug_find(root, ".button") == wui_tk_button_widget(button));
    assert(wui_tk_debug_find(root, ".test-button") == wui_tk_button_widget(button));
    assert(wui_tk_widget_set_class(wui_tk_button_widget(button), NULL) == WUI_TK_OK);
    assert(wui_tk_debug_find(root, ".button") == wui_tk_button_widget(button));
    assert(!wui_tk_debug_find(root, ".test-button"));

    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 200));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_surface_destroy(&surface);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(root);
}

int main(void) {
    panel_measure_and_label_test();
    label_paint_produces_text_op_test();
    label_empty_produces_no_text_op_test();
    label_natural_size_test();
    label_utf8_storage_test();
    button_activation_and_disabled_test();
    button_long_text_test();
    button_icon_test();
    button_paint_and_focus_test();
    button_key_activation_test();
    context_requests_state_redraw_test();
    explicit_focus_targets_one_control_test();
    mismatched_release_preserves_press_test();
    disabling_clears_focus_test();
    disabled_button_leaves_tab_order_test();
    button_scale_resolves_padding_test();
    button_text_padded_inset_test();
    typed_action_fallback_test();
    input_action_fallback_test();
    public_construction_test();
    wui_tk_ui_shutdown();
    return 0;
}
