/* Vulkan swapchain image acquisition, present-fence slot management, abandon, and present. */

#include "base/spi/session.h"
#include "render/gpu/vulkan/internal.h"

#include <stdio.h>

/* A surface can report VK_SUBOPTIMAL_KHR for every swapchain it takes. One rebuild in this time
 * still follows a real change, such as a move to another monitor. */
#define SUBOPTIMAL_REBUILD_NS UINT64_C(1000000000)

bool wui_tk_vk_check(wui_tk_gpu_context *ctx, wui_tk_gpu_target *target, VkResult vr) {
    switch (vr) {
    case VK_SUCCESS:
        return true;
    case VK_ERROR_DEVICE_LOST:
        atomic_store_explicit(&ctx->device_lost, true, memory_order_release);
        break;
    case VK_ERROR_SURFACE_LOST_KHR:
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR:
    case VK_ERROR_INITIALIZATION_FAILED:
        /* Drivers also report a window that takes no swapchain with the last two codes. Another
         * attempt needs a new VkSurfaceKHR in each case. */
        if (target) {
            target->surface_lost = true;
        }
        break;
    default:
        break;
    }
    return false;
}

bool wui_tk_vk_queue_submit(wui_tk_gpu_context *ctx, const VkSubmitInfo2 *info) {
    return wui_tk_vk_check(
        ctx, NULL, ctx->vk.QueueSubmit2(ctx->graphics_queue, 1u, info, VK_NULL_HANDLE));
}

static void note_suboptimal(wui_tk_gpu_target *target) {
    uint64_t now = wui_tk_time_now_ns();
    if (!target->suboptimal_ns || now - target->suboptimal_ns >= SUBOPTIMAL_REBUILD_NS) {
        target->suboptimal_ns = now;
        target->needs_rebuild = true;
    }
}

static void bump_target_serial(wui_tk_gpu_target *target, uint64_t serial) {
    if (serial > target->sc.last_serial) {
        target->sc.last_serial = serial;
    }
    if (serial > target->last_serial) {
        target->last_serial = serial;
    }
}

static void note_completed(uint64_t *observed_completed, uint64_t value) {
    if (observed_completed && value > *observed_completed) {
        *observed_completed = value;
    }
}

static bool wait_earliest_deferred_release(
    wui_tk_gpu_target *target, uint64_t wait_ns, uint64_t *observed_completed) {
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
    note_completed(observed_completed, completed);
    return wui_tk_vk_swapchain_flush_deferred_releases(target, completed);
}

