#include "../../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/audit.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

struct fixture {
    wui_tk_surface surface;
    wui_tk_widget root;
};

static void show(struct fixture *f, wui_tk_widget *child) {
    *f = (struct fixture){0};
    wui_tk_widget_init(&f->root, NULL, NULL);
    assert(wui_tk_widget_add_child(&f->root, child));
    wui_tk_surface_set_root(&f->surface, &f->root);
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(320, 120));
}

static void teardown(struct fixture *f) {
    wui_tk_surface_set_root(&f->surface, NULL);
    wui_tk_widget_destroy(&f->root);
    wui_tk_surface_destroy(&f->surface);
}

static void key(struct fixture *f, wui_tk_ui_key code) {
    wui_tk_ui_event event = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = code, .action = WUI_TK_UI_KEY_PRESS }, 0);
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

static void pointer_at(struct fixture *f, wui_tk_pointer_kind kind, wui_tk_vec2i pos,
                       uint64_t time_ms) {
    wui_tk_ui_event event = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){ .kind = kind, .pos = pos }, time_ms);
    (void)wui_tk_surface_dispatch(&f->surface, &event);
}

static void pointer(struct fixture *f, wui_tk_pointer_kind kind, wui_tk_vec2i pos) {
    pointer_at(f, kind, pos, 0u);
}

static bool activated(wui_tk_widget *widget, const wui_tk_action *action, void *userdata) {
    (void)widget;
    if (action->kind != WUI_TK_ACTION_ACTIVATE) {
        return false;
    }
    (*(int *)userdata)++;
    return true;
}

static void slider_range_test(void) {
    wui_tk_slider slider = {0};
    wui_tk_slider_init(&slider);
    wui_tk_slider_set_range(&slider, 0.0f, 10.0f);
    wui_tk_slider_set_step(&slider, 1.0f);
    assert(wui_tk_slider_min(&slider) == 0.0f);
    assert(wui_tk_slider_max(&slider) == 10.0f);
    wui_tk_slider_set_value(&slider, 4.4f);
    assert(wui_tk_slider_value(&slider) == 4.0f);
    wui_tk_slider_set_value(&slider, 99.0f);
    assert(wui_tk_slider_value(&slider) == 10.0f);
    wui_tk_slider_set_value(&slider, -5.0f);
    assert(wui_tk_slider_value(&slider) == 0.0f);
    wui_tk_widget_destroy(wui_tk_slider_widget(&slider));
}

static void slider_keyboard_test(void) {
    wui_tk_slider slider = {0};
    wui_tk_slider_init(&slider);
    struct fixture f;
    wui_tk_slider_init(&slider);
    wui_tk_slider_set_range(&slider, 0.0f, 1.0f);
    wui_tk_slider_set_step(&slider, 0.25f);
    show(&f, wui_tk_slider_widget(&slider));
    wui_tk_widget_focus(wui_tk_slider_widget(&slider));
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_slider_value(&slider) == 0.25f);
    key(&f, WUI_TK_UI_KEY_LEFT);
    key(&f, WUI_TK_UI_KEY_LEFT);
    assert(wui_tk_slider_value(&slider) == 0.0f);
    key(&f, WUI_TK_UI_KEY_END);
    assert(wui_tk_slider_value(&slider) == 1.0f);
    key(&f, WUI_TK_UI_KEY_HOME);
    assert(wui_tk_slider_value(&slider) == 0.0f);
    lint(&f);
    teardown(&f);
}

static void slider_disabled_test(void) {
    wui_tk_slider slider = {0};
    wui_tk_slider_init(&slider);
    struct fixture f;
    wui_tk_slider_init(&slider);
    wui_tk_slider_set_range(&slider, 0.0f, 1.0f);
    wui_tk_slider_set_step(&slider, 0.25f);
    show(&f, wui_tk_slider_widget(&slider));
    wui_tk_slider_set_disabled(&slider, true);
    assert(wui_tk_slider_is_disabled(&slider));
    assert(!wui_tk_widget_is_focusable(wui_tk_slider_widget(&slider)));
    wui_tk_widget_focus(wui_tk_slider_widget(&slider));
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_slider_value(&slider) == 0.0f);
    wui_tk_slider_set_value(&slider, 0.5f);
    assert(wui_tk_slider_value(&slider) == 0.5f);
    wui_tk_slider_set_disabled(&slider, false);
    assert(!wui_tk_slider_is_disabled(&slider));
    assert(wui_tk_widget_is_focusable(wui_tk_slider_widget(&slider)));
    lint(&f);
    teardown(&f);
}

