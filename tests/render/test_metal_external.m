/* Offscreen tests for external Metal textures registered with wui_tk_gpu_register_external().
 * Built without ARC: every +1 object created here is released explicitly. */

/* The checks are asserts, so keep them in release builds. */
#ifdef NDEBUG
#  undef NDEBUG
#endif

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <dispatch/dispatch.h>
#import <objc/runtime.h>

#include "render/internal/metal_target.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"
#ifdef WUI_TK_ENABLE_CELL_GRID
#include "scene/spi/shape_math.h"
#endif

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { TEX_SIZE = 4, VIEW_W = 96, VIEW_H = 32 };

/* Sets *flag when the object it is attached to deallocates, which may happen on a Metal thread. */
@interface WuiTkDeallocProbe : NSObject {
@public
    atomic_bool *flag;
}
@end

@implementation WuiTkDeallocProbe
- (void)dealloc {
    if (flag) {
        atomic_store(flag, true);
    }
    [super dealloc];
}
@end

/* Stands in for a texture or event of another MTLDevice: it reports itself as its device. */
@interface WuiTkForeignResource : NSObject
@end

@implementation WuiTkForeignResource
- (id)device {
    return self;
}
@end

static char k_probe_key;

/* Decrements *count when the object it is attached to deallocates. */
@interface WuiTkCountProbe : NSObject {
@public
    atomic_int *count;
}
@end

@implementation WuiTkCountProbe
- (void)dealloc {
    atomic_fetch_sub(count, 1);
    [super dealloc];
}
@end

static void count_while_alive(id obj, atomic_int *count) {
    WuiTkCountProbe *probe = [[WuiTkCountProbe alloc] init];
    probe->count = count;
    atomic_fetch_add(count, 1);
    objc_setAssociatedObject(obj, &k_probe_key, probe, OBJC_ASSOCIATION_RETAIN);
    [probe release];
}

static atomic_int g_drawables_alive;
static atomic_int g_pass_descriptors_alive;
static IMP g_render_pass_descriptor_imp;

/* Counts the drawables it hands out that are still alive. */
@interface WuiTkCountingLayer : CAMetalLayer
@end

@implementation WuiTkCountingLayer
- (id<CAMetalDrawable>)nextDrawable {
    id<CAMetalDrawable> drawable = [super nextDrawable];
    if (drawable) {
        count_while_alive(drawable, &g_drawables_alive);
    }
    return drawable;
}
@end

@interface WuiTkBlockingLayer : CAMetalLayer {
@public
    dispatch_semaphore_t entered;
    dispatch_semaphore_t resume;
    bool return_drawable;
    atomic_bool *worker_done;
}
@end

