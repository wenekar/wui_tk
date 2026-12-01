#include "internal.h"

#define DEVICE_SIDE_MAX 32767
#define DEVICE_AREA_MAX (INT32_MAX / 4)

static void presentation_clock_id(void *data, struct wp_presentation *presentation, uint32_t clk_id)
{
    (void)presentation;
    struct wayland_display *c = data;
    struct timespec ts;
    c->pres_clock = (clockid_t)clk_id;
    c->pres_clock_known = clock_gettime(c->pres_clock, &ts) == 0;
}

static bool clock_ns(clockid_t clock, uint64_t *out)
{
    struct timespec ts;
    if (clock_gettime(clock, &ts) != 0 || ts.tv_sec < 0 || ts.tv_nsec < 0 ||
        (uint64_t)ts.tv_nsec >= 1000000000ull ||
        (uint64_t)ts.tv_sec > (UINT64_MAX - (uint64_t)ts.tv_nsec) / 1000000000ull)
        return false;
    *out = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    return true;
}

/* Return 0 when clock conversion would underflow or overflow unsigned nanoseconds. */
static uint64_t convert_clock_ns(const struct wayland_display *c, uint64_t ns, bool to_mono)
{
    if (!c || !c->pres_clock_known) return 0;
    if (c->pres_clock == CLOCK_MONOTONIC) return ns;
    uint64_t mono = 0, pres = 0;
    if (!clock_ns(CLOCK_MONOTONIC, &mono) || !clock_ns(c->pres_clock, &pres)) return 0;
    uint64_t from_now = to_mono ? pres : mono, to_now = to_mono ? mono : pres;
    if (ns >= from_now) {
        uint64_t d = ns - from_now;
        return d <= UINT64_MAX - to_now ? to_now + d : 0;
    }
    uint64_t d = from_now - ns;
    return d <= to_now ? to_now - d : 0;
}

uint64_t conn_pres_to_mono(const struct wayland_display *c, uint64_t ns) { return convert_clock_ns(c, ns, true); }
uint64_t conn_mono_to_pres(const struct wayland_display *c, uint64_t ns) { return convert_clock_ns(c, ns, false); }
const struct wp_presentation_listener presentation_listener = { .clock_id = presentation_clock_id };

static void surface_request_scale(struct wayland_surface *w, uint32_t scale_120);

/* Propagate parent scale changes to child popups still tracking the previous
 * parent scale, preserving any scale the compositor assigned directly to a popup. */
static void surface_propagate_scale(struct wayland_surface *w, uint32_t old_scale, uint32_t new_scale)
{
    if (!w->conn || !old_scale || !new_scale || old_scale == new_scale) return;
    for (struct wayland_surface *child = w->conn->surfaces; child; child = child->conn_next) {
        if (child->parent != w || child->closed || child->destroyed) continue;
        uint32_t child_scale = child->pending_scale_120 ? child->pending_scale_120 : child->scale_120;
        if (child_scale == old_scale) surface_request_scale(child, new_scale);
    }
}

static void surface_request_scale(struct wayland_surface *w, uint32_t scale_120)
{
    if (!scale_120 || scale_120 == w->pending_scale_120) return;
    uint32_t old_scale = w->pending_scale_120 ? w->pending_scale_120 : w->scale_120;
    w->pending_scale_120 = scale_120;
    w->size_pending = true;
    wayland_surface_schedule_redraw(&w->base);
    surface_propagate_scale(w, old_scale, scale_120);
}

