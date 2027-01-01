/* FreeType bitmap placement, canvas sizing, and direct/scaled glyph blitting. */

#define _GNU_SOURCE
#include "font/internal/freetype.h"
#include "font/internal/ft_bitmap.h"

#include <stdlib.h>
#include <string.h>

/* True when glyphs are drawn as cell glyphs. */
_Thread_local bool wui_tk_ft_cell_aligned = true;

bool wui_tk_ft_supported_pixel_mode(const FT_Bitmap *bitmap) {
    switch (bitmap->pixel_mode) {
    case FT_PIXEL_MODE_GRAY:
    case FT_PIXEL_MODE_MONO:
    case FT_PIXEL_MODE_GRAY2:
    case FT_PIXEL_MODE_GRAY4:
    case FT_PIXEL_MODE_LCD:
    case FT_PIXEL_MODE_LCD_V:
    case FT_PIXEL_MODE_BGRA:
        return true;
    default:
        return false;
    }
}

wui_tk_font_box wui_tk_ft_place_ink(int left, int above_baseline, int w, int h,
                                    int advance, int cols, int max_rows, bool color) {
    int cell_h = wui_tk_font_thread_metrics.cell_h;
    int rows = (max_rows > 0 && max_rows < cell_h) ? max_rows : cell_h;
    if (h <= 0) {
        h = 1;
    }
    wui_tk_font_box box = { left, wui_tk_font_thread_metrics.baseline - above_baseline, w, h };

    if (color || h > rows) {
        int64_t scaled_w = (int64_t)w * (int64_t)rows / h;
        box.w = scaled_w > 0 ? (int)scaled_w : 1;
        box.h = rows;
        box.x = (cols - box.w) / 2;
        box.y = (cell_h - box.h) / 2;
        return box;
    }

    if (box.y < 0) {
        box.y = 0;
    } else if (box.y + box.h > rows) {
        box.y = rows - box.h;
    }

    /* A proportional glyph stays where the pen puts it. A cell glyph is
     * centred in the columns that its advance does not fill. */
    if (wui_tk_ft_cell_aligned && advance > 0 && advance < cols) {
        box.x += (cols - advance) / 2;
    }
    return box;
}

static void canvas_span(const wui_tk_font_box *b, int cols, int *left, int *right) {
    *left = b->x < 0 ? b->x : 0;
    *right = b->x + b->w > cols ? b->x + b->w : cols;
}

bool wui_tk_ft_prepare_canvas(wui_tk_glyph *g, wui_tk_font_box *ink,
                              const wui_tk_font_box *inked) {
    int allocated = (int)g->width;
    int max_span = 4 * allocated > 60 ? 4 * allocated : 60;
    int left = 0, right = 0;
    canvas_span(ink, allocated, &left, &right);

    if (right - left > max_span) {
        int span = right - left;
        int64_t scaled_w = (int64_t)ink->w * (int64_t)max_span / span;
        int64_t scaled_h = (int64_t)ink->h * (int64_t)max_span / span;
        ink->w = scaled_w < 1 ? 1 : (int)scaled_w;
        ink->h = scaled_h < 1 ? 1 : (int)scaled_h;
        ink->x = (allocated - ink->w) / 2;
        canvas_span(ink, allocated, &left, &right);
    }
    if (inked) {
        canvas_span(inked, allocated, &left, &right);
    }

    int total = right - left > max_span ? max_span : right - left;
    g->x_offset = (int16_t)left;
    ink->x -= left;
    return wui_tk_glyph_prepare(g, (unsigned)total, (unsigned)wui_tk_font_thread_metrics.cell_h);
}

