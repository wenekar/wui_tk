/* Unit tests for embedded WUI_TK_OP_GRID_SLOT rendering across CPU and Vulkan backends. */

#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "font/internal/cell_resolver.h"
#include "render/gpu/grid_build.h"
#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP 77

#define MAX_ROWS 32
#define MAX_COLS 48

struct test_grid {
    char text[MAX_ROWS][MAX_COLS + 1];
    uint64_t keys[MAX_ROWS];
    uint32_t fg;
    uint32_t bg;
    int32_t rows;
    int32_t cols;
    int32_t read_calls;
    uint32_t row_reads[MAX_ROWS];
};

static void test_grid_init(
    struct test_grid *g, int32_t cols, int32_t rows, uint32_t fg, uint32_t bg, char tag) {
    memset(g, 0, sizeof(*g));
    g->cols = cols;
    g->rows = rows;
    g->fg = fg;
    g->bg = bg;
    for (int32_t r = 0; r < rows; r++) {
        for (int32_t c = 0; c < cols; c++) {
            g->text[r][c] = (c % 2 == 0) ? (char)('A' + ((r + tag) % 26)) : 'M';
        }
        g->text[r][cols] = '\0';
        g->keys[r] = (uint64_t)(r + 1) | ((uint64_t)(uint8_t)tag << 32) | (UINT64_C(1) << 40);
    }
}

static void test_grid_scroll_up_1(struct test_grid *g, uint64_t new_seq) {
    for (int32_t r = 0; r + 1 < g->rows; r++) {
        memcpy(g->text[r], g->text[r + 1], (size_t)g->cols + 1u);
        g->keys[r] = g->keys[r + 1];
    }
    int32_t last = g->rows - 1;
    for (int32_t c = 0; c < g->cols; c++) {
        g->text[last][c] = (c % 3 == 0) ? 'Z' : '#';
    }
    g->text[last][g->cols] = '\0';
    g->keys[last] = UINT64_C(0x900000) + new_seq;
}

static void test_grid_set_row(struct test_grid *g, int32_t row, char fill, uint64_t key) {
    for (int32_t c = 0; c < g->cols; c++) {
        g->text[row][c] = fill;
    }
    g->text[row][g->cols] = '\0';
    g->keys[row] = key;
}

static void test_grid_reset_counts(struct test_grid *g) {
    g->read_calls = 0;
    memset(g->row_reads, 0, sizeof(g->row_reads));
}

static void test_read_row(
    const void *source, wui_tk_font_session *fonts,
    int32_t row, int32_t c0, int32_t c1, wui_tk_grid_cell *out_cells) {
    (void)fonts;
    struct test_grid *g = (struct test_grid *)(void *)source;
    g->read_calls++;
    if (row >= 0 && row < MAX_ROWS) {
        g->row_reads[row]++;
    }
    for (int32_t c = c0; c < c1; c++) {
        char ch = (row >= 0 && row < g->rows && c >= 0 && c < g->cols) ? g->text[row][c] : ' ';
        out_cells[c - c0] = (wui_tk_grid_cell){
            .fg = g->fg,
            .bg = g->bg,
            .text = (uint32_t)(uint8_t)ch,
            .flags = (ch == ' ') ? WUI_TK_CELL_BLANK : 0u,
        };
    }
}

static uint64_t test_row_key(const void *source, int32_t row) {
    const struct test_grid *g = (const struct test_grid *)source;
    if (row < 0 || row >= g->rows) {
        return 0u;
    }
    return g->keys[row];
}

static const wui_tk_grid_ops TEST_OPS = {
    .read_row = test_read_row,
    .line_size = NULL,
    .row_key = test_row_key,
};

static uint32_t px_at(const uint32_t *buf, int32_t stride, int32_t x, int32_t y) {
    return buf[(size_t)y * (size_t)stride + (size_t)x];
}

static bool rect_has_not_color(
    const uint32_t *buf, int32_t stride, wui_tk_rect2i r, uint32_t bg) {
    for (int32_t y = r.y; y < r.y + r.height; y++) {
        for (int32_t x = r.x; x < r.x + r.width; x++) {
            if (px_at(buf, stride, x, y) != bg) {
                return true;
            }
        }
    }
    return false;
}

static void assert_rect_eq(
    const uint32_t *buf, int32_t stride, wui_tk_rect2i r, uint32_t expected) {
    for (int32_t y = r.y; y < r.y + r.height; y++) {
        for (int32_t x = r.x; x < r.x + r.width; x++) {
            uint32_t got = px_at(buf, stride, x, y);
            if (got != expected) {
                fprintf(stderr, "assert_rect_eq mismatch at (%d,%d) rect=(%d,%d %dx%d): got 0x%08x expected 0x%08x\n",
                        x, y, r.x, r.y, r.width, r.height, got, expected);
                assert(false);
            }
        }
    }
}

static void assert_buf_eq(
    const uint32_t *a, const uint32_t *b, int32_t w, int32_t h) {
    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            if (px_at(a, w, x, y) != px_at(b, w, x, y)) {
                fprintf(stderr, "pixel mismatch at (%d,%d): got 0x%08x expected 0x%08x\n",
                        x, y, px_at(a, w, x, y), px_at(b, w, x, y));
                assert(false);
            }
        }
    }
}

static wui_tk_grid_view make_view(struct test_grid *g, wui_tk_rect2i rect) {
    return (wui_tk_grid_view){
        .ops = &TEST_OPS,
        .source = g,
        .rect = rect,
        .cells = wui_tk_vec2i_make(g->cols, g->rows),
        .palette_gen = 1u,
        .default_fg = g->fg,
        .default_bg = g->bg,
        .cursor_color = 0xFFFFFFFFu,
        .selection_fg = g->bg,
        .selection_bg = g->fg,
    };
}

