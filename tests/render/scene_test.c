#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "../common/temp_path.h"
#include "../font/fc_pin.h"
#include "base/spi/session.h"
#include "font/internal/cell_resolver.h"
#include "render/cpu/blend.h"
#include "render/cpu/cell_cache.h"
#include "render/cpu/decor.h"
#include "render/internal/ink.h"
#include "render/cpu/kernels.h"
#include "render/cpu/raster.h"
#include "render/internal/grid_walk.h"
#include "scene/spi/shape_math.h"
#include "wui_tk/font.h"
#include "wui_tk/grid.h"
#include "wui_tk/platform.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"
#include "wui_tk/session.h"
#include "wui_tk/unicode.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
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

static wui_tk_font_session *g_test_fonts;

/* Resolves the default descriptor in the test font session. */
static wui_tk_font_instance *default_fi(void) {
    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(g_test_fonts, NULL);
    assert(fi);
    return fi;
}

static void test_blend_modes_and_blend_rect(void) {
    enum { W = 4, H = 4 };
    static const struct {
        wui_tk_blend mode;
        uint32_t want;
    } cases[] = {
        { WUI_TK_BLEND_PREMUL, 0xFF80007Fu },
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
        wui_tk_render_scene_cpu_clipped(&s, NULL, NULL, out, W, H, W, wui_tk_rect2i_make(0, 0, W, H));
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
                &s, NULL, NULL, out, W, H, W, wui_tk_rect2i_make(0, 0, W, H));
            wui_tk_scene_destroy(&s);
            for (int p = 0; p < W * H; p++) {
                int x = p % W, y = p / W;
                bool in = x >= 1 && x < 3 && y >= 1 && y < 3;
                assert(out[p] == (in ? wants[k] : 0xFF0000FFu));
            }
        }
    }
}

static void test_blend_span_backgrounds(void) {
    enum { W = 259, H = 3 };
    const uint32_t bg = 0xFF102030u, other = 0xFF304050u, fg = 0xFFCC8833u;
    const int widths[] = { 1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33, 257 };
    wui_tk_scene scene = {0};
    const wui_tk_rect2i rect = wui_tk_rect2i_make(0, 0, W, H);
    for (int layer = 0; layer < 2; ++layer) {
        assert(wui_tk_scene_add_blend_rect_px(&scene, rect, from_argb(layer ? other : fg),
                                             layer ? 51 : 107) == WUI_TK_OK);
        for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); ++i) {
            wui_tk_rect2i clip = wui_tk_rect2i_make(1, 0, widths[i], H);
            for (int mark = 0; mark <= widths[i]; ++mark) {
                uint32_t out[W * H];
                fill_px(out, W * 2, bg);
                fill_px(out + W * 2, W, fg);
                if (mark) out[W + mark] = other;
                wui_tk_render_scene_cpu_clipped(&scene, NULL, NULL, out, W, H, W, clip);
                for (int y = 0; y < H; ++y) {
                    uint32_t base = y == 2 ? fg : bg;
                    const uint32_t *row = out + y * W;
                    assert(row[0] == base && row[widths[i] + 1] == base);
                    for (int x = 1; x <= widths[i]; ++x) {
                        uint32_t pixel = y == 1 && x == mark ? other : base;
                        pixel = wui_tk_blend_px(fg, pixel, 107);
                        if (layer) pixel = wui_tk_blend_px(other, pixel, 51);
                        assert(row[x] == pixel);
                    }
                }
            }
        }
    }
    wui_tk_scene_destroy(&scene);
}

/* Reconstruct each stair from the original half-period boundaries to check
 * partial first and last steps independently of the renderer's clip walk. */
static void test_wavy_underline_pixels(void) {
    enum { W = 87, H = 16 };
    const uint32_t fg = 0xAD6174F8u, bg = 0xFF192837u;
    const int periods[] = { -4, 2, 7, 8, 12, 25, 107 };
    wui_tk_scene scene = {0};
    uint32_t out[W * H];
    uint32_t expected[W * H];
    for (size_t p = 0; p < sizeof(periods) / sizeof(periods[0]); p++) {
        for (int amp = 1; amp <= 7; amp++) {
            const int half = wui_tk_max_i32(1, periods[p] / 2);
            const int steps = wui_tk_min_i32(amp, half);
            const int thick = 1 + amp % 3;
            for (int x = -25; x < 10; x += 3) {
                wui_tk_rect2i run = wui_tk_rect2i_make(x, 2, 79, 1);
                wui_tk_rect2i clip = wui_tk_rect2i_make(4, 3, W - 10, 5);
                assert(wui_tk_scene_reset(&scene, (wui_tk_rect2f){0}) == WUI_TK_OK);
                assert(wui_tk_scene_add_wavy_underline_px(
                    &scene, run, amp, periods[p], thick, from_argb(fg)) == WUI_TK_OK);
                fill_px(out, W * H, bg);
                fill_px(expected, W * H, bg);
                wui_tk_render_scene_cpu_clipped(&scene, NULL, NULL, out, W, H, W, clip);
                for (int base = x, phase = 0; base < x + run.width; base += half, phase ^= 1) {
                    for (int k = 0; k < steps; k++) {
                        int y0 = run.y + (phase ? k : steps - k - 1);
                        int left = base + k * half / steps;
                        int right = wui_tk_min_i32(x + run.width, base + (k + 1) * half / steps);
                        for (int y = y0; y < y0 + thick; y++) {
                            for (int xx = left; xx < right; xx++) {
                                if (wui_tk_rect2i_contains(clip, wui_tk_vec2i_make(xx, y))) {
                                    expected[y * W + xx] = wui_tk_blend_px(fg, bg, fg >> 24);
                                }
                            }
                        }
                    }
                }
                assert(memcmp(out, expected, sizeof(out)) == 0);
            }
        }
    }
    wui_tk_scene_destroy(&scene);
}

static void test_rounded_pixel_coverage(void) {
    /* Areas of the unit squares intersecting a quarter disk of radius 3,
     * integrated from sqrt(9 - x*x) and rounded to 8-bit coverage. */
    static const int corner[3][3] = {
        { 7, 147, 241 }, { 147, 255, 255 }, { 241, 255, 255 }
    };
    assert(wui_tk_shape_rrect_cov(0, 0, 0, 0, 2, 2, 1) == 200);
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            assert(wui_tk_shape_rrect_cov((float)x, (float)y, 0, 0, 24, 22, 3) == corner[y][x]);
        }
    }
    /* The inner arc of the 1 px stroke shares the center of the outer arc. */
    assert(abs(wui_tk_shape_rrect_ring_cov(1, 1, 0, 0, 24, 22, 3, 1) - 175) <= 1);
    assert(abs(wui_tk_shape_rrect_ring_cov(2, 1, 0, 0, 24, 22, 3, 1) - 22) <= 1);

    /* At the maximum radius a rounded square is a circle, including the
     * two central rows and columns. Exercise cached and uncached fills. */
    static const int radii[] = { 1, 3, 4, 6, 8, 32, 33 };
    for (size_t i = 0; i < sizeof(radii) / sizeof(radii[0]); ++i) {
        int r = radii[i], d = 2 * r;
        wui_tk_scene s = {0};
        uint32_t pixels[2 * 66 * 66];
        fill_px(pixels, (size_t)(2 * d * d), 0xFF000000u);
        wui_tk_color white = wui_tk_rgb(255, 255, 255);
        assert(wui_tk_scene_add_rounded_rect_px(
                   &s, wui_tk_rect2i_make(0, 0, d, d), r, white) == WUI_TK_OK);
        assert(wui_tk_scene_add_circle_px(
                   &s, wui_tk_vec2i_make(d + r, r), r, white, 255u) == WUI_TK_OK);
        wui_tk_render_scene_cpu_clipped(&s, NULL, NULL, pixels, 2 * d, d, 2 * d,
                                        wui_tk_rect2i_make(0, 0, 2 * d, d));
        for (int y = 0; y < d; ++y) {
            for (int x = 0; x < d; ++x) {
                float fx = (float)x, fy = (float)y, dim = (float)d, radius = (float)r;
                int cov = wui_tk_shape_rrect_cov(fx, fy, 0, 0, dim, dim, radius);
                assert(wui_tk_shape_rrect_radii_cov(fx, fy, 0, 0, dim, dim,
                                                     radius, radius, radius, radius) == cov);
                assert(pixels[y * 2 * d + x] == pixels[y * 2 * d + d + x]);
            }
        }
        wui_tk_scene_destroy(&s);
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
    assert(wui_tk_grid_get_cell_metrics(g_test_fonts, (wui_tk_grid_font){0}, &gm) == WUI_TK_OK);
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
    wui_tk_render_scene_cpu_clipped(&s, g_test_fonts, &desc, out, 40, 40, 40, wui_tk_rect2i_make(0, 0, 40, 40));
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
    wui_tk_render_scene_cpu_clipped(&s, g_test_fonts, &desc, gpx, 4, 4, 4, wui_tk_rect2i_make(0, 0, 4, 4));
    assert(gpx[0] == 0xFFDF0020u);
    assert(gpx[3] == 0xFF2000DFu);
    wui_tk_scene_destroy(&s);

    s = (wui_tk_scene){0};
    assert(wui_tk_scene_add_radial_gradient_px(
               &s, wui_tk_rect2f_make(0.0f, 0.0f, 4.0f, 4.0f),
               wui_tk_vec2f_make(0.5f, 0.5f), 0.25f,
               from_argb(0xFFFF0000u), from_argb(0xFF0000FFu), NULL) == WUI_TK_OK);
    fill_px(gpx, 16, 0u);
    wui_tk_render_scene_cpu_clipped(&s, g_test_fonts, &desc, gpx, 4, 4, 4, wui_tk_rect2i_make(0, 0, 4, 4));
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

static void test_read_row(const void *source, wui_tk_font_session *fonts, int32_t row,
                          int32_t c0, int32_t c1, wui_tk_grid_cell *out) {
    (void)fonts;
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
    int restores;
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

struct raster_env {
    struct wui_tk_cell_cache *cc;
    struct wui_tk_decor_cache *dc;
    const struct wui_tk_decor_set *ds;
    struct wui_tk_raster_worker rw;
};

static void raster_env_init(struct raster_env *re, const wui_tk_cell_metrics *m) {
    re->cc = wui_tk_cell_cache_create((size_t)(256u * 1024u));
    re->dc = wui_tk_decor_cache_create();
    re->ds = wui_tk_decor_get(re->dc, m);
    re->rw = (struct wui_tk_raster_worker){0};
    assert(wui_tk_raster_worker_init(&re->rw, re->cc));
}

static void raster_env_destroy(struct raster_env *re) {
    wui_tk_raster_worker_release(&re->rw);
    wui_tk_decor_cache_destroy(re->dc);
    wui_tk_cell_cache_destroy(re->cc);
}

static wui_tk_grid_view make_grid_view(
    const void *source, const wui_tk_grid_ops *ops, int cols, int rows, int cw, int ch,
    uint32_t default_fg, uint32_t default_bg, uint32_t cursor_color) {
    return (wui_tk_grid_view){
        .font = {0},
        .source = source,
        .ops = ops,
        .rect = wui_tk_rect2i_make(0, 0, cols * cw, rows * ch),
        .cells = { cols, rows },
        .default_fg = default_fg,
        .default_bg = default_bg,
        .cursor_color = cursor_color,
    };
}

struct grid_fb {
    struct fake_fb_ctx ctx;
    wui_tk_framebuffer_history hist;
    wui_tk_framebuffer fb;
};

static void grid_fb_init(struct grid_fb *gfb, int w, int h) {
    memset(gfb, 0, sizeof(*gfb));
    assert(acquire_fake_fb(&gfb->ctx, wui_tk_vec2i_make(w, h)) != NULL);
    gfb->fb = (wui_tk_framebuffer){
        .pixels = gfb->ctx.pixels,
        .history = &gfb->hist,
        .acquire_pixels = acquire_fake_fb,
        .acquire_pixels_ud = &gfb->ctx,
        .size = { w, h },
        .fresh = true,
    };
}

static void grid_fb_destroy(struct grid_fb *gfb) {
    wui_tk_framebuffer_history_release(&gfb->hist);
    free(gfb->ctx.pixels);
}

static wui_tk_renderer *create_cpu_renderer(int threads) {
    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .cpu_threads = threads,
        .fonts = g_test_fonts,
    });
    assert(r != NULL);
    return r;
}

