#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdint.h>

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

static bool scene_has_color(const wui_tk_scene *scene, uint32_t color) {
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        if (wui_tk_color_to_argb32(scene->ops[i].color0) == color) {
            return true;
        }
    }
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

static void box_hover_transition_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".panel { background: #202020; transition-duration: 100ms; }"
        ".panel:hover { background: #E0E0E0; }")) == WUI_TK_OK);

    wui_tk_box box = {0};
    wui_tk_box_init(&box);
    wui_tk_widget_set_style_identity(&box.widget, "panel", NULL, "box");
    wui_tk_widget_set_event_handler(&box.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&box.widget, wui_tk_vec2i_make(40, 20));

    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_set_root(&surface, &box.widget));
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 60));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_color(&scene, 0xFF202020u));

    wui_tk_ui_event motion = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_MOTION, .pos = { .x = 10, .y = 10 },
    }, 0u);
    wui_tk_surface_dispatch(&surface, &motion);
    wui_tk_surface_tick(&surface, 1000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    uint64_t deadline = wui_tk_surface_next_deadline(&surface);
    assert(deadline > 1000u && deadline < 1100u);
    int steps = 0;
    bool blended = false;
    while (deadline && deadline < 1100u) {
        wui_tk_surface_tick(&surface, deadline);
        assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
        uint32_t step = scene_top_color(&scene);
        if (step != 0xFF202020u && step != 0xFFE0E0E0u) {
            blended = true;
        }
        steps++;
        uint64_t next = wui_tk_surface_next_deadline(&surface);
        assert(!next || next > deadline);
        deadline = next;
    }
    assert(steps > 1);
    assert(blended);

    wui_tk_surface_tick(&surface, 1100u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_color(&scene, 0xFFE0E0E0u));
    assert(wui_tk_surface_next_deadline(&surface) == 0u);

    wui_tk_ui_event leave = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_LEAVE,
    }, 1200u);
    wui_tk_surface_dispatch(&surface, &leave);
    wui_tk_surface_tick(&surface, 1200u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    deadline = wui_tk_surface_next_deadline(&surface);
    assert(deadline > 1200u && deadline < 1300u);
    blended = false;
    while (deadline && deadline < 1300u) {
        wui_tk_surface_tick(&surface, deadline);
        assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
        uint32_t step = scene_top_color(&scene);
        if (step != 0xFF202020u && step != 0xFFE0E0E0u) {
            blended = true;
        }
        uint64_t next = wui_tk_surface_next_deadline(&surface);
        assert(!next || next > deadline);
        deadline = next;
    }
    assert(blended);
    wui_tk_surface_tick(&surface, 1300u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_color(&scene, 0xFF202020u));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&box.widget);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static void box_without_transition_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".plain { background: #202020; }"
        ".plain:hover { background: #E0E0E0; }")) == WUI_TK_OK);

    wui_tk_box box = {0};
    wui_tk_box_init(&box);
    wui_tk_widget_set_style_identity(&box.widget, "plain", NULL, "box");
    wui_tk_widget_set_event_handler(&box.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&box.widget, wui_tk_vec2i_make(40, 20));
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_set_root(&surface, &box.widget));
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(100, 60));

    wui_tk_ui_event motion = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_MOTION, .pos = { .x = 10, .y = 10 },
    }, 0u);
    wui_tk_surface_dispatch(&surface, &motion);
    wui_tk_surface_tick(&surface, 1000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_color(&scene, 0xFFE0E0E0u));
    assert(wui_tk_surface_next_deadline(&surface) == 0u);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&box.widget);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

int main(void) {
    box_hover_transition_test();
    box_without_transition_test();
    wui_tk_ui_shutdown();
    return 0;
}
