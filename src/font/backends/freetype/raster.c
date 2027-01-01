/* Small Noto outlines in scene text and terminal cells. */

#include "font/internal/ft_bitmap.h"

#include FT_OUTLINE_H

#include <stdlib.h>
#include <string.h>

/* Compute the coverage curves at compile time. The cubic preserves empty,
 * half-covered and solid pixels. 2^20 approximates 16 * 255^2. */
#define TONE(k, a) ((((a) << 20) + (a) * (255 - (a)) * (2 * (a) - 255) * (k) + (1 << 19)) >> 20)
#define ROW(k, a) \
    TONE(k, a),      TONE(k, a + 1),  TONE(k, a + 2),  TONE(k, a + 3),  \
    TONE(k, a + 4),  TONE(k, a + 5),  TONE(k, a + 6),  TONE(k, a + 7),  \
    TONE(k, a + 8),  TONE(k, a + 9),  TONE(k, a + 10), TONE(k, a + 11), \
    TONE(k, a + 12), TONE(k, a + 13), TONE(k, a + 14), TONE(k, a + 15)
#define CURVE(k) { \
    ROW(k, 0),   ROW(k, 16),  ROW(k, 32),  ROW(k, 48),  \
    ROW(k, 64),  ROW(k, 80),  ROW(k, 96),  ROW(k, 112), \
    ROW(k, 128), ROW(k, 144), ROW(k, 160), ROW(k, 176), \
    ROW(k, 192), ROW(k, 208), ROW(k, 224), ROW(k, 240), \
}
static const uint8_t curves[][256] = {
    CURVE(6), CURVE(7), CURVE(8), CURVE(9), CURVE(10), CURVE(11), CURVE(12), CURVE(13),
};
#undef CURVE
#undef ROW
#undef TONE

const uint8_t *wui_tk_ft_noto_curve(FT_Face face, uint32_t hint, FT_Render_Mode mode) {
    if (hint != WUI_TK_FONT_HINT_AUTO || mode == FT_RENDER_MODE_MONO ||
        !FT_IS_SCALABLE(face) || FT_HAS_COLOR(face)) {
        return NULL;
    }
    unsigned px = face->size->metrics.y_ppem;
    if (px < 8 || px > 20 || !face->family_name) return NULL;
    if (strcmp(face->family_name, "Noto Sans") && strcmp(face->family_name, "Noto Sans Mono")) {
        return NULL;
    }
    /* Ease off the contrast as stems span more device pixels. */
    return curves[(20u - px) * 3u / 5u];
}

/* Work in 26.6 coordinates. The two edges of a stem may straddle a grid
 * line. Average their phases on a unit diamond so 63 and 1 average to 0.
 * Only long straight segments vote. A weak resultant means the edges
 * disagree and moving the outline would favor one stem over another. */
static FT_Pos edge_shift(const FT_Outline *outline, FT_Pos phase) {
    int64_t sx = 0, sy = 0, weight = 0;
    int start = 0;
    for (int c = 0; c < outline->n_contours; c++) {
        int end = outline->contours[c];
        for (int i = start, j = end; i <= end; j = i++) {
            const FT_Vector *a = &outline->points[j], *b = &outline->points[i];
            if (!(outline->tags[i] & outline->tags[j] & FT_CURVE_TAG_ON)) continue;
            /* Allow up to a quarter pixel of taper, as in quotation marks. */
            if (labs(a->x - b->x) > 16) continue;
            int64_t length = llabs((int64_t)a->y - b->y);
            if (length < 80) continue;
            int x = (int)(((a->x + b->x + 1) / 2 + phase) & 63);
            sx += length * (abs(x - 32) - 16);
            sy += length * (abs(((x + 48) & 63) - 32) - 16);
            weight += length;
        }
        start = end + 1;
    }

    int64_t magnitude = llabs(sx) + llabs(sy);
    if (!weight || magnitude < weight * 4) return 0;
    FT_Pos shift = (FT_Pos)((llabs(sy) * 16 + magnitude / 2) / magnitude);
    if (sx < 0) shift = 32 - shift;
    return sy >= 0 ? -shift : shift;
}

/* Leave overhangs and joining glyphs alone. Limit the correction to the side
 * bearings so tightly spaced text keeps its shaped advance. */
static FT_Pos stem_shift(FT_Outline *outline, FT_Pos phase, float advance) {
    if (!(advance > 1.0f && advance < 256.0f)) return 0;
    FT_BBox box;
    FT_Outline_Get_CBox(outline, &box);
    FT_Pos width = (FT_Pos)(advance * 64.0f);
    if (box.xMin < 8 || box.xMax > width - 8) return 0;

    /* A dot has no straight edges. Center a mark narrower than 1.5 pixels
     * on a pixel instead of splitting its ink equally across two columns. */
    FT_Pos shift = box.xMax - box.xMin < 96
        ? 32 - (((box.xMin + box.xMax + 1) / 2 + phase) & 63)
        : edge_shift(outline, phase);
    if (shift < -box.xMin) return -box.xMin;
    if (shift > width - box.xMax) return width - box.xMax;
    return shift;
}

static void adjust_coverage(FT_Bitmap *bm, const uint8_t *curve) {
    if (!bm->buffer) return;
    if (bm->pixel_mode == FT_PIXEL_MODE_GRAY && bm->num_grays == 256) {
        for (unsigned y = 0; y < bm->rows; y++) {
            uint8_t *row = ft_bitmap_row(bm, y);
            for (unsigned x = 0; x < bm->width; x++) row[x] = curve[row[x]];
        }
    } else if (bm->pixel_mode == FT_PIXEL_MODE_LCD || bm->pixel_mode == FT_PIXEL_MODE_LCD_V) {
        /* Keep the center sample sharp. Retain 1/4 of each outer sample's
         * difference from it to reduce colored fringes on one-pixel stems. */
        bool vertical = bm->pixel_mode == FT_PIXEL_MODE_LCD_V;
        unsigned h = vertical ? bm->rows / 3u : bm->rows;
        unsigned w = vertical ? bm->width : bm->width / 3u;
        for (unsigned y = 0; y < h; y++) {
            struct ft_lcd_row row = ft_lcd_row_at(bm, y, false);
            for (unsigned x = 0; x < w; x++) {
                size_t i = (size_t)x * row.step;
                int center = row.g[i];
                row.r[i] = curve[(row.r[i] + 3 * center + 2) / 4];
                row.g[i] = curve[center];
                row.b[i] = curve[(row.b[i] + 3 * center + 2) / 4];
            }
        }
    }
}

FT_Error wui_tk_ft_render_outline(FT_GlyphSlot slot, FT_Render_Mode mode, FT_Pos phase,
                                  float advance, const uint8_t *curve) {
    if (curve && !(slot->face->style_flags & FT_STYLE_FLAG_ITALIC)) {
        phase += stem_shift(&slot->outline, phase, advance);
    }
    if (phase) FT_Outline_Translate(&slot->outline, phase, 0);
    FT_Error error = FT_Render_Glyph(slot, mode);
    if (!error && curve) adjust_coverage(&slot->bitmap, curve);
    return error;
}