void surface_follow_outputs(struct wayland_surface *w)
{
    if (!w->surface) return;
    uint32_t refresh = 0;
    int32_t max_scale = 0;
    bool need_scale = !w->frac_scale &&
        wl_proxy_get_version((struct wl_proxy *)w->surface) <
        WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION;
    for (const struct wl_conn_output *o = w->conn->outputs; o; o = o->next) {
        if (!(o->mask & w->outputs)) continue;
        if (o->refresh_ns && (!refresh || o->refresh_ns < refresh)) refresh = o->refresh_ns;
        if (need_scale && o->scale > max_scale) max_scale = o->scale;
    }
    if (!refresh && w->conn->outputs) refresh = w->conn->outputs->refresh_ns;
    bool gl = w->base.presenter == YASL_PRIVATE_PRESENTER_GL;
    if (gl) pthread_mutex_lock(&w->conn->native_mutex);
    if (refresh) w->clock.refresh_ns = refresh;
    if (gl) pthread_mutex_unlock(&w->conn->native_mutex);
    if (need_scale && max_scale > 0 && (uint32_t)max_scale <= UINT32_MAX / YASL_PRIVATE_SCALE_UNIT)
        surface_request_scale(w, (uint32_t)max_scale * YASL_PRIVATE_SCALE_UNIT);
}

static void conn_follow_outputs(struct wayland_display *c)
{ for (struct wayland_surface *w = c->surfaces; w; w = w->conn_next) surface_follow_outputs(w); }

static void output_done(void *data, struct wl_output *output)
{
    (void)output;
    struct wl_conn_output *o = data;
    bool changed = o->geometry_changed || o->pending_scale != o->scale ||
                   o->pending_refresh_ns != o->refresh_ns;
    o->geometry_changed = false; o->ready = true;
    o->scale = o->pending_scale; o->refresh_ns = o->pending_refresh_ns;
    if (!changed) return;
    conn_follow_outputs(o->conn);
    yasl_private_display_notify_event(&o->conn->base, YASL_PRIVATE_EVENT_MONITORS);
}

static void output_geometry(void *data, struct wl_output *output,
        int32_t x, int32_t y, int32_t pw, int32_t ph,
        int32_t subpixel, const char *make, const char *model, int32_t transform)
{
    (void)output; (void)subpixel; (void)make; (void)model;
    struct wl_conn_output *o = data;
    if (o->x != x || o->y != y || o->physical_width_mm != pw ||
        o->physical_height_mm != ph || o->transform != transform)
        o->geometry_changed = true;
    o->x = x; o->y = y; o->physical_width_mm = pw; o->physical_height_mm = ph; o->transform = transform;
}

static void output_mode(void *data, struct wl_output *output, uint32_t flags,
        int32_t width, int32_t height, int32_t refresh)
{
    (void)output;
    struct wl_conn_output *o = data;
    if (!(flags & WL_OUTPUT_MODE_CURRENT)) return;
    if (o->width != width || o->height != height) o->geometry_changed = true;
    o->width = width; o->height = height;
    if (refresh > 0) o->pending_refresh_ns = (uint32_t)(1000000000000ull / (uint32_t)refresh);
    /* Before wl_output version 3, mode is not followed by a done event. */
    if (o->proxy && wl_output_get_version(o->proxy) < WL_OUTPUT_DONE_SINCE_VERSION)
        output_done(data, o->proxy);
}

static void output_scale(void *data, struct wl_output *output, int32_t factor)
{ (void)output; struct wl_conn_output *o = data; if (factor > 0) o->pending_scale = factor; }

static void output_name(void *data, struct wl_output *output, const char *name)
{
    (void)output;
    struct wl_conn_output *o = data;
    if (!name || strcmp(o->label, name) == 0) return;
    snprintf(o->label, sizeof(o->label), "%s", name);
    o->geometry_changed = true;
}

static void output_description(void *data, struct wl_output *output, const char *description)
{ (void)data; (void)output; (void)description; }

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry, .mode = output_mode, .done = output_done,
    .scale = output_scale, .name = output_name, .description = output_description,
};