@implementation WuiTkBlockingLayer
- (id<CAMetalDrawable>)nextDrawable {
    assert(!NSThread.isMainThread);
    dispatch_semaphore_signal(entered);
    assert(dispatch_semaphore_wait(resume, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0);
    if (worker_done) {
        /* The worker drains this pool after publishing or discarding the result. */
        WuiTkDeallocProbe *probe = [[[WuiTkDeallocProbe alloc] init] autorelease];
        probe->flag = worker_done;
    }
    return return_drawable ? [super nextDrawable] : nil;
}
@end

/* Makes +[MTLRenderPassDescriptor renderPassDescriptor], which returns an autoreleased object
 * for every frame wui_tk renders, count the descriptors that are still alive. */
static void count_render_pass_descriptors(void) {
    Method m = class_getClassMethod([MTLRenderPassDescriptor class], @selector(renderPassDescriptor));
    assert(m != NULL);
    g_render_pass_descriptor_imp = method_getImplementation(m);
    IMP counting = imp_implementationWithBlock(^id(id cls) {
        id desc = ((id (*)(id, SEL))g_render_pass_descriptor_imp)(cls, @selector(renderPassDescriptor));
        if (desc) {
            count_while_alive(desc, &g_pass_descriptors_alive);
        }
        return desc;
    });
    method_setImplementation(m, counting);
}

static bool wait_for_zero(atomic_int *count) {
    for (int i = 0; i < 300 && atomic_load(count) > 0; i++) {
        usleep(10000);
    }
    return atomic_load(count) == 0;
}

static void watch_dealloc(id obj, atomic_bool *flag) {
    atomic_store(flag, false);
    WuiTkDeallocProbe *probe = [[WuiTkDeallocProbe alloc] init];
    probe->flag = flag;
    objc_setAssociatedObject(obj, &k_probe_key, probe, OBJC_ASSOCIATION_RETAIN);
    [probe release];
}

/* Metal drops its command buffer references shortly after completion, so poll. */
static bool wait_for_dealloc(atomic_bool *flag) {
    for (int i = 0; i < 300 && !atomic_load(flag); i++) {
        @autoreleasepool {
        }
        usleep(10000);
    }
    return atomic_load(flag);
}

static void signal_drawable_ready(void *userdata) {
    dispatch_semaphore_signal((dispatch_semaphore_t)userdata);
}

/* A pending acquisition leaves the caller free to process input or close the
 * target. A late result after close must never wake the destroyed app. */
static void test_async_drawable_acquisition(wui_tk_gpu_context *ctx) {
    WuiTkBlockingLayer *layer = [[WuiTkBlockingLayer alloc] init];
    layer->entered = dispatch_semaphore_create(0);
    layer->resume = dispatch_semaphore_create(0);
    dispatch_semaphore_t entered = layer->entered;
    dispatch_semaphore_t resume = layer->resume;
    dispatch_semaphore_t wake = dispatch_semaphore_create(0);
    wui_tk_gpu_target *target = wui_tk_gpu_target_create(ctx, &(wui_tk_gpu_target_desc){
        .metal_layer = layer,
        .width = VIEW_W,
        .height = VIEW_H,
    });
    assert(target);
    assert(!wui_tk_metal_target_prepared_drawable(target));
    wui_tk_metal_drawable_result result;
    assert(!wui_tk_metal_target_prepare(target, signal_drawable_ready, wake, &result));
    assert(dispatch_semaphore_wait(entered, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0);
    assert(!wui_tk_metal_target_prepare(target, signal_drawable_ready, wake, &result));
    dispatch_semaphore_signal(resume);
    assert(dispatch_semaphore_wait(wake, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0);
    assert(wui_tk_metal_target_prepare(target, signal_drawable_ready, wake, &result));
    assert(result.status == WUI_TK_ERR_IO && result.end_ns >= result.start_ns);
    assert(!wui_tk_metal_target_prepared_drawable(target));

    layer->return_drawable = true;
    assert(!wui_tk_metal_target_prepare(target, signal_drawable_ready, wake, &result));
    assert(dispatch_semaphore_wait(entered, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0);
    dispatch_semaphore_signal(resume);
    assert(dispatch_semaphore_wait(wake, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0);
    assert(wui_tk_metal_target_prepare(target, signal_drawable_ready, wake, &result));
    assert(result.status == WUI_TK_OK && result.width == VIEW_W && result.height == VIEW_H);
    assert(wui_tk_metal_target_prepared_drawable(target));
    wui_tk_metal_target_cancel(target);
    assert(!wui_tk_metal_target_prepared_drawable(target));

    layer->return_drawable = false;
    atomic_bool worker_done = false;
    layer->worker_done = &worker_done;
    assert(!wui_tk_metal_target_prepare(target, signal_drawable_ready, wake, &result));
    assert(dispatch_semaphore_wait(entered, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0);
    wui_tk_gpu_target_destroy(target);
    [layer release];
    dispatch_semaphore_signal(resume);
    assert(wait_for_dealloc(&worker_done));
    assert(dispatch_semaphore_wait(wake, DISPATCH_TIME_NOW) != 0);
    dispatch_release(wake);
    dispatch_release(resume);
    dispatch_release(entered);
}

static void assert_pixel_near(const uint8_t *rgba, uint32_t w, uint32_t x, uint32_t y,
                              uint8_t er, uint8_t eg, uint8_t eb, uint8_t ea, int tol) {
    const uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
    int dr = abs((int)p[0] - (int)er);
    int dg = abs((int)p[1] - (int)eg);
    int db = abs((int)p[2] - (int)eb);
    int da = abs((int)p[3] - (int)ea);
    if (!(dr <= tol && dg <= tol && db <= tol && da <= tol)) {
        fprintf(stderr, "pixel mismatch at (%u, %u): got (%u, %u, %u, %u), expected (%u, %u, %u, %u)\n",
                x, y, p[0], p[1], p[2], p[3], er, eg, eb, ea);
    }
    assert(dr <= tol && dg <= tol && db <= tol && da <= tol);
}

/* Returns a +1 TEX_SIZE x TEX_SIZE RGBA8Unorm texture filled with one color through replaceRegion. */
static id<MTLTexture> new_solid_texture(id<MTLDevice> dev, uint8_t r, uint8_t g, uint8_t b) {
    MTLTextureDescriptor *td =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                           width:TEX_SIZE
                                                          height:TEX_SIZE
                                                       mipmapped:NO];
    td.usage = MTLTextureUsageShaderRead;
    td.storageMode = MTLStorageModeShared;
    id<MTLTexture> tex = [dev newTextureWithDescriptor:td];
    assert(tex != nil);
    uint8_t px[TEX_SIZE * TEX_SIZE * 4];
    for (size_t i = 0u; i < (size_t)TEX_SIZE * TEX_SIZE; i++) {
        px[i * 4u + 0u] = r;
        px[i * 4u + 1u] = g;
        px[i * 4u + 2u] = b;
        px[i * 4u + 3u] = 255u;
    }
    [tex replaceRegion:MTLRegionMake2D(0u, 0u, TEX_SIZE, TEX_SIZE)
           mipmapLevel:0u
             withBytes:px
           bytesPerRow:TEX_SIZE * 4u];
    return tex;
}

static wui_tk_image_handle register_texture(
    wui_tk_gpu_context *ctx, id<MTLTexture> tex, id<MTLEvent> event, uint64_t value) {
    wui_tk_external_image_desc desc = {
        .image = (void *)tex,
        .width = (uint32_t)tex.width,
        .height = (uint32_t)tex.height,
        .wait = (void *)event,
        .wait_value = value,
    };
    return wui_tk_gpu_register_external(ctx, &desc);
}

/* Adds handle as a textured quad covering 32 px column `column` of the view. */
static void add_quad(wui_tk_scene *scene, uint32_t column, wui_tk_image_handle handle) {
    assert(wui_tk_scene_add_image(
        scene, wui_tk_rect2f_make((float)column * 32.0f, 0.0f, 32.0f, 32.0f),
        handle, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
        wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
}

static void render(wui_tk_gpu_context *ctx, const wui_tk_scene *scene, uint8_t *buf) {
    @autoreleasepool {
        assert(wui_tk_gpu_render_offscreen(
            ctx, scene, VIEW_W, VIEW_H, 1.0f, wui_tk_rgb(0, 0, 0),
            buf, (size_t)VIEW_W * VIEW_H * 4u) == WUI_TK_OK);
    }
}

static void test_leading_clipped_triangles(wui_tk_gpu_context *ctx) {
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, VIEW_W, VIEW_H)) == WUI_TK_OK);
    const wui_tk_scene_style style = { .color = wui_tk_rgb(48, 128, 240) };
    const wui_tk_vec2f left[] = { { 24, 4 }, { 0, 4 }, { 24, 28 } };
    const wui_tk_vec2f top[] = { { 40, 24 }, { 40, -8 }, { 72, 24 } };
    assert(wui_tk_scene_add_path_px(&scene, left, 3, true, true, 1, &style) == WUI_TK_OK);
    assert(wui_tk_scene_add_path_px(&scene, top, 3, true, true, 1, &style) == WUI_TK_OK);

    uint8_t buf[VIEW_W * VIEW_H * 4];
    render(ctx, &scene, buf);
    assert_pixel_near(buf, VIEW_W, 16, 8, 48, 128, 240, 255, 1);
    assert_pixel_near(buf, VIEW_W, 44, 4, 48, 128, 240, 255, 1);
    assert_pixel_near(buf, VIEW_W, 32, 8, 0, 0, 0, 255, 0);
    wui_tk_scene_destroy(&scene);
}

static void drain_retirements(wui_tk_gpu_context *ctx) {
    assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
    wui_tk_gpu_collect_retirements(ctx);
    assert(wui_tk_gpu_pending_retirement_count(ctx) == 0u);
}

/* A registered texture draws through the image-index path, survives the caller's release,
 * rejects updates, and is released after retirement; the stale handle draws white. */
static void test_external_draw_and_retire(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    static atomic_bool tex_gone;
    uint8_t buf[VIEW_W * VIEW_H * 4];
    wui_tk_image_handle handle;
    wui_tk_scene scene = {0};

    @autoreleasepool {
        id<MTLTexture> tex = new_solid_texture(dev, 220u, 30u, 40u);
        watch_dealloc(tex, &tex_gone);
        handle = register_texture(ctx, tex, nil, 0u);
        assert(!wui_tk_image_handle_is_nil(handle));
        assert(wui_tk_gpu_is_image_valid(ctx, handle));
        [tex release];
    }
    assert(!atomic_load(&tex_gone));

    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_W, VIEW_H)) == WUI_TK_OK);
    add_quad(&scene, 1u, handle);
    render(ctx, &scene, buf);
    assert_pixel_near(buf, VIEW_W, 48u, 16u, 220, 30, 40, 255, 1);
    assert_pixel_near(buf, VIEW_W, 8u, 16u, 0, 0, 0, 255, 1);

    uint8_t px[4] = { 1u, 2u, 3u, 255u };
    wui_tk_image_desc upd = {
        .width = 1u,
        .height = 1u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(px, sizeof(px)),
    };
    assert(wui_tk_gpu_update_image(ctx, handle, &upd) == WUI_TK_ERR_INVALID_ARG);
    render(ctx, &scene, buf);
    assert_pixel_near(buf, VIEW_W, 48u, 16u, 220, 30, 40, 255, 1);

    wui_tk_gpu_retire_image(ctx, handle);
    assert(!wui_tk_gpu_is_image_valid(ctx, handle));
    assert(wui_tk_gpu_pending_retirement_count(ctx) == 1u);
    drain_retirements(ctx);
    assert(wui_tk_gpu_update_image(ctx, handle, &upd) == WUI_TK_ERR_INVALID_ARG);
    assert(wait_for_dealloc(&tex_gone));

    render(ctx, &scene, buf);
    assert_pixel_near(buf, VIEW_W, 48u, 16u, 255, 255, 255, 255, 1);

    /* Retiring an already-retired handle is ignored. */
    wui_tk_gpu_retire_image(ctx, handle);
    assert(wui_tk_gpu_pending_retirement_count(ctx) == 0u);
    wui_tk_scene_destroy(&scene);
}

/* A texture registered with a wait on `ready` at value 1, and the work on a second queue that
 * writes green into it and signals `ready` only after the CPU opens `gate`. Until then the
 * texture holds magenta, so a frame that sampled it without waiting would read magenta. */
typedef struct gated_producer {
    wui_tk_image_handle handle;
    id<MTLCommandQueue> queue;
    id<MTLCommandBuffer> work;
    id<MTLSharedEvent> gate;
} gated_producer;

static gated_producer start_gated_producer(
    wui_tk_gpu_context *ctx, id<MTLDevice> dev, atomic_bool *tex_gone, atomic_bool *event_gone) {
    gated_producer p = {0};
    @autoreleasepool {
        id<MTLTexture> tex = new_solid_texture(dev, 255u, 0u, 255u);
        id<MTLSharedEvent> ready = [dev newSharedEvent];
        p.gate = [dev newSharedEvent];
        assert(ready != nil && p.gate != nil);
        watch_dealloc(tex, tex_gone);
        watch_dealloc(ready, event_gone);

        p.handle = register_texture(ctx, tex, ready, 1u);
        assert(!wui_tk_image_handle_is_nil(p.handle));

        uint8_t green[TEX_SIZE * TEX_SIZE * 4];
        for (size_t i = 0u; i < (size_t)TEX_SIZE * TEX_SIZE; i++) {
            green[i * 4u + 0u] = 20u;
            green[i * 4u + 1u] = 200u;
            green[i * 4u + 2u] = 60u;
            green[i * 4u + 3u] = 255u;
        }
        id<MTLBuffer> src = [dev newBufferWithBytes:green length:sizeof(green)
                                            options:MTLResourceStorageModeShared];
        p.queue = [dev newCommandQueue];
        assert(src != nil && p.queue != nil);

        p.work = [[p.queue commandBuffer] retain];
        [p.work encodeWaitForEvent:p.gate value:1u];
        id<MTLBlitCommandEncoder> blit = [p.work blitCommandEncoder];
        [blit copyFromBuffer:src
                sourceOffset:0u
           sourceBytesPerRow:TEX_SIZE * 4u
         sourceBytesPerImage:sizeof(green)
                  sourceSize:MTLSizeMake(TEX_SIZE, TEX_SIZE, 1u)
                   toTexture:tex
            destinationSlice:0u
            destinationLevel:0u
           destinationOrigin:MTLOriginMake(0u, 0u, 0u)];
        [blit endEncoding];
        [p.work encodeSignalEvent:ready value:1u];
        [p.work commit];

        [src release];
        [ready release];
        [tex release];
    }
    return p;
}

/* Opens the gate 150 ms from now, after the frame about to be rendered has been submitted. */
static void open_gate_soon(const gated_producer *p) {
    id<MTLSharedEvent> gate = p->gate;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 150 * (int64_t)NSEC_PER_MSEC),
                   dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                       gate.signaledValue = 1u;
                   });
}

