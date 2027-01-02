/* Regression test: glyph-cache rebuilds skipped inside a parallel window are
 * drained by glyph_cache_set_parallel(false), so a font-family change can never
 * leave an instance serving stale cached glyphs (or rendering with the previous
 * face on backends that bind faces to instances) across frames. */

#include "font/internal/cell_font.h"
#include "font_test_helpers.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* Renders cp with fi's current face and sums alpha coverage (0..255 per pixel,
 * normalized to ink units where a fully covered pixel is 1.0). */
static double render_ink(wui_tk_font_instance *fi, uint32_t cp) {
    wui_tk_glyph g = {0};
    assert(wui_tk_font_instance_render_glyph(fi, cp, WUI_TK_FONT_STYLE_NONE, &g));
    double ink = 0.0;
    for (int y = 0; y < wui_tk_glyph_rows(&g); y++) {
        for (int x = 0; x < g.width; x++) {
            ink += (double)g.alpha[y][x] / 255.0;
        }
    }
    wui_tk_glyph_release(&g);
    return ink;
}

/* Same measurement taken from the instance's glyph cache (borrowed glyph). */
static double cache_ink(wui_tk_font_instance *fi, uint32_t cp) {
    const wui_tk_glyph *g = wui_tk_glyph_cache_fetch(fi, cp, WUI_TK_FONT_STYLE_NONE);
    assert(g != NULL);
    double ink = 0.0;
    for (int y = 0; y < wui_tk_glyph_rows(g); y++) {
        for (int x = 0; x < g->width; x++) {
            ink += (double)g->alpha[y][x] / 255.0;
        }
    }
    return ink;
}

#ifndef WUI_TK_USE_CORETEXT
/* Exercise a real Noto face when installed. Eight points at 96 dpi selects
 * 10 px in the cell backend. Switch the policy on the same cached instance. */
static void test_noto_cell_hinting(void) {
    static const char *const paths[] = {
        "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf",
        "/usr/share/fonts/google-noto-sans-mono-fonts/NotoSansMono-Regular.ttf",
        "C:/Windows/Fonts/NotoSansMono-Regular.ttf",
    };
    const char *path = wui_tk_test_first_existing(paths, sizeof(paths) / sizeof(*paths));
    if (!path) return;
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    wui_tk_font_settings settings = { .cell_family = path, .cell_size_pt = 8,
                                      .antialias = WUI_TK_FONT_AA_GRAYSCALE };
    assert(wui_tk_font_set_settings(s, &settings) == WUI_TK_OK);
    assert(wui_tk_cell_font_init(s));
    wui_tk_font_instance *fi = wui_tk_font_instance_default(s);
    assert(fi && wui_tk_font_instance_metrics(fi)->pixel_size == 10);
    const wui_tk_cell_metrics before = *wui_tk_font_instance_metrics(fi);
    uint64_t partial[3] = {0};
    for (int pass = 0; pass < 3; pass++) {
        settings.hinting = pass == 1 ? WUI_TK_FONT_HINT_NONE : WUI_TK_FONT_HINT_AUTO;
        assert(wui_tk_font_set_settings(s, &settings) == WUI_TK_OK);
        wui_tk_glyph_cache_refresh(fi);
        for (const char *p = "HiIl.':=-"; *p; p++) {
            const wui_tk_glyph *g = wui_tk_glyph_cache_fetch(fi, (uint32_t)*p, WUI_TK_FONT_STYLE_NONE);
            assert(g && !g->has_subpx_ink);
            for (int y = 0; y < wui_tk_glyph_rows(g); y++) {
                for (int x = 0; x < g->width; x++) {
                    unsigned a = g->alpha[y][x];
                    partial[pass] += a * (255u - a);
                }
            }
        }
        const wui_tk_cell_metrics *after = wui_tk_font_instance_metrics(fi);
        assert(after->cell_w == before.cell_w && after->cell_h == before.cell_h);
    }
    assert(partial[0] > 0 && partial[0] < partial[1] && partial[2] == partial[0]);
    wui_tk_font_done_session(s);
}

