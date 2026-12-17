#include "../../../src/ui/widgets_internal.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/audit.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

static const wui_tk_widget_ops ROOT_OPS = { .name = "test-overlay" };

struct changes {
    int count;
    int index;
    uint32_t modifiers;
    wui_tk_widget *source;
};

static bool changed(wui_tk_widget *source, const wui_tk_action *action, void *ud) {
    struct changes *changes = ud;
    assert(action->kind != WUI_TK_ACTION_ACTIVATE);
    if (action->kind != WUI_TK_ACTION_CHANGE) {
        return false;
    }
    changes->count++;
    changes->index = action->index;
    changes->modifiers = action->modifiers;
    changes->source = source;
    return true;
}

static void key(wui_tk_surface *surface, wui_tk_ui_key key_code) {
    wui_tk_ui_event event = wui_tk_ui_event_key((wui_tk_key_event){ .key = key_code }, 0);
    assert(wui_tk_surface_dispatch(surface, &event));
}

static void lint(wui_tk_surface *surface, wui_tk_widget *root) {
    wui_tk_scene scene = {0};
    assert(wui_tk_surface_build_scene(surface, &scene) == WUI_TK_OK);
    wui_tk_debug_view view = { .root = root, .surface = surface, .scene = &scene };
    assert(wui_tk_debug_lint_scene(&view, NULL, 0) == 0);
    wui_tk_scene_destroy(&scene);
}

static wui_tk_dropdown_item many_items[40];
static char many_labels[40][12];

static void long_choice_label_test(void) {
    char label[300];
    memset(label, 'x', sizeof(label) - 1);
    label[sizeof(label) - 1] = '\0';
    wui_tk_dropdown dropdown;
    wui_tk_dropdown_init(&dropdown);
    wui_tk_dropdown_item items[] = {
        { "Short", "short" },
        { label, "long" },
    };
    assert(wui_tk_dropdown_set_items(&dropdown, items, 2) == WUI_TK_OK);
    assert(wui_tk_dropdown_set_value(&dropdown, "long") == WUI_TK_OK);
    assert(wui_tk_dropdown_set_value(&dropdown, "missing") == WUI_TK_ERR_NOT_FOUND);
    assert(strcmp(wui_tk_dropdown_value(&dropdown), "long") == 0);
    assert(wui_tk_dropdown_set_value(&dropdown, NULL) == WUI_TK_OK);
    assert(!strcmp(wui_tk_button_text(&dropdown.button), "Choose  v"));
    assert(wui_tk_dropdown_set_value(&dropdown, "long") == WUI_TK_OK);
    const char *display = wui_tk_button_text(&dropdown.button);
    assert(!strncmp(display, label, strlen(label)));
    assert(!strcmp(display + strlen(label), "  v"));
    wui_tk_widget_destroy(wui_tk_dropdown_widget(&dropdown));
}

