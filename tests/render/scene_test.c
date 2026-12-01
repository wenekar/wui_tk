#include "font/internal/cell_resolver.h"
#include "render/cpu/cell_cache.h"
#include "render/cpu/decor.h"
#include "render/cpu/raster.h"
#include "render/internal/grid_walk.h"
#include "wui_tk/font.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"
#include "wui_tk/unicode.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static wui_tk_color from_argb(uint32_t v) {
    return wui_tk_rgba((uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, (uint8_t)(v >> 24));
}

static void fill_px(uint32_t *px, size_t n, uint32_t v) {
    for (size_t i = 0; i < n; i++) {
        px[i] = v;
    }
}

/* Resolves the default descriptor once per test process. */
static wui_tk_font_instance *default_fi(void) {
    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(NULL);
    assert(fi);
    return fi;
}

static void test_blend_modes_and_blend_rect(void) {
    enum { W = 4, H = 4 };
    static const struct {
        wui_tk_blend mode;
        uint32_t want;
    } cases[] = {
        { WUI_TK_BLEND_PREMUL, 0xFFFF007Fu },
        { WUI_TK_BLEND_ALPHA, 0xFF80007Fu },
        { WUI_TK_BLEND_ADDITIVE, 0xFF8000FFu },
        { WUI_TK_BLEND_MULTIPLY, 0xFF000000u },
        { WUI_TK_BLEND_NONE, 0x80FF0000u },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wui_tk_scene s = {0};
        wui_tk_scene_style st = {
            .color = from_argb(0x80FF0000u),
            .blend = cases[i].mode,
        };
        assert(wui_tk_scene_add_rect_f_px(
                   &s, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H), &st) == WUI_TK_OK);
        uint32_t out[W * H];
        fill_px(out, W * H, 0xFF0000FFu);
        wui_tk_render_scene_cpu_clipped(&s, NULL, out, W, H, W, wui_tk_rect2i_make(0, 0, W, H));
        wui_tk_scene_destroy(&s);
        for (int p = 0; p < W * H; p++) {
            assert(out[p] == cases[i].want);
        }
    }

    static const struct {
        wui_tk_blend mode;
        uint32_t a255;
        uint32_t a0;
    } edge_cases[] = {
        { WUI_TK_BLEND_PREMUL, 0xFFFF0000u, 0xFF0000FFu },
        { WUI_TK_BLEND_ALPHA, 0xFFFF0000u, 0xFF0000FFu },
        { WUI_TK_BLEND_ADDITIVE, 0xFFFF00FFu, 0xFF0000FFu },
        { WUI_TK_BLEND_MULTIPLY, 0xFF000000u, 0xFF000000u },
        { WUI_TK_BLEND_NONE, 0xFFFF0000u, 0x00FF0000u },
    };
    for (size_t i = 0; i < sizeof(edge_cases) / sizeof(edge_cases[0]); i++) {
        uint8_t alphas[2] = { 255u, 0u };
        uint32_t wants[2] = { edge_cases[i].a255, edge_cases[i].a0 };
        for (int k = 0; k < 2; k++) {
            wui_tk_scene s = {0};
            assert(wui_tk_scene_add_blend_rect_px(
                       &s, wui_tk_rect2i_make(1, 1, 2, 2),
                       from_argb(0x40FF0000u), alphas[k]) == WUI_TK_OK);
            s.ops[0].blend = edge_cases[i].mode;
            uint32_t out[W * H];
            fill_px(out, W * H, 0xFF0000FFu);
            wui_tk_render_scene_cpu_clipped(
                &s, NULL, out, W, H, W, wui_tk_rect2i_make(0, 0, W, H));
            wui_tk_scene_destroy(&s);
            for (int p = 0; p < W * H; p++) {
                int x = p % W, y = p / W;
                bool in = x >= 1 && x < 3 && y >= 1 && y < 3;
                assert(out[p] == (in ? wants[k] : 0xFF0000FFu));
            }
        }
    }
}

static void test_image_shapes_text_and_gradients(void) {
    static const uint32_t src[2 * 2] = {
        0xFF102030u, 0xFF405060u,
        0xFF708090u, 0xFFA0B0C0u,
    };
    wui_tk_image_ref img = {
        .pixels = src,
        .size = { 2, 2 },
        .gen = 1u,
    };
    wui_tk_grid_cell_metrics gm = {0};
    assert(wui_tk_grid_get_cell_metrics((wui_tk_grid_font){0}, &gm) == WUI_TK_OK);
    const wui_tk_grid_font desc = {0};

    wui_tk_scene s = {0};
    assert(wui_tk_scene_push_clip_px(&s, wui_tk_rect2i_make(1, 1, 2, 2)) == WUI_TK_OK);
    assert(wui_tk_scene_add_cpu_image_px(&s, wui_tk_vec2i_make(0, 0), &img) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&s) == WUI_TK_OK);
    assert(wui_tk_scene_add_rounded_rect_px(
               &s, wui_tk_rect2i_make(4, 2, 8, 8), 3, from_argb(0x80FF0000u)) == WUI_TK_OK);
    assert(wui_tk_scene_add_circle_px(
               &s, wui_tk_vec2i_make(18, 6), 4, from_argb(0xFF00FF00u), 200u) == WUI_TK_OK);
    assert(wui_tk_scene_add_shadow_px(
               &s, wui_tk_rect2i_make(24, 2, 8, 8), 2, 3, from_argb(0x80000000u)) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_text_px(
               &s, wui_tk_rect2i_make(0, 12, 24, gm.cell_h),
               (wui_tk_grid_text_style){ .advance = gm.cell_w, .cell_h = gm.cell_h },
               wui_tk_rgb(255, 255, 255), wui_tk_cstr("Hi")) == WUI_TK_OK);

    uint32_t out[40 * 40];
    fill_px(out, 40 * 40, 0xFF000000u);
    wui_tk_render_scene_cpu_clipped(&s, &desc, out, 40, 40, 40, wui_tk_rect2i_make(0, 0, 40, 40));
    assert(out[0 * 40 + 0] == 0xFF000000u);
    assert(out[1 * 40 + 1] == 0xFFA0B0C0u);
    assert((out[6 * 40 + 18] & 0x00FF00u) > 0u);
    bool text_ink = false;
    for (int y = 12; y < 12 + gm.cell_h && y < 40; y++) {
        for (int x = 0; x < 24; x++) {
            if (out[y * 40 + x] != 0xFF000000u) {
                text_ink = true;
            }
        }
    }
    assert(text_ink);
    wui_tk_scene_destroy(&s);

    s = (wui_tk_scene){0};
    assert(wui_tk_scene_add_linear_gradient_px(
               &s, wui_tk_rect2f_make(0.0f, 0.0f, 4.0f, 4.0f),
               wui_tk_vec2f_make(0.0f, 0.0f), wui_tk_vec2f_make(4.0f, 0.0f),
               from_argb(0xFFFF0000u), from_argb(0xFF0000FFu), NULL) == WUI_TK_OK);
    uint32_t gpx[16];
    fill_px(gpx, 16, 0u);
    wui_tk_render_scene_cpu_clipped(&s, &desc, gpx, 4, 4, 4, wui_tk_rect2i_make(0, 0, 4, 4));
    assert(gpx[0] == 0xFFDF0020u);
    assert(gpx[3] == 0xFF2000DFu);
    wui_tk_scene_destroy(&s);

    s = (wui_tk_scene){0};
    assert(wui_tk_scene_add_radial_gradient_px(
               &s, wui_tk_rect2f_make(0.0f, 0.0f, 4.0f, 4.0f),
               wui_tk_vec2f_make(0.5f, 0.5f), 0.25f,
               from_argb(0xFFFF0000u), from_argb(0xFF0000FFu), NULL) == WUI_TK_OK);
    fill_px(gpx, 16, 0u);
    wui_tk_render_scene_cpu_clipped(&s, &desc, gpx, 4, 4, 4, wui_tk_rect2i_make(0, 0, 4, 4));
    assert(gpx[0] == 0xFFFF0000u);
    for (int i = 1; i < 16; i++) {
        assert(gpx[i] == 0xFF0000FFu);
    }
    wui_tk_scene_destroy(&s);
}

