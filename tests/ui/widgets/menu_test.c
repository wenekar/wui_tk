#include "../../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/color.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"
#include "../ui_test_helpers.h"

static const wui_tk_menu_item SUB_ITEMS[] = {
    { .label = "Dark", .action = 100 },
    { .label = "Light", .action = 101 },
};

static const wui_tk_menu_item ITEMS[] = {
    { .label = "Copy", .action = 1 },
    { .label = NULL, .action = 0, .flags = WUI_TK_LIST_ITEM_SEPARATOR },
    { .label = "Paste", .action = 2, .flags = WUI_TK_LIST_ITEM_DISABLED },
    { .label = "Theme", .action = 10, .flags = WUI_TK_LIST_ITEM_SUBMENU },
    { .label = "Quit", .action = 5, .shortcut = "Ctrl+Q" },
};
#define N_ITEMS ((int)(sizeof(ITEMS) / sizeof(ITEMS[0])))

struct fixture {
    wui_tk_surface surface;
    wui_tk_widget root;
    wui_tk_menu menu;
    wui_tk_menu_layer layer;
    wui_tk_scene scene;
    int activated;
    int highlight;
    int closes;
    int submenus;
};

static bool on_action(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct fixture *f = userdata;
    switch (action->kind) {
    case WUI_TK_ACTION_ACTIVATE:
        f->activated = action->id;
        break;
    case WUI_TK_ACTION_HIGHLIGHT:
        f->highlight = action->id;
        break;
    case WUI_TK_ACTION_CLOSE:
        f->closes++;
        break;
    default:
        break;
    }
    return true;
}

static const wui_tk_menu_item *on_submenu(void *userdata, int32_t action, int32_t *n) {
    struct fixture *f = userdata;
    f->submenus++;
    if (action == 11) {
        static const wui_tk_menu_item other[] = { { .label = "Png", .action = 200 } };
        *n = 1;
        return other;
    }
    *n = (int32_t)(sizeof(SUB_ITEMS) / sizeof(SUB_ITEMS[0]));
    return SUB_ITEMS;
}

static void setup(struct fixture *f, const wui_tk_css_sheet *sheet) {
    *f = (struct fixture){ .activated = -1, .highlight = -2 };
    wui_tk_widget_init(&f->root, NULL, NULL);
    wui_tk_menu_init(&f->menu);
    wui_tk_menu_set_action_handler(&f->menu, on_action, f);
    wui_tk_menu_set_submenu_provider(&f->menu, on_submenu, f);
    wui_tk_menu_layer_init(&f->layer, &f->menu);
    wui_tk_menu_layer_set_origin(&f->layer, wui_tk_vec2i_make(20, 20));
    assert(wui_tk_widget_add_child(&f->root, wui_tk_menu_layer_widget(&f->layer)));
    wui_tk_surface_set_sheet(&f->surface, sheet);
    wui_tk_surface_set_scale(&f->surface, UI_TEST_SCALE_1X);
    wui_tk_surface_set_root(&f->surface, &f->root);
    wui_tk_surface_resize(&f->surface, wui_tk_vec2i_make(800, 600));
}

static void open_menu(struct fixture *f, const wui_tk_menu_item *items, int n) {
    assert(wui_tk_menu_open(&f->menu, items, n));
    wui_tk_surface_prepare(&f->surface);
}

static void teardown(struct fixture *f) {
    wui_tk_surface_destroy(&f->surface);
    wui_tk_widget_destroy(&f->root);
    wui_tk_menu_destroy(&f->menu);
    wui_tk_scene_destroy(&f->scene);
}

static void key(struct fixture *f, wui_tk_ui_key k) {
    (void)ui_test_key(&f->surface, k);
    wui_tk_surface_prepare(&f->surface);
}

static void pointer(
    struct fixture *f,
    wui_tk_pointer_kind kind,
    wui_tk_vec2i pos,
    uint64_t time_ms) {
    (void)ui_test_pointer_ex(&f->surface, kind, pos, 0u, 0u, 0u, time_ms);
    wui_tk_surface_prepare(&f->surface);
}

