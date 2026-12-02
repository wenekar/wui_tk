/* Ping-pong frame-arena immediate-mode UI context, cached slices, builders, and widgets. */

#ifndef WUI_TK_IMM_H
#define WUI_TK_IMM_H

#include "wui_tk/anim.h"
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

/* Immediate-mode UI context backed by ping-pong frame arenas and retained panel slices.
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

/* Portable key codes recognized by immediate-mode widgets and popups.
 * Printable ASCII code points (' ' .. '~') may also be passed directly. */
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
    WUI_TK_KEY_SPACE = ' ',
    WUI_TK_KEY_A = 'a',
    WUI_TK_KEY_C = 'c',
    WUI_TK_KEY_V = 'v',
    WUI_TK_KEY_X = 'x',
    WUI_TK_KEY_Z = 'z',
    WUI_TK_KEY_UP = 256,
    WUI_TK_KEY_DOWN = 257,
    WUI_TK_KEY_PAGE_UP = 258,
    WUI_TK_KEY_PAGE_DOWN = 259,
    WUI_TK_KEY_F1 = 260,
    WUI_TK_KEY_F2 = 261,
    WUI_TK_KEY_F3 = 262,
    WUI_TK_KEY_F4 = 263,
    WUI_TK_KEY_F5 = 264,
    WUI_TK_KEY_F6 = 265,
    WUI_TK_KEY_F7 = 266,
    WUI_TK_KEY_F8 = 267,
    WUI_TK_KEY_F9 = 268,
    WUI_TK_KEY_F10 = 269,
    WUI_TK_KEY_F11 = 270,
    WUI_TK_KEY_F12 = 271,
    WUI_TK_KEY_MENU = 272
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
    float dt_seconds;
    const uint32_t *keys_down;
    size_t keys_down_count;
    wui_tk_str ime_composition;
    int32_t ime_cursor;
    int32_t ime_selection_len;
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
    WUI_TK_INPUT_READ_ONLY = 1 << 2,
    WUI_TK_INPUT_MULTILINE = 1 << 3
} wui_tk_input_text_flag;

/* Bit flags controlling numeric scrub boxes. */
typedef enum wui_tk_scrub_flag {
    WUI_TK_SCRUB_NONE = 0,
    WUI_TK_SCRUB_ALWAYS_CLAMP = 1 << 0
} wui_tk_scrub_flag;

/* Caller-owned mutable UTF-8 string buffer edited in place by wui_tk_imm_input_text().
 * data must point to cap bytes when cap > 0; len <= cap. Optional grow callback expands heap storage. */
