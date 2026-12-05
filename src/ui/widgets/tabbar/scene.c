/* Tabbar scene graph builder and drag-preview scene generator. */

#include "ui/widgets/tabbar/internal.h"

#include "wui_tk/anim.h"
#include "wui_tk/color.h"
#include "wui_tk/unicode.h"

#include <math.h>
#include <string.h>

#define TB_BADGE_TABS 8
#define TB_CLOSE_MARK "\xc3\x97"
#define TB_NEW_MARK   "+"

#define TB_PART_TAB(i)    ((uint64_t)(unsigned)(i))
#define TB_PART_NEW       (1ULL << 32)
#define TB_PART_DRAG      (2ULL << 32)
#define TB_PART_DROP      (3ULL << 32)
#define TB_PART_DROP_MARK (4ULL << 32)

static const char *tb_tab_text(const wui_tk_tabbar *tb, const char *text) {
    if (text && text[0]) {
        return text;
    }
    return tb->state.empty_title ? tb->state.empty_title : "";
}

static bool tb_title(
    wui_tk_scene *scene,
    wui_tk_vec2i at,
    int32_t advance,
    int32_t text_h,
    wui_tk_color color,
    bool bold,
    const char *label,
    int32_t cap) {
    if (cap <= 0 || advance <= 0) {
        return true;
    }
    size_t total = strlen(label);
    wui_tk_str label_s = wui_tk_str_from(label, total);
    int32_t cells = 0;
    size_t len = wui_tk_utf8_fit_cells_ex(label_s, cap, &cells);
    bool cut = len < total;
    if (cut) {
        if (cap > 1) {
            len = wui_tk_utf8_fit_cells_ex(label_s, cap - 1, &cells);
        } else {
            len = 0u;
            cells = 0;
        }
    }
    wui_tk_grid_text_style style = {
        .advance = advance,
        .cell_h = text_h,
        .flags = (uint16_t)(bold ? WUI_TK_GRID_TEXT_BOLD : WUI_TK_GRID_TEXT_PLAIN)
    };
    if (len > 0u &&
        wui_tk_scene_add_grid_text_px(
            scene, wui_tk_rect2i_make(at.x, at.y, cells * advance, text_h),
            style, color, wui_tk_str_from(label, len)) != WUI_TK_OK) {
        return false;
    }
    if (!cut) {
        return true;
    }
    return wui_tk_scene_add_grid_text_px(
        scene,
        wui_tk_rect2i_make(at.x + cells * advance, at.y, advance, text_h),
        style, color, wui_tk_str_from("\xE2\x80\xA6", 3u)) == WUI_TK_OK;
}

static float tb_open_fade(float open) {
    if (open <= 0.0f) return 0.0f;
    if (open >= 0.6f) return 1.0f;
    return open / 0.6f;
}

