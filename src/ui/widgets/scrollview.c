/* Retained scrollview widget and overlay/fixed scrollbar implementation. */

#include "ui_internal.h"

#include "wui_tk/audit.h"
#include "wui_tk/widgets.h"

#include <stdlib.h>
#include <limits.h>
#include <math.h>

#define BAR_TRACK_IDLE 8
#define BAR_TRACK_HOVER 12
#define BAR_THUMB_MIN 24
#define BAR_HIDE_AFTER_MS 900u

enum bar_state { BAR_IDLE, BAR_HOVER, BAR_PRESSED };

typedef struct scroll_parts_ids_s {
    uint32_t epoch;
    wui_tk_part_id track;
    wui_tk_part_id thumb;
} scroll_parts_ids_s;

static scroll_parts_ids_s scroll_parts_cache;

static const scroll_parts_ids_s *scroll_parts(void) {
    uint32_t epoch = wui_tk_part_epoch();
    if (scroll_parts_cache.epoch != epoch) {
        scroll_parts_cache.epoch = epoch;
        scroll_parts_cache.track = wui_tk_part_intern("scrollbar");
        scroll_parts_cache.thumb = wui_tk_part_intern("scrollbar-thumb");
    }
    return &scroll_parts_cache;
}

typedef struct bar_skin_s {
    int32_t track_w;
    int32_t thumb_w;
    int32_t thumb_min;
    wui_tk_insets2i margin;
    wui_tk_insets2i pad;
    wui_tk_paint_box_style track_box;
    wui_tk_paint_box_style thumb_box;
} bar_skin_s;

typedef struct bar_geom_s {
    wui_tk_rect2i track;
    wui_tk_rect2i thumb;
    int32_t travel;
} bar_geom_s;

static wui_tk_scrollview *sv_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_scrollview, widget);
}

static wui_tk_widget *sv_child(const wui_tk_scrollview *sv) {
    if (!sv) {
        return NULL;
    }
    for (wui_tk_widget *c = sv->widget.first_child; c; c = c->next_sibling) {
        if (c != &sv->bar) {
            return c;
        }
    }
    return NULL;
}

static bool is_overlay(const wui_tk_scrollview *sv) {
    return !sv->state.fixed_bar;
}

static int32_t sv_step(const wui_tk_scrollview *sv) {
    if (sv->state.scroll_step > 0) {
        return sv->state.scroll_step;
    }
    return wui_tk_px(sv->widget.style_scale.dpi_scale, 3 * WUI_TK_DEFAULT_CELL_H);
}

static int32_t sv_max_offset(const wui_tk_scrollview *sv) {
    if (sv->state.has_metrics) {
        return 0;
    }
    int64_t max = (int64_t)wui_tk_scrollview_content_height(sv) - sv->widget.bounds.height;
    return max > 0 ? wui_tk_sat_i32(max) : 0;
}

