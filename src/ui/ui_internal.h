/* Internal retained widget tree, layout, style context, and surface coordination helpers. */

#ifndef WUI_TK_UI_INTERNAL_H
#define WUI_TK_UI_INTERNAL_H

#include "wui_tk/css.h"
#include "wui_tk/scene.h"
#include "widgets_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wui_tk_scroll_hit;

/* Box layout parameters resolved from widget state and CSS. */
typedef struct wui_tk_box_params {
    wui_tk_insets2i padding;
    int32_t gap;
    uint8_t direction;
    uint8_t align;
    uint8_t justify;
    uint8_t wrap;
} wui_tk_box_params;

/* Internal invalidation bit tracking whether a widget or any descendant needs CSS style
 * resolution. Stored in the unused high bit of wui_tk_widget_impl.invalidation. */
#define WUI_TK_WIDGET_INVALIDATE_SUBTREE_STYLE ((uint8_t)(1u << 7))

/* Style & part-cache internal helpers (src/ui/css.c, src/ui/style_context.c). */
/* Returns true when sheet has any rule whose target part matches element and
   tests at least one bit in pseudo_mask. */
bool wui_tk_css_sheet_has_pseudo(
    const wui_tk_css_sheet *sheet,
    const wui_tk_css_element *element,
    uint32_t pseudo_mask);
/* Returns true when a and b match across every resolved CSS property field. */
bool wui_tk_css_style_eq(const wui_tk_css_style *a, const wui_tk_css_style *b);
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
void wui_tk_widget_storage_enter(void);
void wui_tk_widget_storage_leave(void);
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
/* Hit tests like wui_tk_widget_hit_test_tree() and reports in bar the scrollbar that is the
 * topmost element at pos. A scrollbar hit returns its scroll container. */
struct wui_tk_widget *wui_tk_widget_hit_test_ex(
    struct wui_tk_widget *root, wui_tk_vec2i pos, struct wui_tk_scroll_hit *bar);
/* Returns the deepest visible widget under pos inside root, honoring clipping and the open
 * modal, whether or not the widget takes pointer events. */
struct wui_tk_widget *wui_tk_widget_deepest_at(struct wui_tk_widget *root, wui_tk_vec2i pos);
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

/* Scene painting internal entry point (src/ui/paint.c). */
bool wui_tk_widget_append_scene(const struct wui_tk_widget *root, wui_tk_scene *scene);

/* Surface internal coordination helpers (src/ui/surface.c). */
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
 * the children are currently translated; the two differ only before the first layout. */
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
 * visible on the other axis, and the bounds for ops->clip_children. */
wui_tk_rect2i wui_tk_widget_clip_rect(const struct wui_tk_widget *widget);
bool wui_tk_widget_is_scrollview(const struct wui_tk_widget *widget);
/* Returns the offset at which the flex layout places the children of a scroll container
 * with axes and maximum offset max, clamping the requested offset. Stores the result as the
 * applied offset when commit is true. */
wui_tk_vec2i wui_tk_scroll_layout_offset(
    struct wui_tk_widget *widget, uint8_t axes, wui_tk_vec2i max, bool commit);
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
void wui_tk_scroll_bar_press(struct wui_tk_surface *surface, const wui_tk_scroll_hit *hit, wui_tk_vec2i pos);
/* Routes a pointer event to the active scrollbar drag of surface. Returns false when no drag
 * is active. */
bool wui_tk_scroll_drag_event(struct wui_tk_surface *surface, const wui_tk_pointer_event *pointer);
/* Scrolls the innermost scroll container from start up to stop that can move in the wheel
 * direction of pointer. Returns true when a container scrolled. */
bool wui_tk_scroll_wheel(
    struct wui_tk_widget *start, const struct wui_tk_widget *stop, const wui_tk_pointer_event *pointer);
/* Scrolls the innermost vertical scroll container from start up to stop that can move by
 * one page in direction (-1 up, 1 down). Returns true when a container scrolled. */
bool wui_tk_scroll_page(struct wui_tk_widget *start, const struct wui_tk_widget *stop, int direction);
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

wui_tk_box_params wui_tk_box_params_resolve(const struct wui_tk_box *box, wui_tk_vec2i basis);
bool wui_tk_widget_is_box(const struct wui_tk_widget *widget);
wui_tk_vec2i wui_tk_layout_measure(struct wui_tk_widget *root, wui_tk_constraints constraints);
void wui_tk_layout_place(struct wui_tk_widget *root, wui_tk_rect2i bounds);

#endif /* WUI_TK_UI_INTERNAL_H */
