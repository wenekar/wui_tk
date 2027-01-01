/* Public-API wire tests for Wayland GL swaps on a rendering thread and the owner thread that
 * runs concurrently with them. While EGL blocks a swap, as Mesa's eglSwapBuffers does when the
 * compositor withholds the frame callback of a hidden surface, the owner thread still
 * dispatches configure, frame callback, and output events, resizes the surface, and destroys
 * the globals that a swap uses when the compositor removes them. A removal of a global that
 * arrives while a swap uses that global, and an announcement of a global that arrives while a
 * swap reads the globals, wait for the swap. The geometry cases check that each commit that
 * acknowledges a configure or carries a new scale or viewport destination carries a buffer of
 * that geometry: the mock EGL, like Mesa, gives a frame its back buffer at the first draw after
 * the previous swap, so a swap resizes the wl_egl_window after its eglSwapBuffers and the next
 * swap sends the new geometry. Run a single case by passing its name as the only argument. */
#define _GNU_SOURCE

#include "mock_compositor.h"
#include "yasl/yasl.h"

#if defined(YASL_HAS_WAYLAND_EGL) && !YASL_HAS_WAYLAND_EGL
#include <stdio.h>

int main(void)
{
    printf("SKIP: YASL built without Wayland EGL support\n");
    return 77;
}
#else

#include "mock_egl.h"

#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client-core.h>

/* The owner thread must finish each step long before this bound; a step that waits for the
 * blocked swap fails instead of hanging the test. */
#define WATCHDOG_MS 5000
/* A removal of a global that a paused swap uses waits for the swap, so a helper thread
 * resumes the swap after this delay if the removal has not returned by then; no assertion
 * depends on the delay. */
#define RESUME_MS 15

static _Thread_local bool t_rendering;

/* The pause point for remove_in_use and add_in_use: the first wl_proxy_get_version call that
 * the rendering thread makes on a proxy of g_pause_class waits until resume_swap(). The
 * generated request stubs call wl_proxy_get_version on the proxy that they marshal on, after
 * reading the proxy pointer, so the swap pauses between its read of a proxy and its request. */
static pthread_mutex_t g_pause_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_pause_cond = PTHREAD_COND_INITIALIZER;
static const char *g_pause_class;
static bool g_paused, g_resumed;
static _Atomic uintptr_t g_real_get_version;

/* The interposer is hidden, so only the static libyasl and this test bind to it. */
__attribute__((visibility("hidden")))
uint32_t wl_proxy_get_version(struct wl_proxy *proxy)
{
    uintptr_t addr = atomic_load(&g_real_get_version);
    if (!addr) {
        addr = (uintptr_t)dlsym(RTLD_NEXT, "wl_proxy_get_version");
        assert(addr);
        atomic_store(&g_real_get_version, addr);
    }
    union {
        uintptr_t u;
        uint32_t (*fn)(struct wl_proxy *);
    } real = {.u = addr};
    uint32_t version = real.fn(proxy);
    if (!t_rendering)
        return version;
    pthread_mutex_lock(&g_pause_mutex);
    if (g_pause_class && strcmp(wl_proxy_get_class(proxy), g_pause_class) == 0) {
        g_pause_class = NULL;
        g_paused = true;
        pthread_cond_broadcast(&g_pause_cond);
        while (!g_resumed)
            pthread_cond_wait(&g_pause_cond, &g_pause_mutex);
    }
    pthread_mutex_unlock(&g_pause_mutex);
    return version;
}

static void arm_pause(const char *proxy_class)
{
    pthread_mutex_lock(&g_pause_mutex);
    g_pause_class = proxy_class;
    g_paused = g_resumed = false;
    pthread_mutex_unlock(&g_pause_mutex);
}

static struct timespec deadline_after_ms(int timeout_ms)
{
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    return deadline;
}

static bool wait_paused(int timeout_ms)
{
    struct timespec deadline = deadline_after_ms(timeout_ms);
    pthread_mutex_lock(&g_pause_mutex);
    int rc = 0;
    while (!g_paused && rc != ETIMEDOUT)
        rc = pthread_cond_timedwait(&g_pause_cond, &g_pause_mutex, &deadline);
    bool paused = g_paused;
    pthread_mutex_unlock(&g_pause_mutex);
    return paused;
}

static void resume_swap(void)
{
    pthread_mutex_lock(&g_pause_mutex);
    g_resumed = true;
    pthread_cond_broadcast(&g_pause_cond);
    pthread_mutex_unlock(&g_pause_mutex);
}

/* Starts the mock compositor with cfg, or with frame callbacks that fire only when a case
 * sends them, so no owner-thread handler runs during a swap unless the case asks for it. In
 * every case the compositor raises the xdg_surface errors for a buffer before the first
 * acknowledgement and for a repeated or unknown serial. The mock EGL attaches a buffer of the
 * back buffer's size to each swap's commit. */
