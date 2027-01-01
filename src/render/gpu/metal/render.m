/* Metal GPU backend implementing wui_tk_gpu_* for macOS. */

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <dispatch/dispatch.h>
#import <os/lock.h>
#import <simd/simd.h>

#include "wui_tk/gpu.h"
#include "base/spi/handle.h"
#include "base/spi/session.h"
#include "wui_tk/types.h"
#include "render/gpu/metal/frame_log.h"
#include "render/gpu/metal/metal_shader_source.h"
#include "render/internal/gpu_atlas.h"
#include "render/internal/gpu_external.h"
#include "render/internal/gpu_image_resolve.h"
#include "render/internal/instance_image.h"
#include "render/gpu/grid_build.h"
#include "wui_tk/damage.h"
#include "wui_tk/geom.h"
#include "wui_tk/grid.h"

#include <math.h>
#include <pthread.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

/* Compiles the embedded shader source into a library that the caller owns.
 * This file uses manual reference counting and its callers hold no
 * autorelease pool, so the source string is owned and released here. */
static id<MTLLibrary> mtl_new_shader_library(id<MTLDevice> device, NSError **err) {
    NSString *source = [[NSString alloc] initWithUTF8String:kMetalShaderSource];
    if (!source) {
        return nil;
    }
    id<MTLLibrary> lib = [device newLibraryWithSource:source options:nil error:err];
    [source release];
    return lib;
}

#define WUI_TK_MTL_FRAME_SLOTS 4u
#define WUI_TK_MTL_TEXTURE_ARRAY_COUNT 32u

typedef struct wui_tk_mtl_transform_gpu {
    float mat[4];
    float extra[4];
} wui_tk_mtl_transform_gpu;

typedef struct wui_tk_mtl_frame_slot {
    uint64_t submitted_serial;
    dispatch_semaphore_t ready;
    id<MTLBuffer> instances;
    id<MTLBuffer> transforms;
    id<MTLBuffer> clips;
    id<MTLBuffer> atlas_upload;
} wui_tk_mtl_frame_slot;

typedef struct wui_tk_mtl_atlas_plane {
    id<MTLTexture> texture;
    uint64_t serial;
    uint32_t req_w;
    uint32_t req_h;
    uint32_t req_fmt;
    uint8_t *pending_buf;
    size_t pending_cap;
    size_t pending_bytes;
    wui_tk_rect2i pending_rect;
    bool pending_full;
    bool dirty;
} wui_tk_mtl_atlas_plane;

/* An external slot holds the caller's texture and optional wait event, both retained here.
 * wait_pending stays set until a frame that samples the texture encodes the event wait. */
typedef struct wui_tk_mtl_image_slot {
    id<MTLTexture> texture;
    id<MTLEvent> wait_event;
    uint64_t wait_event_value;
    uint32_t width;
    uint32_t height;
    uint64_t wait_queued_serial;
    bool live;
    bool external;
    bool wait_pending;
} wui_tk_mtl_image_slot;

/* Scene instances [first_instance, first_instance + instance_count) draw with one set of
 * texture bindings; a scene that samples more distinct images than the slots hold takes several. */
typedef struct wui_tk_mtl_draw_batch {
    uint32_t first_instance;
    uint32_t instance_count;
    id<MTLTexture> textures[WUI_TK_MTL_TEXTURE_ARRAY_COUNT];
} wui_tk_mtl_draw_batch;

typedef struct wui_tk_mtl_retired_image {
    uint64_t retire_after_serial;
    id<MTLTexture> texture;
    id<MTLEvent> event;
} wui_tk_mtl_retired_image;

/* The worker holds this object and the layer independently of the target.
 * The lock protects the result and disconnects the wake before teardown. */
@interface WuiTkMetalDrawableRequest : NSObject {
@public
    os_unfair_lock lock;
    void (*wake)(void *);
    void *userdata;
    bool pending;
    bool ready;
    id<CAMetalDrawable> drawable;
    uint64_t start_ns;
    uint64_t end_ns;
}
@end

@implementation WuiTkMetalDrawableRequest
- (void)dealloc {
    [drawable release];
    [super dealloc];
}
@end

struct wui_tk_gpu_target {
    wui_tk_gpu_context *ctx;
    CAMetalLayer *layer;
    id<CAMetalDrawable> prepared_drawable;
    WuiTkMetalDrawableRequest *drawable_request;
    WuiTkMetalFrameLog *frame_log;
    uint32_t width;
    uint32_t height;
    bool restore_display_sync;
};

struct wui_tk_gpu_context {
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    id<MTLLibrary> shader_lib;
    id<MTLRenderPipelineState> pipeline_rgba8;
    id<MTLRenderPipelineState> pipeline_bgra8;
    id<MTLSamplerState> linear_sampler;
    bool owns_device;
    char description[256];

    uint64_t next_serial;
    uint64_t submitted_serial;
    uint64_t completed_serial;
    uint64_t last_gpu_duration_ns;
    /* Completion handlers raise completed_serial under completion_mutex and broadcast
     * completion_cond, which wui_tk_gpu_wait_serial sleeps on. */
    pthread_mutex_t completion_mutex;
    pthread_cond_t completion_cond;

    wui_tk_mtl_frame_slot slots[WUI_TK_MTL_FRAME_SLOTS];

    wui_tk_slot_pool image_pool;
    wui_tk_mtl_image_slot *image_slots;
    uint32_t image_slots_cap;

    wui_tk_mtl_retired_image *retiring;
    uint32_t retiring_count;
    uint32_t retiring_cap;

    id<MTLTexture> fallback_white;
    id<MTLTexture> fallback_r8;
    id<MTLTexture> fallback_rgba_zero;
    wui_tk_mtl_atlas_plane glyph_atlas;
    wui_tk_mtl_atlas_plane glyph_atlas_rgba;

    id<MTLTexture> offscreen_tex;
    uint32_t offscreen_w;
    uint32_t offscreen_h;

    wui_tk_gpu_image_resolve_fn image_resolve_fn;
    void *image_resolve_user;
    wui_tk_font_session *fonts;

    wui_tk_mtl_draw_batch *scratch_batches;
    uint32_t scratch_batches_cap;
    uint32_t *scratch_waits;
    uint32_t scratch_waits_cap;

    struct wui_tk_mtl_grid_state *grid;
};

static id<MTLBuffer> ensure_shared_buffer(id<MTLDevice> dev, id<MTLBuffer> __strong *buf, size_t bytes) {
    if (bytes < 64u) {
        bytes = 64u;
    }
    if (*buf && (*buf).length >= bytes) {
        return *buf;
    }
    size_t cap = *buf ? (*buf).length : 4096u;
    while (cap < bytes) {
        if (cap > SIZE_MAX / 2u) {
            cap = bytes;
            break;
        }
        cap *= 2u;
    }
    id<MTLBuffer> next = [dev newBufferWithLength:cap options:MTLResourceStorageModeShared];
    if (!next) {
        return nil;
    }
    [*buf release];
    *buf = next;
    return next;
}

static MTLPixelFormat map_mtl_format(uint32_t format, uint32_t *out_bpp) {
    switch ((wui_tk_image_format)format) {
    case WUI_TK_IMAGE_FORMAT_RGBA8:
        *out_bpp = 4u;
        return MTLPixelFormatRGBA8Unorm;
    case WUI_TK_IMAGE_FORMAT_BGRA8:
        *out_bpp = 4u;
        return MTLPixelFormatBGRA8Unorm;
    case WUI_TK_IMAGE_FORMAT_R8:
        *out_bpp = 1u;
        return MTLPixelFormatR8Unorm;
    case WUI_TK_IMAGE_FORMAT_R16F:
        *out_bpp = 2u;
        return MTLPixelFormatR16Float;
    default:
        return MTLPixelFormatInvalid;
    }
}

/* Returns a +1 shader-readable 2D texture. The descriptor is autoreleased and callers may hold no
 * autorelease pool, so it is drained here. */
static id<MTLTexture> new_sampled_texture(
    id<MTLDevice> dev, MTLPixelFormat fmt, uint32_t width, uint32_t height) {
    @autoreleasepool {
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt
                                                                                      width:width
                                                                                     height:height
                                                                                  mipmapped:NO];
        td.usage = MTLTextureUsageShaderRead;
        return [dev newTextureWithDescriptor:td];
    }
}

static id<MTLRenderPipelineState> make_pipeline(id<MTLDevice> dev, id<MTLLibrary> lib,
                                                  MTLPixelFormat fmt) {
    id<MTLFunction> vert = [lib newFunctionWithName:@"scene_vertex"];
    id<MTLFunction> frag = [lib newFunctionWithName:@"scene_fragment"];
    if (!vert || !frag) {
        [vert release];
        [frag release];
        return nil;
    }

    MTLRenderPipelineDescriptor *desc = [[MTLRenderPipelineDescriptor alloc] init];
    desc.vertexFunction = vert;
    desc.fragmentFunction = frag;
    desc.colorAttachments[0].pixelFormat = fmt;
    desc.colorAttachments[0].blendingEnabled = YES;
    desc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne;
    desc.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSource1Color;
    desc.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
    desc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
    desc.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSource1Alpha;
    desc.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;

    NSError *err = nil;
    id<MTLRenderPipelineState> state = [dev newRenderPipelineStateWithDescriptor:desc error:&err];
    [desc release];
    [vert release];
    [frag release];
    (void)err;
    return state;
}

/* The public entry points that create autoreleased objects (descriptors, command buffers,
 * encoders, drawables) wrap a static implementation in their own autorelease pool, so a caller
 * without a pool leaks nothing and a caller with one gets the objects released every frame. */
static wui_tk_gpu_context *mtl_gpu_create(const wui_tk_gpu_desc *desc) {
    wui_tk_gpu_desc cfg = {0};
    if (desc) {
        cfg = *desc;
    }
    if ((cfg.flags & WUI_TK_GPU_FLAG_DISABLE_GPU) != 0u) {
        return NULL;
    }

    wui_tk_gpu_context *ctx = (wui_tk_gpu_context *)calloc(1u, sizeof(*ctx));
    if (!ctx) {
        return NULL;
    }
    ctx->next_serial = 1u;
    pthread_mutex_init(&ctx->completion_mutex, NULL);
    pthread_cond_init(&ctx->completion_cond, NULL);

    if (cfg.metal_device) {
        ctx->device = [(id<MTLDevice>)cfg.metal_device retain];
        ctx->owns_device = false;
    } else {
        ctx->device = MTLCreateSystemDefaultDevice();
        ctx->owns_device = true;
    }
    if (!ctx->device) {
        pthread_cond_destroy(&ctx->completion_cond);
        pthread_mutex_destroy(&ctx->completion_mutex);
        free(ctx);
        return NULL;
    }

    ctx->queue = [ctx->device newCommandQueue];
    if (!ctx->queue) {
        wui_tk_gpu_destroy(ctx);
        return NULL;
    }

    NSError *err = nil;
    ctx->shader_lib = mtl_new_shader_library(ctx->device, &err);
    if (!ctx->shader_lib) {
        (void)err;
        wui_tk_gpu_destroy(ctx);
        return NULL;
    }

    ctx->pipeline_rgba8 = make_pipeline(ctx->device, ctx->shader_lib, MTLPixelFormatRGBA8Unorm);
    ctx->pipeline_bgra8 = make_pipeline(ctx->device, ctx->shader_lib, MTLPixelFormatBGRA8Unorm);
    if (!ctx->pipeline_rgba8 || !ctx->pipeline_bgra8) {
        wui_tk_gpu_destroy(ctx);
        return NULL;
    }

    MTLSamplerDescriptor *sdesc = [[MTLSamplerDescriptor alloc] init];
    sdesc.minFilter = MTLSamplerMinMagFilterLinear;
    sdesc.magFilter = MTLSamplerMinMagFilterLinear;
    sdesc.sAddressMode = MTLSamplerAddressModeClampToEdge;
    sdesc.tAddressMode = MTLSamplerAddressModeClampToEdge;
    ctx->linear_sampler = [ctx->device newSamplerStateWithDescriptor:sdesc];
    [sdesc release];
    if (!ctx->linear_sampler) {
        wui_tk_gpu_destroy(ctx);
        return NULL;
    }

    MTLTextureDescriptor *wtd =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                           width:1u height:1u mipmapped:NO];
    wtd.usage = MTLTextureUsageShaderRead;
    ctx->fallback_white = [ctx->device newTextureWithDescriptor:wtd];
    const uint8_t white_px[4] = { 255u, 255u, 255u, 255u };
    [ctx->fallback_white replaceRegion:MTLRegionMake2D(0u, 0u, 1u, 1u)
                           mipmapLevel:0u withBytes:white_px bytesPerRow:4u];

    MTLTextureDescriptor *rtd =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                                           width:1u height:1u mipmapped:NO];
    rtd.usage = MTLTextureUsageShaderRead;
    ctx->fallback_r8 = [ctx->device newTextureWithDescriptor:rtd];
    const uint8_t zero_r8[1] = { 0u };
    [ctx->fallback_r8 replaceRegion:MTLRegionMake2D(0u, 0u, 1u, 1u)
                        mipmapLevel:0u withBytes:zero_r8 bytesPerRow:1u];

    MTLTextureDescriptor *ztd =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                           width:1u height:1u mipmapped:NO];
    ztd.usage = MTLTextureUsageShaderRead;
    ctx->fallback_rgba_zero = [ctx->device newTextureWithDescriptor:ztd];
    const uint8_t zero_rgba[4] = { 0u, 0u, 0u, 0u };
    [ctx->fallback_rgba_zero replaceRegion:MTLRegionMake2D(0u, 0u, 1u, 1u)
                               mipmapLevel:0u withBytes:zero_rgba bytesPerRow:4u];

    for (uint32_t i = 0u; i < WUI_TK_MTL_FRAME_SLOTS; i++) {
        ctx->slots[i].ready = dispatch_semaphore_create(1);
    }

    if (wui_tk_slot_pool_init(&ctx->image_pool, 32u) != WUI_TK_OK) {
        wui_tk_gpu_destroy(ctx);
        return NULL;
    }

    snprintf(ctx->description, sizeof(ctx->description), "Metal: %s", ctx->device.name.UTF8String);
    return ctx;
}

wui_tk_gpu_context *wui_tk_gpu_create(const wui_tk_gpu_desc *desc) {
    @autoreleasepool {
        return mtl_gpu_create(desc);
    }
}

struct wui_tk_mtl_grid_pipelines {
    id<MTLRenderPipelineState> solid_pipeline[WUI_TK_GPU_BLEND_COUNT];
    id<MTLRenderPipelineState> alpha_premul_pipeline;
    id<MTLRenderPipelineState> fast_glyph_pipeline[WUI_TK_GPU_BLEND_COUNT];
    id<MTLRenderPipelineState> fast_dual_pipeline;
    id<MTLRenderPipelineState> subpx_fast_pipeline;
    id<MTLRenderPipelineState> subpx_rclip_pipeline;
    id<MTLRenderPipelineState> glyph_pipeline[WUI_TK_GPU_BLEND_COUNT];
    id<MTLRenderPipelineState> glyph_rclip_pipeline[WUI_TK_GPU_BLEND_COUNT];
    id<MTLRenderPipelineState> shape_pipeline;
    id<MTLRenderPipelineState> shape_rclip_pipeline;
    id<MTLRenderPipelineState> copy_pipeline;
    bool initialized;
};

struct wui_tk_mtl_grid_state {
    struct wui_tk_gpu_build build;
    struct wui_tk_mtl_grid_pipelines bgra;
    struct wui_tk_mtl_grid_pipelines rgba;
    id<MTLTexture> atlas;
    id<MTLTexture> __strong *images;
    int images_cap;
    id<MTLTexture> *resolved_gpu_textures;
    uint32_t resolved_gpu_textures_cap;
    id<MTLBuffer> grid_instances[WUI_TK_MTL_FRAME_SLOTS];
    id<MTLBuffer> grid_upload[WUI_TK_MTL_FRAME_SLOTS];
    size_t *image_offsets;
};

static void mtl_grid_destroy(wui_tk_gpu_context *ctx);
static void mtl_grid_idle(wui_tk_gpu_context *ctx);
static struct wui_tk_mtl_grid_state *mtl_grid_ensure(wui_tk_gpu_context *ctx);
static const struct wui_tk_mtl_grid_pipelines *mtl_grid_pipelines_for(
    wui_tk_gpu_context *ctx, struct wui_tk_mtl_grid_state *g, MTLPixelFormat fmt);
static void mtl_grid_optimize_and_cull(
    struct wui_tk_gpu_build *b, wui_tk_vec2i size, bool can_fold_clear, float clear_cc[4]);
static bool mtl_resolve_grid_gpu_images(
    wui_tk_gpu_context *ctx, struct wui_tk_mtl_grid_state *g,
    uint64_t serial, uint32_t *io_wait_count);
static bool mtl_prepare_grid_buffers(
    wui_tk_gpu_context *ctx, struct wui_tk_mtl_grid_state *g, uint32_t slot_idx,
    size_t offsets[WUI_TK_GPU_ST_COUNT], size_t *out_up_bytes);
static bool mtl_encode_grid_uploads(
    struct wui_tk_mtl_grid_state *g, id<MTLCommandBuffer> cb, uint32_t slot_idx);
static void mtl_encode_grid_draws(
    wui_tk_gpu_context *ctx, struct wui_tk_mtl_grid_state *g, MTLPixelFormat target_fmt,
    id<MTLRenderCommandEncoder> enc, uint32_t slot_idx,
    const size_t offsets[WUI_TK_GPU_ST_COUNT], wui_tk_vec2i canvas, wui_tk_rect2i paint);

static void mtl_gpu_destroy(wui_tk_gpu_context *ctx) {
    if (ctx->submitted_serial > 0u) {
        (void)wui_tk_gpu_wait_serial(ctx, ctx->submitted_serial, UINT64_MAX);
    }
    /* Wait until every in-flight completion handler finishes signaling slot->ready so
     * no handler still touches ctx, completion_mutex, or a semaphore being released. */
    for (uint32_t i = 0u; i < WUI_TK_MTL_FRAME_SLOTS; i++) {
        if (ctx->slots[i].ready) {
            dispatch_semaphore_wait(ctx->slots[i].ready, DISPATCH_TIME_FOREVER);
            dispatch_semaphore_signal(ctx->slots[i].ready);
        }
    }
    for (uint32_t i = 0u; i < ctx->retiring_count; i++) {
        [ctx->retiring[i].texture release];
        [ctx->retiring[i].event release];
    }
    free(ctx->retiring);

    for (uint32_t i = 0u; i < ctx->image_slots_cap; i++) {
        [ctx->image_slots[i].texture release];
        [ctx->image_slots[i].wait_event release];
    }
    free(ctx->image_slots);
    wui_tk_slot_pool_destroy(&ctx->image_pool);

    for (uint32_t i = 0u; i < WUI_TK_MTL_FRAME_SLOTS; i++) {
        [ctx->slots[i].instances release];
        [ctx->slots[i].transforms release];
        [ctx->slots[i].clips release];
        [ctx->slots[i].atlas_upload release];
        if (ctx->slots[i].ready) {
            dispatch_release(ctx->slots[i].ready);
        }
    }

    [ctx->offscreen_tex release];
    mtl_grid_destroy(ctx);
    [ctx->glyph_atlas.texture release];
    free(ctx->glyph_atlas.pending_buf);
    [ctx->glyph_atlas_rgba.texture release];
    free(ctx->glyph_atlas_rgba.pending_buf);
    [ctx->fallback_white release];
    [ctx->fallback_r8 release];
    [ctx->fallback_rgba_zero release];
    [ctx->linear_sampler release];
    [ctx->pipeline_rgba8 release];
    [ctx->pipeline_bgra8 release];
    [ctx->shader_lib release];
    [ctx->queue release];
    [ctx->device release];

    free(ctx->scratch_batches);
    free(ctx->scratch_waits);
    pthread_cond_destroy(&ctx->completion_cond);
    pthread_mutex_destroy(&ctx->completion_mutex);
    free(ctx);
}

