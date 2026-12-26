/* Deterministic pixel regression tests for cell-aligned Powerline synthesis and
 * horizontal LCD subpixel suppression on non-synthesized Powerline glyphs. */

#define _GNU_SOURCE
#include "../font/fc_pin.h"
#include "../font/fixture_font.h"
#include "font/internal/cell_font.h"
#include "wui_tk/font.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#  include <unistd.h>
#endif

static const uint32_t k_synthesized[] = {
    0xE0B0u, 0xE0B1u, 0xE0B2u, 0xE0B3u,
    0xE0B4u, 0xE0B5u, 0xE0B6u, 0xE0B7u,
    0xE0B8u, 0xE0B9u, 0xE0BAu, 0xE0BBu,
    0xE0BCu, 0xE0BDu, 0xE0BEu, 0xE0BFu,
    0xE0D6u, 0xE0D7u,
};

static uint8_t px_r(uint32_t c) { return (uint8_t)((c >> 16) & 0xFFu); }
static uint8_t px_g(uint32_t c) { return (uint8_t)((c >> 8) & 0xFFu); }
static uint8_t px_b(uint32_t c) { return (uint8_t)(c & 0xFFu); }

static bool chan_between(uint8_t v, uint8_t a, uint8_t b) {
    uint8_t lo = a < b ? a : b;
    uint8_t hi = a > b ? a : b;
    return v >= lo && v <= hi;
}

static bool px_between_rgb(uint32_t px, uint32_t a, uint32_t b) {
    return chan_between(px_r(px), px_r(a), px_r(b)) &&
           chan_between(px_g(px), px_g(a), px_g(b)) &&
           chan_between(px_b(px), px_b(a), px_b(b));
}

static int row_alpha_sum(const wui_tk_glyph *g, int y) {
    int sum = 0;
    for (int x = 0; x < (int)g->width; x++) {
        sum += g->alpha[y][x];
    }
    return sum;
}

static void assert_mirror_pair(uint32_t left_cp, uint32_t right_cp, int cw, int ch) {
    wui_tk_glyph a = {0}, b = {0};
    assert(wui_tk_draw_cell_aligned_symbol(left_cp, &a));
    assert(wui_tk_draw_cell_aligned_symbol(right_cp, &b));
    assert(a.width == (uint16_t)cw && a.height == (uint16_t)ch);
    assert(b.width == (uint16_t)cw && b.height == (uint16_t)ch);
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            assert(a.alpha[y][x] == b.alpha[y][cw - 1 - x]);
        }
    }
    wui_tk_glyph_release(&a);
    wui_tk_glyph_release(&b);
}

static void assert_complement_pair(uint32_t cp_a, uint32_t cp_b, int cw, int ch) {
    wui_tk_glyph a = {0}, b = {0};
    assert(wui_tk_draw_cell_aligned_symbol(cp_a, &a));
    assert(wui_tk_draw_cell_aligned_symbol(cp_b, &b));
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            int sum = (int)a.alpha[y][x] + (int)b.alpha[y][x];
            assert(sum >= 254 && sum <= 256);
        }
    }
    wui_tk_glyph_release(&a);
    wui_tk_glyph_release(&b);
}

