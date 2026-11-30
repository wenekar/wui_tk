/* Internal two-pass CPU grid row rasterizer adapted from wsap-framework. */

#include "render/cpu/raster.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "render/cpu/cell_cache.h"
#include "render/cpu/decor.h"
#include "render/cpu/isa.h"
#include "render/cpu/kernels.h"
#include "render/cpu/pair_lut.h"
#include "render/internal/grid_walk.h"
#include "font/internal/cell_font.h"
#include "wui_tk/geom.h"
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define L0_ID_BITS \
    ((uint64_t)(WUI_TK_CELL_CACHE_L0_CPS - 1) | ((uint64_t)WUI_TK_FONT_STYLE_VARIANT_MASK << 32))

#define COV_CHUNK 256

enum glyph_kind {
    KIND_ALPHA = WUI_TK_RASTER_SPILL_ALPHA,
    KIND_SUBPX = WUI_TK_RASTER_SPILL_SUBPX,
    KIND_COLOR = WUI_TK_RASTER_SPILL_COLOR,
};

struct ink {
    int lo, hi;
    int y0, y1;
    enum glyph_kind kind;
};

struct row_ctx {
    struct wui_tk_raster_worker *w;
    uint32_t *row;
    size_t stride;
    uint64_t font_version;
    struct wui_tk_cell_class *klass;
    struct wui_tk_cell_cache_worker *cache;
    const struct wui_tk_cell_l0 *l0;
    const struct wui_tk_decor_set *decor;

    int cw, ch;
    int cell_w;
    wui_tk_grid_line_size line_size;
    int x0, x1;
    int area, width;
    int reach;
    int run_x0, run_x1;
    uint32_t run_bg;
    uint32_t l0_fg, l0_bg;
    uint32_t margin;
    uint32_t cursor;

    _Alignas(64) uint8_t tmp[3 * COV_CHUNK];
    bool double_w;
    bool preserve_background;
};

WUI_TK_STATIC_ASSERT(offsetof(struct row_ctx, tmp) % 64 == 0,
                     "row_ctx tmp buffer aligns on a 64-byte boundary");

static inline int glyph_rows(const wui_tk_glyph *g, int ch) {
    int rows = g->height ? (int)g->height : ch;
    return rows < ch ? rows : ch;
}

static inline WUI_TK_ALWAYS_INLINE struct ink glyph_ink(const wui_tk_glyph *g, int ch) {
    struct ink k = { .lo = INT_MAX, .hi = INT_MIN };
    if (!g || !g->width || !g->row_masks || (g->has_color && !g->color)) {
        return (struct ink){0};
    }
    k.kind = g->has_color ? KIND_COLOR
           : (g->has_subpx_ink && g->subpx) ? KIND_SUBPX
           : KIND_ALPHA;
    int rows = glyph_rows(g, ch);
    int words = (int)g->mask_words;
    int y0 = -1, y1 = 0;
    if (words == 1) {
        uint64_t any = 0;
        for (int y = 0; y < rows; y++) {
            uint64_t m = g->row_masks[y];
            if (!m) {
                continue;
            }
            if (y0 < 0) {
                y0 = y;
            }
            y1 = y + 1;
            any |= m;
        }
        if (any) {
            k.lo = __builtin_ctzll(any);
            k.hi = 64 - __builtin_clzll(any);
        }
    } else {
        for (int y = 0; y < rows; y++) {
            const uint64_t *m = wui_tk_glyph_mask(g, y);
            bool inked = false;
            for (int i = 0; i < words; i++) {
                if (!m[i]) {
                    continue;
                }
                inked = true;
                int lo = i * 64 + __builtin_ctzll(m[i]);
                int hi = i * 64 + 64 - __builtin_clzll(m[i]);
                if (lo < k.lo) {
                    k.lo = lo;
                }
                if (hi > k.hi) {
                    k.hi = hi;
                }
            }
            if (!inked) {
                continue;
            }
            if (y0 < 0) {
                y0 = y;
            }
            y1 = y + 1;
        }
    }
    if (y0 < 0) {
        return (struct ink){0};
    }
    if (k.hi > (int)g->width) {
        k.hi = (int)g->width;
    }
    if (k.lo >= k.hi) {
        return (struct ink){0};
    }
    k.y0 = y0;
    k.y1 = y1;
    return k;
}

typedef void (*run_fill_fn)(const struct row_ctx *c, int a, int b, uint32_t bg);

static inline WUI_TK_ALWAYS_INLINE void run_fill_body(
    int isa, const struct row_ctx *c, int a, int b, uint32_t bg) {
    uint32_t *p = c->row + a;
    if (a == 0 && b == c->width && c->stride == (size_t)c->width) {
        wui_tk_kernel_fill(isa, p, c->ch * c->width, bg);
        return;
    }
    for (int y = 0; y < c->ch; y++) {
        wui_tk_kernel_fill(isa, p + (size_t)y * c->stride, b - a, bg);
    }
}

static inline WUI_TK_ALWAYS_INLINE void run_flush(struct row_ctx *c, run_fill_fn fill) {
    if (c->run_x1 < 0) {
        return;
    }
    int a = wui_tk_max_i32(c->run_x0, c->x0);
    int b = wui_tk_min_i32(c->run_x1, c->x1);
    c->run_x0 = c->run_x1 = -1;
    if (a < b) {
        fill(c, a, b, c->run_bg);
    }
}