static void view_dropdown_outside_scroll_test(wui_tk_node_kind root_kind) {
    const wui_tk_dropdown_item items[] = {
        { "First", "first" },
        { "Second", "second" },
    };
    wui_tk_box *box = NULL;
    wui_tk_label *heading = NULL;
    wui_tk_dropdown *dropdown = NULL;
    wui_tk_scrollview *scroll = NULL;
    struct changes changes = {0};
    wui_tk_node_desc dropdown_node = {
        .kind = WUI_TK_NODE_DROPDOWN,
        .key = WUI_TK_LIT("choice"),
        .bind.dropdown = &dropdown,
        .props.dropdown = {
            .items = items,
            .item_count = 2,
            .accessible_name = WUI_TK_LIT("Choice"),
        },
    };
    wui_tk_node_desc scroll_node = {
        .kind = WUI_TK_NODE_SCROLLVIEW,
        .key = WUI_TK_LIT("scroll"),
        .bind.scrollview = &scroll,
        .children = &dropdown_node,
        .child_count = 1,
    };
    wui_tk_node_desc children[] = {
        { .kind = WUI_TK_NODE_LABEL,
          .key = WUI_TK_LIT("heading"),
          .bind.label = &heading,
          .props.label.text = WUI_TK_LIT("Heading") },
        scroll_node,
    };
    wui_tk_node_desc root = {
        .kind = root_kind,
        .key = WUI_TK_LIT("form"),
        .bind.box = &box,
        .class_name = WUI_TK_LIT("test-form"),
        .children = children,
        .child_count = 2,
        .on_action = changed,
        .action_userdata = &changes,
    };
    wui_tk_view_diagnostic diagnostic = {0};
    struct wui_tk_view *view = wui_tk_view_mount(&root, &diagnostic);
    assert(view && box && heading && dropdown && scroll);
    wui_tk_widget *view_root = wui_tk_view_root(view);
    assert(view_root == wui_tk_box_widget(box));
    assert(wui_tk_debug_find(view_root, "@choice") == wui_tk_dropdown_widget(dropdown));
    assert(wui_tk_debug_find(view_root, "@form") == view_root);
    assert(wui_tk_view_find_key(view, WUI_TK_LIT("heading")) == wui_tk_label_widget(heading));
    wui_tk_widget_set_fixed_size(wui_tk_scrollview_widget(scroll), wui_tk_vec2i_make(220, 42));
    wui_tk_widget_set_fixed_size(wui_tk_dropdown_widget(dropdown), wui_tk_vec2i_make(200, 32));
    wui_tk_widget_set_fixed_size(wui_tk_label_widget(heading), wui_tk_vec2i_make(200, 20));
    wui_tk_surface surface = {0};
    wui_tk_css_sheet sheet = {0};
    wui_tk_css_init_default(&sheet);
    assert(wui_tk_css_parse(
        &sheet, WUI_TK_LIT(".test-form { padding: 12px; background: #123456; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_root(&surface, view_root);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(480, 360));
    wui_tk_widget *form = wui_tk_view_find_key(view, WUI_TK_LIT("form"));
    assert(form && form == view_root);
    assert((form->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0 &&
           wui_tk_color_to_argb32(form->style.bg_color) == 0xff123456u);
    assert(form->bounds.width == 480 && form->bounds.height == 360);
    wui_tk_debug_parts parts = {0};
    wui_tk_debug_collect_parts(form, &parts);
    assert(parts.n > 0 && !strcmp(parts.items[0].name, "content"));
    assert(parts.items[0].rect.x == form->bounds.x + 12);
    assert(parts.items[0].rect.y == form->bounds.y + 12);
    wui_tk_debug_parts_free(&parts);
    wui_tk_surface_focus(&surface, wui_tk_button_widget(&dropdown->button));
    key(&surface, WUI_TK_UI_KEY_ENTER);
    assert(wui_tk_dropdown_is_open(dropdown));
    assert((wui_tk_widget_style_pseudo(&dropdown->button.widget) & WUI_TK_CSS_PSEUDO_CHECKED) != 0u);
    wui_tk_widget *trigger = &dropdown->button.widget;
    wui_tk_ui_event motion = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_MOTION, .pos = wui_tk_rect2i_center(trigger->bounds)}, 0);
    (void)wui_tk_surface_dispatch(&surface, &motion);
    wui_tk_surface_prepare(&surface);
    assert((wui_tk_widget_style_pseudo(trigger) & WUI_TK_CSS_PSEUDO_HOVER) != 0u);
    assert(wui_tk_color_to_argb32(trigger->style.border_color) == 0xffb4befeu);
    motion.data.pointer.kind = WUI_TK_POINTER_LEAVE;
    (void)wui_tk_surface_dispatch(&surface, &motion);
    wui_tk_surface_prepare(&surface);
    assert((wui_tk_widget_style_pseudo(trigger) & WUI_TK_CSS_PSEUDO_HOVER) == 0u);
    assert(wui_tk_color_to_argb32(trigger->style.border_color) == 0xff89b4fau);
    motion.data.pointer.kind = WUI_TK_POINTER_MOTION;
    (void)wui_tk_surface_dispatch(&surface, &motion);
    wui_tk_dropdown_close(dropdown);
    assert((wui_tk_widget_style_pseudo(trigger) &
        (WUI_TK_CSS_PSEUDO_CHECKED | WUI_TK_CSS_PSEUDO_HOVER)) == 0u);
    assert(wui_tk_dropdown_open(dropdown));
    assert(wui_tk_surface_has_modal(&surface));
    wui_tk_surface_prepare(&surface);
    if (root_kind == WUI_TK_NODE_COLUMN) {
        int before = dropdown->panel.widget.bounds.y;
        wui_tk_widget_set_hidden(wui_tk_label_widget(heading), true);
        wui_tk_surface_prepare(&surface);
        assert(dropdown->panel.widget.bounds.y < before);
    }
    wui_tk_rect2i item = wui_tk_list_item_rect(&dropdown->list, 1);
    wui_tk_rect2i clip = wui_tk_scrollview_widget(scroll)->bounds;
    assert(item.width > 0 && item.height > 0);
    assert(item.y >= clip.y + clip.height);
    lint(&surface, view_root);
    wui_tk_vec2i pos = wui_tk_vec2i_make(item.x + item.width / 2, item.y + item.height / 2);
    wui_tk_ui_event pointer = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){ .kind = WUI_TK_POINTER_PRESS, .pos = pos }, 0);
    assert(wui_tk_surface_dispatch(&surface, &pointer));
    pointer.data.pointer.kind = WUI_TK_POINTER_RELEASE;
    wui_tk_surface_dispatch(&surface, &pointer);
    assert(!strcmp(wui_tk_dropdown_value(dropdown), "second"));
    assert(changes.count == 1 && changes.index == 1);
    assert(!wui_tk_surface_has_modal(&surface));
    assert(wui_tk_surface_focused(&surface) == wui_tk_button_widget(&dropdown->button));

    assert(wui_tk_dropdown_open(dropdown));
    wui_tk_widget_set_hidden(wui_tk_scrollview_widget(scroll), true);
    wui_tk_surface_prepare(&surface);
    assert(!wui_tk_dropdown_is_open(dropdown));
    assert((wui_tk_widget_style_pseudo(&dropdown->button.widget) & WUI_TK_CSS_PSEUDO_CHECKED) == 0u);
    assert(!wui_tk_surface_has_modal(&surface));
    wui_tk_widget_set_hidden(wui_tk_scrollview_widget(scroll), false);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_dropdown_open(dropdown));
    assert(wui_tk_widget_remove_child(
        wui_tk_scrollview_widget(scroll), wui_tk_dropdown_widget(dropdown)));
    wui_tk_surface_prepare(&surface);
    assert(!wui_tk_dropdown_is_open(dropdown));
    assert(!wui_tk_surface_has_modal(&surface));
    assert(wui_tk_widget_add_child(
        wui_tk_scrollview_widget(scroll), wui_tk_dropdown_widget(dropdown)));
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_dropdown_open(dropdown));
    wui_tk_view_destroy(view);
    assert(!box && !heading && !dropdown && !scroll);
    assert(!wui_tk_surface_root(&surface));
    assert(!wui_tk_surface_has_modal(&surface));
    wui_tk_surface_destroy(&surface);
    wui_tk_css_sheet_clear(&sheet);
}

