#include "internal.h"

static struct yasl_private_pointer_event tool_event(const struct seat *s)
{
    return (struct yasl_private_pointer_event){
        .device = s->tool && s->tool->eraser ? YASL_PRIVATE_PTR_DEV_ERASER : YASL_PRIVATE_PTR_DEV_PEN,
        .pen = s->pen,
    };
}

static void tool_emit_presses(struct seat *s, struct yasl_private_pointer_event like,
                              const struct pending_press *ev, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        struct pending_press p = ev[i];
        if (!p.surface) continue;
        s->tool_buttons = (s->tool_buttons & ~(1ull << p.button)) | ((uint64_t)!p.release << p.button);
        like.pos = p.pos; like.precise_x = p.precise.x; like.precise_y = p.precise.y;
        like.precise_position = true; like.button = (enum yasl_private_pointer_button)p.button;
        push_pointer_at(s, p.surface,
                        p.release ? YASL_PRIVATE_EVENT_POINTER_UP : YASL_PRIVATE_EVENT_POINTER_DOWN,
                        like, p.time_ns);
    }
}

static void tool_queue_press(struct seat *s, struct wayland_surface *w, int button, bool release)
{
    struct pending_press ev = {
        .surface = w, .pos = s->tool_pos, .precise = s->tool_precise,
        .time_ns = s->event_time_ns, .button = button, .release = release,
    };
    size_t prev = s->tool_presses.n;
    press_queue_push(&s->tool_presses, ev);
    if (s->tool_presses.n == prev) {
        struct yasl_private_pointer_event like = tool_event(s);
        tool_emit_presses(s, like, s->tool_presses.ev, s->tool_presses.n);
        s->tool_presses.n = 0;
        tool_emit_presses(s, like, &ev, 1);
    }
}

static void push_pen_sample(struct tablet_tool *tool, struct wayland_surface *w,
                            unsigned action, uint32_t changed)
{
    struct seat *s = tool->seat;
    if (!w) return;
    uint64_t buttons = s->tool_buttons;
    for (size_t i = 0; i < s->tool_presses.n; i++) {
        const struct pending_press *p = &s->tool_presses.ev[i];
        if (p->surface && p->button >= 0 && p->button < 32)
            buttons = (buttons & ~(1ull << p->button)) | ((uint64_t)!p->release << p->button);
    }
    if (action == YASL_PRIVATE_PEN_LEAVE || action == YASL_PRIVATE_PEN_CANCEL) buttons = 0;
    struct yasl_private_event ev = {
        .type = YASL_PRIVATE_EVENT_PEN, .surface = &w->base, .time_ns = s->event_time_ns,
        .pen = {
            .device_id = tool->device_id, .tool_id = tool->tool_id,
            .x = tool->x, .y = tool->y, .pressure = tool->pressure,
            .tilt_x = tool->tilt_x, .tilt_y = tool->tilt_y, .rotation = tool->rotation,
            .distance = tool->distance, .tangential = tool->tangential,
            .wheel_degrees = tool->wheel_degrees, .axes_valid = tool->axes_valid,
            .axes_changed = changed, .buttons = (uint32_t)buttons,
            .changed_button = tool->changed_button, .in_contact = tool->in_contact,
            .tool = tool->kind, .action = action,
        },
    };
    input_queue_push(&surface_root(w)->input, &ev);
}

static void pen_action_push(struct tablet_tool *tool, unsigned action, unsigned button)
{
    if (tool->pending_action_count == 8) {
        memmove(tool->pending_actions, tool->pending_actions + 1, 7);
        memmove(tool->pending_buttons, tool->pending_buttons + 1, 7);
        memmove(tool->pending_contacts, tool->pending_contacts + 1, 7 * sizeof(bool));
        tool->pending_action_count--;
    }
    unsigned i = tool->pending_action_count++;
    tool->pending_actions[i] = (uint8_t)action;
    tool->pending_buttons[i] = (uint8_t)button;
    tool->pending_contacts[i] = tool->in_contact;
}

