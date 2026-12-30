/* Retained selectable/linkable/multi-line wrapped label widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/audit.h"
#include "wui_tk/unicode.h"
#include "wui_tk/widgets.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *label_dup(const char *s, size_t len) {
    char *out = (char *)malloc(len + 1u);
    if (out) {
        memcpy(out, s, len + 1u);
    }
    return out;
}

static wui_tk_label *label_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_label, widget);
}

typedef struct label_parts {
    uint32_t epoch;
    wui_tk_part_id selection;
    wui_tk_part_id link;
    wui_tk_part_id focus;
} label_parts;

static label_parts label_parts_cache;

static const label_parts *label_parts_ids(void) {
    uint32_t epoch = wui_tk_part_epoch();
    if (label_parts_cache.epoch != epoch) {
        label_parts_cache.epoch = epoch;
        label_parts_cache.selection = wui_tk_part_intern("label-selection");
        label_parts_cache.link = wui_tk_part_intern("label-link");
        label_parts_cache.focus = wui_tk_part_intern("label-focus");
    }
    return &label_parts_cache;
}

static wui_tk_css_style label_part(const wui_tk_label *label, wui_tk_part_id part) {
    return wui_tk_widget_part(&label->widget, part, wui_tk_widget_style_pseudo(&label->widget));
}

static wui_tk_css_style label_link_part(const wui_tk_label *label) {
    unsigned pseudo = wui_tk_widget_style_pseudo(&label->widget);
    if (label->state.selectable) {
        /* Selectable labels stay hovered across their full bounds, so only the
           text glyphs drive .label-link:hover. */
        pseudo &= ~WUI_TK_CSS_PSEUDO_HOVER;
        if (label->state.link_hovered && !wui_tk_widget_is_disabled(&label->widget)) {
            pseudo |= WUI_TK_CSS_PSEUDO_HOVER;
        }
    }
    return wui_tk_widget_part(&label->widget, label_parts_ids()->link, pseudo);
}

typedef struct label_scan {
    const wui_tk_ui_font *font;
    const char *text;
    size_t len;
    size_t off;
    size_t end;
    size_t next;
    int32_t cap;
    wui_tk_label_wrap wrap;
    bool segment;
    bool done;
} label_scan;

typedef struct label_iter {
    const wui_tk_label_lines *lines;
    size_t index;
} label_iter;

static wui_tk_ui_font label_font(const wui_tk_label *label) {
    wui_tk_ui_font font;
    wui_tk_widget_font(&label->widget, NULL, 0u, &font);
    return font;
}

/* Fits a prefix of rest within cap without shaping or scanning the entire remainder of a
 * long paragraph on every wrapped line. */
static size_t fit_bounded_prefix(
    const wui_tk_ui_font *font,
    wui_tk_str rest,
    int32_t cap,
    int32_t *out_used,
    size_t *out_probe) {
    if (rest.len <= 256u || cap <= 0) {
        if (out_probe) {
            *out_probe = rest.len;
        }
        return wui_tk_ui_text_fit(font, rest, cap, out_used);
    }
    size_t probe = 256u;
    if (!font->session) {
        if (font->grid.advance > 0) {
            size_t cells = (size_t)(cap / font->grid.advance);
            probe = cells > (SIZE_MAX - 64u) / 4u ? rest.len : cells * 4u + 64u;
        }
    } else {
        double cw = font->style.size_px > 2.0f ? (double)font->style.size_px * 0.25 : 1.0;
        double est = (double)cap / cw + 64.0;
        probe = est >= (double)rest.len ? rest.len : (size_t)est;
    }
    if (probe < 256u) {
        probe = 256u;
    }
    if (probe > rest.len) {
        probe = rest.len;
    }
    for (;;) {
        size_t chunk = probe;
        if (chunk < rest.len) {
            chunk = wui_tk_utf8_cluster_next(
                rest, wui_tk_utf8_clamp_boundary(rest, chunk), NULL);
            size_t limit = rest.len - chunk < 64u ? rest.len : chunk + 64u;
            while (chunk < limit && (unsigned char)rest.data[chunk] > ' ') {
                chunk++;
            }
            if (chunk < rest.len) {
                chunk = wui_tk_utf8_cluster_next(
                    rest, wui_tk_utf8_clamp_boundary(rest, chunk), NULL);
            }
        }
        size_t fit = wui_tk_ui_text_fit(font, wui_tk_str_from(rest.data, chunk), cap, out_used);
        if (chunk >= rest.len || fit < chunk) {
            if (out_probe) {
                *out_probe = chunk;
            }
            return fit;
        }
        probe = chunk > rest.len / 2u ? rest.len : chunk * 2u;
    }
}

