#ifndef _POSIX_C_SOURCE
#  define _POSIX_C_SOURCE 200809L
#endif
#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "wui_tk/color.h"
#include "wui_tk/css.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

static const char SHEET_A[] =
    ".tab { background: #111111; color: #222222; }"
    ".tab:hover { background: #333333; }"
    ".tab.active { background: #444444; }"
    ".tab:focus { border-color: #555555; }"
    ".tab-close { color: #666666; }"
    ".menu-item { background: #777777; }"
    ".menu-item:hover { background: #888888; }"
    ".menu-label { color: #999999; }"
    ".menu-separator { height: 2px; }"
    ".label-selection { background: #aaaaaa; }"
    ".label-link { color: #bbbbbb; }"
    ".text-input-text { color: #cccccc; }"
    ".text-input-selection { background: #dddddd; }"
    ".scrollbar { background: #101010; }"
    ".scrollbar-thumb { background: #202020; }"
    ".tab-bar .tab { color: #0a0b0c; }"
    ".panel .menu-item { border-color: #123456; }";

static const char SHEET_B[] =
    ".tab { background: #112211; color: #223322; }"
    ".tab:hover { background: #334433; }"
    ".tab.active { background: #445544; }"
    ".tab:focus { border-color: #556655; }"
    ".tab-close { color: #667766; }"
    ".menu-item { background: #778877; }"
    ".menu-item:hover { background: #889988; }"
    ".menu-label { color: #9a9a9a; }"
    ".menu-separator { height: 3px; }"
    ".label-selection { background: #abbbcc; }"
    ".label-link { color: #bcbcbc; }"
    ".text-input-text { color: #cdcdcd; }"
    ".text-input-selection { background: #dedede; }"
    ".scrollbar { background: #202020; }"
    ".scrollbar-thumb { background: #303030; }"
    ".tab-bar .tab { color: #0d0e0f; }"
    ".panel .menu-item { border-color: #654321; }";

static const unsigned PSEUDOS[] = {
    WUI_TK_CSS_PSEUDO_NONE,
    WUI_TK_CSS_PSEUDO_HOVER,
    WUI_TK_CSS_PSEUDO_FOCUS,
    WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_FOCUS,
    WUI_TK_CSS_PSEUDO_ACTIVE,
    WUI_TK_CSS_PSEUDO_DISABLED,
};

typedef struct part_probe {
    const wui_tk_widget *widget;
    const char *const *names;
    size_t name_count;
} part_probe;

static void expect_parts_match_fresh(const part_probe *probe) {
    for (size_t i = 0u; i < probe->name_count; i++) {
        wui_tk_part_id part = wui_tk_part_intern(probe->names[i]);
        assert(part != 0u);
        for (size_t p = 0u; p < sizeof(PSEUDOS) / sizeof(PSEUDOS[0]); p++) {
            wui_tk_css_style fresh =
                wui_tk_widget_part_style(probe->widget, probe->names[i], PSEUDOS[p]);
            wui_tk_css_style cached =
                wui_tk_widget_part(probe->widget, part, PSEUDOS[p]);
            assert(memcmp(&cached, &fresh, sizeof(fresh)) == 0);
        }
    }
}

static void expect_all_probes_match(const part_probe *probes, size_t count) {
    for (size_t i = 0u; i < count; i++) {
        expect_parts_match_fresh(&probes[i]);
    }
}

