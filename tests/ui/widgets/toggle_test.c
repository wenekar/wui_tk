#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/accessibility.h"
#include "wui_tk/audit.h"
#include "wui_tk/css.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

struct fixture {
    wui_tk_surface surface;
    wui_tk_widget root;
    wui_tk_toggle toggle;
    int activations;
    int last_index;
};

static bool on_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct fixture *f = userdata;
    if (action->kind != WUI_TK_ACTION_ACTIVATE) {
        return false;
    }
    f->activations++;
    f->last_index = action->index;
    return true;
}

static void show(struct fixture *f, wui_tk_toggle_kind kind) {
    *f = (struct fixture){0};
    wui_tk_widget_init(&f->root, NULL, NULL);
    wui_tk_toggle_init(&f->toggle, kind);
    wui_tk_toggle_set_label(&f->toggle, "Wrap lines");
    wui_tk_toggle_set_action_id(&f->toggle, 7);
    assert(wui_tk_widget_add_child(&f->root, wui_tk_toggle_widget(&f->toggle)));
    wui_tk_widget_set_action_handler(&f->root, on_action, f);
    wui_tk_surface_set_root(&f->surface, &f->root);
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(320, 120));
}

static void teardown(struct fixture *f) {
    wui_tk_surface_set_root(&f->surface, NULL);
    wui_tk_widget_destroy(&f->root);
    wui_tk_surface_destroy(&f->surface);
}

static void key(struct fixture *f, wui_tk_ui_key code, wui_tk_ui_key_action action) {
    wui_tk_ui_event event = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = code, .action = action }, 0);
    (void)wui_tk_surface_dispatch(&f->surface, &event);
}

static void press_space(struct fixture *f) {
    key(f, WUI_TK_UI_KEY_CHAR, WUI_TK_UI_KEY_PRESS);
    wui_tk_ui_event event = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_CHAR, .text = ' ', .action = WUI_TK_UI_KEY_PRESS },
        1);
    (void)wui_tk_surface_dispatch(&f->surface, &event);
}

static void lint(struct fixture *f) {
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&f->surface, &scene) == WUI_TK_OK);
    wui_tk_debug_view view = {
        .root = &f->root,
        .surface = &f->surface,
        .scene = &scene,
    };
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);
    wui_tk_scene_destroy(&scene);
}

static void accessibility(struct fixture *f, wui_tk_accessibility_role role) {
    wui_tk_accessibility_tree tree = {0};
    assert(wui_tk_accessibility_tree_build(&f->root, &tree));
    bool found = false;
    for (size_t i = 0; i < tree.count; i++) {
        if (tree.nodes[i].role != role) {
            continue;
        }
        found = true;
        bool checked = wui_tk_toggle_is_checked(&f->toggle);
        assert((tree.nodes[i].states & WUI_TK_ACCESSIBILITY_STATE_CHECKED) ==
               (checked ? WUI_TK_ACCESSIBILITY_STATE_CHECKED : 0));
        assert(!strcmp(tree.nodes[i].name, "Wrap lines"));
    }
    assert(found);
    wui_tk_accessibility_tree_destroy(&tree);
}

static void checkbox_state_test(void) {
    struct fixture f;
    show(&f, WUI_TK_TOGGLE_CHECKBOX);
    assert(!wui_tk_toggle_is_checked(&f.toggle));
    assert(wui_tk_toggle_kind_of(&f.toggle) == WUI_TK_TOGGLE_CHECKBOX);
    wui_tk_toggle_set_checked(&f.toggle, true);
    assert(wui_tk_toggle_is_checked(&f.toggle));
    assert(f.activations == 0);
    accessibility(&f, WUI_TK_ACCESSIBILITY_ROLE_CHECKBOX);
    wui_tk_toggle_set_checked(&f.toggle, true);
    assert(f.activations == 0);
    lint(&f);
    teardown(&f);
}

static void checkbox_keyboard_test(void) {
    struct fixture f;
    show(&f, WUI_TK_TOGGLE_CHECKBOX);
    wui_tk_widget_focus(wui_tk_toggle_widget(&f.toggle));
    press_space(&f);
    assert(wui_tk_toggle_is_checked(&f.toggle));
    assert(f.activations == 1);
    assert(f.last_index == 1);
    press_space(&f);
    assert(!wui_tk_toggle_is_checked(&f.toggle));
    assert(f.activations == 2);
    assert(f.last_index == 0);
    key(&f, WUI_TK_UI_KEY_ENTER, WUI_TK_UI_KEY_PRESS);
    assert(wui_tk_toggle_is_checked(&f.toggle));
    key(&f, WUI_TK_UI_KEY_ENTER, WUI_TK_UI_KEY_RELEASE);
    assert(f.activations == 3);
    lint(&f);
    teardown(&f);
}

