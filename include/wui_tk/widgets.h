/* Retained UI widget definitions and APIs (controls, containers, menus, command palette, and tab bar). */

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

/* ---------------------------------------------------------------------------
 * Button
 * --------------------------------------------------------------------------- */


/* Callback invoked when a button is activated by pointer, keyboard, or accessibility input. */
typedef void (*wui_tk_button_click_fn)(struct wui_tk_button *button, void *userdata);

typedef struct wui_tk_button_state {
    wui_tk_button_click_fn on_click;
    void *click_userdata;
    char *text;
    unsigned flags;
    int32_t action_id;
} wui_tk_button_state;

typedef struct wui_tk_button {
    wui_tk_widget widget;
    wui_tk_button_state state;
} wui_tk_button;

WUI_TK_EXPORT void wui_tk_button_init(wui_tk_button *button);

/* Creates a button with copied text and appends it to parent.
 * Pass NULL for a detached widget. Returns NULL on allocation failure or when parent rejects it. */
WUI_TK_EXPORT wui_tk_button *wui_tk_button_new(wui_tk_widget *parent, const char *text);
/* Sets the click callback and its borrowed userdata in the widget's action handler.
 * Pass NULL fn to clear the handler. The callback runs synchronously on the UI thread. */
WUI_TK_EXPORT void wui_tk_button_on_click(wui_tk_button *button, wui_tk_button_click_fn fn, void *userdata);
WUI_TK_EXPORT bool wui_tk_button_set_text(wui_tk_button *button, const char *text);
WUI_TK_EXPORT const char *wui_tk_button_text(const wui_tk_button *button);
WUI_TK_EXPORT void wui_tk_button_set_action_id(wui_tk_button *button, int32_t id);
WUI_TK_EXPORT void wui_tk_button_set_disabled(wui_tk_button *button, bool disabled);
WUI_TK_EXPORT bool wui_tk_button_is_disabled(const wui_tk_button *button);
WUI_TK_EXPORT bool wui_tk_button_is_pressed(const wui_tk_button *button);

static inline wui_tk_widget *wui_tk_button_widget(wui_tk_button *button) {
    if (button && !button->widget.ops) {
        wui_tk_button_init(button);
    }
    return button ? &button->widget : NULL;
}

/* ---------------------------------------------------------------------------
 * Label
 * --------------------------------------------------------------------------- */

#define WUI_TK_LABEL_TEXT_CAP 256

typedef struct wui_tk_label_line {
    size_t start;
    size_t len;
    int32_t cells;
    bool ellipsis;
} wui_tk_label_line;

typedef struct wui_tk_label_lines {
    wui_tk_label_line *items;
    size_t count;
    size_t capacity;
    unsigned text_gen;
    int32_t width;
    int32_t advance;
    int32_t cell_h;
    uint8_t wrap;
    uint8_t reserved[3];
} wui_tk_label_lines;

typedef struct wui_tk_label_state {
    char *text;
    char *link;
    size_t len;
    wui_tk_text_select select;
    wui_tk_label_lines lines;
    int32_t action_id;
    unsigned text_gen;
    uint8_t wrap;
    uint8_t align;
    bool selectable;
    bool disabled;
} wui_tk_label_state;

typedef struct wui_tk_label {
    wui_tk_widget widget;
    wui_tk_label_state state;
} wui_tk_label;

WUI_TK_EXPORT void wui_tk_label_init(wui_tk_label *label);
/* Creates a label with copied text and appends it to parent. Pass NULL for a detached label.
 * Returns NULL on allocation failure or when parent rejects the child. */
