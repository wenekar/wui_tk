/* Cell-aligned box drawing, block elements, legacy computing symbols, Powerline symbols,
 * and 5x7 / box fallbacks. */

#include "font/font5x7.h"
#include "font/internal/cell_font.h"

#include <math.h>
#include <string.h>

/* A cell-drawn symbol covers the cell of the font that the thread rasterizes with. */
static inline int cell_w(void) {
    return wui_tk_font_thread_metrics.cell_w;
}

static inline int cell_h(void) {
    return wui_tk_font_thread_metrics.cell_h;
}

static void glyph_paint_rect(wui_tk_glyph *g, int y0, int y1, int x0, int x1, uint8_t a) {
    if (!g->alpha && !wui_tk_glyph_prepare(g, g->width ? g->width : (unsigned)cell_w(), (unsigned)cell_h())) {
        return;
    }
    if (x1 > (int)g->width) x1 = (int)g->width;
    if (y1 > wui_tk_glyph_rows(g)) y1 = wui_tk_glyph_rows(g);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 <= x0 || y1 <= y0) {
        return;
    }
    for (int y = y0; y < y1; y++) {
        uint64_t *m = wui_tk_glyph_mask(g, y);
        for (int w = x0 >> 6; w <= (x1 - 1) >> 6; w++) {
            int lo = w * 64 > x0 ? 0 : x0 - w * 64;
            int hi = (w + 1) * 64 < x1 ? 64 : x1 - w * 64;
            m[w] |= (hi - lo == 64 ? ~UINT64_C(0)
                                   : ((UINT64_C(1) << (hi - lo)) - 1u)) << lo;
        }
        memset(&g->alpha[y][x0], a, (size_t)(x1 - x0));
    }
}

static int cut(int extent, int k, int n) {
    return (int)(((long)extent * k + n / 2) / n);
}

static int thin_stroke(void) {
    int t = cell_h() / 16;
    return t < 1 ? 1 : t;
}

static double arm_centre(int extent, int thin) {
    return (extent - thin) / 2 + thin / 2.0;
}

static bool on_stroke(double d, int thin) {
    return 2.0 * d <= (double)thin;
}

static void fill_mosaic(wui_tk_glyph *g, unsigned mask, int cols, int rows, int inset) {
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            if (!(mask & (1u << (r * cols + c)))) {
                continue;
            }
            glyph_paint_rect(g, cut(cell_h(), r, rows) + inset,
                             cut(cell_h(), r + 1, rows) - inset,
                             cut(cell_w(), c, cols) + inset,
                             cut(cell_w(), c + 1, cols) - inset, 255u);
        }
    }
}

static int mosaic_inset(int cols, int rows) {
    return cell_w() / cols >= 3 && cell_h() / rows >= 3 ? 1 : 0;
}

static unsigned nth_mosaic_mask(unsigned index, const uint8_t *absent, int n_absent) {
    for (unsigned mask = 0u, seen = 0u; mask < 256u; mask++) {
        bool skip = false;
        for (int i = 0; i < n_absent; i++) {
            if (absent[i] == mask) {
                skip = true;
            }
        }
        if (skip) {
            continue;
        }
        if (seen++ == index) {
            return mask;
        }
    }
    return 0u;
}

static const uint8_t sextants_absent[] = { 0, 21, 42, 63 };

static const uint8_t octants_absent[] = {
    0, 1, 2, 3, 5, 10, 15, 20, 40, 63, 64, 80, 85, 90,
    95, 128, 160, 165, 170, 175, 192, 240, 245, 250, 252, 255
};

enum { QUAD_UL = 1, QUAD_UR = 2, QUAD_LL = 4, QUAD_LR = 8 };
enum { EDGE_TOP, EDGE_RIGHT, EDGE_BOTTOM, EDGE_LEFT };

static void fill_edge_triangle(wui_tk_glyph *g, int edge, uint8_t a) {
    int H = cell_h(), W = cell_w();

    if (edge == EDGE_LEFT || edge == EDGE_RIGHT) {
        for (int y = 0; y < H; y++) {
            int off = 2 * y + 1 - H;
            if (off < 0) off = -off;
            int w = (W * (H - off) + 2 * H - 1) / (2 * H);
            if (edge == EDGE_LEFT) {
                glyph_paint_rect(g, y, y + 1, 0, w, a);
            } else {
                glyph_paint_rect(g, y, y + 1, W - w, W, a);
            }
        }
    } else {
        for (int x = 0; x < W; x++) {
            int off = 2 * x + 1 - W;
            if (off < 0) off = -off;
            int h = (H * (W - off) + 2 * W - 1) / (2 * W);
            if (edge == EDGE_TOP) {
                glyph_paint_rect(g, 0, h, x, x + 1, a);
            } else {
                glyph_paint_rect(g, H - h, H, x, x + 1, a);
            }
        }
    }
}

