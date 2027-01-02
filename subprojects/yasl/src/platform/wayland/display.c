#include "internal.h"
#include "platform/freedesktop/dbus.h"
#include <assert.h>
#include <errno.h>

static uint64_t display_reconnect(void *ud, yasl_private_timer_id id, uint64_t interval_ns);

static void *bind_global(struct wl_registry *reg, uint32_t name,
        const struct wl_interface *iface, uint32_t ver, uint32_t max_ver)
{ return wl_registry_bind(reg, name, iface, ver < max_ver ? ver : max_ver); }

static void registry_global(void *data, struct wl_registry *registry,
        uint32_t name, const char *interface, uint32_t version)
{
    struct wayland_display *c = data;
#define BIND_CORE(iface, field, max_ver) \
    if (strcmp(interface, (iface).name) == 0) { \
        if (!c->field) c->field = bind_global(registry, name, &(iface), version, (max_ver)); \
        return; }
#define BIND_OPT(iface, field, gname, max_ver) \
    if (strcmp(interface, (iface).name) == 0) { \
        if (!c->field) { \
            c->field = bind_global(registry, name, &(iface), version, (max_ver)); \
            if (c->field) c->global_names.gname = name; \
        } \
        return; }
    /* A GL swap on a rendering thread reads these managers under native_mutex. */
#define BIND_GL(iface, field, gname, max_ver) \
    if (strcmp(interface, (iface).name) == 0) { \
        pthread_mutex_lock(&c->native_mutex); \
        if (!c->field) { \
            c->field = bind_global(registry, name, &(iface), version, (max_ver)); \
            if (c->field) c->global_names.gname = name; \
        } \
        pthread_mutex_unlock(&c->native_mutex); \
        return; }
    BIND_CORE(wl_compositor_interface, compositor, 6) BIND_CORE(wl_shm_interface, shm, 2)
    BIND_OPT(wp_viewporter_interface, viewporter, viewporter, 1) BIND_OPT(zxdg_decoration_manager_v1_interface, decor_mgr, decor, 1)
    BIND_OPT(wp_cursor_shape_manager_v1_interface, cursor_shape_mgr, cursor_shape, 1) BIND_OPT(zwp_relative_pointer_manager_v1_interface, relative_pointer_mgr, rel_ptr, 1)
    BIND_OPT(zwp_pointer_constraints_v1_interface, pointer_constraints, ptr_constraints, 1) BIND_OPT(wp_fractional_scale_manager_v1_interface, scale_mgr, scale, 1)
    BIND_OPT(zwp_tablet_manager_v2_interface, tablet_mgr, tablet, 1) BIND_GL(wp_tearing_control_manager_v1_interface, tearing_mgr, tearing, 1)
    BIND_GL(wp_fifo_manager_v1_interface, fifo_mgr, fifo, 1) BIND_GL(wp_commit_timing_manager_v1_interface, commit_timing_mgr, commit_timing, 1)
    BIND_OPT(xdg_toplevel_drag_manager_v1_interface, toplevel_drag_mgr, toplevel_drag, 1)
#undef BIND_CORE
#undef BIND_OPT
#undef BIND_GL
    if (strcmp(interface, wl_output_interface.name) == 0) {
        output_bind(c, registry, name, version);
    } else if (strcmp(interface, wl_seat_interface.name) == 0) {
        seat_bind(c, registry, name, version);
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0 && !c->wm_base) {
        if ((c->wm_base = bind_global(registry, name, &xdg_wm_base_interface, version, 7)))
            xdg_wm_base_add_listener(c->wm_base, &wm_base_listener, c);
    } else if (strcmp(interface, wl_data_device_manager_interface.name) == 0 && !c->data_manager) {
        if ((c->data_manager = bind_global(registry, name, &wl_data_device_manager_interface, version, 3))) {
            c->global_names.data = name;
            for (struct seat *s = c->seats; s; s = s->next) seat_clipboard_ensure(s);
        }
    } else if (strcmp(interface, zwp_primary_selection_device_manager_v1_interface.name) == 0 && !c->primary_selection_mgr) {
        if ((c->primary_selection_mgr = bind_global(registry, name, &zwp_primary_selection_device_manager_v1_interface, version, 1))) {
            c->global_names.primary = name;
            for (struct seat *s = c->seats; s; s = s->next)
                if (s->clipboard) clipboard_set_primary_manager(s->clipboard, c->primary_selection_mgr);
        }
    } else if (strcmp(interface, zwp_text_input_manager_v3_interface.name) == 0 && !c->text_input_mgr) {
        if ((c->text_input_mgr = bind_global(registry, name, &zwp_text_input_manager_v3_interface, version, 1))) {
            c->global_names.text_input = name;
            for (struct seat *s = c->seats; s; s = s->next) seat_ensure_text_input(s);
        }
    } else if (strcmp(interface, wp_presentation_interface.name) == 0 && !c->presentation) {
        /* presentation-time.xml: from version 2, a compositor under a variable rate reports a
         * rate it picks, such as the fastest one, or 0 when no such rate exists; version 3
         * adds the fixed_rate and variable_rate kinds. */
        pthread_mutex_lock(&c->native_mutex);
        if ((c->presentation = bind_global(registry, name, &wp_presentation_interface, version, 3))) {
            c->global_names.presentation = name;
            wp_presentation_add_listener(c->presentation, &presentation_listener, c);
        }
        pthread_mutex_unlock(&c->native_mutex);
    } else if (strcmp(interface, zxdg_output_manager_v1_interface.name) == 0 && !c->xdg_output_mgr) {
        if ((c->xdg_output_mgr = bind_global(registry, name, &zxdg_output_manager_v1_interface, version, 3))) {
            c->global_names.xdg_output = name;
            for (struct wl_conn_output *o = c->outputs; o; o = o->next) output_bind_xdg(c, o);
        }
    } else if (strcmp(interface, "zwp_linux_dmabuf_v1") == 0 || strcmp(interface, "wl_drm") == 0) {
        c->has_dmabuf = true;
    }
}

