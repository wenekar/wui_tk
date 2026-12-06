#include <stdlib.h>
#include <string.h>

#include "host/yasl/internal.h"
#include "wui_tk/input.h"
#include "wui_tk/platform.h"

static wui_tk_yasl_window *root_window(const wui_tk_widget *widget)
{
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_yasl_window, ui.root);
}

static void root_prepare(wui_tk_widget *widget)
{
    wui_tk_yasl_window *w = root_window(widget);
    wui_tk_widget *content = wui_tk_yasl_ui_ptr(w)->spec.root;
    if (!content || widget->first_child == content) {
        return;
    }
    if (content->parent) {
        wui_tk_widget_remove_child(content->parent, content);
    }
    wui_tk_widget_insert_child(widget, content, widget->first_child);
}

static bool root_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out)
{
    const wui_tk_yasl_window *w = root_window(widget);
    const char *title = wui_tk_yasl_window_title(w);
    out->role = WUI_TK_ACCESSIBILITY_ROLE_WINDOW;
    const wui_tk_app_identity *identity = wui_tk_app_identity_current();
    out->name = (title && title[0]) ? title : (identity ? identity->id : "");
    return true;
}

static const wui_tk_widget_ops WINDOW_ROOT_OPS = {
    .name = "window-root",
    .prepare = root_prepare,
    .accessibility = root_accessibility,
};

/*
 * The commands of the text menu of a focused wui_tk_input, in menu order.
 * The ID `WUI_TK_COMMAND_NONE` gives a separator.
 * The registry gives the label, so the window has no English text of its own.
 */
static const struct text_menu_command {
    wui_tk_edit_command edit;
    wui_tk_command_id cmd;
} text_menu_commands[] = {
    { WUI_TK_EDIT_UNDO,       WUI_TK_COMMAND_UNDO },
    { WUI_TK_EDIT_REDO,       WUI_TK_COMMAND_REDO },
    { WUI_TK_EDIT_NONE,       WUI_TK_COMMAND_NONE },
    { WUI_TK_EDIT_CUT,        WUI_TK_COMMAND_CUT },
    { WUI_TK_EDIT_COPY,       WUI_TK_COMMAND_COPY },
    { WUI_TK_EDIT_PASTE,      WUI_TK_COMMAND_PASTE },
    { WUI_TK_EDIT_NONE,       WUI_TK_COMMAND_NONE },
    { WUI_TK_EDIT_SELECT_ALL, WUI_TK_COMMAND_SELECT_ALL },
};

#define TEXT_MENU_MAX \
    (sizeof(text_menu_commands) / sizeof(text_menu_commands[0]))

static bool text_menu_action(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata)
{
    (void)source;
    wui_tk_yasl_window *w = userdata;
    wui_tk_widget *target = wui_tk_surface_context_target(&wui_tk_yasl_ui_ptr(w)->screen);
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        wui_tk_yasl_menu_close(w);
        if (target) {
            wui_tk_surface_focus(&wui_tk_yasl_ui_ptr(w)->screen, target);
            wui_tk_input_command(
                wui_tk_input_of(target),
                (wui_tk_edit_command)action->id);
        }
        return true;
    }
    if (action->kind == WUI_TK_ACTION_CLOSE) {
        wui_tk_surface_set_context_target(&wui_tk_yasl_ui_ptr(w)->screen, NULL);
    }
    return false;
}

static bool root_action(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata)
{
    wui_tk_input *in = wui_tk_input_of(source);
    if (action->kind != WUI_TK_ACTION_MENU || !in) {
        return false;
    }
    wui_tk_yasl_window *w = userdata;
    const wui_tk_command_registry *reg = wui_tk_command_builtin();
    wui_tk_menu_item items[TEXT_MENU_MAX];
    char chords[TEXT_MENU_MAX][64];
    int n = 0;
    for (size_t i = 0; i < TEXT_MENU_MAX; i++) {
        const struct text_menu_command *c = &text_menu_commands[i];
        if (c->cmd == WUI_TK_COMMAND_NONE) {
            items[n++] = (wui_tk_menu_item){ .flags = WUI_TK_LIST_ITEM_SEPARATOR };
            continue;
        }
        /* A widget command has no chord in the app keymap. The item then
         * shows its label alone. */
        bool bound = wui_tk_keymap_format_action_chord(
            &w->keymap, c->cmd, chords[n], sizeof(chords[n]));
        items[n] = (wui_tk_menu_item){
            .label = wui_tk_command_label(reg, WUI_TK_COMMAND_SCOPE_APP, c->cmd),
            .shortcut = bound ? chords[n] : NULL,
            .action = (int32_t)c->edit,
        };
        if (!wui_tk_input_can_command(in, c->edit)) {
            items[n].flags |= WUI_TK_LIST_ITEM_DISABLED;
        }
        n++;
    }
    wui_tk_yasl_menu_close(w);
    wui_tk_surface_set_context_target(&wui_tk_yasl_ui_ptr(w)->screen, source);
    if (!wui_tk_yasl_menu_open(w, items, n, action->pos, text_menu_action, NULL, w)) {
        wui_tk_surface_set_context_target(&wui_tk_yasl_ui_ptr(w)->screen, NULL);
    }
    return true;
}

