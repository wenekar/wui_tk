#include "../../../src/ui/widgets_internal.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/accessibility.h"
#include "wui_tk/audit.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"
#include "../ui_test_helpers.h"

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

static void key_ev(
    struct fixture *f,
    wui_tk_ui_key code,
    uint32_t text,
    wui_tk_ui_key_action action,
    uint32_t mods) {
    wui_tk_ui_event event = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = code, .text = text, .action = action, .mods = mods }, 0);
    (void)wui_tk_surface_dispatch(&f->surface, &event);
}

static void key(struct fixture *f, wui_tk_ui_key code) {
    key_ev(f, code, 0u, WUI_TK_UI_KEY_PRESS, 0u);
}

static void lint(struct fixture *f) {
    ui_test_lint_scene(&f->surface, &f->root);
}

static void pointer_ev(
    struct fixture *f,
    wui_tk_pointer_kind kind,
    wui_tk_vec2i pos,
    uint32_t mods,
    uint64_t time_ms) {
    (void)ui_test_pointer_ex(
        &f->surface, kind, pos, WUI_TK_POINTER_BUTTON_PRIMARY, mods, 0u, time_ms);
}

static void pointer_at(struct fixture *f, wui_tk_pointer_kind kind, wui_tk_vec2i pos,
                       uint64_t time_ms) {
    pointer_ev(f, kind, pos, 0u, time_ms);
}

static void pointer(struct fixture *f, wui_tk_pointer_kind kind, wui_tk_vec2i pos) {
    pointer_ev(f, kind, pos, 0u, 0u);
}

static void init_tabbar(struct fixture *f, wui_tk_tabbar *tabbar) {
    wui_tk_tabbar_init(tabbar);
    static const wui_tk_tab_label tabs[] = {{.text = "One", .active = true}, {.text = "Two"}};
    wui_tk_tabbar_set_tabs(tabbar, tabs, 2);
    show(f, &tabbar->widget);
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
    struct fixture f;
    wui_tk_slider_init(&slider);
    wui_tk_slider_set_range(&slider, 0.0f, 1.0f);
    wui_tk_slider_set_step(&slider, 0.25f);
    show(&f, wui_tk_slider_widget(&slider));
    wui_tk_widget_set_disabled(wui_tk_slider_widget(&slider), true);
    assert(wui_tk_widget_is_disabled(wui_tk_slider_widget(&slider)));
    assert(!wui_tk_widget_is_focusable(wui_tk_slider_widget(&slider)));
    wui_tk_widget_focus(wui_tk_slider_widget(&slider));
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_slider_value(&slider) == 0.0f);
    wui_tk_slider_set_value(&slider, 0.5f);
    assert(wui_tk_slider_value(&slider) == 0.5f);
    wui_tk_widget_set_disabled(wui_tk_slider_widget(&slider), false);
    assert(!wui_tk_widget_is_disabled(wui_tk_slider_widget(&slider)));
    assert(wui_tk_widget_is_focusable(wui_tk_slider_widget(&slider)));
    lint(&f);
    teardown(&f);
}

static void progress_value_test(void) {
    wui_tk_progress progress = {0};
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
    key_ev(&f, WUI_TK_UI_KEY_CHAR, ' ', WUI_TK_UI_KEY_PRESS, 0u);
    key_ev(&f, WUI_TK_UI_KEY_ENTER, 0u, WUI_TK_UI_KEY_RELEASE, 0u);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFFD2D2D2u);

    key_ev(&f, WUI_TK_UI_KEY_CHAR, ' ', WUI_TK_UI_KEY_RELEASE, 0u);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_color_to_argb32(widget->style.bg_color) == 0xFFF3F3F3u);
    teardown(&f);
    wui_tk_css_sheet_clear(&theme);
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

static bool capture_preview_title(
    void *userdata, int32_t index, int32_t width, int32_t max_height, bool dragging,
    const char **title, const wui_tk_image_ref **image) {
    (void)userdata;
    (void)index;
    (void)width;
    (void)max_height;
    (void)dragging;
    *title = "Tab";
    *image = NULL;
    return true;
}

static void tab_preview_anchor_remeasure_test(void) {
    struct fixture f;
    wui_tk_tab_preview *preview = wui_tk_tab_preview_new(NULL);
    assert(preview);
    wui_tk_widget *widget = wui_tk_tab_preview_widget(preview);
    wui_tk_tab_preview_set_source(preview, &(wui_tk_tab_preview_source){
        .capture = capture_preview_title,
    });
    wui_tk_tab_preview_set_managed_anchor(preview, true);
    show(&f, widget);
    wui_tk_rect2i anchor = wui_tk_rect2i_make(0, 0, 80, 20);
    wui_tk_tab_preview_hover(preview, 0, anchor);
    (void)wui_tk_surface_tick(&f.surface, 1000u);
    (void)wui_tk_surface_tick(&f.surface, wui_tk_surface_next_deadline(&f.surface));
    wui_tk_surface_prepare(&f.surface);

    /* The parent remeasures with the same constraints after synchronizing the anchor. */
    wui_tk_constraints limits = { .max = wui_tk_surface_viewport(&f.surface) };
    wui_tk_vec2i shown = wui_tk_widget_measure(widget, limits);
    assert(shown.x > 0 && shown.y > 0);
    (void)wui_tk_surface_take_frame_request(&f.surface);
    assert(wui_tk_tab_preview_sync_anchor(preview, 0, f.root.bounds));
    assert(ui_test_vec_is(wui_tk_widget_measure(widget, limits), 0, 0));
    assert(!wui_tk_surface_frame_pending(&f.surface));
    assert(wui_tk_tab_preview_sync_anchor(preview, 0, anchor));
    assert(wui_tk_vec2i_eq(wui_tk_widget_measure(widget, limits), shown));
    assert(wui_tk_tab_preview_sync_anchor(preview, -1, (wui_tk_rect2i){0}));
    assert(ui_test_vec_is(wui_tk_widget_measure(widget, limits), 0, 0));
    teardown(&f);
}

