#define _POSIX_C_SOURCE 200809L

#include "platform/linux/egl.h"

#if defined(YASL_HAS_EGL) && YASL_HAS_EGL

#if defined(YASL_HAS_WAYLAND_EGL) && YASL_HAS_WAYLAND_EGL
#include <wayland-egl.h>
#endif

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct linux_dl_entry {
    const char *name;
    size_t offset;
};

static struct {
    bool ready;
    __typeof__(eglGetDisplay) *eglGetDisplay;
    __typeof__(eglInitialize) *eglInitialize;
    __typeof__(eglTerminate) *eglTerminate;
    __typeof__(eglChooseConfig) *eglChooseConfig;
    __typeof__(eglBindAPI) *eglBindAPI;
    __typeof__(eglCreateContext) *eglCreateContext;
    __typeof__(eglCreateWindowSurface) *eglCreateWindowSurface;
    __typeof__(eglDestroyContext) *eglDestroyContext;
    __typeof__(eglDestroySurface) *eglDestroySurface;
    __typeof__(eglGetError) *eglGetError;
    __typeof__(eglGetCurrentContext) *eglGetCurrentContext;
    __typeof__(eglMakeCurrent) *eglMakeCurrent;
    __typeof__(eglGetProcAddress) *eglGetProcAddress;
    __typeof__(eglSwapInterval) *eglSwapInterval;
    __typeof__(eglSwapBuffers) *eglSwapBuffers;
    /* Optional symbols: real libEGL exports them, while minimal test stubs omit them. */
    __typeof__(eglGetConfigAttrib) *eglGetConfigAttrib;
    __typeof__(eglGetCurrentSurface) *eglGetCurrentSurface;
    __typeof__(eglQueryString) *eglQueryString;
#ifdef EGL_VERSION_1_5
    __typeof__(eglGetPlatformDisplay) *eglGetPlatformDisplay;
#endif
} egl_sym;

static pthread_mutex_t egl_load_mutex = PTHREAD_MUTEX_INITIALIZER;

static bool linux_dl_load_table(const char *soname, void **handle_out, void *base,
                                const struct linux_dl_entry *entries, size_t count)
{
    void *h = dlopen(soname, RTLD_LAZY | RTLD_LOCAL);
    if (!h)
        return false;
    for (size_t i = 0; i < count; i++) {
        void *sym = dlsym(h, entries[i].name);
        if (!sym) {
            dlclose(h);
            return false;
        }
        memcpy((char *)base + entries[i].offset, &sym, sizeof(sym));
    }
    *handle_out = h;
    return true;
}

static void linux_dl_load_optional(void *handle, void *base,
                                   const struct linux_dl_entry *entries, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        void *sym = dlsym(handle, entries[i].name);
        if (sym)
            memcpy((char *)base + entries[i].offset, &sym, sizeof(sym));
    }
}

bool yasl_linux_egl_load(void)
{
    if (__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE))
        return true;
    pthread_mutex_lock(&egl_load_mutex);
    if (egl_sym.ready) {
        pthread_mutex_unlock(&egl_load_mutex);
        return true;
    }
#define EGL_ENTRY(sym) { #sym, offsetof(__typeof__(egl_sym), sym) }
    static const struct linux_dl_entry required_entries[] = {
        EGL_ENTRY(eglGetDisplay),
        EGL_ENTRY(eglInitialize),
        EGL_ENTRY(eglTerminate),
        EGL_ENTRY(eglChooseConfig),
        EGL_ENTRY(eglBindAPI),
        EGL_ENTRY(eglCreateContext),
        EGL_ENTRY(eglCreateWindowSurface),
        EGL_ENTRY(eglDestroyContext),
        EGL_ENTRY(eglDestroySurface),
        EGL_ENTRY(eglGetError),
        EGL_ENTRY(eglGetCurrentContext),
        EGL_ENTRY(eglMakeCurrent),
        EGL_ENTRY(eglGetProcAddress),
        EGL_ENTRY(eglSwapInterval),
        EGL_ENTRY(eglSwapBuffers),
    };
    static const struct linux_dl_entry optional_entries[] = {
        EGL_ENTRY(eglGetConfigAttrib),
        EGL_ENTRY(eglGetCurrentSurface),
        EGL_ENTRY(eglQueryString),
#ifdef EGL_VERSION_1_5
        EGL_ENTRY(eglGetPlatformDisplay),
#endif
    };
