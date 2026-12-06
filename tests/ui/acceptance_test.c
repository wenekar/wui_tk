#include "../../src/ui/widgets_internal.h"

#include "wui_tk/css.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define N_LABELS 5

typedef struct acceptance_screen {
    wui_tk_box root;
    wui_tk_input input;
    wui_tk_box buttons;
    wui_tk_button ok;
    wui_tk_button cancel;
    wui_tk_scrollview scroll;
    wui_tk_box content;
    wui_tk_label labels[N_LABELS];
    wui_tk_button more;
    wui_tk_css_sheet sheet;
    int ok_clicks;
    int cancel_clicks;
    int more_clicks;
} acceptance_screen;

static bool on_action(
    wui_tk_widget *source,
    const wui_tk_action *action,
    void *ud) {
    acceptance_screen *s = (acceptance_screen *)ud;
    if (action->kind != WUI_TK_ACTION_ACTIVATE) {
        return false;
    }
    if (source == WUI_TK_WIDGET(&s->ok)) {
        s->ok_clicks++;
    } else if (source == WUI_TK_WIDGET(&s->cancel)) {
        s->cancel_clicks++;
    } else if (source == WUI_TK_WIDGET(&s->more)) {
        s->more_clicks++;
    }
    return false;
}

static void screen_init(acceptance_screen *s, wui_tk_surface *surface) {
    memset(s, 0, sizeof(*s));
    wui_tk_scrollview_init(&s->scroll);
    wui_tk_input_init(&s->input);

    wui_tk_box_set_direction(&s->root, WUI_TK_BOX_COLUMN);
    wui_tk_widget_set_style_identity(WUI_TK_WIDGET(&s->root), "acceptance-root", NULL, "box");
    wui_tk_box_set_direction(&s->buttons, WUI_TK_BOX_ROW);
    wui_tk_widget_set_style_identity(WUI_TK_WIDGET(&s->buttons), "acceptance-buttons", NULL, "box");
    wui_tk_button_set_text(&s->ok, "OK");
    wui_tk_button_set_text(&s->cancel, "Cancel");
    wui_tk_widget *button_children[] = {
        WUI_TK_WIDGET(&s->ok),
        WUI_TK_WIDGET(&s->cancel),
    };
    assert(wui_tk_widget_add_children(WUI_TK_WIDGET(&s->buttons), button_children, 2u));

    wui_tk_box_set_direction(&s->content, WUI_TK_BOX_COLUMN);
    wui_tk_widget *content_children[N_LABELS + 1];
    for (int i = 0; i < N_LABELS; i++) {
        char text[32];
        snprintf(text, sizeof(text), "Row %d", i + 1);
        wui_tk_label_set_text(&s->labels[i], text);
        content_children[i] = WUI_TK_WIDGET(&s->labels[i]);
    }
    wui_tk_button_set_text(&s->more, "Load more");
    content_children[N_LABELS] = WUI_TK_WIDGET(&s->more);
    assert(wui_tk_widget_add_children(
        WUI_TK_WIDGET(&s->content), content_children, N_LABELS + 1));

    wui_tk_widget_set_style_identity(
        wui_tk_scrollview_widget(&s->scroll), "acceptance-scroll", NULL, NULL);
    assert(wui_tk_widget_add_child(
        wui_tk_scrollview_widget(&s->scroll), WUI_TK_WIDGET(&s->content)));

    wui_tk_widget *root_children[] = {
        wui_tk_input_widget(&s->input),
        WUI_TK_WIDGET(&s->buttons),
        WUI_TK_WIDGET(&s->scroll),
    };
    assert(wui_tk_widget_add_children(WUI_TK_WIDGET(&s->root), root_children, 3u));

    wui_tk_surface_init(surface, NULL, NULL);
    wui_tk_widget_set_action_handler(WUI_TK_WIDGET(&s->root), on_action, s);
    assert(wui_tk_surface_set_root(surface, WUI_TK_WIDGET(&s->root)));
    wui_tk_css_init_default(&s->sheet);
    assert(wui_tk_css_parse(&s->sheet, WUI_TK_LIT(
        ".acceptance-scroll { height: grow; min-height: 1px; }"
        ".acceptance-root { gap: 2px; }"
        ".acceptance-buttons { gap: 4px; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(surface, &s->sheet);
    wui_tk_surface_set_scale(surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_surface_resize(surface, wui_tk_vec2i_make(120, 80));
}

static void screen_destroy(acceptance_screen *s, wui_tk_surface *surface) {
    wui_tk_surface_destroy(surface);
    wui_tk_widget_destroy(WUI_TK_WIDGET(&s->root));
    wui_tk_css_sheet_clear(&s->sheet);
}

static void dispatch_key(
    wui_tk_surface *surface,
    wui_tk_ui_key key,
    uint32_t text) {
    wui_tk_ui_event ev = wui_tk_ui_event_key((wui_tk_key_event){
        .key = (uint32_t)key, .text = text,
    }, 0u);
    wui_tk_surface_dispatch(surface, &ev);
}

static void click_at(wui_tk_surface *surface, wui_tk_vec2i pos) {
    wui_tk_ui_event press = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_PRESS, .pos = pos, .button = 0u,
    }, 0u);
    wui_tk_ui_event release = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_RELEASE, .pos = pos, .button = 0u,
    }, 1u);
    wui_tk_surface_dispatch(surface, &press);
    wui_tk_surface_dispatch(surface, &release);
}

