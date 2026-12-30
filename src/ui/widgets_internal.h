/* Built-in widget storage shared by the retained UI implementation. */

#ifndef WUI_TK_UI_WIDGETS_INTERNAL_H
#define WUI_TK_UI_WIDGETS_INTERNAL_H

#include "wui_tk/widgets.h"

#define WUI_TK_PALETTE_MAX_ROWS 12
#define WUI_TK_TABBAR_ANIM_DURATION_MS 150
#define WUI_TK_TABBAR_SLIDE_ANIM_MS    250
#define WUI_TK_TABBAR_FADE_DP          32
/* Ripples from successive presses overlap: one slot per in-flight press. */
#define WUI_TK_TAB_RIPPLE_SLOTS 4

struct wui_tk_box {
    wui_tk_widget widget;
    uint8_t direction;
};

typedef struct wui_tk_button_state {
    wui_tk_button_click_fn on_click;
    void *click_userdata;
    char *text;
    unsigned flags;
    int32_t action_id;
    /* Icon (wui_tk_svg_icon_id) drawn centered instead of the text, or WUI_TK_SVG_NONE. */
    wui_tk_svg_icon_id icon;
    /* Icon (wui_tk_svg_icon_id) after the text, or 0 for none. */
    uint8_t trailing_icon;
    /* True while the button owns the tooltip it copied from its text. */
    bool auto_tooltip;
} wui_tk_button_state;

struct wui_tk_button {
    wui_tk_widget widget;
    wui_tk_button_state state;
};

typedef struct wui_tk_label_line {
    /* Labels accept at most INT_MAX bytes. */
    unsigned start;
    unsigned len;
    /* Advance width of the line text in physical pixels. */
    int32_t width;
    /* Width of this span shaped on its own, or -1 before its first paint. */
    int32_t paint_width;
    /* Width of the trailing ellipsis in physical pixels, or 0 for a line without one. */
    int32_t ellipsis;
} wui_tk_label_line;

typedef struct wui_tk_label_lines {
    wui_tk_label_line *items;
    size_t count;
    size_t capacity;
    uint64_t font_key;
    unsigned text_gen;
    int32_t width;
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
    bool link_hovered;
} wui_tk_label_state;

struct wui_tk_label {
    wui_tk_widget widget;
    wui_tk_label_state state;
};

typedef struct wui_tk_input_state {
    wui_tk_input_change_fn on_change;
    void *change_userdata;
    wui_tk_input_submit_fn on_submit;
    void *submit_userdata;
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
    /* Horizontal text scroll offset in physical pixels. */
    int32_t scroll_x;
    int32_t undo_count;
    int32_t edit_group;
    size_t edit_caret;
    int32_t action_id;
    bool blink_on;
    uint8_t commit_state;
} wui_tk_input_state;

struct wui_tk_input {
    wui_tk_widget widget;
    wui_tk_input_state state;
};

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

struct wui_tk_scrollview {
    wui_tk_widget widget;
    wui_tk_widget bar;
    wui_tk_scrollview_state state;
};

typedef struct wui_tk_list_metrics {
    wui_tk_css_scale_ctx scale;
    wui_tk_insets2i item_pad;
    wui_tk_insets2i sep_margin;
    wui_tk_insets2i shadow;
    /* Key of the row text font (wui_tk_ui_font.key) that line_h belongs to. */
    uint64_t font_key;
    int32_t cell_w;
    /* Line box height of row text in physical pixels. */
    int32_t line_h;
    int32_t min_h;
    int32_t gap;
    int32_t sep_thickness;
    int32_t edge_pad;
    bool valid;
} wui_tk_list_metrics;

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
    wui_tk_list_metrics metrics;
    bool pressed;
    bool pinned;
    bool stop_at_edges;
    bool allow_focus;
} wui_tk_list_state;

struct wui_tk_list {
    wui_tk_widget widget;
    wui_tk_list_state state;
};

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
    bool pending_reveal;
} wui_tk_dropdown_state;