#undef EGL_ENTRY
    void *handle = NULL;
    bool ok = linux_dl_load_table("libEGL.so.1", &handle, &egl_sym,
                                  required_entries,
                                  sizeof(required_entries) / sizeof(required_entries[0]));
    if (!ok) {
        memset(&egl_sym, 0, sizeof(egl_sym));
    } else {
        linux_dl_load_optional(handle, &egl_sym, optional_entries,
                               sizeof(optional_entries) / sizeof(optional_entries[0]));
        __atomic_store_n(&egl_sym.ready, true, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&egl_load_mutex);
    return ok;
}

static int egl_failure_errno(void)
{
    return egl_sym.eglGetError && egl_sym.eglGetError() == EGL_CONTEXT_LOST
        ? ENOTCONN : EINVAL;
}

static bool egl_ext_list_has(const char *list, const char *ext)
{
    if (!list || !ext || !*ext)
        return false;
    size_t ext_len = strlen(ext);
    const char *p = list;
    while (*p) {
        while (*p == ' ')
            p++;
        const char *start = p;
        while (*p && *p != ' ')
            p++;
        if ((size_t)(p - start) == ext_len && memcmp(start, ext, ext_len) == 0)
            return true;
    }
    return false;
}

bool yasl_linux_egl_has_extension(const struct yasl_linux_egl_display *d, const char *ext)
{
    if (!ext || !*ext || !__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE) ||
        !egl_sym.eglQueryString)
        return false;
    EGLDisplay display = EGL_NO_DISPLAY;
    if (d) {
        if (!d->initialized || d->display == EGL_NO_DISPLAY)
            return false;
        display = d->display;
    }
    return egl_ext_list_has(egl_sym.eglQueryString(display, EGL_EXTENSIONS), ext);
}

/* Mesa's eglGetDisplayDriverName asserts that the display supports EGL_MESA_query_driver,
 * so the extension check must come first. */
static bool egl_display_is_mesa_dri(EGLDisplay display)
{
#ifdef EGL_MESA_query_driver
    if (!egl_sym.eglQueryString || !egl_sym.eglGetProcAddress ||
        !egl_ext_list_has(egl_sym.eglQueryString(display, EGL_EXTENSIONS), "EGL_MESA_query_driver"))
        return false;
    PFNEGLGETDISPLAYDRIVERNAMEPROC get_driver_name = NULL;
    __eglMustCastToProperFunctionPointerType proc =
        egl_sym.eglGetProcAddress("eglGetDisplayDriverName");
    memcpy(&get_driver_name, &proc, sizeof(get_driver_name));
    const char *name = get_driver_name ? get_driver_name(display) : NULL;
    return name && *name && strcmp(name, "zink") != 0;
#else
    (void)display;
    return false;
#endif
}

bool yasl_linux_egl_display_open(struct yasl_linux_egl_display *d,
                                 EGLenum platform, void *native_display)
{
    if (!d || !native_display)
        return false;
    if (d->initialized && d->display != EGL_NO_DISPLAY)
        return true;
    if (!yasl_linux_egl_load())
        return false;

    EGLDisplay display = EGL_NO_DISPLAY;
    if (platform != 0) {
#ifdef EGL_VERSION_1_5
        if (egl_sym.eglGetPlatformDisplay)
            display = egl_sym.eglGetPlatformDisplay(platform, native_display, NULL);
#endif
#ifdef EGL_EXT_platform_base
        if (display == EGL_NO_DISPLAY && egl_sym.eglQueryString && egl_sym.eglGetProcAddress) {
            const char *client_exts = egl_sym.eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
            if (egl_ext_list_has(client_exts, "EGL_EXT_platform_base")) {
                PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display_ext = NULL;
                __eglMustCastToProperFunctionPointerType proc =
                    egl_sym.eglGetProcAddress("eglGetPlatformDisplayEXT");
                memcpy(&get_platform_display_ext, &proc, sizeof(get_platform_display_ext));
                if (get_platform_display_ext)
                    display = get_platform_display_ext(platform, native_display, NULL);
            }
        }
#endif
    }
    if (display == EGL_NO_DISPLAY)
        display = egl_sym.eglGetDisplay((EGLNativeDisplayType)native_display);
    if (display == EGL_NO_DISPLAY) {
        d->display = EGL_NO_DISPLAY;
        d->initialized = false;
        d->mesa_dri = false;
        return false;
    }

    EGLint major = 0, minor = 0;
    if (egl_sym.eglInitialize(display, &major, &minor) != EGL_TRUE) {
        d->display = EGL_NO_DISPLAY;
        d->initialized = false;
        d->mesa_dri = false;
        return false;
    }
    d->display = display;
    d->initialized = true;
    d->mesa_dri = egl_display_is_mesa_dri(display);
    return true;
}

