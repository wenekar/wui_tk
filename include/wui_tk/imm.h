/* Ping-pong frame-arena immediate-mode UI context, widgets, and audit recording. */

#ifndef WUI_TK_IMM_H
#define WUI_TK_IMM_H

#include "wui_tk/arena.h"
#include "wui_tk/geom.h"
#include "wui_tk/palette.h"
#include "wui_tk/scene.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque internal state owned by wui_tk_imm_ctx. */
struct wui_tk_imm_impl;

/* Immediate-mode UI context backed by ping-pong frame arenas for zero per-widget heap allocations.
 * Zero-initialized {0} is valid and initializes lazily on first wui_tk_imm_init() or begin_frame(). */
typedef struct wui_tk_imm_ctx {
    struct wui_tk_imm_impl *impl;
} wui_tk_imm_ctx;

/* Key press event passed inside wui_tk_imm_input. */
typedef struct wui_tk_imm_key_event {
    uint32_t keycode;
    uint8_t repeat;
    uint8_t reserved[3];
} wui_tk_imm_key_event;

/* Portable key codes recognized by immediate-mode text fields. */
typedef enum wui_tk_imm_keycode {
    WUI_TK_KEY_NONE = 0,
    WUI_TK_KEY_LEFT = 1,
    WUI_TK_KEY_RIGHT = 2,
    WUI_TK_KEY_HOME = 3,
    WUI_TK_KEY_END = 4,
    WUI_TK_KEY_BACKSPACE = 5,
    WUI_TK_KEY_DELETE = 6,
    WUI_TK_KEY_RETURN = 7,
    WUI_TK_KEY_ESCAPE = 8,
    WUI_TK_KEY_TAB = 9,
    WUI_TK_KEY_A = 'a',
    WUI_TK_KEY_C = 'c',
    WUI_TK_KEY_V = 'v',
    WUI_TK_KEY_X = 'x',
    WUI_TK_KEY_Z = 'z'
} wui_tk_imm_keycode;

/* Per-frame input snapshot consumed by wui_tk_imm_begin_frame().
 * Zero-initialized {0} represents idle input with no active pointer or keys. */
