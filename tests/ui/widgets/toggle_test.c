#include "../../../src/ui/widgets_internal.h"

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

/* Returns true when a scene rounded-rect stroke op paints with the given 0xAARRGGBB color. */
static bool scene_has_rounded_stroke_color(const wui_tk_scene *scene, uint32_t argb) {
    for (uint32_t i = 0; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind == WUI_TK_OP_RECT && op->stroke_width > 0.0f &&
            op->corner_radii[0] > 0.0f &&
            wui_tk_color_to_argb32(op->color0) == argb) {
            return true;
        }
    }
    return false;
}

/* Returns true when a scene 3-point checkmark path op paints with the given 0xAARRGGBB color. */
static bool scene_has_check_path_color(const wui_tk_scene *scene, uint32_t argb) {
    for (uint32_t i = 0; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind == WUI_TK_OP_PATH && op->data_count == 3u &&
            wui_tk_color_to_argb32(op->color0) == argb) {
            return true;
        }
    }
    return false;
}

/* An unchecked checkbox draws a rounded outline over its fill; when checked it fills
 * solidly with the accent/border color and paints a contrasting 3-point checkmark path. */
static void checkbox_mark_color_test(void) {
    struct fixture f;
    show(&f, WUI_TK_TOGGLE_CHECKBOX);
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".checkbox { background: #101010; border-color: #808080; color: #00ccff; }")) ==
        WUI_TK_OK);
    wui_tk_surface_set_sheet(&f.surface, &sheet);
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    assert(scene_has_rect_color(&scene, 0xFF101010u));           /* unchecked fill */
    assert(scene_has_rounded_stroke_color(&scene, 0xFF808080u)); /* rounded outline */
    assert(!scene_has_check_path_color(&scene, 0xFFFFFFFFu));

    wui_tk_toggle_set_checked(&f.toggle, true);
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    assert(scene_has_rect_color(&scene, 0xFF808080u));           /* solid accent fill */
    assert(scene_has_check_path_color(&scene, 0xFFFFFFFFu));     /* crisp white checkmark */
    /* A large row border-radius must not turn the 15x15 checkbox box into a circle. */
    wui_tk_css_sheet pill = {0};
    assert(wui_tk_css_parse(&pill, WUI_TK_LIT(
        ".checkbox { border-color: #1473E6; border-radius: 999px; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&f.surface, &pill);
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    bool checked_square = false;
    for (uint32_t i = 0u; i < scene.op_count; i++) {
        const wui_tk_scene_op *op = &scene.ops[i];
        if (op->kind == WUI_TK_OP_RECT && wui_tk_color_to_argb32(op->color0) == 0xFF1473E6u) {
            assert(op->corner_radii[0] <= 3.0f);
            checked_square = true;
        }
    }
    assert(checked_square);
    wui_tk_css_sheet_clear(&pill);
    wui_tk_scene_destroy(&scene);
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

/* A radio button draws a circular rounded outline over its fill and paints its checked dot
 * in the text color so it stays visible against the background. */
static void radio_mark_color_test(void) {
    struct fixture f;
    show(&f, WUI_TK_TOGGLE_RADIO);
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".radio { background: #101010; border-color: #808080; color: #00ccff; }")) ==
        WUI_TK_OK);
    wui_tk_surface_set_sheet(&f.surface, &sheet);
    wui_tk_toggle_set_checked(&f.toggle, true);
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    assert(scene_has_rect_color(&scene, 0xFF101010u));           /* inner circular fill */
    assert(scene_has_rounded_stroke_color(&scene, 0xFF808080u)); /* circular border */
    assert(scene_has_rect_color(&scene, 0xFF00CCFFu));           /* checked dot = text color */
    wui_tk_scene_destroy(&scene);
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

static void toggle_pointer_style_test(wui_tk_toggle_kind kind) {
    struct fixture f;
    show(&f, kind);
    wui_tk_widget *widget = wui_tk_toggle_widget(&f.toggle);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_vec2i inside = wui_tk_vec2i_make(widget->bounds.x + 2, widget->bounds.y + 2);
    wui_tk_ui_event enter = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){.kind = WUI_TK_POINTER_MOTION, .pos = inside}, 0);
    (void)wui_tk_surface_dispatch(&f.surface, &enter);
    assert(wui_tk_widget_style_pseudo(widget) == WUI_TK_CSS_PSEUDO_HOVER);
    wui_tk_toggle_set_checked(&f.toggle, true);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_widget_style_pseudo(widget) ==
        (WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_CHECKED));
    assert(wui_tk_color_to_argb32(widget->style.border_color) == 0xFFB4BEFEu);
    enter.data.pointer.kind = WUI_TK_POINTER_LEAVE;
    (void)wui_tk_surface_dispatch(&f.surface, &enter);
    assert(wui_tk_widget_style_pseudo(widget) == WUI_TK_CSS_PSEUDO_CHECKED);
    const enum wui_tk_pointer_kind events[] = {
        WUI_TK_POINTER_MOTION, WUI_TK_POINTER_PRESS,
        WUI_TK_POINTER_RELEASE, WUI_TK_POINTER_LEAVE,
    };
    const unsigned states[] = {
        WUI_TK_CSS_PSEUDO_HOVER,
        WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_ACTIVE | WUI_TK_CSS_PSEUDO_FOCUS,
        WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_FOCUS,
        WUI_TK_CSS_PSEUDO_FOCUS,
    };
    const uint32_t colors[] = {0xFF45475Au, 0xFF585B70u, 0xFF45475Au, 0xFF89B4FAu};
    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); ++i) {
        wui_tk_ui_event event = wui_tk_ui_event_pointer(
            (wui_tk_pointer_event){.kind = events[i], .pos = inside}, i);
        if (i == 2 && kind != WUI_TK_TOGGLE_RADIO) {
            event.data.pointer.pos = wui_tk_vec2i_make(-1, -1);
        }
        (void)wui_tk_surface_dispatch(&f.surface, &event);
        assert(wui_tk_widget_style_pseudo(widget) == (states[i] | WUI_TK_CSS_PSEUDO_CHECKED));
        wui_tk_scene scene = {0};
        assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
        assert(scene_has_rect_color(&scene, colors[i]));
        wui_tk_scene_destroy(&scene);
    }
    teardown(&f);
}