static void test_zorder_and_clip(
    wui_tk_renderer *r, wui_tk_font_session *fonts, int32_t cw, int32_t ch) {
    const int32_t W = 400;
    const int32_t H = 260;
    const uint32_t BASE = 0xFF000000u;
    const uint32_t BG = 0xFF203040u;
    const uint32_t GRID_BG = 0xFF101820u;
    const uint32_t GRID_FG = 0xFFF0F4F8u;
    const uint32_t OVERLAY = 0xFFFF4455u;

    uint32_t *px = (uint32_t *)calloc((size_t)W * (size_t)H, sizeof(uint32_t));
    assert(px);
    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = {
        .pixels = px,
        .history = &hist,
        .size = wui_tk_vec2i_make(W, H),
    };

    struct test_grid g;
    test_grid_init(&g, 20, 8, GRID_FG, GRID_BG, 0);
    wui_tk_rect2i slot_rect = wui_tk_rect2i_make(40, 40, 20 * cw, 8 * ch);
    wui_tk_rect2i overlay_rect = wui_tk_rect2i_make(60, 40 + ch, 5 * cw, ch);

    /* Background behind grid, overlay above grid, out-of-range slot and empty slot ignored. */
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, wui_tk_rect2i_make(0, 0, W, H), wui_tk_color_from_argb32(BG)) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&scene, slot_rect, 0u) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&scene, wui_tk_rect2i_make(0, 0, 0, 0), 0u) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&scene, wui_tk_rect2i_make(200, 10, 40, 40), 99u) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, overlay_rect, wui_tk_color_from_argb32(OVERLAY)) == WUI_TK_OK);

    wui_tk_grid_view gv = make_view(&g, slot_rect);
    wui_tk_grid_frame frame = {
        .ui = &scene,
        .base = BASE,
        .repaint = true,
        .cpu_only = true,
        .grid_slots = &gv,
        .grid_slot_count = 1u,
    };
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);

    assert_rect_eq(px, W, wui_tk_rect2i_make(0, 0, 38, H), BG);
    assert_rect_eq(px, W, overlay_rect, OVERLAY);
    assert(rect_has_not_color(px, W, wui_tk_rect2i_make(slot_rect.x, slot_rect.y, 4 * cw, ch), GRID_BG));
    assert_rect_eq(px, W, wui_tk_rect2i_make(200, 10, 30, 30), BG);

    /* Ancestor clip scope + negative-origin pixel scroll keeps outside pixels untouched. */
    wui_tk_rect2i clip = wui_tk_rect2i_make(40 + cw / 2, 40 + ch / 2, 10 * cw, 4 * ch);
    wui_tk_rect2i scrolled_grid = wui_tk_rect2i_make(40, 40 - ch / 2, 20 * cw, 8 * ch);
    wui_tk_scene clipped = {0};
    assert(wui_tk_scene_reset(&clipped, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&clipped, wui_tk_rect2i_make(0, 0, W, H), wui_tk_color_from_argb32(BG)) == WUI_TK_OK);
    enum { DEPTH = 41 };
    for (int i = 0; i < DEPTH; i++) {
        wui_tk_rect2i q = i == DEPTH - 1 ? clip : wui_tk_rect2i_make(0, 0, W, H);
        assert(wui_tk_scene_push_clip_px(&clipped, q) == WUI_TK_OK);
    }
    assert(wui_tk_scene_add_grid_slot_px(&clipped, scrolled_grid, 0u) == WUI_TK_OK);
    for (int i = 0; i < DEPTH; i++) {
        assert(wui_tk_scene_pop_clip_px(&clipped) == WUI_TK_OK);
    }

    gv = make_view(&g, scrolled_grid);
    frame.ui = &clipped;
    frame.grid_slots = &gv;
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert_rect_eq(px, W, wui_tk_rect2i_make(0, 0, W, clip.y), BG);
    assert_rect_eq(px, W, wui_tk_rect2i_make(0, clip.y + clip.height, W, H - (clip.y + clip.height)), BG);
    assert_rect_eq(px, W, wui_tk_rect2i_make(0, 0, clip.x, H), BG);
    assert_rect_eq(px, W, wui_tk_rect2i_make(clip.x + clip.width, 0, W - (clip.x + clip.width), H), BG);
    assert(rect_has_not_color(px, W, clip, GRID_BG));

    /* A row-only update must still obey the innermost clip. */
    const wui_tk_damage empty = {0};
    frame.ui_damage = &empty;
    frame.repaint = false;
    test_grid_set_row(&g, 2, ' ', 552u);
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
    int32_t y = scrolled_grid.y + 2 * ch;
    assert_rect_eq(px, W, wui_tk_rect2i_make(clip.x, y, clip.width, ch), GRID_BG);
    assert_rect_eq(px, W, wui_tk_rect2i_make(0, y, clip.x, ch), BG);
    int32_t end = clip.x + clip.width;
    assert_rect_eq(px, W, wui_tk_rect2i_make(end, y, W - end, ch), BG);
    frame.repaint = true;
    frame.ui_damage = NULL;

    /* Rounded clip preserves outer corner pixels behind the grid. */
    wui_tk_rect2i rbox = wui_tk_rect2i_make(40, 40, 14 * cw, 6 * ch);
    wui_tk_scene rscene = {0};
    assert(wui_tk_scene_reset(&rscene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&rscene, wui_tk_rect2i_make(0, 0, W, H), wui_tk_color_from_argb32(BG)) == WUI_TK_OK);
    assert(wui_tk_scene_push_rounded_clip_px(&rscene, rbox, 16) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&rscene, rbox, 0u) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&rscene) == WUI_TK_OK);

    gv = make_view(&g, rbox);
    frame.ui = &rscene;
    frame.grid_slots = &gv;
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(px_at(px, W, rbox.x, rbox.y) == BG);
    assert(px_at(px, W, rbox.x + rbox.width - 1, rbox.y) == BG);
    assert(rect_has_not_color(px, W, wui_tk_rect2i_make(rbox.x + 20, rbox.y + 20, 4 * cw, ch), GRID_BG));

    (void)fonts;
    wui_tk_scene_destroy(&rscene);
    wui_tk_scene_destroy(&clipped);
    wui_tk_scene_destroy(&scene);
    wui_tk_framebuffer_history_release(&hist);
    free(px);
}

