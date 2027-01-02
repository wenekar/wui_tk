/* Unified renderer coordinating GPU backend and optional SIMD CPU scene rasterizer. */

#include "wui_tk/render.h"
#include "base/spi/handle.h"
#include "wui_tk/grid.h"
#include "wui_tk/font.h"
#include "font/spi/atlas.h"
#include "render/internal/gpu_atlas.h"
#include "render/internal/gpu_external.h"
#include "render/internal/gpu_image_resolve.h"
#include "render/internal/session.h"
#ifdef WUI_TK_ENABLE_CPU_RENDER
#include "render/cpu/image_source.h"
#include "render/cpu/isa.h"
#endif
#ifdef WUI_TK_ENABLE_CELL_GRID
#include "render/internal/grid_draw.h"
#endif

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

typedef struct renderer_image {
    uint8_t *rgba;
    uint32_t width;
    uint32_t height;
    wui_tk_image_handle gpu;
} renderer_image;

struct wui_tk_renderer {
    wui_tk_gpu_context *gpu;
    wui_tk_font_session *fonts;
    wui_tk_gpu_desc gpu_desc;
    char *preferred_device_name;
    wui_tk_glyph_atlas_view last_atlas;
    bool has_atlas;
    bool atlas_from_font;
    bool disable_gpu;
    bool gpu_start_failed;
    int isa;
    int cpu_threads;
    ptrdiff_t cache_bytes;
    wui_tk_slot_pool images;
    renderer_image *image_data;
    uint64_t image_revision;
    uint32_t image_cap;
    /* Some live image has no GPU image on gpu yet, after start_gpu or a failed upload. */
    bool images_need_gpu;
#ifdef WUI_TK_ENABLE_CELL_GRID
    struct wui_tk_grid_renderer *grid;
#endif
};

/* Each retained framebuffer can be drawn through multiple renderers. Use a
 * shared sequence so identical edit counts cannot hide a change of owner. */
static void renderer_image_changed(wui_tk_renderer *r) {
#if defined(WUI_TK_ENABLE_CELL_GRID) && defined(WUI_TK_ENABLE_CPU_RENDER)
    static _Atomic uint64_t sequence = 0u;
    r->image_revision = atomic_fetch_add_explicit(&sequence, 1u, memory_order_relaxed) + 1u;
#else
    (void)r;
#endif
}

static renderer_image *renderer_image_get(wui_tk_renderer *r, wui_tk_image_handle h) {
    if (!r || (h.generation & WUI_TK_RENDERER_IMAGE_TAG) == 0u) {
        return NULL;
    }
    wui_tk_image_handle sh = { .index = h.index, .generation = h.generation & ~WUI_TK_RENDERER_IMAGE_TAG };
    uint32_t idx = wui_tk_slot_pool_lookup(&r->images, sh);
    return (idx != 0u && idx < r->image_cap) ? &r->image_data[idx] : NULL;
}

static wui_tk_image_handle renderer_image_resolve(void *user, wui_tk_image_handle h) {
    if ((h.generation & WUI_TK_RENDERER_IMAGE_TAG) == 0u) {
        return h;
    }
    renderer_image *img = renderer_image_get((wui_tk_renderer *)user, h);
    return img ? img->gpu : wui_tk_image_handle_nil();
}

static void renderer_attach_gpu(wui_tk_renderer *r) {
    wui_tk_gpu_set_image_resolver(r->gpu, renderer_image_resolve, r);
    wui_tk_gpu_set_font_session(r->gpu, r->fonts);
    r->images_need_gpu = wui_tk_slot_pool_count(&r->images) > 0u;
    if (r->has_atlas && !r->atlas_from_font) {
        (void)wui_tk_gpu_sync_glyph_atlas(r->gpu, &r->last_atlas);
    }
}

static wui_tk_image_desc renderer_image_desc(const renderer_image *img) {
    return (wui_tk_image_desc){
        .width = img->width,
        .height = img->height,
        .stride_bytes = img->width * 4u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(img->rgba, (size_t)img->width * img->height * 4u),
    };
}

/* Creates the GPU image of every live renderer image that lacks one, so a GPU render samples
 * images created before the GPU context started or while it was dropped. */
static void renderer_images_sync_gpu(wui_tk_renderer *r) {
    if (!r->gpu || !r->images_need_gpu) {
        return;
    }
    bool missing = false;
    for (uint32_t i = 1u; i < r->image_cap; i++) {
        renderer_image *img = &r->image_data[i];
        if (!img->rgba || !wui_tk_image_handle_is_nil(img->gpu)) {
            continue;
        }
        wui_tk_image_desc desc = renderer_image_desc(img);
        img->gpu = wui_tk_gpu_create_image(r->gpu, &desc);
        missing = missing || wui_tk_image_handle_is_nil(img->gpu);
    }
    r->images_need_gpu = missing;
}