static void progress_value_test(void) {
    wui_tk_progress progress = {0};
    wui_tk_progress_init(&progress);
    struct fixture f;
    wui_tk_progress_init(&progress);
    assert(wui_tk_progress_value(&progress) == 0.0f);
    wui_tk_progress_set_value(&progress, 0.5f);
    assert(wui_tk_progress_value(&progress) == 0.5f);
    wui_tk_progress_set_value(&progress, 2.0f);
    assert(wui_tk_progress_value(&progress) == 1.0f);
    wui_tk_progress_set_value(&progress, -1.0f);
    assert(wui_tk_progress_value(&progress) == 0.0f);
    assert(!wui_tk_progress_is_indeterminate(&progress));
    wui_tk_progress_set_indeterminate(&progress, true);
    assert(wui_tk_progress_is_indeterminate(&progress));
    show(&f, wui_tk_progress_widget(&progress));
    lint(&f);
    teardown(&f);
}

static void spinner_test(void) {
    wui_tk_spinner spinner = {0};
    wui_tk_spinner_init(&spinner);
    struct fixture f;
    wui_tk_spinner_init(&spinner);
    assert(wui_tk_spinner_is_running(&spinner));
    assert(wui_tk_spinner_cell_span(&spinner) == 1);
    wui_tk_spinner_set_cell_span(&spinner, 2);
    assert(wui_tk_spinner_cell_span(&spinner) == 2);
    wui_tk_spinner_set_cell_span(&spinner, 0);
    assert(wui_tk_spinner_cell_span(&spinner) == 1);
    show(&f, wui_tk_spinner_widget(&spinner));
    lint(&f);
    wui_tk_spinner_set_running(&spinner, false);
    assert(!wui_tk_spinner_is_running(&spinner));
    teardown(&f);
}

static void icon_test(void) {
    static uint32_t pixels[4] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
    wui_tk_icon icon = {0};
    wui_tk_icon_init(&icon);
    struct fixture f;
    wui_tk_icon_set_label(&icon, "X");
    assert(!strcmp(wui_tk_icon_label(&icon), "X"));
    assert(!wui_tk_icon_has_image(&icon));
    wui_tk_image_ref image = {
        .pixels = pixels,
        .size = wui_tk_vec2i_make(2, 2),
        .gen = 1,
    };
    wui_tk_icon_set_image(&icon, &image);
    assert(wui_tk_icon_has_image(&icon));
    show(&f, wui_tk_icon_widget(&icon));
    lint(&f);
    wui_tk_icon_set_image(&icon, NULL);
    assert(!wui_tk_icon_has_image(&icon));
    teardown(&f);
}

static void icon_click_test(void) {
    wui_tk_icon icon = {0};
    wui_tk_icon_init(&icon);
    struct fixture f;
    int calls = 0;
    wui_tk_icon_set_label(&icon, "X");
    wui_tk_icon_set_action_id(&icon, 7);
    wui_tk_widget_set_action_handler(wui_tk_icon_widget(&icon), activated, &calls);
    show(&f, wui_tk_icon_widget(&icon));
    lint(&f);
    wui_tk_rect2i bounds = wui_tk_icon_widget(&icon)->bounds;
    wui_tk_vec2i inside = wui_tk_vec2i_make(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2);
    wui_tk_vec2i outside = wui_tk_vec2i_make(400, 200);

    pointer(&f, WUI_TK_POINTER_PRESS, outside);
    pointer(&f, WUI_TK_POINTER_RELEASE, inside);
    assert(calls == 0);

    pointer(&f, WUI_TK_POINTER_PRESS, inside);
    pointer(&f, WUI_TK_POINTER_RELEASE, inside);
    assert(calls == 1);

    pointer(&f, WUI_TK_POINTER_PRESS, inside);
    pointer(&f, WUI_TK_POINTER_RELEASE, outside);
    assert(calls == 1);

    pointer(&f, WUI_TK_POINTER_PRESS, inside);
    pointer(&f, WUI_TK_POINTER_RELEASE, inside);
    assert(calls == 2);
    teardown(&f);
}