static bar_skin_s bar_skin(const wui_tk_scrollview *sv, int state) {
    const wui_tk_widget *widget = &sv->widget;
    const wui_tk_css_scale_ctx *scale = &widget->style_scale;
    unsigned pseudo = state == BAR_HOVER   ? WUI_TK_CSS_PSEUDO_HOVER
                    : state == BAR_PRESSED ? WUI_TK_CSS_PSEUDO_ACTIVE
                                           : WUI_TK_CSS_PSEUDO_NONE;
    wui_tk_css_style track = wui_tk_widget_part(widget, scroll_parts()->track, pseudo);
    wui_tk_css_style thumb = wui_tk_widget_part(widget, scroll_parts()->thumb, pseudo);
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(scale, track.padding, 0);
    int32_t track_w = wui_tk_css_ctx_size(
        scale, track.width,
        (float)wui_tk_ctx_px(scale, state == BAR_IDLE ? BAR_TRACK_IDLE : BAR_TRACK_HOVER));
    int64_t inner64 = (int64_t)track_w - pad.left - pad.right;
    int32_t inner = inner64 > 0 ? wui_tk_sat_i32(inner64) : 0;
    float widget_opacity = wui_tk_css_effective_opacity(&widget->style);
    float track_opacity = widget_opacity * wui_tk_css_effective_opacity(&track);
    float thumb_opacity = widget_opacity * wui_tk_css_effective_opacity(&thumb);
    wui_tk_paint_box_style track_box = wui_tk_paint_box_style_of(&track, scale);
    wui_tk_color track_fallback = (state == BAR_IDLE)
        ? (wui_tk_color){0}
        : wui_tk_rgba(127u, 132u, 156u, 0x1Au);
    track_box.bg_color = wui_tk_color_opacity(
        (track.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u ? track.bg_color : track_fallback,
        track_opacity);
    track_box.border_color = wui_tk_color_opacity(track_box.border_color, widget_opacity);
    wui_tk_paint_box_style thumb_box = wui_tk_paint_box_style_of(&thumb, scale);
    thumb_box.bg_color = wui_tk_color_opacity(
        (thumb.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
            ? thumb.bg_color : wui_tk_rgba(127u, 132u, 156u, 255u),
        thumb_opacity);
    thumb_box.border_color = wui_tk_color_opacity(thumb_box.border_color, widget_opacity);
    return (bar_skin_s){
        .track_w = track_w,
        .thumb_w = wui_tk_css_ctx_size(scale, thumb.width, (float)inner),
        .thumb_min = wui_tk_css_ctx_size(
            scale, thumb.min_height, (float)wui_tk_ctx_px(scale, BAR_THUMB_MIN)),
        .margin = wui_tk_css_ctx_insets(scale, track.margin, 0),
        .pad = pad,
        .track_box = track_box,
        .thumb_box = thumb_box
    };
}

static wui_tk_scroll_metrics bar_metrics(const wui_tk_scrollview *sv) {
    if (sv->state.has_metrics) {
        return sv->state.metrics;
    }
    int32_t max = sv_max_offset(sv);
    return (wui_tk_scroll_metrics){
        .history_lines = max,
        .visible_lines = sv->widget.bounds.height,
        .view_offset = max - sv->state.scroll_y
    };
}

static bool bar_visible(const wui_tk_scrollview *sv) {
    return !sv->state.bar_off && (!is_overlay(sv) || sv->state.shown);
}

static int32_t bar_reserve(const wui_tk_scrollview *sv) {
    if (sv->state.bar_off || is_overlay(sv)) {
        return 0;
    }
    bar_skin_s s = bar_skin(sv, BAR_IDLE);
    return wui_tk_sat_i32((int64_t)s.margin.left + s.track_w + s.margin.right);
}

static int geometry_state(const wui_tk_scrollview *sv, int state) {
    return is_overlay(sv) ? state : BAR_IDLE;
}

static bool bar_geometry(
    const wui_tk_scrollview *sv,
    int state,
    bar_geom_s *out) {
    if (sv->state.bar_off) {
        return false;
    }
    bar_skin_s s = bar_skin(sv, geometry_state(sv, state));
    wui_tk_scroll_metrics m = bar_metrics(sv);
    wui_tk_vec2i size = wui_tk_rect2i_size(sv->widget.bounds);
    int64_t track_x = (int64_t)size.x - s.margin.right - s.track_w;
    int64_t top = (int64_t)s.margin.top + s.pad.top;
    int64_t run = (int64_t)size.y - top - s.margin.bottom - s.pad.bottom;
    int32_t history = m.history_lines;
    int32_t rows = m.visible_lines;
    if (track_x < 0 || history <= 0 || rows <= 0 || run < 1) {
        return false;
    }
    int64_t th = run * rows / ((int64_t)history + rows);
    if (th < s.thumb_min) {
        th = run < s.thumb_min ? run : s.thumb_min;
    }
    int32_t offset = m.view_offset < 0 ? 0
                   : m.view_offset > history ? history : m.view_offset;
    int64_t travel = run - th;
    int64_t inner = (int64_t)s.track_w - s.pad.left - s.pad.right;
    int64_t thumb_x = track_x + s.pad.left + (inner - s.thumb_w) / 2;
    if (thumb_x < track_x + s.pad.left) {
        thumb_x = track_x + s.pad.left;
    }
    int64_t track_h = (int64_t)size.y - s.margin.top - s.margin.bottom;
    *out = (bar_geom_s){
        .track = wui_tk_rect2i_make(
            wui_tk_sat_i32(track_x), s.margin.top, s.track_w,
            track_h > 0 ? wui_tk_sat_i32(track_h) : 0),
        .thumb = wui_tk_rect2i_make(
            wui_tk_sat_i32(thumb_x),
            wui_tk_sat_i32(top + travel * ((int64_t)history - offset) / history),
            s.thumb_w,
            wui_tk_sat_i32(th)),
        .travel = wui_tk_sat_i32(travel)
    };
    return true;
}

static void set_bar_state(wui_tk_scrollview *sv, int state) {
    if (sv->state.bar_state == state) {
        return;
    }
    sv->state.bar_state = state;
    if (state == BAR_IDLE) {
        sv->state.hide_at = 0u;
    } else {
        sv->state.shown = true;
    }
    wui_tk_widget_invalidate_flags(&sv->widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
}

static void set_scroll(wui_tk_scrollview *sv, int32_t y) {
    int32_t clamped = wui_tk_clamp_i32(y, 0, sv_max_offset(sv));
    if (clamped == sv->state.scroll_y) {
        return;
    }
    sv->state.scroll_y = clamped;
    wui_tk_widget_invalidate_flags(&sv->widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
}

static void emit_offset(wui_tk_scrollview *sv, int32_t offset, uint32_t modifiers) {
    if (offset == sv->state.metrics.view_offset) {
        return;
    }
    wui_tk_action act = {0};
    act.kind = WUI_TK_ACTION_CHANGE;
    act.index = offset;
    act.modifiers = modifiers;
    wui_tk_widget_notify(&sv->widget, act);
}

static void bar_drag_to(wui_tk_scrollview *sv, int32_t y, uint32_t modifiers) {
    bar_geom_s g = {0};
    int state = sv->state.bar_state;
    int32_t travel = bar_geometry(sv, state, &g) ? g.travel : 0;
    bar_skin_s s = bar_skin(sv, geometry_state(sv, state));
    int64_t raw_top = (int64_t)y - sv->state.grab_y - s.margin.top - s.pad.top;
    int32_t top = travel > 0
        ? (raw_top < 0 ? 0 : (raw_top > travel ? travel : (int32_t)raw_top))
        : 0;
    if (sv->state.has_metrics) {
        int32_t history = sv->state.metrics.history_lines;
        if (travel > 0) {
            emit_offset(
                sv,
                history - (int32_t)(((int64_t)top * history + travel / 2) / travel),
                modifiers);
        }
        return;
    }
    set_scroll(sv, travel > 0
        ? (int32_t)((int64_t)top * sv_max_offset(sv) / travel) : 0);
}

static bool wheel(wui_tk_scrollview *sv, const wui_tk_pointer_event *p) {
    if (sv->state.has_metrics || !wui_tk_rect2i_contains(sv->widget.bounds, p->pos)) {
        return false;
    }
    float dy = wui_tk_scroll_delta_px(p, wui_tk_vec2f_splat((float)sv_step(sv))).y;
    if (dy == 0.0f) return false;
    int32_t before = sv->state.scroll_y;
    int32_t max = sv_max_offset(sv);
    if ((dy < 0.0f && before == 0) || (dy > 0.0f && before >= max)) {
        sv->state.scroll_remainder = 0.0f;
        return false;
    }
    int32_t pixels = wui_tk_scroll_accumulate(&sv->state.scroll_remainder, dy);
    if (pixels != 0) {
        wui_tk_scrollview_scroll_by(sv, pixels);
        if (sv->state.scroll_y == 0 || sv->state.scroll_y == max) {
            sv->state.scroll_remainder = 0.0f;
        }
    }
    /* A fractional movement retained here must not also scroll an ancestor. */
    return true;
}

static int hit_state(const wui_tk_scrollview *sv) {
    return sv->state.bar_state == BAR_PRESSED ? BAR_PRESSED : BAR_HOVER;
}

static bool over_track(const wui_tk_scrollview *sv, wui_tk_vec2i local, int state) {
    bar_geom_s g = {0};
    return bar_geometry(sv, state, &g) && wui_tk_rect2i_contains(g.track, local);
}

static bool forward_to_child(wui_tk_scrollview *sv, const wui_tk_ui_event *event) {
    wui_tk_widget *child = sv_child(sv);
    return child && !wui_tk_widget_is_captured(child) &&
           wui_tk_widget_route_pointer(child, event);
}

static bool scrollview_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_scrollview *sv = widget ? sv_of(widget) : NULL;
    if (!sv || !event) {
        return false;
    }
    if (event->kind == WUI_TK_EVENT_CAPTURE_LOST) {
        set_bar_state(sv, BAR_IDLE);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_KEY &&
        (event->data.key.key == WUI_TK_UI_KEY_PAGE_UP ||
         event->data.key.key == WUI_TK_UI_KEY_PAGE_DOWN)) {
        if (sv->state.has_metrics) {
            return false;
        }
        wui_tk_scrollview_scroll_by(
            sv,
            (event->data.key.key == WUI_TK_UI_KEY_PAGE_UP ? -1 : 1) * widget->bounds.height);
        return true;
    }
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    const wui_tk_pointer_event *p = &event->data.pointer;
    wui_tk_vec2i local = wui_tk_widget_to_local(widget, p->pos);
    bool captured = wui_tk_widget_is_captured(widget);
    bar_geom_s g = {0};
    switch (p->kind) {
    case WUI_TK_POINTER_LEAVE:
        if (!captured) {
            set_bar_state(sv, BAR_IDLE);
        }
        return false;
    case WUI_TK_POINTER_MOTION:
        if (captured) {
            bar_drag_to(sv, local.y, p->mods);
            return true;
        }
        if (!over_track(sv, local, hit_state(sv))) {
            set_bar_state(sv, BAR_IDLE);
            return false;
        }
        set_bar_state(sv, BAR_HOVER);
        return forward_to_child(sv, event);
    case WUI_TK_POINTER_PRESS:
        if (!over_track(sv, local, hit_state(sv))) {
            return false;
        }
        if (!bar_visible(sv) || p->button != 0u || (p->mods & WUI_TK_UI_MOD_SHIFT) != 0u) {
            return !captured && forward_to_child(sv, event);
        }
        set_bar_state(sv, BAR_PRESSED);
        bar_geometry(sv, BAR_PRESSED, &g);
        sv->state.grab_y = (local.y >= g.thumb.y && local.y < wui_tk_rect2i_end(g.thumb).y)
            ? local.y - g.thumb.y : g.thumb.height / 2;
        wui_tk_widget_capture_pointer(widget);
        bar_drag_to(sv, local.y, p->mods);
        return true;
    case WUI_TK_POINTER_RELEASE:
        if (!captured) {
            return over_track(sv, local, hit_state(sv)) && forward_to_child(sv, event);
        }
        if (p->button != 0u) {
            return false;
        }
        wui_tk_widget_release_pointer(widget);
        set_bar_state(sv, over_track(sv, local, BAR_HOVER) ? BAR_HOVER : BAR_IDLE);
        return true;
    case WUI_TK_POINTER_SCROLL:
        if ((sv->state.has_metrics || !bar_visible(sv)) &&
            over_track(sv, local, hit_state(sv)) &&
            (forward_to_child(sv, event) || wui_tk_widget_is_destroyed(widget))) {
            return true;
        }
        return wheel(sv, p);
    default:
        return false;
    }
}

static wui_tk_cursor scrollview_cursor(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    const wui_tk_scrollview *sv = WUI_TK_CONTAINER_OF(widget, const wui_tk_scrollview, widget);
    wui_tk_widget *child = sv_child(sv);
    if (!child) {
        return WUI_TK_CURSOR_AUTO;
    }
    if (wui_tk_widget_is_captured(widget) ||
        over_track(sv, wui_tk_widget_to_local(widget, pos), hit_state(sv))) {
        return WUI_TK_CURSOR_AUTO;
    }
    if (!wui_tk_rect2i_contains(child->bounds, pos)) {
        return WUI_TK_CURSOR_AUTO;
    }
    return wui_tk_custom_cursor_at(child, pos);
}

static bool bar_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_scrollview *sv = (wui_tk_scrollview *)widget->userdata;
    if (event->kind == WUI_TK_EVENT_POINTER &&
        event->data.pointer.kind == WUI_TK_POINTER_LEAVE &&
        !wui_tk_widget_is_captured(&sv->widget)) {
        set_bar_state(sv, BAR_IDLE);
    }
    return false;
}

static void bar_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    wui_tk_scrollview *sv = (wui_tk_scrollview *)widget->userdata;
    bar_geom_s g = {0};
    if (!bar_visible(sv) || !bar_geometry(sv, sv->state.bar_state, &g)) {
        return;
    }
    bar_skin_s s = bar_skin(sv, sv->state.bar_state);
    wui_tk_rect2i track = wui_tk_rect2i_make(0, 0, widget->bounds.width, widget->bounds.height);
    if (!wui_tk_paint_box(paint, track, &s.track_box, NULL)) {
        return;
    }
    wui_tk_rect2i thumb = wui_tk_rect2i_translate(
        g.thumb, wui_tk_vec2i_make(-g.track.x, -g.track.y));
    wui_tk_paint_box(paint, thumb, &s.thumb_box, NULL);
}

static void bar_parts(const wui_tk_widget *widget, wui_tk_debug_parts *out) {
    wui_tk_scrollview *sv = (wui_tk_scrollview *)widget->userdata;
    bar_geom_s g = {0};
    if (!bar_visible(sv) || !bar_geometry(sv, sv->state.bar_state, &g)) {
        return;
    }
    wui_tk_debug_part(out, "scroll-track", -1, widget->bounds);
    wui_tk_rect2i thumb = wui_tk_rect2i_translate(
        g.thumb,
        wui_tk_vec2i_make(widget->bounds.x - g.track.x, widget->bounds.y - g.track.y));
    wui_tk_debug_part(out, "scroll-thumb", -1, thumb);
}

static const wui_tk_widget_ops BAR_OPS = {
    .name = "scrollbar",
    .event_px = bar_event,
    .paint_px = bar_paint,
    .debug_parts = bar_parts
};

static uint64_t scrollview_tick(wui_tk_widget *widget, uint64_t now_ms) {
    wui_tk_scrollview *sv = sv_of(widget);
    if (!is_overlay(sv) || !sv->state.shown || sv->state.bar_state != BAR_IDLE) {
        return 0u;
    }
    if (sv->state.hide_at == 0u) {
        sv->state.hide_at = now_ms > UINT64_MAX - BAR_HIDE_AFTER_MS
            ? UINT64_MAX : now_ms + BAR_HIDE_AFTER_MS;
    }
    if (now_ms < sv->state.hide_at) {
        return sv->state.hide_at;
    }
    sv->state.shown = false;
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    return 0u;
}

static wui_tk_vec2i scrollview_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_scrollview *sv = widget
        ? WUI_TK_CONTAINER_OF(widget, const wui_tk_scrollview, widget) : NULL;
    wui_tk_widget *child = sv ? sv_child(sv) : NULL;
    wui_tk_vec2i content = {0};
    if (child) {
        int32_t tw = bar_reserve(sv);
        int32_t max_x = wui_tk_clamp_i32(
            wui_tk_sat_i32((int64_t)constraints.max.x - tw), 0, constraints.max.x);
        wui_tk_constraints child_c = {
            .min = wui_tk_vec2i_make(0, 0),
            .max = wui_tk_vec2i_make(max_x, INT32_MAX)
        };
        content = wui_tk_widget_measure(child, child_c);
        content.x = wui_tk_sat_i32((int64_t)content.x + tw);
    }
    return wui_tk_constraints_clamp(constraints, content);
}

