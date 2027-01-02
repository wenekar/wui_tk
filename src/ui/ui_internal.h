/* Internal retained widget tree, layout, style context, and surface coordination helpers. */

#ifndef WUI_TK_UI_INTERNAL_H
#define WUI_TK_UI_INTERNAL_H

#include "wui_tk/css.h"
#include "wui_tk/custom.h"
#include "wui_tk/font.h"
#include "wui_tk/scene.h"
#include "widgets_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wui_tk_scroll_hit;

/* A missing callback selects default layout or leaves input to another widget. */
static inline bool wui_tk_has_layout(const wui_tk_widget *w) {
    return w->ops && (w->ops->layout || w->ops->layout_px);
}

static inline bool wui_tk_has_measure(const wui_tk_widget *w) {
    return w->ops && (w->ops->measure || w->ops->measure_px);
}

static inline bool wui_tk_has_tooltip(const wui_tk_widget *w) {
    return w->ops && (w->ops->tooltip || w->ops->tooltip_px);
}

static inline bool wui_tk_has_event(const wui_tk_widget *w) {
    return w->ops && (w->ops->event || w->ops->event_px);
}

wui_tk_vec2i wui_tk_custom_measure_px(const wui_tk_widget *widget, wui_tk_constraints limits);
wui_tk_vec2i wui_tk_custom_content_px(const wui_tk_widget *widget);
wui_tk_cursor wui_tk_custom_cursor_at(const wui_tk_widget *widget, wui_tk_vec2i pos);
bool wui_tk_custom_deliver(wui_tk_widget *widget, const wui_tk_ui_event *raw);
wui_tk_vec2f wui_tk_scroll_axes_raw(const wui_tk_pointer_event *pointer, bool *distance);

/* Returns true when the style of widget sets width or min-width to max-content, so that its
 * size depends on impl.max_content_width. */
static inline bool wui_tk_widget_sizes_to_max_content(const wui_tk_widget *widget) {
    return widget->style.width.unit == WUI_TK_CSS_UNIT_MAX_CONTENT ||
           widget->style.min_width.unit == WUI_TK_CSS_UNIT_MAX_CONTENT;
}

/* Zero selects automatic sizing. Keep a positive request fixed even below 1x. */
static inline int32_t wui_tk_fixed_axis_px(const wui_tk_widget *widget, int axis) {
    int32_t size = axis == 0 ? widget->impl.fixed_size.x : widget->impl.fixed_size.y;
    if (size == 0 || widget->impl.fixed_device_pixels || widget->style_scale.dpi_scale == 1.0f) {
        return size;
    }
    return wui_tk_max_i32(1, wui_tk_ctx_px(&widget->style_scale, size));
}

/* Box layout parameters resolved from widget state and CSS. */
typedef struct wui_tk_box_params {
    wui_tk_insets2i padding;
    int32_t gap;
    uint8_t direction;
    uint8_t align;
    uint8_t justify;
    uint8_t wrap;
    bool has_justify;
} wui_tk_box_params;

/* Internal invalidation bit tracking whether a widget or any descendant needs CSS style
 * resolution. Stored in the unused high bit of wui_tk_widget_impl.invalidation. */
#define WUI_TK_WIDGET_INVALIDATE_SUBTREE_STYLE ((uint8_t)(1u << 7))

/* Returns true when a and b resolve CSS values identically. */
static inline bool wui_tk_css_scale_eq(const wui_tk_css_scale_ctx *a, const wui_tk_css_scale_ctx *b) {
    return a->dpi_scale == b->dpi_scale && a->cell_w == b->cell_w && a->cell_h == b->cell_h &&
           a->font_size == b->font_size;
}

/* Starts a new style generation, so the next style pass resolves every widget again and
 * invalidates its measurement. */
void wui_tk_style_context_touch(wui_tk_style_context *context);

/* Resolves the styles of root and its subtree like wui_tk_style_context_apply(). root, which
 * has no parent, inherits the font properties of font_parent (NULL inherits none), and a
 * change of those properties restyles the subtree. */
void wui_tk_style_context_apply_inherit(
    wui_tk_style_context *context,
    struct wui_tk_widget *root,
    const wui_tk_css_style *font_parent);