void yasl_linux_egl_display_close(struct yasl_linux_egl_display *d)
{
    if (!d)
        return;
    if (d->initialized && d->display != EGL_NO_DISPLAY &&
        __atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE) && egl_sym.eglTerminate)
        egl_sym.eglTerminate(d->display);
    d->display = EGL_NO_DISPLAY;
    d->initialized = false;
    d->mesa_dri = false;
}

EGLenum yasl_linux_egl_api(const struct yasl_private_gl_options *o)
{
    return (o && o->api == YASL_PRIVATE_GL_OPENGL_ES) ? EGL_OPENGL_ES_API : EGL_OPENGL_API;
}

bool yasl_linux_egl_choose_config(const struct yasl_linux_egl_display *d,
                                  const struct yasl_private_gl_options *o,
                                  EGLConfig *out, EGLint *out_visual_id)
{
    if (!d || !d->initialized || d->display == EGL_NO_DISPLAY || !o || !out)
        return false;
    if (!__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE))
        return false;
    if (egl_sym.eglBindAPI(yasl_linux_egl_api(o)) != EGL_TRUE)
        return false;

    EGLint renderable = o->api == YASL_PRIVATE_GL_OPENGL_ES
        ? EGL_OPENGL_ES2_BIT : EGL_OPENGL_BIT;
#ifdef EGL_OPENGL_ES_BIT
    if (o->api == YASL_PRIVATE_GL_OPENGL_ES && o->major < 2)
        renderable = EGL_OPENGL_ES_BIT;
#endif
#ifdef EGL_OPENGL_ES3_BIT_KHR
    if (o->api == YASL_PRIVATE_GL_OPENGL_ES && o->major >= 3)
        renderable = EGL_OPENGL_ES3_BIT_KHR;
#endif

    EGLint attrs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, renderable,
        EGL_RED_SIZE, o->red_bits,
        EGL_GREEN_SIZE, o->green_bits,
        EGL_BLUE_SIZE, o->blue_bits,
        EGL_ALPHA_SIZE, o->alpha_bits,
        EGL_DEPTH_SIZE, o->depth_bits,
        EGL_STENCIL_SIZE, o->stencil_bits,
        EGL_SAMPLE_BUFFERS, o->samples > 0 ? 1 : 0,
        EGL_SAMPLES, o->samples,
        EGL_NONE,
    };
    EGLConfig config = NULL;
    EGLint count = 0;
    if (egl_sym.eglChooseConfig(d->display, attrs, &config, 1, &count) != EGL_TRUE || count < 1)
        return false;

    if (out_visual_id) {
        EGLint visual_id = 0;
        if (!egl_sym.eglGetConfigAttrib ||
            egl_sym.eglGetConfigAttrib(d->display, config, EGL_NATIVE_VISUAL_ID, &visual_id) != EGL_TRUE)
            return false;
        *out_visual_id = visual_id;
    }
    *out = config;
    return true;
}

