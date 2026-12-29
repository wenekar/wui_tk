/* Retained animated tab bar widget with drag-reorder, tear-off, and accessibility. */

#include "ui/widgets/tabbar/internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/audit.h"
#include "wui_tk/ui.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum drag_finish_kind {
    FINISH_NONE = 0,
    FINISH_REORDER,
    FINISH_DETACH
};

static char *tb_strdup(const char *s) {
    size_t len = s ? strlen(s) : 0u;
    char *out = (char *)malloc(len + 1u);
    if (!out) {
        return NULL;
    }
    if (len > 0u) {
        memcpy(out, s, len);
    }
    out[len] = '\0';
    return out;
}

static int32_t tb_round_d(double v) {
    if (!isfinite(v)) {
        return 0;
    }
    double r = round(v);
    if (r >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    if (r <= (double)INT32_MIN) {
        return INT32_MIN;
    }
    return (int32_t)r;
}

typedef struct tb_a11y_layout_cache {
    const wui_tk_tabbar *tb;
    uint64_t style_gen;
    wui_tk_vec2i size;
    int32_t n_tabs;
    int32_t next_index;
    double base_x;
    tb_layout layout;
    bool valid;
} tb_a11y_layout_cache;

static _Thread_local tb_a11y_layout_cache g_tb_a11y_cache;

static void tb_a11y_cache_invalidate(const wui_tk_tabbar *tb) {
    if (g_tb_a11y_cache.tb == tb) {
        g_tb_a11y_cache.valid = false;
    }
}

static bool tb_ensure_capacity(wui_tk_tabbar *tb, int32_t n) {
    if (!tb || n <= tb->state.capacity) {
        return true;
    }
    if (n > INT32_MAX || (size_t)n > SIZE_MAX / sizeof(*tb->state.tabs)) {
        return false;
    }
    int32_t cap = tb->state.capacity > 0 ? tb->state.capacity : 8;
    while (cap < n) {
        if (cap > INT32_MAX / 2 || (size_t)cap > SIZE_MAX / 2u / sizeof(*tb->state.tabs)) {
            cap = n;
            break;
        }
        cap *= 2;
    }
    wui_tk_tab_state *tabs = (wui_tk_tab_state *)realloc(
        tb->state.tabs, (size_t)cap * sizeof(*tabs));
    if (!tabs) {
        return false;
    }
    memset(&tabs[tb->state.capacity], 0,
           (size_t)(cap - tb->state.capacity) * sizeof(*tabs));
    tb->state.tabs = tabs;
    tb->state.capacity = cap;
    return true;
}

bool tb_ensure_tabs(wui_tk_tabbar *tb, int32_t n) {
    if (!tb || n < 0) {
        return false;
    }
    if (n > tb->state.capacity && !tb_ensure_capacity(tb, n)) {
        return false;
    }
    if (n > tb->state.tab_cap) {
        memset(&tb->state.tabs[tb->state.tab_cap], 0,
               (size_t)(n - tb->state.tab_cap) * sizeof(*tb->state.tabs));
        for (int32_t i = tb->state.tab_cap; i < n; i++) {
            tb->state.tabs[i].open.value = 1.0f;
            tb->state.tabs[i].open.to = 1.0f;
            tb->state.tabs[i].accessibility_id = wui_tk_widget_accessibility_id_allocate();
        }
        tb->state.tab_cap = n;
    }
    for (int32_t i = 0; i < n; i++) {
        if (tb->state.tabs[i].accessibility_id == 0u) {
            tb->state.tabs[i].accessibility_id = wui_tk_widget_accessibility_id_allocate();
        }
    }
    return true;
}

static void ripple(
    wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    int32_t index,
    wui_tk_vec2i click_pos,
    uint64_t now_ms) {
    if (!tb || index < 0 || index >= tb->state.tab_cap) {
        return;
    }
    wui_tk_rect2i r = {0};
    if (!tb_tab_rect_at(tb, n_tabs, size, index, &r)) {
        return;
    }
    wui_tk_css_style tab_fb;
    const wui_tk_css_style *tab = tb_style_ptr(tb, tb_part()->tab, WUI_TK_CSS_PSEUDO_NONE, &tab_fb);
    wui_tk_color color = (tab->has_flags & WUI_TK_CSS_HAS_RIPPLE_COLOR) != 0u
        ? tab->ripple_color : (wui_tk_color){0};
    if (color.a > 0u) {
        uint32_t duration = (tab->has_flags & WUI_TK_CSS_HAS_RIPPLE_DURATION) != 0u
            ? (uint32_t)tab->ripple_duration_ms : 0u;
        wui_tk_ripple *slots = tb->state.tabs[index].ripples;
        wui_tk_ripple *target = NULL;
        int oldest = 0;
        for (int i = 0; i < WUI_TK_TAB_RIPPLE_SLOTS; i++) {
            if (!slots[i].active) {
                target = &slots[i];
                break;
            }
            if (slots[i].start_ms < slots[oldest].start_ms) {
                oldest = i;
            }
        }
        if (!target) {
            target = &slots[oldest];
        }
        wui_tk_rect2i local_r = wui_tk_rect2i_make(0, 0, r.width, r.height);
        wui_tk_vec2i local_origin = wui_tk_vec2i_sub(click_pos, wui_tk_rect2i_pos(r));
        wui_tk_ripple_start(target, local_r, local_origin, color, now_ms, duration);
        wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
}

static void set_hover(
    wui_tk_tabbar *tb,
    int32_t hover_tab,
    int32_t hover_close,
    uint64_t now_ms) {
    if (!tb) {
        return;
    }
    tb->state.hover_tab = hover_tab;
    tb->state.hover_close = hover_close;
    int32_t top = hover_tab > hover_close ? hover_tab : hover_close;
    if (top >= 0 && top >= tb->state.tab_cap) {
        tb_ensure_tabs(tb, top + 1);
    }
    for (int32_t i = 0; i < tb->state.tab_cap; i++) {
        float target = (i == hover_close) ? 1.0f : 0.0f;
        wui_tk_hover_anim_set_target(&tb->state.tabs[i].close_hover, target, now_ms);
        float bg_target = (i == hover_tab) ? 1.0f : 0.0f;
        wui_tk_hover_anim_set_target(&tb->state.tabs[i].hover_bg, bg_target, now_ms);
    }
}

static void set_hover_new(wui_tk_tabbar *tb, bool hover_new, uint64_t now_ms) {
    if (!tb) {
        return;
    }
    tb->state.hover_new = hover_new;
    wui_tk_hover_anim_set_target(&tb->state.new_hover, hover_new ? 1.0f : 0.0f, now_ms);
}

static void hover_anim_snap(wui_tk_hover_anim *a, float value) {
    a->value = value;
    a->from = value;
    a->to = value;
    a->start_ms = 0u;
}

static bool hover_anim_step(
    wui_tk_hover_anim *a,
    uint64_t now_ms,
    uint32_t duration_ms,
    wui_tk_easing easing,
    bool *changed) {
    float before = a->value;
    bool active = wui_tk_hover_anim_tick(a, now_ms, duration_ms, easing);
    if (a->value != before) {
        *changed = true;
    }
    return active;
}

static void clear_hover(wui_tk_tabbar *tb, uint64_t now_ms) {
    if (!tb) {
        return;
    }
    if (now_ms == 0u) {
        tb->state.hover_tab = -1;
        tb->state.hover_close = -1;
        tb->state.hover_new = false;
        for (int32_t i = 0; i < tb->state.tab_cap; i++) {
            hover_anim_snap(&tb->state.tabs[i].close_hover, 0.0f);
            hover_anim_snap(&tb->state.tabs[i].hover_bg, 0.0f);
        }
        hover_anim_snap(&tb->state.new_hover, 0.0f);
        return;
    }
    set_hover(tb, -1, -1, now_ms);
    set_hover_new(tb, false, now_ms);
}

static bool bar_tick(wui_tk_tabbar *tb, wui_tk_vec2i size, uint64_t now_ms, bool *out_changed) {
    (void)size;
    if (!tb) {
        return false;
    }
    tb->state.last_tick_ms = now_ms;
    bool animating = false;
    bool changed = false;

    wui_tk_css_style tab_fb;
    const wui_tk_css_style *tab = tb_style_ptr(tb, tb_part()->tab, WUI_TK_CSS_PSEUDO_NONE, &tab_fb);
    uint32_t fade_ms = ((tab->has_flags & WUI_TK_CSS_HAS_TRANSITION_DURATION) != 0u &&
                        isfinite(tab->transition_duration) &&
                        tab->transition_duration >= 1.0f &&
                        tab->transition_duration < 4294967296.0f)
        ? (uint32_t)tab->transition_duration : 0u;
    int32_t live_tabs = 0;
    int32_t count = tb->state.n_tabs < tb->state.tab_cap ? tb->state.n_tabs : tb->state.tab_cap;
    for (int32_t i = 0; i < count; i++) {
        wui_tk_tab_state *tab_st = &tb->state.tabs[i];
        if (hover_anim_step(&tab_st->close_hover, now_ms,
                            WUI_TK_TABBAR_ANIM_DURATION_MS,
                            WUI_TK_EASING_EASE_OUT_CUBIC, &changed)) {
            animating = true;
        }
        if (hover_anim_step(&tab_st->hover_bg, now_ms, fade_ms,
                            WUI_TK_EASING_EASE_OUT_CUBIC, &changed)) {
            animating = true;
        }
        for (int slot = 0; slot < WUI_TK_TAB_RIPPLE_SLOTS; slot++) {
            wui_tk_ripple *ripple = &tab_st->ripples[slot];
            if (!ripple->active) {
                continue;
            }
            if (wui_tk_ripple_eval(ripple, now_ms, NULL, NULL)) {
                animating = true;
            } else {
                ripple->active = false;
                changed = true;
            }
        }
        if (hover_anim_step(&tab_st->slide, now_ms,
                            WUI_TK_TABBAR_SLIDE_ANIM_MS,
                            WUI_TK_EASING_EASE_OUT_CUBIC, &changed)) {
            animating = true;
        }
        if (!tab_st->closing) {
            live_tabs++;
            if (tab_st->open.value <= 0.0f && tab_st->open.to <= 0.0f) {
                tab_st->open.value = 1.0f;
                tab_st->open.to = 1.0f;
                changed = true;
            } else {
                if (tab_st->open.to != 1.0f) {
                    wui_tk_hover_anim_set_target(&tab_st->open, 1.0f, now_ms);
                }
                if (hover_anim_step(&tab_st->open, now_ms,
                                    WUI_TK_TABBAR_RESIZE_ANIM_MS,
                                    WUI_TK_EASING_IN_OUT_CUBIC, &changed)) {
                    animating = true;
                }
            }
        } else if (hover_anim_step(&tab_st->open, now_ms,
                                   WUI_TK_TABBAR_RESIZE_ANIM_MS,
                                   WUI_TK_EASING_IN_OUT_CUBIC, &changed)) {
            animating = true;
        }
    }

    if (hover_anim_step(&tb->state.new_hover, now_ms,
                        WUI_TK_TABBAR_ANIM_DURATION_MS,
                        WUI_TK_EASING_EASE_OUT_CUBIC, &changed)) {
        animating = true;
    }

    if (tb->state.reveal.start_ms != 0u) {
        float want = (live_tabs >= 2 || tb->state.external_drag) ? 1.0f : 0.0f;
        if (tb->state.reveal.to != want) {
            wui_tk_hover_anim_set_target(&tb->state.reveal, want, now_ms);
        }
        if (hover_anim_step(&tb->state.reveal, now_ms,
                            WUI_TK_TABBAR_RESIZE_ANIM_MS,
                            WUI_TK_EASING_IN_OUT_CUBIC, &changed)) {
            animating = true;
        }
        if (tb->state.reveal.value == tb->state.reveal.to) {
            tb->state.reveal.start_ms = 0u;
        }
    }
    if (out_changed) {
        *out_changed = changed;
    }
    return animating;
}

static void cancel_drag(wui_tk_tabbar *tb);

bool wui_tk_tabbar_begin_close(wui_tk_tabbar *tb, int32_t index, uint64_t now_ms) {
    if (!tb || index < 0 || index >= tb->state.tab_cap) {
        return false;
    }
    wui_tk_tab_state *tab = &tb->state.tabs[index];
    if (tab->closing) {
        return true;
    }
    tab->closing = true;
    if (tb->state.pressed_tab == index) {
        tb->state.pressed_tab = -1;
    }
    if (tb->state.pressed_close == index) {
        tb->state.pressed_close = -1;
    }
    if (tb->state.drag_state != WUI_TK_TAB_DRAG_NONE && tb->state.drag_tab == index) {
        cancel_drag(tb);
        wui_tk_widget_release_pointer(&tb->widget);
    }
    if (tb->state.hover_tab == index || tb->state.hover_close == index) {
        set_hover(tb, -1, -1, now_ms);
    }
    if (tab->open.value <= 0.0f) {
        tab->open.value = 1.0f;
    }
    wui_tk_hover_anim_set_target(&tab->open, 0.0f, now_ms);

    int32_t count = tb->state.n_tabs < tb->state.tab_cap ? tb->state.n_tabs : tb->state.tab_cap;
    if (tb_live_tabs(tb, count > 0 ? count : tb->state.tab_cap) <= 1) {
        if (tb->state.reveal.start_ms == 0u) {
            tb->state.reveal.value = 1.0f;
            tb->state.reveal.to = 1.0f;
        }
        wui_tk_hover_anim_set_target(&tb->state.reveal, 0.0f, now_ms);
    }
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return true;
}

bool wui_tk_tabbar_begin_open(wui_tk_tabbar *tb, int32_t index, uint64_t now_ms) {
    if (!tb || index < 0 || index >= tb->state.tab_cap) {
        return false;
    }
    wui_tk_tab_state *tab = &tb->state.tabs[index];
    if (tab->closing) {
        return false;
    }
    tab->open.value = 0.0f;
    tab->open.from = 0.0f;
    tab->open.to = 0.0f;
    wui_tk_hover_anim_set_target(&tab->open, 1.0f, now_ms);

    if (tb->state.tab_cap == 2 && tb->state.reveal.start_ms == 0u) {
        tb->state.reveal.value = 0.0f;
        tb->state.reveal.to = 0.0f;
    }
    if (tb->state.tab_cap == 2) {
        wui_tk_hover_anim_set_target(&tb->state.reveal, 1.0f, now_ms);
    }
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return true;
}

bool wui_tk_tabbar_is_closing(const wui_tk_tabbar *tb, int32_t index) {
    return tb && index >= 0 && index < tb->state.tab_cap && tb->state.tabs[index].closing;
}

int32_t wui_tk_tabbar_closing_tab(const wui_tk_tabbar *tb) {
    if (!tb) {
        return -1;
    }
    for (int32_t i = 0; i < tb->state.tab_cap; i++) {
        if (tb->state.tabs[i].closing) {
            return i;
        }
    }
    return -1;
}

bool wui_tk_tabbar_closing_done(const wui_tk_tabbar *tb) {
    int32_t i = wui_tk_tabbar_closing_tab(tb);
    if (i < 0) {
        return false;
    }
    return tb->state.tabs[i].open.value <= 0.0f;
}

static void tb_slide_reset(wui_tk_tab_state *t) {
    t->slide.value = 0.0f;
    t->slide.from = 0.0f;
    t->slide.to = 0.0f;
    t->slide.start_ms = 0u;
}

static void tb_clear_ripples(wui_tk_tab_state *t) {
    memset(t->ripples, 0, sizeof(t->ripples));
}

static void tb_slide_tabs_to(
    wui_tk_tabbar *tb,
    int32_t n_tabs,
    int32_t lo,
    int32_t hi,
    float disp,
    uint64_t now_ms) {
    if (!tb_ensure_tabs(tb, n_tabs)) {
        return;
    }
    uint64_t now = now_ms ? now_ms : (tb->state.last_tick_ms ? tb->state.last_tick_ms : 1u);
    for (int32_t i = 0; i < n_tabs; i++) {
        wui_tk_hover_anim_set_target(
            &tb->state.tabs[i].slide, (i >= lo && i < hi) ? disp : 0.0f, now);
    }
}

static void drag_start(
    wui_tk_tabbar *tb,
    int32_t index,
    wui_tk_vec2i click_pos,
    wui_tk_rect2i tab_rect) {
    if (!tb || index < 0) {
        return;
    }
    tb->state.drag_state = WUI_TK_TAB_DRAG_PENDING;
    tb->state.drag_tab = index;
    tb->state.drag_target_slot = index;
    tb->state.drag_origin = click_pos;
    tb->state.drag_pos = click_pos;
    tb->state.drag_grab_x = click_pos.x - tab_rect.x;
    for (int32_t i = 0; i < tb->state.tab_cap; i++) {
        tb_slide_reset(&tb->state.tabs[i]);
    }
}

static bool drag_motion(
    wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    wui_tk_vec2i p,
    uint64_t now_ms) {
    if (!tb || tb->state.drag_state == WUI_TK_TAB_DRAG_NONE || n_tabs < 1) {
        return false;
    }
    tb->state.drag_pos = p;
    int64_t dx = (int64_t)p.x - tb->state.drag_origin.x;
    int64_t dy = (int64_t)p.y - tb->state.drag_origin.y;
    const wui_tk_css_scale_ctx *ctx = tb_ctx(tb);
    int32_t slop = wui_tk_ctx_px(ctx, 5);
    if (slop < 1) {
        slop = 1;
    }

    if (tb->state.drag_state == WUI_TK_TAB_DRAG_PENDING) {
        if ((double)dx * (double)dx + (double)dy * (double)dy < (double)slop * (double)slop) {
            return false;
        }
        tb->state.drag_state = WUI_TK_TAB_DRAG_REORDER;
        if (tb->state.drag_tab >= 0 && tb->state.drag_tab < tb->state.tab_cap) {
            tb_clear_ripples(&tb->state.tabs[tb->state.drag_tab]);
        }
    }

    int32_t h = tb_bar_height(tb, tb_css_height(tb), n_tabs);
    int32_t margin = wui_tk_ctx_px(ctx, 25);
    if ((int64_t)p.y > (int64_t)h + margin || p.y < -margin ||
        (int64_t)p.x > (int64_t)size.x + margin || p.x < -margin) {
        tb->state.drag_state = WUI_TK_TAB_DRAG_DETACH;
    } else {
        tb->state.drag_state = WUI_TK_TAB_DRAG_REORDER;
    }

    tb_layout l = tb_layout_for(tb, n_tabs, size);
    double stride_d = l.share > 0.0f
        ? (double)l.share + (double)l.gap
        : (double)l.tab_width + (double)l.gap;
    float stride_f = (float)stride_d;

    if (tb->state.drag_state == WUI_TK_TAB_DRAG_REORDER) {
        /* tab_x is the dragged tab's left edge; adding half a stride rounds
         * symmetrically to the nearest slot once the tab crosses a midpoint. */
        int64_t tab_x = (int64_t)p.x - tb->state.drag_grab_x;
        int64_t rel_x = tab_x - l.pad.left;
        int32_t slot = 0;
        if (stride_d > 0.0) {
            double slot_d = floor(((double)rel_x + stride_d * 0.5) / stride_d);
            if (!isfinite(slot_d) || slot_d <= 0.0) {
                slot = 0;
            } else if (slot_d >= (double)(n_tabs - 1)) {
                slot = n_tabs - 1;
            } else {
                slot = (int32_t)slot_d;
            }
        }
        tb->state.drag_target_slot = slot;

        int32_t lo = 0, hi = 0;
        float disp = 0.0f;
        if (tb->state.drag_tab < slot) {
            lo = tb->state.drag_tab + 1;
            hi = slot + 1;
            disp = -stride_f;
        } else if (tb->state.drag_tab > slot) {
            lo = slot;
            hi = tb->state.drag_tab;
            disp = +stride_f;
        }
        tb_slide_tabs_to(tb, n_tabs, lo, hi, disp, now_ms);
    } else if (tb->state.drag_state == WUI_TK_TAB_DRAG_DETACH) {
        tb_slide_tabs_to(tb, n_tabs, tb->state.drag_tab + 1, n_tabs, -stride_f, now_ms);
    }
    return true;
}

static enum drag_finish_kind drag_finish(
    wui_tk_tabbar *tb,
    int32_t *out_target_slot) {
    if (!tb || tb->state.drag_state == WUI_TK_TAB_DRAG_NONE) {
        if (out_target_slot) *out_target_slot = -1;
        return FINISH_NONE;
    }
    wui_tk_tab_drag_state st = (wui_tk_tab_drag_state)tb->state.drag_state;
    int32_t target = tb->state.drag_target_slot;
    int32_t dragged = tb->state.drag_tab;

    tb->state.drag_state = WUI_TK_TAB_DRAG_NONE;
    tb->state.drag_tab = -1;
    tb->state.drag_target_slot = -1;
    for (int32_t i = 0; i < tb->state.tab_cap; i++) {
        tb_slide_reset(&tb->state.tabs[i]);
    }

    if (st == WUI_TK_TAB_DRAG_DETACH) {
        if (out_target_slot) *out_target_slot = dragged;
        return FINISH_DETACH;
    }
    if (st == WUI_TK_TAB_DRAG_REORDER) {
        if (out_target_slot) *out_target_slot = target;
        return FINISH_REORDER;
    }
    if (out_target_slot) *out_target_slot = -1;
    return FINISH_NONE;
}

static void drag_cancel(wui_tk_tabbar *tb) {
    if (!tb) {
        return;
    }
    tb->state.drag_state = WUI_TK_TAB_DRAG_NONE;
    tb->state.drag_tab = -1;
    tb->state.drag_target_slot = -1;
    for (int32_t i = 0; i < tb->state.tab_cap; i++) {
        tb_slide_reset(&tb->state.tabs[i]);
    }
}

bool wui_tk_tabbar_is_dragging(const wui_tk_tabbar *tb) {
    return tb && (tb->state.drag_state == WUI_TK_TAB_DRAG_REORDER ||
                  tb->state.drag_state == WUI_TK_TAB_DRAG_DETACH);
}

static int32_t tb_slot_at(
    const wui_tk_tabbar *tb,
    int32_t n_tabs,
    wui_tk_vec2i size,
    wui_tk_vec2i p) {
    if (!tb || n_tabs < 1) {
        return -1;
    }
    int32_t h = tb_drop_height(tb, n_tabs);
    if (p.x < 0 || p.x >= size.x || p.y < 0 || p.y >= h) {
        return -1;
    }
    tb_layout l = tb_layout_for(tb, n_tabs, size);
    int32_t slot = 0;
    double base_x = (double)l.pad.left;
    for (int32_t i = 0; i < n_tabs; i++) {
        int32_t width = tb_tab_width_at(tb, &l, i);
        int32_t x = tb_round_d(base_x);
        base_x += (double)tb_tab_width_f(tb, &l, i) + (double)l.gap * (double)tb_open_progress(tb, i);
        if ((int64_t)p.x - x <= width / 2) {
            break;
        }
        slot = i + 1;
    }
    return slot;
}

static void external_drag_at(
    wui_tk_tabbar *tb,
    bool active,
    wui_tk_vec2i p,
    int32_t n_tabs,
    wui_tk_vec2i size) {
    if (!tb) {
        return;
    }
    int32_t h = tb_drop_height(tb, n_tabs);
    if (!active || n_tabs < 1 || p.x < 0 || p.x >= size.x || p.y < 0 || p.y >= h) {
        tb->state.external_drag = false;
        tb->state.external_slot = -1;
        uint64_t now = tb->state.last_tick_ms ? tb->state.last_tick_ms : 1u;
        for (int32_t i = 0; i < tb->state.tab_cap; i++) {
            wui_tk_hover_anim_set_target(&tb->state.tabs[i].slide, 0.0f, now);
        }
        return;
    }
    bool was_external = tb->state.external_drag;
    tb->state.external_drag = true;
    if (n_tabs == 1 && !was_external) {
        uint64_t now = tb->state.last_tick_ms ? tb->state.last_tick_ms : 1u;
        wui_tk_hover_anim_set_target(&tb->state.reveal, 1.0f, now);
    }
    tb_layout l = tb_layout_for(tb, n_tabs, size);
    int32_t slot = tb_slot_at(tb, n_tabs, size, p);
    if (slot < 0) {
        slot = 0;
    }
    tb->state.external_slot = slot;
    float stride_f = l.share > 0.0f ? l.share + (float)l.gap : (float)(l.tab_width + l.gap);
    tb_slide_tabs_to(tb, n_tabs, slot, n_tabs, stride_f, 0u);
}

static wui_tk_tabbar *tb_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_tabbar, widget);
}

