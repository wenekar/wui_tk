#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/css.h"

static void parse_css(wui_tk_css_sheet *sheet, const char *css) {
    *sheet = (wui_tk_css_sheet){0};
    assert(wui_tk_css_parse(sheet, wui_tk_cstr(css)) == WUI_TK_OK);
}

static wui_tk_css_style resolve_at(
    const wui_tk_css_sheet *sheet,
    const char *cls,
    unsigned pseudo,
    const wui_tk_css_element *ancestors,
    size_t ancestor_count) {
    const wui_tk_css_element element = { .class_name = wui_tk_cstr(cls) };
    wui_tk_css_style st;
    wui_tk_css_style_resolve_node(sheet, &element, pseudo, ancestors, ancestor_count, &st);
    return st;
}

static wui_tk_css_style resolve_with_ancestors(
    const wui_tk_css_sheet *sheet,
    const char *cls,
    const char *const *ancestor_classes,
    size_t ancestor_count) {
    wui_tk_css_element ancestors[8] = {0};
    assert(ancestor_count <= 8u);
    for (size_t i = 0u; i < ancestor_count; i++) {
        ancestors[i].class_name = wui_tk_cstr(ancestor_classes[i]);
    }
    return resolve_at(sheet, cls, WUI_TK_CSS_PSEUDO_NONE, ancestors, ancestor_count);
}

static void assert_text_color(const wui_tk_css_style *st, uint32_t argb) {
    assert((st->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st->text_color) == argb);
}

static void test_compound_beats_single_both_orders(void) {
    static const struct { const char *css, *cls; uint32_t argb; } cases[] = {
        { ".menu-item.disabled { color: #111111; }.menu-item { color: #222222; }", "menu-item disabled", 0xFF111111u },
        { ".menu-item { color: #222222; }.menu-item.disabled { color: #111111; }", "menu-item disabled", 0xFF111111u },
        { ".menu-item { color: #222222; }.menu-item.disabled { color: #111111; }", "menu-item", 0xFF222222u },
        { ".a { color: #111111; } .b { color: #333333; }", "a b", 0xFF333333u },
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_css_sheet s;
        parse_css(&s, cases[i].css);
        wui_tk_css_style st = resolve_at(&s, cases[i].cls, WUI_TK_CSS_PSEUDO_NONE, NULL, 0u);
        assert_text_color(&st, cases[i].argb);
        wui_tk_css_sheet_clear(&s);
    }
}

static void test_disabled_checked_pseudo(void) {
    static const struct { unsigned pseudo; uint32_t argb; } cases[] = {
        { WUI_TK_CSS_PSEUDO_NONE, 0xFFFFFFFFu }, { WUI_TK_CSS_PSEUDO_DISABLED, 0xFF555555u },
        { WUI_TK_CSS_PSEUDO_CHECKED, 0xFF00FF00u }, { WUI_TK_CSS_PSEUDO_HOVER, 0xFFFFFFFFu },
    };
    wui_tk_css_sheet s;
    parse_css(&s, ".item { color: #ffffff; }.item:disabled { color: #555555; }.item:checked { color: #00ff00; }");
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_css_style st = resolve_at(&s, "item", cases[i].pseudo, NULL, 0u);
        assert_text_color(&st, cases[i].argb);
    }
    wui_tk_css_sheet_clear(&s);
}

static void test_descendant_selectors(void) {
    wui_tk_css_sheet s;
    parse_css(&s, ".menu-item { color: #aaaaaa; }.context-menu .menu-item { color: #bbbbbb; }");
    const char *const menu[] = { "context-menu" };
    const char *const other[] = { "other-root" };
    wui_tk_css_style st = resolve_at(&s, "menu-item", WUI_TK_CSS_PSEUDO_NONE, NULL, 0u);
    assert_text_color(&st, 0xFFAAAAAAu);
    st = resolve_with_ancestors(&s, "menu-item", menu, 1u);
    assert_text_color(&st, 0xFFBBBBBBu);
    st = resolve_with_ancestors(&s, "menu-item", other, 1u);
    assert_text_color(&st, 0xFFAAAAAAu);
    wui_tk_css_sheet_clear(&s);

    parse_css(&s, ".c { width: 1px; } .a .b .c { width: 9px; }");
    static const struct { const char *const chain[3]; size_t len; float width; } chains[] = {
        { { "a", "b" }, 2u, 9.0f }, { { "b", "a" }, 2u, 1.0f }, { { "a", "x", "b" }, 3u, 9.0f },
    };
    for (size_t i = 0u; i < sizeof(chains) / sizeof(chains[0]); i++)
        assert(resolve_with_ancestors(&s, "c", chains[i].chain, chains[i].len).width.val == chains[i].width);
    wui_tk_css_sheet_clear(&s);
}

