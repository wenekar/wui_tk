#include "internal.h"
#include "common/utf8.h"
#include <assert.h>
#include <errno.h>

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial)
{ (void)data; xdg_wm_base_pong(wm_base, serial); }

const struct xdg_wm_base_listener wm_base_listener = { .ping = wm_base_ping };

static void set_state(struct wayland_surface *w, uint32_t state)
{
    if (state == w->base.state) return;
    w->base.state = state;
    yasl_private_surface_notify_state(&w->base, state);
}

/* A compositor sends no frame callbacks for a hidden surface. The probe treats a window as
 * hidden when a callback stays away for PROBE_TIMEOUT_NS, and starts at most once in
 * PROBE_INTERVAL_NS, so an animation does not wake the loop at each frame. */
#define PROBE_TIMEOUT_NS UINT64_C(500000000)
#define PROBE_INTERVAL_NS UINT64_C(250000000)

static void probe_set_hidden(struct wayland_surface *w, bool hidden)
{
    w->probe_hidden = hidden;
    set_state(w, hidden ? w->base.state | YASL_PRIVATE_STATE_SUSPENDED
                        : w->base.state & ~(uint32_t)YASL_PRIVATE_STATE_SUSPENDED);
}

static void probe_done(void *data, struct wl_callback *cb, uint32_t ms)
{
    (void)ms;
    struct wayland_surface *w = data;
    wl_callback_destroy(cb);
    w->probe_cb = NULL;
    w->probe_done_ns = yasl_private_loop_now_ns();
    if (w->probe_timer) yasl_private_surface_del_timer(&w->base, w->probe_timer);
    w->probe_timer = 0;
    if (w->probe_hidden) probe_set_hidden(w, false);
}

static const struct wl_callback_listener probe_listener = { .done = probe_done };

static uint64_t probe_timeout(void *ud, yasl_private_timer_id id, uint64_t interval_ns)
{
    (void)id; (void)interval_ns;
    struct wayland_surface *w = ud;
    w->probe_timer = 0;
    if (w->probe_cb && !w->closed) probe_set_hidden(w, true);
    return 0;
}

/* Mesa waits inside the next present for a frame callback when the compositor
 * lacks wp_fifo_v1. Request our own callback on the same commit so the owner
 * thread can process other events while this surface is hidden. */
void wayland_surface_prepare_fifo(struct yasl_surface *s)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w->conn->fifo_mgr) (void)wayland_surface_arm_frame(w);
}

/* xdg-shell.xml (xdg_toplevel.state.suspended): version 6 reports hidden windows itself.
 * wayland.xml (wl_surface.frame): the callback applies to the next commit, which the next
 * successful present makes. The timer starts only then, because a window that presents
 * nothing more would otherwise wait for a callback that no commit carries. */
