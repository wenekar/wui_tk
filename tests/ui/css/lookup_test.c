#include <assert.h>
#include <stdarg.h>
#include <stdio.h>

#include "wui_tk/css.h"
#include "wui_tk/types.h"

#define WIDE_RULES 300
WUI_TK_STATIC_ASSERT(WIDE_RULES % 6 == 0, "wide_rules_divisible_by_6");

static char wide_css[1 << 16];

static wui_tk_css_style resolve(
    const wui_tk_css_sheet *sheet,
    const char *cls,
    const char *id,
    const char *tag,
    unsigned pseudo,
    const char *ancestor) {
    const wui_tk_css_element element = {
        .class_name = wui_tk_cstr(cls),
        .id_name = wui_tk_cstr(id),
        .tag_name = wui_tk_cstr(tag),
    };
    const wui_tk_css_element ancestors = {
        .class_name = wui_tk_cstr(ancestor),
    };
    wui_tk_css_style st;
    wui_tk_css_style_resolve_node(
        sheet, &element, pseudo, ancestor ? &ancestors : NULL,
        ancestor ? 1u : 0u, &st);
    return st;
}

static uint32_t color(
    const wui_tk_css_sheet *sheet,
    const char *cls,
    const char *id,
    const char *tag) {
    wui_tk_css_style st = resolve(sheet, cls, id, tag, 0u, NULL);
    return (st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR)
        ? (wui_tk_color_to_argb32(st.text_color) & 0xFFFFFFu)
        : 0u;
}

static bool px(wui_tk_css_value v, float val) {
    return v.unit == WUI_TK_CSS_UNIT_PX && v.val == val;
}

static void parse(wui_tk_css_sheet *sheet, const char *text) {
    *sheet = (wui_tk_css_sheet){0};
    assert(wui_tk_css_parse(sheet, wui_tk_cstr(text)) == WUI_TK_OK);
}

static void tag_class_id_tiers_test(void) {
    static const struct { const char *cls, *id, *tag; uint32_t c; } cases[] = {
        { "a", "main", "div", 3u }, { "a", NULL, "div", 2u }, { NULL, NULL, "div", 1u },
        { NULL, "main", NULL, 3u }, { "b", "other", "span", 0u },
    };
    wui_tk_css_sheet s;
    parse(&s, "#main { color: #000003; } .a { color: #000002; } div { color: #000001; }");
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++)
        assert(color(&s, cases[i].cls, cases[i].id, cases[i].tag) == cases[i].c);
    wui_tk_css_sheet_clear(&s);
}

static void class_rank_and_source_order_test(void) {
    static const struct { const char *cls; uint32_t c; } cases[] = {
        { "a b", 2u }, { "b a", 2u }, { "a", 1u }, { "a a", 1u }, { "a c", 3u }, { "c a", 3u },
    };
    wui_tk_css_sheet s;
    parse(&s, ".a.b { color: #000002; } .a { color: #000001; }"
              ".c { color: #000003; } .b { gap: 4px; }");
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++)
        assert(color(&s, cases[i].cls, NULL, NULL) == cases[i].c);
    wui_tk_css_style st = resolve(&s, "b", NULL, NULL, 0u, NULL);
    assert(!(st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) && px(st.gap, 4.0f));
    wui_tk_css_sheet_clear(&s);
}

static void groups_merge_in_apply_order_test(void) {
    wui_tk_css_sheet s;
    parse(&s, ".b { color: #000001; } .a { color: #000002; gap: 5px; }"
              ".b { gap: 6px; } div { padding: 1px; } #x { margin: 2px; }");
    wui_tk_css_style st = resolve(&s, "a b", "x", "div", 0u, NULL);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           (wui_tk_color_to_argb32(st.text_color) & 0xFFFFFFu) == 2u);
    assert(px(st.gap, 6.0f));
    assert(px(st.padding.edges[0], 1.0f));
    assert(px(st.margin.edges[0], 2.0f));
    wui_tk_css_sheet_clear(&s);
}

static void keyless_rules_test(void) {
    wui_tk_css_sheet s;
    parse(&s, ". { color: #000009; gap: 9px; } .a { color: #000001; } # { margin: 4px; }");
    assert(color(&s, "a", NULL, NULL) == 1u);
    assert(color(&s, "zzz", NULL, NULL) == 9u);
    assert(color(&s, NULL, NULL, NULL) == 0u);
    assert(px(resolve(&s, "a", NULL, NULL, 0u, NULL).gap, 9.0f));
    assert(px(resolve(&s, NULL, "", NULL, 0u, NULL).margin.edges[0], 4.0f));
    wui_tk_css_sheet_clear(&s);

    parse(&s, ".a { color: #000001; } . { color: #000009; }");
    assert(color(&s, "a", NULL, NULL) == 9u);
    wui_tk_css_sheet_clear(&s);
}