static void tabbar_auxiliary_press_test(void) {
    struct fixture f;
    wui_tk_tabbar tabbar;
    init_tabbar(&f, &tabbar);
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
        assert(scene_has_color(&f, WUI_TK_OP_RECT, colors[i]));
        pointer(&f, WUI_TK_POINTER_RELEASE, center);
        assert(!scene_has_color(&f, WUI_TK_OP_RECT, colors[i]));
    }
    /* Under core.css, pressing a tab starts its ripple without changing its background color. */
    wui_tk_rect2i tab;
    assert(wui_tk_tabbar_tab_rect(&tabbar, 0, &tab));
    wui_tk_vec2i tab_body = wui_tk_vec2i_make(tab.x + 2, tab.y + tab.height / 2);
    assert(scene_has_color(&f, WUI_TK_OP_RECT, 0xFF45475Au));
    pointer_at(&f, WUI_TK_POINTER_PRESS, tab_body, 1000u);
    assert(scene_has_color(&f, WUI_TK_OP_RECT, 0xFF45475Au));
    assert(!scene_has_color(&f, WUI_TK_OP_RECT, 0xFF6C7086u));
    (void)wui_tk_surface_tick(&f.surface, 1050u);
    assert(ripple_circles(&f, 0x30ffffffu, NULL) == 1);
    pointer_at(&f, WUI_TK_POINTER_RELEASE, tab_body, 1060u);
    assert(scene_has_color(&f, WUI_TK_OP_RECT, 0xFF45475Au));

    /* An explicit .tab:active rule still colors a pressed tab and pairs its
       title with the selected-tab text color. */
    wui_tk_css_sheet pressed_sheet = {0};
    assert(wui_tk_css_parse(&pressed_sheet, WUI_TK_LIT(".tab:active { background: #6c7086; }"))
           == WUI_TK_OK);
    wui_tk_surface_set_overlay_sheet(&f.surface, &pressed_sheet);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_tabbar_tab_rect(&tabbar, 1, &tab));
    tab_body = wui_tk_vec2i_make(tab.x + 2, tab.y + tab.height / 2);
    pointer(&f, WUI_TK_POINTER_MOTION, tab_body);
    pointer(&f, WUI_TK_POINTER_PRESS, tab_body);
    assert(scene_has_color(&f, WUI_TK_OP_RECT, 0xFF6C7086u));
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
    assert(!scene_has_color(&f, WUI_TK_OP_RECT, 0xFF6C7086u));
    teardown(&f);
    wui_tk_css_sheet_clear(&pressed_sheet);
}

/* Returns twice the center of the points of every path that scene records inside box. The
 * doubled value is a whole number for a path centered on a whole or half pixel. */
static wui_tk_vec2f path_center_x2(const wui_tk_scene *scene, wui_tk_rect2i box) {
    wui_tk_vec2f min = {1e9f, 1e9f}, max = {-1e9f, -1e9f};
    for (uint32_t i = 0; i < scene->op_count; ++i) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind != WUI_TK_OP_PATH ||
            !wui_tk_rect2i_contains(box, wui_tk_rect2i_center(op->bounds_px))) {
            continue;
        }
        for (uint32_t j = 0; j < op->data_count; ++j) {
            wui_tk_vec2f p = wui_tk_xform_apply(
                scene->xforms[op->xform_slot], scene->points[op->data_offset + j]);
            min.x = fminf(min.x, p.x);
            min.y = fminf(min.y, p.y);
            max.x = fmaxf(max.x, p.x);
            max.y = fmaxf(max.y, p.y);
        }
    }
    assert(max.x > min.x && max.y > min.y);
    return (wui_tk_vec2f){min.x + max.x, min.y + max.y};
}

static bool has_center_x2(wui_tk_rect2i box, wui_tk_vec2f center) {
    return fabsf((float)(2 * box.x + box.width) - center.x) < 0.01f &&
           fabsf((float)(2 * box.y + box.height) - center.y) < 0.01f;
}

/* The close and new-tab icons share their center with the button that the pointer
 * highlights, and the close button shares its vertical center with the tab. */
static void tabbar_icons_are_centered_test(void) {
    static const float scales[] = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 3.0f};
    struct fixture f;
    wui_tk_tabbar tabbar;
    init_tabbar(&f, &tabbar);
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(1600, 300));
    wui_tk_scene scene = {0};
    for (int cell = 14; cell <= 24; ++cell) {
        for (size_t s = 0; s < sizeof(scales) / sizeof(scales[0]); ++s) {
            wui_tk_surface_set_scale(&f.surface, (wui_tk_css_scale_ctx){
                .dpi_scale = scales[s],
                .cell_w = roundf((float)cell * 0.5f * scales[s]),
                .cell_h = roundf((float)cell * scales[s]),
            });
            wui_tk_surface_prepare(&f.surface);
            wui_tk_rect2i tab, close, fresh;
            assert(wui_tk_tabbar_tab_rect(&tabbar, 0, &tab));
            assert(wui_tk_tabbar_close_rect(&tabbar, 0, &close));
            assert(wui_tk_tabbar_new_tab_rect(&tabbar, &fresh));
            assert(2 * tab.y + tab.height == 2 * close.y + close.height);
            assert(close.width == close.height);
            assert(((fresh.width ^ fresh.height) & 1) == 0);
            wui_tk_vec2i close_center = wui_tk_rect2i_center(close);
            pointer(&f, WUI_TK_POINTER_PRESS, close_center);
            assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
            assert(has_center_x2(close, path_center_x2(&scene, close)));
            assert(has_center_x2(fresh, path_center_x2(&scene, fresh)));
            bool highlighted = false;
            for (uint32_t i = 0; i < scene.op_count; ++i) {
                highlighted |= scene.ops[i].kind == WUI_TK_OP_RECT &&
                               wui_tk_rect2i_eq(scene.ops[i].bounds_px, close);
            }
            assert(highlighted);
            pointer(&f, WUI_TK_POINTER_RELEASE, close_center);
            pointer(&f, WUI_TK_POINTER_LEAVE, close_center);
        }
    }
    wui_tk_scene_destroy(&scene);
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
        key_ev(&f, WUI_TK_UI_KEY_CHAR, ' ', WUI_TK_UI_KEY_PRESS, 0u);
        assert((wui_tk_widget_style_pseudo(controls[i]) & WUI_TK_CSS_PSEUDO_ACTIVE) != 0u);
        wui_tk_ui_event blur = wui_tk_ui_event_window_focus(false, 0);
        (void)wui_tk_surface_dispatch(&f.surface, &blur);
        assert((wui_tk_widget_style_pseudo(controls[i]) & WUI_TK_CSS_PSEUDO_ACTIVE) == 0u);
        assert(wui_tk_surface_focused(&f.surface) == controls[i]);
    }
    teardown(&f);
}