static void tick(struct fixture *f, uint64_t now_ms) {
    wui_tk_surface_tick(&f->surface, now_ms);
    wui_tk_surface_prepare(&f->surface);
}

static wui_tk_list *level_list(struct fixture *f, int depth) {
    return &f->menu.levels[depth].list;
}

static wui_tk_rect2i item_rect(struct fixture *f, int depth, int index) {
    return wui_tk_list_item_rect(level_list(f, depth), index);
}

static wui_tk_vec2i center(wui_tk_rect2i r) {
    return ui_test_rect_center(r);
}

static bool close_again(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct fixture *f = userdata;
    if (action->kind == WUI_TK_ACTION_CLOSE) {
        f->closes++;
        wui_tk_menu_close(&f->menu);
    }
    return true;
}

static void close_handler_can_close_again_test(void) {
    struct fixture f;
    setup(&f, NULL);
    wui_tk_menu_set_action_handler(&f.menu, close_again, &f);
    open_menu(&f, ITEMS, N_ITEMS);
    wui_tk_menu_close(&f.menu);
    assert(f.closes == 1 && !wui_tk_menu_is_open(&f.menu));
    teardown(&f);
}

static bool replace_on_activate(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    struct fixture *f = userdata;
    on_action(source, action, f);
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        assert(wui_tk_menu_show(&f->layer, &(wui_tk_menu_desc){
            .items = SUB_ITEMS, .count = 2, .on_action = on_action, .userdata = f,
        }));
    }
    return true;
}

static void activate_can_replace_menu_test(void) {
    struct fixture f;
    setup(&f, NULL);
    wui_tk_menu_set_action_handler(&f.menu, replace_on_activate, &f);
    open_menu(&f, ITEMS, N_ITEMS);
    wui_tk_vec2i p = center(item_rect(&f, 0, 0));
    pointer(&f, WUI_TK_POINTER_PRESS, p, 1);
    pointer(&f, WUI_TK_POINTER_RELEASE, p, 2);
    assert(f.activated == 1 && f.closes == 1);
    assert(wui_tk_menu_is_open(&f.menu) && wui_tk_surface_has_modal(&f.surface));
    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_ENTER);
    assert(f.activated == 100 && f.closes == 2);
    assert(!wui_tk_menu_is_open(&f.menu) && !wui_tk_surface_has_modal(&f.surface));
    teardown(&f);
}

struct close_probe {
    wui_tk_menu_layer *layer;
    bool destroy;
    int calls;
};

static bool change_layer_on_close(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    struct close_probe *probe = userdata;
    if (action->kind == WUI_TK_ACTION_CLOSE) {
        probe->calls++;
        if (probe->destroy) {
            wui_tk_widget_destroy(wui_tk_menu_layer_widget(probe->layer));
            probe->layer = NULL;
        } else {
            assert(wui_tk_menu_show(probe->layer, &(wui_tk_menu_desc){
                .items = SUB_ITEMS, .count = 2, .pos = { 4, 8 },
            }));
        }
    }
    return true;
}

static void change_layer_while_replacing_test(bool use_desc, bool destroy) {
    struct close_probe probe = { .layer = wui_tk_menu_layer_new(NULL), .destroy = destroy };
    assert(probe.layer);
    assert(wui_tk_menu_show(probe.layer, &(wui_tk_menu_desc){
        .items = ITEMS, .count = N_ITEMS, .on_action = change_layer_on_close, .userdata = &probe,
    }));
    wui_tk_menu *menu = wui_tk_menu_layer_menu(probe.layer);
    if (use_desc) {
        assert(!wui_tk_menu_show(probe.layer, &(wui_tk_menu_desc){
            .items = ITEMS, .count = N_ITEMS, .pos = { 20, 24 },
        }));
    } else {
        assert(!wui_tk_menu_open(menu, ITEMS, N_ITEMS));
    }
    assert(probe.calls == 1);
    if (destroy) {
        assert(!probe.layer);
    } else {
        assert(wui_tk_menu_is_open(menu));
        assert(wui_tk_list_count(&menu->levels[0].list) == 2);
        assert(wui_tk_list_item_at(&menu->levels[0].list, 0)->action == 100);
        assert(wui_tk_vec2i_eq(probe.layer->state.origin, wui_tk_vec2i_make(4, 8)));
        wui_tk_widget_destroy(wui_tk_menu_layer_widget(probe.layer));
    }
}