static void notify(
    wui_tk_tabbar *tb,
    int32_t kind,
    int32_t id,
    int32_t index,
    int32_t arg,
    wui_tk_vec2i pos,
    uint32_t modifiers) {
    wui_tk_action act = {0};
    act.kind = (wui_tk_action_kind)kind;
    act.id = id;
    act.index = index;
    act.arg = arg;
    act.pos = pos;
    act.modifiers = modifiers;
    wui_tk_widget_notify(&tb->widget, act);
}

static void clear_drop(wui_tk_tabbar *tb) {
    if (tb->state.drag_slot < 0 && !wui_tk_drop_indicator_active(&tb->state.drop)) {
        return;
    }
    tb->state.drop = (wui_tk_drop_indicator){0};
    tb->state.drag_slot = -1;
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static void show_drop(wui_tk_tabbar *tb, int32_t n_tabs, int32_t slot) {
    if (!tb || slot < 0 || n_tabs < 1) {
        if (tb) {
            clear_drop(tb);
        }
        return;
    }
    tb_layout l = tb_layout_for(tb, n_tabs, tb->state.size);
    const wui_tk_css_scale_ctx *ctx = tb_ctx(tb);
    wui_tk_css_style mark_fb;
    const wui_tk_css_style *mark =
        tb_style_ptr(tb, tb_part()->drop_mark, WUI_TK_CSS_PSEUDO_NONE, &mark_fb);
    int32_t width = wui_tk_css_ctx_size(ctx, mark->width, (float)wui_tk_ctx_px(ctx, 3));
    double base_x = (double)l.pad.left;
    for (int32_t i = 0; i < slot; i++) {
        double open = (double)tb_open_progress(tb, i);
        base_x += (double)l.share * open;
        base_x += (double)l.gap * open;
    }
    int64_t x = (int64_t)tb_round_d(base_x) - width / 2;
    if (x < l.pad.left) x = l.pad.left;
    int64_t max_x = (int64_t)tb->state.size.x - l.pad.right - width;
    if (x > max_x) x = max_x;
    int32_t y = wui_tk_sat_i32(
        (int64_t)l.pad.top + ((int64_t)l.height - l.pad.top - l.pad.bottom - l.tab_height) / 2);
    wui_tk_drop_indicator next = {
        .rect = wui_tk_rect2i_make(wui_tk_sat_i32(x), y, width, l.tab_height),
        .mark = WUI_TK_DROP_MARK_TAB
    };
    if (wui_tk_rect2i_is_empty(next.rect)) {
        clear_drop(tb);
        return;
    }
    next.rect = wui_tk_rect2i_translate(next.rect, wui_tk_rect2i_pos(tb->widget.bounds));
    if (wui_tk_rect2i_eq(next.rect, tb->state.drop.rect) &&
        next.mark == tb->state.drop.mark && tb->state.drag_slot == slot) {
        return;
    }
    tb->state.drop = next;
    tb->state.drag_slot = slot;
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static int32_t active_tab(const wui_tk_tabbar *tb) {
    if (!tb || !tb->state.labels) {
        return 0;
    }
    int32_t n = tb->state.n_tabs < tb->state.labels_cap ? tb->state.n_tabs : tb->state.labels_cap;
    for (int32_t i = 0; i < n; i++) {
        if (tb->state.labels[i].active) {
            return i;
        }
    }
    return 0;
}

static void focus_item(wui_tk_tabbar *tb, int32_t index, bool activate, uint32_t modifiers) {
    int32_t n = tb->state.n_tabs;
    if (n <= 0) {
        return;
    }
    if (index < 0) index = 0;
    if (index > n) index = n;
    if (tb->state.keyboard_index != index) {
        tb->state.keyboard_index = index;
        wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
    if (activate && index == n) {
        notify(tb, WUI_TK_ACTION_ACTIVATE, WUI_TK_TABBAR_NEW_TAB, -1, 0,
               wui_tk_vec2i_make(0, 0), modifiers);
    } else if (activate) {
        notify(tb, WUI_TK_ACTION_ACTIVATE, 0, index, 0, wui_tk_vec2i_make(0, 0), modifiers);
    }
}

static bool tabbar_key(wui_tk_tabbar *tb, const wui_tk_key_event *key) {
    int32_t n = tb->state.n_tabs;
    if (n <= 0 || key->action == WUI_TK_UI_KEY_RELEASE) {
        return false;
    }
    switch (key->key) {
    case WUI_TK_UI_KEY_LEFT:
    case WUI_TK_UI_KEY_RIGHT: {
        int32_t count = n + 1;
        int32_t index = tb->state.keyboard_index;
        if (index < 0 || index >= count) {
            index = active_tab(tb);
        }
        index = (index + (key->key == WUI_TK_UI_KEY_RIGHT ? 1 : count - 1)) % count;
        focus_item(tb, index, false, key->mods);
        return true;
    }
    case WUI_TK_UI_KEY_HOME:
        if (key->action != WUI_TK_UI_KEY_PRESS) return true;
        focus_item(tb, 0, false, key->mods);
        return true;
    case WUI_TK_UI_KEY_END:
        if (key->action != WUI_TK_UI_KEY_PRESS) return true;
        focus_item(tb, n - 1, false, key->mods);
        return true;
    case WUI_TK_UI_KEY_ENTER:
        if (key->action != WUI_TK_UI_KEY_PRESS) return true;
        focus_item(tb, tb->state.keyboard_index, true, key->mods);
        return true;
    case WUI_TK_UI_KEY_ESCAPE:
        wui_tk_surface_focus(wui_tk_widget_surface(&tb->widget), NULL);
        return true;
    case WUI_TK_UI_KEY_CHAR:
        if (key->text == ' ' && key->action == WUI_TK_UI_KEY_PRESS) {
            focus_item(tb, tb->state.keyboard_index, true, key->mods);
            return true;
        }
        if (key->text == '+' && key->action == WUI_TK_UI_KEY_PRESS) {
            notify(tb, WUI_TK_ACTION_ACTIVATE, WUI_TK_TABBAR_NEW_TAB, -1, 0,
                   wui_tk_vec2i_make(0, 0), key->mods);
            return true;
        }
        return false;
    case WUI_TK_UI_KEY_DELETE:
        if (key->action == WUI_TK_UI_KEY_PRESS) {
            int32_t index = tb->state.keyboard_index;
            if (index == n) return true;
            if (index < 0 || index > n) index = active_tab(tb);
            notify(tb, WUI_TK_ACTION_CLOSE, 0, index, 0, wui_tk_vec2i_make(0, 0), key->mods);
        }
        return true;
    default:
        return false;
    }
}

static wui_tk_vec2i grab_point(const wui_tk_tabbar *tb) {
    wui_tk_rect2i tab = {0};
    tb_tab_rect_at(tb, tb->state.n_tabs, tb->state.size, tb->state.drag_tab, &tab);
    return wui_tk_vec2i_make(tb->state.drag_grab_x, tb->state.drag_origin.y - tab.y);
}

static void hover(wui_tk_tabbar *tb, tb_hit hit, uint64_t now_ms, uint32_t modifiers) {
    int32_t tab = hit.index;
    int32_t close = hit.on_close ? hit.index : -1;
    if (tab == tb->state.hover_tab && close == tb->state.hover_close &&
        hit.on_new == tb->state.hover_new) {
        return;
    }
    bool tab_changed = (tab != tb->state.hover_tab);
    set_hover(tb, tab, close, now_ms);
    set_hover_new(tb, hit.on_new, now_ms);
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    if (tab_changed) {
        notify(tb, WUI_TK_ACTION_HIGHLIGHT, 0, tab, 0, wui_tk_vec2i_make(0, 0), modifiers);
    }
}

static void cancel_drag(wui_tk_tabbar *tb) {
    if (tb->state.drag_state == WUI_TK_TAB_DRAG_NONE) {
        return;
    }
    int32_t tab = tb->state.drag_tab;
    bool reported = (tb->state.drag_state != WUI_TK_TAB_DRAG_PENDING);
    drag_cancel(tb);
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    if (reported) {
        notify(tb, WUI_TK_TAB_ACTION_DRAG, WUI_TK_TAB_DRAG_NONE, tab, 0,
               wui_tk_vec2i_make(0, 0), 0u);
    }
}

static bool drag_moved(
    wui_tk_tabbar *tb,
    wui_tk_vec2i local,
    wui_tk_vec2i pos,
    uint64_t now_ms,
    uint32_t modifiers) {
    int32_t n = tb->state.n_tabs;
    if (!drag_motion(tb, n, tb->state.size, local, now_ms)) {
        return true;
    }
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    int32_t tab = tb->state.drag_tab;
    wui_tk_tab_drag_state state = (wui_tk_tab_drag_state)tb->state.drag_state;
    if (state == WUI_TK_TAB_DRAG_PENDING) {
        return true;
    }
    if (state == WUI_TK_TAB_DRAG_DETACH) {
        wui_tk_action tear = {0};
        tear.kind = (wui_tk_action_kind)WUI_TK_TAB_ACTION_TEAR_OFF;
        tear.index = tab;
        tear.pos = grab_point(tb);
        tear.modifiers = modifiers;
        if (wui_tk_widget_notify(&tb->widget, tear)) {
            drag_cancel(tb);
            tb->state.pressed_tab = -1;
            wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
            wui_tk_widget_release_pointer(&tb->widget);
            return true;
        }
    }
    notify(tb, WUI_TK_TAB_ACTION_DRAG, (int32_t)state, tab, 0, pos, modifiers);
    return true;
}

static bool drag_released(wui_tk_tabbar *tb, uint32_t modifiers) {
    int32_t tab = tb->state.drag_tab;
    wui_tk_vec2i grab = grab_point(tb);
    int32_t slot = -1;
    enum drag_finish_kind finish = drag_finish(tb, &slot);
    wui_tk_widget_release_pointer(&tb->widget);
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    if (finish == FINISH_REORDER) {
        notify(tb, WUI_TK_TAB_ACTION_MOVE, 0, tab, slot, wui_tk_vec2i_make(0, 0), modifiers);
    } else if (finish == FINISH_DETACH) {
        notify(tb, WUI_TK_TAB_ACTION_MOVE, 0, tab, -1, grab, modifiers);
    }
    return true;
}

static void clear_auxiliary_press(wui_tk_tabbar *tb) {
    if (tb->state.pressed_close >= 0 || tb->state.pressed_new) {
        tb->state.pressed_close = -1;
        tb->state.pressed_new = false;
        wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
}

static bool pressed(
    wui_tk_tabbar *tb,
    const wui_tk_pointer_event *pe,
    wui_tk_vec2i local,
    uint64_t now_ms) {
    int32_t n = tb->state.n_tabs;
    wui_tk_vec2i size = tb->state.size;
    tb_hit hit = tb_hit_at(tb, n, size, local);
    if (hit.on_new) {
        if (pe->button == 0u) {
            tb->state.pressed_new = true;
            wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
            notify(tb, WUI_TK_ACTION_ACTIVATE, WUI_TK_TABBAR_NEW_TAB, -1, 0,
                   wui_tk_vec2i_make(0, 0), pe->mods);
        }
        return true;
    }
    if (hit.index < 0) {
        return false;
    }
    if (pe->button == 1u || (pe->button == 0u && hit.on_close)) {
        if (pe->button == 0u) {
            tb->state.pressed_close = hit.index;
            wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        }
        notify(tb, WUI_TK_ACTION_CLOSE, 0, hit.index, 0, wui_tk_vec2i_make(0, 0), pe->mods);
        return true;
    }
    if (pe->button != 0u) {
        return true;
    }
    tb->state.pressed_tab = hit.index;
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    wui_tk_rect2i tab_r = {0};
    if (tb_tab_rect_at(tb, n, size, hit.index, &tab_r)) {
        drag_start(tb, hit.index, local, tab_r);
        wui_tk_widget_capture_pointer(&tb->widget);
    }
    ripple(tb, n, size, hit.index, local, now_ms);
    notify(tb, WUI_TK_ACTION_ACTIVATE, 0, hit.index, 0, wui_tk_vec2i_make(0, 0), pe->mods);
    return true;
}

static bool tb_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_tabbar *tb = tb_of(widget);
    if (event->kind == WUI_TK_EVENT_FOCUS_IN) {
        tb->state.keyboard_index = active_tab(tb);
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_FOCUS_OUT) {
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_KEY) {
        return tabbar_key(tb, &event->data.key);
    }
    if (event->kind == WUI_TK_EVENT_DRAG_ENTER ||
        event->kind == WUI_TK_EVENT_DRAG_OVER) {
        if (tb->state.n_tabs < 1) {
            clear_drop(tb);
            return false;
        }
        int32_t slot = tb_slot_at(
            tb, tb->state.n_tabs, tb->state.size,
            wui_tk_widget_to_local(widget, event->data.drag.pos));
        show_drop(tb, tb->state.n_tabs, slot);
        return slot >= 0;
    }
    if (event->kind == WUI_TK_EVENT_DRAG_LEAVE) {
        clear_drop(tb);
        return true;
    }
    if (event->kind == WUI_TK_EVENT_DROP) {
        clear_drop(tb);
        return false;
    }
    if (event->kind == WUI_TK_EVENT_POINTER) {
        clear_drop(tb);
    }
    if (event->kind == WUI_TK_EVENT_CAPTURE_LOST) {
        clear_auxiliary_press(tb);
        if (tb->state.pressed_tab >= 0) {
            tb->state.pressed_tab = -1;
            wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        }
        cancel_drag(tb);
        clear_drop(tb);
        return true;
    }
    if (event->kind != WUI_TK_EVENT_POINTER) {
        return false;
    }
    const wui_tk_pointer_event *pe = &event->data.pointer;
    if (pe->kind == WUI_TK_POINTER_LEAVE ||
        (pe->kind == WUI_TK_POINTER_RELEASE && pe->button == 0u)) {
        clear_auxiliary_press(tb);
    }
    if (pe->kind == WUI_TK_POINTER_RELEASE && pe->button == 0u && tb->state.pressed_tab >= 0) {
        tb->state.pressed_tab = -1;
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
    wui_tk_vec2i local = wui_tk_widget_to_local(widget, pe->pos);
    int32_t h = tb_bar_height(tb, tb_css_height(tb), tb->state.n_tabs);
    bool on_bar = (local.y >= 0 && local.y < h);
    switch (pe->kind) {
    case WUI_TK_POINTER_LEAVE: {
        tb_hit none = { .index = -1 };
        hover(tb, none, event->time_ms, pe->mods);
        if (!wui_tk_widget_is_captured(widget)) {
            cancel_drag(tb);
        }
        return false;
    }
    case WUI_TK_POINTER_MOTION:
        if (tb->state.drag_state != WUI_TK_TAB_DRAG_NONE) {
            return drag_moved(tb, local, pe->pos, event->time_ms, pe->mods);
        }
        {
            tb_hit hit = tb_hit_at(tb, tb->state.n_tabs, tb->state.size, local);
            if (tb->state.pressed_new && !hit.on_new) {
                tb->state.pressed_new = false;
                wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
            }
            if (tb->state.pressed_close >= 0 &&
                (!hit.on_close || hit.index != tb->state.pressed_close)) {
                tb->state.pressed_close = -1;
                wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
            }
            hover(tb, hit, event->time_ms, pe->mods);
        }
        return false;
    case WUI_TK_POINTER_PRESS:
        if (tb->state.drag_state != WUI_TK_TAB_DRAG_NONE) {
            return true;
        }
        if (!on_bar) {
            return false;
        }
        {
            tb_hit hit = tb_hit_at(tb, tb->state.n_tabs, tb->state.size, local);
            if (pe->button == 0u && (hit.index >= 0 || hit.on_new)) {
                focus_item(tb, hit.on_new ? tb->state.n_tabs : hit.index, false, pe->mods);
            }
        }
        return pressed(tb, pe, local, event->time_ms);
    case WUI_TK_POINTER_RELEASE:
        if (pe->button == 0u && tb->state.drag_state != WUI_TK_TAB_DRAG_NONE) {
            bool was_dragging = wui_tk_tabbar_is_dragging(tb);
            bool had_hover = tb->state.hover_tab >= 0 || tb->state.hover_close >= 0 ||
                tb->state.hover_new;
            bool handled = drag_released(tb, pe->mods);
            if (!widget->impl.destroyed && (was_dragging || had_hover)) {
                hover(tb, tb_hit_at(tb, tb->state.n_tabs, tb->state.size, local),
                      event->time_ms, pe->mods);
            }
            return handled;
        }
        return on_bar;
    default:
        return on_bar;
    }
}

static bool tb_hit_test(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    const wui_tk_tabbar *tb = tb_of(widget);
    if (wui_tk_tabbar_is_dragging(tb)) {
        return true;
    }
    tb_hit hit = tb_hit_at(
        tb, tb->state.n_tabs, tb->state.size, wui_tk_widget_to_local(widget, pos));
    return hit.index >= 0 || hit.on_new;
}

static wui_tk_cursor tb_cursor(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    const wui_tk_tabbar *tb = tb_of(widget);
    tb_hit hit = tb_hit_at(
        tb, tb->state.n_tabs, tb->state.size, wui_tk_widget_to_local(widget, pos));
    if (hit.on_close || hit.on_new || hit.index >= 0) {
        return WUI_TK_CURSOR_ARROW;
    }
    return WUI_TK_CURSOR_AUTO;
}

static uint64_t tb_tick(wui_tk_widget *widget, uint64_t now_ms) {
    wui_tk_tabbar *tb = tb_of(widget);
    int32_t css_height = tb_css_height(tb);
    int32_t before = tb_bar_height(tb, css_height, tb->state.n_tabs);
    bool changed = false;
    bool animating = bar_tick(tb, tb->state.size, now_ms, &changed);
    if (tb_bar_height(tb, css_height, tb->state.n_tabs) != before) {
        wui_tk_widget_invalidate(widget);
    } else if (animating || changed) {
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
    return animating ? now_ms : 0u;
}

static wui_tk_vec2i tb_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_tabbar *tb = tb_of(widget);
    return wui_tk_constraints_clamp(
        constraints,
        wui_tk_vec2i_make(
            constraints.min.x,
            tb_bar_height(tb, tb_css_height(tb), tb->state.n_tabs)));
}

static void tb_do_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    tb_of(widget)->state.size = wui_tk_rect2i_size(bounds);
}

static void tb_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    wui_tk_tabbar *tb = tb_of(widget);
    if (tb->state.n_tabs > 0) {
        tb_scene_emit(
            tb, tb->state.labels, tb->state.n_tabs, tb->state.size,
            paint->scene, tb->state.last_tick_ms);
    }
}

static void tb_debug_parts(const wui_tk_widget *widget, wui_tk_debug_parts *out) {
    wui_tk_tabbar *tb = tb_of(widget);
    int32_t n = tb->state.n_tabs;
    wui_tk_vec2i size = tb->state.size;
    if (n < 1 || size.x <= 0) {
        return;
    }
    tb_layout l = tb_layout_for(tb, n, size);
    if (l.height <= 0) {
        return;
    }
    wui_tk_vec2i o = wui_tk_rect2i_pos(widget->bounds);
    wui_tk_debug_part(out, "bar", -1, wui_tk_rect2i_make(o.x, o.y, size.x, l.height));
    int32_t tab_y = wui_tk_sat_i32(
        (int64_t)l.pad.top + ((int64_t)l.height - l.pad.top - l.pad.bottom - l.tab_height) / 2);
    int64_t close_min_w = (int64_t)l.close_w + (int64_t)l.close_pad * 2;
    int64_t max_right = (int64_t)size.x - l.pad.right;
    double base_x = (double)l.pad.left;
    for (int32_t i = 0; i < n; i++) {
        double open = (double)tb_open_progress(tb, i);
        double tw_f = (double)l.share * open;
        int32_t tw = tb_round_d(tw_f);
        if (tw < 0) tw = 0;
        int64_t tx = (int64_t)tb_round_d(base_x) + tb_round_d((double)tb_tab_offset(tb, i));
        base_x += tw_f + (double)l.gap * open;
        if (tx >= size.x) {
            continue;
        }
        int64_t w = tw;
        if (tx + w > max_right) {
            w = max_right - tx;
        }
        if (w <= 0) {
            continue;
        }
        wui_tk_rect2i r = wui_tk_rect2i_make(
            wui_tk_sat_i32(tx), tab_y, wui_tk_sat_i32(w), l.tab_height);
        wui_tk_debug_part(out, "tab", i, wui_tk_rect2i_translate(r, o));
        if (w >= close_min_w) {
            wui_tk_rect2i close = tb_close_box(r, l.close_w, l.close_h, l.close_pad);
            wui_tk_debug_part(out, "tab-close", i, wui_tk_rect2i_translate(close, o));
        }
    }
    wui_tk_rect2i r = {0};
    if (tb_drop_rect(tb, &l, size, &r)) {
        wui_tk_debug_part(out, "drop-preview", -1, wui_tk_rect2i_translate(r, o));
    }
    if (wui_tk_drop_indicator_active(&tb->state.drop)) {
        wui_tk_debug_part(out, "drop-mark", -1, tb->state.drop.rect);
    }
    if (l.new_tab_width > 0) {
        int64_t nx = tb_round_d(base_x);
        if (tb->state.external_drag) {
            nx += (int64_t)tb_round_d((double)l.share) + l.gap;
        }
        int64_t max_x = (int64_t)size.x - l.pad.right - l.new_tab_width;
        if (nx > max_x) nx = max_x;
        if (nx >= l.pad.left) {
            int32_t new_y = wui_tk_sat_i32(
                (int64_t)l.pad.top + ((int64_t)l.height - l.pad.top - l.pad.bottom - l.new_tab_height) / 2);
            r = wui_tk_rect2i_make(wui_tk_sat_i32(nx), new_y, l.new_tab_width, l.new_tab_height);
            wui_tk_debug_part(out, "tab-new", -1, wui_tk_rect2i_translate(r, o));
        }
    }
    if (tb_drag_rect(tb, &l, n, size, &r)) {
        wui_tk_debug_part(out, "tab-drag", -1, wui_tk_rect2i_translate(r, o));
    }
}

static void free_labels(wui_tk_tabbar *tb) {
    for (int32_t i = 0; i < tb->state.labels_cap; i++) {
        free((char *)tb->state.labels[i].text);
    }
    free(tb->state.labels);
    tb->state.labels = NULL;
    tb->state.labels_cap = 0;
}

static void tb_destroy(wui_tk_widget *widget) {
    wui_tk_tabbar *tb = tb_of(widget);
    tb_a11y_cache_invalidate(tb);
    free_labels(tb);
    free(tb->state.tabs);
    tb->state.tabs = NULL;
    tb->state.n_tabs = 0;
    tb->state.tab_cap = tb->state.capacity = 0;
}

static bool tabbar_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    const wui_tk_tabbar *tb = tb_of(widget);
    if (tb->state.n_tabs < 1 || wui_tk_rect2i_is_empty(widget->bounds)) {
        return false;
    }
    out->role = WUI_TK_ACCESSIBILITY_ROLE_TAB_LIST;
    return true;
}

static size_t tabbar_accessibility_child_count(const wui_tk_widget *widget) {
    const wui_tk_tabbar *tb = tb_of(widget);
    if (tb->state.n_tabs < 1 || wui_tk_rect2i_is_empty(widget->bounds)) {
        return 0u;
    }
    return (size_t)tb->state.n_tabs + 1u;
}

static bool tabbar_accessibility_child(
    const wui_tk_widget *widget,
    size_t index,
    wui_tk_accessibility_node_spec *out) {
    const wui_tk_tabbar *tb = tb_of(widget);
    int32_t n = tb->state.n_tabs;
    wui_tk_vec2i size = tb->state.size;
    if (n < 1 || size.x <= 0) {
        return false;
    }
    /* Reuse layout and incremental x cursor across the sequential 0..n walk performed by
     * accessibility tree publication so it runs in O(N) instead of O(N^2). */
    bool cache_ok = g_tb_a11y_cache.valid &&
                    g_tb_a11y_cache.tb == tb &&
                    g_tb_a11y_cache.style_gen == widget->impl.style_generation &&
                    wui_tk_vec2i_eq(g_tb_a11y_cache.size, size) &&
                    g_tb_a11y_cache.n_tabs == n &&
                    index > 0u &&
                    (size_t)g_tb_a11y_cache.next_index == index;
    if (!cache_ok) {
        g_tb_a11y_cache.tb = tb;
        g_tb_a11y_cache.style_gen = widget->impl.style_generation;
        g_tb_a11y_cache.size = size;
        g_tb_a11y_cache.n_tabs = n;
        g_tb_a11y_cache.layout = tb_layout_for(tb, n, size);
        g_tb_a11y_cache.base_x = (double)g_tb_a11y_cache.layout.pad.left;
        g_tb_a11y_cache.next_index = 0;
        g_tb_a11y_cache.valid = true;
        int32_t upto = index < (size_t)n ? (int32_t)index : n;
        for (int32_t i = 0; i < upto; i++) {
            double open = (double)tb_open_progress(tb, i);
            g_tb_a11y_cache.base_x +=
                ((double)g_tb_a11y_cache.layout.share + (double)g_tb_a11y_cache.layout.gap) * open;
        }
        g_tb_a11y_cache.next_index = upto;
    }
    const tb_layout *l = &g_tb_a11y_cache.layout;
    if (l->height <= 0) {
        return false;
    }
    if (index < (size_t)n) {
        int32_t tab_index = (int32_t)index;
        double open = (double)tb_open_progress(tb, tab_index);
        double tw_f = (double)l->share * open;
        int32_t tw = tb_round_d(tw_f);
        if (tw < 0) tw = 0;
        int64_t tx = (int64_t)tb_round_d(g_tb_a11y_cache.base_x) +
                     tb_round_d((double)tb_tab_offset(tb, tab_index));
        g_tb_a11y_cache.base_x += tw_f + (double)l->gap * open;
        g_tb_a11y_cache.next_index = tab_index + 1;

        if (!tb->state.tabs || tab_index >= tb->state.tab_cap ||
            !tb->state.labels || tab_index >= tb->state.labels_cap ||
            tx >= size.x) {
            return false;
        }
        int64_t w = tw;
        int64_t max_right = (int64_t)size.x - l->pad.right;
        if (tx + w > max_right) {
            w = max_right - tx;
        }
        if (w <= 0) {
            return false;
        }
        int32_t tab_y = wui_tk_sat_i32(
            (int64_t)l->pad.top + ((int64_t)l->height - l->pad.top - l->pad.bottom - l->tab_height) / 2);
        wui_tk_rect2i local = wui_tk_rect2i_make(
            wui_tk_sat_i32(tx), tab_y, wui_tk_sat_i32(w), l->tab_height);
        wui_tk_rect2i bounds = wui_tk_widget_rect_to_surface(widget, local);
        if (wui_tk_rect2i_is_empty(bounds)) {
            return false;
        }
        out->id = tb->state.tabs[tab_index].accessibility_id;
        out->role = WUI_TK_ACCESSIBILITY_ROLE_TAB;
        out->name = tb->state.labels[tab_index].text;
        out->bounds = bounds;
        if (tb->state.labels[tab_index].active) {
            out->states |= WUI_TK_ACCESSIBILITY_STATE_SELECTED;
        }
        if (wui_tk_widget_has_focus(widget) && tb->state.keyboard_index == tab_index) {
            out->states |= WUI_TK_ACCESSIBILITY_STATE_FOCUSED;
        }
        out->actions |= WUI_TK_ACCESSIBILITY_ACTION_INVOKE;
        if (wui_tk_widget_is_focusable(widget)) {
            out->states |= WUI_TK_ACCESSIBILITY_STATE_FOCUSABLE;
            out->actions |= WUI_TK_ACCESSIBILITY_ACTION_FOCUS;
        }
        return out->id != 0u;
    }
    if (index != (size_t)n || tb->state.new_accessibility_id == 0u || l->new_tab_width <= 0) {
        return false;
    }
    int64_t nx = tb_round_d(g_tb_a11y_cache.base_x);
    if (tb->state.external_drag) {
        nx += (int64_t)tb_round_d((double)l->share) + l->gap;
    }
    int64_t max_x = (int64_t)size.x - l->pad.right - l->new_tab_width;
    if (nx > max_x) nx = max_x;
    if (nx < l->pad.left) {
        return false;
    }
    int32_t new_y = wui_tk_sat_i32(
        (int64_t)l->pad.top + ((int64_t)l->height - l->pad.top - l->pad.bottom - l->new_tab_height) / 2);
    wui_tk_rect2i bounds = wui_tk_widget_rect_to_surface(
        widget, wui_tk_rect2i_make(wui_tk_sat_i32(nx), new_y, l->new_tab_width, l->new_tab_height));
    if (wui_tk_rect2i_is_empty(bounds)) {
        return false;
    }
    out->id = tb->state.new_accessibility_id;
    out->role = WUI_TK_ACCESSIBILITY_ROLE_BUTTON;
    out->name = "New tab";
    out->bounds = bounds;
    if (wui_tk_widget_has_focus(widget) && tb->state.keyboard_index == n) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_FOCUSED;
    }
    out->actions |= WUI_TK_ACCESSIBILITY_ACTION_INVOKE;
    if (wui_tk_widget_is_focusable(widget)) {
        out->states |= WUI_TK_ACCESSIBILITY_STATE_FOCUSABLE;
        out->actions |= WUI_TK_ACCESSIBILITY_ACTION_FOCUS;
    }
    return true;
}

