/* Offscreen Vulkan tests for unified grid ubershader batching, blank-space glyph skipping,
 * dual-source vs single-output fallback pixel parity, and steady-state build reuse. */

#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "font/internal/cell_resolver.h"
#include "render/gpu/grid_build.h"
#include "render/gpu/vulkan/internal.h"
#include "wui_tk/css.h"
#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/widgets.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP 77

static const char TEST_CSS[] =
    ".root { background: #141820; padding: 12px; gap: 8px; align-items: stretch; }"
    ".card { padding: 8px 12px; background: #1e2636; border-color: #3a4c6e;"
    " border-width: 1px; border-radius: 8px; }"
    ".card-label { color: #e6ecf5; }"
    ".scroll { width: grow; height: grow; }"
    ".scroll-content { width: grow; align-items: stretch; gap: 8px; }";

static uint32_t count_non_zero_diffs(
    const uint32_t *a, const uint32_t *b, size_t n, uint32_t *out_max_ch) {
    uint32_t diff_px = 0u;
    uint32_t max_ch = 0u;
    for (size_t i = 0u; i < n; i++) {
        if (a[i] == b[i]) {
            continue;
        }
        diff_px++;
        for (int shift = 0; shift < 32; shift += 8) {
            int ca = (int)((a[i] >> shift) & 0xFFu);
            int cb = (int)((b[i] >> shift) & 0xFFu);
            uint32_t d = (uint32_t)(ca > cb ? ca - cb : cb - ca);
            if (d > max_ch) {
                max_ch = d;
            }
        }
    }
    if (out_max_ch) {
        *out_max_ch = max_ch;
    }
    return diff_px;
}

static uint32_t px_at(const uint32_t *buf, int32_t w, int32_t x, int32_t y) {
    return buf[(size_t)y * (size_t)w + (size_t)x];
}

static void assert_px_near(
    uint32_t got, uint8_t exp_r, uint8_t exp_g, uint8_t exp_b, uint8_t exp_a, int tol) {
    int a = (int)((got >> 24) & 0xFFu);
    int r = (int)((got >> 16) & 0xFFu);
    int g = (int)((got >> 8) & 0xFFu);
    int b = (int)(got & 0xFFu);
    assert(abs(a - (int)exp_a) <= tol);
    assert(abs(r - (int)exp_r) <= tol);
    assert(abs(g - (int)exp_g) <= tol);
    assert(abs(b - (int)exp_b) <= tol);
}

static void assert_rect_all_eq(
    const uint32_t *buf, int32_t w, int32_t x0, int32_t y0, int32_t rw, int32_t rh,
    uint32_t expected) {
    for (int32_t y = y0; y < y0 + rh; y++) {
        for (int32_t x = x0; x < x0 + rw; x++) {
            assert(px_at(buf, w, x, y) == expected);
        }
    }
}

static bool rect_has_eq(
    const uint32_t *buf, int32_t w, int32_t x0, int32_t y0, int32_t rw, int32_t rh,
    uint32_t target) {
    for (int32_t y = y0; y < y0 + rh; y++) {
        for (int32_t x = x0; x < x0 + rw; x++) {
            if (px_at(buf, w, x, y) == target) {
                return true;
            }
        }
    }
    return false;
}

static bool rect_has_bright_ink(
    const uint32_t *buf, int32_t w, int32_t x0, int32_t y0, int32_t rw, int32_t rh,
    uint8_t min_ch) {
    for (int32_t y = y0; y < y0 + rh; y++) {
        for (int32_t x = x0; x < x0 + rw; x++) {
            uint32_t px = px_at(buf, w, x, y);
            uint8_t r = (uint8_t)((px >> 16) & 0xFFu);
            uint8_t g = (uint8_t)((px >> 8) & 0xFFu);
            uint8_t b = (uint8_t)(px & 0xFFu);
            if (r >= min_ch || g >= min_ch || b >= min_ch) {
                return true;
            }
        }
    }
    return false;
}

static void render_both_paths(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_grid_frame *frame, wui_tk_vec2i size,
    uint32_t *out_dual, uint32_t *out_fallback,
    wui_tk_vk_grid_stats *out_dual_stats, wui_tk_vk_grid_stats *out_fb_stats) {
    const size_t bytes = (size_t)size.x * (size_t)size.y * 4u;

    ctx->test_disable_dual_src = false;
    assert(wui_tk_gpu_grid_render_offscreen(ctx, frame, size, out_dual, bytes) == WUI_TK_OK);
    wui_tk_vk_grid_last_stats(ctx, out_dual_stats);

    ctx->test_disable_dual_src = true;
    assert(wui_tk_gpu_grid_render_offscreen(ctx, frame, size, out_fallback, bytes) == WUI_TK_OK);
    wui_tk_vk_grid_last_stats(ctx, out_fb_stats);

    ctx->test_disable_dual_src = false;
}

