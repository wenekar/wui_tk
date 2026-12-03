/* Regression tests for GPU image handle lifetimes, GPU image filtering, and the renderer glyph
 * atlas view. Each case runs in its own process, selected by the first argument, because the
 * shared font system is process-global. A case returns 77 (the Meson and CTest skip code) when it
 * requires a GPU or a font that the host does not provide. */

/* The checks are asserts, so keep them in release builds. */
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/arena.h"
#include "wui_tk/gpu.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#include "font/internal/shared.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP 77

enum { VIEW_DIM = 16 };

static wui_tk_gpu_context *create_gpu(void) {
    wui_tk_gpu_desc desc = { .allow_software_vulkan = true };
    return wui_tk_gpu_create(&desc);
}

static void fill_rgba(uint8_t *px, size_t count, uint8_t r, uint8_t g, uint8_t b) {
    for (size_t i = 0u; i < count; i++) {
        px[i * 4u + 0u] = r;
        px[i * 4u + 1u] = g;
        px[i * 4u + 2u] = b;
        px[i * 4u + 3u] = 255u;
    }
}

static wui_tk_image_handle create_solid_image(wui_tk_gpu_context *ctx, uint8_t r, uint8_t g, uint8_t b) {
    uint8_t px[4 * 4 * 4];
    fill_rgba(px, 16u, r, g, b);
    wui_tk_image_desc desc = {
        .width = 4u,
        .height = 4u,
        .stride_bytes = 16u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(px, sizeof(px)),
    };
    return wui_tk_gpu_create_image(ctx, &desc);
}

/* Draws image over the whole VIEW_DIM x VIEW_DIM viewport with a white tint and reads it back. */
static void render_image(wui_tk_gpu_context *ctx, wui_tk_image_handle image,
                         uint8_t out[VIEW_DIM * VIEW_DIM * 4]) {
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_DIM, VIEW_DIM)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image(
        &scene, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_DIM, VIEW_DIM), image,
        wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f), wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
    memset(out, 0, VIEW_DIM * VIEW_DIM * 4);
    assert(wui_tk_gpu_render_offscreen(
        ctx, &scene, VIEW_DIM, VIEW_DIM, 1.0f, wui_tk_rgb(17, 17, 18), out, VIEW_DIM * VIEW_DIM * 4) == WUI_TK_OK);
    wui_tk_scene_destroy(&scene);
}

static const uint8_t *center_px(const uint8_t *rgba) {
    return rgba + ((size_t)(VIEW_DIM / 2) * VIEW_DIM + VIEW_DIM / 2) * 4u;
}

static bool rgb_near(const uint8_t *px, uint8_t r, uint8_t g, uint8_t b) {
    return abs((int)px[0] - (int)r) <= 1 && abs((int)px[1] - (int)g) <= 1 && abs((int)px[2] - (int)b) <= 1;
}

static void expect_image_color(wui_tk_gpu_context *ctx, wui_tk_image_handle image,
                               uint8_t r, uint8_t g, uint8_t b, const char *what) {
    uint8_t out[VIEW_DIM * VIEW_DIM * 4];
    render_image(ctx, image, out);
    const uint8_t *p = center_px(out);
    if (!rgb_near(p, r, g, b)) {
        fprintf(stderr, "%s: got (%u, %u, %u), expected (%u, %u, %u)\n",
                what, p[0], p[1], p[2], r, g, b);
    }
    assert(rgb_near(p, r, g, b));
}

/* Checks that a stale handle drew the white fallback texture times its white tint, not the image
 * that reused its index. */
static void expect_fallback(const uint8_t *out, const char *when) {
    for (size_t i = 0u; i < (size_t)VIEW_DIM * VIEW_DIM; i++) {
        const uint8_t *p = out + i * 4u;
        if (!rgb_near(p, 255u, 255u, 255u)) {
            fprintf(stderr, "stale-image: %s the stale handle drew (%u, %u, %u) at pixel %zu, "
                    "expected the white fallback\n", when, p[0], p[1], p[2], i);
        }
        assert(rgb_near(p, 255u, 255u, 255u));
    }
}

/* A retired image handle must draw the white fallback texture times its tint, both after its
 * retirement completes and after the GPU context reuses its pool index for a new image: the
 * generation in the handle exists to reject such stale handles, and a retained scene can keep a
 * handle after the application retires the image. */