static void long_list_bar_test(void) {
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, &ROOT_OPS, NULL);
    wui_tk_dropdown dropdown;
    wui_tk_dropdown_init(&dropdown);
    wui_tk_surface surface = {0};
    for (int i = 0; i < 40; i++) {
        snprintf(many_labels[i], sizeof(many_labels[i]), "item %02d", i);
        many_items[i] = (wui_tk_dropdown_item){
            .label = many_labels[i],
            .value = many_labels[i],
        };
    }
    assert(wui_tk_dropdown_set_items(&dropdown, many_items, 40) == WUI_TK_OK);
    wui_tk_widget_set_fixed_size(wui_tk_dropdown_widget(&dropdown), wui_tk_vec2i_make(200, 32));
    wui_tk_widget_set_placement(
        &dropdown.widget, (wui_tk_placement){ .kind = WUI_TK_PLACE_AT });
    assert(wui_tk_widget_add_child(&root, wui_tk_dropdown_widget(&dropdown)));
    wui_tk_surface_set_root(&surface, &root);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(480, 360));
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_focus(&surface, wui_tk_button_widget(&dropdown.button));
    key(&surface, WUI_TK_UI_KEY_ENTER);
    assert(wui_tk_dropdown_is_open(&dropdown));
    wui_tk_surface_prepare(&surface);

    assert(wui_tk_scrollview_content_height(&dropdown.scroll) >
           wui_tk_scrollview_viewport_height(&dropdown.scroll));
    assert(!wui_tk_scrollview_is_shown(&dropdown.scroll));

    wui_tk_rect2i view = dropdown.scroll.widget.bounds;
    wui_tk_vec2i on_track = wui_tk_vec2i_make(wui_tk_rect2i_end(view).x - 2, view.y + 10);
    wui_tk_ui_event motion = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){ .kind = WUI_TK_POINTER_MOTION, .pos = on_track }, 0);
    wui_tk_surface_dispatch(&surface, &motion);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_scrollview_is_shown(&dropdown.scroll));

    wui_tk_vec2i off_track = wui_tk_vec2i_make(view.x + 10, view.y + 10);
    motion.data.pointer.pos = off_track;
    wui_tk_surface_dispatch(&surface, &motion);
    wui_tk_surface_tick(&surface, 1000);
    assert(wui_tk_scrollview_is_shown(&dropdown.scroll));
    wui_tk_surface_tick(&surface, 5000);
    assert(!wui_tk_scrollview_is_shown(&dropdown.scroll));

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
}

