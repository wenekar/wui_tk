#include "../../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/audit.h"
#include "wui_tk/color.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"
#include "../ui_test_helpers.h"

static const wui_tk_palette_cmd CMDS[] = {
    { .label = "New Tab", .shortcut = "Ctrl+Shift+T", .action = 1 },
    { .label = "Close Tab", .action = 2 },
    { .label = "New Window", .action = 3 },
    { .label = "Paste", .shortcut = "Ctrl+Shift+V", .action = 4 },
};
#define N_CMDS ((int)(sizeof(CMDS) / sizeof(CMDS[0])))

struct fixture {
    wui_tk_surface surface;
    wui_tk_widget root;
    wui_tk_button behind;
    wui_tk_cmd_palette palette;
    wui_tk_scene scene;
    int activated;
    int activations;
    uint32_t modifiers;
    int closed;
    int menu_opened;
};

static bool on_root_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct fixture *f = userdata;
    if (action->kind != WUI_TK_ACTION_MENU) {
        return false;
    }
    f->menu_opened++;
    return true;
}

static bool on_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    struct fixture *f = userdata;
    if (action->kind == WUI_TK_ACTION_MENU) {
        return false;
    }
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        assert(source == wui_tk_cmd_palette_widget(&f->palette));
        f->activations++;
        f->activated = action->id;
        f->modifiers = action->modifiers;
    } else if (action->kind == WUI_TK_ACTION_CLOSE) {
        f->closed++;
    }
    return true;
}

static void setup(
    struct fixture *f,
    const wui_tk_css_sheet *sheet,
    wui_tk_css_scale_ctx scale) {
    *f = (struct fixture){ .activated = -1 };
    wui_tk_widget_init(&f->root, NULL, NULL);
    wui_tk_button_init(&f->behind);
    wui_tk_cmd_palette_init(&f->palette);
    wui_tk_widget_set_action_handler(&f->root, on_root_action, f);
    wui_tk_widget_set_action_handler(wui_tk_cmd_palette_widget(&f->palette), on_action, f);
    assert(wui_tk_widget_add_child(&f->root, wui_tk_button_widget(&f->behind)));
    assert(wui_tk_widget_add_child(&f->root, wui_tk_cmd_palette_widget(&f->palette)));
    wui_tk_surface_set_sheet(&f->surface, sheet);
    wui_tk_surface_set_scale(&f->surface, scale);
    wui_tk_surface_set_root(&f->surface, &f->root);
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(800, 600));
    wui_tk_surface_focus(&f->surface, wui_tk_button_widget(&f->behind));
    assert(!wui_tk_cmd_palette_is_open(&f->palette));
    assert(wui_tk_cmd_palette_open(&f->palette, CMDS, N_CMDS));
    assert(wui_tk_cmd_palette_is_open(&f->palette));
    wui_tk_surface_prepare(&f->surface);
}

static void open_palette(struct fixture *f) {
    setup(f, NULL, UI_TEST_SCALE_1X);
}

static void teardown(struct fixture *f) {
    wui_tk_surface_destroy(&f->surface);
    wui_tk_widget_destroy(wui_tk_cmd_palette_widget(&f->palette));
    wui_tk_widget_destroy(&f->root);
    wui_tk_scene_destroy(&f->scene);
}

static void type_text(struct fixture *f, const char *text) {
    (void)ui_test_text(&f->surface, text);
    wui_tk_surface_prepare(&f->surface);
}

static bool key(struct fixture *f, wui_tk_ui_key k, unsigned mods, uint32_t ch) {
    bool handled = ui_test_key_ex(&f->surface, k, ch, mods);
    wui_tk_surface_prepare(&f->surface);
    return handled;
}

static void click(struct fixture *f, wui_tk_vec2i pos) {
    ui_test_click(&f->surface, pos);
    wui_tk_surface_prepare(&f->surface);
}

static const char *row_label(struct fixture *f, int index) {
    return wui_tk_list_item_at(&f->palette.list, index)->label;
}

static const wui_tk_scene_op *find_text(const wui_tk_scene *s, const char *t) {
    return ui_test_find_grid_text(s, t);
}

static void filter_and_activate_test(void) {
    struct fixture f;
    open_palette(&f);
    assert(wui_tk_surface_focused(&f.surface) == wui_tk_input_widget(&f.palette.input));
    assert(wui_tk_list_count(&f.palette.list) == N_CMDS);
    type_text(&f, "win");
    assert(wui_tk_list_count(&f.palette.list) == 1);
    assert(!strcmp(row_label(&f, 0), "New Window"));
    assert(key(&f, WUI_TK_UI_KEY_ENTER, 0, 0));
    assert(f.activations == 1 && f.activated == 3 && f.closed == 1 && f.modifiers == 0);
    assert(!wui_tk_cmd_palette_is_open(&f.palette));
    assert(wui_tk_surface_focused(&f.surface) == wui_tk_button_widget(&f.behind));
    teardown(&f);
}

