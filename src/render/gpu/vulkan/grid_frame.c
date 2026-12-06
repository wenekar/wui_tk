/* Vulkan 1.3 cell-grid, pixel-space UI, and CPU pixel presentation pipeline. */

#include "render/gpu/vulkan/internal.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "render/gpu/grid_build.h"
#include "render/gpu/vulkan/vulkan_grid_shaders_spv.h"
#include "wui_tk/damage.h"
#include "wui_tk/geom.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GRID_ACQUIRE_WAIT_NS 2000000ULL
#define GRID_RESIZE_WAIT_NS 20000000ULL
#define GRID_TEXEL_FORMAT VK_FORMAT_B8G8R8A8_UNORM
#define GRID_DESC_POOL_SETS 64u
#define GRID_ALL_CHANNELS \
    (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | \
     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT)

enum grid_shader_id {
    SHADER_GLYPH_VERT = 0,
    SHADER_GLYPH_FRAG = 1,
    SHADER_SHAPE_VERT = 2,
    SHADER_SHAPE_FRAG = 3,
    SHADER_COPY_FRAG = 4,
    SHADER_COUNT = 5
};

enum grid_pipe_id {
    PIPE_GLYPH = 0,
    PIPE_SUBPX = PIPE_GLYPH + WUI_TK_GPU_BLEND_COUNT,
    PIPE_SHAPE = PIPE_SUBPX + 3,
    PIPE_COPY = PIPE_SHAPE + 1,
    PIPE_COUNT = PIPE_COPY + 1
};

struct grid_push_constants {
    float viewport_size[2];
    uint32_t channel;
    uint32_t pad;
};

struct wui_tk_vk_grid_texture {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkDescriptorSet set;
    VkDescriptorPool pool;
    VkImageLayout layout;
    wui_tk_vec2i size;
};

struct wui_tk_vk_grid_surface {
    wui_tk_gpu_context *ctx;
    wui_tk_gpu_target *target;
    struct wui_tk_vk_grid_texture pixels;
    wui_tk_vec2i request_size;
    /* Highest timeline serial submitted by frames of this grid surface (covers pixels uploads). */
    uint64_t last_serial;
    struct wui_tk_vk_grid_surface *next;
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

    VkFormat pipeline_format;
    VkPipeline pipelines[PIPE_COUNT];

    struct wui_tk_vk_grid_texture atlas;
    struct wui_tk_vk_grid_texture *images;
    int n_images;
    size_t *image_offsets;
    VkBufferImageCopy *copies;
    uint32_t cap_copies;

    wui_tk_vk_buffer grid_instances[WUI_TK_VK_FRAME_SLOTS];
    wui_tk_vk_buffer grid_uploads[WUI_TK_VK_FRAME_SLOTS];
    uint32_t next_slot;

    struct wui_tk_vk_grid_surface *surfaces;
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
    return true;
}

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

static bool texture_ensure(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    struct wui_tk_vk_grid_texture *t, wui_tk_vec2i size) {
    return texture_ensure_surface(ctx, g, NULL, t, size);
}

static void texture_destroy(wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_texture *t) {
    texture_drop_image(ctx, t);
    if (t->set && t->pool && ctx->vk.FreeDescriptorSets) {
        ctx->vk.FreeDescriptorSets(ctx->device, t->pool, 1u, &t->set);
    }
    *t = (struct wui_tk_vk_grid_texture){0};
}

