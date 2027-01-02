/* Multi-session isolation, TLS eviction, concurrency, and NULL-session degradation tests
 * exercising the public wui_tk_font_session API end-to-end. */

#if defined(__linux__) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "../common/proc_maps.h"
#ifdef __linux__
#  include "fixture_font.h"
#  include <unistd.h>
#endif
#include "font_test_helpers.h"
#include "wui_tk/audit.h"
#include "wui_tk/cell_font.h"
#include "wui_tk/color.h"
#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"
#include "wui_tk/unicode.h"

#include <assert.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t session_epoch(const wui_tk_font_session *s) {
    uint64_t ep = 0u;
    assert(wui_tk_font_get_epoch(s, &ep) == WUI_TK_OK);
    return ep;
}

static bool family_list_has(const wui_tk_font_family_list *list, const char *name) {
    if (!list || !name) {
        return false;
    }
    for (size_t i = 0u; i < list->count; i++) {
        if (strcmp(list->names[i], name) == 0) {
            return true;
        }
    }
    return false;
}

static const char *system_ttf_path(void) {
    return wui_tk_test_system_ttf(false);
}

static const char *uninstalled_fixture_dir(void) {
    static char dir[PATH_MAX];
    return wui_tk_test_uninstalled_fixture_dir(dir, sizeof(dir));
}

static void test_concurrent_settings_and_metrics(void) {
    wui_tk_font_session *a = NULL;
    wui_tk_font_session *b = NULL;
    assert(wui_tk_font_new_session(&a) == WUI_TK_OK);
    assert(wui_tk_font_new_session(&b) == WUI_TK_OK);
    assert(a != NULL && b != NULL && a != b);

    const wui_tk_font_settings sa = {
        .cell_family = "monospace",
        .cell_size_pt = 10,
        .hinting = WUI_TK_FONT_HINT_SLIGHT,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
        .smoothing = false,
    };
    const wui_tk_font_settings sb = {
        .cell_family = "DejaVu Sans Mono,Liberation Mono,monospace",
        .cell_size_pt = 18,
        .hinting = WUI_TK_FONT_HINT_NONE,
        .antialias = WUI_TK_FONT_AA_MONO,
        .smoothing = true,
    };

    uint64_t ep_b0 = session_epoch(b);
    assert(wui_tk_font_set_settings(a, &sa) == WUI_TK_OK);
    assert(session_epoch(b) == ep_b0);

    uint64_t ep_a1 = session_epoch(a);
    assert(wui_tk_font_set_settings(b, &sb) == WUI_TK_OK);
    assert(session_epoch(a) == ep_a1);
    assert(session_epoch(b) > ep_b0);

    wui_tk_font_settings got_a = {0};
    wui_tk_font_settings got_b = {0};
    assert(wui_tk_font_get_settings(a, &got_a) == WUI_TK_OK);
    assert(wui_tk_font_get_settings(b, &got_b) == WUI_TK_OK);
    assert(strcmp(got_a.cell_family, sa.cell_family) == 0);
    assert(got_a.cell_size_pt == 10 && got_a.hinting == WUI_TK_FONT_HINT_SLIGHT &&
           got_a.antialias == WUI_TK_FONT_AA_GRAYSCALE && !got_a.smoothing);
    assert(strcmp(got_b.cell_family, sb.cell_family) == 0);
    assert(got_b.cell_size_pt == 18 && got_b.hinting == WUI_TK_FONT_HINT_NONE &&
           got_b.antialias == WUI_TK_FONT_AA_MONO && got_b.smoothing);

    wui_tk_grid_cell_metrics ma = {0};
    wui_tk_grid_cell_metrics mb = {0};
    wui_tk_status st_a = wui_tk_grid_get_cell_metrics(a, (wui_tk_grid_font){0}, &ma);
    wui_tk_status st_b = wui_tk_grid_get_cell_metrics(b, (wui_tk_grid_font){0}, &mb);
    assert(st_a == WUI_TK_OK || st_a == WUI_TK_ERR_UNSUPPORTED);
    assert(st_b == st_a);
    if (st_a == WUI_TK_OK) {
        assert(ma.cell_w > 0 && ma.cell_h > 0 && ma.pixel_size > 0);
        assert(mb.cell_w > 0 && mb.cell_h > 0 && mb.pixel_size > 0);
        assert(mb.pixel_size > ma.pixel_size);
        assert(mb.cell_h > ma.cell_h);
    }

    wui_tk_font_done_session(a);
    /* Session B keeps its settings and metrics after A closes. */
    assert(wui_tk_font_get_settings(b, &got_b) == WUI_TK_OK);
    assert(got_b.cell_size_pt == 18);
    if (st_b == WUI_TK_OK) {
        wui_tk_grid_cell_metrics mb2 = {0};
        assert(wui_tk_grid_get_cell_metrics(b, (wui_tk_grid_font){0}, &mb2) == WUI_TK_OK);
        assert(mb2.cell_w == mb.cell_w && mb2.cell_h == mb.cell_h && mb2.pixel_size == mb.pixel_size);
    }
    wui_tk_font_done_session(b);
}

