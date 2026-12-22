#include "../../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/audit.h"
#include "wui_tk/color.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

static const wui_tk_list_item ITEMS[] = {
    { .label = "Copy", .shortcut = "Ctrl+C", .action = 1 },
    { .label = "Paste", .shortcut = "Ctrl+V", .action = 2 },
    { .label = "Cut", .action = 3 },
};
#define N_ITEMS ((int)(sizeof(ITEMS) / sizeof(ITEMS[0])))

struct fixture {
    wui_tk_surface surface;
    wui_tk_widget root;
    wui_tk_list list;
    wui_tk_scene scene;
};

static void show(
    struct fixture *f,
    const wui_tk_list_item *items,
    int n,
    const wui_tk_css_sheet *sheet,
    wui_tk_css_scale_ctx scale) {
    *f = (struct fixture){0};
    wui_tk_widget_init(&f->root, NULL, NULL);
    wui_tk_list_init(&f->list);
    assert(wui_tk_widget_set_class(wui_tk_list_widget(&f->list), "context-menu") == WUI_TK_OK);
    assert(wui_tk_list_set_items(&f->list, items, n) == WUI_TK_OK);
    wui_tk_widget_set_placement(
        wui_tk_list_widget(&f->list), (wui_tk_placement){ .kind = WUI_TK_PLACE_AT });
    assert(wui_tk_widget_add_child(&f->root, wui_tk_list_widget(&f->list)));
    wui_tk_surface_set_sheet(&f->surface, sheet);
    wui_tk_surface_set_scale(&f->surface, scale);
    wui_tk_surface_set_root(&f->surface, &f->root);
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(800, 600));
}

static void show_default(struct fixture *f) {
    show(
        f,
        ITEMS,
        N_ITEMS,
        NULL,
        (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
}

static void teardown(struct fixture *f) {
    wui_tk_surface_destroy(&f->surface);
    wui_tk_widget_destroy(&f->root);
    wui_tk_scene_destroy(&f->scene);
}

static const wui_tk_scene_op *build(struct fixture *f) {
    assert(wui_tk_surface_build_scene(&f->surface, &f->scene) == WUI_TK_OK);
    return f->scene.ops;
}

static const wui_tk_scene_op *find_text(const wui_tk_scene *s, const char *t) {
    size_t len = strlen(t);
    for (uint32_t i = 0; i < s->op_count; i++) {
        const wui_tk_scene_op *op = &s->ops[i];
        wui_tk_str txt = wui_tk_scene_op_text(s, op);
        if (op->kind == WUI_TK_OP_GRID_TEXT && txt.len == len && !memcmp(txt.data, t, len)) {
            return op;
        }
    }
    return NULL;
}

static wui_tk_vec2i row_center(const wui_tk_list *l, int index) {
    wui_tk_rect2i r = wui_tk_list_item_rect(l, index);
    return wui_tk_vec2i_make(r.x + r.width / 2, r.y + r.height / 2);
}

static bool pointer(wui_tk_surface *s, wui_tk_pointer_kind kind, wui_tk_vec2i pos) {
    wui_tk_ui_event e = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){ .kind = kind, .pos = pos }, 0);
    return wui_tk_surface_dispatch(s, &e);
}

static bool key(wui_tk_surface *s, wui_tk_ui_key k) {
    wui_tk_ui_event e = wui_tk_ui_event_key((wui_tk_key_event){ .key = k }, 0);
    return wui_tk_surface_dispatch(s, &e);
}

static int action_count;
static wui_tk_action last_action;

static bool record_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    (void)userdata;
    action_count++;
    last_action = *action;
    return false;
}

static void label_and_shortcut_do_not_overlap_test(void) {
    struct fixture f;
    show_default(&f);
    build(&f);
    const wui_tk_scene_op *label = find_text(&f.scene, "Copy");
    const wui_tk_scene_op *shortcut = find_text(&f.scene, "Ctrl+C");
    assert(label && shortcut);
    assert(wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(label->bounds_px, shortcut->bounds_px)));
    teardown(&f);
}