static struct mc *start_with(const struct mc_config *cfg)
{
    mock_egl_reset();
    struct mc_config c = cfg ? *cfg : (struct mc_config){.manual_frame_done = true};
    c.check_configure_serials = true;
    struct mc *mc = mc_start(&c);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    mock_egl.shm_name = mc_global_name(mc, MC_OBJ_SHM);
    assert(mock_egl.shm_name != 0);
    return mc;
}

static struct mc *start(void) { return start_with(NULL); }

static void stop(struct mc *mc)
{
    assert(mc_protocol_errors(mc) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
    assert(mock_egl.window_creates == mock_egl.window_destroys);
    assert(mock_egl.context_creates == mock_egl.context_destroys);
    assert(mock_egl.surface_creates == mock_egl.surface_destroys);
}

static yasl_surface *create_sized(struct mc *mc, size_t index, int width, int height,
                                  bool tearing)
{
    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "gl-swap", .width = width, .height = height, .type = YASL_SURFACE_GL,
        .tearing = tearing, .gl = {.major = 3, .minor = 3},
    });
    assert(s != NULL);
    assert(mc_wait_toplevel(mc, index, 0, NULL));
    assert(mc_display_roundtrip(s) == 0);
    mc_drain_events(NULL, 0, 0);
    return s;
}

static yasl_surface *create_window(struct mc *mc, bool tearing)
{
    return create_sized(mc, 0, 160, 120, tearing);
}

static void destroy_window(struct mc *mc, yasl_surface *s)
{
    mc_drain_events(NULL, 0, 0);
    assert(yasl_gl_make_current(NULL) == 0);
    assert(yasl_surface_destroy(s) == 0);
    stop(mc);
}

static struct mc_surface_info surface_info(struct mc *mc, yasl_surface *s)
{
    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, mc_surface_id(s), &si));
    return si;
}

/* Presents on the calling thread and waits until the swap's commit reaches the compositor.
 * Returns the request sequence number before the swap. */
static uint64_t present(struct mc *mc, yasl_surface *s, uint64_t token)
{
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_gl_make_current(s) == 0);
    assert(yasl_gl_present(s, token) == 0);
    assert(mc_wait_obj_request(mc, mc_surface_id(s), MC_OP_SURFACE_COMMIT, seq, 0, NULL));
    return seq;
}

struct swap_job {
    yasl_surface *surface;
    uint64_t token;
    int status;
    atomic_bool returned;
};

static void *swap_once(void *arg)
{
    struct swap_job *job = arg;
    t_rendering = true;
    job->status = yasl_gl_make_current(job->surface);
    if (!job->status)
        job->status = yasl_gl_present(job->surface, job->token);
    atomic_store(&job->returned, true);
    yasl_gl_make_current(NULL);
    return NULL;
}

struct commit_wait {
    uint32_t surface_id;
    uint32_t commits;
};

static bool committed(struct mc *mc, void *ud)
{
    const struct commit_wait *w = ud;
    struct mc_surface_info si = {0};
    return mc_get_surface(mc, w->surface_id, &si) && si.commit_count > w->commits;
}

/* Starts a swap on a rendering thread and waits until EGL blocks it after the swap's commit
 * reached the compositor. */
static void start_blocked_swap(struct mc *mc, yasl_surface *s, struct swap_job *job,
                               pthread_t *thread)
{
    struct commit_wait w = {mc_surface_id(s), surface_info(mc, s).commit_count};
    mock_egl.block_swap = true;
    assert(pthread_create(thread, NULL, swap_once, job) == 0);
    assert(mock_egl_wait_blocked(5000));
    assert(mc_wait_until(mc, committed, &w, 5000));
}

static void finish_swap(struct swap_job *job, pthread_t thread)
{
    mock_egl_release();
    assert(pthread_join(thread, NULL) == 0);
    mock_egl.block_swap = false;
    assert(job->status == 0);
}

struct watchdog {
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    bool done, fired;
};

static void *watch(void *arg)
{
    struct watchdog *wd = arg;
    struct timespec deadline = deadline_after_ms(WATCHDOG_MS);
    pthread_mutex_lock(&wd->mutex);
    int rc = 0;
    while (!wd->done && rc != ETIMEDOUT)
        rc = pthread_cond_timedwait(&wd->cond, &wd->mutex, &deadline);
    if (!wd->done) {
        wd->fired = true;
        mock_egl_release();
    }
    pthread_mutex_unlock(&wd->mutex);
    return NULL;
}

/* Runs step on the owner thread while EGL blocks job's swap, and requires step to finish
 * before the swap returns. */
static void run_during_swap(void (*step)(void *ud), void *ud, struct swap_job *job)
{
    struct watchdog wd = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false, false};
    pthread_t thread;
    assert(pthread_create(&thread, NULL, watch, &wd) == 0);
    step(ud);
    bool blocked = mock_egl_wait_blocked(0) && !atomic_load(&job->returned);
    pthread_mutex_lock(&wd.mutex);
    wd.done = true;
    pthread_cond_signal(&wd.cond);
    pthread_mutex_unlock(&wd.mutex);
    assert(pthread_join(thread, NULL) == 0);
    if (wd.fired || !blocked) {
        fprintf(stderr, "the owner thread waited for the blocked GL swap\n");
        abort();
    }
}