static void test_classification_and_geometry(void) {
    for (size_t i = 0u; i < sizeof(k_synthesized) / sizeof(k_synthesized[0]); i++) {
        assert(wui_tk_is_cell_aligned_symbol(k_synthesized[i]));
    }
    /* Powerline extras that remain font-rasterized must not be synthesized. */
    for (uint32_t cp = 0xE0A0u; cp <= 0xE0AFu; cp++) {
        assert(!wui_tk_is_cell_aligned_symbol(cp));
    }
    for (uint32_t cp = 0xE0C0u; cp <= 0xE0D5u; cp++) {
        assert(!wui_tk_is_cell_aligned_symbol(cp));
    }
    assert(!wui_tk_is_cell_aligned_symbol(0xE0D8u));

    static const struct {
        int cw;
        int ch;
    } sizes[] = {
        { 8, 17 },
        { 10, 20 },
        { 16, 34 },
        { 18, 38 },
        { 6, 16 },
        { 2, 4 },
    };

    for (size_t si = 0u; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        int cw = sizes[si].cw;
        int ch = sizes[si].ch;
        wui_tk_cell_metrics m = {
            .cell_w = cw,
            .cell_h = ch,
            .baseline = ch - ch / 4,
            .pixel_size = ch,
            .ink_rows = ch,
        };
        wui_tk_font_thread_metrics_set(&m);

        /* Every synthesized glyph keeps exact cell bounds, grayscale alpha only,
         * and consistent row ink masks. */
        for (size_t i = 0u; i < sizeof(k_synthesized) / sizeof(k_synthesized[0]); i++) {
            wui_tk_glyph g = {0};
            assert(wui_tk_draw_cell_aligned_symbol(k_synthesized[i], &g));
            assert(g.width == (uint16_t)cw && g.height == (uint16_t)ch);
            assert(g.x_offset == 0 && g.y_offset == 0);
            assert(!g.has_subpx_ink && !g.has_color);
            bool any_ink = false;
            for (int y = 0; y < ch; y++) {
                for (int x = 0; x < cw; x++) {
                    bool inked = wui_tk_glyph_inked(&g, y, x);
                    assert(inked == (g.alpha[y][x] != 0u));
                    if (inked) {
                        any_ink = true;
                    }
                }
            }
            assert(any_ink);
            wui_tk_glyph_release(&g);
        }

        /* Exact horizontal mirror pairs. */
        assert_mirror_pair(0xE0B0u, 0xE0B2u, cw, ch);
        assert_mirror_pair(0xE0B1u, 0xE0B3u, cw, ch);
        assert_mirror_pair(0xE0B4u, 0xE0B6u, cw, ch);
        assert_mirror_pair(0xE0B5u, 0xE0B7u, cw, ch);
        assert_mirror_pair(0xE0B8u, 0xE0BAu, cw, ch);
        assert_mirror_pair(0xE0BCu, 0xE0BEu, cw, ch);
        assert_mirror_pair(0xE0B9u, 0xE0BBu, cw, ch);
        assert_mirror_pair(0xE0BFu, 0xE0BDu, cw, ch);
        assert_mirror_pair(0xE0D7u, 0xE0D6u, cw, ch);

        /* Exact complement pairs. */
        assert_complement_pair(0xE0B0u, 0xE0D7u, cw, ch);
        assert_complement_pair(0xE0B2u, 0xE0D6u, cw, ch);
        assert_complement_pair(0xE0B8u, 0xE0BEu, cw, ch);
        assert_complement_pair(0xE0BAu, 0xE0BCu, cw, ch);

        /* Redundant slash aliases match identically. */
        wui_tk_glyph s1 = {0}, s2 = {0};
        assert(wui_tk_draw_cell_aligned_symbol(0xE0B9u, &s1));
        assert(wui_tk_draw_cell_aligned_symbol(0xE0BFu, &s2));
        for (int y = 0; y < ch; y++) {
            assert(memcmp(s1.alpha[y], s2.alpha[y], (size_t)cw) == 0);
        }
        wui_tk_glyph_release(&s1);
        wui_tk_glyph_release(&s2);

        /* Rounded cap vs hard triangle silhouette checks on realistic cell sizes. */
        if (cw >= 6) {
            wui_tk_glyph cap = {0}, tri = {0};
            assert(wui_tk_draw_cell_aligned_symbol(0xE0B4u, &cap));
            assert(wui_tk_draw_cell_aligned_symbol(0xE0B0u, &tri));

            /* Exact top/bottom vertical symmetry. */
            for (int y = 0; y < ch; y++) {
                assert(memcmp(cap.alpha[y], cap.alpha[ch - 1 - y], (size_t)cw) == 0);
                assert(memcmp(tri.alpha[y], tri.alpha[ch - 1 - y], (size_t)cw) == 0);
            }

            /* Rounded cap join column x=0 is 255 on every interior row and high-coverage
             * tangent AA on row 0 and row ch-1; reaches full cell width at mid-height. */
            assert(cap.alpha[0][0] >= 240u);
            assert(cap.alpha[ch - 1][0] >= 240u);
            for (int y = 1; y < ch - 1; y++) {
                assert(cap.alpha[y][0] == 255u);
            }
            assert(cap.alpha[ch / 2][cw - 1] >= 200u);
            assert(cap.alpha[0][cw - 1] == 0u);

            /* Monotonic bulge from top to mid-height; strictly fuller than a triangle at H/4. */
            for (int y = 1; y <= ch / 2; y++) {
                assert(row_alpha_sum(&cap, y) >= row_alpha_sum(&cap, y - 1));
                assert(row_alpha_sum(&tri, y) >= row_alpha_sum(&tri, y - 1));
            }
            assert(row_alpha_sum(&cap, ch / 4) > row_alpha_sum(&tri, ch / 4));

            /* Hard triangle reaches full height and apex, and is solid along the interior join. */
            assert(tri.alpha[0][0] > 0u);
            assert(tri.alpha[ch - 1][0] > 0u);
            assert(tri.alpha[ch / 2][cw - 1] > 0u);
            assert(tri.alpha[0][cw - 1] == 0u);
            for (int y = 0; y < ch; y++) {
                if (2 * cw * y >= ch && 2 * cw * (ch - 1 - y) >= ch) {
                    assert(tri.alpha[y][0] == 255u);
                }
            }

            wui_tk_glyph_release(&cap);
            wui_tk_glyph_release(&tri);
        }
    }
}