static void tabbar_overlapping_ripples_test(void) {
    struct fixture f;
    wui_tk_tabbar tabbar;
    init_tabbar(&f, &tabbar);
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

static void tabbar_ripple_rounded_clip_and_lifecycle_test(void) {
    struct fixture f;
    wui_tk_tabbar tabbar;
    init_tabbar(&f, &tabbar);
    wui_tk_css_sheet app = {0};
    assert(wui_tk_css_parse(&app, WUI_TK_LIT(
        ".tab { border-radius: 6px; ripple-color: #ffffff30; ripple-duration: 200ms; }"))
           == WUI_TK_OK);
    wui_tk_surface_set_overlay_sheet(&f.surface, &app);
    wui_tk_surface_prepare(&f.surface);

    wui_tk_rect2i tab0 = {0};
    assert(wui_tk_tabbar_tab_rect(&tabbar, 0, &tab0));
    wui_tk_vec2i click_pos = wui_tk_vec2i_make(tab0.x + 12, tab0.y + tab0.height / 2);

    pointer_at(&f, WUI_TK_POINTER_PRESS, click_pos, 1000u);
    pointer_at(&f, WUI_TK_POINTER_RELEASE, click_pos, 1000u);

    /* At t == start_ms (radius 0), no empty rounded clip or circle op is emitted. */
    assert(wui_tk_surface_tick(&f.surface, 1000u));
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    for (uint32_t i = 0; i < scene.op_count; i++) {
        assert(scene.ops[i].kind != WUI_TK_OP_CIRCLE);
        if (scene.ops[i].kind == WUI_TK_OP_PUSH_CLIP) {
            assert(scene.ops[i].corner_radii[0] == 0.0f);
        }
    }

    /* Mid-ripple: circle is wrapped in a rounded clip matching the tab's corner radius. */
    assert(wui_tk_surface_tick(&f.surface, 1050u));
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    int32_t center_x_before = -1;
    bool saw_rounded_clip = false;
    for (uint32_t i = 1; i < scene.op_count; i++) {
        if (scene.ops[i].kind == WUI_TK_OP_CIRCLE) {
            const wui_tk_scene_op *clip = &scene.ops[i - 1];
            assert(clip->kind == WUI_TK_OP_PUSH_CLIP);
            assert(clip->corner_radii[0] == 6.0f && clip->corner_radii[3] == 6.0f);
            assert(wui_tk_rect2i_eq(clip->bounds_px, tab0));
            center_x_before = scene.ops[i].bounds_px.x + scene.ops[i].bounds_px.width / 2;
            saw_rounded_clip = true;
        }
    }
    assert(saw_rounded_clip);

    /* Inserting a tab before the rippled tab shifts the tab; the ripple follows it. */
    assert(wui_tk_tabbar_insert_tab(&tabbar, 0));
    static const wui_tk_tab_label three[] = {
        {.text = "Zero"}, {.text = "One", .active = true}, {.text = "Two"}
    };
    wui_tk_tabbar_set_tabs(&tabbar, three, 3);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_rect2i tab1 = {0};
    assert(wui_tk_tabbar_tab_rect(&tabbar, 1, &tab1));
    assert(tab1.x > tab0.x);
    assert(wui_tk_surface_tick(&f.surface, 1080u));
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    int32_t center_x_after = -1;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        if (scene.ops[i].kind == WUI_TK_OP_CIRCLE) {
            center_x_after = scene.ops[i].bounds_px.x + scene.ops[i].bounds_px.width / 2;
        }
    }
    assert(center_x_after == center_x_before + (tab1.x - tab0.x));

    /* Final expiry tick returns false but invalidates paint so the clearing frame draws. */
    (void)wui_tk_surface_take_frame_request(&f.surface);
    assert(!wui_tk_surface_tick(&f.surface, 1250u));
    assert(wui_tk_surface_take_frame_request(&f.surface));
    assert(ripple_circles(&f, 0x30ffffffu, NULL) == 0);

    /* Starting a drag clears active ripples on the dragged tab so they do not pop back. */
    wui_tk_rect2i cur0 = {0};
    assert(wui_tk_tabbar_tab_rect(&tabbar, 0, &cur0));
    wui_tk_vec2i start = wui_tk_vec2i_make(cur0.x + 8, cur0.y + cur0.height / 2);
    pointer_at(&f, WUI_TK_POINTER_PRESS, start, 2000u);
    assert(wui_tk_surface_tick(&f.surface, 2020u));
    assert(ripple_circles(&f, 0x30ffffffu, NULL) == 1);
    pointer_at(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(start.x + 20, start.y), 2030u);
    pointer_at(&f, WUI_TK_POINTER_RELEASE, wui_tk_vec2i_make(start.x + 20, start.y), 2040u);
    (void)wui_tk_surface_tick(&f.surface, 2050u);
    assert(ripple_circles(&f, 0x30ffffffu, NULL) == 0);

    wui_tk_scene_destroy(&scene);
    teardown(&f);
    wui_tk_css_sheet_clear(&app);
}