static bool renderer_image_desc_valid(const wui_tk_image_desc *desc) {
    if (!desc || desc->width == 0u || desc->height == 0u || desc->flags != 0u ||
        (desc->format != WUI_TK_IMAGE_FORMAT_RGBA8 && desc->format != WUI_TK_IMAGE_FORMAT_BGRA8) ||
        desc->width > UINT32_MAX / 4u) {
        return false;
    }
    size_t row = (size_t)desc->width * 4u;
    size_t stride = desc->stride_bytes ? (size_t)desc->stride_bytes : row;
    return stride >= row && desc->pixels.data && (size_t)desc->height <= SIZE_MAX / stride &&
           desc->pixels.len >= stride * ((size_t)desc->height - 1u) + row;
}

/* Copies the pixels of a valid desc into tightly packed straight-alpha RGBA8. Returns NULL when
 * allocation fails. */
static uint8_t *renderer_image_copy(const wui_tk_image_desc *desc) {
    size_t row = (size_t)desc->width * 4u;
    size_t stride = desc->stride_bytes ? (size_t)desc->stride_bytes : row;
    uint8_t *out = (uint8_t *)malloc(row * desc->height);
    if (!out) {
        return NULL;
    }
    const uint8_t *src = (const uint8_t *)desc->pixels.data;
    for (uint32_t y = 0u; y < desc->height; y++) {
        const uint8_t *s = src + stride * y;
        uint8_t *d = out + row * y;
        if (desc->format == WUI_TK_IMAGE_FORMAT_RGBA8) {
            memcpy(d, s, row);
            continue;
        }
        for (uint32_t x = 0u; x < desc->width; x++) {
            d[x * 4u + 0u] = s[x * 4u + 2u];
            d[x * 4u + 1u] = s[x * 4u + 1u];
            d[x * 4u + 2u] = s[x * 4u + 0u];
            d[x * 4u + 3u] = s[x * 4u + 3u];
        }
    }
    return out;
}

wui_tk_image_handle wui_tk_renderer_create_image(
    wui_tk_renderer *r, const wui_tk_image_desc *desc) {
    if (!r || !renderer_image_desc_valid(desc)) {
        return wui_tk_image_handle_nil();
    }
    uint8_t *rgba = renderer_image_copy(desc);
    if (!rgba) {
        return wui_tk_image_handle_nil();
    }
    wui_tk_image_handle sh = wui_tk_slot_pool_alloc(&r->images);
    uint32_t old_cap = r->image_cap;
    if (wui_tk_image_handle_is_nil(sh) ||
        !WUI_TK_GROW(r->image_data, r->image_cap, sh.index + 1u)) {
        (void)wui_tk_slot_pool_free(&r->images, sh);
        free(rgba);
        return wui_tk_image_handle_nil();
    }
    if (r->image_cap > old_cap) {
        memset(r->image_data + old_cap, 0, (size_t)(r->image_cap - old_cap) * sizeof(*r->image_data));
    }
    renderer_image *img = &r->image_data[sh.index];
    *img = (renderer_image){
        .rgba = rgba,
        .width = desc->width,
        .height = desc->height,
    };
    if (r->gpu) {
        wui_tk_image_desc gdesc = renderer_image_desc(img);
        img->gpu = wui_tk_gpu_create_image(r->gpu, &gdesc);
        r->images_need_gpu = r->images_need_gpu || wui_tk_image_handle_is_nil(img->gpu);
    }
    renderer_image_changed(r);
    return (wui_tk_image_handle){
        .index = sh.index,
        .generation = sh.generation | WUI_TK_RENDERER_IMAGE_TAG,
    };
}

