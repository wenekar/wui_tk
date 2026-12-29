/* Retained selectable/hoverable/drag-target list widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/audit.h"
#include "wui_tk/unicode.h"
#include "wui_tk/widgets.h"

#include <stdlib.h>
#include <string.h>

static const char *const ITEM_CLASSES[4] = {
    "menu-item",
    "menu-item submenu",
    "menu-item disabled",
    "menu-item submenu disabled"
};

typedef struct list_parts_ids_s {
    uint32_t epoch;
    wui_tk_part_id item[4];
    wui_tk_part_id separator;
    wui_tk_part_id label;
    wui_tk_part_id shortcut;
    wui_tk_part_id drop;
    wui_tk_part_id drop_into;
} list_parts_ids_s;

static list_parts_ids_s list_parts_cache;

static const list_parts_ids_s *list_parts(void) {
    uint32_t epoch = wui_tk_part_epoch();
    if (list_parts_cache.epoch != epoch) {
        list_parts_cache.epoch = epoch;
        for (int i = 0; i < 4; i++) {
            list_parts_cache.item[i] = wui_tk_part_intern(ITEM_CLASSES[i]);
        }
        list_parts_cache.separator = wui_tk_part_intern("menu-separator");
        list_parts_cache.label = wui_tk_part_intern("menu-label");
        list_parts_cache.shortcut = wui_tk_part_intern("menu-shortcut");
        list_parts_cache.drop = wui_tk_part_intern("menu-drop");
        list_parts_cache.drop_into = wui_tk_part_intern("menu-drop-into");
    }
    return &list_parts_cache;
}

static wui_tk_part_id item_part(const wui_tk_list_item *it) {
    unsigned variant = ((it->flags & WUI_TK_LIST_ITEM_SUBMENU) ? 1u : 0u) |
                       ((it->flags & WUI_TK_LIST_ITEM_DISABLED) ? 2u : 0u);
    return list_parts()->item[variant];
}

static wui_tk_list *list_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_list, widget);
}

static bool selectable(const wui_tk_list_item *it) {
    return it->label &&
           (it->flags & (WUI_TK_LIST_ITEM_DISABLED | WUI_TK_LIST_ITEM_SEPARATOR)) == 0u;
}

static bool has_selectable_item(const wui_tk_list *l) {
    for (int32_t i = 0; i < l->state.n; i++) {
        if (selectable(&l->state.items[i])) {
            return true;
        }
    }
    return false;
}

/* Stores a valid UTF-8 copy of shortcut in atext, or NULL when shortcut is empty. */
static bool copy_shortcut(const char *shortcut, const char **atext) {
    *atext = NULL;
    if (!shortcut || !shortcut[0]) {
        return true;
    }
    *atext = wui_tk_utf8_sanitize_dup(wui_tk_cstr(shortcut));
    return *atext != NULL;
}

static void free_item(wui_tk_list_item *item) {
    free((char *)item->label);
    free((char *)item->shortcut);
    free((char *)item->key);
}

static bool copy_item(wui_tk_list_item *item, const wui_tk_list_item *source) {
    item->action = source->action;
    item->flags = source->flags | (source->label ? 0u : WUI_TK_LIST_ITEM_SEPARATOR);
    if (source->key) {
        item->key = wui_tk_utf8_sanitize_dup(wui_tk_cstr(source->key));
        if (!item->key) {
            return false;
        }
    }
    if (source->label) {
        item->label = wui_tk_utf8_sanitize_dup(wui_tk_cstr(source->label));
        if (!item->label) {
            return false;
        }
    }
    return (item->flags & WUI_TK_LIST_ITEM_SEPARATOR) || copy_shortcut(source->shortcut, &item->shortcut);
}

static void destroy_rows(wui_tk_list_row *rows, int32_t count) {
    /* The first row owns the array so dispatch can defer its release. */
    for (int32_t i = count; i > 0; i--) {
        wui_tk_widget_destroy(&rows[i - 1].widget);
    }
}

static int32_t edge_or(
    wui_tk_css_value v,
    int32_t fallback,
    const wui_tk_css_scale_ctx *scale) {
    return (v.unit == WUI_TK_CSS_UNIT_AUTO || v.unit == WUI_TK_CSS_UNIT_NONE)
        ? fallback
        : wui_tk_css_resolve_int(v, 0.0f, (float)fallback, scale, true);
}

static wui_tk_insets2i insets_or(
    wui_tk_css_box box,
    int32_t vertical,
    int32_t horizontal,
    const wui_tk_css_scale_ctx *scale) {
    return wui_tk_insets2i_make(
        edge_or(box.edges[0], wui_tk_ctx_px(scale, vertical), scale),
        edge_or(box.edges[1], wui_tk_ctx_px(scale, horizontal), scale),
        edge_or(box.edges[2], wui_tk_ctx_px(scale, vertical), scale),
        edge_or(box.edges[3], wui_tk_ctx_px(scale, horizontal), scale));
}

/* Resolves the font of row text: the font properties of the default-state .menu-item part,
 * with the list style supplying the properties that the part does not set. The font borrows
 * its family from fallback when the part cache cannot hold the part style. */
static void row_font(const wui_tk_list *l, wui_tk_css_style *fallback, wui_tk_ui_font *afont) {
    const wui_tk_css_style *item =
        wui_tk_widget_part_ref(&l->widget, list_parts()->item[0], 0u, fallback);
    wui_tk_widget_font(&l->widget, item, 0u, afont);
}