static void paint_widget_tree(
    wui_tk_font_session *fonts, wui_tk_widget *root, int32_t w, int32_t h,
    wui_tk_scene *out_scene) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_init_default(&sheet) == WUI_TK_OK);
    wui_tk_css_sheet theme = {0};
    assert(wui_tk_css_from_palette(&theme, NULL, NULL) == WUI_TK_OK);
    assert(wui_tk_css_sheet_append(&sheet, &theme) == WUI_TK_OK);
    wui_tk_css_sheet_destroy(&theme);
    assert(wui_tk_css_parse(&sheet, wui_tk_cstr(TEST_CSS)) == WUI_TK_OK);

    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(fonts, NULL);
    assert(fi);
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);

    wui_tk_surface surface = {0};
    wui_tk_surface_host sh = {0};
    wui_tk_surface_init(&surface, &sh, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = (float)m->cell_w,
        .cell_h = (float)m->cell_h,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(w, h));
    *out_scene = (wui_tk_scene){0};
    assert(wui_tk_surface_build_scene(&surface, out_scene) == WUI_TK_OK);

    wui_tk_surface_destroy(&surface);
    wui_tk_css_sheet_destroy(&sheet);
}

static wui_tk_widget *build_cards_tree(int count, bool with_labels) {
    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(root);
    wui_tk_widget_set_class(root, "root");
    for (int i = 0; i < count; i++) {
        wui_tk_widget *card = wui_tk_column_new(root);
        assert(card);
        wui_tk_widget_set_class(card, "card");
        if (with_labels) {
            char buf[64];
            snprintf(buf, sizeof(buf), "Card %d   with   spaces and label", i + 1);
            wui_tk_label *lbl = wui_tk_label_new(card, buf);
            assert(lbl);
            wui_tk_widget_set_class(wui_tk_label_widget(lbl), "card-label");
        }
    }
    return root;
}

