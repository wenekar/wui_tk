#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wui_tk/css.h"

static void test_compound_beats_single_both_orders(void) {
    wui_tk_css_sheet s1 = {0}, s2 = {0};
    assert(wui_tk_css_parse(&s1, WUI_TK_LIT(
        ".menu-item.disabled { color: #111111; }.menu-item { color: #222222; }")) == WUI_TK_OK);
    assert(wui_tk_css_parse(&s2, WUI_TK_LIT(
        ".menu-item { color: #222222; }.menu-item.disabled { color: #111111; }")) == WUI_TK_OK);
    wui_tk_css_style st;
    wui_tk_css_style_resolve(
        &s1, WUI_TK_LIT("menu-item disabled"), ((wui_tk_str){0}), ((wui_tk_str){0}),
        WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF111111u);
    wui_tk_css_style_resolve(
        &s2, WUI_TK_LIT("menu-item disabled"), ((wui_tk_str){0}), ((wui_tk_str){0}),
        WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           wui_tk_color_to_argb32(st.text_color) == 0xFF111111u);
    wui_tk_css_style_resolve(
        &s2, WUI_TK_LIT("menu-item"), ((wui_tk_str){0}), ((wui_tk_str){0}),
        WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFF222222u);
    wui_tk_css_sheet s3 = {0};
    assert(wui_tk_css_parse(&s3, WUI_TK_LIT(
        ".a { color: #111111; } .b { color: #333333; }")) == WUI_TK_OK);
    wui_tk_css_style_resolve(
        &s3, WUI_TK_LIT("a b"), ((wui_tk_str){0}), ((wui_tk_str){0}),
        WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFF333333u);
    wui_tk_css_sheet_clear(&s3);
    wui_tk_css_sheet_clear(&s2);
    wui_tk_css_sheet_clear(&s1);
}