static void test_render_session(void) {
    wui_tk_renderer *r = create_cpu_renderer(WUI_TK_RENDER_NONE);
    wui_tk_session *session = wui_tk_session_create();
    assert(session);
    assert(wui_tk_session_start(session, 0u) == WUI_TK_OK);
    struct grid_fb gfb;
    grid_fb_init(&gfb, 16, 16);
    const wui_tk_damage unchanged = {0};
    const wui_tk_grid_frame frame = {
        .ui_damage = &unchanged, .base = 0xff204060u, .cpu_only = true,
    };
    assert(wui_tk_session_frame_begin(session, 1u, 1u, 0u));
    wui_tk_grid_result result = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame);
    assert(!wui_tk_damage_is_empty(&result.damage));
    wui_tk_session_frame_end(session, true);

    assert(wui_tk_session_frame_begin(session, 1u, 2u, 0u));
    gfb.fb.fresh = false;
    result = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame);
    assert(wui_tk_damage_is_empty(&result.damage));
    wui_tk_session_frame_end(session, false);

    assert(wui_tk_session_frame_begin(session, 1u, 3u, 0u));
    wui_tk_framebuffer missing = { .size = {16, 16} };
    result = wui_tk_renderer_draw_grid(r, &missing, &frame);
    assert(wui_tk_damage_is_all(&result.damage));
    wui_tk_session_frame_end(session, false);

    assert(wui_tk_session_frame_begin(session, 1u, 4u, 0u));
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, 16, 16)) == WUI_TK_OK);
    assert(wui_tk_renderer_render_xrgb(
        r, &scene, gfb.fb.pixels, 16, 16, 16, (wui_tk_rect2i){0},
        wui_tk_rgb(10, 20, 30), 1.0f, 0u) == WUI_TK_OK);
    uint8_t rgba[16 * 16 * 4];
    assert(wui_tk_renderer_render_offscreen(
        r, &scene, 16, 16, 1.0f, wui_tk_rgb(10, 20, 30), 0u, rgba, sizeof(rgba)) == WUI_TK_OK);
    assert(rgba[0] == 10 && rgba[1] == 20 && rgba[2] == 30 && rgba[3] == 255);
    wui_tk_session_frame_end(session, true);

    assert(wui_tk_session_frame_begin(session, 1u, 5u, 0u));
    wui_tk_render_scene_cpu_clipped(
        &scene, g_test_fonts, NULL, gfb.fb.pixels, 16, 16, 16, wui_tk_rect2i_make(20, 20, 4, 4));
    wui_tk_session_frame_end(session, false);
    wui_tk_scene_destroy(&scene);

    /* A drawable requests GPU rendering, but this renderer has GPU support disabled. */
    assert(wui_tk_session_frame_begin(session, 1u, 6u, 0u));
    wui_tk_gpu_target_desc drawable = {0};
    gfb.fb.drawable = &drawable;
    wui_tk_grid_frame fallback = frame;
    fallback.cpu_only = false;
    fallback.repaint = true;
    result = wui_tk_renderer_draw_grid(r, &gfb.fb, &fallback);
    assert(!result.presented && !wui_tk_damage_is_empty(&result.damage));
    assert(gfb.fb.pixels[0] == frame.base);
    wui_tk_session_frame_end(session, true);

    wui_tk_session_stop(session);
    grid_fb_destroy(&gfb);
    wui_tk_renderer_destroy(r);

    char dir[PATH_MAX], path[PATH_MAX + 32];
    assert(wui_tk_test_temp_dir(dir, sizeof(dir), "wui-render-session-XXXXXX"));
    int n = snprintf(path, sizeof(path), "%s/session.json", dir);
    assert(n > 0 && (size_t)n < sizeof(path));
    assert(wui_tk_session_save(session, path) == WUI_TK_OK);
    wui_tk_session_destroy(session);
    char *json = wui_tk_file_read(path, "render session");
    assert(json);
    assert(strstr(json, "\"name\":\"Render grid\""));
    assert(strstr(json, "\"name\":\"Render XRGB\""));
    assert(strstr(json, "\"name\":\"Render offscreen\""));
    assert(strstr(json, "\"name\":\"Render clipped scene\""));
    assert(strstr(json, "\"renderer\":\"CPU\""));
    assert(strstr(json, "\"renderer\":\"CPU fallback\""));
    assert(strstr(json, "\"reason\":\"No damage\""));
    assert(strstr(json, "\"reason\":\"No CPU pixels\""));
    assert(strstr(json, "\"reason\":\"Empty clip\""));
    assert(strstr(json, "\"cat\":\"skip\""));
    assert(!strstr(json, "No frame submitted"));
    free(json);
    assert(remove(path) == 0);
#ifdef _WIN32
    assert(_rmdir(dir) == 0);
#else
    assert(rmdir(dir) == 0);
#endif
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

    const wui_tk_grid_view view = make_grid_view(
        &gd, &test_ops, COLS, ROWS, cw, ch, gd.default_fg, gd.default_bg, gd.cursor_color);
    struct raster_env re;
    raster_env_init(&re, m);

    uint32_t l0_fg = gd.default_fg;
    uint32_t l0_bg = gd.default_bg;
    compare_row_clip(&view, fi, re.ds, re.cc, &re.rw, 0, 1 * cw + cw / 2, COLS * cw, cw, ch, COLS,
                     l0_fg, l0_bg);
    compare_row_clip(&view, fi, re.ds, re.cc, &re.rw, 0, 0, 3 * cw + cw / 2, cw, ch, COLS, l0_fg, l0_bg);
    compare_row_clip(&view, fi, re.ds, re.cc, &re.rw, 1, 0, 3 * cw, cw, ch, COLS, l0_fg, l0_bg);
    compare_row_clip(&view, fi, re.ds, re.cc, &re.rw, 1, 2 * cw, COLS * cw, cw, ch, COLS, l0_fg, l0_bg);
    /* A paint range that starts on the wide tail resolves the head from the
     * full row. */
    compare_row_clip(&view, fi, re.ds, re.cc, &re.rw, 2, 3 * cw, COLS * cw, cw, ch, COLS, l0_fg, l0_bg);
    compare_row_clip(&view, fi, re.ds, re.cc, &re.rw, 2, 2 * cw, 4 * cw, cw, ch, COLS, l0_fg, l0_bg);
    /* Double-width rows walk halved logical columns. */
    compare_row_clip(&view, fi, re.ds, re.cc, &re.rw, 3, 2 * (2 * cw), COLS * cw, cw, ch, COLS,
                     l0_fg, l0_bg);
    compare_row_clip(&view, fi, re.ds, re.cc, &re.rw, 4, 0, COLS * cw, cw, ch, COLS, l0_fg, l0_bg);
    compare_row_clip(&view, fi, re.ds, re.cc, &re.rw, 5, 0, COLS * cw, cw, ch, COLS, l0_fg, l0_bg);

    raster_env_destroy(&re);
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
    uint32_t handle = wui_tk_grid_intern_grapheme(g_test_fonts, seq, 2);
    assert(wui_tk_grapheme_is_handle(handle));
    gd.cells[0][1] = (wui_tk_grid_cell){
        .fg = 0xFFE8EEF5u,
        .bg = 0xFF101820u,
        .text = handle,
    };

    const wui_tk_grid_view view = make_grid_view(
        &gd, &test_ops, COLS, ROWS, cw, ch, gd.default_fg, gd.default_bg, gd.cursor_color);
    struct raster_env re;
    raster_env_init(&re, m);
    uint32_t *px = (uint32_t *)calloc((size_t)COLS * cw * (size_t)ch, sizeof(uint32_t));
    assert(px);
    raster_row_once(&view, fi, re.ds, re.cc, &re.rw, px, COLS * cw, 0, 0, COLS * cw, cw, ch, COLS,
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
    raster_env_destroy(&re);
}

/* Metrics and paint follow the configured size, and the zero descriptor and an
 * explicit descriptor at that size share one resolved instance. */
static void test_configured_size_metrics_and_paint(void) {
    const wui_tk_font_settings size14 = { .cell_size_pt = 14 };
    assert(wui_tk_font_set_settings(g_test_fonts, &size14) == WUI_TK_OK);
    wui_tk_grid_cell_metrics zero = {0}, explicit14 = {0};
    assert(wui_tk_grid_get_cell_metrics(g_test_fonts, (wui_tk_grid_font){0}, &zero) == WUI_TK_OK);
    assert(wui_tk_grid_get_cell_metrics(
               g_test_fonts,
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
    const wui_tk_grid_view view = make_grid_view(
        &gd, &test_ops, COLS, ROWS, cw, ch, gd.default_fg, gd.default_bg, gd.cursor_color);
    struct raster_env re;
    raster_env_init(&re, m);
    uint32_t *zero_px = (uint32_t *)calloc((size_t)COLS * cw * (size_t)ch, sizeof(uint32_t));
    uint32_t *named_px = (uint32_t *)calloc((size_t)COLS * cw * (size_t)ch, sizeof(uint32_t));
    assert(zero_px && named_px);
    raster_row_once(&view, fi, re.ds, re.cc, &re.rw, zero_px, COLS * cw, 0, 0, COLS * cw, cw, ch,
                    COLS, gd.default_fg, gd.default_bg, 0);
    wui_tk_font_instance *named =
        wui_tk_grid_font_resolve(g_test_fonts, &(wui_tk_grid_font){ .size_pt = 14, .scale_120 = 120u });
    assert(named == fi);
    raster_row_once(&view, named, re.ds, re.cc, &re.rw, named_px, COLS * cw, 0, 0, COLS * cw, cw, ch,
                    COLS, gd.default_fg, gd.default_bg, 0);
    assert(memcmp(zero_px, named_px, (size_t)COLS * cw * (size_t)ch * sizeof(uint32_t)) == 0);
    free(zero_px);
    free(named_px);
    raster_env_destroy(&re);
    assert(wui_tk_font_set_settings(g_test_fonts, NULL) == WUI_TK_OK);
}

/* ---- Full renderer frames ---- */

static void test_draw_grid_cpu_and_cold_warm_raster(void) {
    wui_tk_renderer *r = create_cpu_renderer(2);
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
    const wui_tk_grid_view view = make_grid_view(
        &gd, &test_ops, gd.cols, gd.rows, cw, ch, gd.default_fg, gd.default_bg, gd.cursor_color);

    struct grid_fb gfb;
    grid_fb_init(&gfb, w, h);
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
    };
    wui_tk_grid_result res = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame);
    assert(!res.presented);
    assert(!wui_tk_damage_is_empty(&res.damage));
    assert(gfb.fb.pixels[2 * w + (w - 14)] == 0xFF00AAFFu);
    assert(gfb.fb.pixels[3 * w + cw * 5] == gd.default_bg);

    /* Repeated frames with a forced repaint keep the glyph caches and paint
     * the same pixels. */
    uint32_t *first_pass = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
    assert(first_pass);
    memcpy(first_pass, gfb.fb.pixels, (size_t)w * (size_t)h * sizeof(uint32_t));
    wui_tk_grid_frame repaint_frame = frame;
    repaint_frame.repaint = true;
    wui_tk_grid_result res_repaint = wui_tk_renderer_draw_grid(r, &gfb.fb, &repaint_frame);
    assert(!wui_tk_damage_is_empty(&res_repaint.damage));
    assert(memcmp(first_pass, gfb.fb.pixels, (size_t)w * (size_t)h * sizeof(uint32_t)) == 0);
    free(first_pass);

    uint32_t *band = (uint32_t *)calloc((size_t)(cw * 2) * (size_t)ch, sizeof(uint32_t));
    int32_t bw = 0, bh = 0;
    assert(wui_tk_renderer_cursor_band(
        r, &view, 0, 1, 1, band, (size_t)(cw * 2) * (size_t)ch, &bw, &bh));
    assert(bw == cw && bh == ch);
    free(band);

    struct raster_env re;
    raster_env_init(&re, m);

    uint32_t *cold = (uint32_t *)calloc((size_t)w * (size_t)ch, sizeof(uint32_t));
    uint32_t *warm = (uint32_t *)calloc((size_t)w * (size_t)ch, sizeof(uint32_t));
    raster_row_once(&view, fi, re.ds, re.cc, &re.rw, cold, w, 1, 0, gd.cols * cw, cw, ch,
                    gd.cols, gd.default_fg, gd.default_bg, 0);

    /* Second and third passes warm and resolve cached cell tiles identically. */
    for (int pass = 0; pass < 2; pass++) {
        memset(warm, 0, (size_t)w * (size_t)ch * sizeof(uint32_t));
        raster_row_once(&view, fi, re.ds, re.cc, &re.rw, warm, w, 1, 0, gd.cols * cw, cw, ch,
                        gd.cols, gd.default_fg, gd.default_bg, 0);
        assert(memcmp(cold, warm, (size_t)w * (size_t)ch * sizeof(uint32_t)) == 0);
    }

    free(cold);
    free(warm);
    raster_env_destroy(&re);
    wui_tk_scene_destroy(&ui);
    grid_fb_destroy(&gfb);
    wui_tk_renderer_destroy(r);
}