static void test_ancestor_id_and_tag_match(void) {
    wui_tk_css_sheet s;
    parse_css(&s, ".x { color: #111111; }#panel .x { color: #222222; }"
                  "row .x { color: #333333; }#panel row .x { color: #444444; }");
    const wui_tk_css_element panel = { .id_name = WUI_TK_LIT("panel") };
    const wui_tk_css_element row = { .tag_name = WUI_TK_LIT("row") };
    const wui_tk_css_element column = { .tag_name = WUI_TK_LIT("column") };
    const wui_tk_css_element both[] = { panel, row };
    const struct { const wui_tk_css_element *anc; size_t n; uint32_t argb; } cases[] = {
        { both, 2u, 0xFF444444u }, { &panel, 1u, 0xFF222222u }, { &row, 1u, 0xFF333333u },
        { &column, 1u, 0xFF111111u }, { NULL, 0u, 0xFF111111u },
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_css_style st = resolve_at(&s, "x", WUI_TK_CSS_PSEUDO_NONE, cases[i].anc, cases[i].n);
        assert_text_color(&st, cases[i].argb);
    }
    wui_tk_css_sheet_clear(&s);
}

static void test_deep_tree_matches_root_selector(void) {
    wui_tk_css_sheet s;
    parse_css(&s, "#root .leaf { width: 7px; } .mid .leaf { height: 3px; }");

    enum { DEPTH = 200 };
    static wui_tk_css_element ancestors[DEPTH];
    for (int i = 0; i < DEPTH; i++) {
        ancestors[i].class_name = WUI_TK_LIT("mid");
    }
    ancestors[DEPTH - 1].class_name = (wui_tk_str){0};
    ancestors[0].id_name = WUI_TK_LIT("root");

    wui_tk_css_style st = resolve_at(&s, "leaf", WUI_TK_CSS_PSEUDO_NONE, ancestors, DEPTH);
    assert(st.width.unit == WUI_TK_CSS_UNIT_PX && st.width.val == 7.0f);
    assert(st.height.unit == WUI_TK_CSS_UNIT_PX && st.height.val == 3.0f);

    ancestors[0].id_name = (wui_tk_str){0};
    st = resolve_at(&s, "leaf", WUI_TK_CSS_PSEUDO_NONE, ancestors, DEPTH);
    assert(st.width.unit != WUI_TK_CSS_UNIT_PX);
    assert(st.height.unit == WUI_TK_CSS_UNIT_PX && st.height.val == 3.0f);
    wui_tk_css_sheet_clear(&s);
}

static void test_named_colors(void) {
    wui_tk_css_sheet s;
    parse_css(&s,
        ".a { background: transparent; color: white; border-color: grey; }"
        ".b { background: darkgray; }");
    wui_tk_css_style st = resolve_at(&s, "a", WUI_TK_CSS_PSEUDO_NONE, NULL, 0u);
    assert((st.has_flags & WUI_TK_CSS_HAS_BG_COLOR) && wui_tk_color_to_argb32(st.bg_color) == 0x00000000u);
    assert_text_color(&st, 0xFFFFFFFFu);
    assert((st.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) && wui_tk_color_to_argb32(st.border_color) == 0xFF808080u);
    st = resolve_at(&s, "b", WUI_TK_CSS_PSEUDO_NONE, NULL, 0u);
    assert((st.has_flags & WUI_TK_CSS_HAS_BG_COLOR) && wui_tk_color_to_argb32(st.bg_color) == 0xFFA9A9A9u);
    wui_tk_css_sheet_clear(&s);
}

