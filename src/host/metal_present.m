#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CABase.h>
#import <QuartzCore/CAMetalLayer.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "wui_tk/host_spi.h"
#include "wui_tk/types.h"

struct wui_tk_host_metal_observer_box {
    pthread_mutex_t lock;
    _Atomic unsigned refs;
    bool active;
    wui_tk_host_observer observer;
};

static void observer_box_unref(wui_tk_host_metal_observer_box *box)
{
    if (box && atomic_fetch_sub_explicit(&box->refs, 1u, memory_order_acq_rel) == 1u) {
        pthread_mutex_destroy(&box->lock);
        free(box);
    }
}

wui_tk_host_metal_observer_box *wui_tk_host_metal_observer_new(
    const wui_tk_host_observer *observer)
{
    if (!observer) {
        return NULL;
    }
    wui_tk_host_metal_observer_box *box = calloc(1u, sizeof(*box));
    if (!box) {
        return NULL;
    }
    if (pthread_mutex_init(&box->lock, NULL) != 0) {
        free(box);
        return NULL;
    }
    atomic_store_explicit(&box->refs, 1u, memory_order_relaxed);
    box->active = true;
    box->observer = *observer;
    return box;
}

void wui_tk_host_metal_observer_detach(wui_tk_host_metal_observer_box *box)
{
    if (!box) {
        return;
    }
    /* Synchronize with display-thread presented handlers so caller userdata can
     * be released as soon as the window closes. */
    pthread_mutex_lock(&box->lock);
    box->active = false;
    box->observer = (wui_tk_host_observer){0};
    pthread_mutex_unlock(&box->lock);
    observer_box_unref(box);
}

#ifdef WUI_TK_ENABLE_CELL_GRID

static wui_tk_host_metal_observer_box *observer_box_ref(
    wui_tk_host_metal_observer_box *box)
{
    if (box) {
        atomic_fetch_add_explicit(&box->refs, 1u, memory_order_relaxed);
    }
    return box;
}

static uint64_t observer_box_begin_present(wui_tk_host_metal_observer_box *box)
{
    if (!box) {
        return 0u;
    }
    pthread_mutex_lock(&box->lock);
    uint64_t (*fn)(void *) = box->active ? box->observer.begin_present : NULL;
    void *ud = box->observer.userdata;
    pthread_mutex_unlock(&box->lock);
    return fn ? fn(ud) : 0u;
}

static void observer_box_on_presented(
    wui_tk_host_metal_observer_box *box,
    const wui_tk_host_presentation *info)
{
    if (!box || !info) {
        return;
    }
    pthread_mutex_lock(&box->lock);
    if (box->active && box->observer.on_presented) {
        box->observer.on_presented(box->observer.userdata, info);
    }
    pthread_mutex_unlock(&box->lock);
}

/* Retains one observer-box reference for the lifetime of a Metal presented
 * handler block so late display callbacks never touch freed window state. */
@interface WuiTkAppMetalObserverRef : NSObject
{
    wui_tk_host_metal_observer_box *box;
}
- (instancetype)initWithBox:(wui_tk_host_metal_observer_box *)observerBox;
- (wui_tk_host_metal_observer_box *)observerBox;
@end

@implementation WuiTkAppMetalObserverRef
- (instancetype)initWithBox:(wui_tk_host_metal_observer_box *)observerBox
{
    self = [super init];
    if (self) {
        box = observer_box_ref(observerBox);
    }
    return self;
}
- (wui_tk_host_metal_observer_box *)observerBox
{
    return box;
}
- (void)dealloc
{
    observer_box_unref(box);
    [super dealloc];
}
@end

struct app_metal_present_report {
    uint64_t token;
    uint32_t refresh_ns;
    uint32_t flags;
};

struct app_metal_acquire_state {
    wui_tk_renderer *renderer;
    const wui_tk_gpu_target_desc *base_drawable;
    wui_tk_vec2i pixels;
    uint32_t refresh_ns;
    wui_tk_host_metal_observer_box *observer;
    id<CAMetalDrawable> drawable;
    wui_tk_gpu_target_desc target_desc;
};

/* Metal host time excludes sleep. Map it to the monotonic nanosecond clock
 * using the two clocks at the time the callback is received. */
static inline double darwin_host_time_offset_ns(uint64_t now_ns)
{
    return (double)now_ns - CACurrentMediaTime() * 1e9;
}

static inline uint64_t darwin_host_time_ns(double seconds, double offset_ns)
{
    double ns = seconds * 1e9 + offset_ns;
    return seconds > 0.0 && ns > 0.0 ? (uint64_t)(ns + 0.5) : 0u;
}