static bool tabbar_accessibility_action(
    wui_tk_widget *widget,
    uint64_t node_id,
    const wui_tk_accessibility_action_request *request) {
    wui_tk_tabbar *tb = tb_of(widget);
    if (node_id == tb->state.new_accessibility_id) {
        if (request->action == WUI_TK_ACCESSIBILITY_ACTION_FOCUS &&
            wui_tk_widget_is_focusable(widget)) {
            wui_tk_widget_focus(widget);
            focus_item(tb, tb->state.n_tabs, false, 0u);
            return true;
        }
        if (request->action == WUI_TK_ACCESSIBILITY_ACTION_INVOKE) {
            if (wui_tk_widget_is_focusable(widget)) {
                wui_tk_widget_focus(widget);
            }
            focus_item(tb, tb->state.n_tabs, true, 0u);
            return true;
        }
        return false;
    }
    int32_t n = tb->state.n_tabs < tb->state.tab_cap ? tb->state.n_tabs : tb->state.tab_cap;
    for (int32_t i = 0; i < n; i++) {
        if (tb->state.tabs[i].accessibility_id != node_id) {
            continue;
        }
        if (request->action == WUI_TK_ACCESSIBILITY_ACTION_FOCUS &&
            wui_tk_widget_is_focusable(widget)) {
            wui_tk_widget_focus(widget);
            focus_item(tb, i, false, 0u);
            return true;
        }
        if (request->action == WUI_TK_ACCESSIBILITY_ACTION_INVOKE) {
            if (wui_tk_widget_is_focusable(widget)) {
                wui_tk_widget_focus(widget);
            }
            focus_item(tb, i, true, 0u);
            return true;
        }
        return false;
    }
    return false;
}

