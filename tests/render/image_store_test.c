/* Tests for renderer-owned images: wui_tk_renderer_create_image() handles must draw the same
 * pixels on the CPU and GPU paths, follow updates and retirement, and survive GPU transitions.
 * Each case runs in its own process, selected by the first argument. A case returns 77 (the Meson
 * and CTest skip code) when it requires a GPU that the host does not provide. */

/* The checks are asserts, so keep them in release builds. */
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP 77

enum { VIEW = 32, VIEW_BYTES = VIEW * VIEW * 4 };

typedef struct rgb {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} rgb;

static const rgb k_top_left = { 220u, 40u, 40u };
static const rgb k_top_right = { 40u, 200u, 60u };
static const rgb k_bottom_left = { 40u, 60u, 220u };
static const rgb k_bottom_right = { 230u, 210u, 40u };
static const wui_tk_color k_clear = { .r = 17u, .g = 17u, .b = 18u, .a = 255u };

static wui_tk_renderer *create_cpu_renderer(void) {
    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){ .disable_gpu = true });
    assert(r != NULL);
    assert(wui_tk_renderer_gpu(r) == NULL);
    return r;
}

/* Returns NULL when no GPU context initializes. */
static wui_tk_renderer *create_gpu_renderer(void) {
    wui_tk_renderer *r = wui_tk_renderer_create(
        &(wui_tk_renderer_desc){ .gpu = { .allow_software_vulkan = true } });
    assert(r != NULL);
    if (!wui_tk_renderer_gpu(r)) {
        wui_tk_renderer_destroy(r);
        return NULL;
    }
    return r;
}

static void put_px(uint8_t *row, uint32_t x, wui_tk_image_format format, rgb c) {
    uint8_t *p = row + (size_t)x * 4u;
    if (format == WUI_TK_IMAGE_FORMAT_BGRA8) {
        p[0] = c.b;
        p[1] = c.g;
        p[2] = c.r;
    } else {
        p[0] = c.r;
        p[1] = c.g;
        p[2] = c.b;
    }
    p[3] = 255u;
}

/* Fills a dim x dim image whose four quadrants carry the k_* colors, with stride_bytes per row.
 * Padding bytes past each row receive a pattern that must never appear in a rendered pixel. */
static uint8_t *quadrant_pixels(uint32_t dim, uint32_t stride_bytes, wui_tk_image_format format) {
    uint8_t *px = (uint8_t *)malloc((size_t)stride_bytes * dim);
    assert(px != NULL);
    memset(px, 0xEE, (size_t)stride_bytes * dim);
    for (uint32_t y = 0u; y < dim; y++) {
        for (uint32_t x = 0u; x < dim; x++) {
            bool right = x >= dim / 2u;
            bool bottom = y >= dim / 2u;
            rgb c = bottom ? (right ? k_bottom_right : k_bottom_left) : (right ? k_top_right : k_top_left);
            put_px(px + (size_t)y * stride_bytes, x, format, c);
        }
    }
    return px;
}

static uint8_t *solid_pixels(uint32_t dim, rgb c) {
    uint8_t *px = (uint8_t *)malloc((size_t)dim * dim * 4u);
    assert(px != NULL);
    for (uint32_t i = 0u; i < dim * dim; i++) {
        put_px(px, i, WUI_TK_IMAGE_FORMAT_RGBA8, c);
    }
    return px;
}

static wui_tk_image_desc image_desc(uint32_t dim, uint32_t stride_bytes, wui_tk_image_format format,
                                    const uint8_t *px) {
    return (wui_tk_image_desc){
        .width = dim,
        .height = dim,
        .stride_bytes = stride_bytes,
        .format = (uint32_t)format,
        .pixels = wui_tk_bytes_from(px, (size_t)stride_bytes * dim),
    };
}

