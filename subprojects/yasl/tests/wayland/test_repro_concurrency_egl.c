/* Public-API wire regression tests for Wayland EGL API selection and partial
 * creation failure recovery. */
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

#include <EGL/egl.h>
#include <wayland-egl.h>

#include <assert.h>
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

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

static EGLBoolean g_mock_choose_ok = EGL_TRUE;
static EGLBoolean g_mock_bind_ok = EGL_TRUE;
static EGLBoolean g_mock_create_ctx_ok = EGL_TRUE;
static EGLBoolean g_mock_create_surf_ok = EGL_TRUE;

static EGLenum g_mock_last_bound_api;
static EGLenum g_mock_last_make_current_api;
static EGLContext g_current_ctx_gl = EGL_NO_CONTEXT;
static EGLContext g_current_ctx_gles = EGL_NO_CONTEXT;

static int g_mock_choose_calls;
static int g_mock_bind_calls;
static int g_win_creates;
static int g_win_destroys;
static int g_ctx_creates;
static int g_ctx_destroys;
static int g_surf_creates;
static int g_surf_destroys;
static uintptr_t g_handle_seq = 0x1000;

static void reset_mock_egl(void)
{
    g_mock_choose_ok = EGL_TRUE;
    g_mock_bind_ok = EGL_TRUE;
    g_mock_create_ctx_ok = EGL_TRUE;
    g_mock_create_surf_ok = EGL_TRUE;
    g_mock_last_bound_api = 0;
    g_mock_last_make_current_api = 0;
    g_current_ctx_gl = EGL_NO_CONTEXT;
    g_current_ctx_gles = EGL_NO_CONTEXT;
    g_mock_choose_calls = 0;
    g_mock_bind_calls = 0;
    g_win_creates = 0;
    g_win_destroys = 0;
    g_ctx_creates = 0;
    g_ctx_destroys = 0;
    g_surf_creates = 0;
    g_surf_destroys = 0;
}

static EGLDisplay mock_egl_get_display(EGLNativeDisplayType dpy)
{
    (void)dpy;
    return (EGLDisplay)(uintptr_t)0x1001;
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
    return EGL_TRUE;
}

static EGLBoolean mock_egl_choose_config(EGLDisplay dpy, const EGLint *attrib_list,
                                         EGLConfig *configs, EGLint config_size,
                                         EGLint *num_config)
{
    (void)dpy;
    (void)attrib_list;
    g_mock_choose_calls++;
    if (!g_mock_choose_ok || !configs || config_size < 1 || !num_config)
        return EGL_FALSE;
    configs[0] = (EGLConfig)(++g_handle_seq);
    *num_config = 1;
    return EGL_TRUE;
}

static EGLBoolean mock_egl_bind_api(EGLenum api)
{
    g_mock_bind_calls++;
    g_mock_last_bound_api = api;
    return g_mock_bind_ok;
}

