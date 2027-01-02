#include "internal.h"

#define RELEASE_WL(p, type, ver) do { \
    if (p) { if (type##_get_version(p) >= (ver)) type##_release(p); else type##_destroy(p); (p) = NULL; } \
} while (0)

void seat_note_input(struct seat *s, uint32_t serial)
{
    s->input_serial = serial;
    s->conn->active_seat = s;
}

/* wayland.xml defines 32-bit millisecond timestamps with an unspecified base
 * that wraps every 2^32 ms, and relative-pointer-unstable-v1.xml defines
 * 64-bit microsecond timestamps with an unspecified base. YASL anchors each
 * seat stream to CLOCK_MONOTONIC to preserve compositor inter-event deltas
 * across 32-bit wraparound and re-anchors on large clock discontinuities. */
#define SEAT_TIME_MAX_DRIFT_NS 60000000000ull

static uint64_t seat_time_advance(uint64_t last_mono_ns, int64_t dns, uint64_t now)
{
    uint64_t candidate;
    if (dns < 0) {
        uint64_t mag = (uint64_t)(-(dns + 1)) + 1ull;
        if (mag >= last_mono_ns) return now;
        candidate = last_mono_ns - mag;
    } else {
        if ((uint64_t)dns > UINT64_MAX - last_mono_ns) return now;
        candidate = last_mono_ns + (uint64_t)dns;
    }
    uint64_t diff = candidate >= now ? candidate - now : now - candidate;
    return diff > SEAT_TIME_MAX_DRIFT_NS ? now : candidate;
}

uint64_t seat_time_ms_to_ns(struct seat *s, uint32_t time_ms)
{
    if (!s || time_ms == 0) return 0;
    uint64_t now = yasl_private_loop_now_ns();
    if (!s->has_ms_epoch) {
        s->has_ms_epoch = true;
        s->last_ms = time_ms;
        s->last_ms_mono_ns = now;
        return now;
    }
    int32_t dms = (int32_t)(time_ms - s->last_ms);
    int64_t dns = (int64_t)dms * 1000000ll;
    s->last_ms = time_ms;
    s->last_ms_mono_ns = seat_time_advance(s->last_ms_mono_ns, dns, now);
    return s->last_ms_mono_ns;
}

uint64_t seat_time_us_to_ns(struct seat *s, uint64_t time_us)
{
    if (!s || time_us == 0) return 0;
    uint64_t now = yasl_private_loop_now_ns();
    if (!s->has_us_epoch) {
        s->has_us_epoch = true;
        s->last_us = time_us;
        s->last_us_mono_ns = now;
        return now;
    }
    int64_t dus = (int64_t)(time_us - s->last_us);
    s->last_us = time_us;
    if (dus > INT64_MAX / 1000 || dus < INT64_MIN / 1000) {
        s->last_us_mono_ns = now;
        return now;
    }
    s->last_us_mono_ns = seat_time_advance(s->last_us_mono_ns, dus * 1000ll, now);
    return s->last_us_mono_ns;
}

static bool seat_has_held_press(const struct seat *s)
{
    if (!s) return false;
    if (s->pointer_buttons != 0 || (s->tool && s->tool->in_contact)) return true;
    /* Touch contact counts as a held press; touch_down records its serial. */
    for (int i = 0; i < SEAT_TOUCH_POINTS; i++)
        if (s->touch_points[i].active) return true;
    return false;
}

void seat_note_press(struct seat *s, uint32_t serial)
{
    if (!seat_has_held_press(s)) s->grab_serial = serial;
}

uint32_t seat_held_press_serial(const struct seat *s)
{
    return seat_has_held_press(s) ? s->press_serial : 0;
}

/* The seat whose held press on the root of `surface` supplies an implicit-grab
 * serial, preferring the seat that last delivered input. */
struct seat *seat_with_held_press(struct wayland_display *c, struct wayland_surface *surface)
{
    if (!c || !surface) return NULL;
    struct wayland_surface *root = surface_root(surface);
    struct seat *active = c->active_seat ? c->active_seat : c->seats;
    if (active && active->proxy && seat_held_press_serial(active) &&
        surface_root(active->press_surface) == root)
        return active;
    for (struct seat *s = c->seats; s; s = s->next)
        if (s->proxy && seat_held_press_serial(s) && surface_root(s->press_surface) == root)
            return s;
    return NULL;
}

void seat_clear_press_if_idle(struct seat *s)
{
    if (!seat_has_held_press(s)) { s->press_surface = NULL; s->press_serial = 0; }
}

void push_pointer_at(struct seat *s, struct wayland_surface *w, enum yasl_private_event_type type,
                     struct yasl_private_pointer_event ev, uint64_t time_ns)
{
    ev.mods = (uint32_t)seat_modifiers(s);
    struct yasl_private_event input_ev = {
        .type = type, .surface = &w->base, .pointer = ev, .time_ns = time_ns,
    };
    input_queue_push(&surface_root(w)->input, &input_ev);
}

void push_pointer(struct seat *s, struct wayland_surface *w,
                  enum yasl_private_event_type type, struct yasl_private_pointer_event ev)
{
    push_pointer_at(s, w, type, ev, s->event_time_ns);
}

static void clipboard_received(const char *text, size_t len, const char *drop_mime,
                               struct wl_surface *on, struct yasl_private_vector2d drop_pos,
                               uint64_t request_id,
                               enum yasl_private_transfer_status status, void *ud)
{
    (void)ud;
    struct wayland_surface *w = on ? (struct wayland_surface *)wl_surface_get_user_data(on) : NULL;
    if (drop_mime) w = surface_root(w);
    if (!w || w->closed || w->destroyed) return;
    if (!drop_mime) {
        yasl_private_surface_complete_paste(&w->base, request_id, status, text, len);
        return;
    }
    if (status != YASL_PRIVATE_TRANSFER_OK) return;
    struct yasl_private_event ev = {
        .surface = &w->base, .type = YASL_PRIVATE_EVENT_DROP,
        .text = {
            .data = text, .len = len,
            .pos = {(int)lround(drop_pos.x * w->scale_factor),
                    (int)lround(drop_pos.y * w->scale_factor)},
        },
    };
    snprintf(ev.text.mime, sizeof(ev.text.mime), "%s", drop_mime);
    input_queue_push(&w->input, &ev);
}

static void clipboard_drag(enum yasl_private_drag_event ev, struct wl_surface *on,
                           double x, double y, void *ud)
{ conn_drag_target(((struct seat *)ud)->conn, ev, on, x, y); }

static void clipboard_drop_hover(enum yasl_private_drop_event ev, struct wl_surface *on,
                                 double x, double y, const char *mime, void *ud)
{ conn_drop_target(((struct seat *)ud)->conn, ev, on, x, y, mime); }

void seat_clipboard_ensure(struct seat *s)
{
    struct wayland_display *c = s->conn;
    if (!c->data_manager || !s->proxy) return;
    if (!s->clipboard) {
        s->clipboard = clipboard_create(c->wl, c->data_manager, s->proxy,
                                        c->loop, clipboard_received, s);
        if (!s->clipboard) return;
        clipboard_set_drag_handler(s->clipboard, clipboard_drag, s);
        clipboard_set_drop_handler(s->clipboard, clipboard_drop_hover, s);
    }
    if (c->primary_selection_mgr)
        clipboard_set_primary_manager(s->clipboard, c->primary_selection_mgr);
}

static void seat_drop_pointer(struct seat *s)
{
    struct wayland_display *c = s->conn;
    bool unlocked = false;
    for (struct wayland_surface *w = c->surfaces; w; w = w->conn_next)
        if (w->lock_seat == s) { surface_unlock_pointer(w); unlocked = true; }
    if (s->relative_pointer) { zwp_relative_pointer_v1_destroy(s->relative_pointer); s->relative_pointer = NULL; }
    if (s->cursor_shape_dev) { wp_cursor_shape_device_v1_destroy(s->cursor_shape_dev); s->cursor_shape_dev = NULL; }
    RELEASE_WL(s->pointer, wl_pointer, WL_POINTER_RELEASE_SINCE_VERSION);
    seat_pointer_reset(s);
    s->pointer_focus = s->ptr_left = NULL;
    s->ptr_presses.n = 0;
    for (struct seat *o = c->seats; unlocked && o; o = o->next)
        if (o != s && o->pointer) seat_lock_surfaces(o);
}

static void seat_drop_keyboard(struct seat *s)
{
    keyboard_repeat_stop(s);
    keyboard_text_reset(s);
    RELEASE_WL(s->keyboard, wl_keyboard, WL_KEYBOARD_RELEASE_SINCE_VERSION);
    s->repeat_rate = 0;
    struct wayland_surface *w = s->keyboard_focus;
    s->keyboard_focus = NULL;
    if (w && !s->focus_leaving) s->focus_leaving = w;
}

static void seat_drop_touch(struct seat *s)
{
    if (!s->touch) return;
    touch_listener.cancel(s, s->touch);
    RELEASE_WL(s->touch, wl_touch, WL_TOUCH_RELEASE_SINCE_VERSION);
}

void seat_ensure_text_input(struct seat *s)
{
    if (!s || !s->conn->text_input_mgr || s->text_input || !s->proxy) return;
    s->text_input = zwp_text_input_manager_v3_get_text_input(s->conn->text_input_mgr, s->proxy);
    if (s->text_input) zwp_text_input_v3_add_listener(s->text_input, &text_input_listener, s);
}

static void seat_capabilities(void *data, struct wl_seat *proxy, uint32_t caps)
{
    struct seat *s = data;
    struct wayland_display *c = s->conn;
    if (caps & WL_SEAT_CAPABILITY_KEYBOARD) {
        if (!s->keyboard && (s->keyboard = wl_seat_get_keyboard(proxy))) {
            wl_keyboard_add_listener(s->keyboard, &keyboard_listener, s);
            if (wl_keyboard_get_version(s->keyboard) < WL_KEYBOARD_REPEAT_INFO_SINCE_VERSION) {
                s->repeat_rate = 25; s->repeat_delay = 600;
            }
        }
    } else if (s->keyboard) {
        seat_drop_keyboard(s);
    }
    if (caps & WL_SEAT_CAPABILITY_POINTER) {
        if (!s->pointer && (s->pointer = wl_seat_get_pointer(proxy))) {
            wl_pointer_add_listener(s->pointer, &pointer_listener, s);
            if (c->cursor_shape_mgr)
                s->cursor_shape_dev = wp_cursor_shape_manager_v1_get_pointer(c->cursor_shape_mgr, s->pointer);
            if (c->relative_pointer_mgr) {
                s->relative_pointer = zwp_relative_pointer_manager_v1_get_relative_pointer(
                    c->relative_pointer_mgr, s->pointer);
                if (s->relative_pointer)
                    zwp_relative_pointer_v1_add_listener(s->relative_pointer, &relative_pointer_listener, s);
            }
            seat_lock_surfaces(s);
        }
    } else if (s->pointer) {
        seat_drop_pointer(s);
    }
    if (caps & WL_SEAT_CAPABILITY_TOUCH) {
        if (!s->touch && (s->touch = wl_seat_get_touch(proxy)))
            wl_touch_add_listener(s->touch, &touch_listener, s);
    } else if (s->touch) {
        seat_drop_touch(s);
    }
    if (c->tablet_mgr && !s->tablet_seat) {
        s->tablet_seat = zwp_tablet_manager_v2_get_tablet_seat(c->tablet_mgr, proxy);
        if (s->tablet_seat) zwp_tablet_seat_v2_add_listener(s->tablet_seat, &tablet_seat_listener, s);
    }
    seat_ensure_text_input(s);
    seat_clipboard_ensure(s);
}

static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { .capabilities = seat_capabilities, .name = seat_name };

void seat_bind(struct wayland_display *c, struct wl_registry *registry, uint32_t name, uint32_t version)
{
    struct seat *s = calloc(1, sizeof(*s));
    if (!s) return;
    s->conn = c; s->name = name; s->repeat_fd = -1; s->cursor_shape = -1;
    s->proxy = wl_registry_bind(registry, name, &wl_seat_interface, version < 8 ? version : 8);
    if (!s->proxy) { free(s); return; }
    s->next = c->seats;
    c->seats = s;
    wl_seat_add_listener(s->proxy, &seat_listener, s);
    keyboard_repeat_init(s);
}

void seat_forget_surface(struct seat *s, struct wayland_surface *w)
{
    clipboard_forget_surface(s->clipboard, w->surface);
    if (s->ime_snapshots) {
        for (size_t i = 0; i < IME_SNAPSHOT_COUNT; i++)
            if (s->ime_snapshots[i].surface == w) {
                free(s->ime_snapshots[i].text);
                s->ime_snapshots[i].text = NULL;
                s->ime_snapshots[i].valid = false;
                s->ime_snapshots[i].surrounding = false;
                s->ime_snapshots[i].length = 0;
                s->ime_snapshots[i].surface = NULL;
            }
    }
    if (s->ime_focus == w) {
        if (s->ime_enabled && s->text_input) {
            zwp_text_input_v3_disable(s->text_input);
            zwp_text_input_v3_commit(s->text_input);
            uint32_t serial = ++s->ime_serial;
            s->ime_history_count++;
            if (s->ime_snapshots) {
                struct ime_snapshot *snap = &s->ime_snapshots[serial % IME_SNAPSHOT_COUNT];
                free(snap->text);
                *snap = (struct ime_snapshot){.serial = serial};
            }
        }
        if (w->ime_seat == s) w->ime_seat = NULL;
        s->ime_enabled = s->ime_no_surrounding = s->ime_wait_matching = s->ime_deferred = false;
    }
    struct wayland_surface **refs[] = {
        &s->pointer_focus, &s->keyboard_focus, &s->tablet_focus, &s->ime_focus,
        &s->focus_leaving, &s->compose_surface, &s->ptr_left, &s->press_surface,
    };
    for (size_t i = 0; i < sizeof(refs) / sizeof(refs[0]); i++)
        if (*refs[i] == w) *refs[i] = NULL;
    press_queue_forget(&s->ptr_presses, w);
    press_queue_forget(&s->tool_presses, w);
    bool any_touch = false;
    for (int i = 0; i < SEAT_TOUCH_POINTS; i++) {
        if (s->touch_points[i].active && s->touch_points[i].surface == w) {
            if (s->touch_primary == &s->touch_points[i]) {
                s->touch_primary = NULL;
                s->touch_pressed = s->touch_scrolling = false;
            }
            s->touch_points[i] = (struct touch_point){0};
        } else if (s->touch_points[i].active) {
            any_touch = true;
        }
    }
    if (!any_touch) s->touch_scrolling = false;
    seat_clear_press_if_idle(s);
}

void seat_destroy(struct seat *s)
{
    struct wayland_display *c = s->conn;
    for (struct seat **link = &c->seats; *link; link = &(*link)->next)
        if (*link == s) { *link = s->next; break; }
    if (c->active_seat == s) c->active_seat = NULL;
    for (struct wayland_surface *w = c->surfaces; w; w = w->conn_next)
        if (w->ime_seat == s) { w->ime_seat = NULL; ime_reset(w); }
    if (c->drag.seat == s) conn_drag_end(c);
    if (s->text_input) zwp_text_input_v3_destroy(s->text_input);
    seat_destroy_tablet(s);
    seat_drop_pointer(s);
    seat_drop_keyboard(s);
    struct wayland_surface *left = s->focus_leaving;
    if (left && !conn_keyboard_on(c, left, NULL)) {
        struct yasl_private_event ev = {
            .type = YASL_PRIVATE_EVENT_FOCUS, .surface = &left->base, .focus = {.focused = false},
        };
        input_queue_push(&left->input, &ev);
    }
    seat_drop_touch(s);
    if (s->ime_barrier) wl_callback_destroy(s->ime_barrier);
    ime_snapshots_clear(s);
    press_queue_clear(&s->ptr_presses);
    press_queue_clear(&s->tool_presses);
    clipboard_destroy(s->clipboard);
    if (s->repeat_watch > 0) yasl_loop_del_fd(c->loop, s->repeat_watch);
    if (s->repeat_fd >= 0) close(s->repeat_fd);
    if (s->cursor_viewport) wp_viewport_destroy(s->cursor_viewport);
    if (s->cursor_surface) wl_surface_destroy(s->cursor_surface);
    if (s->xkb_state) xkb_state_unref(s->xkb_state);
    yasl_linux_xkb_compose_destroy(&s->compose);
    if (s->xkb_keymap) xkb_keymap_unref(s->xkb_keymap);
    RELEASE_WL(s->proxy, wl_seat, WL_SEAT_RELEASE_SINCE_VERSION);
    free(s);
}

bool seat_remove(struct wayland_display *c, uint32_t name)
{
    for (struct seat *s = c->seats; s; s = s->next)
        if (s->name == name) { seat_destroy(s); return true; }
    return false;
}

int display_input_init(struct wayland_display *c)
{
    for (struct seat *s = c->seats; s; s = s->next) {
        keyboard_repeat_init(s);
        seat_clipboard_ensure(s);
    }
    return 0;
}