static void tabbar_state_colors_need_state_rules_test(void) {
    struct fixture f;
    wui_tk_tabbar tabbar;
    init_tabbar(&f, &tabbar);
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

struct mod_action_probe {
    int count;
    uint32_t last_kind;
    int32_t last_id;
    int32_t last_index;
    uint32_t last_modifiers;
};

static bool record_mod_action(
    wui_tk_widget *widget,
    const wui_tk_action *action,
    void *userdata) {
    (void)widget;
    struct mod_action_probe *p = userdata;
    p->count++;
    p->last_kind = action->kind;
    p->last_id = action->id;
    p->last_index = action->index;
    p->last_modifiers = action->modifiers;
    return true;
}

static void click_with_mods(
    struct fixture *f,
    wui_tk_vec2i pos,
    uint32_t mods) {
    pointer_ev(f, WUI_TK_POINTER_PRESS, pos, mods, 0u);
    pointer_ev(f, WUI_TK_POINTER_RELEASE, pos, mods, 0u);
}

static void show_mod_widget(
    struct fixture *f,
    wui_tk_widget *widget,
    struct mod_action_probe *probe) {
    *probe = (struct mod_action_probe){0};
    wui_tk_widget_set_action_handler(widget, record_mod_action, probe);
    show(f, widget);
    wui_tk_surface_prepare(&f->surface);
}

static void action_modifiers_test(void) {
    struct fixture f;
    struct mod_action_probe probe;

    /* Button: unmodified, Shift+click, Alt+click, and key activation with modifiers. */
    wui_tk_button btn = {0};
    wui_tk_button_init(&btn);
    assert(wui_tk_button_set_text(&btn, "Run") == WUI_TK_OK);
    wui_tk_button_set_action_id(&btn, 10);
    show_mod_widget(&f, &btn.widget, &probe);
    wui_tk_vec2i center = wui_tk_rect2i_center(btn.widget.bounds);
    click_with_mods(&f, center, 0u);
    assert(probe.count == 1 && probe.last_kind == WUI_TK_ACTION_ACTIVATE &&
           probe.last_id == 10 && probe.last_modifiers == 0u);
    click_with_mods(&f, center, WUI_TK_UI_MOD_SHIFT);
    assert(probe.count == 2 && probe.last_modifiers == WUI_TK_UI_MOD_SHIFT);
    click_with_mods(&f, center, WUI_TK_UI_MOD_ALT);
    assert(probe.count == 3 && probe.last_modifiers == WUI_TK_UI_MOD_ALT);
    key_ev(&f, WUI_TK_UI_KEY_ENTER, 0u, WUI_TK_UI_KEY_PRESS,
           WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SHIFT);
    assert(probe.count == 4 &&
           probe.last_modifiers == (WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SHIFT));
    teardown(&f);

    /* Toggle (checkbox): Shift+click and Alt+click. */
    wui_tk_toggle cb = {0};
    wui_tk_checkbox_init(&cb);
    assert(wui_tk_toggle_set_label(&cb, "Solo") == WUI_TK_OK);
    wui_tk_toggle_set_action_id(&cb, 11);
    show_mod_widget(&f, &cb.widget, &probe);
    center = wui_tk_rect2i_center(cb.widget.bounds);
    click_with_mods(&f, center, WUI_TK_UI_MOD_SHIFT);
    assert(probe.count == 1 && probe.last_kind == WUI_TK_ACTION_ACTIVATE &&
           probe.last_modifiers == WUI_TK_UI_MOD_SHIFT);
    click_with_mods(&f, center, WUI_TK_UI_MOD_ALT);
    assert(probe.count == 2 && probe.last_modifiers == WUI_TK_UI_MOD_ALT);
    teardown(&f);

    /* Icon and link label: Alt+click and Shift+click. */
    wui_tk_icon icon = {0};
    wui_tk_icon_init(&icon);
    assert(wui_tk_icon_set_label(&icon, "X") == WUI_TK_OK);
    wui_tk_icon_set_action_id(&icon, 12);
    show_mod_widget(&f, &icon.widget, &probe);
    click_with_mods(&f, wui_tk_rect2i_center(icon.widget.bounds), WUI_TK_UI_MOD_ALT);
    assert(probe.count == 1 && probe.last_modifiers == WUI_TK_UI_MOD_ALT);
    teardown(&f);

    wui_tk_label link = {0};
    wui_tk_label_init(&link);
    assert(wui_tk_label_set_text(&link, "Open") == WUI_TK_OK);
    assert(wui_tk_label_set_link(&link, "https://example.invalid") == WUI_TK_OK);
    wui_tk_label_set_action_id(&link, 13);
    show_mod_widget(&f, &link.widget, &probe);
    click_with_mods(&f, wui_tk_vec2i_make(
        link.widget.bounds.x + 4, wui_tk_rect2i_center(link.widget.bounds).y),
        WUI_TK_UI_MOD_SHIFT);
    assert(probe.count == 1 && probe.last_kind == WUI_TK_ACTION_ACTIVATE &&
           probe.last_modifiers == WUI_TK_UI_MOD_SHIFT);
    teardown(&f);

    /* List item click delivers modifiers on ACTIVATE. */
    wui_tk_list list = {0};
    wui_tk_list_init(&list);
    static const wui_tk_list_item items[] = {
        { .label = "Track A", .action = 100 },
        { .label = "Track B", .action = 101 },
    };
    assert(wui_tk_list_set_items(&list, items, 2) == WUI_TK_OK);
    show_mod_widget(&f, &list.widget, &probe);
    click_with_mods(&f, wui_tk_rect2i_center(wui_tk_list_item_rect(&list, 1)), WUI_TK_UI_MOD_SHIFT);
    assert(probe.last_kind == WUI_TK_ACTION_ACTIVATE && probe.last_id == 101 &&
           probe.last_index == 1 && probe.last_modifiers == WUI_TK_UI_MOD_SHIFT);
    teardown(&f);

    /* Tab bar click delivers Shift/Alt modifiers. */
    wui_tk_tabbar tabbar = {0};
    wui_tk_tabbar_init(&tabbar);
    static const wui_tk_tab_label tabs[] = {{ .text = "Edit", .active = true }, { .text = "Color" }};
    wui_tk_tabbar_set_tabs(&tabbar, tabs, 2);
    show_mod_widget(&f, &tabbar.widget, &probe);
    wui_tk_rect2i tab = {0};
    assert(wui_tk_tabbar_tab_rect(&tabbar, 1, &tab));
    click_with_mods(&f, wui_tk_vec2i_make(tab.x + 4, tab.y + tab.height / 2), WUI_TK_UI_MOD_ALT);
    assert(probe.last_kind == WUI_TK_ACTION_ACTIVATE && probe.last_index == 1 &&
           probe.last_modifiers == WUI_TK_UI_MOD_ALT);
    teardown(&f);
}

static bool capture_menu_activate_mods(
    wui_tk_widget *widget,
    const wui_tk_action *action,
    void *userdata) {
    (void)widget;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        *(uint32_t *)userdata = action->modifiers;
    }
    return true;
}

