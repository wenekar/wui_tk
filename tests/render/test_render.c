/* Unit and offscreen rendering tests for wui_tk GPU, CPU SIMD, and cell-grid renderers. */

/* The checks are asserts, so keep them in release builds. */
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/arena.h"
#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/palette.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#include "base/png.h"
#include "font/internal/shared.h"
#include "render/internal/gpu_atlas.h"

#include <assert.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>

static void assert_pixel_near(const uint8_t *rgba, uint32_t w, uint32_t x, uint32_t y,
                              uint8_t er, uint8_t eg, uint8_t eb, uint8_t ea, int tol) {
    const uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
    int dr = abs((int)p[0] - (int)er);
    int dg = abs((int)p[1] - (int)eg);
    int db = abs((int)p[2] - (int)eb);
    int da = abs((int)p[3] - (int)ea);
    if (!(dr <= tol && dg <= tol && db <= tol && da <= tol)) {
        fprintf(stderr, "pixel mismatch at (%u, %u): got (%u, %u, %u, %u), expected (%u, %u, %u, %u)\n",
                x, y, p[0], p[1], p[2], p[3], er, eg, eb, ea);
    }
    assert(dr <= tol && dg <= tol && db <= tol && da <= tol);
}

typedef struct late_latch_state {
    uint32_t calls;
    uint32_t last_time_ms;
    float shift_x;
} late_latch_state;

static void on_late_latch(void *user, wui_tk_scene *scene, uint32_t frame_time_ms) {
    late_latch_state *st = (late_latch_state *)user;
    st->calls++;
    st->last_time_ms = frame_time_ms;
    if (scene && scene->xform_count > 1u) {
        scene->xforms[1].dx += st->shift_x;
    }
}

static void build_test_atlas(uint8_t *atlas_px, uint32_t w, uint32_t h,
                             wui_tk_glyph_atlas_view *out_view) {
    memset(atlas_px, 0, (size_t)w * (size_t)h);
    /* Paint a crisp 16x16 glyph block at [8..24) x [8..24). */
    for (uint32_t y = 8u; y < 24u; y++) {
        for (uint32_t x = 8u; x < 24u; x++) {
            bool border = (x < 11u || x >= 21u || y < 11u || (y >= 15u && y < 18u));
            atlas_px[(size_t)y * w + x] = border ? 255u : 64u;
        }
    }
    *out_view = (wui_tk_glyph_atlas_view){
        .width = w,
        .height = h,
        .format = WUI_TK_GLYPH_ATLAS_R8,
        .stride_bytes = w,
        .pixels = wui_tk_bytes_from(atlas_px, (size_t)w * (size_t)h),
        .upload_serial = 1u,
    };
}

static void populate_demo_scene(wui_tk_scene *scene, wui_tk_rect2f viewport) {
    assert(wui_tk_scene_reset(scene, viewport) == WUI_TK_OK);

    /* Shadow behind rounded rect */
    assert(wui_tk_scene_add_shadow(
        scene, wui_tk_rect2f_make(24.0f, 24.0f, 120.0f, 60.0f),
        8.0f, 10.0f, wui_tk_rgba(0, 0, 0, 140)) == WUI_TK_OK);

    /* Rounded SDF rect with border */
    assert(wui_tk_scene_add_rect(
        scene, wui_tk_rect2f_make(24.0f, 24.0f, 120.0f, 60.0f),
        wui_tk_rgb(44, 102, 188), 8.0f, wui_tk_rgb(220, 230, 245), 2.0f,
        WUI_TK_CORNER_ALL) == WUI_TK_OK);

    /* Rotatable chevron */
    assert(wui_tk_scene_add_chevron(
        scene, wui_tk_vec2f_make(190.0f, 54.0f), 20.0f, 0.0f,
        wui_tk_rgb(240, 240, 245), 2.5f) == WUI_TK_OK);

    /* NLE playhead cap */
    assert(wui_tk_scene_add_playhead_cap(
        scene, wui_tk_vec2f_make(250.0f, 24.0f), 20.0f, 24.0f,
        wui_tk_rgb(235, 76, 76)) == WUI_TK_OK);

    /* Glyph quad referencing [8..24) x [8..24) inside a 64x64 atlas */
    wui_tk_instance glyph = {0};
    glyph.x = 32.0f;
    glyph.y = 112.0f;
    glyph.width = 32.0f;
    glyph.height = 32.0f;
    glyph.uv_min_x = wui_tk_to_unorm16(8.0f / 64.0f);
    glyph.uv_min_y = wui_tk_to_unorm16(8.0f / 64.0f);
    glyph.uv_max_x = wui_tk_to_unorm16(24.0f / 64.0f);
    glyph.uv_max_y = wui_tk_to_unorm16(24.0f / 64.0f);
    glyph.fill_from = wui_tk_rgb(245, 220, 80);
    glyph.fill_to = glyph.fill_from;
    glyph.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_GLYPH, 0u);
    glyph.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);
    assert(wui_tk_scene_add_instance(scene, glyph) == WUI_TK_OK);

    /* Waveform rect */
    wui_tk_waveform_draw wf = { 0u, 32u, 0.0f, 0.25f };
    assert(wui_tk_scene_add_waveform(
        scene, wui_tk_rect2f_make(96.0f, 112.0f, 128.0f, 36.0f),
        wf, wui_tk_rgb(102, 204, 153), 1.0f) == WUI_TK_OK);

    /* Spinner */
    assert(wui_tk_scene_add_spinner(
        scene, wui_tk_vec2f_make(264.0f, 130.0f), 14.0f, 3.0f,
        wui_tk_rgb(90, 170, 255)) == WUI_TK_OK);

    assert(wui_tk_scene_is_valid(scene));
}

static void test_gpu_fallback_texture_and_retirement(wui_tk_gpu_context *ctx) {
    /* 1. Handle {0, 0} fallback texture lookup -> 1x1 white multiplied by tint. */
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 64.0f, 64.0f)) == WUI_TK_OK);

    wui_tk_instance nil_tex = {0};
    nil_tex.x = 8.0f;
    nil_tex.y = 8.0f;
    nil_tex.width = 32.0f;
    nil_tex.height = 32.0f;
    nil_tex.uv_max_x = 65535u;
    nil_tex.uv_max_y = 65535u;
    nil_tex.fill_from = wui_tk_rgb(40, 120, 200);
    nil_tex.fill_to = nil_tex.fill_from;
    nil_tex.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_TEXTURED, WUI_TK_CORNER_NONE);
    nil_tex.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);
    assert(wui_tk_scene_add_instance(&scene, nil_tex) == WUI_TK_OK);

    uint8_t buf[64 * 64 * 4];
    memset(buf, 0, sizeof(buf));
    wui_tk_color clear = wui_tk_rgb(17, 17, 18);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, 64u, 64u, 1.0f, clear, buf, sizeof(buf)) == WUI_TK_OK);
    assert_pixel_near(buf, 64u, 24u, 24u, 40, 120, 200, 255, 1);
    assert_pixel_near(buf, 64u, 2u, 2u, 17, 17, 18, 255, 1);

    /* 2. Create real RGBA8 image, render, update, retire, and verify retirement ring cleanup. */
    uint8_t img_px[4 * 4 * 4];
    for (size_t i = 0u; i < 16u; i++) {
        img_px[i * 4u + 0u] = 200u;
        img_px[i * 4u + 1u] = 50u;
        img_px[i * 4u + 2u] = 80u;
        img_px[i * 4u + 3u] = 255u;
    }
    wui_tk_image_desc idesc = {
        .width = 4u,
        .height = 4u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(img_px, sizeof(img_px)),
    };
    wui_tk_image_handle img = wui_tk_gpu_create_image(ctx, &idesc);
    assert(!wui_tk_image_handle_is_nil(img));
    assert(wui_tk_gpu_is_image_valid(ctx, img));

    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 64.0f, 64.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image(
        &scene, wui_tk_rect2f_make(12.0f, 12.0f, 24.0f, 24.0f),
        img, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, 64u, 64u, 1.0f, clear, buf, sizeof(buf)) == WUI_TK_OK);
    assert_pixel_near(buf, 64u, 24u, 24u, 200, 50, 80, 255, 1);

    /* Update RGBA8 image pixels in-place and re-verify rendered pixel color. */
    for (size_t i = 0u; i < 16u; i++) {
        img_px[i * 4u + 0u] = 30u;
        img_px[i * 4u + 1u] = 210u;
        img_px[i * 4u + 2u] = 110u;
        img_px[i * 4u + 3u] = 255u;
    }
    idesc.pixels = wui_tk_bytes_from(img_px, sizeof(img_px));
    assert(wui_tk_gpu_update_image(ctx, img, &idesc) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, 64u, 64u, 1.0f, clear, buf, sizeof(buf)) == WUI_TK_OK);
    assert_pixel_near(buf, 64u, 24u, 24u, 30, 210, 110, 255, 1);

    /* Invalid external VkImageView descriptor safely returns nil handle. */
    wui_tk_external_vk_image_desc bad_ext = {0};
    assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external_vk(ctx, &bad_ext)));
    assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external_vk(ctx, NULL)));

    /* Retire handle -> becomes invalid immediately; retirement ring collects on completion. */
    wui_tk_gpu_retire_image(ctx, img);
    assert(!wui_tk_gpu_is_image_valid(ctx, img));
    assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
    wui_tk_gpu_collect_retirements(ctx);
    assert(wui_tk_gpu_pending_retirement_count(ctx) == 0u);

    /* Rendering again with the stale handle safely falls back to 1x1 white (white * white). */
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, 64u, 64u, 1.0f, clear, buf, sizeof(buf)) == WUI_TK_OK);
    assert_pixel_near(buf, 64u, 24u, 24u, 255, 255, 255, 255, 1);

    wui_tk_scene_destroy(&scene);
}

/* Two images whose pool indices differ by the dynamic slot span prefer the same texture slot.
 * The resolver must move the later image to a free slot so both quads sample their own image. */
