#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "wui_tk/color.h"
#include "wui_tk/font.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

static void test_scene_failure_is_not_painted(void) {
    uint32_t pixels[4] = { 0xFF010203u, 0xFF010203u, 0xFF010203u, 0xFF010203u };
    wui_tk_scene s = {0};
    assert(wui_tk_scene_reset(&s, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_push_clip_px(&s, wui_tk_rect2i_make(0, 0, 2, 2)) == WUI_TK_OK);
    assert(!wui_tk_scene_is_valid(&s));
    wui_tk_render_scene_cpu_clipped(&s, NULL, NULL, pixels, 2, 2, 2, wui_tk_rect2i_make(0, 0, 0, 0));
    for (size_t i = 0; i < 4u; i++) {
        assert(pixels[i] == 0xFF010203u);
    }
    wui_tk_scene_destroy(&s);
}

static void test_rounded_rect_clipping_preserves_shape(void) {
    uint32_t clipped[10 * 10] = {0};
    uint32_t reference[20 * 20] = {0};
    wui_tk_scene s = {0};
    assert(wui_tk_scene_reset(&s, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rounded_rect_px(
        &s, wui_tk_rect2i_make(-3, -3, 10, 10),
        4, wui_tk_color_from_argb32(0xFFFFFFFFu)) == WUI_TK_OK);
    wui_tk_render_scene_cpu_clipped(&s, NULL, NULL, clipped, 10, 10, 10, wui_tk_rect2i_make(0, 0, 0, 0));
    assert(wui_tk_scene_reset(&s, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rounded_rect_px(
        &s, wui_tk_rect2i_make(2, 2, 10, 10),
        4, wui_tk_color_from_argb32(0xFFFFFFFFu)) == WUI_TK_OK);
    wui_tk_render_scene_cpu_clipped(&s, NULL, NULL, reference, 20, 20, 20, wui_tk_rect2i_make(0, 0, 0, 0));
    for (int y = 0; y < 7; y++) {
        for (int x = 0; x < 7; x++) {
            assert(clipped[y * 10 + x] == reference[(y + 5) * 20 + x + 5]);
        }
    }
    wui_tk_scene_destroy(&s);
}

static void test_node_draws_in_its_frame_under_the_clip(void) {
    static int node;
    wui_tk_scene s = {0};
    assert(wui_tk_scene_reset(&s, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
    wui_tk_rect2i all = wui_tk_rect2i_make(0, 0, 8, 8);
    wui_tk_rect2i clip = wui_tk_rect2i_make(2, 2, 2, 2);
    assert(wui_tk_scene_add_rect_px(&s, all, wui_tk_color_from_argb32(0xFF000000u)) == WUI_TK_OK);
    assert(wui_tk_scene_push_clip_px(&s, clip) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(&s, &node, wui_tk_rect2i_pos(clip)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(
        &s, wui_tk_rect2i_make(0, 0, 4, 4),
        wui_tk_color_from_argb32(0xFFFF0000u)) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&s) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&s) == WUI_TK_OK);
    uint32_t pixels[64] = {0};
    assert(wui_tk_scene_is_valid(&s));
    wui_tk_render_scene_cpu_clipped(&s, NULL, NULL, pixels, 8, 8, 8, wui_tk_rect2i_make(0, 0, 0, 0));
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            assert(pixels[y * 8 + x] ==
                   (x >= 2 && x < 4 && y >= 2 && y < 4 ? 0xFFFF0000u : 0xFF000000u));
        }
    }
    wui_tk_scene_destroy(&s);
}

int main(void) {
    test_scene_failure_is_not_painted();
    test_rounded_rect_clipping_preserves_shape();
    test_node_draws_in_its_frame_under_the_clip();
    printf("PASS: CSS clipping tests\n");
    return 0;
}