static void release_clipboards(struct wayland_display *c)
{
    conn_drag_end(c);
    for (struct seat *s = c->seats; s; s = s->next) {
        clipboard_destroy(s->clipboard);
        s->clipboard = NULL;
    }
}

/* wayland.xml (wl_registry.global_remove): destroy withdrawn optional singleton globals
 * so future requests avoid inert proxies and capabilities reflect live extensions. */
static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)registry;
    struct wayland_display *c = data;
    if (!c || output_remove(c, name) || seat_remove(c, name)) return;
    if (c->xdg_output_mgr && c->global_names.xdg_output == name) {
        output_release_xdg_all(c);
        zxdg_output_manager_v1_destroy(c->xdg_output_mgr);
        c->xdg_output_mgr = NULL; c->global_names.xdg_output = 0; return;
    }
    if (c->primary_selection_mgr && c->global_names.primary == name) {
        for (struct seat *s = c->seats; s; s = s->next)
            if (s->clipboard) clipboard_set_primary_manager(s->clipboard, NULL);
        zwp_primary_selection_device_manager_v1_destroy(c->primary_selection_mgr);
        c->primary_selection_mgr = NULL; c->global_names.primary = 0; return;
    }
    if (c->data_manager && c->global_names.data == name) {
        release_clipboards(c);
        wl_data_device_manager_destroy(c->data_manager);
        c->data_manager = NULL; c->global_names.data = 0; return;
    }
#define DROP_OPT(field, gname, d) \
    if (c->field && c->global_names.gname == name) { d(c->field); c->field = NULL; c->global_names.gname = 0; return; }
    /* A GL swap on a rendering thread uses these globals under native_mutex, so it never
     * reaches a destroyed proxy. The swap releases native_mutex before eglSwapBuffers, so a
     * removal does not wait for the swap to finish. */
#define DROP_GL(field, gname, d) \
    if (c->field && c->global_names.gname == name) { \
        pthread_mutex_lock(&c->native_mutex); \
        d(c->field); c->field = NULL; \
        pthread_mutex_unlock(&c->native_mutex); \
        c->global_names.gname = 0; return; }
    DROP_OPT(decor_mgr, decor, zxdg_decoration_manager_v1_destroy) DROP_OPT(scale_mgr, scale, wp_fractional_scale_manager_v1_destroy)
    DROP_OPT(viewporter, viewporter, wp_viewporter_destroy) DROP_OPT(cursor_shape_mgr, cursor_shape, wp_cursor_shape_manager_v1_destroy)
    DROP_OPT(relative_pointer_mgr, rel_ptr, zwp_relative_pointer_manager_v1_destroy) DROP_OPT(pointer_constraints, ptr_constraints, zwp_pointer_constraints_v1_destroy)
    DROP_OPT(tablet_mgr, tablet, zwp_tablet_manager_v2_destroy) DROP_OPT(text_input_mgr, text_input, zwp_text_input_manager_v3_destroy)
    DROP_GL(tearing_mgr, tearing, wp_tearing_control_manager_v1_destroy)
    /* presentation-time.xml (wp_presentation.destroy): feedback objects created earlier stay
     * valid, so pres_clock_known stays set to convert their timestamps; frame_done drives the
     * frame clock while presentation is NULL. */
    DROP_GL(presentation, presentation, wp_presentation_destroy)
    DROP_GL(fifo_mgr, fifo, wp_fifo_manager_v1_destroy) DROP_GL(commit_timing_mgr, commit_timing, wp_commit_timing_manager_v1_destroy)
    DROP_OPT(toplevel_drag_mgr, toplevel_drag, xdg_toplevel_drag_manager_v1_destroy)
