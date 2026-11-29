/* Retained widget tree nodes, built-in control painting, and event handling. */

#include "ui/ui_internal.h"

#include "base/unicode.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static char *wdg_dup_str(wui_tk_str s) {
    if (wui_tk_str_is_empty(s)) {
        return NULL;
    }
    char *out = (char *)malloc(s.len + 1u);
    if (!out) {
        return NULL;
    }
    memcpy(out, s.data, s.len);
    out[s.len] = '\0';
    return out;
}

static wui_tk_palette wdg_palette(const struct wui_tk_widget *w) {
    if (w && w->surface) {
        return w->surface->palette;
    }
    return wui_tk_palette_preset(WUI_TK_THEME_DARK);
}

static wui_tk_metrics wdg_metrics(const struct wui_tk_widget *w) {
    if (w && w->surface && w->surface->metrics.scale > 0.0f) {
        return w->surface->metrics;
    }
    float dpi = (w && w->style_scale.dpi_scale > 0.0f) ? w->style_scale.dpi_scale : 1.0f;
    return wui_tk_metrics_default(dpi);
}

static wui_tk_font_system *wdg_fonts(const struct wui_tk_widget *w) {
    return (w && w->surface) ? w->surface->fonts : NULL;
}

static wui_tk_rect2f wdg_bounds_f(const struct wui_tk_widget *w) {
    return wui_tk_rect2f_make(
        (float)w->bounds.x, (float)w->bounds.y,
        (float)w->bounds.width, (float)w->bounds.height);
}

static uint32_t wdg_paint_flags(const struct wui_tk_widget *w) {
    uint32_t f = WUI_TK_STATE_NONE;
    if ((w->pseudo_flags & WUI_TK_CSS_PSEUDO_HOVER) != 0u) f |= WUI_TK_STATE_HOVERED;
    if ((w->pseudo_flags & WUI_TK_CSS_PSEUDO_ACTIVE) != 0u) f |= WUI_TK_STATE_ACTIVE;
    if ((w->pseudo_flags & WUI_TK_CSS_PSEUDO_FOCUS) != 0u) f |= WUI_TK_STATE_FOCUSED;
    if ((w->pseudo_flags & WUI_TK_CSS_PSEUDO_CHECKED) != 0u || w->checked) f |= WUI_TK_STATE_CHECKED;
    if ((w->pseudo_flags & WUI_TK_CSS_PSEUDO_DISABLED) != 0u || w->disabled) f |= WUI_TK_STATE_DISABLED;
    if (w->primary) f |= WUI_TK_STATE_PRIMARY;
    return f;
}