/* Returns an unexpanded :root variable, borrowed until the sheet changes, or NULL. */
const char *wui_tk_css_raw_variable(const wui_tk_css_sheet *sheet, const char *name);

/* Style & part-cache internal helpers (src/ui/css.c, src/ui/style_context.c). */
/* Returns true when sheet has any rule whose target part matches element and
   tests at least one bit in pseudo_mask. */
bool wui_tk_css_sheet_has_pseudo(
    const wui_tk_css_sheet *sheet,
    const wui_tk_css_element *element,
    uint32_t pseudo_mask);
/* Returns true when a and b match across every resolved CSS property field. */
bool wui_tk_css_style_eq(const wui_tk_css_style *a, const wui_tk_css_style *b);
/* Returns the font size in physical pixels that rem font lengths scale: scale->font_size
 * when positive, or WUI_TK_CSS_DEFAULT_FONT_SIZE logical pixels at the DPI scale. */
float wui_tk_css_root_font_size(const wui_tk_css_scale_ctx *scale);
/* Resolves font-size value v of an element whose parent has font size parent, clamped to
 * the sizes that text runs accept. Returns parent for keywords and for sizes that are not
 * positive. */
float wui_tk_css_resolve_font_size(
    wui_tk_css_value v,
    float parent,
    const wui_tk_css_scale_ctx *scale);
/* Resolves line-height value v of an element with font size size, or returns 0 for normal
 * and for heights that are not positive. */
float wui_tk_css_resolve_line_height(
    wui_tk_css_value v,
    float size,
    const wui_tk_css_scale_ctx *scale);
/* Returns true when widget is a label whose active sub-parts observe any bit in
   pseudo_mask under sheet. */
bool wui_tk_label_observes_pseudo(
    const struct wui_tk_widget *widget,
    const wui_tk_css_sheet *sheet,
    uint32_t pseudo_mask);
const wui_tk_css_sheet *wui_tk_widget_sheet(const struct wui_tk_widget *widget);
const wui_tk_css_style *wui_tk_widget_part_ptr(
    const struct wui_tk_widget *widget,
    wui_tk_part_id part,
    unsigned pseudo_flags);
static inline const wui_tk_css_style *wui_tk_widget_part_ref(
    const struct wui_tk_widget *widget,
    wui_tk_part_id part,
    unsigned pseudo_flags,
    wui_tk_css_style *fallback) {
    const wui_tk_css_style *p = wui_tk_widget_part_ptr(widget, part, pseudo_flags);
    if (p) {
        return p;
    }
    *fallback = wui_tk_widget_part(widget, part, pseudo_flags);
    return fallback;
}
void wui_tk_widget_part_cache_stale(struct wui_tk_widget *widget);
void wui_tk_widget_part_cache_stale_subtree(struct wui_tk_widget *widget);
void wui_tk_widget_part_cache_free(struct wui_tk_widget *widget);

/* Internal Unicode cell fitting helper returning both byte length and fitted cell count
 * (src/base/unicode/uax29.c). */
size_t wui_tk_utf8_fit_cells_ex(wui_tk_str s, int cap_cells, int32_t *out_cells);

struct wui_tk_button;
/* Sets the checked style state while preserving other button states. */
void wui_tk_button_set_checked_internal(struct wui_tk_button *button, bool checked);
void wui_tk_button_take_text(struct wui_tk_button *button, char *text);

/* Widget tree internal lifecycle & dispatch helpers (src/ui/widget.c). */
bool wui_tk_widget_finish_new(struct wui_tk_widget *widget, struct wui_tk_widget *parent, bool initialized);
bool wui_tk_widget_notify_with_fallback(
    wui_tk_widget *source,
    wui_tk_action action,
    bool (*fallback)(wui_tk_widget *source, const wui_tk_action *action));
void wui_tk_widget_storage_enter(void);
void wui_tk_widget_storage_leave(void);
/* Stack-allocated watch cleared by wui_tk_widget_destroy() before a caller can free a
 * caller-owned widget during a callback. */
