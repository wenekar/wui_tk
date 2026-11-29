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

/* Contrast-validating fluent builder starting from a base palette (defaults to Dark). */
typedef struct wui_tk_palette_builder {
    wui_tk_palette palette;
    bool derive_accent;
    bool has_explicit_accent_derived;
    bool initialized;
} wui_tk_palette_builder;

/* Initializes builder from base (or WUI_TK_THEME_DARK defaults when base is NULL). */
WUI_TK_EXPORT void wui_tk_palette_builder_init(
    wui_tk_palette_builder *builder,
    const wui_tk_palette *base);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_surfaces(
    wui_tk_palette_builder *builder,
    wui_tk_color background,
    wui_tk_color surface,
    wui_tk_color surface_raised);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_surface_hover(
    wui_tk_palette_builder *builder,
    wui_tk_color hover);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_field(
    wui_tk_palette_builder *builder,
    wui_tk_color field);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_monitor(
    wui_tk_palette_builder *builder,
    wui_tk_color monitor);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_borders(
    wui_tk_palette_builder *builder,
    wui_tk_color border,
    wui_tk_color border_strong);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_text(
    wui_tk_palette_builder *builder,
    wui_tk_color primary,
    wui_tk_color secondary,
    wui_tk_color muted);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_accent(
    wui_tk_palette_builder *builder,
    wui_tk_color accent);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_accent_derived(
    wui_tk_palette_builder *builder,
    wui_tk_color hover,
    wui_tk_color soft,
    wui_tk_color marked_range);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_actions(
    wui_tk_palette_builder *builder,
    wui_tk_color action,
    wui_tk_color hover,
    wui_tk_color active);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_semantics(
    wui_tk_palette_builder *builder,
    wui_tk_color success,
    wui_tk_color warning,
    wui_tk_color danger);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_clip_colors(
    wui_tk_palette_builder *builder,
    wui_tk_color full,
    wui_tk_color split,
    wui_tk_color material,
    wui_tk_color sequence,
    wui_tk_color audio);

WUI_TK_EXPORT wui_tk_palette_builder *wui_tk_palette_builder_color_label(
    wui_tk_palette_builder *builder,
    size_t index,
    wui_tk_color color);

/* Derives dependent accent colors when requested and validates the built palette. */
WUI_TK_EXPORT wui_tk_status wui_tk_palette_builder_build(
    const wui_tk_palette_builder *builder,
    wui_tk_palette *out_palette,
    wui_tk_str *out_error);

/* Returns the currently active process-wide UI palette (defaults to Dark preset). */
WUI_TK_EXPORT wui_tk_palette wui_tk_theme_get(void);

/* Replaces the active process-wide palette unconditionally and increments the theme epoch. */
WUI_TK_EXPORT void wui_tk_theme_set(const wui_tk_palette *palette);

/* Validates palette and applies the palette on success, incrementing the theme epoch. */
WUI_TK_EXPORT wui_tk_status wui_tk_theme_apply_palette(
    const wui_tk_palette *palette,
    wui_tk_str *out_error);

/* Switches the active theme to preset and increments the theme epoch. */
WUI_TK_EXPORT void wui_tk_theme_apply_preset(wui_tk_theme_preset preset);

/* Returns the monotonic theme epoch counter (starts at 1). */
WUI_TK_EXPORT uint64_t wui_tk_theme_epoch(void);

/* Updates the active UI scale factor (non-positive values clamp to 1.0). */
WUI_TK_EXPORT void wui_tk_theme_set_scale(float scale);

/* Returns the active UI scale factor. */
WUI_TK_EXPORT float wui_tk_theme_scale(void);

/* Scales logical pixels by the active UI scale factor. */
WUI_TK_EXPORT float wui_tk_theme_px(float pixels);

/* Returns the standard control frame height at the active UI scale factor. */
WUI_TK_EXPORT float wui_tk_theme_frame_height(void);

/* Returns default metrics populated at the active UI scale factor. */
WUI_TK_EXPORT wui_tk_metrics wui_tk_theme_metrics(void);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_PALETTE_H */
