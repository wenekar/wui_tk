#include "../../src/ui/widgets_internal.h"

#include <assert.h>
#include <string.h>

#include "wui_tk/css.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

static void panel_init(wui_tk_box *panel) {
    wui_tk_box_init(panel);
    wui_tk_widget_set_style_identity(&panel->widget, "panel", NULL, "panel");
}

static void style_resolution_and_inheritance_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".panel { color: #112233; opacity: 0.5; }"
        ".button:hover { color: #abcdef; }")) == WUI_TK_OK);

    wui_tk_style_context context = {0};
    wui_tk_style_context_init(&context);
    wui_tk_style_context_set_sheet(&context, &sheet);

    wui_tk_box panel = {0};
    wui_tk_button button = {0};
    panel_init(&panel);
    wui_tk_button_init(&button);
    assert(wui_tk_widget_add_child(wui_tk_box_widget(&panel), &button.widget));
    wui_tk_widget_set_style_pseudo(&button.widget, WUI_TK_CSS_PSEUDO_HOVER);

    wui_tk_style_context_apply(&context, wui_tk_box_widget(&panel));
    const wui_tk_css_style *parent = wui_tk_widget_resolved_style(wui_tk_box_widget(&panel));
    const wui_tk_css_style *child = wui_tk_widget_resolved_style(&button.widget);
    assert(parent && child);
    assert((parent->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(parent->text_color) == 0xFF112233u);
    assert((child->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(child->text_color) == 0xFFABCDEFu);
    assert(child->opacity > 0.49f && child->opacity < 0.51f);
    assert(wui_tk_widget_is_style_current(&button.widget));

    wui_tk_widget_destroy(wui_tk_box_widget(&panel));
    wui_tk_style_context_destroy(&context);
    wui_tk_css_sheet_clear(&sheet);
}

static void set_sheet_rebuilds_same_pointer_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".panel { background: #112233; }")) == WUI_TK_OK);

    wui_tk_style_context context = {0};
    wui_tk_style_context_init(&context);
    wui_tk_style_context_set_sheet(&context, &sheet);

    wui_tk_box panel = {0};
    panel_init(&panel);
    wui_tk_style_context_apply(&context, wui_tk_box_widget(&panel));
    const wui_tk_css_style *style = wui_tk_widget_resolved_style(wui_tk_box_widget(&panel));
    assert(style && (style->has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(style->bg_color) == 0xFF112233u);

    wui_tk_css_sheet_clear(&sheet);
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".panel { background: #445566; }")) == WUI_TK_OK);
    wui_tk_style_context_set_sheet(&context, &sheet);
    wui_tk_style_context_apply(&context, wui_tk_box_widget(&panel));
    style = wui_tk_widget_resolved_style(wui_tk_box_widget(&panel));
    assert((style->has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(style->bg_color) == 0xFF445566u);

    wui_tk_widget_destroy(wui_tk_box_widget(&panel));
    wui_tk_style_context_destroy(&context);
    wui_tk_css_sheet_clear(&sheet);
}