static void click_activates_item_test(void) {
    struct fixture f;
    show_default(&f);
    wui_tk_widget_set_action_handler(wui_tk_list_widget(&f.list), record_action, NULL);
    action_count = 0;
    wui_tk_vec2i p = row_center(&f.list, 1);
    assert(pointer(&f.surface, WUI_TK_POINTER_PRESS, p));
    assert(wui_tk_list_hovered(&f.list) == 1);
    assert(pointer(&f.surface, WUI_TK_POINTER_RELEASE, p));
    assert(last_action.kind == WUI_TK_ACTION_ACTIVATE);
    assert(last_action.id == 2 && last_action.index == 1);
    assert(wui_tk_list_selected(&f.list) == 1);
    teardown(&f);
}

static void hover_follows_pointer_test(void) {
    struct fixture f;
    show_default(&f);
    wui_tk_widget_set_action_handler(wui_tk_list_widget(&f.list), record_action, NULL);
    pointer(&f.surface, WUI_TK_POINTER_MOTION, row_center(&f.list, 0));
    assert(wui_tk_list_hovered(&f.list) == 0);
    assert(last_action.kind == WUI_TK_ACTION_HIGHLIGHT && last_action.id == 1);
    pointer(&f.surface, WUI_TK_POINTER_MOTION, row_center(&f.list, 1));
    assert(wui_tk_list_hovered(&f.list) == 1);
    pointer(&f.surface, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(700, 500));
    assert(wui_tk_list_hovered(&f.list) == -1);
    assert(last_action.kind == WUI_TK_ACTION_HIGHLIGHT && last_action.index == -1);
    teardown(&f);
}

static void cursor_names_the_hovered_row_test(void) {
    struct fixture f;
    show_default(&f);
    pointer(&f.surface, WUI_TK_POINTER_MOTION, row_center(&f.list, 0));
    assert(wui_tk_surface_cursor(&f.surface) == WUI_TK_CURSOR_ARROW);

    pointer(&f.surface, WUI_TK_POINTER_MOTION, wui_tk_vec2i_make(700, 500));
    assert(wui_tk_surface_cursor(&f.surface) == WUI_TK_CURSOR_ARROW);
    teardown(&f);
}