bool yasl_linux_egl_config_swap_range(const struct yasl_linux_egl_display *d, EGLConfig config,
                                      EGLint *min, EGLint *max)
{
    if (!d || !d->initialized || d->display == EGL_NO_DISPLAY || !config || !min || !max)
        return false;
    if (!__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE) || !egl_sym.eglGetConfigAttrib)
        return false;
    EGLint lo = 0, hi = 0;
    if (egl_sym.eglGetConfigAttrib(d->display, config, EGL_MIN_SWAP_INTERVAL, &lo) != EGL_TRUE ||
        egl_sym.eglGetConfigAttrib(d->display, config, EGL_MAX_SWAP_INTERVAL, &hi) != EGL_TRUE ||
        lo > hi)
        return false;
    *min = lo;
    *max = hi;
    return true;
}

EGLContext yasl_linux_egl_create_context(const struct yasl_linux_egl_display *d,
                                         EGLConfig config,
                                         const struct yasl_private_gl_options *o,
                                         EGLContext share)
{
    if (!d || !d->initialized || d->display == EGL_NO_DISPLAY || !config || !o)
        return EGL_NO_CONTEXT;
    if (!__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE))
        return EGL_NO_CONTEXT;
    if (egl_sym.eglBindAPI(yasl_linux_egl_api(o)) != EGL_TRUE)
        return EGL_NO_CONTEXT;

    EGLint attrs[16];
    int n = 0;
    if (o->api == YASL_PRIVATE_GL_OPENGL_ES) {
        attrs[n++] = EGL_CONTEXT_CLIENT_VERSION;
        attrs[n++] = o->major;
        if (o->minor > 0) {
            attrs[n++] = EGL_CONTEXT_MINOR_VERSION_KHR;
            attrs[n++] = o->minor;
        }
    } else {
        attrs[n++] = EGL_CONTEXT_MAJOR_VERSION_KHR;
        attrs[n++] = o->major;
        attrs[n++] = EGL_CONTEXT_MINOR_VERSION_KHR;
        attrs[n++] = o->minor;
        if (o->profile != YASL_PRIVATE_GL_ANY) {
            attrs[n++] = EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR;
            attrs[n++] = o->profile == YASL_PRIVATE_GL_CORE
                ? EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR
                : EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT_KHR;
        }
        EGLint flags = (o->debug ? EGL_CONTEXT_OPENGL_DEBUG_BIT_KHR : 0) |
            (o->forward_compat ? EGL_CONTEXT_OPENGL_FORWARD_COMPATIBLE_BIT_KHR : 0);
        if (flags) {
            attrs[n++] = EGL_CONTEXT_FLAGS_KHR;
            attrs[n++] = flags;
        }
    }
    attrs[n] = EGL_NONE;
    return egl_sym.eglCreateContext(d->display, config, share, attrs);
}

EGLSurface yasl_linux_egl_create_window_surface(const struct yasl_linux_egl_display *d,
                                                EGLConfig config,
                                                const struct yasl_private_gl_options *o,
                                                void *native_window)
{
    if (!d || !d->initialized || d->display == EGL_NO_DISPLAY || !config || !native_window)
        return EGL_NO_SURFACE;
    if (!__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE))
        return EGL_NO_SURFACE;

    bool srgb = o && o->srgb;
#ifdef EGL_GL_COLORSPACE_KHR
    bool has_colorspace = yasl_linux_egl_has_extension(d, "EGL_KHR_gl_colorspace");
    if (srgb && egl_sym.eglQueryString && !has_colorspace) {
        errno = ENOTSUP;
        return EGL_NO_SURFACE;
    }
    if (has_colorspace) {
        EGLint attrs[3] = {
            EGL_GL_COLORSPACE_KHR,
            srgb ? EGL_GL_COLORSPACE_SRGB_KHR : EGL_GL_COLORSPACE_LINEAR_KHR,
            EGL_NONE,
        };
        EGLSurface surf = egl_sym.eglCreateWindowSurface(
            d->display, config, (EGLNativeWindowType)(uintptr_t)native_window, attrs);
        if (surf == EGL_NO_SURFACE && srgb) {
            /* Fall back to linear when a driver advertises the extension but rejects sRGB. */
            attrs[1] = EGL_GL_COLORSPACE_LINEAR_KHR;
            surf = egl_sym.eglCreateWindowSurface(
                d->display, config, (EGLNativeWindowType)(uintptr_t)native_window, attrs);
        }
        return surf;
    }