static void finish_gated_producer(gated_producer *p) {
    [p->work waitUntilCompleted];
    assert(p->work.status == MTLCommandBufferStatusCompleted);
    [p->work release];
    [p->queue release];
    [p->gate release];
}

/* The first frame sampling the texture waits on the event. */
static void test_external_wait_event(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    static atomic_bool tex_gone;
    static atomic_bool event_gone;
    uint8_t buf[VIEW_W * VIEW_H * 4];
    gated_producer p = start_gated_producer(ctx, dev, &tex_gone, &event_gone);

    /* Two quads sample the same handle; the frame encodes its wait once. */
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_W, VIEW_H)) == WUI_TK_OK);
    add_quad(&scene, 0u, p.handle);
    add_quad(&scene, 2u, p.handle);
    open_gate_soon(&p);
    render(ctx, &scene, buf);
    assert_pixel_near(buf, VIEW_W, 16u, 16u, 20, 200, 60, 255, 1);
    assert_pixel_near(buf, VIEW_W, 80u, 16u, 20, 200, 60, 255, 1);
    assert_pixel_near(buf, VIEW_W, 48u, 16u, 0, 0, 0, 255, 1);
    finish_gated_producer(&p);

    /* A later frame keeps sampling the texture. */
    render(ctx, &scene, buf);
    assert_pixel_near(buf, VIEW_W, 16u, 16u, 20, 200, 60, 255, 1);

    wui_tk_gpu_retire_image(ctx, p.handle);
    drain_retirements(ctx);
    assert(wait_for_dealloc(&tex_gone));
    assert(wait_for_dealloc(&event_gone));
    wui_tk_scene_destroy(&scene);
}

/* Frames that do not sample the texture leave its wait pending: the wait belongs to the first
 * frame that draws the image, even after frames that drew only other images. */
static void test_external_wait_survives_frames_without_image(
    wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    static atomic_bool tex_gone;
    static atomic_bool event_gone;
    uint8_t buf[VIEW_W * VIEW_H * 4];
    gated_producer p = start_gated_producer(ctx, dev, &tex_gone, &event_gone);

    uint8_t blue_px[4] = { 30u, 60u, 210u, 255u };
    wui_tk_image_desc blue_desc = {
        .width = 1u,
        .height = 1u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(blue_px, sizeof(blue_px)),
    };
    wui_tk_image_handle blue = wui_tk_gpu_create_image(ctx, &blue_desc);
    assert(!wui_tk_image_handle_is_nil(blue));

    wui_tk_scene other = {0};
    assert(wui_tk_scene_reset(&other, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_W, VIEW_H)) == WUI_TK_OK);
    add_quad(&other, 1u, blue);
    render(ctx, &other, buf);
    assert_pixel_near(buf, VIEW_W, 48u, 16u, 30, 60, 210, 255, 1);
    assert(wui_tk_scene_reset(&other, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_W, VIEW_H)) == WUI_TK_OK);
    render(ctx, &other, buf);

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_W, VIEW_H)) == WUI_TK_OK);
    add_quad(&scene, 0u, p.handle);
    add_quad(&scene, 1u, blue);
    open_gate_soon(&p);
    render(ctx, &scene, buf);
    assert_pixel_near(buf, VIEW_W, 16u, 16u, 20, 200, 60, 255, 1);
    assert_pixel_near(buf, VIEW_W, 48u, 16u, 30, 60, 210, 255, 1);
    finish_gated_producer(&p);

    wui_tk_gpu_retire_image(ctx, p.handle);
    wui_tk_gpu_retire_image(ctx, blue);
    drain_retirements(ctx);
    assert(wait_for_dealloc(&tex_gone));
    assert(wait_for_dealloc(&event_gone));
    wui_tk_scene_destroy(&other);
    wui_tk_scene_destroy(&scene);
}

/* Images whose pool indices differ by the dynamic slot span prefer the same texture slot; each
 * must still draw its own texture, whether external or owned. */
static void test_external_slot_collision(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    const uint32_t span = WUI_TK_TEX_SLOT_COUNT - WUI_TK_TEX_SLOT_FIRST_DYNAMIC;
    uint8_t buf[VIEW_W * VIEW_H * 4];
    enum { MAX_FILLERS = 512 };
    wui_tk_image_handle fillers[MAX_FILLERS];
    uint32_t filler_count = 0u;
    wui_tk_image_handle red;
    wui_tk_image_handle blue = wui_tk_image_handle_nil();
    wui_tk_image_handle green = wui_tk_image_handle_nil();

    uint8_t blue_px[4] = { 30u, 60u, 210u, 255u };
    wui_tk_image_desc blue_desc = {
        .width = 1u,
        .height = 1u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(blue_px, sizeof(blue_px)),
    };
    uint8_t filler_px[4] = { 255u, 255u, 0u, 255u };
    wui_tk_image_desc filler_desc = blue_desc;
    filler_desc.pixels = wui_tk_bytes_from(filler_px, sizeof(filler_px));

    @autoreleasepool {
        id<MTLTexture> red_tex = new_solid_texture(dev, 220u, 30u, 40u);
        id<MTLTexture> green_tex = new_solid_texture(dev, 20u, 200u, 60u);
        red = register_texture(ctx, red_tex, nil, 0u);
        assert(!wui_tk_image_handle_is_nil(red));

        /* Owned blue lands span indices after red and external green twice span after it. */
        while (filler_count < MAX_FILLERS &&
               (wui_tk_image_handle_is_nil(blue) || wui_tk_image_handle_is_nil(green))) {
            wui_tk_image_handle h = wui_tk_gpu_create_image(ctx, &filler_desc);
            assert(!wui_tk_image_handle_is_nil(h));
            if (h.index == red.index + span) {
                wui_tk_gpu_retire_image(ctx, h);
                blue = wui_tk_gpu_create_image(ctx, &blue_desc);
                assert(blue.index == red.index + span);
            } else if (h.index == red.index + 2u * span) {
                wui_tk_gpu_retire_image(ctx, h);
                green = register_texture(ctx, green_tex, nil, 0u);
                assert(green.index == red.index + 2u * span);
            } else {
                fillers[filler_count++] = h;
            }
        }
        assert(!wui_tk_image_handle_is_nil(blue) && !wui_tk_image_handle_is_nil(green));
        [red_tex release];
        [green_tex release];
    }

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_W, VIEW_H)) == WUI_TK_OK);
    add_quad(&scene, 0u, red);
    add_quad(&scene, 1u, blue);
    add_quad(&scene, 2u, green);
    render(ctx, &scene, buf);
    assert_pixel_near(buf, VIEW_W, 16u, 16u, 220, 30, 40, 255, 1);
    assert_pixel_near(buf, VIEW_W, 48u, 16u, 30, 60, 210, 255, 1);
    assert_pixel_near(buf, VIEW_W, 80u, 16u, 20, 200, 60, 255, 1);

    wui_tk_scene_destroy(&scene);
    wui_tk_gpu_retire_image(ctx, red);
    wui_tk_gpu_retire_image(ctx, blue);
    wui_tk_gpu_retire_image(ctx, green);
    for (uint32_t i = 0u; i < filler_count; i++) {
        wui_tk_gpu_retire_image(ctx, fillers[i]);
    }
    drain_retirements(ctx);
}