void output_bind(struct wayland_display *c, struct wl_registry *registry, uint32_t name, uint32_t version)
{
    struct wl_conn_output *o = calloc(1, sizeof(*o));
    if (!o) return;
    o->proxy = wl_registry_bind(registry, name, &wl_output_interface, version < 4 ? version : 4);
    if (!o->proxy) { free(o); return; }
    o->conn = c; o->name = name; o->scale = o->pending_scale = 1;
    o->mask = ~c->output_masks & (c->output_masks + 1);
    c->output_masks |= o->mask;
    struct wl_conn_output **tail = &c->outputs;
    while (*tail) tail = &(*tail)->next;
    *tail = o;
    wl_output_add_listener(o->proxy, &output_listener, o);
}

static void output_destroy(struct wl_conn_output *o)
{
    if (wl_output_get_version(o->proxy) >= WL_OUTPUT_RELEASE_SINCE_VERSION) wl_output_release(o->proxy);
    else wl_output_destroy(o->proxy);
    o->conn->output_masks &= ~o->mask;
    free(o);
}

bool output_remove(struct wayland_display *c, uint32_t name)
{
    struct wl_conn_output **link = &c->outputs;
    while (*link && (*link)->name != name) link = &(*link)->next;
    struct wl_conn_output *o = *link;
    if (!o) return false;
    *link = o->next;
    for (struct wayland_surface *w = c->surfaces; w; w = w->conn_next) w->outputs &= ~o->mask;
    output_destroy(o);
    conn_follow_outputs(c);
    yasl_private_display_notify_event(&c->base, YASL_PRIVATE_EVENT_MONITORS);
    return true;
}

void conn_destroy_outputs(struct wayland_display *c)
{
    while (c->outputs) {
        struct wl_conn_output *o = c->outputs;
        c->outputs = o->next;
        output_destroy(o);
    }
}

uint64_t conn_output_mask(const struct wayland_display *c, const struct wl_output *proxy)
{
    for (const struct wl_conn_output *o = c->outputs; o; o = o->next)
        if (o->proxy == proxy) return o->mask;
    return 0;
}

/* Wayland reports neither a workarea nor a primary output, so workarea equals
 * bounds and the common layer falls back to a lone monitor. */
int conn_display_monitors(struct yasl_private_display *base, struct yasl_monitor_info *out, int capacity)
{
    struct wayland_display *c = (struct wayland_display *)base;
    int count = 0;
    for (struct wl_conn_output *o = c->outputs; o; o = o->next) {
        if (!o->ready) continue;
        if (!out || count >= capacity) { count++; continue; }
        int32_t scale = o->scale > 0 ? o->scale : 1;
        int32_t w = o->width / scale, h = o->height / scale;
        enum yasl_orientation orient = (o->transform >= 0 && o->transform <= WL_OUTPUT_TRANSFORM_FLIPPED_270)
            ? (enum yasl_orientation)(o->transform & 3) : YASL_ORIENTATION_0;
        if (orient == YASL_ORIENTATION_90 || orient == YASL_ORIENTATION_270) { int32_t t = w; w = h; h = t; }
        struct yasl_monitor_info *m = &out[count++];
        *m = (struct yasl_monitor_info){
            .x = o->x, .y = o->y, .width = w, .height = h,
            .work_x = o->x, .work_y = o->y, .work_width = w, .work_height = h,
            .physical_width_mm = o->physical_width_mm, .physical_height_mm = o->physical_height_mm,
            .scale = (double)scale,
            .dpi = (o->physical_width_mm > 0 && o->width > 0)
                ? (double)o->width * 25.4 / (double)o->physical_width_mm : 0.0,
            .refresh_hz = o->refresh_ns > 0 ? 1e9 / (double)o->refresh_ns : 0.0,
            .orientation = orient,
        };
        snprintf(m->name, sizeof(m->name), "%s", o->label);
    }
    return count;
}

static int64_t device_extent(int logical, uint32_t scale_120)
{
    if (logical <= 0 || !scale_120) return 0;
    return ((int64_t)logical * scale_120 + YASL_PRIVATE_SCALE_UNIT / 2) / YASL_PRIVATE_SCALE_UNIT;
}