void wui_tk_gpu_destroy(wui_tk_gpu_context *ctx) {
    if (!ctx) {
        return;
    }
    /* Metal autoreleases objects while textures and buffers deallocate. */
    @autoreleasepool {
        mtl_gpu_destroy(ctx);
    }
}

wui_tk_gpu_backend_kind wui_tk_gpu_backend(const wui_tk_gpu_context *ctx) {
    return ctx ? WUI_TK_GPU_BACKEND_METAL : WUI_TK_GPU_BACKEND_NONE;
}

bool wui_tk_gpu_is_software(const wui_tk_gpu_context *ctx) {
    (void)ctx;
    return false;
}

wui_tk_str wui_tk_gpu_description(const wui_tk_gpu_context *ctx) {
    return ctx ? wui_tk_cstr(ctx->description) : wui_tk_str_from(NULL, 0);
}

void *wui_tk_gpu_native_device(const wui_tk_gpu_context *ctx) {
    return ctx ? (void *)ctx->device : NULL;
}

bool wui_tk_gpu_get_native_handles(
    const wui_tk_gpu_context *ctx, wui_tk_gpu_native_handles *out) {
    if (!ctx || !out || !ctx->device) {
        if (out) {
            memset(out, 0, sizeof(*out));
        }
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->backend = (uint32_t)WUI_TK_GPU_BACKEND_METAL;
    out->metal_device = (void *)ctx->device;
    return true;
}

bool wui_tk_gpu_idle(wui_tk_gpu_context *ctx) {
    if (!ctx) {
        return true;
    }
    if (wui_tk_gpu_completed_serial(ctx) < ctx->submitted_serial) {
        return false;
    }
    wui_tk_gpu_collect_retirements(ctx);
    if (!ctx->glyph_atlas.dirty && ctx->glyph_atlas.pending_buf) {
        free(ctx->glyph_atlas.pending_buf);
        ctx->glyph_atlas.pending_buf = NULL;
        ctx->glyph_atlas.pending_cap = 0u;
        ctx->glyph_atlas.pending_bytes = 0u;
    }
    if (!ctx->glyph_atlas_rgba.dirty && ctx->glyph_atlas_rgba.pending_buf) {
        free(ctx->glyph_atlas_rgba.pending_buf);
        ctx->glyph_atlas_rgba.pending_buf = NULL;
        ctx->glyph_atlas_rgba.pending_cap = 0u;
        ctx->glyph_atlas_rgba.pending_bytes = 0u;
    }
    @autoreleasepool {
        for (uint32_t i = 0u; i < WUI_TK_MTL_FRAME_SLOTS; i++) {
            [ctx->slots[i].atlas_upload release];
            ctx->slots[i].atlas_upload = nil;
        }
        mtl_grid_idle(ctx);
    }
    return true;
}

uint64_t wui_tk_gpu_submitted_serial(const wui_tk_gpu_context *ctx) {
    return ctx ? ctx->submitted_serial : 0u;
}

uint64_t wui_tk_gpu_completed_serial(const wui_tk_gpu_context *ctx) {
    return ctx ? __atomic_load_n(&ctx->completed_serial, __ATOMIC_ACQUIRE) : 0u;
}

uint64_t wui_tk_gpu_last_gpu_duration_ns(const wui_tk_gpu_context *ctx) {
    return ctx ? __atomic_load_n(&ctx->last_gpu_duration_ns, __ATOMIC_RELAXED) : 0u;
}

static void mtl_record_gpu_duration(wui_tk_gpu_context *ctx, id<MTLCommandBuffer> buf) {
    if (@available(macOS 10.15, *)) {
        double start = buf.GPUStartTime;
        double end = buf.GPUEndTime;
        if (start > 0.0 && end > start) {
            uint64_t dur_ns = (uint64_t)((end - start) * 1e9);
            __atomic_store_n(&ctx->last_gpu_duration_ns, dur_ns, __ATOMIC_RELAXED);
        }
    }
}

/* Called from command-buffer completion handlers: raises completed_serial to serial and wakes
 * every wui_tk_gpu_wait_serial caller. */
static void mtl_publish_completed(wui_tk_gpu_context *ctx, uint64_t serial) {
    pthread_mutex_lock(&ctx->completion_mutex);
    if (serial > __atomic_load_n(&ctx->completed_serial, __ATOMIC_RELAXED)) {
        __atomic_store_n(&ctx->completed_serial, serial, __ATOMIC_RELEASE);
    }
    pthread_cond_broadcast(&ctx->completion_cond);
    pthread_mutex_unlock(&ctx->completion_mutex);
}

/* Sleeps until a completion reaches serial or timeout_ns passes, like a Vulkan timeline wait:
 * a serial that has not been submitted yet waits for the frame that will carry it instead of
 * returning at once, so a caller polling in a loop does not spin. */
bool wui_tk_gpu_wait_serial(wui_tk_gpu_context *ctx, uint64_t serial, uint64_t timeout_ns) {
    if (!ctx) {
        return false;
    }
    if (serial == 0u || wui_tk_gpu_completed_serial(ctx) >= serial) {
        return true;
    }
    if (timeout_ns == 0u) {
        return false;
    }
    uint64_t start_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    pthread_mutex_lock(&ctx->completion_mutex);
    while (__atomic_load_n(&ctx->completed_serial, __ATOMIC_ACQUIRE) < serial) {
        if (timeout_ns == UINT64_MAX) {
            pthread_cond_wait(&ctx->completion_cond, &ctx->completion_mutex);
            continue;
        }
        uint64_t elapsed_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start_ns;
        if (elapsed_ns >= timeout_ns) {
            break;
        }
        uint64_t left_ns = timeout_ns - elapsed_ns;
        struct timespec left = {
            .tv_sec = (time_t)(left_ns / 1000000000u),
            .tv_nsec = (long)(left_ns % 1000000000u),
        };
        (void)pthread_cond_timedwait_relative_np(&ctx->completion_cond, &ctx->completion_mutex, &left);
    }
    bool done = __atomic_load_n(&ctx->completed_serial, __ATOMIC_ACQUIRE) >= serial;
    pthread_mutex_unlock(&ctx->completion_mutex);
    return done;
}

void wui_tk_gpu_collect_retirements(wui_tk_gpu_context *ctx) {
    if (!ctx || ctx->retiring_count == 0u) {
        return;
    }
    uint64_t completed = wui_tk_gpu_completed_serial(ctx);
    uint32_t w = 0u;
    /* Metal autoreleases objects while a texture deallocates. */
    @autoreleasepool {
        for (uint32_t i = 0u; i < ctx->retiring_count; i++) {
            if (ctx->retiring[i].retire_after_serial <= completed) {
                [ctx->retiring[i].texture release];
                [ctx->retiring[i].event release];
            } else {
                ctx->retiring[w++] = ctx->retiring[i];
            }
        }
    }
    ctx->retiring_count = w;
}

size_t wui_tk_gpu_pending_retirement_count(const wui_tk_gpu_context *ctx) {
    return ctx ? (size_t)ctx->retiring_count : 0u;
}

/* Takes over one reference each to texture and event (either may be nil) and releases them once
 * the frames submitted so far complete. When the retirement queue cannot grow, waits for those
 * frames and releases them at once, as the Vulkan backend does. */
static void retire_mtl_objects(wui_tk_gpu_context *ctx, id<MTLTexture> texture, id<MTLEvent> event) {
    if (!texture && !event) {
        return;
    }
    if (WUI_TK_GROW(ctx->retiring, ctx->retiring_cap, ctx->retiring_count + 1u)) {
        ctx->retiring[ctx->retiring_count++] = (wui_tk_mtl_retired_image){
            .retire_after_serial = ctx->submitted_serial,
            .texture = texture,
            .event = event,
        };
    } else {
        (void)wui_tk_gpu_wait_serial(ctx, ctx->submitted_serial, UINT64_MAX);
        @autoreleasepool {
            [texture release];
            [event release];
        }
    }
}

/* Allocates an image pool slot and grows image_slots to cover it. Returns nil on failure. */
static wui_tk_image_handle alloc_mtl_image_slot(wui_tk_gpu_context *ctx) {
    wui_tk_image_handle sh = wui_tk_slot_pool_alloc(&ctx->image_pool);
    if (wui_tk_image_handle_is_nil(sh)) {
        return sh;
    }
    if (sh.index >= ctx->image_slots_cap) {
        uint32_t old_cap = ctx->image_slots_cap;
        if (!WUI_TK_GROW(ctx->image_slots, ctx->image_slots_cap, sh.index + 1u)) {
            wui_tk_slot_pool_free(&ctx->image_pool, sh);
            return wui_tk_image_handle_nil();
        }
        memset(ctx->image_slots + old_cap, 0,
               (size_t)(ctx->image_slots_cap - old_cap) * sizeof(*ctx->image_slots));
    }
    return sh;
}

static bool mtl_upload_image_pixels(
    id<MTLTexture> tex, const wui_tk_image_desc *desc, uint32_t bpp) {
    if (bpp == 0u || (size_t)desc->width > SIZE_MAX / (size_t)bpp) {
        return false;
    }
    size_t row_bytes = (size_t)desc->width * (size_t)bpp;
    if (desc->height > 0u && row_bytes > SIZE_MAX / (size_t)desc->height) {
        return false;
    }
    size_t total = row_bytes * (size_t)desc->height;
    size_t src_stride = desc->stride_bytes >= row_bytes ? (size_t)desc->stride_bytes : row_bytes;
    bool full_direct = desc->pixels.data != NULL && desc->pixels.len >= row_bytes &&
                       (desc->height <= 1u ||
                        ((size_t)(desc->height - 1u) <= (desc->pixels.len - row_bytes) / src_stride));
    if (full_direct) {
        [tex replaceRegion:MTLRegionMake2D(0u, 0u, desc->width, desc->height)
               mipmapLevel:0u
                 withBytes:desc->pixels.data
               bytesPerRow:src_stride];
        return true;
    }
    uint8_t *copy = (uint8_t *)calloc(1u, total ? total : 1u);
    if (!copy) {
        return false;
    }
    if (desc->pixels.len > 0u && desc->pixels.data != NULL) {
        size_t max_rows = desc->pixels.len / row_bytes;
        if (desc->stride_bytes >= row_bytes && desc->stride_bytes > 0u) {
            max_rows = (desc->pixels.len + (src_stride - row_bytes)) / src_stride;
        }
        uint32_t rows = desc->height;
        if ((size_t)rows > max_rows) {
            rows = (uint32_t)max_rows;
        }
        for (uint32_t y = 0u; y < rows; y++) {
            size_t src_off = (size_t)y * src_stride;
            if (src_off + row_bytes <= desc->pixels.len) {
                memcpy(copy + (size_t)y * row_bytes, desc->pixels.data + src_off, row_bytes);
            }
        }
    }
    [tex replaceRegion:MTLRegionMake2D(0u, 0u, desc->width, desc->height)
           mipmapLevel:0u
             withBytes:copy
           bytesPerRow:row_bytes];
    free(copy);
    return true;
}

wui_tk_image_handle wui_tk_gpu_create_image(
    wui_tk_gpu_context *ctx, const wui_tk_image_desc *desc) {
    if (!ctx || !desc || desc->width == 0u || desc->height == 0u) {
        return wui_tk_image_handle_nil();
    }
    uint32_t bpp = 0u;
    MTLPixelFormat fmt = map_mtl_format(desc->format, &bpp);
    if (fmt == MTLPixelFormatInvalid) {
        return wui_tk_image_handle_nil();
    }
    wui_tk_image_handle sh = alloc_mtl_image_slot(ctx);
    if (wui_tk_image_handle_is_nil(sh)) {
        return wui_tk_image_handle_nil();
    }

    id<MTLTexture> tex = new_sampled_texture(ctx->device, fmt, desc->width, desc->height);
    if (!tex) {
        wui_tk_slot_pool_free(&ctx->image_pool, sh);
        return wui_tk_image_handle_nil();
    }
    if (!mtl_upload_image_pixels(tex, desc, bpp)) {
        [tex release];
        wui_tk_slot_pool_free(&ctx->image_pool, sh);
        return wui_tk_image_handle_nil();
    }

    ctx->image_slots[sh.index] = (wui_tk_mtl_image_slot){
        .texture = tex,
        .width = desc->width,
        .height = desc->height,
        .live = true,
    };
    return sh;
}

wui_tk_status wui_tk_gpu_update_image(
    wui_tk_gpu_context *ctx, wui_tk_image_handle handle, const wui_tk_image_desc *desc) {
    if (!ctx || !desc || desc->width == 0u || desc->height == 0u) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint32_t idx = wui_tk_slot_pool_lookup(&ctx->image_pool, handle);
    if (idx == 0u || idx >= ctx->image_slots_cap || !ctx->image_slots[idx].live ||
        ctx->image_slots[idx].external) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint32_t bpp = 0u;
    MTLPixelFormat fmt = map_mtl_format(desc->format, &bpp);
    if (fmt == MTLPixelFormatInvalid) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    id<MTLTexture> tex = new_sampled_texture(ctx->device, fmt, desc->width, desc->height);
    if (!tex) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (!mtl_upload_image_pixels(tex, desc, bpp)) {
        [tex release];
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    retire_mtl_objects(ctx, ctx->image_slots[idx].texture, nil);
    ctx->image_slots[idx] = (wui_tk_mtl_image_slot){
        .texture = tex,
        .width = desc->width,
        .height = desc->height,
        .live = true,
    };
    return WUI_TK_OK;
}

/* Returns true when a texture of fmt samples as texture2d<float>, which the scene shader needs;
 * depth, stencil, and integer formats do not. The switch only compares values, so enumerators
 * that are newer than the deployment target or deprecated are listed without availability
 * checks. */
static bool mtl_format_samples_as_float(MTLPixelFormat fmt) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Wunguarded-availability"
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
    switch (fmt) {
    case MTLPixelFormatInvalid:
    case MTLPixelFormatR8Uint:
    case MTLPixelFormatR8Sint:
    case MTLPixelFormatR16Uint:
    case MTLPixelFormatR16Sint:
    case MTLPixelFormatRG8Uint:
    case MTLPixelFormatRG8Sint:
    case MTLPixelFormatR32Uint:
    case MTLPixelFormatR32Sint:
    case MTLPixelFormatRG16Uint:
    case MTLPixelFormatRG16Sint:
    case MTLPixelFormatRGBA8Uint:
    case MTLPixelFormatRGBA8Sint:
    case MTLPixelFormatRGB10A2Uint:
    case MTLPixelFormatRG32Uint:
    case MTLPixelFormatRG32Sint:
    case MTLPixelFormatRGBA16Uint:
    case MTLPixelFormatRGBA16Sint:
    case MTLPixelFormatRGBA32Uint:
    case MTLPixelFormatRGBA32Sint:
#if defined(__MAC_27_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_27_0
    case MTLPixelFormatRGB8Uint:
    case MTLPixelFormatRGB8Sint:
    case MTLPixelFormatRGB16Uint:
    case MTLPixelFormatRGB16Sint:
    case MTLPixelFormatRGB32Uint:
    case MTLPixelFormatRGB32Sint:
#endif
    case MTLPixelFormatDepth16Unorm:
    case MTLPixelFormatDepth32Float:
    case MTLPixelFormatStencil8:
    case MTLPixelFormatDepth24Unorm_Stencil8:
    case MTLPixelFormatDepth32Float_Stencil8:
    case MTLPixelFormatX32_Stencil8:
    case MTLPixelFormatX24_Stencil8:
        return false;
    default:
        return true;
    }
#pragma clang diagnostic pop
}

/* The texture comes in image; view, layout, and format belong to Vulkan and must be empty, so a
 * Vulkan descriptor is refused before its VkImage is messaged as an object. */
wui_tk_image_handle wui_tk_gpu_backend_register_external(
    wui_tk_gpu_context *ctx, const wui_tk_external_image_desc *desc) {
    if (!ctx || !desc || !desc->image || desc->view || desc->layout != 0u || desc->format != 0u ||
        desc->width == 0u || desc->height == 0u || desc->flags != 0u || desc->reserved != 0u) {
        return wui_tk_image_handle_nil();
    }
    id<MTLTexture> tex = (id<MTLTexture>)desc->image;
    id<MTLEvent> event = (id<MTLEvent>)desc->wait;
    @autoreleasepool {
        /* Any other object (an MTLBuffer, say) would raise on the first texture property. */
        if (![(id)tex conformsToProtocol:@protocol(MTLTexture)] ||
            (event && ![(id)event conformsToProtocol:@protocol(MTLEvent)])) {
            return wui_tk_image_handle_nil();
        }
        /* MTLSharedEvent reports no device, so only an event naming another device is refused. */
        id<MTLDevice> event_device = event ? event.device : nil;
        if (tex.device != ctx->device || (event_device && event_device != ctx->device)) {
            return wui_tk_image_handle_nil();
        }
        if (tex.textureType != MTLTextureType2D ||
            (tex.usage != MTLTextureUsageUnknown && (tex.usage & MTLTextureUsageShaderRead) == 0u) ||
            !mtl_format_samples_as_float(tex.pixelFormat)) {
            return wui_tk_image_handle_nil();
        }
    }
    wui_tk_image_handle sh = alloc_mtl_image_slot(ctx);
    if (wui_tk_image_handle_is_nil(sh)) {
        return wui_tk_image_handle_nil();
    }
    ctx->image_slots[sh.index] = (wui_tk_mtl_image_slot){
        .texture = [tex retain],
        .wait_event = [event retain],
        .wait_event_value = desc->wait_value,
        .width = desc->width,
        .height = desc->height,
        .live = true,
        .external = true,
        .wait_pending = event != nil,
    };
    return sh;
}

void wui_tk_gpu_retire_image(wui_tk_gpu_context *ctx, wui_tk_image_handle handle) {
    if (!ctx || wui_tk_image_handle_is_nil(handle)) {
        return;
    }
    wui_tk_image_handle sh = handle;
    uint32_t idx = wui_tk_slot_pool_lookup(&ctx->image_pool, sh);
    if (idx > 0u && idx < ctx->image_slots_cap && ctx->image_slots[idx].live) {
        retire_mtl_objects(ctx, ctx->image_slots[idx].texture, ctx->image_slots[idx].wait_event);
        memset(&ctx->image_slots[idx], 0, sizeof(ctx->image_slots[idx]));
    }
    (void)wui_tk_slot_pool_free(&ctx->image_pool, sh);
}

bool wui_tk_gpu_is_image_valid(const wui_tk_gpu_context *ctx, wui_tk_image_handle handle) {
    if (!ctx || wui_tk_image_handle_is_nil(handle)) {
        return false;
    }
    uint32_t idx = wui_tk_slot_pool_lookup(&ctx->image_pool, handle);
    return idx > 0u && idx < ctx->image_slots_cap && ctx->image_slots[idx].live;
}

static MTLPixelFormat mtl_atlas_format(uint32_t format, uint32_t *out_bpp) {
    if (format == WUI_TK_GLYPH_ATLAS_RGBA8) {
        *out_bpp = 4u;
        return MTLPixelFormatRGBA8Unorm;
    }
    if (format == WUI_TK_GLYPH_ATLAS_BGRA8) {
        *out_bpp = 4u;
        return MTLPixelFormatBGRA8Unorm;
    }
    *out_bpp = 1u;
    return MTLPixelFormatR8Unorm;
}

static wui_tk_rect2i mtl_clamp_atlas_rect(wui_tk_rect2i r, uint32_t width, uint32_t height) {
    if (r.width <= 0 || r.height <= 0 || width == 0u || height == 0u) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    int64_t x0 = r.x;
    int64_t y0 = r.y;
    int64_t x1 = (int64_t)r.x + (int64_t)r.width;
    int64_t y1 = (int64_t)r.y + (int64_t)r.height;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)width) x1 = (int64_t)width;
    if (y1 > (int64_t)height) y1 = (int64_t)height;
    if (x1 <= x0 || y1 <= y0) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    return wui_tk_rect2i_make((int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0));
}

static size_t mtl_align_up_16(size_t value) {
    return (value + 15u) & ~(size_t)15u;
}

