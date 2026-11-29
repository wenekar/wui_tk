/* Retained widget tree, flex-box layout, surface dispatch, and declarative view mounting. */

#ifndef WUI_TK_VIEW_H
#define WUI_TK_VIEW_H

#include "wui_tk/css.h"
#include "wui_tk/geom.h"
#include "wui_tk/imm.h"
#include "wui_tk/palette.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque retained widget, surface, and declarative view types. */
struct wui_tk_widget;
struct wui_tk_surface;
struct wui_tk_view;

/* Retained widget action kinds emitted by interactive controls. */
typedef enum wui_tk_action_kind {
    WUI_TK_ACTION_NONE = 0,
    WUI_TK_ACTION_ACTIVATE = 1,
    WUI_TK_ACTION_CHANGE = 2,
    WUI_TK_ACTION_HIGHLIGHT = 3,
    WUI_TK_ACTION_CLOSE = 4
} wui_tk_action_kind;

/* Action payload delivered to a widget action callback. */
typedef struct wui_tk_action {
    uint32_t kind;
    int32_t id;
    int32_t index;
    int32_t arg;
    wui_tk_vec2i pos;
} wui_tk_action;

/* Callback invoked when a retained widget fires an action. */
typedef bool (*wui_tk_action_fn)(
    struct wui_tk_widget *source,
    const wui_tk_action *action,
    void *userdata);

/* Pointer event sub-kinds dispatched to a retained surface. */
typedef enum wui_tk_pointer_kind {
    WUI_TK_POINTER_NONE = 0,
    WUI_TK_POINTER_PRESS = 1,
    WUI_TK_POINTER_RELEASE = 2,
    WUI_TK_POINTER_MOTION = 3,
    WUI_TK_POINTER_SCROLL = 4,
    WUI_TK_POINTER_LEAVE = 5
} wui_tk_pointer_kind;

/* Retained surface event categories. */
typedef enum wui_tk_event_kind {
    WUI_TK_EVENT_NONE = 0,
    WUI_TK_EVENT_POINTER = 1,
    WUI_TK_EVENT_KEY = 2,
    WUI_TK_EVENT_TEXT = 3,
    WUI_TK_EVENT_FOCUS_IN = 4,
    WUI_TK_EVENT_FOCUS_OUT = 5,
    WUI_TK_EVENT_CAPTURE_LOST = 6,
    WUI_TK_EVENT_WINDOW_FOCUS = 7
} wui_tk_event_kind;

/* Pointer input payload for wui_tk_ui_event. */
typedef struct wui_tk_pointer_event {
    wui_tk_vec2i pos;
    uint32_t kind;
    uint32_t button;
    uint32_t mods;
    float scroll_x;
    float scroll_y;
} wui_tk_pointer_event;

/* Key input payload for wui_tk_ui_event. */
typedef struct wui_tk_key_event {
    uint32_t keycode;
    uint32_t mods;
    uint8_t pressed;
    uint8_t repeat;
    uint8_t reserved[2];
} wui_tk_key_event;

/* Tagged union event dispatched through wui_tk_surface_dispatch(). */
typedef union wui_tk_event_payload {
    wui_tk_pointer_event pointer;
    wui_tk_key_event key;
    wui_tk_str text;
    uint8_t window_focused;
} wui_tk_event_payload;

/* Input or lifecycle event dispatched to a retained surface and widget subtree. */
typedef struct wui_tk_ui_event {
    uint64_t time_ms;
    uint32_t kind;
    uint32_t reserved;
    wui_tk_event_payload data;
} wui_tk_ui_event;

/* Callback invoked when a widget receives an event directly. */
typedef bool (*wui_tk_event_fn)(
    struct wui_tk_widget *widget,
    const wui_tk_ui_event *event,
    void *userdata);

/* Host callbacks supplied to wui_tk_surface_create(). Zero-initialized {0} uses no-op defaults. */
typedef struct wui_tk_surface_host {
    void (*request_frame)(void *userdata);
    void (*copy_text)(void *userdata, wui_tk_str text);
    void (*paste_text)(void *userdata);
    void *userdata;
} wui_tk_surface_host;

