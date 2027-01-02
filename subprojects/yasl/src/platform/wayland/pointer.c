#include "internal.h"

#define SCROLL_PX_PER_LINE 10.0

void press_queue_push(struct press_queue *q, struct pending_press ev)
{
    if (q->n == q->capacity) {
        size_t capacity = q->capacity ? q->capacity * 2 : 8;
        if (capacity < q->capacity || capacity > SIZE_MAX / sizeof(*q->ev)) return;
        struct pending_press *buf = realloc(q->ev, capacity * sizeof(*buf));
        if (!buf) return;
        q->ev = buf;
        q->capacity = capacity;
    }
    q->ev[q->n++] = ev;
}

void press_queue_forget(struct press_queue *q, struct wayland_surface *w)
{
    for (size_t i = 0; i < q->n; i++)
        if (q->ev[i].surface == w) q->ev[i].surface = NULL;
}

void press_queue_clear(struct press_queue *q)
{
    free(q->ev);
    *q = (struct press_queue){0};
}

static void pointer_emit_press(struct seat *s, struct pending_press p)
{
    s->pointer_buttons = (s->pointer_buttons & ~(1ull << p.button)) | ((uint64_t)!p.release << p.button);
    push_pointer_at(s, p.surface,
                    p.release ? YASL_PRIVATE_EVENT_POINTER_UP : YASL_PRIVATE_EVENT_POINTER_DOWN,
                    (struct yasl_private_pointer_event){
                        .pos = p.pos, .precise_x = p.precise.x, .precise_y = p.precise.y,
                        .precise_position = true, .button = (enum yasl_private_pointer_button)p.button,
                    }, p.time_ns);
}

static void pointer_flush_presses(struct seat *s, struct wayland_surface *only)
{
    size_t kept = 0;
    for (size_t i = 0; i < s->ptr_presses.n; i++) {
        struct pending_press p = s->ptr_presses.ev[i];
        if (only && p.surface != only) { s->ptr_presses.ev[kept++] = p; continue; }
        if (p.surface) pointer_emit_press(s, p);
    }
    s->ptr_presses.n = kept;
}

static void seat_axis_reset(struct seat *s)
{
    memset(s->axis, 0, sizeof(s->axis));
    memset(s->axis_pixels, 0, sizeof(s->axis_pixels));
    memset(s->axis_value120, 0, sizeof(s->axis_value120));
    memset(s->axis_discrete, 0, sizeof(s->axis_discrete));
    memset(s->axis_has_value120, 0, sizeof(s->axis_has_value120));
    memset(s->axis_has_discrete, 0, sizeof(s->axis_has_discrete));
    s->axis_stop_pending = s->scroll_gesture = false;
    s->axis_phase = 0;
    s->axis_source = WL_POINTER_AXIS_SOURCE_WHEEL;
}

void seat_pointer_reset(struct seat *s)
{
    s->pointer_buttons = 0; s->pointer_serial = 0;
    s->motion_pending = false; s->cursor_shape = -1;
    seat_axis_reset(s);
    seat_clear_press_if_idle(s);
}

static void pointer_frame(void *data, struct wl_pointer *pointer);

static void pointer_event_done(struct seat *s)
{
    if (s->pointer && wl_pointer_get_version(s->pointer) < WL_POINTER_FRAME_SINCE_VERSION)
        pointer_frame(s, s->pointer);
}