static void tablet_tool_proximity_in(void *data, struct zwp_tablet_tool_v2 *tool, uint32_t serial,
                                     struct zwp_tablet_v2 *tablet, struct wl_surface *surface)
{
    (void)tool;
    struct tablet_tool *t = data;
    struct seat *s = t->seat;
    struct wayland_surface *w = surface ? (struct wayland_surface *)wl_surface_get_user_data(surface) : NULL;
    s->tablet_focus = w; s->tool = t;
    t->device_id = 0;
    for (struct tablet_device *dev = s->tablet_devices; dev; dev = dev->next)
        if (dev->proxy == tablet) { t->device_id = dev->id; break; }
    t->pen_in_proximity = true; t->in_contact = false; t->awaiting_motion = true;
    t->pending_action_count = 0; t->axes_changed = 0; t->proximity_serial = serial;
    t->pressure = t->tilt_x = t->tilt_y = t->rotation = t->distance = 0;
    t->tangential = t->wheel_degrees = t->x = t->y = 0;
    pen_action_push(t, YASL_PRIVATE_PEN_ENTER, 0);
    s->tool_buttons = 0; s->tool_motion = false;
    s->tool_pos = (struct yasl_private_vector2i){0};
    s->tool_precise = (struct yasl_private_vector2d){0};
    s->pen = (struct yasl_private_pointer_pen){0};
    if (!w) return;
    if (s->conn->cursor_shape_mgr && !t->shape_dev)
        t->shape_dev = wp_cursor_shape_manager_v1_get_tablet_tool_v2(s->conn->cursor_shape_mgr, t->proxy);
    tool_set_cursor(t, w->cursor);
}

static void tablet_tool_proximity_out(void *data, struct zwp_tablet_tool_v2 *tool)
{
    (void)tool;
    struct tablet_tool *t = data;
    struct seat *s = t->seat;
    struct wayland_surface *w = s->tablet_focus;
    if (w) {
        t->in_contact = false; t->pressure = 0;
        push_pen_sample(t, w, YASL_PRIVATE_PEN_LEAVE, 0);
        tool_emit_presses(s, tool_event(s), s->tool_presses.ev, s->tool_presses.n);
        s->pen.pressure = 0;
        struct yasl_private_pointer_event ev = tool_event(s);
        ev.pos = s->tool_pos;
        push_pointer(s, w, YASL_PRIVATE_EVENT_POINTER_LEAVE, ev);
    }
    s->tool_presses.n = 0; s->tablet_focus = NULL; s->tool = NULL;
    s->tool_motion = false; s->tool_wheel = 0; s->tool_buttons = 0;
    t->proximity_serial = 0; t->pen_in_proximity = t->in_contact = t->awaiting_motion = false;
    seat_clear_press_if_idle(s);
}

static void tablet_tool_down(void *data, struct zwp_tablet_tool_v2 *tool, uint32_t serial)
{
    (void)tool;
    struct tablet_tool *t = data;
    struct seat *s = t->seat;
    struct wayland_surface *w = s->tablet_focus;
    if (!w) return;
    seat_note_input(s, serial);
    seat_note_press(s, serial);
    s->press_serial = serial; s->press_surface = w;
    tool_queue_press(s, w, 0, false);
    t->in_contact = true;
    pen_action_push(t, YASL_PRIVATE_PEN_DOWN, 0);
}

static void tablet_tool_up(void *data, struct zwp_tablet_tool_v2 *tool)
{
    (void)tool;
    struct tablet_tool *t = data;
    struct seat *s = t->seat;
    struct wayland_surface *w = s->tablet_focus;
    if (!w) return;
    s->pen.pressure = 0; t->pressure = 0; t->in_contact = false;
    tool_queue_press(s, w, 0, true);
    pen_action_push(t, YASL_PRIVATE_PEN_UP, 0);
    t->axes_changed |= YASL_PRIVATE_PEN_PRESSURE;
    seat_clear_press_if_idle(s);
}

