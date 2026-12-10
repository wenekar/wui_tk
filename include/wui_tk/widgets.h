/* Built-in retained widgets. Call widget APIs on the UI thread. Constructors take
 * an optional parent, which owns the attached child. Destroy a detached widget through
 * its base widget. Void convenience setters accept NULL, and status-returning setters
 * report WUI_TK_ERR_INVALID_ARG for a NULL handle. */

#ifndef WUI_TK_WIDGETS_H
#define WUI_TK_WIDGETS_H

#include "wui_tk/anim.h"
#include "wui_tk/css.h"
#include "wui_tk/geom.h"
#include "wui_tk/scene.h"
#include "wui_tk/types.h"
#include "wui_tk/view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Button handle. */
typedef struct wui_tk_button wui_tk_button;
/* Text label handle. */
typedef struct wui_tk_label wui_tk_label;
/* Single-line text input handle. */
typedef struct wui_tk_input wui_tk_input;
/* Scrolling container handle. */
typedef struct wui_tk_scrollview wui_tk_scrollview;
/* Selectable list handle. */
typedef struct wui_tk_list wui_tk_list;
/* Dropdown handle. */
typedef struct wui_tk_dropdown wui_tk_dropdown;
/* Menu model owned by a menu layer handle. */
typedef struct wui_tk_menu wui_tk_menu;
/* Menu layer handle. */
typedef struct wui_tk_menu_layer wui_tk_menu_layer;
/* Command palette handle. */
typedef struct wui_tk_cmd_palette wui_tk_cmd_palette;
/* Checkbox, radio button, or switch handle. */
typedef struct wui_tk_toggle wui_tk_toggle;
/* Slider handle. */
typedef struct wui_tk_slider wui_tk_slider;
/* Progress indicator handle. */
typedef struct wui_tk_progress wui_tk_progress;
/* Activity indicator handle. */
typedef struct wui_tk_spinner wui_tk_spinner;
/* Icon handle. */
typedef struct wui_tk_icon wui_tk_icon;
/* Tab preview handle. */
typedef struct wui_tk_tab_preview wui_tk_tab_preview;
/* Tab bar handle. */
typedef struct wui_tk_tabbar wui_tk_tabbar;

/* ---------------------------------------------------------------------------
 * Button
 * --------------------------------------------------------------------------- */

/* Callback invoked when a button is activated by pointer, keyboard, or accessibility input. */
typedef void (*wui_tk_button_click_fn)(struct wui_tk_button *button, void *userdata);

/* Creates a button with copied text and appends it to parent.
 * Pass NULL for a detached widget. Returns NULL on allocation failure or when parent rejects it. */
WUI_TK_EXPORT wui_tk_button *wui_tk_button_new(wui_tk_widget *parent, const char *text);
/* Sets the click callback and its borrowed userdata in the widget's action handler.
 * Pass NULL fn to clear the handler. The callback runs synchronously on the UI thread. */
WUI_TK_EXPORT void wui_tk_button_on_click(wui_tk_button *button, wui_tk_button_click_fn fn, void *userdata);
/* Copies NUL-terminated text. Pass NULL to clear. Returns WUI_TK_ERR_INVALID_ARG
 * for a NULL or destroyed button, WUI_TK_ERR_OVERFLOW for text longer than INT_MAX
 * bytes, or WUI_TK_ERR_OUT_OF_MEMORY. The previous text survives failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_button_set_text(wui_tk_button *button, const char *text);
/* Returns text borrowed until the button text changes or the button is destroyed.
 * Returns an empty string for a NULL button. */
WUI_TK_EXPORT const char *wui_tk_button_text(const wui_tk_button *button);
WUI_TK_EXPORT void wui_tk_button_set_action_id(wui_tk_button *button, int32_t id);
WUI_TK_EXPORT void wui_tk_button_set_disabled(wui_tk_button *button, bool disabled);
WUI_TK_EXPORT bool wui_tk_button_is_disabled(const wui_tk_button *button);
WUI_TK_EXPORT bool wui_tk_button_is_pressed(const wui_tk_button *button);

/* Returns the base widget borrowed from button, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_button_widget(wui_tk_button *button);

/* ---------------------------------------------------------------------------
 * Label
 * --------------------------------------------------------------------------- */

/* Creates a label with copied text and appends it to parent. Pass NULL for a detached label.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_label *wui_tk_label_new(wui_tk_widget *parent, const char *text);
/* Copies NUL-terminated text and clears selection when the text changes. Pass NULL to
 * clear. Returns WUI_TK_ERR_INVALID_ARG for a NULL or destroyed label,
 * WUI_TK_ERR_OVERFLOW for more than INT_MAX bytes, or WUI_TK_ERR_OUT_OF_MEMORY. */
