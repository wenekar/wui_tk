#define _POSIX_C_SOURCE 200809L
#include "../../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/accessibility.h"
#include "wui_tk/audit.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#define FAMILY_EMOJI "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"

struct fixture {
    wui_tk_surface surface;
    wui_tk_label label, second;
    wui_tk_box box;
    wui_tk_scene scene;
    wui_tk_css_sheet sheet;
    char *copied;
    char opened[128];
    int opens, actions;
    bool take_action, destroy_on_action;
};

static void copy_text(void *userdata, wui_tk_str text) {
    struct fixture *f = userdata;
    free(f->copied);
    f->copied = malloc(text.len + 1u);
    assert(f->copied);
    if (text.len > 0u) {
        memcpy(f->copied, text.data, text.len);
    }
    f->copied[text.len] = '\0';
}

static void open_url(void *userdata, const char *target) {
    struct fixture *f = userdata;
    assert(strlen(target) < sizeof(f->opened));
    strcpy(f->opened, target);
    f->opens++;
}

static bool action(wui_tk_widget *source, const wui_tk_action *event, void *userdata) {
    struct fixture *f = userdata;
    assert(source == wui_tk_label_widget(&f->label));
    assert(event->kind == WUI_TK_ACTION_ACTIVATE && event->id == 42);
    f->actions++;
    if (f->destroy_on_action) {
        wui_tk_widget_destroy(source);
    }
    return f->take_action;
}

static void init(struct fixture *f, const char *text, wui_tk_vec2i size) {
    *f = (struct fixture){0};
    const wui_tk_surface_host host = { .copy_text = copy_text, .open_url = open_url };
    wui_tk_surface_init(&f->surface, &host, f);
    wui_tk_surface_set_scale(
        &f->surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    assert(wui_tk_label_set_text(&f->label, text) == WUI_TK_OK);
    wui_tk_surface_set_root(&f->surface, wui_tk_label_widget(&f->label));
    wui_tk_surface_resize(&f->surface, size);
}

static void init_tree(struct fixture *f) {
    *f = (struct fixture){0};
    const wui_tk_surface_host host = { .copy_text = copy_text, .open_url = open_url };
    wui_tk_surface_init(&f->surface, &host, f);
    wui_tk_surface_set_scale(
        &f->surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    assert(wui_tk_label_set_text(&f->label, "Hello world") == WUI_TK_OK);
    assert(wui_tk_label_set_text(&f->second, "Second line") == WUI_TK_OK);
    wui_tk_label_set_selectable(&f->label, true);
    wui_tk_label_set_selectable(&f->second, true);
    wui_tk_box_set_direction(&f->box, WUI_TK_BOX_COLUMN);
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&f->box), wui_tk_label_widget(&f->label)));
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&f->box), wui_tk_label_widget(&f->second)));
    wui_tk_surface_set_root(&f->surface, wui_tk_box_widget(&f->box));
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(240, 96));
    wui_tk_surface_prepare(&f->surface);
}

static void destroy(struct fixture *f) {
    wui_tk_surface_destroy(&f->surface);
    if (f->box.widget.ops) {
        wui_tk_widget_destroy(&f->box.widget);
    }
    wui_tk_widget_destroy(wui_tk_label_widget(&f->label));
    if (f->second.widget.ops) {
        wui_tk_widget_destroy(&f->second.widget);
    }
    wui_tk_scene_destroy(&f->scene);
    wui_tk_css_sheet_clear(&f->sheet);
    free(f->copied);
}

static void build(struct fixture *f) {
    assert(wui_tk_surface_build_scene(&f->surface, &f->scene) == WUI_TK_OK);
    const wui_tk_debug_view view = {
        .root = wui_tk_label_widget(&f->label),
        .surface = &f->surface,
        .scene = &f->scene,
    };
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);
}

static int text_count(const struct fixture *f) {
    int n = 0;
    for (uint32_t i = 0; i < f->scene.op_count; i++) {
        n += f->scene.ops[i].kind == WUI_TK_OP_GRID_TEXT;
    }
    return n;
}

static const wui_tk_scene_op *text_op(const struct fixture *f, int index) {
    for (uint32_t i = 0; i < f->scene.op_count; i++) {
        if (f->scene.ops[i].kind == WUI_TK_OP_GRID_TEXT && index-- == 0) {
            return &f->scene.ops[i];
        }
    }
    assert(false);
    return NULL;
}

static void expect_text(const struct fixture *f, int index, const char *text) {
    const wui_tk_scene_op *op = text_op(f, index);
    wui_tk_str txt = wui_tk_scene_op_text(&f->scene, op);
    assert(txt.len == strlen(text));
    assert(!memcmp(txt.data, text, txt.len));
}

