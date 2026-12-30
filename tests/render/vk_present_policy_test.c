/* White-box unit tests for the pure Vulkan present-mode, stage, scaling, and deferred
 * allocation selection policy. */

#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "render/gpu/vulkan/present_policy.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void set_all_compatible(wui_tk_vk_mode_caps *caps, uint32_t mask) {
    for (uint32_t i = 0u; i < WUI_TK_VK_MODE_COUNT; i++) {
        caps->compatible[i] = mask;
    }
}

static void test_fifo_latest_ready_plans(void) {
    const uint32_t all_modes = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO) |
                               WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_LATEST_READY) |
                               WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX) |
                               WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE);

    wui_tk_vk_mode_caps caps = {
        .available = all_modes,
        .maint1 = true,
        .fifo_latest_ready = true,
        .targets = true,
    };
    set_all_compatible(&caps, all_modes);

    wui_tk_vk_mode_plan plan;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_FIFO_LATEST_READY);
    assert(plan.untargeted == WUI_TK_VK_MODE_FIFO_LATEST_READY);
    assert(plan.targeted == WUI_TK_VK_MODE_FIFO_LATEST_READY);
    assert(plan.unpaced == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.switchable == (WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_LATEST_READY) |
                               WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE)));

    assert(wui_tk_vk_mode_for_present(&plan, false, false, false) ==
           WUI_TK_VK_MODE_FIFO_LATEST_READY);
    assert(wui_tk_vk_mode_for_present(&plan, false, true, false) ==
           WUI_TK_VK_MODE_FIFO_LATEST_READY);
    assert(wui_tk_vk_mode_for_present(&plan, true, false, false) == WUI_TK_VK_MODE_IMMEDIATE);
    assert(wui_tk_vk_mode_for_present(&plan, false, true, true) == WUI_TK_VK_MODE_IMMEDIATE);
    assert(wui_tk_vk_present_carries_target(WUI_TK_VK_MODE_FIFO_LATEST_READY,
                                            WUI_TK_VK_MODE_FIFO_LATEST_READY, true));
    assert(!wui_tk_vk_present_carries_target(WUI_TK_VK_MODE_FIFO_LATEST_READY,
                                             WUI_TK_VK_MODE_FIFO_LATEST_READY, false));

    /* FIFO_LATEST_READY without targets still uses FIFO_LATEST_READY untargeted. */
    caps.targets = false;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_FIFO_LATEST_READY);
    assert(plan.untargeted == WUI_TK_VK_MODE_FIFO_LATEST_READY);
    assert(plan.targeted == WUI_TK_VK_MODE_COUNT);
    assert(wui_tk_vk_mode_for_present(&plan, false, true, false) ==
           WUI_TK_VK_MODE_FIFO_LATEST_READY);

    /* Surface listing FIFO_LATEST_READY without the device feature enabled must not pick it;
     * with maintenance1 and targets, create_mode is FIFO while untargeted stays MAILBOX. */
    caps.fifo_latest_ready = false;
    caps.targets = true;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_FIFO);
    assert(plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.targeted == WUI_TK_VK_MODE_FIFO);
    assert((plan.switchable & WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_LATEST_READY)) == 0u);
}

static void test_min_image_preference(void) {
    const uint32_t fifo_pair = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO) |
                               WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE);
    wui_tk_vk_mode_caps caps = {
        .available = fifo_pair | WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX),
        .maint1 = true,
        .min_images = {
            [WUI_TK_VK_MODE_FIFO] = 3,
            [WUI_TK_VK_MODE_IMMEDIATE] = 3,
            [WUI_TK_VK_MODE_MAILBOX] = 4,
        },
    };
    set_all_compatible(&caps, caps.available);
    wui_tk_vk_mode_plan plan;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_FIFO);
    assert(plan.untargeted == WUI_TK_VK_MODE_FIFO);
    assert(plan.targeted == WUI_TK_VK_MODE_COUNT);
    assert(plan.unpaced == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.switchable == fifo_pair);
    wui_tk_vk_plan_modes(&caps, true, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.switchable == fifo_pair);
    caps.targets = true;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.targeted == WUI_TK_VK_MODE_FIFO && plan.switchable == fifo_pair);
    assert(wui_tk_vk_mode_for_present(&plan, false, false, true) == WUI_TK_VK_MODE_IMMEDIATE);

    /* Keep MAILBOX if the other modes cost as much, have unknown limits,
     * or would require a swapchain rebuild when pacing changes. */
    caps.min_images[WUI_TK_VK_MODE_IMMEDIATE] = 4;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    caps.min_images[WUI_TK_VK_MODE_IMMEDIATE] = 0;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    caps.min_images[WUI_TK_VK_MODE_IMMEDIATE] = 3;
    caps.compatible[WUI_TK_VK_MODE_IMMEDIATE] &= ~WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO);
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.untargeted == WUI_TK_VK_MODE_MAILBOX);

    caps.available |= WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_LATEST_READY);
    caps.fifo_latest_ready = true;
    set_all_compatible(&caps, caps.available);
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.untargeted == WUI_TK_VK_MODE_FIFO_LATEST_READY);
}