void wayland_surface_note_present(struct yasl_surface *s)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (w->frame_cb) atomic_store(&w->frame_in_flight, true);
    if (!w->toplevel || !w->configured || w->closed || w->probe_hidden || w->probe_timer ||
        xdg_toplevel_get_version(w->toplevel) >= XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION)
        return;
    if (w->probe_cb) {
        w->probe_timer = yasl_private_surface_add_timer(s, PROBE_TIMEOUT_NS, probe_timeout, w);
        return;
    }
    if (w->probe_done_ns && yasl_private_loop_now_ns() - w->probe_done_ns < PROBE_INTERVAL_NS)
        return;
    if ((w->probe_cb = wl_surface_frame(w->surface)))
        wl_callback_add_listener(w->probe_cb, &probe_listener, w);
}

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel,
        int32_t width, int32_t height, struct wl_array *states)
{
    (void)toplevel;
    struct wayland_surface *w = data;
    uint32_t state = w->base.state & ~(YASL_PRIVATE_STATE_FULLSCREEN | YASL_PRIVATE_STATE_MAXIMIZED |
            YASL_PRIVATE_STATE_ACTIVATED | YASL_PRIVATE_STATE_SUSPENDED | YASL_PRIVATE_STATE_TILED);
    uint32_t *s;
    wl_array_for_each(s, states) {
        switch (*s) {
        case XDG_TOPLEVEL_STATE_FULLSCREEN: state |= YASL_PRIVATE_STATE_FULLSCREEN; break;
        case XDG_TOPLEVEL_STATE_MAXIMIZED: state |= YASL_PRIVATE_STATE_MAXIMIZED; break;
        case XDG_TOPLEVEL_STATE_ACTIVATED: state |= YASL_PRIVATE_STATE_ACTIVATED; break;
        case XDG_TOPLEVEL_STATE_SUSPENDED: state |= YASL_PRIVATE_STATE_SUSPENDED; break;
        case XDG_TOPLEVEL_STATE_TILED_LEFT: case XDG_TOPLEVEL_STATE_TILED_RIGHT:
        case XDG_TOPLEVEL_STATE_TILED_TOP: case XDG_TOPLEVEL_STATE_TILED_BOTTOM:
            state |= YASL_PRIVATE_STATE_TILED; break;
        default: break;
        }
    }
    if (w->probe_hidden) state |= YASL_PRIVATE_STATE_SUSPENDED;
    w->req_width = width; w->req_height = height;
    set_state(w, state);
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel)
{ (void)toplevel; struct wayland_surface *w = data; if (w && !w->closed) yasl_private_surface_notify_close(&w->base); }

static void toplevel_configure_bounds(void *data, struct xdg_toplevel *toplevel,
        int32_t width, int32_t height)
{
    (void)toplevel;
    struct wayland_surface *w = data;
    w->bound_width = width; w->bound_height = height;
    if ((width > 0 && w->logical_width > width) || (height > 0 && w->logical_height > height)) {
        w->size_pending = true;
        wayland_surface_schedule_redraw(&w->base);
    }
}

static void toplevel_wm_capabilities(void *data, struct xdg_toplevel *toplevel, struct wl_array *caps)
{ (void)data; (void)toplevel; (void)caps; }

static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = toplevel_configure, .close = toplevel_close,
    .configure_bounds = toplevel_configure_bounds, .wm_capabilities = toplevel_wm_capabilities,
};

static void xdg_surface_configure(void *data, struct xdg_surface *xdg_surface, uint32_t serial)
{
    struct wayland_surface *w = data;
    bool first_configure = !w->configured;
    if (w->popup_repositioned) { w->popup_repositioned = false; w->popup_spec_ready = true; }
    /* xdg-shell.xml (xdg_surface.ack_configure): CPU surfaces defer geometry and
     * acknowledgement until buffer commit; GL surfaces defer acknowledgement until
     * swap in surface_apply_configure; native Vulkan surfaces acknowledge immediately. */
    if (w->base.presenter != YASL_PRIVATE_PRESENTER_CPU) {
        if (surface_apply_configure(w, xdg_surface, serial) < 0) { surface_fail(w); return; }
        /* surface_apply_configure notifies GL surfaces on initial configure, resize, or
         * rescale; native presenters only require an initial redraw notification. */
        if (w->base.presenter == YASL_PRIVATE_PRESENTER_NONE && first_configure)
            wayland_surface_schedule_redraw(&w->base);
        return;
    }
    w->pending_serial = serial;
    w->has_pending_serial = w->size_pending = w->configured = true;
    /* Schedule a redraw on initial configure or popup reposition; subsequent resizes
     * and scale changes set refresh_owed through apply_pending_geometry, avoiding
     * spurious REFRESH events on state-only configures such as activation. */
    if (first_configure || w->popup_spec_ready)
        wayland_surface_schedule_redraw(&w->base);
    else if (w->conn)
        yasl_private_loop_wake(w->conn->loop);
}

const struct xdg_surface_listener shell_surface_listener = { .configure = xdg_surface_configure };

static void toplevel_decoration_configure(void *data,
        struct zxdg_toplevel_decoration_v1 *decor, uint32_t mode)
{
    (void)decor;
    struct wayland_surface *w = data;
    uint32_t state = w->base.state;
    if (mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE) state &= ~YASL_PRIVATE_STATE_CSD;
    else state |= YASL_PRIVATE_STATE_CSD;
    set_state(w, state);
}

