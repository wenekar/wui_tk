/* FreeType bitmap placement, canvas sizing, and direct/scaled glyph blitting. */

#define _GNU_SOURCE
#include "font/internal/freetype.h"

#include <stdlib.h>
#include <string.h>

/* True when glyphs are drawn as cell glyphs. */
_Thread_local bool wui_tk_ft_cell_aligned = true;

static inline uint8_t subpx_luma(unsigned a, unsigned b, unsigned c) {
    return (uint8_t)((a * 77u + b * 150u + c * 29u) >> 8);
}

static inline uint8_t lcd_luma3(const uint8_t *row, unsigned int c) {
    const uint8_t *p = row + (size_t)c * 3u;
    return subpx_luma(p[0], p[1], p[2]);
}

static inline const uint8_t *bitmap_row(const FT_Bitmap *bm, int r) {
    int pitch = bm->pitch;
    size_t apitch = (size_t)(pitch < 0 ? -(int64_t)pitch : pitch);
    int y = pitch >= 0 ? r : (int)bm->rows - 1 - r;
    return bm->buffer + (size_t)y * apitch;
}

static inline uint8_t lcdv_luma(const FT_Bitmap *bm, int r, unsigned int c) {
    return subpx_luma(bitmap_row(bm, r * 3)[c],
                      bitmap_row(bm, r * 3 + 1)[c],
                      bitmap_row(bm, r * 3 + 2)[c]);
}

static inline uint8_t bitmap_alpha(const FT_Bitmap *bm, const uint8_t *row, unsigned int c) {
    switch (bm->pixel_mode) {
    case FT_PIXEL_MODE_GRAY:
        return (bm->num_grays == 256 || bm->num_grays <= 1) ? row[c]
            : (uint8_t)((unsigned int)row[c] * 255u / (unsigned int)(bm->num_grays - 1));
    case FT_PIXEL_MODE_MONO:
        return (row[c >> 3] & (0x80u >> (c & 7u))) ? 255u : 0u;
    case FT_PIXEL_MODE_GRAY2:
        return (uint8_t)(((row[c >> 2] >> (6u - 2u * (c & 3u))) & 3u) * 85u);
    case FT_PIXEL_MODE_GRAY4:
        return (uint8_t)(((row[c >> 1] >> ((c & 1u) ? 0u : 4u)) & 15u) * 17u);
    case FT_PIXEL_MODE_LCD:
        return lcd_luma3(row, c);
    default:
        return 0u;
    }
}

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
        box.w = (w * rows / h > 0) ? (w * rows / h) : 1;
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
        ink->w = (ink->w * max_span / span) < 1 ? 1 : ink->w * max_span / span;
        ink->h = (ink->h * max_span / span) < 1 ? 1 : ink->h * max_span / span;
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
            int lo = i * 64 + __builtin_ctzll(m[i]);
            int hi = i * 64 + 63 - __builtin_clzll(m[i]);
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

static void blit_direct(wui_tk_glyph *g, const FT_Bitmap *bm, const wui_tk_font_box *dst) {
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

    bool color = bm->pixel_mode == FT_PIXEL_MODE_BGRA;
    bool is_lcd_v = bm->pixel_mode == FT_PIXEL_MODE_LCD_V;
    bool is_lcd = bm->pixel_mode == FT_PIXEL_MODE_LCD;

    if (is_lcd && !g->has_subpx_ink) {
        wui_tk_glyph_subpx_plane(g);
    }

    for (int r = r0; r < r1; r++) {
        int y = dst->y + r;
        const uint8_t *src_row = bitmap_row(bm, is_lcd_v ? r * 3 + 1 : r);

        if (color) {
            for (int c = c0; c < c1; c++) {
                uint32_t px;
                memcpy(&px, src_row + (size_t)c * 4u, sizeof(px));
                if (px >> 24) {
                    *wui_tk_glyph_color_at(g, y, dst->x + c) = px;
                    wui_tk_glyph_mark(g, y, dst->x + c);
                }
            }
            continue;
        }

        if (is_lcd && g->has_subpx_ink && g->subpx) {
            uint8_t *alpha = g->alpha[y];
            uint8_t *subpx_row = g->subpx[y];
            for (int c = c0; c < c1; c++) {
                const uint8_t *p = src_row + (size_t)c * 3u;
                uint8_t sr = p[0], sg = p[1], sb = p[2];
                int x = dst->x + c;
                if (sr > subpx_row[x * 3 + 0]) subpx_row[x * 3 + 0] = sr;
                if (sg > subpx_row[x * 3 + 1]) subpx_row[x * 3 + 1] = sg;
                if (sb > subpx_row[x * 3 + 2]) subpx_row[x * 3 + 2] = sb;
                uint8_t a = subpx_luma(sr, sg, sb);
                if (a == 0u && (sr || sg || sb)) {
                    a = 1u;
                }
                if (a > alpha[x]) {
                    alpha[x] = a;
                }
                if (alpha[x]) {
                    wui_tk_glyph_mark(g, y, x);
                }
            }
            continue;
        }

        uint8_t *alpha = g->alpha[y];
        for (int c = c0; c < c1; c++) {
            uint8_t a = is_lcd_v ? lcdv_luma(bm, r, (unsigned int)c)
                                 : bitmap_alpha(bm, src_row, (unsigned int)c);
            int x = dst->x + c;
            if (a > alpha[x]) {
                alpha[x] = a;
            }
            if (alpha[x]) {
                wui_tk_glyph_mark(g, y, x);
            }
        }
    }
}