static void flush_pending_motion(struct seat *s, struct wayland_surface *w)
{
    if (!s->motion_pending) return;
    s->motion_pending = false;
    push_pointer(s, w, YASL_PRIVATE_EVENT_POINTER_MOTION, (struct yasl_private_pointer_event){
        .pos = s->pointer_pos, .precise_x = s->pointer_precise.x,
        .precise_y = s->pointer_precise.y, .precise_position = true,
    });
}

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
                          struct wl_surface *surface, wl_fixed_t surface_x, wl_fixed_t surface_y)
{
    (void)pointer;
    struct seat *s = data;
    struct wayland_surface *w = surface ? (struct wayland_surface *)wl_surface_get_user_data(surface) : NULL;
    s->pointer_focus = w;
    if (!w) return;
    s->pointer_precise = device_precise(w, surface_x, surface_y);
    s->pointer_pos = device_round(s->pointer_precise);
    s->pointer_serial = serial;
    s->cursor_shape = -1;
    seat_set_cursor(s, w);
    s->motion_pending = true;
    pointer_event_done(s);
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
                          struct wl_surface *surface)
{
    (void)pointer; (void)serial; (void)surface;
    struct seat *s = data;
    struct wayland_surface *w = s->pointer_focus;
    if (!w) return;
    if (s->ptr_left) pointer_frame(s, s->pointer);
    s->pointer_focus = NULL;
    s->ptr_left = w;
    s->ptr_left_pos = s->pointer_pos;
    s->ptr_left_precise = s->pointer_precise;
    s->ptr_left_motion = s->motion_pending;
    s->motion_pending = false;
    seat_axis_reset(s);
    pointer_event_done(s);
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
                           wl_fixed_t surface_x, wl_fixed_t surface_y)
{
    (void)pointer;
    struct seat *s = data;
    struct wayland_surface *w = s->pointer_focus;
    if (!w) return;
    s->event_time_ns = seat_time_ms_to_ns(s, time);
    s->pointer_precise = device_precise(w, surface_x, surface_y);
    s->pointer_pos = device_round(s->pointer_precise);
    s->motion_pending = true;
    pointer_event_done(s);
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
                           uint32_t time, uint32_t button, uint32_t state)
{
    (void)pointer;
    struct seat *s = data;
    struct wayland_surface *w = s->pointer_focus;
    if (unlikely(!w)) return;
    s->event_time_ns = seat_time_ms_to_ns(s, time);

    /* Keep BTN_FORWARD and BTN_BACK distinct from BTN_EXTRA and BTN_SIDE so
     * releasing one physical button does not clear another held button bit. */
    static const int8_t btn_map[8] = {
        YASL_PRIVATE_BUTTON_PRIMARY, YASL_PRIVATE_BUTTON_SECONDARY, YASL_PRIVATE_BUTTON_MIDDLE,
        YASL_PRIVATE_BUTTON_BACK, YASL_PRIVATE_BUTTON_FORWARD, 5, 6, -1,
    };
    unsigned idx = button - 0x110;
    if (unlikely(idx >= 7)) return;
    int b = btn_map[idx];
    if (unlikely(b < 0)) return;
    seat_note_input(s, serial);
    bool release = (state == WL_POINTER_BUTTON_STATE_RELEASED);
    if (!release) {
        seat_note_press(s, serial);
        s->press_serial = serial; s->press_surface = w;
    }
    struct pending_press ev = {
        .surface = w, .pos = s->pointer_pos, .precise = s->pointer_precise,
        .time_ns = s->event_time_ns, .button = b, .release = release,
    };
    size_t prev = s->ptr_presses.n;
    press_queue_push(&s->ptr_presses, ev);
    if (s->ptr_presses.n == prev) {
        pointer_flush_presses(s, NULL);
        pointer_emit_press(s, ev);
    }
    pointer_event_done(s);
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
                         uint32_t axis, wl_fixed_t value)
{
    (void)pointer;
    struct seat *s = data;
    if (unlikely(!s->pointer_focus)) return;
    s->event_time_ns = seat_time_ms_to_ns(s, time);
    double v = wl_fixed_to_double(value);
    if (likely(axis < 2)) {
        s->axis[axis] += v;
        s->axis_pixels[axis] += v;
        if (s->axis_source == WL_POINTER_AXIS_SOURCE_FINGER ||
            s->axis_source == WL_POINTER_AXIS_SOURCE_CONTINUOUS) {
            if (!s->scroll_gesture) s->axis_phase = 1u;
            else if (s->axis_phase != 1u) s->axis_phase = 2u;
            s->scroll_gesture = true;
        }
    }
    pointer_event_done(s);
}

static void pointer_axis_source(void *d, struct wl_pointer *p, uint32_t src)
{ (void)p; ((struct seat *)d)->axis_source = src; }

static void pointer_axis_stop(void *d, struct wl_pointer *p, uint32_t time, uint32_t axis)
{
    /* A stop ends a gesture, not the offsets already received in this frame. */
    (void)p; (void)axis;
    struct seat *s = d;
    s->event_time_ns = seat_time_ms_to_ns(s, time);
    s->axis_stop_pending = true;
}

static void pointer_axis_discrete(void *d, struct wl_pointer *p, uint32_t axis, int32_t v)
{ (void)p; struct seat *s = d; if (axis < 2) { s->axis_discrete[axis] += v; s->axis_has_discrete[axis] = true; } }

static void pointer_axis_value120(void *d, struct wl_pointer *p, uint32_t axis, int32_t v)
{ (void)p; struct seat *s = d; if (axis < 2) { s->axis_value120[axis] += v; s->axis_has_value120[axis] = true; } }

static unsigned scroll_source_of(uint32_t source)
{
    switch (source) {
    case WL_POINTER_AXIS_SOURCE_WHEEL:
    case WL_POINTER_AXIS_SOURCE_WHEEL_TILT: return 1;
    case WL_POINTER_AXIS_SOURCE_FINGER:     return 2;
    case WL_POINTER_AXIS_SOURCE_CONTINUOUS: return 3;
    default: return 0;
    }
}