static const struct zxdg_toplevel_decoration_v1_listener toplevel_decoration_listener = {
    .configure = toplevel_decoration_configure,
};

int surface_locks_init(struct wayland_surface *w)
{
    int err = pthread_mutex_init(&w->gl_swap_mutex, NULL);
    if (err) return err;
    if ((err = pthread_mutex_init(&w->gl_state_mutex, NULL))) goto swap;
    if ((err = surface_feedback_init(w))) goto state;
    return 0;
state:
    pthread_mutex_destroy(&w->gl_state_mutex);
swap:
    pthread_mutex_destroy(&w->gl_swap_mutex);
    return err;
}

void surface_locks_fini(struct wayland_surface *w)
{
    surface_feedback_fini(w);
    pthread_mutex_destroy(&w->gl_state_mutex);
    pthread_mutex_destroy(&w->gl_swap_mutex);
}

void surface_fail(struct wayland_surface *w)
{
    bool gl = w->base.presenter == YASL_PRIVATE_PRESENTER_GL;
    if (gl) pthread_mutex_lock(&w->gl_state_mutex);
    bool notify = !w->closed;
    w->closed = true;
    if (gl) pthread_mutex_unlock(&w->gl_state_mutex);
    if (notify) yasl_private_surface_notify_close(&w->base);
}

/* xdg-shell limits are logical and zero means unbounded. */
void surface_apply_size_limits(struct wayland_surface *w)
{
    if (!w->toplevel || w->conn->lost) return;
    int32_t min_x = YASL_PRIVATE_MIN_LOGICAL_PX, min_y = YASL_PRIVATE_MIN_LOGICAL_PX, max_x = 0, max_y = 0;
    if (w->base.creation_flags & YASL_PRIVATE_SURFACE_FIXED_SIZE) {
        int32_t lw = w->floating_width > 0 ? w->floating_width : w->logical_width;
        int32_t lh = w->floating_height > 0 ? w->floating_height : w->logical_height;
        if (lw > 0 && lh > 0) { min_x = max_x = lw; min_y = max_y = lh; }
    }
    xdg_toplevel_set_min_size(w->toplevel, min_x, min_y);
    xdg_toplevel_set_max_size(w->toplevel, max_x, max_y);
}

/* GL swaps call surface_attach_pacing under gl_swap_mutex, which guards the pacing objects,
 * and native_mutex, which guards the managers that create them. */
void surface_attach_pacing(struct wayland_surface *w)
{
    struct wayland_display *c = w->conn;
    if (w->tearing) {
        if (!w->tearing_control && c->tearing_mgr) {
            w->tearing_control = wp_tearing_control_manager_v1_get_tearing_control(c->tearing_mgr, w->surface);
            if (w->tearing_control)
                wp_tearing_control_v1_set_presentation_hint(w->tearing_control,
                        WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC);
        }
        return;
    }
    if (!w->fifo && c->fifo_mgr)
        w->fifo = wp_fifo_manager_v1_get_fifo(c->fifo_mgr, w->surface);
    if (!w->commit_timer && c->commit_timing_mgr)
        w->commit_timer = wp_commit_timing_manager_v1_get_timer(c->commit_timing_mgr, w->surface);
}