static bool pointer(
    struct fixture *f,
    wui_tk_pointer_kind kind,
    wui_tk_vec2i pos,
    unsigned mods,
    uint64_t time) {
    wui_tk_ui_event event = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){ .kind = kind, .pos = pos, .mods = mods }, time);
    return wui_tk_surface_dispatch(&f->surface, &event);
}

static void click(struct fixture *f, wui_tk_vec2i pos, uint64_t time) {
    assert(pointer(f, WUI_TK_POINTER_PRESS, pos, 0, time));
    assert(pointer(f, WUI_TK_POINTER_RELEASE, pos, 0, time + 1));
}

static bool key(struct fixture *f, wui_tk_ui_key k, uint32_t text, unsigned mods) {
    wui_tk_ui_event event = wui_tk_ui_event_key(
        (wui_tk_key_event){
            .key = k,
            .text = text,
            .mods = mods,
            .edit_unit = wui_tk_edit_unit_for_mods(mods, WUI_TK_EDIT_BINDINGS_DEFAULT),
            .edit_command = wui_tk_edit_command_for_key(
                k, text, mods, WUI_TK_EDIT_BINDINGS_DEFAULT),
        },
        1000);
    return wui_tk_surface_dispatch(&f->surface, &event);
}

static void expect_selection(struct fixture *f, const char *text) {
    size_t lo, hi;
    assert(wui_tk_label_selection(&f->label, &lo, &hi));
    assert(hi - lo == strlen(text));
    assert(!memcmp(wui_tk_label_text(&f->label) + lo, text, hi - lo));
    assert(wui_tk_label_copy_selection(&f->label));
    assert(!strcmp(f->copied, text));
}

static void dynamic_storage_test(void) {
    wui_tk_label label = {0};
    assert(!strcmp(wui_tk_label_text(&label), ""));
    size_t len = 65536;
    char *text = malloc(len + 4);
    assert(text);
    memset(text, 'a', len);
    memcpy(text + len, "\xE4\xB8\xAD", 4);
    assert(wui_tk_label_set_text(&label, text) == WUI_TK_OK);
    text[0] = 'b';
    assert(strlen(wui_tk_label_text(&label)) == len + 3);
    assert(wui_tk_label_text(&label)[0] == 'a');
    assert(wui_tk_label_set_text(&label, wui_tk_label_text(&label) + len) == WUI_TK_OK);
    assert(!strcmp(wui_tk_label_text(&label), "\xE4\xB8\xAD"));
    assert(wui_tk_label_set_text(&label, wui_tk_label_text(&label)) == WUI_TK_OK);
    assert(wui_tk_label_set_text(&label, NULL) == WUI_TK_OK);
    assert(!strcmp(wui_tk_label_text(&label), ""));
    assert(wui_tk_label_set_link(&label, "https://example.org") == WUI_TK_OK);
    assert(wui_tk_label_set_link(&label, wui_tk_label_link(&label) + 8) == WUI_TK_OK);
    assert(!strcmp(wui_tk_label_link(&label), "example.org"));
    wui_tk_widget_destroy(wui_tk_label_widget(&label));
    struct fixture f;
    init(&f, text, wui_tk_vec2i_make(240, 48));
    wui_tk_label_set_selectable(&f.label, true);
    wui_tk_label_select_all(&f.label);
    assert(wui_tk_label_copy_selection(&f.label));
    assert(!strcmp(f.copied, text));
    build(&f);
    destroy(&f);
    free(text);
}