static EGLContext mock_egl_create_context(EGLDisplay dpy, EGLConfig config,
                                          EGLContext share_context, const EGLint *attrib_list)
{
    (void)dpy;
    (void)config;
    (void)share_context;
    (void)attrib_list;
    if (!g_mock_create_ctx_ok)
        return EGL_NO_CONTEXT;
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
    (void)attrib_list;
    if (!g_mock_create_surf_ok)
        return EGL_NO_SURFACE;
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
    if (surf != EGL_NO_SURFACE)
        g_surf_destroys++;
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

static EGLBoolean mock_egl_make_current(EGLDisplay dpy, EGLSurface draw,
                                        EGLSurface read, EGLContext ctx)
{
    (void)dpy;
    (void)draw;
    (void)read;
    g_mock_last_make_current_api = g_mock_last_bound_api;
    if (g_mock_last_bound_api == EGL_OPENGL_ES_API)
        g_current_ctx_gles = ctx;
    else
        g_current_ctx_gl = ctx;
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
    (void)width;
    (void)height;
    (void)dx;
    (void)dy;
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
 * resolve glibc normally while static libyasl EGL loading binds our stubs. */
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

/* Finding 3a: desktop OpenGL and OpenGL ES surfaces must coexist on the same
 * display and bind their respective EGL APIs on make_current. */
static bool test_finding3a_single_api_lock(void)
{
    reset_mock_egl();
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    struct yasl_surface_options gl_opts = {
        .title = "gl-desktop",
        .width = 160,
        .height = 120,
        .type = YASL_SURFACE_GL,
        .gl = {.es = false, .major = 3, .minor = 3},
    };
    yasl_surface *gl_surf = yasl_surface_create(&gl_opts);
    assert(gl_surf != NULL);
    assert(g_mock_last_bound_api == EGL_OPENGL_API);

    struct yasl_surface_options gles_opts = {
        .title = "gl-es",
        .width = 160,
        .height = 120,
        .type = YASL_SURFACE_GL,
        .gl = {.es = true, .major = 3, .minor = 0},
    };
    yasl_surface *gles_surf = yasl_surface_create(&gles_opts);
    bool ok = true;
    if (!gles_surf) {
        fprintf(stderr,
                "[FAIL] Finding 3a: OpenGL ES surface creation failed after desktop OpenGL "
                "(choose_calls=%d)\n", g_mock_choose_calls);
        ok = false;
    } else {
        assert(g_mock_last_bound_api == EGL_OPENGL_ES_API);

        if (yasl_gl_make_current(gl_surf) != 0 ||
            g_mock_last_make_current_api != EGL_OPENGL_API) {
            fprintf(stderr,
                    "[FAIL] Finding 3a: yasl_gl_make_current(gl_surf) bound API 0x%x\n",
                    (unsigned)g_mock_last_make_current_api);
            ok = false;
        }
        if (yasl_gl_make_current(gles_surf) != 0 ||
            g_mock_last_make_current_api != EGL_OPENGL_ES_API) {
            fprintf(stderr,
                    "[FAIL] Finding 3a: yasl_gl_make_current(gles_surf) bound API 0x%x\n",
                    (unsigned)g_mock_last_make_current_api);
            ok = false;
        }
        assert(yasl_gl_make_current(NULL) == 0);
        assert(yasl_surface_destroy(gles_surf) == 0);
    }

    assert(yasl_surface_destroy(gl_surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);

    if (ok && (g_win_creates != 2 || g_win_destroys != 2 ||
               g_ctx_creates != 2 || g_ctx_destroys != 2 ||
               g_surf_creates != 2 || g_surf_destroys != 2)) {
        fprintf(stderr,
                "[FAIL] Finding 3a: mismatched EGL handle counts "
                "win=%d/%d ctx=%d/%d surf=%d/%d\n",
                g_win_creates, g_win_destroys, g_ctx_creates, g_ctx_destroys,
                g_surf_creates, g_surf_destroys);
        ok = false;
    }
    if (ok)
        printf("[PASS] Finding 3a: desktop OpenGL and OpenGL ES surfaces coexist cleanly\n");
    return ok;
}

/* Finding 3b: failed eglBindAPI or eglCreateContext during desktop GL creation
 * must clean up partial EGL handles and allow subsequent OpenGL ES creation. */
static bool test_finding3b_poisoned_api_on_failure(void)
{
    bool all_ok = true;

    /* Part (i): eglBindAPI fails on desktop GL surface creation. */
    {
        reset_mock_egl();
        struct mc *mc = mc_start(NULL);
        assert(mc != NULL);
        assert(mc_init_yasl(mc, NULL) == 0);

        struct yasl_surface_options gl_opts = {
            .title = "gl-bind-fail",
            .width = 128,
            .height = 96,
            .type = YASL_SURFACE_GL,
            .gl = {.es = false, .major = 3, .minor = 3},
        };
        g_mock_bind_ok = EGL_FALSE;
        yasl_surface *failed = yasl_surface_create(&gl_opts);
        assert(failed == NULL);
        assert(g_mock_bind_calls >= 1 && g_mock_last_bound_api == EGL_OPENGL_API);
        assert(g_win_creates == g_win_destroys);
        assert(g_ctx_creates == g_ctx_destroys);
        assert(g_surf_creates == g_surf_destroys);

        g_mock_bind_ok = EGL_TRUE;
        struct yasl_surface_options gles_opts = {
            .title = "gles-after-bind-fail",
            .width = 128,
            .height = 96,
            .type = YASL_SURFACE_GL,
            .gl = {.es = true, .major = 2, .minor = 0},
        };
        yasl_surface *gles = yasl_surface_create(&gles_opts);
        if (!gles) {
            fprintf(stderr,
                    "[FAIL] Finding 3b(i): failed eglBindAPI blocked subsequent OpenGL ES surface\n");
            all_ok = false;
        } else {
            assert(yasl_gl_make_current(gles) == 0);
            assert(g_mock_last_make_current_api == EGL_OPENGL_ES_API);
            assert(yasl_gl_make_current(NULL) == 0);
            assert(yasl_surface_destroy(gles) == 0);
            printf("[PASS] Finding 3b(i): failed eglBindAPI left display clean for OpenGL ES\n");
        }

        assert(yasl_shutdown() == 0);
        mc_stop(mc);
        assert(g_win_creates == g_win_destroys);
        assert(g_ctx_creates == g_ctx_destroys);
        assert(g_surf_creates == g_surf_destroys);
    }

    /* Part (ii): eglCreateContext and eglCreateWindowSurface failures on desktop GL. */
    {
        reset_mock_egl();
        struct mc *mc = mc_start(NULL);
        assert(mc != NULL);
        assert(mc_init_yasl(mc, NULL) == 0);

        struct yasl_surface_options gl_opts = {
            .title = "gl-ctx-fail",
            .width = 128,
            .height = 96,
            .type = YASL_SURFACE_GL,
            .gl = {.es = false, .major = 3, .minor = 3},
        };
        g_mock_create_ctx_ok = EGL_FALSE;
        yasl_surface *failed_ctx = yasl_surface_create(&gl_opts);
        assert(failed_ctx == NULL);
        if (g_win_creates != 1 || g_win_destroys != 1 ||
            g_ctx_creates != 0 || g_ctx_destroys != 0 ||
            g_surf_creates != 0 || g_surf_destroys != 0) {
            fprintf(stderr,
                    "[FAIL] Finding 3b(ii): eglCreateContext failure leaked partial handles "
                    "win=%d/%d ctx=%d/%d surf=%d/%d\n",
                    g_win_creates, g_win_destroys, g_ctx_creates, g_ctx_destroys,
                    g_surf_creates, g_surf_destroys);
            all_ok = false;
        }

        g_mock_create_ctx_ok = EGL_TRUE;
        g_mock_create_surf_ok = EGL_FALSE;
        yasl_surface *failed_surf = yasl_surface_create(&gl_opts);
        assert(failed_surf == NULL);
        if (g_win_creates != 2 || g_win_destroys != 2 ||
            g_ctx_creates != 1 || g_ctx_destroys != 1 ||
            g_surf_creates != 0 || g_surf_destroys != 0) {
            fprintf(stderr,
                    "[FAIL] Finding 3b(ii): eglCreateWindowSurface failure leaked partial handles "
                    "win=%d/%d ctx=%d/%d surf=%d/%d\n",
                    g_win_creates, g_win_destroys, g_ctx_creates, g_ctx_destroys,
                    g_surf_creates, g_surf_destroys);
            all_ok = false;
        }

        g_mock_create_surf_ok = EGL_TRUE;
        struct yasl_surface_options gles_opts = {
            .title = "gles-after-ctx-fail",
            .width = 128,
            .height = 96,
            .type = YASL_SURFACE_GL,
            .gl = {.es = true, .major = 2, .minor = 0},
        };
        yasl_surface *gles = yasl_surface_create(&gles_opts);
        if (!gles) {
            fprintf(stderr,
                    "[FAIL] Finding 3b(ii): failed eglCreateContext blocked subsequent OpenGL ES surface\n");
            all_ok = false;
        } else {
            assert(yasl_gl_make_current(gles) == 0);
            assert(g_mock_last_make_current_api == EGL_OPENGL_ES_API);
            assert(yasl_gl_make_current(NULL) == 0);
            assert(yasl_surface_destroy(gles) == 0);
            printf("[PASS] Finding 3b(ii): failed context/surface creation cleaned up and recovered\n");
        }

        assert(yasl_shutdown() == 0);
        mc_stop(mc);
        if (g_win_creates != g_win_destroys ||
            g_ctx_creates != g_ctx_destroys ||
            g_surf_creates != g_surf_destroys) {
            fprintf(stderr,
                    "[FAIL] Finding 3b(ii): unbalanced final handle counts "
                    "win=%d/%d ctx=%d/%d surf=%d/%d\n",
                    g_win_creates, g_win_destroys, g_ctx_creates, g_ctx_destroys,
                    g_surf_creates, g_surf_destroys);
            all_ok = false;
        }
    }

    return all_ok;
}

int main(void)
{
    bool ok3a = test_finding3a_single_api_lock();
    bool ok3b = test_finding3b_poisoned_api_on_failure();

    if (ok3a && ok3b) {
        printf("ALL CHECKS PASSED\n");
        return 0;
    }
    printf("REGRESSION CONFIRMED: one or more checks failed\n");
    return 1;
}

#endif