static void roundtrip_step(void *ud) { assert(mc_display_roundtrip(ud) == 0); }

static bool is_refresh(const yasl_event *ev, void *ud)
{
    return ev->type == YASL_EVENT_REFRESH && ev->surface == ud;
}

struct window_match {
    yasl_surface *surface;
    int width, height;
};

static bool is_window(const yasl_event *ev, void *ud)
{
    const struct window_match *m = ud;
    return ev->type == YASL_EVENT_WINDOW && ev->surface == m->surface &&
           ev->window.width == m->width && ev->window.height == m->height;
}

/* Draws a frame, as GL rendering does, presents it on the calling thread, and returns the
 * record of the commit that the swap made. */
static struct mc_commit_info frame(struct mc *mc, yasl_surface *s)
{
    uint32_t id = mc_surface_id(s);
    struct commit_wait w = {id, surface_info(mc, s).commit_count};
    assert(yasl_gl_make_current(s) == 0);
    mock_egl_draw();
    assert(yasl_gl_present(s, 0) == 0);
    assert(mc_wait_until(mc, committed, &w, 5000));
    assert(mc_protocol_errors(mc) == 0);
    struct mc_commit_info c;
    assert(mc_surface_commit_at(mc, id, w.commits, &c));
    assert(c.attached && c.buffer_id != 0);
    return c;
}

/* Requires that commit c carries a buffer of width x height and that a viewport destination
 * it carries matches that buffer at scale 1. */
static void expect_buffer(const struct mc_commit_info *c, int width, int height)
{
    assert(c->buffer_width == width && c->buffer_height == height);
    assert(!c->viewport_set || (c->viewport_w == width && c->viewport_h == height));
}

/* Presents a frame drawn into a buffer of the old size and requires the wl_egl_window to resize
 * to width x height right after that swap's eglSwapBuffers, without acknowledging a configure
 * or publishing a geometry in the swap's commit. */
static void expect_resize_after_swap(struct mc *mc, yasl_surface *s, int old_width,
                                     int old_height, int width, int height)
{
    int resizes = mock_egl.window_resizes;
    struct mc_commit_info c = frame(mc, s);
    expect_buffer(&c, old_width, old_height);
    assert(!c.acked && !c.viewport_set && !c.scale_set);
    assert(mock_egl.window_resizes == resizes + 1);
    assert(mock_egl.last_resize_width == width && mock_egl.last_resize_height == height);
    assert(mock_egl.last_resize_swap == mock_egl.swap_calls);
}

/* A frame callback that fires during the swap that requested it runs on the owner thread
 * without waiting for the swap, and the next swap requests a new one. */
static void test_frame_done(void)
{
    struct mc *mc = start();
    yasl_surface *s = create_window(mc, false);
    struct swap_job job = {.surface = s};
    pthread_t thread;
    start_blocked_swap(mc, s, &job, &thread);
    uint32_t frame_cb = surface_info(mc, s).last_frame_cb_id;
    assert(frame_cb != 0);
    assert(mc_send_frame_done(mc, frame_cb, 1000));
    run_during_swap(roundtrip_step, s, &job);
    yasl_event ev;
    assert(mc_wait_event_matching(&ev, is_refresh, s, 0));
    finish_swap(&job, thread);

    uint64_t seq = present(mc, s, 0);
    assert(mc_wait_obj_request(mc, mc_surface_id(s), MC_OP_SURFACE_FRAME, seq, 0, NULL));
    destroy_window(mc, s);
}

/* A configure that arrives during a swap runs on the owner thread without waiting for the
 * swap and reports the new size at once. The blocked swap already committed, and it resizes
 * the wl_egl_window when it returns, so the next frame is drawn at the new size and its swap
 * acknowledges the configure in the commit that carries that size. */
static void test_configure(void)
{
    struct mc *mc = start();
    yasl_surface *s = create_window(mc, false);
    struct mc_surface_info si = surface_info(mc, s);
    struct swap_job job = {.surface = s};
    pthread_t thread;
    start_blocked_swap(mc, s, &job, &thread);
    uint32_t serial = mc_next_serial(mc);
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 400, 300, NULL, 0, serial));
    run_during_swap(roundtrip_step, s, &job);
    struct window_match resized = {s, 400, 300};
    yasl_event ev;
    assert(mc_wait_event_matching(&ev, is_window, &resized, 0));
    int resizes = mock_egl.window_resizes;
    finish_swap(&job, thread);
    assert(mock_egl.window_resizes == resizes + 1);
    assert(mock_egl.last_resize_width == 400 && mock_egl.last_resize_height == 300);
    assert(mock_egl.last_resize_swap == mock_egl.swap_calls);
    assert(mc_display_roundtrip(s) == 0);
    assert(surface_info(mc, s).last_ack_serial != serial);

    struct mc_commit_info c = frame(mc, s);
    expect_buffer(&c, 400, 300);
    assert(c.acked && c.ack_serial == serial);
    assert(surface_info(mc, s).last_ack_serial == serial);
    destroy_window(mc, s);
}

