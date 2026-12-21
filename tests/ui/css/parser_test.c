#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/css.h"
#include "wui_tk/scene.h"

typedef struct css_messages {
    int count;
    uint32_t kind[16];
    size_t line[16], column[16];
    char property[16][32], value[16][32];
} css_messages;

static void record_css_message(
    const wui_tk_css_diagnostic *message,
    void *userdata) {
    css_messages *messages = (css_messages *)userdata;
    assert(messages->count < 16);
    int i = messages->count++;
    messages->kind[i] = message->kind;
    messages->line[i] = message->line;
    messages->column[i] = message->column;
    snprintf(
        messages->property[i], sizeof(messages->property[i]), "%.*s",
        (int)message->property.len, message->property.data ? message->property.data : "");
    snprintf(
        messages->value[i], sizeof(messages->value[i]), "%.*s",
        (int)message->value.len, message->value.data ? message->value.data : "");
}

static void test_declaration_diagnostics(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages = {0};
    const char *css = ".item {\n  width: 12px;\n  widht: 50px;\n"
                      "  color: nope;\n  padding: 4px invalid;\n}";
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, wui_tk_cstr(css), record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 3);
    assert(messages.kind[0] == WUI_TK_CSS_DIAG_UNKNOWN_PROPERTY);
    assert(messages.line[0] == 3u && messages.column[0] == 3u);
    assert(strcmp(messages.property[0], "widht") == 0 &&
           strcmp(messages.value[0], "50px") == 0);
    assert(messages.kind[1] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.line[1] == 4u && strcmp(messages.property[1], "color") == 0);
    assert(messages.kind[2] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.line[2] == 5u && strcmp(messages.property[2], "padding") == 0);
    wui_tk_css_style style;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &style);
    assert(style.width.unit == WUI_TK_CSS_UNIT_PX && style.width.val == 12.0f);
    assert(!(style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    wui_tk_css_sheet_clear(&sheet);

    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(".item { padding: 5px; padding: 1px invalid; }"),
        NULL, NULL) == WUI_TK_OK);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &style);
    assert(style.padding.edges[0].unit == WUI_TK_CSS_UNIT_PX && style.padding.edges[0].val == 5.0f);
    wui_tk_css_sheet_clear(&sheet);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(".item {\n  bad declaration;\n  width: 8px;\n"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 2);
    assert(messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_SYNTAX);
    assert(messages.line[0] == 2u && messages.column[0] == 3u);
    assert(messages.kind[1] == WUI_TK_CSS_DIAG_INVALID_SYNTAX);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &style);
    assert(style.width.unit == WUI_TK_CSS_UNIT_PX && style.width.val == 8.0f);
    wui_tk_css_sheet_clear(&sheet);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(".item:hovre, .other { color: red; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 1);
    assert(messages.kind[0] == WUI_TK_CSS_DIAG_UNSUPPORTED_SELECTOR);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &style);
    assert(!(style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("other"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &style);
    assert((style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(style.text_color) == 0xFFFF0000u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_css_parsing(void) {
    wui_tk_css_sheet sheet = {0};
    const char *css =
        ".tab-bar {\n"
        "    height: 36px;\n"
        "    background: #181825;\n"
        "    flex-direction: row;\n"
        "    padding: 4px 8px;\n"
        "    gap: 4px;\n"
        "}\n"
        ".tab {\n"
        "    background-color: #1e1e2e;\n"
        "    color: #a6adc8;\n"
        "    border-radius: 6px;\n"
        "    padding: 0 12px;\n"
        "}\n"
        ".tab:hover {\n"
        "    background-color: #313244;\n"
        "    color: #cdd6f4;\n"
        "}\n"
        ".tab.active {\n"
        "    background-color: #45475a;\n"
        "    color: #ffffff;\n"
        "}\n";

    assert(wui_tk_css_parse(&sheet, wui_tk_cstr(css)) == WUI_TK_OK);
    assert(wui_tk_css_sheet_rule_count(&sheet) == 4u);

    wui_tk_css_style bar_style;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("tab-bar"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &bar_style);
    assert(bar_style.height.val == 36.0f);
    assert(bar_style.height.unit == WUI_TK_CSS_UNIT_PX);
    assert(bar_style.flex_direction == WUI_TK_CSS_FLEX_ROW);
    assert(bar_style.gap.val == 4.0f);
    assert((bar_style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(bar_style.bg_color) == 0xFF181825u);
    assert(bar_style.padding.edges[0].val == 4.0f);
    assert(bar_style.padding.edges[1].val == 8.0f);

    wui_tk_css_style tab_idle;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("tab"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &tab_idle);
    assert((tab_idle.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(tab_idle.bg_color) == 0xFF1E1E2Eu);
    assert(tab_idle.border_radius.val == 6.0f);

    wui_tk_css_style tab_hover;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("tab"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_HOVER, &tab_hover);
    assert((tab_hover.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(tab_hover.bg_color) == 0xFF313244u);
    assert((tab_hover.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(tab_hover.text_color) == 0xFFCDD6F4u);

    wui_tk_css_style tab_act;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("tab active"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &tab_act);
    assert((tab_act.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(tab_act.bg_color) == 0xFF45475Au);
    assert((tab_act.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(tab_act.text_color) == 0xFFFFFFFFu);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_nonfinite_declarations_do_not_override(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".item { width: 42px; height: 10px; opacity: 0.5; }"
        ".item { width: nan; height: infpx; opacity: NaN; }")) == WUI_TK_OK);
    wui_tk_css_style style;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &style);
    assert(style.width.unit == WUI_TK_CSS_UNIT_PX && style.width.val == 42.0f);
    assert(style.height.unit == WUI_TK_CSS_UNIT_PX && style.height.val == 10.0f);
    assert(style.opacity == 0.5f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_invalid_declarations_do_not_override(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".item { width: 42px; height: 10px; min-width: 5px; gap: 2px; background: #123456; }"
        ".item { width: 42pxextra; height: 100xyz; min-width: 20remfoo; gap: 8chbar; background: not-a-color; }"
        ".item { width: 42furlongs; }"
        ".item { width: nonsense; }")) == WUI_TK_OK);
    wui_tk_css_style style;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &style);
    assert(style.width.unit == WUI_TK_CSS_UNIT_PX && style.width.val == 42.0f);
    assert(style.height.unit == WUI_TK_CSS_UNIT_PX && style.height.val == 10.0f);
    assert(style.min_width.unit == WUI_TK_CSS_UNIT_PX && style.min_width.val == 5.0f);
    assert(style.gap.unit == WUI_TK_CSS_UNIT_PX && style.gap.val == 2.0f);
    assert((style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(style.bg_color) == 0xFF123456u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_every_cursor_keyword(void) {
    wui_tk_css_sheet sheet = {0};
    const char *names[] = {
        "auto", "default", "arrow", "text", "ibeam",
        "pointer", "clickable", "link", "hand", "none",
        "crosshair", "move", "grab", "ew-resize",
        "ns-resize", "nwse-resize", "nesw-resize"
    };
    size_t count = sizeof(names) / sizeof(names[0]);
    char css[512];
    int off = 0;
    for (size_t i = 0u; i < count; i++) {
        off += snprintf(css + off, sizeof(css) - (size_t)off,
                        ".k%zu { cursor: %s; }\n", i, names[i]);
    }
    assert(wui_tk_css_parse(&sheet, wui_tk_str_from(css, (size_t)off)) == WUI_TK_OK);

    for (size_t i = 0u; i < count; i++) {
        char cls[16];
        snprintf(cls, sizeof(cls), "k%zu", i);
        wui_tk_css_style style;
        wui_tk_css_style_resolve(&sheet, wui_tk_cstr(cls), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &style);
        assert((style.has_flags & WUI_TK_CSS_HAS_CURSOR) != 0u);
    }
    wui_tk_css_style none_style;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("k9"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &none_style);
    assert(none_style.cursor == WUI_TK_CURSOR_NONE);
    wui_tk_css_style resize_style;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("k13"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &resize_style);
    assert(resize_style.cursor == WUI_TK_CURSOR_RESIZE_EW);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("k14"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &resize_style);
    assert(resize_style.cursor == WUI_TK_CURSOR_RESIZE_NS);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("k15"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &resize_style);
    assert(resize_style.cursor == WUI_TK_CURSOR_RESIZE_NWSE);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("k16"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &resize_style);
    assert(resize_style.cursor == WUI_TK_CURSOR_RESIZE_NESW);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_tag_selectors_and_specificity(void) {
    wui_tk_css_sheet sheet = {0};
    const char *css =
        "button { width: 100px; height: 30px; background: #111111; color: #aaaaaa; cursor: pointer; }\n"
        ".primary { background: #222222; color: #ffffff; }\n"
        "#special { width: 200px; background: #333333; }\n";

    assert(wui_tk_css_parse(&sheet, wui_tk_cstr(css)) == WUI_TK_OK);
    assert(wui_tk_css_sheet_rule_count(&sheet) == 3u);

    wui_tk_css_style btn_style;
    wui_tk_css_style_resolve(&sheet, ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_LIT("button"), WUI_TK_CSS_PSEUDO_NONE, &btn_style);
    assert(btn_style.width.unit == WUI_TK_CSS_UNIT_PX && btn_style.width.val == 100.0f);
    assert(btn_style.height.unit == WUI_TK_CSS_UNIT_PX && btn_style.height.val == 30.0f);
    assert((btn_style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(btn_style.bg_color) == 0xFF111111u);
    assert((btn_style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(btn_style.text_color) == 0xFFAAAAAAu);
    assert((btn_style.has_flags & WUI_TK_CSS_HAS_CURSOR) &&
           btn_style.cursor == WUI_TK_CURSOR_HAND);

    wui_tk_css_style pri_btn;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("primary"), ((wui_tk_str){0}), WUI_TK_LIT("button"), WUI_TK_CSS_PSEUDO_NONE, &pri_btn);
    assert(pri_btn.width.val == 100.0f);
    assert(pri_btn.height.val == 30.0f);
    assert((pri_btn.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(pri_btn.bg_color) == 0xFF222222u);
    assert((pri_btn.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(pri_btn.text_color) == 0xFFFFFFFFu);

    wui_tk_css_style special_btn;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("primary"), WUI_TK_LIT("special"), WUI_TK_LIT("button"), WUI_TK_CSS_PSEUDO_NONE, &special_btn);
    assert(special_btn.width.val == 200.0f);
    assert(special_btn.height.val == 30.0f);
    assert((special_btn.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(special_btn.bg_color) == 0xFF333333u);
    assert((special_btn.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(special_btn.text_color) == 0xFFFFFFFFu);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_transition_duration_parsing(void) {
    wui_tk_css_sheet sheet = {0};
    const char *css =
        ".context-menu { transition-duration: 150ms; }\n"
        ".side-menu { animation-duration: 0.2s; }\n"
        ".other { transition: opacity 300ms; }\n";

    assert(wui_tk_css_parse(&sheet, wui_tk_cstr(css)) == WUI_TK_OK);
    wui_tk_css_style st1, st2, st3;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("context-menu"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st1);
    assert((st1.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) != 0u);
    assert(st1.transition_duration == 150.0f);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("side-menu"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st2);
    assert((st2.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) != 0u);
    assert(st2.transition_duration == 200.0f);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("other"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st3);
    assert((st3.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) != 0u);
    assert(st3.transition_duration == 300.0f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_ripple_duration_parsing(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".tab { ripple-duration: 120ms; transition-duration: 400ms; }")) == WUI_TK_OK);
    wui_tk_css_style style;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("tab"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &style);
    assert((style.has_flags & WUI_TK_CSS_HAS_RIPPLE_DURATION) != 0u);
    assert(style.ripple_duration_ms == 120u);
    assert((style.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) != 0u);
    assert(style.transition_duration == 400.0f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_box_shadow_parsing(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".a { box-shadow: 0 2px 6px #0000005A; }"
        ".b { box-shadow: 1px 2px; }"
        ".c { box-shadow: none; }"
        ".d { box-shadow: 4px; }"
        ".e { box-shadow: 0 2px 6px #0000005A; }"
        ".e { box-shadow: none; }")) == WUI_TK_OK);

    wui_tk_css_style a, b, c, d, e;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("a"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &a);
    assert((a.has_flags & WUI_TK_CSS_HAS_SHADOW) != 0u);
    assert(a.shadow_x.val == 0.0f);
    assert(a.shadow_y.val == 2.0f && a.shadow_y.unit == WUI_TK_CSS_UNIT_PX);
    assert(a.shadow_blur.val == 6.0f && a.shadow_blur.unit == WUI_TK_CSS_UNIT_PX);
    assert(wui_tk_color_to_argb32(a.shadow_color) == 0x5A000000u);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("b"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &b);
    assert((b.has_flags & WUI_TK_CSS_HAS_SHADOW) != 0u);
    assert(b.shadow_blur.unit == WUI_TK_CSS_UNIT_NONE);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("c"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &c);
    assert(!(c.has_flags & WUI_TK_CSS_HAS_SHADOW));

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("d"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &d);
    assert(!(d.has_flags & WUI_TK_CSS_HAS_SHADOW));

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("e"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &e);
    assert(!(e.has_flags & WUI_TK_CSS_HAS_SHADOW));
    wui_tk_css_sheet_clear(&sheet);
}

static void test_selector_comment_brace(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages = {0};
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(".a, /* {, } */ .b { width: 1px; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);
    wui_tk_css_style a, b;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("a"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &a);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("b"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &b);
    assert(a.width.unit == WUI_TK_CSS_UNIT_PX && a.width.val == 1.0f);
    assert(b.width.unit == WUI_TK_CSS_UNIT_PX && b.width.val == 1.0f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_layout_property_flags(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".b { flex-direction: column; align-items: center; }"
        ".j { justify-content: end; }")) == WUI_TK_OK);

    wui_tk_css_style b;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("b"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &b);
    assert((b.has_flags & WUI_TK_CSS_HAS_FLEX_DIRECTION) &&
           b.flex_direction == WUI_TK_CSS_FLEX_COLUMN);
    assert((b.has_flags & WUI_TK_CSS_HAS_ALIGN_ITEMS) &&
           b.align_items == WUI_TK_CSS_ALIGN_CENTER);
    assert(!(b.has_flags & WUI_TK_CSS_HAS_JUSTIFY_CONTENT));

    wui_tk_css_style j;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("j"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &j);
    assert((j.has_flags & WUI_TK_CSS_HAS_JUSTIFY_CONTENT) &&
           j.justify_content == WUI_TK_CSS_JUSTIFY_END);
    assert(!(j.has_flags & WUI_TK_CSS_HAS_FLEX_DIRECTION) &&
           !(j.has_flags & WUI_TK_CSS_HAS_ALIGN_ITEMS));

    wui_tk_css_style unset;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("unset"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &unset);
    assert(!(unset.has_flags & WUI_TK_CSS_HAS_FLEX_DIRECTION) &&
           !(unset.has_flags & WUI_TK_CSS_HAS_ALIGN_ITEMS) &&
           !(unset.has_flags & WUI_TK_CSS_HAS_JUSTIFY_CONTENT));
    wui_tk_css_sheet_clear(&sheet);
}

static void test_insets_and_named_colors(void) {
    wui_tk_css_sheet sheet = {0};
    const char *css =
        ".p1 { padding: 10px; color: red; }\n"
        ".p2 { padding: 10px 20px; color: green; }\n"
        ".p3 { padding: 10px 20px 30px; color: blue; }\n"
        ".p4 { padding: 10px 20px 30px 40px; color: transparent; }\n"
        ".c1 { color: darkgray; background-color: silver; }\n"
        ".c2 { color: darkgrey; background-color: dimgrey; }\n";

    assert(wui_tk_css_parse(&sheet, wui_tk_cstr(css)) == WUI_TK_OK);

    wui_tk_css_style s1, s2, s3, s4, c1, c2;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("p1"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &s1);
    assert(s1.padding.edges[0].val == 10.0f && s1.padding.edges[1].val == 10.0f &&
           s1.padding.edges[2].val == 10.0f && s1.padding.edges[3].val == 10.0f);
    assert((s1.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(s1.text_color) == 0xFFFF0000u);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("p2"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &s2);
    assert(s2.padding.edges[0].val == 10.0f && s2.padding.edges[1].val == 20.0f &&
           s2.padding.edges[2].val == 10.0f && s2.padding.edges[3].val == 20.0f);
    assert((s2.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(s2.text_color) == 0xFF008000u);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("p3"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &s3);
    assert(s3.padding.edges[0].val == 10.0f && s3.padding.edges[1].val == 20.0f &&
           s3.padding.edges[2].val == 30.0f && s3.padding.edges[3].val == 20.0f);
    assert((s3.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(s3.text_color) == 0xFF0000FFu);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("p4"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &s4);
    assert(s4.padding.edges[0].val == 10.0f && s4.padding.edges[1].val == 20.0f &&
           s4.padding.edges[2].val == 30.0f && s4.padding.edges[3].val == 40.0f);
    assert((s4.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(s4.text_color) == 0x00000000u);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("c1"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &c1);
    assert((c1.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(c1.text_color) == 0xFFA9A9A9u);
    assert((c1.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(c1.bg_color) == 0xFFC0C0C0u);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("c2"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &c2);
    assert((c2.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(c2.text_color) == 0xFFA9A9A9u);
    assert((c2.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(c2.bg_color) == 0xFF696969u);

    wui_tk_css_sheet_clear(&sheet);
}

static void test_property_spellings_share_a_field(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".a { background-color: #111111; background: #222222; }"
        ".b { border-width: 3px; border: 5px; }"
        ".c { transition: 250ms; animation-duration: 750ms; }"
        ".d { background: #333333; }"
        ".d { background-color: #444444; }")) == WUI_TK_OK);
    wui_tk_css_style a, b, c, d;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("a"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &a);
    assert((a.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(a.bg_color) == 0xFF222222u);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("b"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &b);
    assert(b.border_width.unit == WUI_TK_CSS_UNIT_PX && b.border_width.val == 5.0f);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("c"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &c);
    assert((c.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) && c.transition_duration == 750.0f);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("d"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &d);
    assert((d.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(d.bg_color) == 0xFF444444u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_root_variables_and_var_expansion(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages = {0};
    const char *css =
        ":root {\n"
        "  --accent: #3584E4;\n"
        "  --derived: var(--accent);\n"
        "  --shadow-c: #0000005A;\n"
        "  --radius: 8px;\n"
        "}\n"
        ".a, .b { border-radius: var(--radius); box-shadow: 0 2px 6px var(--shadow-c); }\n"
        ".c { color: var(--derived); background: var(--missing, #112233); }\n"
        ".d { color: var(--missing1, var(--missing2, #445566)); }\n"
        ".over { color: var(--accent); color: #123456; }\n"
        ".late { color: var(--late-fg); }\n"
        ":root { --late-fg: #778899; }\n";
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, wui_tk_cstr(css), record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);

    wui_tk_css_style st;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("a"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(st.border_radius.unit == WUI_TK_CSS_UNIT_PX && st.border_radius.val == 8.0f);
    assert((st.has_flags & WUI_TK_CSS_HAS_SHADOW) &&
           wui_tk_color_to_argb32(st.shadow_color) == 0x5A000000u &&
           st.shadow_blur.val == 6.0f);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("b"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(st.border_radius.unit == WUI_TK_CSS_UNIT_PX && st.border_radius.val == 8.0f);
    assert((st.has_flags & WUI_TK_CSS_HAS_SHADOW) &&
           wui_tk_color_to_argb32(st.shadow_color) == 0x5A000000u);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("c"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF3584E4u);
    assert((st.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(st.bg_color) == 0xFF112233u);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("d"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF445566u);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("late"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF778899u);

    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --accent: #ABCDEF; --missing2: #654321; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("c"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFFABCDEFu);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("d"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF654321u);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("over"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF123456u);

    wui_tk_css_sheet_clear(&sheet);
    wui_tk_css_init_default(&sheet);
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --accent: #224466; --surface: #102030; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("label-link"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF224466u);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("context-menu"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(st.bg_color) == 0xFF102030u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_var_diagnostics_and_guards(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages = {0};
    const char *css =
        ":root { --a: var(--b); --b: var(--a); --self: var(--self); --: #111; width: 10px; }\n"
        ".x { color: #111111; color: var(--missing); }\n"
        ".y { color: var(--a, #999999); }\n"
        ".z { color: var(--self); background: var(--unclosed; }\n"
        ".w { color: var(nodash); width: var(--a); }\n";
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, wui_tk_cstr(css), record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 8);
    assert(messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.kind[1] == WUI_TK_CSS_DIAG_UNKNOWN_PROPERTY);
    assert(messages.kind[2] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.kind[3] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.kind[4] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.kind[5] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.kind[6] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.kind[7] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    bool found_missing = false;
    for (int i = 0; i < messages.count; i++) {
        if (messages.line[i] == 2u && strcmp(messages.value[i], "var(--missing)") == 0) {
            found_missing = true;
        }
    }
    assert(found_missing);

    wui_tk_css_style st;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("x"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF111111u);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("y"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(!(st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    wui_tk_css_sheet_clear(&sheet);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --c: #112233; }\n.ok { color: var(--c); }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --c: bogus; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(strcmp(messages.property[0], "color") == 0);
    assert(strcmp(messages.value[0], "var(--c)") == 0);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("ok"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF112233u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_var_edge_cases(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages = {0};
    wui_tk_css_style st;

    assert(wui_tk_css_parse_with_diagnostics(&sheet, WUI_TK_LIT(
        ":root { --good: #112233; }\n"
        ".keep { color: var(--good); color: var(--missing); }\n"
        ".take { color: var(--good); color: var(--later); }\n"
        ":root { --later: #778899; }\n"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 1 && strcmp(messages.value[0], "var(--missing)") == 0);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("keep"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF112233u);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("take"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF778899u);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --good: #445566; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("keep"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF445566u);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("take"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF778899u);
    wui_tk_css_sheet_clear(&sheet);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(&sheet, WUI_TK_LIT(
        ":root { --a: 4px; --b: 8px; --c: #112233; }\n"
        ".pad { padding: var(--a) var(--b); }\n"
        ".fg { color: var(--c); }\n"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);

    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --b: bogus; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 1 && strcmp(messages.property[0], "padding") == 0);
    assert(strcmp(messages.value[0], "var(--a) var(--b)") == 0);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("pad"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(st.padding.edges[0].val == 4.0f && st.padding.edges[1].val == 8.0f);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --unrelated: #abcdef; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);

    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --a: 12px; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --a: 6px; --b: 10px; --c: #223344; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("pad"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(st.padding.edges[0].val == 6.0f && st.padding.edges[1].val == 10.0f);

    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --a: 14px; --b: nope; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 1 && strcmp(messages.property[0], "padding") == 0);
    wui_tk_css_sheet_clear(&sheet);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(&sheet, WUI_TK_LIT(
        ":root { --a: var(--missing); }\n"
        ".fb { color: var(--a, var(--a, #112233)); }\n"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("fb"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF112233u);

    assert(wui_tk_css_parse_with_diagnostics(&sheet, WUI_TK_LIT(
        ":root { --e: var(--a, var(--e)); }\n"
        ".cyc { color: var(--e); }\n"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("cyc"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(!(st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    wui_tk_css_sheet_clear(&sheet);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(&sheet, WUI_TK_LIT(
        ":root {\n"
        "  --v0: 1px;\n"
        "  --v1: var(--v0) var(--v0); --v2: var(--v1) var(--v1);\n"
        "  --v3: var(--v2) var(--v2); --v4: var(--v3) var(--v3);\n"
        "  --v5: var(--v4) var(--v4); --v6: var(--v5) var(--v5);\n"
        "  --v7: var(--v6) var(--v6); --v8: var(--v7) var(--v7);\n"
        "  --v9: var(--v8) var(--v8); --v10: var(--v9) var(--v9);\n"
        "  --v11: var(--v10) var(--v10); --v12: var(--v11) var(--v11);\n"
        "  --v13: var(--v12) var(--v12); --v14: var(--v13) var(--v13);\n"
        "  --v15: var(--v14) var(--v14); --v16: var(--v15) var(--v15);\n"
        "  --v17: var(--v16) var(--v16); --v18: var(--v17) var(--v17);\n"
        "}\n"
        ".bomb { width: 10px; width: var(--v18); }\n"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("bomb"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(st.width.unit == WUI_TK_CSS_UNIT_PX && st.width.val == 10.0f);
    wui_tk_css_sheet_clear(&sheet);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(&sheet, WUI_TK_LIT(
        ":root { --a: #112233; }\n"
        ".cls { color: var(--a, var(--still-missing)); }\n"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("cls"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF112233u);

    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --a: var(--missing2); }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("cls"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF112233u);

    messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(":root { --unrelated: #445566; }"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);
    wui_tk_css_sheet_clear(&sheet);

    wui_tk_css_sheet dst = {0};
    wui_tk_css_sheet src = {0};
    assert(wui_tk_css_parse(&dst, WUI_TK_LIT(":root { --accent: #89b4fa; }")) == WUI_TK_OK);
    assert(wui_tk_css_parse(&src, WUI_TK_LIT(".panel { color: var(--accent, #000000); }")) == WUI_TK_OK);
    assert(wui_tk_css_sheet_append(&dst, &src) == WUI_TK_OK);
    wui_tk_css_style_resolve(&dst, WUI_TK_LIT("panel"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF89B4FAu);
    wui_tk_css_sheet_clear(&src);
    wui_tk_css_sheet_clear(&dst);
}

static void test_cyclic_variable_diagnostic(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages = {0};
    assert(wui_tk_css_parse_with_diagnostics(&sheet, WUI_TK_LIT(
        ":root { --a: var(--b); }\n"
        ":root { --b: var(--a); }\n"
        ".x {\n  color: var(--a);\n}\n"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.line[0] == 4u && messages.column[0] == 3u);
    assert(strcmp(messages.property[0], "color") == 0);
    assert(strcmp(messages.value[0], "var(--a)") == 0);
    wui_tk_css_style st;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("x"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(!(st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    wui_tk_css_sheet_clear(&sheet);
}

static void test_variable_defined_after_its_use(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages = {0};
    assert(wui_tk_css_parse_with_diagnostics(&sheet, WUI_TK_LIT(
        ".a { width: var(--late); }\n"
        ":root { --late: 12px; }\n"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 0);
    wui_tk_css_style st;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("a"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(st.width.unit == WUI_TK_CSS_UNIT_PX && st.width.val == 12.0f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_border_shorthand(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".a { border: 1px solid #ff0000; }"
        ".b { border: 2px dashed blue; }"
        ".c { border: 3px dotted; }"
        ".d { border: none; }"
        ".e { border-width: 4px; border: 5px solid #00ff00; }"
        ".f { border-width: 6px; border: solid #112233; }"
        ":root { --bw: 7px; }"
        ".g { border-width: var(--bw); border: solid #445566; }"
        ".h { border-width: 8px; }"
        ".i { border: solid #778899; }")) == WUI_TK_OK);

    wui_tk_css_style a;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("a"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &a);
    assert(a.border_width.unit == WUI_TK_CSS_UNIT_PX && a.border_width.val == 1.0f);
    assert((a.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) &&
           wui_tk_color_to_argb32(a.border_color) == 0xFFFF0000u);

    wui_tk_css_style b;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("b"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &b);
    assert(b.border_width.val == 2.0f);
    assert((b.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) &&
           wui_tk_color_to_argb32(b.border_color) == 0xFF0000FFu);

    wui_tk_css_style c;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("c"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &c);
    assert(c.border_width.val == 3.0f);

    wui_tk_css_style d;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("d"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &d);
    assert(d.border_width.unit == WUI_TK_CSS_UNIT_PX && d.border_width.val == 0.0f);
    assert(!(d.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR));

    wui_tk_css_style e;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("e"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &e);
    assert(e.border_width.val == 5.0f);
    assert((e.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) &&
           wui_tk_color_to_argb32(e.border_color) == 0xFF00FF00u);

    wui_tk_css_style f;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("f"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &f);
    assert(f.border_width.unit == WUI_TK_CSS_UNIT_PX && f.border_width.val == 6.0f);
    assert((f.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) &&
           wui_tk_color_to_argb32(f.border_color) == 0xFF112233u);

    wui_tk_css_style g;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("g"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &g);
    assert(g.border_width.unit == WUI_TK_CSS_UNIT_PX && g.border_width.val == 7.0f);
    assert((g.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) &&
           wui_tk_color_to_argb32(g.border_color) == 0xFF445566u);

    wui_tk_css_style hi;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("h i"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &hi);
    assert(hi.border_width.unit == WUI_TK_CSS_UNIT_PX && hi.border_width.val == 8.0f);
    assert((hi.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) &&
           wui_tk_color_to_argb32(hi.border_color) == 0xFF778899u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_appended_sheet_holds_app_rules(void) {
    static const char *const app_classes[] = {
        "settings-form", "settings-row", "terminal-drop-target",
    };
    const size_t count = sizeof(app_classes) / sizeof(app_classes[0]);

    wui_tk_css_sheet paper = {0};
    wui_tk_css_init_default(&paper);
    for (size_t i = 0u; i < count; i++) {
        wui_tk_css_style st;
        wui_tk_css_style_resolve(&paper, wui_tk_cstr(app_classes[i]), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
        assert(!(st.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
               !(st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
               !(st.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR));
        assert(!(st.has_flags & WUI_TK_CSS_HAS_CURSOR) && st.width.unit == WUI_TK_CSS_UNIT_AUTO);
    }
    wui_tk_css_style bar;
    wui_tk_css_style_resolve(&paper, WUI_TK_LIT("tab-bar"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &bar);
    assert(bar.height.unit == WUI_TK_CSS_UNIT_EM && bar.height.val == 2.2f);
    wui_tk_css_style card;
    wui_tk_css_style_resolve(&paper, WUI_TK_LIT("tab-preview"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &card);
    assert((card.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(card.bg_color) == 0xFF1E1E2Eu);
    wui_tk_css_sheet_clear(&paper);

    wui_tk_css_sheet sheet = {0};
    wui_tk_css_init_default(&sheet);
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(".tab { background: var(--surface); cursor: pointer; }")) == WUI_TK_OK);
    wui_tk_css_style tab;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("tab"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &tab);
    assert((tab.has_flags & WUI_TK_CSS_HAS_BG_COLOR) &&
           wui_tk_color_to_argb32(tab.bg_color) == 0xFF1E1E2Eu);
    assert((tab.has_flags & WUI_TK_CSS_HAS_CURSOR) && tab.cursor == WUI_TK_CURSOR_HAND);
    wui_tk_css_sheet_clear(&sheet);
}

static void nest_color_mix(char *buf, size_t cap, int depth) {
    size_t len = 0u;
    for (int i = 0; i < depth; i++) {
        len += (size_t)snprintf(buf + len, cap - len, "color-mix(in srgb, ");
    }
    len += (size_t)snprintf(buf + len, cap - len, "#000000");
    for (int i = 0; i < depth; i++) {
        len += (size_t)snprintf(buf + len, cap - len, ", #ffffff)");
    }
    assert(len < cap);
}

static void test_color_mix(void) {
    static const struct {
        const char *text;
        uint32_t argb;
    } valid[] = {
        { "color-mix(in srgb, #45475a, #cdd6f4 14%)", 0xFF585B70u },
        { "color-mix(in srgb, 86% #45475a, #cdd6f4)", 0xFF585B70u },
        { "color-mix( in  srgb , black , white )", 0xFF808080u },
        { "color-mix(in srgb, rgb(0, 0, 0) 25%, rgb(255, 255, 255))", 0xFFBFBFBFu },
        /* Percentages that sum to 60 mix half and half at 60% alpha. */
        { "color-mix(in srgb, black 30%, white 30%)", 0x99808080u },
        /* Premultiplied interpolation keeps the hue of the opaque color. */
        { "color-mix(in srgb, transparent, #ff0000)", 0x80FF0000u },
        { "color-mix(in srgb, color-mix(in srgb, #45475a, #cdd6f4 14%), #cdd6f4 17%)", 0xFF6C7086u },
    };
    for (size_t i = 0u; i < sizeof(valid) / sizeof(valid[0]); i++) {
        wui_tk_color c = {0};
        assert(wui_tk_css_parse_color(wui_tk_cstr(valid[i].text), &c));
        assert(wui_tk_color_to_argb32(c) == valid[i].argb);
    }
    static const char *const invalid[] = {
        "color-mix(#000000, #ffffff)",
        "color-mix(in hsl, #000000, #ffffff)",
        "color-mix(in srgb, #000000)",
        "color-mix(in srgb, #000000, #ffffff, #808080)",
        "color-mix(in srgb, #000000 120%, #ffffff)",
        "color-mix(in srgb, #000000 0%, #ffffff 0%)",
        "color-mix(in srgb, #000000 10% 20%, #ffffff)",
        "color-mix(in srgb, #000000, #ffffff) x",
        "color-mix(in srgb, #000000, #ffffff",
    };
    for (size_t i = 0u; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        wui_tk_color c = {0};
        assert(!wui_tk_css_parse_color(wui_tk_cstr(invalid[i]), &c));
    }
    char nested[512];
    wui_tk_color c = {0};
    nest_color_mix(nested, sizeof(nested), 8);
    assert(wui_tk_css_parse_color(wui_tk_cstr(nested), &c));
    nest_color_mix(nested, sizeof(nested), 9);
    assert(!wui_tk_css_parse_color(wui_tk_cstr(nested), &c));
}

static void test_function_colors_in_shorthands(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".a { border: 2px solid rgb(1, 2, 3); }"
        ".b { box-shadow: 0 2px 4px color-mix(in srgb, black 50%, transparent); }"
        ".c { border-width: 3px; border: hidden; }")) == WUI_TK_OK);
    wui_tk_css_style a, b, c;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("a"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &a);
    assert(a.border_width.unit == WUI_TK_CSS_UNIT_PX && a.border_width.val == 2.0f);
    assert(wui_tk_color_to_argb32(a.border_color) == 0xFF010203u);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("b"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &b);
    assert((b.has_flags & WUI_TK_CSS_HAS_SHADOW) != 0u);
    assert(b.shadow_blur.val == 4.0f);
    assert(wui_tk_color_to_argb32(b.shadow_color) == 0x80000000u);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("c"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &c);
    assert(c.border_width.unit == WUI_TK_CSS_UNIT_PX && c.border_width.val == 0.0f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_core_state_colors_follow_theme(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_css_init_default(&sheet);
    const uint32_t pressed = WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_ACTIVE;
    wui_tk_css_style button;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("button"), ((wui_tk_str){0}), WUI_TK_LIT("button"), pressed, &button);
    assert(wui_tk_color_to_argb32(button.bg_color) == 0xFF585B70u);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("button"), ((wui_tk_str){0}), WUI_TK_LIT("button"),
        WUI_TK_CSS_PSEUDO_FOCUS, &button);
    assert(wui_tk_color_to_argb32(button.border_color) == 0xFF45475Au);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("button"), ((wui_tk_str){0}), WUI_TK_LIT("button"),
        WUI_TK_CSS_PSEUDO_FOCUS | WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE, &button);
    assert(wui_tk_color_to_argb32(button.border_color) == 0xFF89B4FAu);
    wui_tk_css_style tab;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("tab"), ((wui_tk_str){0}), ((wui_tk_str){0}),
        WUI_TK_CSS_PSEUDO_ACTIVE, &tab);
    assert(wui_tk_color_to_argb32(tab.bg_color) == 0xFF6C7086u);

    /* A theme that sets only base colors gets pressed colors derived from them. */
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ":root { --control-hover-bg: #000000; --fg: #ffffff; }")) == WUI_TK_OK);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("button"), ((wui_tk_str){0}), WUI_TK_LIT("button"), pressed, &button);
    assert(wui_tk_color_to_argb32(button.bg_color) == 0xFF242424u);
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("tab"), ((wui_tk_str){0}), ((wui_tk_str){0}),
        WUI_TK_CSS_PSEUDO_ACTIVE, &tab);
    assert(wui_tk_color_to_argb32(tab.bg_color) != 0xFF6C7086u);
    wui_tk_css_sheet_clear(&sheet);
}

static void extended_properties_test(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".item {"
        " font-family: \"DejaVu Sans\", monospace; font-size: 14px;"
        " font-weight: 600; font-style: italic; line-height: 1.5;"
        " overflow: hidden; position: relative; z-index: 7;"
        " top: 2px; right: 3px; bottom: 4px; left: 5px;"
        " padding-top: 1px; padding-right: 2px;"
        " padding-bottom: 3px; padding-left: 4px;"
        " margin-top: 5px; margin-right: 6px;"
        " margin-bottom: 7px; margin-left: 8px;"
        " border-color: rgb(1, 2, 3); border-width: 1px;"
        " border-top-width: 2px; border-left-width: 4px; }"
        ".alpha { color: rgba(10, 20, 30, 128); }"
        ".plain { width: 10px; }")) == WUI_TK_OK);

    wui_tk_css_style st;
    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_FONT_FAMILY) &&
           strcmp(st.font_family, "\"DejaVu Sans\", monospace") == 0);
    assert((st.has_flags & WUI_TK_CSS_HAS_FONT_SIZE) &&
           st.font_size.unit == WUI_TK_CSS_UNIT_PX && st.font_size.val == 14.0f);
    assert((st.has_flags & WUI_TK_CSS_HAS_FONT_WEIGHT) && st.font_weight == 600);
    assert((st.has_flags & WUI_TK_CSS_HAS_FONT_STYLE) &&
           st.font_style == WUI_TK_CSS_FONT_ITALIC);
    assert((st.has_flags & WUI_TK_CSS_HAS_LINE_HEIGHT) &&
           st.line_height.unit == WUI_TK_CSS_UNIT_NUMBER &&
           st.line_height.val == 1.5f);
    assert((st.has_flags & WUI_TK_CSS_HAS_OVERFLOW_X) &&
           (st.has_flags & WUI_TK_CSS_HAS_OVERFLOW_Y) &&
           st.overflow_x == WUI_TK_CSS_OVERFLOW_HIDDEN &&
           st.overflow_y == WUI_TK_CSS_OVERFLOW_HIDDEN);
    assert((st.has_flags & WUI_TK_CSS_HAS_POSITION) &&
           st.position == WUI_TK_CSS_POSITION_RELATIVE);
    assert((st.has_flags & WUI_TK_CSS_HAS_Z_INDEX) && st.z_index == 7);
    assert(st.inset[0].val == 2.0f && st.inset[1].val == 3.0f &&
           st.inset[2].val == 4.0f && st.inset[3].val == 5.0f);
    assert(st.padding.edges[0].val == 1.0f && st.padding.edges[1].val == 2.0f &&
           st.padding.edges[2].val == 3.0f && st.padding.edges[3].val == 4.0f);
    assert(st.margin.edges[0].val == 5.0f && st.margin.edges[1].val == 6.0f &&
           st.margin.edges[2].val == 7.0f && st.margin.edges[3].val == 8.0f);
    assert((st.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) &&
           wui_tk_color_to_argb32(st.border_color) == 0xFF010203u);

    wui_tk_css_scale_ctx scale = { .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f };
    assert(wui_tk_css_border_edge(&st, &scale, 0) == 2);
    assert(wui_tk_css_border_edge(&st, &scale, 1) == 1);
    assert(wui_tk_css_border_edge(&st, &scale, 2) == 1);
    assert(wui_tk_css_border_edge(&st, &scale, 3) == 4);
    assert(wui_tk_css_font_size(&st, &scale, 12.0f) == 14.0f);
    assert(wui_tk_css_line_height(&st, &scale, 16.0f) == 21.0f);
    assert(wui_tk_css_font_weight(&st, 400) == 600);
    assert(wui_tk_css_font_style_or(&st, WUI_TK_CSS_FONT_NORMAL) == WUI_TK_CSS_FONT_ITALIC);
    assert(wui_tk_css_overflow_x_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == WUI_TK_CSS_OVERFLOW_HIDDEN);
    assert(wui_tk_css_overflow_y_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == WUI_TK_CSS_OVERFLOW_HIDDEN);
    assert(wui_tk_css_position_or(&st, WUI_TK_CSS_POSITION_STATIC) == WUI_TK_CSS_POSITION_RELATIVE);
    assert(wui_tk_css_inset(&st, 0, &scale, 0) == 2);
    assert(wui_tk_css_z_index(&st, 0) == 7);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("alpha"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0x800A141Eu);

    wui_tk_css_style_resolve(&sheet, WUI_TK_LIT("plain"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(wui_tk_css_font_size(&st, &scale, 12.0f) == 12.0f);
    assert(wui_tk_css_line_height(&st, &scale, 16.0f) == 16.0f);
    assert(wui_tk_css_font_weight(&st, 400) == 400);
    assert(wui_tk_css_font_style_or(&st, WUI_TK_CSS_FONT_NORMAL) == WUI_TK_CSS_FONT_NORMAL);
    assert(wui_tk_css_overflow_x_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == WUI_TK_CSS_OVERFLOW_VISIBLE);
    assert(wui_tk_css_overflow_y_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == WUI_TK_CSS_OVERFLOW_VISIBLE);
    assert(wui_tk_css_position_or(&st, WUI_TK_CSS_POSITION_STATIC) == WUI_TK_CSS_POSITION_STATIC);
    assert(wui_tk_css_inset(&st, 0, &scale, -1) == -1);
    assert(wui_tk_css_z_index(&st, 0) == 0);
    assert(wui_tk_css_border_edge(&st, &scale, 0) == 0);
    wui_tk_css_sheet_clear(&sheet);
}

static wui_tk_css_style resolve_class(const wui_tk_css_sheet *sheet, const char *class_name) {
    wui_tk_css_style st;
    wui_tk_css_style_resolve(sheet, wui_tk_cstr(class_name), ((wui_tk_str){0}), ((wui_tk_str){0}),
                             WUI_TK_CSS_PSEUDO_NONE, &st);
    return st;
}

/* A unitless line-height parses to a factor (WUI_TK_CSS_UNIT_NUMBER) and a percentage stays a
 * percentage, so the style pass can compute the percentage to a length that descendants
 * inherit, as CSS specifies, while the factor inherits as a factor. The public font helpers
 * resolve rem against the font size of the scale context, em and percentage font sizes
 * against the fallback, and line-height factors against the font size of the style. */
static void test_font_lengths_and_helpers(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ":root { --lh: 1.25; }"
        ".number { line-height: 1.5; }"
        ".percent { line-height: 150%; }"
        ".em { line-height: 1.5em; }"
        ".normal { line-height: normal; }"
        ".var { line-height: var(--lh); }"
        ".negative { line-height: -1; }"
        ".zero-number { line-height: 0; }"
        ".zero-percent { font-size: 2rem; line-height: 0%; }"
        ".zero-em { line-height: 0em; }"
        ".negative-px { line-height: -2px; }"
        ".rem { font-size: 2rem; }"
        ".rem-number { font-size: 2rem; line-height: 1.5; }"
        ".rem-percent { font-size: 2rem; line-height: 150%; }"
        ".rem-em { font-size: 2rem; line-height: 1.5em; }"
        ".rem-rem { font-size: 2rem; line-height: 1.5rem; }"
        ".px-line { font-size: 2rem; line-height: 30px; }"
        ".em-size { font-size: 2em; }"
        ".percent-size { font-size: 150%; }"
        ".tiny { font-size: 0.25px; }"
        ".zero { font-size: 0px; }"
        ".huge { font-size: 100000px; }")) == WUI_TK_OK);

    wui_tk_css_style st = resolve_class(&sheet, "number");
    assert(st.line_height.unit == WUI_TK_CSS_UNIT_NUMBER && st.line_height.val == 1.5f);
    st = resolve_class(&sheet, "percent");
    assert(st.line_height.unit == WUI_TK_CSS_UNIT_PERCENT && st.line_height.val == 150.0f);
    st = resolve_class(&sheet, "em");
    assert(st.line_height.unit == WUI_TK_CSS_UNIT_EM && st.line_height.val == 1.5f);
    st = resolve_class(&sheet, "normal");
    assert((st.has_flags & WUI_TK_CSS_HAS_LINE_HEIGHT) &&
           st.line_height.unit == WUI_TK_CSS_UNIT_AUTO);
    st = resolve_class(&sheet, "var");
    assert(st.line_height.unit == WUI_TK_CSS_UNIT_NUMBER && st.line_height.val == 1.25f);
    st = resolve_class(&sheet, "negative");
    assert((st.has_flags & WUI_TK_CSS_HAS_LINE_HEIGHT) == 0u);

    /* The cell height (17) differs from the default font size (13), so a helper that resolved
     * rem or em against the cell height would return different values. */
    const wui_tk_css_scale_ctx scale = { .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 17.0f };
    const float root = WUI_TK_CSS_DEFAULT_FONT_SIZE;
    st = resolve_class(&sheet, "rem");
    assert(wui_tk_css_font_size(&st, &scale, 10.0f) == 2.0f * root);
    assert(wui_tk_css_line_height(&st, &scale, -1.0f) == -1.0f);
    st = resolve_class(&sheet, "rem-number");
    assert(wui_tk_css_line_height(&st, &scale, -1.0f) == 3.0f * root);
    st = resolve_class(&sheet, "rem-percent");
    assert(wui_tk_css_line_height(&st, &scale, -1.0f) == 3.0f * root);
    st = resolve_class(&sheet, "rem-em");
    assert(wui_tk_css_line_height(&st, &scale, -1.0f) == 3.0f * root);
    st = resolve_class(&sheet, "rem-rem");
    assert(wui_tk_css_line_height(&st, &scale, -1.0f) == 1.5f * root);
    st = resolve_class(&sheet, "px-line");
    assert(wui_tk_css_line_height(&st, &scale, -1.0f) == 30.0f);
    /* Without a font-size, a factor scales the font size of the scale context. */
    st = resolve_class(&sheet, "number");
    assert(wui_tk_css_line_height(&st, &scale, -1.0f) == 1.5f * root);
    st = resolve_class(&sheet, "normal");
    assert(wui_tk_css_line_height(&st, &scale, -1.0f) == -1.0f);
    /* A line-height that resolves to 0 or less returns the fallback, as normal does. */
    const char *const nonpositive[] = { "zero-number", "zero-percent", "zero-em", "negative-px" };
    for (size_t i = 0u; i < sizeof(nonpositive) / sizeof(nonpositive[0]); i++) {
        st = resolve_class(&sheet, nonpositive[i]);
        assert((st.has_flags & WUI_TK_CSS_HAS_LINE_HEIGHT) != 0u);
        assert(wui_tk_css_line_height(&st, &scale, -1.0f) == -1.0f);
    }

    /* em and percentage font sizes scale the fallback, the font size of the parent. */
    st = resolve_class(&sheet, "em-size");
    assert(wui_tk_css_font_size(&st, &scale, 10.0f) == 20.0f);
    st = resolve_class(&sheet, "percent-size");
    assert(wui_tk_css_font_size(&st, &scale, 10.0f) == 15.0f);
    st = resolve_class(&sheet, "tiny");
    assert(wui_tk_css_font_size(&st, &scale, 10.0f) == 1.0f);
    st = resolve_class(&sheet, "zero");
    assert(wui_tk_css_font_size(&st, &scale, 10.0f) == 10.0f);
    st = resolve_class(&sheet, "huge");
    assert(wui_tk_css_font_size(&st, &scale, 10.0f) == WUI_TK_SCENE_TEXT_MAX_SIZE_PX);

    /* rem follows the font size of the scale context, and its DPI scale when that is 0. */
    st = resolve_class(&sheet, "rem-number");
    const wui_tk_css_scale_ctx sized = { .dpi_scale = 1.0f, .font_size = 20.0f };
    assert(wui_tk_css_font_size(&st, &sized, 10.0f) == 40.0f);
    assert(wui_tk_css_line_height(&st, &sized, -1.0f) == 60.0f);
    const wui_tk_css_scale_ctx hidpi = { .dpi_scale = 2.0f };
    assert(wui_tk_css_font_size(&st, &hidpi, 10.0f) == 4.0f * root);
    assert(wui_tk_css_font_size(&st, NULL, 10.0f) == 2.0f * root);
    assert(wui_tk_css_font_size(NULL, &scale, 10.0f) == 10.0f);
    assert(wui_tk_css_line_height(NULL, &scale, 16.0f) == 16.0f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_overflow_shorthand_and_longhands(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages = {0};
    assert(wui_tk_css_parse_with_diagnostics(&sheet, WUI_TK_LIT(
        ".one { overflow: auto; }\n"
        ".two { overflow: hidden scroll; }\n"
        ".long { overflow-x: clip; overflow-y: auto; }\n"
        ".mixed { overflow: scroll; overflow-y: visible; }\n"
        ".later { overflow-x: hidden; overflow: auto clip; }\n"
        ".bad { overflow: auto; overflow: sideways; overflow: auto auto auto; overflow-x: auto hidden; overflow-y: nope; }\n"
        ".x { overflow-x: scroll; }\n"
        ".x.y { overflow-y: hidden; }\n"),
        record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 4);
    for (int i = 0; i < messages.count; i++) {
        assert(messages.kind[i] == WUI_TK_CSS_DIAG_INVALID_VALUE);
        assert(messages.line[i] == 6u);
    }
    assert(strcmp(messages.property[0], "overflow") == 0 && strcmp(messages.value[0], "sideways") == 0);
    assert(strcmp(messages.property[1], "overflow") == 0);
    assert(strcmp(messages.property[2], "overflow-x") == 0);
    assert(strcmp(messages.property[3], "overflow-y") == 0);

    const uint32_t both = WUI_TK_CSS_HAS_OVERFLOW_X | WUI_TK_CSS_HAS_OVERFLOW_Y;
    wui_tk_css_style st = resolve_class(&sheet, "one");
    assert((st.has_flags & both) == both);
    assert(st.overflow_x == WUI_TK_CSS_OVERFLOW_AUTO && st.overflow_y == WUI_TK_CSS_OVERFLOW_AUTO);
    st = resolve_class(&sheet, "two");
    assert(st.overflow_x == WUI_TK_CSS_OVERFLOW_HIDDEN && st.overflow_y == WUI_TK_CSS_OVERFLOW_SCROLL);
    st = resolve_class(&sheet, "long");
    assert(st.overflow_x == WUI_TK_CSS_OVERFLOW_CLIP && st.overflow_y == WUI_TK_CSS_OVERFLOW_AUTO);
    st = resolve_class(&sheet, "mixed");
    assert(st.overflow_x == WUI_TK_CSS_OVERFLOW_SCROLL && st.overflow_y == WUI_TK_CSS_OVERFLOW_VISIBLE);
    st = resolve_class(&sheet, "later");
    assert(st.overflow_x == WUI_TK_CSS_OVERFLOW_AUTO && st.overflow_y == WUI_TK_CSS_OVERFLOW_CLIP);
    /* Invalid declarations keep the earlier valid shorthand. */
    st = resolve_class(&sheet, "bad");
    assert((st.has_flags & both) == both);
    assert(st.overflow_x == WUI_TK_CSS_OVERFLOW_AUTO && st.overflow_y == WUI_TK_CSS_OVERFLOW_AUTO);
    /* Longhands from separate rules cascade per axis. */
    st = resolve_class(&sheet, "x y");
    assert(wui_tk_css_overflow_x_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == WUI_TK_CSS_OVERFLOW_SCROLL);
    assert(wui_tk_css_overflow_y_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == WUI_TK_CSS_OVERFLOW_HIDDEN);
    st = resolve_class(&sheet, "x");
    assert((st.has_flags & WUI_TK_CSS_HAS_OVERFLOW_Y) == 0u);
    assert(wui_tk_css_overflow_y_or(&st, WUI_TK_CSS_OVERFLOW_CLIP) == WUI_TK_CSS_OVERFLOW_CLIP);
    wui_tk_css_sheet_clear(&sheet);

    /* A shorthand written through var() resolves once the variable exists. */
    wui_tk_css_sheet base = {0};
    wui_tk_css_sheet app = {0};
    assert(wui_tk_css_parse(&base, WUI_TK_LIT(":root { --scrolling: hidden auto; }")) == WUI_TK_OK);
    assert(wui_tk_css_parse_deferred(&app, WUI_TK_LIT(".pane { overflow: var(--scrolling); }"),
                                     NULL, NULL) == WUI_TK_OK);
    assert(wui_tk_css_sheet_append(&base, &app) == WUI_TK_OK);
    st = resolve_class(&base, "pane");
    assert(st.overflow_x == WUI_TK_CSS_OVERFLOW_HIDDEN && st.overflow_y == WUI_TK_CSS_OVERFLOW_AUTO);
    assert((st.has_flags & both) == both);
    wui_tk_css_sheet_destroy(&app);
    wui_tk_css_sheet_destroy(&base);

    /* Overflow takes part in layout equality, axis by axis. */
    wui_tk_css_style a = {0};
    wui_tk_css_style b = {0};
    a.has_flags = b.has_flags = both;
    a.overflow_x = b.overflow_x = WUI_TK_CSS_OVERFLOW_AUTO;
    b.overflow_y = WUI_TK_CSS_OVERFLOW_SCROLL;
    assert(!wui_tk_css_style_layout_eq(&a, &b));
    b.overflow_y = a.overflow_y;
    assert(wui_tk_css_style_layout_eq(&a, &b));
}

static void test_incremental_line_col_accuracy(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages = {0};
    const char *css =
        ".a {\n"
        "    color: #112233;\n"
        "    bogus-one: 1;\n"
        "}\r\n"
        "/* multi-line\n"
        "   comment */\n"
        ".b { width: 10px; bogus-two: 2; }\n";
    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, wui_tk_cstr(css), record_css_message, &messages) == WUI_TK_OK);
    assert(messages.count == 2);
    assert(strcmp(messages.property[0], "bogus-one") == 0);
    assert(messages.line[0] == 3u && messages.column[0] == 5u);
    assert(strcmp(messages.property[1], "bogus-two") == 0);
    assert(messages.line[1] == 7u && messages.column[1] == 19u);
    wui_tk_css_sheet_clear(&sheet);
}

int main(void) {
    test_declaration_diagnostics();
    test_incremental_line_col_accuracy();
    test_overflow_shorthand_and_longhands();
    test_css_parsing();
    test_insets_and_named_colors();
    test_layout_property_flags();
    test_selector_comment_brace();
    test_invalid_declarations_do_not_override();
    test_nonfinite_declarations_do_not_override();
    test_tag_selectors_and_specificity();
    test_every_cursor_keyword();
    test_transition_duration_parsing();
    test_ripple_duration_parsing();
    test_box_shadow_parsing();
    test_property_spellings_share_a_field();
    test_root_variables_and_var_expansion();
    test_var_diagnostics_and_guards();
    test_var_edge_cases();
    test_cyclic_variable_diagnostic();
    test_variable_defined_after_its_use();
    test_border_shorthand();
    test_color_mix();
    test_function_colors_in_shorthands();
    extended_properties_test();
    test_font_lengths_and_helpers();
    test_appended_sheet_holds_app_rules();
    test_core_state_colors_follow_theme();
    wui_tk_css_shutdown();
    printf("PASS: CSS parser tests\n");
    return 0;
}
