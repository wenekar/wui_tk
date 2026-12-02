/* Unified renderer coordinating GPU backend and optional SIMD CPU scene rasterizer. */

#include "wui_tk/render.h"
#include "wui_tk/font.h"
#include "font/internal/shared.h"
#include "render/internal/gpu_atlas.h"
#ifdef WUI_TK_ENABLE_CPU_RENDER
#include "render/cpu/isa.h"
#endif
#ifdef WUI_TK_ENABLE_CELL_GRID
#include "render/internal/gpu_external.h"
#include "render/internal/grid_draw.h"
#endif

#include <stdlib.h>
#include <string.h>

struct wui_tk_renderer {
    wui_tk_gpu_context *gpu;
    wui_tk_gpu_desc gpu_desc;
    wui_tk_glyph_atlas_view last_atlas;
    bool has_atlas;
    bool disable_gpu;
    bool gpu_tried;
    int isa;
    int cpu_threads;
    ptrdiff_t cache_bytes;
#ifdef WUI_TK_ENABLE_CELL_GRID
    struct wui_tk_grid_renderer *grid;
#endif
};

wui_tk_renderer *wui_tk_renderer_create(const wui_tk_renderer_desc *desc) {
    wui_tk_renderer_desc cfg = {0};
    if (desc) {
        cfg = *desc;
    }
    wui_tk_renderer *r = (wui_tk_renderer *)calloc(1u, sizeof(*r));
    if (!r) {
        return NULL;
    }
    r->gpu_desc = cfg.gpu;
    r->disable_gpu = cfg.disable_gpu;
    r->cpu_threads = cfg.cpu_threads;
    r->cache_bytes = cfg.cache_bytes;
#ifdef WUI_TK_ENABLE_CPU_RENDER
    r->isa = wui_tk_render_isa_resolve(cfg.cpu_isa);
#else
    (void)cfg.cpu_isa;
    r->isa = WUI_TK_ISA_SCALAR;
#endif
    if (!cfg.disable_gpu) {
        r->gpu_tried = true;
        r->gpu = wui_tk_gpu_create(&cfg.gpu);
    }
    return r;
}

void wui_tk_renderer_destroy(wui_tk_renderer *r) {
    if (!r) {
        return;
    }
#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_grid_renderer_destroy(r->grid);
#endif
    wui_tk_gpu_destroy(r->gpu);
    free(r);
}

wui_tk_gpu_context *wui_tk_renderer_gpu(wui_tk_renderer *r) {
    return r ? r->gpu : NULL;
}

bool wui_tk_renderer_start_gpu(wui_tk_renderer *r) {
    if (!r || r->disable_gpu) {
        return false;
    }
    if (r->gpu) {
        return true;
    }
    if (r->gpu_tried) {
        return false;
    }
    r->gpu_tried = true;
    r->gpu = wui_tk_gpu_create(&r->gpu_desc);
    return r->gpu != NULL;
}

void wui_tk_renderer_drop_gpu(wui_tk_renderer *r) {
    if (!r) {
        return;
    }
    wui_tk_gpu_destroy(r->gpu);
    r->gpu = NULL;
    r->has_atlas = false;
    r->gpu_tried = false;
}

bool wui_tk_renderer_idle_gpu(wui_tk_renderer *r) {
    return !r || !r->gpu || wui_tk_gpu_idle(r->gpu);
}

bool wui_tk_renderer_native_gpu_device(
    wui_tk_renderer *r, wui_tk_gpu_native_handles *out) {
    if (!r || !wui_tk_renderer_start_gpu(r)) {
        return false;
    }
    return wui_tk_gpu_get_native_handles(r->gpu, out);
}

int wui_tk_renderer_isa(const wui_tk_renderer *r) {
#ifdef WUI_TK_ENABLE_CPU_RENDER
    return r ? r->isa : wui_tk_render_isa_resolve(WUI_TK_ISA_AUTO);
#else
    return r ? r->isa : WUI_TK_ISA_SCALAR;
#endif
}

static wui_tk_glyph_atlas_view glyph_atlas_view_from_font(const wui_tk_glyph_atlas *atlas) {
    wui_tk_glyph_atlas_view view;
    memset(&view, 0, sizeof(view));
    view.width = atlas->width;
    view.height = atlas->height;
    view.format = WUI_TK_GLYPH_ATLAS_R8;
    view.stride_bytes = atlas->r8_stride;
    if (atlas->r8_pixels && atlas->r8_stride > 0u && atlas->height > 0u) {
        view.pixels = wui_tk_bytes_from(
            atlas->r8_pixels, (size_t)atlas->r8_stride * (size_t)atlas->height);
    } else if (atlas->rgba8_pixels && atlas->rgba8_stride > 0u && atlas->height > 0u) {
        view.format = WUI_TK_GLYPH_ATLAS_RGBA8;
        view.stride_bytes = atlas->rgba8_stride;
        view.pixels = wui_tk_bytes_from(
            atlas->rgba8_pixels, (size_t)atlas->rgba8_stride * (size_t)atlas->height);
    }
    if (atlas->rgba8_pixels && atlas->rgba8_stride > 0u && atlas->height > 0u) {
        view.rgba8_format = WUI_TK_GLYPH_ATLAS_RGBA8;
        view.rgba8_stride_bytes = atlas->rgba8_stride;
        view.rgba8_pixels = wui_tk_bytes_from(
            atlas->rgba8_pixels, (size_t)atlas->rgba8_stride * (size_t)atlas->height);
    }
    view.upload_serial = atlas->upload_serial;
    return view;
}