/* Declarative node kind discriminant for wui_tk_node_desc. */
typedef enum wui_tk_node_kind {
    WUI_TK_NODE_ROW = 0,
    WUI_TK_NODE_COLUMN = 1,
    WUI_TK_NODE_STACK = 2,
    WUI_TK_NODE_LABEL = 3,
    WUI_TK_NODE_BUTTON = 4,
    WUI_TK_NODE_CHECKBOX = 5,
    WUI_TK_NODE_INPUT = 6,
    WUI_TK_NODE_DROPDOWN = 7,
    WUI_TK_NODE_SCROLLVIEW = 8,
    WUI_TK_NODE_SLICE = 9,
    WUI_TK_NODE_WIDGET = 10
} wui_tk_node_kind;

/* Label alignment modes for WUI_TK_NODE_LABEL. */
typedef enum wui_tk_label_align {
    WUI_TK_LABEL_LEFT = 0,
    WUI_TK_LABEL_CENTER = 1,
    WUI_TK_LABEL_RIGHT = 2
} wui_tk_label_align;

/* Properties for WUI_TK_NODE_LABEL. */
typedef struct wui_tk_node_label_props {
    wui_tk_str text;
    uint32_t align;
    uint8_t wrap;
    uint8_t disabled;
    uint8_t reserved[2];
} wui_tk_node_label_props;

/* Properties for WUI_TK_NODE_BUTTON. */
typedef struct wui_tk_node_button_props {
    wui_tk_str text;
    uint8_t primary;
    uint8_t disabled;
    uint8_t reserved[6];
} wui_tk_node_button_props;

/* Properties for WUI_TK_NODE_CHECKBOX. */
typedef struct wui_tk_node_checkbox_props {
    wui_tk_str text;
    uint8_t checked;
    uint8_t disabled;
    uint8_t reserved[6];
} wui_tk_node_checkbox_props;

/* Properties for WUI_TK_NODE_INPUT. */
typedef struct wui_tk_node_input_props {
    wui_tk_str text;
    wui_tk_str placeholder;
    wui_tk_str accessible_name;
    uint8_t read_only;
    uint8_t disabled;
    uint8_t reserved[6];
} wui_tk_node_input_props;

/* Single selectable item for WUI_TK_NODE_DROPDOWN. */
typedef struct wui_tk_dropdown_item {
    wui_tk_str label;
    wui_tk_str value;
} wui_tk_dropdown_item;

/* Properties for WUI_TK_NODE_DROPDOWN. */
typedef struct wui_tk_node_dropdown_props {
    const wui_tk_dropdown_item *items;
    size_t item_count;
    size_t selected_index;
    uint8_t disabled;
    uint8_t reserved[7];
} wui_tk_node_dropdown_props;

/* Properties for WUI_TK_NODE_SCROLLVIEW. */
typedef struct wui_tk_node_scrollview_props {
    int32_t scroll_step;
    uint8_t scrollbar;
    uint8_t reserved[3];
} wui_tk_node_scrollview_props;

/* Measure callback for WUI_TK_NODE_SLICE invoked during flex layout. */
typedef wui_tk_vec2f (*wui_tk_slice_measure_fn)(wui_tk_vec2f avail, void *userdata);

/* Paint callback for WUI_TK_NODE_SLICE invoked during scene building.
 * When imm is non-NULL, paint runs inside an active begin_slice/end_slice block on slice. */
typedef void (*wui_tk_slice_paint_fn)(
    wui_tk_slice *slice,
    wui_tk_imm_ctx *imm,
    wui_tk_rect2f bounds,
    void *userdata);

/* Properties for WUI_TK_NODE_SLICE embedding immediate-mode or retained slices into flex layout. */
typedef struct wui_tk_node_slice_props {
    wui_tk_slice *slice;
    wui_tk_imm_ctx *imm;
    wui_tk_slice_paint_fn paint;
    wui_tk_slice_measure_fn measure;
    void *userdata;
    wui_tk_vec2f natural_size;
} wui_tk_node_slice_props;