static void scale_feeds_widget_resolution_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".fixed { width: 10px; height: 5px; }")) == WUI_TK_OK);

    wui_tk_style_context context = {0};
    wui_tk_style_context_init(&context);
    wui_tk_style_context_set_sheet(&context, &sheet);
    wui_tk_style_context_set_scale(&context, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });

    wui_tk_widget widget = {0};
    wui_tk_widget_init(&widget, NULL, NULL);
    wui_tk_widget_set_style_identity(&widget, "fixed", NULL, NULL);
    wui_tk_style_context_apply(&context, &widget);
    assert(widget.style_scale.dpi_scale == 1.0f);
    wui_tk_vec2i size = wui_tk_widget_measure(&widget, wui_tk_constraints_unbounded());
    assert(size.x == 10 && size.y == 5);

    wui_tk_style_context_set_scale(&context, (wui_tk_css_scale_ctx){
        .dpi_scale = 2.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });
    wui_tk_style_context_apply(&context, &widget);
    assert(widget.style_scale.dpi_scale == 2.0f);
    size = wui_tk_widget_measure(&widget, wui_tk_constraints_unbounded());
    assert(size.x == 20 && size.y == 10);

    wui_tk_widget child = {0};
    wui_tk_widget_init(&child, NULL, NULL);
    wui_tk_widget_set_style_identity(&child, "fixed", NULL, NULL);
    assert(wui_tk_widget_add_child(&widget, &child));
    wui_tk_style_context_apply(&context, &widget);
    assert(wui_tk_widget_is_style_current(&child) && child.style_scale.dpi_scale == 2.0f);
    size = wui_tk_widget_measure(&child, wui_tk_constraints_unbounded());
    assert(size.x == 20 && size.y == 10);

    wui_tk_widget_destroy(&widget);
    wui_tk_style_context_destroy(&context);
    wui_tk_css_sheet_clear(&sheet);
}

static void update_scale(wui_tk_widget *widget) {
    float *scale = widget->userdata;
    *scale = widget->style_scale.dpi_scale;
}

static void independent_scales_test(void) {
    wui_tk_style_context a, b;
    wui_tk_style_context_init(&a);
    wui_tk_style_context_init(&b);
    wui_tk_style_context_set_scale(&a, (wui_tk_css_scale_ctx){ .dpi_scale = 1.5f });
    wui_tk_style_context_set_scale(&b, (wui_tk_css_scale_ctx){ .dpi_scale = 2.0f });
    static const wui_tk_widget_ops ops = { .style_changed = update_scale };
    wui_tk_widget widget;
    float scale = 0;
    wui_tk_widget_init(&widget, &ops, &scale);
    wui_tk_style_context_apply(&a, &widget);
    assert(scale == 1.5f);
    wui_tk_style_context_apply(&b, &widget);
    assert(scale == 2.0f);
    wui_tk_widget_destroy(&widget);
    wui_tk_style_context_destroy(&a);
    wui_tk_style_context_destroy(&b);
}

static void generic_style_sizing_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".wide { width: 10ch; }"
        ".tall { height: 40px; }"
        ".floor { min-width: 50px; }"
        ".half { width: 50%; }")) == WUI_TK_OK);

    wui_tk_style_context context = {0};
    wui_tk_style_context_init(&context);
    wui_tk_style_context_set_sheet(&context, &sheet);
    wui_tk_style_context_set_scale(&context, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f,
    });

    wui_tk_label label = {0};
    wui_tk_label_init(&label);
    wui_tk_label_set_text(&label, "ab");

    wui_tk_widget_set_style_identity(&label.widget, "wide", NULL, "label");
    wui_tk_style_context_apply(&context, &label.widget);
    wui_tk_vec2i size = wui_tk_widget_measure(&label.widget, wui_tk_constraints_unbounded());
    assert(size.x == 80 && size.y == 16);

    wui_tk_widget_set_style_identity(&label.widget, "tall", NULL, "label");
    wui_tk_style_context_apply(&context, &label.widget);
    size = wui_tk_widget_measure(&label.widget, wui_tk_constraints_unbounded());
    assert(size.x == 16 && size.y == 40);

    wui_tk_widget_set_style_identity(&label.widget, "floor", NULL, "label");
    wui_tk_style_context_apply(&context, &label.widget);
    size = wui_tk_widget_measure(&label.widget, wui_tk_constraints_unbounded());
    assert(size.x == 50 && size.y == 16);

    wui_tk_widget_set_style_identity(&label.widget, "half", NULL, "label");
    wui_tk_style_context_apply(&context, &label.widget);
    size = wui_tk_widget_measure(&label.widget, (wui_tk_constraints){
        .min = { .x = 0, .y = 0 }, .max = { .x = 200, .y = 100 },
    });
    assert(size.x == 100 && size.y == 16);

    wui_tk_widget_destroy(&label.widget);
    wui_tk_style_context_destroy(&context);
    wui_tk_css_sheet_clear(&sheet);
}