static void request_size_step(void *ud) { assert(yasl_surface_request_size(ud, 300, 200) == 0); }

/* A size request during a swap returns without waiting for the swap and defers the resize of
 * the wl_egl_window, which the rendering thread uses, to the swap, which resizes it when
 * eglSwapBuffers returns. */
static void test_set_size(void)
{
    struct mc *mc = start();
    yasl_surface *s = create_window(mc, false);
    present(mc, s, 0);
    int resizes = mock_egl.window_resizes;
    struct swap_job job = {.surface = s};
    pthread_t thread;
    start_blocked_swap(mc, s, &job, &thread);
    run_during_swap(request_size_step, s, &job);
    struct window_match resized = {s, 300, 200};
    yasl_event ev;
    assert(mc_wait_event_matching(&ev, is_window, &resized, 0));
    assert(mock_egl.window_resizes == resizes);
    finish_swap(&job, thread);
    assert(mock_egl.window_resizes == resizes + 1);
    assert(mock_egl.last_resize_width == 300 && mock_egl.last_resize_height == 200);
    assert(mock_egl.last_resize_swap == mock_egl.swap_calls);
    struct mc_commit_info c = frame(mc, s);
    expect_buffer(&c, 300, 200);
    assert(c.viewport_set && !c.acked);
    destroy_window(mc, s);
}

/* Output events, which update the frame clock of the surface, run during a swap without
 * waiting for it. */
static void test_output(void)
{
    struct mc *mc = start();
    yasl_surface *s = create_window(mc, false);
    struct swap_job job = {.surface = s};
    pthread_t thread;
    start_blocked_swap(mc, s, &job, &thread);
    assert(mc_send_surface_leave(mc, mc_surface_id(s), 0));
    assert(mc_send_surface_enter(mc, mc_surface_id(s), 0));
    run_during_swap(roundtrip_step, s, &job);
    finish_swap(&job, thread);
    present(mc, s, 0);
    destroy_window(mc, s);
}

/* Sends a toplevel configure of width x height (0 lets the client pick) and returns its serial
 * once YASL dispatched it. When expect_width is nonzero, YASL must report a WINDOW event with
 * that logical size. */
static uint32_t configure(struct mc *mc, yasl_surface *s, int width, int height, int expect_width,
                          int expect_height)
{
    uint32_t serial = mc_next_serial(mc);
    assert(mc_send_toplevel_configure(mc, surface_info(mc, s).toplevel_id, width, height, NULL, 0,
                                      serial));
    assert(mc_display_roundtrip(s) == 0);
    if (expect_width) {
        struct window_match resized = {s, expect_width, expect_height};
        yasl_event ev;
        assert(mc_wait_event_matching(&ev, is_window, &resized, 0));
    }
    mc_drain_events(NULL, 0, 0);
    return serial;
}

/* The first frame acknowledges the initial configure with a buffer of the initial size. A
 * configure that changes the size reports the new size at once, but the frame drawn next still
 * has a buffer of the old size, so its commit neither acknowledges the configure nor sets the
 * new viewport destination; the swap resizes the wl_egl_window after eglSwapBuffers, and the
 * frame after it acknowledges the configure with a buffer of the new size. A configure that
 * preserves the size is acknowledged by the next frame without a resize. */
static void test_geometry_configure(void)
{
    struct mc *mc = start();
    yasl_surface *s = create_window(mc, false);
    struct mc_commit_info c = frame(mc, s);
    expect_buffer(&c, 160, 120);
    assert(c.acked && c.viewport_set);

    uint32_t serial = configure(mc, s, 400, 300, 400, 300);
    expect_resize_after_swap(mc, s, 160, 120, 400, 300);
    c = frame(mc, s);
    expect_buffer(&c, 400, 300);
    assert(c.acked && c.ack_serial == serial && c.viewport_set);

    int resizes = mock_egl.window_resizes;
    serial = configure(mc, s, 400, 300, 0, 0);
    c = frame(mc, s);
    expect_buffer(&c, 400, 300);
    assert(c.acked && c.ack_serial == serial);
    c = frame(mc, s);
    expect_buffer(&c, 400, 300);
    assert(!c.acked && !c.viewport_set);
    assert(mock_egl.window_resizes == resizes);
    destroy_window(mc, s);
}

/* A size request before the first frame does not change the buffer of that frame, which
 * acknowledges the initial configure with the initial size, so the compositor maps the surface
 * at the configured size; the next frame has the requested size and its viewport destination.
 * A later request takes effect the same way, one frame after the request. */
static void test_geometry_request_size(void)
{
    struct mc *mc = start();
    yasl_surface *s = create_window(mc, false);
    assert(yasl_surface_request_size(s, 300, 200) == 0);
    struct mc_commit_info c = frame(mc, s);
    expect_buffer(&c, 160, 120);
    assert(c.acked && c.viewport_set);
    assert(mock_egl.last_resize_width == 300 && mock_egl.last_resize_height == 200);
    assert(mock_egl.last_resize_swap == mock_egl.swap_calls);
    c = frame(mc, s);
    expect_buffer(&c, 300, 200);
    assert(!c.acked && c.viewport_set);

    assert(yasl_surface_request_size(s, 240, 180) == 0);
    expect_resize_after_swap(mc, s, 300, 200, 240, 180);
    c = frame(mc, s);
    expect_buffer(&c, 240, 180);
    assert(!c.acked && c.viewport_set);
    destroy_window(mc, s);
}