static void test_attach_dir_and_file_isolation(void) {
    wui_tk_font_session *a = NULL;
    wui_tk_font_session *b = NULL;
    assert(wui_tk_font_new_session(&a) == WUI_TK_OK);
    assert(wui_tk_font_new_session(&b) == WUI_TK_OK);

    const char *ttf = system_ttf_path();
    if (ttf) {
        uint64_t ep_a0 = session_epoch(a);
        uint64_t ep_b0 = session_epoch(b);
        assert(wui_tk_font_attach_file(a, ttf, NULL) == WUI_TK_OK);
        assert(session_epoch(a) > ep_a0);
        assert(session_epoch(b) == ep_b0);
    }

    const char *dir = uninstalled_fixture_dir();
    if (dir) {
        wui_tk_font_family_list *before_a = NULL;
        wui_tk_font_family_list *before_b = NULL;
        assert(wui_tk_font_new_family_list(a, &before_a) == WUI_TK_OK);
        assert(wui_tk_font_new_family_list(b, &before_b) == WUI_TK_OK);

        uint64_t ep_b0 = session_epoch(b);
        assert(wui_tk_font_attach_dir(a, dir) == WUI_TK_OK);
        assert(session_epoch(b) == ep_b0);

        wui_tk_font_family_list *after_a = NULL;
        wui_tk_font_family_list *after_b = NULL;
        assert(wui_tk_font_new_family_list(a, &after_a) == WUI_TK_OK);
        assert(wui_tk_font_new_family_list(b, &after_b) == WUI_TK_OK);

        const char *added = NULL;
        for (size_t i = 0u; i < after_a->count && !added; i++) {
            if (!family_list_has(before_a, after_a->names[i])) {
                added = after_a->names[i];
            }
        }
        assert(added != NULL);
#ifndef WUI_TK_USE_CORETEXT
        /* Fontconfig isolates attached directories per session, so Session B
         * does not see Session A's attached directory family. */
        assert(!family_list_has(after_b, added));

        /* Setting cell_family to the attached fixture affects A but not B. */
        const wui_tk_font_settings use_fixture = {
            .cell_family = added,
            .cell_size_pt = 12,
            .hinting = WUI_TK_FONT_HINT_SLIGHT,
            .antialias = WUI_TK_FONT_AA_GRAYSCALE,
        };
        assert(wui_tk_font_set_settings(a, &use_fixture) == WUI_TK_OK);
        assert(wui_tk_font_set_settings(b, &use_fixture) == WUI_TK_OK);
        wui_tk_grid_cell_metrics ma = {0};
        wui_tk_grid_cell_metrics mb = {0};
        if (wui_tk_grid_get_cell_metrics(a, (wui_tk_grid_font){0}, &ma) == WUI_TK_OK &&
            wui_tk_grid_get_cell_metrics(b, (wui_tk_grid_font){0}, &mb) == WUI_TK_OK) {
            assert(ma.cell_w != mb.cell_w || ma.cell_h != mb.cell_h || ma.baseline != mb.baseline);
        }
#else
        /* Core Text registers font URLs at process scope, so the attached family
         * becomes visible across sessions and unregisters once the last
         * referencing session closes. */
        assert(!family_list_has(before_b, added));
        assert(family_list_has(after_b, added));
        assert(wui_tk_font_attach_dir(b, dir) == WUI_TK_OK);

        wui_tk_font_done_session(a);
        a = NULL;
        wui_tk_font_family_list *while_b_open = NULL;
        assert(wui_tk_font_new_family_list(b, &while_b_open) == WUI_TK_OK);
        assert(family_list_has(while_b_open, added));
        wui_tk_font_done_family_list(while_b_open);

        wui_tk_font_done_session(b);
        b = NULL;
        wui_tk_font_session *c = NULL;
        assert(wui_tk_font_new_session(&c) == WUI_TK_OK);
        wui_tk_font_family_list *after_last_done = NULL;
        assert(wui_tk_font_new_family_list(c, &after_last_done) == WUI_TK_OK);
        assert(!family_list_has(after_last_done, added));
        wui_tk_font_done_family_list(after_last_done);
        wui_tk_font_done_session(c);
#endif

        wui_tk_font_done_family_list(before_a);
        wui_tk_font_done_family_list(before_b);
        wui_tk_font_done_family_list(after_a);
        wui_tk_font_done_family_list(after_b);
    } else {
        printf("test_font_sessions: WUI_TK_TEST_UNINSTALLED_TTF unset; skipping attach_dir isolation\n");
    }

    wui_tk_font_done_session(a);
    wui_tk_font_done_session(b);
}