static inline WUI_TK_ALWAYS_INLINE void run_add(
    struct row_ctx *c, int x0, int x1, uint32_t bg, run_fill_fn fill) {
    if (c->preserve_background) {
        return;
    }
    if (c->run_x1 == x0 && c->run_bg == bg) {
        c->run_x1 = x1;
        return;
    }
    run_flush(c, fill);
    c->run_x0 = x0;
    c->run_x1 = x1;
    c->run_bg = bg;
}

static inline WUI_TK_ALWAYS_INLINE void tile_blit(
    int isa, uint32_t *dst, size_t ds, const uint32_t *tile, int cw, int ch) {
    if (cw == 8) {
        int y = 0;
        for (; y + 2 <= ch; y += 2) {
            memcpy(dst + (size_t)y * ds, tile + (size_t)y * 8u, 32);
            memcpy(dst + (size_t)y * ds + ds, tile + (size_t)y * 8u + 8u, 32);
        }
        if (y < ch) {
            memcpy(dst + (size_t)y * ds, tile + (size_t)y * 8u, 32);
        }
        return;
    }
    if (cw > 8 && cw <= 16) {
        for (int y = 0; y < ch; y++) {
            const uint32_t *s = tile + (size_t)y * (size_t)cw;
            uint32_t *d = dst + (size_t)y * ds;
            memcpy(d, s, 32);
            memcpy(d + cw - 8, s + cw - 8, 32);
        }
        return;
    }
    wui_tk_kernel_blit_tile(isa, dst, ds, tile, cw, ch);
}

static inline WUI_TK_ALWAYS_INLINE void put_tile_w(
    int isa, const struct row_ctx *c, int sx0, const uint32_t *tile, int w) {
    if (sx0 >= c->x0 && sx0 + w <= c->x1) {
        tile_blit(isa, c->row + sx0, c->stride, tile, w, c->ch);
        return;
    }
    int a = wui_tk_max_i32(sx0, c->x0);
    int b = wui_tk_min_i32(sx0 + w, c->x1);
    if (a >= b) {
        return;
    }
    for (int y = 0; y < c->ch; y++) {
        memcpy(c->row + (size_t)y * c->stride + a,
               tile + (size_t)y * (size_t)w + (a - sx0),
               (size_t)(b - a) * sizeof(*tile));
    }
}

static inline WUI_TK_ALWAYS_INLINE void put_tile(
    int isa, const struct row_ctx *c, int sx0, const uint32_t *tile) {
    put_tile_w(isa, c, sx0, tile, c->cw);
}

static inline uint8_t faint_cov(uint8_t c) {
    return (uint8_t)((c + 1u) >> 1);
}

static inline WUI_TK_ALWAYS_INLINE void blend_alpha_cov(
    int isa, uint8_t *tmp, uint32_t *dst, const uint8_t *cov, int n, uint32_t fg, bool faint) {
    if (!faint) {
        wui_tk_kernel_blend_any(isa, dst, cov, n, fg);
        return;
    }
    for (int i = 0; i < n; i += COV_CHUNK) {
        int m = wui_tk_min_i32(n - i, COV_CHUNK);
        for (int j = 0; j < m; j++) {
            tmp[j] = faint_cov(cov[i + j]);
        }
        wui_tk_kernel_blend_any(isa, dst + i, tmp, m, fg);
    }
}

static inline WUI_TK_ALWAYS_INLINE void blend_subpx_cov(
    int isa, uint8_t *tmp, uint32_t *dst, const uint8_t *cov, int n, uint32_t fg, bool faint) {
    if (!faint) {
        wui_tk_kernel_blend_any_subpx(isa, dst, cov, n, fg);
        return;
    }
    for (int i = 0; i < n; i += COV_CHUNK) {
        int m = wui_tk_min_i32(n - i, COV_CHUNK);
        for (int j = 0; j < 3 * m; j++) {
            tmp[j] = faint_cov(cov[3 * i + j]);
        }
        wui_tk_kernel_blend_any_subpx(isa, dst + i, tmp, m, fg);
    }
}

static inline WUI_TK_ALWAYS_INLINE void mask_blend(
    int isa, uint32_t *dst, size_t ds, const struct wui_tk_decor_mask *m,
    int cw, uint32_t color, bool faint) {
    if (m->y0 >= m->y1) {
        return;
    }
    if (m->solid && !faint) {
        for (int y = m->y0; y < m->y1; y++) {
            wui_tk_kernel_fill(isa, dst + (size_t)y * ds, cw, color);
        }
        return;
    }
    const uint8_t *cov = faint ? m->faint : m->cov;
    for (int y = m->y0; y < m->y1; y++) {
        wui_tk_kernel_blend_any(isa, dst + (size_t)y * ds, cov + (size_t)y * (size_t)cw, cw, color);
    }
}

static inline WUI_TK_ALWAYS_INLINE void mask_blend_scaled(
    int isa, uint32_t *dst, size_t ds, const struct wui_tk_decor_mask *m,
    int cw, int cell_w, int ch, uint32_t color, bool faint, bool double_h, int y_off) {
    for (int y = 0; y < ch; y++) {
        int my = double_h ? (y_off + y) / 2 : y;
        if (my < m->y0 || my >= m->y1) {
            continue;
        }
        if (m->solid && !faint) {
            wui_tk_kernel_fill(isa, dst + (size_t)y * ds, cell_w, color);
            continue;
        }
        const uint8_t *cov = faint ? m->faint : m->cov;
        const uint8_t *src_row = cov + (size_t)my * (size_t)cw;
        uint8_t cov_exp[256];
        int n = cw < 128 ? cw : 128;
        for (int i = 0; i < n; i++) {
            cov_exp[2 * i] = src_row[i];
            cov_exp[2 * i + 1] = src_row[i];
        }
        wui_tk_kernel_blend_any(isa, dst + (size_t)y * ds, cov_exp, cell_w, color);
    }
}

