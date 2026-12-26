/* Steady-state allocation test for the session text helpers: once a style's family chain,
 * size bucket, scratch buffers, and word cache entries exist, repeated metrics, measurement,
 * hit-test, caret, and fit calls perform no heap allocation, including for an unassigned code
 * point that no face covers, whose failed system fallback lookup the font system records. On
 * glibc builds without a sanitizer, the test replaces malloc, calloc, and realloc to count
 * calls; other builds run the same calls and check their results only. */

#include "../common/alloc_count.h"

#include "font/internal.h"
#include "font/internal/shared.h"
#include "wui_tk/font.h"
#include "wui_tk/str.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void run_calls(wui_tk_font_session *s, const wui_tk_font_text_style *style, wui_tk_str text,
                      float *out_sum) {
    wui_tk_font_text_metrics m;
    wui_tk_font_text_extent ext;
    size_t off = 0u;
    size_t len = 0u;
    float x = 0.0f;
    float w = 0.0f;
    assert(wui_tk_font_get_text_metrics(s, style, &m) == WUI_TK_OK);
    assert(wui_tk_font_measure_text_px(s, style, text, 0.0f, &ext) == WUI_TK_OK);
    float full = ext.width_px;
    assert(wui_tk_font_measure_text_px(s, style, text, full * 0.5f, &ext) == WUI_TK_OK);
    assert(wui_tk_font_hit_test_text(s, style, text, full * 0.4f, &off, &x) == WUI_TK_OK);
    assert(wui_tk_font_get_caret_x(s, style, text, off, &x) == WUI_TK_OK);
    assert(wui_tk_font_fit_text(s, style, text, full * 0.7f, &len, &w) == WUI_TK_OK);
    *out_sum += m.baseline_px + full + x + w + (float)off + (float)len;
}

int main(void) {
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    /* U+0378 is unassigned, so no installed face covers it. */
    wui_tk_str text = wui_tk_cstr("Hello brave new world, caf\xC3\xA9 \xE2\x82\xAC" "42 tabs\tand more "
                                  "\xCD\xB8");
    const wui_tk_font_text_style styles[] = {
        { .size_px = 16.0f },
        { .family = "sans-serif", .size_px = 16.0f },
        { .family = "Wui Tk Missing Family, serif", .weight = 700u, .size_px = 30.0f,
          .device_pixel_ratio = 2.0f },
        { .family = "monospace", .italic = true, .size_px = 14.0f },
    };
    const size_t style_count = sizeof(styles) / sizeof(styles[0]);

    float warm = 0.0f;
    for (int round = 0; round < 4; round++) {
        warm = 0.0f;
        for (size_t i = 0u; i < style_count; i++) {
            run_calls(s, &styles[i], text, &warm);
        }
    }
    wui_tk_font_system *sys = wui_tk_font_shared_system_peek(s);
    assert(sys != NULL);
    uint64_t epoch = wui_tk_font_system_epoch(sys);

    wui_tk_test_alloc_count_start();
    for (int round = 0; round < 100; round++) {
        float sum = 0.0f;
        for (size_t i = 0u; i < style_count; i++) {
            run_calls(s, &styles[i], text, &sum);
        }
        /* Cached and freshly shaped words measure identically. */
        assert(sum == warm);
    }
    unsigned long allocs = wui_tk_test_alloc_count_stop();
#ifdef WUI_TK_TEST_ALLOC_COUNTING
    printf("test_font_text_alloc: %lu allocations in 2400 steady-state helper calls\n", allocs);
    assert(allocs == 0u);
#else
    (void)allocs;
    printf("test_font_text_alloc: allocation counting unavailable; checked results only\n");
#endif
    /* Steady-state calls change no font state. */
    assert(wui_tk_font_system_epoch(sys) == epoch);
    wui_tk_font_done_session(s);
    printf("test_font_text_alloc: OK\n");
    return 0;
}