static void backspace_widens_the_filter_test(void) {
    struct fixture f;
    open_palette(&f);
    type_text(&f, "nd");
    assert(wui_tk_list_count(&f.palette.list) == 1);
    key(&f, WUI_TK_UI_KEY_BACKSPACE, 0, 0);
    assert(!strcmp(wui_tk_cmd_palette_query(&f.palette), "n"));
    assert(wui_tk_list_count(&f.palette.list) == 2);
    teardown(&f);
}

static void paste_goes_into_the_query_test(void) {
    struct fixture f;
    open_palette(&f);
    wui_tk_ui_event e = wui_tk_ui_event_paste("paste", 5, 0);
    assert(wui_tk_surface_dispatch(&f.surface, &e));
    wui_tk_surface_prepare(&f.surface);
    assert(!strcmp(wui_tk_cmd_palette_query(&f.palette), "paste"));
    assert(wui_tk_list_count(&f.palette.list) == 1);
    teardown(&f);
}

static void escape_and_ctrl_c_close_test(void) {
    struct fixture f;
    open_palette(&f);
    assert(key(&f, WUI_TK_UI_KEY_ESCAPE, 0, 0));
    assert(!wui_tk_cmd_palette_is_open(&f.palette));
    assert(f.activated == -1 && f.closed == 1);
    assert(wui_tk_cmd_palette_open(&f.palette, CMDS, N_CMDS));
    wui_tk_surface_prepare(&f.surface);
    assert(key(&f, WUI_TK_UI_KEY_CHAR, WUI_TK_UI_MOD_CTRL, 'c'));
    assert(!wui_tk_cmd_palette_is_open(&f.palette) && f.closed == 2);
    teardown(&f);
}

static void keys_move_the_selection_test(void) {
    struct fixture f;
    open_palette(&f);
    assert(wui_tk_list_selected(&f.palette.list) == 0);
    key(&f, WUI_TK_UI_KEY_DOWN, 0, 0);
    assert(wui_tk_list_selected(&f.palette.list) == 1);
    key(&f, WUI_TK_UI_KEY_TAB, WUI_TK_UI_MOD_SHIFT, 0);
    assert(wui_tk_list_selected(&f.palette.list) == 0);
    assert(key(&f, WUI_TK_UI_KEY_TAB, 0, 0));
    assert(wui_tk_list_selected(&f.palette.list) == 0);
    assert(wui_tk_surface_focused(&f.surface) == wui_tk_input_widget(&f.palette.input));
    key(&f, WUI_TK_UI_KEY_PAGE_DOWN, 0, 0);
    key(&f, WUI_TK_UI_KEY_DOWN, 0, 0);
    wui_tk_ui_event repeat = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_ENTER, .action = WUI_TK_UI_KEY_REPEAT }, 0);
    assert(wui_tk_surface_dispatch(&f.surface, &repeat));
    assert(f.activations == 0 && wui_tk_cmd_palette_is_open(&f.palette));
    assert(key(&f, WUI_TK_UI_KEY_ENTER, WUI_TK_UI_MOD_SHIFT, 0));
    assert(f.activations == 1 && f.activated != -1 && f.modifiers == WUI_TK_UI_MOD_SHIFT);
    teardown(&f);
}

static void palette_keys_request_frame_test(void) {
    struct fixture f;
    open_palette(&f);
    wui_tk_surface_take_frame_request(&f.surface);

    type_text(&f, "n");
    assert(wui_tk_surface_frame_pending(&f.surface));
    wui_tk_surface_take_frame_request(&f.surface);

    key(&f, WUI_TK_UI_KEY_DOWN, 0, 0);
    assert(wui_tk_surface_frame_pending(&f.surface));
    wui_tk_surface_take_frame_request(&f.surface);

    key(&f, WUI_TK_UI_KEY_ESCAPE, 0, 0);
    assert(!wui_tk_cmd_palette_is_open(&f.palette));
    assert(wui_tk_surface_frame_pending(&f.surface));
    teardown(&f);
}

