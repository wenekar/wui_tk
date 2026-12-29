#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CABase.h>
#import <QuartzCore/CAMetalLayer.h>

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "wui_tk/host_spi.h"
#include "wui_tk/types.h"

struct metal_pending_present {
    struct metal_pending_present *prev;
    struct metal_pending_present *next;
    uint64_t token;
    uint32_t refresh_ns;
    bool linked;
};

struct wui_tk_host_metal_observer_box {
    pthread_mutex_t lock;
    _Atomic unsigned refs;
    bool active;
    wui_tk_host_observer observer;
    struct metal_pending_present *pending_head;
    struct metal_pending_present *pending_tail;
};

static void pending_unlink_locked(
    wui_tk_host_metal_observer_box *box,
    struct metal_pending_present *node)
{
    if (!node->linked) {
        return;
    }
    if (node->prev) {
        node->prev->next = node->next;
    } else {
        box->pending_head = node->next;
    }
    if (node->next) {
        node->next->prev = node->prev;
    } else {
        box->pending_tail = node->prev;
    }
    node->prev = NULL;
    node->next = NULL;
    node->linked = false;
}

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
    /* Synchronize with display-thread presented handlers, flush any pending tracked
     * frames as WUI_TK_HOST_PRESENT_UNTRACKED, and clear the observer so the caller
     * can release observer->userdata as soon as the window closes. */
    pthread_mutex_lock(&box->lock);
    while (box->pending_head) {
        struct metal_pending_present *node = box->pending_head;
        uint64_t token = node->token;
        uint32_t refresh_ns = node->refresh_ns;
        pending_unlink_locked(box, node);
        if (box->active && box->observer.on_presented) {
            wui_tk_host_presentation info = {
                .token = token,
                .presented_ns = 0u,
                .received_ns = wui_tk_time_now_ns(),
                .refresh_ns = refresh_ns,
                .flags = WUI_TK_HOST_PRESENT_UNTRACKED,
                .discarded = true,
            };
            box->observer.on_presented(box->observer.userdata, &info);
        }
    }
    box->active = false;
    box->observer = (wui_tk_host_observer){0};
    pthread_mutex_unlock(&box->lock);
    observer_box_unref(box);
}

#ifdef WUI_TK_ENABLE_CELL_GRID

static void pending_link_locked(
    wui_tk_host_metal_observer_box *box,
    struct metal_pending_present *node,
    uint64_t token,
    uint32_t refresh_ns)
{
    node->token = token;
    node->refresh_ns = refresh_ns;
    node->prev = box->pending_tail;
    node->next = NULL;
    node->linked = true;
    if (box->pending_tail) {
        box->pending_tail->next = node;
    } else {
        box->pending_head = node;
    }
    box->pending_tail = node;
}

static wui_tk_host_metal_observer_box *observer_box_ref(
    wui_tk_host_metal_observer_box *box)
{
    if (box) {
        atomic_fetch_add_explicit(&box->refs, 1u, memory_order_relaxed);
    }
    return box;
}

static bool observer_box_begin_present(
    wui_tk_host_metal_observer_box *box,
    uint64_t *out_token)
{
    if (!box) {
        return false;
    }
    pthread_mutex_lock(&box->lock);
    bool active = box->active;
    uint64_t (*fn)(void *) = active ? box->observer.begin_present : NULL;
    void *ud = box->observer.userdata;
    pthread_mutex_unlock(&box->lock);
    if (!active) {
        return false;
    }
    *out_token = fn ? fn(ud) : 0u;
    return true;
}

static void observer_box_report_pending(
    wui_tk_host_metal_observer_box *box,
    struct metal_pending_present *node,
    const wui_tk_host_presentation *info)
{
    if (!box || !node || !info) {
        return;
    }
    pthread_mutex_lock(&box->lock);
    if (node->linked) {
        pending_unlink_locked(box, node);
        if (box->active && box->observer.on_presented) {
            box->observer.on_presented(box->observer.userdata, info);
        }
    }
    pthread_mutex_unlock(&box->lock);
}