static bool scan_line(label_scan *it, wui_tk_label_line *line) {
    if (it->done) {
        return false;
    }
    const char *text = it->text;
    size_t len = it->len;
    if (!it->segment) {
        const char *nl = (const char *)memchr(text + it->off, '\n', len - it->off);
        it->end = nl ? (size_t)(nl - text) : len;
        it->next = nl ? it->end + 1u : len;
        if (nl && it->end > it->off && text[it->end - 1u] == '\r') {
            it->end--;
        }
        it->segment = true;
    }
    *line = (wui_tk_label_line){ .start = (unsigned)it->off, .paint_width = -1 };
    wui_tk_str rest = wui_tk_str_from(text + it->off, it->end - it->off);
    int32_t used = 0;
    size_t probe_len = rest.len;
    size_t pos = it->off + fit_bounded_prefix(it->font, rest, it->cap, &used, &probe_len);
    wui_tk_label_wrap wrap = it->wrap;
    if (pos < it->end && wrap == WUI_TK_LABEL_WRAP_WORD) {
        size_t wrap_at = wui_tk_utf8_break_before(
            wui_tk_str_from(text, it->end), it->off, pos);
        if (wrap_at > it->off) {
            pos = wrap_at;
            used = wui_tk_ui_text_width(it->font, wui_tk_str_from(text + it->off, pos - it->off));
        }
    }
    if (pos < it->end && wrap == WUI_TK_LABEL_ELLIPSIS) {
        int32_t ellipsis = 0;
        wui_tk_str ell_src = wui_tk_str_from(rest.data, probe_len);
        pos = it->off + wui_tk_ui_text_fit_ellipsis(it->font, ell_src, it->cap, &used, &ellipsis);
        line->ellipsis = ellipsis;
    } else if (pos == it->off && pos < it->end && wrap <= WUI_TK_LABEL_WRAP_CHAR) {
        pos = wui_tk_utf8_cluster_next(wui_tk_str_from(text, it->end), pos, NULL);
        used = wui_tk_ui_text_width(it->font, wui_tk_str_from(text + it->off, pos - it->off));
    }
    line->len = (unsigned)(pos - it->off);
    line->width = used;
    if (pos == it->end || wrap >= WUI_TK_LABEL_CLIP) {
        it->done = (it->next == len) && (it->end == len || text[len - 1u] != '\n');
        it->off = it->next;
        it->segment = false;
    } else {
        it->off = pos;
    }
    return true;
}

static wui_tk_rect2i content_rect(const wui_tk_label *label, wui_tk_vec2i size) {
    wui_tk_rect2i fill = wui_tk_rect2i_apply_insets(
        wui_tk_rect2i_make(0, 0, size.x, size.y),
        wui_tk_widget_border_insets(&label->widget));
    return wui_tk_rect2i_apply_insets(
        fill,
        wui_tk_css_ctx_insets(&label->widget.style_scale, label->widget.style.padding, 0));
}

static bool lines_reserve(wui_tk_label_lines *lines, size_t count) {
    if (count <= lines->capacity) {
        return true;
    }
    if (count > SIZE_MAX / sizeof(*lines->items)) {
        return false;
    }
    size_t capacity = lines->capacity ? lines->capacity : 8u;
    while (capacity < count) {
        if (capacity > SIZE_MAX / 2u / sizeof(*lines->items)) {
            capacity = count;
            break;
        }
        capacity *= 2u;
    }
    wui_tk_label_line *items = (wui_tk_label_line *)realloc(
        lines->items, capacity * sizeof(*items));
    if (!items) {
        return false;
    }
    lines->items = items;
    lines->capacity = capacity;
    return true;
}

static const wui_tk_label_lines *lines_for(
    const wui_tk_label *label,
    const wui_tk_ui_font *font,
    int32_t width) {
    wui_tk_label_lines *lines = &((wui_tk_label *)label)->state.lines;
    if (lines->items && lines->text_gen == label->state.text_gen &&
        lines->width == width && lines->font_key == font->key &&
        lines->wrap == label->state.wrap) {
        return lines;
    }
    lines->count = 0u;
    label_scan scan = {
        .font = font,
        .text = wui_tk_label_text(label),
        .len = label->state.len,
        .cap = width > 0 ? width : 0,
        .wrap = (wui_tk_label_wrap)label->state.wrap
    };
    wui_tk_label_line line = {0};
    while (scan_line(&scan, &line)) {
        if (!lines_reserve(lines, lines->count + 1u)) {
            free(lines->items);
            *lines = (wui_tk_label_lines){0};
            return lines;
        }
        lines->items[lines->count++] = line;
    }
    lines->text_gen = label->state.text_gen;
    lines->width = width;
    lines->font_key = font->key;
    lines->wrap = label->state.wrap;
    return lines;
}

static label_iter line_iter(const wui_tk_label *label, const wui_tk_ui_font *font, int32_t width) {
    return (label_iter){ .lines = lines_for(label, font, width), .index = 0u };
}

static bool next_line(label_iter *it, wui_tk_label_line *line) {
    if (!it->lines || it->index >= it->lines->count) {
        return false;
    }
    *line = it->lines->items[it->index++];
    return true;
}

static wui_tk_vec2i label_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_label *label = label_of(widget);
    wui_tk_ui_font font = label_font(label);
    wui_tk_vec2i pad = wui_tk_insets2i_extent(
        wui_tk_css_ctx_insets(&widget->style_scale, widget->style.padding, 0));
    wui_tk_vec2i border = wui_tk_insets2i_extent(wui_tk_widget_border_insets(widget));
    wui_tk_vec2i chrome = wui_tk_vec2i_make(
        wui_tk_sat_i32((int64_t)pad.x + border.x),
        wui_tk_sat_i32((int64_t)pad.y + border.y));
    int32_t content_w = wui_tk_sat_i32((int64_t)constraints.max.x - chrome.x);
    label_iter it = line_iter(label, &font, content_w);
    wui_tk_label_line line = {0};
    int32_t widest = 0;
    int64_t lines = 0;
    while (next_line(&it, &line)) {
        int32_t width = wui_tk_sat_i32((int64_t)line.width + line.ellipsis);
        if (width > widest) widest = width;
        lines++;
    }
    return wui_tk_constraints_clamp(
        constraints,
        wui_tk_vec2i_make(
            wui_tk_sat_i32((int64_t)widest + chrome.x),
            wui_tk_sat_i32(lines * font.line_h + chrome.y)));
}

