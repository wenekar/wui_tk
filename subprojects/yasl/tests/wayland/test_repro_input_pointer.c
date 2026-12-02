/* Public-API wire regression tests for Wayland pointer, touch, tablet, and
 * cursor-theme handling. */
#define _GNU_SOURCE

#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-cursor.h>

#if defined(__clang__) || defined(__GNUC__)
#define NO_SAN __attribute__((no_sanitize("address", "undefined")))
#else
#define NO_SAN
#endif

static int g_failures;

static char g_last_loaded_theme[256];
static int g_load_theme_calls;
static int g_first_loaded_size;
static int g_last_loaded_size;
static int g_dummy_cursor_theme;
static int g_mock_wl_cursor_handle;

static struct wl_cursor_theme *mock_wl_cursor_theme_load(const char *name, int size, struct wl_shm *shm)
{
    (void)shm;
    g_load_theme_calls++;
    if (g_load_theme_calls == 1)
        g_first_loaded_size = size;
    g_last_loaded_size = size;
    if (name)
        snprintf(g_last_loaded_theme, sizeof(g_last_loaded_theme), "%s", name);
    else
        g_last_loaded_theme[0] = '\0';
    return (struct wl_cursor_theme *)&g_dummy_cursor_theme;
}

static void mock_wl_cursor_theme_destroy(struct wl_cursor_theme *theme)
{
    (void)theme;
}

static struct wl_cursor *mock_wl_cursor_theme_get_cursor(struct wl_cursor_theme *theme, const char *name)
{
    (void)theme;
    (void)name;
    return NULL;
}

static struct wl_buffer *mock_wl_cursor_image_get_buffer(struct wl_cursor_image *image)
{
    (void)image;
    return NULL;
}

NO_SAN
static bool raw_streq(const char *a, const char *b)
{
    if (!a || !b)
        return false;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

NO_SAN
static void *resolve_next_dl(const char *name)
{
    static const char *const versions[] = {
        "GLIBC_2.34", "GLIBC_2.2.5", "GLIBC_2.17", "GLIBC_2.4", "GLIBC_2.0",
    };
    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {
        void *sym = dlvsym(RTLD_NEXT, name, versions[i]);
        if (sym)
            return sym;
    }
    return NULL;
}

/* Keep dlopen/dlsym/dlclose hidden and uninstrumented so sanitizer runtimes
 * resolve glibc normally while static libyasl cursor loading binds our stubs. */
__attribute__((visibility("hidden"))) NO_SAN
void *dlopen(const char *filename, int flags)
{
    if (raw_streq(filename, "libwayland-cursor.so.0"))
        return &g_mock_wl_cursor_handle;
    union {
        void *p;
        void *(*fn)(const char *, int);
    } real_fn = {.p = resolve_next_dl("dlopen")};
    return real_fn.fn(filename, flags);
}

__attribute__((visibility("hidden"))) NO_SAN
void *dlsym(void *handle, const char *symbol)
{
    if (handle == &g_mock_wl_cursor_handle) {
        if (raw_streq(symbol, "wl_cursor_theme_load"))
            return (void *)(uintptr_t)mock_wl_cursor_theme_load;
        if (raw_streq(symbol, "wl_cursor_theme_destroy"))
            return (void *)(uintptr_t)mock_wl_cursor_theme_destroy;
        if (raw_streq(symbol, "wl_cursor_theme_get_cursor"))
            return (void *)(uintptr_t)mock_wl_cursor_theme_get_cursor;
        if (raw_streq(symbol, "wl_cursor_image_get_buffer"))
            return (void *)(uintptr_t)mock_wl_cursor_image_get_buffer;
        return NULL;
    }
    union {
        void *p;
        void *(*fn)(void *, const char *);
    } real_fn = {.p = resolve_next_dl("dlsym")};
    return real_fn.fn(handle, symbol);
}

__attribute__((visibility("hidden"))) NO_SAN
int dlclose(void *handle)
{
    if (handle == &g_mock_wl_cursor_handle)
        return 0;
    union {
        void *p;
        int (*fn)(void *);
    } real_fn = {.p = resolve_next_dl("dlclose")};
    return real_fn.fn(handle);
}

#define PRECOND(cond)                                                          \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "PRECOND FAILED (%s:%d): %s\n", __func__,          \
                    __LINE__, #cond);                                          \
            exit(2);                                                           \
        }                                                                      \
    } while (0)

