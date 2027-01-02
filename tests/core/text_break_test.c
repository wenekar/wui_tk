/* Ported UAX#29 text segmentation, cluster width, line break, and click-offset tests. */

#include "wui_tk/unicode.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static size_t gnext(const char *s, size_t len, size_t pos) {
    return wui_tk_utf8_next_grapheme(wui_tk_str_from(s, len), pos);
}

static size_t gprev(const char *s, size_t len, size_t pos) {
    return wui_tk_utf8_prev_grapheme(wui_tk_str_from(s, len), pos);
}

/* Family ZWJ sequence: Man + ZWJ + Woman + ZWJ + Girl (18 bytes) */
static const char family[] =
    "\xF0\x9F\x91\xA8\xE2\x80\x8D"
    "\xF0\x9F\x91\xA9\xE2\x80\x8D"
    "\xF0\x9F\x91\xA7";

struct span {
    size_t start;
    size_t end;
    bool is_word;
};

#define MAX_SPANS 64

struct span_list {
    struct span items[MAX_SPANS];
    size_t count;
    size_t limit;
};

static bool collect_grapheme(size_t start, size_t end, void *userdata) {
    struct span_list *list = (struct span_list *)userdata;
    assert(list->count < MAX_SPANS);
    list->items[list->count++] = (struct span){ .start = start, .end = end };
    return !list->limit || list->count < list->limit;
}

static bool collect_word(size_t start, size_t end, bool is_word, void *userdata) {
    struct span_list *list = (struct span_list *)userdata;
    assert(list->count < MAX_SPANS);
    list->items[list->count++] = (struct span){
        .start = start, .end = end, .is_word = is_word,
    };
    return !list->limit || list->count < list->limit;
}

static void check_graphemes(const char *s, const size_t *bounds, size_t n_bounds) {
    size_t len = strlen(s);
    struct span_list list = {0};
    wui_tk_utf8_each_grapheme(wui_tk_str_from(s, len), collect_grapheme, &list);
    assert(list.count == n_bounds);

    size_t prev_end = 0;
    for (size_t i = 0; i < n_bounds; i++) {
        assert(list.items[i].start == prev_end);
        assert(list.items[i].end == bounds[i]);
        int width = wui_tk_utf8_run_cells(wui_tk_str_from(s + prev_end, bounds[i] - prev_end));
        for (size_t mid = prev_end; mid < bounds[i]; mid++) {
            assert(gnext(s, len, mid) == bounds[i]);
            assert(gprev(s, len, mid + 1u) == prev_end);
            size_t start, end;
            wui_tk_utf8_grapheme_range(wui_tk_str_from(s, len), mid, &start, &end);
            assert(start == prev_end && end == bounds[i]);
            int cells;
            assert(wui_tk_utf8_cluster_next(wui_tk_str_from(s, len), mid, &cells) == bounds[i]);
            assert(cells == width);
        }
        prev_end = bounds[i];
    }
    assert(prev_end == len);
    assert(gnext(s, len, len) == len);
    assert(gnext(s, len, len + 5) == len);
    assert(gprev(s, len, 0) == 0);
    assert(gprev(s, len, len + 5) == list.items[n_bounds - 1].start);
}

static void check_words(const char *s, const struct span *expected, size_t n) {
    size_t len = strlen(s);
    struct span_list list = {0};
    wui_tk_utf8_each_word(wui_tk_str_from(s, len), collect_word, &list);
    assert(list.count == n);
    for (size_t i = 0; i < n; i++) {
        assert(list.items[i].start == expected[i].start);
        assert(list.items[i].end == expected[i].end);
        assert(list.items[i].is_word == expected[i].is_word);
    }
}

static void test_empty_and_null(void) {
    const char *poison = (const char *)(uintptr_t)0x1u;
    wui_tk_str empty_poison = wui_tk_str_from(poison, 0u);
    struct span_list list = {0};
    wui_tk_utf8_each_grapheme(wui_tk_str_from(NULL, 0u), collect_grapheme, &list);
    wui_tk_utf8_each_grapheme(wui_tk_str_from("abc", 0u), collect_grapheme, &list);
    wui_tk_utf8_each_word(wui_tk_str_from(NULL, 0u), collect_word, &list);
    wui_tk_utf8_each_word(wui_tk_str_from("abc", 0u), collect_word, &list);
    assert(list.count == 0);

    assert(gnext(NULL, 0, 0) == 0);
    assert(gnext("abc", 0, 2) == 0);
    assert(gprev(NULL, 0, 0) == 0);
    assert(gprev("abc", 0, 2) == 0);
    assert(wui_tk_utf8_prev_word(wui_tk_str_from("abc", 0u), 0u) == 0u);

    uint32_t cp = 123u;
    int32_t cells = 99;
    assert(wui_tk_utf8_run_next(empty_poison, &cp, &cells) == 0);
    assert(cp == 0u && cells == 0);
    assert(wui_tk_utf8_run_cells(empty_poison) == 0);
    assert(wui_tk_utf8_offset_at_x(empty_poison, 20, 10) == 0u);
    assert(wui_tk_utf8_clamp_boundary(empty_poison, 5u) == 0u);
}