struct wui_tk_dropdown {
    wui_tk_widget widget;
    wui_tk_button button;
    wui_tk_widget layer;
    wui_tk_box panel;
    wui_tk_input search;
    wui_tk_scrollview scroll;
    wui_tk_list list;
    wui_tk_label empty;
    wui_tk_dropdown_state state;
};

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
    wui_tk_menu_escape_fn on_escape;
    void *escape_userdata;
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

struct wui_tk_menu {
    wui_tk_menu_level levels[WUI_TK_MENU_MAX_LEVELS];
    wui_tk_menu_state state;
};

typedef struct wui_tk_menu_layer_state {
    wui_tk_menu *menu;
    wui_tk_vec2i origin;
    int32_t first_level;
    uint32_t shown;
    bool stale;
    bool owns_menu;
} wui_tk_menu_layer_state;

struct wui_tk_menu_layer {
    wui_tk_widget widget;
    wui_tk_menu_layer_state state;
};

typedef struct wui_tk_cmd_palette_state {
    wui_tk_palette_cmd *cmds;
    int32_t n_cmds;
    int32_t max_rows;
    uint32_t open_gen;
    bool stale;
} wui_tk_cmd_palette_state;

struct wui_tk_cmd_palette {
    wui_tk_widget widget;
    wui_tk_input input;
    wui_tk_list list;
    wui_tk_label empty;
    wui_tk_cmd_palette_state state;
};

typedef struct wui_tk_toggle_state {
    wui_tk_checkbox_toggle_fn on_toggle;
    void *toggle_userdata;
    char *label;
    int32_t action_id;
    unsigned flags;
    uint8_t kind;
    bool checked;
    bool focused;
} wui_tk_toggle_state;

struct wui_tk_toggle {
    wui_tk_widget widget;
    wui_tk_toggle_state state;
};

typedef struct wui_tk_slider_state {
    float min;
    float max;
    float value;
    float step;
    int32_t action_id;
    unsigned flags;
    bool focused;
} wui_tk_slider_state;

struct wui_tk_slider {
    wui_tk_widget widget;
    wui_tk_slider_state state;
};

typedef struct wui_tk_progress_state {
    float value;
    uint64_t next_tick;
    int32_t phase;
    bool indeterminate;
} wui_tk_progress_state;

struct wui_tk_progress {
    wui_tk_widget widget;
    wui_tk_progress_state state;
};

typedef struct wui_tk_spinner_state {
    uint64_t next_tick;
    int32_t phase;
    int32_t cell_span;
    bool running;
} wui_tk_spinner_state;

struct wui_tk_spinner {
    wui_tk_widget widget;
    wui_tk_spinner_state state;
};

typedef struct wui_tk_icon_state {
    wui_tk_vec2i intrinsic_size;
    wui_tk_image_ref image;
    wui_tk_icon_image_source_fn image_source;
    void *image_userdata;
    char *label;
    int32_t action_id;
    bool pressed;
} wui_tk_icon_state;

struct wui_tk_icon {
    wui_tk_widget widget;
    wui_tk_icon_state state;
};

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

struct wui_tk_tab_preview {
    wui_tk_widget widget;
    wui_tk_tab_preview_state state;
};

typedef struct wui_tk_tab_state {
    uint64_t accessibility_id;
    wui_tk_hover_anim close_hover;
    wui_tk_hover_anim hover_bg;
    wui_tk_hover_anim open;
    wui_tk_hover_anim slide;
    wui_tk_ripple ripples[WUI_TK_TAB_RIPPLE_SLOTS];
    bool closing;
} wui_tk_tab_state;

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

struct wui_tk_tabbar {
    wui_tk_widget widget;
    wui_tk_tabbar_state state;
};

