/* Pure Vulkan present-mode, stage, scaling, and deferred-allocation selection policy. */

#ifndef WUI_TK_RENDER_GPU_VULKAN_PRESENT_POLICY_H
#define WUI_TK_RENDER_GPU_VULKAN_PRESENT_POLICY_H

#include <stdbool.h>
#include <stdint.h>

enum {
    WUI_TK_VK_MODE_FIFO = 0,
    WUI_TK_VK_MODE_FIFO_LATEST_READY,
    WUI_TK_VK_MODE_MAILBOX,
    WUI_TK_VK_MODE_IMMEDIATE,
    WUI_TK_VK_MODE_FIFO_RELAXED,
    WUI_TK_VK_MODE_COUNT
};

#define WUI_TK_VK_MODE_BIT(mode) (1u << (mode))

/* Image count requested before applying the surface limits. */
#define WUI_TK_VK_DEFAULT_IMAGE_COUNT 3u

/* Bit positions match VkPresentStageFlagBitsEXT; verified by static assertions in swapchain.c. */
#define WUI_TK_VK_STAGE_QUEUE_END  (1u << 0)
#define WUI_TK_VK_STAGE_DEQUEUED   (1u << 1)
#define WUI_TK_VK_STAGE_PIXEL_OUT  (1u << 2)
#define WUI_TK_VK_STAGE_VISIBLE    (1u << 3)

/* Bit positions match VkPresentScalingFlagBitsKHR; verified by static assertions in swapchain.c. */
#define WUI_TK_VK_SCALING_ONE_TO_ONE   (1u << 0)
#define WUI_TK_VK_SCALING_ASPECT_RATIO (1u << 1)
#define WUI_TK_VK_SCALING_STRETCH      (1u << 2)

/* Bit position matches VK_SWAPCHAIN_CREATE_DEFERRED_MEMORY_ALLOCATION_BIT_KHR. */
#define WUI_TK_VK_SWAPCHAIN_FLAG_DEFERRED_ALLOC (1u << 3)

typedef struct wui_tk_vk_mode_caps {
    /* Bitmask of WUI_TK_VK_MODE_BIT(...) values reported by the surface. */
    uint32_t available;
    /* Compatible mode bitmask for each create mode from surface maintenance1. */
    uint32_t compatible[WUI_TK_VK_MODE_COUNT];
    /* Per-mode minimums when the caller prefers fewer images. Zero means
     * the mode has no known cost or the caller kept the default policy. */
    uint32_t min_images[WUI_TK_VK_MODE_COUNT];
    bool maint1;
    bool fifo_latest_ready;
    /* True when absolute or relative present targets are usable on the surface. */
    bool targets;
} wui_tk_vk_mode_caps;

typedef struct wui_tk_vk_mode_plan {
    /* Swapchain creation mode (WUI_TK_VK_MODE_*). */
    uint32_t create_mode;
    /* Bitmask of compatible modes passed in VkSwapchainPresentModesCreateInfoKHR. */
    uint32_t switchable;
    /* Mode for untargeted synced presents, or WUI_TK_VK_MODE_COUNT if a rebuild is required. */
    uint32_t untargeted;
    /* Mode for targeted synced presents, or WUI_TK_VK_MODE_COUNT when no targeted mode exists. */
    uint32_t targeted;
    /* Mode for unpaced or resize-transaction presents, or WUI_TK_VK_MODE_COUNT if a rebuild is
     * required. */
    uint32_t unpaced;
} wui_tk_vk_mode_plan;

typedef struct wui_tk_vk_stage_choice {
    /* Chosen display stage bit, or 0 when no supported stage is usable. */
    uint32_t display_stage;
    /* Combined stage query bitmask (display_stage plus optional QUEUE_END), or 0. */
    uint32_t query_stages;
    /* True when display_stage is REQUEST_DEQUEUED rather than a display scanout stage. */
    bool estimated;
} wui_tk_vk_stage_choice;

typedef struct wui_tk_vk_scaling_caps {
    uint32_t supported_scaling;
    uint32_t min_width;
    uint32_t min_height;
    uint32_t max_width;
    uint32_t max_height;
} wui_tk_vk_scaling_caps;

void wui_tk_vk_plan_modes(const wui_tk_vk_mode_caps *caps, bool unpaced,
                          wui_tk_vk_mode_plan *aplan);

uint32_t wui_tk_vk_mode_for_present(const wui_tk_vk_mode_plan *plan, bool unpaced,
                                    bool targeted, bool transaction);

bool wui_tk_vk_mode_accepts_target(uint32_t mode);

bool wui_tk_vk_present_carries_target(uint32_t current_mode, uint32_t next_mode, bool targeted);

bool wui_tk_vk_mode_is_vsync(uint32_t mode);

void wui_tk_vk_select_present_stages(uint32_t supported_stages, wui_tk_vk_stage_choice *out);

bool wui_tk_vk_can_use_stretch_scaling(bool maint1, const wui_tk_vk_scaling_caps *caps,
                                       uint32_t width, uint32_t height);

bool wui_tk_vk_can_scale_during_resize(bool swapchain_has_stretch,
                                       const wui_tk_vk_scaling_caps *caps,
                                       bool transaction, uint32_t swapchain_w,
                                       uint32_t swapchain_h, uint32_t req_w,
                                       uint32_t req_h);

bool wui_tk_vk_use_deferred_alloc(bool maint1, bool has_swapchain_flags_caps,
                                  uint32_t swapchain_supported_flags);

#endif /* WUI_TK_RENDER_GPU_VULKAN_PRESENT_POLICY_H */