/* Tagged union of per-node-kind properties inside wui_tk_node_desc. */
typedef union wui_tk_node_props {
    wui_tk_node_label_props label;
    wui_tk_node_button_props button;
    wui_tk_node_checkbox_props checkbox;
    wui_tk_node_input_props input;
    wui_tk_node_dropdown_props dropdown;
    wui_tk_node_scrollview_props scrollview;
    wui_tk_node_slice_props slice;
    struct wui_tk_widget *widget;
} wui_tk_node_props;

/* Declarative retained widget node descriptor. Zero-initialized {0} is a valid empty row. */
typedef struct wui_tk_node_desc {
    uint32_t kind;
    int32_t action_id;
    wui_tk_str key;
    wui_tk_str class_name;
    wui_tk_str id_name;
    wui_tk_str tag_name;
    const struct wui_tk_node_desc *children;
    size_t child_count;
    wui_tk_action_fn on_action;
    void *action_userdata;
    wui_tk_event_fn on_event;
    void *event_userdata;
    struct wui_tk_widget **bind_widget;
    wui_tk_node_props props;
} wui_tk_node_desc;

/* View mount and update error codes. */
typedef enum wui_tk_view_error {
    WUI_TK_VIEW_OK = 0,
    WUI_TK_VIEW_ERR_INVALID_ARG = 1,
    WUI_TK_VIEW_ERR_INVALID_KIND = 2,
    WUI_TK_VIEW_ERR_INVALID_CHILDREN = 3,
    WUI_TK_VIEW_ERR_DUPLICATE_KEY = 4,
    WUI_TK_VIEW_ERR_OUT_OF_MEMORY = 5,
    WUI_TK_VIEW_ERR_BUSY = 6
} wui_tk_view_error;

/* Diagnostic detail populated on wui_tk_view_mount() or update failure. */
typedef struct wui_tk_view_diagnostic {
    uint32_t error;
    uint32_t reserved;
    const wui_tk_node_desc *node;
    wui_tk_str detail;
} wui_tk_view_diagnostic;

/* Allocates and mounts a retained widget tree from root.
 * Returns NULL and populates *out_diag on invalid descriptors or allocation failure. */
WUI_TK_EXPORT struct wui_tk_view *wui_tk_view_mount(
    const wui_tk_node_desc *root,
    wui_tk_view_diagnostic *out_diag);

/* Reconciles view to match root, preserving matched keyed/positional widgets and focus state.
 * Returns true on success or false on failure while leaving prior widgets intact. */
WUI_TK_EXPORT bool wui_tk_view_update(
    struct wui_tk_view *view,
    const wui_tk_node_desc *root,
    wui_tk_view_diagnostic *out_diag);

/* Destroys view and all widgets owned by view. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_view_destroy(struct wui_tk_view *view);

/* Returns the root widget of view, or NULL when view is NULL. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_view_root(const struct wui_tk_view *view);

/* Finds the mounted widget associated with key in view, or NULL when absent. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_view_find_key(
    const struct wui_tk_view *view,
    wui_tk_str key);

/* Creates a retained widget surface hosting root trees, styles, layout, and input dispatch. */
WUI_TK_EXPORT struct wui_tk_surface *wui_tk_surface_create(const wui_tk_surface_host *host);

/* Destroys surface, detaching its root without freeing caller-owned view resources. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_surface_destroy(struct wui_tk_surface *surface);

/* Attaches root widget tree to surface. Passing NULL detaches the current root. */
WUI_TK_EXPORT bool wui_tk_surface_set_root(
    struct wui_tk_surface *surface,
    struct wui_tk_widget *root);

/* Returns the current root widget attached to surface, or NULL. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_root(const struct wui_tk_surface *surface);

/* Sets the base CSS stylesheet on surface (borrowed; caller keeps sheet alive). */
WUI_TK_EXPORT void wui_tk_surface_set_sheet(
    struct wui_tk_surface *surface,
    const wui_tk_css_sheet *sheet);

/* Sets an overlay CSS stylesheet applied above the base stylesheet (borrowed; NULL clears). */
WUI_TK_EXPORT void wui_tk_surface_set_overlay_sheet(
    struct wui_tk_surface *surface,
    const wui_tk_css_sheet *sheet);