static void disabled_test(void) {
    struct fixture f;
    show(&f, WUI_TK_TOGGLE_CHECKBOX);
    wui_tk_toggle_set_disabled(&f.toggle, true);
    assert(wui_tk_toggle_is_disabled(&f.toggle));
    assert(!wui_tk_widget_is_focusable(wui_tk_toggle_widget(&f.toggle)));
    wui_tk_widget_focus(wui_tk_toggle_widget(&f.toggle));
    press_space(&f);
    assert(!wui_tk_toggle_is_checked(&f.toggle));
    assert(f.activations == 0);
    wui_tk_toggle_set_checked(&f.toggle, true);
    assert(wui_tk_toggle_is_checked(&f.toggle));
    wui_tk_toggle_set_disabled(&f.toggle, false);
    assert(!wui_tk_toggle_is_disabled(&f.toggle));
    lint(&f);
    teardown(&f);
}

static void radio_range_test(void) {
    struct fixture f;
    show(&f, WUI_TK_TOGGLE_RADIO);
    assert(wui_tk_toggle_kind_of(&f.toggle) == WUI_TK_TOGGLE_RADIO);
    wui_tk_widget_focus(wui_tk_toggle_widget(&f.toggle));
    press_space(&f);
    assert(wui_tk_toggle_is_checked(&f.toggle));
    press_space(&f);
    assert(wui_tk_toggle_is_checked(&f.toggle));
    assert(f.activations == 2);
    accessibility(&f, WUI_TK_ACCESSIBILITY_ROLE_RADIO_BUTTON);
    lint(&f);
    teardown(&f);
}

static void switch_test(void) {
    struct fixture f;
    show(&f, WUI_TK_TOGGLE_SWITCH);
    assert(wui_tk_toggle_kind_of(&f.toggle) == WUI_TK_TOGGLE_SWITCH);
    wui_tk_widget_focus(wui_tk_toggle_widget(&f.toggle));
    press_space(&f);
    assert(wui_tk_toggle_is_checked(&f.toggle));
    assert(f.activations == 1);
    lint(&f);
    teardown(&f);
}

/* Returns true when a scene rect op paints with the given 0xAARRGGBB color. */
static bool scene_has_rect_color(const wui_tk_scene *scene, uint32_t argb) {
    for (uint32_t i = 0; i < scene->op_count; i++) {
        if (scene->ops[i].kind != WUI_TK_OP_RECT) {
            continue;
        }
        if (wui_tk_color_to_argb32(scene->ops[i].color0) == argb) {
            return true;
        }
    }
    return false;
}

/* A stylesheet colors the box background and border distinctly from the text
 * color; the checked mark (or radio dot) must paint in the text color, never
 * in the background color, so it stays visible. */
static void checked_mark_color_test(wui_tk_toggle_kind kind) {
    struct fixture f;
    show(&f, kind);
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".checkbox { background: #101010; border-color: #808080; color: #00ccff; }"
        ".radio { background: #101010; border-color: #808080; color: #00ccff; }")) ==
        WUI_TK_OK);
    wui_tk_surface_set_sheet(&f.surface, &sheet);
    wui_tk_toggle_set_checked(&f.toggle, true);
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    assert(scene_has_rect_color(&scene, 0xFF101010u)); /* box fill */
    assert(scene_has_rect_color(&scene, 0xFF808080u)); /* box border */
    assert(scene_has_rect_color(&scene, 0xFF00CCFFu)); /* mark = text color */
    wui_tk_scene_destroy(&scene);
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

static void checkbox_mark_color_test(void) {
    checked_mark_color_test(WUI_TK_TOGGLE_CHECKBOX);
}

static void radio_mark_color_test(void) {
    checked_mark_color_test(WUI_TK_TOGGLE_RADIO);
}

int main(void) {
    checkbox_state_test();
    checkbox_keyboard_test();
    disabled_test();
    radio_range_test();
    switch_test();
    checkbox_mark_color_test();
    radio_mark_color_test();
    wui_tk_ui_shutdown();
    printf("toggle tests passed\n");
    return 0;
}
