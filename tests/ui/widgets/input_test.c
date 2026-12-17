#define _POSIX_C_SOURCE 200809L
#include "../../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/accessibility.h"
#include "wui_tk/color.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#define FAMILY_EMOJI "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"

struct fixture {
    wui_tk_surface surface;
    wui_tk_input in;
    wui_tk_scene scene;
    int changes;
    int menus;
    wui_tk_vec2i menu_at;
};

static bool on_change(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct fixture *f = userdata;
    if (action->kind == WUI_TK_ACTION_CHANGE) {
        f->changes++;
    }
    if (action->kind == WUI_TK_ACTION_MENU) {
        f->menus++;
        f->menu_at = action->pos;
    }
    return false;
}

static void setup_scaled(
    struct fixture *f,
    const char *text,
    wui_tk_css_scale_ctx scale) {
    *f = (struct fixture){0};
    wui_tk_input_init(&f->in);
    wui_tk_input_set_text(&f->in, text);
    wui_tk_widget_set_action_handler(wui_tk_input_widget(&f->in), on_change, f);
    wui_tk_surface_set_scale(&f->surface, scale);
    wui_tk_surface_set_root(&f->surface, wui_tk_input_widget(&f->in));
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(200, 24));
    wui_tk_surface_focus(&f->surface, wui_tk_input_widget(&f->in));
    f->changes = 0;
}

static void setup(struct fixture *f, const char *text) {
    setup_scaled(
        f, text, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
}

static void teardown(struct fixture *f) {
    wui_tk_surface_destroy(&f->surface);
    wui_tk_widget_destroy(wui_tk_input_widget(&f->in));
    wui_tk_scene_destroy(&f->scene);
}

static bool key(struct fixture *f, wui_tk_ui_key k, unsigned mods) {
    wui_tk_ui_event e = wui_tk_ui_event_key(
        (wui_tk_key_event){
            .key = (uint8_t)k,
            .mods = mods,
            .edit_unit = wui_tk_edit_unit_for_mods(mods, WUI_TK_EDIT_BINDINGS_DEFAULT),
            .edit_command = wui_tk_edit_command_for_key(
                k, 0, mods, WUI_TK_EDIT_BINDINGS_DEFAULT),
        },
        0);
    return wui_tk_surface_dispatch(&f->surface, &e);
}

static bool ch(struct fixture *f, uint32_t cp, unsigned mods) {
    wui_tk_ui_event e = wui_tk_ui_event_key(
        (wui_tk_key_event){
            .key = WUI_TK_UI_KEY_CHAR,
            .text = cp,
            .mods = mods,
            .edit_command = wui_tk_edit_command_for_key(
                WUI_TK_UI_KEY_CHAR, cp, mods, WUI_TK_EDIT_BINDINGS_DEFAULT),
        },
        0);
    return wui_tk_surface_dispatch(&f->surface, &e);
}

static bool pointer(struct fixture *f, wui_tk_pointer_kind kind, int x, int button) {
    wui_tk_ui_event e = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = kind,
            .pos = { .x = x, .y = 12 },
            .button = (uint32_t)button,
        },
        0);
    return wui_tk_surface_dispatch(&f->surface, &e);
}

static bool pointer_at_time(
    struct fixture *f,
    wui_tk_pointer_kind kind,
    int x,
    uint64_t time) {
    wui_tk_ui_event e = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = kind,
            .pos = { .x = x, .y = 12 },
        },
        time);
    return wui_tk_surface_dispatch(&f->surface, &e);
}

static const char *text(const struct fixture *f) {
    return wui_tk_input_text(&f->in);
}

static bool scene_has_text(const wui_tk_scene *s, const char *t) {
    for (uint32_t i = 0; i < s->op_count; i++) {
        const wui_tk_scene_op *op = &s->ops[i];
        wui_tk_str txt = wui_tk_scene_op_text(s, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && txt.len == strlen(t) &&
            !memcmp(txt.data, t, txt.len)) {
            return true;
        }
    }
    return false;
}

static void insert_at_caret_test(void) {
    struct fixture f;
    setup(&f, "");
    assert(ch(&f, 'h', 0) && ch(&f, 'i', 0));
    assert(!strcmp(text(&f), "hi") && wui_tk_input_caret(&f.in) == 2);
    assert(f.changes == 2);
    assert(key(&f, WUI_TK_UI_KEY_LEFT, 0));
    assert(ch(&f, 'e', 0));
    assert(!strcmp(text(&f), "hei") && wui_tk_input_caret(&f.in) == 2);
    teardown(&f);
}

static void programmatic_text_without_action_test(void) {
    struct fixture f;
    setup(&f, "old");
    assert(ch(&f, '!', 0));
    assert(f.changes == 1);
    wui_tk_surface_take_frame_request(&f.surface);

    wui_tk_input_set_text(&f.in, "new");
    assert(!strcmp(text(&f), "new"));
    assert(wui_tk_input_caret(&f.in) == 3);
    assert(f.changes == 1);
    assert(wui_tk_surface_frame_pending(&f.surface));
    assert(!wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));

    assert(ch(&f, '!', 0));
    assert(!strcmp(text(&f), "new!"));
    assert(f.changes == 2);
    wui_tk_input_set_text(&f.in, "reset");
    assert(f.changes == 2);
    teardown(&f);
}

static void backspace_delete_test(void) {
    struct fixture f;
    setup(&f, "abc");
    assert(key(&f, WUI_TK_UI_KEY_BACKSPACE, 0));
    assert(!strcmp(text(&f), "ab"));
    assert(key(&f, WUI_TK_UI_KEY_HOME, 0));
    assert(key(&f, WUI_TK_UI_KEY_DELETE, 0));
    assert(!strcmp(text(&f), "b") && wui_tk_input_caret(&f.in) == 0);
    teardown(&f);
}

static void selection_replace_test(void) {
    struct fixture f;
    setup(&f, "hello");
    key(&f, WUI_TK_UI_KEY_LEFT, WUI_TK_UI_MOD_SHIFT);
    key(&f, WUI_TK_UI_KEY_LEFT, WUI_TK_UI_MOD_SHIFT);
    size_t s, e;
    assert(wui_tk_input_selection(&f.in, &s, &e) && s == 3 && e == 5);
    assert(ch(&f, 'y', 0));
    assert(!strcmp(text(&f), "hely"));
    assert(!wui_tk_input_selection(&f.in, &s, &e));
    assert(wui_tk_input_caret(&f.in) == 4);
    teardown(&f);
}

static void select_all_type_test(void) {
    struct fixture f;
    setup(&f, "old");
    assert(ch(&f, 'a', WUI_TK_UI_MOD_CTRL));
    size_t s, e;
    assert(wui_tk_input_selection(&f.in, &s, &e));
    assert(s == 0 && e == 3);
    assert(ch(&f, 'x', 0));
    assert(!strcmp(text(&f), "x"));
    teardown(&f);
}

static void shift_extend_test(void) {
    struct fixture f;
    setup(&f, "abcd");
    key(&f, WUI_TK_UI_KEY_HOME, 0);
    key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_SHIFT);
    key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_SHIFT);
    size_t s, e;
    assert(wui_tk_input_selection(&f.in, &s, &e) && s == 0 && e == 2);
    key(&f, WUI_TK_UI_KEY_RIGHT, 0);
    assert(!wui_tk_input_selection(&f.in, &s, &e));
    assert(wui_tk_input_caret(&f.in) == 2);
    key(&f, WUI_TK_UI_KEY_RIGHT, 0);
    assert(wui_tk_input_caret(&f.in) == 3);
    teardown(&f);
}

static void word_jump_test(void) {
    struct fixture f;
    setup(&f, "foo  bar_baz qux");
    key(&f, WUI_TK_UI_KEY_HOME, 0);
    key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_CTRL);
    assert(wui_tk_input_caret(&f.in) == 5);
    key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_CTRL);
    assert(wui_tk_input_caret(&f.in) == 13);
    key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_CTRL);
    assert(wui_tk_input_caret(&f.in) == strlen("foo  bar_baz qux"));
    key(&f, WUI_TK_UI_KEY_LEFT, WUI_TK_UI_MOD_CTRL);
    assert(wui_tk_input_caret(&f.in) == 13);
    key(&f, WUI_TK_UI_KEY_LEFT, WUI_TK_UI_MOD_CTRL);
    assert(wui_tk_input_caret(&f.in) == 5);
    teardown(&f);
}