bool wui_tk_ft_blank_overhang(const wui_tk_glyph *g, int cols, wui_tk_font_box *inked) {
    if (g->x_offset >= 0 && g->x_offset + (int)g->width <= cols) {
        return false;
    }
    int first = (int)g->width;
    int last = -1;
    for (int y = 0; y < wui_tk_glyph_rows(g); y++) {
        const uint64_t *m = wui_tk_glyph_mask(g, y);
        for (int i = 0; i < (int)g->mask_words; i++) {
            if (!m[i]) {
                continue;
            }
            int lo = i * 64 + wui_tk_trailing_zeros64(m[i]);
            int hi = i * 64 + 63 - wui_tk_leading_zeros64(m[i]);
            if (lo < first) first = lo;
            if (hi > last) last = hi;
        }
    }
    *inked = last < 0
        ? (wui_tk_font_box){0}
        : (wui_tk_font_box){ .x = g->x_offset + first, .w = last - first + 1 };
    int left = 0, right = 0;
    canvas_span(inked, cols, &left, &right);
    return left > g->x_offset || right < g->x_offset + (int)g->width;
}

static void blit_direct_lcd(wui_tk_glyph *g, const FT_Bitmap *bm, bool bgr,
                            int dst_x, int dst_y, int r0, int r1, int c0, int c1) {
    int x0 = dst_x + c0;
    int n = c1 - c0;
    if (WUI_TK_EXPECT(g->mask_words == 1u, 1)) {
        uint64_t bit0 = UINT64_C(1) << x0;
        for (int r = r0; r < r1; r++) {
            int y = dst_y + r;
            const struct ft_lcd_row row = ft_lcd_row_at(bm, (unsigned)r, bgr);
            uint8_t *alpha = g->alpha[y] + x0;
            uint8_t *sp = g->subpx[y] + (size_t)x0 * 3u;
            uint64_t row_mask = g->row_masks[y];
            uint64_t bit = bit0;
            if (WUI_TK_EXPECT(row_mask == 0u, 1)) {
                /* A zero row mask guarantees that both alpha and subpixel
                 * planes on this row are zero, so a direct store matches the
                 * componentwise maximum. */
                for (int i = 0; i < n; i++) {
                    size_t src = (size_t)(c0 + i) * row.step;
                    unsigned sr = row.r[src];
                    unsigned sg = row.g[src];
                    unsigned sb = row.b[src];
                    sp[(size_t)i * 3u + 0u] = (uint8_t)sr;
                    sp[(size_t)i * 3u + 1u] = (uint8_t)sg;
                    sp[(size_t)i * 3u + 2u] = (uint8_t)sb;
                    unsigned any = (sr | sg | sb) != 0u;
                    unsigned luma = ft_subpx_luma(sr, sg, sb);
                    alpha[i] = (uint8_t)(luma | ((luma == 0u) & any));
                    row_mask |= (UINT64_C(0) - (uint64_t)any) & bit;
                    bit <<= 1;
                }
            } else {
                for (int i = 0; i < n; i++) {
                    size_t src = (size_t)(c0 + i) * row.step;
                    uint8_t sr = row.r[src];
                    uint8_t sg = row.g[src];
                    uint8_t sb = row.b[src];
                    uint8_t dr = sp[(size_t)i * 3u + 0u];
                    uint8_t dg = sp[(size_t)i * 3u + 1u];
                    uint8_t db = sp[(size_t)i * 3u + 2u];
                    sp[(size_t)i * 3u + 0u] = sr > dr ? sr : dr;
                    sp[(size_t)i * 3u + 1u] = sg > dg ? sg : dg;
                    sp[(size_t)i * 3u + 2u] = sb > db ? sb : db;
                    unsigned any = (sr | sg | sb) != 0u;
                    unsigned luma = ft_subpx_luma(sr, sg, sb);
                    uint8_t a = (uint8_t)(luma | ((luma == 0u) & any));
                    uint8_t da = alpha[i];
                    uint8_t na = a > da ? a : da;
                    alpha[i] = na;
                    row_mask |= (UINT64_C(0) - (uint64_t)(na != 0u)) & bit;
                    bit <<= 1;
                }
            }
            g->row_masks[y] = row_mask;
        }
        return;
    }

    for (int r = r0; r < r1; r++) {
        int y = dst_y + r;
        const struct ft_lcd_row row = ft_lcd_row_at(bm, (unsigned)r, bgr);
        uint8_t *alpha = g->alpha[y] + x0;
        uint8_t *sp = g->subpx[y] + (size_t)x0 * 3u;
        uint64_t *masks = wui_tk_glyph_mask(g, y);
        int cur_w = x0 >> 6;
        uint64_t word_mask = masks[cur_w];
        for (int i = 0; i < n; i++) {
            int x = x0 + i;
            int w = x >> 6;
            if (w != cur_w) {
                masks[cur_w] = word_mask;
                cur_w = w;
                word_mask = masks[cur_w];
            }
            size_t src = (size_t)(c0 + i) * row.step;
            uint8_t sr = row.r[src];
            uint8_t sg = row.g[src];
            uint8_t sb = row.b[src];
            uint8_t dr = sp[(size_t)i * 3u + 0u];
            uint8_t dg = sp[(size_t)i * 3u + 1u];
            uint8_t db = sp[(size_t)i * 3u + 2u];
            sp[(size_t)i * 3u + 0u] = sr > dr ? sr : dr;
            sp[(size_t)i * 3u + 1u] = sg > dg ? sg : dg;
            sp[(size_t)i * 3u + 2u] = sb > db ? sb : db;
            unsigned any = (sr | sg | sb) != 0u;
            unsigned luma = ft_subpx_luma(sr, sg, sb);
            uint8_t a = (uint8_t)(luma | ((luma == 0u) & any));
            uint8_t da = alpha[i];
            uint8_t na = a > da ? a : da;
            alpha[i] = na;
            word_mask |= (uint64_t)(na != 0u) << (x & 63);
        }
        masks[cur_w] = word_mask;
    }
}