typedef struct wui_tk_widget_watch {
    const struct wui_tk_widget *widget;
    struct wui_tk_widget_watch *previous;
} wui_tk_widget_watch;
void wui_tk_widget_watch_push(wui_tk_widget_watch *watch, const struct wui_tk_widget *widget);
void wui_tk_widget_watch_pop(wui_tk_widget_watch *watch);
/* Forgets cached sizes during layout without scheduling another pass. */
void wui_tk_widget_forget_measurements(const wui_tk_widget *widget);
void wui_tk_widget_mark_style_dirty(struct wui_tk_widget *widget);
void wui_tk_widget_borrow_style_identity(
    wui_tk_widget *widget, const char *class_name, const char *id_name, const char *tag_name);
void wui_tk_widget_set_builtin_identity(
    wui_tk_widget *widget, const char *class_name, const char *tag_name);
wui_tk_status wui_tk_widget_copy_classes(const char *builtin, wui_tk_str classes, char **acopy);
void wui_tk_widget_prepare(struct wui_tk_widget *widget);
void wui_tk_widget_attach(struct wui_tk_widget *widget, struct wui_tk_surface *surface);
void wui_tk_widget_detach(struct wui_tk_widget *widget);
bool wui_tk_widget_bubble(struct wui_tk_widget *target, const wui_tk_ui_event *event);
bool wui_tk_widget_bubble_to(struct wui_tk_widget *target, const struct wui_tk_widget *last, const wui_tk_ui_event *event);
bool wui_tk_widget_deliver(struct wui_tk_widget *widget, const wui_tk_ui_event *event);
struct wui_tk_widget *wui_tk_widget_hit_test_tree(struct wui_tk_widget *root, wui_tk_vec2i pos);
/* Hit tests like wui_tk_widget_hit_test_tree() and reports in bar, unless it is NULL, the
 * scrollbar that is the topmost element at pos. A scrollbar hit returns its scroll
 * container. */
struct wui_tk_widget *wui_tk_widget_hit_test_ex(
    struct wui_tk_widget *root, wui_tk_vec2i pos, struct wui_tk_scroll_hit *bar);
/* Returns the widget inside root, or inside its open modal, at which an unconsumed wheel
 * event at pos starts scrolling: the topmost widget that wui_tk_widget_hit_test_tree() can
 * hit or that is a container with user scroll axes. Returns NULL when neither lies under
 * pos, also inside an open modal. */
struct wui_tk_widget *wui_tk_widget_wheel_target(struct wui_tk_widget *root, wui_tk_vec2i pos);
struct wui_tk_widget *wui_tk_widget_modal(struct wui_tk_widget *root);
bool wui_tk_widget_visible(const struct wui_tk_widget *widget);
bool wui_tk_widget_is_ancestor(const struct wui_tk_widget *ancestor, const struct wui_tk_widget *widget);
uint64_t wui_tk_widget_tick(struct wui_tk_widget *widget, uint64_t now_ms);
uint64_t wui_tk_widget_animate_style(struct wui_tk_widget *widget, uint64_t now_ms);
/* Returns true when widget has focus and the surface shows focus rings, the
   state that the :focus-visible pseudo-class matches. */
bool wui_tk_widget_focus_visible(const struct wui_tk_widget *widget);
/* Returns the width of a line that a widget paints without a CSS border
   width, such as a focus ring: one CSS pixel at the widget's DPI scale, and
   at least one device pixel. */
int32_t wui_tk_widget_hairline_width(const struct wui_tk_widget *widget);

/* Retained widget text (src/ui/text.c). A widget resolves a text font from CSS font
 * properties. With a font session attached to its surface, the font measures with the
 * session text helpers and draws pixel-space text runs (WUI_TK_OP_TEXT_RUN); without one,
 * the font measures with the cell metrics of the scale context and draws cell-grid text
 * (WUI_TK_OP_GRID_TEXT), so fontless surfaces lay out deterministically. Every length is in
 * physical pixels. */

/* Flags of wui_tk_ui_font_resolve(). */
enum {
    /* Selects bold cell-grid text, and weight 700 unless the style passed to
     * wui_tk_ui_font_resolve() sets font-weight itself; a weight that the inherit style
     * supplies does not override it. */
    WUI_TK_UI_FONT_BOLD = 1u << 0,
    /* Selects the faces of WUI_TK_FONT_ICON for text without a CSS font-family. */
    WUI_TK_UI_FONT_ICON = 1u << 1
};