static void test_gpu_texture_slot_collision(wui_tk_gpu_context *ctx) {
    const uint32_t span = WUI_TK_TEX_SLOT_PROGRAM_MONITOR - WUI_TK_TEX_SLOT_FIRST_DYNAMIC;
    uint8_t red_px[4] = { 220u, 30u, 40u, 255u };
    uint8_t blue_px[4] = { 30u, 60u, 210u, 255u };
    wui_tk_image_desc red_desc = {
        .width = 1u,
        .height = 1u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(red_px, sizeof(red_px)),
    };
    wui_tk_image_desc blue_desc = red_desc;
    blue_desc.pixels = wui_tk_bytes_from(blue_px, sizeof(blue_px));

    wui_tk_image_handle red = wui_tk_gpu_create_image(ctx, &red_desc);
    assert(!wui_tk_image_handle_is_nil(red));

    /* Allocate until an image lands span indices after red; free-list holes come first. */
    enum { MAX_FILLERS = 256 };
    wui_tk_image_handle fillers[MAX_FILLERS];
    uint32_t filler_count = 0u;
    wui_tk_image_handle blue = wui_tk_image_handle_nil();
    while (filler_count < MAX_FILLERS) {
        wui_tk_image_handle h = wui_tk_gpu_create_image(ctx, &blue_desc);
        assert(!wui_tk_image_handle_is_nil(h));
        if (h.index == red.index + span) {
            blue = h;
            break;
        }
        fillers[filler_count++] = h;
    }
    assert(!wui_tk_image_handle_is_nil(blue));

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 64.0f, 32.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image(
        &scene, wui_tk_rect2f_make(0.0f, 0.0f, 32.0f, 32.0f),
        red, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
    assert(wui_tk_scene_add_image(
        &scene, wui_tk_rect2f_make(32.0f, 0.0f, 32.0f, 32.0f),
        blue, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);

    uint8_t buf[64 * 32 * 4];
    memset(buf, 0, sizeof(buf));
    wui_tk_color clear = wui_tk_rgb(0, 0, 0);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, 64u, 32u, 1.0f, clear, buf, sizeof(buf)) == WUI_TK_OK);
    assert_pixel_near(buf, 64u, 16u, 16u, 220, 30, 40, 255, 1);
    assert_pixel_near(buf, 64u, 48u, 16u, 30, 60, 210, 255, 1);

    wui_tk_scene_destroy(&scene);
    wui_tk_gpu_retire_image(ctx, red);
    wui_tk_gpu_retire_image(ctx, blue);
    for (uint32_t i = 0u; i < filler_count; i++) {
        wui_tk_gpu_retire_image(ctx, fillers[i]);
    }
    assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
    wui_tk_gpu_collect_retirements(ctx);
    assert(wui_tk_gpu_pending_retirement_count(ctx) == 0u);
}

/* An external slot draw names only its slot, so it must not sample the owned image whose pool
 * index equals the slot number; with no texture bound to the slot it draws white. A caller that
 * reads the slot back and sets anim_start_ms to an image index, as a host does for its monitor
 * slots, draws that image. */
static void test_gpu_external_slot_draw(wui_tk_gpu_context *ctx) {
    const uint32_t slot = WUI_TK_TEX_SLOT_PROGRAM_MONITOR;
    uint8_t green_px[4] = { 20u, 200u, 60u, 255u };
    wui_tk_image_desc desc = {
        .width = 1u,
        .height = 1u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(green_px, sizeof(green_px)),
    };
    enum { MAX_FILLERS = 256 };
    wui_tk_image_handle fillers[MAX_FILLERS];
    uint32_t filler_count = 0u;
    wui_tk_image_handle at_slot = wui_tk_image_handle_nil();
    while (filler_count < MAX_FILLERS) {
        wui_tk_image_handle h = wui_tk_gpu_create_image(ctx, &desc);
        assert(!wui_tk_image_handle_is_nil(h));
        if (h.index == slot) {
            at_slot = h;
            break;
        }
        fillers[filler_count++] = h;
    }
    assert(!wui_tk_image_handle_is_nil(at_slot));

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 64.0f, 32.0f)) == WUI_TK_OK);
    for (uint32_t i = 0u; i < 2u; i++) {
        assert(wui_tk_scene_add_external_image(
            &scene, wui_tk_rect2f_make((float)i * 32.0f, 0.0f, 32.0f, 32.0f), (uint16_t)slot, 0u,
            wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f), wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
    }
    uint8_t buf[64 * 32 * 4];
    memset(buf, 0, sizeof(buf));
    assert(wui_tk_gpu_render_offscreen(
        ctx, &scene, 64u, 32u, 1.0f, wui_tk_rgb(0, 0, 0), buf, sizeof(buf)) == WUI_TK_OK);
    assert_pixel_near(buf, 64u, 16u, 16u, 255, 255, 255, 255, 1);
    assert_pixel_near(buf, 64u, 48u, 16u, 255, 255, 255, 255, 1);

    wui_tk_instance *host = &scene.instances[scene.instance_count - 1u];
    assert(host->anim_start_ms == 0u);
    assert(wui_tk_unpack_texture_slot(host->easing_and_texture) == slot);
    host->anim_start_ms = at_slot.index;
    assert(wui_tk_gpu_render_offscreen(
        ctx, &scene, 64u, 32u, 1.0f, wui_tk_rgb(0, 0, 0), buf, sizeof(buf)) == WUI_TK_OK);
    assert_pixel_near(buf, 64u, 16u, 16u, 255, 255, 255, 255, 1);
    assert_pixel_near(buf, 64u, 48u, 16u, 20, 200, 60, 255, 1);

    wui_tk_scene_destroy(&scene);
    wui_tk_gpu_retire_image(ctx, at_slot);
    for (uint32_t i = 0u; i < filler_count; i++) {
        wui_tk_gpu_retire_image(ctx, fillers[i]);
    }
    assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
    wui_tk_gpu_collect_retirements(ctx);
    assert(wui_tk_gpu_pending_retirement_count(ctx) == 0u);
}

static uint8_t spill_color(uint32_t i, uint32_t channel) {
    return channel == 0u ? (uint8_t)(10u + 6u * i)
         : channel == 1u ? (uint8_t)(250u - 5u * i)
                         : (uint8_t)((37u * i + 11u) % 256u);
}

/* One image for each of the 28 preferred dynamic slots plus three more fill every slot through
 * 31, so the extras spill into slots 29, 30, and 31. Draws that name only those slots, with
 * nothing bound to them, must show white whether they come before or after the images, and
 * every image must keep its own color. */
static void test_gpu_explicit_slots_after_spill(wui_tk_gpu_context *ctx) {
    enum { SPAN = 28, EXTRA = 3, DRAWN = SPAN + EXTRA, MAX_IMAGES = 512, COLS = 10, CELL = 8,
           GRID_W = COLS * CELL, GRID_H = 4 * CELL };
    static uint8_t buf[GRID_W * GRID_H * 4];
    static wui_tk_image_handle all[MAX_IMAGES];
    uint32_t all_count = 0u;
    wui_tk_image_handle drawn[DRAWN];
    uint32_t drawn_count = 0u;
    uint32_t extra_count = 0u;
    bool covered[SPAN] = { false };
    while (drawn_count < DRAWN) {
        assert(all_count < MAX_IMAGES);
        uint32_t i = drawn_count;
        uint8_t px[4] = { spill_color(i, 0u), spill_color(i, 1u), spill_color(i, 2u), 255u };
        wui_tk_image_desc d = {
            .width = 1u,
            .height = 1u,
            .format = WUI_TK_IMAGE_FORMAT_RGBA8,
            .pixels = wui_tk_bytes_from(px, sizeof(px)),
        };
        wui_tk_image_handle h = wui_tk_gpu_create_image(ctx, &d);
        assert(!wui_tk_image_handle_is_nil(h));
        all[all_count++] = h;
        uint32_t pref = (h.index - 1u) % SPAN;
        if (!covered[pref]) {
            covered[pref] = true;
            drawn[drawn_count++] = h;
        } else if (extra_count < EXTRA) {
            extra_count++;
            drawn[drawn_count++] = h;
        }
    }

    const uint8_t slots[3] = { WUI_TK_TEX_SLOT_PROGRAM_MONITOR, WUI_TK_TEX_SLOT_SOURCE_MONITOR,
                               WUI_TK_TEX_SLOT_THUMBNAIL_ARRAY };
    for (uint32_t explicit_first = 0u; explicit_first < 2u; explicit_first++) {
        wui_tk_scene scene = {0};
        assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, GRID_W, GRID_H)) == WUI_TK_OK);
        for (uint32_t pass = 0u; pass < 2u; pass++) {
            if ((pass == 0u) == (explicit_first == 1u)) {
                for (uint32_t e = 0u; e < 3u; e++) {
                    uint32_t cell = DRAWN + e;
                    assert(wui_tk_scene_add_external_image(
                        &scene, wui_tk_rect2f_make((float)((cell % COLS) * CELL), (float)((cell / COLS) * CELL), CELL, CELL),
                        slots[e], 0u, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
                        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
                }
            } else {
                for (uint32_t i = 0u; i < DRAWN; i++) {
                    assert(wui_tk_scene_add_image(
                        &scene, wui_tk_rect2f_make((float)((i % COLS) * CELL), (float)((i / COLS) * CELL), CELL, CELL),
                        drawn[i], wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
                        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
                }
            }
        }
        memset(buf, 0, sizeof(buf));
        assert(wui_tk_gpu_render_offscreen(
            ctx, &scene, GRID_W, GRID_H, 1.0f, wui_tk_rgb(0, 0, 0), buf, sizeof(buf)) == WUI_TK_OK);
        for (uint32_t i = 0u; i < DRAWN; i++) {
            assert_pixel_near(buf, GRID_W, (i % COLS) * CELL + CELL / 2, (i / COLS) * CELL + CELL / 2,
                              spill_color(i, 0u), spill_color(i, 1u), spill_color(i, 2u), 255, 1);
        }
        for (uint32_t e = 0u; e < 3u; e++) {
            uint32_t cell = DRAWN + e;
            assert_pixel_near(buf, GRID_W, (cell % COLS) * CELL + CELL / 2, (cell / COLS) * CELL + CELL / 2,
                              255, 255, 255, 255, 1);
        }
        wui_tk_scene_destroy(&scene);
    }

    for (uint32_t i = 0u; i < all_count; i++) {
        wui_tk_gpu_retire_image(ctx, all[i]);
    }
    assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
    wui_tk_gpu_collect_retirements(ctx);
    assert(wui_tk_gpu_pending_retirement_count(ctx) == 0u);
}

/* wui_tk_gpu_register_external checks the fields every backend shares the same way: context,
 * size, flags, and reserved. A descriptor shaped for the other backend is refused. The
 * superseded Vulkan call still accepts a zero size on Vulkan, as it always has. Nothing here is
 * drawn, so the non-null placeholder handles are never dereferenced. */
static void test_gpu_register_external_rejects(wui_tk_gpu_context *ctx) {
    void *placeholder = (void *)(uintptr_t)0x1000u;
    wui_tk_external_image_desc zero = {0};
    assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(NULL, &zero)));
    assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(ctx, NULL)));
    assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(ctx, &zero)));

    wui_tk_external_image_desc vk_shaped = {
        .view = placeholder,
        .layout = 5u, /* VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL */
        .width = 4u,
        .height = 4u,
    };
    wui_tk_external_image_desc d = vk_shaped;
    d.width = 0u;
    assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(ctx, &d)));
    d = vk_shaped;
    d.height = 0u;
    assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(ctx, &d)));
    d = vk_shaped;
    d.flags = 1u;
    assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(ctx, &d)));
    d = vk_shaped;
    d.reserved = 1u;
    assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(ctx, &d)));

    if (wui_tk_gpu_backend(ctx) == WUI_TK_GPU_BACKEND_VULKAN) {
        /* Metal-shaped: an image and no view. */
        wui_tk_external_image_desc mtl_shaped = { .image = placeholder, .width = 4u, .height = 4u };
        assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(ctx, &mtl_shaped)));

        wui_tk_external_vk_image_desc legacy = { .vk_image_view = placeholder, .vk_image_layout = 5u };
        wui_tk_image_handle h = wui_tk_gpu_register_external_vk(ctx, &legacy);
        assert(!wui_tk_image_handle_is_nil(h));
        wui_tk_gpu_retire_image(ctx, h);
        assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
        wui_tk_gpu_collect_retirements(ctx);
        assert(wui_tk_gpu_pending_retirement_count(ctx) == 0u);
    } else {
        /* A view is never valid on Metal, so the Vulkan-shaped descriptor and the superseded
         * Vulkan call are refused before anything is messaged. */
        assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(ctx, &vk_shaped)));
        wui_tk_external_vk_image_desc legacy = {
            .vk_image_view = placeholder, .vk_image_layout = 5u, .width = 4u, .height = 4u,
        };
        assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external_vk(ctx, &legacy)));
    }
}