static void right_click_opens_text_menu_test(void) {
    struct fixture f;
    open_palette(&f);
    wui_tk_rect2i input = wui_tk_input_widget(&f.palette.input)->bounds;
    wui_tk_ui_event press = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .button = 2,
            .pos = { .x = input.x + 4, .y = input.y + input.height / 2 },
        },
        0);
    assert(wui_tk_surface_dispatch(&f.surface, &press));
    assert(f.menu_opened == 1);
    teardown(&f);
}

static void pointer_test(void) {
    struct fixture f;
    open_palette(&f);
    wui_tk_rect2i row = wui_tk_list_item_rect(&f.palette.list, 1);
    click(&f, wui_tk_vec2i_make(row.x + 4, row.y + row.height / 2));
    assert(f.activated == 2 && f.closed == 1);

    assert(wui_tk_cmd_palette_open(&f.palette, CMDS, N_CMDS));
    wui_tk_surface_prepare(&f.surface);
    wui_tk_rect2i panel = wui_tk_cmd_palette_widget(&f.palette)->bounds;
    click(&f, wui_tk_vec2i_make(panel.x + 1, wui_tk_rect2i_end(panel).y - 1));
    assert(wui_tk_cmd_palette_is_open(&f.palette));
    click(&f, wui_tk_vec2i_make(2, 2));
    assert(!wui_tk_cmd_palette_is_open(&f.palette) && f.closed == 2);
    assert(f.activated == 2);
    teardown(&f);
}

static void paints_inside_its_panel_test(void) {
    struct fixture f;
    open_palette(&f);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    wui_tk_rect2i panel = wui_tk_cmd_palette_widget(&f.palette)->bounds;
    bool placeholder = false;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        const wui_tk_scene_op *op = &f.scene.ops[i];
        if (op->kind == WUI_TK_OP_PUSH_CLIP || op->kind == WUI_TK_OP_POP_CLIP) {
            continue;
        }
        if (!wui_tk_rect2i_contains(panel, wui_tk_vec2i_make(op->bounds_px.x, op->bounds_px.y))) {
            continue;
        }
        wui_tk_str txt = wui_tk_scene_op_text(&f.scene, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && txt.len == 14 &&
            !memcmp(txt.data, "Type a command", 14)) {
            placeholder = true;
        }
    }
    assert(placeholder);
    teardown(&f);
}

static void follows_parent_resize_test(void) {
    struct fixture f;
    open_palette(&f);
    wui_tk_rect2i before = wui_tk_cmd_palette_widget(&f.palette)->bounds;
    assert(before.width == 400);
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(1200, 900));
    wui_tk_rect2i after = wui_tk_cmd_palette_widget(&f.palette)->bounds;
    assert(after.width == 600);
    assert(after.x == (1200 - 600) / 2);
    teardown(&f);
}

static void setup_sheet(
    struct fixture *f,
    wui_tk_css_sheet *sheet,
    bool init_default,
    const char *css,
    wui_tk_css_scale_ctx scale) {
    *sheet = (wui_tk_css_sheet){0};
    if (init_default) {
        wui_tk_css_init_default(sheet);
    }
    assert(wui_tk_css_parse(sheet, wui_tk_cstr(css)) == WUI_TK_OK);
    setup(f, sheet, scale);
}

static void themed_scaled_and_empty_query_test(void) {
    wui_tk_css_sheet sheet;
    struct fixture f;
    setup_sheet(
        &f, &sheet, false,
        ".command-palette { background: #112233; border-color: #445566; }"
        ".menu-item { padding: 4px 1ch; }",
        (wui_tk_css_scale_ctx){ .dpi_scale = 1.5f, .cell_w = 10, .cell_h = 20 });
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    bool themed = false;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        themed |= wui_tk_color_to_argb32(f.scene.ops[i].color0) == 0xff112233u;
    }
    assert(themed);
    wui_tk_debug_view view = { .root = &f.root, .scene = &f.scene, .surface = &f.surface };
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);

    type_text(&f, "no-such-command");
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);
    assert(wui_tk_list_count(&f.palette.list) == 0);
    const wui_tk_scene_op *empty = find_text(&f.scene, "No matching commands");
    assert(empty);
    wui_tk_rect2i box = wui_tk_debug_text_box(&f.scene, empty);
    wui_tk_rect2i panel = wui_tk_cmd_palette_widget(&f.palette)->bounds;
    assert(wui_tk_rect2i_contains(panel, wui_tk_vec2i_make(box.x, box.y)));
    assert(wui_tk_rect2i_contains(
        panel,
        wui_tk_vec2i_make(wui_tk_rect2i_end(box).x - 1, wui_tk_rect2i_end(box).y - 1)));
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

