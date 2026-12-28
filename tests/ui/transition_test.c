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

static uint64_t blink_tick(wui_tk_widget *widget, uint64_t now_ms) {
    (void)widget;
    return now_ms < 1500u ? 1500u : 0u;
}

/* The last frame of a hover transition must not disarm the next caret blink. */
static void hover_preserves_tick_deadline_test(void) {
    static const wui_tk_widget_ops ops = { .name = "caret", .tick = blink_tick };
    wui_tk_widget caret;
    wui_tk_widget_init(&caret, &ops, NULL);
    wui_tk_widget_set_style_identity(&caret, "panel", NULL, "caret");
    wui_tk_widget_set_event_handler(&caret, quiet_event, NULL);

    wui_tk_css_sheet sheet = {0};
    ui_test_parse_css(&sheet,
        ".panel { background: #202020; transition-duration: 100ms; }"
        ".panel:hover { background: #E0E0E0; }");
    wui_tk_surface surface = {0};
    ui_test_show(&surface, &caret, &sheet, wui_tk_vec2i_make(100, 60));
    wui_tk_surface_tick(&surface, 1000u);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_surface_next_deadline(&surface) == 1500u);

    (void)ui_test_motion(&surface, 10, 10, 1000u);
    wui_tk_surface_prepare(&surface);
    uint64_t next = wui_tk_surface_next_deadline(&surface);
    assert(next > 1000u && next < 1100u);
    wui_tk_surface_tick(&surface, 1100u);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_surface_next_deadline(&surface) == 1500u);

    wui_tk_surface_tick(&surface, 1500u);
    assert(wui_tk_surface_next_deadline(&surface) == 0u);
    ui_test_finish(&surface, &caret, &sheet);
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

static void fast_hover_enter_leave_does_not_stick_test(void) {
    wui_tk_css_sheet sheet = {0};
    ui_test_parse_css(&sheet,
        ".sash { background: #00000000; transition-duration: 130ms; }"
        ".sash:hover { background: #61afef; }");

    wui_tk_box box = {0};
    wui_tk_box_init(&box);
    wui_tk_widget_set_style_identity(&box.widget, "sash", NULL, "box");
    wui_tk_widget_set_event_handler(&box.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&box.widget, wui_tk_vec2i_make(4, 100));
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    ui_test_show(&surface, &box.widget, &sheet, wui_tk_vec2i_make(100, 100));

    /* Settle initial animation with zero idle deadline. */
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_surface_tick(&surface, 1000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(wui_tk_surface_next_deadline(&surface) == 0u);

    /* Enter at t=1000ms (starts transition at progress=0 where cur == transparent),
     * then leave before the next tick; widget must not animate to the stale hover color. */
    (void)ui_test_motion(&surface, 2, 20, 1000u);
    wui_tk_surface_tick(&surface, 1000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    (void)ui_test_leave(&surface, 1002u);
    wui_tk_surface_tick(&surface, 1016u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_surface_tick(&surface, 1200u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(!ui_test_scene_has_color(&scene, 0xFF61AFEFu));
    assert(wui_tk_surface_next_deadline(&surface) == 0u);

    ui_test_finish(&surface, &box.widget, &sheet);
    wui_tk_scene_destroy(&scene);
}

static void hover_exit_transparent_preserves_rgb_test(void) {
    wui_tk_css_sheet sheet = {0};
    ui_test_parse_css(&sheet,
        ".row { background-color: transparent; transition-duration: 120ms; }"
        ".row:hover { background-color: #2f343e; }");

    wui_tk_box box = {0};
    wui_tk_box_init(&box);
    wui_tk_widget_set_style_identity(&box.widget, "row", NULL, "box");
    wui_tk_widget_set_event_handler(&box.widget, quiet_event, NULL);
    wui_tk_widget_set_fixed_size(&box.widget, wui_tk_vec2i_make(80, 24));
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    ui_test_show(&surface, &box.widget, &sheet, wui_tk_vec2i_make(100, 100));

    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_surface_tick(&surface, 1000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    /* Settle in hover state (#ff2f343e). */
    (void)ui_test_motion(&surface, 10, 10, 1010u);
    wui_tk_surface_tick(&surface, 1010u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_surface_tick(&surface, 1200u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(ui_test_scene_has_color(&scene, 0xFF2F343Eu));

    /* Leave and sample mid-fade: RGB must remain (47, 52, 62), never pulled toward black. */
    (void)ui_test_leave(&surface, 1210u);
    wui_tk_surface_tick(&surface, 1210u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_surface_tick(&surface, 1250u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(box.widget.style.bg_color.r == 0x2Fu);
    assert(box.widget.style.bg_color.g == 0x34u);
    assert(box.widget.style.bg_color.b == 0x3Eu);
    assert(box.widget.style.bg_color.a > 0u && box.widget.style.bg_color.a < 255u);

    /* Settle back to exact transparent. */
    wui_tk_surface_tick(&surface, 1400u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(box.widget.style.bg_color.a == 0u);
    assert(wui_tk_surface_next_deadline(&surface) == 0u);

    ui_test_finish(&surface, &box.widget, &sheet);
    wui_tk_scene_destroy(&scene);
}

int main(void) {
    box_hover_transition_test();
    hover_preserves_tick_deadline_test();
    box_without_transition_test();
    fast_hover_enter_leave_does_not_stick_test();
    hover_exit_transparent_preserves_rgb_test();
    wui_tk_ui_shutdown();
    return 0;
}