static void blit_scaled(wui_tk_glyph *g, const FT_Bitmap *bm, const wui_tk_font_box *dst) {
    int sw = wui_tk_ft_bitmap_width(bm), sh = wui_tk_ft_bitmap_height(bm);
    bool color = bm->pixel_mode == FT_PIXEL_MODE_BGRA;
    bool is_lcd_v = bm->pixel_mode == FT_PIXEL_MODE_LCD_V;
    bool is_lcd = bm->pixel_mode == FT_PIXEL_MODE_LCD;

    if (is_lcd && !g->has_subpx_ink) {
        wui_tk_glyph_subpx_plane(g);
    }

    int rows = wui_tk_glyph_rows(g);
    for (int r = 0; r < dst->h; r++) {
        int y = dst->y + r;
        if (y < 0 || y >= rows) {
            continue;
        }
        int sy = r * sh / dst->h, sy_end = (r + 1) * sh / dst->h;
        if (sy_end <= sy) sy_end = sy + 1;
        if (sy_end > sh) sy_end = sh;

        for (int c = 0; c < dst->w; c++) {
            int x = dst->x + c;
            if (x < 0 || x >= (int)g->width) {
                continue;
            }
            int sx = c * sw / dst->w, sx_end = (c + 1) * sw / dst->w;
            if (sx_end <= sx) sx_end = sx + 1;
            if (sx_end > sw) sx_end = sw;

            if (color) {
                unsigned sum[4] = { 0u, 0u, 0u, 0u }, count = 0u;
                for (int yy = sy; yy < sy_end; yy++) {
                    const uint8_t *row = bitmap_row(bm, yy);
                    for (int xx = sx; xx < sx_end; xx++) {
                        for (int k = 0; k < 4; k++) {
                            sum[k] += row[xx * 4 + k];
                        }
                        count++;
                    }
                }
                if (!count) {
                    continue;
                }
                uint8_t a = (uint8_t)(sum[3] / count);
                if (!a) {
                    continue;
                }
                uint8_t b = (uint8_t)(sum[0] / count);
                uint8_t gg = (uint8_t)(sum[1] / count);
                uint8_t rr = (uint8_t)(sum[2] / count);
                *wui_tk_glyph_color_at(g, y, x) = ((uint32_t)a << 24) |
                    ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | b;
                wui_tk_glyph_mark(g, y, x);
            } else if (is_lcd && g->has_subpx_ink && g->subpx) {
                unsigned sum_r = 0u, sum_g = 0u, sum_b = 0u, count = 0u;
                for (int yy = sy; yy < sy_end; yy++) {
                    const uint8_t *row = bitmap_row(bm, yy);
                    for (int xx = sx; xx < sx_end; xx++) {
                        const uint8_t *p = row + (size_t)xx * 3u;
                        sum_r += p[0];
                        sum_g += p[1];
                        sum_b += p[2];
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
                uint8_t a = subpx_luma(sr, sg, sb);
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
                unsigned sum = 0u, count = 0u;
                for (int yy = sy; yy < sy_end; yy++) {
                    const uint8_t *row = bitmap_row(bm, yy);
                    for (int xx = sx; xx < sx_end; xx++) {
                        sum += is_lcd_v ? lcdv_luma(bm, yy, (unsigned int)xx)
                                        : bitmap_alpha(bm, row, (unsigned int)xx);
                        count++;
                    }
                }
                if (!count) {
                    continue;
                }
                uint8_t a = (uint8_t)(sum / count);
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

void wui_tk_ft_blit_bitmap(wui_tk_glyph *g, const FT_Bitmap *bm, const wui_tk_font_box *dst) {
    int w = wui_tk_ft_bitmap_width(bm);
    int h = wui_tk_ft_bitmap_height(bm);
    if (dst->w <= 0 || dst->h <= 0 || w == 0 || h == 0) {
        return;
    }
    if (dst->w == w && dst->h == h) {
        blit_direct(g, bm, dst);
    } else {
        blit_scaled(g, bm, dst);
    }
}
