/* Regression reproducers for Wayland pointer, touch, tablet, and cursor-theme
 * findings in src/platform/wayland/pointer.c. */
#define _GNU_SOURCE

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Intercept cursor-theme loading so surface_init_cursor and cursor_theme_for
 * can be exercised without a compositor shm pool or installed theme files. */
static char last_loaded_theme[256];
static int load_theme_calls;
static int dummy_cursor_theme;

struct wl_cursor_theme;
struct wl_shm;

static struct wl_cursor_theme *test_wl_cursor_theme_load(const char *name,
                                                         int size,
                                                         struct wl_shm *shm)
{
    (void)size;
    (void)shm;
    load_theme_calls++;
    if (name)
        snprintf(last_loaded_theme, sizeof(last_loaded_theme), "%s", name);
    else
        last_loaded_theme[0] = '\0';
    return (struct wl_cursor_theme *)&dummy_cursor_theme;
}

static void test_wl_cursor_theme_destroy(struct wl_cursor_theme *theme)
{
    (void)theme;
}

#define wl_cursor_theme_load test_wl_cursor_theme_load
#define wl_cursor_theme_destroy test_wl_cursor_theme_destroy

#include "../../src/platform/wayland/pointer.c"

static int g_failures;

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

struct test_wl_env {
    int sockets[2];
    struct wl_display *wl;
    struct wayland_display display;
};

static void env_init(struct test_wl_env *env)
{
    *env = (struct test_wl_env){.sockets = {-1, -1}};
    PRECOND(socketpair(AF_UNIX, SOCK_STREAM, 0, env->sockets) == 0);
    env->wl = wl_display_connect_to_fd(env->sockets[0]);
    PRECOND(env->wl != NULL);
    env->display.base.ops = &yasl_private_wayland_backend;
    env->display.wl = env->wl;
}

static void env_surface_init(struct test_wl_env *env,
                             struct wayland_surface *w,
                             double scale_factor)
{
    *w = (struct wayland_surface){
        .base.display = &env->display.base,
        .conn = &env->display,
        .scale_factor = scale_factor,
    };
    w->input.leave_ends_press = true;
    w->surface = (struct wl_surface *)wl_proxy_create(
        (struct wl_proxy *)env->wl, &wl_surface_interface);
    PRECOND(w->surface != NULL);
    wl_surface_set_user_data(w->surface, w);
}

static void env_surface_fini(struct wayland_surface *w)
{
    input_queue_clear(&w->input);
    if (w->surface)
        wl_proxy_destroy((struct wl_proxy *)w->surface);
    w->surface = NULL;
}

static void env_fini(struct test_wl_env *env)
{
    if (env->wl)
        wl_display_disconnect(env->wl);
    if (env->sockets[1] >= 0)
        close(env->sockets[1]);
}

static bool pop_type(struct wayland_surface *w,
                     enum yasl_private_event_type type,
                     struct yasl_private_event *out)
{
    struct yasl_private_event ev;
    while (input_queue_pop(&w->input, &ev)) {
        if (ev.type == type) {
            if (out)
                *out = ev;
            return true;
        }
    }
    return false;
}

static void drain_queue(struct wayland_surface *w)
{
    struct yasl_private_event ev;
    while (input_queue_pop(&w->input, &ev)) {
    }
}

/* Finding 1a: BTN_SIDE (0x113) and BTN_BACK (0x116) alias to button 3, and
 * BTN_EXTRA (0x114) and BTN_FORWARD (0x115) alias to button 4. Releasing one
 * clears the held button bit while the other physical button is still down. */