static void pointer_frame_scroll(struct seat *s, struct wayland_surface *w)
{
    double lines[2];
    for (int axis = 0; axis < 2; axis++) {
        /* A wheel can provide all three representations; pick one rather than
         * summing them, preferring value120 for high-resolution detents. */
        lines[axis] = s->axis_has_value120[axis] ? s->axis_value120[axis] / 120.0 :
            s->axis_has_discrete[axis] ? (double)s->axis_discrete[axis] :
            s->axis[axis] / SCROLL_PX_PER_LINE;
        s->axis[axis] = s->axis_value120[axis] = 0;
        s->axis_discrete[axis] = 0;
        s->axis_has_value120[axis] = s->axis_has_discrete[axis] = false;
    }
    bool stopped = s->axis_stop_pending;
    unsigned source = scroll_source_of(s->axis_source);
    unsigned phase = source == 2 || source == 3 ? (stopped ? 3u : s->axis_phase) : 0u;
    bool has_pixels = (source == 2 || source == 3) &&
        (s->axis_pixels[0] != 0 || s->axis_pixels[1] != 0);
    if (lines[0] != 0 || lines[1] != 0 || stopped) {
        push_pointer(s, w, YASL_PRIVATE_EVENT_POINTER_SCROLL, (struct yasl_private_pointer_event){
            .pos = s->pointer_pos,
            .scroll = {lines[1], lines[0]},
            .pixel_scroll = {s->axis_pixels[1] * w->scale_factor, s->axis_pixels[0] * w->scale_factor},
            .scroll_valid = 1u | (has_pixels ? 2u : 0u),
            .scroll_source = source, .scroll_phase = phase,
        });
    }
    memset(s->axis_pixels, 0, sizeof(s->axis_pixels));
    s->axis_stop_pending = false;
    if (stopped) s->scroll_gesture = false;
    s->axis_phase = 0;
}

static void pointer_frame(void *data, struct wl_pointer *pointer)
{
    (void)pointer;
    struct seat *s = data;
    struct wayland_surface *left = s->ptr_left;
    if (left) {
        s->ptr_left = NULL;
        if (s->ptr_left_motion)
            push_pointer(s, left, YASL_PRIVATE_EVENT_POINTER_MOTION, (struct yasl_private_pointer_event){
                .pos = s->ptr_left_pos, .precise_x = s->ptr_left_precise.x,
                .precise_y = s->ptr_left_precise.y, .precise_position = true,
            });
        pointer_flush_presses(s, left);
        struct wayland_surface *root = surface_root(left);
        /* A popup and its ancestor share one root input queue, so a same-frame
         * transition between them keeps held buttons active. */
        bool same_root = s->pointer_focus && surface_root(s->pointer_focus) == root;
        bool saved_leave_ends_press = root->input.leave_ends_press;
        if (same_root) root->input.leave_ends_press = false;
        push_pointer(s, left, YASL_PRIVATE_EVENT_POINTER_LEAVE,
                     (struct yasl_private_pointer_event){.pos = s->ptr_left_pos});
        root->input.leave_ends_press = saved_leave_ends_press;
        if (!s->pointer_focus) seat_pointer_reset(s);
    }
    struct wayland_surface *w = s->pointer_focus;
    if (!w) { s->ptr_presses.n = 0; seat_clear_press_if_idle(s); return; }
    flush_pending_motion(s, w);
    pointer_flush_presses(s, NULL);
    pointer_frame_scroll(s, w);
    seat_clear_press_if_idle(s);
}

#ifdef WL_POINTER_AXIS_RELATIVE_DIRECTION_SINCE_VERSION
static void pointer_axis_relative_direction(void *d, struct wl_pointer *p, uint32_t a, uint32_t dir)
{ (void)d; (void)p; (void)a; (void)dir; }
#endif
#ifdef WL_POINTER_WARP_SINCE_VERSION
static void pointer_warp(void *d, struct wl_pointer *p, wl_fixed_t x, wl_fixed_t y)
{ (void)d; (void)p; (void)x; (void)y; }
#endif

const struct wl_pointer_listener pointer_listener = {
#ifdef WL_POINTER_AXIS_RELATIVE_DIRECTION_SINCE_VERSION
    .axis_relative_direction = pointer_axis_relative_direction,
#endif
#ifdef WL_POINTER_WARP_SINCE_VERSION
    .warp = pointer_warp,
#endif
    .enter = pointer_enter, .leave = pointer_leave, .motion = pointer_motion,
    .button = pointer_button, .axis = pointer_axis, .frame = pointer_frame,
    .axis_source = pointer_axis_source, .axis_stop = pointer_axis_stop,
    .axis_discrete = pointer_axis_discrete, .axis_value120 = pointer_axis_value120,
};

