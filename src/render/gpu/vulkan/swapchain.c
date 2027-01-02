/* Vulkan 1.3 KHR swapchain target creation, maintenance1 policy, resize, and retirement. */

#include "render/gpu/vulkan/internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

WUI_TK_STATIC_ASSERT(WUI_TK_VK_STAGE_QUEUE_END == VK_PRESENT_STAGE_QUEUE_OPERATIONS_END_BIT_EXT,
                     "pure stage queue-end bit must match Vulkan");
WUI_TK_STATIC_ASSERT(WUI_TK_VK_STAGE_DEQUEUED == VK_PRESENT_STAGE_REQUEST_DEQUEUED_BIT_EXT,
                     "pure stage dequeued bit must match Vulkan");
WUI_TK_STATIC_ASSERT(WUI_TK_VK_STAGE_PIXEL_OUT == VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_OUT_BIT_EXT,
                     "pure stage pixel-out bit must match Vulkan");
WUI_TK_STATIC_ASSERT(WUI_TK_VK_STAGE_VISIBLE == VK_PRESENT_STAGE_IMAGE_FIRST_PIXEL_VISIBLE_BIT_EXT,
                     "pure stage visible bit must match Vulkan");
WUI_TK_STATIC_ASSERT(WUI_TK_VK_SCALING_ONE_TO_ONE == VK_PRESENT_SCALING_ONE_TO_ONE_BIT_KHR,
                     "pure scaling one-to-one bit must match Vulkan");
WUI_TK_STATIC_ASSERT(WUI_TK_VK_SCALING_ASPECT_RATIO == VK_PRESENT_SCALING_ASPECT_RATIO_STRETCH_BIT_KHR,
                     "pure scaling aspect-ratio bit must match Vulkan");
WUI_TK_STATIC_ASSERT(WUI_TK_VK_SCALING_STRETCH == VK_PRESENT_SCALING_STRETCH_BIT_KHR,
                     "pure scaling stretch bit must match Vulkan");
WUI_TK_STATIC_ASSERT(WUI_TK_VK_SWAPCHAIN_FLAG_DEFERRED_ALLOC ==
                         VK_SWAPCHAIN_CREATE_DEFERRED_MEMORY_ALLOCATION_BIT_KHR,
                     "pure deferred-allocation flag must match Vulkan");

VkPresentModeKHR wui_tk_vk_mode_to_vk(uint32_t mode) {
    switch (mode) {
    case WUI_TK_VK_MODE_FIFO:
        return VK_PRESENT_MODE_FIFO_KHR;
    case WUI_TK_VK_MODE_FIFO_LATEST_READY:
        return VK_PRESENT_MODE_FIFO_LATEST_READY_KHR;
    case WUI_TK_VK_MODE_MAILBOX:
        return VK_PRESENT_MODE_MAILBOX_KHR;
    case WUI_TK_VK_MODE_IMMEDIATE:
        return VK_PRESENT_MODE_IMMEDIATE_KHR;
    case WUI_TK_VK_MODE_FIFO_RELAXED:
        return VK_PRESENT_MODE_FIFO_RELAXED_KHR;
    default:
        return VK_PRESENT_MODE_FIFO_KHR;
    }
}

bool wui_tk_vk_mode_from_vk(VkPresentModeKHR vk_mode, uint32_t *out_mode) {
    if (!out_mode) {
        return false;
    }
    switch (vk_mode) {
    case VK_PRESENT_MODE_FIFO_KHR:
        *out_mode = WUI_TK_VK_MODE_FIFO;
        return true;
    case VK_PRESENT_MODE_FIFO_LATEST_READY_KHR:
        *out_mode = WUI_TK_VK_MODE_FIFO_LATEST_READY;
        return true;
    case VK_PRESENT_MODE_MAILBOX_KHR:
        *out_mode = WUI_TK_VK_MODE_MAILBOX;
        return true;
    case VK_PRESENT_MODE_IMMEDIATE_KHR:
        *out_mode = WUI_TK_VK_MODE_IMMEDIATE;
        return true;
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR:
        *out_mode = WUI_TK_VK_MODE_FIFO_RELAXED;
        return true;
    default:
        return false;
    }
}

static bool select_surface_format(wui_tk_gpu_target *target, VkSurfaceFormatKHR *out) {
    wui_tk_gpu_context *ctx = target->ctx;
    VkSurfaceKHR surface = target->surface;
    static const VkFormat preferred[4] = {
        VK_FORMAT_B8G8R8A8_UNORM,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_B8G8R8A8_SRGB,
        VK_FORMAT_R8G8B8A8_SRGB,
    };

    uint32_t count = 0u;
    if (!wui_tk_vk_check(ctx, target, ctx->vk.GetPhysicalDeviceSurfaceFormatsKHR(
                                          ctx->physical_device, surface, &count, NULL)) ||
        count == 0u) {
        return false;
    }
    VkSurfaceFormatKHR stack_formats[32];
    VkSurfaceFormatKHR *formats = stack_formats;
    if (count > 32u) {
        formats = (VkSurfaceFormatKHR *)calloc(count, sizeof(*formats));
        if (!formats) {
            return false;
        }
    }
    if (ctx->vk.GetPhysicalDeviceSurfaceFormatsKHR(ctx->physical_device, surface, &count, formats) != VK_SUCCESS ||
        count == 0u) {
        if (formats != stack_formats) {
            free(formats);
        }
        return false;
    }
    if (count == 1u && formats[0].format == VK_FORMAT_UNDEFINED) {
        *out = (VkSurfaceFormatKHR){ VK_FORMAT_B8G8R8A8_UNORM, formats[0].colorSpace };
        if (formats != stack_formats) {
            free(formats);
        }
        return true;
    }
    for (size_t p = 0; p < sizeof(preferred) / sizeof(preferred[0]); p++) {
        for (uint32_t i = 0; i < count; i++) {
            if (formats[i].format == preferred[p] &&
                formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                *out = formats[i];
                if (formats != stack_formats) {
                    free(formats);
                }
                return true;
            }
        }
    }
    *out = formats[0];
    if (formats != stack_formats) {
        free(formats);
    }
    return true;
}

static void destroy_swapchain_bundle(wui_tk_gpu_context *ctx, wui_tk_vk_swapchain *sc) {
    if (!ctx || !ctx->device || !sc) {
        return;
    }
    VkDevice dev = ctx->device;

    /* Destroy image views and synchronization objects before destroying the swapchain. */
    for (uint32_t i = 0u; i < sc->image_count && i < WUI_TK_VK_SWAPCHAIN_IMAGES_MAX; i++) {
        if (sc->views[i]) {
            ctx->vk.DestroyImageView(dev, sc->views[i], NULL);
            sc->views[i] = VK_NULL_HANDLE;
        }
        sc->images[i] = VK_NULL_HANDLE;
    }

    for (uint32_t i = 0u; i < sc->present_count && i < WUI_TK_VK_PRESENT_SLOTS_MAX; i++) {
        if (sc->present_slots[i].render_done) {
            ctx->vk.DestroySemaphore(dev, sc->present_slots[i].render_done, NULL);
            sc->present_slots[i].render_done = VK_NULL_HANDLE;
        }
        if (sc->present_slots[i].fence && ctx->vk.DestroyFence) {
            ctx->vk.DestroyFence(dev, sc->present_slots[i].fence, NULL);
            sc->present_slots[i].fence = VK_NULL_HANDLE;
        }
    }

    for (uint32_t i = 0u; i < sc->acquire_count && i < WUI_TK_VK_ACQUIRE_SEMS_MAX; i++) {
        if (sc->acquire_sems[i]) {
            ctx->vk.DestroySemaphore(dev, sc->acquire_sems[i], NULL);
            sc->acquire_sems[i] = VK_NULL_HANDLE;
        }
    }

    if (sc->swapchain && ctx->vk.DestroySwapchainKHR) {
        ctx->vk.DestroySwapchainKHR(dev, sc->swapchain, NULL);
        sc->swapchain = VK_NULL_HANDLE;
    }
    memset(sc, 0, sizeof(*sc));
}

