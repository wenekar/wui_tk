/* Live Vulkan presentation test. It presents wui_tk swapchain targets and cell-grid surfaces on
 * YASL windows, and stubs in the Vulkan function table of the GPU context inject acquire, record,
 * submit, present, and wait results so the renderer exercises every recovery, maintenance1, mode
 * switching, retirement, and multi-window close path on real swapchains. The test returns 77
 * (the Meson and CTest skip code) without a Wayland or X11 display, a Vulkan device, or a surface
 * that the device can present to; the Meson test setup `weston` supplies a private display. The
 * first argument, when given, selects the YASL backend: wayland or x11. */

/* The checks are asserts, so preserve them in release builds. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "render/gpu/vulkan/internal.h"

#include "wui_tk/gpu.h"
#include "wui_tk/host_spi.h"
#include "wui_tk/scene.h"
#ifdef WUI_TK_ENABLE_CELL_GRID
#include "render/internal/grid_draw.h"
#include "wui_tk/damage.h"
#include "wui_tk/grid.h"
#endif

#include <yasl/vulkan.h>
#include <yasl/yasl.h>

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SKIP 77

enum { WIN_W = 320, WIN_H = 200, FRAME_ATTEMPTS = 100, ATTEMPT_WAIT_MS = 5 };

static struct {
    PFN_vkAcquireNextImageKHR acquire;
    PFN_vkQueuePresentKHR present;
    PFN_vkCreateSwapchainKHR create_swapchain;
    PFN_vkReleaseSwapchainImagesKHR release_images;
    PFN_vkDeviceWaitIdle device_wait_idle;
    PFN_vkBeginCommandBuffer begin_cmd;
    PFN_vkEndCommandBuffer end_cmd;
    PFN_vkQueueSubmit2 queue_submit2;
    PFN_vkGetSemaphoreCounterValue counter_value;
    PFN_vkWaitSemaphores wait_semaphores;
    PFN_vkCmdCopyBufferToImage copy_buffer_to_image;
    PFN_vkDestroyBuffer destroy_buffer;
} real;

/* Results that the next matching call returns; VK_SUCCESS and 0 inject nothing. Each stub clears
 * its one-shot field when it applies the injection. */
static struct {
    VkResult acquire;
    VkResult present;
    bool fail_begin_cmd;
    bool fail_end_cmd;
    bool fail_submit;
    bool expect_nonblocking_acquire;
    uint64_t failed_wait_serial;
    uint64_t cap_completed_serial;
    uint64_t forbid_wait_serial;
    VkBuffer watch_buffer;
    uint64_t watch_serial;
} inject;

static struct {
    unsigned presents;
    unsigned swapchains;
    unsigned releases;
    unsigned device_wait_idle;
    unsigned forbidden_wait_hit;
    unsigned nonblocking_acquire_hit;
    unsigned blocking_acquire_hit;
    bool watched_serial_waited;
    unsigned watched_buffer_destroyed;
    unsigned watched_buffer_destroyed_early;
    bool saw_fence_info;
    bool saw_mode_info;
    bool saw_id2_info;
    bool saw_timing_info;
    uint64_t last_present_id;
    uint64_t last_timing_target_time;
    VkPresentTimingInfoFlagsEXT last_timing_flags;
    unsigned id2_presents;
    unsigned timed_presents;
    VkPresentModeKHR last_present_mode;
    uint64_t copied_texels;
} seen;

static VKAPI_ATTR VkResult VKAPI_CALL stub_acquire(
    VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore,
    VkFence fence, uint32_t *image_index) {
    if (inject.expect_nonblocking_acquire) {
        if (timeout == 0u) {
            seen.nonblocking_acquire_hit++;
        } else {
            seen.blocking_acquire_hit++;
        }
        inject.expect_nonblocking_acquire = false;
    }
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
    seen.saw_fence_info = false;
    seen.saw_mode_info = false;
    seen.saw_id2_info = false;
    seen.saw_timing_info = false;
    seen.last_timing_target_time = 0u;
    seen.last_timing_flags = 0u;
    for (const VkBaseInStructure *p = (const VkBaseInStructure *)info->pNext; p; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR) {
            seen.saw_fence_info = true;
        } else if (p->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_KHR) {
            const VkSwapchainPresentModeInfoKHR *mi = (const VkSwapchainPresentModeInfoKHR *)p;
            seen.saw_mode_info = true;
            if (mi->swapchainCount > 0u && mi->pPresentModes) {
                seen.last_present_mode = mi->pPresentModes[0];
            }
        } else if (p->sType == VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR) {
            const VkPresentId2KHR *id2 = (const VkPresentId2KHR *)p;
            seen.saw_id2_info = true;
            seen.id2_presents++;
            if (id2->swapchainCount > 0u && id2->pPresentIds) {
                seen.last_present_id = id2->pPresentIds[0];
            }
        } else if (p->sType == VK_STRUCTURE_TYPE_PRESENT_TIMINGS_INFO_EXT) {
            const VkPresentTimingsInfoEXT *ti = (const VkPresentTimingsInfoEXT *)p;
            seen.saw_timing_info = true;
            seen.timed_presents++;
            if (ti->swapchainCount > 0u && ti->pTimingInfos) {
                seen.last_timing_target_time = ti->pTimingInfos[0].targetTime;
                seen.last_timing_flags = ti->pTimingInfos[0].flags;
            }
        }
    }
    /* An enqueue failure leaves the image acquired and the wait semaphore with a pending signal,
     * so the real call does not run. Every other injected result follows a real present, which
     * consumes the wait semaphore and signals the present fence as a rejected present does. */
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