enum {
    TEST_ROWS = 6,
    TEST_COLS = 8,
};

#define COL_BG  0xFF1E1E2Eu
#define COL_YEL 0xFFF9E2AFu
#define COL_BLU 0xFF89B4FAu
#define COL_LAV 0xFFCDD6F4u

struct pl_grid {
    wui_tk_grid_cell cells[TEST_ROWS][TEST_COLS];
};

static wui_tk_grid_cell make_cell(uint32_t cp, uint32_t fg, uint32_t bg, bool blank) {
    return (wui_tk_grid_cell){
        .fg = fg,
        .bg = bg,
        .text = cp,
        .ul = fg,
        .style = WUI_TK_FONT_STYLE_NONE,
        .flags = blank ? WUI_TK_CELL_BLANK : 0u,
    };
}

static void pl_read_row(const void *source, wui_tk_font_session *fonts, int32_t row,
                        int32_t c0, int32_t c1, wui_tk_grid_cell *out) {
    (void)fonts;
    const struct pl_grid *g = (const struct pl_grid *)source;
    for (int32_t c = c0; c < c1; c++) {
        out[c - c0] = g->cells[row][c];
    }
}

static uint64_t pl_row_key(const void *source, int32_t row) {
    (void)source;
    return (uint64_t)(row + 1);
}

static const wui_tk_grid_ops pl_grid_ops = {
    .read_row = pl_read_row,
    .row_key = pl_row_key,
};

struct fb_ctx {
    uint32_t *pixels;
    int w;
    int h;
};

static uint32_t *fb_acquire(void *ud, wui_tk_vec2i size) {
    struct fb_ctx *c = (struct fb_ctx *)ud;
    assert(size.x == c->w && size.y == c->h);
    return c->pixels;
}