static void popup_closes_when_scrolled_out_test(void) {
    const wui_tk_dropdown_item items[] = {
        { "First", "first" },
        { "Second", "second" },
    };
    wui_tk_dropdown *dropdown = NULL;
    wui_tk_scrollview *scroll = NULL;
    wui_tk_node_desc dropdown_node = {
        .kind = WUI_TK_NODE_DROPDOWN,
        .key = WUI_TK_LIT("choice"),
        .bind.dropdown = &dropdown,
        .props.dropdown = { .items = items, .item_count = 2 },
    };
    wui_tk_node_desc scroll_node = {
        .kind = WUI_TK_NODE_SCROLLVIEW,
        .key = WUI_TK_LIT("scroll"),
        .bind.scrollview = &scroll,
        .children = &dropdown_node,
        .child_count = 1,
    };
    wui_tk_node_desc root = {
        .kind = WUI_TK_NODE_COLUMN,
        .key = WUI_TK_LIT("form"),
        .children = &scroll_node,
        .child_count = 1,
    };
    struct wui_tk_view *view = wui_tk_view_mount(&root, NULL);
    assert(view && dropdown && scroll);
    wui_tk_widget_set_fixed_size(wui_tk_scrollview_widget(scroll), wui_tk_vec2i_make(220, 40));
    wui_tk_widget_set_fixed_size(wui_tk_dropdown_widget(dropdown), wui_tk_vec2i_make(200, 90));
    wui_tk_surface surface = {0};
    wui_tk_css_sheet sheet = {0};
    wui_tk_css_init_default(&sheet);
    wui_tk_surface_set_sheet(&surface, &sheet);
    wui_tk_surface_set_root(&surface, wui_tk_view_root(view));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(320, 300));
    assert(wui_tk_dropdown_open(dropdown));

    wui_tk_scrollview_scroll_to(scroll, 90);
    wui_tk_surface_prepare(&surface);
    assert(!wui_tk_dropdown_is_open(dropdown));
    assert(!wui_tk_surface_has_modal(&surface));
    wui_tk_scrollview_scroll_to(scroll, 0);
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_dropdown_open(dropdown));
    lint(&surface, wui_tk_view_root(view));
    wui_tk_view_destroy(view);
    wui_tk_surface_destroy(&surface);
    wui_tk_css_sheet_clear(&sheet);
}

static void edit_open_dropdown_test(void) {
    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(root);
    wui_tk_dropdown *dropdown = wui_tk_dropdown_new(root);
    assert(dropdown);
    assert(wui_tk_dropdown_set_items(dropdown, (wui_tk_dropdown_item[]){
        {.label = "First", .value = "first"},
        {.label = "Second", .value = "second"},
    }, 2) == WUI_TK_OK);
    assert(wui_tk_dropdown_set_value(dropdown, "second") == WUI_TK_OK);
    wui_tk_surface surface = {0};
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(400, 300));
    wui_tk_surface_prepare(&surface);
    assert(wui_tk_dropdown_open(dropdown));
    assert(wui_tk_dropdown_splice(dropdown, 0, 0, &(wui_tk_dropdown_item){.label = "New"}, 1) == WUI_TK_OK);
    assert(wui_tk_dropdown_is_open(dropdown));
    assert(strcmp(wui_tk_dropdown_value(dropdown), "second") == 0);
    wui_tk_widget_set_disabled(root, true);
    assert(!wui_tk_dropdown_is_open(dropdown));
    assert(!wui_tk_dropdown_open(dropdown));
    wui_tk_widget_set_disabled(root, false);
    assert(wui_tk_dropdown_open(dropdown));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(root);
}