static void tablet_tool_motion(void *data, struct zwp_tablet_tool_v2 *tool, wl_fixed_t x, wl_fixed_t y)
{
    (void)tool;
    struct tablet_tool *t = data;
    struct seat *s = t->seat;
    struct wayland_surface *w = s->tablet_focus;
    if (!w) return;
    s->tool_precise = device_precise(w, x, y);
    s->tool_pos = device_round(s->tool_precise);
    t->x = s->tool_precise.x; t->y = s->tool_precise.y;
    t->awaiting_motion = false; s->tool_motion = true;
}

static void tablet_tool_button(void *data, struct zwp_tablet_tool_v2 *tool,
                               uint32_t serial, uint32_t button, uint32_t state)
{
    (void)tool;
    struct tablet_tool *t = data;
    struct seat *s = t->seat;
    struct wayland_surface *w = s->tablet_focus;
    if (!w) return;
    seat_note_input(s, serial);
    int b = button == BTN_STYLUS ? 2 : button == BTN_STYLUS2 ? 1 : button == BTN_STYLUS3 ? 3 : -1;
    if (b < 0) return;
    tool_queue_press(s, w, b, state == ZWP_TABLET_TOOL_V2_BUTTON_STATE_RELEASED);
    pen_action_push(t, YASL_PRIVATE_PEN_BUTTON, (unsigned)b);
}

static void tool_axis_mark(struct tablet_tool *t, uint32_t bit, bool motion)
{
    t->axes_valid |= bit; t->axes_changed |= bit;
    if (motion && !t->awaiting_motion) t->seat->tool_motion = true;
}

static int8_t tilt_degrees(wl_fixed_t v)
{
    double d = wl_fixed_to_double(v);
    return (int8_t)(d < -90 ? -90 : d > 90 ? 90 : lround(d));
}

static void tool_pressure(void *d, struct zwp_tablet_tool_v2 *t, uint32_t v)
{
    (void)t; struct tablet_tool *owned = d;
    uint32_t clamped = v > 65535 ? 65535 : v;
    owned->seat->pen.pressure = (uint16_t)clamped;
    owned->pressure = (double)clamped / 65535.0;
    tool_axis_mark(owned, YASL_PRIVATE_PEN_PRESSURE, true);
}

static void tool_tilt(void *d, struct zwp_tablet_tool_v2 *t, wl_fixed_t x, wl_fixed_t y)
{
    (void)t; struct tablet_tool *owned = d;
    owned->seat->pen.tilt_x = tilt_degrees(x); owned->seat->pen.tilt_y = tilt_degrees(y);
    owned->tilt_x = wl_fixed_to_double(x); owned->tilt_y = wl_fixed_to_double(y);
    tool_axis_mark(owned, YASL_PRIVATE_PEN_TILT, true);
}

static void tool_wheel(void *d, struct zwp_tablet_tool_v2 *t, wl_fixed_t deg, int32_t clicks)
{
    (void)t; struct tablet_tool *owned = d;
    owned->seat->tool_wheel += clicks;
    owned->wheel_degrees += wl_fixed_to_double(deg);
    tool_axis_mark(owned, YASL_PRIVATE_PEN_WHEEL, false);
}

static void tool_distance(void *d, struct zwp_tablet_tool_v2 *t, uint32_t v)
{ (void)t; struct tablet_tool *o = d; o->distance = (double)(v > 65535 ? 65535 : v) / 65535.0; tool_axis_mark(o, YASL_PRIVATE_PEN_DISTANCE, false); }

static void tool_rotation(void *d, struct zwp_tablet_tool_v2 *t, wl_fixed_t deg)
{ (void)t; struct tablet_tool *o = d; o->rotation = wl_fixed_to_double(deg); tool_axis_mark(o, YASL_PRIVATE_PEN_ROTATION, false); }

static void tool_slider(void *d, struct zwp_tablet_tool_v2 *t, int32_t pos)
{ (void)t; struct tablet_tool *o = d; double v = pos / 65535.0; o->tangential = v < -1 ? -1 : v > 1 ? 1 : v; tool_axis_mark(o, YASL_PRIVATE_PEN_TANGENTIAL, false); }