/* ---- Resolved grid rows ---- */

enum { TEST_GRID_MAX_COLS = 48, TEST_GRID_MAX_ROWS = 8 };

/* A resolved grid snapshot the test adapter copies rows from. The test fills
 * cells the way a read_row adapter must: policy colors and flags applied, wide
 * tails carrying their head's text and style. */
struct test_grid {
    int rows;
    int cols;
    uint32_t default_fg;
    uint32_t default_bg;
    uint32_t cursor_color;
    wui_tk_grid_cell cells[TEST_GRID_MAX_ROWS][TEST_GRID_MAX_COLS];
    wui_tk_grid_line_size line_size[TEST_GRID_MAX_ROWS];
    uint64_t keys[TEST_GRID_MAX_ROWS];
};

static void test_grid_blank_row(struct test_grid *g, int row, uint32_t bg) {
    for (int c = 0; c < g->cols; c++) {
        g->cells[row][c] = (wui_tk_grid_cell){
            .fg = g->default_fg,
            .bg = bg,
            .text = ' ',
            .flags = WUI_TK_CELL_BLANK,
        };
    }
}

static void test_grid_init(struct test_grid *g, int rows, int cols, uint32_t fg, uint32_t bg) {
    memset(g, 0, sizeof(*g));
    assert(rows <= TEST_GRID_MAX_ROWS && cols <= TEST_GRID_MAX_COLS);
    g->rows = rows;
    g->cols = cols;
    g->default_fg = fg;
    g->default_bg = bg;
    g->cursor_color = 0xFFFF8800u;
    for (int r = 0; r < rows; r++) {
        g->line_size[r] = WUI_TK_LINE_SINGLE;
        g->keys[r] = 1u;
        test_grid_blank_row(g, r, bg);
    }
}

static void test_read_row(const void *source, int32_t row, int32_t c0, int32_t c1,
                          wui_tk_grid_cell *out) {
    const struct test_grid *g = (const struct test_grid *)source;
    if (row < 0 || row >= g->rows) {
        return;
    }
    for (int32_t c = c0; c < c1; c++) {
        out[c - c0] = (c >= 0 && c < g->cols)
            ? g->cells[row][c]
            : (wui_tk_grid_cell){ .fg = g->default_fg, .bg = g->default_bg,
                                  .text = ' ', .flags = WUI_TK_CELL_BLANK };
    }
}

static wui_tk_grid_line_size test_line_size(const void *source, int32_t row) {
    const struct test_grid *g = (const struct test_grid *)source;
    return (row >= 0 && row < g->rows) ? g->line_size[row] : WUI_TK_LINE_SINGLE;
}

static uint64_t test_row_key(const void *source, int32_t row) {
    const struct test_grid *g = (const struct test_grid *)source;
    return (row >= 0 && row < g->rows) ? g->keys[row] : 0u;
}

static const wui_tk_grid_ops test_ops = {
    .read_row = test_read_row,
    .line_size = test_line_size,
    .row_key = test_row_key,
};

/* Fills dst's row with the cell text of src. */
static void test_fill_text(struct test_grid *g, int row, int col, const char *text, uint32_t fg) {
    for (int i = 0; text[i]; i++) {
        assert(col + i < g->cols);
        g->cells[row][col + i] = (wui_tk_grid_cell){
            .fg = fg,
            .bg = g->default_bg,
            .text = (uint32_t)(unsigned char)text[i],
        };
    }
}

static void test_put_wide(struct test_grid *g, int row, int col, uint32_t cp, uint32_t fg) {
    assert(col + 1 < g->cols);
    g->cells[row][col] = (wui_tk_grid_cell){
        .fg = fg,
        .bg = g->default_bg,
        .text = cp,
        .style = WUI_TK_CELL_STYLE_WIDE,
        .flags = WUI_TK_CELL_WIDE,
    };
    /* The tail carries the head's text and style and its own colors. */
    g->cells[row][col + 1] = (wui_tk_grid_cell){
        .fg = fg,
        .bg = g->default_bg,
        .text = cp,
        .style = WUI_TK_CELL_STYLE_WIDE,
        .flags = WUI_TK_CELL_WIDE_TAIL,
    };
}

struct fake_fb_ctx {
    uint32_t *pixels;
    int32_t w;
    int32_t h;
};

static uint32_t *acquire_fake_fb(void *ud, wui_tk_vec2i size) {
    struct fake_fb_ctx *ctx = (struct fake_fb_ctx *)ud;
    if (size.x <= 0 || size.y <= 0) {
        return NULL;
    }
    uint32_t *p = (uint32_t *)realloc(
        ctx->pixels, (size_t)size.x * (size_t)size.y * sizeof(uint32_t));
    if (!p) {
        return NULL;
    }
    ctx->pixels = p;
    ctx->w = size.x;
    ctx->h = size.y;
    return p;
}

/* Renders one grid row through the scalar raster into dst, clipped to
 * [x0, x1). reach is the spill budget the renderer would carry. */
static void raster_row_once(
    const wui_tk_grid_view *view, wui_tk_font_instance *fi, const struct wui_tk_decor_set *ds,
    struct wui_tk_cell_cache *cc, struct wui_tk_raster_worker *rw, uint32_t *dst,
    int stride, int row, int x0, int x1, int cw, int ch, int cols, uint32_t l0_fg,
    uint32_t l0_bg, int reach) {
    struct wui_tk_cell_class *cls = wui_tk_cell_cache_begin(
        cc, wui_tk_vec2i_make(cw, ch), wui_tk_font_instance_cache_key(fi), l0_fg, l0_bg,
        cols, &rw->cache, 1);
    struct wui_tk_raster_frame rf = {
        .font = fi,
        .grid = view,
        .decor = ds,
        .cache = cls,
        .font_version = wui_tk_font_instance_cache_key(fi),
        .origin = dst,
        .stride = stride,
        .cw = cw,
        .ch = ch,
        .cols = cols,
        .width = cols * cw,
        .row0 = row,
    };
    struct wui_tk_raster_job job = { .row = row, .x0 = x0, .x1 = x1, .reach = reach };
    wui_tk_raster_row_fn fn = wui_tk_raster_row_for(WUI_TK_ISA_SCALAR);
    assert(fn(&rf, rw, &job) >= 0);
    wui_tk_cell_cache_publish(cc, cls, &rw->cache, 1);
}

/* Compares a clipped row paint with spill budget reach against the full row
 * paint inside [x0, x1). */
static void compare_row_clip_reach(
    const wui_tk_grid_view *view, wui_tk_font_instance *fi, const struct wui_tk_decor_set *ds,
    struct wui_tk_cell_cache *cc, struct wui_tk_raster_worker *rw, int row, int x0, int x1,
    int cw, int ch, int cols, uint32_t l0_fg, uint32_t l0_bg, int reach) {
    int width = cols * cw;
    size_t px = (size_t)width * (size_t)ch;
    uint32_t *full = (uint32_t *)calloc(px, sizeof(uint32_t));
    uint32_t *clip = (uint32_t *)calloc(px, sizeof(uint32_t));
    assert(full && clip);
    raster_row_once(view, fi, ds, cc, rw, full, width, row, 0, width, cw, ch, cols,
                    l0_fg, l0_bg, 0);
    raster_row_once(view, fi, ds, cc, rw, clip, width, row, x0, x1, cw, ch, cols,
                    l0_fg, l0_bg, reach);
    for (int y = 0; y < ch; y++) {
        for (int x = x0; x < x1; x++) {
            if (clip[(size_t)y * (size_t)width + (size_t)x] !=
                full[(size_t)y * (size_t)width + (size_t)x]) {
                fprintf(stderr,
                        "clip mismatch row %d reach %d at (%d,%d): clip %08x full %08x\n",
                        row, reach, x, y, clip[(size_t)y * (size_t)width + (size_t)x],
                        full[(size_t)y * (size_t)width + (size_t)x]);
            }
            assert(clip[(size_t)y * (size_t)width + (size_t)x] ==
                   full[(size_t)y * (size_t)width + (size_t)x]);
        }
    }
    free(full);
    free(clip);
}

