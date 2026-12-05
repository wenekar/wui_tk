/* Public-API wire tests for Stage 6 Wayland protocol and behavior improvements. */
#define _GNU_SOURCE

#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if !defined(YASL_HAS_WAYLAND_EGL) || YASL_HAS_WAYLAND_EGL
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <wayland-egl.h>

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(disable_sanitizer_instrumentation)
#define NO_SAN __attribute__((disable_sanitizer_instrumentation))
#else
#define NO_SAN __attribute__((no_sanitize("address", "undefined", "thread")))
#endif
#else
#define NO_SAN __attribute__((no_sanitize_address, no_sanitize_undefined, no_sanitize("thread")))
#endif

static int g_mock_egl_handle;
static int g_mock_wl_egl_handle;

static const char *g_mock_egl_extensions = "";
static EGLenum g_mock_last_bound_api;
static EGLContext g_current_ctx_gl = EGL_NO_CONTEXT;
static EGLContext g_current_ctx_gles = EGL_NO_CONTEXT;
static EGLSurface g_current_surf_gl = EGL_NO_SURFACE;
static EGLSurface g_current_surf_gles = EGL_NO_SURFACE;

static int g_win_creates;
static int g_win_destroys;
static int g_win_resize_calls;
static int g_win_last_resize_w;
static int g_win_last_resize_h;
static int g_ctx_creates;
static int g_ctx_destroys;
static int g_surf_creates;
static int g_surf_destroys;
static int g_create_surf_calls;
static bool g_last_surf_had_colorspace;
static EGLint g_last_surf_colorspace_val;
static int g_swap_calls;
static uintptr_t g_handle_seq = 0x2000;

static void reset_mock_egl(const char *extensions)
{
    g_mock_egl_extensions = extensions ? extensions : "";
    g_mock_last_bound_api = 0;
    g_current_ctx_gl = EGL_NO_CONTEXT;
    g_current_ctx_gles = EGL_NO_CONTEXT;
    g_current_surf_gl = EGL_NO_SURFACE;
    g_current_surf_gles = EGL_NO_SURFACE;
    g_win_creates = 0;
    g_win_destroys = 0;
    g_win_resize_calls = 0;
    g_win_last_resize_w = 0;
    g_win_last_resize_h = 0;
    g_ctx_creates = 0;
    g_ctx_destroys = 0;
    g_surf_creates = 0;
    g_surf_destroys = 0;
    g_create_surf_calls = 0;
    g_last_surf_had_colorspace = false;
    g_last_surf_colorspace_val = 0;
    g_swap_calls = 0;
}

static EGLDisplay mock_egl_get_display(EGLNativeDisplayType dpy)
{
    (void)dpy;
    return (EGLDisplay)(uintptr_t)0x2001;
}

static EGLBoolean mock_egl_initialize(EGLDisplay dpy, EGLint *major, EGLint *minor)
{
    (void)dpy;
    if (major)
        *major = 1;
    if (minor)
        *minor = 5;
    return EGL_TRUE;
}

static EGLBoolean mock_egl_terminate(EGLDisplay dpy)
{
    (void)dpy;
    g_current_ctx_gl = EGL_NO_CONTEXT;
    g_current_ctx_gles = EGL_NO_CONTEXT;
    g_current_surf_gl = EGL_NO_SURFACE;
    g_current_surf_gles = EGL_NO_SURFACE;
    return EGL_TRUE;
}

static const char *mock_egl_query_string(EGLDisplay dpy, EGLint name)
{
    if (name == EGL_EXTENSIONS) {
        if (dpy == EGL_NO_DISPLAY)
            return "";
        return g_mock_egl_extensions ? g_mock_egl_extensions : "";
    }
    return "";
}

static EGLBoolean mock_egl_choose_config(EGLDisplay dpy, const EGLint *attrib_list,
                                         EGLConfig *configs, EGLint config_size,
                                         EGLint *num_config)
{
    (void)dpy;
    (void)attrib_list;
    if (!configs || config_size < 1 || !num_config)
        return EGL_FALSE;
    configs[0] = (EGLConfig)(++g_handle_seq);
    *num_config = 1;
    return EGL_TRUE;
}

static EGLBoolean mock_egl_bind_api(EGLenum api)
{
    g_mock_last_bound_api = api;
    return EGL_TRUE;
}

static EGLContext mock_egl_create_context(EGLDisplay dpy, EGLConfig config,
                                          EGLContext share_context, const EGLint *attrib_list)
{
    (void)dpy;
    (void)config;
    (void)share_context;
    (void)attrib_list;
    g_ctx_creates++;
    return (EGLContext)(++g_handle_seq);
}

static EGLSurface mock_egl_create_window_surface(EGLDisplay dpy, EGLConfig config,
                                                 EGLNativeWindowType win,
                                                 const EGLint *attrib_list)
{
    (void)dpy;
    (void)config;
    (void)win;
    g_create_surf_calls++;
    g_last_surf_had_colorspace = false;
    g_last_surf_colorspace_val = 0;
    if (attrib_list) {
        for (size_t i = 0; i < 64 && attrib_list[i] != EGL_NONE; i += 2) {
            if (attrib_list[i] == EGL_GL_COLORSPACE_KHR) {
                g_last_surf_had_colorspace = true;
                g_last_surf_colorspace_val = attrib_list[i + 1];
            }
        }
    }
    g_surf_creates++;
    return (EGLSurface)(++g_handle_seq);
}

static EGLBoolean mock_egl_destroy_context(EGLDisplay dpy, EGLContext ctx)
{
    (void)dpy;
    if (ctx != EGL_NO_CONTEXT) {
        if (g_current_ctx_gl == ctx)
            g_current_ctx_gl = EGL_NO_CONTEXT;
        if (g_current_ctx_gles == ctx)
            g_current_ctx_gles = EGL_NO_CONTEXT;
        g_ctx_destroys++;
    }
    return EGL_TRUE;
}

static EGLBoolean mock_egl_destroy_surface(EGLDisplay dpy, EGLSurface surf)
{
    (void)dpy;
    if (surf != EGL_NO_SURFACE) {
        if (g_current_surf_gl == surf)
            g_current_surf_gl = EGL_NO_SURFACE;
        if (g_current_surf_gles == surf)
            g_current_surf_gles = EGL_NO_SURFACE;
        g_surf_destroys++;
    }
    return EGL_TRUE;
}