#undef DROP_OPT
#undef DROP_GL
}

static const struct wl_registry_listener registry_listener = { .global = registry_global, .global_remove = registry_global_remove };

void display_cancel_read(struct wayland_display *c)
{ if (c->reading) { wl_display_cancel_read(c->wl); c->reading = false; } }

static void report_display_error(struct wayland_display *c)
{
    if (wl_display_get_error(c->wl) != EPROTO) return;
    uint32_t object_id = 0;
    const struct wl_interface *iface = NULL;
    uint32_t err = wl_display_get_protocol_error(c->wl, &iface, &object_id);
    fprintf(stderr, "[yasl] protocol error %u on %s (object %u)\n",
            err, iface ? iface->name : "?", object_id);
}

void display_leave(struct wayland_display *c)
{
    if (--c->depth > 0) return;
    keyboard_settle_focus(c);
    while (c->dead) {
        struct wayland_surface *w = c->dead;
        c->dead = w->dead_next;
        free(w);
    }
}

/* Windows outlive the connection; proxies stay until reconnect so applications
 * observe DISPLAY_LOST and release GPU resources built on them first. */
static void display_lose(struct wayland_display *c)
{
    if (c->lost) return;
    c->lost = c->stale = true;
    atomic_store(&c->base.offline, true);
    report_display_error(c);
    display_cancel_read(c);
    if (c->loop && c->watch > 0) yasl_loop_del_fd(c->loop, c->watch);
    c->watch = 0;
    c->depth++;
    /* Complete pending paste requests while their targets still have native
     * surfaces. A reconnect replaces those surfaces and keeps the targets. */
    release_clipboards(c);
    for (struct wayland_surface *w = c->surfaces, *next; w; w = next) {
        next = w->conn_next;
        surface_feedback_lose(w);
        if (w->parent) surface_fail(w);
    }
    display_leave(c);
    yasl_private_display_notify_event(&c->base, YASL_PRIVATE_EVENT_DISPLAY_LOST);
    c->reconnect_delay_ns = YASL_PRIVATE_MS_TO_NS(100);
    if (c->loop && !c->reconnect_timer)
        c->reconnect_timer = yasl_loop_add_timer(c->loop, c->reconnect_delay_ns, display_reconnect, c);
}

/* The display fd is read in wayland_display_check before callbacks run. */
static void display_ready(void *ud, int fd, short revents) { (void)ud; (void)fd; (void)revents; }

void display_flush_surfaces(struct wayland_display *c)
{
    for (struct wayland_surface *w = c->surfaces, *next; w; w = next) {
        next = w->conn_next;
        if (w->closed || w->destroyed || w->direct_acquired) continue;
        /* A preferred scale can arrive without an xdg_surface.configure. Apply it
         * for every presenter here. EGL still resizes its native window at swap. */
        if (w->configured && w->size_pending && apply_pending_geometry(w) < 0) {
            surface_fail(w);
            continue;
        }
        /* Defer CPU REFRESH until configured and an SHM slot is free so acquire succeeds. */
        if (w->want_draw && w->configured && !w->closed && !w->destroyed &&
            w->base.presenter == YASL_PRIVATE_PRESENTER_CPU &&
            buffer_pick_free_index(w->buffers, w->has_shown ? w->shown : -1) >= 0) {
            w->want_draw = false;
            yasl_private_surface_notify_refresh(&w->base);
        }
    }
}

void display_arm(struct wayland_display *c)
{
    while (!c->lost && !c->reading && wl_display_prepare_read(c->wl) != 0) {
        if (wl_display_dispatch_pending(c->wl) < 0) { display_lose(c); return; }
        if (!c->lost) display_flush_surfaces(c);
    }
    if (c->lost) return;
    c->reading = true;
    short events = POLLIN;
    if (wl_display_flush(c->wl) < 0) {
        if (errno != EAGAIN) { display_cancel_read(c); display_lose(c); return; }
        events |= POLLOUT;
    }
    if (c->loop && c->watch > 0) yasl_loop_set_fd_events(c->loop, c->watch, events);
}

void wayland_conn_flush(struct wayland_display *c)
{
    if (!c || c->lost || !c->wl) return;
    if (wl_display_get_error(c->wl) != 0 || (wl_display_flush(c->wl) < 0 && errno != EAGAIN))
        display_lose(c);
}