static void closed_menu_does_nothing_test(void) {
    struct fixture f;
    setup(&f, NULL);
    assert(!wui_tk_menu_is_open(&f.menu));
    assert(wui_tk_menu_level_count(&f.menu) == 0);
    wui_tk_menu_close(&f.menu);
    assert(f.closes == 0);
    assert(wui_tk_menu_tick(&f.menu, 1000) == 0);
    assert(wui_tk_widget_is_hidden(wui_tk_menu_layer_widget(&f.layer)));
    assert(!wui_tk_surface_has_modal(&f.surface));
    teardown(&f);
}

static void open_and_keyboard_test(void) {
    struct fixture f;
    setup(&f, NULL);
    open_menu(&f, ITEMS, N_ITEMS);
    assert(wui_tk_surface_has_modal(&f.surface));
    wui_tk_rect2i r = wui_tk_menu_level_widget(&f.menu, 0)->bounds;
    assert(r.x == 20 && r.y == 20 && r.width > 0 && r.height > 0);

    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_DOWN);
    assert(f.highlight == 10);
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_menu_level_count(&f.menu) == 2 && f.submenus == 1);
    assert(f.highlight == 100);
    key(&f, WUI_TK_UI_KEY_ENTER);
    assert(f.activated == 100 && f.closes == 1);
    assert(!wui_tk_menu_is_open(&f.menu));
    assert(!wui_tk_surface_has_modal(&f.surface));

    open_menu(&f, ITEMS, N_ITEMS);
    key(&f, WUI_TK_UI_KEY_ESCAPE);
    assert(!wui_tk_menu_is_open(&f.menu) && f.closes == 2);

    open_menu(&f, ITEMS, N_ITEMS);
    wui_tk_ui_event q = wui_tk_ui_event_text("q", 1, 0);
    wui_tk_surface_dispatch(&f.surface, &q);
    assert(f.activated == 5);
    teardown(&f);
}

static void menu_keys_request_frame_test(void) {
    struct fixture f;
    setup(&f, NULL);
    open_menu(&f, ITEMS, N_ITEMS);
    wui_tk_surface_take_frame_request(&f.surface);

    key(&f, WUI_TK_UI_KEY_DOWN);
    assert(wui_tk_surface_frame_pending(&f.surface));
    wui_tk_surface_take_frame_request(&f.surface);

    key(&f, WUI_TK_UI_KEY_ESCAPE);
    assert(!wui_tk_menu_is_open(&f.menu));
    assert(wui_tk_surface_frame_pending(&f.surface));
    teardown(&f);
}

static void submenu_first_row_aligns_with_trigger_test(void) {
    struct fixture f;
    setup(&f, NULL);
    open_menu(&f, ITEMS, N_ITEMS);
    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_menu_level_count(&f.menu) == 2);
    wui_tk_rect2i trigger = item_rect(&f, 0, 3);
    wui_tk_rect2i first = item_rect(&f, 1, 0);
    assert(first.y == trigger.y && first.height == trigger.height);
    assert(first.x >= wui_tk_rect2i_end(trigger).x);
    teardown(&f);
}

static void closing_submenu_reports_parent_highlight_test(void) {
    static const wui_tk_ui_key keys[] = {
        WUI_TK_UI_KEY_ESCAPE,
        WUI_TK_UI_KEY_LEFT,
        WUI_TK_UI_KEY_BACKSPACE,
    };
    for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
        struct fixture f;
        setup(&f, NULL);
        open_menu(&f, ITEMS, N_ITEMS);
        key(&f, WUI_TK_UI_KEY_DOWN);
        key(&f, WUI_TK_UI_KEY_DOWN);
        key(&f, WUI_TK_UI_KEY_RIGHT);
        assert(f.highlight == 100);
        key(&f, keys[k]);
        assert(wui_tk_menu_level_count(&f.menu) == 1);
        assert(f.highlight == 10);
        teardown(&f);
    }
}

