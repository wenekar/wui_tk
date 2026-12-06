/* Internal Vulkan 1.3 declarations, function table, and state structures. */

#ifndef WUI_TK_RENDER_GPU_VULKAN_INTERNAL_H
#define WUI_TK_RENDER_GPU_VULKAN_INTERNAL_H

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif

#include "render/gpu/vulkan/present_policy.h"
#include "render/internal/gpu_image_resolve.h"
#include <vulkan/vulkan.h>

#include "wui_tk/gpu.h"
#include "wui_tk/handle.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WUI_TK_VK_FRAME_SLOTS 3u
#define WUI_TK_VK_TEXTURE_ARRAY_COUNT 32u
#define WUI_TK_VK_SWAPCHAIN_IMAGES_MAX 16u
#define WUI_TK_VK_ACQUIRE_SEMS_MAX (WUI_TK_VK_SWAPCHAIN_IMAGES_MAX + 2u)
#define WUI_TK_VK_PRESENT_SLOTS_MAX (WUI_TK_VK_SWAPCHAIN_IMAGES_MAX + 2u)
#define WUI_TK_VK_RETIRE_MAX 4u
#define WUI_TK_VK_FENCE_TIMEOUT_NS UINT64_C(1000000000)

WUI_TK_STATIC_ASSERT(WUI_TK_VK_SWAPCHAIN_IMAGES_MAX <= 32u,
                     "views_ready bitmask must cover WUI_TK_VK_SWAPCHAIN_IMAGES_MAX");