struct wayland_surface *display_find_surface(struct wayland_display *c, struct wl_surface *wl)
{
    if (!c || !wl) return NULL;
    for (struct wayland_surface *w = c->surfaces; w; w = w->conn_next)
        if (w->surface == wl) return w;
    return NULL;
}

static void connection_release(struct wayland_display *c)
{
    for (struct wayland_surface *w = c->surfaces; w; w = w->conn_next) surface_release_native(w);
    conn_drag_end(c);
    if (c->loop && c->watch > 0) yasl_loop_del_fd(c->loop, c->watch);
    c->watch = 0;
    if (c->wl) display_cancel_read(c);
    /* Queued events reference proxies; drain them before destroying globals. */
    while (c->wl && wl_display_dispatch_pending(c->wl) > 0) {}
    while (c->seats) seat_destroy(c->seats);
#define REL(f, d) do { if (c->f) { d(c->f); c->f = NULL; } } while (0)
    REL(toplevel_drag_mgr, xdg_toplevel_drag_manager_v1_destroy); REL(primary_selection_mgr, zwp_primary_selection_device_manager_v1_destroy);
    REL(data_manager, wl_data_device_manager_destroy); REL(cursor_shape_mgr, wp_cursor_shape_manager_v1_destroy);
    REL(relative_pointer_mgr, zwp_relative_pointer_manager_v1_destroy); REL(pointer_constraints, zwp_pointer_constraints_v1_destroy);
    cursor_theme_release(c);
    REL(tablet_mgr, zwp_tablet_manager_v2_destroy); REL(text_input_mgr, zwp_text_input_manager_v3_destroy);
    pthread_mutex_lock(&c->native_mutex);
    REL(tearing_mgr, wp_tearing_control_manager_v1_destroy); REL(fifo_mgr, wp_fifo_manager_v1_destroy);
    REL(commit_timing_mgr, wp_commit_timing_manager_v1_destroy); REL(presentation, wp_presentation_destroy);
    c->pres_clock_known = false;
    pthread_mutex_unlock(&c->native_mutex);
    REL(scale_mgr, wp_fractional_scale_manager_v1_destroy); REL(viewporter, wp_viewporter_destroy);
    REL(decor_mgr, zxdg_decoration_manager_v1_destroy);
    conn_destroy_outputs(c);
    REL(xdg_output_mgr, zxdg_output_manager_v1_destroy);
    REL(wm_base, xdg_wm_base_destroy); REL(shm, wl_shm_destroy);
    REL(compositor, wl_compositor_destroy); REL(registry, wl_registry_destroy);
#if YASL_HAS_WAYLAND_EGL
    wayland_egl_display_release(c);
#endif
    REL(wl, wl_display_disconnect);
#undef REL
    memset(&c->global_names, 0, sizeof(c->global_names));
    c->base.native_handle = NULL;
    c->active_seat = NULL;
    c->cursor_theme_scale = 0;
    c->has_dmabuf = false;
}

static bool connection_open(struct wayland_display *c)
{
    c->wl = wl_display_connect(NULL);
    if (!c->wl) return false;
    c->base.native_handle = c->wl;
    c->registry = wl_display_get_registry(c->wl);
    if (!c->registry) return false;
    wl_registry_add_listener(c->registry, &registry_listener, c);
    if (wl_display_roundtrip(c->wl) < 0 || !c->compositor || !c->shm || !c->wm_base)
        return false;
    /* Collect initial output modes and seat capabilities emitted after binding globals. */
    if (wl_display_roundtrip(c->wl) < 0) return false;
    surface_init_cursor(c);
    if (c->loop) {
        c->watch = yasl_loop_add_fd(c->loop, wl_display_get_fd(c->wl), POLLIN, display_ready, c);
        if (c->watch <= 0) { c->watch = 0; return false; }
    }
    if (display_input_init(c) != 0) return false;
    /* Flush device binds queued by initial seat capability and input setup. */
    wl_display_flush(c->wl);
    return true;
}

static void display_rebuild(struct wayland_display *c)
{
    for (struct wayland_surface *w = c->surfaces; w && !c->lost; w = w->conn_next) {
        if (w->parent || w->closed || w->destroyed) continue;
        w->req_width = w->req_height = 0;
        if (surface_build_toplevel(w, w->base.state & YASL_PRIVATE_STATE_FULLSCREEN) < 0 && !c->lost)
            surface_fail(w);
    }
#if YASL_HAS_WAYLAND_EGL
    for (struct wayland_surface *w = c->surfaces; w && !c->lost; w = w->conn_next)
        if (w->base.presenter == YASL_PRIVATE_PRESENTER_GL && !w->closed && !w->gl_built &&
            (!wayland_egl_ensure(c) || !surface_build_gl(w)))
            surface_fail(w);
#endif
    /* Seats announced pointers before these surfaces existed, so lock them now. */
    for (struct wayland_surface *w = c->surfaces; w && !c->lost; w = w->conn_next)
        if (!w->closed && w->base.pointer_mode == YASL_PRIVATE_POINTER_RELATIVE)
            surface_lock_preferred(w);
    for (struct wayland_surface *w = c->surfaces; w && !c->lost; w = w->conn_next) {
        if (w->closed) continue;
        w->want_draw = false;
        yasl_private_surface_notify_refresh(&w->base);
    }
}