static void test_two_independent_slots_and_overlay_scroll(
    wui_tk_renderer *r, int32_t cw, int32_t ch) {
    const int32_t COLS = 16;
    const int32_t ROWS = 10;
    const int32_t GW = COLS * cw;
    const int32_t GH = ROWS * ch;
    const int32_t W = 2 * GW + 64;
    const int32_t H = GH + 48;
    const uint32_t BG = 0xFF1E222Au;
    const uint32_t SPLIT = 0xFF00CC66u;
    const uint32_t OVERLAY = 0xFFEE5544u;

    uint32_t *px = (uint32_t *)calloc((size_t)W * (size_t)H, sizeof(uint32_t));
    uint32_t *ref = (uint32_t *)calloc((size_t)W * (size_t)H, sizeof(uint32_t));
    assert(px && ref);
    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer_history ref_hist = {0};
    wui_tk_framebuffer fb = { .pixels = px, .history = &hist, .size = wui_tk_vec2i_make(W, H) };
    wui_tk_framebuffer ref_fb = { .pixels = ref, .history = &ref_hist, .size = wui_tk_vec2i_make(W, H) };

    struct test_grid g0, g1;
    test_grid_init(&g0, COLS, ROWS, 0xFFEAEFF5u, 0xFF10141Au, 0);
    test_grid_init(&g1, COLS, ROWS, 0xFFF5E6C8u, 0xFF1A1410u, 7);

    wui_tk_rect2i r0 = wui_tk_rect2i_make(20, 24, GW, GH);
    wui_tk_rect2i split = wui_tk_rect2i_make(20 + GW + 2, 24, 4, GH);
    wui_tk_rect2i r1 = wui_tk_rect2i_make(20 + GW + 8, 24, GW, GH);
    wui_tk_rect2i pill = wui_tk_rect2i_make(r0.x + 2 * cw, r0.y + 2 * ch, 6 * cw, ch);

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, wui_tk_rect2i_make(0, 0, W, H), wui_tk_color_from_argb32(BG)) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&scene, r0, 0u) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, pill, wui_tk_color_from_argb32(OVERLAY)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, split, wui_tk_color_from_argb32(SPLIT)) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&scene, r1, 1u) == WUI_TK_OK);

    wui_tk_grid_view views[2] = { make_view(&g0, r0), make_view(&g1, r1) };
    wui_tk_damage empty = {0};
    wui_tk_grid_frame frame = {
        .ui = &scene,
        .ui_damage = &empty,
        .base = BG,
        .repaint = true,
        .cpu_only = true,
        .grid_slots = views,
        .grid_slot_count = 2u,
    };
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert_rect_eq(px, W, split, SPLIT);
    assert_rect_eq(px, W, pill, OVERLAY);

    /* Scroll slot 0 only; slot 1 must not be re-read, and pill must not smear into row 1. */
    frame.repaint = false;
    test_grid_scroll_up_1(&g0, 1u);
    test_grid_reset_counts(&g0);
    test_grid_reset_counts(&g1);
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(g1.read_calls == 0);
    assert(g0.row_reads[0] == 0u);
    assert(g0.row_reads[ROWS - 1] > 0u);
    assert_rect_eq(px, W, pill, OVERLAY);

    wui_tk_grid_frame ref_frame = frame;
    ref_frame.repaint = true;
    (void)wui_tk_renderer_draw_grid(r, &ref_fb, &ref_frame);
    assert_buf_eq(px, ref, W, H);

    /* Update one row in slot 1 only; slot 0 must not be re-read. */
    test_grid_set_row(&g1, 4, 'Q', UINT64_C(0x555555));
    test_grid_reset_counts(&g0);
    test_grid_reset_counts(&g1);
    (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
    assert(g0.read_calls == 0);
    assert(g1.row_reads[4] > 0u);
    assert(g1.row_reads[0] == 0u);
    (void)wui_tk_renderer_draw_grid(r, &ref_fb, &ref_frame);
    assert_buf_eq(px, ref, W, H);

    /* Classic single-grid path still works with grid_slot_count == 0. */
    wui_tk_grid_view single = make_view(&g0, wui_tk_rect2i_make(0, 0, GW, GH));
    wui_tk_grid_frame sframe = {
        .grid = &single,
        .base = BG,
        .repaint = true,
        .cpu_only = true,
    };
    (void)wui_tk_renderer_draw_grid(r, &fb, &sframe);
    assert(rect_has_not_color(px, W, wui_tk_rect2i_make(0, 0, GW, GH), g0.bg));

    wui_tk_scene_destroy(&scene);
    wui_tk_framebuffer_history_release(&ref_hist);
    wui_tk_framebuffer_history_release(&hist);
    free(ref);
    free(px);
}

/* Only the center cell is visible after the first frame. Ink from either neighbor can
 * cross the clip edge even when the center cell is blank and the previous row had no ink. */
static void test_clipped_slot_spill(wui_tk_renderer *r, int32_t cw, int32_t ch) {
    const int32_t w = 3 * cw;
    size_t n = (size_t)w * (size_t)ch;
    uint32_t *px = (uint32_t *)calloc(n, sizeof(*px));
    uint32_t *ref = (uint32_t *)calloc(n, sizeof(*ref));
    assert(px && ref);
    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = { .pixels = px, .history = &hist, .size = wui_tk_vec2i_make(w, ch) };
    wui_tk_framebuffer ref_fb = { .pixels = ref, .size = fb.size, .fresh = true };

    struct test_grid g;
    test_grid_init(&g, 3, 1, 0xFFFFFFFFu, 0xFF101820u, 0);
    wui_tk_grid_view view = make_view(&g, wui_tk_rect2i_make(0, 0, w, ch));
    wui_tk_scene scene = {0};
    wui_tk_damage_tracker tracker = {0};
    for (int i = 0; i < 4; ++i) {
        test_grid_set_row(&g, 0, ' ', (uint64_t)i + 1u);
        if (i % 2) {
            g.text[0][0] = '%';
            g.text[0][2] = '%';
        }
        assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, (float)w, (float)ch)) == WUI_TK_OK);
        if (i) {
            assert(wui_tk_scene_push_clip_px(&scene, wui_tk_rect2i_make(cw, 0, cw, ch)) == WUI_TK_OK);
        }
        assert(wui_tk_scene_add_grid_slot_px(&scene, view.rect, 0u) == WUI_TK_OK);
        if (i) {
            assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
        }
        wui_tk_damage damage = {0};
        wui_tk_damage_track(&tracker, &scene, &damage);
        wui_tk_grid_frame frame = {
            .ui = &scene, .ui_damage = &damage, .base = 0xFF224466u, .cpu_only = true,
            .grid_slots = &view, .grid_slot_count = 1u,
        };
        fb.fresh = i == 0;
        (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
        frame.repaint = true;
        (void)wui_tk_renderer_draw_grid(r, &ref_fb, &frame);
        assert_buf_eq(px, ref, w, ch);
    }
    wui_tk_damage_tracker_destroy(&tracker);
    wui_tk_scene_destroy(&scene);
    wui_tk_framebuffer_history_release(&hist);
    free(ref);
    free(px);
}

static wui_tk_grid_line_size double_width(const void *source, int32_t row) {
    (void)source;
    (void)row;
    return WUI_TK_LINE_DOUBLE_WIDTH;
}

/* A one-column, double-width line occupies two physical cells. Scrolling it partly
 * above the viewport forces the renderer to copy the visible rows from scratch. */