static void test_grapheme_table_isolation(void) {
    wui_tk_font_session *a = NULL;
    wui_tk_font_session *b = NULL;
    assert(wui_tk_font_new_session(&a) == WUI_TK_OK);
    assert(wui_tk_font_new_session(&b) == WUI_TK_OK);

    const uint32_t seq_a[2] = { 'a', 0x0301u };
    const uint32_t seq_b[2] = { 'b', 0x0302u };
    uint32_t ha = wui_tk_grid_intern_grapheme(a, seq_a, 2);
    uint32_t hb = wui_tk_grid_intern_grapheme(b, seq_b, 2);
    assert(wui_tk_grapheme_is_handle(ha));
    assert(wui_tk_grapheme_is_handle(hb));

    /* Exhaust Session A's table to force a reset; Session B's handle must stay stable. */
    for (uint32_t i = 0u; i < 70000u; i++) {
        const uint32_t seq[2] = { 'a' + (i % 26u), 0x0300u + (i / 26u) };
        (void)wui_tk_grid_intern_grapheme(a, seq, 2);
    }
    uint32_t ha_after = wui_tk_grid_intern_grapheme(a, seq_a, 2);
    assert(wui_tk_grapheme_is_handle(ha_after) && ha_after != ha);

    uint32_t hb_after = wui_tk_grid_intern_grapheme(b, seq_b, 2);
    assert(hb_after == hb);

    wui_tk_font_done_session(a);
    assert(wui_tk_grid_intern_grapheme(b, seq_b, 2) == hb);
    wui_tk_font_done_session(b);
}

#ifdef WUI_TK_ENABLE_CPU_RENDER
static void render_session_text_sample(
    wui_tk_font_session *session,
    const wui_tk_grid_cell_metrics *m,
    uint32_t *out,
    int w,
    int h) {
    for (int i = 0; i < w * h; i++) {
        out[i] = 0xFF101820u;
    }
    wui_tk_scene s = {0};
    assert(wui_tk_scene_add_grid_text_px(
               &s,
               wui_tk_rect2i_make(2, 2, w - 4, m->cell_h),
               (wui_tk_grid_text_style){ .advance = m->cell_w, .cell_h = m->cell_h },
               wui_tk_rgb(240, 245, 255),
               WUI_TK_LIT("Hello")) == WUI_TK_OK);
    const wui_tk_grid_font gf = {0};
    wui_tk_render_scene_cpu_clipped(
        &s, session, &gf, out, w, h, w, wui_tk_rect2i_make(0, 0, w, h));
    wui_tk_scene_destroy(&s);
}

/* Explicit LCD settings must produce the same coverage before and after a
 * mode change, including on systems with a nondefault Fontconfig filter. */
static void test_cell_lcd_mode_change(void) {
    enum { W = 128, H = 40 };
    uint32_t pixels[2][W * H];
    const wui_tk_font_settings lcd = {
        .cell_size_pt = 12,
        .hinting = WUI_TK_FONT_HINT_SLIGHT,
        .antialias = WUI_TK_FONT_AA_RGB,
    };
    for (int i = 0; i < 2; i++) {
        wui_tk_font_session *s = NULL;
        wui_tk_grid_cell_metrics m;
        assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
        if (i) {
            assert(wui_tk_grid_get_cell_metrics(s, (wui_tk_grid_font){0}, &m) == WUI_TK_OK);
            wui_tk_font_settings gray = lcd;
            gray.antialias = WUI_TK_FONT_AA_GRAYSCALE;
            assert(wui_tk_font_set_settings(s, &gray) == WUI_TK_OK);
            assert(wui_tk_grid_get_cell_metrics(s, (wui_tk_grid_font){0}, &m) == WUI_TK_OK);
            render_session_text_sample(s, &m, pixels[i], W, H);
        }
        assert(wui_tk_font_set_settings(s, &lcd) == WUI_TK_OK);
        assert(wui_tk_grid_get_cell_metrics(s, (wui_tk_grid_font){0}, &m) == WUI_TK_OK);
        render_session_text_sample(s, &m, pixels[i], W, H);
        wui_tk_font_done_session(s);
    }
    assert(memcmp(pixels[0], pixels[1], sizeof pixels[0]) == 0);
}
#endif