static void test_mesa_wayland_and_x11_plans(void) {
    /* Mesa Wayland: MAILBOX, FIFO, IMMEDIATE all compatible; no FIFO_LATEST_READY. */
    const uint32_t wl_modes = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO) |
                              WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX) |
                              WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE);
    wui_tk_vk_mode_caps caps = {
        .available = wl_modes,
        .maint1 = true,
        .fifo_latest_ready = false,
        .targets = true,
    };
    set_all_compatible(&caps, wl_modes);

    wui_tk_vk_mode_plan plan;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_FIFO);
    assert(plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.targeted == WUI_TK_VK_MODE_FIFO);
    assert(plan.unpaced == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.switchable == wl_modes);

    assert(wui_tk_vk_mode_for_present(&plan, false, false, false) == WUI_TK_VK_MODE_MAILBOX);
    assert(wui_tk_vk_mode_for_present(&plan, false, true, false) == WUI_TK_VK_MODE_FIFO);
    assert(wui_tk_vk_mode_for_present(&plan, true, false, false) == WUI_TK_VK_MODE_IMMEDIATE);
    assert(wui_tk_vk_mode_for_present(&plan, false, false, true) == WUI_TK_VK_MODE_IMMEDIATE);
    assert(wui_tk_vk_mode_for_present(&plan, false, true, true) == WUI_TK_VK_MODE_IMMEDIATE);

    /* Target is dropped for MAILBOX, IMMEDIATE, and the switching present (MAILBOX -> FIFO). */
    assert(!wui_tk_vk_present_carries_target(WUI_TK_VK_MODE_MAILBOX, WUI_TK_VK_MODE_MAILBOX, true));
    assert(!wui_tk_vk_present_carries_target(WUI_TK_VK_MODE_IMMEDIATE, WUI_TK_VK_MODE_IMMEDIATE, true));
    assert(!wui_tk_vk_present_carries_target(WUI_TK_VK_MODE_MAILBOX, WUI_TK_VK_MODE_FIFO, true));
    assert(wui_tk_vk_present_carries_target(WUI_TK_VK_MODE_FIFO, WUI_TK_VK_MODE_FIFO, true));
    assert(!wui_tk_vk_present_carries_target(WUI_TK_VK_MODE_FIFO, WUI_TK_VK_MODE_MAILBOX, true));

    /* Without targets (e.g., before timing targets are enabled), MAILBOX switches only to IMMEDIATE. */
    caps.targets = false;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.targeted == WUI_TK_VK_MODE_COUNT);
    assert(plan.unpaced == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.switchable == (WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX) |
                               WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE)));

    /* Mesa X11 started unpaced with targets creates in FIFO when IMMEDIATE is compatible so a
     * runtime switch back to targeted FIFO stays clean under VVL 1.4.363 while unpaced presents
     * still run in IMMEDIATE from present 0. */
    const uint32_t x11_modes = wl_modes | WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_RELAXED);
    caps.available = x11_modes;
    caps.targets = true;
    set_all_compatible(&caps, x11_modes);
    wui_tk_vk_plan_modes(&caps, true, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_FIFO);
    assert(plan.unpaced == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.targeted == WUI_TK_VK_MODE_FIFO);
    assert(plan.switchable == wl_modes);
    assert(wui_tk_vk_mode_for_present(&plan, false, false, false) == WUI_TK_VK_MODE_MAILBOX);
    assert(wui_tk_vk_mode_for_present(&plan, false, true, false) == WUI_TK_VK_MODE_FIFO);
    assert(wui_tk_vk_mode_for_present(&plan, true, false, false) == WUI_TK_VK_MODE_IMMEDIATE);

    /* Without targets, starting unpaced still creates in IMMEDIATE. */
    caps.targets = false;
    wui_tk_vk_plan_modes(&caps, true, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.unpaced == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.targeted == WUI_TK_VK_MODE_COUNT);
}

