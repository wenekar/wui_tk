#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"
#include "wui_tk/input.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

/*
 * A right click on a focused wui_tk_input opens the text menu.
 * The menu items come from the command registry, so the window holds no
 * English text of its own.
 */

static wui_tk_yasl_host host;

static wui_tk_yasl_window *make_window(wui_tk_input *in, const char *text)
{
    /* The host borrows the config, so it must outlive the host. */
    static const wui_tk_yasl_config config = { .size = { .x = 320, .y = 200 } };
    wui_tk_yasl_host_init(&host, NULL, &config, NULL);
    wui_tk_yasl_window *w = wui_tk_yasl_window_create(&host, &(wui_tk_yasl_open_spec){0});
    assert(w);
    wui_tk_input_init(in);
    wui_tk_input_set_text(in, text);
    assert(wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){ .root = &in->widget }));
    return w;
}

/* The window detaches its root and leaves it to the caller, so the input is
 * destroyed after the window. */
static void destroy_window(wui_tk_yasl_window *w, wui_tk_input *in)
{
    wui_tk_yasl_window_destroy(w);
    wui_tk_widget_destroy(&in->widget);
    wui_tk_yasl_host_test_cleanup(&host);
}

static wui_tk_menu *open_menu(
    wui_tk_yasl_window *w,
    wui_tk_input *in,
    wui_tk_vec2i at)
{
    /* The input widget asks for a menu, as a right press does. */
    assert(wui_tk_widget_notify(&in->widget, (wui_tk_action){
        .kind = WUI_TK_ACTION_MENU,
        .index = -1,
        .pos = at,
    }));
    wui_tk_menu *menu = wui_tk_yasl_ui_menu(w);
    assert(menu && wui_tk_menu_is_open(menu));
    return menu;
}

/* The menu of a focused wui_tk_input lists the text commands from the registry. */
static void text_menu_test(void)
{
    wui_tk_input in;
    wui_tk_yasl_window *w = make_window(&in, "text");
    wui_tk_menu *menu = open_menu(w, &in, (wui_tk_vec2i){ .x = 8, .y = 8 });
    const wui_tk_list *list = &menu->levels[0].list;

    /* The order of the rows, with WUI_TK_COMMAND_NONE for a separator. */
    static const wui_tk_command_id order[] = {
        WUI_TK_COMMAND_UNDO, WUI_TK_COMMAND_REDO, WUI_TK_COMMAND_NONE,
        WUI_TK_COMMAND_CUT, WUI_TK_COMMAND_COPY, WUI_TK_COMMAND_PASTE,
        WUI_TK_COMMAND_NONE, WUI_TK_COMMAND_SELECT_ALL,
    };
    assert(wui_tk_list_count(list) == (int32_t)(sizeof(order) / sizeof(order[0])));

    const wui_tk_command_registry *reg = wui_tk_command_builtin();
    for (int32_t i = 0; i < wui_tk_list_count(list); i++) {
        const wui_tk_list_item *item = wui_tk_list_item_at(list, i);
        assert(item);
        if (order[i] == WUI_TK_COMMAND_NONE) {
            assert(item->flags & WUI_TK_LIST_ITEM_SEPARATOR);
            continue;
        }
        const char *label =
            wui_tk_command_label(reg, WUI_TK_COMMAND_SCOPE_APP, order[i]);
        assert(label[0]);
        assert(item->label && !strcmp(item->label, label));
        assert(item->action == (int32_t)order[i] - (int32_t)WUI_TK_COMMAND_UNDO ||
               item->action >= 0);
    }

    /* The row of a bound command shows the chord of the window keymap. */
    char chord[64];
    assert(wui_tk_keymap_format_action_chord(
        wui_tk_yasl_window_keymap(w), WUI_TK_COMMAND_COPY, chord, sizeof(chord)));
    const wui_tk_list_item *copy = wui_tk_list_item_at(list, 4);
    assert(copy && copy->shortcut && !strcmp(copy->shortcut, chord));

    /* The menu remembers the input as its target. */
    wui_tk_widget *target = wui_tk_surface_context_target(wui_tk_yasl_ui_surface(w));
    assert(target == &in.widget);
    destroy_window(w, &in);
}

/* A command that the input cannot run is disabled. Paste stays enabled,
 * because the clipboard can fill an empty input. */
static void disabled_command_test(void)
{
    wui_tk_input in;
    wui_tk_yasl_window *w = make_window(&in, "");
    wui_tk_menu *menu = open_menu(w, &in, (wui_tk_vec2i){ .x = 2, .y = 2 });
    const wui_tk_list *list = &menu->levels[0].list;
    const wui_tk_list_item *undo = wui_tk_list_item_at(list, 0);
    assert(undo && (undo->flags & WUI_TK_LIST_ITEM_DISABLED));
    const wui_tk_list_item *paste = wui_tk_list_item_at(list, 5);
    assert(paste && !(paste->flags & WUI_TK_LIST_ITEM_DISABLED));
    destroy_window(w, &in);
}