static void changing_counter_test(void) {
    struct fixture f;
    init(&f, "Ln 5, Col 12", wui_tk_vec2i_make(160, 32));
    build(&f);
    assert(!wui_tk_widget_needs_layout(&f.label.widget));
    assert(wui_tk_label_set_text(&f.label, "Ln 5, Col 13") == WUI_TK_OK);
    assert(!wui_tk_widget_needs_layout(&f.label.widget));
    build(&f);
    expect_text(&f, 0, "Ln 5, Col 13");
    assert(wui_tk_label_set_text(&f.label, "Ln 5, Col 100") == WUI_TK_OK);
    assert(wui_tk_widget_needs_measure(&f.label.widget));
    build(&f);
    expect_text(&f, 0, "Ln 5, Col 100");
    assert(wui_tk_label_set_text(&f.label, "Ln 5, Col 100\n") == WUI_TK_OK);
    assert(wui_tk_widget_needs_measure(&f.label.widget));
    build(&f);
    assert(wui_tk_label_set_text(&f.label, wui_tk_label_text(&f.label) + 6) == WUI_TK_OK);
    assert(!strcmp(wui_tk_label_text(&f.label), "Col 100\n"));
    destroy(&f);

    init(&f, "99", wui_tk_vec2i_make(40, 32));
    assert(wui_tk_css_parse(&f.sheet, WUI_TK_LIT(
        ".label { min-width: 5ch; padding: 0 4px; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&f.surface, &f.sheet);
    wui_tk_label_set_align(&f.label, WUI_TK_LABEL_RIGHT);
    build(&f);
    assert(wui_tk_label_set_text(&f.label, "100") == WUI_TK_OK);
    assert(!wui_tk_widget_needs_layout(&f.label.widget));
    build(&f);
    expect_text(&f, 0, "100");
    assert(text_op(&f, 0)->bounds_px.x == 12);
    assert(wui_tk_label_set_text(&f.label, "99") == WUI_TK_OK);
    assert(!wui_tk_widget_needs_layout(&f.label.widget));
    build(&f);
    assert(text_op(&f, 0)->bounds_px.x == 20);
    assert(wui_tk_label_set_text(&f.label, "10000") == WUI_TK_OK);
    assert(wui_tk_widget_needs_measure(&f.label.widget));
    destroy(&f);
}

static void wrapping_and_blank_lines_test(void) {
    struct fixture f;
    init(&f, "alpha beta\n\n\xE4\xB8\xAD\xC3\xA9\r\n", wui_tk_vec2i_make(48, 96));
    build(&f);
    assert(text_count(&f) == 3);
    expect_text(&f, 0, "alpha ");
    expect_text(&f, 1, "beta");
    expect_text(&f, 2, "\xE4\xB8\xAD\xC3\xA9");
    assert(f.label.state.lines.items[0].paint_width == 48);
    assert(f.label.state.lines.items[1].paint_width == 32);
    build(&f);
    assert(text_op(&f, 0)->bounds_px.width == 48);
    assert(text_op(&f, 1)->bounds_px.width == 32);
    assert(wui_tk_label_widget(&f.label)->measured_size.y == 80);
    assert(text_op(&f, 2)->bounds_px.y > text_op(&f, 1)->bounds_px.y + 16);
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(128, 96));
    build(&f);
    assert(text_count(&f) == 2);
    expect_text(&f, 0, "alpha beta");
    assert(text_op(&f, 0)->bounds_px.width == 80);
    destroy(&f);

    init(&f, "\xC3\xA9\xE4\xB8\xAD" "a\xCC\x81" "b", wui_tk_vec2i_make(16, 64));
    wui_tk_label_set_wrap(&f.label, WUI_TK_LABEL_WRAP_CHAR);
    build(&f);
    expect_text(&f, 0, "\xC3\xA9");
    expect_text(&f, 1, "\xE4\xB8\xAD");
    expect_text(&f, 2, "a\xCC\x81" "b");
    destroy(&f);
}

static void lines_follow_their_inputs_test(void) {
    struct fixture f;
    init(&f, "one two three", wui_tk_vec2i_make(40, 64));
    build(&f);
    expect_text(&f, 0, "one ");
    wui_tk_label_set_wrap(&f.label, WUI_TK_LABEL_WRAP_CHAR);
    build(&f);
    expect_text(&f, 0, "one t");
    wui_tk_label_set_wrap(&f.label, WUI_TK_LABEL_WRAP_WORD);
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(80, 64));
    build(&f);
    expect_text(&f, 0, "one two ");
    wui_tk_surface_set_scale(
        &f.surface, (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 16, .cell_h = 32 });
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(40, 64));
    build(&f);
    expect_text(&f, 0, "on");
    assert(wui_tk_label_set_text(&f.label, "ab") == WUI_TK_OK);
    build(&f);
    assert(text_count(&f) == 1);
    expect_text(&f, 0, "ab");
    destroy(&f);
}

static void word_wrap_at_unicode_spaces_test(void) {
    struct fixture f;
    init(&f, "ab\xE3\x80\x80" "cdef", wui_tk_vec2i_make(40, 64));
    build(&f);
    expect_text(&f, 0, "ab\xE3\x80\x80");
    expect_text(&f, 1, "cdef");
    destroy(&f);

    init(&f, "ab-\xCC\x81" "cdef", wui_tk_vec2i_make(32, 64));
    build(&f);
    expect_text(&f, 0, "ab-\xCC\x81");
    expect_text(&f, 1, "cdef");
    destroy(&f);

    init(&f, "\xED\x95\x9C-\xCC\x81\xCC\xA7\xEA\xB8\x80\xEA\xB0\x80",
         wui_tk_vec2i_make(32, 64));
    build(&f);
    expect_text(&f, 0, "\xED\x95\x9C-\xCC\x81\xCC\xA7");
    expect_text(&f, 1, "\xEA\xB8\x80\xEA\xB0\x80");
    destroy(&f);

    init(&f, "ab\xC2\xA0" "cdef", wui_tk_vec2i_make(40, 64));
    build(&f);
    expect_text(&f, 0, "ab\xC2\xA0" "cd");
    expect_text(&f, 1, "ef");
    destroy(&f);
}

