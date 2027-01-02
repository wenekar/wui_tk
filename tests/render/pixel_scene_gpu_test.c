/* Tests for unified GPU pixel-space scene rendering: retained pixel-space ops, proportional
 * text runs, owned and external GPU image handles with UV crop and rounded corners, polylines,
 * filled convex and concave polygons, subpixel float rects, gradients, and CPU/GPU parity.
 * Each case runs independently (selected by argv[1]) and works both with and without
 * WUI_TK_ENABLE_CELL_GRID. Cases that require Vulkan return 77 when unavailable. */

#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#ifdef WUI_TK_ENABLE_VULKAN
#  include "render/gpu/grid_build.h"
#  include "render/gpu/vulkan/internal.h"
#endif

#include "../font/fixture_font.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP 77

static uint8_t g_fixture_font[FIXTURE_FONT_MAX_BYTES];
static size_t g_fixture_font_len;

static void init_fixture_font(void) {
    if (g_fixture_font_len == 0u) {
        g_fixture_font_len =
            fixture_font_build("WUI TK PIXEL GPU FIXTURE", g_fixture_font, sizeof(g_fixture_font));
        assert(g_fixture_font_len > 0u);
    }
}

static wui_tk_font_session *make_font_session(float dpr) {
    init_fixture_font();
    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    const wui_tk_font_settings settings = {
        .hinting = WUI_TK_FONT_HINT_NONE,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
    };
    assert(wui_tk_font_set_settings(fonts, &settings) == WUI_TK_OK);
    const wui_tk_font_attach_args args = { .role = WUI_TK_FONT_REGULAR };
    assert(wui_tk_font_attach_memory(fonts, g_fixture_font, g_fixture_font_len, &args) == WUI_TK_OK);
    wui_tk_font_begin_frame(fonts, dpr);
    return fonts;
}

static wui_tk_renderer *create_gpu_renderer(wui_tk_font_session *fonts, bool validation) {
    wui_tk_renderer_desc desc = {
        .gpu = {
            .allow_software_vulkan = true,
            .enable_validation = validation,
        },
        .fonts = fonts,
    };
    wui_tk_renderer *r = wui_tk_renderer_create(&desc);
    assert(r != NULL);
    if (!wui_tk_renderer_gpu(r)) {
        wui_tk_renderer_destroy(r);
        return NULL;
    }
    return r;
}

static void assert_rgba_near(
    const uint8_t *buf, uint32_t w, uint32_t x, uint32_t y,
    uint8_t r, uint8_t g, uint8_t b, uint8_t a, int tol, const char *label) {
    const uint8_t *p = buf + ((size_t)y * (size_t)w + (size_t)x) * 4u;
    int dr = abs((int)p[0] - (int)r);
    int dg = abs((int)p[1] - (int)g);
    int db = abs((int)p[2] - (int)b);
    int da = abs((int)p[3] - (int)a);
    if (dr > tol || dg > tol || db > tol || da > tol) {
        fprintf(stderr, "%s: (%u,%u) got (%u,%u,%u,%u) expected (%u,%u,%u,%u) tol=%d\n",
                label, x, y, p[0], p[1], p[2], p[3], r, g, b, a, tol);
        assert(false);
    }
}

static bool rect_has_bright_pixel(
    const uint8_t *buf, uint32_t w, uint32_t x0, uint32_t y0, uint32_t rw, uint32_t rh,
    uint8_t min_ch) {
    for (uint32_t y = y0; y < y0 + rh; y++) {
        for (uint32_t x = x0; x < x0 + rw; x++) {
            const uint8_t *p = buf + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            if (p[0] >= min_ch || p[1] >= min_ch || p[2] >= min_ch) {
                return true;
            }
        }
    }
    return false;
}

#if defined(WUI_TK_ENABLE_VULKAN) || defined(WUI_TK_ENABLE_CPU_RENDER)
static void assert_buffers_close(
    const uint8_t *a, const uint8_t *b, uint32_t w, uint32_t h,
    int max_channel_tol, uint32_t max_diff_pixels, const char *label) {
    uint32_t diff_px = 0u;
    int worst = 0;
    uint32_t worst_x = 0u, worst_y = 0u;
    for (uint32_t y = 0u; y < h; y++) {
        for (uint32_t x = 0u; x < w; x++) {
            const uint8_t *pa = a + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            const uint8_t *pb = b + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            int d = 0;
            for (int c = 0; c < 4; c++) {
                int cd = abs((int)pa[c] - (int)pb[c]);
                if (cd > d) d = cd;
            }
            if (d > max_channel_tol) {
                diff_px++;
                if (d > worst) {
                    worst = d;
                    worst_x = x;
                    worst_y = y;
                }
            }
        }
    }
    if (diff_px > max_diff_pixels) {
        const uint8_t *pa = a + ((size_t)worst_y * (size_t)w + (size_t)worst_x) * 4u;
        const uint8_t *pb = b + ((size_t)worst_y * (size_t)w + (size_t)worst_x) * 4u;
        fprintf(stderr, "%s: %u pixels exceeded tol=%d (max=%u); worst=%d at (%u,%u) "
                        "a=(%u,%u,%u,%u) b=(%u,%u,%u,%u)\n",
                label, diff_px, max_channel_tol, max_diff_pixels, worst, worst_x, worst_y,
                pa[0], pa[1], pa[2], pa[3], pb[0], pb[1], pb[2], pb[3]);
        assert(false);
    }
}
#endif

#ifdef WUI_TK_ENABLE_VULKAN
static void check_dual_fallback_parity(
    wui_tk_gpu_context *ctx, wui_tk_renderer *r, const wui_tk_scene *scene,
    uint32_t w, uint32_t h, wui_tk_color clear, const uint8_t *ref_gpu, const char *label) {
    if (wui_tk_gpu_backend(ctx) != WUI_TK_GPU_BACKEND_VULKAN) {
        return;
    }
    const size_t bytes = (size_t)w * (size_t)h * 4u;
    uint8_t *gpu_fb = (uint8_t *)calloc(bytes, 1u);
    assert(gpu_fb);
    ctx->test_disable_dual_src = true;
    assert(wui_tk_renderer_render_offscreen(r, scene, w, h, 1.0f, clear, 0u, gpu_fb, bytes) ==
           WUI_TK_OK);
    ctx->test_disable_dual_src = false;
    assert_buffers_close(ref_gpu, gpu_fb, w, h, 1, 0u, label);
    free(gpu_fb);
}
#endif

#ifdef WUI_TK_ENABLE_CPU_RENDER
static void render_cpu_rgba(
    wui_tk_renderer *r, const wui_tk_scene *scene, uint32_t w, uint32_t h,
    wui_tk_color clear, uint8_t *out_rgba) {
    uint32_t *xrgb = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    assert(xrgb != NULL);
    assert(wui_tk_renderer_render_xrgb(
               r, scene, xrgb, (int32_t)w, (int32_t)h, (int32_t)w,
               wui_tk_rect2i_make(0, 0, 0, 0), clear, 1.0f, 0u) == WUI_TK_OK);
    for (size_t i = 0u; i < (size_t)w * (size_t)h; i++) {
        out_rgba[i * 4u + 0u] = (uint8_t)((xrgb[i] >> 16) & 0xFFu);
        out_rgba[i * 4u + 1u] = (uint8_t)((xrgb[i] >> 8) & 0xFFu);
        out_rgba[i * 4u + 2u] = (uint8_t)(xrgb[i] & 0xFFu);
        out_rgba[i * 4u + 3u] = (uint8_t)((xrgb[i] >> 24) & 0xFFu);
    }
    free(xrgb);
}
#endif