/* Without wp_viewporter, the compositor requires the buffer scale to divide the size of the
 * buffer that each commit carries. A scale change to 2 on a surface of odd size reports the
 * new geometry at once, but the frame drawn next still has the odd-sized buffer, so its commit
 * retains scale 1; the frame after the resize carries scale 2 with the doubled buffer and the
 * acknowledgement. A scale change that preserves the buffer size, from 2 back to 1 at twice the
 * logical size, applies with the next frame. */
static void test_geometry_scale(void)
{
    struct mc_config cfg = {
        .manual_frame_done = true, .no_viewporter = true, .no_fractional_scale = true,
        .check_buffer_scale = true,
    };
    struct mc *mc = start_with(&cfg);
    yasl_surface *s = create_sized(mc, 0, 161, 121, false);
    struct mc_commit_info c = frame(mc, s);
    expect_buffer(&c, 161, 121);
    assert(c.acked && c.buffer_scale == 1);

    uint32_t id = mc_surface_id(s);
    assert(mc_send_surface_preferred_scale(mc, id, 2));
    uint32_t serial = configure(mc, s, 0, 0, 161, 121);
    expect_resize_after_swap(mc, s, 161, 121, 322, 242);
    c = frame(mc, s);
    expect_buffer(&c, 322, 242);
    assert(c.scale_set && c.buffer_scale == 2 && c.acked && c.ack_serial == serial);

    int resizes = mock_egl.window_resizes;
    assert(mc_send_surface_preferred_scale(mc, id, 1));
    serial = configure(mc, s, 322, 242, 322, 242);
    c = frame(mc, s);
    expect_buffer(&c, 322, 242);
    assert(c.scale_set && c.buffer_scale == 1 && c.acked && c.ack_serial == serial);
    assert(mock_egl.window_resizes == resizes);
    assert(mc_display_roundtrip(s) == 0);

    /* A scale change alone still defers the EGL window resize to the swap. */
    assert(mc_send_surface_preferred_scale(mc, id, 2));
    assert(mc_display_roundtrip(s) == 0);
    mc_drain_events(NULL, 0, 0);
    assert(yasl_surface_get_info(s).scale == 2.0);
    expect_resize_after_swap(mc, s, 322, 242, 644, 484);
    c = frame(mc, s);
    expect_buffer(&c, 644, 484);
    assert(c.scale_set && c.buffer_scale == 2 && !c.acked);
    destroy_window(mc, s);
}

/* The compositor sends the initial configure only after surface_build_gl, at another size, as a
 * compositor that sends configures from its idle loop can. An xdg_surface must acknowledge a
 * configure before its first buffer, so the first frame acknowledges that configure with the
 * buffer and viewport destination of the initial size; the swap resizes the wl_egl_window after
 * eglSwapBuffers, and the next frame carries the configured size without a second
 * acknowledgement. A later configure that preserves the size is acknowledged by the next
 * frame. */
static void test_geometry_late_configure(void)
{
    struct mc_config cfg = {.manual_frame_done = true, .manual_configure = true};
    struct mc *mc = start_with(&cfg);
    yasl_surface *s = create_window(mc, false);
    assert(surface_info(mc, s).ack_count == 0);
    uint32_t serial = configure(mc, s, 400, 300, 400, 300);
    int resizes = mock_egl.window_resizes;
    struct mc_commit_info c = frame(mc, s);
    expect_buffer(&c, 160, 120);
    assert(c.acked && c.ack_serial == serial && c.viewport_set);
    assert(mock_egl.window_resizes == resizes + 1);
    assert(mock_egl.last_resize_width == 400 && mock_egl.last_resize_height == 300);
    assert(mock_egl.last_resize_swap == mock_egl.swap_calls);
    c = frame(mc, s);
    expect_buffer(&c, 400, 300);
    assert(!c.acked && c.viewport_set);

    serial = configure(mc, s, 0, 0, 0, 0);
    c = frame(mc, s);
    expect_buffer(&c, 400, 300);
    assert(c.acked && c.ack_serial == serial);
    assert(surface_info(mc, s).ack_count == 2);
    destroy_window(mc, s);
}

/* Without wp_viewporter, a preferred scale of 2 and the initial configure arrive after
 * surface_build_gl on a surface of odd size. The first frame acknowledges the configure with
 * the odd-sized buffer at scale 1, and the frame after the resize carries scale 2 with the
 * doubled buffer, so no commit pairs a scale with a buffer that it does not divide. */