/* Compares a clipped row paint against the full row paint inside the clip. */
static void compare_row_clip(
    const wui_tk_grid_view *view, wui_tk_font_instance *fi, const struct wui_tk_decor_set *ds,
    struct wui_tk_cell_cache *cc, struct wui_tk_raster_worker *rw, int row, int x0, int x1,
    int cw, int ch, int cols, uint32_t l0_fg, uint32_t l0_bg) {
    compare_row_clip_reach(view, fi, ds, cc, rw, row, x0, x1, cw, ch, cols, l0_fg, l0_bg,
                           cols * cw);
}

/* Builds a grid with one content case per row and compares clipped paints
 * against the full row: inside a ligature, at a selection-covered source color
 * boundary, from a wide tail, and across blank runs. A double-width row checks
 * its halved logical range. */
static void test_row_clip_equivalence(void) {
    enum { ROWS = 6, COLS = 24 };
    wui_tk_font_instance *fi = default_fi();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    int cw = m->cell_w;
    int ch = m->cell_h;

    struct test_grid gd;
    test_grid_init(&gd, ROWS, COLS, 0xFFE8EEF5u, 0xFF101820u);

    /* Row 0: a segment whose shaping can merge columns, so the clip starts
     * inside a potential ligature. */
    test_fill_text(&gd, 0, 0, "fi->a", 0xFFE8EEF5u);

    /* Row 1: the source color changes at column 2, so the adapter marks the
     * break, and a selection covers columns 1 to 3 on top of it. */
    test_fill_text(&gd, 1, 0, "abcd", 0xFFE8EEF5u);
    gd.cells[1][2].fg = 0xFFFF4444u;
    gd.cells[1][2].flags |= WUI_TK_CELL_SHAPE_BREAK;
    gd.cells[1][3].fg = 0xFFFF4444u;
    for (int c = 1; c <= 3; c++) {
        gd.cells[1][c].fg = 0xFF202A34u;
        gd.cells[1][c].bg = 0xFF334455u;
    }

    /* Row 2: a wide glyph with its tail, so a clip can start on the tail. */
    test_put_wide(&gd, 2, 2, 0x4E00u, 0xFFE8EEF5u);

    /* Row 3: a double-width line with halved logical columns. */
    gd.line_size[3] = WUI_TK_LINE_DOUBLE_WIDTH;
    for (int c = 0; c < COLS; c++) {
        gd.cells[3][c] = (wui_tk_grid_cell){ .fg = 0xFFE8EEF5u, .bg = 0xFF101820u,
                                             .text = ' ', .flags = WUI_TK_CELL_BLANK };
    }
    test_fill_text(&gd, 3, 0, "AB", 0xFFE8EEF5u);

    /* Row 4: blank runs of two different backgrounds. */
    test_grid_blank_row(&gd, 4, 0xFF101820u);
    for (int c = 0; c < 4; c++) {
        gd.cells[4][c].bg = 0xFF203040u;
    }
    for (int c = 4; c < 8; c++) {
        gd.cells[4][c].bg = 0xFF403020u;
    }

    /* Row 5: a concealed cell keeps its underlying text for shaping. */
    test_fill_text(&gd, 5, 0, "axy", 0xFFE8EEF5u);
    gd.cells[5][1].flags |= WUI_TK_CELL_BLANK;

    const wui_tk_grid_view view = {
        .font = {0},
        .source = &gd,
        .ops = &test_ops,
        .rect = wui_tk_rect2i_make(0, 0, COLS * cw, ROWS * ch),
        .cells = { COLS, ROWS },
        .default_fg = gd.default_fg,
        .default_bg = gd.default_bg,
        .cursor_color = gd.cursor_color,
    };

    struct wui_tk_cell_cache *cc = wui_tk_cell_cache_create((size_t)(256u * 1024u));
    struct wui_tk_decor_cache *dc = wui_tk_decor_cache_create();
    const struct wui_tk_decor_set *ds = wui_tk_decor_get(dc, m);
    struct wui_tk_raster_worker rw = {0};
    assert(wui_tk_raster_worker_init(&rw, cc));

    uint32_t l0_fg = gd.default_fg;
    uint32_t l0_bg = gd.default_bg;
    compare_row_clip(&view, fi, ds, cc, &rw, 0, 1 * cw + cw / 2, COLS * cw, cw, ch, COLS,
                     l0_fg, l0_bg);
    compare_row_clip(&view, fi, ds, cc, &rw, 0, 0, 3 * cw + cw / 2, cw, ch, COLS, l0_fg, l0_bg);
    compare_row_clip(&view, fi, ds, cc, &rw, 1, 0, 3 * cw, cw, ch, COLS, l0_fg, l0_bg);
    compare_row_clip(&view, fi, ds, cc, &rw, 1, 2 * cw, COLS * cw, cw, ch, COLS, l0_fg, l0_bg);
    /* A paint range that starts on the wide tail resolves the head from the
     * full row. */
    compare_row_clip(&view, fi, ds, cc, &rw, 2, 3 * cw, COLS * cw, cw, ch, COLS, l0_fg, l0_bg);
    compare_row_clip(&view, fi, ds, cc, &rw, 2, 2 * cw, 4 * cw, cw, ch, COLS, l0_fg, l0_bg);
    /* Double-width rows walk halved logical columns. */
    compare_row_clip(&view, fi, ds, cc, &rw, 3, 2 * (2 * cw), COLS * cw, cw, ch, COLS,
                     l0_fg, l0_bg);
    compare_row_clip(&view, fi, ds, cc, &rw, 4, 0, COLS * cw, cw, ch, COLS, l0_fg, l0_bg);
    compare_row_clip(&view, fi, ds, cc, &rw, 5, 0, COLS * cw, cw, ch, COLS, l0_fg, l0_bg);

    wui_tk_raster_worker_release(&rw);
    wui_tk_decor_cache_destroy(dc);
    wui_tk_cell_cache_destroy(cc);
}

/* A multi-code-point cell renders the cluster of its interned handle. */
static void test_grapheme_rendering(void) {
    enum { ROWS = 1, COLS = 8 };
    wui_tk_font_instance *fi = default_fi();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    int cw = m->cell_w;
    int ch = m->cell_h;

    struct test_grid gd;
    test_grid_init(&gd, ROWS, COLS, 0xFFE8EEF5u, 0xFF101820u);
    const uint32_t seq[2] = { 'a', 0x0301u };
    uint32_t handle = wui_tk_grid_intern_grapheme(seq, 2);
    assert(wui_tk_grapheme_is_handle(handle));
    gd.cells[0][1] = (wui_tk_grid_cell){
        .fg = 0xFFE8EEF5u,
        .bg = 0xFF101820u,
        .text = handle,
    };

    const wui_tk_grid_view view = {
        .font = {0},
        .source = &gd,
        .ops = &test_ops,
        .rect = wui_tk_rect2i_make(0, 0, COLS * cw, ROWS * ch),
        .cells = { COLS, ROWS },
        .default_fg = gd.default_fg,
        .default_bg = gd.default_bg,
        .cursor_color = gd.cursor_color,
    };
    struct wui_tk_cell_cache *cc = wui_tk_cell_cache_create((size_t)(256u * 1024u));
    struct wui_tk_decor_cache *dc = wui_tk_decor_cache_create();
    const struct wui_tk_decor_set *ds = wui_tk_decor_get(dc, m);
    struct wui_tk_raster_worker rw = {0};
    assert(wui_tk_raster_worker_init(&rw, cc));
    uint32_t *px = (uint32_t *)calloc((size_t)COLS * cw * (size_t)ch, sizeof(uint32_t));
    assert(px);
    raster_row_once(&view, fi, ds, cc, &rw, px, COLS * cw, 0, 0, COLS * cw, cw, ch, COLS,
                    gd.default_fg, gd.default_bg, 0);
    bool ink = false;
    for (int y = 0; y < ch && !ink; y++) {
        for (int x = cw; x < 2 * cw; x++) {
            if (px[(size_t)y * (size_t)(COLS * cw) + (size_t)x] != gd.default_bg) {
                ink = true;
            }
        }
    }
    assert(ink);
    free(px);
    wui_tk_raster_worker_release(&rw);
    wui_tk_decor_cache_destroy(dc);
    wui_tk_cell_cache_destroy(cc);
}