static const wui_tk_widget_ops TABBAR_OPS = {
    .name = "tabbar",
    .measure_px = tb_measure,
    .layout_px = tb_do_layout,
    .event_px = tb_event,
    .hit_test_px = tb_hit_test,
    .cursor_px = tb_cursor,
    .tick = tb_tick,
    .paint_px = tb_paint,
    .debug_parts = tb_debug_parts,
    .destroy = tb_destroy,
    .accessibility = tabbar_accessibility,
    .accessibility_child_count = tabbar_accessibility_child_count,
    .accessibility_child = tabbar_accessibility_child,
    .accessibility_action = tabbar_accessibility_action
};

void wui_tk_tabbar_init(wui_tk_tabbar *tb) {
    if (!tb) {
        return;
    }
    *tb = (wui_tk_tabbar){
        .state.hover_tab = -1,
        .state.hover_close = -1,
        .state.drag_tab = -1,
        .state.drag_target_slot = -1,
        .state.drag_slot = -1,
        .state.pressed_tab = -1,
        .state.pressed_close = -1,
        .state.external_slot = -1
    };
    wui_tk_widget_init(&tb->widget, &TABBAR_OPS, NULL);
    tb->state.new_accessibility_id = wui_tk_widget_accessibility_id_allocate();
    wui_tk_widget_set_builtin_identity(&tb->widget, NULL, "tab-bar");
}