static void word_delete_test(void) {
    struct fixture f;
    setup(&f, "foo bar");
    key(&f, WUI_TK_UI_KEY_BACKSPACE, WUI_TK_UI_MOD_CTRL);
    assert(!strcmp(text(&f), "foo "));
    key(&f, WUI_TK_UI_KEY_BACKSPACE, WUI_TK_UI_MOD_CTRL);
    assert(!strcmp(text(&f), ""));
    wui_tk_input_set_text(&f.in, "  foo bar");
    key(&f, WUI_TK_UI_KEY_HOME, 0);
    key(&f, WUI_TK_UI_KEY_DELETE, WUI_TK_UI_MOD_CTRL);
    assert(!strcmp(text(&f), "foo bar"));
    teardown(&f);
}

static void utf8_caret_test(void) {
    struct fixture f;
    setup(&f, "a\xc3\xa9\xe4\xb8\xad");
    assert(wui_tk_input_caret(&f.in) == 6);
    key(&f, WUI_TK_UI_KEY_LEFT, 0);
    assert(wui_tk_input_caret(&f.in) == 3);
    key(&f, WUI_TK_UI_KEY_LEFT, 0);
    assert(wui_tk_input_caret(&f.in) == 1);
    key(&f, WUI_TK_UI_KEY_BACKSPACE, 0);
    assert(!strcmp(text(&f), "\xc3\xa9\xe4\xb8\xad"));
    assert(ch(&f, 0x00e9, 0));
    assert(!strcmp(text(&f), "\xc3\xa9\xc3\xa9\xe4\xb8\xad"));
    assert(wui_tk_input_caret(&f.in) == 2);
    teardown(&f);
}

static void long_insert_keeps_utf8_text_test(void) {
    struct fixture f;
    char full[2048];
    memset(full, 'a', sizeof(full) - 1);
    full[sizeof(full) - 1] = '\0';
    setup(&f, full);
    assert(wui_tk_input_insert_text(&f.in, "\xc3\xa9\xe4\xb8\xad"));
    assert(strlen(text(&f)) == sizeof(full) - 1 + 5);
    assert(!strcmp(text(&f) + sizeof(full) - 1, "\xc3\xa9\xe4\xb8\xad"));
    teardown(&f);
}

static void long_paste_undo_and_alias_test(void) {
    struct fixture f;
    setup(&f, "start");
    char bytes[4096];
    memset(bytes, 'x', sizeof(bytes));
    memcpy(bytes + sizeof(bytes) - 4, "\xF0\x9F\x98\x80", 4);
    wui_tk_ui_event event = wui_tk_ui_event_paste(bytes, sizeof(bytes), 0);
    assert(wui_tk_surface_dispatch(&f.surface, &event));
    assert(strlen(text(&f)) == sizeof(bytes) + 5);
    assert(!memcmp(text(&f), "start", 5));
    assert(!memcmp(text(&f) + 5, bytes, sizeof(bytes)));
    assert(f.changes == 1);
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(!strcmp(text(&f), "start"));
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_REDO));
    assert(strlen(text(&f)) == sizeof(bytes) + 5);
    const char *same = text(&f);
    assert(wui_tk_input_insert_text(&f.in, same));
    assert(strlen(text(&f)) == 2 * (sizeof(bytes) + 5));
    assert(!memcmp(text(&f), text(&f) + sizeof(bytes) + 5, sizeof(bytes) + 5));

    wui_tk_input_select_all(&f.in);
    size_t start, end;
    assert(wui_tk_input_selection(&f.in, &start, &end));
    event = wui_tk_ui_event_paste("x", SIZE_MAX, 0);
    assert(!wui_tk_surface_dispatch(&f.surface, &event));
    assert(wui_tk_input_selection(&f.in, NULL, NULL));
    assert(strlen(text(&f)) == 2 * (sizeof(bytes) + 5));
    int before = f.changes;
    event = wui_tk_ui_event_paste("new", 3, 0);
    assert(wui_tk_surface_dispatch(&f.surface, &event));
    assert(!strcmp(text(&f), "new"));
    assert(f.changes == before + 1);
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(strlen(text(&f)) == 2 * (sizeof(bytes) + 5));
    teardown(&f);
}

static void long_accessible_value_test(void) {
    struct fixture f;
    setup(&f, "old");
    char value[4096];
    memset(value, 'z', sizeof(value) - 5);
    memcpy(value + sizeof(value) - 5, "\xF0\x9F\x98\x80", 5);
    wui_tk_accessibility_action_request request = {
        .node_id = wui_tk_widget_accessibility_id(wui_tk_input_widget(&f.in)),
        .action = WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE,
        .value = value,
        .caret_offset = sizeof(value) - 2,
    };
    assert(wui_tk_accessibility_dispatch_action(wui_tk_input_widget(&f.in), &request));
    assert(!strcmp(text(&f), value));
    assert(wui_tk_input_caret(&f.in) == sizeof(value) - 5);
    assert(f.changes == 1);
    wui_tk_accessibility_tree tree = {0};
    assert(wui_tk_accessibility_tree_build(wui_tk_input_widget(&f.in), &tree));
    const wui_tk_accessibility_node *node =
        wui_tk_accessibility_tree_find(&tree, request.node_id);
    assert(node && !strcmp(node->value, value));
    wui_tk_accessibility_tree_destroy(&tree);
    teardown(&f);
}

static void text_and_paste_insert_clean_text_test(void) {
    struct fixture f;
    setup(&f, "ab");
    key(&f, WUI_TK_UI_KEY_LEFT, 0);
    wui_tk_ui_event e = wui_tk_ui_event_text("X\nY\tZ", 5, 0);
    assert(wui_tk_surface_dispatch(&f.surface, &e));
    assert(!strcmp(text(&f), "aXYZb") && wui_tk_input_caret(&f.in) == 4);
    e = wui_tk_ui_event_paste("\x01\x02", 2, 0);
    assert(!wui_tk_surface_dispatch(&f.surface, &e));
    e = wui_tk_ui_event_paste("12", 2, 0);
    assert(wui_tk_surface_dispatch(&f.surface, &e));
    assert(!strcmp(text(&f), "aXYZ12b"));
    teardown(&f);
}

static void placeholder_test(void) {
    struct fixture f;
    setup(&f, "");
    wui_tk_input_set_placeholder(&f.in, "Search...");
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text(&f.scene, "Search..."));
    ch(&f, 'q', 0);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(!scene_has_text(&f.scene, "Search..."));
    teardown(&f);
}

static void long_placeholder_test(void) {
    struct fixture f;
    setup(&f, "");
    char placeholder[300];
    memset(placeholder, 'p', sizeof(placeholder) - 1);
    placeholder[sizeof(placeholder) - 1] = '\0';
    assert(wui_tk_input_set_placeholder(&f.in, placeholder) == WUI_TK_OK);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text(&f.scene, placeholder));
    teardown(&f);
}

static void blink_test(void) {
    struct fixture f;
    setup(&f, "x");
    wui_tk_surface_tick(&f.surface, 1000);
    assert(wui_tk_surface_next_deadline(&f.surface) == 1500);
    wui_tk_surface_tick(&f.surface, 1200);
    assert(wui_tk_surface_next_deadline(&f.surface) == 1500);
    wui_tk_surface_tick(&f.surface, 1600);
    assert(wui_tk_surface_next_deadline(&f.surface) == 2000);
    wui_tk_surface_focus(&f.surface, NULL);
    wui_tk_surface_tick(&f.surface, 1700);
    assert(wui_tk_surface_next_deadline(&f.surface) == 0);
    teardown(&f);
}

static bool scene_has_caret(const wui_tk_scene *s) {
    for (uint32_t i = 0; i < s->op_count; i++) {
        const wui_tk_scene_op *op = &s->ops[i];
        if (op->kind == WUI_TK_OP_RECT && op->bounds_px.width <= 3 &&
            op->bounds_px.height >= 8) {
            return true;
        }
    }
    return false;
}

static void caret_shows_only_with_focus_test(void) {
    struct fixture f;
    setup(&f, "edit me");
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text(&f.scene, "edit me") && scene_has_caret(&f.scene));
    wui_tk_surface_focus(&f.surface, NULL);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(!scene_has_caret(&f.scene));
    teardown(&f);
}

static const char PART_SHEET_A[] =
    ".text-input-text { color: #112233; }"
    ".text-input-text.empty { color: #334455; }"
    ".text-input-selection { background: #556677; }"
    ".text-input-caret { background: #8899aa; }";