static void menu_activate_modifiers_test(void) {
    struct fixture f;
    wui_tk_menu menu = {0};
    wui_tk_menu_layer layer = {0};
    wui_tk_menu_init(&menu);
    wui_tk_menu_layer_init(&layer, &menu);
    uint32_t got_mods = 0u;
    wui_tk_menu_set_action_handler(&menu, capture_menu_activate_mods, &got_mods);
    const wui_tk_menu_item items[] = {
        { .label = "Cut", .action = 200 },
        { .label = "Copy", .action = 201 },
    };
    assert(wui_tk_menu_open(&menu, items, 2));
    show(&f, &layer.widget);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_rect2i row = wui_tk_list_item_rect(&menu.levels[0].list, 1);
    click_with_mods(&f, wui_tk_rect2i_center(row), WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_SHIFT);
    assert(got_mods == (WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_SHIFT));
    teardown(&f);
    wui_tk_menu_destroy(&menu);
}

static void spinner_css_sizing_test(void) {
    const wui_tk_constraints unb = wui_tk_constraints_unbounded();
    const wui_tk_constraints bounded = { .max = wui_tk_vec2i_make(200, 200) };
    const wui_tk_css_scale_ctx s1 = { .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f };
    const wui_tk_css_scale_ctx s2 = { .dpi_scale = 2.0f, .cell_w = 16.0f, .cell_h = 32.0f };
    const wui_tk_css_scale_ctx sf = {
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f, .font_size = 10.0f
    };

    struct fixture f;
    wui_tk_spinner spinner = {0};
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".small { width: 16px; height: 16px; }"
        ".only-w { width: 24px; } .only-h { height: 20px; }"
        ".by-font { font-size: 18px; padding: 2px; border-width: 1px; border-color: #ffffff; }"
        ".explicit { font-size: 12px; width: 24px; height: 24px; }"
        ".pct { width: 50%; } .clamped { width: 50px; max-width: 20px; }"
        ".rel-em { font-size: 2em; } .rel-pct { font-size: 150%; }")) == WUI_TK_OK);
    wui_tk_spinner_init(&spinner);
    show(&f, &spinner.widget);
    wui_tk_surface_set_scale(&f.surface, s1);
    wui_tk_surface_prepare(&f.surface);

    /* Default fallback uses cell_w * cell_span and cell_h * cell_span. */
    wui_tk_vec2i m = wui_tk_widget_measure(&spinner.widget, unb);
    assert(m.x == 8 && m.y == 16);
    wui_tk_spinner_set_cell_span(&spinner, 2);
    m = wui_tk_widget_measure(&spinner.widget, unb);
    assert(m.x == 16 && m.y == 32);
    wui_tk_spinner_set_cell_span(&spinner, 1);

    wui_tk_surface_set_sheet(&f.surface, &sheet);
    const struct {
        const char *cls;
        wui_tk_css_scale_ctx scale;
        wui_tk_constraints cons;
        int w, h;
        bool do_lint;
    } cases[] = {
        { "small", s1, unb, 16, 16, false },
        { "small", s2, unb, 32, 32, true },
        { "only-w", s1, unb, 24, 24, false },
        { "only-h", s1, unb, 20, 20, false },
        { "by-font", s1, unb, 24, 24, true },
        { "explicit", s1, unb, 24, 24, false },
        { "pct", sf, bounded, 100, 100, false },
        { "clamped", sf, unb, 20, 20, false },
        /* Relative font-size (em and %) resolves against the scale/parent font size. */
        { "rel-em", sf, unb, 20, 20, false },
        { "rel-pct", sf, unb, 15, 15, false },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        assert(wui_tk_widget_set_class(&spinner.widget, cases[i].cls) == WUI_TK_OK);
        wui_tk_surface_set_scale(&f.surface, cases[i].scale);
        wui_tk_surface_prepare(&f.surface);
        m = wui_tk_widget_measure(&spinner.widget, cases[i].cons);
        assert(m.x == cases[i].w && m.y == cases[i].h);
        if (cases[i].do_lint) {
            lint(&f);
        }
    }
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

static void scroll_action_modifiers_test(void) {
    /* Overflow container: scrollbar track press and Page Down deliver modifiers. */
    {
        wui_tk_surface surface = {0};
        wui_tk_surface_init(&surface, NULL, NULL);
        wui_tk_css_sheet sheet = {0};
        assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
            ".scroller { overflow-y: scroll; width: 120px; height: 80px; }"
            ".tall { width: 100px; height: 400px; }")) == WUI_TK_OK);
        wui_tk_surface_set_sheet(&surface, &sheet);
        wui_tk_widget *scroller = wui_tk_column_new(NULL);
        wui_tk_button *tall = wui_tk_button_new(scroller, "Tall");
        assert(scroller != NULL && tall != NULL);
        assert(wui_tk_widget_set_class(scroller, "scroller") == WUI_TK_OK);
        assert(wui_tk_widget_set_class(wui_tk_button_widget(tall), "tall") == WUI_TK_OK);
        struct mod_action_probe probe = {0};
        wui_tk_widget_set_action_handler(scroller, record_mod_action, &probe);
        assert(wui_tk_surface_set_root(&surface, scroller));
        wui_tk_surface_resize(&surface, wui_tk_vec2i_make(120, 80));
        wui_tk_surface_prepare(&surface);

        /* Track paging press below the thumb with Alt held. */
        wui_tk_rect2i sb = wui_tk_widget_bounds(scroller);
        wui_tk_ui_event press = wui_tk_ui_event_pointer(
            (wui_tk_pointer_event){
                .kind = WUI_TK_POINTER_PRESS,
                .pos = wui_tk_vec2i_make(sb.x + sb.width - 3, sb.y + sb.height - 6),
                .button = WUI_TK_POINTER_BUTTON_PRIMARY,
                .mods = WUI_TK_UI_MOD_ALT,
            },
            0u);
        assert(wui_tk_surface_dispatch(&surface, &press));
        assert(probe.count == 1 && probe.last_kind == WUI_TK_ACTION_SCROLL);
        assert(probe.last_modifiers == WUI_TK_UI_MOD_ALT);

        wui_tk_ui_event release = press;
        release.data.pointer.kind = WUI_TK_POINTER_RELEASE;
        (void)wui_tk_surface_dispatch(&surface, &release);

        /* Page Down key with Shift held delivers WUI_TK_UI_MOD_SHIFT. */
        wui_tk_surface_focus(&surface, wui_tk_button_widget(tall));
        wui_tk_ui_event pgdn = wui_tk_ui_event_key(
            (wui_tk_key_event){
                .key = WUI_TK_UI_KEY_PAGE_DOWN,
                .action = WUI_TK_UI_KEY_PRESS,
                .mods = WUI_TK_UI_MOD_SHIFT,
            },
            0u);
        assert(wui_tk_surface_dispatch(&surface, &pgdn));
        assert(probe.count == 2 && probe.last_kind == WUI_TK_ACTION_SCROLL);
        assert(probe.last_modifiers == WUI_TK_UI_MOD_SHIFT);

        wui_tk_surface_destroy(&surface);
        wui_tk_widget_destroy(scroller);
        wui_tk_css_sheet_clear(&sheet);
    }

    /* Scrollview with external metrics: scrollbar drag delivers modifiers in CHANGE. */
    {
        struct fixture f;
        wui_tk_scrollview sv = {0};
        wui_tk_scrollview_init(&sv);
        wui_tk_scrollview_set_scrollbar(&sv, true);
        wui_tk_scrollview_set_overlay(&sv, false);
        wui_tk_scrollview_set_metrics(&sv, (wui_tk_scroll_metrics){
            .history_lines = 200,
            .visible_lines = 20,
            .view_offset = 0,
        });
        struct mod_action_probe probe = {0};
        wui_tk_widget_set_action_handler(&sv.widget, record_mod_action, &probe);
        show(&f, &sv.widget);
        wui_tk_surface_prepare(&f.surface);
        wui_tk_rect2i b = sv.widget.bounds;
        wui_tk_ui_event press = wui_tk_ui_event_pointer(
            (wui_tk_pointer_event){
                .kind = WUI_TK_POINTER_PRESS,
                .pos = wui_tk_vec2i_make(b.x + b.width - 2, b.y + 8),
                .button = WUI_TK_POINTER_BUTTON_PRIMARY,
                .mods = WUI_TK_UI_MOD_ALT,
            },
            0u);
        assert(wui_tk_surface_dispatch(&f.surface, &press));
        assert(probe.count >= 1 && probe.last_kind == WUI_TK_ACTION_CHANGE);
        assert(probe.last_modifiers == WUI_TK_UI_MOD_ALT);
        teardown(&f);
    }
}