/* Metrics and paint follow the configured size, and the zero descriptor and an
 * explicit descriptor at that size share one resolved instance. */
static void test_configured_size_metrics_and_paint(void) {
    const wui_tk_font_settings size14 = { .cell_size_pt = 14 };
    assert(wui_tk_font_set_settings(&size14) == WUI_TK_OK);
    wui_tk_grid_cell_metrics zero = {0}, explicit14 = {0};
    assert(wui_tk_grid_get_cell_metrics((wui_tk_grid_font){0}, &zero) == WUI_TK_OK);
    assert(wui_tk_grid_get_cell_metrics(
               (wui_tk_grid_font){ .size_pt = 14, .scale_120 = 120u }, &explicit14) == WUI_TK_OK);
    assert(zero.cell_w == explicit14.cell_w && zero.cell_h == explicit14.cell_h);
    assert(zero.pixel_size == explicit14.pixel_size);

    /* A paint with the zero descriptor matches one with the explicit
     * descriptor at the configured size. */
    enum { ROWS = 1, COLS = 6 };
    wui_tk_font_instance *fi = default_fi();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    int cw = m->cell_w;
    int ch = m->cell_h;
    struct test_grid gd;
    test_grid_init(&gd, ROWS, COLS, 0xFFE8EEF5u, 0xFF101820u);
    test_fill_text(&gd, 0, 0, "abc", 0xFFE8EEF5u);
    const wui_tk_grid_view view = {
        .font = {0},
        .source = &gd,
        .ops = &test_ops,
        .rect = wui_tk_rect2i_make(0, 0, COLS * cw, ROWS * ch),
        .cells = { COLS, ROWS },
        .default_fg = gd.default_fg,
        .default_bg = gd.default_bg,
        .cursor_color = gd.cursor_color,
    };
    struct wui_tk_cell_cache *cc = wui_tk_cell_cache_create((size_t)(256u * 1024u));
    struct wui_tk_decor_cache *dc = wui_tk_decor_cache_create();
    const struct wui_tk_decor_set *ds = wui_tk_decor_get(dc, m);
    struct wui_tk_raster_worker rw = {0};
    assert(wui_tk_raster_worker_init(&rw, cc));
    uint32_t *zero_px = (uint32_t *)calloc((size_t)COLS * cw * (size_t)ch, sizeof(uint32_t));
    uint32_t *named_px = (uint32_t *)calloc((size_t)COLS * cw * (size_t)ch, sizeof(uint32_t));
    assert(zero_px && named_px);
    raster_row_once(&view, fi, ds, cc, &rw, zero_px, COLS * cw, 0, 0, COLS * cw, cw, ch,
                    COLS, gd.default_fg, gd.default_bg, 0);
    wui_tk_font_instance *named =
        wui_tk_grid_font_resolve(&(wui_tk_grid_font){ .size_pt = 14, .scale_120 = 120u });
    assert(named == fi);
    raster_row_once(&view, named, ds, cc, &rw, named_px, COLS * cw, 0, 0, COLS * cw, cw, ch,
                    COLS, gd.default_fg, gd.default_bg, 0);
    assert(memcmp(zero_px, named_px, (size_t)COLS * cw * (size_t)ch * sizeof(uint32_t)) == 0);
    free(zero_px);
    free(named_px);
    wui_tk_raster_worker_release(&rw);
    wui_tk_decor_cache_destroy(dc);
    wui_tk_cell_cache_destroy(cc);
    assert(wui_tk_font_set_settings(NULL) == WUI_TK_OK);
}

/* ---- Full renderer frames ---- */

static void test_draw_grid_cpu_and_cold_warm_raster(void) {
    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .cpu_threads = 2,
    });
    assert(r != NULL);
    wui_tk_font_instance *fi = default_fi();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);

    enum { gd_cols = 10, gd_rows = 4 };
    struct test_grid gd;
    test_grid_init(&gd, gd_rows, gd_cols, 0xFFE8EEF5u, 0xFF101820u);
    test_fill_text(&gd, 0, 0, "Hi!", 0xFFE8EEF5u);
    gd.cells[0][1].flags |= WUI_TK_CELL_CURSOR_BAR;
    gd.cells[1][0].flags |= (uint16_t)(WUI_TK_UNDERLINE_CURLY << WUI_TK_CELL_UNDERLINE_SHIFT);
    gd.cells[1][0].flags &= (uint16_t)~WUI_TK_CELL_BLANK;
    gd.cells[1][0].text = 'H';

    int cw = m->cell_w;
    int ch = m->cell_h;
    int w = gd.cols * cw + 8;
    int h = gd.rows * ch + 6;
    const wui_tk_grid_view view = {
        .font = {0},
        .source = &gd,
        .ops = &test_ops,
        .rect = wui_tk_rect2i_make(0, 0, gd.cols * cw, gd.rows * ch),
        .cells = { gd.cols, gd.rows },
        .default_fg = gd.default_fg,
        .default_bg = gd.default_bg,
        .cursor_color = gd.cursor_color,
    };

    struct fake_fb_ctx fb_ctx = {0};
    assert(acquire_fake_fb(&fb_ctx, wui_tk_vec2i_make(w, h)) != NULL);

    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = {
        .pixels = fb_ctx.pixels,
        .history = &hist,
        .acquire_pixels = acquire_fake_fb,
        .acquire_pixels_ud = &fb_ctx,
        .size = { w, h },
        .fresh = true,
    };
    wui_tk_scene ui = {0};
    assert(wui_tk_scene_add_rect_px(
               &ui, wui_tk_rect2i_make(w - 16, 2, 10, 10),
               from_argb(0xFF00AAFFu)) == WUI_TK_OK);

    const wui_tk_grid_frame frame = {
        .grid = &view,
        .ui = &ui,
        .ui_font = {0},
        .base = 0xFF080C10u,
        .repaint = true,
        .cpu_only = true,
    };    wui_tk_grid_result res = wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(!res.presented);
    assert(!wui_tk_damage_is_empty(&res.damage));
    assert(fb.pixels[2 * w + (w - 14)] == 0xFF00AAFFu);
    assert(fb.pixels[3 * w + cw * 5] == gd.default_bg);

    /* Repeated frames with a forced repaint keep the glyph caches and paint
     * the same pixels. */
    uint32_t *first_pass = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
    assert(first_pass);
    memcpy(first_pass, fb.pixels, (size_t)w * (size_t)h * sizeof(uint32_t));
    wui_tk_grid_frame repaint_frame = frame;
    repaint_frame.repaint = true;
    wui_tk_grid_result res_repaint = wui_tk_renderer_draw_grid(r, &fb, &repaint_frame);
    assert(!wui_tk_damage_is_empty(&res_repaint.damage));
    assert(memcmp(first_pass, fb.pixels, (size_t)w * (size_t)h * sizeof(uint32_t)) == 0);
    free(first_pass);

    uint32_t *band = (uint32_t *)calloc((size_t)(cw * 2) * (size_t)ch, sizeof(uint32_t));
    int32_t bw = 0, bh = 0;
    assert(wui_tk_renderer_cursor_band(
        r, &view, 0, 1, 1, band, (size_t)(cw * 2) * (size_t)ch, &bw, &bh));
    assert(bw == cw && bh == ch);
    free(band);

    struct wui_tk_cell_cache *cc = wui_tk_cell_cache_create((size_t)(256u * 1024u));
    struct wui_tk_decor_cache *dc = wui_tk_decor_cache_create();
    const struct wui_tk_decor_set *ds = wui_tk_decor_get(dc, m);
    struct wui_tk_raster_worker rw = {0};
    assert(wui_tk_raster_worker_init(&rw, cc));

    uint32_t *cold = (uint32_t *)calloc((size_t)w * (size_t)ch, sizeof(uint32_t));
    uint32_t *warm = (uint32_t *)calloc((size_t)w * (size_t)ch, sizeof(uint32_t));
    struct wui_tk_cell_class *cls = wui_tk_cell_cache_begin(
        cc, wui_tk_vec2i_make(cw, ch), wui_tk_font_instance_cache_key(fi),
        gd.default_fg, gd.default_bg, gd.cols, &rw.cache, 1);
    struct wui_tk_raster_frame rf_cold = {
        .font = fi,
        .grid = &view,
        .decor = ds,
        .cache = cls,
        .font_version = wui_tk_font_instance_cache_key(fi),
        .origin = cold,
        .stride = w,
        .cw = cw,
        .ch = ch,
        .cols = gd.cols,
        .width = w,
        .row0 = 1,
    };
    struct wui_tk_raster_job job = {
        .row = 1,
        .x0 = 0,
        .x1 = gd.cols * cw,
        .reach = 0,
    };
    wui_tk_raster_row_fn fn = wui_tk_raster_row_for(WUI_TK_ISA_SCALAR);
    assert(fn(&rf_cold, &rw, &job) >= 0);
    wui_tk_cell_cache_publish(cc, cls, &rw.cache, 1);

    /* Second and third passes warm and resolve cached cell tiles identically. */
    for (int pass = 0; pass < 2; pass++) {
        memset(warm, 0, (size_t)w * (size_t)ch * sizeof(uint32_t));
        cls = wui_tk_cell_cache_begin(
            cc, wui_tk_vec2i_make(cw, ch), wui_tk_font_instance_cache_key(fi),
            gd.default_fg, gd.default_bg, gd.cols, &rw.cache, 1);
        struct wui_tk_raster_frame rf_warm = rf_cold;
        rf_warm.cache = cls;
        rf_warm.origin = warm;
        assert(fn(&rf_warm, &rw, &job) >= 0);
        wui_tk_cell_cache_publish(cc, cls, &rw.cache, 1);
        assert(memcmp(cold, warm, (size_t)w * (size_t)ch * sizeof(uint32_t)) == 0);
    }

    free(cold);
    free(warm);
    wui_tk_raster_worker_release(&rw);
    wui_tk_decor_cache_destroy(dc);
    wui_tk_cell_cache_destroy(cc);
    wui_tk_scene_destroy(&ui);
    wui_tk_framebuffer_history_release(&hist);
    free(fb_ctx.pixels);
    wui_tk_renderer_destroy(r);
}