static wui_tk_rect2i line_rect_offset(
    const wui_tk_label *label,
    const wui_tk_ui_font *font,
    wui_tk_rect2i content,
    const wui_tk_label_line *line,
    int32_t row,
    float *acenter_y_offset) {
    int32_t width = wui_tk_sat_i32((int64_t)line->width + line->ellipsis);
    int32_t free_w = content.width > width ? content.width - width : 0;
    int32_t dx = label->state.align == WUI_TK_LABEL_CENTER ? free_w / 2
               : label->state.align == WUI_TK_LABEL_RIGHT  ? free_w : 0;
    if (acenter_y_offset) {
        *acenter_y_offset = 0.0f;
    }
    int32_t y = wui_tk_sat_i32((int64_t)content.y + (int64_t)row * font->line_h);
    if (row == 0 && lines_for(label, font, content.width)->count == 1u) {
        y = wui_tk_ui_text_center_y_offset(font, content.y, content.height, true, acenter_y_offset);
    }
    return wui_tk_rect2i_make(wui_tk_sat_i32((int64_t)content.x + dx), y, width, font->line_h);
}

static wui_tk_rect2i line_rect(
    const wui_tk_label *label,
    const wui_tk_ui_font *font,
    wui_tk_rect2i content,
    const wui_tk_label_line *line,
    int32_t row) {
    return line_rect_offset(label, font, content, line, row, NULL);
}

bool wui_tk_label_selection(const wui_tk_label *label, size_t *start, size_t *end) {
    if (!label) {
        return false;
    }
    return wui_tk_text_select_range(&label->state.select, start, end);
}

static void paint_span(
    const wui_tk_label *label,
    const wui_tk_ui_font *font,
    wui_tk_paint_context *paint,
    wui_tk_rect2i rect,
    size_t start,
    size_t end,
    wui_tk_color color,
    float y_off) {
    if (start >= end) {
        return;
    }
    wui_tk_str span = wui_tk_str_from(wui_tk_label_text(label) + start, end - start);
    rect.width = wui_tk_ui_text_width(font, span);
    wui_tk_ui_text_draw_offset(font, paint->scene, rect, color, span, y_off);
}

