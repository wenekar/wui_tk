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

static void pointer(struct fixture *f, wui_tk_pointer_kind kind, wui_tk_vec2i pos) {
    wui_tk_ui_event event = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){ .kind = kind, .pos = pos }, 0);
    (void)wui_tk_surface_dispatch(&f->surface, &event);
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

static void icon_press_keeps_focus_test(void) {
    wui_tk_icon icon = {0};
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
    pointer(&f, WUI_TK_POINTER_PRESS, center);
    assert(wui_tk_surface_focused(&f.surface) == &other);
    pointer(&f, WUI_TK_POINTER_RELEASE, center);
    teardown(&f);
}

int main(void) {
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