static void tool_frame(void *d, struct zwp_tablet_tool_v2 *t, uint32_t time)
{
    (void)t;
    struct tablet_tool *owned = d;
    struct seat *s = owned->seat;
    struct wayland_surface *w = s->tablet_focus;
    s->event_time_ns = seat_time_ms_to_ns(s, time);
    if (!w) { s->tool_presses.n = 0; s->tool_wheel = 0; return; }
    struct yasl_private_pointer_event like = tool_event(s);
    if (owned->pending_action_count) {
        unsigned actions = owned->pending_action_count;
        bool contact = owned->in_contact;
        for (unsigned i = 0; i < actions; i++) {
            owned->changed_button = owned->pending_buttons[i];
            owned->in_contact = owned->pending_contacts[i];
            push_pen_sample(owned, w, owned->pending_actions[i],
                            i + 1 == actions ? owned->axes_changed : 0);
        }
        owned->in_contact = contact; owned->pending_action_count = 0;
        owned->axes_changed = owned->changed_button = 0;
    } else if (s->tool_motion || owned->axes_changed) {
        push_pen_sample(owned, w, YASL_PRIVATE_PEN_MOVE, owned->axes_changed);
        owned->axes_changed = owned->changed_button = 0;
    }
    if (s->tool_motion) {
        struct yasl_private_pointer_event ev = like;
        ev.pos = s->tool_pos; ev.precise_x = s->tool_precise.x;
        ev.precise_y = s->tool_precise.y; ev.precise_position = true;
        push_pointer(s, w, YASL_PRIVATE_EVENT_POINTER_MOTION, ev);
        s->tool_motion = false;
    }
    tool_emit_presses(s, like, s->tool_presses.ev, s->tool_presses.n);
    s->tool_presses.n = 0;
    if (s->tool_wheel) {
        struct yasl_private_pointer_event ev = like;
        ev.pos = s->tool_pos; ev.scroll.y = s->tool_wheel;
        push_pointer(s, w, YASL_PRIVATE_EVENT_POINTER_SCROLL, ev);
        s->tool_wheel = 0;
    }
}

static void tablet_tool_removed(void *data, struct zwp_tablet_tool_v2 *tool)
{
    struct tablet_tool *t = data;
    struct seat *s = t->seat;
    if (s->tool == t) tablet_tool_proximity_out(t, tool);
    struct tablet_tool **link = &s->tablet_tools;
    while (*link && *link != t) link = &(*link)->next;
    if (*link) *link = t->next;
    if (t->shape_dev) wp_cursor_shape_device_v1_destroy(t->shape_dev);
    zwp_tablet_tool_v2_destroy(tool);
    free(t);
}

static void tool_type(void *d, struct zwp_tablet_tool_v2 *t, uint32_t type)
{
    (void)t;
    struct tablet_tool *tool = d;
    static const uint8_t kinds[] = {
        [ZWP_TABLET_TOOL_V2_TYPE_PEN - 0x140] = 1, [ZWP_TABLET_TOOL_V2_TYPE_ERASER - 0x140] = 2,
        [ZWP_TABLET_TOOL_V2_TYPE_BRUSH - 0x140] = 3, [ZWP_TABLET_TOOL_V2_TYPE_AIRBRUSH - 0x140] = 4,
        [ZWP_TABLET_TOOL_V2_TYPE_PENCIL - 0x140] = 5,
    };
    tool->eraser = type == ZWP_TABLET_TOOL_V2_TYPE_ERASER;
    uint32_t idx = type - 0x140;
    tool->kind = idx < sizeof(kinds) ? kinds[idx] : 0;
}