typedef struct wui_tk_vk_fns {
    PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties;
    PFN_vkEnumerateInstanceLayerProperties EnumerateInstanceLayerProperties;
    PFN_vkCreateInstance CreateInstance;
    PFN_vkDestroyInstance DestroyInstance;
    PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices;
    PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties;
    PFN_vkGetPhysicalDeviceFeatures2 GetPhysicalDeviceFeatures2;
    PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties;
    PFN_vkCreateDevice CreateDevice;
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr;

    PFN_vkGetPhysicalDeviceSurfaceSupportKHR GetPhysicalDeviceSurfaceSupportKHR;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR GetPhysicalDeviceSurfacePresentModesKHR;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR GetPhysicalDeviceSurfaceFormatsKHR;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetPhysicalDeviceSurfaceCapabilitiesKHR;
    PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR GetPhysicalDeviceSurfaceCapabilities2KHR;
    PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR GetPhysicalDeviceCalibrateableTimeDomainsKHR;
    PFN_vkDestroySurfaceKHR DestroySurfaceKHR;

    PFN_vkDestroyDevice DestroyDevice;
    PFN_vkGetDeviceQueue GetDeviceQueue;
    PFN_vkDeviceWaitIdle DeviceWaitIdle;
    PFN_vkQueueWaitIdle QueueWaitIdle;
    PFN_vkQueueSubmit2 QueueSubmit2;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkFreeMemory FreeMemory;
    PFN_vkMapMemory MapMemory;
    PFN_vkUnmapMemory UnmapMemory;
    PFN_vkInvalidateMappedMemoryRanges InvalidateMappedMemoryRanges;
    PFN_vkCreateBuffer CreateBuffer;
    PFN_vkDestroyBuffer DestroyBuffer;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
    PFN_vkBindBufferMemory BindBufferMemory;
    PFN_vkCreateImage CreateImage;
    PFN_vkDestroyImage DestroyImage;
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements;
    PFN_vkBindImageMemory BindImageMemory;
    PFN_vkCreateImageView CreateImageView;
    PFN_vkDestroyImageView DestroyImageView;
    PFN_vkCreateDescriptorPool CreateDescriptorPool;
    PFN_vkDestroyDescriptorPool DestroyDescriptorPool;
    PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout;
    PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout;
    PFN_vkAllocateDescriptorSets AllocateDescriptorSets;
    PFN_vkFreeDescriptorSets FreeDescriptorSets;
    PFN_vkUpdateDescriptorSets UpdateDescriptorSets;
    PFN_vkCreatePipelineLayout CreatePipelineLayout;
    PFN_vkDestroyPipelineLayout DestroyPipelineLayout;
    PFN_vkCreateSampler CreateSampler;
    PFN_vkDestroySampler DestroySampler;
    PFN_vkCreatePipelineCache CreatePipelineCache;
    PFN_vkDestroyPipelineCache DestroyPipelineCache;
    PFN_vkCreateShaderModule CreateShaderModule;
    PFN_vkDestroyShaderModule DestroyShaderModule;
    PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines;
    PFN_vkDestroyPipeline DestroyPipeline;
    PFN_vkCreateCommandPool CreateCommandPool;
    PFN_vkDestroyCommandPool DestroyCommandPool;
    PFN_vkResetCommandPool ResetCommandPool;
    PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
    PFN_vkBeginCommandBuffer BeginCommandBuffer;
    PFN_vkEndCommandBuffer EndCommandBuffer;
    PFN_vkCmdPipelineBarrier2 CmdPipelineBarrier2;
    PFN_vkCmdClearColorImage CmdClearColorImage;
    PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage;
    PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer;
    PFN_vkCmdBeginRendering CmdBeginRendering;
    PFN_vkCmdEndRendering CmdEndRendering;
    PFN_vkCmdSetViewport CmdSetViewport;
    PFN_vkCmdSetScissor CmdSetScissor;
    PFN_vkCmdPushConstants CmdPushConstants;
    PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets;
    PFN_vkCmdBindVertexBuffers CmdBindVertexBuffers;
    PFN_vkCmdBindPipeline CmdBindPipeline;
    PFN_vkCmdDraw CmdDraw;
    PFN_vkCreateSemaphore CreateSemaphore;
    PFN_vkDestroySemaphore DestroySemaphore;
    PFN_vkGetSemaphoreCounterValue GetSemaphoreCounterValue;
    PFN_vkWaitSemaphores WaitSemaphores;
    PFN_vkCreateFence CreateFence;
    PFN_vkDestroyFence DestroyFence;
    PFN_vkResetFences ResetFences;
    PFN_vkGetFenceStatus GetFenceStatus;
    PFN_vkWaitForFences WaitForFences;

    PFN_vkCreateSwapchainKHR CreateSwapchainKHR;
    PFN_vkDestroySwapchainKHR DestroySwapchainKHR;
    PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR;
    PFN_vkAcquireNextImageKHR AcquireNextImageKHR;
    PFN_vkQueuePresentKHR QueuePresentKHR;
    PFN_vkReleaseSwapchainImagesKHR ReleaseSwapchainImagesKHR;
    PFN_vkGetCalibratedTimestampsKHR GetCalibratedTimestampsKHR;
    PFN_vkWaitForPresent2KHR WaitForPresent2KHR;
    PFN_vkSetSwapchainPresentTimingQueueSizeEXT SetSwapchainPresentTimingQueueSizeEXT;
    PFN_vkGetSwapchainTimingPropertiesEXT GetSwapchainTimingPropertiesEXT;
    PFN_vkGetSwapchainTimeDomainPropertiesEXT GetSwapchainTimeDomainPropertiesEXT;
    PFN_vkGetPastPresentationTimingEXT GetPastPresentationTimingEXT;
} wui_tk_vk_fns;

typedef struct wui_tk_vk_buffer {
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *mapped;
    size_t capacity;
    uint64_t handle_gen;
    bool is_coherent;
} wui_tk_vk_buffer;

typedef struct wui_tk_vk_image_slot {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkFormat format;
    VkImageLayout layout;
    uint32_t width;
    uint32_t height;
    uint64_t handle_gen;
    bool external;
    bool live;
    bool needs_upload;
    uint8_t *pending_pixels;
    size_t pending_bytes;
    VkSemaphore wait_semaphore;
    uint64_t wait_semaphore_value;
    bool wait_pending;
    /* An upload or layout transition is recorded in a command buffer that has not been submitted
     * yet; the slot state changes when the submission succeeds. */
    bool upload_recorded;
} wui_tk_vk_image_slot;