#ifdef __linux__
static void test_truncated_font_file(off_t padded_size) {
    char path[] = "./wui-font-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    uint8_t data[FIXTURE_FONT_MAX_BYTES];
    size_t len = fixture_font_build("Wui Snapshot", data, sizeof data);
    assert(len && write(fd, data, len) == (ssize_t)len);
    if (padded_size) {
        assert(ftruncate(fd, padded_size) == 0);
    }

    wui_tk_font_session *live, *control;
    assert(wui_tk_font_new_session(&live) == WUI_TK_OK);
    assert(wui_tk_font_new_session(&control) == WUI_TK_OK);
    const wui_tk_font_settings settings = { .cell_family = path, .cell_size_pt = 12 };
    assert(wui_tk_font_set_settings(live, &settings) == WUI_TK_OK);
    assert(wui_tk_font_set_settings(control, &settings) == WUI_TK_OK);
    assert(wui_tk_font_attach_file(live, path, NULL) == WUI_TK_OK);
    assert(wui_tk_font_attach_file(control, path, NULL) == WUI_TK_OK);

    const wui_tk_font_text_style style = { .size_px = 20 };
    wui_tk_font_text_extent expected, actual;
    assert(wui_tk_font_measure_text_px(control, &style, WUI_TK_LIT("Hello"), 0, &expected) == WUI_TK_OK);
    assert(expected.width_px > 0);
#ifdef WUI_TK_ENABLE_CPU_RENDER
    enum { W = 128, H = 48 };
    uint32_t before[W * H], after[W * H];
    wui_tk_grid_cell_metrics m;
    assert(wui_tk_grid_get_cell_metrics(control, (wui_tk_grid_font){0}, &m) == WUI_TK_OK);
    render_session_text_sample(control, &m, before, W, H);
    bool ink = false;
    for (size_t i = 0; i < W * H; i++) {
        ink |= before[i] != 0xFF101820u;
    }
    assert(ink);
    assert(wui_tk_grid_get_cell_metrics(live, (wui_tk_grid_font){0}, &m) == WUI_TK_OK);
#endif
    wui_tk_font_done_session(control);

    /* Only the control session has shaped and rasterized the sample. The other
     * session must still read its open faces after the original file shrinks. */
    assert(ftruncate(fd, 0) == 0);
    assert(close(fd) == 0);
    assert(wui_tk_font_attach_file(live, path, NULL) == WUI_TK_ERR_IO);
    assert(unlink(path) == 0);
    assert(wui_tk_font_measure_text_px(live, &style, WUI_TK_LIT("Hello"), 0, &actual) == WUI_TK_OK);
    assert(actual.width_px == expected.width_px);
#ifdef WUI_TK_ENABLE_CPU_RENDER
    render_session_text_sample(live, &m, after, W, H);
    assert(memcmp(before, after, sizeof before) == 0);
#endif
    wui_tk_font_done_session(live);
}
#endif

