/* Retained hover/drag tab-preview card widget implementation. */

#include "ui/ui_internal.h"

#include "wui_tk/audit.h"
#include "wui_tk/unicode.h"
#include "wui_tk/widgets.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define SHOW_DELAY_MS 500u
#define REFRESH_MS    500u
#define BELOW_GAP_PX  6

static char *preview_dup(const char *s) {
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

typedef struct ui_tab_preview_skin {
    wui_tk_paint_box_style box;
    wui_tk_insets2i pad;
    int32_t gap;
    int32_t width;
    float opacity;
} ui_tab_preview_skin;

typedef struct tab_preview_parts_ids_s {
    uint32_t epoch;
    wui_tk_part_id card[2];
    wui_tk_part_id title;
} tab_preview_parts_ids_s;

static tab_preview_parts_ids_s tab_preview_parts_cache;

static const tab_preview_parts_ids_s *tab_preview_parts(void) {
    uint32_t epoch = wui_tk_part_epoch();
    if (tab_preview_parts_cache.epoch != epoch) {
        tab_preview_parts_cache.epoch = epoch;
        tab_preview_parts_cache.card[0] = wui_tk_part_intern("tab-preview");
        tab_preview_parts_cache.card[1] = wui_tk_part_intern("tab-preview dragging");
        tab_preview_parts_cache.title = wui_tk_part_intern("tab-preview-title");
    }
    return &tab_preview_parts_cache;
}

static wui_tk_tab_preview *preview_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_tab_preview, widget);
}

/* Resolves the font of the preview title: the .tab-preview-title part, with the preview
 * style supplying the font properties that the part does not set, in bold unless the part
 * sets font-weight. Pass the storage of the part style in fallback, which the font borrows
 * from. */
static void title_font(
    const wui_tk_widget *widget,
    wui_tk_css_style *fallback,
    wui_tk_ui_font *afont) {
    const wui_tk_css_style *title =
        wui_tk_widget_part_ref(widget, tab_preview_parts()->title, 0u, fallback);
    wui_tk_widget_font(widget, title, WUI_TK_UI_FONT_BOLD, afont);
}

static int32_t title_line_h(const wui_tk_widget *widget) {
    wui_tk_css_style fallback;
    wui_tk_ui_font font;
    title_font(widget, &fallback, &font);
    return font.line_h;
}

static ui_tab_preview_skin skin_of(const wui_tk_widget *widget, bool dragging) {
    const wui_tk_css_scale_ctx *scale = &widget->style_scale;
    wui_tk_css_style card = wui_tk_widget_part(
        widget, tab_preview_parts()->card[dragging ? 1 : 0], 0u);
    float widget_opacity = wui_tk_css_effective_opacity(&widget->style);
    float opacity = widget_opacity * wui_tk_css_effective_opacity(&card);
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(&card, scale);
    box.bg_color = wui_tk_color_opacity(box.bg_color, widget_opacity);
    box.border_color = wui_tk_color_opacity(box.border_color, widget_opacity);
    box.shadow_color = wui_tk_color_opacity(box.shadow_color, widget_opacity);
    return (ui_tab_preview_skin){
        .box = box,
        .pad = wui_tk_css_ctx_insets(scale, card.padding, 0),
        .gap = wui_tk_css_ctx_inset(scale, card.gap, 0),
        .width = wui_tk_css_ctx_size(scale, card.width, 400.0f),
        .opacity = opacity
    };
}

static bool parent_fills_root(
    const struct wui_tk_surface *surface,
    const wui_tk_widget *parent) {
    const wui_tk_widget *root = wui_tk_surface_root(surface);
    return parent && parent->parent == root &&
           wui_tk_widget_placement(parent).kind == WUI_TK_PLACE_FILL &&
           root && !wui_tk_has_layout(root) && !wui_tk_has_measure(root);
}

static bool container_bounds(const wui_tk_tab_preview *p, wui_tk_rect2i *out) {
    const wui_tk_widget *parent = p->widget.parent;
    struct wui_tk_surface *surface = wui_tk_widget_surface(&p->widget);
    if (surface) {
        const wui_tk_widget *root = wui_tk_surface_root(surface);
        if (!parent || parent == root || parent_fills_root(surface, parent)) {
            wui_tk_vec2i vp = wui_tk_surface_viewport(surface);
            *out = wui_tk_rect2i_make(0, 0, vp.x, vp.y);
            return true;
        }
    }
    if (parent) {
        *out = parent->bounds;
        return true;
    }
    return false;
}

