/* Immediate-mode UI context lifecycle, frame arenas, clean-slice cache, popups, drag-drop, and springs. */

#include "ui/imm_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static wui_tk_imm_ctx *g_imm_current_ctx = NULL;

wui_tk_imm_ctx *wui_tk_imm_current(void) {
    return g_imm_current_ctx;
}

void wui_tk_imm_set_current(wui_tk_imm_ctx *ctx) {
    g_imm_current_ctx = ctx;
}

float wui_tk_imm_i_roundf(float v) {
    return floorf(v + 0.5f);
}

float wui_tk_imm_i_px(const struct wui_tk_imm_impl *im, float logical_px) {
    float s = (im && im->metrics.scale > 0.0f) ? im->metrics.scale : 1.0f;
    return logical_px * s;
}

wui_tk_status wui_tk_imm_i_ensure_init(wui_tk_imm_ctx *ctx) {
    if (!ctx) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (ctx->impl) {
        return WUI_TK_OK;
    }
    return wui_tk_imm_init(ctx, NULL, NULL);
}

imm_builder_frame *wui_tk_imm_i_active_builder(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->builder_depth == 0u) {
        return NULL;
    }
    return &ctx->impl->builders[ctx->impl->builder_depth - 1u];
}

bool wui_tk_imm_i_is_disabled(const imm_builder_frame *bf) {
    return bf && bf->disabled_count > 0u;
}

bool wui_tk_imm_i_arena_grow(
    wui_tk_arena *arena,
    void **arr_ptr,
    size_t *cap_ptr,
    size_t need,
    size_t elem_size) {
    if (!arena || need == 0u) {
        return true;
    }
    if (need <= *cap_ptr) {
        return true;
    }
    size_t new_cap = (*cap_ptr > 0u) ? (*cap_ptr * 2u) : 16u;
    while (new_cap < need) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = need;
            break;
        }
        new_cap *= 2u;
    }
    void *next = wui_tk_arena_alloc_zero(arena, new_cap * elem_size, 8u);
    if (!next) {
        return false;
    }
    if (*arr_ptr && *cap_ptr > 0u) {
        memcpy(next, *arr_ptr, (*cap_ptr) * elem_size);
    }
    *arr_ptr = next;
    *cap_ptr = new_cap;
    return true;
}

wui_tk_id wui_tk_imm_i_resolve_id_b(
    const struct wui_tk_imm_impl *im,
    const imm_builder_frame *bf,
    wui_tk_str raw) {
    wui_tk_parsed_label p = wui_tk_split_label(raw);
    if (p.global_scope) {
        return imm_i_hash_str(WUI_TK_FNV1A64_BASIS, p.id_text);
    }
    wui_tk_id seed = (im && bf && bf->id_depth > 0u)
        ? im->id_stack[bf->id_base + bf->id_depth - 1u]
        : WUI_TK_FNV1A64_BASIS;
    return imm_i_hash_str(seed, p.id_text);
}

void wui_tk_imm_i_rewind_builder_stacks(
    struct wui_tk_imm_impl *im,
    const imm_builder_frame *bf) {
    if (!im || !bf) {
        return;
    }
    im->id_stack_count = bf->id_base;
    im->disabled_stack_count = bf->disabled_base;
    im->padding_stack_count = bf->padding_base;
    im->spacing_stack_count = bf->spacing_base;
    im->font_stack_count = bf->font_base;
}

void wui_tk_imm_i_current_atlas_dims(uint32_t *out_w, uint32_t *out_h) {
    uint32_t w = 0u;
    uint32_t h = 0u;
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (fonts) {
        wui_tk_glyph_atlas atlas = {0};
        if (wui_tk_font_get_atlas(fonts, &atlas) == WUI_TK_OK) {
            w = atlas.width;
            h = atlas.height;
        }
    }
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
}

void wui_tk_imm_i_rescale_outer_builders(
    struct wui_tk_imm_impl *im,
    const wui_tk_slice *closed_slice,
    uint32_t entry_w,
    uint32_t entry_h) {
    if (!im || im->builder_depth == 0u || entry_w == 0u || entry_h == 0u) {
        return;
    }
    uint32_t cur_w = 0u;
    uint32_t cur_h = 0u;
    wui_tk_imm_i_current_atlas_dims(&cur_w, &cur_h);
    if (cur_w == 0u || cur_h == 0u || (cur_w == entry_w && cur_h == entry_h)) {
        return;
    }
    for (uint32_t i = 0u; i < im->builder_depth; i++) {
        im->builders[i].entry_atlas_w = cur_w;
        im->builders[i].entry_atlas_h = cur_h;
        wui_tk_slice *os = im->builders[i].slice;
        if (!os || os == closed_slice) {
            continue;
        }
        bool seen = false;
        for (uint32_t j = 0u; j < i; j++) {
            if (im->builders[j].slice == os) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            wui_tk_font_rescale_glyph_uvs(
                os->instances, os->instance_count, entry_w, entry_h, cur_w, cur_h);
        }
    }
}

imm_scroll_entry *wui_tk_imm_i_get_scroll_state(struct wui_tk_imm_impl *im, wui_tk_id id) {
    for (uint32_t i = 0u; i < im->scroll_count; i++) {
        if (im->scrolls[i].id == id) {
            return &im->scrolls[i];
        }
    }
    if (!WUI_TK_GROW(im->scrolls, im->scroll_cap, im->scroll_count + 1u)) {
        return NULL;
    }
    imm_scroll_entry *sc = &im->scrolls[im->scroll_count++];
    memset(sc, 0, sizeof(*sc));
    sc->id = id;
    wui_tk_spring_snap(&sc->scroll_y, 0.0f);
    wui_tk_spring_snap(&sc->scroll_x, 0.0f);
    return sc;
}

imm_text_field_state *wui_tk_imm_i_get_text_state(struct wui_tk_imm_impl *im, wui_tk_id id) {
    for (uint32_t i = 0u; i < im->text_field_count; i++) {
        if (im->text_fields[i].id == id) {
            return &im->text_fields[i];
        }
    }
    if (!WUI_TK_GROW(im->text_fields, im->text_field_cap, im->text_field_count + 1u)) {
        return NULL;
    }
    imm_text_field_state *st = &im->text_fields[im->text_field_count++];
    memset(st, 0, sizeof(*st));
    st->id = id;
    return st;
}

static bool imm_ctx_rect_eq(wui_tk_rect2f a, wui_tk_rect2f b) {
    return fabsf(a.x - b.x) < 1e-4f && fabsf(a.y - b.y) < 1e-4f &&
           fabsf(a.width - b.width) < 1e-4f && fabsf(a.height - b.height) < 1e-4f;
}

/* The public epoch carries the last value of a destroyed shared font system into its successor,
 * so a recreated system cannot reproduce the key of a slice cached against the old one. */
static uint64_t imm_ctx_font_epoch(void) {
    uint64_t e = 0u;
    (void)wui_tk_font_get_epoch(&e);
    return e;
}

static imm_slice_cache_entry *imm_ctx_get_or_add_slice_cache(
    struct wui_tk_imm_impl *im,
    wui_tk_str name) {
    for (uint32_t i = 0u; i < im->slice_cache_count; i++) {
        imm_slice_cache_entry *ce = im->slice_cache[i];
        if (ce->name_len == name.len &&
            (name.len == 0u || memcmp(ce->name, name.data, name.len) == 0)) {
            return ce;
        }
    }
    if (!WUI_TK_GROW(im->slice_cache, im->slice_cache_cap, im->slice_cache_count + 1u)) {
        return NULL;
    }
    char *copy = (char *)malloc(name.len + 1u);
    if (!copy) {
        return NULL;
    }
    /* Each entry has its own allocation so that growing the table leaves the
     * slice and entry pointers that open builder frames hold valid. */
    imm_slice_cache_entry *ce = (imm_slice_cache_entry *)calloc(1u, sizeof(*ce));
    if (!ce) {
        free(copy);
        return NULL;
    }
    if (name.len > 0u && name.data) {
        memcpy(copy, name.data, name.len);
    }
    copy[name.len] = '\0';
    im->slice_cache[im->slice_cache_count++] = ce;
    ce->name = copy;
    ce->name_len = name.len;
    ce->slice.id = imm_i_hash_str(WUI_TK_FNV1A64_BASIS, name);
    ce->slice.dirty = 1u;
    return ce;
}

static void imm_ctx_push_ordered_slice(
    struct wui_tk_imm_impl *im,
    wui_tk_slice *sl,
    imm_slice_cache_entry *ce,
    wui_tk_str name,
    uint32_t global_clip_base,
    uint32_t global_xform_base,
    uint32_t built_atlas_w,
    uint32_t built_atlas_h) {
    if (!sl) return;
    if (!WUI_TK_GROW(im->ordered_slices, im->ordered_slice_cap, im->ordered_slice_count + 1u) ||
        !WUI_TK_GROW(im->ordered_meta, im->ordered_meta_cap, im->ordered_slice_count + 1u)) {
        return;
    }
    uint32_t idx = im->ordered_slice_count++;
    im->ordered_slices[idx] = sl;
    im->ordered_meta[idx] = (imm_ordered_slice_meta){
        .slice = sl,
        .mutable_slice = sl,
        .cache_entry = ce,
        .name = name,
        .global_clip_base = global_clip_base,
        .global_xform_base = global_xform_base,
        .built_atlas_w = built_atlas_w,
        .built_atlas_h = built_atlas_h,
    };
}

static wui_tk_status imm_ctx_commit_slice_to_scene(
    struct wui_tk_imm_impl *im,
    wui_tk_slice *sl,
    uint32_t *built_w,
    uint32_t *built_h) {
    if (!im || !im->scene || !sl) {
        return WUI_TK_OK;
    }
    uint32_t cur_w = 0u;
    uint32_t cur_h = 0u;
    wui_tk_imm_i_current_atlas_dims(&cur_w, &cur_h);
    if (cur_w > 0u && cur_h > 0u) {
        if (im->scene_atlas_w > 0u && im->scene_atlas_h > 0u &&
            (im->scene_atlas_w != cur_w || im->scene_atlas_h != cur_h)) {
            wui_tk_font_rescale_glyph_uvs(
                im->scene->instances, im->scene->instance_count,
                im->scene_atlas_w, im->scene_atlas_h, cur_w, cur_h);
            im->scene_atlas_w = cur_w;
            im->scene_atlas_h = cur_h;
        } else if (im->scene_atlas_w == 0u || im->scene_atlas_h == 0u) {
            im->scene_atlas_w = cur_w;
            im->scene_atlas_h = cur_h;
        }
        if (built_w && built_h && *built_w > 0u && *built_h > 0u &&
            (*built_w != cur_w || *built_h != cur_h)) {
            wui_tk_font_rescale_glyph_uvs(
                sl->instances, sl->instance_count,
                *built_w, *built_h, cur_w, cur_h);
            *built_w = cur_w;
            *built_h = cur_h;
        }
    }
    return wui_tk_slice_commit(im->scene, sl);
}