typedef struct wui_tk_vk_atlas_plane {
    wui_tk_vk_image_slot img;
    uint64_t serial;
    uint32_t req_w;
    uint32_t req_h;
    uint32_t req_fmt;
    uint8_t *pending_buf;
    size_t pending_cap;
    size_t pending_bytes;
    wui_tk_rect2i pending_rect;
    bool pending_full;
    bool needs_clear;
    bool dirty;
    bool retire_pending;
    /* The pending upload is recorded in a command buffer that has not been submitted yet, and
     * img was created for that command buffer when created_recorded is set. */
    bool upload_recorded;
    bool created_recorded;
} wui_tk_vk_atlas_plane;

typedef struct wui_tk_vk_retired_image {
    uint64_t retire_after_serial;
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    bool external;
} wui_tk_vk_retired_image;

typedef struct wui_tk_vk_pipeline_entry {
    VkFormat format;
    VkPipeline pipeline;
} wui_tk_vk_pipeline_entry;

typedef struct wui_tk_vk_transform_gpu {
    float mat[4];
    float extra[4];
} wui_tk_vk_transform_gpu;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_vk_transform_gpu) == 32,
                     "wui_tk_vk_transform_gpu must match 32-byte std430 layout");

typedef struct wui_tk_vk_buf_binding_cache {
    VkBuffer buffer;
    VkDeviceSize range;
    uint64_t gen;
} wui_tk_vk_buf_binding_cache;

typedef struct wui_tk_vk_img_binding_cache {
    VkImageView view;
    uint64_t gen;
} wui_tk_vk_img_binding_cache;

typedef struct wui_tk_vk_frame_slot {
    uint64_t submitted_serial;
    VkCommandPool cmd_pool;
    VkCommandBuffer cmd;
    VkDescriptorPool desc_pool;
    VkDescriptorSet desc_set;

    wui_tk_vk_buffer instances;
    wui_tk_vk_buffer transforms;
    wui_tk_vk_buffer clips;

    wui_tk_vk_buffer staging;
    size_t staging_used;

    wui_tk_vk_buf_binding_cache cached_bufs[3];
    wui_tk_vk_img_binding_cache cached_glyph_r8;
    wui_tk_vk_img_binding_cache cached_glyph_rgba;
    wui_tk_vk_img_binding_cache cached_textures[WUI_TK_VK_TEXTURE_ARRAY_COUNT];
} wui_tk_vk_frame_slot;

typedef struct wui_tk_vk_offscreen {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    uint32_t width;
    uint32_t height;
    wui_tk_vk_buffer readback;
} wui_tk_vk_offscreen;

enum {
    WUI_TK_VK_PSLOT_FREE = 0,
    WUI_TK_VK_PSLOT_PRESENTED = 1,
    WUI_TK_VK_PSLOT_SERIAL = 2,
    WUI_TK_VK_PSLOT_UNUSABLE = 3
};

typedef struct wui_tk_vk_present_slot {
    VkSemaphore render_done;
    VkFence fence;
    uint64_t gate_serial;
    uint8_t state;
} wui_tk_vk_present_slot;

typedef struct wui_tk_vk_swapchain {
    VkSwapchainKHR swapchain;
    VkSurfaceFormatKHR surface_format;
    VkExtent2D extent;

    uint32_t image_count;
    VkImage images[WUI_TK_VK_SWAPCHAIN_IMAGES_MAX];
    VkImageView views[WUI_TK_VK_SWAPCHAIN_IMAGES_MAX];
    uint32_t views_ready;

    uint32_t present_count;
    wui_tk_vk_present_slot present_slots[WUI_TK_VK_PRESENT_SLOTS_MAX];
    uint32_t present_cursor;

    uint32_t acquire_count;
    VkSemaphore acquire_sems[WUI_TK_VK_ACQUIRE_SEMS_MAX];
    uint64_t acquire_gate_serial[WUI_TK_VK_ACQUIRE_SEMS_MAX];
    bool acquire_in_flight[WUI_TK_VK_ACQUIRE_SEMS_MAX];
    uint32_t acquire_cursor;

    uint64_t deferred_release_serial[WUI_TK_VK_SWAPCHAIN_IMAGES_MAX];
    uint32_t deferred_release_mask;

    /* Highest timeline serial submitted against this swapchain (render and abandon submits). */
    uint64_t last_serial;

    wui_tk_vk_mode_plan mode_plan;
    uint32_t current_mode;
    wui_tk_vk_scaling_caps scaling_caps;
    bool stretch_scaling;
    bool deferred_alloc;
    bool uses_maint1;
    bool capture_supported;
    uint64_t generation;
} wui_tk_vk_swapchain;