static void query_lines_up_with_labels_test(void) {
    struct fixture f;
    open_palette(&f);
    type_text(&f, "Paste");
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    const wui_tk_scene_op *texts[2] = { NULL, NULL };
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        const wui_tk_scene_op *op = &f.scene.ops[i];
        wui_tk_str txt = wui_tk_scene_op_text(&f.scene, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && txt.len == 5 && !memcmp(txt.data, "Paste", 5)) {
            texts[texts[0] ? 1 : 0] = op;
        }
    }
    assert(texts[0] && texts[1]);
    assert(wui_tk_debug_text_box(&f.scene, texts[0]).x ==
           wui_tk_debug_text_box(&f.scene, texts[1]).x);
    teardown(&f);
}

static void sheet_colors_follow_opacity_test(void) {
    wui_tk_css_sheet sheet;
    struct fixture f;
    setup_sheet(
        &f, &sheet, true,
        ".command-palette { opacity: 0.5; background: #1e1e2e;"
        " border-color: #45475a; }",
        (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    bool saw_bg = false, saw_sep = false;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        const wui_tk_scene_op *op = &f.scene.ops[i];
        if (op->kind != WUI_TK_OP_RECT) {
            continue;
        }
        uint32_t c = wui_tk_color_to_argb32(op->color0);
        if (c == 0x801E1E2Eu) {
            saw_bg = true;
        }
        if (c == 0x8045475Au) {
            saw_sep = true;
        }
    }
    assert(saw_bg && saw_sep);
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

static void setup_overlay(struct fixture *f) {
    *f = (struct fixture){ .activated = -1 };
    wui_tk_widget_init(&f->root, NULL, NULL);
    wui_tk_button_init(&f->behind);
    wui_tk_cmd_palette_init(&f->palette);
    wui_tk_widget_set_action_handler(wui_tk_cmd_palette_widget(&f->palette), on_action, f);
    assert(wui_tk_widget_add_child(&f->root, wui_tk_button_widget(&f->behind)));
    wui_tk_surface_set_scale(
        &f->surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    wui_tk_surface_set_root(&f->surface, &f->root);
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(800, 600));
    assert(wui_tk_surface_add_overlay(&f->surface, wui_tk_cmd_palette_widget(&f->palette)));
    wui_tk_surface_focus(&f->surface, wui_tk_button_widget(&f->behind));
}

static bool scene_paints_panel(struct fixture *f) {
    assert(wui_tk_surface_build_scene(&f->surface, &f->scene) == WUI_TK_OK);
    wui_tk_rect2i panel = wui_tk_cmd_palette_widget(&f->palette)->bounds;
    for (uint32_t i = 0; i < f->scene.op_count; i++) {
        const wui_tk_scene_op *op = &f->scene.ops[i];
        if (op->kind == WUI_TK_OP_RECT && wui_tk_rect2i_eq(op->bounds_px, panel)) {
            return !wui_tk_rect2i_is_empty(panel);
        }
    }
    return false;
}

static void assert_overlay_open(struct fixture *f) {
    assert(wui_tk_cmd_palette_is_open(&f->palette));
    assert(wui_tk_surface_overlay_count(&f->surface) == 1);
    assert(wui_tk_surface_focused(&f->surface) == wui_tk_input_widget(&f->palette.input));
    assert(wui_tk_list_count(&f->palette.list) == N_CMDS);
    assert(scene_paints_panel(f));
}

static void overlay_open_close_open_test(void) {
    struct fixture f;
    setup_overlay(&f);
    assert(wui_tk_surface_overlay_count(&f.surface) == 1);

    assert(wui_tk_cmd_palette_open(&f.palette, CMDS, N_CMDS));
    wui_tk_surface_prepare(&f.surface);
    assert_overlay_open(&f);

    wui_tk_cmd_palette_close(&f.palette);
    wui_tk_surface_prepare(&f.surface);
    assert(!wui_tk_cmd_palette_is_open(&f.palette));
    assert(wui_tk_surface_overlay_count(&f.surface) == 1);
    assert(!scene_paints_panel(&f));

    assert(wui_tk_cmd_palette_open(&f.palette, CMDS, N_CMDS));
    wui_tk_surface_prepare(&f.surface);
    assert_overlay_open(&f);

    wui_tk_ui_event press = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = { .x = 10, .y = 560 },
        },
        0);
    wui_tk_surface_dispatch(&f.surface, &press);
    wui_tk_surface_prepare(&f.surface);
    assert(!wui_tk_cmd_palette_is_open(&f.palette));
    assert(wui_tk_surface_overlay_count(&f.surface) == 1);

    teardown(&f);
}