#define CHECK(cond, fmt, ...)                                                  \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "FAIL [%s:%d]: " fmt "\n", __func__, __LINE__,     \
                    ##__VA_ARGS__);                                            \
            g_failures++;                                                      \
        }                                                                      \
    } while (0)

struct event_match {
    yasl_surface *surface;
    enum yasl_event_type type;
    bool check_action;
    unsigned action;
};

static bool match_event(const yasl_event *ev, void *ud)
{
    const struct event_match *m = ud;
    if (m->surface && ev->surface != m->surface)
        return false;
    if (ev->type != m->type)
        return false;
    if (m->check_action && ev->action != m->action)
        return false;
    return true;
}

static bool wait_event_on(yasl_surface *surface, enum yasl_event_type type,
                          bool check_action, unsigned action, yasl_event *out)
{
    struct event_match m = {
        .surface = surface,
        .type = type,
        .check_action = check_action,
        .action = action,
    };
    return mc_wait_event_matching(out, match_event, &m, 0);
}

struct scale_match {
    yasl_surface *surface;
    double scale;
};

static bool match_window_scale(const yasl_event *ev, void *ud)
{
    const struct scale_match *m = ud;
    return ev->type == YASL_EVENT_WINDOW &&
           ev->surface == m->surface &&
           ev->window.scale > m->scale - 1e-6 &&
           ev->window.scale < m->scale + 1e-6;
}