static void test_ink_overlap(void) {
    wui_tk_rect2i small = wui_tk_rect2i_make(12, 8, 28, 25);
    const int32_t edges[] = {
        INT32_MIN, -32, -1, 0, 7, 8, 11, 12, 32, 33, 39, 40, INT32_MAX - 1, INT32_MAX,
    };
    const int32_t sizes[] = { 1, 2, 3, INT32_MAX };
    const size_t n = sizeof(edges) / sizeof(edges[0]);
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < n; ++j) {
            for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); ++k) {
                wui_tk_rect2i ink = wui_tk_rect2i_make(edges[i], edges[j], sizes[k], sizes[k]);
                assert(wui_tk_render_ink_outside(ink, small) == !wui_tk_rect2i_overlaps(ink, small));
            }
        }
    }
}

static void restore_small_region(void *ud, const wui_tk_damage *overwrite) {
    struct fake_fb_ctx *ctx = ud;
    assert(overwrite && !wui_tk_damage_is_all(overwrite) && overwrite->count == 1);
    wui_tk_rect2i q = overwrite->rects[0];
    assert(wui_tk_rect2i_eq(q, wui_tk_rect2i_make(12, 8, 28, 25)));
    for (int y = q.y; y < q.y + q.height; ++y) {
        fill_px(ctx->pixels + y * ctx->w + q.x, (size_t)q.width, 0u);
    }
    ++ctx->restores;
}

/* The renderer must replace even the skipped pixels under translucent and
 * rounded overlays, with the same result as a full repaint. */
static void test_clipped_backgrounds(void) {
    enum { W = 152, H = 96 };
    wui_tk_renderer *r = create_cpu_renderer(1);
    struct grid_fb gfb;
    grid_fb_init(&gfb, W, H);
    wui_tk_scene s = {0};
    wui_tk_rect2i full = wui_tk_rect2i_make(0, 0, W, H);
    wui_tk_rect2i clip = wui_tk_rect2i_make(12, 8, 120, 80);
    wui_tk_rect2i small = wui_tk_rect2i_make(12, 8, 28, 25);
    uint32_t reference[W * H];
    for (int pass = 0; pass < 4; ++pass) {
        assert(wui_tk_scene_reset(&s, (wui_tk_rect2f){0}) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&s, full, from_argb(0xFF243343u)) == WUI_TK_OK);
        assert(wui_tk_scene_push_rounded_clip_px(&s, clip, pass == 1 ? 16 : 0) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&s, full, from_argb(0xFFEE1122u)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rounded_rect_px(
            &s, clip, pass == 2 ? 11 : 0, from_argb(pass == 3 ? 0x80334455u : 0xFF334455u)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&s, wui_tk_rect2i_make(100, 40, 16, 8),
                                        from_argb(0xFF4488AAu)) == WUI_TK_OK);
        assert(wui_tk_scene_pop_clip_px(&s) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect_px(&s, wui_tk_rect2i_make(25, 10, 20, 19),
                                        from_argb(0x88440066u)) == WUI_TK_OK);

        /* Compare with a full traversal that cannot use the saved ink. */
        wui_tk_scene plain = s;
        plain.op_key_count = 0;
        fill_px(reference, W * H, 0xFF112233u);
        wui_tk_render_scene_cpu_clipped(&plain, g_test_fonts, NULL, reference, W, H, W, full);
        wui_tk_damage damage = { .rects = { small }, .count = 1 };
        wui_tk_grid_frame frame = {
            .ui = &s, .ui_damage = &damage, .base = 0xFF112233u, .cpu_only = true, .repaint = true,
        };
        (void)wui_tk_renderer_draw_grid(r, &gfb.fb, &frame);
        assert(!memcmp(gfb.fb.pixels, reference, sizeof(reference)));
        gfb.fb.fresh = false;
        frame.repaint = false;
        gfb.fb.restore_pixels = restore_small_region;
        wui_tk_grid_result res = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame);
        gfb.fb.restore_pixels = NULL;
        assert(gfb.ctx.restores == pass + 1);
        assert(!wui_tk_damage_is_all(&res.damage) && res.damage.count == 1);
        assert(!memcmp(gfb.fb.pixels, reference, sizeof(reference)));
    }
    wui_tk_scene_destroy(&s);
    grid_fb_destroy(&gfb);
    wui_tk_renderer_destroy(r);
}

static void restore_entire_grid(void *ud, const wui_tk_damage *overwrite) {
    struct fake_fb_ctx *ctx = ud;
    assert(!overwrite);
    ++ctx->restores;
}

static void test_overlay_only_color_change(void) {
    wui_tk_renderer *r = create_cpu_renderer(2);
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
    const wui_tk_grid_view view = make_grid_view(
        &gd, &test_ops, gd.cols, gd.rows, cw, ch, gd.default_fg, gd.default_bg, gd.cursor_color);

    struct grid_fb gfb;
    grid_fb_init(&gfb, w, h);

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
    wui_tk_grid_result res_a = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame_a);
    assert(!wui_tk_damage_is_empty(&res_a.damage));
    gfb.fb.fresh = false;

    wui_tk_damage_track(&dt, &ui_b, &dmg_b);
    wui_tk_grid_frame frame_b = frame_a;
    frame_b.ui = &ui_b;
    frame_b.ui_damage = &dmg_b;
    frame_b.repaint = false;
    gfb.fb.restore_pixels = restore_entire_grid;
    wui_tk_grid_result res_b = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame_b);
    assert(gfb.ctx.restores == 1);
    assert(!wui_tk_damage_is_empty(&res_b.damage));
    assert(!wui_tk_damage_is_all(&res_b.damage));

    /* The incremental overlay pass must match a full repaint of the same
     * content. */
    struct grid_fb ref_fb;
    grid_fb_init(&ref_fb, w, h);
    wui_tk_grid_frame frame_ref = frame_b;
    frame_ref.repaint = true;
    wui_tk_grid_result res_ref = wui_tk_renderer_draw_grid(r, &ref_fb.fb, &frame_ref);
    assert(!wui_tk_damage_is_empty(&res_ref.damage));
    assert(memcmp(gfb.fb.pixels, ref_fb.fb.pixels, (size_t)w * (size_t)h * sizeof(uint32_t)) == 0);

    wui_tk_scene_destroy(&ui_a);
    wui_tk_scene_destroy(&ui_b);
    wui_tk_damage_tracker_destroy(&dt);
    grid_fb_destroy(&gfb);
    grid_fb_destroy(&ref_fb);
    wui_tk_renderer_destroy(r);
}

/* A row whose key is zero repaints on every frame even when nothing changed. */
static void test_zero_row_keys_repaint(void) {
    wui_tk_renderer *r = create_cpu_renderer(0);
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
    const wui_tk_grid_view view = make_grid_view(
        &gd, &test_ops, gd.cols, gd.rows, cw, ch, gd.default_fg, gd.default_bg, gd.cursor_color);

    struct grid_fb gfb;
    grid_fb_init(&gfb, w, h);
    const wui_tk_grid_frame frame = {
        .grid = &view,
        .ui_font = {0},
        .ui_damage = &no_ui,
        .base = 0xFF080C10u,
        .repaint = true,
        .cpu_only = true,
    };
    wui_tk_grid_result res1 = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame);
    assert(!wui_tk_damage_is_empty(&res1.damage));
    gfb.fb.fresh = false;

    wui_tk_grid_frame frame2 = frame;
    frame2.repaint = false;
    wui_tk_grid_result res2 = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame2);
    assert(!wui_tk_damage_is_empty(&res2.damage));

    /* With the key filled in, the changed key paints once and a further
     * unchanged frame paints nothing. */
    gd.keys[0] = 1u;
    wui_tk_grid_result res3 = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame2);
    assert(!wui_tk_damage_is_empty(&res3.damage));
    wui_tk_grid_result res4 = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame2);
    assert(wui_tk_damage_is_empty(&res4.damage));

    grid_fb_destroy(&gfb);
    wui_tk_renderer_destroy(r);
}

/* A failed row-buffer growth leaves the row unpainted, reports damage, keeps
 * the history incomplete, and the next frame repaints the row. */
static void test_row_buffer_failure_repaints(void) {
    wui_tk_renderer *r = create_cpu_renderer(2);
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
    const wui_tk_grid_view view = make_grid_view(
        &gd, &test_ops, gd.cols, gd.rows, cw, ch, gd.default_fg, gd.default_bg, gd.cursor_color);

    struct grid_fb gfb;
    grid_fb_init(&gfb, w, h);
    const wui_tk_grid_frame frame = {
        .grid = &view,
        .ui_font = {0},
        .ui_damage = &no_ui,
        .base = 0xFF080C10u,
        .repaint = true,
        .cpu_only = true,
    };
    wui_tk_grid_result res1 = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame);
    assert(!wui_tk_damage_is_empty(&res1.damage));
    gfb.fb.fresh = false;

    wui_tk_grid_frame frame2 = frame;
    frame2.repaint = true;
    wui_tk_grid_thread_row_test_fail(64);
    wui_tk_grid_result res2 = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame2);
    wui_tk_grid_thread_row_test_fail(0);
    assert(wui_tk_damage_is_all(&res2.damage));

    /* The failed frame left the history incomplete, so the next frame repaints
     * the rows even though nothing changed. */
    wui_tk_grid_frame frame3 = frame;
    frame3.repaint = false;
    wui_tk_grid_result res3 = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame3);
    assert(!wui_tk_damage_is_empty(&res3.damage));

    /* The retried frame committed, so a further unchanged frame paints nothing. */
    wui_tk_grid_result res4 = wui_tk_renderer_draw_grid(r, &gfb.fb, &frame3);
    assert(wui_tk_damage_is_empty(&res4.damage));

    grid_fb_destroy(&gfb);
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

static void spy_read_row(const void *source, wui_tk_font_session *fonts, int32_t row,
                         int32_t c0, int32_t c1, wui_tk_grid_cell *out) {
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
        wui_tk_glyph_intern_reset(fonts);
    }
    test_read_row(&s->base, fonts, row, c0, c1, out);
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

    const wui_tk_grid_view view = make_grid_view(
        &sg, &spy_ops, COLS, ROWS, cw, ch,
        sg.base.default_fg, sg.base.default_bg, sg.base.cursor_color);
    struct raster_env re;
    raster_env_init(&re, m);

    /* (a) reach = 0 starting directly on WUI_TK_CELL_WIDE_TAIL (col 3). */
    compare_row_clip_reach(&view, fi, re.ds, re.cc, &re.rw, 0, 3 * cw, 4 * cw, cw, ch, COLS,
                           sg.base.default_fg, sg.base.default_bg, 0);
    compare_row_clip_reach(&view, fi, re.ds, re.cc, &re.rw, 0, 3 * cw, COLS * cw, cw, ch, COLS,
                           sg.base.default_fg, sg.base.default_bg, 0);

    /* (b) reach = 0 starting at c0 = 3 inside "->fix" right after SHAPE_BREAK
     * at col 2, plus ending at c1 = 3 to exercise rightward segment expansion. */
    compare_row_clip_reach(&view, fi, re.ds, re.cc, &re.rw, 1, 3 * cw, 5 * cw, cw, ch, COLS,
                           sg.base.default_fg, sg.base.default_bg, 0);
    compare_row_clip_reach(&view, fi, re.ds, re.cc, &re.rw, 1, 3 * cw, COLS * cw, cw, ch, COLS,
                           sg.base.default_fg, sg.base.default_bg, 0);
    compare_row_clip_reach(&view, fi, re.ds, re.cc, &re.rw, 1, 2 * cw, 3 * cw, cw, ch, COLS,
                           sg.base.default_fg, sg.base.default_bg, 0);

    /* (c) Bounded read_row on a narrow blank-edge window does not read the full row. */
    uint32_t *px = (uint32_t *)calloc((size_t)(COLS * cw) * (size_t)ch, sizeof(uint32_t));
    assert(px);
    spy_grid_reset_counts(&sg);
    raster_row_once(&view, fi, re.ds, re.cc, &re.rw, px, COLS * cw, 3, 24 * cw, 28 * cw, cw, ch, COLS,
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

    raster_env_destroy(&re);
}

/* Verifies that grapheme clusters receive a nonzero cache ID and hit the cell
 * cache on the first session when intern_epoch is 0, while a reset during
 * read_row keeps affected handles out of the cache. */
