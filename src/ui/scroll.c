/* CSS overflow scroll containers: overflow per axis, scroll offsets, child translation,
 * scrollbars, wheel and page scrolling, and reveal. */

#include "ui_internal.h"
#include "wui_tk/audit.h"

#include <math.h>
#include <stdlib.h>

#define BAR_FALLBACK_PX 8
#define THUMB_MIN_FALLBACK_PX 24
/* A wheel line scrolls three line heights, the distance desktop browsers scroll for one
   wheel notch. */
#define WHEEL_LINE_HEIGHTS 3.0f
/* A float represents every whole unit up to 2^24. */
#define SCROLL_STEP_LIMIT 16777216
/* Half the extent of the open axis of a single-axis clip, far past any surface and small
   enough that clip edges stay inside int32_t. */
#define CLIP_OPEN_EXTENT (1 << 28)

enum { BAR_IDLE = 0, BAR_HOVER = 1, BAR_ACTIVE = 2 };

typedef struct scroll_part_ids {
    uint32_t epoch;
    wui_tk_part_id track;
    wui_tk_part_id thumb;
    wui_tk_part_id corner;
} scroll_part_ids;

static scroll_part_ids g_scroll_parts;

static const scroll_part_ids *scroll_parts(void) {
    uint32_t epoch = wui_tk_part_epoch();
    if (g_scroll_parts.epoch != epoch) {
        g_scroll_parts.epoch = epoch;
        g_scroll_parts.track = wui_tk_part_intern("scrollbar");
        g_scroll_parts.thumb = wui_tk_part_intern("scrollbar-thumb");
        g_scroll_parts.corner = wui_tk_part_intern("scrollbar-corner");
    }
    return &g_scroll_parts;
}

typedef struct bar_geom {
    wui_tk_rect2i track;
    wui_tk_rect2i thumb;
    int32_t run_start;
    int32_t travel;
} bar_geom;

static int32_t axis_of(wui_tk_vec2i v, int axis) {
    return axis == 0 ? v.x : v.y;
}

static void axis_set(wui_tk_vec2i *v, int axis, int32_t value) {
    if (axis == 0) {
        v->x = value;
    } else {
        v->y = value;
    }
}

static uint8_t specified_overflow(const wui_tk_css_style *style, int axis) {
    return (uint8_t)(axis == 0
        ? wui_tk_css_overflow_x_or(style, WUI_TK_CSS_OVERFLOW_VISIBLE)
        : wui_tk_css_overflow_y_or(style, WUI_TK_CSS_OVERFLOW_VISIBLE));
}

/* Returns true for the values that make a box a scroll container in CSS. */
static bool container_value(uint8_t overflow) {
    return overflow == WUI_TK_CSS_OVERFLOW_HIDDEN ||
           overflow == WUI_TK_CSS_OVERFLOW_SCROLL ||
           overflow == WUI_TK_CSS_OVERFLOW_AUTO;
}

wui_tk_css_overflow wui_tk_widget_overflow(const wui_tk_widget *widget, int axis) {
    const uint32_t flags = WUI_TK_CSS_HAS_OVERFLOW_X | WUI_TK_CSS_HAS_OVERFLOW_Y;
    if (!widget || (widget->style.has_flags & flags) == 0u ||
        wui_tk_widget_is_scrollview(widget)) {
        return WUI_TK_CSS_OVERFLOW_VISIBLE;
    }
    uint8_t own = specified_overflow(&widget->style, axis);
    if (container_value(specified_overflow(&widget->style, 1 - axis))) {
        if (own == WUI_TK_CSS_OVERFLOW_VISIBLE) {
            return WUI_TK_CSS_OVERFLOW_AUTO;
        }
        if (own == WUI_TK_CSS_OVERFLOW_CLIP) {
            return WUI_TK_CSS_OVERFLOW_HIDDEN;
        }
    }
    return (wui_tk_css_overflow)own;
}

static bool user_scrolls(wui_tk_css_overflow overflow) {
    return overflow == WUI_TK_CSS_OVERFLOW_SCROLL || overflow == WUI_TK_CSS_OVERFLOW_AUTO;
}

uint8_t wui_tk_widget_scroll_axes(const wui_tk_widget *widget) {
    uint8_t axes = 0u;
    if (container_value((uint8_t)wui_tk_widget_overflow(widget, 0))) {
        axes |= WUI_TK_SCROLL_AXIS_X;
    }
    if (container_value((uint8_t)wui_tk_widget_overflow(widget, 1))) {
        axes |= WUI_TK_SCROLL_AXIS_Y;
    }
    return axes;
}

uint8_t wui_tk_widget_user_scroll_axes(const wui_tk_widget *widget) {
    uint8_t axes = 0u;
    if (user_scrolls(wui_tk_widget_overflow(widget, 0))) {
        axes |= WUI_TK_SCROLL_AXIS_X;
    }
    if (user_scrolls(wui_tk_widget_overflow(widget, 1))) {
        axes |= WUI_TK_SCROLL_AXIS_Y;
    }
    return axes;
}

static uint8_t axis_bit(int axis) {
    return axis == 0 ? WUI_TK_SCROLL_AXIS_X : WUI_TK_SCROLL_AXIS_Y;
}

static bool overflow_clips(const wui_tk_widget *widget) {
    return wui_tk_widget_overflow(widget, 0) != WUI_TK_CSS_OVERFLOW_VISIBLE ||
           wui_tk_widget_overflow(widget, 1) != WUI_TK_CSS_OVERFLOW_VISIBLE;
}

bool wui_tk_widget_clips(const wui_tk_widget *widget) {
    return widget && ((widget->ops && widget->ops->clip_children) || overflow_clips(widget));
}

static wui_tk_rect2i padding_box(const wui_tk_widget *widget) {
    return wui_tk_rect2i_apply_insets(
        widget->bounds, wui_tk_css_border_insets(&widget->style, &widget->style_scale));
}