static void imm_ctx_rescale_frame_slices(struct wui_tk_imm_impl *im) {
    uint32_t cur_w = 0u;
    uint32_t cur_h = 0u;
    wui_tk_imm_i_current_atlas_dims(&cur_w, &cur_h);
    if (cur_w == 0u || cur_h == 0u) {
        return;
    }
    if (im->scene && im->scene_atlas_w > 0u && im->scene_atlas_h > 0u &&
        (im->scene_atlas_w != cur_w || im->scene_atlas_h != cur_h)) {
        wui_tk_font_rescale_glyph_uvs(
            im->scene->instances, im->scene->instance_count,
            im->scene_atlas_w, im->scene_atlas_h, cur_w, cur_h);
        im->scene_atlas_w = cur_w;
        im->scene_atlas_h = cur_h;
    }
    if (cur_w == im->frame_atlas_w && cur_h == im->frame_atlas_h) {
        return;
    }
    for (uint32_t i = 0u; i < im->slice_cache_count; i++) {
        imm_slice_cache_entry *ce = im->slice_cache[i];
        if (ce->last_used_frame != im->frame_index) {
            continue;
        }
        if (ce->built_atlas_w > 0u && ce->built_atlas_h > 0u &&
            (ce->built_atlas_w != cur_w || ce->built_atlas_h != cur_h)) {
            wui_tk_font_rescale_glyph_uvs(
                ce->slice.instances, ce->slice.instance_count,
                ce->built_atlas_w, ce->built_atlas_h, cur_w, cur_h);
            ce->built_atlas_w = cur_w;
            ce->built_atlas_h = cur_h;
        }
    }
    for (uint32_t i = 0u; i < im->ordered_slice_count; i++) {
        imm_ordered_slice_meta *m = &im->ordered_meta[i];
        if (m->cache_entry != NULL || !m->mutable_slice) {
            continue;
        }
        if (m->built_atlas_w > 0u && m->built_atlas_h > 0u &&
            (m->built_atlas_w != cur_w || m->built_atlas_h != cur_h)) {
            wui_tk_font_rescale_glyph_uvs(
                m->mutable_slice->instances, m->mutable_slice->instance_count,
                m->built_atlas_w, m->built_atlas_h, cur_w, cur_h);
            m->built_atlas_w = cur_w;
            m->built_atlas_h = cur_h;
        }
    }
    if (im->open_combo_id != 0u && im->combo_atlas_w > 0u && im->combo_atlas_h > 0u &&
        (im->combo_atlas_w != cur_w || im->combo_atlas_h != cur_h)) {
        wui_tk_font_rescale_glyph_uvs(
            im->combo_slice.instances, im->combo_slice.instance_count,
            im->combo_atlas_w, im->combo_atlas_h, cur_w, cur_h);
        im->combo_atlas_w = cur_w;
        im->combo_atlas_h = cur_h;
    }
    im->frame_atlas_w = cur_w;
    im->frame_atlas_h = cur_h;
}

/* Records an overlay slice for the EndFrame commit. Returns false when the
 * deferral list cannot grow, so the caller commits the slice immediately. */
static bool imm_ctx_defer_overlay(
    struct wui_tk_imm_impl *im,
    imm_slice_cache_entry *ce,
    uint8_t overlay_depth) {
    if (!WUI_TK_GROW(im->deferred_overlays, im->deferred_overlay_cap,
                     im->deferred_overlay_count + 1u)) {
        return false;
    }
    uint32_t meta_index = im->ordered_slice_count > 0u ? im->ordered_slice_count - 1u : 0u;
    im->deferred_overlays[im->deferred_overlay_count++] = (imm_deferred_overlay){
        .entry = ce,
        .meta_index = meta_index,
        .overlay_depth = overlay_depth,
        .seq = im->overlay_seq++,
    };
    return true;
}

/* Commits the overlay slices that EndSlice deferred, after every base slice:
 * nesting depth first, then EndSlice order, so a popup paints above the
 * workspace slices and a submenu above its menu. The combo, tooltip, and drag
 * preview commit after this and stay on top. Rebases the slice's global clip
 * and transform bases, which EndSlice could only estimate. */
static void imm_ctx_commit_deferred_overlays(struct wui_tk_imm_impl *im) {
    if (!im->scene) {
        im->deferred_overlay_count = 0u;
        return;
    }
    for (uint32_t i = 1u; i < im->deferred_overlay_count; i++) {
        imm_deferred_overlay v = im->deferred_overlays[i];
        uint32_t j = i;
        while (j > 0u &&
               (im->deferred_overlays[j - 1u].overlay_depth > v.overlay_depth ||
                (im->deferred_overlays[j - 1u].overlay_depth == v.overlay_depth &&
                 im->deferred_overlays[j - 1u].seq > v.seq))) {
            im->deferred_overlays[j] = im->deferred_overlays[j - 1u];
            j--;
        }
        im->deferred_overlays[j] = v;
    }
    for (uint32_t i = 0u; i < im->deferred_overlay_count; i++) {
        imm_deferred_overlay *d = &im->deferred_overlays[i];
        imm_slice_cache_entry *ce = d->entry;
        if (d->meta_index < im->ordered_slice_count) {
            imm_ordered_slice_meta *m = &im->ordered_meta[d->meta_index];
            m->global_clip_base = (im->scene->clip_count > 0u) ? im->scene->clip_count : 1u;
            m->global_xform_base = (im->scene->xform_count > 0u) ? im->scene->xform_count : 1u;
            ce->global_clip_base = m->global_clip_base;
            ce->global_xform_base = m->global_xform_base;
        }
        (void)imm_ctx_commit_slice_to_scene(
            im, &ce->slice, &ce->built_atlas_w, &ce->built_atlas_h);
    }
    im->deferred_overlay_count = 0u;
}

static void imm_ctx_resolve_hit_test(struct wui_tk_imm_impl *im) {
    wui_tk_id next_hover = 0u;
    wui_tk_cursor next_cursor = WUI_TK_CURSOR_ARROW;
    /* A press that did not land on a widget keeps hover clear while the button
     * is held, so moving the pointer over controls does not hover them until
     * release. The press frame itself resolves hover, because that is when the
     * press claims the widget under the pointer as active. */
    bool hold_suppresses_hover = im->input.mouse_down[WUI_TK_MOUSE_LEFT] != 0u &&
                                 im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] == 0u &&
                                 im->active_id == 0u;

    if (!hold_suppresses_hover) {
        for (int pass = 0; pass < 2 && next_hover == 0u; pass++) {
            uint8_t want_overlay = (pass == 0) ? 1u : 0u;
            for (uint32_t i = im->prev_hit_count; i > 0u; i--) {
                const imm_hit_entry *e = &im->prev_hits[i - 1u];
                if (e->is_overlay != want_overlay) {
                    continue;
                }
                wui_tk_rect2f clip = wui_tk_clip_rect_to_rect2f(e->clip);
                if (!wui_tk_rect2f_contains(clip, im->input.mouse_pos)) {
                    continue;
                }
                wui_tk_vec2f local_pt = wui_tk_xform_inverse_apply(e->xform, im->input.mouse_pos);
                if (wui_tk_rect2f_contains(e->rect, local_pt)) {
                    next_hover = e->id;
                    if (!e->disabled) {
                        next_cursor = e->cursor;
                    }
                    break;
                }
            }
        }
    }

    if (next_hover != im->hovered_id) {
        im->hover_start_ms = im->input.now_ms;
    }
    im->hovered_id = next_hover;
    if (next_hover != 0u && im->active_id == 0u) {
        im->requested_cursor = next_cursor;
    }
}

static void imm_ctx_init_builder_frame(
    struct wui_tk_imm_impl *im,
    imm_builder_frame *bf,
    wui_tk_slice *sl,
    imm_slice_cache_entry *ce,
    wui_tk_rect2f bounds,
    bool owns_slice,
    bool is_overlay) {
    memset(bf, 0, sizeof(*bf));
    bf->slice = sl;
    bf->cache_entry = ce;
    bf->bounds = bounds;
    float pad_x = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.frame_padding_x));
    float pad_y = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.frame_padding_y));
    bf->cursor = wui_tk_vec2f_make(bounds.x + pad_x, bounds.y + pad_y);
    bf->prev_item_start = bf->cursor;
    bf->prev_item_max_x = bf->cursor.x;
    bf->row_max_y = bf->cursor.y;
    bf->prev_row_max_y = bf->cursor.y;
    bf->content_max_x = bf->cursor.x;
    bf->content_max_y = bf->cursor.y;
    bf->spacing = wui_tk_vec2f_make(
        wui_tk_imm_i_px(im, 8.0f),
        wui_tk_imm_i_px(im, 6.0f));
    bf->font_role = WUI_TK_FONT_REGULAR;
    bf->unscaled_font_size = im->metrics.body_size > 0.0f ? im->metrics.body_size : 13.0f;
    bf->owns_slice = owns_slice ? 1u : 0u;
    bf->is_overlay = is_overlay ? 1u : 0u;
    bf->overlay_depth = is_overlay && im->popup_build_depth > 0u
        ? (uint8_t)(im->popup_build_depth - 1u)
        : 0u;
    bf->id_base = im->id_stack_count;
    bf->disabled_base = im->disabled_stack_count;
    bf->padding_base = im->padding_stack_count;
    bf->spacing_base = im->spacing_stack_count;
    bf->font_base = im->font_stack_count;
    wui_tk_imm_i_current_atlas_dims(&bf->entry_atlas_w, &bf->entry_atlas_h);
}