static void alignment_ellipsis_and_theme_test(void) {
    struct fixture f;
    init(&f, "A very long label", wui_tk_vec2i_make(72, 32));
    assert(wui_tk_css_parse(&f.sheet, WUI_TK_LIT(
        ".label { padding: 4px 8px; cursor: none; }"
        ".label-selection { background: #112233; color: #abcdef; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&f.surface, &f.sheet);
    wui_tk_label_set_wrap(&f.label, WUI_TK_LABEL_ELLIPSIS);
    build(&f);
    expect_text(&f, 0, "A very");
    expect_text(&f, 1, "\xE2\x80\xA6");
    assert(text_op(&f, 0)->bounds_px.x >= 8);
    assert(wui_tk_label_set_text(&f.label, "Hi") == WUI_TK_OK);
    wui_tk_label_set_align(&f.label, WUI_TK_LABEL_CENTER);
    build(&f);
    int centered = text_op(&f, 0)->bounds_px.x;
    wui_tk_label_set_align(&f.label, WUI_TK_LABEL_RIGHT);
    build(&f);
    assert(text_op(&f, 0)->bounds_px.x > centered);
    wui_tk_label_set_selectable(&f.label, true);
    wui_tk_label_select_all(&f.label);
    build(&f);
    bool highlight = false;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        highlight |= f.scene.ops[i].kind == WUI_TK_OP_RECT &&
                     wui_tk_color_to_argb32(f.scene.ops[i].color0) == 0xFF112233u;
    }
    assert(highlight);
    assert(wui_tk_color_to_argb32(text_op(&f, 0)->color0) == 0xFFABCDEFu);
    pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(48, 16), 0, 1);
    assert(wui_tk_surface_cursor(&f.surface) == WUI_TK_CURSOR_NONE);
    destroy(&f);
}

static void word_line_and_keyboard_selection_test(void) {
    struct fixture f;
    init(&f, "Hello caf\xC3\xA9 world\nSecond line", wui_tk_vec2i_make(240, 48));
    wui_tk_label_set_selectable(&f.label, true);
    build(&f);
    wui_tk_vec2i pos = wui_tk_vec2i_make(60, 8);
    click(&f, pos, 100);
    click(&f, pos, 200);
    expect_selection(&f, "caf\xC3\xA9");
    build(&f);
    click(&f, pos, 300);
    expect_selection(&f, "Hello caf\xC3\xA9 world\n");
    assert(key(&f, WUI_TK_UI_KEY_CHAR, 'a', WUI_TK_UI_MOD_CTRL));
    expect_selection(&f, wui_tk_label_text(&f.label));
    assert(key(&f, WUI_TK_UI_KEY_CHAR, 'c', WUI_TK_UI_MOD_CTRL));
    assert(key(&f, WUI_TK_UI_KEY_LEFT, 0, 0));
    assert(!wui_tk_label_selection(&f.label, NULL, NULL));
    assert(key(&f, WUI_TK_UI_KEY_RIGHT, 0, WUI_TK_UI_MOD_SHIFT));
    expect_selection(&f, "H");
    assert(key(&f, WUI_TK_UI_KEY_ESCAPE, 0, 0));
    assert(!wui_tk_label_selection(&f.label, NULL, NULL));
    assert(!wui_tk_label_copy_selection(&f.label));
    destroy(&f);

    init(&f, "a\xCC\x81\xC3\xA9\xE4\xB8\xAD", wui_tk_vec2i_make(80, 16));
    wui_tk_label_set_selectable(&f.label, true);
    click(&f, wui_tk_vec2i_make(0, 8), 1);
    assert(key(&f, WUI_TK_UI_KEY_RIGHT, 0, WUI_TK_UI_MOD_SHIFT));
    expect_selection(&f, "a\xCC\x81");
    assert(key(&f, WUI_TK_UI_KEY_RIGHT, 0, WUI_TK_UI_MOD_SHIFT));
    expect_selection(&f, "a\xCC\x81\xC3\xA9");
    assert(key(&f, WUI_TK_UI_KEY_LEFT, 0, WUI_TK_UI_MOD_SHIFT));
    expect_selection(&f, "a\xCC\x81");
    destroy(&f);
}

static void cluster_and_word_keyboard_test(void) {
    struct fixture f;
    init(&f, FAMILY_EMOJI "x", wui_tk_vec2i_make(240, 48));
    wui_tk_label_set_selectable(&f.label, true);
    click(&f, wui_tk_vec2i_make(0, 8), 100);
    assert(key(&f, WUI_TK_UI_KEY_RIGHT, 0, WUI_TK_UI_MOD_SHIFT));
    expect_selection(&f, FAMILY_EMOJI);
    assert(key(&f, WUI_TK_UI_KEY_RIGHT, 0, WUI_TK_UI_MOD_SHIFT));
    expect_selection(&f, FAMILY_EMOJI "x");
    destroy(&f);

    init(&f, "one two three", wui_tk_vec2i_make(240, 48));
    wui_tk_label_set_selectable(&f.label, true);
    click(&f, wui_tk_vec2i_make(0, 8), 100);
    assert(key(&f, WUI_TK_UI_KEY_RIGHT, 0, WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SHIFT));
    expect_selection(&f, "one ");
    destroy(&f);
}

static void double_click_punctuated_word_test(void) {
    struct fixture f;
    init(&f, "foo.bar baz", wui_tk_vec2i_make(240, 48));
    wui_tk_label_set_selectable(&f.label, true);
    wui_tk_vec2i over_foo = wui_tk_vec2i_make(8, 8);
    click(&f, over_foo, 100);
    click(&f, over_foo, 200);
    expect_selection(&f, "foo.bar");
    destroy(&f);
}

static void drag_across_wrapped_unicode_test(void) {
    struct fixture f;
    init(&f, "\xC3\xA9\xE4\xB8\xAD\nsecond", wui_tk_vec2i_make(48, 48));
    wui_tk_label_set_selectable(&f.label, true);
    assert(pointer(&f, WUI_TK_POINTER_PRESS, wui_tk_vec2i_make(0, 8), 0, 1));
    assert(pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(200, 200), 0, 2));
    expect_selection(&f, "\xC3\xA9\xE4\xB8\xAD\nsecond");
    assert(pointer(&f, WUI_TK_POINTER_RELEASE, wui_tk_vec2i_make(200, 200), 0, 3));
    assert(!wui_tk_surface_captured(&f.surface));
    assert(pointer(&f, WUI_TK_POINTER_PRESS, wui_tk_vec2i_make(0, 8), 0, 1000));
    wui_tk_surface_cancel_capture(&f.surface);
    assert(!wui_tk_surface_captured(&f.surface));
    assert(!pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(40, 8), 0, 1001));
    assert(wui_tk_label_set_text(&f.label, "New") == WUI_TK_OK);
    assert(!wui_tk_label_selection(&f.label, NULL, NULL));
    wui_tk_label_set_selectable(&f.label, false);
    assert(!pointer(&f, WUI_TK_POINTER_PRESS, wui_tk_vec2i_make(0, 8), 0, 2000));
    destroy(&f);
}