wui_tk_rect2i wui_tk_widget_clip_rect(const wui_tk_widget *widget) {
    if (!widget) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    if (!overflow_clips(widget)) {
        return widget->bounds;
    }
    /* Only overflow: clip combined with visible clips a single axis; the computed values of
       a scroll container are never visible. The open axis spans far past any surface. */
    wui_tk_rect2i clip = padding_box(widget);
    if (wui_tk_widget_overflow(widget, 0) == WUI_TK_CSS_OVERFLOW_VISIBLE) {
        clip.x = -CLIP_OPEN_EXTENT;
        clip.width = 2 * CLIP_OPEN_EXTENT;
    }
    if (wui_tk_widget_overflow(widget, 1) == WUI_TK_CSS_OVERFLOW_VISIBLE) {
        clip.y = -CLIP_OPEN_EXTENT;
        clip.height = 2 * CLIP_OPEN_EXTENT;
    }
    /* ops->clip_children keeps clipping to the bounds on the axis that CSS leaves open. */
    if (widget->ops && widget->ops->clip_children) {
        clip = wui_tk_rect2i_intersect(clip, widget->bounds);
    }
    return clip;
}

void wui_tk_widget_scroll_free(wui_tk_widget *widget) {
    free(widget->impl.scroll);
    widget->impl.scroll = NULL;
}

static wui_tk_widget_scroll *scroll_state(wui_tk_widget *widget) {
    if (!widget->impl.scroll) {
        widget->impl.scroll = (wui_tk_widget_scroll *)calloc(1u, sizeof(*widget->impl.scroll));
    }
    return widget->impl.scroll;
}

static void shift_children(wui_tk_widget *widget, wui_tk_vec2i delta, bool resync);

static void shift_widget(wui_tk_widget *widget, wui_tk_vec2i delta, bool resync) {
    widget->bounds = wui_tk_rect2i_translate(widget->bounds, delta);
    widget->layout_bounds = wui_tk_rect2f_translate(
        widget->layout_bounds, wui_tk_vec2f_make((float)delta.x, (float)delta.y));
    shift_children(widget, delta, resync);
    /* A custom layout can keep surface coordinates in its own state, such as the caret
       rectangle that an input reports to the input method, so it runs again at the moved
       bounds. Its children already sit at their new positions, so placing them is free. */
    if (resync && wui_tk_has_layout(widget) && !wui_tk_widget_is_box(widget) &&
        !widget->impl.destroyed) {
        wui_tk_scroll_custom_layout(widget, widget->bounds);
    }
}

static void shift_children(wui_tk_widget *widget, wui_tk_vec2i delta, bool resync) {
    for (wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
        if (!c->impl.destroyed && !c->impl.hidden) {
            shift_widget(c, delta, resync);
        }
    }
}

static wui_tk_vec2i on_axes(wui_tk_vec2i v, uint8_t axes) {
    if ((axes & WUI_TK_SCROLL_AXIS_X) == 0u) {
        v.x = 0;
    }
    if ((axes & WUI_TK_SCROLL_AXIS_Y) == 0u) {
        v.y = 0;
    }
    return v;
}

/* Clamps the requested offset of widget to [0, max] on axes, stores the result as both the
   requested offset and the offset at which the children sit, stores max, and returns the
   result. */
static wui_tk_vec2i commit_offset(wui_tk_widget *widget, uint8_t axes, wui_tk_vec2i max) {
    wui_tk_widget_scroll *st = widget->impl.scroll;
    if (!st && !axes) {
        return wui_tk_vec2i_make(0, 0);
    }
    if (!st && !(st = scroll_state(widget))) {
        return wui_tk_vec2i_make(0, 0);
    }
    max = on_axes(wui_tk_vec2i_max(max, wui_tk_vec2i_make(0, 0)), axes);
    wui_tk_vec2i offset = wui_tk_vec2i_clamp(st->offset, wui_tk_vec2i_make(0, 0), max);
    st->offset = offset;
    st->applied = offset;
    st->max = max;
    st->laid_out = true;
    return offset;
}

wui_tk_vec2i wui_tk_scroll_placement_offset(
    const wui_tk_widget *widget,
    uint8_t axes,
    wui_tk_vec2i estimate) {
    const wui_tk_widget_scroll *st = widget->impl.scroll;
    if (!st) {
        return wui_tk_vec2i_make(0, 0);
    }
    wui_tk_vec2i lo = wui_tk_vec2i_make(0, 0);
    wui_tk_vec2i bound = st->laid_out ? wui_tk_vec2i_max(estimate, st->max) : estimate;
    return on_axes(wui_tk_vec2i_clamp(st->offset, lo, wui_tk_vec2i_max(bound, lo)), axes);
}

void wui_tk_scroll_settle(wui_tk_widget *widget, uint8_t axes, wui_tk_vec2i max, wui_tk_vec2i placed) {
    wui_tk_vec2i offset = commit_offset(widget, axes, max);
    if (!wui_tk_vec2i_eq(offset, placed)) {
        shift_children(widget, wui_tk_vec2i_sub(placed, offset), true);
    }
}