static void test_geometry_late_scale(void)
{
    struct mc_config cfg = {
        .manual_frame_done = true, .manual_configure = true, .no_viewporter = true,
        .no_fractional_scale = true, .check_buffer_scale = true,
    };
    struct mc *mc = start_with(&cfg);
    yasl_surface *s = create_sized(mc, 0, 161, 121, false);
    assert(surface_info(mc, s).ack_count == 0);
    assert(mc_send_surface_preferred_scale(mc, mc_surface_id(s), 2));
    uint32_t serial = configure(mc, s, 0, 0, 161, 121);
    int resizes = mock_egl.window_resizes;
    struct mc_commit_info c = frame(mc, s);
    expect_buffer(&c, 161, 121);
    assert(c.acked && c.ack_serial == serial && c.buffer_scale == 1);
    assert(mock_egl.window_resizes == resizes + 1);
    assert(mock_egl.last_resize_width == 322 && mock_egl.last_resize_height == 242);
    assert(mock_egl.last_resize_swap == mock_egl.swap_calls);
    c = frame(mc, s);
    expect_buffer(&c, 322, 242);
    assert(c.scale_set && c.buffer_scale == 2 && !c.acked);
    assert(mc_display_roundtrip(s) == 0);
    destroy_window(mc, s);
}

struct global_case {
    enum mc_obj_kind kind;
    const char *interface;
    uint32_t version;
    bool tearing;
};

/* Globals that a GL swap uses. The interface name is also the proxy class at which
 * remove_in_use pauses the swap, and add_in_use announces the global again with the listed
 * version. Opcode 0 of each global is destroy, and opcode 1 is the request that a swap sends
 * on it. */
static const struct global_case g_globals[] = {
    {MC_OBJ_PRESENTATION, "wp_presentation", 3, false},
    {MC_OBJ_FIFO_MGR, "wp_fifo_manager_v1", 1, false},
    {MC_OBJ_COMMIT_TIMING_MGR, "wp_commit_timing_manager_v1", 1, false},
    {MC_OBJ_TEARING_MGR, "wp_tearing_control_manager_v1", 1, true},
};

static bool is_presented(const yasl_event *ev, void *ud)
{
    return ev->type == YASL_EVENT_PRESENTED && ev->present.token == *(const uint64_t *)ud;
}

static void expect_presented(uint64_t token, enum yasl_presented outcome)
{
    yasl_event ev;
    assert(mc_wait_event_matching(&ev, is_presented, &token, 0));
    assert(ev.action == (unsigned)outcome);
}

/* The compositor withdraws every global that a swap uses while EGL blocks a swap: the owner
 * thread destroys them without waiting for the swap, the blocked swap's feedback still
 * reports, and later swaps neither use the withdrawn globals nor create objects from them. */
static void test_remove_blocked(void)
{
    struct mc *mc = start();
    yasl_surface *s = create_window(mc, false);
    present(mc, s, 0);
    struct mc_surface_info before = surface_info(mc, s);
    assert(before.fifo_id != 0 && before.commit_timer_id != 0);

    struct swap_job job = {.surface = s, .token = 901};
    pthread_t thread;
    start_blocked_swap(mc, s, &job, &thread);
    struct mc_surface_info si = surface_info(mc, s);
    uint32_t fb = mc_surface_feedback_at(mc, si.surface_id, si.commit_count - 1);
    assert(fb != 0);
    uint32_t names[4];
    for (size_t i = 0; i < 4; i++) {
        names[i] = mc_global_name(mc, g_globals[i].kind);
        assert(names[i] != 0 && mc_send_global_remove(mc, names[i]));
    }
    run_during_swap(roundtrip_step, s, &job);
    finish_swap(&job, thread);
    /* The first roundtrip after the swap flushes the destroy requests. */
    assert(mc_display_roundtrip(s) == 0);
    for (size_t i = 0; i < 4; i++)
        assert(mc_global_destroy_count(mc, names[i]) == 1);

    assert(mc_send_presentation_presented(mc, fb, 1, 0, 16666667u, 1, 0));
    assert(mc_display_roundtrip(s) == 0);
    expect_presented(901, YASL_PRESENTED_SHOWN);
    uint64_t seq = present(mc, s, 902);
    expect_presented(902, YASL_PRESENTED_UNTRACKED);
    present(mc, s, 0);
    for (size_t i = 0; i < 4; i++)
        assert(mc_count_kind_requests(mc, g_globals[i].kind, 1, seq) == 0);
    struct mc_surface_info after = surface_info(mc, s);
    assert(after.fifo_create_count == before.fifo_create_count);
    assert(after.commit_timer_create_count == before.commit_timer_create_count);
    assert(after.tearing_create_count == before.tearing_create_count);
    destroy_window(mc, s);
}

struct resumer {
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    bool dispatched;
};

static void *resume_later(void *arg)
{
    struct resumer *r = arg;
    struct timespec deadline = deadline_after_ms(RESUME_MS);
    pthread_mutex_lock(&r->mutex);
    int rc = 0;
    while (!r->dispatched && rc != ETIMEDOUT)
        rc = pthread_cond_timedwait(&r->cond, &r->mutex, &deadline);
    pthread_mutex_unlock(&r->mutex);
    resume_swap();
    return NULL;
}