static void test_clipped_double_width(wui_tk_renderer *r, int32_t cw, int32_t ch) {
    const int32_t w = 3 * cw;
    uint32_t *px = (uint32_t *)calloc((size_t)w * (size_t)ch, sizeof(*px));
    assert(px);
    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = { .pixels = px, .history = &hist, .size = wui_tk_vec2i_make(w, ch) };

    struct test_grid g;
    test_grid_init(&g, 1, 1, 0xFFFFFFFFu, 0xFF101820u, 0);
    test_grid_set_row(&g, 0, ' ', 1u);
    wui_tk_grid_ops ops = TEST_OPS;
    ops.line_size = double_width;
    wui_tk_grid_view view = make_view(&g, wui_tk_rect2i_make(0, -1, w, ch));
    view.default_bg = 0xFF6688AAu;
    view.ops = &ops;
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, (float)w, (float)ch)) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&scene, view.rect, 0u) == WUI_TK_OK);
    wui_tk_damage damage = {0};
    wui_tk_grid_frame frame = {
        .ui = &scene, .ui_damage = &damage, .base = 0xFF224466u, .cpu_only = true,
        .grid_slots = &view, .grid_slot_count = 1u,
    };
    for (int i = 0; i < 2; ++i) {
        fb.fresh = i == 0;
        g.bg += 1u;
        ++g.keys[0];
        (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
        assert_rect_eq(px, w, wui_tk_rect2i_make(0, 0, 2 * cw, ch - 1), g.bg);
        assert_rect_eq(px, w, wui_tk_rect2i_make(2 * cw, 0, cw, ch - 1), view.default_bg);
        assert_rect_eq(px, w, wui_tk_rect2i_make(0, ch - 1, w, 1), frame.base);
    }
    wui_tk_scene_destroy(&scene);
    wui_tk_framebuffer_history_release(&hist);
    free(px);
}

/* Grid views and the background can change without modifying any scene operation. */
static void test_slot_state(wui_tk_renderer *r, int32_t cw, int32_t ch) {
    const int32_t w = 10 * cw;
    const int32_t h = 6 * ch;
    size_t n = (size_t)w * (size_t)h;
    uint32_t *px = (uint32_t *)calloc(n, sizeof(*px));
    uint32_t *ref = (uint32_t *)calloc(n, sizeof(*ref));
    assert(px && ref);
    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = { .pixels = px, .history = &hist, .size = wui_tk_vec2i_make(w, h), .fresh = true };
    wui_tk_framebuffer ref_fb = { .pixels = ref, .size = fb.size, .fresh = true };

    struct test_grid g;
    test_grid_init(&g, 3, 3, 0xFFFFFFFFu, 0xFF101820u, 0);
    wui_tk_grid_view view = make_view(&g, wui_tk_rect2i_make(cw, ch, 3 * cw, 3 * ch));
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0, 0, (float)w, (float)h)) == WUI_TK_OK);
    wui_tk_rect2i bounds = wui_tk_rect2i_make(0, 0, w, h);
    assert(wui_tk_scene_add_grid_slot_px(&scene, bounds, 0u) == WUI_TK_OK);
    assert(wui_tk_scene_add_blend_rect_px(&scene, bounds, wui_tk_rgb(64, 240, 128), 128u) == WUI_TK_OK);
    wui_tk_damage empty = {0};
    wui_tk_grid_frame frame = {
        .ui = &scene, .ui_damage = &empty, .base = 0xFF223344u, .cpu_only = true,
        .grid_slots = &view, .grid_slot_count = 1u,
    };
    for (int step = 0; step < 12; ++step) {
        switch (step) {
        case 1: frame.base = 0xFF334455u; break;
        case 2:
        case 4: frame.grid_slot_count = 0u; break;
        case 3:
        case 5: frame.grid_slot_count = 1u; break;
        case 6:
            g.bg = 0xFF406080u;
            view.default_bg = g.bg;
            ++view.palette_gen;
            break;
        case 7: view.rect.x += 4 * cw; break;
        case 8: view.cells.x = 0; break;
        case 9: view.cells.x = 3; break;
        case 10: view.ops = NULL; break;
        case 11: view.ops = &TEST_OPS; break;
        }
        wui_tk_grid_result result = wui_tk_renderer_draw_grid(r, &fb, &frame);
        fb.fresh = false;
        (void)wui_tk_renderer_draw_grid(r, &ref_fb, &frame);
        assert_buf_eq(px, ref, w, h);
        assert(!wui_tk_damage_is_empty(&result.damage));
        result = wui_tk_renderer_draw_grid(r, &fb, &frame);
        assert(wui_tk_damage_is_empty(&result.damage));
        assert_buf_eq(px, ref, w, h);
    }
    wui_tk_scene_destroy(&scene);
    wui_tk_framebuffer_history_release(&hist);
    free(ref);
    free(px);
}

/* A later slot covers part of an earlier one. Each frame drawn over the previous one has to
 * equal a full repaint when a slot appears, when only the lower slot changes, and when only the
 * upper slot scrolls. */
static void test_overlapping_slots(wui_tk_renderer *r, int32_t cw, int32_t ch) {
    enum { LOWER = 0, UPPER = 15, N_VIEWS = 16 };
    const int32_t W = 24 * cw;
    const int32_t H = 12 * ch;
    size_t bytes = (size_t)W * (size_t)H * sizeof(uint32_t);
    uint32_t *px = (uint32_t *)malloc(bytes);
    uint32_t *ref = (uint32_t *)malloc(bytes);
    assert(px && ref);
    memset(px, 0, bytes);
    wui_tk_framebuffer_history hist = {0};
    wui_tk_framebuffer fb = { .pixels = px, .history = &hist, .size = wui_tk_vec2i_make(W, H) };
    wui_tk_framebuffer ref_fb = { .pixels = ref, .size = wui_tk_vec2i_make(W, H), .fresh = true };

    struct test_grid grids[2];
    test_grid_init(&grids[0], 16, 8, 0xFFEAEFF5u, 0xFF10141Au, 0);
    test_grid_init(&grids[1], 16, 8, 0xFFF5E6C8u, 0xFF3A1410u, 7);
    wui_tk_grid_view views[N_VIEWS] = {0};
    views[LOWER] = make_view(&grids[0], wui_tk_rect2i_make(0, 0, 16 * cw, 8 * ch));
    views[UPPER] = make_view(&grids[1], wui_tk_rect2i_make(8 * cw, 3 * ch, 16 * cw, 8 * ch));

    wui_tk_scene scene = {0};
    wui_tk_damage_tracker tracker = {0};
    for (int f = 0; f < 6; f++) {
        bool upper = f != 0 && f != 5;
        assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
        assert(wui_tk_scene_add_grid_slot_px(&scene, views[LOWER].rect, LOWER) == WUI_TK_OK);
        if (upper) {
            assert(wui_tk_scene_add_grid_slot_px(&scene, views[UPPER].rect, UPPER) == WUI_TK_OK);
        }
        if (f == 1 || f == 2) {
            for (int32_t row = 0; row < grids[0].rows; row++) {
                test_grid_set_row(&grids[0], row, (char)('a' + f), (uint64_t)(1000 * f + row + 1));
            }
        } else if (f == 3) {
            test_grid_scroll_up_1(&grids[1], 1u);
        } else if (f == 4) {
            test_grid_scroll_up_1(&grids[0], 2u);
            test_grid_scroll_up_1(&grids[1], 2u);
        }
        wui_tk_damage damage = {0};
        wui_tk_damage_track(&tracker, &scene, &damage);
        wui_tk_grid_frame frame = {
            .ui = &scene,
            .ui_damage = &damage,
            .base = 0xFF1E222Au,
            .cpu_only = true,
            .grid_slots = views,
            .grid_slot_count = N_VIEWS,
        };
        fb.fresh = f == 0;
        (void)wui_tk_renderer_draw_grid(r, &fb, &frame);
        frame.ui_damage = NULL;
        frame.repaint = true;
        (void)wui_tk_renderer_draw_grid(r, &ref_fb, &frame);
        assert_buf_eq(px, ref, W, H);
    }

    wui_tk_damage_tracker_destroy(&tracker);
    wui_tk_scene_destroy(&scene);
    wui_tk_framebuffer_history_release(&hist);
    free(ref);
    free(px);
}

