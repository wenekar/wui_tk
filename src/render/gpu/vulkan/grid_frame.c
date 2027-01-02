/* Vulkan 1.3 cell-grid, pixel-space UI, and CPU pixel presentation pipeline. */

#include "render/gpu/vulkan/internal.h"

#include "render/gpu/grid_build.h"
#include "render/gpu/vulkan/vulkan_grid_shaders_spv.h"
#include "render/internal/grid_draw.h"
#include "wui_tk/damage.h"
#include "wui_tk/geom.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GRID_ACQUIRE_WAIT_NS 2000000ULL
#define GRID_RESIZE_WAIT_NS 20000000ULL
#define GRID_TEXEL_FORMAT VK_FORMAT_B8G8R8A8_UNORM
#define GRID_DESC_POOL_SETS 64u
#define GRID_PIPE_SETS_MAX 8u
#define GRID_ALL_CHANNELS \
    (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | \
     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT)

enum grid_uber_mode {
    UBER_MODE_SOLID = WUI_TK_GPU_MODE_SOLID,
    UBER_MODE_ALPHA = WUI_TK_GPU_MODE_ALPHA,
    UBER_MODE_COLOR = WUI_TK_GPU_MODE_COLOR,
    UBER_MODE_IMAGE = WUI_TK_GPU_MODE_IMAGE,
    UBER_MODE_SUBPX = WUI_TK_GPU_MODE_SUBPX,
    UBER_MODE_IMAGE_LINEAR = WUI_TK_GPU_MODE_IMAGE_LINEAR,
    UBER_MODE_SHAPE_RRECT = 6u,
    UBER_MODE_SHAPE_CIRCLE = 7u,
    UBER_MODE_SHAPE_SHADOW = 8u,
    UBER_MODE_COPY = 9u
};

WUI_TK_STATIC_ASSERT(WUI_TK_GPU_SHAPE_ROUNDED == 1 &&
                     WUI_TK_GPU_SHAPE_CIRCLE == 2 &&
                     WUI_TK_GPU_SHAPE_SHADOW == 3,
                     "shape enum values must match ubershader mode offset");

struct grid_uber_inst {
    float rect[4];
    float params[4];
    float color[4];
    uint32_t mode;
    uint32_t blend;
    uint32_t extra0;
    uint32_t extra1;
};

WUI_TK_STATIC_ASSERT(sizeof(struct grid_uber_inst) == sizeof(struct wui_tk_gpu_glyph_inst),
                     "grid_uber_inst must match 64-byte glyph instance size");
WUI_TK_STATIC_ASSERT(offsetof(struct grid_uber_inst, rect) ==
                         offsetof(struct wui_tk_gpu_glyph_inst, rect) &&
                     offsetof(struct grid_uber_inst, params) ==
                         offsetof(struct wui_tk_gpu_glyph_inst, uv) &&
                     offsetof(struct grid_uber_inst, color) ==
                         offsetof(struct wui_tk_gpu_glyph_inst, color) &&
                     offsetof(struct grid_uber_inst, mode) ==
                         offsetof(struct wui_tk_gpu_glyph_inst, mode) &&
                     offsetof(struct grid_uber_inst, blend) ==
                         offsetof(struct wui_tk_gpu_glyph_inst, blend) &&
                     offsetof(struct grid_uber_inst, extra0) ==
                         offsetof(struct wui_tk_gpu_glyph_inst, pad),
                     "glyph instances must copy verbatim into grid_uber_inst");

enum grid_pipe_id {
    PIPE_UBER_DUAL = 0,
    PIPE_UBER_PREMUL = 1,
    PIPE_COPY = 2,
    PIPE_FB_BLEND = 3,
    PIPE_FB_BLEND_NONE_RCLIP = PIPE_FB_BLEND + WUI_TK_GPU_BLEND_COUNT,
    PIPE_FB_SUBPX = PIPE_FB_BLEND_NONE_RCLIP + 1,
    PIPE_COUNT = PIPE_FB_SUBPX + 3
};

struct grid_push_constants {
    float inv_viewport_size[2];
    uint32_t channel;
    uint32_t rclip_count;
    float rclip0_rect[4];
    float rclip0_radii[4];
    float rclip1_rect[4];
    float rclip1_radii[4];
};

WUI_TK_STATIC_ASSERT(sizeof(struct grid_push_constants) == 80 &&
                     offsetof(struct grid_push_constants, rclip0_rect) == 16,
                     "grid_push_constants must match grid_uber shader layout");

struct wui_tk_vk_grid_texture {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkDescriptorSet set;
    VkDescriptorPool pool;
    VkImageLayout layout;
    VkImageLayout prev_layout;
    wui_tk_vec2i size;
};

#ifdef WUI_TK_ENABLE_CELL_GRID
/* Damage that the swapchain images of one grid surface still miss. An image keeps the frame drawn
 * into it last, so redrawing pending[i] in image i gives the current frame. */
struct grid_image_damage {
    /* wui_tk_vk_swapchain.generation that pending describes, or 0 for none. */
    uint64_t chain;
    /* Frame properties outside the scene that change its pixels. */
    const wui_tk_font_session *fonts;
    uint64_t font_epoch;
    wui_tk_grid_font ui_font;
    uint32_t base;
    /* Changes since the frame that the presentation engine showed last. */
    wui_tk_damage unshown;
    struct wui_tk_gpu_slot_history slots;
    wui_tk_damage pending[WUI_TK_VK_SWAPCHAIN_IMAGES_MAX];
};

struct wui_tk_vk_grid_surface {
    wui_tk_gpu_context *ctx;
    wui_tk_gpu_target *target;
    const char *drop_reason;
    struct grid_image_damage damage;
    struct wui_tk_vk_grid_texture pixels;
    wui_tk_vec2i request_size;
    /* Highest timeline serial submitted by frames of this grid surface (covers pixels uploads). */
    uint64_t last_serial;
    struct wui_tk_vk_grid_surface *next;
};
#endif

struct wui_tk_vk_grid_pipe_set {
    VkFormat format;
    bool dual_src;
    VkPipeline pipelines[PIPE_COUNT];
};

struct wui_tk_vk_grid_ext_desc {
    VkDescriptorSet set;
    VkDescriptorPool pool;
    VkImageView view;
    uint64_t gen;
};

struct wui_tk_vk_grid_state {
    struct wui_tk_gpu_build build;

    VkDescriptorSetLayout desc_layout;
    VkPipelineLayout pipeline_layout;
    VkSampler sampler;

    VkDescriptorPool *desc_pools;
    uint32_t n_desc_pools;
    uint32_t cap_desc_pools;
    uint32_t desc_free;

    VkDescriptorSet fallback_white_set;
    VkDescriptorPool fallback_white_pool;

    struct wui_tk_vk_grid_pipe_set pipe_sets[GRID_PIPE_SETS_MAX];
    uint32_t n_pipe_sets;

    struct wui_tk_vk_grid_texture atlas;
    struct wui_tk_vk_grid_texture *images;
    int n_images;
    size_t *image_offsets;
    VkBufferImageCopy *copies;
    uint32_t cap_copies;

    struct wui_tk_vk_grid_ext_desc *gpu_descs[WUI_TK_VK_FRAME_SLOTS];
    uint32_t gpu_descs_cap[WUI_TK_VK_FRAME_SLOTS];
    VkDescriptorSet *resolved_gpu_sets;
    uint32_t resolved_gpu_sets_cap;

    wui_tk_vk_buffer grid_instances[WUI_TK_VK_FRAME_SLOTS];
    wui_tk_vk_buffer grid_uploads[WUI_TK_VK_FRAME_SLOTS];
    uint32_t next_slot;

    wui_tk_vk_grid_stats last_stats;
#ifdef WUI_TK_ENABLE_CELL_GRID
    struct wui_tk_vk_grid_surface *surfaces;
#endif
};

static void grid_wait_idle(wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->device) {
        return;
    }
    if (ctx->submitted_serial > 0u && ctx->frame_semaphore) {
        (void)wui_tk_gpu_wait_serial(ctx, ctx->submitted_serial, UINT64_MAX);
    } else if (ctx->vk.DeviceWaitIdle) {
        (void)ctx->vk.DeviceWaitIdle(ctx->device);
    }
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static void grid_surface_wait(wui_tk_gpu_context *ctx, const struct wui_tk_vk_grid_surface *gs) {
    if (!ctx || !ctx->device || !gs || gs->last_serial == 0u) {
        return;
    }
    if (!wui_tk_gpu_wait_serial(ctx, gs->last_serial, WUI_TK_VK_FENCE_TIMEOUT_NS)) {
        fprintf(stderr,
                "wui_tk vulkan: grid surface timeline wait timed out; "
                "falling back to device idle\n");
        if (ctx->vk.DeviceWaitIdle) {
            (void)ctx->vk.DeviceWaitIdle(ctx->device);
        }
    }
}
#endif

static bool desc_pool_add(wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g) {
    if (g->n_desc_pools == g->cap_desc_pools) {
        uint32_t cap = g->cap_desc_pools ? g->cap_desc_pools * 2u : 4u;
        VkDescriptorPool *pools =
            (VkDescriptorPool *)realloc(g->desc_pools, (size_t)cap * sizeof(*pools));
        if (!pools) {
            return false;
        }
        g->desc_pools = pools;
        g->cap_desc_pools = cap;
    }
    VkDescriptorPoolSize pool_size = {
        .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = GRID_DESC_POOL_SETS,
    };
    VkDescriptorPoolCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = GRID_DESC_POOL_SETS,
        .poolSizeCount = 1u,
        .pPoolSizes = &pool_size,
    };
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (ctx->vk.CreateDescriptorPool(ctx->device, &info, NULL, &pool) != VK_SUCCESS) {
        return false;
    }
    g->desc_pools[g->n_desc_pools++] = pool;
    g->desc_free = GRID_DESC_POOL_SETS;
    return true;
}

static bool desc_set_alloc(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    VkDescriptorSet *set, VkDescriptorPool *pool) {
    if (g->desc_free > 0u && g->n_desc_pools > 0u) {
        VkDescriptorPool tail = g->desc_pools[g->n_desc_pools - 1u];
        VkDescriptorSetAllocateInfo info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = tail,
            .descriptorSetCount = 1u,
            .pSetLayouts = &g->desc_layout,
        };
        if (ctx->vk.AllocateDescriptorSets(ctx->device, &info, set) == VK_SUCCESS) {
            g->desc_free--;
            *pool = tail;
            return true;
        }
    }
    for (uint32_t i = 0u; i + 1u < g->n_desc_pools; i++) {
        VkDescriptorSetAllocateInfo info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = g->desc_pools[i],
            .descriptorSetCount = 1u,
            .pSetLayouts = &g->desc_layout,
        };
        if (ctx->vk.AllocateDescriptorSets(ctx->device, &info, set) == VK_SUCCESS) {
            *pool = g->desc_pools[i];
            return true;
        }
    }
    if (!desc_pool_add(ctx, g)) {
        return false;
    }
    VkDescriptorPool tail = g->desc_pools[g->n_desc_pools - 1u];
    VkDescriptorSetAllocateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = tail,
        .descriptorSetCount = 1u,
        .pSetLayouts = &g->desc_layout,
    };
    if (ctx->vk.AllocateDescriptorSets(ctx->device, &info, set) != VK_SUCCESS) {
        return false;
    }
    g->desc_free--;
    *pool = tail;
    return true;
}

static void texture_drop_image(wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_texture *t) {
    VkDevice device = ctx->device;
    if (t->view) {
        ctx->vk.DestroyImageView(device, t->view, NULL);
    }
    if (t->image) {
        ctx->vk.DestroyImage(device, t->image, NULL);
    }
    if (t->memory) {
        ctx->vk.FreeMemory(device, t->memory, NULL);
    }
    VkDescriptorSet set = t->set;
    VkDescriptorPool pool = t->pool;
    *t = (struct wui_tk_vk_grid_texture){ .set = set, .pool = pool };
}

static bool texture_make_image(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    struct wui_tk_vk_grid_texture *t, wui_tk_vec2i size) {
    VkDevice device = ctx->device;
    if ((uint32_t)size.x > ctx->max_image_dim || (uint32_t)size.y > ctx->max_image_dim) {
        return false;
    }
    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = GRID_TEXEL_FORMAT,
        .extent = { (uint32_t)size.x, (uint32_t)size.y, 1u },
        .mipLevels = 1u,
        .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (ctx->vk.CreateImage(device, &image_info, NULL, &t->image) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements reqs;
    ctx->vk.GetImageMemoryRequirements(device, t->image, &reqs);
    uint32_t mem_type = wui_tk_vk_memory_type(
        ctx, reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mem_type == UINT32_MAX) {
        return false;
    }
    VkMemoryAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = reqs.size,
        .memoryTypeIndex = mem_type,
    };
    if (ctx->vk.AllocateMemory(device, &alloc_info, NULL, &t->memory) != VK_SUCCESS ||
        ctx->vk.BindImageMemory(device, t->image, t->memory, 0u) != VK_SUCCESS) {
        return false;
    }
    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = t->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = GRID_TEXEL_FORMAT,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
    };
    if (ctx->vk.CreateImageView(device, &view_info, NULL, &t->view) != VK_SUCCESS) {
        return false;
    }
    if (!t->set && !desc_set_alloc(ctx, g, &t->set, &t->pool)) {
        return false;
    }
    VkDescriptorImageInfo sampled = {
        .sampler = g->sampler,
        .imageView = t->view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = t->set,
        .dstBinding = 0u,
        .descriptorCount = 1u,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &sampled,
    };
    ctx->vk.UpdateDescriptorSets(device, 1u, &write, 0u, NULL);
    t->size = size;
    t->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    t->prev_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static bool texture_ensure_surface(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    const struct wui_tk_vk_grid_surface *gs, struct wui_tk_vk_grid_texture *t,
    wui_tk_vec2i size) {
    if (t->image && wui_tk_vec2i_eq(t->size, size)) {
        return true;
    }
    if (t->image) {
        if (gs) {
            grid_surface_wait(ctx, gs);
        } else {
            grid_wait_idle(ctx);
        }
        texture_drop_image(ctx, t);
    }
    if (texture_make_image(ctx, g, t, size)) {
        return true;
    }
    texture_drop_image(ctx, t);
    return false;
}
#endif