static void test_truncation_and_overflow_warn_but_survive(void) {
    wui_tk_css_sheet s;
    parse_css(&s,
        ".this-selector-name-is-way-too-long-to-fit { width: 10px; }"
        ".ok { a-property-name-that-is-far-too-long: 1px; unknown-prop: 2px;"
        " color: #123456789012345678901234567890123456789012345678901234567890;"
        " width: 7px; }");
    assert(resolve_at(&s, "ok", WUI_TK_CSS_PSEUDO_NONE, NULL, 0u).width.val == 7.0f);

    enum { RULES = 1000 };
    static char buf[RULES * 32];
    size_t pos = 0u;
    for (int i = 0; i < RULES; i++) {
        int n = snprintf(buf + pos, sizeof(buf) - pos, ".r%04d { width: %dpx; }", i, i);
        assert(n > 0);
        pos += (size_t)n;
    }
    wui_tk_css_sheet big = {0};
    assert(wui_tk_css_parse(&big, wui_tk_str_from(buf, pos)) == WUI_TK_OK);
    assert(resolve_at(&big, "r0999", WUI_TK_CSS_PSEUDO_NONE, NULL, 0u).width.val == 999.0f);

    char sel[256];
    memset(sel, 'x', sizeof(sel));
    sel[0] = '.';
    sel[sizeof(sel) - 1] = '\0';
    char rule[320];
    int rlen = snprintf(rule, sizeof(rule), "%s { width: 3px; }", sel);
    assert(rlen > 0);
    assert(wui_tk_css_parse(&big, wui_tk_str_from(rule, (size_t)rlen)) == WUI_TK_OK);
    assert(resolve_at(&big, sel + 1, WUI_TK_CSS_PSEUDO_NONE, NULL, 0u).width.val == 3.0f);
    wui_tk_css_sheet_clear(&big);
    wui_tk_css_sheet_clear(&s);
}

static void assert_pseudo_widths(
    const char *css,
    const char *cls,
    const unsigned *states,
    size_t count) {
    wui_tk_css_sheet sheet;
    parse_css(&sheet, css);
    for (size_t i = 0u; i < count; i++) {
        wui_tk_css_style st = resolve_at(&sheet, cls, states[i], NULL, 0u);
        assert(st.width.val == (float)(i + 1u));
    }
    wui_tk_css_sheet_clear(&sheet);
}

static void test_combined_radio_states(void) {
    static const unsigned states[] = {
        WUI_TK_CSS_PSEUDO_NONE,
        WUI_TK_CSS_PSEUDO_HOVER,
        WUI_TK_CSS_PSEUDO_CHECKED,
        WUI_TK_CSS_PSEUDO_CHECKED | WUI_TK_CSS_PSEUDO_HOVER,
        WUI_TK_CSS_PSEUDO_CHECKED | WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_ACTIVE,
    };
    assert_pseudo_widths(
        ".radio { width: 1px; } .radio:hover { width: 2px; } "
        ".radio:checked { width: 3px; } .radio:checked:hover { width: 4px; } "
        ".radio:active { width: 5px; }",
        "radio", states, sizeof(states) / sizeof(states[0]));
}

static void test_focus_visible_pseudo(void) {
    static const unsigned states[] = {
        WUI_TK_CSS_PSEUDO_NONE,
        WUI_TK_CSS_PSEUDO_FOCUS,
        WUI_TK_CSS_PSEUDO_FOCUS | WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE,
    };
    assert_pseudo_widths(
        ".x { width: 1px; } .x:focus { width: 2px; } .x:focus-visible { width: 3px; }",
        "x", states, sizeof(states) / sizeof(states[0]));
}

static void test_palette_button_states(void) {
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_from_palette(&sheet, NULL, NULL) == WUI_TK_OK);
    const wui_tk_str variants[] = {{0}, WUI_TK_LIT("primary")};
    const uint32_t states[] = {
        WUI_TK_CSS_PSEUDO_NONE, WUI_TK_CSS_PSEUDO_HOVER,
        WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_ACTIVE,
    };
    for (size_t i = 0; i < sizeof(variants) / sizeof(variants[0]); ++i) {
        wui_tk_css_style style;
        uint32_t backgrounds[3];
        for (size_t j = 0; j < sizeof(states) / sizeof(states[0]); ++j) {
            wui_tk_css_style_resolve(&sheet, variants[i], (wui_tk_str){0},
                WUI_TK_LIT("button"), states[j], &style);
            backgrounds[j] = wui_tk_color_to_argb32(style.bg_color);
        }
        assert(backgrounds[0] != backgrounds[1] && backgrounds[1] != backgrounds[2]);
        wui_tk_css_style_resolve(&sheet, variants[i], (wui_tk_str){0},
            WUI_TK_LIT("button"), WUI_TK_CSS_PSEUDO_FOCUS | WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE, &style);
        assert(style.border_color.a == 255u && style.border_width.val > 0.0f);
        uint32_t ring = wui_tk_color_to_argb32(style.border_color);
        wui_tk_css_style_resolve(&sheet, variants[i], (wui_tk_str){0},
            WUI_TK_LIT("button"), WUI_TK_CSS_PSEUDO_FOCUS, &style);
        assert(wui_tk_color_to_argb32(style.border_color) != ring);
    }
    wui_tk_css_sheet_clear(&sheet);
}