static void cursor_follows_the_sheet_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".menu-item { cursor: text; }")) == WUI_TK_OK);
    struct fixture f;
    show(
        &f,
        ITEMS,
        N_ITEMS,
        &sheet,
        (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    pointer(&f.surface, WUI_TK_POINTER_MOTION, row_center(&f.list, 1));
    assert(wui_tk_surface_cursor(&f.surface) == WUI_TK_CURSOR_TEXT_INPUT);
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

static void keys_move_and_activate_test(void) {
    const wui_tk_list_item items[] = {
        { .label = "One", .action = 1 },
        { .flags = WUI_TK_LIST_ITEM_SEPARATOR },
        { .label = "Off", .action = 2, .flags = WUI_TK_LIST_ITEM_DISABLED },
        { .label = "Two", .action = 3 },
    };
    struct fixture f;
    show(&f, items, 4, NULL, (wui_tk_css_scale_ctx){0});
    wui_tk_widget_set_action_handler(wui_tk_list_widget(&f.list), record_action, NULL);
    wui_tk_surface_focus(&f.surface, wui_tk_list_widget(&f.list));
    assert(key(&f.surface, WUI_TK_UI_KEY_DOWN));
    assert(wui_tk_list_selected(&f.list) == 0);
    assert(key(&f.surface, WUI_TK_UI_KEY_DOWN));
    assert(wui_tk_list_selected(&f.list) == 3);
    assert(key(&f.surface, WUI_TK_UI_KEY_DOWN));
    assert(wui_tk_list_selected(&f.list) == 0);
    assert(key(&f.surface, WUI_TK_UI_KEY_END));
    assert(wui_tk_list_selected(&f.list) == 3);
    assert(key(&f.surface, WUI_TK_UI_KEY_ENTER));
    assert(last_action.kind == WUI_TK_ACTION_ACTIVATE && last_action.id == 3);
    teardown(&f);
}

static void replacing_items_keeps_attachment_and_handlers_test(void) {
    struct fixture f;
    show_default(&f);
    wui_tk_widget *control = wui_tk_list_widget(&f.list);
    wui_tk_widget_set_action_handler(control, record_action, NULL);
    wui_tk_surface_focus(&f.surface, control);

    const wui_tk_list_item replacement[] = {
        { .label = "Open", .action = 9 },
        { .label = "Close", .action = 10 },
    };
    assert(wui_tk_list_set_items(&f.list, replacement, 2) == WUI_TK_OK);
    assert(control->parent == &f.root);
    assert(wui_tk_widget_surface(control) == &f.surface);
    assert(wui_tk_surface_focused(&f.surface) == control);

    action_count = 0;
    wui_tk_list_select(&f.list, 0);
    assert(action_count == 1);
    assert(last_action.kind == WUI_TK_ACTION_CHANGE);
    assert(last_action.id == 9 && last_action.index == 0);
    teardown(&f);
}

static bool destroy_on_change(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    int *activations = userdata;
    if (action->kind == WUI_TK_ACTION_CHANGE) {
        wui_tk_widget_destroy(source);
    } else if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        (*activations)++;
    }
    return false;
}

static void handler_can_destroy_list_during_release_test(void) {
    struct fixture f;
    show_default(&f);
    int activations = 0;
    wui_tk_widget_set_action_handler(wui_tk_list_widget(&f.list), destroy_on_change, &activations);
    wui_tk_vec2i p = row_center(&f.list, 0);
    pointer(&f.surface, WUI_TK_POINTER_PRESS, p);
    pointer(&f.surface, WUI_TK_POINTER_RELEASE, p);
    assert(activations == 0);
    assert(wui_tk_widget_child_count(&f.root) == 0);
    teardown(&f);
}

static void hover_fill_stays_inside_rounded_corner_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".context-menu { background: #141618; border-radius: 4px; }"
        ".menu-item:hover { background: #3DAEE9; }")) == WUI_TK_OK);
    struct fixture f;
    show(
        &f,
        ITEMS,
        N_ITEMS,
        &sheet,
        (wui_tk_css_scale_ctx){ .dpi_scale = 2, .cell_w = 16, .cell_h = 32 });
    pointer(&f.surface, WUI_TK_POINTER_MOTION, row_center(&f.list, 0));
    build(&f);
    const wui_tk_scene_op *panel = NULL, *row_fill = NULL;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        const wui_tk_scene_op *op = &f.scene.ops[i];
        uint32_t c = wui_tk_color_to_argb32(op->color0);
        if (op->kind == WUI_TK_OP_RECT && op->corner_radii[0] > 0.0f &&
            (c & 0x00FFFFFFu) == 0x141618u) {
            panel = op;
        }
        if (op->kind == WUI_TK_OP_RECT && (c & 0x00FFFFFFu) == 0x3DAEE9u) {
            row_fill = op;
        }
    }
    assert(panel && row_fill);
    assert(row_fill->bounds_px.y >= panel->bounds_px.y + (int32_t)panel->corner_radii[0]);
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

static void rows_center_and_inset_text(wui_tk_css_scale_ctx scale) {
    const wui_tk_list_item items[] = {
        { .label = "Copy", .shortcut = "Ctrl+C", .action = 1 },
        { .flags = WUI_TK_LIST_ITEM_SEPARATOR },
        { .label = "Paste", .action = 2 },
    };
    struct fixture f;
    show(&f, items, 3, NULL, scale);
    build(&f);
    wui_tk_debug_view view = { .root = &f.root, .scene = &f.scene, .surface = &f.surface };
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);

    wui_tk_rect2i row = wui_tk_list_item_rect(&f.list, 0);
    wui_tk_rect2i label = wui_tk_debug_text_box(&f.scene, find_text(&f.scene, "Copy"));
    wui_tk_rect2i shortcut = wui_tk_debug_text_box(&f.scene, find_text(&f.scene, "Ctrl+C"));
    int left = label.x - row.x;
    int right = wui_tk_rect2i_end(row).x - wui_tk_rect2i_end(shortcut).x;
    assert(left > 0 && left == right);

    wui_tk_rect2i sep = wui_tk_list_item_rect(&f.list, 1);
    int lines = 0;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        const wui_tk_scene_op *op = &f.scene.ops[i];
        if (op->kind != WUI_TK_OP_RECT ||
            !wui_tk_rect2i_contains(sep, wui_tk_vec2i_make(op->bounds_px.x, op->bounds_px.y))) {
            continue;
        }
        lines++;
        assert(op->bounds_px.height < sep.height);
        int above = op->bounds_px.y - sep.y;
        int below = wui_tk_rect2i_end(sep).y - (op->bounds_px.y + op->bounds_px.height);
        assert(abs(above - below) <= 1);
    }
    assert(lines == 1);
    teardown(&f);
}