static uint64_t display_reconnect(void *ud, yasl_private_timer_id id, uint64_t interval_ns)
{
    (void)id; (void)interval_ns;
    struct wayland_display *c = ud;
    c->depth++;
    if (c->stale) { connection_release(c); c->stale = false; }
    if (!connection_open(c)) {
        connection_release(c);
        display_leave(c);
        uint64_t limit = YASL_PRIVATE_MS_TO_NS(2000);
        c->reconnect_delay_ns = c->reconnect_delay_ns * 2 < limit ? c->reconnect_delay_ns * 2 : limit;
        return c->reconnect_delay_ns;
    }
    c->reconnect_timer = 0;
    c->lost = false;
    yasl_private_display_notify_event(&c->base, YASL_PRIVATE_EVENT_DISPLAY_RESTORED);
    display_rebuild(c);
    if (!c->lost) atomic_store(&c->base.offline, false);
    display_leave(c);
    return 0;
}

static void display_free(struct wayland_display *c)
{
    connection_release(c);
    if (c->loop && c->reconnect_timer) yasl_loop_del_timer(c->loop, c->reconnect_timer);
    if (c->xkb_ctx) xkb_context_unref(c->xkb_ctx);
    if (c->owns_loop && c->loop) { yasl_loop_destroy(c->loop); c->loop = c->base.loop = NULL; }
    free(c->app_id);
    pthread_mutex_destroy(&c->native_mutex);
    free(c);
}

struct yasl_private_display *wayland_display_open(struct yasl_loop *loop,
        const struct yasl_private_display_spec *spec)
{
    struct wayland_display *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    int err = pthread_mutex_init(&c->native_mutex, NULL);
    if (err) { free(c); errno = err; return NULL; }
    c->base.ops = &yasl_wayland_backend;
    c->base.reconnects = true;
    c->owns_loop = !loop;
    c->loop = c->base.loop = loop ? loop : yasl_loop_create();
    if (!c->loop) goto err;
    if (spec && spec->app_id) c->base.app_id = c->app_id = strdup(spec->app_id);
    c->xkb_ctx = yasl_linux_xkb_context_new();
    if (!c->xkb_ctx || !connection_open(c)) goto err;
    return &c->base;
err:
    display_free(c);
    return NULL;
}

void wayland_display_close(struct yasl_private_display *d)
{
    struct wayland_display *c = (struct wayland_display *)d;
    if (!c) return;
    assert(!c->surfaces && "destroy every surface before its display");
    display_free(c);
}

uint32_t wayland_display_caps(const struct yasl_private_display *d)
{
    const struct wayland_display *c = (const struct wayland_display *)d;
    if (!c) return 0;
    uint32_t caps = YASL_PRIVATE_CAP_POPUPS | YASL_PRIVATE_CAP_CSD | YASL_PRIVATE_CAP_NATIVE_GRAPHICS;
    if (c->tablet_mgr) caps |= YASL_PRIVATE_CAP_TABLET;
    if (c->text_input_mgr) caps |= YASL_PRIVATE_CAP_TEXT_INPUT;
    struct seat *s = c->active_seat ? c->active_seat : c->seats;
    const struct wl_data_device *dev = s ? clipboard_data_device(s->clipboard) : NULL;
    if (dev && wl_data_device_get_version((struct wl_data_device *)dev) >= 3) caps |= YASL_PRIVATE_CAP_DRAG;
    if (c->toplevel_drag_mgr) caps |= YASL_PRIVATE_CAP_DRAG_CARRY;
    if (c->primary_selection_mgr) caps |= YASL_PRIVATE_CAP_PRIMARY_SELECTION;
    if (c->relative_pointer_mgr && c->pointer_constraints) caps |= YASL_PRIVATE_CAP_RELATIVE_POINTER;
    if (c->has_dmabuf) caps |= YASL_PRIVATE_CAP_VULKAN;
    return caps;
}