static uint8_t many_color(uint32_t i, uint32_t channel) {
    return channel == 0u ? (uint8_t)(10u + 6u * i)
         : channel == 1u ? (uint8_t)(250u - 5u * i)
                         : (uint8_t)((37u * i + 11u) % 256u);
}

/* More distinct images than the 31 dynamic texture slots in one scene, the last one an external
 * image. Each must keep its own color, and a quad drawn after the slots ran out must still land
 * on top of the earlier ones. */
static void test_more_images_than_slots(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    enum { OWNED = 40, COLS = 10, CELL = 8, GRID_W = COLS * CELL, GRID_H = 6 * CELL };
    static uint8_t buf[GRID_W * GRID_H * 4];
    wui_tk_image_handle owned[OWNED];
    for (uint32_t i = 0u; i < OWNED; i++) {
        uint8_t px[4] = { many_color(i, 0u), many_color(i, 1u), many_color(i, 2u), 255u };
        wui_tk_image_desc d = {
            .width = 1u,
            .height = 1u,
            .format = WUI_TK_IMAGE_FORMAT_RGBA8,
            .pixels = wui_tk_bytes_from(px, sizeof(px)),
        };
        owned[i] = wui_tk_gpu_create_image(ctx, &d);
        assert(!wui_tk_image_handle_is_nil(owned[i]));
    }
    wui_tk_image_handle preview;
    @autoreleasepool {
        id<MTLTexture> tex = new_solid_texture(dev, 3u, 128u, 255u);
        preview = register_texture(ctx, tex, nil, 0u);
        assert(!wui_tk_image_handle_is_nil(preview));
        [tex release];
    }

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, GRID_W, GRID_H)) == WUI_TK_OK);
    for (uint32_t i = 0u; i <= OWNED; i++) {
        wui_tk_image_handle h = i < OWNED ? owned[i] : preview;
        assert(wui_tk_scene_add_image(
            &scene, wui_tk_rect2f_make((float)((i % COLS) * CELL), (float)((i / COLS) * CELL), CELL, CELL),
            h, wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
            wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);
    }
    assert(wui_tk_scene_add_image(
        &scene, wui_tk_rect2f_make(0.0f, 0.0f, CELL / 2, CELL), owned[5],
        wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f), wui_tk_rgb(255, 255, 255), 0.0f, false) == WUI_TK_OK);

    @autoreleasepool {
        assert(wui_tk_gpu_render_offscreen(
            ctx, &scene, GRID_W, GRID_H, 1.0f, wui_tk_rgb(0, 0, 0), buf, sizeof(buf)) == WUI_TK_OK);
    }
    for (uint32_t i = 1u; i < OWNED; i++) {
        assert_pixel_near(buf, GRID_W, (i % COLS) * CELL + CELL / 2, (i / COLS) * CELL + CELL / 2,
                          many_color(i, 0u), many_color(i, 1u), many_color(i, 2u), 255, 1);
    }
    assert_pixel_near(buf, GRID_W, (OWNED % COLS) * CELL + CELL / 2, (OWNED / COLS) * CELL + CELL / 2,
                      3, 128, 255, 255, 1);
    assert_pixel_near(buf, GRID_W, 2u, CELL / 2, many_color(5u, 0u), many_color(5u, 1u), many_color(5u, 2u), 255, 1);
    assert_pixel_near(buf, GRID_W, 6u, CELL / 2, many_color(0u, 0u), many_color(0u, 1u), many_color(0u, 2u), 255, 1);

    wui_tk_scene_destroy(&scene);
    for (uint32_t i = 0u; i < OWNED; i++) {
        wui_tk_gpu_retire_image(ctx, owned[i]);
    }
    wui_tk_gpu_retire_image(ctx, preview);
    drain_retirements(ctx);
}

static void expect_rejected(wui_tk_gpu_context *ctx, const wui_tk_external_image_desc *desc) {
    @autoreleasepool {
        assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(ctx, desc)));
    }
}