int surface_build_toplevel(struct wayland_surface *w, bool fullscreen)
{
    struct wayland_display *c = w->conn;
    if (!(w->surface = wl_compositor_create_surface(c->compositor))) return -1;
    w->base.native_handle = w->surface;
    wl_surface_set_user_data(w->surface, w);
    if (surface_init_scaling(w) < 0) return -1;
    if (!(w->xdg_surface = xdg_wm_base_get_xdg_surface(c->wm_base, w->surface))) return -1;
    xdg_surface_add_listener(w->xdg_surface, &shell_surface_listener, w);
    if (!(w->toplevel = xdg_surface_get_toplevel(w->xdg_surface))) return -1;
    xdg_toplevel_add_listener(w->toplevel, &toplevel_listener, w);
    xdg_toplevel_set_title(w->toplevel, w->title ? w->title : "YASL");
    xdg_toplevel_set_app_id(w->toplevel, c->app_id ? c->app_id : "YASL");
    if (c->decor_mgr) {
        w->toplevel_decor = zxdg_decoration_manager_v1_get_toplevel_decoration(c->decor_mgr, w->toplevel);
        if (!w->toplevel_decor) return -1;
        zxdg_toplevel_decoration_v1_add_listener(w->toplevel_decor, &toplevel_decoration_listener, w);
        zxdg_toplevel_decoration_v1_set_mode(w->toplevel_decor,
                (w->base.creation_flags & YASL_PRIVATE_SURFACE_UNDECORATED)
                    ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
                    : ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    if (w->base.creation_flags & YASL_PRIVATE_SURFACE_FIXED_SIZE) surface_apply_size_limits(w);
    else xdg_toplevel_set_min_size(w->toplevel, YASL_PRIVATE_MIN_LOGICAL_PX, YASL_PRIVATE_MIN_LOGICAL_PX);
    if (fullscreen) xdg_toplevel_set_fullscreen(w->toplevel, NULL);
    else if (w->base.state & YASL_PRIVATE_STATE_MAXIMIZED) xdg_toplevel_set_maximized(w->toplevel);
    /* fifo-v1.xml, commit-timing-v1.xml, and tearing-control-v1.xml allow one object of each
     * kind per wl_surface. CPU surfaces get them before the initial commit, so the async
     * hint applies from the first frame (tearing-control-v1.xml, set_presentation_hint). GL
     * surfaces get them at the first swap, and only when the EGL driver creates none of its
     * own (wayland_gl_swap_buffers). Native surfaces present outside yasl: Mesa's Vulkan WSI
     * creates its own tearing control for IMMEDIATE, and a second one is the fatal
     * tearing_control_exists error. */
    if (w->base.presenter == YASL_PRIVATE_PRESENTER_CPU) surface_attach_pacing(w);
    w->size_pending = true;
    wl_surface_commit(w->surface);
    bool was_reading = c->reading;
    display_cancel_read(c);
    int rc = 0;
    if (wl_display_roundtrip(c->wl) < 0) { wayland_conn_flush(c); rc = -1; }
    else if (apply_pending_geometry(w) < 0 || w->closed) rc = -1;
    else w->want_draw = false;
    if (was_reading && !c->lost) display_arm(c);
    return rc;
}

void surface_release_native(struct wayland_surface *w)
{
#if YASL_HAS_VULKAN
    /* Release VkSurfaceKHR before destroying the wl_surface it wraps. */
    yasl_private_vulkan_surface_release(&w->base);
#endif
    if (w->conn) for (struct seat *s = w->conn->seats; s; s = s->next) seat_forget_surface(s, w);
    surface_unlock_pointer(w);
    w->ime_seat = NULL;
    /* A reconnect releases the surface while a rendering thread can still be in a swap that
     * started before the loss, so the release waits for that swap. */
    bool gl = w->base.presenter == YASL_PRIVATE_PRESENTER_GL && w->conn;
    if (gl) pthread_mutex_lock(&w->gl_swap_mutex);
#define DROP(f, d) do { if (w->f) { d(w->f); w->f = NULL; } } while (0)
    DROP(tearing_control, wp_tearing_control_v1_destroy);
#if YASL_HAS_WAYLAND_EGL
    wayland_egl_surface_release(w);
    w->gl_timestamp_pending = false;
#endif
    DROP(fifo, wp_fifo_v1_destroy); DROP(commit_timer, wp_commit_timer_v1_destroy);
    surface_feedback_destroy(w);
    if (gl) pthread_mutex_lock(&w->gl_state_mutex);
    DROP(frame_cb, wl_callback_destroy); DROP(probe_cb, wl_callback_destroy);
    if (w->probe_timer) yasl_private_surface_del_timer(&w->base, w->probe_timer);
    w->probe_timer = w->probe_done_ns = 0;
    w->probe_hidden = false;
    atomic_store(&w->frame_in_flight, false);
    for (int i = 0; i < NBUF; i++) buffer_destroy(&w->buffers[i]);
    DROP(frac_scale, wp_fractional_scale_v1_destroy); DROP(viewport, wp_viewport_destroy);
    DROP(toplevel_decor, zxdg_toplevel_decoration_v1_destroy);
    DROP(toplevel, xdg_toplevel_destroy); DROP(popup, xdg_popup_destroy);
    DROP(xdg_surface, xdg_surface_destroy);
    if (w->surface) { wl_surface_set_user_data(w->surface, NULL); wl_surface_destroy(w->surface); w->surface = NULL; }
#undef DROP
    w->base.native_handle = NULL;
    w->configured = w->has_pending_serial = w->has_shown = w->want_draw = w->direct_acquired = false;
#if YASL_HAS_WAYLAND_EGL
    w->gl_geometry_pending = false;
    w->gl_window = (struct gl_window_geometry){0};
#endif
    w->outputs = 0;
    if (gl) {
        pthread_mutex_unlock(&w->gl_state_mutex);
        pthread_mutex_unlock(&w->gl_swap_mutex);
    }
}

static struct yasl_surface *create_toplevel_for_presenter(struct wayland_display *c,
        const struct yasl_private_window_spec *spec, enum yasl_private_presenter presenter)
{
    if (c && c->lost) { errno = ENOTCONN; return NULL; }
    size_t bytes;
    if (!c || !spec || spec->size.x <= 0 || spec->size.y <= 0 ||
        (presenter != YASL_PRIVATE_PRESENTER_CPU
            ? (spec->size.x > INT32_MAX || spec->size.y > INT32_MAX)
            : !buffer_size(spec->size.x, spec->size.y, &bytes)))
        return NULL;
    struct wayland_surface *w = calloc(1, sizeof(*w));
    if (!w) return NULL;
    int err = surface_locks_init(w);
    if (err) { free(w); errno = err; return NULL; }
    bool was_reading = c->reading;
    display_cancel_read(c);
    c->depth++;
    w->base.display = &c->base;
    /* Compositors send pointer leave during a press only when grabbing the pointer. */
    w->input.leave_ends_press = true;
    w->conn = c; w->conn_next = c->surfaces; c->surfaces = w;
    w->base.state = YASL_PRIVATE_STATE_CSD;
    w->base.creation_flags = spec->flags;
    w->base.presenter = presenter;
    wayland_surface_set_title(&w->base, spec->title ? spec->title : "YASL");
    w->cursor = YASL_PRIVATE_CURSOR_ARROW;
    w->floating_width = w->logical_width = spec->size.x;
    w->floating_height = w->logical_height = spec->size.y;
    w->scale_120 = w->pending_scale_120 = w->base.scale_120 = YASL_PRIVATE_SCALE_UNIT;
    w->scale_factor = yasl_scale_to_double(w->scale_120);
    w->tearing = spec->tearing; w->opaque = spec->fullscreen;
    w->clock.refresh_ns = c->outputs && c->outputs->refresh_ns
        ? c->outputs->refresh_ns : YASL_PRIVATE_REFRESH_DEFAULT_NS;
    w->base.size = spec->size;
    if (surface_build_toplevel(w, spec->fullscreen) < 0) {
        wayland_surface_destroy(&w->base);
        w = NULL;
    } else if (spec->maximized && !spec->fullscreen) {
        xdg_toplevel_set_maximized(w->toplevel);
    }
    if (was_reading && !c->lost) display_arm(c);
    display_leave(c);
    return w ? &w->base : NULL;
}

struct yasl_surface *wayland_surface_create_toplevel(struct yasl_private_display *d,
        const struct yasl_private_window_spec *spec, void *graphics_device)
{
    (void)graphics_device;
    enum yasl_private_presenter presenter =
        (spec && spec->external_gpu && !(spec->flags & YASL_PRIVATE_SURFACE_CPU))
            ? YASL_PRIVATE_PRESENTER_NONE : YASL_PRIVATE_PRESENTER_CPU;
    return create_toplevel_for_presenter((struct wayland_display *)d, spec, presenter);
}

void wayland_surface_destroy(struct yasl_surface *s)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || w->destroyed) return;
    struct wayland_display *c = w->conn;
    for (struct wayland_surface *o = c ? c->surfaces : NULL; o; o = o->conn_next)
        assert(o->parent != w && "destroy a popup before its parent");
    /* A graphics driver can queue input on the default queue while reading
     * its own events. Let Wayland release each event's surface reference
     * before destroying the proxy. A prepared read has an empty queue. */
    if (c && c->wl && w->surface && !c->lost && !c->reading)
        (void)wl_display_dispatch_pending(c->wl);
    surface_release_native(w);
    input_queue_clear(&w->input);
    free(w->ime_preedit); free(w->ime_commit); free(w->ime_shown); free(w->title);
#if YASL_HAS_WAYLAND_EGL
    for (struct wayland_surface *o = c ? c->surfaces : NULL; o; o = o->conn_next)
        if (o->gl_share == w) o->gl_share = NULL;
#endif
    if (c) {
        for (struct wayland_surface **p = &c->surfaces; *p; p = &(*p)->conn_next)
            if (*p == w) { *p = w->conn_next; break; }
    }
    surface_locks_fini(w);
    *w = (struct wayland_surface){ .base = w->base, .conn_next = w->conn_next, .closed = true, .destroyed = true };
    if (c && c->depth > 0) { w->dead_next = c->dead; c->dead = w; }
    else free(w);
}

