/* CSS stylesheet parser, selector matcher, resolved style, and palette theme bridge. */

#ifndef WUI_TK_CSS_H
#define WUI_TK_CSS_H

#include "wui_tk/color.h"
#include "wui_tk/geom.h"
#include "wui_tk/palette.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Flex container main-axis direction. */
typedef enum wui_tk_css_flex_direction {
    WUI_TK_CSS_FLEX_ROW = 0,
    WUI_TK_CSS_FLEX_COLUMN = 1
} wui_tk_css_flex_direction;

/* Cross-axis item alignment inside a flex container. */
typedef enum wui_tk_css_align {
    WUI_TK_CSS_ALIGN_STRETCH = 0,
    WUI_TK_CSS_ALIGN_START = 1,
    WUI_TK_CSS_ALIGN_CENTER = 2,
    WUI_TK_CSS_ALIGN_END = 3
} wui_tk_css_align;

/* Main-axis item distribution inside a flex container. */
typedef enum wui_tk_css_justify {
    WUI_TK_CSS_JUSTIFY_START = 0,
    WUI_TK_CSS_JUSTIFY_CENTER = 1,
    WUI_TK_CSS_JUSTIFY_END = 2,
    WUI_TK_CSS_JUSTIFY_SPACE_BETWEEN = 3,
    WUI_TK_CSS_JUSTIFY_SPACE_AROUND = 4,
    WUI_TK_CSS_JUSTIFY_SPACE_EVENLY = 5
} wui_tk_css_justify;

/* Layout positioning mode of a widget node. */
typedef enum wui_tk_css_position {
    WUI_TK_CSS_POSITION_STATIC = 0,
    WUI_TK_CSS_POSITION_RELATIVE = 1,
    WUI_TK_CSS_POSITION_ABSOLUTE = 2
} wui_tk_css_position;

/* Overflow clipping and scroll behavior of a widget container. */
typedef enum wui_tk_css_overflow {
    WUI_TK_CSS_OVERFLOW_VISIBLE = 0,
    WUI_TK_CSS_OVERFLOW_HIDDEN = 1,
    WUI_TK_CSS_OVERFLOW_CLIP = 2,
    WUI_TK_CSS_OVERFLOW_SCROLL = 3,
    WUI_TK_CSS_OVERFLOW_AUTO = 4
} wui_tk_css_overflow;

/* Font slant style selected by CSS font-style declarations. */
typedef enum wui_tk_css_font_style {
    WUI_TK_CSS_FONT_NORMAL = 0,
    WUI_TK_CSS_FONT_ITALIC = 1,
    WUI_TK_CSS_FONT_OBLIQUE = 2
} wui_tk_css_font_style;

/* Flex line wrapping mode. */
typedef enum wui_tk_css_flex_wrap {
    WUI_TK_CSS_WRAP_NONE = 0,
    WUI_TK_CSS_WRAP_WRAP = 1,
    WUI_TK_CSS_WRAP_REVERSE = 2
} wui_tk_css_flex_wrap;

/* Unit discriminant for CSS lengths and sizing keywords. */
typedef enum wui_tk_css_unit {
    WUI_TK_CSS_UNIT_AUTO = 0,
    WUI_TK_CSS_UNIT_PX = 1,
    WUI_TK_CSS_UNIT_PERCENT = 2,
    WUI_TK_CSS_UNIT_EM = 3,
    WUI_TK_CSS_UNIT_REM = 4,
    WUI_TK_CSS_UNIT_CH = 5,
    WUI_TK_CSS_UNIT_NONE = 6,
    WUI_TK_CSS_UNIT_GROW = 7
} wui_tk_css_unit;

/* Pseudo-class bit flags tested during CSS selector matching. */
typedef enum wui_tk_css_pseudo {
    WUI_TK_CSS_PSEUDO_NONE = 0,
    WUI_TK_CSS_PSEUDO_HOVER = 1 << 0,
    WUI_TK_CSS_PSEUDO_ACTIVE = 1 << 1,
    WUI_TK_CSS_PSEUDO_FOCUS = 1 << 2,
    WUI_TK_CSS_PSEUDO_DISABLED = 1 << 3,
    WUI_TK_CSS_PSEUDO_CHECKED = 1 << 4
} wui_tk_css_pseudo;

