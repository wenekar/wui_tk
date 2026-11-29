/* Stateless control metrics, label parsing, font helpers, and scene painting functions. */

#ifndef WUI_TK_UI_H
#define WUI_TK_UI_H

#include "wui_tk/anim.h"
#include "wui_tk/color.h"
#include "wui_tk/font.h"
#include "wui_tk/geom.h"
#include "wui_tk/icons.h"
#include "wui_tk/palette.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bit flags describing control interaction and visual state for stateless painters. */
typedef enum wui_tk_paint_state_flag {
    WUI_TK_STATE_NONE = 0,
    WUI_TK_STATE_HOVERED = 1 << 0,
    WUI_TK_STATE_ACTIVE = 1 << 1,
    WUI_TK_STATE_FOCUSED = 1 << 2,
    WUI_TK_STATE_SELECTED = 1 << 3,
    WUI_TK_STATE_DISABLED = 1 << 4,
    WUI_TK_STATE_CHECKED = 1 << 5,
    WUI_TK_STATE_PRIMARY = 1 << 6,
    WUI_TK_STATE_SOLID_SELECTED = 1 << 7,
    WUI_TK_STATE_OPEN = 1 << 8
} wui_tk_paint_state_flag;

/* Result of splitting a widget label on "##" or "###" into display text and ID text.
 * Borrowed slices remain valid as long as the input raw slice remains valid. */
typedef struct wui_tk_parsed_label {
    wui_tk_str display;
    wui_tk_str id_text;
    uint8_t global_scope;
    uint8_t reserved[7];
} wui_tk_parsed_label;

/* Splits raw on "###" (global ID suffix) or "##" (scoped ID suffix).
 * Never reads raw.data when raw.len == 0. */
WUI_TK_EXPORT wui_tk_parsed_label wui_tk_split_label(wui_tk_str raw);

/* Returns cap-center distance from line top in logical pixels using fonts or 5x7 fallback when NULL. */
WUI_TK_EXPORT float wui_tk_ui_cap_center(
    wui_tk_font_system *fonts,
    wui_tk_font_role role,
    float font_size_px);

/* Measures utf8 width and height in logical pixels using fonts or 5x7 fallback when NULL. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_ui_measure_text(
    wui_tk_font_system *fonts,
    wui_tk_font_role role,
    float font_size_px,
    wui_tk_str utf8,
    float wrap_width_px);

/* Measures the standard width and frame height of a button with label.
 * Uses default 1.0 metrics when metrics is NULL and 5x7 fallback when fonts is NULL. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_measure_button(
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_str label,
    bool primary);

/* Paints single-line text centered vertically at frame.y + frame.height * 0.5f using wui_tk_font_cap_center.
 * Centers horizontally using shaped glyph ink bounds when center_x is true. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_aligned_text(
    wui_tk_slice *slice,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_rect2f frame,
    wui_tk_str text,
    wui_tk_font_role role,
    float font_size_px,
    wui_tk_color color,
    bool center_x);

/* Paints a standard or primary framed button into slice within rect.
 * Uses dark preset and 1.0 metrics when palette or metrics is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_button(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_rect2f rect,
    wui_tk_str label,
    uint32_t state_flags);

/* Paints a square icon button into slice within rect using icon_utf8. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_icon_button(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_rect2f rect,
    wui_tk_str icon_utf8,
    uint32_t state_flags);

/* Paints a checkbox control and optional label into slice within rect. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_checkbox(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_rect2f rect,
    wui_tk_str label,
    uint32_t state_flags);

/* Paints a single-line text input box with optional selection highlight, caret, and placeholder. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_input(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_rect2f rect,
    wui_tk_str text,
    wui_tk_str placeholder,
    size_t cursor_byte,
    size_t sel_anchor_byte,
    float scroll_x,
    uint32_t state_flags);

/* Paints a tab header item with active underline bar and centered label into slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_tab(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_rect2f rect,
    wui_tk_str label,
    uint32_t state_flags);

/* Paints a menu row with optional checkmark gutter, label, and right-aligned shortcut. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_menu_item(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_rect2f rect,
    wui_tk_str label,
    wui_tk_str shortcut,
    uint32_t state_flags);

/* Paints a horizontal zoom-and-pan scrollbar track with circular end handles.
 * active_part: 0 none, 1 start handle, 2 end handle, 3 body pan. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_zoom_scrollbar(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_rect2f rect,
    float draw_x0,
    float draw_x1,
    int32_t active_part);

/* Paints an Adobe-style numeric scrub box with centered formatted value and optional axis letter. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_scrub_box(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_rect2f rect,
    wui_tk_str display_text,
    char axis_letter,
    uint32_t state_flags);

/* Paints a collapsible tree folder row with chevron, optional folder icon, and aligned label. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_tree_row(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_rect2f rect,
    wui_tk_str label,
    wui_tk_str folder_icon_utf8,
    uint32_t state_flags);

/* Paints a floating tooltip surface and its text into slice within rect. */
WUI_TK_EXPORT wui_tk_status wui_tk_paint_tooltip(
    wui_tk_slice *slice,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts,
    wui_tk_rect2f rect,
    wui_tk_str text);

/* Draws an active ripple animation into scene clipped to clip.
 * Draws nothing when now_ms == 0 or ripple is NULL/inactive.
 * Returns false only when appending scene ops fails. */
static inline bool wui_tk_scene_ripple(
    wui_tk_scene *scene,
    wui_tk_rect2i clip,
    const wui_tk_ripple *ripple,
    uint64_t now_ms) {
    int32_t radius = 0;
    uint8_t alpha = 0;
    if (!now_ms || !ripple || !ripple->active ||
        !wui_tk_ripple_eval(ripple, now_ms, &radius, &alpha)) {
        return true;
    }
    if (!scene) {
        return false;
    }
    return wui_tk_scene_push_clip_px(scene, clip) == WUI_TK_OK &&
           wui_tk_scene_add_circle_px(scene, ripple->origin, radius, ripple->color, alpha) == WUI_TK_OK &&
           wui_tk_scene_pop_clip_px(scene) == WUI_TK_OK;
}

/* Releases shared UI global caches (default stylesheet, sub-part intern table, and widget defaults). */
WUI_TK_EXPORT void wui_tk_ui_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_UI_H */