static const char PART_SHEET_B[] =
    ".text-input-text { color: #aabbcc; }"
    ".text-input-text.empty { color: #ddeeff; }"
    ".text-input-selection { background: #102030; }"
    ".text-input-caret { background: #405060; }";

static bool scene_has_rect_color(const wui_tk_scene *s, uint32_t color) {
    for (uint32_t i = 0; i < s->op_count; i++) {
        if (s->ops[i].kind == WUI_TK_OP_RECT &&
            wui_tk_color_to_argb32(s->ops[i].color0) == color) {
            return true;
        }
    }
    return false;
}

static bool scene_has_text_color(const wui_tk_scene *s, const char *t, uint32_t color) {
    for (uint32_t i = 0; i < s->op_count; i++) {
        const wui_tk_scene_op *op = &s->ops[i];
        wui_tk_str txt = wui_tk_scene_op_text(s, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && txt.len == strlen(t) &&
            !memcmp(txt.data, t, txt.len) && wui_tk_color_to_argb32(op->color0) == color) {
            return true;
        }
    }
    return false;
}

static void part_colors_test(void) {
    wui_tk_css_sheet sheet_a = {0};
    wui_tk_css_sheet sheet_b = {0};
    assert(wui_tk_css_parse(&sheet_a, WUI_TK_LIT(PART_SHEET_A)) == WUI_TK_OK);
    assert(wui_tk_css_parse(&sheet_b, WUI_TK_LIT(PART_SHEET_B)) == WUI_TK_OK);

    struct fixture f;
    setup(&f, "edit");
    wui_tk_input_set_placeholder(&f.in, "Search");
    wui_tk_surface_set_sheet(&f.surface, &sheet_a);
    wui_tk_input_select_all(&f.in);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text_color(&f.scene, "edit", 0xFF112233u));
    assert(scene_has_rect_color(&f.scene, 0xFF556677u));
    assert(scene_has_rect_color(&f.scene, 0xFF8899AAu));

    wui_tk_input_clear(&f.in);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text_color(&f.scene, "Search", 0xFF334455u));
    assert(!scene_has_rect_color(&f.scene, 0xFF556677u));

    wui_tk_surface_set_sheet(&f.surface, &sheet_b);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text_color(&f.scene, "Search", 0xFFDDEEFFu));
    assert(scene_has_rect_color(&f.scene, 0xFF405060u));

    wui_tk_input_set_text(&f.in, "edit");
    wui_tk_input_select_all(&f.in);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text_color(&f.scene, "edit", 0xFFAABBCCu));
    assert(scene_has_rect_color(&f.scene, 0xFF102030u));
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet_a);
    wui_tk_css_sheet_clear(&sheet_b);
}

static void pointer_test(void) {
    struct fixture f;
    setup_scaled(
        &f, "abcd", (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 10, .cell_h = 20 });
    int inset = wui_tk_input_text_inset(&f.in);
    assert(pointer(&f, WUI_TK_POINTER_PRESS, inset + 20, 0));
    assert(wui_tk_input_caret(&f.in) == 2);
    assert(pointer(&f, WUI_TK_POINTER_MOTION, inset - 5, 0));
    size_t s, e;
    assert(wui_tk_input_selection(&f.in, &s, &e) && s == 0 && e == 2);
    assert(pointer(&f, WUI_TK_POINTER_RELEASE, inset - 5, 0));
    size_t caret = wui_tk_input_caret(&f.in);
    assert(!pointer(&f, WUI_TK_POINTER_MOTION, inset + 30, 0));
    assert(wui_tk_input_caret(&f.in) == caret);
    pointer(&f, WUI_TK_POINTER_PRESS, inset + 10, 2);
    assert(wui_tk_input_caret(&f.in) == caret);
    assert(f.menus == 1 && f.menu_at.x == inset + 10);
    teardown(&f);
}

static void wide_cluster_click_test(void) {
    struct fixture f;
    setup_scaled(
        &f, FAMILY_EMOJI, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 10, .cell_h = 20 });
    int inset = wui_tk_input_text_inset(&f.in);
    size_t end = strlen(FAMILY_EMOJI);
    bool saw_start = false, saw_end = false;
    uint64_t time = 0;
    for (int x = inset; x < inset + 100; x++) {
        time += 1000;
        assert(pointer_at_time(&f, WUI_TK_POINTER_PRESS, x, time));
        assert(pointer_at_time(&f, WUI_TK_POINTER_RELEASE, x, time + 1));
        size_t caret = wui_tk_input_caret(&f.in);
        assert(caret == 0 || caret == end);
        saw_start |= caret == 0;
        saw_end |= caret == end;
    }
    assert(saw_start && saw_end);
    teardown(&f);
}

static void keys_for_the_parent_pass_through_test(void) {
    struct fixture f;
    setup(&f, "x");
    assert(!key(&f, WUI_TK_UI_KEY_ENTER, 0));
    assert(!key(&f, WUI_TK_UI_KEY_ESCAPE, 0));
    assert(!key(&f, WUI_TK_UI_KEY_UP, 0));
    assert(!key(&f, WUI_TK_UI_KEY_PAGE_DOWN, 0));
    assert(!ch(&f, 'q', WUI_TK_UI_MOD_ALT));
    assert(!strcmp(text(&f), "x"));
    teardown(&f);
}

static void attached_layout_is_stable_test(void) {
    wui_tk_box box = {0};
    wui_tk_input in = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_css_sheet sheet = {0};
    wui_tk_box_init(&box);
    wui_tk_widget_set_style_identity(wui_tk_box_widget(&box), "padded", NULL, "box");
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".padded { padding: 30px 40px; }")) == WUI_TK_OK);
    wui_tk_input_init(&in);
    wui_tk_input_set_text(&in, "abcd");
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&box), wui_tk_input_widget(&in)));
    wui_tk_surface_set_scale(
        &surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 10, .cell_h = 20 });
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_root(&surface, wui_tk_box_widget(&box));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(400, 100));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    (void)wui_tk_surface_take_frame_request(&surface);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(!wui_tk_surface_frame_pending(&surface));

    wui_tk_widget *widget = wui_tk_input_widget(&in);
    assert(widget->bounds.x == 40 && widget->bounds.y == 30);
    bool inside = false;
    for (uint32_t i = 0; i < scene.op_count; i++) {
        inside |= scene.ops[i].kind == WUI_TK_OP_GRID_TEXT &&
                  wui_tk_rect2i_contains(
                      widget->bounds,
                      wui_tk_vec2i_make(scene.ops[i].bounds_px.x, scene.ops[i].bounds_px.y));
    }
    assert(inside);

    int x = 40 + wui_tk_input_text_inset(&in) + 30;
    wui_tk_ui_event press = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = { .x = x, .y = 40 },
        },
        1);
    assert(wui_tk_surface_dispatch(&surface, &press));
    assert(wui_tk_input_caret(&in) == 3);
    press.data.pointer.pos = wui_tk_vec2i_make(36, 10);
    assert(!wui_tk_surface_dispatch(&surface, &press));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(wui_tk_box_widget(&box));
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static void assert_text_at_start(struct fixture *f) {
    assert(wui_tk_surface_build_scene(&f->surface, &f->scene) == WUI_TK_OK);
    for (uint32_t i = 0; i < f->scene.op_count; i++) {
        const wui_tk_scene_op *op = &f->scene.ops[i];
        wui_tk_str txt = wui_tk_scene_op_text(&f->scene, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && txt.len == strlen(text(f)) &&
            !memcmp(txt.data, text(f), txt.len)) {
            assert(op->bounds_px.x == f->in.widget.bounds.x + wui_tk_input_text_inset(&f->in));
            return;
        }
    }
    assert(false);
}

static void text_fits_after_layout_test(void) {
    struct fixture f;
    setup(&f, "FiraCode Nerd Font Mono");
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(400, 24));
    assert_text_at_start(&f);
    wui_tk_surface_set_scale(
        &f.surface, (wui_tk_css_scale_ctx){ .dpi_scale = 2, .cell_w = 16, .cell_h = 32 });
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(600, 48));
    assert_text_at_start(&f);
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(120, 48));
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(600, 48));
    assert_text_at_start(&f);
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(120, 48));
    wui_tk_input_set_text(&f.in, "Hi");
    assert_text_at_start(&f);
    teardown(&f);
}

static void text_cursor_test(void) {
    struct fixture f;
    setup(&f, "Text");
    pointer(&f, WUI_TK_POINTER_MOTION, 40, 0);
    assert(wui_tk_surface_cursor(&f.surface) == WUI_TK_CURSOR_TEXT_INPUT);
    pointer(&f, WUI_TK_POINTER_MOTION, 220, 0);
    assert(wui_tk_surface_cursor(&f.surface) == WUI_TK_CURSOR_ARROW);
    teardown(&f);
}