wui_tk_image_handle wui_tk_gpu_register_external(
    wui_tk_gpu_context *ctx, const wui_tk_external_image_desc *desc) {
    if (!ctx || !desc || desc->width == 0u || desc->height == 0u || desc->flags != 0u ||
        desc->reserved != 0u) {
        return wui_tk_image_handle_nil();
    }
    return wui_tk_gpu_backend_register_external(ctx, desc);
}

wui_tk_image_handle wui_tk_gpu_register_external_vk(
    wui_tk_gpu_context *ctx, const wui_tk_external_vk_image_desc *desc) {
    /* Without a view no backend accepts the descriptor, and the check keeps a Metal context from
     * reading vk_image as a texture. */
    if (!ctx || !desc || !desc->vk_image_view) {
        return wui_tk_image_handle_nil();
    }
    wui_tk_external_image_desc ext = {
        .image = desc->vk_image,
        .view = desc->vk_image_view,
        .layout = desc->vk_image_layout,
        .format = desc->vk_format,
        .width = desc->width,
        .height = desc->height,
        .wait = desc->wait_semaphore,
        .wait_value = desc->wait_semaphore_value,
    };
    /* Straight to the backend: this call has always accepted a zero width or height. */
    return wui_tk_gpu_backend_register_external(ctx, &ext);
}

static wui_tk_gpu_atlas_dirty glyph_atlas_dirty_from_font(const wui_tk_glyph_atlas *atlas) {
    wui_tk_gpu_atlas_dirty dirty;
    memset(&dirty, 0, sizeof(dirty));
    dirty.r8_rect = atlas->dirty_rect;
    dirty.r8_flags = atlas->dirty_flags;
    dirty.r8_base_serial = atlas->dirty_base_serial;
    dirty.rgba8_rect = atlas->rgba8_dirty_rect;
    dirty.rgba8_flags = atlas->rgba8_dirty_flags;
    dirty.rgba8_base_serial = atlas->rgba8_dirty_base_serial;
    dirty.rgba8_serial = atlas->rgba8_upload_serial;
    return dirty;
}

static bool glyph_atlas_is_untouched(const wui_tk_glyph_atlas *atlas) {
    return atlas->dirty_flags == WUI_TK_ATLAS_DIRTY_NONE &&
           atlas->rgba8_dirty_flags == WUI_TK_ATLAS_DIRTY_NONE &&
           atlas->upload_serial == 1u &&
           atlas->rgba8_pixels == NULL;
}

wui_tk_status wui_tk_gpu_sync_font_atlas(wui_tk_gpu_context *ctx) {
    if (!ctx) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (!fonts) {
        return WUI_TK_OK;
    }
    wui_tk_glyph_atlas atlas;
    memset(&atlas, 0, sizeof(atlas));
    wui_tk_status st = wui_tk_font_get_atlas(fonts, &atlas);
    if (st != WUI_TK_OK) {
        return st;
    }
    /* An empty initial atlas needs no GPU texture because shaders sample the 1x1 zero fallbacks. */
    if (glyph_atlas_is_untouched(&atlas)) {
        return WUI_TK_OK;
    }
    wui_tk_glyph_atlas_view view = glyph_atlas_view_from_font(&atlas);
    wui_tk_gpu_atlas_dirty dirty = glyph_atlas_dirty_from_font(&atlas);
    st = wui_tk_gpu_sync_glyph_atlas_dirty(ctx, &view, &dirty);
    if (st == WUI_TK_OK) {
        wui_tk_font_atlas_mark_uploaded(fonts, atlas.upload_serial);
    }
    return st;
}