typedef struct horiz_fit {
    wui_tk_rect2i box;
    bool has_box;
    int32_t width;
    int32_t max_w;
} horiz_fit;

static horiz_fit fit_horiz(const wui_tk_tab_preview *p, const ui_tab_preview_skin *s) {
    wui_tk_vec2i be = wui_tk_insets2i_extent(s->box.border_insets);
    int64_t chrome_w = (int64_t)be.x + s->pad.left + s->pad.right;
    int64_t want64 = (int64_t)s->width - chrome_w;
    int32_t want = want64 > 1 ? wui_tk_sat_i32(want64) : 1;
    wui_tk_rect2i box = {0};
    if (!container_bounds(p, &box)) {
        return (horiz_fit){ .width = want, .max_w = want };
    }
    int64_t max_w64 = (int64_t)box.width - chrome_w;
    int32_t max_w = wui_tk_sat_i32(max_w64);
    int32_t width = want < max_w ? want : max_w;
    return (horiz_fit){
        .box = box,
        .has_box = true,
        .width = width > 1 ? width : 1,
        .max_w = max_w
    };
}

typedef struct preview_budget {
    wui_tk_rect2i box;
    int32_t width;
    int32_t max_height;
    bool fits_title;
} preview_budget;

static int32_t hover_avail_height(const wui_tk_tab_preview *p, wui_tk_rect2i box) {
    int32_t gap = wui_tk_ctx_px(&p->widget.style_scale, BELOW_GAP_PX);
    int64_t box_top = box.y;
    int64_t box_bot = (int64_t)box.y + box.height;
    int64_t below_top = (int64_t)p->state.anchor.y + p->state.anchor.height + gap;
    int64_t room_below = (below_top >= box_top && box_bot > below_top) ? (box_bot - below_top) : 0;
    int64_t end_above = (int64_t)p->state.anchor.y - gap;
    int64_t room_above = (end_above <= box_bot && end_above > box_top) ? (end_above - box_top) : 0;
    int64_t best = room_below > room_above ? room_below : room_above;
    return best > INT32_MAX ? INT32_MAX : (int32_t)best;
}

static preview_budget compute_budget(
    const wui_tk_tab_preview *p,
    const ui_tab_preview_skin *s) {
    horiz_fit h = fit_horiz(p, s);
    if (!h.has_box) {
        return (preview_budget){
            .width = h.width,
            .max_height = INT32_MAX,
            .fits_title = true
        };
    }
    if (wui_tk_rect2i_is_empty(h.box) || h.max_w <= 0) {
        return (preview_budget){ .box = h.box };
    }
    wui_tk_vec2i be = wui_tk_insets2i_extent(s->box.border_insets);
    int64_t title_h = (int64_t)be.y + s->pad.top + title_line_h(&p->widget) +
                      s->pad.bottom;
    int64_t avail_h = p->state.dragging ? (int64_t)h.box.height : hover_avail_height(p, h.box);
    if (avail_h < title_h) {
        return (preview_budget){ .box = h.box };
    }
    int64_t max_image_h = avail_h - title_h - s->gap;
    if (max_image_h < 0) {
        max_image_h = 0;
    }
    return (preview_budget){
        .box = h.box,
        .width = h.width,
        .max_height = wui_tk_sat_i32(max_image_h),
        .fits_title = true
    };
}

typedef struct preview_card {
    wui_tk_rect2i title;
    wui_tk_rect2i image;
    wui_tk_vec2i size;
} preview_card;

static preview_card card_layout(
    const wui_tk_tab_preview *p,
    const ui_tab_preview_skin *s) {
    int32_t cell_h = title_line_h(&p->widget);
    wui_tk_insets2i b = s->box.border_insets;
    int64_t x = (int64_t)b.left + s->pad.left;
    int64_t y = (int64_t)b.top + s->pad.top;
    int32_t want_w = fit_horiz(p, s).width;
    wui_tk_vec2i img = p->state.image.size;
    int32_t content_w = want_w > img.x ? want_w : img.x;
    preview_card l = {
        .title = wui_tk_rect2i_make(wui_tk_sat_i32(x), wui_tk_sat_i32(y), content_w, cell_h)
    };
    y += (int64_t)cell_h + (img.y > 0 ? s->gap : 0);
    l.image = wui_tk_rect2i_make(wui_tk_sat_i32(x), wui_tk_sat_i32(y), img.x, img.y);
    y += img.y;
    l.size = wui_tk_vec2i_make(
        wui_tk_sat_i32(x + content_w + s->pad.right + b.right),
        wui_tk_sat_i32(y + s->pad.bottom + b.bottom));
    return l;
}

