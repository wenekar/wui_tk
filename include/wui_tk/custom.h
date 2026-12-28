/* Custom retained widgets. Geometry defaults to widget-local logical pixels. */

#ifndef WUI_TK_CUSTOM_H
#define WUI_TK_CUSTOM_H

#include "wui_tk/dpi.h"
#include "wui_tk/widget_text.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns local logical bounds after layout, including fractional extents. */
WUI_TK_EXPORT wui_tk_rect2f wui_tk_custom_bounds(const wui_tk_widget *widget);

/* Returns resolved CSS padding in logical pixels. The returned edges match
 * the pixel insets that the layout engine reserves. Returns zeros for NULL. */
WUI_TK_EXPORT wui_tk_insets2f wui_tk_custom_padding(const wui_tk_widget *widget);

/* Returns the scroll offset in logical pixels, or zero without a scroll container. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_custom_scroll_offset(const wui_tk_widget *widget);

/* Measures a child within logical limits and returns its logical size. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_custom_measure_child(
    wui_tk_widget *child, wui_tk_constraintsf limits);

/* Places an attached child in its parent's local logical coordinates. */
WUI_TK_EXPORT void wui_tk_custom_place_child(wui_tk_widget *child, wui_tk_rect2f bounds);

/* Tests a local point against the exact edges used by the canvas. Use for
 * adjacent hit regions whose shared edge rounds to a different pixel. */
WUI_TK_EXPORT bool wui_tk_custom_contains(
    const wui_tk_widget *widget, wui_tk_rect2f bounds, wui_tk_vec2f pos);

/* Records logical drawing commands. Returns false on recording failure.
 * Pair each successful push with a pop before the paint callback returns. */
WUI_TK_EXPORT bool wui_tk_canvas_push_clip(wui_tk_canvas *canvas, wui_tk_rect2f rect);
WUI_TK_EXPORT bool wui_tk_canvas_pop_clip(wui_tk_canvas *canvas);
WUI_TK_EXPORT bool wui_tk_canvas_rect(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, wui_tk_color color);
WUI_TK_EXPORT bool wui_tk_canvas_rounded_rect(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, float radius, wui_tk_color color);
WUI_TK_EXPORT bool wui_tk_canvas_stroke(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, float radius, float width, wui_tk_color color);
WUI_TK_EXPORT bool wui_tk_canvas_shadow(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, float radius, float blur, wui_tk_color color);
WUI_TK_EXPORT bool wui_tk_canvas_circle(
    wui_tk_canvas *canvas, wui_tk_vec2f center, float radius, wui_tk_color color);
WUI_TK_EXPORT bool wui_tk_canvas_text(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, wui_tk_str text, wui_tk_color color, wui_tk_text_spec spec);

/* Draws a borrowed bitmap in a logical destination. The bitmap dimensions
 * remain in device pixels. Opacity ranges from 0 (invisible) to 255 (opaque).
 * Keep the pixels alive until the scene is consumed. */
WUI_TK_EXPORT bool wui_tk_canvas_image(
    wui_tk_canvas *canvas, wui_tk_rect2f rect, const wui_tk_image_ref *image, uint8_t opacity);

#ifdef __cplusplus
}
#endif
#endif