static inline WUI_TK_ALWAYS_INLINE void compose(
    int isa, struct row_ctx *c, uint32_t *dst, size_t ds,
    const wui_tk_grid_cell *cell, const wui_tk_glyph *g,
    const struct ink *ink, int half) {
    const int cw = c->cw, ch = c->ch;
    const int cell_w = c->cell_w;
    const uint32_t fg = cell->fg, bg = cell->bg;
    const bool preserve = c->preserve_background;
    const uint16_t fl = cell->flags;
    const uint32_t ul = (fl & WUI_TK_CELL_UL_COLOR) ? cell->ul : fg;
    const bool faint = (fl & WUI_TK_CELL_FAINT) != 0;
    if (!preserve) {
        if (ds == (size_t)cell_w) {
            wui_tk_kernel_fill(isa, dst, cell_w * ch, bg);
        } else {
            for (int y = 0; y < ch; y++) {
                wui_tk_kernel_fill(isa, dst + (size_t)y * ds, cell_w, bg);
            }
        }
    }

    if (!c->double_w) {
        if (ink->lo < ink->hi) {
            int ox = g->x_offset - half * cw;
            int lo = wui_tk_max_i32(ink->lo, -ox);
            int hi = wui_tk_min_i32(ink->hi, cw - ox);
            if (lo < hi) {
                int n = hi - lo;
                uint32_t *d = dst + (ox + lo);
                switch (ink->kind) {
                case KIND_ALPHA: {
                    const uint32_t *lut = preserve
                        ? NULL
                        : wui_tk_pair_lut_alpha(&c->w->lut, fg, bg, faint);
                    for (int y = ink->y0; y < ink->y1; y++) {
                        const uint8_t *a = g->alpha[y] + lo;
                        if (lut) {
                            wui_tk_kernel_compose_alpha_lut(isa, d + (size_t)y * ds, a, n, lut);
                        } else {
                            blend_alpha_cov(isa, c->tmp, d + (size_t)y * ds, a, n, fg, faint);
                        }
                    }
                    break;
                }
                case KIND_SUBPX: {
                    const wui_tk_subpx_lut *lut =
                        (!preserve && (bg >> 24) == 255u)
                        ? wui_tk_pair_lut_subpx(&c->w->lut, fg, bg, faint)
                        : NULL;
                    for (int y = ink->y0; y < ink->y1; y++) {
                        const uint8_t *s = g->subpx[y] + (size_t)lo * 3u;
                        if (lut) {
                            wui_tk_kernel_compose_subpx_lut(
                                isa, d + (size_t)y * ds, s, n, lut, bg);
                        } else {
                            blend_subpx_cov(isa, c->tmp, d + (size_t)y * ds, s, n, fg, faint);
                        }
                    }
                    break;
                }
                case KIND_COLOR:
                    for (int y = ink->y0; y < ink->y1; y++) {
                        wui_tk_kernel_compose_color(
                            isa, d + (size_t)y * ds,
                            g->color + (size_t)y * (size_t)g->width + lo, n, faint);
                    }
                    break;
                }
            }
        }

        const struct wui_tk_decor_set *dc = c->decor;
        if (!dc || !(fl & (WUI_TK_CELL_DECOR_MASK | WUI_TK_CELL_CURSOR_MASK))) {
            return;
        }
        unsigned underline = (unsigned)wui_tk_grid_cell_underline(fl);
        if (underline && underline < WUI_TK_DECOR_UNDERLINE_KINDS) {
            mask_blend(isa, dst, ds, &dc->underline[underline], cw, ul, faint);
        }
        if (fl & WUI_TK_CELL_STRIKE) {
            mask_blend(isa, dst, ds, &dc->strike, cw, fg, faint);
        }
        if (fl & WUI_TK_CELL_OVERLINE) {
            mask_blend(isa, dst, ds, &dc->overline, cw, fg, faint);
        }
        if (fl & WUI_TK_CELL_CURSOR_BAR) {
            mask_blend(isa, dst, ds, &dc->cursor_bar, cw, c->cursor, false);
        }
        if (fl & WUI_TK_CELL_CURSOR_UNDERLINE) {
            mask_blend(isa, dst, ds, &dc->cursor_underline, cw, c->cursor, false);
        }
        return;
    }

    bool double_h = (c->line_size == WUI_TK_LINE_DOUBLE_TOP ||
                     c->line_size == WUI_TK_LINE_DOUBLE_BOTTOM);
    int y_off = (c->line_size == WUI_TK_LINE_DOUBLE_BOTTOM) ? ch : 0;
    int g_rows = g ? glyph_rows(g, ch) : 0;

    if (ink->lo < ink->hi) {
        int ox = (g->x_offset - half * cw) * 2;
        int lo = wui_tk_max_i32(ink->lo, ox < 0 ? (-ox + 1) / 2 : 0);
        int hi = wui_tk_min_i32(ink->hi, (cell_w - ox) / 2);
        if (lo < hi) {
            int n = hi - lo;
            int sx0 = ox + 2 * lo;
            uint32_t *d = dst + sx0;
            const uint32_t *lut = (!preserve && ink->kind == KIND_ALPHA)
                ? wui_tk_pair_lut_alpha(&c->w->lut, fg, bg, faint)
                : NULL;
            const wui_tk_subpx_lut *subpx_lut =
                (!preserve && ink->kind == KIND_SUBPX && ((bg >> 24) == 255u))
                ? wui_tk_pair_lut_subpx(&c->w->lut, fg, bg, faint)
                : NULL;
            uint8_t a_exp[256];
            uint8_t s_exp[768];
            uint32_t c_exp[256];
            for (int y = 0; y < ch; y++) {
                int gy = double_h ? (y_off + y) / 2 : y;
                if (gy < ink->y0 || gy >= ink->y1 || gy >= g_rows) {
                    continue;
                }
                uint32_t *row_dst = d + (size_t)y * ds;
                switch (ink->kind) {
                case KIND_ALPHA: {
                    const uint8_t *a = g->alpha[gy] + lo;
                    int m = n < 128 ? n : 128;
                    for (int i = 0; i < m; i++) {
                        a_exp[2 * i] = a[i];
                        a_exp[2 * i + 1] = a[i];
                    }
                    if (lut) {
                        wui_tk_kernel_compose_alpha_lut(isa, row_dst, a_exp, 2 * m, lut);
                    } else {
                        blend_alpha_cov(isa, c->tmp, row_dst, a_exp, 2 * m, fg, faint);
                    }
                    break;
                }
                case KIND_SUBPX: {
                    const uint8_t *s = g->subpx[gy] + (size_t)lo * 3u;
                    int m = n < 128 ? n : 128;
                    for (int i = 0; i < m; i++) {
                        s_exp[6 * i + 0] = s[3 * i + 0];
                        s_exp[6 * i + 1] = s[3 * i + 1];
                        s_exp[6 * i + 2] = s[3 * i + 2];
                        s_exp[6 * i + 3] = s[3 * i + 0];
                        s_exp[6 * i + 4] = s[3 * i + 1];
                        s_exp[6 * i + 5] = s[3 * i + 2];
                    }
                    if (subpx_lut) {
                        wui_tk_kernel_compose_subpx_lut(
                            isa, row_dst, s_exp, 2 * m, subpx_lut, bg);
                    } else {
                        blend_subpx_cov(isa, c->tmp, row_dst, s_exp, 2 * m, fg, faint);
                    }
                    break;
                }
                case KIND_COLOR: {
                    const uint32_t *cpx = g->color + (size_t)gy * (size_t)g->width + lo;
                    int m = n < 128 ? n : 128;
                    for (int i = 0; i < m; i++) {
                        c_exp[2 * i] = cpx[i];
                        c_exp[2 * i + 1] = cpx[i];
                    }
                    wui_tk_kernel_compose_color(isa, row_dst, c_exp, 2 * m, faint);
                    break;
                }
                }
            }
        }
    }

    const struct wui_tk_decor_set *dc = c->decor;
    if (!dc || !(fl & (WUI_TK_CELL_DECOR_MASK | WUI_TK_CELL_CURSOR_MASK))) {
        return;
    }
    unsigned underline = (unsigned)wui_tk_grid_cell_underline(fl);
    if (underline && underline < WUI_TK_DECOR_UNDERLINE_KINDS) {
        mask_blend_scaled(isa, dst, ds, &dc->underline[underline], cw, cell_w, ch, ul, faint,
                          double_h, y_off);
    }
    if (fl & WUI_TK_CELL_STRIKE) {
        mask_blend_scaled(isa, dst, ds, &dc->strike, cw, cell_w, ch, fg, faint, double_h, y_off);
    }
    if (fl & WUI_TK_CELL_OVERLINE) {
        mask_blend_scaled(isa, dst, ds, &dc->overline, cw, cell_w, ch, fg, faint, double_h, y_off);
    }
    if (fl & WUI_TK_CELL_CURSOR_BAR) {
        mask_blend_scaled(isa, dst, ds, &dc->cursor_bar, cw, cell_w, ch, c->cursor, false,
                          double_h, y_off);
    }
    if (fl & WUI_TK_CELL_CURSOR_UNDERLINE) {
        mask_blend_scaled(isa, dst, ds, &dc->cursor_underline, cw, cell_w, ch, c->cursor, false,
                          double_h, y_off);
    }
}