static void rows_center_and_inset_text_test(void) {
    rows_center_and_inset_text((wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 17 });
    rows_center_and_inset_text((wui_tk_css_scale_ctx){ .dpi_scale = 2, .cell_w = 16, .cell_h = 34 });
}

static void long_label_stays_inside_its_row_test(void) {
    const wui_tk_list_item items[] = {
        { .label = "Switch to Tab 1: /home/berke/src/terminal_proj/wsap_term - fish",
          .shortcut = "Ctrl+Shift+T",
          .action = 1 },
    };
    struct fixture f;
    show(
        &f,
        items,
        1,
        NULL,
        (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    wui_tk_widget_set_fixed_size(wui_tk_list_widget(&f.list), wui_tk_vec2i_make(260, 40));
    build(&f);
    wui_tk_debug_view view = { .root = &f.root, .scene = &f.scene, .surface = &f.surface };
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);

    wui_tk_rect2i row = wui_tk_list_item_rect(&f.list, 0);
    wui_tk_rect2i shortcut =
        wui_tk_debug_text_box(&f.scene, find_text(&f.scene, "Ctrl+Shift+T"));
    assert(shortcut.width > 0);
    bool marker = false;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        const wui_tk_scene_op *op = &f.scene.ops[i];
        wui_tk_str txt = wui_tk_scene_op_text(&f.scene, op);
        if (op->kind != WUI_TK_OP_GRID_TEXT || txt.len != 3 ||
            memcmp(txt.data, "\xE2\x80\xA6", 3)) {
            continue;
        }
        marker = true;
        assert(op->bounds_px.x + op->bounds_px.width <= shortcut.x);
    }
    assert(marker);
    assert(wui_tk_rect2i_end(row).x >= wui_tk_rect2i_end(shortcut).x);

    wui_tk_widget_set_fixed_size(wui_tk_list_widget(&f.list), wui_tk_vec2i_make(140, 40));
    build(&f);
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);
    assert(!find_text(&f.scene, "\xE2\x80\xA6"));
    assert(find_text(&f.scene, "Ctrl+Shift+T"));
    teardown(&f);
}

/* Returns the first path in the scene, or NULL. */
static const wui_tk_scene_op *find_path(const wui_tk_scene *s) {
    for (uint32_t i = 0; i < s->op_count; i++) {
        if (s->ops[i].kind == WUI_TK_OP_PATH) {
            return &s->ops[i];
        }
    }
    return NULL;
}

/* The arrow of a submenu row ends at the right edge of the shortcuts, and the check mark of
 * a row stands before its shortcut. */
static void marks_align_with_shortcuts_test(void) {
    const wui_tk_list_item items[] = {
        { .label = "Copy", .shortcut = "Ctrl+C", .action = 1 },
        { .label = "Wrap", .shortcut = "Alt+Z", .action = 2, .flags = WUI_TK_LIST_ITEM_CHECKED },
        { .label = "Theme", .action = 3, .flags = WUI_TK_LIST_ITEM_SUBMENU },
    };
    struct fixture f;
    show(&f, items, 3, NULL, (wui_tk_css_scale_ctx){0});
    build(&f);
    int right = wui_tk_rect2i_end(
        wui_tk_debug_text_box(&f.scene, find_text(&f.scene, "Ctrl+C"))).x;
    wui_tk_rect2i shortcut = wui_tk_debug_text_box(&f.scene, find_text(&f.scene, "Alt+Z"));
    assert(wui_tk_rect2i_end(shortcut).x == right);
    int checks = 0, arrows = 0;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        const wui_tk_scene_op *op = &f.scene.ops[i];
        if (op->kind != WUI_TK_OP_PATH) {
            continue;
        }
        float ink_right = 0.0f;
        for (uint32_t j = 0; j < op->data_count; j++) {
            wui_tk_vec2f p = wui_tk_xform_apply(
                f.scene.xforms[op->xform_slot], f.scene.points[op->data_offset + j]);
            float x = p.x + op->stroke_width * 0.5f;
            ink_right = x > ink_right ? x : ink_right;
        }
        wui_tk_vec2i at = wui_tk_rect2i_center(op->bounds_px);
        if (wui_tk_rect2i_contains(wui_tk_list_item_rect(&f.list, 1), at)) {
            assert(ink_right <= (float)shortcut.x);
            checks++;
        } else {
            assert(wui_tk_rect2i_contains(wui_tk_list_item_rect(&f.list, 2), at));
            assert(ink_right <= (float)right && ink_right > (float)right - 1.0f);
            arrows++;
        }
    }
    assert(checks == 1 && arrows == 1);
    teardown(&f);
}

