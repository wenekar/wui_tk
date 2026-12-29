#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CABase.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>

#include <math.h>

#include <yasl/yasl.h>

#include "host/yasl/gpu_surface_internal.h"
#include "host/yasl/internal.h"
#include "wui_tk/gpu.h"
#include "wui_tk/platform.h"

void *wui_tk_yasl_gpu_attach(struct yasl_surface *s, void *device)
{
    const wui_tk_gpu_native_handles *handles = device;
    if (!handles || handles->backend != WUI_TK_GPU_BACKEND_METAL ||
        !handles->metal_device) {
        return NULL;
    }
    CAMetalLayer *layer = (CAMetalLayer *)yasl_metal_get_layer(s);
    if (!layer) {
        return NULL;
    }
    layer.device = (__bridge id<MTLDevice>)handles->metal_device;
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    /* Keep framebufferOnly enabled (Apple's recommended default) so Apple
     * Silicon TBDR framebuffer compression remains active and Metal skips the
     * full-surface retained copy blit. */
    layer.framebufferOnly = YES;
    /* Use triple buffering (Apple's default of three drawables). Under
     * WindowServer compositing, one drawable is on screen and one is queued
     * for the next refresh; forcing two drawables stalls [layer nextDrawable]
     * on the main thread for 7-9 ms on every continuous animation frame at
     * 100-120 Hz, exhausting the frame budget and dropping refreshes. */
    layer.maximumDrawableCount = 3;
    return layer;
}

void wui_tk_yasl_gpu_detach(void *layer, struct yasl_surface *s)
{
    (void)layer;
    (void)s;
}

static bool in_live_resize(struct yasl_surface *s)
{
    struct yasl_native native = {0};
    if (yasl_surface_get_native(s, &native) != 0 || !native.ns_view) {
        return false;
    }
    return ((NSView *)native.ns_view).inLiveResize;
}

/*
 * One reference of a present watch and an optional observer box, held by one
 * presented handler. A block retains the object that it captures when the
 * display copies it, and the display releases that object when it drops the
 * block. Both objects therefore outlive the window and host that reported them,
 * and the last report frees them.
 */
@interface WuiTkWindowPresentRef : NSObject
{
    wui_tk_yasl_present_watch *watch;
    wui_tk_yasl_observer_box *observer;
}
- (instancetype)initWithWatch:(wui_tk_yasl_present_watch *)w
                     observer:(wui_tk_yasl_observer_box *)obs;
- (wui_tk_yasl_present_watch *)presentWatch;
- (wui_tk_yasl_observer_box *)observerBox;
@end

@implementation WuiTkWindowPresentRef
- (instancetype)initWithWatch:(wui_tk_yasl_present_watch *)w
                     observer:(wui_tk_yasl_observer_box *)obs
{
    self = [super init];
    if (self) {
        watch = wui_tk_yasl_present_watch_ref(w);
        observer = wui_tk_yasl_observer_box_ref(obs);
    }
    return self;
}
- (wui_tk_yasl_present_watch *)presentWatch
{
    return watch;
}
- (wui_tk_yasl_observer_box *)observerBox
{
    return observer;
}
- (void)dealloc
{
    wui_tk_yasl_present_watch_unref(watch);
    wui_tk_yasl_observer_box_unref(observer);
    [super dealloc];
}
@end

/* The values that one presented handler reports. The handler copies them, so
 * it holds no pointer to the frame, the window, or the layer. */