bool wui_tk_button_is_pressed(const wui_tk_button *button);
void wui_tk_label_select_all(wui_tk_label *label);
void wui_tk_label_clear_selection(wui_tk_label *label);
bool wui_tk_label_copy_selection(wui_tk_label *label);
bool wui_tk_label_selection(const wui_tk_label *label, size_t *start, size_t *end);
wui_tk_status wui_tk_label_set_link(wui_tk_label *label, const char *target);
const char *wui_tk_label_link(const wui_tk_label *label);
int32_t wui_tk_input_text_inset(const wui_tk_input *in);
void wui_tk_input_clear(wui_tk_input *in);
bool wui_tk_input_insert_text(wui_tk_input *in, const char *utf8);
void wui_tk_list_select_edge(wui_tk_list *l, int32_t dir);
int32_t wui_tk_list_step(wui_tk_list *l, int32_t dir);
wui_tk_status wui_tk_list_splice(
    wui_tk_list *list, int32_t index, int32_t remove_count,
    const wui_tk_list_item *items, int32_t add_count);
void wui_tk_list_pin_metrics(wui_tk_list *l, const wui_tk_list *like);
bool wui_tk_list_has_items(const wui_tk_list *l, const wui_tk_list_item *items, int32_t n);
wui_tk_insets2i wui_tk_list_shadow(const wui_tk_list *l);
const wui_tk_drop_indicator *wui_tk_list_drop_indicator(const wui_tk_list *l);
int32_t wui_tk_list_drop_into(const wui_tk_list *l);
int32_t wui_tk_list_drop_slot(const wui_tk_list *l);
wui_tk_status wui_tk_dropdown_splice(
    wui_tk_dropdown *dropdown, size_t index, size_t remove_count,
    const wui_tk_dropdown_item *items, size_t add_count);
bool wui_tk_dropdown_open(wui_tk_dropdown *dropdown);
void wui_tk_dropdown_close(wui_tk_dropdown *dropdown);
bool wui_tk_dropdown_is_open(const wui_tk_dropdown *dropdown);
void wui_tk_menu_set_hover_delay(wui_tk_menu *m, uint32_t ms);
void wui_tk_menu_close_submenus(wui_tk_menu *m);
uint64_t wui_tk_menu_tick(wui_tk_menu *m, uint64_t now_ms);
wui_tk_toggle_kind wui_tk_toggle_kind_of(const wui_tk_toggle *toggle);
void wui_tk_spinner_set_cell_span(wui_tk_spinner *spinner, int32_t cells);
int32_t wui_tk_spinner_cell_span(const wui_tk_spinner *spinner);

void wui_tk_box_init(wui_tk_box *box);
void wui_tk_button_init(wui_tk_button *button);
void wui_tk_label_init(wui_tk_label *label);
void wui_tk_input_init(wui_tk_input *in);
void wui_tk_scrollview_init(wui_tk_scrollview *sv);
void wui_tk_list_init(wui_tk_list *l);
bool wui_tk_dropdown_init(wui_tk_dropdown *dropdown);
void wui_tk_menu_init(wui_tk_menu *m);
void wui_tk_menu_layer_init(wui_tk_menu_layer *layer, wui_tk_menu *menu);
bool wui_tk_cmd_palette_init(wui_tk_cmd_palette *p);
void wui_tk_checkbox_init(wui_tk_toggle *toggle);
void wui_tk_radio_init(wui_tk_toggle *toggle);
void wui_tk_switch_init(wui_tk_toggle *toggle);
void wui_tk_toggle_init(wui_tk_toggle *toggle, wui_tk_toggle_kind kind);
void wui_tk_slider_init(wui_tk_slider *slider);
void wui_tk_progress_init(wui_tk_progress *progress);
void wui_tk_spinner_init(wui_tk_spinner *spinner);
void wui_tk_icon_init(wui_tk_icon *icon);
void wui_tk_tab_preview_init(wui_tk_tab_preview *p);
void wui_tk_tabbar_init(wui_tk_tabbar *tb);
void wui_tk_menu_destroy(wui_tk_menu *menu);

#endif /* WUI_TK_UI_WIDGETS_INTERNAL_H */