typedef struct wui_tk_imm_text_buf {
    char *data;
    size_t len;
    size_t cap;
    void *grow_userdata;
    bool (*grow)(void *userdata, char **io_data, size_t *io_cap, size_t needed);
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

/* Severity discriminant for callout widgets. */
typedef enum wui_tk_severity {
    WUI_TK_SEVERITY_INFO = 0,
    WUI_TK_SEVERITY_WARNING = 1,
    WUI_TK_SEVERITY_ERROR = 2
} wui_tk_severity;

/* Pictogram template for layout preset thumbnails. */
typedef enum wui_tk_layout_pictogram {
    WUI_TK_PICTOGRAM_FULL = 0,
    WUI_TK_PICTOGRAM_SPLIT_TOP = 1,
    WUI_TK_PICTOGRAM_SPLIT_BOTTOM = 2,
    WUI_TK_PICTOGRAM_MATERIAL = 3
} wui_tk_layout_pictogram;

/* Button entry passed to wui_tk_imm_dialog_buttons(). */
typedef struct wui_tk_dialog_button_desc {
    wui_tk_str label;
    uint8_t primary;
    uint8_t enabled;
    uint8_t reserved[2];
    wui_tk_str script_target;
} wui_tk_dialog_button_desc;

/* Cross-panel drag-and-drop payload owned by wui_tk_imm_ctx until drop/cancel. */
typedef struct wui_tk_drag_drop_payload {
    wui_tk_str type;
    const uint8_t *data;
    size_t data_size;
    wui_tk_str preview_label;
    wui_tk_id source_id;
    uint8_t active;
    uint8_t delivered;
    uint8_t reserved[6];
} wui_tk_drag_drop_payload;

/* Deferred callback executed at the end of wui_tk_imm_end_frame() after all slices finish. */
typedef void (*wui_tk_imm_defer_fn)(void *userdata);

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

/* ---- Global Current Context Helper ---- */

WUI_TK_EXPORT wui_tk_imm_ctx *wui_tk_imm_current(void);
WUI_TK_EXPORT void wui_tk_imm_set_current(wui_tk_imm_ctx *ctx);

/* ---- Context Lifecycle, Display, Theme & Frame Flow ---- */

/* Initializes ctx with palette and metrics and creates the shared font system, which renders the
 * text of every immediate-mode context, when it does not exist. */
WUI_TK_EXPORT wui_tk_status wui_tk_imm_init(
    wui_tk_imm_ctx *ctx,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics);

WUI_TK_EXPORT void wui_tk_imm_destroy(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_set_palette(wui_tk_imm_ctx *ctx, const wui_tk_palette *palette);
WUI_TK_EXPORT wui_tk_palette wui_tk_imm_palette(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_set_metrics(wui_tk_imm_ctx *ctx, const wui_tk_metrics *metrics);
WUI_TK_EXPORT wui_tk_metrics wui_tk_imm_metrics(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_set_clipboard(wui_tk_imm_ctx *ctx, const wui_tk_imm_clipboard_hooks *hooks);

WUI_TK_EXPORT void wui_tk_imm_set_viewport_id(wui_tk_imm_ctx *ctx, uint32_t viewport_id);
/* Sets the logical display size and device pixel ratio of ctx, and applies dpr (clamped to
 * [0.5, 8.0]) to the shared font system. Every context shares that font system, so contexts on
 * displays with different ratios rasterize glyphs at the ratio applied last. */
WUI_TK_EXPORT void wui_tk_imm_set_display_size(wui_tk_imm_ctx *ctx, wui_tk_vec2f logical_size, float dpr);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_display_size(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT float wui_tk_imm_device_pixel_ratio(const wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT void wui_tk_imm_set_motion_preset(wui_tk_imm_ctx *ctx, wui_tk_motion_preset preset);
WUI_TK_EXPORT wui_tk_motion_preset wui_tk_imm_motion_preset(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_set_script_force_motion_off(wui_tk_imm_ctx *ctx, bool force_off);

WUI_TK_EXPORT wui_tk_status wui_tk_imm_begin_frame(
    wui_tk_imm_ctx *ctx,
    wui_tk_scene *scene,
    wui_tk_rect2f viewport,
    const wui_tk_imm_input *input);

/* Ends the frame: closes outstanding builders, commits the scene in paint
 * order — base slices first, then popup and modal overlay slices by nesting
 * depth, then the combo dropdown, tooltip, and drag preview — resolves hover,
 * and runs deferred actions. */
WUI_TK_EXPORT wui_tk_status wui_tk_imm_end_frame(wui_tk_imm_ctx *ctx);

/* Begins recording widgets into an explicit or anonymous slice (legacy v0.0.1 entry). */
WUI_TK_EXPORT wui_tk_status wui_tk_imm_begin_slice(
    wui_tk_imm_ctx *ctx,
    wui_tk_slice *slice,
    wui_tk_rect2f bounds);

/* Begins or replays a named panel slice. When force_rebuild is false and bounds, theme epoch,
 * font epoch, and scale match, returns cached clean slice (out slice->dirty == 0). */
WUI_TK_EXPORT wui_tk_slice *wui_tk_imm_begin_named_slice(
    wui_tk_imm_ctx *ctx,
    wui_tk_str name,
    wui_tk_rect2f bounds,
    bool force_rebuild);

WUI_TK_EXPORT wui_tk_status wui_tk_imm_end_slice(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_status wui_tk_imm_commit_slice(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT const wui_tk_slice *wui_tk_imm_find_slice(const wui_tk_imm_ctx *ctx, wui_tk_str name);
WUI_TK_EXPORT const wui_tk_slice *const *wui_tk_imm_ordered_slices(
    const wui_tk_imm_ctx *ctx,
    size_t *out_count);

/* Post-commit slice identity and global clip/transform rebase metadata. */
typedef struct wui_tk_imm_slice_meta {
    wui_tk_str name;
    uint32_t global_clip_base;
    uint32_t global_xform_base;
} wui_tk_imm_slice_meta;

/* Retrieves recorded name and commit-time global clip/transform bases for slice. */
WUI_TK_EXPORT bool wui_tk_imm_slice_info(
    const wui_tk_imm_ctx *ctx,
    const wui_tk_slice *slice,
    wui_tk_imm_slice_meta *out_meta);

/* Child scroll-container state snapshot/mutation record for public C & C++ sync. */
typedef struct wui_tk_imm_scroll_state {
    wui_tk_spring_state scroll_y;
    wui_tk_spring_state scroll_x;
    float content_height;
    float content_width;
} wui_tk_imm_scroll_state;

/* Text-field caret, selection anchor, scroll offsets, and blink timer snapshot. */
typedef struct wui_tk_imm_text_field_info {
    size_t cursor_byte;
    size_t selection_anchor_byte;
    float scroll_x;
    float scroll_y;
    uint32_t last_blink_reset_ms;
    uint8_t initialized;
    uint8_t reserved[3];
} wui_tk_imm_text_field_info;

/* ---- Child Scroll Containers, Popups, Drag-Drop, Tooltips, Deferred Actions ---- */

WUI_TK_EXPORT bool wui_tk_imm_begin_child(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_vec2f size,
    bool padded,
    bool scrollable);
WUI_TK_EXPORT void wui_tk_imm_end_child(wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT uint32_t wui_tk_imm_upload_waveform_peaks(
    wui_tk_imm_ctx *ctx,
    const void *cache_key,
    const float *normalized_samples,
    size_t sample_count);
WUI_TK_EXPORT const uint16_t *wui_tk_imm_waveform_peaks(const wui_tk_imm_ctx *ctx, size_t *out_count);

WUI_TK_EXPORT void wui_tk_imm_begin_drag_drop_payload(
    wui_tk_imm_ctx *ctx,
    wui_tk_str type,
    const void *data,
    size_t bytes,
    wui_tk_str preview_label,
    wui_tk_id source_id);
WUI_TK_EXPORT const wui_tk_drag_drop_payload *wui_tk_imm_get_drag_drop_payload(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT const wui_tk_drag_drop_payload *wui_tk_imm_accept_drag_drop_payload(
    wui_tk_imm_ctx *ctx,
    wui_tk_str type);

WUI_TK_EXPORT void wui_tk_imm_open_popup(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_vec2f anchor,
    bool has_anchor);
/* Begins the slice of the open popup id and returns false when the popup is
 * not open. The popup's slice paints after every base slice of the frame, and
 * a popup opened inside another paints above it, so painter's-algorithm
 * rendering shows the menu above the workspace and the submenu above the
 * menu. End the slice with wui_tk_imm_end_popup(). */
WUI_TK_EXPORT bool wui_tk_imm_begin_popup(wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_vec2f min_size);
WUI_TK_EXPORT void wui_tk_imm_end_popup(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_close_current_popup(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_close_all_popups(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT bool wui_tk_imm_is_popup_open(const wui_tk_imm_ctx *ctx, wui_tk_str id);
WUI_TK_EXPORT int32_t wui_tk_imm_popup_depth(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT uint32_t wui_tk_imm_top_popup_id(const wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT void wui_tk_imm_set_tooltip(wui_tk_imm_ctx *ctx, wui_tk_str text);
WUI_TK_EXPORT bool wui_tk_imm_has_pending_hover_delay(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_defer_action(wui_tk_imm_ctx *ctx, wui_tk_imm_defer_fn fn, void *userdata);
WUI_TK_EXPORT bool wui_tk_imm_has_active_scroll_springs(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT bool wui_tk_imm_needs_animation_frame(const wui_tk_imm_ctx *ctx);

/* ---- Context Inspection, Interactions, Animation Table ---- */

WUI_TK_EXPORT wui_tk_anim_table *wui_tk_imm_anims(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT float wui_tk_imm_delta_time(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT uint32_t wui_tk_imm_now_ms(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT double wui_tk_imm_time_seconds(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT const wui_tk_imm_input *wui_tk_imm_input_state(const wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT wui_tk_id wui_tk_imm_hovered_id(const wui_tk_imm_ctx *ctx);
/* Returns the widget the pointer rests on, resolved from the previous frame's
 * hit entries with overlays above base slices. While a left press that did not
 * land on a widget is held down, returns 0: moving the pointer over controls
 * does not hover them until the button is released. */
WUI_TK_EXPORT wui_tk_id wui_tk_imm_prev_hovered_id(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_id wui_tk_imm_active_id(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_id wui_tk_imm_prev_active_id(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_id wui_tk_imm_focused_field_id(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_set_active_id(wui_tk_imm_ctx *ctx, wui_tk_id id);
WUI_TK_EXPORT void wui_tk_imm_clear_active_id(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_set_focused_field_id(wui_tk_imm_ctx *ctx, wui_tk_id id);
WUI_TK_EXPORT void wui_tk_imm_request_focus_next_item(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_mark_active_edited(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT bool wui_tk_imm_wants_keyboard_capture(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT bool wui_tk_imm_is_mouse_dragging(const wui_tk_imm_ctx *ctx, wui_tk_mouse_button btn, float threshold_px);
WUI_TK_EXPORT void wui_tk_imm_set_cursor(wui_tk_imm_ctx *ctx, wui_tk_cursor cursor);
WUI_TK_EXPORT bool wui_tk_imm_get_bool_state(const wui_tk_imm_ctx *ctx, wui_tk_id id, bool default_value);
WUI_TK_EXPORT void wui_tk_imm_set_bool_state(wui_tk_imm_ctx *ctx, wui_tk_id id, bool value);
WUI_TK_EXPORT bool wui_tk_imm_get_scroll_state(
    wui_tk_imm_ctx *ctx,
    wui_tk_id id,
    wui_tk_imm_scroll_state *out_state);
WUI_TK_EXPORT bool wui_tk_imm_set_scroll_state(
    wui_tk_imm_ctx *ctx,
    wui_tk_id id,
    const wui_tk_imm_scroll_state *state);
WUI_TK_EXPORT bool wui_tk_imm_get_text_field_state(
    wui_tk_imm_ctx *ctx,
    wui_tk_id id,
    wui_tk_imm_text_field_info *out_state);
WUI_TK_EXPORT bool wui_tk_imm_set_text_field_state(
    wui_tk_imm_ctx *ctx,
    wui_tk_id id,
    const wui_tk_imm_text_field_info *state);

/* ---- Builder Cursor, Scopes, Item Queries & Primitive Emitters ---- */

WUI_TK_EXPORT void wui_tk_imm_same_line(wui_tk_imm_ctx *ctx, float offset_x, float spacing);
WUI_TK_EXPORT void wui_tk_imm_new_line(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_dummy(wui_tk_imm_ctx *ctx, wui_tk_vec2f size);
WUI_TK_EXPORT void wui_tk_imm_separator(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_indent(wui_tk_imm_ctx *ctx, float width_px);
WUI_TK_EXPORT void wui_tk_imm_unindent(wui_tk_imm_ctx *ctx, float width_px);

WUI_TK_EXPORT void wui_tk_imm_begin_disabled(wui_tk_imm_ctx *ctx, bool disabled);
WUI_TK_EXPORT void wui_tk_imm_end_disabled(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_push_id(wui_tk_imm_ctx *ctx, wui_tk_str id);
WUI_TK_EXPORT void wui_tk_imm_push_id_int(wui_tk_imm_ctx *ctx, int64_t id);
WUI_TK_EXPORT void wui_tk_imm_pop_id(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_id wui_tk_imm_resolve_id(const wui_tk_imm_ctx *ctx, wui_tk_str label_or_id);

WUI_TK_EXPORT void wui_tk_imm_push_padding(wui_tk_imm_ctx *ctx, wui_tk_vec2f padding);
WUI_TK_EXPORT void wui_tk_imm_pop_padding(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_padding(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_push_item_spacing(wui_tk_imm_ctx *ctx, wui_tk_vec2f spacing);
WUI_TK_EXPORT void wui_tk_imm_pop_item_spacing(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_item_spacing(const wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT void wui_tk_imm_push_font(wui_tk_imm_ctx *ctx, wui_tk_font_role role, float unscaled_size_px);
WUI_TK_EXPORT void wui_tk_imm_pop_font(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_font_role wui_tk_imm_font_role(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT float wui_tk_imm_scaled_font_size(const wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT uint8_t wui_tk_imm_push_clip_rect(wui_tk_imm_ctx *ctx, wui_tk_rect2f clip, bool intersect_current);
WUI_TK_EXPORT void wui_tk_imm_pop_clip_rect(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_rect2f wui_tk_imm_current_clip_rect(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT uint8_t wui_tk_imm_push_transform(wui_tk_imm_ctx *ctx, wui_tk_xform xf);
WUI_TK_EXPORT void wui_tk_imm_pop_transform(wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT void wui_tk_imm_set_next_item_width(wui_tk_imm_ctx *ctx, float width);
WUI_TK_EXPORT wui_tk_rect2f wui_tk_imm_last_item_rect(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_cursor_pos(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_set_cursor_pos(wui_tk_imm_ctx *ctx, wui_tk_vec2f pos);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_cursor_local_pos(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_set_cursor_local_pos(wui_tk_imm_ctx *ctx, wui_tk_vec2f local_pos);
WUI_TK_EXPORT void wui_tk_imm_set_cursor_local_x(wui_tk_imm_ctx *ctx, float local_x);
WUI_TK_EXPORT void wui_tk_imm_set_cursor_local_y(wui_tk_imm_ctx *ctx, float local_y);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_local_mouse_pos(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_window_pos(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_window_size(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_content_region_avail(const wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT void wui_tk_imm_submit_item(wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, wui_tk_id id, wui_tk_cursor cursor);
WUI_TK_EXPORT void wui_tk_imm_submit_hit_box(wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, wui_tk_id id, wui_tk_cursor cursor);
WUI_TK_EXPORT bool wui_tk_imm_is_item_hovered(const wui_tk_imm_ctx *ctx, bool allow_when_disabled);
WUI_TK_EXPORT bool wui_tk_imm_is_item_active(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT bool wui_tk_imm_is_item_clicked(const wui_tk_imm_ctx *ctx, wui_tk_mouse_button btn);
WUI_TK_EXPORT bool wui_tk_imm_is_item_deactivated(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT bool wui_tk_imm_is_item_deactivated_after_edit(const wui_tk_imm_ctx *ctx);

/* Primitive emitters on active slice. */
WUI_TK_EXPORT size_t wui_tk_imm_add_instance(wui_tk_imm_ctx *ctx, wui_tk_instance inst);
WUI_TK_EXPORT size_t wui_tk_imm_add_solid_rect(
    wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, wui_tk_color fill,
    float rounding_px, wui_tk_color border, float border_width_px, uint8_t corners);
WUI_TK_EXPORT size_t wui_tk_imm_add_animated_box(
    wui_tk_imm_ctx *ctx, wui_tk_id anim_id, wui_tk_rect2f rect,
    wui_tk_color fill_target, wui_tk_color border_target,
    float rounding_px, float border_width_px, uint16_t snappy_ms,
    uint16_t expressive_ms, wui_tk_easing easing, uint8_t corners);
WUI_TK_EXPORT size_t wui_tk_imm_add_shadow(
    wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, float rounding_px, float blur_px, wui_tk_color color);
WUI_TK_EXPORT size_t wui_tk_imm_add_textured_rect(
    wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, uint8_t texture_slot, wui_tk_color tint,
    float rounding_px, wui_tk_vec2f uv_min, wui_tk_vec2f uv_max, uint16_t array_layer);
WUI_TK_EXPORT size_t wui_tk_imm_add_chevron(
    wui_tk_imm_ctx *ctx, wui_tk_id anim_id, wui_tk_vec2f center, float size_px,
    float target_angle_deg, wui_tk_color color, float stroke_width_px);
WUI_TK_EXPORT size_t wui_tk_imm_add_spinner(
    wui_tk_imm_ctx *ctx, wui_tk_vec2f center, float radius_px, float stroke_width_px, wui_tk_color color);
WUI_TK_EXPORT size_t wui_tk_imm_add_playhead_cap(
    wui_tk_imm_ctx *ctx, wui_tk_vec2f top_center, float width_px, float height_px, wui_tk_color color);
WUI_TK_EXPORT size_t wui_tk_imm_add_line(
    wui_tk_imm_ctx *ctx, wui_tk_vec2f a, wui_tk_vec2f b, wui_tk_color color, float thickness_px);
WUI_TK_EXPORT size_t wui_tk_imm_add_waveform_rect(
    wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, wui_tk_waveform_draw descriptor,
    wui_tk_color color, float gain_scale);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_add_text(
    wui_tk_imm_ctx *ctx, wui_tk_vec2f pos, wui_tk_str utf8, wui_tk_color color, float wrap_width_px);
WUI_TK_EXPORT wui_tk_vec2f wui_tk_imm_measure_text(
    const wui_tk_imm_ctx *ctx, wui_tk_str utf8, float wrap_width_px);

/* ---- Widgets (Full Widgets.h/cpp Parity) ---- */

WUI_TK_EXPORT float wui_tk_imm_measure_button_width(wui_tk_imm_ctx *ctx, wui_tk_str label, bool primary);
/* Buttons take size.x as their width when it is positive, fit the label when it
 * is zero, and fill the available width less -size.x when it is negative, such
 * as -1 for a button across the row. A size.y of zero or less gives the
 * standard frame height. */
WUI_TK_EXPORT bool wui_tk_imm_button(wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size);
WUI_TK_EXPORT bool wui_tk_imm_primary_button(wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size);
WUI_TK_EXPORT bool wui_tk_imm_icon_button(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str icon_utf8, wui_tk_str tooltip,
    float side_px, bool selected, bool solid_selected);
WUI_TK_EXPORT bool wui_tk_imm_checkbox(wui_tk_imm_ctx *ctx, wui_tk_str label, bool *io_checked);
WUI_TK_EXPORT bool wui_tk_imm_selectable(wui_tk_imm_ctx *ctx, wui_tk_str label, bool selected, wui_tk_vec2f size);

WUI_TK_EXPORT bool wui_tk_imm_input_text(
    wui_tk_imm_ctx *ctx, wui_tk_str label, const wui_tk_imm_input_desc *desc, wui_tk_imm_text_buf *io_buf);
WUI_TK_EXPORT bool wui_tk_imm_input_text_multiline(
    wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size, uint32_t flags, wui_tk_imm_text_buf *io_buf);

WUI_TK_EXPORT bool wui_tk_imm_scrub_float(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str label, float *io_value, const wui_tk_imm_scrub_float_desc *desc);
WUI_TK_EXPORT bool wui_tk_imm_scrub_float2(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str label, float values[2], const wui_tk_imm_scrub_float_desc *desc);
WUI_TK_EXPORT bool wui_tk_imm_scrub_int(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str label, int32_t *io_value, const wui_tk_imm_scrub_int_desc *desc);
WUI_TK_EXPORT bool wui_tk_imm_scrub_float_box(
    wui_tk_imm_ctx *ctx, wui_tk_str id, float *io_value, const wui_tk_imm_scrub_float_desc *desc);
WUI_TK_EXPORT bool wui_tk_imm_scrub_float2_box(
    wui_tk_imm_ctx *ctx, wui_tk_str id, float values[2], const wui_tk_imm_scrub_float_desc *desc);
WUI_TK_EXPORT bool wui_tk_imm_last_two_value_rect(const wui_tk_imm_ctx *ctx, wui_tk_rect2f *out_rect);

WUI_TK_EXPORT bool wui_tk_imm_zoom_scrollbar(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_rect2f rect, double total_range, double min_view_span,
    double *io_view_start, double *io_view_end, wui_tk_zoom_scroll_state *state, bool *out_fit_requested);

WUI_TK_EXPORT bool wui_tk_imm_begin_combo(wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str preview);
WUI_TK_EXPORT bool wui_tk_imm_begin_labeled_combo(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str label, wui_tk_str preview);
WUI_TK_EXPORT void wui_tk_imm_end_combo(wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT bool wui_tk_imm_begin_tab_bar(wui_tk_imm_ctx *ctx, wui_tk_str id);
WUI_TK_EXPORT bool wui_tk_imm_begin_tab_item(wui_tk_imm_ctx *ctx, wui_tk_str label);
WUI_TK_EXPORT void wui_tk_imm_end_tab_item(wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT void wui_tk_imm_end_tab_bar(wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT bool wui_tk_imm_tree_folder_row(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str label,
    wui_tk_str folder_icon_utf8, bool default_open, bool force_open);
WUI_TK_EXPORT float wui_tk_imm_tree_item_indent(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT bool wui_tk_imm_collapsible_section(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str title,
    bool *io_open, bool *out_reset_clicked, wui_tk_str reset_tooltip);

WUI_TK_EXPORT wui_tk_splitter_action wui_tk_imm_splitter(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_splitter_edge edge,
    bool area_before, float *io_size, float min_size, float max_size);

WUI_TK_EXPORT bool wui_tk_imm_menu_item(
    wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_str shortcut, bool checked, bool enabled);
WUI_TK_EXPORT bool wui_tk_imm_begin_menu_popup(wui_tk_imm_ctx *ctx, wui_tk_str id);
WUI_TK_EXPORT bool wui_tk_imm_begin_menu_popup_context_item(wui_tk_imm_ctx *ctx, wui_tk_str id);
WUI_TK_EXPORT void wui_tk_imm_end_menu_popup(wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT bool wui_tk_imm_header_with_icon_action(
    wui_tk_imm_ctx *ctx, wui_tk_str title, wui_tk_str button_id,
    wui_tk_str icon_utf8, wui_tk_str tooltip);
WUI_TK_EXPORT bool wui_tk_imm_link_button(wui_tk_imm_ctx *ctx, wui_tk_str label);
WUI_TK_EXPORT bool wui_tk_imm_show_advanced_toggle(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str show_label, wui_tk_str hide_label, bool *io_open);

WUI_TK_EXPORT bool wui_tk_imm_callout(
    wui_tk_imm_ctx *ctx, wui_tk_severity level, wui_tk_str text, wui_tk_str action_label);
WUI_TK_EXPORT void wui_tk_imm_chip(wui_tk_imm_ctx *ctx, wui_tk_str text, wui_tk_color color);
WUI_TK_EXPORT float wui_tk_imm_measure_chip_width(wui_tk_imm_ctx *ctx, wui_tk_str text);

WUI_TK_EXPORT bool wui_tk_imm_segmented_control(
    wui_tk_imm_ctx *ctx, wui_tk_str id, const wui_tk_str *labels, size_t count,
    int32_t *io_index, float width, const wui_tk_str *optional_tooltips);
WUI_TK_EXPORT bool wui_tk_imm_pill(
    wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_str label, bool selected, float row_right, bool first);

WUI_TK_EXPORT bool wui_tk_imm_begin_card(wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_color background, float padding);
WUI_TK_EXPORT void wui_tk_imm_end_card(wui_tk_imm_ctx *ctx);

WUI_TK_EXPORT void wui_tk_imm_spinner(wui_tk_imm_ctx *ctx, float radius, wui_tk_color color);
WUI_TK_EXPORT void wui_tk_imm_progress_bar(wui_tk_imm_ctx *ctx, float fraction, wui_tk_vec2f size);
WUI_TK_EXPORT void wui_tk_imm_draw_icon_at(
    wui_tk_imm_ctx *ctx, wui_tk_str icon_utf8, wui_tk_vec2f center, float unscaled_size, wui_tk_color color);
WUI_TK_EXPORT void wui_tk_imm_dashed_rect(
    wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, wui_tk_color color,
    float thickness, float rounding, float dash, float gap);
WUI_TK_EXPORT void wui_tk_imm_draw_playhead(
    wui_tk_imm_ctx *ctx, float x, float top, float bottom, wui_tk_color color, bool show_line);
WUI_TK_EXPORT void wui_tk_imm_draw_scrim_label(
    wui_tk_imm_ctx *ctx, wui_tk_vec2f pos, wui_tk_color color, wui_tk_str text);
WUI_TK_EXPORT void wui_tk_imm_draw_layout_pictogram(
    wui_tk_imm_ctx *ctx, wui_tk_layout_pictogram pictogram, wui_tk_rect2f rect,
    wui_tk_color footage_color, wui_tk_color material_color);

WUI_TK_EXPORT int32_t wui_tk_imm_dialog_buttons(
    wui_tk_imm_ctx *ctx, const wui_tk_dialog_button_desc *buttons, size_t count,
    float min_width, wui_tk_str note);
WUI_TK_EXPORT bool wui_tk_imm_centered_button(
    wui_tk_imm_ctx *ctx, wui_tk_str label, bool primary, float min_width);
WUI_TK_EXPORT void wui_tk_imm_centered_status(
    wui_tk_imm_ctx *ctx, wui_tk_str icon_utf8, wui_tk_color color, wui_tk_str title, wui_tk_str subtitle);

WUI_TK_EXPORT void wui_tk_imm_align_text_to_frame(wui_tk_imm_ctx *ctx, float frame_height);
WUI_TK_EXPORT void wui_tk_imm_text_unformatted(wui_tk_imm_ctx *ctx, wui_tk_str text);
WUI_TK_EXPORT void wui_tk_imm_text_colored(wui_tk_imm_ctx *ctx, wui_tk_color color, wui_tk_str text);
WUI_TK_EXPORT void wui_tk_imm_bold_text(wui_tk_imm_ctx *ctx, wui_tk_str text, float unscaled_size);
WUI_TK_EXPORT void wui_tk_imm_tool_header(wui_tk_imm_ctx *ctx, wui_tk_str title, wui_tk_str description);
WUI_TK_EXPORT void wui_tk_imm_group_label(wui_tk_imm_ctx *ctx, wui_tk_str text);
WUI_TK_EXPORT void wui_tk_imm_hint(wui_tk_imm_ctx *ctx, wui_tk_str text);
WUI_TK_EXPORT void wui_tk_imm_item_tooltip(wui_tk_imm_ctx *ctx, wui_tk_str text);

WUI_TK_EXPORT wui_tk_str wui_tk_imm_ellipsize_middle(
    const wui_tk_imm_ctx *ctx, wui_tk_str text, float max_width, wui_tk_arena *arena);
WUI_TK_EXPORT wui_tk_str wui_tk_imm_format_clock(double seconds, wui_tk_arena *arena);
WUI_TK_EXPORT wui_tk_str wui_tk_imm_format_primary_shortcut(wui_tk_str key, wui_tk_arena *arena);
WUI_TK_EXPORT bool wui_tk_imm_is_primary_modifier_down(const wui_tk_imm_input *input);

WUI_TK_EXPORT void wui_tk_imm_request_redraw(void);
WUI_TK_EXPORT bool wui_tk_imm_take_redraw_request(void);
WUI_TK_EXPORT void wui_tk_imm_request_redraw_in(int32_t milliseconds);
WUI_TK_EXPORT bool wui_tk_imm_take_redraw_wait_ms(int32_t *out_ms);

/* ---- Frame Audits & Low-Level Accessors ---- */

WUI_TK_EXPORT const wui_tk_audit_entry *wui_tk_imm_audit_entries(
    const wui_tk_imm_ctx *ctx,
    size_t *out_count);
WUI_TK_EXPORT wui_tk_cursor wui_tk_imm_cursor(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_slice *wui_tk_imm_active_slice(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_arena *wui_tk_imm_frame_arena(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT wui_tk_id wui_tk_imm_last_item_id(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT bool wui_tk_imm_is_disabled(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT uint64_t wui_tk_imm_frame_index(const wui_tk_imm_ctx *ctx);
WUI_TK_EXPORT uint32_t wui_tk_imm_viewport_id(const wui_tk_imm_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_IMM_H */