static EGLint mock_egl_get_error(void)
{
    return EGL_SUCCESS;
}

static EGLContext mock_egl_get_current_context(void)
{
    if (g_mock_last_bound_api == EGL_OPENGL_ES_API)
        return g_current_ctx_gles;
    return g_current_ctx_gl;
}

static EGLSurface mock_egl_get_current_surface(EGLint readdraw)
{
    (void)readdraw;
    if (g_mock_last_bound_api == EGL_OPENGL_ES_API)
        return g_current_surf_gles;
    return g_current_surf_gl;
}

static EGLBoolean mock_egl_make_current(EGLDisplay dpy, EGLSurface draw,
                                        EGLSurface read, EGLContext ctx)
{
    (void)dpy;
    (void)read;
    if (g_mock_last_bound_api == EGL_OPENGL_ES_API) {
        g_current_ctx_gles = ctx;
        g_current_surf_gles = draw;
    } else {
        g_current_ctx_gl = ctx;
        g_current_surf_gl = draw;
    }
    return EGL_TRUE;
}

static __eglMustCastToProperFunctionPointerType mock_egl_get_proc_address(const char *name)
{
    (void)name;
    return NULL;
}

static EGLBoolean mock_egl_swap_interval(EGLDisplay dpy, EGLint interval)
{
    (void)dpy;
    (void)interval;
    return EGL_TRUE;
}

static EGLBoolean mock_egl_swap_buffers(EGLDisplay dpy, EGLSurface surf)
{
    (void)dpy;
    (void)surf;
    g_swap_calls++;
    return EGL_TRUE;
}

static struct wl_egl_window *mock_wl_egl_window_create(struct wl_surface *surface,
                                                       int width, int height)
{
    (void)surface;
    (void)width;
    (void)height;
    g_win_creates++;
    return (struct wl_egl_window *)(++g_handle_seq);
}

static void mock_wl_egl_window_destroy(struct wl_egl_window *win)
{
    if (win)
        g_win_destroys++;
}

static void mock_wl_egl_window_resize(struct wl_egl_window *win,
                                      int width, int height, int dx, int dy)
{
    (void)win;
    (void)dx;
    (void)dy;
    g_win_resize_calls++;
    g_win_last_resize_w = width;
    g_win_last_resize_h = height;
}

