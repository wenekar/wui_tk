/* Pure Vulkan present-mode, stage, scaling, and deferred-allocation selection policy. */

#include "render/gpu/vulkan/present_policy.h"

#include <string.h>

static uint32_t pick_unpaced_mode(uint32_t avail) {
    if ((avail & WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE)) != 0u) {
        return WUI_TK_VK_MODE_IMMEDIATE;
    }
    if ((avail & WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX)) != 0u) {
        return WUI_TK_VK_MODE_MAILBOX;
    }
    if ((avail & WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_RELAXED)) != 0u) {
        return WUI_TK_VK_MODE_FIFO_RELAXED;
    }
    return WUI_TK_VK_MODE_FIFO;
}

static bool extent_in_bounds(const wui_tk_vk_scaling_caps *caps, uint32_t width, uint32_t height) {
    return width > 0u && height > 0u &&
           caps->min_width <= caps->max_width &&
           caps->min_height <= caps->max_height &&
           width >= caps->min_width && width <= caps->max_width &&
           height >= caps->min_height && height <= caps->max_height;
}

bool wui_tk_vk_mode_accepts_target(uint32_t mode) {
    return mode == WUI_TK_VK_MODE_FIFO ||
           mode == WUI_TK_VK_MODE_FIFO_RELAXED ||
           mode == WUI_TK_VK_MODE_FIFO_LATEST_READY;
}

bool wui_tk_vk_present_carries_target(uint32_t current_mode, uint32_t next_mode, bool targeted) {
    /* VUID-VkPresentTimingsInfoEXT-pSwapchains-12235 validates against the swapchain's current
     * present mode, so a present that switches modes omits its target. */
    return targeted && current_mode == next_mode && wui_tk_vk_mode_accepts_target(next_mode);
}

bool wui_tk_vk_mode_is_vsync(uint32_t mode) {
    return mode == WUI_TK_VK_MODE_FIFO ||
           mode == WUI_TK_VK_MODE_FIFO_LATEST_READY ||
           mode == WUI_TK_VK_MODE_MAILBOX;
}

static bool fifo_saves_images(const wui_tk_vk_mode_caps *caps) {
    uint32_t mailbox = caps->min_images[WUI_TK_VK_MODE_MAILBOX];
    uint32_t fifo = caps->min_images[WUI_TK_VK_MODE_FIFO];
    uint32_t immediate = caps->min_images[WUI_TK_VK_MODE_IMMEDIATE];
    /* The swapchain must satisfy the minimum of every switchable mode.
     * Keep unpaced frames available regardless of the initial pacing. */
    return mailbox > WUI_TK_VK_DEFAULT_IMAGE_COUNT &&
           fifo && fifo < mailbox && immediate && immediate < mailbox &&
           caps->maint1 && (caps->available & WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE)) &&
           (caps->compatible[WUI_TK_VK_MODE_FIFO] & WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE)) &&
           (caps->compatible[WUI_TK_VK_MODE_IMMEDIATE] & WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO));
}