/* A UI-only color change repaints through overlay windows and leaves the same
 * pixels as a full repaint. */
static void test_overlay_only_color_change(void) {
    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .cpu_threads = 2,
    });
    assert(r != NULL);
    wui_tk_font_instance *fi = default_fi();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    int cw = m->cell_w;
    int ch = m->cell_h;

    enum { gd_cols = 12, gd_rows = 3 };
    struct test_grid gd;
    test_grid_init(&gd, gd_rows, gd_cols, 0xFFE8EEF5u, 0xFF101820u);
    test_fill_text(&gd, 1, 0, "overlay", 0xFFE8EEF5u);
    int w = gd.cols * cw;
    int h = gd.rows * ch;
    const wui_tk_grid_view view = {
        .font = {0},
        .source = &gd,
        .ops = &test_ops,
        .rect = wui_tk_rect2i_make(0, 0, w, h),
        .cells = { gd.cols, gd.rows },
        .default_fg = gd.default_fg,
        .default_bg = gd.default_bg,
        .cursor_color = gd.cursor_color,
    };

    struct fake_fb_ctx fb_ctx = {0};
    assert(acquire_fake_fb(&fb_ctx, wui_tk_vec2i_make(w, h)) != NULL);
    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = {
        .pixels = fb_ctx.pixels,
        .history = &hist,
        .acquire_pixels = acquire_fake_fb,
        .acquire_pixels_ud = &fb_ctx,
        .size = { w, h },
        .fresh = true,
    };

    wui_tk_scene ui_a = {0};
    assert(wui_tk_scene_add_rect_px(&ui_a, wui_tk_rect2i_make(2 * cw, ch, 4 * cw, ch),
                                    from_argb(0xFF00AAFFu)) == WUI_TK_OK);
    wui_tk_scene ui_b = {0};
    assert(wui_tk_scene_add_rect_px(&ui_b, wui_tk_rect2i_make(2 * cw, ch, 4 * cw, ch),
                                    from_argb(0xFFFF8800u)) == WUI_TK_OK);
    /* The host tracks scene damage between frames; the color-only change shows
     * up as the rect damage of frame B. */
    wui_tk_damage_tracker dt = {0};
    wui_tk_damage dmg_a = {0};
    wui_tk_damage dmg_b = {0};
    wui_tk_damage_track(&dt, &ui_a, &dmg_a);

    const wui_tk_grid_frame frame_a = {
        .grid = &view,
        .ui = &ui_a,
        .ui_font = {0},
        .ui_damage = &dmg_a,
        .base = 0xFF080C10u,
        .repaint = true,
        .cpu_only = true,
    };
    wui_tk_grid_result res_a = wui_tk_renderer_draw_grid(r, &fb, &frame_a);
    assert(!wui_tk_damage_is_empty(&res_a.damage));
    fb.fresh = false;

    wui_tk_damage_track(&dt, &ui_b, &dmg_b);
    wui_tk_grid_frame frame_b = frame_a;
    frame_b.ui = &ui_b;
    frame_b.ui_damage = &dmg_b;
    frame_b.repaint = false;
    wui_tk_grid_result res_b = wui_tk_renderer_draw_grid(r, &fb, &frame_b);
    assert(!wui_tk_damage_is_empty(&res_b.damage));
    assert(!wui_tk_damage_is_all(&res_b.damage));

    /* The incremental overlay pass must match a full repaint of the same
     * content. */
    wui_tk_framebuffer_history hist_ref = {0};
    struct fake_fb_ctx ref_ctx = {0};
    assert(acquire_fake_fb(&ref_ctx, wui_tk_vec2i_make(w, h)) != NULL);
    wui_tk_framebuffer fb_ref = {
        .pixels = ref_ctx.pixels,
        .history = &hist_ref,
        .acquire_pixels = acquire_fake_fb,
        .acquire_pixels_ud = &ref_ctx,
        .size = { w, h },
        .fresh = true,
    };
    wui_tk_grid_frame frame_ref = frame_b;
    frame_ref.repaint = true;
    wui_tk_grid_result res_ref = wui_tk_renderer_draw_grid(r, &fb_ref, &frame_ref);
    assert(!wui_tk_damage_is_empty(&res_ref.damage));
    assert(memcmp(fb.pixels, fb_ref.pixels, (size_t)w * (size_t)h * sizeof(uint32_t)) == 0);

    wui_tk_scene_destroy(&ui_a);
    wui_tk_scene_destroy(&ui_b);
    wui_tk_damage_tracker_destroy(&dt);
    wui_tk_framebuffer_history_release(&hist);
    wui_tk_framebuffer_history_release(&hist_ref);
    free(fb_ctx.pixels);
    free(ref_ctx.pixels);
    wui_tk_renderer_destroy(r);
}