static bool scene_has_color(const wui_tk_scene *s, uint32_t argb) {
    for (uint32_t i = 0; i < s->op_count; i++) {
        if (s->ops[i].kind != WUI_TK_OP_GRID_TEXT &&
            wui_tk_color_to_argb32(s->ops[i].color0) == argb) {
            return true;
        }
    }
    return false;
}

static void pointer_test(void) {
    struct fixture f;
    setup(&f, NULL);
    open_menu(&f, ITEMS, N_ITEMS);
    wui_tk_vec2i p = center(item_rect(&f, 0, 0));
    pointer(&f, WUI_TK_POINTER_MOTION, p, 1);
    assert(f.highlight == 1);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_color(&f.scene, 0xFF313244u));
    assert(!scene_has_color(&f.scene, 0xFF585B70u));
    pointer(&f, WUI_TK_POINTER_PRESS, p, 2);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(scene_has_color(&f.scene, 0xFF585B70u));
    pointer(&f, WUI_TK_POINTER_RELEASE, p, 3);
    assert(f.activated == 1 && f.closes == 1);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(!scene_has_color(&f.scene, 0xFF585B70u));

    open_menu(&f, ITEMS, N_ITEMS);
    wui_tk_vec2i off = center(item_rect(&f, 0, 2));
    pointer(&f, WUI_TK_POINTER_PRESS, off, 4);
    pointer(&f, WUI_TK_POINTER_RELEASE, off, 5);
    assert(wui_tk_menu_is_open(&f.menu));
    pointer(&f, WUI_TK_POINTER_PRESS, wui_tk_vec2i_make(700, 500), 6);
    assert(!wui_tk_menu_is_open(&f.menu) && f.closes == 2);
    teardown(&f);
}

static void hover_delay_and_aim_test(void) {
    struct fixture f;
    setup(&f, NULL);
    open_menu(&f, ITEMS, N_ITEMS);
    wui_tk_rect2i trigger = item_rect(&f, 0, 3);
    pointer(&f, WUI_TK_POINTER_MOTION, center(trigger), 1000);
    assert(f.highlight == 10);
    tick(&f, 1200);
    assert(wui_tk_menu_level_count(&f.menu) == 1);
    assert(wui_tk_surface_next_deadline(&f.surface) == 1400);
    tick(&f, 1450);
    assert(wui_tk_menu_level_count(&f.menu) == 2);
    assert(f.highlight != 100);
    assert(wui_tk_list_selected(level_list(&f, 1)) == -1);

    wui_tk_rect2i quit = item_rect(&f, 0, 4);
    pointer(
        &f,
        WUI_TK_POINTER_MOTION,
        wui_tk_vec2i_make(wui_tk_rect2i_end(quit).x - 2, quit.y + 2),
        1460);
    assert(wui_tk_menu_level_count(&f.menu) == 2);
    tick(&f, 1600);
    assert(wui_tk_menu_level_count(&f.menu) == 2);
    tick(&f, 1800);
    assert(wui_tk_menu_level_count(&f.menu) == 1);

    pointer(&f, WUI_TK_POINTER_MOTION, center(trigger), 2000);
    tick(&f, 2500);
    assert(wui_tk_menu_level_count(&f.menu) == 2);
    pointer(&f, WUI_TK_POINTER_MOTION, center(item_rect(&f, 1, 0)), 2510);
    assert(f.highlight == 100);
    pointer(&f, WUI_TK_POINTER_MOTION, center(trigger), 2520);
    pointer(&f, WUI_TK_POINTER_MOTION, center(item_rect(&f, 0, 0)), 2530);
    assert(wui_tk_menu_level_count(&f.menu) == 1);
    assert(wui_tk_surface_next_deadline(&f.surface) == 0);
    teardown(&f);
}