static bool scene_has_color(struct fixture *f, unsigned kind, uint32_t argb) {
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&f->surface, &scene) == WUI_TK_OK);
    bool found = false;
    for (uint32_t i = 0; i < scene.op_count; ++i) {
        if (scene.ops[i].kind == kind &&
            wui_tk_color_to_argb32(scene.ops[i].color0) == argb) {
            found = true;
            break;
        }
    }
    wui_tk_scene_destroy(&scene);
    return found;
}

static void icon_press_keeps_focus_test(void) {
    wui_tk_icon icon = {0};
    wui_tk_icon_init(&icon);
    wui_tk_widget other = {0};
    struct fixture f;
    wui_tk_icon_set_label(&icon, "X");
    wui_tk_icon_set_action_id(&icon, 7);
    wui_tk_widget_init(&other, NULL, NULL);
    wui_tk_widget_set_focusable(&other, true);
    wui_tk_widget_set_fixed_size(wui_tk_icon_widget(&icon), wui_tk_vec2i_make(40, 20));
    wui_tk_widget_set_fixed_size(&other, wui_tk_vec2i_make(40, 20));
    wui_tk_widget_set_placement(
        &other,
        (wui_tk_placement){
            .kind = WUI_TK_PLACE_AT,
            .anchor = wui_tk_rect2i_make(0, 60, 0, 0),
        });
    show(&f, wui_tk_icon_widget(&icon));
    assert(wui_tk_widget_add_child(&f.root, &other));
    wui_tk_surface_focus(&f.surface, &other);
    lint(&f);
    wui_tk_rect2i bounds = wui_tk_icon_widget(&icon)->bounds;
    wui_tk_vec2i center = wui_tk_vec2i_make(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2);
    wui_tk_widget *widget = wui_tk_icon_widget(&icon);
    pointer(&f, WUI_TK_POINTER_MOTION, center);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFF45475Au);
    pointer(&f, WUI_TK_POINTER_PRESS, center);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFF585B70u);
    assert(wui_tk_surface_focused(&f.surface) == &other);
    pointer(&f, WUI_TK_POINTER_RELEASE, center);
    pointer(&f, WUI_TK_POINTER_LEAVE, center);
    wui_tk_surface_prepare(&f.surface);
    assert((widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) == 0u);
    wui_tk_widget_set_focusable(widget, true);
    wui_tk_surface_focus(&f.surface, widget);
    wui_tk_surface_prepare(&f.surface);
    assert((widget->style.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) == 0u);
    assert(!scene_has_color(&f, WUI_TK_OP_RECT, 0xFF89B4FAu));
    key(&f, WUI_TK_UI_KEY_DOWN);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_color_to_argb32(widget->style.border_color) == 0xFF89B4FAu);
    assert(scene_has_color(&f, WUI_TK_OP_RECT, 0xFF89B4FAu));
    wui_tk_surface_focus(&f.surface, &other);
    wui_tk_surface_prepare(&f.surface);
    assert((widget->style.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) == 0u);
    assert(!scene_has_color(&f, WUI_TK_OP_RECT, 0xFF89B4FAu));
    teardown(&f);
}