static bool mac_key(struct fixture *f, wui_tk_ui_key key_code, unsigned mods) {
    wui_tk_ui_event event = wui_tk_ui_event_key(
        (wui_tk_key_event){
            .key = (uint8_t)key_code,
            .mods = mods,
            .edit_unit = wui_tk_edit_unit_for_mods(mods, WUI_TK_EDIT_BINDINGS_MACOS),
            .edit_command = wui_tk_edit_command_for_key(
                key_code, 0, mods, WUI_TK_EDIT_BINDINGS_MACOS),
        },
        0);
    return wui_tk_surface_dispatch(&f->surface, &event);
}

static void mac_editing_test(void) {
    struct fixture f;
    setup(&f, "foo  bar baz");
    key(&f, WUI_TK_UI_KEY_HOME, 0);
    assert(mac_key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_ALT));
    assert(wui_tk_input_caret(&f.in) == 3);
    assert(mac_key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_SHIFT));
    size_t start, end;
    assert(wui_tk_input_selection(&f.in, &start, &end) && start == 3 && end == 8);
    assert(mac_key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_SUPER));
    assert(wui_tk_input_caret(&f.in) == 12);
    assert(!wui_tk_input_selection(&f.in, NULL, NULL));
    assert(mac_key(&f, WUI_TK_UI_KEY_LEFT, WUI_TK_UI_MOD_SUPER | WUI_TK_UI_MOD_SHIFT));
    assert(wui_tk_input_selection(&f.in, &start, &end) && start == 0 && end == 12);
    assert(mac_key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_SUPER));
    assert(mac_key(&f, WUI_TK_UI_KEY_BACKSPACE, WUI_TK_UI_MOD_ALT));
    assert(!strcmp(text(&f), "foo  bar "));
    assert(mac_key(&f, WUI_TK_UI_KEY_BACKSPACE, WUI_TK_UI_MOD_SUPER));
    assert(!strcmp(text(&f), ""));
    wui_tk_input_set_text(&f.in, "foo  bar baz");
    assert(mac_key(&f, WUI_TK_UI_KEY_LEFT, WUI_TK_UI_MOD_ALT));
    assert(wui_tk_input_caret(&f.in) == 9);
    assert(mac_key(&f, WUI_TK_UI_KEY_DELETE, WUI_TK_UI_MOD_SUPER));
    assert(!strcmp(text(&f), "foo  bar "));
    key(&f, WUI_TK_UI_KEY_HOME, 0);
    assert(mac_key(&f, WUI_TK_UI_KEY_DELETE, WUI_TK_UI_MOD_ALT));
    assert(!strcmp(text(&f), "  bar "));
    teardown(&f);
}

static void keep_copied(void *userdata, wui_tk_str copied_text) {
    char **copied = userdata;
    free(*copied);
    *copied = malloc(copied_text.len + 1u);
    assert(*copied);
    if (copied_text.len > 0u) {
        memcpy(*copied, copied_text.data, copied_text.len);
    }
    (*copied)[copied_text.len] = '\0';
}

static void paste_text(void *userdata) {
    (void)userdata;
}

static void long_clipboard_and_kill_test(void) {
    char value[4096];
    memset(value, 'a', sizeof(value) - 5);
    memcpy(value + sizeof(value) - 5, "\xF0\x9F\x98\x80", 5);
    char *copied = NULL;
    const wui_tk_surface_host host = { .copy_text = keep_copied };
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, &copied);
    wui_tk_input in = {0};
    assert(wui_tk_input_set_text(&in, value) == WUI_TK_OK);
    assert(wui_tk_surface_set_root(&surface, wui_tk_input_widget(&in)));
    wui_tk_input_select_all(&in);
    assert(wui_tk_input_command(&in, WUI_TK_EDIT_COPY));
    assert(copied && !strcmp(copied, value));
    assert(wui_tk_input_command(&in, WUI_TK_EDIT_CUT));
    assert(!wui_tk_input_text(&in)[0]);
    assert(wui_tk_input_command(&in, WUI_TK_EDIT_UNDO));
    assert(!strcmp(wui_tk_input_text(&in), value));
    assert(wui_tk_input_command(&in, WUI_TK_EDIT_REDO));
    assert(!wui_tk_input_text(&in)[0]);
    assert(wui_tk_input_set_text(&in, value) == WUI_TK_OK);
    assert(wui_tk_input_command(&in, WUI_TK_EDIT_KILL_START));
    assert(!wui_tk_input_text(&in)[0]);
    assert(wui_tk_input_command(&in, WUI_TK_EDIT_YANK));
    assert(!strcmp(wui_tk_input_text(&in), value));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(wui_tk_input_widget(&in));
    free(copied);
}

static void typing_burst_is_one_undo_step_test(void) {
    struct fixture f;
    setup(&f, "");
    assert(ch(&f, 'a', 0) && ch(&f, 'b', 0) && ch(&f, 0x00e9, 0));
    assert(!strcmp(text(&f), "ab\xc3\xa9"));
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(!text(&f)[0]);
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_REDO));
    assert(!strcmp(text(&f), "ab\xc3\xa9"));

    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_REDO));
    assert(ch(&f, 'z', 0));
    assert(!strcmp(text(&f), "z"));
    assert(!wui_tk_input_can_command(&f.in, WUI_TK_EDIT_REDO));
    teardown(&f);
}

static void undo_history_keeps_the_last_steps_test(void) {
    struct fixture f;
    setup(&f, "x");
    for (int i = 0; i < 200; i++) {
        assert(wui_tk_input_insert_text(&f.in, "y"));
    }
    assert(strlen(text(&f)) == 201);
    int undos = 0;
    while (wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO)) {
        assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_UNDO));
        undos++;
        assert(undos <= 200);
    }
    assert(undos == 128);
    assert(strlen(text(&f)) == 73);
    assert(text(&f)[0] == 'x');
    for (size_t i = 1; i < 73; i++) {
        assert(text(&f)[i] == 'y');
    }
    assert(text(&f)[73] == '\0');
    teardown(&f);
}

static void long_paste_stops_at_nul_test(void) {
    struct fixture f;
    setup(&f, "");
    char bytes[2048];
    memset(bytes, 'a', sizeof(bytes));
    bytes[1000] = '\0';
    wui_tk_ui_event e = wui_tk_ui_event_paste(bytes, sizeof(bytes), 0);
    assert(wui_tk_surface_dispatch(&f.surface, &e));
    assert(strlen(text(&f)) == 1000);
    teardown(&f);
}

static void paste_stops_at_nul_test(void) {
    struct fixture f;
    setup(&f, "");
    wui_tk_ui_event e = wui_tk_ui_event_paste("a\0b", 3, 0);
    assert(wui_tk_surface_dispatch(&f.surface, &e));
    assert(!strcmp(text(&f), "a"));
    teardown(&f);
}

static void clipboard_commands_follow_the_host_test(void) {
    const wui_tk_surface_host host = { .paste_text = paste_text };
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, NULL);
    wui_tk_input in = {0};
    wui_tk_input_init(&in);
    wui_tk_input_set_text(&in, "value");
    wui_tk_surface_set_root(&surface, wui_tk_input_widget(&in));
    wui_tk_input_select_all(&in);
    assert(!wui_tk_input_can_command(&in, WUI_TK_EDIT_COPY));
    assert(!wui_tk_input_can_command(&in, WUI_TK_EDIT_CUT));
    assert(wui_tk_input_can_command(&in, WUI_TK_EDIT_PASTE));

    const wui_tk_surface_host copy_only = {
        .copy_text = keep_copied,
        .paste_text = paste_text,
    };
    wui_tk_surface_destroy(&surface);
    wui_tk_surface_init(&surface, &copy_only, NULL);
    wui_tk_surface_set_root(&surface, wui_tk_input_widget(&in));
    assert(wui_tk_input_can_command(&in, WUI_TK_EDIT_COPY));
    assert(wui_tk_input_can_command(&in, WUI_TK_EDIT_CUT));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(wui_tk_input_widget(&in));
}