static void test_grapheme_cache_epoch_zero(void) {
    assert(wui_tk_glyph_intern_epoch(g_test_fonts) == 0u);
    enum { ROWS = 1, COLS = 8 };
    wui_tk_font_instance *fi = default_fi();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    int cw = m->cell_w;
    int ch = m->cell_h;

    struct spy_grid sg;
    memset(&sg, 0, sizeof(sg));
    test_grid_init(&sg.base, ROWS, COLS, 0xFFE8EEF5u, 0xFF101820u);
    const uint32_t seq[2] = { 'e', 0x0301u };
    uint32_t handle = wui_tk_grid_intern_grapheme(g_test_fonts, seq, 2);
    assert(wui_tk_grapheme_is_handle(handle));
    sg.base.cells[0][1] = (wui_tk_grid_cell){
        .fg = sg.base.default_fg,
        .bg = sg.base.default_bg,
        .text = handle,
    };

    const wui_tk_grid_view view = make_grid_view(
        &sg, &spy_ops, COLS, ROWS, cw, ch,
        sg.base.default_fg, sg.base.default_bg, sg.base.cursor_color);

    struct walk_record rec = { .target_col = 1 };
    const wui_tk_grid_walk_sink sink = {
        .cell = record_cell,
        .ctx = &rec,
    };
    assert(wui_tk_grid_walk_row(fi, &view, 0, 0, COLS, WUI_TK_GRID_WALK_PEEK, &sink));
    uint64_t expected_id = wui_tk_grid_glyph_id_unshaped(handle, 0u, 0u);
    assert(expected_id != 0u);
    assert(rec.target_id == expected_id);

    struct raster_env re;
    raster_env_init(&re, m);

    size_t px_n = (size_t)(COLS * cw) * (size_t)ch;
    uint32_t *pass1 = (uint32_t *)calloc(px_n, sizeof(uint32_t));
    uint32_t *pass3 = (uint32_t *)calloc(px_n, sizeof(uint32_t));
    assert(pass1 && pass3);
    /* Two raster passes warm the 2-hit filter and promote the cluster tile. */
    raster_row_once(&view, fi, re.ds, re.cc, &re.rw, pass1, COLS * cw, 0, 0, COLS * cw, cw, ch, COLS,
                    sg.base.default_fg, sg.base.default_bg, 0);
    raster_row_once(&view, fi, re.ds, re.cc, &re.rw, pass3, COLS * cw, 0, 0, COLS * cw, cw, ch, COLS,
                    sg.base.default_fg, sg.base.default_bg, 0);
    assert(memcmp(pass1, pass3, px_n * sizeof(uint32_t)) == 0);

    struct wui_tk_cell_class *cls = wui_tk_cell_cache_begin(
        re.cc, wui_tk_vec2i_make(cw, ch), wui_tk_font_instance_cache_key(fi),
        sg.base.default_fg, sg.base.default_bg, COLS, &re.rw.cache, 1);
    assert(cls != NULL);
    struct wui_tk_cell_key key = {
        .glyph = expected_id,
        .font_version = wui_tk_font_instance_cache_key(fi),
        .fg = sg.base.default_fg,
        .bg = sg.base.default_bg,
    };
    struct wui_tk_cell_tile hit = wui_tk_cell_cache_find(cls, re.rw.cache, &key);
    assert(hit.px != NULL);
    wui_tk_cell_cache_publish(re.cc, cls, &re.rw.cache, 1);

    memset(pass3, 0, px_n * sizeof(uint32_t));
    raster_row_once(&view, fi, re.ds, re.cc, &re.rw, pass3, COLS * cw, 0, 0, COLS * cw, cw, ch, COLS,
                    sg.base.default_fg, sg.base.default_bg, 0);
    assert(memcmp(pass1, pass3, px_n * sizeof(uint32_t)) == 0);

    /* A table reset during read_row leaves handles in that row uncacheable. */
    sg.reset_intern_on_read = true;
    rec = (struct walk_record){ .target_col = 1, .target_id = 1u };
    assert(wui_tk_grid_walk_row(fi, &view, 0, 0, COLS, WUI_TK_GRID_WALK_PEEK, &sink));
    assert(rec.target_id == 0u);

    free(pass1);
    free(pass3);
    raster_env_destroy(&re);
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

static float ref_clampf01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static uint8_t ref_quantize_cov_f(float a) {
    int32_t v = (int32_t)floorf(ref_clampf01(a) * 255.0f + 0.5f);
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return (uint8_t)v;
}

static void ref_paint_solid_rect_full_sdf(
    uint32_t *px,
    int32_t w,
    int32_t h,
    wui_tk_rect2i paint_clip,
    wui_tk_rect2f rect,
    wui_tk_vec2f offset,
    wui_tk_clip_rect scene_clip,
    wui_tk_color fill,
    wui_tk_color border,
    float radius_px,
    float border_px,
    uint8_t corner_mask,
    float dpr) {
    const struct wui_tk_render_kernels *k =
        wui_tk_render_kernels_for(wui_tk_render_isa_resolve(WUI_TK_ISA_AUTO));
    wui_tk_rect2i target = wui_tk_rect2i_intersect(wui_tk_rect2i_make(0, 0, w, h), paint_clip);
    float hx = rect.width * 0.5f;
    float hy = rect.height * 0.5f;
    float cx = rect.x + hx;
    float cy = rect.y + hy;
    float eff_dpr = dpr > 0.5f ? dpr : 0.5f;
    float fill_a_f = (float)fill.a / 255.0f;
    float border_a_f = (float)border.a / 255.0f;
    uint32_t fill_opaque = wui_tk_color_to_argb32(fill) | 0xFF000000u;
    uint32_t border_opaque = wui_tk_color_to_argb32(border) | 0xFF000000u;
    bool has_border = border_px > 0.0f && border.a > 0u;

    /* Pixels more than 1 / eff_dpr outside the rect or outside scene_clip always have zero
     * coverage, so bounding the reference scan skips only provably untouched pixels. */
    float pad = 1.0f / eff_dpr + 1.0f;
    float bx0 = rect.x + offset.x - pad;
    float by0 = rect.y + offset.y - pad;
    float bx1 = rect.x + rect.width + offset.x + pad;
    float by1 = rect.y + rect.height + offset.y + pad;
    if (bx0 < scene_clip.min_x) bx0 = scene_clip.min_x;
    if (by0 < scene_clip.min_y) by0 = scene_clip.min_y;
    if (bx1 > scene_clip.max_x) bx1 = scene_clip.max_x;
    if (by1 > scene_clip.max_y) by1 = scene_clip.max_y;
    int32_t py0 = (int32_t)floorf(by0 * dpr) - 1;
    int32_t py1 = (int32_t)ceilf(by1 * dpr) + 1;
    int32_t px0 = (int32_t)floorf(bx0 * dpr) - 1;
    int32_t px1 = (int32_t)ceilf(bx1 * dpr) + 1;
    if (py0 < target.y) py0 = target.y;
    if (py1 > target.y + target.height) py1 = target.y + target.height;
    if (px0 < target.x) px0 = target.x;
    if (px1 > target.x + target.width) px1 = target.x + target.width;

    float min_h = hx < hy ? hx : hy;
    float r_tl = (corner_mask & WUI_TK_CORNER_TOP_LEFT) ? (radius_px > min_h ? min_h : radius_px) : 0.0f;
    float r_tr = (corner_mask & WUI_TK_CORNER_TOP_RIGHT) ? (radius_px > min_h ? min_h : radius_px) : 0.0f;
    float r_bl = (corner_mask & WUI_TK_CORNER_BOTTOM_LEFT) ? (radius_px > min_h ? min_h : radius_px) : 0.0f;
    float r_br = (corner_mask & WUI_TK_CORNER_BOTTOM_RIGHT) ? (radius_px > min_h ? min_h : radius_px) : 0.0f;

    for (int32_t py = py0; py < py1; py++) {
        float wy = ((float)py + 0.5f) / dpr;
        if (wy < scene_clip.min_y || wy > scene_clip.max_y) {
            continue;
        }
        float dy0 = wy - scene_clip.min_y;
        float dy1 = scene_clip.max_y - wy;
        float min_cd_y = dy0 < dy1 ? dy0 : dy1;
        float ly = (wy - offset.y) - cy;
        float abs_ly = ly < 0.0f ? -ly : ly;
        float r_left = ly < 0.0f ? r_tl : r_bl;
        float r_right = ly < 0.0f ? r_tr : r_br;
        uint32_t *row = px + (size_t)py * (size_t)w;
        for (int32_t chunk_x = px0; chunk_x < px1; chunk_x += 256) {
            int32_t chunk_n = px1 - chunk_x;
            if (chunk_n > 256) {
                chunk_n = 256;
            }
            uint8_t fill_cov[256];
            uint8_t border_cov[256];
            bool any_fill = false;
            bool any_border = false;
            for (int32_t i = 0; i < chunk_n; i++) {
                int32_t p = chunk_x + i;
                uint8_t fc = 0u;
                uint8_t bc = 0u;
                float wx = ((float)p + 0.5f) / dpr;
                if (wx >= scene_clip.min_x && wx <= scene_clip.max_x) {
                    float dx0 = wx - scene_clip.min_x;
                    float dx1 = scene_clip.max_x - wx;
                    float min_cd = dx0 < dx1 ? dx0 : dx1;
                    if (min_cd_y < min_cd) min_cd = min_cd_y;
                    float clip_alpha = min_cd * eff_dpr + 0.5f;
                    if (clip_alpha < 0.0f) clip_alpha = 0.0f;
                    else if (clip_alpha > 1.0f) clip_alpha = 1.0f;
                    if (clip_alpha > 0.001f) {
                        float lx = (wx - offset.x) - cx;
                        float r = lx < 0.0f ? r_left : r_right;
                        float qx = (lx < 0.0f ? -lx : lx) - hx + r;
                        float qy = abs_ly - hy + r;
                        float d;
                        if (qx <= 0.0f && qy <= 0.0f) {
                            /* Both exterior components are 0, so sqrtf(0) == 0 exactly. */
                            d = (qx > qy ? qx : qy) - r;
                        } else {
                            float ox = qx > 0.0f ? qx : 0.0f;
                            float oy = qy > 0.0f ? qy : 0.0f;
                            float inner = qx > qy ? qx : qy;
                            if (inner > 0.0f) inner = 0.0f;
                            d = sqrtf(ox * ox + oy * oy) + inner - r;
                        }
                        float outer_cov = 0.5f - d * eff_dpr;
                        if (outer_cov < 0.0f) outer_cov = 0.0f;
                        else if (outer_cov > 1.0f) outer_cov = 1.0f;
                        outer_cov *= clip_alpha;
                        if (outer_cov > 0.0f) {
                            if (has_border) {
                                float stroke_mix = 0.5f + (d + border_px) * eff_dpr;
                                if (stroke_mix < 0.0f) stroke_mix = 0.0f;
                                else if (stroke_mix > 1.0f) stroke_mix = 1.0f;
                                float fa = fill_a_f * (1.0f - stroke_mix) * outer_cov;
                                float ba = border_a_f * stroke_mix * outer_cov;
                                int32_t fv = (int32_t)floorf(fa * 255.0f + 0.5f);
                                int32_t bv = (int32_t)floorf(ba * 255.0f + 0.5f);
                                fc = (uint8_t)(fv < 0 ? 0 : (fv > 255 ? 255 : fv));
                                bc = (uint8_t)(bv < 0 ? 0 : (bv > 255 ? 255 : bv));
                            } else {
                                float fa = fill_a_f * outer_cov;
                                int32_t fv = (int32_t)floorf(fa * 255.0f + 0.5f);
                                fc = (uint8_t)(fv < 0 ? 0 : (fv > 255 ? 255 : fv));
                            }
                        }
                    }
                }
                fill_cov[i] = fc;
                border_cov[i] = bc;
                any_fill = any_fill || fc > 0u;
                any_border = any_border || bc > 0u;
            }
            if (fill.a > 0u && any_fill) {
                k->blend_any(row + chunk_x, fill_cov, chunk_n, fill_opaque);
            }
            if (any_border) {
                k->blend_any(row + chunk_x, border_cov, chunk_n, border_opaque);
            }
        }
    }
}

/* Verifies that the 9-patch solid-rect interior fast path matches the full per-pixel
 * SDF evaluator bit-for-bit across radii, borders, fills, corner masks, clips, and DPRs. */
static void test_solid_rect_9patch_pixel_exact_vs_full_sdf(void) {
    static const float radii[3] = { 0.0f, 6.0f, 14.0f };
    static const float borders[3] = { 0.0f, 1.0f, 2.0f };
    static const wui_tk_color fills[3] = {
        { 44u, 118u, 212u, 255u },
        { 44u, 118u, 212u, 128u },
        { 0u, 0u, 0u, 0u },
    };
    static const uint8_t masks[4] = {
        WUI_TK_CORNER_ALL,
        WUI_TK_CORNER_TOP_LEFT | WUI_TK_CORNER_TOP_RIGHT,
        WUI_TK_CORNER_BOTTOM_RIGHT,
        WUI_TK_CORNER_NONE,
    };
    static const float dprs[2] = { 1.0f, 2.0f };
    const wui_tk_color border_col = wui_tk_rgba(240u, 180u, 60u, 220u);

    for (size_t di = 0u; di < 2u; di++) {
        float dpr = dprs[di];
        int32_t w = (int32_t)(96.0f * dpr);
        int32_t h = (int32_t)(72.0f * dpr);
        size_t n = (size_t)w * (size_t)h;
        uint32_t *got = (uint32_t *)malloc(n * sizeof(uint32_t));
        uint32_t *ref = (uint32_t *)malloc(n * sizeof(uint32_t));
        assert(got && ref);

        const wui_tk_rect2i clips[3] = {
            wui_tk_rect2i_make(0, 0, w, h),
            wui_tk_rect2i_make((int32_t)(10.0f * dpr), (int32_t)(8.0f * dpr),
                               (int32_t)(48.0f * dpr), (int32_t)(38.0f * dpr)),
            wui_tk_rect2i_make((int32_t)(28.0f * dpr), (int32_t)(24.0f * dpr),
                               (int32_t)(30.0f * dpr), (int32_t)(20.0f * dpr)),
        };
        wui_tk_color clear_col = wui_tk_rgba(0x18u, 0x26u, 0x38u, 0xFFu);
        uint32_t clear_word = wui_tk_color_to_argb32(clear_col);
        uint32_t *base_got = (uint32_t *)malloc(n * sizeof(uint32_t));
        uint32_t *base_ref[3];
        assert(base_got != NULL);
        fill_px(base_got, n, 0xFF776655u);
        for (size_t ci = 0u; ci < 3u; ci++) {
            base_ref[ci] = (uint32_t *)malloc(n * sizeof(uint32_t));
            assert(base_ref[ci] != NULL);
            memcpy(base_ref[ci], base_got, n * sizeof(uint32_t));
            wui_tk_rect2i target = wui_tk_rect2i_intersect(
                wui_tk_rect2i_make(0, 0, w, h), clips[ci]);
            for (int32_t py = target.y; py < target.y + target.height; py++) {
                fill_px(base_ref[ci] + (size_t)py * (size_t)w + (size_t)target.x,
                        (size_t)target.width, clear_word);
            }
        }

        for (size_t ri = 0u; ri < 3u; ri++) {
            for (size_t bi = 0u; bi < 3u; bi++) {
                for (size_t fi = 0u; fi < 3u; fi++) {
                    if (fills[fi].a == 0u && borders[bi] == 0.0f) {
                        continue;
                    }
                    for (size_t mi = 0u; mi < 4u; mi++) {
                        for (size_t ci = 0u; ci < 3u; ci++) {
                            wui_tk_scene s = {0};
                            wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 96.0f, 72.0f);
                            assert(wui_tk_scene_reset(&s, vp) == WUI_TK_OK);
                            wui_tk_vec2f offset = (mi == 2u)
                                ? wui_tk_vec2f_make(3.0f, -2.0f)
                                : wui_tk_vec2f_make(0.0f, 0.0f);
                            if (offset.x != 0.0f || offset.y != 0.0f) {
                                assert(wui_tk_scene_push_xform(
                                           &s, wui_tk_xform_translate(offset.x, offset.y), false) == WUI_TK_OK);
                            }
                            wui_tk_clip_rect sc_clip = wui_tk_clip_rect_from_rect2f(vp);
                            if (ci == 1u) {
                                wui_tk_rect2f sub = wui_tk_rect2f_make(12.0f, 10.0f, 68.0f, 50.0f);
                                assert(wui_tk_scene_push_clip(&s, sub, true) == WUI_TK_OK);
                                sc_clip = wui_tk_clip_rect_from_rect2f(sub);
                            }
                            wui_tk_rect2f rect = wui_tk_rect2f_make(8.0f, 6.0f, 76.0f, 56.0f);
                            assert(wui_tk_scene_add_rect(
                                       &s, rect, fills[fi], radii[ri],
                                       border_col, borders[bi], masks[mi]) == WUI_TK_OK);
                            if (ci == 1u) {
                                assert(wui_tk_scene_pop_clip(&s) == WUI_TK_OK);
                            }
                            if (offset.x != 0.0f || offset.y != 0.0f) {
                                assert(wui_tk_scene_pop_xform(&s) == WUI_TK_OK);
                            }

                            memcpy(got, base_got, n * sizeof(uint32_t));
                            memcpy(ref, base_ref[ci], n * sizeof(uint32_t));
                            assert(wui_tk_render_scene_cpu(
                                       &s, NULL, got, w, h, w, clips[ci], clear_col, dpr, 0u) == WUI_TK_OK);
                            ref_paint_solid_rect_full_sdf(
                                ref, w, h, clips[ci], rect, offset, sc_clip,
                                fills[fi], borders[bi] > 0.0f ? border_col : wui_tk_rgba(0, 0, 0, 0),
                                radii[ri], borders[bi], masks[mi], dpr);
                            assert(memcmp(got, ref, n * sizeof(uint32_t)) == 0);
                            wui_tk_scene_destroy(&s);
                        }
                    }
                }
            }
        }
        for (size_t ci = 0u; ci < 3u; ci++) {
            free(base_ref[ci]);
        }
        free(base_got);
        free(got);
        free(ref);
    }

    /* Exercise fractional offsets and sizes, narrow 1D-only bars and pills, asymmetric
     * corners, fractional DPR 1.5, and non-uniform striped backgrounds. */
    static const wui_tk_rect2f extra_rects[4] = {
        { 9.3f, 7.25f, 73.7f, 51.4f },
        { 12.0f, 6.0f, 2.0f, 48.0f },
        { 8.0f, 20.0f, 68.0f, 8.0f },
        { 14.5f, 11.25f, 54.5f, 36.75f },
    };
    static const float extra_radii[3] = { 0.0f, 3.5f, 10.0f };
    static const float extra_borders[2] = { 0.0f, 1.5f };
    static const uint8_t extra_masks[3] = {
        WUI_TK_CORNER_ALL,
        WUI_TK_CORNER_TOP_LEFT,
        WUI_TK_CORNER_TOP_LEFT | WUI_TK_CORNER_BOTTOM_RIGHT,
    };
    static const float extra_dprs[2] = { 1.0f, 1.5f };
    static const wui_tk_color stripe_cols[3] = {
        { 22u, 36u, 54u, 255u },
        { 60u, 32u, 48u, 255u },
        { 28u, 58u, 44u, 255u },
    };

    for (size_t di = 0u; di < 2u; di++) {
        float dpr = extra_dprs[di];
        int32_t w = (int32_t)(96.0f * dpr);
        int32_t h = (int32_t)(72.0f * dpr);
        size_t n = (size_t)w * (size_t)h;
        uint32_t *got = (uint32_t *)malloc(n * sizeof(uint32_t));
        uint32_t *ref = (uint32_t *)malloc(n * sizeof(uint32_t));
        uint32_t *stripe_bg = (uint32_t *)malloc(n * sizeof(uint32_t));
        assert(got && ref && stripe_bg);
        wui_tk_rect2i full_clip = wui_tk_rect2i_make(0, 0, w, h);
        wui_tk_color clear_col = wui_tk_rgba(0x18u, 0x26u, 0x38u, 0xFFu);
        wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 96.0f, 72.0f);
        wui_tk_scene bg_only = {0};
        assert(wui_tk_scene_reset(&bg_only, vp) == WUI_TK_OK);
        for (int st = 0; st < 3; st++) {
            assert(wui_tk_scene_add_rect(
                       &bg_only,
                       wui_tk_rect2f_make((float)(st * 32), 0.0f, 32.0f, 72.0f),
                       stripe_cols[st], 0.0f, wui_tk_rgba(0, 0, 0, 0),
                       0.0f, WUI_TK_CORNER_NONE) == WUI_TK_OK);
        }
        assert(wui_tk_render_scene_cpu(
                   &bg_only, NULL, stripe_bg, w, h, w, full_clip,
                   clear_col, dpr, 0u) == WUI_TK_OK);
        wui_tk_scene_destroy(&bg_only);

        for (size_t xi = 0u; xi < 4u; xi++) {
            for (size_t ri = 0u; ri < 3u; ri++) {
                for (size_t bi = 0u; bi < 2u; bi++) {
                    for (size_t mi = 0u; mi < 3u; mi++) {
                        wui_tk_color fill = (xi & 1u) ? fills[1] : fills[0];
                        wui_tk_vec2f offset = (xi == 3u)
                            ? wui_tk_vec2f_make(2.25f, -1.75f)
                            : wui_tk_vec2f_make(0.0f, 0.0f);
                        wui_tk_clip_rect sc_clip = wui_tk_clip_rect_from_rect2f(vp);
                        bool sub_clip = (mi == 1u);
                        wui_tk_rect2f sub = wui_tk_rect2f_make(11.25f, 8.5f, 64.5f, 44.25f);
                        if (sub_clip) {
                            sc_clip = wui_tk_clip_rect_from_rect2f(sub);
                        }

                        wui_tk_rect2f r = extra_rects[xi];
                        bool inside_clip =
                            (r.x + offset.x >= sc_clip.min_x &&
                             r.y + offset.y >= sc_clip.min_y &&
                             r.x + r.width + offset.x <= sc_clip.max_x &&
                             r.y + r.height + offset.y <= sc_clip.max_y);
                        if (extra_radii[ri] == 0.0f && extra_borders[bi] == 0.0f && inside_clip) {
                            /* Unclipped r == 0, bw == 0 rects take the integer-snapping fast path. */
                            continue;
                        }

                        wui_tk_scene bg_scene = {0};
                        assert(wui_tk_scene_reset(&bg_scene, vp) == WUI_TK_OK);
                        for (int st = 0; st < 3; st++) {
                            assert(wui_tk_scene_add_rect(
                                       &bg_scene,
                                       wui_tk_rect2f_make((float)(st * 32), 0.0f, 32.0f, 72.0f),
                                       stripe_cols[st], 0.0f, wui_tk_rgba(0, 0, 0, 0),
                                       0.0f, WUI_TK_CORNER_NONE) == WUI_TK_OK);
                        }
                        memcpy(ref, stripe_bg, n * sizeof(uint32_t));
                        ref_paint_solid_rect_full_sdf(
                            ref, w, h, full_clip, extra_rects[xi], offset, sc_clip,
                            fill, extra_borders[bi] > 0.0f ? border_col : wui_tk_rgba(0, 0, 0, 0),
                            extra_radii[ri], extra_borders[bi], extra_masks[mi], dpr);

                        if (offset.x != 0.0f || offset.y != 0.0f) {
                            assert(wui_tk_scene_push_xform(
                                       &bg_scene, wui_tk_xform_translate(offset.x, offset.y),
                                       false) == WUI_TK_OK);
                        }
                        if (sub_clip) {
                            assert(wui_tk_scene_push_clip(&bg_scene, sub, true) == WUI_TK_OK);
                        }
                        assert(wui_tk_scene_add_rect(
                                   &bg_scene, extra_rects[xi], fill, extra_radii[ri],
                                   border_col, extra_borders[bi], extra_masks[mi]) == WUI_TK_OK);
                        if (sub_clip) {
                            assert(wui_tk_scene_pop_clip(&bg_scene) == WUI_TK_OK);
                        }
                        if (offset.x != 0.0f || offset.y != 0.0f) {
                            assert(wui_tk_scene_pop_xform(&bg_scene) == WUI_TK_OK);
                        }
                        assert(wui_tk_render_scene_cpu(
                                   &bg_scene, NULL, got, w, h, w, full_clip,
                                   clear_col, dpr, 0u) == WUI_TK_OK);
                        assert(memcmp(got, ref, n * sizeof(uint32_t)) == 0);
                        wui_tk_scene_destroy(&bg_scene);
                    }
                }
            }
        }
        free(stripe_bg);
        free(got);
        free(ref);
    }
}