/* Dispatches the events that the compositor sent while job's swap is paused, resumes the swap
 * after RESUME_MS if the dispatch waits for it, and joins the swap's thread. */
static void dispatch_while_paused(yasl_surface *s, struct swap_job *job, pthread_t thread)
{
    struct resumer r = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false};
    pthread_t resumer;
    assert(pthread_create(&resumer, NULL, resume_later, &r) == 0);
    assert(mc_display_roundtrip(s) == 0);
    pthread_mutex_lock(&r.mutex);
    r.dispatched = true;
    pthread_cond_signal(&r.cond);
    pthread_mutex_unlock(&r.mutex);
    assert(pthread_join(resumer, NULL) == 0);
    assert(pthread_join(thread, NULL) == 0);
    assert(job->status == 0);
    assert(mc_display_roundtrip(s) == 0);
}

/* The compositor withdraws a global while a swap on a rendering thread has read it and is
 * about to send a request on it. The owner thread destroys the global only after the swap's
 * request, so the swap never sends a request on a destroyed proxy, and later swaps work
 * without the global. */
static void test_remove_in_use(void)
{
    for (size_t i = 0; i < sizeof(g_globals) / sizeof(g_globals[0]); i++) {
        const struct global_case *g = &g_globals[i];
        struct mc *mc = start();
        yasl_surface *s = create_window(mc, g->tearing);
        uint32_t name = mc_global_name(mc, g->kind);
        assert(name != 0);
        uint64_t seq = mc_req_seq(mc);

        arm_pause(g->interface);
        struct swap_job job = {.surface = s};
        pthread_t thread;
        assert(pthread_create(&thread, NULL, swap_once, &job) == 0);
        assert(wait_paused(5000));
        assert(mc_send_global_remove(mc, name));
        dispatch_while_paused(s, &job, thread);

        struct mc_req_view use, destroy;
        assert(mc_wait_request(mc, g->kind, 1, seq, 0, &use));
        assert(mc_wait_request(mc, g->kind, 0, seq, 0, &destroy));
        assert(use.seq < destroy.seq);
        assert(mc_global_destroy_count(mc, name) == 1);
        seq = present(mc, s, 0);
        present(mc, s, 0);
        assert(mc_count_kind_requests(mc, g->kind, 1, seq) == 0);
        destroy_window(mc, s);
    }
}

/* The compositor announces a withdrawn global again while a swap on a rendering thread reads
 * the globals and is about to send its fifo request. The owner thread binds the new global
 * only after that request, so the swap never reads a global while the owner thread binds it,
 * and later swaps request presentation feedback from a new wp_presentation. */
static void test_add_in_use(void)
{
    for (size_t i = 0; i < sizeof(g_globals) / sizeof(g_globals[0]); i++) {
        const struct global_case *g = &g_globals[i];
        struct mc *mc = start();
        yasl_surface *s = create_window(mc, false);
        present(mc, s, 0);
        uint32_t old_name = mc_global_name(mc, g->kind);
        assert(old_name != 0 && mc_send_global_remove(mc, old_name));
        assert(mc_display_roundtrip(s) == 0);
        assert(mc_display_roundtrip(s) == 0);
        assert(mc_global_destroy_count(mc, old_name) == 1);
        uint64_t seq = mc_req_seq(mc);

        arm_pause("wp_fifo_v1");
        struct swap_job job = {.surface = s};
        pthread_t thread;
        assert(pthread_create(&thread, NULL, swap_once, &job) == 0);
        assert(wait_paused(5000));
        uint32_t name = mc_add_global(mc, g->interface, g->version);
        assert(name != 0);
        dispatch_while_paused(s, &job, thread);

        struct mc_req_view use, bind;
        assert(mc_wait_request(mc, MC_OBJ_FIFO, MC_OP_FIFO_WAIT_BARRIER, seq, 0, &use));
        assert(mc_wait_request(mc, MC_OBJ_REGISTRY, 0, seq, 0, &bind));
        uint32_t bound = 0;
        memcpy(&bound, bind.args, sizeof(bound));
        assert(bound == name);
        assert(use.seq < bind.seq);
        seq = present(mc, s, 0);
        present(mc, s, 0);
        if (g->kind == MC_OBJ_PRESENTATION)
            assert(mc_count_kind_requests(mc, MC_OBJ_PRESENTATION, 1, seq) > 0);
        destroy_window(mc, s);
    }
}

struct stress_job {
    yasl_surface *surfaces[2];
    atomic_bool stop;
    atomic_int presents, failures;
};

static void *present_continuously(void *arg)
{
    struct stress_job *job = arg;
    uint64_t token = 1;
    while (!atomic_load(&job->stop)) {
        for (int i = 0; i < 2; i++) {
            if (yasl_gl_make_current(job->surfaces[i]) != 0) {
                atomic_fetch_add(&job->failures, 1);
                continue;
            }
            mock_egl_draw();
            if (yasl_gl_present(job->surfaces[i], token++) != 0)
                atomic_fetch_add(&job->failures, 1);
            else
                atomic_fetch_add(&job->presents, 1);
            nanosleep(&(struct timespec){.tv_nsec = 100000}, NULL);
        }
    }
    yasl_gl_make_current(NULL);
    return NULL;
}