static bool texture_ensure(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    struct wui_tk_vk_grid_texture *t, wui_tk_vec2i size) {
    if (t->image && wui_tk_vec2i_eq(t->size, size)) {
        return true;
    }
    if (t->image) {
        grid_wait_idle(ctx);
        texture_drop_image(ctx, t);
    }
    if (texture_make_image(ctx, g, t, size)) {
        return true;
    }
    texture_drop_image(ctx, t);
    return false;
}

static void texture_destroy(wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_texture *t) {
    texture_drop_image(ctx, t);
    if (t->set && t->pool && ctx->vk.FreeDescriptorSets) {
        ctx->vk.FreeDescriptorSets(ctx->device, t->pool, 1u, &t->set);
    }
    *t = (struct wui_tk_vk_grid_texture){0};
}

static VkPipelineColorBlendAttachmentState blend_attachment(int blend, bool dual_src) {
    if (dual_src) {
        return (VkPipelineColorBlendAttachmentState){
            .blendEnable = VK_TRUE,
            .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR,
            .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask = GRID_ALL_CHANNELS,
        };
    }
    if (blend == -2) {
        /* Fallback rounded-clip BLEND_NONE blends src.rgb over dst using rclip_cov in alpha. */
        return (VkPipelineColorBlendAttachmentState){
            .blendEnable = VK_TRUE,
            .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
            .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask = GRID_ALL_CHANNELS,
        };
    }
    VkPipelineColorBlendAttachmentState a = {
        .blendEnable = (blend >= 0 && blend != WUI_TK_GPU_BLEND_NONE) ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = GRID_ALL_CHANNELS,
    };
    if (blend == WUI_TK_GPU_BLEND_ADDITIVE) {
        a.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        a.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        a.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    } else if (blend == WUI_TK_GPU_BLEND_MULTIPLY) {
        a.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        a.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    }
    return a;
}

static const VkVertexInputAttributeDescription UBER_ATTRIBS[] = {
    { 0u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(struct grid_uber_inst, rect) },
    { 1u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(struct grid_uber_inst, params) },
    { 2u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(struct grid_uber_inst, color) },
    { 3u, 0u, VK_FORMAT_R32G32B32A32_UINT, (uint32_t)offsetof(struct grid_uber_inst, mode) },
};

static VkPipeline pipeline_make(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    VkShaderModule vert, VkShaderModule frag,
    int blend, bool dual_src, VkColorComponentFlags mask, VkFormat format) {
    uint32_t srgb_encode = wui_tk_vk_is_srgb_format(format) ? 1u : 0u;
    VkSpecializationMapEntry spec_entry = {
        .constantID = 0u,
        .offset = 0u,
        .size = sizeof(srgb_encode),
    };
    VkSpecializationInfo spec_info = {
        .mapEntryCount = 1u,
        .pMapEntries = &spec_entry,
        .dataSize = sizeof(srgb_encode),
        .pData = &srgb_encode,
    };
    VkPipelineShaderStageCreateInfo stages[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vert,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = frag,
            .pName = "main",
            .pSpecializationInfo = &spec_info,
        },
    };
    VkVertexInputBindingDescription binding = {
        .binding = 0u,
        .stride = (uint32_t)sizeof(struct grid_uber_inst),
        .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
    };
    VkPipelineVertexInputStateCreateInfo input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1u,
        .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount =
            (uint32_t)(sizeof(UBER_ATTRIBS) / sizeof(UBER_ATTRIBS[0])),
        .pVertexAttributeDescriptions = UBER_ATTRIBS,
    };
    VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo viewport = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1u,
        .scissorCount = 1u,
    };
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineColorBlendAttachmentState attachment = blend_attachment(blend, dual_src);
    attachment.colorWriteMask = mask;
    VkPipelineColorBlendStateCreateInfo color_blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1u,
        .pAttachments = &attachment,
    };
    const VkDynamicState dynamic_states[] = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR
    };
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2u,
        .pDynamicStates = dynamic_states,
    };
    VkPipelineRenderingCreateInfo rendering = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1u,
        .pColorAttachmentFormats = &format,
    };
    VkGraphicsPipelineCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = &rendering,
        .stageCount = 2u,
        .pStages = stages,
        .pVertexInputState = &input,
        .pInputAssemblyState = &assembly,
        .pViewportState = &viewport,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pColorBlendState = &color_blend,
        .pDynamicState = &dynamic,
        .layout = g->pipeline_layout,
    };
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (ctx->vk.CreateGraphicsPipelines(
            ctx->device, ctx->pipeline_cache, 1u, &info, NULL, &pipeline) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return pipeline;
}

static void pipe_set_destroy(wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_pipe_set *ps) {
    for (int i = 0; i < PIPE_COUNT; i++) {
        if (ps->pipelines[i]) {
            ctx->vk.DestroyPipeline(ctx->device, ps->pipelines[i], NULL);
            ps->pipelines[i] = VK_NULL_HANDLE;
        }
    }
    ps->format = VK_FORMAT_UNDEFINED;
    ps->dual_src = false;
}

static void pipelines_destroy(wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g) {
    for (uint32_t i = 0u; i < g->n_pipe_sets; i++) {
        pipe_set_destroy(ctx, &g->pipe_sets[i]);
    }
    g->n_pipe_sets = 0u;
}

static struct wui_tk_vk_grid_pipe_set *pipelines_ensure(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g, VkFormat format) {
    bool want_dual = ctx->has_dual_src_blend && !ctx->test_disable_dual_src;
    for (uint32_t i = 0u; i < g->n_pipe_sets; i++) {
        if (g->pipe_sets[i].format == format && g->pipe_sets[i].dual_src == want_dual) {
            return &g->pipe_sets[i];
        }
    }
    if (g->n_pipe_sets >= GRID_PIPE_SETS_MAX) {
        grid_wait_idle(ctx);
        pipelines_destroy(ctx, g);
    }

    if (ctx->pipeline_cache == VK_NULL_HANDLE && ctx->vk.CreatePipelineCache) {
        VkPipelineCacheCreateInfo pcinfo = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
        };
        (void)ctx->vk.CreatePipelineCache(ctx->device, &pcinfo, NULL, &ctx->pipeline_cache);
    }

    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule frag_fast = VK_NULL_HANDLE;
    VkShaderModule frag_single = VK_NULL_HANDLE;
    VkShaderModule frag_dual = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vinfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = grid_uber_vert_spv_size,
        .pCode = grid_uber_vert_spv,
    };
    VkShaderModuleCreateInfo ffinfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = grid_uber_frag_fast_spv_size,
        .pCode = grid_uber_frag_fast_spv,
    };
    bool ok = ctx->vk.CreateShaderModule(ctx->device, &vinfo, NULL, &vert) == VK_SUCCESS &&
              ctx->vk.CreateShaderModule(ctx->device, &ffinfo, NULL, &frag_fast) == VK_SUCCESS;
    if (ok && want_dual) {
        VkShaderModuleCreateInfo fdinfo = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = grid_uber_frag_dual_spv_size,
            .pCode = grid_uber_frag_dual_spv,
        };
        ok = ctx->vk.CreateShaderModule(ctx->device, &fdinfo, NULL, &frag_dual) == VK_SUCCESS;
    } else if (ok) {
        VkShaderModuleCreateInfo fsinfo = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = grid_uber_frag_spv_size,
            .pCode = grid_uber_frag_spv,
        };
        ok = ctx->vk.CreateShaderModule(ctx->device, &fsinfo, NULL, &frag_single) == VK_SUCCESS;
    }

    struct wui_tk_vk_grid_pipe_set *ps = &g->pipe_sets[g->n_pipe_sets];
    memset(ps, 0, sizeof(*ps));

    if (ok) {
        ps->pipelines[PIPE_COPY] = pipeline_make(
            ctx, g, vert, frag_fast, -1, false, GRID_ALL_CHANNELS, format);
        ok = (ps->pipelines[PIPE_COPY] != VK_NULL_HANDLE);
    }
    if (ok && want_dual) {
        ps->pipelines[PIPE_UBER_DUAL] = pipeline_make(
            ctx, g, vert, frag_dual, WUI_TK_GPU_BLEND_PREMUL, true, GRID_ALL_CHANNELS, format);
        /* Keep a lean single-output PREMUL pipeline (without the Gaussian shadow loop or
         * dual-source outputs) so full-screen fills and premul-only frames run at full ROP
         * rate and register occupancy before lazily promoting to PIPE_UBER_DUAL. */
        ps->pipelines[PIPE_UBER_PREMUL] = pipeline_make(
            ctx, g, vert, frag_fast, WUI_TK_GPU_BLEND_PREMUL, false, GRID_ALL_CHANNELS, format);
        ok = (ps->pipelines[PIPE_UBER_DUAL] != VK_NULL_HANDLE &&
              ps->pipelines[PIPE_UBER_PREMUL] != VK_NULL_HANDLE);
    } else if (ok) {
        for (int b = 0; b < WUI_TK_GPU_BLEND_COUNT && ok; b++) {
            ps->pipelines[PIPE_FB_BLEND + b] = pipeline_make(
                ctx, g, vert, frag_single, b, false, GRID_ALL_CHANNELS, format);
            ok = (ps->pipelines[PIPE_FB_BLEND + b] != VK_NULL_HANDLE);
        }
        if (ok) {
            ps->pipelines[PIPE_FB_BLEND_NONE_RCLIP] = pipeline_make(
                ctx, g, vert, frag_single, -2, false, GRID_ALL_CHANNELS, format);
            ok = (ps->pipelines[PIPE_FB_BLEND_NONE_RCLIP] != VK_NULL_HANDLE);
        }
        const VkColorComponentFlags masks[3] = {
            VK_COLOR_COMPONENT_R_BIT,
            VK_COLOR_COMPONENT_G_BIT,
            VK_COLOR_COMPONENT_B_BIT,
        };
        for (int c = 0; c < 3 && ok; c++) {
            ps->pipelines[PIPE_FB_SUBPX + c] = pipeline_make(
                ctx, g, vert, frag_single, WUI_TK_GPU_BLEND_PREMUL, false, masks[c], format);
            ok = (ps->pipelines[PIPE_FB_SUBPX + c] != VK_NULL_HANDLE);
        }
    }

    if (frag_dual) {
        ctx->vk.DestroyShaderModule(ctx->device, frag_dual, NULL);
    }
    if (frag_single) {
        ctx->vk.DestroyShaderModule(ctx->device, frag_single, NULL);
    }
    if (frag_fast) {
        ctx->vk.DestroyShaderModule(ctx->device, frag_fast, NULL);
    }
    if (vert) {
        ctx->vk.DestroyShaderModule(ctx->device, vert, NULL);
    }
    if (!ok) {
        pipe_set_destroy(ctx, ps);
        return NULL;
    }
    ps->format = format;
    ps->dual_src = want_dual;
    g->n_pipe_sets++;
    return ps;
}

static struct wui_tk_vk_grid_state *grid_state_get(wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->device) {
        return NULL;
    }
    if (ctx->grid) {
        return ctx->grid;
    }

    struct wui_tk_vk_grid_state *g =
        (struct wui_tk_vk_grid_state *)calloc(1u, sizeof(*g));
    if (!g) {
        return NULL;
    }
    if (!wui_tk_gpu_build_init(&g->build)) {
        wui_tk_gpu_build_release(&g->build);
        free(g);
        return NULL;
    }

    VkDevice device = ctx->device;
    VkDescriptorSetLayoutBinding binding = {
        .binding = 0u,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1u,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkDescriptorSetLayoutCreateInfo desc_layout = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1u,
        .pBindings = &binding,
    };
    VkPushConstantRange push = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .size = sizeof(struct grid_push_constants),
    };
    VkSamplerCreateInfo sampler = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    if (ctx->vk.CreateDescriptorSetLayout(device, &desc_layout, NULL, &g->desc_layout) != VK_SUCCESS) {
        goto fail;
    }
    VkPipelineLayoutCreateInfo pl_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1u,
        .pSetLayouts = &g->desc_layout,
        .pushConstantRangeCount = 1u,
        .pPushConstantRanges = &push,
    };
    if (ctx->vk.CreatePipelineLayout(device, &pl_info, NULL, &g->pipeline_layout) != VK_SUCCESS ||
        ctx->vk.CreateSampler(device, &sampler, NULL, &g->sampler) != VK_SUCCESS) {
        goto fail;
    }
    if (!desc_set_alloc(ctx, g, &g->fallback_white_set, &g->fallback_white_pool)) {
        goto fail;
    }
    {
        VkDescriptorImageInfo white_info = {
            .sampler = g->sampler,
            .imageView = ctx->fallback_white.view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkWriteDescriptorSet write = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = g->fallback_white_set,
            .dstBinding = 0u,
            .descriptorCount = 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &white_info,
        };
        ctx->vk.UpdateDescriptorSets(device, 1u, &write, 0u, NULL);
    }
    ctx->grid = g;
    return g;