bool wayland_display_prepare(struct yasl_private_display *d)
{
    struct wayland_display *c = (struct wayland_display *)d;
    if (c->lost) return false;
    c->depth++;
    if (wl_display_dispatch_pending(c->wl) < 0) display_lose(c);
    if (!c->lost) { display_flush_surfaces(c); wayland_conn_flush(c); }
    if (!c->lost) display_arm(c);
    display_leave(c);
    return false;
}

void wayland_display_check(struct yasl_private_display *d)
{
    struct wayland_display *c = (struct wayland_display *)d;
    if (!c->reading) return;
    c->depth++;
    short revents = yasl_private_loop_revents(c->loop, c->watch);
    c->reading = false;
    if (!(revents & POLLIN)) wl_display_cancel_read(c->wl);
    else if (wl_display_read_events(c->wl) < 0) revents |= POLLERR;
    if (revents & POLLOUT) {
        if (wl_display_flush(c->wl) >= 0) yasl_loop_set_fd_events(c->loop, c->watch, POLLIN);
        else if (errno != EAGAIN) display_lose(c);
    }
    if (!c->lost && (wl_display_dispatch_pending(c->wl) < 0 || (revents & (POLLERR | POLLHUP | POLLNVAL))))
        display_lose(c);
    if (!c->lost) display_flush_surfaces(c);
    display_leave(c);
}

/* Wayland does not define a double-click setting; query the desktop portal instead. */
int wayland_display_double_click_ms(const struct yasl_private_display *d) { (void)d; return portal_double_click_ms(); }
void *wayland_display_get_native_handle(struct yasl_private_display *d) { return d ? ((struct wayland_display *)d)->wl : NULL; }

#if YASL_HAS_WAYLAND_EGL
bool wayland_egl_ensure(struct wayland_display *d)
{
    if (!d || !yasl_linux_wl_egl_load()) return false;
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

/* Requires native_mutex when surface is NULL and the gl_swap_mutex of surface otherwise. The
 * display's egl state changes only while no surface has EGL objects, and gl_swap_mutex orders
 * the reads of that state in this function: connection_release destroys each surface's EGL
 * objects under that lock before it closes the EGL display, and surface_build_gl creates them
 * under that lock after wayland_egl_ensure opens the EGL display. */
static bool gl_make_current_locked(struct yasl_private_display *display, struct yasl_surface *surface)
{
    struct wayland_display *d = (struct wayland_display *)display;
    struct wayland_surface *w = (struct wayland_surface *)surface;
    if (!d) { errno = EINVAL; return false; }
    if (!w) return yasl_linux_egl_make_current(&d->egl, EGL_NO_SURFACE, EGL_NO_CONTEXT, NULL);
    if (w->conn != d || w->base.presenter != YASL_PRIVATE_PRESENTER_GL) { errno = EINVAL; return false; }
    if (!w->gl_built || !w->egl_context || !w->egl_surface || !d->egl.initialized) { errno = ENOTCONN; return false; }
    return yasl_linux_egl_make_current(&d->egl, w->egl_surface, w->egl_context, &w->gl_options);
}

bool wayland_gl_make_current(struct yasl_private_display *d, struct yasl_surface *s)
{
    struct wayland_display *c = (struct wayland_display *)d;
    if (!c) { errno = EINVAL; return false; }
    pthread_mutex_t *lock = s ? &((struct wayland_surface *)s)->gl_swap_mutex : &c->native_mutex;
    pthread_mutex_lock(lock);
    bool ok = gl_make_current_locked(d, s);
    pthread_mutex_unlock(lock);
    return ok;
}

yasl_private_gl_proc wayland_gl_get_proc_address(struct yasl_private_display *d, const char *name)
{
    struct wayland_display *c = (struct wayland_display *)d;
    if (!name || !c) return NULL;
    pthread_mutex_lock(&c->native_mutex);
    bool ready = c->egl.initialized;
    pthread_mutex_unlock(&c->native_mutex);
    return ready ? yasl_linux_egl_get_proc_address(name) : NULL;
}

bool wayland_gl_swap_interval(struct yasl_private_display *d, struct yasl_surface *s, int interval)
{
    struct wayland_display *c = (struct wayland_display *)d;
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!c || !w || w->conn != c || w->base.presenter != YASL_PRIVATE_PRESENTER_GL) return false;
    pthread_mutex_lock(&w->gl_swap_mutex);
    bool ok = gl_make_current_locked(d, s) && yasl_linux_egl_swap_interval(&c->egl, interval);
    if (ok) w->gl_swap_interval = interval;
    pthread_mutex_unlock(&w->gl_swap_mutex);
    return ok;
}

/* Only gl_swap_mutex is held across eglSwapBuffers, which can block without a bound while
 * Mesa waits for a frame callback that the compositor withholds from a hidden surface. Apart
 * from the application's own GL calls, the owner thread takes that lock only in
 * surface_build_gl and surface_release_native, so its event handlers and size requests
 * continue to run during the swap. */
