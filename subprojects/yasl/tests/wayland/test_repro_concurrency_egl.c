/* Regression probes for Wayland EGL API configuration and failure recovery. */
#include "platform/wayland/internal.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../../src/platform/wayland/backend.c"

/* Mock EGL entry points for egl_configure and surface_build_gl checks. */
static EGLBoolean g_mock_choose_ok = EGL_TRUE;
static EGLBoolean g_mock_bind_ok = EGL_TRUE;
static EGLBoolean g_mock_create_ctx_ok = EGL_TRUE;
static EGLenum g_mock_last_bound_api = 0;
static int g_mock_choose_calls = 0;

static EGLBoolean mock_egl_choose_config(EGLDisplay dpy, const EGLint *attrib_list,
                                         EGLConfig *configs, EGLint config_size, EGLint *num_config)
{
    (void)dpy; (void)attrib_list;
    g_mock_choose_calls++;
    if (!g_mock_choose_ok || !configs || config_size < 1 || !num_config)
        return EGL_FALSE;
    configs[0] = (EGLConfig)(uintptr_t)0x1111;
    *num_config = 1;
    return EGL_TRUE;
}

static EGLBoolean mock_egl_bind_api(EGLenum api)
{
    g_mock_last_bound_api = api;
    return g_mock_bind_ok;
}

static struct wl_egl_window *mock_wl_egl_window_create(struct wl_surface *surface, int width, int height)
{
    (void)surface; (void)width; (void)height;
    return (struct wl_egl_window *)(uintptr_t)0x2222;
}

static void mock_wl_egl_window_destroy(struct wl_egl_window *win)
{
    (void)win;
}

static EGLContext mock_egl_create_context(EGLDisplay dpy, EGLConfig config,
                                          EGLContext share_context, const EGLint *attrib_list)
{
    (void)dpy; (void)config; (void)share_context; (void)attrib_list;
    return g_mock_create_ctx_ok ? (EGLContext)(uintptr_t)0x3333 : EGL_NO_CONTEXT;
}

static EGLSurface mock_egl_create_window_surface(EGLDisplay dpy, EGLConfig config,
                                                 EGLNativeWindowType win, const EGLint *attrib_list)
{
    (void)dpy; (void)config; (void)win; (void)attrib_list;
    return (EGLSurface)(uintptr_t)0x4444;
}

static EGLBoolean mock_egl_destroy_context(EGLDisplay dpy, EGLContext ctx)
{
    (void)dpy; (void)ctx;
    return EGL_TRUE;
}

static EGLBoolean mock_egl_destroy_surface(EGLDisplay dpy, EGLSurface surf)
{
    (void)dpy; (void)surf;
    return EGL_TRUE;
}

static EGLContext mock_egl_get_current_context(void)
{
    return EGL_NO_CONTEXT;
}

static EGLBoolean mock_egl_make_current(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx)
{
    (void)dpy; (void)draw; (void)read; (void)ctx;
    return EGL_TRUE;
}

static EGLint mock_egl_get_error(void)
{
    return EGL_SUCCESS;
}

static void reset_mock_egl(void)
{
    memset(&wayland_egl_sym, 0, sizeof(wayland_egl_sym));
    wayland_egl_sym.eglChooseConfig = mock_egl_choose_config;
    wayland_egl_sym.eglBindAPI = mock_egl_bind_api;
    wayland_egl_sym.wl_egl_window_create = mock_wl_egl_window_create;
    wayland_egl_sym.wl_egl_window_destroy = mock_wl_egl_window_destroy;
    wayland_egl_sym.eglCreateContext = mock_egl_create_context;
    wayland_egl_sym.eglCreateWindowSurface = mock_egl_create_window_surface;
    wayland_egl_sym.eglDestroyContext = mock_egl_destroy_context;
    wayland_egl_sym.eglDestroySurface = mock_egl_destroy_surface;
    wayland_egl_sym.eglGetCurrentContext = mock_egl_get_current_context;
    wayland_egl_sym.eglMakeCurrent = mock_egl_make_current;
    wayland_egl_sym.eglGetError = mock_egl_get_error;
    __atomic_store_n(&wayland_egl_sym.ready, true, __ATOMIC_RELEASE);

    g_mock_choose_ok = EGL_TRUE;
    g_mock_bind_ok = EGL_TRUE;
    g_mock_create_ctx_ok = EGL_TRUE;
    g_mock_last_bound_api = 0;
    g_mock_choose_calls = 0;
}

/* Finding 3a: egl_configure must allow creating both OpenGL and OpenGL ES
 * configurations on the same wayland_display. */
