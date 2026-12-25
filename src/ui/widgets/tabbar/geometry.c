/* Tabbar layout metrics, slot geometry, and hit-testing. */

#include "ui/widgets/tabbar/internal.h"

#include <math.h>

float tb_open_progress(const wui_tk_tabbar *tb, int32_t index) {
    if (!tb || index < 0 || index >= tb->state.tab_cap) {
        return 1.0f;
    }
    const wui_tk_tab_state *t = &tb->state.tabs[index];
    if (t->closing) {
        return t->open.value > 0.0f ? t->open.value : 0.0f;
    }
    if (t->open.value <= 0.0f && t->open.to <= 0.0f) {
        return 1.0f;
    }
    float v = t->open.value;
    if (v < 0.0f) v = 0.0f;
    else if (v > 1.0f) v = 1.0f;
    return v;
}

float tb_tab_offset(const wui_tk_tabbar *tb, int32_t index) {
    if (!tb || index < 0 || index >= tb->state.tab_cap) {
        return 0.0f;
    }
    return tb->state.tabs[index].slide.value;
}

tb_layout tb_layout_for_styles(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    tb_base_styles *out_styles,
    wui_tk_css_style fallbacks[7]) {
    if (out_styles) {
        *out_styles = (tb_base_styles){0};
    }
    if (!tb || n_tabs < 1 || size.x <= 0) {
        return (tb_layout){0};
    }

    const wui_tk_css_scale_ctx *ctx = tb_ctx(tb);
    const tb_parts *p = tb_part();
    wui_tk_grid_text_style text = wui_tk_widget_text_style(ctx);
    const wui_tk_css_style *bar = tb_style_ptr(tb, p->bar, WUI_TK_CSS_PSEUDO_NONE, &fallbacks[0]);
    const wui_tk_css_style *idle = tb_style_ptr(tb, p->tab, WUI_TK_CSS_PSEUDO_NONE, &fallbacks[1]);
    const wui_tk_css_style *close =
        tb_style_ptr(tb, p->tab_close, WUI_TK_CSS_PSEUDO_NONE, &fallbacks[2]);
    const wui_tk_css_style *fresh =
        tb_style_ptr(tb, p->tab_new, WUI_TK_CSS_PSEUDO_NONE, &fallbacks[3]);
    const wui_tk_css_style *card =
        tb_style_ptr(tb, p->tab_preview, WUI_TK_CSS_PSEUDO_NONE, &fallbacks[4]);
    const wui_tk_css_style *focus = tb_style_ptr(
        tb, p->tab, WUI_TK_CSS_PSEUDO_FOCUS | WUI_TK_CSS_PSEUDO_FOCUS_VISIBLE, &fallbacks[5]);
    const wui_tk_css_style *drop =
        tb_style_ptr(tb, p->tab_drop, WUI_TK_CSS_PSEUDO_NONE, &fallbacks[6]);
    if (out_styles) {
        out_styles->bar = bar;
        out_styles->idle = idle;
        out_styles->close = close;
        out_styles->fresh = fresh;
        out_styles->card = card;
        out_styles->focus = focus;
        out_styles->drop = drop;
    }

    int32_t css_height = wui_tk_css_ctx_size(ctx, bar->height, 0.0f);
    tb_layout l = {
        .height = tb_bar_height(tb, css_height, n_tabs),
        .pad = wui_tk_css_ctx_insets(ctx, bar->padding, 0),
        .gap = wui_tk_css_ctx_inset(ctx, bar->gap, 0),
        .radius = wui_tk_css_ctx_size(ctx, idle->border_radius, 0.0f),
        .preview_radius = wui_tk_css_ctx_size(ctx, card->border_radius, 0.0f),
        .tab_pad = wui_tk_css_ctx_inset(ctx, idle->padding.edges[3], 0),
        .close_w = wui_tk_css_ctx_size(ctx, close->width, 0.0f),
        .close_h = wui_tk_css_ctx_size(ctx, close->height, 0.0f),
        .close_pad = wui_tk_css_ctx_inset(ctx, close->padding.edges[1], 0),
        .close_gap = wui_tk_css_ctx_inset(ctx, close->margin.edges[3], 0),
        .focus_w = wui_tk_css_border_width(focus, ctx),
        .stroke_w = wui_tk_css_ctx_size(ctx, drop->border_width, 0.0f),
        .fade_w = wui_tk_ctx_px(ctx, WUI_TK_TABBAR_FADE_DP),
        .n_tabs = n_tabs
    };
    if (l.pad.left + l.pad.right > size.x) {
        l.pad.left = size.x / 2;
        l.pad.right = size.x - l.pad.left;
    }
    if (l.pad.top + l.pad.bottom > css_height) {
        l.pad.top = css_height / 2;
        l.pad.bottom = css_height - l.pad.top;
    }
    int32_t inner_h = css_height - l.pad.top - l.pad.bottom;
    if (inner_h < 1) {
        inner_h = css_height;
    }

    int32_t tab_height = wui_tk_css_ctx_size(ctx, idle->height, (float)inner_h);
    if (tab_height > inner_h || tab_height < 1) {
        tab_height = inner_h;
    }
    l.tab_height = tab_height;
    /* A close button centers on whole pixels only when both heights are odd or both even. */
    if (l.close_h > 0 && l.close_h < tab_height && ((tab_height - l.close_h) & 1) != 0) {
        l.close_w++;
        l.close_h++;
    }

    int32_t new_pad_l = wui_tk_css_ctx_inset(ctx, fresh->padding.edges[3], 0);
    int32_t new_pad_r = wui_tk_css_ctx_inset(ctx, fresh->padding.edges[1], 0);
    l.new_tab_width = text.advance + new_pad_l + new_pad_r;
    int32_t new_tab_height = wui_tk_css_ctx_size(ctx, fresh->height, (float)tab_height);
    if (new_tab_height > inner_h || new_tab_height < 1) {
        new_tab_height = tab_height;
    }
    l.new_tab_height = new_tab_height;
    /* The two strokes of the plus icon look equally sharp only when the width and the height are
     * both odd or both even. */
    l.new_tab_width += (l.new_tab_width ^ new_tab_height) & 1;

    int32_t avail_full = size.x - l.pad.left - l.pad.right - l.new_tab_width;

    float n_eff = tb->state.external_drag ? 1.0f : 0.0f;
    for (int32_t i = 0; i < n_tabs; i++) {
        n_eff += tb_open_progress(tb, i);
    }

    float share = 0.0f;
    if (n_eff > 0.0001f) {
        share = ((float)avail_full - (float)l.gap * n_eff) / n_eff;
    }
    if (share < 1.0f) {
        share = 1.0f;
    }
    l.share = share;

    int32_t slots = n_tabs + (tb->state.external_drag ? 1 : 0);
    int32_t available = avail_full - l.gap * slots;
    l.tab_width = slots > 0 ? available / slots : 0;
    if (l.tab_width < 1) {
        l.tab_width = 1;
    }
    return l;
}