struct wui_tk_gpu_target {
    wui_tk_gpu_context *ctx;
    VkSurfaceKHR surface;
    bool owns_surface;
    bool allow_tearing;
    bool needs_rebuild;
    uint32_t req_width;
    uint32_t req_height;

    uint64_t last_serial;
    /* Timeline serial of the last capture copy into capture_readback if its wait did not finish. */
    uint64_t capture_last_serial;
    uint64_t next_chain_gen;

    wui_tk_vk_swapchain sc;
    wui_tk_vk_swapchain retired[WUI_TK_VK_RETIRE_MAX];
    uint32_t retire_count;

    wui_tk_vk_buffer capture_readback;
};

struct wui_tk_gpu_context {
    void *vk_lib;
    PFN_vkGetInstanceProcAddr get_instance_proc_addr;
    wui_tk_vk_fns vk;

    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue graphics_queue;
    uint32_t graphics_queue_family;

    bool owns_instance;
    bool owns_device;
    bool is_software;
    bool has_surface_ext;
    bool has_swapchain_ext;
    bool has_dual_src_blend;
    bool caps2;
    bool surface_maint1;
    bool surface_maint1_khr;
    bool surface_maint1_ext;
    bool maint1;
    bool present_id2;
    bool present_wait2;
    bool timing;
    bool timing_abs;
    bool timing_rel;
    bool calibrated;
    bool fifo_latest_ready;
    bool has_swapchain_flags_caps;
    bool device_lost;
    char description[256];

    VkPhysicalDeviceMemoryProperties mem_props;
    VkDeviceSize copy_offset_align;
    uint64_t next_handle_gen;

    VkSemaphore frame_semaphore;
    uint64_t next_serial;
    uint64_t submitted_serial;

    VkSampler linear_sampler;
    VkDescriptorSetLayout desc_layout;
    VkPipelineLayout pipeline_layout;
    VkPipelineCache pipeline_cache;

    wui_tk_vk_pipeline_entry *pipelines;
    uint32_t pipeline_count;
    uint32_t pipeline_cap;

    wui_tk_vk_frame_slot slots[WUI_TK_VK_FRAME_SLOTS];

    wui_tk_slot_pool image_pool;
    wui_tk_vk_image_slot *image_slots;
    uint32_t image_slots_cap;

    wui_tk_vk_retired_image *retiring;
    uint32_t retiring_count;
    uint32_t retiring_cap;

    wui_tk_vk_image_slot fallback_white;
    wui_tk_vk_image_slot fallback_r8;
    wui_tk_vk_image_slot fallback_rgba_zero;

    wui_tk_vk_atlas_plane glyph_atlas;
    wui_tk_vk_atlas_plane glyph_atlas_rgba;

    wui_tk_gpu_image_resolve_fn image_resolve_fn;
    void *image_resolve_user;

    wui_tk_vk_offscreen offscreen;

#ifdef WUI_TK_ENABLE_CELL_GRID
    struct wui_tk_vk_grid_state *grid;
#endif
};

/* ---- device.c helpers ---- */

