#include "wui_tk/grid.h"
#include "wui_tk/scene.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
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

/* A pixel-space text run marks the rows of its ink box, its bounds extended by the font size
 * on every side, because glyph ink such as descenders, a synthetic italic overhang, or text
 * in short bounds reaches past the bounds; a retained grid surface repaints those rows when
 * the grid rows under them change. */
static void text_run_ink_test(void) {
    wui_tk_scene scene = {0};
    const wui_tk_scene_text_style st = { .size_px = 12.0f, .color = wui_tk_rgb(255, 255, 255) };
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(40, 45, 8, 1),
                                        wui_tk_cstr("Hg"), &st) == WUI_TK_OK);

    /* The ink box spans x from 28 to 60 and y from 33 to 58, rows 3 to 5 of 10-pixel rows. */
    wui_tk_plan_span ink[10] = {0};
    wui_tk_grid_plan_ui_ink(&scene, wui_tk_rect2i_make(0, 0, 100, 90), 10, 9, ink);
    for (int r = 0; r < 10; r++) {
        if (r >= 3 && r <= 5) {
            assert(ink[r].x0 == 28 && ink[r].x1 == 60);
        } else {
            assert(wui_tk_plan_span_is_empty(ink[r]));
        }
    }
    wui_tk_scene_destroy(&scene);
}

static void nonfinite_and_shift_vote_guards_test(void) {
    /* Non-finite float rects are ignored without UB, and fractional x+w covers ceil(x+w). */
    wui_tk_scene scene = {0};
    wui_tk_scene_style st = {
        .color = wui_tk_rgba(255, 255, 255, 255),
        .blend = WUI_TK_BLEND_ALPHA,
        .xform = wui_tk_xform_identity(),
    };
    assert(wui_tk_scene_add_rect_f_px(
               &scene, wui_tk_rect2f_make(NAN, 0.0f, 10.0f, 10.0f), &st) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_f_px(
               &scene, wui_tk_rect2f_make(INFINITY, 0.0f, 10.0f, 10.0f), &st) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_f_px(
               &scene, wui_tk_rect2f_make(-1e30f, -1e30f, 1e30f, 1e30f), &st) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_f_px(
               &scene, wui_tk_rect2f_make(1.6f, 10.0f, 1.6f, 4.0f), &st) == WUI_TK_OK);
    /* Clear PIXEL_COORDS on these ops so op_ink_rect() exercises float-bounds clamping directly. */
    for (uint32_t i = 0u; i < scene.op_count; i++) {
        scene.ops[i].flags &= (uint16_t)~WUI_TK_OP_FLAG_PIXEL_COORDS;
    }

    wui_tk_plan_span ink[4] = {0};
    wui_tk_grid_plan_ui_ink(&scene, wui_tk_rect2i_make(0, 0, 40, 40), 10, 3, ink);
    /* x=1.6, w=1.6 -> [floor(1.6)=1, ceil(3.2)=4) on row 1. */
    assert(ink[1].x0 <= 1 && ink[1].x1 >= 4);

    /* Large negative grid coordinates must not overflow int32_t row calculations. */
    wui_tk_grid_plan_ui_ink(
        &scene, wui_tk_rect2i_make(INT32_MIN / 2, INT32_MIN / 2, 40, 40), 10, 3, ink);
    wui_tk_scene_destroy(&scene);

    /* Many repeated blank-like row keys must not drown out a real -1 scroll shift. */
    enum { NROWS = 48 };
    uint64_t old_keys[NROWS];
    uint64_t new_keys[NROWS];
    for (int i = 0; i < NROWS; i++) {
        old_keys[i] = 777u;
        new_keys[i] = 777u;
    }
    for (int i = 0; i < 8; i++) {
        old_keys[10 + i] = (uint64_t)(1000 + i);
        new_keys[9 + i] = (uint64_t)(1000 + i);
    }
    wui_tk_plan_span old_ui[NROWS + 1] = {0};
    wui_tk_plan_row row_ops[NROWS];
    wui_tk_plan_move moves[NROWS];
    wui_tk_plan_window windows[WUI_TK_GRID_PLAN_WINDOWS_MAX(NROWS)];
    wui_tk_damage no_ui = {0};
    wui_tk_plan_input in = {
        .canvas = { 80, NROWS * 10 },
        .grid = wui_tk_rect2i_make(0, 0, 80, NROWS * 10),
        .old_keys = old_keys,
        .new_keys = new_keys,
        .old_ui = old_ui,
        .ui_damage = &no_ui,
        .rows = NROWS,
        .ch = 10,
    };
    wui_tk_plan_output out = { .rows = row_ops, .moves = moves, .windows = windows };
    wui_tk_grid_plan_frame(&in, &out);
    assert(out.shift == -1);

    /* Committing 0 rows with NULL key/reach arrays must not invoke NULL memmove UB. */
    wui_tk_grid_surface surf;
    wui_tk_grid_surface_init(&surf);
    wui_tk_grid_surface_key skey = {0};
    wui_tk_plan_span margin = {0};
    assert(wui_tk_grid_surface_reserve(&surf, 0));
    wui_tk_grid_surface_commit(&surf, &skey, 0, NULL, &margin, NULL);
    assert(surf.valid && surf.rows == 0);
    wui_tk_grid_surface_release(&surf);
}

static void ui_bands_test(void) {
    wui_tk_damage damage = {
        .count = 2,
        .rects = { { -20, 0, 120, 800 }, { 100, 50, 1000, 10 } },
    };
    wui_tk_plan_span old_ui = {0};
    wui_tk_plan_input in = { .canvas = {1000, 800}, .old_ui = &old_ui, .ui_damage = &damage };
    wui_tk_plan_output out = {0};
    wui_tk_grid_plan_frame(&in, &out);
    assert(out.ui.count == 2 && out.damage.count == 2);
    assert(wui_tk_rect2i_eq(out.ui.rects[0], wui_tk_rect2i_make(0, 0, 100, 800)));
    assert(wui_tk_rect2i_eq(out.ui.rects[1], wui_tk_rect2i_make(100, 50, 900, 10)));
    assert(!wui_tk_damage_intersects(&out.damage, wui_tk_rect2i_make(100, 60, 900, 740)));

    /* Overlapping input requires a single paint for each pixel. */
    damage.rects[1].x = 99;
    wui_tk_grid_plan_frame(&in, &out);
    assert(out.ui.count == 1 && out.damage.count == 1);
    assert(wui_tk_rect2i_eq(out.ui.rects[0], wui_tk_rect2i_make(0, 0, 1000, 800)));
}

int main(void) {
    ui_bands_test();
    image_op_makes_ink_test();
    blend_rect_and_clip_ink_test();
    text_run_ink_test();
    nonfinite_and_shift_vote_guards_test();
    return 0;
}