tb_layout tb_layout_for(const wui_tk_tabbar *tb, int32_t n_tabs, wui_tk_vec2i size) {
    wui_tk_css_style fallbacks[7];
    return tb_layout_for_styles(tb, n_tabs, size, NULL, fallbacks);
}

float tb_tab_width_f(const wui_tk_tabbar *tb, const tb_layout *l, int32_t index) {
    return l->share * tb_open_progress(tb, index);
}

int32_t tb_tab_width_at(const wui_tk_tabbar *tb, const tb_layout *l, int32_t index) {
    int32_t w = (int32_t)roundf(tb_tab_width_f(tb, l, index));
    return w > 0 ? w : 0;
}

static int32_t tb_tab_x(const wui_tk_tabbar *tb, const tb_layout *l, int32_t index) {
    float x = (float)l->pad.left;
    for (int32_t i = 0; i < index; i++) {
        float open = tb_open_progress(tb, i);
        x += l->share * open;
        x += (float)l->gap * open;
    }
    return (int32_t)roundf(x);
}

wui_tk_rect2i tb_close_box(
    wui_tk_rect2i tab_r,
    int32_t close_w,
    int32_t close_h,
    int32_t close_pad) {
    int32_t tab_right = wui_tk_rect2i_end(tab_r).x;
    return wui_tk_rect2i_make(
        tab_right - close_pad - close_w,
        tab_r.y + (tab_r.height - close_h) / 2,
        close_w,
        close_h);
}

static bool tb_new_tab_rect(
    const wui_tk_tabbar *tb,
    const tb_layout *l,
    int32_t n_tabs,
    int32_t width,
    wui_tk_rect2i *out) {
    if (l->new_tab_width <= 0) {
        return false;
    }
    int32_t x = tb_tab_x(tb, l, n_tabs);
    if (tb->state.external_drag) {
        x += (int32_t)roundf(l->share) + l->gap;
    }
    int32_t max_x = width - l->pad.right - l->new_tab_width;
    if (x > max_x) {
        x = max_x;
    }
    if (x < l->pad.left) {
        return false;
    }
    int32_t new_y = l->pad.top + (l->height - l->pad.top - l->pad.bottom - l->new_tab_height) / 2;
    *out = wui_tk_rect2i_make(x, new_y, l->new_tab_width, l->new_tab_height);
    return true;
}

