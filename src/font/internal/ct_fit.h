/* Pixel fitting of Core Text outlines. */
#pragma once

#include <CoreText/CoreText.h>
#include <stdbool.h>

/* Measurements that all glyphs of a font share, in device pixels. */
typedef struct wui_tk_ct_metrics {
    struct {
        double flat, round; /* Where flat and round letters end, such as z and o. */
        double row;         /* The pixel row boundary that replaces both. */
        int side;           /* 1 for the top of letters, -1 for their bottom, 0 if unknown. */
    } heights[6];
    double stem; /* Thickness of a vertical stem, or 0 if the font has no Latin letters. */
    bool east_asian; /* The font has Chinese characters, kana, or Hangul. */
    bool measured;
} wui_tk_ct_metrics;

/* Measures font at scale device pixels per unit. Draws a few letters, so callers keep the result
 * for as long as they use the font at this scale. */
void wui_tk_ct_measure(CTFontRef font, CGFloat scale, wui_tk_ct_metrics *out);

/* Returns the outline of glyph in device pixels, with its strokes moved to whole pixel rows and, if
 * columns is set, to whole columns. Strokes move by about a pixel at most, and the advance does not
 * change. metrics holds the measurements of font at scale. phase is the horizontal position of the
 * glyph origin within a pixel. width is the space for the glyph in whole cells, or 0 to use its
 * advance. Returns NULL for a glyph that has to keep its exact outline, such as a joining form. The
 * caller releases the path. */
CGPathRef wui_tk_ct_create_fitted_path(CTFontRef font, const wui_tk_ct_metrics *metrics, CGGlyph glyph,
                                       CGFloat scale, CGFloat phase, CGFloat width, bool columns);