static void test_gpu_offscreen_smoke_and_stability(wui_tk_gpu_context *ctx) {
    const uint32_t W = 320u;
    const uint32_t H = 180u;
    const size_t bytes = (size_t)W * (size_t)H * 4u;

    uint8_t atlas_px[64u * 64u];
    wui_tk_glyph_atlas_view atlas = {0};
    build_test_atlas(atlas_px, 64u, 64u, &atlas);
    assert(wui_tk_gpu_sync_glyph_atlas(ctx, &atlas) == WUI_TK_OK);

    uint16_t peaks[32];
    for (uint32_t i = 0u; i < 32u; i++) {
        peaks[i] = (uint16_t)(16000u + (i % 8u) * 6000u);
    }
    assert(wui_tk_gpu_upload_waveform_peaks(ctx, peaks, 32u) == WUI_TK_OK);

    wui_tk_scene scene = {0};
    populate_demo_scene(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H));

    uint8_t *gpu_px = (uint8_t *)calloc(1u, bytes);
    assert(gpu_px != NULL);
    wui_tk_color clear = wui_tk_rgb(20, 22, 26);

    assert(wui_tk_gpu_render_offscreen_at(
        ctx, &scene, W, H, 1.0f, clear, 250u, gpu_px, bytes) == WUI_TK_OK);

    /* Verify non-zero deterministic RGBA output across primitives. */
    assert_pixel_near(gpu_px, W, 2u, 2u, 20, 22, 26, 255, 1);        /* clear */
    assert_pixel_near(gpu_px, W, 84u, 54u, 44, 102, 188, 255, 2);    /* rounded rect fill */
    assert_pixel_near(gpu_px, W, 250u, 32u, 235, 76, 76, 255, 2);    /* playhead cap */
    assert_pixel_near(gpu_px, W, 193u, 54u, 240, 240, 245, 255, 2);  /* chevron tip interior */
    assert_pixel_near(gpu_px, W, 34u, 114u, 245, 220, 80, 255, 2);   /* glyph solid border */
    assert_pixel_near(gpu_px, W, 160u, 130u, 102, 204, 153, 255, 2); /* waveform center */

    assert(wui_tk_png_write_rgba8(
        "/tmp/wui_tk_render_smoke.png", gpu_px,
        wui_tk_vec2i_make((int32_t)W, (int32_t)H), (int32_t)(W * 4u)));

    /* Verify 10-frame cursor hover/drag stability using rebased retained slices. */
    wui_tk_slice hover_slice = {0};
    assert(wui_tk_slice_reset(&hover_slice, wui_tk_rect2f_make(0.0f, 0.0f, 160.0f, 80.0f)) == WUI_TK_OK);
    assert(wui_tk_slice_add_rect(
        &hover_slice, wui_tk_rect2f_make(4.0f, 4.0f, 120.0f, 36.0f),
        wui_tk_rgb(60, 110, 210), 6.0f, wui_tk_rgb(230, 235, 245), 1.5f,
        WUI_TK_CORNER_ALL) == WUI_TK_OK);
    assert(wui_tk_slice_add_chevron(
        &hover_slice, wui_tk_vec2f_make(140.0f, 22.0f), 16.0f, 90.0f,
        wui_tk_rgb(240, 240, 245), 2.0f) == WUI_TK_OK);
    assert(wui_tk_slice_add_playhead_cap(
        &hover_slice, wui_tk_vec2f_make(60.0f, 46.0f), 14.0f, 18.0f,
        wui_tk_rgb(240, 80, 80)) == WUI_TK_OK);
    assert(wui_tk_slice_is_valid(&hover_slice));

    uint8_t *ref_frame = (uint8_t *)calloc(1u, bytes);
    uint8_t *cur_frame = (uint8_t *)calloc(1u, bytes);
    assert(ref_frame != NULL && cur_frame != NULL);

    for (uint32_t frame = 0u; frame < 10u; frame++) {
        wui_tk_scene steady = {0};
        assert(wui_tk_scene_reset(&steady, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
        assert(wui_tk_slice_commit_translated(
            &steady, &hover_slice, wui_tk_vec2f_make(40.0f, 30.0f),
            wui_tk_rect2f_make(40.0f, 30.0f, 160.0f, 80.0f)) == WUI_TK_OK);
        assert(wui_tk_gpu_render_offscreen_at(
            ctx, &steady, W, H, 1.0f, clear, 1000u + frame * 16u,
            frame == 0u ? ref_frame : cur_frame, bytes) == WUI_TK_OK);
        if (frame > 0u) {
            int diffs = 0;
            for (size_t i = 0u; i < bytes; i++) {
                if (ref_frame[i] != cur_frame[i]) {
                    diffs++;
                }
            }
            assert(diffs == 0);
        }
        wui_tk_scene_destroy(&steady);
    }

    /* Verify late-latch hook transforms slot without mutating caller scene. */
    wui_tk_scene latch_scene = {0};
    assert(wui_tk_scene_reset(&latch_scene, wui_tk_rect2f_make(0.0f, 0.0f, 128.0f, 64.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_push_xform(&latch_scene, wui_tk_xform_translate(10.0f, 10.0f), true) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
        &latch_scene, wui_tk_rect2f_make(0.0f, 0.0f, 20.0f, 20.0f),
        wui_tk_rgb(255, 64, 64), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f, 0u) == WUI_TK_OK);
    assert(wui_tk_scene_pop_xform(&latch_scene) == WUI_TK_OK);

    late_latch_state ll = { 0u, 0u, 40.0f };
    wui_tk_gpu_set_late_latch(ctx, on_late_latch, &ll);
    assert(wui_tk_gpu_render_offscreen_at(
        ctx, &latch_scene, 128u, 64u, 1.0f, clear, 777u, cur_frame, 128u * 64u * 4u) == WUI_TK_OK);
    wui_tk_gpu_set_late_latch(ctx, NULL, NULL);
    assert(ll.calls == 1u && ll.last_time_ms == 777u);
    assert(fabsf(latch_scene.xforms[1].dx - 10.0f) < 1e-5f);
    assert_pixel_near(cur_frame, 128u, 60u, 20u, 255, 64, 64, 255, 1);

    free(ref_frame);
    free(cur_frame);
    free(gpu_px);
    wui_tk_scene_destroy(&latch_scene);
    wui_tk_slice_destroy(&hover_slice);
    wui_tk_scene_destroy(&scene);
}

static void bbox_of_non_clear(const uint8_t *rgba, uint32_t w, uint32_t h,
                              wui_tk_color clear, int32_t *out_min_x, int32_t *out_min_y,
                              int32_t *out_max_x, int32_t *out_max_y) {
    int32_t x0 = (int32_t)w, y0 = (int32_t)h, x1 = -1, y1 = -1;
    for (uint32_t y = 0u; y < h; y++) {
        for (uint32_t x = 0u; x < w; x++) {
            const uint8_t *p = rgba + ((size_t)y * w + x) * 4u;
            if (abs((int)p[0] - (int)clear.r) > 2 ||
                abs((int)p[1] - (int)clear.g) > 2 ||
                abs((int)p[2] - (int)clear.b) > 2) {
                if ((int32_t)x < x0) x0 = (int32_t)x;
                if ((int32_t)y < y0) y0 = (int32_t)y;
                if ((int32_t)x > x1) x1 = (int32_t)x;
                if ((int32_t)y > y1) y1 = (int32_t)y;
            }
        }
    }
    *out_min_x = x0;
    *out_min_y = y0;
    *out_max_x = x1;
    *out_max_y = y1;
}

#ifdef WUI_TK_ENABLE_CPU_RENDER

static void test_cpu_render_and_gpu_parity(wui_tk_gpu_context *gpu_ctx) {
    int best_isa = wui_tk_render_isa_best();
    int resolved = wui_tk_render_isa_resolve(WUI_TK_ISA_AUTO);
    assert(resolved == best_isa);
    assert(!wui_tk_str_is_empty(wui_tk_render_isa_name(resolved)));

    const uint32_t W = 320u;
    const uint32_t H = 180u;
    const size_t bytes = (size_t)W * (size_t)H * 4u;

    uint8_t atlas_px[64u * 64u];
    wui_tk_glyph_atlas_view atlas = {0};
    build_test_atlas(atlas_px, 64u, 64u, &atlas);

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
        &scene, wui_tk_rect2f_make(24.0f, 24.0f, 120.0f, 60.0f),
        wui_tk_rgb(44, 102, 188), 8.0f, wui_tk_rgb(220, 230, 245), 2.0f,
        WUI_TK_CORNER_ALL) == WUI_TK_OK);
    assert(wui_tk_scene_add_chevron(
        &scene, wui_tk_vec2f_make(190.0f, 54.0f), 20.0f, 0.0f,
        wui_tk_rgb(240, 240, 245), 2.5f) == WUI_TK_OK);
    assert(wui_tk_scene_add_playhead_cap(
        &scene, wui_tk_vec2f_make(250.0f, 24.0f), 20.0f, 24.0f,
        wui_tk_rgb(235, 76, 76)) == WUI_TK_OK);

    wui_tk_instance glyph = {0};
    glyph.x = 32.0f;
    glyph.y = 112.0f;
    glyph.width = 32.0f;
    glyph.height = 32.0f;
    glyph.uv_min_x = wui_tk_to_unorm16(8.0f / 64.0f);
    glyph.uv_min_y = wui_tk_to_unorm16(8.0f / 64.0f);
    glyph.uv_max_x = wui_tk_to_unorm16(24.0f / 64.0f);
    glyph.uv_max_y = wui_tk_to_unorm16(24.0f / 64.0f);
    glyph.fill_from = wui_tk_rgb(245, 220, 80);
    glyph.fill_to = glyph.fill_from;
    glyph.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_GLYPH, 0u);
    assert(wui_tk_scene_add_instance(&scene, glyph) == WUI_TK_OK);

    wui_tk_renderer_desc rdesc = { .disable_gpu = true };
    wui_tk_renderer *cpu_r = wui_tk_renderer_create(&rdesc);
    assert(cpu_r != NULL);
    assert(wui_tk_renderer_gpu(cpu_r) == NULL);
    assert(wui_tk_renderer_sync_glyph_atlas(cpu_r, &atlas) == WUI_TK_OK);

    uint8_t *cpu_px = (uint8_t *)calloc(1u, bytes);
    uint8_t *gpu_px = (uint8_t *)calloc(1u, bytes);
    assert(cpu_px != NULL && gpu_px != NULL);

    wui_tk_color clear = wui_tk_rgb(20, 22, 26);
    assert(wui_tk_renderer_render_offscreen(
        cpu_r, &scene, W, H, 1.0f, clear, 0u, cpu_px, bytes) == WUI_TK_OK);
    assert_pixel_near(cpu_px, W, 84u, 54u, 44, 102, 188, 255, 2);
    assert_pixel_near(cpu_px, W, 250u, 32u, 235, 76, 76, 255, 2);
    assert_pixel_near(cpu_px, W, 34u, 114u, 245, 220, 80, 255, 2);

    if (gpu_ctx) {
        assert(wui_tk_gpu_sync_glyph_atlas(gpu_ctx, &atlas) == WUI_TK_OK);
        assert(wui_tk_gpu_render_offscreen_at(
            gpu_ctx, &scene, W, H, 1.0f, clear, 0u, gpu_px, bytes) == WUI_TK_OK);

        int32_t cx0, cy0, cx1, cy1;
        int32_t gx0, gy0, gx1, gy1;
        bbox_of_non_clear(cpu_px, W, H, clear, &cx0, &cy0, &cx1, &cy1);
        bbox_of_non_clear(gpu_px, W, H, clear, &gx0, &gy0, &gx1, &gy1);
        assert(abs(cx0 - gx0) <= 1 && abs(cy0 - gy0) <= 1);
        assert(abs(cx1 - gx1) <= 1 && abs(cy1 - gy1) <= 1);
    }

    free(cpu_px);
    free(gpu_px);
    wui_tk_renderer_destroy(cpu_r);
    wui_tk_scene_destroy(&scene);
}
#endif