struct input_queue *wayland_surface_input_queue(struct yasl_surface *s)
{ return s ? &((struct wayland_surface *)s)->input : NULL; }

static struct wayland_surface *toplevel_ready(struct yasl_surface *s)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || w->closed || w->destroyed || !w->toplevel) { errno = EINVAL; return NULL; }
    return w;
}

bool wayland_surface_set_size(struct yasl_surface *s, struct yasl_private_vector2i size)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || w->closed || w->destroyed || (!w->toplevel && !w->conn->lost) || size.x <= 0 || size.y <= 0) {
        errno = EINVAL; return false;
    }
    w->floating_width = size.x; w->floating_height = size.y;
    surface_apply_size_limits(w);
    if (w->conn->lost || (w->base.state &
            (YASL_PRIVATE_STATE_MAXIMIZED | YASL_PRIVATE_STATE_FULLSCREEN | YASL_PRIVATE_STATE_TILED)))
        return true;
    w->req_width = w->req_height = 0; w->size_pending = true;
    if (w->base.presenter != YASL_PRIVATE_PRESENTER_CPU && w->configured && apply_pending_geometry(w) < 0) {
        errno = EIO; return false;
    }
    wayland_surface_schedule_redraw(&w->base);
    return true;
}

bool wayland_surface_set_fullscreen(struct yasl_surface *s, bool enabled)
{
    struct wayland_surface *w = toplevel_ready(s);
    if (!w) return false;
    if (enabled) xdg_toplevel_set_fullscreen(w->toplevel, NULL);
    else xdg_toplevel_unset_fullscreen(w->toplevel);
    return true;
}