void wui_tk_scroll_custom_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    wui_tk_widget_scroll *st = widget->impl.scroll;
    /* Return the children to unscrolled positions first, so that the layout callback places
       every child in the same space, including children it does not move. */
    if (st && (st->applied.x != 0 || st->applied.y != 0)) {
        shift_children(widget, st->applied, false);
        st->applied = wui_tk_vec2i_make(0, 0);
    }
    if (wui_tk_has_layout(widget)) {
        if (widget->ops->layout) {
            widget->ops->layout(widget, wui_tk_custom_bounds(widget));
        } else {
            widget->ops->layout_px(widget, bounds);
        }
        if (widget->impl.destroyed) {
            return;
        }
    }
    uint8_t axes = wui_tk_widget_scroll_axes(widget);
    if (!axes && !widget->impl.scroll) {
        return;
    }
    wui_tk_rect2i viewport = padding_box(widget);
    wui_tk_vec2i extent = wui_tk_rect2i_size(viewport);
    if (axes) {
        for (const wui_tk_widget *c = widget->first_child; c; c = c->next_sibling) {
            if (!c->impl.destroyed && !c->impl.hidden) {
                extent = wui_tk_vec2i_max(
                    extent,
                    wui_tk_vec2i_sub(wui_tk_rect2i_end(c->bounds), wui_tk_rect2i_pos(viewport)));
            }
        }
        extent = wui_tk_vec2i_max(extent, wui_tk_custom_content_px(widget));
    }
    wui_tk_vec2i offset = commit_offset(
        widget, axes, wui_tk_vec2i_sub(extent, wui_tk_rect2i_size(viewport)));
    if (offset.x != 0 || offset.y != 0) {
        shift_children(widget, wui_tk_vec2i_make(-offset.x, -offset.y), true);
    }
}

static void reanchor_overlays(const wui_tk_widget *widget) {
    wui_tk_surface *surface = widget->impl.surface;
    if (!surface) {
        return;
    }
    for (size_t i = 0u; i < surface->impl.overlay_count; i++) {
        wui_tk_widget_invalidate_flags(surface->impl.overlays[i], WUI_TK_WIDGET_INVALIDATE_LAYOUT);
    }
}

/* Moves the requested offset of widget to target. With current layout, the offset clamps
   to the scroll range and the children move at once; otherwise the next layout clamps and
   places them. Returns true when the offset changed. */