static void test_six_session_tls_eviction(void) {
    enum { N_SESSIONS = 6, W = 128, H = 40 };
    static const int sizes[N_SESSIONS] = { 9, 11, 13, 15, 17, 19 };
    wui_tk_font_session *sessions[N_SESSIONS] = {0};
    wui_tk_grid_cell_metrics metrics[N_SESSIONS];
    memset(metrics, 0, sizeof(metrics));
#ifdef WUI_TK_ENABLE_CPU_RENDER
    uint32_t *refs[N_SESSIONS] = {0};
    uint32_t *scratch = (uint32_t *)malloc((size_t)W * (size_t)H * sizeof(uint32_t));
    assert(scratch != NULL);
#endif

    for (int i = 0; i < N_SESSIONS; i++) {
        assert(wui_tk_font_new_session(&sessions[i]) == WUI_TK_OK);
        const wui_tk_font_settings cfg = {
            .cell_size_pt = sizes[i],
            .hinting = WUI_TK_FONT_HINT_SLIGHT,
            .antialias = WUI_TK_FONT_AA_GRAYSCALE,
        };
        assert(wui_tk_font_set_settings(sessions[i], &cfg) == WUI_TK_OK);
        assert(wui_tk_grid_get_cell_metrics(sessions[i], (wui_tk_grid_font){0}, &metrics[i]) ==
               WUI_TK_OK);
        assert(metrics[i].cell_w > 0 && metrics[i].cell_h > 0);
        if (i > 0) {
            assert(metrics[i].pixel_size > metrics[i - 1].pixel_size);
            assert(metrics[i].cell_h >= metrics[i - 1].cell_h);
        }
#ifdef WUI_TK_ENABLE_CPU_RENDER
        refs[i] = (uint32_t *)malloc((size_t)W * (size_t)H * sizeof(uint32_t));
        assert(refs[i] != NULL);
        render_session_text_sample(sessions[i], &metrics[i], refs[i], W, H);
        bool any_ink = false;
        for (int p = 0; p < W * H; p++) {
            if (refs[i][p] != 0xFF101820u) {
                any_ink = true;
                break;
            }
        }
        assert(any_ink);
#endif
    }

    /* Interleave across all 6 sessions (> 4 TLS slots) in reverse and forward order. */
    for (int pass = 0; pass < 2; pass++) {
        for (int step = 0; step < N_SESSIONS; step++) {
            int i = pass == 0 ? (N_SESSIONS - 1 - step) : step;
            wui_tk_grid_cell_metrics m = {0};
            assert(wui_tk_grid_get_cell_metrics(sessions[i], (wui_tk_grid_font){0}, &m) == WUI_TK_OK);
            assert(m.cell_w == metrics[i].cell_w && m.cell_h == metrics[i].cell_h &&
                   m.pixel_size == metrics[i].pixel_size);
#ifdef WUI_TK_ENABLE_CPU_RENDER
            render_session_text_sample(sessions[i], &m, scratch, W, H);
            assert(memcmp(scratch, refs[i], (size_t)W * (size_t)H * sizeof(uint32_t)) == 0);
#endif
        }
    }

    /* Destroy half of the sessions and verify surviving sessions stay intact. */
    for (int i = 0; i < N_SESSIONS; i += 2) {
        wui_tk_font_done_session(sessions[i]);
        sessions[i] = NULL;
    }
    for (int i = 1; i < N_SESSIONS; i += 2) {
        wui_tk_grid_cell_metrics m = {0};
        assert(wui_tk_grid_get_cell_metrics(sessions[i], (wui_tk_grid_font){0}, &m) == WUI_TK_OK);
        assert(m.cell_w == metrics[i].cell_w && m.cell_h == metrics[i].cell_h);
#ifdef WUI_TK_ENABLE_CPU_RENDER
        render_session_text_sample(sessions[i], &m, scratch, W, H);
        assert(memcmp(scratch, refs[i], (size_t)W * (size_t)H * sizeof(uint32_t)) == 0);
#endif
    }

    for (int i = 0; i < N_SESSIONS; i++) {
        wui_tk_font_done_session(sessions[i]);
#ifdef WUI_TK_ENABLE_CPU_RENDER
        free(refs[i]);
#endif
    }
#ifdef WUI_TK_ENABLE_CPU_RENDER
    free(scratch);
#endif
}

#if defined(WUI_TK_ENABLE_CELL_GRID) && defined(WUI_TK_ENABLE_CPU_RENDER)
struct concurrent_grid_source {
    wui_tk_font_session *expected_fonts;
    int rows;
    int cols;
    uint32_t fg;
    uint32_t bg;
    uint64_t frame_tick;
    _Atomic uint32_t font_mismatches;
    _Atomic uint32_t rows_read;
};

static void concurrent_read_row(
    const void *source,
    wui_tk_font_session *fonts,
    int32_t row,
    int32_t c0,
    int32_t c1,
    wui_tk_grid_cell *out) {
    struct concurrent_grid_source *src = (struct concurrent_grid_source *)(uintptr_t)source;
    if (fonts != src->expected_fonts) {
        atomic_fetch_add(&src->font_mismatches, 1u);
    }
    atomic_fetch_add(&src->rows_read, 1u);
    const uint32_t cluster[2] = {
        (uint32_t)('a' + ((row + (int)src->frame_tick) % 26)),
        0x0301u,
    };
    uint32_t grapheme = wui_tk_grid_intern_grapheme(fonts, cluster, 2);
    for (int32_t c = c0; c < c1; c++) {
        uint32_t ch = ' ';
        uint32_t flags = WUI_TK_CELL_BLANK;
        if (c == 0) {
            ch = (uint32_t)('A' + ((row + (int)src->frame_tick) % 26));
            flags = 0u;
        } else if (c == 1) {
            ch = grapheme;
            flags = 0u;
        } else if (c < 16) {
            ch = (uint32_t)('0' + ((c + row) % 10));
            flags = 0u;
        }
        out[c - c0] = (wui_tk_grid_cell){
            .fg = src->fg,
            .bg = src->bg,
            .text = ch,
            .flags = flags,
        };
    }
}