/* A row whose key is zero repaints on every frame even when nothing changed. */
static void test_zero_row_keys_repaint(void) {
    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .cpu_threads = 0,
    });
    assert(r != NULL);
    wui_tk_font_instance *fi = default_fi();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    int cw = m->cell_w;
    int ch = m->cell_h;

    enum { gd_cols = 8, gd_rows = 3 };
    struct test_grid gd;
    test_grid_init(&gd, gd_rows, gd_cols, 0xFFE8EEF5u, 0xFF101820u);
    test_fill_text(&gd, 1, 0, "keyed", 0xFFE8EEF5u);
    gd.keys[0] = 0u;
    int w = gd.cols * cw;
    int h = gd.rows * ch;
    /* An empty UI damage means the UI is unchanged; NULL would repaint all. */
    const wui_tk_damage no_ui = {0};
    const wui_tk_grid_view view = {
        .font = {0},
        .source = &gd,
        .ops = &test_ops,
        .rect = wui_tk_rect2i_make(0, 0, w, h),
        .cells = { gd.cols, gd.rows },
        .default_fg = gd.default_fg,
        .default_bg = gd.default_bg,
        .cursor_color = gd.cursor_color,
    };

    struct fake_fb_ctx fb_ctx = {0};
    assert(acquire_fake_fb(&fb_ctx, wui_tk_vec2i_make(w, h)) != NULL);
    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = {
        .pixels = fb_ctx.pixels,
        .history = &hist,
        .acquire_pixels = acquire_fake_fb,
        .acquire_pixels_ud = &fb_ctx,
        .size = { w, h },
        .fresh = true,
    };
    const wui_tk_grid_frame frame = {
        .grid = &view,
        .ui_font = {0},
        .ui_damage = &no_ui,
        .base = 0xFF080C10u,
        .repaint = true,
        .cpu_only = true,
    };
    wui_tk_grid_result res1 = wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(!wui_tk_damage_is_empty(&res1.damage));
    fb.fresh = false;

    wui_tk_grid_frame frame2 = frame;
    frame2.repaint = false;
    wui_tk_grid_result res2 = wui_tk_renderer_draw_grid(r, &fb, &frame2);
    assert(!wui_tk_damage_is_empty(&res2.damage));

    /* With the key filled in, the changed key paints once and a further
     * unchanged frame paints nothing. */
    gd.keys[0] = 1u;
    wui_tk_grid_result res3 = wui_tk_renderer_draw_grid(r, &fb, &frame2);
    assert(!wui_tk_damage_is_empty(&res3.damage));
    wui_tk_grid_result res4 = wui_tk_renderer_draw_grid(r, &fb, &frame2);
    assert(wui_tk_damage_is_empty(&res4.damage));

    wui_tk_framebuffer_history_release(&hist);
    free(fb_ctx.pixels);
    wui_tk_renderer_destroy(r);
}

/* A failed row-buffer growth leaves the row unpainted, reports damage, keeps
 * the history incomplete, and the next frame repaints the row. */
static void test_row_buffer_failure_repaints(void) {
    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .cpu_threads = 2,
    });
    assert(r != NULL);
    wui_tk_font_instance *fi = default_fi();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    int cw = m->cell_w;
    int ch = m->cell_h;

    enum { gd_cols = 8, gd_rows = 2 };
    struct test_grid gd;
    test_grid_init(&gd, gd_rows, gd_cols, 0xFFE8EEF5u, 0xFF101820u);
    test_fill_text(&gd, 0, 0, "paint", 0xFFE8EEF5u);
    int w = gd.cols * cw;
    int h = gd.rows * ch;
    const wui_tk_damage no_ui = {0};
    const wui_tk_grid_view view = {
        .font = {0},
        .source = &gd,
        .ops = &test_ops,
        .rect = wui_tk_rect2i_make(0, 0, w, h),
        .cells = { gd.cols, gd.rows },
        .default_fg = gd.default_fg,
        .default_bg = gd.default_bg,
        .cursor_color = gd.cursor_color,
    };

    struct fake_fb_ctx fb_ctx = {0};
    assert(acquire_fake_fb(&fb_ctx, wui_tk_vec2i_make(w, h)) != NULL);
    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = {
        .pixels = fb_ctx.pixels,
        .history = &hist,
        .acquire_pixels = acquire_fake_fb,
        .acquire_pixels_ud = &fb_ctx,
        .size = { w, h },
        .fresh = true,
    };
    const wui_tk_grid_frame frame = {
        .grid = &view,
        .ui_font = {0},
        .ui_damage = &no_ui,
        .base = 0xFF080C10u,
        .repaint = true,
        .cpu_only = true,
    };
    wui_tk_grid_result res1 = wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(!wui_tk_damage_is_empty(&res1.damage));
    fb.fresh = false;

    wui_tk_grid_frame frame2 = frame;
    frame2.repaint = true;
    wui_tk_grid_thread_row_test_fail(64);
    wui_tk_grid_result res2 = wui_tk_renderer_draw_grid(r, &fb, &frame2);
    wui_tk_grid_thread_row_test_fail(0);
    assert(wui_tk_damage_is_all(&res2.damage));

    /* The failed frame left the history incomplete, so the next frame repaints
     * the rows even though nothing changed. */
    wui_tk_grid_frame frame3 = frame;
    frame3.repaint = false;
    wui_tk_grid_result res3 = wui_tk_renderer_draw_grid(r, &fb, &frame3);
    assert(!wui_tk_damage_is_empty(&res3.damage));

    /* The retried frame committed, so a further unchanged frame paints nothing. */
    wui_tk_grid_result res4 = wui_tk_renderer_draw_grid(r, &fb, &frame3);
    assert(wui_tk_damage_is_empty(&res4.damage));

    wui_tk_framebuffer_history_release(&hist);
    free(fb_ctx.pixels);
    wui_tk_renderer_destroy(r);
}

struct spy_grid {
    struct test_grid base;
    int calls;
    int total_cells;
    int min_c0;
    int max_c1;
    bool reset_intern_on_read;
};

static void spy_grid_reset_counts(struct spy_grid *s) {
    s->calls = 0;
    s->total_cells = 0;
    s->min_c0 = TEST_GRID_MAX_COLS;
    s->max_c1 = 0;
}

static void spy_read_row(const void *source, int32_t row, int32_t c0, int32_t c1,
                         wui_tk_grid_cell *out) {
    struct spy_grid *s = (struct spy_grid *)(uintptr_t)source;
    s->calls++;
    s->total_cells += (int)(c1 - c0);
    if (c0 < s->min_c0) {
        s->min_c0 = (int)c0;
    }
    if (c1 > s->max_c1) {
        s->max_c1 = (int)c1;
    }
    if (s->reset_intern_on_read) {
        wui_tk_glyph_intern_reset();
    }
    test_read_row(&s->base, row, c0, c1, out);
}

static wui_tk_grid_line_size spy_line_size(const void *source, int32_t row) {
    const struct spy_grid *s = (const struct spy_grid *)source;
    return test_line_size(&s->base, row);
}

static uint64_t spy_row_key(const void *source, int32_t row) {
    const struct spy_grid *s = (const struct spy_grid *)source;
    return test_row_key(&s->base, row);
}

static const wui_tk_grid_ops spy_ops = {
    .read_row = spy_read_row,
    .line_size = spy_line_size,
    .row_key = spy_row_key,
};

struct walk_record {
    int32_t target_col;
    uint64_t target_id;
    int cell_calls;
    int text_calls;
    int run_calls;
    bool abort_text;
};

static void record_cell(void *ctx, int32_t col, const wui_tk_grid_cell *cell,
                        const wui_tk_grid_glyph_ref *ref) {
    struct walk_record *rec = (struct walk_record *)ctx;
    (void)cell;
    rec->cell_calls++;
    if (col == rec->target_col) {
        rec->target_id = ref->id;
    }
}

static void record_run(void *ctx, int32_t c0, int32_t c1, uint32_t bg) {
    struct walk_record *rec = (struct walk_record *)ctx;
    (void)c0; (void)c1; (void)bg;
    rec->run_calls++;
}

static int32_t record_text(void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg,
                           uint16_t style, const uint32_t *text, int32_t stride) {
    struct walk_record *rec = (struct walk_record *)ctx;
    (void)c0; (void)fg; (void)bg; (void)style; (void)text; (void)stride;
    rec->text_calls++;
    return rec->abort_text ? -1 : c1;
}

/* Verifies reach = 0 clipped-paint equivalence when starting on a wide tail or
 * inside a ligature immediately after a SHAPE_BREAK cell, and checks bounded
 * read_row ranges on narrow windows. */