static void test_finding1_button_aliasing(void)
{
    struct test_wl_env env;
    struct wayland_surface surface;
    env_init(&env);
    env_surface_init(&env, &surface, 1.0);
    struct seat seat = {.conn = &env.display, .pointer_focus = &surface};

    /* Pair 1: BTN_SIDE (0x113) and BTN_BACK (0x116). */
    pointer_button(&seat, NULL, 1, 100, BTN_SIDE, WL_POINTER_BUTTON_STATE_PRESSED);
    pointer_frame(&seat, NULL);
    struct yasl_private_event down_side;
    PRECOND(pop_type(&surface, YASL_PRIVATE_EVENT_POINTER_DOWN, &down_side));

    pointer_button(&seat, NULL, 2, 110, BTN_BACK, WL_POINTER_BUTTON_STATE_PRESSED);
    pointer_frame(&seat, NULL);
    struct yasl_private_event down_back;
    PRECOND(pop_type(&surface, YASL_PRIVATE_EVENT_POINTER_DOWN, &down_back));

    pointer_button(&seat, NULL, 3, 120, BTN_SIDE, WL_POINTER_BUTTON_STATE_RELEASED);
    pointer_frame(&seat, NULL);
    struct yasl_private_event up_side;
    PRECOND(pop_type(&surface, YASL_PRIVATE_EVENT_POINTER_UP, &up_side));

    CHECK(up_side.pointer.buttons != 0 && seat.pointer_buttons != 0,
          "BTN_SIDE (0x%x) and BTN_BACK (0x%x) aliased to button %d; releasing "
          "BTN_SIDE cleared held buttons=0x%x while BTN_BACK is still pressed",
          BTN_SIDE, BTN_BACK, down_back.pointer.button, up_side.pointer.buttons);

    /* Pair 2: BTN_EXTRA (0x114) and BTN_FORWARD (0x115). */
    pointer_button(&seat, NULL, 4, 130, BTN_EXTRA, WL_POINTER_BUTTON_STATE_PRESSED);
    pointer_frame(&seat, NULL);
    struct yasl_private_event down_extra;
    PRECOND(pop_type(&surface, YASL_PRIVATE_EVENT_POINTER_DOWN, &down_extra));

    pointer_button(&seat, NULL, 5, 140, BTN_FORWARD, WL_POINTER_BUTTON_STATE_PRESSED);
    pointer_frame(&seat, NULL);
    struct yasl_private_event down_fwd;
    PRECOND(pop_type(&surface, YASL_PRIVATE_EVENT_POINTER_DOWN, &down_fwd));

    pointer_button(&seat, NULL, 6, 150, BTN_EXTRA, WL_POINTER_BUTTON_STATE_RELEASED);
    pointer_frame(&seat, NULL);
    struct yasl_private_event up_extra;
    PRECOND(pop_type(&surface, YASL_PRIVATE_EVENT_POINTER_UP, &up_extra));

    CHECK(up_extra.pointer.buttons != 0 && seat.pointer_buttons != 0,
          "BTN_EXTRA (0x%x) and BTN_FORWARD (0x%x) aliased to button %d; "
          "releasing BTN_EXTRA cleared held buttons=0x%x while BTN_FORWARD is "
          "still pressed",
          BTN_EXTRA, BTN_FORWARD, down_fwd.pointer.button, up_extra.pointer.buttons);

    free(seat.ptr_presses.ev);
    env_surface_fini(&surface);
    env_fini(&env);
}

/* Finding 1b: s->press_surface is set on press and never cleared on release. */
static void test_finding1_press_surface_not_cleared(void)
{
    struct test_wl_env env;
    struct wayland_surface surface;
    env_init(&env);
    env_surface_init(&env, &surface, 1.0);
    struct seat seat = {.conn = &env.display, .pointer_focus = &surface};

    pointer_button(&seat, NULL, 10, 100, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED);
    pointer_frame(&seat, NULL);
    struct yasl_private_event ev;
    PRECOND(pop_type(&surface, YASL_PRIVATE_EVENT_POINTER_DOWN, &ev));
    PRECOND(seat.press_surface == &surface);
    PRECOND(seat.pointer_buttons != 0);

    pointer_button(&seat, NULL, 11, 110, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED);
    pointer_frame(&seat, NULL);
    PRECOND(pop_type(&surface, YASL_PRIVATE_EVENT_POINTER_UP, &ev));
    PRECOND(seat.pointer_buttons == 0);

    CHECK(seat.press_surface == NULL,
          "seat.press_surface remained %p after releasing all buttons",
          (void *)seat.press_surface);

    free(seat.ptr_presses.ev);
    env_surface_fini(&surface);
    env_fini(&env);
}