/* Presence bits stored in wui_tk_css_style.has_flags. */
typedef enum wui_tk_css_has_flag {
    WUI_TK_CSS_HAS_BG_COLOR = 1u << 0,
    WUI_TK_CSS_HAS_TEXT_COLOR = 1u << 1,
    WUI_TK_CSS_HAS_BORDER_COLOR = 1u << 2,
    WUI_TK_CSS_HAS_SHADOW = 1u << 3,
    WUI_TK_CSS_HAS_OPACITY = 1u << 4,
    WUI_TK_CSS_HAS_TRANSITION_DURATION = 1u << 5,
    WUI_TK_CSS_HAS_RIPPLE_DURATION = 1u << 6,
    WUI_TK_CSS_HAS_CURSOR = 1u << 7,
    WUI_TK_CSS_HAS_RIPPLE_COLOR = 1u << 8,
    WUI_TK_CSS_HAS_FLEX_DIRECTION = 1u << 9,
    WUI_TK_CSS_HAS_ALIGN_ITEMS = 1u << 10,
    WUI_TK_CSS_HAS_JUSTIFY_CONTENT = 1u << 11,
    WUI_TK_CSS_HAS_FLEX_WRAP = 1u << 12,
    WUI_TK_CSS_HAS_FLEX_GROW = 1u << 13,
    WUI_TK_CSS_HAS_FLEX_SHRINK = 1u << 14,
    WUI_TK_CSS_HAS_ALIGN_SELF = 1u << 15,
    WUI_TK_CSS_HAS_FONT_FAMILY = 1u << 16,
    WUI_TK_CSS_HAS_FONT_SIZE = 1u << 17,
    WUI_TK_CSS_HAS_FONT_WEIGHT = 1u << 18,
    WUI_TK_CSS_HAS_FONT_STYLE = 1u << 19,
    WUI_TK_CSS_HAS_LINE_HEIGHT = 1u << 20,
    WUI_TK_CSS_HAS_OVERFLOW = 1u << 21,
    WUI_TK_CSS_HAS_POSITION = 1u << 22,
    WUI_TK_CSS_HAS_Z_INDEX = 1u << 23
} wui_tk_css_has_flag;

/* Single CSS length or keyword value. Zero-initialized {0} represents WUI_TK_CSS_UNIT_AUTO. */
typedef struct wui_tk_css_value {
    float val;
    uint32_t unit;
} wui_tk_css_value;

/* Four CSS box edge values ordered top (0), right (1), bottom (2), left (3). */
typedef struct wui_tk_css_box {
    wui_tk_css_value edges[4];
} wui_tk_css_box;

/* Scale context used to resolve logical px, em, rem, and ch CSS values.
 * Zero-initialized {0} falls back to 1.0 DPI scale and default cell metrics. */
typedef struct wui_tk_css_scale_ctx {
    float dpi_scale;
    float cell_w;
    float cell_h;
} wui_tk_css_scale_ctx;

/* Complete resolved CSS style for a widget element. Zero-initialized {0} is valid. */
typedef struct wui_tk_css_style {
    wui_tk_css_value width;
    wui_tk_css_value height;
    wui_tk_css_value min_width;
    wui_tk_css_value min_height;
    wui_tk_css_value max_width;
    wui_tk_css_value max_height;

    wui_tk_css_box padding;
    wui_tk_css_box margin;
    wui_tk_css_box border_edges;

    wui_tk_css_value gap;
    wui_tk_css_value inset[4];

    wui_tk_color bg_color;
    wui_tk_color text_color;
    wui_tk_color border_color;
    wui_tk_color shadow_color;
    wui_tk_color ripple_color;

    wui_tk_css_value border_width;
    wui_tk_css_value border_radius;
    float opacity;
    float transition_duration;
    float flex_grow;
    float flex_shrink;

    wui_tk_css_value font_size;
    wui_tk_css_value line_height;
    int32_t font_weight;
    int32_t z_index;
    char font_family[48];

    wui_tk_css_value shadow_x;
    wui_tk_css_value shadow_y;
    wui_tk_css_value shadow_blur;

    uint32_t has_flags;
    uint8_t flex_direction;
    uint8_t align_items;
    uint8_t justify_content;
    uint8_t flex_wrap;
    uint8_t align_self;
    uint8_t cursor;
    uint8_t overflow;
    uint8_t position;
    uint8_t font_style;
    uint8_t reserved;
    uint16_t ripple_duration_ms;
} wui_tk_css_style;