NO_SAN
static bool raw_streq(const char *a, const char *b)
{
    if (!a || !b)
        return false;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

NO_SAN
static void *resolve_next_dl(const char *name)
{
    static const char *const versions[] = {
        "GLIBC_2.34", "GLIBC_2.2.5", "GLIBC_2.17", "GLIBC_2.4", "GLIBC_2.0",
    };
    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {
        void *sym = dlvsym(RTLD_NEXT, name, versions[i]);
        if (sym)
            return sym;
    }
    return NULL;
}

/* Keep dlopen/dlsym/dlclose hidden and uninstrumented so sanitizer runtimes
 * resolve glibc normally while static libyasl EGL loading binds these stubs. */
__attribute__((visibility("hidden"))) NO_SAN
void *dlopen(const char *filename, int flags)
{
    if (raw_streq(filename, "libEGL.so.1"))
        return &g_mock_egl_handle;
    if (raw_streq(filename, "libwayland-egl.so.1"))
        return &g_mock_wl_egl_handle;
    union {
        void *p;
        void *(*fn)(const char *, int);
    } real_fn = {.p = resolve_next_dl("dlopen")};
    return real_fn.fn(filename, flags);
}

__attribute__((visibility("hidden"))) NO_SAN
void *dlsym(void *handle, const char *symbol)
{
    if (handle == &g_mock_egl_handle) {
        if (raw_streq(symbol, "eglGetDisplay"))
            return (void *)(uintptr_t)mock_egl_get_display;
        if (raw_streq(symbol, "eglInitialize"))
            return (void *)(uintptr_t)mock_egl_initialize;
        if (raw_streq(symbol, "eglTerminate"))
            return (void *)(uintptr_t)mock_egl_terminate;
        if (raw_streq(symbol, "eglQueryString"))
            return (void *)(uintptr_t)mock_egl_query_string;
        if (raw_streq(symbol, "eglChooseConfig"))
            return (void *)(uintptr_t)mock_egl_choose_config;
        if (raw_streq(symbol, "eglBindAPI"))
            return (void *)(uintptr_t)mock_egl_bind_api;
        if (raw_streq(symbol, "eglCreateContext"))
            return (void *)(uintptr_t)mock_egl_create_context;
        if (raw_streq(symbol, "eglCreateWindowSurface"))
            return (void *)(uintptr_t)mock_egl_create_window_surface;
        if (raw_streq(symbol, "eglDestroyContext"))
            return (void *)(uintptr_t)mock_egl_destroy_context;
        if (raw_streq(symbol, "eglDestroySurface"))
            return (void *)(uintptr_t)mock_egl_destroy_surface;
        if (raw_streq(symbol, "eglGetError"))
            return (void *)(uintptr_t)mock_egl_get_error;
        if (raw_streq(symbol, "eglGetCurrentContext"))
            return (void *)(uintptr_t)mock_egl_get_current_context;
        if (raw_streq(symbol, "eglGetCurrentSurface"))
            return (void *)(uintptr_t)mock_egl_get_current_surface;
        if (raw_streq(symbol, "eglMakeCurrent"))
            return (void *)(uintptr_t)mock_egl_make_current;
        if (raw_streq(symbol, "eglGetProcAddress"))
            return (void *)(uintptr_t)mock_egl_get_proc_address;
        if (raw_streq(symbol, "eglSwapInterval"))
            return (void *)(uintptr_t)mock_egl_swap_interval;
        if (raw_streq(symbol, "eglSwapBuffers"))
            return (void *)(uintptr_t)mock_egl_swap_buffers;
        return NULL;
    }
    if (handle == &g_mock_wl_egl_handle) {
        if (raw_streq(symbol, "wl_egl_window_create"))
            return (void *)(uintptr_t)mock_wl_egl_window_create;
        if (raw_streq(symbol, "wl_egl_window_destroy"))
            return (void *)(uintptr_t)mock_wl_egl_window_destroy;
        if (raw_streq(symbol, "wl_egl_window_resize"))
            return (void *)(uintptr_t)mock_wl_egl_window_resize;
        return NULL;
    }
    union {
        void *p;
        void *(*fn)(void *, const char *);
    } real_fn = {.p = resolve_next_dl("dlsym")};
    return real_fn.fn(handle, symbol);
}

__attribute__((visibility("hidden"))) NO_SAN
int dlclose(void *handle)
{
    if (handle == &g_mock_egl_handle || handle == &g_mock_wl_egl_handle)
        return 0;
    union {
        void *p;
        int (*fn)(void *);
    } real_fn = {.p = resolve_next_dl("dlclose")};
    return real_fn.fn(handle);
}
#endif

struct window_match {
    yasl_surface *surface;
    int width;
    int height;
    double min_scale;
    int min_width;
};

static bool match_window_event(const yasl_event *ev, void *ud)
{
    const struct window_match *m = ud;
    if (ev->type != YASL_EVENT_WINDOW || ev->surface != m->surface)
        return false;
    if (m->width > 0 && ev->window.width != m->width)
        return false;
    if (m->height > 0 && ev->window.height != m->height)
        return false;
    if (m->min_scale > 0.0 && ev->window.scale < m->min_scale)
        return false;
    if (m->min_width > 0 && ev->window.width < m->min_width)
        return false;
    return true;
}

static void fill_cpu_frame(const struct yasl_cpu_frame *frame, uint32_t pixel)
{
    assert(frame->pixels && frame->pixel_width > 0 && frame->pixel_height > 0);
    size_t stride = (size_t)frame->stride_bytes / sizeof(uint32_t);
    for (int y = 0; y < frame->pixel_height; y++) {
        uint32_t *row = frame->pixels + (size_t)y * stride;
        for (int x = 0; x < frame->pixel_width; x++)
            row[x] = pixel;
    }
}

static yasl_event wait_non_refresh(yasl_surface *surf, enum yasl_event_type expected)
{
    yasl_event ev;
    for (;;) {
        assert(yasl_wait_event(&ev, MC_DEFAULT_TIMEOUT_MS) == 1);
        if (ev.type == YASL_EVENT_REFRESH)
            continue;
        assert(ev.type == expected && ev.surface == surf);
        return ev;
    }
}

/* Upstream protocol: wayland.xml (wl_buffer.release, wl_surface.attach, wl_surface.commit).
 * Three SHM slots rotate cleanly while the first two buffers remain busy on the wire. */
static void test_triple_buffer_shm_rotation(void)
{
    struct mc_config cfg = {
        .manual_buffer_release = true,
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "triple-shm",
        .width = 120,
        .height = 80,
        .type = YASL_SURFACE_CPU,
    });
    assert(s != NULL);
    uint32_t surf_id = mc_surface_id(s);
    assert(surf_id != 0);
    mc_drain_events(NULL, 0, 0);

    struct yasl_cpu_frame frames[3] = {0};
    uint32_t buf_ids[3] = {0};
    static const uint32_t colors[3] = {0xff112233u, 0xff445566u, 0xff778899u};

    for (int i = 0; i < 3; i++) {
        assert(yasl_cpu_acquire(s, &frames[i]) == 0);
        assert(frames[i].pixel_width == 120 && frames[i].pixel_height == 80);
        for (int j = 0; j < i; j++)
            assert(frames[i].pixels != frames[j].pixels);
        fill_cpu_frame(&frames[i], colors[i]);

        uint64_t seq = mc_req_seq(mc);
        assert(yasl_cpu_commit(s, NULL, 0) == 0);
        assert(mc_wait_obj_request(mc, surf_id, MC_OP_SURFACE_COMMIT, seq, 0, NULL));

        struct mc_surface_info si = {0};
        assert(mc_get_surface(mc, surf_id, &si));
        buf_ids[i] = si.last_buffer_id;
        assert(buf_ids[i] != 0);
        for (int j = 0; j < i; j++)
            assert(buf_ids[i] != buf_ids[j]);
    }

    struct yasl_cpu_frame exhausted = {0};
    assert(yasl_cpu_acquire(s, &exhausted) == -EAGAIN);

    assert(mc_send_buffer_release(mc, buf_ids[0]));
    assert(mc_display_roundtrip(s) == 0);

    struct yasl_cpu_frame reused = {0};
    assert(yasl_cpu_acquire(s, &reused) == 0);
    assert(reused.pixels == frames[0].pixels);
    fill_cpu_frame(&reused, 0xffaabbccu);

    uint64_t seq = mc_req_seq(mc);
    assert(yasl_cpu_commit(s, NULL, 0) == 0);
    assert(mc_wait_obj_request(mc, surf_id, MC_OP_SURFACE_COMMIT, seq, 0, NULL));

    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, surf_id, &si));
    assert(si.last_buffer_id == buf_ids[0]);

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Upstream protocols: EGL_KHR_gl_colorspace, xdg-shell.xml (xdg_surface.ack_configure),
 * fifo-v1.xml (wp_fifo_v1), commit-timing-v1.xml (wp_commit_timer_v1), and
 * tearing-control-v1.xml (wp_tearing_control_v1). */