static void links_and_lifetime_test(void) {
    struct fixture f;
    init(&f, "Read docs", wui_tk_vec2i_make(160, 16));
    assert(wui_tk_label_set_link(&f.label, "https://example.org/docs") == WUI_TK_OK);
    wui_tk_label_set_action_id(&f.label, 42);
    wui_tk_widget_set_action_handler(wui_tk_label_widget(&f.label), action, &f);
    build(&f);
    wui_tk_vec2i pos = wui_tk_vec2i_make(12, 8);
    pointer(&f, WUI_TK_POINTER_MOTION, pos, 0, 1);
    assert(wui_tk_surface_cursor(&f.surface) == WUI_TK_CURSOR_HAND);
    assert(!pointer(&f, WUI_TK_POINTER_PRESS, wui_tk_vec2i_make(150, 8), 0, 10));
    click(&f, pos, 100);
    assert(f.actions == 1 && f.opens == 1);
    assert(!strcmp(f.opened, "https://example.org/docs"));
    assert(key(&f, WUI_TK_UI_KEY_ENTER, 0, 0));
    assert(f.actions == 2 && f.opens == 2);
    f.take_action = true;
    assert(key(&f, WUI_TK_UI_KEY_CHAR, ' ', 0));
    assert(f.actions == 3 && f.opens == 2);
    wui_tk_widget_set_disabled(wui_tk_label_widget(&f.label), true);
    assert(!pointer(&f, WUI_TK_POINTER_PRESS, pos, 0, 1000));
    pointer(&f, WUI_TK_POINTER_MOTION, pos, 0, 1001);
    assert(wui_tk_surface_cursor(&f.surface) == WUI_TK_CURSOR_ARROW);
    wui_tk_widget_set_disabled(wui_tk_label_widget(&f.label), false);
    wui_tk_label_set_selectable(&f.label, true);
    assert(pointer(&f, WUI_TK_POINTER_PRESS, pos, 0, 2000));
    assert(pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(64, 8), 0, 2001));
    assert(pointer(&f, WUI_TK_POINTER_RELEASE, wui_tk_vec2i_make(64, 8), 0, 2002));
    assert(f.actions == 3);
    f.take_action = false;
    f.destroy_on_action = true;
    assert(key(&f, WUI_TK_UI_KEY_ENTER, 0, 0));
    assert(f.actions == 4 && f.opens == 2);
    destroy(&f);
}