static wui_tk_list_metrics compute_metrics(const wui_tk_list *l) {
    const wui_tk_widget *w = &l->widget;
    const wui_tk_css_scale_ctx *scale = &w->style_scale;
    wui_tk_grid_text_style text = wui_tk_widget_text_style(scale);
    const list_parts_ids_s *parts = list_parts();
    wui_tk_css_style font_fb;
    wui_tk_ui_font font;
    row_font(l, &font_fb, &font);
    wui_tk_css_style item_fb, sep_fb;
    const wui_tk_css_style *item = wui_tk_widget_part_ref(w, parts->item[0], 0u, &item_fb);
    const wui_tk_css_style *sep = wui_tk_widget_part_ref(w, parts->separator, 0u, &sep_fb);
    int32_t radius = wui_tk_css_resolve_int(w->style.border_radius, 0.0f, 0.0f, scale, true);
    int32_t min_pad = wui_tk_ctx_px(scale, 4);
    int32_t thickness = edge_or(sep->height, wui_tk_ctx_px(scale, 1), scale);
    wui_tk_list_metrics m = {
        .scale = *scale,
        .item_pad = insets_or(item->padding, 3, 8, scale),
        .sep_margin = insets_or(sep->margin, 4, 6, scale),
        .font_key = font.key,
        .cell_w = text.advance,
        .line_h = font.line_h,
        .min_h = edge_or(item->min_height, 0, scale),
        .gap = edge_or(item->gap, 2 * text.advance, scale),
        .sep_thickness = thickness > 0 ? thickness : 1,
        .edge_pad = radius > min_pad ? radius : min_pad,
        .valid = true
    };
    if ((w->style.has_flags & WUI_TK_CSS_HAS_SHADOW) != 0u) {
        int32_t sx = wui_tk_css_resolve_int(w->style.shadow_x, 0.0f, 0.0f, scale, false);
        int32_t sy = wui_tk_css_resolve_int(w->style.shadow_y, 0.0f, 0.0f, scale, false);
        int32_t extent = wui_tk_shadow_extent(
            wui_tk_css_resolve_int(w->style.shadow_blur, 0.0f, 0.0f, scale, true));
        int64_t top = (int64_t)extent - sy;
        int64_t right = (int64_t)extent + sx;
        int64_t bottom = (int64_t)extent + sy;
        int64_t left = (int64_t)extent - sx;
        m.shadow = wui_tk_insets2i_make(
            top > 0 ? wui_tk_sat_i32(top) : 0,
            right > 0 ? wui_tk_sat_i32(right) : 0,
            bottom > 0 ? wui_tk_sat_i32(bottom) : 0,
            left > 0 ? wui_tk_sat_i32(left) : 0);
    }
    return m;
}

static bool same_scale(wui_tk_css_scale_ctx a, wui_tk_css_scale_ctx b) {
    return wui_tk_css_scale_eq(&a, &b);
}

typedef struct list_paint_cache {
    const wui_tk_list *list;
    uint64_t a11y_id;
    uint64_t style_gen;
    uint64_t ctx_gen;
    uint64_t font_epoch;
    uint32_t part_epoch;
    wui_tk_css_scale_ctx scale;
    const wui_tk_css_style *item0;
    const wui_tk_css_style *label0;
    const wui_tk_css_style *shortcut0;
    wui_tk_paint_box_style item0_box;
    wui_tk_ui_font font;
} list_paint_cache;

static _Thread_local list_paint_cache g_list_paint_cache;

static inline bool list_slot_valid(const wui_tk_css_style *style) {
    return style != NULL &&
           ((const wui_tk_part_slot *)((const char *)style -
                                       offsetof(wui_tk_part_slot, style)))->valid;
}

static inline uint64_t list_ctx_gen(const wui_tk_widget *w) {
    const wui_tk_surface *surface = wui_tk_widget_surface(w);
    return surface ? wui_tk_style_context_generation(&surface->impl.style) : 0u;
}

static uint64_t list_font_epoch(const wui_tk_widget *w) {
    return wui_tk_ui_font_epoch(wui_tk_widget_fonts(w));
}

static void list_paint_cache_clear(const wui_tk_list *l) {
    if (g_list_paint_cache.list == l) {
        g_list_paint_cache.list = NULL;
    }
}

static void list_style_changed(wui_tk_widget *widget) {
    wui_tk_list *l = list_of(widget);
    list_paint_cache_clear(l);
    if (l->state.pinned && l->state.metrics.valid &&
        same_scale(l->state.metrics.scale, widget->style_scale)) {
        wui_tk_css_style font_fb;
        wui_tk_ui_font font;
        row_font(l, &font_fb, &font);
        if (font.key == l->state.metrics.font_key) {
            return;
        }
    }
    l->state.metrics = compute_metrics(l);
}

static int32_t separator_height(const wui_tk_list_metrics *m) {
    return wui_tk_sat_i32(
        (int64_t)m->sep_margin.top + m->sep_thickness + m->sep_margin.bottom);
}

/* Widths in physical pixels of the marks at the right edge of a row, in drawing order from
 * left to right. A width is 0 for a mark that the row does not show. */
typedef struct row_marks {
    int32_t check;
    int32_t shortcut;
    int32_t arrow;
    /* Space between two marks. */
    int32_t space;
    /* Width of all marks and the spaces between them. */
    int32_t total;
} row_marks;

static row_marks row_marks_of(const wui_tk_list_item *item, const wui_tk_ui_font *font) {
    row_marks marks = {
        .check = (item->flags & WUI_TK_LIST_ITEM_CHECKED) != 0u
            ? wui_tk_svg_icon_width(WUI_TK_SVG_CHECK, font->line_h) : 0,
        .shortcut = item->shortcut ? wui_tk_ui_text_width(font, wui_tk_cstr(item->shortcut)) : 0,
        .arrow = (item->flags & WUI_TK_LIST_ITEM_SUBMENU) != 0u
            ? wui_tk_svg_icon_width(WUI_TK_SVG_CHEVRON_RIGHT, font->line_h) : 0,
        .space = (int32_t)(((int64_t)font->line_h + 2) / 4),
    };
    int32_t shown = (marks.check > 0) + (marks.shortcut > 0) + (marks.arrow > 0);
    marks.total = wui_tk_sat_i32(
        (int64_t)marks.check + marks.shortcut + marks.arrow +
        (shown > 1 ? (int64_t)(shown - 1) * marks.space : 0));
    return marks;
}

static wui_tk_vec2i row_size(const wui_tk_list *l, const wui_tk_ui_font *font, int32_t i) {
    const wui_tk_list_metrics *m = &l->state.metrics;
    const wui_tk_list_item *it = &l->state.items[i];
    if ((it->flags & WUI_TK_LIST_ITEM_SEPARATOR) != 0u) {
        return wui_tk_vec2i_make(
            wui_tk_sat_i32((int64_t)m->sep_margin.left + m->sep_margin.right),
            separator_height(m));
    }
    int64_t w = (int64_t)m->item_pad.left + m->item_pad.right +
                wui_tk_ui_text_width(font, wui_tk_cstr(it->label));
    int32_t marks = row_marks_of(it, font).total;
    if (marks > 0) {
        w += (int64_t)m->gap + marks;
    }
    return wui_tk_vec2i_make(wui_tk_sat_i32(w), wui_tk_list_row_height(l));
}