#else
    if (srgb) {
        errno = ENOTSUP;
        return EGL_NO_SURFACE;
    }
#endif
    return egl_sym.eglCreateWindowSurface(
        d->display, config, (EGLNativeWindowType)(uintptr_t)native_window, NULL);
}

bool yasl_linux_egl_make_current(const struct yasl_linux_egl_display *d,
                                 EGLSurface surf, EGLContext ctx,
                                 const struct yasl_private_gl_options *o)
{
    if (surf == EGL_NO_SURFACE && ctx == EGL_NO_CONTEXT) {
        if (!d || !d->initialized || d->display == EGL_NO_DISPLAY ||
            !__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE))
            return true;
        /* Detach across both client APIs because OpenGL and OpenGL ES track current context separately. */
        static const EGLenum apis[] = { EGL_OPENGL_API, EGL_OPENGL_ES_API };
        for (size_t i = 0; i < sizeof(apis) / sizeof(apis[0]); i++) {
            if (egl_sym.eglBindAPI(apis[i]) != EGL_TRUE)
                continue;
            if (egl_sym.eglGetCurrentContext() == EGL_NO_CONTEXT)
                continue;
            if (egl_sym.eglMakeCurrent(d->display, EGL_NO_SURFACE, EGL_NO_SURFACE,
                                       EGL_NO_CONTEXT) != EGL_TRUE) {
                errno = egl_failure_errno();
                return false;
            }
        }
        return true;
    }

    if (!d || !d->initialized || d->display == EGL_NO_DISPLAY ||
        !__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE)) {
        errno = ENOTCONN;
        return false;
    }
    if (surf == EGL_NO_SURFACE || ctx == EGL_NO_CONTEXT || !o) {
        errno = EINVAL;
        return false;
    }
    if (egl_sym.eglBindAPI(yasl_linux_egl_api(o)) != EGL_TRUE) {
        errno = egl_failure_errno();
        return false;
    }
    if (egl_sym.eglMakeCurrent(d->display, surf, surf, ctx) != EGL_TRUE) {
        errno = egl_failure_errno();
        return false;
    }
    return true;
}

void yasl_linux_egl_destroy_surface_context(const struct yasl_linux_egl_display *d,
                                            EGLSurface *surf, EGLContext *ctx,
                                            const struct yasl_private_gl_options *o)
{
    bool ready = d && d->initialized && d->display != EGL_NO_DISPLAY &&
                 __atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE);
    if (ctx && *ctx != EGL_NO_CONTEXT) {
        if (ready) {
            if (o) {
                if (egl_sym.eglBindAPI(yasl_linux_egl_api(o)) == EGL_TRUE &&
                    egl_sym.eglGetCurrentContext() == *ctx) {
                    egl_sym.eglMakeCurrent(d->display, EGL_NO_SURFACE, EGL_NO_SURFACE,
                                           EGL_NO_CONTEXT);
                }
            } else {
                static const EGLenum apis[] = { EGL_OPENGL_API, EGL_OPENGL_ES_API };
                for (size_t i = 0; i < sizeof(apis) / sizeof(apis[0]); i++) {
                    if (egl_sym.eglBindAPI(apis[i]) == EGL_TRUE &&
                        egl_sym.eglGetCurrentContext() == *ctx) {
                        egl_sym.eglMakeCurrent(d->display, EGL_NO_SURFACE, EGL_NO_SURFACE,
                                               EGL_NO_CONTEXT);
                        break;
                    }
                }
            }
            egl_sym.eglDestroyContext(d->display, *ctx);
        }
        *ctx = EGL_NO_CONTEXT;
    }
    if (surf && *surf != EGL_NO_SURFACE) {
        if (ready)
            egl_sym.eglDestroySurface(d->display, *surf);
        *surf = EGL_NO_SURFACE;
    }
}

bool yasl_linux_egl_swap_interval(const struct yasl_linux_egl_display *d, int interval)
{
    if (!d || !d->initialized || d->display == EGL_NO_DISPLAY ||
        !__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE))
        return false;
    if (egl_sym.eglSwapInterval(d->display, interval) != EGL_TRUE) {
        errno = egl_failure_errno();
        return false;
    }
    return true;
}