static bool apply_offset(wui_tk_widget *widget, wui_tk_widget_scroll *st, wui_tk_vec2i target) {
    bool live = st->laid_out && !wui_tk_widget_needs_layout(widget);
    wui_tk_vec2i lo = wui_tk_vec2i_make(0, 0);
    target = live ? wui_tk_vec2i_clamp(target, lo, st->max) : wui_tk_vec2i_max(target, lo);
    bool changed = !wui_tk_vec2i_eq(target, st->offset);
    st->offset = target;
    if (live && !wui_tk_vec2i_eq(target, st->applied)) {
        wui_tk_vec2i delta = wui_tk_vec2i_sub(st->applied, target);
        st->applied = target;
        shift_children(widget, delta, true);
        reanchor_overlays(widget);
        changed = true;
    }
    if (changed) {
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
    return changed;
}

static bool scroll_by_user(
    wui_tk_widget *widget,
    wui_tk_widget_scroll *st,
    wui_tk_vec2i target,
    uint32_t modifiers) {
    if (!apply_offset(widget, st, target)) {
        return false;
    }
    wui_tk_action action = { 0 };
    action.kind = WUI_TK_ACTION_SCROLL;
    action.pos = st->offset;
    action.modifiers = modifiers;
    (void)wui_tk_widget_notify(widget, action);
    return true;
}

/* Zeroes the axes of offset on which widget does not scroll. Without a current style the
   axes are unknown, so offset stays unchanged and the next layout drops an axis that does
   not scroll. */
static wui_tk_vec2i scrolling_axes_only(const wui_tk_widget *widget, wui_tk_vec2i offset) {
    if (widget->impl.style_valid) {
        uint8_t axes = wui_tk_widget_scroll_axes(widget);
        if ((axes & WUI_TK_SCROLL_AXIS_X) == 0u) {
            offset.x = 0;
        }
        if ((axes & WUI_TK_SCROLL_AXIS_Y) == 0u) {
            offset.y = 0;
        }
    }
    return offset;
}

wui_tk_vec2i wui_tk_widget_scroll_offset(const wui_tk_widget *widget) {
    if (!widget || !widget->impl.scroll) {
        return wui_tk_vec2i_make(0, 0);
    }
    return scrolling_axes_only(widget, widget->impl.scroll->offset);
}

wui_tk_status wui_tk_widget_set_scroll_offset(wui_tk_widget *widget, wui_tk_vec2i offset) {
    if (!widget || widget->impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!widget->impl.scroll && offset.x <= 0 && offset.y <= 0) {
        return WUI_TK_OK;
    }
    wui_tk_widget_scroll *st = scroll_state(widget);
    if (!st) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    st->remainder[0] = st->remainder[1] = 0.0f;
    (void)apply_offset(widget, st, scrolling_axes_only(widget, offset));
    return WUI_TK_OK;
}

/* Scrollbars */

static bool bar_shown(const wui_tk_widget *widget, const wui_tk_widget_scroll *st, int axis) {
    wui_tk_css_overflow overflow = wui_tk_widget_overflow(widget, axis);
    if (overflow == WUI_TK_CSS_OVERFLOW_SCROLL) {
        return true;
    }
    return overflow == WUI_TK_CSS_OVERFLOW_AUTO && axis_of(st->max, axis) > 0;
}

static unsigned bar_pseudo(uint8_t state) {
    return state == BAR_HOVER    ? (unsigned)WUI_TK_CSS_PSEUDO_HOVER
         : state == BAR_ACTIVE   ? (unsigned)WUI_TK_CSS_PSEUDO_ACTIVE
                                 : (unsigned)WUI_TK_CSS_PSEUDO_NONE;
}

static int32_t bar_thickness(const wui_tk_widget *widget, int axis, uint8_t state) {
    wui_tk_css_style fallback;
    const wui_tk_css_style *track = wui_tk_widget_part_ref(
        widget, scroll_parts()->track, bar_pseudo(state), &fallback);
    const wui_tk_css_scale_ctx *scale = &widget->style_scale;
    return wui_tk_css_ctx_size(
        scale, axis == 1 ? track->width : track->height,
        (float)wui_tk_ctx_px(scale, BAR_FALLBACK_PX));
}

static bool bar_geometry(const wui_tk_widget *widget, int axis, bar_geom *out) {
    const wui_tk_widget_scroll *st = widget->impl.scroll;
    if (!st || !st->laid_out || !bar_shown(widget, st, axis)) {
        return false;
    }
    const scroll_part_ids *parts = scroll_parts();
    unsigned pseudo = bar_pseudo(st->bar_state[axis]);
    wui_tk_css_style track_fallback;
    wui_tk_css_style thumb_fallback;
    const wui_tk_css_style *track = wui_tk_widget_part_ref(widget, parts->track, pseudo, &track_fallback);
    const wui_tk_css_style *thumb = wui_tk_widget_part_ref(widget, parts->thumb, pseudo, &thumb_fallback);
    const wui_tk_css_scale_ctx *scale = &widget->style_scale;
    wui_tk_rect2i viewport = padding_box(widget);
    int32_t thickness = bar_thickness(widget, axis, st->bar_state[axis]);
    int other = 1 - axis;
    int32_t corner = bar_shown(widget, st, other)
        ? bar_thickness(widget, other, st->bar_state[other]) : 0;
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(scale, track->padding, 0);
    float min_fallback = (float)wui_tk_ctx_px(scale, THUMB_MIN_FALLBACK_PX);
    wui_tk_rect2i rect;
    int64_t run_start64, run64, cross_start64, cross64;
    int32_t view, thumb_cross, min_len;
    if (axis == 1) {
        rect = wui_tk_rect2i_make(
            wui_tk_sat_i32((int64_t)wui_tk_rect2i_end(viewport).x - thickness),
            viewport.y,
            thickness,
            wui_tk_sat_i32((int64_t)viewport.height - corner));
        run_start64 = (int64_t)rect.y + pad.top;
        run64 = (int64_t)rect.height - pad.top - pad.bottom;
        cross_start64 = (int64_t)rect.x + pad.left;
        cross64 = (int64_t)thickness - pad.left - pad.right;
        view = viewport.height;
        thumb_cross = wui_tk_css_ctx_size(scale, thumb->width, (float)(cross64 > 0 ? cross64 : 0));
        min_len = wui_tk_css_ctx_size(scale, thumb->min_height, min_fallback);
    } else {
        rect = wui_tk_rect2i_make(
            viewport.x,
            wui_tk_sat_i32((int64_t)wui_tk_rect2i_end(viewport).y - thickness),
            wui_tk_sat_i32((int64_t)viewport.width - corner),
            thickness);
        run_start64 = (int64_t)rect.x + pad.left;
        run64 = (int64_t)rect.width - pad.left - pad.right;
        cross_start64 = (int64_t)rect.y + pad.top;
        cross64 = (int64_t)thickness - pad.top - pad.bottom;
        view = viewport.width;
        thumb_cross = wui_tk_css_ctx_size(scale, thumb->height, (float)(cross64 > 0 ? cross64 : 0));
        min_len = wui_tk_css_ctx_size(scale, thumb->min_width, min_fallback);
    }
    if (thickness <= 0 || run64 < 1 || cross64 < 1 || view <= 0 || wui_tk_rect2i_is_empty(rect)) {
        return false;
    }
    int32_t run_start = wui_tk_sat_i32(run_start64);
    int32_t run = wui_tk_sat_i32(run64);
    int32_t cross_start = wui_tk_sat_i32(cross_start64);
    int32_t cross = wui_tk_sat_i32(cross64);
    int32_t max = axis_of(st->max, axis);
    int64_t content = (int64_t)view + max;
    int32_t length = (int32_t)((int64_t)run * view / content);
    length = wui_tk_clamp_i32(length, min_len < run ? min_len : run, run);
    int32_t travel = run - length;
    int32_t offset = wui_tk_clamp_i32(axis_of(st->applied, axis), 0, max);
    int32_t at = wui_tk_sat_i32((int64_t)run_start + (max > 0 ? (int64_t)travel * offset / max : 0));
    thumb_cross = wui_tk_clamp_i32(thumb_cross, 1, cross);
    int32_t thumb_at = wui_tk_sat_i32((int64_t)cross_start + (cross - thumb_cross) / 2);
    out->track = rect;
    out->thumb = axis == 1
        ? wui_tk_rect2i_make(thumb_at, at, thumb_cross, length)
        : wui_tk_rect2i_make(at, thumb_at, length, thumb_cross);
    out->run_start = run_start;
    out->travel = travel;
    return true;
}

static wui_tk_paint_box_style part_box(
    const wui_tk_widget *widget,
    wui_tk_part_id part,
    unsigned pseudo,
    wui_tk_color fallback_bg) {
    wui_tk_css_style fallback;
    const wui_tk_css_style *style = wui_tk_widget_part_ref(widget, part, pseudo, &fallback);
    float opacity = wui_tk_css_effective_opacity(&widget->style);
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(style, &widget->style_scale);
    if ((style->has_flags & WUI_TK_CSS_HAS_BG_COLOR) == 0u) {
        box.bg_color = wui_tk_color_opacity(fallback_bg, wui_tk_css_effective_opacity(style));
    }
    box.bg_color = wui_tk_color_opacity(box.bg_color, opacity);
    box.border_color = wui_tk_color_opacity(box.border_color, opacity);
    box.shadow_color = wui_tk_color_opacity(box.shadow_color, opacity);
    return box;
}

static wui_tk_rect2i to_local(const wui_tk_widget *widget, wui_tk_rect2i r) {
    return wui_tk_rect2i_translate(r, wui_tk_vec2i_sub(wui_tk_vec2i_make(0, 0), wui_tk_rect2i_pos(widget->bounds)));
}

void wui_tk_scroll_paint_bars(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_widget_scroll *st = widget->impl.scroll;
    if (!st || !st->laid_out || !paint || !paint->scene) {
        return;
    }
    const scroll_part_ids *parts = scroll_parts();
    bar_geom geom[2];
    bool shown[2] = { false, false };
    for (int axis = 0; axis < 2; axis++) {
        shown[axis] = bar_geometry(widget, axis, &geom[axis]);
        if (!shown[axis] ||
            wui_tk_scene_begin_part(paint->scene, (uint64_t)axis + 1u) != WUI_TK_OK) {
            continue;
        }
        unsigned pseudo = bar_pseudo(st->bar_state[axis]);
        wui_tk_color track_bg = st->bar_state[axis] == BAR_IDLE
            ? (wui_tk_color){ 0 } : wui_tk_rgba(127u, 132u, 156u, 0x1Au);
        wui_tk_paint_box_style track = part_box(widget, parts->track, pseudo, track_bg);
        wui_tk_paint_box_style thumb = part_box(
            widget, parts->thumb, pseudo, wui_tk_rgba(127u, 132u, 156u, 255u));
        if (wui_tk_paint_box(paint, to_local(widget, geom[axis].track), &track, NULL)) {
            (void)wui_tk_paint_box(paint, to_local(widget, geom[axis].thumb), &thumb, NULL);
        }
        (void)wui_tk_scene_end_scope(paint->scene);
    }
    if (shown[0] && shown[1] &&
        wui_tk_scene_begin_part(paint->scene, 3u) == WUI_TK_OK) {
        wui_tk_rect2i corner = wui_tk_rect2i_make(
            geom[1].track.x, geom[0].track.y, geom[1].track.width, geom[0].track.height);
        wui_tk_paint_box_style box = part_box(
            widget, parts->corner, WUI_TK_CSS_PSEUDO_NONE, (wui_tk_color){ 0 });
        (void)wui_tk_paint_box(paint, to_local(widget, corner), &box, NULL);
        (void)wui_tk_scene_end_scope(paint->scene);
    }
}

/* Returns the hit-test rectangle of axis, widened to the hover thickness so cold presses
   match the expanded hover lane while keeping the idle rendered bar slim. */
static wui_tk_rect2i bar_hit_rect(const wui_tk_widget *widget, int axis, const bar_geom *geom) {
    int32_t hover_thick = bar_thickness(widget, axis, BAR_HOVER);
    wui_tk_rect2i viewport = padding_box(widget);
    wui_tk_rect2i hit = geom->track;
    if (axis == 1) {
        if (hover_thick > hit.width) {
            int32_t max_w = viewport.width > 0 ? viewport.width : hit.width;
            int32_t w = hover_thick < max_w ? hover_thick : max_w;
            hit.x = wui_tk_rect2i_end(hit).x - w;
            hit.width = w;
        }
    } else if (hover_thick > hit.height) {
        int32_t max_h = viewport.height > 0 ? viewport.height : hit.height;
        int32_t h = hover_thick < max_h ? hover_thick : max_h;
        hit.y = wui_tk_rect2i_end(hit).y - h;
        hit.height = h;
    }
    return hit;
}

bool wui_tk_scroll_bar_at(const wui_tk_widget *widget, wui_tk_vec2i pos, wui_tk_scroll_hit *out) {
    if (!widget || !widget->impl.scroll) {
        return false;
    }
    for (int axis = 1; axis >= 0; axis--) {
        bar_geom geom;
        if (bar_geometry(widget, axis, &geom) &&
            wui_tk_rect2i_contains(bar_hit_rect(widget, axis, &geom), pos)) {
            if (out) {
                int32_t at = axis_of(pos, axis);
                int32_t thumb_at = axis_of(wui_tk_rect2i_pos(geom.thumb), axis);
                int32_t thumb_end = axis_of(wui_tk_rect2i_end(geom.thumb), axis);
                out->widget = (wui_tk_widget *)widget;
                out->axis = (uint8_t)axis;
                /* Match the full hit lane thickness along the thumb span so presses on track
                   side gutters grab the thumb instead of paging the track. */
                out->thumb = at >= thumb_at && at < thumb_end;
            }
            return true;
        }
    }
    return false;
}

void wui_tk_scroll_debug_parts(const wui_tk_widget *widget, struct wui_tk_debug_parts *out) {
    for (int axis = 0; axis < 2; axis++) {
        bar_geom geom;
        if (widget->impl.scroll && bar_geometry(widget, axis, &geom)) {
            wui_tk_debug_part(out, "scrollbar", axis, geom.track);
            wui_tk_debug_part(out, "scrollbar-thumb", axis, geom.thumb);
        }
    }
}

static void set_bar_state(wui_tk_widget *widget, int axis, uint8_t state) {
    wui_tk_widget_scroll *st = widget ? widget->impl.scroll : NULL;
    if (!st || st->bar_state[axis] == state) {
        return;
    }
    st->bar_state[axis] = state;
    wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static bool dragging(const wui_tk_surface *surface, const wui_tk_widget *widget, int axis) {
    return surface->impl.scroll_drag == widget && surface->impl.scroll_drag_axis == axis;
}

void wui_tk_scroll_set_hover(wui_tk_surface *surface, const wui_tk_scroll_hit *hit) {
    wui_tk_widget *previous = surface->impl.scroll_hover;
    int previous_axis = surface->impl.scroll_hover_axis;
    if (hit && hit->widget == previous && hit->axis == previous_axis) {
        return;
    }
    if (previous && !dragging(surface, previous, previous_axis)) {
        set_bar_state(previous, previous_axis, BAR_IDLE);
    }
    surface->impl.scroll_hover = hit ? hit->widget : NULL;
    surface->impl.scroll_hover_axis = hit ? hit->axis : 0u;
    if (hit && !dragging(surface, hit->widget, hit->axis)) {
        set_bar_state(hit->widget, hit->axis, BAR_HOVER);
    }
}

static int32_t page_size(const wui_tk_widget *widget, int axis) {
    int32_t page = axis_of(wui_tk_rect2i_size(padding_box(widget)), axis);
    return page > 0 ? page : 1;
}

void wui_tk_scroll_bar_press(
    wui_tk_surface *surface,
    const wui_tk_scroll_hit *hit,
    wui_tk_vec2i pos,
    uint32_t modifiers) {
    wui_tk_widget *widget = hit->widget;
    bar_geom geom;
    if (!widget || !bar_geometry(widget, hit->axis, &geom)) {
        return;
    }
    int axis = hit->axis;
    int32_t at = axis_of(pos, axis);
    set_bar_state(widget, axis, BAR_ACTIVE);
    /* Recompute after entering BAR_ACTIVE so scroll_grab matches active track padding and
       thumb minimum length used by wui_tk_scroll_drag_event(). */
    bar_geom active_geom;
    if (bar_geometry(widget, axis, &active_geom)) {
        geom = active_geom;
    }
    int32_t thumb_at = axis_of(wui_tk_rect2i_pos(geom.thumb), axis);
    surface->impl.scroll_drag = widget;
    surface->impl.scroll_drag_axis = (uint8_t)axis;
    surface->impl.scroll_drag_thumb = hit->thumb;
    surface->impl.scroll_grab = wui_tk_sat_i32((int64_t)at - thumb_at);
    if (!hit->thumb) {
        wui_tk_widget_scroll *st = widget->impl.scroll;
        wui_tk_vec2i target = st->offset;
        int32_t page = page_size(widget, axis);
        axis_set(&target, axis, wui_tk_sat_i32(
            (int64_t)axis_of(target, axis) + (at < thumb_at ? -(int64_t)page : (int64_t)page)));
        (void)scroll_by_user(widget, st, target, modifiers);
    }
}

static void end_drag(wui_tk_surface *surface, wui_tk_vec2i pos) {
    wui_tk_widget *widget = surface->impl.scroll_drag;
    int axis = surface->impl.scroll_drag_axis;
    surface->impl.scroll_drag = NULL;
    surface->impl.scroll_drag_thumb = false;
    wui_tk_widget_scroll *st = widget ? widget->impl.scroll : NULL;
    if (surface->impl.scroll_hover == widget && surface->impl.scroll_hover_axis == axis) {
        surface->impl.scroll_hover = NULL;
    }
    /* Test release against hover geometry so releasing on the expanded hover track keeps it
       hovered instead of shrinking out from under the pointer. */
    uint8_t saved = st ? st->bar_state[axis] : BAR_IDLE;
    if (st) {
        st->bar_state[axis] = BAR_HOVER;
    }
    wui_tk_scroll_hit hit = { 0 };
    bool over = wui_tk_scroll_bar_at(widget, pos, &hit);
    if (st) {
        st->bar_state[axis] = saved;
    }
    set_bar_state(
        widget, axis, (over && hit.widget == widget && hit.axis == axis) ? BAR_HOVER : BAR_IDLE);
    if (over) {
        wui_tk_scroll_set_hover(surface, &hit);
    }
}

bool wui_tk_scroll_drag_event(wui_tk_surface *surface, const wui_tk_pointer_event *pointer) {
    wui_tk_widget *widget = surface->impl.scroll_drag;
    if (!widget) {
        return false;
    }
    if (wui_tk_widget_stale(surface, widget)) {
        surface->impl.scroll_drag = NULL;
        return false;
    }
    int axis = surface->impl.scroll_drag_axis;
    switch ((wui_tk_pointer_kind)pointer->kind) {
    case WUI_TK_POINTER_MOTION: {
        bar_geom geom;
        wui_tk_widget_scroll *st = widget->impl.scroll;
        if (surface->impl.scroll_drag_thumb && st && bar_geometry(widget, axis, &geom)) {
            int32_t max = axis_of(st->max, axis);
            int64_t moved = (int64_t)axis_of(pointer->pos, axis) - surface->impl.scroll_grab -
                            geom.run_start;
            wui_tk_vec2i target = st->offset;
            int32_t next = 0;
            if (geom.travel > 0 && max > 0) {
                if (moved <= 0) {
                    next = 0;
                } else if (moved >= geom.travel) {
                    next = max;
                } else {
                    next = wui_tk_sat_i32((moved * max + geom.travel / 2) / geom.travel);
                }
            }
            axis_set(&target, axis, next);
            (void)scroll_by_user(widget, st, target, pointer->mods);
        }
        return true;
    }
    case WUI_TK_POINTER_RELEASE:
        if (pointer->button == 0u) {
            end_drag(surface, pointer->pos);
        }
        return true;
    case WUI_TK_POINTER_PRESS:
        /* A primary press during the drag means the host lost the release, so the drag
           ends and the press takes its normal path. */
        if (pointer->button == 0u) {
            end_drag(surface, pointer->pos);
            return false;
        }
        return true;
    case WUI_TK_POINTER_LEAVE:
        return true;
    case WUI_TK_POINTER_SCROLL:
    case WUI_TK_POINTER_NONE:
    default:
        return false;
    }
}

/* Wheel, page, and reveal scrolling */

static bool can_move(const wui_tk_widget *widget, int axis, float direction) {
    const wui_tk_widget_scroll *st = widget->impl.scroll;
    if (!st || !st->laid_out || (wui_tk_widget_user_scroll_axes(widget) & axis_bit(axis)) == 0u) {
        return false;
    }
    int32_t offset = axis_of(st->offset, axis);
    return direction < 0.0f ? offset > 0 : offset < axis_of(st->max, axis);
}

static float wheel_step(const wui_tk_widget *widget) {
    return WHEEL_LINE_HEIGHTS * (float)wui_tk_widget_line_height(widget);
}

/* Hosts supply both axes together. Scalar wheel events (including scripted
   input and direct widget dispatch) still identify their axis by button. */
wui_tk_vec2f wui_tk_scroll_axes_raw(const wui_tk_pointer_event *p, bool *distance) {
    bool axes = p->scroll_x != 0.0f || p->scroll_y != 0.0f;
    *distance = !p->notches && (p->scroll_is_distance ||
        (axes && p->scroll_lines == 0 && p->scroll_delta == 0.0f));
    if (axes) {
        return wui_tk_vec2f_make(isfinite(p->scroll_x) ? p->scroll_x : 0.0f,
                                 isfinite(p->scroll_y) ? p->scroll_y : 0.0f);
    }
    float d = p->scroll_delta;
    if (!isfinite(d)) d = 0.0f;
    else if (d == 0.0f) {
        d = (float)p->scroll_lines;
        if (d == 0.0f && !*distance) {
            switch (p->button) {
            case WUI_TK_POINTER_WHEEL_UP:
            case WUI_TK_POINTER_WHEEL_RIGHT: d = 1.0f; break;
            case WUI_TK_POINTER_WHEEL_DOWN:
            case WUI_TK_POINTER_WHEEL_LEFT: d = -1.0f; break;
            default: break;
            }
        }
    }
    return wui_tk_pointer_is_horizontal_wheel(p)
        ? wui_tk_vec2f_make(d, 0.0f) : wui_tk_vec2f_make(0.0f, d);
}

static wui_tk_vec2f offset_delta(
    wui_tk_vec2f axes, bool distance, uint32_t mods, wui_tk_vec2f step) {
    axes.y = -axes.y;
    if (axes.x == 0.0f && (mods & WUI_TK_UI_MOD_SHIFT)) {
        axes.x = axes.y;
        axes.y = 0.0f;
    }
    if (!distance) {
        axes.x *= step.x;
        axes.y *= step.y;
    }
    return wui_tk_vec2f_make(isfinite(axes.x) ? axes.x : 0.0f, isfinite(axes.y) ? axes.y : 0.0f);
}

wui_tk_vec2f wui_tk_scroll_delta_px(const wui_tk_pointer_event *p, wui_tk_vec2f step_px) {
    if (!p || p->kind != WUI_TK_POINTER_SCROLL) return wui_tk_vec2f_splat(0.0f);
    bool distance;
    wui_tk_vec2f axes = wui_tk_scroll_axes_raw(p, &distance);
    return offset_delta(axes, distance, p->mods, step_px);
}

wui_tk_vec2f wui_tk_scroll_delta(const wui_tk_custom_event *event, wui_tk_vec2f step) {
    if (!event || !event->raw || event->raw->kind != WUI_TK_EVENT_POINTER ||
        event->raw->data.pointer.kind != WUI_TK_POINTER_SCROLL) {
        return wui_tk_vec2f_splat(0.0f);
    }
    return offset_delta(event->scroll, event->scroll_is_distance, event->raw->data.pointer.mods, step);
}

int32_t wui_tk_scroll_accumulate_steps(float *remainder, float delta, float step) {
    if (delta == 0.0f || !isfinite(delta) || !(step > 0.0f) || !isfinite(step)) return 0;
    /* Accumulate before dividing. Adding 1/40 of a row forty times in
       float can leave a terminal one report short. */
    double total = delta;
    if (remainder && isfinite(*remainder)) total += *remainder;
    double steps = total / step;
    if (!isfinite(steps)) {
        if (remainder) *remainder = 0.0f;
        if (isnan(steps)) return 0;
        return steps < 0 ? -SCROLL_STEP_LIMIT : SCROLL_STEP_LIMIT;
    }
    if (fabs(steps) >= SCROLL_STEP_LIMIT) {
        if (remainder) *remainder = 0.0f;
        return steps < 0 ? -SCROLL_STEP_LIMIT : SCROLL_STEP_LIMIT;
    }
    int32_t whole = (int32_t)steps;
    if (remainder) *remainder = (float)(total - (double)whole * step);
    return whole;
}

int32_t wui_tk_scroll_accumulate(float *remainder, float delta) {
    return wui_tk_scroll_accumulate_steps(remainder, delta, 1.0f);
}

int64_t wui_tk_scroll_clamp(int64_t offset, int64_t maximum, float *remainder) {
    if (maximum < 0) maximum = 0;
    if (offset < 0) offset = 0;
    if (offset > maximum) offset = maximum;
    if (remainder && ((offset == 0 && *remainder < 0.0f) ||
                      (offset == maximum && *remainder > 0.0f))) {
        *remainder = 0.0f;
    }
    return offset;
}

bool wui_tk_scroll_wheel(
    wui_tk_widget *start,
    const wui_tk_widget *stop,
    const wui_tk_pointer_event *pointer) {
    if (!start || !pointer) {
        return false;
    }
    bool distance;
    wui_tk_vec2f axes = wui_tk_scroll_axes_raw(pointer, &distance);
    wui_tk_vec2f delta = offset_delta(axes, distance, pointer->mods, wui_tk_vec2f_splat(1.0f));
    float pending[2] = { delta.x, delta.y };
    bool handled = false;
    wui_tk_surface *surface = start->impl.surface;
    /* Each axis belongs to the nearest container that can move on it. Commit
       a diagonal move in one action when both axes belong to the same box. */
    for (wui_tk_widget *w = start; w && (pending[0] || pending[1]); w = w->parent) {
        wui_tk_widget_scroll *st = w->impl.scroll;
        if (st && st->laid_out) {
            wui_tk_vec2i target = st->offset;
            float step = distance ? 1.0f : wheel_step(w);
            for (int axis = 0; axis < 2; axis++) {
                if (!pending[axis]) continue;
                if (!can_move(w, axis, pending[axis])) {
                    st->remainder[axis] = 0.0f;
                    continue;
                }
                float *rem = &st->remainder[axis];
                int32_t amount = wui_tk_scroll_accumulate(rem, pending[axis] * step);
                int64_t next = (int64_t)axis_of(target, axis) + amount;
                axis_set(&target, axis, (int32_t)wui_tk_scroll_clamp(next, axis_of(st->max, axis), rem));
                pending[axis] = 0.0f;
                handled = true;
            }
            if (!wui_tk_vec2i_eq(target, st->offset)) {
                (void)scroll_by_user(w, st, target, pointer->mods);
                /* A scroll action can detach the target or open a modal. */
                if ((!pending[0] && !pending[1]) || wui_tk_widget_stale(surface, w) ||
                    (surface && surface->impl.modal != stop) ||
                    (stop && !wui_tk_widget_is_ancestor(stop, w))) {
                    break;
                }
            }
        }
        if (w == stop) break;
    }
    return handled;
}

bool wui_tk_scroll_page(
    wui_tk_widget *start,
    const wui_tk_widget *stop,
    int direction,
    uint32_t modifiers) {
    for (wui_tk_widget *w = start; w; w = w->parent) {
        if (!w->impl.destroyed && can_move(w, 1, (float)direction)) {
            wui_tk_widget_scroll *st = w->impl.scroll;
            wui_tk_vec2i target = st->offset;
            target.y = wui_tk_sat_i32((int64_t)target.y + (int64_t)direction * page_size(w, 1));
            (void)scroll_by_user(w, st, target, modifiers);
            return true;
        }
        if (w == stop) {
            break;
        }
    }
    return false;
}

static int32_t reveal_delta(int32_t start, int32_t length, int32_t view_start, int32_t view_length) {
    int64_t end = (int64_t)start + length;
    int64_t view_end = (int64_t)view_start + view_length;
    if (start >= view_start && end <= view_end) {
        return 0;
    }
    if (length > view_length) {
        return (start <= view_start && end >= view_end) ? 0 : wui_tk_sat_i32((int64_t)start - view_start);
    }
    return start < view_start ? wui_tk_sat_i32((int64_t)start - view_start)
                              : wui_tk_sat_i32(end - view_end);
}

static void reveal_in(wui_tk_widget *container, const wui_tk_widget *target) {
    uint8_t axes = wui_tk_widget_scroll_axes(container);
    wui_tk_widget_scroll *st = container->impl.scroll;
    if (!axes || !st || !st->laid_out) {
        return;
    }
    wui_tk_rect2i view = padding_box(container);
    wui_tk_rect2i r = target->bounds;
    wui_tk_vec2i delta = wui_tk_vec2i_make(
        (axes & WUI_TK_SCROLL_AXIS_X) ? reveal_delta(r.x, r.width, view.x, view.width) : 0,
        (axes & WUI_TK_SCROLL_AXIS_Y) ? reveal_delta(r.y, r.height, view.y, view.height) : 0);
    if (delta.x != 0 || delta.y != 0) {
        (void)apply_offset(container, st, wui_tk_vec2i_add(st->offset, delta));
    }
}

static void reveal_now(wui_tk_widget *widget, bool css) {
    for (wui_tk_widget *p = widget->parent; p && !widget->impl.destroyed; p = p->parent) {
        if (p->ops && p->ops->reveal) {
            p->ops->reveal(p, widget);
        }
        if (css) {
            reveal_in(p, widget);
        }
    }
}

static bool layout_current(const wui_tk_widget *widget) {
    const wui_tk_widget *top = widget;
    while (top->parent) {
        top = top->parent;
    }
    return !wui_tk_widget_needs_layout(top);
}

void wui_tk_scroll_request_reveal(wui_tk_surface *surface, wui_tk_widget *widget) {
    if (!surface || !widget || widget->impl.destroyed) {
        return;
    }
    bool now = layout_current(widget);
    surface->impl.reveal = now ? NULL : widget;
    reveal_now(widget, now);
}

void wui_tk_scroll_flush_reveal(wui_tk_surface *surface) {
    wui_tk_widget *widget = surface->impl.reveal;
    if (!widget) {
        return;
    }
    if (wui_tk_widget_stale(surface, widget)) {
        surface->impl.reveal = NULL;
        return;
    }
    if (layout_current(widget)) {
        surface->impl.reveal = NULL;
        reveal_now(widget, true);
    }
}

wui_tk_status wui_tk_widget_scroll_into_view(wui_tk_widget *widget) {
    if (!widget || widget->impl.destroyed || !widget->impl.surface) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_scroll_request_reveal(widget->impl.surface, widget);
    return WUI_TK_OK;
}

void wui_tk_scroll_forget(wui_tk_surface *surface, const wui_tk_widget *subtree) {
    wui_tk_widget *drag = surface->impl.scroll_drag;
    if (drag && wui_tk_widget_is_ancestor(subtree, drag)) {
        if (drag->impl.scroll) {
            drag->impl.scroll->bar_state[surface->impl.scroll_drag_axis] = BAR_IDLE;
        }
        surface->impl.scroll_drag = NULL;
    }
    wui_tk_widget *hover = surface->impl.scroll_hover;
    if (hover && wui_tk_widget_is_ancestor(subtree, hover)) {
        if (hover->impl.scroll) {
            hover->impl.scroll->bar_state[surface->impl.scroll_hover_axis] = BAR_IDLE;
        }
        surface->impl.scroll_hover = NULL;
    }
    if (surface->impl.reveal && wui_tk_widget_is_ancestor(subtree, surface->impl.reveal)) {
        surface->impl.reveal = NULL;
    }
}