static void sync_bar(wui_tk_scrollview *sv) {
    if (sv->widget.last_child != &sv->bar) {
        wui_tk_widget_insert_child(&sv->widget, &sv->bar, NULL);
    }
    bar_geom_s g = {0};
    bool placed = bar_geometry(sv, sv->state.bar_state, &g);
    wui_tk_widget_set_hidden(&sv->bar, !placed);
    if (placed) {
        wui_tk_widget_place(
            &sv->bar,
            wui_tk_rect2i_translate(g.track, wui_tk_rect2i_pos(sv->widget.bounds)));
    }
}

static void scrollview_prepare(wui_tk_widget *widget) {
    wui_tk_scrollview *sv = sv_of(widget);
    if (sv) {
        sync_bar(sv);
    }
}

static void scrollview_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    wui_tk_scrollview *sv = widget
        ? WUI_TK_CONTAINER_OF(widget, wui_tk_scrollview, widget) : NULL;
    if (!sv) {
        return;
    }
    wui_tk_widget *child = sv_child(sv);
    if (child) {
        int32_t tw = bar_reserve(sv);
        int32_t child_w = wui_tk_clamp_i32(
            wui_tk_sat_i32((int64_t)bounds.width - tw), 0, bounds.width);
        if (child->measured_size.x != child_w || wui_tk_widget_needs_measure(child)) {
            wui_tk_constraints child_c = {
                .min = wui_tk_vec2i_make(child_w, 0),
                .max = wui_tk_vec2i_make(child_w, INT32_MAX)
            };
            wui_tk_widget_measure(child, child_c);
        }
    }
    sv->state.scroll_y = wui_tk_clamp_i32(sv->state.scroll_y, 0, sv_max_offset(sv));
    if (!child) {
        sync_bar(sv);
        return;
    }
    int32_t tw = bar_reserve(sv);
    int32_t child_w = wui_tk_clamp_i32(
        wui_tk_sat_i32((int64_t)bounds.width - tw), 0, bounds.width);
    int32_t child_h = sv->state.has_metrics ? bounds.height : child->measured_size.y;
    wui_tk_widget_place(
        child,
        wui_tk_rect2i_make(
            bounds.x,
            wui_tk_sat_i32((int64_t)bounds.y - sv->state.scroll_y),
            child_w,
            child_h));
    sync_bar(sv);
}