static void blit_direct_gray(wui_tk_glyph *g, const FT_Bitmap *bm,
                             int dst_x, int dst_y, int r0, int r1, int c0, int c1) {
    int x0 = dst_x + c0;
    int n = c1 - c0;
    if (WUI_TK_EXPECT(g->mask_words == 1u, 1)) {
        uint64_t bit0 = UINT64_C(1) << x0;
        for (int r = r0; r < r1; r++) {
            int y = dst_y + r;
            const uint8_t *p = ft_bitmap_row(bm, r) + c0;
            uint8_t *alpha = g->alpha[y] + x0;
            uint64_t row_mask = g->row_masks[y];
            uint64_t bit = bit0;
            if (WUI_TK_EXPECT(row_mask == 0u, 1)) {
                for (int i = 0; i < n; i++) {
                    uint8_t a = p[i];
                    alpha[i] = a;
                    row_mask |= (UINT64_C(0) - (uint64_t)(a != 0u)) & bit;
                    bit <<= 1;
                }
            } else {
                for (int i = 0; i < n; i++) {
                    uint8_t a = p[i];
                    uint8_t da = alpha[i];
                    uint8_t na = a > da ? a : da;
                    alpha[i] = na;
                    row_mask |= (UINT64_C(0) - (uint64_t)(na != 0u)) & bit;
                    bit <<= 1;
                }
            }
            g->row_masks[y] = row_mask;
        }
        return;
    }

    for (int r = r0; r < r1; r++) {
        int y = dst_y + r;
        const uint8_t *p = ft_bitmap_row(bm, r) + c0;
        uint8_t *alpha = g->alpha[y] + x0;
        uint64_t *masks = wui_tk_glyph_mask(g, y);
        int cur_w = x0 >> 6;
        uint64_t word_mask = masks[cur_w];
        for (int i = 0; i < n; i++) {
            int x = x0 + i;
            int w = x >> 6;
            if (w != cur_w) {
                masks[cur_w] = word_mask;
                cur_w = w;
                word_mask = masks[cur_w];
            }
            uint8_t a = p[i];
            uint8_t da = alpha[i];
            uint8_t na = a > da ? a : da;
            alpha[i] = na;
            word_mask |= (uint64_t)(na != 0u) << (x & 63);
        }
        masks[cur_w] = word_mask;
    }
}