static void check_mark_does_not_outlive_its_item_test(void) {
    const wui_tk_list_item checked[] = {
        { .label = "Alpha", .action = 1, .flags = WUI_TK_LIST_ITEM_CHECKED },
    };
    const wui_tk_list_item plain[] = { { .label = "Beta", .action = 2 } };
    struct fixture f;
    show(&f, checked, 1, NULL, (wui_tk_css_scale_ctx){0});
    build(&f);
    assert(find_path(&f.scene));
    assert(wui_tk_list_set_items(&f.list, plain, 1) == WUI_TK_OK);
    build(&f);
    assert(!find_path(&f.scene));
    teardown(&f);
}

static void many_long_items_are_kept_test(void) {
    enum { N = 300 };
    static wui_tk_list_item items[N];
    static char labels[N][160];
    for (int i = 0; i < N; i++) {
        snprintf(
            labels[i],
            sizeof(labels[i]),
            "item %03d with a label far longer than any fixed buffer "
            "the list used to copy it into, padded to 150 chars....",
            i);
        items[i] = (wui_tk_list_item){
            .label = labels[i],
            .action = i,
            .shortcut = "Ctrl+Shift+Alt+Super+F12",
        };
    }
    wui_tk_list l = {0};
    wui_tk_list_init(&l);
    assert(wui_tk_list_set_items(&l, items, N) == WUI_TK_OK);
    assert(wui_tk_list_count(&l) == N);
    const wui_tk_list_item *last = wui_tk_list_item_at(&l, N - 1);
    assert(last && !strcmp(last->label, labels[N - 1]));
    assert(!strcmp(last->shortcut, "Ctrl+Shift+Alt+Super+F12"));
    wui_tk_widget_destroy(wui_tk_list_widget(&l));
}

static void pinned_geometry_survives_theme_change_test(void) {
    wui_tk_css_sheet roomy = {0};
    assert(wui_tk_css_parse(&roomy, WUI_TK_LIT(
        ".menu-list .menu-item { padding: 10px 20px; }"
        ".menu-item:hover { background: #102030; }")) == WUI_TK_OK);
    struct fixture f;
    show_default(&f);
    wui_tk_list_pin_metrics(&f.list, NULL);
    build(&f);
    wui_tk_rect2i before = wui_tk_list_item_rect(&f.list, 1);
    wui_tk_surface_set_sheet(&f.surface, &roomy);
    pointer(&f.surface, WUI_TK_POINTER_MOTION, row_center(&f.list, 1));
    build(&f);
    assert(wui_tk_rect2i_eq(wui_tk_list_item_rect(&f.list, 1), before));
    bool repainted = false;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        repainted |= (wui_tk_color_to_argb32(f.scene.ops[i].color0) & 0xFFFFFFu) == 0x102030u;
    }
    assert(repainted);
    teardown(&f);
    wui_tk_css_sheet_clear(&roomy);
}

static bool row_filled_with(struct fixture *f, int index, uint32_t rgb) {
    wui_tk_rect2i row = wui_tk_list_item_rect(&f->list, index);
    for (uint32_t i = 0; i < f->scene.op_count; i++) {
        const wui_tk_scene_op *op = &f->scene.ops[i];
        if (op->kind == WUI_TK_OP_RECT &&
            (wui_tk_color_to_argb32(op->color0) & 0x00FFFFFFu) == rgb &&
            wui_tk_rect2i_contains(row, wui_tk_vec2i_make(op->bounds_px.x, op->bounds_px.y))) {
            return true;
        }
    }
    return false;
}