static void scrollview_parts(const wui_tk_widget *widget, wui_tk_debug_parts *out) {
    wui_tk_debug_part(out, "content", -1, widget->bounds);
}

static void scrollview_reveal(wui_tk_widget *widget, wui_tk_widget *descendant) {
    wui_tk_scrollview *sv = WUI_TK_CONTAINER_OF(widget, wui_tk_scrollview, widget);
    wui_tk_rect2i row = descendant->bounds;
    wui_tk_rect2i view = widget->bounds;
    if (row.height > view.height) {
        return;
    }
    int64_t row_end = (int64_t)row.y + row.height;
    int64_t view_end = (int64_t)view.y + view.height;
    int64_t dy = row.y < view.y ? (int64_t)row.y - view.y
               : (row_end > view_end ? row_end - view_end : 0);
    wui_tk_scrollview_scroll_by(sv, wui_tk_sat_i32(dy));
}

static const wui_tk_widget_ops SCROLLVIEW_OPS = {
    .name = "scrollview",
    .prepare = scrollview_prepare,
    .measure_px = scrollview_measure,
    .layout_px = scrollview_layout,
    .event_px = scrollview_event,
    .tick = scrollview_tick,
    .reveal = scrollview_reveal,
    .cursor_px = scrollview_cursor,
    .debug_parts = scrollview_parts,
    .clip_children = true,
    .child_limit = 2u
};