static void test_external_rejects_invalid(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    @autoreleasepool {
        id<MTLTexture> tex = new_solid_texture(dev, 1u, 2u, 3u);
        wui_tk_external_image_desc good = {
            .image = (void *)tex,
            .width = TEX_SIZE,
            .height = TEX_SIZE,
        };
        wui_tk_external_image_desc d;

        assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external(NULL, &good)));
        expect_rejected(ctx, NULL);
        d = good;
        d.image = NULL;
        expect_rejected(ctx, &d);

        /* A Vulkan-shaped descriptor: Metal takes the texture in image and nothing else. */
        static char fake_vk_view;
        d = good;
        d.view = (void *)&fake_vk_view;
        expect_rejected(ctx, &d);
        d = (wui_tk_external_image_desc){
            .view = (void *)&fake_vk_view,
            .layout = 5u,
            .format = 37u,
            .width = TEX_SIZE,
            .height = TEX_SIZE,
        };
        expect_rejected(ctx, &d);
        d = good;
        d.layout = 5u;
        expect_rejected(ctx, &d);
        d = good;
        d.format = 37u;
        expect_rejected(ctx, &d);
        wui_tk_external_vk_image_desc vk = {
            .vk_image_view = (void *)&fake_vk_view,
            .vk_image = (void *)tex,
            .width = TEX_SIZE,
            .height = TEX_SIZE,
        };
        assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external_vk(ctx, &vk)));
        vk.vk_image_view = NULL;
        assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external_vk(ctx, &vk)));
        assert(wui_tk_image_handle_is_nil(wui_tk_gpu_register_external_vk(ctx, NULL)));
        d = good;
        d.width = 0u;
        expect_rejected(ctx, &d);
        d = good;
        d.height = 0u;
        expect_rejected(ctx, &d);
        d = good;
        d.flags = 1u;
        expect_rejected(ctx, &d);
        d = good;
        d.reserved = 1u;
        expect_rejected(ctx, &d);

        /* A texture or event whose device is not the context's device. */
        WuiTkForeignResource *foreign = [[WuiTkForeignResource alloc] init];
        d = good;
        d.image = (void *)foreign;
        expect_rejected(ctx, &d);
        d = good;
        d.wait = (void *)foreign;
        d.wait_value = 1u;
        expect_rejected(ctx, &d);
        [foreign release];

        NSArray<id<MTLDevice>> *devices = MTLCopyAllDevices();
        for (id<MTLDevice> other in devices) {
            if (other == dev) {
                continue;
            }
            id<MTLTexture> other_tex = new_solid_texture(other, 1u, 2u, 3u);
            d = good;
            d.image = (void *)other_tex;
            expect_rejected(ctx, &d);
            [other_tex release];
            id<MTLEvent> other_event = [other newEvent];
            d = good;
            d.wait = (void *)other_event;
            expect_rejected(ctx, &d);
            [other_event release];
            printf("test_metal_external: checked foreign device %s\n", other.name.UTF8String);
        }
        [devices release];

        /* Only shader-readable 2D textures are sampled. */
        MTLTextureDescriptor *td =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                               width:TEX_SIZE
                                                              height:TEX_SIZE
                                                           mipmapped:NO];
        td.storageMode = MTLStorageModePrivate;
        td.usage = MTLTextureUsageRenderTarget;
        id<MTLTexture> rt_only = [dev newTextureWithDescriptor:td];
        assert(rt_only != nil);
        d = good;
        d.image = (void *)rt_only;
        expect_rejected(ctx, &d);
        [rt_only release];

        /* Integer and depth formats do not sample as texture2d<float>. */
        td.usage = MTLTextureUsageShaderRead;
        const MTLPixelFormat unsampled[] = { MTLPixelFormatRGBA8Uint, MTLPixelFormatDepth32Float };
        for (size_t i = 0u; i < sizeof(unsampled) / sizeof(unsampled[0]); i++) {
            td.pixelFormat = unsampled[i];
            id<MTLTexture> bad_format = [dev newTextureWithDescriptor:td];
            assert(bad_format != nil);
            d = good;
            d.image = (void *)bad_format;
            expect_rejected(ctx, &d);
            [bad_format release];
        }
        td.pixelFormat = MTLPixelFormatRGBA8Unorm;

        td.textureType = MTLTextureType2DArray;
        td.arrayLength = 2u;
        id<MTLTexture> array_tex = [dev newTextureWithDescriptor:td];
        assert(array_tex != nil);
        d = good;
        d.image = (void *)array_tex;
        expect_rejected(ctx, &d);
        [array_tex release];

        /* The valid descriptor registers, also with a plain MTLEvent of the context's device
         * that no frame ever waits on, and no rejected attempt leaked a retirement. */
        wui_tk_image_handle h = wui_tk_gpu_register_external(ctx, &good);
        assert(!wui_tk_image_handle_is_nil(h));
        id<MTLEvent> event = [dev newEvent];
        d = good;
        d.wait = (void *)event;
        d.wait_value = 1u;
        wui_tk_image_handle with_event = wui_tk_gpu_register_external(ctx, &d);
        assert(!wui_tk_image_handle_is_nil(with_event));
        [event release];
        wui_tk_gpu_retire_image(ctx, h);
        wui_tk_gpu_retire_image(ctx, with_event);
        assert(wui_tk_gpu_pending_retirement_count(ctx) == 2u);
        drain_retirements(ctx);
        [tex release];
    }
}

/* The entry points drain their own autorelease pools. This runs inside main's pool, which never
 * drains while the test runs, and calls them without a pool of its own, so a render pass
 * descriptor or drawable autoreleased into main's pool would stay alive. */
static void test_entry_points_drain_their_pools(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    static atomic_bool tex_gone;
    uint8_t buf[VIEW_W * VIEW_H * 4];
    wui_tk_image_handle handle;

    count_render_pass_descriptors();
    @autoreleasepool {
        id<MTLTexture> tex = new_solid_texture(dev, 220u, 30u, 40u);
        watch_dealloc(tex, &tex_gone);
        handle = register_texture(ctx, tex, nil, 0u);
        assert(!wui_tk_image_handle_is_nil(handle));
        [tex release];
    }
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_W, VIEW_H)) == WUI_TK_OK);
    add_quad(&scene, 0u, handle);

    assert(wui_tk_gpu_render_offscreen(
        ctx, &scene, VIEW_W, VIEW_H, 1.0f, wui_tk_rgb(0, 0, 0), buf, sizeof(buf)) == WUI_TK_OK);
    assert_pixel_near(buf, VIEW_W, 16u, 16u, 220, 30, 40, 255, 1);
    assert(wait_for_zero(&g_pass_descriptors_alive));

    WuiTkCountingLayer *layer = [[WuiTkCountingLayer alloc] init];
    wui_tk_gpu_target_desc tdesc = {
        .metal_layer = (void *)layer,
        .width = VIEW_W,
        .height = VIEW_H,
    };
    wui_tk_gpu_target *target = wui_tk_gpu_target_create(ctx, &tdesc);
    assert(target != NULL);
    assert(wui_tk_gpu_target_resize(target, VIEW_W, VIEW_H) == WUI_TK_OK);
    for (int frame = 0; frame < 8; frame++) {
        assert(wui_tk_gpu_target_present(target, &scene, 1.0f, wui_tk_rgb(0, 0, 0), 0u) == WUI_TK_OK);
    }
    uint32_t cw = 0u;
    uint32_t ch = 0u;
    memset(buf, 0, sizeof(buf));
    assert(wui_tk_gpu_target_capture(
        target, &scene, 1.0f, wui_tk_rgb(0, 0, 0), 0u, buf, sizeof(buf), &cw, &ch) == WUI_TK_OK);
    assert(cw == VIEW_W && ch == VIEW_H);
    assert_pixel_near(buf, VIEW_W, 16u, 16u, 220, 30, 40, 255, 1);
    assert_pixel_near(buf, VIEW_W, 48u, 16u, 0, 0, 0, 255, 1);

    assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), UINT64_MAX));
    assert(wait_for_zero(&g_pass_descriptors_alive));
    assert(wait_for_zero(&g_drawables_alive));

    wui_tk_gpu_retire_image(ctx, handle);
    drain_retirements(ctx);
    assert(wait_for_dealloc(&tex_gone));
    wui_tk_gpu_target_destroy(target);
    [layer release];
    wui_tk_scene_destroy(&scene);
}

/* Redirects stderr into a temporary file so the Objective-C runtime's reports can be read back. */
typedef struct stderr_capture {
    int saved;
    int fd;
    char path[1024];
} stderr_capture;

static void capture_stderr_begin(stderr_capture *c) {
    const char *tmp = getenv("TMPDIR");
    snprintf(c->path, sizeof(c->path), "%s/wui_tk_pools_XXXXXX", (tmp && *tmp) ? tmp : ".");
    fflush(stderr);
    c->fd = mkstemp(c->path);
    assert(c->fd >= 0);
    c->saved = dup(STDERR_FILENO);
    assert(c->saved >= 0);
    assert(dup2(c->fd, STDERR_FILENO) >= 0);
}

/* Restores stderr and returns how many objects this thread reported autoreleased with no pool in
 * place, echoing the captured text when there are any. The runtime tags each report with the
 * reporting thread; Core Animation and Metal threads that present drawables report their own
 * objects, which no wui_tk call controls. */
static int capture_stderr_end(stderr_capture *c) {
    fflush(stderr);
    assert(dup2(c->saved, STDERR_FILENO) >= 0);
    close(c->saved);
    off_t size = lseek(c->fd, 0, SEEK_END);
    assert(size >= 0);
    char *text = (char *)calloc((size_t)size + 1u, 1u);
    assert(text != NULL);
    assert(lseek(c->fd, 0, SEEK_SET) == 0);
    assert(read(c->fd, text, (size_t)size) == (ssize_t)size);
    close(c->fd);
    unlink(c->path);
    char needle[64];
    snprintf(needle, sizeof(needle), "MISSING POOLS: (%p)", (void *)pthread_self());
    int count = 0;
    for (const char *p = text; (p = strstr(p, needle)) != NULL; p++) {
        count++;
    }
    if (count > 0) {
        fputs(text, stderr);
    }
    free(text);
    return count;
}

enum { HOST_FRAMES = 4 };