/* A rendering thread presents two surfaces, one with tearing, while the owner thread, for a
 * bounded number of steps, dispatches configures, output and scale events, and the removal and
 * announcement of the globals that a swap uses, and requests size changes. The case exercises
 * the lock graph of gl_swap_mutex, gl_state_mutex, native_mutex, and fb_mutex under TSan and
 * ASan, and every viewport destination that a commit carries must match that commit's
 * buffer. */
static void test_stress(void)
{
    enum { STEPS = 60 };
    struct mc_config cfg = {0};
    struct mc *mc = start_with(&cfg);
    yasl_surface *a = create_sized(mc, 0, 160, 120, false);
    yasl_surface *b = create_sized(mc, 1, 160, 120, true);
    struct mc_surface_info sa = surface_info(mc, a), sb = surface_info(mc, b);
    struct stress_job job = {.surfaces = {a, b}};
    pthread_t thread;
    assert(pthread_create(&thread, NULL, present_continuously, &job) == 0);
    uint32_t names[4];
    for (size_t k = 0; k < 4; k++)
        assert((names[k] = mc_global_name(mc, g_globals[k].kind)) != 0);
    for (int i = 0; i < STEPS; i++) {
        int w = 200 + (i * 37) % 300, h = 150 + (i * 53) % 200;
        assert(mc_send_toplevel_configure(mc, (i & 1) ? sb.toplevel_id : sa.toplevel_id, w, h,
                                          NULL, 0, mc_next_serial(mc)));
        if (i % 3 == 0) {
            assert(mc_send_surface_leave(mc, sa.surface_id, 0));
            assert(mc_send_surface_enter(mc, sa.surface_id, 0));
        }
        if (i % 5 == 0) {
            assert(mc_send_output_scale(mc, 0, (i / 5) % 2 ? 2 : 1));
            assert(mc_send_output_mode(mc, 0, 1, 1920, 1080, (i / 5) % 2 ? 60000 : 144000));
            assert(mc_send_output_done(mc, 0));
        }
        if (i % 4 == 0)
            assert(yasl_surface_request_size((i & 2) ? a : b, 180 + i % 50, 140 + i % 40) == 0);
        if (i % 7 == 0) {
            size_t k = (size_t)(i / 7) % 4;
            if (names[k]) {
                assert(mc_send_global_remove(mc, names[k]));
                names[k] = 0;
            } else {
                assert((names[k] = mc_add_global(mc, g_globals[k].interface,
                                                 g_globals[k].version)) != 0);
            }
        }
        assert(mc_display_roundtrip(a) == 0);
        mc_drain_events(NULL, 0, 0);
        nanosleep(&(struct timespec){.tv_nsec = 500000}, NULL);
    }
    atomic_store(&job.stop, true);
    assert(pthread_join(thread, NULL) == 0);
    assert(atomic_load(&job.failures) == 0 && atomic_load(&job.presents) > 0);
    for (int i = 0; i < 2; i++) {
        uint32_t id = mc_surface_id(job.surfaces[i]);
        struct mc_commit_info c;
        for (size_t n = 0; mc_surface_commit_at(mc, id, n, &c); n++)
            assert(!c.viewport_set || !c.buffer_id ||
                   (c.viewport_w == c.buffer_width && c.viewport_h == c.buffer_height));
    }
    mc_drain_events(NULL, 0, 0);
    assert(yasl_surface_destroy(b) == 0);
    destroy_window(mc, a);
}

static const struct {
    const char *name;
    void (*run)(void);
} g_cases[] = {
    {"frame_done", test_frame_done},
    {"configure", test_configure},
    {"set_size", test_set_size},
    {"output", test_output},
    {"remove_blocked", test_remove_blocked},
    {"remove_in_use", test_remove_in_use},
    {"add_in_use", test_add_in_use},
    {"geometry_configure", test_geometry_configure},
    {"geometry_request_size", test_geometry_request_size},
    {"geometry_scale", test_geometry_scale},
    {"geometry_late_configure", test_geometry_late_configure},
    {"geometry_late_scale", test_geometry_late_scale},
    {"stress", test_stress},
};

int main(int argc, char **argv)
{
    /* libwayland retries a lost connection through WAYLAND_DISPLAY once WAYLAND_SOCKET is
     * consumed, so no case can reach the session's compositor. */
    setenv("WAYLAND_DISPLAY", "yasl-test-no-such-display", 1);
    int ran = 0;
    for (size_t i = 0; i < sizeof(g_cases) / sizeof(g_cases[0]); i++) {
        if (argc > 1 && strcmp(argv[1], g_cases[i].name) != 0)
            continue;
        g_cases[i].run();
        printf("gl_swap_concurrency: %s passed\n", g_cases[i].name);
        ran++;
    }
    if (!ran) {
        fprintf(stderr, "unknown case %s\n", argv[1]);
        return 2;
    }
    return 0;
}

#endif