static void fill_corner_triangle(wui_tk_glyph *g, int corner, uint8_t a) {
    int H = cell_h(), W = cell_w();

    for (int y = 0; y < H; y++) {
        bool upper = (corner == QUAD_UL || corner == QUAD_UR);
        int w = (W * (upper ? H - y : y + 1) + H - 1) / H;
        if (corner == QUAD_UL || corner == QUAD_LL) {
            glyph_paint_rect(g, y, y + 1, 0, w, a);
        } else {
            glyph_paint_rect(g, y, y + 1, W - w, W, a);
        }
    }
}

static void fill_hatch(wui_tk_glyph *g, bool falling) {
    int H = cell_h(), W = cell_w();
    int period = W / 2 < 2 ? 2 : W / 2;

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int along = falling ? x - y * W / H : x + y * W / H;
            int band = (along % (2 * period) + 2 * period) % (2 * period);
            if (band < period) {
                glyph_paint_rect(g, y, y + 1, x, x + 1, 255u);
            }
        }
    }
}

static bool draw_block(uint32_t cp, wui_tk_glyph *g) {
    int H = cell_h(), W = cell_w();

    switch (cp) {
    case 0x2580u: glyph_paint_rect(g, 0, cut(H, 1, 2), 0, W, 255u); return true;
    case 0x2588u: glyph_paint_rect(g, 0, H, 0, W, 255u); return true;
    case 0x2590u: glyph_paint_rect(g, 0, H, cut(W, 1, 2), W, 255u); return true;
    case 0x2594u: glyph_paint_rect(g, 0, cut(H, 1, 8), 0, W, 255u); return true;
    case 0x2595u: glyph_paint_rect(g, 0, H, cut(W, 7, 8), W, 255u); return true;
    default: break;
    }

    if (cp >= 0x2581u && cp <= 0x2587u) {
        glyph_paint_rect(g, cut(H, 8 - (int)(cp - 0x2580u), 8), H, 0, W, 255u);
        return true;
    }

    if (cp >= 0x2589u && cp <= 0x258Fu) {
        glyph_paint_rect(g, 0, H, 0, cut(W, 8 - (int)(cp - 0x2588u), 8), 255u);
        return true;
    }

    if (cp >= 0x2591u && cp <= 0x2593u) {
        glyph_paint_rect(g, 0, H, 0, W, (uint8_t)((cp - 0x2590u) * 64u));
        return true;
    }
    if (cp >= 0x2596u && cp <= 0x259Fu) {
        static const uint8_t quadrants[] = {
            QUAD_LL, QUAD_LR, QUAD_UL,
            QUAD_UL | QUAD_LL | QUAD_LR, QUAD_UL | QUAD_LR,
            QUAD_UL | QUAD_UR | QUAD_LL, QUAD_UL | QUAD_UR | QUAD_LR,
            QUAD_UR, QUAD_UR | QUAD_LL, QUAD_UR | QUAD_LL | QUAD_LR
        };
        fill_mosaic(g, quadrants[cp - 0x2596u], 2, 2, 0);
        return true;
    }
    return false;
}

static void eighth_col(wui_tk_glyph *g, int k) {
    glyph_paint_rect(g, 0, cell_h(),
                     cut(cell_w(), k - 1, 8), cut(cell_w(), k, 8), 255u);
}

static void eighth_row(wui_tk_glyph *g, int k) {
    glyph_paint_rect(g, cut(cell_h(), k - 1, 8), cut(cell_h(), k, 8),
                     0, cell_w(), 255u);
}