static wui_tk_vec2i list_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_list *l = list_of(widget);
    int64_t pad = l->state.metrics.edge_pad;
    int64_t total_y = 2 * pad;
    int32_t width = 0;
    wui_tk_css_style font_fb;
    wui_tk_ui_font font;
    row_font(l, &font_fb, &font);
    for (int32_t i = 0; i < l->state.n; i++) {
        wui_tk_vec2i row = row_size(l, &font, i);
        if (row.x > width) {
            width = row.x;
        }
        total_y += row.y;
    }
    wui_tk_vec2i size = wui_tk_vec2i_make(
        wui_tk_sat_i32(2 * pad + width),
        wui_tk_sat_i32(total_y));
    return wui_tk_constraints_clamp(constraints, size);
}

static void list_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    wui_tk_list *l = list_of(widget);
    int64_t pad = l->state.metrics.edge_pad;
    int64_t y = (int64_t)bounds.y + pad;
    int32_t row_x = wui_tk_sat_i32((int64_t)bounds.x + pad);
    int64_t row_w64 = (int64_t)bounds.width - 2 * pad;
    int32_t row_w = row_w64 > 0 ? wui_tk_sat_i32(row_w64) : 0;
    int32_t row_h = wui_tk_list_row_height(l);
    int32_t sep_h = separator_height(&l->state.metrics);
    for (int32_t i = 0; i < l->state.n; i++) {
        int32_t h = (l->state.items[i].flags & WUI_TK_LIST_ITEM_SEPARATOR) != 0u ? sep_h : row_h;
        wui_tk_widget_place(
            &l->state.rows[i].widget,
            wui_tk_rect2i_make(row_x, wui_tk_sat_i32(y), row_w, h));
        y += h;
    }
}

static void list_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_list *l = list_of(widget);
    const wui_tk_css_style *style = &widget->style;
    const wui_tk_css_scale_ctx *scale = &widget->style_scale;
    wui_tk_rect2i bounds = wui_tk_paint_bounds(paint);
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(style, scale);
    int32_t max_radius = l->state.metrics.edge_pad;
    if (box.radius > max_radius) {
        box.radius = max_radius;
    }
    if (!wui_tk_insets2i_eq(l->state.metrics.shadow, (wui_tk_insets2i){0})) {
        wui_tk_paint_box_shadow(paint, bounds, &box);
    }
    wui_tk_paint_box(paint, bounds, &box, NULL);

    /* Prime default-state row part pointers once per list paint pass so normal rows
     * skip repeated part-slot list walks and box-style resolution. */
    const list_parts_ids_s *parts = list_parts();
    const wui_tk_css_style *item0 = wui_tk_widget_part_ptr(widget, parts->item[0], 0u);
    const wui_tk_css_style *label0 = wui_tk_widget_part_ptr(widget, parts->label, 0u);
    if (item0 && label0) {
        g_list_paint_cache.list = l;
        g_list_paint_cache.a11y_id = widget->impl.accessibility_id;
        g_list_paint_cache.style_gen = widget->impl.style_generation;
        g_list_paint_cache.ctx_gen = list_ctx_gen(widget);
        g_list_paint_cache.font_epoch = list_font_epoch(widget);
        wui_tk_widget_font(widget, item0, 0u, &g_list_paint_cache.font);
        g_list_paint_cache.part_epoch = parts->epoch;
        g_list_paint_cache.scale = *scale;
        g_list_paint_cache.item0 = item0;
        g_list_paint_cache.label0 = label0;
        g_list_paint_cache.shortcut0 = NULL;
        g_list_paint_cache.item0_box = wui_tk_paint_box_style_of(item0, scale);
    } else {
        list_paint_cache_clear(l);
    }
}

static const wui_tk_list_row *row_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF(widget, const wui_tk_list_row, widget);
}

static wui_tk_rect2i drop_local(const wui_tk_list *l, const wui_tk_list_row *row) {
    wui_tk_vec2i o = wui_tk_rect2i_pos(row->widget.bounds);
    return wui_tk_rect2i_translate(l->state.drop.rect, wui_tk_vec2i_make(-o.x, -o.y));
}

static bool activate(wui_tk_list *l, int32_t index, uint32_t modifiers);
static void list_select_mods(wui_tk_list *l, int32_t index, uint32_t modifiers);