fail:
    for (uint32_t i = 0u; i < g->n_desc_pools; i++) {
        if (g->desc_pools[i]) {
            ctx->vk.DestroyDescriptorPool(device, g->desc_pools[i], NULL);
        }
    }
    free(g->desc_pools);
    if (g->sampler) ctx->vk.DestroySampler(device, g->sampler, NULL);
    if (g->pipeline_layout) ctx->vk.DestroyPipelineLayout(device, g->pipeline_layout, NULL);
    if (g->desc_layout) ctx->vk.DestroyDescriptorSetLayout(device, g->desc_layout, NULL);
    wui_tk_gpu_build_release(&g->build);
    free(g);
    return NULL;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static struct wui_tk_vk_grid_state *grid_state_ensure(wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->device || !ctx->has_swapchain_ext ||
        !ctx->vk.AcquireNextImageKHR || !ctx->vk.QueuePresentKHR) {
        return NULL;
    }
    return grid_state_get(ctx);
}

static void grid_surface_release_internal(struct wui_tk_vk_grid_surface *gs) {
    if (!gs) {
        return;
    }
    wui_tk_gpu_context *ctx = gs->ctx;
    if (ctx) {
        /* Wait only on this grid surface's own submissions rather than the entire context. */
        grid_surface_wait(ctx, gs);
        texture_destroy(ctx, &gs->pixels);
        wui_tk_gpu_target_destroy(gs->target);
        if (ctx->grid) {
            for (struct wui_tk_vk_grid_surface **pp = &ctx->grid->surfaces;
                 *pp; pp = &(*pp)->next) {
                if (*pp == gs) {
                    *pp = gs->next;
                    break;
                }
            }
        }
    }
    wui_tk_gpu_slot_history_release(&gs->damage.slots);
    *gs = (struct wui_tk_vk_grid_surface){0};
}
#endif

void wui_tk_vk_grid_destroy(wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->grid) {
        return;
    }
    struct wui_tk_vk_grid_state *g = ctx->grid;
#ifdef WUI_TK_ENABLE_CELL_GRID
    while (g->surfaces) {
        struct wui_tk_vk_grid_surface *gs = g->surfaces;
        grid_surface_release_internal(gs);
    }
#endif
    for (uint32_t i = 0u; i < WUI_TK_VK_FRAME_SLOTS; i++) {
        wui_tk_vk_buffer_destroy(ctx, &g->grid_instances[i]);
        wui_tk_vk_buffer_destroy(ctx, &g->grid_uploads[i]);
        free(g->gpu_descs[i]);
    }
    free(g->resolved_gpu_sets);
    texture_destroy(ctx, &g->atlas);
    for (int i = 0; i < g->n_images; i++) {
        texture_destroy(ctx, &g->images[i]);
    }
    free(g->images);
    free(g->image_offsets);
    free(g->copies);
    pipelines_destroy(ctx, g);
    for (uint32_t i = 0u; i < g->n_desc_pools; i++) {
        if (g->desc_pools[i]) {
            ctx->vk.DestroyDescriptorPool(ctx->device, g->desc_pools[i], NULL);
        }
    }
    free(g->desc_pools);
    if (g->sampler) ctx->vk.DestroySampler(ctx->device, g->sampler, NULL);
    if (g->pipeline_layout) ctx->vk.DestroyPipelineLayout(ctx->device, g->pipeline_layout, NULL);
    if (g->desc_layout) ctx->vk.DestroyDescriptorSetLayout(ctx->device, g->desc_layout, NULL);
    wui_tk_gpu_build_release(&g->build);
    free(g);
    ctx->grid = NULL;
}

void wui_tk_vk_grid_idle(wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->grid) {
        return;
    }
    struct wui_tk_vk_grid_state *g = ctx->grid;
    for (uint32_t i = 0u; i < WUI_TK_VK_FRAME_SLOTS; i++) {
        wui_tk_vk_buffer_destroy(ctx, &g->grid_uploads[i]);
    }
}

void wui_tk_vk_grid_last_stats(const wui_tk_gpu_context *ctx, wui_tk_vk_grid_stats *out) {
    if (!out) {
        return;
    }
    if (!ctx || !ctx->grid) {
        memset(out, 0, sizeof(*out));
        return;
    }
    *out = ctx->grid->last_stats;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static wui_tk_gpu_grid_status grid_drop(struct wui_tk_vk_grid_surface *gs, const char *reason) {
    gs->drop_reason = reason;
    return WUI_TK_GPU_GRID_DROPPED;
}

const char *wui_tk_vk_grid_drop_reason(const wui_tk_grid_surface *surface) {
    const struct wui_tk_vk_grid_surface *gs = surface->gpu;
    return gs && gs->drop_reason ? gs->drop_reason : "GPU dropped frame";
}

void wui_tk_gpu_grid_surface_free(void *gpu_state) {
    struct wui_tk_vk_grid_surface *gs = (struct wui_tk_vk_grid_surface *)gpu_state;
    if (!gs) {
        return;
    }
    grid_surface_release_internal(gs);
    free(gs);
}

static struct wui_tk_vk_grid_surface *grid_surface_of(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g, wui_tk_grid_surface *s) {
    struct wui_tk_vk_grid_surface *gs = (struct wui_tk_vk_grid_surface *)s->gpu;
    if (gs && gs->ctx == ctx) {
        return gs;
    }
    if (gs && gs->ctx) {
        grid_surface_release_internal(gs);
    }
    if (!gs) {
        gs = (struct wui_tk_vk_grid_surface *)calloc(1u, sizeof(*gs));
        if (!gs) {
            return NULL;
        }
    }
    gs->ctx = ctx;
    gs->next = g->surfaces;
    g->surfaces = gs;
    s->gpu = gs;
    return gs;
}

static bool slot_acquire(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    uint64_t wait_ns, uint32_t *out_idx, uint64_t *out_completed) {
    if (ctx->slots[g->next_slot].submitted_serial == 0u) {
        uint32_t idx = g->next_slot;
        g->next_slot = (idx + 1u) % WUI_TK_VK_FRAME_SLOTS;
        *out_idx = idx;
        if (out_completed) {
            *out_completed = 0u;
        }
        return true;
    }
    uint64_t completed = wui_tk_gpu_completed_serial(ctx);
    for (uint32_t i = 0u; i < WUI_TK_VK_FRAME_SLOTS; i++) {
        uint32_t idx = (g->next_slot + i) % WUI_TK_VK_FRAME_SLOTS;
        if (ctx->slots[idx].submitted_serial == 0u ||
            completed >= ctx->slots[idx].submitted_serial) {
            g->next_slot = (idx + 1u) % WUI_TK_VK_FRAME_SLOTS;
            *out_idx = idx;
            if (out_completed) {
                *out_completed = completed;
            }
            return true;
        }
    }
    uint32_t idx = g->next_slot;
    uint64_t need = ctx->slots[idx].submitted_serial;
    if (wait_ns > 0u && wui_tk_gpu_wait_serial(ctx, need, wait_ns)) {
        g->next_slot = (idx + 1u) % WUI_TK_VK_FRAME_SLOTS;
        *out_idx = idx;
        if (out_completed) {
            *out_completed = need;
        }
        return true;
    }
    return false;
}
#endif /* WUI_TK_ENABLE_CELL_GRID */

struct barriers {
    VkImageMemoryBarrier2 inline_list[4];
    VkImageMemoryBarrier2 *list;
    uint32_t n;
    uint32_t cap;
    bool failed;
};

static void barriers_release(struct barriers *bs) {
    if (bs->list && bs->list != bs->inline_list) {
        free(bs->list);
    }
    *bs = (struct barriers){0};
}

static void layout_use(
    VkImageLayout layout, VkPipelineStageFlags2 *stage, VkAccessFlags2 *access) {
    switch (layout) {
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        *stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        *access = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        break;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
        *stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        *access = VK_ACCESS_2_SHADER_READ_BIT;
        break;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        *stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        *access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        break;
    default:
        *stage = VK_PIPELINE_STAGE_2_NONE;
        *access = VK_ACCESS_2_NONE;
        break;
    }
}

static VkImageMemoryBarrier2 image_barrier(
    VkImage image, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
    };
    layout_use(from, &barrier.srcStageMask, &barrier.srcAccessMask);
    layout_use(to, &barrier.dstStageMask, &barrier.dstAccessMask);
    return barrier;
}

static void barriers_add(
    struct barriers *bs, struct wui_tk_vk_grid_texture *t, VkImageLayout to) {
    if (t->layout == to || bs->failed) {
        return;
    }
    if (!bs->list) {
        bs->list = bs->inline_list;
        bs->cap = (uint32_t)(sizeof(bs->inline_list) / sizeof(bs->inline_list[0]));
    }
    if (bs->n == bs->cap) {
        uint32_t cap = bs->cap * 2u;
        VkImageMemoryBarrier2 *list =
            (VkImageMemoryBarrier2 *)malloc((size_t)cap * sizeof(*list));
        if (!list) {
            bs->failed = true;
            return;
        }
        memcpy(list, bs->list, (size_t)bs->n * sizeof(*list));
        if (bs->list != bs->inline_list) {
            free(bs->list);
        }
        bs->list = list;
        bs->cap = cap;
    }
    bs->list[bs->n++] = image_barrier(t->image, t->layout, to);
    t->layout = to;
}

static bool barriers_flush(
    wui_tk_gpu_context *ctx, VkCommandBuffer cmd, struct barriers *bs) {
    if (bs->failed) {
        return false;
    }
    if (!bs->n) {
        return true;
    }
    VkDependencyInfo info = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = bs->n,
        .pImageMemoryBarriers = bs->list,
    };
    ctx->vk.CmdPipelineBarrier2(cmd, &info);
    bs->n = 0u;
    return true;
}

static wui_tk_rect2i scale_scissor_to_extent(
    wui_tk_rect2i r, wui_tk_vec2i canvas, VkExtent2D extent) {
    if (canvas.x <= 0 || canvas.y <= 0 || extent.width == 0u || extent.height == 0u) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    int64_t x0 = ((int64_t)r.x * (int64_t)extent.width) / (int64_t)canvas.x;
    int64_t y0 = ((int64_t)r.y * (int64_t)extent.height) / (int64_t)canvas.y;
    int64_t x1 = (((int64_t)(r.x + r.width) * (int64_t)extent.width) + (int64_t)canvas.x - 1) /
                 (int64_t)canvas.x;
    int64_t y1 = (((int64_t)(r.y + r.height) * (int64_t)extent.height) + (int64_t)canvas.y - 1) /
                 (int64_t)canvas.y;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)extent.width) x1 = (int64_t)extent.width;
    if (y1 > (int64_t)extent.height) y1 = (int64_t)extent.height;
    if (x1 <= x0 || y1 <= y0) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    return wui_tk_rect2i_make((int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0));
}

static void set_scissor(wui_tk_gpu_context *ctx, VkCommandBuffer cmd, wui_tk_rect2i r) {
    VkRect2D scissor = {
        .offset = { r.x, r.y },
        .extent = { (uint32_t)r.width, (uint32_t)r.height },
    };
    ctx->vk.CmdSetScissor(cmd, 0u, 1u, &scissor);
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static const wui_tk_gpu_target_desc *frame_drawable_desc(const wui_tk_framebuffer *fb) {
    wui_tk_framebuffer *mfb = (wui_tk_framebuffer *)(void *)fb;
    if (!mfb->drawable && mfb->acquire) {
        mfb->drawable = mfb->acquire(mfb->acquire_ud);
    }
    return (const wui_tk_gpu_target_desc *)mfb->drawable;
}

static bool grid_target_prepare(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    struct wui_tk_vk_grid_surface *gs, const wui_tk_gpu_target_desc *td,
    wui_tk_vec2i size, bool transaction) {
    if (!td || !td->vk_surface) {
        return false;
    }
    if (!gs->target || (void *)gs->target->surface != td->vk_surface) {
        wui_tk_gpu_target_destroy(gs->target);
        gs->target = NULL;
        gs->damage.chain = 0u;
        wui_tk_gpu_target_desc d = *td;
        /* Without a size the target makes its swapchain below, and a surface that rejects it
         * leaves a target that holds the reason. */
        d.width = 0u;
        d.height = 0u;
        d.owns_vk_surface = false;
        gs->target = wui_tk_gpu_target_create(ctx, &d);
        if (!gs->target) {
            return false;
        }
    }
    gs->target->allow_tearing = td->allow_tearing;
    if (gs->target->transparent != td->transparent) {
        gs->target->transparent = td->transparent;
        gs->target->needs_rebuild = true;
    }
    wui_tk_vk_timing_frame_start(gs->target);
    if (!wui_tk_vk_target_ensure_swapchain(
            gs->target, (uint32_t)size.x, (uint32_t)size.y, td->allow_tearing, transaction)) {
        return false;
    }
    if (!pipelines_ensure(ctx, g, gs->target->sc.surface_format.format)) {
        return false;
    }
    gs->request_size = size;
    return true;
}

static bool grid_swapchain_acquire(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    struct wui_tk_vk_grid_surface *gs, wui_tk_vec2i size,
    bool unpaced, bool transaction, uint64_t wait_ns, uint64_t *observed_completed,
    uint32_t *out_image_index, uint32_t *out_acq_idx) {
    wui_tk_gpu_target *t = gs->target;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!t->sc.swapchain || t->sc.acquire_count == 0u) {
            return false;
        }
        VkResult vr = VK_SUCCESS;
        if (wui_tk_vk_acquire_image(
                t, wait_ns, observed_completed, out_image_index, out_acq_idx, &vr)) {
            return true;
        }
        if (vr == VK_ERROR_OUT_OF_DATE_KHR && attempt == 0) {
            if (!wui_tk_vk_target_ensure_swapchain(
                    t, (uint32_t)size.x, (uint32_t)size.y, unpaced, transaction) ||
                !pipelines_ensure(ctx, g, t->sc.surface_format.format)) {
                return false;
            }
        } else {
            return false;
        }
    }
    return false;
}