static bool draw_legacy_computing_symbol(uint32_t cp, wui_tk_glyph *g) {
    int H = cell_h(), W = cell_w();
    static const int part_eighths[] = { 2, 3, 5, 6, 7 };

    if (cp >= 0x1FB00u && cp <= 0x1FB3Bu) {
        fill_mosaic(g, nth_mosaic_mask(cp - 0x1FB00u, sextants_absent,
                                       (int)sizeof(sextants_absent)), 2, 3, 0);
        return true;
    }

    if (cp >= 0x1FB68u && cp <= 0x1FB6Bu) {
        static const int omitted[] = { EDGE_LEFT, EDGE_TOP, EDGE_RIGHT, EDGE_BOTTOM };
        for (int edge = EDGE_TOP; edge <= EDGE_LEFT; edge++) {
            if (edge != omitted[cp - 0x1FB68u]) {
                fill_edge_triangle(g, edge, 255u);
            }
        }
        return true;
    }

    if (cp >= 0x1FB6Cu && cp <= 0x1FB6Fu) {
        static const int edges[] = { EDGE_LEFT, EDGE_TOP, EDGE_RIGHT, EDGE_BOTTOM };
        fill_edge_triangle(g, edges[cp - 0x1FB6Cu], 255u);
        return true;
    }

    if (cp >= 0x1FB70u && cp <= 0x1FB75u) {
        eighth_col(g, (int)(cp - 0x1FB70u) + 2);
        return true;
    }

    if (cp >= 0x1FB76u && cp <= 0x1FB7Bu) {
        eighth_row(g, (int)(cp - 0x1FB76u) + 2);
        return true;
    }

    if (cp >= 0x1FB82u && cp <= 0x1FB86u) {
        glyph_paint_rect(g, 0, cut(H, part_eighths[cp - 0x1FB82u], 8), 0, W, 255u);
        return true;
    }
    if (cp >= 0x1FB87u && cp <= 0x1FB8Bu) {
        glyph_paint_rect(g, 0, H, cut(W, 8 - part_eighths[cp - 0x1FB87u], 8), W, 255u);
        return true;
    }

    if (cp >= 0x1FB9Cu && cp <= 0x1FB9Fu) {
        static const int corners[] = { QUAD_UL, QUAD_UR, QUAD_LR, QUAD_LL };
        fill_corner_triangle(g, corners[cp - 0x1FB9Cu], 128u);
        return true;
    }

    switch (cp) {
    case 0x1FB7Cu: eighth_col(g, 1); eighth_row(g, 8); return true;
    case 0x1FB7Du: eighth_col(g, 1); eighth_row(g, 1); return true;
    case 0x1FB7Eu: eighth_col(g, 8); eighth_row(g, 1); return true;
    case 0x1FB7Fu: eighth_col(g, 8); eighth_row(g, 8); return true;
    case 0x1FB80u: eighth_row(g, 1); eighth_row(g, 8); return true;
    case 0x1FB81u:
        eighth_row(g, 1); eighth_row(g, 3);
        eighth_row(g, 5); eighth_row(g, 8);
        return true;
    case 0x1FB8Cu: glyph_paint_rect(g, 0, H, 0, cut(W, 1, 2), 128u); return true;
    case 0x1FB8Du: glyph_paint_rect(g, 0, H, cut(W, 1, 2), W, 128u); return true;
    case 0x1FB8Eu: glyph_paint_rect(g, 0, cut(H, 1, 2), 0, W, 128u); return true;
    case 0x1FB8Fu: glyph_paint_rect(g, cut(H, 1, 2), H, 0, W, 128u); return true;

    case 0x1FB90u: glyph_paint_rect(g, 0, H, 0, W, 128u); return true;
    case 0x1FB91u:
        glyph_paint_rect(g, 0, cut(H, 1, 2), 0, W, 255u);
        glyph_paint_rect(g, cut(H, 1, 2), H, 0, W, 128u);
        return true;
    case 0x1FB92u:
        glyph_paint_rect(g, 0, cut(H, 1, 2), 0, W, 128u);
        glyph_paint_rect(g, cut(H, 1, 2), H, 0, W, 255u);
        return true;
    case 0x1FB94u:
        glyph_paint_rect(g, 0, H, 0, cut(W, 1, 2), 128u);
        glyph_paint_rect(g, 0, H, cut(W, 1, 2), W, 255u);
        return true;
    case 0x1FB95u: fill_mosaic(g, 0x9999u, 4, 4, 0); return true;
    case 0x1FB96u: fill_mosaic(g, 0x6666u, 4, 4, 0); return true;
    case 0x1FB97u:
        glyph_paint_rect(g, cut(H, 1, 4), cut(H, 2, 4), 0, W, 255u);
        glyph_paint_rect(g, cut(H, 3, 4), H, 0, W, 255u);
        return true;
    case 0x1FB98u: fill_hatch(g, true); return true;
    case 0x1FB99u: fill_hatch(g, false); return true;
    case 0x1FB9Au:
        fill_edge_triangle(g, EDGE_TOP, 255u);
        fill_edge_triangle(g, EDGE_BOTTOM, 255u);
        return true;
    case 0x1FB9Bu:
        fill_edge_triangle(g, EDGE_LEFT, 255u);
        fill_edge_triangle(g, EDGE_RIGHT, 255u);
        return true;
    default: break;
    }
    return false;
}