static wui_tk_status stage_mtl_atlas_plane(
    wui_tk_mtl_atlas_plane *plane,
    uint32_t width, uint32_t height, uint32_t format, uint32_t stride_bytes,
    wui_tk_bytes pixels, uint64_t upload_serial,
    bool has_dirty, wui_tk_rect2i dirty_rect, uint32_t dirty_flags, uint64_t base_serial) {
    if (pixels.len == 0u || !pixels.data) {
        return WUI_TK_OK;
    }
    uint32_t bpp = 1u;
    MTLPixelFormat fmt = mtl_atlas_format(format, &bpp);
    if ((plane->texture != nil || plane->dirty) &&
        plane->serial == upload_serial &&
        plane->req_w == width &&
        plane->req_h == height &&
        plane->req_fmt == format) {
        return WUI_TK_OK;
    }

    size_t full_row_bytes = (size_t)width * (size_t)bpp;
    if (height > 0u && full_row_bytes > SIZE_MAX / (size_t)height) {
        return WUI_TK_ERR_OVERFLOW;
    }

    wui_tk_rect2i full_rect = wui_tk_rect2i_make(0, 0, (int32_t)width, (int32_t)height);
    wui_tk_rect2i clamped = has_dirty ? mtl_clamp_atlas_rect(dirty_rect, width, height)
                                      : wui_tk_rect2i_make(0, 0, 0, 0);
    bool rect_valid = has_dirty &&
                      (dirty_flags & WUI_TK_ATLAS_DIRTY_FULL) == 0u &&
                      clamped.width > 0 && clamped.height > 0;
    bool existing_matches = plane->texture != nil &&
                            plane->texture.width == (NSUInteger)width &&
                            plane->texture.height == (NSUInteger)height &&
                            plane->texture.pixelFormat == fmt;
    bool can_merge_pending = plane->dirty &&
                             plane->req_w == width &&
                             plane->req_h == height &&
                             plane->req_fmt == format;
    bool serial_contiguous = (base_serial == 0u || plane->serial >= base_serial);

    wui_tk_rect2i upload_rect = full_rect;
    bool is_full = true;
    if (can_merge_pending) {
        if (!plane->pending_full && rect_valid && serial_contiguous) {
            upload_rect = wui_tk_rect2i_union(plane->pending_rect, clamped);
            is_full = false;
        }
    } else if (existing_matches && rect_valid && serial_contiguous) {
        upload_rect = clamped;
        is_full = false;
    }

    size_t copy_row_bytes = (size_t)upload_rect.width * (size_t)bpp;
    size_t total = copy_row_bytes * (size_t)upload_rect.height;
    if (total > plane->pending_cap) {
        uint8_t *next = (uint8_t *)realloc(plane->pending_buf, total);
        if (!next) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        plane->pending_buf = next;
        plane->pending_cap = total;
    }

    size_t src_stride = stride_bytes >= full_row_bytes ? (size_t)stride_bytes : full_row_bytes;
    size_t x_byte_off = (size_t)upload_rect.x * (size_t)bpp;
    for (int32_t row = 0; row < upload_rect.height; row++) {
        size_t src_off = (size_t)(upload_rect.y + row) * src_stride + x_byte_off;
        uint8_t *dst_row = plane->pending_buf + (size_t)row * copy_row_bytes;
        if (src_off + copy_row_bytes <= pixels.len) {
            memcpy(dst_row, pixels.data + src_off, copy_row_bytes);
        } else if (src_off < pixels.len) {
            size_t avail = pixels.len - src_off;
            memcpy(dst_row, pixels.data + src_off, avail);
            memset(dst_row + avail, 0, copy_row_bytes - avail);
        } else {
            memset(dst_row, 0, copy_row_bytes);
        }
    }

    plane->pending_bytes = total;
    plane->pending_rect = upload_rect;
    plane->pending_full = is_full;
    plane->req_w = width;
    plane->req_h = height;
    plane->req_fmt = format;
    plane->serial = upload_serial;
    plane->dirty = true;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_gpu_sync_glyph_atlas_dirty(
    wui_tk_gpu_context *ctx,
    const wui_tk_glyph_atlas_view *atlas,
    const wui_tk_gpu_atlas_dirty *dirty) {
    if (!ctx) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!atlas || atlas->width == 0u || atlas->height == 0u) {
        return WUI_TK_OK;
    }

    bool has_dirty = (dirty != NULL);
    wui_tk_status st = stage_mtl_atlas_plane(
        &ctx->glyph_atlas,
        atlas->width, atlas->height, atlas->format, atlas->stride_bytes,
        atlas->pixels, atlas->upload_serial,
        has_dirty,
        has_dirty ? dirty->r8_rect : wui_tk_rect2i_make(0, 0, 0, 0),
        has_dirty ? dirty->r8_flags : (uint32_t)WUI_TK_ATLAS_DIRTY_FULL,
        has_dirty ? dirty->r8_base_serial : 0u);
    if (st != WUI_TK_OK) {
        return st;
    }

    uint64_t rgba_serial = has_dirty ? dirty->rgba8_serial : atlas->upload_serial;
    if (atlas->rgba8_pixels.len > 0u && atlas->rgba8_pixels.data) {
        uint32_t rgba_fmt = atlas->rgba8_format != 0u
            ? atlas->rgba8_format
            : (uint32_t)WUI_TK_GLYPH_ATLAS_RGBA8;
        st = stage_mtl_atlas_plane(
            &ctx->glyph_atlas_rgba,
            atlas->width, atlas->height, rgba_fmt, atlas->rgba8_stride_bytes,
            atlas->rgba8_pixels, rgba_serial,
            has_dirty,
            has_dirty ? dirty->rgba8_rect : wui_tk_rect2i_make(0, 0, 0, 0),
            has_dirty ? dirty->rgba8_flags : (uint32_t)WUI_TK_ATLAS_DIRTY_FULL,
            has_dirty ? dirty->rgba8_base_serial : 0u);
    } else if (atlas->format != WUI_TK_GLYPH_ATLAS_R8 &&
               atlas->pixels.len > 0u && atlas->pixels.data) {
        st = stage_mtl_atlas_plane(
            &ctx->glyph_atlas_rgba,
            atlas->width, atlas->height, atlas->format, atlas->stride_bytes,
            atlas->pixels, rgba_serial,
            has_dirty,
            has_dirty ? dirty->rgba8_rect : wui_tk_rect2i_make(0, 0, 0, 0),
            has_dirty ? dirty->rgba8_flags : (uint32_t)WUI_TK_ATLAS_DIRTY_FULL,
            has_dirty ? dirty->rgba8_base_serial : 0u);
    } else {
        /* Retire any prior RGBA8 texture when the atlas resets back to R8-only storage. */
        if (ctx->glyph_atlas_rgba.texture != nil) {
            retire_mtl_objects(ctx, ctx->glyph_atlas_rgba.texture, nil);
            ctx->glyph_atlas_rgba.texture = nil;
        }
        ctx->glyph_atlas_rgba.dirty = false;
        ctx->glyph_atlas_rgba.pending_bytes = 0u;
        ctx->glyph_atlas_rgba.serial = 0u;
    }
    return st;
}

wui_tk_status wui_tk_gpu_sync_glyph_atlas(
    wui_tk_gpu_context *ctx, const wui_tk_glyph_atlas_view *atlas) {
    return wui_tk_gpu_sync_glyph_atlas_dirty(ctx, atlas, NULL);
}

void wui_tk_gpu_set_image_resolver(
    wui_tk_gpu_context *ctx, wui_tk_gpu_image_resolve_fn fn, void *user) {
    if (!ctx) {
        return;
    }
    ctx->image_resolve_fn = fn;
    ctx->image_resolve_user = user;
}

void wui_tk_gpu_set_font_session(
    wui_tk_gpu_context *ctx, wui_tk_font_session *fonts) {
    if (!ctx) {
        return;
    }
    ctx->fonts = fonts;
}

wui_tk_gpu_target *wui_tk_gpu_target_create(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_target_desc *desc) {
    if (!ctx || !desc || !desc->metal_layer) {
        return NULL;
    }
    wui_tk_gpu_target *target = (wui_tk_gpu_target *)calloc(1u, sizeof(*target));
    if (!target) {
        return NULL;
    }
    target->ctx = ctx;
    target->layer = [(CAMetalLayer *)desc->metal_layer retain];
    target->width = desc->width;
    target->height = desc->height;
    @autoreleasepool {
        target->layer.device = ctx->device;
        target->layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        target->layer.framebufferOnly = NO;
        if (desc->width > 0u && desc->height > 0u) {
            CGSize want = CGSizeMake((CGFloat)desc->width, (CGFloat)desc->height);
            if (!CGSizeEqualToSize(target->layer.drawableSize, want)) {
                target->layer.drawableSize = want;
            }
        }
        if (desc->allow_tearing && target->layer.displaySyncEnabled) {
            target->layer.displaySyncEnabled = NO;
            target->restore_display_sync = true;
        }
    }
    return target;
}

bool wui_tk_metal_target_prepare(
    wui_tk_gpu_target *target, void (*wake)(void *), void *userdata,
    wui_tk_metal_drawable_result *result) {
    WuiTkMetalDrawableRequest *request = target->drawable_request;
    if (!request) {
        request = [[WuiTkMetalDrawableRequest alloc] init];
        if (!request) {
            *result = (wui_tk_metal_drawable_result){ .status = WUI_TK_ERR_OUT_OF_MEMORY };
            return true;
        }
        request->lock = OS_UNFAIR_LOCK_INIT;
        request->wake = wake;
        request->userdata = userdata;
        target->drawable_request = request;
    }

    os_unfair_lock_lock(&request->lock);
    if (request->ready) {
        id<CAMetalDrawable> drawable = request->drawable;
        target->prepared_drawable = drawable;
        request->drawable = nil;
        request->ready = false;
        request->pending = false;
        *result = (wui_tk_metal_drawable_result){
            .start_ns = request->start_ns,
            .end_ns = request->end_ns,
        };
        os_unfair_lock_unlock(&request->lock);
        @autoreleasepool {
            id<MTLTexture> texture = drawable.texture;
            result->status = texture ? WUI_TK_OK : WUI_TK_ERR_IO;
            result->width = (uint32_t)texture.width;
            result->height = (uint32_t)texture.height;
        }
        return true;
    }
    bool start = !request->pending;
    request->pending = true;
    os_unfair_lock_unlock(&request->lock);

    if (start) {
        CAMetalLayer *layer = target->layer;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
            @autoreleasepool {
                uint64_t begin = wui_tk_time_now_ns();
                id<CAMetalDrawable> drawable = [[layer nextDrawable] retain];
                uint64_t end = wui_tk_time_now_ns();

                os_unfair_lock_lock(&request->lock);
                if (request->wake) {
                    request->drawable = drawable;
                    request->start_ns = begin;
                    request->end_ns = end;
                    request->ready = true;
                    request->wake(request->userdata);
                    drawable = nil;
                }
                os_unfair_lock_unlock(&request->lock);
                [drawable release];
            }
        });
    }
    return false;
}

void *wui_tk_metal_target_prepared_drawable(const wui_tk_gpu_target *target) {
    return (__bridge void *)target->prepared_drawable;
}

void wui_tk_metal_target_cancel(wui_tk_gpu_target *target) {
    [target->prepared_drawable release];
    target->prepared_drawable = nil;
}

bool wui_tk_metal_target_open_frame_log(wui_tk_gpu_target *target, const char *path) {
    @autoreleasepool {
        if (!target->frame_log) {
            target->frame_log = [[WuiTkMetalFrameLog alloc] initWithPath:path];
        }
        return target->frame_log != nil;
    }
}

void wui_tk_metal_target_log_frame(
    wui_tk_gpu_target *target, wui_tk_metal_frame_timing timing,
    const char *result, wui_tk_status status) {
    timing.display_sync = target->layer.displaySyncEnabled;
    [target->frame_log recordFrame:timing result:result status:status];
}

void wui_tk_gpu_target_destroy(wui_tk_gpu_target *target) {
    if (!target) {
        return;
    }
    @autoreleasepool {
        wui_tk_metal_target_cancel(target);
        WuiTkMetalDrawableRequest *request = target->drawable_request;
        if (request) {
            os_unfair_lock_lock(&request->lock);
            request->wake = NULL;
            request->userdata = NULL;
            os_unfair_lock_unlock(&request->lock);
            [request release];
        }
        [target->frame_log close];
        [target->frame_log release];
        if (target->restore_display_sync) {
            target->layer.displaySyncEnabled = YES;
        }
        [target->layer release];
    }
    free(target);
}

wui_tk_status wui_tk_gpu_target_resize(
    wui_tk_gpu_target *target, uint32_t width, uint32_t height) {
    if (!target) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    target->width = width;
    target->height = height;
    @autoreleasepool {
        target->layer.drawableSize = CGSizeMake((CGFloat)width, (CGFloat)height);
    }
    return WUI_TK_OK;
}

/* Starts draw batch *count at first_instance with every slot on the white fallback and only slot 0
 * reserved. Returns NULL when the batch list cannot grow. */
static wui_tk_mtl_draw_batch *begin_draw_batch(
    wui_tk_gpu_context *ctx, uint32_t *count, uint32_t first_instance, bool *slot_locked) {
    if (!WUI_TK_GROW(ctx->scratch_batches, ctx->scratch_batches_cap, *count + 1u)) {
        return NULL;
    }
    wui_tk_mtl_draw_batch *batch = &ctx->scratch_batches[(*count)++];
    batch->first_instance = first_instance;
    batch->instance_count = 0u;
    for (uint32_t i = 0u; i < WUI_TK_MTL_TEXTURE_ARRAY_COUNT; i++) {
        batch->textures[i] = ctx->fallback_white;
        slot_locked[i] = false;
    }
    slot_locked[0] = true;
    return batch;
}

/* Returns the slot of batch that tex can take: pref when it is free or already holds tex, as the
 * Vulkan resolver does, otherwise the first such slot in [1, 31], or 0 when every slot holds
 * another texture. */
static uint8_t find_texture_slot(
    const wui_tk_mtl_draw_batch *batch, const bool *slot_locked, uint8_t pref, id<MTLTexture> tex) {
    if (!slot_locked[pref] || batch->textures[pref] == tex) {
        return pref;
    }
    for (uint8_t s = 1u; s < WUI_TK_MTL_TEXTURE_ARRAY_COUNT; s++) {
        if (!slot_locked[s] || batch->textures[s] == tex) {
            return s;
        }
    }
    return 0u;
}

/* Points every textured instance that names an image index at a slot of its draw batch. When
 * every slot of the batch holds another texture, the batch ends before the instance and a new
 * one starts there, so draw order is kept and a scene may sample any number of images. External
 * images with a pending event wait are listed once each in scratch_waits. A stale or unknown
 * handle, and an instance with image index 0, draw the white fallback in slot 0. Returns false
 * when scratch storage cannot grow. */
static bool resolve_scene_textures(
    wui_tk_gpu_context *ctx, const wui_tk_instance *src_insts, wui_tk_instance *dst_insts,
    uint32_t inst_count, bool may_have_textured, uint64_t serial,
    uint32_t *out_batch_count, uint32_t *out_wait_count) {
    bool slot_locked[WUI_TK_MTL_TEXTURE_ARRAY_COUNT];
    uint32_t batch_count = 0u;
    uint32_t wait_count = 0u;
    wui_tk_mtl_draw_batch *batch = begin_draw_batch(ctx, &batch_count, 0u, slot_locked);
    if (!batch) {
        return false;
    }
    if (!may_have_textured) {
        batch->instance_count = inst_count;
        *out_batch_count = batch_count;
        *out_wait_count = 0u;
        return true;
    }
    for (uint32_t i = 0u; i < inst_count; i++) {
        const wui_tk_instance *inst = &src_insts[i];
        if (!wui_tk_instance_is_textured(inst) || inst->anim_duration_ms != 0u) {
            continue;
        }
        uint32_t idx = 0u;
        uint8_t resolved = 0u;
        if (inst->anim_start_ms != 0u) {
            wui_tk_image_handle image = wui_tk_instance_image(inst);
            if (ctx->image_resolve_fn) {
                image = ctx->image_resolve_fn(ctx->image_resolve_user, image);
            }
            idx = wui_tk_slot_pool_lookup(
                &ctx->image_pool, image);
            /* The generation check keeps a retired handle from sampling a newer image that
             * reuses its index; such a handle samples the white fallback in slot 0. */
            if (idx >= ctx->image_slots_cap || !ctx->image_slots[idx].live ||
                ctx->image_slots[idx].texture == nil) {
                idx = 0u;
            }
        }
        if (idx != 0u) {
            wui_tk_mtl_image_slot *img = &ctx->image_slots[idx];
            uint8_t pref = (uint8_t)(WUI_TK_TEX_SLOT_FIRST_DYNAMIC +
                                     ((idx - 1u) % (WUI_TK_TEX_SLOT_COUNT - WUI_TK_TEX_SLOT_FIRST_DYNAMIC)));
            resolved = find_texture_slot(batch, slot_locked, pref, img->texture);
            if (resolved == 0u) {
                batch->instance_count = i - batch->first_instance;
                batch = begin_draw_batch(ctx, &batch_count, i, slot_locked);
                if (!batch) {
                    return false;
                }
                resolved = pref;
            }
            slot_locked[resolved] = true;
            batch->textures[resolved] = img->texture;
            if (img->wait_pending && img->wait_queued_serial != serial) {
                if (!WUI_TK_GROW(ctx->scratch_waits, ctx->scratch_waits_cap, wait_count + 1u)) {
                    return false;
                }
                ctx->scratch_waits[wait_count++] = idx;
                img->wait_queued_serial = serial;
            }
        }
        dst_insts[i].easing_and_texture = wui_tk_pack_easing_and_texture(
            wui_tk_unpack_easing(inst->easing_and_texture), resolved);
    }
    batch->instance_count = inst_count - batch->first_instance;
    *out_batch_count = batch_count;
    *out_wait_count = wait_count;
    return true;
}

static bool prepare_mtl_atlas_uploads(
    wui_tk_gpu_context *ctx, wui_tk_mtl_frame_slot *slot,
    size_t *out_r8_off, size_t *out_rgba_off, bool *out_any) {
    *out_r8_off = 0u;
    *out_rgba_off = 0u;
    *out_any = false;

    wui_tk_mtl_atlas_plane *planes[2] = { &ctx->glyph_atlas, &ctx->glyph_atlas_rgba };
    size_t offsets[2] = { 0u, 0u };
    size_t total = 0u;
    for (uint32_t i = 0u; i < 2u; i++) {
        wui_tk_mtl_atlas_plane *p = planes[i];
        if (!p->dirty || !p->pending_buf || p->pending_bytes == 0u) {
            p->dirty = false;
            continue;
        }
        total = mtl_align_up_16(total);
        offsets[i] = total;
        if (p->pending_bytes > SIZE_MAX - total) {
            return false;
        }
        total += p->pending_bytes;
    }
    if (total == 0u) {
        return true;
    }

    for (uint32_t i = 0u; i < 2u; i++) {
        wui_tk_mtl_atlas_plane *p = planes[i];
        if (!p->dirty) {
            continue;
        }
        uint32_t bpp = 1u;
        MTLPixelFormat fmt = mtl_atlas_format(p->req_fmt, &bpp);
        if (!p->texture ||
            p->texture.width != (NSUInteger)p->req_w ||
            p->texture.height != (NSUInteger)p->req_h ||
            p->texture.pixelFormat != fmt) {
            id<MTLTexture> tex = new_sampled_texture(ctx->device, fmt, p->req_w, p->req_h);
            if (!tex) {
                return false;
            }
            retire_mtl_objects(ctx, p->texture, nil);
            p->texture = tex;
        }
    }

    id<MTLBuffer> up = ensure_shared_buffer(ctx->device, &slot->atlas_upload, total);
    if (!up) {
        return false;
    }
    uint8_t *dst = (uint8_t *)up.contents;
    for (uint32_t i = 0u; i < 2u; i++) {
        wui_tk_mtl_atlas_plane *p = planes[i];
        if (p->dirty) {
            memcpy(dst + offsets[i], p->pending_buf, p->pending_bytes);
        }
    }
    *out_r8_off = offsets[0];
    *out_rgba_off = offsets[1];
    *out_any = true;
    return true;
}