static const struct pipeline_spec {
    enum grid_shader_id vert;
    enum grid_shader_id frag;
    bool shape;
    int blend;
    VkColorComponentFlags mask;
} GRID_PIPELINES[PIPE_COUNT] = {
    [PIPE_GLYPH + WUI_TK_GPU_BLEND_PREMUL] = {
        SHADER_GLYPH_VERT, SHADER_GLYPH_FRAG, false, WUI_TK_GPU_BLEND_PREMUL, GRID_ALL_CHANNELS
    },
    [PIPE_GLYPH + WUI_TK_GPU_BLEND_ALPHA] = {
        SHADER_GLYPH_VERT, SHADER_GLYPH_FRAG, false, WUI_TK_GPU_BLEND_ALPHA, GRID_ALL_CHANNELS
    },
    [PIPE_GLYPH + WUI_TK_GPU_BLEND_ADDITIVE] = {
        SHADER_GLYPH_VERT, SHADER_GLYPH_FRAG, false, WUI_TK_GPU_BLEND_ADDITIVE, GRID_ALL_CHANNELS
    },
    [PIPE_GLYPH + WUI_TK_GPU_BLEND_MULTIPLY] = {
        SHADER_GLYPH_VERT, SHADER_GLYPH_FRAG, false, WUI_TK_GPU_BLEND_MULTIPLY, GRID_ALL_CHANNELS
    },
    [PIPE_GLYPH + WUI_TK_GPU_BLEND_NONE] = {
        SHADER_GLYPH_VERT, SHADER_GLYPH_FRAG, false, WUI_TK_GPU_BLEND_NONE, GRID_ALL_CHANNELS
    },
    [PIPE_SUBPX + 0] = {
        SHADER_GLYPH_VERT, SHADER_GLYPH_FRAG, false, WUI_TK_GPU_BLEND_PREMUL, VK_COLOR_COMPONENT_R_BIT
    },
    [PIPE_SUBPX + 1] = {
        SHADER_GLYPH_VERT, SHADER_GLYPH_FRAG, false, WUI_TK_GPU_BLEND_PREMUL, VK_COLOR_COMPONENT_G_BIT
    },
    [PIPE_SUBPX + 2] = {
        SHADER_GLYPH_VERT, SHADER_GLYPH_FRAG, false, WUI_TK_GPU_BLEND_PREMUL, VK_COLOR_COMPONENT_B_BIT
    },
    [PIPE_SHAPE] = {
        SHADER_SHAPE_VERT, SHADER_SHAPE_FRAG, true, WUI_TK_GPU_BLEND_PREMUL, GRID_ALL_CHANNELS
    },
    [PIPE_COPY] = {
        SHADER_GLYPH_VERT, SHADER_COPY_FRAG, false, -1, GRID_ALL_CHANNELS
    },
};