static bool draw_legacy_supplement_symbol(uint32_t cp, wui_tk_glyph *g) {
    if (cp >= 0x1CC21u && cp <= 0x1CC2Fu) {
        fill_mosaic(g, cp - 0x1CC20u, 2, 2, mosaic_inset(2, 2));
        return true;
    }
    if (cp >= 0x1CE51u && cp <= 0x1CE8Fu) {
        fill_mosaic(g, cp - 0x1CE50u, 2, 3, mosaic_inset(2, 3));
        return true;
    }
    if (cp >= 0x1CD00u && cp <= 0x1CDE5u) {
        fill_mosaic(g, nth_mosaic_mask(cp - 0x1CD00u, octants_absent,
                                       (int)sizeof(octants_absent)), 2, 4, 0);
        return true;
    }
    return false;
}

enum { ARM_NONE = 0, ARM_LIGHT = 1, ARM_HEAVY = 2, ARM_DOUBLE = 3 };
enum { DIR_UP, DIR_DOWN, DIR_LEFT, DIR_RIGHT };

static const uint8_t box_weights[0x80] = {
    0x50, 0xA0, 0x05, 0x0A, 0x50, 0xA0, 0x05, 0x0A,
    0x50, 0xA0, 0x05, 0x0A, 0x44, 0x84, 0x48, 0x88,
    0x14, 0x24, 0x18, 0x28, 0x41, 0x81, 0x42, 0x82,
    0x11, 0x21, 0x12, 0x22, 0x45, 0x85, 0x46, 0x49,
    0x4A, 0x86, 0x89, 0x8A, 0x15, 0x25, 0x16, 0x19,
    0x1A, 0x26, 0x29, 0x2A, 0x54, 0x64, 0x94, 0xA4,
    0x58, 0x68, 0x98, 0xA8, 0x51, 0x61, 0x91, 0xA1,
    0x52, 0x62, 0x92, 0xA2, 0x55, 0x65, 0x95, 0xA5,
    0x56, 0x59, 0x5A, 0x66, 0x96, 0x69, 0x99, 0xA6,
    0xA9, 0x6A, 0x9A, 0xAA, 0x50, 0xA0, 0x05, 0x0A,
    0xF0, 0x0F, 0xC4, 0x4C, 0xCC, 0x34, 0x1C, 0x3C,
    0xC1, 0x43, 0xC3, 0x31, 0x13, 0x33, 0xC5, 0x4F,
    0xCF, 0x35, 0x1F, 0x3F, 0xF4, 0x5C, 0xFC, 0xF1,
    0x53, 0xF3, 0xF5, 0x5F, 0xFF, 0x44, 0x14, 0x11,
    0x41, 0x00, 0x00, 0x00, 0x10, 0x01, 0x40, 0x04,
    0x20, 0x02, 0x80, 0x08, 0x90, 0x09, 0x60, 0x06
};

static void draw_dashes(wui_tk_glyph *g, bool vertical, int marks, int t) {
    int extent = vertical ? cell_h() : cell_w();
    int lo = (vertical ? cell_w() - t : cell_h() - t) / 2, hi = lo + t;
    int pieces = 2 * marks - 1;

    for (int m = 0; m < marks; m++) {
        int a = cut(extent, 2 * m, pieces), b = cut(extent, 2 * m + 1, pieces);
        if (vertical) {
            glyph_paint_rect(g, a, b, lo, hi, 255u);
        } else {
            glyph_paint_rect(g, lo, hi, a, b, 255u);
        }
    }
}