/* Checks a pair of rules in both source orders, in one sheet and in two appended sheets. */
static void expect_winner(
    const char *winner,
    const char *loser,
    bool order_matters,
    const wui_tk_css_element *element,
    unsigned pseudo,
    const wui_tk_css_element *ancestors,
    size_t ancestor_count) {
    for (int winner_first = 0; winner_first < 2; winner_first++) {
        char first[128], second[128], both[256];
        snprintf(first, sizeof(first), "%s { color: %s; }",
                 winner_first ? winner : loser, winner_first ? "#00aa00" : "#aa0000");
        snprintf(second, sizeof(second), "%s { color: %s; }",
                 winner_first ? loser : winner, winner_first ? "#aa0000" : "#00aa00");
        snprintf(both, sizeof(both), "%s\n%s", first, second);
        uint32_t expected = order_matters && winner_first ? 0xFFAA0000u : 0xFF00AA00u;

        wui_tk_css_sheet sheet, app;
        parse_css(&sheet, both);
        wui_tk_css_style st;
        wui_tk_css_style_resolve_node(&sheet, element, pseudo, ancestors, ancestor_count, &st);
        assert_text_color(&st, expected);
        wui_tk_css_sheet_clear(&sheet);

        parse_css(&sheet, first);
        parse_css(&app, second);
        assert(wui_tk_css_sheet_append(&sheet, &app) == WUI_TK_OK);
        wui_tk_css_style_resolve_node(&sheet, element, pseudo, ancestors, ancestor_count, &st);
        assert_text_color(&st, expected);
        wui_tk_css_sheet_clear(&app);
        wui_tk_css_sheet_clear(&sheet);
    }
}

static void test_ancestors_count_toward_specificity(void) {
    const wui_tk_css_element path[] = {
        { .class_name = WUI_TK_LIT("window"), .id_name = WUI_TK_LIT("main") },
        { .class_name = WUI_TK_LIT("toolbar"), .tag_name = WUI_TK_LIT("row") },
    };
    const wui_tk_css_element el = {
        .class_name = WUI_TK_LIT("button active"),
        .id_name = WUI_TK_LIT("save"),
        .tag_name = WUI_TK_LIT("button"),
    };
    static const struct { const char *winner, *loser; bool order_matters; } cases[] = {
        { ".toolbar .button", ".button", false },
        { ".window .toolbar .button", ".toolbar .button", false },
        { ".window .toolbar .button", ".button.active", false },
        { ".toolbar .button.active", ".window .toolbar .button", true },
        { ".toolbar .button", ".button.active", true },
        { "row .button", ".button", false },
        { ".button", "row button", false },
        { ".toolbar button", ".button", false },
        { "#main .button", ".window .toolbar .button.active", false },
        { "#save", ".window .toolbar .button.active", false },
        { "#main #save", "#save", false },
        { ".toolbar #save", "#save", false },
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        expect_winner(cases[i].winner, cases[i].loser, cases[i].order_matters,
                      &el, WUI_TK_CSS_PSEUDO_NONE, path, 2u);
    }

    /* A part in :where() matches and does not count. */
    expect_winner(".button", ":where(.toolbar) .button", true, &el, WUI_TK_CSS_PSEUDO_NONE, path, 2u);
    expect_winner(".button", ":where(#main) .button", true, &el, WUI_TK_CSS_PSEUDO_NONE, path, 2u);
    expect_winner(".button", ":where(.button.active)", false, &el, WUI_TK_CSS_PSEUDO_NONE, path, 2u);
    expect_winner(".window :where(.toolbar) .button", ".button", false,
                  &el, WUI_TK_CSS_PSEUDO_NONE, path, 2u);

    /* The fast path for an element with one class uses the same order. */
    const wui_tk_css_element plain = { .class_name = WUI_TK_LIT("button") };
    expect_winner(".toolbar .button", ".button", false, &plain, WUI_TK_CSS_PSEUDO_NONE, path, 2u);

    /* A pseudo-class does not raise a rule. */
    expect_winner(".toolbar .button", ".button:hover", false,
                  &plain, WUI_TK_CSS_PSEUDO_HOVER, path, 2u);
    expect_winner(".button:hover", ".button", true, &plain, WUI_TK_CSS_PSEUDO_HOVER, path, 2u);
}