/* Element identity fields tested by CSS selectors. Empty slices match absent attributes. */
typedef struct wui_tk_css_element {
    wui_tk_str class_name;
    wui_tk_str id_name;
    wui_tk_str tag_name;
} wui_tk_css_element;

/* CSS parser diagnostic categories. */
typedef enum wui_tk_css_diagnostic_kind {
    WUI_TK_CSS_DIAG_UNKNOWN_PROPERTY = 0,
    WUI_TK_CSS_DIAG_INVALID_VALUE = 1,
    WUI_TK_CSS_DIAG_INVALID_SYNTAX = 2,
    WUI_TK_CSS_DIAG_UNSUPPORTED_SELECTOR = 3
} wui_tk_css_diagnostic_kind;

/* Borrowed diagnostic emitted during CSS parsing.
 * property and value slices stay valid only until the callback returns. */
typedef struct wui_tk_css_diagnostic {
    uint32_t kind;
    uint32_t reserved;
    size_t line;
    size_t column;
    wui_tk_str property;
    wui_tk_str value;
} wui_tk_css_diagnostic;

/* Diagnostic callback invoked by wui_tk_css_parse_with_diagnostics(). */
typedef void (*wui_tk_css_diagnostic_fn)(const wui_tk_css_diagnostic *diagnostic, void *userdata);

/* Opaque internal storage of a compiled CSS stylesheet. */
struct wui_tk_css_sheet_impl;

/* Compiled CSS stylesheet holding rules, variables, and selector index.
 * Zero-initialized {0} is a valid empty stylesheet. */
typedef struct wui_tk_css_sheet {
    struct wui_tk_css_sheet_impl *impl;
} wui_tk_css_sheet;

/* Releases all rules, variables, and internal storage owned by sheet and resets *sheet to zero. */
WUI_TK_EXPORT void wui_tk_css_sheet_destroy(wui_tk_css_sheet *sheet);

/* Clears all rules and variables in sheet while keeping allocated backing storage. */
WUI_TK_EXPORT void wui_tk_css_sheet_clear(wui_tk_css_sheet *sheet);

/* Parses CSS text into sheet and reports diagnostics through report (may be NULL).
 * Never reads css_text.data when css_text.len == 0. */
WUI_TK_EXPORT wui_tk_status wui_tk_css_parse_with_diagnostics(
    wui_tk_css_sheet *sheet,
    wui_tk_str css_text,
    wui_tk_css_diagnostic_fn report,
    void *userdata);

/* Parses CSS text into sheet, ignoring non-fatal diagnostics. */
WUI_TK_EXPORT wui_tk_status wui_tk_css_parse(wui_tk_css_sheet *sheet, wui_tk_str css_text);

/* Parses CSS text with deferred var() resolution until appended to a base sheet. */
WUI_TK_EXPORT wui_tk_status wui_tk_css_parse_deferred(
    wui_tk_css_sheet *sheet,
    wui_tk_str css_text,
    wui_tk_css_diagnostic_fn report,
    void *userdata);

/* Appends rules and custom properties from src into dst and resolves deferred var() entries. */
WUI_TK_EXPORT wui_tk_status wui_tk_css_sheet_append(wui_tk_css_sheet *dst, const wui_tk_css_sheet *src);

/* Populates sheet with generated base rules and custom properties derived from palette and metrics.
 * Uses WUI_TK_THEME_DARK and 1.0 default metrics when palette or metrics is NULL. */
WUI_TK_EXPORT wui_tk_status wui_tk_css_from_palette(
    wui_tk_css_sheet *sheet,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics);

/* Resolves the style of an element from its class, id, tag, and pseudo-class flags into *out_style. */
WUI_TK_EXPORT void wui_tk_css_style_resolve(
    const wui_tk_css_sheet *sheet,
    wui_tk_str class_name,
    wui_tk_str id_name,
    wui_tk_str tag_name,
    uint32_t pseudo_flags,
    wui_tk_css_style *out_style);

