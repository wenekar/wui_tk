#include "font/internal/cell_resolver.h"
#include "render/gpu/grid_build.h"
#include "scene/spi/shape_math.h"
#include "wui_tk/font.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { CANVAS_W = 200, CANVAS_H = 100 };

static const struct wui_tk_gpu_glyph_inst *ui_glyph(
    const struct wui_tk_gpu_build *b, uint32_t i) {
    const struct wui_tk_gpu_stream *s = &b->streams[WUI_TK_GPU_ST_UI];
    if (i >= s->n) {
        return NULL;
    }
    return (const struct wui_tk_gpu_glyph_inst *)(const void *)(
        s->data + (size_t)i * sizeof(struct wui_tk_gpu_glyph_inst));
}

static void text_scene(wui_tk_font_session *fonts, wui_tk_scene *s, wui_tk_rect2i box, const char *text) {
    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(fonts, NULL);
    assert(fi);
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    *s = (wui_tk_scene){0};
    assert(wui_tk_scene_add_grid_text_px(
               s, box,
               (wui_tk_grid_text_style){
                   .advance = m->cell_w,
                   .cell_h = m->cell_h,
               },
               wui_tk_rgba(255, 255, 255, 255), wui_tk_cstr(text)) == WUI_TK_OK);
}

static void test_scene_kinds_build(wui_tk_font_session *fonts) {
    wui_tk_scene scene = {0};
    text_scene(fonts, &scene, wui_tk_rect2i_make(8, 6, 40, 12), "Ag");
    assert(wui_tk_scene_add_shadow_px(
               &scene, wui_tk_rect2i_make(60, 20, 40, 30), 6, 10,
               wui_tk_rgba(0, 0, 0, 128)) == WUI_TK_OK);
    static uint32_t texels[4 * 4];
    wui_tk_image_ref image = {
        .pixels = texels,
        .size = { 4, 4 },
        .gen = 1u,
    };
    assert(wui_tk_scene_add_cpu_image_px(&scene, wui_tk_vec2i_make(120, 10), &image) == WUI_TK_OK);

    struct wui_tk_gpu_build b = {0};
    assert(wui_tk_gpu_build_init(&b));
    wui_tk_gpu_grid_frame frame = {
        .fonts = fonts,
        .ui = &scene,
        .ui_font = {0},
    };
    assert(wui_tk_gpu_build_frame(&b, &frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));

    assert(b.streams[WUI_TK_GPU_ST_SHAPE].n > 0u);
    assert(b.n_images == 1);
    assert(b.streams[WUI_TK_GPU_ST_UI].n > 0u);
    assert(b.n_cmds > 0u);
    wui_tk_gpu_build_commit(&b);
    wui_tk_gpu_build_release(&b);
    wui_tk_scene_destroy(&scene);
    puts("PASS: a GPU grid frame with text, shadow, and image builds");
}