bool wui_tk_vk_swapchain_flush_deferred_releases(wui_tk_gpu_target *target, uint64_t completed) {
    if (!target || !target->ctx || !target->ctx->device) {
        return false;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain *sc = &target->sc;
    if (sc->deferred_release_mask == 0u || !sc->swapchain || !sc->uses_maint1 ||
        !ctx->vk.ReleaseSwapchainImagesKHR) {
        return true;
    }
    if (ctx->device_lost) {
        sc->deferred_release_mask = 0u;
        return false;
    }

    uint32_t indices[WUI_TK_VK_SWAPCHAIN_IMAGES_MAX];
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < sc->image_count && i < WUI_TK_VK_SWAPCHAIN_IMAGES_MAX; i++) {
        uint32_t bit = 1u << i;
        if ((sc->deferred_release_mask & bit) != 0u && completed >= sc->deferred_release_serial[i]) {
            indices[count++] = i;
        }
    }
    if (count == 0u) {
        return true;
    }

    VkReleaseSwapchainImagesInfoKHR rel = {
        .sType = VK_STRUCTURE_TYPE_RELEASE_SWAPCHAIN_IMAGES_INFO_KHR,
        .swapchain = sc->swapchain,
        .imageIndexCount = count,
        .pImageIndices = indices,
    };
    VkResult vr = ctx->vk.ReleaseSwapchainImagesKHR(ctx->device, &rel);
    for (uint32_t i = 0u; i < count; i++) {
        uint32_t idx = indices[i];
        sc->deferred_release_serial[idx] = 0u;
        sc->deferred_release_mask &= ~(1u << idx);
    }
    if (vr != VK_SUCCESS) {
        (void)wui_tk_vk_check(ctx, target, vr);
        target->needs_rebuild = true;
        return false;
    }
    return true;
}

static bool swapchain_is_idle(wui_tk_gpu_context *ctx, wui_tk_vk_swapchain *sc, uint64_t completed) {
    if (!sc->swapchain) {
        return true;
    }
    if (!ctx->device_lost && sc->last_serial > 0u && completed < sc->last_serial) {
        return false;
    }
    if (!ctx->device_lost) {
        for (uint32_t i = 0u; i < sc->acquire_count && i < WUI_TK_VK_ACQUIRE_SEMS_MAX; i++) {
            if (sc->acquire_in_flight[i]) {
                return false;
            }
        }
    }
    if (!sc->uses_maint1) {
        return false;
    }
    for (uint32_t i = 0u; i < sc->present_count && i < WUI_TK_VK_PRESENT_SLOTS_MAX; i++) {
        wui_tk_vk_present_slot *slot = &sc->present_slots[i];
        if (slot->state == WUI_TK_VK_PSLOT_PRESENTED) {
            if (!ctx->vk.GetFenceStatus || !slot->fence) {
                return false;
            }
            VkResult vr = ctx->vk.GetFenceStatus(ctx->device, slot->fence);
            if (vr == VK_NOT_READY) {
                return false;
            }
            (void)wui_tk_vk_check(ctx, NULL, vr);
            slot->state = WUI_TK_VK_PSLOT_FREE;
            slot->gate_serial = 0u;
        } else if (slot->state == WUI_TK_VK_PSLOT_SERIAL) {
            if (!ctx->device_lost && completed < slot->gate_serial) {
                return false;
            }
            slot->state = WUI_TK_VK_PSLOT_FREE;
            slot->gate_serial = 0u;
        } else if (slot->state == WUI_TK_VK_PSLOT_UNUSABLE) {
            if (!ctx->device_lost) {
                return false;
            }
        }
    }
    return true;
}

static void wait_swapchain_idle(wui_tk_gpu_context *ctx, wui_tk_vk_swapchain *sc) {
    if (!ctx || !ctx->device || !sc || !sc->swapchain) {
        return;
    }
    if (!sc->uses_maint1) {
        if (sc->last_serial > 0u) {
            (void)wui_tk_gpu_wait_serial(ctx, sc->last_serial, UINT64_MAX);
        }
        if (ctx->vk.DeviceWaitIdle) {
            (void)ctx->vk.DeviceWaitIdle(ctx->device);
        }
        return;
    }

    VkFence fences[WUI_TK_VK_PRESENT_SLOTS_MAX];
    uint32_t fence_slots[WUI_TK_VK_PRESENT_SLOTS_MAX];
    uint32_t fence_count = 0u;
    bool need_device_idle = false;

    for (uint32_t i = 0u; i < sc->present_count && i < WUI_TK_VK_PRESENT_SLOTS_MAX; i++) {
        wui_tk_vk_present_slot *slot = &sc->present_slots[i];
        if (slot->state == WUI_TK_VK_PSLOT_PRESENTED && slot->fence) {
            fences[fence_count] = slot->fence;
            fence_slots[fence_count] = i;
            fence_count++;
        } else if (slot->state == WUI_TK_VK_PSLOT_UNUSABLE) {
            need_device_idle = true;
        }
    }
    for (uint32_t i = 0u; i < sc->acquire_count && i < WUI_TK_VK_ACQUIRE_SEMS_MAX; i++) {
        if (sc->acquire_in_flight[i]) {
            need_device_idle = true;
        }
    }

    if (fence_count > 0u) {
        VkResult vr = ctx->vk.WaitForFences(
            ctx->device, fence_count, fences, VK_TRUE, WUI_TK_VK_FENCE_TIMEOUT_NS);
        if (vr == VK_SUCCESS) {
            for (uint32_t i = 0u; i < fence_count; i++) {
                sc->present_slots[fence_slots[i]].state = WUI_TK_VK_PSLOT_FREE;
                sc->present_slots[fence_slots[i]].gate_serial = 0u;
            }
        } else {
            fprintf(stderr,
                    "wui_tk vulkan: present fence wait failed (%d); falling back to device idle\n",
                    (int)vr);
            (void)wui_tk_vk_check(ctx, NULL, vr);
            need_device_idle = true;
        }
    }

    if (!need_device_idle && sc->last_serial > 0u) {
        if (!wui_tk_gpu_wait_serial(ctx, sc->last_serial, WUI_TK_VK_FENCE_TIMEOUT_NS)) {
            fprintf(stderr,
                    "wui_tk vulkan: timeline wait timed out during swapchain teardown; "
                    "falling back to device idle\n");
            need_device_idle = true;
        }
    }

    if (need_device_idle && ctx->vk.DeviceWaitIdle) {
        (void)ctx->vk.DeviceWaitIdle(ctx->device);
    }
}