typedef struct wui_tk_ui_font {
    /* Font session of proportional text, or NULL for cell metrics. */
    wui_tk_font_session *session;
    /* Proportional text style; family borrows the font-family of a resolved CSS style. */
    wui_tk_font_text_style style;
    /* Cell metrics and flags of cell-grid text. */
    wui_tk_grid_text_style grid;
    /* Height of a line box. */
    int32_t line_h;
    /* Distance from the top of a line box to the vertical center of capital letters, or to
     * the line center for icon faces. */
    float cap_y;
    /* Hash of everything that changes measurement: the session, its font epoch, the style,
     * the line height, and the cell metrics. Caches of measured text compare it. */
    uint64_t key;
} wui_tk_ui_font;

/* Resolves the text font of CSS style, reading each font property that style does not set
 * from inherit (NULL reads none), at scale. session NULL selects cell metrics, and so does a
 * session whose fonts fail to load. */
void wui_tk_ui_font_resolve(
    wui_tk_ui_font *afont,
    wui_tk_font_session *session,
    const wui_tk_css_scale_ctx *scale,
    const wui_tk_css_style *style,
    const wui_tk_css_style *inherit,
    uint32_t flags);
/* Resolves the text font of widget: of part (a sub-part style of widget) when non-NULL, with
 * the widget style supplying the font properties that part does not set, or of the widget
 * style. Uses the font session of the widget's surface. */
void wui_tk_widget_font(
    const struct wui_tk_widget *widget,
    const wui_tk_css_style *part,
    uint32_t flags,
    wui_tk_ui_font *afont);
/* Returns the line height in physical pixels of the text of widget: the line box of its font
 * on a proportional surface. On a fontless surface, returns the CSS line-height of the
 * widget style, resolved as for proportional text and rounded up to whole pixels, or the
 * cell height when line-height is normal, unset, or resolves to 0 or less. */
int32_t wui_tk_widget_line_height(const struct wui_tk_widget *widget);
/* Returns the advance width of the first line of text. */
float wui_tk_ui_text_advance(const wui_tk_ui_font *font, wui_tk_str text);
/* Returns the advance width of the first line of text rounded up to whole pixels. */
int32_t wui_tk_ui_text_width(const wui_tk_ui_font *font, wui_tk_str text);
/* Returns the byte length of the longest prefix of text, ending on a grapheme cluster
 * boundary, whose width fits max_w, and writes that width to awidth when non-NULL. */
size_t wui_tk_ui_text_fit(
    const wui_tk_ui_font *font, wui_tk_str text, int32_t max_w, int32_t *awidth);
/* Fits text to max_w like wui_tk_ui_text_fit(), leaving room for a trailing U+2026 when the
 * whole text does not fit. Writes the prefix width to awidth and the width of the ellipsis
 * to draw after the prefix to aellipsis_w: 0 when the whole text fits or when the ellipsis
 * alone is wider than max_w. */
size_t wui_tk_ui_text_fit_ellipsis(
    const wui_tk_ui_font *font, wui_tk_str text, int32_t max_w,
    int32_t *awidth, int32_t *aellipsis_w);
/* Returns the caret x of byte offset on the first line of text, rounded to whole pixels. */
int32_t wui_tk_ui_text_caret_x(const wui_tk_ui_font *font, wui_tk_str text, size_t offset);
/* Returns the byte offset of the caret position nearest to x on the first line of text. */
size_t wui_tk_ui_text_offset_at(const wui_tk_ui_font *font, wui_tk_str text, int32_t x);
/* Returns the line box top that centers one line of text vertically in the span of height h
 * that starts at y: proportional text centers its capital letters, and cell-grid text
 * centers its cell, rounding a half pixel down or, when half_up is true, up. */
int32_t wui_tk_ui_text_center_y(const wui_tk_ui_font *font, int32_t y, int32_t h, bool half_up);
/* Like wui_tk_ui_text_center_y(), and writes the fractional residual (ideal unrounded top
 * minus the returned integer top) to acenter_y_offset when non-NULL so line-centered icon
 * glyphs snap once to the span center. */
int32_t wui_tk_ui_text_center_y_offset(
    const wui_tk_ui_font *font, int32_t y, int32_t h, bool half_up, float *acenter_y_offset);
/* Records one line of text in scene with its line box at the top-left corner of box. */
bool wui_tk_ui_text_draw(
    const wui_tk_ui_font *font,
    wui_tk_scene *scene,
    wui_tk_rect2i box,
    wui_tk_color color,
    wui_tk_str text);