static void device_size_fit(int64_t *width, int64_t *height)
{
    double w = (double)*width, h = (double)*height, k = 1.0;
    if (*width > DEVICE_SIDE_MAX) k = DEVICE_SIDE_MAX / w;
    if (*height > DEVICE_SIDE_MAX) k = fmin(k, DEVICE_SIDE_MAX / h);
    if (w * h > DEVICE_AREA_MAX) k = fmin(k, sqrt(DEVICE_AREA_MAX / (w * h)));
    if (k >= 1.0) return;
    *width = (int64_t)floor(w * k); *height = (int64_t)floor(h * k);
    if (*width < 1) *width = 1;
    if (*height < 1) *height = 1;
}

static int rescale_px(int px, uint32_t from, uint32_t to, int min_logical)
{
    int logical = yasl_scale_logical_px(px, from);
    return yasl_scale_device_px(logical < min_logical ? min_logical : logical, to);
}

void surface_update_opaque_region(struct wayland_surface *w)
{
    if (!w || !w->opaque || w->logical_width <= 0 || w->logical_height <= 0) return;
    struct wl_region *region = wl_compositor_create_region(w->conn->compositor);
    if (!region) return;
    wl_region_add(region, 0, 0, w->logical_width, w->logical_height);
    wl_surface_set_opaque_region(w->surface, region);
    wl_region_destroy(region);
}

static void publish_surface_scale(struct wayland_surface *w)
{
    if (w->viewport) {
        wp_viewport_set_destination(w->viewport, w->logical_width, w->logical_height);
    } else if (w->surface && w->scale_120 % YASL_PRIVATE_SCALE_UNIT == 0 &&
               wl_proxy_get_version((struct wl_proxy *)w->surface) >=
               WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION) {
        wl_surface_set_buffer_scale(w->surface, (int32_t)(w->scale_120 / YASL_PRIVATE_SCALE_UNIT));
    }
}