/* Finding 2a: pointer_frame calls seat_pointer_reset(s) after flushing `left`,
 * wiping held s->pointer_buttons and any pending axis state on the entered
 * surface B within the same wl_pointer.frame. */
static void test_finding2_frame_reset_wipes_buttons_and_axis(void)
{
    struct test_wl_env env;
    struct wayland_surface surf_a, surf_b;
    env_init(&env);
    env_surface_init(&env, &surf_a, 1.0);
    env_surface_init(&env, &surf_b, 1.0);
    struct seat seat = {.conn = &env.display};

    /* Enter A and press BTN_LEFT. */
    pointer_enter(&seat, NULL, 1, surf_a.surface, wl_fixed_from_int(10),
                  wl_fixed_from_int(10));
    pointer_button(&seat, NULL, 2, 100, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED);
    pointer_frame(&seat, NULL);
    PRECOND(seat.pointer_buttons == YASL_PRIVATE_BUTTON_BIT(YASL_PRIVATE_BUTTON_PRIMARY));
    drain_queue(&surf_a);

    /* Leave A, enter B, and scroll on B in the same frame. */
    pointer_leave(&seat, NULL, 3, surf_a.surface);
    pointer_enter(&seat, NULL, 4, surf_b.surface, wl_fixed_from_int(20),
                  wl_fixed_from_int(20));
    pointer_button(&seat, NULL, 5, 110, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED);
    pointer_axis(&seat, NULL, 110, WL_POINTER_AXIS_VERTICAL_SCROLL,
                 wl_fixed_from_int(10));
    pointer_frame(&seat, NULL);

    uint64_t expected_buttons =
        YASL_PRIVATE_BUTTON_BIT(YASL_PRIVATE_BUTTON_PRIMARY) |
        YASL_PRIVATE_BUTTON_BIT(YASL_PRIVATE_BUTTON_SECONDARY);
    struct yasl_private_event scroll_ev;
    bool got_scroll = pop_type(&surf_b, YASL_PRIVATE_EVENT_POINTER_SCROLL, &scroll_ev);

    CHECK(seat.pointer_buttons == expected_buttons && got_scroll,
          "pointer_frame reset wiped seat.pointer_buttons=0x%llx (expected "
          "0x%llx) and got_scroll=%d",
          (unsigned long long)seat.pointer_buttons,
          (unsigned long long)expected_buttons, (int)got_scroll);

    free(seat.ptr_presses.ev);
    env_surface_fini(&surf_a);
    env_surface_fini(&surf_b);
    env_fini(&env);
}

/* Finding 2b: Leaving a child popup to enter its parent pushes POINTER_LEAVE
 * onto surface_root(popup)->input (which has leave_ends_press = true), wiping
 * root->input.buttons and seat.pointer_buttons while the button stays held. */