static void tool_capability(void *d, struct zwp_tablet_tool_v2 *t, uint32_t cap)
{
    (void)t;
    struct tablet_tool *tool = d;
    static const uint32_t axes[] = {
        [ZWP_TABLET_TOOL_V2_CAPABILITY_TILT] = YASL_PRIVATE_PEN_TILT,
        [ZWP_TABLET_TOOL_V2_CAPABILITY_PRESSURE] = YASL_PRIVATE_PEN_PRESSURE,
        [ZWP_TABLET_TOOL_V2_CAPABILITY_DISTANCE] = YASL_PRIVATE_PEN_DISTANCE,
        [ZWP_TABLET_TOOL_V2_CAPABILITY_ROTATION] = YASL_PRIVATE_PEN_ROTATION,
        [ZWP_TABLET_TOOL_V2_CAPABILITY_SLIDER] = YASL_PRIVATE_PEN_TANGENTIAL,
        [ZWP_TABLET_TOOL_V2_CAPABILITY_WHEEL] = YASL_PRIVATE_PEN_WHEEL,
    };
    if (cap < 32) tool->capability_mask |= 1u << cap;
    if (cap < sizeof(axes) / sizeof(axes[0])) tool->axes_valid |= axes[cap];
}

static void tool_hardware_serial(void *d, struct zwp_tablet_tool_v2 *t, uint32_t hi, uint32_t lo)
{ (void)t; uint64_t id = ((uint64_t)hi << 32) | lo; if (id) ((struct tablet_tool *)d)->tool_id = id; }
static void tool_hardware_id_wacom(void *d, struct zwp_tablet_tool_v2 *t, uint32_t h, uint32_t l) { (void)d; (void)t; (void)h; (void)l; }
static void tool_done(void *d, struct zwp_tablet_tool_v2 *t) { (void)d; (void)t; }

static const struct zwp_tablet_tool_v2_listener tablet_tool_listener = {
    .type = tool_type, .hardware_serial = tool_hardware_serial,
    .hardware_id_wacom = tool_hardware_id_wacom, .capability = tool_capability,
    .done = tool_done, .removed = tablet_tool_removed,
    .proximity_in = tablet_tool_proximity_in, .proximity_out = tablet_tool_proximity_out,
    .down = tablet_tool_down, .up = tablet_tool_up, .motion = tablet_tool_motion,
    .pressure = tool_pressure, .distance = tool_distance, .tilt = tool_tilt,
    .rotation = tool_rotation, .slider = tool_slider, .wheel = tool_wheel,
    .button = tablet_tool_button, .frame = tool_frame,
};

static void tablet_name(void *d, struct zwp_tablet_v2 *t, const char *n) { (void)d; (void)t; (void)n; }
static void tablet_id(void *d, struct zwp_tablet_v2 *t, uint32_t v, uint32_t p) { (void)d; (void)t; (void)v; (void)p; }
static void tablet_path(void *d, struct zwp_tablet_v2 *t, const char *p) { (void)d; (void)t; (void)p; }
static void tablet_done(void *d, struct zwp_tablet_v2 *t) { (void)d; (void)t; }
static void tablet_bustype(void *d, struct zwp_tablet_v2 *t, uint32_t b) { (void)d; (void)t; (void)b; }
static void tablet_removed(void *data, struct zwp_tablet_v2 *tablet)
{
    struct tablet_device **link = &((struct seat *)data)->tablet_devices;
    while (*link && (*link)->proxy != tablet) link = &(*link)->next;
    if (*link) { struct tablet_device *rm = *link; *link = rm->next; free(rm); }
    zwp_tablet_v2_destroy(tablet);
}
static const struct zwp_tablet_v2_listener tablet_listener = {
    .name = tablet_name, .id = tablet_id, .path = tablet_path,
    .done = tablet_done, .removed = tablet_removed, .bustype = tablet_bustype,
};