static void draw_box_single(wui_tk_glyph *g, const int *arm, int thin) {
    int H = cell_h(), W = cell_w();
    int heavy = 2 * thin;
    int across = arm[DIR_LEFT] > arm[DIR_RIGHT] ? arm[DIR_LEFT] : arm[DIR_RIGHT];
    int along = arm[DIR_UP] > arm[DIR_DOWN] ? arm[DIR_UP] : arm[DIR_DOWN];
    int hy0 = (H - (across == ARM_HEAVY ? heavy : thin)) / 2;
    int hy1 = hy0 + (across == ARM_HEAVY ? heavy : thin);
    int vx0 = (W - (along == ARM_HEAVY ? heavy : thin)) / 2;
    int vx1 = vx0 + (along == ARM_HEAVY ? heavy : thin);

    for (int d = DIR_UP; d <= DIR_RIGHT; d++) {
        if (!arm[d]) {
            continue;
        }
        int t = arm[d] == ARM_HEAVY ? heavy : thin;
        bool vertical = (d == DIR_UP || d == DIR_DOWN);
        int lo = (vertical ? W - t : H - t) / 2, hi = lo + t;
        switch (d) {
        case DIR_UP:    glyph_paint_rect(g, 0, hy1, lo, hi, 255u); break;
        case DIR_DOWN:  glyph_paint_rect(g, hy0, H, lo, hi, 255u); break;
        case DIR_LEFT:  glyph_paint_rect(g, lo, hi, 0, vx1, 255u); break;
        case DIR_RIGHT: glyph_paint_rect(g, lo, hi, vx0, W, 255u); break;
        default: break;
        }
    }
}

static void draw_arc(wui_tk_glyph *g, bool down, bool right, int thin) {
    int H = cell_h(), W = cell_w();
    double cy = arm_centre(H, thin), cx = arm_centre(W, thin);
    double sy = down ? 1.0 : -1.0, sx = right ? 1.0 : -1.0;
    double room_y = down ? H - cy : cy, room_x = right ? W - cx : cx;
    double r = room_y < room_x ? room_y : room_x;

    double oy = cy + sy * r, ox = cx + sx * r;

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            double py = y + 0.5, px = x + 0.5, d;
            if (sy * (py - oy) <= 0.0 && sx * (px - ox) <= 0.0) {
                d = fabs(hypot(py - oy, px - ox) - r);
            } else if (sy * (py - oy) > 0.0) {
                d = fabs(px - cx);
            } else {
                d = fabs(py - cy);
            }
            if (on_stroke(d, thin)) {
                glyph_paint_rect(g, y, y + 1, x, x + 1, 255u);
            }
        }
    }
}

static void draw_diagonal(wui_tk_glyph *g, bool falling, int thin) {
    int H = cell_h(), W = cell_w();
    double len = hypot((double)H, (double)W);

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            double py = y + 0.5, px = falling ? x + 0.5 : W - (x + 0.5);
            if (on_stroke(fabs((double)H * px - (double)W * py) / len, thin)) {
                glyph_paint_rect(g, y, y + 1, x, x + 1, 255u);
            }
        }
    }
}

static bool draw_box_double(uint32_t cp, wui_tk_glyph *g, int thin) {
    static const uint8_t offset[] = {
        0, 2, 4, 7, 10, 14, 17, 20, 24, 27, 30, 34, 37, 40, 44,
        47, 50, 55, 58, 61, 66, 69, 72, 77, 80, 83, 88, 91, 94, 102
    };
    static const uint16_t glyph[] = {
        0x21a, 0x22c, 0x688, 0xb08, 0x39a, 0x3ac, 0xf8a, 0x2be,
        0x68e, 0xb0e, 0x29a, 0x68a, 0x32c, 0xb0c, 0xf8a, 0xe1a,
        0xe2c, 0x68e, 0xb0e, 0xa3e, 0xa1a, 0xb0a, 0x62c, 0x68c,
        0x39a, 0x3ac, 0xfa8, 0x2be, 0x6b8, 0xb38, 0x2ac, 0x6a8,
        0x31a, 0xb18, 0xe1a, 0xe2c, 0xfa8, 0xa3e, 0x6b8, 0xb38,
        0xa2c, 0xb28, 0x61a, 0x698, 0x39a, 0x3ac, 0xf88, 0x688,
        0xb08, 0x33e, 0x688, 0x32c, 0xb0c, 0x31a, 0xb18, 0xe1a,
        0xe2c, 0xf88, 0x688, 0xb08, 0x63e, 0xb08, 0x62c, 0x68c,
        0x61a, 0x698, 0x21a, 0x22c, 0xf8d, 0x68e, 0xb0e, 0x23e,
        0x21a, 0x32c, 0xb0c, 0x62c, 0x68c, 0x21a, 0x22c, 0xf90,
        0x6b8, 0xb38, 0x23e, 0x22c, 0x31a, 0xb18, 0x61a, 0x698,
        0x21a, 0x22c, 0xf88, 0x688, 0xb08, 0x23e, 0x32c, 0xb0c,
        0x62c, 0x68c, 0x31a, 0xb18, 0x61a, 0x698
    };

    if (cp < 0x2550u || cp > 0x256Cu) {
        return false;
    }

    int y[8];
    y[0] = 0;
    y[1] = cell_h();
    y[2] = (cell_h() - 3 * thin) / 2;
    y[3] = y[2] + thin;
    y[4] = y[3] + thin;
    y[5] = y[4] + thin;
    y[6] = (cell_h() - thin) / 2;
    y[7] = y[6] + thin;

    int x[8];
    x[0] = 0;
    x[1] = cell_w();
    x[2] = (cell_w() - 3 * thin) / 2;
    x[3] = x[2] + thin;
    x[4] = x[3] + thin;
    x[5] = x[4] + thin;
    x[6] = (cell_w() - thin) / 2;
    x[7] = x[6] + thin;

    unsigned shape = cp - 0x2550u;
    for (unsigned p = offset[shape]; p < offset[shape + 1]; p++) {
        unsigned r = glyph[p];
        glyph_paint_rect(g, y[r & 7u], y[(r >> 3) & 7u],
                         x[(r >> 6) & 7u], x[(r >> 9) & 7u], 255u);
    }
    return true;
}