wui_tk_status wui_tk_imm_init(
    wui_tk_imm_ctx *ctx,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics) {
    if (!ctx) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (ctx->impl) {
        wui_tk_imm_destroy(ctx);
    }
    struct wui_tk_imm_impl *im = (struct wui_tk_imm_impl *)calloc(1u, sizeof(*im));
    if (!im) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_status st = wui_tk_frame_arenas_init(&im->frame_arenas, 8u * 1024u);
    if (st != WUI_TK_OK) {
        free(im);
        return st;
    }
    wui_tk_anim_table_init(&im->anims);
    im->palette = palette ? *palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
    im->metrics = (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f)
        ? *metrics
        : wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);
    (void)wui_tk_font_shared_system();
    im->display_size = wui_tk_vec2f_make(1280.0f, 800.0f);
    im->device_pixel_ratio = 1.0f;
    im->viewport_id = 1u;
    im->motion_preset = WUI_TK_MOTION_SNAPPY;
    im->dt_seconds = 1.0f / 60.0f;
    im->requested_cursor = WUI_TK_CURSOR_ARROW;
    ctx->impl = im;
    return WUI_TK_OK;
}

void wui_tk_imm_destroy(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (g_imm_current_ctx == ctx) {
        g_imm_current_ctx = NULL;
    }
    for (uint32_t i = 0u; i < im->slice_cache_count; i++) {
        free(im->slice_cache[i]->name);
        wui_tk_slice_destroy(&im->slice_cache[i]->slice);
        free(im->slice_cache[i]->hits);
        free(im->slice_cache[i]->audits);
        free(im->slice_cache[i]);
    }
    free(im->slice_cache);
    free(im->builders);
    free(im->id_stack);
    free(im->disabled_stack);
    free(im->padding_stack);
    free(im->spacing_stack);
    free(im->font_stack);
    free(im->child_stack);
    free(im->tab_stack);
    free(im->card_stack);
    free(im->popups);
    free(im->ordered_slices);
    free(im->ordered_meta);
    free(im->prev_hits);
    free(im->deferred);
    free(im->deferred_overlays);
    free(im->waveform_peaks);
    free(im->waveform_cache);
    for (uint32_t i = 0u; i < im->text_field_count; i++) {
        for (uint32_t u = 0u; u < im->text_fields[i].undo_count; u++) {
            free(im->text_fields[i].undo_bufs[u]);
        }
    }
    free(im->text_fields);
    free(im->scrubs);
    free(im->scrolls);
    free(im->bools);
    free(im->tabs);
    free(im->splitters);
    free(im->internal_clip);
    free(im->drag_type_buf);
    free(im->drag_data_buf);
    free(im->drag_label_buf);
    if (im->ellipsize_cache) {
        for (size_t i = 0u; i < IMM_ELLIPSIZE_CACHE_CAP; i++) {
            free(im->ellipsize_cache[i].input);
            free(im->ellipsize_cache[i].output);
        }
        free(im->ellipsize_cache);
    }
    wui_tk_anim_table_destroy(&im->anims);
    wui_tk_slice_destroy(&im->owned_frame_slice);
    wui_tk_slice_destroy(&im->combo_slice);
    wui_tk_slice_destroy(&im->tooltip_slice);
    wui_tk_slice_destroy(&im->drag_preview_slice);
    wui_tk_frame_arenas_destroy(&im->frame_arenas);
    free(im);
    ctx->impl = NULL;
}

void wui_tk_imm_set_palette(wui_tk_imm_ctx *ctx, const wui_tk_palette *palette) {
    if (!ctx || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    ctx->impl->palette = palette ? *palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
    for (uint32_t i = 0u; i < ctx->impl->slice_cache_count; i++) {
        ctx->impl->slice_cache[i]->slice.dirty = 1u;
    }
}

wui_tk_palette wui_tk_imm_palette(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return wui_tk_theme_get();
    }
    return ctx->impl->palette;
}

void wui_tk_imm_set_metrics(wui_tk_imm_ctx *ctx, const wui_tk_metrics *metrics) {
    if (!ctx || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    ctx->impl->metrics = (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f)
        ? *metrics
        : wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);
    for (uint32_t i = 0u; i < ctx->impl->slice_cache_count; i++) {
        ctx->impl->slice_cache[i]->slice.dirty = 1u;
    }
}

wui_tk_metrics wui_tk_imm_metrics(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return wui_tk_theme_metrics();
    }
    return ctx->impl->metrics;
}

void wui_tk_imm_set_clipboard(wui_tk_imm_ctx *ctx, const wui_tk_imm_clipboard_hooks *hooks) {
    if (!ctx || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    if (hooks) {
        ctx->impl->clipboard = *hooks;
    } else {
        memset(&ctx->impl->clipboard, 0, sizeof(ctx->impl->clipboard));
    }
}

void wui_tk_imm_set_viewport_id(wui_tk_imm_ctx *ctx, uint32_t viewport_id) {
    if (ctx && wui_tk_imm_i_ensure_init(ctx) == WUI_TK_OK) {
        ctx->impl->viewport_id = viewport_id;
    }
}

void wui_tk_imm_set_display_size(wui_tk_imm_ctx *ctx, wui_tk_vec2f logical_size, float dpr) {
    if (!ctx || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    ctx->impl->display_size = logical_size;
    ctx->impl->device_pixel_ratio = dpr > 0.0f ? dpr : 1.0f;
    wui_tk_font_system *sys = wui_tk_font_shared_system();
    if (sys) {
        wui_tk_font_system_set_dpr(sys, ctx->impl->device_pixel_ratio);
    }
}

wui_tk_vec2f wui_tk_imm_display_size(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return wui_tk_vec2f_make(1280.0f, 800.0f);
    }
    return ctx->impl->display_size;
}

float wui_tk_imm_device_pixel_ratio(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return 1.0f;
    }
    return ctx->impl->device_pixel_ratio;
}

void wui_tk_imm_set_motion_preset(wui_tk_imm_ctx *ctx, wui_tk_motion_preset preset) {
    if (ctx && wui_tk_imm_i_ensure_init(ctx) == WUI_TK_OK) {
        ctx->impl->motion_preset = preset;
    }
}

wui_tk_motion_preset wui_tk_imm_motion_preset(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return WUI_TK_MOTION_SNAPPY;
    }
    if (ctx->impl->script_force_motion_off) {
        return WUI_TK_MOTION_OFF;
    }
    return ctx->impl->motion_preset;
}

void wui_tk_imm_set_script_force_motion_off(wui_tk_imm_ctx *ctx, bool force_off) {
    if (ctx && wui_tk_imm_i_ensure_init(ctx) == WUI_TK_OK) {
        ctx->impl->script_force_motion_off = force_off ? 1u : 0u;
    }
}