static void test_zero_reach_clip_and_bounded_reads(void) {
    enum { ROWS = 4, COLS = TEST_GRID_MAX_COLS };
    wui_tk_font_instance *fi = default_fi();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    int cw = m->cell_w;
    int ch = m->cell_h;

    struct spy_grid sg;
    memset(&sg, 0, sizeof(sg));
    test_grid_init(&sg.base, ROWS, COLS, 0xFFE8EEF5u, 0xFF101820u);

    /* Row 0: wide glyph at col 2 with WIDE_TAIL at col 3. */
    test_put_wide(&sg.base, 0, 2, 0x4E00u, 0xFFE8EEF5u);

    /* Row 1: SHAPE_BREAK at col 2 starting "->" and "fi" ligature candidates. */
    test_fill_text(&sg.base, 1, 0, "ab->fix", 0xFFE8EEF5u);
    sg.base.cells[1][2].flags |= WUI_TK_CELL_SHAPE_BREAK;
    for (int c = 2; c <= 6; c++) {
        sg.base.cells[1][c].fg = 0xFFFFAA44u;
    }

    /* Row 2: SHAPE_BREAK at col 20 ("->x") surrounded by blank edges for
     * bounded-read inspection, plus text far away at both ends. */
    test_fill_text(&sg.base, 2, 0, "left", 0xFFE8EEF5u);
    test_fill_text(&sg.base, 2, 20, "->x", 0xFFE8EEF5u);
    sg.base.cells[2][20].flags |= WUI_TK_CELL_SHAPE_BREAK;
    test_fill_text(&sg.base, 2, 42, "right", 0xFFE8EEF5u);

    /* Row 3: wide pair at 19..20 and blank window at 24..28. */
    test_fill_text(&sg.base, 3, 0, "head", 0xFFE8EEF5u);
    test_put_wide(&sg.base, 3, 19, 0x4E00u, 0xFFE8EEF5u);
    test_fill_text(&sg.base, 3, 42, "tail", 0xFFE8EEF5u);

    const wui_tk_grid_view view = {
        .font = {0},
        .source = &sg,
        .ops = &spy_ops,
        .rect = wui_tk_rect2i_make(0, 0, COLS * cw, ROWS * ch),
        .cells = { COLS, ROWS },
        .default_fg = sg.base.default_fg,
        .default_bg = sg.base.default_bg,
        .cursor_color = sg.base.cursor_color,
    };

    struct wui_tk_cell_cache *cc = wui_tk_cell_cache_create((size_t)(256u * 1024u));
    struct wui_tk_decor_cache *dc = wui_tk_decor_cache_create();
    const struct wui_tk_decor_set *ds = wui_tk_decor_get(dc, m);
    struct wui_tk_raster_worker rw = {0};
    assert(wui_tk_raster_worker_init(&rw, cc));

    /* (a) reach = 0 starting directly on WUI_TK_CELL_WIDE_TAIL (col 3). */
    compare_row_clip_reach(&view, fi, ds, cc, &rw, 0, 3 * cw, 4 * cw, cw, ch, COLS,
                           sg.base.default_fg, sg.base.default_bg, 0);
    compare_row_clip_reach(&view, fi, ds, cc, &rw, 0, 3 * cw, COLS * cw, cw, ch, COLS,
                           sg.base.default_fg, sg.base.default_bg, 0);

    /* (b) reach = 0 starting at c0 = 3 inside "->fix" right after SHAPE_BREAK
     * at col 2, plus ending at c1 = 3 to exercise rightward segment expansion. */
    compare_row_clip_reach(&view, fi, ds, cc, &rw, 1, 3 * cw, 5 * cw, cw, ch, COLS,
                           sg.base.default_fg, sg.base.default_bg, 0);
    compare_row_clip_reach(&view, fi, ds, cc, &rw, 1, 3 * cw, COLS * cw, cw, ch, COLS,
                           sg.base.default_fg, sg.base.default_bg, 0);
    compare_row_clip_reach(&view, fi, ds, cc, &rw, 1, 2 * cw, 3 * cw, cw, ch, COLS,
                           sg.base.default_fg, sg.base.default_bg, 0);

    /* (c) Bounded read_row on a narrow blank-edge window does not read the full row. */
    uint32_t *px = (uint32_t *)calloc((size_t)(COLS * cw) * (size_t)ch, sizeof(uint32_t));
    assert(px);
    spy_grid_reset_counts(&sg);
    raster_row_once(&view, fi, ds, cc, &rw, px, COLS * cw, 3, 24 * cw, 28 * cw, cw, ch, COLS,
                    sg.base.default_fg, sg.base.default_bg, 0);
    assert(sg.calls == 1);
    assert(sg.total_cells == 4);
    assert(sg.min_c0 == 24 && sg.max_c1 == 28);
    free(px);

    /* Starting on WIDE_TAIL at col 20 reads [20, 22) and only [19, 20) for the head. */
    struct walk_record rec = { .target_col = 20 };
    wui_tk_grid_walk_sink sink = {
        .cell = record_cell,
        .run = record_run,
        .text = record_text,
        .ctx = &rec,
    };
    spy_grid_reset_counts(&sg);
    assert(wui_tk_grid_walk_row(fi, &view, 3, 20, 22, WUI_TK_GRID_WALK_PEEK, &sink));
    assert(sg.calls == 2);
    assert(sg.total_cells == 3);
    assert(sg.min_c0 == 19 && sg.max_c1 == 22);

    /* Starting at col 21 right after SHAPE_BREAK at col 20 reads col 20 in one
     * bounded left chunk and never reads the far ends of the 48-column row. */
    spy_grid_reset_counts(&sg);
    assert(wui_tk_grid_walk_row(fi, &view, 2, 21, 24, WUI_TK_GRID_WALK_PEEK, &sink));
    assert(sg.min_c0 <= 20 && sg.min_c0 > 0);
    assert(sg.max_c1 == 24);
    assert(sg.total_cells < COLS);

    /* WUI_TK_CELL_SHAPE_BREAK at c0 = 20 and blank at c1 - 1 = 23 needs zero
     * outward expansion, and text_cell() accepts the leading SHAPE_BREAK cell. */
    rec = (struct walk_record){ .target_col = -1 };
    spy_grid_reset_counts(&sg);
    assert(wui_tk_grid_walk_row(fi, &view, 2, 20, 24, WUI_TK_GRID_WALK_PEEK, &sink));
    assert(sg.calls == 1);
    assert(sg.total_cells == 4);
    assert(sg.min_c0 == 20 && sg.max_c1 == 24);

    /* WUI_TK_GRID_WALK_NO_SHAPE suppresses expansion even across shapeable edges. */
    spy_grid_reset_counts(&sg);
    assert(wui_tk_grid_walk_row(fi, &view, 2, 21, 22,
                                WUI_TK_GRID_WALK_PEEK | WUI_TK_GRID_WALK_NO_SHAPE, &sink));
    assert(sg.calls == 1);
    assert(sg.total_cells == 1);
    assert(sg.min_c0 == 21 && sg.max_c1 == 22);

    /* Negative abort from text callback stops batch retries for that run, and
     * l0_only skips text callbacks on non-L0 colors. */
    rec = (struct walk_record){ .target_col = -1, .abort_text = true };
    assert(wui_tk_grid_walk_row(fi, &view, 2, 0, 4,
                                WUI_TK_GRID_WALK_PEEK | WUI_TK_GRID_WALK_NO_SHAPE, &sink));
    assert(rec.text_calls == 1 && rec.cell_calls == 4);

    rec = (struct walk_record){ .target_col = -1 };
    sink.l0_only = true;
    sink.l0_fg = 0xFF112233u;
    sink.l0_bg = 0xFF445566u;
    assert(wui_tk_grid_walk_row(fi, &view, 2, 0, 4,
                                WUI_TK_GRID_WALK_PEEK | WUI_TK_GRID_WALK_NO_SHAPE, &sink));
    assert(rec.text_calls == 0 && rec.cell_calls == 4);

    wui_tk_raster_worker_release(&rw);
    wui_tk_decor_cache_destroy(dc);
    wui_tk_cell_cache_destroy(cc);
}