static void test_blank_space_skipping(wui_tk_gpu_context *ctx, wui_tk_font_session *fonts) {
    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(fonts, NULL);
    assert(fi);
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);

    /* 1. All-space text emits zero glyph instances and stages zero atlas tiles. */
    wui_tk_scene spaces_only = {0};
    assert(wui_tk_scene_add_grid_text_px(
               &spaces_only, wui_tk_rect2i_make(8, 8, 120, m->cell_h),
               (wui_tk_grid_text_style){ .advance = m->cell_w, .cell_h = m->cell_h },
               wui_tk_rgba(255, 255, 255, 255), wui_tk_cstr("     ")) == WUI_TK_OK);
    wui_tk_scene_text_style space_st = {
        .size_px = 14.0f,
        .color = wui_tk_rgba(255, 255, 255, 255),
    };
    assert(wui_tk_scene_add_text_run_px(
               &spaces_only, wui_tk_rect2i_make(8, 32, 120, 20),
               wui_tk_cstr("     "), &space_st) == WUI_TK_OK);

    struct wui_tk_gpu_build b = {0};
    assert(wui_tk_gpu_build_init(&b));
    wui_tk_gpu_grid_frame space_frame = {
        .fonts = fonts,
        .ui = &spaces_only,
        .base = 0xFF141820u,
    };
    assert(wui_tk_gpu_build_frame(&b, &space_frame, wui_tk_vec2i_make(200, 80)));
    assert(b.streams[WUI_TK_GPU_ST_UI].n == 0u);
    assert(b.streams[WUI_TK_GPU_ST_SUBPX].n == 0u);
    assert(b.atlas.n_uploads == 0u);
    assert(b.n_cmds == 0u);
    wui_tk_gpu_build_commit(&b);

    /* 2. Monospace GRID_TEXT "A   B   C" skips blank spaces: 3 instances and 3 uploads. */
    wui_tk_scene grid_abc = {0};
    assert(wui_tk_scene_add_grid_text_px(
               &grid_abc, wui_tk_rect2i_make(8, 8, m->cell_w * 9, m->cell_h),
               (wui_tk_grid_text_style){ .advance = m->cell_w, .cell_h = m->cell_h },
               wui_tk_rgba(240, 244, 250, 255), wui_tk_cstr("A   B   C")) == WUI_TK_OK);
    wui_tk_gpu_grid_frame grid_abc_frame = {
        .fonts = fonts,
        .ui = &grid_abc,
        .base = 0xFF141820u,
    };
    assert(wui_tk_gpu_build_frame(&b, &grid_abc_frame, wui_tk_vec2i_make(200, 60)));
    uint32_t grid_emitted = b.streams[WUI_TK_GPU_ST_UI].n + b.streams[WUI_TK_GPU_ST_SUBPX].n;
    assert(grid_emitted == 3u);
    assert(b.atlas.n_uploads == 3u);
    wui_tk_gpu_build_commit(&b);

    /* 3. Proportional TEXT_RUN "A   B   C" also emits exactly 3 instances and 3 uploads. */
    wui_tk_scene abc = {0};
    wui_tk_scene_text_style abc_st = {
        .size_px = 14.0f,
        .color = wui_tk_rgba(240, 244, 250, 255),
    };
    assert(wui_tk_scene_add_text_run_px(
               &abc, wui_tk_rect2i_make(8, 12, 180, 24),
               wui_tk_cstr("A   B   C"), &abc_st) == WUI_TK_OK);
    wui_tk_gpu_grid_frame abc_frame = {
        .fonts = fonts,
        .ui = &abc,
        .base = 0xFF141820u,
    };
    assert(wui_tk_gpu_build_frame(&b, &abc_frame, wui_tk_vec2i_make(200, 60)));
    uint32_t emitted = b.streams[WUI_TK_GPU_ST_UI].n + b.streams[WUI_TK_GPU_ST_SUBPX].n;
    assert(emitted == 3u);
    assert(b.atlas.n_uploads == 3u);
    wui_tk_gpu_build_commit(&b);
    wui_tk_gpu_build_release(&b);

    /* Render both "A   B   C" scenes on Vulkan and verify ground-truth ink, blank space gaps,
     * single-draw batching, and dual/fallback parity. */
    wui_tk_vec2i sz = wui_tk_vec2i_make(200, 60);
    uint32_t *px_dual = (uint32_t *)calloc((size_t)sz.x * (size_t)sz.y, 4u);
    uint32_t *px_fb = (uint32_t *)calloc((size_t)sz.x * (size_t)sz.y, 4u);
    assert(px_dual && px_fb);
    wui_tk_vk_grid_stats st_dual = {0}, st_fb = {0};

    render_both_paths(ctx, &grid_abc_frame, sz, px_dual, px_fb, &st_dual, &st_fb);
    assert(st_dual.instances == 3u);
    if (ctx->has_dual_src_blend) {
        assert(st_dual.draws == 1u);
        assert(st_dual.pipeline_binds == 1u);
        assert(st_dual.vbuf_binds == 1u);
    }
    uint32_t max_ch = 0u;
    assert(count_non_zero_diffs(px_dual, px_fb, (size_t)sz.x * (size_t)sz.y, &max_ch) == 0u);
    assert(rect_has_bright_ink(px_dual, sz.x, 8, 8, m->cell_w, m->cell_h, 140u));
    assert_rect_all_eq(px_dual, sz.x, 8 + 2 * m->cell_w, 8, m->cell_w, m->cell_h, 0xFF141820u);
    assert(rect_has_bright_ink(px_dual, sz.x, 8 + 4 * m->cell_w, 8, m->cell_w, m->cell_h, 140u));
    assert_rect_all_eq(px_dual, sz.x, 8 + 6 * m->cell_w, 8, m->cell_w, m->cell_h, 0xFF141820u);
    assert(rect_has_bright_ink(px_dual, sz.x, 8 + 8 * m->cell_w, 8, m->cell_w, m->cell_h, 140u));

    render_both_paths(ctx, &abc_frame, sz, px_dual, px_fb, &st_dual, &st_fb);
    assert(st_dual.instances == 3u);
    if (ctx->has_dual_src_blend) {
        assert(st_dual.used_dual_src);
        assert(st_dual.draws == 1u);
        assert(st_dual.pipeline_binds == 1u);
        assert(st_dual.vbuf_binds == 1u);
    }
    assert(count_non_zero_diffs(px_dual, px_fb, (size_t)sz.x * (size_t)sz.y, &max_ch) == 0u);
    assert(rect_has_bright_ink(px_dual, sz.x, 8, 12, 180, 24, 140u));
    assert_rect_all_eq(px_dual, sz.x, 0, 44, sz.x, 16, 0xFF141820u);

    free(px_dual);
    free(px_fb);
    wui_tk_scene_destroy(&abc);
    wui_tk_scene_destroy(&grid_abc);
    wui_tk_scene_destroy(&spaces_only);
}