static void test_deferred_gl_ack_and_pacing(void)
{
#if !defined(YASL_HAS_WAYLAND_EGL) || YASL_HAS_WAYLAND_EGL
    /* Subtest A: Runtime EGL_KHR_gl_colorspace token query before passing EGL_GL_COLORSPACE_KHR. */
    {
        reset_mock_egl("EGL_KHR_create_context EGL_KHR_gl_colorspace_fake");
        struct mc *mc = mc_start(NULL);
        assert(mc != NULL);
        assert(mc_init_yasl(mc, NULL) == 0);

        struct yasl_surface_options srgb_opts = {
            .title = "gl-srgb-fake",
            .width = 160,
            .height = 120,
            .type = YASL_SURFACE_GL,
            .gl = {.es = false, .major = 3, .minor = 3, .srgb = true},
        };
        yasl_surface *s_srgb = yasl_surface_create(&srgb_opts);
        assert(!g_last_surf_had_colorspace);
        if (s_srgb)
            assert(yasl_surface_destroy(s_srgb) == 0);

        struct yasl_surface_options linear_opts = srgb_opts;
        linear_opts.title = "gl-linear-fake";
        linear_opts.gl.srgb = false;
        yasl_surface *s_lin = yasl_surface_create(&linear_opts);
        assert(s_lin != NULL);
        assert(g_create_surf_calls >= 1);
        assert(!g_last_surf_had_colorspace);
        assert(yasl_surface_destroy(s_lin) == 0);

        assert(yasl_shutdown() == 0);
        mc_stop(mc);
        assert(g_win_creates == g_win_destroys);
        assert(g_ctx_creates == g_ctx_destroys);
        assert(g_surf_creates == g_surf_destroys);
    }

    {
        reset_mock_egl("EGL_KHR_create_context EGL_KHR_gl_colorspace");
        struct mc *mc = mc_start(NULL);
        assert(mc != NULL);
        assert(mc_init_yasl(mc, NULL) == 0);

        struct yasl_surface_options srgb_opts = {
            .title = "gl-srgb-real",
            .width = 160,
            .height = 120,
            .type = YASL_SURFACE_GL,
            .gl = {.es = false, .major = 3, .minor = 3, .srgb = true},
        };
        yasl_surface *s_srgb = yasl_surface_create(&srgb_opts);
        assert(s_srgb != NULL);
        assert(g_create_surf_calls == 1);
        assert(g_last_surf_had_colorspace);
        assert(g_last_surf_colorspace_val == EGL_GL_COLORSPACE_SRGB_KHR);
        assert(yasl_surface_destroy(s_srgb) == 0);

        assert(yasl_shutdown() == 0);
        mc_stop(mc);
        assert(g_win_creates == g_win_destroys);
        assert(g_ctx_creates == g_ctx_destroys);
        assert(g_surf_creates == g_surf_destroys);
    }

    /* Subtest B: Deferred GL xdg_surface.ack_configure, wl_egl_window_resize,
     * wp_fifo_v1 barriers, and wp_commit_timer_v1 timestamp pacing. */
    {
        reset_mock_egl("EGL_KHR_create_context");
        struct mc *mc = mc_start(NULL);
        assert(mc != NULL);
        assert(mc_init_yasl(mc, NULL) == 0);

        yasl_surface *gl_surf = yasl_surface_create(&(struct yasl_surface_options){
            .title = "gl-paced",
            .width = 320,
            .height = 240,
            .type = YASL_SURFACE_GL,
            .tearing = false,
            .gl = {.es = false, .major = 3, .minor = 3},
        });
        assert(gl_surf != NULL);

        uint32_t surf_id = mc_surface_id(gl_surf);
        assert(surf_id != 0);
        struct mc_surface_info si = {0};
        assert(mc_wait_toplevel(mc, 0, 0, &si));
        assert(si.surface_id == surf_id && si.toplevel_id != 0);
        assert(mc_display_roundtrip(gl_surf) == 0);
        mc_drain_events(NULL, 0, 0);

        assert(mc_get_surface(mc, surf_id, &si));
        assert(si.configured);
        uint32_t acks_before = si.ack_count;
        int resizes_before = g_win_resize_calls;

        uint32_t resize_serial = mc_next_serial(mc);
        assert(mc_send_toplevel_configure(mc, si.toplevel_id, 500, 400, NULL, 0, resize_serial));

        struct window_match wm = {.surface = gl_surf, .width = 500, .height = 400};
        yasl_event ev = {0};
        assert(mc_wait_event_matching(&ev, match_window_event, &wm, 0));
        assert(mc_display_roundtrip(gl_surf) == 0);

        assert(mc_get_surface(mc, surf_id, &si));
        assert(si.ack_count == acks_before);
        assert(g_win_resize_calls == resizes_before);

        assert(yasl_gl_make_current(gl_surf) == 0);
        assert(yasl_gl_present(gl_surf) == 0);
        assert(g_swap_calls == 1);
        mc_display_flush(gl_surf);
        assert(mc_display_roundtrip(gl_surf) == 0);

        assert(mc_get_surface(mc, surf_id, &si));
        assert(si.ack_count == acks_before + 1);
        assert(si.last_ack_serial == resize_serial);
        assert(g_win_resize_calls == resizes_before + 1);
        assert(g_win_last_resize_w == 500 && g_win_last_resize_h == 400);
        assert(si.fifo_id != 0 && si.fifo_set_barrier_count > 0);
        assert(si.commit_timer_id != 0 && si.last_pres_fb_id != 0);

        /* Feed presentation feedback with a 100 ms interval so next_present stays
         * within the commit-timing window even under sanitizer overhead. */
        struct timespec now_ts = {0};
        assert(clock_gettime(CLOCK_MONOTONIC, &now_ts) == 0);
        assert(mc_send_presentation_presented(mc, si.last_pres_fb_id,
                                              (uint64_t)now_ts.tv_sec,
                                              (uint32_t)now_ts.tv_nsec,
                                              100000000u, 1, MC_PRES_KIND_VSYNC));
        assert(mc_display_roundtrip(gl_surf) == 0);

        assert(yasl_gl_present(gl_surf) == 0);
        assert(g_swap_calls == 2);
        mc_display_flush(gl_surf);
        assert(mc_display_roundtrip(gl_surf) == 0);

        assert(mc_get_surface(mc, surf_id, &si));
        assert(si.commit_timer_set_count > 0 && si.last_commit_timer_ns > 0);
        uint32_t fifo_before_zero = si.fifo_set_barrier_count;
        uint32_t timer_before_zero = si.commit_timer_set_count;

        /* Setting swap interval to 0 disables FIFO barriers and commit-timing pacing. */
        assert(yasl_gl_set_swap_interval(gl_surf, 0) == 0);
        assert(yasl_gl_present(gl_surf) == 0);
        assert(g_swap_calls == 3);
        mc_display_flush(gl_surf);
        assert(mc_display_roundtrip(gl_surf) == 0);
        assert(mc_get_surface(mc, surf_id, &si));
        assert(si.fifo_set_barrier_count == fifo_before_zero);
        assert(si.commit_timer_set_count == timer_before_zero);

        assert(yasl_gl_make_current(NULL) == 0);
        assert(yasl_surface_destroy(gl_surf) == 0);
        assert(yasl_shutdown() == 0);
        mc_stop(mc);
        assert(g_win_creates == g_win_destroys);
        assert(g_ctx_creates == g_ctx_destroys);
        assert(g_surf_creates == g_surf_destroys);
    }
#endif

    /* Subtest C: YASL attaches the async hint to its own wp_tearing_control_v1 on CPU and GL
     * surfaces, and creates no tearing control, fifo, or commit timer on NATIVE surfaces:
     * Mesa's Vulkan WSI creates its own tearing control for IMMEDIATE, and a second one on
     * the same wl_surface is the fatal tearing_control_exists protocol error. */
    {
#if !defined(YASL_HAS_WAYLAND_EGL) || YASL_HAS_WAYLAND_EGL
        reset_mock_egl("EGL_KHR_create_context");
#endif
        struct mc *mc = mc_start(NULL);
        assert(mc != NULL);
        assert(mc_init_yasl(mc, NULL) == 0);

        size_t next_tl_idx = 0;
#if !defined(YASL_HAS_WAYLAND_EGL) || YASL_HAS_WAYLAND_EGL
        yasl_surface *gl_tear = yasl_surface_create(&(struct yasl_surface_options){
            .title = "gl-tearing",
            .width = 240,
            .height = 180,
            .type = YASL_SURFACE_GL,
            .tearing = true,
            .gl = {.es = false, .major = 3, .minor = 3},
        });
        assert(gl_tear != NULL);
        uint32_t gl_id = mc_surface_id(gl_tear);
        assert(gl_id != 0);
        assert(mc_wait_toplevel(mc, next_tl_idx++, 0, NULL));
        assert(yasl_gl_make_current(gl_tear) == 0);
        assert(yasl_gl_present(gl_tear) == 0);
        assert(g_swap_calls == 1);
        mc_display_flush(gl_tear);
        assert(mc_display_roundtrip(gl_tear) == 0);

        struct mc_surface_info gl_si = {0};
        assert(mc_get_surface(mc, gl_id, &gl_si));
        assert(gl_si.tearing_id != 0);
        assert(gl_si.tearing_create_count == 1);
        assert(gl_si.tearing_set_count >= 1);
        assert(gl_si.tearing_hint == MC_TEARING_HINT_ASYNC);
        assert(gl_si.fifo_id == 0);
        assert(gl_si.fifo_create_count == 0 && gl_si.commit_timer_create_count == 0);
#endif

        yasl_surface *cpu_tear = yasl_surface_create(&(struct yasl_surface_options){
            .title = "cpu-tearing",
            .width = 240,
            .height = 180,
            .type = YASL_SURFACE_CPU,
            .tearing = true,
        });
        assert(cpu_tear != NULL);
        uint32_t cpu_id = mc_surface_id(cpu_tear);
        assert(cpu_id != 0);
        assert(mc_wait_toplevel(mc, next_tl_idx++, 0, NULL));
        mc_drain_events(NULL, 0, 0);
        struct yasl_cpu_frame cpu_frame = {0};
        assert(yasl_cpu_acquire(cpu_tear, &cpu_frame) == 0);
        fill_cpu_frame(&cpu_frame, 0xff336699u);
        uint64_t cpu_seq = mc_req_seq(mc);
        assert(yasl_cpu_commit(cpu_tear, NULL, 0) == 0);
        assert(mc_wait_obj_request(mc, cpu_id, MC_OP_SURFACE_COMMIT, cpu_seq, 0, NULL));

        struct mc_surface_info cpu_si = {0};
        assert(mc_get_surface(mc, cpu_id, &cpu_si));
        assert(cpu_si.tearing_id != 0);
        assert(cpu_si.tearing_create_count == 1);
        assert(cpu_si.tearing_hint == MC_TEARING_HINT_ASYNC);
        assert(cpu_si.fifo_create_count == 0 && cpu_si.commit_timer_create_count == 0);

        yasl_surface *nat_tear = yasl_surface_create(&(struct yasl_surface_options){
            .title = "native-tearing",
            .width = 240,
            .height = 180,
            .type = YASL_SURFACE_NATIVE,
            .tearing = true,
        });
        assert(nat_tear != NULL);
        uint32_t nat_id = mc_surface_id(nat_tear);
        assert(nat_id != 0);
        assert(mc_wait_toplevel(mc, next_tl_idx++, 0, NULL));
        assert(mc_display_roundtrip(nat_tear) == 0);

        struct mc_surface_info nat_si = {0};
        assert(mc_get_surface(mc, nat_id, &nat_si));
        assert(nat_si.tearing_id == 0 && nat_si.tearing_create_count == 0);
        assert(nat_si.tearing_set_count == 0);
        assert(nat_si.fifo_create_count == 0 && nat_si.commit_timer_create_count == 0);

        assert(yasl_surface_destroy(nat_tear) == 0);
        assert(yasl_surface_destroy(cpu_tear) == 0);
#if !defined(YASL_HAS_WAYLAND_EGL) || YASL_HAS_WAYLAND_EGL
        assert(yasl_gl_make_current(NULL) == 0);
        assert(yasl_surface_destroy(gl_tear) == 0);
#endif
        assert(yasl_shutdown() == 0);
        mc_stop(mc);
#if !defined(YASL_HAS_WAYLAND_EGL) || YASL_HAS_WAYLAND_EGL
        assert(g_win_creates == g_win_destroys);
        assert(g_ctx_creates == g_ctx_destroys);
        assert(g_surf_creates == g_surf_destroys);
#endif
    }
}