static int32_t ref_floor_i32(float v) {
    int32_t i = (int32_t)v;
    return v < (float)i ? (i - 1) : i;
}

static uint8_t ref_sample_atlas_cov(
    const wui_tk_glyph_atlas_view *atlas, uint8_t corner_mask, float u, float v) {
    if (!atlas || atlas->width == 0u || atlas->height == 0u) {
        return 0u;
    }
    int32_t ax = ref_floor_i32(u * (float)atlas->width);
    int32_t ay = ref_floor_i32(v * (float)atlas->height);
    if (ax < 0) ax = 0;
    if (ay < 0) ay = 0;
    if (ax >= (int32_t)atlas->width) ax = (int32_t)atlas->width - 1;
    if (ay >= (int32_t)atlas->height) ay = (int32_t)atlas->height - 1;

    if ((corner_mask == 1u || corner_mask == 2u) &&
        atlas->rgba8_pixels.data && atlas->rgba8_pixels.len > 0u) {
        size_t row_bytes = (size_t)atlas->width * 4u;
        size_t stride = atlas->rgba8_stride_bytes >= row_bytes
            ? (size_t)atlas->rgba8_stride_bytes
            : row_bytes;
        size_t off = (size_t)ay * stride + (size_t)ax * 4u;
        if (off + 4u <= atlas->rgba8_pixels.len) {
            if (corner_mask == 2u) {
                const uint8_t *p = atlas->rgba8_pixels.data + off;
                return (uint8_t)(((unsigned)p[0] * 77u + (unsigned)p[1] * 150u +
                                  (unsigned)p[2] * 29u) >> 8);
            }
            return atlas->rgba8_pixels.data[off + 3u];
        }
    }
    if (!atlas->pixels.data || atlas->pixels.len == 0u) {
        return 0u;
    }
    uint32_t bpp = atlas->format == WUI_TK_GLYPH_ATLAS_R8 ? 1u : 4u;
    size_t row_bytes = (size_t)atlas->width * (size_t)bpp;
    size_t stride = atlas->stride_bytes >= row_bytes ? (size_t)atlas->stride_bytes : row_bytes;
    size_t off = (size_t)ay * stride + (size_t)ax * (size_t)bpp;
    if (off + bpp > atlas->pixels.len) {
        return 0u;
    }
    return bpp == 1u ? atlas->pixels.data[off] : atlas->pixels.data[off + 3u];
}

