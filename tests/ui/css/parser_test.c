#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/css.h"
#include "wui_tk/scene.h"

typedef struct css_messages {
    int count;
    uint32_t kind[16];
    size_t line[16], column[16];
    char property[16][32], value[16][32];
} css_messages;

static void record_css_message(const wui_tk_css_diagnostic *message, void *userdata) {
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

static void parse_sheet(wui_tk_css_sheet *sheet, const char *css) {
    *sheet = (wui_tk_css_sheet){0};
    assert(wui_tk_css_parse(sheet, wui_tk_cstr(css)) == WUI_TK_OK);
}

static void parse_diag(wui_tk_css_sheet *sheet, const char *css, css_messages *messages) {
    *messages = (css_messages){0};
    assert(wui_tk_css_parse_with_diagnostics(
        sheet, wui_tk_cstr(css), record_css_message, messages) == WUI_TK_OK);
}

static wui_tk_css_style resolve_full(
    const wui_tk_css_sheet *sheet,
    const char *cls,
    const char *id,
    const char *tag,
    unsigned pseudo) {
    wui_tk_css_style st;
    wui_tk_css_style_resolve(
        sheet, wui_tk_cstr(cls), wui_tk_cstr(id), wui_tk_cstr(tag), pseudo, &st);
    return st;
}

static wui_tk_css_style resolve_class(const wui_tk_css_sheet *sheet, const char *class_name) {
    return resolve_full(sheet, class_name, NULL, NULL, WUI_TK_CSS_PSEUDO_NONE);
}

static void expect_px(wui_tk_css_value v, float val) {
    assert(v.unit == WUI_TK_CSS_UNIT_PX && v.val == val);
}

static void expect_color(
    const wui_tk_css_style *st,
    uint32_t flag,
    wui_tk_color c,
    uint32_t argb) {
    assert((st->has_flags & flag) && wui_tk_color_to_argb32(c) == argb);
}

static void expect_text(const wui_tk_css_style *st, uint32_t argb) {
    expect_color(st, WUI_TK_CSS_HAS_TEXT_COLOR, st->text_color, argb);
}

static void expect_bg(const wui_tk_css_style *st, uint32_t argb) {
    expect_color(st, WUI_TK_CSS_HAS_BG_COLOR, st->bg_color, argb);
}

static void expect_border(const wui_tk_css_style *st, uint32_t argb) {
    expect_color(st, WUI_TK_CSS_HAS_BORDER_COLOR, st->border_color, argb);
}

static void test_declaration_diagnostics(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages;
    parse_diag(&sheet,
        ".item {\n  width: 12px;\n  widht: 50px;\n"
        "  color: nope;\n  padding: 4px invalid;\n}",
        &messages);
    assert(messages.count == 3);
    assert(messages.kind[0] == WUI_TK_CSS_DIAG_UNKNOWN_PROPERTY);
    assert(messages.line[0] == 3u && messages.column[0] == 3u);
    assert(!strcmp(messages.property[0], "widht") && !strcmp(messages.value[0], "50px"));
    assert(messages.kind[1] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.line[1] == 4u && !strcmp(messages.property[1], "color"));
    assert(messages.kind[2] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.line[2] == 5u && !strcmp(messages.property[2], "padding"));
    wui_tk_css_style st = resolve_class(&sheet, "item");
    expect_px(st.width, 12.0f);
    assert(!(st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    wui_tk_css_sheet_clear(&sheet);

    assert(wui_tk_css_parse_with_diagnostics(
        &sheet, WUI_TK_LIT(".item { padding: 5px; padding: 1px invalid; }"),
        NULL, NULL) == WUI_TK_OK);
    expect_px(resolve_class(&sheet, "item").padding.edges[0], 5.0f);
    wui_tk_css_sheet_clear(&sheet);

    parse_diag(&sheet, ".item {\n  bad declaration;\n  width: 8px;\n", &messages);
    assert(messages.count == 2);
    assert(messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_SYNTAX);
    assert(messages.line[0] == 2u && messages.column[0] == 3u);
    assert(messages.kind[1] == WUI_TK_CSS_DIAG_INVALID_SYNTAX);
    expect_px(resolve_class(&sheet, "item").width, 8.0f);
    wui_tk_css_sheet_clear(&sheet);

    parse_diag(&sheet, ".item:hovre, .other { color: red; }", &messages);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_UNSUPPORTED_SELECTOR);
    assert(!(resolve_class(&sheet, "item").has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    st = resolve_class(&sheet, "other");
    expect_text(&st, 0xFFFF0000u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_css_parsing(void) {
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ".tab-bar { height: 36px; background: #181825; flex-direction: row;"
        " padding: 4px 8px; gap: 4px; }\n"
        ".tab { background-color: #1e1e2e; color: #a6adc8; border-radius: 6px;"
        " padding: 0 12px; }\n"
        ".tab:hover { background-color: #313244; color: #cdd6f4; }\n"
        ".tab.active { background-color: #45475a; color: #ffffff; }\n");
    assert(wui_tk_css_sheet_rule_count(&sheet) == 4u);

    wui_tk_css_style st = resolve_class(&sheet, "tab-bar");
    expect_px(st.height, 36.0f);
    assert(st.flex_direction == WUI_TK_CSS_FLEX_ROW && st.gap.val == 4.0f);
    expect_bg(&st, 0xFF181825u);
    assert(st.padding.edges[0].val == 4.0f && st.padding.edges[1].val == 8.0f);

    st = resolve_class(&sheet, "tab");
    expect_bg(&st, 0xFF1E1E2Eu);
    assert(st.border_radius.val == 6.0f);

    st = resolve_full(&sheet, "tab", NULL, NULL, WUI_TK_CSS_PSEUDO_HOVER);
    expect_bg(&st, 0xFF313244u);
    expect_text(&st, 0xFFCDD6F4u);

    st = resolve_class(&sheet, "tab active");
    expect_bg(&st, 0xFF45475Au);
    expect_text(&st, 0xFFFFFFFFu);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_nonfinite_declarations_do_not_override(void) {
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ".item { width: 42px; height: 10px; opacity: 0.5; }"
        ".item { width: nan; height: infpx; opacity: NaN; }");
    wui_tk_css_style st = resolve_class(&sheet, "item");
    expect_px(st.width, 42.0f);
    expect_px(st.height, 10.0f);
    assert(st.opacity == 0.5f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_invalid_declarations_do_not_override(void) {
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ".item { width: 42px; height: 10px; min-width: 5px; gap: 2px; background: #123456; }"
        ".item { width: 42pxextra; height: 100xyz; min-width: 20remfoo; gap: 8chbar;"
        " background: not-a-color; }"
        ".item { width: 42furlongs; }.item { width: nonsense; }");
    wui_tk_css_style st = resolve_class(&sheet, "item");
    expect_px(st.width, 42.0f);
    expect_px(st.height, 10.0f);
    expect_px(st.min_width, 5.0f);
    expect_px(st.gap, 2.0f);
    expect_bg(&st, 0xFF123456u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_every_cursor_keyword(void) {
    static const struct { const char *name; int expected; } cursors[] = {
        { "auto", -1 }, { "default", -1 }, { "arrow", -1 }, { "text", -1 }, { "ibeam", -1 },
        { "pointer", -1 }, { "clickable", -1 }, { "link", -1 }, { "hand", -1 },
        { "none", WUI_TK_CURSOR_NONE }, { "crosshair", -1 }, { "move", -1 }, { "grab", -1 },
        { "ew-resize", WUI_TK_CURSOR_RESIZE_EW }, { "ns-resize", WUI_TK_CURSOR_RESIZE_NS },
        { "nwse-resize", WUI_TK_CURSOR_RESIZE_NWSE }, { "nesw-resize", WUI_TK_CURSOR_RESIZE_NESW },
    };
    const size_t count = sizeof(cursors) / sizeof(cursors[0]);
    char css[512];
    int off = 0;
    for (size_t i = 0u; i < count; i++) {
        off += snprintf(css + off, sizeof(css) - (size_t)off, ".k%zu { cursor: %s; }\n", i, cursors[i].name);
    }
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, wui_tk_str_from(css, (size_t)off)) == WUI_TK_OK);
    for (size_t i = 0u; i < count; i++) {
        char cls[16];
        snprintf(cls, sizeof(cls), "k%zu", i);
        wui_tk_css_style st = resolve_class(&sheet, cls);
        assert((st.has_flags & WUI_TK_CSS_HAS_CURSOR) != 0u);
        if (cursors[i].expected >= 0) {
            assert((int)st.cursor == cursors[i].expected);
        }
    }
    wui_tk_css_sheet_clear(&sheet);
}

static void test_tag_selectors_and_specificity(void) {
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        "button { width: 100px; height: 30px; background: #111111; color: #aaaaaa; cursor: pointer; }\n"
        ".primary { background: #222222; color: #ffffff; }\n"
        "#special { width: 200px; background: #333333; }\n");
    assert(wui_tk_css_sheet_rule_count(&sheet) == 3u);

    wui_tk_css_style st = resolve_full(&sheet, NULL, NULL, "button", WUI_TK_CSS_PSEUDO_NONE);
    expect_px(st.width, 100.0f);
    expect_px(st.height, 30.0f);
    expect_bg(&st, 0xFF111111u);
    expect_text(&st, 0xFFAAAAAAu);
    assert((st.has_flags & WUI_TK_CSS_HAS_CURSOR) && st.cursor == WUI_TK_CURSOR_HAND);

    st = resolve_full(&sheet, "primary", NULL, "button", WUI_TK_CSS_PSEUDO_NONE);
    assert(st.width.val == 100.0f && st.height.val == 30.0f);
    expect_bg(&st, 0xFF222222u);
    expect_text(&st, 0xFFFFFFFFu);

    st = resolve_full(&sheet, "primary", "special", "button", WUI_TK_CSS_PSEUDO_NONE);
    assert(st.width.val == 200.0f && st.height.val == 30.0f);
    expect_bg(&st, 0xFF333333u);
    expect_text(&st, 0xFFFFFFFFu);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_transition_duration_parsing(void) {
    static const struct { const char *cls; float ms; } cases[] = {
        { "context-menu", 150.0f }, { "side-menu", 200.0f }, { "other", 300.0f },
    };
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ".context-menu { transition-duration: 150ms; }\n"
        ".side-menu { animation-duration: 0.2s; }\n"
        ".other { transition: opacity 300ms; }\n");
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_css_style st = resolve_class(&sheet, cases[i].cls);
        assert((st.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) &&
               st.transition_duration == cases[i].ms);
    }
    wui_tk_css_sheet_clear(&sheet);
}

static void test_ripple_duration_parsing(void) {
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet, ".tab { ripple-duration: 120ms; transition-duration: 400ms; }");
    wui_tk_css_style st = resolve_class(&sheet, "tab");
    assert((st.has_flags & WUI_TK_CSS_HAS_RIPPLE_DURATION) && st.ripple_duration_ms == 120u);
    assert((st.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) && st.transition_duration == 400.0f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_box_shadow_parsing(void) {
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ".a { box-shadow: 0 2px 6px #0000005A; }.b { box-shadow: 1px 2px; }"
        ".c { box-shadow: none; }.d { box-shadow: 4px; }"
        ".e { box-shadow: 0 2px 6px #0000005A; }.e { box-shadow: none; }");
    wui_tk_css_style st = resolve_class(&sheet, "a");
    assert((st.has_flags & WUI_TK_CSS_HAS_SHADOW) && st.shadow_x.val == 0.0f);
    expect_px(st.shadow_y, 2.0f);
    expect_px(st.shadow_blur, 6.0f);
    assert(wui_tk_color_to_argb32(st.shadow_color) == 0x5A000000u);

    st = resolve_class(&sheet, "b");
    assert((st.has_flags & WUI_TK_CSS_HAS_SHADOW) && st.shadow_blur.unit == WUI_TK_CSS_UNIT_NONE);

    static const char *const no_shadow[] = { "c", "d", "e" };
    for (size_t i = 0u; i < sizeof(no_shadow) / sizeof(no_shadow[0]); i++) {
        assert(!(resolve_class(&sheet, no_shadow[i]).has_flags & WUI_TK_CSS_HAS_SHADOW));
    }
    wui_tk_css_sheet_clear(&sheet);
}

static void test_selector_comment_brace(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages;
    parse_diag(&sheet, ".a, /* {, } */ .b { width: 1px; }", &messages);
    assert(messages.count == 0);
    expect_px(resolve_class(&sheet, "a").width, 1.0f);
    expect_px(resolve_class(&sheet, "b").width, 1.0f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_layout_property_flags(void) {
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet, ".b { flex-direction: column; align-items: center; }"
                        ".j { justify-content: end; }");
    wui_tk_css_style st = resolve_class(&sheet, "b");
    assert((st.has_flags & WUI_TK_CSS_HAS_FLEX_DIRECTION) && st.flex_direction == WUI_TK_CSS_FLEX_COLUMN);
    assert((st.has_flags & WUI_TK_CSS_HAS_ALIGN_ITEMS) && st.align_items == WUI_TK_CSS_ALIGN_CENTER);
    assert(!(st.has_flags & WUI_TK_CSS_HAS_JUSTIFY_CONTENT));

    st = resolve_class(&sheet, "j");
    assert((st.has_flags & WUI_TK_CSS_HAS_JUSTIFY_CONTENT) && st.justify_content == WUI_TK_CSS_JUSTIFY_END);
    assert(!(st.has_flags & (WUI_TK_CSS_HAS_FLEX_DIRECTION | WUI_TK_CSS_HAS_ALIGN_ITEMS)));

    st = resolve_class(&sheet, "unset");
    assert(!(st.has_flags & (WUI_TK_CSS_HAS_FLEX_DIRECTION | WUI_TK_CSS_HAS_ALIGN_ITEMS |
                             WUI_TK_CSS_HAS_JUSTIFY_CONTENT)));
    wui_tk_css_sheet_clear(&sheet);
}

static void test_insets_and_named_colors(void) {
    static const struct { const char *cls; float e[4]; uint32_t fg, bg; } cases[] = {
        { "p1", { 10, 10, 10, 10 }, 0xFFFF0000u, 0u },
        { "p2", { 10, 20, 10, 20 }, 0xFF008000u, 0u },
        { "p3", { 10, 20, 30, 20 }, 0xFF0000FFu, 0u },
        { "p4", { 10, 20, 30, 40 }, 0x00000000u, 0u },
        { "c1", { -1, -1, -1, -1 }, 0xFFA9A9A9u, 0xFFC0C0C0u },
        { "c2", { -1, -1, -1, -1 }, 0xFFA9A9A9u, 0xFF696969u },
    };
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ".p1 { padding: 10px; color: red; }\n"
        ".p2 { padding: 10px 20px; color: green; }\n"
        ".p3 { padding: 10px 20px 30px; color: blue; }\n"
        ".p4 { padding: 10px 20px 30px 40px; color: transparent; }\n"
        ".c1 { color: darkgray; background-color: silver; }\n"
        ".c2 { color: darkgrey; background-color: dimgrey; }\n");
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_css_style st = resolve_class(&sheet, cases[i].cls);
        if (cases[i].e[0] >= 0) {
            for (int k = 0; k < 4; k++) {
                assert(st.padding.edges[k].val == cases[i].e[k]);
            }
        }
        expect_text(&st, cases[i].fg);
        if (cases[i].bg) {
            expect_bg(&st, cases[i].bg);
        }
    }
    wui_tk_css_sheet_clear(&sheet);
}

static void test_property_spellings_share_a_field(void) {
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ".a { background-color: #111111; background: #222222; }"
        ".b { border-width: 3px; border: 5px; }"
        ".c { transition: 250ms; animation-duration: 750ms; }"
        ".d { background: #333333; }.d { background-color: #444444; }");
    wui_tk_css_style st = resolve_class(&sheet, "a");
    expect_bg(&st, 0xFF222222u);
    expect_px(resolve_class(&sheet, "b").border_width, 5.0f);
    st = resolve_class(&sheet, "c");
    assert((st.has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) && st.transition_duration == 750.0f);
    st = resolve_class(&sheet, "d");
    expect_bg(&st, 0xFF444444u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_root_variables_and_var_expansion(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages;
    parse_diag(&sheet,
        ":root {\n  --accent: #3584E4;\n  --derived: var(--accent);\n"
        "  --shadow-c: #0000005A;\n  --radius: 8px;\n}\n"
        ".a, .b { border-radius: var(--radius); box-shadow: 0 2px 6px var(--shadow-c); }\n"
        ".c { color: var(--derived); background: var(--missing, #112233); }\n"
        ".d { color: var(--missing1, var(--missing2, #445566)); }\n"
        ".over { color: var(--accent); color: #123456; }\n"
        ".late { color: var(--late-fg); }\n"
        ":root { --late-fg: #778899; }\n",
        &messages);
    assert(messages.count == 0);

    static const char *const shadowed[] = { "a", "b" };
    for (size_t i = 0u; i < 2u; i++) {
        wui_tk_css_style st = resolve_class(&sheet, shadowed[i]);
        expect_px(st.border_radius, 8.0f);
        assert((st.has_flags & WUI_TK_CSS_HAS_SHADOW) &&
               wui_tk_color_to_argb32(st.shadow_color) == 0x5A000000u &&
               (i != 0u || st.shadow_blur.val == 6.0f));
    }
    wui_tk_css_style st = resolve_class(&sheet, "c");
    expect_text(&st, 0xFF3584E4u);
    expect_bg(&st, 0xFF112233u);
    st = resolve_class(&sheet, "d");
    expect_text(&st, 0xFF445566u);
    st = resolve_class(&sheet, "late");
    expect_text(&st, 0xFF778899u);

    parse_diag(&sheet, ":root { --accent: #ABCDEF; --missing2: #654321; }", &messages);
    assert(messages.count == 0);
    st = resolve_class(&sheet, "c");
    expect_text(&st, 0xFFABCDEFu);
    st = resolve_class(&sheet, "d");
    expect_text(&st, 0xFF654321u);
    st = resolve_class(&sheet, "over");
    expect_text(&st, 0xFF123456u);

    wui_tk_css_sheet_clear(&sheet);
    wui_tk_css_init_default(&sheet);
    parse_diag(&sheet, ":root { --accent: #224466; --surface: #102030; }", &messages);
    assert(messages.count == 0);
    st = resolve_class(&sheet, "label-link");
    expect_text(&st, 0xFF224466u);
    st = resolve_class(&sheet, "context-menu");
    expect_bg(&st, 0xFF102030u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_var_diagnostics_and_guards(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages;
    parse_diag(&sheet,
        ":root { --a: var(--b); --b: var(--a); --self: var(--self); --: #111; width: 10px; }\n"
        ".x { color: #111111; color: var(--missing); }\n"
        ".y { color: var(--a, #999999); }\n"
        ".z { color: var(--self); background: var(--unclosed; }\n"
        ".w { color: var(nodash); width: var(--a); }\n",
        &messages);
    assert(messages.count == 8);
    assert(messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.kind[1] == WUI_TK_CSS_DIAG_UNKNOWN_PROPERTY);
    for (int i = 2; i < 8; i++) {
        assert(messages.kind[i] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    }
    bool found_missing = false;
    for (int i = 0; i < messages.count; i++) {
        found_missing |= messages.line[i] == 2u && !strcmp(messages.value[i], "var(--missing)");
    }
    assert(found_missing);
    wui_tk_css_style st = resolve_class(&sheet, "x");
    expect_text(&st, 0xFF111111u);
    assert(!(resolve_class(&sheet, "y").has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    wui_tk_css_sheet_clear(&sheet);

    parse_diag(&sheet, ":root { --c: #112233; }\n.ok { color: var(--c); }", &messages);
    assert(messages.count == 0);
    parse_diag(&sheet, ":root { --c: bogus; }", &messages);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(!strcmp(messages.property[0], "color") && !strcmp(messages.value[0], "var(--c)"));
    st = resolve_class(&sheet, "ok");
    expect_text(&st, 0xFF112233u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_var_edge_cases(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages;
    wui_tk_css_style st;

    parse_diag(&sheet,
        ":root { --good: #112233; }\n"
        ".keep { color: var(--good); color: var(--missing); }\n"
        ".take { color: var(--good); color: var(--later); }\n"
        ":root { --later: #778899; }\n",
        &messages);
    assert(messages.count == 1 && !strcmp(messages.value[0], "var(--missing)"));
    st = resolve_class(&sheet, "keep");
    expect_text(&st, 0xFF112233u);
    st = resolve_class(&sheet, "take");
    expect_text(&st, 0xFF778899u);
    parse_diag(&sheet, ":root { --good: #445566; }", &messages);
    assert(messages.count == 0);
    st = resolve_class(&sheet, "keep");
    expect_text(&st, 0xFF445566u);
    st = resolve_class(&sheet, "take");
    expect_text(&st, 0xFF778899u);
    wui_tk_css_sheet_clear(&sheet);

    parse_diag(&sheet,
        ":root { --a: 4px; --b: 8px; --c: #112233; }\n"
        ".pad { padding: var(--a) var(--b); }\n.fg { color: var(--c); }\n",
        &messages);
    assert(messages.count == 0);
    parse_diag(&sheet, ":root { --b: bogus; }", &messages);
    assert(messages.count == 1 && !strcmp(messages.property[0], "padding") &&
           !strcmp(messages.value[0], "var(--a) var(--b)"));
    st = resolve_class(&sheet, "pad");
    assert(st.padding.edges[0].val == 4.0f && st.padding.edges[1].val == 8.0f);
    parse_diag(&sheet, ":root { --unrelated: #abcdef; }", &messages);
    assert(messages.count == 0);
    parse_diag(&sheet, ":root { --a: 12px; }", &messages);
    assert(messages.count == 0);
    parse_diag(&sheet, ":root { --a: 6px; --b: 10px; --c: #223344; }", &messages);
    assert(messages.count == 0);
    st = resolve_class(&sheet, "pad");
    assert(st.padding.edges[0].val == 6.0f && st.padding.edges[1].val == 10.0f);
    parse_diag(&sheet, ":root { --a: 14px; --b: nope; }", &messages);
    assert(messages.count == 1 && !strcmp(messages.property[0], "padding"));
    wui_tk_css_sheet_clear(&sheet);

    parse_diag(&sheet,
        ":root { --a: var(--missing); }\n.fb { color: var(--a, var(--a, #112233)); }\n",
        &messages);
    assert(messages.count == 0);
    st = resolve_class(&sheet, "fb");
    expect_text(&st, 0xFF112233u);
    parse_diag(&sheet, ":root { --e: var(--a, var(--e)); }\n.cyc { color: var(--e); }\n", &messages);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(!(resolve_class(&sheet, "cyc").has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    wui_tk_css_sheet_clear(&sheet);

    parse_diag(&sheet,
        ":root {\n  --v0: 1px;\n"
        "  --v1: var(--v0) var(--v0); --v2: var(--v1) var(--v1);\n"
        "  --v3: var(--v2) var(--v2); --v4: var(--v3) var(--v3);\n"
        "  --v5: var(--v4) var(--v4); --v6: var(--v5) var(--v5);\n"
        "  --v7: var(--v6) var(--v6); --v8: var(--v7) var(--v7);\n"
        "  --v9: var(--v8) var(--v8); --v10: var(--v9) var(--v9);\n"
        "  --v11: var(--v10) var(--v10); --v12: var(--v11) var(--v11);\n"
        "  --v13: var(--v12) var(--v12); --v14: var(--v13) var(--v13);\n"
        "  --v15: var(--v14) var(--v14); --v16: var(--v15) var(--v15);\n"
        "  --v17: var(--v16) var(--v16); --v18: var(--v17) var(--v17);\n}\n"
        ".bomb { width: 10px; width: var(--v18); }\n",
        &messages);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    expect_px(resolve_class(&sheet, "bomb").width, 10.0f);
    wui_tk_css_sheet_clear(&sheet);

    parse_diag(&sheet,
        ":root { --a: #112233; }\n.cls { color: var(--a, var(--still-missing)); }\n",
        &messages);
    assert(messages.count == 0);
    st = resolve_class(&sheet, "cls");
    expect_text(&st, 0xFF112233u);
    parse_diag(&sheet, ":root { --a: var(--missing2); }", &messages);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    st = resolve_class(&sheet, "cls");
    expect_text(&st, 0xFF112233u);
    parse_diag(&sheet, ":root { --unrelated: #445566; }", &messages);
    assert(messages.count == 0);
    wui_tk_css_sheet_clear(&sheet);

    wui_tk_css_sheet dst, src;
    parse_sheet(&dst, ":root { --accent: #89b4fa; }");
    parse_sheet(&src, ".panel { color: var(--accent, #000000); }");
    assert(wui_tk_css_sheet_append(&dst, &src) == WUI_TK_OK);
    st = resolve_class(&dst, "panel");
    expect_text(&st, 0xFF89B4FAu);
    wui_tk_css_sheet_clear(&src);
    wui_tk_css_sheet_clear(&dst);
}

static void test_cyclic_variable_diagnostic(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages;
    parse_diag(&sheet,
        ":root { --a: var(--b); }\n:root { --b: var(--a); }\n.x {\n  color: var(--a);\n}\n",
        &messages);
    assert(messages.count == 1 && messages.kind[0] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    assert(messages.line[0] == 4u && messages.column[0] == 3u);
    assert(!strcmp(messages.property[0], "color") && !strcmp(messages.value[0], "var(--a)"));
    assert(!(resolve_class(&sheet, "x").has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    wui_tk_css_sheet_clear(&sheet);
}

static void test_variable_defined_after_its_use(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages;
    parse_diag(&sheet, ".a { width: var(--late); }\n:root { --late: 12px; }\n", &messages);
    assert(messages.count == 0);
    expect_px(resolve_class(&sheet, "a").width, 12.0f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_border_shorthand(void) {
    static const struct { const char *cls; float w; bool has_c; uint32_t c; } cases[] = {
        { "a", 1.0f, true, 0xFFFF0000u }, { "b", 2.0f, true, 0xFF0000FFu },
        { "c", 3.0f, false, 0u }, { "d", 0.0f, false, 0u },
        { "e", 5.0f, true, 0xFF00FF00u }, { "f", 6.0f, true, 0xFF112233u },
        { "g", 7.0f, true, 0xFF445566u }, { "h i", 8.0f, true, 0xFF778899u },
    };
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ".a { border: 1px solid #ff0000; }.b { border: 2px dashed blue; }"
        ".c { border: 3px dotted; }.d { border: none; }"
        ".e { border-width: 4px; border: 5px solid #00ff00; }"
        ".f { border-width: 6px; border: solid #112233; }:root { --bw: 7px; }"
        ".g { border-width: var(--bw); border: solid #445566; }"
        ".h { border-width: 8px; }.i { border: solid #778899; }");
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_css_style st = resolve_class(&sheet, cases[i].cls);
        expect_px(st.border_width, cases[i].w);
        if (cases[i].has_c) {
            expect_border(&st, cases[i].c);
        } else if (cases[i].w == 0.0f) {
            assert(!(st.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR));
        }
    }
    wui_tk_css_sheet_clear(&sheet);
}

/* max-content applies to width and min-width, directly or through var(). Every other length
   property rejects it, as it rejects an unknown keyword, and keeps its earlier value. */
static void test_max_content_keyword(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages;
    parse_diag(&sheet,
        ":root { --fit: max-content; }"
        ".a { width: max-content; min-width:max-content ; }"
        ".b { min-width: 4px; min-width: var(--fit); }"
        ".c { min-width: max-content; min-width: 6px; }",
        &messages);
    assert(messages.count == 0);
    wui_tk_css_style st = resolve_class(&sheet, "a");
    assert(st.width.unit == WUI_TK_CSS_UNIT_MAX_CONTENT);
    assert(st.min_width.unit == WUI_TK_CSS_UNIT_MAX_CONTENT);
    assert(wui_tk_css_value_resolve(st.width, 100.0f, 7.0f, NULL) == 7.0f);
    assert(resolve_class(&sheet, "b").min_width.unit == WUI_TK_CSS_UNIT_MAX_CONTENT);
    expect_px(resolve_class(&sheet, "c").min_width, 6.0f);

    parse_diag(&sheet,
        ".d { max-width: 3px; max-width: max-content; height: max-content; gap: max-content;"
        " padding: max-content; min-width: max-contents; min-width: max-content 2px; }",
        &messages);
    assert(messages.count == 6);
    for (int i = 0; i < messages.count; i++) {
        assert(messages.kind[i] == WUI_TK_CSS_DIAG_INVALID_VALUE);
    }
    st = resolve_class(&sheet, "d");
    expect_px(st.max_width, 3.0f);
    assert(st.height.unit == WUI_TK_CSS_UNIT_AUTO && st.min_width.unit == WUI_TK_CSS_UNIT_AUTO);
    assert(wui_tk_css_parse_value(WUI_TK_LIT("max-content")).unit == WUI_TK_CSS_UNIT_NONE);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_appended_sheet_holds_app_rules(void) {
    static const char *const app_classes[] = {
        "settings-form", "settings-row", "terminal-drop-target",
    };
    wui_tk_css_sheet paper = {0};
    wui_tk_css_init_default(&paper);
    for (size_t i = 0u; i < sizeof(app_classes) / sizeof(app_classes[0]); i++) {
        wui_tk_css_style st = resolve_class(&paper, app_classes[i]);
        assert(!(st.has_flags & (WUI_TK_CSS_HAS_BG_COLOR | WUI_TK_CSS_HAS_TEXT_COLOR |
                                 WUI_TK_CSS_HAS_BORDER_COLOR | WUI_TK_CSS_HAS_CURSOR)));
        assert(st.width.unit == WUI_TK_CSS_UNIT_AUTO);
    }
    wui_tk_css_style st = resolve_class(&paper, "tab-bar");
    assert(st.height.unit == WUI_TK_CSS_UNIT_EM && st.height.val == 2.2f);
    st = resolve_class(&paper, "tab-preview");
    expect_bg(&st, 0xFF1E1E2Eu);

    assert(wui_tk_css_parse(&paper, WUI_TK_LIT(".tab { background: var(--surface); cursor: pointer; }")) == WUI_TK_OK);
    st = resolve_class(&paper, "tab");
    expect_bg(&st, 0xFF1E1E2Eu);
    assert((st.has_flags & WUI_TK_CSS_HAS_CURSOR) && st.cursor == WUI_TK_CURSOR_HAND);
    wui_tk_css_sheet_clear(&paper);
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
    static const struct { const char *text; uint32_t argb; } valid[] = {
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
        "color-mix(#000000, #ffffff)", "color-mix(in hsl, #000000, #ffffff)",
        "color-mix(in srgb, #000000)", "color-mix(in srgb, #000000, #ffffff, #808080)",
        "color-mix(in srgb, #000000 120%, #ffffff)", "color-mix(in srgb, #000000 0%, #ffffff 0%)",
        "color-mix(in srgb, #000000 10% 20%, #ffffff)", "color-mix(in srgb, #000000, #ffffff) x",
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
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ".a { border: 2px solid rgb(1, 2, 3); }"
        ".b { box-shadow: 0 2px 4px color-mix(in srgb, black 50%, transparent); }"
        ".c { border-width: 3px; border: hidden; }");
    wui_tk_css_style st = resolve_class(&sheet, "a");
    expect_px(st.border_width, 2.0f);
    assert(wui_tk_color_to_argb32(st.border_color) == 0xFF010203u);
    st = resolve_class(&sheet, "b");
    assert((st.has_flags & WUI_TK_CSS_HAS_SHADOW) && st.shadow_blur.val == 4.0f &&
           wui_tk_color_to_argb32(st.shadow_color) == 0x80000000u);
    expect_px(resolve_class(&sheet, "c").border_width, 0.0f);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_core_state_colors_follow_theme(void) {
    wui_tk_css_sheet sheet = {0};
    wui_tk_css_init_default(&sheet);
    const uint32_t pressed = WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_ACTIVE;
    assert(wui_tk_color_to_argb32(resolve_full(&sheet, "button", NULL, "button", pressed).bg_color) == 0xFF585B70u);
    assert(wui_tk_color_to_argb32(resolve_full(&sheet, "button", NULL, "button", WUI_TK_CSS_PSEUDO_FOCUS).border_color) == 0xFF45475Au);
    assert(wui_tk_color_to_argb32(resolve_full(&sheet, "button", NULL, "button", WUI_TK_CSS_PSEUDO_FOCUS | WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE).border_color) == 0xFF89B4FAu);
    const uint32_t tab_active_hover = WUI_TK_CSS_PSEUDO_CHECKED | WUI_TK_CSS_PSEUDO_HOVER;
    assert(wui_tk_color_to_argb32(resolve_full(&sheet, "tab", NULL, NULL, tab_active_hover).bg_color) == 0xFF585B70u);
    /* Tabs ripple on press and keep their idle background without a .tab:active rule in core.css. */
    assert(wui_tk_color_to_argb32(resolve_full(&sheet, "tab", NULL, NULL, WUI_TK_CSS_PSEUDO_ACTIVE).bg_color) ==
           wui_tk_color_to_argb32(resolve_full(&sheet, "tab", NULL, NULL, 0u).bg_color));

    /* A theme that sets only base colors derives pressed and active-hover colors from them. */
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(":root { --control-hover-bg: #000000; --fg: #ffffff; }")) == WUI_TK_OK);
    assert(wui_tk_color_to_argb32(resolve_full(&sheet, "button", NULL, "button", pressed).bg_color) == 0xFF242424u);
    assert(wui_tk_color_to_argb32(resolve_full(&sheet, "tab", NULL, NULL, tab_active_hover).bg_color) != 0xFF585B70u);
    wui_tk_css_sheet_clear(&sheet);
}

static void extended_properties_test(void) {
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ".item { font-family: \"DejaVu Sans\", monospace; font-size: 14px;"
        " font-weight: 600; font-style: italic; line-height: 1.5;"
        " overflow: hidden; position: relative; z-index: 7;"
        " top: 2px; right: 3px; bottom: 4px; left: 5px;"
        " padding-top: 1px; padding-right: 2px; padding-bottom: 3px; padding-left: 4px;"
        " margin-top: 5px; margin-right: 6px; margin-bottom: 7px; margin-left: 8px;"
        " border-color: rgb(1, 2, 3); border-width: 1px;"
        " border-top-width: 2px; border-left-width: 4px; }"
        ".alpha { color: rgba(10, 20, 30, 128); }.plain { width: 10px; }");

    wui_tk_css_style st = resolve_class(&sheet, "item");
    assert((st.has_flags & WUI_TK_CSS_HAS_FONT_FAMILY) &&
           !strcmp(st.font_family, "\"DejaVu Sans\", monospace"));
    assert(st.has_flags & WUI_TK_CSS_HAS_FONT_SIZE);
    expect_px(st.font_size, 14.0f);
    assert((st.has_flags & WUI_TK_CSS_HAS_FONT_WEIGHT) && st.font_weight == 600);
    assert((st.has_flags & WUI_TK_CSS_HAS_FONT_STYLE) && st.font_style == WUI_TK_CSS_FONT_ITALIC);
    assert((st.has_flags & WUI_TK_CSS_HAS_LINE_HEIGHT) &&
           st.line_height.unit == WUI_TK_CSS_UNIT_NUMBER && st.line_height.val == 1.5f);
    assert((st.has_flags & (WUI_TK_CSS_HAS_OVERFLOW_X | WUI_TK_CSS_HAS_OVERFLOW_Y)) ==
               (WUI_TK_CSS_HAS_OVERFLOW_X | WUI_TK_CSS_HAS_OVERFLOW_Y) &&
           st.overflow_x == WUI_TK_CSS_OVERFLOW_HIDDEN &&
           st.overflow_y == WUI_TK_CSS_OVERFLOW_HIDDEN);
    assert((st.has_flags & WUI_TK_CSS_HAS_POSITION) && st.position == WUI_TK_CSS_POSITION_RELATIVE);
    assert((st.has_flags & WUI_TK_CSS_HAS_Z_INDEX) && st.z_index == 7);
    for (int k = 0; k < 4; k++) {
        assert(st.inset[k].val == (float)(k + 2));
        assert(st.padding.edges[k].val == (float)(k + 1));
        assert(st.margin.edges[k].val == (float)(k + 5));
    }
    expect_border(&st, 0xFF010203u);

    wui_tk_css_scale_ctx scale = { .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 16.0f };
    static const int want_border[4] = { 2, 1, 1, 4 };
    for (int k = 0; k < 4; k++) {
        assert(wui_tk_css_border_edge(&st, &scale, k) == want_border[k]);
    }
    assert(wui_tk_css_font_size(&st, &scale, 12.0f) == 14.0f);
    assert(wui_tk_css_line_height(&st, &scale, 16.0f) == 21.0f);
    assert(wui_tk_css_font_weight(&st, 400) == 600);
    assert(wui_tk_css_font_style_or(&st, WUI_TK_CSS_FONT_NORMAL) == WUI_TK_CSS_FONT_ITALIC);
    assert(wui_tk_css_overflow_x_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == WUI_TK_CSS_OVERFLOW_HIDDEN);
    assert(wui_tk_css_overflow_y_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == WUI_TK_CSS_OVERFLOW_HIDDEN);
    assert(wui_tk_css_position_or(&st, WUI_TK_CSS_POSITION_STATIC) == WUI_TK_CSS_POSITION_RELATIVE);
    assert(wui_tk_css_inset(&st, 0, &scale, 0) == 2 && wui_tk_css_z_index(&st, 0) == 7);

    st = resolve_class(&sheet, "alpha");
    expect_text(&st, 0x800A141Eu);

    st = resolve_class(&sheet, "plain");
    assert(wui_tk_css_font_size(&st, &scale, 12.0f) == 12.0f);
    assert(wui_tk_css_line_height(&st, &scale, 16.0f) == 16.0f);
    assert(wui_tk_css_font_weight(&st, 400) == 400);
    assert(wui_tk_css_font_style_or(&st, WUI_TK_CSS_FONT_NORMAL) == WUI_TK_CSS_FONT_NORMAL);
    assert(wui_tk_css_overflow_x_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == WUI_TK_CSS_OVERFLOW_VISIBLE);
    assert(wui_tk_css_overflow_y_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == WUI_TK_CSS_OVERFLOW_VISIBLE);
    assert(wui_tk_css_position_or(&st, WUI_TK_CSS_POSITION_STATIC) == WUI_TK_CSS_POSITION_STATIC);
    assert(wui_tk_css_inset(&st, 0, &scale, -1) == -1 && wui_tk_css_z_index(&st, 0) == 0);
    assert(wui_tk_css_border_edge(&st, &scale, 0) == 0);
    wui_tk_css_sheet_clear(&sheet);
}

/* Unitless line-height parses to WUI_TK_CSS_UNIT_NUMBER and percentages stay percentages so
 * the style pass inherits factors as factors and computes percentages to lengths. */
static void test_font_lengths_and_helpers(void) {
    wui_tk_css_sheet sheet;
    parse_sheet(&sheet,
        ":root { --lh: 1.25; }"
        ".number { line-height: 1.5; }.percent { line-height: 150%; }.em { line-height: 1.5em; }"
        ".normal { line-height: normal; }.var { line-height: var(--lh); }"
        ".negative { line-height: -1; }.zero-number { line-height: 0; }"
        ".zero-percent { font-size: 2rem; line-height: 0%; }.zero-em { line-height: 0em; }"
        ".negative-px { line-height: -2px; }.rem { font-size: 2rem; }"
        ".rem-number { font-size: 2rem; line-height: 1.5; }"
        ".rem-percent { font-size: 2rem; line-height: 150%; }"
        ".rem-em { font-size: 2rem; line-height: 1.5em; }"
        ".rem-rem { font-size: 2rem; line-height: 1.5rem; }"
        ".px-line { font-size: 2rem; line-height: 30px; }"
        ".em-size { font-size: 2em; }.percent-size { font-size: 150%; }"
        ".tiny { font-size: 0.25px; }.zero { font-size: 0px; }.huge { font-size: 100000px; }");

    static const struct { const char *cls; wui_tk_css_unit unit; float val; } parsed[] = {
        { "number", WUI_TK_CSS_UNIT_NUMBER, 1.5f },
        { "percent", WUI_TK_CSS_UNIT_PERCENT, 150.0f },
        { "em", WUI_TK_CSS_UNIT_EM, 1.5f },
        { "var", WUI_TK_CSS_UNIT_NUMBER, 1.25f },
    };
    for (size_t i = 0u; i < sizeof(parsed) / sizeof(parsed[0]); i++) {
        wui_tk_css_style st = resolve_class(&sheet, parsed[i].cls);
        assert(st.line_height.unit == (uint32_t)parsed[i].unit && st.line_height.val == parsed[i].val);
    }
    wui_tk_css_style st = resolve_class(&sheet, "normal");
    assert((st.has_flags & WUI_TK_CSS_HAS_LINE_HEIGHT) && st.line_height.unit == WUI_TK_CSS_UNIT_AUTO);
    assert(!(resolve_class(&sheet, "negative").has_flags & WUI_TK_CSS_HAS_LINE_HEIGHT));

    /* cell_h (17) differs from the default font size (13) to catch cell-height resolution bugs. */
    const wui_tk_css_scale_ctx scale = { .dpi_scale = 1.0f, .cell_w = 8.0f, .cell_h = 17.0f };
    const float root = WUI_TK_CSS_DEFAULT_FONT_SIZE;
    st = resolve_class(&sheet, "rem");
    assert(wui_tk_css_font_size(&st, &scale, 10.0f) == 2.0f * root);
    const struct { const char *cls; float expected; } lh_cases[] = {
        { "rem", -1.0f }, { "rem-number", 3.0f * root }, { "rem-percent", 3.0f * root },
        { "rem-em", 3.0f * root }, { "rem-rem", 1.5f * root }, { "px-line", 30.0f },
        { "number", 1.5f * root }, { "normal", -1.0f },
        { "zero-number", -1.0f }, { "zero-percent", -1.0f },
        { "zero-em", -1.0f }, { "negative-px", -1.0f },
    };
    for (size_t i = 0u; i < sizeof(lh_cases) / sizeof(lh_cases[0]); i++) {
        st = resolve_class(&sheet, lh_cases[i].cls);
        if (i >= 8u) {
            assert((st.has_flags & WUI_TK_CSS_HAS_LINE_HEIGHT) != 0u);
        }
        assert(wui_tk_css_line_height(&st, &scale, -1.0f) == lh_cases[i].expected);
    }

    const struct { const char *cls; float expected; } fs_cases[] = {
        { "em-size", 20.0f }, { "percent-size", 15.0f }, { "tiny", 1.0f },
        { "zero", 10.0f }, { "huge", WUI_TK_SCENE_TEXT_MAX_SIZE_PX },
    };
    for (size_t i = 0u; i < sizeof(fs_cases) / sizeof(fs_cases[0]); i++) {
        st = resolve_class(&sheet, fs_cases[i].cls);
        assert(wui_tk_css_font_size(&st, &scale, 10.0f) == fs_cases[i].expected);
    }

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
    css_messages messages;
    parse_diag(&sheet,
        ".one { overflow: auto; }\n"
        ".two { overflow: hidden scroll; }\n"
        ".long { overflow-x: clip; overflow-y: auto; }\n"
        ".mixed { overflow: scroll; overflow-y: visible; }\n"
        ".later { overflow-x: hidden; overflow: auto clip; }\n"
        ".bad { overflow: auto; overflow: sideways; overflow: auto auto auto; overflow-x: auto hidden; overflow-y: nope; }\n"
        ".x { overflow-x: scroll; }\n"
        ".x.y { overflow-y: hidden; }\n",
        &messages);
    assert(messages.count == 4);
    for (int i = 0; i < 4; i++) {
        assert(messages.kind[i] == WUI_TK_CSS_DIAG_INVALID_VALUE && messages.line[i] == 6u);
    }
    assert(!strcmp(messages.property[0], "overflow") && !strcmp(messages.value[0], "sideways"));
    assert(!strcmp(messages.property[1], "overflow"));
    assert(!strcmp(messages.property[2], "overflow-x"));
    assert(!strcmp(messages.property[3], "overflow-y"));

    const uint32_t both = WUI_TK_CSS_HAS_OVERFLOW_X | WUI_TK_CSS_HAS_OVERFLOW_Y;
    static const struct {
        const char *cls;
        wui_tk_css_overflow x, y;
        bool check_both;
    } cases[] = {
        { "one", WUI_TK_CSS_OVERFLOW_AUTO, WUI_TK_CSS_OVERFLOW_AUTO, true },
        { "two", WUI_TK_CSS_OVERFLOW_HIDDEN, WUI_TK_CSS_OVERFLOW_SCROLL, false },
        { "long", WUI_TK_CSS_OVERFLOW_CLIP, WUI_TK_CSS_OVERFLOW_AUTO, false },
        { "mixed", WUI_TK_CSS_OVERFLOW_SCROLL, WUI_TK_CSS_OVERFLOW_VISIBLE, false },
        { "later", WUI_TK_CSS_OVERFLOW_AUTO, WUI_TK_CSS_OVERFLOW_CLIP, false },
        { "bad", WUI_TK_CSS_OVERFLOW_AUTO, WUI_TK_CSS_OVERFLOW_AUTO, true },
        { "x y", WUI_TK_CSS_OVERFLOW_SCROLL, WUI_TK_CSS_OVERFLOW_HIDDEN, false },
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_css_style st = resolve_class(&sheet, cases[i].cls);
        if (cases[i].check_both) {
            assert((st.has_flags & both) == both);
        }
        assert(wui_tk_css_overflow_x_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == cases[i].x);
        assert(wui_tk_css_overflow_y_or(&st, WUI_TK_CSS_OVERFLOW_VISIBLE) == cases[i].y);
    }
    wui_tk_css_style st = resolve_class(&sheet, "x");
    assert((st.has_flags & WUI_TK_CSS_HAS_OVERFLOW_Y) == 0u);
    assert(wui_tk_css_overflow_y_or(&st, WUI_TK_CSS_OVERFLOW_CLIP) == WUI_TK_CSS_OVERFLOW_CLIP);
    wui_tk_css_sheet_clear(&sheet);

    wui_tk_css_sheet base, app = {0};
    parse_sheet(&base, ":root { --scrolling: hidden auto; }");
    assert(wui_tk_css_parse_deferred(&app, WUI_TK_LIT(".pane { overflow: var(--scrolling); }"),
                                     NULL, NULL) == WUI_TK_OK);
    assert(wui_tk_css_sheet_append(&base, &app) == WUI_TK_OK);
    st = resolve_class(&base, "pane");
    assert((st.has_flags & both) == both &&
           st.overflow_x == WUI_TK_CSS_OVERFLOW_HIDDEN &&
           st.overflow_y == WUI_TK_CSS_OVERFLOW_AUTO);
    wui_tk_css_sheet_destroy(&app);
    wui_tk_css_sheet_destroy(&base);

    wui_tk_css_style a = { .has_flags = both, .overflow_x = WUI_TK_CSS_OVERFLOW_AUTO };
    wui_tk_css_style b = { .has_flags = both, .overflow_x = WUI_TK_CSS_OVERFLOW_AUTO,
                           .overflow_y = WUI_TK_CSS_OVERFLOW_SCROLL };
    assert(!wui_tk_css_style_layout_eq(&a, &b));
    b.overflow_y = a.overflow_y;
    assert(wui_tk_css_style_layout_eq(&a, &b));
}

static void test_incremental_line_col_accuracy(void) {
    wui_tk_css_sheet sheet = {0};
    css_messages messages;
    parse_diag(&sheet,
        ".a {\n    color: #112233;\n    bogus-one: 1;\n}\r\n"
        "/* multi-line\n   comment */\n.b { width: 10px; bogus-two: 2; }\n",
        &messages);
    assert(messages.count == 2);
    assert(!strcmp(messages.property[0], "bogus-one") && messages.line[0] == 3u && messages.column[0] == 5u);
    assert(!strcmp(messages.property[1], "bogus-two") && messages.line[1] == 7u && messages.column[1] == 19u);
    wui_tk_css_sheet_clear(&sheet);
}

static void test_oversized_selector_rejected_safely(void) {
    const size_t name_len = 70000u;
    const char *tail = " { color: #ff0000; } .ok { color: #00ff00; }";
    size_t tail_len = strlen(tail);
    char *buf = (char *)malloc(1u + name_len + tail_len + 1u);
    assert(buf != NULL);
    buf[0] = '.';
    memset(buf + 1u, 'a', name_len);
    memcpy(buf + 1u + name_len, tail, tail_len + 1u);

    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, wui_tk_str_from(buf, 1u + name_len + tail_len)) == WUI_TK_OK);
    wui_tk_css_style ok = resolve_class(&sheet, "ok");
    expect_text(&ok, 0xFF00FF00u);
    wui_tk_css_sheet_clear(&sheet);
    free(buf);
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
    test_max_content_keyword();
    test_appended_sheet_holds_app_rules();
    test_core_state_colors_follow_theme();
    test_oversized_selector_rejected_safely();
    wui_tk_css_shutdown();
    printf("PASS: CSS parser tests\n");
    return 0;
}