static int case_deep_clips(bool gpu) {
    enum { DEPTH = 100, W = DEPTH + 4, H = DEPTH + 32 };
    wui_tk_gpu_context *ctx = NULL;
    if (gpu) {
        ctx = wui_tk_gpu_create(&(wui_tk_gpu_desc){ .allow_software_vulkan = true });
        if (!ctx) {
            return SKIP;
        }
    }
    wui_tk_scene scene = {0};
    const wui_tk_color clear = wui_tk_rgb(0, 0, 0);
    uint8_t pixels[W * H * 4];
    for (int frame = 0; frame < 2; frame++) {
        assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, W, H)) == WUI_TK_OK);
        for (int depth = 1; depth <= DEPTH; depth++) {
            int left = depth + frame;
            assert(wui_tk_scene_push_clip_px(
                       &scene, wui_tk_rect2i_make(left, 0, W - left, H)) == WUI_TK_OK);
        }
        /* Give each depth its own row so later draws cannot hide a wrong parent clip. */
        for (int depth = DEPTH; depth >= 0; depth--) {
            assert(wui_tk_scene_add_rect_px(
                       &scene, wui_tk_rect2i_make(0, depth, W, 1), wui_tk_rgb(255, 0, 0)) == WUI_TK_OK);
            if (depth > 0) {
                assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
            }
        }
        /* Only the innermost mask intersects this panel's corners. */
        wui_tk_rect2i panel = wui_tk_rect2i_make(4 + frame, DEPTH + 4, W - 12, 20);
        for (int i = 0; i < DEPTH; i++) {
            assert(wui_tk_scene_push_rounded_clip_px(
                       &scene, wui_tk_rect2i_make(0, 0, W, H), 1) == WUI_TK_OK);
        }
        assert(wui_tk_scene_push_rounded_clip_px(&scene, panel, 8) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&scene, panel, wui_tk_rgb(0, 255, 0)) == WUI_TK_OK);
        for (int i = 0; i <= DEPTH; i++) {
            assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
        }
        if (gpu) {
            assert(wui_tk_gpu_render_offscreen(
                       ctx, &scene, W, H, 1.0f, clear, pixels, sizeof(pixels)) == WUI_TK_OK);
        } else {
#ifdef WUI_TK_ENABLE_CPU_RENDER
            assert(wui_tk_render_scene_cpu_rgba8(
                       &scene, NULL, pixels, W, H, W * 4, (wui_tk_rect2i){0}, clear, 1.0f, 0u) == WUI_TK_OK);
#else
            wui_tk_scene_destroy(&scene);
            return SKIP;
#endif
        }
        assert_rgba_near(pixels, W, panel.x, panel.y, 0, 0, 0, 255, 0, "deep rounded corner");
        assert_rgba_near(pixels, W, panel.x + 10, panel.y + 10, 0, 255, 0, 255, 0, "rounded interior");
        for (int depth = DEPTH; depth >= 0; depth--) {
            int left = depth ? depth + frame : 0;
            for (int x = 0; x < W; x++) {
                assert_rgba_near(pixels, W, x, depth, x < left ? 0 : 255, 0, 0, 255, 0, "deep clip");
            }
        }
    }
    wui_tk_scene_destroy(&scene);
    wui_tk_gpu_destroy(ctx);
    return 0;
}

