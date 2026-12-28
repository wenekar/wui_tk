/* Single-line widget text in logical pixels, with device-pixel helpers for custom layout. */

#ifndef WUI_TK_WIDGET_TEXT_H
#define WUI_TK_WIDGET_TEXT_H

#include "wui_tk/view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Font selection for widget text. The family, role, weight, and italic fields follow
 * wui_tk_font_text_style. A zero-initialized spec selects the regular role at 13 logical
 * pixels, weight 400, upright. */
typedef struct wui_tk_text_spec {
    /* Borrowed CSS family list. NULL or an empty string selects the faces of role. */
    const char *family;
    wui_tk_font_role role;
    uint32_t weight;
    bool italic;
    /* Font size in logical pixels. A nonpositive size selects 13 logical pixels. */
    float size;
} wui_tk_text_spec;

/* Returns the advance width and line height of the first UTF-8 line in logical pixels.
 * Call on the UI thread. Without a usable surface font session, measures with the widget's
 * cell metrics. A NULL widget selects the default cell metrics at scale 1. Returns (0, 0)
 * if text.data is NULL with a nonzero text.len. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_widget_measure_text(
    const wui_tk_widget *widget, wui_tk_text_spec spec, wui_tk_str text);

/* Records the first UTF-8 line at the top left of rect in widget-local logical pixels.
 * Uses rect.height as the line height for a font run and the widget's cell metrics when
 * its surface font session is unavailable. The scene copies the text and family list.
 * Returns false for a NULL paint context, a NULL text.data with a nonzero text.len,
 * or a recording failure. */
WUI_TK_EXPORT bool wui_tk_paint_font(
    wui_tk_paint_context *paint, wui_tk_rect2f rect, wui_tk_str text,
    wui_tk_color color, wui_tk_text_spec spec);

/* Returns a device-pixel font style at the widget's scale, or scale 1 for a NULL widget.
 * The result borrows spec.family. Keep the string valid while using the style. */
WUI_TK_EXPORT wui_tk_font_text_style wui_tk_widget_text_font(
    const wui_tk_widget *widget, wui_tk_text_spec spec);

/* Returns the advance and line height of a single UTF-8 line in device pixels.
 * Pass the same font and grid fallback as for wui_tk_paint_font_px(). A NULL
 * session or font, or a measurement failure, selects the grid. The arguments
 * are borrowed for the call. Invalid text returns (0, 0). */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_measure_font_px(
    wui_tk_font_session *session, wui_tk_str text, const wui_tk_font_text_style *font,
    wui_tk_grid_text_style fallback);

/* Records UTF-8 text in widget-local device pixels. Pass a resolved font with a positive
 * size_px to record a text run with line height rect.height, or NULL to record grid text
 * with fallback. The scene copies the text and family list. Returns false for a NULL
 * paint context, a NULL text.data with a nonzero text.len, or a recording failure. */
WUI_TK_EXPORT bool wui_tk_paint_font_px(
    wui_tk_paint_context *paint, wui_tk_rect2i rect, wui_tk_str text,
    wui_tk_color color, const wui_tk_font_text_style *font, wui_tk_grid_text_style fallback);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_WIDGET_TEXT_H */