void wui_tk_vk_target_retire_pass(wui_tk_gpu_target *target) {
    if (!target || !target->ctx || !target->ctx->device) {
        return;
    }
    if (target->retire_count == 0u && target->sc.deferred_release_mask == 0u) {
        return;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    uint64_t completed = wui_tk_gpu_completed_serial(ctx);

    if (target->sc.deferred_release_mask != 0u) {
        (void)wui_tk_vk_swapchain_flush_deferred_releases(target, completed);
    }
    if (target->retire_count == 0u) {
        return;
    }

    wui_tk_vk_swapchain to_destroy[WUI_TK_VK_RETIRE_MAX];
    uint32_t destroy_count = 0u;

    wui_tk_vk_timing_lock_collect(target);
    wui_tk_vk_timing_collect_locked(target, wui_tk_time_now_ns());
    uint32_t write_idx = 0u;
    for (uint32_t i = 0u; i < target->retire_count && i < WUI_TK_VK_RETIRE_MAX; i++) {
        wui_tk_vk_swapchain *r = &target->retired[i];
        bool has_pending = wui_tk_vk_timing_chain_has_pending_locked(target, r->generation);
        bool busy = wui_tk_vk_timing_chain_is_busy(target, r->generation);
        if (!has_pending && !busy && swapchain_is_idle(ctx, r, completed)) {
            wui_tk_vk_timing_free_chain_entries_locked(target, r->generation);
            r->outstanding_timed = 0u;
            to_destroy[destroy_count++] = *r;
            memset(r, 0, sizeof(*r));
        } else {
            if (write_idx != i) {
                target->retired[write_idx] = *r;
                memset(r, 0, sizeof(*r));
            }
            write_idx++;
        }
    }
    target->retire_count = write_idx;
    wui_tk_vk_timing_notify_retired_pending(target);
    wui_tk_vk_timing_unlock_collect(target);

    for (uint32_t i = 0u; i < destroy_count; i++) {
        destroy_swapchain_bundle(ctx, &to_destroy[i]);
    }
}

static void evict_oldest_retired(wui_tk_gpu_target *target) {
    if (!target || target->retire_count == 0u) {
        return;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain victim = {0};

    wui_tk_vk_timing_lock_collect(target);
    if (target->retire_count > 0u) {
        wui_tk_vk_timing_collect_chain_locked(
            target, &target->retired[0], true, wui_tk_time_now_ns());
        wui_tk_vk_timing_flush_chain_locked(target, target->retired[0].generation, true);
        wui_tk_vk_timing_free_chain_entries_locked(target, target->retired[0].generation);
        target->retired[0].outstanding_timed = 0u;
        victim = target->retired[0];
        if (target->retire_count > 1u) {
            memmove(&target->retired[0], &target->retired[1],
                    (size_t)(target->retire_count - 1u) * sizeof(target->retired[0]));
        }
        memset(&target->retired[target->retire_count - 1u], 0, sizeof(target->retired[0]));
        target->retire_count--;
        wui_tk_vk_timing_notify_retired_pending(target);
    }
    wui_tk_vk_timing_unlock_collect(target);

    if (victim.swapchain) {
        wui_tk_vk_timing_wait_busy_chain_clear(target, victim.generation);
        wait_swapchain_idle(ctx, &victim);
        destroy_swapchain_bundle(ctx, &victim);
    }
}

static void retire_active_swapchain_locked(wui_tk_gpu_target *target,
                                           wui_tk_vk_swapchain *out_sync_destroy) {
    memset(out_sync_destroy, 0, sizeof(*out_sync_destroy));
    if (!target || !target->sc.swapchain) {
        return;
    }
    /* Any pending deferred releases on this chain are superseded by destroying the swapchain
     * after last_serial completes; clear the mask so vkReleaseSwapchainImagesKHR never runs
     * against a retired handle. */
    target->sc.deferred_release_mask = 0u;
    memset(target->sc.deferred_release_serial, 0, sizeof(target->sc.deferred_release_serial));

    if (target->sc.uses_maint1 && target->retire_count < WUI_TK_VK_RETIRE_MAX) {
        /* U5=b grace collection: move the chain to the retire list without discarding its
         * pending timing entries; later collect passes continue reading them until completion
         * or hung bound B. */
        target->retired[target->retire_count++] = target->sc;
        memset(&target->sc, 0, sizeof(target->sc));
        atomic_store_explicit(&target->timing.active_outstanding_timed, 0u, memory_order_release);
        wui_tk_vk_timing_notify_retired_pending(target);
    } else {
        wui_tk_vk_timing_flush_chain_locked(target, target->sc.generation, true);
        wui_tk_vk_timing_free_chain_entries_locked(target, target->sc.generation);
        target->sc.outstanding_timed = 0u;
        *out_sync_destroy = target->sc;
        memset(&target->sc, 0, sizeof(target->sc));
        atomic_store_explicit(&target->timing.active_outstanding_timed, 0u, memory_order_release);
    }
}

void wui_tk_vk_target_destroy_swapchain(wui_tk_gpu_target *target) {
    if (!target || !target->ctx || !target->ctx->device) {
        return;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    for (uint32_t i = 0u; i < target->retire_count && i < WUI_TK_VK_RETIRE_MAX; i++) {
        wait_swapchain_idle(ctx, &target->retired[i]);
        destroy_swapchain_bundle(ctx, &target->retired[i]);
    }
    target->retire_count = 0u;

    if (target->sc.swapchain) {
        wait_swapchain_idle(ctx, &target->sc);
        destroy_swapchain_bundle(ctx, &target->sc);
    }
}

bool wui_tk_vk_swapchain_ensure_view(wui_tk_gpu_target *target, uint32_t image_index) {
    if (!target || !target->ctx || !target->ctx->device) {
        return false;
    }
    wui_tk_vk_swapchain *sc = &target->sc;
    if (image_index >= sc->image_count || image_index >= WUI_TK_VK_SWAPCHAIN_IMAGES_MAX) {
        return false;
    }
    uint32_t bit = 1u << image_index;
    if ((sc->views_ready & bit) != 0u && sc->views[image_index] != VK_NULL_HANDLE) {
        return true;
    }
    VkImageViewCreateInfo vinfo = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = sc->images[image_index],
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = sc->surface_format.format,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
    };
    if (target->ctx->vk.CreateImageView(
            target->ctx->device, &vinfo, NULL, &sc->views[image_index]) != VK_SUCCESS) {
        sc->views[image_index] = VK_NULL_HANDLE;
        return false;
    }
    sc->views_ready |= bit;
    return true;
}

typedef struct vk_surface_probe {
    VkSurfaceCapabilitiesKHR base_caps;
    VkSurfaceCapabilitiesKHR per_mode_caps[WUI_TK_VK_MODE_COUNT];
    wui_tk_vk_scaling_caps per_mode_scaling[WUI_TK_VK_MODE_COUNT];
    uint32_t per_mode_flags[WUI_TK_VK_MODE_COUNT];
    bool per_mode_id2[WUI_TK_VK_MODE_COUNT];
    bool per_mode_wait2[WUI_TK_VK_MODE_COUNT];
    bool per_mode_timing[WUI_TK_VK_MODE_COUNT];
    bool per_mode_timing_abs[WUI_TK_VK_MODE_COUNT];
    bool per_mode_timing_rel[WUI_TK_VK_MODE_COUNT];
    uint32_t per_mode_stages[WUI_TK_VK_MODE_COUNT];
    bool per_mode_valid[WUI_TK_VK_MODE_COUNT];
    bool base_id2;
    bool base_wait2;
    bool base_timing;
    bool base_timing_abs;
    bool base_timing_rel;
    uint32_t base_stages;
    uint32_t base_flags;
    bool has_flags_caps;
    wui_tk_vk_mode_caps mode_caps;
} vk_surface_probe;

static bool probe_surface_mode_caps(wui_tk_gpu_target *target, vk_surface_probe *out) {
    wui_tk_gpu_context *ctx = target->ctx;
    memset(out, 0, sizeof(*out));
    out->mode_caps.maint1 = ctx->maint1;
    out->mode_caps.fifo_latest_ready = ctx->fifo_latest_ready;
    out->mode_caps.targets = false;

    uint32_t mode_count = 0u;
    if (ctx->vk.GetPhysicalDeviceSurfacePresentModesKHR &&
        ctx->vk.GetPhysicalDeviceSurfacePresentModesKHR(
            ctx->physical_device, target->surface, &mode_count, NULL) == VK_SUCCESS &&
        mode_count > 0u) {
        VkPresentModeKHR stack_modes[16];
        VkPresentModeKHR *modes = stack_modes;
        if (mode_count > 16u) {
            modes = (VkPresentModeKHR *)calloc(mode_count, sizeof(*modes));
            if (!modes) {
                return false;
            }
        }
        if (ctx->vk.GetPhysicalDeviceSurfacePresentModesKHR(
                ctx->physical_device, target->surface, &mode_count, modes) == VK_SUCCESS) {
            for (uint32_t i = 0u; i < mode_count; i++) {
                uint32_t pm = 0u;
                if (wui_tk_vk_mode_from_vk(modes[i], &pm)) {
                    out->mode_caps.available |= WUI_TK_VK_MODE_BIT(pm);
                }
            }
        }
        if (modes != stack_modes) {
            free(modes);
        }
    }
    out->mode_caps.available |= WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO);

    if (ctx->caps2 && ctx->surface_maint1 && ctx->vk.GetPhysicalDeviceSurfaceCapabilities2KHR) {
        bool any_ok = false;
        for (uint32_t m = 0u; m < WUI_TK_VK_MODE_COUNT; m++) {
            if ((out->mode_caps.available & WUI_TK_VK_MODE_BIT(m)) == 0u) {
                continue;
            }
            if (m == WUI_TK_VK_MODE_FIFO_LATEST_READY && !ctx->fifo_latest_ready) {
                continue;
            }
            VkSurfacePresentModeKHR pm_info = {
                .sType = VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_KHR,
                .presentMode = wui_tk_vk_mode_to_vk(m),
            };
            VkPhysicalDeviceSurfaceInfo2KHR surf_info = {
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR,
                .pNext = &pm_info,
                .surface = target->surface,
            };
            VkSwapchainFlagsSurfaceCapabilitiesEXT flags_caps = {
                .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_FLAGS_SURFACE_CAPABILITIES_EXT,
            };
            VkSurfaceCapabilitiesPresentId2KHR pid2_caps = {
                .sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_ID_2_KHR,
            };
            VkSurfaceCapabilitiesPresentWait2KHR pwait2_caps = {
                .sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_WAIT_2_KHR,
            };
            VkPresentTimingSurfaceCapabilitiesEXT ptiming_caps = {
                .sType = VK_STRUCTURE_TYPE_PRESENT_TIMING_SURFACE_CAPABILITIES_EXT,
            };
            VkSurfacePresentModeCompatibilityKHR compat_caps = {
                .sType = VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_COMPATIBILITY_KHR,
            };
            VkSurfacePresentScalingCapabilitiesKHR scaling_caps = {
                .sType = VK_STRUCTURE_TYPE_SURFACE_PRESENT_SCALING_CAPABILITIES_KHR,
                .pNext = &compat_caps,
            };
            VkSurfaceCapabilities2KHR caps2 = {
                .sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR,
                .pNext = &scaling_caps,
            };
            void **tail = &compat_caps.pNext;
            if (ctx->has_swapchain_flags_caps) {
                *tail = &flags_caps;
                tail = &flags_caps.pNext;
            }
            if (ctx->present_id2) {
                *tail = &pid2_caps;
                tail = &pid2_caps.pNext;
            }
            if (ctx->present_wait2) {
                *tail = &pwait2_caps;
                tail = &pwait2_caps.pNext;
            }
            if (ctx->timing) {
                *tail = &ptiming_caps;
                tail = &ptiming_caps.pNext;
            }

            if (ctx->vk.GetPhysicalDeviceSurfaceCapabilities2KHR(
                    ctx->physical_device, &surf_info, &caps2) != VK_SUCCESS) {
                continue;
            }

            uint32_t compat_mask = WUI_TK_VK_MODE_BIT(m);
            if (compat_caps.presentModeCount > 0u) {
                uint32_t ccount = compat_caps.presentModeCount;
                VkPresentModeKHR stack_compat[16];
                VkPresentModeKHR *cmodes = stack_compat;
                if (ccount > 16u) {
                    cmodes = (VkPresentModeKHR *)calloc(ccount, sizeof(*cmodes));
                }
                if (cmodes) {
                    compat_caps.presentModeCount = ccount;
                    compat_caps.pPresentModes = cmodes;
                    if (ctx->vk.GetPhysicalDeviceSurfaceCapabilities2KHR(
                            ctx->physical_device, &surf_info, &caps2) == VK_SUCCESS) {
                        for (uint32_t i = 0u; i < compat_caps.presentModeCount; i++) {
                            uint32_t cm = 0u;
                            if (wui_tk_vk_mode_from_vk(cmodes[i], &cm)) {
                                compat_mask |= WUI_TK_VK_MODE_BIT(cm);
                            }
                        }
                    }
                    if (cmodes != stack_compat) {
                        free(cmodes);
                    }
                }
            }

            out->per_mode_caps[m] = caps2.surfaceCapabilities;
            if (ctx->prefer_fewer_images) {
                out->mode_caps.min_images[m] = caps2.surfaceCapabilities.minImageCount;
            }
            out->per_mode_scaling[m] = (wui_tk_vk_scaling_caps){
                .supported_scaling = (uint32_t)scaling_caps.supportedPresentScaling,
                .min_width = scaling_caps.minScaledImageExtent.width,
                .min_height = scaling_caps.minScaledImageExtent.height,
                .max_width = scaling_caps.maxScaledImageExtent.width,
                .max_height = scaling_caps.maxScaledImageExtent.height,
            };
            out->per_mode_flags[m] = (uint32_t)flags_caps.swapchainSupportedFlags;
            out->per_mode_id2[m] = ctx->present_id2 && pid2_caps.presentId2Supported == VK_TRUE;
            out->per_mode_wait2[m] = ctx->present_wait2 &&
                                     pwait2_caps.presentWait2Supported == VK_TRUE;
            out->per_mode_timing[m] = ctx->timing &&
                                      ptiming_caps.presentTimingSupported == VK_TRUE;
            out->per_mode_timing_abs[m] = ctx->timing_abs &&
                                          ptiming_caps.presentAtAbsoluteTimeSupported == VK_TRUE;
            out->per_mode_timing_rel[m] = ctx->timing_rel &&
                                          ptiming_caps.presentAtRelativeTimeSupported == VK_TRUE;
            out->per_mode_stages[m] = (uint32_t)ptiming_caps.presentStageQueries;
            out->per_mode_valid[m] = true;
            out->mode_caps.compatible[m] = compat_mask;
            if (ctx->has_swapchain_flags_caps) {
                out->has_flags_caps = true;
            }
            if (!any_ok) {
                out->base_caps = caps2.surfaceCapabilities;
                any_ok = true;
            }
        }
        if (any_ok) {
            uint32_t valid_mask = 0u;
            for (uint32_t m = 0u; m < WUI_TK_VK_MODE_COUNT; m++) {
                if (out->per_mode_valid[m]) {
                    valid_mask |= WUI_TK_VK_MODE_BIT(m);
                }
            }
            out->mode_caps.available &= valid_mask;
            for (uint32_t m = 0u; m < WUI_TK_VK_MODE_COUNT; m++) {
                out->mode_caps.compatible[m] &= valid_mask;
            }
            uint32_t target_cand = (ctx->fifo_latest_ready &&
                                    (out->mode_caps.available &
                                     WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_LATEST_READY)) != 0u)
                ? WUI_TK_VK_MODE_FIFO_LATEST_READY
                : WUI_TK_VK_MODE_FIFO;
            out->mode_caps.targets = out->per_mode_valid[target_cand] &&
                                     out->per_mode_timing[target_cand] &&
                                     (out->per_mode_timing_abs[target_cand] ||
                                      out->per_mode_timing_rel[target_cand]);
            return true;
        }
    }

    if (ctx->caps2 && ctx->vk.GetPhysicalDeviceSurfaceCapabilities2KHR) {
        VkPhysicalDeviceSurfaceInfo2KHR surf_info = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR,
            .surface = target->surface,
        };
        VkSwapchainFlagsSurfaceCapabilitiesEXT flags_caps = {
            .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_FLAGS_SURFACE_CAPABILITIES_EXT,
        };
        VkSurfaceCapabilitiesPresentId2KHR pid2_caps = {
            .sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_ID_2_KHR,
        };
        VkSurfaceCapabilitiesPresentWait2KHR pwait2_caps = {
            .sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_WAIT_2_KHR,
        };
        VkPresentTimingSurfaceCapabilitiesEXT ptiming_caps = {
            .sType = VK_STRUCTURE_TYPE_PRESENT_TIMING_SURFACE_CAPABILITIES_EXT,
        };
        VkSurfaceCapabilities2KHR caps2 = {
            .sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR,
        };
        void **tail = &caps2.pNext;
        if (ctx->has_swapchain_flags_caps) {
            *tail = &flags_caps;
            tail = &flags_caps.pNext;
        }
        if (ctx->present_id2) {
            *tail = &pid2_caps;
            tail = &pid2_caps.pNext;
        }
        if (ctx->present_wait2) {
            *tail = &pwait2_caps;
            tail = &pwait2_caps.pNext;
        }
        if (ctx->timing) {
            *tail = &ptiming_caps;
            tail = &ptiming_caps.pNext;
        }
        if (ctx->vk.GetPhysicalDeviceSurfaceCapabilities2KHR(
                ctx->physical_device, &surf_info, &caps2) == VK_SUCCESS) {
            out->base_caps = caps2.surfaceCapabilities;
            out->base_flags = (uint32_t)flags_caps.swapchainSupportedFlags;
            out->has_flags_caps = ctx->has_swapchain_flags_caps;
            out->base_id2 = ctx->present_id2 && pid2_caps.presentId2Supported == VK_TRUE;
            out->base_wait2 = ctx->present_wait2 && pwait2_caps.presentWait2Supported == VK_TRUE;
            out->base_timing = ctx->timing && ptiming_caps.presentTimingSupported == VK_TRUE;
            out->base_timing_abs = ctx->timing_abs &&
                                   ptiming_caps.presentAtAbsoluteTimeSupported == VK_TRUE;
            out->base_timing_rel = ctx->timing_rel &&
                                   ptiming_caps.presentAtRelativeTimeSupported == VK_TRUE;
            out->base_stages = (uint32_t)ptiming_caps.presentStageQueries;
            out->mode_caps.targets = out->base_timing &&
                                     (out->base_timing_abs || out->base_timing_rel);
            return true;
        }
    }

    return ctx->vk.GetPhysicalDeviceSurfaceCapabilitiesKHR &&
           wui_tk_vk_check(ctx, target, ctx->vk.GetPhysicalDeviceSurfaceCapabilitiesKHR(
                                            ctx->physical_device, target->surface, &out->base_caps));
}