static void ref_paint_glyph_generic(
    uint32_t *px,
    int32_t w,
    int32_t h,
    wui_tk_rect2i paint_clip,
    const wui_tk_glyph_atlas_view *atlas,
    const wui_tk_instance *inst,
    wui_tk_vec2f offset,
    wui_tk_clip_rect scene_clip,
    float dpr) {
    const struct wui_tk_render_kernels *k =
        wui_tk_render_kernels_for(wui_tk_render_isa_resolve(WUI_TK_ISA_AUTO));
    wui_tk_rect2i target = wui_tk_rect2i_intersect(wui_tk_rect2i_make(0, 0, w, h), paint_clip);
    uint8_t corner_mask = wui_tk_unpack_corner_mask(inst->kind_and_corners);
    wui_tk_color fill = inst->fill_to;
    if (fill.a == 0u) {
        return;
    }
    float box_w = inst->width > 0.0f ? inst->width : 0.0f;
    float box_h = inst->height > 0.0f ? inst->height : 0.0f;
    float hx = box_w * 0.5f;
    float hy = box_h * 0.5f;
    float cx = inst->x + hx;
    float cy = inst->y + hy;
    float clip_dpr = dpr > 0.5f ? dpr : 0.5f;
    float fill_a_f = (float)fill.a / 255.0f;
    uint32_t fill_opaque = wui_tk_color_to_argb32(fill) | 0xFF000000u;
    float uv_min_x = wui_tk_from_unorm16(inst->uv_min_x);
    float uv_min_y = wui_tk_from_unorm16(inst->uv_min_y);
    float uv_max_x = wui_tk_from_unorm16(inst->uv_max_x);
    float uv_max_y = wui_tk_from_unorm16(inst->uv_max_y);

    /* Restrict the scan to the glyph quad intersected with scene_clip and target. */
    float bx0 = inst->x + offset.x;
    float by0 = inst->y + offset.y;
    float bx1 = bx0 + box_w;
    float by1 = by0 + box_h;
    if (bx0 < scene_clip.min_x) bx0 = scene_clip.min_x;
    if (by0 < scene_clip.min_y) by0 = scene_clip.min_y;
    if (bx1 > scene_clip.max_x) bx1 = scene_clip.max_x;
    if (by1 > scene_clip.max_y) by1 = scene_clip.max_y;
    int32_t py0 = (int32_t)floorf(by0 * dpr) - 1;
    int32_t py1 = (int32_t)ceilf(by1 * dpr) + 1;
    int32_t px0 = (int32_t)floorf(bx0 * dpr) - 1;
    int32_t px1 = (int32_t)ceilf(bx1 * dpr) + 1;
    if (py0 < target.y) py0 = target.y;
    if (py1 > target.y + target.height) py1 = target.y + target.height;
    if (px0 < target.x) px0 = target.x;
    if (px1 > target.x + target.width) px1 = target.x + target.width;

    for (int32_t py = py0; py < py1; py++) {
        float wy = ((float)py + 0.5f) / dpr;
        if (wy < scene_clip.min_y || wy > scene_clip.max_y) {
            continue;
        }
        float dy0 = wy - scene_clip.min_y;
        float dy1 = scene_clip.max_y - wy;
        float min_cd_y = dy0 < dy1 ? dy0 : dy1;
        float ly = (wy - offset.y) - cy;
        if (ly < -hy || ly > hy) {
            continue;
        }
        uint32_t *row = px + (size_t)py * (size_t)w;
        float ny = box_h > 1e-5f ? ((ly + hy) / box_h) : 0.0f;
        float v = uv_min_y + (uv_max_y - uv_min_y) * ny;
        for (int32_t chunk_x = px0; chunk_x < px1; chunk_x += 256) {
            int32_t chunk_n = px1 - chunk_x;
            if (chunk_n > 256) {
                chunk_n = 256;
            }
            uint8_t cov_row[256];
            bool any_cov = false;
            for (int32_t i = 0; i < chunk_n; i++) {
                int32_t p = chunk_x + i;
                uint8_t cov = 0u;
                float wx = ((float)p + 0.5f) / dpr;
                if (wx >= scene_clip.min_x && wx <= scene_clip.max_x) {
                    float dx0 = wx - scene_clip.min_x;
                    float dx1 = scene_clip.max_x - wx;
                    float min_cd = dx0 < dx1 ? dx0 : dx1;
                    if (min_cd_y < min_cd) min_cd = min_cd_y;
                    float clip_alpha = ref_clampf01(min_cd * clip_dpr + 0.5f);
                    if (clip_alpha > 0.001f) {
                        float lx = (wx - offset.x) - cx;
                        if (lx >= -hx && lx <= hx) {
                            float nx = box_w > 1e-5f ? ((lx + hx) / box_w) : 0.0f;
                            float u = uv_min_x + (uv_max_x - uv_min_x) * nx;
                            uint8_t gcov = ref_sample_atlas_cov(atlas, corner_mask, u, v);
                            cov = ref_quantize_cov_f(
                                fill_a_f * ((float)gcov / 255.0f) * clip_alpha);
                        }
                    }
                }
                cov_row[i] = cov;
                any_cov = any_cov || cov > 0u;
            }
            if (any_cov) {
                k->blend_any(row + chunk_x, cov_row, chunk_n, fill_opaque);
            }
        }
    }
}

/* Verifies that the direct 1:1 glyph fast path and pair-LUT integration match the generic
 * atlas-sampling loop bit-for-bit across R8, RGBA8 alpha, RGBA8 LCD luma, alphas, DPRs,
 * fractional positions, overlapping kerning, uniform and non-uniform backgrounds, and clips. */
