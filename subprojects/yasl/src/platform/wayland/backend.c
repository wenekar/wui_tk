#include "platform/wayland/internal.h"
#include "platform/freedesktop/dbus.h"
#include <errno.h>
#include <stddef.h>

static struct yasl_private_display *impl_display_open(struct yasl_loop *loop, const struct yasl_private_display_spec *spec)
{
    struct wayland_display *result = wayland_display_open(loop, spec);
    return result ? &result->base : NULL;
}

static void impl_display_close(struct yasl_private_display *d)
{
    wayland_display_close((struct wayland_display *)d);
}

static uint32_t impl_display_caps(const struct yasl_private_display *d)
{
    return wayland_display_caps((const struct wayland_display *)d);
}

static bool impl_display_prepare(struct yasl_private_display *d)
{
    return wayland_display_prepare((struct wayland_display *)d);
}

static void impl_display_check(struct yasl_private_display *d)
{
    wayland_display_check((struct wayland_display *)d);
}

static bool impl_surface_frame_in_flight(const struct yasl_surface *s)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    bool gl = w->base.presenter == YASL_PRIVATE_PRESENTER_GL;
    if (gl) pthread_mutex_lock(&w->conn->native_mutex);
    bool in_flight = w->frame_cb != NULL;
    if (gl) pthread_mutex_unlock(&w->conn->native_mutex);
    return in_flight;
}

static int impl_display_double_click_ms(const struct yasl_private_display *d)
{
    /* Wayland has no protocol for it; desktops publish it as a setting. */
    (void)d;
    return portal_double_click_ms();
}

static bool impl_display_copy_text(struct yasl_private_display *d, enum yasl_private_selection sel,
                                   const char *text)
{
    bool ok = wayland_display_copy_text((struct wayland_display *)d, sel, text);
    if (!ok && errno == 0) errno = ENOTSUP;
    return ok;
}

static bool impl_display_request_paste(struct yasl_private_display *d, enum yasl_private_selection sel,
                                       struct yasl_surface *target, uint64_t request_id)
{
    bool ok = wayland_display_request_paste((struct wayland_display *)d, sel,
            (struct wayland_surface *)target, request_id);
    if (!ok && errno == 0) errno = ENOTSUP;
    return ok;
}

static bool impl_display_drag_start(struct yasl_private_display *d, struct yasl_surface *origin, const struct yasl_private_drag_image *image, const struct yasl_private_drag_listener *l, void *ud)
{
    return wayland_display_drag_start((struct wayland_display *)d, (struct wayland_surface *)origin, image, l, ud);
}

static void impl_display_drag_cancel(struct yasl_private_display *d)
{
    wayland_display_drag_cancel((struct wayland_display *)d);
}

static struct yasl_surface *impl_surface_create_toplevel(struct yasl_private_display *d,
        const struct yasl_private_window_spec *spec, void *graphics_device)
{
    struct wayland_surface *result = wayland_surface_create_toplevel((struct wayland_display *)d, spec, graphics_device);
    return result ? &result->base : NULL;
}

static bool impl_surface_update_text_input(struct yasl_surface *s)
{
    return wayland_surface_update_text_input((struct wayland_surface *)s);
}

#if YASL_HAS_WAYLAND_EGL
bool wayland_egl_ensure(struct wayland_display *d)
{
    if (!d || !yasl_linux_wl_egl_load())
        return false;
    EGLenum platform = 0;
#ifdef EGL_PLATFORM_WAYLAND_KHR
    platform = EGL_PLATFORM_WAYLAND_KHR;
#elif defined(EGL_PLATFORM_WAYLAND_EXT)
    platform = EGL_PLATFORM_WAYLAND_EXT;
#endif
    pthread_mutex_lock(&d->native_mutex);
    bool ok = yasl_linux_egl_display_open(&d->egl, platform, d->wl);
    pthread_mutex_unlock(&d->native_mutex);
    return ok;
}

void wayland_egl_display_release(struct wayland_display *d)
{
    pthread_mutex_lock(&d->native_mutex);
    yasl_linux_egl_display_close(&d->egl);
    pthread_mutex_unlock(&d->native_mutex);
}