bool tb_drag_rect(
    const wui_tk_tabbar *tb,
    const tb_layout *l,
    int32_t n_tabs,
    wui_tk_vec2i size,
    wui_tk_rect2i *out) {
    if (!tb || !wui_tk_tabbar_is_dragging(tb)) {
        return false;
    }
    int32_t index = tb->state.drag_tab;
    int32_t x = 0, w = 0;
    if (index < 0 || index >= n_tabs || size.x <= 0 ||
        !tb_tab_span(tb, l, n_tabs, size.x, index, &x, &w)) {
        return false;
    }
    int32_t y = l->pad.top + (l->height - l->pad.top - l->pad.bottom - l->tab_height) / 2;
    int32_t drag_x = tb->state.drag_pos.x - tb->state.drag_grab_x;
    if (tb->state.drag_state == WUI_TK_TAB_DRAG_DETACH) {
        y = tb->state.drag_pos.y - l->tab_height / 2;
    } else {
        if (drag_x < l->pad.left) drag_x = l->pad.left;
        if (drag_x + w > size.x - l->pad.right) drag_x = size.x - l->pad.right - w;
    }
    *out = wui_tk_rect2i_make(drag_x, y, w, l->tab_height);
    return true;
}

bool tb_drop_rect(
    const wui_tk_tabbar *tb,
    const tb_layout *l,
    wui_tk_vec2i size,
    wui_tk_rect2i *out) {
    if (!tb->state.external_drag || tb->state.external_slot < 0 ||
        tb->state.external_slot > l->n_tabs) {
        return false;
    }
    int32_t x = tb_tab_x(tb, l, tb->state.external_slot);
    int32_t max_right = size.x - l->pad.right - l->new_tab_width - l->gap;
    int32_t width = (int32_t)roundf(l->share);
    if (width > max_right - x) {
        width = max_right - x;
    }
    if (width <= 0) {
        return false;
    }
    int32_t y = l->pad.top + (l->height - l->pad.top - l->pad.bottom - l->tab_height) / 2;
    *out = wui_tk_rect2i_make(x, y, width, l->tab_height);
    return true;
}

bool tb_tab_span(
    const wui_tk_tabbar *tb,
    const tb_layout *l,
    int32_t n_tabs,
    int32_t width,
    int32_t index,
    int32_t *x,
    int32_t *w) {
    (void)n_tabs;
    int32_t tx = tb_tab_x(tb, l, index);
    tx += (int32_t)roundf(tb_tab_offset(tb, index));
    if (tx >= width) {
        return false;
    }
    int32_t tw = tb_tab_width_at(tb, l, index);
    if (tx + tw > width - l->pad.right) {
        tw = width - l->pad.right - tx;
    }
    if (tw <= 0) {
        return false;
    }
    *x = tx;
    *w = tw;
    return true;
}

int32_t tb_live_tabs(const wui_tk_tabbar *tb, int32_t n_tabs) {
    int32_t live = n_tabs;
    for (int32_t i = 0; tb && i < n_tabs && i < tb->state.tab_cap; i++) {
        if (tb->state.tabs[i].closing) {
            live--;
        }
    }
    return live;
}

int32_t tb_bar_height(const wui_tk_tabbar *tb, int32_t css_height, int32_t n_tabs) {
    if (!tb || n_tabs < 1) {
        return 0;
    }
    bool armed = tb->state.reveal.start_ms != 0u;
    if (tb_live_tabs(tb, n_tabs) <= 1 && !armed && !tb->state.external_drag) {
        return 0;
    }
    float v = armed ? tb->state.reveal.value : 1.0f;
    if (v <= 0.0f) return 0;
    if (v > 1.0f) v = 1.0f;
    return (int32_t)roundf((float)css_height * v);
}

int32_t tb_steady_height(const wui_tk_tabbar *tb, int32_t n_tabs) {
    if (!tb || tb_live_tabs(tb, n_tabs) <= 1) {
        return 0;
    }
    return tb_css_height(tb);
}

int32_t tb_drop_height(const wui_tk_tabbar *tb, int32_t n_tabs) {
    if (!tb || n_tabs < 1) {
        return 0;
    }
    return tb_css_height(tb);
}