bool yasl_linux_egl_swap_buffers(const struct yasl_linux_egl_display *d, EGLSurface surf)
{
    if (!d || !d->initialized || d->display == EGL_NO_DISPLAY ||
        surf == EGL_NO_SURFACE || !__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE)) {
        errno = ENOTCONN;
        return false;
    }
    if (egl_sym.eglSwapBuffers(d->display, surf) != EGL_TRUE) {
        errno = egl_failure_errno();
        return false;
    }
    return true;
}

yasl_private_gl_proc yasl_linux_egl_get_proc_address(const char *name)
{
    if (!name || !__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE) ||
        !egl_sym.eglGetProcAddress)
        return NULL;
    return (yasl_private_gl_proc)egl_sym.eglGetProcAddress(name);
}

bool yasl_linux_egl_is_current_surface(EGLSurface surf)
{
    if (surf == EGL_NO_SURFACE || !__atomic_load_n(&egl_sym.ready, __ATOMIC_ACQUIRE) ||
        !egl_sym.eglGetCurrentSurface)
        return false;
    return egl_sym.eglGetCurrentSurface(EGL_DRAW) == surf;
}

#if defined(YASL_HAS_WAYLAND_EGL) && YASL_HAS_WAYLAND_EGL

static struct {
    bool ready;
    __typeof__(wl_egl_window_create) *wl_egl_window_create;
    __typeof__(wl_egl_window_destroy) *wl_egl_window_destroy;
    __typeof__(wl_egl_window_resize) *wl_egl_window_resize;
} wl_egl_sym;

static pthread_mutex_t wl_egl_load_mutex = PTHREAD_MUTEX_INITIALIZER;

bool yasl_linux_wl_egl_load(void)
{
    if (!yasl_linux_egl_load())
        return false;
    if (__atomic_load_n(&wl_egl_sym.ready, __ATOMIC_ACQUIRE))
        return true;
    pthread_mutex_lock(&wl_egl_load_mutex);
    if (wl_egl_sym.ready) {
        pthread_mutex_unlock(&wl_egl_load_mutex);
        return true;
    }
#define WL_EGL_ENTRY(sym) { #sym, offsetof(__typeof__(wl_egl_sym), sym) }
    static const struct linux_dl_entry entries[] = {
        WL_EGL_ENTRY(wl_egl_window_create),
        WL_EGL_ENTRY(wl_egl_window_destroy),
        WL_EGL_ENTRY(wl_egl_window_resize),
    };
#undef WL_EGL_ENTRY
    void *handle = NULL;
    bool ok = linux_dl_load_table("libwayland-egl.so.1", &handle, &wl_egl_sym,
                                  entries, sizeof(entries) / sizeof(entries[0]));
    if (!ok)
        memset(&wl_egl_sym, 0, sizeof(wl_egl_sym));
    else
        __atomic_store_n(&wl_egl_sym.ready, true, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&wl_egl_load_mutex);
    return ok;
}

struct wl_egl_window *yasl_linux_wl_egl_window_create(struct wl_surface *surface,
                                                      int width, int height)
{
    if (!surface || !__atomic_load_n(&wl_egl_sym.ready, __ATOMIC_ACQUIRE))
        return NULL;
    return wl_egl_sym.wl_egl_window_create(surface, width, height);
}

void yasl_linux_wl_egl_window_destroy(struct wl_egl_window *window)
{
    if (window && __atomic_load_n(&wl_egl_sym.ready, __ATOMIC_ACQUIRE))
        wl_egl_sym.wl_egl_window_destroy(window);
}

void yasl_linux_wl_egl_window_resize(struct wl_egl_window *window,
                                     int width, int height, int dx, int dy)
{
    if (window && __atomic_load_n(&wl_egl_sym.ready, __ATOMIC_ACQUIRE))
        wl_egl_sym.wl_egl_window_resize(window, width, height, dx, dy);
}

#endif /* YASL_HAS_WAYLAND_EGL */

#else
typedef int yasl_linux_egl_unused;
#endif /* YASL_HAS_EGL */