typedef struct host_loop {
    wui_tk_gpu_context *ctx;
    CAMetalLayer *layer;
    wui_tk_gpu_target *target;
    uint8_t atlas_px[64 * 64];
    id<MTLTexture> previews[HOST_FRAMES];
    wui_tk_image_handle preview;
#ifdef WUI_TK_ENABLE_CELL_GRID
    CAMetalLayer *grid_layer;
    wui_tk_gpu_target_desc grid_drawable;
    uint32_t grid_px[VIEW_W * VIEW_H];
    wui_tk_framebuffer fb;
    wui_tk_grid_surface surface;
#endif
} host_loop;

/* One frame as a host renders it: owned image upload, a glyph atlas upload, the next external
 * image in place of the last, then an offscreen render, a present, a capture, a cell-grid pixel
 * present, and retirement collection. */
static void host_frame(host_loop *h, uint32_t frame) {
    uint8_t buf[VIEW_W * VIEW_H * 4];

    uint8_t thumb_px[4] = { 30u, 60u, (uint8_t)(200u + frame), 255u };
    wui_tk_image_desc thumb_desc = {
        .width = 1u,
        .height = 1u,
        .format = WUI_TK_IMAGE_FORMAT_RGBA8,
        .pixels = wui_tk_bytes_from(thumb_px, sizeof(thumb_px)),
    };
    wui_tk_image_handle thumb = wui_tk_gpu_create_image(h->ctx, &thumb_desc);
    assert(!wui_tk_image_handle_is_nil(thumb));
    assert(wui_tk_gpu_update_image(h->ctx, thumb, &thumb_desc) == WUI_TK_OK);

    wui_tk_glyph_atlas_view atlas = {
        .width = 64u,
        .height = 64u,
        .format = WUI_TK_GLYPH_ATLAS_R8,
        .stride_bytes = 64u,
        .pixels = wui_tk_bytes_from(h->atlas_px, sizeof(h->atlas_px)),
        .upload_serial = (uint64_t)frame + 1u,
    };
    assert(wui_tk_gpu_sync_glyph_atlas(h->ctx, &atlas) == WUI_TK_OK);

    wui_tk_gpu_retire_image(h->ctx, h->preview);
    h->preview = register_texture(h->ctx, h->previews[frame], nil, 0u);
    assert(!wui_tk_image_handle_is_nil(h->preview));

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_W, VIEW_H)) == WUI_TK_OK);
    add_quad(&scene, 0u, thumb);
    add_quad(&scene, 1u, h->preview);
    assert(wui_tk_gpu_render_offscreen(
        h->ctx, &scene, VIEW_W, VIEW_H, 1.0f, wui_tk_rgb(0, 0, 0), buf, sizeof(buf)) == WUI_TK_OK);
    assert_pixel_near(buf, VIEW_W, 16u, 16u, 30, 60, (uint8_t)(200u + frame), 255, 1);
    assert_pixel_near(buf, VIEW_W, 48u, 16u, 220, (uint8_t)(30u + frame), 40, 255, 1);
    assert(wui_tk_gpu_target_present(h->target, &scene, 1.0f, wui_tk_rgb(0, 0, 0), 0u) == WUI_TK_OK);
    uint32_t cw = 0u;
    uint32_t ch = 0u;
    assert(wui_tk_gpu_target_capture(
        h->target, &scene, 1.0f, wui_tk_rgb(0, 0, 0), 0u, buf, sizeof(buf), &cw, &ch) == WUI_TK_OK);
    assert_pixel_near(buf, VIEW_W, 48u, 16u, 220, (uint8_t)(30u + frame), 40, 255, 1);
#ifdef WUI_TK_ENABLE_CELL_GRID
    assert(wui_tk_gpu_present_pixels(h->ctx, &h->surface, &h->fb, NULL) == WUI_TK_GPU_GRID_PRESENTED);
#endif
    wui_tk_scene_destroy(&scene);
    wui_tk_gpu_retire_image(h->ctx, thumb);
    wui_tk_gpu_collect_retirements(h->ctx);
}

/* Runs host frames with no autorelease pool anywhere on the stack. With
 * OBJC_DEBUG_MISSING_POOLS=YES, which the test registrations set, the runtime reports every object
 * autoreleased without a pool, and the frames must cause none. A first frame inside a pool lets
 * one-time setup inside Metal and the system libraries happen outside the check. */
static void test_host_frames_without_pool(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    static host_loop h;
    @autoreleasepool {
        memset(&h, 0, sizeof(h));
        h.ctx = ctx;
        h.layer = [[CAMetalLayer alloc] init];
        wui_tk_gpu_target_desc tdesc = {
            .metal_layer = (void *)h.layer,
            .width = VIEW_W,
            .height = VIEW_H,
        };
        h.target = wui_tk_gpu_target_create(ctx, &tdesc);
        assert(h.target != NULL);
        assert(wui_tk_gpu_target_resize(h.target, VIEW_W, VIEW_H) == WUI_TK_OK);
        for (uint32_t i = 0u; i < HOST_FRAMES; i++) {
            h.previews[i] = new_solid_texture(dev, 220u, (uint8_t)(30u + i), 40u);
        }
#ifdef WUI_TK_ENABLE_CELL_GRID
        h.grid_layer = [[CAMetalLayer alloc] init];
        h.grid_layer.device = dev;
        h.grid_layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        h.grid_layer.drawableSize = CGSizeMake(VIEW_W, VIEW_H);
        h.grid_drawable = (wui_tk_gpu_target_desc){
            .metal_layer = (void *)h.grid_layer,
            .width = VIEW_W,
            .height = VIEW_H,
        };
        h.fb = (wui_tk_framebuffer){
            .pixels = h.grid_px,
            .drawable = &h.grid_drawable,
            .size = { VIEW_W, VIEW_H },
        };
#endif
        host_frame(&h, 0u);
    }

    const char *debug = getenv("OBJC_DEBUG_MISSING_POOLS");
    bool checking = debug && strcmp(debug, "YES") == 0;
    stderr_capture capture;
    if (checking) {
        capture_stderr_begin(&capture);
    }
    for (uint32_t frame = 1u; frame < HOST_FRAMES; frame++) {
        host_frame(&h, frame);
    }
    if (checking) {
        assert(capture_stderr_end(&capture) == 0);
    } else {
        printf("test_metal_external: set OBJC_DEBUG_MISSING_POOLS=YES to check the pool-less frames\n");
    }

    @autoreleasepool {
        wui_tk_gpu_retire_image(ctx, h.preview);
#ifdef WUI_TK_ENABLE_CELL_GRID
        wui_tk_gpu_grid_surface_free(h.surface.gpu);
        [h.grid_layer release];
#endif
        wui_tk_gpu_target_destroy(h.target);
        [h.layer release];
        for (uint32_t i = 0u; i < HOST_FRAMES; i++) {
            [h.previews[i] release];
        }
        drain_retirements(ctx);
    }
}

typedef struct serial_waiter {
    wui_tk_gpu_context *ctx;
    uint64_t serial;
    atomic_bool started;
    bool done;
    uint64_t elapsed_ns;
} serial_waiter;

static void *serial_waiter_main(void *arg) {
    serial_waiter *w = (serial_waiter *)arg;
    atomic_store(&w->started, true);
    uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    w->done = wui_tk_gpu_wait_serial(w->ctx, w->serial, 5000000000ull);
    w->elapsed_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0;
    return NULL;
}

/* A serial that has not been submitted yet waits for its frame, as a Vulkan timeline wait does,
 * instead of returning false at once: a caller that polls in a loop sleeps rather than spinning.
 * It times out when no frame comes, and wakes as soon as the frame that carries it completes. */