static bool draw_box(uint32_t cp, wui_tk_glyph *g) {
    if (cp < 0x2500u || cp > 0x257Fu) {
        return false;
    }

    int thin = thin_stroke();

    switch (cp) {
    case 0x256Du: draw_arc(g, true, true, thin); return true;
    case 0x256Eu: draw_arc(g, true, false, thin); return true;
    case 0x256Fu: draw_arc(g, false, false, thin); return true;
    case 0x2570u: draw_arc(g, false, true, thin); return true;
    case 0x2571u: draw_diagonal(g, false, thin); return true;
    case 0x2572u: draw_diagonal(g, true, thin); return true;
    case 0x2573u:
        draw_diagonal(g, true, thin);
        draw_diagonal(g, false, thin);
        return true;
    default: break;
    }
    if (draw_box_double(cp, g, thin)) {
        return true;
    }

    int marks = (cp >= 0x2504u && cp <= 0x2507u) ? 3
              : (cp >= 0x2508u && cp <= 0x250Bu) ? 4
              : (cp >= 0x254Cu && cp <= 0x254Fu) ? 2 : 0;
    if (marks) {
        int i = (int)(cp & 3u);
        draw_dashes(g, i >= 2, marks, (i & 1) ? 2 * thin : thin);
        return true;
    }

    uint8_t packed = box_weights[cp - 0x2500u];
    if (!packed) {
        return false;
    }
    const int arm[4] = {
        (packed >> (2 * DIR_UP)) & 3,
        (packed >> (2 * DIR_DOWN)) & 3,
        (packed >> (2 * DIR_LEFT)) & 3,
        (packed >> (2 * DIR_RIGHT)) & 3
    };
    draw_box_single(g, arm, thin);
    return true;
}

void wui_tk_glyph_render_5x7(uint32_t cp, wui_tk_glyph *g) {
    if (!g || cp < 32u || cp >= 127u) {
        return;
    }
    if (g->width < 7u) {
        return;
    }

    const uint8_t *bits = wui_tk_font5x7[cp - 32u];
    for (int r = 0; r < 7; r++) {
        uint16_t mask = 0u;
        for (int c = 0; c < 5; c++) {
            if ((bits[c] >> r) & 1u) {
                mask |= (uint16_t)(1u << (c + 2));
            }
        }
        for (int dy = 0; dy < 2; dy++) {
            int y = 2 + r * 2 + dy;
            if (y < wui_tk_glyph_rows(g)) {
                wui_tk_glyph_mask(g, y)[0] = mask;
                for (int c = 0; c < 5; c++) {
                    if ((bits[c] >> r) & 1u) {
                        g->alpha[y][c + 2] = 255u;
                    }
                }
            }
        }
    }
}