/* Like wui_tk_ui_text_draw(), passing center_y_offset_px from
 * wui_tk_ui_text_center_y_offset() for line-centered icon glyphs. */
bool wui_tk_ui_text_draw_offset(
    const wui_tk_ui_font *font,
    wui_tk_scene *scene,
    wui_tk_rect2i box,
    wui_tk_color color,
    wui_tk_str text,
    float center_y_offset_px);

/* Built-in icons (src/ui/svg_icon.c). tools/embed_svg.py converts each file of
 * assets/ui/icons/ at build time, and the entry name is the upper-case file name. */
/* Returns the ink width of icon id in physical pixels, rounded up, for a view box of size
 * pixels, or 0 for WUI_TK_SVG_NONE. */
int32_t wui_tk_svg_icon_width(wui_tk_svg_icon_id id, int32_t size);
/* Records icon id in scene with its view box scaled to size pixels and centered in box,
 * including a half pixel when the box has an odd extent. Records nothing for
 * WUI_TK_SVG_NONE. Returns false when scene rejects an op. */
bool wui_tk_svg_icon_draw(
    wui_tk_scene *scene, wui_tk_svg_icon_id id, wui_tk_rect2i box, int32_t size,
    wui_tk_color color);

/* Returns the font session of the surface that widget is attached to, or NULL. */
wui_tk_font_session *wui_tk_widget_fonts(const struct wui_tk_widget *widget);
/* Returns the layout epoch of session (wui_tk_font_get_layout_epoch()), or 0 when session is
 * NULL. The value changes when text measurement can change, and device pixel ratio switches
 * and glyph atlas changes leave it unchanged. */
uint64_t wui_tk_ui_font_epoch(const wui_tk_font_session *session);

/* Scene painting internal entry point (src/ui/paint.c). */
bool wui_tk_widget_append_scene(const struct wui_tk_widget *root, wui_tk_scene *scene);

wui_tk_status wui_tk_widget_set_tooltip_str(struct wui_tk_widget *widget, wui_tk_str text);

/* Retained tooltip helpers (src/ui/tooltip.c). The surface creates its tooltip state on
   first use and shows the tooltip in an internal label outside the widget tree and the
   overlay list. A dismissal (pointer press, wheel, keyboard input, pointer capture) keeps
   the owner suppressed until the pointer reaches another owner or region, and no tooltip
   appears during a pointer capture or a scrollbar press; a cancellation
   (window focus loss, viewport change, root replacement) drops the owner. Forgetting a
   subtree runs no application callbacks, and a tooltip change defers evaluation to the
   prepare pass because the setter can run inside an event handler. */
void wui_tk_surface_tooltip_pointer(struct wui_tk_surface *surface, uint64_t time_ms);
void wui_tk_surface_tooltip_dismiss(struct wui_tk_surface *surface);
void wui_tk_surface_tooltip_cancel(struct wui_tk_surface *surface);
void wui_tk_surface_tooltip_forget(struct wui_tk_surface *surface, const struct wui_tk_widget *subtree);
void wui_tk_surface_tooltip_sync_modal(struct wui_tk_surface *surface, const struct wui_tk_widget *modal);
void wui_tk_surface_tooltip_changed(struct wui_tk_surface *surface, const struct wui_tk_widget *widget);
void wui_tk_surface_tooltip_prepare(struct wui_tk_surface *surface);
void wui_tk_surface_tooltip_layout(struct wui_tk_surface *surface);
void wui_tk_surface_tooltip_tick(struct wui_tk_surface *surface, uint64_t now_ms);
uint64_t wui_tk_surface_tooltip_deadline(const struct wui_tk_surface *surface);
/* Returns NULL while no tooltip is visible. */
struct wui_tk_widget *wui_tk_surface_tooltip_widget(const struct wui_tk_surface *surface);
void wui_tk_surface_tooltip_finish(struct wui_tk_surface *surface);