static void row_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_list_row *row = row_of(widget);
    const wui_tk_list *l = row->list;
    const wui_tk_list_item *it = &l->state.items[row->index];
    const wui_tk_list_metrics *m = &l->state.metrics;
    const wui_tk_css_scale_ctx *scale = &l->widget.style_scale;
    const list_parts_ids_s *parts = list_parts();
    wui_tk_rect2i box = wui_tk_paint_bounds(paint);
    if ((it->flags & WUI_TK_LIST_ITEM_SEPARATOR) != 0u) {
        wui_tk_css_style sep_fb;
        const wui_tk_css_style *sep =
            wui_tk_widget_part_ref(&l->widget, parts->separator, 0u, &sep_fb);
        wui_tk_rect2i line = wui_tk_rect2i_apply_insets(box, m->sep_margin);
        line.height = m->sep_thickness;
        if ((sep->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u && !wui_tk_rect2i_is_empty(line)) {
            wui_tk_paint_rect(
                paint, line,
                wui_tk_color_opacity(sep->bg_color, wui_tk_css_effective_opacity(sep)));
        }
        return;
    }
    unsigned pseudo = 0u;
    if (l->state.hovered == row->index && selectable(it)) {
        pseudo |= WUI_TK_CSS_PSEUDO_HOVER;
        if (l->state.pressed) pseudo |= WUI_TK_CSS_PSEUDO_ACTIVE;
    }
    if (l->state.selected == row->index) pseudo |= WUI_TK_CSS_PSEUDO_FOCUS;
    if ((it->flags & WUI_TK_LIST_ITEM_DISABLED) != 0u) pseudo |= WUI_TK_CSS_PSEUDO_DISABLED;
    if ((it->flags & WUI_TK_LIST_ITEM_CHECKED) != 0u) pseudo |= WUI_TK_CSS_PSEUDO_CHECKED;

    bool cache_hit = pseudo == 0u &&
        g_list_paint_cache.list == l &&
        g_list_paint_cache.a11y_id == l->widget.impl.accessibility_id &&
        g_list_paint_cache.part_epoch == parts->epoch &&
        g_list_paint_cache.style_gen == l->widget.impl.style_generation &&
        g_list_paint_cache.ctx_gen == list_ctx_gen(&l->widget) &&
        g_list_paint_cache.font_epoch == list_font_epoch(&l->widget) &&
        same_scale(g_list_paint_cache.scale, *scale) &&
        list_slot_valid(g_list_paint_cache.item0) &&
        list_slot_valid(g_list_paint_cache.label0);

    wui_tk_css_style item_fb;
    const wui_tk_css_style *item;
    if (cache_hit && (it->flags & (WUI_TK_LIST_ITEM_SUBMENU | WUI_TK_LIST_ITEM_DISABLED)) == 0u) {
        item = g_list_paint_cache.item0;
        wui_tk_paint_box(paint, box, &g_list_paint_cache.item0_box, NULL);
    } else {
        item = wui_tk_widget_part_ref(&l->widget, item_part(it), pseudo, &item_fb);
        wui_tk_paint_box_style box_style = wui_tk_paint_box_style_of(item, scale);
        wui_tk_paint_box(paint, box, &box_style, NULL);
    }
    if (l->state.drop_into == row->index &&
        wui_tk_drop_indicator_active(&l->state.drop)) {
        wui_tk_css_style into_fb;
        const wui_tk_css_style *into =
            wui_tk_widget_part_ref(&l->widget, parts->drop_into, 0u, &into_fb);
        wui_tk_paint_box_style into_style = wui_tk_paint_box_style_of(into, scale);
        wui_tk_rect2i vis = wui_tk_rect2i_intersect(drop_local(l, row), box);
        wui_tk_paint_box(paint, vis, &into_style, NULL);
    }

    wui_tk_css_style font_style_fb;
    wui_tk_ui_font font_fb;
    const wui_tk_ui_font *font = &g_list_paint_cache.font;
    if (!cache_hit) {
        row_font(l, &font_style_fb, &font_fb);
        font = &font_fb;
    }
    float text_y_off = 0.0f;
    int32_t text_y = wui_tk_ui_text_center_y_offset(font, box.y, box.height, false, &text_y_off);
    wui_tk_css_style label_fb;
    const wui_tk_css_style *label = cache_hit
        ? g_list_paint_cache.label0
        : wui_tk_widget_part_ref(&l->widget, parts->label, pseudo, &label_fb);
    wui_tk_color fg = (label->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? label->text_color
        : ((item->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
               ? item->text_color
               : wui_tk_rgba(255u, 255u, 255u, 255u));
    row_marks marks = row_marks_of(it, font);
    int64_t avail64 = (int64_t)box.width - m->item_pad.left - m->item_pad.right -
                      (marks.total > 0 ? (int64_t)m->gap + marks.total : 0);
    int32_t avail = avail64 > 0 ? wui_tk_sat_i32(avail64) : 0;
    wui_tk_str label_s = wui_tk_cstr(it->label);
    int32_t label_w = 0;
    int32_t ellipsis_w = 0;
    size_t label_len = wui_tk_ui_text_fit_ellipsis(font, label_s, avail, &label_w, &ellipsis_w);
    wui_tk_rect2i label_box = wui_tk_rect2i_make(
        wui_tk_sat_i32((int64_t)box.x + m->item_pad.left), text_y, label_w, font->line_h);
    if (label_len > 0u) {
        wui_tk_ui_text_draw_offset(
            font, paint->scene, label_box, fg, wui_tk_str_from(it->label, label_len), text_y_off);
    }
    if (ellipsis_w > 0) {
        label_box.x = wui_tk_sat_i32((int64_t)label_box.x + label_w);
        label_box.width = ellipsis_w;
        wui_tk_ui_text_draw_offset(
            font, paint->scene, label_box, fg, wui_tk_str_from("\xE2\x80\xA6", 3u), text_y_off);
    }
    if (wui_tk_drop_indicator_active(&l->state.drop) && l->state.drop_into < 0) {
        wui_tk_rect2i vis = wui_tk_rect2i_intersect(drop_local(l, row), box);
        if (!wui_tk_rect2i_is_empty(vis)) {
            wui_tk_css_style line_fb;
            const wui_tk_css_style *line =
                wui_tk_widget_part_ref(&l->widget, parts->drop, 0u, &line_fb);
            wui_tk_color color = (line->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
                ? line->bg_color : wui_tk_rgba(0x89u, 0xB4u, 0xFAu, 0xFFu);
            color = wui_tk_color_opacity(color, wui_tk_css_effective_opacity(line));
            wui_tk_paint_rect(paint, vis, color);
        }
    }
    if (marks.total <= 0) {
        return;
    }
    wui_tk_css_style sc_fb;
    const wui_tk_css_style *sc;
    if (cache_hit) {
        if (!list_slot_valid(g_list_paint_cache.shortcut0)) {
            g_list_paint_cache.shortcut0 = wui_tk_widget_part_ptr(&l->widget, parts->shortcut, 0u);
        }
        sc = g_list_paint_cache.shortcut0
            ? g_list_paint_cache.shortcut0
            : wui_tk_widget_part_ref(&l->widget, parts->shortcut, 0u, &sc_fb);
    } else {
        sc = wui_tk_widget_part_ref(&l->widget, parts->shortcut, pseudo, &sc_fb);
    }
    wui_tk_color mark_fg = (sc->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u ? sc->text_color : fg;
    int64_t x = (int64_t)box.x + box.width - m->item_pad.right - marks.total;
    if (marks.check > 0) {
        wui_tk_svg_icon_draw(
            paint->scene, WUI_TK_SVG_CHECK,
            wui_tk_rect2i_make(wui_tk_sat_i32(x), box.y, marks.check, box.height),
            font->line_h, mark_fg);
        x += (int64_t)marks.check + marks.space;
    }
    if (marks.shortcut > 0) {
        wui_tk_ui_text_draw_offset(
            font, paint->scene,
            wui_tk_rect2i_make(wui_tk_sat_i32(x), text_y, marks.shortcut, font->line_h),
            mark_fg, wui_tk_cstr(it->shortcut), text_y_off);
        x += (int64_t)marks.shortcut + marks.space;
    }
    if (marks.arrow > 0) {
        wui_tk_svg_icon_draw(
            paint->scene, WUI_TK_SVG_CHEVRON_RIGHT,
            wui_tk_rect2i_make(wui_tk_sat_i32(x), box.y, marks.arrow, box.height),
            font->line_h, mark_fg);
    }
}

static void row_debug_parts(const wui_tk_widget *widget, wui_tk_debug_parts *out) {
    const wui_tk_list_row *row = row_of(widget);
    const wui_tk_list_item *it = &row->list->state.items[row->index];
    wui_tk_debug_part_text(
        out,
        (it->flags & WUI_TK_LIST_ITEM_SEPARATOR) ? "separator" : "item",
        row->index,
        widget->bounds,
        it->label,
        it->label ? strlen(it->label) : 0u);
}

static bool row_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    const wui_tk_list_row *row = row_of(widget);
    const wui_tk_list *list = row->list;
    if (row->index < 0 || row->index >= list->state.n) {
        return false;
    }
    const wui_tk_list_item *item = &list->state.items[row->index];
    if (!item->label || (item->flags & WUI_TK_LIST_ITEM_SEPARATOR) != 0u) {
        return false;
    }
    out->role = WUI_TK_ACCESSIBILITY_ROLE_LIST_ITEM;
    out->name = item->label;
    out->description = item->shortcut;
    if (row->index == list->state.selected) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_SELECTED;
        if (wui_tk_widget_has_focus(&list->widget)) {
            out->states |= WUI_TK_ACCESSIBILITY_STATE_FOCUSED;
        }
    }
    if ((item->flags & WUI_TK_LIST_ITEM_CHECKED) != 0u) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_CHECKED;
    }
    if ((item->flags & WUI_TK_LIST_ITEM_DISABLED) != 0u) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_DISABLED;
    }
    if (selectable(item)) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_FOCUSABLE;
        out->actions |= WUI_TK_ACCESSIBILITY_ACTION_FOCUS |
                        WUI_TK_ACCESSIBILITY_ACTION_INVOKE;
    }
    return true;
}