static VkPipelineColorBlendAttachmentState blend_attachment(int blend) {
    VkPipelineColorBlendAttachmentState a = {
        .blendEnable = (blend >= 0 && blend != WUI_TK_GPU_BLEND_NONE) ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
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

static const VkVertexInputAttributeDescription GLYPH_ATTRIBS[] = {
    { 0u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(struct wui_tk_gpu_glyph_inst, rect) },
    { 1u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(struct wui_tk_gpu_glyph_inst, uv) },
    { 2u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(struct wui_tk_gpu_glyph_inst, color) },
    { 3u, 0u, VK_FORMAT_R32_UINT, (uint32_t)offsetof(struct wui_tk_gpu_glyph_inst, mode) },
    { 4u, 0u, VK_FORMAT_R32_UINT, (uint32_t)offsetof(struct wui_tk_gpu_glyph_inst, blend) },
};

static const VkVertexInputAttributeDescription SHAPE_ATTRIBS[] = {
    { 0u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(struct wui_tk_gpu_shape_inst, rect) },
    { 1u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(struct wui_tk_gpu_shape_inst, color) },
    { 2u, 0u, VK_FORMAT_R32_SFLOAT, (uint32_t)offsetof(struct wui_tk_gpu_shape_inst, radius) },
    { 3u, 0u, VK_FORMAT_R32_UINT, (uint32_t)offsetof(struct wui_tk_gpu_shape_inst, mode) },
    { 4u, 0u, VK_FORMAT_R32_UINT, (uint32_t)offsetof(struct wui_tk_gpu_shape_inst, blur) },
    { 5u, 0u, VK_FORMAT_R32_UINT, (uint32_t)offsetof(struct wui_tk_gpu_shape_inst, blend) },
};

static VkPipeline pipeline_make(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    const struct pipeline_spec *spec, const VkShaderModule *shaders, VkFormat format) {
    VkPipelineShaderStageCreateInfo stages[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = shaders[spec->vert],
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = shaders[spec->frag],
            .pName = "main",
        },
    };
    VkVertexInputBindingDescription binding = {
        .binding = 0u,
        .stride = (uint32_t)(spec->shape
            ? sizeof(struct wui_tk_gpu_shape_inst)
            : sizeof(struct wui_tk_gpu_glyph_inst)),
        .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
    };
    VkPipelineVertexInputStateCreateInfo input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1u,
        .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = spec->shape
            ? (uint32_t)(sizeof(SHAPE_ATTRIBS) / sizeof(SHAPE_ATTRIBS[0]))
            : (uint32_t)(sizeof(GLYPH_ATTRIBS) / sizeof(GLYPH_ATTRIBS[0])),
        .pVertexAttributeDescriptions = spec->shape ? SHAPE_ATTRIBS : GLYPH_ATTRIBS,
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
    VkPipelineColorBlendAttachmentState attachment = blend_attachment(spec->blend);
    attachment.colorWriteMask = spec->mask;
    VkPipelineColorBlendStateCreateInfo blend = {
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
        .pColorBlendState = &blend,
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

static void pipelines_destroy(wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g) {
    for (int i = 0; i < PIPE_COUNT; i++) {
        if (g->pipelines[i]) {
            ctx->vk.DestroyPipeline(ctx->device, g->pipelines[i], NULL);
            g->pipelines[i] = VK_NULL_HANDLE;
        }
    }
    g->pipeline_format = VK_FORMAT_UNDEFINED;
}

static bool pipelines_ensure(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g, VkFormat format) {
    if (g->pipeline_format == format) {
        return true;
    }
    if (g->pipeline_format != VK_FORMAT_UNDEFINED) {
        grid_wait_idle(ctx);
    }
    pipelines_destroy(ctx, g);

    const struct {
        const uint32_t *code;
        size_t size;
    } sources[SHADER_COUNT] = {
        [SHADER_GLYPH_VERT] = { glyph_vert_spv, glyph_vert_spv_size },
        [SHADER_GLYPH_FRAG] = { glyph_frag_spv, glyph_frag_spv_size },
        [SHADER_SHAPE_VERT] = { shape_vert_spv, shape_vert_spv_size },
        [SHADER_SHAPE_FRAG] = { shape_frag_spv, shape_frag_spv_size },
        [SHADER_COPY_FRAG] = { copy_frag_spv, copy_frag_spv_size },
    };
    VkShaderModule shaders[SHADER_COUNT] = {0};
    bool ok = true;
    for (int i = 0; i < SHADER_COUNT && ok; i++) {
        VkShaderModuleCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = sources[i].size,
            .pCode = sources[i].code,
        };
        ok = ctx->vk.CreateShaderModule(ctx->device, &info, NULL, &shaders[i]) == VK_SUCCESS;
    }
    for (int i = 0; i < PIPE_COUNT && ok; i++) {
        g->pipelines[i] = pipeline_make(ctx, g, &GRID_PIPELINES[i], shaders, format);
        ok = (g->pipelines[i] != VK_NULL_HANDLE);
    }
    for (int i = 0; i < SHADER_COUNT; i++) {
        if (shaders[i]) {
            ctx->vk.DestroyShaderModule(ctx->device, shaders[i], NULL);
        }
    }
    if (!ok) {
        pipelines_destroy(ctx, g);
        return false;
    }
    g->pipeline_format = format;
    return true;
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
    ctx->grid = g;
    return g;

fail:
    if (g->sampler) ctx->vk.DestroySampler(device, g->sampler, NULL);
    if (g->pipeline_layout) ctx->vk.DestroyPipelineLayout(device, g->pipeline_layout, NULL);
    if (g->desc_layout) ctx->vk.DestroyDescriptorSetLayout(device, g->desc_layout, NULL);
    wui_tk_gpu_build_release(&g->build);
    free(g);
    return NULL;
}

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
    *gs = (struct wui_tk_vk_grid_surface){0};
}

void wui_tk_vk_grid_destroy(wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->grid) {
        return;
    }
    struct wui_tk_vk_grid_state *g = ctx->grid;
    while (g->surfaces) {
        struct wui_tk_vk_grid_surface *gs = g->surfaces;
        grid_surface_release_internal(gs);
    }
    for (uint32_t i = 0u; i < WUI_TK_VK_FRAME_SLOTS; i++) {
        wui_tk_vk_buffer_destroy(ctx, &g->grid_instances[i]);
        wui_tk_vk_buffer_destroy(ctx, &g->grid_uploads[i]);
    }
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
    uint64_t wait_ns, uint32_t *out_idx) {
    uint64_t completed = wui_tk_gpu_completed_serial(ctx);
    for (uint32_t i = 0u; i < WUI_TK_VK_FRAME_SLOTS; i++) {
        uint32_t idx = (g->next_slot + i) % WUI_TK_VK_FRAME_SLOTS;
        if (ctx->slots[idx].submitted_serial == 0u ||
            completed >= ctx->slots[idx].submitted_serial) {
            g->next_slot = (idx + 1u) % WUI_TK_VK_FRAME_SLOTS;
            *out_idx = idx;
            return true;
        }
    }
    uint32_t idx = g->next_slot;
    uint64_t need = ctx->slots[idx].submitted_serial;
    if (wait_ns > 0u && wui_tk_gpu_wait_serial(ctx, need, wait_ns)) {
        g->next_slot = (idx + 1u) % WUI_TK_VK_FRAME_SLOTS;
        *out_idx = idx;
        return true;
    }
    return false;
}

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
        wui_tk_gpu_target_desc d = *td;
        d.width = (uint32_t)size.x;
        d.height = (uint32_t)size.y;
        d.allow_tearing = ctx->maint1 ? td->allow_tearing : (td->allow_tearing || transaction);
        d.owns_vk_surface = false;
        gs->target = wui_tk_gpu_target_create(ctx, &d);
        if (!gs->target) {
            return false;
        }
    }
    gs->target->allow_tearing = td->allow_tearing;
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
    bool unpaced, bool transaction, uint64_t wait_ns,
    uint32_t *out_image_index, uint32_t *out_acq_idx) {
    wui_tk_gpu_target *t = gs->target;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!t->sc.swapchain || t->sc.acquire_count == 0u) {
            return false;
        }
        VkResult vr = VK_SUCCESS;
        if (wui_tk_vk_acquire_image(t, wait_ns, out_image_index, out_acq_idx, &vr)) {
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

static void pass_begin_view(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g, VkCommandBuffer cmd,
    VkImage image, VkImageView view, VkExtent2D extent, wui_tk_vec2i canvas,
    bool stretch_scale, const VkClearColorValue *clear) {
    VkImageMemoryBarrier2 to_target = image_barrier(
        image,
        VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    to_target.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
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
        .loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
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

    /* During maintenance1 STRETCH scaling, draw the logical canvas into the old swapchain extent
     * so the presentation engine stretches it back to the live window size. */
    VkViewport viewport = {
        .width = stretch_scale ? (float)extent.width : (float)canvas.x,
        .height = stretch_scale ? (float)extent.height : (float)canvas.y,
        .maxDepth = 1.0f,
    };
    ctx->vk.CmdSetViewport(cmd, 0u, 1u, &viewport);
    struct grid_push_constants push = {
        .viewport_size = { (float)canvas.x, (float)canvas.y },
    };
    ctx->vk.CmdPushConstants(
        cmd, g->pipeline_layout,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        0u, (uint32_t)sizeof(push), &push);
}

static void pass_begin(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g, VkCommandBuffer cmd,
    const wui_tk_gpu_target *t, uint32_t image_index, wui_tk_vec2i canvas,
    const VkClearColorValue *clear) {
    pass_begin_view(ctx, g, cmd, t->sc.images[image_index], t->sc.views[image_index],
                    t->sc.extent, canvas, target_uses_stretch(t, canvas), clear);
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
    uint32_t image_index, uint32_t acq_idx, bool unpaced, bool transaction,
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
    if (!wui_tk_vk_acquire_present_slot(t, image_index, &pslot_idx)) {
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
    VkSemaphoreSubmitInfo wait = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = acq_sem,
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };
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
        .waitSemaphoreInfoCount = 1u,
        .pWaitSemaphoreInfos = &wait,
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &cinfo,
        .signalSemaphoreInfoCount = 2u,
        .pSignalSemaphoreInfos = sigs,
    };
    if (ctx->vk.QueueSubmit2(ctx->graphics_queue, 1u, &sinfo, VK_NULL_HANDLE) != VK_SUCCESS) {
        wui_tk_vk_abandon_image(t, image_index, acq_idx, 0u);
        return SUBMIT_FAILED;
    }
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    gs->last_serial = serial;
    wui_tk_vk_mark_acquire_consumed(t, acq_idx, serial);

    if (wui_tk_vk_present(t, image_index, pslot_idx, serial, unpaced, transaction, hook) ==
        WUI_TK_VK_PRESENT_SHOWN) {
        return SUBMIT_PRESENTED;
    }
    return SUBMIT_NOT_PRESENTED;
}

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
    g->atlas.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    for (int i = 0; i < b->n_images; i++) {
        if (wui_tk_gpu_image_needs_upload(b, i)) {
            g->images[i].layout = VK_IMAGE_LAYOUT_UNDEFINED;
        }
    }
}

