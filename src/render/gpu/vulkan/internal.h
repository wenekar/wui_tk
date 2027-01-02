/* Internal Vulkan 1.3 declarations, function table, and state structures. */

#ifndef WUI_TK_RENDER_GPU_VULKAN_INTERNAL_H
#define WUI_TK_RENDER_GPU_VULKAN_INTERNAL_H

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif

#include "render/gpu/vulkan/present_policy.h"
#include "render/internal/gpu_image_resolve.h"

#include "base/spi/mutex.h"

#ifdef _WIN32
/* Win32 aliases this name, which the Vulkan function table also uses. */
#  undef CreateSemaphore
#  define WUI_TK_VK_HOST_TIME_DOMAIN VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR
typedef CONDITION_VARIABLE wui_tk_vk_cond;
typedef HANDLE wui_tk_vk_thread;
#else
#  define WUI_TK_VK_HOST_TIME_DOMAIN VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR
typedef pthread_cond_t wui_tk_vk_cond;
typedef pthread_t wui_tk_vk_thread;
#endif

#include <vulkan/vulkan.h>

#include "wui_tk/damage.h"
#include "wui_tk/gpu.h"
#include "base/spi/handle.h"

#include <stdatomic.h>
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
#define WUI_TK_VK_TIMING_RING_CAP 32u
#define WUI_TK_VK_TIMING_QUEUE_MAX 32u
#define WUI_TK_VK_TIMING_STAGES_MAX 4u
#define WUI_TK_VK_TIMING_DEFAULT_REFRESH_NS UINT64_C(16666667)
#define WUI_TK_VK_CAL_CACHE_MAX 4u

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
    PFN_vkCmdClearAttachments CmdClearAttachments;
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
    /* An upload, layout transition, or timeline wait is recorded in a command buffer that has
     * not been submitted yet; the slot state changes when the submission succeeds. */
    bool upload_recorded;
    bool wait_recorded;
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

typedef struct wui_tk_vk_cal_cache_entry {
    int64_t offset_ns;
    uint64_t deviation_ns;
    uint64_t domain_id;
    uint64_t timestamp_ns;
    VkTimeDomainKHR domain;
    uint32_t stage;
    bool valid;
} wui_tk_vk_cal_cache_entry;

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
    /* The presentation engine stretches the images to the surface during a live resize. */
    bool scaled;
    bool deferred_alloc;
    bool uses_maint1;
    bool capture_supported;
    uint64_t generation;

    bool uses_present_id2;
    bool uses_present_wait2;
    bool uses_timing;
    bool timing_estimated;
    bool timing_abs;
    bool timing_rel;
    bool timing_retired_failed;
    uint32_t display_stage;
    uint32_t query_stages;
    uint32_t timing_queue_size;
    uint32_t outstanding_timed;

    bool has_target_domain;
    VkTimeDomainKHR target_domain;
    uint64_t target_domain_id;
    VkPresentStageFlagsEXT target_domain_stage;
    uint64_t time_domains_counter;

    bool has_timing_props;
    uint64_t refresh_duration_ns;
    uint64_t refresh_interval_ns;
    uint64_t timing_props_counter;
    uint64_t prev_target_ns;

    wui_tk_vk_cal_cache_entry cal_cache[WUI_TK_VK_CAL_CACHE_MAX];
} wui_tk_vk_swapchain;

enum {
    WUI_TK_VK_TRACK_FREE = 0u,
    WUI_TK_VK_TRACK_SUBMITTING = 1u,
    WUI_TK_VK_TRACK_PENDING = 2u,
    WUI_TK_VK_TRACK_DONE = 3u
};

enum {
    WUI_TK_VK_WAITER_AUTO = 0u,
    WUI_TK_VK_WAITER_FALLBACK = 1u,
    WUI_TK_VK_WAITER_INLINE_ONLY = 2u
};

typedef struct wui_tk_vk_tracked_present {
    uint64_t present_id;
    uint64_t chain;
    uint64_t submit_ns;
    uint64_t target_ns;
    uint64_t frame_start_ns;
    uint64_t queue_done_ns;
    uint64_t acquire_wait_ns;
    uint64_t refresh_hint_ns;
    uint64_t token;
    void *cookie;
    wui_tk_gpu_present_hook hook;
    _Atomic uint32_t state;
    uint32_t mode;
    bool timed;
    bool report_complete;
    bool early_resolved;
    wui_tk_host_presentation early_info;
} wui_tk_vk_tracked_present;