static void clip_mode_preserves_explicit_lines_test(void) {
    struct fixture f;
    init(&f, "abcdef\nxyzuvw", wui_tk_vec2i_make(24, 32));
    wui_tk_label_set_wrap(&f.label, WUI_TK_LABEL_CLIP);
    build(&f);
    assert(text_count(&f) == 2);
    expect_text(&f, 0, "abc");
    expect_text(&f, 1, "xyz");
    destroy(&f);
}

static void narrow_box_keeps_utf8_whole_test(void) {
    struct fixture f;
    init(&f, "\xE4\xB8\xAD\xC3\xA9", wui_tk_vec2i_make(8, 48));
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    expect_text(&f, 0, "\xE4\xB8\xAD");
    expect_text(&f, 1, "\xC3\xA9");
    wui_tk_label_set_wrap(&f.label, WUI_TK_LABEL_ELLIPSIS);
    build(&f);
    assert(text_count(&f) == 1);
    expect_text(&f, 0, "\xE2\x80\xA6");
    wui_tk_surface_resize(&f.surface, wui_tk_vec2i_make(0, 48));
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    destroy(&f);
}

static int rect_count(const struct fixture *f, uint32_t color, int height) {
    int n = 0;
    for (uint32_t i = 0; i < f->scene.op_count; i++) {
        n += f->scene.ops[i].kind == WUI_TK_OP_RECT &&
             wui_tk_color_to_argb32(f->scene.ops[i].color0) == color &&
             (height == 0 || f->scene.ops[i].bounds_px.height == height);
    }
    return n;
}