static int apply_pending_geometry_locked(struct wayland_surface *w)
{
    if (!w->size_pending) return 0;
    int old_lw = w->logical_width, old_lh = w->logical_height, old_w = w->width, old_h = w->height;
    uint32_t old_scale = w->scale_120;
    bool new_popup_spec = w->popup_spec_ready;
    int popup_w = 0, popup_h = 0;
    if (w->popup && !popup_apply_pending_spec(w)) return -1;
    uint32_t new_scale = w->pending_scale_120;
    if (w->parent && !new_popup_spec && old_scale != new_scale) {
        w->content.x = rescale_px(w->content.x, old_scale, new_scale, INT_MIN);
        w->content.y = rescale_px(w->content.y, old_scale, new_scale, INT_MIN);
        w->content.width = rescale_px(w->content.width, old_scale, new_scale, 1);
        w->content.height = rescale_px(w->content.height, old_scale, new_scale, 1);
        if (w->content.x < 0 || w->content.y < 0 || w->content.width <= 0 || w->content.height <= 0)
            return -1;
    }
    if (w->parent && w->req_width > 0 && w->req_height > 0) {
        uint32_t cscale = new_popup_spec ? w->scale_120 : new_scale;
        int old_cw = yasl_scale_logical_px(w->content.width, cscale);
        int old_ch = yasl_scale_logical_px(w->content.height, cscale);
        if (old_cw < 1) old_cw = 1;
        if (old_ch < 1) old_ch = 1;
        int64_t lw = (int64_t)w->logical_width - old_cw + w->req_width;
        int64_t lh = (int64_t)w->logical_height - old_ch + w->req_height;
        if (lw <= 0 || lh <= 0 || lw > INT_MAX || lh > INT_MAX) return -1;
        int cw = w->req_width == old_cw ? w->content.width : yasl_scale_device_px(w->req_width, new_scale);
        int ch = w->req_height == old_ch ? w->content.height : yasl_scale_device_px(w->req_height, new_scale);
        int64_t dw = device_extent((int)lw, new_scale), dh = device_extent((int)lh, new_scale);
        if (w->viewport) {
            int64_t fw = new_popup_spec || old_scale == new_scale ? w->width : device_extent(w->logical_width, new_scale);
            int64_t fh = new_popup_spec || old_scale == new_scale ? w->height : device_extent(w->logical_height, new_scale);
            dw = fw - w->content.width + cw; dh = fh - w->content.height + ch;
        }
        if (cw <= 0 || ch <= 0 || dw <= 0 || dh <= 0 || dw > DEVICE_SIDE_MAX ||
            dh > DEVICE_SIDE_MAX || (double)dw * dh > DEVICE_AREA_MAX)
            return -1;
        if (w->viewport) { popup_w = (int)dw; popup_h = (int)dh; }
        w->logical_width = (int)lw; w->logical_height = (int)lh;
        w->content.width = cw; w->content.height = ch;
        xdg_surface_set_window_geometry(w->xdg_surface,
                yasl_scale_logical_px(w->content.x, cscale),
                yasl_scale_logical_px(w->content.y, cscale), w->req_width, w->req_height);
        w->req_width = w->req_height = 0;
    }
    bool floating = !w->parent && !(w->base.state &
            (YASL_PRIVATE_STATE_MAXIMIZED | YASL_PRIVATE_STATE_FULLSCREEN | YASL_PRIVATE_STATE_TILED));
    int free_w = floating && w->floating_width > 0 ? w->floating_width : w->logical_width;
    int free_h = floating && w->floating_height > 0 ? w->floating_height : w->logical_height;
    bool sug_w = !w->parent && w->req_width > 0, sug_h = !w->parent && w->req_height > 0;
    int lw = sug_w ? w->req_width : free_w, lh = sug_h ? w->req_height : free_h;
    if (sug_w && lw < YASL_PRIVATE_MIN_LOGICAL_PX) lw = YASL_PRIVATE_MIN_LOGICAL_PX;
    if (sug_h && lh < YASL_PRIVATE_MIN_LOGICAL_PX) lh = YASL_PRIVATE_MIN_LOGICAL_PX;
    if (!(w->base.state & YASL_PRIVATE_STATE_FULLSCREEN)) {
        if (w->bound_width > 0 && lw > w->bound_width) lw = w->bound_width;
        if (w->bound_height > 0 && lh > w->bound_height) lh = w->bound_height;
    }
    int64_t dw = device_extent(lw, new_scale), dh = device_extent(lh, new_scale);
    if (dw <= 0 || dh <= 0) return -1;
    if (dw > DEVICE_SIDE_MAX || dh > DEVICE_SIDE_MAX || (double)dw * (double)dh > DEVICE_AREA_MAX) {
        device_size_fit(&dw, &dh);
        lw = yasl_scale_logical_px((int)dw, new_scale);
        lh = yasl_scale_logical_px((int)dh, new_scale);
    }
    int width = popup_w ? popup_w : (int)dw, height = popup_h ? popup_h : (int)dh;
    size_t bytes;
    if (w->base.presenter == YASL_PRIVATE_PRESENTER_CPU && !buffer_size(width, height, &bytes)) return -1;
    bool rescaled = old_scale != new_scale, resized = width != old_w || height != old_h;
    w->size_pending = false;
    if (floating) { w->floating_width = lw; w->floating_height = lh; }
    if (!rescaled && !resized && lw == old_lw && lh == old_lh) return 0;

    w->scale_120 = new_scale;
    if (rescaled) wayland_surface_refresh_cursor(w);
    w->scale_factor = yasl_scale_to_double(w->scale_120);
    w->width = width; w->height = height;
    w->base.size = (struct yasl_private_vector2i){ width, height };
    w->base.scale_120 = w->scale_120;
    w->logical_width = lw; w->logical_height = lh;
#if YASL_HAS_WAYLAND_EGL
    if (w->egl_window && (resized || rescaled)) wayland_egl_window_resize(w, width, height);
#endif
    surface_update_opaque_region(w);
    if (resized || rescaled) for (int i = 0; i < NBUF; i++) w->buffers[i].presented = false;
    publish_surface_scale(w);
    if (rescaled) surface_propagate_scale(w, old_scale, w->scale_120);
    if (resized || rescaled) {
        yasl_private_surface_notify_configure(&w->base, (struct yasl_private_geometry){
            .size = { .x = width, .y = height }, .scale_120 = w->scale_120,
        });
        if (w->closed || w->destroyed) return -1;
    }
    return 0;
}

