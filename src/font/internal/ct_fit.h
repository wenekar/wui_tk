/* Pixel fitting of Core Text outlines. */
#pragma once

#include <CoreText/CoreText.h>

/* Returns the outline of glyph in device pixels, moved so that its horizontal strokes fill
 * whole pixel rows and its vertical stems lie as close to whole pixel columns as their spacing
 * allows. The outline shifts sideways by at most half a pixel and stays within width, the space
 * for the glyph in whole cells, or within its advance if width is 0. The advance does not change.
 *
 * scale converts units of font to device pixels. phase is the horizontal position of the glyph
 * origin within a device pixel. Returns NULL for a glyph that has to keep its exact outline: a
 * joining form, a combining mark, or a glyph without an outline. The caller releases the path. */
CGPathRef wui_tk_ct_create_fitted_path(CTFontRef font, CGGlyph glyph, CGFloat scale, CGFloat phase,
                                       CGFloat width);