typedef struct vk_resolved_timing_caps {
    bool id2;
    bool wait2;
    bool timing;
    bool timing_abs;
    bool timing_rel;
    uint32_t stages;
} vk_resolved_timing_caps;

static void intersect_switchable_caps(
    const vk_surface_probe *probe, bool init_unpaced, wui_tk_vk_mode_plan *plan,
    VkSurfaceCapabilitiesKHR *out_base, wui_tk_vk_scaling_caps *out_scaling,
    uint32_t *out_flags, uint32_t *out_min_images, uint32_t *out_max_images,
    vk_resolved_timing_caps *out_timing) {
    uint32_t cm = plan->create_mode;
    VkSurfaceCapabilitiesKHR base = probe->per_mode_valid[cm]
        ? probe->per_mode_caps[cm]
        : probe->base_caps;
    *out_base = base;

    uint32_t min_img = base.minImageCount;
    uint32_t max_img = base.maxImageCount;
    wui_tk_vk_scaling_caps scaling = probe->per_mode_valid[cm]
        ? probe->per_mode_scaling[cm]
        : (wui_tk_vk_scaling_caps){0};
    uint32_t flags = probe->per_mode_valid[cm] ? probe->per_mode_flags[cm] : probe->base_flags;
    vk_resolved_timing_caps tcaps = {
        .id2 = probe->per_mode_valid[cm] ? probe->per_mode_id2[cm] : probe->base_id2,
        .wait2 = probe->per_mode_valid[cm] ? probe->per_mode_wait2[cm] : probe->base_wait2,
        .timing = probe->per_mode_valid[cm] ? probe->per_mode_timing[cm] : probe->base_timing,
        .stages = probe->per_mode_valid[cm] ? probe->per_mode_stages[cm] : probe->base_stages,
    };

    /* VUID-VkSwapchainPresentScalingCreateInfoKHR-scalingBehavior-07771 and image-count rules
     * apply across every mode listed in VkSwapchainPresentModesCreateInfoKHR. */
    uint32_t sw = plan->switchable;
    for (uint32_t m = 0u; m < WUI_TK_VK_MODE_COUNT; m++) {
        if ((sw & WUI_TK_VK_MODE_BIT(m)) == 0u || m == cm || !probe->per_mode_valid[m]) {
            continue;
        }
        const VkSurfaceCapabilitiesKHR *mc = &probe->per_mode_caps[m];
        if (mc->minImageCount > min_img) {
            min_img = mc->minImageCount;
        }
        if (mc->maxImageCount > 0u && (max_img == 0u || mc->maxImageCount < max_img)) {
            max_img = mc->maxImageCount;
        }
        const wui_tk_vk_scaling_caps *ms = &probe->per_mode_scaling[m];
        scaling.supported_scaling &= ms->supported_scaling;
        if (ms->min_width > scaling.min_width) scaling.min_width = ms->min_width;
        if (ms->min_height > scaling.min_height) scaling.min_height = ms->min_height;
        if (ms->max_width < scaling.max_width) scaling.max_width = ms->max_width;
        if (ms->max_height < scaling.max_height) scaling.max_height = ms->max_height;
        flags &= probe->per_mode_flags[m];
        tcaps.id2 = tcaps.id2 && probe->per_mode_id2[m];
        tcaps.wait2 = tcaps.wait2 && probe->per_mode_wait2[m];
        tcaps.timing = tcaps.timing && probe->per_mode_timing[m];
        tcaps.stages &= probe->per_mode_stages[m];
    }

    if (max_img > 0u && min_img > max_img) {
        /* Disjoint image-count bounds across modes prevent sharing one swapchain; fall back to
         * the requested initial mode so ensure_swapchain() does not trigger a rebuild loop. */
        uint32_t fallback = init_unpaced ? plan->unpaced : plan->untargeted;
        if (fallback < WUI_TK_VK_MODE_COUNT) {
            cm = fallback;
        }
        plan->create_mode = cm;
        plan->switchable = WUI_TK_VK_MODE_BIT(cm);
        plan->untargeted = (plan->untargeted == cm) ? cm : WUI_TK_VK_MODE_COUNT;
        plan->targeted = (plan->targeted == cm) ? cm : WUI_TK_VK_MODE_COUNT;
        plan->unpaced = (plan->unpaced == cm) ? cm : WUI_TK_VK_MODE_COUNT;
        base = probe->per_mode_valid[cm] ? probe->per_mode_caps[cm] : probe->base_caps;
        *out_base = base;
        min_img = base.minImageCount;
        max_img = base.maxImageCount;
        scaling = probe->per_mode_valid[cm]
            ? probe->per_mode_scaling[cm]
            : (wui_tk_vk_scaling_caps){0};
        flags = probe->per_mode_valid[cm] ? probe->per_mode_flags[cm] : probe->base_flags;
        tcaps = (vk_resolved_timing_caps){
            .id2 = probe->per_mode_valid[cm] ? probe->per_mode_id2[cm] : probe->base_id2,
            .wait2 = probe->per_mode_valid[cm] ? probe->per_mode_wait2[cm] : probe->base_wait2,
            .timing = probe->per_mode_valid[cm] ? probe->per_mode_timing[cm] : probe->base_timing,
            .stages = probe->per_mode_valid[cm] ? probe->per_mode_stages[cm] : probe->base_stages,
        };
    }

    /* Absolute and relative target caps apply to the targeted mode (FIFO or FIFO_LATEST_READY),
     * not to MAILBOX or IMMEDIATE. */
    uint32_t tm = plan->targeted;
    if (tm < WUI_TK_VK_MODE_COUNT) {
        tcaps.timing_abs = probe->per_mode_valid[tm]
            ? probe->per_mode_timing_abs[tm] : probe->base_timing_abs;
        tcaps.timing_rel = probe->per_mode_valid[tm]
            ? probe->per_mode_timing_rel[tm] : probe->base_timing_rel;
    } else {
        tcaps.timing_abs = false;
        tcaps.timing_rel = false;
    }

    *out_scaling = scaling;
    *out_flags = flags;
    *out_min_images = min_img;
    *out_max_images = max_img;
    *out_timing = tcaps;
}