/* Updates palette, metrics, and font system used by retained widget painters on surface. */
WUI_TK_EXPORT void wui_tk_surface_set_theme(
    struct wui_tk_surface *surface,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts);

/* Updates the CSS scale context on surface. */
WUI_TK_EXPORT void wui_tk_surface_set_scale(
    struct wui_tk_surface *surface,
    wui_tk_css_scale_ctx scale);

/* Updates the viewport size of surface in logical/device pixels and marks layout dirty. */
WUI_TK_EXPORT void wui_tk_surface_resize(struct wui_tk_surface *surface, wui_tk_vec2i viewport);

/* Returns the current viewport size of surface. */
WUI_TK_EXPORT wui_tk_vec2i wui_tk_surface_viewport(const struct wui_tk_surface *surface);

/* Dispatches an input or focus event to surface and returns true if consumed. */
WUI_TK_EXPORT bool wui_tk_surface_dispatch(
    struct wui_tk_surface *surface,
    const wui_tk_ui_event *event);

/* Advances active CSS transitions and animations to now_ms. Returns true when redraw is needed. */
WUI_TK_EXPORT bool wui_tk_surface_tick(struct wui_tk_surface *surface, uint64_t now_ms);

/* Resolves styles, measures, and lays out the widget tree of surface. */
WUI_TK_EXPORT void wui_tk_surface_prepare(struct wui_tk_surface *surface);

/* Prepares surface if needed and emits all visible widget commands into scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_surface_build_scene(
    struct wui_tk_surface *surface,
    wui_tk_scene *scene);

/* Returns the logical cursor requested by the currently hovered or captured widget. */
WUI_TK_EXPORT wui_tk_cursor wui_tk_surface_cursor(const struct wui_tk_surface *surface);

/* Returns the currently focused widget on surface, or NULL. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_focused(const struct wui_tk_surface *surface);

/* Sets keyboard focus to widget on surface, or clears focus when widget is NULL. */
WUI_TK_EXPORT void wui_tk_surface_focus(
    struct wui_tk_surface *surface,
    struct wui_tk_widget *widget);

/* Returns the topmost visible widget at pos under surface, or NULL. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_surface_hit_test(
    struct wui_tk_surface *surface,
    wui_tk_vec2i pos);

/* Returns the laid-out bounds of widget in surface coordinates. */
WUI_TK_EXPORT wui_tk_rect2i wui_tk_widget_bounds(const struct wui_tk_widget *widget);

/* Returns the resolved CSS style of widget. */
WUI_TK_EXPORT const wui_tk_css_style *wui_tk_widget_style(const struct wui_tk_widget *widget);

/* Returns the text content of a label, button, checkbox, or input widget, or empty slice. */
WUI_TK_EXPORT wui_tk_str wui_tk_widget_text(const struct wui_tk_widget *widget);

/* Sets CSS class, id, and tag names on widget (copied internally) and invalidates style. */
WUI_TK_EXPORT wui_tk_status wui_tk_widget_set_identity(
    struct wui_tk_widget *widget,
    wui_tk_str class_name,
    wui_tk_str id_name,
    wui_tk_str tag_name);

/* Marks a WUI_TK_NODE_SLICE widget as needing repaint on the next build_scene(). */
WUI_TK_EXPORT void wui_tk_widget_invalidate(struct wui_tk_widget *widget);

/* Returns the child count of widget. */
WUI_TK_EXPORT size_t wui_tk_widget_child_count(const struct wui_tk_widget *widget);

/* Returns the child at index, or NULL when out of range. */
WUI_TK_EXPORT struct wui_tk_widget *wui_tk_widget_child_at(
    const struct wui_tk_widget *widget,
    size_t index);

#ifdef WUI_TK_ENABLE_JSON
/* Serializes the surface widget tree and laid-out bounds as JSON into scratch_arena. */
WUI_TK_EXPORT wui_tk_str wui_tk_view_inspect_json(
    const struct wui_tk_surface *surface,
    wui_tk_arena *scratch_arena);
#endif

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_VIEW_H */