static void window_ui_request_frame(void *userdata)
{
    wui_tk_yasl_window *w = userdata;
    wui_tk_yasl_window_redraw(w);
}

static void copy_clipboard_str(
    wui_tk_yasl_window *w,
    wui_tk_yasl_selection sel,
    wui_tk_str text)
{
    if (!text.data || text.len == 0) {
        wui_tk_yasl_window_copy(w, sel, "");
        return;
    }
    char stack[512];
    if (text.len < sizeof(stack)) {
        memcpy(stack, text.data, text.len);
        stack[text.len] = '\0';
        wui_tk_yasl_window_copy(w, sel, stack);
        return;
    }
    char *heap = malloc(text.len + 1);
    if (!heap) {
        return;
    }
    memcpy(heap, text.data, text.len);
    heap[text.len] = '\0';
    wui_tk_yasl_window_copy(w, sel, heap);
    free(heap);
}

static void window_ui_copy_text(void *userdata, wui_tk_str text)
{
    copy_clipboard_str(userdata, WUI_TK_YASL_CLIPBOARD, text);
}

static void window_ui_paste_text(void *userdata)
{
    wui_tk_yasl_window *w = userdata;
    wui_tk_yasl_window_paste(w, WUI_TK_YASL_CLIPBOARD);
}

static void window_ui_copy_primary(void *userdata, wui_tk_str text)
{
    copy_clipboard_str(userdata, WUI_TK_YASL_PRIMARY, text);
}

static void window_ui_paste_primary(void *userdata)
{
    wui_tk_yasl_window *w = userdata;
    wui_tk_yasl_window_paste(w, WUI_TK_YASL_PRIMARY);
}

static void window_ui_set_text_input(
    void *userdata,
    const wui_tk_text_input *input)
{
    wui_tk_yasl_window *w = userdata;
    struct yasl_surface *surface = wui_tk_yasl_window_surface(w);
    if (!surface) {
        return;
    }
    if (!input) {
        yasl_surface_set_text_input(surface, NULL);
        return;
    }
    struct yasl_text_input native = {
        .purpose = (enum yasl_text_purpose)input->purpose,
        .text = input->text,
        .length = input->length,
        .selection_begin = input->selection_begin,
        .selection_end = input->selection_end,
        .revision = input->revision,
        .caret_x = input->caret_x,
        .caret_y = input->caret_y,
        .caret_width = input->caret_width,
        .caret_height = input->caret_height,
    };
    yasl_surface_set_text_input(surface, &native);
}

static void window_ui_open_url(void *userdata, const char *target)
{
    (void)userdata;
    wui_tk_platform_open_url(target);
}

static uint32_t window_ui_double_click_interval_ms(void *userdata)
{
    return wui_tk_yasl_window_double_click_ms(userdata);
}

const wui_tk_surface_host wui_tk_yasl_surface_host = {
    .request_frame = window_ui_request_frame,
    .copy_text = window_ui_copy_text,
    .paste_text = window_ui_paste_text,
    .copy_primary = window_ui_copy_primary,
    .paste_primary = window_ui_paste_primary,
    .set_text_input = window_ui_set_text_input,
    .open_url = window_ui_open_url,
    .double_click_interval_ms = window_ui_double_click_interval_ms,
};

void wui_tk_yasl_ui_arm(wui_tk_yasl_window *w, uint64_t now_ms)
{
    uint64_t next = wui_tk_surface_next_deadline(&wui_tk_yasl_ui_ptr(w)->screen);
    for (int i = 0; i < wui_tk_yasl_ui_ptr(w)->menu_popups; i++) {
        uint64_t d = wui_tk_surface_next_deadline(&wui_tk_yasl_ui_ptr(w)->menu_popup[i].ui);
        if (d && (!next || d < next)) {
            next = d;
        }
    }
    wui_tk_yasl_window_wake_at(w, next > now_ms ? next : 0);
}

bool wui_tk_yasl_ui_root_init(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    wui_tk_widget_init(&ui->root, &WINDOW_ROOT_OPS, NULL);
    wui_tk_widget_set_action_handler(&ui->root, root_action, w);
    ui->menu_layer = wui_tk_menu_layer_new(&ui->root);
    if (!ui->menu_layer) {
        wui_tk_widget_destroy(&ui->root);
        return false;
    }
    ui->menu = wui_tk_menu_layer_menu(ui->menu_layer);
    wui_tk_surface_init(&ui->screen, &wui_tk_yasl_surface_host, w);
    wui_tk_surface_set_fonts(&ui->screen, wui_tk_yasl_host_fonts(wui_tk_yasl_window_host(w)));
    wui_tk_surface_set_root(&ui->screen, &ui->root);
    return true;
}

void wui_tk_yasl_ui_root_destroy(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(w);
    wui_tk_widget *content = ui->spec.root;
    /* Clear spec.root before detaching so root_prepare() cannot re-insert
     * caller-owned content if teardown callbacks re-enter the surface. */
    ui->spec.root = NULL;
    if (content && content->parent == &ui->root) {
        wui_tk_widget_remove_child(&ui->root, content);
    }
    wui_tk_surface_destroy(&ui->screen);
    wui_tk_widget_destroy(&ui->root);
}