wui_tk_status wui_tk_renderer_update_image(
    wui_tk_renderer *r, wui_tk_image_handle image, const wui_tk_image_desc *desc) {
    renderer_image *img = renderer_image_get(r, image);
    if (!img || !renderer_image_desc_valid(desc)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint8_t *rgba = renderer_image_copy(desc);
    if (!rgba) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    free(img->rgba);
    img->rgba = rgba;
    img->width = desc->width;
    img->height = desc->height;
    if (r->gpu && !wui_tk_image_handle_is_nil(img->gpu)) {
        wui_tk_image_desc gdesc = renderer_image_desc(img);
        if (wui_tk_gpu_update_image(r->gpu, img->gpu, &gdesc) != WUI_TK_OK) {
            wui_tk_gpu_retire_image(r->gpu, img->gpu);
            img->gpu = wui_tk_image_handle_nil();
            r->images_need_gpu = true;
        }
    } else if (r->gpu) {
        r->images_need_gpu = true;
    }
    renderer_image_changed(r);
    return WUI_TK_OK;
}

void wui_tk_renderer_retire_image(wui_tk_renderer *r, wui_tk_image_handle image) {
    renderer_image *img = renderer_image_get(r, image);
    if (!img) {
        return;
    }
    if (r->gpu && !wui_tk_image_handle_is_nil(img->gpu)) {
        wui_tk_gpu_retire_image(r->gpu, img->gpu);
    }
    free(img->rgba);
    *img = (renderer_image){0};
    (void)wui_tk_slot_pool_free(&r->images, (wui_tk_image_handle){
        .index = image.index,
        .generation = image.generation & ~WUI_TK_RENDERER_IMAGE_TAG,
    });
    renderer_image_changed(r);
}

#ifdef WUI_TK_ENABLE_CPU_RENDER
static bool renderer_image_lookup(void *user, wui_tk_image_handle h, wui_tk_cpu_image *out) {
    renderer_image *img = renderer_image_get((wui_tk_renderer *)user, h);
    if (!img || !img->rgba) {
        return false;
    }
    *out = (wui_tk_cpu_image){
        .rgba = img->rgba,
        .width = img->width,
        .height = img->height,
        .stride_bytes = img->width * 4u,
    };
    return true;
}
#endif

wui_tk_renderer *wui_tk_renderer_create(const wui_tk_renderer_desc *desc) {
    wui_tk_renderer_desc cfg = {0};
    if (desc) {
        cfg = *desc;
    }
    wui_tk_renderer *r = (wui_tk_renderer *)calloc(1u, sizeof(*r));
    if (!r) {
        return NULL;
    }
    r->fonts = cfg.fonts;
    r->gpu_desc = cfg.gpu;
    if (cfg.gpu.preferred_device_name.data && cfg.gpu.preferred_device_name.len > 0u) {
        size_t len = cfg.gpu.preferred_device_name.len;
        if (len == SIZE_MAX) {
            free(r);
            return NULL;
        }
        r->preferred_device_name = (char *)malloc(len + 1u);
        if (!r->preferred_device_name) {
            free(r);
            return NULL;
        }
        memcpy(r->preferred_device_name, cfg.gpu.preferred_device_name.data, len);
        r->preferred_device_name[len] = '\0';
        r->gpu_desc.preferred_device_name = wui_tk_str_from(r->preferred_device_name, len);
    } else {
        r->gpu_desc.preferred_device_name = wui_tk_str_from(NULL, 0u);
    }
    r->disable_gpu = cfg.disable_gpu;
    r->cpu_threads = cfg.cpu_threads;
    r->cache_bytes = cfg.cache_bytes;
#ifdef WUI_TK_ENABLE_CPU_RENDER
    r->isa = wui_tk_render_isa_resolve(cfg.cpu_isa);
#else
    (void)cfg.cpu_isa;
    r->isa = WUI_TK_ISA_SCALAR;
#endif
    (void)wui_tk_renderer_start_gpu(r);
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
    for (uint32_t i = 1u; i < r->image_cap; i++) {
        free(r->image_data[i].rgba);
    }
    free(r->image_data);
    wui_tk_slot_pool_destroy(&r->images);
    free(r->preferred_device_name);
    free(r);
}

wui_tk_gpu_context *wui_tk_renderer_gpu(wui_tk_renderer *r) {
    return r ? r->gpu : NULL;
}

static bool renderer_start_gpu(wui_tk_renderer *r, bool cache_failure) {
    if (!r || r->disable_gpu) {
        return false;
    }
    if (r->gpu) {
        return true;
    }
    if (r->gpu_start_failed) {
        return false;
    }
    r->gpu = wui_tk_gpu_create(&r->gpu_desc);
    if (!r->gpu) {
        r->gpu_start_failed = cache_failure;
        return false;
    }
    renderer_attach_gpu(r);
    return true;
}

bool wui_tk_renderer_start_gpu(wui_tk_renderer *r) {
    return renderer_start_gpu(r, true);
}

void wui_tk_renderer_drop_gpu(wui_tk_renderer *r) {
    if (!r) {
        return;
    }
    wui_tk_gpu_destroy(r->gpu);
    r->gpu = NULL;
    r->gpu_start_failed = false;
    for (uint32_t i = 1u; i < r->image_cap; i++) {
        r->image_data[i].gpu = wui_tk_image_handle_nil();
    }
    r->images_need_gpu = false;
}

bool wui_tk_renderer_idle_gpu(wui_tk_renderer *r) {
    return !r || !r->gpu || wui_tk_gpu_idle(r->gpu);
}

bool wui_tk_renderer_native_gpu_device(
    wui_tk_renderer *r, wui_tk_gpu_native_handles *out) {
    if (!renderer_start_gpu(r, false)) {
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

wui_tk_status wui_tk_gpu_sync_font_atlas(
    wui_tk_gpu_context *ctx, wui_tk_font_session *fonts) {
    if (!ctx) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_font_system *sys = wui_tk_font_shared_system_peek(fonts);
    if (!sys) {
        return WUI_TK_OK;
    }
    wui_tk_glyph_atlas atlas;
    memset(&atlas, 0, sizeof(atlas));
    wui_tk_status st = wui_tk_font_get_atlas(sys, &atlas);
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
        wui_tk_font_atlas_mark_uploaded(sys, atlas.upload_serial);
    }
    return st;
}

wui_tk_status wui_tk_renderer_sync_glyph_atlas(
    wui_tk_renderer *r, const wui_tk_glyph_atlas_view *atlas) {
    if (!r) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    r->atlas_from_font = false;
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
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek(r->fonts);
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
    r->atlas_from_font = true;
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
/* Atlas growth frees the pixels a font-system sync saw, so a font-system atlas is fetched again
 * for every CPU render instead of read through the stored view. */
static const wui_tk_glyph_atlas_view *cpu_atlas(
    wui_tk_renderer *r, wui_tk_glyph_atlas_view *scratch) {
    if (!r->has_atlas) {
        return NULL;
    }
    if (!r->atlas_from_font) {
        return &r->last_atlas;
    }
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek(r->fonts);
    wui_tk_glyph_atlas atlas;
    memset(&atlas, 0, sizeof(atlas));
    if (!fonts || wui_tk_font_get_atlas(fonts, &atlas) != WUI_TK_OK) {
        return NULL;
    }
    *scratch = glyph_atlas_view_from_font(&atlas);
    r->last_atlas = *scratch;
    return scratch;
}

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
    struct wui_tk_render_span span = wui_tk_render_begin();
    if (!r || !scene || !out_xrgb || width <= 0 || height <= 0 || stride_pixels < width) {
        return wui_tk_render_end(span, "Render XRGB", NULL, WUI_TK_ERR_INVALID_ARG);
    }
    wui_tk_glyph_atlas_view scratch;
    wui_tk_cpu_image_source images = { .lookup = renderer_image_lookup, .user = r };
    wui_tk_status status = wui_tk_render_scene_cpu_images(
        scene, r->fonts, cpu_atlas(r, &scratch), &images,
        out_xrgb, width, height, stride_pixels,
        paint_clip, clear, dpr, frame_time_ms);
    return wui_tk_render_end(span, "Render XRGB", NULL, status);
}
#endif

static wui_tk_status renderer_prepare_gpu(wui_tk_renderer *r) {
    if (!r || !r->gpu) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    if (r->atlas_from_font) {
        wui_tk_status st = wui_tk_renderer_sync_font_atlas(r);
        if (st != WUI_TK_OK) {
            return st;
        }
    }
    renderer_images_sync_gpu(r);
    return WUI_TK_OK;
}

static wui_tk_status render_offscreen(
    wui_tk_renderer *r, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint32_t frame_time_ms, uint8_t *out_rgba8, size_t out_bytes) {
    if (!r || !scene || width == 0u || height == 0u || !out_rgba8) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (r->gpu) {
        wui_tk_status status = renderer_prepare_gpu(r);
        if (status != WUI_TK_OK) {
            return status;
        }
        return wui_tk_gpu_render_offscreen_at(
            r->gpu, scene, width, height, dpr, clear, frame_time_ms, out_rgba8, out_bytes);
    }
#ifdef WUI_TK_ENABLE_CPU_RENDER
    if (width > (uint32_t)(INT32_MAX / 4) || height > (uint32_t)INT32_MAX) {
        return WUI_TK_ERR_OVERFLOW;
    }
    size_t row_bytes = (size_t)width * 4u;
    if ((size_t)height > SIZE_MAX / row_bytes) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (out_bytes < row_bytes * (size_t)height) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_glyph_atlas_view scratch;
    wui_tk_cpu_image_source images = { .lookup = renderer_image_lookup, .user = r };
    return wui_tk_render_scene_cpu_rgba8_images(
        scene, r->fonts, cpu_atlas(r, &scratch), &images,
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

wui_tk_status wui_tk_renderer_render_offscreen(
    wui_tk_renderer *r, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint32_t frame_time_ms, uint8_t *out_rgba8, size_t out_bytes) {
    struct wui_tk_render_span span = wui_tk_render_begin();
    wui_tk_status status = render_offscreen(
        r, scene, width, height, dpr, clear, frame_time_ms, out_rgba8, out_bytes);
    return wui_tk_render_end(span, "Render offscreen", r ? r->gpu : NULL, status);
}

wui_tk_status wui_tk_renderer_present_target(
    wui_tk_renderer *r, wui_tk_gpu_target *target,
    const wui_tk_scene *scene, float dpr, wui_tk_color clear, uint32_t frame_time_ms) {
    struct wui_tk_render_span span = wui_tk_render_begin();
    wui_tk_status status = renderer_prepare_gpu(r);
    if (status == WUI_TK_OK) {
        status = wui_tk_gpu_target_present(target, scene, dpr, clear, frame_time_ms);
    }
    return wui_tk_render_end(span, "Render target", r ? r->gpu : NULL, status);
}

wui_tk_status wui_tk_renderer_capture_target(
    wui_tk_renderer *r, wui_tk_gpu_target *target,
    const wui_tk_scene *scene, float dpr, wui_tk_color clear, uint32_t frame_time_ms,
    uint8_t *out_rgba8, size_t out_bytes, uint32_t *out_width, uint32_t *out_height) {
    if (out_width) {
        *out_width = 0u;
    }
    if (out_height) {
        *out_height = 0u;
    }
    struct wui_tk_render_span span = wui_tk_render_begin();
    wui_tk_status status = renderer_prepare_gpu(r);
    if (status == WUI_TK_OK) {
        status = wui_tk_gpu_target_capture(
            target, scene, dpr, clear, frame_time_ms, out_rgba8, out_bytes, out_width, out_height);
    }
    return wui_tk_render_end(span, "Capture target", r ? r->gpu : NULL, status);
}

void wui_tk_framebuffer_history_release(wui_tk_framebuffer_history *h) {
    if (!h) {
        return;
    }
    if (h->data && h->destroy) {
        h->destroy(h->data);
    }
    *h = (wui_tk_framebuffer_history){0};
}

#ifdef WUI_TK_ENABLE_CELL_GRID

void wui_tk_renderer_sync_gpu_images(wui_tk_renderer *r) {
    if (r) {
        renderer_images_sync_gpu(r);
    }
}

static struct wui_tk_grid_renderer *grid_renderer_ensure(wui_tk_renderer *r) {
    if (!r) {
        return NULL;
    }
    if (!r->grid) {
        r->grid = wui_tk_grid_renderer_create(r->fonts, r->isa, r->cpu_threads, r->cache_bytes);
    }
    return r->grid;
}

wui_tk_grid_result wui_tk_renderer_draw_grid(
    wui_tk_renderer *r, wui_tk_framebuffer *fb, const wui_tk_grid_frame *frame) {
    struct wui_tk_render_span span = wui_tk_render_begin();
    struct wui_tk_grid_renderer *gr = grid_renderer_ensure(r);
    if (!gr) {
        wui_tk_grid_result res = {0};
        if (fb && fb->size.x > 0 && fb->size.y > 0) {
            wui_tk_damage_add_all(&res.damage);
            wui_tk_damage_add(
                &res.damage, wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), fb->size));
        }
        if (span.session) {
            wui_tk_session_render(span.session, "Render grid", span.start_ns, "None",
                                  r ? "Grid allocation failed" : "Invalid renderer");
        }
        return res;
    }
#ifdef WUI_TK_ENABLE_CPU_RENDER
    wui_tk_cpu_image_source source = {
        .lookup = renderer_image_lookup, .user = r, .revision = r->image_revision,
    };
    const wui_tk_cpu_image_source *images = &source;
#else
    const struct wui_tk_cpu_image_source *images = NULL;
#endif
    if (!span.session) {
        return wui_tk_grid_draw_exec(r, gr, images, fb, frame, NULL);
    }
    struct wui_tk_grid_trace trace = { .renderer = "CPU" };
    wui_tk_grid_result result = wui_tk_grid_draw_exec(r, gr, images, fb, frame, &trace);
    if (!result.presented && !trace.skip_reason && wui_tk_damage_is_empty(&result.damage)) {
        trace.skip_reason = "No damage";
    }
    wui_tk_session_render(span.session, "Render grid", span.start_ns,
                          trace.renderer, trace.skip_reason);
    return result;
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