static void encode_mtl_atlas_uploads(
    wui_tk_gpu_context *ctx, wui_tk_mtl_frame_slot *slot, id<MTLCommandBuffer> cb,
    size_t r8_off, size_t rgba_off) {
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    if (!blit) {
        return;
    }
    wui_tk_mtl_atlas_plane *planes[2] = { &ctx->glyph_atlas, &ctx->glyph_atlas_rgba };
    size_t offsets[2] = { r8_off, rgba_off };
    for (uint32_t i = 0u; i < 2u; i++) {
        wui_tk_mtl_atlas_plane *p = planes[i];
        if (!p->dirty || !p->texture) {
            continue;
        }
        uint32_t bpp = 1u;
        (void)mtl_atlas_format(p->req_fmt, &bpp);
        NSUInteger rw = (NSUInteger)p->pending_rect.width;
        NSUInteger rh = (NSUInteger)p->pending_rect.height;
        NSUInteger row_bytes = rw * (NSUInteger)bpp;
        [blit copyFromBuffer:slot->atlas_upload
                sourceOffset:offsets[i]
           sourceBytesPerRow:row_bytes
         sourceBytesPerImage:row_bytes * rh
                  sourceSize:MTLSizeMake(rw, rh, 1u)
                   toTexture:p->texture
            destinationSlice:0u
            destinationLevel:0u
           destinationOrigin:MTLOriginMake((NSUInteger)p->pending_rect.x,
                                           (NSUInteger)p->pending_rect.y, 0u)];
        if (p->pending_cap > 65536u) {
            free(p->pending_buf);
            p->pending_buf = NULL;
            p->pending_cap = 0u;
        }
        p->pending_bytes = 0u;
        p->pending_full = false;
        p->dirty = false;
    }
    [blit endEncoding];
}

struct frame_log_submission {
    WuiTkMetalFrameLog *log;
    wui_tk_metal_frame_timing *timing;
};

static void mtl_commit(id<MTLCommandBuffer> cb, id<CAMetalDrawable> drawable,
                       bool transaction, const struct frame_log_submission *trace) {
    if (drawable && !transaction) {
        [cb presentDrawable:drawable];
        wui_tk_session_submission_begin();
    }
    if (trace) {
        trace->timing->commit_ns = wui_tk_time_now_ns();
    }
    [cb commit];
    /* Transactional drawables are presented explicitly after scheduling. */
    if (drawable && transaction) {
        [cb waitUntilScheduled];
        wui_tk_session_submission_begin();
        [drawable present];
    }
}