bool wayland_surface_set_maximized(struct yasl_surface *s, bool enabled)
{
    struct wayland_surface *w = toplevel_ready(s);
    if (!w) return false;
    if (enabled) xdg_toplevel_set_maximized(w->toplevel);
    else xdg_toplevel_unset_maximized(w->toplevel);
    return true;
}

bool wayland_surface_minimize(struct yasl_surface *s)
{
    struct wayland_surface *w = toplevel_ready(s);
    if (!w) return false;
    xdg_toplevel_set_minimized(w->toplevel);
    return true;
}

_Static_assert(YASL_EDGE_TOP == 1 && YASL_EDGE_BOTTOM == 2 &&
               YASL_EDGE_LEFT == 4 && YASL_EDGE_RIGHT == 8,
               "xdg_toplevel.resize uses the YASL_EDGE_* bit values");

bool wayland_surface_start_interactive_move_resize(struct yasl_surface *s, unsigned edges)
{
    struct wayland_surface *w = toplevel_ready(s);
    if (!w) return false;
    struct seat *seat = seat_with_held_press(w->conn, w);
    if (!seat) { errno = ESTALE; return false; }
    uint32_t serial = seat_held_press_serial(seat);
    if (!edges)
        xdg_toplevel_move(w->toplevel, seat->proxy, serial);
    else
        xdg_toplevel_resize(w->toplevel, seat->proxy, serial, (uint32_t)edges);
    return true;
}