/* Returns true when the scene has a rectangle of the color that is wider than
 * tall, the shape of a switch track rather than its round knob. */
static bool scene_has_wide_rect(const wui_tk_scene *scene, uint32_t argb) {
    for (uint32_t i = 0; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind == WUI_TK_OP_RECT && wui_tk_color_to_argb32(op->color0) == argb &&
            op->bounds_px.width > op->bounds_px.height) {
            return true;
        }
    }
    return false;
}

/* The hover background fills the row and the off track alike, so the hovered
 * switch outlines its track in the text color. */
static void hovered_switch_outlines_track_test(void) {
    struct fixture f;
    show(&f, WUI_TK_TOGGLE_SWITCH);
    wui_tk_widget *widget = wui_tk_toggle_widget(&f.toggle);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_ui_event motion = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_MOTION,
        .pos = wui_tk_vec2i_make(widget->bounds.x + 2, widget->bounds.y + 2)}, 0);
    (void)wui_tk_surface_dispatch(&f.surface, &motion);
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    assert((widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u);
    assert((widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u);
    assert(scene_has_wide_rect(&scene, wui_tk_color_to_argb32(widget->style.text_color)));
    motion.data.pointer.kind = WUI_TK_POINTER_LEAVE;
    (void)wui_tk_surface_dispatch(&f.surface, &motion);
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    assert((widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) == 0u);
    uint32_t fg = (widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? wui_tk_color_to_argb32(widget->style.text_color) : 0xFFFFFFFFu;
    assert(!scene_has_wide_rect(&scene, fg));
    wui_tk_scene_destroy(&scene);
    teardown(&f);
}

/* A :hover rule cannot exclude disabled controls, so a disabled toggle
 * under the pointer does not take the hover state. */
static void disabled_toggle_ignores_hover_test(void) {
    struct fixture f;
    show(&f, WUI_TK_TOGGLE_CHECKBOX);
    wui_tk_widget *widget = wui_tk_toggle_widget(&f.toggle);
    wui_tk_toggle_set_disabled(&f.toggle, true);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_ui_event motion = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_MOTION,
        .pos = wui_tk_vec2i_make(widget->bounds.x + 2, widget->bounds.y + 2)}, 0);
    (void)wui_tk_surface_dispatch(&f.surface, &motion);
    wui_tk_surface_prepare(&f.surface);
    assert((wui_tk_widget_style_pseudo(widget) & WUI_TK_CSS_PSEUDO_HOVER) == 0u);
    assert((widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) == 0u);
    wui_tk_toggle_set_disabled(&f.toggle, false);
    wui_tk_surface_prepare(&f.surface);
    assert((wui_tk_widget_style_pseudo(widget) & WUI_TK_CSS_PSEUDO_HOVER) != 0u);
    teardown(&f);
}

int main(void) {
    hovered_switch_outlines_track_test();
    disabled_toggle_ignores_hover_test();
    toggle_pointer_style_test(WUI_TK_TOGGLE_RADIO);
    toggle_pointer_style_test(WUI_TK_TOGGLE_CHECKBOX);
    toggle_pointer_style_test(WUI_TK_TOGGLE_SWITCH);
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
