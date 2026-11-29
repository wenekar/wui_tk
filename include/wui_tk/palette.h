/* WCAG-validating color palettes, built-in theme presets, and layout metrics. */

#ifndef WUI_TK_PALETTE_H
#define WUI_TK_PALETTE_H

#include "wui_tk/color.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Built-in color theme preset identifiers. */
typedef enum wui_tk_theme_preset {
    WUI_TK_THEME_DARK = 0,
    WUI_TK_THEME_MIDNIGHT = 1,
    WUI_TK_THEME_HIGH_CONTRAST = 2,
    WUI_TK_THEME_LIGHT = 3
} wui_tk_theme_preset;

/* Complete runtime color palette of the UI toolkit.
 * Obtain a valid default via wui_tk_palette_preset(WUI_TK_THEME_DARK). */
typedef struct wui_tk_palette {
    wui_tk_color background;
    wui_tk_color surface;
    wui_tk_color surface_raised;
    wui_tk_color surface_hover;

    wui_tk_color border;
    wui_tk_color border_strong;
    wui_tk_color monitor;
    wui_tk_color field;

    wui_tk_color text_primary;
    wui_tk_color text_secondary;
    wui_tk_color text_muted;

    wui_tk_color accent;
    wui_tk_color accent_hover;
    wui_tk_color accent_soft;

    wui_tk_color action;
    wui_tk_color action_hover;
    wui_tk_color action_active;

    wui_tk_color success;
    wui_tk_color warning;
    wui_tk_color danger;

    wui_tk_color window_close_hover;
    wui_tk_color window_close_active;

    wui_tk_color clip_selected;
    wui_tk_color clip_full;
    wui_tk_color clip_split;
    wui_tk_color clip_material;
    wui_tk_color clip_sequence;
    wui_tk_color clip_audio;
    wui_tk_color clip_caption;
    wui_tk_color clip_generated;
    wui_tk_color clip_effect;
    wui_tk_color clip_nested;

    wui_tk_color color_labels[16];
    wui_tk_color marker_colors[8];

    wui_tk_color marked_range;
    wui_tk_color waveform;
} wui_tk_palette;

/* Typography sizes, control paddings, and UI scale metrics in logical pixels. */
typedef struct wui_tk_metrics {
    float body_size;
    float small_size;
    float title_size;
    float hero_size;
    float top_bar_height;
    float panel_header_height;
    float panel_gap;
    float frame_padding_x;
    float frame_padding_y;
    float frame_rounding;
    float scale;
} wui_tk_metrics;

/* Returns a built-in validated palette for preset.
 * Unknown preset values fall back to WUI_TK_THEME_DARK. */
WUI_TK_EXPORT wui_tk_palette wui_tk_palette_preset(wui_tk_theme_preset preset);

/* Validates surface elevation ordering, >= 3.0:1 border_strong contrast,
 * >= 4.5:1 text_muted contrast, text luminance hierarchy, and >= 4.0:1 clip label contrast.
 * Returns WUI_TK_OK on success or WUI_TK_ERR_VALIDATION / WUI_TK_ERR_INVALID_ARG on failure.
 * When out_error is non-NULL, writes a static ASCII reason slice on failure or empty on success. */
WUI_TK_EXPORT wui_tk_status wui_tk_palette_validate(const wui_tk_palette *palette, wui_tk_str *out_error);

/* Returns the canonical lowercase ASCII name for preset (borrowed static storage). */
WUI_TK_EXPORT wui_tk_str wui_tk_theme_preset_name(wui_tk_theme_preset preset);

/* Parses name (trimmed, ASCII case-insensitive) into *out_preset.
 * Returns false and leaves *out_preset unchanged when name is unrecognized or out_preset is NULL. */
WUI_TK_EXPORT bool wui_tk_theme_preset_parse(wui_tk_str name, wui_tk_theme_preset *out_preset);

/* Returns default interface metrics scaled by scale (non-positive scale defaults to 1.0). */
WUI_TK_EXPORT wui_tk_metrics wui_tk_metrics_default(float scale);

/* Computes the standard control frame height:
 * round(body_size * scale) + 2 * round(frame_padding_y * scale).
 * Uses default 1.0 metrics when metrics is NULL. */
WUI_TK_EXPORT float wui_tk_metrics_frame_height(const wui_tk_metrics *metrics);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_PALETTE_H */