void wayland_egl_surface_release(struct wayland_surface *w)
{
    struct wayland_display *c = w->conn;
    yasl_linux_egl_destroy_surface_context(c ? &c->egl : NULL,
                                           &w->egl_surface, &w->egl_context,
                                           &w->gl_options);
    if (w->egl_window) {
        yasl_linux_wl_egl_window_destroy(w->egl_window);
        w->egl_window = NULL;
    }
    w->egl_config = 0;
    w->gl_built = false;
}

void wayland_egl_window_resize(struct wayland_surface *w, int width, int height)
{
    if (w->egl_window)
        yasl_linux_wl_egl_window_resize(w->egl_window, width, height, 0, 0);
}

bool surface_build_gl(struct wayland_surface *w)
{
    struct wayland_display *d = w->conn;
    const struct yasl_private_gl_options *o = &w->gl_options;
    EGLContext share_context = EGL_NO_CONTEXT;
    if (w->gl_share) {
        if (!w->gl_share->gl_built && !surface_build_gl(w->gl_share))
            return false;
        share_context = w->gl_share->egl_context;
    }
    if (!yasl_linux_egl_choose_config(&d->egl, o, &w->egl_config, NULL))
        return false;
    w->egl_window = yasl_linux_wl_egl_window_create(w->surface, w->width, w->height);
    if (!w->egl_window)
        goto err;
    w->egl_context = yasl_linux_egl_create_context(&d->egl, w->egl_config, o, share_context);
    if (w->egl_context == EGL_NO_CONTEXT)
        goto err;
    w->egl_surface = yasl_linux_egl_create_window_surface(&d->egl, w->egl_config, o, w->egl_window);
    if (w->egl_surface == EGL_NO_SURFACE)
        goto err;
    w->gl_built = true;
    return true;

err:
    wayland_egl_surface_release(w);
    return false;
}

static struct yasl_surface *impl_surface_create_gl(struct yasl_private_display *display,
        const struct yasl_private_window_spec *spec, const int *attributes, struct yasl_surface *share)
{
    struct wayland_display *d = (struct wayland_display *)display;
    struct yasl_private_gl_options o;
    if (!spec || !d || !yasl_private_gl_parse_options(attributes, &o)) {
        errno = EINVAL;
        return NULL;
    }
    if (!wayland_egl_ensure(d)) {
        errno = ENOTSUP;
        return NULL;
    }
    if (share && (share->display != display || !((struct wayland_surface *)share)->egl_context)) {
        errno = EINVAL;
        return NULL;
    }
    struct yasl_private_window_spec gl_spec = *spec;
    gl_spec.external_gpu = true;
    gl_spec.flags &= ~YASL_PRIVATE_SURFACE_CPU;
    struct wayland_surface *w = wayland_surface_create_toplevel(d, &gl_spec, NULL);
    if (!w) return NULL;
    w->gl_options = o;
    w->gl_share = (struct wayland_surface *)share;
    if (!surface_build_gl(w)) {
        wayland_surface_destroy(w);
        return NULL;
    }
    w->base.presenter = YASL_PRIVATE_PRESENTER_GL;
    return &w->base;
}

static bool gl_make_current_locked(struct yasl_private_display *display, struct yasl_surface *surface)
{
    struct wayland_display *d = (struct wayland_display *)display;
    struct wayland_surface *w = (struct wayland_surface *)surface;
    if (!d) {
        errno = EINVAL;
        return false;
    }
    if (!w)
        return yasl_linux_egl_make_current(&d->egl, EGL_NO_SURFACE, EGL_NO_CONTEXT, NULL);
    if (w->conn != d || w->base.presenter != YASL_PRIVATE_PRESENTER_GL) {
        errno = EINVAL;
        return false;
    }
    /* A window whose rebuild failed or whose display lacks EGL binds nothing. */
    if (!d->egl.initialized || !w->gl_built || !w->egl_context || !w->egl_surface) {
        errno = ENOTCONN;
        return false;
    }
    return yasl_linux_egl_make_current(&d->egl, w->egl_surface, w->egl_context, &w->gl_options);
}

static bool impl_gl_make_current(struct yasl_private_display *display, struct yasl_surface *surface)
{
    struct wayland_display *d = (struct wayland_display *)display;
    if (!d) { errno = EINVAL; return false; }
    pthread_mutex_lock(&d->native_mutex);
    bool result = gl_make_current_locked(display, surface);
    pthread_mutex_unlock(&d->native_mutex);
    return result;
}

