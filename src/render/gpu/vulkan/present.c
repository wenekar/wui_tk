/* Vulkan swapchain image acquisition, present-fence slot management, abandon, and present. */

#include "render/gpu/vulkan/internal.h"

#include <stdio.h>

static void bump_target_serial(wui_tk_gpu_target *target, uint64_t serial) {
    if (serial > target->sc.last_serial) {
        target->sc.last_serial = serial;
    }
    if (serial > target->last_serial) {
        target->last_serial = serial;
    }
}

static bool wait_earliest_deferred_release(wui_tk_gpu_target *target, uint64_t wait_ns) {
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain *sc = &target->sc;
    uint64_t min_serial = 0u;
    for (uint32_t i = 0u; i < sc->image_count && i < WUI_TK_VK_SWAPCHAIN_IMAGES_MAX; i++) {
        if ((sc->deferred_release_mask & (1u << i)) != 0u) {
            uint64_t s = sc->deferred_release_serial[i];
            if (min_serial == 0u || s < min_serial) {
                min_serial = s;
            }
        }
    }
    if (min_serial == 0u) {
        return false;
    }
    uint64_t bounded = wait_ns > WUI_TK_VK_FENCE_TIMEOUT_NS ? WUI_TK_VK_FENCE_TIMEOUT_NS : wait_ns;
    if (!wui_tk_gpu_wait_serial(ctx, min_serial, bounded)) {
        return false;
    }
    uint64_t completed = wui_tk_gpu_completed_serial(ctx);
    if (completed < min_serial) {
        completed = min_serial;
    }
    return wui_tk_vk_swapchain_flush_deferred_releases(target, completed);
}

static bool acquire_sem_slot(wui_tk_gpu_target *target, uint64_t wait_ns, uint32_t *out_idx) {
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain *sc = &target->sc;
    if (sc->acquire_count == 0u) {
        return false;
    }

    uint64_t completed = 0u;
    bool have_completed = false;
    uint32_t best_wait_idx = UINT32_MAX;
    uint64_t best_wait_serial = UINT64_MAX;

    for (uint32_t step = 0u; step < sc->acquire_count; step++) {
        uint32_t idx = (sc->acquire_cursor + step) % sc->acquire_count;
        if (sc->acquire_in_flight[idx]) {
            continue;
        }
        uint64_t gate = sc->acquire_gate_serial[idx];
        if (gate == 0u) {
            sc->acquire_cursor = (idx + 1u) % sc->acquire_count;
            *out_idx = idx;
            return true;
        }
        if (!have_completed) {
            completed = wui_tk_gpu_completed_serial(ctx);
            have_completed = true;
        }
        if (completed >= gate) {
            sc->acquire_gate_serial[idx] = 0u;
            sc->acquire_cursor = (idx + 1u) % sc->acquire_count;
            *out_idx = idx;
            return true;
        }
        if (gate < best_wait_serial) {
            best_wait_serial = gate;
            best_wait_idx = idx;
        }
    }

    if (best_wait_idx == UINT32_MAX) {
        return false;
    }
    uint64_t bounded = wait_ns > WUI_TK_VK_FENCE_TIMEOUT_NS ? WUI_TK_VK_FENCE_TIMEOUT_NS : wait_ns;
    if (bounded == 0u || !wui_tk_gpu_wait_serial(ctx, best_wait_serial, bounded)) {
        return false;
    }
    sc->acquire_gate_serial[best_wait_idx] = 0u;
    sc->acquire_cursor = (best_wait_idx + 1u) % sc->acquire_count;
    *out_idx = best_wait_idx;
    return true;
}