static int case_pixel_ops_offscreen(void) {
    enum { W = 160, H = 120, BYTES = W * H * 4 };
    wui_tk_font_session *fonts = make_font_session(1.0f);
    wui_tk_renderer *r = create_gpu_renderer(fonts, false);
    if (!r) {
        wui_tk_font_done_session(fonts);
        return SKIP;
    }

    const wui_tk_color clear = wui_tk_rgb(16, 20, 28);
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_shadow_px(
               &scene, wui_tk_rect2i_make(12, 12, 60, 40), 8, 6,
               wui_tk_rgba(0, 0, 0, 140)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rounded_rect_px(
               &scene, wui_tk_rect2i_make(12, 12, 60, 40), 8,
               wui_tk_rgb(40, 100, 200)) == WUI_TK_OK);
    assert(wui_tk_scene_add_circle_px(
               &scene, wui_tk_vec2i_make(120, 32), 14,
               wui_tk_rgb(220, 70, 50), 255u) == WUI_TK_OK);
    assert(wui_tk_scene_push_clip_px(&scene, wui_tk_rect2i_make(10, 70, 50, 30)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(
               &scene, wui_tk_rect2i_make(0, 60, 100, 50),
               wui_tk_rgb(30, 180, 90)) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);

    wui_tk_scene_text_style tst = {
        .role = WUI_TK_FONT_REGULAR,
        .size_px = 20.0f,
        .color = wui_tk_rgb(250, 250, 250),
    };
    assert(wui_tk_scene_add_text_run_px(
               &scene, wui_tk_rect2i_make(75, 72, 75, 32),
               WUI_TK_LIT("HI"), &tst) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(&scene));

    uint8_t *gpu = (uint8_t *)calloc(BYTES, 1u);
    uint8_t *gpu_raw = (uint8_t *)calloc(BYTES, 1u);
    assert(gpu && gpu_raw);

    assert(wui_tk_renderer_render_offscreen(r, &scene, W, H, 1.0f, clear, 0u, gpu, BYTES) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(wui_tk_renderer_gpu(r), &scene, W, H, 1.0f, clear, gpu_raw, BYTES) == WUI_TK_OK);
    assert(memcmp(gpu, gpu_raw, BYTES) == 0);

    /* Ground-truth spot checks. */
    assert_rgba_near(gpu, W, 2u, 2u, 16, 20, 28, 255, 1, "clear corner");
    assert_rgba_near(gpu, W, 42u, 32u, 40, 100, 200, 255, 1, "rounded rect interior");
    assert_rgba_near(gpu, W, 12u, 12u, 16, 20, 28, 255, 20, "rounded rect clipped corner");
    assert_rgba_near(gpu, W, 120u, 32u, 220, 70, 50, 255, 1, "circle center");
    assert_rgba_near(gpu, W, 30u, 85u, 30, 180, 90, 255, 1, "clipped rect interior");
    assert_rgba_near(gpu, W, 65u, 85u, 16, 20, 28, 255, 1, "outside clip");
    assert(rect_has_bright_pixel(gpu, W, 75u, 72u, 75u, 32u, 220u));

#ifdef WUI_TK_ENABLE_VULKAN
    /* Dual-source vs single-output fallback parity on Vulkan. */
    wui_tk_gpu_context *ctx = wui_tk_renderer_gpu(r);
    check_dual_fallback_parity(ctx, r, &scene, W, H, clear, gpu, "pixel-ops dual vs fallback");
#endif

#ifdef WUI_TK_ENABLE_CPU_RENDER
    /* Verify CPU vs GPU parity for opaque solid, rounded, clipped, and text primitives. */
    uint8_t *cpu = (uint8_t *)calloc(BYTES, 1u);
    assert(cpu);
    render_cpu_rgba(r, &scene, W, H, clear, cpu);
    assert_rgba_near(cpu, W, 42u, 32u, 40, 100, 200, 255, 1, "cpu rounded rect");
    assert_rgba_near(cpu, W, 120u, 32u, 220, 70, 50, 255, 1, "cpu circle");
    assert(rect_has_bright_pixel(cpu, W, 75u, 72u, 75u, 32u, 220u));
    free(cpu);
#endif

    /* Rounded border ring (DL-02), rounded clip + nested rounded clips (DL-01),
     * and CPU image corner radius (DL-05) on GPU, dual-src fallback, and CPU. */
    {
        uint32_t yellow_px[16 * 16];
        for (size_t i = 0u; i < 16u * 16u; i++) {
            yellow_px[i] = 0xFFE6D228u; /* ARGB32 premul yellow (230, 210, 40, 255) */
        }
        wui_tk_image_ref cpu_img = {
            .pixels = yellow_px,
            .size = wui_tk_vec2i_make(16, 16),
            .gen = 1u,
        };
        assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
        /* 1. Rounded border ring: hollow center, rounded outer & inner corners. */
        assert(wui_tk_scene_add_rounded_rect_stroke_px(
                   &scene, wui_tk_rect2i_make(4, 4, 48, 48), 12, 4,
                   wui_tk_rgb(240, 80, 40)) == WUI_TK_OK);
        /* 2. Rounded clip masking a full-bleed green rect. */
        assert(wui_tk_scene_push_rounded_clip_px(
                   &scene, wui_tk_rect2i_make(60, 4, 48, 48), 14) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(
                   &scene, wui_tk_rect2i_make(60, 4, 48, 48),
                   wui_tk_rgb(40, 200, 60)) == WUI_TK_OK);
        assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
        /* 3. Nested rounded clips masking a blue rect. */
        assert(wui_tk_scene_push_rounded_clip_px(
                   &scene, wui_tk_rect2i_make(4, 60, 56, 36), 12) == WUI_TK_OK);
        assert(wui_tk_scene_push_rounded_clip_px(
                   &scene, wui_tk_rect2i_make(12, 60, 48, 36), 12) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(
                   &scene, wui_tk_rect2i_make(4, 60, 56, 36),
                   wui_tk_rgb(50, 120, 240)) == WUI_TK_OK);
        assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
        assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
        /* 4. CPU image with corner_radius_px = 12. */
        wui_tk_cpu_image_options img_opt = { .corner_radius_px = 12 };
        assert(wui_tk_scene_add_cpu_image_rect_px(
                   &scene, wui_tk_rect2i_make(68, 60, 36, 36), &cpu_img, &img_opt) == WUI_TK_OK);

        assert(wui_tk_renderer_render_offscreen(r, &scene, W, H, 1.0f, clear, 0u, gpu, BYTES) == WUI_TK_OK);
        /* Check GPU rounded ring. */
        assert_rgba_near(gpu, W, 4u, 4u, 16, 20, 28, 255, 1, "gpu ring outer corner");
        assert_rgba_near(gpu, W, 28u, 5u, 240, 80, 40, 255, 1, "gpu ring top stroke");
        assert_rgba_near(gpu, W, 5u, 28u, 240, 80, 40, 255, 1, "gpu ring left stroke");
        assert_rgba_near(gpu, W, 28u, 28u, 16, 20, 28, 255, 1, "gpu ring hollow center");
        assert_rgba_near(gpu, W, 12u, 12u, 16, 20, 28, 255, 1, "gpu ring inner corner hollow");
        /* Check GPU rounded clip. */
        assert_rgba_near(gpu, W, 60u, 4u, 16, 20, 28, 255, 1, "gpu rclip TL outside");
        assert_rgba_near(gpu, W, 107u, 51u, 16, 20, 28, 255, 1, "gpu rclip BR outside");
        assert_rgba_near(gpu, W, 84u, 28u, 40, 200, 60, 255, 1, "gpu rclip center");
        /* Check GPU nested rounded clips. */
        assert_rgba_near(gpu, W, 12u, 60u, 16, 20, 28, 255, 1, "gpu nested rclip inner TL");
        assert_rgba_near(gpu, W, 59u, 60u, 16, 20, 28, 255, 1, "gpu nested rclip TR");
        assert_rgba_near(gpu, W, 36u, 78u, 50, 120, 240, 255, 1, "gpu nested rclip center");
        /* Check GPU rounded CPU image. */
        assert_rgba_near(gpu, W, 68u, 60u, 16, 20, 28, 255, 1, "gpu cpu_img TL corner");
        assert_rgba_near(gpu, W, 103u, 95u, 16, 20, 28, 255, 1, "gpu cpu_img BR corner");
        assert_rgba_near(gpu, W, 86u, 78u, 230, 210, 40, 255, 1, "gpu cpu_img center");

#ifdef WUI_TK_ENABLE_VULKAN
        check_dual_fallback_parity(
            ctx, r, &scene, W, H, clear, gpu, "rounded primitives dual vs fallback");
#endif

#ifdef WUI_TK_ENABLE_CPU_RENDER
        uint8_t *cpu_r = (uint8_t *)calloc(BYTES, 1u);
        assert(cpu_r);
        render_cpu_rgba(r, &scene, W, H, clear, cpu_r);
        assert_rgba_near(cpu_r, W, 4u, 4u, 16, 20, 28, 255, 1, "cpu ring outer corner");
        assert_rgba_near(cpu_r, W, 28u, 5u, 240, 80, 40, 255, 1, "cpu ring top stroke");
        assert_rgba_near(cpu_r, W, 28u, 28u, 16, 20, 28, 255, 1, "cpu ring hollow center");
        assert_rgba_near(cpu_r, W, 12u, 12u, 16, 20, 28, 255, 1, "cpu ring inner corner hollow");
        assert_rgba_near(cpu_r, W, 60u, 4u, 16, 20, 28, 255, 1, "cpu rclip TL outside");
        assert_rgba_near(cpu_r, W, 107u, 51u, 16, 20, 28, 255, 1, "cpu rclip BR outside");
        assert_rgba_near(cpu_r, W, 84u, 28u, 40, 200, 60, 255, 1, "cpu rclip center");
        assert_rgba_near(cpu_r, W, 12u, 60u, 16, 20, 28, 255, 1, "cpu nested rclip inner TL");
        assert_rgba_near(cpu_r, W, 36u, 78u, 50, 120, 240, 255, 1, "cpu nested rclip center");
        assert_rgba_near(cpu_r, W, 68u, 60u, 16, 20, 28, 255, 1, "cpu cpu_img TL corner");
        assert_rgba_near(cpu_r, W, 103u, 95u, 16, 20, 28, 255, 1, "cpu cpu_img BR corner");
        assert_rgba_near(cpu_r, W, 86u, 78u, 230, 210, 40, 255, 1, "cpu cpu_img center");
        free(cpu_r);
#endif
    }

    /* Mixed scene: logical instance + pixel-space op overlay in a single render pass. */
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
               &scene, wui_tk_rect2f_make(10.0f, 10.0f, 80.0f, 80.0f),
               wui_tk_rgb(200, 40, 40), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f,
               WUI_TK_CORNER_NONE) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(
               &scene, wui_tk_rect2i_make(40, 40, 40, 40),
               wui_tk_rgb(40, 200, 40)) == WUI_TK_OK);
    assert(wui_tk_renderer_render_offscreen(r, &scene, W, H, 1.0f, clear, 0u, gpu, BYTES) == WUI_TK_OK);
    assert_rgba_near(gpu, W, 20u, 20u, 200, 40, 40, 255, 1, "mixed logical base");
    assert_rgba_near(gpu, W, 60u, 60u, 40, 200, 40, 255, 1, "mixed pixel overlay");

    /* Raw wui_tk_gpu_set_font_session(NULL) skips text without crashing. */
    wui_tk_gpu_set_font_session(wui_tk_renderer_gpu(r), NULL);
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(
               &scene, wui_tk_rect2i_make(20, 20, 80, 32),
               WUI_TK_LIT("HI"), &tst) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(
               wui_tk_renderer_gpu(r), &scene, W, H, 1.0f, clear, gpu, BYTES) == WUI_TK_OK);
    assert(!rect_has_bright_pixel(gpu, W, 20u, 20u, 80u, 32u, 100u));

    free(gpu);
    free(gpu_raw);
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_destroy(r);
    wui_tk_font_done_session(fonts);
    puts("PASS: pixel-ops-offscreen");
    return 0;
}