static yasl_private_gl_proc impl_gl_get_proc_address(struct yasl_private_display *display, const char *name)
{
    struct wayland_display *d = (struct wayland_display *)display;
    if (!name || !d)
        return NULL;
    pthread_mutex_lock(&d->native_mutex);
    bool ready = d->egl.initialized;
    pthread_mutex_unlock(&d->native_mutex);
    if (!ready)
        return NULL;
    return yasl_linux_egl_get_proc_address(name);
}

static bool impl_gl_swap_interval(struct yasl_private_display *display, struct yasl_surface *surface, int interval)
{
    struct wayland_display *d = (struct wayland_display *)display;
    struct wayland_surface *w = (struct wayland_surface *)surface;
    if (!d || !w || w->conn != d || w->base.presenter != YASL_PRIVATE_PRESENTER_GL)
        return false;
    pthread_mutex_lock(&d->native_mutex);
    bool result = gl_make_current_locked(display, surface) &&
        yasl_linux_egl_swap_interval(&d->egl, interval);
    pthread_mutex_unlock(&d->native_mutex);
    return result;
}

static bool impl_gl_swap_buffers(struct yasl_private_display *display, struct yasl_surface *surface)
{
    struct wayland_display *d = (struct wayland_display *)display;
    struct wayland_surface *w = (struct wayland_surface *)surface;
    if (!d || !w || w->conn != d ||
        w->base.presenter != YASL_PRIVATE_PRESENTER_GL)
        return false;
    pthread_mutex_lock(&d->native_mutex);
    if (w->closed || !w->configured || !gl_make_current_locked(display, surface)) {
        pthread_mutex_unlock(&d->native_mutex);
        return false;
    }
    struct wl_callback *previous_frame = w->frame_cb;
    struct latency_feedback *previous_feedback = w->latency_feedbacks;
    if (!wayland_surface_arm_frame(w)) {
        pthread_mutex_unlock(&d->native_mutex);
        errno = ENOMEM;
        return false;
    }
    surface_request_presentation_feedback(w);
    bool swapped = yasl_linux_egl_swap_buffers(&d->egl, w->egl_surface);
    int error = swapped ? 0 : errno;
    if (!swapped) {
        if (!previous_frame && w->frame_cb) {
            wl_callback_destroy(w->frame_cb);
            w->frame_cb = NULL;
        }
        surface_feedback_rollback(w, previous_feedback);
    }
    pthread_mutex_unlock(&d->native_mutex);
    if (d->loop) yasl_private_loop_kick(d->loop);
    if (!swapped) errno = error;
    return swapped;
}
#endif

static struct yasl_surface *impl_surface_create_popup(struct yasl_surface *parent, const struct yasl_private_popup_spec *spec)
{
    struct wayland_surface *result = wayland_surface_create_popup((struct wayland_surface *)parent, spec);
    return result ? &result->base : NULL;
}

static bool impl_surface_popup_reposition(struct yasl_surface *popup, const struct yasl_private_popup_spec *spec)
{
    return wayland_surface_popup_reposition((struct wayland_surface *)popup, spec);
}

static void impl_surface_destroy(struct yasl_surface *s)
{
    wayland_surface_destroy((struct wayland_surface *)s);
}

static struct input_queue *impl_surface_input_queue(struct yasl_surface *s)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    return w ? &w->input : NULL;
}

/* xdg-shell limits are logical and a zero axis means no limit. A resizable
 * window keeps the compositor floor, and a fixed-size window pins its logical size. */
static void apply_size_limits(struct wayland_surface *w)
{
    if (!w->toplevel || w->conn->lost) return;
    int32_t min_x = YASL_PRIVATE_MIN_LOGICAL_PX, min_y = YASL_PRIVATE_MIN_LOGICAL_PX;
    int32_t max_x = 0, max_y = 0;
    if (w->base.creation_flags & YASL_PRIVATE_SURFACE_FIXED_SIZE) {
        int32_t logical_w = w->floating_width > 0 ? w->floating_width : w->logical_width;
        int32_t logical_h = w->floating_height > 0 ? w->floating_height : w->logical_height;
        if (logical_w > 0 && logical_h > 0) {
            min_x = max_x = logical_w;
            min_y = max_y = logical_h;
        }
    }
    xdg_toplevel_set_min_size(w->toplevel, min_x, min_y);
    xdg_toplevel_set_max_size(w->toplevel, max_x, max_y);
}