bool wui_tk_vk_target_ensure_swapchain(wui_tk_gpu_target *target, uint32_t req_w, uint32_t req_h,
                                       bool unpaced, bool transaction) {
    wui_tk_gpu_context *ctx = target->ctx;
    if (!ctx->has_swapchain_ext || !ctx->vk.CreateSwapchainKHR ||
        !ctx->vk.GetPhysicalDeviceSurfaceCapabilitiesKHR) {
        return false;
    }

    wui_tk_vk_target_retire_pass(target);

    if (target->sc.swapchain) {
        uint32_t want_mode = wui_tk_vk_mode_for_present(
            &target->sc.mode_plan, unpaced, false, transaction);
        if (want_mode == WUI_TK_VK_MODE_COUNT) {
            target->needs_rebuild = true;
        }
    }

    VkExtent2D old_extent = target->sc.extent;
    target->sc.scaled = false;
    if (!target->needs_rebuild && target->sc.swapchain) {
        if (target->sc.extent.width == req_w && target->sc.extent.height == req_h) {
            return true;
        }
        if (wui_tk_vk_can_scale_during_resize(
                target->sc.stretch_scaling, &target->sc.scaling_caps, transaction,
                target->sc.extent.width, target->sc.extent.height, req_w, req_h)) {
            target->sc.scaled = true;
            return true;
        }
    }

    VkSurfaceFormatKHR surface_format = target->sc.surface_format;
    if (surface_format.format == VK_FORMAT_UNDEFINED) {
        if (!select_surface_format(target, &surface_format)) {
            return false;
        }
    }

    vk_surface_probe probe;
    if (!probe_surface_mode_caps(target, &probe)) {
        return false;
    }

    wui_tk_vk_mode_plan plan;
    bool init_unpaced = unpaced || transaction;
    wui_tk_vk_plan_modes(&probe.mode_caps, init_unpaced, &plan);

    VkSurfaceCapabilitiesKHR caps;
    wui_tk_vk_scaling_caps scaling_caps;
    uint32_t supported_flags = 0u;
    uint32_t cap_min_images = 0u;
    uint32_t cap_max_images = 0u;
    vk_resolved_timing_caps tcaps = {0};
    intersect_switchable_caps(&probe, init_unpaced, &plan, &caps, &scaling_caps, &supported_flags,
                              &cap_min_images, &cap_max_images, &tcaps);

    uint32_t w = caps.currentExtent.width;
    uint32_t h = caps.currentExtent.height;
    if (w == UINT32_MAX || h == UINT32_MAX) {
        w = req_w;
        h = req_h;
        if (w < caps.minImageExtent.width) w = caps.minImageExtent.width;
        if (w > caps.maxImageExtent.width) w = caps.maxImageExtent.width;
        if (h < caps.minImageExtent.height) h = caps.minImageExtent.height;
        if (h > caps.maxImageExtent.height) h = caps.maxImageExtent.height;
    }
    if (w == 0u || h == 0u) {
        return false;
    }

    if (!target->needs_rebuild && target->sc.swapchain &&
        target->sc.extent.width == w && target->sc.extent.height == h) {
        return true;
    }

    uint32_t min_images = cap_min_images > WUI_TK_VK_DEFAULT_IMAGE_COUNT
        ? cap_min_images : WUI_TK_VK_DEFAULT_IMAGE_COUNT;
    if (cap_max_images > 0u && min_images > cap_max_images) {
        min_images = cap_max_images;
    }

    VkCompositeAlphaFlagBitsKHR alpha_flag = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    bool opaque = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) != 0u;
    if ((target->transparent || !opaque) &&
        (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)) {
        alpha_flag = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    } else if (!opaque) {
        alpha_flag = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
            ? VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR : VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
    }

    bool capture_supported = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0u;
    bool use_stretch = wui_tk_vk_can_use_stretch_scaling(ctx->maint1, &scaling_caps, w, h);
    bool use_deferred = wui_tk_vk_use_deferred_alloc(
        ctx->maint1, probe.has_flags_caps, supported_flags);

    wui_tk_vk_stage_choice stage_choice = {0};
    if (ctx->timing && tcaps.timing) {
        wui_tk_vk_select_present_stages(tcaps.stages, &stage_choice);
    }
    bool use_id2 = ctx->present_id2 && tcaps.id2 &&
                   (!probe.has_flags_caps ||
                    (supported_flags & VK_SWAPCHAIN_CREATE_PRESENT_ID_2_BIT_KHR) != 0u);
    bool use_wait2 = use_id2 && ctx->present_wait2 && tcaps.wait2 &&
                     (!probe.has_flags_caps ||
                      (supported_flags & VK_SWAPCHAIN_CREATE_PRESENT_WAIT_2_BIT_KHR) != 0u);
    bool use_timing = use_id2 && ctx->timing && tcaps.timing &&
                      stage_choice.display_stage != 0u &&
                      (!probe.has_flags_caps ||
                       (supported_flags & VK_SWAPCHAIN_CREATE_PRESENT_TIMING_BIT_EXT) != 0u);

    /* Guarantee a free slot in the retire list before calling vkCreateSwapchainKHR, which
     * retires oldSwapchain even if creation fails. */
    if (ctx->maint1 && target->sc.swapchain && target->retire_count >= WUI_TK_VK_RETIRE_MAX) {
        evict_oldest_retired(target);
    }

    VkPresentModeKHR switchable_modes[WUI_TK_VK_MODE_COUNT];
    uint32_t switchable_count = 0u;
    VkSwapchainPresentModesCreateInfoKHR modes_ci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODES_CREATE_INFO_KHR,
    };
    VkSwapchainPresentScalingCreateInfoKHR scaling_ci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_SCALING_CREATE_INFO_KHR,
        .scalingBehavior = VK_PRESENT_SCALING_STRETCH_BIT_KHR,
        .presentGravityX = 0u,
        .presentGravityY = 0u,
    };

    VkSwapchainCreateFlagsKHR sc_flags = 0u;
    if (use_deferred) {
        sc_flags |= VK_SWAPCHAIN_CREATE_DEFERRED_MEMORY_ALLOCATION_BIT_KHR;
    }
    if (use_id2) {
        sc_flags |= VK_SWAPCHAIN_CREATE_PRESENT_ID_2_BIT_KHR;
    }
    if (use_wait2) {
        sc_flags |= VK_SWAPCHAIN_CREATE_PRESENT_WAIT_2_BIT_KHR;
    }
    if (use_timing) {
        sc_flags |= VK_SWAPCHAIN_CREATE_PRESENT_TIMING_BIT_EXT;
    }

    VkSwapchainKHR old_swapchain = target->sc.swapchain;
    VkSwapchainCreateInfoKHR scinfo = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .flags = sc_flags,
        .surface = target->surface,
        .minImageCount = min_images,
        .imageFormat = surface_format.format,
        .imageColorSpace = surface_format.colorSpace,
        .imageExtent = { w, h },
        .imageArrayLayers = 1u,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                      (capture_supported ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u),
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
            : caps.currentTransform,
        .compositeAlpha = alpha_flag,
        .presentMode = wui_tk_vk_mode_to_vk(plan.create_mode),
        /* An acquired image keeps its last frame only in a swapchain that is not clipped. Grid
         * surfaces redraw just the damage of that image. */
        .clipped = VK_FALSE,
        .oldSwapchain = old_swapchain,
    };

    if (ctx->maint1) {
        for (uint32_t m = 0u; m < WUI_TK_VK_MODE_COUNT; m++) {
            if ((plan.switchable & WUI_TK_VK_MODE_BIT(m)) != 0u) {
                switchable_modes[switchable_count++] = wui_tk_vk_mode_to_vk(m);
            }
        }
        if (switchable_count == 0u) {
            switchable_modes[switchable_count++] = scinfo.presentMode;
        }
        modes_ci.presentModeCount = switchable_count;
        modes_ci.pPresentModes = switchable_modes;
        scinfo.pNext = &modes_ci;
        if (use_stretch) {
            modes_ci.pNext = &scaling_ci;
        }
    }

    /* Exclude vkGetPastPresentationTimingEXT on oldSwapchain while vkCreateSwapchainKHR runs
     * (§4.12.5), without waiting for an active vkWaitForPresent2KHR slice to finish. */
    VkSwapchainKHR next_sc = VK_NULL_HANDLE;
    wui_tk_vk_swapchain sync_destroy = {0};
    wui_tk_vk_timing_lock_collect(target);
    if (old_swapchain != VK_NULL_HANDLE) {
        wui_tk_vk_timing_collect_chain_locked(target, &target->sc, false, wui_tk_time_now_ns());
        wui_tk_vk_timing_detach_chain_locked(target, target->sc.generation);
    }
    VkResult create_vr = ctx->vk.CreateSwapchainKHR(ctx->device, &scinfo, NULL, &next_sc);
    if (old_swapchain != VK_NULL_HANDLE) {
        /* Calling vkCreateSwapchainKHR with a non-NULL oldSwapchain retires oldSwapchain even
         * when creation fails, so move it out of target->sc before releasing collect_lock. */
        retire_active_swapchain_locked(target, &sync_destroy);
    }
    wui_tk_vk_timing_unlock_collect(target);

    if (sync_destroy.swapchain) {
        wui_tk_vk_timing_wait_busy_chain_clear(target, sync_destroy.generation);
        wait_swapchain_idle(ctx, &sync_destroy);
        destroy_swapchain_bundle(ctx, &sync_destroy);
    }
    if (!wui_tk_vk_check(ctx, target, create_vr)) {
        target->needs_rebuild = true;
        return false;
    }

    wui_tk_vk_swapchain next = {0};
    next.swapchain = next_sc;
    next.surface_format = surface_format;
    next.extent = (VkExtent2D){ w, h };
    next.mode_plan = plan;
    next.current_mode = plan.create_mode;
    next.scaling_caps = scaling_caps;
    next.stretch_scaling = use_stretch;
    next.deferred_alloc = use_deferred;
    next.uses_maint1 = ctx->maint1;
    next.capture_supported = capture_supported;
    next.uses_present_id2 = use_id2;
    next.uses_present_wait2 = use_wait2;
    next.uses_timing = use_timing;
    next.timing_estimated = stage_choice.estimated;
    next.timing_abs = use_timing && ctx->timing_abs && tcaps.timing_abs;
    next.timing_rel = use_timing && ctx->timing_rel && tcaps.timing_rel;
    next.display_stage = stage_choice.display_stage;
    next.query_stages = stage_choice.query_stages;

    uint32_t count = WUI_TK_VK_SWAPCHAIN_IMAGES_MAX;
    if (ctx->vk.GetSwapchainImagesKHR(ctx->device, next_sc, &count, next.images) != VK_SUCCESS ||
        count == 0u || count > WUI_TK_VK_SWAPCHAIN_IMAGES_MAX) {
        destroy_swapchain_bundle(ctx, &next);
        target->needs_rebuild = true;
        return false;
    }
    next.image_count = count;

    if (!use_deferred) {
        for (uint32_t i = 0u; i < count; i++) {
            VkImageViewCreateInfo vinfo = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image = next.images[i],
                .viewType = VK_IMAGE_VIEW_TYPE_2D,
                .format = next.surface_format.format,
                .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
            };
            if (ctx->vk.CreateImageView(ctx->device, &vinfo, NULL, &next.views[i]) != VK_SUCCESS) {
                destroy_swapchain_bundle(ctx, &next);
                target->needs_rebuild = true;
                return false;
            }
            next.views_ready |= (1u << i);
        }
    }

    uint32_t pslot_count = ctx->maint1 ? (count + 2u) : count;
    if (pslot_count > WUI_TK_VK_PRESENT_SLOTS_MAX) {
        pslot_count = WUI_TK_VK_PRESENT_SLOTS_MAX;
    }
    VkSemaphoreCreateInfo sinfo = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    VkFenceCreateInfo finfo = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    next.present_count = pslot_count;
    for (uint32_t i = 0u; i < pslot_count; i++) {
        if (ctx->vk.CreateSemaphore(ctx->device, &sinfo, NULL,
                                    &next.present_slots[i].render_done) != VK_SUCCESS) {
            destroy_swapchain_bundle(ctx, &next);
            target->needs_rebuild = true;
            return false;
        }
        if (ctx->maint1) {
            if (ctx->vk.CreateFence(ctx->device, &finfo, NULL,
                                    &next.present_slots[i].fence) != VK_SUCCESS) {
                destroy_swapchain_bundle(ctx, &next);
                target->needs_rebuild = true;
                return false;
            }
        }
        next.present_slots[i].state = WUI_TK_VK_PSLOT_FREE;
    }

    uint32_t acq_count = count + (ctx->maint1 ? 2u : 1u);
    if (acq_count > WUI_TK_VK_ACQUIRE_SEMS_MAX) {
        acq_count = WUI_TK_VK_ACQUIRE_SEMS_MAX;
    }
    next.acquire_count = acq_count;
    for (uint32_t i = 0u; i < acq_count; i++) {
        if (ctx->vk.CreateSemaphore(ctx->device, &sinfo, NULL, &next.acquire_sems[i]) != VK_SUCCESS) {
            destroy_swapchain_bundle(ctx, &next);
            target->needs_rebuild = true;
            return false;
        }
    }

    if (next.uses_timing) {
        wui_tk_vk_timing_setup_swapchain(target, &next);
    }

    wui_tk_vk_timing_lock_collect(target);
    next.generation = ++target->next_chain_gen;
    target->sc = next;
    atomic_store_explicit(&target->timing.active_outstanding_timed, 0u, memory_order_release);
    atomic_store_explicit(&target->timing.active_chain_aborted_atomic, false, memory_order_release);
    atomic_store_explicit(&target->timing.timing_props_dirty, false, memory_order_release);
    atomic_store_explicit(&target->timing.time_domains_dirty, false, memory_order_release);
    wui_tk_vk_cal_snapshot inv = { .valid = false };
    wui_tk_vk_cal_publish(&target->timing.cal_seqlock, &inv);
    wui_tk_vk_timing_unlock_collect(target);

    target->needs_rebuild = false;
    target->surface_lost = false;
    if (target->sc.extent.width != old_extent.width ||
        target->sc.extent.height != old_extent.height) {
        target->suboptimal_ns = 0u;
    }
    return true;
}