#ifdef WUI_TK_ENABLE_VULKAN
static void test_slot_damage(
    wui_tk_gpu_context *ctx, wui_tk_gpu_grid_frame frame, wui_tk_vec2i size,
    struct test_grid *g0, struct test_grid *g1, int32_t ch, uint32_t *kept, uint32_t *full) {
    size_t bytes = (size_t)size.x * (size_t)size.y * sizeof(*kept);
    wui_tk_grid_view views[2] = { frame.grid_slots[0], frame.grid_slots[1] };
    frame.grid_slots = views;
    struct wui_tk_gpu_slot_history history = {0};
    wui_tk_damage d = {0};
    wui_tk_gpu_external_damage(&history, &frame, size, &d);
    assert(d.count == 2);
    wui_tk_damage_reset(&d);
    wui_tk_gpu_external_damage(&history, &frame, size, &d);
    assert(!d.count && !wui_tk_damage_is_all(&d));

    for (int step = 0; step < 12; step++) {
        wui_tk_damage_reset(&d);
        switch (step) {
        case 0:
            test_grid_set_row(g0, 1, 'P', 101u);
            break;
        case 1:
            test_grid_scroll_up_1(g1, 4u);
            break;
        case 2:
            /* A dropped frame updates the history while its damage is pending. */
            test_grid_set_row(g0, 3, 'X', 103u);
            wui_tk_gpu_external_damage(&history, &frame, size, &d);
            test_grid_set_row(g1, 2, 'Y', 104u);
            break;
        case 3:
            views[0].rect.y -= ch / 2;
            break;
        case 4:
            views[1].default_bg = 0xFF778899u;
            views[1].palette_gen++;
            break;
        case 5:
        case 6:
            test_grid_set_row(g1, 2, step == 5 ? 'A' : 'B', 0u);
            break;
        case 7:
            views[0].ops = NULL;
            break;
        case 8:
            views[0].ops = &TEST_OPS;
            break;
        case 9:
            frame.grid_slot_count = 1u;
            break;
        case 10:
            frame.grid_slot_count = 0u;
            break;
        case 11:
            frame.grid_slot_count = 2u;
            break;
        }
        wui_tk_gpu_external_damage(&history, &frame, size, &d);
        assert(d.count > 0 && !wui_tk_damage_is_all(&d));
        if (step == 0) {
            assert(d.count == 1 && d.rects[0].y == views[0].rect.y + ch);
            assert(d.rects[0].height <= ch + 1);
            assert(!wui_tk_damage_intersects(&d, views[1].rect));
        }
        if (step == 2) {
            assert(d.count == 2);
        }
        frame.repaint = false;
        assert(wui_tk_gpu_grid_redraw_offscreen(ctx, &frame, &d, size, kept, bytes) == WUI_TK_OK);
        frame.repaint = true;
        assert(wui_tk_gpu_grid_render_offscreen(ctx, &frame, size, full, bytes) == WUI_TK_OK);
        assert_buf_eq(kept, full, size.x, size.y);
    }

    /* Unknown history must also clear previously visible pixels on removal. */
    frame.grid_slots = NULL;
    wui_tk_damage_reset(&d);
    wui_tk_gpu_external_damage(&history, &frame, size, &d);
    assert(wui_tk_damage_is_all(&d));
    frame.grid_slot_count = 0u;
    wui_tk_damage_reset(&d);
    wui_tk_gpu_external_damage(&history, &frame, size, &d);
    assert(wui_tk_damage_is_all(&d));
    wui_tk_gpu_slot_history_release(&history);
}

