/* Conversion at the boundary between logical widget units and device pixels. */

#ifndef WUI_TK_DPI_H
#define WUI_TK_DPI_H

#include "wui_tk/view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns the display scale of the resolved style, or 1 before styling or for NULL. */
static inline float wui_tk_widget_scale(const wui_tk_widget *widget) {
    return widget ? wui_tk_css_dpi_scale(widget->style_scale.dpi_scale) : 1.0f;
}

/* Resolves a logical length or offset for a pixel-space callback. */
static inline int32_t wui_tk_widget_px(const wui_tk_widget *widget, float logical) {
    return wui_tk_snap_px(wui_tk_widget_scale(widget), logical);
}

/* Snaps both edges, so adjacent rectangles share a boundary at fractional scales. */
static inline wui_tk_rect2i wui_tk_rect_to_px(float scale, wui_tk_rect2f logical) {
    return wui_tk_rect2i_from_corners(
        wui_tk_vec2i_make(wui_tk_snap_px(scale, logical.x), wui_tk_snap_px(scale, logical.y)),
        wui_tk_vec2i_make(wui_tk_snap_px(scale, logical.x + logical.width),
                          wui_tk_snap_px(scale, logical.y + logical.height)));
}

/* Converts a device rectangle to logical units without moving the coordinate origin. */
static inline wui_tk_rect2f wui_tk_rect_from_px(float scale, wui_tk_rect2i pixels) {
    scale = wui_tk_css_dpi_scale(scale);
    return wui_tk_rect2f_make((float)pixels.x / scale, (float)pixels.y / scale,
                              (float)pixels.width / scale, (float)pixels.height / scale);
}

/* Converts a surface pixel position to widget-local logical coordinates. */
static inline wui_tk_vec2f wui_tk_widget_local(const wui_tk_widget *widget, wui_tk_vec2i pos_px) {
    wui_tk_vec2i pos = wui_tk_widget_to_local(widget, pos_px);
    float scale = wui_tk_widget_scale(widget);
    return wui_tk_vec2f_make((float)pos.x / scale, (float)pos.y / scale);
}

#ifdef __cplusplus
}
#endif
#endif