wui_tk_status wui_tk_imm_begin_frame(
    wui_tk_imm_ctx *ctx,
    wui_tk_scene *scene,
    wui_tk_rect2f viewport,
    const wui_tk_imm_input *input) {
    wui_tk_status st = wui_tk_imm_i_ensure_init(ctx);
    if (st != WUI_TK_OK) {
        return st;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_font_shared_begin_frame(0.0f);

    im->arena = wui_tk_frame_arenas_begin(&im->frame_arenas, im->frame_index++);
    if (!im->arena) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    im->scene = scene;
    im->viewport = viewport;
    if (viewport.width > 0.0f && viewport.height > 0.0f) {
        im->display_size = wui_tk_vec2f_make(viewport.width, viewport.height);
    }

    if (input) {
        im->input = *input;
    } else {
        memset(&im->input, 0, sizeof(im->input));
        im->input.mouse_pos = wui_tk_vec2f_make(-10000.0f, -10000.0f);
    }

    if (im->input.dt_seconds > 0.0f && isfinite(im->input.dt_seconds)) {
        im->dt_seconds = im->input.dt_seconds;
    } else if (im->prev_now_ms > 0u && im->input.now_ms > im->prev_now_ms) {
        im->dt_seconds = (float)(im->input.now_ms - im->prev_now_ms) * 0.001f;
    } else {
        im->dt_seconds = 1.0f / 60.0f;
    }
    if (im->dt_seconds > 0.1f) {
        im->dt_seconds = 0.1f;
    }
    im->prev_now_ms = im->input.now_ms;

    if (scene) {
        st = wui_tk_scene_reset(scene, viewport);
        if (st != WUI_TK_OK) {
            return st;
        }
    }

    im->ordered_slice_count = 0u;
    im->builder_depth = 0u;
    im->id_stack_count = 0u;
    im->disabled_stack_count = 0u;
    im->padding_stack_count = 0u;
    im->spacing_stack_count = 0u;
    im->font_stack_count = 0u;
    im->child_depth = 0u;
    im->tab_depth = 0u;
    im->card_depth = 0u;
    wui_tk_imm_i_current_atlas_dims(&im->frame_atlas_w, &im->frame_atlas_h);
    im->scene_atlas_w = im->frame_atlas_w;
    im->scene_atlas_h = im->frame_atlas_h;
    im->combo_atlas_w = 0u;
    im->combo_atlas_h = 0u;
    im->hits = NULL;
    im->hit_count = 0u;
    im->hit_cap = 0u;
    im->audits = NULL;
    im->audit_count = 0u;
    im->audit_cap = 0u;
    im->deferred_count = 0u;

    im->requested_cursor = WUI_TK_CURSOR_ARROW;
    im->tooltip_text = wui_tk_str_from(NULL, 0u);
    im->hover_delay_pending = 0u;
    im->combo_recording = 0u;
    im->combo_opened_this_frame = 0u;
    im->wheel_consumed_this_frame = 0u;
    im->popup_build_depth = 0u;
    im->deferred_overlay_count = 0u;
    im->had_popup_at_frame_start = im->popup_count > 0u ? 1u : 0u;
    for (uint32_t p = 0u; p < im->popup_count; p++) {
        im->popups[p].drawn_this_frame = false;
        im->popups[p].opened_this_frame = 0u;
    }
    im->in_frame = 1u;

    wui_tk_motion_preset eff_motion = wui_tk_imm_motion_preset(ctx);
    wui_tk_anim_table_begin_frame(&im->anims, im->frame_index - 1u, im->input.now_ms, eff_motion);
    if ((im->frame_index % 120u) == 0u) {
        wui_tk_anim_table_prune_stale(&im->anims, 600u);
    }

    im->any_spring_active = 0u;
    for (uint32_t i = 0u; i < im->scroll_count; i++) {
        bool sy = wui_tk_spring_step_preset(&im->scrolls[i].scroll_y, eff_motion, false, im->dt_seconds, 0.25f);
        bool sx = wui_tk_spring_step_preset(&im->scrolls[i].scroll_x, eff_motion, false, im->dt_seconds, 0.25f);
        if (sy || sx) {
            im->any_spring_active = 1u;
        }
    }

    im->prev_active_id = im->active_id;
    im->prev_active_edited = im->active_edited;
    if (im->active_id != 0u && im->input.mouse_down[WUI_TK_MOUSE_LEFT] == 0u) {
        im->active_id = 0u;
        im->active_edited = 0u;
    }
    im->prev_hovered_id = im->hovered_id;

    imm_ctx_resolve_hit_test(im);

    if (im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
        if (im->hovered_id != im->focused_field_id) {
            im->focused_field_id = 0u;
        }
        if (im->hovered_id != 0u && im->active_id == 0u) {
            im->active_id = im->hovered_id;
            im->active_edited = 0u;
        }
    }

    im->frame_start_focused_field_id = im->focused_field_id;
    im->frame_start_active_id = im->active_id;
    if (im->focused_field_id != im->prev_focused_field_id) {
        im->focused_field_edited = 0u;
    }

    return WUI_TK_OK;
}

wui_tk_status wui_tk_imm_begin_slice(
    wui_tk_imm_ctx *ctx,
    wui_tk_slice *slice,
    wui_tk_rect2f bounds) {
    if (!ctx || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->builder_depth >= IMM_MAX_SLICE_DEPTH) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (!im->arena) {
        im->arena = wui_tk_frame_arenas_begin(&im->frame_arenas, im->frame_index++);
        if (!im->arena) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }

    wui_tk_slice *target = slice ? slice : &im->owned_frame_slice;
    if (!WUI_TK_GROW(im->builders, im->builder_cap, im->builder_depth + 1u)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    /* Clear mutable_slice on earlier entries that reused the same uncached slice so
     * end_frame rescales only the final contents of that slice. */
    for (uint32_t i = 0u; i < im->ordered_slice_count; i++) {
        if (im->ordered_meta[i].mutable_slice == target) {
            im->ordered_meta[i].mutable_slice = NULL;
        }
    }
    wui_tk_status st = wui_tk_slice_reset(target, bounds);
    if (st != WUI_TK_OK) {
        return st;
    }
    target->theme_epoch = wui_tk_theme_epoch();
    target->font_epoch = imm_ctx_font_epoch();
    target->scale = im->metrics.scale;

    imm_builder_frame *bf = &im->builders[im->builder_depth++];
    bool is_ov = im->popup_build_depth > 0u;
    imm_ctx_init_builder_frame(im, bf, target, NULL, bounds, slice == NULL, is_ov);
    return WUI_TK_OK;
}

wui_tk_slice *wui_tk_imm_begin_named_slice(
    wui_tk_imm_ctx *ctx,
    wui_tk_str name,
    wui_tk_rect2f bounds,
    bool force_rebuild) {
    if (!ctx || wui_tk_str_is_empty(name) || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return NULL;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->builder_depth >= IMM_MAX_SLICE_DEPTH) {
        return NULL;
    }
    if (!im->arena) {
        im->arena = wui_tk_frame_arenas_begin(&im->frame_arenas, im->frame_index++);
        if (!im->arena) {
            return NULL;
        }
    }

    if (!WUI_TK_GROW(im->builders, im->builder_cap, im->builder_depth + 1u)) {
        return NULL;
    }

    imm_slice_cache_entry *ce = imm_ctx_get_or_add_slice_cache(im, name);
    if (!ce) {
        return NULL;
    }
    ce->last_used_frame = im->frame_index;

    uint64_t theme_ep = wui_tk_theme_epoch();
    uint64_t font_ep = imm_ctx_font_epoch();
    float scale = im->metrics.scale;
    bool valid = !force_rebuild &&
                 ce->slice.dirty == 0u &&
                 imm_ctx_rect_eq(ce->slice.bounds, bounds) &&
                 ce->slice.theme_epoch == theme_ep &&
                 ce->slice.font_epoch == font_ep &&
                 fabsf(ce->slice.scale - scale) < 1e-4f;

    if (!valid) {
        if (wui_tk_slice_reset(&ce->slice, bounds) != WUI_TK_OK) {
            return NULL;
        }
        ce->hit_count = 0u;
        ce->audit_count = 0u;
        ce->built_atlas_w = 0u;
        ce->built_atlas_h = 0u;
        ce->slice.bounds = bounds;
        ce->slice.theme_epoch = theme_ep;
        ce->slice.font_epoch = font_ep;
        ce->slice.scale = scale;
        ce->slice.dirty = 1u;
    }

    imm_builder_frame *bf = &im->builders[im->builder_depth++];
    bool is_ov = im->popup_build_depth > 0u ||
                 (name.len >= 9u && memcmp(name.data, "##Popup_", 8u) == 0);
    imm_ctx_init_builder_frame(im, bf, &ce->slice, ce, bounds, false, is_ov);
    return &ce->slice;
}

wui_tk_status wui_tk_imm_end_slice(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->builder_depth == 0u) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_builder_frame *bf = &im->builders[im->builder_depth - 1u];
    wui_tk_slice *sl = bf->slice;
    imm_slice_cache_entry *ce = bf->cache_entry;
    bool is_overlay = bf->is_overlay != 0u;
    uint8_t overlay_depth = bf->overlay_depth;
    uint32_t entry_w = bf->entry_atlas_w;
    uint32_t entry_h = bf->entry_atlas_h;
    wui_tk_imm_i_rewind_builder_stacks(im, bf);
    im->builder_depth--;
    wui_tk_imm_i_rescale_outer_builders(im, sl, entry_w, entry_h);

    if (ce) {
        if (sl->dirty != 0u || ce->built_atlas_w == 0u || ce->built_atlas_h == 0u) {
            wui_tk_imm_i_current_atlas_dims(&ce->built_atlas_w, &ce->built_atlas_h);
        }
        sl->dirty = 0u;
        uint32_t clip_base = 0u;
        uint32_t xform_base = 0u;
        if (im->scene) {
            clip_base = (im->scene->clip_count > 0u) ? im->scene->clip_count : 1u;
            xform_base = (im->scene->xform_count > 0u) ? im->scene->xform_count : 1u;
        }
        ce->global_clip_base = clip_base;
        ce->global_xform_base = xform_base;
        imm_ctx_push_ordered_slice(
            im, sl, ce,
            wui_tk_str_from(ce->name, ce->name_len),
            clip_base, xform_base, ce->built_atlas_w, ce->built_atlas_h);
        if (im->scene) {
            /* Overlay slices defer to EndFrame, so every base slice paints
             * first and popups stack above them by nesting depth. */
            if (is_overlay && imm_ctx_defer_overlay(im, ce, overlay_depth)) {
                return WUI_TK_OK;
            }
            return imm_ctx_commit_slice_to_scene(im, sl, &ce->built_atlas_w, &ce->built_atlas_h);
        }
        return WUI_TK_OK;
    }

    if (sl) {
        uint32_t cur_w = 0u;
        uint32_t cur_h = 0u;
        wui_tk_imm_i_current_atlas_dims(&cur_w, &cur_h);
        imm_ctx_push_ordered_slice(
            im, sl, NULL, wui_tk_str_from(NULL, 0u), 0u, 0u, cur_w, cur_h);
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_imm_commit_slice(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->builder_depth == 0u) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_builder_frame *bf = &im->builders[im->builder_depth - 1u];
    wui_tk_slice *sl = bf->slice;
    bool had_cache = (bf->cache_entry != NULL);

    wui_tk_status st = wui_tk_imm_end_slice(ctx);
    if (st != WUI_TK_OK) {
        return st;
    }
    /* Cached slices already committed inside wui_tk_imm_end_slice(). */
    if (!had_cache && im->scene && sl) {
        uint32_t clip_base = (im->scene->clip_count > 0u) ? im->scene->clip_count : 1u;
        uint32_t xform_base = (im->scene->xform_count > 0u) ? im->scene->xform_count : 1u;
        uint32_t *bw = NULL;
        uint32_t *bh = NULL;
        if (im->ordered_slice_count > 0u) {
            imm_ordered_slice_meta *m = &im->ordered_meta[im->ordered_slice_count - 1u];
            if (m->slice == sl) {
                m->global_clip_base = clip_base;
                m->global_xform_base = xform_base;
                bw = &m->built_atlas_w;
                bh = &m->built_atlas_h;
            }
        }
        st = imm_ctx_commit_slice_to_scene(im, sl, bw, bh);
    }
    return st;
}

const wui_tk_slice *wui_tk_imm_find_slice(const wui_tk_imm_ctx *ctx, wui_tk_str name) {
    if (!ctx || !ctx->impl || wui_tk_str_is_empty(name)) {
        return NULL;
    }
    const struct wui_tk_imm_impl *im = ctx->impl;
    for (uint32_t i = 0u; i < im->slice_cache_count; i++) {
        const imm_slice_cache_entry *ce = im->slice_cache[i];
        if (ce->name_len == name.len &&
            (name.len == 0u || memcmp(ce->name, name.data, name.len) == 0)) {
            return &ce->slice;
        }
    }
    return NULL;
}

const wui_tk_slice *const *wui_tk_imm_ordered_slices(
    const wui_tk_imm_ctx *ctx,
    size_t *out_count) {
    if (out_count) *out_count = 0u;
    if (!ctx || !ctx->impl) {
        return NULL;
    }
    if (out_count) *out_count = ctx->impl->ordered_slice_count;
    return ctx->impl->ordered_slices;
}

bool wui_tk_imm_slice_info(
    const wui_tk_imm_ctx *ctx,
    const wui_tk_slice *slice,
    wui_tk_imm_slice_meta *out_meta) {
    if (out_meta) {
        memset(out_meta, 0, sizeof(*out_meta));
    }
    if (!ctx || !ctx->impl || !slice || !out_meta) {
        return false;
    }
    const struct wui_tk_imm_impl *im = ctx->impl;
    for (uint32_t i = im->ordered_slice_count; i > 0u; i--) {
        const imm_ordered_slice_meta *m = &im->ordered_meta[i - 1u];
        if (m->slice == slice) {
            out_meta->name = m->name;
            out_meta->global_clip_base = m->global_clip_base;
            out_meta->global_xform_base = m->global_xform_base;
            return true;
        }
    }
    for (uint32_t i = 0u; i < im->slice_cache_count; i++) {
        const imm_slice_cache_entry *ce = im->slice_cache[i];
        if (&ce->slice == slice) {
            out_meta->name = wui_tk_str_from(ce->name, ce->name_len);
            out_meta->global_clip_base = ce->global_clip_base;
            out_meta->global_xform_base = ce->global_xform_base;
            return true;
        }
    }
    return false;
}

wui_tk_status wui_tk_imm_end_frame(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->builder_depth > 0u) {
        imm_builder_frame *bf = &im->builders[im->builder_depth - 1u];
        if (bf->owns_slice && bf->slice && im->scene) {
            (void)wui_tk_imm_commit_slice(ctx);
        } else {
            (void)wui_tk_imm_end_slice(ctx);
        }
    }

    imm_ctx_rescale_frame_slices(im);
    imm_ctx_commit_deferred_overlays(im);

    if (im->open_combo_id != 0u && im->scene && im->combo_slice.op_count > 0u) {
        (void)imm_ctx_commit_slice_to_scene(
            im, &im->combo_slice, &im->combo_atlas_w, &im->combo_atlas_h);
    }

    /* Prune popups not drawn during the frame (unless newly opened via OpenPopup). */
    uint32_t keep_pop = 0u;
    for (uint32_t i = 0u; i < im->popup_count; i++) {
        if (im->popups[i].drawn_this_frame) {
            if (keep_pop != i) {
                im->popups[keep_pop] = im->popups[i];
            }
            keep_pop++;
        }
    }
    im->popup_count = keep_pop;

    if (!wui_tk_str_is_empty(im->tooltip_text) && im->scene) {
        float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.small_size));
        float pad_x = wui_tk_imm_i_px(im, 8.0f);
        float pad_y = wui_tk_imm_i_px(im, 5.0f);
        float max_wrap = wui_tk_imm_i_px(im, 320.0f);
        wui_tk_vec2f sz = wui_tk_ui_measure_text(
            WUI_TK_FONT_REGULAR, font_px, im->tooltip_text, max_wrap);
        float tip_w = sz.x + pad_x * 2.0f;
        float tip_h = sz.y + pad_y * 2.0f;
        float tip_x = wui_tk_clamp_f(
            im->tooltip_pos.x + wui_tk_imm_i_px(im, 12.0f),
            im->viewport.x + 4.0f,
            wui_tk_max_f(im->viewport.x + 4.0f, im->viewport.x + im->viewport.width - tip_w - 4.0f));
        float tip_y = wui_tk_clamp_f(
            im->tooltip_pos.y + wui_tk_imm_i_px(im, 16.0f),
            im->viewport.y + 4.0f,
            wui_tk_max_f(im->viewport.y + 4.0f, im->viewport.y + im->viewport.height - tip_h - 4.0f));
        wui_tk_rect2f tip_rect = wui_tk_rect2f_make(tip_x, tip_y, tip_w, tip_h);
        if (wui_tk_slice_reset(&im->tooltip_slice, tip_rect) == WUI_TK_OK) {
            if (wui_tk_paint_tooltip(&im->tooltip_slice, &im->palette, &im->metrics,
                                     tip_rect, im->tooltip_text) == WUI_TK_OK) {
                (void)imm_ctx_commit_slice_to_scene(im, &im->tooltip_slice, NULL, NULL);
            }
        }
    }

    if (im->drag_drop.active != 0u && im->scene &&
        !wui_tk_str_is_empty(im->drag_drop.preview_label) &&
        im->input.mouse_pos.x > -5000.0f) {
        float px = wui_tk_imm_i_px(im, 8.0f);
        float py = wui_tk_imm_i_px(im, 4.0f);
        float fsz = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.small_size));
        wui_tk_vec2f tsz = wui_tk_ui_measure_text(
            WUI_TK_FONT_REGULAR, fsz, im->drag_drop.preview_label, 0.0f);
        wui_tk_rect2f prect = wui_tk_rect2f_make(
            im->input.mouse_pos.x + wui_tk_imm_i_px(im, 14.0f),
            im->input.mouse_pos.y + wui_tk_imm_i_px(im, 14.0f),
            tsz.x + px * 2.0f,
            wui_tk_max_f(wui_tk_metrics_frame_height(&im->metrics), tsz.y + py * 2.0f));
        if (wui_tk_slice_reset(&im->drag_preview_slice, prect) == WUI_TK_OK) {
            (void)wui_tk_slice_add_rect(
                &im->drag_preview_slice, prect,
                wui_tk_color_with_alpha(im->palette.surface_raised, 0.94f),
                wui_tk_imm_i_px(im, 4.0f), im->palette.accent, 1.0f, WUI_TK_CORNER_ALL);
            (void)wui_tk_paint_aligned_text(
                &im->drag_preview_slice, &im->metrics, prect,
                im->drag_drop.preview_label, WUI_TK_FONT_REGULAR, fsz, im->palette.text_primary, true);
            (void)imm_ctx_commit_slice_to_scene(im, &im->drag_preview_slice, NULL, NULL);
        }
    }

    imm_ctx_rescale_frame_slices(im);

    /* Rebuild prev_hits snapshot from cached slices (preserving layer order) and anonymous hits. */
    im->prev_hit_count = 0u;
    uint64_t total_hits = (uint64_t)im->hit_count;
    for (uint32_t s = 0u; s < im->slice_cache_count; s++) {
        const imm_slice_cache_entry *ce = im->slice_cache[s];
        if (ce->last_used_frame != im->frame_index) continue;
        total_hits += (uint64_t)ce->hit_count;
    }
    if (total_hits > 0u && total_hits <= (uint64_t)UINT32_MAX &&
        WUI_TK_GROW(im->prev_hits, im->prev_hit_cap, (uint32_t)total_hits)) {
        for (uint32_t s = 0u; s < im->slice_cache_count; s++) {
            const imm_slice_cache_entry *ce = im->slice_cache[s];
            if (ce->last_used_frame != im->frame_index || ce->hit_count == 0u) continue;
            memcpy(im->prev_hits + im->prev_hit_count, ce->hits,
                   (size_t)ce->hit_count * sizeof(imm_hit_entry));
            im->prev_hit_count += ce->hit_count;
        }
        if (im->hit_count > 0u) {
            memcpy(im->prev_hits + im->prev_hit_count, im->hits,
                   (size_t)im->hit_count * sizeof(imm_hit_entry));
            im->prev_hit_count += im->hit_count;
        }
    }

    /* Close popups on outside left click or Escape key, keeping any popup opened during this frame. */
    if (im->popup_count > 0u) {
        bool esc_pressed = false;
        for (size_t i = 0u; i < im->input.keys_pressed_count; i++) {
            if (im->input.keys_pressed[i].keycode == WUI_TK_KEY_ESCAPE) {
                esc_pressed = true;
                break;
            }
        }
        if (esc_pressed) {
            im->popup_count--;
        } else if (im->had_popup_at_frame_start != 0u &&
                   im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
            uint32_t deepest = im->popup_count;
            for (uint32_t p = 0u; p < im->popup_count; p++) {
                if (wui_tk_rect2f_contains(im->popups[p].last_bounds, im->input.mouse_pos)) {
                    deepest = p;
                }
            }
            uint32_t next_count = (deepest == im->popup_count) ? 0u : (deepest + 1u);
            uint32_t min_keep = 0u;
            for (uint32_t p = 0u; p < im->popup_count; p++) {
                if (im->popups[p].opened_this_frame != 0u) {
                    min_keep = p + 1u;
                }
            }
            if (next_count < min_keep) {
                next_count = min_keep;
            }
            im->popup_count = next_count;
        }
    }
    for (uint32_t p = 0u; p < im->popup_count; p++) {
        im->popups[p].opened_this_frame = 0u;
    }

    if (im->open_combo_id != 0u && !im->combo_opened_this_frame &&
        im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
        bool hit_overlay = false;
        for (uint32_t i = 0u; i < im->prev_hit_count; i++) {
            if (im->prev_hits[i].is_overlay != 0u &&
                wui_tk_rect2f_contains(im->prev_hits[i].rect, im->input.mouse_pos)) {
                hit_overlay = true;
                break;
            }
        }
        if (!hit_overlay) {
            im->open_combo_id = 0u;
        }
    }

    /* Keep single-frame backward compat while resolving hover from just-finished hits as well. */
    if (im->prev_hit_count > 0u) {
        imm_ctx_resolve_hit_test(im);
    }

    if (im->drag_drop.active != 0u &&
        (im->drag_drop.delivered != 0u || im->input.mouse_down[WUI_TK_MOUSE_LEFT] == 0u)) {
        memset(&im->drag_drop, 0, sizeof(im->drag_drop));
    }

    im->prev_mouse_pos = im->input.mouse_pos;
    im->in_frame = 0u;

    /* Run deferred actions AFTER all slices and hit resolution complete. */
    uint32_t dcount = im->deferred_count;
    im->deferred_count = 0u;
    for (uint32_t i = 0u; i < dcount; i++) {
        if (im->deferred[i].fn) {
            im->deferred[i].fn(im->deferred[i].userdata);
        }
    }

    im->prev_focused_field_id = im->focused_field_id;
    im->prev_focused_field_edited = (im->focused_field_id != 0u) ? im->focused_field_edited : 0u;
    return WUI_TK_OK;
}