int main(void) {
    edit_open_dropdown_test();
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, &ROOT_OPS, NULL);
    wui_tk_dropdown dropdown;
    wui_tk_dropdown_init(&dropdown);
    struct changes changes = {0};
    wui_tk_surface surface = {0};
    wui_tk_dropdown_item items[] = {
        { "Default", "" },
        { "Block", "block" },
        { "Line", "line" },
    };
    assert(wui_tk_dropdown_set_items(&dropdown, items, 3) == WUI_TK_OK);
    wui_tk_widget_set_fixed_size(wui_tk_dropdown_widget(&dropdown), wui_tk_vec2i_make(200, 32));
    wui_tk_widget_set_placement(
        &dropdown.widget, (wui_tk_placement){ .kind = WUI_TK_PLACE_AT });
    wui_tk_widget_set_action_handler(&root, changed, &changes);
    assert(wui_tk_widget_add_child(&root, wui_tk_dropdown_widget(&dropdown)));
    wui_tk_surface_set_root(&surface, &root);
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(480, 360));
    wui_tk_surface_prepare(&surface);
    wui_tk_surface_focus(&surface, wui_tk_button_widget(&dropdown.button));
    key(&surface, WUI_TK_UI_KEY_ENTER);
    assert(wui_tk_dropdown_is_open(&dropdown));
    assert(wui_tk_surface_has_modal(&surface));
    lint(&surface, &root);

    wui_tk_ui_event text = wui_tk_ui_event_text("line", 4, 0);
    assert(wui_tk_surface_dispatch(&surface, &text));
    wui_tk_ui_event repeat = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_ENTER, .action = WUI_TK_UI_KEY_REPEAT }, 0);
    assert(wui_tk_surface_dispatch(&surface, &repeat));
    assert(wui_tk_dropdown_is_open(&dropdown) && changes.count == 0);
    key(&surface, WUI_TK_UI_KEY_ENTER);
    assert(!strcmp(wui_tk_dropdown_value(&dropdown), "line"));
    assert(changes.count == 1 && changes.index == 2);
    assert(changes.source == wui_tk_dropdown_widget(&dropdown) && changes.modifiers == 0);
    assert(!wui_tk_surface_has_modal(&surface));
    assert(wui_tk_surface_focused(&surface) == wui_tk_button_widget(&dropdown.button));

    assert(wui_tk_dropdown_open(&dropdown));
    text = wui_tk_ui_event_text("no match", 8, 0);
    assert(wui_tk_surface_dispatch(&surface, &text));
    key(&surface, WUI_TK_UI_KEY_ENTER);
    assert(wui_tk_dropdown_is_open(&dropdown));
    key(&surface, WUI_TK_UI_KEY_ESCAPE);
    assert(!strcmp(wui_tk_dropdown_value(&dropdown), "line"));
    assert(changes.count == 1);

    assert(wui_tk_dropdown_open(&dropdown));
    text = wui_tk_ui_event_text("block", 5, 0);
    assert(wui_tk_surface_dispatch(&surface, &text));
    wui_tk_ui_event modified = wui_tk_ui_event_key((wui_tk_key_event){
        .key = WUI_TK_UI_KEY_ENTER, .mods = WUI_TK_UI_MOD_SHIFT }, 0);
    assert(wui_tk_surface_dispatch(&surface, &modified));
    assert(changes.count == 2 && changes.index == 1 && changes.modifiers == WUI_TK_UI_MOD_SHIFT);

    assert(wui_tk_dropdown_open(&dropdown));
    wui_tk_ui_event wheel = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = { .x = 470, .y = 350 },
            .button = WUI_TK_POINTER_WHEEL_UP + 2,
        },
        0);
    wui_tk_surface_dispatch(&surface, &wheel);
    assert(wui_tk_dropdown_is_open(&dropdown));
    wui_tk_ui_event outside = wui_tk_ui_event_pointer(
        (wui_tk_pointer_event){
            .kind = WUI_TK_POINTER_PRESS,
            .pos = { .x = 470, .y = 350 },
        },
        0);
    assert(wui_tk_surface_dispatch(&surface, &outside));
    assert(!wui_tk_dropdown_is_open(&dropdown));
    lint(&surface, &root);
    assert(wui_tk_dropdown_open(&dropdown));
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);
    long_list_bar_test();
    long_choice_label_test();
    view_dropdown_outside_scroll_test(WUI_TK_NODE_COLUMN);
    view_dropdown_outside_scroll_test(WUI_TK_NODE_STACK);
    popup_closes_when_scrolled_out_test();
    wui_tk_ui_shutdown();
    puts("PASS: dropdown search, selection, cancel, wheel steps, modal focus, and lint");
    return 0;
}