static wui_tk_grid_line_size concurrent_line_size(const void *source, int32_t row) {
    (void)source;
    (void)row;
    return WUI_TK_LINE_SINGLE;
}

static uint64_t concurrent_row_key(const void *source, int32_t row) {
    const struct concurrent_grid_source *src = (const struct concurrent_grid_source *)source;
    return (src->frame_tick + 1u) * 31u + (uint64_t)(row + 1);
}

static const wui_tk_grid_ops concurrent_grid_ops = {
    .read_row = concurrent_read_row,
    .line_size = concurrent_line_size,
    .row_key = concurrent_row_key,
};

struct render_worker_ctx {
    wui_tk_font_session *fonts;
    wui_tk_renderer *renderer;
    struct concurrent_grid_source src;
    wui_tk_grid_cell_metrics metrics;
    uint32_t *pixels;
    size_t pixel_count;
    int width;
    int height;
    int rounds;
    bool lit_ok;
};

static uint32_t *acquire_worker_fb(void *ud, wui_tk_vec2i size) {
    struct render_worker_ctx *ctx = (struct render_worker_ctx *)ud;
    assert(size.x == ctx->width && size.y == ctx->height);
    return ctx->pixels;
}

static void render_one_worker_frame(
    struct render_worker_ctx *ctx,
    wui_tk_framebuffer_history *hist,
    uint64_t tick,
    bool fresh) {
    ctx->src.frame_tick = tick;
    const wui_tk_grid_view view = {
        .font = {0},
        .source = &ctx->src,
        .ops = &concurrent_grid_ops,
        .rect = wui_tk_rect2i_make(0, 0, ctx->width, ctx->height),
        .cells = { ctx->src.cols, ctx->src.rows },
        .default_fg = ctx->src.fg,
        .default_bg = ctx->src.bg,
        .cursor_color = 0xFFFF8800u,
    };
    wui_tk_framebuffer fb = {
        .pixels = ctx->pixels,
        .history = hist,
        .acquire_pixels = acquire_worker_fb,
        .acquire_pixels_ud = ctx,
        .size = { ctx->width, ctx->height },
        .fresh = fresh,
    };
    const wui_tk_damage no_ui = {0};
    const wui_tk_grid_frame frame = {
        .grid = &view,
        .ui_font = {0},
        .ui_damage = &no_ui,
        .base = ctx->src.bg,
        .repaint = fresh,
        .cpu_only = true,
    };
    wui_tk_grid_result res = wui_tk_renderer_draw_grid(ctx->renderer, &fb, &frame);
    assert(!wui_tk_damage_is_empty(&res.damage));
}

static void *render_worker_main(void *ud) {
    struct render_worker_ctx *ctx = (struct render_worker_ctx *)ud;
    wui_tk_framebuffer_history hist = {0};
    for (int i = 0; i < ctx->rounds; i++) {
        render_one_worker_frame(ctx, &hist, (uint64_t)i, i == 0);
    }
    wui_tk_framebuffer_history_release(&hist);

    uint32_t lit = 0u;
    for (size_t i = 0u; i < ctx->pixel_count; i++) {
        if (ctx->pixels[i] != ctx->src.bg) {
            lit++;
        }
    }
    ctx->lit_ok = lit > 0u;
    return NULL;
}

