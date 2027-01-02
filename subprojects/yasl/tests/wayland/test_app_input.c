/* Verify that the public event queue preserves FIFO order across interleaved
 * key and text events and discards queued events for destroyed surfaces. */
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <string.h>

static uint32_t g_time_ms = 10;

static void send_key(struct mc *mc, uint32_t code, bool down)
{
    g_time_ms += 10;
    assert(mc_send_keyboard_key(
        mc, 0, mc_next_serial(mc), g_time_ms, code,
        down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED));
}

static void test_fifo_and_destroy(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *surf1 = yasl_surface_create(&(struct yasl_surface_options){
        .title = "app-input-1",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    });
    yasl_surface *surf2 = yasl_surface_create(&(struct yasl_surface_options){
        .title = "app-input-2",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    });
    assert(surf1 != NULL && surf2 != NULL);

    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_KEYBOARD | MC_SEAT_HAS_POINTER,
                        MC_DEFAULT_TIMEOUT_MS, NULL));
    uint32_t surf1_id = mc_surface_id(surf1);
    uint32_t surf2_id = mc_surface_id(surf2);
    assert(surf1_id != 0 && surf2_id != 0);
    mc_drain_events(NULL, 0, 0);

    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "us", NULL, NULL));
    assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), surf1_id, NULL, 0));

    send_key(mc, KEY_A, true);
    send_key(mc, KEY_A, false);
    send_key(mc, KEY_B, true);
    send_key(mc, KEY_B, false);
    assert(mc_display_roundtrip(surf1) == 0);

    yasl_event ev;
    assert(yasl_wait_event(&ev, 0) == 1);
    assert(ev.surface == surf1 && ev.type == YASL_EVENT_KEY &&
           ev.action == YASL_KEY_PRESS && ev.key.key == YASL_KEY_A);
    uint64_t id_a = ev.key.text_id;
    assert(id_a != 0);

    assert(yasl_wait_event(&ev, 0) == 1);
    assert(ev.surface == surf1 && ev.type == YASL_EVENT_TEXT &&
           ev.ime.key_id == id_a && ev.length == 1 && strcmp(ev.text, "a") == 0);

    assert(yasl_wait_event(&ev, 0) == 1);
    assert(ev.surface == surf1 && ev.type == YASL_EVENT_KEY &&
           ev.action == YASL_KEY_RELEASE && ev.key.key == YASL_KEY_A);

    assert(yasl_wait_event(&ev, 0) == 1);
    assert(ev.surface == surf1 && ev.type == YASL_EVENT_KEY &&
           ev.action == YASL_KEY_PRESS && ev.key.key == YASL_KEY_B);
    uint64_t id_b = ev.key.text_id;
    assert(id_b != 0 && id_b != id_a);

    assert(yasl_wait_event(&ev, 0) == 1);
    assert(ev.surface == surf1 && ev.type == YASL_EVENT_TEXT &&
           ev.ime.key_id == id_b && ev.length == 1 && strcmp(ev.text, "b") == 0);

    assert(yasl_wait_event(&ev, 0) == 1);
    assert(ev.surface == surf1 && ev.type == YASL_EVENT_KEY &&
           ev.action == YASL_KEY_RELEASE && ev.key.key == YASL_KEY_B);
    assert(yasl_wait_event(&ev, 0) == 0);

    /* Dispatch events for both surfaces into the queue before destroying surf1;
     * events queued for surf1 must be discarded while events queued for surf2
     * remain in FIFO order. */
    send_key(mc, KEY_C, true);
    send_key(mc, KEY_D, true);
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), surf2_id, 15.0, 25.0));
    g_time_ms += 10;
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), g_time_ms, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_display_roundtrip(surf1) == 0);

    assert(yasl_surface_destroy(surf1) == 0);
    surf1 = NULL;

    assert(yasl_wait_event(&ev, 0) == 1);
    assert(ev.surface == surf2 && ev.type == YASL_EVENT_POINTER &&
           ev.action == YASL_POINTER_MOVE && ev.x == 15.0 && ev.y == 25.0);

    assert(yasl_wait_event(&ev, 0) == 1);
    assert(ev.surface == surf2 && ev.type == YASL_EVENT_POINTER &&
           ev.action == YASL_POINTER_DOWN && ev.pointer.button == YASL_BUTTON_PRIMARY);
    assert(yasl_wait_event(&ev, 0) == 0);

    /* Queue key and text events on the remaining surface and destroy it before
     * consumption; no stale events can be delivered afterward. */
    assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), surf2_id, NULL, 0));
    send_key(mc, KEY_E, true);
    send_key(mc, KEY_F, true);
    assert(mc_display_roundtrip(surf2) == 0);

    assert(yasl_surface_destroy(surf2) == 0);
    surf2 = NULL;

    assert(yasl_wait_event(&ev, 0) == 0);

    assert(yasl_shutdown() == 0);
    mc_stop(mc);

    assert(YASL_EVENT_KEY != YASL_EVENT_TEXT);
}

static void test_pending_focus_on_destroy(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc && mc_init_yasl(mc, NULL) == 0);
    yasl_surface *surface = yasl_surface_create(&(struct yasl_surface_options){
        .title = "pending focus", .width = 320, .height = 240, .type = YASL_SURFACE_CPU,
    });
    assert(surface && mc_wait_seat(mc, 0, MC_SEAT_HAS_KEYBOARD, MC_DEFAULT_TIMEOUT_MS, NULL));
    struct yasl_native native = {0};
    assert(yasl_surface_get_native(surface, &native) == 0);
    assert(mc_send_keyboard_keymap_rmlvo(mc, 0, NULL, NULL, "us", NULL, NULL));
    assert(mc_send_keyboard_enter(mc, 0, mc_next_serial(mc), mc_surface_id(surface), NULL, 0));

    /* A GPU driver can read focus events while waiting on its own Wayland
     * queue. The default queue still references the window when it closes. */
    struct wl_event_queue *queue = wl_display_create_queue(native.wl_display);
    assert(queue && wl_display_roundtrip_queue(native.wl_display, queue) >= 0);
    wl_event_queue_destroy(queue);
    assert(yasl_surface_destroy(surface) == 0);
    yasl_event event;
    assert(yasl_wait_event(&event, 0) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_fifo_and_destroy();
    test_pending_focus_on_destroy();
    return 0;
}
