/* A menu item that closes the window it belongs to, in a real native popup. The popup surface is
 * still dispatching the key when the window goes away. Exits with 77 without a display, or when
 * the compositor has no input device, because a Wayland popup needs the serial of an input. */

#include <wui_tk/host_yasl.h>
#include <wui_tk/gpu.h>
#include <wui_tk/widgets.h>
#include <yasl/yasl.h>

#include <assert.h>
#include <stdio.h>

enum stage { STAGE_OPEN, STAGE_SELECT, STAGE_ACTIVATE, STAGE_CLOSED };

static wui_tk_yasl_host host;
static yasl_loop *loop;
static wui_tk_yasl_window *window;
static enum stage stage;
static int activations;
static int quiet_ticks;
static bool no_popup;
static uint64_t deadline_ns;

static bool close_window(wui_tk_widget *sender, const wui_tk_action *action, void *userdata) {
    (void)sender;
    (void)userdata;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        assert(action->id == 7 && window);
        activations++;
        wui_tk_yasl_window *closing = window;
        window = NULL;
        wui_tk_yasl_window_close(closing);
    }
    return true;
}

static void press(wui_tk_key key) {
    const wui_tk_input_event event = {
        .kind = WUI_TK_INPUT_KIND_KEY,
        .key = { .key = key, .action = WUI_TK_INPUT_PRESS },
    };
    wui_tk_yasl_window_inject_input(window, &event);
}

static uint64_t step(void *userdata, uint64_t id, uint64_t delay_ns) {
    (void)userdata;
    (void)id;
    static const wui_tk_menu_item items[] = {
        { .label = "Close Window", .action = 7 },
        { .label = "Other", .action = 8 },
    };
    if (stage == STAGE_OPEN && wui_tk_time_now_ns() >= deadline_ns) {
        no_popup = true;
        yasl_loop_quit(loop);
        return 0;
    }
    switch (stage) {
    case STAGE_OPEN:
        /* The menu opens inside the window while the compositor has delivered no input. */
        if (wui_tk_yasl_window_frame_count(window) > 0u &&
            wui_tk_yasl_menu_open(window, items, 2, (wui_tk_vec2i){ 20, 20 }, close_window, NULL, NULL)) {
            if (wui_tk_yasl_ui_key_surface(window) != wui_tk_yasl_ui_surface(window)) {
                stage = STAGE_SELECT;
            } else {
                wui_tk_yasl_menu_close(window);
            }
        }
        break;
    case STAGE_SELECT:
        press(WUI_TK_INPUT_KEY_DOWN);
        stage = STAGE_ACTIVATE;
        break;
    case STAGE_ACTIVATE:
        press(WUI_TK_INPUT_KEY_RETURN);
        stage = STAGE_CLOSED;
        break;
    case STAGE_CLOSED:
        /* Late popup events and the deferred destruction get a few rounds of the loop. */
        if (++quiet_ticks == 10) {
            yasl_loop_quit(loop);
            return 0;
        }
        break;
    }
    return delay_ns;
}

int main(void) {
    loop = yasl_loop_create();
    assert(loop);
    const wui_tk_yasl_config config = { .size = { 400, 300 } };
    wui_tk_yasl_host_init(&host, loop, &config, NULL);
    window = wui_tk_yasl_window_open(&host, &(wui_tk_yasl_open_spec){
        .title = "popup close", .size = { 400, 300 }, .windowed = true });
    if (!window) {
        puts("SKIP: no display");
        wui_tk_yasl_host_destroy(&host);
        yasl_loop_destroy(loop);
        return 77;
    }
    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(root && wui_tk_label_new(root, "window"));
    assert(wui_tk_yasl_ui_mount(window, &(wui_tk_yasl_ui_spec){ .name = "popup-close", .root = root }));
    deadline_ns = wui_tk_time_now_ns() + UINT64_C(2000000000);
    assert(yasl_loop_add_timer(loop, 20000000u, step, NULL));
    yasl_loop_run(loop);
    assert(no_popup || (stage == STAGE_CLOSED && !window && activations == 1));
    wui_tk_yasl_host_destroy(&host);
    wui_tk_widget_destroy(root);
    yasl_loop_destroy(loop);
    puts(no_popup ? "SKIP: the display does not open popups" : "PASS: popup close live test");
    return no_popup ? 77 : 0;
}