typedef struct wui_tk_vk_cal_snapshot {
    int64_t offset_ns;
    uint64_t max_deviation_ns;
    VkTimeDomainKHR domain;
    uint64_t domain_id;
    uint32_t stage;
    uint64_t time_domains_counter;
    bool valid;
} wui_tk_vk_cal_snapshot;

typedef struct wui_tk_vk_cal_seqlock {
    _Atomic uint64_t seq;
    _Atomic int64_t offset_ns;
    _Atomic uint64_t max_deviation_ns;
    _Atomic uint32_t domain;
    _Atomic uint64_t domain_id;
    _Atomic uint32_t stage;
    _Atomic uint64_t time_domains_counter;
    _Atomic bool valid;
} wui_tk_vk_cal_seqlock;

typedef struct wui_tk_vk_timing_state {
    bool locks_initialized;
    wui_tk_mutex collect_lock;
    wui_tk_mutex waiter_mutex;
    wui_tk_vk_cond waiter_cond;
    wui_tk_vk_thread waiter_thread;
    bool waiter_started;
    bool waiter_stop;
    bool waiter_device_lost;

    uint64_t next_present_id;
    wui_tk_vk_tracked_present ring[WUI_TK_VK_TIMING_RING_CAP];

    VkPastPresentationTimingEXT past_timings[WUI_TK_VK_TIMING_RING_CAP];
    VkPresentStageTimeEXT past_stages[WUI_TK_VK_TIMING_RING_CAP * WUI_TK_VK_TIMING_STAGES_MAX];

    /* Waiter control state guarded by waiter_mutex. */
    VkSwapchainKHR active_swapchain;
    uint64_t active_chain;
    uint64_t active_tail_id;
    uint64_t active_tail_submit_ns;
    uint64_t active_refresh_ns;
    uint64_t earliest_hung_ns;
    bool active_use_wait2;
    bool active_has_pending;
    bool active_chain_aborted;
    bool retired_has_pending;

    _Atomic uint64_t waiter_busy_chain;
    _Atomic uint32_t active_outstanding_timed;
    _Atomic bool active_chain_aborted_atomic;
    _Atomic bool timing_props_dirty;
    _Atomic bool time_domains_dirty;

    wui_tk_vk_cal_seqlock cal_seqlock;

    /* White-box test controls (0 selects production defaults). */
    uint32_t waiter_mode;
    uint64_t test_slice_ns;
    uint64_t test_hung_bound_ns;
    uint64_t test_followup_ns;
    uint64_t test_qpc_freq;
    uint64_t test_cal_ttl_ns;
} wui_tk_vk_timing_state;

struct wui_tk_gpu_target {
    wui_tk_gpu_context *ctx;
    VkSurfaceKHR surface;
    bool owns_surface;
    bool transparent;
    bool allow_tearing;
    bool needs_rebuild;
    bool surface_lost;
    /* wui_tk_time_now_ns() of the last rebuild that VK_SUBOPTIMAL_KHR caused at this extent, or 0. */
    uint64_t suboptimal_ns;
    uint32_t req_width;
    uint32_t req_height;

    const wui_tk_gpu_present_hook *present_hook;
    uint64_t last_acquire_wait_ns;

    uint64_t last_serial;
    /* Timeline serial of the last capture copy into capture_readback if its wait did not finish. */
    uint64_t capture_last_serial;
    uint64_t next_chain_gen;

    wui_tk_vk_swapchain sc;
    wui_tk_vk_swapchain retired[WUI_TK_VK_RETIRE_MAX];
    uint32_t retire_count;

    wui_tk_vk_timing_state timing;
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
    bool prefer_fewer_images;
    bool present_id2;
    bool present_wait2;
    bool timing;
    bool timing_abs;
    bool timing_rel;
    bool calibrated;
    bool fifo_latest_ready;
    bool incremental_present;
    bool has_swapchain_flags_caps;
    _Atomic bool device_lost;
    /* White-box waiter collector mode inherited by newly created targets (WUI_TK_VK_WAITER_*). */
    uint32_t test_waiter_mode;
    /* White-box toggle that forces the single-output (!dualSrcBlend) grid fallback pipeline. */
    bool test_disable_dual_src;
    char description[256];