/* YASL does not use pad groups; destroy the client-owned proxy here to avoid leaks. */
static void tablet_pad_group(void *d, struct zwp_tablet_pad_v2 *p, struct zwp_tablet_pad_group_v2 *g) { (void)d; (void)p; zwp_tablet_pad_group_v2_destroy(g); }
static void tablet_pad_path(void *d, struct zwp_tablet_pad_v2 *p, const char *s) { (void)d; (void)p; (void)s; }
static void tablet_pad_buttons(void *d, struct zwp_tablet_pad_v2 *p, uint32_t n) { (void)d; (void)p; (void)n; }
static void tablet_pad_done(void *d, struct zwp_tablet_pad_v2 *p) { (void)d; (void)p; }
static void tablet_pad_button(void *d, struct zwp_tablet_pad_v2 *p, uint32_t t, uint32_t b, uint32_t s) { (void)d; (void)p; (void)t; (void)b; (void)s; }
static void tablet_pad_enter(void *d, struct zwp_tablet_pad_v2 *p, uint32_t se, struct zwp_tablet_v2 *t, struct wl_surface *sf) { (void)d; (void)p; (void)se; (void)t; (void)sf; }
static void tablet_pad_leave(void *d, struct zwp_tablet_pad_v2 *p, uint32_t se, struct wl_surface *sf) { (void)d; (void)p; (void)se; (void)sf; }
static void tablet_pad_removed(void *data, struct zwp_tablet_pad_v2 *pad)
{
    struct tablet_pad **link = &((struct seat *)data)->tablet_pads;
    while (*link && (*link)->proxy != pad) link = &(*link)->next;
    if (*link) { struct tablet_pad *rm = *link; *link = rm->next; free(rm); }
    zwp_tablet_pad_v2_destroy(pad);
}
static const struct zwp_tablet_pad_v2_listener tablet_pad_listener = {
    .group = tablet_pad_group, .path = tablet_pad_path, .buttons = tablet_pad_buttons,
    .done = tablet_pad_done, .button = tablet_pad_button, .enter = tablet_pad_enter,
    .leave = tablet_pad_leave, .removed = tablet_pad_removed,
};

void seat_destroy_tablet(struct seat *s)
{
    while (s->tablet_tools) tablet_tool_removed(s->tablet_tools, s->tablet_tools->proxy);
    while (s->tablet_pads) tablet_pad_removed(s, s->tablet_pads->proxy);
    while (s->tablet_devices) tablet_removed(s, s->tablet_devices->proxy);
    if (s->tablet_seat) { zwp_tablet_seat_v2_destroy(s->tablet_seat); s->tablet_seat = NULL; }
    press_queue_clear(&s->tool_presses);
}

static void tablet_seat_tablet_added(void *d, struct zwp_tablet_seat_v2 *ts, struct zwp_tablet_v2 *tablet)
{
    (void)ts; struct seat *s = d;
    struct tablet_device *o = calloc(1, sizeof(*o));
    if (!o) { zwp_tablet_v2_destroy(tablet); return; }
    o->proxy = tablet; o->id = ++s->conn->next_tool_id; o->next = s->tablet_devices; s->tablet_devices = o;
    zwp_tablet_v2_add_listener(tablet, &tablet_listener, s);
}

static void tablet_seat_tool_added(void *d, struct zwp_tablet_seat_v2 *ts, struct zwp_tablet_tool_v2 *tool)
{
    (void)ts; struct seat *s = d;
    struct tablet_tool *o = calloc(1, sizeof(*o));
    if (!o) { zwp_tablet_tool_v2_destroy(tool); return; }
    o->proxy = tool; o->seat = s; o->tool_id = ++s->conn->next_tool_id; o->next = s->tablet_tools; s->tablet_tools = o;
    zwp_tablet_tool_v2_add_listener(tool, &tablet_tool_listener, o);
}

static void tablet_seat_pad_added(void *d, struct zwp_tablet_seat_v2 *ts, struct zwp_tablet_pad_v2 *pad)
{
    (void)ts; struct seat *s = d;
    struct tablet_pad *o = calloc(1, sizeof(*o));
    if (!o) { zwp_tablet_pad_v2_destroy(pad); return; }
    o->proxy = pad; o->next = s->tablet_pads; s->tablet_pads = o;
    zwp_tablet_pad_v2_add_listener(pad, &tablet_pad_listener, s);
}

const struct zwp_tablet_seat_v2_listener tablet_seat_listener = {
    .tablet_added = tablet_seat_tablet_added, .tool_added = tablet_seat_tool_added,
    .pad_added = tablet_seat_pad_added,
};