static bool impl_surface_set_size(struct yasl_surface *s, struct yasl_private_vector2i size)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || w->closed || w->destroyed || (!w->toplevel && !w->conn->lost) ||
        size.x <= 0 || size.y <= 0) {
        errno = EINVAL;
        return false;
    }
    /* Floating windows choose their own size; constrained states keep it for later. */
    w->floating_width = size.x;
    w->floating_height = size.y;
    /* A fixed-size window is pinned at its size, so the compositor must not stretch it. */
    apply_size_limits(w);
    if (w->conn->lost ||
        (w->base.state & (YASL_PRIVATE_STATE_MAXIMIZED | YASL_PRIVATE_STATE_FULLSCREEN | YASL_PRIVATE_STATE_TILED)))
        return true;
    w->req_width = w->req_height = 0;
    w->size_pending = true;
    if (w->base.presenter != YASL_PRIVATE_PRESENTER_CPU && w->configured && apply_pending_geometry(w) < 0) {
        errno = EIO;
        return false;
    }
    wayland_surface_schedule_redraw(w);
    return true;
}

static bool impl_surface_set_fullscreen(struct yasl_surface *s, bool enabled)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || w->closed || w->destroyed || !w->toplevel) {
        errno = EINVAL;
        return false;
    }
    if (enabled) xdg_toplevel_set_fullscreen(w->toplevel, NULL);
    else xdg_toplevel_unset_fullscreen(w->toplevel);
    return true;
}

static bool impl_surface_set_maximized(struct yasl_surface *s, bool enabled)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || w->closed || w->destroyed || !w->toplevel) {
        errno = EINVAL;
        return false;
    }
    if (enabled) xdg_toplevel_set_maximized(w->toplevel);
    else xdg_toplevel_unset_maximized(w->toplevel);
    return true;
}

static bool impl_surface_minimize(struct yasl_surface *s){
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || w->closed || w->destroyed || !w->toplevel) {
        errno = EINVAL;
        return false;
    }
    xdg_toplevel_set_minimized(w->toplevel);
    return true;
}

static void impl_surface_set_title(struct yasl_surface *s, const char *title)
{
    wayland_surface_set_title((struct wayland_surface *)s, title);
}

static void impl_surface_schedule_redraw(struct yasl_surface *s)
{
    wayland_surface_schedule_redraw((struct wayland_surface *)s);
}

static bool impl_surface_cpu_acquire(struct yasl_surface *s, struct yasl_private_framebuffer *out)
{
    return wayland_surface_cpu_acquire((struct wayland_surface *)s, out);
}

static bool impl_surface_cpu_commit(struct yasl_surface *s, const struct yasl_private_framebuffer *fb, const struct yasl_private_damage_list *damage)
{
    return wayland_surface_cpu_commit((struct wayland_surface *)s, fb, damage);
}

static void impl_surface_cpu_discard(struct yasl_surface *s)
{
    wayland_surface_cpu_discard((struct wayland_surface *)s);
}

static struct yasl_private_geometry impl_surface_geometry(const struct yasl_surface *s)
{
    return wayland_surface_geometry((const struct wayland_surface *)s);
}

static struct yasl_private_timing impl_surface_timing(const struct yasl_surface *s)
{
    return wayland_surface_timing((const struct wayland_surface *)s);
}

static void impl_surface_set_cursor(struct yasl_surface *s, enum yasl_private_cursor cursor)
{
    wayland_surface_set_cursor((struct wayland_surface *)s, cursor);
}

static bool impl_surface_set_pointer_mode(struct yasl_surface *s, enum yasl_private_pointer_mode mode)
{
    return wayland_surface_set_pointer_mode((struct wayland_surface *)s, mode);
}

static void impl_surface_set_background_color(struct yasl_surface *s, uint32_t bg)
{
    wayland_surface_set_background_color((struct wayland_surface *)s, bg);
}

static const char *impl_surface_ime_preedit(const struct yasl_surface *s)
{
    const struct wayland_surface *w = (const struct wayland_surface *)s;
    return w ? w->ime_shown : NULL;
}