/* Wayland wire messages are limited to 4,096 bytes (WL_MAX_MESSAGE_SIZE);
 * xdg_toplevel.set_title uses an 8-byte header, a 4-byte string length, and
 * a trailing NUL byte, leaving 4,083 payload bytes. */
enum { WAYLAND_TITLE_MAX_BYTES = 4083 };

void wayland_surface_set_title(struct yasl_surface *s, const char *title)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || !title) return;
    char *copy = yasl_private_utf8_sanitize_dup(title);
    if (!copy) return;
    size_t len = strlen(copy);
    if (len > WAYLAND_TITLE_MAX_BYTES) {
        size_t cut = WAYLAND_TITLE_MAX_BYTES;
        while (cut > 0 && ((unsigned char)copy[cut] & 0xc0u) == 0x80u) cut--;
        copy[cut] = '\0';
        char *shrunk = realloc(copy, cut + 1);
        if (shrunk) copy = shrunk;
    }
    free(w->title); w->title = copy;
    if (w->toplevel && (!w->conn || !w->conn->lost)) xdg_toplevel_set_title(w->toplevel, copy);
}

void wayland_surface_schedule_redraw(struct yasl_surface *s)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || w->closed) return;
    if (w->base.presenter != YASL_PRIVATE_PRESENTER_CPU) { yasl_private_surface_notify_refresh(&w->base); return; }
    w->want_draw = true;
    if (w->conn) yasl_private_loop_wake(w->conn->loop);
}

struct yasl_private_geometry wayland_surface_geometry(const struct yasl_surface *s)
{
    const struct wayland_surface *w = (const struct wayland_surface *)s;
    return (struct yasl_private_geometry){
        .size = w ? (struct yasl_private_vector2i){ w->width, w->height } : (struct yasl_private_vector2i){0},
        .scale_120 = w ? w->scale_120 : YASL_PRIVATE_SCALE_UNIT,
    };
}

void wayland_surface_set_background_color(struct yasl_surface *s, uint32_t bg) { (void)s; (void)bg; }

/* wayland.xml (wl_shm.format): compositors treat the alpha byte of an XRGB8888 buffer as
 * opaque, so they can skip what lies under the surface and blending, which an opaque region
 * on an ARGB8888 buffer would not let every compositor skip. The format changes with the
 * next buffer that cpu_acquire prepares, and a new wl_buffer receives full damage. */
void wayland_surface_set_opaque(struct yasl_surface *s, bool opaque)
{
    ((struct wayland_surface *)s)->cpu_opaque = opaque;
}
void *wayland_surface_get_native_handle(struct yasl_surface *s) { return s ? ((struct wayland_surface *)s)->surface : NULL; }

#if YASL_HAS_WAYLAND_EGL
void wayland_egl_surface_release(struct wayland_surface *w)
{
    struct wayland_display *c = w->conn;
    yasl_linux_egl_destroy_surface_context(c ? &c->egl : NULL, &w->egl_surface, &w->egl_context, &w->gl_options);
    if (w->egl_window) { yasl_linux_wl_egl_window_destroy(w->egl_window); w->egl_window = NULL; }
    w->egl_config = 0; w->gl_built = false;
}

void wayland_egl_window_resize(struct wayland_surface *w, int width, int height)
{ if (w->egl_window) yasl_linux_wl_egl_window_resize(w->egl_window, width, height, 0, 0); }

/* Requires gl_swap_mutex and gl_state_mutex. Makes the current geometry and any pending
 * configure serial the ones that the next swap sends, and returns true when the wl_egl_window
 * must be resized to gl_window's size, which the caller does after releasing gl_state_mutex. */