static void test_without_maintenance1(void) {
    const uint32_t modes = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO) |
                           WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX) |
                           WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE);
    wui_tk_vk_mode_caps caps = {
        .available = modes,
        .maint1 = false,
        .fifo_latest_ready = false,
        .targets = true,
    };
    set_all_compatible(&caps, modes);

    /* Without maintenance1, MAILBOX is chosen without targets and tearing forces a rebuild. */
    wui_tk_vk_mode_plan plan;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.targeted == WUI_TK_VK_MODE_COUNT);
    assert(plan.unpaced == WUI_TK_VK_MODE_COUNT);
    assert(plan.switchable == WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX));
    assert(wui_tk_vk_mode_for_present(&plan, false, true, false) == WUI_TK_VK_MODE_MAILBOX);
    assert(wui_tk_vk_mode_for_present(&plan, true, false, false) == WUI_TK_VK_MODE_COUNT);
    assert(wui_tk_vk_mode_for_present(&plan, false, false, true) == WUI_TK_VK_MODE_COUNT);

    /* Unpaced creation without maintenance1 picks IMMEDIATE; returning to synced forces rebuild. */
    wui_tk_vk_plan_modes(&caps, true, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.unpaced == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.untargeted == WUI_TK_VK_MODE_COUNT);
    assert(plan.targeted == WUI_TK_VK_MODE_COUNT);
    assert(wui_tk_vk_mode_for_present(&plan, false, false, false) == WUI_TK_VK_MODE_COUNT);
    assert(wui_tk_vk_mode_for_present(&plan, true, false, false) == WUI_TK_VK_MODE_IMMEDIATE);

    /* Without IMMEDIATE, toggling unpaced stays on MAILBOX without rebuilding. */
    caps.available = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO) |
                     WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX);
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.unpaced == WUI_TK_VK_MODE_MAILBOX);
    assert(wui_tk_vk_mode_for_present(&plan, true, false, false) == WUI_TK_VK_MODE_MAILBOX);
}

static void test_mailbox_absent_and_incompatible_sets(void) {
    /* MAILBOX absent: FIFO is chosen and accepts targets even without maintenance1. */
    wui_tk_vk_mode_caps caps = {
        .available = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO) |
                     WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO_RELAXED),
        .maint1 = false,
        .targets = true,
    };
    wui_tk_vk_mode_plan plan;
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_FIFO);
    assert(plan.untargeted == WUI_TK_VK_MODE_FIFO);
    assert(plan.targeted == WUI_TK_VK_MODE_FIFO);
    assert(plan.unpaced == WUI_TK_VK_MODE_COUNT);

    wui_tk_vk_plan_modes(&caps, true, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_FIFO_RELAXED);
    assert(plan.unpaced == WUI_TK_VK_MODE_FIFO_RELAXED);

    /* Compatible set excludes IMMEDIATE: tearing and transactions require a rebuild. */
    caps = (wui_tk_vk_mode_caps){
        .available = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO) |
                     WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX) |
                     WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE),
        .maint1 = true,
        .targets = true,
    };
    caps.compatible[WUI_TK_VK_MODE_MAILBOX] =
        WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX) | WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO);
    caps.compatible[WUI_TK_VK_MODE_FIFO] =
        WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX) | WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO);
    caps.compatible[WUI_TK_VK_MODE_IMMEDIATE] = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_IMMEDIATE);

    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_FIFO);
    assert(plan.untargeted == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.targeted == WUI_TK_VK_MODE_FIFO);
    assert(plan.unpaced == WUI_TK_VK_MODE_COUNT);
    assert(plan.switchable == (WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX) |
                               WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO)));
    assert(wui_tk_vk_mode_for_present(&plan, true, false, false) == WUI_TK_VK_MODE_COUNT);
    assert(wui_tk_vk_mode_for_present(&plan, false, false, true) == WUI_TK_VK_MODE_COUNT);
    assert(wui_tk_vk_mode_for_present(&plan, false, true, false) == WUI_TK_VK_MODE_FIFO);

    /* Created in IMMEDIATE when IMMEDIATE is incompatible with MAILBOX/FIFO: vsync-on rebuilds. */
    wui_tk_vk_plan_modes(&caps, true, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.unpaced == WUI_TK_VK_MODE_IMMEDIATE);
    assert(plan.untargeted == WUI_TK_VK_MODE_COUNT);
    assert(plan.targeted == WUI_TK_VK_MODE_COUNT);
    assert(wui_tk_vk_mode_for_present(&plan, false, false, false) == WUI_TK_VK_MODE_COUNT);

    /* Compatible set for MAILBOX/FIFO disjoint: targeted frames fall back to MAILBOX. */
    caps.compatible[WUI_TK_VK_MODE_MAILBOX] = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_MAILBOX);
    caps.compatible[WUI_TK_VK_MODE_FIFO] = WUI_TK_VK_MODE_BIT(WUI_TK_VK_MODE_FIFO);
    wui_tk_vk_plan_modes(&caps, false, &plan);
    assert(plan.create_mode == WUI_TK_VK_MODE_MAILBOX);
    assert(plan.targeted == WUI_TK_VK_MODE_COUNT);
    assert(wui_tk_vk_mode_for_present(&plan, false, true, false) == WUI_TK_VK_MODE_MAILBOX);
}