static void test_grapheme_ascii_and_crlf(void) {
    check_graphemes("a\r\nb", (const size_t[]){ 1, 3, 4 }, 3);
    check_graphemes("\r\n\n\r", (const size_t[]){ 2, 3, 4 }, 3);

    const char nul_str[] = "a\0b";
    struct span_list list = {0};
    wui_tk_utf8_each_grapheme(wui_tk_str_from(nul_str, 3u), collect_grapheme, &list);
    assert(list.count == 3);
    assert(list.items[0].start == 0 && list.items[0].end == 1);
    assert(list.items[1].start == 1 && list.items[1].end == 2);
    assert(list.items[2].start == 2 && list.items[2].end == 3);
}

static void test_grapheme_combining_and_hangul(void) {
    check_graphemes("\xE0\xB5\x8E" "AB", (const size_t[]){ 4, 5 }, 2);
    check_graphemes("e\xCC\x81\xCC\xA7x", (const size_t[]){ 5, 6 }, 2);
    check_graphemes("\xE1\x84\x80\xE1\x85\xA1\xE1\x86\xA8"
                    "\xEA\xB0\x80\xE1\x86\xA8",
                    (const size_t[]){ 9, 15 }, 2);
}

static void test_grapheme_emoji_zwj_and_flags(void) {
    check_graphemes("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD!",
                    (const size_t[]){ 8, 9 }, 2);
    check_graphemes(family, (const size_t[]){ 18 }, 1);
    check_graphemes("\xF0\x9F\x91\xA8\xCC\x80\xE2\x80\x8D\xF0\x9F\x91\xA9",
                    (const size_t[]){ 13 }, 1);
    check_graphemes("\xF0\x9F\x91\xA8\xE2\x80\x8D\xCC\x80\xF0\x9F\x91\xA9",
                    (const size_t[]){ 9, 13 }, 2);

    const char *flags =
        "\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5"
        "\xF0\x9F\x87\xBA\xF0\x9F\x87\xB8"
        "\xF0\x9F\x87\xAB";
    check_graphemes(flags, (const size_t[]){ 8, 16, 20 }, 3);
    check_graphemes("\xF0\x9F\x87\xAF\xCC\x80\xF0\x9F\x87\xB5\xF0\x9F\x87\xBA",
                    (const size_t[]){ 6, 14 }, 2);
}

static void test_grapheme_indic_conjuncts(void) {
    check_graphemes("\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xB7",
                    (const size_t[]){ 9 }, 1);
    check_graphemes("\xE0\xA4\x95\xE0\xA4\xBC\xE0\xA5\x8D"
                    "\xE0\xA4\xB7\xE0\xA5\x8D\xE0\xA4\xA4",
                    (const size_t[]){ 18 }, 1);
    check_graphemes("\xE0\xA4\x95\xE0\xA5\x8D\xE2\x80\x8D\xE0\xA4\xB7",
                    (const size_t[]){ 12 }, 1);
    check_graphemes("\xE0\xA4\x95\xE0\xA5\x8D \xE0\xA4\xB7",
                    (const size_t[]){ 6, 7, 10 }, 3);
}