static void test_disabled_checked_pseudo(void) {
    wui_tk_css_sheet s = {0};
    assert(wui_tk_css_parse(&s, WUI_TK_LIT(
        ".item { color: #ffffff; }"
        ".item:disabled { color: #555555; }"
        ".item:checked { color: #00ff00; }")) == WUI_TK_OK);
    wui_tk_css_style st;
    wui_tk_css_style_resolve(&s, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFFFFFFFFu);
    wui_tk_css_style_resolve(&s, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_DISABLED, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFF555555u);
    wui_tk_css_style_resolve(&s, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_CHECKED, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFF00FF00u);
    wui_tk_css_style_resolve(&s, WUI_TK_LIT("item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_HOVER, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFFFFFFFFu);
    wui_tk_css_sheet_clear(&s);
}

static wui_tk_css_style resolve_with_ancestors(
    const wui_tk_css_sheet *sheet,
    const char *cls,
    const char *id,
    const char *tag,
    unsigned pseudo,
    const char *const *ancestor_classes,
    size_t ancestor_count) {
    wui_tk_css_element element = {
        .class_name = wui_tk_cstr(cls),
        .id_name = wui_tk_cstr(id),
        .tag_name = wui_tk_cstr(tag),
    };
    wui_tk_css_element ancestors[8] = {0};
    assert(ancestor_count <= 8u);
    for (size_t i = 0u; i < ancestor_count; i++) {
        ancestors[i].class_name = wui_tk_cstr(ancestor_classes[i]);
    }
    wui_tk_css_style st;
    wui_tk_css_style_resolve_node(sheet, &element, pseudo, ancestors, ancestor_count, &st);
    return st;
}

static void test_descendant_selectors(void) {
    wui_tk_css_sheet s = {0};
    assert(wui_tk_css_parse(&s, WUI_TK_LIT(
        ".menu-item { color: #aaaaaa; }"
        ".context-menu .menu-item { color: #bbbbbb; }")) == WUI_TK_OK);
    wui_tk_css_style st;
    wui_tk_css_style_resolve(&s, WUI_TK_LIT("menu-item"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFFAAAAAAu);
    const char *const menu[] = { "context-menu" };
    st = resolve_with_ancestors(&s, "menu-item", NULL, NULL, WUI_TK_CSS_PSEUDO_NONE, menu, 1u);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFFBBBBBBu);
    const char *const other[] = { "other-root" };
    st = resolve_with_ancestors(&s, "menu-item", NULL, NULL, WUI_TK_CSS_PSEUDO_NONE, other, 1u);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFFAAAAAAu);

    wui_tk_css_sheet s2 = {0};
    assert(wui_tk_css_parse(&s2, WUI_TK_LIT(".c { width: 1px; } .a .b .c { width: 9px; }")) == WUI_TK_OK);
    const char *const near_nested[] = { "a", "b" };
    st = resolve_with_ancestors(&s2, "c", NULL, NULL, WUI_TK_CSS_PSEUDO_NONE, near_nested, 2u);
    assert(st.width.val == 9.0f);
    const char *const wrong_order[] = { "b", "a" };
    st = resolve_with_ancestors(&s2, "c", NULL, NULL, WUI_TK_CSS_PSEUDO_NONE, wrong_order, 2u);
    assert(st.width.val == 1.0f);
    const char *const spaced[] = { "a", "x", "b" };
    st = resolve_with_ancestors(&s2, "c", NULL, NULL, WUI_TK_CSS_PSEUDO_NONE, spaced, 3u);
    assert(st.width.val == 9.0f);
    wui_tk_css_sheet_clear(&s2);
    wui_tk_css_sheet_clear(&s);
}

static void test_ancestor_id_and_tag_match(void) {
    wui_tk_css_sheet s = {0};
    assert(wui_tk_css_parse(&s, WUI_TK_LIT(
        ".x { color: #111111; }"
        "#panel .x { color: #222222; }"
        "row .x { color: #333333; }"
        "#panel row .x { color: #444444; }")) == WUI_TK_OK);

    wui_tk_css_element element = { .class_name = WUI_TK_LIT("x") };
    wui_tk_css_style st;
    const wui_tk_css_element panel = { .id_name = WUI_TK_LIT("panel") };
    const wui_tk_css_element row = { .tag_name = WUI_TK_LIT("row") };
    const wui_tk_css_element both[] = { panel, row };
    wui_tk_css_style_resolve_node(&s, &element, WUI_TK_CSS_PSEUDO_NONE, both, 2u, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFF444444u);
    wui_tk_css_style_resolve_node(&s, &element, WUI_TK_CSS_PSEUDO_NONE, &panel, 1u, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFF222222u);
    wui_tk_css_style_resolve_node(&s, &element, WUI_TK_CSS_PSEUDO_NONE, &row, 1u, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFF333333u);
    const wui_tk_css_element column = { .tag_name = WUI_TK_LIT("column") };
    wui_tk_css_style_resolve_node(&s, &element, WUI_TK_CSS_PSEUDO_NONE, &column, 1u, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFF111111u);
    wui_tk_css_style_resolve_node(&s, &element, WUI_TK_CSS_PSEUDO_NONE, NULL, 0u, &st);
    assert(wui_tk_color_to_argb32(st.text_color) == 0xFF111111u);
    wui_tk_css_sheet_clear(&s);
}

static void test_deep_tree_matches_root_selector(void) {
    wui_tk_css_sheet s = {0};
    assert(wui_tk_css_parse(&s, WUI_TK_LIT(
        "#root .leaf { width: 7px; } .mid .leaf { height: 3px; }")) == WUI_TK_OK);

    enum { DEPTH = 200 };
    static wui_tk_css_element ancestors[DEPTH];
    for (int i = 0; i < DEPTH; i++) {
        ancestors[i].class_name = WUI_TK_LIT("mid");
    }
    ancestors[DEPTH - 1].class_name = ((wui_tk_str){0});
    ancestors[0].id_name = WUI_TK_LIT("root");

    wui_tk_css_element leaf = { .class_name = WUI_TK_LIT("leaf") };
    wui_tk_css_style st;
    wui_tk_css_style_resolve_node(&s, &leaf, WUI_TK_CSS_PSEUDO_NONE, ancestors, DEPTH, &st);
    assert(st.width.unit == WUI_TK_CSS_UNIT_PX && st.width.val == 7.0f);
    assert(st.height.unit == WUI_TK_CSS_UNIT_PX && st.height.val == 3.0f);

    ancestors[0].id_name = ((wui_tk_str){0});
    wui_tk_css_style_resolve_node(&s, &leaf, WUI_TK_CSS_PSEUDO_NONE, ancestors, DEPTH, &st);
    assert(st.width.unit != WUI_TK_CSS_UNIT_PX);
    assert(st.height.unit == WUI_TK_CSS_UNIT_PX && st.height.val == 3.0f);
    wui_tk_css_sheet_clear(&s);
}

static void test_named_colors(void) {
    wui_tk_css_sheet s = {0};
    assert(wui_tk_css_parse(&s, WUI_TK_LIT(
        ".a { background: transparent; color: white; border-color: grey; }"
        ".b { background: darkgray; }")) == WUI_TK_OK);
    wui_tk_css_style st;
    wui_tk_css_style_resolve(&s, WUI_TK_LIT("a"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_BG_COLOR) && wui_tk_color_to_argb32(st.bg_color) == 0x00000000u);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) && wui_tk_color_to_argb32(st.text_color) == 0xFFFFFFFFu);
    assert((st.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) && wui_tk_color_to_argb32(st.border_color) == 0xFF808080u);
    wui_tk_css_style_resolve(&s, WUI_TK_LIT("b"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert((st.has_flags & WUI_TK_CSS_HAS_BG_COLOR) && wui_tk_color_to_argb32(st.bg_color) == 0xFFA9A9A9u);
    wui_tk_css_sheet_clear(&s);
}

static void test_truncation_and_overflow_warn_but_survive(void) {
    wui_tk_css_sheet s = {0};
    assert(wui_tk_css_parse(&s, WUI_TK_LIT(
        ".this-selector-name-is-way-too-long-to-fit { width: 10px; }"
        ".ok { a-property-name-that-is-far-too-long: 1px; unknown-prop: 2px;"
        " color: #123456789012345678901234567890123456789012345678901234567890;"
        " width: 7px; }")) == WUI_TK_OK);
    wui_tk_css_style st;
    wui_tk_css_style_resolve(&s, WUI_TK_LIT("ok"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(st.width.val == 7.0f);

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
    wui_tk_css_style_resolve(&big, WUI_TK_LIT("r0999"), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(st.width.val == 999.0f);

    char sel[256];
    memset(sel, 'x', sizeof(sel));
    sel[0] = '.';
    sel[sizeof(sel) - 1] = '\0';
    char rule[320];
    int rlen = snprintf(rule, sizeof(rule), "%s { width: 3px; }", sel);
    assert(rlen > 0);
    assert(wui_tk_css_parse(&big, wui_tk_str_from(rule, (size_t)rlen)) == WUI_TK_OK);
    wui_tk_css_style_resolve(&big, wui_tk_cstr(sel + 1), ((wui_tk_str){0}), ((wui_tk_str){0}), WUI_TK_CSS_PSEUDO_NONE, &st);
    assert(st.width.val == 3.0f);
    wui_tk_css_sheet_clear(&big);
    wui_tk_css_sheet_clear(&s);
}

int main(void) {
    test_compound_beats_single_both_orders();
    test_disabled_checked_pseudo();
    test_descendant_selectors();
    test_ancestor_id_and_tag_match();
    test_deep_tree_matches_root_selector();
    test_named_colors();
    test_truncation_and_overflow_warn_but_survive();
    printf("PASS: CSS selector tests\n");
    return 0;
}