void wui_tk_glyph_render_unknown_box(wui_tk_glyph *g) {
    if (!g) {
        return;
    }
    int x1 = cell_w() > 2 ? cell_w() - 1 : cell_w();
    int x0 = cell_w() > 2 ? 1 : 0;
    int y0 = cell_h() / 6, y1 = cell_h() - cell_h() / 6;
    if (y1 <= y0 + 1) {
        y0 = 0;
        y1 = cell_h();
    }
    glyph_paint_rect(g, y0, y1, x0, x0 + 1, 255u);
    glyph_paint_rect(g, y0, y1, x1 - 1, x1, 255u);
    glyph_paint_rect(g, y0, y0 + 1, x0, x1, 255u);
    glyph_paint_rect(g, y1 - 1, y1, x0, x1, 255u);
    glyph_paint_rect(g, (y0 + y1) / 2 - 1, (y0 + y1) / 2 + 1,
                     (x0 + x1) / 2 - 1, (x0 + x1) / 2, 255u);
}

enum {
    PL_TRI = 0,
    PL_TRI_THIN = 1,
    PL_CIRCLE = 2,
    PL_CIRCLE_THIN = 3,
    PL_LOWER_TRI = 4,
    PL_UPPER_TRI = 5,
    PL_DIAG_THIN = 6,
    PL_TRI_INV = 7
};

static bool is_powerline_symbol(uint32_t cp) {
    return (cp >= 0xE0B0u && cp <= 0xE0BFu) || cp == 0xE0D6u || cp == 0xE0D7u;
}

static bool draw_powerline(uint32_t cp, wui_tk_glyph *g) {
    int kind;
    bool mirror = false;

    switch (cp) {
    case 0xE0B0u: kind = PL_TRI; break;
    case 0xE0B2u: kind = PL_TRI; mirror = true; break;
    case 0xE0B1u: kind = PL_TRI_THIN; break;
    case 0xE0B3u: kind = PL_TRI_THIN; mirror = true; break;
    case 0xE0B4u: kind = PL_CIRCLE; break;
    case 0xE0B6u: kind = PL_CIRCLE; mirror = true; break;
    case 0xE0B5u: kind = PL_CIRCLE_THIN; break;
    case 0xE0B7u: kind = PL_CIRCLE_THIN; mirror = true; break;
    case 0xE0B8u: kind = PL_LOWER_TRI; break;
    case 0xE0BAu: kind = PL_LOWER_TRI; mirror = true; break;
    case 0xE0BCu: kind = PL_UPPER_TRI; break;
    case 0xE0BEu: kind = PL_UPPER_TRI; mirror = true; break;
    case 0xE0B9u:
    case 0xE0BFu: kind = PL_DIAG_THIN; break;
    case 0xE0BBu:
    case 0xE0BDu: kind = PL_DIAG_THIN; mirror = true; break;
    case 0xE0D7u: kind = PL_TRI_INV; break;
    case 0xE0D6u: kind = PL_TRI_INV; mirror = true; break;
    default: return false;
    }

    int W = cell_w(), H = cell_h();
    if (W <= 0 || H <= 0) {
        return true;
    }
    if (!g->alpha && !wui_tk_glyph_prepare(g, g->width ? g->width : (unsigned)W, (unsigned)H)) {
        return true;
    }

    enum { SUBSAMPLES = 16 };
    const double dw = (double)W;
    const double dh = (double)H;
    const double ry = 0.5 * dh;
    const double t = dh / 16.0 > 1.0 ? dh / 16.0 : 1.0;
    const double tri_dx = t * hypot(2.0 * dw, dh) / dh;
    const double diag_hdx = 0.5 * t * hypot(dw, dh) / dh;
    const double rx_in = dw > t ? dw - t : 0.0;
    const double ry_in = ry > t ? ry - t : 0.0;
    const int draw_w = W < (int)g->width ? W : (int)g->width;
    const int draw_h = H < wui_tk_glyph_rows(g) ? H : wui_tk_glyph_rows(g);
    const bool v_sym = (kind == PL_TRI || kind == PL_TRI_THIN || kind == PL_CIRCLE ||
                        kind == PL_CIRCLE_THIN || kind == PL_TRI_INV) && draw_h == H;
    const int row_limit = v_sym ? (H + 1) / 2 : draw_h;

    for (int y = 0; y < row_limit; y++) {
        double x0s[SUBSAMPLES];
        double x1s[SUBSAMPLES];
        for (int s = 0; s < SUBSAMPLES; s++) {
            double ys = (double)y + ((double)s + 0.5) / (double)SUBSAMPLES;
            double dy = fabs(ys - ry);
            double x0 = 0.0, x1 = 0.0;
            switch (kind) {
            case PL_TRI:
                x0 = 0.0;
                x1 = dw * (1.0 - 2.0 * dy / dh);
                break;
            case PL_TRI_THIN: {
                double tri = dw * (1.0 - 2.0 * dy / dh);
                x0 = tri - tri_dx;
                x1 = tri;
                break;
            }
            case PL_CIRCLE: {
                double u = dy / ry;
                double disc = 1.0 - u * u;
                x0 = 0.0;
                x1 = disc > 0.0 ? dw * sqrt(disc) : 0.0;
                break;
            }
            case PL_CIRCLE_THIN: {
                double u = dy / ry;
                double disc = 1.0 - u * u;
                double ell = disc > 0.0 ? dw * sqrt(disc) : 0.0;
                double ell_in = 0.0;
                if (ry_in > 0.0 && dy < ry_in) {
                    double ui = dy / ry_in;
                    double di = 1.0 - ui * ui;
                    ell_in = di > 0.0 ? rx_in * sqrt(di) : 0.0;
                }
                x0 = ell_in;
                x1 = ell;
                break;
            }
            case PL_LOWER_TRI:
                x0 = 0.0;
                x1 = dw * ys / dh;
                break;
            case PL_UPPER_TRI:
                x0 = 0.0;
                x1 = dw * (1.0 - ys / dh);
                break;
            case PL_DIAG_THIN: {
                double xm = dw * ys / dh;
                x0 = xm - diag_hdx;
                x1 = xm + diag_hdx;
                break;
            }
            case PL_TRI_INV:
                x0 = dw * (1.0 - 2.0 * dy / dh);
                x1 = dw;
                break;
            default:
                break;
            }
            if (x0 < 0.0) x0 = 0.0;
            if (x1 > dw) x1 = dw;
            if (x1 < x0) x1 = x0;
            x0s[s] = x0;
            x1s[s] = x1;
        }

        const int mirror_y = v_sym ? (H - 1 - y) : y;
        for (int x = 0; x < draw_w; x++) {
            double px0 = (double)x;
            double px1 = (double)(x + 1);
            double cov = 0.0;
            for (int s = 0; s < SUBSAMPLES; s++) {
                double lo = x0s[s] > px0 ? x0s[s] : px0;
                double hi = x1s[s] < px1 ? x1s[s] : px1;
                if (hi > lo) {
                    cov += hi - lo;
                }
            }
            int a = (int)(cov * (255.0 / (double)SUBSAMPLES) + 0.5);
            if (a <= 0) {
                continue;
            }
            if (a > 255) {
                a = 255;
            }
            int dst_x = mirror ? (W - 1 - x) : x;
            if (dst_x >= 0 && dst_x < (int)g->width) {
                g->alpha[y][dst_x] = (uint8_t)a;
                wui_tk_glyph_mark(g, y, dst_x);
                if (mirror_y != y) {
                    g->alpha[mirror_y][dst_x] = (uint8_t)a;
                    wui_tk_glyph_mark(g, mirror_y, dst_x);
                }
            }
        }
    }
    return true;
}