bool wui_tk_imm_begin_child(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_vec2f size,
    bool padded,
    bool scrollable) {
    imm_builder_frame *parent = wui_tk_imm_i_active_builder(ctx);
    if (!parent || ctx->impl->builder_depth >= IMM_MAX_SLICE_DEPTH ||
        ctx->impl->child_depth >= IMM_MAX_CHILD_DEPTH) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_vec2f avail = wui_tk_imm_content_region_avail(ctx);
    float w = size.x > 0.0f ? size.x : (size.x == 0.0f ? avail.x : wui_tk_max_f(1.0f, avail.x + size.x));
    float h = size.y > 0.0f ? size.y : (size.y == 0.0f ? avail.y : wui_tk_max_f(1.0f, avail.y + size.y));
    wui_tk_vec2f start = parent->cursor;
    wui_tk_rect2f outer = wui_tk_rect2f_make(start.x, start.y, wui_tk_max_f(1.0f, w), wui_tk_max_f(1.0f, h));

    wui_tk_id child_id = wui_tk_imm_i_resolve_id_b(im, parent, id);
    wui_tk_slice *parent_slice = parent->slice;
    imm_slice_cache_entry *parent_ce = parent->cache_entry;
    wui_tk_font_role parent_role = parent->font_role;
    float parent_fsz = parent->unscaled_font_size;
    wui_tk_vec2f parent_spacing = parent->spacing;
    wui_tk_vec2f parent_padding = parent->padding;
    bool parent_disabled = wui_tk_imm_i_is_disabled(parent);
    bool parent_overlay = parent->is_overlay != 0u;

    if (!WUI_TK_GROW(im->child_stack, im->child_stack_cap, im->child_depth + 1u) ||
        !WUI_TK_GROW(im->builders, im->builder_cap, im->builder_depth + 1u)) {
        return false;
    }

    im->child_stack[im->child_depth++] = (imm_child_scope){
        .id = child_id,
        .outer_rect = outer,
        .scrollable = scrollable,
        .padded = padded,
    };

    imm_builder_frame *child = &im->builders[im->builder_depth++];
    imm_ctx_init_builder_frame(
        im, child, parent_slice, parent_ce, outer, false, parent_overlay);
    child->font_role = parent_role;
    child->unscaled_font_size = parent_fsz;
    child->spacing = parent_spacing;
    if (parent_disabled) {
        child->disabled_count = 1u;
    }
    if (WUI_TK_GROW(im->id_stack, im->id_stack_cap, im->id_stack_count + 1u)) {
        im->id_stack[im->id_stack_count++] = child_id;
        child->id_depth = 1u;
    }

    if (padded) {
        float px = parent_padding.x > 0.0f ? parent_padding.x : wui_tk_imm_i_px(im, 12.0f);
        float py = parent_padding.y > 0.0f ? parent_padding.y : wui_tk_imm_i_px(im, 10.0f);
        child->padding = wui_tk_vec2f_make(px, py);
        child->cursor = wui_tk_vec2f_make(outer.x + px, outer.y + py);
    } else {
        child->padding = wui_tk_vec2f_make(0.0f, 0.0f);
        child->cursor = wui_tk_vec2f_make(outer.x, outer.y);
    }
    child->prev_item_start = child->cursor;
    child->prev_item_max_x = child->cursor.x;
    child->row_max_y = child->cursor.y;
    child->prev_row_max_y = child->cursor.y;
    child->content_max_x = child->cursor.x;
    child->content_max_y = child->cursor.y;

    wui_tk_rect2f cur_clip = wui_tk_imm_current_clip_rect(ctx);
    wui_tk_rect2f clipped = wui_tk_rect2f_intersect(outer, cur_clip);
    (void)wui_tk_slice_push_clip(child->slice, clipped, false);

    wui_tk_xform xf = (child->slice->current_xform_slot < child->slice->xform_count)
        ? child->slice->xforms[child->slice->current_xform_slot]
        : wui_tk_xform_identity();
    if (scrollable) {
        imm_scroll_entry *sc = wui_tk_imm_i_get_scroll_state(im, child_id);
        if (sc) {
            xf.dx -= wui_tk_imm_i_roundf(sc->scroll_x.position);
            xf.dy -= wui_tk_imm_i_roundf(sc->scroll_y.position);
        }
    }
    (void)wui_tk_slice_push_xform(child->slice, xf, false);
    return !wui_tk_rect2f_is_empty(clipped);
}