wui_tk_widget *wui_tk_tabbar_widget(wui_tk_tabbar *tb) {
    return tb ? &tb->widget : NULL;
}

wui_tk_tabbar *wui_tk_tabbar_new(wui_tk_widget *parent) {
    wui_tk_tabbar *widget = malloc(sizeof(*widget));
    if (!widget) {
        return NULL;
    }
    wui_tk_tabbar_init(widget);
    return wui_tk_widget_finish_new(&widget->widget, parent, true) ? widget : NULL;
}

void wui_tk_tabbar_set_empty_title(wui_tk_tabbar *tb, const char *text) {
    if (tb) {
        tb->state.empty_title = text;
    }
}

void wui_tk_tabbar_set_shortcut_prefix(wui_tk_tabbar *tb, const char *text) {
    if (tb) {
        tb->state.shortcut_prefix = text;
    }
}

static bool same_labels(
    const wui_tk_tabbar *tb,
    const wui_tk_tab_label *tabs,
    int32_t n) {
    if (tb->state.n_tabs != n) {
        return false;
    }
    for (int32_t i = 0; i < n; i++) {
        const char *have = tb->state.labels[i].text ? tb->state.labels[i].text : "";
        const char *want = "";
        bool want_active = false;
        if (tabs) {
            want = tabs[i].text ? tabs[i].text : "";
            want_active = tabs[i].active;
        }
        if (tb->state.labels[i].active != want_active || strcmp(have, want) != 0) {
            return false;
        }
    }
    return true;
}