static void intern_handles_test(void) {
    wui_tk_part_id tab = wui_tk_part_intern("tab");
    wui_tk_part_id active = wui_tk_part_intern("tab active");
    assert(tab != 0u && active != 0u && tab != active);
    assert(wui_tk_part_intern("tab") == tab);
    assert(wui_tk_part_intern("tab active") == active);
    assert(strcmp(wui_tk_part_name(active), "tab active") == 0);

    assert(wui_tk_part_intern(NULL) == 0u);
    assert(wui_tk_part_intern("") == 0u);
    assert(wui_tk_part_name(0u) == NULL);

    enum { COUNT = 600 };
    static wui_tk_part_id ids[COUNT];
    char name[32];
    for (int i = 0; i < COUNT; i++) {
        snprintf(name, sizeof(name), "stress-part-%d", i);
        ids[i] = wui_tk_part_intern(name);
        assert(ids[i] != 0u);
    }
    for (int i = 0; i < COUNT; i++) {
        snprintf(name, sizeof(name), "stress-part-%d", i);
        assert(wui_tk_part_intern(name) == ids[i]);
        assert(strcmp(wui_tk_part_name(ids[i]), name) == 0);
    }
    assert(wui_tk_part_intern("tab") == tab);
}

static void cache_matches_string_api_test(void) {
    wui_tk_css_sheet sheet_a = {0};
    wui_tk_css_sheet sheet_b = {0};
    assert(wui_tk_css_parse(&sheet_a, wui_tk_cstr(SHEET_A)) == WUI_TK_OK);
    assert(wui_tk_css_parse(&sheet_b, wui_tk_cstr(SHEET_B)) == WUI_TK_OK);

    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet_a);

    wui_tk_box root = {0};
    wui_tk_box tabbar = {0};
    wui_tk_list list = {0};
    wui_tk_label label = {0};
    wui_tk_input input = {0};
    wui_tk_scrollview scrollview = {0};
    wui_tk_box_init(&root);
    wui_tk_widget_set_style_identity(&root.widget, "panel", NULL, "panel");
    wui_tk_box_init(&tabbar);
    wui_tk_widget_set_style_identity(&tabbar.widget, "tab-bar", NULL, "tab-bar");
    wui_tk_list_init(&list);
    wui_tk_label_init(&label);
    wui_tk_input_init(&input);
    wui_tk_scrollview_init(&scrollview);
    assert(wui_tk_widget_add_child(&root.widget, &tabbar.widget));
    assert(wui_tk_widget_add_child(&root.widget, &list.widget));
    assert(wui_tk_widget_add_child(&root.widget, &label.widget));
    assert(wui_tk_widget_add_child(&root.widget, &input.widget));
    assert(wui_tk_widget_add_child(&root.widget, &scrollview.widget));
    assert(wui_tk_surface_set_root(&surface, &root.widget));

    static const char *const TAB_PARTS[] = { "tab", "tab active", "tab-close" };
    static const char *const MENU_PARTS[] = {
        "menu-item", "menu-label", "menu-separator",
    };
    static const char *const LABEL_PARTS[] = { "label-selection", "label-link" };
    static const char *const INPUT_PARTS[] = {
        "text-input-text", "text-input-selection",
    };
    static const char *const SCROLL_PARTS[] = { "scrollbar", "scrollbar-thumb" };
    const part_probe probes[] = {
        { &tabbar.widget, TAB_PARTS, sizeof(TAB_PARTS) / sizeof(TAB_PARTS[0]) },
        { &list.widget, MENU_PARTS, sizeof(MENU_PARTS) / sizeof(MENU_PARTS[0]) },
        { &label.widget, LABEL_PARTS, sizeof(LABEL_PARTS) / sizeof(LABEL_PARTS[0]) },
        { &input.widget, INPUT_PARTS, sizeof(INPUT_PARTS) / sizeof(INPUT_PARTS[0]) },
        { &scrollview.widget, SCROLL_PARTS, sizeof(SCROLL_PARTS) / sizeof(SCROLL_PARTS[0]) },
    };
    const size_t probe_count = sizeof(probes) / sizeof(probes[0]);

    wui_tk_css_style active =
        wui_tk_widget_part(&tabbar.widget, wui_tk_part_intern("tab active"), 0u);
    assert((active.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(active.bg_color) == 0xFF444444u);
    wui_tk_css_style tab_text =
        wui_tk_widget_part(&tabbar.widget, wui_tk_part_intern("tab"), 0u);
    assert((tab_text.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(tab_text.text_color) == 0xFF0A0B0Cu);
    expect_all_probes_match(probes, probe_count);

    wui_tk_part_id menu_item = wui_tk_part_intern("menu-item");
    wui_tk_css_style item = wui_tk_widget_part(&list.widget, menu_item, 0u);
    expect_all_probes_match(probes, probe_count);
    assert((item.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) &&
           wui_tk_color_to_argb32(item.border_color) == 0xFF123456u);

    wui_tk_css_style item_before_sheet_b = item;
    wui_tk_surface_set_sheet(&surface, &sheet_b);
    expect_all_probes_match(probes, probe_count);
    assert(wui_tk_color_to_argb32(item_before_sheet_b.border_color) == 0xFF123456u);
    active = wui_tk_widget_part(&tabbar.widget, wui_tk_part_intern("tab active"), 0u);
    assert(wui_tk_color_to_argb32(active.bg_color) == 0xFF445544u);
    item = wui_tk_widget_part(&list.widget, menu_item, 0u);
    assert(wui_tk_color_to_argb32(item.border_color) == 0xFF654321u);
    tab_text = wui_tk_widget_part(&tabbar.widget, wui_tk_part_intern("tab"), 0u);
    assert(wui_tk_color_to_argb32(tab_text.text_color) == 0xFF0D0E0Fu);

    wui_tk_widget_set_style_identity(&root.widget, "other", NULL, "box");
    expect_all_probes_match(probes, probe_count);
    item = wui_tk_widget_part(&list.widget, menu_item, 0u);
    assert(!(item.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR));
    wui_tk_widget_set_style_identity(&root.widget, "panel", NULL, "panel");
    expect_all_probes_match(probes, probe_count);
    item = wui_tk_widget_part(&list.widget, menu_item, 0u);
    assert((item.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) &&
           wui_tk_color_to_argb32(item.border_color) == 0xFF654321u);

    wui_tk_widget_set_style_identity(&tabbar.widget, "tab-bar-x", NULL, "tab-bar");
    expect_all_probes_match(probes, probe_count);
    tab_text = wui_tk_widget_part(&tabbar.widget, wui_tk_part_intern("tab"), 0u);
    assert(wui_tk_color_to_argb32(tab_text.text_color) == 0xFF223322u);
    wui_tk_widget_set_style_identity(&tabbar.widget, "tab-bar", NULL, "tab-bar");
    tab_text = wui_tk_widget_part(&tabbar.widget, wui_tk_part_intern("tab"), 0u);
    assert(wui_tk_color_to_argb32(tab_text.text_color) == 0xFF0D0E0Fu);
    expect_all_probes_match(probes, probe_count);

    assert(wui_tk_widget_remove_child(&root.widget, &list.widget));
    expect_parts_match_fresh(&probes[1]);
    assert(wui_tk_widget_add_child(&root.widget, &list.widget));
    expect_all_probes_match(probes, probe_count);

    wui_tk_css_style no_class = wui_tk_widget_part_style(&list.widget, NULL, 0u);
    wui_tk_css_style zero_handle = wui_tk_widget_part(&list.widget, 0u, 0u);
    assert(memcmp(&zero_handle, &no_class, sizeof(no_class)) == 0);
    wui_tk_css_style null_widget = wui_tk_widget_part(NULL, menu_item, 0u);
    wui_tk_css_style empty = {0};
    assert(memcmp(&null_widget, &empty, sizeof(empty)) == 0);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_css_sheet_clear(&sheet_a);
    wui_tk_css_sheet_clear(&sheet_b);
}

static void expect_abort(void (*fn)(void)) {
    fflush(NULL);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        fn();
        _exit(0);
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

static void name_unknown_handle(void) {
    (void)wui_tk_part_name((wui_tk_part_id)UINT32_MAX);
}

static void part_unknown_handle(void) {
    wui_tk_box box = {0};
    wui_tk_box_init(&box);
    (void)wui_tk_widget_part(&box.widget, (wui_tk_part_id)UINT32_MAX, 0u);
}

static void unknown_handles_abort_test(void) {
    expect_abort(name_unknown_handle);
    expect_abort(part_unknown_handle);
}

static void fill_part_caches(const wui_tk_css_sheet *sheet) {
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, sheet);

    wui_tk_box root = {0};
    wui_tk_list list = {0};
    wui_tk_label label = {0};
    wui_tk_input input = {0};
    wui_tk_scrollview scrollview = {0};
    wui_tk_tab_preview preview = {0};
    wui_tk_box_init(&root);
    wui_tk_list_init(&list);
    wui_tk_label_init(&label);
    wui_tk_input_init(&input);
    wui_tk_scrollview_init(&scrollview);
    wui_tk_tab_preview_init(&preview);
    assert(wui_tk_widget_add_child(&root.widget, &list.widget));
    assert(wui_tk_widget_add_child(&root.widget, &label.widget));
    assert(wui_tk_widget_add_child(&root.widget, &input.widget));
    assert(wui_tk_widget_add_child(&root.widget, &scrollview.widget));
    assert(wui_tk_widget_add_child(&root.widget, &preview.widget));
    assert(wui_tk_surface_set_root(&surface, &root.widget));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 40));
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_scene_destroy(&scene);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_widget_destroy(&list.widget);
    wui_tk_widget_destroy(&label.widget);
    wui_tk_widget_destroy(&input.widget);
    wui_tk_widget_destroy(&scrollview.widget);
    wui_tk_widget_destroy(&preview.widget);
}

