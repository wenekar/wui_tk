/* Two-pass flex-box layout engine with edge-aligned pixel rounding. */

#include "ui/ui_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int32_t lay_round(float v) {
    if (!isfinite(v)) return 0;
    return (int32_t)lroundf(v);
}

static wui_tk_rect2i lay_raster_rect(float x, float y, float w, float h) {
    int32_t x0 = lay_round(x);
    int32_t y0 = lay_round(y);
    int32_t x1 = lay_round(x + w);
    int32_t y1 = lay_round(y + h);
    return wui_tk_rect2i_make(x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0);
}

static wui_tk_insets2i lay_padding(const struct wui_tk_widget *w, wui_tk_vec2i basis) {
    wui_tk_insets2i pad = wui_tk_css_resolve_insets(w->style.padding, basis, &w->style_scale, true);
    if ((w->style.has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u) {
        int32_t bw = wui_tk_css_resolve_int(w->style.border_width, 0.0f, 0.0f, &w->style_scale, true);
        pad.top += bw;
        pad.right += bw;
        pad.bottom += bw;
        pad.left += bw;
    }
    return pad;
}

static float lay_clamp_dim(
    float val,
    wui_tk_css_value min_v,
    wui_tk_css_value max_v,
    float parent_dim,
    const wui_tk_css_scale_ctx *sc) {
    float mn = (min_v.unit != WUI_TK_CSS_UNIT_AUTO && min_v.unit != WUI_TK_CSS_UNIT_NONE)
        ? wui_tk_css_value_resolve(min_v, parent_dim, 0.0f, sc)
        : 0.0f;
    float mx = (max_v.unit != WUI_TK_CSS_UNIT_AUTO && max_v.unit != WUI_TK_CSS_UNIT_NONE)
        ? wui_tk_css_value_resolve(max_v, parent_dim, FLT_MAX, sc)
        : FLT_MAX;
    if (mn < 0.0f) mn = 0.0f;
    if (mx < mn) mx = mn;
    return wui_tk_clamp_f(val, mn, mx);
}

static uint8_t lay_direction(const struct wui_tk_widget *w) {
    if ((w->style.has_flags & WUI_TK_CSS_HAS_FLEX_DIRECTION) != 0u) {
        return w->style.flex_direction == WUI_TK_CSS_FLEX_COLUMN ? 1u : 0u;
    }
    return w->box_direction;
}

static bool lay_is_container(const struct wui_tk_widget *w) {
    return w->kind == WUI_TK_NODE_ROW ||
           w->kind == WUI_TK_NODE_COLUMN ||
           w->kind == WUI_TK_NODE_STACK ||
           w->kind == WUI_TK_NODE_SCROLLVIEW ||
           w->first_child != NULL;
}

static wui_tk_vec2f lay_measure_natural(struct wui_tk_widget *w, wui_tk_vec2i avail) {
    if (!w || w->hidden) {
        return wui_tk_vec2f_make(0.0f, 0.0f);
    }

    wui_tk_insets2i pad = lay_padding(w, avail);
    wui_tk_vec2i inner_avail = wui_tk_vec2i_make(
        wui_tk_max_i32(0, avail.x - pad.left - pad.right),
        wui_tk_max_i32(0, avail.y - pad.top - pad.bottom));

    float nat_w = 0.0f;
    float nat_h = 0.0f;

    if (w->first_child && lay_is_container(w)) {
        uint8_t dir = lay_direction(w);
        float gap = wui_tk_css_value_resolve(w->style.gap, (float)inner_avail.x, 0.0f, &w->style_scale);
        if (gap < 0.0f) gap = 0.0f;
        int count = 0;
        for (struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
            if (c->hidden || c->style.position == WUI_TK_CSS_POSITION_ABSOLUTE) continue;
            wui_tk_vec2f cm = lay_measure_natural(c, inner_avail);
            wui_tk_insets2i mar = wui_tk_css_resolve_insets(c->style.margin, inner_avail, &c->style_scale, false);
            float cw = cm.x + (float)(mar.left + mar.right);
            float ch = cm.y + (float)(mar.top + mar.bottom);
            if (dir == 0u) {
                nat_w += cw;
                if (ch > nat_h) nat_h = ch;
            } else if (dir == 1u) {
                nat_h += ch;
                if (cw > nat_w) nat_w = cw;
            } else {
                if (cw > nat_w) nat_w = cw;
                if (ch > nat_h) nat_h = ch;
            }
            count++;
        }
        if (count > 1) {
            if (dir == 0u) nat_w += gap * (float)(count - 1);
            else if (dir == 1u) nat_h += gap * (float)(count - 1);
        }
        nat_w += (float)(pad.left + pad.right);
        nat_h += (float)(pad.top + pad.bottom);
    } else if (w->ops && w->ops->measure) {
        wui_tk_vec2i m = w->ops->measure(w, inner_avail);
        nat_w = (float)m.x;
        nat_h = (float)m.y;
    }

    if (w->style.width.unit != WUI_TK_CSS_UNIT_AUTO &&
        w->style.width.unit != WUI_TK_CSS_UNIT_NONE &&
        w->style.width.unit != WUI_TK_CSS_UNIT_GROW &&
        w->style.width.unit != WUI_TK_CSS_UNIT_PERCENT) {
        nat_w = wui_tk_css_value_resolve(w->style.width, (float)avail.x, nat_w, &w->style_scale);
    }
    if (w->style.height.unit != WUI_TK_CSS_UNIT_AUTO &&
        w->style.height.unit != WUI_TK_CSS_UNIT_NONE &&
        w->style.height.unit != WUI_TK_CSS_UNIT_GROW &&
        w->style.height.unit != WUI_TK_CSS_UNIT_PERCENT) {
        nat_h = wui_tk_css_value_resolve(w->style.height, (float)avail.y, nat_h, &w->style_scale);
    }

    nat_w = lay_clamp_dim(nat_w, w->style.min_width, w->style.max_width, (float)avail.x, &w->style_scale);
    nat_h = lay_clamp_dim(nat_h, w->style.min_height, w->style.max_height, (float)avail.y, &w->style_scale);
    w->measured_size = wui_tk_vec2i_make(lay_round(nat_w), lay_round(nat_h));
    return wui_tk_vec2f_make(nat_w, nat_h);
}

static void lay_place_subtree(struct wui_tk_widget *w, float x, float y, float width, float height) {
    if (!w || w->hidden) {
        return;
    }
    w->layout_bounds = wui_tk_rect2f_make(x, y, width, height);
    w->bounds = lay_raster_rect(x, y, width, height);
    w->invalidation = 0u;

    if (!w->first_child) {
        return;
    }

    wui_tk_insets2i pad = lay_padding(w, wui_tk_rect2i_size(w->bounds));
    float inner_x = x + (float)pad.left;
    float inner_y = y + (float)pad.top;
    float inner_w = wui_tk_max_f(0.0f, width - (float)(pad.left + pad.right));
    float inner_h = wui_tk_max_f(0.0f, height - (float)(pad.top + pad.bottom));

    if (w->kind == WUI_TK_NODE_SCROLLVIEW) {
        inner_y -= w->scroll_y;
        inner_x -= w->scroll_x;
    }

    uint8_t dir = lay_direction(w);
    if (dir == 2u) {
        /* Stack: all children fill inner bounds (minus margins). */
        wui_tk_vec2i basis = wui_tk_vec2i_make(lay_round(inner_w), lay_round(inner_h));
        for (struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
            if (c->hidden) continue;
            wui_tk_insets2i mar = wui_tk_css_resolve_insets(c->style.margin, basis, &c->style_scale, false);
            float cw = wui_tk_max_f(0.0f, inner_w - (float)(mar.left + mar.right));
            float ch = wui_tk_max_f(0.0f, inner_h - (float)(mar.top + mar.bottom));
            lay_place_subtree(c, inner_x + (float)mar.left, inner_y + (float)mar.top, cw, ch);
        }
        return;
    }

    bool is_col = (dir == 1u);
    float main_avail = is_col ? inner_h : inner_w;
    float cross_avail = is_col ? inner_w : inner_h;
    float gap = wui_tk_css_value_resolve(w->style.gap, main_avail, 0.0f, &w->style_scale);
    if (gap < 0.0f) gap = 0.0f;

    /* Count in-flow children and resolve basis sizes. */
    size_t flow_count = 0u;
    for (struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
        if (!c->hidden && c->style.position != WUI_TK_CSS_POSITION_ABSOLUTE) {
            flow_count++;
        }
    }

    typedef struct lay_item {
        struct wui_tk_widget *w;
        float main_size;
        float cross_size;
        float grow;
        float shrink;
        wui_tk_insets2i mar;
    } lay_item;

    lay_item stack_items[64];
    lay_item *items = stack_items;
    if (flow_count > 64u) {
        items = (lay_item *)malloc(flow_count * sizeof(lay_item));
        if (!items) return;
    }

    wui_tk_vec2i basis = wui_tk_vec2i_make(lay_round(inner_w), lay_round(inner_h));
    size_t idx = 0u;
    float used_main = (flow_count > 1u) ? gap * (float)(flow_count - 1u) : 0.0f;
    float total_grow = 0.0f;
    float total_shrink = 0.0f;

    for (struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
        if (c->hidden || c->style.position == WUI_TK_CSS_POSITION_ABSOLUTE) {
            continue;
        }
        lay_item *it = &items[idx++];
        it->w = c;
        it->mar = wui_tk_css_resolve_insets(c->style.margin, basis, &c->style_scale, false);
        float nat_main = is_col ? (float)c->measured_size.y : (float)c->measured_size.x;
        float nat_cross = is_col ? (float)c->measured_size.x : (float)c->measured_size.y;

        wui_tk_css_value mv = is_col ? c->style.height : c->style.width;
        wui_tk_css_value cv = is_col ? c->style.width : c->style.height;

        if (mv.unit == WUI_TK_CSS_UNIT_GROW) {
            it->main_size = nat_main;
            it->grow = 1.0f;
        } else if (mv.unit == WUI_TK_CSS_UNIT_PERCENT) {
            it->main_size = wui_tk_css_value_resolve(mv, main_avail, nat_main, &c->style_scale);
            it->grow = (c->style.has_flags & WUI_TK_CSS_HAS_FLEX_GROW) ? c->style.flex_grow : 0.0f;
        } else if (mv.unit != WUI_TK_CSS_UNIT_AUTO && mv.unit != WUI_TK_CSS_UNIT_NONE) {
            it->main_size = wui_tk_css_value_resolve(mv, main_avail, nat_main, &c->style_scale);
            it->grow = (c->style.has_flags & WUI_TK_CSS_HAS_FLEX_GROW) ? c->style.flex_grow : 0.0f;
        } else {
            it->main_size = nat_main;
            it->grow = (c->style.has_flags & WUI_TK_CSS_HAS_FLEX_GROW) ? c->style.flex_grow : 0.0f;
        }

        uint8_t align = (c->style.has_flags & WUI_TK_CSS_HAS_ALIGN_SELF)
            ? c->style.align_self
            : ((w->style.has_flags & WUI_TK_CSS_HAS_ALIGN_ITEMS) ? w->style.align_items : WUI_TK_CSS_ALIGN_STRETCH);
        float cross_mar = (float)(is_col ? (it->mar.left + it->mar.right) : (it->mar.top + it->mar.bottom));
        if (cv.unit == WUI_TK_CSS_UNIT_GROW || (cv.unit == WUI_TK_CSS_UNIT_AUTO && align == WUI_TK_CSS_ALIGN_STRETCH)) {
            it->cross_size = wui_tk_max_f(0.0f, cross_avail - cross_mar);
        } else if (cv.unit != WUI_TK_CSS_UNIT_AUTO && cv.unit != WUI_TK_CSS_UNIT_NONE) {
            it->cross_size = wui_tk_css_value_resolve(cv, cross_avail, nat_cross, &c->style_scale);
        } else {
            it->cross_size = nat_cross;
        }

        it->cross_size = lay_clamp_dim(
            it->cross_size,
            is_col ? c->style.min_width : c->style.min_height,
            is_col ? c->style.max_width : c->style.max_height,
            cross_avail, &c->style_scale);

        it->shrink = (c->style.has_flags & WUI_TK_CSS_HAS_FLEX_SHRINK) ? c->style.flex_shrink : 1.0f;
        float main_mar = (float)(is_col ? (it->mar.top + it->mar.bottom) : (it->mar.left + it->mar.right));
        used_main += it->main_size + main_mar;
        total_grow += it->grow;
        total_shrink += it->shrink * it->main_size;
    }

    float free_space = main_avail - used_main;
    (void)total_grow;
    (void)total_shrink;

    wui_tk_flex_item stack_flex[64];
    size_t stack_scratch[64];
    wui_tk_flex_item *fitems = stack_flex;
    size_t *fscratch = stack_scratch;
    if (flow_count > 64u) {
        fitems = (wui_tk_flex_item *)malloc(flow_count * sizeof(*fitems));
        fscratch = (size_t *)malloc(flow_count * sizeof(*fscratch));
    }
    if (fitems && fscratch) {
        for (size_t i = 0u; i < flow_count; i++) {
            struct wui_tk_widget *c = items[i].w;
            wui_tk_css_value min_v = is_col ? c->style.min_height : c->style.min_width;
            wui_tk_css_value max_v = is_col ? c->style.max_height : c->style.max_width;
            float mn = (min_v.unit != WUI_TK_CSS_UNIT_AUTO && min_v.unit != WUI_TK_CSS_UNIT_NONE)
                ? wui_tk_css_value_resolve(min_v, main_avail, 0.0f, &c->style_scale)
                : 0.0f;
            float mx = (max_v.unit != WUI_TK_CSS_UNIT_AUTO && max_v.unit != WUI_TK_CSS_UNIT_NONE)
                ? wui_tk_css_value_resolve(max_v, main_avail, FLT_MAX, &c->style_scale)
                : FLT_MAX;
            if (mn < 0.0f) mn = 0.0f;
            if (mx < mn) mx = mn;
            fitems[i].size = wui_tk_clamp_f(items[i].main_size, mn, mx);
            fitems[i].min_size = mn;
            fitems[i].max_size = mx;
            fitems[i].grow = items[i].grow;
            fitems[i].shrink = items[i].shrink;
            fitems[i].can_grow = (items[i].grow > 0.0f) ? 1u : 0u;
            fitems[i].can_shrink = (items[i].shrink > 0.0f) ? 1u : 0u;
            fitems[i].reserved[0] = 0u;
            fitems[i].reserved[1] = 0u;
        }
        free_space = wui_tk_flex_distribute_space(fitems, flow_count, free_space, fscratch);
        for (size_t i = 0u; i < flow_count; i++) {
            items[i].main_size = fitems[i].size;
        }
    }
    if (fitems != stack_flex) free(fitems);
    if (fscratch != stack_scratch) free(fscratch);

    float cursor_main = 0.0f;
    float extra_gap = 0.0f;
    uint8_t justify = (w->style.has_flags & WUI_TK_CSS_HAS_JUSTIFY_CONTENT)
        ? w->style.justify_content : WUI_TK_CSS_JUSTIFY_START;
    if (free_space > 0.0f && flow_count > 0u) {
        if (justify == WUI_TK_CSS_JUSTIFY_CENTER) {
            cursor_main = free_space * 0.5f;
        } else if (justify == WUI_TK_CSS_JUSTIFY_END) {
            cursor_main = free_space;
        } else if (justify == WUI_TK_CSS_JUSTIFY_SPACE_BETWEEN && flow_count > 1u) {
            extra_gap = free_space / (float)(flow_count - 1u);
        } else if (justify == WUI_TK_CSS_JUSTIFY_SPACE_AROUND) {
            extra_gap = free_space / (float)flow_count;
            cursor_main = extra_gap * 0.5f;
        } else if (justify == WUI_TK_CSS_JUSTIFY_SPACE_EVENLY) {
            extra_gap = free_space / (float)(flow_count + 1u);
            cursor_main = extra_gap;
        }
    }

    for (size_t i = 0u; i < flow_count; i++) {
        lay_item *it = &items[i];
        struct wui_tk_widget *c = it->w;
        uint8_t align = (c->style.has_flags & WUI_TK_CSS_HAS_ALIGN_SELF)
            ? c->style.align_self
            : ((w->style.has_flags & WUI_TK_CSS_HAS_ALIGN_ITEMS) ? w->style.align_items : WUI_TK_CSS_ALIGN_STRETCH);
        float cross_mar = (float)(is_col ? (it->mar.left + it->mar.right) : (it->mar.top + it->mar.bottom));
        float cross_lead = (float)(is_col ? it->mar.left : it->mar.top);
        float cross_pos = cross_lead;
        if (align == WUI_TK_CSS_ALIGN_CENTER) {
            cross_pos = cross_lead + (cross_avail - cross_mar - it->cross_size) * 0.5f;
        } else if (align == WUI_TK_CSS_ALIGN_END) {
            cross_pos = (cross_avail - it->cross_size) - (float)(is_col ? it->mar.right : it->mar.bottom);
        }

        if (is_col) {
            float cy = inner_y + cursor_main + (float)it->mar.top;
            float cx = inner_x + cross_pos;
            lay_place_subtree(c, cx, cy, it->cross_size, it->main_size);
            cursor_main += it->main_size + (float)(it->mar.top + it->mar.bottom) + gap + extra_gap;
        } else {
            float cx = inner_x + cursor_main + (float)it->mar.left;
            float cy = inner_y + cross_pos;
            lay_place_subtree(c, cx, cy, it->main_size, it->cross_size);
            cursor_main += it->main_size + (float)(it->mar.left + it->mar.right) + gap + extra_gap;
        }
    }

    /* Place out-of-flow absolute children relative to container inner bounds. */
    for (struct wui_tk_widget *c = w->first_child; c; c = c->next_sibling) {
        if (c->hidden || c->style.position != WUI_TK_CSS_POSITION_ABSOLUTE) {
            continue;
        }
        float cw = (float)c->measured_size.x;
        float ch = (float)c->measured_size.y;
        float cx = inner_x + wui_tk_css_value_resolve(c->style.inset[3], inner_w, 0.0f, &c->style_scale);
        float cy = inner_y + wui_tk_css_value_resolve(c->style.inset[0], inner_h, 0.0f, &c->style_scale);
        lay_place_subtree(c, cx, cy, cw, ch);
    }

    if (items != stack_items) {
        free(items);
    }
}

void wui_tk_layout_run(struct wui_tk_widget *root, wui_tk_vec2i viewport) {
    if (!root || root->hidden) {
        return;
    }
    (void)lay_measure_natural(root, viewport);
    lay_place_subtree(root, 0.0f, 0.0f, (float)viewport.x, (float)viewport.y);
}

static bool flex_feq(float a, float b) {
    float d = a - b;
    return d < 0.01f && d > -0.01f;
}

float wui_tk_flex_distribute_space(
    wui_tk_flex_item *items,
    size_t count,
    float remaining_space,
    size_t *scratch_indices) {
    if (!items || count == 0u) {
        return remaining_space;
    }
    size_t stack_idx[64];
    size_t *idx_buf = scratch_indices ? scratch_indices : stack_idx;
    if (!scratch_indices && count > 64u) {
        idx_buf = (size_t *)malloc(count * sizeof(size_t));
        if (!idx_buf) {
            return remaining_space;
        }
    }

    float rem = remaining_space;
    if (rem > 0.01f) {
        size_t growing = 0u;
        for (size_t i = 0u; i < count; i++) {
            if (items[i].can_grow != 0u && items[i].grow > 0.0f &&
                items[i].size < items[i].max_size) {
                idx_buf[growing++] = i;
            }
        }
        while (rem > 0.01f && growing > 0u) {
            float lowest = FLT_MAX;
            float second = FLT_MAX;
            for (size_t i = 0u; i < growing; i++) {
                const wui_tk_flex_item *c = &items[idx_buf[i]];
                float lvl = c->size / c->grow;
                if (flex_feq(lvl, lowest)) continue;
                if (lvl < lowest) {
                    second = lowest;
                    lowest = lvl;
                } else {
                    second = wui_tk_min_f(second, lvl);
                }
            }
            float wsum = 0.0f;
            for (size_t i = 0u; i < growing; i++) {
                const wui_tk_flex_item *c = &items[idx_buf[i]];
                if (flex_feq(c->size / c->grow, lowest)) {
                    wsum += c->grow;
                }
            }
            if (!(wsum > 0.0f)) break;
            float delta = rem / wsum;
            if (second < FLT_MAX) {
                delta = wui_tk_min_f(delta, second - lowest);
            }
            bool moved = false;
            for (size_t i = 0u; i < growing; i++) {
                wui_tk_flex_item *c = &items[idx_buf[i]];
                if (!flex_feq(c->size / c->grow, lowest)) continue;
                float before = c->size;
                float target = wui_tk_min_f(c->max_size, (lowest + delta) * c->grow);
                if (target < before) target = before;
                c->size = target;
                rem -= (target - before);
                if (target >= c->max_size) {
                    idx_buf[i--] = idx_buf[--growing];
                }
                if (target != before) moved = true;
            }
            if (!moved) break;
        }
    } else if (rem < -0.01f) {
        size_t resizable = 0u;
        for (size_t i = 0u; i < count; i++) {
            if (items[i].can_shrink != 0u && items[i].shrink > 0.0f &&
                items[i].size > items[i].min_size) {
                idx_buf[resizable++] = i;
            }
        }
        while (rem < -0.01f && resizable > 0u) {
            float wsum = 0.0f;
            for (size_t i = 0u; i < resizable; i++) {
                wsum += items[idx_buf[i]].shrink;
            }
            if (!(wsum > 0.0f)) break;
            float mean_w = wsum / (float)resizable;
            float largest = 0.0f;
            float second = 0.0f;
            float delta = rem;
            for (size_t i = 0u; i < resizable; i++) {
                float sz = items[idx_buf[i]].size;
                if (flex_feq(sz, largest)) continue;
                if (sz > largest) {
                    second = largest;
                    largest = sz;
                }
                if (sz < largest) {
                    second = wui_tk_max_f(second, sz);
                    delta = second - largest;
                }
            }
            float step_min = rem / (float)resizable;
            if (step_min > delta) delta = step_min;
            bool moved = false;
            for (size_t i = 0u; i < resizable; i++) {
                wui_tk_flex_item *c = &items[idx_buf[i]];
                if (!flex_feq(c->size, largest)) continue;
                float before = c->size;
                float share = delta * (c->shrink / mean_w);
                float next_sz = wui_tk_max_f(c->min_size, before + share);
                c->size = next_sz;
                rem -= (next_sz - before);
                if (next_sz <= c->min_size) {
                    idx_buf[i--] = idx_buf[--resizable];
                }
                if (next_sz != before) moved = true;
            }
            if (!moved) break;
        }
    }

    if (!scratch_indices && idx_buf != stack_idx) {
        free(idx_buf);
    }
    return rem;
}