static void check_cell_lcd_order(wui_tk_font_aa_mode rgb, wui_tk_font_aa_mode bgr) {
    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    wui_tk_font_settings settings = { .hinting = WUI_TK_FONT_HINT_NONE, .antialias = rgb };
    assert(wui_tk_font_set_settings(session, &settings) == WUI_TK_OK);
    assert(wui_tk_cell_font_init(session));
    const wui_tk_font_instance_desc desc = { .size = { .pt = 10, .scale_120 = 120u } };
    wui_tk_font_instance *fi = wui_tk_font_instance_acquire(session, &desc);
    assert(fi);
    wui_tk_glyph a = {0}, b = {0};
    assert(wui_tk_font_instance_render_glyph(fi, 'H', WUI_TK_FONT_STYLE_NONE, &a));
    settings.antialias = bgr;
    assert(wui_tk_font_set_settings(session, &settings) == WUI_TK_OK);
    assert(wui_tk_font_instance_render_glyph(fi, 'H', WUI_TK_FONT_STYLE_NONE, &b));
    assert(a.has_subpx_ink && b.has_subpx_ink);
    assert(a.width == b.width && wui_tk_glyph_rows(&a) == wui_tk_glyph_rows(&b));
    bool colored_edge = false;
    for (int y = 0; y < wui_tk_glyph_rows(&a); y++) {
        for (int x = 0; x < a.width; x++) {
            const uint8_t *p = a.subpx[y] + 3 * x;
            const uint8_t *q = b.subpx[y] + 3 * x;
            assert(p[0] == q[2] && p[1] == q[1] && p[2] == q[0]);
            colored_edge |= p[0] != p[2];
        }
    }
    assert(colored_edge);
    wui_tk_glyph_release(&a);
    wui_tk_glyph_release(&b);
    wui_tk_font_instance_unref(fi);
    wui_tk_glyph_cache_flush_frame(session);
    wui_tk_font_done_session(session);
}
#endif

static void test_parallel_window_drain(void) {
#if defined(__APPLE__) && defined(WUI_TK_USE_CORETEXT)
    const char *initial_family = "CourierNewPS-BoldMT";
    const char *lighter_family = "CourierNewPSMT";
#elif defined(__APPLE__)
    const char *initial_family = "/System/Library/Fonts/Supplemental/Courier New Bold.ttf";
    const char *lighter_family = "/System/Library/Fonts/Supplemental/Courier New.ttf";
#elif defined(_WIN32)
    char initial_family[1024], lighter_family[1024];
    const char *windir = getenv("WINDIR");
    assert(windir && *windir);
    snprintf(initial_family, sizeof(initial_family), "%s/Fonts/courbd.ttf", windir);
    snprintf(lighter_family, sizeof(lighter_family), "%s/Fonts/cour.ttf", windir);
#else
    const char *initial_family = "JetBrains Mono";
    const char *lighter_family = "JetBrains Mono Thin";
#endif
    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    wui_tk_font_set_family(session, initial_family);
    assert(wui_tk_cell_font_init(session));

    wui_tk_font_instance_desc desc = { .size = { .pt = 20, .scale_120 = 120u } };
    wui_tk_font_instance *fi = wui_tk_font_instance_acquire(session, &desc);
    assert(fi != NULL);
    assert(wui_tk_font_instance_size_pt(fi) == 20);

    const double ink_before = render_ink(fi, 'H');
    assert(ink_before > 0.0);

    /* Open a parallel window and populate the instance's glyph slots with the
     * current face. */
    wui_tk_glyph_cache_set_parallel(session, true);
    const double ink_cached_before = cache_ink(fi, 'H');
    assert(ink_cached_before == ink_before);

    /* Family change while the window is active: serial rebuild entry points
     * skip the instance mid-window, so subsequent fetches may return the
     * previous face. The contract does not pin this step; do not assert. */
    wui_tk_font_set_family(session, lighter_family);
    (void)cache_ink(fi, 'H');

    /* Ending the parallel window must drain: every instance whose built_gen
     * lags the current generation is rebuilt on the main thread with workers
     * idle, which clears the stale slots. */
    wui_tk_glyph_cache_set_parallel(session, false);
    wui_tk_glyph_cache_flush_deferred();

    const double lighter_ink = render_ink(fi, 'H');
    assert(lighter_ink > 0.0 && lighter_ink < ink_before);
    assert(render_ink(fi, 'H') == lighter_ink);

    /* The drained cache must serve the new face: a fetch after the drain
     * re-renders into a cleared slot, so it matches the fresh raster. Without
     * the drain the slot still holds the glyph from the initial face. */
    assert(cache_ink(fi, 'H') == lighter_ink);
    assert(cache_ink(fi, 'H') == lighter_ink);

    /* Control: a family change in serial mode is covered by the documented
     * serial refresh entry point and returns the instance to the initial face
     * it was acquired with. */
    wui_tk_font_set_family(session, initial_family);
    wui_tk_glyph_cache_refresh(fi);
    const double ink_control = render_ink(fi, 'H');
    assert(fabs(ink_control - ink_before) <= 0.10 * ink_before);
    assert(render_ink(fi, 'H') == ink_control);
    assert(cache_ink(fi, 'H') == ink_control);

    wui_tk_font_instance_unref(fi);
    wui_tk_glyph_cache_flush_frame(session);
    wui_tk_font_done_session(session);
}