WUI_TK_EXPORT wui_tk_label *wui_tk_label_new(wui_tk_widget *parent, const char *text);
WUI_TK_EXPORT bool wui_tk_label_set_text(wui_tk_label *label, const char *text);
/* Formats and copies text into label. Returns false when formatting or allocation fails. */
WUI_TK_EXPORT bool wui_tk_label_set_textf(wui_tk_label *label, const char *format, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
WUI_TK_EXPORT const char *wui_tk_label_text(const wui_tk_label *label);
WUI_TK_EXPORT void wui_tk_label_set_wrap(wui_tk_label *label, wui_tk_label_wrap wrap);
WUI_TK_EXPORT void wui_tk_label_set_align(wui_tk_label *label, wui_tk_label_align align);
WUI_TK_EXPORT void wui_tk_label_set_selectable(wui_tk_label *label, bool selectable);
WUI_TK_EXPORT bool wui_tk_label_selection(const wui_tk_label *label, size_t *start, size_t *end);
WUI_TK_EXPORT void wui_tk_label_select_all(wui_tk_label *label);
WUI_TK_EXPORT void wui_tk_label_clear_selection(wui_tk_label *label);
WUI_TK_EXPORT bool wui_tk_label_copy_selection(wui_tk_label *label);
WUI_TK_EXPORT bool wui_tk_label_set_link(wui_tk_label *label, const char *target);
WUI_TK_EXPORT const char *wui_tk_label_link(const wui_tk_label *label);
WUI_TK_EXPORT void wui_tk_label_set_action_id(wui_tk_label *label, int32_t id);
WUI_TK_EXPORT void wui_tk_label_set_disabled(wui_tk_label *label, bool disabled);

static inline wui_tk_widget *wui_tk_label_widget(wui_tk_label *label) {
    if (label && !label->widget.ops) {
        wui_tk_label_init(label);
    }
    return label ? &label->widget : NULL;
}

/* ---------------------------------------------------------------------------
 * Text Input
 * --------------------------------------------------------------------------- */

#define WUI_TK_INPUT_BLINK_MS 500u

struct wui_tk_input_history;


/* Callback invoked when the input widget emits a text change. */
typedef void (*wui_tk_input_change_fn)(struct wui_tk_input *in, void *userdata);

typedef struct wui_tk_input_state {
    wui_tk_input_change_fn on_change;
    void *change_userdata;
    char *buf;
    char *placeholder;
    char *kill;
    char *preedit;
    size_t capacity;
    struct wui_tk_input_history *undo;
    struct wui_tk_input_history *redo;
    wui_tk_text_select select;
    uint64_t blink_at;
    uint64_t ime_revision;
    size_t len;
    size_t preedit_len;
    int32_t preedit_begin;
    int32_t preedit_end;
    int32_t scroll_cells;
    int32_t undo_count;
    int32_t edit_group;
    size_t edit_caret;
    int32_t action_id;
    bool blink_on;
} wui_tk_input_state;

typedef struct wui_tk_input {
    wui_tk_widget widget;
    wui_tk_input_state state;
} wui_tk_input;

WUI_TK_EXPORT void wui_tk_input_init(wui_tk_input *in);

/* Creates a text input with copied text and appends it to parent.
 * Pass NULL for a detached widget. Returns NULL on allocation failure or when parent rejects it. */
WUI_TK_EXPORT wui_tk_input *wui_tk_input_new(wui_tk_widget *parent, const char *text);
/* Sets the change callback and its borrowed userdata in the widget's action handler.
 * Pass NULL fn to clear the handler. The callback runs synchronously on the UI thread. */
WUI_TK_EXPORT void wui_tk_input_on_change(wui_tk_input *in, wui_tk_input_change_fn fn, void *userdata);
WUI_TK_EXPORT const char *wui_tk_input_text(const wui_tk_input *in);
WUI_TK_EXPORT size_t wui_tk_input_caret(const wui_tk_input *in);
WUI_TK_EXPORT bool wui_tk_input_selection(const wui_tk_input *in, size_t *start, size_t *end);
WUI_TK_EXPORT bool wui_tk_input_set_text(wui_tk_input *in, const char *utf8);
WUI_TK_EXPORT bool wui_tk_input_set_placeholder(wui_tk_input *in, const char *utf8);
WUI_TK_EXPORT void wui_tk_input_set_action_id(wui_tk_input *in, int32_t id);
WUI_TK_EXPORT void wui_tk_input_select_all(wui_tk_input *in);
WUI_TK_EXPORT void wui_tk_input_clear(wui_tk_input *in);
WUI_TK_EXPORT bool wui_tk_input_insert_text(wui_tk_input *in, const char *utf8);
WUI_TK_EXPORT bool wui_tk_input_command(wui_tk_input *in, wui_tk_edit_command command);
WUI_TK_EXPORT bool wui_tk_input_can_command(const wui_tk_input *in, wui_tk_edit_command command);
WUI_TK_EXPORT int32_t wui_tk_input_text_inset(const wui_tk_input *in);
WUI_TK_EXPORT wui_tk_input *wui_tk_input_of(wui_tk_widget *widget);

static inline wui_tk_widget *wui_tk_input_widget(wui_tk_input *in) {
    if (in && !in->widget.ops) {
        wui_tk_input_init(in);
    }
    return in ? &in->widget : NULL;
}

/* ---------------------------------------------------------------------------
 * Scrollview
 * --------------------------------------------------------------------------- */

typedef struct wui_tk_scroll_metrics {
    int32_t history_lines;
    int32_t visible_lines;
    int32_t view_offset;
} wui_tk_scroll_metrics;

typedef struct wui_tk_scrollview_state {
    uint64_t hide_at;
    wui_tk_scroll_metrics metrics;
    float scroll_remainder;
    int32_t scroll_y;
    int32_t scroll_step;
    int32_t grab_y;
    int32_t bar_state;
    bool has_metrics;
    bool bar_off;
    bool fixed_bar;
    bool shown;
} wui_tk_scrollview_state;

typedef struct wui_tk_scrollview {
    wui_tk_widget widget;
    wui_tk_widget bar;
    wui_tk_scrollview_state state;
} wui_tk_scrollview;

WUI_TK_EXPORT void wui_tk_scrollview_init(wui_tk_scrollview *sv);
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

static inline wui_tk_widget *wui_tk_scrollview_widget(wui_tk_scrollview *sv) {
    if (sv && !sv->widget.ops) {
        wui_tk_scrollview_init(sv);
    }
    return sv ? &sv->widget : NULL;
}

/* ---------------------------------------------------------------------------
 * List
 * --------------------------------------------------------------------------- */

#define WUI_TK_LIST_ITEM_DISABLED  (1u << 0)
#define WUI_TK_LIST_ITEM_CHECKED   (1u << 1)
#define WUI_TK_LIST_ITEM_SEPARATOR (1u << 2)
#define WUI_TK_LIST_ITEM_SUBMENU   (1u << 3)

typedef struct wui_tk_list_metrics {
    wui_tk_css_scale_ctx scale;
    wui_tk_insets2i item_pad;
    wui_tk_insets2i sep_margin;
    wui_tk_insets2i shadow;
    int32_t cell_w;
    int32_t cell_h;
    int32_t min_h;
    int32_t gap;
    int32_t sep_thickness;
    int32_t edge_pad;
    bool valid;
} wui_tk_list_metrics;

struct wui_tk_list;

typedef struct wui_tk_list_row {
    wui_tk_widget widget;
    struct wui_tk_list *list;
    int32_t index;
} wui_tk_list_row;

typedef struct wui_tk_list_state {
    wui_tk_list_item *items;
    wui_tk_list_row *rows;
    int32_t n;
    int32_t hovered;
    int32_t selected;
    wui_tk_drop_indicator drop;
    int32_t drop_slot;
    int32_t drop_into;
    char style_class[64];
    wui_tk_list_metrics metrics;
    bool pressed;
    bool pinned;
    bool stop_at_edges;
    bool allow_focus;
} wui_tk_list_state;

typedef struct wui_tk_list {
    wui_tk_widget widget;
    wui_tk_list_state state;
} wui_tk_list;

WUI_TK_EXPORT void wui_tk_list_init(wui_tk_list *l);
WUI_TK_EXPORT void wui_tk_list_set_focusable(wui_tk_list *l, bool focusable);
WUI_TK_EXPORT bool wui_tk_list_set_items(wui_tk_list *l, const wui_tk_list_item *items, int32_t n);
WUI_TK_EXPORT void wui_tk_list_set_style_class(wui_tk_list *l, const char *class_name);
WUI_TK_EXPORT void wui_tk_list_set_wrap_navigation(wui_tk_list *l, bool wrap);
WUI_TK_EXPORT void wui_tk_list_pin_metrics(wui_tk_list *l, const wui_tk_list *like);
WUI_TK_EXPORT bool wui_tk_list_has_items(const wui_tk_list *l, const wui_tk_list_item *items, int32_t n);
WUI_TK_EXPORT int32_t wui_tk_list_count(const wui_tk_list *l);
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

static inline wui_tk_widget *wui_tk_list_widget(wui_tk_list *l) {
    return l ? &l->widget : NULL;
}

/* ---------------------------------------------------------------------------
 * Dropdown
 * --------------------------------------------------------------------------- */

typedef struct wui_tk_dropdown_item_owned {
    char *label;
    char *value;
} wui_tk_dropdown_item_owned;

typedef struct wui_tk_dropdown_state {
    wui_tk_dropdown_item_owned *items;
    size_t count;
    int32_t selected;
    int32_t action_id;
    bool open;
} wui_tk_dropdown_state;

typedef struct wui_tk_dropdown {
    wui_tk_widget widget;
    wui_tk_button button;
    wui_tk_widget layer;
    wui_tk_box panel;
    wui_tk_input search;
    wui_tk_scrollview scroll;
    wui_tk_list list;
    wui_tk_label empty;
    wui_tk_dropdown_state state;
} wui_tk_dropdown;

WUI_TK_EXPORT void wui_tk_dropdown_init(wui_tk_dropdown *dropdown);
WUI_TK_EXPORT bool wui_tk_dropdown_set_items(
    wui_tk_dropdown *dropdown,
    const wui_tk_dropdown_item *items,
    size_t count);
WUI_TK_EXPORT bool wui_tk_dropdown_set_value(wui_tk_dropdown *dropdown, const char *value);
WUI_TK_EXPORT void wui_tk_dropdown_set_action_id(wui_tk_dropdown *dropdown, int32_t id);
WUI_TK_EXPORT const char *wui_tk_dropdown_value(const wui_tk_dropdown *dropdown);
WUI_TK_EXPORT bool wui_tk_dropdown_open(wui_tk_dropdown *dropdown);
WUI_TK_EXPORT void wui_tk_dropdown_close(wui_tk_dropdown *dropdown);
WUI_TK_EXPORT bool wui_tk_dropdown_is_open(const wui_tk_dropdown *dropdown);

static inline wui_tk_widget *wui_tk_dropdown_widget(wui_tk_dropdown *dropdown) {
    if (dropdown && !dropdown->widget.ops) {
        wui_tk_dropdown_init(dropdown);
    }
    return dropdown ? &dropdown->widget : NULL;
}

/* ---------------------------------------------------------------------------
 * Menu & Menu Layer
 * --------------------------------------------------------------------------- */

#define WUI_TK_MENU_MAX_LEVELS 8

struct wui_tk_menu;

typedef struct wui_tk_menu_level {
    wui_tk_widget widget;
    wui_tk_list list;
    struct wui_tk_menu *menu;
    int32_t depth;
    int32_t parent_item;
} wui_tk_menu_level;

typedef struct wui_tk_menu_state {
    wui_tk_action_handler actions;
    wui_tk_menu_submenu_provider_fn submenu;
    void *submenu_userdata;
    uint64_t hover_deadline;
    uint64_t aim_deadline;
    uint64_t now_ms;
    wui_tk_vec2i last_pointer;
    uint32_t hover_delay_ms;
    uint32_t generation;
    int32_t n_levels;
    int32_t pending_level;
    int32_t pending_item;
    int32_t aim_level;
    int32_t highlight;
    bool open;
    bool highlight_known;
} wui_tk_menu_state;

typedef struct wui_tk_menu {
    wui_tk_menu_level levels[WUI_TK_MENU_MAX_LEVELS];
    wui_tk_menu_state state;
} wui_tk_menu;

typedef struct wui_tk_menu_layer_state {
    wui_tk_menu *menu;
    wui_tk_vec2i origin;
    int32_t first_level;
    uint32_t shown;
    bool stale;
} wui_tk_menu_layer_state;

typedef struct wui_tk_menu_layer {
    wui_tk_widget widget;
    wui_tk_menu_layer_state state;
} wui_tk_menu_layer;

typedef struct wui_tk_menu_desc {
    const wui_tk_menu_item *items;
    wui_tk_action_fn on_action;
    wui_tk_menu_submenu_provider_fn on_submenu;
    void *userdata;
    wui_tk_vec2i pos;
    int32_t count;
    uint32_t hover_delay_ms;
} wui_tk_menu_desc;

WUI_TK_EXPORT bool wui_tk_menu_show(
    wui_tk_menu *menu,
    wui_tk_menu_layer *layer,
    const wui_tk_menu_desc *desc);
WUI_TK_EXPORT void wui_tk_menu_init(wui_tk_menu *m);
WUI_TK_EXPORT void wui_tk_menu_destroy(wui_tk_menu *m);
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

WUI_TK_EXPORT void wui_tk_menu_layer_init(wui_tk_menu_layer *layer, wui_tk_menu *menu);
WUI_TK_EXPORT void wui_tk_menu_layer_set_origin(wui_tk_menu_layer *layer, wui_tk_vec2i origin);
WUI_TK_EXPORT void wui_tk_menu_layer_set_first_level(wui_tk_menu_layer *layer, int32_t first);

static inline wui_tk_widget *wui_tk_menu_layer_widget(wui_tk_menu_layer *layer) {
    return layer ? &layer->widget : NULL;
}

/* ---------------------------------------------------------------------------
 * Command Palette
 * --------------------------------------------------------------------------- */

#define WUI_TK_PALETTE_MAX_ROWS 12

typedef struct wui_tk_palette_cmd {
    const char *label;
    const char *shortcut;
    int32_t action;
} wui_tk_palette_cmd;

typedef struct wui_tk_cmd_palette_state {
    wui_tk_palette_cmd *cmds;
    int32_t n_cmds;
    int32_t max_rows;
    bool stale;
} wui_tk_cmd_palette_state;

typedef struct wui_tk_cmd_palette {
    wui_tk_widget widget;
    wui_tk_input input;
    wui_tk_list list;
    wui_tk_label empty;
    wui_tk_cmd_palette_state state;
} wui_tk_cmd_palette;

WUI_TK_EXPORT void wui_tk_cmd_palette_init(wui_tk_cmd_palette *p);
WUI_TK_EXPORT bool wui_tk_cmd_palette_open(
    wui_tk_cmd_palette *p,
    const wui_tk_palette_cmd *cmds,
    int32_t n);
WUI_TK_EXPORT void wui_tk_cmd_palette_close(wui_tk_cmd_palette *p);
WUI_TK_EXPORT bool wui_tk_cmd_palette_is_open(const wui_tk_cmd_palette *p);
WUI_TK_EXPORT const char *wui_tk_cmd_palette_query(const wui_tk_cmd_palette *p);

static inline wui_tk_widget *wui_tk_cmd_palette_widget(wui_tk_cmd_palette *p) {
    return p ? &p->widget : NULL;
}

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

typedef struct wui_tk_toggle_state {
    wui_tk_checkbox_toggle_fn on_toggle;
    void *toggle_userdata;
    char *label;
    int32_t action_id;
    unsigned flags;
    uint8_t kind;
    bool checked;
    bool disabled;
    bool focused;
} wui_tk_toggle_state;

typedef struct wui_tk_toggle {
    wui_tk_widget widget;
    wui_tk_toggle_state state;
} wui_tk_toggle;

WUI_TK_EXPORT void wui_tk_checkbox_init(wui_tk_toggle *toggle);

/* Creates a checkbox with a copied label and appends it to parent.
 * Pass NULL for a detached widget. Returns NULL on allocation failure or when parent rejects it. */
WUI_TK_EXPORT wui_tk_toggle *wui_tk_checkbox_new(wui_tk_widget *parent, const char *label, bool checked);
/* Sets the toggle callback and its borrowed userdata in the widget's action handler.
 * Pass NULL fn to clear the handler. The callback runs synchronously on the UI thread. */
WUI_TK_EXPORT void wui_tk_checkbox_on_toggle(wui_tk_toggle *toggle, wui_tk_checkbox_toggle_fn fn, void *userdata);
WUI_TK_EXPORT void wui_tk_radio_init(wui_tk_toggle *toggle);
WUI_TK_EXPORT void wui_tk_switch_init(wui_tk_toggle *toggle);
WUI_TK_EXPORT void wui_tk_toggle_init(wui_tk_toggle *toggle, wui_tk_toggle_kind kind);
WUI_TK_EXPORT wui_tk_toggle_kind wui_tk_toggle_kind_of(const wui_tk_toggle *toggle);
WUI_TK_EXPORT bool wui_tk_toggle_set_label(wui_tk_toggle *toggle, const char *label);
WUI_TK_EXPORT const char *wui_tk_toggle_label(const wui_tk_toggle *toggle);
WUI_TK_EXPORT void wui_tk_toggle_set_checked(wui_tk_toggle *toggle, bool checked);
WUI_TK_EXPORT bool wui_tk_toggle_is_checked(const wui_tk_toggle *toggle);
WUI_TK_EXPORT void wui_tk_toggle_set_disabled(wui_tk_toggle *toggle, bool disabled);
WUI_TK_EXPORT bool wui_tk_toggle_is_disabled(const wui_tk_toggle *toggle);
WUI_TK_EXPORT void wui_tk_toggle_set_action_id(wui_tk_toggle *toggle, int32_t id);

static inline wui_tk_widget *wui_tk_toggle_widget(wui_tk_toggle *toggle) {
    if (toggle && !toggle->widget.ops) {
        wui_tk_toggle_init(toggle, WUI_TK_TOGGLE_CHECKBOX);
    }
    return toggle ? &toggle->widget : NULL;
}

/* ---------------------------------------------------------------------------
 * Slider, Progress, Spinner, Icon
 * --------------------------------------------------------------------------- */

typedef struct wui_tk_slider_state {
    float min;
    float max;
    float value;
    float step;
    int32_t action_id;
    unsigned flags;
    bool disabled;
    bool focused;
} wui_tk_slider_state;

typedef struct wui_tk_slider {
    wui_tk_widget widget;
    wui_tk_slider_state state;
} wui_tk_slider;

WUI_TK_EXPORT void wui_tk_slider_init(wui_tk_slider *slider);
WUI_TK_EXPORT void wui_tk_slider_set_range(wui_tk_slider *slider, float min, float max);
WUI_TK_EXPORT void wui_tk_slider_set_step(wui_tk_slider *slider, float step);
WUI_TK_EXPORT void wui_tk_slider_set_value(wui_tk_slider *slider, float value);
WUI_TK_EXPORT float wui_tk_slider_value(const wui_tk_slider *slider);
WUI_TK_EXPORT float wui_tk_slider_min(const wui_tk_slider *slider);
WUI_TK_EXPORT float wui_tk_slider_max(const wui_tk_slider *slider);
WUI_TK_EXPORT void wui_tk_slider_set_disabled(wui_tk_slider *slider, bool disabled);
WUI_TK_EXPORT bool wui_tk_slider_is_disabled(const wui_tk_slider *slider);
WUI_TK_EXPORT void wui_tk_slider_set_action_id(wui_tk_slider *slider, int32_t id);

static inline wui_tk_widget *wui_tk_slider_widget(wui_tk_slider *slider) {
    if (slider && !slider->widget.ops) {
        wui_tk_slider_init(slider);
    }
    return slider ? &slider->widget : NULL;
}

typedef struct wui_tk_progress_state {
    float value;
    uint64_t next_tick;
    int32_t phase;
    bool indeterminate;
} wui_tk_progress_state;

typedef struct wui_tk_progress {
    wui_tk_widget widget;
    wui_tk_progress_state state;
} wui_tk_progress;

WUI_TK_EXPORT void wui_tk_progress_init(wui_tk_progress *progress);
WUI_TK_EXPORT void wui_tk_progress_set_value(wui_tk_progress *progress, float value);
WUI_TK_EXPORT float wui_tk_progress_value(const wui_tk_progress *progress);
WUI_TK_EXPORT void wui_tk_progress_set_indeterminate(wui_tk_progress *progress, bool indeterminate);
WUI_TK_EXPORT bool wui_tk_progress_is_indeterminate(const wui_tk_progress *progress);

static inline wui_tk_widget *wui_tk_progress_widget(wui_tk_progress *progress) {
    if (progress && !progress->widget.ops) {
        wui_tk_progress_init(progress);
    }
    return progress ? &progress->widget : NULL;
}

typedef struct wui_tk_spinner_state {
    uint64_t next_tick;
    int32_t phase;
    int32_t cell_span;
    bool running;
} wui_tk_spinner_state;

typedef struct wui_tk_spinner {
    wui_tk_widget widget;
    wui_tk_spinner_state state;
} wui_tk_spinner;

WUI_TK_EXPORT void wui_tk_spinner_init(wui_tk_spinner *spinner);
WUI_TK_EXPORT void wui_tk_spinner_set_cell_span(wui_tk_spinner *spinner, int32_t cells);
WUI_TK_EXPORT int32_t wui_tk_spinner_cell_span(const wui_tk_spinner *spinner);
WUI_TK_EXPORT void wui_tk_spinner_set_running(wui_tk_spinner *spinner, bool running);
WUI_TK_EXPORT bool wui_tk_spinner_is_running(const wui_tk_spinner *spinner);

static inline wui_tk_widget *wui_tk_spinner_widget(wui_tk_spinner *spinner) {
    if (spinner && !spinner->widget.ops) {
        wui_tk_spinner_init(spinner);
    }
    return spinner ? &spinner->widget : NULL;
}

typedef struct wui_tk_icon_state {
    wui_tk_image_ref image;
    char *label;
    int32_t action_id;
    bool pressed;
} wui_tk_icon_state;

typedef struct wui_tk_icon {
    wui_tk_widget widget;
    wui_tk_icon_state state;
} wui_tk_icon;

WUI_TK_EXPORT void wui_tk_icon_init(wui_tk_icon *icon);
WUI_TK_EXPORT void wui_tk_icon_set_image(wui_tk_icon *icon, const wui_tk_image_ref *image);
WUI_TK_EXPORT bool wui_tk_icon_has_image(const wui_tk_icon *icon);
WUI_TK_EXPORT bool wui_tk_icon_set_label(wui_tk_icon *icon, const char *label);
WUI_TK_EXPORT const char *wui_tk_icon_label(const wui_tk_icon *icon);
WUI_TK_EXPORT void wui_tk_icon_set_action_id(wui_tk_icon *icon, int32_t id);

static inline wui_tk_widget *wui_tk_icon_widget(wui_tk_icon *icon) {
    if (icon && !icon->widget.ops) {
        wui_tk_icon_init(icon);
    }
    return icon ? &icon->widget : NULL;
}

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

typedef struct wui_tk_tab_preview_state {
    wui_tk_tab_preview_source source;
    char *title;
    wui_tk_image_ref image;
    wui_tk_rect2i anchor;
    wui_tk_rect2i budget_box;
    wui_tk_vec2i follow_pos;
    uint64_t show_at;
    uint64_t refresh_at;
    int32_t index;
    int32_t pending;
    int32_t budget_w;
    int32_t budget_h;
    bool dragging;
    bool shown;
    bool suppressed;
    bool hidden_for_size;
    bool managed_anchor;
} wui_tk_tab_preview_state;

typedef struct wui_tk_tab_preview {
    wui_tk_widget widget;
    wui_tk_tab_preview_state state;
} wui_tk_tab_preview;

WUI_TK_EXPORT void wui_tk_tab_preview_init(wui_tk_tab_preview *p);
WUI_TK_EXPORT void wui_tk_tab_preview_set_managed_anchor(wui_tk_tab_preview *p, bool managed);
WUI_TK_EXPORT bool wui_tk_tab_preview_sync_anchor(wui_tk_tab_preview *p, int32_t index, wui_tk_rect2i anchor);
WUI_TK_EXPORT void wui_tk_tab_preview_set_source(wui_tk_tab_preview *p, const wui_tk_tab_preview_source *source);
WUI_TK_EXPORT void wui_tk_tab_preview_hover(wui_tk_tab_preview *p, int32_t index, wui_tk_rect2i anchor);
WUI_TK_EXPORT void wui_tk_tab_preview_suppress(wui_tk_tab_preview *p);
WUI_TK_EXPORT void wui_tk_tab_preview_follow(wui_tk_tab_preview *p, int32_t index, wui_tk_vec2i at);
WUI_TK_EXPORT void wui_tk_tab_preview_hide(wui_tk_tab_preview *p);
WUI_TK_EXPORT bool wui_tk_tab_preview_is_visible(const wui_tk_tab_preview *p);
WUI_TK_EXPORT int32_t wui_tk_tab_preview_image_width(const wui_tk_tab_preview *p, bool dragging);

static inline wui_tk_widget *wui_tk_tab_preview_widget(wui_tk_tab_preview *p) {
    return p ? &p->widget : NULL;
}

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

typedef struct wui_tk_tab_state {
    uint64_t accessibility_id;
    wui_tk_hover_anim close_hover;
    wui_tk_hover_anim hover_bg;
    wui_tk_hover_anim open;
    wui_tk_hover_anim slide;
    wui_tk_ripple ripples[WUI_TK_TAB_RIPPLE_SLOTS];
    bool closing;
} wui_tk_tab_state;

typedef struct wui_tk_tab_label {
    const char *text;
    bool active;
    uint8_t pad[7];
} wui_tk_tab_label;

typedef struct wui_tk_tabbar_state {
    wui_tk_tab_state *tabs;
    wui_tk_tab_label *labels;
    uint64_t last_tick_ms;
    uint64_t new_accessibility_id;
    wui_tk_hover_anim reveal;
    wui_tk_hover_anim new_hover;
    const char *empty_title;
    const char *shortcut_prefix;
    wui_tk_vec2i drag_origin;
    wui_tk_vec2i drag_pos;
    wui_tk_vec2i size;
    wui_tk_drop_indicator drop;
    int32_t tab_cap;
    int32_t capacity;
    wui_tk_color bg_color;
    int32_t hover_tab;
    int32_t hover_close;
    int32_t keyboard_index;
    int32_t external_slot;
    int32_t drag_tab;
    int32_t drag_target_slot;
    int32_t drag_slot;
    int32_t drag_grab_x;
    int32_t pressed_tab;
    int32_t pressed_close;
    int32_t n_tabs;
    int32_t labels_cap;
    uint8_t drag_state;
    bool hover_new;
    bool pressed_new;
    bool external_drag;
} wui_tk_tabbar_state;

typedef struct wui_tk_tabbar {
    wui_tk_widget widget;
    wui_tk_tabbar_state state;
} wui_tk_tabbar;

WUI_TK_EXPORT void wui_tk_tabbar_init(wui_tk_tabbar *tb);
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

static inline wui_tk_widget *wui_tk_tabbar_widget(wui_tk_tabbar *tb) {
    return tb ? &tb->widget : NULL;
}

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_WIDGETS_H */