/* Surface internal coordination helpers (src/ui/surface.c). */
/* Returns true if the caller must end the operation. Nested work shares the outer guard. */
bool wui_tk_surface_begin_work(struct wui_tk_surface *surface);
/* Drains posts that can destroy surface before this call returns. */
void wui_tk_surface_end_work(struct wui_tk_surface *surface);
void wui_tk_surface_forget(struct wui_tk_surface *surface, struct wui_tk_widget *subtree);
bool wui_tk_surface_drop_overlay(struct wui_tk_surface *surface, struct wui_tk_widget *overlay);
void wui_tk_surface_sync_modal(struct wui_tk_surface *surface);
void wui_tk_surface_sync_pseudo_chain(struct wui_tk_surface *surface, struct wui_tk_widget *leaf);

/* Overflow scroll containers (src/ui/scroll.c). A scroll container is a widget whose
 * computed CSS overflow is hidden, scroll, or auto, which CSS makes true of both axes or of
 * neither; axis 0 is x and axis 1 is y. */
#define WUI_TK_SCROLL_AXIS_X ((uint8_t)1u)
#define WUI_TK_SCROLL_AXIS_Y ((uint8_t)2u)

/* Scroll state that a widget allocates the first time it lays out as a scroll container or
 * receives an offset. offset is the requested offset, and applied is the offset by which
 * layout translated the children. They can differ while layout is pending or in progress. */
typedef struct wui_tk_widget_scroll {
    wui_tk_vec2i offset;
    wui_tk_vec2i applied;
    wui_tk_vec2i max;
    float remainder[2];
    uint8_t bar_state[2];
    bool laid_out;
} wui_tk_widget_scroll;

/* Scrollbar under a pointer: the scroll container, the axis of the bar, and whether the
 * pointer lies on the thumb rather than the track. */
typedef struct wui_tk_scroll_hit {
    struct wui_tk_widget *widget;
    uint8_t axis;
    bool thumb;
} wui_tk_scroll_hit;

/* Returns the computed overflow of widget on axis. As in CSS, visible computes to auto and
 * clip to hidden when the other axis is hidden, scroll, or auto, so a scroll container
 * scrolls on both axes. Returns WUI_TK_CSS_OVERFLOW_VISIBLE for a scrollview, which manages
 * its own scrolling. */
wui_tk_css_overflow wui_tk_widget_overflow(const struct wui_tk_widget *widget, int axis);
/* Returns the WUI_TK_SCROLL_AXIS_* bits of the axes on which widget is a scroll container
 * (computed overflow hidden, scroll, or auto): the axes that keep a scroll offset, move
 * their children, and scroll for wui_tk_widget_set_scroll_offset() and reveal. */
uint8_t wui_tk_widget_scroll_axes(const struct wui_tk_widget *widget);
/* Returns the WUI_TK_SCROLL_AXIS_* bits of the axes that the user scrolls with the wheel,
 * scrollbars, and Page Up and Page Down (computed overflow scroll or auto). */
uint8_t wui_tk_widget_user_scroll_axes(const struct wui_tk_widget *widget);
/* Returns true when widget clips its children: ops->clip_children or a computed overflow
 * other than visible. */
bool wui_tk_widget_clips(const struct wui_tk_widget *widget);
/* Returns the surface rectangle that clips the children of widget: the padding box for a
 * scroll container, the padding box on the clipped axis only for overflow: clip with
 * visible on the other axis, and the bounds for ops->clip_children. When ops->clip_children
 * and a CSS overflow clip combine, returns their intersection, so the bounds still clip the
 * axis that overflow: clip leaves visible. */
wui_tk_rect2i wui_tk_widget_clip_rect(const struct wui_tk_widget *widget);
bool wui_tk_widget_is_scrollview(const struct wui_tk_widget *widget);
/* Returns the offset at which the flex layout places the children of a scroll container
 * before it knows the scroll range: the requested offset of widget, clamped on each axis to
 * [0, bound] and zeroed on the axes outside axes. bound is the larger of estimate (the
 * maximum offset that the caller expects from the natural content size) and the maximum
 * offset of the previous layout. The bound keeps a request far past the range, such as
 * INT32_MAX to scroll to the end, from placing the children at coordinates that float
 * layout cannot represent exactly; wui_tk_scroll_settle() then clamps to the actual range. */
wui_tk_vec2i wui_tk_scroll_placement_offset(
    const struct wui_tk_widget *widget, uint8_t axes, wui_tk_vec2i estimate);
