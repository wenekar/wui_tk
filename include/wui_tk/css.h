/* CSS stylesheet parser, selector matcher, resolved style, and palette theme bridge. */

#ifndef WUI_TK_CSS_H
#define WUI_TK_CSS_H

#include "wui_tk/color.h"
#include "wui_tk/geom.h"
#include "wui_tk/palette.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#include <limits.h>
#include <math.h>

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

/* Overflow clipping and scroll behavior of a widget container on one axis. */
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

/* Unit discriminant for CSS lengths, sizing keywords, and unitless numbers.
 * WUI_TK_CSS_UNIT_NONE marks a missing or invalid value. WUI_TK_CSS_UNIT_NUMBER marks a
 * unitless number in val: the parser produces it for a unitless line-height, which is a
 * factor of the font size, and length resolution (wui_tk_css_value_resolve()) treats it
 * like WUI_TK_CSS_UNIT_AUTO. WUI_TK_CSS_UNIT_MAX_CONTENT marks max-content, which the parser
 * accepts for width and min-width: the width that a widget takes without a width limit. Widget
 * measurement and layout determine that width, and length resolution treats the unit like
 * WUI_TK_CSS_UNIT_AUTO. */
typedef enum wui_tk_css_unit {
    WUI_TK_CSS_UNIT_AUTO = 0,
    WUI_TK_CSS_UNIT_PX = 1,
    WUI_TK_CSS_UNIT_PERCENT = 2,
    WUI_TK_CSS_UNIT_EM = 3,
    WUI_TK_CSS_UNIT_REM = 4,
    WUI_TK_CSS_UNIT_CH = 5,
    WUI_TK_CSS_UNIT_NONE = 6,
    WUI_TK_CSS_UNIT_GROW = 7,
    WUI_TK_CSS_UNIT_NUMBER = 8,
    WUI_TK_CSS_UNIT_MAX_CONTENT = 9
} wui_tk_css_unit;

/* Pseudo-class bit flags tested during CSS selector matching. A selector
 * with several pseudo-classes matches when every one of its flags is set.
 * The surface sets WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE on the focused widget
 * unless the latest input was a pointer press. A key press that is neither
 * a shortcut (Ctrl, Alt, or Super held) nor a modifier, lock, or media key
 * sets it again. */