/* Resolves the style of element with ancestor chain ancestors[0..ancestor_count - 1]
 * ordered from root down to parent. */
WUI_TK_EXPORT void wui_tk_css_style_resolve_node(
    const wui_tk_css_sheet *sheet,
    const wui_tk_css_element *element,
    uint32_t pseudo_flags,
    const wui_tk_css_element *ancestors,
    size_t ancestor_count,
    wui_tk_css_style *out_style);

/* Resolves a single CSS length value to logical/device pixels under ctx. */
WUI_TK_EXPORT float wui_tk_css_value_resolve(
    wui_tk_css_value v,
    float parent_dim,
    float auto_val,
    const wui_tk_css_scale_ctx *ctx);

/* Resolves CSS value v to a rounded non-negative integer or signed pixel value. */
WUI_TK_EXPORT int32_t wui_tk_css_resolve_int(
    wui_tk_css_value v,
    float parent_dim,
    float auto_val,
    const wui_tk_css_scale_ctx *ctx,
    bool nonnegative);

/* Resolves the four edges of box into wui_tk_insets2i against basis. */
WUI_TK_EXPORT wui_tk_insets2i wui_tk_css_resolve_insets(
    wui_tk_css_box box,
    wui_tk_vec2i basis,
    const wui_tk_css_scale_ctx *ctx,
    bool nonnegative);

/* Returns true when two resolved styles have identical layout-affecting properties. */
WUI_TK_EXPORT bool wui_tk_css_style_layout_eq(
    const wui_tk_css_style *a,
    const wui_tk_css_style *b);

/* Returns a static ASCII description for a CSS diagnostic kind. */
WUI_TK_EXPORT wui_tk_str wui_tk_css_diagnostic_message(wui_tk_css_diagnostic_kind kind);

/* Parses a CSS color token (#rgb/#rgba/#rrggbb/#rrggbbaa, rgb(), rgba(), or named). */
WUI_TK_EXPORT bool wui_tk_css_parse_color(wui_tk_str text, wui_tk_color *out_color);

/* Parses a single CSS length or keyword value (auto, fit, grow, px, %, em, rem, ch). */
WUI_TK_EXPORT wui_tk_css_value wui_tk_css_parse_value(wui_tk_str text);

/* One 1D flex distribution item used by wui_tk_flex_distribute_space(). */
typedef struct wui_tk_flex_item {
    float size;
    float min_size;
    float max_size;
    float grow;
    float shrink;
    uint8_t can_grow;
    uint8_t can_shrink;
    uint8_t reserved[2];
} wui_tk_flex_item;

/* Water-filling 1D flex space distributor shared with layout engines.
 * Grows items toward uniform weighted level when remaining_space > 0 or compresses
 * resizable items toward their min_size when remaining_space < 0.
 * scratch_indices may be NULL or an array of at least count elements.
 * Returns any unabsorbed remaining space. */
WUI_TK_EXPORT float wui_tk_flex_distribute_space(
    wui_tk_flex_item *items,
    size_t count,
    float remaining_space,
    size_t *scratch_indices);

/* Returns default scale context (1.0 DPI scale, 8x16 cell fallback). */
static inline wui_tk_css_scale_ctx wui_tk_css_scale_default(void) {
    wui_tk_css_scale_ctx ctx;
    ctx.dpi_scale = 1.0f;
    ctx.cell_w = 8.0f;
    ctx.cell_h = 16.0f;
    return ctx;
}

/* Constructs a wui_tk_css_value from scalar and unit. */
static inline wui_tk_css_value wui_tk_css_val(float val, wui_tk_css_unit unit) {
    wui_tk_css_value out;
    out.val = val;
    out.unit = (uint32_t)unit;
    return out;
}

/* Returns effective opacity of s in [0, 1], defaulting to 1.0 when unset. */
static inline float wui_tk_css_effective_opacity(const wui_tk_css_style *s) {
    if (!s || (s->has_flags & WUI_TK_CSS_HAS_OPACITY) == 0u) {
        return 1.0f;
    }
    return wui_tk_clamp_f(s->opacity, 0.0f, 1.0f);
}

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_CSS_H */