static bool test_finding3a_single_api_lock(void)
{
    reset_mock_egl();
    struct wayland_display d = {
        .egl_initialized = true,
        .egl_display = (EGLDisplay)(uintptr_t)0x1,
        .egl_api = 0,
    };
    struct yasl_private_gl_options gl_opts = {
        .api = YASL_PRIVATE_GL_OPENGL, .major = 3, .minor = 3,
        .red_bits = 8, .green_bits = 8, .blue_bits = 8, .alpha_bits = 8,
    };
    struct yasl_private_gl_options gles_opts = {
        .api = YASL_PRIVATE_GL_OPENGL_ES, .major = 2, .minor = 0,
        .red_bits = 8, .green_bits = 8, .blue_bits = 8, .alpha_bits = 8,
    };

    EGLConfig cfg1 = NULL;
    assert(egl_configure(&d, &gl_opts, &cfg1) == true);
    assert(cfg1 != NULL);
    assert(g_mock_last_bound_api == EGL_OPENGL_API);

    EGLConfig cfg2 = NULL;
    bool gles_ok = egl_configure(&d, &gles_opts, &cfg2);
    if (!gles_ok) {
        printf("[FAIL] Finding 3a: egl_configure rejected EGL_OPENGL_ES_API on same display "
               "after EGL_OPENGL_API (d->egl_api=0x%x, choose_calls=%d)\n",
               (unsigned)d.egl_api, g_mock_choose_calls);
        return false;
    }
    assert(g_mock_last_bound_api == EGL_OPENGL_ES_API);
    printf("[PASS] Finding 3a: egl_configure allowed both EGL_OPENGL_API and EGL_OPENGL_ES_API\n");
    return true;
}

/* Finding 3b: A failed eglBindAPI or surface_build_gl call must not leave
 * d->egl_api poisoned for a subsequent surface using another EGL API. */
static bool test_finding3b_poisoned_api_on_failure(void)
{
    bool all_ok = true;

    /* Part (i): eglChooseConfig succeeds, then eglBindAPI fails inside egl_configure. */
    reset_mock_egl();
    struct wayland_display d1 = {
        .egl_initialized = true,
        .egl_display = (EGLDisplay)(uintptr_t)0x1,
        .egl_api = 0,
    };
    struct yasl_private_gl_options gl_opts = {
        .api = YASL_PRIVATE_GL_OPENGL, .major = 3, .minor = 3,
        .red_bits = 8, .green_bits = 8, .blue_bits = 8, .alpha_bits = 8,
    };
    struct yasl_private_gl_options gles_opts = {
        .api = YASL_PRIVATE_GL_OPENGL_ES, .major = 2, .minor = 0,
        .red_bits = 8, .green_bits = 8, .blue_bits = 8, .alpha_bits = 8,
    };

    g_mock_bind_ok = EGL_FALSE;
    EGLConfig cfg1 = NULL;
    assert(egl_configure(&d1, &gl_opts, &cfg1) == false);

    g_mock_bind_ok = EGL_TRUE;
    EGLConfig cfg2 = NULL;
    bool recover_bind = egl_configure(&d1, &gles_opts, &cfg2);
    if (!recover_bind) {
        printf("[FAIL] Finding 3b(i): failed eglBindAPI left d->egl_api poisoned (0x%x), "
               "blocking subsequent EGL_OPENGL_ES_API\n",
               (unsigned)d1.egl_api);
        all_ok = false;
    } else {
        printf("[PASS] Finding 3b(i): failed eglBindAPI did not poison d->egl_api\n");
    }

    /* Part (ii): egl_configure succeeds, then eglCreateContext fails inside surface_build_gl. */
    reset_mock_egl();
    struct wayland_display d2 = {
        .egl_initialized = true,
        .egl_display = (EGLDisplay)(uintptr_t)0x1,
        .egl_api = 0,
    };
    struct wayland_surface s_fail = {
        .conn = &d2,
        .surface = (struct wl_surface *)(uintptr_t)0x9001,
        .width = 64,
        .height = 64,
        .gl_options = gl_opts,
    };
    struct wayland_surface s_next = {
        .conn = &d2,
        .surface = (struct wl_surface *)(uintptr_t)0x9002,
        .width = 64,
        .height = 64,
        .gl_options = gles_opts,
    };

    g_mock_create_ctx_ok = EGL_FALSE;
    assert(surface_build_gl(&s_fail) == false);
    wayland_egl_surface_release(&s_fail);

    g_mock_create_ctx_ok = EGL_TRUE;
    bool recover_ctx = surface_build_gl(&s_next);
    if (!recover_ctx) {
        printf("[FAIL] Finding 3b(ii): failed surface_build_gl (eglCreateContext) left "
               "d->egl_api poisoned (0x%x), blocking subsequent EGL_OPENGL_ES_API\n",
               (unsigned)d2.egl_api);
        all_ok = false;
    } else {
        wayland_egl_surface_release(&s_next);
        printf("[PASS] Finding 3b(ii): failed surface_build_gl did not poison d->egl_api\n");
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