static bool reserve_labels(wui_tk_tabbar *tb, int32_t n) {
    size_t have = tb->state.labels ? (size_t)tb->state.labels_cap : 0u;
    if ((size_t)n <= have) {
        return true;
    }
    size_t want = (size_t)n < 8u ? 8u : (size_t)n;
    wui_tk_tab_label *labels = (wui_tk_tab_label *)calloc(want, sizeof(*labels));
    if (!labels) {
        return false;
    }
    if (have > 0u) {
        memcpy(labels, tb->state.labels, have * sizeof(*labels));
    }
    free(tb->state.labels);
    tb->state.labels = labels;
    tb->state.labels_cap = (int32_t)want;
    return true;
}

void wui_tk_tabbar_set_tabs(
    wui_tk_tabbar *tb,
    const wui_tk_tab_label *tabs,
    int32_t n_tabs) {
    if (!tb || tb->widget.impl.destroyed) {
        return;
    }
    tb_a11y_cache_invalidate(tb);
    int32_t n = n_tabs > 0 ? n_tabs : 0;
    wui_tk_widget_set_focusable(&tb->widget, n >= 2);
    if (same_labels(tb, tabs, n)) {
        return;
    }
    if (!reserve_labels(tb, n) || !tb_ensure_tabs(tb, n)) {
        return;
    }
    if (tb->state.pressed_close >= 0) {
        clear_auxiliary_press(tb);
    }
    wui_tk_tab_label *labels = tb->state.labels;
    for (int32_t i = 0; i < n && labels; i++) {
        const char *text = "";
        bool active = false;
        if (tabs) {
            text = tabs[i].text ? tabs[i].text : "";
            active = tabs[i].active;
        }
        wui_tk_tab_label *l = &labels[i];
        if (!l->text || strcmp(l->text, text) != 0) {
            char *copy = tb_strdup(text);
            if (!copy && !l->text) {
                l->text = (const char *)calloc(1u, 1u);
            }
            if (copy) {
                free((char *)l->text);
                l->text = copy;
            }
        }
        l->active = active;
    }
    int32_t prev_n = tb->state.n_tabs;
    bool count_changed = (prev_n != n);
    tb->state.n_tabs = n;
    if (count_changed && tb->state.pressed_new) {
        tb->state.pressed_new = false;
    }
    if (tb->state.pressed_tab >= n ||
        (tb->state.pressed_tab >= 0 && tb->state.pressed_tab < tb->state.tab_cap &&
         tb->state.tabs[tb->state.pressed_tab].closing)) {
        tb->state.pressed_tab = -1;
    }
    if (tb->state.drag_state != WUI_TK_TAB_DRAG_NONE &&
        (tb->state.drag_tab < 0 || tb->state.drag_tab >= n ||
         (tb->state.drag_tab < tb->state.tab_cap && tb->state.tabs[tb->state.drag_tab].closing))) {
        drag_cancel(tb);
        wui_tk_widget_release_pointer(&tb->widget);
    }
    if (n < prev_n) {
        clear_hover(tb, 0u);
    }
    if (n > 0) {
        if (wui_tk_widget_has_focus(&tb->widget)) {
            tb->state.keyboard_index = active_tab(tb);
        } else if (tb->state.keyboard_index >= n) {
            tb->state.keyboard_index = n - 1;
        }
    } else {
        tb->state.keyboard_index = 0;
    }
    wui_tk_widget_invalidate_flags(
        &tb->widget,
        count_changed ? WUI_TK_WIDGET_INVALIDATE_MEASURE : WUI_TK_WIDGET_INVALIDATE_PAINT);
}