static void populate_pl_grid(struct pl_grid *g) {
    for (int r = 0; r < TEST_ROWS; r++) {
        for (int c = 0; c < TEST_COLS; c++) {
            g->cells[r][c] = make_cell(' ', COL_YEL, COL_BG, true);
        }
    }
    /* Row 0: Yellow rounded pill (E0B6 + solid + E0B4). */
    g->cells[0][0] = make_cell(0xE0B6u, COL_YEL, COL_BG, false);
    g->cells[0][1] = make_cell(' ', COL_BG, COL_YEL, true);
    g->cells[0][2] = make_cell(0xE0B4u, COL_YEL, COL_BG, false);

    /* Row 1: Two-tone joined statusline pill (yazi NOR + 8.7K pattern). */
    g->cells[1][0] = make_cell(0xE0B6u, COL_BLU, COL_BG, false);
    g->cells[1][1] = make_cell(' ', COL_BG, COL_BLU, true);
    g->cells[1][2] = make_cell(0xE0B4u, COL_BLU, COL_LAV, false);
    g->cells[1][3] = make_cell(' ', COL_BG, COL_LAV, true);
    g->cells[1][4] = make_cell(0xE0B4u, COL_LAV, COL_BG, false);

    /* Row 2: Hard triangles (E0B2 + solid + E0B0 + solid + E0B0). */
    g->cells[2][0] = make_cell(0xE0B2u, COL_YEL, COL_BG, false);
    g->cells[2][1] = make_cell(' ', COL_BG, COL_YEL, true);
    g->cells[2][2] = make_cell(0xE0B0u, COL_YEL, COL_BLU, false);
    g->cells[2][3] = make_cell(' ', COL_BG, COL_BLU, true);
    g->cells[2][4] = make_cell(0xE0B0u, COL_BLU, COL_BG, false);

    /* Row 3: Inverted hard dividers (E0D7 + solid + E0D6). */
    g->cells[3][0] = make_cell(0xE0D7u, COL_YEL, COL_BG, false);
    g->cells[3][1] = make_cell(' ', COL_BG, COL_YEL, true);
    g->cells[3][2] = make_cell(0xE0D6u, COL_YEL, COL_BG, false);

    /* Row 4: Diagonal triangles (E0BA + solid + E0B8, E0BE + solid + E0BC). */
    g->cells[4][0] = make_cell(0xE0BAu, COL_BLU, COL_BG, false);
    g->cells[4][1] = make_cell(' ', COL_BG, COL_BLU, true);
    g->cells[4][2] = make_cell(0xE0B8u, COL_BLU, COL_BG, false);
    g->cells[4][4] = make_cell(0xE0BEu, COL_LAV, COL_BG, false);
    g->cells[4][5] = make_cell(' ', COL_BG, COL_LAV, true);
    g->cells[4][6] = make_cell(0xE0BCu, COL_LAV, COL_BG, false);

    /* Row 5: Thin dividers (E0B1, E0B3, E0B5, E0B7, E0B9, E0BB, E0BD, E0BF). */
    static const uint32_t thins[TEST_COLS] = {
        0xE0B1u, 0xE0B3u, 0xE0B5u, 0xE0B7u,
        0xE0B9u, 0xE0BBu, 0xE0BDu, 0xE0BFu,
    };
    for (int c = 0; c < TEST_COLS; c++) {
        g->cells[5][c] = make_cell(thins[c], COL_BG, COL_BLU, false);
    }
}

static uint32_t *render_pl_grid(wui_tk_font_aa_mode aa, uint32_t scale_120,
                                int *out_cw, int *out_ch, int *out_w, int *out_h) {
    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    wui_tk_font_settings fs = {
        .cell_size_pt = 10,
        .hinting = WUI_TK_FONT_HINT_SLIGHT,
        .antialias = aa,
    };
    assert(wui_tk_font_set_settings(fonts, &fs) == WUI_TK_OK);

    wui_tk_grid_font gf = { .size_pt = 10, .scale_120 = scale_120 };
    wui_tk_grid_cell_metrics m = {0};
    assert(wui_tk_grid_get_cell_metrics(fonts, gf, &m) == WUI_TK_OK);
    assert(m.cell_w > 0 && m.cell_h > 0);

    int w = m.cell_w * TEST_COLS;
    int h = m.cell_h * TEST_ROWS;
    uint32_t *pixels = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(*pixels));
    assert(pixels != NULL);

    struct pl_grid grid;
    populate_pl_grid(&grid);

    wui_tk_renderer *renderer = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .cpu_threads = 1,
        .fonts = fonts,
    });
    assert(renderer != NULL);

    struct fb_ctx fbc = { .pixels = pixels, .w = w, .h = h };
    wui_tk_framebuffer_history hist = {0};
    const wui_tk_grid_view view = {
        .font = gf,
        .source = &grid,
        .ops = &pl_grid_ops,
        .rect = wui_tk_rect2i_make(0, 0, w, h),
        .cells = { TEST_COLS, TEST_ROWS },
        .default_fg = COL_YEL,
        .default_bg = COL_BG,
        .cursor_color = 0xFFFF8800u,
    };
    wui_tk_framebuffer fb = {
        .pixels = pixels,
        .history = &hist,
        .acquire_pixels = fb_acquire,
        .acquire_pixels_ud = &fbc,
        .size = { w, h },
        .fresh = true,
    };
    const wui_tk_damage no_ui = {0};
    const wui_tk_grid_frame frame = {
        .grid = &view,
        .ui_font = gf,
        .ui_damage = &no_ui,
        .base = COL_BG,
        .repaint = true,
        .cpu_only = true,
    };
    wui_tk_grid_result res = wui_tk_renderer_draw_grid(renderer, &fb, &frame);
    assert(!wui_tk_damage_is_empty(&res.damage));

    wui_tk_framebuffer_history_release(&hist);
    wui_tk_renderer_destroy(renderer);
    wui_tk_font_done_session(fonts);

    *out_cw = m.cell_w;
    *out_ch = m.cell_h;
    *out_w = w;
    *out_h = h;
    return pixels;
}

