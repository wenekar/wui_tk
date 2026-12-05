/* Vulkan 1.3 frame recording, buffer uploads, offscreen readback, and target present. */

#include "render/gpu/vulkan/internal.h"
#include "render/internal/instance_image.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static size_t align_up_size(size_t value, size_t align) {
    if (align <= 1u) {
        return value;
    }
    size_t rem = value % align;
    return rem == 0u ? value : (value + (align - rem));
}

static size_t staging_align(const wui_tk_gpu_context *ctx) {
    size_t align = (size_t)ctx->copy_offset_align;
    return align < 16u ? 16u : align;
}

static VkDeviceSize bump_staging(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                 const void *data, size_t bytes) {
    size_t off = align_up_size(slot->staging_used, staging_align(ctx));
    memcpy((uint8_t *)slot->staging.mapped + off, data, bytes);
    slot->staging_used = off + bytes;
    return (VkDeviceSize)off;
}

static bool flush_atlas_slot(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                             VkCommandBuffer cmd, uint64_t serial,
                             wui_tk_vk_atlas_plane *plane) {
    if (plane->retire_pending) {
        if (plane->img.image) {
            if (!wui_tk_vk_retire_image_resources(
                    ctx, serial,
                    plane->img.image, plane->img.memory, plane->img.view, false)) {
                return false;
            }
            memset(&plane->img, 0, sizeof(plane->img));
        }
        plane->retire_pending = false;
    }
    if (!plane->dirty || !plane->pending_buf || plane->pending_bytes == 0u) {
        plane->dirty = false;
        return true;
    }

    VkFormat atlas_fmt = VK_FORMAT_R8_UNORM;
    if (plane->req_fmt == WUI_TK_GLYPH_ATLAS_RGBA8) {
        atlas_fmt = VK_FORMAT_R8G8B8A8_UNORM;
    } else if (plane->req_fmt == WUI_TK_GLYPH_ATLAS_BGRA8) {
        atlas_fmt = VK_FORMAT_B8G8R8A8_UNORM;
    }

    bool need_create = !plane->img.image ||
                       plane->img.width != plane->req_w ||
                       plane->img.height != plane->req_h ||
                       plane->img.format != atlas_fmt;
    if (need_create) {
        if (plane->img.image) {
            if (!wui_tk_vk_retire_image_resources(
                    ctx, serial,
                    plane->img.image, plane->img.memory, plane->img.view, false)) {
                return false;
            }
            memset(&plane->img, 0, sizeof(plane->img));
        }
        if (!wui_tk_vk_create_image_2d(
                ctx, plane->req_w, plane->req_h, atlas_fmt,
                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &plane->img)) {
            return false;
        }
        plane->created_recorded = true;
    }

    VkDeviceSize stage_off = bump_staging(ctx, slot, plane->pending_buf, plane->pending_bytes);

    if (need_create) {
        wui_tk_vk_record_image_barrier(
            ctx, cmd, plane->img.image,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
            plane->needs_clear ? VK_PIPELINE_STAGE_2_CLEAR_BIT : VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT);

        if (plane->needs_clear) {
            VkClearColorValue zero_clear = { .float32 = { 0.0f, 0.0f, 0.0f, 0.0f } };
            VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u };
            ctx->vk.CmdClearColorImage(
                cmd, plane->img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                &zero_clear, 1u, &range);
            wui_tk_vk_record_image_barrier(
                ctx, cmd, plane->img.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        }
    } else {
        /* In-place sub-rect upload waits for prior fragment reads before writing the updated region. */
        wui_tk_vk_record_image_barrier(
            ctx, cmd, plane->img.image,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }

    VkBufferImageCopy region = {
        .bufferOffset = stage_off,
        .bufferRowLength = 0u,
        .bufferImageHeight = 0u,
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
        .imageOffset = { plane->pending_rect.x, plane->pending_rect.y, 0 },
        .imageExtent = { (uint32_t)plane->pending_rect.width, (uint32_t)plane->pending_rect.height, 1u },
    };
    ctx->vk.CmdCopyBufferToImage(cmd, slot->staging.buffer, plane->img.image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);

    wui_tk_vk_record_image_barrier(
        ctx, cmd, plane->img.image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        (need_create && plane->needs_clear)
            ? (VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COPY_BIT)
            : VK_PIPELINE_STAGE_2_COPY_BIT,
        VK_ACCESS_2_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    plane->upload_recorded = true;
    return true;
}

static void commit_atlas_plane(wui_tk_vk_atlas_plane *plane) {
    if (!plane->upload_recorded) {
        return;
    }
    plane->img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (plane->pending_cap > 65536u) {
        free(plane->pending_buf);
        plane->pending_buf = NULL;
        plane->pending_cap = 0u;
    }
    plane->pending_bytes = 0u;
    plane->needs_clear = false;
    plane->pending_full = false;
    plane->dirty = false;
    plane->upload_recorded = false;
    plane->created_recorded = false;
}

/* The pending pixels stay staged, so the next frame records the same upload again. An image
 * created for the abandoned command buffer never received its upload, so it is retired and the
 * next frame creates it again instead of sampling undefined contents. */
static void abort_atlas_plane(wui_tk_gpu_context *ctx, uint64_t serial,
                              wui_tk_vk_atlas_plane *plane) {
    if (!plane->upload_recorded && !plane->created_recorded) {
        return;
    }
    if (plane->created_recorded && plane->img.image) {
        if (!wui_tk_vk_retire_image_resources(
                ctx, serial, plane->img.image, plane->img.memory, plane->img.view, false)) {
            /* No submitted work references an image created for an abandoned command buffer. */
            ctx->vk.DestroyImageView(ctx->device, plane->img.view, NULL);
            ctx->vk.DestroyImage(ctx->device, plane->img.image, NULL);
            ctx->vk.FreeMemory(ctx->device, plane->img.memory, NULL);
        }
        memset(&plane->img, 0, sizeof(plane->img));
    }
    plane->upload_recorded = false;
    plane->created_recorded = false;
}

/* Applies the upload state changes that flush_pending_uploads() recorded, once the command
 * buffer that carries them has been submitted. */
static void commit_pending_uploads(wui_tk_gpu_context *ctx) {
    commit_atlas_plane(&ctx->glyph_atlas);
    commit_atlas_plane(&ctx->glyph_atlas_rgba);
    for (uint32_t i = 1u; i < ctx->image_slots_cap; i++) {
        wui_tk_vk_image_slot *img = &ctx->image_slots[i];
        if (!img->upload_recorded) {
            continue;
        }
        img->upload_recorded = false;
        img->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (!img->external) {
            free(img->pending_pixels);
            img->pending_pixels = NULL;
            img->pending_bytes = 0u;
            img->needs_upload = false;
        }
    }
}

/* Leaves every upload that flush_pending_uploads() recorded pending for the next frame, because
 * the command buffer that carries them is never submitted. */
static void abort_pending_uploads(wui_tk_gpu_context *ctx, uint64_t serial) {
    abort_atlas_plane(ctx, serial, &ctx->glyph_atlas);
    abort_atlas_plane(ctx, serial, &ctx->glyph_atlas_rgba);
    for (uint32_t i = 1u; i < ctx->image_slots_cap; i++) {
        ctx->image_slots[i].upload_recorded = false;
    }
}

static bool flush_pending_uploads(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                  VkCommandBuffer cmd, uint64_t serial) {
    size_t align = staging_align(ctx);
    size_t total_staging = 0u;
    if (ctx->glyph_atlas.dirty && ctx->glyph_atlas.pending_buf && ctx->glyph_atlas.pending_bytes > 0u) {
        total_staging = align_up_size(total_staging, align);
        if (ctx->glyph_atlas.pending_bytes > SIZE_MAX - total_staging) {
            return false;
        }
        total_staging += ctx->glyph_atlas.pending_bytes;
    }
    if (ctx->glyph_atlas_rgba.dirty && ctx->glyph_atlas_rgba.pending_buf &&
        ctx->glyph_atlas_rgba.pending_bytes > 0u) {
        total_staging = align_up_size(total_staging, align);
        if (ctx->glyph_atlas_rgba.pending_bytes > SIZE_MAX - total_staging) {
            return false;
        }
        total_staging += ctx->glyph_atlas_rgba.pending_bytes;
    }
    for (uint32_t i = 1u; i < ctx->image_slots_cap; i++) {
        wui_tk_vk_image_slot *img = &ctx->image_slots[i];
        if (img->live && !img->external && img->needs_upload &&
            img->pending_pixels && img->pending_bytes > 0u) {
            total_staging = align_up_size(total_staging, align);
            if (img->pending_bytes > SIZE_MAX - total_staging) {
                return false;
            }
            total_staging += img->pending_bytes;
        }
    }

    if (total_staging > 0u) {
        if (!wui_tk_vk_buffer_ensure_staging(ctx, &slot->staging, total_staging)) {
            return false;
        }
    }
    slot->staging_used = 0u;

    if (!flush_atlas_slot(ctx, slot, cmd, serial, &ctx->glyph_atlas)) {
        return false;
    }
    if (!flush_atlas_slot(ctx, slot, cmd, serial, &ctx->glyph_atlas_rgba)) {
        return false;
    }

    for (uint32_t i = 1u; i < ctx->image_slots_cap; i++) {
        wui_tk_vk_image_slot *img = &ctx->image_slots[i];
        if (!img->live) {
            continue;
        }
        if (!img->external && img->needs_upload && img->pending_pixels && img->pending_bytes > 0u) {
            VkDeviceSize stage_off = bump_staging(ctx, slot, img->pending_pixels, img->pending_bytes);
            VkPipelineStageFlags2 src_stage =
                img->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                    ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
                    : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
            wui_tk_vk_record_image_barrier(
                ctx, cmd, img->image,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                src_stage, 0,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

            VkBufferImageCopy region = {
                .bufferOffset = stage_off,
                .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
                .imageExtent = { img->width, img->height, 1u },
            };
            ctx->vk.CmdCopyBufferToImage(cmd, slot->staging.buffer, img->image,
                                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);

            wui_tk_vk_record_image_barrier(
                ctx, cmd, img->image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            img->upload_recorded = true;
        } else if (img->external && img->image &&
                   img->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            wui_tk_vk_record_image_barrier(
                ctx, cmd, img->image,
                img->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            img->upload_recorded = true;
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

/* Populates frame slot instance, transform, and clip storage buffers and binds texture slots. */
static bool prepare_scene_buffers(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                  const wui_tk_scene *scene,
                                  uint32_t *out_instance_count,
                                  VkSemaphoreSubmitInfo *extra_waits, uint32_t *extra_wait_count,
                                  uint32_t max_extra_waits) {
    *out_instance_count = 0u;
    *extra_wait_count = 0u;

    uint32_t inst_count = scene ? scene->instance_count : 0u;
    uint32_t xform_count = (scene && scene->xform_count > 0u) ? scene->xform_count : 1u;

    size_t inst_bytes = (inst_count > 0u ? (size_t)inst_count : 1u) * sizeof(wui_tk_instance);
    if (!wui_tk_vk_buffer_ensure(ctx, &slot->instances, inst_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        return false;
    }

    wui_tk_xform identity_xf = wui_tk_xform_identity();
    const wui_tk_xform *src_xforms = (scene && scene->xform_count > 0u) ? scene->xforms : &identity_xf;
    const wui_tk_instance *src_insts = NULL;
    wui_tk_instance *patch_insts = NULL;
    bool may_have_textured = false;

    if (inst_count > 0u) {
        memcpy(slot->instances.mapped, scene->instances, inst_bytes);
        src_insts = scene->instances;
        patch_insts = (wui_tk_instance *)slot->instances.mapped;
        may_have_textured =
            (scene->scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) == 0u ||
            scene->textured_instance_count > 0u;
    } else {
        memset(slot->instances.mapped, 0, sizeof(wui_tk_instance));
    }

    /* Populate texture descriptor array, defaulting every slot to 1x1 white fallback. */
    VkImageView slot_views[WUI_TK_VK_TEXTURE_ARRAY_COUNT];
    uint64_t slot_gens[WUI_TK_VK_TEXTURE_ARRAY_COUNT];
    bool slot_locked[WUI_TK_VK_TEXTURE_ARRAY_COUNT];
    for (uint32_t i = 0u; i < WUI_TK_VK_TEXTURE_ARRAY_COUNT; i++) {
        slot_views[i] = ctx->fallback_white.view;
        slot_gens[i] = ctx->fallback_white.handle_gen;
        slot_locked[i] = false;
    }
    slot_locked[0] = true;

    if (may_have_textured) {
        /* One frame binds at most 31 textures: an image that finds every slot taken falls back to
         * the white texture in slot 0. */
        for (uint32_t i = 0u; i < inst_count; i++) {
            const wui_tk_instance *inst = &src_insts[i];
            if (!wui_tk_instance_is_textured(inst) ||
                inst->anim_duration_ms != 0u || inst->anim_start_ms == 0u) {
                continue;
            }
            wui_tk_image_handle image = wui_tk_instance_image(inst);
            if (ctx->image_resolve_fn) {
                image = ctx->image_resolve_fn(ctx->image_resolve_user, image);
            }
            uint32_t idx = wui_tk_slot_pool_lookup(
                &ctx->image_pool, wui_tk_slot_handle_from_image(image));
            uint8_t resolved_slot = 0u;
            /* The generation check keeps a retired handle from sampling a newer image that
             * reuses its index; such a handle samples the white fallback in slot 0. */
            if (idx != 0u && idx < ctx->image_slots_cap && ctx->image_slots[idx].live &&
                ctx->image_slots[idx].view != VK_NULL_HANDLE) {
                VkImageView view = ctx->image_slots[idx].view;
                uint8_t pref = (uint8_t)(WUI_TK_TEX_SLOT_FIRST_DYNAMIC +
                                         ((idx - 1u) % (WUI_TK_TEX_SLOT_COUNT - WUI_TK_TEX_SLOT_FIRST_DYNAMIC)));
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
                    slot_gens[resolved_slot] = ctx->image_slots[idx].handle_gen;
                    queue_image_wait(ctx, idx, extra_waits, extra_wait_count, max_extra_waits);
                }
            }
            patch_insts[i].easing_and_texture = wui_tk_pack_easing_and_texture(
                wui_tk_unpack_easing(inst->easing_and_texture), resolved_slot);
        }
    }

    /* Write transform SSBO directly into mapped GPU memory without a host scratch array. */
    size_t tf_bytes = (size_t)xform_count * sizeof(wui_tk_vk_transform_gpu);
    if (!wui_tk_vk_buffer_ensure(ctx, &slot->transforms, tf_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        return false;
    }
    wui_tk_vk_transform_gpu *dst_tf = (wui_tk_vk_transform_gpu *)slot->transforms.mapped;
    for (uint32_t i = 0u; i < xform_count; i++) {
        wui_tk_xform xf = src_xforms[i];
        float min_scale = 1.0f;
        if (xf.xx != 0.0f || xf.xy != 0.0f || xf.yx != 0.0f || xf.yy != 0.0f) {
            float a = 1.0f + xf.xx;
            float b = xf.xy;
            float c = xf.yx;
            float d = 1.0f + xf.yy;
            float sx = sqrtf(a * a + c * c);
            float sy = sqrtf(b * b + d * d);
            min_scale = sx < sy ? sx : sy;
            if (min_scale < 0.001f) {
                min_scale = 0.001f;
            }
        }
        dst_tf[i] = (wui_tk_vk_transform_gpu){
            .mat = { xf.xx, xf.xy, xf.yx, xf.yy },
            .extra = { xf.dx, xf.dy, wui_tk_xform_opacity(xf), min_scale },
        };
    }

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

    /* Update only bindings whose handle or generation changed since this slot's last frame. */
    const wui_tk_vk_buffer *want_bufs[3] = {
        &slot->instances,
        &slot->transforms,
        &slot->clips,
    };
    VkDescriptorBufferInfo buf_infos[3];
    VkDescriptorImageInfo glyph_info;
    VkDescriptorImageInfo glyph_rgba_info;
    VkDescriptorImageInfo tex_infos[WUI_TK_VK_TEXTURE_ARRAY_COUNT];
    VkWriteDescriptorSet writes[8];
    uint32_t write_count = 0u;

    for (uint32_t b = 0u; b < 3u; b++) {
        VkBuffer buf = want_bufs[b]->buffer;
        VkDeviceSize range = VK_WHOLE_SIZE;
        uint64_t gen = want_bufs[b]->handle_gen;
        if (slot->cached_bufs[b].buffer != buf ||
            slot->cached_bufs[b].range != range ||
            slot->cached_bufs[b].gen != gen) {
            buf_infos[b] = (VkDescriptorBufferInfo){ buf, 0u, range };
            writes[write_count++] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = slot->desc_set,
                .dstBinding = b,
                .descriptorCount = 1u,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = &buf_infos[b],
            };
            slot->cached_bufs[b] = (wui_tk_vk_buf_binding_cache){ buf, range, gen };
        }
    }

    VkImageView glyph_r8_view = ctx->glyph_atlas.img.view
        ? ctx->glyph_atlas.img.view
        : ctx->fallback_r8.view;
    uint64_t glyph_r8_gen = ctx->glyph_atlas.img.view
        ? ctx->glyph_atlas.img.handle_gen
        : ctx->fallback_r8.handle_gen;
    if (slot->cached_glyph_r8.view != glyph_r8_view ||
        slot->cached_glyph_r8.gen != glyph_r8_gen) {
        glyph_info = (VkDescriptorImageInfo){
            .sampler = ctx->linear_sampler,
            .imageView = glyph_r8_view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = slot->desc_set,
            .dstBinding = 5u,
            .descriptorCount = 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &glyph_info,
        };
        slot->cached_glyph_r8 = (wui_tk_vk_img_binding_cache){ glyph_r8_view, glyph_r8_gen };
    }

    uint32_t first_tex = WUI_TK_VK_TEXTURE_ARRAY_COUNT;
    uint32_t last_tex = 0u;
    for (uint32_t i = 0u; i < WUI_TK_VK_TEXTURE_ARRAY_COUNT; i++) {
        if (slot->cached_textures[i].view != slot_views[i] ||
            slot->cached_textures[i].gen != slot_gens[i]) {
            if (first_tex == WUI_TK_VK_TEXTURE_ARRAY_COUNT) {
                first_tex = i;
            }
            last_tex = i;
        }
    }
    if (first_tex < WUI_TK_VK_TEXTURE_ARRAY_COUNT) {
        for (uint32_t i = first_tex; i <= last_tex; i++) {
            tex_infos[i] = (VkDescriptorImageInfo){
                .sampler = ctx->linear_sampler,
                .imageView = slot_views[i],
                .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            };
            slot->cached_textures[i] = (wui_tk_vk_img_binding_cache){ slot_views[i], slot_gens[i] };
        }
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = slot->desc_set,
            .dstBinding = 6u,
            .dstArrayElement = first_tex,
            .descriptorCount = last_tex - first_tex + 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &tex_infos[first_tex],
        };
    }

    VkImageView glyph_rgba_view = ctx->glyph_atlas_rgba.img.view
        ? ctx->glyph_atlas_rgba.img.view
        : ctx->fallback_rgba_zero.view;
    uint64_t glyph_rgba_gen = ctx->glyph_atlas_rgba.img.view
        ? ctx->glyph_atlas_rgba.img.handle_gen
        : ctx->fallback_rgba_zero.handle_gen;
    if (slot->cached_glyph_rgba.view != glyph_rgba_view ||
        slot->cached_glyph_rgba.gen != glyph_rgba_gen) {
        glyph_rgba_info = (VkDescriptorImageInfo){
            .sampler = ctx->linear_sampler,
            .imageView = glyph_rgba_view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = slot->desc_set,
            .dstBinding = 7u,
            .descriptorCount = 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &glyph_rgba_info,
        };
        slot->cached_glyph_rgba = (wui_tk_vk_img_binding_cache){ glyph_rgba_view, glyph_rgba_gen };
    }

    if (write_count > 0u) {
        ctx->vk.UpdateDescriptorSets(ctx->device, write_count, writes, 0u, NULL);
    }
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
                              VkPipeline pipe, uint32_t width, uint32_t height,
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

    if (instance_count > 0u && pipe != VK_NULL_HANDLE) {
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

    ctx->vk.CmdEndRendering(cmd);
}

static void record_readback_host_barrier(wui_tk_gpu_context *ctx, VkCommandBuffer cmd) {
    VkMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
        .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
    };
    VkDependencyInfo dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1u,
        .pMemoryBarriers = &barrier,
    };
    ctx->vk.CmdPipelineBarrier2(cmd, &dep);
}

static bool ensure_offscreen_target(wui_tk_gpu_context *ctx, uint32_t width, uint32_t height) {
    size_t read_bytes = (size_t)width * (size_t)height * 4u;
    if (ctx->offscreen.image && ctx->offscreen.width == width && ctx->offscreen.height == height) {
        return wui_tk_vk_buffer_ensure_readback(ctx, &ctx->offscreen.readback, read_bytes);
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

    return wui_tk_vk_buffer_ensure_readback(ctx, &ctx->offscreen.readback, read_bytes);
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
    slot->staging_used = 0u;
    if (slot->staging.capacity > 65536u) {
        wui_tk_vk_buffer_destroy(ctx, &slot->staging);
    }
    wui_tk_gpu_collect_retirements(ctx);

    if (!ensure_offscreen_target(ctx, width, height)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    VkPipeline pipe = scene->instance_count > 0u
        ? wui_tk_vk_get_pipeline(ctx, VK_FORMAT_R8G8B8A8_UNORM)
        : VK_NULL_HANDLE;
    if (scene->instance_count > 0u && pipe == VK_NULL_HANDLE) {
        return WUI_TK_ERR_IO;
    }

    if (ctx->vk.ResetCommandPool(ctx->device, slot->cmd_pool, 0u) != VK_SUCCESS) {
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
        abort_pending_uploads(ctx, serial);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t instance_count = 0u;
    VkSemaphoreSubmitInfo extra_waits[16];
    uint32_t extra_wait_count = 0u;
    if (!prepare_scene_buffers(ctx, slot, scene, &instance_count,
                               extra_waits, &extra_wait_count, 16u)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        abort_pending_uploads(ctx, serial);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_vk_record_image_barrier(
        ctx, cmd, ctx->offscreen.image,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);

    record_scene_pass(ctx, cmd, ctx->offscreen.view, VK_FORMAT_R8G8B8A8_UNORM,
                      pipe, width, height, dpr, clear, frame_time_ms, slot->desc_set, instance_count);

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
    record_readback_host_barrier(ctx, cmd);

    if (ctx->vk.EndCommandBuffer(cmd) != VK_SUCCESS) {
        abort_pending_uploads(ctx, serial);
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
        abort_pending_uploads(ctx, serial);
        return WUI_TK_ERR_IO;
    }
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    commit_pending_uploads(ctx);

    if (!wui_tk_gpu_wait_serial(ctx, serial, UINT64_MAX)) {
        return WUI_TK_ERR_IO;
    }
    wui_tk_gpu_collect_retirements(ctx);
    wui_tk_vk_buffer_invalidate(ctx, &ctx->offscreen.readback);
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

/* A failure between a successful vkAcquireNextImageKHR() and the frame submission leaves acq_sem
 * with a pending signal and the image acquired. An empty batch waits on the semaphore so the
 * acquire ring can reuse it, and the swapchain rebuild that needs_rebuild requests returns the
 * unpresented image. The batch also signals serial, so waits on it do not depend on a later
 * frame. */
static void abandon_acquired_frame(wui_tk_gpu_context *ctx, wui_tk_gpu_target *target,
                                   wui_tk_vk_frame_slot *slot, VkSemaphore acq_sem,
                                   uint64_t serial) {
    VkSemaphoreSubmitInfo wait = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = acq_sem,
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
    if (ctx->vk.QueueSubmit2(ctx->graphics_queue, 1u, &sinfo, VK_NULL_HANDLE) == VK_SUCCESS) {
        slot->submitted_serial = serial;
        ctx->submitted_serial = serial;
    }
    target->needs_rebuild = true;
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
    slot->staging_used = 0u;
    if (slot->staging.capacity > 65536u) {
        wui_tk_vk_buffer_destroy(ctx, &slot->staging);
    }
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
        if (!wui_tk_vk_buffer_ensure_readback(ctx, &target->capture_readback, required_bytes)) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }

    VkPipeline pipe = scene->instance_count > 0u
        ? wui_tk_vk_get_pipeline(ctx, target->surface_format.format)
        : VK_NULL_HANDLE;
    if (scene->instance_count > 0u && pipe == VK_NULL_HANDLE) {
        return WUI_TK_ERR_IO;
    }

    VkSemaphore acq_sem = target->acquire_sems[target->acquire_index];
    uint32_t image_index = 0u;
    VkResult acq_res = ctx->vk.AcquireNextImageKHR(
        ctx->device, target->swapchain, UINT64_MAX, acq_sem, VK_NULL_HANDLE, &image_index);
    if (acq_res == VK_ERROR_OUT_OF_DATE_KHR) {
        target->needs_rebuild = true;
        return WUI_TK_ERR_IO;
    }
    if (acq_res == VK_SUBOPTIMAL_KHR) {
        target->needs_rebuild = true;
    } else if (acq_res != VK_SUCCESS) {
        return WUI_TK_ERR_IO;
    }
    target->acquire_index = (target->acquire_index + 1u) % target->acquire_count;

    if (ctx->vk.ResetCommandPool(ctx->device, slot->cmd_pool, 0u) != VK_SUCCESS) {
        abandon_acquired_frame(ctx, target, slot, acq_sem, serial);
        return WUI_TK_ERR_IO;
    }

    VkCommandBuffer cmd = slot->cmd;
    VkCommandBufferBeginInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (ctx->vk.BeginCommandBuffer(cmd, &binfo) != VK_SUCCESS) {
        abandon_acquired_frame(ctx, target, slot, acq_sem, serial);
        return WUI_TK_ERR_IO;
    }

    if (!flush_pending_uploads(ctx, slot, cmd, serial)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        abort_pending_uploads(ctx, serial);
        abandon_acquired_frame(ctx, target, slot, acq_sem, serial);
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
    if (!prepare_scene_buffers(ctx, slot, scene, &instance_count,
                               waits + 1, &extra_wait_count, 16u)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        abort_pending_uploads(ctx, serial);
        abandon_acquired_frame(ctx, target, slot, acq_sem, serial);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_vk_record_image_barrier(
        ctx, cmd, target->images[image_index],
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);

    record_scene_pass(ctx, cmd, target->views[image_index], target->surface_format.format,
                      pipe, target->extent.width, target->extent.height,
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
        record_readback_host_barrier(ctx, cmd);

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
        abort_pending_uploads(ctx, serial);
        abandon_acquired_frame(ctx, target, slot, acq_sem, serial);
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
        abort_pending_uploads(ctx, serial);
        abandon_acquired_frame(ctx, target, slot, acq_sem, serial);
        return WUI_TK_ERR_IO;
    }
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    commit_pending_uploads(ctx);

    if (out_rgba8) {
        if (!wui_tk_gpu_wait_serial(ctx, serial, UINT64_MAX)) {
            /* The frame is dropped with its image acquired and render_sem signaled, and the
             * swapchain rebuild releases both. */
            target->needs_rebuild = true;
            return WUI_TK_ERR_IO;
        }
        wui_tk_gpu_collect_retirements(ctx);
        wui_tk_vk_buffer_invalidate(ctx, &target->capture_readback);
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
    if (pres != VK_SUCCESS) {
        /* Every result other than SUCCESS rebuilds the swapchain. SUBOPTIMAL presents the
         * image. OUT_OF_DATE and SURFACE_LOST consume render_sem without showing the image. An
         * enqueue failure (OUT_OF_HOST_MEMORY, OUT_OF_DEVICE_MEMORY) leaves the image acquired
         * and render_sem signaled, and the rebuild releases both. */
        target->needs_rebuild = true;
        if (pres != VK_SUBOPTIMAL_KHR) {
            return WUI_TK_ERR_IO;
        }
    }
    if (out_rgba8) {
        if (out_width) *out_width = target->extent.width;
        if (out_height) *out_height = target->extent.height;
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