static void test_float_rect_paths_and_gpu_images_build(wui_tk_font_session *fonts) {
    wui_tk_scene scene = {0};
    wui_tk_scene_style st = {
        .color = wui_tk_rgba(240, 120, 40, 255),
        .blend = WUI_TK_BLEND_ALPHA,
    };
    assert(wui_tk_scene_add_rect_f_px(
               &scene, wui_tk_rect2f_make(4.5f, 4.5f, 10.5f, 10.5f), &st) == WUI_TK_OK);
    const wui_tk_vec2f poly[5] = {
        { 20.0f, 10.0f }, { 30.0f, 10.0f }, { 30.0f, 20.0f }, { 25.0f, 28.0f }, { 20.0f, 20.0f },
    };
    assert(wui_tk_scene_add_path_px(&scene, poly, 5u, true, true, 1.0f, &st) == WUI_TK_OK);
    assert(wui_tk_scene_add_path_px(&scene, poly, 5u, false, false, 2.0f, &st) == WUI_TK_OK);
    wui_tk_image_handle fake_gpu_img = { .index = 3u, .generation = 1u };
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(40, 10, 24, 24), fake_gpu_img,
               wui_tk_rect2f_make(0.25f, 0.25f, 0.5f, 0.5f),
               wui_tk_rgba(255, 255, 255, 200), 6, true) == WUI_TK_OK);

    struct wui_tk_gpu_build b = {0};
    assert(wui_tk_gpu_build_init(&b));
    wui_tk_gpu_grid_frame frame = {
        .fonts = fonts,
        .ui = &scene,
        .ui_font = {0},
    };
    assert(wui_tk_gpu_build_frame(&b, &frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
    assert(b.n_gpu_images == 1);
    assert(b.gpu_images[0].index == 3u && b.gpu_images[0].generation == 1u);
    assert(b.streams[WUI_TK_GPU_ST_UI].n >= 1u + 3u + 4u + 1u);
    wui_tk_gpu_build_commit(&b);

    /* Rotated gradient still falls back cleanly from GPU build. */
    wui_tk_scene grad_rot = {0};
    wui_tk_scene_style rot = {
        .color = wui_tk_rgba(255, 255, 255, 255),
        .blend = WUI_TK_BLEND_ALPHA,
        .xform = { .xx = 0.0f, .xy = 0.5f, .yx = -0.5f, .yy = 0.0f },
    };
    assert(wui_tk_scene_add_linear_gradient_px(
               &grad_rot, wui_tk_rect2f_make(4.0f, 4.0f, 16.0f, 16.0f),
               wui_tk_vec2f_make(4.0f, 4.0f), wui_tk_vec2f_make(20.0f, 4.0f),
               wui_tk_rgba(255, 0, 0, 255), wui_tk_rgba(0, 0, 255, 255), &rot) == WUI_TK_OK);
    frame.ui = &grad_rot;
    assert(!wui_tk_gpu_build_frame(&b, &frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));

    wui_tk_gpu_build_release(&b);
    wui_tk_scene_destroy(&grad_rot);
    wui_tk_scene_destroy(&scene);
    puts("PASS: float rect, paths, and GPU images build; rotated gradient falls back cleanly");
}

static void test_partial_ui_build(void) {
    const wui_tk_vec2i size = { CANVAS_W, CANVAS_H };
    const wui_tk_color color = wui_tk_rgb(22, 65, 42);
    wui_tk_scene scene = {0};
    const wui_tk_rect2i canvas = { 0, 0, CANVAS_W, CANVAS_H };
    const wui_tk_rect2i left = { 8, 0, 16, 16 };
    const wui_tk_rect2i right = { 94, 8, 8, 32 };
    assert(wui_tk_scene_push_clip_px(&scene, left) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, canvas, color) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, right, color) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, wui_tk_rect2i_make(50, 8, 2, 8), color) == WUI_TK_OK);
    assert(scene.op_key_count == scene.op_count);

    struct wui_tk_gpu_build b = {0};
    assert(wui_tk_gpu_build_init(&b));
    wui_tk_gpu_grid_frame frame = { .ui = &scene };
    wui_tk_damage d = { .rects = { { 24, 1, 1, 1 }, { 101, 8, 1, 1 } } };
    b.region = &d;
    for (int pass = 0; pass < 2; ++pass) {
        d.count = 0;
        d.rects[0].x = 24;
        assert(wui_tk_gpu_build_frame(&b, &frame, size));
        assert(!ui_glyph(&b, 0u));
        wui_tk_gpu_build_commit(&b);

        /* The first pixel touches the clip's outer edge. The second is
         * inside a rectangle that follows the pop. */
        d.count = 2;
        assert(wui_tk_gpu_build_frame(&b, &frame, size));
        assert(ui_glyph(&b, 0u) && ui_glyph(&b, 0u)->rect[0] == right.x);
        assert(!ui_glyph(&b, 1u));
        wui_tk_gpu_build_commit(&b);

        d.rects[0].x = 23;
        assert(wui_tk_gpu_build_frame(&b, &frame, size));
        assert(ui_glyph(&b, 0u) && ui_glyph(&b, 0u)->rect[0] == left.x);
        assert(ui_glyph(&b, 1u) && ui_glyph(&b, 1u)->rect[0] == right.x);
        assert(!ui_glyph(&b, 2u));
        wui_tk_gpu_build_commit(&b);
        scene.op_key_count = 0u;
    }
    wui_tk_gpu_build_release(&b);
    wui_tk_scene_destroy(&scene);
}

static void test_rounded_stroke_batching(void) {
    const wui_tk_rect2i canvas = { 0, 0, CANVAS_W, CANVAS_H };
    const int radius = 8;
    wui_tk_scene scene = {0};
    for (int row = 0; row < 2; row++) {
        assert(wui_tk_scene_add_rounded_rect_stroke_px(
                   &scene, wui_tk_rect2i_make(4, 4 + row * 48, 192, 40), radius, 1,
                   wui_tk_rgb(58, 76, 110)) == WUI_TK_OK);
    }

    struct wui_tk_gpu_build b = {0};
    assert(wui_tk_gpu_build_init(&b));
    for (int frame = 0; frame < 2; frame++) {
        assert(wui_tk_gpu_build_scene(&b, &scene, NULL, NULL, wui_tk_rect2i_size(canvas)));
        assert(b.n_cmds == 1u && wui_tk_rect2i_eq(b.cmds[0].scissor, canvas));
        assert(b.cmds[0].stream == WUI_TK_GPU_ST_UI && b.cmds[0].count == 16u);
        assert(b.atlas.n_uploads == (frame == 0 ? 1u : 0u));
        if (frame == 0) {
            const struct wui_tk_gpu_upload *u = &b.atlas.uploads[0];
            assert(u->w == radius && u->h == radius);
            const uint32_t *mask = (const uint32_t *)(const void *)(b.atlas.stage + u->offset);
            for (int y = 0; y < radius; y++) {
                for (int x = 0; x < radius; x++) {
                    int cov = wui_tk_shape_rrect_ring_cov(
                        (float)x, (float)y, 0, 0, 192, 40, (float)radius, 1);
                    assert((int)(mask[y * radius + x] >> 24) == cov);
                }
            }
        }
        wui_tk_gpu_build_commit(&b);
    }
    wui_tk_gpu_build_release(&b);
    wui_tk_scene_destroy(&scene);
    puts("PASS: large rounded strokes share a batch and reuse one corner mask");
}