void wui_tk_tabbar_set_bg_color(wui_tk_tabbar *tb, wui_tk_color bg) {
    if (!tb || wui_tk_color_eq(tb->state.bg_color, bg)) {
        return;
    }
    tb->state.bg_color = bg;
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

bool wui_tk_tabbar_insert_tab(wui_tk_tabbar *tb, int32_t slot) {
    if (!tb || tb->widget.impl.destroyed || slot < 0 || slot > tb->state.tab_cap ||
        tb->state.tab_cap >= INT32_MAX || !tb_ensure_capacity(tb, tb->state.tab_cap + 1)) {
        return false;
    }
    tb_a11y_cache_invalidate(tb);
    memmove(&tb->state.tabs[slot + 1], &tb->state.tabs[slot],
            (size_t)(tb->state.tab_cap - slot) * sizeof(*tb->state.tabs));
    tb->state.tabs[slot] = (wui_tk_tab_state){
        .accessibility_id = wui_tk_widget_accessibility_id_allocate(),
        .open = { .value = 1.0f, .to = 1.0f }
    };
    tb->state.tab_cap++;
    if (slot <= tb->state.keyboard_index) {
        tb->state.keyboard_index++;
    }
    tb->state.pressed_tab = -1;
    clear_hover(tb, 0u);
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return true;
}

bool wui_tk_tabbar_remove_tab(wui_tk_tabbar *tb, int32_t index) {
    if (!tb || index < 0 || index >= tb->state.tab_cap) {
        return false;
    }
    if (tb->state.drag_state != WUI_TK_TAB_DRAG_NONE) {
        drag_cancel(tb);
        wui_tk_widget_release_pointer(&tb->widget);
    }
    tb->state.pressed_tab = -1;
    tb->state.pressed_close = -1;
    memmove(&tb->state.tabs[index], &tb->state.tabs[index + 1],
            (size_t)(tb->state.tab_cap - index - 1) * sizeof(*tb->state.tabs));
    tb->state.tab_cap--;
    tb->state.tabs[tb->state.tab_cap] = (wui_tk_tab_state){0};
    if (tb->state.n_tabs > tb->state.tab_cap) {
        tb->state.n_tabs = tb->state.tab_cap;
    }
    if (tb->state.keyboard_index > index) {
        tb->state.keyboard_index--;
    } else if (tb->state.keyboard_index == index &&
               tb->state.keyboard_index >= tb->state.tab_cap) {
        tb->state.keyboard_index = tb->state.tab_cap > 0 ? tb->state.tab_cap - 1 : 0;
    }
    clear_hover(tb, 0u);
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return true;
}

void wui_tk_tabbar_move_tab(wui_tk_tabbar *tb, int32_t from, int32_t to) {
    if (!tb || from == to || from < 0 || to < 0 ||
        from >= tb->state.tab_cap || to >= tb->state.tab_cap) {
        return;
    }
    wui_tk_tab_state st = tb->state.tabs[from];
    if (from < to) {
        memmove(&tb->state.tabs[from], &tb->state.tabs[from + 1],
                (size_t)(to - from) * sizeof(*tb->state.tabs));
    } else {
        memmove(&tb->state.tabs[to + 1], &tb->state.tabs[to],
                (size_t)(from - to) * sizeof(*tb->state.tabs));
    }
    tb->state.tabs[to] = st;
    if (tb->state.keyboard_index == from) {
        tb->state.keyboard_index = to;
    } else if (from < to && tb->state.keyboard_index > from && tb->state.keyboard_index <= to) {
        tb->state.keyboard_index--;
    } else if (from > to && tb->state.keyboard_index >= to && tb->state.keyboard_index < from) {
        tb->state.keyboard_index++;
    }
    tb->state.pressed_tab = -1;
    clear_hover(tb, 0u);
    wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

int32_t wui_tk_tabbar_height(const wui_tk_tabbar *tb) {
    return tb ? tb_bar_height(tb, tb_css_height(tb), tb->state.n_tabs) : 0;
}

int32_t wui_tk_tabbar_steady_height(const wui_tk_tabbar *tb) {
    return tb ? tb_steady_height(tb, tb->state.n_tabs) : 0;
}

int32_t wui_tk_tabbar_bar_height(const wui_tk_tabbar *tb) {
    return tb ? tb_css_height(tb) : 0;
}

static bool to_surface(const wui_tk_tabbar *tb, bool ok, wui_tk_rect2i *out) {
    if (ok) {
        *out = wui_tk_widget_rect_to_surface(&tb->widget, *out);
    }
    return ok;
}

bool wui_tk_tabbar_tab_rect(
    const wui_tk_tabbar *tb,
    int32_t index,
    wui_tk_rect2i *out) {
    if (!tb) {
        return false;
    }
    return to_surface(tb, tb_tab_rect_at(tb, tb->state.n_tabs, tb->state.size, index, out), out);
}

bool wui_tk_tabbar_close_rect(
    const wui_tk_tabbar *tb,
    int32_t index,
    wui_tk_rect2i *out) {
    if (!tb) {
        return false;
    }
    return to_surface(tb, tb_close_rect_at(tb, tb->state.n_tabs, tb->state.size, index, out), out);
}

bool wui_tk_tabbar_new_tab_rect(const wui_tk_tabbar *tb, wui_tk_rect2i *out) {
    if (!tb) {
        return false;
    }
    return to_surface(tb, tb_new_tab_rect_at(tb, tb->state.n_tabs, tb->state.size, out), out);
}

void wui_tk_tabbar_set_external_drag(
    wui_tk_tabbar *tb,
    bool active,
    wui_tk_vec2i pos) {
    if (!tb) {
        return;
    }
    bool was_drag = tb->state.external_drag;
    int32_t was_slot = tb->state.external_slot;
    external_drag_at(
        tb, active, wui_tk_widget_to_local(&tb->widget, pos),
        tb->state.n_tabs, tb->state.size);
    if (tb->state.external_drag != was_drag) {
        wui_tk_widget_invalidate(&tb->widget);
    } else if (tb->state.external_slot != was_slot) {
        wui_tk_widget_invalidate_flags(&tb->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
}

int32_t wui_tk_tabbar_external_slot(const wui_tk_tabbar *tb) {
    return (tb && tb->state.external_drag) ? tb->state.external_slot : -1;
}

const wui_tk_drop_indicator *wui_tk_tabbar_drop_indicator(const wui_tk_tabbar *tb) {
    return (tb && wui_tk_drop_indicator_active(&tb->state.drop))
        ? &tb->state.drop : NULL;
}

int32_t wui_tk_tabbar_drop_slot(const wui_tk_tabbar *tb) {
    return tb ? tb->state.drag_slot : -1;
}

int32_t wui_tk_tabbar_hovered_tab(const wui_tk_tabbar *tb) {
    if (!tb || tb->state.hover_tab < 0 || tb->state.hover_tab >= tb->state.n_tabs ||
        tb->state.hover_tab >= tb->state.tab_cap ||
        tb->state.tabs[tb->state.hover_tab].closing) {
        return -1;
    }
    return tb->state.hover_tab;
}