/* Verifies that grapheme clusters receive a nonzero cache ID and hit the cell
 * cache on the first session when intern_epoch is 0, while a reset during
 * read_row keeps affected handles out of the cache. */
static void test_grapheme_cache_epoch_zero(void) {
    assert(wui_tk_glyph_intern_epoch() == 0u);
    enum { ROWS = 1, COLS = 8 };
    wui_tk_font_instance *fi = default_fi();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    int cw = m->cell_w;
    int ch = m->cell_h;

    struct spy_grid sg;
    memset(&sg, 0, sizeof(sg));
    test_grid_init(&sg.base, ROWS, COLS, 0xFFE8EEF5u, 0xFF101820u);
    const uint32_t seq[2] = { 'e', 0x0301u };
    uint32_t handle = wui_tk_grid_intern_grapheme(seq, 2);
    assert(wui_tk_grapheme_is_handle(handle));
    sg.base.cells[0][1] = (wui_tk_grid_cell){
        .fg = sg.base.default_fg,
        .bg = sg.base.default_bg,
        .text = handle,
    };

    const wui_tk_grid_view view = {
        .font = {0},
        .source = &sg,
        .ops = &spy_ops,
        .rect = wui_tk_rect2i_make(0, 0, COLS * cw, ROWS * ch),
        .cells = { COLS, ROWS },
        .default_fg = sg.base.default_fg,
        .default_bg = sg.base.default_bg,
        .cursor_color = sg.base.cursor_color,
    };

    struct walk_record rec = { .target_col = 1 };
    const wui_tk_grid_walk_sink sink = {
        .cell = record_cell,
        .ctx = &rec,
    };
    assert(wui_tk_grid_walk_row(fi, &view, 0, 0, COLS, WUI_TK_GRID_WALK_PEEK, &sink));
    uint64_t expected_id = wui_tk_grid_glyph_id_unshaped(handle, 0u, 0u);
    assert(expected_id != 0u);
    assert(rec.target_id == expected_id);

    struct wui_tk_cell_cache *cc = wui_tk_cell_cache_create((size_t)(256u * 1024u));
    struct wui_tk_decor_cache *dc = wui_tk_decor_cache_create();
    const struct wui_tk_decor_set *ds = wui_tk_decor_get(dc, m);
    struct wui_tk_raster_worker rw = {0};
    assert(wui_tk_raster_worker_init(&rw, cc));

    size_t px_n = (size_t)(COLS * cw) * (size_t)ch;
    uint32_t *pass1 = (uint32_t *)calloc(px_n, sizeof(uint32_t));
    uint32_t *pass3 = (uint32_t *)calloc(px_n, sizeof(uint32_t));
    assert(pass1 && pass3);
    /* Two raster passes warm the 2-hit filter and promote the cluster tile. */
    raster_row_once(&view, fi, ds, cc, &rw, pass1, COLS * cw, 0, 0, COLS * cw, cw, ch, COLS,
                    sg.base.default_fg, sg.base.default_bg, 0);
    raster_row_once(&view, fi, ds, cc, &rw, pass3, COLS * cw, 0, 0, COLS * cw, cw, ch, COLS,
                    sg.base.default_fg, sg.base.default_bg, 0);
    assert(memcmp(pass1, pass3, px_n * sizeof(uint32_t)) == 0);

    struct wui_tk_cell_class *cls = wui_tk_cell_cache_begin(
        cc, wui_tk_vec2i_make(cw, ch), wui_tk_font_instance_cache_key(fi),
        sg.base.default_fg, sg.base.default_bg, COLS, &rw.cache, 1);
    assert(cls != NULL);
    struct wui_tk_cell_key key = {
        .glyph = expected_id,
        .font_version = wui_tk_font_instance_cache_key(fi),
        .fg = sg.base.default_fg,
        .bg = sg.base.default_bg,
    };
    struct wui_tk_cell_tile hit = wui_tk_cell_cache_find(cls, rw.cache, &key);
    assert(hit.px != NULL);
    wui_tk_cell_cache_publish(cc, cls, &rw.cache, 1);

    memset(pass3, 0, px_n * sizeof(uint32_t));
    raster_row_once(&view, fi, ds, cc, &rw, pass3, COLS * cw, 0, 0, COLS * cw, cw, ch, COLS,
                    sg.base.default_fg, sg.base.default_bg, 0);
    assert(memcmp(pass1, pass3, px_n * sizeof(uint32_t)) == 0);

    /* A table reset during read_row leaves handles in that row uncacheable. */
    sg.reset_intern_on_read = true;
    rec = (struct walk_record){ .target_col = 1, .target_id = 1u };
    assert(wui_tk_grid_walk_row(fi, &view, 0, 0, COLS, WUI_TK_GRID_WALK_PEEK, &sink));
    assert(rec.target_id == 0u);

    free(pass1);
    free(pass3);
    wui_tk_raster_worker_release(&rw);
    wui_tk_decor_cache_destroy(dc);
    wui_tk_cell_cache_destroy(cc);
}

/* Verifies that plan_rows() shift-vote fast paths match tie-breaking on
 * single-row edits and dominant -1 scrolls. */
static void test_plan_shift_fast_paths(void) {
    enum { ROWS = 8 };
    uint64_t old_keys[ROWS] = { 10, 20, 30, 40, 50, 60, 70, 80 };
    wui_tk_plan_span ui[ROWS + 1] = {0};
    wui_tk_plan_row ops[ROWS];
    wui_tk_plan_move moves[ROWS];
    wui_tk_plan_window windows[WUI_TK_GRID_PLAN_WINDOWS_MAX(ROWS)];
    wui_tk_damage no_ui = {0};

    /* Single changed row matching both d = -2 (row 4) and d = +2 (row 0) must
     * break ties toward -2. */
    uint64_t old_tie[ROWS] = { 99, 20, 30, 40, 99, 60, 70, 80 };
    uint64_t new_tie[ROWS] = { 99, 20, 99, 40, 99, 60, 70, 80 };
    wui_tk_plan_input in = {
        .canvas = { 80, 80 },
        .grid = wui_tk_rect2i_make(0, 0, 80, 80),
        .old_keys = old_tie,
        .new_keys = new_tie,
        .old_ui = ui,
        .ui_damage = &no_ui,
        .rows = ROWS,
        .ch = 10,
    };
    wui_tk_plan_output out = { .rows = ops, .moves = moves, .windows = windows };
    wui_tk_grid_plan_frame(&in, &out);
    assert(out.shift == -2);

    /* Dominant -1 scroll (rows 0..6 shifted from 1..7, new line at row 7). */
    uint64_t new_scroll[ROWS] = { 20, 30, 40, 50, 60, 70, 80, 90 };
    in.old_keys = old_keys;
    in.new_keys = new_scroll;
    wui_tk_grid_plan_frame(&in, &out);
    assert(out.shift == -1);
    assert(out.n_moves == 1 && moves[0].dst == 0 && moves[0].src == 1 && moves[0].count == 7);
}

int main(void) {
    wui_tk_srgb_build_luts();
    assert(wui_tk_cell_font_init());
    assert(wui_tk_font_instance_default() != NULL);
    test_blend_modes_and_blend_rect();
    test_image_shapes_text_and_gradients();
    test_row_clip_equivalence();
    test_grapheme_rendering();
    test_configured_size_metrics_and_paint();
    test_draw_grid_cpu_and_cold_warm_raster();
    test_overlay_only_color_change();
    test_zero_row_keys_repaint();
    test_row_buffer_failure_repaints();
    test_zero_reach_clip_and_bounded_reads();
    test_plan_shift_fast_paths();
    test_grapheme_cache_epoch_zero();
    wui_tk_cell_font_shutdown();
    puts("PASS: scene pixel painter and cell-grid CPU draw");
    return 0;
}