static void test_boxes10_batching_and_parity(wui_tk_gpu_context *ctx, wui_tk_font_session *fonts) {
    const wui_tk_vec2i sz = wui_tk_vec2i_make(600, 460);
    const size_t n_px = (size_t)sz.x * (size_t)sz.y;
    uint32_t *px_dual = (uint32_t *)calloc(n_px, 4u);
    uint32_t *px_fb = (uint32_t *)calloc(n_px, 4u);
    assert(px_dual && px_fb);

    /* 1. 10 rounded bordered boxes + multi-word labels run leading premul fills on the fast
     * single-output pipeline and promote once to dual-source blending on the first subpixel run. */
    wui_tk_widget *tree_labels = build_cards_tree(10, true);
    wui_tk_scene scene_labels = {0};
    paint_widget_tree(fonts, tree_labels, sz.x, sz.y, &scene_labels);
    wui_tk_gpu_grid_frame frame_labels = {
        .fonts = fonts,
        .ui = &scene_labels,
        .base = 0xFF141820u,
    };
    wui_tk_vk_grid_stats st_dual = {0}, st_fb = {0};
    render_both_paths(ctx, &frame_labels, sz, px_dual, px_fb, &st_dual, &st_fb);

    assert(st_dual.instances > 200u);
    assert(!st_fb.used_dual_src);
    if (ctx->has_dual_src_blend) {
        assert(st_dual.used_dual_src);
        assert(st_dual.draws <= 2u);
        assert(st_dual.pipeline_binds <= 2u);
        assert(st_dual.vbuf_binds == 1u);
        assert(st_dual.desc_binds == 1u);
        assert(st_dual.scissor_sets == 1u);
        assert(st_dual.push_constants == 1u);
    }
    uint32_t max_ch = 0u;
    uint32_t diffs = count_non_zero_diffs(px_dual, px_fb, n_px, &max_ch);
    assert(diffs == 0u && max_ch == 0u);
    assert_rect_all_eq(px_dual, sz.x, 0, 0, sz.x, 10, 0xFF141820u);
    assert(rect_has_eq(px_dual, sz.x, 12, 12, sz.x - 24, sz.y - 24, 0xFF1E2636u));
    assert(rect_has_eq(px_dual, sz.x, 12, 12, sz.x - 24, sz.y - 24, 0xFF3A4C6Eu));
    assert(rect_has_bright_ink(px_dual, sz.x, 12, 12, sz.x - 24, sz.y - 24, 180u));

    /* 2. 10 rounded bordered boxes without labels stay 100% on the lean fast-premul pipeline. */
    wui_tk_widget *tree_rounded = build_cards_tree(10, false);
    wui_tk_scene scene_rounded = {0};
    paint_widget_tree(fonts, tree_rounded, sz.x, sz.y, &scene_rounded);
    wui_tk_gpu_grid_frame frame_rounded = {
        .fonts = fonts,
        .ui = &scene_rounded,
        .base = 0xFF141820u,
    };
    render_both_paths(ctx, &frame_rounded, sz, px_dual, px_fb, &st_dual, &st_fb);
    if (ctx->has_dual_src_blend) {
        assert(st_dual.draws == 1u);
        assert(st_dual.pipeline_binds == 1u);
        assert(st_dual.vbuf_binds == 1u);
        assert(st_dual.desc_binds == 1u);
        assert(st_dual.scissor_sets == 1u);
        assert(st_dual.push_constants == 1u);
    }
    diffs = count_non_zero_diffs(px_dual, px_fb, n_px, &max_ch);
    assert(diffs == 0u && max_ch == 0u);
    assert_rect_all_eq(px_dual, sz.x, 0, 0, sz.x, 10, 0xFF141820u);
    assert(rect_has_eq(px_dual, sz.x, 12, 12, sz.x - 24, sz.y - 24, 0xFF1E2636u));
    assert(rect_has_eq(px_dual, sz.x, 12, 12, sz.x - 24, sz.y - 24, 0xFF3A4C6Eu));
    assert(!rect_has_bright_ink(px_dual, sz.x, 0, 0, sz.x, sz.y, 160u));

    wui_tk_scene_destroy(&scene_rounded);
    wui_tk_widget_destroy(tree_rounded);
    wui_tk_scene_destroy(&scene_labels);
    wui_tk_widget_destroy(tree_labels);
    free(px_dual);
    free(px_fb);
}