static const wui_tk_menu_item TWO_SUBMENUS[] = {
    { .label = "Theme", .action = 10, .flags = WUI_TK_LIST_ITEM_SUBMENU },
    { .label = "Export", .action = 11, .flags = WUI_TK_LIST_ITEM_SUBMENU },
};

static void sibling_submenu_replaces_the_level_test(void) {
    struct fixture f;
    setup(&f, NULL);
    open_menu(&f, TWO_SUBMENUS, 2);
    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_menu_level_count(&f.menu) == 2);
    assert(!strcmp(wui_tk_list_item_at(level_list(&f, 1), 0)->label, "Dark"));
    uint32_t gen = wui_tk_menu_generation(&f.menu);
    key(&f, WUI_TK_UI_KEY_LEFT);
    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_menu_level_count(&f.menu) == 2);
    assert(wui_tk_menu_generation(&f.menu) != gen);
    assert(!strcmp(wui_tk_list_item_at(level_list(&f, 1), 0)->label, "Png"));
    wui_tk_rect2i first = item_rect(&f, 1, 0);
    assert(first.y == item_rect(&f, 0, 1).y);
    teardown(&f);
}

static void open_menu_keeps_its_geometry_test(void) {
    wui_tk_css_sheet roomy = {0};
    assert(wui_tk_css_parse(&roomy, WUI_TK_LIT(
        ".menu-item { padding: 12px 20px; }"
        ".menu-list { padding: 10px; }"
        ".context-menu { background: #654321; }"
        ".menu-item:hover { background: #123456; }")) == WUI_TK_OK);
    struct fixture f;
    setup(&f, NULL);
    open_menu(&f, ITEMS, N_ITEMS);
    wui_tk_rect2i bounds = wui_tk_menu_level_widget(&f.menu, 0)->bounds;
    wui_tk_rect2i item = item_rect(&f, 0, 0);
    pointer(&f, WUI_TK_POINTER_MOTION, center(item), 1);
    assert(wui_tk_list_hovered(level_list(&f, 0)) == 0);

    wui_tk_surface_set_sheet(&f.surface, &roomy);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    assert(wui_tk_rect2i_eq(wui_tk_menu_level_widget(&f.menu, 0)->bounds, bounds));
    assert(wui_tk_rect2i_eq(item_rect(&f, 0, 0), item));
    assert(wui_tk_list_hovered(level_list(&f, 0)) == 0);
    assert(scene_has_color(&f.scene, 0xFF654321u));
    assert(scene_has_color(&f.scene, 0xFF123456u));

    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(item_rect(&f, 1, 0).height == item.height);

    wui_tk_menu_close(&f.menu);
    wui_tk_surface_prepare(&f.surface);
    open_menu(&f, ITEMS, N_ITEMS);
    assert(item_rect(&f, 0, 0).height > item.height);
    teardown(&f);
    wui_tk_css_sheet_clear(&roomy);
}

static void panel_decoration_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".context-menu { background: #112233; border-width: 2px; "
        "border-color: #445566; border-radius: 8px; "
        "box-shadow: 2px 3px 4px #10203080; }")) == WUI_TK_OK);
    struct fixture f;
    setup(&f, &sheet);
    open_menu(&f, ITEMS, N_ITEMS);
    assert(wui_tk_surface_build_scene(&f.surface, &f.scene) == WUI_TK_OK);
    wui_tk_vec2i at = wui_tk_vec2i_make(
        wui_tk_menu_level_widget(&f.menu, 0)->bounds.x,
        wui_tk_menu_level_widget(&f.menu, 0)->bounds.y);
    wui_tk_insets2i shadow = wui_tk_menu_level_shadow(&f.menu, 0);
    assert(shadow.left > 0 && shadow.bottom > shadow.top);

    int extent = wui_tk_shadow_extent(4);
    int shadow_ops = 0, first_panel_op = -1;
    bool border = false, fill = false;
    for (uint32_t i = 0; i < f.scene.op_count; i++) {
        const wui_tk_scene_op *op = &f.scene.ops[i];
        uint32_t c = wui_tk_color_to_argb32(op->color0);
        if (first_panel_op < 0 &&
            (op->kind == WUI_TK_OP_RECT || op->kind == WUI_TK_OP_SHADOW)) {
            first_panel_op = op->kind == WUI_TK_OP_SHADOW ? 0 : 1;
        }
        if (op->kind == WUI_TK_OP_SHADOW) {
            shadow_ops++;
            assert((c & 0x00FFFFFFu) == 0x102030u);
            assert(op->corner_radii[0] == 8.0f && op->stroke_width == 4.0f);
            assert(op->bounds_px.x == at.x + 2 - extent &&
                   op->bounds_px.y == at.y + 3 - extent);
        } else if (op->kind == WUI_TK_OP_RECT && op->corner_radii[0] > 0.0f) {
            if (c == 0xFF445566u) {
                border = true;
                assert(op->corner_radii[0] == 8.0f);
            } else if (c == 0xFF112233u) {
                fill = true;
                assert(op->corner_radii[0] == 6.0f);
            }
        }
    }
    assert(shadow_ops == 1 && first_panel_op == 0);
    assert(border && fill);
    teardown(&f);
    wui_tk_css_sheet_clear(&sheet);
}