void wui_tk_imm_end_child(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->child_depth == 0u || ctx->impl->builder_depth < 2u) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_child_scope scope = im->child_stack[--im->child_depth];
    imm_builder_frame *child = &im->builders[im->builder_depth - 1u];
    wui_tk_slice *child_slice = child->slice;
    float child_content_max_y = child->content_max_y;
    float child_pad_y = child->padding.y;
    wui_tk_imm_i_rewind_builder_stacks(im, child);
    im->builder_depth--;
    imm_builder_frame *parent = &im->builders[im->builder_depth - 1u];

    (void)wui_tk_slice_pop_xform(child_slice);
    (void)wui_tk_slice_pop_clip(child_slice);

    if (scope.scrollable) {
        imm_scroll_entry *sc = wui_tk_imm_i_get_scroll_state(im, scope.id);
        if (sc) {
            float content_h = wui_tk_max_f(0.0f, child_content_max_y + child_pad_y - scope.outer_rect.y);
            sc->content_height = content_h;
            float view_h = scope.outer_rect.height;
            float max_scroll_y = wui_tk_max_f(0.0f, content_h - view_h);
            wui_tk_motion_preset mp = wui_tk_imm_motion_preset(ctx);

            if (!im->wheel_consumed_this_frame && im->input.wheel_y != 0.0f && max_scroll_y > 0.5f &&
                wui_tk_rect2f_contains(scope.outer_rect, im->input.mouse_pos) &&
                (im->popup_count == 0u || parent->is_overlay != 0u)) {
                float step_px = wui_tk_imm_i_px(im, 42.0f);
                float next_t = wui_tk_clamp_f(sc->scroll_y.target - im->input.wheel_y * step_px, 0.0f, max_scroll_y);
                wui_tk_spring_set_target(&sc->scroll_y, next_t);
                if (mp == WUI_TK_MOTION_OFF) {
                    wui_tk_spring_snap(&sc->scroll_y, next_t);
                } else {
                    im->any_spring_active = 1u;
                }
                im->wheel_consumed_this_frame = 1u;
            } else if (sc->scroll_y.target > max_scroll_y) {
                wui_tk_spring_set_target(&sc->scroll_y, max_scroll_y);
                if (mp == WUI_TK_MOTION_OFF) {
                    wui_tk_spring_snap(&sc->scroll_y, max_scroll_y);
                }
            }

            if (max_scroll_y > 1.0f && view_h > wui_tk_imm_i_px(im, 12.0f)) {
                float bw = wui_tk_imm_i_px(im, 6.0f);
                float mar = wui_tk_imm_i_px(im, 2.0f);
                float track_h = view_h - mar * 2.0f;
                float thumb_h = wui_tk_clamp_f(track_h * (view_h / content_h), wui_tk_imm_i_px(im, 16.0f), track_h);
                float t = wui_tk_clamp_f(sc->scroll_y.position / max_scroll_y, 0.0f, 1.0f);
                float thumb_y = scope.outer_rect.y + mar + (track_h - thumb_h) * t;
                wui_tk_rect2f thumb = wui_tk_rect2f_make(
                    scope.outer_rect.x + scope.outer_rect.width - bw - mar, thumb_y, bw, thumb_h);
                (void)wui_tk_slice_add_rect(
                    parent->slice, thumb, wui_tk_color_with_alpha(im->palette.surface_hover, 0.85f),
                    bw * 0.5f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
            }
        }
    }

    wui_tk_imm_i_submit_item_raw(im, parent, scope.outer_rect, 0u, WUI_TK_CURSOR_ARROW, true);
}