bool wui_tk_widget_is_scrollview(const wui_tk_widget *widget) {
    return widget && widget->ops == &SCROLLVIEW_OPS;
}

static void scrollview_ensure_init(wui_tk_scrollview *sv) {
    if (!sv || sv->widget.ops) {
        return;
    }
    wui_tk_widget_init(&sv->widget, &SCROLLVIEW_OPS, NULL);
    wui_tk_widget_init(&sv->bar, &BAR_OPS, sv);
    wui_tk_widget_set_keeps_press_focus(&sv->bar, true);
    wui_tk_widget_set_accessibility_ignored(&sv->bar, true);
    wui_tk_widget_set_hidden(&sv->bar, true);
    wui_tk_widget_set_builtin_identity(&sv->widget, "scrollview", "scrollview");
    wui_tk_widget_add_child(&sv->widget, &sv->bar);
}

void wui_tk_scrollview_init(wui_tk_scrollview *sv) {
    if (!sv) {
        return;
    }
    *sv = (wui_tk_scrollview){0};
    scrollview_ensure_init(sv);
}

wui_tk_widget *wui_tk_scrollview_widget(wui_tk_scrollview *sv) {
    return sv ? &sv->widget : NULL;
}

wui_tk_scrollview *wui_tk_scrollview_new(wui_tk_widget *parent) {
    wui_tk_scrollview *widget = malloc(sizeof(*widget));
    if (!widget) {
        return NULL;
    }
    wui_tk_scrollview_init(widget);
    return wui_tk_widget_finish_new(&widget->widget, parent, true) ? widget : NULL;
}