static void menu_show_desc_test(void) {
    struct fixture f;
    setup(&f, NULL);

    const wui_tk_menu_item items[] = {
        { .label = "One", .action = 1 },
        { .flags = WUI_TK_LIST_ITEM_SEPARATOR },
        { .label = "Two", .action = 2 },
    };

    assert(wui_tk_menu_show(
        &f.layer,
        &(wui_tk_menu_desc){
            .pos = { .x = 50, .y = 60 },
            .items = items,
            .count = 3,
            .on_action = on_action,
            .userdata = &f,
        }));
    assert(wui_tk_menu_is_open(&f.menu));
    assert(wui_tk_menu_level_count(&f.menu) == 1);

    wui_tk_menu_close(&f.menu);
    assert(!wui_tk_menu_is_open(&f.menu));
    assert(f.closes >= 1);

    teardown(&f);
}

struct escape_probe {
    struct fixture *f;
    int count;
    int32_t last_dir;
};

static void on_menu_escape(wui_tk_menu *menu, int32_t direction, void *userdata) {
    (void)menu;
    struct escape_probe *p = (struct escape_probe *)userdata;
    p->count++;
    p->last_dir = direction;
}

static void horizontal_escape_test(void) {
    struct fixture f;
    setup(&f, NULL);
    struct escape_probe probe = { .f = &f, .count = 0, .last_dir = 0 };

    assert(wui_tk_menu_show(
        &f.layer,
        &(wui_tk_menu_desc){
            .pos = { .x = 20, .y = 20 },
            .items = ITEMS,
            .count = N_ITEMS,
            .on_action = on_action,
            .on_submenu = on_submenu,
            .on_escape = on_menu_escape,
            .userdata = &f,
        }));
    wui_tk_menu_set_escape_handler(&f.menu, on_menu_escape, &probe);
    wui_tk_surface_prepare(&f.surface);

    /* Left at root depth escapes with -1. */
    key(&f, WUI_TK_UI_KEY_LEFT);
    assert(probe.count == 1 && probe.last_dir == -1);

    /* Right on non-submenu item at root depth escapes with +1. */
    key(&f, WUI_TK_UI_KEY_DOWN); /* Copy */
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(probe.count == 2 && probe.last_dir == 1);

    /* Right on submenu item opens submenu instead of escaping. */
    key(&f, WUI_TK_UI_KEY_DOWN); /* Theme (submenu) */
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_menu_level_count(&f.menu) == 2);
    assert(probe.count == 2);

    /* Left inside submenu pops submenu instead of escaping. */
    key(&f, WUI_TK_UI_KEY_LEFT);
    assert(wui_tk_menu_level_count(&f.menu) == 1);
    assert(probe.count == 2);

    /* Right on non-submenu leaf inside submenu escapes with +1. */
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_menu_level_count(&f.menu) == 2);
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(probe.count == 3 && probe.last_dir == 1);

    /* Re-showing without on_escape clears any prior escape handler. */
    assert(wui_tk_menu_show(
        &f.layer,
        &(wui_tk_menu_desc){
            .pos = { .x = 20, .y = 20 },
            .items = ITEMS,
            .count = N_ITEMS,
            .on_action = on_action,
            .userdata = &f,
        }));
    wui_tk_surface_prepare(&f.surface);
    key(&f, WUI_TK_UI_KEY_LEFT);
    assert(probe.count == 3);

    teardown(&f);
}