static void paint_line(
    const wui_tk_label *label,
    const wui_tk_ui_font *font,
    wui_tk_paint_context *paint,
    wui_tk_rect2i rect,
    wui_tk_label_line *line,
    wui_tk_color color,
    float y_off) {
    wui_tk_str text = wui_tk_str_from(wui_tk_label_text(label) + line->start, line->len);
    float opacity = wui_tk_css_effective_opacity(&label->widget.style);
    size_t lo = 0u, hi = 0u, end = line->start + line->len;
    bool selected = wui_tk_label_selection(label, &lo, &hi) && hi > line->start && lo < end;
    if (selected) {
        if (lo < line->start) lo = line->start;
        if (hi > end) hi = end;
        int32_t before = wui_tk_ui_text_caret_x(font, text, lo - line->start);
        int32_t after = hi == end ? line->width : wui_tk_ui_text_caret_x(font, text, hi - line->start);
        int32_t width = after > before ? after - before : 0;
        wui_tk_rect2i selection = rect;
        selection.x = wui_tk_sat_i32((int64_t)selection.x + before);
        selection.width = width;
        wui_tk_css_style sel = label_part(label, label_parts_ids()->selection);
        float sel_opacity = opacity * wui_tk_css_effective_opacity(&sel);
        wui_tk_color bg = wui_tk_color_opacity(
            (sel.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u ? sel.bg_color : (wui_tk_color){0},
            sel_opacity);
        wui_tk_color fg = (sel.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
            ? wui_tk_color_opacity(sel.text_color, sel_opacity) : color;
        wui_tk_paint_rect(paint, selection, bg);
        paint_span(label, font, paint, rect, line->start, lo, color, y_off);
        paint_span(label, font, paint, selection, lo, hi, fg, y_off);
        wui_tk_rect2i tail = rect;
        tail.x = wui_tk_sat_i32((int64_t)tail.x + after);
        paint_span(label, font, paint, tail, hi, end, color, y_off);
    } else if (text.len) {
        /* Kerning at a wrap can change the isolated span's width. Keep
         * its measured width separate from the advance used for fitting. */
        if (line->paint_width < 0) {
            line->paint_width = wui_tk_ui_text_width(font, text);
        }
        wui_tk_rect2i span = rect;
        span.width = line->paint_width;
        wui_tk_ui_text_draw_offset(font, paint->scene, span, color, text, y_off);
    }
    if (line->ellipsis > 0) {
        wui_tk_rect2i marker = rect;
        marker.x = wui_tk_sat_i32((int64_t)marker.x + line->width);
        marker.width = line->ellipsis;
        wui_tk_ui_text_draw_offset(
            font, paint->scene, marker, color, wui_tk_str_from("\xE2\x80\xA6", 3u), y_off);
    }
    if (label->state.link && rect.width > 0) {
        wui_tk_css_style link = label_link_part(label);
        int32_t thickness = wui_tk_css_resolve_int(
            link.border_width, 0.0f, 1.0f, &label->widget.style_scale, true);
        thickness = wui_tk_clamp_i32(thickness, 0, rect.height);
        wui_tk_rect2i underline = rect;
        underline.y = wui_tk_sat_i32((int64_t)underline.y + rect.height - thickness);
        underline.height = thickness;
        if (thickness > 0) {
            wui_tk_paint_rect(paint, underline, color);
        }
    }
}

static void label_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_label *label = label_of(widget);
    wui_tk_rect2i bounds = wui_tk_paint_bounds(paint);
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(&widget->style, &widget->style_scale);
    if (!wui_tk_paint_box(paint, bounds, &box, NULL)) {
        return;
    }
    wui_tk_rect2i content = content_rect(label, wui_tk_rect2i_size(bounds));
    wui_tk_ui_font font = label_font(label);
    if (content.width <= 0 || content.height < font.line_h || label->state.len == 0u) {
        return;
    }
    float opacity = wui_tk_css_effective_opacity(&widget->style);
    wui_tk_color color = (widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? widget->style.text_color : (wui_tk_color){0};
    if (label->state.link) {
        wui_tk_css_style link = label_link_part(label);
        if ((link.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u) {
            color = link.text_color;
        }
        opacity *= wui_tk_css_effective_opacity(&link);
    }
    color = wui_tk_color_opacity(color, opacity);
    /* Only lines that fit the content get painted, so the clip trims fitted text sideways and
     * leaves room above and below for glyph ink that a face draws outside its line box. */
    wui_tk_rect2i clip = content;
    clip.y = wui_tk_sat_i32((int64_t)content.y - font.line_h);
    clip.height = wui_tk_sat_i32((int64_t)content.height + 2 * (int64_t)font.line_h);
    if (!wui_tk_paint_push_clip(paint, clip)) {
        return;
    }
    const wui_tk_label_lines *lines = lines_for(label, &font, content.width);
    for (size_t row = 0; row < lines->count; ++row) {
        wui_tk_label_line *line = &lines->items[row];
        float y_off = 0.0f;
        wui_tk_rect2i rect = line_rect_offset(label, &font, content, line, (int32_t)row, &y_off);
        if ((int64_t)rect.y + rect.height > (int64_t)content.y + content.height) {
            break;
        }
        paint_line(label, &font, paint, rect, line, color, y_off);
    }
    wui_tk_paint_pop_clip(paint);
    if (!wui_tk_widget_is_disabled(&label->widget) && wui_tk_widget_focus_visible(widget)) {
        wui_tk_css_style fs = label_part(label, label_parts_ids()->focus);
        wui_tk_color focus = wui_tk_color_opacity(
            (fs.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u ? fs.border_color : (wui_tk_color){0},
            wui_tk_css_effective_opacity(&widget->style) * wui_tk_css_effective_opacity(&fs));
        int32_t edge = wui_tk_css_resolve_int(
            fs.border_width, 0.0f, 1.0f, &widget->style_scale, true);
        wui_tk_paint_rect_stroke(paint, bounds, edge, focus);
    }
}

static void label_parts_cb(const wui_tk_widget *widget, wui_tk_debug_parts *parts) {
    const wui_tk_label *label = label_of(widget);
    wui_tk_rect2i content = content_rect(label, wui_tk_rect2i_size(widget->bounds));
    wui_tk_debug_part(parts, "content", -1, wui_tk_widget_rect_to_surface(widget, content));
    if (label->state.selectable) {
        wui_tk_debug_part(parts, "selection-area", -1, widget->bounds);
    }
    wui_tk_ui_font font = label_font(label);
    if (content.width <= 0 || content.height < font.line_h) {
        return;
    }
    label_iter it = line_iter(label, &font, content.width);
    wui_tk_label_line line = {0};
    int32_t row = 0;
    while (next_line(&it, &line)) {
        wui_tk_rect2i rect = line_rect(label, &font, content, &line, row);
        if ((int64_t)rect.y + rect.height > (int64_t)content.y + content.height) {
            break;
        }
        wui_tk_debug_part(
            parts, "text-line", row++,
            wui_tk_widget_rect_to_surface(widget, wui_tk_rect2i_intersect(rect, content)));
    }
}

static size_t offset_at(const wui_tk_label *label, wui_tk_vec2i pos) {
    wui_tk_rect2i content = content_rect(label, wui_tk_rect2i_size(label->widget.bounds));
    wui_tk_ui_font font = label_font(label);
    label_iter it = line_iter(label, &font, content.width);
    wui_tk_label_line line = {0};
    int32_t row = 0;
    while (next_line(&it, &line)) {
        wui_tk_rect2i rect = line_rect(label, &font, content, &line, row++);
        if (pos.y >= (int64_t)rect.y + rect.height) {
            continue;
        }
        const char *text = wui_tk_label_text(label) + line.start;
        return line.start + wui_tk_ui_text_offset_at(
            &font,
            wui_tk_str_from(text, line.len),
            wui_tk_sat_i32((int64_t)pos.x - rect.x));
    }
    return label->state.len;
}

static bool text_hit(const wui_tk_label *label, wui_tk_vec2i surface) {
    wui_tk_vec2i pos = wui_tk_widget_to_local(&label->widget, surface);
    wui_tk_rect2i content = content_rect(label, wui_tk_rect2i_size(label->widget.bounds));
    wui_tk_ui_font font = label_font(label);
    label_iter it = line_iter(label, &font, content.width);
    wui_tk_label_line line = {0};
    int32_t row = 0;
    while (next_line(&it, &line)) {
        wui_tk_rect2i rect = line_rect(label, &font, content, &line, row++);
        if ((int64_t)rect.y + rect.height > (int64_t)content.y + content.height) {
            break;
        }
        if (wui_tk_rect2i_contains(wui_tk_rect2i_intersect(rect, content), pos)) {
            return true;
        }
    }
    return false;
}

static bool label_hit_test(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    const wui_tk_label *label = label_of(widget);
    if (!wui_tk_rect2i_contains(widget->bounds, pos)) {
        return false;
    }
    if (label->state.link && !label->state.selectable) {
        return text_hit(label, pos);
    }
    bool custom_cursor = (widget->style.has_flags & WUI_TK_CSS_HAS_CURSOR) != 0u &&
                         widget->style.cursor != WUI_TK_CURSOR_AUTO;
    /* Plain labels pass pointer hits through like decorative icons unless they
       expose selection, a link, an explicit event handler, or a CSS cursor. */
    return label->state.selectable || widget->impl.event_fn != NULL || custom_cursor;
}

static void update_pseudo(wui_tk_label *label) {
    unsigned pseudo = label->widget.impl.style_pseudo &
                      (WUI_TK_CSS_PSEUDO_HOVER | WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE);
    if (label->state.select.pressed) pseudo |= WUI_TK_CSS_PSEUDO_ACTIVE;
    if (wui_tk_widget_has_focus(&label->widget)) pseudo |= WUI_TK_CSS_PSEUDO_FOCUS;
    wui_tk_widget_set_style_pseudo(&label->widget, pseudo);
}

static void activate(wui_tk_label *label, uint32_t modifiers) {
    wui_tk_action act = {0};
    act.kind = WUI_TK_ACTION_ACTIVATE;
    act.id = label->state.action_id;
    act.index = -1;
    act.modifiers = modifiers;
    bool handled = wui_tk_widget_notify(&label->widget, act);
    if (!handled && !wui_tk_widget_is_destroyed(&label->widget) && label->state.link) {
        wui_tk_surface_open_url(wui_tk_widget_surface(&label->widget), label->state.link);
    }
}

static bool label_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    const wui_tk_label *label = label_of(widget);
    const char *text = wui_tk_label_text(label);
    out->role = label->state.link ? WUI_TK_ACCESSIBILITY_ROLE_LINK
                                  : WUI_TK_ACCESSIBILITY_ROLE_LABEL;
    out->name = text[0] ? text : NULL;
    if (wui_tk_widget_is_disabled(&label->widget)) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_DISABLED;
    }
    if (!wui_tk_widget_is_disabled(&label->widget) && label->state.link) {
        out->actions |= WUI_TK_ACCESSIBILITY_ACTION_INVOKE;
    }
    if (!wui_tk_widget_is_disabled(&label->widget) && label->state.selectable) {
        out->value = text;
        out->actions |= WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION;
        wui_tk_text_select_range(&label->state.select, &out->selection_start, &out->selection_end);
        out->caret_offset = label->state.select.caret;
    }
    return true;
}

static bool label_accessibility_action(
    wui_tk_widget *widget,
    uint64_t node_id,
    const wui_tk_accessibility_action_request *request) {
    wui_tk_label *label = label_of(widget);
    if (node_id != wui_tk_widget_accessibility_id(widget) || wui_tk_widget_is_disabled(&label->widget)) {
        return false;
    }
    if (request->action == WUI_TK_ACCESSIBILITY_ACTION_INVOKE && label->state.link) {
        activate(label, 0u);
        return true;
    }
    if (request->action == WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION && label->state.selectable) {
        wui_tk_text_select_apply(
            &label->state.select, wui_tk_label_text(label), label->state.len,
            request->selection_start, request->selection_end, request->caret_offset);
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        return true;
    }
    return false;
}

static bool label_edit(wui_tk_label *label, wui_tk_edit_command command, bool extend) {
    if (command == WUI_TK_EDIT_NONE) {
        return false;
    }
    switch (command) {
    case WUI_TK_EDIT_COPY:
        return label->state.selectable && wui_tk_label_copy_selection(label);
    case WUI_TK_EDIT_SELECT_ALL:
        if (!label->state.selectable) {
            return false;
        }
        wui_tk_label_select_all(label);
        return true;
    case WUI_TK_EDIT_START:
    case WUI_TK_EDIT_END:
    case WUI_TK_EDIT_LEFT:
    case WUI_TK_EDIT_RIGHT:
        if (!label->state.selectable) {
            return false;
        }
        break;
    default:
        return false;
    }
    switch (command) {
    case WUI_TK_EDIT_START:
    case WUI_TK_EDIT_END:
        wui_tk_text_select_to(
            &label->state.select,
            command == WUI_TK_EDIT_START ? 0u : label->state.len,
            extend);
        break;
    default:
        wui_tk_text_select_move(
            &label->state.select, wui_tk_label_text(label),
            label->state.len, WUI_TK_EDIT_CHARACTER,
            command == WUI_TK_EDIT_LEFT, extend);
        break;
    }
    wui_tk_widget_invalidate_flags(&label->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return true;
}

static bool label_key(wui_tk_label *label, const wui_tk_key_event *key) {
    bool shift = (key->mods & WUI_TK_UI_MOD_SHIFT) != 0u;
    bool key_only = (key->mods & (WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_SUPER)) == 0u;
    if (label_edit(label, (wui_tk_edit_command)key->edit_command, shift)) {
        return true;
    }
    if (label->state.selectable) {
        switch (key->key) {
        case WUI_TK_UI_KEY_LEFT:
        case WUI_TK_UI_KEY_RIGHT:
            wui_tk_text_select_move(
                &label->state.select, wui_tk_label_text(label),
                label->state.len, (wui_tk_edit_unit)key->edit_unit,
                key->key == WUI_TK_UI_KEY_LEFT, shift);
            wui_tk_widget_invalidate_flags(&label->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
            return true;
        case WUI_TK_UI_KEY_HOME:
            wui_tk_text_select_to(&label->state.select, 0u, shift);
            wui_tk_widget_invalidate_flags(&label->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
            return true;
        case WUI_TK_UI_KEY_END:
            wui_tk_text_select_to(&label->state.select, label->state.len, shift);
            wui_tk_widget_invalidate_flags(&label->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
            return true;
        case WUI_TK_UI_KEY_ESCAPE:
            wui_tk_label_clear_selection(label);
            return true;
        default:
            break;
        }
    }
    if (label->state.link && key_only &&
        (key->key == WUI_TK_UI_KEY_ENTER || (key->key == WUI_TK_UI_KEY_CHAR && key->text == ' '))) {
        if (key->action == WUI_TK_UI_KEY_PRESS) {
            activate(label, key->mods);
        }
        return true;
    }
    return false;
}

static bool label_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_label *label = label_of(widget);
    if (event->kind == WUI_TK_EVENT_CAPTURE_LOST || event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        wui_tk_text_select_end(&label->state.select);
        wui_tk_widget_release_pointer(widget);
        if (event->kind == WUI_TK_EVENT_FOCUS_OUT) {
            wui_tk_label_clear_selection(label);
        }
        update_pseudo(label);
        return false;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_IN) {
        update_pseudo(label);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_SHORTCUT) {
        return label_edit(label, (wui_tk_edit_command)event->data.shortcut.edit, false);
    }
    if (event->kind == WUI_TK_EVENT_KEY) {
        return label_key(label, &event->data.key);
    }
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    const wui_tk_pointer_event *p = &event->data.pointer;
    if (label->state.link && label->state.selectable &&
        (p->kind == WUI_TK_POINTER_LEAVE || p->kind == WUI_TK_POINTER_MOTION)) {
        bool hovered = p->kind == WUI_TK_POINTER_MOTION &&
                       !wui_tk_widget_is_disabled(widget) &&
                       text_hit(label, p->pos);
        if (hovered != label->state.link_hovered) {
            label->state.link_hovered = hovered;
            wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        }
    }
    if (p->kind == WUI_TK_POINTER_PRESS) {
        if (p->button != 0u || (!label->state.selectable && !label->state.link) ||
            !wui_tk_rect2i_contains(widget->bounds, p->pos) ||
            (!label->state.selectable && !text_hit(label, p->pos))) {
            return false;
        }
        wui_tk_widget_focus(widget);
        wui_tk_widget_capture_pointer(widget);
        const char *text = wui_tk_label_text(label);
        wui_tk_text_select_click click = {
            .pos = p->pos,
            .time_ms = event->time_ms,
            .offset = offset_at(label, wui_tk_widget_to_local(widget, p->pos)),
            .interval_ms = wui_tk_surface_double_click_interval_ms(wui_tk_widget_surface(widget)),
            .threshold_px = wui_tk_px(widget->style_scale.dpi_scale, WUI_TK_TEXT_SELECT_DRAG_PX),
            .mods = p->mods,
            .clicks = p->clicks,
            .selects = label->state.selectable,
            .multiline = label->state.len > 0u && memchr(text, '\n', label->state.len) != NULL
        };
        wui_tk_text_select_press(
            &label->state.select, text, label->state.len, &click);
        update_pseudo(label);
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        return true;
    }
    if (p->kind == WUI_TK_POINTER_MOTION && label->state.select.pressed) {
        if (wui_tk_text_select_drag(
                &label->state.select, wui_tk_label_text(label), label->state.len,
                offset_at(label, wui_tk_widget_to_local(widget, p->pos)),
                p->pos,
                wui_tk_px(widget->style_scale.dpi_scale, WUI_TK_TEXT_SELECT_DRAG_PX))) {
            wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        }
        return true;
    }
    if (p->kind == WUI_TK_POINTER_RELEASE && p->button == 0u && label->state.select.pressed) {
        bool open = label->state.link && !label->state.select.dragged &&
                    label->state.select.clicks == 1u &&
                    !wui_tk_label_selection(label, NULL, NULL) && text_hit(label, p->pos);
        wui_tk_text_select_release(&label->state.select);
        wui_tk_widget_release_pointer(widget);
        update_pseudo(label);
        if (open) {
            activate(label, p->mods);
        }
        return true;
    }
    return false;
}

static wui_tk_cursor label_cursor(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    const wui_tk_label *label = label_of(widget);
    if ((widget->style.has_flags & WUI_TK_CSS_HAS_CURSOR) != 0u &&
        widget->style.cursor != WUI_TK_CURSOR_AUTO) {
        return (wui_tk_cursor)widget->style.cursor;
    }
    if (wui_tk_widget_is_disabled(&label->widget)) return WUI_TK_CURSOR_ARROW;
    if (label->state.link && text_hit(label, pos)) return WUI_TK_CURSOR_HAND;
    return label->state.selectable ? WUI_TK_CURSOR_TEXT_INPUT : WUI_TK_CURSOR_AUTO;
}

static void label_destroy(wui_tk_widget *widget) {
    wui_tk_label *label = label_of(widget);
    free(label->state.lines.items);
    label->state.lines = (wui_tk_label_lines){0};
    free(label->state.text);
    free(label->state.link);
    label->state.text = NULL;
    label->state.link = NULL;
    label->state.len = 0u;
    wui_tk_text_select_clear(&label->state.select);
}

static void label_cancel_interaction(wui_tk_widget *widget) {
    wui_tk_label *label = label_of(widget);
    if (label->state.link_hovered) {
        label->state.link_hovered = false;
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
    wui_tk_text_select_end(&label->state.select);
    update_pseudo(label);
}

static const wui_tk_widget_ops LABEL_OPS = {
    .cancel_interaction = label_cancel_interaction,
    .name = "label",
    .width_sensitive = true,
    .measure_px = label_measure,
    .event_px = label_event,
    .hit_test_px = label_hit_test,
    .paint_px = label_paint,
    .cursor_px = label_cursor,
    .debug_parts = label_parts_cb,
    .destroy = label_destroy,
    .accessibility = label_accessibility,
    .accessibility_action = label_accessibility_action
};

bool wui_tk_label_observes_pseudo(
    const wui_tk_widget *widget,
    const wui_tk_css_sheet *sheet,
    uint32_t pseudo_mask) {
    if (!widget || widget->ops != &LABEL_OPS || !sheet || pseudo_mask == 0u) {
        return false;
    }
    const wui_tk_label *label = label_of(widget);
    if (label->state.link) {
        uint32_t link_mask = label->state.selectable
            ? (pseudo_mask & ~WUI_TK_CSS_PSEUDO_HOVER)
            : pseudo_mask;
        if (link_mask != 0u) {
            wui_tk_css_element part = { .class_name = WUI_TK_LIT("label-link") };
            if (wui_tk_css_sheet_has_pseudo(sheet, &part, link_mask)) {
                return true;
            }
        }
    }
    if (label->state.selectable && wui_tk_label_selection(label, NULL, NULL)) {
        wui_tk_css_element part = { .class_name = WUI_TK_LIT("label-selection") };
        if (wui_tk_css_sheet_has_pseudo(sheet, &part, pseudo_mask)) {
            return true;
        }
    }
    if (wui_tk_widget_focus_visible(widget) ||
        (pseudo_mask & WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE) != 0u) {
        wui_tk_css_element part = { .class_name = WUI_TK_LIT("label-focus") };
        if (wui_tk_css_sheet_has_pseudo(sheet, &part, pseudo_mask)) {
            return true;
        }
    }
    return false;
}

static void label_ensure_init(wui_tk_label *label) {
    if (!label || label->widget.ops) {
        return;
    }
    wui_tk_widget_init(&label->widget, &LABEL_OPS, NULL);
    wui_tk_widget_set_builtin_identity(&label->widget, "label", "label");
}

void wui_tk_label_init(wui_tk_label *label) {
    if (!label) {
        return;
    }
    *label = (wui_tk_label){0};
    label_ensure_init(label);
}

wui_tk_widget *wui_tk_label_widget(wui_tk_label *label) {
    return label ? &label->widget : NULL;
}

wui_tk_label *wui_tk_label_new(wui_tk_widget *parent, const char *text) {
    wui_tk_label *label = malloc(sizeof(*label));
    if (!label) {
        return NULL;
    }
    wui_tk_label_init(label);
    bool initialized = wui_tk_label_set_text(label, text) == WUI_TK_OK;
    return wui_tk_widget_finish_new(&label->widget, parent, initialized) ? label : NULL;
}

/* A counter often changes without changing its measured size. Require a
 * complete, unwrapped line at the actual content width. The same number of
 * characters can have different advances in a proportional font. */
static bool label_fits_line(const wui_tk_label *label, size_t len) {
    const wui_tk_label_lines *lines = &label->state.lines;
    if (!len || len > 256 || lines->count != 1 || lines->text_gen != label->state.text_gen ||
        lines->wrap != label->state.wrap || lines->items[0].len != label->state.len ||
        lines->items[0].width > lines->width || !label->widget.impl.surface ||
        wui_tk_widget_needs_layout(&label->widget)) {
        return false;
    }
    return lines->width == content_rect(label, wui_tk_rect2i_size(label->widget.bounds)).width;
}

static bool same_line_size(const wui_tk_label *label, int32_t old_width) {
    const wui_tk_label_lines *lines = &label->state.lines;
    if (lines->count != 1 || lines->items[0].len != label->state.len) {
        return false;
    }
    int32_t width = lines->items[0].width;
    if (width == old_width) {
        return true;
    }
    /* A definite minimum can reserve space for a changing counter. A zero
     * basis excludes percentages, which depend on the parent's width. */
    const wui_tk_widget *widget = &label->widget;
    return width <= lines->width && widget->bounds.width <= wui_tk_css_value_resolve(
        widget->style.min_width, 0.0f, 0.0f, &widget->style_scale);
}

wui_tk_status wui_tk_label_set_text(wui_tk_label *label, const char *text) {
    if (!label || label->widget.impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    label_ensure_init(label);
    if (!text) {
        text = "";
    }
    size_t len = strlen(text);
    if (len > (size_t)INT_MAX) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (len == label->state.len && memcmp(wui_tk_label_text(label), text, len) == 0) {
        return WUI_TK_OK;
    }
    bool same_line = label_fits_line(label, len);
    if (len && len == label->state.len) {
        memcpy(label->state.text, text, len);
    } else {
        char *copy = len > 0u ? label_dup(text, len) : NULL;
        if (len > 0u && !copy) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        free(label->state.text);
        label->state.text = copy;
        label->state.len = len;
    }
    label->state.text_gen++;
    label->state.link_hovered = false;
    wui_tk_text_select_clear(&label->state.select);
    wui_tk_widget_release_pointer(&label->widget);
    update_pseudo(label);
    if (same_line) {
        const wui_tk_label_lines *lines = &label->state.lines;
        wui_tk_ui_font font = label_font(label);
        if (lines->font_key == font.key) {
            int32_t width = lines->items[0].width;
            lines_for(label, &font, lines->width);
            if (same_line_size(label, width)) {
                /* A future narrower layout can break the new text differently. */
                wui_tk_widget_forget_measurements(&label->widget);
                wui_tk_widget_invalidate_flags(&label->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
                return WUI_TK_OK;
            }
        }
    }
    wui_tk_widget_invalidate(&label->widget);
    return WUI_TK_OK;
}

const char *wui_tk_label_text(const wui_tk_label *label) {
    return (label && label->state.text) ? label->state.text : "";
}

wui_tk_status wui_tk_label_set_textf(wui_tk_label *label, const char *format, ...) {
    if (!label || label->widget.impl.destroyed || !format) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    char buf[256];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    if (length < 0) {
        return WUI_TK_ERR_VALIDATION;
    }
    if ((size_t)length < sizeof(buf)) {
        return wui_tk_label_set_text(label, buf);
    }
    size_t capacity = (size_t)length + 1u;
    char *text = malloc(capacity);
    if (!text) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    va_start(args, format);
    int written = vsnprintf(text, capacity, format, args);
    va_end(args);
    wui_tk_status result = written == length ? wui_tk_label_set_text(label, text)
        : WUI_TK_ERR_VALIDATION;
    free(text);
    return result;
}

void wui_tk_label_set_wrap(wui_tk_label *label, wui_tk_label_wrap wrap) {
    if (!label || (unsigned)wrap > (unsigned)WUI_TK_LABEL_ELLIPSIS) {
        return;
    }
    label_ensure_init(label);
    if (label->state.wrap == (uint8_t)wrap) {
        return;
    }
    label->state.wrap = (uint8_t)wrap;
    wui_tk_widget_invalidate(&label->widget);
}

void wui_tk_label_set_align(wui_tk_label *label, wui_tk_label_align align) {
    if (!label || (unsigned)align > (unsigned)WUI_TK_LABEL_RIGHT) {
        return;
    }
    label_ensure_init(label);
    if (label->state.align == (uint8_t)align) {
        return;
    }
    label->state.align = (uint8_t)align;
    wui_tk_widget_invalidate_flags(&label->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static void update_focusable(wui_tk_label *label) {
    wui_tk_widget_set_focusable(
        &label->widget,
        label->state.selectable || label->state.link);
}

void wui_tk_label_set_selectable(wui_tk_label *label, bool selectable) {
    if (!label) {
        return;
    }
    label_ensure_init(label);
    label->state.selectable = selectable;
    label->state.link_hovered = false;
    wui_tk_text_select_end(&label->state.select);
    wui_tk_widget_release_pointer(&label->widget);
    if (!selectable) {
        wui_tk_label_clear_selection(label);
    }
    update_focusable(label);
    update_pseudo(label);
    wui_tk_widget_invalidate_flags(&label->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

void wui_tk_label_select_all(wui_tk_label *label) {
    if (!label || !label->state.selectable) {
        return;
    }
    wui_tk_text_select_all(&label->state.select, label->state.len);
    wui_tk_widget_invalidate_flags(&label->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

void wui_tk_label_clear_selection(wui_tk_label *label) {
    if (!label) {
        return;
    }
    wui_tk_text_select_clear(&label->state.select);
    wui_tk_widget_invalidate_flags(&label->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

bool wui_tk_label_copy_selection(wui_tk_label *label) {
    size_t lo = 0u, hi = 0u;
    if (!wui_tk_label_selection(label, &lo, &hi)) {
        return false;
    }
    char *copy = (char *)malloc(hi - lo + 1u);
    if (!copy) {
        return false;
    }
    memcpy(copy, wui_tk_label_text(label) + lo, hi - lo);
    copy[hi - lo] = '\0';
    bool copied = wui_tk_surface_copy_text(wui_tk_widget_surface(&label->widget), copy);
    free(copy);
    return copied;
}

wui_tk_status wui_tk_label_set_link(wui_tk_label *label, const char *target) {
    if (!label || label->widget.impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    label_ensure_init(label);
    if (!target) {
        target = "";
    }
    if (strcmp(wui_tk_label_link(label), target) == 0) {
        return WUI_TK_OK;
    }
    char *copy = target[0] ? label_dup(target, strlen(target)) : NULL;
    if (target[0] && !copy) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    free(label->state.link);
    label->state.link = copy;
    label->state.link_hovered = false;
    wui_tk_text_select_end(&label->state.select);
    wui_tk_widget_release_pointer(&label->widget);
    update_focusable(label);
    update_pseudo(label);
    wui_tk_widget_invalidate_flags(&label->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return WUI_TK_OK;
}

const char *wui_tk_label_link(const wui_tk_label *label) {
    return (label && label->state.link) ? label->state.link : "";
}

void wui_tk_label_set_action_id(wui_tk_label *label, int32_t id) {
    if (!label) {
        return;
    }
    label_ensure_init(label);
    label->state.action_id = id;
}