static void overlay_removed_on_detach_test(void) {
    struct fixture f;
    setup_overlay(&f);
    assert(wui_tk_cmd_palette_open(&f.palette, CMDS, N_CMDS));
    wui_tk_surface_prepare(&f.surface);
    assert(wui_tk_surface_overlay_count(&f.surface) == 1);

    wui_tk_widget_destroy(wui_tk_cmd_palette_widget(&f.palette));
    assert(wui_tk_surface_overlay_count(&f.surface) == 0);
    wui_tk_surface_prepare(&f.surface);
    teardown(&f);
}

static bool reopen_palette_on_activate(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata) {
    (void)source;
    struct fixture *f = userdata;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        f->activations++;
        static const wui_tk_palette_cmd SUB[] = {
            { .label = "Sub Command", .action = 99 },
        };
        assert(wui_tk_cmd_palette_open(&f->palette, SUB, 1));
    }
    return true;
}

static void palette_destroyed_and_reopen_in_activate_test(void) {
    /* Reopening the palette inside its activate handler must stay open. */
    struct fixture f;
    setup(&f, NULL, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    wui_tk_widget_set_action_handler(
        wui_tk_cmd_palette_widget(&f.palette), reopen_palette_on_activate, &f);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_ui_event enter = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER, .action = WUI_TK_UI_KEY_PRESS }, 0u);
    assert(wui_tk_surface_dispatch(&f.surface, &enter));
    wui_tk_surface_prepare(&f.surface);
    assert(f.activations == 1);
    assert(wui_tk_cmd_palette_is_open(&f.palette));
    assert(wui_tk_list_count(&f.palette.list) == 1);
    teardown(&f);

    /* Opening a destroyed palette fails cleanly without allocating or crashing. */
    wui_tk_cmd_palette dead = {0};
    wui_tk_cmd_palette_init(&dead);
    wui_tk_widget_destroy(wui_tk_cmd_palette_widget(&dead));
    assert(!wui_tk_cmd_palette_open(&dead, CMDS, N_CMDS));
    assert(!wui_tk_cmd_palette_is_open(&dead));
}

static bool destroy_on_focus_in(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    (void)widget;
    wui_tk_widget **victim = userdata;
    if (event->kind == WUI_TK_EVENT_FOCUS_IN && *victim) {
        wui_tk_widget *w = *victim;
        *victim = NULL;
        wui_tk_widget_destroy(w);
    }
    return false;
}

/* Closing the palette moves the focus back, and that focus handler destroys the palette. */
static void palette_destroyed_by_focus_while_closing_test(void) {
    wui_tk_surface *surface = wui_tk_surface_create(NULL);
    wui_tk_widget *root = wui_tk_column_new(NULL);
    wui_tk_widget *opener = wui_tk_button_widget(wui_tk_button_new(root, "Open"));
    wui_tk_cmd_palette *palette = wui_tk_cmd_palette_new(root);
    wui_tk_widget *victim = NULL;
    assert(surface && root && opener && palette);
    wui_tk_widget_set_event_handler(opener, destroy_on_focus_in, &victim);
    assert(wui_tk_surface_set_root(surface, root));
    wui_tk_surface_resize(surface, wui_tk_vec2i_make(600, 300));
    wui_tk_surface_focus(surface, opener);
    assert(wui_tk_cmd_palette_open(palette, CMDS, N_CMDS));
    victim = wui_tk_cmd_palette_widget(palette);
    wui_tk_cmd_palette_close(palette);
    assert(!victim);
    assert(wui_tk_surface_focused(surface) == opener);
    wui_tk_surface_destroy(surface);
    wui_tk_widget_destroy(root);
}

int main(void) {
    overlay_open_close_open_test();
    overlay_removed_on_detach_test();
    filter_and_activate_test();
    backspace_widens_the_filter_test();
    paste_goes_into_the_query_test();
    escape_and_ctrl_c_close_test();
    keys_move_the_selection_test();
    palette_keys_request_frame_test();
    right_click_opens_text_menu_test();
    pointer_test();
    paints_inside_its_panel_test();
    follows_parent_resize_test();
    themed_scaled_and_empty_query_test();
    query_lines_up_with_labels_test();
    sheet_colors_follow_opacity_test();
    palette_destroyed_and_reopen_in_activate_test();
    palette_destroyed_by_focus_while_closing_test();
    wui_tk_ui_shutdown();
    puts("PASS: palette tests");
    return 0;
}