static bool target_uses_stretch(const wui_tk_gpu_target *t, wui_tk_vec2i canvas) {
    return t->sc.stretch_scaling &&
           (t->sc.extent.width != (uint32_t)canvas.x ||
            t->sc.extent.height != (uint32_t)canvas.y);
}

static wui_tk_vec2i target_bounds(const wui_tk_gpu_target *t, wui_tk_vec2i canvas) {
    if (target_uses_stretch(t, canvas)) {
        return canvas;
    }
    return wui_tk_vec2i_make(
        canvas.x < (int32_t)t->sc.extent.width ? canvas.x : (int32_t)t->sc.extent.width,
        canvas.y < (int32_t)t->sc.extent.height ? canvas.y : (int32_t)t->sc.extent.height);
}

static void damage_merge(wui_tk_damage *into, const wui_tk_damage *from) {
    if (!from || wui_tk_damage_is_all(from)) {
        wui_tk_damage_add_all(into);
        return;
    }
    for (int32_t i = 0; i < from->count; i++) {
        wui_tk_damage_add(into, from->rects[i]);
    }
}

/* Returns the changes of frame since the previous frame of the surface, or NULL when they are not
 * known. Embedded slots report changes separately. A GPU image can change without a scene edit. */
static const wui_tk_damage *frame_damage(
    const wui_tk_framebuffer *fb, const wui_tk_gpu_grid_frame *frame) {
    if (fb->fresh || fb->transaction || frame->repaint || frame->grid || frame->graphics ||
        frame->behind_text || frame->behind_cells ||
        !frame->ui || !wui_tk_scene_is_valid(frame->ui)) {
        return NULL;
    }
    return frame->ui_damage;
}

/* Adds the changes of frame to every image of the surface. Runs for each frame, also for one that
 * is dropped later, because the next frame reports only the changes after this one. */
static void image_damage_add_frame(
    struct wui_tk_vk_grid_surface *gs, const wui_tk_framebuffer *fb,
    const wui_tk_gpu_grid_frame *frame) {
    struct grid_image_damage *d = &gs->damage;
    uint64_t epoch = 0u;
    if (frame->fonts) {
        (void)wui_tk_font_get_epoch(frame->fonts, &epoch);
    }
    const wui_tk_damage *changes = frame_damage(fb, frame);
    if (d->fonts != frame->fonts || d->font_epoch != epoch || d->base != frame->base ||
        d->ui_font.size_pt != frame->ui_font.size_pt ||
        d->ui_font.scale_120 != frame->ui_font.scale_120) {
        changes = NULL;
    }
    wui_tk_damage combined;
    if (frame->grid_slot_count || d->slots.count ||
        (changes && !(frame->ui->scene_flags & WUI_TK_SCENE_FLAG_NO_GPU_IMAGES))) {
        wui_tk_damage_reset(&combined);
        wui_tk_gpu_external_damage(&d->slots, frame, fb->size, &combined);
        if (changes) {
            damage_merge(&combined, changes);
            changes = &combined;
        }
    }
    d->fonts = frame->fonts;
    d->font_epoch = epoch;
    d->ui_font = frame->ui_font;
    d->base = frame->base;
    damage_merge(&d->unshown, changes);
    for (uint32_t i = 0u; gs->target && i < gs->target->sc.image_count; i++) {
        damage_merge(&d->pending[i], changes);
    }
}

static void image_damage_add_all(struct wui_tk_vk_grid_surface *gs) {
    wui_tk_damage_add_all(&gs->damage.unshown);
    for (uint32_t i = 0u; i < WUI_TK_VK_SWAPCHAIN_IMAGES_MAX; i++) {
        wui_tk_damage_add_all(&gs->damage.pending[i]);
    }
}

/* Returns the rectangles to redraw in image image_index, or NULL to redraw all of it. Loading the
 * old pixels pays off only while most of them stay. */
static const wui_tk_damage *image_damage_region(
    const struct wui_tk_vk_grid_surface *gs, uint32_t image_index, wui_tk_vec2i canvas,
    wui_tk_damage *storage) {
    const wui_tk_vk_swapchain *sc = &gs->target->sc;
    const wui_tk_damage *pending = &gs->damage.pending[image_index];
    if (wui_tk_damage_is_all(pending) || sc->extent.width != (uint32_t)canvas.x ||
        sc->extent.height != (uint32_t)canvas.y) {
        return NULL;
    }
    int64_t area = 0;
    *storage = (wui_tk_damage){0};
    for (int32_t i = 0; i < pending->count; i++) {
        wui_tk_rect2i r = pending->rects[i];
        if (wui_tk_rect2i_clip(&r, canvas)) {
            storage->rects[storage->count++] = r;
            area += (int64_t)r.width * r.height;
        }
    }
    return area <= (int64_t)canvas.x * canvas.y / 2 ? storage : NULL;
}

/* A swapchain image held for one frame. */
struct grid_image {
    uint32_t index;
    uint32_t acquire;
    bool held;
};

static bool grid_image_acquire(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    struct wui_tk_vk_grid_surface *gs, const wui_tk_framebuffer *fb,
    const wui_tk_gpu_target_desc *td, uint64_t wait_ns, uint64_t *observed_completed,
    struct grid_image *img) {
    if (!grid_target_prepare(ctx, g, gs, td, fb->size, fb->transaction) ||
        !grid_swapchain_acquire(ctx, g, gs, fb->size, td->allow_tearing, fb->transaction,
                                wait_ns, observed_completed, &img->index, &img->acquire)) {
        return false;
    }
    img->held = true;
    if (gs->damage.chain != gs->target->sc.generation) {
        gs->damage.chain = gs->target->sc.generation;
        image_damage_add_all(gs);
    }
    return true;
}

/* Gives back an image that no submitted frame uses. Its pixels are undefined afterwards. */
static void grid_image_abandon(struct wui_tk_vk_grid_surface *gs, struct grid_image *img) {
    if (img->held) {
        wui_tk_vk_abandon_image(gs->target, img->index, img->acquire, 0u);
        wui_tk_damage_add_all(&gs->damage.pending[img->index]);
        img->held = false;
    }
}

static bool frame_begin(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot) {
    if (ctx->vk.ResetCommandPool(ctx->device, slot->cmd_pool, 0u) != VK_SUCCESS) {
        return false;
    }
    VkCommandBufferBeginInfo info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    return ctx->vk.BeginCommandBuffer(slot->cmd, &info) == VK_SUCCESS;
}

/* A solid, unclipped background replaces every pixel inside the damage
 * scissor. The previous contents outside the damage must still be loaded. */
static bool begins_with_opaque_background(
    const struct wui_tk_gpu_build *b, wui_tk_vec2i canvas) {
    if (!b->n_cmds) {
        return false;
    }
    const struct wui_tk_gpu_cmd *c = &b->cmds[0];
    if (!c->count || c->kind != WUI_TK_GPU_CMD_GLYPH || c->stream != WUI_TK_GPU_ST_UI ||
        c->rclip >= 0 || !wui_tk_rect2i_eq(c->scissor, wui_tk_rect2i_make(0, 0, canvas.x, canvas.y))) {
        return false;
    }
    const struct wui_tk_gpu_glyph_inst *in =
        (const struct wui_tk_gpu_glyph_inst *)(const void *)b->streams[c->stream].data + c->start;
    return in->mode == WUI_TK_GPU_MODE_SOLID && in->blend == WUI_TK_GPU_BLEND_PREMUL &&
           in->color[3] == 1.0f && in->rect[0] == 0.0f && in->rect[1] == 0.0f &&
           in->rect[2] == (float)canvas.x && in->rect[3] == (float)canvas.y;
}

/* Begins rendering into image, which is in layout from. VK_IMAGE_LAYOUT_UNDEFINED discards its
 * pixels and fills it with clear, unless clear is NULL. Any other layout keeps the pixels; region
 * then lists the rectangles to clear unless an opaque background covers them. */
static void pass_begin_view(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g, VkCommandBuffer cmd,
    VkImage image, VkImageView view, VkImageLayout from, VkExtent2D extent, wui_tk_vec2i canvas,
    bool stretch_scale, const VkClearColorValue *clear, const wui_tk_damage *region) {
    const bool keep = from != VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageMemoryBarrier2 to_target = image_barrier(
        image, from, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    to_target.srcStageMask |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (keep) {
        to_target.dstAccessMask |= VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
    }
    VkDependencyInfo dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1u,
        .pImageMemoryBarriers = &to_target,
    };
    ctx->vk.CmdPipelineBarrier2(cmd, &dep);

    VkRenderingAttachmentInfo color = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = keep    ? VK_ATTACHMENT_LOAD_OP_LOAD
                  : clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
                          : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    if (clear) {
        color.clearValue.color = *clear;
    }
    VkRenderingInfo rendering = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = { .extent = extent },
        .layerCount = 1u,
        .colorAttachmentCount = 1u,
        .pColorAttachments = &color,
    };
    ctx->vk.CmdBeginRendering(cmd, &rendering);
    if (keep && clear && region && region->count > 0 &&
        !begins_with_opaque_background(&g->build, canvas)) {
        const VkClearAttachment fill = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .clearValue.color = *clear,
        };
        VkClearRect rects[WUI_TK_DAMAGE_MAX_RECTS];
        for (int32_t i = 0; i < region->count; i++) {
            const wui_tk_rect2i r = region->rects[i];
            rects[i] = (VkClearRect){
                .rect = { { r.x, r.y }, { (uint32_t)r.width, (uint32_t)r.height } },
                .layerCount = 1u,
            };
        }
        ctx->vk.CmdClearAttachments(cmd, 1u, &fill, (uint32_t)region->count, rects);
    }

    /* During maintenance1 STRETCH scaling, draw the logical canvas into the old swapchain extent
     * so the presentation engine stretches it back to the live window size. */
    VkViewport viewport = {
        .width = stretch_scale ? (float)extent.width : (float)canvas.x,
        .height = stretch_scale ? (float)extent.height : (float)canvas.y,
        .maxDepth = 1.0f,
    };
    ctx->vk.CmdSetViewport(cmd, 0u, 1u, &viewport);
    struct grid_push_constants push = {
        .inv_viewport_size = { 2.0f / (float)canvas.x, 2.0f / (float)canvas.y },
        .channel = 0u,
        .rclip_count = 0u,
    };
    ctx->vk.CmdPushConstants(
        cmd, g->pipeline_layout,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        0u, (uint32_t)sizeof(push), &push);
}

static void pass_begin(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g, VkCommandBuffer cmd,
    const wui_tk_gpu_target *t, uint32_t image_index, wui_tk_vec2i canvas,
    const VkClearColorValue *clear, const wui_tk_damage *region) {
    pass_begin_view(ctx, g, cmd, t->sc.images[image_index], t->sc.views[image_index],
                    region ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_UNDEFINED,
                    t->sc.extent, canvas, target_uses_stretch(t, canvas), clear, region);
}

/* SUBMIT_NOT_PRESENTED reports a frame whose command buffer runs although the presentation
 * engine did not show its image, so its uploads take effect like those of a presented frame. */
enum frame_submit_result {
    SUBMIT_FAILED,
    SUBMIT_PRESENTED,
    SUBMIT_NOT_PRESENTED
};

