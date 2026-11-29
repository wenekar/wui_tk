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

int main(void)
{
    text_menu_test();
    edit_shortcut_runs_the_text_command_test();
    disabled_command_test();
    return 0;
}