void wui_tk_vk_plan_modes(const wui_tk_vk_mode_caps *caps, bool unpaced,
                          wui_tk_vk_mode_plan *aplan) {
    if (!aplan) {
        return;
    }
    memset(aplan, 0, sizeof(*aplan));
    aplan->create_mode = WUI_TK_VK_MODE_FIFO;
    aplan->switchable = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO);
    aplan->untargeted = WUI_TK_VK_MODE_FIFO;
    aplan->targeted = WUI_TK_VK_MODE_COUNT;
    aplan->unpaced = WUI_TK_VK_MODE_FIFO;
    if (!caps) {
        return;
    }

    uint32_t avail = caps->available | WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO);
    if (!caps->fifo_latest_ready) {
        avail &= ~WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_LATEST_READY);
    }

    bool has_flr = (avail & WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_LATEST_READY)) != 0u;
    bool has_mb = (avail & WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX)) && !fifo_saves_images(caps);

    uint32_t want_unpaced = pick_unpaced_mode(avail);
    uint32_t want_untargeted = has_flr ? WUI_TK_VK_MODE_FIFO_LATEST_READY
                             : (has_mb ? WUI_TK_VK_MODE_MAILBOX : WUI_TK_VK_MODE_FIFO);
    uint32_t want_targeted = WUI_TK_VK_MODE_COUNT;
    if (caps->targets) {
        if (has_flr) {
            want_targeted = WUI_TK_VK_MODE_FIFO_LATEST_READY;
        } else if (has_mb) {
            /* Without maintenance1, a MAILBOX swapchain stays untargeted because switching to
             * FIFO for targeted frames would require a rebuild. */
            if (caps->maint1) {
                want_targeted = WUI_TK_VK_MODE_FIFO;
            }
        } else {
            want_targeted = WUI_TK_VK_MODE_FIFO;
        }
    }

    uint32_t create_mode = unpaced ? want_unpaced : want_untargeted;
    if (caps->maint1 && caps->targets && !has_flr &&
        want_targeted == WUI_TK_VK_MODE_FIFO && create_mode != WUI_TK_VK_MODE_FIFO &&
        (caps->compatible[WUI_TK_VK_MODE_FIFO] & WUI_TK_VK_MODE_BIT(create_mode)) != 0u) {
        /* Create in FIFO while keeping MAILBOX and unpaced modes in the switchable set: VVL
         * 1.4.363 checks VUID-VkPresentTimingsInfoEXT-pSwapchains-12235 against the swapchain's
         * creation presentMode rather than per-present VkSwapchainPresentModeInfoKHR switches,
         * while untargeted presents still switch to MAILBOX from present 0. */
        create_mode = WUI_TK_VK_MODE_FIFO;
    }
    uint32_t compat = WUI_TK_VK_MODE_BIT(create_mode);
    if (caps->maint1) {
        compat |= (caps->compatible[create_mode] & avail);
    }

    aplan->create_mode = create_mode;
    if (caps->maint1) {
        aplan->untargeted = (compat & WUI_TK_VK_MODE_BIT(want_untargeted)) != 0u
            ? want_untargeted : WUI_TK_VK_MODE_COUNT;
        aplan->targeted = (want_targeted < WUI_TK_VK_MODE_COUNT &&
                           (compat & WUI_TK_VK_MODE_BIT(want_targeted)) != 0u)
            ? want_targeted : WUI_TK_VK_MODE_COUNT;
        aplan->unpaced = (compat & WUI_TK_VK_MODE_BIT(want_unpaced)) != 0u
            ? want_unpaced : WUI_TK_VK_MODE_COUNT;
    } else {
        aplan->untargeted = (want_untargeted == create_mode) ? create_mode : WUI_TK_VK_MODE_COUNT;
        aplan->targeted = (want_targeted == create_mode) ? create_mode : WUI_TK_VK_MODE_COUNT;
        aplan->unpaced = (want_unpaced == create_mode) ? create_mode : WUI_TK_VK_MODE_COUNT;
    }

    uint32_t switchable = WUI_TK_VK_MODE_BIT(create_mode);
    if (aplan->untargeted < WUI_TK_VK_MODE_COUNT) {
        switchable |= WUI_TK_VK_MODE_BIT(aplan->untargeted);
    }
    if (aplan->targeted < WUI_TK_VK_MODE_COUNT) {
        switchable |= WUI_TK_VK_MODE_BIT(aplan->targeted);
    }
    if (aplan->unpaced < WUI_TK_VK_MODE_COUNT) {
        switchable |= WUI_TK_VK_MODE_BIT(aplan->unpaced);
    }
    aplan->switchable = switchable & compat;
}

uint32_t wui_tk_vk_mode_for_present(const wui_tk_vk_mode_plan *plan, bool unpaced,
                                    bool targeted, bool transaction) {
    if (!plan) {
        return WUI_TK_VK_MODE_COUNT;
    }
    if (unpaced || transaction) {
        return plan->unpaced;
    }
    if (targeted && plan->targeted < WUI_TK_VK_MODE_COUNT) {
        return plan->targeted;
    }
    return plan->untargeted;
}

void wui_tk_vk_select_present_stages(uint32_t supported_stages, wui_tk_vk_stage_choice *out) {
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if ((supported_stages & WUI_TK_VK_STAGE_VISIBLE) != 0u) {
        out->display_stage = WUI_TK_VK_STAGE_VISIBLE;
    } else if ((supported_stages & WUI_TK_VK_STAGE_PIXEL_OUT) != 0u) {
        out->display_stage = WUI_TK_VK_STAGE_PIXEL_OUT;
    } else if ((supported_stages & WUI_TK_VK_STAGE_DEQUEUED) != 0u) {
        out->display_stage = WUI_TK_VK_STAGE_DEQUEUED;
        out->estimated = true;
    } else {
        return;
    }
    out->query_stages = out->display_stage | (supported_stages & WUI_TK_VK_STAGE_QUEUE_END);
}

bool wui_tk_vk_can_use_stretch_scaling(bool maint1, const wui_tk_vk_scaling_caps *caps,
                                       uint32_t width, uint32_t height) {
    /* Only STRETCH avoids compositor letterboxing over the non-uniform viewport scale. */
    if (!maint1 || !caps || (caps->supported_scaling & WUI_TK_VK_SCALING_STRETCH) == 0u) {
        return false;
    }
    return extent_in_bounds(caps, width, height);
}

bool wui_tk_vk_can_scale_during_resize(bool swapchain_has_stretch,
                                       const wui_tk_vk_scaling_caps *caps,
                                       bool transaction, uint32_t swapchain_w,
                                       uint32_t swapchain_h, uint32_t req_w,
                                       uint32_t req_h) {
    if (!swapchain_has_stretch || !caps || !transaction ||
        (caps->supported_scaling & WUI_TK_VK_SCALING_STRETCH) == 0u) {
        return false;
    }
    return extent_in_bounds(caps, swapchain_w, swapchain_h) &&
           extent_in_bounds(caps, req_w, req_h);
}

bool wui_tk_vk_use_deferred_alloc(bool maint1, bool has_swapchain_flags_caps,
                                  uint32_t swapchain_supported_flags) {
    if (!maint1) {
        return false;
    }
    if (has_swapchain_flags_caps) {
        return (swapchain_supported_flags & WUI_TK_VK_SWAPCHAIN_FLAG_DEFERRED_ALLOC) != 0u;
    }
    return true;
}