static void test_all_primitives_dual_vs_fallback_parity(
    wui_tk_gpu_context *ctx, wui_tk_font_session *fonts) {
    const wui_tk_vec2i sz = wui_tk_vec2i_make(480, 360);
    const size_t n_px = (size_t)sz.x * (size_t)sz.y;
    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(fonts, NULL);
    assert(fi);
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);

    wui_tk_scene s = {0};
    assert(wui_tk_scene_add_rect_px(&s, wui_tk_rect2i_make(0, 0, sz.x, sz.y),
                                    wui_tk_rgba(24, 30, 42, 255)) == WUI_TK_OK);

    /* All 5 blend modes, including BLEND_NONE with transparent alpha. */
    const uint8_t blends[5] = {
        WUI_TK_BLEND_PREMUL, WUI_TK_BLEND_ALPHA, WUI_TK_BLEND_ADDITIVE,
        WUI_TK_BLEND_MULTIPLY, WUI_TK_BLEND_NONE,
    };
    for (int i = 0; i < 5; i++) {
        wui_tk_rect2i r = wui_tk_rect2i_make(12 + i * 52, 12, 44, 32);
        assert(wui_tk_scene_add_rect_px(&s, r, wui_tk_rgba(60, 120, 180, 255)) == WUI_TK_OK);
        assert(wui_tk_scene_add_blend_rect_px(
                   &s, wui_tk_rect2i_make(r.x + 8, r.y + 6, 28, 20),
                   wui_tk_rgba(200, 140, 80, 255), 140u) == WUI_TK_OK);
        s.ops[s.op_count - 1u].blend = blends[i];
    }
    assert(wui_tk_scene_add_blend_rect_px(
               &s, wui_tk_rect2i_make(280, 18, 20, 20),
               wui_tk_rgba(90, 40, 20, 255), 0u) == WUI_TK_OK);
    s.ops[s.op_count - 1u].blend = WUI_TK_BLEND_NONE;

    /* SDF shadows, rounded boxes, circles, and overlapping semi-transparent shapes. */
    assert(wui_tk_scene_add_shadow_px(&s, wui_tk_rect2i_make(16, 62, 130, 74), 10, 10,
                                      wui_tk_rgba(0, 0, 0, 180)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rounded_rect_px(&s, wui_tk_rect2i_make(26, 70, 110, 56), 10,
                                            wui_tk_rgba(45, 78, 122, 235)) == WUI_TK_OK);
    assert(wui_tk_scene_add_circle_px(&s, wui_tk_vec2i_make(200, 98), 26,
                                      wui_tk_rgba(210, 95, 115, 255), 220u) == WUI_TK_OK);
    assert(wui_tk_scene_add_circle_px(&s, wui_tk_vec2i_make(224, 98), 20,
                                      wui_tk_rgba(85, 205, 155, 255), 160u) == WUI_TK_OK);

    /* Monospace grid text and proportional runs (unclipped + clipped narrow). */
    assert(wui_tk_scene_add_grid_text_px(
               &s, wui_tk_rect2i_make(20, 156, 240, m->cell_h),
               (wui_tk_grid_text_style){ .advance = m->cell_w, .cell_h = m->cell_h },
               wui_tk_rgba(240, 244, 250, 255),
               wui_tk_cstr("Grid text   0123456789")) == WUI_TK_OK);

    wui_tk_scene_text_style run_full = {
        .size_px = 14.0f,
        .color = wui_tk_rgba(235, 242, 255, 255),
    };
    assert(wui_tk_scene_add_text_run_px(
               &s, wui_tk_rect2i_make(20, 184, 340, 24),
               wui_tk_cstr("Proportional   LCD   subpixel text"), &run_full) == WUI_TK_OK);

    assert(wui_tk_scene_push_clip_px(&s, wui_tk_rect2i_make(20, 214, 92, 46)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rounded_rect_px(&s, wui_tk_rect2i_make(12, 208, 130, 62), 12,
                                            wui_tk_rgba(68, 92, 140, 255)) == WUI_TK_OK);
    wui_tk_scene_text_style run_clip = {
        .size_px = 14.0f,
        .color = wui_tk_rgba(255, 232, 175, 255),
    };
    assert(wui_tk_scene_add_text_run_px(
               &s, wui_tk_rect2i_make(24, 224, 220, 22),
               wui_tk_cstr("Clipped proportional text overflow"), &run_clip) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&s) == WUI_TK_OK);

    /* CPU images with NEAREST and LINEAR sampling. */
    uint32_t img_px[16 * 16];
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            uint32_t r = (uint32_t)(x * 16 + 7);
            uint32_t g = (uint32_t)(y * 16 + 7);
            uint32_t b = (uint32_t)(((x ^ y) & 15) * 16);
            uint32_t a = (x == 0 && y == 0) ? 0u : 220u;
            img_px[y * 16 + x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    wui_tk_image_ref img = { .pixels = img_px, .size = { 16, 16 }, .gen = 1u };
    assert(wui_tk_scene_add_cpu_image_rect_px(
               &s, wui_tk_rect2i_make(300, 70, 64, 64), &img, NULL) == WUI_TK_OK);
    wui_tk_cpu_image_options linear_opt = {
        .tint = wui_tk_rgba(230, 245, 255, 255),
        .opacity = 200u,
        .flags = WUI_TK_OP_FLAG_IMAGE_LINEAR,
    };
    assert(wui_tk_scene_add_cpu_image_rect_px(
               &s, wui_tk_rect2i_make(380, 70, 64, 64), &img, &linear_opt) == WUI_TK_OK);

    wui_tk_gpu_grid_frame frame = {
        .fonts = fonts,
        .ui = &s,
        .base = 0xFF141820u,
    };
    uint32_t *px_dual = (uint32_t *)calloc(n_px, 4u);
    uint32_t *px_fb = (uint32_t *)calloc(n_px, 4u);
    assert(px_dual && px_fb);
    wui_tk_vk_grid_stats st_dual = {0}, st_fb = {0};
    render_both_paths(ctx, &frame, sz, px_dual, px_fb, &st_dual, &st_fb);

    uint32_t max_ch = 0u;
    uint32_t diffs = count_non_zero_diffs(px_dual, px_fb, n_px, &max_ch);
    assert(diffs == 0u && max_ch == 0u);

    /* Ground-truth color, SDF, text, image, and scissor clip verification. */
    assert(px_at(px_dual, sz.x, 4, 4) == 0xFF181E2Au);
    /* Blend modes over (60, 120, 180, 255) with src (200, 140, 80), opacity 140. */
    assert_px_near(px_at(px_dual, sz.x, 12 + 0 * 52 + 18, 28), 137u, 131u, 125u, 255u, 1);
    assert_px_near(px_at(px_dual, sz.x, 12 + 1 * 52 + 18, 28), 137u, 131u, 125u, 255u, 1);
    assert_px_near(px_at(px_dual, sz.x, 12 + 2 * 52 + 18, 28), 170u, 197u, 224u, 255u, 1);
    assert_px_near(px_at(px_dual, sz.x, 12 + 3 * 52 + 18, 28), 26u, 36u, 31u, 255u, 1);
    assert_px_near(px_at(px_dual, sz.x, 12 + 4 * 52 + 18, 28), 200u, 140u, 80u, 140u, 1);
    /* BLEND_NONE with opacity 0 writes zero alpha with unpremultiplied RGB. */
    assert_px_near(px_at(px_dual, sz.x, 290, 28), 90u, 40u, 20u, 0u, 1);

    /* SDF shadow darkens the halo outside the rounded rect; corner is clipped by radius. */
    uint32_t halo_px = px_at(px_dual, sz.x, 20, 98);
    assert(((halo_px >> 16) & 0xFFu) < 24u && ((halo_px >> 8) & 0xFFu) < 30u &&
           (halo_px & 0xFFu) < 42u);
    uint32_t rrect_mid = px_at(px_dual, sz.x, 80, 98);
    uint32_t rrect_corner = px_at(px_dual, sz.x, 26, 70);
    assert((rrect_mid & 0xFFu) > 100u);
    assert((rrect_corner & 0xFFu) < 42u);

    /* Overlapping anti-aliased circles match exact SRC_OVER values. */
    assert_px_near(px_at(px_dual, sz.x, 200, 98), 184u, 86u, 105u, 255u, 1);
    assert_px_near(px_at(px_dual, sz.x, 224, 98), 122u, 161u, 136u, 255u, 1);

    /* Grid text and proportional text regions contain bright ink. */
    assert(rect_has_bright_ink(px_dual, sz.x, 20, 156, 240, m->cell_h, 140u));
    assert(rect_has_bright_ink(px_dual, sz.x, 20, 184, 340, 24, 140u));

    /* Clipped rounded rect + overflowing text stay strictly within clip (20, 214, 92, 46). */
    assert(px_at(px_dual, sz.x, 24, 250) == 0xFF445C8Cu);
    assert(rect_has_bright_ink(px_dual, sz.x, 24, 224, 86, 22, 160u));
    assert_rect_all_eq(px_dual, sz.x, 12, 208, 8, 62, 0xFF181E2Au);
    assert_rect_all_eq(px_dual, sz.x, 112, 208, 140, 62, 0xFF181E2Au);
    assert_rect_all_eq(px_dual, sz.x, 12, 208, 130, 6, 0xFF181E2Au);
    assert_rect_all_eq(px_dual, sz.x, 12, 260, 130, 10, 0xFF181E2Au);

    /* CPU images: transparent (0,0) texel leaves background untouched; interior has texel RGB. */
    assert_rect_all_eq(px_dual, sz.x, 300, 70, 4, 4, 0xFF181E2Au);
    assert(rect_has_bright_ink(px_dual, sz.x, 304, 74, 60, 60, 150u));
    assert(rect_has_bright_ink(px_dual, sz.x, 384, 74, 60, 60, 120u));

    free(px_dual);
    free(px_fb);
    wui_tk_scene_destroy(&s);
}

static void test_clipped_scrollview_batching_and_parity(
    wui_tk_gpu_context *ctx, wui_tk_font_session *fonts) {
    const wui_tk_vec2i sz = wui_tk_vec2i_make(400, 240);
    const size_t n_px = (size_t)sz.x * (size_t)sz.y;

    wui_tk_widget *root = wui_tk_column_new(NULL);
    wui_tk_widget_set_class(root, "root");
    wui_tk_scrollview *sv = wui_tk_scrollview_new(root);
    wui_tk_widget_set_class(wui_tk_scrollview_widget(sv), "scroll");
    wui_tk_widget *content = wui_tk_column_new(wui_tk_scrollview_widget(sv));
    wui_tk_widget_set_class(content, "scroll-content");
    for (int i = 0; i < 12; i++) {
        wui_tk_widget *card = wui_tk_column_new(content);
        wui_tk_widget_set_class(card, "card");
        char buf[64];
        snprintf(buf, sizeof(buf), "Scrolled row %d with clipped bounds", i + 1);
        wui_tk_label *lbl = wui_tk_label_new(card, buf);
        wui_tk_widget_set_class(wui_tk_label_widget(lbl), "card-label");
    }

    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_init_default(&sheet) == WUI_TK_OK);
    wui_tk_css_sheet theme = {0};
    assert(wui_tk_css_from_palette(&theme, NULL, NULL) == WUI_TK_OK);
    assert(wui_tk_css_sheet_append(&sheet, &theme) == WUI_TK_OK);
    wui_tk_css_sheet_destroy(&theme);
    assert(wui_tk_css_parse(&sheet, wui_tk_cstr(TEST_CSS)) == WUI_TK_OK);

    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(fonts, NULL);
    assert(fi);
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);

    wui_tk_surface surface = {0};
    wui_tk_surface_host sh = {0};
    wui_tk_surface_init(&surface, &sh, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f,
        .cell_w = (float)m->cell_w,
        .cell_h = (float)m->cell_h,
    });
    wui_tk_surface_resize(&surface, sz);
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_scrollview_scroll_by(sv, 55);
    wui_tk_scene_destroy(&scene);
    scene = (wui_tk_scene){0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    wui_tk_gpu_grid_frame frame = {
        .fonts = fonts,
        .ui = &scene,
        .base = 0xFF141820u,
    };
    uint32_t *px_dual = (uint32_t *)calloc(n_px, 4u);
    uint32_t *px_fb = (uint32_t *)calloc(n_px, 4u);
    assert(px_dual && px_fb);
    wui_tk_vk_grid_stats st_dual = {0}, st_fb = {0};
    render_both_paths(ctx, &frame, sz, px_dual, px_fb, &st_dual, &st_fb);

    if (ctx->has_dual_src_blend) {
        /* Root background on the fast-premul pipeline, lazy promotion to dual-source on the
         * first subpixel label, top/bottom partially clipped rows, scrollbar thumb, and one
         * coalesced batch covering every unclipped middle card and label. */
        assert(st_dual.draws <= 8u);
        assert(st_dual.draws < st_dual.build_cmds);
        assert(st_dual.pipeline_binds <= 2u);
        assert(st_dual.vbuf_binds == 1u);
        assert(st_dual.push_constants == 1u);
    }
    uint32_t max_ch = 0u;
    uint32_t diffs = count_non_zero_diffs(px_dual, px_fb, n_px, &max_ch);
    assert(diffs == 0u && max_ch == 0u);

    /* Outer root padding stays clean (clipped scrollview never leaks) while interior has cards. */
    assert_rect_all_eq(px_dual, sz.x, 0, 0, sz.x, 10, 0xFF141820u);
    assert_rect_all_eq(px_dual, sz.x, 0, sz.y - 10, sz.x, 10, 0xFF141820u);
    assert_rect_all_eq(px_dual, sz.x, 0, 0, 10, sz.y, 0xFF141820u);
    assert_rect_all_eq(px_dual, sz.x, sz.x - 10, 0, 10, sz.y, 0xFF141820u);
    assert(rect_has_eq(px_dual, sz.x, 16, 16, sz.x - 32, sz.y - 32, 0xFF1E2636u));
    assert(rect_has_eq(px_dual, sz.x, 16, 16, sz.x - 32, sz.y - 32, 0xFF3A4C6Eu));
    assert(rect_has_bright_ink(px_dual, sz.x, 16, 16, sz.x - 32, sz.y - 32, 180u));

    free(px_dual);
    free(px_fb);
    wui_tk_scene_destroy(&scene);
    wui_tk_surface_destroy(&surface);
    wui_tk_css_sheet_destroy(&sheet);
    wui_tk_widget_destroy(root);
}