static bool spill_grow(struct wui_tk_raster_spill_list *l, int cap, size_t size) {
    if (cap > l->cap) {
        struct wui_tk_raster_spill *items =
            (struct wui_tk_raster_spill *)realloc(l->items, (size_t)cap * sizeof(*items));
        if (!items) {
            return false;
        }
        l->items = items;
        l->cap = cap;
    }
    if (size > l->size) {
        uint8_t *cov = (uint8_t *)realloc(l->cov, size);
        if (!cov) {
            return false;
        }
        l->cov = cov;
        l->size = size;
    }
    return true;
}

static bool spill_room(struct wui_tk_raster_spill_list *l, size_t bytes) {
    if (l->n < l->cap && bytes <= l->size) {
        return true;
    }
    int cap = l->n < l->cap ? l->cap : (l->cap ? 2 * l->cap : 64);
    size_t size = l->size ? l->size : 4096u;
    while (size < bytes) {
        size *= 2u;
    }
    return spill_grow(l, cap, size);
}

static void spill_add(
    struct row_ctx *c, const wui_tk_glyph *g, const struct ink *ink,
    uint32_t fg, bool faint, int gx0, int a, int b) {
    a = wui_tk_max_i32(wui_tk_max_i32(a, 0), c->x0);
    b = wui_tk_min_i32(wui_tk_min_i32(b, c->area), c->x1);
    if (a >= b) {
        return;
    }
    struct wui_tk_raster_spill_list *l = &c->w->spill;
    int n = b - a;
    size_t bpp = ink->kind == KIND_COLOR ? 4u : (ink->kind == KIND_SUBPX ? 3u : 1u);
    size_t row_bytes = (size_t)n * bpp;
    size_t off = (l->used + 3u) & ~(size_t)3u;
    size_t end = off + row_bytes * (size_t)(ink->y1 - ink->y0);
    if (!spill_room(l, end)) {
        return;
    }
    uint8_t *dst = l->cov + off;
    int gx = a - gx0;
    for (int y = ink->y0; y < ink->y1; y++, dst += row_bytes) {
        switch (ink->kind) {
        case KIND_ALPHA: {
            const uint8_t *s = g->alpha[y] + gx;
            if (faint) {
                for (int i = 0; i < n; i++) {
                    dst[i] = faint_cov(s[i]);
                }
            } else {
                memcpy(dst, s, row_bytes);
            }
            break;
        }
        case KIND_SUBPX: {
            const uint8_t *s = g->subpx[y] + (size_t)gx * 3u;
            if (faint) {
                for (int i = 0; i < 3 * n; i++) {
                    dst[i] = faint_cov(s[i]);
                }
            } else {
                memcpy(dst, s, row_bytes);
            }
            break;
        }
        case KIND_COLOR:
            memcpy(dst, g->color + (size_t)y * (size_t)g->width + gx, row_bytes);
            break;
        }
    }
    l->items[l->n++] = (struct wui_tk_raster_spill){
        .offset = off,
        .x0 = a,
        .x1 = b,
        .y0 = ink->y0,
        .y1 = ink->y1,
        .fg = fg,
        .kind = (uint8_t)ink->kind,
        .faint = faint,
    };
    l->used = end;
}

