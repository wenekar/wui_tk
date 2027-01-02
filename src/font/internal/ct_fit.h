/* Pixel fitting of Core Text outlines. */
#pragma once

#include <CoreText/CoreText.h>

enum { WUI_TK_CT_HEIGHT_MAX = 6 };

/* A height that many glyphs of a font share, such as the top of the lowercase letters. Round
 * letters reach past it to look as tall as flat ones. All values are in device pixels. */
typedef struct wui_tk_ct_height {
    double flat, round; /* Of the outlines. */
    double row;         /* The pixel row boundary that replaces both. */
    int side;           /* 1 for the top of a stroke, -1 for its bottom. */
} wui_tk_ct_height;

typedef struct wui_tk_ct_heights {
    wui_tk_ct_height items[WUI_TK_CT_HEIGHT_MAX];
    int count;
} wui_tk_ct_heights;

/* Measures the shared heights of font at scale device pixels per unit. Draws a few letters, so
 * callers keep the result for as long as they use the font at this scale. */
void wui_tk_ct_measure_heights(CTFontRef font, CGFloat scale, wui_tk_ct_heights *out);

/* Returns the outline of glyph in device pixels, moved so that its horizontal strokes fill
 * whole pixel rows and its vertical stems lie as close to whole pixel columns as their spacing
 * allows. The outline shifts sideways by at most half a pixel and stays within width, the space
 * for the glyph in whole cells, or within its advance if width is 0. The advance does not change.
 *
 * heights holds the measurements of font at scale, which converts units of font to device pixels.
 * phase is the horizontal position of the glyph
 * origin within a device pixel. Returns NULL for a glyph that has to keep its exact outline: a
 * joining form, a combining mark, or a glyph without an outline. The caller releases the path. */
CGPathRef wui_tk_ct_create_fitted_path(CTFontRef font, const wui_tk_ct_heights *heights, CGGlyph glyph,
                                       CGFloat scale, CGFloat phase, CGFloat width);