bool wayland_gl_swap_buffers(struct yasl_private_display *d, struct yasl_surface *s, uint64_t token,
                             bool *claimed)
{
    struct wayland_display *c = (struct wayland_display *)d;
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!c || !w || w->conn != c || w->base.presenter != YASL_PRIVATE_PRESENTER_GL) return false;
    pthread_mutex_lock(&w->gl_swap_mutex);
    pthread_mutex_lock(&w->gl_state_mutex);
    bool ready = !w->closed && w->configured;
    pthread_mutex_unlock(&w->gl_state_mutex);
    if (!ready || !gl_make_current_locked(d, s)) {
        pthread_mutex_unlock(&w->gl_swap_mutex); return false;
    }
    pthread_mutex_lock(&w->gl_state_mutex);
    struct wl_callback *prev_frame = w->frame_cb;
    /* Arming the frame callback reads the frame clock, which the owner thread writes under
     * fb_mutex. */
    pthread_mutex_lock(&w->fb_mutex);
    bool armed = wayland_surface_arm_frame(w);
    pthread_mutex_unlock(&w->fb_mutex);
    if (!armed) {
        pthread_mutex_unlock(&w->gl_state_mutex);
        pthread_mutex_unlock(&w->gl_swap_mutex); errno = ENOMEM; return false;
    }
    /* xdg-shell.xml (xdg_surface.ack_configure) and wayland.xml (wl_surface.set_buffer_scale):
     * the buffer that this swap commits has gl_window's size, so the swap acknowledges and
     * publishes only gl_window's geometry, and a scale reaches the compositor only with a
     * buffer whose size it divides. A new geometry that preserves that size, such as a state
     * change, applies with this swap; any other geometry waits for the resize after
     * eglSwapBuffers. */
    struct gl_window_geometry *g = &w->gl_window;
    if ((w->has_pending_serial || w->gl_geometry_pending) &&
        w->width == g->width && w->height == g->height) {
        (void)surface_gl_take_geometry(w);
    } else if (w->has_pending_serial && !g->acked && !g->ack) {
        /* The initial configure arrived after surface_build_gl and changed the size, and this
         * commit carries the first buffer of the xdg_surface, which xdg-shell.xml
         * (xdg_surface.error.unconfigured_buffer) requires to follow an acknowledgement. So the
         * swap acknowledges that configure with gl_window's buffer and scale, and the resize
         * after eglSwapBuffers still takes the new geometry. */
        g->serial = w->pending_serial; g->ack = true;
        w->has_pending_serial = false;
    }
    if (g->publish) surface_publish_scale(w, g->logical_width, g->logical_height, g->scale_120);
    if (g->ack && w->xdg_surface) {
        xdg_surface_ack_configure(w->xdg_surface, g->serial);
        g->acked = true;
    }
    g->publish = g->ack = false;
    pthread_mutex_unlock(&w->gl_state_mutex);
    pthread_mutex_lock(&c->native_mutex);
    /* Zink presents through Mesa's Vulkan WSI, which creates its own fifo, commit timer,
     * and tearing control on this wl_surface, and EGL implementations without
     * EGL_MESA_query_driver can do the same; a second object of a kind is a fatal protocol
     * error. The driver is known only once the EGL display is open, which a reconnect
     * reopens after rebuilding the toplevel, so the objects attach here, and their pending
     * state applies at the commit inside eglSwapBuffers. */
    if (c->egl.mesa_dri) surface_attach_pacing(w);
    /* fifo-v1.xml (set_barrier/wait_barrier) and commit-timing-v1.xml (set_timestamp):
     * apply pacing constraints when vsync is active; skip when eglSwapInterval is 0. */
    if (!w->tearing && w->gl_swap_interval > 0) {
        if (w->fifo) { wp_fifo_v1_wait_barrier(w->fifo); wp_fifo_v1_set_barrier(w->fifo); }
        /* A failed swap may leave a timestamp on the next wl_surface.commit.
         * A duplicate would disconnect the client with timestamp_exists. */
        if (!w->gl_timestamp_pending) {
            pthread_mutex_lock(&w->fb_mutex);
            w->gl_timestamp_pending = surface_time_commit(w);
            pthread_mutex_unlock(&w->fb_mutex);
        }
    }
    /* The entry starts in_swap, so a handler that runs before the settle stores the outcome
     * instead of freeing an entry that this swap still refers to. */
    struct latency_feedback *fb = surface_request_presentation_feedback(w, token, true);
    pthread_mutex_unlock(&c->native_mutex);
    bool swapped = yasl_linux_egl_swap_buffers(&c->egl, w->egl_surface);
    int err = swapped ? 0 : errno;
    if (fb) surface_feedback_settle(w, fb, swapped);
    /* Mesa allocates the next back buffer at the first draw after this swap, at the size that
     * the wl_egl_window has then, and egl-wayland reallocates a current surface at once, so a
     * resize after eglSwapBuffers gives the next frame the new size, and the next swap
     * acknowledges it. A failed swap can still hold its back buffer, so only a successful one
     * takes the geometry. */
    if (swapped) {
        w->gl_timestamp_pending = false;
        pthread_mutex_lock(&w->gl_state_mutex);
        bool resize = (w->has_pending_serial || w->gl_geometry_pending) &&
                      surface_gl_take_geometry(w);
        pthread_mutex_unlock(&w->gl_state_mutex);
        if (resize) wayland_egl_window_resize(w, w->gl_window.width, w->gl_window.height);
    }
    /* A failed swap did not commit, so the frame callback it armed never fires. */
    if (!swapped && !prev_frame) {
        pthread_mutex_lock(&w->gl_state_mutex);
        if (w->frame_cb) {
            wl_callback_destroy(w->frame_cb); w->frame_cb = NULL;
            atomic_store(&w->frame_in_flight, false);
        }
        pthread_mutex_unlock(&w->gl_state_mutex);
    }
    pthread_mutex_unlock(&w->gl_swap_mutex);
    if (c->loop) yasl_private_loop_kick(c->loop);
    *claimed = swapped && fb;
    if (!swapped) errno = err;
    return swapped;
}
#endif