struct overhang {
    int left, right;
};

static inline WUI_TK_ALWAYS_INLINE struct overhang cell_overhang(
    const wui_tk_glyph *g, const struct ink *ink, uint16_t flags, int half, int cw) {
    struct overhang o = {0};
    if (ink->lo >= ink->hi) {
        return o;
    }
    int ox = g->x_offset - half * cw;
    int lo = ox + ink->lo, hi = ox + ink->hi;
    if (!half && lo < 0) {
        o.left = -lo;
    }
    if ((half || !(flags & WUI_TK_CELL_WIDE)) && hi > cw) {
        o.right = hi - cw;
    }
    return o;
}

static inline WUI_TK_ALWAYS_INLINE void cell_spill(
    struct row_ctx *c, int sx0, const wui_tk_grid_cell *cell,
    const wui_tk_glyph *g, const struct ink *ink, int half, struct overhang o) {
    int r = wui_tk_max_i32(o.left, o.right);
    if (r > c->reach) {
        c->reach = r;
    }
    if (!r) {
        return;
    }
    bool faint = (cell->flags & WUI_TK_CELL_FAINT) != 0;
    int gx0 = sx0 + g->x_offset - half * c->cw;
    if (o.left) {
        spill_add(c, g, ink, cell->fg, faint, gx0, sx0 - o.left, sx0);
    }
    if (o.right) {
        spill_add(c, g, ink, cell->fg, faint, gx0, sx0 + c->cw, sx0 + c->cw + o.right);
    }
}

static inline WUI_TK_ALWAYS_INLINE void spill_blend(int isa, const struct row_ctx *c) {
    const struct wui_tk_raster_spill_list *l = &c->w->spill;
    for (int i = 0; i < l->n; i++) {
        const struct wui_tk_raster_spill *s = &l->items[i];
        int n = s->x1 - s->x0;
        const uint8_t *cov = l->cov + s->offset;
        uint32_t *d = c->row + (size_t)s->y0 * c->stride + s->x0;
        for (int y = s->y0; y < s->y1; y++, d += c->stride) {
            switch (s->kind) {
            case WUI_TK_RASTER_SPILL_ALPHA:
                wui_tk_kernel_blend_any(isa, d, cov, n, s->fg);
                cov += n;
                break;
            case WUI_TK_RASTER_SPILL_SUBPX:
                wui_tk_kernel_blend_any_subpx(isa, d, cov, n, s->fg);
                cov += (size_t)n * 3u;
                break;
            case WUI_TK_RASTER_SPILL_COLOR:
                wui_tk_kernel_compose_color(
                    isa, d, (const uint32_t *)(const void *)cov, n, s->faint);
                cov += (size_t)n * 4u;
                break;
            }
        }
    }
}