static wui_tk_color tb_text_color(const wui_tk_tabbar *tb, const wui_tk_css_style *part) {
    if ((part->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u) {
        return part->text_color;
    }
    return (tb->widget.style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? tb->widget.style.text_color
        : (wui_tk_color){0};
}

/* Returns true when a state style sets a background that differs from the
   background without that state. The cascade orders rules by source position
   and class count, not by pseudo-classes, so a later .tab rule that sets a
   background also wins every state lookup; that background must not paint
   over the selected tab on hover or press. */
static bool sets_state_bg(const wui_tk_css_style *state, const wui_tk_css_style *base) {
    if ((state->has_flags & WUI_TK_CSS_HAS_BG_COLOR) == 0u) {
        return false;
    }
    return (base->has_flags & WUI_TK_CSS_HAS_BG_COLOR) == 0u ||
           wui_tk_color_to_argb32(state->bg_color) != wui_tk_color_to_argb32(base->bg_color);
}

bool wui_tk_tabbar_build_drag_scene(
    wui_tk_tabbar *tb,
    int32_t index,
    const wui_tk_image_ref *preview_image,
    wui_tk_scene *scene,
    wui_tk_vec2i *image_size,
    wui_tk_vec2i *hotspot) {
    if (!tb || !scene || !image_size || !hotspot ||
        index < 0 || index >= tb->state.n_tabs || tb->state.size.x <= 0) {
        return false;
    }
    const wui_tk_tab_label *tabs = tb->state.labels;
    const tb_parts *p = tb_part();
    const wui_tk_css_scale_ctx *ctx = tb_ctx(tb);
    wui_tk_grid_text_style text = wui_tk_widget_text_style(ctx);
    tb_base_styles base;
    wui_tk_css_style base_fb[7];
    tb_layout l = tb_layout_for_styles(tb, tb->state.n_tabs, tb->state.size, &base, base_fb);
    if (l.height <= 0) {
        return false;
    }
    int32_t span_x = 0, span_w = 0;
    if (!tb_tab_span(tb, &l, tb->state.n_tabs, tb->state.size.x, index, &span_x, &span_w)) {
        return false;
    }
    int32_t tab_y = l.pad.top + (l.height - l.pad.top - l.pad.bottom - l.tab_height) / 2;
    wui_tk_rect2i tab_rect = wui_tk_rect2i_make(span_x, tab_y, span_w, l.tab_height);
    if (wui_tk_scene_reset(scene, wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f)) != WUI_TK_OK) {
        return false;
    }

    wui_tk_css_style active_fb;
    const wui_tk_css_style *active =
        tb_style_ptr(tb, p->tab_active, WUI_TK_CSS_PSEUDO_NONE, &active_fb);
    const wui_tk_css_style *close = base.close;
    const wui_tk_css_style *card = base.card;

    bool has_preview = preview_image && preview_image->pixels &&
                       preview_image->size.x > 0 && preview_image->size.y > 0;
    wui_tk_insets2i card_pad = wui_tk_css_ctx_insets(ctx, card->padding, 0);
    int32_t pad = card_pad.left;
    int32_t gap = wui_tk_css_ctx_inset(ctx, card->gap, 0);
    int32_t card_w = has_preview ? preview_image->size.x + pad * 2 : 0;
    int32_t card_h = has_preview ? preview_image->size.y + pad * 2 : 0;

    int32_t total_w = tab_rect.width;
    if (has_preview && card_w > total_w) {
        total_w = card_w;
    }
    int32_t total_h = tab_rect.height;
    if (has_preview) {
        total_h += gap + card_h;
    }

    int32_t radius = l.radius;
    bool has_card_shadow = (card->has_flags & WUI_TK_CSS_HAS_SHADOW) != 0u;
    wui_tk_vec2i shadow_at = has_card_shadow
        ? wui_tk_vec2i_make(
              wui_tk_css_resolve_int(card->shadow_x, 0.0f, 0.0f, ctx, false),
              wui_tk_css_resolve_int(card->shadow_y, 0.0f, 0.0f, ctx, false))
        : wui_tk_vec2i_make(0, 0);
    int32_t blur = has_card_shadow
        ? wui_tk_css_resolve_int(card->shadow_blur, 0.0f, 0.0f, ctx, true) : 0;
    wui_tk_color shadow_color = has_card_shadow ? card->shadow_color : (wui_tk_color){0};
    wui_tk_rect2i r = wui_tk_rect2i_make(0, 0, tab_rect.width, tab_rect.height);
    if (wui_tk_scene_add_shadow_px(
            scene,
            wui_tk_rect2i_make(shadow_at.x, shadow_at.y, r.width, r.height),
            radius + 2, blur, shadow_color) != WUI_TK_OK ||
        wui_tk_scene_add_rounded_rect_px(
            scene, r, radius,
            (active->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
                ? active->bg_color : (wui_tk_color){0}) != WUI_TK_OK) {
        goto fail;
    }

    int32_t advance = text.advance;
    int32_t text_h = text.cell_h;
    wui_tk_rect2i close_box = tb_close_box(r, l.close_w, l.close_h, l.close_pad);
    int32_t text_x = l.tab_pad;
    int32_t avail = close_box.x - l.close_gap - text_x;
    int32_t cap = (advance > 0 && avail > 0) ? (avail / advance) : 0;
    const char *label = tb_tab_text(tb, tabs[index].text);
    if (!tb_title(scene, wui_tk_vec2i_make(text_x, (r.height - text_h) / 2),
                  advance, text_h, tb_text_color(tb, active), true, label, cap)) {
        goto fail;
    }

    wui_tk_grid_text_style mark_style = {
        .advance = advance,
        .cell_h = text_h,
        .flags = WUI_TK_GRID_TEXT_PLAIN
    };
    wui_tk_rect2i mark = wui_tk_rect2i_make(
        close_box.x + (close_box.width - advance) / 2,
        close_box.y + (close_box.height - text_h) / 2,
        advance,
        text_h);
    if (wui_tk_scene_add_grid_text_px(
            scene, mark, mark_style, tb_text_color(tb, close),
            wui_tk_str_from(TB_CLOSE_MARK, sizeof(TB_CLOSE_MARK) - 1u)) != WUI_TK_OK) {
        goto fail;
    }

    if (has_preview) {
        wui_tk_rect2i card_box = wui_tk_rect2i_make(0, tab_rect.height + gap, card_w, card_h);
        if (wui_tk_scene_add_shadow_px(
                scene,
                wui_tk_rect2i_make(
                    card_box.x + shadow_at.x, card_box.y + shadow_at.y,
                    card_box.width, card_box.height),
                l.preview_radius, blur, shadow_color) != WUI_TK_OK ||
            wui_tk_scene_add_rounded_rect_px(
                scene, card_box, l.preview_radius,
                (card->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
                    ? card->bg_color : (wui_tk_color){0}) != WUI_TK_OK) {
            goto fail;
        }
        wui_tk_vec2i img_pos = wui_tk_vec2i_make(card_box.x + pad, card_box.y + pad);
        if (wui_tk_scene_add_cpu_image_px(scene, img_pos, preview_image) != WUI_TK_OK) {
            goto fail;
        }
    }

    *image_size = wui_tk_vec2i_make(total_w, total_h);
    hotspot->x = tb->state.drag_grab_x;
    hotspot->y = tb->state.drag_origin.y - tab_rect.y;
    if (hotspot->x < 0) hotspot->x = 0;
    if (hotspot->x >= total_w) hotspot->x = total_w - 1;
    if (hotspot->y < 0) hotspot->y = 0;
    if (hotspot->y >= total_h) hotspot->y = total_h - 1;
    return true;

fail:
    wui_tk_scene_destroy(scene);
    return false;
}

bool tb_scene_emit(
    wui_tk_tabbar *tb,
    const wui_tk_tab_label *tabs,
    int32_t n_tabs,
    wui_tk_vec2i size,
    wui_tk_scene *scene,
    uint64_t now_ms) {
    if (!scene || !tabs || n_tabs < 1 || size.x <= 0) {
        return false;
    }
    if (tb && !tb_ensure_tabs(tb, n_tabs)) {
        return false;
    }
    tb_base_styles base;
    wui_tk_css_style base_fb[7];
    tb_layout l = tb_layout_for_styles(tb, n_tabs, size, &base, base_fb);
    if (l.height <= 0) {
        return false;
    }
    const tb_parts *p = tb_part();
    const wui_tk_css_scale_ctx *ctx = tb_ctx(tb);
    wui_tk_grid_text_style text = wui_tk_widget_text_style(ctx);
    const wui_tk_css_style *bar = base.bar;
    const wui_tk_css_style *idle = base.idle;
    const wui_tk_css_style *close = base.close;
    const wui_tk_css_style *fresh = base.fresh;
    const wui_tk_css_style *card = base.card;
    const wui_tk_css_style *focus = base.focus;
    const wui_tk_css_style *drop = base.drop;
    wui_tk_css_style active_fb;
    const wui_tk_css_style *active =
        tb_style_ptr(tb, p->tab_active, WUI_TK_CSS_PSEUDO_NONE, &active_fb);

    /* Inactive/state-specific styles are fetched lazily only when a tab or button uses them. */
    wui_tk_css_style hover_fb, active_hover_fb, pressed_fb;
    wui_tk_css_style close_h_fb, close_a_fb, fresh_h_fb, fresh_a_fb, sep_fb;
    const wui_tk_css_style *hover = NULL;
    const wui_tk_css_style *active_hover = NULL;
    const wui_tk_css_style *pressed = NULL;
    const wui_tk_css_style *close_h = NULL;
    const wui_tk_css_style *close_a = NULL;
    const wui_tk_css_style *fresh_h = NULL;
    const wui_tk_css_style *fresh_a = NULL;
    const wui_tk_css_style *sep = NULL;

    wui_tk_color bar_color = (bar->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
        ? bar->bg_color : tb->state.bg_color;
    float bar_op = wui_tk_css_effective_opacity(bar);
    wui_tk_color bar_bg = bar_op < 1.0f ? wui_tk_color_opacity(bar_color, bar_op) : bar_color;
    if (wui_tk_scene_add_rect_px(
            scene, wui_tk_rect2i_make(0, 0, size.x, l.height), bar_bg) != WUI_TK_OK) {
        return false;
    }

    wui_tk_color text_color = tb_text_color(tb, idle);
    wui_tk_color active_text = tb_text_color(tb, active);
    wui_tk_color close_text = tb_text_color(tb, close);
    wui_tk_color bg_idle = (idle->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
        ? idle->bg_color : (wui_tk_color){0};
    wui_tk_color tab_active_bg = (active->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
        ? active->bg_color : (wui_tk_color){0};
    wui_tk_color sep_color = {0};

    bool bar_clip = (tb->state.reveal.start_ms != 0u && tb->state.reveal.value < 1.0f);
    if (bar_clip &&
        wui_tk_scene_push_clip_px(
            scene, wui_tk_rect2i_make(0, 0, size.x, l.height)) != WUI_TK_OK) {
        return false;
    }

    int32_t advance = text.advance;
    int32_t text_h = text.cell_h;
    bool dragging = (tb->state.drag_state == WUI_TK_TAB_DRAG_REORDER ||
                     tb->state.drag_state == WUI_TK_TAB_DRAG_DETACH);
    int32_t drag_idx = dragging ? tb->state.drag_tab : -1;

    float base_x = (float)l.pad.left;
    int32_t tab_y = l.pad.top + (l.height - l.pad.top - l.pad.bottom - l.tab_height) / 2;
    bool clipped_right = false;

    wui_tk_rect2i drop_r = {0};
    if (tb_drop_rect(tb, &l, size, &drop_r)) {
        if (wui_tk_scene_begin_part(scene, TB_PART_DROP) != WUI_TK_OK) {
            return false;
        }
        bool has_drop_shadow = (drop->has_flags & WUI_TK_CSS_HAS_SHADOW) != 0u;
        wui_tk_vec2i drop_shadow_at = has_drop_shadow
            ? wui_tk_vec2i_make(
                  wui_tk_css_resolve_int(drop->shadow_x, 0.0f, 0.0f, ctx, false),
                  wui_tk_css_resolve_int(drop->shadow_y, 0.0f, 0.0f, ctx, false))
            : wui_tk_vec2i_make(0, 0);
        int32_t drop_blur = has_drop_shadow
            ? wui_tk_css_resolve_int(drop->shadow_blur, 0.0f, 0.0f, ctx, true) : 0;
        wui_tk_rect2i shadow = wui_tk_rect2i_translate(drop_r, drop_shadow_at);
        if (has_drop_shadow && drop->shadow_color.a > 0u &&
            wui_tk_scene_add_shadow_px(
                scene, shadow, l.radius, drop_blur, drop->shadow_color) != WUI_TK_OK) {
            return false;
        }
        wui_tk_color drop_bg = wui_tk_color_opacity(
            (drop->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u ? drop->bg_color : tab_active_bg,
            wui_tk_css_effective_opacity(drop));
        if (wui_tk_scene_add_rounded_rect_px(scene, drop_r, l.radius, drop_bg) != WUI_TK_OK) {
            return false;
        }
        if (wui_tk_scene_end_scope(scene) != WUI_TK_OK) {
            return false;
        }
    }

    const char *prefix = tb->state.shortcut_prefix ? tb->state.shortcut_prefix : "";
    size_t prefix_len = prefix[0] ? strlen(prefix) : 0u;
    int32_t prefix_cells = (prefix_len > 0u && prefix_len + 1u < 16u)
        ? wui_tk_utf8_run_cells(wui_tk_str_from(prefix, prefix_len)) : 0;
    bool focus_visible = wui_tk_widget_focus_visible(&tb->widget);
    float close_opacity = (close->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
        ? wui_tk_css_effective_opacity(close) : 0.0f;

#define TB_TAB_HOT(idx) \
    (tabs[idx].active || (idx) == drag_idx || \
     (tb->state.hover_tab == (idx) || tb->state.hover_close == (idx) || \
      tb->state.pressed_tab == (idx)))

    float prev_fade = 1.0f;
    for (int32_t i = 0; i < n_tabs; i++) {
        float open = tb_open_progress(tb, i);
        float fade = tb_open_fade(open);
        float f0 = prev_fade;
        prev_fade = fade;

        float tw_f = l.share * open;
        int32_t tw = (int32_t)roundf(tw_f);
        if (tw < 0) tw = 0;
        int32_t cur_x = (int32_t)roundf(base_x);
        base_x += tw_f + (float)l.gap * open;

        if (i == drag_idx) {
            continue;
        }

        int32_t tx = cur_x + (int32_t)roundf(tb_tab_offset(tb, i));
        if (tx >= size.x) {
            clipped_right = true;
            continue;
        }
        int32_t w = tw;
        if (tx + w > size.x - l.pad.right) {
            w = size.x - l.pad.right - tx;
            clipped_right = true;
        }
        if (w <= 0) {
            continue;
        }
        if (wui_tk_scene_begin_part(scene, TB_PART_TAB(i)) != WUI_TK_OK) {
            return false;
        }

        wui_tk_rect2i r = wui_tk_rect2i_make(tx, tab_y, w, l.tab_height);

        if (i > 0 && !TB_TAB_HOT(i) && !TB_TAB_HOT(i - 1)) {
            if (!sep) {
                sep = tb_style_ptr(tb, p->tab_sep, WUI_TK_CSS_PSEUDO_NONE, &sep_fb);
                sep_color = (sep->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
                    ? sep->text_color : wui_tk_color_opacity(text_color, 0.30f);
            }
            float sep_fade = f0 < fade ? f0 : fade;
            int32_t sep_x = l.gap > 0 ? r.x - (l.gap + 1) / 2 : r.x - 1;
            if (sep_x < 0) sep_x = 0;
            int32_t sep_h = r.height / 2;
            wui_tk_color sep_c = sep_fade < 1.0f
                ? wui_tk_color_opacity(sep_color, sep_fade) : sep_color;
            if (wui_tk_scene_add_rect_px(
                    scene,
                    wui_tk_rect2i_make(sep_x, r.y + (r.height - sep_h) / 2, 1, sep_h),
                    sep_c) != WUI_TK_OK) {
                return false;
            }
        }

        float hover_mix = i < tb->state.tab_cap
            ? wui_tk_hover_anim_value(&tb->state.tabs[i].hover_bg) : 0.0f;
        wui_tk_color bg_c = tab_active_bg;
        if (!tabs[i].active) {
            if (hover_mix > 0.0f) {
                if (!hover) {
                    hover = tb_style_ptr(tb, p->tab, WUI_TK_CSS_PSEUDO_HOVER, &hover_fb);
                }
                wui_tk_color tab_hover_bg = (hover->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
                    ? hover->bg_color : (wui_tk_color){0};
                bg_c = wui_tk_color_lerp(bg_idle, tab_hover_bg, hover_mix);
            } else {
                bg_c = bg_idle;
            }
        } else if (hover_mix > 0.0f) {
            if (!hover) {
                hover = tb_style_ptr(tb, p->tab, WUI_TK_CSS_PSEUDO_HOVER, &hover_fb);
            }
            if (!active_hover) {
                active_hover = tb_style_ptr(
                    tb, p->tab, WUI_TK_CSS_PSEUDO_CHECKED | WUI_TK_CSS_PSEUDO_HOVER,
                    &active_hover_fb);
            }
            if (sets_state_bg(active_hover, hover)) {
                bg_c = wui_tk_color_lerp(tab_active_bg, active_hover->bg_color, hover_mix);
            }
        }
        bool pressed_bg = false;
        if (tb->state.pressed_tab == i) {
            if (!pressed) {
                pressed = tb_style_ptr(tb, p->tab, WUI_TK_CSS_PSEUDO_ACTIVE, &pressed_fb);
            }
            pressed_bg = sets_state_bg(pressed, idle);
            if (pressed_bg) {
                bg_c = pressed->bg_color;
            }
        }

        if (wui_tk_scene_add_rounded_rect_px(scene, r, l.radius, bg_c) != WUI_TK_OK) {
            return false;
        }

        if (i < tb->state.tab_cap) {
            for (int slot = 0; slot < WUI_TK_TAB_RIPPLE_SLOTS; slot++) {
                if (!wui_tk_scene_ripple(
                        scene, r, &tb->state.tabs[i].ripples[slot], now_ms)) {
                    return false;
                }
            }
        }

        bool content_clip = (open < 1.0f);
        if (content_clip && wui_tk_scene_push_clip_px(scene, r) != WUI_TK_OK) {
            return false;
        }

        wui_tk_rect2i close_box = {0};
        bool has_close = false;
        if (content_clip || r.width >= l.close_w + l.close_pad * 2) {
            close_box = tb_close_box(r, l.close_w, l.close_h, l.close_pad);
            has_close = true;
        }
        int32_t title_right = has_close ? close_box.x - l.close_gap
                                        : wui_tk_rect2i_end(r).x - l.tab_pad;

        const char *label = tb_tab_text(tb, tabs[i].text);
        int32_t text_x = r.x + l.tab_pad;
        int32_t avail = title_right - text_x;
        int32_t cap = (advance > 0 && avail > 0) ? (avail / advance) : 0;
        wui_tk_color txt_c;
        if (tabs[i].active) {
            txt_c = active_text;
        } else if (hover_mix > 0.0f) {
            if (!hover) {
                hover = tb_style_ptr(tb, p->tab, WUI_TK_CSS_PSEUDO_HOVER, &hover_fb);
            }
            wui_tk_color hover_text = (hover->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
                ? hover->text_color : text_color;
            txt_c = wui_tk_color_lerp(text_color, hover_text, hover_mix);
        } else {
            txt_c = text_color;
        }
        if (pressed_bg) {
            /* The pressed background is a shade of the selected-tab
               background, so the title takes the selected-tab text color
               unless a :active rule sets its own. */
            bool own_text = (pressed->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u &&
                wui_tk_color_to_argb32(pressed->text_color) != wui_tk_color_to_argb32(text_color);
            txt_c = own_text ? pressed->text_color : active_text;
        }
        if (fade < 1.0f) {
            txt_c = wui_tk_color_opacity(txt_c, fade);
        }
        int32_t pad_t = (r.height - text_h) / 2;
        if (pad_t < 0) pad_t = 0;
        if (!tb_title(scene, wui_tk_vec2i_make(text_x, r.y + pad_t),
                      advance, text_h, txt_c, tabs[i].active, label, cap)) {
            return false;
        }

        if (has_close) {
            float progress = (i < tb->state.tab_cap)
                ? wui_tk_hover_anim_value(&tb->state.tabs[i].close_hover) : 0.0f;
            if (progress < 0.0f) progress = 0.0f;
            if (progress > 1.0f) progress = 1.0f;

            int32_t crad = close_box.height < close_box.width
                ? close_box.height / 2 : close_box.width / 2;
            wui_tk_vec2i cc = wui_tk_vec2i_make(
                close_box.x + close_box.width / 2,
                close_box.y + close_box.height / 2);
            bool close_pressed = tb->state.pressed_close == i;
            if (close_pressed) progress = 1.0f;
            const wui_tk_css_style *hot = NULL;
            if (progress > 0.0f) {
                if (close_pressed) {
                    if (!close_a) {
                        close_a = tb_style_ptr(tb, p->tab_close, WUI_TK_CSS_PSEUDO_ACTIVE, &close_a_fb);
                    }
                    hot = close_a;
                } else {
                    if (!close_h) {
                        close_h = tb_style_ptr(tb, p->tab_close, WUI_TK_CSS_PSEUDO_HOVER, &close_h_fb);
                    }
                    hot = close_h;
                }
                if ((hot->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u) {
                    float hot_opacity = wui_tk_css_effective_opacity(hot);
                    wui_tk_color c = wui_tk_color_opacity(
                        hot->bg_color, hot_opacity * progress * fade);
                    if (wui_tk_scene_add_circle_px(scene, cc, crad, c, c.a) != WUI_TK_OK) {
                        return false;
                    }
                } else if ((close->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u) {
                    wui_tk_color c = wui_tk_color_opacity(
                        close->bg_color, close_opacity * (1.0f - progress) * fade);
                    if (wui_tk_scene_add_circle_px(scene, cc, crad, c, c.a) != WUI_TK_OK) {
                        return false;
                    }
                }
            } else if ((close->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u) {
                float alpha_c = close_opacity * fade;
                wui_tk_color c = alpha_c < 1.0f
                    ? wui_tk_color_opacity(close->bg_color, alpha_c) : close->bg_color;
                if (wui_tk_scene_add_circle_px(scene, cc, crad, c, c.a) != WUI_TK_OK) {
                    return false;
                }
            }

            float badge_alpha = (1.0f - progress) * fade;
            if (badge_alpha > 0.001f && i < TB_BADGE_TABS) {
                char badge[16];
                size_t blen = 0u;
                int32_t b_w = 0;
                if (prefix_len + 1u < sizeof(badge)) {
                    if (prefix_len > 0u) {
                        memcpy(badge, prefix, prefix_len);
                    }
                    badge[prefix_len] = (char)('1' + i);
                    blen = prefix_len + 1u;
                    b_w = (prefix_cells + 1) * advance;
                }
                if (b_w <= r.width) {
                    int32_t bx = close_box.x + (close_box.width - b_w) / 2;
                    if (bx < r.x) bx = r.x;
                    if (bx + b_w > wui_tk_rect2i_end(r).x) {
                        bx = wui_tk_rect2i_end(r).x - b_w;
                    }
                    wui_tk_grid_text_style b_style = {
                        .advance = advance,
                        .cell_h = text_h,
                        .flags = WUI_TK_GRID_TEXT_PLAIN
                    };
                    wui_tk_rect2i br = wui_tk_rect2i_make(
                        bx, close_box.y + (close_box.height - text_h) / 2, b_w, text_h);
                    wui_tk_color badge_c = badge_alpha < 1.0f
                        ? wui_tk_color_opacity(close_text, badge_alpha) : close_text;
                    if (wui_tk_scene_add_grid_text_px(
                            scene, br, b_style, badge_c,
                            wui_tk_str_from(badge, blen)) != WUI_TK_OK) {
                        return false;
                    }
                }
            }

            float close_alpha = progress * fade;
            if (close_alpha > 0.001f) {
                wui_tk_color mark_c = tb_text_color(tb, hot);
                if (close_alpha < 1.0f) {
                    mark_c = wui_tk_color_opacity(mark_c, close_alpha);
                }
                wui_tk_grid_text_style m_style = {
                    .advance = advance,
                    .cell_h = text_h,
                    .flags = WUI_TK_GRID_TEXT_PLAIN
                };
                wui_tk_rect2i mr = wui_tk_rect2i_make(
                    close_box.x + (close_box.width - advance) / 2,
                    close_box.y + (close_box.height - text_h) / 2,
                    advance,
                    text_h);
                if (wui_tk_scene_add_grid_text_px(
                        scene, mr, m_style, mark_c,
                        wui_tk_str_from(TB_CLOSE_MARK, sizeof(TB_CLOSE_MARK) - 1u)) != WUI_TK_OK) {
                    return false;
                }
            }
        }

        if (content_clip && wui_tk_scene_pop_clip_px(scene) != WUI_TK_OK) {
            return false;
        }
        if (focus_visible && i == tb->state.keyboard_index) {
            wui_tk_color fc = (focus->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u
                ? focus->border_color : (wui_tk_color){0};
            if (fade < 1.0f) {
                fc = wui_tk_color_opacity(fc, fade);
            }
            if (wui_tk_scene_add_rect_stroke_px(scene, r, l.focus_w, fc) != WUI_TK_OK) {
                return false;
            }
        }
        if (wui_tk_scene_end_scope(scene) != WUI_TK_OK) {
            return false;
        }
    }

#undef TB_TAB_HOT

    if (clipped_right) {
        int32_t fade_w = l.fade_w;
        int32_t edge_x = size.x - l.pad.right;
        if (fade_w > edge_x) fade_w = edge_x;
        if (fade_w > 0) {
            static const uint8_t stops[4] = { 0x18u, 0x58u, 0xA0u, 0xE8u };
            int32_t step = fade_w / 4;
            int32_t rem = fade_w - step * 4;
            int32_t fx = edge_x - fade_w;
            for (int32_t s = 0; s < 4; s++) {
                int32_t sw = step + (s == 3 ? rem : 0);
                if (sw <= 0) {
                    continue;
                }
                if (wui_tk_scene_add_blend_rect_px(
                        scene, wui_tk_rect2i_make(fx, 0, sw, l.height),
                        bar_color, stops[s]) != WUI_TK_OK) {
                    return false;
                }
                fx += sw;
            }
        }
    }

    wui_tk_rect2i nr = {0};
    bool has_new = false;
    if (l.new_tab_width > 0) {
        int32_t nx = (int32_t)roundf(base_x);
        if (tb->state.external_drag) {
            nx += (int32_t)roundf(l.share) + l.gap;
        }
        int32_t max_x = size.x - l.pad.right - l.new_tab_width;
        if (nx > max_x) nx = max_x;
        if (nx >= l.pad.left) {
            int32_t new_y = l.pad.top + (l.height - l.pad.top - l.pad.bottom - l.new_tab_height) / 2;
            nr = wui_tk_rect2i_make(nx, new_y, l.new_tab_width, l.new_tab_height);
            has_new = true;
        }
    }
    if (has_new) {
        if (wui_tk_scene_begin_part(scene, TB_PART_NEW) != WUI_TK_OK) {
            return false;
        }
        bool new_pressed = tb->state.pressed_new;
        float progress = new_pressed ? 1.0f : wui_tk_hover_anim_value(&tb->state.new_hover);
        const wui_tk_css_style *hot = NULL;
        if (progress > 0.001f) {
            if (new_pressed) {
                if (!fresh_a) {
                    fresh_a = tb_style_ptr(tb, p->tab_new, WUI_TK_CSS_PSEUDO_ACTIVE, &fresh_a_fb);
                }
                hot = fresh_a;
            } else {
                if (!fresh_h) {
                    fresh_h = tb_style_ptr(tb, p->tab_new, WUI_TK_CSS_PSEUDO_HOVER, &fresh_h_fb);
                }
                hot = fresh_h;
            }
            wui_tk_color hover_bg;
            if ((hot->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u) {
                hover_bg = hot->bg_color;
            } else {
                if (!hover) {
                    hover = tb_style_ptr(tb, p->tab, WUI_TK_CSS_PSEUDO_HOVER, &hover_fb);
                }
                hover_bg = (hover->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
                    ? hover->bg_color : (wui_tk_color){0};
            }
            float alpha = wui_tk_css_effective_opacity(hot) * progress;
            wui_tk_color hbg = alpha < 1.0f ? wui_tk_color_opacity(hover_bg, alpha) : hover_bg;
            int32_t crad = nr.height < nr.width ? nr.height / 2 : nr.width / 2;
            wui_tk_vec2i cc = wui_tk_vec2i_make(nr.x + nr.width / 2, nr.y + nr.height / 2);
            if (wui_tk_scene_add_circle_px(scene, cc, crad, hbg, hbg.a) != WUI_TK_OK) {
                return false;
            }
        }
        wui_tk_grid_text_style n_style = {
            .advance = advance,
            .cell_h = text_h,
            .flags = WUI_TK_GRID_TEXT_PLAIN
        };
        wui_tk_rect2i n_text_r = wui_tk_rect2i_make(
            nr.x + (nr.width - advance) / 2,
            nr.y + (nr.height - text_h) / 2,
            advance,
            text_h);
        wui_tk_color n_color = progress > 0.001f
            ? ((hot->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u ? hot->text_color : active_text)
            : ((fresh->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u ? fresh->text_color : text_color);
        if (wui_tk_scene_add_grid_text_px(
                scene, n_text_r, n_style, n_color,
                wui_tk_str_from(TB_NEW_MARK, sizeof(TB_NEW_MARK) - 1u)) != WUI_TK_OK) {
            return false;
        }
        if (focus_visible &&
            tb->state.keyboard_index == n_tabs &&
            wui_tk_scene_add_rect_stroke_px(
                scene, nr, l.focus_w,
                (focus->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u
                    ? focus->border_color : (wui_tk_color){0}) != WUI_TK_OK) {
            return false;
        }
        if (wui_tk_scene_end_scope(scene) != WUI_TK_OK) {
            return false;
        }
    }

    wui_tk_rect2i drag_r = {0};
    if (dragging && tb_drag_rect(tb, &l, n_tabs, size, &drag_r)) {
        if (wui_tk_scene_begin_part(scene, TB_PART_DRAG) != WUI_TK_OK) {
            return false;
        }
        wui_tk_rect2i r = drag_r;
        int32_t radius = l.radius;
        bool has_card_shadow = (card->has_flags & WUI_TK_CSS_HAS_SHADOW) != 0u;
        wui_tk_vec2i shadow_at = has_card_shadow
            ? wui_tk_vec2i_make(
                  wui_tk_css_resolve_int(card->shadow_x, 0.0f, 0.0f, ctx, false),
                  wui_tk_css_resolve_int(card->shadow_y, 0.0f, 0.0f, ctx, false))
            : wui_tk_vec2i_make(0, 0);
        wui_tk_rect2i sh = wui_tk_rect2i_translate(r, shadow_at);
        if (wui_tk_scene_add_rounded_rect_px(
                scene, sh, radius > 0 ? radius + 2 : 0,
                has_card_shadow ? card->shadow_color : (wui_tk_color){0}) != WUI_TK_OK) {
            return false;
        }

        wui_tk_color bg = wui_tk_color_opacity(
            tab_active_bg,
            tb->state.drag_state == WUI_TK_TAB_DRAG_DETACH ? 0.85f : 0.95f);
        wui_tk_color bcol = wui_tk_color_opacity(
            (drop->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u ? drop->bg_color : tab_active_bg,
            0.8f);
        if (wui_tk_scene_add_rounded_rect_px(scene, r, radius, bg) != WUI_TK_OK ||
            wui_tk_scene_add_rect_stroke_px(scene, r, l.stroke_w, bcol) != WUI_TK_OK) {
            return false;
        }

        const char *label = tb_tab_text(tb, tabs[drag_idx].text);
        wui_tk_rect2i close_box = tb_close_box(r, l.close_w, l.close_h, l.close_pad);
        int32_t text_x = r.x + l.tab_pad;
        int32_t avail = close_box.x - l.close_gap - text_x;
        int32_t cap = (advance > 0 && avail > 0) ? (avail / advance) : 0;
        if (!tb_title(scene, wui_tk_vec2i_make(text_x, r.y + (r.height - text_h) / 2),
                      advance, text_h, active_text, true, label, cap)) {
            return false;
        }

        if (!close_h) {
            close_h = tb_style_ptr(tb, p->tab_close, WUI_TK_CSS_PSEUDO_HOVER, &close_h_fb);
        }
        wui_tk_grid_text_style m_style = {
            .advance = advance,
            .cell_h = text_h,
            .flags = WUI_TK_GRID_TEXT_PLAIN
        };
        wui_tk_rect2i mr = wui_tk_rect2i_make(
            close_box.x + (close_box.width - advance) / 2,
            close_box.y + (close_box.height - text_h) / 2,
            advance,
            text_h);
        if (wui_tk_scene_add_grid_text_px(
                scene, mr, m_style, tb_text_color(tb, close_h),
                wui_tk_str_from(TB_CLOSE_MARK, sizeof(TB_CLOSE_MARK) - 1u)) != WUI_TK_OK ||
            wui_tk_scene_end_scope(scene) != WUI_TK_OK) {
            return false;
        }
    }

    if (wui_tk_scene_add_rect_px(
            scene, wui_tk_rect2i_make(0, l.height - 1, size.x, 1),
            (bar->has_flags & WUI_TK_CSS_HAS_BORDER_COLOR) != 0u
                ? bar->border_color : bar_bg) != WUI_TK_OK) {
        return false;
    }

    if (wui_tk_drop_indicator_active(&tb->state.drop)) {
        wui_tk_css_style mark_fb;
        const wui_tk_css_style *mark =
            tb_style_ptr(tb, p->drop_mark, WUI_TK_CSS_PSEUDO_NONE, &mark_fb);
        wui_tk_color color = (mark->has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u
            ? mark->bg_color : TB_DROP_MARK_COLOR_RGBA;
        color = wui_tk_color_opacity(color, wui_tk_css_effective_opacity(mark));
        wui_tk_vec2i o = wui_tk_rect2i_pos(tb->widget.bounds);
        wui_tk_rect2i r = wui_tk_rect2i_translate(
            tb->state.drop.rect, wui_tk_vec2i_make(-o.x, -o.y));
        if (wui_tk_scene_begin_part(scene, TB_PART_DROP_MARK) != WUI_TK_OK ||
            wui_tk_scene_add_rect_px(scene, r, color) != WUI_TK_OK ||
            wui_tk_scene_end_scope(scene) != WUI_TK_OK) {
            return false;
        }
    }

    if (bar_clip && wui_tk_scene_pop_clip_px(scene) != WUI_TK_OK) {
        return false;
    }

    return true;
}