static void icon_action_removal_test(void) {
    wui_tk_icon icon = {0};
    wui_tk_icon_init(&icon);
    struct fixture f;
    wui_tk_icon_set_label(&icon, "X");
    wui_tk_icon_set_action_id(&icon, 7);
    wui_tk_widget *widget = wui_tk_icon_widget(&icon);
    wui_tk_widget_set_fixed_size(widget, wui_tk_vec2i_make(40, 20));
    show(&f, widget);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_vec2i center = wui_tk_rect2i_center(widget->bounds);
    wui_tk_widget_set_style_pseudo(widget, WUI_TK_CSS_PSEUDO_CHECKED);
    pointer(&f, WUI_TK_POINTER_PRESS, center);
    assert(wui_tk_surface_captured(&f.surface) == widget);
    assert((wui_tk_widget_style_pseudo(widget) & WUI_TK_CSS_PSEUDO_ACTIVE) != 0u);
    wui_tk_icon_set_action_id(&icon, 0);
    assert(wui_tk_surface_captured(&f.surface) == NULL);
    assert((wui_tk_widget_style_pseudo(widget) & WUI_TK_CSS_PSEUDO_ACTIVE) == 0u);
    assert((wui_tk_widget_style_pseudo(widget) & WUI_TK_CSS_PSEUDO_CHECKED) != 0u);

    pointer(&f, WUI_TK_POINTER_MOTION, center);
    wui_tk_surface_prepare(&f.surface);
    assert((wui_tk_widget_style_pseudo(widget) & WUI_TK_CSS_PSEUDO_HOVER) == 0u);
    assert((widget->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) == 0u);
    assert(wui_tk_surface_cursor(&f.surface) != WUI_TK_CURSOR_HAND);
    teardown(&f);
}

static void modal_button_style_test(void) {
    struct fixture f;
    wui_tk_button button;
    wui_tk_button_init(&button);
    wui_tk_button_set_text(&button, "Replace");
    wui_tk_widget *widget = &button.widget;
    show(&f, widget);
    wui_tk_widget_set_modal(&f.root, true);
    wui_tk_css_sheet theme = {0};
    assert(wui_tk_css_parse(&theme, WUI_TK_LIT(
        ":root { --control-bg: #f3f3f3; --control-hover-bg: #e4e4e4; "
        "--control-active-bg: #d2d2d2; --accent: #2f6fe4; }")) == WUI_TK_OK);
    wui_tk_surface_set_overlay_sheet(&f.surface, &theme);
    wui_tk_surface_prepare(&f.surface);

    wui_tk_vec2i inside = wui_tk_vec2i_make(widget->bounds.x + 2, widget->bounds.y + 2);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFFF3F3F3u);
    pointer(&f, WUI_TK_POINTER_MOTION, inside);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_surface_cursor(&f.surface) == WUI_TK_CURSOR_ARROW);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFFE4E4E4u);
    pointer(&f, WUI_TK_POINTER_PRESS, inside);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFFD2D2D2u);
    pointer(&f, WUI_TK_POINTER_RELEASE, inside);
    pointer(&f, WUI_TK_POINTER_LEAVE, inside);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFFF3F3F3u);
    /* The click focuses the button without a focus ring; a key shows it. */
    assert(wui_tk_widget_has_focus(widget));
    assert(wui_tk_color_to_argb32(widget->style.border_color) == 0xFF45475Au);
    key(&f, WUI_TK_UI_KEY_ENTER);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_color_to_argb32(widget->style.border_color) == 0xFF2F6FE4u);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFFD2D2D2u);
    wui_tk_ui_event space = wui_tk_ui_event_key(
        (wui_tk_key_event){.key = WUI_TK_UI_KEY_CHAR, .text = ' ', .action = WUI_TK_UI_KEY_PRESS}, 0);
    (void)wui_tk_surface_dispatch(&f.surface, &space);
    wui_tk_ui_event release = wui_tk_ui_event_key(
        (wui_tk_key_event){.key = WUI_TK_UI_KEY_ENTER, .action = WUI_TK_UI_KEY_RELEASE}, 0);
    (void)wui_tk_surface_dispatch(&f.surface, &release);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFFD2D2D2u);

    space.data.key.action = WUI_TK_UI_KEY_RELEASE;
    (void)wui_tk_surface_dispatch(&f.surface, &space);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFFF3F3F3u);
    teardown(&f);
    wui_tk_css_sheet_clear(&theme);
}