static void wdg_paint_css_box_bg(struct wui_tk_widget *w, wui_tk_scene *scene) {
    const wui_tk_css_style *st = &w->style;
    bool has_bg = (st->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u && st->bg_color.a > 0u;
    bool has_border = (st->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u && st->border_color.a > 0u;
    if (!has_bg && !has_border) {
        return;
    }
    wui_tk_color bg = has_bg ? st->bg_color : wui_tk_rgba(0u, 0u, 0u, 0u);
    wui_tk_color border = has_border ? st->border_color : wui_tk_rgba(0u, 0u, 0u, 0u);
    float op = wui_tk_css_effective_opacity(st);
    bg = wui_tk_color_with_alpha(bg, op);
    border = wui_tk_color_with_alpha(border, op);
    float bw = has_border ? wui_tk_css_value_resolve(st->border_width, 0.0f, 0.0f, &w->style_scale) : 0.0f;
    float rad = wui_tk_css_value_resolve(st->border_radius, 0.0f, 0.0f, &w->style_scale);
    (void)wui_tk_scene_add_rect(scene, wdg_bounds_f(w), bg, rad, border, bw, WUI_TK_CORNER_ALL);
}

/* Box container ops */
static void box_paint(struct wui_tk_widget *w, wui_tk_scene *scene) {
    wdg_paint_css_box_bg(w, scene);
}

/* Label ops */
static wui_tk_vec2i label_measure(struct wui_tk_widget *w, wui_tk_vec2i avail) {
    wui_tk_metrics m = wdg_metrics(w);
    float font_px = w->style.has_flags & WUI_TK_CSS_HAS_FONT_SIZE
        ? wui_tk_css_value_resolve(w->style.font_size, 0.0f, m.body_size * m.scale, &w->style_scale)
        : floorf(m.body_size * m.scale + 0.5f);
    wui_tk_font_role role = (w->style.font_weight >= 600) ? WUI_TK_FONT_BOLD : WUI_TK_FONT_REGULAR;
    float wrap_w = (w->label_wrap && avail.x > 0) ? (float)avail.x : 0.0f;
    wui_tk_str txt = wui_tk_str_from(w->text, w->text_len);
    wui_tk_vec2f sz = wui_tk_ui_measure_text(wdg_fonts(w), role, font_px, txt, wrap_w);
    return wui_tk_vec2i_make((int32_t)ceilf(sz.x), (int32_t)ceilf(sz.y));
}

static void label_paint(struct wui_tk_widget *w, wui_tk_scene *scene) {
    wdg_paint_css_box_bg(w, scene);
    wui_tk_str txt = wui_tk_str_from(w->text, w->text_len);
    if (wui_tk_str_is_empty(txt)) {
        return;
    }
    wui_tk_palette pal = wdg_palette(w);
    wui_tk_metrics m = wdg_metrics(w);
    wui_tk_color col = (w->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? w->style.text_color
        : (w->disabled ? pal.text_muted : pal.text_primary);
    col = wui_tk_color_with_alpha(col, wui_tk_css_effective_opacity(&w->style));
    float font_px = (w->style.has_flags & WUI_TK_CSS_HAS_FONT_SIZE) != 0u
        ? wui_tk_css_value_resolve(w->style.font_size, 0.0f, m.body_size * m.scale, &w->style_scale)
        : floorf(m.body_size * m.scale + 0.5f);
    wui_tk_font_role role = (w->style.font_weight >= 600) ? WUI_TK_FONT_BOLD : WUI_TK_FONT_REGULAR;

    wui_tk_rect2f r = wdg_bounds_f(w);
    float cap_c = wui_tk_ui_cap_center(wdg_fonts(w), role, font_px);
    wui_tk_vec2f tsz = wui_tk_ui_measure_text(wdg_fonts(w), role, font_px, txt, w->label_wrap ? r.width : 0.0f);
    float x = r.x;
    if (w->label_align == WUI_TK_LABEL_CENTER) {
        x = r.x + (r.width - tsz.x) * 0.5f;
    } else if (w->label_align == WUI_TK_LABEL_RIGHT) {
        x = r.x + r.width - tsz.x;
    }
    float y = (r.y + r.height * 0.5f) - cap_c;
    (void)wui_tk_scene_add_text_run(
        scene, wui_tk_rect2f_make(x, y, tsz.x, tsz.y), txt, role, font_px,
        w->label_wrap ? r.width : 0.0f, col);
}

/* Button ops */
static wui_tk_vec2i button_measure(struct wui_tk_widget *w, wui_tk_vec2i avail) {
    (void)avail;
    wui_tk_metrics m = wdg_metrics(w);
    wui_tk_vec2f sz = wui_tk_measure_button(
        &m, wdg_fonts(w), wui_tk_str_from(w->text, w->text_len), w->primary != 0u);
    return wui_tk_vec2i_make((int32_t)ceilf(sz.x), (int32_t)ceilf(sz.y));
}

static void button_paint(struct wui_tk_widget *w, wui_tk_scene *scene) {
    wui_tk_slice sl = {0};
    wui_tk_rect2f r = wdg_bounds_f(w);
    if (wui_tk_slice_reset(&sl, r) == WUI_TK_OK) {
        wui_tk_palette pal = wdg_palette(w);
        wui_tk_metrics m = wdg_metrics(w);
        if ((w->style.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u && !w->primary) {
            pal.surface_hover = w->style.bg_color;
        }
        if ((w->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u) {
            pal.text_primary = w->style.text_color;
        }
        (void)wui_tk_paint_button(
            &sl, &pal, &m, wdg_fonts(w), r,
            wui_tk_str_from(w->text, w->text_len), wdg_paint_flags(w));
        (void)wui_tk_slice_commit(scene, &sl);
        wui_tk_slice_destroy(&sl);
    }
}

static bool button_event(struct wui_tk_widget *w, const wui_tk_ui_event *ev) {
    if (w->disabled) {
        return false;
    }
    if (ev->kind == WUI_TK_EVENT_POINTER &&
        ev->data.pointer.button == WUI_TK_MOUSE_LEFT &&
        wui_tk_rect2i_contains(w->bounds, ev->data.pointer.pos)) {
        if (ev->data.pointer.kind == WUI_TK_POINTER_PRESS) {
            return true;
        }
        if (ev->data.pointer.kind == WUI_TK_POINTER_RELEASE) {
            wui_tk_widget_fire_action(w, WUI_TK_ACTION_ACTIVATE, 0, 0);
            return true;
        }
    }
    if (ev->kind == WUI_TK_EVENT_KEY && ev->data.key.pressed &&
        (ev->data.key.keycode == WUI_TK_KEY_RETURN || ev->data.key.keycode == ' ')) {
        wui_tk_widget_fire_action(w, WUI_TK_ACTION_ACTIVATE, 0, 0);
        return true;
    }
    return false;
}

/* Checkbox ops */
static wui_tk_vec2i checkbox_measure(struct wui_tk_widget *w, wui_tk_vec2i avail) {
    (void)avail;
    wui_tk_metrics m = wdg_metrics(w);
    float frame_h = wui_tk_metrics_frame_height(&m);
    float box_side = wui_tk_min_f(frame_h, floorf(18.0f * m.scale + 0.5f));
    float font_px = floorf(m.body_size * m.scale + 0.5f);
    wui_tk_str txt = wui_tk_str_from(w->text, w->text_len);
    float tw = wui_tk_str_is_empty(txt)
        ? 0.0f
        : (8.0f * m.scale + wui_tk_ui_measure_text(wdg_fonts(w), WUI_TK_FONT_REGULAR, font_px, txt, 0.0f).x);
    return wui_tk_vec2i_make((int32_t)ceilf(box_side + tw), (int32_t)ceilf(frame_h));
}

static void checkbox_paint(struct wui_tk_widget *w, wui_tk_scene *scene) {
    wui_tk_slice sl = {0};
    wui_tk_rect2f r = wdg_bounds_f(w);
    if (wui_tk_slice_reset(&sl, r) == WUI_TK_OK) {
        wui_tk_palette pal = wdg_palette(w);
        wui_tk_metrics m = wdg_metrics(w);
        (void)wui_tk_paint_checkbox(
            &sl, &pal, &m, wdg_fonts(w), r,
            wui_tk_str_from(w->text, w->text_len), wdg_paint_flags(w));
        (void)wui_tk_slice_commit(scene, &sl);
        wui_tk_slice_destroy(&sl);
    }
}

static bool checkbox_event(struct wui_tk_widget *w, const wui_tk_ui_event *ev) {
    if (w->disabled) {
        return false;
    }
    if (ev->kind == WUI_TK_EVENT_POINTER &&
        ev->data.pointer.button == WUI_TK_MOUSE_LEFT &&
        wui_tk_rect2i_contains(w->bounds, ev->data.pointer.pos)) {
        if (ev->data.pointer.kind == WUI_TK_POINTER_PRESS) {
            return true;
        }
        if (ev->data.pointer.kind == WUI_TK_POINTER_RELEASE) {
            w->checked = w->checked ? 0u : 1u;
            wui_tk_widget_set_pseudo(w, WUI_TK_CSS_PSEUDO_CHECKED, w->checked != 0u);
            wui_tk_widget_fire_action(w, WUI_TK_ACTION_CHANGE, 0, (int32_t)w->checked);
            return true;
        }
    }
    return false;
}

/* Input ops */
static wui_tk_vec2i input_measure(struct wui_tk_widget *w, wui_tk_vec2i avail) {
    (void)avail;
    wui_tk_metrics m = wdg_metrics(w);
    float frame_h = wui_tk_metrics_frame_height(&m);
    float default_w = 180.0f * m.scale;
    return wui_tk_vec2i_make((int32_t)ceilf(default_w), (int32_t)ceilf(frame_h));
}

static void input_paint(struct wui_tk_widget *w, wui_tk_scene *scene) {
    wui_tk_slice sl = {0};
    wui_tk_rect2f r = wdg_bounds_f(w);
    if (wui_tk_slice_reset(&sl, r) == WUI_TK_OK) {
        wui_tk_palette pal = wdg_palette(w);
        wui_tk_metrics m = wdg_metrics(w);
        (void)wui_tk_paint_input(
            &sl, &pal, &m, wdg_fonts(w), r,
            wui_tk_str_from(w->text, w->text_len),
            wui_tk_cstr(w->placeholder),
            w->cursor_byte, w->sel_anchor_byte, w->scroll_x, wdg_paint_flags(w));
        (void)wui_tk_slice_commit(scene, &sl);
        wui_tk_slice_destroy(&sl);
    }
}

static bool input_event(struct wui_tk_widget *w, const wui_tk_ui_event *ev) {
    if (w->disabled || w->read_only) {
        return false;
    }
    if (ev->kind == WUI_TK_EVENT_TEXT && !wui_tk_str_is_empty(ev->data.text)) {
        size_t need = w->text_len + ev->data.text.len + 1u;
        if (need > w->text_cap) {
            size_t next_cap = w->text_cap > 0u ? w->text_cap * 2u : 64u;
            while (next_cap < need) next_cap *= 2u;
            char *next = (char *)realloc(w->text, next_cap);
            if (!next) return false;
            w->text = next;
            w->text_cap = next_cap;
        }
        size_t cur = w->cursor_byte <= w->text_len ? w->cursor_byte : w->text_len;
        if (cur < w->text_len) {
            memmove(w->text + cur + ev->data.text.len, w->text + cur, w->text_len - cur);
        }
        memcpy(w->text + cur, ev->data.text.data, ev->data.text.len);
        w->text_len += ev->data.text.len;
        w->text[w->text_len] = '\0';
        w->cursor_byte = cur + ev->data.text.len;
        w->sel_anchor_byte = w->cursor_byte;
        wui_tk_widget_fire_action(w, WUI_TK_ACTION_CHANGE, 0, 0);
        return true;
    }
    if (ev->kind == WUI_TK_EVENT_KEY && ev->data.key.pressed) {
        if (ev->data.key.keycode == WUI_TK_KEY_BACKSPACE && w->cursor_byte > 0u && w->text) {
            size_t cur = w->cursor_byte <= w->text_len ? w->cursor_byte : w->text_len;
            size_t prev = cur - 1u;
            while (prev > 0u && (((uint8_t)w->text[prev] & 0xC0u) == 0x80u)) prev--;
            memmove(w->text + prev, w->text + cur, w->text_len - cur + 1u);
            w->text_len -= (cur - prev);
            w->cursor_byte = prev;
            w->sel_anchor_byte = prev;
            wui_tk_widget_fire_action(w, WUI_TK_ACTION_CHANGE, 0, 0);
            return true;
        }
        if (ev->data.key.keycode == WUI_TK_KEY_RETURN) {
            wui_tk_widget_fire_action(w, WUI_TK_ACTION_ACTIVATE, 0, 0);
            return true;
        }
    }
    return false;
}

/* Dropdown ops */
static wui_tk_vec2i dropdown_measure(struct wui_tk_widget *w, wui_tk_vec2i avail) {
    (void)avail;
    wui_tk_metrics m = wdg_metrics(w);
    float frame_h = wui_tk_metrics_frame_height(&m);
    return wui_tk_vec2i_make((int32_t)ceilf(160.0f * m.scale), (int32_t)ceilf(frame_h));
}

static void dropdown_paint(struct wui_tk_widget *w, wui_tk_scene *scene) {
    wui_tk_palette pal = wdg_palette(w);
    wui_tk_metrics m = wdg_metrics(w);
    wui_tk_rect2f r = wdg_bounds_f(w);
    wui_tk_color fill = w->disabled ? wui_tk_color_with_alpha(pal.field, 0.5f) : pal.field;
    wui_tk_color border = w->dropdown_open ? pal.accent : pal.border_strong;
    (void)wui_tk_scene_add_rect(
        scene, r, fill, 3.0f * m.scale, border, w->disabled ? 0.0f : wui_tk_max_f(1.0f, m.scale),
        WUI_TK_CORNER_ALL);
    if (w->dropdown_count > 0u && w->dropdown_selected < w->dropdown_count) {
        wui_tk_slice sl = {0};
        if (wui_tk_slice_reset(&sl, r) == WUI_TK_OK) {
            float font_px = floorf(m.body_size * m.scale + 0.5f);
            wui_tk_rect2f tf = wui_tk_rect2f_make(
                r.x + 8.0f * m.scale, r.y, wui_tk_max_f(1.0f, r.width - 28.0f * m.scale), r.height);
            (void)wui_tk_paint_aligned_text(
                &sl, &m, wdg_fonts(w), tf, w->dropdown_items[w->dropdown_selected].label,
                WUI_TK_FONT_REGULAR, font_px, w->disabled ? pal.text_muted : pal.text_primary, false);
            (void)wui_tk_slice_commit(scene, &sl);
            wui_tk_slice_destroy(&sl);
        }
    }
    (void)wui_tk_scene_add_chevron(
        scene, wui_tk_vec2f_make(r.x + r.width - 11.0f * m.scale, r.y + r.height * 0.5f),
        8.0f * m.scale, w->dropdown_open ? -90.0f : 90.0f, pal.text_secondary, 1.5f * m.scale);
}

static bool dropdown_event(struct wui_tk_widget *w, const wui_tk_ui_event *ev) {
    if (w->disabled || w->dropdown_count == 0u) {
        return false;
    }
    if (ev->kind == WUI_TK_EVENT_POINTER &&
        ev->data.pointer.button == WUI_TK_MOUSE_LEFT &&
        wui_tk_rect2i_contains(w->bounds, ev->data.pointer.pos)) {
        if (ev->data.pointer.kind == WUI_TK_POINTER_PRESS) {
            return true;
        }
        if (ev->data.pointer.kind == WUI_TK_POINTER_RELEASE) {
            w->dropdown_selected = (w->dropdown_selected + 1u) % w->dropdown_count;
            wui_tk_widget_fire_action(w, WUI_TK_ACTION_CHANGE, (int32_t)w->dropdown_selected, 0);
            return true;
        }
    }
    return false;
}

/* Scrollview ops */
static wui_tk_vec2i scrollview_measure(struct wui_tk_widget *w, wui_tk_vec2i avail) {
    int32_t max_w = 0;
    int32_t max_h = 0;
    for (struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
        if (c->hidden) continue;
        wui_tk_vec2i cm = c->ops && c->ops->measure ? c->ops->measure(c, avail) : wui_tk_vec2i_make(0, 0);
        if (cm.x > max_w) max_w = cm.x;
        if (cm.y > max_h) max_h = cm.y;
    }
    return wui_tk_vec2i_make(max_w, max_h);
}

static void scrollview_paint(struct wui_tk_widget *w, wui_tk_scene *scene) {
    wdg_paint_css_box_bg(w, scene);
}

static bool scrollview_event(struct wui_tk_widget *w, const wui_tk_ui_event *ev) {
    if (ev->kind == WUI_TK_EVENT_POINTER && ev->data.pointer.kind == WUI_TK_POINTER_SCROLL) {
        float step = w->scroll_step > 0 ? (float)w->scroll_step : 24.0f;
        w->scroll_y = wui_tk_max_f(0.0f, w->scroll_y - ev->data.pointer.scroll_y * step);
        wui_tk_widget_invalidate_layout(w);
        return true;
    }
    return false;
}

/* Slice node ops (embeds wui_tk_imm or external wui_tk_slice inside flex layout) */
static wui_tk_vec2i slice_measure(struct wui_tk_widget *w, wui_tk_vec2i avail) {
    if (w->slice_measure) {
        wui_tk_vec2f sz = w->slice_measure(
            wui_tk_vec2f_make((float)avail.x, (float)avail.y), w->slice_userdata);
        return wui_tk_vec2i_make((int32_t)ceilf(sz.x), (int32_t)ceilf(sz.y));
    }
    if (w->slice_natural_size.x > 0.0f || w->slice_natural_size.y > 0.0f) {
        return wui_tk_vec2i_make(
            (int32_t)ceilf(w->slice_natural_size.x),
            (int32_t)ceilf(w->slice_natural_size.y));
    }
    if (w->external_slice &&
        (w->external_slice->bounds.width > 0.0f || w->external_slice->bounds.height > 0.0f)) {
        return wui_tk_vec2i_make(
            (int32_t)ceilf(w->external_slice->bounds.width),
            (int32_t)ceilf(w->external_slice->bounds.height));
    }
    return wui_tk_vec2i_make(0, 0);
}

static void slice_paint(struct wui_tk_widget *w, wui_tk_scene *scene) {
    wdg_paint_css_box_bg(w, scene);
    wui_tk_rect2f r = wdg_bounds_f(w);
    if (wui_tk_rect2f_is_empty(r)) {
        return;
    }
    if (w->slice_paint) {
        wui_tk_slice *target = w->external_slice ? w->external_slice : &w->owned_slice;
        wui_tk_rect2f local = wui_tk_rect2f_make(0.0f, 0.0f, r.width, r.height);
        if (w->slice_imm) {
            if (wui_tk_imm_begin_slice(w->slice_imm, target, local) == WUI_TK_OK) {
                w->slice_paint(target, w->slice_imm, local, w->slice_userdata);
                (void)wui_tk_imm_end_slice(w->slice_imm);
            }
        } else if (wui_tk_slice_reset(target, local) == WUI_TK_OK) {
            w->slice_paint(target, NULL, local, w->slice_userdata);
        }
        (void)wui_tk_slice_commit_translated(
            scene, target, wui_tk_vec2f_make(r.x, r.y), r);
    } else if (w->external_slice) {
        (void)wui_tk_slice_commit_translated(
            scene, w->external_slice,
            wui_tk_vec2f_make(r.x - w->external_slice->bounds.x, r.y - w->external_slice->bounds.y),
            r);
    }
}

static void slice_destroy(struct wui_tk_widget *w) {
    wui_tk_slice_destroy(&w->owned_slice);
}

static const wui_tk_widget_ops OPS_BOX = {
    "box", "box", NULL, NULL, NULL, box_paint, NULL, NULL, false, false
};
static const wui_tk_widget_ops OPS_LABEL = {
    "label", "label", "label", label_measure, NULL, label_paint, NULL, NULL, false, false
};
static const wui_tk_widget_ops OPS_BUTTON = {
    "button", "button", "button", button_measure, NULL, button_paint, button_event, NULL, true, false
};
static const wui_tk_widget_ops OPS_CHECKBOX = {
    "checkbox", "checkbox", "checkbox", checkbox_measure, NULL, checkbox_paint, checkbox_event, NULL, true, false
};
static const wui_tk_widget_ops OPS_INPUT = {
    "input", "input", "text-input", input_measure, NULL, input_paint, input_event, NULL, true, true
};
static const wui_tk_widget_ops OPS_DROPDOWN = {
    "dropdown", "dropdown", "dropdown", dropdown_measure, NULL, dropdown_paint, dropdown_event, NULL, true, false
};
static const wui_tk_widget_ops OPS_SCROLLVIEW = {
    "scrollview", "scrollview", "scrollview", scrollview_measure, NULL, scrollview_paint, scrollview_event, NULL, false, true
};
static const wui_tk_widget_ops OPS_SLICE = {
    "slice", "slice", "slice", slice_measure, NULL, slice_paint, NULL, slice_destroy, false, true
};

static const wui_tk_widget_ops *ops_for_kind(uint32_t kind) {
    switch (kind) {
        case WUI_TK_NODE_ROW:
        case WUI_TK_NODE_COLUMN:
        case WUI_TK_NODE_STACK:
            return &OPS_BOX;
        case WUI_TK_NODE_LABEL:
            return &OPS_LABEL;
        case WUI_TK_NODE_BUTTON:
            return &OPS_BUTTON;
        case WUI_TK_NODE_CHECKBOX:
            return &OPS_CHECKBOX;
        case WUI_TK_NODE_INPUT:
            return &OPS_INPUT;
        case WUI_TK_NODE_DROPDOWN:
            return &OPS_DROPDOWN;
        case WUI_TK_NODE_SCROLLVIEW:
            return &OPS_SCROLLVIEW;
        case WUI_TK_NODE_SLICE:
            return &OPS_SLICE;
        default:
            return &OPS_BOX;
    }
}

struct wui_tk_widget *wui_tk_widget_alloc(uint32_t kind) {
    struct wui_tk_widget *w = (struct wui_tk_widget *)calloc(1u, sizeof(*w));
    if (!w) {
        return NULL;
    }
    w->kind = kind;
    w->ops = ops_for_kind(kind);
    w->focusable = w->ops->focusable ? 1u : 0u;
    w->owns_storage = 1u;
    w->style_scale = wui_tk_css_scale_default();
    w->style.opacity = 1.0f;
    w->style.flex_shrink = 1.0f;
    w->invalidation = WUI_TK_INV_MEASURE | WUI_TK_INV_LAYOUT;
    if (kind == WUI_TK_NODE_COLUMN) {
        w->box_direction = 1u;
    } else if (kind == WUI_TK_NODE_STACK) {
        w->box_direction = 2u;
    }
    return w;
}

void wui_tk_widget_free_subtree(struct wui_tk_widget *w) {
    if (!w) {
        return;
    }
    w->destroyed = 1u;
    struct wui_tk_widget *c = w->first_child;
    while (c) {
        struct wui_tk_widget *next = c->next_sibling;
        c->parent = NULL;
        wui_tk_widget_free_subtree(c);
        c = next;
    }
    w->first_child = w->last_child = NULL;
    w->child_count = 0u;

    if (w->ops && w->ops->destroy) {
        w->ops->destroy(w);
    }
    if (w->surface) {
        if (w->surface->focused == w) w->surface->focused = NULL;
        if (w->surface->hovered == w) w->surface->hovered = NULL;
        if (w->surface->captured == w) w->surface->captured = NULL;
    }
    free(w->class_name);
    free(w->id_name);
    free(w->tag_name);
    free(w->debug_key);
    free(w->text);
    free(w->placeholder);
    for (size_t i = 0u; i < w->dropdown_count; i++) {
        free((void *)w->dropdown_items[i].label.data);
        free((void *)w->dropdown_items[i].value.data);
    }
    free(w->dropdown_items);
    if (w->owns_storage) {
        free(w);
    }
}

static void wdg_propagate_surface(struct wui_tk_widget *w, struct wui_tk_surface *s) {
    w->surface = s;
    w->style_valid = 0u;
    for (struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
        wdg_propagate_surface(c, s);
    }
}

bool wui_tk_widget_add_child(struct wui_tk_widget *parent, struct wui_tk_widget *child) {
    if (!parent || !child || child->parent != NULL || child == parent) {
        return false;
    }
    child->parent = parent;
    child->prev_sibling = parent->last_child;
    child->next_sibling = NULL;
    if (parent->last_child) {
        parent->last_child->next_sibling = child;
    } else {
        parent->first_child = child;
    }
    parent->last_child = child;
    parent->child_count++;
    wdg_propagate_surface(child, parent->surface);
    wui_tk_widget_invalidate_layout(parent);
    return true;
}

void wui_tk_widget_detach(struct wui_tk_widget *child) {
    if (!child || !child->parent) {
        return;
    }
    struct wui_tk_widget *p = child->parent;
    if (child->prev_sibling) {
        child->prev_sibling->next_sibling = child->next_sibling;
    } else {
        p->first_child = child->next_sibling;
    }
    if (child->next_sibling) {
        child->next_sibling->prev_sibling = child->prev_sibling;
    } else {
        p->last_child = child->prev_sibling;
    }
    child->parent = NULL;
    child->prev_sibling = NULL;
    child->next_sibling = NULL;
    if (p->child_count > 0u) {
        p->child_count--;
    }
    wdg_propagate_surface(child, NULL);
    wui_tk_widget_invalidate_layout(p);
}

void wui_tk_widget_invalidate_layout(struct wui_tk_widget *w) {
    for (struct wui_tk_widget *p = w; p; p = p->parent) {
        p->invalidation |= (WUI_TK_INV_MEASURE | WUI_TK_INV_LAYOUT);
    }
}

void wui_tk_widget_set_pseudo(struct wui_tk_widget *w, uint32_t flag, bool on) {
    if (!w) {
        return;
    }
    uint32_t next = on ? (w->pseudo_flags | flag) : (w->pseudo_flags & ~flag);
    if (next != w->pseudo_flags) {
        w->pseudo_flags = next;
        w->style_valid = 0u;
    }
}

bool wui_tk_widget_set_text_str(struct wui_tk_widget *w, wui_tk_str text) {
    if (!w) {
        return false;
    }
    if (wui_tk_str_is_empty(text)) {
        if (w->text) w->text[0] = '\0';
        w->text_len = 0u;
        w->cursor_byte = 0u;
        w->sel_anchor_byte = 0u;
        wui_tk_widget_invalidate_layout(w);
        return true;
    }
    if (text.len + 1u > w->text_cap) {
        size_t cap = text.len + 1u;
        if (cap < 64u) cap = 64u;
        char *next = (char *)realloc(w->text, cap);
        if (!next) return false;
        w->text = next;
        w->text_cap = cap;
    }
    memcpy(w->text, text.data, text.len);
    w->text[text.len] = '\0';
    w->text_len = text.len;
    if (w->cursor_byte > w->text_len) w->cursor_byte = w->text_len;
    if (w->sel_anchor_byte > w->text_len) w->sel_anchor_byte = w->text_len;
    wui_tk_widget_invalidate_layout(w);
    return true;
}

bool wui_tk_widget_set_placeholder_str(struct wui_tk_widget *w, wui_tk_str text) {
    if (!w) {
        return false;
    }
    free(w->placeholder);
    w->placeholder = wdg_dup_str(text);
    return wui_tk_str_is_empty(text) || w->placeholder != NULL;
}

void wui_tk_widget_fire_action(struct wui_tk_widget *w, uint32_t kind, int32_t index, int32_t arg) {
    if (!w || !w->on_action) {
        return;
    }
    wui_tk_action act;
    act.kind = kind;
    act.id = w->action_id;
    act.index = index;
    act.arg = arg;
    act.pos = wui_tk_vec2i_make(w->bounds.x, w->bounds.y);
    (void)w->on_action(w, &act, w->action_userdata);
}

bool wui_tk_widget_dispatch_event(struct wui_tk_widget *w, const wui_tk_ui_event *ev) {
    if (!w || !ev || w->destroyed) {
        return false;
    }
    if (w->ops && w->ops->event && w->ops->event(w, ev)) {
        return true;
    }
    if (w->on_event && w->on_event(w, ev, w->event_userdata)) {
        return true;
    }
    return false;
}

wui_tk_rect2i wui_tk_widget_bounds(const struct wui_tk_widget *widget) {
    return widget ? widget->bounds : wui_tk_rect2i_make(0, 0, 0, 0);
}

const wui_tk_css_style *wui_tk_widget_style(const struct wui_tk_widget *widget) {
    return widget ? &widget->style : NULL;
}

wui_tk_str wui_tk_widget_text(const struct wui_tk_widget *widget) {
    if (!widget || !widget->text || widget->text_len == 0u) {
        return wui_tk_str_from(NULL, 0u);
    }
    return wui_tk_str_from(widget->text, widget->text_len);
}

wui_tk_status wui_tk_widget_set_identity(
    struct wui_tk_widget *widget,
    wui_tk_str class_name,
    wui_tk_str id_name,
    wui_tk_str tag_name) {
    if (!widget) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    char *cn = wdg_dup_str(class_name);
    char *idn = wdg_dup_str(id_name);
    char *tn = wdg_dup_str(tag_name);
    if ((!wui_tk_str_is_empty(class_name) && !cn) ||
        (!wui_tk_str_is_empty(id_name) && !idn) ||
        (!wui_tk_str_is_empty(tag_name) && !tn)) {
        free(cn);
        free(idn);
        free(tn);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    free(widget->class_name);
    free(widget->id_name);
    free(widget->tag_name);
    widget->class_name = cn;
    widget->id_name = idn;
    widget->tag_name = tn;
    widget->style_valid = 0u;
    wui_tk_widget_invalidate_layout(widget);
    return WUI_TK_OK;
}

void wui_tk_widget_invalidate(struct wui_tk_widget *widget) {
    if (!widget) {
        return;
    }
    widget->slice_dirty = 1u;
    wui_tk_widget_invalidate_layout(widget);
}

size_t wui_tk_widget_child_count(const struct wui_tk_widget *widget) {
    return widget ? widget->child_count : 0u;
}

struct wui_tk_widget *wui_tk_widget_child_at(const struct wui_tk_widget *widget, size_t index) {
    if (!widget || index >= widget->child_count) {
        return NULL;
    }
    struct wui_tk_widget *c = widget->first_child;
    for (size_t i = 0u; c && i < index; i++) {
        c = c->next_sibling;
    }
    return c;
}