static void dispatch_utf8_text(struct fixture *f, const char *utf8) {
    wui_tk_ui_event ev = wui_tk_ui_event_text(utf8, strlen(utf8), 0);
    wui_tk_surface_dispatch(&f->surface, &ev);
    wui_tk_surface_prepare(&f->surface);
}

static void utf8_turkish_mnemonic_test(void) {
    static const wui_tk_menu_item TR_ITEMS[] = {
        { .label = "&I\xC5\x9F\xC4\xB1k", .action = 1 },            /* &Işık */
        { .label = "&\xC4\xB0\xC3\xA7" "e Aktar", .action = 2 },    /* &İçe Aktar */
        { .label = "&\xC3\x96nizleme", .action = 3 },               /* &Önizleme */
        { .label = "&\xC3\x9Cst", .action = 4 },                    /* &Üst */
        { .label = "&\xC3\x87\xC4\xB1k\xC4\xB1\xC5\x9F", .action = 5 }, /* &Çıkış */
        { .label = "&\xC5\x9E" "ablon", .action = 6 },              /* &Şablon */
    };
    const int n_tr = (int)(sizeof(TR_ITEMS) / sizeof(TR_ITEMS[0]));
    static const struct { const char *utf8; int action; } cases[] = {
        { "i", 2 },           /* dotted 'i' prefers '&İçe Aktar' over '&Işık' */
        { "\xC4\xB1", 1 },    /* dotless 'ı' matches '&Işık' */
        { "\xC3\xB6", 3 },    /* 'ö' -> '&Önizleme' */
        { "\xC3\xBC", 4 },    /* 'ü' -> '&Üst' */
        { "\xC3\xA7", 5 },    /* 'ç' -> '&Çıkış' */
        { "\xC5\x9F", 6 },    /* 'ş' -> '&Şablon' */
    };
    struct fixture f;
    setup(&f, NULL);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        open_menu(&f, TR_ITEMS, n_tr);
        dispatch_utf8_text(&f, cases[i].utf8);
        assert(f.activated == cases[i].action);
    }

    /* English menu still matches 'i' -> '&Import' via general fallback, and skips '&&'. */
    static const wui_tk_menu_item EN_ITEMS[] = {
        { .label = "Save && &Import", .action = 42 },
        { .label = "&Export", .action = 43 },
    };
    open_menu(&f, EN_ITEMS, 2);
    dispatch_utf8_text(&f, "i");
    assert(f.activated == 42);

    teardown(&f);
}

static void reopening_menu_and_submenu_resets_selection_test(void) {
    struct fixture f;
    setup(&f, NULL);
    open_menu(&f, ITEMS, N_ITEMS);
    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_DOWN);
    assert(wui_tk_list_selected(level_list(&f, 0)) == 3);
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_list_selected(level_list(&f, 1)) == 0);
    wui_tk_menu_close(&f.menu);

    open_menu(&f, ITEMS, N_ITEMS);
    assert(wui_tk_list_selected(level_list(&f, 0)) == -1);
    key(&f, WUI_TK_UI_KEY_DOWN);
    assert(wui_tk_list_selected(level_list(&f, 0)) == 0);
    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_RIGHT);
    assert(wui_tk_list_selected(level_list(&f, 1)) == 0);
    key(&f, WUI_TK_UI_KEY_DOWN);
    assert(wui_tk_list_selected(level_list(&f, 1)) == 1);
    teardown(&f);
}