wui_tk_widget *wui_tk_scrollview_child(const wui_tk_scrollview *sv) {
    return sv_child(sv);
}

int32_t wui_tk_scrollview_offset(const wui_tk_scrollview *sv) {
    return sv ? sv->state.scroll_y : 0;
}

int32_t wui_tk_scrollview_content_height(const wui_tk_scrollview *sv) {
    wui_tk_widget *child = sv_child(sv);
    return child ? child->measured_size.y : 0;
}

int32_t wui_tk_scrollview_viewport_height(const wui_tk_scrollview *sv) {
    return sv ? sv->widget.bounds.height : 0;
}

void wui_tk_scrollview_scroll_to(wui_tk_scrollview *sv, int32_t y) {
    if (!sv) {
        return;
    }
    scrollview_ensure_init(sv);
    sv->state.scroll_remainder = 0.0f;
    set_scroll(sv, y);
}

void wui_tk_scrollview_scroll_by(wui_tk_scrollview *sv, int32_t dy) {
    if (!sv) {
        return;
    }
    scrollview_ensure_init(sv);
    int32_t before = sv->state.scroll_y;
    set_scroll(sv, wui_tk_sat_i32((int64_t)sv->state.scroll_y + dy));
    if (sv->state.scroll_y != before && is_overlay(sv)) {
        wui_tk_scrollview_flash(sv);
    }
}