static int case_gpu_images(void) {
    enum { W = 128, H = 96, BYTES = W * H * 4 };
    wui_tk_renderer *r = create_gpu_renderer(NULL, false);
    if (!r) {
        return SKIP;
    }

    /* 4x4 RGBA8 quadrant texture: TL=red, TR=green, BL=blue, BR=yellow. */
    uint8_t tex_px[4 * 4 * 4];
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            uint8_t *p = tex_px + (size_t)(y * 4 + x) * 4u;
            bool right = x >= 2;
            bool bot = y >= 2;
            p[0] = bot ? (right ? 230u : 40u) : (right ? 40u : 220u);
            p[1] = bot ? (right ? 210u : 60u) : (right ? 200u : 40u);
            p[2] = bot ? (right ? 40u : 220u) : (right ? 60u : 40u);
            p[3] = 255u;
        }
    }
    wui_tk_image_desc desc = {
        .width = 4u,
        .height = 4u,
        .stride_bytes = 16u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(tex_px, sizeof(tex_px)),
    };
    wui_tk_image_handle img_r = wui_tk_renderer_create_image(r, &desc);
    assert(!wui_tk_image_handle_is_nil(img_r));

    const wui_tk_color clear = wui_tk_rgb(10, 12, 16);
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);

    /* 1. Full zeroed UV with nearest filter at (4, 4, 32, 32). */
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(4, 4, 32, 32), img_r,
               (wui_tk_rect2f){0}, wui_tk_rgb(255, 255, 255), 0, false) == WUI_TK_OK);

    /* 2. UV crop to top-left red quadrant [0, 0, 0.5, 0.5] with LINEAR filter at (44, 4, 32, 32):
     *    must have ZERO green/blue bleed from adjacent quadrants even on the crop edge. */
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(44, 4, 32, 32), img_r,
               wui_tk_rect2f_make(0.0f, 0.0f, 0.5f, 0.5f),
               wui_tk_rgb(255, 255, 255), 0, true) == WUI_TK_OK);

    /* 3. Rounded thumbnail (radius=10) with opacity=255 at (84, 4, 36, 36), cropped to yellow BR. */
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(84, 4, 36, 36), img_r,
               wui_tk_rect2f_make(0.5f, 0.5f, 0.5f, 0.5f),
               wui_tk_rgb(255, 255, 255), 10, true) == WUI_TK_OK);

    /* 4. Clipped rounded image: left half clipped off at x=20 must stay straight at x=20. */
    assert(wui_tk_scene_push_clip_px(&scene, wui_tk_rect2i_make(20, 48, 30, 40)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(4, 48, 40, 40), img_r,
               wui_tk_rect2f_make(0.5f, 0.0f, 0.5f, 0.5f),
               wui_tk_rgb(255, 255, 255), 12, false) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);

    /* 5. Semi-transparent tint (50% opacity) over clear background at (60, 48, 24, 24). */
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(60, 48, 24, 24), img_r,
               wui_tk_rect2f_make(0.0f, 0.5f, 0.5f, 0.5f),
               wui_tk_rgba(255, 255, 255, 128), 0, false) == WUI_TK_OK);

    /* 6. Nil handle draws nothing at (92, 48, 24, 24). */
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(92, 48, 24, 24), wui_tk_image_handle_nil(),
               (wui_tk_rect2f){0}, wui_tk_rgb(255, 0, 255), 0, false) == WUI_TK_OK);

    uint8_t *gpu = (uint8_t *)calloc(BYTES, 1u);
    assert(gpu);
    assert(wui_tk_renderer_render_offscreen(r, &scene, W, H, 1.0f, clear, 0u, gpu, BYTES) == WUI_TK_OK);

    /* Check 1: quadrants. */
    assert_rgba_near(gpu, W, 10u, 10u, 220, 40, 40, 255, 1, "img TL red");
    assert_rgba_near(gpu, W, 28u, 10u, 40, 200, 60, 255, 1, "img TR green");
    assert_rgba_near(gpu, W, 10u, 28u, 40, 60, 220, 255, 1, "img BL blue");
    assert_rgba_near(gpu, W, 28u, 28u, 230, 210, 40, 255, 1, "img BR yellow");

    /* Check 2: UV crop to red quadrant has zero bleed across every pixel including right/bottom edge. */
    for (uint32_t y = 4u; y < 36u; y++) {
        for (uint32_t x = 44u; x < 76u; x++) {
            assert_rgba_near(gpu, W, x, y, 220, 40, 40, 255, 1, "cropped linear no-bleed");
        }
    }

    /* Check 3: rounded corners clip corner pixel (84, 4) to clear, keep center yellow. */
    assert_rgba_near(gpu, W, 84u, 4u, 10, 12, 16, 255, 1, "rounded corner outside");
    assert_rgba_near(gpu, W, 119u, 39u, 10, 12, 16, 255, 1, "rounded corner BR outside");
    assert_rgba_near(gpu, W, 102u, 22u, 230, 210, 40, 255, 1, "rounded center yellow");

    /* Check 4: clipped left edge at (20, 48) is straight green (not rounded!), while (43, 48) is rounded clear. */
    assert_rgba_near(gpu, W, 19u, 60u, 10, 12, 16, 255, 1, "left of clip");
    assert_rgba_near(gpu, W, 20u, 48u, 40, 200, 60, 255, 1, "clipped top-left stays straight");
    assert_rgba_near(gpu, W, 43u, 48u, 10, 12, 16, 255, 1, "unclipped top-right stays rounded");

    /* Check 5: 50% opacity blue over dark clear background. */
    assert_rgba_near(gpu, W, 72u, 60u, 25, 36, 118, 255, 3, "50% opacity blue");

    /* Check 6: nil handle drew nothing. */
    assert_rgba_near(gpu, W, 104u, 60u, 10, 12, 16, 255, 1, "nil handle clear");