/* A shortcut from the keymap of the window runs the text command of the
 * focused input: undo clears the typed text, and redo restores it. */
static void edit_shortcut_runs_the_text_command_test(void)
{
    wui_tk_input in;
    wui_tk_yasl_window *w = make_window(&in, "");
    wui_tk_surface_focus(wui_tk_yasl_ui_key_surface(w), &in.widget);
    wui_tk_ui_event typed = wui_tk_ui_event_text("ab", 2, 0);
    assert(wui_tk_widget_event(&in.widget, &typed));
    assert(!strcmp(wui_tk_input_text(&in), "ab"));

    /* An undo shortcut arrives as a command ID, not as a key. */
    wui_tk_input_event undo = {
        .kind = WUI_TK_INPUT_KIND_SHORTCUT,
        .shortcut = { .action = WUI_TK_COMMAND_UNDO },
    };
    wui_tk_yasl_ui_test_route(w, &undo);
    assert(!strcmp(wui_tk_input_text(&in), ""));

    wui_tk_input_event redo = {
        .kind = WUI_TK_INPUT_KIND_SHORTCUT,
        .shortcut = { .action = WUI_TK_COMMAND_REDO },
    };
    wui_tk_yasl_ui_test_route(w, &redo);
    assert(!strcmp(wui_tk_input_text(&in), "ab"));
    destroy_window(w, &in);
}

static void disconnected_cut_preserves_selection_test(void)
{
    wui_tk_input in;
    wui_tk_yasl_window *w = make_window(&in, "draft");
    wui_tk_surface *surface = wui_tk_yasl_ui_key_surface(w);
    wui_tk_surface_focus(surface, &in.widget);
    wui_tk_input_select_all(&in);
    assert(wui_tk_input_can_command(&in, WUI_TK_EDIT_CUT));
    assert(wui_tk_yasl_window_copy(w, WUI_TK_YASL_CLIPBOARD, "draft") == WUI_TK_ERR_IO);
    wui_tk_input_event cut = {
        .kind = WUI_TK_INPUT_KIND_SHORTCUT,
        .shortcut = { .action = WUI_TK_COMMAND_CUT },
    };
    wui_tk_yasl_ui_test_route(w, &cut);
    assert(!strcmp(wui_tk_input_text(&in), "draft"));
    size_t start, end;
    assert(wui_tk_input_selection(&in, &start, &end) && start == 0 && end == 5);
    assert(!wui_tk_input_can_command(&in, WUI_TK_EDIT_UNDO));
    assert(!wui_tk_surface_copy_text(surface, "draft"));
    destroy_window(w, &in);
}

struct popup_close_probe {
    wui_tk_yasl_window *window;
    wui_tk_yasl_pointer pointer;
    bool closed;
};

static bool record_popup_close(wui_tk_widget *source, const wui_tk_action *action, void *ud)
{
    (void)source;
    struct popup_close_probe *probe = ud;
    if (action->kind != WUI_TK_ACTION_CLOSE) {
        return false;
    }
    probe->pointer = wui_tk_yasl_window_pointer(probe->window);
    probe->closed = true;
    return true;
}

static bool press_popup_shadow(wui_tk_widget *widget, const wui_tk_ui_event *event)
{
    if (event->kind != WUI_TK_EVENT_POINTER ||
        event->data.pointer.kind != WUI_TK_POINTER_PRESS) {
        return false;
    }
    /* The popup widget must continue to receive the local point. */
    assert(wui_tk_vec2i_eq(event->data.pointer.pos, wui_tk_vec2i_make(4, 6)));
    wui_tk_yasl_menu_close(widget->userdata);
    return true;
}

static const wui_tk_widget_ops POPUP_SHADOW_OPS = {
    .name = "popup-shadow-probe",
    .event_px = press_popup_shadow,
};

/* A popup's shadow can receive a press over the parent menu strip. Keep both
 * coordinate spaces correct without a display server or a native window. */