/* Stores max as the maximum offset of widget on axes, clamps the requested offset to
 * [0, max], and moves the children from placed, the offset at which layout put them, to the
 * clamped offset. Pass axes 0 to reset the offset of a widget that stopped being a scroll
 * container. */
void wui_tk_scroll_settle(
    struct wui_tk_widget *widget, uint8_t axes, wui_tk_vec2i max, wui_tk_vec2i placed);
/* Runs ops->layout of a widget that is not a flex box (when present), then scrolls the
 * children it placed by the clamped offset of a scroll container. */
void wui_tk_scroll_custom_layout(struct wui_tk_widget *widget, wui_tk_rect2i bounds);
/* Paints the visible scrollbars of widget in widget-local coordinates. */
void wui_tk_scroll_paint_bars(const struct wui_tk_widget *widget, wui_tk_paint_context *paint);
/* Reports the visible scrollbar tracks and thumbs of widget as inspector parts named
 * scrollbar and scrollbar-thumb, indexed by axis. */
void wui_tk_scroll_debug_parts(const struct wui_tk_widget *widget, struct wui_tk_debug_parts *out);
/* Returns true and fills out when pos lies on a visible scrollbar of widget. */
bool wui_tk_scroll_bar_at(const struct wui_tk_widget *widget, wui_tk_vec2i pos, wui_tk_scroll_hit *out);
/* Moves the scrollbar hover state of surface to the bar in hit, or clears it for NULL. */
void wui_tk_scroll_set_hover(struct wui_tk_surface *surface, const wui_tk_scroll_hit *hit);
/* Starts a thumb drag or pages toward pos for a primary press on the bar in hit. */
void wui_tk_scroll_bar_press(
    struct wui_tk_surface *surface,
    const wui_tk_scroll_hit *hit,
    wui_tk_vec2i pos,
    uint32_t modifiers);
/* Routes a pointer event to the active scrollbar drag of surface. Returns false when no drag
 * is active. */
bool wui_tk_scroll_drag_event(struct wui_tk_surface *surface, const wui_tk_pointer_event *pointer);
/* Scrolls the innermost scroll container from start up to stop that can move in the wheel
 * direction of pointer. Returns true when a container scrolled. */
bool wui_tk_scroll_wheel(
    struct wui_tk_widget *start, const struct wui_tk_widget *stop, const wui_tk_pointer_event *pointer);
/* Scrolls the innermost vertical scroll container from start up to stop that can move by
 * one page in direction (-1 up, 1 down). Returns true when a container scrolled. */
bool wui_tk_scroll_page(
    struct wui_tk_widget *start,
    const struct wui_tk_widget *stop,
    int direction,
    uint32_t modifiers);
/* Reveals widget in its scrolling ancestors now when layout is current, and otherwise
 * records it on surface for wui_tk_scroll_flush_reveal(). */
void wui_tk_scroll_request_reveal(struct wui_tk_surface *surface, struct wui_tk_widget *widget);
/* Runs a reveal recorded on surface once layout is current. */
void wui_tk_scroll_flush_reveal(struct wui_tk_surface *surface);
/* Clears surface scrollbar hover and drag state that refers to subtree. */
void wui_tk_scroll_forget(struct wui_tk_surface *surface, const struct wui_tk_widget *subtree);
void wui_tk_widget_scroll_free(struct wui_tk_widget *widget);

/* Layout & box internal helpers (src/ui/box.c, src/ui/layout.c). */
static inline int64_t wui_tk_half_up(int64_t n) {
    return (n >= 0) ? (n + 1) / 2 : n / 2;
}

static inline wui_tk_insets2i wui_tk_widget_border_insets(const struct wui_tk_widget *widget) {
    return widget ? wui_tk_css_border_insets(&widget->style, &widget->style_scale)
                  : (wui_tk_insets2i){ 0 };
}

wui_tk_box_params wui_tk_box_params_resolve(const struct wui_tk_box *box, wui_tk_vec2i basis);
bool wui_tk_widget_is_box(const struct wui_tk_widget *widget);
wui_tk_vec2i wui_tk_layout_measure(struct wui_tk_widget *root, wui_tk_constraints constraints);
void wui_tk_layout_place(struct wui_tk_widget *root, wui_tk_rect2i bounds);

#endif /* WUI_TK_UI_INTERNAL_H */