static inline WUI_TK_ALWAYS_INLINE void cell_slow(
    int isa, struct row_ctx *c, int sx0,
    const wui_tk_grid_cell *cell, const wui_tk_grid_glyph_ref *ref) {
    const int cw = c->cw;
    const int cell_w = c->cell_w;
    const uint16_t fl = cell->flags;
    const int half = (fl & WUI_TK_CELL_WIDE_TAIL) ? 1 : 0;
    const bool blank = (fl & WUI_TK_CELL_BLANK) != 0;

    if (sx0 + cell_w <= c->x0 || sx0 >= c->x1) {
        if (blank || c->double_w) {
            return;
        }
        const wui_tk_glyph *g = wui_tk_grid_glyph_ref_get(ref);
        struct ink ink = glyph_ink(g, c->ch);
        cell_spill(c, sx0, cell, g, &ink, half, cell_overhang(g, &ink, fl, half, cw));
        return;
    }

    bool marks = (fl & (WUI_TK_CELL_DECOR_MASK | WUI_TK_CELL_CURSOR_MASK)) != 0;
    bool cacheable = !c->double_w && ref->id && c->klass && (c->decor || !marks) &&
                     !(fl & WUI_TK_CELL_UL_COLOR);
    struct wui_tk_cell_key key = {0};
    if (cacheable) {
        key.glyph = ref->id;
        key.font_version = c->font_version;
        key.fg = cell->fg;
        key.bg = cell->bg;
        key.cursor = (fl & WUI_TK_CELL_CURSOR_MASK) ? c->cursor : 0u;
        key.flags = (uint16_t)(fl & WUI_TK_CELL_PIXEL_MASK);
        key.half = (uint8_t)half;
        struct wui_tk_cell_tile t = wui_tk_cell_cache_find(c->klass, c->cache, &key);
        if (t.px) {
            put_tile(isa, c, sx0, t.px);
            if (t.spill) {
                const wui_tk_glyph *g = wui_tk_grid_glyph_ref_get(ref);
                struct ink ink = glyph_ink(g, c->ch);
                cell_spill(c, sx0, cell, g, &ink, half, cell_overhang(g, &ink, fl, half, cw));
            }
            return;
        }
    }

    const wui_tk_glyph *g = blank ? NULL : wui_tk_grid_glyph_ref_get(ref);
    struct ink ink = glyph_ink(g, c->ch);
    struct overhang o = c->double_w ? (struct overhang){0} : cell_overhang(g, &ink, fl, half, cw);
    uint32_t *tile = cacheable
        ? wui_tk_cell_cache_claim(c->klass, c->cache, &key, o.left || o.right)
        : NULL;
    if (tile) {
        compose(isa, c, tile, (size_t)cw, cell, g, &ink, half);
        put_tile(isa, c, sx0, tile);
    } else if (sx0 >= c->x0 && sx0 + cell_w <= c->x1) {
        compose(isa, c, c->row + sx0, c->stride, cell, g, &ink, half);
    } else if (c->w->scratch) {
        if (c->preserve_background) {
            int lo = wui_tk_max_i32(sx0, c->x0);
            int hi = wui_tk_min_i32(sx0 + cell_w, c->x1);
            for (int y = 0; y < c->ch; y++) {
                uint32_t *scratch = c->w->scratch + (size_t)y * (size_t)cell_w;
                wui_tk_kernel_fill(isa, scratch, cell_w, cell->bg);
                memcpy(scratch + (lo - sx0), c->row + (size_t)y * c->stride + lo,
                       (size_t)(hi - lo) * sizeof(*scratch));
            }
        }
        compose(isa, c, c->w->scratch, (size_t)cell_w, cell, g, &ink, half);
        put_tile_w(isa, c, sx0, c->w->scratch, cell_w);
    }
    if (!c->double_w) {
        cell_spill(c, sx0, cell, g, &ink, half, o);
    }
}

typedef void (*cell_slow_fn)(
    struct row_ctx *c, int sx0, const wui_tk_grid_cell *cell,
    const wui_tk_grid_glyph_ref *ref);

static inline WUI_TK_ALWAYS_INLINE void run_body(
    void *ctx, int32_t c0, int32_t c1, uint32_t bg, run_fill_fn fill) {
    struct row_ctx *c = (struct row_ctx *)ctx;
    run_add(c, c0 * c->cell_w, c1 * c->cell_w, bg, fill);
}

static inline WUI_TK_ALWAYS_INLINE int32_t text_body(
    int isa, void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg,
    uint16_t style, const uint32_t *text, int32_t stride, run_fill_fn fill) {
    struct row_ctx *c = (struct row_ctx *)ctx;
    if (c->double_w || !c->klass || fg != c->l0_fg || bg != c->l0_bg) {
        return c0;
    }
    run_flush(c, fill);
    const int cw = c->cw, ch = c->ch;
    const unsigned v = style & WUI_TK_FONT_STYLE_VARIANT_MASK;
    const uint32_t *const *tiles = c->l0->px[v];
    const uint64_t *spill = c->l0->spill[v];
    int32_t col = c0;
    for (; col < c1; col++, text += stride) {
        int sx0 = col * cw;
        uint32_t cp = *text;
        const uint32_t *t = tiles[cp];
        if (!t || ((spill[cp >> 6] >> (cp & 63)) & 1u) || sx0 < c->x0 || sx0 + cw > c->x1) {
            break;
        }
        tile_blit(isa, c->row + sx0, c->stride, t, cw, ch);
    }
    return col;
}

static inline WUI_TK_ALWAYS_INLINE int32_t span_body(
    int isa, void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg,
    const uint64_t *ids, run_fill_fn fill) {
    struct row_ctx *c = (struct row_ctx *)ctx;
    if (c->double_w || !c->klass || fg != c->l0_fg || bg != c->l0_bg) {
        return c0;
    }
    run_flush(c, fill);
    const int cw = c->cw, ch = c->ch;
    int32_t col = c0;
    for (; col < c1; col++) {
        int sx0 = col * cw;
        struct wui_tk_cell_tile t = wui_tk_cell_l0_find_id(c->l0, ids[col - c0]);
        if (!t.px || t.spill || sx0 < c->x0 || sx0 + cw > c->x1) {
            break;
        }
        tile_blit(isa, c->row + sx0, c->stride, t.px, cw, ch);
    }
    return col;
}