static void test_word_breaks(void) {
    check_words("foo  bar_baz qux", (const struct span[]){
        { 0, 3, true },
        { 3, 5, false },
        { 5, 12, true },
        { 12, 13, false },
        { 13, 16, true },
    }, 5);

    check_words("3.14 1,000 don't 'hi'", (const struct span[]){
        { 0, 4, true },
        { 4, 5, false },
        { 5, 10, true },
        { 10, 11, false },
        { 11, 16, true },
        { 16, 17, false },
        { 17, 18, false },
        { 18, 20, true },
        { 20, 21, false },
    }, 9);

    check_words("_ _a1", (const struct span[]){
        { 0, 1, false },
        { 1, 2, false },
        { 2, 5, true },
    }, 3);

    const char *heb = "\xD7\x90' \xD7\x90\"\xD7\x91 \xD7\x90\"";
    check_words(heb, (const struct span[]){
        { 0, 3, true },
        { 3, 4, false },
        { 4, 9, true },
        { 9, 10, false },
        { 10, 12, true },
        { 12, 13, false },
    }, 6);

    const char *cjk = "\xE3\x82\xAB\xE3\x82\xBF \xE6\xBC\xA2\xE3\x81\x82 \xF0\x9F\x98\x80";
    check_words(cjk, (const struct span[]){
        { 0, 6, true },
        { 6, 7, false },
        { 7, 10, true },
        { 10, 13, true },
        { 13, 14, false },
        { 14, 18, false },
    }, 6);

    check_words("\xF0\x9F\x87\xAF\xCC\x80\xF0\x9F\x87\xB5 \xCC\x80 ",
                (const struct span[]){
        { 0, 10, false },
        { 10, 13, false },
        { 13, 14, false },
    }, 3);
}

static void test_invalid_utf8_and_early_stop(void) {
    const char bad[] = "\xff\x80" "a" "\xc3" "b";
    struct span_list g = {0};
    wui_tk_utf8_each_grapheme(wui_tk_str_from(bad, sizeof(bad) - 1u), collect_grapheme, &g);
    assert(g.count == 5);
    assert(gnext(bad, sizeof(bad) - 1u, 0) == 1);
    assert(gprev(bad, sizeof(bad) - 1u, 5) == 4);

    uint32_t cp = 0u;
    int32_t cells = 0;
    assert(wui_tk_utf8_run_next(wui_tk_str_from(bad, sizeof(bad) - 1u), &cp, &cells) == 1);
    assert(cp == 0xFFFDu && cells == 1);
    assert(wui_tk_utf8_run_next(WUI_TK_LIT("\n"), &cp, &cells) == 1);
    assert(cp == 0xFFFDu && cells == 1);

    struct span_list w = { .limit = 1 };
    wui_tk_utf8_each_word(WUI_TK_LIT("one two three"), collect_word, &w);
    assert(w.count == 1 && w.items[0].start == 0 && w.items[0].end == 3);

    struct span_list gl = { .limit = 2 };
    wui_tk_utf8_each_grapheme(WUI_TK_LIT("abcd"), collect_grapheme, &gl);
    assert(gl.count == 2 && gl.items[1].end == 2);
}

static void test_cluster_next_and_fit(void) {
    int cells = -1;

    size_t next = wui_tk_utf8_cluster_next(WUI_TK_LIT("ab"), 0u, &cells);
    assert(next == 1u && cells == 1);

    next = wui_tk_utf8_cluster_next(WUI_TK_LIT("e\xCC\x81x"), 0u, &cells);
    assert(next == 3u && cells == 1);

    next = wui_tk_utf8_cluster_next(wui_tk_str_from(family, 18u), 0u, &cells);
    assert(next == 18u);
    assert(cells == wui_tk_utf8_run_cells(wui_tk_str_from(family, 18u)));

    const char flag[] = "\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5";
    next = wui_tk_utf8_cluster_next(wui_tk_str_from(flag, 8u), 0u, &cells);
    assert(next == 8u);

    next = wui_tk_utf8_cluster_next(WUI_TK_LIT("ab"), 2u, &cells);
    assert(next == 2u && cells == 0);
    next = wui_tk_utf8_cluster_next(WUI_TK_LIT("ab"), 9u, &cells);
    assert(next == 2u && cells == 0);

    assert(wui_tk_utf8_fit_cells(WUI_TK_LIT("hello"), 3) == 3u);
    assert(wui_tk_utf8_fit_cells(WUI_TK_LIT("hello"), 0) == 0u);
    assert(wui_tk_utf8_fit_cells(WUI_TK_LIT("e\xCC\x81x"), 1) == 3u);

    const char flag_a[] = "\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5" "a";
    int32_t flag_w = wui_tk_utf8_run_cells(wui_tk_str_from(flag, 8u));
    assert(wui_tk_utf8_fit_cells(wui_tk_str_from(flag_a, 9u), flag_w - 1) == 0u);
    assert(wui_tk_utf8_fit_cells(wui_tk_str_from(flag_a, 9u), flag_w) == 8u);

    assert(wui_tk_utf8_fit_cells(wui_tk_str_from(family, 18u),
                                 wui_tk_utf8_run_cells(wui_tk_str_from(family, 18u)) - 1) == 0u);

    assert(wui_tk_utf8_fit_cells(WUI_TK_LIT("a\xE4\xB8\xAD"), INT32_MAX) == 4u);
    assert(wui_tk_utf8_fit_cells(WUI_TK_LIT("a\xE4\xB8\xAD"), INT32_MIN) == 0u);
}