static void link_hover_and_focus_styles_test(void) {
    struct fixture f;
    init(&f, "Read docs", wui_tk_vec2i_make(160, 32));
    assert(wui_tk_css_parse(&f.sheet, WUI_TK_LIT(
        ".label-link { color: #00ff00; border-width: 2px; }"
        ".label-link:hover { color: #0000ff; }"
        ".label-focus { border-color: #ff0000; border-width: 3px; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&f.surface, &f.sheet);
    assert(wui_tk_label_set_link(&f.label, "https://example.org/docs") == WUI_TK_OK);
    build(&f);
    assert(wui_tk_color_to_argb32(text_op(&f, 0)->color0) == 0xFF00FF00u);
    assert(rect_count(&f, 0xFF00FF00u, 2) == 1);
    assert(rect_count(&f, 0xFFFF0000u, 0) == 0);

    pointer(&f, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(12, 8), 0, 1);
    build(&f);
    assert(wui_tk_color_to_argb32(text_op(&f, 0)->color0) == 0xFF0000FFu);
    assert(rect_count(&f, 0xFF0000FFu, 2) == 1);

    pointer(&f, WUI_TK_POINTER_LEAVE, wui_tk_vec2i_make(12, 8), 0, 2);
    build(&f);
    assert(wui_tk_color_to_argb32(text_op(&f, 0)->color0) == 0xFF00FF00u);

    wui_tk_label_set_selectable(&f.label, true);
    wui_tk_surface_focus(&f.surface, wui_tk_label_widget(&f.label));
    build(&f);
    assert(rect_count(&f, 0xFFFF0000u, 0) == 4);

    wui_tk_widget_set_disabled(wui_tk_label_widget(&f.label), true);
    build(&f);
    assert(rect_count(&f, 0xFFFF0000u, 0) == 0);
    destroy(&f);
}

static void link_drag_shows_no_selection_test(void) {
    struct fixture f;
    init(&f, "Read docs", wui_tk_vec2i_make(160, 16));
    assert(wui_tk_label_set_link(&f.label, "https://example.org/docs") == WUI_TK_OK);
    build(&f);
    wui_tk_vec2i start = wui_tk_vec2i_make(12, 8);
    wui_tk_vec2i end = wui_tk_vec2i_make(60, 8);
    assert(pointer(&f, WUI_TK_POINTER_PRESS, start, 0, 100));
    assert(pointer(&f, WUI_TK_POINTER_MOTION, end, 0, 101));
    assert(pointer(&f, WUI_TK_POINTER_RELEASE, end, 0, 102));
    assert(!wui_tk_label_selection(&f.label, NULL, NULL));
    assert(f.opens == 0);
    build(&f);
    destroy(&f);
}

static void select_word(struct fixture *f, uint64_t time) {
    wui_tk_vec2i word = wui_tk_vec2i_make(60, 8);
    click(f, word, time);
    click(f, word, time + 100);
}

static void focus_move_clears_selection_test(void) {
    struct fixture f;
    init_tree(&f);
    wui_tk_widget *first = wui_tk_label_widget(&f.label);
    wui_tk_widget *second = wui_tk_label_widget(&f.second);
    select_word(&f, 100);
    assert(wui_tk_surface_focused(&f.surface) == first);
    expect_selection(&f, "world");
    free(f.copied);
    f.copied = NULL;
    assert(key(&f, WUI_TK_UI_KEY_CHAR, 'c', WUI_TK_UI_MOD_CTRL));
    assert(f.copied && !strcmp(f.copied, "world"));
    wui_tk_surface_focus(&f.surface, second);
    assert(wui_tk_surface_focused(&f.surface) == second);
    assert(!wui_tk_label_selection(&f.label, NULL, NULL));
    assert(!wui_tk_label_copy_selection(&f.label));
    destroy(&f);
}

static void blank_press_clears_selection_test(void) {
    struct fixture f;
    init_tree(&f);
    wui_tk_vec2i blank = wui_tk_vec2i_make(200, 80);
    assert(!wui_tk_rect2i_contains(wui_tk_label_widget(&f.label)->bounds, blank));
    assert(!wui_tk_rect2i_contains(wui_tk_label_widget(&f.second)->bounds, blank));
    select_word(&f, 100);
    expect_selection(&f, "world");
    assert(wui_tk_surface_focused(&f.surface) == wui_tk_label_widget(&f.label));
    pointer(&f, WUI_TK_POINTER_PRESS, blank, 0, 300);
    pointer(&f, WUI_TK_POINTER_RELEASE, blank, 0, 301);
    assert(!wui_tk_surface_focused(&f.surface));
    assert(!wui_tk_label_selection(&f.label, NULL, NULL));
    destroy(&f);
}

static void focus_in_keeps_selection_test(void) {
    struct fixture f;
    init_tree(&f);
    wui_tk_widget *first = wui_tk_label_widget(&f.label);
    wui_tk_label_select_all(&f.label);
    assert(!wui_tk_surface_focused(&f.surface));
    wui_tk_surface_focus(&f.surface, first);
    expect_selection(&f, "Hello world");
    assert(key(&f, WUI_TK_UI_KEY_ESCAPE, 0, 0));
    assert(!wui_tk_label_selection(&f.label, NULL, NULL));
    destroy(&f);
}

static void press_on_own_text_keeps_selection_test(void) {
    struct fixture f;
    init_tree(&f);
    select_word(&f, 100);
    wui_tk_vec2i start = wui_tk_vec2i_make(0, 8);
    assert(pointer(&f, WUI_TK_POINTER_PRESS, start, WUI_TK_UI_MOD_SHIFT, 5000));
    assert(pointer(&f, WUI_TK_POINTER_RELEASE, start, WUI_TK_UI_MOD_SHIFT, 5001));
    assert(wui_tk_surface_focused(&f.surface) == wui_tk_label_widget(&f.label));
    expect_selection(&f, "Hello ");
    destroy(&f);
}

static void unselectable_link_focus_test(void) {
    struct fixture f;
    init_tree(&f);
    wui_tk_widget *first = wui_tk_label_widget(&f.label);
    wui_tk_label_set_selectable(&f.label, false);
    assert(wui_tk_label_set_link(&f.label, "https://example.org/docs") == WUI_TK_OK);
    wui_tk_vec2i text = wui_tk_vec2i_make(12, 8);
    click(&f, text, 100);
    assert(f.opens == 1 && !strcmp(f.opened, "https://example.org/docs"));
    assert(wui_tk_surface_focused(&f.surface) == first);
    wui_tk_surface_focus(&f.surface, wui_tk_label_widget(&f.second));
    assert(!wui_tk_label_selection(&f.label, NULL, NULL));
    click(&f, text, 5000);
    assert(f.opens == 2);
    assert(wui_tk_surface_focused(&f.surface) == first);
    assert(key(&f, WUI_TK_UI_KEY_ENTER, 0, 0));
    assert(f.opens == 3);
    destroy(&f);
}

static void accessibility_selection_keeps_utf8_boundary_test(void) {
    struct fixture f;
    init(&f, "\xc3\xa9\xe4\xb8\xad" "a", wui_tk_vec2i_make(48, 16));
    wui_tk_label_set_selectable(&f.label, true);
    wui_tk_widget *widget = wui_tk_label_widget(&f.label);
    wui_tk_accessibility_action_request request = {
        .node_id = wui_tk_widget_accessibility_id(widget),
        .action = WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION,
        .selection_start = 3,
        .selection_end = 64,
    };
    assert(wui_tk_accessibility_dispatch_action(widget, &request));
    size_t lo, hi;
    assert(wui_tk_label_selection(&f.label, &lo, &hi));
    assert(lo == 2 && hi == 6);

    request.caret_offset = 4;
    request.selection_start = request.selection_end = 4;
    assert(wui_tk_accessibility_dispatch_action(widget, &request));
    assert(!wui_tk_label_selection(&f.label, NULL, NULL));
    wui_tk_accessibility_tree tree = {0};
    assert(wui_tk_accessibility_tree_build(widget, &tree));
    const wui_tk_accessibility_node *node =
        wui_tk_accessibility_tree_find(&tree, wui_tk_widget_accessibility_id(widget));
    assert(node && node->caret_offset == 2);
    wui_tk_accessibility_tree_destroy(&tree);
    destroy(&f);
}

static void border_and_opacity_test(void) {
    struct fixture f;
    init(&f, "Hi", wui_tk_vec2i_make(36, 28));
    assert(wui_tk_css_parse(&f.sheet, WUI_TK_LIT(
        ".label { padding: 4px 8px; border-color: #224466; border-width: 2px; "
        "background: #112233; color: #ddeeff; opacity: 0.5; }"
        ".label-selection { background: #446688; color: #aabbcc; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&f.surface, &f.sheet);
    wui_tk_label_set_selectable(&f.label, true);
    wui_tk_label_select_all(&f.label);
    build(&f);

    wui_tk_widget *w = wui_tk_label_widget(&f.label);
    assert(wui_tk_vec2i_eq(w->measured_size, wui_tk_vec2i_make(36, 28)));
    const wui_tk_scene_op *op = text_op(&f, 0);
    assert(wui_tk_rect2i_eq(op->bounds_px, wui_tk_rect2i_make(10, 6, 16, 16)));
    assert(wui_tk_color_to_argb32(op->color0) == 0x80AABBCCu);
    assert(rect_count(&f, 0x80224466u, 0) == 4);
    assert(rect_count(&f, 0x80112233u, 24) == 1);
    assert(rect_count(&f, 0x80446688u, 16) == 1);

    wui_tk_debug_parts parts = {0};
    wui_tk_debug_collect_parts(w, &parts);
    bool saw_content = false, saw_line = false;
    for (int i = 0; i < parts.n; i++) {
        if (!strcmp(parts.items[i].name, "content")) {
            saw_content = wui_tk_rect2i_eq(parts.items[i].rect, op->bounds_px);
        }
        if (!strcmp(parts.items[i].name, "text-line")) {
            saw_line = wui_tk_rect2i_eq(parts.items[i].rect, op->bounds_px);
        }
    }
    assert(saw_content && saw_line);
    wui_tk_debug_parts_free(&parts);
    destroy(&f);
}

int main(void) {
    dynamic_storage_test();
    changing_counter_test();
    wrapping_and_blank_lines_test();
    word_wrap_at_unicode_spaces_test();
    lines_follow_their_inputs_test();
    alignment_ellipsis_and_theme_test();
    word_line_and_keyboard_selection_test();
    cluster_and_word_keyboard_test();
    double_click_punctuated_word_test();
    drag_across_wrapped_unicode_test();
    links_and_lifetime_test();
    clip_mode_preserves_explicit_lines_test();
    narrow_box_keeps_utf8_whole_test();
    link_hover_and_focus_styles_test();
    link_drag_shows_no_selection_test();
    focus_move_clears_selection_test();
    blank_press_clears_selection_test();
    focus_in_keeps_selection_test();
    press_on_own_text_keeps_selection_test();
    unselectable_link_focus_test();
    accessibility_selection_keeps_utf8_boundary_test();
    border_and_opacity_test();
    wui_tk_ui_shutdown();
    return 0;
}
