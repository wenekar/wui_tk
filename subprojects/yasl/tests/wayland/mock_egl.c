#define _GNU_SOURCE

#include "mock_egl.h"

#include <EGL/eglext.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>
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

#define MOCK_EGL_SLOTS 16

struct mock_window {
    struct wl_surface *surface;
    bool live;
};

struct mock_surface {
    struct mock_window *window;
    bool live;
};

struct mock_egl_state mock_egl;

static int g_mock_egl_handle;
static int g_mock_wl_egl_handle;
static struct mock_window g_windows[MOCK_EGL_SLOTS];
static struct mock_surface g_surfaces[MOCK_EGL_SLOTS];
static EGLContext g_current_ctx_gl = EGL_NO_CONTEXT;
static EGLContext g_current_ctx_gles = EGL_NO_CONTEXT;
static EGLSurface g_current_surf_gl = EGL_NO_SURFACE;
static EGLSurface g_current_surf_gles = EGL_NO_SURFACE;
static uintptr_t g_handle_seq = 0x2000;
static char g_extensions[512];
static pthread_mutex_t g_block_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_block_cond = PTHREAD_COND_INITIALIZER;
static bool g_blocked, g_released;
static EGLint g_error = EGL_SUCCESS;

void mock_egl_reset(void)
{
    mock_egl = (struct mock_egl_state){
        .extensions = "EGL_KHR_create_context",
        .driver_name = "radeonsi",
        .commit_on_swap = true,
    };
    memset(g_windows, 0, sizeof(g_windows));
    memset(g_surfaces, 0, sizeof(g_surfaces));
    g_current_ctx_gl = EGL_NO_CONTEXT;
    g_current_ctx_gles = EGL_NO_CONTEXT;
    g_current_surf_gl = EGL_NO_SURFACE;
    g_current_surf_gles = EGL_NO_SURFACE;
    g_error = EGL_SUCCESS;
    pthread_mutex_lock(&g_block_mutex);
    g_blocked = g_released = false;
    pthread_mutex_unlock(&g_block_mutex);
}

bool mock_egl_wait_blocked(int timeout_ms)
{
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&g_block_mutex);
    int rc = 0;
    while (!g_blocked && rc != ETIMEDOUT)
        rc = pthread_cond_timedwait(&g_block_cond, &g_block_mutex, &deadline);
    bool blocked = g_blocked;
    pthread_mutex_unlock(&g_block_mutex);
    return blocked;
}

void mock_egl_release(void)
{
    pthread_mutex_lock(&g_block_mutex);
    g_released = true;
    pthread_cond_broadcast(&g_block_cond);
    pthread_mutex_unlock(&g_block_mutex);
}

static void block_until_released(void)
{
    pthread_mutex_lock(&g_block_mutex);
    g_blocked = true;
    pthread_cond_broadcast(&g_block_cond);
    while (!g_released)
        pthread_cond_wait(&g_block_cond, &g_block_mutex);
    g_blocked = false;
    pthread_mutex_unlock(&g_block_mutex);
}

static struct mock_surface *surface_slot(EGLSurface surf)
{
    for (size_t i = 0; i < MOCK_EGL_SLOTS; i++)
        if ((EGLSurface)&g_surfaces[i] == surf && g_surfaces[i].live)
            return &g_surfaces[i];
    return NULL;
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
    if (name != EGL_EXTENSIONS || dpy == EGL_NO_DISPLAY)
        return "";
    snprintf(g_extensions, sizeof(g_extensions), "%s%s",
             mock_egl.extensions ? mock_egl.extensions : "",
             mock_egl.driver_name || mock_egl.force_query_driver ? " EGL_MESA_query_driver" : "");
    return g_extensions;
}

static const char *mock_egl_get_display_driver_name(EGLDisplay dpy)
{
    (void)dpy;
    mock_egl.driver_name_queries++;
    return mock_egl.driver_name;
}

static EGLBoolean mock_egl_choose_config(EGLDisplay dpy, const EGLint *attrib_list,
                                         EGLConfig *configs, EGLint config_size,
                                         EGLint *num_config)
{
    (void)dpy;
    (void)attrib_list;
    mock_egl.choose_calls++;
    if (mock_egl.fail_choose_config || !configs || config_size < 1 || !num_config)
        return EGL_FALSE;
    configs[0] = (EGLConfig)(++g_handle_seq);
    *num_config = 1;
    return EGL_TRUE;
}

static EGLBoolean mock_egl_bind_api(EGLenum api)
{
    mock_egl.bind_calls++;
    mock_egl.last_bound_api = api;
    return mock_egl.fail_bind_api ? EGL_FALSE : EGL_TRUE;
}

static EGLContext mock_egl_create_context(EGLDisplay dpy, EGLConfig config,
                                          EGLContext share_context, const EGLint *attrib_list)
{
    (void)dpy;
    (void)config;
    (void)share_context;
    (void)attrib_list;
    if (mock_egl.fail_create_context)
        return EGL_NO_CONTEXT;
    mock_egl.context_creates++;
    return (EGLContext)(++g_handle_seq);
}

