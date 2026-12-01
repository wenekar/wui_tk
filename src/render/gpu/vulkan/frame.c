/* Vulkan 1.3 frame recording, buffer uploads, offscreen readback, and target present. */

#include "render/gpu/vulkan/internal.h"
#include "base/grow.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool push_staging_buffer(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                const void *data, size_t bytes, VkBuffer *out_buf) {
    if (!WUI_TK_GROW(slot->staging_buffers, slot->staging_cap, slot->staging_count + 1u)) {
        return false;
    }
    wui_tk_vk_buffer *st = &slot->staging_buffers[slot->staging_count];
    memset(st, 0, sizeof(*st));
    if (!wui_tk_vk_buffer_ensure(ctx, st, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
        return false;
    }
    memcpy(st->mapped, data, bytes);
    slot->staging_count++;
    *out_buf = st->buffer;
    return true;
}

static bool flush_atlas_slot(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                             VkCommandBuffer cmd, uint64_t serial,
                             wui_tk_vk_image_slot *atlas_slot, uint32_t req_w, uint32_t req_h,
                             uint32_t req_format, uint8_t **io_pending,
                             size_t *io_pending_bytes, bool *io_dirty) {
    if (!*io_dirty || !*io_pending) {
        return true;
    }
    VkFormat atlas_fmt = VK_FORMAT_R8_UNORM;
    if (req_format == WUI_TK_GLYPH_ATLAS_RGBA8) {
        atlas_fmt = VK_FORMAT_R8G8B8A8_UNORM;
    } else if (req_format == WUI_TK_GLYPH_ATLAS_BGRA8) {
        atlas_fmt = VK_FORMAT_B8G8R8A8_UNORM;
    }

    if (atlas_slot->image) {
        if (!wui_tk_vk_retire_image_resources(
                ctx, serial,
                atlas_slot->image, atlas_slot->memory, atlas_slot->view, false)) {
            return false;
        }
        memset(atlas_slot, 0, sizeof(*atlas_slot));
    }

    if (!wui_tk_vk_create_image_2d(
            ctx, req_w, req_h, atlas_fmt,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, atlas_slot)) {
        return false;
    }

    VkBuffer stage_buf = VK_NULL_HANDLE;
    if (!push_staging_buffer(ctx, slot, *io_pending, *io_pending_bytes, &stage_buf)) {
        return false;
    }

    wui_tk_vk_record_image_barrier(
        ctx, cmd, atlas_slot->image,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

    VkBufferImageCopy region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
        .imageExtent = { atlas_slot->width, atlas_slot->height, 1u },
    };
    ctx->vk.CmdCopyBufferToImage(cmd, stage_buf, atlas_slot->image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);

    wui_tk_vk_record_image_barrier(
        ctx, cmd, atlas_slot->image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    atlas_slot->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    free(*io_pending);
    *io_pending = NULL;
    *io_pending_bytes = 0u;
    *io_dirty = false;
    return true;
}

static bool flush_pending_uploads(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                  VkCommandBuffer cmd, uint64_t serial) {
    if (!flush_atlas_slot(
            ctx, slot, cmd, serial, &ctx->glyph_atlas,
            ctx->glyph_atlas_req_width, ctx->glyph_atlas_req_height,
            ctx->glyph_atlas_req_format,
            &ctx->glyph_atlas_pending, &ctx->glyph_atlas_pending_bytes,
            &ctx->glyph_atlas_dirty)) {
        return false;
    }
    if (!flush_atlas_slot(
            ctx, slot, cmd, serial, &ctx->glyph_atlas_rgba,
            ctx->glyph_atlas_rgba_req_width, ctx->glyph_atlas_rgba_req_height,
            ctx->glyph_atlas_rgba_req_format,
            &ctx->glyph_atlas_rgba_pending, &ctx->glyph_atlas_rgba_pending_bytes,
            &ctx->glyph_atlas_rgba_dirty)) {
        return false;
    }

    for (uint32_t i = 1u; i < ctx->image_slots_cap; i++) {
        wui_tk_vk_image_slot *img = &ctx->image_slots[i];
        if (!img->live) {
            continue;
        }
        if (!img->external && img->needs_upload && img->pending_pixels) {
            VkBuffer stage_buf = VK_NULL_HANDLE;
            if (!push_staging_buffer(ctx, slot, img->pending_pixels, img->pending_bytes, &stage_buf)) {
                return false;
            }
            wui_tk_vk_record_image_barrier(
                ctx, cmd, img->image,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

            VkBufferImageCopy region = {
                .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
                .imageExtent = { img->width, img->height, 1u },
            };
            ctx->vk.CmdCopyBufferToImage(cmd, stage_buf, img->image,
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);

            wui_tk_vk_record_image_barrier(
                ctx, cmd, img->image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            img->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            free(img->pending_pixels);
            img->pending_pixels = NULL;
            img->pending_bytes = 0u;
            img->needs_upload = false;
        } else if (img->external && img->image &&
                   img->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            wui_tk_vk_record_image_barrier(
                ctx, cmd, img->image,
                img->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            img->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }
    return true;
}

/* Adds image idx's one-shot timeline wait to this submit when one is pending. */
static void queue_image_wait(wui_tk_gpu_context *ctx, uint32_t idx,
                             VkSemaphoreSubmitInfo *extra_waits, uint32_t *extra_wait_count,
                             uint32_t max_extra_waits) {
    wui_tk_vk_image_slot *img = &ctx->image_slots[idx];
    if (!img->wait_pending || img->wait_semaphore == VK_NULL_HANDLE ||
        *extra_wait_count >= max_extra_waits) {
        return;
    }
    extra_waits[(*extra_wait_count)++] = (VkSemaphoreSubmitInfo){
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = img->wait_semaphore,
        .value = img->wait_semaphore_value,
        .stageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
    };
    img->wait_pending = false;
}

/* Returns the pool index of the live image bound to explicit slot, or 0 when none is bound. */
static uint32_t bound_slot_image(const wui_tk_gpu_context *ctx, uint8_t slot) {
    if (slot >= WUI_TK_VK_TEXTURE_ARRAY_COUNT || wui_tk_image_handle_is_nil(ctx->bound_slots[slot])) {
        return 0u;
    }
    uint32_t idx = wui_tk_slot_pool_lookup(
        &ctx->image_pool, wui_tk_slot_handle_from_image(ctx->bound_slots[slot]));
    if (idx == 0u || idx >= ctx->image_slots_cap || !ctx->image_slots[idx].live ||
        ctx->image_slots[idx].view == VK_NULL_HANDLE) {
        return 0u;
    }
    return idx;
}

static bool prepare_scene_buffers(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                  const wui_tk_scene *scene, uint32_t frame_time_ms,
                                  uint32_t *out_instance_count,
                                  VkSemaphoreSubmitInfo *extra_waits, uint32_t *extra_wait_count,
                                  uint32_t max_extra_waits) {
    *out_instance_count = 0u;
    *extra_wait_count = 0u;

    uint32_t inst_count = scene ? scene->instance_count : 0u;
    if (inst_count > 0u) {
        if (!WUI_TK_GROW(ctx->scratch_instances, ctx->scratch_instances_cap, inst_count)) {
            return false;
        }
        memcpy(ctx->scratch_instances, scene->instances,
               (size_t)inst_count * sizeof(wui_tk_instance));
    }

    uint32_t xform_count = (scene && scene->xform_count > 0u) ? scene->xform_count : 1u;
    if (!WUI_TK_GROW(ctx->scratch_xforms, ctx->scratch_xforms_cap, xform_count)) {
        return false;
    }
    if (scene && scene->xform_count > 0u) {
        memcpy(ctx->scratch_xforms, scene->xforms, (size_t)xform_count * sizeof(wui_tk_xform));
    } else {
        ctx->scratch_xforms[0] = wui_tk_xform_identity();
    }

    if (scene && ctx->late_latch_fn) {
        wui_tk_scene mutable_scene = *scene;
        mutable_scene.instances = inst_count > 0u ? ctx->scratch_instances : NULL;
        mutable_scene.xforms = ctx->scratch_xforms;
        mutable_scene.xform_count = xform_count;
        ctx->late_latch_fn(ctx->late_latch_user, &mutable_scene, frame_time_ms);
    }

    /* Populate texture descriptor array, defaulting every slot to 1x1 white fallback. */
    VkImageView slot_views[WUI_TK_VK_TEXTURE_ARRAY_COUNT];
    bool slot_locked[WUI_TK_VK_TEXTURE_ARRAY_COUNT];
    for (uint32_t i = 0u; i < WUI_TK_VK_TEXTURE_ARRAY_COUNT; i++) {
        slot_views[i] = ctx->fallback_white.view;
        slot_locked[i] = false;
    }
    slot_locked[0] = true;

    /* Explicit-slot draws (anim_start_ms 0) sample the image bound to their slot with
     * wui_tk_gpu_bind_external_vk_slot. They claim their slots before any image index is
     * resolved, so a dynamic image can never spill into a bound slot whichever is drawn first. An
     * explicit draw whose slot has nothing bound moves to the white fallback in slot 0, as on
     * Metal, instead of sampling whatever dynamic image takes that slot. */
    for (uint32_t i = 0u; i < inst_count; i++) {
        wui_tk_instance *inst = &ctx->scratch_instances[i];
        if (wui_tk_unpack_primitive_kind(inst->kind_and_corners) != WUI_TK_PRIM_TEXTURED ||
            inst->anim_duration_ms != 0u || inst->anim_start_ms != 0u) {
            continue;
        }
        uint8_t explicit_slot = wui_tk_unpack_texture_slot(inst->easing_and_texture);
        if (explicit_slot == 0u) {
            continue;
        }
        uint32_t idx = bound_slot_image(ctx, explicit_slot);
        if (idx == 0u) {
            inst->easing_and_texture = wui_tk_pack_easing_and_texture(
                wui_tk_unpack_easing(inst->easing_and_texture), 0u);
            continue;
        }
        if (!slot_locked[explicit_slot]) {
            slot_locked[explicit_slot] = true;
            slot_views[explicit_slot] = ctx->image_slots[idx].view;
            queue_image_wait(ctx, idx, extra_waits, extra_wait_count, max_extra_waits);
        }
    }

    /* One frame binds at most 31 textures: an image that finds every slot taken falls back to the
     * white texture in slot 0. The Metal backend splits the draw into batches with their own
     * bindings instead (resolve_scene_textures in metal/render.m); port that here once it can be
     * tested on Vulkan. */
    for (uint32_t i = 0u; i < inst_count; i++) {
        wui_tk_instance *inst = &ctx->scratch_instances[i];
        if (wui_tk_unpack_primitive_kind(inst->kind_and_corners) != WUI_TK_PRIM_TEXTURED ||
            inst->anim_duration_ms != 0u || inst->anim_start_ms == 0u) {
            continue;
        }
        uint32_t idx = inst->anim_start_ms;
        uint8_t resolved_slot = 0u;
        if (idx < ctx->image_slots_cap && ctx->image_slots[idx].live &&
            ctx->image_slots[idx].view != VK_NULL_HANDLE) {
            VkImageView view = ctx->image_slots[idx].view;
            uint8_t pref = (uint8_t)(WUI_TK_TEX_SLOT_FIRST_DYNAMIC +
                                     ((idx - 1u) % (WUI_TK_TEX_SLOT_PROGRAM_MONITOR - WUI_TK_TEX_SLOT_FIRST_DYNAMIC)));
            if (!slot_locked[pref] || slot_views[pref] == view) {
                resolved_slot = pref;
            } else {
                for (uint8_t s = 1u; s < WUI_TK_VK_TEXTURE_ARRAY_COUNT; s++) {
                    if (!slot_locked[s] || slot_views[s] == view) {
                        resolved_slot = s;
                        break;
                    }
                }
            }
            if (resolved_slot != 0u) {
                slot_locked[resolved_slot] = true;
                slot_views[resolved_slot] = view;
                queue_image_wait(ctx, idx, extra_waits, extra_wait_count, max_extra_waits);
            }
        }
        inst->easing_and_texture = wui_tk_pack_easing_and_texture(
            wui_tk_unpack_easing(inst->easing_and_texture), resolved_slot);
    }

    /* Upload instance SSBO. */
    size_t inst_bytes = (inst_count > 0u ? (size_t)inst_count : 1u) * sizeof(wui_tk_instance);
    if (!wui_tk_vk_buffer_ensure(ctx, &slot->instances, inst_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        return false;
    }
    if (inst_count > 0u) {
        memcpy(slot->instances.mapped, ctx->scratch_instances, inst_bytes);
    } else {
        memset(slot->instances.mapped, 0, sizeof(wui_tk_instance));
    }

    /* Upload transform SSBO. */
    if (!WUI_TK_GROW(ctx->scratch_transforms, ctx->scratch_transforms_cap, xform_count)) {
        return false;
    }
    for (uint32_t i = 0u; i < xform_count; i++) {
        wui_tk_xform xf = ctx->scratch_xforms[i];
        float a = 1.0f + xf.xx;
        float b = xf.xy;
        float c = xf.yx;
        float d = 1.0f + xf.yy;
        float sx = sqrtf(a * a + c * c);
        float sy = sqrtf(b * b + d * d);
        float min_scale = sx < sy ? sx : sy;
        if (min_scale < 0.001f) {
            min_scale = 0.001f;
        }
        ctx->scratch_transforms[i] = (wui_tk_vk_transform_gpu){
            .mat = { xf.xx, xf.xy, xf.yx, xf.yy },
            .extra = { xf.dx, xf.dy, wui_tk_xform_opacity(xf), min_scale },
        };
    }
    size_t tf_bytes = (size_t)xform_count * sizeof(wui_tk_vk_transform_gpu);
    if (!wui_tk_vk_buffer_ensure(ctx, &slot->transforms, tf_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        return false;
    }
    memcpy(slot->transforms.mapped, ctx->scratch_transforms, tf_bytes);

    /* Upload clip rects SSBO. */
    uint32_t clip_count = (scene && scene->clip_count > 0u) ? scene->clip_count : 1u;
    size_t clip_bytes = (size_t)clip_count * sizeof(wui_tk_clip_rect);
    if (!wui_tk_vk_buffer_ensure(ctx, &slot->clips, clip_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        return false;
    }
    if (scene && scene->clip_count > 0u) {
        memcpy(slot->clips.mapped, scene->clips, clip_bytes);
    } else {
        wui_tk_clip_rect full = { 0.0f, 0.0f, 32768.0f, 32768.0f };
        memcpy(slot->clips.mapped, &full, sizeof(full));
    }

    /* Upload waveform draws SSBO. */
    uint32_t wf_count = (scene && scene->waveform_count > 0u) ? scene->waveform_count : 1u;
    size_t wf_bytes = (size_t)wf_count * sizeof(wui_tk_waveform_draw);
    if (!wui_tk_vk_buffer_ensure(ctx, &slot->waveform_draws, wf_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        return false;
    }
    if (scene && scene->waveform_count > 0u) {
        memcpy(slot->waveform_draws.mapped, scene->waveforms, wf_bytes);
    } else {
        memset(slot->waveform_draws.mapped, 0, sizeof(wui_tk_waveform_draw));
    }

    /* Upload waveform peaks SSBO (uint32-aligned count of uint16 samples). */
    size_t aligned_peaks = ctx->waveform_peak_count > 0u
        ? ((ctx->waveform_peak_count + 1u) & ~(size_t)1u)
        : 2u;
    size_t peak_bytes = aligned_peaks * sizeof(uint16_t);
    if (!wui_tk_vk_buffer_ensure(ctx, &slot->waveform_peaks, peak_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        return false;
    }
    if (ctx->waveform_peak_count > 0u && ctx->waveform_peaks) {
        size_t copy_bytes = ctx->waveform_peak_count * sizeof(uint16_t);
        memcpy(slot->waveform_peaks.mapped, ctx->waveform_peaks, copy_bytes);
        if (peak_bytes > copy_bytes) {
            memset((uint8_t *)slot->waveform_peaks.mapped + copy_bytes, 0, peak_bytes - copy_bytes);
        }
    } else {
        memset(slot->waveform_peaks.mapped, 0, peak_bytes);
    }

    /* Allocate and write descriptor set. */
    VkDescriptorSetAllocateInfo dsinfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = slot->desc_pool,
        .descriptorSetCount = 1u,
        .pSetLayouts = &ctx->desc_layout,
    };
    if (ctx->vk.AllocateDescriptorSets(ctx->device, &dsinfo, &slot->desc_set) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorBufferInfo buf_infos[5] = {
        { slot->instances.buffer, 0u, VK_WHOLE_SIZE },
        { slot->transforms.buffer, 0u, VK_WHOLE_SIZE },
        { slot->clips.buffer, 0u, VK_WHOLE_SIZE },
        { slot->waveform_draws.buffer, 0u, VK_WHOLE_SIZE },
        { slot->waveform_peaks.buffer, 0u, VK_WHOLE_SIZE },
    };
    VkDescriptorImageInfo glyph_info = {
        .sampler = ctx->linear_sampler,
        .imageView = ctx->glyph_atlas.view ? ctx->glyph_atlas.view : ctx->fallback_r8.view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkDescriptorImageInfo glyph_rgba_info = {
        .sampler = ctx->linear_sampler,
        .imageView = ctx->glyph_atlas_rgba.view
            ? ctx->glyph_atlas_rgba.view
            : ctx->fallback_rgba_zero.view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkDescriptorImageInfo tex_infos[WUI_TK_VK_TEXTURE_ARRAY_COUNT];
    for (uint32_t i = 0u; i < WUI_TK_VK_TEXTURE_ARRAY_COUNT; i++) {
        tex_infos[i] = (VkDescriptorImageInfo){
            .sampler = ctx->linear_sampler,
            .imageView = slot_views[i],
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
    }

    VkWriteDescriptorSet writes[8];
    memset(writes, 0, sizeof(writes));
    for (uint32_t b = 0u; b < 5u; b++) {
        writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[b].dstSet = slot->desc_set;
        writes[b].dstBinding = b;
        writes[b].descriptorCount = 1u;
        writes[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[b].pBufferInfo = &buf_infos[b];
    }
    writes[5].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[5].dstSet = slot->desc_set;
    writes[5].dstBinding = 5u;
    writes[5].descriptorCount = 1u;
    writes[5].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[5].pImageInfo = &glyph_info;

    writes[6].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[6].dstSet = slot->desc_set;
    writes[6].dstBinding = 6u;
    writes[6].descriptorCount = WUI_TK_VK_TEXTURE_ARRAY_COUNT;
    writes[6].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[6].pImageInfo = tex_infos;

    writes[7].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[7].dstSet = slot->desc_set;
    writes[7].dstBinding = 7u;
    writes[7].descriptorCount = 1u;
    writes[7].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[7].pImageInfo = &glyph_rgba_info;

    ctx->vk.UpdateDescriptorSets(ctx->device, 8u, writes, 0u, NULL);
    *out_instance_count = inst_count;
    return true;
}

static VkClearValue make_clear_value(wui_tk_color color, VkFormat format) {
    VkClearValue clear;
    memset(&clear, 0, sizeof(clear));
    float a = (float)color.a / 255.0f;
    if (wui_tk_vk_is_srgb_format(format)) {
        clear.color.float32[0] = wui_tk_srgb_u8_to_linear(color.r);
        clear.color.float32[1] = wui_tk_srgb_u8_to_linear(color.g);
        clear.color.float32[2] = wui_tk_srgb_u8_to_linear(color.b);
        clear.color.float32[3] = a;
    } else {
        clear.color.float32[0] = (float)color.r / 255.0f;
        clear.color.float32[1] = (float)color.g / 255.0f;
        clear.color.float32[2] = (float)color.b / 255.0f;
        clear.color.float32[3] = a;
    }
    return clear;
}

static void record_scene_pass(wui_tk_gpu_context *ctx, VkCommandBuffer cmd,
                              VkImageView target_view, VkFormat target_format,
                              uint32_t width, uint32_t height,
                              float dpr, wui_tk_color clear, uint32_t frame_time_ms,
                              VkDescriptorSet desc_set, uint32_t instance_count) {
    VkClearValue clear_val = make_clear_value(clear, target_format);
    VkRenderingAttachmentInfo color_att = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = target_view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = clear_val,
    };
    VkRenderingInfo rinfo = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = { { 0, 0 }, { width, height } },
        .layerCount = 1u,
        .colorAttachmentCount = 1u,
        .pColorAttachments = &color_att,
    };
    ctx->vk.CmdBeginRendering(cmd, &rinfo);

    if (instance_count > 0u) {
        VkPipeline pipe = wui_tk_vk_get_pipeline(ctx, target_format);
        if (pipe != VK_NULL_HANDLE) {
            float safe_dpr = dpr > 0.0f ? dpr : 1.0f;
            float logical_w = (float)width / safe_dpr;
            float logical_h = (float)height / safe_dpr;
            wui_tk_push_constants push = {
                .inv_viewport_width = logical_w > 0.0f ? (1.0f / logical_w) : 0.0f,
                .inv_viewport_height = logical_h > 0.0f ? (1.0f / logical_h) : 0.0f,
                .device_pixel_ratio = safe_dpr,
                .frame_time_ms = frame_time_ms,
            };
            VkViewport vp = {
                .x = 0.0f,
                .y = 0.0f,
                .width = (float)width,
                .height = (float)height,
                .minDepth = 0.0f,
                .maxDepth = 1.0f,
            };
            VkRect2D scissor = {
                .offset = { 0, 0 },
                .extent = { width, height },
            };
            ctx->vk.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            ctx->vk.CmdSetViewport(cmd, 0u, 1u, &vp);
            ctx->vk.CmdSetScissor(cmd, 0u, 1u, &scissor);
            ctx->vk.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                          ctx->pipeline_layout, 0u, 1u, &desc_set, 0u, NULL);
            ctx->vk.CmdPushConstants(cmd, ctx->pipeline_layout,
                                     VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                     0u, sizeof(push), &push);
            ctx->vk.CmdDraw(cmd, 4u, instance_count, 0u, 0u);
        }
    }

    ctx->vk.CmdEndRendering(cmd);
}

static bool ensure_offscreen_target(wui_tk_gpu_context *ctx, uint32_t width, uint32_t height) {
    size_t read_bytes = (size_t)width * (size_t)height * 4u;
    if (ctx->offscreen.image && ctx->offscreen.width == width && ctx->offscreen.height == height) {
        return wui_tk_vk_buffer_ensure(
            ctx, &ctx->offscreen.readback, read_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    }

    if (ctx->submitted_serial > 0u) {
        (void)wui_tk_gpu_wait_serial(ctx, ctx->submitted_serial, UINT64_MAX);
    }
    if (ctx->offscreen.view) {
        ctx->vk.DestroyImageView(ctx->device, ctx->offscreen.view, NULL);
        ctx->offscreen.view = VK_NULL_HANDLE;
    }
    if (ctx->offscreen.image) {
        ctx->vk.DestroyImage(ctx->device, ctx->offscreen.image, NULL);
        ctx->offscreen.image = VK_NULL_HANDLE;
    }
    if (ctx->offscreen.memory) {
        ctx->vk.FreeMemory(ctx->device, ctx->offscreen.memory, NULL);
        ctx->offscreen.memory = VK_NULL_HANDLE;
    }
    ctx->offscreen.width = 0u;
    ctx->offscreen.height = 0u;

    wui_tk_vk_image_slot tmp = {0};
    if (!wui_tk_vk_create_image_2d(
            ctx, width, height, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &tmp)) {
        return false;
    }
    ctx->offscreen.image = tmp.image;
    ctx->offscreen.memory = tmp.memory;
    ctx->offscreen.view = tmp.view;
    ctx->offscreen.width = width;
    ctx->offscreen.height = height;

    return wui_tk_vk_buffer_ensure(
        ctx, &ctx->offscreen.readback, read_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
}

wui_tk_status wui_tk_gpu_render_offscreen_at(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint32_t frame_time_ms, uint8_t *out_rgba8, size_t out_bytes) {
    if (!ctx || !scene || width == 0u || height == 0u || !out_rgba8) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (pixels > (uint64_t)(SIZE_MAX / 4u)) {
        return WUI_TK_ERR_OVERFLOW;
    }
    size_t required = (size_t)pixels * 4u;
    if (out_bytes < required) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!wui_tk_scene_is_valid(scene)) {
        return WUI_TK_ERR_VALIDATION;
    }

    uint64_t serial = ctx->next_serial++;
    wui_tk_vk_frame_slot *slot = &ctx->slots[serial % WUI_TK_VK_FRAME_SLOTS];
    if (slot->submitted_serial > 0u) {
        (void)wui_tk_gpu_wait_serial(ctx, slot->submitted_serial, UINT64_MAX);
    }
    for (uint32_t i = 0u; i < slot->staging_count; i++) {
        wui_tk_vk_buffer_destroy(ctx, &slot->staging_buffers[i]);
    }
    slot->staging_count = 0u;
    wui_tk_gpu_collect_retirements(ctx);

    if (!ensure_offscreen_target(ctx, width, height)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (ctx->vk.ResetCommandPool(ctx->device, slot->cmd_pool, 0u) != VK_SUCCESS ||
        ctx->vk.ResetDescriptorPool(ctx->device, slot->desc_pool, 0u) != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }

    VkCommandBuffer cmd = slot->cmd;
    VkCommandBufferBeginInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (ctx->vk.BeginCommandBuffer(cmd, &binfo) != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }

    if (!flush_pending_uploads(ctx, slot, cmd, serial)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t instance_count = 0u;
    VkSemaphoreSubmitInfo extra_waits[16];
    uint32_t extra_wait_count = 0u;
    if (!prepare_scene_buffers(ctx, slot, scene, frame_time_ms, &instance_count,
                               extra_waits, &extra_wait_count, 16u)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_vk_record_image_barrier(
        ctx, cmd, ctx->offscreen.image,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);

    record_scene_pass(ctx, cmd, ctx->offscreen.view, VK_FORMAT_R8G8B8A8_UNORM,
                      width, height, dpr, clear, frame_time_ms, slot->desc_set, instance_count);

    wui_tk_vk_record_image_barrier(
        ctx, cmd, ctx->offscreen.image,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

    VkBufferImageCopy copy_region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
        .imageExtent = { width, height, 1u },
    };
    ctx->vk.CmdCopyImageToBuffer(cmd, ctx->offscreen.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 ctx->offscreen.readback.buffer, 1u, &copy_region);

    if (ctx->vk.EndCommandBuffer(cmd) != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }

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
        .waitSemaphoreInfoCount = extra_wait_count,
        .pWaitSemaphoreInfos = extra_wait_count > 0u ? extra_waits : NULL,
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &cinfo,
        .signalSemaphoreInfoCount = 1u,
        .pSignalSemaphoreInfos = &sig,
    };
    if (ctx->vk.QueueSubmit2(ctx->graphics_queue, 1u, &sinfo, VK_NULL_HANDLE) != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;

    if (!wui_tk_gpu_wait_serial(ctx, serial, UINT64_MAX)) {
        return WUI_TK_ERR_IO;
    }
    wui_tk_gpu_collect_retirements(ctx);
    memcpy(out_rgba8, ctx->offscreen.readback.mapped, required);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_gpu_render_offscreen(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint8_t *out_rgba8, size_t out_bytes) {
    return wui_tk_gpu_render_offscreen_at(
        ctx, scene, width, height, dpr, clear, 0u, out_rgba8, out_bytes);
}

static bool vk_format_is_bgra(VkFormat fmt) {
    return fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB;
}

static wui_tk_status vk_target_render_internal(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms,
    uint8_t *out_rgba8, size_t out_bytes,
    uint32_t *out_width, uint32_t *out_height) {
    if (out_width) *out_width = 0u;
    if (out_height) *out_height = 0u;
    if (!target || !target->ctx || !scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!wui_tk_scene_is_valid(scene)) {
        return WUI_TK_ERR_VALIDATION;
    }
    wui_tk_gpu_context *ctx = target->ctx;
    if (!ctx->has_swapchain_ext || !ctx->vk.AcquireNextImageKHR || !ctx->vk.QueuePresentKHR) {
        return WUI_TK_ERR_UNSUPPORTED;
    }

    uint64_t serial = ctx->next_serial++;
    wui_tk_vk_frame_slot *slot = &ctx->slots[serial % WUI_TK_VK_FRAME_SLOTS];
    if (slot->submitted_serial > 0u) {
        (void)wui_tk_gpu_wait_serial(ctx, slot->submitted_serial, UINT64_MAX);
    }
    for (uint32_t i = 0u; i < slot->staging_count; i++) {
        wui_tk_vk_buffer_destroy(ctx, &slot->staging_buffers[i]);
    }
    slot->staging_count = 0u;
    wui_tk_gpu_collect_retirements(ctx);

    uint32_t req_w = target->req_width > 0u ? target->req_width : (uint32_t)scene->viewport.width;
    uint32_t req_h = target->req_height > 0u ? target->req_height : (uint32_t)scene->viewport.height;
    if (!wui_tk_vk_target_ensure_swapchain(target, req_w, req_h)) {
        return WUI_TK_ERR_IO;
    }

    size_t required_bytes = 0u;
    if (out_rgba8) {
        if (!target->capture_supported) {
            return WUI_TK_ERR_UNSUPPORTED;
        }
        required_bytes = (size_t)target->extent.width * (size_t)target->extent.height * 4u;
        if (out_bytes < required_bytes) {
            return WUI_TK_ERR_INVALID_ARG;
        }
        if (!wui_tk_vk_buffer_ensure(ctx, &target->capture_readback, required_bytes,
                                     VK_BUFFER_USAGE_TRANSFER_DST_BIT)) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }

    VkSemaphore acq_sem = target->acquire_sems[target->acquire_index];
    uint32_t image_index = 0u;
    VkResult acq_res = ctx->vk.AcquireNextImageKHR(
        ctx->device, target->swapchain, UINT64_MAX, acq_sem, VK_NULL_HANDLE, &image_index);
    if (acq_res == VK_ERROR_OUT_OF_DATE_KHR) {
        target->needs_rebuild = true;
        return out_rgba8 ? WUI_TK_ERR_IO : WUI_TK_OK;
    }
    if (acq_res == VK_SUBOPTIMAL_KHR) {
        target->needs_rebuild = true;
    } else if (acq_res != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }
    target->acquire_index = (target->acquire_index + 1u) % target->acquire_count;

    if (ctx->vk.ResetCommandPool(ctx->device, slot->cmd_pool, 0u) != VK_SUCCESS ||
        ctx->vk.ResetDescriptorPool(ctx->device, slot->desc_pool, 0u) != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }

    VkCommandBuffer cmd = slot->cmd;
    VkCommandBufferBeginInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (ctx->vk.BeginCommandBuffer(cmd, &binfo) != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }

    if (!flush_pending_uploads(ctx, slot, cmd, serial)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t instance_count = 0u;
    VkSemaphoreSubmitInfo waits[17];
    uint32_t extra_wait_count = 0u;
    waits[0] = (VkSemaphoreSubmitInfo){
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = acq_sem,
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };
    if (!prepare_scene_buffers(ctx, slot, scene, frame_time_ms, &instance_count,
                               waits + 1, &extra_wait_count, 16u)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_vk_record_image_barrier(
        ctx, cmd, target->images[image_index],
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);

    record_scene_pass(ctx, cmd, target->views[image_index], target->surface_format.format,
                      target->extent.width, target->extent.height,
                      dpr, clear, frame_time_ms, slot->desc_set, instance_count);

    if (out_rgba8) {
        wui_tk_vk_record_image_barrier(
            ctx, cmd, target->images[image_index],
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

        VkBufferImageCopy copy_region = {
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
            .imageExtent = { target->extent.width, target->extent.height, 1u },
        };
        ctx->vk.CmdCopyImageToBuffer(
            cmd, target->images[image_index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            target->capture_readback.buffer, 1u, &copy_region);

        wui_tk_vk_record_image_barrier(
            ctx, cmd, target->images[image_index],
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_2_NONE, 0);
    } else {
        wui_tk_vk_record_image_barrier(
            ctx, cmd, target->images[image_index],
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_NONE, 0);
    }

    if (ctx->vk.EndCommandBuffer(cmd) != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }

    VkSemaphore render_sem = target->render_complete[image_index];
    VkCommandBufferSubmitInfo cinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd,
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
        .waitSemaphoreInfoCount = 1u + extra_wait_count,
        .pWaitSemaphoreInfos = waits,
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &cinfo,
        .signalSemaphoreInfoCount = 2u,
        .pSignalSemaphoreInfos = sigs,
    };
    if (ctx->vk.QueueSubmit2(ctx->graphics_queue, 1u, &sinfo, VK_NULL_HANDLE) != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;

    if (out_rgba8) {
        if (!wui_tk_gpu_wait_serial(ctx, serial, UINT64_MAX)) {
            return WUI_TK_ERR_IO;
        }
        wui_tk_gpu_collect_retirements(ctx);
        const uint8_t *src = (const uint8_t *)target->capture_readback.mapped;
        if (vk_format_is_bgra(target->surface_format.format)) {
            size_t px_count = (size_t)target->extent.width * (size_t)target->extent.height;
            for (size_t p = 0u; p < px_count; p++) {
                out_rgba8[p * 4u + 0u] = src[p * 4u + 2u];
                out_rgba8[p * 4u + 1u] = src[p * 4u + 1u];
                out_rgba8[p * 4u + 2u] = src[p * 4u + 0u];
                out_rgba8[p * 4u + 3u] = src[p * 4u + 3u];
            }
        } else {
            memcpy(out_rgba8, src, required_bytes);
        }
        if (out_width) *out_width = target->extent.width;
        if (out_height) *out_height = target->extent.height;
    }

    VkPresentInfoKHR pinfo = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1u,
        .pWaitSemaphores = &render_sem,
        .swapchainCount = 1u,
        .pSwapchains = &target->swapchain,
        .pImageIndices = &image_index,
    };
    VkResult pres = ctx->vk.QueuePresentKHR(ctx->graphics_queue, &pinfo);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
        target->needs_rebuild = true;
    } else if (pres != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_gpu_target_present(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms) {
    return vk_target_render_internal(
        target, scene, dpr, clear, frame_time_ms, NULL, 0u, NULL, NULL);
}

wui_tk_status wui_tk_gpu_target_capture(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms,
    uint8_t *out_rgba8, size_t out_bytes,
    uint32_t *out_width, uint32_t *out_height) {
    if (!out_rgba8) {
        if (out_width) *out_width = 0u;
        if (out_height) *out_height = 0u;
        return WUI_TK_ERR_INVALID_ARG;
    }
    return vk_target_render_internal(
        target, scene, dpr, clear, frame_time_ms,
        out_rgba8, out_bytes, out_width, out_height);
}