static void relative_motion(void *data, struct zwp_relative_pointer_v1 *pointer,
                            uint32_t utime_hi, uint32_t utime_lo, wl_fixed_t dx, wl_fixed_t dy,
                            wl_fixed_t dx_unaccel, wl_fixed_t dy_unaccel)
{
    (void)pointer; (void)dx; (void)dy;
    struct seat *s = data;
    struct wayland_surface *w = s->pointer_focus;
    /* Unlocked movement arrives as wl_pointer.motion; the queue derives its delta. */
    if (!w || !w->pointer_locked || w->lock_seat != s) return;
    s->event_time_ns = seat_time_us_to_ns(s, ((uint64_t)utime_hi << 32) | utime_lo);
    flush_pending_motion(s, w);
    /* A locked cursor reports unaccelerated device deltas instead of accelerated
     * surface motion; populating unaccel preserves exact values regardless of
     * surface scale. */
    push_pointer(s, w, YASL_PRIVATE_EVENT_POINTER_MOTION, (struct yasl_private_pointer_event){
        .pos = s->pointer_pos, .precise_x = s->pointer_precise.x,
        .precise_y = s->pointer_precise.y, .precise_position = true,
        .unaccel = {wl_fixed_to_double(dx_unaccel), wl_fixed_to_double(dy_unaccel)},
    });
}

const struct zwp_relative_pointer_v1_listener relative_pointer_listener = {
    .relative_motion = relative_motion,
};

static void pointer_locked(void *d, struct zwp_locked_pointer_v1 *l)
{ (void)l; struct wayland_surface *w = d; w->pointer_locked = true; surface_root(w)->input.relative = true; }

static void pointer_unlocked(void *d, struct zwp_locked_pointer_v1 *l)
{ (void)l; struct wayland_surface *w = d; w->pointer_locked = false; surface_root(w)->input.relative = false; }

static const struct zwp_locked_pointer_v1_listener locked_pointer_listener = {
    .locked = pointer_locked, .unlocked = pointer_unlocked,
};

/* A persistent lock re-engages each time the compositor focuses the surface. */
static void surface_lock_pointer(struct wayland_surface *w, struct seat *s)
{
    struct wayland_display *c = w->conn;
    if (!w->relative || w->pointer_lock || w->destroyed || !w->surface ||
        !s->pointer || !c->pointer_constraints) return;
    w->pointer_lock = zwp_pointer_constraints_v1_lock_pointer(
        c->pointer_constraints, w->surface, s->pointer, NULL,
        ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
    if (!w->pointer_lock) return;
    w->lock_seat = s;
    zwp_locked_pointer_v1_add_listener(w->pointer_lock, &locked_pointer_listener, w);
}

void surface_unlock_pointer(struct wayland_surface *w)
{
    if (!w->pointer_lock) return;
    zwp_locked_pointer_v1_destroy(w->pointer_lock);
    w->pointer_lock = NULL;
    w->lock_seat = NULL;
    if (w->pointer_locked) {
        w->pointer_locked = false;
        surface_root(w)->input.relative = false;
    }
}

void seat_lock_surfaces(struct seat *s)
{
    for (struct wayland_surface *w = s->conn->surfaces; w; w = w->conn_next)
        surface_lock_pointer(w, s);
}

void surface_lock_preferred(struct wayland_surface *w)
{
    struct wayland_display *c = w->conn;
    /* Prefer the seat that last delivered input; another seat takes the lock
     * when that seat loses its pointer. */
    struct seat *seat = c->active_seat && c->active_seat->pointer ? c->active_seat : NULL;
    for (struct seat *s = c->seats; s && !seat; s = s->next)
        if (s->pointer) seat = s;
    if (seat) surface_lock_pointer(w, seat);
}

bool wayland_surface_set_pointer_mode(struct yasl_surface *s, enum yasl_private_pointer_mode mode)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || !w->conn || w->destroyed) return false;
    struct wayland_display *c = w->conn;
    bool relative = mode == YASL_PRIVATE_POINTER_RELATIVE;
    if (relative && (!c->relative_pointer_mgr || !c->pointer_constraints)) return false;
    w->relative = relative;
    if (relative) surface_lock_preferred(w);
    else surface_unlock_pointer(w);
    for (struct seat *seat = c->seats; seat; seat = seat->next)
        seat_set_cursor(seat, w);
    return true;
}