uint32_t wui_tk_imm_upload_waveform_peaks(
    wui_tk_imm_ctx *ctx,
    const void *cache_key,
    const float *normalized_samples,
    size_t sample_count) {
    if (!ctx || !ctx->impl || !normalized_samples || sample_count == 0u) {
        return 0u;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (cache_key != NULL) {
        for (uint32_t i = 0u; i < im->waveform_cache_count; i++) {
            if (im->waveform_cache[i].key == cache_key &&
                im->waveform_cache[i].count == (uint32_t)sample_count) {
                return im->waveform_cache[i].offset;
            }
        }
    }

    if ((uint64_t)im->waveform_peak_count + (uint64_t)sample_count > (16ull << 20)) {
        im->waveform_peak_count = 0u;
        im->waveform_cache_count = 0u;
        for (uint32_t i = 0u; i < im->slice_cache_count; i++) {
            im->slice_cache[i]->slice.dirty = 1u;
        }
    }

    uint32_t offset = im->waveform_peak_count;
    if (!WUI_TK_GROW(im->waveform_peaks, im->waveform_peak_cap, (uint32_t)(offset + sample_count))) {
        return 0u;
    }
    for (size_t i = 0u; i < sample_count; i++) {
        float c = wui_tk_clamp_f(fabsf(normalized_samples[i]), 0.0f, 1.0f);
        im->waveform_peaks[offset + i] = (uint16_t)(c * 65535.0f + 0.5f);
    }
    im->waveform_peak_count += (uint32_t)sample_count;

    if (cache_key != NULL &&
        WUI_TK_GROW(im->waveform_cache, im->waveform_cache_cap, im->waveform_cache_count + 1u)) {
        im->waveform_cache[im->waveform_cache_count++] = (imm_waveform_cache_entry){
            .key = cache_key,
            .offset = offset,
            .count = (uint32_t)sample_count,
        };
    }
    return offset;
}

const uint16_t *wui_tk_imm_waveform_peaks(const wui_tk_imm_ctx *ctx, size_t *out_count) {
    if (out_count) *out_count = 0u;
    if (!ctx || !ctx->impl) {
        return NULL;
    }
    if (out_count) *out_count = ctx->impl->waveform_peak_count;
    return ctx->impl->waveform_peaks;
}

void wui_tk_imm_begin_drag_drop_payload(
    wui_tk_imm_ctx *ctx,
    wui_tk_str type,
    const void *data,
    size_t bytes,
    wui_tk_str preview_label,
    wui_tk_id source_id) {
    if (!ctx || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (type.len + 1u > im->drag_type_cap) {
        char *nx = (char *)realloc(im->drag_type_buf, type.len + 1u);
        if (!nx) return;
        im->drag_type_buf = nx;
        im->drag_type_cap = type.len + 1u;
    }
    if (type.len > 0u && type.data) memcpy(im->drag_type_buf, type.data, type.len);
    im->drag_type_buf[type.len] = '\0';

    if (bytes > im->drag_data_cap) {
        uint8_t *nx = (uint8_t *)realloc(im->drag_data_buf, bytes > 0u ? bytes : 1u);
        if (!nx) return;
        im->drag_data_buf = nx;
        im->drag_data_cap = bytes;
    }
    if (bytes > 0u && data) memcpy(im->drag_data_buf, data, bytes);

    if (preview_label.len + 1u > im->drag_label_cap) {
        char *nx = (char *)realloc(im->drag_label_buf, preview_label.len + 1u);
        if (!nx) return;
        im->drag_label_buf = nx;
        im->drag_label_cap = preview_label.len + 1u;
    }
    if (preview_label.len > 0u && preview_label.data) {
        memcpy(im->drag_label_buf, preview_label.data, preview_label.len);
    }
    im->drag_label_buf[preview_label.len] = '\0';

    im->drag_drop.type = wui_tk_str_from(im->drag_type_buf, type.len);
    im->drag_drop.data = bytes > 0u ? im->drag_data_buf : NULL;
    im->drag_drop.data_size = bytes;
    im->drag_drop.preview_label = wui_tk_str_from(im->drag_label_buf, preview_label.len);
    im->drag_drop.source_id = source_id;
    im->drag_drop.active = 1u;
    im->drag_drop.delivered = 0u;
}

const wui_tk_drag_drop_payload *wui_tk_imm_get_drag_drop_payload(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->drag_drop.active == 0u) {
        return NULL;
    }
    return &ctx->impl->drag_drop;
}

const wui_tk_drag_drop_payload *wui_tk_imm_accept_drag_drop_payload(
    wui_tk_imm_ctx *ctx,
    wui_tk_str type) {
    if (!ctx || !ctx->impl || ctx->impl->drag_drop.active == 0u) {
        return NULL;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (!wui_tk_str_eq(im->drag_drop.type, type)) {
        return NULL;
    }
    if (im->input.mouse_released[WUI_TK_MOUSE_LEFT] != 0u) {
        im->drag_drop.delivered = 1u;
        return &im->drag_drop;
    }
    return NULL;
}

void wui_tk_imm_open_popup(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_vec2f anchor,
    bool has_anchor) {
    if (!ctx || wui_tk_str_is_empty(id) || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_builder_frame *parent = wui_tk_imm_i_active_builder(ctx);
    wui_tk_id resolved = parent ? wui_tk_imm_i_resolve_id_b(im, parent, id) : imm_i_hash_str(WUI_TK_FNV1A64_BASIS, id);

    uint32_t target_depth = im->popup_build_depth == 0u
        ? 0u
        : (im->popup_build_stack[im->popup_build_depth - 1u] + 1u);
    if (im->popup_count > target_depth) {
        if (im->popups[target_depth].id == resolved) {
            im->popup_count = target_depth + 1u;
            if (has_anchor) im->popups[target_depth].anchor = anchor;
            im->popups[target_depth].drawn_this_frame = true;
            return;
        }
        im->popup_count = target_depth;
    }
    if (im->popup_count >= IMM_MAX_POPUP_DEPTH ||
        !WUI_TK_GROW(im->popups, im->popup_cap, im->popup_count + 1u)) {
        return;
    }

    wui_tk_vec2f pa = has_anchor
        ? anchor
        : (im->input.mouse_pos.x > -5000.0f
               ? im->input.mouse_pos
               : wui_tk_vec2f_make(wui_tk_imm_i_px(im, 40.0f), wui_tk_imm_i_px(im, 40.0f)));
    imm_popup_entry *pe = &im->popups[im->popup_count++];
    memset(pe, 0, sizeof(*pe));
    pe->id = resolved;
    size_t clen = id.len < sizeof(pe->name) - 1u ? id.len : sizeof(pe->name) - 1u;
    if (clen > 0u) memcpy(pe->name, id.data, clen);
    pe->name[clen] = '\0';
    pe->anchor = pa;
    pe->drawn_this_frame = true;
    pe->opened_this_frame = 1u;
}

bool wui_tk_imm_begin_popup(wui_tk_imm_ctx *ctx, wui_tk_str id, wui_tk_vec2f min_size) {
    if (!ctx || !ctx->impl || wui_tk_str_is_empty(id) ||
        ctx->impl->popup_build_depth >= IMM_MAX_POPUP_DEPTH) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_builder_frame *parent = wui_tk_imm_i_active_builder(ctx);
    wui_tk_id resolved = parent ? wui_tk_imm_i_resolve_id_b(im, parent, id) : imm_i_hash_str(WUI_TK_FNV1A64_BASIS, id);

    uint32_t found_idx = im->popup_count;
    for (uint32_t i = 0u; i < im->popup_count; i++) {
        if (im->popups[i].id == resolved ||
            (id.len == strlen(im->popups[i].name) &&
             memcmp(im->popups[i].name, id.data, id.len) == 0)) {
            found_idx = i;
            break;
        }
    }
    if (found_idx == im->popup_count) {
        return false;
    }

    imm_popup_entry *pe = &im->popups[found_idx];
    pe->drawn_this_frame = true;
    im->popup_build_stack[im->popup_build_depth++] = found_idx;

    float min_w = wui_tk_max_f(wui_tk_imm_i_px(im, 80.0f), min_size.x > 0.0f ? min_size.x : wui_tk_imm_i_px(im, 160.0f));
    float min_h = wui_tk_max_f(wui_tk_imm_i_px(im, 28.0f), min_size.y);
    float fitted_w = pe->has_fitted ? wui_tk_max_f(min_w, pe->fitted_size.x) : min_w;
    float fitted_h = pe->has_fitted ? wui_tk_max_f(min_h, pe->fitted_size.y) : wui_tk_max_f(min_h, wui_tk_imm_i_px(im, 180.0f));

    float max_w = wui_tk_max_f(wui_tk_imm_i_px(im, 80.0f), im->display_size.x - wui_tk_imm_i_px(im, 8.0f));
    float max_h = wui_tk_max_f(wui_tk_imm_i_px(im, 48.0f), im->display_size.y - wui_tk_imm_i_px(im, 8.0f));
    float w = wui_tk_min_f(fitted_w, max_w);
    float h = wui_tk_min_f(fitted_h, max_h);
    float m = wui_tk_imm_i_px(im, 4.0f);
    float x = wui_tk_clamp_f(pe->anchor.x, m, wui_tk_max_f(m, im->display_size.x - w - m));
    float y = wui_tk_clamp_f(pe->anchor.y, m, wui_tk_max_f(m, im->display_size.y - h - m));
    wui_tk_rect2f bounds = wui_tk_rect2f_make(x, y, w, h);
    pe->last_bounds = bounds;

    char slice_name[192];
    int sn = snprintf(slice_name, sizeof(slice_name), "##Popup_%s_%u", pe->name, (unsigned)found_idx);
    wui_tk_slice *ps = wui_tk_imm_begin_named_slice(
        ctx, wui_tk_str_from(slice_name, sn > 0 ? (size_t)sn : 0u), bounds, true);
    if (!ps) {
        im->popup_build_depth--;
        return false;
    }

    imm_builder_frame *pb = wui_tk_imm_i_active_builder(ctx);
    float pad = wui_tk_imm_i_px(im, 8.0f);
    pb->padding = wui_tk_vec2f_make(pad, pad);
    pb->cursor = wui_tk_vec2f_make(bounds.x + pad, bounds.y + pad);
    pb->prev_item_start = pb->cursor;
    pb->prev_item_max_x = pb->cursor.x;
    pb->row_max_y = pb->cursor.y;
    pb->prev_row_max_y = pb->cursor.y;
    pb->content_max_x = pb->cursor.x;
    pb->content_max_y = pb->cursor.y;

    (void)wui_tk_slice_add_shadow(
        ps, bounds, wui_tk_imm_i_px(im, 6.0f), wui_tk_imm_i_px(im, 16.0f), wui_tk_rgba(0u, 0u, 0u, 145u));
    (void)wui_tk_slice_add_rect(
        ps, bounds, im->palette.surface_raised, wui_tk_imm_i_px(im, 6.0f),
        im->palette.border_strong, wui_tk_imm_i_px(im, 1.0f), WUI_TK_CORNER_ALL);
    return true;
}

void wui_tk_imm_end_popup(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->popup_build_depth == 0u ||
        ctx->impl->builder_depth == 0u) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    uint32_t popup_idx = im->popup_build_stack[--im->popup_build_depth];
    imm_builder_frame *pb = wui_tk_imm_i_active_builder(ctx);
    if (popup_idx < im->popup_count && pb) {
        float mw = wui_tk_max_f(
            wui_tk_imm_i_px(im, 80.0f),
            (pb->content_max_x - pb->bounds.x) + pb->padding.x);
        float mh = wui_tk_max_f(
            wui_tk_imm_i_px(im, 24.0f),
            (pb->content_max_y - pb->bounds.y) + pb->padding.y);
        im->popups[popup_idx].fitted_size = wui_tk_vec2f_make(mw, mh);
        im->popups[popup_idx].has_fitted = true;
    }
    (void)wui_tk_imm_end_slice(ctx);
}

void wui_tk_imm_close_current_popup(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->popup_count == 0u) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->popup_build_depth > 0u) {
        uint32_t idx = im->popup_build_stack[im->popup_build_depth - 1u];
        if (idx < im->popup_count) {
            im->popup_count = idx;
        }
    } else {
        im->popup_count--;
    }
}

void wui_tk_imm_close_all_popups(wui_tk_imm_ctx *ctx) {
    if (ctx && ctx->impl) {
        ctx->impl->popup_count = 0u;
    }
}

bool wui_tk_imm_is_popup_open(const wui_tk_imm_ctx *ctx, wui_tk_str id) {
    if (!ctx || !ctx->impl || wui_tk_str_is_empty(id)) {
        return false;
    }
    const struct wui_tk_imm_impl *im = ctx->impl;
    imm_builder_frame *parent = wui_tk_imm_i_active_builder(ctx);
    wui_tk_id resolved = parent ? wui_tk_imm_i_resolve_id_b(im, parent, id) : imm_i_hash_str(WUI_TK_FNV1A64_BASIS, id);
    for (uint32_t i = 0u; i < im->popup_count; i++) {
        if (im->popups[i].id == resolved ||
            (id.len == strlen(im->popups[i].name) &&
             memcmp(im->popups[i].name, id.data, id.len) == 0)) {
            return true;
        }
    }
    return false;
}

int32_t wui_tk_imm_popup_depth(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? (int32_t)ctx->impl->popup_count : 0;
}

uint32_t wui_tk_imm_top_popup_id(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->popup_count == 0u) {
        return 0u;
    }
    wui_tk_id id = ctx->impl->popups[ctx->impl->popup_count - 1u].id;
    return (uint32_t)(id ^ (id >> 32));
}