static void test_finding2_popup_to_parent_clears_buttons(void)
{
    struct test_wl_env env;
    struct wayland_surface parent, popup;
    env_init(&env);
    env_surface_init(&env, &parent, 1.0);
    env_surface_init(&env, &popup, 1.0);
    popup.parent = &parent;
    struct seat seat = {.conn = &env.display};

    /* Press BTN_LEFT inside the popup. */
    pointer_enter(&seat, NULL, 1, popup.surface, wl_fixed_from_int(5),
                  wl_fixed_from_int(5));
    pointer_button(&seat, NULL, 2, 100, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED);
    pointer_frame(&seat, NULL);
    PRECOND(seat.pointer_buttons == YASL_PRIVATE_BUTTON_BIT(YASL_PRIVATE_BUTTON_PRIMARY));
    PRECOND(parent.input.buttons == YASL_PRIVATE_BUTTON_BIT(YASL_PRIVATE_BUTTON_PRIMARY));
    drain_queue(&parent);

    /* Transition from child popup back to parent in one frame. */
    pointer_leave(&seat, NULL, 3, popup.surface);
    pointer_enter(&seat, NULL, 4, parent.surface, wl_fixed_from_int(50),
                  wl_fixed_from_int(50));
    pointer_frame(&seat, NULL);

    struct yasl_private_event enter_motion;
    PRECOND(pop_type(&parent, YASL_PRIVATE_EVENT_POINTER_MOTION, &enter_motion));

    CHECK(parent.input.buttons == YASL_PRIVATE_BUTTON_BIT(YASL_PRIVATE_BUTTON_PRIMARY) &&
          enter_motion.pointer.buttons == YASL_PRIVATE_BUTTON_BIT(YASL_PRIVATE_BUTTON_PRIMARY),
          "popup->parent transition cleared parent.input.buttons=0x%x "
          "motion.buttons=0x%x seat.pointer_buttons=0x%llx",
          parent.input.buttons, enter_motion.pointer.buttons,
          (unsigned long long)seat.pointer_buttons);

    free(seat.ptr_presses.ev);
    env_surface_fini(&popup);
    env_surface_fini(&parent);
    env_fini(&env);
}

/* Finding 4: tablet_tool_proximity_in initializes the new tool from stale
 * s->tool_pos and sets s->tool_motion = true, emitting a spurious motion
 * event at the previous tool's coordinates before any motion arrives. */
static void test_finding4_tablet_proximity_in_stale_motion(void)
{
    struct test_wl_env env;
    struct wayland_surface surface;
    env_init(&env);
    env_surface_init(&env, &surface, 1.0);
    struct seat seat = {.conn = &env.display};
    struct tablet_tool tool1 = {.seat = &seat, .device_id = 1, .tool_id = 11, .kind = 1};
    struct tablet_tool tool2 = {.seat = &seat, .device_id = 1, .tool_id = 22, .kind = 2, .eraser = true};

    /* Tool 1 moves to (300, 400) and leaves proximity. */
    tablet_tool_proximity_in(&tool1, NULL, 1, NULL, surface.surface);
    tablet_tool_motion(&tool1, NULL, wl_fixed_from_int(300), wl_fixed_from_int(400));
    tool_frame(&tool1, NULL, 100);
    tablet_tool_proximity_out(&tool1, NULL);
    drain_queue(&surface);
    PRECOND(seat.tool_pos.x == 300 && seat.tool_pos.y == 400);

    /* Tool 2 enters proximity and ends the frame with no tablet_tool_motion. */
    tablet_tool_proximity_in(&tool2, NULL, 2, NULL, surface.surface);
    tool_frame(&tool2, NULL, 200);

    struct yasl_private_event pen_ev;
    PRECOND(pop_type(&surface, YASL_PRIVATE_EVENT_PEN, &pen_ev));
    PRECOND(pen_ev.pen.action == YASL_PRIVATE_PEN_ENTER);

    struct yasl_private_event motion_ev = {0};
    bool spurious_motion = pop_type(&surface, YASL_PRIVATE_EVENT_POINTER_MOTION, &motion_ev);

    CHECK(!spurious_motion,
          "tablet_tool_proximity_in emitted spurious POINTER_MOTION at stale "
          "(%d, %d) before any tablet_tool_motion arrived",
          motion_ev.pointer.pos.x, motion_ev.pointer.pos.y);

    free(seat.tool_presses.ev);
    env_surface_fini(&surface);
    env_fini(&env);
}

/* Finding 5: touch_frame counts active_n across all surfaces while summing
 * centroid only for touch_primary->surface, so a second finger on a different
 * surface cancels the primary touch press and activates touch_scrolling. */
