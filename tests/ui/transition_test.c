#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdint.h>

#include "ui_test_helpers.h"
#include "wui_tk/color.h"
#include "wui_tk/css.h"
#include "wui_tk/scene.h"
#include "wui_tk/view.h"

static bool quiet_event(
    wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata) {
    (void)widget;
    (void)event;
    (void)userdata;
    return false;
}

static uint32_t scene_top_color(const wui_tk_scene *scene) {
    uint32_t color = 0u;
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        uint32_t c = wui_tk_color_to_argb32(scene->ops[i].color0);
        if (c >> 24) {
            color = c;
        }
    }
    return color;
}

static int step_transition(
    wui_tk_surface *surface,
    wui_tk_scene *scene,
    uint64_t start_ms,
    uint64_t end_ms,
    bool *out_blended) {
    uint64_t deadline = wui_tk_surface_next_deadline(surface);
    assert(deadline > start_ms && deadline < end_ms);
    int steps = 0;
    bool blended = false;
    while (deadline && deadline < end_ms) {
        wui_tk_surface_tick(surface, deadline);
        assert(wui_tk_surface_build_scene(surface, scene) == WUI_TK_OK);
        uint32_t step = scene_top_color(scene);
        if (step != 0xFF202020u && step != 0xFFE0E0E0u) {
            blended = true;
        }
        steps++;
        uint64_t next = wui_tk_surface_next_deadline(surface);
        assert(!next || next > deadline);
        deadline = next;
    }
    *out_blended = blended;
    return steps;
}

static void box_hover_transition_test(void) {
    wui_tk_css_sheet sheet = {0};
    ui_test_parse_css(&sheet,
        ".panel { background: #202020; transition-duration: 100ms; }"
        ".panel:hover { background: #E0E0E0; }");

    wui_tk_box box = {0};
    wui_tk_box_init(&box);
    wui_tk_widget_set_style_identity(&box.widget, "panel", NULL, "box");
    wui_tk_widget_set_event_handler(&box.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&box.widget, wui_tk_vec2i_make(40, 20));

    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    ui_test_show(&surface, &box.widget, &sheet, wui_tk_vec2i_make(100, 60));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(ui_test_scene_has_color(&scene, 0xFF202020u));

    (void)ui_test_motion(&surface, 10, 10, 0u);
    wui_tk_surface_tick(&surface, 1000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    bool blended = false;
    assert(step_transition(&surface, &scene, 1000u, 1100u, &blended) > 1);
    assert(blended);

    wui_tk_surface_tick(&surface, 1100u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(ui_test_scene_has_color(&scene, 0xFFE0E0E0u));
    assert(wui_tk_surface_next_deadline(&surface) == 0u);

    (void)ui_test_leave(&surface, 1200u);
    wui_tk_surface_tick(&surface, 1200u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    (void)step_transition(&surface, &scene, 1200u, 1300u, &blended);
    assert(blended);
    wui_tk_surface_tick(&surface, 1300u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(ui_test_scene_has_color(&scene, 0xFF202020u));

    ui_test_finish(&surface, &box.widget, &sheet);
    wui_tk_scene_destroy(&scene);
}

static void box_without_transition_test(void) {
    wui_tk_css_sheet sheet = {0};
    ui_test_parse_css(&sheet,
        ".plain { background: #202020; }"
        ".plain:hover { background: #E0E0E0; }");

    wui_tk_box box = {0};
    wui_tk_box_init(&box);
    wui_tk_widget_set_style_identity(&box.widget, "plain", NULL, "box");
    wui_tk_widget_set_event_handler(&box.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&box.widget, wui_tk_vec2i_make(40, 20));
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    ui_test_show(&surface, &box.widget, &sheet, wui_tk_vec2i_make(100, 60));

    (void)ui_test_motion(&surface, 10, 10, 0u);
    wui_tk_surface_tick(&surface, 1000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(ui_test_scene_has_color(&scene, 0xFFE0E0E0u));
    assert(wui_tk_surface_next_deadline(&surface) == 0u);

    ui_test_finish(&surface, &box.widget, &sheet);
    wui_tk_scene_destroy(&scene);
}

int main(void) {
    box_hover_transition_test();
    box_without_transition_test();
    wui_tk_ui_shutdown();
    return 0;
}