static void tabbar_auxiliary_press_test(void) {
    struct fixture f;
    wui_tk_tabbar tabbar;
    wui_tk_tabbar_init(&tabbar);
    const wui_tk_tab_label tabs[] = {{.text = "One", .active = true}, {.text = "Two"}};
    wui_tk_tabbar_set_tabs(&tabbar, tabs, 2);
    show(&f, &tabbar.widget);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_rect2i close, fresh;
    assert(wui_tk_tabbar_close_rect(&tabbar, 0, &close));
    assert(wui_tk_tabbar_new_tab_rect(&tabbar, &fresh));
    const wui_tk_rect2i controls[] = {close, fresh};
    const uint32_t colors[] = {0xFFB4BEFEu, 0xFF585B70u};
    for (size_t i = 0; i < sizeof(controls) / sizeof(controls[0]); ++i) {
        const wui_tk_rect2i r = controls[i];
        wui_tk_vec2i center = wui_tk_vec2i_make(r.x + r.width / 2, r.y + r.height / 2);
        pointer(&f, WUI_TK_POINTER_PRESS, center);
        assert(scene_has_color(&f, WUI_TK_OP_CIRCLE, colors[i]));
        pointer(&f, WUI_TK_POINTER_RELEASE, center);
        assert(!scene_has_color(&f, WUI_TK_OP_CIRCLE, colors[i]));
    }
    wui_tk_rect2i tab;
    assert(wui_tk_tabbar_tab_rect(&tabbar, 0, &tab));
    wui_tk_vec2i tab_body = wui_tk_vec2i_make(tab.x + 2, tab.y + tab.height / 2);
    assert(scene_has_color(&f, WUI_TK_OP_RECT, 0xFF45475Au));
    pointer(&f, WUI_TK_POINTER_PRESS, tab_body);
    assert(scene_has_color(&f, WUI_TK_OP_RECT, 0xFF6C7086u));
    pointer(&f, WUI_TK_POINTER_RELEASE, tab_body);
    assert(!scene_has_color(&f, WUI_TK_OP_RECT, 0xFF6C7086u));

    /* A pressed tab paints its title in the selected-tab text color, which
       pairs with the pressed background. */
    assert(wui_tk_tabbar_tab_rect(&tabbar, 1, &tab));
    tab_body = wui_tk_vec2i_make(tab.x + 2, tab.y + tab.height / 2);
    pointer(&f, WUI_TK_POINTER_MOTION, tab_body);
    pointer(&f, WUI_TK_POINTER_PRESS, tab_body);
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    bool title = false;
    for (uint32_t i = 0; i < scene.op_count; ++i) {
        const wui_tk_scene_op *op = &scene.ops[i];
        wui_tk_str text = wui_tk_scene_op_text(&scene, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && text.len == 3u && memcmp(text.data, "Two", 3u) == 0) {
            assert(wui_tk_color_to_argb32(op->color0) == 0xFFFFFFFFu);
            title = true;
        }
    }
    assert(title);
    wui_tk_scene_destroy(&scene);
    pointer(&f, WUI_TK_POINTER_RELEASE, tab_body);
    teardown(&f);
}

static void assert_control_fill(struct fixture *f, wui_tk_vec2i center, uint32_t argb) {
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&f->surface, &scene) == WUI_TK_OK);
    bool found = false;
    for (uint32_t i = 0; i < scene.op_count; ++i) {
        const wui_tk_scene_op *op = &scene.ops[i];
        if (op->kind == WUI_TK_OP_RECT && wui_tk_rect2i_contains(op->bounds_px, center)) {
            found = wui_tk_color_to_argb32(op->color0) == argb;
        }
    }
    assert(found);
    wui_tk_scene_destroy(&scene);
}