static bool test_vulkan_slots(wui_tk_font_session *fonts, int32_t cw, int32_t ch) {
    wui_tk_gpu_context *ctx = wui_tk_gpu_create(&(wui_tk_gpu_desc){
        .allow_software_vulkan = true,
    });
    if (!ctx || wui_tk_gpu_backend(ctx) != WUI_TK_GPU_BACKEND_VULKAN) {
        wui_tk_gpu_destroy(ctx);
        return false;
    }

    const int32_t COLS = 12;
    const int32_t ROWS = 6;
    const int32_t GW = COLS * cw;
    const int32_t GH = ROWS * ch;
    const int32_t W = 2 * GW + 64;
    const int32_t H = GH + 48;
    const uint32_t BG = 0xFF203040u;
    const uint32_t SPLIT = 0xFF00CC66u;
    const uint32_t OVERLAY = 0xFFFF4455u;

    struct test_grid g0, g1;
    test_grid_init(&g0, COLS, ROWS, 0xFFEAEFF5u, 0xFF10141Au, 1);
    test_grid_init(&g1, COLS, ROWS, 0xFFF5E6C8u, 0xFF1A1410u, 9);

    wui_tk_rect2i r0 = wui_tk_rect2i_make(16, 20, GW, GH);
    wui_tk_rect2i split = wui_tk_rect2i_make(16 + GW + 4, 20, 4, GH);
    wui_tk_rect2i r1 = wui_tk_rect2i_make(16 + GW + 12, 20, GW, GH);
    wui_tk_rect2i overlay = wui_tk_rect2i_make(r0.x + cw, r0.y + ch, 4 * cw, ch);
    wui_tk_rect2i clip1 = wui_tk_rect2i_make(r1.x, r1.y + ch / 2, GW - cw, GH - ch);
    wui_tk_rect2i r1_scrolled = wui_tk_rect2i_make(r1.x, r1.y - ch / 2, GW, GH);

    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, wui_tk_rect2i_make(0, 0, W, H), wui_tk_color_from_argb32(BG)) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&scene, r0, 0u) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, overlay, wui_tk_color_from_argb32(OVERLAY)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, split, wui_tk_color_from_argb32(SPLIT)) == WUI_TK_OK);
    assert(wui_tk_scene_push_clip_px(&scene, clip1) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&scene, r1_scrolled, 1u) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);

    wui_tk_grid_view views[2] = { make_view(&g0, r0), make_view(&g1, r1_scrolled) };
    wui_tk_gpu_grid_frame frame = {
        .fonts = fonts,
        .ui = &scene,
        .base = BG,
        .repaint = true,
        .grid_slots = views,
        .grid_slot_count = 2u,
    };

    size_t bytes = (size_t)W * (size_t)H * sizeof(uint32_t);
    uint32_t *out = (uint32_t *)calloc((size_t)W * (size_t)H, sizeof(uint32_t));
    assert(out);
    assert(wui_tk_gpu_grid_render_offscreen(ctx, &frame, wui_tk_vec2i_make(W, H), out, bytes) == WUI_TK_OK);
    assert_rect_eq(out, W, wui_tk_rect2i_make(0, 0, 14, H), BG);
    assert_rect_eq(out, W, overlay, OVERLAY);
    assert_rect_eq(out, W, split, SPLIT);
    assert_rect_eq(out, W, wui_tk_rect2i_make(r1.x, r1.y, GW, ch / 2), BG);
    assert_rect_eq(out, W, wui_tk_rect2i_make(clip1.x + clip1.width, r1.y, cw, GH), BG);
    assert(rect_has_not_color(out, W, wui_tk_rect2i_make(r0.x, r0.y, 4 * cw, ch), g0.bg));
    assert(rect_has_not_color(out, W, clip1, g1.bg));

    /* Scroll slot 0 only; GPU slot_row_caches keep slot 1 warm (0 read_row calls). */
    frame.repaint = false;
    test_grid_scroll_up_1(&g0, 2u);
    test_grid_reset_counts(&g0);
    test_grid_reset_counts(&g1);
    assert(wui_tk_gpu_grid_render_offscreen(ctx, &frame, wui_tk_vec2i_make(W, H), out, bytes) == WUI_TK_OK);
    assert(g1.read_calls == 0);
    assert(g0.row_reads[0] == 0u);
    assert(g0.row_reads[ROWS - 1] > 0u);
    assert_rect_eq(out, W, overlay, OVERLAY);

    /* Single-slot zero-copy swap path (1 slot -> scroll -> 2 slots transition). */
    wui_tk_scene single_scene = {0};
    assert(wui_tk_scene_reset(&single_scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&single_scene, wui_tk_rect2i_make(0, 0, W, H), wui_tk_color_from_argb32(BG)) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&single_scene, r0, 0u) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&single_scene, overlay, wui_tk_color_from_argb32(OVERLAY)) == WUI_TK_OK);
    wui_tk_gpu_grid_frame sframe = {
        .fonts = fonts,
        .ui = &single_scene,
        .base = BG,
        .grid_slots = &views[0],
        .grid_slot_count = 1u,
    };
    uint32_t *ref_out = (uint32_t *)calloc((size_t)W * (size_t)H, sizeof(uint32_t));
    assert(ref_out);
    assert(wui_tk_gpu_grid_render_offscreen(ctx, &sframe, wui_tk_vec2i_make(W, H), out, bytes) == WUI_TK_OK);
    test_grid_scroll_up_1(&g0, 3u);
    test_grid_reset_counts(&g0);
    assert(wui_tk_gpu_grid_render_offscreen(ctx, &sframe, wui_tk_vec2i_make(W, H), out, bytes) == WUI_TK_OK);
    assert(g0.row_reads[0] == 0u);
    assert(g0.row_reads[ROWS - 1] > 0u);
    assert_rect_eq(out, W, overlay, OVERLAY);
    sframe.repaint = true;
    assert(wui_tk_gpu_grid_render_offscreen(ctx, &sframe, wui_tk_vec2i_make(W, H), ref_out, bytes) == WUI_TK_OK);
    assert_buf_eq(out, ref_out, W, H);
    /* Transition back to 2 slots (swapped_mask 0x0F -> 0x00) must match a fresh repaint. */
    assert(wui_tk_gpu_grid_render_offscreen(ctx, &frame, wui_tk_vec2i_make(W, H), out, bytes) == WUI_TK_OK);
    frame.repaint = true;
    assert(wui_tk_gpu_grid_render_offscreen(ctx, &frame, wui_tk_vec2i_make(W, H), ref_out, bytes) == WUI_TK_OK);
    assert_buf_eq(out, ref_out, W, H);
    test_slot_damage(ctx, frame, wui_tk_vec2i_make(W, H), &g0, &g1, ch, out, ref_out);
    free(ref_out);
    wui_tk_scene_destroy(&single_scene);

    free(out);
    wui_tk_scene_destroy(&scene);
    wui_tk_gpu_destroy(ctx);
    return true;
}
#endif