int apply_pending_geometry(struct wayland_surface *w)
{
    bool gl = w->base.presenter == YASL_PRIVATE_PRESENTER_GL;
    if (gl) pthread_mutex_lock(&w->conn->native_mutex);
    int rc = apply_pending_geometry_locked(w);
    if (gl) pthread_mutex_unlock(&w->conn->native_mutex);
    return rc;
}

int surface_apply_configure(struct wayland_surface *w, struct xdg_surface *xdg_surface, uint32_t serial)
{
    bool gl = w->base.presenter == YASL_PRIVATE_PRESENTER_GL;
    if (gl) pthread_mutex_lock(&w->conn->native_mutex);
    w->pending_serial = serial; w->size_pending = w->configured = true;
    xdg_surface_ack_configure(xdg_surface, serial);
    w->has_pending_serial = false;
    int rc = apply_pending_geometry_locked(w);
    if (rc < 0) w->configured = false;
    if (gl) pthread_mutex_unlock(&w->conn->native_mutex);
    return rc;
}

static void fractional_preferred_scale(void *data, struct wp_fractional_scale_v1 *fs, uint32_t scale)
{ (void)fs; surface_request_scale(data, scale); }

static const struct wp_fractional_scale_v1_listener frac_scale_listener = { .preferred_scale = fractional_preferred_scale };

static void surface_enter(void *data, struct wl_surface *surface, struct wl_output *output)
{ (void)surface; struct wayland_surface *w = data; w->outputs |= conn_output_mask(w->conn, output); surface_follow_outputs(w); }

static void surface_leave(void *data, struct wl_surface *surface, struct wl_output *output)
{ (void)surface; struct wayland_surface *w = data; w->outputs &= ~conn_output_mask(w->conn, output); surface_follow_outputs(w); }

static void surface_preferred_scale(void *data, struct wl_surface *surface, int32_t factor)
{
    (void)surface;
    struct wayland_surface *w = data;
    if (factor <= 0 || (uint32_t)factor > UINT32_MAX / YASL_PRIVATE_SCALE_UNIT) return;
    /* Ignore an integer event equal to the ceiling of an active fractional scale. */
    uint32_t cur = w->pending_scale_120 ? w->pending_scale_120 : w->scale_120;
    if (w->frac_scale && cur % YASL_PRIVATE_SCALE_UNIT != 0 && yasl_scale_ceil_int(cur) == factor) return;
    surface_request_scale(w, (uint32_t)factor * YASL_PRIVATE_SCALE_UNIT);
}

static void surface_preferred_transform(void *data, struct wl_surface *surface, uint32_t transform)
{ (void)data; (void)surface; (void)transform; }

static const struct wl_surface_listener surface_listener = {
    .enter = surface_enter, .leave = surface_leave,
    .preferred_buffer_scale = surface_preferred_scale, .preferred_buffer_transform = surface_preferred_transform,
};

int surface_init_scaling(struct wayland_surface *w)
{
    wl_surface_add_listener(w->surface, &surface_listener, w);
    if (w->conn->viewporter && !(w->viewport = wp_viewporter_get_viewport(w->conn->viewporter, w->surface)))
        return -1;
    if (w->conn->scale_mgr && w->viewport) {
        w->frac_scale = wp_fractional_scale_manager_v1_get_fractional_scale(w->conn->scale_mgr, w->surface);
        if (!w->frac_scale) return -1;
        wp_fractional_scale_v1_add_listener(w->frac_scale, &frac_scale_listener, w);
    }
    return 0;
}
