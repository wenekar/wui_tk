/* Internal retained widget, layout, style context, and surface structures for wui_tk. */

#ifndef WUI_TK_UI_INTERNAL_H
#define WUI_TK_UI_INTERNAL_H

#include "wui_tk/anim.h"
#include "wui_tk/css.h"
#include "wui_tk/palette.h"
#include "wui_tk/scene.h"
#include "wui_tk/view.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    WUI_TK_INV_MEASURE = 1u << 0,
    WUI_TK_INV_LAYOUT = 1u << 1
};

typedef struct wui_tk_widget_ops {
    const char *name;
    const char *default_tag;
    const char *default_class;
    wui_tk_vec2i (*measure)(struct wui_tk_widget *w, wui_tk_vec2i avail);
    void (*layout)(struct wui_tk_widget *w);
    void (*paint)(struct wui_tk_widget *w, wui_tk_scene *scene);
    bool (*event)(struct wui_tk_widget *w, const wui_tk_ui_event *ev);
    void (*destroy)(struct wui_tk_widget *w);
    bool focusable;
    bool clip_children;
} wui_tk_widget_ops;

typedef struct wui_tk_widget_style_anim {
    wui_tk_color_anim bg;
    wui_tk_color_anim border;
    wui_tk_color_anim text;
    wui_tk_scalar_anim opacity;
} wui_tk_widget_style_anim;

struct wui_tk_widget {
    const wui_tk_widget_ops *ops;
    uint32_t kind;
    int32_t action_id;

    struct wui_tk_widget *parent;
    struct wui_tk_widget *first_child;
    struct wui_tk_widget *last_child;
    struct wui_tk_widget *prev_sibling;
    struct wui_tk_widget *next_sibling;
    size_t child_count;

    struct wui_tk_surface *surface;

    wui_tk_rect2i bounds;
    wui_tk_rect2f layout_bounds;
    wui_tk_vec2i measured_size;

    char *class_name;
    char *id_name;
    char *tag_name;
    char *debug_key;

    wui_tk_css_style style;
    wui_tk_css_scale_ctx style_scale;
    uint64_t style_generation;
    uint32_t pseudo_flags;
    uint32_t invalidation;
    wui_tk_widget_style_anim anim;

    wui_tk_action_fn on_action;
    void *action_userdata;
    wui_tk_event_fn on_event;
    void *event_userdata;

    uint8_t style_valid;
    uint8_t hidden;
    uint8_t disabled;
    uint8_t checked;
    uint8_t primary;
    uint8_t focusable;
    uint8_t destroyed;
    uint8_t owns_storage;

    /* Per-widget payload fields (kept compact and explicit). */
    char *text;
    size_t text_len;
    size_t text_cap;
    char *placeholder;
    size_t cursor_byte;
    size_t sel_anchor_byte;
    float scroll_x;
    float scroll_y;
    int32_t scroll_step;
    uint8_t read_only;
    uint8_t label_align;
    uint8_t label_wrap;
    uint8_t dropdown_open;

    wui_tk_dropdown_item *dropdown_items;
    size_t dropdown_count;
    size_t dropdown_selected;

    /* WUI_TK_NODE_SLICE payload. */
    wui_tk_slice *external_slice;
    wui_tk_slice owned_slice;
    wui_tk_imm_ctx *slice_imm;
    wui_tk_slice_paint_fn slice_paint;
    wui_tk_slice_measure_fn slice_measure;
    void *slice_userdata;
    wui_tk_vec2f slice_natural_size;
    uint8_t slice_dirty;
    uint8_t box_direction; /* 0 row, 1 column, 2 stack */
    uint8_t reserved[6];
};

typedef struct wui_tk_style_context {
    const wui_tk_css_sheet *host_sheet;
    const wui_tk_css_sheet *overlay_sheet;
    wui_tk_css_sheet merged_sheet;
    uint64_t generation;
    wui_tk_css_scale_ctx scale;
    wui_tk_css_element *path;
    size_t path_cap;
    uint8_t merged_valid;
    uint8_t reserved[7];
} wui_tk_style_context;

struct wui_tk_surface {
    wui_tk_surface_host host;
    struct wui_tk_widget *root;
    struct wui_tk_widget *focused;
    struct wui_tk_widget *hovered;
    struct wui_tk_widget *captured;

    wui_tk_vec2i viewport;
    wui_tk_style_context style_ctx;
    wui_tk_palette palette;
    wui_tk_metrics metrics;
    wui_tk_font_system *fonts;

    uint64_t now_ms;
    uint8_t frame_requested;
    uint8_t animating;
    uint8_t reserved[6];
};

/* Style context helpers (src/ui/style_context.c). */
void wui_tk_style_ctx_init(wui_tk_style_context *ctx);
void wui_tk_style_ctx_destroy(wui_tk_style_context *ctx);
void wui_tk_style_ctx_set_sheet(wui_tk_style_context *ctx, const wui_tk_css_sheet *sheet);
void wui_tk_style_ctx_set_overlay(wui_tk_style_context *ctx, const wui_tk_css_sheet *overlay);
void wui_tk_style_ctx_set_scale(wui_tk_style_context *ctx, wui_tk_css_scale_ctx scale);
void wui_tk_style_ctx_apply(wui_tk_style_context *ctx, struct wui_tk_widget *root, uint64_t now_ms);

/* Widget internal lifecycle helpers (src/ui/widget.c). */
struct wui_tk_widget *wui_tk_widget_alloc(uint32_t kind);
void wui_tk_widget_free_subtree(struct wui_tk_widget *w);
bool wui_tk_widget_add_child(struct wui_tk_widget *parent, struct wui_tk_widget *child);
void wui_tk_widget_detach(struct wui_tk_widget *child);
void wui_tk_widget_invalidate_layout(struct wui_tk_widget *w);
void wui_tk_widget_set_pseudo(struct wui_tk_widget *w, uint32_t flag, bool on);
bool wui_tk_widget_set_text_str(struct wui_tk_widget *w, wui_tk_str text);
bool wui_tk_widget_set_placeholder_str(struct wui_tk_widget *w, wui_tk_str text);
void wui_tk_widget_fire_action(struct wui_tk_widget *w, uint32_t kind, int32_t index, int32_t arg);
bool wui_tk_widget_dispatch_event(struct wui_tk_widget *w, const wui_tk_ui_event *ev);

/* Flex-box layout engine (src/ui/layout.c). */
void wui_tk_layout_run(struct wui_tk_widget *root, wui_tk_vec2i viewport);

#endif /* WUI_TK_UI_INTERNAL_H */