static wui_tk_vec2i center(const wui_tk_widget *w) {
    return wui_tk_vec2i_make(
        w->bounds.x + w->bounds.width / 2,
        w->bounds.y + w->bounds.height / 2);
}

static void test_focus_and_typing(void) {
    acceptance_screen s;
    wui_tk_surface surface;
    wui_tk_scene scene = {0};
    screen_init(&s, &surface);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    assert(wui_tk_surface_focus_next(&surface));
    assert(wui_tk_surface_focused(&surface) == WUI_TK_WIDGET(&s.input));

    dispatch_key(&surface, WUI_TK_UI_KEY_CHAR, 'h');
    dispatch_key(&surface, WUI_TK_UI_KEY_CHAR, 'i');
    assert(strcmp(wui_tk_input_text(&s.input), "hi") == 0);
    assert(wui_tk_input_caret(&s.input) == 2u);

    assert(wui_tk_surface_focus_next(&surface));
    assert(wui_tk_surface_focused(&surface) == WUI_TK_WIDGET(&s.ok));
    dispatch_key(&surface, WUI_TK_UI_KEY_ENTER, 0u);
    assert(s.ok_clicks == 1);

    assert(wui_tk_surface_focus_next(&surface));
    assert(wui_tk_surface_focused(&surface) == WUI_TK_WIDGET(&s.cancel));
    dispatch_key(&surface, WUI_TK_UI_KEY_CHAR, ' ');
    assert(s.cancel_clicks == 1);

    assert(wui_tk_surface_focus_next(&surface));
    assert(wui_tk_surface_focused(&surface) == WUI_TK_WIDGET(&s.more));
    dispatch_key(&surface, WUI_TK_UI_KEY_ENTER, 0u);
    assert(s.more_clicks == 1);

    assert(wui_tk_surface_focus_next(&surface));
    assert(wui_tk_surface_focused(&surface) == WUI_TK_WIDGET(&s.input));
    dispatch_key(&surface, WUI_TK_UI_KEY_CHAR, '!');
    assert(strcmp(wui_tk_input_text(&s.input), "hi!") == 0);

    screen_destroy(&s, &surface);
    wui_tk_scene_destroy(&scene);
}