#ifdef WUI_TK_ENABLE_CPU_RENDER
    /* CPU vs GPU parity for opaque rounded/cropped/clipped pixel-space images. */
    uint8_t *cpu = (uint8_t *)calloc(BYTES, 1u);
    assert(cpu);
    render_cpu_rgba(r, &scene, W, H, clear, cpu);
    assert_rgba_near(cpu, W, 10u, 10u, 220, 40, 40, 255, 1, "cpu img TL");
    assert_rgba_near(cpu, W, 75u, 35u, 220, 40, 40, 255, 1, "cpu cropped no-bleed");
    assert_rgba_near(cpu, W, 84u, 4u, 10, 12, 16, 255, 1, "cpu rounded corner outside");
    assert_rgba_near(cpu, W, 102u, 22u, 230, 210, 40, 255, 1, "cpu rounded center");
    assert_rgba_near(cpu, W, 20u, 48u, 40, 200, 60, 255, 1, "cpu clipped straight edge");
    assert_rgba_near(cpu, W, 43u, 48u, 10, 12, 16, 255, 1, "cpu unclipped rounded corner");
    free(cpu);
#endif

    /* Check 7: retire handle -> stale generation falls back cleanly to 1x1 white * tint! */
    wui_tk_renderer_retire_image(r, img_r);
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(10, 10, 24, 24), img_r,
               (wui_tk_rect2f){0}, wui_tk_rgb(180, 90, 210), 4, true) == WUI_TK_OK);
    assert(wui_tk_renderer_render_offscreen(r, &scene, W, H, 1.0f, clear, 0u, gpu, BYTES) == WUI_TK_OK);
    assert_rgba_near(gpu, W, 22u, 22u, 180, 90, 210, 255, 1, "stale handle white*tint fallback");

    /* Check 8: direct wui_tk_gpu_create_image + wui_tk_gpu_update_image without CPU pixels. */
    wui_tk_gpu_context *ctx = wui_tk_renderer_gpu(r);
    wui_tk_image_handle gpu_img = wui_tk_gpu_create_image(ctx, &desc);
    assert(!wui_tk_image_handle_is_nil(gpu_img));
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(8, 8, 32, 32), gpu_img,
               (wui_tk_rect2f){0}, wui_tk_rgb(255, 255, 255), 0, false) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, W, H, 1.0f, clear, gpu, BYTES) == WUI_TK_OK);
    assert_rgba_near(gpu, W, 12u, 12u, 220, 40, 40, 255, 1, "gpu_create_image TL red");

#if defined(WUI_TK_ENABLE_VULKAN) && defined(WUI_TK_ENABLE_CELL_GRID)
    wui_tk_gpu_grid_frame frame = { .ui = &scene, .base = 0xFF152535u };
    wui_tk_vec2i size = wui_tk_vec2i_make(W, H);
    uint32_t *kept = (uint32_t *)malloc(BYTES);
    assert(kept && !(scene.scene_flags & WUI_TK_SCENE_FLAG_NO_GPU_IMAGES));
    assert(wui_tk_gpu_grid_render_offscreen(ctx, &frame, size, kept, BYTES) == WUI_TK_OK);
    assert(kept[12 * W + 12] == 0xFFDC2828u);
#endif

    /* Update to solid cyan. */
    uint8_t cyan_px[4 * 4 * 4];
    for (int i = 0; i < 16; i++) {
        cyan_px[i * 4 + 0] = 30u;
        cyan_px[i * 4 + 1] = 220u;
        cyan_px[i * 4 + 2] = 230u;
        cyan_px[i * 4 + 3] = 255u;
    }
    wui_tk_image_desc cyan_desc = desc;
    cyan_desc.pixels = wui_tk_bytes_from(cyan_px, sizeof(cyan_px));
    assert(wui_tk_gpu_update_image(ctx, gpu_img, &cyan_desc) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, W, H, 1.0f, clear, gpu, BYTES) == WUI_TK_OK);
    assert_rgba_near(gpu, W, 12u, 12u, 30, 220, 230, 255, 1, "gpu_update_image cyan");
#if defined(WUI_TK_ENABLE_VULKAN) && defined(WUI_TK_ENABLE_CELL_GRID)
    struct wui_tk_gpu_slot_history history = {0};
    wui_tk_damage damage = {0};
    wui_tk_gpu_external_damage(&history, &frame, size, &damage);
    assert(damage.count == 1 && wui_tk_rect2i_eq(damage.rects[0], wui_tk_rect2i_make(8, 8, 32, 32)));
    assert(wui_tk_gpu_grid_redraw_offscreen(ctx, &frame, &damage, size, kept, BYTES) == WUI_TK_OK);
    assert(kept[12 * W + 12] == 0xFF1EDCE6u);
    assert(kept[0] == frame.base);
    wui_tk_gpu_slot_history_release(&history);
    free(kept);
#endif
    wui_tk_gpu_retire_image(ctx, gpu_img);

    free(gpu);
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_destroy(r);
    puts("PASS: gpu-images");
    return 0;
}

#ifdef WUI_TK_ENABLE_VULKAN
static void upload_ext_image_and_signal(
    wui_tk_gpu_context *ctx, VkCommandPool pool, VkImage image, uint32_t w, uint32_t h,
    const void *pixels, size_t byte_len, wui_tk_vk_buffer *stage, VkSemaphore sem) {
    assert(wui_tk_vk_buffer_ensure_staging(ctx, stage, byte_len));
    memcpy(stage->mapped, pixels, byte_len);

    VkCommandBufferAllocateInfo cbinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1u,
    };
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    assert(ctx->vk.AllocateCommandBuffers(ctx->device, &cbinfo, &cmd) == VK_SUCCESS);
    VkCommandBufferBeginInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    assert(ctx->vk.BeginCommandBuffer(cmd, &binfo) == VK_SUCCESS);
    wui_tk_vk_record_image_barrier(
        ctx, cmd, image,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
        .imageExtent = { w, h, 1u },
    };
    ctx->vk.CmdCopyBufferToImage(
        cmd, stage->buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copy);
    assert(ctx->vk.EndCommandBuffer(cmd) == VK_SUCCESS);

    VkCommandBufferSubmitInfo csub = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd,
    };
    VkSemaphoreSubmitInfo ssig = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = sem,
        .value = 1u,
        .stageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
    };
    VkSubmitInfo2 sub = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &csub,
        .signalSemaphoreInfoCount = 1u,
        .pSignalSemaphoreInfos = &ssig,
    };
    assert(ctx->vk.QueueSubmit2(ctx->graphics_queue, 1u, &sub, VK_NULL_HANDLE) == VK_SUCCESS);
}
#endif