static void test_text_rows(wui_tk_font_session *fonts) {
    const wui_tk_rect2i box = wui_tk_rect2i_make(4, 9, 40, 16);
    wui_tk_scene scene = {0};
    text_scene(fonts, &scene, box, "H");
    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(fonts, NULL);
    assert(fi);
    const wui_tk_glyph *g = wui_tk_glyph_cache_fetch(fi, 'H', 0u);
    assert(g != NULL);
    const bool row_offset = g->y_offset > 0;

    struct wui_tk_gpu_build b = {0};
    assert(wui_tk_gpu_build_init(&b));
    wui_tk_gpu_grid_frame frame = {
        .fonts = fonts,
        .ui = &scene,
        .ui_font = {0},
    };
    assert(wui_tk_gpu_build_frame(&b, &frame, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
    const struct wui_tk_gpu_glyph_inst *in = ui_glyph(&b, 0u);
    assert(in != NULL);
    assert(in->rect[1] == (float)box.y);
    if (row_offset) {
        assert(in->rect[1] != (float)(box.y + g->y_offset));
    }
    assert(in->rect[3] > 0.0f);
    wui_tk_gpu_build_commit(&b);
    wui_tk_gpu_build_release(&b);
    wui_tk_scene_destroy(&scene);
    puts("PASS: UI text starts at top of op box in GPU grid build");
}

static void test_pixels_rects_and_pack(void) {
    uint32_t fb_px[8 * 6];
    for (int y = 0; y < 6; y++) {
        for (int x = 0; x < 8; x++) {
            fb_px[y * 8 + x] = (uint32_t)(0xFF000000u | (y << 8) | x);
        }
    }
    wui_tk_framebuffer fb = {
        .pixels = fb_px,
        .size = { 8, 6 },
    };
    wui_tk_damage dmg = {0};
    wui_tk_damage_add(&dmg, wui_tk_rect2i_make(2, 1, 3, 2));
    wui_tk_rect2i rects[WUI_TK_DAMAGE_MAX_RECTS];
    size_t bytes = 0u;
    int n = wui_tk_gpu_pixels_rects(&fb, &dmg, false, rects, &bytes);
    assert(n == 1 && bytes == 3u * 2u * 4u);
    uint32_t packed[6] = {0};
    wui_tk_gpu_pixels_pack(&fb, rects, n, packed);
    assert(packed[0] == fb_px[1 * 8 + 2]);
    assert(packed[5] == fb_px[2 * 8 + 4]);

    struct wui_tk_gpu_glyph_inst quad = {0};
    wui_tk_gpu_pixels_quad(fb.size, &quad);
    assert(quad.rect[2] == 8.0f && quad.rect[3] == 6.0f);
    assert(quad.mode == WUI_TK_GPU_MODE_IMAGE);
}

struct dbl_decor_grid {
    wui_tk_grid_cell cells[2][4];
    wui_tk_grid_line_size sizes[2];
};

static void dbl_read_row(
    const void *source, wui_tk_font_session *fonts, int32_t row,
    int32_t c0, int32_t c1, wui_tk_grid_cell *out) {
    (void)fonts;
    const struct dbl_decor_grid *g = (const struct dbl_decor_grid *)source;
    for (int32_t c = c0; c < c1; c++) {
        out[c - c0] = g->cells[row][c];
    }
}

static wui_tk_grid_line_size dbl_line_size(const void *source, int32_t row) {
    const struct dbl_decor_grid *g = (const struct dbl_decor_grid *)source;
    return g->sizes[row];
}

static uint64_t dbl_row_key(const void *source, int32_t row) {
    (void)source;
    return (uint64_t)(row + 1);
}

static const wui_tk_grid_ops dbl_ops = {
    .read_row = dbl_read_row,
    .line_size = dbl_line_size,
    .row_key = dbl_row_key,
};

static void test_gpu_build_ub_and_decor_guards(wui_tk_font_session *fonts) {
    /* Non-finite path vertices and INT32_MAX shape radii build without float-to-int UB. */
    wui_tk_scene scene = {0};
    wui_tk_scene_style st = {
        .color = wui_tk_rgba(200, 100, 50, 255),
        .blend = WUI_TK_BLEND_ALPHA,
    };
    const wui_tk_vec2f bad_poly[3] = {
        { NAN, 10.0f }, { INFINITY, 20.0f }, { -INFINITY, 30.0f },
    };
    assert(wui_tk_scene_add_path_px(&scene, bad_poly, 3u, true, true, 1.0f, &st) == WUI_TK_OK);
    assert(wui_tk_scene_add_rounded_rect_px(
               &scene, wui_tk_rect2i_make(4, 4, 24, 24), INT32_MAX,
               wui_tk_rgba(40, 80, 120, 255)) == WUI_TK_OK);
    assert(wui_tk_scene_add_circle_px(
               &scene, wui_tk_vec2i_make(20, 20), INT32_MAX,
               wui_tk_rgba(80, 120, 40, 255), 255u) == WUI_TK_OK);
    assert(wui_tk_scene_add_shadow_px(
               &scene, wui_tk_rect2i_make(8, 8, 20, 20), INT32_MAX, 40,
               wui_tk_rgba(0, 0, 0, 128)) == WUI_TK_OK);

    struct wui_tk_gpu_build b = {0};
    assert(wui_tk_gpu_build_init(&b));
    assert(wui_tk_gpu_build_scene(&b, &scene, NULL, NULL, wui_tk_vec2i_make(CANVAS_W, CANVAS_H)));
    wui_tk_gpu_build_commit(&b);
    wui_tk_scene_destroy(&scene);

    /* DOUBLE_BOTTOM decoration uploads full mask height and emits in-range UVs. */
    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(fonts, NULL);
    assert(fi != NULL);
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    struct dbl_decor_grid g = {0};
    g.sizes[0] = WUI_TK_LINE_DOUBLE_TOP;
    g.sizes[1] = WUI_TK_LINE_DOUBLE_BOTTOM;
    for (int r = 0; r < 2; r++) {
        for (int c = 0; c < 4; c++) {
            g.cells[r][c] = (wui_tk_grid_cell){
                .fg = 0xFFFFFFFFu,
                .bg = 0xFF101820u,
                .text = 'A',
                .flags = (uint16_t)(WUI_TK_UNDERLINE_CURLY << WUI_TK_CELL_UNDERLINE_SHIFT),
            };
        }
    }
    wui_tk_grid_view view = {
        .source = &g,
        .ops = &dbl_ops,
        .rect = wui_tk_rect2i_make(0, 0, 4 * m->cell_w * 2, 2 * m->cell_h),
        .cells = { 4, 2 },
        .default_fg = 0xFFFFFFFFu,
        .default_bg = 0xFF101820u,
        .cursor_color = 0xFFFF8800u,
    };
    wui_tk_gpu_grid_frame frame = {
        .fonts = fonts,
        .grid = &view,
    };
    assert(wui_tk_gpu_build_frame(
               &b, &frame, wui_tk_vec2i_make(4 * m->cell_w * 2, 2 * m->cell_h)));
    const struct wui_tk_gpu_stream *deco = &b.streams[WUI_TK_GPU_ST_DECO];
    assert(deco->n > 0u);
    assert(b.atlas.size > 0);
    for (uint32_t i = 0; i < deco->n; i++) {
        const struct wui_tk_gpu_glyph_inst *in =
            (const struct wui_tk_gpu_glyph_inst *)(const void *)(
                deco->data + (size_t)i * sizeof(*in));
        assert(in->uv[0] >= 0.0f && in->uv[2] <= (float)b.atlas.size && in->uv[0] < in->uv[2]);
        assert(in->uv[1] >= 0.0f && in->uv[3] <= (float)b.atlas.size && in->uv[1] < in->uv[3]);
    }
    wui_tk_gpu_build_commit(&b);
    wui_tk_gpu_build_release(&b);
    puts("PASS: GPU build non-finite/overflow and DOUBLE_BOTTOM decor UV guards");
}

int main(void) {
    wui_tk_srgb_build_luts();
    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    assert(wui_tk_cell_font_init(fonts));
    assert(wui_tk_font_instance_default(fonts) != NULL);
    test_scene_kinds_build(fonts);
    test_float_rect_paths_and_gpu_images_build(fonts);
    test_partial_ui_build();
    test_rounded_stroke_batching();
    test_text_rows(fonts);
    test_pixels_rects_and_pack();
    test_gpu_build_ub_and_decor_guards(fonts);
    wui_tk_font_done_session(fonts);
    return 0;
}