static const wui_tk_scene_op *find_first_image_op(const wui_tk_scene *scene) {
    for (uint32_t i = 0u; i < scene->op_count; ++i) {
        if (scene->ops[i].kind == WUI_TK_OP_IMAGE) {
            return &scene->ops[i];
        }
    }
    return NULL;
}

struct icon_source_probe {
    wui_tk_vec2i target_px;
    int calls;
    bool fail;
    uint32_t pixels[32 * 32];
};

static bool icon_source_image(void *userdata, wui_tk_vec2i target_px, wui_tk_image_ref *out_image) {
    struct icon_source_probe *probe = userdata;
    probe->calls++;
    probe->target_px = target_px;
    if (probe->fail) {
        return false;
    }
    assert(target_px.x > 0 && target_px.x <= 32 && target_px.y > 0 && target_px.y <= 32);
    *out_image = (wui_tk_image_ref){probe->pixels, target_px, 42u};
    return true;
}

static void icon_hidpi_test(void) {
    static uint32_t pixels16[16 * 16];
    static uint32_t pixels32[32 * 32];
    static uint32_t pixels_wide[32 * 16];
    for (size_t i = 0; i < sizeof(pixels16) / sizeof(pixels16[0]); ++i) {
        pixels16[i] = 0xFF61AFEFu;
    }
    for (size_t i = 0; i < sizeof(pixels32) / sizeof(pixels32[0]); ++i) {
        pixels32[i] = 0xFF98C379u;
    }
    for (size_t i = 0; i < sizeof(pixels_wide) / sizeof(pixels_wide[0]); ++i) {
        pixels_wide[i] = 0xFFE5C07Bu;
    }

    const wui_tk_constraints unb = wui_tk_constraints_unbounded();
    const wui_tk_image_ref img16 = { pixels16, wui_tk_vec2i_make(16, 16), 1u };
    const wui_tk_image_ref img32 = { pixels32, wui_tk_vec2i_make(32, 32), 2u };
    const wui_tk_image_ref img_wide = { pixels_wide, wui_tk_vec2i_make(32, 16), 3u };
    const float scales[3] = { 1.0f, 1.5f, 2.0f };
    const int32_t expect_px[3] = { 16, 24, 32 };

    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".fixed-icon { width: 16px; height: 16px; }")) == WUI_TK_OK);

    /* Unstyled icon scales natural image size by dpi_scale and paints linearly when resized. */
    struct fixture f;
    wui_tk_widget *host = wui_tk_row_new(NULL);
    assert(host != NULL);
    wui_tk_icon icon = {0};
    wui_tk_icon_init(&icon);
    assert(wui_tk_widget_add_child(host, wui_tk_icon_widget(&icon)));
    wui_tk_icon_set_image(&icon, &img16);
    show(&f, host);
    wui_tk_scene scene = {0};
    for (size_t s = 0; s < 3u; ++s) {
        wui_tk_surface_set_scale(&f.surface, (wui_tk_css_scale_ctx){
            .dpi_scale = scales[s],
            .cell_w = 8.0f * scales[s],
            .cell_h = 16.0f * scales[s],
        });
        wui_tk_surface_prepare(&f.surface);
        wui_tk_vec2i m = wui_tk_widget_measure(wui_tk_icon_widget(&icon), unb);
        assert(m.x == expect_px[s] && m.y == expect_px[s]);
        assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
        const wui_tk_scene_op *op = find_first_image_op(&scene);
        assert(op != NULL);
        assert(op->bounds_px.width == expect_px[s] && op->bounds_px.height == expect_px[s]);
        bool expect_linear = (expect_px[s] != 16);
        assert(((op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) != 0u) == expect_linear);
    }

    struct icon_source_probe probe = {0};
    wui_tk_icon_set_image_source(&icon, wui_tk_vec2i_make(16, 8), icon_source_image, &probe);
    assert(wui_tk_icon_has_image(&icon));
    for (size_t s = 0; s < 3u; ++s) {
        wui_tk_surface_set_scale(&f.surface, (wui_tk_css_scale_ctx){
            .dpi_scale = scales[s], .cell_w = 8.0f * scales[s], .cell_h = 16.0f * scales[s],
        });
        wui_tk_surface_prepare(&f.surface);
        wui_tk_vec2i m = wui_tk_widget_measure(wui_tk_icon_widget(&icon), unb);
        assert(m.x == expect_px[s] && m.y == expect_px[s] / 2);
        assert(probe.calls == 0);
        assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
        assert(probe.calls == 1 && probe.target_px.x == m.x && probe.target_px.y == m.y);
        const wui_tk_scene_op *op = find_first_image_op(&scene);
        assert(op && op->bounds_px.width == m.x && op->bounds_px.height == m.y);
        assert((op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) == 0u);
        const wui_tk_image_ref *image = wui_tk_scene_op_cpu_image(&scene, op);
        assert(image && image->pixels == probe.pixels && image->gen == 42u);
        probe.calls = 0;
    }

    /* Fit a 12x6 logical source into the 16x16 CSS box at 2x. */
    wui_tk_surface_set_sheet(&f.surface, &sheet);
    assert(wui_tk_widget_set_class(wui_tk_icon_widget(&icon), "fixed-icon") == WUI_TK_OK);
    wui_tk_icon_set_image_source(&icon, wui_tk_vec2i_make(12, 6), icon_source_image, &probe);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    assert(probe.calls == 1 && probe.target_px.x == 32 && probe.target_px.y == 16);
    const wui_tk_scene_op *fitted = find_first_image_op(&scene);
    assert(fitted && fitted->bounds_px.y == icon.widget.bounds.y + 8);
    assert((fitted->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) == 0u);

    probe.fail = true;
    wui_tk_widget_invalidate(&icon.widget);
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    assert(probe.calls == 2 && !find_first_image_op(&scene));
    assert(wui_tk_icon_has_image(&icon));

    /* Explicit CSS size renders a 32x32 @2x bitmap 1:1 at 2.0x without linear filtering. */
    wui_tk_icon_set_image(&icon, &img32);
    wui_tk_surface_set_scale(&f.surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 2.0f, .cell_w = 16.0f, .cell_h = 32.0f,
    });
    wui_tk_surface_prepare(&f.surface);
    wui_tk_vec2i m = wui_tk_widget_measure(wui_tk_icon_widget(&icon), unb);
    assert(m.x == 32 && m.y == 32);
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    const wui_tk_scene_op *op = find_first_image_op(&scene);
    assert(op != NULL && op->bounds_px.width == 32 && op->bounds_px.height == 32);
    assert((op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) == 0u);

    assert(probe.calls == 2);
    wui_tk_icon_set_image_source(&icon, wui_tk_vec2i_make(16, 8), icon_source_image, &probe);
    wui_tk_icon_set_image(&icon, NULL);
    assert(!wui_tk_icon_has_image(&icon));

    /* Non-square 32x16 image inside 32x32 CSS box centers vertically without stretching. */
    wui_tk_icon_set_image(&icon, &img_wide);
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    op = find_first_image_op(&scene);
    assert(op != NULL);
    assert(op->bounds_px.width == 32 && op->bounds_px.height == 16);
    assert(op->bounds_px.y == wui_tk_icon_widget(&icon)->bounds.y + 8);
    assert((op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) == 0u);

    /* An explicit device size keeps a 32x32 bitmap at 1:1 without a CSS size. */
    assert(wui_tk_widget_set_class(wui_tk_icon_widget(&icon), "") == WUI_TK_OK);
    wui_tk_icon_set_image(&icon, &img32);
    wui_tk_widget_set_fixed_size_px(wui_tk_icon_widget(&icon), wui_tk_vec2i_make(32, 32));
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
    op = find_first_image_op(&scene);
    assert(op != NULL && op->bounds_px.width == 32 && op->bounds_px.height == 32);
    assert((op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) == 0u);

    wui_tk_scene_destroy(&scene);
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