/* Upstream protocol: wayland.xml (wl_surface.set_buffer_scale, preferred_buffer_scale).
 * Without wp_viewporter, buffer dimensions must be exact multiples of buffer_scale even
 * after clamping an oversized configure. */
static void test_integer_scale_rounding_without_viewporter(void)
{
    struct mc_config cfg = {
        .compositor_version = 6,
        .no_viewporter = true,
        .no_fractional_scale = true,
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "int-scale-clamp",
        .width = 200,
        .height = 200,
        .type = YASL_SURFACE_CPU,
    });
    assert(s != NULL);
    uint32_t surf_id = mc_surface_id(s);
    assert(surf_id != 0);

    struct mc_surface_info si = {0};
    assert(mc_wait_toplevel(mc, 0, 0, &si));
    assert(si.viewport_id == 0 && si.frac_scale_id == 0);
    mc_drain_events(NULL, 0, 0);

    assert(mc_send_surface_preferred_scale(mc, surf_id, 3));
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 10000, 10000, NULL, 0, mc_next_serial(mc)));

    struct window_match wm = {.surface = s, .min_scale = 2.99, .min_width = 1000};
    yasl_event ev = {0};
    assert(mc_wait_event_matching(&ev, match_window_event, &wm, 0));
    mc_drain_events(NULL, 0, 0);

    struct yasl_cpu_frame frame = {0};
    assert(yasl_cpu_acquire(s, &frame) == 0);
    /* Touch only boundary pixels so the clamped sparse SHM buffer does not fault gigabytes. */
    size_t stride = (size_t)frame.stride_bytes / sizeof(uint32_t);
    frame.pixels[0] = 0xff112233u;
    frame.pixels[(size_t)(frame.pixel_height - 1) * stride + (size_t)(frame.pixel_width - 1)] =
        0xff112233u;

    uint64_t seq = mc_req_seq(mc);
    assert(yasl_cpu_commit(s, NULL, 0) == 0);
    assert(mc_wait_obj_request(mc, surf_id, MC_OP_SURFACE_COMMIT, seq, 0, NULL));

    assert(mc_get_surface(mc, surf_id, &si));
    assert(si.viewport_id == 0);
    assert(si.buffer_scale == 3);
    assert(si.last_buffer_id != 0);

    int32_t bw = 0;
    int32_t bh = 0;
    assert(mc_get_buffer_size(mc, si.last_buffer_id, &bw, &bh));
    assert(bw > 0 && bh > 0);
    assert((bw % 3) == 0 && (bh % 3) == 0);
    assert(bw == frame.pixel_width && bh == frame.pixel_height);

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Upstream protocol: wayland.xml (wl_registry.global_remove).
 * Optional singleton globals must be destroyed on global_remove and never reused afterward. */