static void report_app_presented(
    wui_tk_host_metal_observer_box *box,
    struct app_metal_present_report report,
    id<MTLDrawable> drawable)
{
    uint64_t received_ns = wui_tk_time_now_ns();
    uint64_t presented_ns = darwin_host_time_ns(
        drawable.presentedTime, darwin_host_time_offset_ns(received_ns));
    wui_tk_host_presentation info = {
        .token = report.token,
        .presented_ns = presented_ns,
        .received_ns = received_ns,
        .refresh_ns = report.refresh_ns,
        .flags = report.flags,
        .discarded = presented_ns == 0u,
    };
    observer_box_on_presented(box, &info);
}

static void *acquire_app_metal_drawable(void *ud)
{
    struct app_metal_acquire_state *state = ud;
    if (!state->drawable) {
        if (!state->base_drawable || !state->base_drawable->metal_layer) {
            return NULL;
        }
        CAMetalLayer *layer = (__bridge CAMetalLayer *)state->base_drawable->metal_layer;
        wui_tk_gpu_native_handles handles = {0};
        if (wui_tk_renderer_native_gpu_device(state->renderer, &handles) &&
            handles.backend == WUI_TK_GPU_BACKEND_METAL &&
            handles.metal_device) {
            id<MTLDevice> dev = (__bridge id<MTLDevice>)handles.metal_device;
            if (layer.device != dev) {
                layer.device = dev;
            }
        }
        if (layer.pixelFormat != MTLPixelFormatBGRA8Unorm) {
            layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        }
        if (state->base_drawable->allow_tearing && layer.displaySyncEnabled) {
            layer.displaySyncEnabled = NO;
        }
        if (state->pixels.x > 0 && state->pixels.y > 0) {
            CGSize want = CGSizeMake((CGFloat)state->pixels.x, (CGFloat)state->pixels.y);
            if (!CGSizeEqualToSize(layer.drawableSize, want)) {
                layer.drawableSize = want;
            }
        }
        layer.presentsWithTransaction = NO;
        /* The app runner supplies the drawable it reserved on the worker.
         * Other callers of this helper can still acquire one synchronously. */
        id<CAMetalDrawable> prepared = (__bridge id<CAMetalDrawable>)state->base_drawable->userdata;
        state->drawable = [(prepared ? prepared : [layer nextDrawable]) retain];
        if (state->drawable && state->observer) {
            /* Retain the observer box before begin_present() so any re-entrant
             * detach cannot free the box before the presented handler captures it. */
            WuiTkAppMetalObserverRef *ref =
                [[WuiTkAppMetalObserverRef alloc] initWithBox:state->observer];
            if (ref) {
                wui_tk_host_metal_observer_box *held = [ref observerBox];
                struct app_metal_present_report report = {
                    .token = observer_box_begin_present(held),
                    .refresh_ns = state->refresh_ns,
                    .flags = layer.displaySyncEnabled ? WUI_TK_HOST_PRESENT_VSYNC : 0u,
                };
                id<MTLDrawable> drawable = state->drawable;
                [drawable addPresentedHandler:^(id<MTLDrawable> presented) {
                    report_app_presented([ref observerBox], report, presented);
                }];
                [ref release];
            }
        }
    }
    if (!state->drawable) {
        return NULL;
    }
    state->target_desc = *state->base_drawable;
    state->target_desc.width = (uint32_t)state->pixels.x;
    state->target_desc.height = (uint32_t)state->pixels.y;
    state->target_desc.userdata = (__bridge void *)state->drawable;
    return &state->target_desc;
}

wui_tk_grid_result wui_tk_host_metal_draw_grid(
    wui_tk_renderer *renderer,
    wui_tk_framebuffer_history *history,
    const wui_tk_grid_frame *frame,
    const wui_tk_gpu_target_desc *base_drawable,
    wui_tk_vec2i pixels,
    uint32_t refresh_ns,
    wui_tk_host_metal_observer_box *observer)
{
    wui_tk_grid_result result = {0};
    observer_box_ref(observer);
    @autoreleasepool {
        struct app_metal_acquire_state state = {
            .renderer = renderer,
            .base_drawable = base_drawable,
            .pixels = pixels,
            .refresh_ns = refresh_ns,
            .observer = observer,
        };
        wui_tk_framebuffer fb = {
            .history = history,
            .drawable = NULL,
            .size = pixels,
            .acquire = acquire_app_metal_drawable,
            .acquire_ud = &state,
        };
        result = wui_tk_renderer_draw_grid(renderer, &fb, frame);
        [state.drawable release];
        state.drawable = nil;
    }
    observer_box_unref(observer);
    return result;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