static int test_stale_image(void) {
    wui_tk_gpu_context *ctx = create_gpu();
    if (!ctx) {
        fprintf(stderr, "stale-image: skipped, no GPU context\n");
        return SKIP;
    }

    wui_tk_image_handle green = create_solid_image(ctx, 0u, 255u, 0u);
    assert(!wui_tk_image_handle_is_nil(green));
    expect_image_color(ctx, green, 0u, 255u, 0u, "live image");

    wui_tk_gpu_retire_image(ctx, green);
    assert(!wui_tk_gpu_is_image_valid(ctx, green));
    assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
    wui_tk_gpu_collect_retirements(ctx);
    assert(wui_tk_gpu_pending_retirement_count(ctx) == 0u);

    uint8_t out[VIEW_DIM * VIEW_DIM * 4];
    render_image(ctx, green, out);
    expect_fallback(out, "after retirement");

    /* Allocate red images until one lands on the retired index, so the stale handle has a live
     * image to alias. */
    wui_tk_image_handle reds[64];
    uint32_t red_count = 0u;
    bool reused = false;
    while (red_count < 64u && !reused) {
        wui_tk_image_handle red = create_solid_image(ctx, 255u, 0u, 0u);
        assert(!wui_tk_image_handle_is_nil(red));
        reds[red_count++] = red;
        reused = red.index == green.index;
        if (reused) {
            assert(red.generation != green.generation);
        }
    }
    if (!reused) {
        fprintf(stderr, "stale-image: note, no new image reused index %u\n", green.index);
    }
    render_image(ctx, green, out);
    expect_fallback(out, "after index reuse");

    for (uint32_t i = 0u; i < red_count; i++) {
        wui_tk_gpu_retire_image(ctx, reds[i]);
    }
    wui_tk_gpu_destroy(ctx);
    return 0;
}

/* An image recorded with linear_filter false must sample the nearest texel on the GPU scene path,
 * as the CPU path does, so a 2x2 image scaled up draws four solid quadrants. */
static int test_nearest_filter(void) {
    wui_tk_gpu_context *ctx = create_gpu();
    if (!ctx) {
        fprintf(stderr, "nearest-filter: skipped, no GPU context\n");
        return SKIP;
    }
    static const uint8_t quadrant_rgb[4][3] = {
        { 220u, 40u, 40u }, { 40u, 200u, 60u }, { 40u, 60u, 220u }, { 230u, 210u, 40u },
    };
    uint8_t px[2 * 2 * 4];
    for (int i = 0; i < 4; i++) {
        px[i * 4 + 0] = quadrant_rgb[i][0];
        px[i * 4 + 1] = quadrant_rgb[i][1];
        px[i * 4 + 2] = quadrant_rgb[i][2];
        px[i * 4 + 3] = 255u;
    }
    wui_tk_image_desc desc = {
        .width = 2u,
        .height = 2u,
        .stride_bytes = 8u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(px, sizeof(px)),
    };
    wui_tk_image_handle image = wui_tk_gpu_create_image(ctx, &desc);
    assert(!wui_tk_image_handle_is_nil(image));

    uint8_t out[VIEW_DIM * VIEW_DIM * 4];
    render_image(ctx, image, out);
    for (int y = 0; y < VIEW_DIM; y++) {
        for (int x = 0; x < VIEW_DIM; x++) {
            const uint8_t *want = quadrant_rgb[(y >= VIEW_DIM / 2 ? 2 : 0) + (x >= VIEW_DIM / 2 ? 1 : 0)];
            const uint8_t *p = out + ((size_t)y * VIEW_DIM + (size_t)x) * 4u;
            if (!rgb_near(p, want[0], want[1], want[2])) {
                fprintf(stderr, "nearest-filter: pixel (%d, %d) is (%u, %u, %u), expected (%u, %u, %u)\n",
                        x, y, p[0], p[1], p[2], want[0], want[1], want[2]);
            }
            assert(rgb_near(p, want[0], want[1], want[2]));
        }
    }

    wui_tk_gpu_retire_image(ctx, image);
    wui_tk_gpu_destroy(ctx);
    return 0;
}

#ifdef WUI_TK_ENABLE_CPU_RENDER
static const char *find_test_font(void) {
    const char *env = getenv("WUI_TK_TEST_INTER_REGULAR_TTF");
    if (env != NULL && env[0] != '\0') {
        return env;
    }
    static const char *const paths[] = {
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
    };
    for (size_t i = 0u; i < sizeof(paths) / sizeof(paths[0]); i++) {
        FILE *fp = fopen(paths[i], "rb");
        if (fp != NULL) {
            fclose(fp);
            return paths[i];
        }
    }
    return NULL;
}

static uint32_t atlas_width(wui_tk_font_system *fonts) {
    wui_tk_glyph_atlas atlas;
    memset(&atlas, 0, sizeof(atlas));
    assert(wui_tk_font_get_atlas(fonts, &atlas) == WUI_TK_OK);
    return atlas.width;
}

enum { ATLAS_W = 240, ATLAS_H = 48 };

static void render_glyphs_xrgb(wui_tk_renderer *r, const wui_tk_scene *scene, uint32_t *out) {
    memset(out, 0, (size_t)ATLAS_W * ATLAS_H * sizeof(uint32_t));
    assert(wui_tk_renderer_render_xrgb(
        r, scene, out, ATLAS_W, ATLAS_H, ATLAS_W, wui_tk_rect2i_make(0, 0, 0, 0),
        wui_tk_rgb(20, 22, 26), 1.0f, 0u) == WUI_TK_OK);
}

