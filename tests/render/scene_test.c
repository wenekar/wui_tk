#include "render/cpu/cell_cache.h"
#include "render/cpu/decor.h"
#include "render/cpu/raster.h"
#include "wui_tk/font.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static wui_tk_color from_argb(uint32_t v) {
    return wui_tk_rgba((uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, (uint8_t)(v >> 24));
}

static void fill_px(uint32_t *px, int n, uint32_t v) {
    for (int i = 0; i < n; i++) {
        px[i] = v;
    }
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
    wui_tk_font_instance *fi = wui_tk_font_instance_default();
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
        wui_tk_render_scene_cpu_clipped(&s, fi, NULL, out, W, H, W, wui_tk_rect2i_make(0, 0, W, H));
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
                &s, fi, NULL, out, W, H, W, wui_tk_rect2i_make(0, 0, W, H));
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
    wui_tk_font_instance *fi = wui_tk_font_instance_default();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);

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
               &s, wui_tk_rect2i_make(0, 12, 24, m->cell_h),
               (wui_tk_grid_text_style){ .advance = m->cell_w, .cell_h = m->cell_h },
               wui_tk_rgb(255, 255, 255), wui_tk_cstr("Hi")) == WUI_TK_OK);

    uint32_t out[40 * 40];
    fill_px(out, 40 * 40, 0xFF000000u);
    wui_tk_render_scene_cpu_clipped(&s, fi, NULL, out, 40, 40, 40, wui_tk_rect2i_make(0, 0, 40, 40));
    assert(out[0 * 40 + 0] == 0xFF000000u);
    assert(out[1 * 40 + 1] == 0xFFA0B0C0u);
    assert((out[6 * 40 + 18] & 0x00FF00u) > 0u);
    bool text_ink = false;
    for (int y = 12; y < 12 + m->cell_h && y < 40; y++) {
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
    wui_tk_render_scene_cpu_clipped(&s, fi, NULL, gpx, 4, 4, 4, wui_tk_rect2i_make(0, 0, 4, 4));
    assert(gpx[0] == 0xFFDF0020u);
    assert(gpx[3] == 0xFF2000DFu);
    wui_tk_scene_destroy(&s);

    s = (wui_tk_scene){0};
    assert(wui_tk_scene_add_radial_gradient_px(
               &s, wui_tk_rect2f_make(0.0f, 0.0f, 4.0f, 4.0f),
               wui_tk_vec2f_make(0.5f, 0.5f), 0.25f,
               from_argb(0xFFFF0000u), from_argb(0xFF0000FFu), NULL) == WUI_TK_OK);
    fill_px(gpx, 16, 0u);
    wui_tk_render_scene_cpu_clipped(&s, fi, NULL, gpx, 4, 4, 4, wui_tk_rect2i_make(0, 0, 4, 4));
    assert(gpx[0] == 0xFFFF0000u);
    for (int i = 1; i < 16; i++) {
        assert(gpx[i] == 0xFF0000FFu);
    }
    wui_tk_scene_destroy(&s);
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

struct test_grid_data {
    int rows;
    int cols;
    uint32_t bg;
    uint32_t fg;
    int cursor_row;
    int cursor_col;
    uint64_t row_gen;
};

static uint64_t test_row_key(const void *source, int32_t row) {
    const struct test_grid_data *g = (const struct test_grid_data *)source;
    return ((uint64_t)g->row_gen << 16) ^ (uint64_t)(uint32_t)row;
}

static void test_walk_row(wui_tk_font_instance *font, const void *source, int32_t row,
                          int32_t c0, int32_t c1, uint32_t flags,
                          const wui_tk_grid_walk_sink *sink) {
    const struct test_grid_data *g = (const struct test_grid_data *)source;
    (void)flags;
    if (row < 0 || row >= g->rows) {
        return;
    }
    const char text[] = "Hi!";
    for (int32_t col = c0; col < c1 && col < g->cols; col++) {
        if (col < 3) {
            uint32_t cp = (uint32_t)(unsigned char)text[col];
            uint16_t cflags = 0u;
            if (row == g->cursor_row && col == g->cursor_col) {
                cflags |= WUI_TK_CELL_CURSOR_BAR;
            }
            if (row == 1) {
                cflags |= (uint16_t)(WUI_TK_UNDERLINE_CURLY << WUI_TK_CELL_UNDERLINE_SHIFT);
            }
            wui_tk_grid_cell c = {
                .fg = g->fg,
                .bg = g->bg,
                .text = cp,
                .flags = cflags,
            };
            wui_tk_grid_glyph_ref gref = {
                .id = wui_tk_grid_glyph_id_unshaped(cp, 0u, 0u),
                .font_ = font,
                .text_ = cp,
            };
            sink->cell(sink->ctx, col, &c, &gref);
        } else if (sink->run) {
            sink->run(sink->ctx, col, c1, g->bg);
            break;
        } else {
            wui_tk_grid_cell blank = {
                .fg = g->fg,
                .bg = g->bg,
                .text = ' ',
                .flags = WUI_TK_CELL_BLANK,
            };
            wui_tk_grid_glyph_ref bref = {
                .id = WUI_TK_GLYPH_ID_BLANK,
                .blank_ = true,
            };
            sink->cell(sink->ctx, col, &blank, &bref);
        }
    }
}

static void test_draw_grid_cpu_and_cold_warm_raster(void) {
    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = true,
        .cpu_threads = 2,
    });
    assert(r != NULL);
    wui_tk_font_instance *fi = wui_tk_font_instance_default();
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);

    struct test_grid_data gd = {
        .rows = 4,
        .cols = 10,
        .bg = 0xFF101820u,
        .fg = 0xFFE8EEF5u,
        .cursor_row = 0,
        .cursor_col = 1,
        .row_gen = 1u,
    };
    const wui_tk_grid_ops ops = {
        .row_key = test_row_key,
        .walk = test_walk_row,
    };
    int cw = m->cell_w;
    int ch = m->cell_h;
    int w = gd.cols * cw + 8;
    int h = gd.rows * ch + 6;
    wui_tk_grid_view view = {
        .font = fi,
        .source = &gd,
        .ops = &ops,
        .rect = wui_tk_rect2i_make(0, 0, gd.cols * cw, gd.rows * ch),
        .cells = { gd.cols, gd.rows },
        .default_fg = gd.fg,
        .default_bg = gd.bg,
        .cursor_color = 0xFFFF8800u,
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

    wui_tk_grid_frame frame = {
        .grid = &view,
        .ui = &ui,
        .ui_font = fi,
        .base = 0xFF080C10u,
        .repaint = true,
        .cpu_only = true,
    };
    wui_tk_grid_result res = wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(!res.presented);
    assert(!wui_tk_damage_is_empty(&res.damage));
    assert(fb.pixels[2 * w + (w - 14)] == 0xFF00AAFFu);
    assert(fb.pixels[3 * w + cw * 5] == gd.bg);

    gd.cursor_col = 2;
    gd.row_gen = 2u;
    fb.fresh = false;
    frame.repaint = false;
    wui_tk_grid_result res2 = wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(!wui_tk_damage_is_empty(&res2.damage));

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
        cc, wui_tk_vec2i_make(cw, ch), wui_tk_font_instance_version(fi),
        gd.fg, gd.bg, gd.cols, &rw.cache, 1);
    struct wui_tk_raster_frame rf_cold = {
        .font = fi,
        .grid = &view,
        .decor = ds,
        .cache = cls,
        .font_version = wui_tk_font_instance_version(fi),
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
    fn(&rf_cold, &rw, &job);
    wui_tk_cell_cache_publish(cc, cls, &rw.cache, 1);

    /* Second and third passes warm and resolve cached cell tiles identically. */
    for (int pass = 0; pass < 2; pass++) {
        memset(warm, 0, (size_t)w * (size_t)ch * sizeof(uint32_t));
        cls = wui_tk_cell_cache_begin(
            cc, wui_tk_vec2i_make(cw, ch), wui_tk_font_instance_version(fi),
            gd.fg, gd.bg, gd.cols, &rw.cache, 1);
        struct wui_tk_raster_frame rf_warm = rf_cold;
        rf_warm.cache = cls;
        rf_warm.origin = warm;
        fn(&rf_warm, &rw, &job);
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

int main(void) {
    wui_tk_srgb_build_luts();
    assert(wui_tk_cell_font_init());
    assert(wui_tk_font_instance_default() != NULL);
    test_blend_modes_and_blend_rect();
    test_image_shapes_text_and_gradients();
    test_draw_grid_cpu_and_cold_warm_raster();
    wui_tk_cell_font_shutdown();
    puts("PASS: scene pixel painter and cell-grid CPU draw");
    return 0;
}