typedef struct wui_tk_imm_input {
    wui_tk_vec2f mouse_pos;
    wui_tk_vec2f mouse_delta;
    wui_tk_vec2f mouse_click_origin[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_down[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_clicked[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_double_clicked[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_released[WUI_TK_MOUSE_COUNT];
    float wheel_x;
    float wheel_y;
    uint32_t mods;
    const wui_tk_imm_key_event *keys_pressed;
    size_t keys_pressed_count;
    wui_tk_str text_input;
    uint32_t now_ms;
    uint32_t reserved;
} wui_tk_imm_input;

/* Host clipboard callbacks used by wui_tk_imm_input_text().
 * Zero-initialized {0} uses internal scratch clipboard fallback. */
typedef struct wui_tk_imm_clipboard_hooks {
    void *userdata;
    wui_tk_str (*get_text)(void *userdata, wui_tk_arena *scratch_arena);
    void (*set_text)(void *userdata, wui_tk_str utf8);
} wui_tk_imm_clipboard_hooks;

/* Bit flags controlling wui_tk_imm_input_text() behavior. */
typedef enum wui_tk_input_text_flag {
    WUI_TK_INPUT_NONE = 0,
    WUI_TK_INPUT_ENTER_RETURNS_TRUE = 1 << 0,
    WUI_TK_INPUT_AUTO_SELECT_ALL = 1 << 1,
    WUI_TK_INPUT_READ_ONLY = 1 << 2
} wui_tk_input_text_flag;

/* Bit flags controlling numeric scrub boxes. */
typedef enum wui_tk_scrub_flag {
    WUI_TK_SCRUB_NONE = 0,
    WUI_TK_SCRUB_ALWAYS_CLAMP = 1 << 0
} wui_tk_scrub_flag;

/* Caller-owned mutable UTF-8 string buffer edited in place by wui_tk_imm_input_text().
 * data must point to cap bytes when cap > 0; len <= cap. */
typedef struct wui_tk_imm_text_buf {
    char *data;
    size_t len;
    size_t cap;
} wui_tk_imm_text_buf;

/* Descriptor configuring wui_tk_imm_input_text(). Zero-initialized {0} uses defaults. */
typedef struct wui_tk_imm_input_desc {
    wui_tk_str hint;
    wui_tk_vec2f size;
    uint32_t flags;
    uint32_t reserved;
} wui_tk_imm_input_desc;

/* Descriptor configuring wui_tk_imm_scrub_float(). Zero-initialized {0} uses defaults. */
typedef struct wui_tk_imm_scrub_float_desc {
    float speed;
    float min_value;
    float max_value;
    wui_tk_str format;
    uint32_t flags;
    uint32_t reserved;
} wui_tk_imm_scrub_float_desc;

/* Descriptor configuring wui_tk_imm_scrub_int(). Zero-initialized {0} uses defaults. */
typedef struct wui_tk_imm_scrub_int_desc {
    float speed;
    int32_t min_value;
    int32_t max_value;
    wui_tk_str format;
    uint32_t flags;
    uint32_t reserved;
} wui_tk_imm_scrub_int_desc;

/* Persistent drag state for wui_tk_imm_zoom_scrollbar().
 * Zero-initialized {0} represents no active drag. */
typedef struct wui_tk_zoom_scroll_state {
    int32_t drag_part;
    float drag_start_mouse_x;
    double drag_start;
    double drag_end;
    double drag_range;
} wui_tk_zoom_scroll_state;

/* Axis orientation for wui_tk_imm_splitter(). */
typedef enum wui_tk_splitter_axis {
    WUI_TK_SPLITTER_X = 0,
    WUI_TK_SPLITTER_Y = 1
} wui_tk_splitter_axis;

/* Action reported by wui_tk_imm_splitter(). */
typedef enum wui_tk_splitter_action {
    WUI_TK_SPLITTER_NONE = 0,
    WUI_TK_SPLITTER_MOVE = 1,
    WUI_TK_SPLITTER_DOUBLE_CLICK = 2
} wui_tk_splitter_action;

/* Geometry of a panel divider edge for wui_tk_imm_splitter(). */
typedef struct wui_tk_splitter_edge {
    uint32_t axis;
    float position;
    float start;
    float end;
    float gap;
} wui_tk_splitter_edge;

/* Interactive widget kind recorded in wui_tk_audit_entry. */
typedef enum wui_tk_audit_widget_kind {
    WUI_TK_AUDIT_WIDGET_NONE = 0,
    WUI_TK_AUDIT_WIDGET_BUTTON = 1,
    WUI_TK_AUDIT_WIDGET_PRIMARY_BUTTON = 2,
    WUI_TK_AUDIT_WIDGET_ICON_BUTTON = 3,
    WUI_TK_AUDIT_WIDGET_CHECKBOX = 4,
    WUI_TK_AUDIT_WIDGET_SELECTABLE = 5,
    WUI_TK_AUDIT_WIDGET_INPUT = 6,
    WUI_TK_AUDIT_WIDGET_TAB = 7,
    WUI_TK_AUDIT_WIDGET_MENU_ITEM = 8,
    WUI_TK_AUDIT_WIDGET_SCRUB_BOX = 9,
    WUI_TK_AUDIT_WIDGET_TREE_ROW = 10,
    WUI_TK_AUDIT_WIDGET_COMBO = 11
} wui_tk_audit_widget_kind;

/* Per-widget record stored in the active frame arena for centering and button-size audits.
 * label points into the frame arena and stays valid until the next frame on the same ping-pong slot. */
typedef struct wui_tk_audit_entry {
    wui_tk_id id;
    uint32_t kind;
    uint32_t op_first;
    uint32_t op_end;
    wui_tk_rect2f rect;
    wui_tk_str label;
    float standard_height;
    uint8_t auto_width;
    uint8_t auto_height;
    uint8_t primary;
    uint8_t reserved;
} wui_tk_audit_entry;

/* Initializes ctx with optional palette, metrics, and font system (NULL selects defaults).
 * Caller retains ownership of fonts and keeps it valid while ctx uses it.
 * Returns WUI_TK_OK on success or WUI_TK_ERR_OUT_OF_MEMORY on allocation failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_imm_init(
    wui_tk_imm_ctx *ctx,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts);

/* Frees all persistent state and ping-pong frame arenas owned by ctx and resets *ctx to zero. */
WUI_TK_EXPORT void wui_tk_imm_destroy(wui_tk_imm_ctx *ctx);

/* Updates the active palette on ctx (NULL selects WUI_TK_THEME_DARK). */
WUI_TK_EXPORT void wui_tk_imm_set_palette(wui_tk_imm_ctx *ctx, const wui_tk_palette *palette);

/* Updates the active metrics on ctx (NULL selects 1.0 default metrics). */
WUI_TK_EXPORT void wui_tk_imm_set_metrics(wui_tk_imm_ctx *ctx, const wui_tk_metrics *metrics);

/* Updates the borrowed font system on ctx (NULL restores built-in 5x7 fallback). */
WUI_TK_EXPORT void wui_tk_imm_set_fonts(wui_tk_imm_ctx *ctx, wui_tk_font_system *fonts);

/* Installs host clipboard callbacks on ctx (NULL restores internal scratch clipboard). */
WUI_TK_EXPORT void wui_tk_imm_set_clipboard(wui_tk_imm_ctx *ctx, const wui_tk_imm_clipboard_hooks *hooks);

/* Begins a new immediate-mode UI frame, rotating and resetting the ping-pong frame arena
 * and resetting scene to viewport. input may be NULL for idle input. */
WUI_TK_EXPORT wui_tk_status wui_tk_imm_begin_frame(
    wui_tk_imm_ctx *ctx,
    wui_tk_scene *scene,
    wui_tk_rect2f viewport,
    const wui_tk_imm_input *input);

/* Finalizes any open tooltip overlay, updates hover/active/cursor tracking, and commits frame state. */
WUI_TK_EXPORT wui_tk_status wui_tk_imm_end_frame(wui_tk_imm_ctx *ctx);

/* Begins recording widgets into slice within bounds. Must pair with wui_tk_imm_end_slice(). */
WUI_TK_EXPORT wui_tk_status wui_tk_imm_begin_slice(
    wui_tk_imm_ctx *ctx,
    wui_tk_slice *slice,
    wui_tk_rect2f bounds);

/* Ends recording into the active slice and resets the active slice pointer. */
WUI_TK_EXPORT wui_tk_status wui_tk_imm_end_slice(wui_tk_imm_ctx *ctx);

/* Commits the recorded slice into the frame scene and ends the active slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_imm_commit_slice(wui_tk_imm_ctx *ctx);

/* Places the next item on the same horizontal row as the previous item.
 * Pass offset_x <= 0 for automatic placement and spacing < 0 for default item spacing. */
WUI_TK_EXPORT void wui_tk_imm_same_line(wui_tk_imm_ctx *ctx, float offset_x, float spacing);

/* Advances layout cursor to the start of the next line. */
WUI_TK_EXPORT void wui_tk_imm_new_line(wui_tk_imm_ctx *ctx);

/* Advances layout cursor by an invisible rectangle of size. */
WUI_TK_EXPORT void wui_tk_imm_dummy(wui_tk_imm_ctx *ctx, wui_tk_vec2f size);

/* Draws a 1 px horizontal separator line across the available content width. */
WUI_TK_EXPORT void wui_tk_imm_separator(wui_tk_imm_ctx *ctx);

/* Pushes disabled interaction state onto ctx when disabled is true. */
WUI_TK_EXPORT void wui_tk_imm_begin_disabled(wui_tk_imm_ctx *ctx, bool disabled);

/* Pops the top disabled interaction state from ctx. */
WUI_TK_EXPORT void wui_tk_imm_end_disabled(wui_tk_imm_ctx *ctx);

/* Pushes a string ID scope onto the active slice ID stack. */
WUI_TK_EXPORT void wui_tk_imm_push_id(wui_tk_imm_ctx *ctx, wui_tk_str id);

/* Pushes an integer ID scope onto the active slice ID stack. */
WUI_TK_EXPORT void wui_tk_imm_push_id_int(wui_tk_imm_ctx *ctx, int64_t id);

/* Pops the top ID scope from the active slice ID stack. */
WUI_TK_EXPORT void wui_tk_imm_pop_id(wui_tk_imm_ctx *ctx);

/* Overrides the width of the next width-consuming widget (0 clears override). */
WUI_TK_EXPORT void wui_tk_imm_set_next_item_width(wui_tk_imm_ctx *ctx, float width);

/* Returns the bounding rectangle of the most recently submitted item. */
WUI_TK_EXPORT wui_tk_rect2f wui_tk_imm_last_item_rect(const wui_tk_imm_ctx *ctx);

/* Returns the current screen-space layout cursor position. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_cursor_pos(const wui_tk_imm_ctx *ctx);

/* Moves the screen-space layout cursor to pos. */
WUI_TK_EXPORT void wui_tk_imm_set_cursor_pos(wui_tk_imm_ctx *ctx, wui_tk_vec2f pos);

/* Returns remaining available width and height from cursor to slice bounds minus padding. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_content_region_avail(const wui_tk_imm_ctx *ctx);

/* Renders a standard framed button and returns true when clicked.
 * Pass size = {0, 0} for automatic width and standard metrics.frame_height. */
WUI_TK_EXPORT bool wui_tk_imm_button(wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size);

/* Renders a primary accent framed button and returns true when clicked.
 * Pass size = {0, 0} for automatic width and standard metrics.frame_height. */
WUI_TK_EXPORT bool wui_tk_imm_primary_button(wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size);

/* Renders a square icon button with optional tooltip and selection styling; returns true when clicked.
 * Pass side_px <= 0 to use standard frame height. */
WUI_TK_EXPORT bool wui_tk_imm_icon_button(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_str icon_utf8,
    wui_tk_str tooltip,
    float side_px,
    bool selected,
    bool solid_selected);

/* Renders a checkbox, toggles *io_checked on click, and returns true when toggled. */
WUI_TK_EXPORT bool wui_tk_imm_checkbox(wui_tk_imm_ctx *ctx, wui_tk_str label, bool *io_checked);

/* Renders a selectable row item and returns true when clicked. */
WUI_TK_EXPORT bool wui_tk_imm_selectable(
    wui_tk_imm_ctx *ctx,
    wui_tk_str label,
    bool selected,
    wui_tk_vec2f size);

/* Renders a single-line UTF-8 text input editing *io_buf in place with grapheme cursor,
 * selection, clipboard, and undo support. Returns true when modified (or on Enter when
 * WUI_TK_INPUT_ENTER_RETURNS_TRUE is set). */
WUI_TK_EXPORT bool wui_tk_imm_input_text(
    wui_tk_imm_ctx *ctx,
    wui_tk_str label,
    const wui_tk_imm_input_desc *desc,
    wui_tk_imm_text_buf *io_buf);

/* Renders a labeled Adobe-style floating-point scrub box and returns true when *io_value changes. */
WUI_TK_EXPORT bool wui_tk_imm_scrub_float(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_str label,
    float *io_value,
    const wui_tk_imm_scrub_float_desc *desc);

/* Renders a labeled Adobe-style integer scrub box and returns true when *io_value changes. */
WUI_TK_EXPORT bool wui_tk_imm_scrub_int(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_str label,
    int32_t *io_value,
    const wui_tk_imm_scrub_int_desc *desc);

/* Renders an interactive horizontal zoom-and-pan scrollbar inside rect.
 * Returns true when *io_view_start or *io_view_end changed. */
WUI_TK_EXPORT bool wui_tk_imm_zoom_scrollbar(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_rect2f rect,
    double total_range,
    double min_view_span,
    double *io_view_start,
    double *io_view_end,
    wui_tk_zoom_scroll_state *state,
    bool *out_fit_requested);

/* Begins a dropdown combo control displaying preview. When it returns true,
 * caller emits popup items and must call wui_tk_imm_end_combo(). */
WUI_TK_EXPORT bool wui_tk_imm_begin_combo(wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str preview);

/* Ends an open combo popup started by wui_tk_imm_begin_combo(). */
WUI_TK_EXPORT void wui_tk_imm_end_combo(wui_tk_imm_ctx *ctx);

/* Begins a tab bar container. Must pair with wui_tk_imm_end_tab_bar(). */
WUI_TK_EXPORT bool wui_tk_imm_begin_tab_bar(wui_tk_imm_ctx *ctx, wui_tk_str id);

/* Emits a tab button and returns true when that tab is currently selected.
 * Always call wui_tk_imm_end_tab_item() after each selected tab's content (or after every tab). */
WUI_TK_EXPORT bool wui_tk_imm_begin_tab_item(wui_tk_imm_ctx *ctx, wui_tk_str label);

/* Finishes a tab item block inside a tab bar. */
WUI_TK_EXPORT void wui_tk_imm_end_tab_item(wui_tk_imm_ctx *ctx);

/* Finishes a tab bar started by wui_tk_imm_begin_tab_bar(). */
WUI_TK_EXPORT void wui_tk_imm_end_tab_bar(wui_tk_imm_ctx *ctx);

/* Renders a collapsible tree folder row with chevron and optional folder icon.
 * Returns true while expanded. */
WUI_TK_EXPORT bool wui_tk_imm_tree_folder_row(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_str label,
    wui_tk_str folder_icon_utf8,
    bool default_open,
    bool force_open);

/* Renders an interactive splitter grab region along edge and adjusts *io_size within [min_size, max_size]. */
WUI_TK_EXPORT wui_tk_splitter_action wui_tk_imm_splitter(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_splitter_edge edge,
    bool area_before,
    float *io_size,
    float min_size,
    float max_size);

/* Renders a menu row with optional shortcut, checkmark, and enabled state; returns true when clicked. */
WUI_TK_EXPORT bool wui_tk_imm_menu_item(
    wui_tk_imm_ctx *ctx,
    wui_tk_str label,
    wui_tk_str shortcut,
    bool checked,
    bool enabled);

/* Queues a tooltip overlay when the most recently submitted item is hovered. */
WUI_TK_EXPORT void wui_tk_imm_item_tooltip(wui_tk_imm_ctx *ctx, wui_tk_str text);

/* Returns the pointer to frame-arena audit entries recorded during the current frame.
 * Valid until the next wui_tk_imm_begin_frame() on the same ping-pong slot. */
WUI_TK_EXPORT const wui_tk_audit_entry *wui_tk_imm_audit_entries(
    const wui_tk_imm_ctx *ctx,
    size_t *out_count);

/* Returns the requested logical cursor shape for the current frame. */
WUI_TK_EXPORT wui_tk_cursor wui_tk_imm_cursor(const wui_tk_imm_ctx *ctx);

/* Returns the active slice currently being recorded, or NULL when outside begin_slice/end_slice. */
WUI_TK_EXPORT wui_tk_slice *wui_tk_imm_active_slice(const wui_tk_imm_ctx *ctx);

/* Returns the active frame arena of ctx, or NULL when uninitialized. */
WUI_TK_EXPORT wui_tk_arena *wui_tk_imm_frame_arena(const wui_tk_imm_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_IMM_H */