static bool impl_surface_ime_preedit_cursor(const struct yasl_surface *s, int *begin, int *end)
{
    return wayland_surface_ime_preedit_cursor((const struct wayland_surface *)s, begin, end);
}

static void impl_surface_set_ime_caret(struct yasl_surface *s, struct yasl_private_rect2i caret)
{
    wayland_surface_set_ime_caret((struct wayland_surface *)s, caret);
}

static bool impl_surface_drag_carry(struct yasl_surface *s, struct yasl_private_vector2i offset)
{
    return wayland_surface_drag_carry((struct wayland_surface *)s, offset);
}

static bool impl_surface_place_under_pointer(struct yasl_surface *s, struct yasl_private_vector2i at)
{
    return wayland_surface_place_under_pointer((struct wayland_surface *)s, at);
}

static bool impl_surface_read_pixels(struct yasl_surface *s, uint32_t *out, size_t cap,
                                     struct yasl_private_vector2i *size)
{
    return wayland_surface_read_pixels((struct wayland_surface *)s, out, cap, size);
}

static void *impl_display_get_native_handle(struct yasl_private_display *d)
{
    struct wayland_display *w = (struct wayland_display *)d;
    return w ? w->wl : NULL;
}

static void *impl_surface_get_native_handle(struct yasl_surface *s)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    return w ? w->surface : NULL;
}

const struct yasl_backend_ops yasl_wayland_backend = {
#if YASL_HAS_WAYLAND_EGL
    .surface_create_gl = impl_surface_create_gl,
    .gl_make_current = impl_gl_make_current,
    .gl_get_proc_address = impl_gl_get_proc_address,
    .gl_swap_interval = impl_gl_swap_interval,
    .gl_swap_buffers = impl_gl_swap_buffers,
#endif
    .surface_update_text_input = impl_surface_update_text_input,
    .type = YASL_PRIVATE_BACKEND_WAYLAND,
    .display_open = impl_display_open,
    .display_close = impl_display_close,
    .display_caps = impl_display_caps,
    .display_prepare = impl_display_prepare,
    .display_check = impl_display_check,
    .surface_frame_in_flight = impl_surface_frame_in_flight,
    .display_double_click_ms = impl_display_double_click_ms,
    .display_copy_text = impl_display_copy_text,
    .display_request_paste = impl_display_request_paste,
    .display_drag_start = impl_display_drag_start,
    .display_drag_cancel = impl_display_drag_cancel,
    .surface_create_toplevel = impl_surface_create_toplevel,
    .surface_create_popup = impl_surface_create_popup,
    .surface_popup_reposition = impl_surface_popup_reposition,
    .surface_destroy = impl_surface_destroy,
    .surface_input_queue = impl_surface_input_queue,
    .surface_set_size = impl_surface_set_size,
    .surface_set_fullscreen = impl_surface_set_fullscreen,
    .surface_set_maximized = impl_surface_set_maximized,
    .surface_minimize = impl_surface_minimize,
    .surface_set_title = impl_surface_set_title,
    .surface_schedule_redraw = impl_surface_schedule_redraw,
    .surface_cpu_acquire = impl_surface_cpu_acquire,
    .surface_cpu_commit = impl_surface_cpu_commit,
    .surface_cpu_discard = impl_surface_cpu_discard,
    .surface_set_pointer_mode = impl_surface_set_pointer_mode,
    .surface_geometry = impl_surface_geometry,
    .surface_timing = impl_surface_timing,
    .surface_set_cursor = impl_surface_set_cursor,
    .surface_set_background_color = impl_surface_set_background_color,
    .surface_ime_preedit = impl_surface_ime_preedit,
    .surface_ime_preedit_cursor = impl_surface_ime_preedit_cursor,
    .surface_set_ime_caret = impl_surface_set_ime_caret,
    .surface_drag_carry = impl_surface_drag_carry,
    .surface_place_under_pointer = impl_surface_place_under_pointer,
    .surface_read_pixels = impl_surface_read_pixels,
    .display_get_native_handle = impl_display_get_native_handle,
    .surface_get_native_handle = impl_surface_get_native_handle,
    .display_monitors = conn_display_monitors,
};
