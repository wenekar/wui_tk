/* Internal tabbar layout metrics, style parts, geometry, and scene helpers. */

#ifndef WUI_TK_WIDGETS_TABBAR_INTERNAL_H
#define WUI_TK_WIDGETS_TABBAR_INTERNAL_H

#include "ui/ui_internal.h"
#include "wui_tk/widgets.h"

#include <stdbool.h>
#include <stdint.h>

#define TB_DROP_MARK_COLOR_RGBA wui_tk_rgba(0x89u, 0xB4u, 0xFAu, 0xFFu)

typedef struct tb_parts {
    uint32_t epoch;
    wui_tk_part_id bar;
    wui_tk_part_id tab;
    wui_tk_part_id tab_active;
    wui_tk_part_id tab_drop;
    wui_tk_part_id drop_mark;
    wui_tk_part_id tab_close;
    wui_tk_part_id tab_new;
    wui_tk_part_id tab_sep;
    wui_tk_part_id tab_preview;
} tb_parts;

typedef struct tb_layout {
    int32_t height;
    wui_tk_insets2i pad;
    int32_t gap;
    int32_t tab_height;
    int32_t tab_pad;
    int32_t tab_width;
    int32_t new_tab_width;
    int32_t new_tab_height;
    int32_t radius;
    int32_t preview_radius;
    int32_t close_w;
    int32_t close_h;
    int32_t close_pad;
    int32_t close_gap;
    int32_t focus_w;
    int32_t stroke_w;
    int32_t fade_w;
    float share;
    int32_t n_tabs;
} tb_layout;

typedef struct tb_base_styles {
    const wui_tk_css_style *bar;
    const wui_tk_css_style *idle;
    const wui_tk_css_style *close;
    const wui_tk_css_style *fresh;
    const wui_tk_css_style *card;
    const wui_tk_css_style *focus;
    const wui_tk_css_style *drop;
} tb_base_styles;

typedef struct tb_hit {
    int32_t index;
    bool on_close;
    bool on_new;
} tb_hit;

static inline const wui_tk_css_scale_ctx *tb_ctx(const wui_tk_tabbar *tb) {
    return &tb->widget.style_scale;
}

/* style.c */
const tb_parts *tb_part(void);
wui_tk_css_style tb_style(const wui_tk_tabbar *tb, wui_tk_part_id part, unsigned pseudo);
const wui_tk_css_style *tb_style_ptr(
    const wui_tk_tabbar *tb,
    wui_tk_part_id part,
    unsigned pseudo,
    wui_tk_css_style *fallback);
int32_t tb_css_height(const wui_tk_tabbar *tb);

/* geometry.c */
float tb_open_progress(const wui_tk_tabbar *tb, int32_t index);
float tb_tab_offset(const wui_tk_tabbar *tb, int32_t index);
tb_layout tb_layout_for_styles(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    tb_base_styles *out_styles,
    wui_tk_css_style fallbacks[7]);
tb_layout tb_layout_for(const wui_tk_tabbar *tb, int32_t n_tabs, wui_tk_vec2i size);
float tb_tab_width_f(const wui_tk_tabbar *tb, const tb_layout *l, int32_t index);
int32_t tb_tab_width_at(const wui_tk_tabbar *tb, const tb_layout *l, int32_t index);
wui_tk_rect2i tb_close_box(
    wui_tk_rect2i tab_r,
    int32_t close_w,
    int32_t close_h,
    int32_t close_pad);
bool tb_drop_rect(
    const wui_tk_tabbar *tb,
    const tb_layout *l,
    wui_tk_vec2i size,
    wui_tk_rect2i *out);
bool tb_tab_span(
    const wui_tk_tabbar *tb,
    const tb_layout *l,
    int32_t n_tabs,
    int32_t width,
    int32_t index,
    int32_t *x,
    int32_t *w);
bool tb_drag_rect(
    const wui_tk_tabbar *tb,
    const tb_layout *l,
    int32_t n_tabs,
    wui_tk_vec2i size,
    wui_tk_rect2i *out);
int32_t tb_live_tabs(const wui_tk_tabbar *tb, int32_t n_tabs);
int32_t tb_bar_height(const wui_tk_tabbar *tb, int32_t css_height, int32_t n_tabs);
int32_t tb_steady_height(const wui_tk_tabbar *tb, int32_t n_tabs);
int32_t tb_drop_height(const wui_tk_tabbar *tb, int32_t n_tabs);
bool tb_tab_rect_at(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    int32_t index,
    wui_tk_rect2i *out);
bool tb_close_rect_at(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    int32_t index,
    wui_tk_rect2i *out);
bool tb_new_tab_rect_at(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    wui_tk_rect2i *out);
tb_hit tb_hit_at(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    wui_tk_vec2i p);

/* scene.c */
bool tb_scene_emit(
    wui_tk_tabbar *tb,
    const wui_tk_tab_label *tabs,
    int32_t n_tabs,
    wui_tk_vec2i size,
    wui_tk_scene *scene,
    uint64_t now_ms);

/* tabbar.c */
bool tb_ensure_tabs(wui_tk_tabbar *tb, int32_t n);

#endif /* WUI_TK_WIDGETS_TABBAR_INTERNAL_H */