static void test_where_matches_like_its_selector(void) {
    static const char *const unsupported[] = {
        ":where(.a, .b) .c { color: #ffffff; }", ":where(.a .b) .c { color: #ffffff; }",
        ":where(.a:hover) .c { color: #ffffff; }", ":where() .c { color: #ffffff; }",
        ":where(.a).b .c { color: #ffffff; }",
    };
    const wui_tk_css_element panel = { .class_name = WUI_TK_LIT("panel open") };
    const wui_tk_css_element other = { .class_name = WUI_TK_LIT("panel") };
    wui_tk_css_sheet sheet;
    parse_css(&sheet, ":where(.panel.open) .c:hover { color: #123456; }");
    wui_tk_css_style st = resolve_at(&sheet, "c", WUI_TK_CSS_PSEUDO_HOVER, &panel, 1u);
    assert_text_color(&st, 0xFF123456u);
    st = resolve_at(&sheet, "c", WUI_TK_CSS_PSEUDO_NONE, &panel, 1u);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) == 0u);
    st = resolve_at(&sheet, "c", WUI_TK_CSS_PSEUDO_HOVER, &other, 1u);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) == 0u);
    wui_tk_css_sheet_clear(&sheet);
    for (size_t i = 0u; i < sizeof(unsupported) / sizeof(unsupported[0]); i++) {
        sheet = (wui_tk_css_sheet){0};
        (void)wui_tk_css_parse(&sheet, wui_tk_cstr(unsupported[i]));
        st = resolve_at(&sheet, "c", WUI_TK_CSS_PSEUDO_HOVER, &panel, 1u);
        assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) == 0u);
        wui_tk_css_sheet_clear(&sheet);
    }
}

/* A disabled menu item stays plain when the keyboard selects it or the pointer presses it. */
static void test_disabled_menu_item_states(void) {
    static const unsigned states[] = {
        WUI_TK_CSS_PSEUDO_FOCUS,
        WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_ACTIVE,
        WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_FOCUS,
    };
    static const char *const classes[] = { "menu-item disabled", "menu-item submenu disabled" };
    const wui_tk_css_element list = { .class_name = WUI_TK_LIT("menu-list") };
    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_init_default(&sheet) == WUI_TK_OK);
    wui_tk_css_style enabled = resolve_at(&sheet, "menu-item", WUI_TK_CSS_PSEUDO_NONE, &list, 1u);
    wui_tk_css_style disabled = resolve_at(&sheet, "menu-item disabled", WUI_TK_CSS_PSEUDO_NONE, &list, 1u);
    uint32_t color = wui_tk_color_to_argb32(disabled.text_color);
    assert(color != wui_tk_color_to_argb32(enabled.text_color));
    for (size_t c = 0u; c < sizeof(classes) / sizeof(classes[0]); c++) {
        for (size_t i = 0u; i < sizeof(states) / sizeof(states[0]); i++) {
            wui_tk_css_style st = resolve_at(&sheet, classes[c], states[i], &list, 1u);
            assert_text_color(&st, color);
            assert(st.bg_color.a == 0u);
        }
    }
    wui_tk_css_sheet_clear(&sheet);
}

int main(void) {
    test_compound_beats_single_both_orders();
    test_ancestors_count_toward_specificity();
    test_where_matches_like_its_selector();
    test_disabled_menu_item_states();
    test_disabled_checked_pseudo();
    test_combined_radio_states();
    test_focus_visible_pseudo();
    test_palette_button_states();
    test_descendant_selectors();
    test_ancestor_id_and_tag_match();
    test_deep_tree_matches_root_selector();
    test_named_colors();
    test_truncation_and_overflow_warn_but_survive();
    printf("PASS: CSS selector tests\n");
    return 0;
}