static inline WUI_TK_ALWAYS_INLINE void cell_body(
    int isa, void *ctx, int32_t col, const wui_tk_grid_cell *cell,
    const wui_tk_grid_glyph_ref *ref, cell_slow_fn slow, run_fill_fn fill) {
    struct row_ctx *c = (struct row_ctx *)ctx;
    const int cell_w = c->cell_w;
    const int sx0 = col * cell_w;
    const uint16_t fl = cell->flags;
    if ((fl & (WUI_TK_CELL_BLANK | WUI_TK_CELL_DECOR_MASK | WUI_TK_CELL_CURSOR_MASK)) ==
        WUI_TK_CELL_BLANK) {
        run_add(c, sx0, sx0 + cell_w, cell->bg, fill);
        return;
    }
    run_flush(c, fill);
    if (!c->double_w && c->klass && !(fl & (WUI_TK_CELL_PIXEL_MASK | WUI_TK_CELL_WIDE_TAIL)) &&
        ref->id && cell->fg == c->l0_fg && cell->bg == c->l0_bg &&
        sx0 >= c->x0 && sx0 + c->cw <= c->x1) {
        struct wui_tk_cell_tile t = !(ref->id & ~L0_ID_BITS)
            ? wui_tk_cell_l0_find(c->l0, cell->text, cell->style)
            : wui_tk_cell_l0_find_id(c->l0, ref->id);
        if (t.px && !t.spill) {
            tile_blit(isa, c->row + sx0, c->stride, t.px, c->cw, c->ch);
            return;
        }
    }
    slow(c, sx0, cell, ref);
}

static bool scratch_room(struct wui_tk_raster_worker *w, size_t px) {
    if (px <= w->scratch_px) {
        return true;
    }
    uint32_t *p = (uint32_t *)realloc(w->scratch, px * sizeof(*p));
    if (!p) {
        return false;
    }
    w->scratch = p;
    w->scratch_px = px;
    return true;
}

static inline WUI_TK_ALWAYS_INLINE int row_body(
    int isa, const struct wui_tk_raster_frame *f, struct wui_tk_raster_worker *w,
    const struct wui_tk_raster_job *job, const wui_tk_grid_walk_sink *sink, run_fill_fn fill) {
    const wui_tk_grid_view *grid = f->grid;
    const int cw = f->cw;
    if (!grid || cw <= 0 || f->ch <= 0 || f->width <= 0) {
        return 0;
    }
    wui_tk_grid_line_size line = grid->ops->line_size
        ? grid->ops->line_size(grid->source, job->row)
        : WUI_TK_LINE_SINGLE;
    bool double_w = (line != WUI_TK_LINE_SINGLE);
    int cell_w = double_w ? 2 * cw : cw;
    int row_cols = double_w ? (f->cols / 2 > 0 ? f->cols / 2 : (f->cols > 0 ? 1 : 0)) : f->cols;
    struct row_ctx c = {
        .w = w,
        .row = f->origin + (size_t)(job->row - f->row0) * (size_t)f->ch * (size_t)f->stride,
        .stride = (size_t)f->stride,
        .font_version = f->font_version,
        .klass = f->cache,
        .cache = f->cache ? w->cache : NULL,
        .l0 = wui_tk_cell_class_l0(f->cache),
        .decor = f->decor,
        .cw = cw,
        .ch = f->ch,
        .cell_w = cell_w,
        .line_size = line,
        .x0 = wui_tk_max_i32(job->x0, 0),
        .x1 = wui_tk_min_i32(job->x1, f->width),
        .area = row_cols * cell_w,
        .width = f->width,
        .run_x0 = -1,
        .run_x1 = -1,
        .l0_fg = grid->reverse_video ? grid->default_bg : grid->default_fg,
        .l0_bg = grid->reverse_video ? grid->default_fg : grid->default_bg,
        .margin = grid->default_bg,
        .cursor = grid->cursor_color,
        .double_w = double_w,
        .preserve_background = f->preserve_background,
    };
    if (c.area > c.width) {
        c.area = c.width;
    }
    if (c.x0 >= c.x1) {
        return 0;
    }
    w->spill.n = 0;
    w->spill.used = 0;

    bool full = c.x0 == 0 && c.x1 == c.width;
    int c0 = 0, c1 = row_cols;
    if (!full) {
        int reach = job->reach > 0 ? job->reach : 0;
        int64_t lo = (int64_t)c.x0 - reach, hi = (int64_t)c.x1 + reach;
        c0 = lo <= 0 ? 0 : (int)(lo / cell_w);
        c1 = (int)((hi + cell_w - 1) / cell_w < row_cols
                   ? (hi + cell_w - 1) / cell_w
                   : row_cols);
        (void)scratch_room(w, (size_t)cell_w * (size_t)f->ch);
    } else if (double_w) {
        (void)scratch_room(w, (size_t)cell_w * (size_t)f->ch);
    }
    if (c0 < c1) {
        wui_tk_grid_walk_sink k = *sink;
        k.ctx = &c;
        if (!wui_tk_grid_walk_row(f->font, grid, job->row, c0, c1, WUI_TK_GRID_WALK_PEEK, &k)) {
            /* The row buffer failed to grow, so the row painted nothing and
             * stays eligible for repaint. */
            return -1;
        }
    }

    if (c.width > c.area) {
        run_add(&c, c.area, c.width, c.margin, fill);
    }
    run_flush(&c, fill);
    spill_blend(isa, &c);
    return c.reach;
}