static wui_tk_image_handle create_quadrant_image(wui_tk_renderer *r, uint32_t dim) {
    uint8_t *px = quadrant_pixels(dim, dim * 4u, WUI_TK_IMAGE_FORMAT_RGBA8);
    wui_tk_image_desc desc = image_desc(dim, dim * 4u, WUI_TK_IMAGE_FORMAT_RGBA8, px);
    wui_tk_image_handle h = wui_tk_renderer_create_image(r, &desc);
    free(px);
    assert(!wui_tk_image_handle_is_nil(h));
    return h;
}

static wui_tk_image_handle create_solid_image(wui_tk_renderer *r, rgb c) {
    uint8_t *px = solid_pixels(2u, c);
    wui_tk_image_desc desc = image_desc(2u, 8u, WUI_TK_IMAGE_FORMAT_RGBA8, px);
    wui_tk_image_handle h = wui_tk_renderer_create_image(r, &desc);
    free(px);
    assert(!wui_tk_image_handle_is_nil(h));
    return h;
}

/* Records image over the integer rectangle (4, 4, 24, 24) with nearest filtering and a white tint,
 * so that every covered pixel samples a single texel on both paths. */
static void record_image(wui_tk_scene *scene, wui_tk_image_handle image) {
    assert(wui_tk_scene_reset(scene, wui_tk_rect2f_make(0.0f, 0.0f, VIEW, VIEW)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image(
        scene, wui_tk_rect2f_make(4.0f, 4.0f, 24.0f, 24.0f), image,
        wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f), wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
}

/* Renders through wui_tk_renderer_render_offscreen(), which uses the GPU when r has one. */
static void render_offscreen(wui_tk_renderer *r, const wui_tk_scene *scene, uint8_t out[VIEW_BYTES]) {
    memset(out, 0, VIEW_BYTES);
    assert(wui_tk_renderer_render_offscreen(r, scene, VIEW, VIEW, 1.0f, k_clear, 0u, out, VIEW_BYTES) == WUI_TK_OK);
}

static void xrgb_to_rgba(const uint32_t *xrgb, uint8_t out[VIEW_BYTES]) {
    for (size_t i = 0u; i < (size_t)VIEW * VIEW; i++) {
        out[i * 4u + 0u] = (uint8_t)(xrgb[i] >> 16);
        out[i * 4u + 1u] = (uint8_t)(xrgb[i] >> 8);
        out[i * 4u + 2u] = (uint8_t)xrgb[i];
        out[i * 4u + 3u] = (uint8_t)(xrgb[i] >> 24);
    }
}

/* Renders on the CPU through wui_tk_renderer_render_xrgb() and converts to RGBA8 bytes. */
static void render_cpu(wui_tk_renderer *r, const wui_tk_scene *scene, uint8_t out[VIEW_BYTES]) {
    uint32_t xrgb[VIEW * VIEW];
    memset(xrgb, 0, sizeof(xrgb));
    assert(wui_tk_renderer_render_xrgb(
        r, scene, xrgb, VIEW, VIEW, VIEW, wui_tk_rect2i_make(0, 0, 0, 0), k_clear, 1.0f, 0u) == WUI_TK_OK);
    xrgb_to_rgba(xrgb, out);
}

static void expect_rgb(const uint8_t *out, int x, int y, rgb c, const char *what) {
    const uint8_t *p = out + ((size_t)y * VIEW + (size_t)x) * 4u;
    bool ok = abs((int)p[0] - (int)c.r) <= 1 && abs((int)p[1] - (int)c.g) <= 1 && abs((int)p[2] - (int)c.b) <= 1;
    if (!ok) {
        fprintf(stderr, "%s: pixel (%d, %d) is (%u, %u, %u), expected (%u, %u, %u)\n",
                what, x, y, p[0], p[1], p[2], c.r, c.g, c.b);
    }
    assert(ok);
}

/* Samples near the image corners, where nearest and clamped bilinear sampling both return a
 * single texel, so these checks hold regardless of the filter a path applies. */
static void expect_quadrants(const uint8_t *out, const char *what) {
    expect_rgb(out, 6, 6, k_top_left, what);
    expect_rgb(out, 25, 6, k_top_right, what);
    expect_rgb(out, 6, 25, k_bottom_left, what);
    expect_rgb(out, 25, 25, k_bottom_right, what);
    expect_rgb(out, 1, 1, (rgb){ k_clear.r, k_clear.g, k_clear.b }, what);
}

/* Checks every pixel of each quadrant of the (4, 4, 24, 24) image rectangle, which holds only for
 * nearest sampling. */
static void expect_nearest_quadrants(const uint8_t *out, const char *what) {
    for (int y = 4; y < 28; y++) {
        for (int x = 4; x < 28; x++) {
            bool right = x >= 16;
            bool bottom = y >= 16;
            rgb c = bottom ? (right ? k_bottom_right : k_bottom_left) : (right ? k_top_right : k_top_left);
            expect_rgb(out, x, y, c, what);
        }
    }
}

static void expect_solid(const uint8_t *out, rgb c, const char *what) {
    expect_rgb(out, 6, 6, c, what);
    expect_rgb(out, 25, 25, c, what);
}

static const rgb k_white = { 255u, 255u, 255u };

/* Checks every pixel of the (4, 4, 24, 24) image rectangle. */
static void expect_rect(const uint8_t *out, rgb c, const char *what) {
    for (int y = 4; y < 28; y++) {
        for (int x = 4; x < 28; x++) {
            expect_rgb(out, x, y, c, what);
        }
    }
}

static void expect_same(const uint8_t *a, const uint8_t *b, int tolerance, const char *what) {
    for (size_t i = 0u; i < VIEW_BYTES; i++) {
        if (abs((int)a[i] - (int)b[i]) > tolerance) {
            size_t px = i / 4u;
            fprintf(stderr, "%s: pixel (%zu, %zu) channel %zu differs: %u versus %u\n",
                    what, px % VIEW, px / VIEW, i % 4u, a[i], b[i]);
            assert(false);
        }
    }
}

/* A renderer image draws on the CPU path through both CPU entry points. */
static int test_cpu_draw(void) {
    wui_tk_renderer *r = create_cpu_renderer();
    wui_tk_image_handle image = create_quadrant_image(r, 2u);
    wui_tk_scene scene = {0};
    record_image(&scene, image);

    uint8_t offscreen[VIEW_BYTES];
    uint8_t xrgb[VIEW_BYTES];
    render_offscreen(r, &scene, offscreen);
    render_cpu(r, &scene, xrgb);
    expect_quadrants(offscreen, "CPU render_offscreen");
    expect_quadrants(xrgb, "CPU render_xrgb");
    expect_same(offscreen, xrgb, 0, "CPU render_offscreen versus render_xrgb");

    wui_tk_renderer_retire_image(r, image);
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_destroy(r);
    return 0;
}

/* The CPU and GPU paths of one renderer draw the same scene with the same image within a small
 * per-channel tolerance. A solid image keeps the comparison independent of filtering. */
static int test_gpu_parity(void) {
    wui_tk_renderer *r = create_gpu_renderer();
    if (!r) {
        fprintf(stderr, "gpu-parity: skipped, no GPU context\n");
        return SKIP;
    }
    wui_tk_image_handle solid = create_solid_image(r, k_bottom_left);
    wui_tk_scene scene = {0};
    record_image(&scene, solid);
    uint8_t gpu[VIEW_BYTES];
    uint8_t cpu[VIEW_BYTES];
    render_offscreen(r, &scene, gpu);
    render_cpu(r, &scene, cpu);
    expect_rect(gpu, k_bottom_left, "GPU solid image");
    expect_rect(cpu, k_bottom_left, "CPU solid image");
    expect_same(gpu, cpu, 2, "GPU versus CPU, solid image");

    wui_tk_image_handle quadrants = create_quadrant_image(r, 2u);
    record_image(&scene, quadrants);
    render_offscreen(r, &scene, gpu);
    render_cpu(r, &scene, cpu);
    expect_quadrants(gpu, "GPU quadrant image");
    expect_quadrants(cpu, "CPU quadrant image");

    wui_tk_renderer_retire_image(r, quadrants);
    wui_tk_renderer_retire_image(r, solid);
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_destroy(r);
    return 0;
}

/* An image recorded with linear_filter false samples the nearest texel on both paths, so a 2x2
 * image scaled up draws four solid quadrants and the CPU and GPU output agree. */
static int test_nearest_filter(void) {
    wui_tk_renderer *cpu_r = create_cpu_renderer();
    wui_tk_image_handle image = create_quadrant_image(cpu_r, 2u);
    wui_tk_scene scene = {0};
    record_image(&scene, image);
    uint8_t cpu[VIEW_BYTES];
    render_cpu(cpu_r, &scene, cpu);
    expect_nearest_quadrants(cpu, "CPU nearest");
    wui_tk_renderer_retire_image(cpu_r, image);
    wui_tk_renderer_destroy(cpu_r);

    wui_tk_renderer *r = create_gpu_renderer();
    if (!r) {
        fprintf(stderr, "nearest-filter: GPU part skipped, no GPU context\n");
        wui_tk_scene_destroy(&scene);
        return 0;
    }
    image = create_quadrant_image(r, 2u);
    record_image(&scene, image);
    uint8_t gpu[VIEW_BYTES];
    render_offscreen(r, &scene, gpu);
    render_cpu(r, &scene, cpu);
    expect_nearest_quadrants(gpu, "GPU nearest");
    expect_nearest_quadrants(cpu, "CPU nearest on a GPU renderer");
    expect_same(gpu, cpu, 2, "GPU versus CPU, nearest");

    wui_tk_renderer_retire_image(r, image);
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_destroy(r);
    return 0;
}

static void check_updates(wui_tk_renderer *r, bool gpu, const char *backend) {
    char what[96];
    wui_tk_image_handle image = create_solid_image(r, k_top_left);
    wui_tk_scene scene = {0};
    record_image(&scene, image);
    uint8_t out[VIEW_BYTES];

    render_cpu(r, &scene, out);
    snprintf(what, sizeof(what), "%s CPU before update", backend);
    expect_solid(out, k_top_left, what);
    if (gpu) {
        render_offscreen(r, &scene, out);
        snprintf(what, sizeof(what), "%s GPU before update", backend);
        expect_solid(out, k_top_left, what);
    }

    uint8_t *px = solid_pixels(2u, k_top_right);
    wui_tk_image_desc desc = image_desc(2u, 8u, WUI_TK_IMAGE_FORMAT_RGBA8, px);
    assert(wui_tk_renderer_update_image(r, image, &desc) == WUI_TK_OK);
    free(px);
    render_cpu(r, &scene, out);
    snprintf(what, sizeof(what), "%s CPU after same-size update", backend);
    expect_solid(out, k_top_right, what);
    if (gpu) {
        render_offscreen(r, &scene, out);
        snprintf(what, sizeof(what), "%s GPU after same-size update", backend);
        expect_solid(out, k_top_right, what);
    }

    px = quadrant_pixels(4u, 16u, WUI_TK_IMAGE_FORMAT_RGBA8);
    desc = image_desc(4u, 16u, WUI_TK_IMAGE_FORMAT_RGBA8, px);
    assert(wui_tk_renderer_update_image(r, image, &desc) == WUI_TK_OK);
    free(px);
    render_cpu(r, &scene, out);
    snprintf(what, sizeof(what), "%s CPU after resizing update", backend);
    expect_quadrants(out, what);
    if (gpu) {
        render_offscreen(r, &scene, out);
        snprintf(what, sizeof(what), "%s GPU after resizing update", backend);
        expect_quadrants(out, what);
    }

    wui_tk_renderer_retire_image(r, image);
    wui_tk_scene_destroy(&scene);
}

static int run_cpu_and_optional_gpu(
    const char *name, void (*check)(wui_tk_renderer *r, bool gpu, const char *backend)) {
    wui_tk_renderer *cpu = create_cpu_renderer();
    check(cpu, false, "CPU renderer");
    wui_tk_renderer_destroy(cpu);

    wui_tk_renderer *gpu = create_gpu_renderer();
    if (!gpu) {
        fprintf(stderr, "%s: GPU part skipped, no GPU context\n", name);
        return 0;
    }
    check(gpu, true, "GPU renderer");
    wui_tk_renderer_destroy(gpu);
    return 0;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static void check_retained_images(void) {
    wui_tk_renderer *owner = create_cpu_renderer();
    wui_tk_renderer *other = create_cpu_renderer();
    wui_tk_image_handle image = create_solid_image(owner, k_top_left);
    wui_tk_image_handle foreign = create_solid_image(other, k_top_right);
    wui_tk_scene scene = {0};
    wui_tk_rect2i bounds = wui_tk_rect2i_make(4, 4, 24, 24);
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, VIEW, VIEW)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(&scene, bounds, image, (wui_tk_rect2f){0},
                                     wui_tk_rgb(255, 255, 255), 0, false) == WUI_TK_OK);
    const wui_tk_damage empty = {0};
    const wui_tk_grid_view slot = {0};
    wui_tk_grid_frame frame = {
        .ui = &scene, .ui_damage = &empty, .grid_slots = &slot,
        .base = wui_tk_color_to_argb32(k_clear), .cpu_only = true,
    };
    wui_tk_framebuffer_history history[2] = {0};
    uint32_t pixels[2][VIEW * VIEW];
    uint8_t out[VIEW_BYTES];
    wui_tk_framebuffer fb[2];
    for (unsigned i = 0; i < 2; i++) {
        fb[i] = (wui_tk_framebuffer){
            .size = { VIEW, VIEW }, .history = &history[i], .pixels = pixels[i], .fresh = true,
        };
        frame.grid_slot_count = i;
        wui_tk_renderer_draw_grid(owner, &fb[i], &frame);
        xrgb_to_rgba(pixels[i], out);
        expect_rect(out, k_top_left, "initial retained image");
        fb[i].fresh = false;
        wui_tk_grid_result idle = wui_tk_renderer_draw_grid(owner, &fb[i], &frame);
        assert(wui_tk_damage_is_empty(&idle.damage));
    }

    uint8_t px[4];
    put_px(px, 0u, WUI_TK_IMAGE_FORMAT_RGBA8, k_bottom_right);
    wui_tk_image_desc desc = image_desc(1u, 4u, WUI_TK_IMAGE_FORMAT_RGBA8, px);
    assert(wui_tk_renderer_update_image(owner, image, &desc) == WUI_TK_OK);
    assert(wui_tk_renderer_update_image(other, foreign, &desc) == WUI_TK_OK);
    for (unsigned i = 0; i < 2; i++) {
        frame.grid_slot_count = i;
        wui_tk_grid_result update = wui_tk_renderer_draw_grid(owner, &fb[i], &frame);
        xrgb_to_rgba(pixels[i], out);
        expect_rect(out, k_bottom_right, "updated retained image");
        assert(update.damage.count == 1 && wui_tk_rect2i_eq(update.damage.rects[0], bounds));
        wui_tk_grid_result idle = wui_tk_renderer_draw_grid(owner, &fb[i], &frame);
        assert(wui_tk_damage_is_empty(&idle.damage));
    }

    frame.grid_slot_count = 0;
    wui_tk_renderer_draw_grid(other, &fb[0], &frame);
    xrgb_to_rgba(pixels[0], out);
    expect_rect(out, k_white, "foreign renderer reusing a framebuffer");
    wui_tk_renderer_retire_image(owner, image);
    frame.grid_slot_count = 1;
    wui_tk_renderer_draw_grid(owner, &fb[1], &frame);
    xrgb_to_rgba(pixels[1], out);
    expect_rect(out, k_white, "retired retained image");
    wui_tk_framebuffer_history_release(&history[0]);
    wui_tk_framebuffer_history_release(&history[1]);
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_destroy(other);
    wui_tk_renderer_destroy(owner);
}
#endif

/* An update, including one that changes the image size, changes what later renders draw on both
 * paths. */
static int test_update(void) {
#ifdef WUI_TK_ENABLE_CELL_GRID
    check_retained_images();
#endif
    return run_cpu_and_optional_gpu("update", check_updates);
}

static void check_owner(wui_tk_renderer *r, bool gpu, const char *backend) {
    wui_tk_renderer *other = create_cpu_renderer();
    wui_tk_image_handle local = create_solid_image(r, k_top_left);
    wui_tk_image_handle foreign = create_solid_image(other, k_top_right);
    assert(local.index == foreign.index);
    wui_tk_scene scene = {0};
    record_image(&scene, foreign);
    uint8_t out[VIEW_BYTES];
    render_cpu(r, &scene, out);
    expect_rect(out, k_white, backend);
    if (gpu) {
        render_offscreen(r, &scene, out);
        expect_rect(out, k_white, backend);
    }
    uint8_t px[4];
    put_px(px, 0u, WUI_TK_IMAGE_FORMAT_RGBA8, k_bottom_right);
    wui_tk_image_desc desc = image_desc(1u, 4u, WUI_TK_IMAGE_FORMAT_RGBA8, px);
    assert(wui_tk_renderer_update_image(r, foreign, &desc) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_renderer_retire_image(r, foreign);
    render_cpu(other, &scene, out);
    expect_solid(out, k_top_right, "foreign image remains live on its owner");
    record_image(&scene, local);
    render_cpu(r, &scene, out);
    expect_solid(out, k_top_left, "the matching local slot remains intact");
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_retire_image(r, local);
    wui_tk_renderer_retire_image(other, foreign);
    wui_tk_renderer_destroy(other);
}

static void check_retire(wui_tk_renderer *r, bool gpu, const char *backend) {
    char what[96];
    wui_tk_image_handle retired = create_solid_image(r, k_top_left);
    wui_tk_scene stale = {0};
    record_image(&stale, retired);
    wui_tk_renderer_retire_image(r, retired);

    uint8_t out[VIEW_BYTES];
    render_cpu(r, &stale, out);
    snprintf(what, sizeof(what), "%s CPU stale handle after retirement", backend);
    expect_rect(out, k_white, what);
    if (gpu) {
        render_offscreen(r, &stale, out);
        snprintf(what, sizeof(what), "%s GPU stale handle after retirement", backend);
        expect_rect(out, k_white, what);
        wui_tk_gpu_context *ctx = wui_tk_renderer_gpu(r);
        assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
        wui_tk_gpu_collect_retirements(ctx);
    }

    /* Create new images until one lands on the retired index, so the stale handle has a live image
     * to alias. */
    wui_tk_image_handle fresh[64];
    uint32_t fresh_count = 0u;
    bool reused = false;
    while (fresh_count < 64u && !reused) {
        wui_tk_image_handle h = create_solid_image(r, k_top_right);
        fresh[fresh_count++] = h;
        reused = h.index == retired.index;
        if (reused) {
            assert(h.generation != retired.generation);
        }
    }
    if (!reused) {
        fprintf(stderr, "%s: note, no new image reused index %u\n", backend, retired.index);
    }
    render_cpu(r, &stale, out);
    snprintf(what, sizeof(what), "%s CPU stale handle after index reuse", backend);
    expect_rect(out, k_white, what);
    if (gpu) {
        render_offscreen(r, &stale, out);
        snprintf(what, sizeof(what), "%s GPU stale handle after index reuse", backend);
        expect_rect(out, k_white, what);
    }

    for (uint32_t i = 0u; i < fresh_count; i++) {
        wui_tk_renderer_retire_image(r, fresh[i]);
    }
    wui_tk_scene_destroy(&stale);
}

/* A scene that still references a retired image draws the white fallback texture times its tint,
 * before and after a new image reuses the retired index, because retained scenes outlive the
 * images they name. */
static int test_retire(void) {
    run_cpu_and_optional_gpu("owner", check_owner);
    return run_cpu_and_optional_gpu("retire", check_retire);
}

/* Renderer images outlive the GPU context: an image created with a GPU keeps drawing on the CPU
 * after wui_tk_renderer_drop_gpu() and on the GPU after wui_tk_renderer_start_gpu(), including an
 * update made while the GPU was dropped. */
static int test_gpu_transitions(void) {
    wui_tk_renderer *r = create_gpu_renderer();
    if (!r) {
        fprintf(stderr, "gpu-transitions: skipped, no GPU context\n");
        return SKIP;
    }
    wui_tk_image_handle image = create_quadrant_image(r, 2u);
    wui_tk_scene scene = {0};
    record_image(&scene, image);
    uint8_t out[VIEW_BYTES];

    render_offscreen(r, &scene, out);
    expect_quadrants(out, "GPU before drop");

    wui_tk_renderer_drop_gpu(r);
    assert(wui_tk_renderer_gpu(r) == NULL);
    render_offscreen(r, &scene, out);
    expect_quadrants(out, "CPU after drop");

    assert(wui_tk_renderer_start_gpu(r));
    assert(wui_tk_renderer_gpu(r) != NULL);
    render_offscreen(r, &scene, out);
    expect_quadrants(out, "GPU after restart");

    wui_tk_renderer_drop_gpu(r);
    uint8_t *px = solid_pixels(2u, k_bottom_right);
    wui_tk_image_desc desc = image_desc(2u, 8u, WUI_TK_IMAGE_FORMAT_RGBA8, px);
    assert(wui_tk_renderer_update_image(r, image, &desc) == WUI_TK_OK);
    free(px);
    render_offscreen(r, &scene, out);
    expect_solid(out, k_bottom_right, "CPU after update without GPU");
    assert(wui_tk_renderer_start_gpu(r));
    render_offscreen(r, &scene, out);
    expect_solid(out, k_bottom_right, "GPU after update without GPU");

    wui_tk_renderer_retire_image(r, image);
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_destroy(r);
    return 0;
}

/* wui_tk_render_scene_cpu() has no renderer and therefore no image store, so a renderer handle
 * is unknown to it and draws the white fallback texture times its tint instead of the image. */
static int test_free_function(void) {
    wui_tk_renderer *r = create_cpu_renderer();
    wui_tk_image_handle image = create_quadrant_image(r, 2u);
    wui_tk_scene scene = {0};
    record_image(&scene, image);

    uint32_t xrgb[VIEW * VIEW];
    assert(wui_tk_render_scene_cpu(
        &scene, NULL, xrgb, VIEW, VIEW, VIEW, wui_tk_rect2i_make(0, 0, 0, 0),
        k_clear, 1.0f, 0u) == WUI_TK_OK);
    uint8_t out[VIEW_BYTES];
    xrgb_to_rgba(xrgb, out);
    expect_rect(out, k_white, "wui_tk_render_scene_cpu with a renderer handle");

    wui_tk_renderer_retire_image(r, image);
    wui_tk_scene_destroy(&scene);
    wui_tk_renderer_destroy(r);
    return 0;
}

static void check_formats(wui_tk_renderer *r, bool gpu, const char *backend) {
    char what[96];
    /* A padded stride checks that rows start at stride_bytes and that padding is never sampled. */
    const uint32_t stride = 2u * 4u + 8u;
    const wui_tk_image_format formats[2] = { WUI_TK_IMAGE_FORMAT_RGBA8, WUI_TK_IMAGE_FORMAT_BGRA8 };
    const char *names[2] = { "RGBA8", "BGRA8" };
    for (int f = 0; f < 2; f++) {
        uint8_t *px = quadrant_pixels(2u, stride, formats[f]);
        wui_tk_image_desc desc = image_desc(2u, stride, formats[f], px);
        wui_tk_image_handle image = wui_tk_renderer_create_image(r, &desc);
        assert(!wui_tk_image_handle_is_nil(image));
        wui_tk_scene scene = {0};
        record_image(&scene, image);
        uint8_t out[VIEW_BYTES];
        render_cpu(r, &scene, out);
        snprintf(what, sizeof(what), "%s CPU %s", backend, names[f]);
        expect_quadrants(out, what);
        if (gpu) {
            uint8_t gpu_out[VIEW_BYTES];
            render_offscreen(r, &scene, gpu_out);
            snprintf(what, sizeof(what), "%s GPU %s", backend, names[f]);
            expect_quadrants(gpu_out, what);

            /* The renderer store interprets the descriptor the way wui_tk_gpu_create_image() does. */
            wui_tk_gpu_context *ctx = wui_tk_renderer_gpu(r);
            wui_tk_image_handle direct = wui_tk_gpu_create_image(ctx, &desc);
            assert(!wui_tk_image_handle_is_nil(direct));
            wui_tk_scene direct_scene = {0};
            record_image(&direct_scene, direct);
            uint8_t direct_out[VIEW_BYTES];
            render_offscreen(r, &direct_scene, direct_out);
            snprintf(what, sizeof(what), "%s %s renderer image versus wui_tk_gpu_create_image", backend, names[f]);
            expect_same(gpu_out, direct_out, 0, what);
            wui_tk_gpu_retire_image(ctx, direct);
            wui_tk_scene_destroy(&direct_scene);
        }
        wui_tk_renderer_retire_image(r, image);
        wui_tk_scene_destroy(&scene);
        free(px);
    }

    uint8_t single[2 * 2 * 2];
    memset(single, 0x40, sizeof(single));
    wui_tk_image_desc r8 = {
        .width = 2u, .height = 2u, .stride_bytes = 2u, .format = WUI_TK_IMAGE_FORMAT_R8,
        .pixels = wui_tk_bytes_from(single, 4u),
    };
    wui_tk_image_desc r16f = {
        .width = 2u, .height = 2u, .stride_bytes = 4u, .format = WUI_TK_IMAGE_FORMAT_R16F,
        .pixels = wui_tk_bytes_from(single, sizeof(single)),
    };
    assert(wui_tk_image_handle_is_nil(wui_tk_renderer_create_image(r, &r8)));
    assert(wui_tk_image_handle_is_nil(wui_tk_renderer_create_image(r, &r16f)));
}

/* Renderer images accept RGBA8 and BGRA8 with the stride and channel order of
 * wui_tk_gpu_create_image() and reject single-channel formats that the CPU path cannot draw. */
static int test_formats(void) {
    return run_cpu_and_optional_gpu("formats", check_formats);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s CASE\n", argv[0]);
        return 2;
    }
    static const struct {
        const char *name;
        int (*run)(void);
    } cases[] = {
        { "cpu-draw", test_cpu_draw },
        { "gpu-parity", test_gpu_parity },
        { "nearest-filter", test_nearest_filter },
        { "update", test_update },
        { "retire", test_retire },
        { "gpu-transitions", test_gpu_transitions },
        { "free-function", test_free_function },
        { "formats", test_formats },
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (strcmp(argv[1], cases[i].name) == 0) {
            return cases[i].run();
        }
    }
    fprintf(stderr, "unrecognized case: %s\n", argv[1]);
    return 2;
}