static void test_wait_serial_for_unsubmitted_frame(wui_tk_gpu_context *ctx) {
    static uint8_t buf[VIEW_W * VIEW_H * 4];
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, VIEW_W, VIEW_H)) == WUI_TK_OK);
    render(ctx, &scene, buf);
    uint64_t next = wui_tk_gpu_submitted_serial(ctx) + 1u;

    assert(!wui_tk_gpu_wait_serial(ctx, next, 0u));
    uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    assert(!wui_tk_gpu_wait_serial(ctx, next, 50000000u));
    uint64_t waited_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0;
    assert(waited_ns >= 45000000u);

    serial_waiter w = { .ctx = ctx, .serial = next };
    pthread_t thread;
    assert(pthread_create(&thread, NULL, serial_waiter_main, &w) == 0);
    while (!atomic_load(&w.started)) {
        usleep(1000);
    }
    usleep(30000);
    render(ctx, &scene, buf);
    assert(pthread_join(thread, NULL) == 0);
    assert(w.done);
    assert(w.elapsed_ns < 4000000000ull);
    assert(wui_tk_gpu_completed_serial(ctx) >= next);

    wui_tk_scene_destroy(&scene);
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static void *acquire_grid_target(void *userdata) {
    return userdata;
}

/* The producer holds the first frame on the queue until every slot is busy.
 * Separate layers keep the drawable pool from limiting the burst. */
static void test_grid_slot_pressure(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    static atomic_bool tex_gone;
    static atomic_bool event_gone;
    gated_producer p = start_gated_producer(ctx, dev, &tex_gone, &event_gone);
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, VIEW_W, VIEW_H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_image_px(&scene, wui_tk_rect2i_make(0, 0, VIEW_W, VIEW_H),
        p.handle, (wui_tk_rect2f){0}, wui_tk_rgb(255, 255, 255), 0, false) == WUI_TK_OK);
    wui_tk_gpu_grid_frame frame = { .ui = &scene, .repaint = true };
    wui_tk_gpu_target_desc target = {0};
    wui_tk_framebuffer fb = {
        .size = { VIEW_W, VIEW_H }, .acquire = acquire_grid_target, .acquire_ud = &target,
    };
    for (unsigned i = 0; i < 16; i++) {
        target.metal_layer = [CAMetalLayer layer];
        fb.drawable = NULL;
        wui_tk_gpu_grid_status status = wui_tk_gpu_draw_grid_frame(ctx, &fb, NULL, &frame);
        if (status == WUI_TK_GPU_GRID_DROPPED) {
            assert(i > 0);
            break;
        }
        assert(status == WUI_TK_GPU_GRID_PRESENTED && fb.drawable == &target);
    }
    assert(!fb.drawable);

    /* An unpaced retry waits for a slot rather than dropping the frame. */
    open_gate_soon(&p);
    fb.unpaced = true;
    assert(wui_tk_gpu_draw_grid_frame(ctx, &fb, NULL, &frame) == WUI_TK_GPU_GRID_PRESENTED);
    assert(fb.drawable == &target);
    finish_gated_producer(&p);
    wui_tk_gpu_retire_image(ctx, p.handle);
    drain_retirements(ctx);
    wui_tk_scene_destroy(&scene);
}

static void test_grid_shader_pixels(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    /* The red sentinel texels outside the crop must never bleed into it. */
    const uint32_t source[] = { 0xFFFF0000u, 0xFF400000u, 0xFFC00000u, 0xFFFF0000u };
    const wui_tk_image_ref image = { .pixels = source, .size = { 4, 1 } };
    wui_tk_cpu_image_options opt = {
        .uv = { 1, 0, 2, 1 }, .flags = WUI_TK_OP_FLAG_IMAGE_LINEAR,
    };
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, VIEW_W, VIEW_H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_cpu_image_rect_px(
        &scene, wui_tk_rect2i_make(1, 1, 8, 6), &image, &opt) == WUI_TK_OK);
    /* Clipping to this column leaves less than one source texel of UV span. */
    assert(wui_tk_scene_push_clip_px(&scene, wui_tk_rect2i_make(11, 1, 1, 6)) == WUI_TK_OK);
    assert(wui_tk_scene_add_cpu_image_rect_px(
        &scene, wui_tk_rect2i_make(10, 1, 8, 6), &image, &opt) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
    opt.flags = 0u;
    assert(wui_tk_scene_add_cpu_image_rect_px(
        &scene, wui_tk_rect2i_make(20, 1, 8, 6), &image, &opt) == WUI_TK_OK);

    const wui_tk_rect2i rounded[] = { { 4, 11, 25, 18 }, { 35, 13, 14, 14 } };
    const int radii[] = { 6, 7 };
    const wui_tk_color white = wui_tk_rgb(255, 255, 255);
    for (size_t i = 0; i < sizeof(rounded) / sizeof(rounded[0]); i++) {
        assert(wui_tk_scene_add_rounded_rect_px(&scene, rounded[i], radii[i], white) == WUI_TK_OK);
    }
    const wui_tk_vec2i center = { 68, 19 };
    const int radius = 8;
    assert(wui_tk_scene_add_circle_px(&scene, center, radius, white, 255u) == WUI_TK_OK);

    CAMetalLayer *layer = [[CAMetalLayer alloc] init];
    layer.device = dev;
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    layer.framebufferOnly = NO;
    layer.drawableSize = CGSizeMake(VIEW_W, VIEW_H);
    id<CAMetalDrawable> drawable = [layer nextDrawable];
    assert(drawable);
    wui_tk_gpu_target_desc target = { .metal_layer = layer, .userdata = drawable };
    wui_tk_framebuffer fb = { .drawable = &target, .size = { VIEW_W, VIEW_H } };
    wui_tk_grid_surface surface = {0};
    wui_tk_gpu_grid_frame frame = { .ui = &scene, .base = 0xFF000000u, .repaint = true };
    assert(wui_tk_gpu_draw_grid_frame(ctx, &fb, &surface, &frame) == WUI_TK_GPU_GRID_PRESENTED);
    assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), 3000000000ull));
    uint32_t pixels[VIEW_H][VIEW_W];
    [drawable.texture getBytes:pixels bytesPerRow:sizeof(pixels[0])
                    fromRegion:MTLRegionMake2D(0, 0, VIEW_W, VIEW_H) mipmapLevel:0];
    const int linear_red[] = { 64, 64, 80, 112, 144, 176, 192, 192 };
    for (int x = 0; x < 8; x++) {
        int red = (int)((pixels[3][x + 1] >> 16u) & 255u);
        assert(abs(red - linear_red[x]) <= 1);
        assert(pixels[3][x + 20] == (x < 4 ? source[1] : source[2]));
    }
    assert(pixels[3][10] == 0xFF000000u && pixels[3][11] == source[1] && pixels[3][12] == 0xFF000000u);
    for (size_t i = 0; i < sizeof(rounded) / sizeof(rounded[0]); i++) {
        wui_tk_rect2i r = rounded[i];
        for (int y = r.y; y < r.y + r.height; y++) {
            for (int x = r.x; x < r.x + r.width; x++) {
                uint32_t cov = (uint32_t)wui_tk_shape_rrect_cov(
                    (float)x, (float)y, (float)r.x, (float)r.y,
                    (float)r.width, (float)r.height, (float)radii[i]);
                assert(pixels[y][x] == (0xFF000000u | cov * 0x010101u));
            }
        }
    }
    for (int y = center.y - radius; y < center.y + radius; y++) {
        for (int x = center.x - radius; x < center.x + radius; x++) {
            uint32_t cov = (uint32_t)wui_tk_shape_circle_cov(
                (float)x, (float)y, (float)center.x - 0.5f, (float)center.y - 0.5f, (float)radius);
            assert(pixels[y][x] == (0xFF000000u | cov * 0x010101u));
        }
    }
    wui_tk_gpu_grid_surface_free(surface.gpu);
    wui_tk_scene_destroy(&scene);
    [layer release];
}