wui_tk_status wui_tk_renderer_sync_glyph_atlas(
    wui_tk_renderer *r, const wui_tk_glyph_atlas_view *atlas) {
    if (!r) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (atlas) {
        r->last_atlas = *atlas;
        r->has_atlas = true;
    } else {
        memset(&r->last_atlas, 0, sizeof(r->last_atlas));
        r->has_atlas = false;
    }
    if (r->gpu) {
        return wui_tk_gpu_sync_glyph_atlas(r->gpu, atlas);
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_renderer_sync_font_atlas(wui_tk_renderer *r) {
    if (!r) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (!fonts) {
        return WUI_TK_OK;
    }
    wui_tk_glyph_atlas atlas;
    memset(&atlas, 0, sizeof(atlas));
    wui_tk_status st = wui_tk_font_get_atlas(fonts, &atlas);
    if (st != WUI_TK_OK) {
        return st;
    }
    wui_tk_glyph_atlas_view view = glyph_atlas_view_from_font(&atlas);
    r->last_atlas = view;
    r->has_atlas = true;
    if (glyph_atlas_is_untouched(&atlas)) {
        return WUI_TK_OK;
    }
    if (r->gpu) {
        wui_tk_gpu_atlas_dirty dirty = glyph_atlas_dirty_from_font(&atlas);
        st = wui_tk_gpu_sync_glyph_atlas_dirty(r->gpu, &view, &dirty);
        if (st != WUI_TK_OK) {
            return st;
        }
    }
    wui_tk_font_atlas_mark_uploaded(fonts, atlas.upload_serial);
    return WUI_TK_OK;
}

#ifdef WUI_TK_ENABLE_CPU_RENDER
wui_tk_status wui_tk_renderer_render_xrgb(
    wui_tk_renderer *r,
    const wui_tk_scene *scene,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms) {
    if (!r || !scene || !out_xrgb || width <= 0 || height <= 0 || stride_pixels < width) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return wui_tk_render_scene_cpu(
        scene, r->has_atlas ? &r->last_atlas : NULL,
        out_xrgb, width, height, stride_pixels,
        paint_clip, clear, dpr, frame_time_ms);
}
#endif

wui_tk_status wui_tk_renderer_render_offscreen(
    wui_tk_renderer *r, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint32_t frame_time_ms, uint8_t *out_rgba8, size_t out_bytes) {
    if (!r || !scene || width == 0u || height == 0u || !out_rgba8) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (r->gpu) {
        return wui_tk_gpu_render_offscreen_at(
            r->gpu, scene, width, height, dpr, clear, frame_time_ms, out_rgba8, out_bytes);
    }
#ifdef WUI_TK_ENABLE_CPU_RENDER
    if (width > (uint32_t)(INT32_MAX / 4) || height > (uint32_t)INT32_MAX) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (out_bytes < (size_t)width * (size_t)height * 4u) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return wui_tk_render_scene_cpu_rgba8(
        scene, r->has_atlas ? &r->last_atlas : NULL,
        out_rgba8, (int32_t)width, (int32_t)height, (int32_t)width * 4,
        wui_tk_rect2i_make(0, 0, 0, 0), clear, dpr, frame_time_ms);
#else
    (void)dpr;
    (void)clear;
    (void)frame_time_ms;
    (void)out_bytes;
    return WUI_TK_ERR_UNSUPPORTED;
#endif
}

wui_tk_status wui_tk_renderer_present_target(
    wui_tk_renderer *r, wui_tk_gpu_target *target,
    const wui_tk_scene *scene, float dpr, wui_tk_color clear, uint32_t frame_time_ms) {
    if (!r || !r->gpu) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    return wui_tk_gpu_target_present(target, scene, dpr, clear, frame_time_ms);
}

wui_tk_status wui_tk_renderer_capture_target(
    wui_tk_renderer *r, wui_tk_gpu_target *target,
    const wui_tk_scene *scene, float dpr, wui_tk_color clear, uint32_t frame_time_ms,
    uint8_t *out_rgba8, size_t out_bytes, uint32_t *out_width, uint32_t *out_height) {
    if (!r || !r->gpu) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    return wui_tk_gpu_target_capture(
        target, scene, dpr, clear, frame_time_ms, out_rgba8, out_bytes, out_width, out_height);
}

#ifdef WUI_TK_ENABLE_CELL_GRID

static struct wui_tk_grid_renderer *grid_renderer_ensure(wui_tk_renderer *r) {
    if (!r) {
        return NULL;
    }
    if (!r->grid) {
        r->grid = wui_tk_grid_renderer_create(r->isa, r->cpu_threads, r->cache_bytes);
    }
    return r->grid;
}

wui_tk_grid_result wui_tk_renderer_draw_grid(
    wui_tk_renderer *r, wui_tk_framebuffer *fb, const wui_tk_grid_frame *frame) {
    struct wui_tk_grid_renderer *gr = grid_renderer_ensure(r);
    if (!gr) {
        wui_tk_grid_result res = {0};
        if (fb && fb->size.x > 0 && fb->size.y > 0) {
            wui_tk_damage_add_all(&res.damage);
            wui_tk_damage_add(
                &res.damage, wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), fb->size));
        }
        return res;
    }
    return wui_tk_grid_draw_exec(r, gr, fb, frame);
}

bool wui_tk_renderer_cursor_band(
    wui_tk_renderer *r, const wui_tk_grid_view *grid, int32_t row,
    int32_t span_begin, int32_t span_cols,
    uint32_t *out, size_t max_px, int32_t *out_w, int32_t *out_h) {
    struct wui_tk_grid_renderer *gr = grid_renderer_ensure(r);
    if (!gr) {
        return false;
    }
    return wui_tk_grid_cursor_band_exec(
        gr, grid, row, span_begin, span_cols, out, max_px, out_w, out_h);
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