static void test_glyph_fast_path_pixel_exact_vs_generic(void) {
    enum { AW = 320, AH = 64 };
    uint8_t *r8_buf = (uint8_t *)calloc((size_t)AW * (size_t)AH, 1u);
    uint8_t *rgba_buf = (uint8_t *)calloc((size_t)AW * (size_t)AH * 4u, 1u);
    assert(r8_buf && rgba_buf);

    for (int32_t y = 0; y < AH; y++) {
        for (int32_t x = 0; x < AW; x++) {
            uint32_t h = (uint32_t)(x * 73 + y * 137 + x * y * 11);
            uint8_t v = ((x + y) % 5 == 0) ? 0u : (uint8_t)(h & 0xFFu);
            r8_buf[(size_t)y * AW + (size_t)x] = v;
            uint8_t *p = rgba_buf + ((size_t)y * AW + (size_t)x) * 4u;
            if ((x % 7) == 0 && (y % 3) == 0) {
                p[0] = 0u; p[1] = 0u; p[2] = 0u; p[3] = 255u;
            } else if ((x % 11) == 0) {
                p[0] = 1u; p[1] = 0u; p[2] = 0u; p[3] = 128u;
            } else if ((x % 13) == 0) {
                p[0] = 255u; p[1] = 255u; p[2] = 255u; p[3] = 0u;
            } else {
                p[0] = (uint8_t)((h * 3u) & 0xFFu);
                p[1] = (uint8_t)((h * 5u + 17u) & 0xFFu);
                p[2] = (uint8_t)((h * 7u + 41u) & 0xFFu);
                p[3] = v;
            }
        }
    }

    wui_tk_glyph_atlas_view atlases[2] = {
        {
            .pixels = { .data = r8_buf, .len = (size_t)AW * (size_t)AH },
            .width = AW,
            .height = AH,
            .stride_bytes = AW,
            .format = WUI_TK_GLYPH_ATLAS_R8,
            .rgba8_pixels = { .data = rgba_buf, .len = (size_t)AW * (size_t)AH * 4u },
            .rgba8_stride_bytes = AW * 4u,
        },
        {
            .pixels = { .data = rgba_buf, .len = (size_t)AW * (size_t)AH * 4u },
            .width = AW,
            .height = AH,
            .stride_bytes = AW * 4u,
            .format = WUI_TK_GLYPH_ATLAS_RGBA8,
        },
    };

    static const struct {
        int atlas_idx;
        uint8_t corner_mask;
    } modes[4] = {
        { 0, 0u },
        { 0, 1u },
        { 0, 2u },
        { 1, 0u },
    };
    static const wui_tk_color colors[3] = {
        { 232u, 238u, 246u, 255u },
        { 245u, 190u, 80u, 180u },
        { 120u, 210u, 255u, 64u },
    };
    static const float dprs[3] = { 1.0f, 1.5f, 2.0f };
    static const float x_pos[4] = { 6.0f, 12.2f, 21.5f, 28.0f };
    static const float y_pos[4] = { 6.0f, 7.25f, 8.5f, 10.0f };

    for (size_t di = 0u; di < 3u; di++) {
        float dpr = dprs[di];
        int32_t w = (int32_t)(96.0f * dpr);
        int32_t h = (int32_t)(48.0f * dpr);
        size_t n = (size_t)w * (size_t)h;
        uint32_t *got = (uint32_t *)malloc(n * sizeof(uint32_t));
        uint32_t *ref = (uint32_t *)malloc(n * sizeof(uint32_t));
        assert(got && ref);

        wui_tk_rect2i pclips[2] = {
            wui_tk_rect2i_make(0, 0, w, h),
            wui_tk_rect2i_make((int32_t)(9.0f * dpr), (int32_t)(8.0f * dpr),
                               (int32_t)(30.0f * dpr), (int32_t)(18.0f * dpr)),
        };
        wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, 96.0f, 48.0f);
        wui_tk_color clear_col = wui_tk_rgba(0x18u, 0x22u, 0x2Eu, 0xFFu);
        uint32_t *bg_cache[2][2];
        uint32_t *sentinel_buf = (uint32_t *)malloc(n * sizeof(uint32_t));
        assert(sentinel_buf != NULL);
        fill_px(sentinel_buf, n, 0xFF554433u);
        for (int nu = 0; nu < 2; nu++) {
            wui_tk_scene bg_s = {0};
            assert(wui_tk_scene_reset(&bg_s, vp) == WUI_TK_OK);
            if (nu) {
                assert(wui_tk_scene_add_rect(
                           &bg_s, wui_tk_rect2f_make(14.0f, 0.0f, 12.0f, 48.0f),
                           wui_tk_rgba(45u, 72u, 110u, 255u), 0.0f,
                           wui_tk_rgba(0, 0, 0, 0), 0.0f,
                           WUI_TK_CORNER_NONE) == WUI_TK_OK);
                assert(wui_tk_scene_add_rect(
                           &bg_s, wui_tk_rect2f_make(26.0f, 0.0f, 14.0f, 48.0f),
                           wui_tk_rgba(84u, 42u, 62u, 255u), 0.0f,
                           wui_tk_rgba(0, 0, 0, 0), 0.0f,
                           WUI_TK_CORNER_NONE) == WUI_TK_OK);
            }
            for (int pc = 0; pc < 2; pc++) {
                bg_cache[nu][pc] = (uint32_t *)malloc(n * sizeof(uint32_t));
                assert(bg_cache[nu][pc] != NULL);
                memcpy(bg_cache[nu][pc], sentinel_buf, n * sizeof(uint32_t));
                assert(wui_tk_render_scene_cpu(
                           &bg_s, NULL, bg_cache[nu][pc], w, h, w,
                           pclips[pc], clear_col, dpr, 0u) == WUI_TK_OK);
            }
            wui_tk_scene_destroy(&bg_s);
        }

        for (size_t mi = 0u; mi < 4u; mi++) {
            const wui_tk_glyph_atlas_view *atlas = &atlases[modes[mi].atlas_idx];
            for (size_t ci = 0u; ci < 3u; ci++) {
                for (int non_uniform = 0; non_uniform < 2; non_uniform++) {
                    for (int clip_case = 0; clip_case < 3; clip_case++) {
                        int pclip_idx = clip_case == 2 ? 1 : 0;
                        wui_tk_rect2i pclip = pclips[pclip_idx];
                        wui_tk_vec2f offset = clip_case == 1
                            ? wui_tk_vec2f_make(1.25f, -0.5f)
                            : wui_tk_vec2f_make(0.0f, 0.0f);
                        wui_tk_clip_rect sc_clip = wui_tk_clip_rect_from_rect2f(vp);
                        wui_tk_rect2f sub = wui_tk_rect2f_make(10.0f, 7.5f, 28.5f, 17.5f);
                        if (clip_case == 1) {
                            sc_clip = wui_tk_clip_rect_from_rect2f(sub);
                        }

                        wui_tk_scene s = {0};
                        assert(wui_tk_scene_reset(&s, vp) == WUI_TK_OK);
                        if (non_uniform) {
                            assert(wui_tk_scene_add_rect(
                                       &s, wui_tk_rect2f_make(14.0f, 0.0f, 12.0f, 48.0f),
                                       wui_tk_rgba(45u, 72u, 110u, 255u), 0.0f,
                                       wui_tk_rgba(0, 0, 0, 0), 0.0f,
                                       WUI_TK_CORNER_NONE) == WUI_TK_OK);
                            assert(wui_tk_scene_add_rect(
                                       &s, wui_tk_rect2f_make(26.0f, 0.0f, 14.0f, 48.0f),
                                       wui_tk_rgba(84u, 42u, 62u, 255u), 0.0f,
                                       wui_tk_rgba(0, 0, 0, 0), 0.0f,
                                       WUI_TK_CORNER_NONE) == WUI_TK_OK);
                        }

                        memcpy(ref, bg_cache[non_uniform][pclip_idx], n * sizeof(uint32_t));
                        memcpy(got, sentinel_buf, n * sizeof(uint32_t));

                        if (offset.x != 0.0f || offset.y != 0.0f) {
                            assert(wui_tk_scene_push_xform(
                                       &s, wui_tk_xform_translate(offset.x, offset.y),
                                       false) == WUI_TK_OK);
                        }
                        if (clip_case == 1) {
                            assert(wui_tk_scene_push_clip(&s, sub, true) == WUI_TK_OK);
                        }

                        /* Emit four glyphs (including overlapping adjacent glyphs) so the
                         * pair LUT warms on the first glyph and hits on subsequent glyphs. */
                        int32_t gw_px = (int32_t)(10.0f * dpr);
                        int32_t gh_px = (int32_t)(14.0f * dpr);
                        for (size_t gi = 0u; gi < 4u; gi++) {
                            int32_t ax = (int32_t)(gi * 18u + 4u);
                            int32_t ay = 4;
                            wui_tk_instance g = {0};
                            g.x = x_pos[gi];
                            g.y = y_pos[gi];
                            g.width = (float)gw_px / dpr;
                            g.height = (float)gh_px / dpr;
                            g.uv_min_x = wui_tk_to_unorm16((float)ax / (float)AW);
                            g.uv_min_y = wui_tk_to_unorm16((float)ay / (float)AH);
                            g.uv_max_x = wui_tk_to_unorm16((float)(ax + gw_px) / (float)AW);
                            g.uv_max_y = wui_tk_to_unorm16((float)(ay + gh_px) / (float)AH);
                            g.fill_from = colors[ci];
                            g.fill_to = colors[ci];
                            g.kind_and_corners = wui_tk_pack_kind_and_corners(
                                WUI_TK_PRIM_GLYPH, modes[mi].corner_mask);
                            assert(wui_tk_scene_add_instance(&s, g) == WUI_TK_OK);
                            ref_paint_glyph_generic(
                                ref, w, h, pclip, atlas, &g, offset, sc_clip, dpr);
                        }

                        if (clip_case == 1) {
                            assert(wui_tk_scene_pop_clip(&s) == WUI_TK_OK);
                        }
                        if (offset.x != 0.0f || offset.y != 0.0f) {
                            assert(wui_tk_scene_pop_xform(&s) == WUI_TK_OK);
                        }

                        assert(wui_tk_render_scene_cpu(
                                   &s, atlas, got, w, h, w, pclip, clear_col, dpr, 0u) == WUI_TK_OK);
                        assert(memcmp(got, ref, n * sizeof(uint32_t)) == 0);
                        wui_tk_scene_destroy(&s);
                    }
                }
            }
        }
        for (int nu = 0; nu < 2; nu++) {
            for (int pc = 0; pc < 2; pc++) {
                free(bg_cache[nu][pc]);
            }
        }
        free(sentinel_buf);
        free(got);
        free(ref);
    }

    /* Wide glyph (> WUI_TK_CPU_CHUNK) on a non-uniform background exercises multi-chunk fallback. */
    {
        enum { WW = 300, WH = 24 };
        uint32_t *got = (uint32_t *)malloc((size_t)WW * WH * sizeof(uint32_t));
        uint32_t *ref = (uint32_t *)malloc((size_t)WW * WH * sizeof(uint32_t));
        assert(got && ref);
        wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, (float)WW, (float)WH);
        wui_tk_rect2i full = wui_tk_rect2i_make(0, 0, WW, WH);
        wui_tk_color clear_col = wui_tk_rgba(0x10u, 0x18u, 0x20u, 0xFFu);

        for (size_t mi = 0u; mi < 4u; mi++) {
            const wui_tk_glyph_atlas_view *atlas = &atlases[modes[mi].atlas_idx];
            wui_tk_scene s = {0};
            assert(wui_tk_scene_reset(&s, vp) == WUI_TK_OK);
            assert(wui_tk_scene_add_rect(
                       &s, wui_tk_rect2f_make(120.0f, 0.0f, 80.0f, (float)WH),
                       wui_tk_rgba(60u, 40u, 90u, 255u), 0.0f,
                       wui_tk_rgba(0, 0, 0, 0), 0.0f, WUI_TK_CORNER_NONE) == WUI_TK_OK);
            assert(wui_tk_render_scene_cpu(
                       &s, atlas, ref, WW, WH, WW, full, clear_col, 1.0f, 0u) == WUI_TK_OK);

            wui_tk_instance g = {0};
            g.x = 6.0f;
            g.y = 4.0f;
            g.width = 280.0f;
            g.height = 16.0f;
            g.uv_min_x = wui_tk_to_unorm16(8.0f / (float)AW);
            g.uv_min_y = wui_tk_to_unorm16(8.0f / (float)AH);
            g.uv_max_x = wui_tk_to_unorm16(288.0f / (float)AW);
            g.uv_max_y = wui_tk_to_unorm16(24.0f / (float)AH);
            g.fill_from = colors[1];
            g.fill_to = colors[1];
            g.kind_and_corners = wui_tk_pack_kind_and_corners(
                WUI_TK_PRIM_GLYPH, modes[mi].corner_mask);
            assert(wui_tk_scene_add_instance(&s, g) == WUI_TK_OK);
            ref_paint_glyph_generic(
                ref, WW, WH, full, atlas, &g, wui_tk_vec2f_make(0.0f, 0.0f),
                wui_tk_clip_rect_from_rect2f(vp), 1.0f);

            assert(wui_tk_render_scene_cpu(
                       &s, atlas, got, WW, WH, WW, full, clear_col, 1.0f, 0u) == WUI_TK_OK);
            assert(memcmp(got, ref, (size_t)WW * WH * sizeof(uint32_t)) == 0);
            wui_tk_scene_destroy(&s);
        }
        free(got);
        free(ref);
    }

    free(r8_buf);
    free(rgba_buf);
}

/* Verifies that wui_tk_render_scene_cpu_rgba8() preserves pixels outside paint_clip
 * for both aligned in-place swizzle and unaligned/non-4-stride fallback paths. */
static void test_render_scene_cpu_rgba8_clipped_and_alignment(void) {
    enum { W = 64, H = 48 };
    wui_tk_scene s = {0};
    wui_tk_rect2f vp = wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H);
    assert(wui_tk_scene_reset(&s, vp) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
               &s, wui_tk_rect2f_make(4.0f, 4.0f, 56.0f, 40.0f),
               wui_tk_rgba(30u, 140u, 220u, 255u), 8.0f,
               wui_tk_rgba(250u, 190u, 40u, 255u), 2.0f, WUI_TK_CORNER_ALL) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect(
               &s, wui_tk_rect2f_make(16.0f, 12.0f, 32.0f, 24.0f),
               wui_tk_rgba(220u, 50u, 90u, 140u), 6.0f,
               wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL) == WUI_TK_OK);

    wui_tk_rect2i clip = wui_tk_rect2i_make(10, 8, 28, 22);
    wui_tk_color clear_col = wui_tk_rgba(0x11u, 0x22u, 0x33u, 0xFFu);

    /* Ground truth from wui_tk_render_scene_cpu converted to RGBA8 bytes. */
    uint32_t argb_ref[W * H];
    fill_px(argb_ref, W * H, 0x00000000u);
    assert(wui_tk_render_scene_cpu(
               &s, NULL, argb_ref, W, H, W, clip, clear_col, 1.0f, 0u) == WUI_TK_OK);

    /* 1. 4-byte-aligned output with 4-byte-multiple stride (zero-malloc in-place swizzle). */
    uint32_t aligned_words[W * H];
    uint8_t *aligned_rgba = (uint8_t *)(void *)aligned_words;
    for (int32_t p = 0; p < W * H; p++) {
        aligned_rgba[p * 4 + 0] = 0xAAu;
        aligned_rgba[p * 4 + 1] = 0xBBu;
        aligned_rgba[p * 4 + 2] = 0xCCu;
        aligned_rgba[p * 4 + 3] = 0xDDu;
    }

    assert(wui_tk_render_scene_cpu_rgba8(
               &s, NULL, aligned_rgba, W, H, W * 4, clip, clear_col, 1.0f, 0u) == WUI_TK_OK);
    for (int32_t y = 0; y < H; y++) {
        for (int32_t x = 0; x < W; x++) {
            bool inside = (x >= clip.x && x < clip.x + clip.width &&
                           y >= clip.y && y < clip.y + clip.height);
            const uint8_t *got = aligned_rgba + ((size_t)y * W + (size_t)x) * 4u;
            if (!inside) {
                assert(got[0] == 0xAAu && got[1] == 0xBBu && got[2] == 0xCCu && got[3] == 0xDDu);
            } else {
                wui_tk_color want = wui_tk_color_from_argb32(argb_ref[y * W + x]);
                assert(got[0] == want.r && got[1] == want.g && got[2] == want.b && got[3] == want.a);
            }
        }
    }

    /* 2. Unaligned output pointer (buf + 1) and non-4-multiple stride (W * 4 + 2) fallback. */
    int32_t odd_stride = W * 4 + 2;
    uint8_t *raw = (uint8_t *)malloc((size_t)odd_stride * (size_t)H + 4u);
    assert(raw != NULL);
    uint8_t *unaligned = raw + 1u;
    for (int32_t y = 0; y < H; y++) {
        uint8_t *row = unaligned + (size_t)y * (size_t)odd_stride;
        for (int32_t x = 0; x < W; x++) {
            row[x * 4 + 0] = 0xAAu;
            row[x * 4 + 1] = 0xBBu;
            row[x * 4 + 2] = 0xCCu;
            row[x * 4 + 3] = 0xDDu;
        }
        row[W * 4 + 0] = 0xEEu;
        row[W * 4 + 1] = 0xFFu;
    }
    assert(wui_tk_render_scene_cpu_rgba8(
               &s, NULL, unaligned, W, H, odd_stride, clip, clear_col, 1.0f, 0u) == WUI_TK_OK);
    for (int32_t y = 0; y < H; y++) {
        const uint8_t *row = unaligned + (size_t)y * (size_t)odd_stride;
        assert(row[W * 4 + 0] == 0xEEu && row[W * 4 + 1] == 0xFFu);
        for (int32_t x = 0; x < W; x++) {
            bool inside = (x >= clip.x && x < clip.x + clip.width &&
                           y >= clip.y && y < clip.y + clip.height);
            const uint8_t *got = row + x * 4;
            if (!inside) {
                assert(got[0] == 0xAAu && got[1] == 0xBBu && got[2] == 0xCCu && got[3] == 0xDDu);
            } else {
                const uint8_t *al = aligned_rgba + ((size_t)y * W + (size_t)x) * 4u;
                assert(memcmp(got, al, 4u) == 0);
            }
        }
    }

    free(raw);
    wui_tk_scene_destroy(&s);
}