static yasl_surface *create_cpu_surface(const char *title, int w, int h)
{
    struct yasl_surface_options opts = {
        .title = title,
        .width = w,
        .height = h,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *s = yasl_surface_create(&opts);
    PRECOND(s != NULL);
    return s;
}

/* Finding 1a: BTN_SIDE (0x113) vs BTN_BACK (0x116) and BTN_EXTRA (0x114) vs
 * BTN_FORWARD (0x115) must map to distinct button IDs and held-mask bits. */
static void test_finding1_button_aliasing(void)
{
    struct mc *mc = mc_start(NULL);
    PRECOND(mc != NULL);
    PRECOND(mc_init_yasl(mc, NULL) == 0);
    yasl_surface *surface = create_cpu_surface("btn-alias", 200, 200);
    uint32_t surf_id = mc_surface_id(surface);
    PRECOND(surf_id != 0);
    PRECOND(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER, 0, NULL));
    mc_drain_events(NULL, 0, 0);

    PRECOND(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf_id, 10.0, 10.0));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    PRECOND(wait_event_on(surface, YASL_EVENT_POINTER, true, YASL_POINTER_MOVE, &ev));

    /* Pair 1: BTN_SIDE (0x113) and BTN_BACK (0x116). */
    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100, BTN_SIDE,
                                   WL_POINTER_BUTTON_STATE_PRESSED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event down_side;
    PRECOND(wait_event_on(surface, YASL_EVENT_POINTER, true, YASL_POINTER_DOWN, &down_side));

    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 110, BTN_BACK,
                                   WL_POINTER_BUTTON_STATE_PRESSED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event down_back;
    PRECOND(wait_event_on(surface, YASL_EVENT_POINTER, true, YASL_POINTER_DOWN, &down_back));

    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 120, BTN_SIDE,
                                   WL_POINTER_BUTTON_STATE_RELEASED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event up_side;
    PRECOND(wait_event_on(surface, YASL_EVENT_POINTER, true, YASL_POINTER_UP, &up_side));

    CHECK(down_side.pointer.button != down_back.pointer.button &&
          up_side.pointer.buttons != 0 &&
          (up_side.pointer.buttons & YASL_BUTTON_BIT(down_back.pointer.button)) != 0 &&
          (up_side.pointer.buttons & YASL_BUTTON_BIT(down_side.pointer.button)) == 0,
          "BTN_SIDE (btn=%u) and BTN_BACK (btn=%u) aliased; up_side.buttons=0x%x",
          down_side.pointer.button, down_back.pointer.button, up_side.pointer.buttons);

    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 125, BTN_BACK,
                                   WL_POINTER_BUTTON_STATE_RELEASED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event up_back;
    PRECOND(wait_event_on(surface, YASL_EVENT_POINTER, true, YASL_POINTER_UP, &up_back));
    CHECK(up_back.pointer.buttons == 0,
          "expected zero held buttons after releasing BTN_BACK, got 0x%x",
          up_back.pointer.buttons);

    /* Pair 2: BTN_EXTRA (0x114) and BTN_FORWARD (0x115). */
    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 130, BTN_EXTRA,
                                   WL_POINTER_BUTTON_STATE_PRESSED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event down_extra;
    PRECOND(wait_event_on(surface, YASL_EVENT_POINTER, true, YASL_POINTER_DOWN, &down_extra));

    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 140, BTN_FORWARD,
                                   WL_POINTER_BUTTON_STATE_PRESSED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event down_fwd;
    PRECOND(wait_event_on(surface, YASL_EVENT_POINTER, true, YASL_POINTER_DOWN, &down_fwd));

    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 150, BTN_EXTRA,
                                   WL_POINTER_BUTTON_STATE_RELEASED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event up_extra;
    PRECOND(wait_event_on(surface, YASL_EVENT_POINTER, true, YASL_POINTER_UP, &up_extra));

    CHECK(down_extra.pointer.button != down_fwd.pointer.button &&
          up_extra.pointer.buttons != 0 &&
          (up_extra.pointer.buttons & YASL_BUTTON_BIT(down_fwd.pointer.button)) != 0 &&
          (up_extra.pointer.buttons & YASL_BUTTON_BIT(down_extra.pointer.button)) == 0,
          "BTN_EXTRA (btn=%u) and BTN_FORWARD (btn=%u) aliased; up_extra.buttons=0x%x",
          down_extra.pointer.button, down_fwd.pointer.button, up_extra.pointer.buttons);

    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 155, BTN_FORWARD,
                                   WL_POINTER_BUTTON_STATE_RELEASED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event up_fwd;
    PRECOND(wait_event_on(surface, YASL_EVENT_POINTER, true, YASL_POINTER_UP, &up_fwd));
    CHECK(up_fwd.pointer.buttons == 0,
          "expected zero held buttons after releasing BTN_FORWARD, got 0x%x",
          up_fwd.pointer.buttons);

    PRECOND(yasl_surface_destroy(surface) == 0);
    PRECOND(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Finding 1b: releasing all buttons clears press_surface and held press state,
 * so a subsequent yasl_drag_start() fails with -ESTALE. */
static void test_finding1_press_surface_cleared_on_release(void)
{
    struct mc *mc = mc_start(NULL);
    PRECOND(mc != NULL);
    PRECOND(mc_init_yasl(mc, NULL) == 0);
    yasl_surface *surf_a = create_cpu_surface("press-clear", 200, 200);
    uint32_t id_a = mc_surface_id(surf_a);
    PRECOND(id_a != 0);
    PRECOND(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_DATA_DEVICE, 0, NULL));
    mc_drain_events(NULL, 0, 0);

    PRECOND(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), id_a, 15.0, 15.0));
    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100, BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_PRESSED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    PRECOND(wait_event_on(surf_a, YASL_EVENT_POINTER, true, YASL_POINTER_DOWN, &ev));
    PRECOND(ev.pointer.buttons == YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY));

    /* Positive baseline: drag_start succeeds while BTN_LEFT is held. */
    PRECOND(yasl_drag_start(surf_a, NULL) == 0);
    PRECOND(yasl_drag_cancel() == 0);
    mc_drain_events(NULL, 0, 0);

    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 110, BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_RELEASED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    PRECOND(wait_event_on(surf_a, YASL_EVENT_POINTER, true, YASL_POINTER_UP, &ev));
    PRECOND(ev.pointer.buttons == 0);

    int drag_rc = yasl_drag_start(surf_a, NULL);
    CHECK(drag_rc == -ESTALE,
          "yasl_drag_start() returned %d after releasing all buttons, expected -ESTALE",
          drag_rc);

    PRECOND(yasl_surface_destroy(surf_a) == 0);
    PRECOND(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Finding 2a: same-frame leave(A) + enter(B) must preserve held seat buttons
 * and scroll axis events on the newly entered surface B. */
static void test_finding2_frame_reset_wipes_buttons_and_axis(void)
{
    struct mc *mc = mc_start(NULL);
    PRECOND(mc != NULL);
    PRECOND(mc_init_yasl(mc, NULL) == 0);
    yasl_surface *surf_a = create_cpu_surface("same-frame-a", 200, 200);
    yasl_surface *surf_b = create_cpu_surface("same-frame-b", 200, 200);
    uint32_t id_a = mc_surface_id(surf_a);
    uint32_t id_b = mc_surface_id(surf_b);
    PRECOND(id_a != 0 && id_b != 0);
    PRECOND(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER | MC_SEAT_HAS_DATA_DEVICE, 0, NULL));
    mc_drain_events(NULL, 0, 0);

    /* Enter A and hold BTN_LEFT. */
    PRECOND(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), id_a, 10.0, 10.0));
    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100, BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_PRESSED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    PRECOND(wait_event_on(surf_a, YASL_EVENT_POINTER, true, YASL_POINTER_DOWN, &ev));
    PRECOND(ev.pointer.buttons == YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY));

    /* Leave A, enter B, and scroll on B in the same wl_pointer.frame. */
    PRECOND(mc_send_pointer_leave(mc, 0, mc_next_serial(mc), id_a));
    PRECOND(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), id_b, 20.0, 20.0));
    PRECOND(mc_send_pointer_axis(mc, 0, 110, WL_POINTER_AXIS_VERTICAL_SCROLL, 10.0));
    PRECOND(mc_send_pointer_frame(mc, 0));

    PRECOND(mc_display_roundtrip(surf_b) == 0);
    yasl_event batch[32];
    size_t n = mc_drain_events(batch, 32, 0);

    bool got_move_b = false;
    bool got_scroll_b = false;
    for (size_t i = 0; i < n; i++) {
        if (batch[i].surface == surf_b && batch[i].type == YASL_EVENT_POINTER &&
            batch[i].action == YASL_POINTER_MOVE)
            got_move_b = true;
        if (batch[i].surface == surf_b && batch[i].type == YASL_EVENT_SCROLL &&
            batch[i].scroll.lines_y > 0.5)
            got_scroll_b = true;
    }

    /* Seat-level held button state survives same-frame leave+enter, so
     * yasl_drag_start on press origin surf_a still succeeds instead of -ESTALE. */
    int drag_rc = yasl_drag_start(surf_a, NULL);
    if (drag_rc == 0)
        PRECOND(yasl_drag_cancel() == 0);

    CHECK(got_move_b && got_scroll_b && drag_rc == 0,
          "same-frame leave+enter lost state: move_b=%d scroll_b=%d drag_rc=%d",
          (int)got_move_b, (int)got_scroll_b, drag_rc);

    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 120, BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_RELEASED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    mc_drain_events(NULL, 0, 0);

    PRECOND(yasl_surface_destroy(surf_b) == 0);
    PRECOND(yasl_surface_destroy(surf_a) == 0);
    PRECOND(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Finding 2b: leaving a child popup to enter its parent in the same frame must
 * preserve held buttons on the parent surface. */
static void test_finding2_popup_to_parent_clears_buttons(void)
{
    struct mc *mc = mc_start(NULL);
    PRECOND(mc != NULL);
    PRECOND(mc_init_yasl(mc, NULL) == 0);
    yasl_surface *parent = create_cpu_surface("popup-parent", 300, 300);
    uint32_t parent_id = mc_surface_id(parent);
    PRECOND(parent_id != 0);
    PRECOND(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER, 0, NULL));
    mc_drain_events(NULL, 0, 0);

    /* Establish an input serial on the seat, then release so buttons start at 0. */
    PRECOND(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), parent_id, 20.0, 20.0));
    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100, BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_PRESSED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    PRECOND(wait_event_on(parent, YASL_EVENT_POINTER, true, YASL_POINTER_DOWN, &ev));

    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 105, BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_RELEASED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    PRECOND(wait_event_on(parent, YASL_EVENT_POINTER, true, YASL_POINTER_UP, &ev));
    PRECOND(ev.pointer.buttons == 0);

    struct yasl_popup_options popts = {
        .width = 120,
        .height = 80,
        .x = 10.0,
        .y = 10.0,
        .anchor_width = 20.0,
        .anchor_height = 20.0,
        .anchor = YASL_EDGE_BOTTOM | YASL_EDGE_LEFT,
        .gravity = YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT,
    };
    yasl_surface *popup = yasl_popup_create(parent, &popts);
    PRECOND(popup != NULL);
    mc_display_flush(popup);
    struct mc_surface_info popup_si = {0};
    PRECOND(mc_wait_popup(mc, 0, 0, &popup_si));
    PRECOND(mc_display_roundtrip(popup) == 0);
    mc_drain_events(NULL, 0, 0);

    /* Move pointer into popup and press BTN_LEFT. */
    PRECOND(mc_send_pointer_leave(mc, 0, mc_next_serial(mc), parent_id));
    PRECOND(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), popup_si.surface_id, 5.0, 5.0));
    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 110, BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_PRESSED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    PRECOND(wait_event_on(popup, YASL_EVENT_POINTER, true, YASL_POINTER_DOWN, &ev));
    PRECOND(ev.pointer.buttons == YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY));

    /* Transition from child popup back to parent in one frame while holding BTN_LEFT. */
    PRECOND(mc_send_pointer_leave(mc, 0, mc_next_serial(mc), popup_si.surface_id));
    PRECOND(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), parent_id, 50.0, 50.0));
    PRECOND(mc_send_pointer_frame(mc, 0));

    yasl_event parent_move;
    PRECOND(wait_event_on(parent, YASL_EVENT_POINTER, true, YASL_POINTER_MOVE, &parent_move));
    CHECK(parent_move.pointer.buttons == YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY),
          "popup->parent transition cleared held buttons=0x%x (expected 0x%x)",
          parent_move.pointer.buttons, YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY));

    PRECOND(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 120, BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_RELEASED));
    PRECOND(mc_send_pointer_frame(mc, 0));
    mc_drain_events(NULL, 0, 0);

    PRECOND(yasl_surface_destroy(popup) == 0);
    PRECOND(yasl_surface_destroy(parent) == 0);
    PRECOND(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Finding 4: tablet proximity_in without tablet_tool_motion must not emit a
 * spurious pen or pointer motion event at the previous tool's coordinates. */
static void test_finding4_tablet_proximity_in_stale_motion(void)
{
    struct mc *mc = mc_start(NULL);
    PRECOND(mc != NULL);
    PRECOND(mc_init_yasl(mc, NULL) == 0);
    yasl_surface *surface = create_cpu_surface("tablet-stale", 400, 400);
    uint32_t surf_id = mc_surface_id(surface);
    PRECOND(surf_id != 0);
    PRECOND(mc_wait_seat(mc, 0, MC_SEAT_HAS_TABLET_SEAT, 0, NULL));

    uint32_t tablet_id = mc_send_tablet_added(mc, 0, "Mock Tablet", 0x056a, 0x0001,
                                              "/dev/input/event0");
    PRECOND(tablet_id != 0);
    uint32_t caps[] = {MC_TABLET_CAP_PRESSURE, MC_TABLET_CAP_TILT};
    uint32_t tool1_id = mc_send_tablet_tool_added(mc, 0, MC_TABLET_TOOL_PEN, 11, 1, caps, 2);
    uint32_t tool2_id = mc_send_tablet_tool_added(mc, 0, MC_TABLET_TOOL_ERASER, 22, 2, caps, 2);
    PRECOND(tool1_id != 0 && tool2_id != 0);
    PRECOND(mc_display_roundtrip(surface) == 0);
    mc_drain_events(NULL, 0, 0);

    /* Tool 1 moves to (300, 400) and leaves proximity. */
    PRECOND(mc_send_tablet_proximity_in(mc, tool1_id, mc_next_serial(mc), tablet_id, surf_id));
    PRECOND(mc_send_tablet_motion(mc, tool1_id, 300.0, 400.0));
    PRECOND(mc_send_tablet_frame(mc, tool1_id, 100));
    PRECOND(mc_send_tablet_proximity_out(mc, tool1_id));
    yasl_event ev;
    PRECOND(wait_event_on(surface, YASL_EVENT_PEN, true, YASL_PEN_LEAVE, &ev));
    PRECOND(mc_display_roundtrip(surface) == 0);
    mc_drain_events(NULL, 0, 0);

    /* Tool 2 enters proximity and ends the frame without tablet_tool_motion. */
    PRECOND(mc_send_tablet_proximity_in(mc, tool2_id, mc_next_serial(mc), tablet_id, surf_id));
    PRECOND(mc_send_tablet_frame(mc, tool2_id, 200));
    PRECOND(mc_display_roundtrip(surface) == 0);

    yasl_event batch[32];
    size_t n = mc_drain_events(batch, 32, 0);
    bool got_pen_enter = false;
    bool spurious_pen_move = false;
    bool spurious_ptr_move = false;
    double bad_x = 0.0, bad_y = 0.0;
    for (size_t i = 0; i < n; i++) {
        if (batch[i].type == YASL_EVENT_PEN && batch[i].action == YASL_PEN_ENTER)
            got_pen_enter = true;
        if (batch[i].type == YASL_EVENT_PEN && batch[i].action == YASL_PEN_MOVE) {
            spurious_pen_move = true;
            bad_x = batch[i].x;
            bad_y = batch[i].y;
        }
        if (batch[i].type == YASL_EVENT_POINTER && batch[i].action == YASL_POINTER_MOVE) {
            spurious_ptr_move = true;
            bad_x = batch[i].x;
            bad_y = batch[i].y;
        }
    }
    CHECK(got_pen_enter && !spurious_pen_move && !spurious_ptr_move,
          "proximity_in without motion: enter=%d pen_move=%d ptr_move=%d at (%.1f, %.1f)",
          (int)got_pen_enter, (int)spurious_pen_move, (int)spurious_ptr_move, bad_x, bad_y);

    /* Actual tablet_tool_motion must now deliver motion at the new coordinates. */
    PRECOND(mc_send_tablet_motion(mc, tool2_id, 120.0, 80.0));
    PRECOND(mc_send_tablet_frame(mc, tool2_id, 210));
    PRECOND(mc_display_roundtrip(surface) == 0);
    n = mc_drain_events(batch, 32, 0);
    bool got_real_pen_move = false;
    bool got_real_ptr_move = false;
    for (size_t i = 0; i < n; i++) {
        if (batch[i].type == YASL_EVENT_PEN && batch[i].action == YASL_PEN_MOVE &&
            batch[i].x > 119.5 && batch[i].x < 120.5 &&
            batch[i].y > 79.5 && batch[i].y < 80.5)
            got_real_pen_move = true;
        if (batch[i].type == YASL_EVENT_POINTER && batch[i].action == YASL_POINTER_MOVE &&
            batch[i].x > 119.5 && batch[i].x < 120.5 &&
            batch[i].y > 79.5 && batch[i].y < 80.5)
            got_real_ptr_move = true;
    }
    CHECK(got_real_pen_move && got_real_ptr_move,
          "expected real motion at (120, 80) after tablet_tool_motion: pen=%d ptr=%d",
          (int)got_real_pen_move, (int)got_real_ptr_move);

    PRECOND(mc_send_tablet_proximity_out(mc, tool2_id));
    PRECOND(yasl_surface_destroy(surface) == 0);
    PRECOND(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Finding 5: touch counting must be per-surface so a second finger down on
 * surface B does not cancel surface A's press or trigger scroll on surface A. */
static void test_finding5_touch_cross_surface_scroll(void)
{
    struct mc *mc = mc_start(NULL);
    PRECOND(mc != NULL);
    PRECOND(mc_init_yasl(mc, NULL) == 0);
    yasl_surface *surf_a = create_cpu_surface("touch-a", 200, 200);
    yasl_surface *surf_b = create_cpu_surface("touch-b", 200, 200);
    uint32_t id_a = mc_surface_id(surf_a);
    uint32_t id_b = mc_surface_id(surf_b);
    PRECOND(id_a != 0 && id_b != 0);
    PRECOND(mc_wait_seat(mc, 0, MC_SEAT_HAS_TOUCH, 0, NULL));
    mc_drain_events(NULL, 0, 0);

    /* Finger 0 touches down on surface A. */
    PRECOND(mc_send_touch_down(mc, 0, mc_next_serial(mc), 100, id_a, 0, 50.0, 50.0));
    PRECOND(mc_send_touch_frame(mc, 0));
    yasl_event ev;
    PRECOND(wait_event_on(surf_a, YASL_EVENT_POINTER, true, YASL_POINTER_DOWN, &ev));

    /* Finger 1 touches down on surface B, then finger 0 moves on surface A. */
    PRECOND(mc_send_touch_down(mc, 0, mc_next_serial(mc), 110, id_b, 1, 15.0, 15.0));
    PRECOND(mc_send_touch_frame(mc, 0));
    PRECOND(mc_send_touch_motion(mc, 0, 120, 0, 50.0, 70.0));
    PRECOND(mc_send_touch_frame(mc, 0));
    PRECOND(mc_display_roundtrip(surf_a) == 0);

    yasl_event batch[32];
    size_t n = mc_drain_events(batch, 32, 0);
    bool spurious_up = false;
    bool spurious_scroll = false;
    bool got_drag_move = false;
    for (size_t i = 0; i < n; i++) {
        if (batch[i].surface != surf_a)
            continue;
        if (batch[i].type == YASL_EVENT_POINTER && batch[i].action == YASL_POINTER_UP)
            spurious_up = true;
        if (batch[i].type == YASL_EVENT_SCROLL)
            spurious_scroll = true;
        if (batch[i].type == YASL_EVENT_POINTER && batch[i].action == YASL_POINTER_MOVE &&
            batch[i].pointer.buttons == YASL_BUTTON_BIT(YASL_BUTTON_PRIMARY) &&
            batch[i].y > 69.5 && batch[i].y < 70.5)
            got_drag_move = true;
    }
    CHECK(!spurious_up && !spurious_scroll && got_drag_move,
          "touch_down on surf_b disrupted surf_a: spurious_up=%d spurious_scroll=%d move=%d",
          (int)spurious_up, (int)spurious_scroll, (int)got_drag_move);

    PRECOND(mc_send_touch_up(mc, 0, mc_next_serial(mc), 130, 1));
    PRECOND(mc_send_touch_up(mc, 0, mc_next_serial(mc), 130, 0));
    PRECOND(mc_send_touch_frame(mc, 0));
    PRECOND(wait_event_on(surf_a, YASL_EVENT_POINTER, true, YASL_POINTER_UP, &ev));

    PRECOND(yasl_surface_destroy(surf_b) == 0);
    PRECOND(yasl_surface_destroy(surf_a) == 0);
    PRECOND(yasl_shutdown() == 0);
    mc_stop(mc);
}

/* Finding 6: XCURSOR_THEME must be duplicated at init so mutating the putenv
 * buffer in place does not alter the theme name passed on a later scale reload. */
static void test_finding6_xcursor_theme_getenv_not_duped(void)
{
    static char env_buf[128];
    const char *orig = getenv("XCURSOR_THEME");
    char *saved = orig ? strdup(orig) : NULL;

    snprintf(env_buf, sizeof(env_buf), "XCURSOR_THEME=initial_custom_cursor_theme");
    PRECOND(putenv(env_buf) == 0);

    g_load_theme_calls = 0;
    g_first_loaded_size = 0;
    g_last_loaded_size = 0;
    g_last_loaded_theme[0] = '\0';

    struct mc_config cfg = {
        .no_cursor_shape = true,
    };
    struct mc *mc = mc_start(&cfg);
    PRECOND(mc != NULL);
    PRECOND(mc_init_yasl(mc, NULL) == 0);
    PRECOND(g_load_theme_calls == 0);

    yasl_surface *surface = create_cpu_surface("cursor-theme", 200, 200);
    uint32_t surf_id = mc_surface_id(surface);
    struct mc_surface_info si = {0};
    PRECOND(mc_get_surface(mc, surf_id, &si));
    PRECOND(si.frac_scale_id != 0);
    PRECOND(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER, 0, NULL));
    mc_drain_events(NULL, 0, 0);

    PRECOND(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf_id, 10.0, 10.0));
    PRECOND(mc_send_pointer_frame(mc, 0));
    yasl_event ev;
    PRECOND(wait_event_on(surface, YASL_EVENT_POINTER, true, YASL_POINTER_MOVE, &ev));
    PRECOND(yasl_surface_set_cursor(surface, YASL_CURSOR_TEXT) == 0);
    PRECOND(g_load_theme_calls == 1);
    PRECOND(strcmp(g_last_loaded_theme, "initial_custom_cursor_theme") == 0);

    /* Mutate the putenv buffer before rescaling to 2x forces a theme reload. */
    snprintf(env_buf, sizeof(env_buf), "XCURSOR_THEME=mutated_cursor_theme");
    PRECOND(mc_send_fractional_scale(mc, si.frac_scale_id, 240));
    struct scale_match sm = {.surface = surface, .scale = 2.0};
    PRECOND(mc_wait_event_matching(&ev, match_window_scale, &sm, 0));

    bool ok = g_load_theme_calls >= 2 &&
              g_last_loaded_size == g_first_loaded_size * 2 &&
              strcmp(g_last_loaded_theme, "initial_custom_cursor_theme") == 0;
    char observed[256];
    snprintf(observed, sizeof(observed), "%s", g_last_loaded_theme);
    int calls = g_load_theme_calls;
    int first_sz = g_first_loaded_size;
    int last_sz = g_last_loaded_size;

    PRECOND(yasl_surface_destroy(surface) == 0);
    PRECOND(yasl_shutdown() == 0);
    mc_stop(mc);

    if (saved) {
        setenv("XCURSOR_THEME", saved, 1);
        free(saved);
    } else {
        unsetenv("XCURSOR_THEME");
    }

    CHECK(ok,
          "cursor theme reload used \"%s\" (calls=%d sizes=%d->%d), expected \"initial_custom_cursor_theme\"",
          observed, calls, first_sz, last_sz);
}

int main(void)
{
    alarm(15);

    test_finding1_button_aliasing();
    test_finding1_press_surface_cleared_on_release();
    test_finding2_frame_reset_wipes_buttons_and_axis();
    test_finding2_popup_to_parent_clears_buttons();
    test_finding4_tablet_proximity_in_stale_motion();
    test_finding5_touch_cross_surface_scroll();
    test_finding6_xcursor_theme_getenv_not_duped();

    printf("test_repro_input_pointer: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