bool wui_tk_vk_is_srgb_format(VkFormat format);
uint32_t wui_tk_vk_memory_type(wui_tk_gpu_context *ctx, uint32_t type_bits, VkMemoryPropertyFlags want);
bool wui_tk_vk_buffer_ensure(wui_tk_gpu_context *ctx, wui_tk_vk_buffer *buf, size_t bytes, VkBufferUsageFlags usage);
bool wui_tk_vk_buffer_ensure_staging(wui_tk_gpu_context *ctx, wui_tk_vk_buffer *buf, size_t bytes);
bool wui_tk_vk_buffer_ensure_readback(wui_tk_gpu_context *ctx, wui_tk_vk_buffer *buf, size_t bytes);
void wui_tk_vk_buffer_invalidate(wui_tk_gpu_context *ctx, const wui_tk_vk_buffer *buf);
void wui_tk_vk_buffer_destroy(wui_tk_gpu_context *ctx, wui_tk_vk_buffer *buf);
bool wui_tk_vk_create_image_2d(wui_tk_gpu_context *ctx, uint32_t width, uint32_t height,
                               VkFormat format, VkImageUsageFlags usage,
                               wui_tk_vk_image_slot *out_slot);
void wui_tk_vk_destroy_image_slot(wui_tk_gpu_context *ctx, wui_tk_vk_image_slot *slot);
bool wui_tk_vk_retire_image_resources(wui_tk_gpu_context *ctx, uint64_t retire_serial,
                                      VkImage image, VkDeviceMemory memory, VkImageView view,
                                      bool external);
VkPipeline wui_tk_vk_get_pipeline(wui_tk_gpu_context *ctx, VkFormat format);
void wui_tk_vk_record_image_barrier(wui_tk_gpu_context *ctx, VkCommandBuffer cmd,
                                    VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
                                    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                                    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access);

/* ---- swapchain.c helpers ---- */

VkPresentModeKHR wui_tk_vk_mode_to_vk(uint32_t mode);
bool wui_tk_vk_mode_from_vk(VkPresentModeKHR vk_mode, uint32_t *out_mode);
bool wui_tk_vk_swapchain_flush_deferred_releases(wui_tk_gpu_target *target, uint64_t completed);
void wui_tk_vk_target_retire_pass(wui_tk_gpu_target *target);
bool wui_tk_vk_target_ensure_swapchain(wui_tk_gpu_target *target, uint32_t req_w, uint32_t req_h,
                                       bool unpaced, bool transaction);
bool wui_tk_vk_swapchain_ensure_view(wui_tk_gpu_target *target, uint32_t image_index);
void wui_tk_vk_target_destroy_swapchain(wui_tk_gpu_target *target);

/* ---- present.c helpers ---- */

enum wui_tk_vk_present_status {
    WUI_TK_VK_PRESENT_SHOWN = 0,
    WUI_TK_VK_PRESENT_NOT_SHOWN = 1
};

bool wui_tk_vk_acquire_image(wui_tk_gpu_target *target, uint64_t wait_ns,
                             uint32_t *out_image_index, uint32_t *out_acq_idx, VkResult *out_vr);
bool wui_tk_vk_acquire_present_slot(wui_tk_gpu_target *target, uint32_t image_index,
                                    uint32_t *out_pslot_idx);
void wui_tk_vk_mark_acquire_consumed(wui_tk_gpu_target *target, uint32_t acq_idx, uint64_t serial);
void wui_tk_vk_abandon_image(wui_tk_gpu_target *target, uint32_t image_index,
                             uint32_t acq_idx, uint64_t used_serial);
void wui_tk_vk_abandon_submitted_image(wui_tk_gpu_target *target, uint32_t image_index,
                                       uint32_t pslot_idx, uint64_t used_serial);
enum wui_tk_vk_present_status wui_tk_vk_present(wui_tk_gpu_target *target, uint32_t image_index,
                                                uint32_t pslot_idx, uint64_t submit_serial,
                                                bool unpaced, bool transaction);

#ifdef WUI_TK_ENABLE_CELL_GRID
/* ---- grid_frame.c helpers ---- */

void wui_tk_vk_grid_destroy(wui_tk_gpu_context *ctx);
void wui_tk_vk_grid_idle(wui_tk_gpu_context *ctx);
#endif

#endif /* WUI_TK_RENDER_GPU_VULKAN_INTERNAL_H */