static void copy_shortcut_test(void) {
    char *copied = NULL;
    const wui_tk_surface_host host = { .copy_text = keep_copied };
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, &copied);
    wui_tk_surface_set_scale(
        &surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    wui_tk_input in = {0};
    wui_tk_input_init(&in);
    wui_tk_input_set_text(&in, "hello world");
    wui_tk_surface_set_root(&surface, wui_tk_input_widget(&in));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 24));
    wui_tk_surface_focus(&surface, wui_tk_input_widget(&in));

    for (int i = 0; i < 5; i++) {
        wui_tk_ui_event left = wui_tk_ui_event_key(
            (wui_tk_key_event){
                .key = WUI_TK_UI_KEY_LEFT,
                .mods = WUI_TK_UI_MOD_SHIFT,
            },
            0);
        assert(wui_tk_surface_dispatch(&surface, &left));
    }
    wui_tk_ui_event copy_ev = wui_tk_ui_event_shortcut(0, WUI_TK_EDIT_COPY, 0);
    assert(wui_tk_surface_dispatch(&surface, &copy_ev));
    assert(copied && !strcmp(copied, "world"));
    assert(!strcmp(wui_tk_input_text(&in), "hello world"));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(wui_tk_input_widget(&in));
    free(copied);
}

static void edit_requests_frame_test(void) {
    struct fixture f;
    setup(&f, "");
    wui_tk_surface_take_frame_request(&f.surface);
    assert(ch(&f, 'h', 0));
    assert(wui_tk_surface_frame_pending(&f.surface));

    wui_tk_surface_take_frame_request(&f.surface);
    assert(key(&f, WUI_TK_UI_KEY_LEFT, 0));
    assert(wui_tk_surface_frame_pending(&f.surface));

    wui_tk_surface_take_frame_request(&f.surface);
    assert(ch(&f, 'a', WUI_TK_UI_MOD_CTRL));
    assert(wui_tk_surface_frame_pending(&f.surface));
    teardown(&f);
}

static void edit_commands_test(void) {
    struct fixture f;
    setup(&f, "hello world");
    for (int i = 0; i < 6; i++) {
        assert(key(&f, WUI_TK_UI_KEY_LEFT, 0));
    }
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_DELETE_FORWARD));
    assert(!strcmp(text(&f), "helloworld") && wui_tk_input_caret(&f.in) == 5);
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_DELETE_BACK));
    assert(!strcmp(text(&f), "hellworld") && wui_tk_input_caret(&f.in) == 4);

    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_KILL_END));
    assert(!strcmp(text(&f), "hell"));
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_YANK));
    assert(!strcmp(text(&f), "hellworld"));

    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_KILL_WORD));
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_YANK));
    assert(!strcmp(text(&f), "hellworld"));

    assert(key(&f, WUI_TK_UI_KEY_HOME, 0));
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_KILL_START));
    assert(!strcmp(text(&f), "hellworld"));
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_YANK));
    assert(!strcmp(text(&f), "hellworld"));

    wui_tk_input_set_text(&f.in, "abc");
    assert(key(&f, WUI_TK_UI_KEY_LEFT, 0));
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_TRANSPOSE));
    assert(!strcmp(text(&f), "acb") && wui_tk_input_caret(&f.in) == 3);
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_TRANSPOSE));
    assert(!strcmp(text(&f), "abc") && wui_tk_input_caret(&f.in) == 3);

    wui_tk_input_set_text(&f.in, "a\xc3\xa9");
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_TRANSPOSE));
    assert(!strcmp(text(&f), "\xc3\xa9" "a") && wui_tk_input_caret(&f.in) == 3);

    wui_tk_input_select_all(&f.in);
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_TRANSPOSE));
    assert(!strcmp(text(&f), "\xc3\xa9" "a"));
    teardown(&f);
}

static void edit_navigation_and_unhandled_commands_test(void) {
    struct fixture f;
    setup(&f, "abcd");
    assert(!wui_tk_input_command(&f.in, WUI_TK_EDIT_NONE));
    assert(!wui_tk_input_command(&f.in, WUI_TK_EDIT_START));
    assert(!wui_tk_input_command(&f.in, WUI_TK_EDIT_END));
    assert(!wui_tk_input_command(&f.in, WUI_TK_EDIT_LEFT));
    assert(!wui_tk_input_command(&f.in, WUI_TK_EDIT_RIGHT));

    wui_tk_ui_event e = wui_tk_ui_event_key(
        (wui_tk_key_event){ .edit_command = WUI_TK_EDIT_START }, 0);
    assert(wui_tk_surface_dispatch(&f.surface, &e));
    assert(wui_tk_input_caret(&f.in) == 0);

    e = wui_tk_ui_event_key(
        (wui_tk_key_event){
            .edit_command = WUI_TK_EDIT_RIGHT,
            .mods = WUI_TK_UI_MOD_SHIFT,
        },
        0);
    assert(wui_tk_surface_dispatch(&f.surface, &e));
    size_t s, end;
    assert(wui_tk_input_selection(&f.in, &s, &end) && s == 0 && end == 1);

    e = wui_tk_ui_event_key((wui_tk_key_event){ .edit_command = WUI_TK_EDIT_END }, 0);
    assert(wui_tk_surface_dispatch(&f.surface, &e));
    assert(wui_tk_input_caret(&f.in) == 4);
    assert(!wui_tk_input_selection(&f.in, NULL, NULL));

    e = wui_tk_ui_event_key((wui_tk_key_event){ .edit_command = WUI_TK_EDIT_LEFT }, 0);
    assert(wui_tk_surface_dispatch(&f.surface, &e));
    assert(wui_tk_input_caret(&f.in) == 3);
    teardown(&f);
}

static void accessibility_selection_actions_test(void) {
    struct fixture f;
    setup(&f, "init");
    uint64_t id = wui_tk_widget_accessibility_id(wui_tk_input_widget(&f.in));
    wui_tk_accessibility_action_request req = {
        .node_id = id + 1,
        .action = WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION,
    };
    assert(!wui_tk_accessibility_dispatch_action(wui_tk_input_widget(&f.in), &req));

    req = (wui_tk_accessibility_action_request){
        .node_id = id,
        .action = WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE,
        .value = "a\xc3\xa9" "bc",
        .selection_start = 2,
        .selection_end = 99,
    };
    assert(wui_tk_accessibility_dispatch_action(wui_tk_input_widget(&f.in), &req));
    size_t s, e;
    assert(wui_tk_input_selection(&f.in, &s, &e) && s == 1 && e == 5);
    assert(wui_tk_input_caret(&f.in) == 5);

    req = (wui_tk_accessibility_action_request){
        .node_id = id,
        .action = WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION,
        .caret_offset = 2,
    };
    assert(wui_tk_accessibility_dispatch_action(wui_tk_input_widget(&f.in), &req));
    assert(!wui_tk_input_selection(&f.in, NULL, NULL));
    assert(wui_tk_input_caret(&f.in) == 1);

    req = (wui_tk_accessibility_action_request){
        .node_id = id,
        .action = WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION,
        .selection_start = 2,
        .selection_end = 4,
    };
    assert(wui_tk_accessibility_dispatch_action(wui_tk_input_widget(&f.in), &req));
    assert(wui_tk_input_selection(&f.in, &s, &e) && s == 1 && e == 4);
    assert(wui_tk_input_caret(&f.in) == 4);
    teardown(&f);
}

static void fallback_part_colors_test(void) {
    wui_tk_css_sheet widget_only = {0};
    wui_tk_css_sheet empty_sheet = {0};
    wui_tk_css_sheet half_opacity = {0};
    wui_tk_css_sheet_set_has_defaults(&widget_only, true);
    wui_tk_css_sheet_set_has_defaults(&empty_sheet, true);
    wui_tk_css_sheet_set_has_defaults(&half_opacity, true);
    assert(wui_tk_css_parse(&widget_only, WUI_TK_LIT(".text-input { color: #224466; }")) ==
           WUI_TK_OK);
    assert(wui_tk_css_parse(&half_opacity, WUI_TK_LIT(".text-input { opacity: 0.5; }")) ==
           WUI_TK_OK);

    struct fixture f;
    setup(&f, "text");
    wui_tk_input_set_placeholder(&f.in, "Hint");
    wui_tk_surface_set_sheet(&f.surface, &widget_only);
    wui_tk_input_select_all(&f.in);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text_color(&f.scene, "text", 0xFF224466u));
    assert(scene_has_rect_color(&f.scene, 0));

    wui_tk_surface_set_sheet(&f.surface, &empty_sheet);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text_color(&f.scene, "text", 0));

    wui_tk_surface_set_sheet(&f.surface, &half_opacity);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text_color(&f.scene, "text", 0));
    assert(scene_has_rect_color(&f.scene, 0));

    wui_tk_input_clear(&f.in);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_text_color(&f.scene, "Hint", 0));
    teardown(&f);
    wui_tk_css_sheet_clear(&widget_only);
    wui_tk_css_sheet_clear(&empty_sheet);
    wui_tk_css_sheet_clear(&half_opacity);
}

