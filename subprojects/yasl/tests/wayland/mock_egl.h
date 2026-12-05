/* Mock libEGL.so.1 and libwayland-egl.so.1 for public-API Wayland tests that create GL
 * surfaces. Linking mock_egl.c into a test executable interposes dlopen, dlsym, and dlclose,
 * so the static libyasl binds these stubs instead of the system libraries. */
#ifndef YASL_TEST_WAYLAND_MOCK_EGL_H
#define YASL_TEST_WAYLAND_MOCK_EGL_H

#include <EGL/egl.h>
#include <stdbool.h>

/* Behavior knobs and call counters of the mock EGL. Tests set knobs after mock_egl_reset and
 * read counters after the calls under test. The stubs do not synchronize, so only one thread
 * at a time can call into the mock, and a test reads the counters that a rendering thread
 * changes only after joining that thread. */
struct mock_egl_state {
    /* Extension string of an initialized display. */
    const char *extensions;
    /* Name that eglGetDisplayDriverName returns. A non-NULL name adds EGL_MESA_query_driver to
     * the display extensions and exports eglGetDisplayDriverName through eglGetProcAddress;
     * NULL omits both, as NVIDIA's EGL does. */
    const char *driver_name;
    /* When true, the display advertises EGL_MESA_query_driver and exports
     * eglGetDisplayDriverName even while driver_name is NULL. */
    bool force_query_driver;
    /* When true, eglGetProcAddress returns NULL for eglGetDisplayDriverName, although the
     * display advertises EGL_MESA_query_driver. */
    bool hide_driver_name_proc;
    /* When true, eglSwapBuffers commits the wl_surface of the swapped surface's
     * wl_egl_window and flushes the display, as Mesa's EGL does. */
    bool commit_on_swap;
    /* Registry name of the compositor's wl_shm. When nonzero, each wl_egl_window binds that
     * wl_shm at its first swap, and eglSwapBuffers attaches a wl_buffer of the back buffer's
     * size before its commit, as Mesa does; when 0, the commit carries no buffer. As in Mesa,
     * a surface receives its back buffer at mock_egl_draw(), or at eglSwapBuffers when nothing was
     * drawn since the last swap, with its wl_egl_window's size at that moment. */
    uint32_t shm_name;
    /* When true, eglChooseConfig, eglBindAPI, eglCreateContext, or eglCreateWindowSurface
     * fails. */
    bool fail_choose_config;
    bool fail_bind_api;
    bool fail_create_context;
    bool fail_create_surface;
    /* When true, eglSwapBuffers fails with EGL_BAD_ALLOC before its commit, as Mesa's does when
     * it cannot allocate a back buffer. */
    bool fail_swap;
    /* When true, eglSwapBuffers blocks after its commit and flush until mock_egl_release(),
     * so events for that commit can arrive while the swap runs. */
    bool block_swap;
    /* When true, eglMakeCurrent with a context blocks until mock_egl_release(), so a test
     * can change state while a YASL call waits inside EGL before its swap. */
    bool block_make_current;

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
    /* swap_calls at the last wl_egl_window_resize call, so a resize made right before the
     * N-th eglSwapBuffers records N - 1, and one made right after it records N. */
    int last_resize_swap;
    /* Size of the back buffer that the last successful eglSwapBuffers presented. */
    int last_swap_width;
    int last_swap_height;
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

/* Stands for GL drawing into the surface that is current on the calling thread: the surface
 * receives a back buffer at its wl_egl_window's size unless it already has one since its last
 * swap. */
void mock_egl_draw(void);

/* Waits up to timeout_ms for an EGL call that block_swap or block_make_current blocks.
 * Returns false on timeout. Any thread can call it. */
bool mock_egl_wait_blocked(int timeout_ms);

/* Lets the EGL calls that block_swap or block_make_current blocks return; later calls do not
 * block until mock_egl_reset(). Any thread can call it. */
void mock_egl_release(void);

#endif