static void popup_shadow_press_test(void)
{
    wui_tk_input in;
    wui_tk_yasl_window *w = make_window(&in, "");
    wui_tk_yasl_window_test_apply_geometry(w, &(wui_tk_yasl_geometry_info){ .scale = 2.0 });
    wui_tk_surface_resize(wui_tk_yasl_ui_surface(w), wui_tk_vec2i_make(480, 320));

    const wui_tk_menu_item items[] = { { .label = "One" } };
    struct popup_close_probe probe = { .window = w };
    assert(wui_tk_yasl_menu_open(w, items, 1, (wui_tk_vec2i){ 160, 80 },
                                record_popup_close, NULL, &probe));
    assert(wui_tk_yasl_window_test_open_fake_popup(w));
    wui_tk_widget root;
    wui_tk_widget_init(&root, &POPUP_SHADOW_OPS, w);
    wui_tk_surface *popup = wui_tk_yasl_ui_key_surface(w);
    wui_tk_surface_set_root(popup, &root);
    wui_tk_surface_resize(popup, wui_tk_vec2i_make(160, 100));

    wui_tk_input_event press = {
        .kind = WUI_TK_INPUT_KIND_MOUSE,
        .mouse = {
            .kind = WUI_TK_PTR_PRESS,
            .pos = { 4, 6 },
            .button = WUI_TK_POINTER_BUTTON_PRIMARY,
            .popup = 1,
        },
    };
    wui_tk_yasl_ui_test_route_popup_pointer(w, &press, wui_tk_vec2i_make(80, 7));
    assert(probe.closed && probe.pointer.inside);
    assert(wui_tk_vec2i_eq(probe.pointer.pos, wui_tk_vec2i_make(164, 20)));
    assert(!wui_tk_menu_is_open(wui_tk_yasl_ui_menu(w)));

    wui_tk_yasl_window_test_close_fake_popup(w);
    wui_tk_widget_destroy(&root);
    destroy_window(w, &in);
}

static void menu_open_escape_probe(wui_tk_menu *m, int32_t dir, void *ud)
{
    (void)m;
    int *last = ud;
    *last = dir;
}

static void menu_is_open_and_escape_test(void)
{
    wui_tk_input in;
    wui_tk_yasl_window *w = make_window(&in, "");
    assert(!wui_tk_yasl_menu_is_open(NULL));
    assert(!wui_tk_yasl_menu_is_open(w));

    const wui_tk_menu_item items[] = { { .label = "One" } };
    int escaped_dir = 0;
    assert(wui_tk_yasl_menu_open(w, items, 1, (wui_tk_vec2i){ 20, 20 },
                                 NULL, NULL, NULL));
    assert(wui_tk_yasl_menu_is_open(w));
    wui_tk_yasl_menu_set_escape(w, menu_open_escape_probe, &escaped_dir);

    wui_tk_surface *surf = wui_tk_yasl_ui_key_surface(w);
    wui_tk_ui_event right = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_RIGHT, .action = WUI_TK_UI_KEY_PRESS }, 0);
    wui_tk_surface_dispatch(surf, &right);
    assert(escaped_dir == 1);

    wui_tk_ui_event left = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_LEFT, .action = WUI_TK_UI_KEY_PRESS }, 0);
    wui_tk_surface_dispatch(surf, &left);
    assert(escaped_dir == -1);

    /* Re-opening via wui_tk_yasl_menu_open clears the previous escape handler. */
    escaped_dir = 0;
    assert(wui_tk_yasl_menu_open(w, items, 1, (wui_tk_vec2i){ 20, 20 },
                                 NULL, NULL, NULL));
    wui_tk_surface_dispatch(surf, &right);
    assert(escaped_dir == 0);

    wui_tk_yasl_menu_close(w);
    assert(!wui_tk_yasl_menu_is_open(w));
    destroy_window(w, &in);
}

static bool open_another_menu(wui_tk_widget *source, const wui_tk_action *action, void *ud)
{
    (void)source;
    if (action->kind == WUI_TK_ACTION_CLOSE) {
        const wui_tk_menu_item items[] = { { .label = "Follow-up", .action = 7 } };
        assert(wui_tk_yasl_menu_open(ud, items, 1, (wui_tk_vec2i){ 16, 24 }, NULL, NULL, NULL));
    }
    return true;
}

static void close_action_opens_menu_test(void)
{
    wui_tk_input in;
    wui_tk_yasl_window *w = make_window(&in, "text");
    const wui_tk_menu_item items[] = { { .label = "Start", .action = 1 } };
    assert(wui_tk_yasl_menu_open(w, items, 1, (wui_tk_vec2i){ 0 }, open_another_menu, NULL, w));
    assert(!wui_tk_yasl_menu_open(w, items, 1, (wui_tk_vec2i){ 32, 36 }, NULL, NULL, NULL));
    wui_tk_menu *menu = wui_tk_yasl_ui_menu(w);
    assert(wui_tk_menu_is_open(menu));
    assert(wui_tk_list_item_at(&menu->levels[0].list, 0)->action == 7);

    assert(wui_tk_yasl_menu_open(w, items, 1, (wui_tk_vec2i){ 0 }, open_another_menu, NULL, w));
    menu = open_menu(w, &in, (wui_tk_vec2i){ 8, 8 });
    assert(wui_tk_list_item_at(&menu->levels[0].list, 0)->action == 7);
    assert(!wui_tk_surface_context_target(wui_tk_yasl_ui_surface(w)));
    destroy_window(w, &in);
}

int main(void)
{
    text_menu_test();
    edit_shortcut_runs_the_text_command_test();
    disconnected_cut_preserves_selection_test();
    disabled_command_test();
    popup_shadow_press_test();
    menu_is_open_and_escape_test();
    close_action_opens_menu_test();
    return 0;
}