struct present_report {
    /* Token returned by observer->begin_present(), or 0. */
    uint64_t token;
    uint32_t refresh_ns;
    uint32_t flags;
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

/*
 * Runs on the display thread when the drawable is presented or discarded. It
 * reads the copied report, present watch, and detached-safe observer box only,
 * so a closed window or destroyed host costs nothing and no main-thread API
 * runs here.
 */
static void report_presented(
    wui_tk_yasl_present_watch *presents,
    wui_tk_yasl_observer_box *observer,
    struct present_report report,
    id<MTLDrawable> drawable)
{
    uint64_t received_ns = yasl_time_ns();
    uint64_t presented_ns = darwin_host_time_ns(
        drawable.presentedTime, darwin_host_time_offset_ns(received_ns));
    /* A discarded frame reached no display, so it is not a presentation. */
    if (presented_ns) {
        wui_tk_yasl_present_watch_note_presented(presents);
    }
    if (observer) {
        wui_tk_host_presentation info = {
            .token = report.token,
            .presented_ns = presented_ns,
            .received_ns = received_ns,
            .refresh_ns = report.refresh_ns,
            .flags = report.flags,
            .discarded = presented_ns == 0u,
        };
        wui_tk_yasl_observer_box_on_presented(observer, &info);
    }
}

/* One drawable for one frame. A second call gives the drawable of the first,
 * so a frame submits once. */
struct acquire_state {
    CAMetalLayer *layer;
    struct yasl_surface *surface;
    wui_tk_yasl_gpu_watch watch;
    /* The layer paces its presentation at a display refresh. */
    bool paced;
    /* The window permits unpaced/immediate presentation (VSync disabled). */
    bool allow_tearing;
    id<CAMetalDrawable> drawable;
    wui_tk_gpu_target_desc target_desc;
};

/* Attaches the presented handler of the frame. The observer token is captured
 * here, on the thread that submits the frame, so feedback that arrives late or
 * out of order cannot complete another sample. Startup frames where
 * begin_present() returns 0 still attach the handler and deliver on_presented(). */
static void watch_presented(struct acquire_state *state)
{
    wui_tk_yasl_observer_box *observer =
        state->watch.sample ? state->watch.observer : NULL;
    /* Retain the observer box before begin_present() so a re-entrant
     * wui_tk_yasl_host_set_observer() cannot free the box before the
     * presented handler captures it. */
    WuiTkWindowPresentRef *ref =
        [[WuiTkWindowPresentRef alloc] initWithWatch:state->watch.presents
                                            observer:observer];
    if (!ref) {
        return;
    }
    wui_tk_yasl_observer_box *held = [ref observerBox];
    uint64_t interval_ns = yasl_surface_frame_interval_ns(state->surface);
    struct present_report report = {
        .token = held ? wui_tk_yasl_observer_box_begin_present(held) : 0u,
        .refresh_ns = interval_ns > UINT32_MAX ? UINT32_MAX : (uint32_t)interval_ns,
        .flags = state->paced ? WUI_TK_HOST_PRESENT_VSYNC : 0u,
    };
    id<MTLDrawable> drawable = state->drawable;
    [drawable addPresentedHandler:^(id<MTLDrawable> presented) {
        report_presented([ref presentWatch], [ref observerBox], report, presented);
    }];
    [ref release];
}

/* Acquires and retains the next CAMetalDrawable for the current frame. */
static void *acquire_drawable(void *ud)
{
    struct acquire_state *state = ud;
    if (!state->drawable) {
        state->drawable = [[state->layer nextDrawable] retain];
        if (state->drawable) {
            watch_presented(state);
        }
    }
    if (!state->drawable) {
        return NULL;
    }
    state->target_desc = (wui_tk_gpu_target_desc){
        .metal_layer = (__bridge void *)state->layer,
        .userdata = (__bridge void *)state->drawable,
        .allow_tearing = state->allow_tearing,
    };
    return &state->target_desc;
}

bool wui_tk_yasl_gpu_draw(
    void *layer,
    struct yasl_surface *s,
    wui_tk_yasl_gpu_watch watch,
    bool transaction,
    wui_tk_yasl_gpu_draw_fn draw,
    void *ud)
{
    CAMetalLayer *metal = (CAMetalLayer *)layer;
    if (!metal) {
        return false;
    }
    CGSize size = metal.drawableSize;
    if (!isfinite(size.width) || !isfinite(size.height) ||
        size.width < 1.0 || size.height < 1.0 ||
        size.width > (double)INT32_MAX || size.height > (double)INT32_MAX) {
        return false;
    }
    wui_tk_vec2i canvas = { .x = (int32_t)size.width, .y = (int32_t)size.height };
    transaction = transaction || in_live_resize(s);
    wui_tk_yasl_window *w = s ? (wui_tk_yasl_window *)yasl_surface_get_userdata(s) : NULL;
    bool has_window = w && w->surface == s;
    @autoreleasepool {
        if (has_window) {
            BOOL want_sync = w->unpaced ? NO : YES;
            if (metal.displaySyncEnabled != want_sync) {
                metal.displaySyncEnabled = want_sync;
            }
        }
        bool allow_tearing = has_window ? w->unpaced : !metal.displaySyncEnabled;
        metal.presentsWithTransaction = transaction;
        /* The frame data is built against the size of the next drawable. The
         * backend takes the drawable when it encodes, and it drops the frame
         * when the drawable has another size. */
        struct acquire_state state = {
            .layer = metal,
            .surface = s,
            .watch = watch,
            /* A paced layer presents at a display refresh. A live resize
             * presents inside the Core Animation transaction, so that frame
             * waits for no refresh. */
            .paced = metal.displaySyncEnabled && !transaction,
            .allow_tearing = allow_tearing,
        };
        wui_tk_yasl_gpu_frame frame = {
            .drawable = NULL,
            .size = canvas,
            .transaction = transaction,
            .unpaced = allow_tearing,
            .acquire = acquire_drawable,
            .acquire_ud = &state,
        };
        draw(&frame, ud);
        if (state.drawable && transaction) {
            [CATransaction flush];
        }
        /* The frame is submitted or dropped, and the layer keeps a drawable that
         * a display still needs. Drop the reference of the frame once. */
        [state.drawable release];
        state.drawable = nil;
        frame.drawable = NULL;
    }
    return true;
}

static const char kCursorOverlayKey;

@interface WuiTkYaslCursorOverlay : NSObject
@property (nonatomic, assign) CALayer *layer;
@property (nonatomic, assign) BOOL hasContent;
@property (nonatomic, assign) BOOL isBitmap;
@property (nonatomic, assign) uint64_t contentKey;
@property (nonatomic, assign) uint32_t solidColor;
@end

@implementation WuiTkYaslCursorOverlay
- (void)dealloc
{
    [_layer removeFromSuperlayer];
    [_layer release];
    _layer = nil;
    [super dealloc];
}
@end

static NSView *surface_ns_view(struct yasl_surface *s)
{
    if (!s) {
        return nil;
    }
    struct yasl_native native = {0};
    if (yasl_surface_get_native(s, &native) != 0 || !native.ns_view) {
        return nil;
    }
    return (NSView *)native.ns_view;
}

static WuiTkYaslCursorOverlay *cursor_overlay_get(NSView *view, bool create)
{
    WuiTkYaslCursorOverlay *ov =
        objc_getAssociatedObject(view, &kCursorOverlayKey);
    if (ov || !create) {
        return ov;
    }
    CALayer *root = view.layer;
    if (!root) {
        return nil;
    }
    ov = [[WuiTkYaslCursorOverlay alloc] init];
    CALayer *layer = [[CALayer layer] retain];
    layer.actions = @{
        @"hidden": [NSNull null],
        @"frame": [NSNull null],
        @"bounds": [NSNull null],
        @"position": [NSNull null],
        @"contents": [NSNull null],
        @"backgroundColor": [NSNull null],
    };
    layer.autoresizingMask = kCALayerMaxXMargin | kCALayerMinYMargin;
    layer.hidden = YES;
    ov.layer = layer;
    [root addSublayer:layer];
    objc_setAssociatedObject(
        view, &kCursorOverlayKey, ov, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    [ov release];
    return ov;
}

bool wui_tk_yasl_gpu_cursor_supported(struct yasl_surface *s)
{
    NSView *view = surface_ns_view(s);
    return view != nil && view.layer != nil;
}

bool wui_tk_yasl_gpu_set_cursor(
    struct yasl_surface *s,
    bool active,
    bool visible,
    wui_tk_rect2i rect,
    uint32_t color,
    const uint32_t *pixels,
    uint64_t key)
{
    NSView *view = surface_ns_view(s);
    CALayer *root = view ? view.layer : nil;
    if (!root) {
        return false;
    }
    WuiTkYaslCursorOverlay *ov = cursor_overlay_get(view, active);
    if (!ov) {
        return false;
    }

    @autoreleasepool {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        if (!active || rect.width <= 0 || rect.height <= 0) {
            ov.layer.hidden = YES;
            [CATransaction commit];
            return active == false;
        }
        if (ov.layer.superlayer != root) {
            [root addSublayer:ov.layer];
        }

        CGFloat scale = root.contentsScale > 0.0
            ? root.contentsScale
            : (view.window ? view.window.backingScaleFactor : 1.0);
        if (scale < 1.0) {
            scale = 1.0;
        }
        CGFloat x = (CGFloat)rect.x / scale;
        CGFloat w = (CGFloat)rect.width / scale;
        CGFloat h = (CGFloat)rect.height / scale;
        CGFloat y = root.bounds.size.height - ((CGFloat)rect.y + (CGFloat)rect.height) / scale;
        ov.layer.contentsScale = scale;
        ov.layer.frame = CGRectMake(x, y, w, h);

        if (pixels) {
            /* Key 0 names no pixels, so it never matches the last upload. */
            if (!key || !ov.hasContent || !ov.isBitmap || ov.contentKey != key) {
                NSData *data = [NSData dataWithBytes:pixels
                                              length:(NSUInteger)rect.width * (NSUInteger)rect.height * 4];
                CGDataProviderRef prov =
                    CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
                CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                CGImageRef img = prov && srgb
                    ? CGImageCreate(
                          (size_t)rect.width, (size_t)rect.height, 8, 32,
                          (size_t)rect.width * 4, srgb,
                          kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaPremultipliedFirst,
                          prov, NULL, false, kCGRenderingIntentDefault)
                    : NULL;
                ov.layer.backgroundColor = NULL;
                ov.layer.contents = img ? (__bridge id)img : nil;
                ov.layer.opaque = YES;
                if (img) CGImageRelease(img);
                if (srgb) CGColorSpaceRelease(srgb);
                if (prov) CGDataProviderRelease(prov);
                ov.hasContent = img != NULL;
                ov.isBitmap = YES;
                ov.contentKey = key;
            }
        } else if (!ov.hasContent || ov.isBitmap || ov.solidColor != color) {
            CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            CGFloat rgba[4] = {
                (CGFloat)((color >> 16) & 0xff) / 255.0,
                (CGFloat)((color >> 8) & 0xff) / 255.0,
                (CGFloat)(color & 0xff) / 255.0,
                (CGFloat)((color >> 24) & 0xff) / 255.0,
            };
            CGColorRef cg = srgb ? CGColorCreate(srgb, rgba) : NULL;
            ov.layer.contents = nil;
            ov.layer.backgroundColor = cg;
            ov.layer.opaque = (color >> 24) == 0xff;
            if (cg) CGColorRelease(cg);
            if (srgb) CGColorSpaceRelease(srgb);
            ov.hasContent = cg != NULL;
            ov.isBitmap = NO;
            ov.solidColor = color;
        }
        ov.layer.hidden = !visible;
        [CATransaction commit];
    }
    return true;
}

bool wui_tk_yasl_gpu_set_cursor_visible(struct yasl_surface *s, bool visible)
{
    NSView *view = surface_ns_view(s);
    WuiTkYaslCursorOverlay *ov = view ? cursor_overlay_get(view, false) : nil;
    if (!ov || !ov.layer || !ov.hasContent) {
        return false;
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    ov.layer.hidden = !visible;
    [CATransaction commit];
    return true;
}

void wui_tk_yasl_gpu_clear_cursor(struct yasl_surface *s)
{
    NSView *view = surface_ns_view(s);
    if (!view) {
        return;
    }
    objc_setAssociatedObject(
        view, &kCursorOverlayKey, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}