wui_tk_gpu_target *wui_tk_gpu_target_create(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_target_desc *desc) {
    if (!ctx || !desc || !desc->vk_surface || !ctx->has_swapchain_ext) {
        return NULL;
    }
    VkSurfaceKHR surf = (VkSurfaceKHR)desc->vk_surface;
    if (ctx->vk.GetPhysicalDeviceSurfaceSupportKHR) {
        VkBool32 supported = VK_FALSE;
        if (ctx->vk.GetPhysicalDeviceSurfaceSupportKHR(
                ctx->physical_device, ctx->graphics_queue_family, surf, &supported) != VK_SUCCESS ||
            !supported) {
            return NULL;
        }
    }

    wui_tk_gpu_target *target = (wui_tk_gpu_target *)calloc(1u, sizeof(*target));
    if (!target) {
        return NULL;
    }
    target->ctx = ctx;
    target->surface = surf;
    target->owns_surface = desc->owns_vk_surface;
    target->allow_tearing = desc->allow_tearing;
    target->transparent = desc->transparent;
    target->present_hook = desc->present;
    target->req_width = desc->width;
    target->req_height = desc->height;
    target->needs_rebuild = true;

    if (!wui_tk_vk_timing_init(target)) {
        free(target);
        return NULL;
    }

    if (desc->width > 0u && desc->height > 0u) {
        if (!wui_tk_vk_target_ensure_swapchain(target, desc->width, desc->height,
                                               desc->allow_tearing, false)) {
            wui_tk_gpu_target_destroy(target);
            return NULL;
        }
    }
    return target;
}