struct ime_host_probe {
    int active_calls;
    int clear_calls;
    uint64_t revision;
    size_t sel_begin;
    size_t sel_end;
    char text[64];
};

static void ime_host_set_text_input(void *userdata, const wui_tk_text_input *input) {
    struct ime_host_probe *p = (struct ime_host_probe *)userdata;
    if (!input) {
        p->clear_calls++;
        return;
    }
    p->active_calls++;
    p->revision = input->revision;
    p->sel_begin = input->selection_begin;
    p->sel_end = input->selection_end;
    size_t n = input->length < sizeof(p->text) - 1u ? input->length : sizeof(p->text) - 1u;
    if (n > 0u && input->text) {
        memcpy(p->text, input->text, n);
    }
    p->text[n] = '\0';
}

static void ime_text_edit_and_composition_test(void) {
    struct ime_host_probe probe = {0};
    wui_tk_surface_host host = { .set_text_input = ime_host_set_text_input };
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, &host, &probe);
    wui_tk_input in = {0};
    wui_tk_input_init(&in);
    assert(wui_tk_surface_set_root(&surface, wui_tk_input_widget(&in)));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(240, 32));
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_focus(&surface, wui_tk_input_widget(&in));
    assert(probe.active_calls > 0 && probe.revision != 0u);

    wui_tk_ui_event ev = wui_tk_ui_event_text("\xc4\x9f", 2u, 0u);
    assert(wui_tk_surface_dispatch(&surface, &ev));
    assert(strcmp(wui_tk_input_text(&in), "\xc4\x9f") == 0);
    assert(strcmp(probe.text, "\xc4\x9f") == 0);
    assert(probe.sel_begin == 2u && probe.sel_end == 2u);

    /* Press-and-Hold replaces "ğ" (bytes 0..2) with "g" using the matching revision. */
    wui_tk_ime_text_event edit = {
        .data = "g", .len = 1u, .begin = 0, .end = 2, .revision = probe.revision,
    };
    ev = wui_tk_ui_event_text_edit(&edit, 0u);
    assert(wui_tk_surface_dispatch(&surface, &ev));
    assert(strcmp(wui_tk_input_text(&in), "g") == 0);

    /* A stale revision is rejected so the host can fall back cleanly. */
    edit.revision = probe.revision - 1u;
    ev = wui_tk_ui_event_text_edit(&edit, 0u);
    assert(!wui_tk_surface_dispatch(&surface, &ev));

    /* Composition preedit updates and renders without mutating the committed text. */
    wui_tk_ime_text_event comp = {
        .data = "\xc2\xb4", .len = 2u, .begin = 2, .end = 2, .revision = probe.revision,
    };
    ev = wui_tk_ui_event_composition(&comp, 0u);
    assert(wui_tk_surface_dispatch(&surface, &ev));
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_text(&scene, "\xc2\xb4"));
    wui_tk_scene_destroy(&scene);

    wui_tk_surface_focus(&surface, NULL);
    assert(probe.clear_calls >= 1);

    wui_tk_surface_set_root(&surface, NULL);
    wui_tk_widget_destroy(wui_tk_input_widget(&in));
    wui_tk_surface_destroy(&surface);
}

static void submitted(wui_tk_input *in, void *userdata) {
    assert(strcmp(wui_tk_input_text(in), "source") == 0);
    ++*(int *)userdata;
}

static void submit_and_disable_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(root);
    wui_tk_input *in = wui_tk_input_new(root, "source");
    assert(in);
    wui_tk_widget *widget = wui_tk_input_widget(in);
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_surface_focus(&surface, widget);
    int submits = 0;
    wui_tk_input_on_submit(in, submitted, &submits);
    wui_tk_ui_event enter = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_ENTER, .action = WUI_TK_UI_KEY_PRESS,
    }, 0u);
    assert(wui_tk_surface_dispatch(&surface, &enter));
    assert(submits == 1);
    wui_tk_ui_event repeat = enter;
    repeat.data.key.repeat = 1;
    assert(!wui_tk_surface_dispatch(&surface, &repeat));
    repeat.data.key.repeat = 0;
    repeat.data.key.action = WUI_TK_UI_KEY_REPEAT;
    assert(!wui_tk_surface_dispatch(&surface, &repeat));
    repeat.data.key.action = WUI_TK_UI_KEY_RELEASE;
    assert(!wui_tk_surface_dispatch(&surface, &repeat));
    wui_tk_ui_event modified = enter;
    modified.data.key.mods = WUI_TK_UI_MOD_SHIFT;
    assert(!wui_tk_surface_dispatch(&surface, &modified));
    assert(submits == 1);
    wui_tk_widget_set_disabled(root, true);
    assert(wui_tk_surface_focused(&surface) == NULL);
    assert(wui_tk_widget_is_disabled(widget));
    assert(!wui_tk_widget_event(widget, &enter));
    wui_tk_widget_set_disabled(root, false);
    wui_tk_surface_focus(&surface, widget);
    assert(wui_tk_surface_dispatch(&surface, &enter));
    assert(submits == 2);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(root);
}

struct commit_probe {
    int commits;
    int changes;
    int submits;
    int32_t last_commit_id;
    int32_t last_commit_index;
    uint32_t last_commit_mods;
    uint32_t last_change_mods;
    uint32_t last_menu_mods;
};

static bool on_commit_probe(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct commit_probe *p = userdata;
    if (action->kind == WUI_TK_ACTION_COMMIT) {
        p->commits++;
        p->last_commit_id = action->id;
        p->last_commit_index = action->index;
        p->last_commit_mods = action->modifiers;
        return true;
    }
    if (action->kind == WUI_TK_ACTION_CHANGE) {
        p->changes++;
        p->last_change_mods = action->modifiers;
    } else if (action->kind == WUI_TK_ACTION_MENU) {
        p->last_menu_mods = action->modifiers;
    }
    return false;
}

static void on_submit_probe(wui_tk_input *in, void *userdata) {
    (void)in;
    struct commit_probe *p = userdata;
    p->submits++;
}

struct enter_probe {
    wui_tk_input *input;
    wui_tk_widget *focus;
    int activations;
    int keys;
    int commits;
    int keys_at_commit;
    int32_t id;
    bool consume;
    bool replace;
    bool edit;
};

static bool form_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    struct enter_probe *p = userdata;
    assert(source == wui_tk_input_widget(p->input));
    if (action->kind == WUI_TK_ACTION_COMMIT) {
        assert(action->id == p->id && action->index == -1);
        p->commits++;
        p->keys_at_commit = p->keys;
        return true;
    }
    if (action->kind != WUI_TK_ACTION_ACTIVATE) {
        return false;
    }
    assert(action->id == p->id && action->index == -1 && action->modifiers == 0);
    p->activations++;
    if (p->focus) {
        int commits = p->commits;
        wui_tk_widget_focus(p->focus);
        assert(p->commits == commits);
    }
    if (p->replace) {
        assert(wui_tk_input_set_text(p->input, "replacement") == WUI_TK_OK);
    }
    if (p->edit) {
        assert(wui_tk_input_insert_text(p->input, "!"));
    }
    return p->consume;
}

static bool form_event(wui_tk_widget *widget, const wui_tk_ui_event *event, void *userdata) {
    (void)widget;
    struct enter_probe *p = userdata;
    if (event->kind == WUI_TK_EVENT_KEY && event->data.key.key == WUI_TK_UI_KEY_ENTER) {
        p->keys++;
    }
    return false;
}