static void build_scoped_ui_scene(
    wui_tk_scene *scene, int32_t W, int32_t H,
    wui_tk_rect2i r0, uint32_t bg, uint32_t path_col, int32_t clip_r, float tri_dx) {
    int dummy_owner = 0;
    assert(wui_tk_scene_reset(scene, wui_tk_rect2f_make(0.0f, 0.0f, (float)W, (float)H)) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(scene, &dummy_owner, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(scene, wui_tk_rect2i_make(0, 0, W, H), wui_tk_color_from_argb32(bg)) == WUI_TK_OK);

    wui_tk_vec2f poly[4] = {
        wui_tk_vec2f_make(8.0f + tri_dx, 8.0f),
        wui_tk_vec2f_make(40.0f + tri_dx, 14.0f),
        wui_tk_vec2f_make(22.0f + tri_dx, 28.0f),
        wui_tk_vec2f_make(12.0f + tri_dx, 44.0f),
    };
    wui_tk_scene_style pstyle = {
        .color = wui_tk_color_from_argb32(path_col),
        .blend = WUI_TK_BLEND_PREMUL,
        .xform = wui_tk_xform_identity(),
    };
    assert(wui_tk_scene_add_path_px(scene, poly, 4u, true, true, 0.0f, &pstyle) == WUI_TK_OK);

    assert(wui_tk_scene_push_rounded_clip_px(scene, r0, clip_r) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(scene, r0, 0u) == WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(scene) == WUI_TK_OK);

    wui_tk_rect2i overlay = wui_tk_rect2i_make(r0.x + 12, r0.y + 12, 24, 14);
    assert(wui_tk_scene_add_rect_px(scene, overlay, wui_tk_color_from_argb32(0xFFFF6633u)) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(scene) == WUI_TK_OK);
}

static void assert_builds_equal(
    const struct wui_tk_gpu_build *a, const struct wui_tk_gpu_build *b, bool exact_uv) {
    for (int s = 0; s < WUI_TK_GPU_ST_COUNT; s++) {
        assert(a->streams[s].n == b->streams[s].n);
        if (a->streams[s].n == 0u) {
            continue;
        }
        if (exact_uv || s == WUI_TK_GPU_ST_SHAPE || s == WUI_TK_GPU_ST_UI) {
            size_t bytes = (size_t)a->streams[s].n *
                           wui_tk_gpu_stream_stride((enum wui_tk_gpu_stream_id)s);
            assert(memcmp(a->streams[s].data, b->streams[s].data, bytes) == 0);
        } else {
            const struct wui_tk_gpu_glyph_inst *ga =
                (const struct wui_tk_gpu_glyph_inst *)(const void *)a->streams[s].data;
            const struct wui_tk_gpu_glyph_inst *gb =
                (const struct wui_tk_gpu_glyph_inst *)(const void *)b->streams[s].data;
            for (uint32_t i = 0u; i < a->streams[s].n; i++) {
                assert(memcmp(ga[i].rect, gb[i].rect, sizeof(ga[i].rect)) == 0);
                assert(memcmp(ga[i].color, gb[i].color, sizeof(ga[i].color)) == 0);
                assert(ga[i].mode == gb[i].mode);
                assert(ga[i].blend == gb[i].blend);
                assert(memcmp(ga[i].pad, gb[i].pad, sizeof(ga[i].pad)) == 0);
            }
        }
    }
    assert(a->n_cmds == b->n_cmds);
    if (a->n_cmds > 0u) {
        assert(memcmp(a->cmds, b->cmds, (size_t)a->n_cmds * sizeof(*a->cmds)) == 0);
    }
    assert(a->n_rclips == b->n_rclips);
    if (a->n_rclips > 0) {
        assert(memcmp(a->rclips, b->rclips, (size_t)a->n_rclips * sizeof(*a->rclips)) == 0);
    }
}

static void test_ui_cache_hit_and_invalidation(
    wui_tk_font_session *fonts, int32_t cw, int32_t ch) {
    const int32_t COLS = 12;
    const int32_t ROWS = 6;
    const int32_t GW = COLS * cw;
    const int32_t GH = ROWS * ch;
    const int32_t W = GW + 80;
    const int32_t H = GH + 60;
    wui_tk_rect2i r0 = wui_tk_rect2i_make(50, 20, GW, GH);

    struct test_grid g0;
    test_grid_init(&g0, COLS, ROWS, 0xFFEAEFF5u, 0xFF10141Au, 3);
    wui_tk_grid_view gv = make_view(&g0, r0);
    wui_tk_scene scene = {0};
    build_scoped_ui_scene(&scene, W, H, r0, 0xFF223344u, 0xFF33CC99u, 10, 0.0f);

    struct wui_tk_gpu_build cached = {0};
    struct wui_tk_gpu_build fresh = {0};
    assert(wui_tk_gpu_build_init(&cached));
    assert(wui_tk_gpu_build_init(&fresh));

    wui_tk_gpu_grid_frame frame = {
        .fonts = fonts,
        .ui = &scene,
        .base = 0xFF223344u,
        .repaint = true,
        .grid_slots = &gv,
        .grid_slot_count = 1u,
    };
    /* A scissored build omits the grid and cannot seed a complete UI replay. */
    wui_tk_damage corner = {0};
    wui_tk_damage_add(&corner, wui_tk_rect2i_make(1, 1, 2, 2));
    cached.region = &corner;
    assert(wui_tk_gpu_build_frame(&cached, &frame, wui_tk_vec2i_make(W, H)));
    assert(!cached.ui_cache && !cached.streams[WUI_TK_GPU_ST_BG].n);
    wui_tk_gpu_build_commit(&cached);
    cached.region = NULL;
    assert(wui_tk_gpu_build_frame(&cached, &frame, wui_tk_vec2i_make(W, H)));
    wui_tk_gpu_build_commit(&cached);
    assert(cached.ui_cache != NULL);
    assert(wui_tk_gpu_build_frame(&fresh, &frame, wui_tk_vec2i_make(W, H)));
    assert_builds_equal(&cached, &fresh, true);

    /* A cached full build must also leave an undamaged slot untouched. */
    cached.region = &corner;
    test_grid_reset_counts(&g0);
    assert(wui_tk_gpu_build_frame(&cached, &frame, wui_tk_vec2i_make(W, H)));
    assert(!g0.read_calls && !cached.streams[WUI_TK_GPU_ST_BG].n);
    wui_tk_gpu_build_commit(&cached);
    cached.region = NULL;

    /* Static UI cache hit with slot scroll must update slot rows and match a fresh build. */
    frame.repaint = false;
    test_grid_scroll_up_1(&g0, 11u);
    test_grid_reset_counts(&g0);
    assert(wui_tk_gpu_build_frame(&cached, &frame, wui_tk_vec2i_make(W, H)));
    wui_tk_gpu_build_commit(&cached);
    assert(g0.row_reads[0] == 0u);
    assert(g0.row_reads[ROWS - 1] > 0u);
    wui_tk_gpu_grid_frame fresh_frame = frame;
    fresh_frame.repaint = true;
    wui_tk_gpu_build_release(&fresh);
    assert(wui_tk_gpu_build_init(&fresh));
    assert(wui_tk_gpu_build_frame(&fresh, &fresh_frame, wui_tk_vec2i_make(W, H)));
    assert_builds_equal(&cached, &fresh, false);

    /* Scene mutation (path vertex + rounded clip radius) must invalidate ui_cache. */
    build_scoped_ui_scene(&scene, W, H, r0, 0xFF223344u, 0xFFCC4488u, 2, 6.0f);
    assert(wui_tk_gpu_build_frame(&cached, &frame, wui_tk_vec2i_make(W, H)));
    wui_tk_gpu_build_commit(&cached);
    wui_tk_gpu_build_release(&fresh);
    assert(wui_tk_gpu_build_init(&fresh));
    assert(wui_tk_gpu_build_frame(&fresh, &fresh_frame, wui_tk_vec2i_make(W, H)));
    assert_builds_equal(&cached, &fresh, false);

    /* Canvas resize must invalidate ui_cache. */
    int32_t W2 = W + 24;
    int32_t H2 = H + 16;
    assert(wui_tk_gpu_build_frame(&cached, &frame, wui_tk_vec2i_make(W2, H2)));
    wui_tk_gpu_build_commit(&cached);
    wui_tk_gpu_build_release(&fresh);
    assert(wui_tk_gpu_build_init(&fresh));
    assert(wui_tk_gpu_build_frame(&fresh, &fresh_frame, wui_tk_vec2i_make(W2, H2)));
    assert_builds_equal(&cached, &fresh, false);

#ifdef WUI_TK_ENABLE_VULKAN
    /* Verify Vulkan offscreen parity across cache hit and rounded-clip mutation. */
    wui_tk_gpu_context *ctx = wui_tk_gpu_create(&(wui_tk_gpu_desc){
        .allow_software_vulkan = true,
    });
    if (ctx && wui_tk_gpu_backend(ctx) == WUI_TK_GPU_BACKEND_VULKAN) {
        size_t bytes = (size_t)W * (size_t)H * sizeof(uint32_t);
        uint32_t *out1 = (uint32_t *)calloc((size_t)W * (size_t)H, sizeof(uint32_t));
        uint32_t *out2 = (uint32_t *)calloc((size_t)W * (size_t)H, sizeof(uint32_t));
        assert(out1 && out2);
        build_scoped_ui_scene(&scene, W, H, r0, 0xFF223344u, 0xFF33CC99u, 14, 0.0f);
        assert(wui_tk_gpu_grid_render_offscreen(ctx, &frame, wui_tk_vec2i_make(W, H), out1, bytes) == WUI_TK_OK);
        assert(px_at(out1, W, r0.x, r0.y) == 0xFF223344u);
        build_scoped_ui_scene(&scene, W, H, r0, 0xFF223344u, 0xFF33CC99u, 0, 0.0f);
        assert(wui_tk_gpu_grid_render_offscreen(ctx, &frame, wui_tk_vec2i_make(W, H), out2, bytes) == WUI_TK_OK);
        assert(px_at(out2, W, r0.x, r0.y) != 0xFF223344u);
        free(out2);
        free(out1);
    }
    wui_tk_gpu_destroy(ctx);
#endif

    wui_tk_gpu_build_release(&fresh);
    wui_tk_gpu_build_release(&cached);
    wui_tk_scene_destroy(&scene);
}

/* A slot whose grid is empty adds no draw command. The commands around it still have to match
 * between the frame that records the UI cache and the frames that replay it. */
static void test_ui_cache_empty_slot(wui_tk_font_session *fonts) {
    const wui_tk_color color = wui_tk_rgb(200, 40, 60);
    struct test_grid grid;
    test_grid_init(&grid, 0, 0, 0xFFEAEFF5u, 0xFF10141Au, 0);
    wui_tk_rect2i slot = wui_tk_rect2i_make(0, 100, 200, 100);
    wui_tk_grid_view view = make_view(&grid, slot);
    wui_tk_scene scene = {0};
    assert(wui_tk_scene_reset(&scene, wui_tk_rect2f_make(0.0f, 0.0f, 200.0f, 200.0f)) == WUI_TK_OK);
    assert(wui_tk_scene_begin_node(&scene, &grid, wui_tk_vec2i_make(0, 0)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, wui_tk_rect2i_make(0, 0, 200, 100), color) == WUI_TK_OK);
    assert(wui_tk_scene_add_grid_slot_px(&scene, slot, 0u) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, wui_tk_rect2i_make(10, 10, 20, 20), color) == WUI_TK_OK);
    assert(wui_tk_scene_add_rect_px(&scene, wui_tk_rect2i_make(40, 10, 20, 20), color) == WUI_TK_OK);
    assert(wui_tk_scene_end_scope(&scene) == WUI_TK_OK);

    const wui_tk_gpu_grid_frame frame = {
        .fonts = fonts, .ui = &scene, .base = 0xFF223344u, .grid_slots = &view, .grid_slot_count = 1u,
    };
    struct wui_tk_gpu_build build = {0};
    assert(wui_tk_gpu_build_init(&build));
    for (int f = 0; f < 3; f++) {
        assert(wui_tk_gpu_build_frame(&build, &frame, wui_tk_vec2i_make(200, 200)));
        uint32_t drawn = 0u;
        for (uint32_t i = 0u; i < build.n_cmds; i++) {
            if (build.cmds[i].stream == WUI_TK_GPU_ST_UI) {
                drawn += build.cmds[i].count;
            }
        }
        assert(build.streams[WUI_TK_GPU_ST_UI].n >= 3u);
        assert(drawn == build.streams[WUI_TK_GPU_ST_UI].n);
        wui_tk_gpu_build_commit(&build);
    }
    wui_tk_gpu_build_release(&build);
    wui_tk_scene_destroy(&scene);
}