    VkPhysicalDeviceMemoryProperties mem_props;
    uint32_t max_image_dim;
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
    wui_tk_font_session *fonts;

    wui_tk_vk_offscreen offscreen;

    struct wui_tk_vk_grid_state *grid;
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

/* Records the loss that vr reports: of the device in ctx, or of the surface in target when
 * target is not NULL. Returns true when vr is VK_SUCCESS. */
bool wui_tk_vk_check(wui_tk_gpu_context *ctx, wui_tk_gpu_target *target, VkResult vr);

/* Submits one batch to the graphics queue. Returns false on failure and records a lost device. */
bool wui_tk_vk_queue_submit(wui_tk_gpu_context *ctx, const VkSubmitInfo2 *info);

bool wui_tk_vk_acquire_image(wui_tk_gpu_target *target, uint64_t wait_ns,
                             uint64_t *observed_completed,
                             uint32_t *out_image_index, uint32_t *out_acq_idx, VkResult *out_vr);
bool wui_tk_vk_acquire_present_slot(wui_tk_gpu_target *target, uint32_t image_index,
                                    uint64_t *observed_completed, uint32_t *out_pslot_idx);
void wui_tk_vk_mark_acquire_consumed(wui_tk_gpu_target *target, uint32_t acq_idx, uint64_t serial);
void wui_tk_vk_abandon_image(wui_tk_gpu_target *target, uint32_t image_index,
                             uint32_t acq_idx, uint64_t used_serial);
void wui_tk_vk_abandon_submitted_image(wui_tk_gpu_target *target, uint32_t image_index,
                                       uint32_t pslot_idx, uint64_t used_serial);
/* Presents image_index. damage lists the pixels that differ from the frame shown last and may
 * lie outside the image; NULL or a whole-surface damage reports every pixel. */
enum wui_tk_vk_present_status wui_tk_vk_present(wui_tk_gpu_target *target, uint32_t image_index,
                                                uint32_t pslot_idx, uint64_t submit_serial,
                                                const wui_tk_damage *damage,
                                                bool unpaced, bool transaction,
                                                const wui_tk_gpu_present_hook *hook);

/* ---- present_timing.c helpers ---- */

uint64_t wui_tk_vk_qpc_to_ns(uint64_t ticks, uint64_t freq);
uint64_t wui_tk_vk_ns_to_qpc(uint64_t ns, uint64_t freq);
uint64_t wui_tk_vk_timing_slice_ns(uint64_t refresh_ns);
uint64_t wui_tk_vk_timing_hung_bound_ns(uint64_t refresh_ns);
void wui_tk_vk_cal_publish(wui_tk_vk_cal_seqlock *sl, const wui_tk_vk_cal_snapshot *snap);
bool wui_tk_vk_cal_read(const wui_tk_vk_cal_seqlock *sl, wui_tk_vk_cal_snapshot *out);
bool wui_tk_vk_timing_encode_target(const wui_tk_gpu_target *target,
                                    const wui_tk_gpu_present_request *req,
                                    uint64_t *out_target_time,
                                    VkPresentTimingInfoFlagsEXT *out_flags);
bool wui_tk_vk_timing_init(wui_tk_gpu_target *target);
void wui_tk_vk_timing_destroy(wui_tk_gpu_target *target);
void wui_tk_vk_timing_lock_collect(wui_tk_gpu_target *target);
void wui_tk_vk_timing_unlock_collect(wui_tk_gpu_target *target);
bool wui_tk_vk_timing_trylock_collect(wui_tk_gpu_target *target);
void wui_tk_vk_timing_setup_swapchain(wui_tk_gpu_target *target, wui_tk_vk_swapchain *sc);
void wui_tk_vk_timing_refresh_ui_props(wui_tk_gpu_target *target);
void wui_tk_vk_timing_frame_start(wui_tk_gpu_target *target);
void wui_tk_vk_timing_collect_inline(wui_tk_gpu_target *target);
void wui_tk_vk_timing_collect_locked(wui_tk_gpu_target *target, uint64_t now_ns);
void wui_tk_vk_timing_collect_chain_locked(wui_tk_gpu_target *target, wui_tk_vk_swapchain *sc,
                                           bool is_retired, uint64_t now_ns);
void wui_tk_vk_timing_detach_chain_locked(wui_tk_gpu_target *target, uint64_t chain_gen);
void wui_tk_vk_timing_wait_busy_chain_clear(wui_tk_gpu_target *target, uint64_t chain_gen);
bool wui_tk_vk_timing_chain_has_pending_locked(const wui_tk_gpu_target *target, uint64_t chain_gen);
bool wui_tk_vk_timing_chain_is_busy(const wui_tk_gpu_target *target, uint64_t chain_gen);
void wui_tk_vk_timing_flush_chain_locked(wui_tk_gpu_target *target, uint64_t chain_gen,
                                         bool untracked);
void wui_tk_vk_timing_free_chain_entries_locked(wui_tk_gpu_target *target, uint64_t chain_gen);
void wui_tk_vk_timing_notify_retired_pending(wui_tk_gpu_target *target);
int32_t wui_tk_vk_timing_begin_present(wui_tk_gpu_target *target, uint64_t present_id,
                                       uint32_t mode, const wui_tk_gpu_present_hook *hook,
                                       const wui_tk_gpu_present_request *req,
                                       uint64_t acquire_wait_ns, bool *out_attach_timing);
void wui_tk_vk_timing_finish_present(wui_tk_gpu_target *target, int32_t ring_idx,
                                     uint64_t present_id, VkResult pres, uint64_t submit_ns,
                                     const wui_tk_gpu_present_hook *hook,
                                     const wui_tk_gpu_present_request *req,
                                     uint64_t acquire_wait_ns);
void wui_tk_vk_timing_stop_and_flush(wui_tk_gpu_target *target);

/* ---- frame.c helpers ---- */

typedef struct wui_tk_vk_wait_list {
    VkSemaphoreSubmitInfo inline_items[16];
    VkSemaphoreSubmitInfo *items;
    uint32_t count;
    uint32_t cap;
} wui_tk_vk_wait_list;

void wui_tk_vk_wait_list_init(wui_tk_vk_wait_list *list);
void wui_tk_vk_wait_list_release(wui_tk_vk_wait_list *list);
bool wui_tk_vk_wait_list_push(wui_tk_vk_wait_list *list, const VkSemaphoreSubmitInfo *info);

bool wui_tk_vk_flush_image_uploads(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                   VkCommandBuffer cmd);
void wui_tk_vk_commit_image_uploads(wui_tk_gpu_context *ctx);
void wui_tk_vk_abort_image_uploads(wui_tk_gpu_context *ctx);
bool wui_tk_vk_queue_image_wait(wui_tk_gpu_context *ctx, uint32_t idx,
                                wui_tk_vk_wait_list *waits);

/* ---- grid_frame.c helpers ---- */

typedef struct wui_tk_vk_grid_stats {
    uint32_t build_cmds;
    uint32_t instances;
    uint32_t draws;
    uint32_t pipeline_binds;
    uint32_t vbuf_binds;
    uint32_t desc_binds;
    uint32_t scissor_sets;
    uint32_t push_constants;
    bool used_dual_src;
} wui_tk_vk_grid_stats;

void wui_tk_vk_grid_destroy(wui_tk_gpu_context *ctx);
void wui_tk_vk_grid_idle(wui_tk_gpu_context *ctx);
void wui_tk_vk_grid_last_stats(const wui_tk_gpu_context *ctx, wui_tk_vk_grid_stats *out);
wui_tk_status wui_tk_vk_grid_begin_scene(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, VkFormat format, uint32_t slot_idx,
    uint32_t *out_total_insts, wui_tk_vk_wait_list *extra_waits);
bool wui_tk_vk_grid_record_uploads(
    wui_tk_gpu_context *ctx, VkCommandBuffer cmd, uint32_t slot_idx);
void wui_tk_vk_grid_record_draws(
    wui_tk_gpu_context *ctx, VkCommandBuffer cmd, VkFormat format,
    uint32_t width, uint32_t height, uint32_t slot_idx, uint32_t total_insts);
void wui_tk_vk_grid_commit_scene(wui_tk_gpu_context *ctx);
void wui_tk_vk_grid_abort_scene(wui_tk_gpu_context *ctx, bool uploads_recorded);

#endif /* WUI_TK_RENDER_GPU_VULKAN_INTERNAL_H */
