/* Internal retained widget tree, layout, style context, and surface coordination helpers. */

#ifndef WUI_TK_UI_INTERNAL_H
#define WUI_TK_UI_INTERNAL_H

#include "wui_tk/css.h"
#include "wui_tk/scene.h"
#include "widgets_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

wui_tk_status wui_tk_widget_set_tooltip_str(struct wui_tk_widget *widget, wui_tk_str text);

/* Retained tooltip helpers (src/ui/tooltip.c). The surface creates its tooltip state on
   first use and shows the tooltip in an internal label outside the widget tree and the
   overlay list. A dismissal (pointer press, wheel, keyboard input, pointer capture) keeps
   the owner suppressed until the pointer reaches another owner or region; a cancellation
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
uint64_t wui_tk_surface_tooltip_tick(struct wui_tk_surface *surface, uint64_t now_ms);
uint64_t wui_tk_surface_tooltip_deadline(const struct wui_tk_surface *surface);
/* Returns NULL while no tooltip is visible. */
struct wui_tk_widget *wui_tk_surface_tooltip_widget(const struct wui_tk_surface *surface);
void wui_tk_surface_tooltip_finish(struct wui_tk_surface *surface);

/* Surface internal coordination helpers (src/ui/surface.c). */
void wui_tk_surface_forget(struct wui_tk_surface *surface, struct wui_tk_widget *subtree);
bool wui_tk_surface_drop_overlay(struct wui_tk_surface *surface, struct wui_tk_widget *overlay);
void wui_tk_surface_sync_modal(struct wui_tk_surface *surface);
void wui_tk_surface_sync_pseudo_chain(struct wui_tk_surface *surface, struct wui_tk_widget *leaf);

/* Layout & box internal helpers (src/ui/box.c, src/ui/layout.c). */
static inline int64_t wui_tk_half_up(int64_t n) {
    return (n >= 0) ? (n + 1) / 2 : n / 2;
}

wui_tk_box_params wui_tk_box_params_resolve(const struct wui_tk_box *box, wui_tk_vec2i basis);
bool wui_tk_widget_is_box(const struct wui_tk_widget *widget);
wui_tk_vec2i wui_tk_layout_measure(struct wui_tk_widget *root, wui_tk_constraints constraints);
void wui_tk_layout_place(struct wui_tk_widget *root, wui_tk_rect2i bounds);

#endif /* WUI_TK_UI_INTERNAL_H */