static void blit_direct(wui_tk_glyph *g, const FT_Bitmap *bm, const wui_tk_font_box *dst, bool bgr) {
    int src_w = wui_tk_ft_bitmap_width(bm);
    int src_h = wui_tk_ft_bitmap_height(bm);

    int r0 = dst->y < 0 ? -dst->y : 0;
    int rows = wui_tk_glyph_rows(g);
    int r1 = dst->y + src_h > rows ? rows - dst->y : src_h;
    int c0 = dst->x < 0 ? -dst->x : 0;
    int c1 = dst->x + src_w > (int)g->width ? (int)g->width - dst->x : src_w;
    if (r0 >= r1 || c0 >= c1) {
        return;
    }

    if (bm->pixel_mode == FT_PIXEL_MODE_LCD || bm->pixel_mode == FT_PIXEL_MODE_LCD_V) {
        if (!g->has_subpx_ink) {
            wui_tk_glyph_subpx_plane(g);
        }
        if (g->has_subpx_ink && g->subpx) {
            blit_direct_lcd(g, bm, bgr, dst->x, dst->y, r0, r1, c0, c1);
            return;
        }
    }

    if (bm->pixel_mode == FT_PIXEL_MODE_GRAY &&
        (bm->num_grays == 256 || bm->num_grays <= 1)) {
        blit_direct_gray(g, bm, dst->x, dst->y, r0, r1, c0, c1);
        return;
    }

    if (bm->pixel_mode == FT_PIXEL_MODE_BGRA) {
        for (int r = r0; r < r1; r++) {
            int y = dst->y + r;
            const uint8_t *src_row = ft_bitmap_row(bm, r);
            uint32_t *dst_row = wui_tk_glyph_color_at(g, y, 0);
            uint64_t *masks = wui_tk_glyph_mask(g, y);
            int cur_w = (dst->x + c0) >> 6;
            uint64_t word_mask = masks[cur_w];
            for (int c = c0; c < c1; c++) {
                int x = dst->x + c;
                int w = x >> 6;
                if (w != cur_w) {
                    masks[cur_w] = word_mask;
                    cur_w = w;
                    word_mask = masks[cur_w];
                }
                uint32_t px;
                memcpy(&px, src_row + (size_t)c * 4u, sizeof(px));
                if (px >> 24) {
                    dst_row[x] = px;
                    word_mask |= UINT64_C(1) << (x & 63);
                }
            }
            masks[cur_w] = word_mask;
        }
        return;
    }

    bool is_lcd_v = bm->pixel_mode == FT_PIXEL_MODE_LCD_V;
    for (int r = r0; r < r1; r++) {
        int y = dst->y + r;
        const uint8_t *src_row = ft_bitmap_row(bm, is_lcd_v ? r * 3 + 1 : r);
        uint8_t *alpha = g->alpha[y];
        uint64_t *masks = wui_tk_glyph_mask(g, y);
        int cur_w = (dst->x + c0) >> 6;
        uint64_t word_mask = masks[cur_w];
        for (int c = c0; c < c1; c++) {
            int x = dst->x + c;
            int w = x >> 6;
            if (w != cur_w) {
                masks[cur_w] = word_mask;
                cur_w = w;
                word_mask = masks[cur_w];
            }
            uint8_t a = is_lcd_v ? ft_lcdv_luma(bm, r, (unsigned int)c)
                                 : ft_bitmap_alpha(bm, src_row, (unsigned int)c);
            uint8_t da = alpha[x];
            uint8_t na = a > da ? a : da;
            alpha[x] = na;
            word_mask |= (uint64_t)(na != 0u) << (x & 63);
        }
        masks[cur_w] = word_mask;
    }
}