static void test_grapheme_runs(void) {
    /* Keep the left context for a conjunct and a ZWJ even when the right
     * code point otherwise starts an independent cluster. */
    check_graphemes("\xE0\xA4\x95\xE0\xA5\x8D\xCC\x80\xE0\xA4\xB7\xE0\xA4\x95",
                    (const size_t[]){ 11, 14 }, 2);
    check_graphemes("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xF0\x9F\x91\xA7",
                    (const size_t[]){ 11, 15 }, 2);
    check_graphemes("\xEA\xB0\x80\xEB\x82\x98\xEB\x8B\xA4",
                    (const size_t[]){ 3, 6, 9 }, 3);

    check_graphemes("\xD8\x80\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5"
                    "\xF0\x9F\x87\xAC\xF0\x9F\x87\xA7\xF0\x9F\x87\xA7",
                    (const size_t[]){ 10, 18, 22 }, 3);

    /* Regional indicators pair from the start of the run. */
    static const char flag[] = "\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5";
    enum { COUNT = 2048, BYTES = sizeof flag - 1 };
    char bytes[COUNT * BYTES];
    for (size_t i = 0; i < sizeof bytes; i += BYTES) {
        memcpy(bytes + i, flag, BYTES);
    }
    wui_tk_str s = wui_tk_str_from(bytes, sizeof bytes);
    int width = wui_tk_utf8_run_cells(WUI_TK_LIT(flag));
    assert(width > 1);
    assert(wui_tk_utf8_fit_cells(s, COUNT * width - 1) == sizeof bytes - BYTES);
    assert(wui_tk_utf8_offset_at_x(s, (COUNT - 1) * width, 1) == sizeof bytes - BYTES);
}

static void test_break_before(void) {
    wui_tk_str word = WUI_TK_LIT("alpha beta");
    assert(wui_tk_utf8_break_before(word, 0u, 6u) == 6u);
    assert(wui_tk_utf8_break_before(word, 0u, 5u) == 0u);
    assert(wui_tk_utf8_break_before(word, 6u, word.len) == 6u);
    assert(wui_tk_utf8_break_before(word, 6u, 6u) == 6u);

    wui_tk_str hyphen = WUI_TK_LIT("well-known");
    assert(wui_tk_utf8_break_before(hyphen, 0u, 5u) == 5u);

    wui_tk_str marked = WUI_TK_LIT("a -\xCC\x81" "b");
    assert(wui_tk_utf8_break_before(marked, 0u, 3u) == 2u);
    assert(wui_tk_utf8_break_before(marked, 0u, 4u) == 2u);
    assert(wui_tk_utf8_break_before(marked, 0u, 5u) == 5u);
    assert(wui_tk_utf8_break_before(marked, 2u, marked.len) == 5u);

    wui_tk_str hangul = WUI_TK_LIT("\xE1\x84\x80\xE1\x85\xA1\xE1\x86\xA8"
                                  "-\xCC\x81\xCC\xA7\xF3\xA0\x84\x80\xEA\xB0\x80");
    for (size_t limit = 9; limit <= hangul.len; limit++) {
        assert(wui_tk_utf8_break_before(hangul, 0, limit) == (limit < 18 ? 0u : 18u));
    }

    wui_tk_str dots = WUI_TK_LIT("foo.bar");
    assert(wui_tk_utf8_break_before(dots, 0u, 3u) == 0u);

    wui_tk_str ideographic = WUI_TK_LIT("ab\xE3\x80\x80" "cd");
    assert(wui_tk_utf8_break_before(ideographic, 0u, 5u) == 5u);

    wui_tk_str no_break = WUI_TK_LIT("ab\xC2\xA0" "cd");
    assert(wui_tk_utf8_break_before(no_break, 0u, 4u) == 0u);

    assert(wui_tk_utf8_break_before(word, 0u, 99u) == 6u);
}