const struct yasl_backend_ops yasl_wayland_backend = {
    .type = YASL_PRIVATE_BACKEND_WAYLAND,
    .display_open = wayland_display_open, .display_close = wayland_display_close,
    .display_caps = wayland_display_caps, .display_prepare = wayland_display_prepare,
    .display_check = wayland_display_check, .display_double_click_ms = wayland_display_double_click_ms,
    .display_monitors = conn_display_monitors, .display_get_native_handle = wayland_display_get_native_handle,
    .display_copy_text = wayland_display_copy_text, .display_request_paste = wayland_display_request_paste,
    .display_drag_start = wayland_display_drag_start, .display_drag_cancel = wayland_display_drag_cancel,
    .surface_create_toplevel = wayland_surface_create_toplevel,
#if YASL_HAS_WAYLAND_EGL
    .surface_create_gl = wayland_surface_create_gl, .gl_make_current = wayland_gl_make_current,
    .gl_get_proc_address = wayland_gl_get_proc_address, .gl_swap_interval = wayland_gl_swap_interval,
    .gl_swap_buffers = wayland_gl_swap_buffers,
#endif
    .surface_create_popup = wayland_surface_create_popup, .surface_popup_reposition = wayland_surface_popup_reposition,
    .surface_destroy = wayland_surface_destroy, .surface_input_queue = wayland_surface_input_queue,
    .surface_set_size = wayland_surface_set_size, .surface_set_fullscreen = wayland_surface_set_fullscreen,
    .surface_set_maximized = wayland_surface_set_maximized, .surface_minimize = wayland_surface_minimize,
    .surface_start_interactive_move_resize = wayland_surface_start_interactive_move_resize,
    .surface_set_title = wayland_surface_set_title, .surface_schedule_redraw = wayland_surface_schedule_redraw,
    .surface_frame_in_flight = wayland_surface_frame_in_flight,
    .surface_prepare_fifo = wayland_surface_prepare_fifo,
    .surface_note_present = wayland_surface_note_present,
    .surface_cpu_acquire = wayland_surface_cpu_acquire, .surface_cpu_commit = wayland_surface_cpu_commit,
    .surface_cpu_discard = wayland_surface_cpu_discard, .surface_read_pixels = wayland_surface_read_pixels,
    .surface_set_pointer_mode = wayland_surface_set_pointer_mode, .surface_geometry = wayland_surface_geometry,
    .surface_timing = wayland_surface_timing, .surface_set_cursor = wayland_surface_set_cursor,
    .surface_set_background_color = wayland_surface_set_background_color,
    .surface_set_opaque = wayland_surface_set_opaque,
    .surface_update_text_input = wayland_surface_update_text_input, .surface_ime_preedit = wayland_surface_ime_preedit,
    .surface_ime_preedit_cursor = wayland_surface_ime_preedit_cursor, .surface_set_ime_caret = wayland_surface_set_ime_caret,
    .surface_drag_carry = wayland_surface_drag_carry, .surface_place_under_pointer = wayland_surface_place_under_pointer,
    .surface_get_native_handle = wayland_surface_get_native_handle,
};