typedef enum wui_tk_css_pseudo {
    WUI_TK_CSS_PSEUDO_NONE = 0,
    WUI_TK_CSS_PSEUDO_HOVER = 1 << 0,
    WUI_TK_CSS_PSEUDO_ACTIVE = 1 << 1,
    WUI_TK_CSS_PSEUDO_FOCUS = 1 << 2,
    WUI_TK_CSS_PSEUDO_DISABLED = 1 << 3,
    WUI_TK_CSS_PSEUDO_CHECKED = 1 << 4,
    WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE = 1 << 5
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
    WUI_TK_CSS_HAS_OVERFLOW_X = 1u << 21,
    WUI_TK_CSS_HAS_POSITION = 1u << 22,
    WUI_TK_CSS_HAS_Z_INDEX = 1u << 23,
    WUI_TK_CSS_HAS_OVERFLOW_Y = 1u << 24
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
 * Zero-initialized {0} falls back to 1.0 DPI scale, default cell metrics, and the default
 * font size. */
typedef struct wui_tk_css_scale_ctx {
    float dpi_scale;
    float cell_w;
    float cell_h;
    /* Font size in physical pixels of retained widget text whose CSS and ancestors do not
     * set font-size, which rem font sizes scale. 0 or less selects
     * WUI_TK_CSS_DEFAULT_FONT_SIZE logical pixels at dpi_scale. */
    float font_size;
} wui_tk_css_scale_ctx;

/* Font size in logical pixels of retained widget text when neither CSS nor the scale context
 * (wui_tk_css_scale_ctx.font_size) sets one. */
#define WUI_TK_CSS_DEFAULT_FONT_SIZE 13.0f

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
    char font_family[128];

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
    uint8_t overflow_x;
    uint8_t position;
    uint8_t font_style;
    uint8_t overflow_y;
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

/* Replaces the rules in sheet with the embedded core UI stylesheet. Returns
 * WUI_TK_ERR_INVALID_ARG for a NULL sheet or WUI_TK_ERR_OUT_OF_MEMORY if the
 * stylesheet cannot be allocated. On failure, sheet retains its previous rules. */
WUI_TK_EXPORT wui_tk_status wui_tk_css_init_default(wui_tk_css_sheet *sheet);

/* Returns the shared default core stylesheet (lazily initialized, valid until wui_tk_css_shutdown). */
WUI_TK_EXPORT const wui_tk_css_sheet *wui_tk_css_default_sheet(void);

/* Releases the shared default core stylesheet. */
WUI_TK_EXPORT void wui_tk_css_shutdown(void);

/* Returns the number of compiled rules in sheet. */
WUI_TK_EXPORT size_t wui_tk_css_sheet_rule_count(const wui_tk_css_sheet *sheet);

/* Returns true when sheet includes the embedded core UI defaults. */
WUI_TK_EXPORT bool wui_tk_css_sheet_has_defaults(const wui_tk_css_sheet *sheet);

/* Marks whether sheet already accounts for core UI defaults (suppressing implicit core.css merge). */
WUI_TK_EXPORT void wui_tk_css_sheet_set_has_defaults(wui_tk_css_sheet *sheet, bool has_defaults);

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

/* Returns true when two resolved styles have identical layout-affecting properties, including
 * the font properties that change text measurement. */
WUI_TK_EXPORT bool wui_tk_css_style_layout_eq(
    const wui_tk_css_style *a,
    const wui_tk_css_style *b);

/* Returns a static ASCII description for a CSS diagnostic kind. */
WUI_TK_EXPORT wui_tk_str wui_tk_css_diagnostic_message(wui_tk_css_diagnostic_kind kind);

/* Parses a CSS color token: #rgb, #rgba, #rrggbb, #rrggbbaa, rgb(), rgba(),
 * a named color, or color-mix(in srgb, <color> [<percentage>], <color>
 * [<percentage>]) nested at most 8 calls deep. Returns false if text is not
 * exactly one color. */
WUI_TK_EXPORT bool wui_tk_css_parse_color(wui_tk_str text, wui_tk_color *out_color);

/* Parses a single CSS length or keyword value (auto, fit, grow, px, %, em, rem, ch). Returns
 * WUI_TK_CSS_UNIT_NONE for other text, including max-content, which depends on the property. */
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

#define WUI_TK_DEFAULT_CELL_W 8
#define WUI_TK_DEFAULT_CELL_H 16

/* Returns the default scale context (1x, 8x16 cell fallback, default font size). */
static inline wui_tk_css_scale_ctx wui_tk_css_scale_default(void) {
    wui_tk_css_scale_ctx ctx;
    ctx.dpi_scale = 1.0f;
    ctx.cell_w = WUI_TK_DEFAULT_CELL_W;
    ctx.cell_h = WUI_TK_DEFAULT_CELL_H;
    ctx.font_size = 0.0f;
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

/* Returns v when finite and strictly positive, else fallback. */
static inline float wui_tk_css_positive_or(float v, float fallback) {
    return (isfinite(v) && v > 0.0f) ? v : fallback;
}

/* Returns dpi_scale when finite and positive, else 1.0f. */
static inline float wui_tk_css_dpi_scale(float dpi_scale) {
    return wui_tk_css_positive_or(dpi_scale, 1.0f);
}

/* Stores a finite positive scale and device-pixel cell dimensions. Supplying a
 * scale without a valid dimension selects the scaled default for that axis.
 * Without a valid scale, only positive finite dimensions change. */
static inline void wui_tk_css_scale_set(
    wui_tk_css_scale_ctx *ctx,
    float dpi_scale,
    float cell_w,
    float cell_h) {
    if (!ctx) {
        return;
    }
    if (isfinite(dpi_scale) && dpi_scale > 0.0f) {
        ctx->dpi_scale = dpi_scale;
        cell_w = wui_tk_css_positive_or(cell_w, WUI_TK_DEFAULT_CELL_W * dpi_scale);
        cell_h = wui_tk_css_positive_or(cell_h, WUI_TK_DEFAULT_CELL_H * dpi_scale);
    }
    if (isfinite(cell_w) && cell_w > 0.0f) ctx->cell_w = cell_w;
    if (isfinite(cell_h) && cell_h > 0.0f) ctx->cell_h = cell_h;
}

/* Returns c with its alpha channel multiplied by opacity in [0, 1]. */
static inline wui_tk_color wui_tk_color_opacity(wui_tk_color c, float opacity) {
    if (!isfinite(opacity) || opacity <= 0.0f) {
        c.a = 0u;
        return c;
    }
    if (opacity >= 1.0f) {
        return c;
    }
    uint32_t a = (uint32_t)((float)c.a * opacity + 0.5f);
    c.a = (uint8_t)(a > 255u ? 255u : a);
    return c;
}

/* Rounds a float pixel value to int32_t, clamping to [0, INT32_MAX] when nonnegative. */
static inline int32_t wui_tk_css_float_to_int(float v, bool nonnegative) {
    if (nonnegative) {
        if (v >= 0.0f && v < 2147483648.0f) {
            return (int32_t)lroundf(v);
        }
        if (!isfinite(v) || v < 0.0f) {
            return 0;
        }
        return INT32_MAX;
    }
    if (v > -2147483648.0f && v < 2147483648.0f) {
        return (int32_t)lroundf(v);
    }
    if (!isfinite(v)) {
        return 0;
    }
    return v >= 2147483648.0f ? INT32_MAX : INT32_MIN;
}

/* Snaps a signed logical coordinate to a device pixel. Invalid scales select 1. */
static inline int32_t wui_tk_snap_px(float scale, float logical) {
    return wui_tk_css_float_to_int(logical * wui_tk_css_dpi_scale(scale), false);
}

/* Resolves an integer logical distance to device pixels. */
static inline int32_t wui_tk_px(float dpi_scale, int32_t px) {
    return wui_tk_snap_px(dpi_scale, (float)px);
}

/* Resolves px logical pixels to physical pixels under ctx. */
static inline int32_t wui_tk_ctx_px(const wui_tk_css_scale_ctx *ctx, int32_t px) {
    return wui_tk_px(ctx ? ctx->dpi_scale : 0.0f, px);
}

/* Resolves v to whole pixels with fallback when non-positive or overflowing. */
static inline int32_t wui_tk_css_ctx_size(
    const wui_tk_css_scale_ctx *ctx,
    wui_tk_css_value v,
    float fallback) {
    float resolved = wui_tk_css_value_resolve(v, 0.0f, fallback, ctx);
    if (!isfinite(resolved) || resolved <= 0.0f) {
        return (int32_t)fallback;
    }
    return resolved < (float)INT32_MAX ? wui_tk_css_float_to_int(resolved, true) : (int32_t)fallback;
}

/* Resolves v to a non-negative whole pixel inset. */
static inline int32_t wui_tk_css_ctx_inset(
    const wui_tk_css_scale_ctx *ctx,
    wui_tk_css_value v,
    float fallback) {
    int32_t px = wui_tk_css_ctx_size(ctx, v, fallback);
    return px < 0 ? 0 : px;
}

/* Resolves box edges into whole-pixel insets. */
static inline wui_tk_insets2i wui_tk_css_ctx_insets(
    const wui_tk_css_scale_ctx *ctx,
    wui_tk_css_box box,
    float fallback) {
    wui_tk_insets2i out;
    out.top = wui_tk_css_ctx_inset(ctx, box.edges[0], fallback);
    out.right = wui_tk_css_ctx_inset(ctx, box.edges[1], fallback);
    out.bottom = wui_tk_css_ctx_inset(ctx, box.edges[2], fallback);
    out.left = wui_tk_css_ctx_inset(ctx, box.edges[3], fallback);
    return out;
}

/* Resolves the border width on edge (0=top, 1=right, 2=bottom, 3=left) in pixels. */
static inline int32_t wui_tk_css_border_edge(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale,
    int edge) {
    if (!style || (style->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) == 0u) {
        return 0;
    }
    if (edge >= 0 && edge < 4 &&
        style->border_edges.edges[edge].unit != WUI_TK_CSS_UNIT_NONE &&
        style->border_edges.edges[edge].unit != WUI_TK_CSS_UNIT_AUTO) {
        return wui_tk_css_resolve_int(style->border_edges.edges[edge], 0.0f, 0.0f, scale, true);
    }
    return wui_tk_css_resolve_int(style->border_width, 0.0f, 0.0f, scale, true);
}

/* Returns the widest resolved border edge width of style in pixels (0 if no border color). */
static inline int32_t wui_tk_css_border_width(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale) {
    if (!style || (style->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) == 0u) {
        return 0;
    }
    if ((style->border_edges.edges[0].unit | style->border_edges.edges[1].unit |
         style->border_edges.edges[2].unit | style->border_edges.edges[3].unit) == 0u) {
        return wui_tk_css_resolve_int(style->border_width, 0.0f, 0.0f, scale, true);
    }
    int32_t width = 0;
    for (int edge = 0; edge < 4; edge++) {
        int32_t w = wui_tk_css_border_edge(style, scale, edge);
        if (w > width) {
            width = w;
        }
    }
    return width;
}

/* Resolves all four border widths (top, right, bottom, left) in pixels. */
static inline wui_tk_insets2i wui_tk_css_border_insets(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale) {
    wui_tk_insets2i out;
    if (!style || (style->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) == 0u) {
        out.top = 0;
        out.right = 0;
        out.bottom = 0;
        out.left = 0;
        return out;
    }
    if ((style->border_edges.edges[0].unit | style->border_edges.edges[1].unit |
         style->border_edges.edges[2].unit | style->border_edges.edges[3].unit) == 0u) {
        int32_t w = wui_tk_css_resolve_int(style->border_width, 0.0f, 0.0f, scale, true);
        out.top = w;
        out.right = w;
        out.bottom = w;
        out.left = w;
        return out;
    }
    out.top = wui_tk_css_border_edge(style, scale, 0);
    out.right = wui_tk_css_border_edge(style, scale, 1);
    out.bottom = wui_tk_css_border_edge(style, scale, 2);
    out.left = wui_tk_css_border_edge(style, scale, 3);
    return out;
}

/* Resolves the font-size of style to physical pixels as retained widget text does, or returns
 * fallback when style is NULL or does not set font-size. Pass the font size of the parent
 * element as fallback: em and percentage sizes scale fallback, rem sizes scale the font size
 * of scale (wui_tk_css_scale_ctx.font_size, or WUI_TK_CSS_DEFAULT_FONT_SIZE logical pixels at
 * dpi_scale when that field is 0 or less), and px and ch sizes resolve like other lengths.
 * A size that is 0 or less or not finite returns fallback, and other sizes are clamped to
 * [1, WUI_TK_SCENE_TEXT_MAX_SIZE_PX]. When a widget or one of its ancestors sets font-size,
 * the widget style from wui_tk_widget_resolved_style() contains the computed font-size in
 * px, rem, or ch, and the result at wui_tk_widget.style_scale equals the font size of the
 * widget's proportional text; otherwise that text uses the font size of the scale context. */
WUI_TK_EXPORT float wui_tk_css_font_size(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale,
    float fallback);

/* Resolves the line-height of style to physical pixels as retained widget text does, or
 * returns fallback when style is NULL, does not set line-height, sets it to normal, or sets
 * a value that resolves to 0 or less. A unitless number (WUI_TK_CSS_UNIT_NUMBER), a
 * percentage, and an em length scale the font size of style, which wui_tk_css_font_size()
 * returns with the font size of scale as its fallback; the font size of scale is
 * wui_tk_css_scale_ctx.font_size, or WUI_TK_CSS_DEFAULT_FONT_SIZE logical pixels at
 * dpi_scale when that field is 0 or less. rem lengths scale the font size of scale, and px
 * and ch lengths resolve like other lengths. When the widget style from
 * wui_tk_widget_resolved_style() sets a line-height that resolves to more than 0, the
 * result at wui_tk_widget.style_scale is the line height of the widget's proportional text
 * before that text rounds it up to whole pixels; that text uses the normal line height in
 * the cases that return fallback. */
WUI_TK_EXPORT float wui_tk_css_line_height(
    const wui_tk_css_style *style,
    const wui_tk_css_scale_ctx *scale,
    float fallback);

/* Returns CSS font-weight or fallback when unset. */
static inline int32_t wui_tk_css_font_weight(const wui_tk_css_style *style, int32_t fallback) {
    return (style && (style->has_flags & WUI_TK_CSS_HAS_FONT_WEIGHT) != 0u)
        ? style->font_weight
        : fallback;
}

/* Returns CSS font-style or fallback when unset. */
static inline wui_tk_css_font_style wui_tk_css_font_style_or(
    const wui_tk_css_style *style,
    wui_tk_css_font_style fallback) {
    return (style && (style->has_flags & WUI_TK_CSS_HAS_FONT_STYLE) != 0u)
        ? (wui_tk_css_font_style)style->font_style
        : fallback;
}

/* Returns the specified CSS overflow-x value of style, or fallback when unset. wui_tk
 * computes the value as CSS does: visible becomes auto and clip becomes hidden when
 * overflow-y is hidden, scroll, or auto. */
static inline wui_tk_css_overflow wui_tk_css_overflow_x_or(
    const wui_tk_css_style *style,
    wui_tk_css_overflow fallback) {
    return (style && (style->has_flags & WUI_TK_CSS_HAS_OVERFLOW_X) != 0u)
        ? (wui_tk_css_overflow)style->overflow_x
        : fallback;
}

/* Returns the specified CSS overflow-y value of style, or fallback when unset. wui_tk
 * computes the value as CSS does: visible becomes auto and clip becomes hidden when
 * overflow-x is hidden, scroll, or auto. */
static inline wui_tk_css_overflow wui_tk_css_overflow_y_or(
    const wui_tk_css_style *style,
    wui_tk_css_overflow fallback) {
    return (style && (style->has_flags & WUI_TK_CSS_HAS_OVERFLOW_Y) != 0u)
        ? (wui_tk_css_overflow)style->overflow_y
        : fallback;
}

/* Returns CSS position or fallback when unset. */
static inline wui_tk_css_position wui_tk_css_position_or(
    const wui_tk_css_style *style,
    wui_tk_css_position fallback) {
    return (style && (style->has_flags & WUI_TK_CSS_HAS_POSITION) != 0u)
        ? (wui_tk_css_position)style->position
        : fallback;
}

/* Resolves one inset edge (0=top, 1=right, 2=bottom, 3=left) or returns fallback when unset/auto. */
static inline int32_t wui_tk_css_inset(
    const wui_tk_css_style *style,
    int edge,
    const wui_tk_css_scale_ctx *scale,
    int32_t fallback) {
    if (!style || edge < 0 || edge > 3 ||
        style->inset[edge].unit == WUI_TK_CSS_UNIT_NONE ||
        style->inset[edge].unit == WUI_TK_CSS_UNIT_AUTO) {
        return fallback;
    }
    return wui_tk_css_resolve_int(style->inset[edge], 0.0f, 0.0f, scale, false);
}

/* Returns CSS z-index or fallback when unset. */
static inline int32_t wui_tk_css_z_index(const wui_tk_css_style *style, int32_t fallback) {
    return (style && (style->has_flags & WUI_TK_CSS_HAS_Z_INDEX) != 0u)
        ? style->z_index
        : fallback;
}

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_CSS_H */