static void test_mode_predicates(void) {
    assert(wui_tk_vk_mode_accepts_target(WUI_TK_VK_MODE_FIFO));
    assert(wui_tk_vk_mode_accepts_target(WUI_TK_VK_MODE_FIFO_RELAXED));
    assert(wui_tk_vk_mode_accepts_target(WUI_TK_VK_MODE_FIFO_LATEST_READY));
    assert(!wui_tk_vk_mode_accepts_target(WUI_TK_VK_MODE_MAILBOX));
    assert(!wui_tk_vk_mode_accepts_target(WUI_TK_VK_MODE_IMMEDIATE));
    assert(!wui_tk_vk_mode_accepts_target(WUI_TK_VK_MODE_COUNT));

    assert(wui_tk_vk_mode_is_vsync(WUI_TK_VK_MODE_FIFO));
    assert(wui_tk_vk_mode_is_vsync(WUI_TK_VK_MODE_FIFO_LATEST_READY));
    assert(wui_tk_vk_mode_is_vsync(WUI_TK_VK_MODE_MAILBOX));
    assert(!wui_tk_vk_mode_is_vsync(WUI_TK_VK_MODE_FIFO_RELAXED));
    assert(!wui_tk_vk_mode_is_vsync(WUI_TK_VK_MODE_IMMEDIATE));
    assert(!wui_tk_vk_mode_is_vsync(WUI_TK_VK_MODE_COUNT));
}

static void test_stage_selection(void) {
    wui_tk_vk_stage_choice c;

    /* Priority order: VISIBLE > PIXEL_OUT > DEQUEUED, plus optional QUEUE_END. */
    wui_tk_vk_select_present_stages(
        WUI_TK_VK_STAGE_VISIBLE | WUI_TK_VK_STAGE_PIXEL_OUT |
        WUI_TK_VK_STAGE_DEQUEUED | WUI_TK_VK_STAGE_QUEUE_END,
        &c);
    assert(c.display_stage == WUI_TK_VK_STAGE_VISIBLE);
    assert(c.query_stages == (WUI_TK_VK_STAGE_VISIBLE | WUI_TK_VK_STAGE_QUEUE_END));
    assert(!c.estimated);

    wui_tk_vk_select_present_stages(
        WUI_TK_VK_STAGE_PIXEL_OUT | WUI_TK_VK_STAGE_DEQUEUED | WUI_TK_VK_STAGE_QUEUE_END, &c);
    assert(c.display_stage == WUI_TK_VK_STAGE_PIXEL_OUT);
    assert(c.query_stages == (WUI_TK_VK_STAGE_PIXEL_OUT | WUI_TK_VK_STAGE_QUEUE_END));
    assert(!c.estimated);

    wui_tk_vk_select_present_stages(WUI_TK_VK_STAGE_PIXEL_OUT, &c);
    assert(c.display_stage == WUI_TK_VK_STAGE_PIXEL_OUT);
    assert(c.query_stages == WUI_TK_VK_STAGE_PIXEL_OUT);
    assert(!c.estimated);

    wui_tk_vk_select_present_stages(WUI_TK_VK_STAGE_DEQUEUED | WUI_TK_VK_STAGE_QUEUE_END, &c);
    assert(c.display_stage == WUI_TK_VK_STAGE_DEQUEUED);
    assert(c.query_stages == (WUI_TK_VK_STAGE_DEQUEUED | WUI_TK_VK_STAGE_QUEUE_END));
    assert(c.estimated);

    wui_tk_vk_select_present_stages(WUI_TK_VK_STAGE_QUEUE_END, &c);
    assert(c.display_stage == 0u);
    assert(c.query_stages == 0u);
    assert(!c.estimated);

    wui_tk_vk_select_present_stages(0u, &c);
    assert(c.display_stage == 0u);
    assert(c.query_stages == 0u);
    assert(!c.estimated);
}

