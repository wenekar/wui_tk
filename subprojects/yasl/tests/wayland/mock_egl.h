/* Mock libEGL.so.1 and libwayland-egl.so.1 for public-API Wayland tests that create GL
 * surfaces. Linking mock_egl.c into a test executable interposes dlopen, dlsym, and dlclose,
 * so the static libyasl binds these stubs instead of the system libraries. */
#ifndef YASL_TEST_WAYLAND_MOCK_EGL_H
#define YASL_TEST_WAYLAND_MOCK_EGL_H

#include <EGL/egl.h>
#include <stdbool.h>

/* Behavior knobs and call counters of the mock EGL. Tests set knobs after mock_egl_reset and
 * read counters after the calls under test. The stubs do not synchronize, so only one thread
 * at a time can call into the mock. */
struct mock_egl_state {
    /* Extension string of an initialized display. */
    const char *extensions;
    /* Name that eglGetDisplayDriverName returns. A non-NULL name adds EGL_MESA_query_driver to
     * the display extensions and exports eglGetDisplayDriverName through eglGetProcAddress;
     * NULL omits both, as NVIDIA's EGL does. */
    const char *driver_name;
    /* When true, eglSwapBuffers commits the wl_surface of the swapped surface's
     * wl_egl_window, as Mesa's EGL does. */
    bool commit_on_swap;
    /* Make eglChooseConfig, eglBindAPI, eglCreateContext, or eglCreateWindowSurface fail. */
    bool fail_choose_config;
    bool fail_bind_api;
    bool fail_create_context;
    bool fail_create_surface;

    /* Client API of the last eglBindAPI call and the API bound at the last eglMakeCurrent. */
    EGLenum last_bound_api;
    EGLenum last_make_current_api;
    int choose_calls;
    int bind_calls;
    int window_creates;
    int window_destroys;
    int window_resizes;
    int last_resize_width;
    int last_resize_height;
    /* Successful creations; failed calls count only in create_surface_calls. */
    int context_creates;
    int context_destroys;
    int create_surface_calls;
    int surface_creates;
    int surface_destroys;
    /* EGL_GL_COLORSPACE_KHR of the last eglCreateWindowSurface call, if present. */
    bool last_surface_had_colorspace;
    EGLint last_surface_colorspace;
    int swap_calls;
    int driver_name_queries;
};

/* State of the mock EGL that every stub reads and updates. */
extern struct mock_egl_state mock_egl;

/* Zeroes every counter, clears the current contexts and surfaces, and restores the default
 * knobs: extensions "EGL_KHR_create_context", driver_name "radeonsi", commit_on_swap true,
 * and no injected failures. Call it while no mock EGL surface or window exists. */
void mock_egl_reset(void);

#endif