static int case_external_vk_image(void) {
#ifndef WUI_TK_ENABLE_VULKAN
    return SKIP;
#else
    enum { W = 96, H = 96, BYTES = W * H * 4 };
    wui_tk_gpu_context *ctx = wui_tk_gpu_create(&(wui_tk_gpu_desc){
        .allow_software_vulkan = true,
        .enable_validation = true,
    });
    if (!ctx || wui_tk_gpu_backend(ctx) != WUI_TK_GPU_BACKEND_VULKAN) {
        wui_tk_gpu_destroy(ctx);
        return SKIP;
    }

    /* Create an external 8x8 RGBA8 VkImage, upload a two-tone frame leaving it in
     * TRANSFER_DST_OPTIMAL, and signal a timeline VkSemaphore to value 1. */
    wui_tk_vk_image_slot ext = {0};
    assert(wui_tk_vk_create_image_2d(
        ctx, 8u, 8u, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, &ext));

    uint8_t frame_px[8 * 8 * 4];
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            uint8_t *p = frame_px + (size_t)(y * 8 + x) * 4u;
            bool right = x >= 4;
            p[0] = right ? 40u : 240u;
            p[1] = right ? 180u : 80u;
            p[2] = right ? 240u : 30u;
            p[3] = 255u;
        }
    }
    VkSemaphoreTypeCreateInfo tinfo = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
        .initialValue = 0u,
    };
    VkSemaphoreCreateInfo sinfo = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &tinfo,
    };
    VkSemaphore ext_sem = VK_NULL_HANDLE;
    assert(ctx->vk.CreateSemaphore(ctx->device, &sinfo, NULL, &ext_sem) == VK_SUCCESS);

    VkCommandPoolCreateInfo cpinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = ctx->graphics_queue_family,
    };
    VkCommandPool pool = VK_NULL_HANDLE;
    assert(ctx->vk.CreateCommandPool(ctx->device, &cpinfo, NULL, &pool) == VK_SUCCESS);
    wui_tk_vk_buffer stage = {0};
    upload_ext_image_and_signal(
        ctx, pool, ext.image, 8u, 8u, frame_px, sizeof(frame_px), &stage, ext_sem);

    /* Register external image with layout=TRANSFER_DST_OPTIMAL and wait=ext_sem@1. */
    wui_tk_external_image_desc edesc = {
        .image = (void *)ext.image,
        .view = (void *)ext.view,
        .layout = (uint32_t)VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .format = (uint32_t)VK_FORMAT_R8G8B8A8_UNORM,
        .width = 8u,
        .height = 8u,
        .wait = (void *)ext_sem,
        .wait_value = 1u,
    };
    wui_tk_image_handle handle = wui_tk_gpu_register_external(ctx, &edesc);
    assert(!wui_tk_image_handle_is_nil(handle));
    assert(wui_tk_gpu_is_image_valid(ctx, handle));

    /* Register a SECOND unreferenced external image whose producer timeline semaphore has NOT
     * been signaled yet. Rendering a frame that does not sample it must NOT transition its
     * layout prematurely or trigger any SyncVal hazard. */
    wui_tk_vk_image_slot ext_unref = {0};
    assert(wui_tk_vk_create_image_2d(
        ctx, 4u, 4u, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, &ext_unref));
    VkSemaphore unref_sem = VK_NULL_HANDLE;
    assert(ctx->vk.CreateSemaphore(ctx->device, &sinfo, NULL, &unref_sem) == VK_SUCCESS);
    wui_tk_external_image_desc unref_desc = {
        .image = (void *)ext_unref.image,
        .view = (void *)ext_unref.view,
        .layout = (uint32_t)VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .format = (uint32_t)VK_FORMAT_R8G8B8A8_UNORM,
        .width = 4u,
        .height = 4u,
        .wait = (void *)unref_sem,
        .wait_value = 1u,
    };
    wui_tk_image_handle unref_handle = wui_tk_gpu_register_external(ctx, &unref_desc);
    assert(!wui_tk_image_handle_is_nil(unref_handle));
    uint32_t unref_idx = wui_tk_slot_pool_lookup(
        &ctx->image_pool, unref_handle);
    assert(unref_idx != 0u);

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    /* Full monitor frame with rounded corners at (8, 8, 40, 40). */
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(8, 8, 40, 40), handle,
               (wui_tk_rect2f){0}, wui_tk_rgb(255, 255, 255), 8, false) == WUI_TK_OK);
    /* Right-half UV crop [0.5, 0, 0.5, 1.0] at (56, 8, 32, 40). */
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(56, 8, 32, 40), handle,
               wui_tk_rect2f_make(0.5f, 0.0f, 0.5f, 1.0f),
               wui_tk_rgb(255, 255, 255), 0, true) == WUI_TK_OK);

    uint8_t *gpu = (uint8_t *)calloc(BYTES, 1u);
    assert(gpu);
    const wui_tk_color clear = wui_tk_rgb(12, 14, 18);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, W, H, 1.0f, clear, gpu, BYTES) == WUI_TK_OK);

    /* Unreferenced external image must remain untouched in TRANSFER_DST_OPTIMAL with wait pending. */
    assert(ctx->image_slots[unref_idx].layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    assert(ctx->image_slots[unref_idx].wait_pending);

    assert_rgba_near(gpu, W, 8u, 8u, 12, 14, 18, 255, 1, "ext rounded corner");
    assert_rgba_near(gpu, W, 18u, 28u, 240, 80, 30, 255, 1, "ext left half orange");
    assert_rgba_near(gpu, W, 38u, 28u, 40, 180, 240, 255, 1, "ext right half blue");
    assert_rgba_near(gpu, W, 72u, 28u, 40, 180, 240, 255, 1, "ext cropped right half");

    /* Now produce ext_unref (solid magenta) and signal unref_sem=1, then sample it. */
    uint8_t mag_px[4 * 4 * 4];
    for (int i = 0; i < 16; i++) {
        mag_px[i * 4 + 0] = 220u;
        mag_px[i * 4 + 1] = 40u;
        mag_px[i * 4 + 2] = 200u;
        mag_px[i * 4 + 3] = 255u;
    }
    wui_tk_vk_buffer stage2 = {0};
    upload_ext_image_and_signal(
        ctx, pool, ext_unref.image, 4u, 4u, mag_px, sizeof(mag_px), &stage2, unref_sem);

    /* Sample ext_unref via logical instance AND pixel-space op to verify both paths order the
     * semaphore wait before the layout transition. */
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(8, 56, 32, 32), unref_handle,
               (wui_tk_rect2f){0}, wui_tk_rgb(255, 255, 255), 0, false) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, W, H, 1.0f, clear, gpu, BYTES) == WUI_TK_OK);
    assert(ctx->image_slots[unref_idx].layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    assert(!ctx->image_slots[unref_idx].wait_pending);
    assert_rgba_near(gpu, W, 24u, 72u, 220, 40, 200, 255, 1, "deferred ext magenta");

    /* Render another frame (wait semaphores must not stall or double-wait, layouts already transitioned). */
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, W, H, 1.0f, clear, gpu, BYTES) == WUI_TK_OK);
    assert_rgba_near(gpu, W, 18u, 28u, 240, 80, 30, 255, 1, "ext frame 3 orange");

    /* Retire and wait before freeing external resources (per wui_tk_gpu_register_external contract). */
    wui_tk_gpu_retire_image(ctx, handle);
    wui_tk_gpu_retire_image(ctx, unref_handle);
    uint64_t retire_serial = wui_tk_gpu_submitted_serial(ctx);
    assert(wui_tk_gpu_wait_serial(ctx, retire_serial, UINT64_MAX));
    wui_tk_gpu_collect_retirements(ctx);

    /* Stale handle renders white fallback cleanly after external images are destroyed. */
    ctx->vk.DestroyCommandPool(ctx->device, pool, NULL);
    ctx->vk.DestroySemaphore(ctx->device, ext_sem, NULL);
    ctx->vk.DestroySemaphore(ctx->device, unref_sem, NULL);
    wui_tk_vk_buffer_destroy(ctx, &stage);
    wui_tk_vk_buffer_destroy(ctx, &stage2);
    wui_tk_vk_destroy_image_slot(ctx, &ext);
    wui_tk_vk_destroy_image_slot(ctx, &ext_unref);

    assert(wui_tk_gpu_render_offscreen(ctx, &scene, W, H, 1.0f, clear, gpu, BYTES) == WUI_TK_OK);
    assert_rgba_near(gpu, W, 18u, 28u, 255, 255, 255, 255, 1, "ext stale white fallback");

    free(gpu);
    wui_tk_scene_destroy(&scene);
    wui_tk_gpu_destroy(ctx);
    puts("PASS: external-vk-image");
    return 0;