#ifdef WUI_TK_USE_CORETEXT
/* Sums the coverage of partly covered pixels over letters that fill whole rows when fitted. */
static uint64_t partial_coverage(wui_tk_font_instance *fi) {
    uint64_t partial = 0u;
    for (const char *p = "EFHLTZz=-+"; *p; p++) {
        const wui_tk_glyph *g = wui_tk_glyph_cache_fetch(fi, (uint32_t)*p, WUI_TK_FONT_STYLE_NONE);
        assert(g);
        for (int y = 0; y < wui_tk_glyph_rows(g); y++) {
            for (int x = 0; x < g->width; x++) {
                unsigned a = g->alpha[y][x];
                partial += a * (255u - a);
            }
        }
    }
    return partial;
}

/* Returns the distance from the top edge of cp to the bottom of its cell. The coverage of a flat
 * top shows how much of the first row it fills. */
static double cell_ink_top(wui_tk_font_instance *fi, uint32_t cp) {
    const wui_tk_glyph *g = wui_tk_glyph_cache_fetch(fi, cp, WUI_TK_FONT_STYLE_NONE);
    assert(g);
    int rows = wui_tk_glyph_rows(g);
    for (int y = 0; y < rows; y++) {
        int peak = 0;
        for (int x = 0; x < g->width; x++) {
            if (g->alpha[y][x] > peak) peak = g->alpha[y][x];
        }
        if (peak > 8) return rows - y - 1 + peak / 255.0;
    }
    return 0.0;
}

/* Core Text cells fit their strokes to pixel rows at 1x, except with font smoothing, and keep the
 * height that macOS draws. FULL also fits them to columns. At 2x they keep their outlines. */
static void test_core_text_cell_fit(void) {
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    wui_tk_font_settings settings = { .cell_family = "Menlo", .cell_size_pt = 10 };
    assert(wui_tk_font_set_settings(s, &settings) == WUI_TK_OK);
    assert(wui_tk_cell_font_init(s));
    for (int pt = 9; pt <= 13; pt++) {
        for (uint32_t ratio = 1u; ratio <= 2u; ratio++) {
            const wui_tk_font_instance_desc desc = { .size = { .pt = pt, .scale_120 = 120u * ratio } };
            wui_tk_font_instance *fi = wui_tk_font_instance_acquire(s, &desc);
            assert(fi);
            const wui_tk_cell_metrics before = *wui_tk_font_instance_metrics(fi);
            enum { AUTO, NONE, SLIGHT, FULL, SMOOTH, PASSES };
            static const wui_tk_font_hint_style styles[PASSES] = {
                [NONE] = WUI_TK_FONT_HINT_NONE, [SLIGHT] = WUI_TK_FONT_HINT_SLIGHT, [FULL] = WUI_TK_FONT_HINT_FULL,
            };
            uint64_t partial[PASSES];
            double tops[PASSES][2];
            for (int pass = 0; pass < PASSES; pass++) {
                settings.hinting = styles[pass];
                settings.smoothing = pass == SMOOTH;
                assert(wui_tk_font_set_settings(s, &settings) == WUI_TK_OK);
                wui_tk_glyph_cache_refresh(fi);
                partial[pass] = partial_coverage(fi);
                tops[pass][0] = cell_ink_top(fi, 'E');
                tops[pass][1] = cell_ink_top(fi, 'z');
            }
            const wui_tk_cell_metrics *after = wui_tk_font_instance_metrics(fi);
            assert(after->cell_w == before.cell_w && after->cell_h == before.cell_h);
            assert(fabs(tops[AUTO][0] - tops[NONE][0]) < 0.51 && fabs(tops[AUTO][1] - tops[NONE][1]) < 0.51);
            assert(tops[FULL][0] == tops[AUTO][0] && tops[FULL][1] == tops[AUTO][1]);
            assert(partial[AUTO] == partial[SLIGHT]);
            if (ratio == 1u) {
                assert(partial[FULL] > 0u && partial[FULL] < partial[AUTO]);
                assert(partial[AUTO] < partial[NONE] && partial[AUTO] < partial[SMOOTH]);
            } else {
                assert(partial[FULL] == partial[AUTO]);
            }
            wui_tk_font_instance_unref(fi);
        }
    }
    wui_tk_glyph_cache_flush_frame(s);
    wui_tk_font_done_session(s);
}
#endif

int main(void) {
#ifndef WUI_TK_USE_CORETEXT
    test_noto_cell_hinting();
    check_cell_lcd_order(WUI_TK_FONT_AA_RGB, WUI_TK_FONT_AA_BGR);
    check_cell_lcd_order(WUI_TK_FONT_AA_VRGB, WUI_TK_FONT_AA_VBGR);
#else
    test_core_text_cell_fit();
#endif
    test_parallel_window_drain();
    printf("test_font_cache: all assertions passed\n");
    return 0;
}