static void ancestor_submit_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_widget *root = wui_tk_column_new(NULL);
    wui_tk_input *in = wui_tk_input_new(root, "");
    wui_tk_widget *widget = wui_tk_input_widget(in);
    wui_tk_widget *other = wui_tk_button_widget(wui_tk_button_new(root, "Other"));
    assert(root && widget && other);
    struct enter_probe probe = { .input = in };
    wui_tk_widget_set_action_handler(root, form_action, &probe);
    wui_tk_widget_set_event_handler(root, form_event, &probe);
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_ui_event enter = wui_tk_ui_event_key((wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER }, 0);
    wui_tk_widget_focus(widget);
    assert(wui_tk_input_insert_text(in, "a"));
    assert(!wui_tk_surface_dispatch(&surface, &enter));
    assert(probe.activations == 1 && probe.keys == 1);
    wui_tk_widget_focus(other);
    assert(probe.commits == 1);

    probe.id = 42;
    wui_tk_input_set_action_id(in, probe.id);
    probe.consume = true;
    probe.focus = other;
    wui_tk_widget_focus(widget);
    assert(wui_tk_input_insert_text(in, "b"));
    assert(wui_tk_surface_dispatch(&surface, &enter));
    assert(wui_tk_widget_has_focus(other));
    assert(probe.activations == 2 && probe.keys == 1 && probe.commits == 1);

    probe.consume = false;
    wui_tk_widget_focus(widget);
    assert(wui_tk_input_insert_text(in, "c"));
    assert(!wui_tk_surface_dispatch(&surface, &enter));
    assert(wui_tk_widget_has_focus(other));
    assert(probe.activations == 3 && probe.keys == 2 && probe.commits == 2);
    assert(probe.keys_at_commit == 1);

    probe.replace = true;
    wui_tk_widget_focus(widget);
    assert(wui_tk_input_insert_text(in, "d"));
    assert(!wui_tk_surface_dispatch(&surface, &enter));
    assert(wui_tk_widget_has_focus(other));
    assert(probe.activations == 4 && probe.keys == 3 && probe.commits == 2);

    probe.focus = NULL;
    wui_tk_widget_focus(widget);
    assert(wui_tk_input_insert_text(in, "e"));
    assert(!wui_tk_surface_dispatch(&surface, &enter));
    wui_tk_widget_focus(other);
    assert(probe.activations == 5 && probe.keys == 4 && probe.commits == 2);

    probe.consume = true;
    probe.replace = false;
    probe.edit = true;
    wui_tk_widget_focus(widget);
    assert(wui_tk_input_insert_text(in, "f"));
    assert(wui_tk_surface_dispatch(&surface, &enter));
    wui_tk_widget_focus(other);
    assert(probe.activations == 6 && probe.keys == 4 && probe.commits == 3);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(root);
}

static void unchanged_set_text_preserves_state_test(void) {
    struct fixture f;
    setup(&f, "hello");
    assert(ch(&f, '!', 0));
    assert(!strcmp(text(&f), "hello!"));
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));

    /* Create a redo entry as well, then move caret and create a selection. */
    assert(wui_tk_input_insert_text(&f.in, "?"));
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(!strcmp(text(&f), "hello!"));
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_REDO));

    assert(key(&f, WUI_TK_UI_KEY_HOME, 0));
    assert(key(&f, WUI_TK_UI_KEY_RIGHT, 0));
    assert(key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_SHIFT));
    assert(key(&f, WUI_TK_UI_KEY_RIGHT, WUI_TK_UI_MOD_SHIFT));
    size_t sel_s = 0u, sel_e = 0u;
    assert(wui_tk_input_selection(&f.in, &sel_s, &sel_e) && sel_s == 1u && sel_e == 3u);
    assert(wui_tk_input_caret(&f.in) == 3u);
    size_t saved_edit_caret = f.in.state.edit_caret;
    const char *buf_ptr = f.in.state.buf;
    wui_tk_surface_take_frame_request(&f.surface);

    /* Identical text preserves buffer, caret, selection, edit_caret, and undo/redo. */
    assert(wui_tk_input_set_text(&f.in, "hello!") == WUI_TK_OK);
    assert(f.in.state.buf == buf_ptr);
    assert(wui_tk_input_caret(&f.in) == 3u);
    assert(wui_tk_input_selection(&f.in, &sel_s, &sel_e) && sel_s == 1u && sel_e == 3u);
    assert(f.in.state.edit_caret == saved_edit_caret);
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_REDO));
    assert(!wui_tk_surface_frame_pending(&f.surface));

    /* Control characters stripped during normalization also compare equal. */
    assert(wui_tk_input_set_text(&f.in, "hel\nlo!\r\x7f") == WUI_TK_OK);
    assert(f.in.state.buf == buf_ptr);
    assert(wui_tk_input_caret(&f.in) == 3u);
    assert(wui_tk_input_selection(&f.in, &sel_s, &sel_e) && sel_s == 1u && sel_e == 3u);
    assert(wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));

    /* Unchanged placeholder skips reallocation and frame invalidation. */
    assert(wui_tk_input_set_placeholder(&f.in, "Enter value") == WUI_TK_OK);
    const char *ph_ptr = f.in.state.placeholder;
    wui_tk_surface_take_frame_request(&f.surface);
    assert(wui_tk_input_set_placeholder(&f.in, "Enter value") == WUI_TK_OK);
    assert(f.in.state.placeholder == ph_ptr);
    assert(!wui_tk_surface_frame_pending(&f.surface));

    /* Undo still works after unchanged set_text calls. */
    assert(wui_tk_input_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(!strcmp(text(&f), "hello"));

    /* Different text still resets caret and drops history. */
    assert(wui_tk_input_set_text(&f.in, "world") == WUI_TK_OK);
    assert(!strcmp(text(&f), "world"));
    assert(wui_tk_input_caret(&f.in) == 5u);
    assert(!wui_tk_input_selection(&f.in, &sel_s, &sel_e));
    assert(!wui_tk_input_can_command(&f.in, WUI_TK_EDIT_UNDO));
    assert(!wui_tk_input_can_command(&f.in, WUI_TK_EDIT_REDO));
    teardown(&f);
}

static void view_update_controlled_input_preserves_state_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_scale(
        &surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });

    wui_tk_input *bound = NULL;
    wui_tk_node_desc desc = {
        .kind = WUI_TK_NODE_INPUT,
        .key = WUI_TK_LIT("field"),
        .bind.input = &bound,
        .action_id = 7,
        .props.input = {
            .text = WUI_TK_LIT("alpha"),
            .placeholder = WUI_TK_LIT("Name"),
        },
    };
    struct wui_tk_view *view = wui_tk_view_mount(&desc, NULL);
    assert(view != NULL);
    assert(wui_tk_surface_set_root(&surface, wui_tk_view_root(view)));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 24));

    wui_tk_input *in = bound;
    assert(in != NULL);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("field")) == wui_tk_input_widget(in));
    wui_tk_surface_focus(&surface, wui_tk_input_widget(in));

    /* User types "!" -> "alpha!", then moves caret and selects "ph". */
    wui_tk_ui_event bang = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_CHAR, .text = '!' }, 0u);
    assert(wui_tk_surface_dispatch(&surface, &bang));
    assert(!strcmp(wui_tk_input_text(in), "alpha!"));
    assert(wui_tk_input_can_command(in, WUI_TK_EDIT_UNDO));

    wui_tk_ui_event home = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_HOME }, 0u);
    wui_tk_ui_event right = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_RIGHT }, 0u);
    wui_tk_ui_event shift_right = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_RIGHT, .mods = WUI_TK_UI_MOD_SHIFT }, 0u);
    assert(wui_tk_surface_dispatch(&surface, &home));
    assert(wui_tk_surface_dispatch(&surface, &right));
    assert(wui_tk_surface_dispatch(&surface, &right));
    assert(wui_tk_surface_dispatch(&surface, &shift_right));
    assert(wui_tk_surface_dispatch(&surface, &shift_right));
    size_t s = 0u, e = 0u;
    assert(wui_tk_input_selection(in, &s, &e) && s == 2u && e == 4u);
    assert(wui_tk_input_caret(in) == 4u);
    const char *ph_before = in->state.placeholder;

    /* Controlled re-render with matching text and placeholder keeps caret, selection, and undo. */
    desc.props.input.text = WUI_TK_LIT("alpha!");
    assert(wui_tk_view_update(view, &desc, NULL));
    assert(bound == in);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("field")) == wui_tk_input_widget(in));
    assert(wui_tk_surface_focused(&surface) == wui_tk_input_widget(in));
    assert(wui_tk_input_caret(in) == 4u);
    assert(wui_tk_input_selection(in, &s, &e) && s == 2u && e == 4u);
    assert(wui_tk_input_can_command(in, WUI_TK_EDIT_UNDO));
    assert(in->state.placeholder == ph_before);

    /* Undo still reverts to "alpha". */
    assert(wui_tk_input_command(in, WUI_TK_EDIT_UNDO));
    assert(!strcmp(wui_tk_input_text(in), "alpha"));

    /* Updating with new text replaces value and clears history. */
    desc.props.input.text = WUI_TK_LIT("beta");
    assert(wui_tk_view_update(view, &desc, NULL));
    assert(bound == in);
    assert(!strcmp(wui_tk_input_text(in), "beta"));
    assert(wui_tk_input_caret(in) == 4u);
    assert(!wui_tk_input_can_command(in, WUI_TK_EDIT_UNDO));

    wui_tk_view_destroy(view);
    assert(bound == NULL);
    wui_tk_surface_destroy(&surface);
}