#endif
}

static int case_paths_and_rect_f(void) {
    enum { W = 180, H = 140, BYTES = W * H * 4 };
    wui_tk_renderer *r = create_gpu_renderer(NULL, false);
    if (!r) {
        return SKIP;
    }

    const wui_tk_color clear = wui_tk_rgb(14, 16, 22);
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);

    /* 1. Subpixel WUI_TK_OP_RECT_F inside a node scope with nonzero origin. */
    static int node_tag;
    assert(wui_tk_scene_begin_node(&scene, &node_tag, wui_tk_vec2i_make(10, 10)) == WUI_TK_OK);
    wui_tk_scene_style rf_st = {
        .color = wui_tk_rgb(50, 160, 240),
        .blend = WUI_TK_BLEND_ALPHA,
    };
    assert(wui_tk_scene_add_rect_f_px(
               &scene, wui_tk_rect2f_make(0.0f, 0.0f, 30.0f, 20.0f), &rf_st) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&scene) == WUI_TK_OK);

    /* 2. Playhead pentagon cap (filled convex polygon) at x=[60..80], y=[10..34]. */
    const wui_tk_vec2f playhead_cap[5] = {
        { 60.0f, 10.0f },
        { 80.0f, 10.0f },
        { 80.0f, 24.0f },
        { 70.0f, 34.0f },
        { 60.0f, 24.0f },
    };
    wui_tk_scene_style cap_st = {
        .color = wui_tk_rgb(240, 60, 60),
        .blend = WUI_TK_BLEND_ALPHA,
    };
    assert(wui_tk_scene_add_path_px(
               &scene, playhead_cap, 5u, true, true, 1.0f, &cap_st) == WUI_TK_OK);

    /* 3. Filled concave L-shape polygon at x=[100..150], y=[10..60]: cutout [125..150]x[10..35]
     *    must stay clear! */
    const wui_tk_vec2f l_shape[6] = {
        { 100.0f, 10.0f },
        { 125.0f, 10.0f },
        { 125.0f, 35.0f },
        { 150.0f, 35.0f },
        { 150.0f, 60.0f },
        { 100.0f, 60.0f },
    };
    wui_tk_scene_style conc_st = {
        .color = wui_tk_rgb(60, 210, 120),
        .blend = WUI_TK_BLEND_ALPHA,
    };
    assert(wui_tk_scene_add_path_px(
               &scene, l_shape, 6u, true, true, 1.0f, &conc_st) == WUI_TK_OK);

    /* 4. Stroked open polyline (keyframe curve / diagonal) with width 3.0. */
    const wui_tk_vec2f curve[4] = {
        { 12.0f, 120.0f },
        { 50.0f, 80.0f },
        { 90.0f, 115.0f },
        { 130.0f, 75.0f },
    };
    wui_tk_scene_style line_st = {
        .color = wui_tk_rgb(250, 210, 40),
        .blend = WUI_TK_BLEND_ALPHA,
    };
    assert(wui_tk_scene_add_path_px(
               &scene, curve, 4u, false, false, 3.0f, &line_st) == WUI_TK_OK);

    /* 5. Linear gradient bar at (10, 46, 70, 14). */
    assert(wui_tk_scene_add_linear_gradient_px(
               &scene, wui_tk_rect2f_make(10.0f, 46.0f, 70.0f, 14.0f),
               wui_tk_vec2f_make(10.0f, 46.0f), wui_tk_vec2f_make(80.0f, 46.0f),
               wui_tk_rgb(255, 0, 0), wui_tk_rgb(0, 0, 255), NULL) == WUI_TK_OK);

    uint8_t *gpu = (uint8_t *)calloc(BYTES, 1u);
    assert(gpu);
    assert(wui_tk_renderer_render_offscreen(r, &scene, W, H, 1.0f, clear, 0u, gpu, BYTES) == WUI_TK_OK);

    /* Ground-truth checks. */
    assert_rgba_near(gpu, W, 25u, 20u, 50, 160, 240, 255, 1, "rect_f in node scope");
    assert_rgba_near(gpu, W, 5u, 5u, 14, 16, 22, 255, 1, "outside rect_f");
    assert_rgba_near(gpu, W, 70u, 18u, 240, 60, 60, 255, 1, "playhead cap body");
    assert_rgba_near(gpu, W, 70u, 29u, 240, 60, 60, 255, 1, "playhead cap tip");
    assert_rgba_near(gpu, W, 61u, 32u, 14, 16, 22, 255, 1, "outside playhead bevel");
    assert_rgba_near(gpu, W, 112u, 22u, 60, 210, 120, 255, 1, "concave L upper arm");
    assert_rgba_near(gpu, W, 138u, 48u, 60, 210, 120, 255, 1, "concave L lower arm");
    assert_rgba_near(gpu, W, 138u, 22u, 14, 16, 22, 255, 1, "concave L cutout empty");
    assert_rgba_near(gpu, W, 50u, 80u, 250, 210, 40, 255, 2, "polyline vertex");
    assert_rgba_near(gpu, W, 110u, 95u, 250, 210, 40, 255, 2, "polyline diagonal midpoint");
    assert_rgba_near(gpu, W, 11u, 52u, 250, 0, 5, 255, 8, "gradient left red");
    assert_rgba_near(gpu, W, 78u, 52u, 5, 0, 250, 255, 8, "gradient right blue");

#ifdef WUI_TK_ENABLE_VULKAN
    wui_tk_gpu_context *ctx = wui_tk_renderer_gpu(r);
    check_dual_fallback_parity(ctx, r, &scene, W, H, clear, gpu, "paths dual vs fallback");
#endif