static EGLSurface mock_egl_create_window_surface(EGLDisplay dpy, EGLConfig config,
                                                 EGLNativeWindowType win,
                                                 const EGLint *attrib_list)
{
    (void)dpy;
    (void)config;
    mock_egl.create_surface_calls++;
    mock_egl.last_surface_had_colorspace = false;
    mock_egl.last_surface_colorspace = 0;
    for (size_t i = 0; attrib_list && i < 64 && attrib_list[i] != EGL_NONE; i += 2) {
        if (attrib_list[i] == EGL_GL_COLORSPACE_KHR) {
            mock_egl.last_surface_had_colorspace = true;
            mock_egl.last_surface_colorspace = attrib_list[i + 1];
        }
    }
    if (mock_egl.fail_create_surface)
        return EGL_NO_SURFACE;
    for (size_t i = 0; i < MOCK_EGL_SLOTS; i++) {
        if (g_surfaces[i].live)
            continue;
        g_surfaces[i] = (struct mock_surface){
            .window = (struct mock_window *)(uintptr_t)win,
            .live = true,
        };
        mock_egl.surface_creates++;
        return (EGLSurface)&g_surfaces[i];
    }
    return EGL_NO_SURFACE;
}

static EGLBoolean mock_egl_destroy_context(EGLDisplay dpy, EGLContext ctx)
{
    (void)dpy;
    if (ctx != EGL_NO_CONTEXT) {
        if (g_current_ctx_gl == ctx)
            g_current_ctx_gl = EGL_NO_CONTEXT;
        if (g_current_ctx_gles == ctx)
            g_current_ctx_gles = EGL_NO_CONTEXT;
        mock_egl.context_destroys++;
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
        struct mock_surface *s = surface_slot(surf);
        if (s)
            s->live = false;
        mock_egl.surface_destroys++;
    }
    return EGL_TRUE;
}

static EGLint mock_egl_get_error(void)
{
    EGLint error = g_error;
    g_error = EGL_SUCCESS;
    return error;
}

static EGLContext mock_egl_get_current_context(void)
{
    if (mock_egl.last_bound_api == EGL_OPENGL_ES_API)
        return g_current_ctx_gles;
    return g_current_ctx_gl;
}

static EGLSurface mock_egl_get_current_surface(EGLint readdraw)
{
    (void)readdraw;
    if (mock_egl.last_bound_api == EGL_OPENGL_ES_API)
        return g_current_surf_gles;
    return g_current_surf_gl;
}

static EGLBoolean mock_egl_make_current(EGLDisplay dpy, EGLSurface draw,
                                        EGLSurface read, EGLContext ctx)
{
    (void)dpy;
    (void)read;
    if (mock_egl.block_make_current && ctx != EGL_NO_CONTEXT)
        block_until_released();
    mock_egl.last_make_current_api = mock_egl.last_bound_api;
    if (mock_egl.last_bound_api == EGL_OPENGL_ES_API) {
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
    if ((mock_egl.driver_name || mock_egl.force_query_driver) && !mock_egl.hide_driver_name_proc &&
        name && strcmp(name, "eglGetDisplayDriverName") == 0)
        return (__eglMustCastToProperFunctionPointerType)mock_egl_get_display_driver_name;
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
    mock_egl.swap_calls++;
    if (mock_egl.fail_swap) {
        g_error = EGL_BAD_ALLOC;
        return EGL_FALSE;
    }
    struct mock_surface *s = surface_slot(surf);
    if (mock_egl.commit_on_swap && s && s->window && s->window->live && s->window->surface) {
        wl_surface_commit(s->window->surface);
        wl_display_flush(wl_proxy_get_display((struct wl_proxy *)s->window->surface));
    }
    if (mock_egl.block_swap)
        block_until_released();
    return EGL_TRUE;
}

static struct wl_egl_window *mock_wl_egl_window_create(struct wl_surface *surface,
                                                       int width, int height)
{
    (void)width;
    (void)height;
    for (size_t i = 0; i < MOCK_EGL_SLOTS; i++) {
        if (g_windows[i].live)
            continue;
        g_windows[i] = (struct mock_window){.surface = surface, .live = true};
        mock_egl.window_creates++;
        return (struct wl_egl_window *)(void *)&g_windows[i];
    }
    return NULL;
}

static void mock_wl_egl_window_destroy(struct wl_egl_window *win)
{
    if (!win)
        return;
    ((struct mock_window *)(void *)win)->live = false;
    mock_egl.window_destroys++;
}

static void mock_wl_egl_window_resize(struct wl_egl_window *win,
                                      int width, int height, int dx, int dy)
{
    (void)win;
    (void)dx;
    (void)dy;
    mock_egl.window_resizes++;
    mock_egl.last_resize_width = width;
    mock_egl.last_resize_height = height;
    mock_egl.last_resize_swap = mock_egl.swap_calls;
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