static void appended_sheets_test(void) {
    wui_tk_css_sheet first, second, both = {0};
    parse(&first, ".a { color: #000001; }");
    parse(&second, ".a { color: #000002; } . { gap: 3px; }");
    assert(wui_tk_css_sheet_append(&both, &first) == WUI_TK_OK);
    assert(wui_tk_css_sheet_append(&both, &second) == WUI_TK_OK);
    wui_tk_css_style st = resolve(&both, "a", NULL, NULL, 0u, NULL);
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           (wui_tk_color_to_argb32(st.text_color) & 0xFFFFFFu) == 2u);
    assert(px(st.gap, 3.0f));
    wui_tk_css_sheet_clear(&first);
    wui_tk_css_sheet_clear(&second);
    wui_tk_css_sheet_clear(&both);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void append_rule(size_t *len, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(wide_css + *len, sizeof(wide_css) - *len, fmt, ap);
    va_end(ap);
    assert(n > 0 && (size_t)n < sizeof(wide_css) - *len);
    *len += (size_t)n;
}

static void wide_sheet_mixed_selectors_test(void) {
    size_t len = 0u;
    append_rule(&len, ". { margin: %dpx; } div { padding: %dpx; }", 7, 3);
    append_rule(&len, "#w { border-width: %dpx; } .menu .k { border-radius: %dpx; }", 2, 6);
    for (int i = 0; i < WIDE_RULES; i++) {
        const char *sel = i % 3 == 0 ? ".k" : i % 3 == 1 ? ".k.j" : ".k:hover";
        append_rule(&len, "%s { gap: %dpx; color: #%06x; }", sel, i, i + 1);
    }
    append_rule(&len, ". { gap: %dpx; border-width: %dpx; }", 1000, 1);

    wui_tk_css_sheet s;
    parse(&s, wide_css);
    int last_k = WIDE_RULES - 3;
    int last_kj = WIDE_RULES - 2;
    int last_hover = WIDE_RULES - 1;

    wui_tk_css_style st = resolve(&s, "k", "w", "div", 0u, NULL);
    assert(px(st.gap, 1000.0f));
    assert((st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) &&
           (wui_tk_color_to_argb32(st.text_color) & 0xFFFFFFu) == (uint32_t)last_k + 1u);
    assert(px(st.margin.edges[0], 7.0f));
    assert(px(st.padding.edges[0], 3.0f));
    assert(px(st.border_width, 2.0f));
    assert(st.border_radius.unit != WUI_TK_CSS_UNIT_PX);

    st = resolve(&s, "k j", NULL, NULL, 0u, NULL);
    assert(px(st.gap, (float)last_kj));
    assert((wui_tk_color_to_argb32(st.text_color) & 0xFFFFFFu) == (uint32_t)last_kj + 1u);
    assert(px(st.border_width, 1.0f));

    st = resolve(&s, "j k", NULL, NULL, 0u, NULL);
    assert(px(st.gap, (float)last_kj));

    st = resolve(&s, "k", NULL, NULL, WUI_TK_CSS_PSEUDO_HOVER, NULL);
    assert(px(st.gap, 1000.0f));
    assert((wui_tk_color_to_argb32(st.text_color) & 0xFFFFFFu) == (uint32_t)last_hover + 1u);

    st = resolve(&s, "k", NULL, NULL, 0u, "menu");
    assert(px(st.border_radius, 6.0f));

    st = resolve(&s, "j", NULL, NULL, 0u, NULL);
    assert(px(st.gap, 1000.0f) && !(st.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR));
    wui_tk_css_sheet_clear(&s);
}

static void wide_sheet_two_classes_test(void) {
    size_t len = 0u;
    for (int i = 0; i < WIDE_RULES; i++) {
        append_rule(&len, "%s { gap: %dpx; }", i % 2 ? ".q" : ".p", i);
    }

    wui_tk_css_sheet s;
    parse(&s, wide_css);
    assert(px(resolve(&s, "p q", NULL, NULL, 0u, NULL).gap, (float)(WIDE_RULES - 1)));
    assert(px(resolve(&s, "q p", NULL, NULL, 0u, NULL).gap, (float)(WIDE_RULES - 1)));
    assert(px(resolve(&s, "p", NULL, NULL, 0u, NULL).gap, (float)(WIDE_RULES - 2)));
    wui_tk_css_sheet_clear(&s);
}

int main(void) {
    tag_class_id_tiers_test();
    class_rank_and_source_order_test();
    groups_merge_in_apply_order_test();
    keyless_rules_test();
    appended_sheets_test();
    wide_sheet_mixed_selectors_test();
    wide_sheet_two_classes_test();
    puts("PASS: css sheet lookup");
    return 0;
}
