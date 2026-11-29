#include "wui_tk/grid.h"
#include "wui_tk/scene.h"

#include <assert.h>
#include <stdint.h>

static void image_op_makes_ink_test(void) {
    static const uint32_t pixel = 0xFFFFFFFFu;
    wui_tk_image_ref image = {
        .pixels = &pixel,
        .size = { 1, 1 },
    };
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_add_cpu_image_px(&scene, wui_tk_vec2i_make(12, 10), &image) == WUI_TK_OK);

    wui_tk_plan_span ink[4] = {0};
    wui_tk_rect2i grid = wui_tk_rect2i_make(0, 0, 40, 40);
    wui_tk_grid_plan_ui_ink(&scene, grid, 10, 3, ink);

    assert(ink[1].x0 == 12 && ink[1].x1 == 13);
    assert(wui_tk_plan_span_is_empty(ink[0]));
    assert(wui_tk_plan_span_is_empty(ink[2]));
    assert(wui_tk_plan_span_is_empty(ink[3]));
    wui_tk_scene_destroy(&scene);
}

static void blend_rect_and_clip_ink_test(void) {
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_push_clip_px(&scene, wui_tk_rect2i_make(5, 10, 10, 10)) == WUI_TK_OK);
    assert(wui_tk_scene_add_blend_rect_px(
               &scene, wui_tk_rect2i_make(0, 0, 30, 30),
               wui_tk_rgb(255, 0, 0), 128u) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_text_px(
               &scene, wui_tk_rect2i_make(2, 22, 16, 10),
               (wui_tk_grid_text_style){ .advance = 8, .cell_h = 10 },
               wui_tk_rgb(200, 200, 200), wui_tk_cstr("AB")) == WUI_TK_OK);

    wui_tk_plan_span ink[4] = {0};
    wui_tk_grid_plan_ui_ink(&scene, wui_tk_rect2i_make(0, 0, 40, 40), 10, 3, ink);
    assert(wui_tk_plan_span_is_empty(ink[0]));
    assert(ink[1].x0 == 5 && ink[1].x1 == 15);
    assert(ink[2].x0 <= 2 && ink[2].x1 >= 18);
    assert(ink[3].x0 <= 2 && ink[3].x1 >= 18);
    wui_tk_scene_destroy(&scene);
}

int main(void) {
    image_op_makes_ink_test();
    blend_rect_and_clip_ink_test();
    return 0;
}