bool tb_tab_rect_at(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    int32_t index,
    wui_tk_rect2i *out) {
    if (!tb || !out || n_tabs < 1 || index < 0 || index >= n_tabs || size.x <= 0) {
        return false;
    }
    tb_layout l = tb_layout_for(tb, n_tabs, size);
    if (l.height <= 0) {
        return false;
    }
    int32_t x = 0, w = 0;
    if (!tb_tab_span(tb, &l, n_tabs, size.x, index, &x, &w)) {
        return false;
    }
    int32_t tab_y = l.pad.top + (l.height - l.pad.top - l.pad.bottom - l.tab_height) / 2;
    *out = wui_tk_rect2i_make(x, tab_y, w, l.tab_height);
    return true;
}

bool tb_close_rect_at(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    int32_t index,
    wui_tk_rect2i *out) {
    if (!tb || !out || n_tabs < 1 || index < 0 || index >= n_tabs || size.x <= 0) {
        return false;
    }
    tb_layout l = tb_layout_for(tb, n_tabs, size);
    if (l.height <= 0) {
        return false;
    }
    int32_t x = 0, w = 0;
    if (!tb_tab_span(tb, &l, n_tabs, size.x, index, &x, &w)) {
        return false;
    }
    int32_t tab_y = l.pad.top + (l.height - l.pad.top - l.pad.bottom - l.tab_height) / 2;
    wui_tk_rect2i tab_r = wui_tk_rect2i_make(x, tab_y, w, l.tab_height);
    if (tab_r.width < l.close_w + l.close_pad * 2) {
        return false;
    }
    *out = tb_close_box(tab_r, l.close_w, l.close_h, l.close_pad);
    return true;
}

bool tb_new_tab_rect_at(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    wui_tk_rect2i *out) {
    if (!out || n_tabs < 1 || size.x <= 0) {
        return false;
    }
    tb_layout l = tb_layout_for(tb, n_tabs, size);
    if (l.height <= 0) {
        return false;
    }
    return tb_new_tab_rect(tb, &l, n_tabs, size.x, out);
}

tb_hit tb_hit_at(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    wui_tk_vec2i p) {
    tb_hit hit = { .index = -1 };
    if (!tb || n_tabs <= 1 || size.x <= 0 || p.x < 0 || p.x >= size.x || p.y < 0) {
        return hit;
    }
    tb_layout l = tb_layout_for(tb, n_tabs, size);
    if (l.height <= 0 || p.y >= l.height) {
        return hit;
    }

    int32_t tab_y = l.pad.top + (l.height - l.pad.top - l.pad.bottom - l.tab_height) / 2;
    float base_x = (float)l.pad.left;
    int32_t close_hit = -1;
    int32_t tab_hit = -1;

    for (int32_t i = 0; i < n_tabs; i++) {
        float open = tb_open_progress(tb, i);
        float tw_f = l.share * open;
        int32_t tw = (int32_t)roundf(tw_f);
        if (tw < 0) tw = 0;
        int32_t cur_x = (int32_t)roundf(base_x);
        base_x += tw_f + (float)l.gap * open;
        if (i < tb->state.tab_cap && tb->state.tabs[i].closing) {
            continue;
        }

        int32_t tx = cur_x + (int32_t)roundf(tb_tab_offset(tb, i));
        if (tx >= size.x) {
            continue;
        }
        int32_t w = tw;
        if (tx + w > size.x - l.pad.right) {
            w = size.x - l.pad.right - tx;
        }
        if (w <= 0) {
            continue;
        }

        wui_tk_rect2i r = wui_tk_rect2i_make(tx, tab_y, w, l.tab_height);
        if (w >= l.close_w + l.close_pad * 2) {
            wui_tk_rect2i close = tb_close_box(r, l.close_w, l.close_h, l.close_pad);
            if (wui_tk_rect2i_contains(close, p) && close_hit < 0) {
                close_hit = i;
            }
        }
        if (wui_tk_rect2i_contains(r, p) && tab_hit < 0) {
            tab_hit = i;
        }
    }

    if (close_hit >= 0) {
        hit.index = close_hit;
        hit.on_close = true;
        return hit;
    }
    if (tab_hit >= 0) {
        hit.index = tab_hit;
        hit.on_close = false;
        return hit;
    }

    wui_tk_rect2i nr = {0};
    if (tb_new_tab_rect(tb, &l, n_tabs, size.x, &nr) &&
        wui_tk_rect2i_contains(nr, p)) {
        hit.on_new = true;
        return hit;
    }

    return hit;
}
