/* Live Vulkan swapchain presentation and readback capture test for retained pixel-space
 * scenes (rounded rects, proportional text runs, UV-cropped rounded GPU images, stroked
 * polylines, and filled playhead polygon caps). Opens a YASL Wayland/X11 window and returns
 * 77 when no display or Vulkan swapchain is available (runs under `meson test --setup weston`). */

#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#include "../font/fixture_font.h"

#include <yasl/vulkan.h>
#include <yasl/yasl.h>

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP 77

enum { WIN_W = 240, WIN_H = 160 };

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

static void pump(int timeout_ms) {
    yasl_event ev;
    while (yasl_wait_event(&ev, timeout_ms) == 1) {
        timeout_ms = 0;
    }
}

int main(void) {
    if (!getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY")) {
        fprintf(stderr, "vk_pixel_capture_live: skipped, no display\n");
        return SKIP;
    }
    if (yasl_init(&(struct yasl_options){ .backend = YASL_BACKEND_AUTO }) < 0) {
        fprintf(stderr, "vk_pixel_capture_live: skipped, yasl_init failed (errno %d)\n", errno);
        return SKIP;
    }
    yasl_surface *win = yasl_surface_create(&(struct yasl_surface_options){
        .title = "wui_tk pixel capture test",
        .width = WIN_W,
        .height = WIN_H,
        .type = YASL_SURFACE_NATIVE,
    });
    if (!win) {
        yasl_shutdown();
        return SKIP;
    }
    pump(0);

    uint8_t font_bytes[FIXTURE_FONT_MAX_BYTES];
    size_t font_len = fixture_font_build("WUI TK LIVE CAP", font_bytes, sizeof(font_bytes));
    assert(font_len > 0u);

    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    const wui_tk_font_settings fset = {
        .hinting = WUI_TK_FONT_HINT_NONE,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
    };
    assert(wui_tk_font_set_settings(fonts, &fset) == WUI_TK_OK);
    const wui_tk_font_attach_args fargs = { .role = WUI_TK_FONT_REGULAR };
    assert(wui_tk_font_attach_memory(fonts, font_bytes, font_len, &fargs) == WUI_TK_OK);
    wui_tk_font_begin_frame(fonts, 1.0f);

    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .gpu = {
            .allow_software_vulkan = true,
            .enable_validation = true,
        },
        .fonts = fonts,
    });
    assert(r != NULL);
    wui_tk_gpu_context *ctx = wui_tk_renderer_gpu(r);
    wui_tk_gpu_native_handles nh = {0};
    if (!ctx || !wui_tk_gpu_get_native_handles(ctx, &nh) ||
        nh.backend != WUI_TK_GPU_BACKEND_VULKAN || !nh.vk_instance ||
        !(yasl_get_features() & YASL_FEATURE_VULKAN)) {
        wui_tk_renderer_destroy(r);
        wui_tk_font_done_session(fonts);
        yasl_surface_destroy(win);
        yasl_shutdown();
        return SKIP;
    }

    PFN_vkGetInstanceProcAddr get_proc = (PFN_vkGetInstanceProcAddr)nh.vk_get_instance_proc_addr;
    struct yasl_vulkan_requirements reqs = {0};
    if (yasl_vulkan_init(get_proc, &reqs) != 0) {
        assert(errno == EBUSY);
    }
    VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
    if (yasl_vulkan_create_surface(win, (VkInstance)nh.vk_instance, NULL, &vk_surface) != VK_SUCCESS ||
        vk_surface == VK_NULL_HANDLE) {
        wui_tk_renderer_destroy(r);
        wui_tk_font_done_session(fonts);
        yasl_surface_destroy(win);
        yasl_shutdown();
        return SKIP;
    }

    wui_tk_gpu_target_desc tdesc = {
        .vk_surface = (void *)vk_surface,
        .width = WIN_W,
        .height = WIN_H,
        .owns_vk_surface = false,
    };
    wui_tk_gpu_target *target = wui_tk_gpu_target_create(ctx, &tdesc);
    if (!target) {
        yasl_vulkan_destroy_surface(win);
        wui_tk_renderer_destroy(r);
        wui_tk_font_done_session(fonts);
        yasl_surface_destroy(win);
        yasl_shutdown();
        return SKIP;
    }

    /* Create a 4x4 two-tone GPU image (left red, right cyan). */
    uint8_t img_px[4 * 4 * 4];
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            uint8_t *p = img_px + (size_t)(y * 4 + x) * 4u;
            bool right = x >= 2;
            p[0] = right ? 40u : 220u;
            p[1] = right ? 210u : 50u;
            p[2] = right ? 230u : 60u;
            p[3] = 255u;
        }
    }
    wui_tk_image_handle img = wui_tk_renderer_create_image(r, &(wui_tk_image_desc){
        .width = 4u,
        .height = 4u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(img_px, sizeof(img_px)),
    });
    assert(!wui_tk_image_handle_is_nil(img));

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, WIN_W, WIN_H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rounded_rect_px(
               &scene, wui_tk_rect2i_make(10, 10, 80, 50), 8,
               wui_tk_rgb(45, 95, 195)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(
               &scene, wui_tk_rect2i_make(104, 10, 48, 48), img,
               wui_tk_rect2f_make(0.5f, 0.0f, 0.5f, 1.0f),
               wui_tk_rgb(255, 255, 255), 8, true) == WUI_TK_OK);
    const wui_tk_vec2f cap[5] = {
        { 170.0f, 10.0f }, { 200.0f, 10.0f }, { 200.0f, 30.0f },
        { 185.0f, 45.0f }, { 170.0f, 30.0f },
    };
    wui_tk_scene_style cap_st = { .color = wui_tk_rgb(235, 65, 65), .blend = WUI_TK_BLEND_ALPHA };
    assert(wui_tk_scene_add_path_px(&scene, cap, 5u, true, true, 1.0f, &cap_st) == WUI_TK_OK);
    const wui_tk_vec2f diag[2] = { { 12.0f, 130.0f }, { 112.0f, 80.0f } };
    wui_tk_scene_style line_st = { .color = wui_tk_rgb(245, 215, 50), .blend = WUI_TK_BLEND_ALPHA };
    assert(wui_tk_scene_add_path_px(&scene, diag, 2u, false, false, 3.0f, &line_st) == WUI_TK_OK);
    wui_tk_scene_text_style tst = {
        .role = WUI_TK_FONT_REGULAR,
        .size_px = 20.0f,
        .color = wui_tk_rgb(250, 250, 250),
    };
    assert(wui_tk_scene_add_text_run_px(
               &scene, wui_tk_rect2i_make(130, 88, 90, 36),
               WUI_TK_LIT("HI"), &tst) == WUI_TK_OK);

    const wui_tk_color clear = wui_tk_rgb(16, 20, 26);

    /* 1. Present a pixel-space scene via wui_tk_renderer_present_target(). */
    wui_tk_status pst = WUI_TK_ERR_IO;
    for (int attempt = 0; attempt < 10 && pst != WUI_TK_OK; attempt++) {
        pump(0);
        pst = wui_tk_renderer_present_target(r, target, &scene, 1.0f, clear, (uint32_t)attempt);
    }
    assert(pst == WUI_TK_OK);

    /* 2. Capture swapchain readback via wui_tk_renderer_capture_target(). */
    uint32_t cap_w = 0u, cap_h = 0u;
    size_t buf_cap = (size_t)WIN_W * (size_t)WIN_H * 4u * 4u;
    uint8_t *rgba = (uint8_t *)calloc(buf_cap, 1u);
    assert(rgba != NULL);

    wui_tk_status cst = WUI_TK_ERR_IO;
    for (int attempt = 0; attempt < 10 && cst != WUI_TK_OK; attempt++) {
        pump(0);
        cst = wui_tk_renderer_capture_target(
            r, target, &scene, 1.0f, clear, 10u + (uint32_t)attempt,
            rgba, buf_cap, &cap_w, &cap_h);
    }
    if (cst == WUI_TK_ERR_UNSUPPORTED) {
        fprintf(stderr, "vk_pixel_capture_live: swapchain TRANSFER_SRC unsupported, skipping capture check\n");
    } else {
        assert(cst == WUI_TK_OK);
        assert(cap_w >= WIN_W && cap_h >= WIN_H);
        assert_rgba_near(rgba, cap_w, 2u, 2u, 16, 20, 26, 255, 2, "swapchain clear");
        assert_rgba_near(rgba, cap_w, 50u, 35u, 45, 95, 195, 255, 2, "swapchain rounded rect");
        assert_rgba_near(rgba, cap_w, 104u, 10u, 16, 20, 26, 255, 2, "swapchain rounded img corner");
        assert_rgba_near(rgba, cap_w, 128u, 34u, 40, 210, 230, 255, 2, "swapchain cropped GPU img");
        assert_rgba_near(rgba, cap_w, 185u, 24u, 235, 65, 65, 255, 2, "swapchain playhead cap");
        assert_rgba_near(rgba, cap_w, 62u, 105u, 245, 215, 50, 255, 4, "swapchain polyline mid");
        assert(rect_has_bright_pixel(rgba, cap_w, 130u, 88u, 90u, 36u, 220u));
    }

    /* 3. Also test raw wui_tk_gpu_target_present + wui_tk_gpu_target_capture directly. */
    assert(wui_tk_gpu_target_present(target, &scene, 1.0f, clear, 20u) == WUI_TK_OK);
    if (cst == WUI_TK_OK) {
        uint32_t raw_w = 0u, raw_h = 0u;
        uint8_t *rgba2 = (uint8_t *)calloc(buf_cap, 1u);
        assert(rgba2 != NULL);
        assert(wui_tk_gpu_target_capture(
                   target, &scene, 1.0f, clear, 21u, rgba2, buf_cap, &raw_w, &raw_h) == WUI_TK_OK);
        assert(raw_w == cap_w && raw_h == cap_h);
        assert(memcmp(rgba, rgba2, (size_t)cap_w * (size_t)cap_h * 4u) == 0);
        free(rgba2);
    }

    free(rgba);
    wui_tk_renderer_retire_image(r, img);
    wui_tk_scene_destroy(&scene);
    /* The validation layer processes presentation on a worker. Drain the queue before
     * releasing the swapchain objects that the worker tracks. */
    PFN_vkQueueWaitIdle wait_idle = (PFN_vkQueueWaitIdle)get_proc(nh.vk_instance, "vkQueueWaitIdle");
    assert(wait_idle && wait_idle(nh.vk_graphics_queue) == VK_SUCCESS);
    wui_tk_gpu_target_destroy(target);
    yasl_vulkan_destroy_surface(win);
    wui_tk_renderer_destroy(r);
    wui_tk_font_done_session(fonts);
    yasl_surface_destroy(win);
    yasl_shutdown();
    puts("PASS: vk_pixel_capture_live");
    return 0;
}