static void test_scaling_and_deferred_alloc_gating(void) {
    /* Mesa reports no scaling capabilities. */
    wui_tk_vk_scaling_caps mesa_none = {0};
    assert(!wui_tk_vk_can_use_stretch_scaling(true, &mesa_none, 800u, 600u));
    assert(!wui_tk_vk_can_scale_during_resize(false, &mesa_none, true, 800u, 600u, 900u, 700u));

    /* ONE_TO_ONE and ASPECT_RATIO are rejected; only STRETCH avoids letterboxing. */
    wui_tk_vk_scaling_caps no_stretch = {
        .supported_scaling = WUI_TK_VK_SCALING_ONE_TO_ONE | WUI_TK_VK_SCALING_ASPECT_RATIO,
        .min_width = 64u,
        .min_height = 64u,
        .max_width = 4096u,
        .max_height = 4096u,
    };
    assert(!wui_tk_vk_can_use_stretch_scaling(true, &no_stretch, 800u, 600u));
    assert(!wui_tk_vk_can_scale_during_resize(true, &no_stretch, true, 800u, 600u, 900u, 700u));

    wui_tk_vk_scaling_caps stretch = {
        .supported_scaling = WUI_TK_VK_SCALING_STRETCH | WUI_TK_VK_SCALING_ASPECT_RATIO,
        .min_width = 100u,
        .min_height = 100u,
        .max_width = 2000u,
        .max_height = 1500u,
    };
    assert(!wui_tk_vk_can_use_stretch_scaling(false, &stretch, 800u, 600u));
    assert(wui_tk_vk_can_use_stretch_scaling(true, &stretch, 800u, 600u));
    assert(wui_tk_vk_can_use_stretch_scaling(true, &stretch, 100u, 100u));
    assert(wui_tk_vk_can_use_stretch_scaling(true, &stretch, 2000u, 1500u));
    assert(!wui_tk_vk_can_use_stretch_scaling(true, &stretch, 99u, 600u));
    assert(!wui_tk_vk_can_use_stretch_scaling(true, &stretch, 800u, 1501u));
    assert(!wui_tk_vk_can_use_stretch_scaling(true, &stretch, 0u, 600u));

    /* During a live resize transaction within bounds, keep presenting the old swapchain scaled;
     * when the resize settles (transaction == false) or exceeds bounds, rebuild. */
    assert(wui_tk_vk_can_scale_during_resize(true, &stretch, true, 800u, 600u, 1200u, 900u));
    assert(!wui_tk_vk_can_scale_during_resize(true, &stretch, false, 800u, 600u, 1200u, 900u));
    assert(!wui_tk_vk_can_scale_during_resize(false, &stretch, true, 800u, 600u, 1200u, 900u));
    assert(!wui_tk_vk_can_scale_during_resize(true, &stretch, true, 800u, 600u, 2500u, 900u));
    assert(!wui_tk_vk_can_scale_during_resize(true, &stretch, true, 800u, 600u, 50u, 900u));

    /* Deferred memory allocation requires maint1, and honors swapchainSupportedFlags when the
     * VkSwapchainFlagsSurfaceCapabilitiesEXT struct is available. */
    assert(!wui_tk_vk_use_deferred_alloc(false, false, 0u));
    assert(!wui_tk_vk_use_deferred_alloc(false, true, WUI_TK_VK_SWAPCHAIN_FLAG_DEFERRED_ALLOC));
    assert(wui_tk_vk_use_deferred_alloc(true, false, 0u));
    assert(wui_tk_vk_use_deferred_alloc(true, true, WUI_TK_VK_SWAPCHAIN_FLAG_DEFERRED_ALLOC));
    assert(!wui_tk_vk_use_deferred_alloc(true, true, 0u));
}

int main(void) {
    test_fifo_latest_ready_plans();
    test_mesa_wayland_and_x11_plans();
    test_min_image_preference();
    test_without_maintenance1();
    test_mailbox_absent_and_incompatible_sets();
    test_mode_predicates();
    test_stage_selection();
    test_scaling_and_deferred_alloc_gating();
    puts("vk_present_policy_test: ok");
    return 0;
}