static void
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
blit_scaled(wui_tk_glyph *g, const FT_Bitmap *bm, const wui_tk_font_box *dst, bool bgr) {
    int sw = wui_tk_ft_bitmap_width(bm), sh = wui_tk_ft_bitmap_height(bm);
    bool color = bm->pixel_mode == FT_PIXEL_MODE_BGRA;
    bool is_lcd = bm->pixel_mode == FT_PIXEL_MODE_LCD || bm->pixel_mode == FT_PIXEL_MODE_LCD_V;

    if (is_lcd && !g->has_subpx_ink) {
        wui_tk_glyph_subpx_plane(g);
    }

    int rows = wui_tk_glyph_rows(g);
    for (int r = 0; r < dst->h; r++) {
        int y = dst->y + r;
        if (y < 0 || y >= rows) {
            continue;
        }
        unsigned sy, sy_end;
        ft_bitmap_span(r, sh, dst->h, &sy, &sy_end);

        for (int c = 0; c < dst->w; c++) {
            int x = dst->x + c;
            if (x < 0 || x >= (int)g->width) {
                continue;
            }
            unsigned sx, sx_end;
            ft_bitmap_span(c, sw, dst->w, &sx, &sx_end);

            if (color) {
                uint32_t pixel = ft_bitmap_color_box(bm, sx, sy, sx_end, sy_end);
                if (!(pixel >> 24)) continue;
                *wui_tk_glyph_color_at(g, y, x) = pixel;
                wui_tk_glyph_mark(g, y, x);
            } else if (is_lcd && g->has_subpx_ink && g->subpx) {
                uint64_t sum_r = 0u, sum_g = 0u, sum_b = 0u, count = 0u;
                for (unsigned yy = sy; yy < sy_end; yy++) {
                    const struct ft_lcd_row row = ft_lcd_row_at(bm, yy, bgr);
                    for (unsigned xx = sx; xx < sx_end; xx++) {
                        size_t i = (size_t)xx * row.step;
                        sum_r += row.r[i];
                        sum_g += row.g[i];
                        sum_b += row.b[i];
                        count++;
                    }
                }
                if (!count) {
                    continue;
                }
                uint8_t sr = (uint8_t)(sum_r / count);
                uint8_t sg = (uint8_t)(sum_g / count);
                uint8_t sb = (uint8_t)(sum_b / count);
                if (sr > g->subpx[y][x * 3 + 0]) g->subpx[y][x * 3 + 0] = sr;
                if (sg > g->subpx[y][x * 3 + 1]) g->subpx[y][x * 3 + 1] = sg;
                if (sb > g->subpx[y][x * 3 + 2]) g->subpx[y][x * 3 + 2] = sb;
                uint8_t a = ft_subpx_luma(sr, sg, sb);
                if (a == 0u && (sr || sg || sb)) {
                    a = 1u;
                }
                if (a > g->alpha[y][x]) {
                    g->alpha[y][x] = a;
                }
                if (g->alpha[y][x]) {
                    wui_tk_glyph_mark(g, y, x);
                }
            } else {
                uint8_t a = ft_bitmap_alpha_box(bm, sx, sy, sx_end, sy_end);
                if (a > g->alpha[y][x]) {
                    g->alpha[y][x] = a;
                }
                if (g->alpha[y][x]) {
                    wui_tk_glyph_mark(g, y, x);
                }
            }
        }
    }
}

void wui_tk_ft_blit_bitmap(wui_tk_glyph *g, const FT_Bitmap *bm, const wui_tk_font_box *dst, bool bgr) {
    int w = wui_tk_ft_bitmap_width(bm);
    int h = wui_tk_ft_bitmap_height(bm);
    if (dst->w <= 0 || dst->h <= 0 || w <= 0 || h <= 0) {
        return;
    }
    if (WUI_TK_EXPECT(dst->w == w && dst->h == h, 1)) {
        blit_direct(g, bm, dst, bgr);
    } else {
        blit_scaled(g, bm, dst, bgr);
    }
}