/* A CPU render must sample the current glyph atlas even when the atlas grew after the last
 * explicit synchronization: growth frees the pixel buffer that the earlier synchronization
 * captured, so a stored view would read freed memory and stale dimensions. */
static int test_atlas_lifetime(void) {
    const char *font_path = find_test_font();
    if (font_path == NULL) {
        fprintf(stderr, "atlas-lifetime: skipped, no test font found\n");
        return SKIP;
    }
    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    wui_tk_font_system *fonts = wui_tk_font_shared_system(session);
    assert(fonts != NULL);
    wui_tk_font_system_clear(fonts);
    assert(wui_tk_font_add_file(fonts, WUI_TK_FONT_REGULAR, wui_tk_cstr(font_path), NULL, NULL) == WUI_TK_OK);

    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .fonts = session,
    });
    assert(r != NULL);
    wui_tk_arena arena = {0};
    wui_tk_shaped_glyph *glyphs = NULL;
    uint32_t glyph_count = 0u;

    /* Rasterize a few glyphs first so that the synchronization captures allocated atlas pixels. */
    assert(wui_tk_font_shape_run_arena(
        fonts, WUI_TK_FONT_REGULAR, 14.0f, wui_tk_vec2f_make(0.0f, 20.0f), WUI_TK_LIT("Seed"),
        0.0f, &arena, &glyphs, &glyph_count, NULL) == WUI_TK_OK);
    assert(glyph_count > 0u);
    assert(wui_tk_renderer_sync_font_atlas(r) == WUI_TK_OK);
    uint32_t synced_width = atlas_width(fonts);

    char printable[95];
    for (int c = 33; c < 127; c++) {
        printable[c - 33] = (char)c;
    }
    printable[94] = '\0';
    for (float size = 24.0f; size <= 256.0f && atlas_width(fonts) == synced_width; size += 16.0f) {
        assert(wui_tk_font_shape_run_arena(
            fonts, WUI_TK_FONT_REGULAR, size, wui_tk_vec2f_make(0.0f, size), wui_tk_cstr(printable),
            0.0f, &arena, &glyphs, &glyph_count, NULL) == WUI_TK_OK);
    }
    assert(atlas_width(fonts) > synced_width);

    assert(wui_tk_font_shape_run_arena(
        fonts, WUI_TK_FONT_REGULAR, 16.0f, wui_tk_vec2f_make(8.0f, 30.0f), WUI_TK_LIT("Atlas growth 0123"),
        0.0f, &arena, &glyphs, &glyph_count, NULL) == WUI_TK_OK);
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, ATLAS_W, ATLAS_H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_shaped_glyphs(&scene, glyphs, glyph_count, wui_tk_rgb(240, 240, 240)) == WUI_TK_OK);

    uint32_t *without_sync = (uint32_t *)malloc((size_t)ATLAS_W * ATLAS_H * sizeof(uint32_t));
    uint32_t *with_sync = (uint32_t *)malloc((size_t)ATLAS_W * ATLAS_H * sizeof(uint32_t));
    assert(without_sync != NULL && with_sync != NULL);
    render_glyphs_xrgb(r, &scene, without_sync);
    assert(wui_tk_renderer_sync_font_atlas(r) == WUI_TK_OK);
    render_glyphs_xrgb(r, &scene, with_sync);

    uint32_t lit = 0u;
    for (size_t i = 0u; i < (size_t)ATLAS_W * ATLAS_H; i++) {
        if ((with_sync[i] & 0xFFu) > 128u) {
            lit++;
        }
    }
    assert(lit >= 20u);
    if (memcmp(without_sync, with_sync, (size_t)ATLAS_W * ATLAS_H * sizeof(uint32_t)) != 0) {
        fprintf(stderr, "atlas-lifetime: render before re-synchronization differs from render after it\n");
    }
    assert(memcmp(without_sync, with_sync, (size_t)ATLAS_W * ATLAS_H * sizeof(uint32_t)) == 0);

    free(without_sync);
    free(with_sync);
    wui_tk_scene_destroy(&scene);
    wui_tk_arena_destroy(&arena);
    wui_tk_renderer_destroy(r);
    wui_tk_font_done_session(session);
    return 0;
}
#endif

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s CASE\n", argv[0]);
        return 2;
    }
    const char *name = argv[1];
    if (strcmp(name, "stale-image") == 0) {
        return test_stale_image();
    }
    if (strcmp(name, "nearest-filter") == 0) {
        return test_nearest_filter();
    }
    if (strcmp(name, "atlas-lifetime") == 0) {
#ifdef WUI_TK_ENABLE_CPU_RENDER
        return test_atlas_lifetime();
#else
        fprintf(stderr, "atlas-lifetime: skipped, CPU rendering is disabled\n");
        return SKIP;
#endif
    }
    fprintf(stderr, "unrecognized case: %s\n", name);
    return 2;
}