static bool acquire_sem_slot(wui_tk_gpu_target *target, uint64_t wait_ns,
                             uint64_t *observed_completed, uint32_t *out_idx) {
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain *sc = &target->sc;
    if (sc->acquire_count == 0u) {
        return false;
    }

    uint64_t cached = observed_completed ? *observed_completed : 0u;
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
        if (cached >= gate) {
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
    uint64_t completed = wui_tk_gpu_completed_serial(ctx);
    note_completed(observed_completed, completed);
    if (completed >= best_wait_serial) {
        sc->acquire_gate_serial[best_wait_idx] = 0u;
        sc->acquire_cursor = (best_wait_idx + 1u) % sc->acquire_count;
        *out_idx = best_wait_idx;
        return true;
    }
    uint64_t bounded = wait_ns > WUI_TK_VK_FENCE_TIMEOUT_NS ? WUI_TK_VK_FENCE_TIMEOUT_NS : wait_ns;
    if (bounded == 0u || !wui_tk_gpu_wait_serial(ctx, best_wait_serial, bounded)) {
        return false;
    }
    note_completed(observed_completed, best_wait_serial);
    sc->acquire_gate_serial[best_wait_idx] = 0u;
    sc->acquire_cursor = (best_wait_idx + 1u) % sc->acquire_count;
    *out_idx = best_wait_idx;
    return true;
}

bool wui_tk_vk_acquire_image(wui_tk_gpu_target *target, uint64_t wait_ns,
                             uint64_t *observed_completed,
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
        if (observed_completed && *observed_completed > 0u) {
            (void)wui_tk_vk_swapchain_flush_deferred_releases(target, *observed_completed);
        }
        if (sc->deferred_release_mask != 0u) {
            uint64_t completed = wui_tk_gpu_completed_serial(ctx);
            note_completed(observed_completed, completed);
            (void)wui_tk_vk_swapchain_flush_deferred_releases(target, completed);
        }
    }

    bool track_wait = sc->uses_timing && sc->has_target_domain;
    uint64_t acq_start_ns = track_wait ? wui_tk_time_now_ns() : 0u;
    uint32_t acq_idx = 0u;
    if (!acquire_sem_slot(target, wait_ns, observed_completed, &acq_idx)) {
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
            if (!wait_earliest_deferred_release(target, wait_ns, observed_completed) ||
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
    if (track_wait) {
        uint64_t acq_end_ns = wui_tk_time_now_ns();
        target->last_acquire_wait_ns = acq_end_ns >= acq_start_ns ? (acq_end_ns - acq_start_ns) : 0u;
    } else {
        target->last_acquire_wait_ns = 0u;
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
             * render and present this image, and let a later call rebuild the swapchain. */
            note_suboptimal(target);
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
    (void)wui_tk_vk_check(ctx, target, vr);
    if (vr == VK_ERROR_OUT_OF_DATE_KHR || vr == VK_ERROR_SURFACE_LOST_KHR) {
        target->needs_rebuild = true;
    }
    return false;
}

bool wui_tk_vk_acquire_present_slot(wui_tk_gpu_target *target, uint32_t image_index,
                                    uint64_t *observed_completed, uint32_t *out_pslot_idx) {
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

    uint64_t cached = observed_completed ? *observed_completed : 0u;
    uint32_t oldest_busy = UINT32_MAX;
    uint64_t oldest_serial = UINT64_MAX;
    uint32_t best_serial_idx = UINT32_MAX;
    uint64_t best_serial = UINT64_MAX;

    for (uint32_t step = 0u; step < sc->present_count; step++) {
        uint32_t idx = (sc->present_cursor + step) % sc->present_count;
        wui_tk_vk_present_slot *slot = &sc->present_slots[idx];
        if (slot->state == WUI_TK_VK_PSLOT_FREE) {
            sc->present_cursor = (idx + 1u) % sc->present_count;
            *out_pslot_idx = idx;
            return true;
        }
        if (slot->state == WUI_TK_VK_PSLOT_SERIAL) {
            if (cached >= slot->gate_serial) {
                slot->state = WUI_TK_VK_PSLOT_FREE;
                slot->gate_serial = 0u;
                sc->present_cursor = (idx + 1u) % sc->present_count;
                *out_pslot_idx = idx;
                return true;
            }
            if (best_serial_idx == UINT32_MAX || slot->gate_serial < best_serial) {
                best_serial = slot->gate_serial;
                best_serial_idx = idx;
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
                (void)wui_tk_vk_check(ctx, target, vr);
                target->needs_rebuild = true;
                return false;
            }
            if (oldest_busy == UINT32_MAX || slot->gate_serial < oldest_serial) {
                oldest_serial = slot->gate_serial;
                oldest_busy = idx;
            }
        }
    }

    if (best_serial_idx != UINT32_MAX) {
        uint64_t completed = wui_tk_gpu_completed_serial(ctx);
        note_completed(observed_completed, completed);
        if (completed >= best_serial) {
            wui_tk_vk_present_slot *slot = &sc->present_slots[best_serial_idx];
            slot->state = WUI_TK_VK_PSLOT_FREE;
            slot->gate_serial = 0u;
            sc->present_cursor = (best_serial_idx + 1u) % sc->present_count;
            *out_pslot_idx = best_serial_idx;
            return true;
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
            target->needs_rebuild = true;
            return false;
        }
        note_completed(observed_completed, slot->gate_serial);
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
        /* A timeout only means that the presentation engine is slow. Treating it as a lost
         * device would skip every later wait on resources that the GPU still uses. */
        (void)wui_tk_vk_check(ctx, target, vr);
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
    if (!wui_tk_vk_queue_submit(ctx, &sinfo)) {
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
        uint64_t consume_serial = 0u;
        if (acq_idx < sc->acquire_count && sc->acquire_in_flight[acq_idx]) {
            if (!submit_empty_consume(ctx, sc->acquire_sems[acq_idx], &consume_serial)) {
                target->needs_rebuild = true;
                return;
            }
            wui_tk_vk_mark_acquire_consumed(target, acq_idx, consume_serial);
        }
        if (sc->uses_maint1 && ctx->vk.ReleaseSwapchainImagesKHR &&
            image_index < sc->image_count && image_index < WUI_TK_VK_SWAPCHAIN_IMAGES_MAX) {
            if (consume_serial > 0u) {
                /* Defer release until the empty semaphore-consume submission completes so we
                 * satisfy VUID-VkReleaseSwapchainImagesInfoKHR-pImageIndices-07786. */
                bump_target_serial(target, consume_serial);
                sc->deferred_release_serial[image_index] = consume_serial;
                sc->deferred_release_mask |= (1u << image_index);
            } else {
                VkReleaseSwapchainImagesInfoKHR rel = {
                    .sType = VK_STRUCTURE_TYPE_RELEASE_SWAPCHAIN_IMAGES_INFO_KHR,
                    .swapchain = sc->swapchain,
                    .imageIndexCount = 1u,
                    .pImageIndices = &image_index,
                };
                if (ctx->vk.ReleaseSwapchainImagesKHR(ctx->device, &rel) != VK_SUCCESS) {
                    target->needs_rebuild = true;
                }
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

static void update_prev_target_ns(wui_tk_gpu_target *target, bool want_targeted,
                                  bool attach_timing, bool target_encoded, uint64_t target_ns) {
    wui_tk_vk_swapchain *sc = &target->sc;
    if (!want_targeted || !attach_timing) {
        sc->prev_target_ns = 0u;
        return;
    }
    bool domains_dirty = atomic_load_explicit(&target->timing.time_domains_dirty,
                                              memory_order_acquire);
    /* Advance the relative anchor only for applied targets or the initial targeted seed when
     * time domains are valid; never move prev_target_ns backwards on a stale target. */
    if ((target_encoded || (sc->prev_target_ns == 0u && !domains_dirty)) &&
        target_ns > sc->prev_target_ns) {
        sc->prev_target_ns = target_ns;
    }
}

enum wui_tk_vk_present_status wui_tk_vk_present(wui_tk_gpu_target *target, uint32_t image_index,
                                                uint32_t pslot_idx, uint64_t submit_serial,
                                                const wui_tk_damage *damage,
                                                bool unpaced, bool transaction,
                                                const wui_tk_gpu_present_hook *hook) {
    if (!target || !target->ctx || !target->sc.swapchain ||
        pslot_idx >= target->sc.present_count) {
        return WUI_TK_VK_PRESENT_NOT_SHOWN;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    wui_tk_vk_swapchain *sc = &target->sc;
    wui_tk_vk_present_slot *slot = &sc->present_slots[pslot_idx];

    wui_tk_vk_timing_refresh_ui_props(target);

    uint32_t caps = 0u;
    if (ctx->prefer_fewer_images && sc->mode_plan.untargeted == WUI_TK_VK_MODE_FIFO) {
        caps |= WUI_TK_GPU_PRESENT_CAP_FIFO;
    }
    bool can_target = !unpaced && !transaction &&
                      sc->uses_timing && sc->has_target_domain &&
                      (sc->timing_abs || sc->timing_rel) &&
                      sc->mode_plan.targeted < WUI_TK_VK_MODE_COUNT;
    if (sc->uses_timing && sc->has_target_domain) {
        caps |= WUI_TK_GPU_PRESENT_CAP_FEEDBACK;
        if (sc->timing_estimated) {
            caps |= WUI_TK_GPU_PRESENT_CAP_ESTIMATED;
        }
        if (can_target) {
            caps |= WUI_TK_GPU_PRESENT_CAP_TARGET;
        }
    }
    if (sc->scaled) {
        caps |= WUI_TK_GPU_PRESENT_CAP_SCALED;
    }
    uint32_t refresh_ns = 0u;
    uint32_t rate = 0u;
    if (sc->has_timing_props) {
        if (sc->refresh_duration_ns > 0u) {
            refresh_ns = sc->refresh_duration_ns > UINT32_MAX
                ? UINT32_MAX : (uint32_t)sc->refresh_duration_ns;
        }
        if (sc->refresh_interval_ns == UINT64_MAX) {
            rate = WUI_TK_HOST_PRESENT_VARIABLE_RATE;
        } else if (sc->refresh_duration_ns > 0u &&
                   sc->refresh_interval_ns == sc->refresh_duration_ns) {
            rate = WUI_TK_HOST_PRESENT_FIXED_RATE;
        }
    }
    wui_tk_gpu_present_info hook_info = {
        .chain = sc->generation,
        .refresh_ns = refresh_ns,
        .rate = rate,
        .caps = caps,
    };
    wui_tk_gpu_present_request req = {0};
    if (hook && hook->prepare) {
        hook->prepare(hook->userdata, &hook_info, &req);
    }

    bool want_targeted = can_target && req.target_ns != 0u;
    uint32_t want_mode = sc->current_mode;
    if (sc->uses_maint1) {
        uint32_t planned = wui_tk_vk_mode_for_present(
            &sc->mode_plan, unpaced, want_targeted, transaction);
        if (planned < WUI_TK_VK_MODE_COUNT) {
            want_mode = planned;
        }
    }

    uint64_t present_id = 0u;
    if (sc->uses_present_id2) {
        present_id = ++target->timing.next_present_id;
    }

    bool attach_timing = false;
    int32_t ring_idx = wui_tk_vk_timing_begin_present(
        target, present_id, want_mode, hook, &req, target->last_acquire_wait_ns, &attach_timing);

    VkPresentModeKHR vk_mode = wui_tk_vk_mode_to_vk(want_mode);
    VkSwapchainPresentModeInfoKHR mode_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_KHR,
        .swapchainCount = 1u,
        .pPresentModes = &vk_mode,
    };
    VkSwapchainPresentFenceInfoKHR fence_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR,
        .swapchainCount = 1u,
        .pFences = &slot->fence,
    };
    VkPresentId2KHR id2_info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR,
        .swapchainCount = 1u,
        .pPresentIds = &present_id,
    };
    VkPresentTimingInfoEXT timing_entry = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_TIMING_INFO_EXT,
        .pNext = NULL,
        .flags = 0u,
        .targetTime = 0u,
        .timeDomainId = sc->target_domain_id,
        .presentStageQueries = sc->query_stages,
        .targetTimeDomainPresentStage = sc->target_domain_stage,
    };
    bool target_encoded = false;
    if (attach_timing &&
        wui_tk_vk_present_carries_target(sc->current_mode, want_mode, want_targeted)) {
        uint64_t target_time = 0u;
        VkPresentTimingInfoFlagsEXT target_flags = 0u;
        if (wui_tk_vk_timing_encode_target(target, &req, &target_time, &target_flags)) {
            timing_entry.targetTime = target_time;
            timing_entry.flags = target_flags;
            target_encoded = true;
        }
    }
    VkPresentTimingsInfoEXT timings_info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_TIMINGS_INFO_EXT,
        .swapchainCount = 1u,
        .pTimingInfos = &timing_entry,
    };
    VkPresentInfoKHR pinfo = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1u,
        .pWaitSemaphores = &slot->render_done,
        .swapchainCount = 1u,
        .pSwapchains = &sc->swapchain,
        .pImageIndices = &image_index,
    };

    const void **pnext_tail = &pinfo.pNext;
    if (sc->uses_maint1) {
        *pnext_tail = &fence_info;
        pnext_tail = &fence_info.pNext;
        *pnext_tail = &mode_info;
        pnext_tail = &mode_info.pNext;
    }
    if (sc->uses_present_id2) {
        *pnext_tail = &id2_info;
        pnext_tail = &id2_info.pNext;
    }
    if (attach_timing) {
        *pnext_tail = &timings_info;
        pnext_tail = &timings_info.pNext;
    }
    VkRectLayerKHR region_rects[WUI_TK_DAMAGE_MAX_RECTS];
    VkPresentRegionKHR region = { .pRectangles = region_rects };
    VkPresentRegionsKHR regions_info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR,
        .swapchainCount = 1u,
        .pRegions = &region,
    };
    if (ctx->incremental_present && damage && !wui_tk_damage_is_all(damage)) {
        const wui_tk_vec2i extent = {
            (int32_t)sc->extent.width, (int32_t)sc->extent.height };
        for (int32_t i = 0; i < damage->count; i++) {
            wui_tk_rect2i r = damage->rects[i];
            if (wui_tk_rect2i_clip(&r, extent)) {
                region_rects[region.rectangleCount++] = (VkRectLayerKHR){
                    .offset = { r.x, r.y },
                    .extent = { (uint32_t)r.width, (uint32_t)r.height },
                };
            }
        }
        if (region.rectangleCount == 0u) {
            /* A count of 0 reports the whole image, so an unchanged frame reports one pixel. */
            region_rects[region.rectangleCount++] = (VkRectLayerKHR){ .extent = { 1u, 1u } };
        }
        *pnext_tail = &regions_info;
        pnext_tail = &regions_info.pNext;
    }

    wui_tk_session_submission_begin();
    VkResult pres = ctx->vk.QueuePresentKHR(ctx->graphics_queue, &pinfo);
    bool tracked = hook != NULL && hook->report != NULL &&
                   (req.flags & WUI_TK_GPU_PRESENT_TRACK) != 0u;
    bool need_submit_ns = ring_idx >= 0 || tracked ||
                          (pres != VK_SUCCESS && pres != VK_SUBOPTIMAL_KHR);
    uint64_t submit_ns = need_submit_ns ? wui_tk_time_now_ns() : 0u;

    enum wui_tk_vk_present_status status = WUI_TK_VK_PRESENT_NOT_SHOWN;
    if (pres == VK_SUCCESS) {
        if (sc->uses_maint1) {
            slot->state = WUI_TK_VK_PSLOT_PRESENTED;
            slot->gate_serial = submit_serial;
            sc->current_mode = want_mode;
        }
        update_prev_target_ns(target, want_targeted, attach_timing, target_encoded, req.target_ns);
        status = WUI_TK_VK_PRESENT_SHOWN;
    } else if (pres == VK_SUBOPTIMAL_KHR) {
        if (sc->uses_maint1) {
            slot->state = WUI_TK_VK_PSLOT_PRESENTED;
            slot->gate_serial = submit_serial;
            sc->current_mode = want_mode;
        }
        update_prev_target_ns(target, want_targeted, attach_timing, target_encoded, req.target_ns);
        note_suboptimal(target);
        status = WUI_TK_VK_PRESENT_SHOWN;
    } else if (pres == VK_ERROR_OUT_OF_HOST_MEMORY || pres == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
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
    } else {
        /* OUT_OF_DATE, SURFACE_LOST, PRESENT_TIMING_QUEUE_FULL, DEVICE_LOST, and other
         * post-enqueue rejections consume render_sem and signal the present fence without
         * showing the image; setting needs_rebuild makes the next call rebuild the swapchain. */
        if (sc->uses_maint1) {
            slot->state = WUI_TK_VK_PSLOT_PRESENTED;
            slot->gate_serial = submit_serial;
        }
        (void)wui_tk_vk_check(ctx, target, pres);
        target->needs_rebuild = true;
    }

    wui_tk_vk_timing_finish_present(
        target, ring_idx, present_id, pres, submit_ns, hook, &req, target->last_acquire_wait_ns);
    return status;
}