static void commands_record(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    VkCommandBuffer cmd, uint32_t slot_idx,
    const size_t offsets[WUI_TK_GPU_ST_COUNT], wui_tk_vec2i bounds,
    bool stretch_scale, VkExtent2D extent) {
    const struct wui_tk_gpu_build *b = &g->build;
    VkBuffer inst_buf = g->grid_instances[slot_idx].buffer;
    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    VkDescriptorSet bound_set = VK_NULL_HANDLE;
    VkDeviceSize bound_offset = (VkDeviceSize)-1;
    wui_tk_rect2i bound_scissor = {0};
    uint32_t bound_channel = 0u;

    for (uint32_t i = 0u; i < b->n_cmds; i++) {
        const struct wui_tk_gpu_cmd *c = &b->cmds[i];
        wui_tk_rect2i scissor = c->scissor;
        if (!c->count || !wui_tk_rect2i_clip(&scissor, bounds)) {
            continue;
        }
        if (stretch_scale) {
            scissor = scale_scissor_to_extent(scissor, bounds, extent);
            if (scissor.width <= 0 || scissor.height <= 0) {
                continue;
            }
        }
        if (!wui_tk_rect2i_eq(scissor, bound_scissor)) {
            set_scissor(ctx, cmd, scissor);
            bound_scissor = scissor;
        }
        if (c->kind != WUI_TK_GPU_CMD_SHAPE) {
            VkDescriptorSet set = c->image ? g->images[c->image - 1].set : g->atlas.set;
            if (set != bound_set) {
                ctx->vk.CmdBindDescriptorSets(
                    cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->pipeline_layout,
                    0u, 1u, &set, 0u, NULL);
                bound_set = set;
            }
        }
        VkDeviceSize offset = offsets[c->stream];
        if (offset != bound_offset) {
            ctx->vk.CmdBindVertexBuffers(cmd, 0u, 1u, &inst_buf, &offset);
            bound_offset = offset;
        }
        int passes = (c->kind == WUI_TK_GPU_CMD_SUBPX) ? 3 : 1;
        int blend_pipe = (int)wui_tk_gpu_stream_blend(
            b, (enum wui_tk_gpu_stream_id)c->stream, c->start);
        for (int pass = 0; pass < passes; pass++) {
            int pipe_idx = (c->kind == WUI_TK_GPU_CMD_SHAPE) ? PIPE_SHAPE
                         : (c->kind == WUI_TK_GPU_CMD_SUBPX) ? (PIPE_SUBPX + pass)
                         : (PIPE_GLYPH + blend_pipe);
            VkPipeline pipeline = g->pipelines[pipe_idx];
            if (pipeline != bound_pipeline) {
                ctx->vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                bound_pipeline = pipeline;
            }
            uint32_t channel = (uint32_t)pass;
            if (c->kind == WUI_TK_GPU_CMD_SUBPX && channel != bound_channel) {
                ctx->vk.CmdPushConstants(
                    cmd, g->pipeline_layout,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    (uint32_t)offsetof(struct grid_push_constants, channel),
                    (uint32_t)sizeof(channel), &channel);
                bound_channel = channel;
            }
            ctx->vk.CmdDraw(cmd, 6u, c->count, 0u, c->start);
        }
    }
}