static bool row_accessibility_action(
    wui_tk_widget *widget,
    uint64_t node_id,
    const wui_tk_accessibility_action_request *request) {
    wui_tk_list_row *row = WUI_TK_CONTAINER_OF(widget, wui_tk_list_row, widget);
    wui_tk_list *list = row->list;
    int32_t index = row->index;
    if (node_id != wui_tk_widget_accessibility_id(widget) ||
        index < 0 || index >= list->state.n ||
        !selectable(&list->state.items[index])) {
        return false;
    }
    if (request->action == WUI_TK_ACCESSIBILITY_ACTION_FOCUS) {
        wui_tk_widget_focus(&list->widget);
        if (!wui_tk_widget_is_destroyed(&list->widget)) {
            wui_tk_list_select(list, index);
        }
        return true;
    }
    if (request->action == WUI_TK_ACCESSIBILITY_ACTION_INVOKE) {
        return activate(list, index, 0u);
    }
    return false;
}

static const wui_tk_widget_ops ROW_OPS = {
    .name = "list-row",
    .paint_px = row_paint,
    .debug_parts = row_debug_parts,
    .accessibility = row_accessibility,
    .accessibility_action = row_accessibility_action
};

static void notify(wui_tk_list *l, wui_tk_action_kind kind, int32_t index, uint32_t modifiers) {
    wui_tk_action act = {0};
    act.kind = kind;
    act.id = (index >= 0 && index < l->state.n) ? l->state.items[index].action : -1;
    act.index = index;
    act.modifiers = modifiers;
    wui_tk_widget_notify(&l->widget, act);
}

static int32_t row_at(const wui_tk_list *l, wui_tk_vec2i pos) {
    for (int32_t i = 0; i < l->state.n; i++) {
        if (wui_tk_rect2i_contains(l->state.rows[i].widget.bounds, pos)) {
            return i;
        }
    }
    return -1;
}