static void buttons_and_checkboxes_pointer_states_test(void) {
    struct fixture f;
    wui_tk_button buttons[2] = {0};
    wui_tk_toggle checks[2] = {0};
    wui_tk_widget *controls[] = {
        &buttons[0].widget, &buttons[1].widget,
        &checks[0].widget, &checks[1].widget,
    };
    for (size_t i = 0; i < 2; ++i) {
        wui_tk_button_init(&buttons[i]);
        wui_tk_button_set_text(&buttons[i], "Button");
        wui_tk_checkbox_init(&checks[i]);
        wui_tk_toggle_set_label(&checks[i], "Checkbox");
    }
    wui_tk_toggle_set_checked(&checks[1], true);
    show(&f, controls[0]);
    for (size_t i = 0; i < 4; ++i) {
        if (i != 0) assert(wui_tk_widget_add_child(&f.root, controls[i]));
        wui_tk_widget_set_fixed_size(controls[i], wui_tk_vec2i_make(120, 24));
        wui_tk_widget_set_placement(controls[i], (wui_tk_placement){
            .kind = WUI_TK_PLACE_AT,
            .anchor = wui_tk_rect2i_make((int32_t)(i % 2) * 140, (int32_t)(i / 2) * 32, 0, 0),
        });
    }
    wui_tk_surface_prepare(&f.surface);

    const unsigned hover = WUI_TK_CSS_PSEUDO_HOVER;
    const unsigned active = WUI_TK_CSS_PSEUDO_ACTIVE;
    const unsigned checked = WUI_TK_CSS_PSEUDO_CHECKED;
    for (size_t i = 0; i < 4; ++i) {
        wui_tk_widget *widget = controls[i];
        wui_tk_vec2i center = wui_tk_rect2i_center(widget->bounds);
        unsigned initial = i == 3 ? checked : 0u;
        unsigned after = i == 2 ? checked : 0u;
        pointer(&f, WUI_TK_POINTER_MOTION, center);
        assert((wui_tk_widget_style_pseudo(widget) & (hover | active | checked)) == (hover | initial));
        for (size_t j = 0; j < 4; ++j) {
            if (j != i) assert((wui_tk_widget_style_pseudo(controls[j]) & hover) == 0u);
        }
        assert_control_fill(&f, center, 0xFF45475Au);
        pointer(&f, WUI_TK_POINTER_PRESS, center);
        assert((wui_tk_widget_style_pseudo(widget) & (hover | active | checked)) ==
               (hover | active | initial));
        assert_control_fill(&f, center, 0xFF585B70u);
        pointer(&f, WUI_TK_POINTER_RELEASE, center);
        assert((wui_tk_widget_style_pseudo(widget) & (hover | active | checked)) == (hover | after));
        assert_control_fill(&f, center, 0xFF45475Au);
        assert(!scene_has_color(&f, WUI_TK_OP_RECT, 0xFF585B70u));
    }
    assert(wui_tk_toggle_is_checked(&checks[0]));
    assert(!wui_tk_toggle_is_checked(&checks[1]));
    teardown(&f);
}

static void window_focus_loss_releases_keys_test(void) {
    struct fixture f;
    wui_tk_button button;
    wui_tk_toggle check;
    wui_tk_button_init(&button);
    wui_tk_button_set_text(&button, "OK");
    wui_tk_checkbox_init(&check);
    wui_tk_toggle_set_label(&check, "Check");
    show(&f, &button.widget);
    assert(wui_tk_widget_add_child(&f.root, &check.widget));
    wui_tk_widget_set_placement(&check.widget, (wui_tk_placement){
        .kind = WUI_TK_PLACE_AT, .anchor = wui_tk_rect2i_make(0, 40, 0, 0) });
    wui_tk_surface_prepare(&f.surface);
    wui_tk_widget *controls[] = {&button.widget, &check.widget};
    for (size_t i = 0; i < sizeof(controls) / sizeof(controls[0]); ++i) {
        wui_tk_surface_focus(&f.surface, controls[i]);
        wui_tk_ui_event space = wui_tk_ui_event_key(
            (wui_tk_key_event){.key = WUI_TK_UI_KEY_CHAR, .text = ' ', .action = WUI_TK_UI_KEY_PRESS}, 0);
        (void)wui_tk_surface_dispatch(&f.surface, &space);
        assert((wui_tk_widget_style_pseudo(controls[i]) & WUI_TK_CSS_PSEUDO_ACTIVE) != 0u);
        wui_tk_ui_event blur = wui_tk_ui_event_window_focus(false, 0);
        (void)wui_tk_surface_dispatch(&f.surface, &blur);
        assert((wui_tk_widget_style_pseudo(controls[i]) & WUI_TK_CSS_PSEUDO_ACTIVE) == 0u);
        assert(wui_tk_surface_focused(&f.surface) == controls[i]);
    }
    teardown(&f);
}