bool wui_tk_is_cell_aligned_symbol(uint32_t cp) {
    return (cp >= 0x2500u && cp <= 0x259Fu) ||
           is_powerline_symbol(cp) ||
           (cp >= 0x1FB00u && cp <= 0x1FB3Bu) ||
           (cp >= 0x1FB68u && cp <= 0x1FB9Fu && cp != 0x1FB93u) ||
           (cp >= 0x1CC21u && cp <= 0x1CC2Fu) ||
           (cp >= 0x1CD00u && cp <= 0x1CDE5u) ||
           (cp >= 0x1CE51u && cp <= 0x1CE8Fu);
}

bool wui_tk_draw_cell_aligned_symbol(uint32_t cp, wui_tk_glyph *g) {
    if (!g) {
        return false;
    }
    if (cp >= 0x2500u && cp <= 0x257Fu) {
        return draw_box(cp, g);
    }
    if (cp >= 0x2580u && cp <= 0x259Fu) {
        return draw_block(cp, g);
    }
    if (is_powerline_symbol(cp)) {
        return draw_powerline(cp, g);
    }
    if (cp >= 0x1FB00u && cp <= 0x1FB9Fu) {
        return draw_legacy_computing_symbol(cp, g);
    }
    if (cp >= 0x1CC00u && cp <= 0x1CE8Fu) {
        return draw_legacy_supplement_symbol(cp, g);
    }
    return false;
}