#define RASTER_LEVEL(sfx, level, target)                                                        \
    target static WUI_TK_NOINLINE void fill_##sfx(                                              \
        const struct row_ctx *c, int a, int b, uint32_t bg) {                                   \
        run_fill_body(level, c, a, b, bg);                                                      \
    }                                                                                           \
    target static WUI_TK_NOINLINE void slow_##sfx(                                              \
        struct row_ctx *c, int sx0, const wui_tk_grid_cell *cell,                               \
        const wui_tk_grid_glyph_ref *ref) {                                                     \
        cell_slow(level, c, sx0, cell, ref);                                                    \
    }                                                                                           \
    target static WUI_TK_NOINLINE void cell_##sfx(                                              \
        void *ctx, int32_t col, const wui_tk_grid_cell *cell,                                   \
        const wui_tk_grid_glyph_ref *ref) {                                                     \
        cell_body(level, ctx, col, cell, ref, slow_##sfx, fill_##sfx);                          \
    }                                                                                           \
    target static WUI_TK_NOINLINE void run_##sfx(                                               \
        void *ctx, int32_t c0, int32_t c1, uint32_t bg) {                                       \
        run_body(ctx, c0, c1, bg, fill_##sfx);                                                  \
    }                                                                                           \
    target static WUI_TK_NOINLINE int32_t text_##sfx(                                           \
        void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg, uint16_t style,            \
        const uint32_t *text, int32_t stride) {                                                 \
        return text_body(level, ctx, c0, c1, fg, bg, style, text, stride, fill_##sfx);          \
    }                                                                                           \
    target static WUI_TK_NOINLINE int32_t span_##sfx(                                           \
        void *ctx, int32_t c0, int32_t c1, uint32_t fg, uint32_t bg, const uint64_t *ids) {     \
        return span_body(level, ctx, c0, c1, fg, bg, ids, fill_##sfx);                          \
    }                                                                                           \
    target static WUI_TK_NOINLINE int row_##sfx(                                                \
        const struct wui_tk_raster_frame *f, struct wui_tk_raster_worker *w,                    \
        const struct wui_tk_raster_job *job) {                                                  \
        static const wui_tk_grid_walk_sink sink = {                                             \
            .cell = cell_##sfx,                                                                 \
            .run = run_##sfx,                                                                   \
            .text = text_##sfx,                                                                 \
            .span = span_##sfx,                                                                 \
        };                                                                                      \
        return row_body(level, f, w, job, &sink, fill_##sfx);                                   \
    }

#define RASTER_NO_TARGET

RASTER_LEVEL(scalar, WUI_TK_ISA_SCALAR, RASTER_NO_TARGET)
#if defined(WUI_TK_KERNEL_X86)
RASTER_LEVEL(avx2, WUI_TK_ISA_AVX2, WUI_TK_TARGET_AVX2)
RASTER_LEVEL(avx512, WUI_TK_ISA_AVX512, WUI_TK_TARGET_AVX512)
#endif
#if defined(WUI_TK_KERNEL_NEON)
RASTER_LEVEL(neon, WUI_TK_ISA_NEON, RASTER_NO_TARGET)
#endif

wui_tk_raster_row_fn wui_tk_raster_row_for(int isa) {
    switch (isa) {
#if defined(WUI_TK_KERNEL_X86)
    case WUI_TK_ISA_AVX512:
        return row_avx512;
    case WUI_TK_ISA_AVX2:
        return row_avx2;
#endif
#if defined(WUI_TK_KERNEL_NEON)
    case WUI_TK_ISA_NEON:
        return row_neon;
#endif
    default:
        return row_scalar;
    }
}

bool wui_tk_raster_worker_init(
    struct wui_tk_raster_worker *w, struct wui_tk_cell_cache *cache) {
    if (!w) {
        return false;
    }
    if (cache) {
        w->cache = wui_tk_cell_cache_worker_create();
        if (!w->cache) {
            return false;
        }
    }
    return true;
}

void wui_tk_raster_workers_balance(struct wui_tk_raster_worker *w, int n) {
    int cap = 0;
    size_t size = 0u, scratch = 0u;
    for (int i = 0; i < n; i++) {
        cap = wui_tk_max_i32(cap, w[i].spill.cap);
        size = w[i].spill.size > size ? w[i].spill.size : size;
        scratch = w[i].scratch_px > scratch ? w[i].scratch_px : scratch;
    }
    for (int i = 0; i < n; i++) {
        (void)spill_grow(&w[i].spill, cap, size);
        (void)scratch_room(&w[i], scratch);
    }
}

void wui_tk_raster_worker_release(struct wui_tk_raster_worker *w) {
    if (!w) {
        return;
    }
    wui_tk_pair_lut_destroy(&w->lut);
    wui_tk_cell_cache_worker_destroy(w->cache);
    free(w->spill.items);
    free(w->spill.cov);
    free(w->scratch);
    w->cache = NULL;
    w->spill = (struct wui_tk_raster_spill_list){0};
    w->scratch = NULL;
    w->scratch_px = 0u;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