void wui_tk_imm_set_tooltip(wui_tk_imm_ctx *ctx, wui_tk_str text) {
    if (!ctx || !ctx->impl || wui_tk_str_is_empty(text) || !ctx->impl->arena) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->input.now_ms >= im->hover_start_ms &&
        (im->input.now_ms - im->hover_start_ms) < IMM_HOVER_TOOLTIP_DELAY_MS &&
        im->hover_start_ms > 0u) {
        im->hover_delay_pending = 1u;
        return;
    }
    im->tooltip_text = wui_tk_arena_dup_str(im->arena, text);
    im->tooltip_pos = im->input.mouse_pos;
}

bool wui_tk_imm_has_pending_hover_delay(const wui_tk_imm_ctx *ctx) {
    return ctx && ctx->impl && ctx->impl->hover_delay_pending != 0u;
}

void wui_tk_imm_defer_action(wui_tk_imm_ctx *ctx, wui_tk_imm_defer_fn fn, void *userdata) {
    if (!ctx || !fn || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (!WUI_TK_GROW(im->deferred, im->deferred_cap, im->deferred_count + 1u)) {
        return;
    }
    im->deferred[im->deferred_count++] = (imm_defer_entry){ .fn = fn, .userdata = userdata };
}

bool wui_tk_imm_has_active_scroll_springs(const wui_tk_imm_ctx *ctx) {
    return ctx && ctx->impl && ctx->impl->any_spring_active != 0u;
}

bool wui_tk_imm_needs_animation_frame(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return false;
    }
    const struct wui_tk_imm_impl *im = ctx->impl;
    return im->any_spring_active != 0u ||
           im->hover_delay_pending != 0u ||
           wui_tk_anim_table_has_active_transitions(&im->anims, im->input.now_ms) ||
           im->popup_count > 0u ||
           im->had_popup_at_frame_start != 0u;
}

wui_tk_anim_table *wui_tk_imm_anims(wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? &ctx->impl->anims : NULL;
}

float wui_tk_imm_delta_time(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->dt_seconds : (1.0f / 60.0f);
}

uint32_t wui_tk_imm_now_ms(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->input.now_ms : 0u;
}

double wui_tk_imm_time_seconds(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ((double)ctx->impl->input.now_ms * 0.001) : 0.0;
}

const wui_tk_imm_input *wui_tk_imm_input_state(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? &ctx->impl->input : NULL;
}

wui_tk_id wui_tk_imm_hovered_id(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->hovered_id : 0u;
}

wui_tk_id wui_tk_imm_prev_hovered_id(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->prev_hovered_id : 0u;
}

wui_tk_id wui_tk_imm_active_id(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->active_id : 0u;
}

wui_tk_id wui_tk_imm_prev_active_id(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->prev_active_id : 0u;
}

wui_tk_id wui_tk_imm_focused_field_id(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->focused_field_id : 0u;
}

void wui_tk_imm_set_active_id(wui_tk_imm_ctx *ctx, wui_tk_id id) {
    if (!ctx || !ctx->impl) return;
    ctx->impl->active_id = id;
    if (id == 0u) {
        ctx->impl->active_edited = 0u;
    }
}

void wui_tk_imm_clear_active_id(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) return;
    ctx->impl->active_id = 0u;
    ctx->impl->active_edited = 0u;
    ctx->impl->focused_field_id = 0u;
    ctx->impl->focused_field_edited = 0u;
}

void wui_tk_imm_set_focused_field_id(wui_tk_imm_ctx *ctx, wui_tk_id id) {
    if (ctx && ctx->impl) ctx->impl->focused_field_id = id;
}

void wui_tk_imm_request_focus_next_item(wui_tk_imm_ctx *ctx) {
    if (ctx && ctx->impl) ctx->impl->focus_next_item = 1u;
}

void wui_tk_imm_mark_active_edited(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) return;
    ctx->impl->active_edited = 1u;
    if (ctx->impl->focused_field_id != 0u) {
        ctx->impl->focused_field_edited = 1u;
    }
}

bool wui_tk_imm_wants_keyboard_capture(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) return false;
    const struct wui_tk_imm_impl *im = ctx->impl;
    return im->focused_field_id != 0u ||
           im->frame_start_focused_field_id != 0u ||
           im->active_id != 0u ||
           im->frame_start_active_id != 0u ||
           im->popup_count > 0u ||
           im->had_popup_at_frame_start != 0u;
}

bool wui_tk_imm_is_mouse_dragging(const wui_tk_imm_ctx *ctx, wui_tk_mouse_button btn, float threshold_px) {
    if (!ctx || !ctx->impl || (uint32_t)btn >= WUI_TK_MOUSE_COUNT) {
        return false;
    }
    const struct wui_tk_imm_impl *im = ctx->impl;
    if (im->input.mouse_down[btn] == 0u) {
        return false;
    }
    float dx = im->input.mouse_pos.x - im->input.mouse_click_origin[btn].x;
    float dy = im->input.mouse_pos.y - im->input.mouse_click_origin[btn].y;
    return (dx * dx + dy * dy) >= threshold_px * threshold_px;
}

void wui_tk_imm_set_cursor(wui_tk_imm_ctx *ctx, wui_tk_cursor cursor) {
    if (ctx && ctx->impl) ctx->impl->requested_cursor = cursor;
}

bool wui_tk_imm_get_bool_state(const wui_tk_imm_ctx *ctx, wui_tk_id id, bool default_value) {
    if (!ctx || !ctx->impl) return default_value;
    const struct wui_tk_imm_impl *im = ctx->impl;
    for (uint32_t i = 0u; i < im->bool_count; i++) {
        if (im->bools[i].id == id) return im->bools[i].value != 0u;
    }
    return default_value;
}

void wui_tk_imm_set_bool_state(wui_tk_imm_ctx *ctx, wui_tk_id id, bool value) {
    if (!ctx || !ctx->impl) return;
    struct wui_tk_imm_impl *im = ctx->impl;
    for (uint32_t i = 0u; i < im->bool_count; i++) {
        if (im->bools[i].id == id) {
            im->bools[i].value = value ? 1u : 0u;
            return;
        }
    }
    if (WUI_TK_GROW(im->bools, im->bool_cap, im->bool_count + 1u)) {
        im->bools[im->bool_count++] = (imm_bool_entry){ .id = id, .value = value ? 1u : 0u };
    }
}

bool wui_tk_imm_get_scroll_state(
    wui_tk_imm_ctx *ctx,
    wui_tk_id id,
    wui_tk_imm_scroll_state *out_state) {
    if (out_state) {
        memset(out_state, 0, sizeof(*out_state));
    }
    if (!ctx || !out_state || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return false;
    }
    imm_scroll_entry *sc = wui_tk_imm_i_get_scroll_state(ctx->impl, id);
    if (!sc) {
        return false;
    }
    out_state->scroll_y = sc->scroll_y;
    out_state->scroll_x = sc->scroll_x;
    out_state->content_height = sc->content_height;
    out_state->content_width = sc->content_width;
    return true;
}

bool wui_tk_imm_set_scroll_state(
    wui_tk_imm_ctx *ctx,
    wui_tk_id id,
    const wui_tk_imm_scroll_state *state) {
    if (!ctx || !state || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_scroll_entry *sc = wui_tk_imm_i_get_scroll_state(im, id);
    if (!sc) {
        return false;
    }
    sc->scroll_y = state->scroll_y;
    sc->scroll_x = state->scroll_x;
    sc->content_height = state->content_height;
    sc->content_width = state->content_width;
    if (wui_tk_imm_motion_preset(ctx) != WUI_TK_MOTION_OFF &&
        (!wui_tk_spring_is_settled(&sc->scroll_y, 0.25f) ||
         !wui_tk_spring_is_settled(&sc->scroll_x, 0.25f))) {
        im->any_spring_active = 1u;
    }
    return true;
}

bool wui_tk_imm_get_text_field_state(
    wui_tk_imm_ctx *ctx,
    wui_tk_id id,
    wui_tk_imm_text_field_info *out_state) {
    if (out_state) {
        memset(out_state, 0, sizeof(*out_state));
    }
    if (!ctx || !out_state || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return false;
    }
    imm_text_field_state *st = wui_tk_imm_i_get_text_state(ctx->impl, id);
    if (!st) {
        return false;
    }
    out_state->cursor_byte = st->cursor_byte;
    out_state->selection_anchor_byte = st->sel_anchor_byte;
    out_state->scroll_x = st->scroll_x;
    out_state->scroll_y = st->scroll_y;
    out_state->last_blink_reset_ms = st->last_blink_ms;
    out_state->initialized = st->initialized;
    return true;
}

bool wui_tk_imm_set_text_field_state(
    wui_tk_imm_ctx *ctx,
    wui_tk_id id,
    const wui_tk_imm_text_field_info *state) {
    if (!ctx || !state || wui_tk_imm_i_ensure_init(ctx) != WUI_TK_OK) {
        return false;
    }
    imm_text_field_state *st = wui_tk_imm_i_get_text_state(ctx->impl, id);
    if (!st) {
        return false;
    }
    st->cursor_byte = state->cursor_byte;
    st->sel_anchor_byte = state->selection_anchor_byte;
    st->scroll_x = state->scroll_x;
    st->scroll_y = state->scroll_y;
    st->last_blink_ms = state->last_blink_reset_ms;
    st->initialized = state->initialized;
    return true;
}

const wui_tk_audit_entry *wui_tk_imm_audit_entries(const wui_tk_imm_ctx *ctx, size_t *out_count) {
    if (out_count) *out_count = 0u;
    if (!ctx || !ctx->impl) return NULL;
    if (out_count) *out_count = ctx->impl->audit_count;
    return ctx->impl->audits;
}

wui_tk_cursor wui_tk_imm_cursor(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->requested_cursor : WUI_TK_CURSOR_ARROW;
}

wui_tk_slice *wui_tk_imm_active_slice(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf ? bf->slice : NULL;
}

wui_tk_arena *wui_tk_imm_frame_arena(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->arena : NULL;
}

wui_tk_id wui_tk_imm_last_item_id(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf ? bf->last_item_id : 0u;
}

bool wui_tk_imm_is_disabled(const wui_tk_imm_ctx *ctx) {
    return wui_tk_imm_i_is_disabled(wui_tk_imm_i_active_builder(ctx));
}

uint64_t wui_tk_imm_frame_index(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->frame_index : 0u;
}

uint32_t wui_tk_imm_viewport_id(const wui_tk_imm_ctx *ctx) {
    return (ctx && ctx->impl) ? ctx->impl->viewport_id : 0u;
}