void wui_tk_scrollview_set_scroll_step(wui_tk_scrollview *sv, int32_t px) {
    if (!sv) {
        return;
    }
    scrollview_ensure_init(sv);
    sv->state.scroll_step = px;
}

void wui_tk_scrollview_set_scrollbar(wui_tk_scrollview *sv, bool enabled) {
    if (!sv) {
        return;
    }
    scrollview_ensure_init(sv);
    if (sv->state.bar_off != !enabled) {
        sv->state.bar_off = !enabled;
        if (!enabled) {
            wui_tk_widget_release_pointer(&sv->widget);
            set_bar_state(sv, BAR_IDLE);
            sv->state.shown = false;
        }
        wui_tk_widget_invalidate(&sv->widget);
    }
}

void wui_tk_scrollview_set_metrics(
    wui_tk_scrollview *sv,
    wui_tk_scroll_metrics metrics) {
    if (!sv) {
        return;
    }
    scrollview_ensure_init(sv);
    wui_tk_scroll_metrics *old = &sv->state.metrics;
    bool first = !sv->state.has_metrics;
    if (!first && old->history_lines == metrics.history_lines &&
        old->visible_lines == metrics.visible_lines &&
        old->view_offset == metrics.view_offset) {
        return;
    }
    sv->state.has_metrics = true;
    sv->state.metrics = metrics;
    if (first) {
        sv->state.scroll_y = 0;
        sv->state.scroll_remainder = 0.0f;
        wui_tk_widget_invalidate_flags(&sv->widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    } else if (bar_visible(sv)) {
        wui_tk_widget_invalidate_flags(&sv->widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    }
}

void wui_tk_scrollview_clear_metrics(wui_tk_scrollview *sv) {
    if (!sv) {
        return;
    }
    scrollview_ensure_init(sv);
    if (!sv->state.has_metrics) {
        return;
    }
    wui_tk_widget_release_pointer(&sv->widget);
    set_bar_state(sv, BAR_IDLE);
    sv->state.has_metrics = false;
    sv->state.metrics = (wui_tk_scroll_metrics){0};
    wui_tk_widget_invalidate_flags(&sv->widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
}

void wui_tk_scrollview_set_overlay(wui_tk_scrollview *sv, bool overlay) {
    if (!sv) {
        return;
    }
    scrollview_ensure_init(sv);
    if (is_overlay(sv) == overlay) {
        return;
    }
    wui_tk_widget_release_pointer(&sv->widget);
    set_bar_state(sv, BAR_IDLE);
    sv->state.fixed_bar = !overlay;
    sv->state.shown = false;
    wui_tk_widget_invalidate(&sv->widget);
}

void wui_tk_scrollview_flash(wui_tk_scrollview *sv) {
    if (!sv) {
        return;
    }
    scrollview_ensure_init(sv);
    sv->state.shown = true;
    sv->state.hide_at = 0u;
    wui_tk_widget_invalidate_flags(&sv->widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
}

void wui_tk_scrollview_hide(wui_tk_scrollview *sv) {
    if (!sv) {
        return;
    }
    scrollview_ensure_init(sv);
    if (!sv->state.shown && sv->state.bar_state == BAR_IDLE) {
        return;
    }
    sv->state.shown = false;
    sv->state.bar_state = BAR_IDLE;
    sv->state.hide_at = 0u;
    wui_tk_widget_release_pointer(&sv->widget);
    wui_tk_widget_invalidate_flags(&sv->widget, WUI_TK_WIDGET_INVALIDATE_LAYOUT);
}

bool wui_tk_scrollview_is_shown(const wui_tk_scrollview *sv) {
    return sv && bar_visible(sv);
}