static enum frame_submit_result frame_submit(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_surface *gs, wui_tk_vk_frame_slot *slot,
    uint32_t image_index, uint32_t acq_idx, uint64_t *observed_completed,
    const VkSemaphoreSubmitInfo *extra_waits, uint32_t extra_wait_count,
    const wui_tk_damage *damage, bool unpaced, bool transaction,
    const wui_tk_gpu_present_hook *hook) {
    wui_tk_gpu_target *t = gs->target;
    ctx->vk.CmdEndRendering(slot->cmd);
    VkImageMemoryBarrier2 to_present = image_barrier(
        t->sc.images[image_index],
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    VkDependencyInfo dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1u,
        .pImageMemoryBarriers = &to_present,
    };
    ctx->vk.CmdPipelineBarrier2(slot->cmd, &dep);
    if (ctx->vk.EndCommandBuffer(slot->cmd) != VK_SUCCESS) {
        wui_tk_vk_abandon_image(t, image_index, acq_idx, 0u);
        return SUBMIT_FAILED;
    }

    uint32_t pslot_idx = 0u;
    if (!wui_tk_vk_acquire_present_slot(t, image_index, observed_completed, &pslot_idx)) {
        wui_tk_vk_abandon_image(t, image_index, acq_idx, 0u);
        return SUBMIT_FAILED;
    }

    uint64_t serial = ctx->next_serial++;
    VkSemaphore acq_sem = t->sc.acquire_sems[acq_idx];
    VkSemaphore render_sem = t->sc.present_slots[pslot_idx].render_done;
    VkCommandBufferSubmitInfo cinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = slot->cmd,
    };
    VkSemaphoreSubmitInfo waits_inline[17];
    VkSemaphoreSubmitInfo *waits = waits_inline;
    if (extra_wait_count > 16u) {
        size_t n_waits = (size_t)extra_wait_count + 1u;
        if (n_waits == 0u || n_waits > SIZE_MAX / sizeof(*waits)) {
            wui_tk_vk_abandon_image(t, image_index, acq_idx, 0u);
            return SUBMIT_FAILED;
        }
        waits = (VkSemaphoreSubmitInfo *)malloc(n_waits * sizeof(*waits));
        if (!waits) {
            wui_tk_vk_abandon_image(t, image_index, acq_idx, 0u);
            return SUBMIT_FAILED;
        }
    }
    waits[0] = (VkSemaphoreSubmitInfo){
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = acq_sem,
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };
    if (extra_wait_count > 0u) {
        memcpy(&waits[1], extra_waits, (size_t)extra_wait_count * sizeof(*extra_waits));
    }
    VkSemaphoreSubmitInfo sigs[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = render_sem,
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        },
        {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = ctx->frame_semaphore,
            .value = serial,
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        },
    };
    VkSubmitInfo2 sinfo = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = 1u + extra_wait_count,
        .pWaitSemaphoreInfos = waits,
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &cinfo,
        .signalSemaphoreInfoCount = 2u,
        .pSignalSemaphoreInfos = sigs,
    };
    bool submitted = wui_tk_vk_queue_submit(ctx, &sinfo);
    if (waits != waits_inline) {
        free(waits);
    }
    if (!submitted) {
        wui_tk_vk_abandon_image(t, image_index, acq_idx, 0u);
        return SUBMIT_FAILED;
    }
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    gs->last_serial = serial;
    wui_tk_vk_mark_acquire_consumed(t, acq_idx, serial);

    if (wui_tk_vk_present(t, image_index, pslot_idx, serial, damage, unpaced, transaction, hook) ==
        WUI_TK_VK_PRESENT_SHOWN) {
        return SUBMIT_PRESENTED;
    }
    return SUBMIT_NOT_PRESENTED;
}
#endif /* WUI_TK_ENABLE_CELL_GRID */

static bool images_reserve(struct wui_tk_vk_grid_state *g, int n) {
    if (n <= g->n_images) {
        return true;
    }
    struct wui_tk_vk_grid_texture *textures =
        (struct wui_tk_vk_grid_texture *)realloc(g->images, (size_t)n * sizeof(*textures));
    if (!textures) {
        return false;
    }
    g->images = textures;
    size_t *offsets = (size_t *)realloc(g->image_offsets, (size_t)n * sizeof(*offsets));
    if (!offsets) {
        return false;
    }
    g->image_offsets = offsets;
    memset(textures + g->n_images, 0, (size_t)(n - g->n_images) * sizeof(*textures));
    memset(offsets + g->n_images, 0, (size_t)(n - g->n_images) * sizeof(*offsets));
    g->n_images = n;
    return true;
}

static bool textures_sync(wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g) {
    const struct wui_tk_gpu_build *b = &g->build;
    const wui_tk_vec2i atlas_size = wui_tk_vec2i_make(b->atlas.size, b->atlas.size);
    if (!texture_ensure(ctx, g, &g->atlas, atlas_size) || !images_reserve(g, b->n_images)) {
        return false;
    }
    for (int i = 0; i < b->n_images; i++) {
        if (b->images[i].frame == b->frame &&
            !texture_ensure(ctx, g, &g->images[i], b->images[i].size)) {
            return false;
        }
    }
    return true;
}