static wui_tk_gpu_grid_status draw_built(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    struct wui_tk_vk_grid_surface *gs, uint32_t slot_idx,
    const wui_tk_framebuffer *fb, uint32_t base, uint64_t wait_ns, bool *out_submitted) {
    size_t offsets[WUI_TK_GPU_ST_COUNT];
    size_t instance_bytes = wui_tk_gpu_build_instance_layout(&g->build, offsets);
    if (!textures_sync(ctx, g) ||
        !wui_tk_vk_buffer_ensure(
            ctx, &g->grid_instances[slot_idx], instance_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        !uploads_stage(ctx, g, slot_idx)) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    wui_tk_gpu_build_copy_instances(&g->build, offsets, g->grid_instances[slot_idx].mapped);

    const wui_tk_gpu_target_desc *td = frame_drawable_desc(fb);
    if (!grid_target_prepare(ctx, g, gs, td, fb->size, fb->transaction)) {
        return WUI_TK_GPU_GRID_DROPPED;
    }

    uint32_t image_index = 0u;
    uint32_t acq_idx = 0u;
    if (!grid_swapchain_acquire(ctx, g, gs, fb->size, td->allow_tearing, fb->transaction,
                                wait_ns, &image_index, &acq_idx)) {
        return WUI_TK_GPU_GRID_DROPPED;
    }

    wui_tk_vk_frame_slot *slot = &ctx->slots[slot_idx];
    if (!frame_begin(ctx, slot)) {
        wui_tk_vk_abandon_image(gs->target, image_index, acq_idx, 0u);
        return WUI_TK_GPU_GRID_DROPPED;
    }
    if (!uploads_record(ctx, g, slot->cmd, slot_idx)) {
        (void)ctx->vk.EndCommandBuffer(slot->cmd);
        uploads_forget(g);
        wui_tk_vk_abandon_image(gs->target, image_index, acq_idx, 0u);
        return WUI_TK_GPU_GRID_DROPPED;
    }

    float color[4];
    wui_tk_gpu_color(base, 1.0f, color);
    const VkClearColorValue clear = { .float32 = { color[0], color[1], color[2], color[3] } };
    pass_begin(ctx, g, slot->cmd, gs->target, image_index, fb->size, &clear);
    commands_record(ctx, g, slot->cmd, slot_idx, offsets, target_bounds(gs->target, fb->size),
                    target_uses_stretch(gs->target, fb->size), gs->target->sc.extent);
    enum frame_submit_result submit = frame_submit(
        ctx, gs, slot, image_index, acq_idx, td->allow_tearing, fb->transaction, td->present);
    if (submit == SUBMIT_FAILED) {
        uploads_forget(g);
        return WUI_TK_GPU_GRID_DROPPED;
    }
    *out_submitted = true;
    return submit == SUBMIT_PRESENTED ? WUI_TK_GPU_GRID_PRESENTED : WUI_TK_GPU_GRID_DROPPED;
}

wui_tk_gpu_grid_status wui_tk_gpu_draw_grid_frame(
    wui_tk_gpu_context *ctx, struct wui_tk_framebuffer *fb,
    struct wui_tk_grid_surface *surface, const wui_tk_gpu_grid_frame *frame) {
    struct wui_tk_vk_grid_state *g = grid_state_ensure(ctx);
    if (!g || !surface || !fb || !frame || (!fb->drawable && !fb->acquire) ||
        fb->size.x <= 0 || fb->size.y <= 0) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    struct wui_tk_vk_grid_surface *gs = grid_surface_of(ctx, g, surface);
    if (!gs) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    bool resizing = fb->transaction || !wui_tk_vec2i_eq(gs->request_size, fb->size);
    uint32_t slot_idx = 0u;
    if (!slot_acquire(ctx, g, resizing ? GRID_RESIZE_WAIT_NS : 0u, &slot_idx)) {
        return WUI_TK_GPU_GRID_DROPPED;
    }
    if (!wui_tk_gpu_build_frame(&g->build, frame, fb->size)) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    bool submitted = false;
    wui_tk_gpu_grid_status st = draw_built(
        ctx, g, gs, slot_idx, fb, frame->base,
        resizing ? GRID_RESIZE_WAIT_NS : GRID_ACQUIRE_WAIT_NS, &submitted);
    if (submitted) {
        wui_tk_gpu_build_commit(&g->build);
    } else {
        wui_tk_gpu_build_abort(&g->build);
    }
    return st;
}

/* Records and submits a built grid frame into target, copies target into readback, and waits
 * for the submission. The upload rollback matches draw_built(): a recording or submission
 * failure forgets the atlas layout so that the next frame uploads it again. */
static wui_tk_status offscreen_draw_built(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g, uint32_t slot_idx,
    wui_tk_vec2i size, uint32_t base, wui_tk_vk_image_slot *target,
    wui_tk_vk_buffer *readback, uint32_t *out_argb) {
    const size_t bytes = (size_t)size.x * (size_t)size.y * 4u;
    size_t offsets[WUI_TK_GPU_ST_COUNT];
    size_t instance_bytes = wui_tk_gpu_build_instance_layout(&g->build, offsets);
    if (!textures_sync(ctx, g) ||
        !wui_tk_vk_buffer_ensure(
            ctx, &g->grid_instances[slot_idx], instance_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        !uploads_stage(ctx, g, slot_idx) ||
        !wui_tk_vk_create_image_2d(
            ctx, (uint32_t)size.x, (uint32_t)size.y, GRID_TEXEL_FORMAT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, target) ||
        !wui_tk_vk_buffer_ensure_readback(ctx, readback, bytes)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_gpu_build_copy_instances(&g->build, offsets, g->grid_instances[slot_idx].mapped);

    wui_tk_vk_frame_slot *slot = &ctx->slots[slot_idx];
    if (!frame_begin(ctx, slot)) {
        return WUI_TK_ERR_IO;
    }
    VkCommandBuffer cmd = slot->cmd;
    if (!uploads_record(ctx, g, cmd, slot_idx)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        uploads_forget(g);
        return WUI_TK_ERR_IO;
    }
    float color[4];
    wui_tk_gpu_color(base, 1.0f, color);
    const VkClearColorValue clear = { .float32 = { color[0], color[1], color[2], color[3] } };
    const VkExtent2D extent = { (uint32_t)size.x, (uint32_t)size.y };
    pass_begin_view(ctx, g, cmd, target->image, target->view, extent, size, false, &clear);
    commands_record(ctx, g, cmd, slot_idx, offsets, size, false, extent);
    ctx->vk.CmdEndRendering(cmd);
    wui_tk_vk_record_image_barrier(
        ctx, cmd, target->image,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy copy = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
        .imageExtent = { extent.width, extent.height, 1u },
    };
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
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &cinfo,
        .signalSemaphoreInfoCount = 1u,
        .pSignalSemaphoreInfos = &sig,
    };
    if (ctx->vk.QueueSubmit2(ctx->graphics_queue, 1u, &sinfo, VK_NULL_HANDLE) != VK_SUCCESS) {
        uploads_forget(g);
        return WUI_TK_ERR_IO;
    }
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    if (!wui_tk_gpu_wait_serial(ctx, serial, UINT64_MAX)) {
        return WUI_TK_ERR_IO;
    }
    wui_tk_vk_buffer_invalidate(ctx, readback);
    memcpy(out_argb, readback->mapped, bytes);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_gpu_grid_render_offscreen(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_grid_frame *frame, wui_tk_vec2i size,
    uint32_t *out_argb, size_t out_bytes) {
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
    if (!slot_acquire(ctx, g, UINT64_MAX, &slot_idx) ||
        !pipelines_ensure(ctx, g, GRID_TEXEL_FORMAT)) {
        return WUI_TK_ERR_IO;
    }
    if (!wui_tk_gpu_build_frame(&g->build, frame, size)) {
        return WUI_TK_ERR_VALIDATION;
    }
    wui_tk_vk_image_slot target = {0};
    wui_tk_vk_buffer readback = {0};
    wui_tk_status st = offscreen_draw_built(ctx, g, slot_idx, size, frame->base, &target,
                                            &readback, out_argb);
    if (st == WUI_TK_OK) {
        wui_tk_gpu_build_commit(&g->build);
    } else {
        wui_tk_gpu_build_abort(&g->build);
        /* A recorded or submitted command buffer can still reference the target. */
        grid_wait_idle(ctx);
    }
    wui_tk_vk_destroy_image_slot(ctx, &target);
    wui_tk_vk_buffer_destroy(ctx, &readback);
    return st;
}

static bool present_pixels(
    wui_tk_gpu_context *ctx, struct wui_tk_vk_grid_state *g,
    struct wui_tk_vk_grid_surface *gs, uint32_t slot_idx,
    const wui_tk_framebuffer *fb, const wui_tk_damage *damage, uint64_t wait_ns) {
    const wui_tk_gpu_target_desc *td = frame_drawable_desc(fb);
    if (!grid_target_prepare(ctx, g, gs, td, fb->size, fb->transaction)) {
        return false;
    }

    bool whole = !gs->pixels.image || !wui_tk_vec2i_eq(gs->pixels.size, fb->size) ||
                 gs->pixels.layout == VK_IMAGE_LAYOUT_UNDEFINED;
    wui_tk_rect2i rects[WUI_TK_DAMAGE_MAX_RECTS];
    size_t bytes = 0u;
    int n = wui_tk_gpu_pixels_rects(fb, damage, whole, rects, &bytes);
    struct wui_tk_gpu_glyph_inst quad;
    wui_tk_gpu_pixels_quad(fb->size, &quad);
    if (!texture_ensure_surface(ctx, g, gs, &gs->pixels, fb->size) ||
        !wui_tk_vk_buffer_ensure(
            ctx, &g->grid_instances[slot_idx], sizeof(quad), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        (bytes && !wui_tk_vk_buffer_ensure(
            ctx, &g->grid_uploads[slot_idx], bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT))) {
        return false;
    }
    memcpy(g->grid_instances[slot_idx].mapped, &quad, sizeof(quad));
    if (bytes) {
        wui_tk_gpu_pixels_pack(fb, rects, n, g->grid_uploads[slot_idx].mapped);
    }

    uint32_t image_index = 0u;
    uint32_t acq_idx = 0u;
    if (!grid_swapchain_acquire(ctx, g, gs, fb->size, td->allow_tearing, fb->transaction,
                                wait_ns, &image_index, &acq_idx)) {
        return false;
    }
    wui_tk_vk_frame_slot *slot = &ctx->slots[slot_idx];
    if (!frame_begin(ctx, slot)) {
        wui_tk_vk_abandon_image(gs->target, image_index, acq_idx, 0u);
        return false;
    }

    VkCommandBuffer cmd = slot->cmd;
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
        gs->pixels.layout = VK_IMAGE_LAYOUT_UNDEFINED;
        wui_tk_vk_abandon_image(gs->target, image_index, acq_idx, 0u);
        return false;
    }

    pass_begin(ctx, g, cmd, gs->target, image_index, fb->size, NULL);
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
    ctx->vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->pipelines[PIPE_COPY]);
    ctx->vk.CmdDraw(cmd, 6u, 1u, 0u, 0u);
    enum frame_submit_result submit = frame_submit(
        ctx, gs, slot, image_index, acq_idx, td->allow_tearing, fb->transaction, td->present);
    if (submit == SUBMIT_FAILED) {
        gs->pixels.layout = VK_IMAGE_LAYOUT_UNDEFINED;
        return false;
    }
    return submit == SUBMIT_PRESENTED;
}

wui_tk_gpu_grid_status wui_tk_gpu_present_pixels(
    wui_tk_gpu_context *ctx, struct wui_tk_grid_surface *surface,
    const struct wui_tk_framebuffer *fb, const struct wui_tk_damage *damage) {
    struct wui_tk_vk_grid_state *g = grid_state_ensure(ctx);
    if (!g || !surface || !fb || (!fb->drawable && !fb->acquire) || !fb->pixels ||
        fb->size.x <= 0 || fb->size.y <= 0) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    struct wui_tk_vk_grid_surface *gs = grid_surface_of(ctx, g, surface);
    if (!gs) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    bool resizing = fb->transaction || !wui_tk_vec2i_eq(gs->request_size, fb->size);
    uint32_t slot_idx = 0u;
    if (!slot_acquire(ctx, g, resizing ? GRID_RESIZE_WAIT_NS : 0u, &slot_idx)) {
        return WUI_TK_GPU_GRID_DROPPED;
    }
    return present_pixels(
        ctx, g, gs, slot_idx, fb, damage,
        resizing ? GRID_RESIZE_WAIT_NS : GRID_ACQUIRE_WAIT_NS)
        ? WUI_TK_GPU_GRID_PRESENTED
        : WUI_TK_GPU_GRID_DROPPED;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