static void test_click_after_scroll(void) {
    acceptance_screen s;
    wui_tk_surface surface;
    wui_tk_scene scene = {0};
    screen_init(&s, &surface);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    assert(wui_tk_scrollview_content_height(&s.scroll) >
           wui_tk_scrollview_viewport_height(&s.scroll));

    wui_tk_vec2i hidden = center(WUI_TK_WIDGET(&s.more));
    assert(!wui_tk_rect2i_contains(WUI_TK_WIDGET(&s.scroll)->bounds, hidden));
    click_at(&surface, hidden);
    assert(s.more_clicks == 0);

    wui_tk_vec2i inside = wui_tk_vec2i_make(
        WUI_TK_WIDGET(&s.scroll)->bounds.x + 2,
        WUI_TK_WIDGET(&s.scroll)->bounds.y + 2);
    wui_tk_ui_event wheel = wui_tk_ui_event_pointer((wui_tk_pointer_event){
        .kind = WUI_TK_POINTER_SCROLL, .pos = inside, .scroll_lines = -1.0f,
    }, 0u);
    assert(wui_tk_surface_dispatch(&surface, &wheel));
    assert(wui_tk_scrollview_offset(&s.scroll) > 0);
    wheel.data.pointer.pos = wui_tk_vec2i_make(0, 0);
    int32_t offset = wui_tk_scrollview_offset(&s.scroll);
    wui_tk_surface_dispatch(&surface, &wheel);
    assert(wui_tk_scrollview_offset(&s.scroll) == offset);

    int32_t content_top = WUI_TK_WIDGET(&s.more)->bounds.y -
                          WUI_TK_WIDGET(&s.scroll)->bounds.y +
                          wui_tk_scrollview_offset(&s.scroll);
    wui_tk_scrollview_scroll_to(&s.scroll, content_top);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_vec2i shown = center(WUI_TK_WIDGET(&s.more));
    assert(wui_tk_rect2i_contains(WUI_TK_WIDGET(&s.scroll)->bounds, shown));
    click_at(&surface, shown);
    assert(s.more_clicks == 1);

    screen_destroy(&s, &surface);
    wui_tk_scene_destroy(&scene);
}

static void test_resize(void) {
    acceptance_screen s;
    wui_tk_surface surface;
    wui_tk_scene scene = {0};
    screen_init(&s, &surface);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    wui_tk_scrollview_scroll_to(&s.scroll, wui_tk_scrollview_content_height(&s.scroll));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    int32_t offset_before = wui_tk_scrollview_offset(&s.scroll);
    assert(offset_before > 0);

    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(60, 40));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(WUI_TK_WIDGET(&s.root)->bounds.width == 60);
    assert(WUI_TK_WIDGET(&s.root)->bounds.height == 40);
    assert(WUI_TK_WIDGET(&s.scroll)->bounds.height < 40);

    assert(wui_tk_surface_focus_next(&surface));
    dispatch_key(&surface, WUI_TK_UI_KEY_CHAR, 'x');
    assert(strcmp(wui_tk_input_text(&s.input), "x") == 0);

    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(120, 300));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(wui_tk_scrollview_offset(&s.scroll) == 0);
    assert(wui_tk_scrollview_content_height(&s.scroll) <=
           wui_tk_scrollview_viewport_height(&s.scroll));

    screen_destroy(&s, &surface);
    wui_tk_scene_destroy(&scene);
}

static void test_theme_change(void) {
    acceptance_screen s;
    wui_tk_surface surface;
    wui_tk_scene scene = {0};
    screen_init(&s, &surface);
    wui_tk_widget_set_style_identity(WUI_TK_WIDGET(&s.ok), "ok-button", NULL, NULL);

    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".ok-button { padding: 2px; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    int32_t w_before = WUI_TK_WIDGET(&s.ok)->bounds.width;

    wui_tk_css_sheet_clear(&sheet);
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".ok-button { padding: 12px; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(WUI_TK_WIDGET(&s.ok)->bounds.width > w_before);

    screen_destroy(&s, &surface);
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_remove_focused_control(void) {
    acceptance_screen s;
    wui_tk_surface surface;
    wui_tk_scene scene = {0};
    screen_init(&s, &surface);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    wui_tk_surface_focus(&surface, WUI_TK_WIDGET(&s.ok));
    assert(wui_tk_surface_focused(&surface) == WUI_TK_WIDGET(&s.ok));

    assert(wui_tk_widget_remove_child(WUI_TK_WIDGET(&s.buttons), WUI_TK_WIDGET(&s.ok)));
    assert(wui_tk_surface_focused(&surface) == NULL);
    assert(wui_tk_widget_surface(WUI_TK_WIDGET(&s.ok)) == NULL);

    dispatch_key(&surface, WUI_TK_UI_KEY_ENTER, 0u);
    assert(s.ok_clicks == 0);
    assert(wui_tk_surface_focus_next(&surface));
    assert(wui_tk_surface_focused(&surface) == WUI_TK_WIDGET(&s.input));
    assert(wui_tk_surface_focus_next(&surface));
    assert(wui_tk_surface_focused(&surface) == WUI_TK_WIDGET(&s.cancel));

    assert(wui_tk_widget_add_child(WUI_TK_WIDGET(&s.buttons), WUI_TK_WIDGET(&s.ok)));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    screen_destroy(&s, &surface);
    wui_tk_scene_destroy(&scene);
}

static void test_click_moves_keyboard_focus(void) {
    acceptance_screen s;
    wui_tk_surface surface;
    wui_tk_scene scene = {0};
    screen_init(&s, &surface);
    wui_tk_input second = {0};
    wui_tk_input_init(&second);
    assert(wui_tk_widget_add_child(WUI_TK_WIDGET(&s.root), WUI_TK_WIDGET(&second)));
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){0});
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(300, 400));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    click_at(&surface, center(WUI_TK_WIDGET(&s.input)));
    dispatch_key(&surface, WUI_TK_UI_KEY_CHAR, 'a');
    click_at(&surface, center(WUI_TK_WIDGET(&second)));
    dispatch_key(&surface, WUI_TK_UI_KEY_CHAR, 'b');
    assert(strcmp(wui_tk_input_text(&s.input), "a") == 0);
    assert(strcmp(wui_tk_input_text(&second), "b") == 0);
    click_at(&surface, center(WUI_TK_WIDGET(&s.ok)));
    dispatch_key(&surface, WUI_TK_UI_KEY_ENTER, 0u);
    assert(s.ok_clicks == 2);
    assert(wui_tk_surface_focused(&surface) == WUI_TK_WIDGET(&s.ok));
    screen_destroy(&s, &surface);
    wui_tk_scene_destroy(&scene);
}

