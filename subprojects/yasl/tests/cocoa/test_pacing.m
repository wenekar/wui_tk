#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

#include "common/backend.h"
#include "common/private_loop.h"
#include "common/private_native_cocoa.h"
#include "common/types.h"

#include <assert.h>
#include <stdint.h>

/*
 * Tests of Cocoa frame pacing, CPU frame submission, and Metal display sync.
 *
 * A surface that the application draws waits for a display tick, and the tick
 * answers its frame request without an interval timer. A CPU surface acquires,
 * discards, and commits frames through the single CPU presentation path. The
 * tearing option controls the display sync of a Metal layer.
 */

@interface NSView (YaslTestDisplayLink)
- (void)displayLinkFired:(id)link;
@end

struct state {
    struct yasl_private_display *display;
};

/* Frames that the system loop forced through the refresh callback. */
static unsigned refresh_calls;

static void refresh(yasl_surface *surface)
{
    (void)surface;
    refresh_calls++;
}

/* Answers the pending frame intent the way the screen does. */
static void tick_once(struct yasl_surface *surface)
{
    NSView *view = yasl_private_cocoa_surface_get_view(surface);
    assert(view);
    [view displayLinkFired:nil];
}

static void fill_framebuffer(const struct yasl_private_framebuffer *fb, uint32_t pixel)
{
    int stride_bytes = fb->stride_bytes ? fb->stride_bytes : fb->size.x * (int)sizeof(uint32_t);
    assert(stride_bytes >= fb->size.x * (int)sizeof(uint32_t));
    assert(stride_bytes % (int)sizeof(uint32_t) == 0);
    size_t stride = (size_t)stride_bytes / sizeof(uint32_t);
    for (int y = 0; y < fb->size.y; y++) {
        uint32_t *row = fb->pixels + (size_t)y * stride;
        for (int x = 0; x < fb->size.x; x++)
            row[x] = pixel;
    }
}

static struct yasl_surface *make_cpu_window(struct state *state, const char *title, bool tearing)
{
    struct yasl_private_window_spec spec = {
        .title = title,
        .size = {96, 64},
        .flags = YASL_PRIVATE_SURFACE_CPU,
        .tearing = tearing,
    };
    struct yasl_surface *surface =
        yasl_private_surface_create_toplevel(state->display, &spec);
    assert(surface);
    return surface;
}

static void test_cpu_commit(struct state *state, bool tearing)
{
    struct yasl_surface *surface = make_cpu_window(state, tearing ? "cpu-unpaced" : "cpu-paced",
                                                   tearing);
    const struct yasl_private_backend_ops *ops = surface->display->ops;
    assert(ops->surface_cpu_acquire && ops->surface_cpu_commit && ops->surface_cpu_discard);

    struct yasl_private_framebuffer fb = {0};
    assert(ops->surface_cpu_acquire(surface, &fb));
    assert(fb.pixels && fb.size.x > 0 && fb.size.y > 0);
    ops->surface_cpu_discard(surface);

    fb = (struct yasl_private_framebuffer){0};
    assert(ops->surface_cpu_acquire(surface, &fb));
    assert(fb.pixels && fb.size.x > 0 && fb.size.y > 0);
    fill_framebuffer(&fb, 0xff224466u);
    struct yasl_private_damage_list damage = {.n = -1};
    assert(ops->surface_cpu_commit(surface, &fb, &damage));
    assert(yasl_private_surface_timing(surface).last_present_ns > 0);

    surface->refresh_owed = false;
    yasl_private_surface_request_shown_frame(surface);
    yasl_private_surface_request_frame(surface);
    uint64_t deadline = yasl_private_loop_now_ns() + 2000000000ull;
    while (!surface->refresh_owed && yasl_private_loop_now_ns() < deadline) {
        yasl_loop_step(yasl_private_display_loop(state->display), 5);
        if (!surface->refresh_owed)
            tick_once(surface);
    }
    assert(surface->refresh_owed);
    yasl_private_surface_destroy(surface);
}

/* A window that the application draws itself: no CPU canvas, and a Metal
 * layer that the bridge claims. */
static struct yasl_surface *make_native_window(struct state *state, const char *title,
                                               bool tearing)
{
    struct yasl_private_window_spec spec = {
        .title = title, .size = {96, 64}, .external_gpu = true, .tearing = tearing,
    };
    struct yasl_surface *surface =
        yasl_private_surface_create_toplevel(state->display, &spec);
    assert(surface);
    return surface;
}

/* The refresh callback reports a frame that the system loop forces, as during a
 * live resize. A redraw request outside that loop must not use it: the REFRESH
 * event paces the draw of a surface that the application draws itself. */
static void test_native_redraw(struct state *state)
{
    struct yasl_surface *surface = make_native_window(state, "native", false);
    assert(surface->presenter != YASL_PRIVATE_PRESENTER_CPU);
    surface->refresh = refresh;
    state->display->modal = true;
    refresh_calls = 0;
    yasl_private_surface_schedule_redraw(surface);
    assert(refresh_calls == 0);
    state->display->modal = false;
    surface->refresh = NULL;
    yasl_private_surface_destroy(surface);
}

/* A display tick answers the frame intent of an application-drawn surface, in
 * the tick itself. No interval timer gates it. */
static void test_tick_delivery(struct state *state, bool tearing)
{
    struct yasl_surface *surface = make_native_window(state, "tick", tearing);
    /* No loop step runs between the request and the tick, so only the tick can
     * answer the request. */
    yasl_private_surface_request_shown_frame(surface);
    yasl_private_surface_request_frame(surface);
    assert(!surface->refresh_owed);
    tick_once(surface);
    assert(surface->refresh_owed);
    /* The next request waits for the next tick, and the interval fallback is
     * not armed for it. A real tick may answer the request first, so read the
     * timer only. */
    surface->refresh_owed = false;
    yasl_private_surface_request_shown_frame(surface);
    yasl_private_surface_request_frame(surface);
    assert(!surface->refresh_owed);
    yasl_loop_step(yasl_private_display_loop(state->display), 0);
    assert(surface->frame_timer == 0);
    if (!surface->refresh_owed) {
        tick_once(surface);
        assert(surface->refresh_owed);
    }
    yasl_private_surface_destroy(surface);
}

/* The tearing option is the presentation policy of the layer. */
static void test_display_sync(struct state *state)
{
    const bool tearing[] = {false, true};
    for (size_t i = 0; i < sizeof tearing / sizeof tearing[0]; i++) {
        struct yasl_surface *surface = make_native_window(state, "display sync", tearing[i]);
        CAMetalLayer *layer =
            (CAMetalLayer *)surface->display->ops->surface_get_metal_layer(surface);
        assert(layer);
        assert(layer.displaySyncEnabled == (tearing[i] ? NO : YES));
        yasl_private_surface_destroy(surface);
    }
}

int main(void)
{
    struct state state = {
        .display = yasl_private_display_open(NULL, &(struct yasl_private_display_spec){
            .backend = YASL_PRIVATE_BACKEND_COCOA,
        }),
    };
    assert(state.display);
    test_display_sync(&state);
    test_tick_delivery(&state, false);
    test_tick_delivery(&state, true);
    test_native_redraw(&state);
    test_cpu_commit(&state, false);
    test_cpu_commit(&state, true);
    yasl_private_display_close(state.display);
    return 0;
}