void wui_tk_gpu_target_destroy(wui_tk_gpu_target *target) {
    if (!target) {
        return;
    }
    /* Join the waiter thread and flush all pending timing reports before waiting on fences
     * or destroying any swapchain or VkSurfaceKHR. */
    wui_tk_vk_timing_stop_and_flush(target);

    wui_tk_gpu_context *ctx = target->ctx;
    if (ctx && ctx->device) {
        wui_tk_vk_target_destroy_swapchain(target);
        if (target->last_serial > 0u) {
            if (!wui_tk_gpu_wait_serial(ctx, target->last_serial, WUI_TK_VK_FENCE_TIMEOUT_NS)) {
                fprintf(stderr,
                        "wui_tk vulkan: target timeline wait timed out during destroy; "
                        "falling back to device idle\n");
                if (ctx->vk.DeviceWaitIdle) {
                    (void)ctx->vk.DeviceWaitIdle(ctx->device);
                }
            }
        }
        wui_tk_vk_buffer_destroy(ctx, &target->capture_readback);
    }
    if (ctx && ctx->instance && target->owns_surface && target->surface &&
        ctx->vk.DestroySurfaceKHR) {
        ctx->vk.DestroySurfaceKHR(ctx->instance, target->surface, NULL);
    }
    wui_tk_vk_timing_destroy(target);
    free(target);
}