int main(void) {
    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    assert(wui_tk_cell_font_init(fonts));
    wui_tk_font_begin_frame(fonts, 1.0f);

    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(fonts, NULL);
    assert(fi);
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    assert(m && m->cell_w > 0 && m->cell_h > 0);

    wui_tk_renderer *r = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .fonts = fonts,
        .disable_gpu = true,
        .cpu_threads = 2,
    });
    assert(r);

    test_zorder_and_clip(r, fonts, m->cell_w, m->cell_h);
    test_two_independent_slots_and_overlay_scroll(r, m->cell_w, m->cell_h);
    test_clipped_slot_spill(r, m->cell_w, m->cell_h);
    test_clipped_double_width(r, m->cell_w, m->cell_h);
    test_slot_state(r, m->cell_w, m->cell_h);
    test_overlapping_slots(r, m->cell_w, m->cell_h);

    wui_tk_renderer_destroy(r);

    test_ui_cache_empty_slot(fonts);
    test_ui_cache_hit_and_invalidation(fonts, m->cell_w, m->cell_h);
    puts("grid_slot_test: cpu passed");
#ifdef WUI_TK_ENABLE_VULKAN
    if (!test_vulkan_slots(fonts, m->cell_w, m->cell_h)) {
        wui_tk_font_done_session(fonts);
        puts("grid_slot_test: vulkan skipped");
        return SKIP;
    }
    puts("grid_slot_test: vulkan passed");
#endif
    wui_tk_font_done_session(fonts);
    return 0;
}