static void set_pressed(wui_tk_list *l, bool pressed) {
    if (l->state.pressed != pressed) {
        l->state.pressed = pressed;
        wui_tk_widget_invalidate_flags(&l->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
}

static void set_hovered(wui_tk_list *l, int32_t index, uint32_t modifiers) {
    if (l->state.hovered == index) {
        return;
    }
    l->state.hovered = index;
    wui_tk_widget_invalidate_flags(&l->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    notify(l, WUI_TK_ACTION_HIGHLIGHT, index, modifiers);
}

static void drop_clear(wui_tk_list *l) {
    if (l->state.drop_slot < 0 && l->state.drop_into < 0 &&
        !wui_tk_drop_indicator_active(&l->state.drop)) {
        return;
    }
    l->state.drop = (wui_tk_drop_indicator){0};
    l->state.drop_slot = -1;
    l->state.drop_into = -1;
    wui_tk_widget_invalidate_flags(&l->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static wui_tk_rect2i drop_line(
    const wui_tk_list *l,
    const wui_tk_rect2i *row,
    int32_t thickness,
    bool bottom) {
    int64_t pad = l->state.metrics.edge_pad;
    wui_tk_rect2i b = l->widget.bounds;
    int64_t width = (int64_t)b.width - 2 * pad;
    return wui_tk_rect2i_make(
        wui_tk_sat_i32((int64_t)b.x + pad),
        bottom ? wui_tk_sat_i32((int64_t)wui_tk_rect2i_end(*row).y - thickness) : row->y,
        width > 0 ? wui_tk_sat_i32(width) : 0,
        thickness);
}

static void drop_at(wui_tk_list *l, wui_tk_vec2i pos) {
    if (l->state.n < 1 || !wui_tk_rect2i_contains(l->widget.bounds, pos)) {
        drop_clear(l);
        return;
    }
    const wui_tk_css_scale_ctx *scale = &l->widget.style_scale;
    wui_tk_css_style mark_fb;
    const wui_tk_css_style *mark =
        wui_tk_widget_part_ref(&l->widget, list_parts()->drop, 0u, &mark_fb);
    int32_t thickness = wui_tk_css_ctx_size(
        scale, mark->height, (float)wui_tk_ctx_px(scale, 2));
    wui_tk_drop_indicator next = {0};
    int32_t slot = -1;
    int32_t into = -1;
    int32_t row = row_at(l, pos);
    if (row < 0) {
        wui_tk_rect2i first = l->state.rows[0].widget.bounds;
        wui_tk_rect2i last = l->state.rows[l->state.n - 1].widget.bounds;
        if (pos.y < first.y) {
            slot = 0;
            next.rect = drop_line(l, &first, thickness, false);
        } else if (pos.y >= wui_tk_rect2i_end(last).y) {
            slot = l->state.n;
            next.rect = drop_line(l, &last, thickness, true);
        } else {
            drop_clear(l);
            return;
        }
        next.mark = WUI_TK_DROP_MARK_ROW;
    } else {
        wui_tk_rect2i r = l->state.rows[row].widget.bounds;
        int64_t rel = (int64_t)pos.y - r.y;
        if (r.height > 0 && rel * 4 < (int64_t)r.height) {
            slot = row;
            next.rect = drop_line(l, &r, thickness, false);
            next.mark = WUI_TK_DROP_MARK_ROW;
        } else if (r.height > 0 && rel * 4 > (int64_t)r.height * 3) {
            slot = row + 1;
            next.rect = drop_line(l, &r, thickness, true);
            next.mark = WUI_TK_DROP_MARK_ROW;
        } else {
            slot = row + 1;
            into = row;
            next.rect = r;
            next.mark = WUI_TK_DROP_MARK_ROW;
        }
    }
    if (wui_tk_rect2i_is_empty(next.rect)) {
        drop_clear(l);
        return;
    }
    if (l->state.drop_slot == slot && l->state.drop_into == into &&
        l->state.drop.mark == next.mark &&
        wui_tk_rect2i_eq(l->state.drop.rect, next.rect)) {
        return;
    }
    l->state.drop = next;
    l->state.drop_slot = slot;
    l->state.drop_into = into;
    wui_tk_widget_invalidate_flags(&l->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static void select_edge_mods(wui_tk_list *l, int32_t dir, uint32_t modifiers) {
    if (!l || l->state.n == 0 || dir == 0) {
        return;
    }
    dir = dir > 0 ? 1 : -1;
    int32_t start = dir > 0 ? 0 : l->state.n - 1;
    for (int32_t i = start; i >= 0 && i < l->state.n; i += dir) {
        if (selectable(&l->state.items[i])) {
            list_select_mods(l, i, modifiers);
            return;
        }
    }
}

void wui_tk_list_select_edge(wui_tk_list *l, int32_t dir) {
    select_edge_mods(l, dir, 0u);
}

static bool activate(wui_tk_list *l, int32_t index, uint32_t modifiers) {
    if (index < 0 || index >= l->state.n || !selectable(&l->state.items[index])) {
        return false;
    }
    uint64_t row = wui_tk_widget_accessibility_id(&l->state.rows[index].widget);
    list_select_mods(l, index, modifiers);
    if (!wui_tk_widget_is_destroyed(&l->widget) && index < l->state.n &&
        wui_tk_widget_accessibility_id(&l->state.rows[index].widget) == row) {
        notify(l, WUI_TK_ACTION_ACTIVATE, index, modifiers);
    }
    return true;
}

static void step_without_wrap(wui_tk_list *l, int32_t dir, uint32_t modifiers) {
    int32_t index = l->state.selected;
    if (index < 0) {
        index = dir > 0 ? -1 : l->state.n;
    }
    for (index += dir; index >= 0 && index < l->state.n; index += dir) {
        if (selectable(&l->state.items[index])) {
            list_select_mods(l, index, modifiers);
            return;
        }
    }
}

static int32_t list_step_mods(wui_tk_list *l, int32_t dir, uint32_t modifiers) {
    if (!l || l->state.n <= 0 || dir == 0) {
        return -1;
    }
    dir = dir > 0 ? 1 : -1;
    int32_t i = l->state.selected;
    if (i < 0) {
        i = dir > 0 ? -1 : 0;
    }
    for (int32_t k = 0; k < l->state.n; k++) {
        i += dir;
        if (i >= l->state.n) {
            i = 0;
        } else if (i < 0) {
            i = l->state.n - 1;
        }
        if (selectable(&l->state.items[i])) {
            list_select_mods(l, i, modifiers);
            return i;
        }
    }
    return -1;
}

/* Row widgets are internal, so the list reveals the selected row itself: an application
   cannot pass a row to wui_tk_widget_scroll_into_view(). A selection-change action handler
   can destroy the list or replace its items, hence the checks after the selection moved. */
static void reveal_selected(wui_tk_list *l) {
    int32_t index = l->state.selected;
    if (!wui_tk_widget_is_destroyed(&l->widget) && index >= 0 && index < l->state.n) {
        (void)wui_tk_widget_scroll_into_view(&l->state.rows[index].widget);
    }
}

static bool list_key(wui_tk_list *l, const wui_tk_key_event *key) {
    switch (key->key) {
    case WUI_TK_UI_KEY_UP:
    case WUI_TK_UI_KEY_DOWN:
        if (key->action == WUI_TK_UI_KEY_RELEASE) {
            return true;
        }
        if (l->state.stop_at_edges) {
            step_without_wrap(l, key->key == WUI_TK_UI_KEY_DOWN ? 1 : -1, key->mods);
        } else {
            list_step_mods(l, key->key == WUI_TK_UI_KEY_DOWN ? 1 : -1, key->mods);
        }
        reveal_selected(l);
        return true;
    case WUI_TK_UI_KEY_HOME:
    case WUI_TK_UI_KEY_END:
        select_edge_mods(l, key->key == WUI_TK_UI_KEY_HOME ? 1 : -1, key->mods);
        reveal_selected(l);
        return true;
    case WUI_TK_UI_KEY_ENTER: {
        if (key->action != WUI_TK_UI_KEY_PRESS) {
            return true;
        }
        int32_t index = l->state.selected;
        if (index < 0 || index >= l->state.n ||
            (l->state.items[index].flags & WUI_TK_LIST_ITEM_SUBMENU) != 0u) {
            return false;
        }
        return activate(l, index, key->mods);
    }
    default:
        return false;
    }
}

static bool list_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_list *l = list_of(widget);
    if (event->kind == WUI_TK_EVENT_KEY) {
        return list_key(l, &event->data.key);
    }
    if (event->kind == WUI_TK_EVENT_CAPTURE_LOST) {
        set_pressed(l, false);
        drop_clear(l);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_DRAG_ENTER ||
        event->kind == WUI_TK_EVENT_DRAG_OVER) {
        drop_at(l, event->data.drag.pos);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_DRAG_LEAVE || event->kind == WUI_TK_EVENT_DROP) {
        drop_clear(l);
        return true;
    }
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    drop_clear(l);
    const wui_tk_pointer_event *p = &event->data.pointer;
    switch (p->kind) {
    case WUI_TK_POINTER_MOTION:
        set_hovered(l, row_at(l, p->pos), p->mods);
        return false;
    case WUI_TK_POINTER_LEAVE:
        set_pressed(l, false);
        set_hovered(l, -1, p->mods);
        return false;
    case WUI_TK_POINTER_PRESS:
        if (p->button != 0u) {
            return false;
        }
        set_hovered(l, row_at(l, p->pos), p->mods);
        if (wui_tk_widget_is_destroyed(widget)) {
            return true;
        }
        if (l->state.hovered >= 0 && l->state.hovered < l->state.n &&
            selectable(&l->state.items[l->state.hovered])) {
            set_pressed(l, true);
            if (l->state.allow_focus) {
                wui_tk_widget_focus(widget);
            }
        } else {
            struct wui_tk_surface *surface = wui_tk_widget_surface(widget);
            if (surface && !wui_tk_surface_has_modal(surface)) {
                wui_tk_surface_focus(surface, NULL);
            }
        }
        return l->state.hovered >= 0;
    case WUI_TK_POINTER_RELEASE:
        if (p->button != 0u) return false;
        set_pressed(l, false);
        return activate(l, l->state.hovered, p->mods);
    default:
        return false;
    }
}

static wui_tk_cursor list_cursor(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    const wui_tk_list *l = list_of(widget);
    (void)pos;
    int32_t index = l->state.hovered;
    if (index < 0 || index >= l->state.n) {
        return WUI_TK_CURSOR_AUTO;
    }
    wui_tk_css_style style_fb;
    const wui_tk_css_style *style = wui_tk_widget_part_ref(
        widget, list_parts()->item[0], WUI_TK_CSS_PSEUDO_HOVER, &style_fb);
    return (style->has_flags & WUI_TK_CSS_HAS_CURSOR) != 0u
        ? (wui_tk_cursor)style->cursor : WUI_TK_CURSOR_ARROW;
}

static void list_destroy(wui_tk_widget *widget) {
    wui_tk_list *l = list_of(widget);
    list_paint_cache_clear(l);
    destroy_rows(l->state.rows, l->state.n);
    for (int32_t i = 0; i < l->state.n; i++) {
        free_item(&l->state.items[i]);
    }
    free(l->state.items);
    l->state.rows = NULL;
    l->state.items = NULL;
    l->state.n = 0;
    l->state.hovered = -1;
    l->state.selected = -1;
    l->state.pressed = false;
}

static bool list_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    (void)widget;
    out->role = WUI_TK_ACCESSIBILITY_ROLE_LIST;
    return true;
}

static const wui_tk_widget_ops LIST_OPS = {
    .name = "list",
    .measure_px = list_measure,
    .layout_px = list_layout,
    .event_px = list_event,
    .cursor_px = list_cursor,
    .paint_px = list_paint,
    .style_changed = list_style_changed,
    .destroy = list_destroy,
    .accessibility = list_accessibility,
    .clip_children = true
};

void wui_tk_list_init(wui_tk_list *l) {
    if (!l) {
        return;
    }
    *l = (wui_tk_list){0};
    l->state.hovered = -1;
    l->state.pressed = false;
    l->state.selected = -1;
    l->state.drop_slot = -1;
    l->state.drop_into = -1;
    l->state.allow_focus = true;
    wui_tk_widget_init(&l->widget, &LIST_OPS, NULL);
    wui_tk_widget_set_focusable(&l->widget, false);
    wui_tk_widget_set_builtin_identity(&l->widget, "menu-list", NULL);
}

wui_tk_widget *wui_tk_list_widget(wui_tk_list *l) {
    return l ? &l->widget : NULL;
}

wui_tk_list *wui_tk_list_of(wui_tk_widget *widget) {
    return widget && widget->ops == &LIST_OPS ? list_of(widget) : NULL;
}

wui_tk_list *wui_tk_list_new(wui_tk_widget *parent) {
    wui_tk_list *widget = malloc(sizeof(*widget));
    if (!widget) {
        return NULL;
    }
    wui_tk_list_init(widget);
    return wui_tk_widget_finish_new(&widget->widget, parent, true) ? widget : NULL;
}

void wui_tk_list_set_focusable(wui_tk_list *l, bool focusable) {
    if (!l) {
        return;
    }
    l->state.allow_focus = focusable;
    wui_tk_widget_set_focusable(&l->widget, focusable && has_selectable_item(l));
}

void wui_tk_list_set_wrap_navigation(wui_tk_list *l, bool wrap) {
    if (!l) {
        return;
    }
    l->state.stop_at_edges = !wrap;
}

static int32_t selected_after_splice(const wui_tk_list *list, const wui_tk_list_item *items,
                                      int32_t count, int32_t index, int32_t removed, int32_t added) {
    int32_t selected = list->state.selected;
    if (selected < index) {
        return selected;
    }
    if (selected - index >= removed) {
        return selected - removed + added;
    }
    const wui_tk_list_item *previous = &list->state.items[selected];
    for (int32_t i = 0; i < count; i++) {
        const char *key = previous->key ? items[i].key : items[i].label;
        const char *old_key = previous->key ? previous->key : previous->label;
        if (key && old_key && selectable(&items[i]) && strcmp(key, old_key) == 0) {
            return i;
        }
    }
    return -1;
}

wui_tk_status wui_tk_list_splice(
    wui_tk_list *list, int32_t index, int32_t remove_count,
    const wui_tk_list_item *items, int32_t add_count) {
    if (!list || list->widget.impl.destroyed || index < 0 || index > list->state.n ||
        remove_count < 0 || remove_count > list->state.n - index || add_count < 0 ||
        (add_count && !items)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!remove_count && !add_count) {
        return WUI_TK_OK;
    }
    int32_t remaining = list->state.n - remove_count;
    if (add_count > INT32_MAX - remaining) {
        return WUI_TK_ERR_OVERFLOW;
    }
    int32_t count = remaining + add_count;
    wui_tk_list_item *next = count ? calloc((size_t)count, sizeof(*next)) : NULL;
    wui_tk_list_row *rows = count ? calloc((size_t)count, sizeof(*rows)) : NULL;
    if (count && (!next || !rows)) {
        free(next);
        free(rows);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    for (int32_t i = 0; i < add_count; i++) {
        if (!copy_item(&next[index + i], &items[i])) {
            for (int32_t j = 0; j <= i; j++) {
                free_item(&next[index + j]);
            }
            free(next);
            free(rows);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }
    for (int32_t i = 0; i < index; i++) {
        next[i] = list->state.items[i];
    }
    for (int32_t i = index + remove_count; i < list->state.n; i++) {
        next[i - remove_count + add_count] = list->state.items[i];
    }

    int32_t selected = selected_after_splice(list, next, count, index, remove_count, add_count);
    wui_tk_widget_storage_enter();
    destroy_rows(list->state.rows, list->state.n);
    for (int32_t i = 0; i < remove_count; i++) {
        free_item(&list->state.items[index + i]);
    }
    free(list->state.items);
    list->state.items = next;
    list->state.rows = rows;
    list->state.n = count;
    list->state.hovered = -1;
    list->state.pressed = false;
    list->state.selected = selected;
    drop_clear(list);
    for (int32_t i = 0; i < count; i++) {
        rows[i].list = list;
        rows[i].index = i;
        wui_tk_widget_init(&rows[i].widget, &ROW_OPS, NULL);
        rows[i].widget.impl.owns_storage = i == 0;
        wui_tk_widget_add_child(&list->widget, &rows[i].widget);
    }
    wui_tk_widget_invalidate(&list->widget);
    wui_tk_widget_set_focusable(&list->widget, list->state.allow_focus && has_selectable_item(list));
    wui_tk_widget_storage_leave();
    return WUI_TK_OK;
}

wui_tk_status wui_tk_list_set_items(wui_tk_list *list, const wui_tk_list_item *items, int32_t n) {
    return wui_tk_list_splice(list, 0, wui_tk_list_count(list), items, n);
}

void wui_tk_list_pin_metrics(wui_tk_list *l, const wui_tk_list *like) {
    if (!l) {
        return;
    }
    if (like && like->state.metrics.valid) {
        l->state.metrics = like->state.metrics;
    }
    l->state.pinned = true;
    wui_tk_widget_invalidate(&l->widget);
}

static bool sanitized_utf8_eq(const char *raw, const char *sanitized) {
    const char *s = sanitized ? sanitized : "";
    size_t s_len = strlen(s);
    if (!raw || !raw[0]) {
        return s_len == 0u;
    }
    size_t r_len = strlen(raw);
    size_t off = 0u;
    size_t used = 0u;
    while (off < r_len) {
        uint32_t cp = 0u;
        int n = wui_tk_utf8_decode_one(wui_tk_str_from(raw + off, r_len - off), &cp);
        if (n <= 0) {
            off++;
            continue;
        }
        if ((size_t)n > s_len - used || memcmp(s + used, raw + off, (size_t)n) != 0) {
            return false;
        }
        used += (size_t)n;
        off += (size_t)n;
    }
    return used == s_len;
}

bool wui_tk_list_has_items(
    const wui_tk_list *l,
    const wui_tk_list_item *items,
    int32_t n) {
    if (!l || (n > 0 && !items) || (n > 0 ? n : 0) != l->state.n) {
        return false;
    }
    for (int32_t i = 0; i < l->state.n; i++) {
        const wui_tk_list_item *shown = &l->state.items[i];
        const wui_tk_list_item *item = &items[i];
        uint32_t flags = item->flags | (item->label ? 0u : WUI_TK_LIST_ITEM_SEPARATOR);
        if (shown->action != item->action || shown->flags != flags ||
            !sanitized_utf8_eq(item->key, shown->key)) {
            return false;
        }
        if (!item->label || !shown->label) {
            if (item->label != shown->label) {
                return false;
            }
            continue;
        }
        if (!sanitized_utf8_eq(item->label, shown->label)) {
            return false;
        }
        if ((flags & WUI_TK_LIST_ITEM_SEPARATOR) != 0u) {
            continue;
        }
        if (!sanitized_utf8_eq(item->shortcut, shown->shortcut)) {
            return false;
        }
    }
    return true;
}

int32_t wui_tk_list_count(const wui_tk_list *l) {
    return l ? l->state.n : 0;
}

const wui_tk_list_item *wui_tk_list_item_at(const wui_tk_list *l, int32_t index) {
    return (l && index >= 0 && index < l->state.n) ? &l->state.items[index] : NULL;
}

int32_t wui_tk_list_selected(const wui_tk_list *l) {
    return l ? l->state.selected : -1;
}

int32_t wui_tk_list_hovered(const wui_tk_list *l) {
    return l ? l->state.hovered : -1;
}

static void list_select_mods(wui_tk_list *l, int32_t index, uint32_t modifiers) {
    if (!l) {
        return;
    }
    if (index < 0 || index >= l->state.n || !selectable(&l->state.items[index])) {
        index = -1;
    }
    if (l->state.selected == index) {
        return;
    }
    l->state.selected = index;
    wui_tk_widget_invalidate_flags(&l->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    notify(l, WUI_TK_ACTION_CHANGE, index, modifiers);
}

void wui_tk_list_select(wui_tk_list *l, int32_t index) {
    list_select_mods(l, index, 0u);
}

int32_t wui_tk_list_step(wui_tk_list *l, int32_t dir) {
    return list_step_mods(l, dir, 0u);
}

wui_tk_rect2i wui_tk_list_item_rect(const wui_tk_list *l, int32_t index) {
    return (l && index >= 0 && index < l->state.n)
        ? l->state.rows[index].widget.bounds : (wui_tk_rect2i){0};
}

int32_t wui_tk_list_label_inset(const wui_tk_list *l) {
    return l ? wui_tk_sat_i32((int64_t)l->state.metrics.edge_pad + l->state.metrics.item_pad.left) : 0;
}

wui_tk_insets2i wui_tk_list_shadow(const wui_tk_list *l) {
    return l ? l->state.metrics.shadow : (wui_tk_insets2i){0};
}

int32_t wui_tk_list_row_height(const wui_tk_list *l) {
    if (!l || !l->state.metrics.valid) {
        return 0;
    }
    const wui_tk_list_metrics *m = &l->state.metrics;
    int32_t row = wui_tk_sat_i32((int64_t)m->line_h + m->item_pad.top + m->item_pad.bottom);
    return row < m->min_h ? m->min_h : row;
}

int32_t wui_tk_list_edge_pad(const wui_tk_list *l) {
    return (l && l->state.metrics.valid) ? l->state.metrics.edge_pad : 0;
}

const wui_tk_drop_indicator *wui_tk_list_drop_indicator(const wui_tk_list *l) {
    return (l && wui_tk_drop_indicator_active(&l->state.drop))
        ? &l->state.drop : NULL;
}

int32_t wui_tk_list_drop_into(const wui_tk_list *l) {
    return l ? l->state.drop_into : -1;
}

int32_t wui_tk_list_drop_slot(const wui_tk_list *l) {
    return l ? l->state.drop_slot : -1;
}
