/* Wayland popup positioner, reposition coalescing, scaling, and dismissal tests. */
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>

static void sync_and_drain(yasl_surface *surface, int *window_count,
                           struct yasl_surface_info *last_window, int *close_count,
                           yasl_surface **last_closed)
{
    assert(mc_display_roundtrip(surface) == 0);
    if (window_count)
        *window_count = 0;
    if (close_count)
        *close_count = 0;
    yasl_event ev;
    while (yasl_wait_event(&ev, 0) > 0) {
        if (ev.type == YASL_EVENT_WINDOW) {
            if (window_count)
                (*window_count)++;
            if (last_window)
                *last_window = ev.window;
        } else if (ev.type == YASL_EVENT_CLOSE) {
            if (close_count)
                (*close_count)++;
            if (last_closed)
                *last_closed = ev.surface;
        }
    }
}

static void trigger_pointer_press(struct mc *mc, yasl_surface *surface, uint32_t serial)
{
    uint32_t sid = mc_surface_id(surface);
    assert(sid != 0);
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), sid, 20.0, 20.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_pointer_button(mc, 0, serial, 100, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_frame(mc, 0));
    sync_and_drain(surface, NULL, NULL, NULL, NULL);
}

/* A popup opened after the button release, or after the compositor moved the keyboard focus, still
 * has to name the press. Mutter and Weston dismiss a popup that grabs with any other serial. */