static int ripple_circles(struct fixture *f, uint32_t argb,
                          int32_t radii[WUI_TK_TAB_RIPPLE_SLOTS]) {
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&f->surface, &scene) == WUI_TK_OK);
    int count = 0;
    for (uint32_t i = 0; i < scene.op_count; ++i) {
        const wui_tk_scene_op *op = &scene.ops[i];
        if (op->kind == WUI_TK_OP_CIRCLE &&
            wui_tk_color_to_argb32(op->color0) == argb) {
            if (radii && count < WUI_TK_TAB_RIPPLE_SLOTS) {
                radii[count] = (int32_t)op->param0;
            }
            count++;
        }
    }
    wui_tk_scene_destroy(&scene);
    return count;
}

static void tabbar_overlapping_ripples_test(void) {
    struct fixture f;
    wui_tk_tabbar tabbar;
    wui_tk_tabbar_init(&tabbar);
    const wui_tk_tab_label tabs[] = {{.text = "One", .active = true}, {.text = "Two"}};
    wui_tk_tabbar_set_tabs(&tabbar, tabs, 2);
    show(&f, &tabbar.widget);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_rect2i tab;
    assert(wui_tk_tabbar_tab_rect(&tabbar, 0, &tab));
    wui_tk_vec2i body = wui_tk_vec2i_make(tab.x + 2, tab.y + tab.height / 2);

    /* A second press inside the first ripple starts another one instead of
       resetting it. Both stay visible until each reaches its own end. */
    pointer_at(&f, WUI_TK_POINTER_PRESS, body, 1000u);
    pointer_at(&f, WUI_TK_POINTER_RELEASE, body, 1040u);
    pointer_at(&f, WUI_TK_POINTER_PRESS, body, 1060u);

    (void)wui_tk_surface_tick(&f.surface, 1100u);
    int32_t radii[WUI_TK_TAB_RIPPLE_SLOTS] = {0};
    assert(ripple_circles(&f, 0x30ffffffu, radii) == 2);
    assert(radii[0] > radii[1]);

    (void)wui_tk_surface_tick(&f.surface, 1310u);
    assert(ripple_circles(&f, 0x30ffffffu, radii) == 1);

    (void)wui_tk_surface_tick(&f.surface, 1370u);
    assert(ripple_circles(&f, 0x30ffffffu, radii) == 0);
    teardown(&f);
}

static void tabbar_state_colors_need_state_rules_test(void) {
    struct fixture f;
    wui_tk_tabbar tabbar;
    wui_tk_tabbar_init(&tabbar);
    const wui_tk_tab_label tabs[] = {{.text = "One", .active = true}, {.text = "Two"}};
    wui_tk_tabbar_set_tabs(&tabbar, tabs, 2);
    show(&f, &tabbar.widget);
    /* A later .tab rule wins the pressed and hover lookups because the
       cascade does not rank pseudo-classes. */
    wui_tk_css_sheet app = {0};
    assert(wui_tk_css_parse(&app, WUI_TK_LIT(
        ".tab { background: #102030; } .tab:hover { background: #203040; }")) == WUI_TK_OK);
    wui_tk_surface_set_overlay_sheet(&f.surface, &app);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_rect2i tab;
    assert(wui_tk_tabbar_tab_rect(&tabbar, 0, &tab));
    wui_tk_vec2i body = wui_tk_vec2i_make(tab.x + 2, tab.y + tab.height / 2);
    pointer(&f, WUI_TK_POINTER_MOTION, body);
    pointer(&f, WUI_TK_POINTER_PRESS, body);
    assert_control_fill(&f, body, 0xFF45475Au);
    pointer(&f, WUI_TK_POINTER_RELEASE, body);
    teardown(&f);
    wui_tk_css_sheet_clear(&app);
}

int main(void) {
    modal_button_style_test();
    buttons_and_checkboxes_pointer_states_test();
    tabbar_auxiliary_press_test();
    tabbar_overlapping_ripples_test();
    tabbar_state_colors_need_state_rules_test();
    window_focus_loss_releases_keys_test();
    icon_action_removal_test();
    slider_range_test();
    slider_keyboard_test();
    slider_disabled_test();
    progress_value_test();
    spinner_test();
    icon_test();
    icon_click_test();
    icon_press_keeps_focus_test();
    wui_tk_ui_shutdown();
    printf("control widget tests passed\n");
    return 0;
}