bool wui_tk_vk_acquire_image(wui_tk_gpu_target *target, uint64_t wait_ns,
                             uint32_t *out_image_index, uint32_t *out_acq_idx, VkResult *out_vr) {
    if (out_vr) {
        *out_vr = VK_ERROR_UNKNOWN;
    }
    if (!target || !target->ctx || !target->sc.swapchain || !out_image_index || !out_acq_idx) {
        return false;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain *sc = &target->sc;

    /* Flush completed deferred releases first. While any deferred release remains pending,
     * probe non-blockingly so vkAcquireNextImageKHR does not deadlock when the presentation
     * engine owns every other image and this target still owns the deferred image. */
    if (sc->deferred_release_mask != 0u) {
        (void)wui_tk_vk_swapchain_flush_deferred_releases(
            target, wui_tk_gpu_completed_serial(ctx));
    }

    uint32_t acq_idx = 0u;
    if (!acquire_sem_slot(target, wait_ns, &acq_idx)) {
        if (out_vr) {
            *out_vr = VK_TIMEOUT;
        }
        return false;
    }

    VkSemaphore acq_sem = sc->acquire_sems[acq_idx];
    uint32_t image_index = 0u;
    VkResult vr;
    if (sc->deferred_release_mask != 0u) {
        vr = ctx->vk.AcquireNextImageKHR(
            ctx->device, sc->swapchain, 0u, acq_sem, VK_NULL_HANDLE, &image_index);
        while ((vr == VK_TIMEOUT || vr == VK_NOT_READY) && sc->deferred_release_mask != 0u) {
            uint32_t before_mask = sc->deferred_release_mask;
            if (!wait_earliest_deferred_release(target, wait_ns) ||
                sc->deferred_release_mask == before_mask) {
                break;
            }
            uint64_t next_wait = (sc->deferred_release_mask == 0u) ? wait_ns : 0u;
            vr = ctx->vk.AcquireNextImageKHR(
                ctx->device, sc->swapchain, next_wait, acq_sem, VK_NULL_HANDLE, &image_index);
        }
    } else {
        vr = ctx->vk.AcquireNextImageKHR(
            ctx->device, sc->swapchain, wait_ns, acq_sem, VK_NULL_HANDLE, &image_index);
    }

    if (out_vr) {
        *out_vr = vr;
    }
    if (vr == VK_SUCCESS || vr == VK_SUBOPTIMAL_KHR) {
        sc->acquire_in_flight[acq_idx] = true;
        if (image_index >= sc->image_count || image_index >= WUI_TK_VK_SWAPCHAIN_IMAGES_MAX) {
            wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
            return false;
        }
        if (vr == VK_SUBOPTIMAL_KHR) {
            /* A suboptimal acquire still acquires the image and gives acq_sem a pending signal;
             * render and present this image, and make the next call rebuild the swapchain. */
            target->needs_rebuild = true;
        }
        if (!wui_tk_vk_swapchain_ensure_view(target, image_index)) {
            wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
            if (out_vr) {
                *out_vr = VK_ERROR_OUT_OF_HOST_MEMORY;
            }
            return false;
        }
        *out_image_index = image_index;
        *out_acq_idx = acq_idx;
        return true;
    }
    if (vr == VK_ERROR_OUT_OF_DATE_KHR) {
        target->needs_rebuild = true;
    }
    return false;
}

bool wui_tk_vk_acquire_present_slot(wui_tk_gpu_target *target, uint32_t image_index,
                                    uint32_t *out_pslot_idx) {
    if (!target || !target->ctx || !out_pslot_idx) {
        return false;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain *sc = &target->sc;
    if (!sc->uses_maint1) {
        if (image_index >= sc->present_count) {
            return false;
        }
        *out_pslot_idx = image_index;
        return true;
    }
    if (sc->present_count == 0u) {
        return false;
    }

    uint64_t completed = 0u;
    bool have_completed = false;
    uint32_t oldest_busy = UINT32_MAX;
    uint64_t oldest_serial = UINT64_MAX;

    for (uint32_t step = 0u; step < sc->present_count; step++) {
        uint32_t idx = (sc->present_cursor + step) % sc->present_count;
        wui_tk_vk_present_slot *slot = &sc->present_slots[idx];
        if (slot->state == WUI_TK_VK_PSLOT_FREE) {
            sc->present_cursor = (idx + 1u) % sc->present_count;
            *out_pslot_idx = idx;
            return true;
        }
        if (slot->state == WUI_TK_VK_PSLOT_SERIAL) {
            if (!have_completed) {
                completed = wui_tk_gpu_completed_serial(ctx);
                have_completed = true;
            }
            if (completed >= slot->gate_serial) {
                slot->state = WUI_TK_VK_PSLOT_FREE;
                slot->gate_serial = 0u;
                sc->present_cursor = (idx + 1u) % sc->present_count;
                *out_pslot_idx = idx;
                return true;
            }
            if (oldest_busy == UINT32_MAX || slot->gate_serial < oldest_serial) {
                oldest_serial = slot->gate_serial;
                oldest_busy = idx;
            }
        } else if (slot->state == WUI_TK_VK_PSLOT_PRESENTED) {
            VkResult vr = ctx->vk.GetFenceStatus(ctx->device, slot->fence);
            if (vr == VK_SUCCESS) {
                if (ctx->vk.ResetFences(ctx->device, 1u, &slot->fence) != VK_SUCCESS) {
                    slot->state = WUI_TK_VK_PSLOT_UNUSABLE;
                    target->needs_rebuild = true;
                    return false;
                }
                slot->state = WUI_TK_VK_PSLOT_FREE;
                slot->gate_serial = 0u;
                sc->present_cursor = (idx + 1u) % sc->present_count;
                *out_pslot_idx = idx;
                return true;
            }
            if (vr == VK_ERROR_DEVICE_LOST) {
                ctx->device_lost = true;
                target->needs_rebuild = true;
                return false;
            }
            if (oldest_busy == UINT32_MAX || slot->gate_serial < oldest_serial) {
                oldest_serial = slot->gate_serial;
                oldest_busy = idx;
            }
        }
    }

    if (oldest_busy == UINT32_MAX) {
        target->needs_rebuild = true;
        return false;
    }

    wui_tk_vk_present_slot *slot = &sc->present_slots[oldest_busy];
    if (slot->state == WUI_TK_VK_PSLOT_SERIAL) {
        if (!wui_tk_gpu_wait_serial(ctx, slot->gate_serial, WUI_TK_VK_FENCE_TIMEOUT_NS)) {
            fprintf(stderr, "wui_tk vulkan: timed out waiting on present slot serial\n");
            ctx->device_lost = true;
            target->needs_rebuild = true;
            return false;
        }
        slot->state = WUI_TK_VK_PSLOT_FREE;
        slot->gate_serial = 0u;
        sc->present_cursor = (oldest_busy + 1u) % sc->present_count;
        *out_pslot_idx = oldest_busy;
        return true;
    }

    VkResult vr = ctx->vk.WaitForFences(
        ctx->device, 1u, &slot->fence, VK_TRUE, WUI_TK_VK_FENCE_TIMEOUT_NS);
    if (vr != VK_SUCCESS) {
        fprintf(stderr, "wui_tk vulkan: present fence slot wait failed (%d)\n", (int)vr);
        ctx->device_lost = true;
        target->needs_rebuild = true;
        return false;
    }
    if (ctx->vk.ResetFences(ctx->device, 1u, &slot->fence) != VK_SUCCESS) {
        slot->state = WUI_TK_VK_PSLOT_UNUSABLE;
        target->needs_rebuild = true;
        return false;
    }
    slot->state = WUI_TK_VK_PSLOT_FREE;
    slot->gate_serial = 0u;
    sc->present_cursor = (oldest_busy + 1u) % sc->present_count;
    *out_pslot_idx = oldest_busy;
    return true;
}

void wui_tk_vk_mark_acquire_consumed(wui_tk_gpu_target *target, uint32_t acq_idx, uint64_t serial) {
    if (!target) {
        return;
    }
    wui_tk_vk_swapchain *sc = &target->sc;
    if (acq_idx < sc->acquire_count && acq_idx < WUI_TK_VK_ACQUIRE_SEMS_MAX) {
        sc->acquire_in_flight[acq_idx] = false;
        sc->acquire_gate_serial[acq_idx] = serial;
    }
    bump_target_serial(target, serial);
}

static bool submit_empty_consume(wui_tk_gpu_context *ctx, VkSemaphore wait_sem,
                                 uint64_t *out_serial) {
    uint64_t serial = ctx->next_serial++;
    VkSemaphoreSubmitInfo wait = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = wait_sem,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    VkSemaphoreSubmitInfo sig = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = ctx->frame_semaphore,
        .value = serial,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    VkSubmitInfo2 sinfo = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = 1u,
        .pWaitSemaphoreInfos = &wait,
        .signalSemaphoreInfoCount = 1u,
        .pSignalSemaphoreInfos = &sig,
    };
    VkResult vr = ctx->vk.QueueSubmit2(ctx->graphics_queue, 1u, &sinfo, VK_NULL_HANDLE);
    if (vr != VK_SUCCESS) {
        if (vr == VK_ERROR_DEVICE_LOST) {
            ctx->device_lost = true;
        }
        return false;
    }
    ctx->submitted_serial = serial;
    *out_serial = serial;
    return true;
}

void wui_tk_vk_abandon_image(wui_tk_gpu_target *target, uint32_t image_index,
                             uint32_t acq_idx, uint64_t used_serial) {
    if (!target || !target->ctx || !target->sc.swapchain) {
        return;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain *sc = &target->sc;

    if (used_serial == 0u) {
        if (acq_idx < sc->acquire_count && sc->acquire_in_flight[acq_idx]) {
            uint64_t serial = 0u;
            if (!submit_empty_consume(ctx, sc->acquire_sems[acq_idx], &serial)) {
                target->needs_rebuild = true;
                return;
            }
            wui_tk_vk_mark_acquire_consumed(target, acq_idx, serial);
        }
        if (sc->uses_maint1 && ctx->vk.ReleaseSwapchainImagesKHR &&
            image_index < sc->image_count && image_index < WUI_TK_VK_SWAPCHAIN_IMAGES_MAX) {
            VkReleaseSwapchainImagesInfoKHR rel = {
                .sType = VK_STRUCTURE_TYPE_RELEASE_SWAPCHAIN_IMAGES_INFO_KHR,
                .swapchain = sc->swapchain,
                .imageIndexCount = 1u,
                .pImageIndices = &image_index,
            };
            if (ctx->vk.ReleaseSwapchainImagesKHR(ctx->device, &rel) != VK_SUCCESS) {
                target->needs_rebuild = true;
            }
        } else {
            target->needs_rebuild = true;
        }
        return;
    }

    bump_target_serial(target, used_serial);
    if (sc->uses_maint1 && ctx->vk.ReleaseSwapchainImagesKHR &&
        image_index < sc->image_count && image_index < WUI_TK_VK_SWAPCHAIN_IMAGES_MAX) {
        /* VUID-VkReleaseSwapchainImagesInfoKHR-pImageIndices-07786 requires all GPU uses of the
         * image to finish before release; the next retire pass releases it once used_serial
         * completes. */
        sc->deferred_release_serial[image_index] = used_serial;
        sc->deferred_release_mask |= (1u << image_index);
    } else {
        target->needs_rebuild = true;
    }
}

void wui_tk_vk_abandon_submitted_image(wui_tk_gpu_target *target, uint32_t image_index,
                                       uint32_t pslot_idx, uint64_t used_serial) {
    if (!target || !target->ctx || !target->sc.swapchain) {
        return;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain *sc = &target->sc;

    if (!sc->uses_maint1 || !ctx->vk.ReleaseSwapchainImagesKHR ||
        pslot_idx >= sc->present_count || image_index >= sc->image_count ||
        image_index >= WUI_TK_VK_SWAPCHAIN_IMAGES_MAX) {
        target->needs_rebuild = true;
        return;
    }

    /* The render submit already consumed acq_sem and left a pending signal on render_done.
     * Consume only render_done with an empty submit and defer image release until that serial
     * completes so both the image and semaphore become reusable without rebuilding. */
    wui_tk_vk_present_slot *slot = &sc->present_slots[pslot_idx];
    uint64_t consume_serial = 0u;
    if (!submit_empty_consume(ctx, slot->render_done, &consume_serial)) {
        slot->state = WUI_TK_VK_PSLOT_UNUSABLE;
        target->needs_rebuild = true;
        return;
    }
    uint64_t release_serial = consume_serial > used_serial ? consume_serial : used_serial;
    bump_target_serial(target, release_serial);
    slot->gate_serial = consume_serial;
    slot->state = WUI_TK_VK_PSLOT_SERIAL;
    sc->deferred_release_serial[image_index] = release_serial;
    sc->deferred_release_mask |= (1u << image_index);
}

enum wui_tk_vk_present_status wui_tk_vk_present(wui_tk_gpu_target *target, uint32_t image_index,
                                                uint32_t pslot_idx, uint64_t submit_serial,
                                                bool unpaced, bool transaction) {
    if (!target || !target->ctx || !target->sc.swapchain ||
        pslot_idx >= target->sc.present_count) {
        return WUI_TK_VK_PRESENT_NOT_SHOWN;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain *sc = &target->sc;
    wui_tk_vk_present_slot *slot = &sc->present_slots[pslot_idx];

    uint32_t want_mode = sc->current_mode;
    VkPresentModeKHR vk_mode = wui_tk_vk_mode_to_vk(want_mode);
    VkSwapchainPresentModeInfoKHR mode_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_KHR,
        .swapchainCount = 1u,
        .pPresentModes = &vk_mode,
    };
    VkSwapchainPresentFenceInfoKHR fence_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR,
        .pNext = &mode_info,
        .swapchainCount = 1u,
        .pFences = &slot->fence,
    };
    VkPresentInfoKHR pinfo = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1u,
        .pWaitSemaphores = &slot->render_done,
        .swapchainCount = 1u,
        .pSwapchains = &sc->swapchain,
        .pImageIndices = &image_index,
    };

    if (sc->uses_maint1) {
        uint32_t planned = wui_tk_vk_mode_for_present(
            &sc->mode_plan, unpaced, false, transaction);
        if (planned < WUI_TK_VK_MODE_COUNT) {
            want_mode = planned;
            vk_mode = wui_tk_vk_mode_to_vk(want_mode);
        }
        pinfo.pNext = &fence_info;
    }

    VkResult pres = ctx->vk.QueuePresentKHR(ctx->graphics_queue, &pinfo);
    if (pres == VK_SUCCESS) {
        if (sc->uses_maint1) {
            slot->state = WUI_TK_VK_PSLOT_PRESENTED;
            slot->gate_serial = submit_serial;
            sc->current_mode = want_mode;
        }
        return WUI_TK_VK_PRESENT_SHOWN;
    }
    if (pres == VK_SUBOPTIMAL_KHR) {
        if (sc->uses_maint1) {
            slot->state = WUI_TK_VK_PSLOT_PRESENTED;
            slot->gate_serial = submit_serial;
            sc->current_mode = want_mode;
        }
        target->needs_rebuild = true;
        return WUI_TK_VK_PRESENT_SHOWN;
    }
    if (pres == VK_ERROR_OUT_OF_HOST_MEMORY || pres == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
        /* An enqueue failure leaves the frame with its image acquired and a pending signal on
         * render_sem, while the present fence stays unsignaled. With maintenance1, reset the
         * fence, consume render_sem via an empty submit, and release the image once that serial
         * completes; without maintenance1, setting needs_rebuild makes the next call rebuild
         * the swapchain. */
        if (sc->uses_maint1) {
            (void)ctx->vk.ResetFences(ctx->device, 1u, &slot->fence);
            wui_tk_vk_abandon_submitted_image(target, image_index, pslot_idx, submit_serial);
        } else {
            target->needs_rebuild = true;
        }
        return WUI_TK_VK_PRESENT_NOT_SHOWN;
    }

    /* OUT_OF_DATE, SURFACE_LOST, and other post-enqueue rejections consume render_sem and
     * signal the present fence without showing the image; setting needs_rebuild makes the next
     * call rebuild the swapchain. */
    if (sc->uses_maint1) {
        slot->state = WUI_TK_VK_PSLOT_PRESENTED;
        slot->gate_serial = submit_serial;
    }
    target->needs_rebuild = true;
    return WUI_TK_VK_PRESENT_NOT_SHOWN;
}