static bool uploads_stage(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g, uint32_t slot_idx) {
    const struct wui_tk_gpu_build *b = &g->build;
    size_t total = b->atlas.stage_used;
    for (int i = 0; i < b->n_images; i++) {
        if (!wui_tk_gpu_image_needs_upload(b, i)) {
            continue;
        }
        g->image_offsets[i] = total;
        total += (size_t)b->images[i].size.x * (size_t)b->images[i].size.y * 4u;
    }
    if (!total) {
        return true;
    }
    if (b->atlas.n_uploads > g->cap_copies) {
        VkBufferImageCopy *copies = (VkBufferImageCopy *)realloc(
            g->copies, (size_t)b->atlas.n_uploads * sizeof(*copies));
        if (!copies) {
            return false;
        }
        g->copies = copies;
        g->cap_copies = b->atlas.n_uploads;
    }
    if (!wui_tk_vk_buffer_ensure(
            ctx, &g->grid_uploads[slot_idx], total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
        return false;
    }
    uint8_t *dst = (uint8_t *)g->grid_uploads[slot_idx].mapped;
    if (b->atlas.stage_used) {
        memcpy(dst, b->atlas.stage, b->atlas.stage_used);
    }
    for (int i = 0; i < b->n_images; i++) {
        if (wui_tk_gpu_image_needs_upload(b, i)) {
            memcpy(dst + g->image_offsets[i], b->images[i].pixels,
                   (size_t)b->images[i].size.x * (size_t)b->images[i].size.y * 4u);
        }
    }
    return true;
}

static bool uploads_record(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    VkCommandBuffer cmd, uint32_t slot_idx) {
    const struct wui_tk_gpu_build *b = &g->build;
    struct barriers barriers = {0};

    /* Snapshot pre-record layouts so aborting an unsubmitted command buffer restores the
     * true GPU layout instead of dropping the next frame's WAR barrier to UNDEFINED. */
    g->atlas.prev_layout = g->atlas.layout;
    for (int i = 0; i < b->n_images; i++) {
        g->images[i].prev_layout = g->images[i].layout;
    }

    if (b->atlas.n_uploads) {
        barriers_add(&barriers, &g->atlas, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    }
    for (int i = 0; i < b->n_images; i++) {
        if (wui_tk_gpu_image_needs_upload(b, i)) {
            barriers_add(&barriers, &g->images[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        }
    }
    if (!barriers_flush(ctx, cmd, &barriers)) {
        barriers_release(&barriers);
        return false;
    }

    VkBuffer upload_buf = g->grid_uploads[slot_idx].buffer;
    if (b->atlas.n_uploads) {
        for (uint32_t i = 0u; i < b->atlas.n_uploads; i++) {
            const struct wui_tk_gpu_upload *u = &b->atlas.uploads[i];
            g->copies[i] = (VkBufferImageCopy){
                .bufferOffset = u->offset,
                .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
                .imageOffset = { u->x, u->y, 0 },
                .imageExtent = { u->w, u->h, 1u },
            };
        }
        ctx->vk.CmdCopyBufferToImage(
            cmd, upload_buf, g->atlas.image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b->atlas.n_uploads, g->copies);
    }
    for (int i = 0; i < b->n_images; i++) {
        if (!wui_tk_gpu_image_needs_upload(b, i)) {
            continue;
        }
        VkBufferImageCopy copy = {
            .bufferOffset = g->image_offsets[i],
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
            .imageExtent = {
                (uint32_t)b->images[i].size.x, (uint32_t)b->images[i].size.y, 1u
            },
        };
        ctx->vk.CmdCopyBufferToImage(
            cmd, upload_buf, g->images[i].image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copy);
    }

    barriers_add(&barriers, &g->atlas, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    for (int i = 0; i < b->n_images; i++) {
        if (b->images[i].frame == b->frame) {
            barriers_add(&barriers, &g->images[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
    }
    bool ok = barriers_flush(ctx, cmd, &barriers);
    barriers_release(&barriers);
    return ok;
}

static void uploads_forget(struct wui_tk_vk_grid_state *g) {
    const struct wui_tk_gpu_build *b = &g->build;
    g->atlas.layout = g->atlas.prev_layout;
    for (int i = 0; i < b->n_images; i++) {
        g->images[i].layout = g->images[i].prev_layout;
    }
}

static uint64_t count_build_instances(const struct wui_tk_gpu_build *b) {
    uint64_t total = 0u;
    for (uint32_t i = 0u; i < b->n_cmds; i++) {
        total += b->cmds[i].count;
    }
    return total;
}

static void pack_grid_instances(
    const struct wui_tk_gpu_build *b, struct grid_uber_inst *dst) {
    uint32_t out = 0u;
    for (uint32_t i = 0u; i < b->n_cmds; i++) {
        const struct wui_tk_gpu_cmd *c = &b->cmds[i];
        if (!c->count) {
            continue;
        }
        if (c->stream == WUI_TK_GPU_ST_SHAPE) {
            const struct wui_tk_gpu_shape_inst *src =
                (const struct wui_tk_gpu_shape_inst *)(const void *)(
                    b->streams[WUI_TK_GPU_ST_SHAPE].data +
                    (size_t)c->start * sizeof(struct wui_tk_gpu_shape_inst));
            for (uint32_t j = 0u; j < c->count; j++) {
                dst[out++] = (struct grid_uber_inst){
                    .rect = { src[j].rect[0], src[j].rect[1], src[j].rect[2], src[j].rect[3] },
                    .params = { src[j].radius, 0.0f, 0.0f, 0.0f },
                    .color = { src[j].color[0], src[j].color[1], src[j].color[2], src[j].color[3] },
                    .mode = (UBER_MODE_SHAPE_RRECT - 1u) + src[j].mode,
                    .blend = src[j].blend,
                    .extra0 = src[j].blur,
                    .extra1 = 0u,
                };
            }
        } else {
            const struct wui_tk_gpu_glyph_inst *src =
                (const struct wui_tk_gpu_glyph_inst *)(const void *)(
                    b->streams[c->stream].data +
                    (size_t)c->start * sizeof(struct wui_tk_gpu_glyph_inst));
            memcpy(&dst[out], src, (size_t)c->count * sizeof(struct grid_uber_inst));
            out += c->count;
        }
    }
}

static bool resolve_gpu_images(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g, uint32_t slot_idx,
    wui_tk_vk_wait_list *extra_waits) {
    int count = g->build.n_gpu_images;
    if (count <= 0) {
        return true;
    }
    uint32_t need = (uint32_t)count;
    if (need > g->resolved_gpu_sets_cap) {
        VkDescriptorSet *sets = (VkDescriptorSet *)realloc(
            g->resolved_gpu_sets, (size_t)need * sizeof(*sets));
        if (!sets) {
            return false;
        }
        g->resolved_gpu_sets = sets;
        g->resolved_gpu_sets_cap = need;
    }
    if (need > g->gpu_descs_cap[slot_idx]) {
        uint32_t old_cap = g->gpu_descs_cap[slot_idx];
        struct wui_tk_vk_grid_ext_desc *descs = (struct wui_tk_vk_grid_ext_desc *)realloc(
            g->gpu_descs[slot_idx], (size_t)need * sizeof(*descs));
        if (!descs) {
            return false;
        }
        memset(descs + old_cap, 0, (size_t)(need - old_cap) * sizeof(*descs));
        g->gpu_descs[slot_idx] = descs;
        g->gpu_descs_cap[slot_idx] = need;
    }

    for (uint32_t k = 0u; k < need; k++) {
        wui_tk_image_handle handle = g->build.gpu_images[k];
        if (ctx->image_resolve_fn) {
            handle = ctx->image_resolve_fn(ctx->image_resolve_user, handle);
        }
        uint32_t idx = wui_tk_slot_pool_lookup(
            &ctx->image_pool, handle);
        if (idx == 0u || idx >= ctx->image_slots_cap ||
            !ctx->image_slots[idx].live || ctx->image_slots[idx].view == VK_NULL_HANDLE) {
            g->resolved_gpu_sets[k] = g->fallback_white_set;
            continue;
        }
        wui_tk_vk_image_slot *img = &ctx->image_slots[idx];
        struct wui_tk_vk_grid_ext_desc *entry = &g->gpu_descs[slot_idx][k];
        if (entry->set == VK_NULL_HANDLE &&
            !desc_set_alloc(ctx, g, &entry->set, &entry->pool)) {
            return false;
        }
        if (entry->view != img->view || entry->gen != img->handle_gen) {
            VkDescriptorImageInfo info = {
                .sampler = g->sampler,
                .imageView = img->view,
                .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            };
            VkWriteDescriptorSet write = {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = entry->set,
                .dstBinding = 0u,
                .descriptorCount = 1u,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = &info,
            };
            ctx->vk.UpdateDescriptorSets(ctx->device, 1u, &write, 0u, NULL);
            entry->view = img->view;
            entry->gen = img->handle_gen;
        }
        if (!wui_tk_vk_queue_image_wait(ctx, idx, extra_waits)) {
            return false;
        }
        g->resolved_gpu_sets[k] = entry->set;
    }
    return true;
}

struct record_state {
    wui_tk_gpu_context *ctx;
    struct wui_tk_vk_grid_state *g;
    const struct wui_tk_vk_grid_pipe_set *pset;
    VkCommandBuffer cmd;
    VkPipeline bound_pipeline;
    VkDescriptorSet bound_set;
    wui_tk_rect2i bound_scissor;
    uint32_t bound_channel;
    int16_t bound_rclip;
    wui_tk_vk_grid_stats stats;
};

static void flush_draw_batch(
    struct record_state *rs, wui_tk_rect2i scissor, VkDescriptorSet set,
    int pipe_idx, bool is_subpx, int16_t rclip, uint32_t first, uint32_t count) {
    if (!count) {
        return;
    }
    wui_tk_gpu_context *ctx = rs->ctx;
    struct wui_tk_vk_grid_state *g = rs->g;
    const struct wui_tk_vk_grid_pipe_set *pset = rs->pset;
    VkCommandBuffer cmd = rs->cmd;

    if (!wui_tk_rect2i_eq(scissor, rs->bound_scissor)) {
        set_scissor(ctx, cmd, scissor);
        rs->bound_scissor = scissor;
        rs->stats.scissor_sets++;
    }
    if (rclip != rs->bound_rclip) {
        struct grid_push_constants pc = {0};
        if (rclip >= 0 && rclip < g->build.n_rclips) {
            const struct wui_tk_gpu_rclip *rc = &g->build.rclips[rclip];
            pc.rclip_count = rc->count;
            memcpy(pc.rclip0_rect, rc->rect[0], sizeof(pc.rclip0_rect));
            memcpy(pc.rclip0_radii, rc->radii[0], sizeof(pc.rclip0_radii));
            if (rc->count > 1u) {
                memcpy(pc.rclip1_rect, rc->rect[1], sizeof(pc.rclip1_rect));
                memcpy(pc.rclip1_radii, rc->radii[1], sizeof(pc.rclip1_radii));
            }
        }
        ctx->vk.CmdPushConstants(
            cmd, g->pipeline_layout,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            (uint32_t)offsetof(struct grid_push_constants, rclip_count),
            (uint32_t)(sizeof(pc) - offsetof(struct grid_push_constants, rclip_count)),
            &pc.rclip_count);
        rs->bound_rclip = rclip;
        rs->stats.push_constants++;
    }
    if (set != rs->bound_set) {
        ctx->vk.CmdBindDescriptorSets(
            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->pipeline_layout,
            0u, 1u, &set, 0u, NULL);
        rs->bound_set = set;
        rs->stats.desc_binds++;
    }
    if (!is_subpx) {
        VkPipeline pipeline = pset->pipelines[pipe_idx];
        if (pipeline != rs->bound_pipeline) {
            ctx->vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            rs->bound_pipeline = pipeline;
            rs->stats.pipeline_binds++;
        }
        ctx->vk.CmdDraw(cmd, 6u, count, 0u, first);
        rs->stats.draws++;
        return;
    }
    for (uint32_t pass = 0u; pass < 3u; pass++) {
        VkPipeline pipeline = pset->pipelines[PIPE_FB_SUBPX + pass];
        if (pipeline != rs->bound_pipeline) {
            ctx->vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            rs->bound_pipeline = pipeline;
            rs->stats.pipeline_binds++;
        }
        if (pass != rs->bound_channel) {
            ctx->vk.CmdPushConstants(
                cmd, g->pipeline_layout,
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                (uint32_t)offsetof(struct grid_push_constants, channel),
                (uint32_t)sizeof(pass), &pass);
            rs->bound_channel = pass;
            rs->stats.push_constants++;
        }
        ctx->vk.CmdDraw(cmd, 6u, count, 0u, first);
        rs->stats.draws++;
    }
}

static bool cmd_needs_dual(
    const struct wui_tk_gpu_build *b, const struct wui_tk_gpu_cmd *c) {
    if (c->kind == WUI_TK_GPU_CMD_SUBPX || c->image < 0 || c->rclip >= 0) {
        return true;
    }
    uint32_t blend = wui_tk_gpu_stream_blend(
        b, (enum wui_tk_gpu_stream_id)c->stream, c->start);
    if (blend != WUI_TK_GPU_BLEND_PREMUL && blend != WUI_TK_GPU_BLEND_ALPHA) {
        return true;
    }
    if (c->stream == WUI_TK_GPU_ST_SHAPE) {
        const struct wui_tk_gpu_shape_inst *src =
            (const struct wui_tk_gpu_shape_inst *)(const void *)(
                b->streams[WUI_TK_GPU_ST_SHAPE].data +
                (size_t)c->start * sizeof(struct wui_tk_gpu_shape_inst));
        for (uint32_t j = 0u; j < c->count; j++) {
            if (src[j].mode == WUI_TK_GPU_SHAPE_SHADOW) {
                return true;
            }
        }
    } else {
        const struct wui_tk_gpu_glyph_inst *src =
            (const struct wui_tk_gpu_glyph_inst *)(const void *)(
                b->streams[c->stream].data +
                (size_t)c->start * sizeof(struct wui_tk_gpu_glyph_inst));
        for (uint32_t j = 0u; j < c->count; j++) {
            uint32_t mode = src[j].mode;
            if (mode >= WUI_TK_GPU_MODE_GPU_IMAGE && mode != WUI_TK_GPU_MODE_TRIANGLE) {
                return true;
            }
        }
    }
    return false;
}

static void commands_record_rect(
    struct record_state *rs, wui_tk_rect2i bounds, bool stretch_scale, VkExtent2D extent);

/* Records the draw commands of the build, clipped to region, or to bounds when region is NULL.
 * region is not combined with stretch_scale. */
static void commands_record(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    const struct wui_tk_vk_grid_pipe_set *pset,
    VkCommandBuffer cmd, uint32_t slot_idx, uint32_t total_insts,
    wui_tk_vec2i bounds, const wui_tk_damage *region, bool stretch_scale, VkExtent2D extent) {
    const struct wui_tk_gpu_build *b = &g->build;
    struct record_state rs = {
        .ctx = ctx,
        .g = g,
        .pset = pset,
        .cmd = cmd,
        .bound_rclip = -1,
        .stats = {
            .build_cmds = b->n_cmds,
            .instances = total_insts,
            .push_constants = 1u,
            .used_dual_src = pset->dual_src,
        },
    };
    if (!total_insts) {
        g->last_stats = rs.stats;
        return;
    }

    VkBuffer inst_buf = g->grid_instances[slot_idx].buffer;
    VkDeviceSize zero_offset = 0u;
    ctx->vk.CmdBindVertexBuffers(cmd, 0u, 1u, &inst_buf, &zero_offset);
    rs.stats.vbuf_binds = 1u;
    if (region) {
        for (int32_t i = 0; i < region->count; i++) {
            commands_record_rect(&rs, region->rects[i], false, extent);
        }
    } else {
        commands_record_rect(
            &rs, wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), bounds), stretch_scale, extent);
    }
    g->last_stats = rs.stats;
}

static void commands_record_rect(
    struct record_state *rs, wui_tk_rect2i bounds, bool stretch_scale, VkExtent2D extent) {
    const struct wui_tk_vk_grid_state *g = rs->g;
    const struct wui_tk_gpu_build *b = &g->build;
    uint32_t cursor = 0u;
    uint32_t batch_first = 0u;
    uint32_t batch_count = 0u;
    wui_tk_rect2i batch_scissor = {0};
    VkDescriptorSet batch_set = VK_NULL_HANDLE;
    int batch_pipe = -1;
    bool batch_subpx = false;
    int16_t batch_rclip = -1;
    bool dual_src = rs->pset->dual_src;
    bool promoted_dual = false;

    for (uint32_t i = 0u; i < b->n_cmds; i++) {
        const struct wui_tk_gpu_cmd *c = &b->cmds[i];
        if (!c->count) {
            continue;
        }
        wui_tk_rect2i scissor = wui_tk_rect2i_intersect(c->scissor, bounds);
        bool visible = !wui_tk_rect2i_is_empty(scissor);
        if (visible && stretch_scale) {
            scissor = scale_scissor_to_extent(
                scissor, wui_tk_vec2i_make(bounds.width, bounds.height), extent);
            visible = (scissor.width > 0 && scissor.height > 0);
        }
        if (!visible) {
            if (batch_count) {
                flush_draw_batch(
                    rs, batch_scissor, batch_set, batch_pipe, batch_subpx, batch_rclip,
                    batch_first, batch_count);
                batch_count = 0u;
            }
            cursor += c->count;
            continue;
        }

        /* Shapes do not sample a texture, so inheriting the open batch's set (or atlas.set)
         * avoids splitting draws across shapes and adjacent text or image quads. */
        VkDescriptorSet set;
        if (c->kind == WUI_TK_GPU_CMD_SHAPE) {
            set = batch_count ? batch_set : g->atlas.set;
        } else if (c->image > 0) {
            set = g->images[c->image - 1].set;
        } else if (c->image < 0) {
            set = g->resolved_gpu_sets[(-c->image) - 1];
        } else {
            set = g->atlas.set;
        }
        int pipe_idx;
        bool is_subpx;
        if (dual_src) {
            if (!promoted_dual && cmd_needs_dual(b, c)) {
                promoted_dual = true;
            }
            pipe_idx = promoted_dual ? PIPE_UBER_DUAL : PIPE_UBER_PREMUL;
            is_subpx = false;
        } else if (c->kind == WUI_TK_GPU_CMD_SUBPX) {
            pipe_idx = PIPE_FB_SUBPX;
            is_subpx = true;
        } else {
            uint32_t blend = wui_tk_gpu_stream_blend(
                b, (enum wui_tk_gpu_stream_id)c->stream, c->start);
            if (blend >= WUI_TK_GPU_BLEND_COUNT) {
                blend = WUI_TK_GPU_BLEND_PREMUL;
            }
            pipe_idx = (blend == WUI_TK_GPU_BLEND_NONE && c->rclip >= 0)
                ? PIPE_FB_BLEND_NONE_RCLIP
                : (PIPE_FB_BLEND + (int)blend);
            is_subpx = false;
        }

        if (batch_count && batch_first + batch_count == cursor &&
            batch_pipe == pipe_idx && batch_subpx == is_subpx &&
            batch_rclip == c->rclip && batch_set == set &&
            wui_tk_rect2i_eq(batch_scissor, scissor)) {
            batch_count += c->count;
        } else {
            if (batch_count) {
                flush_draw_batch(
                    rs, batch_scissor, batch_set, batch_pipe, batch_subpx, batch_rclip,
                    batch_first, batch_count);
            }
            batch_first = cursor;
            batch_count = c->count;
            batch_scissor = scissor;
            batch_set = set;
            batch_pipe = pipe_idx;
            batch_subpx = is_subpx;
            batch_rclip = c->rclip;
        }
        cursor += c->count;
    }

    if (batch_count) {
        flush_draw_batch(
            rs, batch_scissor, batch_set, batch_pipe, batch_subpx, batch_rclip,
            batch_first, batch_count);
    }
}

wui_tk_status wui_tk_vk_grid_begin_scene(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, VkFormat format, uint32_t slot_idx,
    uint32_t *out_total_insts, wui_tk_vk_wait_list *extra_waits) {
    *out_total_insts = 0u;
    struct wui_tk_vk_grid_state *g = grid_state_get(ctx);
    if (!g || width == 0u || height == 0u || width > (uint32_t)INT32_MAX ||
        height > (uint32_t)INT32_MAX) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (!pipelines_ensure(ctx, g, format)) {
        return WUI_TK_ERR_IO;
    }
    double safe_dpr = (isfinite(dpr) && dpr > 0.0f) ? (double)dpr : 1.0;
    if (safe_dpr > 1024.0) {
        safe_dpr = 1024.0;
    }
    uint32_t scale_120 = (uint32_t)floor(safe_dpr * 120.0 + 0.5);
    if (scale_120 == 0u) {
        scale_120 = 120u;
    }
    wui_tk_grid_font ui_font = { .scale_120 = scale_120 };
    if (!wui_tk_gpu_build_scene(
            &g->build, scene, ctx->fonts, &ui_font,
            wui_tk_vec2i_make((int32_t)width, (int32_t)height))) {
        return WUI_TK_ERR_VALIDATION;
    }
    uint64_t total_u64 = count_build_instances(&g->build);
    if (total_u64 > (uint64_t)UINT32_MAX ||
        total_u64 > (uint64_t)(SIZE_MAX / sizeof(struct grid_uber_inst))) {
        wui_tk_gpu_build_abort(&g->build);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    uint32_t total_insts = (uint32_t)total_u64;
    size_t instance_bytes = (size_t)total_insts * sizeof(struct grid_uber_inst);
    if (!textures_sync(ctx, g) ||
        (total_insts && !wui_tk_vk_buffer_ensure(
            ctx, &g->grid_instances[slot_idx], instance_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) ||
        !uploads_stage(ctx, g, slot_idx) ||
        !resolve_gpu_images(ctx, g, slot_idx, extra_waits)) {
        wui_tk_gpu_build_abort(&g->build);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (total_insts) {
        pack_grid_instances(&g->build, (struct grid_uber_inst *)g->grid_instances[slot_idx].mapped);
    }
    *out_total_insts = total_insts;
    return WUI_TK_OK;
}

bool wui_tk_vk_grid_record_uploads(
    wui_tk_gpu_context *ctx, VkCommandBuffer cmd, uint32_t slot_idx) {
    if (!ctx || !ctx->grid) {
        return false;
    }
    return uploads_record(ctx, ctx->grid, cmd, slot_idx);
}

void wui_tk_vk_grid_record_draws(
    wui_tk_gpu_context *ctx, VkCommandBuffer cmd, VkFormat format,
    uint32_t width, uint32_t height, uint32_t slot_idx, uint32_t total_insts) {
    if (!ctx || !ctx->grid || total_insts == 0u) {
        return;
    }
    struct wui_tk_vk_grid_state *g = ctx->grid;
    const struct wui_tk_vk_grid_pipe_set *pset = pipelines_ensure(ctx, g, format);
    if (!pset) {
        return;
    }
    VkViewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = (float)width,
        .height = (float)height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    ctx->vk.CmdSetViewport(cmd, 0u, 1u, &viewport);
    struct grid_push_constants push = {
        .inv_viewport_size = { 2.0f / (float)width, 2.0f / (float)height },
        .channel = 0u,
        .rclip_count = 0u,
    };
    ctx->vk.CmdPushConstants(
        cmd, g->pipeline_layout,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        0u, (uint32_t)sizeof(push), &push);
    const VkExtent2D extent = { width, height };
    commands_record(ctx, g, pset, cmd, slot_idx, total_insts,
                    wui_tk_vec2i_make((int32_t)width, (int32_t)height), NULL, false, extent);
}

void wui_tk_vk_grid_commit_scene(wui_tk_gpu_context *ctx) {
    if (ctx && ctx->grid) {
        wui_tk_gpu_build_commit(&ctx->grid->build);
    }
}

void wui_tk_vk_grid_abort_scene(wui_tk_gpu_context *ctx, bool uploads_recorded) {
    if (!ctx || !ctx->grid) {
        return;
    }
    if (uploads_recorded) {
        uploads_forget(ctx->grid);
    }
    wui_tk_gpu_build_abort(&ctx->grid->build);
}

#ifdef WUI_TK_ENABLE_CELL_GRID
/* Uploads, records, and submits the built frame. img may hold the swapchain image already; then
 * region lists the rectangles that the build covers, or is NULL for the whole image. The caller
 * abandons an image that is still held on return. */
static wui_tk_gpu_grid_status draw_built(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    struct wui_tk_vk_grid_surface *gs, uint32_t slot_idx, uint64_t *observed_completed,
    const wui_tk_framebuffer *fb, uint32_t base, uint64_t wait_ns,
    struct grid_image *img, const wui_tk_damage *region, bool *out_submitted) {
    uint64_t total_u64 = count_build_instances(&g->build);
    if (total_u64 > (uint64_t)UINT32_MAX ||
        total_u64 > (uint64_t)(SIZE_MAX / sizeof(struct grid_uber_inst))) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    uint32_t total_insts = (uint32_t)total_u64;
    size_t instance_bytes = (size_t)total_insts * sizeof(struct grid_uber_inst);
    wui_tk_vk_wait_list extra_waits;
    wui_tk_vk_wait_list_init(&extra_waits);
    if (!textures_sync(ctx, g) ||
        (total_insts && !wui_tk_vk_buffer_ensure(
            ctx, &g->grid_instances[slot_idx], instance_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) ||
        !uploads_stage(ctx, g, slot_idx) ||
        !resolve_gpu_images(ctx, g, slot_idx, &extra_waits)) {
        wui_tk_vk_wait_list_release(&extra_waits);
        wui_tk_vk_abort_image_uploads(ctx);
        return WUI_TK_GPU_GRID_UNUSED;
    }
    if (total_insts) {
        pack_grid_instances(&g->build, (struct grid_uber_inst *)g->grid_instances[slot_idx].mapped);
    }

    const wui_tk_gpu_target_desc *td = frame_drawable_desc(fb);
    if (!img->held &&
        !grid_image_acquire(ctx, g, gs, fb, td, wait_ns, observed_completed, img)) {
        wui_tk_vk_wait_list_release(&extra_waits);
        wui_tk_vk_abort_image_uploads(ctx);
        return grid_drop(gs, "Swapchain image unavailable");
    }
    const struct wui_tk_vk_grid_pipe_set *pset =
        pipelines_ensure(ctx, g, gs->target->sc.surface_format.format);
    wui_tk_vk_frame_slot *slot = &ctx->slots[slot_idx];
    if (!pset || !frame_begin(ctx, slot)) {
        wui_tk_vk_wait_list_release(&extra_waits);
        wui_tk_vk_abort_image_uploads(ctx);
        return grid_drop(gs, pset ? "Command buffer unavailable" : "Pipeline unavailable");
    }
    if (g->build.n_gpu_images > 0 && !wui_tk_vk_flush_image_uploads(ctx, slot, slot->cmd)) {
        (void)ctx->vk.EndCommandBuffer(slot->cmd);
        wui_tk_vk_wait_list_release(&extra_waits);
        wui_tk_vk_abort_image_uploads(ctx);
        return grid_drop(gs, "Image upload failed");
    }
    if (!uploads_record(ctx, g, slot->cmd, slot_idx)) {
        (void)ctx->vk.EndCommandBuffer(slot->cmd);
        wui_tk_vk_wait_list_release(&extra_waits);
        wui_tk_vk_abort_image_uploads(ctx);
        uploads_forget(g);
        return grid_drop(gs, "Atlas upload failed");
    }

    VkClearColorValue clear = {0};
    if (wui_tk_vk_is_srgb_format(gs->target->sc.surface_format.format)) {
        wui_tk_color base_c = wui_tk_color_from_argb32(base);
        clear.float32[0] = wui_tk_srgb_u8_to_linear(base_c.r);
        clear.float32[1] = wui_tk_srgb_u8_to_linear(base_c.g);
        clear.float32[2] = wui_tk_srgb_u8_to_linear(base_c.b);
        clear.float32[3] = (float)base_c.a / 255.0f;
    } else {
        wui_tk_gpu_color(base, 1.0f, clear.float32);
    }
    const bool stretch = target_uses_stretch(gs->target, fb->size);
    pass_begin(ctx, g, slot->cmd, gs->target, img->index, fb->size, &clear, region);
    commands_record(ctx, g, pset, slot->cmd, slot_idx, total_insts,
                    target_bounds(gs->target, fb->size), region, stretch, gs->target->sc.extent);
    /* From here the submission or the presentation engine owns the image. */
    img->held = false;
    enum frame_submit_result submit = frame_submit(
        ctx, gs, slot, img->index, img->acquire, observed_completed,
        extra_waits.items, extra_waits.count, stretch ? NULL : &gs->damage.unshown,
        td->allow_tearing, fb->transaction, td->present);
    wui_tk_vk_wait_list_release(&extra_waits);
    if (submit != SUBMIT_PRESENTED) {
        wui_tk_damage_add_all(&gs->damage.pending[img->index]);
    }
    if (submit == SUBMIT_FAILED) {
        wui_tk_vk_abort_image_uploads(ctx);
        uploads_forget(g);
        return grid_drop(gs, "GPU submission failed");
    }
    wui_tk_vk_commit_image_uploads(ctx);
    *out_submitted = true;
    if (submit != SUBMIT_PRESENTED) {
        return grid_drop(gs, "Presentation rejected");
    }
    wui_tk_damage_reset(&gs->damage.pending[img->index]);
    wui_tk_damage_reset(&gs->damage.unshown);
    return WUI_TK_GPU_GRID_PRESENTED;
}

/* Tells the host of fb when a frame failed because its surface or the device is lost. Neither
 * recovers on its own, so without the report the host would ask for the frame forever. */
static wui_tk_gpu_grid_status frame_finish(
    const wui_tk_gpu_context *ctx, const wui_tk_grid_surface *surface,
    const wui_tk_framebuffer *fb, wui_tk_gpu_grid_status status) {
    const wui_tk_gpu_target_desc *td = fb ? fb->drawable : NULL;
    if (status == WUI_TK_GPU_GRID_PRESENTED || !ctx || !td || !td->present || !td->present->lost) {
        return status;
    }
    const struct wui_tk_vk_grid_surface *gs = surface ? surface->gpu : NULL;
    if (ctx->device_lost) {
        td->present->lost(td->present->userdata, WUI_TK_GPU_LOSS_DEVICE);
    } else if (gs && gs->target && gs->target->surface_lost) {
        td->present->lost(td->present->userdata, WUI_TK_GPU_LOSS_SURFACE);
    }
    return status;
}

static wui_tk_gpu_grid_status draw_frame(
    wui_tk_gpu_context *ctx, wui_tk_framebuffer *fb,
    wui_tk_grid_surface *surface, const wui_tk_gpu_grid_frame *frame) {
    struct wui_tk_vk_grid_state *g = grid_state_ensure(ctx);
    if (!g || !surface || !fb || !frame || (!fb->drawable && !fb->acquire) ||
        fb->size.x <= 0 || fb->size.y <= 0) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    struct wui_tk_vk_grid_surface *gs = grid_surface_of(ctx, g, surface);
    if (!gs) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    image_damage_add_frame(gs, fb, frame);
    bool resizing = fb->transaction || !wui_tk_vec2i_eq(gs->request_size, fb->size);
    const uint64_t wait_ns = resizing ? GRID_RESIZE_WAIT_NS : GRID_ACQUIRE_WAIT_NS;
    uint32_t slot_idx = 0u;
    uint64_t completed = 0u;
    if (!slot_acquire(ctx, g, resizing ? GRID_RESIZE_WAIT_NS : 0u, &slot_idx, &completed)) {
        return grid_drop(gs, "No GPU frame slot");
    }
    wui_tk_gpu_collect_retirements(ctx);
    /* A partial redraw needs the image before the build, because the damage depends on the frame
     * that the image holds. Other frames build first: a frame that the GPU cannot draw then
     * returns to the CPU path without taking an image. */
    struct grid_image img = {0};
    wui_tk_damage storage;
    const wui_tk_damage *region = NULL;
    if (!resizing && gs->damage.chain != 0u && !wui_tk_damage_is_all(&gs->damage.unshown)) {
        if (!grid_image_acquire(ctx, g, gs, fb, frame_drawable_desc(fb), wait_ns,
                                &completed, &img)) {
            return grid_drop(gs, "Swapchain image unavailable");
        }
        region = image_damage_region(gs, img.index, fb->size, &storage);
    }
    g->build.region = region;
    bool built = wui_tk_gpu_build_frame(&g->build, frame, fb->size);
    g->build.region = NULL;
    bool submitted = false;
    wui_tk_gpu_grid_status st = WUI_TK_GPU_GRID_UNUSED;
    if (built) {
        st = draw_built(ctx, g, gs, slot_idx, &completed, fb, frame->base, wait_ns,
                        &img, region, &submitted);
        if (submitted) {
            wui_tk_gpu_build_commit(&g->build);
        } else {
            wui_tk_gpu_build_abort(&g->build);
        }
    }
    grid_image_abandon(gs, &img);
    if (st != WUI_TK_GPU_GRID_PRESENTED) {
        wui_tk_damage_add_all(&gs->damage.unshown);
    }
    return st;
}

wui_tk_gpu_grid_status wui_tk_gpu_draw_grid_frame(
    wui_tk_gpu_context *ctx, struct wui_tk_framebuffer *fb,
    struct wui_tk_grid_surface *surface, const wui_tk_gpu_grid_frame *frame) {
    wui_tk_gpu_grid_status status = ctx && ctx->device_lost
        ? WUI_TK_GPU_GRID_DROPPED : draw_frame(ctx, fb, surface, frame);
    return frame_finish(ctx, surface, fb, status);
}

/* Records and submits a built grid frame into target, copies target into readback, and waits
 * for the submission. With a region, target first receives the pixels of out_argb. The upload rollback matches draw_built(): a recording or submission
 * failure forgets the atlas layout so that the next frame uploads it again. */
static wui_tk_status offscreen_draw_built(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    const struct wui_tk_vk_grid_pipe_set *pset, uint32_t slot_idx,
    wui_tk_vec2i size, uint32_t base, const wui_tk_damage *region,
    wui_tk_vk_image_slot *target, wui_tk_vk_buffer *previous, wui_tk_vk_buffer *readback,
    uint32_t *out_argb) {
    const size_t bytes = (size_t)size.x * (size_t)size.y * 4u;
    uint64_t total_u64 = count_build_instances(&g->build);
    if (total_u64 > (uint64_t)UINT32_MAX ||
        total_u64 > (uint64_t)(SIZE_MAX / sizeof(struct grid_uber_inst))) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    uint32_t total_insts = (uint32_t)total_u64;
    size_t instance_bytes = (size_t)total_insts * sizeof(struct grid_uber_inst);
    wui_tk_vk_wait_list extra_waits;
    wui_tk_vk_wait_list_init(&extra_waits);
    if (!textures_sync(ctx, g) ||
        (total_insts && !wui_tk_vk_buffer_ensure(
            ctx, &g->grid_instances[slot_idx], instance_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) ||
        !uploads_stage(ctx, g, slot_idx) ||
        !resolve_gpu_images(ctx, g, slot_idx, &extra_waits) ||
        !wui_tk_vk_create_image_2d(
            ctx, (uint32_t)size.x, (uint32_t)size.y, GRID_TEXEL_FORMAT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT, target) ||
        (region && !wui_tk_vk_buffer_ensure(
            ctx, previous, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) ||
        !wui_tk_vk_buffer_ensure_readback(ctx, readback, bytes)) {
        wui_tk_vk_wait_list_release(&extra_waits);
        wui_tk_vk_abort_image_uploads(ctx);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (total_insts) {
        pack_grid_instances(&g->build, (struct grid_uber_inst *)g->grid_instances[slot_idx].mapped);
    }

    wui_tk_vk_frame_slot *slot = &ctx->slots[slot_idx];
    if (!frame_begin(ctx, slot)) {
        wui_tk_vk_wait_list_release(&extra_waits);
        wui_tk_vk_abort_image_uploads(ctx);
        return WUI_TK_ERR_IO;
    }
    VkCommandBuffer cmd = slot->cmd;
    if (g->build.n_gpu_images > 0 && !wui_tk_vk_flush_image_uploads(ctx, slot, cmd)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        wui_tk_vk_wait_list_release(&extra_waits);
        wui_tk_vk_abort_image_uploads(ctx);
        return WUI_TK_ERR_IO;
    }
    if (!uploads_record(ctx, g, cmd, slot_idx)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        wui_tk_vk_wait_list_release(&extra_waits);
        wui_tk_vk_abort_image_uploads(ctx);
        uploads_forget(g);
        return WUI_TK_ERR_IO;
    }
    float color[4];
    wui_tk_gpu_color(base, 1.0f, color);
    const VkClearColorValue clear = { .float32 = { color[0], color[1], color[2], color[3] } };
    const VkExtent2D extent = { (uint32_t)size.x, (uint32_t)size.y };
    const VkBufferImageCopy copy = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
        .imageExtent = { extent.width, extent.height, 1u },
    };
    if (region) {
        memcpy(previous->mapped, out_argb, bytes);
        wui_tk_vk_record_image_barrier(
            ctx, cmd, target->image,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        ctx->vk.CmdCopyBufferToImage(cmd, previous->buffer, target->image,
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copy);
    }
    pass_begin_view(ctx, g, cmd, target->image, target->view,
                    region ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                    extent, size, false, &clear, region);
    commands_record(ctx, g, pset, cmd, slot_idx, total_insts, size, region, false, extent);
    ctx->vk.CmdEndRendering(cmd);
    wui_tk_vk_record_image_barrier(
        ctx, cmd, target->image,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    ctx->vk.CmdCopyImageToBuffer(cmd, target->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 readback->buffer, 1u, &copy);
    VkMemoryBarrier2 to_host = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
        .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
    };
    VkDependencyInfo dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1u,
        .pMemoryBarriers = &to_host,
    };
    ctx->vk.CmdPipelineBarrier2(cmd, &dep);
    if (ctx->vk.EndCommandBuffer(cmd) != VK_SUCCESS) {
        wui_tk_vk_wait_list_release(&extra_waits);
        wui_tk_vk_abort_image_uploads(ctx);
        uploads_forget(g);
        return WUI_TK_ERR_IO;
    }

    uint64_t serial = ctx->next_serial++;
    VkCommandBufferSubmitInfo cinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd,
    };
    VkSemaphoreSubmitInfo sig = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = ctx->frame_semaphore,
        .value = serial,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    VkSubmitInfo2 sinfo = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = extra_waits.count,
        .pWaitSemaphoreInfos = extra_waits.count > 0u ? extra_waits.items : NULL,
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &cinfo,
        .signalSemaphoreInfoCount = 1u,
        .pSignalSemaphoreInfos = &sig,
    };
    bool submitted = wui_tk_vk_queue_submit(ctx, &sinfo);
    wui_tk_vk_wait_list_release(&extra_waits);
    if (!submitted) {
        wui_tk_vk_abort_image_uploads(ctx);
        uploads_forget(g);
        return WUI_TK_ERR_IO;
    }
    wui_tk_vk_commit_image_uploads(ctx);
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    if (!wui_tk_gpu_wait_serial(ctx, serial, UINT64_MAX)) {
        return WUI_TK_ERR_IO;
    }
    wui_tk_vk_buffer_invalidate(ctx, readback);
    memcpy(out_argb, readback->mapped, bytes);
    return WUI_TK_OK;
}

static wui_tk_status offscreen_render(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_grid_frame *frame, const wui_tk_damage *region,
    wui_tk_vec2i size, uint32_t *out_argb, size_t out_bytes) {
    if (!ctx || !frame || !out_argb || size.x <= 0 || size.y <= 0 ||
        (uint64_t)size.x * (uint64_t)size.y > (uint64_t)(SIZE_MAX / 4u) ||
        out_bytes < (size_t)size.x * (size_t)size.y * 4u) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    struct wui_tk_vk_grid_state *g = grid_state_get(ctx);
    if (!g) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    uint32_t slot_idx = 0u;
    const struct wui_tk_vk_grid_pipe_set *pset = NULL;
    if (!slot_acquire(ctx, g, UINT64_MAX, &slot_idx, NULL) ||
        !(pset = pipelines_ensure(ctx, g, GRID_TEXEL_FORMAT))) {
        return WUI_TK_ERR_IO;
    }
    g->build.region = region;
    bool built = wui_tk_gpu_build_frame(&g->build, frame, size);
    g->build.region = NULL;
    if (!built) {
        return WUI_TK_ERR_VALIDATION;
    }
    wui_tk_vk_image_slot target = {0};
    wui_tk_vk_buffer previous = {0};
    wui_tk_vk_buffer readback = {0};
    wui_tk_status st = offscreen_draw_built(ctx, g, pset, slot_idx, size, frame->base, region,
                                            &target, &previous, &readback, out_argb);
    if (st == WUI_TK_OK) {
        wui_tk_gpu_build_commit(&g->build);
    } else {
        wui_tk_gpu_build_abort(&g->build);
        /* A recorded or submitted command buffer can still reference the target. */
        grid_wait_idle(ctx);
    }
    wui_tk_vk_destroy_image_slot(ctx, &target);
    wui_tk_vk_buffer_destroy(ctx, &previous);
    wui_tk_vk_buffer_destroy(ctx, &readback);
    return st;
}

wui_tk_status wui_tk_gpu_grid_render_offscreen(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_grid_frame *frame, wui_tk_vec2i size,
    uint32_t *out_argb, size_t out_bytes) {
    return offscreen_render(ctx, frame, NULL, size, out_argb, out_bytes);
}

wui_tk_status wui_tk_gpu_grid_redraw_offscreen(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_grid_frame *frame, const wui_tk_damage *region,
    wui_tk_vec2i size, uint32_t *argb, size_t bytes) {
    return region ? offscreen_render(ctx, frame, region, size, argb, bytes)
                  : WUI_TK_ERR_INVALID_ARG;
}

static wui_tk_gpu_grid_status present_pixels(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    struct wui_tk_vk_grid_surface *gs, uint32_t slot_idx, uint64_t *observed_completed,
    const wui_tk_framebuffer *fb, const wui_tk_damage *damage, uint64_t wait_ns) {
    const wui_tk_gpu_target_desc *td = frame_drawable_desc(fb);
    if (!grid_target_prepare(ctx, g, gs, td, fb->size, fb->transaction)) {
        return grid_drop(gs, "GPU target unavailable");
    }
    const struct wui_tk_vk_grid_pipe_set *pset =
        pipelines_ensure(ctx, g, gs->target->sc.surface_format.format);
    if (!pset) {
        return grid_drop(gs, "Pipeline unavailable");
    }

    bool whole = !gs->pixels.image || !wui_tk_vec2i_eq(gs->pixels.size, fb->size) ||
                 gs->pixels.layout == VK_IMAGE_LAYOUT_UNDEFINED;
    wui_tk_rect2i rects[WUI_TK_DAMAGE_MAX_RECTS];
    size_t bytes = 0u;
    int n = wui_tk_gpu_pixels_rects(fb, damage, whole, rects, &bytes);
    struct wui_tk_gpu_glyph_inst raw_quad;
    wui_tk_gpu_pixels_quad(fb->size, &raw_quad);
    struct grid_uber_inst quad;
    memcpy(&quad, &raw_quad, sizeof(quad));
    quad.mode = UBER_MODE_COPY;
    quad.blend = WUI_TK_GPU_BLEND_NONE;
    if (!texture_ensure_surface(ctx, g, gs, &gs->pixels, fb->size) ||
        !wui_tk_vk_buffer_ensure(
            ctx, &g->grid_instances[slot_idx], sizeof(quad), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        (bytes && !wui_tk_vk_buffer_ensure(
            ctx, &g->grid_uploads[slot_idx], bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT))) {
        return grid_drop(gs, "Pixel upload allocation failed");
    }
    memcpy(g->grid_instances[slot_idx].mapped, &quad, sizeof(quad));
    if (bytes) {
        wui_tk_gpu_pixels_pack(fb, rects, n, g->grid_uploads[slot_idx].mapped);
    }

    uint32_t image_index = 0u;
    uint32_t acq_idx = 0u;
    if (!grid_swapchain_acquire(ctx, g, gs, fb->size, td->allow_tearing, fb->transaction,
                                wait_ns, observed_completed, &image_index, &acq_idx)) {
        return grid_drop(gs, "Swapchain image unavailable");
    }
    wui_tk_vk_frame_slot *slot = &ctx->slots[slot_idx];
    if (!frame_begin(ctx, slot)) {
        wui_tk_vk_abandon_image(gs->target, image_index, acq_idx, 0u);
        return grid_drop(gs, "Command buffer unavailable");
    }

    VkCommandBuffer cmd = slot->cmd;
    VkImageLayout prev_layout = gs->pixels.layout;
    struct barriers barriers = {0};
    if (n > 0) {
        VkBufferImageCopy copies[WUI_TK_DAMAGE_MAX_RECTS];
        size_t offset = 0u;
        for (int i = 0; i < n; i++) {
            copies[i] = (VkBufferImageCopy){
                .bufferOffset = offset,
                .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
                .imageOffset = { rects[i].x, rects[i].y, 0 },
                .imageExtent = { (uint32_t)rects[i].width, (uint32_t)rects[i].height, 1u },
            };
            offset += (size_t)rects[i].width * (size_t)rects[i].height * 4u;
        }
        barriers_add(&barriers, &gs->pixels, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        if (barriers_flush(ctx, cmd, &barriers)) {
            ctx->vk.CmdCopyBufferToImage(
                cmd, g->grid_uploads[slot_idx].buffer, gs->pixels.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)n, copies);
        }
    }
    barriers_add(&barriers, &gs->pixels, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    bool ok = barriers_flush(ctx, cmd, &barriers);
    barriers_release(&barriers);
    if (!ok) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        gs->pixels.layout = prev_layout;
        wui_tk_vk_abandon_image(gs->target, image_index, acq_idx, 0u);
        return grid_drop(gs, "Pixel upload failed");
    }

    pass_begin(ctx, g, cmd, gs->target, image_index, fb->size, NULL, NULL);
    wui_tk_vec2i scissor_size = target_uses_stretch(gs->target, fb->size)
        ? wui_tk_vec2i_make((int32_t)gs->target->sc.extent.width,
                            (int32_t)gs->target->sc.extent.height)
        : target_bounds(gs->target, fb->size);
    set_scissor(ctx, cmd, wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), scissor_size));
    VkDeviceSize offset = 0u;
    ctx->vk.CmdBindDescriptorSets(
        cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->pipeline_layout,
        0u, 1u, &gs->pixels.set, 0u, NULL);
    ctx->vk.CmdBindVertexBuffers(cmd, 0u, 1u, &g->grid_instances[slot_idx].buffer, &offset);
    ctx->vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pset->pipelines[PIPE_COPY]);
    ctx->vk.CmdDraw(cmd, 6u, 1u, 0u, 0u);
    enum frame_submit_result submit = frame_submit(
        ctx, gs, slot, image_index, acq_idx, observed_completed,
        NULL, 0u, NULL, td->allow_tearing, fb->transaction, td->present);
    if (submit == SUBMIT_FAILED) {
        gs->pixels.layout = prev_layout;
        return grid_drop(gs, "GPU submission failed");
    }
    return submit == SUBMIT_PRESENTED ? WUI_TK_GPU_GRID_PRESENTED
                                      : grid_drop(gs, "Presentation rejected");
}

static wui_tk_gpu_grid_status present_cpu_frame(
    wui_tk_gpu_context *ctx, wui_tk_grid_surface *surface,
    const wui_tk_framebuffer *fb, const wui_tk_damage *damage) {
    struct wui_tk_vk_grid_state *g = grid_state_ensure(ctx);
    if (!g || !surface || !fb || (!fb->drawable && !fb->acquire) || !fb->pixels ||
        fb->size.x <= 0 || fb->size.y <= 0) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    struct wui_tk_vk_grid_surface *gs = grid_surface_of(ctx, g, surface);
    if (!gs) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    /* The images receive a frame that image_damage_add_frame() did not see. */
    image_damage_add_all(gs);
    bool resizing = fb->transaction || !wui_tk_vec2i_eq(gs->request_size, fb->size);
    uint32_t slot_idx = 0u;
    uint64_t completed = 0u;
    if (!slot_acquire(ctx, g, resizing ? GRID_RESIZE_WAIT_NS : 0u, &slot_idx, &completed)) {
        return grid_drop(gs, "No GPU frame slot");
    }
    wui_tk_gpu_collect_retirements(ctx);
    return present_pixels(
        ctx, g, gs, slot_idx, &completed, fb, damage,
        resizing ? GRID_RESIZE_WAIT_NS : GRID_ACQUIRE_WAIT_NS);
}

wui_tk_gpu_grid_status wui_tk_gpu_present_pixels(
    wui_tk_gpu_context *ctx, struct wui_tk_grid_surface *surface,
    const struct wui_tk_framebuffer *fb, const struct wui_tk_damage *damage) {
    wui_tk_gpu_grid_status status = ctx && ctx->device_lost
        ? WUI_TK_GPU_GRID_DROPPED : present_cpu_frame(ctx, surface, fb, damage);
    return frame_finish(ctx, surface, fb, status);
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