static void shutdown_rebuild_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, wui_tk_cstr(SHEET_A)) == WUI_TK_OK);
    fill_part_caches(&sheet);

    wui_tk_ui_shutdown();

    wui_tk_css_sheet input_sheet = {0};
    assert(wui_tk_css_parse(&input_sheet, WUI_TK_LIT(
        ".text-input-text { color: #cccccc; }"
        ".text-input-text { background: #000000; }")) == WUI_TK_OK);
    wui_tk_surface surface = {0};
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &input_sheet);
    wui_tk_box root = {0};
    wui_tk_input input = {0};
    wui_tk_box_init(&root);
    wui_tk_widget_set_style_identity(&root.widget, "panel", NULL, "panel");
    wui_tk_input_init(&input);
    assert(wui_tk_input_set_text(&input, "after shutdown") == WUI_TK_OK);
    assert(wui_tk_widget_add_child(&root.widget, &input.widget));
    assert(wui_tk_surface_set_root(&surface, &root.widget));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(200, 40));

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) == WUI_TK_OK);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    bool text_drawn = false;
    for (uint32_t i = 0u; i < scene.op_count; i++) {
        if (scene.ops[i].kind == WUI_TK_OP_GRID_TEXT &&
            wui_tk_color_to_argb32(scene.ops[i].color0) == 0xFFCCCCCCu) {
            text_drawn = true;
        }
    }
    assert(text_drawn);
    wui_tk_scene_destroy(&scene);

    static const char *const INPUT_PARTS[] = {
        "text-input-text", "text-input-selection",
    };
    const part_probe input_probe = {
        &input.widget, INPUT_PARTS, sizeof(INPUT_PARTS) / sizeof(INPUT_PARTS[0]),
    };
    expect_parts_match_fresh(&input_probe);

    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root.widget);
    wui_tk_widget_destroy(&input.widget);
    wui_tk_css_sheet_clear(&input_sheet);
    wui_tk_css_sheet_clear(&sheet);
}

int main(void) {
    intern_handles_test();
    cache_matches_string_api_test();
    unknown_handles_abort_test();
    shutdown_rebuild_test();
    wui_tk_ui_shutdown();
    return 0;
}