wui_tk_status wui_tk_gpu_target_resize(
    wui_tk_gpu_target *target, uint32_t width, uint32_t height) {
    if (!target) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    target->req_width = width;
    target->req_height = height;
    target->needs_rebuild = true;
    return WUI_TK_OK;
}

void wui_tk_gpu_target_extent(
    const wui_tk_gpu_target *target, uint32_t *out_width, uint32_t *out_height) {
    if (out_width) {
        *out_width = target
            ? (target->sc.extent.width > 0u ? target->sc.extent.width : target->req_width)
            : 0u;
    }
    if (out_height) {
        *out_height = target
            ? (target->sc.extent.height > 0u ? target->sc.extent.height : target->req_height)
            : 0u;
    }
}

bool wui_tk_gpu_surface_supports_mailbox(const wui_tk_gpu_context *ctx, void *vk_surface) {
    if (!ctx || !vk_surface || !ctx->vk.GetPhysicalDeviceSurfacePresentModesKHR) {
        return false;
    }
    VkSurfaceKHR surf = (VkSurfaceKHR)vk_surface;
    uint32_t count = 0u;
    if (ctx->vk.GetPhysicalDeviceSurfacePresentModesKHR(
            ctx->physical_device, surf, &count, NULL) != VK_SUCCESS ||
        count == 0u) {
        return false;
    }
    VkPresentModeKHR stack_modes[16];
    VkPresentModeKHR *modes = stack_modes;
    if (count > 16u) {
        modes = (VkPresentModeKHR *)calloc(count, sizeof(*modes));
        if (!modes) {
            return false;
        }
    }
    bool has_mailbox = false;
    if (ctx->vk.GetPhysicalDeviceSurfacePresentModesKHR(
            ctx->physical_device, surf, &count, modes) == VK_SUCCESS) {
        for (uint32_t i = 0u; i < count; i++) {
            if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) {
                has_mailbox = true;
                break;
            }
        }
    }
    if (modes != stack_modes) {
        free(modes);
    }
    return has_mailbox;
}