static void test_global_remove_singleton_cleanup(void)
{
    struct mc_config cfg = {
        .advertise_xdg_output = true,
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *s1 = yasl_surface_create(&(struct yasl_surface_options){
        .title = "pre-remove",
        .width = 200,
        .height = 150,
        .type = YASL_SURFACE_CPU,
    });
    assert(s1 != NULL);
    assert(mc_wait_toplevel(mc, 0, 0, NULL));
    assert(mc_display_roundtrip(s1) == 0);
    mc_drain_events(NULL, 0, 0);

    static const struct {
        enum mc_obj_kind kind;
        uint16_t destroy_op;
    } singletons[] = {
        {MC_OBJ_DECOR_MGR, MC_OP_DECOR_MGR_DESTROY},
        {MC_OBJ_FRAC_SCALE_MGR, MC_OP_FRAC_SCALE_MGR_DESTROY},
        {MC_OBJ_VIEWPORTER, MC_OP_VIEWPORTER_DESTROY},
        {MC_OBJ_CURSOR_SHAPE_MGR, MC_OP_CURSOR_SHAPE_MGR_DESTROY},
        {MC_OBJ_TEARING_MGR, MC_OP_TEARING_MGR_DESTROY},
        {MC_OBJ_FIFO_MGR, MC_OP_FIFO_MGR_DESTROY},
        {MC_OBJ_COMMIT_TIMING_MGR, MC_OP_COMMIT_TIMING_MGR_DESTROY},
        {MC_OBJ_TOPLEVEL_DRAG_MGR, MC_OP_TOPLEVEL_DRAG_MGR_DESTROY},
        {MC_OBJ_XDG_OUTPUT_MGR, MC_OP_XDG_OUTPUT_MGR_DESTROY},
    };
    enum { N_SINGLETONS = sizeof(singletons) / sizeof(singletons[0]) };

    uint32_t names[N_SINGLETONS] = {0};
    uint64_t seq = mc_req_seq(mc);
    for (size_t i = 0; i < N_SINGLETONS; i++) {
        names[i] = mc_global_name(mc, singletons[i].kind);
        assert(names[i] != 0);
        assert(mc_global_destroy_count(mc, names[i]) == 0);
        assert(mc_send_global_remove(mc, names[i]));
    }

    /* First roundtrip dispatches global_remove and queues destroys; second flushes them. */
    assert(mc_display_roundtrip(s1) == 0);
    assert(mc_display_roundtrip(s1) == 0);
    mc_drain_events(NULL, 0, 0);

    for (size_t i = 0; i < N_SINGLETONS; i++) {
        assert(mc_global_destroy_count(mc, names[i]) == 1);
        assert(mc_count_kind_requests(mc, singletons[i].kind, singletons[i].destroy_op, seq) == 1);
    }

    yasl_surface *s2 = yasl_surface_create(&(struct yasl_surface_options){
        .title = "post-remove",
        .width = 240,
        .height = 160,
        .type = YASL_SURFACE_CPU,
    });
    assert(s2 != NULL);
    uint32_t s2_id = mc_surface_id(s2);
    assert(s2_id != 0);
    assert(mc_wait_toplevel(mc, 1, 0, NULL));
    mc_drain_events(NULL, 0, 0);

    struct yasl_cpu_frame frame = {0};
    assert(yasl_cpu_acquire(s2, &frame) == 0);
    fill_cpu_frame(&frame, 0xff224466u);
    uint64_t commit_seq = mc_req_seq(mc);
    assert(yasl_cpu_commit(s2, NULL, 0) == 0);
    assert(mc_wait_obj_request(mc, s2_id, MC_OP_SURFACE_COMMIT, commit_seq, 0, NULL));

    struct mc_surface_info si2 = {0};
    assert(mc_get_surface(mc, s2_id, &si2));
    assert(si2.decor_id == 0 && si2.frac_scale_id == 0 && si2.viewport_id == 0);
    assert(si2.fifo_id == 0 && si2.commit_timer_id == 0 && si2.tearing_id == 0);

    assert(yasl_surface_destroy(s2) == 0);
    assert(yasl_surface_destroy(s1) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Upstream protocol: text-input-unstable-v3.xml (zwp_text_input_v3.set_surrounding_text,
 * commit, delete_surrounding_text, done). Stress dynamic surrounding snapshots across
 * empty, short, and 3500-byte updates and verify leak-free cleanup. */
static void test_ime_dynamic_snapshot_stress(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "ime-stress",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    });
    assert(s != NULL);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_TEXT_INPUT, 0, NULL));
    uint32_t surf_id = mc_surface_id(s);
    assert(surf_id != 0);
    mc_drain_events(NULL, 0, 0);

    struct yasl_text_input init_ti = {
        .purpose = YASL_TEXT_NORMAL,
        .text = "init",
        .length = 4,
        .selection_begin = 4,
        .selection_end = 4,
        .revision = 1,
        .caret_x = 10.0,
        .caret_y = 20.0,
        .caret_width = 2.0,
        .caret_height = 16.0,
    };
    assert(yasl_surface_set_text_input(s, &init_ti) == 0);
    uint64_t seq = mc_req_seq(mc);
    assert(mc_send_text_input_enter(mc, 0, surf_id));
    assert(mc_display_roundtrip(s) == 0);
    mc_display_flush(s);
    assert(mc_wait_request(mc, MC_OBJ_TEXT_INPUT, MC_OP_TEXT_INPUT_COMMIT, seq, 0, NULL));

    char large_text[3501];
    memset(large_text, 'a', 3500);
    large_text[3500] = '\0';

    /* End iteration 99 on "hello" (length 5, revision 101) after mixing empty, short,
     * and 3500-byte surrounding strings. */
    for (int i = 0; i < 100; i++) {
        struct yasl_text_input ti = init_ti;
        ti.revision = (uint64_t)(i + 2);
        switch ((i + 1) % 3) {
        case 0:
            ti.text = "";
            ti.length = 0;
            ti.selection_begin = 0;
            ti.selection_end = 0;
            break;
        case 1:
            ti.text = "hello";
            ti.length = 5;
            ti.selection_begin = 5;
            ti.selection_end = 5;
            break;
        default:
            ti.text = large_text;
            ti.length = 3500;
            ti.selection_begin = 3500;
            ti.selection_end = 3500;
            break;
        }
        assert(yasl_surface_set_text_input(s, &ti) == 0);
    }

    assert(mc_display_roundtrip(s) == 0);
    assert(mc_display_roundtrip(s) == 0);

    struct mc_seat_info seat = {0};
    assert(mc_get_seat(mc, 0, &seat));
    assert(seat.ime_commit_count >= 2);
    assert(mc_send_text_input_delete_surrounding(mc, 0, 2, 0));
    assert(mc_send_text_input_commit_string(mc, 0, "!"));
    assert(mc_send_text_input_done(mc, 0, seat.ime_commit_count));

    yasl_event ev = wait_non_refresh(s, YASL_EVENT_TEXT_EDIT);
    assert(ev.ime.revision == 101);
    assert(ev.ime.begin == 3 && ev.ime.end == 5);
    assert(ev.length == 1 && strcmp(ev.text, "!") == 0);

    /* Verify a 3500-byte snapshot also computes delete_surrounding_text bounds accurately. */
    struct yasl_text_input large_ti = init_ti;
    large_ti.text = large_text;
    large_ti.length = 3500;
    large_ti.selection_begin = 3500;
    large_ti.selection_end = 3500;
    large_ti.revision = 200;
    assert(yasl_surface_set_text_input(s, &large_ti) == 0);
    assert(mc_display_roundtrip(s) == 0);
    assert(mc_display_roundtrip(s) == 0);

    assert(mc_get_seat(mc, 0, &seat));
    assert(mc_send_text_input_delete_surrounding(mc, 0, 10, 0));
    assert(mc_send_text_input_done(mc, 0, seat.ime_commit_count));

    ev = wait_non_refresh(s, YASL_EVENT_TEXT_EDIT);
    assert(ev.ime.revision == 200);
    assert(ev.ime.begin == 3490 && ev.ime.end == 3500);
    assert(ev.length == 0);

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Upstream protocol: wayland.xml (wl_data_source.offer, wl_data_device.set_selection,
 * wl_data_source.send). Advertise STRING and TEXT only when every codepoint fits Latin-1. */