static void item_flags_pick_their_class_rule_test(void) {
    const wui_tk_list_item items[] = {
        { .label = "Plain", .action = 1 },
        { .label = "More", .action = 2, .flags = WUI_TK_LIST_ITEM_SUBMENU },
        { .label = "Off", .action = 3, .flags = WUI_TK_LIST_ITEM_DISABLED },
        { .label = "Both",
          .action = 4,
          .flags = WUI_TK_LIST_ITEM_SUBMENU | WUI_TK_LIST_ITEM_DISABLED },
    };
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".menu-item.submenu { background: #AA0001; }"
        ".menu-item.disabled { background: #0000BB; }"
        ".menu-item.submenu.disabled { background: #00AA00; }")) == WUI_TK_OK);
    struct fixture f;
    show(
        &f,
        items,
        4,
        &sheet,
        (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    build(&f);
    assert(!row_filled_with(&f, 0, 0xAA0001u));
    assert(!row_filled_with(&f, 0, 0x0000BBu));
    assert(!row_filled_with(&f, 0, 0x00AA00u));
    assert(row_filled_with(&f, 1, 0xAA0001u));
    assert(!row_filled_with(&f, 1, 0x0000BBu));
    assert(row_filled_with(&f, 2, 0x0000BBu));
    assert(!row_filled_with(&f, 2, 0xAA0001u));
    assert(row_filled_with(&f, 3, 0x00AA00u));
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

static void non_focusable_list_does_not_take_focus_test(void) {
    struct fixture f;
    show_default(&f);
    wui_tk_list_set_focusable(&f.list, false);
    const wui_tk_list_item items[] = {
        { .label = "One", .action = 1 },
        { .label = "Two", .action = 2 },
    };
    assert(wui_tk_list_set_items(&f.list, items, 2) == WUI_TK_OK);
    assert(wui_tk_surface_focused(&f.surface) == NULL);

    pointer(&f.surface, WUI_TK_POINTER_PRESS, row_center(&f.list, 0));
    assert(wui_tk_surface_focused(&f.surface) == NULL);

    assert(!wui_tk_surface_focus_next(&f.surface));
    assert(wui_tk_surface_focused(&f.surface) == NULL);

    teardown(&f);
}

static bool drag(wui_tk_surface *s, wui_tk_list *l, wui_tk_event_kind kind, wui_tk_vec2i pos) {
    const char *mimes[1] = { "text/uri-list" };
    wui_tk_drag_event d = { .mimes = mimes, .mime_count = 1, .pos = pos };
    wui_tk_ui_event e = wui_tk_ui_event_drag(kind, &d, 0);
    bool handled = wui_tk_widget_event(wui_tk_list_widget(l), &e);
    wui_tk_surface_prepare(s);
    return handled;
}

static void drop_indicator_follows_the_pointer_test(void) {
    struct fixture f;
    show_default(&f);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_rect2i r1 = wui_tk_list_item_rect(&f.list, 1);
    wui_tk_rect2i r2 = wui_tk_list_item_rect(&f.list, 2);

    wui_tk_vec2i p = wui_tk_vec2i_make(r1.x + r1.width / 2, r1.y + r1.height / 2);
    assert(drag(&f.surface, &f.list, WUI_TK_EVENT_DRAG_OVER, p));
    const wui_tk_drop_indicator *mark = wui_tk_list_drop_indicator(&f.list);
    assert(mark);
    assert(mark->mark == WUI_TK_DROP_MARK_ROW);
    assert(wui_tk_list_drop_into(&f.list) == 1);
    assert(wui_tk_list_drop_slot(&f.list) == 2);
    assert(wui_tk_rect2i_eq(mark->rect, r1));

    p = wui_tk_vec2i_make(r2.x + 8, r2.y + 1);
    assert(drag(&f.surface, &f.list, WUI_TK_EVENT_DRAG_OVER, p));
    mark = wui_tk_list_drop_indicator(&f.list);
    assert(mark);
    assert(wui_tk_list_drop_into(&f.list) == -1);
    assert(wui_tk_list_drop_slot(&f.list) == 2);
    assert(mark->rect.y == r2.y);
    assert(mark->rect.height == 2);
    assert(mark->rect.width == r2.width);

    build(&f);
    bool painted = false;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        const wui_tk_scene_op *op = &f.scene.ops[i];
        if (op->kind == WUI_TK_OP_RECT && wui_tk_rect2i_eq(op->bounds_px, mark->rect) &&
            wui_tk_color_to_argb32(op->color0) == 0xFF89B4FAu) {
            painted = true;
        }
    }
    assert(painted);

    assert(drag(&f.surface, &f.list, WUI_TK_EVENT_DRAG_LEAVE, p));
    assert(wui_tk_list_drop_indicator(&f.list) == NULL);
    assert(wui_tk_list_drop_into(&f.list) == -1);
    assert(wui_tk_list_drop_slot(&f.list) == -1);
    teardown(&f);
}

static void capture_lost_clears_drop_mark_test(void) {
    struct fixture f;
    show_default(&f);
    wui_tk_surface_prepare(&f.surface);
    wui_tk_rect2i r = wui_tk_list_item_rect(&f.list, 1);
    wui_tk_vec2i p = wui_tk_vec2i_make(r.x + r.width / 2, r.y + r.height / 2);
    assert(drag(&f.surface, &f.list, WUI_TK_EVENT_DRAG_OVER, p));
    assert(wui_tk_list_drop_indicator(&f.list));
    wui_tk_ui_event lost = { .kind = WUI_TK_EVENT_CAPTURE_LOST };
    assert(wui_tk_widget_event(wui_tk_list_widget(&f.list), &lost));
    assert(wui_tk_list_drop_indicator(&f.list) == NULL);
    assert(wui_tk_list_drop_into(&f.list) == -1);
    assert(wui_tk_list_drop_slot(&f.list) == -1);
    teardown(&f);
}

static void splice_preserves_selection_test(void) {
    wui_tk_list *list = wui_tk_list_new(NULL);
    assert(list);
    assert(wui_tk_list_set_items(list, (wui_tk_list_item[]){
        {.label = "First", .key = "first"},
        {.label = "Second", .key = "second"},
    }, 2) == WUI_TK_OK);
    wui_tk_list_select(list, 1);
    assert(wui_tk_list_set_items(list, (wui_tk_list_item[]){
        {.label = "Renamed", .key = "second"},
        {.label = "First", .key = "first"},
    }, 2) == WUI_TK_OK);
    assert(wui_tk_list_selected(list) == 0);
    assert(wui_tk_list_splice(list, 0, 0, &(wui_tk_list_item){.label = "New"}, 1) == WUI_TK_OK);
    assert(wui_tk_list_selected(list) == 1);
    assert(wui_tk_list_splice(list, 1, 1, NULL, 1) == WUI_TK_ERR_INVALID_ARG);
    assert(strcmp(wui_tk_list_item_at(list, 1)->label, "Renamed") == 0);
    assert(wui_tk_list_splice(list, 1, 1, NULL, 0) == WUI_TK_OK);
    assert(wui_tk_list_selected(list) == -1);
    wui_tk_widget_destroy(wui_tk_list_widget(list));
}

static void disabled_item_does_not_paint_hover_test(void) {
    const wui_tk_list_item items[] = {
        { .label = "Enabled", .action = 1 },
        { .label = "Disabled", .action = 2, .flags = WUI_TK_LIST_ITEM_DISABLED },
    };
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".menu-item:hover { background: #11EE22; }")) == WUI_TK_OK);
    struct fixture f;
    show(
        &f,
        items,
        2,
        &sheet,
        (wui_tk_css_scale_ctx){ .dpi_scale = 1, .cell_w = 8, .cell_h = 16 });
    pointer(&f.surface, WUI_TK_POINTER_MOTION, row_center(&f.list, 1));
    build(&f);
    assert(!row_filled_with(&f, 1, 0x11EE22u));

    pointer(&f.surface, WUI_TK_POINTER_MOTION, row_center(&f.list, 0));
    build(&f);
    assert(row_filled_with(&f, 0, 0x11EE22u));

    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

int main(void) {
    splice_preserves_selection_test();
    disabled_item_does_not_paint_hover_test();
    label_and_shortcut_do_not_overlap_test();
    click_activates_item_test();
    hover_follows_pointer_test();
    cursor_names_the_hovered_row_test();
    cursor_follows_the_sheet_test();
    keys_move_and_activate_test();
    replacing_items_keeps_attachment_and_handlers_test();
    handler_can_destroy_list_during_release_test();
    hover_fill_stays_inside_rounded_corner_test();
    rows_center_and_inset_text_test();
    long_label_stays_inside_its_row_test();
    marks_align_with_shortcuts_test();
    check_mark_does_not_outlive_its_item_test();
    many_long_items_are_kept_test();
    pinned_geometry_survives_theme_change_test();
    item_flags_pick_their_class_rule_test();
    non_focusable_list_does_not_take_focus_test();
    drop_indicator_follows_the_pointer_test();
    capture_lost_clears_drop_mark_test();
    wui_tk_ui_shutdown();
    puts("PASS: list tests");
    return 0;
}