static wui_tk_status render_into_texture(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene, id<MTLTexture> target_tex,
    id<MTLRenderPipelineState> pipe, uint32_t width, uint32_t height,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms,
    id<CAMetalDrawable> drawable, bool wait_completion, const struct frame_log_submission *trace) {
    uint64_t serial = ctx->next_serial++;
    uint32_t slot_idx = (uint32_t)(serial % WUI_TK_MTL_FRAME_SLOTS);
    wui_tk_mtl_frame_slot *slot = &ctx->slots[slot_idx];
    uint64_t wait_start = trace ? wui_tk_time_now_ns() : 0u;
    dispatch_semaphore_wait(slot->ready, DISPATCH_TIME_FOREVER);
    if (trace) {
        trace->timing->slot_wait_ns = wui_tk_time_now_ns() - wait_start;
    }
    if (slot->atlas_upload && slot->atlas_upload.length > 65536u) {
        [slot->atlas_upload release];
        slot->atlas_upload = nil;
    }
    wui_tk_gpu_collect_retirements(ctx);

    size_t atlas_r8_off = 0u;
    size_t atlas_rgba_off = 0u;
    bool has_atlas_uploads = false;
    if (!prepare_mtl_atlas_uploads(ctx, slot, &atlas_r8_off, &atlas_rgba_off, &has_atlas_uploads)) {
        dispatch_semaphore_signal(slot->ready);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t inst_count = scene->instance_count;
    bool has_px = wui_tk_scene_has_pixel_ops(scene);
    uint32_t xform_count = scene->xform_count > 0u ? scene->xform_count : 1u;

    id<MTLBuffer> inst_buf = nil;
    id<MTLBuffer> tf_buf = nil;
    id<MTLBuffer> clip_buf = nil;
    uint32_t batch_count = 0u;
    uint32_t wait_count = 0u;

    if (inst_count > 0u) {
        size_t inst_bytes = (size_t)inst_count * sizeof(wui_tk_instance);
        inst_buf = ensure_shared_buffer(ctx->device, &slot->instances, inst_bytes);
        if (!inst_buf) {
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        memcpy(inst_buf.contents, scene->instances, inst_bytes);
        bool may_have_textured =
            (scene->scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) == 0u ||
            scene->textured_instance_count > 0u;
        if (!resolve_scene_textures(
                ctx, scene->instances, (wui_tk_instance *)inst_buf.contents,
                inst_count, may_have_textured, serial, &batch_count, &wait_count)) {
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }

        wui_tk_xform identity_xf = wui_tk_xform_identity();
        const wui_tk_xform *src_xforms = scene->xform_count > 0u ? scene->xforms : &identity_xf;
        uint32_t tf_slots = xform_count > 256u ? xform_count : 256u;
        size_t tf_bytes = (size_t)tf_slots * sizeof(wui_tk_mtl_transform_gpu);
        tf_buf = ensure_shared_buffer(ctx->device, &slot->transforms, tf_bytes);
        if (!tf_buf) {
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        wui_tk_mtl_transform_gpu *dst_tf = (wui_tk_mtl_transform_gpu *)tf_buf.contents;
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
            dst_tf[i] = (wui_tk_mtl_transform_gpu){
                .mat = { xf.xx, xf.xy, xf.yx, xf.yy },
                .extra = { xf.dx, xf.dy, wui_tk_xform_opacity(xf), min_scale },
            };
        }
        const wui_tk_mtl_transform_gpu id_gpu = {
            .mat = { 0.0f, 0.0f, 0.0f, 0.0f },
            .extra = { 0.0f, 0.0f, 1.0f, 1.0f },
        };
        for (uint32_t i = xform_count; i < tf_slots; i++) {
            dst_tf[i] = id_gpu;
        }

        uint32_t clip_count = scene->clip_count > 0u ? scene->clip_count : 1u;
        uint32_t clip_slots = clip_count > 256u ? clip_count : 256u;
        size_t clip_bytes = (size_t)clip_slots * sizeof(wui_tk_clip_rect);
        clip_buf = ensure_shared_buffer(ctx->device, &slot->clips, clip_bytes);
        if (!clip_buf) {
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        wui_tk_clip_rect *dst_clips = (wui_tk_clip_rect *)clip_buf.contents;
        const wui_tk_clip_rect full = { 0.0f, 0.0f, 32768.0f, 32768.0f };
        if (scene->clip_count > 0u) {
            memcpy(dst_clips, scene->clips, (size_t)clip_count * sizeof(wui_tk_clip_rect));
        } else {
            dst_clips[0] = full;
        }
        for (uint32_t i = clip_count; i < clip_slots; i++) {
            dst_clips[i] = full;
        }
    }

    float safe_dpr = (isfinite(dpr) && dpr > 0.0f) ? dpr : 1.0f;
    float clear_cc[4] = {
        (float)clear.r / 255.0f, (float)clear.g / 255.0f,
        (float)clear.b / 255.0f, (float)clear.a / 255.0f
    };
    struct wui_tk_mtl_grid_state *g = NULL;
    size_t px_offsets[WUI_TK_GPU_ST_COUNT];
    size_t px_up_bytes = 0u;
    if (has_px) {
        if (width > (uint32_t)INT32_MAX || height > (uint32_t)INT32_MAX) {
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_ERR_OVERFLOW;
        }
        g = mtl_grid_ensure(ctx);
        if (!g) {
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        double clamped_dpr = safe_dpr > 1024.0f ? 1024.0 : (double)safe_dpr;
        uint32_t scale_120 = (uint32_t)floor(clamped_dpr * 120.0 + 0.5);
        if (scale_120 == 0u) {
            scale_120 = 120u;
        }
        wui_tk_grid_font ui_font = { .scale_120 = scale_120 };
        wui_tk_vec2i canvas_px = wui_tk_vec2i_make((int32_t)width, (int32_t)height);
        if (!wui_tk_gpu_build_scene(
                &g->build, scene, ctx->fonts, &ui_font, canvas_px)) {
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_ERR_VALIDATION;
        }
        mtl_grid_optimize_and_cull(&g->build, canvas_px, inst_count == 0u, clear_cc);
        if (!mtl_prepare_grid_buffers(ctx, g, slot_idx, px_offsets, &px_up_bytes) ||
            !mtl_resolve_grid_gpu_images(ctx, g, serial, &wait_count)) {
            wui_tk_gpu_build_abort(&g->build);
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }

    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = target_tex;
    rp.colorAttachments[0].loadAction = MTLLoadActionClear;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(
        (double)clear_cc[0], (double)clear_cc[1],
        (double)clear_cc[2], (double)clear_cc[3]);

    id<MTLCommandBuffer> cb = [ctx->queue commandBuffer];
    if (!cb) {
        if (has_px) {
            wui_tk_gpu_build_abort(&g->build);
        }
        dispatch_semaphore_signal(slot->ready);
        return WUI_TK_ERR_IO;
    }
    if (has_px && px_up_bytes > 0u) {
        if (!mtl_encode_grid_uploads(g, cb, slot_idx)) {
            wui_tk_gpu_build_abort(&g->build);
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_ERR_IO;
        }
    }
    if (has_atlas_uploads) {
        encode_mtl_atlas_uploads(ctx, slot, cb, atlas_r8_off, atlas_rgba_off);
    }
    for (uint32_t w = 0u; w < wait_count; w++) {
        wui_tk_mtl_image_slot *img = &ctx->image_slots[ctx->scratch_waits[w]];
        [cb encodeWaitForEvent:img->wait_event value:img->wait_event_value];
    }
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
    if (inst_count > 0u) {
        float logical_w = (float)width / safe_dpr;
        float logical_h = (float)height / safe_dpr;
        wui_tk_push_constants push = {
            .inv_viewport_width = logical_w > 0.0f ? (1.0f / logical_w) : 0.0f,
            .inv_viewport_height = logical_h > 0.0f ? (1.0f / logical_h) : 0.0f,
            .device_pixel_ratio = safe_dpr,
            .frame_time_ms = frame_time_ms,
        };
        [enc setRenderPipelineState:pipe];
        [enc setViewport:(MTLViewport){ 0.0, 0.0, (double)width, (double)height, 0.0, 1.0 }];
        [enc setVertexBuffer:inst_buf offset:0u atIndex:0u];
        [enc setVertexBuffer:tf_buf offset:0u atIndex:1u];
        [enc setVertexBytes:&push length:sizeof(push) atIndex:2u];
        [enc setFragmentBuffer:clip_buf offset:0u atIndex:0u];
        [enc setFragmentBytes:&push length:sizeof(push) atIndex:3u];
        [enc setFragmentTexture:(ctx->glyph_atlas.texture ? ctx->glyph_atlas.texture : ctx->fallback_r8) atIndex:0u];
        [enc setFragmentTexture:(ctx->glyph_atlas_rgba.texture ? ctx->glyph_atlas_rgba.texture : ctx->fallback_rgba_zero) atIndex:33u];
        [enc setFragmentSamplerState:ctx->linear_sampler atIndex:0u];
        /* [[instance_id]] includes the base instance, so each batch reads its own instances. */
        for (uint32_t b = 0u; b < batch_count; b++) {
            const wui_tk_mtl_draw_batch *batch = &ctx->scratch_batches[b];
            if (batch->instance_count == 0u) {
                continue;
            }
            [enc setFragmentTextures:batch->textures
                           withRange:NSMakeRange(1u, WUI_TK_MTL_TEXTURE_ARRAY_COUNT)];
            [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0u vertexCount:4u
                  instanceCount:batch->instance_count baseInstance:batch->first_instance];
        }
    }
    if (has_px) {
        wui_tk_vec2i canvas = wui_tk_vec2i_make((int32_t)width, (int32_t)height);
        wui_tk_rect2i paint = wui_tk_rect2i_make(0, 0, (int32_t)width, (int32_t)height);
        [enc setViewport:(MTLViewport){ 0.0, 0.0, (double)width, (double)height, 0.0, 1.0 }];
        mtl_encode_grid_draws(ctx, g, target_tex.pixelFormat, enc, slot_idx, px_offsets, canvas, paint);
    }
    [enc endEncoding];

    dispatch_semaphore_t ready_sem = slot->ready;
    [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
        mtl_record_gpu_duration(ctx, done);
        mtl_publish_completed(ctx, serial);
        dispatch_semaphore_signal(ready_sem);
    }];

    if (trace) {
        [trace->log watchFrame:trace->timing->frame command:cb drawable:drawable];
    }
    mtl_commit(cb, drawable, false, trace);
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    for (uint32_t w = 0u; w < wait_count; w++) {
        ctx->image_slots[ctx->scratch_waits[w]].wait_pending = false;
    }
    if (has_px) {
        wui_tk_gpu_build_commit(&g->build);
    }
    if (wait_completion) {
        [cb waitUntilCompleted];
    }
    return WUI_TK_OK;
}

static wui_tk_status mtl_target_present(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms, wui_tk_metal_frame_timing *timing) {
    if (!target || !target->ctx || !scene || !wui_tk_scene_is_valid(scene)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    id<CAMetalDrawable> drawable = target->prepared_drawable;
    if (drawable) {
        [drawable autorelease];
        target->prepared_drawable = nil;
    } else {
        drawable = [target->layer nextDrawable];
    }
    if (!drawable || !drawable.texture) {
        return WUI_TK_ERR_IO;
    }
    uint32_t w = (uint32_t)drawable.texture.width;
    uint32_t h = (uint32_t)drawable.texture.height;
    struct frame_log_submission trace = { target->frame_log, timing };
    return render_into_texture(
        target->ctx, scene, drawable.texture, target->ctx->pipeline_bgra8,
        w, h, dpr, clear, frame_time_ms, drawable, false, timing ? &trace : NULL);
}

wui_tk_status wui_tk_gpu_target_present(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms) {
    return wui_tk_metal_target_present_frame(target, scene, dpr, clear, frame_time_ms, NULL);
}

wui_tk_status wui_tk_metal_target_present_frame(
    wui_tk_gpu_target *target, const wui_tk_scene *scene, float dpr,
    wui_tk_color clear, uint32_t frame_time_ms, wui_tk_metal_frame_timing *timing) {
    @autoreleasepool {
        return mtl_target_present(target, scene, dpr, clear, frame_time_ms, timing);
    }
}

static wui_tk_status mtl_target_capture(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms,
    uint8_t *out_rgba8, size_t out_bytes,
    uint32_t *out_width, uint32_t *out_height) {
    if (out_width) *out_width = 0u;
    if (out_height) *out_height = 0u;
    if (!target || !target->ctx || !scene || !out_rgba8 || !wui_tk_scene_is_valid(scene)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    id<CAMetalDrawable> drawable = target->prepared_drawable;
    if (drawable) {
        [drawable autorelease];
        target->prepared_drawable = nil;
    } else {
        drawable = [target->layer nextDrawable];
    }
    if (!drawable || !drawable.texture) {
        return WUI_TK_ERR_IO;
    }
    uint32_t w = (uint32_t)drawable.texture.width;
    uint32_t h = (uint32_t)drawable.texture.height;
    size_t required = (size_t)w * (size_t)h * 4u;
    if (out_bytes < required) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_status st = render_into_texture(
        target->ctx, scene, drawable.texture, target->ctx->pipeline_bgra8,
        w, h, dpr, clear, frame_time_ms, drawable, true, NULL);
    if (st != WUI_TK_OK) {
        return st;
    }
    [drawable.texture getBytes:out_rgba8
                   bytesPerRow:(NSUInteger)w * 4u
                    fromRegion:MTLRegionMake2D(0u, 0u, w, h)
                   mipmapLevel:0u];
    size_t px_count = (size_t)w * (size_t)h;
    size_t p = 0u;
#if defined(__aarch64__)
    static const uint8_t swz_idx[16] = {
        2u, 1u, 0u, 3u,   6u, 5u, 4u, 7u,
        10u, 9u, 8u, 11u, 14u, 13u, 12u, 15u,
    };
    const uint8x16_t idx = vld1q_u8(swz_idx);
    for (; p + 16u <= px_count; p += 16u) {
        uint8_t *q = out_rgba8 + p * 4u;
        uint8x16_t v0 = vqtbl1q_u8(vld1q_u8(q + 0u), idx);
        uint8x16_t v1 = vqtbl1q_u8(vld1q_u8(q + 16u), idx);
        uint8x16_t v2 = vqtbl1q_u8(vld1q_u8(q + 32u), idx);
        uint8x16_t v3 = vqtbl1q_u8(vld1q_u8(q + 48u), idx);
        vst1q_u8(q + 0u, v0);
        vst1q_u8(q + 16u, v1);
        vst1q_u8(q + 32u, v2);
        vst1q_u8(q + 48u, v3);
    }
    for (; p + 4u <= px_count; p += 4u) {
        uint8_t *q = out_rgba8 + p * 4u;
        vst1q_u8(q, vqtbl1q_u8(vld1q_u8(q), idx));
    }
#endif
    for (; p < px_count; p++) {
        uint8_t b = out_rgba8[p * 4u + 0u];
        out_rgba8[p * 4u + 0u] = out_rgba8[p * 4u + 2u];
        out_rgba8[p * 4u + 2u] = b;
    }
    if (out_width) *out_width = w;
    if (out_height) *out_height = h;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_gpu_target_capture(
    wui_tk_gpu_target *target, const wui_tk_scene *scene,
    float dpr, wui_tk_color clear, uint32_t frame_time_ms,
    uint8_t *out_rgba8, size_t out_bytes,
    uint32_t *out_width, uint32_t *out_height) {
    @autoreleasepool {
        return mtl_target_capture(
            target, scene, dpr, clear, frame_time_ms, out_rgba8, out_bytes, out_width, out_height);
    }
}

static wui_tk_status mtl_render_offscreen_at(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint32_t frame_time_ms, uint8_t *out_rgba8, size_t out_bytes) {
    if (!ctx || !scene || width == 0u || height == 0u || !out_rgba8) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if ((uint64_t)width * (uint64_t)height > (uint64_t)(SIZE_MAX / 4u)) {
        return WUI_TK_ERR_OVERFLOW;
    }
    size_t required = (size_t)width * (size_t)height * 4u;
    if (out_bytes < required || !wui_tk_scene_is_valid(scene)) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    if (!ctx->offscreen_tex || ctx->offscreen_w != width || ctx->offscreen_h != height) {
        MTLTextureDescriptor *td =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                               width:width
                                                              height:height
                                                           mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        td.storageMode = MTLStorageModeShared;
        id<MTLTexture> tex = [ctx->device newTextureWithDescriptor:td];
        if (!tex) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        [ctx->offscreen_tex release];
        ctx->offscreen_tex = tex;
        ctx->offscreen_w = width;
        ctx->offscreen_h = height;
    }

    wui_tk_status st = render_into_texture(
        ctx, scene, ctx->offscreen_tex, ctx->pipeline_rgba8,
        width, height, dpr, clear, frame_time_ms, nil, true, NULL);
    if (st != WUI_TK_OK) {
        return st;
    }
    [ctx->offscreen_tex getBytes:out_rgba8
                     bytesPerRow:(NSUInteger)width * 4u
                      fromRegion:MTLRegionMake2D(0u, 0u, width, height)
                     mipmapLevel:0u];
    return WUI_TK_OK;
}

wui_tk_status wui_tk_gpu_render_offscreen_at(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint32_t frame_time_ms, uint8_t *out_rgba8, size_t out_bytes) {
    @autoreleasepool {
        return mtl_render_offscreen_at(
            ctx, scene, width, height, dpr, clear, frame_time_ms, out_rgba8, out_bytes);
    }
}

wui_tk_status wui_tk_gpu_render_offscreen(
    wui_tk_gpu_context *ctx, const wui_tk_scene *scene,
    uint32_t width, uint32_t height, float dpr, wui_tk_color clear,
    uint8_t *out_rgba8, size_t out_bytes) {
    return wui_tk_gpu_render_offscreen_at(
        ctx, scene, width, height, dpr, clear, 0u, out_rgba8, out_bytes);
}

void wui_tk_gpu_target_extent(
    const wui_tk_gpu_target *target, uint32_t *out_width, uint32_t *out_height) {
    if (out_width) {
        *out_width = target ? target->width : 0u;
    }
    if (out_height) {
        *out_height = target ? target->height : 0u;
    }
}

bool wui_tk_gpu_surface_supports_mailbox(const wui_tk_gpu_context *ctx, void *vk_surface) {
    (void)ctx;
    (void)vk_surface;
    return false;
}

struct grid_uniforms {
    simd_float2 ndc_scale;
};

static inline struct grid_uniforms mtl_grid_uniforms(wui_tk_vec2i canvas) {
    return (struct grid_uniforms){
        .ndc_scale = simd_make_float2(2.0f / (float)canvas.x, -2.0f / (float)canvas.y)
    };
}

#ifdef WUI_TK_ENABLE_CELL_GRID
struct wui_tk_mtl_grid_surface {
    id<MTLTexture> pixels;
    wui_tk_vec2i pixels_size;
    id<MTLTexture> retained;
    const wui_tk_font_session *retained_fonts;
    uint64_t retained_font_epoch;
    wui_tk_grid_font retained_font;
    uint32_t retained_base;
    bool retained_valid;
};
#endif

static id<MTLTexture> mtl_make_texture(id<MTLDevice> device, wui_tk_vec2i size) {
    if (size.x <= 0 || size.y <= 0) {
        return nil;
    }
    MTLTextureDescriptor *desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                     width:(NSUInteger)size.x
                                    height:(NSUInteger)size.y
                                 mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead;
    desc.storageMode = MTLStorageModePrivate;
    return [device newTextureWithDescriptor:desc];
}

static bool mtl_ensure_texture(
    id<MTLDevice> device, id<MTLTexture> __strong *tex, wui_tk_vec2i size) {
    if (*tex && (*tex).width == (NSUInteger)size.x && (*tex).height == (NSUInteger)size.y) {
        return true;
    }
    [*tex release];
    *tex = mtl_make_texture(device, size);
    return *tex != nil;
}

static id<MTLRenderPipelineState> mtl_make_grid_pipeline(
    id<MTLDevice> device, id<MTLLibrary> lib, MTLPixelFormat pixel_fmt,
    NSString *vname, NSString *fname, int blend, bool dual_src) {
    MTLRenderPipelineDescriptor *pd = [[MTLRenderPipelineDescriptor alloc] init];
    MTLRenderPipelineColorAttachmentDescriptor *color = pd.colorAttachments[0];
    color.pixelFormat = pixel_fmt;
    color.writeMask = MTLColorWriteMaskAll;
    if (dual_src) {
        color.blendingEnabled = YES;
        color.sourceRGBBlendFactor = MTLBlendFactorOne;
        color.destinationRGBBlendFactor = MTLBlendFactorOneMinusSource1Color;
        color.rgbBlendOperation = MTLBlendOperationAdd;
        color.sourceAlphaBlendFactor = MTLBlendFactorOne;
        color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSource1Alpha;
        color.alphaBlendOperation = MTLBlendOperationAdd;
    } else if (blend == -2) {
        /* Rounded-clip BLEND_NONE blends src.rgb over dst using rclip_cov in alpha. */
        color.blendingEnabled = YES;
        color.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
        color.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        color.sourceAlphaBlendFactor = MTLBlendFactorOne;
        color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    } else {
        color.blendingEnabled = (blend >= 0 && blend != WUI_TK_GPU_BLEND_NONE);
        color.sourceRGBBlendFactor = MTLBlendFactorOne;
        color.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        color.sourceAlphaBlendFactor = MTLBlendFactorOne;
        color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        if (blend == WUI_TK_GPU_BLEND_ADDITIVE) {
            color.destinationRGBBlendFactor = MTLBlendFactorOne;
            color.destinationAlphaBlendFactor = MTLBlendFactorOne;
        } else if (blend == WUI_TK_GPU_BLEND_MULTIPLY) {
            color.sourceRGBBlendFactor = MTLBlendFactorDestinationColor;
            color.destinationRGBBlendFactor = MTLBlendFactorZero;
        }
    }
    id<MTLFunction> vfn = [lib newFunctionWithName:vname];
    id<MTLFunction> ffn = [lib newFunctionWithName:fname];
    pd.vertexFunction = vfn;
    pd.fragmentFunction = ffn;
    NSError *err = nil;
    id<MTLRenderPipelineState> p = (vfn && ffn)
        ? [device newRenderPipelineStateWithDescriptor:pd error:&err]
        : nil;
    [vfn release];
    [ffn release];
    [pd release];
    return p;
}

static bool mtl_init_grid_pipelines(
    id<MTLDevice> device, id<MTLLibrary> lib, MTLPixelFormat fmt,
    struct wui_tk_mtl_grid_pipelines *out) {
    if (out->initialized) {
        return true;
    }
    bool ok = true;
    for (int i = 0; i < WUI_TK_GPU_BLEND_COUNT; i++) {
        out->solid_pipeline[i] = mtl_make_grid_pipeline(
            device, lib, fmt, @"grid_solid_vertex", @"grid_solid_fragment", i, false);
        out->fast_glyph_pipeline[i] = mtl_make_grid_pipeline(
            device, lib, fmt, @"grid_fast_vertex", @"grid_fast_fragment", i, false);
        out->glyph_pipeline[i] = mtl_make_grid_pipeline(
            device, lib, fmt, @"grid_glyph_vertex", @"grid_glyph_fragment", i, false);
        out->glyph_rclip_pipeline[i] = mtl_make_grid_pipeline(
            device, lib, fmt, @"grid_glyph_vertex", @"grid_glyph_rclip_fragment",
            (i == WUI_TK_GPU_BLEND_NONE) ? -2 : i, false);
        ok = ok && out->solid_pipeline[i] && out->fast_glyph_pipeline[i] &&
             out->glyph_pipeline[i] && out->glyph_rclip_pipeline[i];
    }
    out->alpha_premul_pipeline = mtl_make_grid_pipeline(
        device, lib, fmt, @"grid_alpha_vertex", @"grid_alpha_fragment",
        WUI_TK_GPU_BLEND_PREMUL, false);
    out->fast_dual_pipeline = mtl_make_grid_pipeline(
        device, lib, fmt, @"grid_fast_vertex", @"grid_fast_dual_fragment",
        WUI_TK_GPU_BLEND_PREMUL, true);
    out->subpx_fast_pipeline = mtl_make_grid_pipeline(
        device, lib, fmt, @"grid_alpha_vertex", @"grid_subpx_fast_fragment",
        WUI_TK_GPU_BLEND_PREMUL, true);
    out->subpx_rclip_pipeline = mtl_make_grid_pipeline(
        device, lib, fmt, @"grid_alpha_vertex", @"grid_subpx_rclip_fragment",
        WUI_TK_GPU_BLEND_PREMUL, true);
    out->shape_pipeline = mtl_make_grid_pipeline(
        device, lib, fmt, @"grid_shape_vertex", @"grid_shape_fragment",
        WUI_TK_GPU_BLEND_PREMUL, false);
    out->shape_rclip_pipeline = mtl_make_grid_pipeline(
        device, lib, fmt, @"grid_shape_vertex", @"grid_shape_rclip_fragment",
        WUI_TK_GPU_BLEND_PREMUL, false);
    out->copy_pipeline = mtl_make_grid_pipeline(
        device, lib, fmt, @"grid_alpha_vertex", @"grid_copy_fragment", -1, false);
    ok = ok && out->alpha_premul_pipeline && out->fast_dual_pipeline &&
         out->subpx_fast_pipeline && out->subpx_rclip_pipeline &&
         out->shape_pipeline && out->shape_rclip_pipeline && out->copy_pipeline;
    out->initialized = ok;
    return ok;
}

static void mtl_release_grid_pipelines(struct wui_tk_mtl_grid_pipelines *p) {
    for (int i = 0; i < WUI_TK_GPU_BLEND_COUNT; i++) {
        [p->solid_pipeline[i] release];
        p->solid_pipeline[i] = nil;
        [p->fast_glyph_pipeline[i] release];
        p->fast_glyph_pipeline[i] = nil;
        [p->glyph_pipeline[i] release];
        p->glyph_pipeline[i] = nil;
        [p->glyph_rclip_pipeline[i] release];
        p->glyph_rclip_pipeline[i] = nil;
    }
    [p->alpha_premul_pipeline release];
    p->alpha_premul_pipeline = nil;
    [p->fast_dual_pipeline release];
    p->fast_dual_pipeline = nil;
    [p->subpx_fast_pipeline release];
    p->subpx_fast_pipeline = nil;
    [p->subpx_rclip_pipeline release];
    p->subpx_rclip_pipeline = nil;
    [p->shape_pipeline release];
    p->shape_pipeline = nil;
    [p->shape_rclip_pipeline release];
    p->shape_rclip_pipeline = nil;
    [p->copy_pipeline release];
    p->copy_pipeline = nil;
    p->initialized = false;
}

static const struct wui_tk_mtl_grid_pipelines *mtl_grid_pipelines_for(
    wui_tk_gpu_context *ctx, struct wui_tk_mtl_grid_state *g, MTLPixelFormat fmt) {
    struct wui_tk_mtl_grid_pipelines *ps =
        (fmt == MTLPixelFormatRGBA8Unorm) ? &g->rgba : &g->bgra;
    if (!ps->initialized) {
        if (!mtl_init_grid_pipelines(ctx->device, ctx->shader_lib, fmt, ps)) {
            return NULL;
        }
    }
    return ps;
}

static struct wui_tk_mtl_grid_state *mtl_grid_ensure(wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->device || !ctx->queue) {
        return NULL;
    }
    if (ctx->grid) {
        return ctx->grid;
    }
    struct wui_tk_mtl_grid_state *g =
        (struct wui_tk_mtl_grid_state *)calloc(1u, sizeof(*g));
    if (!g) {
        return NULL;
    }
    if (!wui_tk_gpu_build_init(&g->build)) {
        wui_tk_gpu_build_release(&g->build);
        free(g);
        return NULL;
    }
    g->build.cache_shape_masks = true;
    id<MTLLibrary> lib = ctx->shader_lib;
    if (!lib) {
        NSError *err = nil;
        lib = mtl_new_shader_library(ctx->device, &err);
        if (!lib) {
            (void)err;
            wui_tk_gpu_build_release(&g->build);
            free(g);
            return NULL;
        }
        ctx->shader_lib = lib;
    }
    /* Compile live BGRA8 pipelines eagerly; RGBA8 offscreen pipelines init lazily. */
    bool ok = mtl_init_grid_pipelines(ctx->device, lib, MTLPixelFormatBGRA8Unorm, &g->bgra);
    ok = ok && mtl_ensure_texture(ctx->device, &g->atlas,
                                  wui_tk_vec2i_make(g->build.atlas.size, g->build.atlas.size));
    ctx->grid = g;
    if (!ok) {
        mtl_grid_destroy(ctx);
        return NULL;
    }
    return g;
}

static void mtl_grid_idle(wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->grid) {
        return;
    }
    struct wui_tk_mtl_grid_state *g = ctx->grid;
    for (uint32_t i = 0u; i < WUI_TK_MTL_FRAME_SLOTS; i++) {
        [g->grid_upload[i] release];
        g->grid_upload[i] = nil;
    }
}

static void mtl_grid_destroy(wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->grid) {
        return;
    }
    struct wui_tk_mtl_grid_state *g = ctx->grid;
    for (uint32_t i = 0u; i < WUI_TK_MTL_FRAME_SLOTS; i++) {
        [g->grid_instances[i] release];
        [g->grid_upload[i] release];
    }
    for (int i = 0; i < g->images_cap; i++) {
        [g->images[i] release];
    }
    free(g->images);
    free(g->image_offsets);
    free(g->resolved_gpu_textures);
    [g->atlas release];
    mtl_release_grid_pipelines(&g->bgra);
    mtl_release_grid_pipelines(&g->rgba);
    wui_tk_gpu_build_release(&g->build);
    free(g);
    ctx->grid = NULL;
}

static bool mtl_resolve_grid_gpu_images(
    wui_tk_gpu_context *ctx, struct wui_tk_mtl_grid_state *g,
    uint64_t serial, uint32_t *io_wait_count) {
    int count = g->build.n_gpu_images;
    if (count <= 0) {
        return true;
    }
    uint32_t need = (uint32_t)count;
    if (need > g->resolved_gpu_textures_cap) {
        id<MTLTexture> *arr = (id<MTLTexture> *)realloc(
            (void *)g->resolved_gpu_textures, (size_t)need * sizeof(*arr));
        if (!arr) {
            return false;
        }
        g->resolved_gpu_textures = arr;
        g->resolved_gpu_textures_cap = need;
    }
    for (uint32_t k = 0u; k < need; k++) {
        wui_tk_image_handle handle = g->build.gpu_images[k];
        if (ctx->image_resolve_fn) {
            handle = ctx->image_resolve_fn(ctx->image_resolve_user, handle);
        }
        uint32_t idx = wui_tk_slot_pool_lookup(
            &ctx->image_pool, handle);
        if (idx == 0u || idx >= ctx->image_slots_cap ||
            !ctx->image_slots[idx].live || ctx->image_slots[idx].texture == nil) {
            g->resolved_gpu_textures[k] = ctx->fallback_white;
            continue;
        }
        wui_tk_mtl_image_slot *img = &ctx->image_slots[idx];
        g->resolved_gpu_textures[k] = img->texture;
        if (img->wait_pending && img->wait_queued_serial != serial) {
            if (!WUI_TK_GROW(ctx->scratch_waits, ctx->scratch_waits_cap, *io_wait_count + 1u)) {
                return false;
            }
            ctx->scratch_waits[(*io_wait_count)++] = idx;
            img->wait_queued_serial = serial;
        }
    }
    return true;
}

static bool mtl_prepare_grid_buffers(
    wui_tk_gpu_context *ctx, struct wui_tk_mtl_grid_state *g, uint32_t slot_idx,
    size_t offsets[WUI_TK_GPU_ST_COUNT], size_t *out_up_bytes) {
    const struct wui_tk_gpu_build *b = &g->build;
    size_t inst_bytes = wui_tk_gpu_build_instance_layout(b, offsets);
    if (!mtl_ensure_texture(ctx->device, &g->atlas,
                            wui_tk_vec2i_make(b->atlas.size, b->atlas.size))) {
        return false;
    }
    if (b->n_images > g->images_cap) {
        id<MTLTexture> __strong *imgs = (id<MTLTexture> __strong *)realloc(
            (void *)g->images, (size_t)b->n_images * sizeof(*imgs));
        size_t *offs = (size_t *)realloc(g->image_offsets, (size_t)b->n_images * sizeof(*offs));
        if (!imgs || !offs) {
            if (imgs) g->images = imgs;
            if (offs) g->image_offsets = offs;
            return false;
        }
        memset((void *)(imgs + g->images_cap), 0,
               (size_t)(b->n_images - g->images_cap) * sizeof(*imgs));
        g->images = imgs;
        g->image_offsets = offs;
        g->images_cap = b->n_images;
    }
    for (int i = 0; i < b->n_images; i++) {
        if (b->images[i].frame == b->frame &&
            !mtl_ensure_texture(ctx->device, &g->images[i], b->images[i].size)) {
            return false;
        }
    }
    g->grid_instances[slot_idx] =
        ensure_shared_buffer(ctx->device, &g->grid_instances[slot_idx], inst_bytes);
    if (!g->grid_instances[slot_idx]) {
        return false;
    }
    wui_tk_gpu_build_copy_instances(b, offsets, g->grid_instances[slot_idx].contents);

    size_t up_bytes = b->atlas.stage_used;
    for (int i = 0; i < b->n_images; i++) {
        if (wui_tk_gpu_image_needs_upload(b, i)) {
            g->image_offsets[i] = up_bytes;
            up_bytes += (size_t)b->images[i].size.x * (size_t)b->images[i].size.y * 4u;
        }
    }
    if (up_bytes > 0u) {
        g->grid_upload[slot_idx] =
            ensure_shared_buffer(ctx->device, &g->grid_upload[slot_idx], up_bytes);
        if (!g->grid_upload[slot_idx]) {
            return false;
        }
        uint8_t *dst = (uint8_t *)g->grid_upload[slot_idx].contents;
        if (b->atlas.stage_used) {
            memcpy(dst, b->atlas.stage, b->atlas.stage_used);
        }
        for (int i = 0; i < b->n_images; i++) {
            if (wui_tk_gpu_image_needs_upload(b, i)) {
                memcpy(dst + g->image_offsets[i], b->images[i].pixels,
                       (size_t)b->images[i].size.x * (size_t)b->images[i].size.y * 4u);
            }
        }
    }
    *out_up_bytes = up_bytes;
    return true;
}

static bool mtl_encode_grid_uploads(
    struct wui_tk_mtl_grid_state *g, id<MTLCommandBuffer> cb, uint32_t slot_idx) {
    const struct wui_tk_gpu_build *b = &g->build;
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    if (!blit) {
        return false;
    }
    for (uint32_t i = 0u; i < b->atlas.n_uploads; i++) {
        const struct wui_tk_gpu_upload *u = &b->atlas.uploads[i];
        [blit copyFromBuffer:g->grid_upload[slot_idx]
                sourceOffset:u->offset
           sourceBytesPerRow:(NSUInteger)u->w * 4u
         sourceBytesPerImage:(NSUInteger)u->w * (NSUInteger)u->h * 4u
                  sourceSize:MTLSizeMake(u->w, u->h, 1u)
                   toTexture:g->atlas
            destinationSlice:0u
            destinationLevel:0u
           destinationOrigin:MTLOriginMake(u->x, u->y, 0u)];
    }
    for (int i = 0; i < b->n_images; i++) {
        if (!wui_tk_gpu_image_needs_upload(b, i)) {
            continue;
        }
        NSUInteger iw = (NSUInteger)b->images[i].size.x;
        NSUInteger ih = (NSUInteger)b->images[i].size.y;
        [blit copyFromBuffer:g->grid_upload[slot_idx]
                sourceOffset:g->image_offsets[i]
           sourceBytesPerRow:iw * 4u
         sourceBytesPerImage:iw * ih * 4u
                  sourceSize:MTLSizeMake(iw, ih, 1u)
                   toTexture:g->images[i]
            destinationSlice:0u
            destinationLevel:0u
           destinationOrigin:MTLOriginMake(0u, 0u, 0u)];
    }
    [blit endEncoding];
    return true;
}

struct grid_frag_uniforms {
    uint32_t channel;
    uint32_t rclip_count;
    uint32_t pad0;
    uint32_t pad1;
    float rclip0_rect[4];
    float rclip0_radii[4];
    float rclip1_rect[4];
    float rclip1_radii[4];
};

static inline bool mtl_cmd_can_dual_coalesce(
    const struct wui_tk_gpu_build *b, const struct wui_tk_gpu_cmd *c) {
    if (c->stream != WUI_TK_GPU_ST_UI || c->image != 0 || c->rclip >= 0 ||
        (c->mode_mask & WUI_TK_GPU_CMD_MODE_COMPLEX) != 0u) {
        return false;
    }
    if (c->kind == WUI_TK_GPU_CMD_SUBPX) {
        return true;
    }
    if (c->kind == WUI_TK_GPU_CMD_GLYPH) {
        uint32_t blend = wui_tk_gpu_stream_blend(
            b, (enum wui_tk_gpu_stream_id)c->stream, c->start);
        return blend == WUI_TK_GPU_BLEND_PREMUL;
    }
    return false;
}

static void mtl_encode_grid_draws(
    wui_tk_gpu_context *ctx, struct wui_tk_mtl_grid_state *g, MTLPixelFormat target_fmt,
    id<MTLRenderCommandEncoder> enc, uint32_t slot_idx,
    const size_t offsets[WUI_TK_GPU_ST_COUNT], wui_tk_vec2i canvas, wui_tk_rect2i paint) {
    const struct wui_tk_gpu_build *b = &g->build;
    if (b->n_cmds == 0u) {
        return;
    }
    const struct wui_tk_mtl_grid_pipelines *pipes = mtl_grid_pipelines_for(ctx, g, target_fmt);
    if (!pipes) {
        return;
    }
    struct grid_uniforms u = mtl_grid_uniforms(canvas);
    [enc setVertexBytes:&u length:sizeof(u) atIndex:1u];
    [enc setFragmentTexture:g->atlas atIndex:0u];

    /* Deduplicate redundant Metal encoder state transitions across commands.
     * Sentinels force the first emitted draw to bind every slot because the
     * caller may have drawn a scene pass or partial clear on the same encoder. */
    bool has_scissor = false;
    wui_tk_rect2i cur_scissor = {0};
    id<MTLTexture> cur_tex1 = nil;
    id<MTLRenderPipelineState> cur_pipe = nil;
    int cur_stream = -1;
    int16_t cur_rclip = -2;
    struct grid_frag_uniforms fu = {0};

    for (uint32_t i = 0u; i < b->n_cmds; i++) {
        const struct wui_tk_gpu_cmd *c = &b->cmds[i];
        wui_tk_rect2i sc = wui_tk_rect2i_intersect(c->scissor, paint);
        if (!c->count || wui_tk_rect2i_is_empty(sc)) {
            continue;
        }
        if (!has_scissor || !wui_tk_rect2i_eq(cur_scissor, sc)) {
            [enc setScissorRect:(MTLScissorRect){
                (NSUInteger)sc.x, (NSUInteger)sc.y, (NSUInteger)sc.width, (NSUInteger)sc.height }];
            cur_scissor = sc;
            has_scissor = true;
        }
        if ((int)c->stream != cur_stream) {
            if (cur_stream < 0) {
                [enc setVertexBuffer:g->grid_instances[slot_idx] offset:offsets[c->stream] atIndex:0u];
            } else {
                [enc setVertexBufferOffset:offsets[c->stream] atIndex:0u];
            }
            cur_stream = (int)c->stream;
        }

        /* Coalesce consecutive contiguous GLYPH(premul, fast) + SUBPX commands on ST_UI
         * into a single 1-pass dual-source draw call so interleaved LCD text & UI avoid
         * thousands of draw splits. */
        if (i + 1u < b->n_cmds && mtl_cmd_can_dual_coalesce(b, c)) {
            bool any_subpx = (c->kind == WUI_TK_GPU_CMD_SUBPX);
            uint32_t run_end = i;
            uint32_t total_count = c->count;
            uint32_t expect_start = c->start + c->count;
            while (run_end + 1u < b->n_cmds) {
                const struct wui_tk_gpu_cmd *nx = &b->cmds[run_end + 1u];
                if (!nx->count) {
                    run_end++;
                    continue;
                }
                wui_tk_rect2i nx_sc = wui_tk_rect2i_intersect(nx->scissor, paint);
                if (nx->start != expect_start || !wui_tk_rect2i_eq(nx_sc, sc) ||
                    !mtl_cmd_can_dual_coalesce(b, nx)) {
                    break;
                }
                if (nx->kind == WUI_TK_GPU_CMD_SUBPX) {
                    any_subpx = true;
                }
                total_count += nx->count;
                expect_start += nx->count;
                run_end++;
            }
            if (any_subpx && run_end > i) {
                if (pipes->fast_dual_pipeline != cur_pipe) {
                    [enc setRenderPipelineState:pipes->fast_dual_pipeline];
                    cur_pipe = pipes->fast_dual_pipeline;
                }
                [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip
                        vertexStart:0u
                        vertexCount:4u
                      instanceCount:total_count
                       baseInstance:c->start];
                i = run_end;
                continue;
            }
        }

        int16_t eff_rclip = (c->rclip >= 0 && c->rclip < b->n_rclips) ? c->rclip : -1;
        uint32_t blend = wui_tk_gpu_stream_blend(
            b, (enum wui_tk_gpu_stream_id)c->stream, c->start);
        if (blend >= WUI_TK_GPU_BLEND_COUNT) {
            blend = WUI_TK_GPU_BLEND_PREMUL;
        }

        id<MTLRenderPipelineState> pipe;
        bool needs_tex1 = false;
        if (c->kind == WUI_TK_GPU_CMD_SHAPE) {
            pipe = (eff_rclip >= 0) ? pipes->shape_rclip_pipeline : pipes->shape_pipeline;
        } else if (c->kind == WUI_TK_GPU_CMD_SUBPX) {
            pipe = (eff_rclip >= 0) ? pipes->subpx_rclip_pipeline : pipes->subpx_fast_pipeline;
        } else if (eff_rclip >= 0) {
            pipe = pipes->glyph_rclip_pipeline[blend];
            needs_tex1 = true;
        } else if (c->image != 0 || (c->mode_mask & WUI_TK_GPU_CMD_MODE_COMPLEX) != 0u) {
            pipe = pipes->glyph_pipeline[blend];
            needs_tex1 = true;
        } else if (c->mode_mask != 0u &&
                   (c->mode_mask & ~(uint16_t)(WUI_TK_GPU_CMD_MODE_SOLID | WUI_TK_GPU_CMD_MODE_ALPHA_LT1)) == 0u) {
            uint32_t solid_blend =
                (blend == WUI_TK_GPU_BLEND_PREMUL && (c->mode_mask & WUI_TK_GPU_CMD_MODE_ALPHA_LT1) == 0u)
                    ? WUI_TK_GPU_BLEND_NONE : blend;
            pipe = pipes->solid_pipeline[solid_blend];
        } else if (c->mode_mask == WUI_TK_GPU_CMD_MODE_ALPHA && blend == WUI_TK_GPU_BLEND_PREMUL) {
            pipe = pipes->alpha_premul_pipeline;
        } else {
            pipe = pipes->fast_glyph_pipeline[blend];
        }

        if (needs_tex1) {
            id<MTLTexture> tex1;
            if (c->image > 0) {
                tex1 = g->images[c->image - 1];
            } else if (c->image < 0) {
                tex1 = g->resolved_gpu_textures[(-c->image) - 1];
            } else {
                tex1 = g->atlas;
            }
            if (tex1 != cur_tex1) {
                [enc setFragmentTexture:tex1 atIndex:1u];
                cur_tex1 = tex1;
            }
        }
        if (eff_rclip >= 0 && eff_rclip != cur_rclip) {
            memset(&fu, 0, sizeof(fu));
            const struct wui_tk_gpu_rclip *rc = &b->rclips[eff_rclip];
            fu.rclip_count = rc->count;
            memcpy(fu.rclip0_rect, rc->rect[0], sizeof(fu.rclip0_rect));
            memcpy(fu.rclip0_radii, rc->radii[0], sizeof(fu.rclip0_radii));
            if (rc->count > 1u) {
                memcpy(fu.rclip1_rect, rc->rect[1], sizeof(fu.rclip1_rect));
                memcpy(fu.rclip1_radii, rc->radii[1], sizeof(fu.rclip1_radii));
            }
            [enc setFragmentBytes:&fu length:sizeof(fu) atIndex:0u];
            cur_rclip = eff_rclip;
        }
        if (pipe != cur_pipe) {
            [enc setRenderPipelineState:pipe];
            cur_pipe = pipe;
        }
        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip
                vertexStart:0u
                vertexCount:4u
              instanceCount:c->count
               baseInstance:c->start];
    }
}

static bool mtl_rect_covers(wui_tk_rect2i a, wui_tk_rect2i b) {
    return a.x <= b.x && a.y <= b.y &&
        (int64_t)a.x + a.width >= (int64_t)b.x + b.width &&
        (int64_t)a.y + a.height >= (int64_t)b.y + b.height;
}

static void mtl_covered_add(wui_tk_rect2i *covered, unsigned *n_io, unsigned cap, wui_tk_rect2i op) {
    unsigned n = *n_io;
    for (unsigned j = 0u; j < n; j++) {
        if (mtl_rect_covers(covered[j], op)) {
            return;
        }
    }
    /* Repeatedly absorb adjacent/overlapping horizontal & vertical neighbors so
     * split panes + dividers + sidebars + bars coalesce into full occluders. */
    bool merged_any = false;
    bool changed = true;
    while (changed) {
        changed = false;
        for (unsigned j = 0u; j < n; j++) {
            wui_tk_rect2i c = covered[j];
            if (mtl_rect_covers(op, c)) {
                covered[j] = covered[--n];
                merged_any = true;
                changed = true;
                break;
            }
            bool same_y = (c.y == op.y && c.height == op.height &&
                           (int64_t)op.x <= (int64_t)c.x + c.width &&
                           (int64_t)c.x <= (int64_t)op.x + op.width);
            bool same_x = (c.x == op.x && c.width == op.width &&
                           (int64_t)op.y <= (int64_t)c.y + c.height &&
                           (int64_t)c.y <= (int64_t)op.y + op.height);
            if (same_y || same_x) {
                op = wui_tk_rect2i_union(op, c);
                covered[j] = covered[--n];
                merged_any = true;
                changed = true;
                break;
            }
        }
    }
    int64_t area = (int64_t)op.width * op.height;
    if (!merged_any && area < 4096) {
        *n_io = n;
        return;
    }
    if (n < cap) {
        covered[n++] = op;
    } else {
        unsigned smallest = 0u;
        int64_t smallest_area = (int64_t)covered[0].width * covered[0].height;
        for (unsigned j = 1u; j < n; j++) {
            int64_t a = (int64_t)covered[j].width * covered[j].height;
            if (a < smallest_area) {
                smallest_area = a;
                smallest = j;
            }
        }
        if (area > smallest_area) {
            covered[smallest] = op;
        }
    }
    *n_io = n;
}

static inline bool mtl_frect_overlaps(const float a[4], const float b[4]) {
    return a[0] < b[2] && a[2] > b[0] && a[1] < b[3] && a[3] > b[1];
}

static inline bool mtl_frect_contains(const float outer[4], const float inner[4]) {
    return outer[0] <= inner[0] && outer[1] <= inner[1] &&
           outer[2] >= inner[2] && outer[3] >= inner[3];
}

static inline bool mtl_empty_quad(const struct wui_tk_gpu_glyph_inst *in) {
    /* Triangles store their second vertex in rect[2..3], not a width and height. */
    return in->mode != WUI_TK_GPU_MODE_TRIANGLE &&
           (in->rect[2] <= 0.0f || in->rect[3] <= 0.0f);
}

/* Optimizes GPU commands on Metal in-place before buffer copy:
 * 1. Clips simple ST_UI glyph/solid commands with narrow scissors in-place so their
 *    scissor widens to canvas_rect and adjacent batches coalesce.
 * 2. Walks backwards tracking merged opaque SOLID occluders to cull covered commands
 *    and cull/trim occluded SOLID background rects (eliminating nested container overdraw).
 * 3. When loadAction == Clear (can_fold_clear), folds leading full-screen opaque SOLID
 *    fills into clear_cc and skips later opaque SOLID fills matching clear_cc over
 *    untouched pixels.
 * 4. Trims leading/trailing culled instances and merges adjacent compatible commands. */
static void mtl_grid_optimize_and_cull(
    struct wui_tk_gpu_build *b, wui_tk_vec2i size, bool can_fold_clear, float clear_cc[4]) {
    if (b->n_cmds == 0u || size.x <= 0 || size.y <= 0) {
        return;
    }
    const wui_tk_rect2i canvas_rect = { 0, 0, size.x, size.y };
    struct wui_tk_gpu_glyph_inst *ui_base =
        (struct wui_tk_gpu_glyph_inst *)(void *)b->streams[WUI_TK_GPU_ST_UI].data;

    /* Pass 1: clip scissors to canvas and widen clippable ST_UI commands to canvas_rect. */
    for (uint32_t i = 0u; i < b->n_cmds; i++) {
        struct wui_tk_gpu_cmd *cmd = &b->cmds[i];
        if (!cmd->count) {
            continue;
        }
        if (!wui_tk_rect2i_clip(&cmd->scissor, size)) {
            cmd->count = 0u;
            continue;
        }
        if (cmd->stream == WUI_TK_GPU_ST_UI && cmd->image == 0 && cmd->rclip < 0 &&
            (cmd->mode_mask & WUI_TK_GPU_CMD_MODE_COMPLEX) == 0u &&
            !wui_tk_rect2i_eq(cmd->scissor, canvas_rect)) {
            struct wui_tk_gpu_glyph_inst *insts = ui_base + cmd->start;
            bool all_clippable = true;
            for (uint32_t k = 0u; k < cmd->count; k++) {
                uint32_t m = insts[k].mode;
                if (m == WUI_TK_GPU_MODE_SOLID) {
                    continue;
                }
                if ((m != WUI_TK_GPU_MODE_ALPHA && m != WUI_TK_GPU_MODE_COLOR &&
                     m != WUI_TK_GPU_MODE_SUBPX) ||
                    (insts[k].uv[2] - insts[k].uv[0]) != insts[k].rect[2] ||
                    (insts[k].uv[3] - insts[k].uv[1]) != insts[k].rect[3]) {
                    all_clippable = false;
                    break;
                }
            }
            if (all_clippable) {
                float sx0 = (float)cmd->scissor.x;
                float sy0 = (float)cmd->scissor.y;
                float sx1 = (float)(cmd->scissor.x + cmd->scissor.width);
                float sy1 = (float)(cmd->scissor.y + cmd->scissor.height);
                for (uint32_t k = 0u; k < cmd->count; k++) {
                    struct wui_tk_gpu_glyph_inst *in = &insts[k];
                    float x0 = in->rect[0], y0 = in->rect[1];
                    float x1 = x0 + in->rect[2], y1 = y0 + in->rect[3];
                    if (x0 >= sx0 && y0 >= sy0 && x1 <= sx1 && y1 <= sy1) {
                        continue;
                    }
                    float nx0 = x0 < sx0 ? sx0 : x0;
                    float ny0 = y0 < sy0 ? sy0 : y0;
                    float nx1 = x1 > sx1 ? sx1 : x1;
                    float ny1 = y1 > sy1 ? sy1 : y1;
                    if (nx0 >= nx1 || ny0 >= ny1) {
                        in->rect[2] = 0.0f;
                        in->rect[3] = 0.0f;
                    } else {
                        if (in->mode != WUI_TK_GPU_MODE_SOLID) {
                            float dx = nx0 - x0;
                            float dy = ny0 - y0;
                            float nw = nx1 - nx0;
                            float nh = ny1 - ny0;
                            in->uv[0] += dx;
                            in->uv[1] += dy;
                            in->uv[2] = in->uv[0] + nw;
                            in->uv[3] = in->uv[1] + nh;
                        }
                        in->rect[0] = nx0;
                        in->rect[1] = ny0;
                        in->rect[2] = nx1 - nx0;
                        in->rect[3] = ny1 - ny0;
                    }
                }
                cmd->scissor = canvas_rect;
            }
        }
    }

    /* Pass 2: backwards per-instance SOLID occlusion culling & trimming + whole-cmd cull. */
    enum { COVER_CAP = 16 };
    wui_tk_rect2i covered[COVER_CAP];
    unsigned n_cov = 0u;
    for (uint32_t at = b->n_cmds; at > 0u;) {
        struct wui_tk_gpu_cmd *cmd = &b->cmds[--at];
        if (!cmd->count) {
            continue;
        }
        wui_tk_rect2i sc = cmd->scissor;
        /* O(1) whole-command cull when an occluder covers the entire scissor. */
        bool whole_culled = false;
        for (unsigned k = 0u; k < n_cov; k++) {
            if (mtl_rect_covers(covered[k], sc)) {
                cmd->count = 0u;
                whole_culled = true;
                break;
            }
        }
        if (whole_culled) {
            continue;
        }

        bool has_solid = (cmd->kind == WUI_TK_GPU_CMD_GLYPH &&
                          (cmd->mode_mask & WUI_TK_GPU_CMD_MODE_SOLID) != 0u);
        if (!has_solid) {
            if (n_cov == 0u) {
                continue;
            }
            /* Fast early-exit check: keep only covered[k] bits still covering all instances. */
            uint32_t alive = (1u << n_cov) - 1u;
            const size_t stride = wui_tk_gpu_stream_stride((enum wui_tk_gpu_stream_id)cmd->stream);
            const uint8_t *start = b->streams[cmd->stream].data + (size_t)cmd->start * stride;
            bool any_vis = false;
            for (uint32_t i = 0u; i < cmd->count && alive != 0u; i++) {
                float x0, y0, x1, y1;
                if (cmd->stream != WUI_TK_GPU_ST_SHAPE) {
                    const struct wui_tk_gpu_glyph_inst *gi =
                        (const struct wui_tk_gpu_glyph_inst *)(const void *)(start + (size_t)i * stride);
                    if (gi->mode == WUI_TK_GPU_MODE_TRIANGLE) {
                        x0 = fmaxf((float)sc.x, floorf(fminf(gi->rect[0], fminf(gi->rect[2], gi->uv[0]))));
                        y0 = fmaxf((float)sc.y, floorf(fminf(gi->rect[1], fminf(gi->rect[3], gi->uv[1]))));
                        x1 = fminf((float)(sc.x + sc.width), ceilf(fmaxf(gi->rect[0], fmaxf(gi->rect[2], gi->uv[0]))));
                        y1 = fminf((float)(sc.y + sc.height), ceilf(fmaxf(gi->rect[1], fmaxf(gi->rect[3], gi->uv[1]))));
                    } else {
                        if (gi->rect[2] <= 0.0f || gi->rect[3] <= 0.0f) {
                            continue;
                        }
                        x0 = fmaxf((float)sc.x, floorf(gi->rect[0]));
                        y0 = fmaxf((float)sc.y, floorf(gi->rect[1]));
                        x1 = fminf((float)(sc.x + sc.width), ceilf(gi->rect[0] + gi->rect[2]));
                        y1 = fminf((float)(sc.y + sc.height), ceilf(gi->rect[1] + gi->rect[3]));
                    }
                } else {
                    const float *r = (const float *)(const void *)(start + (size_t)i * stride);
                    x0 = fmaxf((float)sc.x, floorf(r[0]));
                    y0 = fmaxf((float)sc.y, floorf(r[1]));
                    x1 = fminf((float)(sc.x + sc.width), ceilf(r[0] + r[2]));
                    y1 = fminf((float)(sc.y + sc.height), ceilf(r[1] + r[3]));
                }
                if (x0 >= x1 || y0 >= y1) {
                    continue;
                }
                any_vis = true;
                wui_tk_rect2i ir = { (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
                uint32_t m = alive;
                while (m) {
                    unsigned bit = (unsigned)__builtin_ctz(m);
                    m &= m - 1u;
                    if (!mtl_rect_covers(covered[bit], ir)) {
                        alive &= ~(1u << bit);
                    }
                }
            }
            if (!any_vis || alive != 0u) {
                cmd->count = 0u;
            }
            continue;
        }

        if (cmd->stream != WUI_TK_GPU_ST_UI) {
            /* Do not mutate cell-grid cached streams 0..3; only record opaque covers. */
            if (cmd->rclip < 0 && cmd->image == 0) {
                const struct wui_tk_gpu_glyph_inst *insts =
                    (const struct wui_tk_gpu_glyph_inst *)(const void *)b->streams[cmd->stream].data +
                    cmd->start;
                for (uint32_t i = cmd->count; i > 0u;) {
                    const struct wui_tk_gpu_glyph_inst *inst = &insts[--i];
                    if (inst->mode != WUI_TK_GPU_MODE_SOLID || inst->color[3] != 1.0f ||
                        (inst->blend != WUI_TK_GPU_BLEND_PREMUL &&
                         inst->blend != WUI_TK_GPU_BLEND_NONE)) {
                        continue;
                    }
                    float rw = inst->rect[2], rh = inst->rect[3];
                    if (rw * rh < 4096.0f) {
                        continue;
                    }
                    float x0 = fmaxf((float)sc.x, ceilf(inst->rect[0]));
                    float y0 = fmaxf((float)sc.y, ceilf(inst->rect[1]));
                    float x1 = fminf((float)(sc.x + sc.width), floorf(inst->rect[0] + rw));
                    float y1 = fminf((float)(sc.y + sc.height), floorf(inst->rect[1] + rh));
                    if (x1 > x0 && y1 > y0) {
                        wui_tk_rect2i op = { (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
                        mtl_covered_add(covered, &n_cov, COVER_CAP, op);
                    }
                }
            }
            continue;
        }

        /* Per-instance backwards pass over ST_UI commands containing SOLID rects. */
        struct wui_tk_gpu_glyph_inst *insts = ui_base + cmd->start;
        bool can_occlude = (cmd->rclip < 0 && cmd->image == 0);
        float sc_x0 = (float)sc.x;
        float sc_y0 = (float)sc.y;
        float sc_x1 = (float)(sc.x + sc.width);
        float sc_y1 = (float)(sc.y + sc.height);
        for (uint32_t i = cmd->count; i > 0u;) {
            struct wui_tk_gpu_glyph_inst *inst = &insts[--i];
            if (inst->mode != WUI_TK_GPU_MODE_SOLID) {
                continue;
            }
            float rw = inst->rect[2], rh = inst->rect[3];
            if (rw <= 0.0f || rh <= 0.0f) {
                continue;
            }
            /* Skip tiny solid rects (e.g. 24x2 minimap bands); keep 1px dividers >= 32px. */
            if (rw * rh < 256.0f && rw < 32.0f && rh < 32.0f) {
                continue;
            }
            bool is_opaque = can_occlude && inst->color[3] == 1.0f &&
                             (inst->blend == WUI_TK_GPU_BLEND_PREMUL ||
                              inst->blend == WUI_TK_GPU_BLEND_NONE);
            wui_tk_rect2i orig_op = {0};
            if (is_opaque) {
                float ox0 = fmaxf(sc_x0, ceilf(inst->rect[0]));
                float oy0 = fmaxf(sc_y0, ceilf(inst->rect[1]));
                float ox1 = fminf(sc_x1, floorf(inst->rect[0] + rw));
                float oy1 = fminf(sc_y1, floorf(inst->rect[1] + rh));
                if (ox1 > ox0 && oy1 > oy0) {
                    orig_op = (wui_tk_rect2i){ (int)ox0, (int)oy0, (int)(ox1 - ox0), (int)(oy1 - oy0) };
                }
            }
            if (n_cov > 0u) {
                float x0 = inst->rect[0], y0 = inst->rect[1];
                float x1 = x0 + rw, y1 = y0 + rh;
                bool trimmed = true;
                for (int pass = 0; pass < 2 && trimmed && x0 < x1 && y0 < y1; pass++) {
                    trimmed = false;
                    for (unsigned k = 0u; k < n_cov; k++) {
                        float cx0 = (float)covered[k].x;
                        float cy0 = (float)covered[k].y;
                        float cx1 = (float)(covered[k].x + covered[k].width);
                        float cy1 = (float)(covered[k].y + covered[k].height);
                        if (cx0 <= x0 && cx1 >= x1 && cy0 <= y0 && cy1 >= y1) {
                            x1 = x0;
                            break;
                        }
                        if (cy0 <= y0 && cy1 >= y1) {
                            if (cx0 <= x0 && cx1 > x0) {
                                x0 = cx1;
                                trimmed = true;
                            } else if (cx1 >= x1 && cx0 < x1) {
                                x1 = cx0;
                                trimmed = true;
                            }
                        } else if (cx0 <= x0 && cx1 >= x1) {
                            if (cy0 <= y0 && cy1 > y0) {
                                y0 = cy1;
                                trimmed = true;
                            } else if (cy1 >= y1 && cy0 < y1) {
                                y1 = cy0;
                                trimmed = true;
                            }
                        }
                    }
                }
                if (x0 >= x1 || y0 >= y1) {
                    inst->rect[2] = 0.0f;
                    inst->rect[3] = 0.0f;
                } else if (x0 != inst->rect[0] || y0 != inst->rect[1] ||
                           (x1 - x0) != rw || (y1 - y0) != rh) {
                    inst->rect[0] = x0;
                    inst->rect[1] = y0;
                    inst->rect[2] = x1 - x0;
                    inst->rect[3] = y1 - y0;
                }
            }
            if (is_opaque && orig_op.width > 0 && orig_op.height > 0) {
                mtl_covered_add(covered, &n_cov, COVER_CAP, orig_op);
            }
        }
    }

    /* Pass 3: when clearing the whole target, fold leading full-screen opaque SOLID
     * fills (or the dominant opaque SOLID color when Pass 2 proved full-screen coverage)
     * into clear_cc and skip later large opaque SOLID fills matching clear_cc over
     * regions untouched by earlier draws. */
    if (can_fold_clear) {
        bool full_screen_covered = (n_cov == 1u && mtl_rect_covers(covered[0], canvas_rect));
        if (full_screen_covered) {
            enum { DOM_CAP = 8 };
            float dom_c[DOM_CAP][4];
            double dom_area[DOM_CAP];
            unsigned n_dom = 0u;
            for (uint32_t ci = 0u; ci < b->n_cmds; ci++) {
                const struct wui_tk_gpu_cmd *cmd = &b->cmds[ci];
                if (!cmd->count || cmd->stream != WUI_TK_GPU_ST_UI ||
                    cmd->kind != WUI_TK_GPU_CMD_GLYPH || cmd->rclip >= 0 || cmd->image != 0 ||
                    (cmd->mode_mask & WUI_TK_GPU_CMD_MODE_SOLID) == 0u ||
                    !wui_tk_rect2i_eq(cmd->scissor, canvas_rect)) {
                    continue;
                }
                const struct wui_tk_gpu_glyph_inst *insts = ui_base + cmd->start;
                for (uint32_t k = 0u; k < cmd->count; k++) {
                    const struct wui_tk_gpu_glyph_inst *in = &insts[k];
                    if (in->mode != WUI_TK_GPU_MODE_SOLID || in->color[3] != 1.0f ||
                        (in->blend != WUI_TK_GPU_BLEND_PREMUL &&
                         in->blend != WUI_TK_GPU_BLEND_NONE)) {
                        continue;
                    }
                    double area = (double)in->rect[2] * (double)in->rect[3];
                    if (area < 4096.0) {
                        continue;
                    }
                    unsigned slot = n_dom;
                    for (unsigned d = 0u; d < n_dom; d++) {
                        if (dom_c[d][0] == in->color[0] && dom_c[d][1] == in->color[1] &&
                            dom_c[d][2] == in->color[2]) {
                            slot = d;
                            break;
                        }
                    }
                    if (slot < n_dom) {
                        dom_area[slot] += area;
                    } else if (n_dom < DOM_CAP) {
                        memcpy(dom_c[n_dom], in->color, sizeof(dom_c[0]));
                        dom_area[n_dom] = area;
                        n_dom++;
                    }
                }
            }
            if (n_dom > 0u) {
                unsigned best = 0u;
                for (unsigned d = 1u; d < n_dom; d++) {
                    if (dom_area[d] > dom_area[best]) {
                        best = d;
                    }
                }
                clear_cc[0] = dom_c[best][0];
                clear_cc[1] = dom_c[best][1];
                clear_cc[2] = dom_c[best][2];
                clear_cc[3] = 1.0f;
            }
        } else {
            for (uint32_t i = 0u; i < b->n_cmds; i++) {
                struct wui_tk_gpu_cmd *cmd = &b->cmds[i];
                if (!cmd->count) {
                    continue;
                }
                if (cmd->stream == WUI_TK_GPU_ST_UI) {
                    while (cmd->count > 0u) {
                        struct wui_tk_gpu_glyph_inst *in = ui_base + cmd->start;
                        if (mtl_empty_quad(in)) {
                            cmd->start++;
                            cmd->count--;
                            continue;
                        }
                        if (cmd->kind == WUI_TK_GPU_CMD_GLYPH && cmd->rclip < 0 && cmd->image == 0 &&
                            wui_tk_rect2i_eq(cmd->scissor, canvas_rect) &&
                            in->mode == WUI_TK_GPU_MODE_SOLID && in->color[3] == 1.0f &&
                            (in->blend == WUI_TK_GPU_BLEND_PREMUL || in->blend == WUI_TK_GPU_BLEND_NONE) &&
                            in->rect[0] <= 0.0f && in->rect[1] <= 0.0f &&
                            in->rect[0] + in->rect[2] >= (float)size.x &&
                            in->rect[1] + in->rect[3] >= (float)size.y) {
                            clear_cc[0] = in->color[0];
                            clear_cc[1] = in->color[1];
                            clear_cc[2] = in->color[2];
                            clear_cc[3] = 1.0f;
                            cmd->start++;
                            cmd->count--;
                            continue;
                        }
                        break;
                    }
                    if (!cmd->count) {
                        continue;
                    }
                }
                break;
            }
        }

        /* Locate the last surviving large opaque SOLID rect matching clear_cc so we
         * skip scanning trailing glyphs once no skip candidates remain. */
        uint32_t last_match_cmd = 0u;
        uint32_t last_match_inst = 0u;
        bool has_match = false;
        if (clear_cc[3] == 1.0f) {
            for (uint32_t ci = b->n_cmds; ci > 0u && !has_match;) {
                const struct wui_tk_gpu_cmd *cmd = &b->cmds[--ci];
                if (!cmd->count || cmd->stream != WUI_TK_GPU_ST_UI ||
                    cmd->kind != WUI_TK_GPU_CMD_GLYPH || cmd->rclip >= 0 || cmd->image != 0 ||
                    (cmd->mode_mask & WUI_TK_GPU_CMD_MODE_SOLID) == 0u ||
                    !wui_tk_rect2i_eq(cmd->scissor, canvas_rect)) {
                    continue;
                }
                const struct wui_tk_gpu_glyph_inst *insts = ui_base + cmd->start;
                for (uint32_t k = cmd->count; k > 0u;) {
                    const struct wui_tk_gpu_glyph_inst *in = &insts[--k];
                    if (in->mode == WUI_TK_GPU_MODE_SOLID &&
                        in->rect[2] * in->rect[3] >= 4096.0f &&
                        in->color[3] == 1.0f &&
                        in->color[0] == clear_cc[0] && in->color[1] == clear_cc[1] &&
                        in->color[2] == clear_cc[2] &&
                        (in->blend == WUI_TK_GPU_BLEND_PREMUL ||
                         in->blend == WUI_TK_GPU_BLEND_NONE)) {
                        last_match_cmd = ci;
                        last_match_inst = k;
                        has_match = true;
                        break;
                    }
                }
            }
        }

        enum { TOUCH_CAP = 16 };
        float touched[TOUCH_CAP][4];
        unsigned n_touch = 0u;
        unsigned last_t = 0u;
        bool touched_canvas = !has_match;
        const float canvas_f[4] = { 0.0f, 0.0f, (float)size.x, (float)size.y };

        for (uint32_t ci = 0u; ci < b->n_cmds && ci <= last_match_cmd && !touched_canvas; ci++) {
            struct wui_tk_gpu_cmd *cmd = &b->cmds[ci];
            if (!cmd->count) {
                continue;
            }
            if (cmd->stream != WUI_TK_GPU_ST_UI) {
                /* Conservative: mark scissor touched for non-UI streams. */
                float r[4] = {
                    (float)cmd->scissor.x, (float)cmd->scissor.y,
                    (float)(cmd->scissor.x + cmd->scissor.width),
                    (float)(cmd->scissor.y + cmd->scissor.height)
                };
                if (mtl_frect_contains(r, canvas_f)) {
                    touched_canvas = true;
                } else if (n_touch < TOUCH_CAP) {
                    last_t = n_touch;
                    memcpy(touched[n_touch++], r, sizeof(r));
                } else {
                    touched_canvas = true;
                }
                continue;
            }
            bool can_skip_in_cmd = (cmd->kind == WUI_TK_GPU_CMD_GLYPH && cmd->rclip < 0 &&
                                    cmd->image == 0 &&
                                    wui_tk_rect2i_eq(cmd->scissor, canvas_rect) &&
                                    (cmd->mode_mask & WUI_TK_GPU_CMD_MODE_SOLID) != 0u);
            uint32_t k_end = (ci == last_match_cmd) ? (last_match_inst + 1u) : cmd->count;
            struct wui_tk_gpu_glyph_inst *insts = ui_base + cmd->start;
            for (uint32_t k = 0u; k < k_end && !touched_canvas; k++) {
                struct wui_tk_gpu_glyph_inst *in = &insts[k];
                float r[4];
                if (in->mode == WUI_TK_GPU_MODE_TRIANGLE) {
                    r[0] = fminf(in->rect[0], fminf(in->rect[2], in->uv[0]));
                    r[1] = fminf(in->rect[1], fminf(in->rect[3], in->uv[1]));
                    r[2] = fmaxf(in->rect[0], fmaxf(in->rect[2], in->uv[0]));
                    r[3] = fmaxf(in->rect[1], fmaxf(in->rect[3], in->uv[1]));
                } else {
                    if (in->rect[2] <= 0.0f || in->rect[3] <= 0.0f) {
                        continue;
                    }
                    r[0] = in->rect[0];
                    r[1] = in->rect[1];
                    r[2] = in->rect[0] + in->rect[2];
                    r[3] = in->rect[1] + in->rect[3];
                }
                if (can_skip_in_cmd && in->mode == WUI_TK_GPU_MODE_SOLID &&
                    in->rect[2] * in->rect[3] >= 4096.0f &&
                    in->color[3] == 1.0f && clear_cc[3] == 1.0f &&
                    in->color[0] == clear_cc[0] && in->color[1] == clear_cc[1] &&
                    in->color[2] == clear_cc[2] &&
                    (in->blend == WUI_TK_GPU_BLEND_PREMUL || in->blend == WUI_TK_GPU_BLEND_NONE)) {
                    float sr[4] = { floorf(r[0]), floorf(r[1]), ceilf(r[2]), ceilf(r[3]) };
                    bool overlap = false;
                    for (unsigned t = 0u; t < n_touch; t++) {
                        if (mtl_frect_overlaps(sr, touched[t])) {
                            overlap = true;
                            break;
                        }
                    }
                    if (!overlap) {
                        in->rect[2] = 0.0f;
                        in->rect[3] = 0.0f;
                        continue;
                    }
                }
                /* O(1) hot path for consecutive glyphs in the same pane/column. */
                if (n_touch > 0u) {
                    float *lt = touched[last_t];
                    if (mtl_frect_contains(lt, r)) {
                        continue;
                    }
                    if (r[0] <= lt[2] + 64.0f && r[2] >= lt[0] - 64.0f &&
                        r[1] <= lt[3] + 64.0f && r[3] >= lt[1] - 64.0f) {
                        float ux0 = r[0] < lt[0] ? r[0] : lt[0];
                        float uy0 = r[1] < lt[1] ? r[1] : lt[1];
                        float ux1 = r[2] > lt[2] ? r[2] : lt[2];
                        float uy1 = r[3] > lt[3] ? r[3] : lt[3];
                        float r_area = (r[2] - r[0]) * (r[3] - r[1]);
                        float t_area = (lt[2] - lt[0]) * (lt[3] - lt[1]);
                        if ((ux1 - ux0) * (uy1 - uy0) <= r_area + t_area + 49152.0f) {
                            lt[0] = ux0; lt[1] = uy0; lt[2] = ux1; lt[3] = uy1;
                            if (mtl_frect_contains(lt, canvas_f)) {
                                touched_canvas = true;
                            }
                            continue;
                        }
                    }
                }
                float r_area = (r[2] - r[0]) * (r[3] - r[1]);
                bool merged = false;
                for (unsigned t = 0u; t < n_touch; t++) {
                    if (t == last_t) {
                        continue;
                    }
                    if (mtl_frect_contains(touched[t], r)) {
                        last_t = t;
                        merged = true;
                        break;
                    }
                    if (mtl_frect_contains(r, touched[t])) {
                        memcpy(touched[t], r, sizeof(r));
                        last_t = t;
                        if (mtl_frect_contains(touched[t], canvas_f)) {
                            touched_canvas = true;
                        }
                        merged = true;
                        break;
                    }
                    /* Area-preserving merge: avoid fusing orthogonal L-shapes (e.g. topbar
                     * + sidebar) into a giant bounding box covering untouched editor panes. */
                    if (r[0] <= touched[t][2] + 64.0f && r[2] >= touched[t][0] - 64.0f &&
                        r[1] <= touched[t][3] + 64.0f && r[3] >= touched[t][1] - 64.0f) {
                        float ux0 = r[0] < touched[t][0] ? r[0] : touched[t][0];
                        float uy0 = r[1] < touched[t][1] ? r[1] : touched[t][1];
                        float ux1 = r[2] > touched[t][2] ? r[2] : touched[t][2];
                        float uy1 = r[3] > touched[t][3] ? r[3] : touched[t][3];
                        float t_area = (touched[t][2] - touched[t][0]) * (touched[t][3] - touched[t][1]);
                        if ((ux1 - ux0) * (uy1 - uy0) <= r_area + t_area + 49152.0f) {
                            touched[t][0] = ux0;
                            touched[t][1] = uy0;
                            touched[t][2] = ux1;
                            touched[t][3] = uy1;
                            last_t = t;
                            if (mtl_frect_contains(touched[t], canvas_f)) {
                                touched_canvas = true;
                            }
                            merged = true;
                            break;
                        }
                    }
                }
                if (!merged) {
                    if (n_touch < TOUCH_CAP) {
                        last_t = n_touch;
                        memcpy(touched[n_touch++], r, sizeof(r));
                    } else {
                        unsigned best = 0u;
                        float best_bloat = 1e30f;
                        for (unsigned t = 0u; t < n_touch; t++) {
                            float ux0 = r[0] < touched[t][0] ? r[0] : touched[t][0];
                            float uy0 = r[1] < touched[t][1] ? r[1] : touched[t][1];
                            float ux1 = r[2] > touched[t][2] ? r[2] : touched[t][2];
                            float uy1 = r[3] > touched[t][3] ? r[3] : touched[t][3];
                            float t_area = (touched[t][2] - touched[t][0]) * (touched[t][3] - touched[t][1]);
                            float bloat = (ux1 - ux0) * (uy1 - uy0) - t_area;
                            if (bloat < best_bloat) {
                                best_bloat = bloat;
                                best = t;
                            }
                        }
                        float *dst = touched[best];
                        if (r[0] < dst[0]) dst[0] = r[0];
                        if (r[1] < dst[1]) dst[1] = r[1];
                        if (r[2] > dst[2]) dst[2] = r[2];
                        if (r[3] > dst[3]) dst[3] = r[3];
                        last_t = best;
                        if (mtl_frect_contains(dst, canvas_f)) {
                            touched_canvas = true;
                        }
                    }
                }
            }
        }
    }

    /* Pass 4: trim leading/trailing zero-area ST_UI instances, drop empty cmds,
     * and merge consecutive compatible contiguous commands. */
    uint32_t out_n = 0u;
    for (uint32_t i = 0u; i < b->n_cmds; i++) {
        struct wui_tk_gpu_cmd c = b->cmds[i];
        if (!c.count) {
            continue;
        }
        if (c.stream == WUI_TK_GPU_ST_UI) {
            while (c.count > 0u) {
                const struct wui_tk_gpu_glyph_inst *in = ui_base + c.start;
                if (mtl_empty_quad(in)) {
                    c.start++;
                    c.count--;
                } else {
                    break;
                }
            }
            while (c.count > 0u) {
                const struct wui_tk_gpu_glyph_inst *in = ui_base + (c.start + c.count - 1u);
                if (mtl_empty_quad(in)) {
                    c.count--;
                } else {
                    break;
                }
            }
            if (!c.count) {
                continue;
            }
        }
        if (out_n > 0u) {
            struct wui_tk_gpu_cmd *prev = &b->cmds[out_n - 1u];
            if (prev->kind == c.kind && prev->stream == c.stream &&
                prev->image == c.image && prev->rclip == c.rclip &&
                wui_tk_rect2i_eq(prev->scissor, c.scissor) &&
                prev->start + prev->count == c.start &&
                wui_tk_gpu_stream_blend(b, (enum wui_tk_gpu_stream_id)prev->stream, prev->start) ==
                wui_tk_gpu_stream_blend(b, (enum wui_tk_gpu_stream_id)c.stream, c.start)) {
                prev->count += c.count;
                prev->mode_mask |= c.mode_mask;
                continue;
            }
        }
        b->cmds[out_n++] = c;
    }
    b->n_cmds = out_n;
}

#ifdef WUI_TK_ENABLE_CELL_GRID

void wui_tk_gpu_grid_surface_free(void *gpu_state) {
    struct wui_tk_mtl_grid_surface *gs = (struct wui_tk_mtl_grid_surface *)gpu_state;
    if (!gs) {
        return;
    }
    @autoreleasepool {
        [gs->pixels release];
        [gs->retained release];
    }
    free(gs);
}

static id<CAMetalDrawable> mtl_acquire_drawable(
    wui_tk_gpu_context *ctx, const wui_tk_framebuffer *fb) {
    wui_tk_framebuffer *mfb = (wui_tk_framebuffer *)(void *)fb;
    if (!mfb->drawable && mfb->acquire) {
        mfb->drawable = mfb->acquire(mfb->acquire_ud);
    }
    const wui_tk_gpu_target_desc *td = (const wui_tk_gpu_target_desc *)mfb->drawable;
    if (!td) {
        return nil;
    }
    if (td->userdata) {
        return (__bridge id<CAMetalDrawable>)td->userdata;
    }
    if (!td->metal_layer) {
        return nil;
    }
    CAMetalLayer *layer = (__bridge CAMetalLayer *)td->metal_layer;
    if (ctx && ctx->device && layer.device != ctx->device) {
        layer.device = ctx->device;
    }
    if (layer.pixelFormat != MTLPixelFormatBGRA8Unorm) {
        layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    }
    if (td->allow_tearing && layer.displaySyncEnabled) {
        layer.displaySyncEnabled = NO;
    }
    if (fb->size.x > 0 && fb->size.y > 0) {
        CGSize want = CGSizeMake((CGFloat)fb->size.x, (CGFloat)fb->size.y);
        if (!CGSizeEqualToSize(layer.drawableSize, want)) {
            layer.drawableSize = want;
        }
    }
    layer.presentsWithTransaction = fb->transaction;
    return [layer nextDrawable];
}

static struct wui_tk_mtl_grid_surface *mtl_grid_surface_ensure(struct wui_tk_grid_surface *surface) {
    if (surface && !surface->gpu) {
        surface->gpu = calloc(1u, sizeof(struct wui_tk_mtl_grid_surface));
    }
    return surface ? (struct wui_tk_mtl_grid_surface *)surface->gpu : NULL;
}

static bool mtl_grid_retain_color(
    id<MTLDevice> device, struct wui_tk_mtl_grid_surface *gs, wui_tk_vec2i size) {
    if (gs->retained && gs->retained.width == (NSUInteger)size.x &&
        gs->retained.height == (NSUInteger)size.y) {
        return true;
    }
    [gs->retained release];
    MTLTextureDescriptor *desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                     width:(NSUInteger)size.x height:(NSUInteger)size.y
                                 mipmapped:NO];
    desc.usage = MTLTextureUsageRenderTarget;
    desc.storageMode = MTLStorageModePrivate;
    gs->retained = [device newTextureWithDescriptor:desc];
    return gs->retained != nil;
}

static uint32_t mtl_try_acquire_free_slot(wui_tk_gpu_context *ctx) {
    uint32_t base = (uint32_t)(ctx->next_serial % WUI_TK_MTL_FRAME_SLOTS);
    for (uint32_t k = 0u; k < WUI_TK_MTL_FRAME_SLOTS; k++) {
        uint32_t cand = (base + k) % WUI_TK_MTL_FRAME_SLOTS;
        if (dispatch_semaphore_wait(ctx->slots[cand].ready, DISPATCH_TIME_NOW) == 0) {
            return cand;
        }
    }
    return UINT32_MAX;
}

static uint32_t mtl_wait_oldest_slot(wui_tk_gpu_context *ctx) {
    uint32_t oldest = 0u;
    uint64_t min_serial = ctx->slots[0].submitted_serial;
    for (uint32_t k = 1u; k < WUI_TK_MTL_FRAME_SLOTS; k++) {
        if (ctx->slots[k].submitted_serial < min_serial) {
            min_serial = ctx->slots[k].submitted_serial;
            oldest = k;
        }
    }
    dispatch_semaphore_wait(ctx->slots[oldest].ready, DISPATCH_TIME_FOREVER);
    return oldest;
}

static bool mtl_scene_has_gpu_images(const wui_tk_scene *scene) {
    if (!scene) {
        return false;
    }
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind == WUI_TK_OP_IMAGE &&
            !(op->flags & WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS)) {
            return true;
        }
    }
    return false;
}

static wui_tk_gpu_grid_status mtl_draw_grid_frame(
    wui_tk_gpu_context *ctx, struct wui_tk_framebuffer *fb,
    struct wui_tk_grid_surface *surface, const wui_tk_gpu_grid_frame *frame) {
    struct wui_tk_mtl_grid_surface *gs = surface ? (struct wui_tk_mtl_grid_surface *)surface->gpu : NULL;
    bool cache_valid = gs && gs->retained_valid;
    if (gs) {
        /* A dropped/fallback frame is not a valid predecessor for new damage. */
        gs->retained_valid = false;
    }
    struct wui_tk_mtl_grid_state *g = mtl_grid_ensure(ctx);
    if (!g || !fb || !frame || (!fb->drawable && !fb->acquire) ||
        fb->size.x <= 0 || fb->size.y <= 0) {
        return WUI_TK_GPU_GRID_UNUSED;
    }

    uint32_t slot_idx = mtl_try_acquire_free_slot(ctx);
    if (slot_idx == UINT32_MAX) {
        /* A late acquire can reserve a drawable and start presentation tracking.
         * Decide whether to wait before calling it, so a paced drop does neither. */
        const wui_tk_gpu_target_desc *td = fb->drawable;
        CAMetalLayer *layer = td ? (__bridge CAMetalLayer *)td->metal_layer : nil;
        bool wait = fb->transaction || fb->unpaced || (td && td->allow_tearing) ||
            (layer && !layer.displaySyncEnabled);
        if (!wait) {
            return WUI_TK_GPU_GRID_DROPPED;
        }
        slot_idx = mtl_wait_oldest_slot(ctx);
    }
    wui_tk_mtl_frame_slot *slot = &ctx->slots[slot_idx];
    wui_tk_gpu_collect_retirements(ctx);

    if (!wui_tk_gpu_build_frame(&g->build, frame, fb->size)) {
        dispatch_semaphore_signal(slot->ready);
        return WUI_TK_GPU_GRID_UNUSED;
    }

    float cc[4];
    wui_tk_gpu_color(frame->base, 1.0f, cc);
    bool has_any_grid = frame->grid || frame->grid_slot_count > 0u;
    bool has_gpu_images = mtl_scene_has_gpu_images(frame->ui);
    bool may_partial = cache_valid && fb->history && surface && !fb->transaction &&
        frame->ui && !has_any_grid && !has_gpu_images &&
        !frame->graphics && !frame->behind_cells && !frame->behind_text &&
        frame->ui_damage && !wui_tk_damage_is_all(frame->ui_damage) && !frame->repaint && !fb->fresh;
    if (frame->ui && !has_any_grid) {
        mtl_grid_optimize_and_cull(&g->build, fb->size, !may_partial, cc);
    }

    uint64_t serial = ctx->next_serial++;
    size_t offsets[WUI_TK_GPU_ST_COUNT];
    size_t up_bytes = 0u;
    uint32_t wait_count = 0u;
    if (!mtl_prepare_grid_buffers(ctx, g, slot_idx, offsets, &up_bytes) ||
        !mtl_resolve_grid_gpu_images(ctx, g, serial, &wait_count)) {
        wui_tk_gpu_build_abort(&g->build);
        dispatch_semaphore_signal(slot->ready);
        return WUI_TK_GPU_GRID_UNUSED;
    }

    id<CAMetalDrawable> drawable = mtl_acquire_drawable(ctx, fb);
    if (!drawable || !drawable.texture ||
        drawable.texture.width != (NSUInteger)fb->size.x ||
        drawable.texture.height != (NSUInteger)fb->size.y) {
        wui_tk_gpu_build_abort(&g->build);
        dispatch_semaphore_signal(slot->ready);
        return WUI_TK_GPU_GRID_DROPPED;
    }

    id<MTLCommandBuffer> cb = [ctx->queue commandBuffer];
    if (!cb) {
        wui_tk_gpu_build_abort(&g->build);
        dispatch_semaphore_signal(slot->ready);
        return WUI_TK_GPU_GRID_DROPPED;
    }
    if (up_bytes > 0u) {
        if (!mtl_encode_grid_uploads(g, cb, slot_idx)) {
            wui_tk_gpu_build_abort(&g->build);
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_GPU_GRID_DROPPED;
        }
    }
    for (uint32_t w = 0u; w < wait_count; w++) {
        wui_tk_mtl_image_slot *img = &ctx->image_slots[ctx->scratch_waits[w]];
        [cb encodeWaitForEvent:img->wait_event value:img->wait_event_value];
    }

    wui_tk_rect2i canvas = { 0, 0, fb->size.x, fb->size.y };
    wui_tk_rect2i paint = canvas;
    bool retain = false;
    bool partial = false;
    uint64_t font_epoch = 0u;
    /* Only pure UI frames have a damage contract for the entire frame. For
     * large changes a direct render wins over reading back the cached color. */
    if (fb->history && surface && !drawable.texture.framebufferOnly && !fb->transaction &&
        frame->ui && !has_any_grid && !has_gpu_images &&
        !frame->graphics && !frame->behind_cells && !frame->behind_text &&
        frame->ui_damage && !wui_tk_damage_is_all(frame->ui_damage) && !frame->repaint && !fb->fresh) {
        wui_tk_rect2i dirty = wui_tk_rect2i_intersect(wui_tk_damage_bounds(frame->ui_damage), canvas);
        if ((int64_t)dirty.width * dirty.height <= (int64_t)canvas.width * canvas.height / 3) {
            gs = mtl_grid_surface_ensure(surface);
            if (frame->fonts) {
                (void)wui_tk_font_get_epoch(frame->fonts, &font_epoch);
            }
            partial = cache_valid && gs->retained.width == (NSUInteger)fb->size.x &&
                gs->retained.height == (NSUInteger)fb->size.y && gs->retained_base == frame->base &&
                gs->retained_fonts == frame->fonts && gs->retained_font_epoch == font_epoch &&
                gs->retained_font.size_pt == frame->ui_font.size_pt &&
                gs->retained_font.scale_120 == frame->ui_font.scale_120;
            retain = gs && mtl_grid_retain_color(ctx->device, gs, fb->size);
            if (retain && partial) {
                paint = dirty;
            }
        }
    }
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = retain ? gs->retained : drawable.texture;
    pass.colorAttachments[0].loadAction = partial ? MTLLoadActionLoad : MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(cc[0], cc[1], cc[2], cc[3]);
    id<MTLRenderCommandEncoder> enc = wui_tk_rect2i_is_empty(paint)
        ? nil : [cb renderCommandEncoderWithDescriptor:pass];
    if (!enc && !wui_tk_rect2i_is_empty(paint)) {
        wui_tk_gpu_build_abort(&g->build);
        dispatch_semaphore_signal(slot->ready);
        return WUI_TK_GPU_GRID_DROPPED;
    }
    if (enc && partial) {
        struct grid_uniforms u = mtl_grid_uniforms(fb->size);
        struct wui_tk_gpu_glyph_inst clear;
        wui_tk_gpu_pixels_quad(fb->size, &clear);
        clear.mode = WUI_TK_GPU_MODE_SOLID;
        clear.blend = WUI_TK_GPU_BLEND_NONE;
        memcpy(clear.color, cc, sizeof(cc));
        [enc setVertexBytes:&u length:sizeof(u) atIndex:1u];
        [enc setScissorRect:(MTLScissorRect){ (NSUInteger)paint.x, (NSUInteger)paint.y,
                                              (NSUInteger)paint.width, (NSUInteger)paint.height }];
        [enc setRenderPipelineState:g->bgra.solid_pipeline[WUI_TK_GPU_BLEND_NONE]];
        [enc setVertexBytes:&clear length:sizeof(clear) atIndex:0u];
        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0u vertexCount:4u instanceCount:1u];
    }
    if (enc) {
        mtl_encode_grid_draws(ctx, g, MTLPixelFormatBGRA8Unorm, enc, slot_idx, offsets, fb->size, paint);
    }
    [enc endEncoding];
    if (retain) {
        id<MTLBlitCommandEncoder> copy = [cb blitCommandEncoder];
        if (!copy) {
            wui_tk_gpu_build_abort(&g->build);
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_GPU_GRID_DROPPED;
        }
        MTLOrigin origin = MTLOriginMake(0u, 0u, 0u);
        [copy copyFromTexture:gs->retained sourceSlice:0u sourceLevel:0u sourceOrigin:origin
                    sourceSize:MTLSizeMake((NSUInteger)fb->size.x, (NSUInteger)fb->size.y, 1u)
                     toTexture:drawable.texture destinationSlice:0u destinationLevel:0u
             destinationOrigin:origin];
        [copy endEncoding];
        gs->retained_fonts = frame->fonts;
        gs->retained_font_epoch = font_epoch;
        gs->retained_font = frame->ui_font;
        gs->retained_base = frame->base;
        gs->retained_valid = true;
    }
    /* Metal accepts completion handlers only before commit. */
    dispatch_semaphore_t ready_sem = slot->ready;
    [cb addCompletedHandler:^(id<MTLCommandBuffer> buf) {
        mtl_record_gpu_duration(ctx, buf);
        mtl_publish_completed(ctx, serial);
        dispatch_semaphore_signal(ready_sem);
    }];
    mtl_commit(cb, drawable, fb->transaction, NULL);
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    for (uint32_t w = 0u; w < wait_count; w++) {
        ctx->image_slots[ctx->scratch_waits[w]].wait_pending = false;
    }
    wui_tk_gpu_build_commit(&g->build);
    return WUI_TK_GPU_GRID_PRESENTED;
}

wui_tk_gpu_grid_status wui_tk_gpu_draw_grid_frame(
    wui_tk_gpu_context *ctx, struct wui_tk_framebuffer *fb,
    struct wui_tk_grid_surface *surface, const wui_tk_gpu_grid_frame *frame) {
    @autoreleasepool {
        return mtl_draw_grid_frame(ctx, fb, surface, frame);
    }
}

static wui_tk_gpu_grid_status mtl_present_pixels(
    wui_tk_gpu_context *ctx, struct wui_tk_grid_surface *surface,
    const struct wui_tk_framebuffer *fb, const struct wui_tk_damage *damage) {
    struct wui_tk_mtl_grid_state *g = mtl_grid_ensure(ctx);
    if (!g || !surface || !fb || (!fb->drawable && !fb->acquire) || !fb->pixels ||
        fb->size.x <= 0 || fb->size.y <= 0) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    struct wui_tk_mtl_grid_surface *gs = mtl_grid_surface_ensure(surface);
    if (!gs) {
        return WUI_TK_GPU_GRID_UNUSED;
    }
    gs->retained_valid = false;
    bool whole = !gs->pixels || !wui_tk_vec2i_eq(gs->pixels_size, fb->size);
    if (whole) {
        gs->pixels_size = (wui_tk_vec2i){0};
        if (!mtl_ensure_texture(ctx->device, &gs->pixels, fb->size)) {
            return WUI_TK_GPU_GRID_DROPPED;
        }
    }
    uint64_t serial = ctx->next_serial++;
    uint32_t slot_idx = (uint32_t)(serial % WUI_TK_MTL_FRAME_SLOTS);
    wui_tk_mtl_frame_slot *slot = &ctx->slots[slot_idx];
    dispatch_semaphore_wait(slot->ready, DISPATCH_TIME_FOREVER);
    wui_tk_gpu_collect_retirements(ctx);

    wui_tk_rect2i rects[WUI_TK_DAMAGE_MAX_RECTS];
    size_t bytes = 0u;
    int n = wui_tk_gpu_pixels_rects(fb, damage, whole, rects, &bytes);
    struct wui_tk_gpu_glyph_inst quad;
    wui_tk_gpu_pixels_quad(fb->size, &quad);
    g->grid_instances[slot_idx] =
        ensure_shared_buffer(ctx->device, &g->grid_instances[slot_idx], sizeof(quad));
    if (!g->grid_instances[slot_idx]) {
        dispatch_semaphore_signal(slot->ready);
        return WUI_TK_GPU_GRID_DROPPED;
    }
    memcpy(g->grid_instances[slot_idx].contents, &quad, sizeof(quad));
    if (bytes > 0u) {
        g->grid_upload[slot_idx] =
            ensure_shared_buffer(ctx->device, &g->grid_upload[slot_idx], bytes);
        if (!g->grid_upload[slot_idx]) {
            dispatch_semaphore_signal(slot->ready);
            return WUI_TK_GPU_GRID_DROPPED;
        }
        wui_tk_gpu_pixels_pack(fb, rects, n, g->grid_upload[slot_idx].contents);
    }

    id<CAMetalDrawable> drawable = mtl_acquire_drawable(ctx, fb);
    if (!drawable || !drawable.texture) {
        dispatch_semaphore_signal(slot->ready);
        return WUI_TK_GPU_GRID_DROPPED;
    }
    id<MTLCommandBuffer> cb = [ctx->queue commandBuffer];
    if (!cb) {
        dispatch_semaphore_signal(slot->ready);
        return WUI_TK_GPU_GRID_DROPPED;
    }
    if (n > 0) {
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        size_t offset = 0u;
        for (int i = 0; i < n; i++) {
            NSUInteger rw = (NSUInteger)rects[i].width;
            NSUInteger rh = (NSUInteger)rects[i].height;
            [blit copyFromBuffer:g->grid_upload[slot_idx]
                    sourceOffset:offset
               sourceBytesPerRow:rw * 4u
             sourceBytesPerImage:rw * rh * 4u
                      sourceSize:MTLSizeMake(rw, rh, 1u)
                       toTexture:gs->pixels
                destinationSlice:0u
                destinationLevel:0u
               destinationOrigin:MTLOriginMake((NSUInteger)rects[i].x, (NSUInteger)rects[i].y, 0u)];
            offset += (size_t)rw * (size_t)rh * 4u;
        }
        [blit endEncoding];
    }
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = drawable.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
    struct grid_uniforms u = mtl_grid_uniforms(fb->size);
    [enc setRenderPipelineState:g->bgra.copy_pipeline];
    [enc setVertexBytes:&u length:sizeof(u) atIndex:1u];
    [enc setVertexBuffer:g->grid_instances[slot_idx] offset:0u atIndex:0u];
    [enc setFragmentTexture:gs->pixels atIndex:0u];
    [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0u vertexCount:4u instanceCount:1u];
    [enc endEncoding];
    /* Metal accepts completion handlers only before commit. */
    dispatch_semaphore_t ready_sem = slot->ready;
    [cb addCompletedHandler:^(id<MTLCommandBuffer> buf) {
        mtl_record_gpu_duration(ctx, buf);
        mtl_publish_completed(ctx, serial);
        dispatch_semaphore_signal(ready_sem);
    }];
    mtl_commit(cb, drawable, fb->transaction, NULL);
    gs->pixels_size = fb->size;
    slot->submitted_serial = serial;
    ctx->submitted_serial = serial;
    return WUI_TK_GPU_GRID_PRESENTED;
}

wui_tk_gpu_grid_status wui_tk_gpu_present_pixels(
    wui_tk_gpu_context *ctx, struct wui_tk_grid_surface *surface,
    const struct wui_tk_framebuffer *fb, const struct wui_tk_damage *damage) {
    @autoreleasepool {
        return mtl_present_pixels(ctx, surface, fb, damage);
    }
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