static void verify_rendered_pixels_at_scale(uint32_t scale_120) {
    int cw_g = 0, ch_g = 0, w_g = 0, h_g = 0;
    int cw_r = 0, ch_r = 0, w_r = 0, h_r = 0;
    int cw_b = 0, ch_b = 0, w_b = 0, h_b = 0;

    uint32_t *px_gray = render_pl_grid(WUI_TK_FONT_AA_GRAYSCALE, scale_120, &cw_g, &ch_g, &w_g, &h_g);
    uint32_t *px_rgb  = render_pl_grid(WUI_TK_FONT_AA_RGB,       scale_120, &cw_r, &ch_r, &w_r, &h_r);
    uint32_t *px_bgr  = render_pl_grid(WUI_TK_FONT_AA_BGR,       scale_120, &cw_b, &ch_b, &w_b, &h_b);

    assert(cw_g == cw_r && ch_g == ch_r && w_g == w_r && h_g == h_r);
    assert(cw_g == cw_b && ch_g == ch_b && w_g == w_b && h_g == h_b);

    /* Synthesized Powerline glyphs must be 100% immune to LCD subpixel AA modes. */
    assert(memcmp(px_gray, px_rgb, (size_t)w_g * (size_t)h_g * sizeof(uint32_t)) == 0);
    assert(memcmp(px_gray, px_bgr, (size_t)w_g * (size_t)h_g * sizeof(uint32_t)) == 0);

    const int cw = cw_g, ch = ch_g, w = w_g;

    /* Row 0: [U+E0B6][solid YEL][U+E0B4] — exact join-edge pixel equality & rounded silhouette. */
    for (int y = 0; y < ch; y++) {
        const uint32_t *row = px_rgb + (size_t)y * (size_t)w;
        /* Every pixel in both caps lies cleanly between COL_BG and COL_YEL (no color fringing). */
        for (int x = 0; x < cw; x++) {
            assert(px_between_rgb(row[x], COL_BG, COL_YEL));
            assert(px_between_rgb(row[2 * cw + x], COL_BG, COL_YEL));
            /* Horizontal mirror symmetry between U+E0B6 and U+E0B4. */
            assert(row[x] == row[2 * cw + (cw - 1 - x)]);
        }
        /* Adjacent solid cell is exact COL_YEL. */
        assert(row[cw] == COL_YEL && row[2 * cw - 1] == COL_YEL);
        if (y >= 1 && y <= ch - 2) {
            /* Exact join-edge pixel equality: zero 1 px seam on both left and right caps. */
            assert(row[cw - 1] == COL_YEL);
            assert(row[2 * cw] == COL_YEL);
        } else {
            /* Top and bottom rows of join edge remain inked with near-solid tangent coverage. */
            assert(row[cw - 1] != COL_BG && row[2 * cw] != COL_BG);
            assert(px_r(row[cw - 1]) >= px_r(COL_YEL) - 10u);
            assert(px_g(row[cw - 1]) >= px_g(COL_YEL) - 10u);
            assert(px_b(row[cw - 1]) >= px_b(COL_YEL) - 10u);
        }
    }
    /* Rounded silhouette: outer corners are background, mid-height reaches outer edges. */
    assert(px_rgb[0] == COL_BG);
    assert(px_rgb[3 * cw - 1] == COL_BG);
    assert(px_rgb[(ch / 2) * w + 0] != COL_BG);
    assert(px_rgb[(ch / 2) * w + (3 * cw - 1)] != COL_BG);

    /* Row 1: Two-tone statusline pill [E0B6 BLU][BLU][E0B4 BLU/LAV][LAV][E0B4 LAV/BG]. */
    for (int y = 0; y < ch; y++) {
        const uint32_t *row = px_rgb + (size_t)(ch + y) * (size_t)w;
        for (int x = 0; x < cw; x++) {
            assert(px_between_rgb(row[2 * cw + x], COL_BLU, COL_LAV));
        }
        if (y >= 1 && y <= ch - 2) {
            assert(row[cw - 1] == COL_BLU);
            assert(row[2 * cw] == COL_BLU);
            assert(row[4 * cw] == COL_LAV);
        }
    }
    assert(px_rgb[(ch + 0) * w + (3 * cw - 1)] == COL_LAV);

    /* Row 2: Hard triangles [E0B2 YEL][YEL][E0B0 YEL/BLU][BLU][E0B0 BLU/BG]. */
    for (int y = 0; y < ch; y++) {
        const uint32_t *row = px_rgb + (size_t)(2 * ch + y) * (size_t)w;
        for (int x = 0; x < cw; x++) {
            assert(px_between_rgb(row[x], COL_BG, COL_YEL));
            assert(px_between_rgb(row[2 * cw + x], COL_YEL, COL_BLU));
            assert(px_between_rgb(row[4 * cw + x], COL_BG, COL_BLU));
        }
        if (2 * cw * y >= ch && 2 * cw * (ch - 1 - y) >= ch) {
            assert(row[cw - 1] == COL_YEL);
            assert(row[2 * cw] == COL_YEL);
            assert(row[4 * cw] == COL_BLU);
        }
    }
    assert(px_rgb[(2 * ch + ch / 2) * w + 0] != COL_BG);
    assert(px_rgb[(2 * ch + ch / 2) * w + (5 * cw - 1)] != COL_BG);

    /* Row 3: Inverted hard dividers [E0D7 YEL][YEL][E0D6 YEL]. */
    for (int y = 0; y < ch; y++) {
        const uint32_t *row = px_rgb + (size_t)(3 * ch + y) * (size_t)w;
        for (int x = 0; x < cw; x++) {
            assert(row[x] == row[2 * cw + (cw - 1 - x)]);
            assert(px_between_rgb(row[x], COL_BG, COL_YEL));
        }
    }
    /* Top and bottom rows span the full width on the outer edge; mid-height notches inward. */
    assert(px_rgb[(3 * ch + 0) * w + (cw - 1)] == COL_YEL);
    assert(px_rgb[(3 * ch + 0) * w + (2 * cw)] == COL_YEL);
    assert(px_rgb[(3 * ch + ch - 1) * w + (cw - 1)] == COL_YEL);
    assert(px_rgb[(3 * ch + ch - 1) * w + (2 * cw)] == COL_YEL);
    assert(px_rgb[(3 * ch + ch / 2) * w + 0] == COL_BG);
    assert(px_rgb[(3 * ch + ch / 2) * w + (3 * cw - 1)] == COL_BG);

    /* Row 4: Diagonal triangles [E0BA][BLU][E0B8] and [E0BE][LAV][E0BC]. */
    for (int y = 0; y < ch; y++) {
        const uint32_t *row = px_rgb + (size_t)(4 * ch + y) * (size_t)w;
        for (int x = 0; x < cw; x++) {
            assert(row[x] == row[2 * cw + (cw - 1 - x)]);
            assert(row[4 * cw + x] == row[6 * cw + (cw - 1 - x)]);
        }
    }
    /* Bottom edge of E0BA/E0B8 joins solid BLU; top edge of E0BE/E0BC joins solid LAV. */
    assert(px_rgb[(4 * ch + ch - 1) * w + (cw - 1)] == COL_BLU);
    assert(px_rgb[(4 * ch + ch - 1) * w + (2 * cw)] == COL_BLU);
    assert(px_rgb[(4 * ch + 0) * w + (5 * cw - 1)] == COL_LAV);
    assert(px_rgb[(4 * ch + 0) * w + (6 * cw)] == COL_LAV);

    /* Row 5: All thin dividers draw grayscale ink over COL_BLU without color fringing. */
    for (int c = 0; c < TEST_COLS; c++) {
        bool cell_inked = false;
        for (int y = 0; y < ch; y++) {
            const uint32_t *row = px_rgb + (size_t)(5 * ch + y) * (size_t)w;
            for (int x = 0; x < cw; x++) {
                uint32_t p = row[c * cw + x];
                assert(px_between_rgb(p, COL_BG, COL_BLU));
                if (p != COL_BLU) {
                    cell_inked = true;
                }
            }
        }
        assert(cell_inked);
    }

    free(px_gray);
    free(px_rgb);
    free(px_bgr);
}