static void test_popup_grabs_with_press_serial(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    yasl_surface *parent = yasl_surface_create(&(struct yasl_surface_options){
        .title = "popup-grab", .width = 400, .height = 300, .type = YASL_SURFACE_CPU});
    assert(parent != NULL);
    assert(mc_wait_toplevel(mc, 0, 0, NULL));
    sync_and_drain(parent, NULL, NULL, NULL, NULL);

    trigger_pointer_press(mc, parent, 777);
    assert(mc_send_pointer_button(mc, 0, 778, 110, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_frame(mc, 0));
    sync_and_drain(parent, NULL, NULL, NULL, NULL);
    assert(mc_send_pointer_button(mc, 0, 779, 120, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED));
    assert(mc_send_pointer_button(mc, 0, 780, 120, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_keyboard_enter(mc, 0, 781, mc_surface_id(parent), NULL, 0));
    sync_and_drain(parent, NULL, NULL, NULL, NULL);

    const struct yasl_popup_options opts = {.width = 64, .height = 48, .x = 10, .y = 10};
    yasl_surface *popup = yasl_popup_create(parent, &opts);
    assert(popup != NULL);
    mc_display_flush(popup);
    struct mc_surface_info info = {0};
    assert(mc_wait_popup(mc, 0, 0, &info));
    sync_and_drain(popup, NULL, NULL, NULL, NULL);
    assert(mc_get_surface(mc, mc_surface_id(popup), &info));
    assert(info.grab_serial == 777);

    yasl_surface_destroy(popup);
    yasl_surface_destroy(parent);
    yasl_shutdown();
    mc_stop(mc);
}

static void test_popup_positioner_and_validation(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    struct yasl_surface_options top_opts = {
        .title = "popup-parent",
        .width = 400,
        .height = 300,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *parent = yasl_surface_create(&top_opts);
    assert(parent != NULL);

    struct mc_surface_info parent_si = {0};
    assert(mc_wait_toplevel(mc, 0, 0, &parent_si));
    sync_and_drain(parent, NULL, NULL, NULL, NULL);

    struct yasl_popup_options base_opts = {
        .width = 64,
        .height = 48,
        .x = 13,
        .y = 24,
        .anchor_width = 8,
        .anchor_height = 6,
        .anchor = YASL_EDGE_TOP | YASL_EDGE_RIGHT,
        .gravity = YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT,
        .adjust = 0,
        .content_x = 3,
        .content_y = 4,
        .content_width = 48,
        .content_height = 36,
    };

    /* Without an input serial on the seat, popup creation must fail with ESTALE. */
    errno = 0;
    assert(yasl_popup_create(parent, &base_opts) == NULL);
    assert(errno == ESTALE);

    /* Toplevels cannot be repositioned as popups. */
    assert(yasl_popup_reposition(parent, &base_opts) == -EINVAL);

    const uint32_t grab_serial = 777;
    trigger_pointer_press(mc, parent, grab_serial);

    /* Invalid options must fail validation with EINVAL before touching the wire. */
    struct yasl_popup_options bad = base_opts;
    bad.content_x = bad.width;
    bad.content_width = 0;
    errno = 0;
    assert(yasl_popup_create(parent, &bad) == NULL && errno == EINVAL);

    bad = base_opts;
    bad.anchor = YASL_EDGE_TOP | YASL_EDGE_BOTTOM;
    errno = 0;
    assert(yasl_popup_create(parent, &bad) == NULL && errno == EINVAL);

    bad = base_opts;
    bad.gravity = YASL_EDGE_LEFT | YASL_EDGE_RIGHT;
    errno = 0;
    assert(yasl_popup_create(parent, &bad) == NULL && errno == EINVAL);

    bad = base_opts;
    bad.anchor = 16;
    errno = 0;
    assert(yasl_popup_create(parent, &bad) == NULL && errno == EINVAL);

    bad = base_opts;
    bad.adjust = 1u << 9;
    errno = 0;
    assert(yasl_popup_create(parent, &bad) == NULL && errno == EINVAL);

    bad = base_opts;
    bad.width = 0;
    errno = 0;
    assert(yasl_popup_create(parent, &bad) == NULL && errno == EINVAL);

    /* Create popup1 with adjust == 0; the backend must default to flip+slide on both axes. */
    yasl_surface *popup1 = yasl_popup_create(parent, &base_opts);
    assert(popup1 != NULL);
    mc_display_flush(popup1);

    struct mc_surface_info psi = {0};
    assert(mc_wait_popup(mc, 0, 0, &psi));
    sync_and_drain(popup1, NULL, NULL, NULL, NULL);
    assert(mc_get_surface(mc, mc_surface_id(popup1), &psi));

    assert(psi.parent_xdg_id == parent_si.xdg_surface_id);
    assert(psi.grab_serial == grab_serial);
    assert(psi.positioner.width == 48 && psi.positioner.height == 36);
    assert(psi.positioner.anchor_x == 13 && psi.positioner.anchor_y == 24);
    assert(psi.positioner.anchor_w == 8 && psi.positioner.anchor_h == 6);
    assert(psi.positioner.anchor == MC_POS_ANCHOR_TOP_RIGHT);
    assert(psi.positioner.gravity == MC_POS_GRAVITY_BOTTOM_RIGHT);
    assert(psi.positioner.constraint_adjustment ==
           (MC_POS_CONSTRAINT_FLIP_X | MC_POS_CONSTRAINT_FLIP_Y |
            MC_POS_CONSTRAINT_SLIDE_X | MC_POS_CONSTRAINT_SLIDE_Y));
    assert(psi.positioner.reactive);
    assert(psi.has_window_geom);
    assert(psi.geom_x == 3 && psi.geom_y == 4 && psi.geom_w == 48 && psi.geom_h == 36);

    /* A child popup anchored inside popup1 subtracts popup1's content offset (3, 4). */
    struct yasl_popup_options child_opts = {
        .width = 64,
        .height = 48,
        .x = 13,
        .y = 24,
        .anchor_width = 8,
        .anchor_height = 6,
        .anchor = 0,
        .gravity = YASL_EDGE_RIGHT,
        .adjust = YASL_ADJUST_RESIZE_X | YASL_ADJUST_FLIP_Y,
        .content_width = 48,
        .content_height = 36,
    };
    yasl_surface *popup2 = yasl_popup_create(popup1, &child_opts);
    assert(popup2 != NULL);
    mc_display_flush(popup2);

    struct mc_surface_info cpsi = {0};
    assert(mc_wait_popup(mc, 1, 0, &cpsi));
    sync_and_drain(popup2, NULL, NULL, NULL, NULL);
    assert(mc_get_surface(mc, mc_surface_id(popup2), &cpsi));

    assert(cpsi.parent_xdg_id == psi.xdg_surface_id);
    assert(cpsi.positioner.width == 48 && cpsi.positioner.height == 36);
    assert(cpsi.positioner.anchor_x == 10 && cpsi.positioner.anchor_y == 20);
    assert(cpsi.positioner.anchor_w == 8 && cpsi.positioner.anchor_h == 6);
    assert(cpsi.positioner.anchor == MC_POS_ANCHOR_NONE);
    assert(cpsi.positioner.gravity == MC_POS_GRAVITY_RIGHT);
    assert(cpsi.positioner.constraint_adjustment ==
           (MC_POS_CONSTRAINT_RESIZE_X | MC_POS_CONSTRAINT_FLIP_Y));
    assert(cpsi.positioner.reactive);

    assert(yasl_surface_destroy(popup2) == 0);

    /* Verify every valid YASL_EDGE_* anchor/gravity combination and explicit adjust flags. */
    static const struct {
        unsigned edge;
        uint32_t wire_anchor;
        uint32_t wire_gravity;
        unsigned adjust;
        uint32_t wire_adjust;
    } edge_cases[] = {
        {0, MC_POS_ANCHOR_NONE, MC_POS_GRAVITY_NONE,
         YASL_ADJUST_SLIDE_X, MC_POS_CONSTRAINT_SLIDE_X},
        {YASL_EDGE_TOP, MC_POS_ANCHOR_TOP, MC_POS_GRAVITY_TOP,
         YASL_ADJUST_SLIDE_Y, MC_POS_CONSTRAINT_SLIDE_Y},
        {YASL_EDGE_BOTTOM, MC_POS_ANCHOR_BOTTOM, MC_POS_GRAVITY_BOTTOM,
         YASL_ADJUST_FLIP_X, MC_POS_CONSTRAINT_FLIP_X},
        {YASL_EDGE_LEFT, MC_POS_ANCHOR_LEFT, MC_POS_GRAVITY_LEFT,
         YASL_ADJUST_FLIP_Y, MC_POS_CONSTRAINT_FLIP_Y},
        {YASL_EDGE_RIGHT, MC_POS_ANCHOR_RIGHT, MC_POS_GRAVITY_RIGHT,
         YASL_ADJUST_RESIZE_X, MC_POS_CONSTRAINT_RESIZE_X},
        {YASL_EDGE_TOP | YASL_EDGE_LEFT, MC_POS_ANCHOR_TOP_LEFT, MC_POS_GRAVITY_TOP_LEFT,
         YASL_ADJUST_RESIZE_Y, MC_POS_CONSTRAINT_RESIZE_Y},
        {YASL_EDGE_BOTTOM | YASL_EDGE_LEFT, MC_POS_ANCHOR_BOTTOM_LEFT, MC_POS_GRAVITY_BOTTOM_LEFT,
         YASL_ADJUST_FLIP_X | YASL_ADJUST_RESIZE_Y,
         MC_POS_CONSTRAINT_FLIP_X | MC_POS_CONSTRAINT_RESIZE_Y},
        {YASL_EDGE_TOP | YASL_EDGE_RIGHT, MC_POS_ANCHOR_TOP_RIGHT, MC_POS_GRAVITY_TOP_RIGHT,
         YASL_ADJUST_SLIDE_X | YASL_ADJUST_SLIDE_Y,
         MC_POS_CONSTRAINT_SLIDE_X | MC_POS_CONSTRAINT_SLIDE_Y},
        {YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT, MC_POS_ANCHOR_BOTTOM_RIGHT, MC_POS_GRAVITY_BOTTOM_RIGHT,
         0, MC_POS_CONSTRAINT_FLIP_X | MC_POS_CONSTRAINT_FLIP_Y |
            MC_POS_CONSTRAINT_SLIDE_X | MC_POS_CONSTRAINT_SLIDE_Y},
    };

    for (size_t i = 0; i < sizeof(edge_cases) / sizeof(*edge_cases); i++) {
        struct yasl_popup_options ro = {
            .width = 64,
            .height = 48,
            .x = 20,
            .y = 30,
            .anchor_width = i == 0 ? 0 : 12,
            .anchor_height = i == 0 ? 0 : 10,
            .anchor = edge_cases[i].edge,
            .gravity = edge_cases[i].edge,
            .adjust = edge_cases[i].adjust,
        };
        assert(yasl_popup_reposition(popup1, &ro) == 0);
    }
    assert(mc_display_roundtrip(popup1) == 0);

    for (size_t i = 0; i < sizeof(edge_cases) / sizeof(*edge_cases); i++) {
        uint32_t token = 0;
        struct mc_positioner_state pos = {0};
        assert(mc_popup_get_reposition(mc, psi.popup_id, i, &token, &pos));
        assert(token != 0);
        assert(pos.width == 64 && pos.height == 48);
        assert(pos.anchor_x == 20 && pos.anchor_y == 30);
        assert(pos.anchor_w == (i == 0 ? 1 : 12));
        assert(pos.anchor_h == (i == 0 ? 1 : 10));
        assert(pos.anchor == edge_cases[i].wire_anchor);
        assert(pos.gravity == edge_cases[i].wire_gravity);
        assert(pos.constraint_adjustment == edge_cases[i].wire_adjust);
        assert(pos.reactive);
    }

    /* Validation errors on reposition must also return -EINVAL. */
    bad = base_opts;
    bad.anchor = YASL_EDGE_LEFT | YASL_EDGE_RIGHT;
    assert(yasl_popup_reposition(popup1, &bad) == -EINVAL);
    bad = base_opts;
    bad.adjust = 1u << 9;
    assert(yasl_popup_reposition(popup1, &bad) == -EINVAL);
    bad = base_opts;
    bad.content_x = bad.width;
    bad.content_width = 0;
    assert(yasl_popup_reposition(popup1, &bad) < 0);

    assert(yasl_surface_destroy(popup1) == 0);
    assert(yasl_surface_destroy(parent) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_popup_reposition_coalescing_scaling_and_done(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    struct yasl_surface_options top_opts = {
        .title = "reposition-parent",
        .width = 400,
        .height = 300,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *parent = yasl_surface_create(&top_opts);
    assert(parent != NULL);

    struct mc_surface_info parent_si = {0};
    assert(mc_wait_toplevel(mc, 0, 0, &parent_si));
    sync_and_drain(parent, NULL, NULL, NULL, NULL);
    trigger_pointer_press(mc, parent, 888);

    struct yasl_popup_options opts = {
        .width = 64,
        .height = 48,
        .x = 10,
        .y = 20,
        .anchor_width = 8,
        .anchor_height = 6,
        .anchor = YASL_EDGE_TOP | YASL_EDGE_RIGHT,
        .gravity = YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT,
        .content_width = 48,
        .content_height = 36,
    };
    yasl_surface *popup = yasl_popup_create(parent, &opts);
    assert(popup != NULL);
    mc_display_flush(popup);

    struct mc_surface_info psi = {0};
    assert(mc_wait_popup(mc, 0, 0, &psi));
    sync_and_drain(popup, NULL, NULL, NULL, NULL);
    assert(yasl_surface_get_info(popup).pixel_width == 64);
    assert(yasl_surface_get_info(popup).pixel_height == 48);

    /* Queue two repositions back-to-back before the compositor acknowledges either. */
    struct yasl_popup_options first = opts;
    first.width = 70;
    first.height = 54;
    first.content_width = 54;
    first.content_height = 42;
    assert(yasl_popup_reposition(popup, &first) == 0);

    struct yasl_popup_options second = opts;
    second.width = 84;
    second.height = 58;
    second.content_width = 68;
    second.content_height = 46;
    assert(yasl_popup_reposition(popup, &second) == 0);
    assert(mc_display_roundtrip(popup) == 0);

    uint32_t first_token = 0;
    uint32_t second_token = 0;
    struct mc_positioner_state first_pos = {0};
    struct mc_positioner_state second_pos = {0};
    assert(mc_popup_get_reposition(mc, psi.popup_id, 0, &first_token, &first_pos));
    assert(mc_popup_get_reposition(mc, psi.popup_id, 1, &second_token, &second_pos));
    assert(first_token != 0 && second_token != 0 && second_token != first_token);
    assert(first_pos.width == 54 && first_pos.height == 42);
    assert(second_pos.width == 68 && second_pos.height == 46);

    /* Pending repositions do not alter surface geometry until configured. */
    assert(yasl_surface_get_info(popup).pixel_width == 64);
    assert(yasl_surface_get_info(popup).pixel_height == 48);

    /* Stale first token applies only the compositor configure size, keeping the newer spec pending. */
    assert(mc_send_popup_repositioned(mc, psi.popup_id, first_token));
    assert(mc_send_popup_configure(mc, psi.popup_id, 0, 0, 54, 42, 41));
    sync_and_drain(popup, NULL, NULL, NULL, NULL);
    assert(yasl_surface_get_info(popup).pixel_width == 70);
    assert(yasl_surface_get_info(popup).pixel_height == 54);

    /* Second token takes effect only after its matching xdg_surface.configure arrives. */
    assert(mc_send_popup_repositioned(mc, psi.popup_id, second_token));
    assert(mc_send_popup_configure(mc, psi.popup_id, 0, 0, 50, 30, 0));
    sync_and_drain(popup, NULL, NULL, NULL, NULL);
    assert(yasl_surface_get_info(popup).pixel_width == 70);
    assert(yasl_surface_get_info(popup).pixel_height == 54);

    assert(mc_send_xdg_surface_configure(mc, psi.xdg_surface_id, 42));
    int win_count = 0;
    struct yasl_surface_info last_win = {0};
    sync_and_drain(popup, &win_count, &last_win, NULL, NULL);
    assert(win_count == 1);
    assert(last_win.width == 66 && last_win.height == 42);
    assert(last_win.pixel_width == 66 && last_win.pixel_height == 42);

    /* Move parent to 1.5x fractional scale and test a constrained reposition with content offsets. */
    assert(mc_send_fractional_scale(mc, parent_si.frac_scale_id, 180));
    sync_and_drain(parent, NULL, NULL, NULL, NULL);
    assert(yasl_surface_get_info(parent).scale == 1.5);

    struct yasl_popup_options scaled = opts;
    scaled.width = 64;
    scaled.height = 48;
    scaled.content_x = 6;
    scaled.content_y = 4;
    scaled.content_width = 48;
    scaled.content_height = 32;
    assert(yasl_popup_reposition(popup, &scaled) == 0);
    assert(mc_display_roundtrip(popup) == 0);

    uint32_t third_token = 0;
    struct mc_positioner_state third_pos = {0};
    assert(mc_popup_get_reposition(mc, psi.popup_id, 2, &third_token, &third_pos));
    assert(third_pos.width == 48 && third_pos.height == 32);

    assert(mc_send_popup_repositioned(mc, psi.popup_id, third_token));
    assert(mc_send_popup_configure(mc, psi.popup_id, 0, 0, 30, 20, 43));
    sync_and_drain(popup, &win_count, &last_win, NULL, NULL);
    assert(win_count >= 1);
    struct yasl_surface_info info = yasl_surface_get_info(popup);
    assert(info.scale == 1.5);
    assert(info.pixel_width == 69 && info.pixel_height == 54);
    assert(info.width == 46 && info.height == 36);

    /* When the compositor accepts the logical content size under wp_viewport, preserve exact pixels. */
    struct yasl_popup_options exact = opts;
    exact.width = 263;
    exact.height = 200;
    exact.content_x = 10;
    exact.content_y = 10;
    exact.content_width = 243;
    exact.content_height = 180;
    assert(yasl_popup_reposition(popup, &exact) == 0);
    assert(mc_display_roundtrip(popup) == 0);

    uint32_t fourth_token = 0;
    struct mc_positioner_state fourth_pos = {0};
    assert(mc_popup_get_reposition(mc, psi.popup_id, 3, &fourth_token, &fourth_pos));
    assert(fourth_pos.width == 243 && fourth_pos.height == 180);

    assert(mc_send_popup_repositioned(mc, psi.popup_id, fourth_token));
    assert(mc_send_popup_configure(mc, psi.popup_id, 0, 0, 243, 180, 44));
    sync_and_drain(popup, &win_count, &last_win, NULL, NULL);
    info = yasl_surface_get_info(popup);
    assert(info.scale == 1.5);
    assert(info.pixel_width == 395 && info.pixel_height == 300);
    assert(info.width == 263 && info.height == 200);

    assert(mc_display_roundtrip(popup) == 0);
    assert(mc_get_surface(mc, mc_surface_id(popup), &psi));
    assert(psi.geom_x == 10 && psi.geom_y == 10 && psi.geom_w == 243 && psi.geom_h == 180);
    assert(psi.viewport_dst_w == 264 && psi.viewport_dst_h == 200);

    /* Compositor popup_done dismisses the popup and emits YASL_EVENT_CLOSE. */
    assert(mc_send_popup_done(mc, psi.popup_id));
    int close_count = 0;
    yasl_surface *closed_surface = NULL;
    sync_and_drain(popup, NULL, NULL, &close_count, &closed_surface);
    assert(close_count == 1);
    assert(closed_surface == popup);
    assert(yasl_popup_reposition(popup, &exact) < 0);

    assert(yasl_surface_destroy(popup) == 0);
    assert(yasl_surface_destroy(parent) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_popup_grabs_with_press_serial();
    test_popup_positioner_and_validation();
    test_popup_reposition_coalescing_scaling_and_done();
    return 0;
}