WUI_TK_EXPORT wui_tk_status wui_tk_label_set_text(wui_tk_label *label, const char *text);
/* Formats and copies text. Returns WUI_TK_ERR_INVALID_ARG for a missing format or
 * invalid label, WUI_TK_ERR_VALIDATION if formatting fails, or WUI_TK_ERR_OUT_OF_MEMORY. */
WUI_TK_EXPORT wui_tk_status wui_tk_label_set_textf(wui_tk_label *label, const char *format, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
/* Returns text borrowed until the label text changes or the label is destroyed.
 * Returns an empty string for a NULL label. */
WUI_TK_EXPORT const char *wui_tk_label_text(const wui_tk_label *label);
WUI_TK_EXPORT void wui_tk_label_set_wrap(wui_tk_label *label, wui_tk_label_wrap wrap);
WUI_TK_EXPORT void wui_tk_label_set_align(wui_tk_label *label, wui_tk_label_align align);
WUI_TK_EXPORT void wui_tk_label_set_selectable(wui_tk_label *label, bool selectable);
WUI_TK_EXPORT bool wui_tk_label_selection(const wui_tk_label *label, size_t *start, size_t *end);
WUI_TK_EXPORT void wui_tk_label_select_all(wui_tk_label *label);
WUI_TK_EXPORT void wui_tk_label_clear_selection(wui_tk_label *label);
WUI_TK_EXPORT bool wui_tk_label_copy_selection(wui_tk_label *label);
/* Copies the link target or clears it when target is NULL. Returns WUI_TK_ERR_INVALID_ARG
 * for a NULL or destroyed label, or WUI_TK_ERR_OUT_OF_MEMORY. */
WUI_TK_EXPORT wui_tk_status wui_tk_label_set_link(wui_tk_label *label, const char *target);
WUI_TK_EXPORT const char *wui_tk_label_link(const wui_tk_label *label);
WUI_TK_EXPORT void wui_tk_label_set_action_id(wui_tk_label *label, int32_t id);
WUI_TK_EXPORT void wui_tk_label_set_disabled(wui_tk_label *label, bool disabled);

/* Returns the base widget borrowed from label, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_label_widget(wui_tk_label *label);

/* ---------------------------------------------------------------------------
 * Text Input
 * --------------------------------------------------------------------------- */

#define WUI_TK_INPUT_BLINK_MS 500u

/* Callback invoked when the input widget emits a text change. */
typedef void (*wui_tk_input_change_fn)(struct wui_tk_input *in, void *userdata);

/* Callback invoked on the UI thread when an enabled input submits its current text. */
typedef void (*wui_tk_input_submit_fn)(wui_tk_input *input, void *userdata);

/* Creates a text input with copied text and appends it to parent.
 * Pass NULL for a detached widget. Returns NULL on allocation failure or when parent rejects it. */
WUI_TK_EXPORT wui_tk_input *wui_tk_input_new(wui_tk_widget *parent, const char *text);
/* Sets the change callback and its borrowed userdata in the widget's action handler.
 * Pass NULL fn to clear the handler. The callback runs synchronously on the UI thread. */
WUI_TK_EXPORT void wui_tk_input_on_change(wui_tk_input *in, wui_tk_input_change_fn fn, void *userdata);
/* Registers a callback for an unmodified Enter press outside IME composition. Pass NULL
 * for fn to clear the callback. The toolkit borrows userdata and accepts a NULL input. */
WUI_TK_EXPORT void wui_tk_input_on_submit(wui_tk_input *input, wui_tk_input_submit_fn fn, void *userdata);
/* Returns text borrowed until the next edit, text assignment, or destruction.
 * Returns an empty string for a NULL input. */
WUI_TK_EXPORT const char *wui_tk_input_text(const wui_tk_input *in);
WUI_TK_EXPORT size_t wui_tk_input_caret(const wui_tk_input *in);
WUI_TK_EXPORT bool wui_tk_input_selection(const wui_tk_input *in, size_t *start, size_t *end);
/* Copies normalized single-line UTF-8 text into the input. When the normalized result
 * equals the current text, returns WUI_TK_OK without reallocating, moving the caret or
 * selection, or clearing edit history. Otherwise replaces the text, moves the caret to
 * the end, clears edit history, and clears any pending focus-out commit without emitting
 * WUI_TK_ACTION_CHANGE. Pass NULL to clear. Returns WUI_TK_ERR_INVALID_ARG for a NULL or
 * destroyed input, WUI_TK_ERR_OVERFLOW for more than INT_MAX bytes, or
 * WUI_TK_ERR_OUT_OF_MEMORY. */
WUI_TK_EXPORT wui_tk_status wui_tk_input_set_text(wui_tk_input *in, const char *utf8);
/* Copies normalized UTF-8 placeholder text displayed when the input is empty. Returns
 * WUI_TK_OK without reallocating or invalidating paint when the normalized text is
 * unchanged. Pass NULL to clear. Returns WUI_TK_ERR_INVALID_ARG for a NULL or destroyed
 * input, WUI_TK_ERR_OVERFLOW for more than INT_MAX bytes, or WUI_TK_ERR_OUT_OF_MEMORY. */
WUI_TK_EXPORT wui_tk_status wui_tk_input_set_placeholder(wui_tk_input *in, const char *utf8);
WUI_TK_EXPORT void wui_tk_input_set_action_id(wui_tk_input *in, int32_t id);
WUI_TK_EXPORT void wui_tk_input_select_all(wui_tk_input *in);
WUI_TK_EXPORT void wui_tk_input_clear(wui_tk_input *in);
WUI_TK_EXPORT bool wui_tk_input_insert_text(wui_tk_input *in, const char *utf8);
WUI_TK_EXPORT bool wui_tk_input_command(wui_tk_input *in, wui_tk_edit_command command);
WUI_TK_EXPORT bool wui_tk_input_can_command(const wui_tk_input *in, wui_tk_edit_command command);
WUI_TK_EXPORT int32_t wui_tk_input_text_inset(const wui_tk_input *in);
WUI_TK_EXPORT wui_tk_input *wui_tk_input_of(wui_tk_widget *widget);

/* Returns the base widget borrowed from in, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_input_widget(wui_tk_input *in);

/* ---------------------------------------------------------------------------
 * Scrollview
 * --------------------------------------------------------------------------- */

typedef struct wui_tk_scroll_metrics {
    int32_t history_lines;
    int32_t visible_lines;
    int32_t view_offset;
} wui_tk_scroll_metrics;

/* Creates a scrolling container and appends it to parent. Pass NULL for a detached widget.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_scrollview *wui_tk_scrollview_new(wui_tk_widget *parent);
WUI_TK_EXPORT wui_tk_widget *wui_tk_scrollview_child(const wui_tk_scrollview *sv);
WUI_TK_EXPORT int32_t wui_tk_scrollview_offset(const wui_tk_scrollview *sv);
WUI_TK_EXPORT int32_t wui_tk_scrollview_content_height(const wui_tk_scrollview *sv);
WUI_TK_EXPORT int32_t wui_tk_scrollview_viewport_height(const wui_tk_scrollview *sv);
WUI_TK_EXPORT void wui_tk_scrollview_scroll_to(wui_tk_scrollview *sv, int32_t y);
WUI_TK_EXPORT void wui_tk_scrollview_scroll_by(wui_tk_scrollview *sv, int32_t dy);
WUI_TK_EXPORT void wui_tk_scrollview_set_scroll_step(wui_tk_scrollview *sv, int32_t px);
WUI_TK_EXPORT void wui_tk_scrollview_set_scrollbar(wui_tk_scrollview *sv, bool enabled);
WUI_TK_EXPORT void wui_tk_scrollview_set_metrics(wui_tk_scrollview *sv, wui_tk_scroll_metrics metrics);
WUI_TK_EXPORT void wui_tk_scrollview_clear_metrics(wui_tk_scrollview *sv);
WUI_TK_EXPORT void wui_tk_scrollview_set_overlay(wui_tk_scrollview *sv, bool overlay);
WUI_TK_EXPORT void wui_tk_scrollview_flash(wui_tk_scrollview *sv);
WUI_TK_EXPORT void wui_tk_scrollview_hide(wui_tk_scrollview *sv);
WUI_TK_EXPORT bool wui_tk_scrollview_is_shown(const wui_tk_scrollview *sv);

/* Returns the base widget borrowed from sv, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_scrollview_widget(wui_tk_scrollview *sv);

/* ---------------------------------------------------------------------------
 * List
 * --------------------------------------------------------------------------- */

#define WUI_TK_LIST_ITEM_DISABLED  (1u << 0)
#define WUI_TK_LIST_ITEM_CHECKED   (1u << 1)
#define WUI_TK_LIST_ITEM_SEPARATOR (1u << 2)
#define WUI_TK_LIST_ITEM_SUBMENU   (1u << 3)

/* Creates a list and appends it to parent. Pass NULL for a detached widget.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_list *wui_tk_list_new(wui_tk_widget *parent);
WUI_TK_EXPORT void wui_tk_list_set_focusable(wui_tk_list *l, bool focusable);
/* Replaces the list with copies of n items. Retains selection by key or label when
 * the matching item remains selectable. Pass NULL and 0 to clear the list. Returns
 * WUI_TK_ERR_INVALID_ARG for an invalid handle or item range, or WUI_TK_ERR_OUT_OF_MEMORY
 * on allocation failure. The list retains its previous items on failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_list_set_items(
    wui_tk_list *list, const wui_tk_list_item *items, int32_t n);
/* Replaces remove_count items starting at index with copies of add_count items.
 * Pass zero counts to insert or remove. Preserves selection and returns the same
 * statuses as wui_tk_list_set_items, or WUI_TK_ERR_OVERFLOW if the size exceeds INT32_MAX. */
WUI_TK_EXPORT wui_tk_status wui_tk_list_splice(
    wui_tk_list *list, int32_t index, int32_t remove_count,
    const wui_tk_list_item *items, int32_t add_count);
WUI_TK_EXPORT void wui_tk_list_set_wrap_navigation(wui_tk_list *l, bool wrap);
WUI_TK_EXPORT void wui_tk_list_pin_metrics(wui_tk_list *l, const wui_tk_list *like);
WUI_TK_EXPORT bool wui_tk_list_has_items(const wui_tk_list *l, const wui_tk_list_item *items, int32_t n);
WUI_TK_EXPORT int32_t wui_tk_list_count(const wui_tk_list *l);
/* Returns a read-only item borrowed until the next item update or destruction.
 * Shortcut text includes any rendered check or submenu indicator. Returns NULL for
 * a NULL list or an out-of-range index. */
WUI_TK_EXPORT const wui_tk_list_item *wui_tk_list_item_at(const wui_tk_list *l, int32_t index);
WUI_TK_EXPORT int32_t wui_tk_list_selected(const wui_tk_list *l);
WUI_TK_EXPORT int32_t wui_tk_list_hovered(const wui_tk_list *l);
WUI_TK_EXPORT void wui_tk_list_select(wui_tk_list *l, int32_t index);
WUI_TK_EXPORT void wui_tk_list_select_edge(wui_tk_list *l, int32_t dir);
WUI_TK_EXPORT int32_t wui_tk_list_step(wui_tk_list *l, int32_t dir);
WUI_TK_EXPORT wui_tk_rect2i wui_tk_list_item_rect(const wui_tk_list *l, int32_t index);
WUI_TK_EXPORT int32_t wui_tk_list_label_inset(const wui_tk_list *l);
WUI_TK_EXPORT wui_tk_insets2i wui_tk_list_shadow(const wui_tk_list *l);
WUI_TK_EXPORT int32_t wui_tk_list_row_height(const wui_tk_list *l);
WUI_TK_EXPORT int32_t wui_tk_list_edge_pad(const wui_tk_list *l);
WUI_TK_EXPORT const wui_tk_drop_indicator *wui_tk_list_drop_indicator(const wui_tk_list *l);
WUI_TK_EXPORT int32_t wui_tk_list_drop_into(const wui_tk_list *l);
WUI_TK_EXPORT int32_t wui_tk_list_drop_slot(const wui_tk_list *l);

/* Returns the base widget borrowed from l, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_list_widget(wui_tk_list *l);
/* Returns a list handle borrowed from widget, or NULL when widget is NULL or another type. */
WUI_TK_EXPORT wui_tk_list *wui_tk_list_of(wui_tk_widget *widget);

/* ---------------------------------------------------------------------------
 * Dropdown
 * --------------------------------------------------------------------------- */

/* Creates a dropdown and appends it to parent. Pass NULL for a detached widget.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_dropdown *wui_tk_dropdown_new(wui_tk_widget *parent);
/* Replaces all choices with copies and retains the selected value when present.
 * Selects the first choice if the previous value is absent. Pass NULL and 0 to clear.
 * Returns WUI_TK_ERR_INVALID_ARG for an invalid handle or array, WUI_TK_ERR_OVERFLOW
 * for too many choices, or WUI_TK_ERR_OUT_OF_MEMORY. Failure preserves the choices. */
WUI_TK_EXPORT wui_tk_status wui_tk_dropdown_set_items(
    wui_tk_dropdown *dropdown,
    const wui_tk_dropdown_item *items,
    size_t count);
/* Replaces remove_count choices at index with add_count copied choices. Keeps the
 * selected value when it survives. Returns WUI_TK_ERR_INVALID_ARG for an invalid range,
 * WUI_TK_ERR_OVERFLOW for too many choices, or WUI_TK_ERR_OUT_OF_MEMORY on allocation failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_dropdown_splice(
    wui_tk_dropdown *dropdown, size_t index, size_t remove_count,
    const wui_tk_dropdown_item *items, size_t add_count);
/* Selects the choice with the given value. Pass NULL to clear the selection.
 * Returns WUI_TK_ERR_INVALID_ARG for a NULL or destroyed dropdown, WUI_TK_ERR_NOT_FOUND
 * for an unknown value, or WUI_TK_ERR_OUT_OF_MEMORY if the caption cannot be allocated.
 * The current selection survives failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_dropdown_set_value(wui_tk_dropdown *dropdown, const char *value);
WUI_TK_EXPORT void wui_tk_dropdown_set_action_id(wui_tk_dropdown *dropdown, int32_t id);
/* Returns the selected value borrowed until choices change or the dropdown is destroyed.
 * Returns an empty string when the dropdown or selection is absent. */
WUI_TK_EXPORT const char *wui_tk_dropdown_value(const wui_tk_dropdown *dropdown);
/* Opens the searchable popup on the dropdown's surface. Returns false for a missing,
 * disabled, detached, or empty dropdown, or if the popup cannot be prepared. */
WUI_TK_EXPORT bool wui_tk_dropdown_open(wui_tk_dropdown *dropdown);
WUI_TK_EXPORT void wui_tk_dropdown_close(wui_tk_dropdown *dropdown);
WUI_TK_EXPORT bool wui_tk_dropdown_is_open(const wui_tk_dropdown *dropdown);

/* Returns the base widget borrowed from dropdown, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_dropdown_widget(wui_tk_dropdown *dropdown);

/* ---------------------------------------------------------------------------
 * Menu & Menu Layer
 * --------------------------------------------------------------------------- */

#define WUI_TK_MENU_MAX_LEVELS 8

typedef struct wui_tk_menu_desc {
    const wui_tk_menu_item *items;
    wui_tk_action_fn on_action;
    wui_tk_menu_submenu_provider_fn on_submenu;
    void *userdata;
    wui_tk_vec2i pos;
    int32_t count;
    uint32_t hover_delay_ms;
} wui_tk_menu_desc;

/* Opens the layer's menu from desc. Returns false for a NULL layer, invalid descriptor,
 * or failure to create menu items. */
WUI_TK_EXPORT bool wui_tk_menu_show(wui_tk_menu_layer *layer, const wui_tk_menu_desc *desc);
WUI_TK_EXPORT void wui_tk_menu_set_action_handler(wui_tk_menu *m, wui_tk_action_fn fn, void *userdata);
WUI_TK_EXPORT void wui_tk_menu_set_submenu_provider(wui_tk_menu *m, wui_tk_menu_submenu_provider_fn fn, void *userdata);
WUI_TK_EXPORT void wui_tk_menu_set_hover_delay(wui_tk_menu *m, uint32_t ms);
WUI_TK_EXPORT bool wui_tk_menu_open(wui_tk_menu *m, const wui_tk_menu_item *items, int32_t n);
WUI_TK_EXPORT void wui_tk_menu_close(wui_tk_menu *m);
WUI_TK_EXPORT void wui_tk_menu_close_submenus(wui_tk_menu *m);
WUI_TK_EXPORT bool wui_tk_menu_is_open(const wui_tk_menu *m);
WUI_TK_EXPORT uint32_t wui_tk_menu_generation(const wui_tk_menu *m);
WUI_TK_EXPORT int32_t wui_tk_menu_level_count(const wui_tk_menu *m);
WUI_TK_EXPORT wui_tk_widget *wui_tk_menu_level_widget(wui_tk_menu *m, int32_t depth);
WUI_TK_EXPORT wui_tk_rect2i wui_tk_menu_level_anchor(const wui_tk_menu *m, int32_t depth);
WUI_TK_EXPORT wui_tk_insets2i wui_tk_menu_level_shadow(const wui_tk_menu *m, int32_t depth);
WUI_TK_EXPORT uint64_t wui_tk_menu_tick(wui_tk_menu *m, uint64_t now_ms);

/* Creates a menu layer with its own menu and appends it to parent. Pass NULL for a
 * detached layer. Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_menu_layer *wui_tk_menu_layer_new(wui_tk_widget *parent);
/* Returns the menu owned by layer, or NULL for a NULL layer. */
WUI_TK_EXPORT wui_tk_menu *wui_tk_menu_layer_menu(wui_tk_menu_layer *layer);
WUI_TK_EXPORT void wui_tk_menu_layer_set_origin(wui_tk_menu_layer *layer, wui_tk_vec2i origin);
WUI_TK_EXPORT void wui_tk_menu_layer_set_first_level(wui_tk_menu_layer *layer, int32_t first);

/* Returns the base widget borrowed from layer, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_menu_layer_widget(wui_tk_menu_layer *layer);

/* ---------------------------------------------------------------------------
 * Command Palette
 * --------------------------------------------------------------------------- */

#define WUI_TK_PALETTE_MAX_ROWS 12

typedef struct wui_tk_palette_cmd {
    const char *label;
    const char *shortcut;
    int32_t action;
} wui_tk_palette_cmd;

/* Creates a command palette and appends it to parent. Pass NULL for a detached widget.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_cmd_palette *wui_tk_cmd_palette_new(wui_tk_widget *parent);
WUI_TK_EXPORT bool wui_tk_cmd_palette_open(
    wui_tk_cmd_palette *p,
    const wui_tk_palette_cmd *cmds,
    int32_t n);
WUI_TK_EXPORT void wui_tk_cmd_palette_close(wui_tk_cmd_palette *p);
WUI_TK_EXPORT bool wui_tk_cmd_palette_is_open(const wui_tk_cmd_palette *p);
WUI_TK_EXPORT const char *wui_tk_cmd_palette_query(const wui_tk_cmd_palette *p);

/* Returns the base widget borrowed from p, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_cmd_palette_widget(wui_tk_cmd_palette *p);

/* ---------------------------------------------------------------------------
 * Toggle (Checkbox, Radio, Switch)
 * --------------------------------------------------------------------------- */

typedef enum wui_tk_toggle_kind {
    WUI_TK_TOGGLE_CHECKBOX = 0,
    WUI_TK_TOGGLE_RADIO = 1,
    WUI_TK_TOGGLE_SWITCH = 2
} wui_tk_toggle_kind;

/* Callback invoked when a checkbox changes its checked state through activation. */
typedef void (*wui_tk_checkbox_toggle_fn)(struct wui_tk_toggle *toggle, bool checked, void *userdata);

/* Creates a checkbox with a copied label and appends it to parent.
 * Pass NULL for a detached widget. Returns NULL on allocation failure or when parent rejects it. */
WUI_TK_EXPORT wui_tk_toggle *wui_tk_checkbox_new(wui_tk_widget *parent, const char *label, bool checked);
/* Sets the toggle callback and its borrowed userdata in the widget's action handler.
 * Pass NULL fn to clear the handler. The callback runs synchronously on the UI thread. */
WUI_TK_EXPORT void wui_tk_checkbox_on_toggle(wui_tk_toggle *toggle, wui_tk_checkbox_toggle_fn fn, void *userdata);
/* Creates a toggle of kind with a copied label. Pass NULL for a detached toggle.
 * Returns NULL for an invalid kind, on allocation failure, or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_toggle *wui_tk_toggle_new(
    wui_tk_widget *parent, wui_tk_toggle_kind kind, const char *label, bool checked);
WUI_TK_EXPORT wui_tk_toggle_kind wui_tk_toggle_kind_of(const wui_tk_toggle *toggle);
/* Copies the toggle label. Pass NULL to clear. Returns WUI_TK_ERR_INVALID_ARG for a
 * NULL or destroyed toggle, WUI_TK_ERR_OVERFLOW for more than INT_MAX bytes, or
 * WUI_TK_ERR_OUT_OF_MEMORY. */
WUI_TK_EXPORT wui_tk_status wui_tk_toggle_set_label(wui_tk_toggle *toggle, const char *label);
WUI_TK_EXPORT const char *wui_tk_toggle_label(const wui_tk_toggle *toggle);
WUI_TK_EXPORT void wui_tk_toggle_set_checked(wui_tk_toggle *toggle, bool checked);
WUI_TK_EXPORT bool wui_tk_toggle_is_checked(const wui_tk_toggle *toggle);
WUI_TK_EXPORT void wui_tk_toggle_set_disabled(wui_tk_toggle *toggle, bool disabled);
WUI_TK_EXPORT bool wui_tk_toggle_is_disabled(const wui_tk_toggle *toggle);
WUI_TK_EXPORT void wui_tk_toggle_set_action_id(wui_tk_toggle *toggle, int32_t id);

/* Returns the base widget borrowed from toggle, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_toggle_widget(wui_tk_toggle *toggle);

/* ---------------------------------------------------------------------------
 * Slider, Progress, Spinner, Icon
 * --------------------------------------------------------------------------- */

/* Creates a slider and appends it to parent. Pass NULL for a detached widget.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_slider *wui_tk_slider_new(wui_tk_widget *parent);
WUI_TK_EXPORT void wui_tk_slider_set_range(wui_tk_slider *slider, float min, float max);
WUI_TK_EXPORT void wui_tk_slider_set_step(wui_tk_slider *slider, float step);
WUI_TK_EXPORT void wui_tk_slider_set_value(wui_tk_slider *slider, float value);
WUI_TK_EXPORT float wui_tk_slider_value(const wui_tk_slider *slider);
WUI_TK_EXPORT float wui_tk_slider_min(const wui_tk_slider *slider);
WUI_TK_EXPORT float wui_tk_slider_max(const wui_tk_slider *slider);
WUI_TK_EXPORT void wui_tk_slider_set_disabled(wui_tk_slider *slider, bool disabled);
WUI_TK_EXPORT bool wui_tk_slider_is_disabled(const wui_tk_slider *slider);
WUI_TK_EXPORT void wui_tk_slider_set_action_id(wui_tk_slider *slider, int32_t id);

/* Returns the base widget borrowed from slider, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_slider_widget(wui_tk_slider *slider);

/* Creates a progress indicator and appends it to parent. Pass NULL for a detached widget.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_progress *wui_tk_progress_new(wui_tk_widget *parent);
/* Sets determinate progress as a fraction clamped to [0, 1]. Accepts NULL. */
WUI_TK_EXPORT void wui_tk_progress_set_value(wui_tk_progress *progress, float value);
WUI_TK_EXPORT float wui_tk_progress_value(const wui_tk_progress *progress);
WUI_TK_EXPORT void wui_tk_progress_set_indeterminate(wui_tk_progress *progress, bool indeterminate);
WUI_TK_EXPORT bool wui_tk_progress_is_indeterminate(const wui_tk_progress *progress);

/* Returns the base widget borrowed from progress, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_progress_widget(wui_tk_progress *progress);

/* Creates a spinner and appends it to parent. Pass NULL for a detached widget.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_spinner *wui_tk_spinner_new(wui_tk_widget *parent);
WUI_TK_EXPORT void wui_tk_spinner_set_cell_span(wui_tk_spinner *spinner, int32_t cells);
WUI_TK_EXPORT int32_t wui_tk_spinner_cell_span(const wui_tk_spinner *spinner);
WUI_TK_EXPORT void wui_tk_spinner_set_running(wui_tk_spinner *spinner, bool running);
WUI_TK_EXPORT bool wui_tk_spinner_is_running(const wui_tk_spinner *spinner);

/* Returns the base widget borrowed from spinner, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_spinner_widget(wui_tk_spinner *spinner);

/* Creates a icon and appends it to parent. Pass NULL for a detached widget.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_icon *wui_tk_icon_new(wui_tk_widget *parent);
WUI_TK_EXPORT void wui_tk_icon_set_image(wui_tk_icon *icon, const wui_tk_image_ref *image);
WUI_TK_EXPORT bool wui_tk_icon_has_image(const wui_tk_icon *icon);
/* Copies the accessible label. Pass NULL to clear. Returns WUI_TK_ERR_INVALID_ARG
 * for a NULL or destroyed icon, WUI_TK_ERR_OVERFLOW for more than INT_MAX bytes, or
 * WUI_TK_ERR_OUT_OF_MEMORY. */
WUI_TK_EXPORT wui_tk_status wui_tk_icon_set_label(wui_tk_icon *icon, const char *label);
WUI_TK_EXPORT const char *wui_tk_icon_label(const wui_tk_icon *icon);
WUI_TK_EXPORT void wui_tk_icon_set_action_id(wui_tk_icon *icon, int32_t id);

/* Returns the base widget borrowed from icon, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_icon_widget(wui_tk_icon *icon);

/* ---------------------------------------------------------------------------
 * Tab Preview & Tab Bar
 * --------------------------------------------------------------------------- */

typedef struct wui_tk_tab_preview_source {
    bool (*capture)(
        void *userdata,
        int32_t index,
        int32_t width,
        int32_t max_height,
        bool dragging,
        const char **title,
        const wui_tk_image_ref **image);
    void *userdata;
} wui_tk_tab_preview_source;

/* Creates a tab preview and appends it to parent. Pass NULL for a detached widget.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_tab_preview *wui_tk_tab_preview_new(wui_tk_widget *parent);
WUI_TK_EXPORT void wui_tk_tab_preview_set_managed_anchor(wui_tk_tab_preview *p, bool managed);
WUI_TK_EXPORT bool wui_tk_tab_preview_sync_anchor(wui_tk_tab_preview *p, int32_t index, wui_tk_rect2i anchor);
WUI_TK_EXPORT void wui_tk_tab_preview_set_source(wui_tk_tab_preview *p, const wui_tk_tab_preview_source *source);
WUI_TK_EXPORT void wui_tk_tab_preview_hover(wui_tk_tab_preview *p, int32_t index, wui_tk_rect2i anchor);
WUI_TK_EXPORT void wui_tk_tab_preview_suppress(wui_tk_tab_preview *p);
WUI_TK_EXPORT void wui_tk_tab_preview_follow(wui_tk_tab_preview *p, int32_t index, wui_tk_vec2i at);
WUI_TK_EXPORT void wui_tk_tab_preview_hide(wui_tk_tab_preview *p);
WUI_TK_EXPORT bool wui_tk_tab_preview_is_visible(const wui_tk_tab_preview *p);
WUI_TK_EXPORT int32_t wui_tk_tab_preview_image_width(const wui_tk_tab_preview *p, bool dragging);

/* Returns the base widget borrowed from p, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_tab_preview_widget(wui_tk_tab_preview *p);

#define WUI_TK_TABBAR_ANIM_DURATION_MS 150
#define WUI_TK_TABBAR_RESIZE_ANIM_MS   200
#define WUI_TK_TABBAR_SLIDE_ANIM_MS    250
#define WUI_TK_TABBAR_FADE_DP          32
#define WUI_TK_TABBAR_NEW_TAB         (-2)

typedef enum wui_tk_tab_action_kind {
    WUI_TK_TAB_ACTION_MOVE = WUI_TK_ACTION_USER,
    WUI_TK_TAB_ACTION_DRAG = WUI_TK_ACTION_USER + 1,
    WUI_TK_TAB_ACTION_TEAR_OFF = WUI_TK_ACTION_USER + 2
} wui_tk_tab_action_kind;

typedef enum wui_tk_tab_drag_state {
    WUI_TK_TAB_DRAG_NONE = 0,
    WUI_TK_TAB_DRAG_PENDING = 1,
    WUI_TK_TAB_DRAG_REORDER = 2,
    WUI_TK_TAB_DRAG_DETACH = 3
} wui_tk_tab_drag_state;

/* Ripples from successive presses overlap: one slot per in-flight press. */
#define WUI_TK_TAB_RIPPLE_SLOTS 4

typedef struct wui_tk_tab_label {
    const char *text;
    bool active;
} wui_tk_tab_label;

/* Creates a tab bar and appends it to parent. Pass NULL for a detached widget.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_tabbar *wui_tk_tabbar_new(wui_tk_widget *parent);
WUI_TK_EXPORT void wui_tk_tabbar_set_empty_title(wui_tk_tabbar *tb, const char *text);
WUI_TK_EXPORT void wui_tk_tabbar_set_shortcut_prefix(wui_tk_tabbar *tb, const char *text);
WUI_TK_EXPORT void wui_tk_tabbar_set_tabs(wui_tk_tabbar *tb, const wui_tk_tab_label *tabs, int32_t n_tabs);
WUI_TK_EXPORT void wui_tk_tabbar_set_bg_color(wui_tk_tabbar *tb, wui_tk_color bg);
WUI_TK_EXPORT bool wui_tk_tabbar_insert_tab(wui_tk_tabbar *tb, int32_t slot);
WUI_TK_EXPORT bool wui_tk_tabbar_remove_tab(wui_tk_tabbar *tb, int32_t index);
WUI_TK_EXPORT void wui_tk_tabbar_move_tab(wui_tk_tabbar *tb, int32_t from, int32_t to);
WUI_TK_EXPORT bool wui_tk_tabbar_begin_open(wui_tk_tabbar *tb, int32_t index, uint64_t now_ms);
WUI_TK_EXPORT bool wui_tk_tabbar_begin_close(wui_tk_tabbar *tb, int32_t index, uint64_t now_ms);
WUI_TK_EXPORT int32_t wui_tk_tabbar_closing_tab(const wui_tk_tabbar *tb);
WUI_TK_EXPORT bool wui_tk_tabbar_is_closing(const wui_tk_tabbar *tb, int32_t index);
WUI_TK_EXPORT bool wui_tk_tabbar_closing_done(const wui_tk_tabbar *tb);
WUI_TK_EXPORT int32_t wui_tk_tabbar_height(const wui_tk_tabbar *tb);
WUI_TK_EXPORT int32_t wui_tk_tabbar_steady_height(const wui_tk_tabbar *tb);
WUI_TK_EXPORT int32_t wui_tk_tabbar_bar_height(const wui_tk_tabbar *tb);
WUI_TK_EXPORT bool wui_tk_tabbar_is_dragging(const wui_tk_tabbar *tb);
WUI_TK_EXPORT int32_t wui_tk_tabbar_hovered_tab(const wui_tk_tabbar *tb);
WUI_TK_EXPORT bool wui_tk_tabbar_tab_rect(const wui_tk_tabbar *tb, int32_t index, wui_tk_rect2i *out);
WUI_TK_EXPORT bool wui_tk_tabbar_close_rect(const wui_tk_tabbar *tb, int32_t index, wui_tk_rect2i *out);
WUI_TK_EXPORT bool wui_tk_tabbar_new_tab_rect(const wui_tk_tabbar *tb, wui_tk_rect2i *out);
WUI_TK_EXPORT void wui_tk_tabbar_set_external_drag(wui_tk_tabbar *tb, bool active, wui_tk_vec2i pos);
WUI_TK_EXPORT const wui_tk_drop_indicator *wui_tk_tabbar_drop_indicator(const wui_tk_tabbar *tb);
WUI_TK_EXPORT int32_t wui_tk_tabbar_drop_slot(const wui_tk_tabbar *tb);
WUI_TK_EXPORT int32_t wui_tk_tabbar_external_slot(const wui_tk_tabbar *tb);
WUI_TK_EXPORT bool wui_tk_tabbar_build_drag_scene(
    wui_tk_tabbar *tb,
    int32_t index,
    const wui_tk_image_ref *preview_image,
    wui_tk_scene *scene,
    wui_tk_vec2i *image_size,
    wui_tk_vec2i *hotspot);

/* Returns the base widget borrowed from tb, or NULL for a NULL handle. */
WUI_TK_EXPORT wui_tk_widget *wui_tk_tabbar_widget(wui_tk_tabbar *tb);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_WIDGETS_H */