static void focus_out_commit_and_modifiers_test(void) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_scale(
        &surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(root != NULL);
    wui_tk_input *in = wui_tk_input_new(root, "100");
    wui_tk_button *other = wui_tk_button_new(root, "Other");
    assert(in != NULL && other != NULL);
    wui_tk_input_set_action_id(in, 42);

    struct commit_probe probe = {0};
    wui_tk_widget_set_action_handler(root, on_commit_probe, &probe);
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 80));

    /* Focus and blur without editing emits no commit. */
    wui_tk_surface_focus(&surface, wui_tk_input_widget(in));
    wui_tk_surface_focus(&surface, wui_tk_button_widget(other));
    assert(probe.commits == 0);

    /* Focus, edit with Shift modifier, and blur emits WUI_TK_ACTION_COMMIT. */
    wui_tk_surface_focus(&surface, wui_tk_input_widget(in));
    wui_tk_ui_event key_a = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_CHAR, .text = 'A', .mods = WUI_TK_UI_MOD_SHIFT },
        0u);
    assert(wui_tk_surface_dispatch(&surface, &key_a));
    assert(probe.changes == 1);
    assert(probe.last_change_mods == WUI_TK_UI_MOD_SHIFT);

    /* Unchanged controlled set_text does not cancel the pending commit. */
    assert(wui_tk_input_set_text(in, "100A") == WUI_TK_OK);
    wui_tk_surface_focus(&surface, wui_tk_button_widget(other));
    assert(probe.commits == 1);
    assert(probe.last_commit_id == 42);
    assert(probe.last_commit_index == -1);
    assert(probe.last_commit_mods == 0u);

    /* Focus and blur again without editing does not re-emit commit. */
    wui_tk_surface_focus(&surface, wui_tk_input_widget(in));
    wui_tk_surface_focus(&surface, NULL);
    assert(probe.commits == 1);

    /* Right-click menu action carries pointer modifiers. */
    wui_tk_surface_prepare(&surface);
    wui_tk_rect2i ib = wui_tk_widget_bounds(wui_tk_input_widget(in));
    wui_tk_ui_event rclick = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = wui_tk_vec2i_make(ib.x + 4, ib.y + 4),
            .button = 2u,
            .mods = WUI_TK_UI_MOD_ALT,
        },
        0u);
    assert(wui_tk_surface_dispatch(&surface, &rclick));
    assert(probe.last_menu_mods == WUI_TK_UI_MOD_ALT);

    /* Programmatic text replacement clears pending commit. */
    assert(wui_tk_surface_dispatch(&surface, &key_a));
    assert(wui_tk_input_set_text(in, "reset") == WUI_TK_OK);
    wui_tk_surface_focus(&surface, NULL);
    assert(probe.commits == 1);

    /* Enter submit clears pending commit so subsequent blur does not double-commit. */
    wui_tk_input_on_submit(in, on_submit_probe, &probe);
    wui_tk_surface_focus(&surface, wui_tk_input_widget(in));
    assert(wui_tk_surface_dispatch(&surface, &key_a));
    wui_tk_ui_event enter = wui_tk_ui_event_key(
        (wui_tk_key_event){ .key = WUI_TK_UI_KEY_ENTER, .action = WUI_TK_UI_KEY_PRESS }, 0u);
    assert(wui_tk_surface_dispatch(&surface, &enter));
    assert(probe.submits == 1);
    wui_tk_surface_focus(&surface, NULL);
    assert(probe.commits == 1);

    /* Disabling a dirty focused input does not emit a user commit. */
    wui_tk_surface_focus(&surface, wui_tk_input_widget(in));
    assert(wui_tk_surface_dispatch(&surface, &key_a));
    wui_tk_widget_set_disabled(wui_tk_input_widget(in), true);
    assert(probe.commits == 1);

    /* Keyboard-triggered edit command (Ctrl+Z undo) propagates key modifiers in CHANGE. */
    wui_tk_widget_set_disabled(wui_tk_input_widget(in), false);
    wui_tk_surface_focus(&surface, wui_tk_input_widget(in));
    assert(wui_tk_surface_dispatch(&surface, &key_a));
    probe.last_change_mods = 0u;
    wui_tk_ui_event undo_key = wui_tk_ui_event_key(
        (wui_tk_key_event){
            .key = WUI_TK_UI_KEY_CHAR,
            .text = 'z',
            .mods = WUI_TK_UI_MOD_CTRL,
            .edit_command = (uint8_t)WUI_TK_EDIT_UNDO,
        },
        0u);
    assert(wui_tk_surface_dispatch(&surface, &undo_key));
    assert(probe.last_change_mods == WUI_TK_UI_MOD_CTRL);

    /* Unchanged set_text preserves active IME preedit; differing set_text clears it. */
    wui_tk_ime_text_event comp = { .data = "ni", .len = 2u, .begin = 0, .end = 2 };
    wui_tk_ui_event comp_ev = wui_tk_ui_event_composition(&comp, 0u);
    assert(wui_tk_surface_dispatch(&surface, &comp_ev));
    assert(!wui_tk_surface_dispatch(&surface, &enter));
    char cur_copy[64];
    snprintf(cur_copy, sizeof(cur_copy), "%s", wui_tk_input_text(in));
    assert(wui_tk_input_set_text(in, cur_copy) == WUI_TK_OK);
    assert(!wui_tk_surface_dispatch(&surface, &enter));
    assert(probe.submits == 1);
    assert(wui_tk_input_set_text(in, "replaced") == WUI_TK_OK);
    assert(wui_tk_surface_dispatch(&surface, &enter));
    assert(probe.submits == 2);

    /* Hiding or destroying an ancestor container holding a focused dirty input must not
     * fire WUI_TK_ACTION_COMMIT. */
    wui_tk_widget *group = wui_tk_column_new(root);
    assert(group != NULL);
    wui_tk_input *nested = wui_tk_input_new(group, "v");
    assert(nested != NULL);
    wui_tk_input_set_action_id(nested, 99);
    wui_tk_surface_focus(&surface, wui_tk_input_widget(nested));
    assert(wui_tk_surface_dispatch(&surface, &key_a));
    int commits_before = probe.commits;
    wui_tk_widget_set_hidden(group, true);
    assert(probe.commits == commits_before);

    wui_tk_widget_set_hidden(group, false);
    wui_tk_surface_focus(&surface, wui_tk_input_widget(nested));
    assert(wui_tk_surface_dispatch(&surface, &key_a));
    wui_tk_widget_destroy(group);
    assert(probe.commits == commits_before);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(root);
}

int main(void) {
    submit_and_disable_test();
    ancestor_submit_test();
    programmatic_text_without_action_test();
    unchanged_set_text_preserves_state_test();
    view_update_controlled_input_preserves_state_test();
    focus_out_commit_and_modifiers_test();
    edit_requests_frame_test();
    edit_commands_test();
    edit_navigation_and_unhandled_commands_test();
    accessibility_selection_actions_test();
    fallback_part_colors_test();
    copy_shortcut_test();
    clipboard_commands_follow_the_host_test();
    long_clipboard_and_kill_test();
    mac_editing_test();
    text_cursor_test();
    text_fits_after_layout_test();
    insert_at_caret_test();
    backspace_delete_test();
    selection_replace_test();
    select_all_type_test();
    shift_extend_test();
    word_jump_test();
    word_delete_test();
    utf8_caret_test();
    long_insert_keeps_utf8_text_test();
    long_paste_undo_and_alias_test();
    typing_burst_is_one_undo_step_test();
    undo_history_keeps_the_last_steps_test();
    paste_stops_at_nul_test();
    long_paste_stops_at_nul_test();
    long_accessible_value_test();
    text_and_paste_insert_clean_text_test();
    placeholder_test();
    long_placeholder_test();
    blink_test();
    caret_shows_only_with_focus_test();
    part_colors_test();
    pointer_test();
    wide_cluster_click_test();
    keys_for_the_parent_pass_through_test();
    attached_layout_is_stable_test();
    ime_text_edit_and_composition_test();
    wui_tk_ui_shutdown();
    puts("PASS: input tests");
    return 0;
}