static void observer_box_report_untracked(
    wui_tk_host_metal_observer_box *box,
    struct metal_pending_present *node)
{
    if (!box || !node) {
        return;
    }
    pthread_mutex_lock(&box->lock);
    if (node->linked) {
        uint64_t token = node->token;
        uint32_t refresh_ns = node->refresh_ns;
        pending_unlink_locked(box, node);
        if (box->active && box->observer.on_presented) {
            wui_tk_host_presentation info = {
                .token = token,
                .presented_ns = 0u,
                .received_ns = wui_tk_time_now_ns(),
                .refresh_ns = refresh_ns,
                .flags = WUI_TK_HOST_PRESENT_UNTRACKED,
                .discarded = true,
            };
            box->observer.on_presented(box->observer.userdata, &info);
        }
    }
    pthread_mutex_unlock(&box->lock);
}

/* Retains one observer-box reference for the lifetime of a Metal presented
 * handler block so late display callbacks never touch freed window state.
 * Embeds the pending-list node for that tracked frame. */
@interface WuiTkAppMetalObserverRef : NSObject
{
    wui_tk_host_metal_observer_box *box;
    struct metal_pending_present pending;
}
- (instancetype)initWithBox:(wui_tk_host_metal_observer_box *)observerBox;
- (wui_tk_host_metal_observer_box *)observerBox;
- (struct metal_pending_present *)pendingNode;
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
- (struct metal_pending_present *)pendingNode
{
    return &pending;
}
- (void)dealloc
{
    /* Acquire box->lock before [super dealloc] frees self so detach() never reads a
     * freed node, and report WUI_TK_HOST_PRESENT_UNTRACKED if Core Animation releases
     * the drawable without running its presented handler. */
    observer_box_report_untracked(box, &pending);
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
    WuiTkAppMetalObserverRef *pending_ref;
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
    if (!(seconds > 0.0) || !isfinite(ns) || ns <= 0.0 || ns >= 18446744073709551616.0) {
        return 0u;
    }
    return (uint64_t)(ns + 0.5);
}

static void report_app_presented(
    WuiTkAppMetalObserverRef *ref,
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
    observer_box_report_pending([ref observerBox], [ref pendingNode], &info);
}

static void *acquire_app_metal_drawable(void *ud)
{
    struct app_metal_acquire_state *state = ud;
    if (!state->drawable) {
        if (!state->base_drawable || !state->base_drawable->metal_layer ||
            state->pixels.x <= 0 || state->pixels.y <= 0) {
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
                uint64_t token = 0u;
                if (observer_box_begin_present(held, &token)) {
                    bool tracked = false;
                    pthread_mutex_lock(&held->lock);
                    if (held->active) {
                        pending_link_locked(held, [ref pendingNode], token, state->refresh_ns);
                        tracked = true;
                    }
                    pthread_mutex_unlock(&held->lock);
                    if (tracked) {
                        struct app_metal_present_report report = {
                            .token = token,
                            .refresh_ns = state->refresh_ns,
                            .flags = layer.displaySyncEnabled ? WUI_TK_HOST_PRESENT_VSYNC : 0u,
                        };
                        id<MTLDrawable> drawable = state->drawable;
                        [drawable addPresentedHandler:^(id<MTLDrawable> presented) {
                            report_app_presented(ref, report, presented);
                        }];
                        state->pending_ref = [ref retain];
                    }
                }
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
    if (!renderer || !frame || !base_drawable || !base_drawable->metal_layer ||
        pixels.x <= 0 || pixels.y <= 0) {
        return result;
    }
    observer_box_ref(observer);
    @autoreleasepool {
        struct app_metal_acquire_state state = {
            .renderer = renderer,
            .base_drawable = base_drawable,
            .pixels = pixels,
            .refresh_ns = refresh_ns,
            .observer = observer,
        };
        CAMetalLayer *layer = base_drawable ? (__bridge CAMetalLayer *)base_drawable->metal_layer : nil;
        wui_tk_framebuffer fb = {
            .history = history,
            .drawable = NULL,
            .size = pixels,
            .acquire = acquire_app_metal_drawable,
            .acquire_ud = &state,
            .unpaced = layer && (base_drawable->allow_tearing || !layer.displaySyncEnabled),
        };
        result = wui_tk_renderer_draw_grid(renderer, &fb, frame);
        if (!result.presented && state.pending_ref) {
            observer_box_report_untracked([state.pending_ref observerBox],
                                          [state.pending_ref pendingNode]);
        }
        [state.pending_ref release];
        state.pending_ref = nil;
        [state.drawable release];
        state.drawable = nil;
    }
    observer_box_unref(observer);
    return result;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
