#ifndef WUI_TK_FONT_INTERNAL_FT_BITMAP_H
#define WUI_TK_FONT_INTERNAL_FT_BITMAP_H

#include "wui_tk/font.h"

#include <stddef.h>
#include <stdint.h>
#include <ft2build.h>
#include FT_FREETYPE_H

/* Return the static 256-entry coverage curve for small Noto faces, or NULL
 * for standard rendering. Pass the requested hint before OS resolution. */
const uint8_t *wui_tk_ft_noto_curve(FT_Face face, uint32_t hint, FT_Render_Mode mode);

/* Rasterize a loaded outline at phase (26.6). With a curve, align stems
 * within the advance in pixels and adjust the new bitmap in place. A zero
 * advance disables horizontal alignment for a synthetic slant. */
FT_Error wui_tk_ft_render_outline(FT_GlyphSlot slot, FT_Render_Mode mode, FT_Pos phase,
                                  float advance, const uint8_t *curve);

static inline bool ft_lcd_mode(uint32_t aa) {
    return aa >= WUI_TK_FONT_AA_RGB && aa <= WUI_TK_FONT_AA_VBGR;
}

static inline bool ft_lcd_bgr(uint32_t aa) {
    return aa == WUI_TK_FONT_AA_BGR || aa == WUI_TK_FONT_AA_VBGR;
}

static inline FT_Render_Mode ft_render_mode(uint32_t aa) {
    switch (aa) {
    case WUI_TK_FONT_AA_MONO:
        return FT_RENDER_MODE_MONO;
    case WUI_TK_FONT_AA_RGB:
    case WUI_TK_FONT_AA_BGR:
        return FT_RENDER_MODE_LCD;
    case WUI_TK_FONT_AA_VRGB:
    case WUI_TK_FONT_AA_VBGR:
        return FT_RENDER_MODE_LCD_V;
    default:
        return FT_RENDER_MODE_NORMAL;
    }
}

static inline uint8_t ft_subpx_luma(unsigned a, unsigned b, unsigned c) {
    return (uint8_t)((a * 77u + b * 150u + c * 29u) >> 8);
}

static inline uint8_t ft_lcd_luma3(const uint8_t *row, unsigned int c) {
    const uint8_t *p = row + (size_t)c * 3u;
    return ft_subpx_luma(p[0], p[1], p[2]);
}

static inline uint8_t *ft_bitmap_row(const FT_Bitmap *bm, unsigned r) {
    int pitch = bm->pitch;
    size_t apitch = (size_t)(pitch < 0 ? -(int64_t)pitch : pitch);
    unsigned y = pitch >= 0 ? r : bm->rows - 1u - r;
    return bm->buffer + (size_t)y * apitch;
}

/* FreeType returns samples in physical order. Both caches store RGB coverage. */
struct ft_lcd_row {
    uint8_t *r, *g, *b;
    unsigned step;
};

static inline struct ft_lcd_row ft_lcd_row_at(const FT_Bitmap *bm, unsigned y, bool bgr) {
    bool vertical = bm->pixel_mode == FT_PIXEL_MODE_LCD_V;
    uint8_t *first = ft_bitmap_row(bm, vertical ? 3u * y : y);
    uint8_t *middle = vertical ? ft_bitmap_row(bm, 3u * y + 1u) : first + 1;
    uint8_t *last = vertical ? ft_bitmap_row(bm, 3u * y + 2u) : first + 2;
    return (struct ft_lcd_row){
        bgr ? last : first, middle, bgr ? first : last, vertical ? 1u : 3u,
    };
}

static inline uint8_t ft_lcdv_luma(const FT_Bitmap *bm, unsigned r, unsigned int c) {
    return ft_subpx_luma(ft_bitmap_row(bm, r * 3)[c],
                      ft_bitmap_row(bm, r * 3 + 1)[c],
                      ft_bitmap_row(bm, r * 3 + 2)[c]);
}

static inline uint8_t ft_bitmap_alpha(const FT_Bitmap *bm, const uint8_t *row, unsigned int c) {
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
        return ft_lcd_luma3(row, c);
    default:
        return 0u;
    }
}

/* Map one destination pixel to a nonempty range of source pixels.
 * Both dimensions must be positive and pos must be below dest. */
static inline void ft_bitmap_span(unsigned pos, unsigned source, unsigned dest,
                                  unsigned *start, unsigned *end) {
    uint64_t offset = (uint64_t)pos * source;
    *start = (unsigned)(offset / dest);
    *end = (unsigned)((offset + source) / dest);
    if (*end <= *start) *end = *start + 1u;
}

/* Average premultiplied color before converting the result to the atlas
 * format. The source box is nonempty and ends at exclusive bounds. */
static inline uint32_t ft_bitmap_color_box(const FT_Bitmap *bm, unsigned x0, unsigned y0,
                                            unsigned x1, unsigned y1) {
    uint64_t b = 0, g = 0, r = 0, a = 0;
    for (unsigned y = y0; y < y1; y++) {
        const uint8_t *p = ft_bitmap_row(bm, y) + (size_t)x0 * 4u;
        for (unsigned x = x0; x < x1; x++, p += 4) {
            b += p[0];
            g += p[1];
            r += p[2];
            a += p[3];
        }
    }
    uint64_t count = (uint64_t)(x1 - x0) * (y1 - y0);
    return (uint32_t)((a / count) << 24 | (r / count) << 16 | (g / count) << 8 | b / count);
}

static inline uint8_t ft_bitmap_alpha_box(const FT_Bitmap *bm, unsigned x0, unsigned y0,
                                          unsigned x1, unsigned y1) {
    uint64_t sum = 0;
    for (unsigned y = y0; y < y1; y++) {
        const uint8_t *row = ft_bitmap_row(bm, y);
        for (unsigned x = x0; x < x1; x++)
            sum += bm->pixel_mode == FT_PIXEL_MODE_LCD_V
                ? ft_lcdv_luma(bm, y, x) : ft_bitmap_alpha(bm, row, x);
    }
    return (uint8_t)(sum / ((uint64_t)(x1 - x0) * (y1 - y0)));
}

#endif