struct switch_toggle_probe {
    int count;
    bool last_checked;
};

static void record_switch_toggle(wui_tk_toggle *toggle, bool checked, void *userdata) {
    (void)toggle;
    struct switch_toggle_probe *probe = (struct switch_toggle_probe *)userdata;
    probe->count++;
    probe->last_checked = checked;
}

static void switch_on_toggle_test(void) {
    wui_tk_widget *root = wui_tk_row_new(NULL);
    wui_tk_toggle *sw = wui_tk_toggle_new(root, WUI_TK_TOGGLE_SWITCH, "Minimap", true);
    wui_tk_toggle *radio = wui_tk_toggle_new(root, WUI_TK_TOGGLE_RADIO, "Mode", false);
    assert(root != NULL && sw != NULL && radio != NULL);

    struct switch_toggle_probe probe = {0};
    wui_tk_checkbox_on_toggle(sw, record_switch_toggle, &probe);
    wui_tk_checkbox_on_toggle(radio, record_switch_toggle, &probe);

    struct fixture f;
    show(&f, root);
    wui_tk_rect2i sb = wui_tk_widget_bounds(wui_tk_toggle_widget(sw));
    wui_tk_vec2i center = wui_tk_vec2i_make(sb.x + sb.width / 2, sb.y + sb.height / 2);

    /* Clicking a switch invokes the callback registered via wui_tk_checkbox_on_toggle(). */
    pointer_at(&f, WUI_TK_POINTER_PRESS, center, 0u);
    pointer_at(&f, WUI_TK_POINTER_RELEASE, center, 0u);
    assert(probe.count == 1 && !probe.last_checked);
    assert(!wui_tk_toggle_is_checked(sw));

    /* Pressing Space toggles it back on and invokes the callback with true. */
    wui_tk_surface_focus(&f.surface, wui_tk_toggle_widget(sw));
    wui_tk_ui_event space = wui_tk_ui_event_key(
        (wui_tk_key_event){
            .key = WUI_TK_UI_KEY_CHAR,
            .text = ' ',
            .action = WUI_TK_UI_KEY_PRESS,
        },
        0u);
    assert(wui_tk_surface_dispatch(&f.surface, &space));
    assert(probe.count == 2 && probe.last_checked);
    assert(wui_tk_toggle_is_checked(sw));

    /* Radio toggles still ignore wui_tk_checkbox_on_toggle(). */
    wui_tk_rect2i rb = wui_tk_widget_bounds(wui_tk_toggle_widget(radio));
    wui_tk_vec2i rcenter = wui_tk_vec2i_make(rb.x + rb.width / 2, rb.y + rb.height / 2);
    pointer_at(&f, WUI_TK_POINTER_PRESS, rcenter, 0u);
    pointer_at(&f, WUI_TK_POINTER_RELEASE, rcenter, 0u);
    assert(probe.count == 2);

    /* Passing NULL clears the switch toggle callback. */
    wui_tk_checkbox_on_toggle(sw, NULL, NULL);
    wui_tk_surface_focus(&f.surface, wui_tk_toggle_widget(sw));
    assert(wui_tk_surface_dispatch(&f.surface, &space));
    assert(probe.count == 2 && !wui_tk_toggle_is_checked(sw));

    teardown(&f);
}