typedef struct paint_rects {
    preview_card card;
    wui_tk_rect2i title;
    wui_tk_rect2i image;
} paint_rects;

static paint_rects paint_rects_of(
    const wui_tk_tab_preview *p,
    const ui_tab_preview_skin *s,
    wui_tk_rect2i fill) {
    preview_card card = card_layout(p, s);
    if (wui_tk_rect2i_is_empty(fill)) {
        return (paint_rects){ .card = card };
    }
    wui_tk_rect2i content = wui_tk_rect2i_apply_insets(fill, s->pad);
    return (paint_rects){
        .card = card,
        .title = wui_tk_rect2i_intersect(card.title, content),
        .image = wui_tk_rect2i_intersect(card.image, fill)
    };
}

enum capture_change {
    CAPTURE_CHANGE_NONE = 0,
    CAPTURE_CHANGE_PAINT,
    CAPTURE_CHANGE_MEASURE
};

enum capture_result {
    CAPTURE_OK = 0,
    CAPTURE_NO_ROOM,
    CAPTURE_FAILED
};

static void hide_for_size_state(
    wui_tk_tab_preview *p,
    int32_t index,
    wui_tk_rect2i box) {
    p->state.shown = false;
    p->state.hidden_for_size = true;
    p->state.index = index;
    p->state.image = (wui_tk_image_ref){0};
    p->state.pending = -1;
    p->state.show_at = 0u;
    p->state.refresh_at = 0u;
    p->state.budget_w = 0;
    p->state.budget_h = 0;
    p->state.budget_box = box;
}

static void hide_for_size(wui_tk_tab_preview *p, int32_t index, wui_tk_rect2i box) {
    bool was = p->state.shown || p->state.pending >= 0;
    hide_for_size_state(p, index, box);
    if (was) {
        wui_tk_widget_invalidate(&p->widget);
    }
}

static void reset_state(wui_tk_tab_preview *p) {
    p->state.shown = false;
    p->state.hidden_for_size = false;
    p->state.dragging = false;
    p->state.image = (wui_tk_image_ref){0};
    p->state.index = -1;
    p->state.pending = -1;
    p->state.show_at = 0u;
    p->state.refresh_at = 0u;
    p->state.budget_w = 0;
    p->state.budget_h = 0;
    p->state.budget_box = (wui_tk_rect2i){0};
    p->state.follow_pos = (wui_tk_vec2i){0};
}

static enum capture_result capture_budget(
    wui_tk_tab_preview *p,
    int32_t index,
    const preview_budget *b,
    enum capture_change *change) {
    const wui_tk_tab_preview_source *src = &p->state.source;
    const char *title = NULL;
    const wui_tk_image_ref *image = NULL;
    if (!src->capture(src->userdata, index, b->width, b->max_height,
                      p->state.dragging, &title, &image)) {
        return CAPTURE_FAILED;
    }
    wui_tk_image_ref shot = {0};
    if (b->max_height > 0 && image && image->pixels &&
        image->size.x > 0 && image->size.y > 0 &&
        image->size.y <= b->max_height) {
        shot = *image;
    }
    const char *text = title ? title : "";
    bool title_changed = !p->state.title || strcmp(p->state.title, text) != 0;
    if (title_changed) {
        char *copy = preview_dup(text);
        if (!copy) {
            return CAPTURE_FAILED;
        }
        free(p->state.title);
        p->state.title = copy;
    }
    bool was_shown = p->state.shown;
    bool content_changed = shot.gen != p->state.image.gen ||
                           shot.pixels != p->state.image.pixels;
    bool layout_changed = !was_shown || !wui_tk_vec2i_eq(shot.size, p->state.image.size);
    p->state.image = shot;
    p->state.index = index;
    p->state.shown = true;
    p->state.hidden_for_size = false;
    p->state.budget_w = b->width;
    p->state.budget_h = b->max_height;
    p->state.budget_box = b->box;
    *change = layout_changed ? CAPTURE_CHANGE_MEASURE
            : (content_changed || title_changed) ? CAPTURE_CHANGE_PAINT
            : CAPTURE_CHANGE_NONE;
    return CAPTURE_OK;
}