/* Exercises px_paint_float_op() across both the <=1024 stack inline_cov path and >1024 heap fallback. */
static void test_px_float_op_wide_span_heap_fallback(void) {
    enum { W = 1200, H = 8 };
    wui_tk_scene s = {0};
    wui_tk_scene_style st = {
        .color = from_argb(0xFF336699u),
        .blend = WUI_TK_BLEND_PREMUL,
    };
    assert(wui_tk_scene_add_rect_f_px(
               &s, wui_tk_rect2f_make(0.0f, 0.0f, 64.0f, 4.0f), &st) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_f_px(
               &s, wui_tk_rect2f_make(0.0f, 4.0f, (float)W, 4.0f), &st) == WUI_TK_OK);

    uint32_t *out = (uint32_t *)malloc((size_t)W * (size_t)H * sizeof(uint32_t));
    assert(out != NULL);
    fill_px(out, (size_t)W * (size_t)H, 0xFF000000u);
    wui_tk_render_scene_cpu_clipped(&s, NULL, NULL, out, W, H, W, wui_tk_rect2i_make(0, 0, W, H));
    assert(out[0 * W + 0] == 0xFF336699u);
    assert(out[0 * W + 63] == 0xFF336699u);
    assert(out[0 * W + 64] == 0xFF000000u);
    assert(out[5 * W + 0] == 0xFF336699u);
    assert(out[5 * W + 1199] == 0xFF336699u);
    free(out);
    wui_tk_scene_destroy(&s);
}

/* Regression tests for rounded-rect overflow clipping, non-finite inputs,
 * strict-aliasing-safe RGBA8 output, owned preferred_device_name, offscreen
 * overflow checks, and renderer-owned images drawn in grid frames. */
static void test_scene_paint_ub_and_renderer_guards(void) {
    enum { W = 32, H = 24 };
    uint32_t out[W * H];
    wui_tk_rect2i clip = wui_tk_rect2i_make(0, 0, W, H);

    /* Huge rounded-rect fill/stroke width must not overflow out_xrgb row bounds. */
    {
        wui_tk_scene s = {0};
        assert(wui_tk_scene_add_rounded_rect_px(
                   &s, wui_tk_rect2i_make(10, 4, INT32_MAX - 10, 12), 6,
                   from_argb(0xFF22AA44u)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rounded_rect_stroke_px(
                   &s, wui_tk_rect2i_make(10, 4, INT32_MAX - 10, 12), 6, 2,
                   from_argb(0xFFEECC11u)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rounded_rect_px(
                   &s, wui_tk_rect2i_make(2, 2, 16, 16), INT32_MAX,
                   from_argb(0xFF334455u)) == WUI_TK_OK);
        assert(wui_tk_scene_add_circle_px(
                   &s, wui_tk_vec2i_make(16, 12), INT32_MAX,
                   from_argb(0x80FFFFFFu), 128u) == WUI_TK_OK);
        assert(wui_tk_scene_add_shadow_px(
                   &s, wui_tk_rect2i_make(4, 4, 16, 12), INT32_MAX, 64,
                   from_argb(0x80000000u)) == WUI_TK_OK);
        wui_tk_scene_style st = { .color = from_argb(0xFFFFFFFFu), .blend = WUI_TK_BLEND_ALPHA };
        assert(wui_tk_scene_add_linear_gradient_px(
                   &s, wui_tk_rect2f_make(0.0f, 0.0f, 16.0f, 16.0f),
                   wui_tk_vec2f_make(NAN, 0.0f), wui_tk_vec2f_make(INFINITY, 16.0f),
                   from_argb(0xFFFF0000u), from_argb(0xFF0000FFu), &st) == WUI_TK_OK);
        assert(wui_tk_scene_add_radial_gradient_px(
                   &s, wui_tk_rect2f_make(0.0f, 0.0f, 16.0f, 16.0f),
                   wui_tk_vec2f_make(8.0f, 8.0f), NAN,
                   from_argb(0xFFFF0000u), from_argb(0xFF0000FFu), &st) == WUI_TK_OK);

        fill_px(out, W * H, 0xFF000000u);
        wui_tk_render_scene_cpu_clipped(&s, NULL, NULL, out, W, H, W, clip);
        wui_tk_scene_destroy(&s);
    }

    /* Non-finite / huge DPR and RGBA8 output into a byte buffer trigger no UB. */
    {
        wui_tk_scene s = {0};
        assert(wui_tk_scene_reset(&s, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect(
                   &s, wui_tk_rect2f_make(2.0f, 2.0f, 12.0f, 12.0f),
                   from_argb(0xFF1166CCu), 3.0f, from_argb(0u), 0.0f,
                   WUI_TK_CORNER_ALL) == WUI_TK_OK);
        const float bad_dprs[] = { NAN, INFINITY, -1.0f, 1e30f };
        for (size_t i = 0; i < sizeof(bad_dprs) / sizeof(bad_dprs[0]); i++) {
            assert(wui_tk_render_scene_cpu(
                       &s, NULL, out, W, H, W, clip, from_argb(0xFF102030u),
                       bad_dprs[i], 0u) == WUI_TK_OK);
        }
        uint8_t rgba[W * H * 4];
        memset(rgba, 0, sizeof(rgba));
        assert(wui_tk_render_scene_cpu_rgba8(
                   &s, NULL, rgba, W, H, W * 4, clip, from_argb(0xFF102030u),
                   1.0f, 0u) == WUI_TK_OK);
        assert(rgba[0] == 0x10u && rgba[1] == 0x20u && rgba[2] == 0x30u && rgba[3] == 0xFFu);
        wui_tk_scene_destroy(&s);
    }

    /* Owned preferred_device_name copy, offscreen overflow check, and GPU-handle
     * CPU image drawing inside wui_tk_renderer_draw_grid(). */
    {
        char dev_name[32];
        strcpy(dev_name, "stack-device");
        wui_tk_renderer_desc rdesc = {0};
        rdesc.fonts = g_test_fonts;
        rdesc.disable_gpu = true;
        rdesc.cpu_threads = WUI_TK_RENDER_NONE;
        rdesc.gpu.preferred_device_name = wui_tk_cstr(dev_name);
        wui_tk_renderer *r = wui_tk_renderer_create(&rdesc);
        assert(r != NULL);
        memset(dev_name, 'Z', sizeof(dev_name) - 1u);

        /* Offscreen overflow check rejects width * height * 4 overflow cleanly. */
        wui_tk_scene empty = {0};
        assert(wui_tk_scene_reset(&empty, wui_tk_rect2f_make(0.0f, 0.0f, 8.0f, 8.0f)) == WUI_TK_OK);
        uint8_t dummy[16];
        assert(wui_tk_renderer_render_offscreen(
                   r, &empty, UINT32_MAX, 2u, 1.0f, from_argb(0xFF000000u),
                   0u, dummy, sizeof(dummy)) == WUI_TK_ERR_OVERFLOW);
        wui_tk_scene_destroy(&empty);

        /* Renderer-created image drawn through wui_tk_renderer_draw_grid() CPU path. */
        uint8_t img_rgba[4 * 4 * 4];
        for (size_t p = 0; p < 16u; p++) {
            img_rgba[p * 4 + 0] = 0x10u;
            img_rgba[p * 4 + 1] = 0xC0u;
            img_rgba[p * 4 + 2] = 0x40u;
            img_rgba[p * 4 + 3] = 0xFFu;
        }
        wui_tk_image_desc idesc = {
            .width = 4u,
            .height = 4u,
            .format = WUI_TK_IMAGE_FORMAT_RGBA8,
            .pixels = { .data = img_rgba, .len = sizeof(img_rgba) },
        };
        wui_tk_image_handle handle = wui_tk_renderer_create_image(r, &idesc);
        assert(handle.index != 0u);

        wui_tk_font_instance *fi = default_fi();
        const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
        struct test_grid gd;
        test_grid_init(&gd, 2, 4, 0xFFE8EEF5u, 0xFF101820u);
        int gw = gd.cols * m->cell_w;
        int gh = gd.rows * m->cell_h;
        const wui_tk_grid_view view = make_grid_view(
            &gd, &test_ops, gd.cols, gd.rows, m->cell_w, m->cell_h,
            gd.default_fg, gd.default_bg, gd.cursor_color);
        struct grid_fb gfb;
        grid_fb_init(&gfb, gw, gh);
        wui_tk_scene ui = {0};
        assert(wui_tk_scene_add_image_px(
                   &ui, wui_tk_rect2i_make(2, 2, 4, 4), handle,
                   wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f),
                   wui_tk_rgba(255u, 255u, 255u, 255u), 0, false) == WUI_TK_OK);
        const wui_tk_grid_frame frame = {
            .grid = &view,
            .ui = &ui,
            .ui_font = {0},
            .base = 0xFF000000u,
            .repaint = true,
            .cpu_only = true,
        };
        (void)wui_tk_renderer_draw_grid(r, &gfb.fb, &frame);
        assert(gfb.fb.pixels[3 * gw + 3] == 0xFF10C040u);

        wui_tk_renderer_retire_image(r, handle);
        wui_tk_scene_destroy(&ui);
        grid_fb_destroy(&gfb);
        wui_tk_renderer_drop_gpu(r);
        wui_tk_renderer_destroy(r);
    }
}

/* A snapped rectangle that lies outside the repaint clip must not leave an antialiased edge in
 * it, because a full repaint draws the same rectangle without one. */
static void test_snapped_rect_outside_clip_paints_nothing(void) {
    enum { W = 16, H = 8 };
    wui_tk_scene s = {0};
    for (int axis = 0; axis < 2; axis++) {
        wui_tk_rect2f rect = axis == 0 ? wui_tk_rect2f_make(8.3f, 1.0f, 4.0f, 4.0f)
                                       : wui_tk_rect2f_make(1.0f, 4.3f, 4.0f, 3.0f);
        assert(wui_tk_scene_reset(&s, wui_tk_rect2f_make(0.0f, 0.0f, W, H)) == WUI_TK_OK);
        assert(wui_tk_scene_add_rect(&s, rect, wui_tk_rgb(255, 255, 255), 0.0f,
                                     (wui_tk_color){0}, 0.0f, 0u) == WUI_TK_OK);
        wui_tk_rect2i below = axis == 0 ? wui_tk_rect2i_make(0, 0, 8, H) : wui_tk_rect2i_make(0, 0, W, 4);
        wui_tk_rect2i above = axis == 0 ? wui_tk_rect2i_make(12, 0, 4, H) : wui_tk_rect2i_make(0, 7, W, 1);
        uint32_t full[W * H];
        uint32_t part[W * H];
        const wui_tk_color black = wui_tk_rgb(0, 0, 0);
        const wui_tk_rect2i parts[] = { below, above };
        assert(wui_tk_render_scene_cpu(&s, NULL, full, W, H, W, (wui_tk_rect2i){0}, black, 1.0f, 0u) ==
               WUI_TK_OK);
        assert(full[(axis == 0 ? 2 : 5) * W + (axis == 0 ? 9 : 2)] == 0xFFFFFFFFu);
        fill_px(part, W * H, 0u);
        for (int i = 0; i < 2; i++) {
            assert(wui_tk_render_scene_cpu(&s, NULL, part, W, H, W, parts[i], black, 1.0f, 0u) == WUI_TK_OK);
        }
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                wui_tk_vec2i p = wui_tk_vec2i_make(x, y);
                if (wui_tk_rect2i_contains(below, p) || wui_tk_rect2i_contains(above, p)) {
                    assert(part[y * W + x] == full[y * W + x]);
                }
            }
        }
    }
    wui_tk_scene_destroy(&s);
}

int main(void) {
    wui_tk_srgb_build_luts();
    assert(wui_tk_font_new_session(&g_test_fonts) == WUI_TK_OK);
    assert(wui_tk_cell_font_init(g_test_fonts));
    bool fc_pinned = wui_tk_test_fc_pin(g_test_fonts);
    assert(wui_tk_font_instance_default(g_test_fonts) != NULL);
    test_render_session();
    test_blend_modes_and_blend_rect();
    test_blend_span_backgrounds();
    test_wavy_underline_pixels();
    test_rounded_pixel_coverage();
    test_image_shapes_text_and_gradients();
    test_solid_rect_9patch_pixel_exact_vs_full_sdf();
    test_glyph_fast_path_pixel_exact_vs_generic();
    test_render_scene_cpu_rgba8_clipped_and_alignment();
    test_px_float_op_wide_span_heap_fallback();
    test_row_clip_equivalence();
    test_grapheme_rendering();
    test_configured_size_metrics_and_paint();
    test_draw_grid_cpu_and_cold_warm_raster();
    test_ink_overlap();
    test_clipped_backgrounds();
    test_overlay_only_color_change();
    test_zero_row_keys_repaint();
    test_row_buffer_failure_repaints();
    test_zero_reach_clip_and_bounded_reads();
    test_plan_shift_fast_paths();
    test_grapheme_cache_epoch_zero();
    test_scene_paint_ub_and_renderer_guards();
    test_snapped_rect_outside_clip_paints_nothing();
    wui_tk_test_fc_unpin(g_test_fonts, fc_pinned);
    wui_tk_font_done_session(g_test_fonts);
    g_test_fonts = NULL;
    puts("PASS: scene pixel painter and cell-grid CPU draw");
    return 0;
}