static void test_concurrent_renderers_and_destroy_one(void) {
    /* 32 x 40 = 1,280 cells exceeds the 1,024-cell serial threshold so each
     * renderer runs its 2-thread worker pool in parallel glyph-cache mode. */
    enum { GRID_ROWS = 32, GRID_COLS = 40 };
    wui_tk_font_session *a = NULL;
    wui_tk_font_session *b = NULL;
    assert(wui_tk_font_new_session(&a) == WUI_TK_OK);
    assert(wui_tk_font_new_session(&b) == WUI_TK_OK);
    assert(wui_tk_font_set_settings(a, &(wui_tk_font_settings){
               .cell_size_pt = 10,
               .hinting = WUI_TK_FONT_HINT_SLIGHT,
               .antialias = WUI_TK_FONT_AA_GRAYSCALE,
           }) == WUI_TK_OK);
    assert(wui_tk_font_set_settings(b, &(wui_tk_font_settings){
               .cell_size_pt = 18,
               .hinting = WUI_TK_FONT_HINT_SLIGHT,
               .antialias = WUI_TK_FONT_AA_GRAYSCALE,
           }) == WUI_TK_OK);

    struct render_worker_ctx wa = {
        .fonts = a,
        .renderer = wui_tk_renderer_create(&(wui_tk_renderer_desc){
            .disable_gpu = true,
            .cpu_threads = 2,
            .fonts = a,
        }),
        .src = {
            .expected_fonts = a,
            .rows = GRID_ROWS,
            .cols = GRID_COLS,
            .fg = 0xFFE8EEF5u,
            .bg = 0xFF101820u,
        },
        .rounds = 12,
    };
    struct render_worker_ctx wb = {
        .fonts = b,
        .renderer = wui_tk_renderer_create(&(wui_tk_renderer_desc){
            .disable_gpu = true,
            .cpu_threads = 2,
            .fonts = b,
        }),
        .src = {
            .expected_fonts = b,
            .rows = GRID_ROWS,
            .cols = GRID_COLS,
            .fg = 0xFFFFF0D0u,
            .bg = 0xFF181020u,
        },
        .rounds = 12,
    };
    assert(wa.renderer != NULL && wb.renderer != NULL);
    assert(wui_tk_grid_get_cell_metrics(a, (wui_tk_grid_font){0}, &wa.metrics) == WUI_TK_OK);
    assert(wui_tk_grid_get_cell_metrics(b, (wui_tk_grid_font){0}, &wb.metrics) == WUI_TK_OK);
    assert(wb.metrics.cell_h > wa.metrics.cell_h);

    wa.width = wa.src.cols * wa.metrics.cell_w;
    wa.height = wa.src.rows * wa.metrics.cell_h;
    wa.pixel_count = (size_t)wa.width * (size_t)wa.height;
    wa.pixels = (uint32_t *)calloc(wa.pixel_count, sizeof(uint32_t));
    wb.width = wb.src.cols * wb.metrics.cell_w;
    wb.height = wb.src.rows * wb.metrics.cell_h;
    wb.pixel_count = (size_t)wb.width * (size_t)wb.height;
    wb.pixels = (uint32_t *)calloc(wb.pixel_count, sizeof(uint32_t));
    assert(wa.pixels != NULL && wb.pixels != NULL);

    pthread_t ta, tb;
    assert(pthread_create(&ta, NULL, render_worker_main, &wa) == 0);
    assert(pthread_create(&tb, NULL, render_worker_main, &wb) == 0);
    assert(pthread_join(ta, NULL) == 0);
    assert(pthread_join(tb, NULL) == 0);
    assert(atomic_load(&wa.src.font_mismatches) == 0u);
    assert(atomic_load(&wb.src.font_mismatches) == 0u);
    assert(atomic_load(&wa.src.rows_read) > 0u);
    assert(atomic_load(&wb.src.rows_read) > 0u);
    assert(wa.lit_ok && wb.lit_ok);

    /* Capture baseline for Session B, then destroy renderer A and Session A. */
    uint32_t *baseline_b = (uint32_t *)malloc(wb.pixel_count * sizeof(uint32_t));
    assert(baseline_b != NULL);
    wui_tk_framebuffer_history hist_b = {0};
    render_one_worker_frame(&wb, &hist_b, 99u, true);
    memcpy(baseline_b, wb.pixels, wb.pixel_count * sizeof(uint32_t));
    wui_tk_framebuffer_history_release(&hist_b);

    wui_tk_renderer_destroy(wa.renderer);
    wa.renderer = NULL;
    wui_tk_font_done_session(a);
    a = NULL;
    free(wa.pixels);
    wa.pixels = NULL;

    /* Session B must keep rendering identical output after Session A is gone. */
    for (int i = 0; i < 4; i++) {
        memset(wb.pixels, 0, wb.pixel_count * sizeof(uint32_t));
        wui_tk_framebuffer_history hist_after = {0};
        render_one_worker_frame(&wb, &hist_after, 99u, true);
        wui_tk_framebuffer_history_release(&hist_after);
        assert(memcmp(wb.pixels, baseline_b, wb.pixel_count * sizeof(uint32_t)) == 0);
    }
    assert(atomic_load(&wb.src.font_mismatches) == 0u);

    free(baseline_b);
    free(wb.pixels);
    wui_tk_renderer_destroy(wb.renderer);
    wui_tk_grid_thread_scratch_release();
    wui_tk_shadow_release_thread_cache();
    wui_tk_font_done_session(b);
}
#endif