static enum capture_result capture(
    wui_tk_tab_preview *p,
    int32_t index,
    enum capture_change *change) {
    if (!p->state.source.capture) {
        return CAPTURE_FAILED;
    }
    ui_tab_preview_skin s = skin_of(&p->widget, p->state.dragging);
    preview_budget b = compute_budget(p, &s);
    if (!b.fits_title) {
        hide_for_size(p, index, b.box);
        return CAPTURE_NO_ROOM;
    }
    return capture_budget(p, index, &b, change);
}

static void apply_change(wui_tk_tab_preview *p, enum capture_change change) {
    if (change == CAPTURE_CHANGE_NONE) {
        return;
    }
    wui_tk_widget_invalidate_flags(
        &p->widget,
        change == CAPTURE_CHANGE_MEASURE
            ? WUI_TK_WIDGET_INVALIDATE_MEASURE
            : WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static wui_tk_placement cur_placement(const wui_tk_tab_preview *p) {
    wui_tk_placement place = {0};
    if (p->state.dragging) {
        ui_tab_preview_skin s = skin_of(&p->widget, true);
        wui_tk_vec2i size = card_layout(p, &s).size;
        place.kind = WUI_TK_PLACE_AT;
        place.anchor.x = wui_tk_sat_i32((int64_t)p->state.follow_pos.x - size.x / 2);
        place.anchor.y = wui_tk_sat_i32((int64_t)p->state.follow_pos.y - size.y / 2);
        return place;
    }
    place.kind = WUI_TK_PLACE_BELOW;
    place.anchor = p->state.anchor;
    place.gap = wui_tk_ctx_px(&p->widget.style_scale, BELOW_GAP_PX);
    return place;
}

static void place_cur(wui_tk_tab_preview *p) {
    wui_tk_widget_set_placement(&p->widget, cur_placement(p));
}

static void sync_budget(wui_tk_tab_preview *p) {
    if ((!p->state.shown && !p->state.hidden_for_size) || !p->state.source.capture) {
        return;
    }
    ui_tab_preview_skin s = skin_of(&p->widget, p->state.dragging);
    preview_budget b = compute_budget(p, &s);
    if (!b.fits_title) {
        hide_for_size(p, p->state.index, b.box);
        return;
    }
    p->state.budget_box = b.box;
    if (p->state.hidden_for_size || b.width != p->state.budget_w ||
        b.max_height != p->state.budget_h) {
        enum capture_change change = CAPTURE_CHANGE_NONE;
        enum capture_result res = capture_budget(p, p->state.index, &b, &change);
        if (res == CAPTURE_FAILED) {
            wui_tk_tab_preview_hide(p);
            return;
        }
        apply_change(p, change);
    }
    place_cur(p);
}

void wui_tk_tab_preview_hide(wui_tk_tab_preview *p) {
    if (!p) {
        return;
    }
    bool was = p->state.shown || p->state.pending >= 0;
    reset_state(p);
    if (was) {
        wui_tk_widget_invalidate(&p->widget);
    }
}

static bool defer_budget_to_layout(const wui_tk_tab_preview *p) {
    if (!p->state.managed_anchor || p->state.dragging) {
        return false;
    }
    const wui_tk_widget *parent = p->widget.parent;
    struct wui_tk_surface *surface = wui_tk_widget_surface(&p->widget);
    if (!parent || !surface) {
        return false;
    }
    wui_tk_vec2i vp = wui_tk_surface_viewport(surface);
    if (vp.x <= 0 || vp.y <= 0) {
        return false;
    }
    if (wui_tk_widget_needs_layout(parent)) {
        return true;
    }
    if (!parent_fills_root(surface, parent)) {
        return false;
    }
    const wui_tk_widget *root = wui_tk_surface_root(surface);
    return root && wui_tk_widget_needs_layout(root) &&
           !wui_tk_rect2i_eq(parent->bounds, wui_tk_rect2i_make(0, 0, vp.x, vp.y));
}

static void preview_prepare(wui_tk_widget *widget) {
    wui_tk_tab_preview *p = preview_of(widget);
    struct wui_tk_surface *surface = wui_tk_widget_surface(widget);
    if (surface && !wui_tk_widget_is_style_current(widget)) {
        return;
    }
    if (defer_budget_to_layout(p)) {
        return;
    }
    sync_budget(p);
}

static void preview_style_changed(wui_tk_widget *widget) {
    wui_tk_tab_preview *p = preview_of(widget);
    if (!p->state.shown && !p->state.hidden_for_size) {
        return;
    }
    if (defer_budget_to_layout(p)) {
        return;
    }
    sync_budget(p);
    if (p->state.shown) {
        wui_tk_widget_invalidate(widget);
    }
}

static void preview_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    (void)bounds;
    wui_tk_tab_preview *p = preview_of(widget);
    if (!p->state.shown && !p->state.hidden_for_size) {
        return;
    }
    wui_tk_rect2i box = {0};
    if (container_bounds(p, &box) && !wui_tk_rect2i_eq(box, p->state.budget_box)) {
        wui_tk_widget_invalidate(widget);
    }
}

static uint64_t preview_tick(wui_tk_widget *widget, uint64_t now_ms) {
    wui_tk_tab_preview *p = preview_of(widget);
    if (!p->state.shown && !p->state.hidden_for_size && p->state.pending >= 0) {
        if (p->state.show_at == 0u) {
            p->state.show_at = now_ms > UINT64_MAX - SHOW_DELAY_MS
                ? UINT64_MAX : now_ms + SHOW_DELAY_MS;
        }
        if (now_ms < p->state.show_at) {
            return p->state.show_at;
        }
        int32_t index = p->state.pending;
        p->state.pending = -1;
        enum capture_change change = CAPTURE_CHANGE_NONE;
        enum capture_result res = capture(p, index, &change);
        if (res != CAPTURE_OK) {
            return 0u;
        }
        apply_change(p, change);
        place_cur(p);
        p->state.refresh_at = 0u;
    }
    if (!p->state.shown) {
        return 0u;
    }
    if (p->state.refresh_at == 0u) {
        p->state.refresh_at = now_ms > UINT64_MAX - REFRESH_MS
            ? UINT64_MAX : now_ms + REFRESH_MS;
    } else if (now_ms >= p->state.refresh_at) {
        enum capture_change change = CAPTURE_CHANGE_NONE;
        enum capture_result res = capture(p, p->state.index, &change);
        if (res == CAPTURE_FAILED) {
            wui_tk_tab_preview_hide(p);
            return 0u;
        }
        if (res == CAPTURE_NO_ROOM) {
            return 0u;
        }
        apply_change(p, change);
        place_cur(p);
        p->state.refresh_at = now_ms > UINT64_MAX - REFRESH_MS
            ? UINT64_MAX : now_ms + REFRESH_MS;
    }
    return p->state.refresh_at;
}

static wui_tk_vec2i preview_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_tab_preview *p = preview_of(widget);
    wui_tk_vec2i size = {0};
    if (p->state.shown) {
        ui_tab_preview_skin s = skin_of(widget, p->state.dragging);
        size = card_layout(p, &s).size;
    }
    return wui_tk_constraints_clamp(constraints, size);
}