#ifdef WUI_TK_ENABLE_CELL_GRID
static void test_cell_grid_planner(void) {
    uint64_t old_keys[4] = { 101u, 102u, 103u, 104u };
    uint64_t new_keys[4] = { 102u, 103u, 104u, 105u };
    wui_tk_plan_span old_ui[5] = { {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0} };
    wui_tk_damage ui_dmg = {0};

    wui_tk_plan_row rows_out[4] = {0};
    wui_tk_plan_move moves_out[4] = {0};
    wui_tk_plan_window windows_out[WUI_TK_GRID_PLAN_WINDOWS_MAX(4)] = {0};

    wui_tk_plan_input in = {
        .canvas = wui_tk_vec2i_make(160, 80),
        .grid = wui_tk_rect2i_make(0, 0, 160, 80),
        .old_keys = old_keys,
        .new_keys = new_keys,
        .old_ui = old_ui,
        .ui_damage = &ui_dmg,
        .rows = 4,
        .ch = 20,
        .invalid = false,
    };
    wui_tk_plan_output out = {
        .rows = rows_out,
        .moves = moves_out,
        .windows = windows_out,
    };
    wui_tk_grid_plan_frame(&in, &out);
    assert(!out.all);
    assert(out.shift == -1);
    assert(out.n_moves == 1);
    assert(out.moves[0].dst == 0 && out.moves[0].src == 1 && out.moves[0].count == 3);
    assert(rows_out[3].op == WUI_TK_PLAN_PAINT);

    wui_tk_grid_surface surf = {0};
    wui_tk_grid_surface_init(&surf);
    assert(wui_tk_grid_surface_reserve(&surf, 4));
    wui_tk_grid_surface_key k = {0};
    wui_tk_grid_surface_commit(&surf, &k, 4, new_keys, old_ui, NULL);
    assert(surf.valid);
    wui_tk_grid_surface_release(&surf);
}
#endif

static const char *resolve_render_ttf(const char *env_name, bool bold, bool *out_is_inter) {
    const char *env = getenv(env_name);
    if (env != NULL && env[0] != '\0') {
        if (out_is_inter) *out_is_inter = true;
        return env;
    }
    if (out_is_inter) *out_is_inter = false;
    static const char *const k_reg[] = {
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf"
    };
    static const char *const k_bold[] = {
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
        "C:/Windows/Fonts/segoeuib.ttf",
        "C:/Windows/Fonts/arialbd.ttf"
    };
    const char *const *list = bold ? k_bold : k_reg;
    size_t count = bold ? (sizeof(k_bold) / sizeof(k_bold[0])) : (sizeof(k_reg) / sizeof(k_reg[0]));
    for (size_t i = 0u; i < count; i++) {
        FILE *fp = fopen(list[i], "rb");
        if (fp != NULL) {
            fclose(fp);
            return list[i];
        }
    }
    return NULL;
}

/* Clearing the shared font system also disables its system fallback, which leaves it in the state
 * of a newly created font system without faces. */
static wui_tk_font_system *empty_shared_fonts(void) {
    wui_tk_font_shared_system_destroy();
    wui_tk_font_system *fonts = wui_tk_font_shared_system();
    assert(fonts != NULL);
    wui_tk_font_system_clear(fonts);
    return fonts;
}

