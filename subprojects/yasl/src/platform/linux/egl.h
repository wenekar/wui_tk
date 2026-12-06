#ifndef YASL_PRIVATE_LINUX_EGL_H
#define YASL_PRIVATE_LINUX_EGL_H

#include "common/backend.h"
#include "common/gl_options.h"

#if defined(YASL_HAS_EGL) && YASL_HAS_EGL

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdbool.h>

struct yasl_linux_egl_display {
    EGLDisplay display;
    bool initialized;
    /* True when eglGetDisplayDriverName (EGL_MESA_query_driver) returns the name of a Mesa DRI
     * driver other than zink. Those drivers commit through Mesa's EGL Wayland platform, which
     * creates no wp_fifo_v1, wp_commit_timer_v1, or wp_tearing_control_v1 on the window's
     * wl_surface. Zink presents through Mesa's Vulkan WSI, which creates its own, and EGL
     * implementations without the extension (NVIDIA) can create their own too. On X11, the
     * DRI3 loader of the hardware drivers numbers the swaps of an EGL drawable 1, 2, 3, ...
     * as Present serials (swrast presents without Present), while zink presents through
     * Mesa's Vulkan X11 WSI, which restarts the serials with each swapchain. */
    bool mesa_dri;
};

bool yasl_linux_egl_load(void);
bool yasl_linux_egl_display_open(struct yasl_linux_egl_display *d,
                                 EGLenum platform, void *native_display);
void yasl_linux_egl_display_close(struct yasl_linux_egl_display *d);
EGLenum yasl_linux_egl_api(const struct yasl_private_gl_options *o);
bool yasl_linux_egl_choose_config(const struct yasl_linux_egl_display *d,
                                  const struct yasl_private_gl_options *o,
                                  EGLConfig *out, EGLint *out_visual_id);
/* Writes the swap interval range of config to *min and *max. eglSwapInterval clamps every
 * interval to this range, which Mesa narrows under its vblank_mode option: vblank_mode=0
 * narrows the range to 0 through 0. Returns false, and leaves *min and *max unchanged, when
 * EGL does not report the range. */
bool yasl_linux_egl_config_swap_range(const struct yasl_linux_egl_display *d, EGLConfig config,
                                      EGLint *min, EGLint *max);
EGLContext yasl_linux_egl_create_context(const struct yasl_linux_egl_display *d,
                                         EGLConfig config,
                                         const struct yasl_private_gl_options *o,
                                         EGLContext share);
EGLSurface yasl_linux_egl_create_window_surface(const struct yasl_linux_egl_display *d,
                                                EGLConfig config,
                                                const struct yasl_private_gl_options *o,
                                                void *native_window);
bool yasl_linux_egl_make_current(const struct yasl_linux_egl_display *d,
                                 EGLSurface surf, EGLContext ctx,
                                 const struct yasl_private_gl_options *o);
void yasl_linux_egl_destroy_surface_context(const struct yasl_linux_egl_display *d,
                                            EGLSurface *surf, EGLContext *ctx,
                                            const struct yasl_private_gl_options *o);
bool yasl_linux_egl_swap_interval(const struct yasl_linux_egl_display *d, int interval);
bool yasl_linux_egl_swap_buffers(const struct yasl_linux_egl_display *d, EGLSurface surf);
yasl_private_gl_proc yasl_linux_egl_get_proc_address(const char *name);
bool yasl_linux_egl_has_extension(const struct yasl_linux_egl_display *d, const char *ext);
bool yasl_linux_egl_is_current_surface(EGLSurface surf);

#if defined(YASL_HAS_WAYLAND_EGL) && YASL_HAS_WAYLAND_EGL
struct wl_egl_window;
struct wl_surface;

bool yasl_linux_wl_egl_load(void);
struct wl_egl_window *yasl_linux_wl_egl_window_create(struct wl_surface *surface,
                                                      int width, int height);
void yasl_linux_wl_egl_window_destroy(struct wl_egl_window *window);
void yasl_linux_wl_egl_window_resize(struct wl_egl_window *window,
                                     int width, int height, int dx, int dy);
#endif

#endif /* YASL_HAS_EGL */

#endif