static VKAPI_ATTR VkResult VKAPI_CALL stub_release_images(
    VkDevice device, const VkReleaseSwapchainImagesInfoKHR *info) {
    seen.releases += info ? info->imageIndexCount : 0u;
    return real.release_images(device, info);
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_device_wait_idle(VkDevice device) {
    seen.device_wait_idle++;
    return real.device_wait_idle(device);
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_begin_cmd(
    VkCommandBuffer cmd, const VkCommandBufferBeginInfo *info) {
    if (inject.fail_begin_cmd) {
        inject.fail_begin_cmd = false;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    return real.begin_cmd(cmd, info);
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_end_cmd(VkCommandBuffer cmd) {
    if (inject.fail_end_cmd) {
        inject.fail_end_cmd = false;
        /* End the real command buffer so the validation layer sees a closed buffer before pool
         * reset on the next frame, while reporting a failure to the renderer. */
        (void)real.end_cmd(cmd);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    return real.end_cmd(cmd);
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_queue_submit2(
    VkQueue queue, uint32_t submit_count, const VkSubmitInfo2 *submits, VkFence fence) {
    if (inject.fail_submit) {
        inject.fail_submit = false;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    return real.queue_submit2(queue, submit_count, submits, fence);
}

/* While a failed wait or a cap is injected, the timeline reports the capped value so
 * wui_tk_gpu_wait_serial() calls vkWaitSemaphores() even when the GPU has already finished. */
static VKAPI_ATTR VkResult VKAPI_CALL stub_counter_value(
    VkDevice device, VkSemaphore semaphore, uint64_t *value) {
    VkResult vr = real.counter_value(device, semaphore, value);
    if (vr == VK_SUCCESS) {
        if (inject.failed_wait_serial != 0u && *value >= inject.failed_wait_serial) {
            *value = inject.failed_wait_serial - 1u;
        }
        if (inject.cap_completed_serial != 0u && *value > inject.cap_completed_serial) {
            *value = inject.cap_completed_serial;
        }
    }
    return vr;
}

static VKAPI_ATTR VkResult VKAPI_CALL stub_wait_semaphores(
    VkDevice device, const VkSemaphoreWaitInfo *info, uint64_t timeout) {
    if (inject.forbid_wait_serial != 0u && info->semaphoreCount == 1u &&
        info->pValues[0] >= inject.forbid_wait_serial) {
        seen.forbidden_wait_hit++;
        return VK_TIMEOUT;
    }
    if (inject.failed_wait_serial != 0u && info->semaphoreCount == 1u &&
        info->pValues[0] == inject.failed_wait_serial) {
        inject.failed_wait_serial = 0u;
        return VK_TIMEOUT;
    }
    VkResult vr = real.wait_semaphores(device, info, timeout);
    if (vr == VK_SUCCESS && inject.watch_serial != 0u && info->semaphoreCount == 1u &&
        info->pValues[0] >= inject.watch_serial) {
        seen.watched_serial_waited = true;
    }
    return vr;
}

static VKAPI_ATTR void VKAPI_CALL stub_destroy_buffer(
    VkDevice device, VkBuffer buffer, const VkAllocationCallbacks *allocator) {
    if (inject.watch_buffer != VK_NULL_HANDLE && buffer == inject.watch_buffer) {
        if (!seen.watched_serial_waited) {
            seen.watched_buffer_destroyed_early++;
        }
        seen.watched_buffer_destroyed++;
    }
    real.destroy_buffer(device, buffer, allocator);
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
    real.release_images = ctx->vk.ReleaseSwapchainImagesKHR;
    real.device_wait_idle = ctx->vk.DeviceWaitIdle;
    real.begin_cmd = ctx->vk.BeginCommandBuffer;
    real.end_cmd = ctx->vk.EndCommandBuffer;
    real.queue_submit2 = ctx->vk.QueueSubmit2;
    real.counter_value = ctx->vk.GetSemaphoreCounterValue;
    real.wait_semaphores = ctx->vk.WaitSemaphores;
    real.copy_buffer_to_image = ctx->vk.CmdCopyBufferToImage;
    real.destroy_buffer = ctx->vk.DestroyBuffer;

    ctx->vk.AcquireNextImageKHR = stub_acquire;
    ctx->vk.QueuePresentKHR = stub_present;
    ctx->vk.CreateSwapchainKHR = stub_create_swapchain;
    if (ctx->vk.ReleaseSwapchainImagesKHR) {
        ctx->vk.ReleaseSwapchainImagesKHR = stub_release_images;
    }
    if (ctx->vk.DeviceWaitIdle) {
        ctx->vk.DeviceWaitIdle = stub_device_wait_idle;
    }
    ctx->vk.BeginCommandBuffer = stub_begin_cmd;
    ctx->vk.EndCommandBuffer = stub_end_cmd;
    ctx->vk.QueueSubmit2 = stub_queue_submit2;
    ctx->vk.GetSemaphoreCounterValue = stub_counter_value;
    ctx->vk.WaitSemaphores = stub_wait_semaphores;
    ctx->vk.CmdCopyBufferToImage = stub_copy_buffer_to_image;
    ctx->vk.DestroyBuffer = stub_destroy_buffer;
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

static bool is_enqueue_failure(VkResult vr) {
    return vr == VK_ERROR_OUT_OF_HOST_MEMORY || vr == VK_ERROR_OUT_OF_DEVICE_MEMORY;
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
    VkSwapchainKHR before = t->sc.swapchain;
    unsigned presents = seen.presents;
    wui_tk_status st = target_present(t, scene);
    if (st != WUI_TK_OK || seen.presents != presents + 1u ||
        seen.swapchains != swapchains + (rebuilds ? 1u : 0u) || t->needs_rebuild ||
        (t->sc.swapchain != before) != rebuilds) {
        fprintf(stderr, "vk_present_live: target frame after %s: status %d, %u presents, "
                "%u swapchains created, expected a rebuild: %d\n",
                after, (int)st, seen.presents - presents, seen.swapchains - swapchains,
                (int)rebuilds);
    }
    assert(st == WUI_TK_OK);
    assert(seen.presents == presents + 1u);
    assert(seen.swapchains == swapchains + (rebuilds ? 1u : 0u));
    assert(!t->needs_rebuild);
    assert((t->sc.swapchain != before) == rebuilds);
    if (t->sc.uses_maint1) {
        assert(seen.saw_fence_info);
        assert(seen.saw_mode_info);
    }
}

static void target_cases(wui_tk_gpu_context *ctx, wui_tk_gpu_target *t) {
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, WIN_W, WIN_H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(&scene, wui_tk_rect2f_make(16.0f, 16.0f, 64.0f, 32.0f),
                                 wui_tk_rgb(200, 120, 40), 4.0f, wui_tk_rgb(0, 0, 0), 0.0f,
                                 0xFu) == WUI_TK_OK);

    /* With deferred memory allocation, views are created on each image's first acquire rather
     * than at swapchain creation. */
    if (t->sc.deferred_alloc) {
        assert(t->sc.views_ready == 0u);
        for (uint32_t i = 0u; i < t->sc.image_count; i++) {
            assert(t->sc.views[i] == VK_NULL_HANDLE);
        }
    }

    expect_target_shown(t, &scene, false, "creation");

    if (t->sc.deferred_alloc) {
        assert(t->sc.views_ready != 0u);
        bool found_view = false;
        for (uint32_t i = 0u; i < t->sc.image_count; i++) {
            if ((t->sc.views_ready & (1u << i)) != 0u) {
                assert(t->sc.views[i] != VK_NULL_HANDLE);
                found_view = true;
            }
        }
        assert(found_view);
    }

    /* With maintenance1, pre-submit drop paths consume the acquire semaphore with an empty submit
     * and release the image on the next retire pass without rebuilding the swapchain. */
    for (int kind = 0; kind < 3; kind++) {
        VkSwapchainKHR before = t->sc.swapchain;
        unsigned presents = seen.presents;
        unsigned releases = seen.releases;
        if (kind == 0) {
            inject.fail_begin_cmd = true;
        } else if (kind == 1) {
            inject.fail_end_cmd = true;
        } else {
            inject.fail_submit = true;
        }
        assert(target_present(t, &scene) == WUI_TK_ERR_IO);
        assert(seen.presents == presents);
        if (ctx->maint1) {
            assert(seen.releases == releases);
            assert(t->sc.deferred_release_mask != 0u);
            assert(!t->needs_rebuild);
            assert(t->sc.swapchain == before);
            assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
            expect_target_shown(t, &scene, false, "a pre-submit drop");
            assert(seen.releases == releases + 1u);
            assert(t->sc.deferred_release_mask == 0u);
        } else {
            assert(t->needs_rebuild);
            expect_target_shown(t, &scene, true, "a pre-submit drop");
        }
    }

    /* Post-enqueue rejections force a rebuild; with maintenance1, enqueue failures recover via
     * empty-submit semaphore consumption and deferred image release without rebuilding. */
    for (size_t i = 0u; i < sizeof(NOT_SHOWN) / sizeof(NOT_SHOWN[0]); i++) {
        unsigned swapchains = seen.swapchains;
        unsigned releases = seen.releases;
        VkSwapchainKHR before = t->sc.swapchain;
        bool expect_rebuild = !ctx->maint1 || !is_enqueue_failure(NOT_SHOWN[i]);
        inject.present = NOT_SHOWN[i];
        wui_tk_status st = target_present(t, &scene);
        if (st != WUI_TK_ERR_IO || t->needs_rebuild != expect_rebuild) {
            fprintf(stderr, "vk_present_live: target present %s returned status %d (needs_rebuild=%d)\n",
                    result_name(NOT_SHOWN[i]), (int)st, (int)t->needs_rebuild);
        }
        assert(inject.present == VK_SUCCESS);
        assert(st == WUI_TK_ERR_IO);
        assert(t->needs_rebuild == expect_rebuild);
        assert(seen.swapchains == swapchains);
        assert(t->sc.swapchain == before);
        if (NOT_SHOWN[i] == VK_ERROR_DEVICE_LOST) {
            /* Clear the synthetic device-lost flag so later live checks on this context keep
             * exercising normal maintenance1 release and wait paths. */
            assert(atomic_load_explicit(&ctx->device_lost, memory_order_acquire));
            atomic_store_explicit(&ctx->device_lost, false, memory_order_release);
        }
        if (!expect_rebuild) {
            /* Wait for the empty consume submit so the next frame's retire pass flushes the
             * deferred image release deterministically. */
            assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
            assert(t->sc.deferred_release_mask != 0u);
        }
        expect_target_shown(t, &scene, expect_rebuild, result_name(NOT_SHOWN[i]));
        if (!expect_rebuild) {
            assert(seen.releases == releases + 1u);
            assert(t->sc.deferred_release_mask == 0u);
        }
    }

    /* When at least one image has a pending deferred release (fewer than image_count) and every
     * other image is owned by the presentation engine, a blocking acquire must probe with
     * timeout 0, flush the earliest deferred release on VK_NOT_READY, and retry without
     * deadlocking or rebuilding. */
    if (ctx->maint1) {
        unsigned releases = seen.releases;
        inject.present = VK_ERROR_OUT_OF_HOST_MEMORY;
        assert(target_present(t, &scene) == WUI_TK_ERR_IO);
        assert(!t->needs_rebuild);
        assert(t->sc.deferred_release_mask != 0u);

        uint64_t def_serial = 0u;
        for (uint32_t i = 0u; i < t->sc.image_count && i < WUI_TK_VK_SWAPCHAIN_IMAGES_MAX; i++) {
            if ((t->sc.deferred_release_mask & (1u << i)) != 0u) {
                def_serial = t->sc.deferred_release_serial[i];
                break;
            }
        }
        assert(def_serial > 1u);
        assert(wui_tk_gpu_wait_serial(ctx, def_serial, UINT64_MAX));

        seen.nonblocking_acquire_hit = 0u;
        seen.blocking_acquire_hit = 0u;
        inject.cap_completed_serial = def_serial - 1u;
        inject.expect_nonblocking_acquire = true;
        inject.acquire = VK_NOT_READY;
        expect_target_shown(t, &scene, false, "deferred-release acquire without deadlock");
        inject.cap_completed_serial = 0u;
        assert(inject.acquire == VK_SUCCESS);
        assert(!inject.expect_nonblocking_acquire);
        assert(seen.blocking_acquire_hit == 0u);
        assert(seen.nonblocking_acquire_hit == 1u);
        assert(seen.releases == releases + 1u);
        assert(t->sc.deferred_release_mask == 0u);
    }

    /* A suboptimal present shows the frame, and the next call rebuilds. */
    inject.present = VK_SUBOPTIMAL_KHR;
    assert(target_present(t, &scene) == WUI_TK_OK);
    assert(t->needs_rebuild);
    expect_target_shown(t, &scene, true, "a SUBOPTIMAL present");

    /* Some surfaces stay suboptimal. The next report at the same size keeps the swapchain until
     * a second has passed. */
    inject.present = VK_SUBOPTIMAL_KHR;
    assert(target_present(t, &scene) == WUI_TK_OK);
    assert(!t->needs_rebuild);
    inject.acquire = VK_SUBOPTIMAL_KHR;
    expect_target_shown(t, &scene, false, "a repeated SUBOPTIMAL present");
    t->suboptimal_ns -= UINT64_C(1000000000);
    inject.present = VK_SUBOPTIMAL_KHR;
    assert(target_present(t, &scene) == WUI_TK_OK);
    assert(t->needs_rebuild);
    expect_target_shown(t, &scene, true, "a SUBOPTIMAL present after a second");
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

    /* Rapid swapchain turnover (> 4 retirements) with the completed serial pinned exercises
     * retire-list saturation and oldest-entry eviction without calling vkDeviceWaitIdle. */
    uint64_t pin_base = wui_tk_gpu_submitted_serial(ctx);
    assert(pin_base > 1u);
    assert(wui_tk_gpu_wait_serial(ctx, pin_base, UINT64_MAX));
    unsigned idle_before_turnover = seen.device_wait_idle;
    if (ctx->maint1) {
        inject.cap_completed_serial = pin_base - 1u;
    }
    for (unsigned step = 0u; step < WUI_TK_VK_RETIRE_MAX + 2u; step++) {
        uint32_t w = WIN_W - ((step % 3u) + 1u) * 8u;
        uint32_t h = WIN_H - ((step % 3u) + 1u) * 4u;
        assert(wui_tk_gpu_target_resize(t, w, h) == WUI_TK_OK);
        expect_target_shown(t, &scene, true, "retire-list turnover");
        assert(t->retire_count <= WUI_TK_VK_RETIRE_MAX);
        if (ctx->maint1 && step >= WUI_TK_VK_RETIRE_MAX - 1u) {
            assert(t->retire_count == WUI_TK_VK_RETIRE_MAX);
            assert(seen.device_wait_idle == idle_before_turnover);
        }
    }
    inject.cap_completed_serial = 0u;
    assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
    /* Present a few steady frames so signaled fences reap every retired swapchain. */
    for (unsigned i = 0u; i < 4u; i++) {
        expect_target_shown(t, &scene, false, "post-turnover drain");
    }
    assert(t->retire_count == 0u);
    if (ctx->maint1) {
        assert(seen.device_wait_idle == idle_before_turnover);
    }

    if (t->sc.capture_supported) {
        size_t bytes = (size_t)t->sc.extent.width * (size_t)t->sc.extent.height * 4u;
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

        /* A capture whose readback wait fails drops the frame with its image acquired and a
         * pending signal on render_sem. With maintenance1, abandoning it consumes render_sem
         * and releases the image on the next retire pass without rebuilding. */
        presents = seen.presents;
        unsigned releases = seen.releases;
        inject.failed_wait_serial = ctx->next_serial;
        w = h = 1u;
        assert(wui_tk_gpu_target_capture(t, &scene, 1.0f, wui_tk_rgb(20, 40, 60), 0u,
                                         px, bytes, &w, &h) == WUI_TK_ERR_IO);
        pump(0);
        assert(inject.failed_wait_serial == 0u);
        assert(w == 0u && h == 0u);
        assert(seen.presents == presents);
        if (ctx->maint1) {
            assert(!t->needs_rebuild);
            assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
            expect_target_shown(t, &scene, false, "a failed capture wait");
            assert(seen.releases == releases + 1u);
        } else {
            assert(t->needs_rebuild);
            expect_target_shown(t, &scene, true, "a failed capture wait");
        }

        assert(wui_tk_gpu_target_capture(t, &scene, 1.0f, wui_tk_rgb(20, 40, 60), 0u,
                                         px, bytes, &w, &h) == WUI_TK_OK);
        pump(0);
        assert(w == t->sc.extent.width && h == t->sc.extent.height);
        assert(t->capture_last_serial == 0u);

        /* After a failed capture wait, resizing larger and capturing again must wait for the
         * earlier capture serial before destroying and reallocating capture_readback. */
        uint64_t failed_cap_serial = ctx->next_serial;
        assert(failed_cap_serial > 1u);
        inject.failed_wait_serial = failed_cap_serial;
        w = h = 1u;
        assert(wui_tk_gpu_target_capture(t, &scene, 1.0f, wui_tk_rgb(20, 40, 60), 0u,
                                         px, bytes, &w, &h) == WUI_TK_ERR_IO);
        pump(0);
        assert(inject.failed_wait_serial == 0u);
        assert(t->capture_last_serial == failed_cap_serial);

        VkBuffer old_readback = t->capture_readback.buffer;
        size_t old_cap = t->capture_readback.capacity;
        uint64_t old_gen = t->capture_readback.handle_gen;
        assert(old_readback != VK_NULL_HANDLE);
        assert(wui_tk_gpu_target_resize(t, WIN_W, WIN_H) == WUI_TK_OK);

        size_t big_bytes = (size_t)WIN_W * (size_t)WIN_H * 4u;
        uint8_t *big_px = (uint8_t *)malloc(big_bytes);
        assert(big_px != NULL);

        seen.watched_serial_waited = false;
        seen.watched_buffer_destroyed = 0u;
        seen.watched_buffer_destroyed_early = 0u;
        inject.cap_completed_serial = failed_cap_serial - 1u;
        inject.watch_buffer = old_readback;
        inject.watch_serial = failed_cap_serial;
        w = h = 0u;
        assert(wui_tk_gpu_target_capture(t, &scene, 1.0f, wui_tk_rgb(20, 40, 60), 0u,
                                         big_px, big_bytes, &w, &h) == WUI_TK_OK);
        pump(0);
        inject.cap_completed_serial = 0u;
        inject.watch_buffer = VK_NULL_HANDLE;
        inject.watch_serial = 0u;
        assert(w == t->sc.extent.width && h == t->sc.extent.height);
        assert(t->capture_last_serial == 0u);
        assert(seen.watched_serial_waited);
        assert(seen.watched_buffer_destroyed_early == 0u);
        if ((size_t)w * (size_t)h * 4u > old_cap) {
            assert(seen.watched_buffer_destroyed == 1u);
            assert(t->capture_readback.capacity > old_cap);
            assert(t->capture_readback.handle_gen != old_gen);
        }
        free(big_px);
        free(px);
    } else {
        puts("vk_present_live: the surface does not support capture; capture cases skipped");
    }
    if (ctx->maint1) {
        assert(seen.device_wait_idle == 0u);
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
    bool transaction;
};

enum grid_kind { GRID_FRAME, GRID_PIXELS };

/* Present results that reject a frame after its command buffer was submitted: one that consumes
 * the wait semaphore and one that fails to enqueue the present. */
static const VkResult REJECTED_AFTER_SUBMIT[] = {
    VK_ERROR_OUT_OF_DATE_KHR,
    VK_ERROR_OUT_OF_HOST_MEMORY,
};

/* Draws one frame per attempt until a frame reaches vkQueuePresentKHR and returns that frame's
 * status. The grid path waits at most a few milliseconds for a swapchain image and drops the
 * frame when none is free, which depends on when the compositor releases buffers, so a frame
 * dropped before its present is not part of the result under test. Waiting for the GPU before
 * each attempt leaves a frame slot free. */
static wui_tk_gpu_grid_status grid_present(struct grid_case *gc, enum grid_kind kind,
                                           wui_tk_vec2i size, const wui_tk_damage *damage) {
    for (int attempt = 0; attempt < FRAME_ATTEMPTS; attempt++) {
        assert(wui_tk_gpu_wait_serial(gc->ctx, wui_tk_gpu_submitted_serial(gc->ctx), UINT64_MAX));
        unsigned presents = seen.presents;
        seen.copied_texels = 0u;
        wui_tk_framebuffer fb = {
            .drawable = &gc->drawable,
            .size = size,
            .transaction = gc->transaction,
        };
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

/* Draws one grid frame with a pre-submit fault injected and verifies that maintenance1 releases
 * the acquired image on the next retire pass without rebuilding the swapchain. */
static void grid_pre_submit_drop(struct grid_case *gc, enum grid_kind kind, wui_tk_vec2i size,
                                 bool fail_submit) {
    assert(wui_tk_gpu_wait_serial(gc->ctx, wui_tk_gpu_submitted_serial(gc->ctx), UINT64_MAX));
    unsigned swapchains = seen.swapchains;
    unsigned releases = seen.releases;
    unsigned presents = seen.presents;
    if (fail_submit) {
        inject.fail_submit = true;
    } else {
        inject.fail_begin_cmd = true;
    }
    wui_tk_framebuffer fb = {
        .drawable = &gc->drawable,
        .size = size,
        .transaction = gc->transaction,
    };
    wui_tk_gpu_grid_status st;
    if (kind == GRID_FRAME) {
        wui_tk_gpu_grid_frame frame = { .ui = gc->ui, .base = 0xFF204060u, .repaint = true };
        st = wui_tk_gpu_draw_grid_frame(gc->ctx, &fb, &gc->surface, &frame);
    } else {
        fb.pixels = gc->pixels;
        st = wui_tk_gpu_present_pixels(gc->ctx, &gc->surface, &fb, NULL);
    }
    pump(0);
    assert(st == WUI_TK_GPU_GRID_DROPPED);
    assert(strcmp(wui_tk_vk_grid_drop_reason(&gc->surface),
                  fail_submit ? "GPU submission failed" : "Command buffer unavailable") == 0);
    assert(seen.presents == presents);
    assert(seen.swapchains == swapchains);
    if (gc->ctx->maint1) {
        assert(seen.releases == releases);
        assert(wui_tk_gpu_wait_serial(gc->ctx, wui_tk_gpu_submitted_serial(gc->ctx), UINT64_MAX));
        assert(grid_present(gc, kind, size, NULL) == WUI_TK_GPU_GRID_PRESENTED);
        assert(seen.releases == releases + 1u);
        assert(seen.swapchains == swapchains);
    } else {
        assert(grid_present(gc, kind, size, NULL) == WUI_TK_GPU_GRID_PRESENTED);
        assert(seen.swapchains == swapchains + 1u);
    }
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

static void grid_cases(wui_tk_gpu_context *ctx, VkSurfaceKHR vk_surface,
                       const wui_tk_vk_mode_plan *surface_plan) {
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

    /* Tearing and transaction toggles switch present modes per present without rebuilding the
     * swapchain when maintenance1 makes the modes compatible. */
    if (ctx->maint1 && surface_plan->untargeted < WUI_TK_VK_MODE_COUNT &&
        surface_plan->unpaced < WUI_TK_VK_MODE_COUNT) {
        VkPresentModeKHR expected_untargeted = wui_tk_vk_mode_to_vk(surface_plan->untargeted);
        VkPresentModeKHR expected_unpaced = wui_tk_vk_mode_to_vk(surface_plan->unpaced);
        swapchains = seen.swapchains;
        VkPresentModeKHR initial_mode = seen.last_present_mode;
        assert(seen.saw_mode_info);
        assert(initial_mode == expected_untargeted);

        gc.drawable.allow_tearing = true;
        expect_grid_shown(&gc, GRID_FRAME, size, false, "tearing enabled");
        VkPresentModeKHR tearing_mode = seen.last_present_mode;
        assert(tearing_mode == expected_unpaced);
        if (surface_plan->unpaced != surface_plan->untargeted) {
            assert(tearing_mode != initial_mode);
        }

        gc.drawable.allow_tearing = false;
        expect_grid_shown(&gc, GRID_FRAME, size, false, "tearing disabled");
        assert(seen.last_present_mode == expected_untargeted);

        gc.transaction = true;
        expect_grid_shown(&gc, GRID_FRAME, size, false, "transaction enabled");
        assert(seen.last_present_mode == expected_unpaced);

        gc.transaction = false;
        expect_grid_shown(&gc, GRID_FRAME, size, false, "transaction disabled");
        assert(seen.last_present_mode == expected_untargeted);
        assert(seen.swapchains == swapchains);
    }

    /* Pre-submit drops on grid draw release without rebuilding under maintenance1. */
    grid_pre_submit_drop(&gc, GRID_FRAME, size, false);
    grid_pre_submit_drop(&gc, GRID_FRAME, size, true);

    /* Post-enqueue rejections rebuild; enqueue failures recover without rebuild under maint1. */
    for (size_t i = 0u; i < sizeof(NOT_SHOWN) / sizeof(NOT_SHOWN[0]); i++) {
        swapchains = seen.swapchains;
        unsigned releases = seen.releases;
        bool expect_rebuild = !ctx->maint1 || !is_enqueue_failure(NOT_SHOWN[i]);
        inject.present = NOT_SHOWN[i];
        wui_tk_gpu_grid_status st = grid_present(&gc, GRID_FRAME, size, NULL);
        if (st != WUI_TK_GPU_GRID_DROPPED) {
            fprintf(stderr, "vk_present_live: grid present %s returned status %d\n",
                    result_name(NOT_SHOWN[i]), (int)st);
        }
        assert(inject.present == VK_SUCCESS);
        assert(st == WUI_TK_GPU_GRID_DROPPED);
        assert(seen.swapchains == swapchains);
        if (NOT_SHOWN[i] == VK_ERROR_DEVICE_LOST) {
            assert(atomic_load_explicit(&ctx->device_lost, memory_order_acquire));
            atomic_store_explicit(&ctx->device_lost, false, memory_order_release);
        }
        expect_grid_shown(&gc, GRID_FRAME, size, expect_rebuild, result_name(NOT_SHOWN[i]));
        if (!expect_rebuild) {
            assert(seen.releases == releases + 1u);
        }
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
     * semaphore while its signal is pending and drop the frame. On X11, VkSurfaceCapabilitiesKHR
     * fixes currentExtent to the window geometry, so a requested grid size change alone does not
     * trigger a rebuild until the suboptimal acquire marks needs_rebuild. */
    bool resize_rebuilds = (yasl_get_backend() != YASL_BACKEND_X11);
    inject.acquire = VK_SUBOPTIMAL_KHR;
    expect_grid_shown(&gc, GRID_FRAME, resized, resize_rebuilds, "a resize");
    assert(inject.acquire == VK_SUCCESS);
    expect_grid_shown(&gc, GRID_FRAME, resized, true, "a SUBOPTIMAL acquire");

    /* A rejected present preserves the frame's uploads, because its command buffer ran: the next
     * frame draws the same image without uploading it again. */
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
        bool expect_rebuild = !ctx->maint1 || !is_enqueue_failure(REJECTED_AFTER_SUBMIT[i]);
        inject.present = REJECTED_AFTER_SUBMIT[i];
        assert(grid_present(&gc, GRID_FRAME, resized, NULL) == WUI_TK_GPU_GRID_DROPPED);
        assert(strcmp(wui_tk_vk_grid_drop_reason(&gc.surface), "Presentation rejected") == 0);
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
        assert(seen.swapchains == swapchains + (expect_rebuild ? 1u : 0u));
        gc.ui = NULL;
        wui_tk_scene_destroy(&ui);
    }

    /* A rejected present preserves the uploaded pixels: the next frame uploads only its damage. */
    size_t count = (size_t)resized.x * (size_t)resized.y;
    gc.pixels = (uint32_t *)malloc(count * sizeof(*gc.pixels));
    assert(gc.pixels != NULL);
    for (size_t i = 0u; i < count; i++) {
        gc.pixels[i] = 0xFF000000u | (uint32_t)(i * 2654435761u >> 8);
    }
    assert(grid_present(&gc, GRID_PIXELS, resized, NULL) == WUI_TK_GPU_GRID_PRESENTED);
    assert(seen.copied_texels == count);
    grid_pre_submit_drop(&gc, GRID_PIXELS, resized, false);
    grid_pre_submit_drop(&gc, GRID_PIXELS, resized, true);
    wui_tk_damage damage = {0};
    wui_tk_damage_add(&damage, wui_tk_rect2i_make(8, 8, 8, 8));
    for (size_t i = 0u; i < sizeof(REJECTED_AFTER_SUBMIT) / sizeof(REJECTED_AFTER_SUBMIT[0]); i++) {
        bool expect_rebuild = !ctx->maint1 || !is_enqueue_failure(REJECTED_AFTER_SUBMIT[i]);
        inject.present = REJECTED_AFTER_SUBMIT[i];
        assert(grid_present(&gc, GRID_PIXELS, resized, &damage) == WUI_TK_GPU_GRID_DROPPED);
        assert(strcmp(wui_tk_vk_grid_drop_reason(&gc.surface), "Presentation rejected") == 0);
        assert(seen.copied_texels == 64u);
        swapchains = seen.swapchains;
        if (grid_present(&gc, GRID_PIXELS, resized, &damage) != WUI_TK_GPU_GRID_PRESENTED ||
            seen.copied_texels != 64u) {
            fprintf(stderr, "vk_present_live: pixels after %s uploaded %llu texels\n",
                    result_name(REJECTED_AFTER_SUBMIT[i]), (unsigned long long)seen.copied_texels);
        }
        assert(seen.copied_texels == 64u);
        assert(seen.swapchains == swapchains + (expect_rebuild ? 1u : 0u));
    }

    wui_tk_gpu_grid_surface_free(gc.surface.gpu);
    free(gc.pixels);
    if (ctx->maint1) {
        assert(seen.device_wait_idle == 0u);
    }
}

#endif /* WUI_TK_ENABLE_CELL_GRID */

/* Verifies that closing one of two animating windows waits only on its own present fences and
 * serial, never calling vkDeviceWaitIdle and never waiting on the other window's serial. */
static void two_window_close_cases(wui_tk_gpu_context *ctx, VkSurfaceKHR surf_a) {
    yasl_surface *win_b = yasl_surface_create(&(struct yasl_surface_options){
        .title = "wui_tk second window", .width = WIN_W, .height = WIN_H,
        .type = YASL_SURFACE_NATIVE,
    });
    assert(win_b != NULL);
    pump(0);

    wui_tk_gpu_native_handles handles = {0};
    assert(wui_tk_gpu_get_native_handles(ctx, &handles));
    VkSurfaceKHR surf_b = VK_NULL_HANDLE;
    assert(yasl_vulkan_create_surface(win_b, (VkInstance)handles.vk_instance, NULL,
                                      &surf_b) == VK_SUCCESS);

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, WIN_W, WIN_H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(&scene, wui_tk_rect2f_make(8.0f, 8.0f, 32.0f, 32.0f),
                                 wui_tk_rgb(80, 180, 120), 0.0f, wui_tk_rgb(0, 0, 0), 0.0f,
                                 0xFu) == WUI_TK_OK);

    /* Case 1: two swapchain targets on the same GPU context. */
    wui_tk_gpu_target *ta = wui_tk_gpu_target_create(ctx, &(wui_tk_gpu_target_desc){
        .vk_surface = (void *)surf_a, .width = WIN_W, .height = WIN_H,
    });
    wui_tk_gpu_target *tb = wui_tk_gpu_target_create(ctx, &(wui_tk_gpu_target_desc){
        .vk_surface = (void *)surf_b, .width = WIN_W, .height = WIN_H,
    });
    assert(ta != NULL && tb != NULL);

    assert(target_present(ta, &scene) == WUI_TK_OK);
    uint64_t serial_a = ta->last_serial;
    assert(serial_a > 0u);
    assert(wui_tk_gpu_wait_serial(ctx, serial_a, UINT64_MAX));

    assert(target_present(tb, &scene) == WUI_TK_OK);
    uint64_t serial_b = tb->last_serial;
    assert(serial_b > serial_a);

    /* Cap the reported completed serial at serial_a so serial_b appears in flight. Closing ta
     * must complete without calling vkDeviceWaitIdle or waiting on serial_b. */
    seen.forbidden_wait_hit = 0u;
    unsigned idle_before = seen.device_wait_idle;
    inject.cap_completed_serial = serial_a;
    inject.forbid_wait_serial = serial_b;

    wui_tk_gpu_target_destroy(ta);

    inject.cap_completed_serial = 0u;
    inject.forbid_wait_serial = 0u;
    assert(seen.forbidden_wait_hit == 0u);
    if (ctx->maint1) {
        assert(seen.device_wait_idle == idle_before);
    }

    assert(target_present(tb, &scene) == WUI_TK_OK);
    wui_tk_gpu_target_destroy(tb);
    if (ctx->maint1) {
        assert(seen.device_wait_idle == idle_before);
    }

#ifdef WUI_TK_ENABLE_CELL_GRID
    /* Case 2: two cell-grid surfaces on the same GPU context. */
    struct grid_case ga = {
        .ctx = ctx,
        .drawable = { .vk_surface = (void *)surf_a },
    };
    struct grid_case gb = {
        .ctx = ctx,
        .drawable = { .vk_surface = (void *)surf_b },
    };
    const wui_tk_vec2i size = wui_tk_vec2i_make(WIN_W, WIN_H);

    assert(grid_present(&ga, GRID_FRAME, size, NULL) == WUI_TK_GPU_GRID_PRESENTED);
    uint64_t grid_serial_a = wui_tk_gpu_submitted_serial(ctx);
    assert(wui_tk_gpu_wait_serial(ctx, grid_serial_a, UINT64_MAX));

    assert(grid_present(&gb, GRID_FRAME, size, NULL) == WUI_TK_GPU_GRID_PRESENTED);
    uint64_t grid_serial_b = wui_tk_gpu_submitted_serial(ctx);
    assert(grid_serial_b > grid_serial_a);

    seen.forbidden_wait_hit = 0u;
    idle_before = seen.device_wait_idle;
    inject.cap_completed_serial = grid_serial_a;
    inject.forbid_wait_serial = grid_serial_b;

    wui_tk_gpu_grid_surface_free(ga.surface.gpu);
    ga.surface.gpu = NULL;

    inject.cap_completed_serial = 0u;
    inject.forbid_wait_serial = 0u;
    assert(seen.forbidden_wait_hit == 0u);
    if (ctx->maint1) {
        assert(seen.device_wait_idle == idle_before);
    }

    assert(grid_present(&gb, GRID_FRAME, size, NULL) == WUI_TK_GPU_GRID_PRESENTED);
    wui_tk_gpu_grid_surface_free(gb.surface.gpu);
    gb.surface.gpu = NULL;
    if (ctx->maint1) {
        assert(seen.device_wait_idle == idle_before);
    }
#endif

    wui_tk_scene_destroy(&scene);
    yasl_vulkan_destroy_surface(win_b);
    yasl_surface_destroy(win_b);
}

static void borrowed_device_isolation_case(wui_tk_gpu_context *ctx) {
    wui_tk_gpu_native_handles handles = {0};
    assert(wui_tk_gpu_get_native_handles(ctx, &handles));
    wui_tk_gpu_context *borrowed = wui_tk_gpu_create(&(wui_tk_gpu_desc){
        .vk_instance = handles.vk_instance,
        .vk_physical_device = handles.vk_physical_device,
        .vk_device = handles.vk_device,
        .vk_graphics_queue = handles.vk_graphics_queue,
        .graphics_queue_family = handles.graphics_queue_family,
        .vk_get_instance_proc_addr = handles.vk_get_instance_proc_addr,
    });
    assert(borrowed != NULL);
    assert(!borrowed->owns_instance);
    assert(!borrowed->owns_device);
    assert(!borrowed->caps2);
    assert(!borrowed->surface_maint1);
    assert(!borrowed->surface_maint1_khr);
    assert(!borrowed->surface_maint1_ext);
    assert(!borrowed->maint1);
    assert(!borrowed->present_id2);
    assert(!borrowed->present_wait2);
    assert(!borrowed->timing);
    assert(!borrowed->calibrated);
    assert(!borrowed->fifo_latest_ready);
    assert(borrowed->vk.ReleaseSwapchainImagesKHR == NULL);
    wui_tk_gpu_destroy(borrowed);
}

typedef struct live_timing_state {
    pthread_mutex_t lock;
    uint64_t expected_refresh_ns;
    uint64_t next_token;
    uint32_t prepares;
    uint32_t begins;
    uint32_t last_caps;
    uint32_t reports;
    uint32_t shown;
    uint32_t shown_estimated;
    uint32_t shown_for_chain1;
    uint64_t chain1_min_token;
    uint64_t chain1_max_token;
    bool track;
} live_timing_state;

static void live_sleep_ms(uint32_t ms) {
    struct timespec ts = {
        .tv_sec = (time_t)(ms / 1000u),
        .tv_nsec = (long)((ms % 1000u) * 1000000u),
    };
    (void)nanosleep(&ts, NULL);
}

static void live_timing_prepare(void *ud, const wui_tk_gpu_present_info *info,
                                wui_tk_gpu_present_request *req) {
    live_timing_state *st = (live_timing_state *)ud;
    pthread_mutex_lock(&st->lock);
    st->prepares++;
    st->last_caps = info->caps;
    if (st->track && (info->caps & WUI_TK_GPU_PRESENT_CAP_FEEDBACK) != 0u) {
        req->flags = WUI_TK_GPU_PRESENT_TRACK;
        req->token = ++st->next_token;
        req->cookie = (void *)(uintptr_t)(0x8000u + req->token);
        req->frame_start_ns = wui_tk_time_now_ns();
        req->refresh_hint_ns = st->expected_refresh_ns ? st->expected_refresh_ns : UINT64_C(20000000);
        st->begins++;
    }
    pthread_mutex_unlock(&st->lock);
}

static void live_timing_report(void *ud, const wui_tk_gpu_present_report *r) {
    live_timing_state *st = (live_timing_state *)ud;
    assert(r->info.token != 0u);
    assert(r->cookie == (void *)(uintptr_t)(0x8000u + r->info.token));
    assert(r->info.received_ns != 0u);
    assert(r->submit_ns != 0u);
    assert(r->info.discarded == (r->info.presented_ns == 0u));
    if (!r->info.discarded) {
        uint64_t period = st->expected_refresh_ns ? st->expected_refresh_ns : UINT64_C(20000000);
        /* Allow 1 ms for monotonic vs calibrated clock skew on presented_ns bounds. */
        assert(r->info.presented_ns + UINT64_C(1000000) >= r->frame_start_ns);
        assert(r->info.presented_ns <= r->submit_ns + 4u * period + UINT64_C(10000000));
        assert(r->info.received_ns + UINT64_C(1000000) >= r->info.presented_ns);
        if (st->expected_refresh_ns > 0u) {
            assert(r->info.refresh_ns == st->expected_refresh_ns);
        }
    }
    pthread_mutex_lock(&st->lock);
    st->reports++;
    if (!r->info.discarded) {
        st->shown++;
        if ((r->info.flags & WUI_TK_HOST_PRESENT_ESTIMATED) != 0u) {
            st->shown_estimated++;
        }
        if (st->chain1_min_token > 0u && r->info.token >= st->chain1_min_token &&
            r->info.token <= st->chain1_max_token) {
            st->shown_for_chain1++;
        }
    }
    pthread_mutex_unlock(&st->lock);
}

static uint32_t live_timing_wait_shown(live_timing_state *st, uint32_t want, uint32_t timeout_ms) {
    uint64_t deadline = wui_tk_time_now_ns() + (uint64_t)timeout_ms * UINT64_C(1000000);
    for (;;) {
        pthread_mutex_lock(&st->lock);
        uint32_t cur = st->shown;
        pthread_mutex_unlock(&st->lock);
        if (cur >= want || wui_tk_time_now_ns() >= deadline) {
            return cur;
        }
        pump(2);
        live_sleep_ms(2u);
    }
}

static void present_timing_cases(wui_tk_gpu_context *ctx, VkSurfaceKHR vk_surface,
                                 enum yasl_backend active_backend) {
    const char *env_refresh = getenv("WUI_TK_TEST_REFRESH_NS");
    uint64_t expected_refresh_ns = (active_backend == YASL_BACKEND_WAYLAND && env_refresh)
        ? strtoull(env_refresh, NULL, 10) : 0u;

    live_timing_state st = {
        .expected_refresh_ns = expected_refresh_ns,
        .track = true,
    };
    assert(pthread_mutex_init(&st.lock, NULL) == 0);
    wui_tk_gpu_present_hook hook = {
        .prepare = live_timing_prepare,
        .report = live_timing_report,
        .userdata = &st,
    };

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, WIN_W, WIN_H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(&scene, wui_tk_rect2f_make(20.0f, 20.0f, 80.0f, 40.0f),
                                 wui_tk_rgb(60, 180, 220), 4.0f, wui_tk_rgb(0, 0, 0), 0.0f,
                                 0xFu) == WUI_TK_OK);

    unsigned idle_before = seen.device_wait_idle;
    wui_tk_gpu_target *t = wui_tk_gpu_target_create(ctx, &(wui_tk_gpu_target_desc){
        .vk_surface = (void *)vk_surface,
        .width = WIN_W,
        .height = WIN_H,
        .present = &hook,
    });
    assert(t != NULL);

    bool has_timing = t->sc.uses_timing;
    uint64_t prev_id = 0u;
    if (has_timing) {
        assert(t->sc.uses_present_id2);
        assert(t->sc.timing_queue_size > 0u);
        for (unsigned i = 0u; i < 6u; i++) {
            assert(target_present(t, &scene) == WUI_TK_OK);
            assert(seen.saw_id2_info);
            assert(seen.last_present_id > prev_id);
            prev_id = seen.last_present_id;
            pump(22);
            live_sleep_ms(22u);
        }
        /* Exercise capture tracking through the stored present hook too. */
        if (t->sc.capture_supported) {
            size_t bytes = (size_t)t->sc.extent.width * (size_t)t->sc.extent.height * 4u;
            uint8_t *px = (uint8_t *)malloc(bytes);
            assert(px != NULL);
            uint32_t w = 0u, h = 0u;
            assert(wui_tk_gpu_target_capture(t, &scene, 1.0f, wui_tk_rgb(20, 40, 60), 0u,
                                             px, bytes, &w, &h) == WUI_TK_OK);
            assert(w == t->sc.extent.width && h == t->sc.extent.height);
            assert(seen.saw_id2_info && seen.last_present_id > prev_id);
            prev_id = seen.last_present_id;
            free(px);
        }
        if (ctx->test_waiter_mode == WUI_TK_VK_WAITER_INLINE_ONLY) {
            for (unsigned i = 0u; i < 5u; i++) {
                live_sleep_ms(22u);
                pump(0);
                wui_tk_vk_timing_collect_inline(t);
            }
        }
        uint32_t got_shown = live_timing_wait_shown(&st, 3u, 600u);
        if (got_shown < 1u) {
            fprintf(stderr, "vk_present_live: timing target expected SHOWN reports (got %u)\n",
                    got_shown);
        }
        assert(got_shown >= 1u);
        pthread_mutex_lock(&st.lock);
        uint32_t last_caps = st.last_caps;
        uint32_t shown_estimated = st.shown_estimated;
        uint64_t tok_before = st.next_token;
        pthread_mutex_unlock(&st.lock);
        assert((last_caps & WUI_TK_GPU_PRESENT_CAP_FEEDBACK) != 0u);
        bool expect_target = (t->sc.timing_abs || t->sc.timing_rel) &&
                             t->sc.mode_plan.targeted < WUI_TK_VK_MODE_COUNT;
        assert(((last_caps & WUI_TK_GPU_PRESENT_CAP_TARGET) != 0u) == expect_target);
        if (t->sc.timing_estimated) {
            assert((last_caps & WUI_TK_GPU_PRESENT_CAP_ESTIMATED) != 0u);
            assert(shown_estimated >= 1u);
        }

        /* Live resize across U5=b grace collection: present IDs stay monotonic across rebuild. */
        assert(target_present(t, &scene) == WUI_TK_OK);
        uint64_t id_before_resize = seen.last_present_id;
        assert(id_before_resize > prev_id);
        pthread_mutex_lock(&st.lock);
        st.chain1_min_token = tok_before + 1u;
        st.chain1_max_token = st.next_token;
        pthread_mutex_unlock(&st.lock);

        assert(wui_tk_gpu_target_resize(t, WIN_W - 24u, WIN_H - 12u) == WUI_TK_OK);
        assert(target_present(t, &scene) == WUI_TK_OK);
        assert(seen.saw_id2_info && seen.last_present_id > id_before_resize);
        for (unsigned i = 0u; i < 4u; i++) {
            live_sleep_ms(22u);
            pump(0);
            assert(target_present(t, &scene) == WUI_TK_OK);
        }
    } else {
        /* Lavapipe or timing-less surface: no FEEDBACK cap, no tracked reports. */
        for (unsigned i = 0u; i < 4u; i++) {
            assert(target_present(t, &scene) == WUI_TK_OK);
        }
        assert(st.prepares == 4u);
        assert((st.last_caps & WUI_TK_GPU_PRESENT_CAP_FEEDBACK) == 0u);
        assert(st.begins == 0u && st.reports == 0u);
    }

    wui_tk_gpu_target_destroy(t);
    pthread_mutex_lock(&st.lock);
    assert(st.reports == st.begins);
    uint32_t target_begins = st.begins;
    uint32_t target_shown = st.shown;
    uint32_t chain1_grace = st.shown_for_chain1;
    pthread_mutex_unlock(&st.lock);
    if (ctx->maint1) {
        assert(seen.device_wait_idle == idle_before);
    }

#ifdef WUI_TK_ENABLE_CELL_GRID
    /* Verify grid path reads td->present per frame (hook attached, then detached). */
    live_timing_state gst = {
        .expected_refresh_ns = expected_refresh_ns,
        .track = true,
    };
    assert(pthread_mutex_init(&gst.lock, NULL) == 0);
    wui_tk_gpu_present_hook ghook = {
        .prepare = live_timing_prepare,
        .report = live_timing_report,
        .userdata = &gst,
    };
    struct grid_case gc = {
        .ctx = ctx,
        .drawable = { .vk_surface = (void *)vk_surface, .present = &ghook },
    };
    const wui_tk_vec2i size = wui_tk_vec2i_make(WIN_W, WIN_H);
    for (unsigned i = 0u; i < 4u; i++) {
        assert(grid_present(&gc, GRID_FRAME, size, NULL) == WUI_TK_GPU_GRID_PRESENTED);
        live_sleep_ms(22u);
        pump(0);
    }
    uint32_t prepares_with_hook = gst.prepares;
    assert(prepares_with_hook == 4u);

    /* Detach hook per frame without recreating the grid surface. */
    gc.drawable.present = NULL;
    assert(grid_present(&gc, GRID_FRAME, size, NULL) == WUI_TK_GPU_GRID_PRESENTED);
    assert(gst.prepares == prepares_with_hook);

    if (has_timing) {
        uint32_t gshown = live_timing_wait_shown(&gst, 1u, 600u);
        assert(gshown >= 1u);
    } else {
        assert(gst.begins == 0u && gst.reports == 0u);
    }
    wui_tk_gpu_grid_surface_free(gc.surface.gpu);
    pthread_mutex_lock(&gst.lock);
    assert(gst.reports == gst.begins);
    uint32_t grid_shown = gst.shown;
    pthread_mutex_unlock(&gst.lock);
    pthread_mutex_destroy(&gst.lock);
    printf("vk_present_live: timing=%d target(begins=%u shown=%u chain1_grace=%u) grid(shown=%u)\n",
           (int)has_timing, target_begins, target_shown, chain1_grace, grid_shown);
#else
    printf("vk_present_live: timing=%d target(begins=%u shown=%u chain1_grace=%u)\n",
           (int)has_timing, target_begins, target_shown, chain1_grace);
#endif

    pthread_mutex_destroy(&st.lock);
    wui_tk_scene_destroy(&scene);
}

enum { PACING_REC_CAP = 256 };

typedef struct pacing_rec {
    uint64_t token;
    uint64_t frame_start_ns;
    uint64_t target_ns;
    uint64_t submit_ns;
    uint64_t queue_done_ns;
    uint64_t presented_ns;
    uint32_t refresh_ns;
    uint32_t flags;
    bool discarded;
} pacing_rec;

typedef struct live_pacing_state {
    pthread_mutex_t lock;
    uint64_t next_token;
    uint64_t refresh_hint_ns;
    uint64_t next_frame_start_ns;
    uint64_t next_target_ns;
    uint32_t next_req_flags;
    uint32_t last_caps;
    uint32_t begins;
    uint32_t reports;
    uint32_t shown;
    uint32_t discarded;
    uint32_t rec_count;
    pacing_rec records[PACING_REC_CAP];
    wui_tk_host_pacer *pacer;
    bool x11_rewrite;
} live_pacing_state;

static void live_pacing_prepare(void *ud, const wui_tk_gpu_present_info *info,
                                wui_tk_gpu_present_request *req) {
    live_pacing_state *st = (live_pacing_state *)ud;
    pthread_mutex_lock(&st->lock);
    st->last_caps = info->caps;
    if ((info->caps & WUI_TK_GPU_PRESENT_CAP_FEEDBACK) != 0u) {
        req->flags = WUI_TK_GPU_PRESENT_TRACK | st->next_req_flags;
        req->token = ++st->next_token;
        req->cookie = (void *)(uintptr_t)(0x9000u + req->token);
        req->frame_start_ns = st->next_frame_start_ns ? st->next_frame_start_ns
                                                      : wui_tk_time_now_ns();
        req->target_ns = st->next_target_ns;
        req->refresh_hint_ns = st->refresh_hint_ns ? st->refresh_hint_ns : UINT64_C(20000000);
        st->begins++;
    }
    st->next_frame_start_ns = 0u;
    pthread_mutex_unlock(&st->lock);
}

static void live_pacing_report(void *ud, const wui_tk_gpu_present_report *r) {
    live_pacing_state *st = (live_pacing_state *)ud;
    assert(r->info.token != 0u);
    assert(r->cookie == (void *)(uintptr_t)(0x9000u + r->info.token));
    assert(r->info.received_ns != 0u);
    assert(r->submit_ns != 0u);
    assert(r->info.discarded == (r->info.presented_ns == 0u));

    wui_tk_host_presentation info = r->info;
    if (st->x11_rewrite && !info.discarded) {
        info.flags = (info.flags & ~(WUI_TK_HOST_PRESENT_VSYNC |
                                     WUI_TK_HOST_PRESENT_VARIABLE_RATE |
                                     WUI_TK_HOST_PRESENT_HW_CLOCK |
                                     WUI_TK_HOST_PRESENT_HW_COMPLETION)) |
                     WUI_TK_HOST_PRESENT_ESTIMATED | WUI_TK_HOST_PRESENT_FIXED_RATE;
    }

    pthread_mutex_lock(&st->lock);
    st->reports++;
    if (info.discarded) {
        st->discarded++;
    } else {
        st->shown++;
    }
    if (st->rec_count < PACING_REC_CAP) {
        st->records[st->rec_count++] = (pacing_rec){
            .token = info.token,
            .frame_start_ns = r->frame_start_ns,
            .target_ns = r->target_ns,
            .submit_ns = r->submit_ns,
            .queue_done_ns = r->queue_done_ns,
            .presented_ns = info.presented_ns,
            .refresh_ns = info.refresh_ns,
            .flags = info.flags,
            .discarded = info.discarded,
        };
    }
    if (st->pacer) {
        wui_tk_host_pacer_sample sample = {
            .frame_start_ns = r->frame_start_ns,
            .acquire_wait_ns = r->acquire_wait_ns,
            .submit_ns = r->submit_ns,
            .queue_done_ns = r->queue_done_ns,
            .presented_ns = info.presented_ns,
            .target_ns = r->target_ns,
            .refresh_ns = info.refresh_ns,
            .flags = info.flags,
        };
        wui_tk_host_note_presentation(st->pacer, &sample);
    }
    pthread_mutex_unlock(&st->lock);
}

static uint32_t live_pacing_wait_reports(wui_tk_gpu_context *ctx, wui_tk_gpu_target *t,
                                         live_pacing_state *st, uint32_t want,
                                         uint32_t timeout_ms) {
    uint64_t deadline = wui_tk_time_now_ns() + (uint64_t)timeout_ms * UINT64_C(1000000);
    for (;;) {
        if (ctx->test_waiter_mode == WUI_TK_VK_WAITER_INLINE_ONLY) {
            wui_tk_vk_timing_collect_inline(t);
        }
        pthread_mutex_lock(&st->lock);
        uint32_t cur = st->reports;
        pthread_mutex_unlock(&st->lock);
        if (cur >= want || wui_tk_time_now_ns() >= deadline) {
            return cur;
        }
        pump(2);
        live_sleep_ms(2u);
    }
}

static void live_pacing_sleep_until(wui_tk_gpu_context *ctx, wui_tk_gpu_target *t,
                                    uint64_t target_ns) {
    for (;;) {
        uint64_t now = wui_tk_time_now_ns();
        if (now + UINT64_C(1000000) >= target_ns) {
            return;
        }
        if (ctx->test_waiter_mode == WUI_TK_VK_WAITER_INLINE_ONLY) {
            wui_tk_vk_timing_collect_inline(t);
        }
        uint64_t rem_ms = (target_ns - now) / UINT64_C(1000000);
        uint32_t step = rem_ms > 2u ? 2u : 1u;
        pump((int)step);
        if (wui_tk_time_now_ns() + UINT64_C(1000000) < target_ns) {
            live_sleep_ms(1u);
        }
    }
}

static void pacing_set_req(live_pacing_state *st, uint64_t target_ns, uint32_t flags) {
    pthread_mutex_lock(&st->lock);
    st->next_target_ns = target_ns;
    st->next_req_flags = flags;
    pthread_mutex_unlock(&st->lock);
}

static uint32_t pacing_begins(live_pacing_state *st) {
    pthread_mutex_lock(&st->lock);
    uint32_t begins = st->begins;
    pthread_mutex_unlock(&st->lock);
    return begins;
}

static uint64_t pacing_token(live_pacing_state *st) {
    pthread_mutex_lock(&st->lock);
    uint64_t tok = st->next_token;
    pthread_mutex_unlock(&st->lock);
    return tok;
}

static const pacing_rec *find_pacing_rec(const live_pacing_state *st, uint64_t token) {
    for (uint32_t i = 0u; i < st->rec_count; i++) {
        if (st->records[i].token == token) {
            return &st->records[i];
        }
    }
    return NULL;
}

static void present_pacing_cases(wui_tk_gpu_context *ctx, VkSurfaceKHR vk_surface,
                                 enum yasl_backend active_backend) {
    const char *env_refresh = getenv("WUI_TK_TEST_REFRESH_NS");
    uint64_t env_refresh_ns = (active_backend == YASL_BACKEND_WAYLAND && env_refresh)
        ? strtoull(env_refresh, NULL, 10) : 0u;

    live_pacing_state st = {
        .refresh_hint_ns = env_refresh_ns ? env_refresh_ns : UINT64_C(20000000),
        .x11_rewrite = (active_backend == YASL_BACKEND_X11),
    };
    assert(pthread_mutex_init(&st.lock, NULL) == 0);
    wui_tk_gpu_present_hook hook = {
        .prepare = live_pacing_prepare,
        .report = live_pacing_report,
        .userdata = &st,
    };

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, WIN_W, WIN_H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(&scene, wui_tk_rect2f_make(24.0f, 24.0f, 96.0f, 48.0f),
                                 wui_tk_rgb(80, 210, 140), 4.0f, wui_tk_rgb(0, 0, 0), 0.0f,
                                 0xFu) == WUI_TK_OK);

    wui_tk_gpu_target *t = wui_tk_gpu_target_create(ctx, &(wui_tk_gpu_target_desc){
        .vk_surface = (void *)vk_surface,
        .width = WIN_W,
        .height = WIN_H,
        .present = &hook,
    });
    assert(t != NULL);

    if (!t->sc.uses_timing || !(t->sc.timing_abs || t->sc.timing_rel) ||
        t->sc.mode_plan.targeted == WUI_TK_VK_MODE_COUNT) {
        printf("vk_present_live: pacing skipped (uses_timing=%d abs=%d rel=%d targeted=%u)\n",
               (int)t->sc.uses_timing, (int)t->sc.timing_abs, (int)t->sc.timing_rel,
               t->sc.mode_plan.targeted);
        wui_tk_gpu_target_destroy(t);
        pthread_mutex_destroy(&st.lock);
        wui_tk_scene_destroy(&scene);
        return;
    }

    printf("vk_present_live: pacing setup backend=%d abs=%d rel=%d domain=%u "
           "create=%u untargeted=%u targeted=%u\n",
           (int)active_backend, (int)t->sc.timing_abs, (int)t->sc.timing_rel,
           (unsigned)t->sc.target_domain, t->sc.mode_plan.create_mode,
           t->sc.mode_plan.untargeted, t->sc.mode_plan.targeted);

    /* Warm up two untargeted frames to establish phase V0, refresh period P, and calibration. */
    for (unsigned i = 0u; i < 2u; i++) {
        assert(target_present(t, &scene) == WUI_TK_OK);
        live_sleep_ms(25u);
        pump(0);
    }
    assert(live_pacing_wait_reports(ctx, t, &st, 2u, 800u) >= 2u);
    pthread_mutex_lock(&st.lock);
    assert((st.last_caps & WUI_TK_GPU_PRESENT_CAP_TARGET) != 0u);
    uint64_t v0 = 0u;
    uint64_t period = env_refresh_ns ? env_refresh_ns : UINT64_C(20000000);
    for (uint32_t i = 0u; i < st.rec_count; i++) {
        if (!st.records[i].discarded) {
            v0 = st.records[i].presented_ns;
            if (st.records[i].refresh_ns > 0u) {
                period = st.records[i].refresh_ns;
            }
        }
    }
    pthread_mutex_unlock(&st.lock);
    assert(v0 != 0u && period > 0u);

    if (t->sc.timing_abs && active_backend == YASL_BACKEND_WAYLAND) {
        /* A. Absolute targets at V0 + k*P, verifying VUID-12235 on MAILBOX -> FIFO switch. */
        uint64_t now = wui_tk_time_now_ns();
        uint64_t k0 = (now > v0) ? ((now - v0) / period + 3u) : 3u;
        uint64_t target_tokens[6] = {0};
        VkPresentModeKHR vk_targeted = wui_tk_vk_mode_to_vk(t->sc.mode_plan.targeted);
        for (unsigned i = 0u; i < 6u; i++) {
            bool switching = (t->sc.current_mode != t->sc.mode_plan.targeted);
            pacing_set_req(&st, v0 + (k0 + i) * period, WUI_TK_GPU_PRESENT_NEAREST);

            assert(target_present(t, &scene) == WUI_TK_OK);
            target_tokens[i] = pacing_token(&st);

            if (t->sc.uses_maint1) {
                assert(seen.last_present_mode == vk_targeted);
            }
            if (switching) {
                /* VUID-VkPresentTimingsInfoEXT-pSwapchains-12235: switching present carries no target. */
                assert(seen.last_timing_target_time == 0u);
            } else {
                assert(seen.last_timing_target_time != 0u);
                assert((seen.last_timing_flags &
                        VK_PRESENT_TIMING_INFO_PRESENT_AT_NEAREST_REFRESH_CYCLE_BIT_EXT) != 0u);
                assert((seen.last_timing_flags &
                        VK_PRESENT_TIMING_INFO_PRESENT_AT_RELATIVE_TIME_BIT_EXT) == 0u);
            }
        }
        uint32_t want_a = pacing_begins(&st);
        assert(live_pacing_wait_reports(ctx, t, &st, want_a, 1500u) == want_a);

        pthread_mutex_lock(&st.lock);
        for (unsigned i = 1u; i < 6u; i++) {
            const pacing_rec *rec = find_pacing_rec(&st, target_tokens[i]);
            assert(rec != NULL && !rec->discarded);
            /* Allow 1 ms calibration skew on the lower bound; upper bound is strictly < target + P. */
            if (!(rec->presented_ns + UINT64_C(1000000) >= rec->target_ns &&
                  rec->presented_ns < rec->target_ns + period)) {
                fprintf(stderr,
                        "vk_present_live: target[%u] miss: presented=%llu target=%llu P=%llu "
                        "delta=%lld us\n",
                        i, (unsigned long long)rec->presented_ns,
                        (unsigned long long)rec->target_ns, (unsigned long long)period,
                        (long long)((int64_t)(rec->presented_ns - rec->target_ns) / 1000));
            }
            assert(rec->presented_ns + UINT64_C(1000000) >= rec->target_ns);
            assert(rec->presented_ns < rec->target_ns + period);
        }
        pthread_mutex_unlock(&st.lock);

        /* B. 10 ON_DEMAND frames inside one refresh replace via MAILBOX and show within 1 refresh. */
        pthread_mutex_lock(&st.lock);
        st.next_target_ns = 0u;
        st.next_req_flags = 0u;
        uint64_t burst_first_tok = st.next_token + 1u;
        pthread_mutex_unlock(&st.lock);

        VkPresentModeKHR vk_untargeted = wui_tk_vk_mode_to_vk(t->sc.mode_plan.untargeted);
        uint64_t burst_start = wui_tk_time_now_ns();
        for (unsigned i = 0u; i < 10u; i++) {
            assert(target_present(t, &scene) == WUI_TK_OK);
            if (t->sc.uses_maint1) {
                assert(seen.last_present_mode == vk_untargeted);
            }
            assert(seen.last_timing_target_time == 0u);
        }
        uint64_t burst_end = wui_tk_time_now_ns();
        uint32_t want_b = pacing_begins(&st);
        assert(live_pacing_wait_reports(ctx, t, &st, want_b, 1000u) == want_b);

        uint32_t burst_shown = 0u, burst_discarded = 0u;
        uint64_t last_burst_presented = 0u;
        uint64_t last_burst_start = 0u;
        pthread_mutex_lock(&st.lock);
        for (uint64_t tok = burst_first_tok; tok < burst_first_tok + 10u; tok++) {
            const pacing_rec *rec = find_pacing_rec(&st, tok);
            assert(rec != NULL);
            if (rec->discarded) {
                burst_discarded++;
            } else {
                burst_shown++;
                last_burst_presented = rec->presented_ns;
                last_burst_start = rec->frame_start_ns;
            }
        }
        pthread_mutex_unlock(&st.lock);
        printf("vk_present_live: burst dur=%.2f ms shown=%u discarded=%u "
               "last_lat=%.2f ms span=%.2f ms P=%.2f ms\n",
               (double)(burst_end - burst_start) / 1e6, burst_shown, burst_discarded,
               (double)(last_burst_presented > last_burst_start
                        ? last_burst_presented - last_burst_start : 0u) / 1e6,
               (double)(last_burst_presented > burst_start
                        ? last_burst_presented - burst_start : 0u) / 1e6,
               (double)period / 1e6);
        assert(burst_shown >= 1u);
        if (burst_end - burst_start < period) {
            assert(burst_discarded >= 1u);
        }
        assert(last_burst_presented <= last_burst_start + 2u * period);
        assert(last_burst_presented <= burst_end + 2u * period);

        /* C. Closed-loop pacer convergence over 120 continuous frames: presented - start <= W + P
         * and zero runaway to 2*P..3*P over > 100 frames. */
        wui_tk_host_pacer pacer;
        wui_tk_host_reset_pacer(&pacer, period, 0u);
        pthread_mutex_lock(&st.lock);
        st.rec_count = 0u;
        st.pacer = &pacer;
        uint64_t loop_first_tok = st.next_token + 1u;
        pthread_mutex_unlock(&st.lock);

        /* Seed the pacer with one untargeted frame so it has fresh phase. */
        assert(target_present(t, &scene) == WUI_TK_OK);
        uint32_t want_seed = pacing_begins(&st);
        assert(live_pacing_wait_reports(ctx, t, &st, want_seed, 800u) == want_seed);

        const uint32_t loop_frames = 120u;
        for (uint32_t i = 0u; i < loop_frames; i++) {
            wui_tk_host_frame_plan plan = {0};
            pthread_mutex_lock(&st.lock);
            wui_tk_host_plan_frame(&pacer, wui_tk_time_now_ns(), WUI_TK_HOST_FRAME_CONTINUOUS,
                                   WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET,
                                   period, &plan);
            pthread_mutex_unlock(&st.lock);

            live_pacing_sleep_until(ctx, t, plan.start_ns);
            uint64_t start_ns = wui_tk_time_now_ns();
            pthread_mutex_lock(&st.lock);
            st.next_frame_start_ns = start_ns;
            st.next_target_ns = plan.target_ns;
            st.next_req_flags = plan.flags & WUI_TK_GPU_PRESENT_NEAREST;
            pthread_mutex_unlock(&st.lock);

            assert(target_present(t, &scene) == WUI_TK_OK);
        }
        uint32_t want_c = pacing_begins(&st);
        assert(live_pacing_wait_reports(ctx, t, &st, want_c, 2000u) == want_c);

        pthread_mutex_lock(&st.lock);
        st.pacer = NULL;
        uint64_t lat_sum = 0u, work_sum = 0u, max_settled_lat = 0u;
        uint64_t first_settled_pres = 0u, last_settled_pres = 0u;
        uint32_t settled_shown = 0u, settled_misses = 0u;
        uint64_t settled_from = loop_first_tok + 1u + 40u; /* skip seed + first 40 warm-up frames */
        for (uint32_t i = 0u; i < st.rec_count; i++) {
            const pacing_rec *rec = &st.records[i];
            if (rec->token < settled_from || rec->discarded) {
                continue;
            }
            uint64_t end_ns = rec->queue_done_ns ? rec->queue_done_ns : rec->submit_ns;
            uint64_t work = end_ns > rec->frame_start_ns ? (end_ns - rec->frame_start_ns) : 0u;
            uint64_t lat = rec->presented_ns > rec->frame_start_ns
                ? (rec->presented_ns - rec->frame_start_ns) : 0u;
            lat_sum += lat;
            work_sum += work;
            if (lat > max_settled_lat) {
                max_settled_lat = lat;
            }
            if (rec->target_ns != 0u && rec->presented_ns > rec->target_ns + period / 2u) {
                settled_misses++;
            }
            if (first_settled_pres == 0u) {
                first_settled_pres = rec->presented_ns;
            }
            last_settled_pres = rec->presented_ns;
            settled_shown++;
        }
        pthread_mutex_unlock(&st.lock);

        assert(settled_shown >= 70u);
        uint64_t mean_lat = lat_sum / settled_shown;
        uint64_t mean_work = work_sum / settled_shown;
        uint64_t mean_interval = (last_settled_pres - first_settled_pres) / (settled_shown - 1u);
        printf("vk_present_live: wayland pacing converged (settled=%u misses=%u mean_lat=%.2f ms "
               "max_lat=%.2f ms mean_work=%.2f ms mean_interval=%.2f ms P=%.2f ms burst_shown=%u "
               "burst_discarded=%u)\n",
               settled_shown, settled_misses, (double)mean_lat / 1e6, (double)max_settled_lat / 1e6,
               (double)mean_work / 1e6, (double)mean_interval / 1e6, (double)period / 1e6,
               burst_shown, burst_discarded);
        assert(mean_lat <= mean_work + period);
        assert(max_settled_lat < 2u * period);
        assert(settled_misses <= 4u);
        assert(mean_interval >= (period * 8u) / 10u && mean_interval <= (period * 13u) / 10u);

        /* D. Alternating MAILBOX <-> FIFO switch cycles remain clean under VVL + SyncVal. */
        for (unsigned cyc = 0u; cyc < 3u; cyc++) {
            pacing_set_req(&st, 0u, 0u);
            for (unsigned j = 0u; j < 2u; j++) {
                assert(target_present(t, &scene) == WUI_TK_OK);
                assert(seen.last_timing_target_time == 0u);
            }
            uint64_t base = wui_tk_time_now_ns() + 2u * period;
            for (unsigned j = 0u; j < 3u; j++) {
                bool switching = (t->sc.current_mode != t->sc.mode_plan.targeted);
                pacing_set_req(&st, base + j * period, WUI_TK_GPU_PRESENT_NEAREST);
                assert(target_present(t, &scene) == WUI_TK_OK);
                if (switching) {
                    assert(seen.last_timing_target_time == 0u);
                } else {
                    assert(seen.last_timing_target_time != 0u);
                }
            }
        }
    } else if (!t->sc.timing_abs && t->sc.timing_rel) {
        /* Xwayland glamor: relative targets spaced by P; consecutive REQUEST_DEQUEUED >= P apart. */
        VkPresentModeKHR vk_targeted = wui_tk_vk_mode_to_vk(t->sc.mode_plan.targeted);
        uint64_t base = wui_tk_time_now_ns() + 2u * period;
        uint64_t rel_tokens[7] = {0};

        for (unsigned i = 0u; i < 7u; i++) {
            bool switching = (t->sc.current_mode != t->sc.mode_plan.targeted);
            pacing_set_req(&st, base + (uint64_t)i * period, WUI_TK_GPU_PRESENT_NEAREST);

            assert(target_present(t, &scene) == WUI_TK_OK);
            rel_tokens[i] = pacing_token(&st);

            if (t->sc.uses_maint1) {
                assert(seen.last_present_mode == vk_targeted);
            }
            if (i == 0u || switching) {
                assert(seen.last_timing_target_time == 0u);
            } else {
                assert(seen.last_timing_target_time == period);
                assert((seen.last_timing_flags &
                        VK_PRESENT_TIMING_INFO_PRESENT_AT_RELATIVE_TIME_BIT_EXT) != 0u);
                assert((seen.last_timing_flags &
                        VK_PRESENT_TIMING_INFO_PRESENT_AT_NEAREST_REFRESH_CYCLE_BIT_EXT) != 0u);
            }
        }
        uint32_t want_rel = pacing_begins(&st);
        assert(live_pacing_wait_reports(ctx, t, &st, want_rel, 1500u) == want_rel);

        uint32_t rel_shown = 0u;
        uint64_t prev_pres = 0u;
        uint64_t min_delta = UINT64_MAX;
        pthread_mutex_lock(&st.lock);
        for (unsigned i = 1u; i < 7u; i++) {
            const pacing_rec *rec = find_pacing_rec(&st, rel_tokens[i]);
            assert(rec != NULL && !rec->discarded);
            if (prev_pres != 0u) {
                uint64_t delta = rec->presented_ns > prev_pres ? (rec->presented_ns - prev_pres) : 0u;
                if (delta < min_delta) {
                    min_delta = delta;
                }
                if (delta + UINT64_C(2000000) < period) {
                    fprintf(stderr, "vk_present_live: xwayland rel[%u] delta=%.2f ms < P=%.2f ms\n",
                            i, (double)delta / 1e6, (double)period / 1e6);
                }
                assert(delta + UINT64_C(2000000) >= period);
            }
            prev_pres = rec->presented_ns;
            rel_shown++;
        }
        pthread_mutex_unlock(&st.lock);
        assert(rel_shown >= 5u);
        printf("vk_present_live: relative pacing OK (shown=%u min_delta=%.2f ms P=%.2f ms)\n",
               rel_shown, (double)min_delta / 1e6, (double)period / 1e6);

        /* Switch back to untargeted mode to exercise FIFO -> MAILBOX transition under VVL. */
        pacing_set_req(&st, 0u, 0u);
        for (unsigned i = 0u; i < 2u; i++) {
            assert(target_present(t, &scene) == WUI_TK_OK);
            assert(seen.last_timing_target_time == 0u);
        }
    }

    wui_tk_gpu_target_destroy(t);
    pthread_mutex_lock(&st.lock);
    assert(st.reports == st.begins);
    pthread_mutex_unlock(&st.lock);
    pthread_mutex_destroy(&st.lock);
    wui_tk_scene_destroy(&scene);
}

int main(int argc, char **argv) {
    enum yasl_backend backend = YASL_BACKEND_AUTO;
    uint32_t waiter_mode = WUI_TK_VK_WAITER_AUTO;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "wayland") == 0) {
            backend = YASL_BACKEND_WAYLAND;
        } else if (strcmp(argv[i], "x11") == 0) {
            backend = YASL_BACKEND_X11;
        } else if (strcmp(argv[i], "--fallback") == 0) {
            waiter_mode = WUI_TK_VK_WAITER_FALLBACK;
        } else if (strcmp(argv[i], "--inline") == 0) {
            waiter_mode = WUI_TK_VK_WAITER_INLINE_ONLY;
        } else {
            fprintf(stderr, "usage: %s [wayland|x11] [--fallback|--inline]\n", argv[0]);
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
    printf("vk_present_live: %.*s (maint1=%d caps2=%d id2=%d wait2=%d timing=%d cal=%d flr=%d)\n",
           (int)device.len, device.data,
           (int)ctx->maint1, (int)ctx->caps2, (int)ctx->present_id2,
           (int)ctx->present_wait2, (int)ctx->timing, (int)ctx->calibrated,
           (int)ctx->fifo_latest_ready);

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
    ctx->test_waiter_mode = waiter_mode;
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
#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_vk_mode_plan surface_plan = target->sc.mode_plan;
#endif
    target_cases(ctx, target);
    /* A surface has one swapchain at a time, so destroy the target before the grid surface uses
     * the same window. */
    wui_tk_gpu_target_destroy(target);

#ifdef WUI_TK_ENABLE_CELL_GRID
    grid_cases(ctx, vk_surface, &surface_plan);
#endif

    two_window_close_cases(ctx, vk_surface);
    present_timing_cases(ctx, vk_surface, yasl_get_backend());
    present_pacing_cases(ctx, vk_surface, yasl_get_backend());
    borrowed_device_isolation_case(ctx);

    if (ctx->maint1) {
        assert(seen.device_wait_idle == 0u);
    }

    yasl_vulkan_destroy_surface(surface);
    wui_tk_gpu_destroy(ctx);
    yasl_surface_destroy(surface);
    yasl_shutdown();
    printf("vk_present_live: %u presents, %u swapchains, %u releases, %u device_wait_idle\n",
           seen.presents, seen.swapchains, seen.releases, seen.device_wait_idle);
    return 0;
}
