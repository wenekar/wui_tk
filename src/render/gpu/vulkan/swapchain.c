/* Vulkan 1.3 KHR swapchain target creation, resize, and teardown. */

#include "render/gpu/vulkan/internal.h"

#include <stdlib.h>
#include <string.h>

static bool select_surface_format(wui_tk_gpu_context *ctx, VkSurfaceKHR surface,
                                  VkSurfaceFormatKHR *out) {
    static const VkFormat preferred[4] = {
        VK_FORMAT_B8G8R8A8_UNORM,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_B8G8R8A8_SRGB,
        VK_FORMAT_R8G8B8A8_SRGB,
    };

    uint32_t count = 0u;
    if (ctx->vk.GetPhysicalDeviceSurfaceFormatsKHR(ctx->physical_device, surface, &count, NULL) != VK_SUCCESS ||
        count == 0u) {
        return false;
    }
    VkSurfaceFormatKHR *formats = (VkSurfaceFormatKHR *)calloc(count, sizeof(*formats));
    if (!formats) {
        return false;
    }
    if (ctx->vk.GetPhysicalDeviceSurfaceFormatsKHR(ctx->physical_device, surface, &count, formats) != VK_SUCCESS ||
        count == 0u) {
        free(formats);
        return false;
    }
    if (count == 1u && formats[0].format == VK_FORMAT_UNDEFINED) {
        *out = (VkSurfaceFormatKHR){ VK_FORMAT_B8G8R8A8_UNORM, formats[0].colorSpace };
        free(formats);
        return true;
    }
    for (size_t p = 0; p < sizeof(preferred) / sizeof(preferred[0]); p++) {
        for (uint32_t i = 0; i < count; i++) {
            if (formats[i].format == preferred[p] &&
                formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                *out = formats[i];
                free(formats);
                return true;
            }
        }
    }
    *out = formats[0];
    free(formats);
    return true;
}

static VkPresentModeKHR select_present_mode(wui_tk_gpu_context *ctx, VkSurfaceKHR surface,
                                            bool allow_tearing) {
    uint32_t count = 0u;
    if (!ctx->vk.GetPhysicalDeviceSurfacePresentModesKHR ||
        ctx->vk.GetPhysicalDeviceSurfacePresentModesKHR(ctx->physical_device, surface, &count, NULL) != VK_SUCCESS ||
        count == 0u) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    VkPresentModeKHR *modes = (VkPresentModeKHR *)calloc(count, sizeof(*modes));
    if (!modes) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    if (ctx->vk.GetPhysicalDeviceSurfacePresentModesKHR(ctx->physical_device, surface, &count, modes) != VK_SUCCESS) {
        free(modes);
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    VkPresentModeKHR chosen = VK_PRESENT_MODE_FIFO_KHR;
    if (allow_tearing) {
        for (uint32_t i = 0; i < count; i++) {
            if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) {
                chosen = VK_PRESENT_MODE_IMMEDIATE_KHR;
                break;
            }
        }
    }
    if (chosen == VK_PRESENT_MODE_FIFO_KHR) {
        for (uint32_t i = 0; i < count; i++) {
            if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) {
                chosen = VK_PRESENT_MODE_MAILBOX_KHR;
                break;
            }
        }
    }
    free(modes);
    return chosen;
}