static void test_clipboard_single_pass_latin1(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "clip-latin1",
        .width = 240,
        .height = 180,
        .type = YASL_SURFACE_CPU,
    });
    assert(s != NULL);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_KEYBOARD | MC_SEAT_HAS_DATA_DEVICE, 0, NULL));
    uint32_t surf_id = mc_surface_id(s);
    assert(surf_id != 0);

    assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), surf_id, NULL, 0));
    assert(mc_display_roundtrip(s) == 0);
    assert(mc_display_roundtrip(s) == 0);
    mc_drain_events(NULL, 0, 0);

    uint64_t seq = mc_req_seq(mc);
    assert(yasl_clipboard_set(YASL_CLIPBOARD, "caf\xc3\xa9") == 0);
    mc_display_flush(s);
    assert(mc_wait_request(mc, MC_OBJ_DATA_DEVICE, MC_OP_DATA_DEVICE_SET_SELECTION, seq, 0, NULL));

    struct mc_seat_info seat = {0};
    assert(mc_get_seat(mc, 0, &seat) && seat.selection_source_id != 0);
    uint32_t src_latin1 = seat.selection_source_id;
    assert(mc_source_has_mime(mc, src_latin1, "text/plain;charset=utf-8"));
    assert(mc_source_has_mime(mc, src_latin1, "STRING"));
    assert(mc_source_has_mime(mc, src_latin1, "TEXT"));

    int fd = mc_request_source_data(mc, src_latin1, false, "STRING");
    assert(fd >= 0);
    char buf[32];
    size_t len = 0;
    assert(mc_read_fd_pumping(fd, NULL, buf, sizeof(buf), &len, 0));
    close(fd);
    assert(len == 4 && memcmp(buf, "caf\xe9", 4) == 0);

    seq = mc_req_seq(mc);
    assert(yasl_clipboard_set(YASL_CLIPBOARD, "euro \xe2\x82\xac") == 0);
    mc_display_flush(s);
    assert(mc_wait_request(mc, MC_OBJ_DATA_DEVICE, MC_OP_DATA_DEVICE_SET_SELECTION, seq, 0, NULL));

    assert(mc_get_seat(mc, 0, &seat) && seat.selection_source_id != 0);
    uint32_t src_utf8 = seat.selection_source_id;
    assert(src_utf8 != src_latin1);
    assert(mc_source_has_mime(mc, src_utf8, "text/plain;charset=utf-8"));
    assert(!mc_source_has_mime(mc, src_utf8, "STRING"));
    assert(!mc_source_has_mime(mc, src_utf8, "TEXT"));

    fd = mc_request_source_data(mc, src_utf8, false, "text/plain;charset=utf-8");
    assert(fd >= 0);
    len = 0;
    assert(mc_read_fd_pumping(fd, NULL, buf, sizeof(buf), &len, 0));
    close(fd);
    assert(len == 8 && memcmp(buf, "euro \xe2\x82\xac", 8) == 0);

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Upstream protocol: wayland.xml (wl_keyboard.keymap since version 7 requires MAP_PRIVATE).
 * Sealed read-only keymap memfds must map cleanly and deliver key and text events. */