static void test_sequence1_12px_bold_gpu_crispness_and_capture(wui_tk_gpu_context *ctx) {
    bool bold_is_inter = false;
    const char *bold_path = resolve_render_ttf("WUI_TK_TEST_INTER_BOLD_TTF", true, &bold_is_inter);
    if (bold_path == NULL) {
        return;
    }

    wui_tk_font_system *fonts = empty_shared_fonts();
    wui_tk_font_set_hint_style(fonts, WUI_TK_FONT_HINT_AUTO);
    wui_tk_font_set_aa_mode(fonts, WUI_TK_FONT_AA_AUTO);
    assert(wui_tk_font_add_file(
        fonts, WUI_TK_FONT_BOLD, wui_tk_cstr(bold_path), NULL, NULL) == WUI_TK_OK);

    wui_tk_arena arena = {0};
    wui_tk_shaped_glyph *glyphs = NULL;
    uint32_t count = 0u;
    assert(wui_tk_font_shape_run_arena(
        fonts, WUI_TK_FONT_BOLD, 12.0f, wui_tk_vec2f_make(12.0f, 8.0f),
        WUI_TK_LIT("Sequence 1"), 0.0f, &arena, &glyphs, &count, NULL) == WUI_TK_OK);
    assert(count == 10u);

    wui_tk_scene scene_id = {0};
    assert(wui_tk_scene_reset(&scene_id, wui_tk_rect2f_make(0.0f, 0.0f, 128.0f, 32.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_shaped_glyphs(
        &scene_id, glyphs, count, wui_tk_rgb(230, 232, 236)) == WUI_TK_OK);

    /* Fractional tf.translate(0.37, 0.41) must snap identically to device pixels in vertex shader. */
    wui_tk_scene scene_frac = {0};
    assert(wui_tk_scene_reset(&scene_frac, wui_tk_rect2f_make(0.0f, 0.0f, 128.0f, 32.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_push_xform(&scene_frac, wui_tk_xform_translate(0.37f, 0.41f), false) == WUI_TK_OK);
    assert(wui_tk_scene_add_shaped_glyphs(
        &scene_frac, glyphs, count, wui_tk_rgb(230, 232, 236)) == WUI_TK_OK);
    assert(wui_tk_scene_pop_xform(&scene_frac) == WUI_TK_OK);

    assert(wui_tk_gpu_sync_font_atlas(ctx) == WUI_TK_OK);

    const uint32_t W = 128u, H = 32u;
    size_t bytes = (size_t)W * (size_t)H * 4u;
    uint8_t *px_id = (uint8_t *)calloc(1u, bytes);
    uint8_t *px_frac = (uint8_t *)calloc(1u, bytes);
    assert(px_id != NULL && px_frac != NULL);

    wui_tk_color bg = wui_tk_rgb(30, 31, 34);
    assert(wui_tk_gpu_render_offscreen_at(
        ctx, &scene_id, W, H, 1.0f, bg, 0u, px_id, bytes) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen_at(
        ctx, &scene_frac, W, H, 1.0f, bg, 0u, px_frac, bytes) == WUI_TK_OK);

    /* Verify vertex device-pixel snap produces byte-identical output under small fractional shift. */
    assert(memcmp(px_id, px_frac, bytes) == 0);

    /* Verify crisp bright foreground stems and clean background above/below glyph box. */
    uint8_t peak = 0u;
    int32_t bx0, by0, bx1, by1;
    bbox_of_non_clear(px_id, W, H, bg, &bx0, &by0, &bx1, &by1);
    assert(bx1 > bx0 + 30 && by1 > by0 + 4);
    if (bold_is_inter) {
        assert(by0 >= 7 && by1 <= 21);
    }
    for (int32_t y = by0; y < by1; y++) {
        for (int32_t x = bx0; x < bx1; x++) {
            const uint8_t *p = px_id + ((size_t)y * (size_t)W + (size_t)x) * 4u;
            if (p[0] > peak) peak = p[0];
            if (p[1] > peak) peak = p[1];
            if (p[2] > peak) peak = p[2];
        }
    }
    assert(peak >= 190u);

    /* Also exercise target capture API defensive guards without needing a window surface. */
    uint32_t cw = 99u, ch = 99u;
    assert(wui_tk_gpu_target_capture(
        NULL, &scene_id, 1.0f, bg, 0u, px_id, bytes, &cw, &ch) == WUI_TK_ERR_INVALID_ARG);
    assert(cw == 0u && ch == 0u);

    free(px_id);
    free(px_frac);
    wui_tk_scene_destroy(&scene_id);
    wui_tk_scene_destroy(&scene_frac);
    wui_tk_arena_destroy(&arena);
    wui_tk_font_shared_system_destroy();
}

static void test_no_stem_darkening_srgb_symmetry_and_subpx(wui_tk_gpu_context *ctx) {
    const char *reg_path = resolve_render_ttf("WUI_TK_TEST_INTER_REGULAR_TTF", false, NULL);
    if (reg_path == NULL) {
        return;
    }

    wui_tk_font_system *fonts = empty_shared_fonts();
    wui_tk_font_set_hint_style(fonts, WUI_TK_FONT_HINT_NONE);
    wui_tk_font_set_aa_mode(fonts, WUI_TK_FONT_AA_RGB);
    assert(wui_tk_font_add_file(
        fonts, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);

    wui_tk_arena arena = {0};
    wui_tk_shaped_glyph *glyphs = NULL;
    uint32_t count = 0u;
    assert(wui_tk_font_shape_run_arena(
        fonts, WUI_TK_FONT_REGULAR, 13.0f, wui_tk_vec2f_make(8.0f, 6.0f),
        WUI_TK_LIT("Flip"), 0.0f, &arena, &glyphs, &count, NULL) == WUI_TK_OK);
    assert(count == 4u);

    bool has_subpx_glyph = false;
    for (uint32_t i = 0u; i < count; i++) {
        has_subpx_glyph |= (glyphs[i].flags & WUI_TK_GLYPH_SUBPX) != 0u;
    }

    const uint32_t W = 64u, H = 28u;
    size_t bytes = (size_t)W * (size_t)H * 4u;
    uint8_t *dark_px = (uint8_t *)calloc(1u, bytes);
    uint8_t *light_px = (uint8_t *)calloc(1u, bytes);
    assert(dark_px != NULL && light_px != NULL);

    wui_tk_color dark_bg = wui_tk_rgb(32, 35, 38);
    wui_tk_color dark_fg = wui_tk_rgb(252, 252, 252);
    wui_tk_color light_bg = wui_tk_rgb(239, 240, 241);
    wui_tk_color light_fg = wui_tk_rgb(35, 38, 41);

    wui_tk_scene dark_scene = {0};
    assert(wui_tk_scene_reset(&dark_scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_shaped_glyphs(&dark_scene, glyphs, count, dark_fg) == WUI_TK_OK);

    wui_tk_scene light_scene = {0};
    assert(wui_tk_scene_reset(&light_scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_shaped_glyphs(&light_scene, glyphs, count, light_fg) == WUI_TK_OK);

    assert(wui_tk_gpu_sync_font_atlas(ctx) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen_at(ctx, &dark_scene, W, H, 1.0f, dark_bg, 0u, dark_px, bytes) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen_at(ctx, &light_scene, W, H, 1.0f, light_bg, 0u, light_px, bytes) == WUI_TK_OK);

    double max_diff = 0.0;
    bool has_subpx_color = false;
    uint32_t active_px = 0u;
    for (uint32_t i = 0u; i < W * H; i++) {
        const uint8_t *dp = dark_px + (size_t)i * 4u;
        const uint8_t *lp = light_px + (size_t)i * 4u;
        double dcov[3] = {
            (double)((int)dp[0] - (int)dark_bg.r) / (double)((int)dark_fg.r - (int)dark_bg.r),
            (double)((int)dp[1] - (int)dark_bg.g) / (double)((int)dark_fg.g - (int)dark_bg.g),
            (double)((int)dp[2] - (int)dark_bg.b) / (double)((int)dark_fg.b - (int)dark_bg.b),
        };
        double lcov[3] = {
            (double)((int)light_bg.r - (int)lp[0]) / (double)((int)light_bg.r - (int)light_fg.r),
            (double)((int)light_bg.g - (int)lp[1]) / (double)((int)light_bg.g - (int)light_fg.g),
            (double)((int)light_bg.b - (int)lp[2]) / (double)((int)light_bg.b - (int)light_fg.b),
        };
        if (dcov[0] > 0.05 || dcov[1] > 0.05 || dcov[2] > 0.05) {
            active_px++;
        }
        if (fabs(dcov[0] - dcov[2]) > 0.05) {
            has_subpx_color = true;
        }
        for (int c = 0; c < 3; c++) {
            double diff = fabs(dcov[c] - lcov[c]);
            if (diff > max_diff) {
                max_diff = diff;
            }
        }
    }
    assert(active_px >= 20u);
    assert(max_diff <= 0.02);
    /* Software GPUs may also fall back to grayscale for LCD glyphs. */
    if (!has_subpx_glyph || !wui_tk_gpu_is_software(ctx)) {
        assert(has_subpx_color == has_subpx_glyph);
    }

    wui_tk_gpu_desc flag_check = {
        .flags = WUI_TK_GPU_FLAG_BORROWED_DUAL_SRC_BLEND,
        .allow_software_vulkan = true,
    };
    assert((flag_check.flags & WUI_TK_GPU_FLAG_BORROWED_DUAL_SRC_BLEND) != 0u);
    wui_tk_gpu_desc disabled_check = {
        .flags = WUI_TK_GPU_FLAG_BORROWED_DUAL_SRC_BLEND | WUI_TK_GPU_FLAG_DISABLE_GPU,
    };
    assert(wui_tk_gpu_create(&disabled_check) == NULL);

    free(dark_px);
    free(light_px);
    wui_tk_scene_destroy(&dark_scene);
    wui_tk_scene_destroy(&light_scene);
    wui_tk_arena_destroy(&arena);
    wui_tk_font_shared_system_destroy();
}

typedef struct frame_wait_thread_args {
    wui_tk_frame_wait *wait;
    uint64_t target_serial;
    atomic_bool reached;
    atomic_bool ok;
} frame_wait_thread_args;

static int frame_wait_worker(void *arg) {
    frame_wait_thread_args *a = (frame_wait_thread_args *)arg;
    bool ok = wui_tk_frame_wait_for(a->wait, a->target_serial, 5000u);
    atomic_store(&a->ok, ok);
    atomic_store(&a->reached, true);
    return 0;
}

static void test_frame_wait(void) {
    wui_tk_frame_wait fw = {0};
    assert(wui_tk_frame_wait_init(&fw));

    assert(!wui_tk_frame_wait_for(&fw, 1u, 5u));
    wui_tk_frame_wait_complete(&fw, 1u);
    assert(wui_tk_frame_wait_for(&fw, 1u, 5u));

    wui_tk_frame_wait_complete(&fw, 3u);
    assert(wui_tk_frame_wait_for(&fw, 2u, 5u));
    assert(wui_tk_frame_wait_for(&fw, 3u, 5u));
    assert(!wui_tk_frame_wait_for(&fw, 4u, 5u));

    /* Background waiter unblocks when complete() advances past target_serial. */
    frame_wait_thread_args a1 = { &fw, 7u, false, false };
    thrd_t th1;
    assert(thrd_create(&th1, frame_wait_worker, &a1) == thrd_success);
    struct timespec pause = { .tv_sec = 0, .tv_nsec = 5000000L };
    (void)thrd_sleep(&pause, NULL);
    assert(!atomic_load(&a1.reached));
    wui_tk_frame_wait_complete(&fw, 7u);
    assert(thrd_join(th1, NULL) == thrd_success);
    assert(atomic_load(&a1.reached) && atomic_load(&a1.ok));

    /* Background waiter unblocks when stop() fires during shutdown. */
    frame_wait_thread_args a2 = { &fw, 9u, false, false };
    thrd_t th2;
    assert(thrd_create(&th2, frame_wait_worker, &a2) == thrd_success);
    (void)thrd_sleep(&pause, NULL);
    wui_tk_frame_wait_stop(&fw);
    assert(thrd_join(th2, NULL) == thrd_success);
    assert(atomic_load(&a2.reached) && atomic_load(&a2.ok));
    assert(wui_tk_frame_wait_for(&fw, 10u, 5u));

    wui_tk_frame_wait_destroy(&fw);
}

#ifdef WUI_TK_ENABLE_CPU_RENDER
static void test_srgb_and_pair_luts(void) {
    wui_tk_srgb_build_luts();
    assert(wui_tk_srgb_to_linear[0] == 0u);
    assert(wui_tk_srgb_to_linear[255] == 65535u);
    assert(wui_tk_blend_channel_u8(200u, 40u, 0u) == 40u);
    assert(wui_tk_blend_channel_u8(200u, 40u, 255u) == 200u);

    wui_tk_pair_lut lut = {0};
    /* First two accesses populate hot-pair cache cleanly. */
    const uint32_t *a0 = wui_tk_pair_lut_alpha(&lut, 0xFFFFFFFFu, 0xFF102030u, false);
    const uint32_t *a1 = wui_tk_pair_lut_alpha(&lut, 0xFFFFFFFFu, 0xFF102030u, false);
    const uint32_t *a2 = wui_tk_pair_lut_alpha(&lut, 0xFFFFFFFFu, 0xFF102030u, false);
    assert(a0 == NULL || a1 != NULL || a2 != NULL);
    (void)wui_tk_pair_lut_subpx(&lut, 0xFFFFFFFFu, 0xFF102030u, false);
    (void)wui_tk_pair_lut_subpx(&lut, 0xFFFFFFFFu, 0xFF102030u, false);
    wui_tk_pair_lut_destroy(&lut);
}
#endif

static bool pending_contains(wui_tk_ui_texture_data *const *items, size_t n, const wui_tk_ui_texture_data *target) {
    for (size_t i = 0u; i < n; i++) {
        if (items[i] == target) {
            return true;
        }
    }
    return false;
}

static void test_ui_texture_lifecycle_and_gpu_sync(wui_tk_gpu_context *ctx) {
    bool prev_active = wui_tk_ui_texture_is_renderer_active();
    wui_tk_ui_texture_set_renderer_active(true);

    const uint8_t rgba1[4] = { 255, 64, 32, 255 };
    const uint8_t rgba2[16] = {
        20, 200, 80, 255,  20, 200, 80, 255,
        20, 200, 80, 255,  20, 200, 80, 255
    };

    wui_tk_ui_texture tex = {0};
    wui_tk_ui_texture_init(&tex);
    assert(wui_tk_ui_texture_update_rgba(&tex, rgba1, 1, 1, 1u));
    wui_tk_ui_texture_data *record = tex.data;
    assert(record != NULL);
    assert(record->width == 1 && record->height == 1);

    wui_tk_ui_texture_data **pending = NULL;
    size_t pending_n = 0u;
    assert(wui_tk_ui_texture_snapshot_pending(&pending, &pending_n));
    assert(pending_contains(pending, pending_n, record));
    wui_tk_ui_texture_snapshot_free(pending, pending_n);

    assert(wui_tk_gpu_sync_ui_textures(ctx) == WUI_TK_OK);
    assert(record->status == WUI_TK_UI_TEX_READY);
    wui_tk_image_handle gpu_h = wui_tk_gpu_lookup_ui_texture(ctx, record->id);
    assert(!wui_tk_image_handle_is_nil(gpu_h));

    /* Same-size pixel update keeps existing record in-place. */
    const uint8_t rgba1_b[4] = { 10, 20, 30, 255 };
    assert(wui_tk_ui_texture_update_rgba(&tex, rgba1_b, 1, 1, 2u));
    assert(tex.data == record);
    assert(record->status == WUI_TK_UI_TEX_WANT_UPDATE);
    assert(wui_tk_gpu_sync_ui_textures(ctx) == WUI_TK_OK);
    assert(record->status == WUI_TK_UI_TEX_READY);

    /* Dimension change retires old record and allocates a fresh record cleanly. */
    assert(wui_tk_ui_texture_update_rgba(&tex, rgba2, 2, 2, 3u));
    assert(tex.data != NULL && tex.data != record);
    record = tex.data;
    assert(wui_tk_gpu_sync_ui_textures(ctx) == WUI_TK_OK);
    assert(record->status == WUI_TK_UI_TEX_READY);
    assert(!wui_tk_image_handle_is_nil(wui_tk_gpu_lookup_ui_texture(ctx, record->id)));

    /* Retire and confirm survival until GPU sync destroys and acknowledges. */
    uint64_t retired_id = record->id;
    wui_tk_ui_texture_data_retain(record);
    wui_tk_ui_texture_retire(&tex);
    assert(tex.data == NULL);
    assert(record->status == WUI_TK_UI_TEX_WANT_DESTROY);

    assert(wui_tk_gpu_sync_ui_textures(ctx) == WUI_TK_OK);
    assert(record->status == WUI_TK_UI_TEX_DESTROYED);
    assert(wui_tk_image_handle_is_nil(wui_tk_gpu_lookup_ui_texture(ctx, retired_id)));

    wui_tk_ui_texture_acknowledge_destroyed();
    pending = NULL;
    pending_n = 0u;
    assert(wui_tk_ui_texture_snapshot_pending(&pending, &pending_n));
    assert(!pending_contains(pending, pending_n, record));
    wui_tk_ui_texture_snapshot_free(pending, pending_n);
    wui_tk_ui_texture_data_release(record);

    wui_tk_ui_texture_set_renderer_active(prev_active);
}

static void paint_r8_block(uint8_t *buf, uint32_t w, uint32_t bx, uint32_t by,
                           uint32_t bw, uint32_t bh, uint8_t val) {
    for (uint32_t y = by; y < by + bh; y++) {
        memset(buf + (size_t)y * (size_t)w + bx, val, bw);
    }
}

static void build_full_atlas_quad_scene(wui_tk_scene *scene, uint32_t dim, uint8_t corner_mode) {
    assert(wui_tk_scene_reset(scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)dim, (float)dim)) == WUI_TK_OK);
    wui_tk_instance glyph = {0};
    glyph.x = 0.0f;
    glyph.y = 0.0f;
    glyph.width = (float)dim;
    glyph.height = (float)dim;
    glyph.uv_min_x = 0u;
    glyph.uv_min_y = 0u;
    glyph.uv_max_x = 65535u;
    glyph.uv_max_y = 65535u;
    glyph.fill_from = wui_tk_rgb(255, 255, 255);
    glyph.fill_to = glyph.fill_from;
    glyph.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_GLYPH, corner_mode);
    glyph.easing_and_texture = wui_tk_pack_easing_and_texture(
        WUI_TK_EASING_LINEAR, (uint8_t)WUI_TK_TEX_SLOT_GLYPH_ATLAS);
    assert(wui_tk_scene_add_instance(scene, glyph) == WUI_TK_OK);
}

/* Exercises initial partial clear+sub-rect upload, in-place dirty-rect updates, multi-sync
 * union before flush, multi-context stale dirty_base_serial fallback, and RGBA8 retirement. */
static void test_gpu_dirty_rect_atlas_sync(wui_tk_gpu_context *ctx) {
    enum { DIM = 64 };
    const size_t px_bytes = (size_t)DIM * (size_t)DIM * 4u;

    wui_tk_gpu_desc fresh_desc = {
        .allow_software_vulkan = true,
    };
    if (wui_tk_gpu_is_software(ctx)) {
        fresh_desc.preferred_device_name = WUI_TK_LIT("llvmpipe");
    }
    wui_tk_gpu_context *fresh = wui_tk_gpu_create(&fresh_desc);
    assert(fresh != NULL);

    uint8_t atlas_r8[DIM * DIM];
    uint8_t atlas_rgba[DIM * DIM * 4];
    uint8_t out_dirty[DIM * DIM * 4];
    uint8_t out_golden[DIM * DIM * 4];
    memset(atlas_r8, 0, sizeof(atlas_r8));
    memset(atlas_rgba, 0, sizeof(atlas_rgba));

    wui_tk_scene scene_r8 = {0};
    wui_tk_scene scene_color = {0};
    build_full_atlas_quad_scene(&scene_r8, DIM, 0u);
    build_full_atlas_quad_scene(&scene_color, DIM, 1u);
    wui_tk_color black = wui_tk_rgb(0, 0, 0);

    /* 1. Initial partial upload (< 50% area) on a fresh context must zero-clear borders. */
    paint_r8_block(atlas_r8, DIM, 6u, 6u, 12u, 12u, 255u);
    wui_tk_glyph_atlas_view view = {
        .width = DIM,
        .height = DIM,
        .format = WUI_TK_GLYPH_ATLAS_R8,
        .stride_bytes = DIM,
        .pixels = wui_tk_bytes_from(atlas_r8, sizeof(atlas_r8)),
        .upload_serial = 2u,
    };
    wui_tk_gpu_atlas_dirty dirty = {
        .r8_rect = wui_tk_rect2i_make(6, 6, 12, 12),
        .r8_flags = WUI_TK_ATLAS_DIRTY_REGION,
        .r8_base_serial = 0u,
    };
    assert(wui_tk_gpu_sync_glyph_atlas_dirty(fresh, &view, &dirty) == WUI_TK_OK);
    assert(wui_tk_gpu_sync_glyph_atlas(ctx, &view) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(fresh, &scene_r8, DIM, DIM, 1.0f, black, out_dirty, px_bytes) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene_r8, DIM, DIM, 1.0f, black, out_golden, px_bytes) == WUI_TK_OK);
    assert(memcmp(out_dirty, out_golden, px_bytes) == 0);
    assert_pixel_near(out_dirty, DIM, 10u, 10u, 255, 255, 255, 255, 1);
    assert_pixel_near(out_dirty, DIM, 1u, 1u, 0, 0, 0, 255, 0);
    assert_pixel_near(out_dirty, DIM, 60u, 60u, 0, 0, 0, 255, 0);

    /* 2. In-place sub-region update must preserve prior glyphs and match full-plane golden. */
    paint_r8_block(atlas_r8, DIM, 40u, 10u, 10u, 10u, 255u);
    view.upload_serial = 3u;
    dirty.r8_rect = wui_tk_rect2i_make(40, 10, 10, 10);
    dirty.r8_flags = WUI_TK_ATLAS_DIRTY_REGION;
    dirty.r8_base_serial = 2u;
    assert(wui_tk_gpu_sync_glyph_atlas_dirty(fresh, &view, &dirty) == WUI_TK_OK);
    assert(wui_tk_gpu_sync_glyph_atlas(ctx, &view) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(fresh, &scene_r8, DIM, DIM, 1.0f, black, out_dirty, px_bytes) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene_r8, DIM, DIM, 1.0f, black, out_golden, px_bytes) == WUI_TK_OK);
    assert(memcmp(out_dirty, out_golden, px_bytes) == 0);
    assert_pixel_near(out_dirty, DIM, 10u, 10u, 255, 255, 255, 255, 1);
    assert_pixel_near(out_dirty, DIM, 44u, 14u, 255, 255, 255, 255, 1);
    assert_pixel_near(out_dirty, DIM, 25u, 25u, 0, 0, 0, 255, 0);

    /* 3. Multiple syncs before a single flush must union both dirty rects. */
    paint_r8_block(atlas_r8, DIM, 8u, 42u, 8u, 8u, 255u);
    view.upload_serial = 4u;
    dirty.r8_rect = wui_tk_rect2i_make(8, 42, 8, 8);
    dirty.r8_base_serial = 3u;
    assert(wui_tk_gpu_sync_glyph_atlas_dirty(fresh, &view, &dirty) == WUI_TK_OK);

    paint_r8_block(atlas_r8, DIM, 44u, 44u, 8u, 8u, 255u);
    view.upload_serial = 5u;
    dirty.r8_rect = wui_tk_rect2i_make(44, 44, 8, 8);
    dirty.r8_base_serial = 4u;
    assert(wui_tk_gpu_sync_glyph_atlas_dirty(fresh, &view, &dirty) == WUI_TK_OK);
    assert(wui_tk_gpu_sync_glyph_atlas(ctx, &view) == WUI_TK_OK);

    assert(wui_tk_gpu_render_offscreen(fresh, &scene_r8, DIM, DIM, 1.0f, black, out_dirty, px_bytes) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene_r8, DIM, DIM, 1.0f, black, out_golden, px_bytes) == WUI_TK_OK);
    assert(memcmp(out_dirty, out_golden, px_bytes) == 0);
    assert_pixel_near(out_dirty, DIM, 11u, 45u, 255, 255, 255, 255, 1);
    assert_pixel_near(out_dirty, DIM, 47u, 47u, 255, 255, 255, 255, 1);

    /* 4. Multi-context stale dirty_base_serial must fall back automatically to a full upload. */
    paint_r8_block(atlas_r8, DIM, 24u, 24u, 6u, 6u, 255u);
    view.upload_serial = 6u;
    dirty.r8_rect = wui_tk_rect2i_make(24, 24, 6, 6);
    dirty.r8_base_serial = 5u;
    assert(wui_tk_gpu_sync_glyph_atlas_dirty(ctx, &view, &dirty) == WUI_TK_OK);

    paint_r8_block(atlas_r8, DIM, 2u, 52u, 6u, 6u, 255u);
    view.upload_serial = 7u;
    dirty.r8_rect = wui_tk_rect2i_make(2, 52, 6, 6);
    dirty.r8_base_serial = 6u;
    assert(wui_tk_gpu_sync_glyph_atlas_dirty(ctx, &view, &dirty) == WUI_TK_OK);
    /* fresh is still at serial 5 (< base_serial 6), so it must pull block 5 via full upload. */
    assert(wui_tk_gpu_sync_glyph_atlas_dirty(fresh, &view, &dirty) == WUI_TK_OK);

    assert(wui_tk_gpu_render_offscreen(fresh, &scene_r8, DIM, DIM, 1.0f, black, out_dirty, px_bytes) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(ctx, &scene_r8, DIM, DIM, 1.0f, black, out_golden, px_bytes) == WUI_TK_OK);
    assert(memcmp(out_dirty, out_golden, px_bytes) == 0);
    assert_pixel_near(out_dirty, DIM, 26u, 26u, 255, 255, 255, 255, 1);
    assert_pixel_near(out_dirty, DIM, 4u, 54u, 255, 255, 255, 255, 1);

    /* 5. RGBA8 upload followed by R8-only reset must retire stale RGBA8 cleanly. */
    for (uint32_t y = 16u; y < 28u; y++) {
        for (uint32_t x = 16u; x < 28u; x++) {
            uint8_t *p = atlas_rgba + ((size_t)y * DIM + x) * 4u;
            p[0] = 60u;
            p[1] = 200u;
            p[2] = 90u;
            p[3] = 255u;
        }
    }
    view.upload_serial = 8u;
    view.rgba8_format = WUI_TK_GLYPH_ATLAS_RGBA8;
    view.rgba8_stride_bytes = DIM * 4u;
    view.rgba8_pixels = wui_tk_bytes_from(atlas_rgba, sizeof(atlas_rgba));
    dirty.r8_rect = wui_tk_rect2i_make(0, 0, 0, 0);
    dirty.r8_flags = WUI_TK_ATLAS_DIRTY_NONE;
    dirty.r8_base_serial = 7u;
    dirty.rgba8_rect = wui_tk_rect2i_make(16, 16, 12, 12);
    dirty.rgba8_flags = WUI_TK_ATLAS_DIRTY_FULL;
    dirty.rgba8_base_serial = 0u;
    dirty.rgba8_serial = 1u;
    assert(wui_tk_gpu_sync_glyph_atlas_dirty(fresh, &view, &dirty) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(fresh, &scene_color, DIM, DIM, 1.0f, black, out_dirty, px_bytes) == WUI_TK_OK);
    assert_pixel_near(out_dirty, DIM, 20u, 20u, 60, 200, 90, 255, 2);

    view.upload_serial = 9u;
    view.rgba8_pixels = wui_tk_bytes_from(NULL, 0u);
    view.rgba8_stride_bytes = 0u;
    dirty.rgba8_serial = 2u;
    assert(wui_tk_gpu_sync_glyph_atlas_dirty(fresh, &view, &dirty) == WUI_TK_OK);
    assert(wui_tk_gpu_render_offscreen(fresh, &scene_color, DIM, DIM, 1.0f, black, out_dirty, px_bytes) == WUI_TK_OK);
    assert_pixel_near(out_dirty, DIM, 20u, 20u, 0, 0, 0, 255, 0);

    assert(wui_tk_gpu_idle(fresh));
    wui_tk_scene_destroy(&scene_r8);
    wui_tk_scene_destroy(&scene_color);
    wui_tk_gpu_destroy(fresh);
}

typedef struct tex_swap_latch_state {
    uint32_t calls;
    uint32_t idx_a;
    uint32_t idx_b;
} tex_swap_latch_state;

static void on_tex_swap_late_latch(void *user, wui_tk_scene *scene, uint32_t frame_time_ms) {
    (void)frame_time_ms;
    tex_swap_latch_state *st = (tex_swap_latch_state *)user;
    st->calls++;
    if (!scene || !scene->instances) {
        return;
    }
    for (uint32_t i = 0u; i < scene->instance_count; i++) {
        wui_tk_instance *inst = &scene->instances[i];
        if (wui_tk_unpack_primitive_kind(inst->kind_and_corners) != WUI_TK_PRIM_TEXTURED ||
            inst->anim_duration_ms != 0u) {
            continue;
        }
        if (inst->anim_start_ms == st->idx_a) {
            inst->anim_start_ms = st->idx_b;
        } else if (inst->anim_start_ms == st->idx_b) {
            inst->anim_start_ms = st->idx_a;
        }
    }
}

/* Verifies zero-copy textured slot resolution when late_latch == NULL, steady-state descriptor
 * reuse, skipped-scan fast path when textured_instance_count == 0, and caller scene immutability
 * across both late_latch == NULL and late_latch != NULL paths. */
static void test_gpu_zero_copy_and_late_latch_textured_slots(wui_tk_gpu_context *ctx) {
    uint8_t orange_px[4] = { 240u, 120u, 20u, 255u };
    uint8_t cyan_px[4] = { 20u, 210u, 220u, 255u };
    wui_tk_image_desc d_orange = {
        .width = 1u,
        .height = 1u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(orange_px, sizeof(orange_px)),
    };
    wui_tk_image_desc d_cyan = d_orange;
    d_cyan.pixels = wui_tk_bytes_from(cyan_px, sizeof(cyan_px));

    wui_tk_image_handle h_orange = wui_tk_gpu_create_image(ctx, &d_orange);
    wui_tk_image_handle h_cyan = wui_tk_gpu_create_image(ctx, &d_cyan);
    assert(!wui_tk_image_handle_is_nil(h_orange) && !wui_tk_image_handle_is_nil(h_cyan));

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 96.0f, 32.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image(
        &scene, wui_tk_rect2f_make(0.0f, 0.0f, 24.0f, 32.0f),
        h_orange, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
        &scene, wui_tk_rect2f_make(24.0f, 0.0f, 24.0f, 32.0f),
        wui_tk_rgb(180, 40, 190), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f, WUI_TK_CORNER_NONE) == WUI_TK_OK);
    assert(wui_tk_scene_add_image(
        &scene, wui_tk_rect2f_make(48.0f, 0.0f, 24.0f, 32.0f),
        h_cyan, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
    assert(wui_tk_scene_add_external_image(
        &scene, wui_tk_rect2f_make(72.0f, 0.0f, 24.0f, 32.0f),
        WUI_TK_TEX_SLOT_SOURCE_MONITOR, 0u, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);

    assert((scene.scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) != 0u);
    assert(scene.textured_instance_count == 3u);

    wui_tk_instance orig_insts[4];
    assert(scene.instance_count == 4u);
    memcpy(orig_insts, scene.instances, sizeof(orig_insts));

    uint8_t buf[96 * 32 * 4];
    wui_tk_color black = wui_tk_rgb(0, 0, 0);

    /* Render twice with late_latch == NULL to exercise both initial and cached steady state. */
    wui_tk_gpu_set_late_latch(ctx, NULL, NULL);
    for (int pass = 0; pass < 2; pass++) {
        memset(buf, 0, sizeof(buf));
        assert(wui_tk_gpu_render_offscreen(ctx, &scene, 96u, 32u, 1.0f, black, buf, sizeof(buf)) == WUI_TK_OK);
        assert_pixel_near(buf, 96u, 12u, 16u, 240, 120, 20, 255, 1);
        assert_pixel_near(buf, 96u, 36u, 16u, 180, 40, 190, 255, 1);
        assert_pixel_near(buf, 96u, 60u, 16u, 20, 210, 220, 255, 1);
        assert_pixel_near(buf, 96u, 84u, 16u, 255, 255, 255, 255, 1);
        assert(memcmp(scene.instances, orig_insts, sizeof(orig_insts)) == 0);
    }

    /* Render with late_latch != NULL swapping orange and cyan without mutating caller scene. */
    tex_swap_latch_state swap_st = { 0u, h_orange.index, h_cyan.index };
    wui_tk_gpu_set_late_latch(ctx, on_tex_swap_late_latch, &swap_st);
    memset(buf, 0, sizeof(buf));
    assert(wui_tk_gpu_render_offscreen(ctx, &scene, 96u, 32u, 1.0f, black, buf, sizeof(buf)) == WUI_TK_OK);
    wui_tk_gpu_set_late_latch(ctx, NULL, NULL);
    assert(swap_st.calls == 1u);
    assert_pixel_near(buf, 96u, 12u, 16u, 20, 210, 220, 255, 1);
    assert_pixel_near(buf, 96u, 60u, 16u, 240, 120, 20, 255, 1);
    assert(memcmp(scene.instances, orig_insts, sizeof(orig_insts)) == 0);

    /* Render a solid-only scene (textured_instance_count == 0) through the skipped-scan path. */
    wui_tk_scene solid = {0};
    assert(wui_tk_scene_reset(&solid, wui_tk_rect2f_make(0.0f, 0.0f, 96.0f, 32.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
        &solid, wui_tk_rect2f_make(8.0f, 4.0f, 40.0f, 24.0f),
        wui_tk_rgb(90, 160, 230), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f, WUI_TK_CORNER_NONE) == WUI_TK_OK);
    assert((solid.scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) != 0u);
    assert(solid.textured_instance_count == 0u);
    assert(wui_tk_gpu_render_offscreen(ctx, &solid, 96u, 32u, 1.0f, black, buf, sizeof(buf)) == WUI_TK_OK);
    assert_pixel_near(buf, 96u, 20u, 16u, 90, 160, 230, 255, 1);

    wui_tk_scene_destroy(&solid);
    wui_tk_scene_destroy(&scene);
    wui_tk_gpu_retire_image(ctx, h_orange);
    wui_tk_gpu_retire_image(ctx, h_cyan);
    assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
    wui_tk_gpu_collect_retirements(ctx);
    assert(wui_tk_gpu_pending_retirement_count(ctx) == 0u);
}

#ifdef WUI_TK_ENABLE_CPU_RENDER
/* Verifies wui_tk_renderer_render_xrgb() argument validation, padded stride handling, and exact
 * pixel equality with wui_tk_renderer_render_offscreen() including synced font atlas glyphs. */
static void test_renderer_render_xrgb_parity(void) {
    const uint32_t W = 256u;
    const uint32_t H = 96u;
    const uint32_t stride_px = W + 7u;
    const size_t rgba_bytes = (size_t)W * (size_t)H * 4u;

    wui_tk_renderer_desc rdesc = { .disable_gpu = true };
    wui_tk_renderer *cpu_r = wui_tk_renderer_create(&rdesc);
    assert(cpu_r != NULL);

    wui_tk_font_system *fonts = empty_shared_fonts();
    const char *reg_path = resolve_render_ttf("WUI_TK_TEST_INTER_REGULAR_TTF", false, NULL);
    if (reg_path != NULL) {
        assert(wui_tk_font_add_file(
            fonts, WUI_TK_FONT_REGULAR, wui_tk_cstr(reg_path), NULL, NULL) == WUI_TK_OK);
    }

    /* Shape > 64 glyphs so batched glyph emission crosses its 64-instance flush threshold. */
    const wui_tk_str long_text = WUI_TK_LIT(
        "The quick brown fox jumps over 0123456789 lazy dogs and validates batched XRGB glyph output.");
    wui_tk_arena arena = {0};
    wui_tk_shaped_glyph *glyphs = NULL;
    uint32_t glyph_count = 0u;
    assert(wui_tk_font_shape_run_arena(
        fonts, WUI_TK_FONT_REGULAR, 13.0f, wui_tk_vec2f_make(10.0f, 44.0f),
        long_text, (float)(W - 20u), &arena, &glyphs, &glyph_count, NULL) == WUI_TK_OK);
    assert(glyph_count > 64u);

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
        &scene, wui_tk_rect2f_make(8.0f, 8.0f, 110.0f, 28.0f),
        wui_tk_rgb(48, 112, 200), 6.0f, wui_tk_rgb(220, 232, 248), 1.5f, WUI_TK_CORNER_ALL) == WUI_TK_OK);
    assert(wui_tk_scene_add_chevron(
        &scene, wui_tk_vec2f_make(150.0f, 22.0f), 16.0f, 45.0f,
        wui_tk_rgb(240, 240, 245), 2.0f) == WUI_TK_OK);
    assert(wui_tk_scene_add_shaped_glyphs(
        &scene, glyphs, glyph_count, wui_tk_rgb(242, 244, 248)) == WUI_TK_OK);

    assert(wui_tk_renderer_sync_font_atlas(cpu_r) == WUI_TK_OK);

    uint8_t *rgba_buf = (uint8_t *)calloc(1u, rgba_bytes);
    uint32_t *xrgb_buf = (uint32_t *)calloc((size_t)stride_px * (size_t)H, sizeof(uint32_t));
    assert(rgba_buf != NULL && xrgb_buf != NULL);

    wui_tk_color clear = wui_tk_rgb(22, 24, 28);
    wui_tk_rect2i empty_clip = wui_tk_rect2i_make(0, 0, 0, 0);

    /* Validate argument checks. */
    assert(wui_tk_renderer_render_xrgb(
        NULL, &scene, xrgb_buf, (int32_t)W, (int32_t)H, (int32_t)stride_px,
        empty_clip, clear, 1.0f, 0u) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_renderer_render_xrgb(
        cpu_r, NULL, xrgb_buf, (int32_t)W, (int32_t)H, (int32_t)stride_px,
        empty_clip, clear, 1.0f, 0u) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_renderer_render_xrgb(
        cpu_r, &scene, NULL, (int32_t)W, (int32_t)H, (int32_t)stride_px,
        empty_clip, clear, 1.0f, 0u) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_renderer_render_xrgb(
        cpu_r, &scene, xrgb_buf, 0, (int32_t)H, (int32_t)stride_px,
        empty_clip, clear, 1.0f, 0u) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_renderer_render_xrgb(
        cpu_r, &scene, xrgb_buf, (int32_t)W, (int32_t)H, (int32_t)(W - 1u),
        empty_clip, clear, 1.0f, 0u) == WUI_TK_ERR_INVALID_ARG);

    assert(wui_tk_renderer_render_offscreen(
        cpu_r, &scene, W, H, 1.0f, clear, 0u, rgba_buf, rgba_bytes) == WUI_TK_OK);
    assert(wui_tk_renderer_render_xrgb(
        cpu_r, &scene, xrgb_buf, (int32_t)W, (int32_t)H, (int32_t)stride_px,
        empty_clip, clear, 1.0f, 0u) == WUI_TK_OK);

    uint32_t glyph_lit_px = 0u;
    for (uint32_t y = 0u; y < H; y++) {
        for (uint32_t x = 0u; x < W; x++) {
            uint32_t word = xrgb_buf[(size_t)y * (size_t)stride_px + x];
            const uint8_t *p = rgba_buf + ((size_t)y * (size_t)W + x) * 4u;
            uint8_t xr = (uint8_t)((word >> 16) & 0xFFu);
            uint8_t xg = (uint8_t)((word >> 8) & 0xFFu);
            uint8_t xb = (uint8_t)(word & 0xFFu);
            uint8_t xa = (uint8_t)((word >> 24) & 0xFFu);
            assert(xr == p[0] && xg == p[1] && xb == p[2] && xa == p[3]);
            if (y >= 42u && (xr > 120u || xg > 120u || xb > 120u)) {
                glyph_lit_px++;
            }
        }
    }
    assert(glyph_lit_px >= 40u);

    free(rgba_buf);
    free(xrgb_buf);
    wui_tk_scene_destroy(&scene);
    wui_tk_arena_destroy(&arena);
    wui_tk_renderer_destroy(cpu_r);
    wui_tk_font_shared_system_destroy();
}
#endif

int main(void) {
    test_frame_wait();
#ifdef WUI_TK_ENABLE_CPU_RENDER
    test_srgb_and_pair_luts();
    test_renderer_render_xrgb_parity();
#endif

#ifdef WUI_TK_ENABLE_VULKAN
    /* Failed Vulkan init must close libvulkan cleanly so CPU fallback carries zero loader RSS. */
    {
        wui_tk_gpu_desc bad_desc = {
            .preferred_device_name = WUI_TK_LIT("__wui_tk_no_such_vk_device__"),
            .allow_software_vulkan = false,
        };
        assert(wui_tk_gpu_create(&bad_desc) == NULL);
#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__)
        FILE *fp = fopen("/proc/self/maps", "r");
        assert(fp != NULL);
        char line[1024];
        bool vk_mapped = false;
        while (fgets(line, sizeof(line), fp)) {
            if (strstr(line, "libvulkan.so") != NULL) {
                vk_mapped = true;
                break;
            }
        }
        fclose(fp);
        assert(!vk_mapped);
#endif
    }

    /* Test software Vulkan fallback path explicitly first. */
    wui_tk_gpu_desc sw_desc = {
        .preferred_device_name = WUI_TK_LIT("llvmpipe"),
        .allow_software_vulkan = true,
    };
    wui_tk_gpu_context *sw_ctx = wui_tk_gpu_create(&sw_desc);
    if (sw_ctx) {
        assert(wui_tk_gpu_backend(sw_ctx) == WUI_TK_GPU_BACKEND_VULKAN);
        assert(wui_tk_gpu_is_software(sw_ctx));
        test_gpu_fallback_texture_and_retirement(sw_ctx);
        test_gpu_texture_slot_collision(sw_ctx);
        test_gpu_external_slot_draw(sw_ctx);
        test_gpu_explicit_slots_after_spill(sw_ctx);
        test_gpu_register_external_rejects(sw_ctx);
        test_ui_texture_lifecycle_and_gpu_sync(sw_ctx);
        test_gpu_dirty_rect_atlas_sync(sw_ctx);
        test_gpu_zero_copy_and_late_latch_textured_slots(sw_ctx);
        test_gpu_offscreen_smoke_and_stability(sw_ctx);
        test_sequence1_12px_bold_gpu_crispness_and_capture(sw_ctx);
        test_no_stem_darkening_srgb_symmetry_and_subpx(sw_ctx);
        wui_tk_gpu_destroy(sw_ctx);
        printf("test_render: software Vulkan (llvmpipe) assertions passed\n");
    }
#endif

    /* Test default GPU context creation (hardware or software fallback). */
    wui_tk_gpu_desc def_desc = { .allow_software_vulkan = true };
    wui_tk_gpu_context *ctx = wui_tk_gpu_create(&def_desc);
    assert(ctx != NULL);
    assert(!wui_tk_str_is_empty(wui_tk_gpu_description(ctx)));
    test_gpu_fallback_texture_and_retirement(ctx);
    test_gpu_texture_slot_collision(ctx);
    test_gpu_external_slot_draw(ctx);
    test_gpu_explicit_slots_after_spill(ctx);
    test_gpu_register_external_rejects(ctx);
    test_ui_texture_lifecycle_and_gpu_sync(ctx);
    test_gpu_dirty_rect_atlas_sync(ctx);
    test_gpu_zero_copy_and_late_latch_textured_slots(ctx);
    test_gpu_offscreen_smoke_and_stability(ctx);
    test_sequence1_12px_bold_gpu_crispness_and_capture(ctx);
    test_no_stem_darkening_srgb_symmetry_and_subpx(ctx);

#ifdef WUI_TK_ENABLE_CPU_RENDER
    test_cpu_render_and_gpu_parity(ctx);
    printf("test_render: CPU SIMD & GPU parity assertions passed\n");
#endif

#ifdef WUI_TK_ENABLE_CELL_GRID
    test_cell_grid_planner();
    printf("test_render: cell-grid planner assertions passed\n");
#endif

    wui_tk_gpu_destroy(ctx);
    printf("test_render: all assertions passed\n");
    return 0;
}