static void host_sheet_with_defaults_is_not_duplicated_test(void) {
    wui_tk_css_sheet host = {0};
    wui_tk_css_init_default(&host);
    assert(wui_tk_css_parse(&host, WUI_TK_LIT(".panel { background: #112233; }")) == WUI_TK_OK);

    wui_tk_style_context context = {0};
    wui_tk_style_context_init(&context);
    wui_tk_style_context_set_sheet(&context, &host);

    const wui_tk_css_sheet *sheet = wui_tk_style_context_sheet(&context);
    assert(wui_tk_css_sheet_rule_count(sheet) ==
           wui_tk_css_sheet_rule_count(wui_tk_css_default_sheet()) + 1u);

    wui_tk_css_style menu = wui_tk_style_context_style(&context, "context-menu", 0u);
    assert((menu.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(menu.bg_color) == 0xFF1E1E2Eu);
    wui_tk_css_style panel = wui_tk_style_context_style(&context, "panel", 0u);
    assert((panel.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(panel.bg_color) == 0xFF112233u);

    wui_tk_style_context_destroy(&context);
    wui_tk_css_sheet_clear(&host);
}

static void plain_host_sheet_gets_defaults_test(void) {
    wui_tk_css_sheet host = {0};
    assert(wui_tk_css_parse(&host, WUI_TK_LIT(".panel { background: #112233; }")) == WUI_TK_OK);

    wui_tk_style_context context = {0};
    wui_tk_style_context_init(&context);
    wui_tk_style_context_set_sheet(&context, &host);

    const wui_tk_css_sheet *sheet = wui_tk_style_context_sheet(&context);
    assert(wui_tk_css_sheet_rule_count(sheet) ==
           wui_tk_css_sheet_rule_count(wui_tk_css_default_sheet()) +
           wui_tk_css_sheet_rule_count(&host));

    wui_tk_css_style menu = wui_tk_style_context_style(&context, "context-menu", 0u);
    assert((menu.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(menu.bg_color) == 0xFF1E1E2Eu);
    wui_tk_css_style panel = wui_tk_style_context_style(&context, "panel", 0u);
    assert((panel.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(panel.bg_color) == 0xFF112233u);

    wui_tk_style_context_destroy(&context);
    wui_tk_css_sheet_clear(&host);
}

static void overlay_sheet_layers_over_promoted_host_test(void) {
    wui_tk_css_sheet host = {0};
    wui_tk_css_init_default(&host);
    assert(wui_tk_css_parse(&host, WUI_TK_LIT(
        ":root { --panel-bg: #112233; }"
        ".panel { background: var(--panel-bg); }")) == WUI_TK_OK);

    wui_tk_css_sheet overlay = {0};
    assert(wui_tk_css_parse_deferred(&overlay, WUI_TK_LIT(
        ":root { --surface: #121314; --panel-bg: #445566; }"
        ".badge { background: var(--panel-bg); color: var(--accent); }"),
        NULL, NULL) == WUI_TK_OK);

    wui_tk_style_context context = {0};
    wui_tk_style_context_init(&context);
    wui_tk_style_context_set_sheet(&context, &host);
    wui_tk_style_context_set_overlay_sheet(&context, &overlay);

    wui_tk_css_style menu = wui_tk_style_context_style(&context, "context-menu", 0u);
    assert((menu.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(menu.bg_color) == 0xFF121314u);
    wui_tk_css_style panel = wui_tk_style_context_style(&context, "panel", 0u);
    assert((panel.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(panel.bg_color) == 0xFF445566u);
    wui_tk_css_style badge = wui_tk_style_context_style(&context, "badge", 0u);
    assert((badge.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(badge.bg_color) == 0xFF445566u);
    assert((badge.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(badge.text_color) == 0xFF89B4FAu);

    wui_tk_style_context_set_overlay_sheet(&context, NULL);
    panel = wui_tk_style_context_style(&context, "panel", 0u);
    assert((panel.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(panel.bg_color) == 0xFF112233u);
    menu = wui_tk_style_context_style(&context, "context-menu", 0u);
    assert((menu.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(menu.bg_color) == 0xFF1E1E2Eu);

    wui_tk_style_context_destroy(&context);
    wui_tk_css_sheet_clear(&overlay);
    wui_tk_css_sheet_clear(&host);
}

static void overlay_sheet_adds_core_to_plain_host_test(void) {
    wui_tk_css_sheet host = {0};
    assert(wui_tk_css_parse(&host, WUI_TK_LIT(".panel { background: #112233; }")) == WUI_TK_OK);

    wui_tk_css_sheet overlay = {0};
    assert(wui_tk_css_parse_deferred(&overlay, WUI_TK_LIT(
        ".badge { color: var(--accent); }"), NULL, NULL) == WUI_TK_OK);

    wui_tk_style_context context = {0};
    wui_tk_style_context_init(&context);
    wui_tk_style_context_set_sheet(&context, &host);
    wui_tk_style_context_set_overlay_sheet(&context, &overlay);

    wui_tk_css_style menu = wui_tk_style_context_style(&context, "context-menu", 0u);
    assert((menu.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(menu.bg_color) == 0xFF1E1E2Eu);
    wui_tk_css_style panel = wui_tk_style_context_style(&context, "panel", 0u);
    assert((panel.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(panel.bg_color) == 0xFF112233u);
    wui_tk_css_style badge = wui_tk_style_context_style(&context, "badge", 0u);
    assert((badge.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(badge.text_color) == 0xFF89B4FAu);

    wui_tk_style_context_destroy(&context);
    wui_tk_css_sheet_clear(&overlay);
    wui_tk_css_sheet_clear(&host);
}

static void host_root_variables_override_defaults_test(void) {
    wui_tk_css_sheet host = {0};
    assert(wui_tk_css_parse(&host, WUI_TK_LIT(":root { --accent: #ff00aa; --surface: #121314; }")) == WUI_TK_OK);

    wui_tk_style_context context = {0};
    wui_tk_style_context_init(&context);
    wui_tk_style_context_set_sheet(&context, &host);

    wui_tk_css_style bar = wui_tk_style_context_style(&context, "scrollbar", 0u);
    assert(!(bar.has_flags & WUI_TK_CSS_HAS_BG_COLOR) && bar.width.unit == WUI_TK_CSS_UNIT_PX);

    wui_tk_css_style link = wui_tk_style_context_style(&context, "label-link", 0u);
    assert((link.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(link.text_color) == 0xFFFF00AAu);

    wui_tk_css_style focus = wui_tk_style_context_style(&context, "label-focus", 0u);
    assert((focus.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) &&
           wui_tk_color_to_argb32(focus.border_color) == 0xFFFF00AAu);

    wui_tk_css_style menu = wui_tk_style_context_style(&context, "context-menu", 0u);
    assert((menu.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(menu.bg_color) == 0xFF121314u);

    wui_tk_css_style input = wui_tk_style_context_style(&context, "text-input", 0u);
    assert((input.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(input.bg_color) == 0xFF121314u);

    wui_tk_style_context_destroy(&context);
    wui_tk_css_sheet_clear(&host);
}

int main(void) {
    style_resolution_and_inheritance_test();
    set_sheet_rebuilds_same_pointer_test();
    scale_feeds_widget_resolution_test();
    independent_scales_test();
    generic_style_sizing_test();
    host_sheet_with_defaults_is_not_duplicated_test();
    plain_host_sheet_gets_defaults_test();
    overlay_sheet_layers_over_promoted_host_test();
    overlay_sheet_adds_core_to_plain_host_test();
    host_root_variables_override_defaults_test();
    wui_tk_ui_shutdown();
    return 0;
}
