/* Vulkan 1.3 frame recording, buffer uploads, offscreen readback, and target present. */

#include "render/gpu/vulkan/internal.h"
#include "render/gpu/grid_build.h"
#include "render/internal/instance_image.h"

#include <math.h>
#include <stdio.h>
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
                             VkCommandBuffer cmd,
                             wui_tk_vk_atlas_plane *plane) {
    if (plane->retire_pending) {
        if (plane->img.image) {
            if (!wui_tk_vk_retire_image_resources(
                    ctx, ctx->submitted_serial,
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
                    ctx, ctx->submitted_serial,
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
 * created for the abandoned command buffer was never submitted to any queue, so destroy it
 * directly instead of pinning a retirement entry on an unsubmitted serial. */
static void abort_atlas_plane(wui_tk_gpu_context *ctx, wui_tk_vk_atlas_plane *plane) {
    if (!plane->upload_recorded && !plane->created_recorded) {
        return;
    }
    if (plane->created_recorded && plane->img.image) {
        if (plane->img.view) {
            ctx->vk.DestroyImageView(ctx->device, plane->img.view, NULL);
        }
        ctx->vk.DestroyImage(ctx->device, plane->img.image, NULL);
        if (plane->img.memory) {
            ctx->vk.FreeMemory(ctx->device, plane->img.memory, NULL);
        }
        memset(&plane->img, 0, sizeof(plane->img));
    }
    plane->upload_recorded = false;
    plane->created_recorded = false;
}

/* Applies the image upload and wait state changes once the command buffer is submitted. */
void wui_tk_vk_commit_image_uploads(wui_tk_gpu_context *ctx) {
    for (uint32_t i = 1u; i < ctx->image_slots_cap; i++) {
        wui_tk_vk_image_slot *img = &ctx->image_slots[i];
        if (img->wait_recorded) {
            img->wait_recorded = false;
            img->wait_pending = false;
        }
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

void wui_tk_vk_abort_image_uploads(wui_tk_gpu_context *ctx) {
    for (uint32_t i = 1u; i < ctx->image_slots_cap; i++) {
        ctx->image_slots[i].upload_recorded = false;
        ctx->image_slots[i].wait_recorded = false;
    }
}

static void commit_pending_uploads(wui_tk_gpu_context *ctx) {
    commit_atlas_plane(&ctx->glyph_atlas);
    commit_atlas_plane(&ctx->glyph_atlas_rgba);
    wui_tk_vk_commit_image_uploads(ctx);
}

static void abort_pending_uploads(wui_tk_gpu_context *ctx) {
    abort_atlas_plane(ctx, &ctx->glyph_atlas);
    abort_atlas_plane(ctx, &ctx->glyph_atlas_rgba);
    wui_tk_vk_abort_image_uploads(ctx);
}

static bool record_image_slot_uploads(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                      VkCommandBuffer cmd) {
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
                   img->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
                   (!img->wait_pending || img->wait_recorded)) {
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

bool wui_tk_vk_flush_image_uploads(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                   VkCommandBuffer cmd) {
    size_t align = staging_align(ctx);
    size_t total_staging = 0u;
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
    return record_image_slot_uploads(ctx, slot, cmd);
}

static bool prepare_pending_staging(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot) {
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
    return true;
}

static bool record_pending_atlas_uploads(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                         VkCommandBuffer cmd) {
    if (!flush_atlas_slot(ctx, slot, cmd, &ctx->glyph_atlas)) {
        return false;
    }
    return flush_atlas_slot(ctx, slot, cmd, &ctx->glyph_atlas_rgba);
}

void wui_tk_vk_wait_list_init(wui_tk_vk_wait_list *list) {
    list->items = list->inline_items;
    list->count = 0u;
    list->cap = (uint32_t)(sizeof(list->inline_items) / sizeof(list->inline_items[0]));
}

void wui_tk_vk_wait_list_release(wui_tk_vk_wait_list *list) {
    if (list->items && list->items != list->inline_items) {
        free(list->items);
    }
    list->items = list->inline_items;
    list->count = 0u;
    list->cap = (uint32_t)(sizeof(list->inline_items) / sizeof(list->inline_items[0]));
}

bool wui_tk_vk_wait_list_push(wui_tk_vk_wait_list *list, const VkSemaphoreSubmitInfo *info) {
    if (list->count == list->cap) {
        if (list->cap > UINT32_MAX / 2u) {
            return false;
        }
        uint32_t next_cap = list->cap * 2u;
        size_t next_cap_sz = next_cap;
        if (next_cap_sz > SIZE_MAX / sizeof(*list->items)) {
            return false;
        }
        VkSemaphoreSubmitInfo *next = (list->items == list->inline_items)
            ? (VkSemaphoreSubmitInfo *)malloc(next_cap_sz * sizeof(*next))
            : (VkSemaphoreSubmitInfo *)realloc(list->items, next_cap_sz * sizeof(*next));
        if (!next) {
            return false;
        }
        if (list->items == list->inline_items) {
            memcpy(next, list->inline_items, (size_t)list->count * sizeof(*next));
        }
        list->items = next;
        list->cap = next_cap;
    }
    list->items[list->count++] = *info;
    return true;
}

/* Adds image idx's one-shot timeline wait to this submit when one is pending. */
bool wui_tk_vk_queue_image_wait(wui_tk_gpu_context *ctx, uint32_t idx,
                                wui_tk_vk_wait_list *waits) {
    wui_tk_vk_image_slot *img = &ctx->image_slots[idx];
    if (!img->wait_pending || img->wait_recorded || img->wait_semaphore == VK_NULL_HANDLE) {
        return true;
    }
    VkSemaphoreSubmitInfo wait_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = img->wait_semaphore,
        .value = img->wait_semaphore_value,
        .stageMask = (img->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
            : VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
    };
    if (!wui_tk_vk_wait_list_push(waits, &wait_info)) {
        return false;
    }
    img->wait_recorded = true;
    return true;
}

/* Populates frame slot instance, transform, and clip storage buffers and binds texture slots. */
static bool prepare_scene_buffers(wui_tk_gpu_context *ctx, wui_tk_vk_frame_slot *slot,
                                  const wui_tk_scene *scene,
                                  uint32_t *out_instance_count,
                                  wui_tk_vk_wait_list *extra_waits) {
    *out_instance_count = 0u;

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
                &ctx->image_pool, image);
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
                    if (!wui_tk_vk_queue_image_wait(ctx, idx, extra_waits)) {
                        return false;
                    }
                }
            }
            patch_insts[i].easing_and_texture = wui_tk_pack_easing_and_texture(
                wui_tk_unpack_easing(inst->easing_and_texture), resolved_slot);
        }
    }

    /* Populate at least all 256 possible 8-bit transform/clip indices so out-of-range
     * instance slots match CPU identity/full-clip defaults without OOB SSBO reads. */
    uint32_t tf_slots = xform_count > 256u ? xform_count : 256u;
    size_t tf_bytes = (size_t)tf_slots * sizeof(wui_tk_vk_transform_gpu);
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
    const wui_tk_vk_transform_gpu id_gpu = {
        .mat = { 0.0f, 0.0f, 0.0f, 0.0f },
        .extra = { 0.0f, 0.0f, 1.0f, 1.0f },
    };
    for (uint32_t i = xform_count; i < tf_slots; i++) {
        dst_tf[i] = id_gpu;
    }

    /* Upload clip rects SSBO. */
    uint32_t clip_count = (scene && scene->clip_count > 0u) ? scene->clip_count : 1u;
    uint32_t clip_slots = clip_count > 256u ? clip_count : 256u;
    size_t clip_bytes = (size_t)clip_slots * sizeof(wui_tk_clip_rect);
    if (!wui_tk_vk_buffer_ensure(ctx, &slot->clips, clip_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
        return false;
    }
    wui_tk_clip_rect *dst_clips = (wui_tk_clip_rect *)slot->clips.mapped;
    const wui_tk_clip_rect full = { 0.0f, 0.0f, 32768.0f, 32768.0f };
    if (scene && scene->clip_count > 0u) {
        memcpy(dst_clips, scene->clips, (size_t)clip_count * sizeof(wui_tk_clip_rect));
    } else {
        dst_clips[0] = full;
    }
    for (uint32_t i = clip_count; i < clip_slots; i++) {
        dst_clips[i] = full;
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
                              VkDescriptorSet desc_set, uint32_t instance_count,
                              bool has_px, uint32_t slot_idx, uint32_t px_insts) {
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

    if (has_px && px_insts > 0u) {
        wui_tk_vk_grid_record_draws(ctx, cmd, target_format, width, height, slot_idx, px_insts);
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
    uint32_t slot_idx = (uint32_t)(serial % WUI_TK_VK_FRAME_SLOTS);
    wui_tk_vk_frame_slot *slot = &ctx->slots[slot_idx];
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

    bool has_insts = scene->instance_count > 0u;
    bool has_px = wui_tk_scene_has_pixel_ops(scene);
    VkPipeline pipe = has_insts
        ? wui_tk_vk_get_pipeline(ctx, VK_FORMAT_R8G8B8A8_UNORM)
        : VK_NULL_HANDLE;
    if (has_insts && pipe == VK_NULL_HANDLE) {
        return WUI_TK_ERR_IO;
    }

    wui_tk_vk_wait_list extra_waits;
    wui_tk_vk_wait_list_init(&extra_waits);
    uint32_t px_insts = 0u;
    bool px_uploads_recorded = false;
    if (has_px) {
        wui_tk_status px_st = wui_tk_vk_grid_begin_scene(
            ctx, scene, width, height, dpr, VK_FORMAT_R8G8B8A8_UNORM, slot_idx,
            &px_insts, &extra_waits);
        if (px_st != WUI_TK_OK) {
            wui_tk_vk_wait_list_release(&extra_waits);
            abort_pending_uploads(ctx);
            return px_st;
        }
    }

    if (ctx->vk.ResetCommandPool(ctx->device, slot->cmd_pool, 0u) != VK_SUCCESS) {
        wui_tk_vk_wait_list_release(&extra_waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        return WUI_TK_ERR_IO;
    }

    VkCommandBuffer cmd = slot->cmd;
    VkCommandBufferBeginInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (ctx->vk.BeginCommandBuffer(cmd, &binfo) != VK_SUCCESS) {
        wui_tk_vk_wait_list_release(&extra_waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        return WUI_TK_ERR_IO;
    }

    if (!prepare_pending_staging(ctx, slot) ||
        !record_pending_atlas_uploads(ctx, slot, cmd)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        wui_tk_vk_wait_list_release(&extra_waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t instance_count = 0u;
    if (has_insts && !prepare_scene_buffers(ctx, slot, scene, &instance_count, &extra_waits)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        wui_tk_vk_wait_list_release(&extra_waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    if (!record_image_slot_uploads(ctx, slot, cmd)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        wui_tk_vk_wait_list_release(&extra_waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    if (has_px) {
        if (!wui_tk_vk_grid_record_uploads(ctx, cmd, slot_idx)) {
            (void)ctx->vk.EndCommandBuffer(cmd);
            wui_tk_vk_wait_list_release(&extra_waits);
            abort_pending_uploads(ctx);
            wui_tk_vk_grid_abort_scene(ctx, true);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        px_uploads_recorded = true;
    }

    wui_tk_vk_record_image_barrier(
        ctx, cmd, ctx->offscreen.image,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);

    record_scene_pass(ctx, cmd, ctx->offscreen.view, VK_FORMAT_R8G8B8A8_UNORM,
                      pipe, width, height, dpr, clear, frame_time_ms, slot->desc_set,
                      instance_count, has_px, slot_idx, px_insts);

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
        wui_tk_vk_wait_list_release(&extra_waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, px_uploads_recorded);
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
        .waitSemaphoreInfoCount = extra_waits.count,
        .pWaitSemaphoreInfos = extra_waits.count > 0u ? extra_waits.items : NULL,
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &cinfo,
        .signalSemaphoreInfoCount = 1u,
        .pSignalSemaphoreInfos = &sig,
    };
    VkResult submit_res = ctx->vk.QueueSubmit2(ctx->graphics_queue, 1u, &sinfo, VK_NULL_HANDLE);
    wui_tk_vk_wait_list_release(&extra_waits);
    if (submit_res != VK_SUCCESS) {
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, px_uploads_recorded);
        return WUI_TK_ERR_IO;
    }
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    commit_pending_uploads(ctx);
    if (has_px) {
        wui_tk_vk_grid_commit_scene(ctx);
    }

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

static uint32_t vk_viewport_dim_u32(float v) {
    if (!isfinite(v) || v <= 0.0f) {
        return 0u;
    }
    double d = (double)v;
    if (d >= (double)UINT32_MAX) {
        return UINT32_MAX;
    }
    return (uint32_t)d;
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
    uint32_t slot_idx = (uint32_t)(serial % WUI_TK_VK_FRAME_SLOTS);
    wui_tk_vk_frame_slot *slot = &ctx->slots[slot_idx];
    uint64_t completed = 0u;
    if (slot->submitted_serial > 0u) {
        completed = wui_tk_gpu_completed_serial(ctx);
        if (completed < slot->submitted_serial) {
            if (wui_tk_gpu_wait_serial(ctx, slot->submitted_serial, UINT64_MAX)) {
                completed = slot->submitted_serial;
            }
        }
    }
    slot->staging_used = 0u;
    if (slot->staging.capacity > 65536u) {
        wui_tk_vk_buffer_destroy(ctx, &slot->staging);
    }
    wui_tk_gpu_collect_retirements(ctx);
    wui_tk_vk_timing_frame_start(target);
    wui_tk_vk_target_retire_pass(target);

    uint32_t req_w = target->req_width > 0u ? target->req_width : vk_viewport_dim_u32(scene->viewport.width);
    uint32_t req_h = target->req_height > 0u ? target->req_height : vk_viewport_dim_u32(scene->viewport.height);
    if (!wui_tk_vk_target_ensure_swapchain(target, req_w, req_h, target->allow_tearing, false)) {
        return WUI_TK_ERR_IO;
    }

    size_t required_bytes = 0u;
    if (out_rgba8) {
        if (!target->sc.capture_supported) {
            return WUI_TK_ERR_UNSUPPORTED;
        }
        required_bytes = (size_t)target->sc.extent.width * (size_t)target->sc.extent.height * 4u;
        if (out_bytes < required_bytes) {
            return WUI_TK_ERR_INVALID_ARG;
        }
        if (target->capture_last_serial > 0u) {
            if (!wui_tk_gpu_wait_serial(ctx, target->capture_last_serial,
                                        WUI_TK_VK_FENCE_TIMEOUT_NS)) {
                fprintf(stderr,
                        "wui_tk vulkan: capture readback wait timed out; "
                        "falling back to device idle\n");
                if (ctx->vk.DeviceWaitIdle) {
                    VkResult dvr = ctx->vk.DeviceWaitIdle(ctx->device);
                    if (dvr == VK_ERROR_DEVICE_LOST) {
                        ctx->device_lost = true;
                    }
                }
            }
            target->capture_last_serial = 0u;
        }
        if (!wui_tk_vk_buffer_ensure_readback(ctx, &target->capture_readback, required_bytes)) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }

    bool has_insts = scene->instance_count > 0u;
    bool has_px = wui_tk_scene_has_pixel_ops(scene);
    VkPipeline pipe = has_insts
        ? wui_tk_vk_get_pipeline(ctx, target->sc.surface_format.format)
        : VK_NULL_HANDLE;
    if (has_insts && pipe == VK_NULL_HANDLE) {
        return WUI_TK_ERR_IO;
    }

    wui_tk_vk_wait_list waits;
    wui_tk_vk_wait_list_init(&waits);
    VkSemaphoreSubmitInfo acq_placeholder = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };
    (void)wui_tk_vk_wait_list_push(&waits, &acq_placeholder);
    uint32_t px_insts = 0u;
    bool px_uploads_recorded = false;
    if (has_px) {
        wui_tk_status px_st = wui_tk_vk_grid_begin_scene(
            ctx, scene, target->sc.extent.width, target->sc.extent.height,
            dpr, target->sc.surface_format.format, slot_idx,
            &px_insts, &waits);
        if (px_st != WUI_TK_OK) {
            wui_tk_vk_wait_list_release(&waits);
            abort_pending_uploads(ctx);
            return px_st;
        }
    }

    uint32_t image_index = 0u;
    uint32_t acq_idx = 0u;
    VkResult acq_res = VK_SUCCESS;
    if (!wui_tk_vk_acquire_image(
            target, UINT64_MAX, &completed, &image_index, &acq_idx, &acq_res)) {
        wui_tk_vk_wait_list_release(&waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        return WUI_TK_ERR_IO;
    }
    VkSemaphore acq_sem = target->sc.acquire_sems[acq_idx];

    if (ctx->vk.ResetCommandPool(ctx->device, slot->cmd_pool, 0u) != VK_SUCCESS) {
        wui_tk_vk_wait_list_release(&waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
        return WUI_TK_ERR_IO;
    }

    VkCommandBuffer cmd = slot->cmd;
    VkCommandBufferBeginInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (ctx->vk.BeginCommandBuffer(cmd, &binfo) != VK_SUCCESS) {
        wui_tk_vk_wait_list_release(&waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
        return WUI_TK_ERR_IO;
    }

    if (!prepare_pending_staging(ctx, slot) ||
        !record_pending_atlas_uploads(ctx, slot, cmd)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        wui_tk_vk_wait_list_release(&waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t instance_count = 0u;
    waits.items[0].semaphore = acq_sem;
    if (has_insts && !prepare_scene_buffers(ctx, slot, scene, &instance_count, &waits)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        wui_tk_vk_wait_list_release(&waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    if (!record_image_slot_uploads(ctx, slot, cmd)) {
        (void)ctx->vk.EndCommandBuffer(cmd);
        wui_tk_vk_wait_list_release(&waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, false);
        wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    if (has_px) {
        if (!wui_tk_vk_grid_record_uploads(ctx, cmd, slot_idx)) {
            (void)ctx->vk.EndCommandBuffer(cmd);
            wui_tk_vk_wait_list_release(&waits);
            abort_pending_uploads(ctx);
            wui_tk_vk_grid_abort_scene(ctx, true);
            wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        px_uploads_recorded = true;
    }

    wui_tk_vk_record_image_barrier(
        ctx, cmd, target->sc.images[image_index],
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT);

    record_scene_pass(ctx, cmd, target->sc.views[image_index], target->sc.surface_format.format,
                      pipe, target->sc.extent.width, target->sc.extent.height,
                      dpr, clear, frame_time_ms, slot->desc_set,
                      instance_count, has_px, slot_idx, px_insts);

    if (out_rgba8) {
        wui_tk_vk_record_image_barrier(
            ctx, cmd, target->sc.images[image_index],
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

        VkBufferImageCopy copy_region = {
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
            .imageExtent = { target->sc.extent.width, target->sc.extent.height, 1u },
        };
        ctx->vk.CmdCopyImageToBuffer(
            cmd, target->sc.images[image_index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            target->capture_readback.buffer, 1u, &copy_region);
        record_readback_host_barrier(ctx, cmd);

        wui_tk_vk_record_image_barrier(
            ctx, cmd, target->sc.images[image_index],
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_2_NONE, 0);
    } else {
        wui_tk_vk_record_image_barrier(
            ctx, cmd, target->sc.images[image_index],
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_NONE, 0);
    }

    if (ctx->vk.EndCommandBuffer(cmd) != VK_SUCCESS) {
        wui_tk_vk_wait_list_release(&waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, px_uploads_recorded);
        wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
        return WUI_TK_ERR_IO;
    }

    uint32_t pslot_idx = 0u;
    if (!wui_tk_vk_acquire_present_slot(target, image_index, &completed, &pslot_idx)) {
        wui_tk_vk_wait_list_release(&waits);
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, px_uploads_recorded);
        wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
        return WUI_TK_ERR_IO;
    }

    VkSemaphore render_sem = target->sc.present_slots[pslot_idx].render_done;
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
        .waitSemaphoreInfoCount = waits.count,
        .pWaitSemaphoreInfos = waits.items,
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &cinfo,
        .signalSemaphoreInfoCount = 2u,
        .pSignalSemaphoreInfos = sigs,
    };
    VkResult submit_res = ctx->vk.QueueSubmit2(ctx->graphics_queue, 1u, &sinfo, VK_NULL_HANDLE);
    wui_tk_vk_wait_list_release(&waits);
    if (submit_res != VK_SUCCESS) {
        abort_pending_uploads(ctx);
        if (has_px) wui_tk_vk_grid_abort_scene(ctx, px_uploads_recorded);
        wui_tk_vk_abandon_image(target, image_index, acq_idx, 0u);
        return WUI_TK_ERR_IO;
    }
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    wui_tk_vk_mark_acquire_consumed(target, acq_idx, serial);
    commit_pending_uploads(ctx);
    if (has_px) {
        wui_tk_vk_grid_commit_scene(ctx);
    }

    if (out_rgba8) {
        target->capture_last_serial = serial;
        if (!wui_tk_gpu_wait_serial(ctx, serial, UINT64_MAX)) {
            /* The frame is dropped with its image acquired and a pending signal on render_sem;
             * abandoning it consumes render_sem and defers image release with maintenance1, or
             * makes the next call rebuild the swapchain without maintenance1. */
            wui_tk_vk_abandon_submitted_image(target, image_index, pslot_idx, serial);
            return WUI_TK_ERR_IO;
        }
        target->capture_last_serial = 0u;
        wui_tk_gpu_collect_retirements(ctx);
        wui_tk_vk_buffer_invalidate(ctx, &target->capture_readback);
        const uint8_t *src = (const uint8_t *)target->capture_readback.mapped;
        if (vk_format_is_bgra(target->sc.surface_format.format)) {
            size_t px_count = (size_t)target->sc.extent.width * (size_t)target->sc.extent.height;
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

    if (wui_tk_vk_present(target, image_index, pslot_idx, serial, NULL,
                          target->allow_tearing, false,
                          target->present_hook) != WUI_TK_VK_PRESENT_SHOWN) {
        return WUI_TK_ERR_IO;
    }
    if (out_rgba8) {
        if (out_width) *out_width = target->sc.extent.width;
        if (out_height) *out_height = target->sc.extent.height;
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