static void test_finding5_touch_cross_surface_scroll(void)
{
    struct test_wl_env env;
    struct wayland_surface surf_a, surf_b;
    env_init(&env);
    env_surface_init(&env, &surf_a, 1.0);
    env_surface_init(&env, &surf_b, 1.0);
    struct seat seat = {.conn = &env.display};

    /* Finger 0 touches down on surface A. */
    touch_down(&seat, NULL, 1, 100, surf_a.surface, 0,
               wl_fixed_from_int(50), wl_fixed_from_int(50));
    touch_frame(&seat, NULL);
    struct yasl_private_event ev;
    PRECOND(pop_type(&surf_a, YASL_PRIVATE_EVENT_POINTER_DOWN, &ev));
    PRECOND(seat.touch_pressed && !seat.touch_scrolling);

    /* Finger 1 touches down on surface B (different surface). */
    touch_down(&seat, NULL, 2, 110, surf_b.surface, 1,
               wl_fixed_from_int(15), wl_fixed_from_int(15));
    touch_frame(&seat, NULL);

    bool spurious_up = pop_type(&surf_a, YASL_PRIVATE_EVENT_POINTER_UP, &ev);

    CHECK(!seat.touch_scrolling && seat.touch_pressed && !spurious_up,
          "touch_down on surf_b triggered touch_scrolling=%d touch_pressed=%d "
          "spurious_up_on_surf_a=%d",
          (int)seat.touch_scrolling, (int)seat.touch_pressed, (int)spurious_up);

    env_surface_fini(&surf_a);
    env_surface_fini(&surf_b);
    env_fini(&env);
}

/* Finding 6: surface_init_cursor stores getenv("XCURSOR_THEME") without
 * strdup, so mutating or replacing the environment buffer corrupts
 * c->cursor_theme_name (tested via putenv because glibc's setenv retains
 * replaced strings in its internal cache instead of freeing them). */
static void test_finding6_xcursor_theme_getenv_not_duped(void)
{
    const char *orig = getenv("XCURSOR_THEME");
    char *saved = orig ? strdup(orig) : NULL;

    char env_buf[128];
    snprintf(env_buf, sizeof(env_buf), "XCURSOR_THEME=initial_custom_cursor_theme");
    PRECOND(putenv(env_buf) == 0);
    struct wayland_display display = {.base.ops = &yasl_private_wayland_backend};
    load_theme_calls = 0;
    last_loaded_theme[0] = '\0';

    surface_init_cursor(&display);
    PRECOND(load_theme_calls == 1);
    PRECOND(strcmp(last_loaded_theme, "initial_custom_cursor_theme") == 0);

    snprintf(env_buf, sizeof(env_buf), "XCURSOR_THEME=mutated_cursor_theme");
    PRECOND(cursor_theme_for(&display, 2));

    bool ok = display.cursor_theme_name != NULL &&
              strcmp(display.cursor_theme_name, "initial_custom_cursor_theme") == 0 &&
              strcmp(last_loaded_theme, "initial_custom_cursor_theme") == 0;
    char observed[256];
    snprintf(observed, sizeof(observed), "%s",
             display.cursor_theme_name ? display.cursor_theme_name : "(null)");

    free(display.cursor_theme_name);
    display.cursor_theme_name = NULL;

    if (saved) {
        setenv("XCURSOR_THEME", saved, 1);
        free(saved);
    } else {
        unsetenv("XCURSOR_THEME");
    }

    CHECK(ok,
          "c->cursor_theme_name borrowed getenv() buffer and changed to "
          "\"%s\" (loaded \"%s\")",
          observed, last_loaded_theme);
}

int main(void)
{
    alarm(5);

    test_finding1_button_aliasing();
    test_finding1_press_surface_not_cleared();
    test_finding2_frame_reset_wipes_buttons_and_axis();
    test_finding2_popup_to_parent_clears_buttons();
    test_finding4_tablet_proximity_in_stale_motion();
    test_finding5_touch_cross_surface_scroll();
    test_finding6_xcursor_theme_getenv_not_duped();

    printf("test_repro_input_pointer: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
