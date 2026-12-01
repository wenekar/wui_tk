#include <assert.h>
#include <string.h>

#include "wui_tk/accessibility.h"
#include "wui_tk/css.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

/* Builds the scene of `root` through a surface, as the app does. */
static bool build_scene(wui_tk_widget *root, wui_tk_scene *scene) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    bool ok = wui_tk_surface_set_root(&surface, root);
    bool valid = ok && wui_tk_surface_build_scene(&surface, scene) == WUI_TK_OK;
    wui_tk_surface_destroy(&surface);
    return valid;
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
    wui_tk_surface_set_scale(surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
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

    bool found = false;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        const wui_tk_scene_op *op = &scene.ops[i];
        wui_tk_str t = wui_tk_scene_op_text(&scene, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && t.len == 2 && !memcmp(t.data, "Hi", 2)) {
            found = true;
        }
    }
    assert(found);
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

    wui_tk_button_set_disabled(&button, true);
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
    assert(wui_tk_button_set_text(&button, text));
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
    assert(wui_tk_button_set_text(&button, suffix));
    assert(strlen(wui_tk_button_text(&button)) == sizeof(text) - 2);
    assert(wui_tk_button_set_text(&button, NULL));
    assert(!wui_tk_button_text(&button)[0]);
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
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = 8.0f,
        .cell_h = 16.0f,
    });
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
    wui_tk_label label = {0};
    wui_tk_label_init(&label);

    char text[WUI_TK_LABEL_TEXT_CAP + 8];
    memset(text, 'a', WUI_TK_LABEL_TEXT_CAP - 2);
    memcpy(text + WUI_TK_LABEL_TEXT_CAP - 2, "\xE4\xB8\xAD", 3);
    text[WUI_TK_LABEL_TEXT_CAP + 1] = '\0';
    wui_tk_label_set_text(&label, text);
    assert(strcmp(wui_tk_label_text(&label), text) == 0);
    for (size_t i = 0; i < WUI_TK_LABEL_TEXT_CAP - 2; i++) {
        assert(wui_tk_label_text(&label)[i] == 'a');
    }

    memset(text, 'a', WUI_TK_LABEL_TEXT_CAP - 3);
    memcpy(text + WUI_TK_LABEL_TEXT_CAP - 3, "\xC3\xA9", 2);
    text[WUI_TK_LABEL_TEXT_CAP - 1] = '\0';
    wui_tk_label_set_text(&label, text);
    assert(strlen(wui_tk_label_text(&label)) == WUI_TK_LABEL_TEXT_CAP - 1);
    assert((unsigned char)wui_tk_label_text(&label)[WUI_TK_LABEL_TEXT_CAP - 3] == 0xC3);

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
    wui_tk_button_set_disabled(&button, true);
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

    wui_tk_button_set_disabled(&first, true);
    assert(!wui_tk_widget_is_focusable(&first.widget));
    assert(wui_tk_surface_focus_next(&context));
    assert(wui_tk_surface_focused(&context) == &second.widget);

    wui_tk_button_set_disabled(&first, false);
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
    bool found = false;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        const wui_tk_scene_op *op = &scene.ops[i];
        wui_tk_str t = wui_tk_scene_op_text(&scene, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && t.len == 2 && !memcmp(t.data, "OK", 2)) {
            found = true;
            assert(op->bounds_px.x == 20 && op->bounds_px.y == 2);
            assert(op->bounds_px.width == 16 && op->bounds_px.height == 16);
        }
    }
    assert(found);
    wui_tk_widget_destroy(&box.widget);
    wui_tk_surface_destroy(&surface);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static void zero_state_test(void) {
    wui_tk_box panel = {0};
    wui_tk_label label = {0};
    wui_tk_button button = {0};
    wui_tk_input input = {0};
    wui_tk_scrollview scroll = {0};

    assert(wui_tk_box_widget(&panel) != NULL);
    assert(panel.widget.ops != NULL);

    assert(wui_tk_label_text(&label)[0] == '\0');
    wui_tk_label_set_text(&label, "Zero-Init Label");
    assert(label.widget.ops != NULL);
    assert(!strcmp(wui_tk_label_text(&label), "Zero-Init Label"));

    assert(wui_tk_button_text(&button)[0] == '\0');
    assert(!wui_tk_button_is_disabled(&button));
    assert(!wui_tk_button_is_pressed(&button));
    wui_tk_button_set_text(&button, "Zero-Init Button");
    assert(button.widget.ops != NULL);
    assert(!strcmp(wui_tk_button_text(&button), "Zero-Init Button"));

    wui_tk_input_set_text(&input, "Zero-Init Input");
    assert(input.widget.ops != NULL);
    assert(!strcmp(wui_tk_input_text(&input), "Zero-Init Input"));

    wui_tk_scrollview_set_scroll_step(&scroll, 16);
    assert(scroll.widget.ops != NULL);

    wui_tk_scrollview_flash(&scroll);
    assert(scroll.widget.ops != NULL);

    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_surface_init(&surface, NULL, NULL);

    assert(wui_tk_widget_add_child(WUI_TK_WIDGET(&panel), WUI_TK_WIDGET(&label)));
    assert(wui_tk_widget_add_child(WUI_TK_WIDGET(&panel), WUI_TK_WIDGET(&button)));
    assert(wui_tk_widget_add_child(WUI_TK_WIDGET(&panel), wui_tk_input_widget(&input)));

    wui_tk_surface_set_root(&surface, WUI_TK_WIDGET(&panel));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 200));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    wui_tk_surface_destroy(&surface);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(WUI_TK_WIDGET(&panel));
    wui_tk_widget_destroy(wui_tk_scrollview_widget(&scroll));
}

int main(void) {
    panel_measure_and_label_test();
    label_paint_produces_text_op_test();
    label_empty_produces_no_text_op_test();
    label_natural_size_test();
    label_utf8_storage_test();
    button_activation_and_disabled_test();
    button_long_text_test();
    button_paint_and_focus_test();
    button_key_activation_test();
    context_requests_state_redraw_test();
    explicit_focus_targets_one_control_test();
    mismatched_release_preserves_press_test();
    disabling_clears_focus_test();
    disabled_button_leaves_tab_order_test();
    button_scale_resolves_padding_test();
    button_text_padded_inset_test();
    zero_state_test();
    wui_tk_ui_shutdown();
    return 0;
}