static void preview_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_tab_preview *p = preview_of(widget);
    if (!p->state.shown) {
        return;
    }
    ui_tab_preview_skin s = skin_of(widget, p->state.dragging);
    wui_tk_rect2i box = wui_tk_paint_bounds(paint);
    if (wui_tk_rect2i_is_empty(box)) {
        return;
    }
    if (!wui_tk_paint_box_shadow(paint, box, &s.box)) {
        return;
    }
    wui_tk_rect2i fill = {0};
    if (!wui_tk_paint_box(paint, box, &s.box, &fill) || wui_tk_rect2i_is_empty(fill)) {
        return;
    }
    if (!wui_tk_paint_push_clip(paint, fill)) {
        return;
    }

    paint_rects r = paint_rects_of(p, &s, fill);
    wui_tk_css_style title_fb;
    wui_tk_ui_font font;
    title_font(widget, &title_fb, &font);
    wui_tk_css_style title_style = wui_tk_widget_part(
        widget, tab_preview_parts()->title, 0u);
    wui_tk_color title_fallback = (widget->style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? widget->style.text_color : (wui_tk_color){0};
    wui_tk_color title_color = wui_tk_color_opacity(
        (title_style.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
            ? title_style.text_color : title_fallback,
        s.opacity * wui_tk_css_effective_opacity(&title_style));
    const char *title = p->state.title;
    if (title && *title && !wui_tk_rect2i_is_empty(r.title)) {
        size_t len = wui_tk_ui_text_fit(&font, wui_tk_cstr(title), r.title.width, NULL);
        wui_tk_ui_text_draw(
            &font, paint->scene, r.title, title_color, wui_tk_str_from(title, len));
    }
    if (p->state.image.pixels && !wui_tk_rect2i_is_empty(r.image)) {
        wui_tk_paint_image(paint, wui_tk_rect2i_pos(r.card.image), &p->state.image);
    }
    wui_tk_paint_pop_clip(paint);
}

static void preview_debug_parts(
    const wui_tk_widget *widget,
    wui_tk_debug_parts *out) {
    const wui_tk_tab_preview *p = preview_of(widget);
    if (!p->state.shown) {
        return;
    }
    ui_tab_preview_skin s = skin_of(widget, p->state.dragging);
    wui_tk_rect2i box = wui_tk_rect2i_make(0, 0, widget->bounds.width, widget->bounds.height);
    wui_tk_rect2i fill = wui_tk_rect2i_apply_insets(box, s.box.border_insets);
    if (wui_tk_rect2i_is_empty(fill)) {
        return;
    }
    paint_rects r = paint_rects_of(p, &s, fill);
    if (!wui_tk_rect2i_is_empty(r.title)) {
        const char *title = p->state.title;
        wui_tk_debug_part_text(
            out, "title", -1,
            wui_tk_widget_rect_to_surface(widget, r.title),
            title, title ? strlen(title) : 0u);
    }
    if (p->state.image.pixels && !wui_tk_rect2i_is_empty(r.image)) {
        wui_tk_debug_part(
            out, "image", -1,
            wui_tk_widget_rect_to_surface(widget, r.image));
    }
}

static void preview_destroy(wui_tk_widget *widget) {
    wui_tk_tab_preview *p = preview_of(widget);
    free(p->state.title);
    p->state.title = NULL;
}

static const wui_tk_widget_ops TAB_PREVIEW_OPS = {
    .name = "tab-preview",
    .prepare = preview_prepare,
    .measure_px = preview_measure,
    .layout_px = preview_layout,
    .tick = preview_tick,
    .paint_px = preview_paint,
    .style_changed = preview_style_changed,
    .debug_parts = preview_debug_parts,
    .destroy = preview_destroy
};

void wui_tk_tab_preview_init(wui_tk_tab_preview *p) {
    if (!p) {
        return;
    }
    *p = (wui_tk_tab_preview){ .state.index = -1, .state.pending = -1 };
    wui_tk_widget_init(&p->widget, &TAB_PREVIEW_OPS, NULL);
    wui_tk_widget_set_builtin_identity(&p->widget, NULL, "tab-preview");
    wui_tk_widget_set_pointer_transparent(&p->widget, true);
    wui_tk_placement place = {0};
    place.kind = WUI_TK_PLACE_AT;
    wui_tk_widget_set_placement(&p->widget, place);
}

wui_tk_widget *wui_tk_tab_preview_widget(wui_tk_tab_preview *p) {
    return p ? &p->widget : NULL;
}

wui_tk_tab_preview *wui_tk_tab_preview_new(wui_tk_widget *parent) {
    wui_tk_tab_preview *widget = malloc(sizeof(*widget));
    if (!widget) {
        return NULL;
    }
    wui_tk_tab_preview_init(widget);
    return wui_tk_widget_finish_new(&widget->widget, parent, true) ? widget : NULL;
}

void wui_tk_tab_preview_set_source(
    wui_tk_tab_preview *p,
    const wui_tk_tab_preview_source *source) {
    if (!p) {
        return;
    }
    wui_tk_tab_preview_hide(p);
    p->state.source = source ? *source : (wui_tk_tab_preview_source){0};
}

void wui_tk_tab_preview_hover(
    wui_tk_tab_preview *p,
    int32_t index,
    wui_tk_rect2i anchor) {
    if (!p || p->state.dragging) {
        return;
    }
    if (p->state.suppressed) {
        if (index < 0) {
            p->state.suppressed = false;
        }
        return;
    }
    if (index < 0) {
        wui_tk_tab_preview_hide(p);
        return;
    }
    p->state.anchor = anchor;
    if (p->state.shown || p->state.hidden_for_size) {
        if (index != p->state.index) {
            enum capture_change change = CAPTURE_CHANGE_NONE;
            enum capture_result res = capture(p, index, &change);
            if (res == CAPTURE_FAILED) {
                wui_tk_tab_preview_hide(p);
                return;
            }
            if (res == CAPTURE_OK) {
                apply_change(p, change);
                place_cur(p);
            }
            return;
        }
        sync_budget(p);
        return;
    }
    if (p->state.pending != index) {
        p->state.pending = index;
        p->state.show_at = 0u;
        wui_tk_widget_invalidate_flags(&p->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
}

void wui_tk_tab_preview_suppress(wui_tk_tab_preview *p) {
    if (!p) {
        return;
    }
    wui_tk_tab_preview_hide(p);
    p->state.suppressed = true;
}

void wui_tk_tab_preview_follow(
    wui_tk_tab_preview *p,
    int32_t index,
    wui_tk_vec2i at) {
    if (!p) {
        return;
    }
    if (index < 0) {
        wui_tk_tab_preview_hide(p);
        return;
    }
    p->state.follow_pos = at;
    if (!p->state.dragging ||
        (!p->state.shown && !p->state.hidden_for_size) ||
        p->state.index != index) {
        p->state.dragging = true;
        p->state.pending = -1;
        enum capture_change change = CAPTURE_CHANGE_NONE;
        enum capture_result res = capture(p, index, &change);
        if (res == CAPTURE_FAILED) {
            wui_tk_tab_preview_hide(p);
            return;
        }
        if (res == CAPTURE_OK) {
            apply_change(p, change);
        }
    }
    if (p->state.shown) {
        place_cur(p);
    }
}

bool wui_tk_tab_preview_is_visible(const wui_tk_tab_preview *p) {
    return p && p->state.shown;
}

static bool clear_in_layout(wui_tk_tab_preview *p, bool was_shown) {
    reset_state(p);
    p->state.anchor = (wui_tk_rect2i){0};
    wui_tk_widget_set_placement(&p->widget, cur_placement(p));
    return was_shown;
}

void wui_tk_tab_preview_set_managed_anchor(wui_tk_tab_preview *p, bool managed) {
    if (p) {
        p->state.managed_anchor = managed;
    }
}

static bool sync_anchor(
    wui_tk_tab_preview *p,
    int32_t index,
    wui_tk_rect2i anchor) {
    if (!p || p->state.dragging || p->state.suppressed) {
        return false;
    }
    if (p->state.pending >= 0 && !p->state.shown && !p->state.hidden_for_size) {
        if (index == p->state.pending) {
            p->state.anchor = anchor;
        } else {
            reset_state(p);
        }
        return false;
    }
    if (!p->state.shown && !p->state.hidden_for_size) {
        return false;
    }
    bool was_shown = p->state.shown;
    if (index < 0 || index != p->state.index || !p->state.source.capture) {
        return clear_in_layout(p, was_shown);
    }
    p->state.anchor = anchor;
    ui_tab_preview_skin s = skin_of(&p->widget, false);
    preview_budget b = compute_budget(p, &s);
    if (!b.fits_title) {
        hide_for_size_state(p, index, b.box);
        return was_shown;
    }
    p->state.budget_box = b.box;
    if (p->state.hidden_for_size || b.width != p->state.budget_w ||
        b.max_height != p->state.budget_h) {
        enum capture_change change = CAPTURE_CHANGE_NONE;
        enum capture_result res = capture_budget(p, index, &b, &change);
        if (res == CAPTURE_FAILED) {
            return clear_in_layout(p, was_shown);
        }
        if (change != CAPTURE_CHANGE_NONE) {
            wui_tk_widget_invalidate_flags(&p->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        }
    }
    wui_tk_widget_set_placement(&p->widget, cur_placement(p));
    wui_tk_vec2i want = p->state.shown ? card_layout(p, &s).size : (wui_tk_vec2i){0};
    return was_shown != p->state.shown ||
           !wui_tk_vec2i_eq(want, p->widget.measured_size);
}

bool wui_tk_tab_preview_sync_anchor(
    wui_tk_tab_preview *p,
    int32_t index,
    wui_tk_rect2i anchor) {
    if (!sync_anchor(p, index, anchor)) {
        return false;
    }
    /* The parent remeasures during this layout pass, so do not request another frame. */
    wui_tk_widget_forget_measurements(&p->widget);
    return true;
}

int32_t wui_tk_tab_preview_image_width(const wui_tk_tab_preview *p, bool dragging) {
    if (!p) {
        return 0;
    }
    ui_tab_preview_skin s = skin_of(&p->widget, dragging);
    return fit_horiz(p, &s).width;
}