static void test_metal_sliced_shapes_and_damage(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    enum { W = 128, H = 72 };
    const wui_tk_rect2i rounded = { 1, 2, 56, 29 };
    const wui_tk_rect2i shadow = { 77, 8, 32, 26 };
    const wui_tk_rect2i moving = { 12, 54, 8, 8 };
    const wui_tk_color white = wui_tk_rgb(255, 255, 255);
    CAMetalLayer *layer = [[CAMetalLayer alloc] init];
    layer.device = dev;
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    layer.framebufferOnly = NO;
    layer.drawableSize = CGSizeMake(W, H);
    wui_tk_grid_surface surface = {0};
    wui_tk_framebuffer_history history = {0};
    wui_tk_scene scene = {0};
    uint32_t px[H][W];
    for (int i = 0; i < 3; i++) {
        @autoreleasepool {
            assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, W, H)) == WUI_TK_OK);
            assert(wui_tk_scene_add_rounded_rect_px(&scene, rounded, 14, white) == WUI_TK_OK);
            assert(wui_tk_scene_add_shadow_px(&scene, shadow, 4, 5, white) == WUI_TK_OK);
            /* A later opaque quad completely covers a separate circle batch. */
            assert(wui_tk_scene_add_circle_px(&scene, wui_tk_vec2i_make(100, 56), 4, white, 255) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect_px(&scene, wui_tk_rect2i_make(94, 50, 12, 12),
                                           wui_tk_rgb(11, 22, 33)) == WUI_TK_OK);
            wui_tk_rect2i next = moving;
            next.x += i ? 6 : 0;
            assert(wui_tk_scene_add_rect_px(&scene, next, wui_tk_rgb(48, 64, 80)) == WUI_TK_OK);
            wui_tk_damage damage = {0};
            if (i == 1) {
                wui_tk_damage_add(&damage, wui_tk_rect2i_union(moving, next));
            }
            id<CAMetalDrawable> drawable = [layer nextDrawable];
            assert(drawable);
            wui_tk_gpu_target_desc target = { .metal_layer = layer, .userdata = drawable };
            wui_tk_framebuffer fb = { .history = &history, .drawable = &target, .size = { W, H } };
            wui_tk_gpu_grid_frame frame = { .ui = &scene, .ui_damage = &damage, .base = 0xFF000000u };
            assert(wui_tk_gpu_draw_grid_frame(ctx, &fb, &surface, &frame) == WUI_TK_GPU_GRID_PRESENTED);
            assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), 3000000000ull));
            [drawable.texture getBytes:px bytesPerRow:sizeof(px[0])
                            fromRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0];
            for (int y = rounded.y; y < rounded.y + rounded.height; y++) {
                for (int x = rounded.x; x < rounded.x + rounded.width; x++) {
                    uint32_t cov = (uint32_t)wui_tk_shape_rrect_cov((float)x, (float)y,
                        (float)rounded.x, (float)rounded.y, (float)rounded.width, (float)rounded.height, 14.0f);
                    assert(px[y][x] == (0xFF000000u | cov * 0x010101u));
                }
            }
            wui_tk_rect2i halo = wui_tk_rect2i_inset(shadow, -wui_tk_shadow_extent(5));
            for (int y = halo.y; y < halo.y + halo.height; y++) {
                for (int x = halo.x; x < halo.x + halo.width; x++) {
                    uint32_t cov = wui_tk_shadow_box_alpha(shadow, 4, 5, wui_tk_vec2i_make(x, y));
                    assert(px[y][x] == (0xFF000000u | cov * 0x010101u));
                }
            }
            assert(px[57][100] == 0xFF0B1621u);
            for (int x = 10; x < 30; x++) {
                assert(px[57][x] == (x >= next.x && x < next.x + next.width ? 0xFF304050u : 0xFF000000u));
            }
        }
    }
    wui_tk_gpu_grid_surface_free(surface.gpu);
    wui_tk_scene_destroy(&scene);
    [layer release];
}

static void test_metal_damage_group_reorder(wui_tk_gpu_context *ctx, id<MTLDevice> dev) {
    int group[2], child[2];
    CAMetalLayer *layer = [[CAMetalLayer alloc] init];
    layer.device = dev;
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    layer.framebufferOnly = NO;
    layer.drawableSize = CGSizeMake(VIEW_W, VIEW_H);
    wui_tk_grid_surface surface = {0};
    wui_tk_framebuffer_history history = {0};
    wui_tk_scene scene = {0};
    wui_tk_damage_tracker tracker = {0};
    for (int i = 0; i < 3; i++) {
        @autoreleasepool {
            assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, VIEW_W, VIEW_H)) == WUI_TK_OK);
            for (int j = 0; j < 2; j++) {
                int id = i < 2 ? j : 1 - j;
                assert(wui_tk_scene_begin_node(&scene, &group[id], (wui_tk_vec2i){0}) == WUI_TK_OK);
                assert(wui_tk_scene_begin_node(&scene, &child[id], (wui_tk_vec2i){0}) == WUI_TK_OK);
                assert(wui_tk_scene_add_rect_px(&scene, wui_tk_rect2i_make(0, 0, 20, 20),
                    id ? wui_tk_rgb(255, 0, 0) : wui_tk_rgb(0, 0, 255)) == WUI_TK_OK);
                assert(wui_tk_scene_end_scope(&scene) == WUI_TK_OK);
                assert(wui_tk_scene_end_scope(&scene) == WUI_TK_OK);
            }
            /* The second frame populates retained color before the groups swap. */
            wui_tk_damage damage;
            wui_tk_damage_track(&tracker, &scene, &damage);
            id<CAMetalDrawable> drawable = [layer nextDrawable];
            assert(drawable);
            wui_tk_gpu_target_desc target = { .metal_layer = layer, .userdata = drawable };
            wui_tk_framebuffer fb = { .history = &history, .drawable = &target, .size = { VIEW_W, VIEW_H } };
            wui_tk_gpu_grid_frame frame = { .ui = &scene, .ui_damage = &damage, .base = 0xFF000000u };
            assert(wui_tk_gpu_draw_grid_frame(ctx, &fb, &surface, &frame) == WUI_TK_GPU_GRID_PRESENTED);
            assert(wui_tk_gpu_wait_serial(ctx, wui_tk_gpu_submitted_serial(ctx), 3000000000ull));
            uint32_t pixel = 0u;
            [drawable.texture getBytes:&pixel bytesPerRow:sizeof(pixel)
                             fromRegion:MTLRegionMake2D(5, 5, 1, 1) mipmapLevel:0];
            assert(pixel == (i < 2 ? 0xFFFF0000u : 0xFF0000FFu));
        }
    }
    wui_tk_gpu_grid_surface_free(surface.gpu);
    wui_tk_damage_tracker_destroy(&tracker);
    wui_tk_scene_destroy(&scene);
    [layer release];
}
#endif

int main(void) {
    wui_tk_gpu_context *ctx = NULL;
    id<MTLDevice> dev = nil;
    @autoreleasepool {
        ctx = wui_tk_gpu_create(NULL);
        assert(ctx != NULL);
        assert(wui_tk_gpu_backend(ctx) == WUI_TK_GPU_BACKEND_METAL);
        dev = (id<MTLDevice>)wui_tk_gpu_native_device(ctx);
        assert(dev != nil);

        test_leading_clipped_triangles(ctx);
        test_external_draw_and_retire(ctx, dev);
        test_external_wait_event(ctx, dev);
        test_external_wait_survives_frames_without_image(ctx, dev);
        test_external_slot_collision(ctx, dev);
        test_more_images_than_slots(ctx, dev);
        test_external_rejects_invalid(ctx, dev);
        test_entry_points_drain_their_pools(ctx, dev);
        test_wait_serial_for_unsubmitted_frame(ctx);
        test_async_drawable_acquisition(ctx);
    }
    /* Outside every pool on purpose. */
    test_host_frames_without_pool(ctx, dev);
#ifdef WUI_TK_ENABLE_CELL_GRID
    @autoreleasepool {
        test_grid_slot_pressure(ctx, dev);
        test_grid_shader_pixels(ctx, dev);
        test_metal_sliced_shapes_and_damage(ctx, dev);
        test_metal_damage_group_reorder(ctx, dev);
    }
#endif
    wui_tk_gpu_destroy(ctx);
    printf("test_metal_external: all assertions passed\n");
    return 0;
}
