#include "internal.h"

#define SCROLL_PX_PER_LINE 10.0

static struct touch_point *touch_find(struct seat *s, int32_t id)
{
    for (int i = 0; i < SEAT_TOUCH_POINTS; i++)
        if (s->touch_points[i].active && s->touch_points[i].id == id)
            return &s->touch_points[i];
    return NULL;
}

static struct yasl_private_vector2i touch_pos(const struct touch_point *p)
{
    double scale = p->surface->scale_factor;
    return (struct yasl_private_vector2i){
        .x = (int)lrint(p->x * scale), .y = (int)lrint(p->y * scale),
    };
}

static void touch_report(struct seat *s, struct touch_point *p, int button,
                         enum yasl_private_event_type type)
{
    push_pointer(s, p->surface, type, (struct yasl_private_pointer_event){
        .pos = touch_pos(p),
        .button = (enum yasl_private_pointer_button)button,
        .device = YASL_PRIVATE_PTR_DEV_TOUCH,
    });
}

static void touch_down(void *data, struct wl_touch *touch, uint32_t serial, uint32_t time,
                       struct wl_surface *surface, int32_t id, wl_fixed_t x, wl_fixed_t y)
{
    (void)touch;
    struct seat *s = data;
    s->event_time_ns = seat_time_ms_to_ns(s, time);
    struct wayland_surface *w = surface ?
        (struct wayland_surface *)wl_surface_get_user_data(surface) : NULL;
    if (!w || touch_find(s, id)) return;
    struct touch_point *p = NULL;
    for (int i = 0; i < SEAT_TOUCH_POINTS && !p; i++)
        if (!s->touch_points[i].active)
            p = &s->touch_points[i];
    if (!p) return;
    seat_note_input(s, serial);
    seat_note_press(s, serial);
    s->press_serial = serial;
    s->press_surface = w;
    *p = (struct touch_point){
        .surface = w, .id = id, .active = true, .down = true,
        .x = wl_fixed_to_double(x), .y = wl_fixed_to_double(y),
    };
}

static void touch_up(void *data, struct wl_touch *touch, uint32_t serial, uint32_t time, int32_t id)
{
    (void)touch; (void)serial;
    struct seat *s = data;
    s->event_time_ns = seat_time_ms_to_ns(s, time);
    struct touch_point *p = touch_find(s, id);
    if (p) p->up = true;
}

static void touch_motion(void *data, struct wl_touch *touch, uint32_t time, int32_t id,
                         wl_fixed_t x, wl_fixed_t y)
{
    (void)touch;
    struct seat *s = data;
    s->event_time_ns = seat_time_ms_to_ns(s, time);
    struct touch_point *p = touch_find(s, id);
    if (!p) return;
    p->x = wl_fixed_to_double(x);
    p->y = wl_fixed_to_double(y);
    p->moved = true;
}

static void touch_frame(void *data, struct wl_touch *touch)
{
    (void)touch;
    struct seat *s = data;
    for (int i = 0; i < SEAT_TOUCH_POINTS; i++) {
        struct touch_point *p = &s->touch_points[i];
        if (!p->active) continue;
        if (p->down && !s->touch_primary && !s->touch_scrolling) {
            s->touch_primary = p;
            s->touch_pressed = true;
            touch_report(s, p, 0, YASL_PRIVATE_EVENT_POINTER_DOWN);
            break;
        }
    }
    struct touch_point *primary = s->touch_primary;
    struct wayland_surface *primary_surface = primary ? primary->surface : NULL;
    int surface_active_n = 0;
    double centroid_sum = 0;
    for (int i = 0; i < SEAT_TOUCH_POINTS; i++) {
        struct touch_point *p = &s->touch_points[i];
        if (!p->active || p->up) continue;
        if (primary_surface && p->surface == primary_surface) {
            centroid_sum += p->y;
            surface_active_n++;
        }
    }
    if (primary && !s->touch_scrolling && surface_active_n >= 2) {
        if (s->touch_pressed)
            touch_report(s, primary, 0, YASL_PRIVATE_EVENT_POINTER_UP);
        s->touch_pressed = false;
        s->touch_scrolling = true;
        s->touch_scroll_y = centroid_sum / surface_active_n;
    } else if (s->touch_scrolling && primary && surface_active_n >= 2) {
        double y = centroid_sum / surface_active_n;
        double dy = y - s->touch_scroll_y;
        s->touch_scroll_y = y;
        if (dy != 0.0) {
            push_pointer(s, primary->surface, YASL_PRIVATE_EVENT_POINTER_SCROLL,
                         (struct yasl_private_pointer_event){
                             .pos = touch_pos(primary),
                             .scroll = {0, -dy / SCROLL_PX_PER_LINE},
                             .device = YASL_PRIVATE_PTR_DEV_TOUCH,
                         });
        }
    } else if (primary && primary->moved && s->touch_pressed) {
        touch_report(s, primary, 0, YASL_PRIVATE_EVENT_POINTER_MOTION);
    }
    int remaining_n = 0;
    for (int i = 0; i < SEAT_TOUCH_POINTS; i++) {
        struct touch_point *p = &s->touch_points[i];
        if (!p->active) continue;
        if (p->up) {
            if (p == s->touch_primary) {
                if (s->touch_pressed)
                    touch_report(s, p, 0, YASL_PRIVATE_EVENT_POINTER_UP);
                s->touch_pressed = false;
                s->touch_primary = NULL;
            }
            *p = (struct touch_point){0};
        } else {
            p->down = p->moved = false;
            remaining_n++;
        }
    }
    if (remaining_n == 0 || (primary_surface && surface_active_n == 0))
        s->touch_scrolling = false;
    seat_clear_press_if_idle(s);
}

static void touch_cancel(void *data, struct wl_touch *touch)
{
    (void)touch;
    struct seat *s = data;
    if (s->touch_primary && s->touch_pressed)
        touch_report(s, s->touch_primary, 0, YASL_PRIVATE_EVENT_POINTER_UP);
    memset(s->touch_points, 0, sizeof(s->touch_points));
    s->touch_primary = NULL;
    s->touch_pressed = s->touch_scrolling = false;
    seat_clear_press_if_idle(s);
}

static void touch_shape(void *d, struct wl_touch *t, int32_t id, wl_fixed_t maj, wl_fixed_t min)
{ (void)d; (void)t; (void)id; (void)maj; (void)min; }
static void touch_orientation(void *d, struct wl_touch *t, int32_t id, wl_fixed_t o)
{ (void)d; (void)t; (void)id; (void)o; }

const struct wl_touch_listener touch_listener = {
    .shape = touch_shape, .orientation = touch_orientation,
    .down = touch_down, .up = touch_up, .motion = touch_motion,
    .frame = touch_frame, .cancel = touch_cancel,
};