static bool focus_target_on_activate(wui_tk_widget *source, const wui_tk_action *action, void *userdata) {
    (void)source;
    wui_tk_widget *target = userdata;
    if (action->kind == WUI_TK_ACTION_ACTIVATE) {
        wui_tk_widget_focus(target);
    }
    return true;
}

static void menu_action_focus_survives_close_test(void) {
    struct fixture f;
    setup(&f, NULL);
    wui_tk_widget target;
    wui_tk_widget_init(&target, NULL, NULL);
    wui_tk_widget_set_focusable(&target, true);
    assert(wui_tk_widget_add_child(&f.root, &target));
    wui_tk_menu_set_action_handler(&f.menu, focus_target_on_activate, &target);
    open_menu(&f, ITEMS, N_ITEMS);
    key(&f, WUI_TK_UI_KEY_DOWN);
    key(&f, WUI_TK_UI_KEY_ENTER);
    assert(!wui_tk_menu_is_open(&f.menu));
    assert(wui_tk_widget_is_hidden(wui_tk_menu_layer_widget(&f.layer)));
    assert(wui_tk_surface_focused(&f.surface) == &target);
    wui_tk_widget_destroy(&target);
    teardown(&f);
}

static void menu_empty_null_text_event_test(void) {
    struct fixture f;
    setup(&f, NULL);
    open_menu(&f, ITEMS, N_ITEMS);
    wui_tk_ui_event empty = wui_tk_ui_event_text(NULL, 0u, 0u);
    (void)wui_tk_surface_dispatch(&f.surface, &empty);
    assert(wui_tk_menu_is_open(&f.menu));
    teardown(&f);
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

/* Closing the menu moves the focus back, and that focus handler destroys the menu layer. */
static void menu_destroyed_by_focus_while_closing_test(void) {
    wui_tk_surface *surface = wui_tk_surface_create(NULL);
    wui_tk_widget *root = wui_tk_column_new(NULL);
    wui_tk_widget *opener = wui_tk_button_widget(wui_tk_button_new(root, "Open"));
    wui_tk_menu_layer *layer = wui_tk_menu_layer_new(root);
    wui_tk_widget *victim = NULL;
    assert(surface && root && opener && layer);
    wui_tk_widget_set_event_handler(opener, destroy_on_focus_in, &victim);
    assert(wui_tk_surface_set_root(surface, root));
    wui_tk_surface_resize(surface, wui_tk_vec2i_make(600, 300));
    wui_tk_surface_focus(surface, opener);
    assert(wui_tk_menu_show(layer, &(wui_tk_menu_desc){
        .items = ITEMS, .count = N_ITEMS, .pos = { 20, 20 } }));
    wui_tk_surface_prepare(surface);
    assert(wui_tk_surface_focused(surface) != opener);
    victim = wui_tk_menu_layer_widget(layer);
    wui_tk_menu_close(wui_tk_menu_layer_menu(layer));
    assert(!victim);
    assert(wui_tk_surface_focused(surface) == opener);
    wui_tk_surface_destroy(surface);
    wui_tk_widget_destroy(root);
}

int main(void) {
    close_handler_can_close_again_test();
    change_layer_while_replacing_test(true, true);
    change_layer_while_replacing_test(false, true);
    change_layer_while_replacing_test(true, false);
    change_layer_while_replacing_test(false, false);
    activate_can_replace_menu_test();
    closed_menu_does_nothing_test();
    open_and_keyboard_test();
    menu_action_focus_survives_close_test();
    menu_keys_request_frame_test();
    submenu_first_row_aligns_with_trigger_test();
    closing_submenu_reports_parent_highlight_test();
    pointer_test();
    hover_delay_and_aim_test();
    sibling_submenu_replaces_the_level_test();
    reopening_menu_and_submenu_resets_selection_test();
    open_menu_keeps_its_geometry_test();
    panel_decoration_test();
    menu_show_desc_test();
    horizontal_escape_test();
    utf8_turkish_mnemonic_test();
    menu_empty_null_text_event_test();
    menu_destroyed_by_focus_while_closing_test();
    wui_tk_ui_shutdown();
    puts("PASS: menu tests");
    return 0;
}