bool surface_gl_take_geometry(struct wayland_surface *w)
{
    struct gl_window_geometry *g = &w->gl_window;
    bool resize = g->width != w->width || g->height != w->height;
    g->width = w->width; g->height = w->height;
    g->logical_width = w->logical_width; g->logical_height = w->logical_height;
    g->scale_120 = w->scale_120;
    g->publish |= w->gl_geometry_pending || resize;
    if (w->has_pending_serial) { g->serial = w->pending_serial; g->ack = true; }
    w->has_pending_serial = w->gl_geometry_pending = false;
    return resize;
}

/* A reconnect rebuilds the EGL objects while a rendering thread can call yasl_gl_present, so
 * surface_build_gl creates them under gl_swap_mutex. The rendering thread takes that lock
 * before it reads the egl display state, which wayland_egl_ensure opened before this call, so
 * the lock also orders that state. */
bool surface_build_gl(struct wayland_surface *w)
{
    struct wayland_display *d = w->conn;
    const struct yasl_private_gl_options *o = &w->gl_options;
    EGLContext share_ctx = EGL_NO_CONTEXT;
    if (w->gl_share) {
        if (!w->gl_share->gl_built && !surface_build_gl(w->gl_share)) return false;
        share_ctx = w->gl_share->egl_context;
    }
    pthread_mutex_lock(&w->gl_swap_mutex);
    bool ok = yasl_linux_egl_choose_config(&d->egl, o, &w->egl_config, NULL);
    if (ok && (!(w->egl_window = yasl_linux_wl_egl_window_create(w->surface, w->width, w->height)) ||
               (w->egl_context = yasl_linux_egl_create_context(&d->egl, w->egl_config, o, share_ctx)) == EGL_NO_CONTEXT ||
               (w->egl_surface = yasl_linux_egl_create_window_surface(&d->egl, w->egl_config, o, w->egl_window)) == EGL_NO_SURFACE)) {
        wayland_egl_surface_release(w);
        ok = false;
    }
    if (ok) {
        w->gl_built = true;
        /* The window has the current size and a new wl_surface has no scale yet, so the first
         * swap publishes the scale and acknowledges a configure that arrived before this call.
         * The first swap also acknowledges an initial configure that arrives after this call
         * (wayland_gl_swap_buffers); acked starts false for the new xdg_surface. */
        pthread_mutex_lock(&w->gl_state_mutex);
        w->gl_window = (struct gl_window_geometry){ .width = w->width, .height = w->height,
                                                    .publish = true };
        (void)surface_gl_take_geometry(w);
        pthread_mutex_unlock(&w->gl_state_mutex);
    }
    pthread_mutex_unlock(&w->gl_swap_mutex);
    return ok;
}

struct yasl_surface *wayland_surface_create_gl(struct yasl_private_display *d,
        const struct yasl_private_window_spec *spec, const int *attribs, struct yasl_surface *share)
{
    struct wayland_display *c = (struct wayland_display *)d;
    struct yasl_private_gl_options o;
    if (!spec || !c || !yasl_private_gl_parse_options(attribs, &o)) { errno = EINVAL; return NULL; }
    if (!wayland_egl_ensure(c)) { errno = ENOTSUP; return NULL; }
    if (share && (share->display != d || !((struct wayland_surface *)share)->egl_context)) { errno = EINVAL; return NULL; }
    struct yasl_private_window_spec gl_spec = *spec;
    gl_spec.external_gpu = true; gl_spec.flags &= ~YASL_PRIVATE_SURFACE_CPU;
    struct yasl_surface *s = create_toplevel_for_presenter(c, &gl_spec, YASL_PRIVATE_PRESENTER_GL);
    if (!s) return NULL;
    struct wayland_surface *w = (struct wayland_surface *)s;
    w->gl_options = o; w->gl_share = (struct wayland_surface *)share;
    w->gl_swap_interval = 1;
    if (!surface_build_gl(w)) { wayland_surface_destroy(s); return NULL; }
    return s;
}
#endif
