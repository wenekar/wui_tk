/* Live Vulkan presentation test. It presents wui_tk swapchain targets and cell-grid surfaces on a
 * YASL window, and stubs in the Vulkan function table of the GPU context inject acquire, present,
 * and wait results, so the renderer handles each result on a real swapchain. The test returns 77
 * (the Meson and CTest skip code) without a Wayland or X11 display, a Vulkan device, or a surface
 * that the device can present to; the Meson test setup `weston` supplies a private display. The
 * first argument, when given, selects the YASL backend: wayland or x11. */

/* The checks are asserts, so keep them in release builds. */
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "render/gpu/vulkan/internal.h"

#include "wui_tk/gpu.h"
#include "wui_tk/scene.h"
#ifdef WUI_TK_ENABLE_CELL_GRID
#include "wui_tk/damage.h"
#include "wui_tk/grid.h"
#endif

#include <yasl/vulkan.h>
#include <yasl/yasl.h>

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP 77

enum { WIN_W = 320, WIN_H = 200, FRAME_ATTEMPTS = 100, ATTEMPT_WAIT_MS = 5 };

static struct {
    PFN_vkAcquireNextImageKHR acquire;
    PFN_vkQueuePresentKHR present;
    PFN_vkCreateSwapchainKHR create_swapchain;
    PFN_vkGetSemaphoreCounterValue counter_value;
    PFN_vkWaitSemaphores wait_semaphores;
    PFN_vkCmdCopyBufferToImage copy_buffer_to_image;
} real;

/* Results that the next matching call returns; VK_SUCCESS and 0 inject nothing. Each stub clears
 * its field when it applies the injection. */
static struct {
    VkResult acquire;
    VkResult present;
    uint64_t failed_wait_serial;
} inject;

static struct {
    unsigned presents;
    unsigned swapchains;
    uint64_t copied_texels;
} seen;