void wui_tk_vk_target_destroy_swapchain(wui_tk_gpu_target *target) {
    if (!target || !target->ctx || !target->ctx->device) {
        return;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    VkDevice dev = ctx->device;

    for (uint32_t i = 0; i < target->image_count; i++) {
        if (target->views[i]) {
            ctx->vk.DestroyImageView(dev, target->views[i], NULL);
            target->views[i] = VK_NULL_HANDLE;
        }
        if (target->render_complete[i]) {
            ctx->vk.DestroySemaphore(dev, target->render_complete[i], NULL);
            target->render_complete[i] = VK_NULL_HANDLE;
        }
        target->images[i] = VK_NULL_HANDLE;
    }
    target->image_count = 0u;

    for (uint32_t i = 0; i < target->acquire_count; i++) {
        if (target->acquire_sems[i]) {
            ctx->vk.DestroySemaphore(dev, target->acquire_sems[i], NULL);
            target->acquire_sems[i] = VK_NULL_HANDLE;
        }
    }
    target->acquire_count = 0u;
    target->acquire_index = 0u;

    if (target->swapchain && ctx->vk.DestroySwapchainKHR) {
        ctx->vk.DestroySwapchainKHR(dev, target->swapchain, NULL);
        target->swapchain = VK_NULL_HANDLE;
    }
}

bool wui_tk_vk_target_ensure_swapchain(wui_tk_gpu_target *target, uint32_t req_w, uint32_t req_h) {
    wui_tk_gpu_context *ctx = target->ctx;
    if (!ctx->has_swapchain_ext || !ctx->vk.CreateSwapchainKHR ||
        !ctx->vk.GetPhysicalDeviceSurfaceCapabilitiesKHR) {
        return false;
    }

    if (!target->needs_rebuild && target->swapchain &&
        target->extent.width == req_w && target->extent.height == req_h) {
        return true;
    }

    if (target->surface_format.format == VK_FORMAT_UNDEFINED) {
        if (!select_surface_format(ctx, target->surface, &target->surface_format)) {
            return false;
        }
        target->present_mode = select_present_mode(ctx, target->surface, target->allow_tearing);
    }

    VkSurfaceCapabilitiesKHR caps;
    if (ctx->vk.GetPhysicalDeviceSurfaceCapabilitiesKHR(
            ctx->physical_device, target->surface, &caps) != VK_SUCCESS) {
        return false;
    }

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

    if (!target->needs_rebuild && target->swapchain &&
        target->extent.width == w && target->extent.height == h) {
        return true;
    }

    uint32_t min_images = caps.minImageCount > 3u ? caps.minImageCount : 3u;
    if (caps.maxImageCount > 0u && min_images > caps.maxImageCount) {
        min_images = caps.maxImageCount;
    }

    VkCompositeAlphaFlagBitsKHR alpha_flag = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) == 0u) {
        if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) != 0u) {
            alpha_flag = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
        } else if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) != 0u) {
            alpha_flag = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        }
    }

    target->capture_supported = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0u;

    VkSwapchainKHR old_swapchain = target->swapchain;
    VkSwapchainCreateInfoKHR scinfo = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = target->surface,
        .minImageCount = min_images,
        .imageFormat = target->surface_format.format,
        .imageColorSpace = target->surface_format.colorSpace,
        .imageExtent = { w, h },
        .imageArrayLayers = 1u,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                      (target->capture_supported ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u),
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
            : caps.currentTransform,
        .compositeAlpha = alpha_flag,
        .presentMode = target->present_mode,
        .clipped = VK_TRUE,
        .oldSwapchain = old_swapchain,
    };

    VkSwapchainKHR next_sc = VK_NULL_HANDLE;
    if (ctx->vk.CreateSwapchainKHR(ctx->device, &scinfo, NULL, &next_sc) != VK_SUCCESS) {
        return false;
    }

    if (ctx->submitted_serial > 0u) {
        (void)wui_tk_gpu_wait_serial(ctx, ctx->submitted_serial, UINT64_MAX);
    }
    if (ctx->vk.DeviceWaitIdle) {
        (void)ctx->vk.DeviceWaitIdle(ctx->device);
    }
    target->swapchain = VK_NULL_HANDLE;
    wui_tk_vk_target_destroy_swapchain(target);
    if (old_swapchain) {
        ctx->vk.DestroySwapchainKHR(ctx->device, old_swapchain, NULL);
    }

    target->swapchain = next_sc;
    target->extent = (VkExtent2D){ w, h };

    uint32_t count = WUI_TK_VK_SWAPCHAIN_IMAGES_MAX;
    if (ctx->vk.GetSwapchainImagesKHR(ctx->device, next_sc, &count, target->images) != VK_SUCCESS ||
        count == 0u) {
        wui_tk_vk_target_destroy_swapchain(target);
        return false;
    }
    target->image_count = count;

    VkSemaphoreCreateInfo sinfo = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    for (uint32_t i = 0; i < count; i++) {
        VkImageViewCreateInfo vinfo = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = target->images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = target->surface_format.format,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
        };
        if (ctx->vk.CreateImageView(ctx->device, &vinfo, NULL, &target->views[i]) != VK_SUCCESS ||
            ctx->vk.CreateSemaphore(ctx->device, &sinfo, NULL, &target->render_complete[i]) != VK_SUCCESS) {
            wui_tk_vk_target_destroy_swapchain(target);
            return false;
        }
    }

    uint32_t acq_count = count + 1u;
    if (acq_count > WUI_TK_VK_SWAPCHAIN_IMAGES_MAX + 2u) {
        acq_count = WUI_TK_VK_SWAPCHAIN_IMAGES_MAX + 2u;
    }
    for (uint32_t i = 0; i < acq_count; i++) {
        if (ctx->vk.CreateSemaphore(ctx->device, &sinfo, NULL, &target->acquire_sems[i]) != VK_SUCCESS) {
            wui_tk_vk_target_destroy_swapchain(target);
            return false;
        }
    }
    target->acquire_count = acq_count;
    target->acquire_index = 0u;
    target->needs_rebuild = false;

    if (wui_tk_vk_get_pipeline(ctx, target->surface_format.format) == VK_NULL_HANDLE) {
        wui_tk_vk_target_destroy_swapchain(target);
        return false;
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
    target->req_width = desc->width;
    target->req_height = desc->height;
    target->needs_rebuild = true;

    if (desc->width > 0u && desc->height > 0u) {
        if (!wui_tk_vk_target_ensure_swapchain(target, desc->width, desc->height)) {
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
    wui_tk_gpu_context *ctx = target->ctx;
    if (ctx && ctx->device) {
        if (ctx->submitted_serial > 0u) {
            (void)wui_tk_gpu_wait_serial(ctx, ctx->submitted_serial, UINT64_MAX);
        }
        if (ctx->vk.DeviceWaitIdle) {
            (void)ctx->vk.DeviceWaitIdle(ctx->device);
        }
        wui_tk_vk_buffer_destroy(ctx, &target->capture_readback);
        wui_tk_vk_target_destroy_swapchain(target);
    }
    if (ctx && ctx->instance && target->owns_surface && target->surface &&
        ctx->vk.DestroySurfaceKHR) {
        ctx->vk.DestroySurfaceKHR(ctx->instance, target->surface, NULL);
    }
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
        *out_width = target ? (target->extent.width > 0u ? target->extent.width : target->req_width) : 0u;
    }
    if (out_height) {
        *out_height = target ? (target->extent.height > 0u ? target->extent.height : target->req_height) : 0u;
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
    VkPresentModeKHR *modes = (VkPresentModeKHR *)calloc(count, sizeof(*modes));
    if (!modes) {
        return false;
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
    free(modes);
    return has_mailbox;
}