static void test_keymap_map_private_sealed_fd(void)
{
    static const char us_keymap[] =
        "xkb_keymap {\n"
        "  xkb_keycodes \"evdev\" {\n"
        "    minimum = 8; maximum = 255;\n"
        "    <AC01> = 38;\n"
        "  };\n"
        "  xkb_types \"complete\" {\n"
        "    type \"TWO_LEVEL\" {\n"
        "      modifiers = Shift;\n"
        "      map[Shift] = Level2;\n"
        "      level_name[Level1] = \"Base\";\n"
        "      level_name[Level2] = \"Shift\";\n"
        "    };\n"
        "  };\n"
        "  xkb_compatibility \"complete\" {\n"
        "    interpret Any+AnyOf(all) { action = SetMods(modifiers=modMapMods); };\n"
        "  };\n"
        "  xkb_symbols \"us\" {\n"
        "    name[Group1] = \"English (US)\";\n"
        "    key <AC01> { type = \"TWO_LEVEL\", [ a, A ] };\n"
        "  };\n"
        "};\n";

    struct mc_config cfg = {
        .seat_version = 9,
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "sealed-keymap",
        .width = 240,
        .height = 180,
        .type = YASL_SURFACE_CPU,
    });
    assert(s != NULL);
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_KEYBOARD, 0, NULL));
    uint32_t surf_id = mc_surface_id(s);
    assert(surf_id != 0);
    mc_drain_events(NULL, 0, 0);

    assert(mc_send_keyboard_keymap_sealed(mc, 0, us_keymap));
    assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), surf_id, NULL, 0));
    assert(mc_send_keyboard_key(mc, 0, mc_next_serial(mc), 10,
                                KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED));

    yasl_event key_ev = wait_non_refresh(s, YASL_EVENT_KEY);
    assert(key_ev.action == YASL_KEY_PRESS);
    assert(key_ev.key.key == YASL_KEY_A);
    assert(key_ev.key.codepoint == 'a' && key_ev.key.shifted == 'A');
    assert(key_ev.key.text_input == YASL_KEY_TEXT_COMMIT && key_ev.key.text_id != 0);
    uint64_t key_id = key_ev.key.text_id;

    yasl_event text_ev = wait_non_refresh(s, YASL_EVENT_TEXT);
    assert(text_ev.ime.key_id == key_id);
    assert(text_ev.length == 1 && text_ev.text && strcmp(text_ev.text, "a") == 0);

    assert(mc_send_keyboard_key(mc, 0, mc_next_serial(mc), 20,
                                KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED));
    (void)wait_non_refresh(s, YASL_EVENT_KEY);

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Upstream protocol: xdg-output-unstable-v1.xml (zxdg_output_v1.logical_position,
 * logical_size, and v3 atomic completion via wl_output.done). A 3840x2160 mode with
 * scale 2 and logical_size 2560x1440 yields fractional monitor scale 1.5. */
static void test_xdg_output_fractional_monitors(void)
{
    struct mc_config cfg = {
        .advertise_xdg_output = true,
        .manual_output_info = true,
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    assert(mc_output_id(mc, 0) != 0);
    assert(mc_wait_xdg_output(mc, 0, 0));
    assert(yasl_get_monitor_count() == 0);

    assert(mc_send_output_geometry(mc, 0, 0, 0, 600, 340, WL_OUTPUT_SUBPIXEL_UNKNOWN,
                                   "Mock", "4K", WL_OUTPUT_TRANSFORM_NORMAL));
    assert(mc_send_output_mode(mc, 0, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED,
                               3840, 2160, 60000));
    assert(mc_send_output_scale(mc, 0, 2));
    assert(mc_send_xdg_output_logical_position(mc, 0, 100, 50));
    assert(mc_send_xdg_output_logical_size(mc, 0, 2560, 1440));
    assert(mc_send_output_done(mc, 0));

    yasl_event ev = {0};
    assert(mc_wait_event(&ev, YASL_EVENT_MONITORS_CHANGED, 0));

    assert(yasl_get_monitor_count() == 1);
    struct yasl_monitor_info m = {0};
    assert(yasl_get_monitor(0, &m) == 0);
    assert(m.x == 100 && m.y == 50);
    assert(m.width == 2560 && m.height == 1440);
    assert(fabs(m.scale - 1.5) < 1e-6);
    assert(m.refresh_hz > 59.9 && m.refresh_hz < 60.1);

    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    alarm(30);
    test_triple_buffer_shm_rotation();
    test_deferred_gl_ack_and_pacing();
    test_integer_scale_rounding_without_viewporter();
    test_global_remove_singleton_cleanup();
    test_ime_dynamic_snapshot_stress();
    test_clipboard_single_pass_latin1();
    test_keymap_map_private_sealed_fd();
    test_xdg_output_fractional_monitors();
    return 0;
}