static VKAPI_ATTR VkResult VKAPI_CALL stub_acquire(
    VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore,
    VkFence fence, uint32_t *image_index) {
    VkResult injected = inject.acquire;
    /* An error acquires no image and signals nothing, so the real call does not run. */
    if (injected != VK_SUCCESS && injected != VK_SUBOPTIMAL_KHR) {
        inject.acquire = VK_SUCCESS;
        return injected;
    }
    VkResult vr = real.acquire(device, swapchain, timeout, semaphore, fence, image_index);
    if (vr == VK_SUCCESS && injected == VK_SUBOPTIMAL_KHR) {
        inject.acquire = VK_SUCCESS;
        return VK_SUBOPTIMAL_KHR;
    }
    return vr;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_present(VkQueue queue, const VkPresentInfoKHR *info) {
    VkResult injected = inject.present;
    inject.present = VK_SUCCESS;
    seen.presents++;
    /* An enqueue failure leaves the image acquired and the wait semaphore signaled, so the real
     * call does not run. Every other injected result follows a real present, which consumes the
     * wait semaphore and releases the image as a rejected present does. */
    if (injected == VK_ERROR_OUT_OF_HOST_MEMORY || injected == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
        return injected;
    }
    VkResult vr = real.present(queue, info);
    if (injected != VK_SUCCESS && (vr == VK_SUCCESS || vr == VK_SUBOPTIMAL_KHR)) {
        return injected;
    }
    return vr;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_create_swapchain(
    VkDevice device, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *allocator,
    VkSwapchainKHR *swapchain) {
    seen.swapchains++;
    return real.create_swapchain(device, info, allocator, swapchain);
}

/* While a failed wait is injected, the timeline reports that serial as pending, so
 * wui_tk_gpu_wait_serial() calls vkWaitSemaphores() for it even when the GPU has finished. */
static VKAPI_ATTR VkResult VKAPI_CALL stub_counter_value(
    VkDevice device, VkSemaphore semaphore, uint64_t *value) {
    VkResult vr = real.counter_value(device, semaphore, value);
    if (vr == VK_SUCCESS && inject.failed_wait_serial != 0u &&
        *value >= inject.failed_wait_serial) {
        *value = inject.failed_wait_serial - 1u;
    }
    return vr;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_wait_semaphores(
    VkDevice device, const VkSemaphoreWaitInfo *info, uint64_t timeout) {
    if (inject.failed_wait_serial != 0u && info->semaphoreCount == 1u &&
        info->pValues[0] == inject.failed_wait_serial) {
        inject.failed_wait_serial = 0u;
        return VK_TIMEOUT;
    }
    return real.wait_semaphores(device, info, timeout);
}

static VKAPI_ATTR void VKAPI_CALL stub_copy_buffer_to_image(
    VkCommandBuffer cmd, VkBuffer src, VkImage dst, VkImageLayout layout, uint32_t count,
    const VkBufferImageCopy *regions) {
    for (uint32_t i = 0u; i < count; i++) {
        seen.copied_texels += (uint64_t)regions[i].imageExtent.width * regions[i].imageExtent.height;
    }
    real.copy_buffer_to_image(cmd, src, dst, layout, count, regions);
}

static void install_stubs(wui_tk_gpu_context *ctx) {
    real.acquire = ctx->vk.AcquireNextImageKHR;
    real.present = ctx->vk.QueuePresentKHR;
    real.create_swapchain = ctx->vk.CreateSwapchainKHR;
    real.counter_value = ctx->vk.GetSemaphoreCounterValue;
    real.wait_semaphores = ctx->vk.WaitSemaphores;
    real.copy_buffer_to_image = ctx->vk.CmdCopyBufferToImage;
    ctx->vk.AcquireNextImageKHR = stub_acquire;
    ctx->vk.QueuePresentKHR = stub_present;
    ctx->vk.CreateSwapchainKHR = stub_create_swapchain;
    ctx->vk.GetSemaphoreCounterValue = stub_counter_value;
    ctx->vk.WaitSemaphores = stub_wait_semaphores;
    ctx->vk.CmdCopyBufferToImage = stub_copy_buffer_to_image;
}

/* Dispatches YASL events for up to timeout_ms. Aborts the test when the display connection is
 * lost, because every later present would fail for that reason instead of the injected one. */
static void pump(int timeout_ms) {
    yasl_event event;
    int result;
    while ((result = yasl_wait_event(&event, timeout_ms)) == 1) {
        if (event.type == YASL_EVENT_DISPLAY_LOST) {
            fprintf(stderr, "vk_present_live: the display connection was lost\n");
            exit(1);
        }
        timeout_ms = 0;
    }
    assert(result == 0);
}

static const char *result_name(VkResult vr) {
    switch (vr) {
    case VK_SUCCESS: return "SUCCESS";
    case VK_SUBOPTIMAL_KHR: return "SUBOPTIMAL";
    case VK_ERROR_OUT_OF_DATE_KHR: return "OUT_OF_DATE";
    case VK_ERROR_SURFACE_LOST_KHR: return "SURFACE_LOST";
    case VK_ERROR_DEVICE_LOST: return "DEVICE_LOST";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "OUT_OF_DEVICE_MEMORY";
    default: return "other";
    }
}

/* vkQueuePresentKHR results that leave the frame unshown. */
static const VkResult NOT_SHOWN[] = {
    VK_ERROR_OUT_OF_DATE_KHR,
    VK_ERROR_SURFACE_LOST_KHR,
    VK_ERROR_DEVICE_LOST,
    VK_ERROR_OUT_OF_HOST_MEMORY,
    VK_ERROR_OUT_OF_DEVICE_MEMORY,
};

static wui_tk_status target_present(wui_tk_gpu_target *t, const wui_tk_scene *scene) {
    wui_tk_status st = wui_tk_gpu_target_present(t, scene, 1.0f, wui_tk_rgb(20, 40, 60), 0u);
    pump(0);
    return st;
}

/* Presents a frame that the presentation engine shows and checks whether the call rebuilt the
 * swapchain first. */
static void expect_target_shown(wui_tk_gpu_target *t, const wui_tk_scene *scene, bool rebuilds,
                                const char *after) {
    unsigned swapchains = seen.swapchains;
    VkSwapchainKHR before = t->swapchain;
    unsigned presents = seen.presents;
    wui_tk_status st = target_present(t, scene);
    if (st != WUI_TK_OK || seen.presents != presents + 1u ||
        seen.swapchains != swapchains + (rebuilds ? 1u : 0u) || t->needs_rebuild ||
        (t->swapchain != before) != rebuilds) {
        fprintf(stderr, "vk_present_live: target frame after %s: status %d, %u presents, "
                "%u swapchains created, expected a rebuild: %d\n",
                after, (int)st, seen.presents - presents, seen.swapchains - swapchains,
                (int)rebuilds);
    }
    assert(st == WUI_TK_OK);
    assert(seen.presents == presents + 1u);
    assert(seen.swapchains == swapchains + (rebuilds ? 1u : 0u));
    assert(!t->needs_rebuild);
    assert((t->swapchain != before) == rebuilds);
}

static void target_cases(wui_tk_gpu_context *ctx, wui_tk_gpu_target *t) {
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, WIN_W, WIN_H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(&scene, wui_tk_rect2f_make(16.0f, 16.0f, 64.0f, 32.0f),
                                 wui_tk_rgb(200, 120, 40), 4.0f, wui_tk_rgb(0, 0, 0), 0.0f,
                                 0xFu) == WUI_TK_OK);

    expect_target_shown(t, &scene, false, "creation");

    /* A rejected present returns WUI_TK_ERR_IO, and the next call rebuilds and presents. */
    for (size_t i = 0u; i < sizeof(NOT_SHOWN) / sizeof(NOT_SHOWN[0]); i++) {
        unsigned swapchains = seen.swapchains;
        inject.present = NOT_SHOWN[i];
        wui_tk_status st = target_present(t, &scene);
        if (st != WUI_TK_ERR_IO || !t->needs_rebuild) {
            fprintf(stderr, "vk_present_live: target present %s returned status %d\n",
                    result_name(NOT_SHOWN[i]), (int)st);
        }
        assert(inject.present == VK_SUCCESS);
        assert(st == WUI_TK_ERR_IO);
        assert(t->needs_rebuild);
        assert(seen.swapchains == swapchains);
        expect_target_shown(t, &scene, true, result_name(NOT_SHOWN[i]));
    }

    /* A suboptimal present shows the frame, and the next call rebuilds. */
    inject.present = VK_SUBOPTIMAL_KHR;
    assert(target_present(t, &scene) == WUI_TK_OK);
    assert(t->needs_rebuild);
    expect_target_shown(t, &scene, true, "a SUBOPTIMAL present");

    /* An out-of-date acquire drops the frame before its present. */
    unsigned presents = seen.presents;
    inject.acquire = VK_ERROR_OUT_OF_DATE_KHR;
    assert(target_present(t, &scene) == WUI_TK_ERR_IO);
    assert(inject.acquire == VK_SUCCESS);
    assert(t->needs_rebuild);
    assert(seen.presents == presents);
    expect_target_shown(t, &scene, true, "an OUT_OF_DATE acquire");

    /* A suboptimal acquire across a resize presents the acquired image of the swapchain that
     * the resize built, and the next call rebuilds again. */
    unsigned swapchains = seen.swapchains;
    assert(wui_tk_gpu_target_resize(t, WIN_W - 40u, WIN_H - 20u) == WUI_TK_OK);
    inject.acquire = VK_SUBOPTIMAL_KHR;
    presents = seen.presents;
    assert(target_present(t, &scene) == WUI_TK_OK);
    assert(inject.acquire == VK_SUCCESS);
    assert(seen.presents == presents + 1u);
    assert(seen.swapchains == swapchains + 1u);
    assert(t->needs_rebuild);
    expect_target_shown(t, &scene, true, "a SUBOPTIMAL acquire");

    if (t->capture_supported) {
        size_t bytes = (size_t)t->extent.width * (size_t)t->extent.height * 4u;
        uint8_t *px = (uint8_t *)malloc(bytes);
        assert(px != NULL);
        uint32_t w = 1u, h = 1u;

        /* A capture whose present the presentation engine rejects reports no extent. */
        inject.present = VK_ERROR_OUT_OF_DATE_KHR;
        assert(wui_tk_gpu_target_capture(t, &scene, 1.0f, wui_tk_rgb(20, 40, 60), 0u,
                                         px, bytes, &w, &h) == WUI_TK_ERR_IO);
        pump(0);
        assert(w == 0u && h == 0u);
        assert(t->needs_rebuild);
        expect_target_shown(t, &scene, true, "a rejected capture present");

        /* A capture whose readback wait fails drops the frame with its image acquired, and the
         * next call rebuilds the swapchain, which releases the image. */
        presents = seen.presents;
        inject.failed_wait_serial = ctx->next_serial;
        w = h = 1u;
        assert(wui_tk_gpu_target_capture(t, &scene, 1.0f, wui_tk_rgb(20, 40, 60), 0u,
                                         px, bytes, &w, &h) == WUI_TK_ERR_IO);
        pump(0);
        assert(inject.failed_wait_serial == 0u);
        assert(w == 0u && h == 0u);
        assert(seen.presents == presents);
        assert(t->needs_rebuild);
        expect_target_shown(t, &scene, true, "a failed capture wait");

        assert(wui_tk_gpu_target_capture(t, &scene, 1.0f, wui_tk_rgb(20, 40, 60), 0u,
                                         px, bytes, &w, &h) == WUI_TK_OK);
        pump(0);
        assert(w == t->extent.width && h == t->extent.height);
        free(px);
    } else {
        puts("vk_present_live: the surface does not support capture; capture cases skipped");
    }
    wui_tk_scene_destroy(&scene);
}

#ifdef WUI_TK_ENABLE_CELL_GRID

struct grid_case {
    wui_tk_gpu_context *ctx;
    wui_tk_grid_surface surface;
    wui_tk_gpu_target_desc drawable;
    /* UI scene of GRID_FRAME frames, or NULL for an empty frame. */
    const wui_tk_scene *ui;
    uint32_t *pixels;
};

enum grid_kind { GRID_FRAME, GRID_PIXELS };

/* Present results that reject a frame after its command buffer was submitted: one that consumes
 * the wait semaphore and one that fails to enqueue the present. */
static const VkResult REJECTED_AFTER_SUBMIT[] = {
    VK_ERROR_OUT_OF_DATE_KHR,
    VK_ERROR_OUT_OF_HOST_MEMORY,
};

/* Draws one frame per attempt until a frame reaches vkQueuePresentKHR and returns that frame's
 * status. The grid path waits at most a few milliseconds for a swapchain image and drops the frame
 * when none is free, which depends on when the compositor releases buffers, so a frame dropped
 * before its present is not part of the result under test. Waiting for the GPU before each
 * attempt keeps a frame slot free. */
static wui_tk_gpu_grid_status grid_present(struct grid_case *gc, enum grid_kind kind,
                                           wui_tk_vec2i size, const wui_tk_damage *damage) {
    for (int attempt = 0; attempt < FRAME_ATTEMPTS; attempt++) {
        assert(wui_tk_gpu_wait_serial(gc->ctx, wui_tk_gpu_submitted_serial(gc->ctx), UINT64_MAX));
        unsigned presents = seen.presents;
        seen.copied_texels = 0u;
        wui_tk_framebuffer fb = { .drawable = &gc->drawable, .size = size };
        wui_tk_gpu_grid_status st;
        if (kind == GRID_FRAME) {
            wui_tk_gpu_grid_frame frame = { .ui = gc->ui, .base = 0xFF204060u, .repaint = true };
            st = wui_tk_gpu_draw_grid_frame(gc->ctx, &fb, &gc->surface, &frame);
        } else {
            fb.pixels = gc->pixels;
            st = wui_tk_gpu_present_pixels(gc->ctx, &gc->surface, &fb, damage);
        }
        assert(st != WUI_TK_GPU_GRID_UNUSED);
        if (seen.presents != presents) {
            assert(seen.presents == presents + 1u);
            pump(0);
            return st;
        }
        assert(st == WUI_TK_GPU_GRID_DROPPED);
        pump(ATTEMPT_WAIT_MS);
    }
    fprintf(stderr, "vk_present_live: no grid frame reached its present in %d attempts\n",
            FRAME_ATTEMPTS);
    exit(1);
}

static void expect_grid_shown(struct grid_case *gc, enum grid_kind kind, wui_tk_vec2i size,
                              bool rebuilds, const char *after) {
    unsigned swapchains = seen.swapchains;
    wui_tk_gpu_grid_status st = grid_present(gc, kind, size, NULL);
    if (st != WUI_TK_GPU_GRID_PRESENTED || seen.swapchains != swapchains + (rebuilds ? 1u : 0u)) {
        fprintf(stderr, "vk_present_live: grid frame after %s: status %d, %u swapchains created, "
                "expected a rebuild: %d\n",
                after, (int)st, seen.swapchains - swapchains, (int)rebuilds);
    }
    assert(st == WUI_TK_GPU_GRID_PRESENTED);
    assert(seen.swapchains == swapchains + (rebuilds ? 1u : 0u));
}

static void grid_cases(wui_tk_gpu_context *ctx, VkSurfaceKHR vk_surface) {
    struct grid_case gc = {
        .ctx = ctx,
        .drawable = { .vk_surface = (void *)vk_surface },
    };
    const wui_tk_vec2i size = wui_tk_vec2i_make(WIN_W, WIN_H);
    const wui_tk_vec2i resized = wui_tk_vec2i_make(WIN_W - 40, WIN_H - 20);

    unsigned swapchains = seen.swapchains;
    assert(grid_present(&gc, GRID_FRAME, size, NULL) == WUI_TK_GPU_GRID_PRESENTED);
    assert(seen.swapchains == swapchains + 1u);
    assert(gc.surface.gpu != NULL);

    /* A rejected present drops the frame, and the next frame rebuilds and presents. */
    for (size_t i = 0u; i < sizeof(NOT_SHOWN) / sizeof(NOT_SHOWN[0]); i++) {
        swapchains = seen.swapchains;
        inject.present = NOT_SHOWN[i];
        wui_tk_gpu_grid_status st = grid_present(&gc, GRID_FRAME, size, NULL);
        if (st != WUI_TK_GPU_GRID_DROPPED) {
            fprintf(stderr, "vk_present_live: grid present %s returned status %d\n",
                    result_name(NOT_SHOWN[i]), (int)st);
        }
        assert(inject.present == VK_SUCCESS);
        assert(st == WUI_TK_GPU_GRID_DROPPED);
        assert(seen.swapchains == swapchains);
        expect_grid_shown(&gc, GRID_FRAME, size, true, result_name(NOT_SHOWN[i]));
    }

    inject.present = VK_SUBOPTIMAL_KHR;
    swapchains = seen.swapchains;
    assert(grid_present(&gc, GRID_FRAME, size, NULL) == WUI_TK_GPU_GRID_PRESENTED);
    assert(seen.swapchains == swapchains);
    expect_grid_shown(&gc, GRID_FRAME, size, true, "a SUBOPTIMAL present");

    /* An out-of-date acquire rebuilds within the frame and acquires again. */
    inject.acquire = VK_ERROR_OUT_OF_DATE_KHR;
    expect_grid_shown(&gc, GRID_FRAME, size, true, "an OUT_OF_DATE acquire");
    assert(inject.acquire == VK_SUCCESS);

    /* A suboptimal acquire across a resize presents the image acquired from the swapchain that
     * the resize built. A rebuild before the present would destroy that image's acquire
     * semaphore while its signal is pending and drop the frame. */
    inject.acquire = VK_SUBOPTIMAL_KHR;
    expect_grid_shown(&gc, GRID_FRAME, resized, true, "a resize");
    assert(inject.acquire == VK_SUCCESS);
    expect_grid_shown(&gc, GRID_FRAME, resized, true, "a SUBOPTIMAL acquire");

    /* A rejected present keeps the uploads of the frame, whose command buffer ran: the next frame
     * draws the same image without uploading it again. */
    enum { IMAGE_W = 16, IMAGE_H = 16 };
    static uint32_t texels[IMAGE_W * IMAGE_H];
    for (size_t i = 0u; i < IMAGE_W * IMAGE_H; i++) {
        texels[i] = 0xFF000000u | (uint32_t)(i * 0x010305u);
    }
    for (size_t i = 0u; i < sizeof(REJECTED_AFTER_SUBMIT) / sizeof(REJECTED_AFTER_SUBMIT[0]); i++) {
        /* A new generation makes the image a new upload in the rejected frame. */
        const wui_tk_image_ref image = {
            .pixels = texels, .size = { IMAGE_W, IMAGE_H }, .gen = 1u + i,
        };
        wui_tk_scene ui = {0};
        assert(wui_tk_scene_add_cpu_image_px(&ui, wui_tk_vec2i_make(24, 24), &image) == WUI_TK_OK);
        gc.ui = &ui;
        inject.present = REJECTED_AFTER_SUBMIT[i];
        assert(grid_present(&gc, GRID_FRAME, resized, NULL) == WUI_TK_GPU_GRID_DROPPED);
        assert(seen.copied_texels == IMAGE_W * IMAGE_H);
        swapchains = seen.swapchains;
        wui_tk_gpu_grid_status st = grid_present(&gc, GRID_FRAME, resized, NULL);
        if (st != WUI_TK_GPU_GRID_PRESENTED || seen.copied_texels != 0u) {
            fprintf(stderr, "vk_present_live: grid frame after %s: status %d, uploaded %llu "
                    "texels\n", result_name(REJECTED_AFTER_SUBMIT[i]), (int)st,
                    (unsigned long long)seen.copied_texels);
        }
        assert(st == WUI_TK_GPU_GRID_PRESENTED);
        assert(seen.copied_texels == 0u);
        assert(seen.swapchains == swapchains + 1u);
        gc.ui = NULL;
        wui_tk_scene_destroy(&ui);
    }

    /* A rejected present keeps the uploaded pixels: the next frame uploads only its damage. */
    size_t count = (size_t)resized.x * (size_t)resized.y;
    gc.pixels = (uint32_t *)malloc(count * sizeof(*gc.pixels));
    assert(gc.pixels != NULL);
    for (size_t i = 0u; i < count; i++) {
        gc.pixels[i] = 0xFF000000u | (uint32_t)(i * 2654435761u >> 8);
    }
    assert(grid_present(&gc, GRID_PIXELS, resized, NULL) == WUI_TK_GPU_GRID_PRESENTED);
    assert(seen.copied_texels == count);
    wui_tk_damage damage = {0};
    wui_tk_damage_add(&damage, wui_tk_rect2i_make(8, 8, 8, 8));
    for (size_t i = 0u; i < sizeof(REJECTED_AFTER_SUBMIT) / sizeof(REJECTED_AFTER_SUBMIT[0]); i++) {
        inject.present = REJECTED_AFTER_SUBMIT[i];
        assert(grid_present(&gc, GRID_PIXELS, resized, &damage) == WUI_TK_GPU_GRID_DROPPED);
        assert(seen.copied_texels == 64u);
        swapchains = seen.swapchains;
        if (grid_present(&gc, GRID_PIXELS, resized, &damage) != WUI_TK_GPU_GRID_PRESENTED ||
            seen.copied_texels != 64u) {
            fprintf(stderr, "vk_present_live: pixels after %s uploaded %llu texels\n",
                    result_name(REJECTED_AFTER_SUBMIT[i]), (unsigned long long)seen.copied_texels);
        }
        assert(seen.copied_texels == 64u);
        assert(seen.swapchains == swapchains + 1u);
    }

    wui_tk_gpu_grid_surface_free(gc.surface.gpu);
    free(gc.pixels);
}

#endif /* WUI_TK_ENABLE_CELL_GRID */

int main(int argc, char **argv) {
    enum yasl_backend backend = YASL_BACKEND_AUTO;
    if (argc > 1) {
        if (strcmp(argv[1], "wayland") == 0) {
            backend = YASL_BACKEND_WAYLAND;
        } else if (strcmp(argv[1], "x11") == 0) {
            backend = YASL_BACKEND_X11;
        } else {
            fprintf(stderr, "usage: %s [wayland|x11]\n", argv[0]);
            return 2;
        }
    }
    if (!getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY")) {
        puts("SKIP: no display");
        return SKIP;
    }
    if (yasl_init(&(struct yasl_options){ .backend = backend }) < 0) {
        fprintf(stderr, "vk_present_live: yasl_init failed (errno %d)\n", errno);
        return 1;
    }
    yasl_surface *surface = yasl_surface_create(&(struct yasl_surface_options){
        .title = "wui_tk present results", .width = WIN_W, .height = WIN_H,
        .type = YASL_SURFACE_NATIVE,
    });
    assert(surface != NULL);
    pump(0);

    wui_tk_gpu_context *ctx = wui_tk_gpu_create(&(wui_tk_gpu_desc){ .allow_software_vulkan = true });
    wui_tk_gpu_native_handles handles = {0};
    if (!ctx || wui_tk_gpu_backend(ctx) != WUI_TK_GPU_BACKEND_VULKAN ||
        !wui_tk_gpu_get_native_handles(ctx, &handles) || !(yasl_get_features() & YASL_FEATURE_VULKAN)) {
        puts("SKIP: no Vulkan device or no YASL Vulkan surfaces");
        wui_tk_gpu_destroy(ctx);
        yasl_surface_destroy(surface);
        yasl_shutdown();
        return SKIP;
    }
    wui_tk_str device = wui_tk_gpu_description(ctx);
    printf("vk_present_live: %.*s\n", (int)device.len, device.data);

    struct yasl_vulkan_requirements reqs = {0};
    /* The context already created its instance with every surface extension, as the YASL host
     * does, so EBUSY is not an error. */
    if (yasl_vulkan_init((PFN_vkGetInstanceProcAddr)handles.vk_get_instance_proc_addr, &reqs) != 0) {
        assert(errno == EBUSY);
    }
    VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
    assert(yasl_vulkan_create_surface(surface, (VkInstance)handles.vk_instance, NULL,
                                      &vk_surface) == VK_SUCCESS);

    install_stubs(ctx);
    unsigned swapchains = seen.swapchains;
    wui_tk_gpu_target *target = wui_tk_gpu_target_create(ctx, &(wui_tk_gpu_target_desc){
        .vk_surface = (void *)vk_surface, .width = WIN_W, .height = WIN_H,
    });
    if (!target) {
        puts("SKIP: the device cannot present to the window surface");
        yasl_vulkan_destroy_surface(surface);
        wui_tk_gpu_destroy(ctx);
        yasl_surface_destroy(surface);
        yasl_shutdown();
        return SKIP;
    }
    assert(seen.swapchains == swapchains + 1u);
    target_cases(ctx, target);
    /* A surface has one swapchain at a time, so the target goes before the grid surface uses
     * the same window. */
    wui_tk_gpu_target_destroy(target);

#ifdef WUI_TK_ENABLE_CELL_GRID
    grid_cases(ctx, vk_surface);
#endif

    yasl_vulkan_destroy_surface(surface);
    wui_tk_gpu_destroy(ctx);
    yasl_surface_destroy(surface);
    yasl_shutdown();
    printf("vk_present_live: %u presents, %u swapchains\n", seen.presents, seen.swapchains);
    return 0;
}