static void test_offset_at_x(void) {
    assert(wui_tk_utf8_offset_at_x(wui_tk_str_from(NULL, 0u), 0, 10) == 0u);
    assert(wui_tk_utf8_offset_at_x(WUI_TK_LIT("abc"), -5, 10) == 0u);
    assert(wui_tk_utf8_offset_at_x(WUI_TK_LIT("abc"), 4, 10) == 0u);
    assert(wui_tk_utf8_offset_at_x(WUI_TK_LIT("abc"), 5, 10) == 1u);
    assert(wui_tk_utf8_offset_at_x(WUI_TK_LIT("abc"), 14, 10) == 1u);
    assert(wui_tk_utf8_offset_at_x(WUI_TK_LIT("abc"), 15, 10) == 2u);
    assert(wui_tk_utf8_offset_at_x(WUI_TK_LIT("abc"), 1000, 10) == 3u);

    wui_tk_str fam = wui_tk_str_from(family, 18u);
    int32_t w = wui_tk_utf8_run_cells(fam);
    int32_t half = (w * 10 + 1) / 2;
    assert(wui_tk_utf8_offset_at_x(fam, half - 1, 10) == 0u);
    assert(wui_tk_utf8_offset_at_x(fam, half, 10) == 18u);
    for (int32_t x = -10; x <= w * 10 + 10; x++) {
        size_t off = wui_tk_utf8_offset_at_x(fam, x, 10);
        assert(off == 0u || off == 18u);
    }
}

static void test_unit_range(void) {
    wui_tk_str text = WUI_TK_LIT("Hello caf\xC3\xA9 world\nSecond");
    size_t s = 0u;
    size_t e = 0u;

    wui_tk_utf8_word_range(text, 8u, &s, &e);
    assert(s == 6u && e == 11u);

    wui_tk_utf8_word_range(text, 11u, &s, &e);
    assert(s == 11u && e == 12u);

    wui_tk_utf8_line_range(text, 2u, &s, &e);
    assert(s == 0u && e == 18u);
    wui_tk_utf8_line_range(text, 18u, &s, &e);
    assert(s == 18u && e == text.len);
    wui_tk_utf8_line_range(text, text.len, &s, &e);
    assert(s == 18u && e == text.len);

    wui_tk_utf8_grapheme_range(WUI_TK_LIT("e\xCC\x81x"), 1u, &s, &e);
    assert(s == 0u && e == 3u);

    wui_tk_utf8_grapheme_range(wui_tk_str_from(family, 18u), 5u, &s, &e);
    assert(s == 0u && e == 18u);

    wui_tk_utf8_word_range(WUI_TK_LIT("foo.bar baz"), 1u, &s, &e);
    assert(s == 0u && e == 7u);

    wui_tk_utf8_word_range(wui_tk_str_from(NULL, 0u), 0u, &s, &e);
    assert(s == 0u && e == 0u);
    wui_tk_utf8_line_range(wui_tk_str_from("abc", 0u), 0u, &s, &e);
    assert(s == 0u && e == 0u);
}

static void test_move(void) {
    wui_tk_str line = WUI_TK_LIT("don't 3.14 \xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9 end");

    size_t p = wui_tk_utf8_next_word(line, 0u);
    assert(p == 6u);
    p = wui_tk_utf8_next_word(line, p);
    assert(p == line.len - 3u);
    p = wui_tk_utf8_next_word(line, p);
    assert(p == line.len);

    assert(wui_tk_utf8_next_word_end(line, 0u) == 5u);
    assert(wui_tk_utf8_next_word_end(line, 5u) == 10u);

    p = wui_tk_utf8_prev_word(line, line.len);
    assert(p == line.len - 3u);
    p = wui_tk_utf8_prev_word(line, p);
    assert(p == 6u);
    p = wui_tk_utf8_prev_word(line, p);
    assert(p == 0u);

    size_t emoji_start = 11u;
    size_t emoji_end = 11u + 11u;
    assert(wui_tk_utf8_next_grapheme(line, emoji_start) == emoji_end);
    assert(wui_tk_utf8_prev_grapheme(line, emoji_end) == emoji_start);
}

int main(void) {
    test_empty_and_null();
    test_grapheme_ascii_and_crlf();
    test_grapheme_combining_and_hangul();
    test_grapheme_emoji_zwj_and_flags();
    test_grapheme_indic_conjuncts();
    test_word_breaks();
    test_invalid_utf8_and_early_stop();
    test_cluster_next_and_fit();
    test_grapheme_runs();
    test_break_before();
    test_offset_at_x();
    test_unit_range();
    test_move();
    printf("PASS: text_break tests\n");
    return 0;
}