static void test_grid_rendering_1x_and_2x(void) {
    verify_rendered_pixels_at_scale(120u);
    verify_rendered_pixels_at_scale(240u);
}

#if !defined(_WIN32) && !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
/* Non-synthesized Powerline Extra glyphs (U+E0C0..U+E0D5) rasterized through FreeType
 * must suppress horizontal LCD subpixel AA under WUI_TK_FONT_AA_RGB while regular ASCII
 * keeps subpixel coverage. */
static void test_powerline_extra_suppresses_lcd_subpx(void) {
    uint8_t ttf[FIXTURE_FONT_MAX_BYTES];
    size_t len = fixture_font_build_extra_range("WuiTkPlExtra", 0xE0C0u, 0xE0D5u, ttf, sizeof(ttf));
    assert(len > 0u);

    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0]) {
        tmp = "/tmp";
    }
    char path[512];
    int n = snprintf(path, sizeof(path), "%s/wui_tk_pl_extra_XXXXXX.ttf", tmp);
    assert(n > 0 && (size_t)n < sizeof(path));
    int fd = mkstemps(path, 4);
    assert(fd >= 0);
    ssize_t wrote = write(fd, ttf, len);
    assert(wrote == (ssize_t)len);
    assert(close(fd) == 0);

    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    wui_tk_font_settings fs = {
        .cell_family = path,
        .cell_size_pt = 12,
        .hinting = WUI_TK_FONT_HINT_SLIGHT,
        .antialias = WUI_TK_FONT_AA_RGB,
    };
    assert(wui_tk_font_set_settings(session, &fs) == WUI_TK_OK);
    assert(wui_tk_cell_font_init(session));

    wui_tk_font_instance *fi = wui_tk_font_instance_default(session);
    assert(fi != NULL);

    wui_tk_glyph g_ascii = {0};
    assert(wui_tk_font_instance_render_glyph(fi, (uint32_t)'A', WUI_TK_FONT_STYLE_NONE, &g_ascii));
    assert(g_ascii.has_subpx_ink == 1u);
    wui_tk_glyph_release(&g_ascii);

    for (uint32_t cp = 0xE0C0u; cp <= 0xE0D5u; cp++) {
        wui_tk_glyph g_pl = {0};
        assert(wui_tk_font_instance_render_glyph(fi, cp, WUI_TK_FONT_STYLE_NONE, &g_pl));
        assert(g_pl.has_subpx_ink == 0u);
        bool inked = false;
        for (int y = 0; y < wui_tk_glyph_rows(&g_pl); y++) {
            if (wui_tk_glyph_row_inked(&g_pl, y)) {
                inked = true;
                break;
            }
        }
        assert(inked);
        wui_tk_glyph_release(&g_pl);
    }

    wui_tk_font_done_session(session);
    unlink(path);
}
#endif

int main(void) {
    bool fc_retained = wui_tk_test_fc_retain();
    test_classification_and_geometry();
    test_grid_rendering_1x_and_2x();
#if !defined(_WIN32) && !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE)
    test_powerline_extra_suppresses_lcd_subpx();
#endif
    wui_tk_test_fc_release(fc_retained);
    puts("PASS: powerline cell-aligned synthesis and LCD subpixel suppression");
    return 0;
}