static void controls_ub_and_edge_guards_test(void) {
    /* Progress rejects non-finite values and advances huge timestamps in O(1). */
    {
        struct fixture f;
        wui_tk_progress p = {0};
        wui_tk_progress_init(&p);
        show(&f, &p.widget);
        wui_tk_progress_set_value(&p, 0.5f);
        assert(fabsf(wui_tk_progress_value(&p) - 0.5f) < 1e-6f);
        wui_tk_progress_set_value(&p, NAN);
        assert(isfinite(wui_tk_progress_value(&p)));
        assert(wui_tk_progress_value(&p) >= 0.0f && wui_tk_progress_value(&p) <= 1.0f);
        wui_tk_progress_set_value(&p, INFINITY);
        assert(isfinite(wui_tk_progress_value(&p)));
        wui_tk_progress_set_value(&p, -INFINITY);
        assert(isfinite(wui_tk_progress_value(&p)));
        wui_tk_progress_set_indeterminate(&p, true);
        (void)wui_tk_surface_tick(&f.surface, 100u);
        (void)wui_tk_surface_tick(&f.surface, 1000000000000ull);
        (void)wui_tk_surface_tick(&f.surface, UINT64_MAX);
        teardown(&f);
    }

    /* Slider rejects non-finite range, step, and value inputs without UB. */
    {
        wui_tk_slider s = {0};
        wui_tk_slider_init(&s);
        wui_tk_slider_set_range(&s, 0.0f, 10.0f);
        wui_tk_slider_set_value(&s, 4.0f);
        wui_tk_slider_set_range(&s, NAN, 10.0f);
        wui_tk_slider_set_range(&s, 0.0f, INFINITY);
        wui_tk_slider_set_step(&s, NAN);
        wui_tk_slider_set_step(&s, INFINITY);
        wui_tk_slider_set_value(&s, NAN);
        wui_tk_slider_set_value(&s, INFINITY);
        wui_tk_slider_set_value(&s, -INFINITY);
        assert(isfinite(wui_tk_slider_min(&s)) && isfinite(wui_tk_slider_max(&s)));
        assert(isfinite(wui_tk_slider_value(&s)));
        assert(wui_tk_slider_value(&s) >= wui_tk_slider_min(&s) &&
               wui_tk_slider_value(&s) <= wui_tk_slider_max(&s));
        wui_tk_widget_destroy(&s.widget);
    }

    /* Spinner advances huge timestamps in O(1) without looping or UB. */
    {
        struct fixture f;
        wui_tk_spinner sp = {0};
        wui_tk_spinner_init(&sp);
        wui_tk_spinner_set_running(&sp, true);
        show(&f, &sp.widget);
        (void)wui_tk_surface_tick(&f.surface, 100u);
        (void)wui_tk_surface_tick(&f.surface, 1000000000000ull);
        (void)wui_tk_surface_tick(&f.surface, UINT64_MAX);
        teardown(&f);
    }

    /* Icon accessibility invoke runs when enabled and is rejected when disabled. */
    {
        struct fixture f;
        wui_tk_icon icon = {0};
        wui_tk_icon_init(&icon);
        assert(wui_tk_icon_set_label(&icon, "Run") == WUI_TK_OK);
        wui_tk_icon_set_action_id(&icon, 77);
        struct mod_action_probe probe = {0};
        show_mod_widget(&f, &icon.widget, &probe);
        wui_tk_accessibility_action_request req = {
            .node_id = wui_tk_widget_accessibility_id(&icon.widget),
            .action = WUI_TK_ACCESSIBILITY_ACTION_INVOKE,
        };
        assert(wui_tk_accessibility_dispatch_action(&icon.widget, &req));
        assert(probe.count == 1 && probe.last_kind == WUI_TK_ACTION_ACTIVATE && probe.last_id == 77);
        wui_tk_widget_set_disabled(&icon.widget, true);
        assert(!wui_tk_accessibility_dispatch_action(&icon.widget, &req));
        assert(probe.count == 1);
        teardown(&f);
    }

    /* Tabbar tolerates tiny viewport width and huge CSS height without signed overflow. */
    {
        struct fixture f;
        wui_tk_tabbar tabbar = {0};
        init_tabbar(&f, &tabbar);
        wui_tk_css_sheet sheet = {0};
        assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".tabbar { height: 100000000px; }")) == WUI_TK_OK);
        wui_tk_surface_set_overlay_sheet(&f.surface, &sheet);
        wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(1, 1));
        wui_tk_surface_prepare(&f.surface);
        wui_tk_scene scene = {0};
        assert(wui_tk_surface_build_scene(&f.surface, &scene) == WUI_TK_OK);
        wui_tk_scene_destroy(&scene);
        teardown(&f);
        wui_tk_css_sheet_clear(&sheet);
    }
}

int main(void) {
    modal_button_style_test();
    buttons_and_checkboxes_pointer_states_test();
    tab_preview_anchor_remeasure_test();
    tabbar_auxiliary_press_test();
    tabbar_icons_are_centered_test();
    tabbar_overlapping_ripples_test();
    tabbar_ripple_rounded_clip_and_lifecycle_test();
    tabbar_state_colors_need_state_rules_test();
    window_focus_loss_releases_keys_test();
    icon_action_removal_test();
    slider_range_test();
    slider_keyboard_test();
    slider_disabled_test();
    progress_value_test();
    spinner_test();
    spinner_css_sizing_test();
    action_modifiers_test();
    menu_activate_modifiers_test();
    scroll_action_modifiers_test();
    icon_test();
    icon_hidpi_test();
    icon_click_test();
    icon_press_keeps_focus_test();
    switch_on_toggle_test();
    controls_ub_and_edge_guards_test();
    wui_tk_ui_shutdown();
    printf("control widget tests passed\n");
    return 0;
}
