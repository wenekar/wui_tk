/* Public-API wire regression tests for Wayland EGL API selection and partial
 * creation failure recovery. */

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
#include <stdbool.h>
#include <stdio.h>

/* Finding 3a: desktop OpenGL and OpenGL ES surfaces must coexist on the same
 * display and bind their respective EGL APIs on make_current. */
static bool test_finding3a_single_api_lock(void)
{
    mock_egl_reset();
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
    assert(mock_egl.last_bound_api == EGL_OPENGL_API);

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
                "(choose_calls=%d)\n", mock_egl.choose_calls);
        ok = false;
    } else {
        assert(mock_egl.last_bound_api == EGL_OPENGL_ES_API);

        if (yasl_gl_make_current(gl_surf) != 0 ||
            mock_egl.last_make_current_api != EGL_OPENGL_API) {
            fprintf(stderr,
                    "[FAIL] Finding 3a: yasl_gl_make_current(gl_surf) bound API 0x%x\n",
                    (unsigned)mock_egl.last_make_current_api);
            ok = false;
        }
        if (yasl_gl_make_current(gles_surf) != 0 ||
            mock_egl.last_make_current_api != EGL_OPENGL_ES_API) {
            fprintf(stderr,
                    "[FAIL] Finding 3a: yasl_gl_make_current(gles_surf) bound API 0x%x\n",
                    (unsigned)mock_egl.last_make_current_api);
            ok = false;
        }
        assert(yasl_gl_make_current(NULL) == 0);
        assert(yasl_surface_destroy(gles_surf) == 0);
    }

    assert(yasl_surface_destroy(gl_surf) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);

    if (ok && (mock_egl.window_creates != 2 || mock_egl.window_destroys != 2 ||
               mock_egl.context_creates != 2 || mock_egl.context_destroys != 2 ||
               mock_egl.surface_creates != 2 || mock_egl.surface_destroys != 2)) {
        fprintf(stderr,
                "[FAIL] Finding 3a: mismatched EGL handle counts "
                "win=%d/%d ctx=%d/%d surf=%d/%d\n",
                mock_egl.window_creates, mock_egl.window_destroys, mock_egl.context_creates, mock_egl.context_destroys,
                mock_egl.surface_creates, mock_egl.surface_destroys);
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
        mock_egl_reset();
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
        mock_egl.fail_bind_api = true;
        yasl_surface *failed = yasl_surface_create(&gl_opts);
        assert(failed == NULL);
        assert(mock_egl.bind_calls >= 1 && mock_egl.last_bound_api == EGL_OPENGL_API);
        assert(mock_egl.window_creates == mock_egl.window_destroys);
        assert(mock_egl.context_creates == mock_egl.context_destroys);
        assert(mock_egl.surface_creates == mock_egl.surface_destroys);

        mock_egl.fail_bind_api = false;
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
            assert(mock_egl.last_make_current_api == EGL_OPENGL_ES_API);
            assert(yasl_gl_make_current(NULL) == 0);
            assert(yasl_surface_destroy(gles) == 0);
            printf("[PASS] Finding 3b(i): failed eglBindAPI left display clean for OpenGL ES\n");
        }

        assert(yasl_shutdown() == 0);
        mc_stop(mc);
        assert(mock_egl.window_creates == mock_egl.window_destroys);
        assert(mock_egl.context_creates == mock_egl.context_destroys);
        assert(mock_egl.surface_creates == mock_egl.surface_destroys);
    }

    /* Part (ii): eglCreateContext and eglCreateWindowSurface failures on desktop GL. */
    {
        mock_egl_reset();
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
        mock_egl.fail_create_context = true;
        yasl_surface *failed_ctx = yasl_surface_create(&gl_opts);
        assert(failed_ctx == NULL);
        if (mock_egl.window_creates != 1 || mock_egl.window_destroys != 1 ||
            mock_egl.context_creates != 0 || mock_egl.context_destroys != 0 ||
            mock_egl.surface_creates != 0 || mock_egl.surface_destroys != 0) {
            fprintf(stderr,
                    "[FAIL] Finding 3b(ii): eglCreateContext failure leaked partial handles "
                    "win=%d/%d ctx=%d/%d surf=%d/%d\n",
                    mock_egl.window_creates, mock_egl.window_destroys, mock_egl.context_creates, mock_egl.context_destroys,
                    mock_egl.surface_creates, mock_egl.surface_destroys);
            all_ok = false;
        }

        mock_egl.fail_create_context = false;
        mock_egl.fail_create_surface = true;
        yasl_surface *failed_surf = yasl_surface_create(&gl_opts);
        assert(failed_surf == NULL);
        if (mock_egl.window_creates != 2 || mock_egl.window_destroys != 2 ||
            mock_egl.context_creates != 1 || mock_egl.context_destroys != 1 ||
            mock_egl.surface_creates != 0 || mock_egl.surface_destroys != 0) {
            fprintf(stderr,
                    "[FAIL] Finding 3b(ii): eglCreateWindowSurface failure leaked partial handles "
                    "win=%d/%d ctx=%d/%d surf=%d/%d\n",
                    mock_egl.window_creates, mock_egl.window_destroys, mock_egl.context_creates, mock_egl.context_destroys,
                    mock_egl.surface_creates, mock_egl.surface_destroys);
            all_ok = false;
        }

        mock_egl.fail_create_surface = false;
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
            assert(mock_egl.last_make_current_api == EGL_OPENGL_ES_API);
            assert(yasl_gl_make_current(NULL) == 0);
            assert(yasl_surface_destroy(gles) == 0);
            printf("[PASS] Finding 3b(ii): failed context/surface creation cleaned up and recovered\n");
        }

        assert(yasl_shutdown() == 0);
        mc_stop(mc);
        if (mock_egl.window_creates != mock_egl.window_destroys ||
            mock_egl.context_creates != mock_egl.context_destroys ||
            mock_egl.surface_creates != mock_egl.surface_destroys) {
            fprintf(stderr,
                    "[FAIL] Finding 3b(ii): unbalanced final handle counts "
                    "win=%d/%d ctx=%d/%d surf=%d/%d\n",
                    mock_egl.window_creates, mock_egl.window_destroys, mock_egl.context_creates, mock_egl.context_destroys,
                    mock_egl.surface_creates, mock_egl.surface_destroys);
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