static bool scene_has_color(const wui_tk_scene *scene, uint32_t color) {
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        if (wui_tk_color_to_argb32(scene->ops[i].color0) == color) {
            return true;
        }
    }
    return false;
}

static void test_input_surface_theme_and_scale(void) {
    wui_tk_box box = {0};
    wui_tk_input input = {0};
    wui_tk_surface surface = {0};
    wui_tk_scene scene = {0};
    wui_tk_css_sheet sheet = {0};
    wui_tk_input_init(&input);
    wui_tk_box_init(&box);
    wui_tk_box_set_direction(&box, WUI_TK_BOX_COLUMN);
    assert(wui_tk_widget_add_child(WUI_TK_WIDGET(&box), WUI_TK_WIDGET(&input)));
    wui_tk_input_set_text(&input, "hello");
    wui_tk_surface_init(&surface, NULL, NULL);
    assert(wui_tk_surface_set_root(&surface, WUI_TK_WIDGET(&box)));
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(800, 600));
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    int32_t original_height = WUI_TK_WIDGET(&input)->bounds.height;
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".text-input { background: #ff0000; padding: 12px; }"
        ".text-input-text { color: #00ff00; }")) == WUI_TK_OK);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(scene_has_color(&scene, 0xFFFF0000u));
    assert(scene_has_color(&scene, 0xFF00FF00u));
    assert(WUI_TK_WIDGET(&input)->bounds.height > original_height);
    int32_t themed_height = WUI_TK_WIDGET(&input)->bounds.height;
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 2.0f, .cell_w = 16.0f, .cell_h = 32.0f,
    });
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(WUI_TK_WIDGET(&input)->bounds.height == 2 * themed_height);
    bool scaled_text = false;
    for (uint32_t i = 0u; i < scene.op_count; i++) {
        if (scene.ops[i].kind == WUI_TK_OP_GRID_TEXT) {
            scaled_text |= scene.ops[i].grid_text.advance == 16 &&
                           scene.ops[i].grid_text.cell_h == 32;
        }
    }
    assert(scaled_text);
    wui_tk_surface_set_sheet(&surface, NULL);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    assert(!scene_has_color(&scene, 0xFFFF0000u));
    assert(WUI_TK_WIDGET(&input)->bounds.height == 2 * original_height);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(WUI_TK_WIDGET(&box));
    wui_tk_scene_destroy(&scene);
    wui_tk_css_sheet_clear(&sheet);
}

int main(void) {
    test_click_moves_keyboard_focus();
    test_input_surface_theme_and_scale();
    test_focus_and_typing();
    test_click_after_scroll();
    test_resize();
    test_theme_change();
    test_remove_focused_control();
    wui_tk_ui_shutdown();
    return 0;
}