#ifdef WUI_TK_ENABLE_CPU_RENDER
    /* CPU vs GPU visual parity across all float ops (allow small AA/edge rounding tolerance). */
    uint8_t *cpu = (uint8_t *)calloc(BYTES, 1u);
    assert(cpu);
    render_cpu_rgba(r, &scene, W, H, clear, cpu);
    assert_rgba_near(cpu, W, 25u, 20u, 50, 160, 240, 255, 1, "cpu rect_f");
    assert_rgba_near(cpu, W, 70u, 18u, 240, 60, 60, 255, 1, "cpu playhead cap");
    assert_rgba_near(cpu, W, 138u, 22u, 14, 16, 22, 255, 1, "cpu concave cutout");
    assert_rgba_near(cpu, W, 50u, 80u, 250, 210, 40, 255, 2, "cpu polyline vertex");
    /* Most pixels match tightly; allow small edge differences on diagonal rasterization. */
    assert_buffers_close(gpu, cpu, W, H, 8, 80u, "paths CPU vs GPU parity");

    /* Semi-transparent default-blend (WUI_TK_BLEND_PREMUL) float rect, filled path, and gradient
     * with xf.fade must match closely between CPU and Vulkan. */
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    wui_tk_scene_style semi_premul = {
        .color = wui_tk_rgba(240, 60, 40, 128),
        .blend = WUI_TK_BLEND_PREMUL,
    };
    assert(wui_tk_scene_add_rect_f_px(
               &scene, wui_tk_rect2f_make(8.0f, 8.0f, 40.0f, 30.0f), &semi_premul) == WUI_TK_OK);
    const wui_tk_vec2f tri[3] = { { 60.0f, 8.0f }, { 100.0f, 8.0f }, { 80.0f, 38.0f } };
    assert(wui_tk_scene_add_path_px(
               &scene, tri, 3u, true, true, 1.0f, &semi_premul) == WUI_TK_OK);
    wui_tk_scene_style fade_grad = {
        .blend = WUI_TK_BLEND_PREMUL,
        .xform = { .fade = 0.5f },
    };
    assert(wui_tk_scene_add_linear_gradient_px(
               &scene, wui_tk_rect2f_make(8.0f, 50.0f, 92.0f, 24.0f),
               wui_tk_vec2f_make(8.0f, 50.0f), wui_tk_vec2f_make(100.0f, 50.0f),
               wui_tk_rgb(240, 40, 40), wui_tk_rgb(40, 40, 240), &fade_grad) == WUI_TK_OK);
    assert(wui_tk_renderer_render_offscreen(r, &scene, W, H, 1.0f, clear, 0u, gpu, BYTES) == WUI_TK_OK);
    render_cpu_rgba(r, &scene, W, H, clear, cpu);
    assert_buffers_close(gpu, cpu, W, H, 2, 16u, "semi-transparent PREMUL + fade gradient CPU vs GPU");
    free(cpu);
#endif

    /* Unsupported rotated gradient reports WUI_TK_ERR_VALIDATION consistently on GPU. */
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    wui_tk_scene_style rot_grad = {
        .blend = WUI_TK_BLEND_ALPHA,
        .xform = { .xy = 0.25f, .yx = -0.25f },
    };
    assert(wui_tk_scene_add_linear_gradient_px(
               &scene, wui_tk_rect2f_make(10.0f, 10.0f, 30.0f, 20.0f),
               wui_tk_vec2f_make(10.0f, 10.0f), wui_tk_vec2f_make(40.0f, 10.0f),
               wui_tk_rgb(255, 0, 0), wui_tk_rgb(0, 0, 255), &rot_grad) == WUI_TK_OK);
    assert(wui_tk_renderer_render_offscreen(r, &scene, W, H, 1.0f, clear, 0u, gpu, BYTES) ==
           WUI_TK_ERR_VALIDATION);

    free(gpu);
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_destroy(r);
    puts("PASS: paths-and-rect-f");
    return 0;
}

static int case_vvl_steady_state(void) {
    enum { W = 128, H = 96, BYTES = W * H * 4 };
    wui_tk_font_session *fonts = make_font_session(1.0f);
    wui_tk_renderer *r = create_gpu_renderer(fonts, true);
    if (!r) {
        wui_tk_font_done_session(fonts);
        return SKIP;
    }

    uint8_t px[16] = {
        220, 40, 40, 255,  40, 220, 40, 255,
        40, 40, 220, 255,  220, 220, 40, 255,
    };
    wui_tk_image_desc idesc = {
        .width = 2u,
        .height = 2u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(px, sizeof(px)),
    };
    wui_tk_image_handle img = wui_tk_renderer_create_image(r, &idesc);
    assert(!wui_tk_image_handle_is_nil(img));

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rounded_rect_px(
               &scene, wui_tk_rect2i_make(6, 6, 116, 84), 6, wui_tk_rgb(24, 30, 40)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(12, 12, 32, 32), img,
               (wui_tk_rect2f){0}, wui_tk_rgb(255, 255, 255), 4, true) == WUI_TK_OK);
    const wui_tk_vec2f line[2] = { { 52.0f, 14.0f }, { 114.0f, 44.0f } };
    wui_tk_scene_style lst = { .color = wui_tk_rgb(255, 200, 60), .blend = WUI_TK_BLEND_ALPHA };
    assert(wui_tk_scene_add_path_px(&scene, line, 2u, false, false, 2.0f, &lst) == WUI_TK_OK);
    /* Exercise >64-vertex polygon path using reusable builder scratch buffers. */
    wui_tk_vec2f big_poly[80];
    for (int i = 0; i < 80; i++) {
        float ang = (float)i * (6.2831853f / 80.0f);
        float rad = (i % 2 == 0) ? 14.0f : 10.0f;
        big_poly[i] = wui_tk_vec2f_make(96.0f + cosf(ang) * rad, 66.0f + sinf(ang) * rad);
    }
    wui_tk_scene_style pst = { .color = wui_tk_rgb(80, 180, 240), .blend = WUI_TK_BLEND_PREMUL };
    assert(wui_tk_scene_add_path_px(&scene, big_poly, 80u, true, true, 1.0f, &pst) == WUI_TK_OK);
    wui_tk_scene_text_style tst = { .size_px = 16.0f, .color = wui_tk_rgb(240, 240, 245) };
    assert(wui_tk_scene_add_text_run_px(
               &scene, wui_tk_rect2i_make(12, 54, 100, 24), WUI_TK_LIT("OK"), &tst) == WUI_TK_OK);

    uint8_t *out = (uint8_t *)calloc(BYTES, 1u);
    uint8_t *prev = (uint8_t *)calloc(BYTES, 1u);
    assert(out && prev);

    const wui_tk_color clear = wui_tk_rgb(10, 12, 16);
    for (int f = 0; f < 10; f++) {
        assert(wui_tk_renderer_render_offscreen(r, &scene, W, H, 1.0f, clear, (uint32_t)f, out, BYTES) == WUI_TK_OK);
        if (f > 0) {
            assert(memcmp(out, prev, BYTES) == 0);
        }
        memcpy(prev, out, BYTES);
    }

    assert(wui_tk_renderer_idle_gpu(r));
    free(out);
    free(prev);
    wui_tk_renderer_retire_image(r, img);
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_destroy(r);
    wui_tk_font_done_session(fonts);
    puts("PASS: vvl-steady-state");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        int rc = 0;
#ifdef WUI_TK_ENABLE_CPU_RENDER
        rc |= case_deep_clips(false);
#endif
        rc |= case_deep_clips(true);
        rc |= case_pixel_ops_offscreen();
        rc |= case_gpu_images();
        rc |= case_external_vk_image();
        rc |= case_paths_and_rect_f();
        rc |= case_vvl_steady_state();
        return rc;
    }
    if (strcmp(argv[1], "cpu-deep-clips") == 0) return case_deep_clips(false);
    if (strcmp(argv[1], "gpu-deep-clips") == 0) return case_deep_clips(true);
    if (strcmp(argv[1], "pixel-ops-offscreen") == 0) return case_pixel_ops_offscreen();
    if (strcmp(argv[1], "gpu-images") == 0) return case_gpu_images();
    if (strcmp(argv[1], "external-vk-image") == 0) return case_external_vk_image();
    if (strcmp(argv[1], "paths-and-rect-f") == 0) return case_paths_and_rect_f();
    if (strcmp(argv[1], "vvl-steady-state") == 0) return case_vvl_steady_state();
    fprintf(stderr, "unknown case: %s\n", argv[1]);
    return 2;
}