static void test_steady_state_build_reuse(wui_tk_font_session *fonts) {
    const wui_tk_vec2i sz = wui_tk_vec2i_make(600, 460);
    wui_tk_widget *tree = build_cards_tree(10, true);
    wui_tk_scene scene = {0};
    paint_widget_tree(fonts, tree, sz.x, sz.y, &scene);

    struct wui_tk_gpu_build b = {0};
    assert(wui_tk_gpu_build_init(&b));
    wui_tk_gpu_grid_frame frame = {
        .fonts = fonts,
        .ui = &scene,
        .base = 0xFF141820u,
    };
    assert(wui_tk_gpu_build_frame(&b, &frame, sz));
    wui_tk_gpu_build_commit(&b);

    uint32_t cap_cmds = b.cap_cmds;
    uint32_t cap_ui = b.streams[WUI_TK_GPU_ST_UI].cap;
    uint32_t cap_subpx = b.streams[WUI_TK_GPU_ST_SUBPX].cap;
    uint32_t cap_shape = b.streams[WUI_TK_GPU_ST_SHAPE].cap;
    void *ptr_cmds = b.cmds;

    for (int i = 0; i < 8; i++) {
        assert(wui_tk_gpu_build_frame(&b, &frame, sz));
        assert(b.atlas.n_uploads == 0u);
        assert(b.atlas.stage_used == 0u);
        assert(b.cap_cmds == cap_cmds && b.cmds == ptr_cmds);
        assert(b.streams[WUI_TK_GPU_ST_UI].cap == cap_ui);
        assert(b.streams[WUI_TK_GPU_ST_SUBPX].cap == cap_subpx);
        assert(b.streams[WUI_TK_GPU_ST_SHAPE].cap == cap_shape);
        wui_tk_gpu_build_commit(&b);
    }

    wui_tk_gpu_build_release(&b);
    wui_tk_scene_destroy(&scene);
    wui_tk_widget_destroy(tree);
}

int main(void) {
    wui_tk_srgb_build_luts();
    wui_tk_gpu_context *ctx = wui_tk_gpu_create(&(wui_tk_gpu_desc){
        .allow_software_vulkan = true,
    });
    if (!ctx || wui_tk_gpu_backend(ctx) != WUI_TK_GPU_BACKEND_VULKAN) {
        wui_tk_gpu_destroy(ctx);
        return SKIP;
    }

    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    assert(wui_tk_cell_font_init(fonts));
    wui_tk_font_begin_frame(fonts, 1.0f);

    test_blank_space_skipping(ctx, fonts);
    test_boxes10_batching_and_parity(ctx, fonts);
    test_all_primitives_dual_vs_fallback_parity(ctx, fonts);
    test_clipped_scrollview_batching_and_parity(ctx, fonts);
    test_steady_state_build_reuse(fonts);

    wui_tk_font_done_session(fonts);
    wui_tk_gpu_destroy(ctx);
    wui_tk_ui_shutdown();
    puts("vk_ubershader_test: all cases passed");
    return 0;
}