static void test_null_fonts_degradation(void) {
    assert(wui_tk_gpu_sync_font_atlas(NULL, NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_audit_prepare(NULL, 1.0f);

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 64.0f, 32.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
               &scene, wui_tk_rect2f_make(4.0f, 4.0f, 20.0f, 16.0f),
               wui_tk_rgb(80, 140, 220), 0.0f, wui_tk_rgba(0, 0, 0, 0), 0.0f,
               WUI_TK_CORNER_NONE) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run(
               &scene, wui_tk_rect2f_make(6.0f, 6.0f, 40.0f, 16.0f), WUI_TK_LIT("Null"),
               WUI_TK_FONT_REGULAR, 12.0f, 0.0f, wui_tk_rgb(255, 255, 255)) == WUI_TK_OK);

    wui_tk_centering_audit ca = {0};
    assert(wui_tk_audit_centering(&scene, NULL, 1.0f, NULL, &ca) == WUI_TK_OK);
    wui_tk_centering_audit_destroy(&ca);

    wui_tk_scene_lint_report lint = {0};
    assert(wui_tk_audit_scene_lint(&scene, NULL, NULL, &lint) == WUI_TK_OK);
    wui_tk_scene_lint_report_destroy(&lint);

#ifdef WUI_TK_ENABLE_CPU_RENDER
    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .fonts = NULL,
    });
    assert(r != NULL);
    assert(wui_tk_renderer_sync_font_atlas(r) == WUI_TK_OK);

    uint32_t px[64 * 32] = {0};
    assert(wui_tk_renderer_render_xrgb(
               r, &scene, px, 64, 32, 64, wui_tk_rect2i_make(0, 0, 64, 32),
               wui_tk_rgb(10, 12, 14), 1.0f, 0u) == WUI_TK_OK);
    /* Solid rect inside the scene still renders exact RGB values without a font session. */
    uint32_t inside = px[10 * 64 + 10];
    assert(((inside >> 16) & 0xFFu) == 80u && ((inside >> 8) & 0xFFu) == 140u &&
           (inside & 0xFFu) == 220u);

    /* Pixel scene with OP_GRID_TEXT and fonts == NULL degrades cleanly without crashing. */
    wui_tk_scene px_scene = {0};
    assert(wui_tk_scene_add_rect_px(
               &px_scene, wui_tk_rect2i_make(2, 2, 12, 12),
               wui_tk_color_from_argb32(0xFF224466u)) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_text_px(
               &px_scene, wui_tk_rect2i_make(2, 2, 32, 16),
               (wui_tk_grid_text_style){ .advance = 8, .cell_h = 16 },
               wui_tk_rgb(255, 255, 255), WUI_TK_LIT("NoFont")) == WUI_TK_OK);
    uint32_t clipped[64 * 32] = {0};
    wui_tk_render_scene_cpu_clipped(
        &px_scene, NULL, NULL, clipped, 64, 32, 64, wui_tk_rect2i_make(0, 0, 64, 32));
    assert(clipped[4 * 64 + 4] == 0xFF224466u);
    wui_tk_scene_destroy(&px_scene);
    wui_tk_renderer_destroy(r);
#endif
    wui_tk_scene_destroy(&scene);
}

int main(void) {
    wui_tk_srgb_build_luts();
    test_concurrent_settings_and_metrics();
    test_attach_dir_and_file_isolation();
    test_grapheme_table_isolation();
#ifdef WUI_TK_ENABLE_CPU_RENDER
    test_cell_lcd_mode_change();
#endif
#ifdef __linux__
    test_truncated_font_file(0);
    test_truncated_font_file(4 * 1024 * 1024);
#endif
    test_six_session_tls_eviction();
#if defined(WUI_TK_ENABLE_CELL_GRID) && defined(WUI_TK_ENABLE_CPU_RENDER)
    test_concurrent_renderers_and_destroy_one();
#endif
    test_null_fonts_degradation();

#if defined(__linux__) && !defined(WUI_TK_USE_CORETEXT) && \
    !defined(__SANITIZE_ADDRESS__)
    assert(!wui_tk_test_proc_maps_contains("libfontconfig.so"));
#endif
    printf("test_font_sessions: all assertions passed\n");
    return 0;
}
