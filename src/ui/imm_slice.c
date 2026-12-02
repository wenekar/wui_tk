/* Immediate-mode slice builder layout stacks, item interaction queries, and primitive emitters. */

#include "ui/imm_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

float wui_tk_imm_i_consume_next_width(imm_builder_frame *bf, float default_w) {
    if (bf && bf->next_item_width > 0.0f) {
        float w = bf->next_item_width;
        bf->next_item_width = 0.0f;
        return w;
    }
    return default_w;
}

wui_tk_str wui_tk_imm_i_clipboard_get(struct wui_tk_imm_impl *im) {
    if (im->clipboard.get_text && im->arena) {
        return im->clipboard.get_text(im->clipboard.userdata, im->arena);
    }
    return wui_tk_str_from(im->internal_clip, im->internal_clip_len);
}

void wui_tk_imm_i_clipboard_set(struct wui_tk_imm_impl *im, wui_tk_str utf8) {
    if (im->clipboard.set_text) {
        im->clipboard.set_text(im->clipboard.userdata, utf8);
    }
    if (wui_tk_str_is_empty(utf8)) {
        im->internal_clip_len = 0u;
        return;
    }
    if (utf8.len + 1u > im->internal_clip_cap) {
        size_t new_cap = utf8.len + 1u;
        char *next = (char *)realloc(im->internal_clip, new_cap);
        if (!next) {
            return;
        }
        im->internal_clip = next;
        im->internal_clip_cap = new_cap;
    }
    memcpy(im->internal_clip, utf8.data, utf8.len);
    im->internal_clip[utf8.len] = '\0';
    im->internal_clip_len = utf8.len;
}

void wui_tk_imm_i_submit_item_raw(
    struct wui_tk_imm_impl *im,
    imm_builder_frame *bf,
    wui_tk_rect2f rect,
    wui_tk_id id,
    wui_tk_cursor cursor,
    bool advance_cursor) {
    if (!im || !bf || !bf->slice) {
        return;
    }
    bf->last_item_rect = rect;
    bf->last_item_id = id;
    bf->last_item_disabled = wui_tk_imm_i_is_disabled(bf) ? 1u : 0u;
    bf->last_item_hovered = (id != 0u && im->hovered_id == id) ? 1u : 0u;

    if (id != 0u) {
        imm_hit_entry entry = {0};
        entry.id = id;
        entry.rect = rect;
        entry.clip_slot = bf->slice->current_clip_slot;
        entry.xform_slot = bf->slice->current_xform_slot;
        entry.clip = (entry.clip_slot < bf->slice->clip_count)
            ? bf->slice->clips[entry.clip_slot]
            : wui_tk_clip_rect_from_rect2f(bf->bounds);
        entry.xform = (entry.xform_slot < bf->slice->xform_count)
            ? bf->slice->xforms[entry.xform_slot]
            : wui_tk_xform_identity();
        entry.cursor = cursor;
        entry.disabled = wui_tk_imm_i_is_disabled(bf) ? 1u : 0u;
        entry.is_overlay = bf->is_overlay;

        if (bf->cache_entry) {
            if (WUI_TK_GROW(bf->cache_entry->hits, bf->cache_entry->hit_cap,
                            bf->cache_entry->hit_count + 1u)) {
                bf->cache_entry->hits[bf->cache_entry->hit_count++] = entry;
            }
        } else if (im->arena) {
            size_t cap = (size_t)im->hit_cap;
            if (wui_tk_imm_i_arena_grow(
                    im->arena, (void **)&im->hits, &cap,
                    (size_t)im->hit_count + 1u, sizeof(imm_hit_entry))) {
                im->hit_cap = (uint32_t)cap;
                im->hits[im->hit_count++] = entry;
            }
        }
    }

    if (!advance_cursor) {
        return;
    }

    float right = rect.x + rect.width;
    float bottom = rect.y + rect.height;
    if (right > bf->content_max_x) bf->content_max_x = right;
    if (bottom > bf->content_max_y) bf->content_max_y = bottom;

    bf->prev_item_start = wui_tk_vec2f_make(rect.x, rect.y);
    bf->prev_item_max_x = right;
    bf->prev_row_max_y = bf->row_max_y;
    if (bottom > bf->row_max_y) {
        bf->row_max_y = bottom;
    }

    float start_x = bf->bounds.x + wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.frame_padding_x)) + bf->indent_x;
    if (bf->padding.x > 0.0f) {
        start_x = bf->bounds.x + bf->padding.x + bf->indent_x;
    }
    bf->cursor = wui_tk_vec2f_make(start_x, bf->row_max_y + bf->spacing.y);
}

bool wui_tk_imm_i_item_hovered(
    const struct wui_tk_imm_impl *im,
    const imm_builder_frame *bf,
    wui_tk_id id,
    bool allow_disabled) {
    if (!im || !bf || id == 0u || (!allow_disabled && wui_tk_imm_i_is_disabled(bf))) {
        return false;
    }
    return im->hovered_id == id;
}

bool wui_tk_imm_i_item_active(
    const struct wui_tk_imm_impl *im,
    const imm_builder_frame *bf,
    wui_tk_id id) {
    if (!im || !bf || id == 0u || wui_tk_imm_i_is_disabled(bf)) {
        return false;
    }
    return im->active_id == id;
}

bool wui_tk_imm_i_item_clicked(
    const struct wui_tk_imm_impl *im,
    const imm_builder_frame *bf,
    wui_tk_id id,
    wui_tk_mouse_button btn) {
    if (!im || !bf || id == 0u || wui_tk_imm_i_is_disabled(bf) ||
        (uint32_t)btn >= WUI_TK_MOUSE_COUNT) {
        return false;
    }
    if (btn == WUI_TK_MOUSE_LEFT) {
        return im->hovered_id == id && im->input.mouse_clicked[btn] != 0u;
    }
    return im->hovered_id == id && im->input.mouse_released[btn] != 0u;
}

void wui_tk_imm_i_record_audit(
    struct wui_tk_imm_impl *im,
    imm_builder_frame *bf,
    wui_tk_id id,
    uint32_t kind,
    uint32_t op_first,
    uint32_t op_end,
    wui_tk_rect2f rect,
    wui_tk_str label,
    bool auto_w,
    bool auto_h,
    bool primary,
    float standard_h) {
    (void)bf;
    if (!im || !im->arena) {
        return;
    }
    if (!wui_tk_imm_i_arena_grow(
            im->arena, (void **)&im->audits, &im->audit_cap,
            im->audit_count + 1u, sizeof(wui_tk_audit_entry))) {
        return;
    }
    wui_tk_audit_entry *e = &im->audits[im->audit_count++];
    memset(e, 0, sizeof(*e));
    e->id = id;
    e->kind = kind;
    e->op_first = op_first;
    e->op_end = op_end;
    e->rect = rect;
    e->label = wui_tk_arena_dup_str(im->arena, label);
    e->standard_height = standard_h;
    e->auto_width = auto_w ? 1u : 0u;
    e->auto_height = auto_h ? 1u : 0u;
    e->primary = primary ? 1u : 0u;
}

void wui_tk_imm_i_draw_aligned_text(
    struct wui_tk_imm_impl *im,
    imm_builder_frame *bf,
    wui_tk_rect2f frame,
    wui_tk_str text,
    wui_tk_color color,
    bool center_x) {
    if (!im || !bf || !bf->slice || wui_tk_str_is_empty(text)) {
        return;
    }
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    (void)wui_tk_paint_aligned_text(
        bf->slice, &im->metrics, frame, text,
        bf->font_role, font_px, color, center_x);
}

void wui_tk_imm_same_line(wui_tk_imm_ctx *ctx, float offset_x, float spacing) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) return;
    float sp = spacing >= 0.0f ? spacing : bf->spacing.x;
    if (offset_x > 0.0f) {
        bf->cursor.x = bf->bounds.x + offset_x;
    } else {
        bf->cursor.x = bf->prev_item_max_x + sp;
    }
    bf->cursor.y = bf->prev_item_start.y;
    bf->row_max_y = bf->prev_row_max_y;
}

void wui_tk_imm_new_line(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) return;
    struct wui_tk_imm_impl *im = ctx->impl;
    float base_pad = bf->padding.x > 0.0f
        ? bf->padding.x
        : wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.frame_padding_x));
    float start_x = bf->bounds.x + base_pad + bf->indent_x;
    float next_y = bf->row_max_y > bf->cursor.y ? (bf->row_max_y + bf->spacing.y)
                                                : (bf->cursor.y + bf->spacing.y);
    bf->cursor = wui_tk_vec2f_make(start_x, next_y);
    bf->prev_item_start = bf->cursor;
    bf->prev_item_max_x = bf->cursor.x;
    bf->row_max_y = bf->cursor.y;
}

void wui_tk_imm_dummy(wui_tk_imm_ctx *ctx, wui_tk_vec2f size) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) return;
    wui_tk_rect2f r = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, size.x, size.y);
    wui_tk_imm_i_submit_item_raw(ctx->impl, bf, r, 0u, WUI_TK_CURSOR_ARROW, true);
}

void wui_tk_imm_separator(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return;
    struct wui_tk_imm_impl *im = ctx->impl;
    float w = wui_tk_imm_content_region_avail(ctx).x;
    if (w < 1.0f) w = 1.0f;
    float y = bf->cursor.y + 1.0f;
    (void)wui_tk_slice_add_rect(
        bf->slice, wui_tk_rect2f_make(bf->cursor.x, y, w, 1.0f),
        im->palette.border, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
    wui_tk_imm_i_submit_item_raw(im, bf, wui_tk_rect2f_make(bf->cursor.x, y, w, 3.0f),
                                 0u, WUI_TK_CURSOR_ARROW, true);
}

void wui_tk_imm_indent(wui_tk_imm_ctx *ctx, float width_px) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) return;
    float w = width_px > 0.0f ? width_px : wui_tk_imm_i_px(ctx->impl, 16.0f);
    bf->indent_x += w;
    bf->cursor.x += w;
}

void wui_tk_imm_unindent(wui_tk_imm_ctx *ctx, float width_px) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) return;
    float w = width_px > 0.0f ? width_px : wui_tk_imm_i_px(ctx->impl, 16.0f);
    bf->indent_x = wui_tk_max_f(0.0f, bf->indent_x - w);
    float pad_x = bf->padding.x > 0.0f
        ? bf->padding.x
        : wui_tk_imm_i_roundf(wui_tk_imm_i_px(ctx->impl, ctx->impl->metrics.frame_padding_x));
    bf->cursor.x = wui_tk_max_f(bf->bounds.x + pad_x + bf->indent_x, bf->cursor.x - w);
}

void wui_tk_imm_begin_disabled(wui_tk_imm_ctx *ctx, bool disabled) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || bf->disabled_depth >= IMM_MAX_DISABLED_DEPTH) return;
    struct wui_tk_imm_impl *im = ctx->impl;
    uint32_t idx = bf->disabled_base + bf->disabled_depth;
    if (!WUI_TK_GROW(im->disabled_stack, im->disabled_stack_cap, idx + 1u)) {
        return;
    }
    uint8_t d = disabled ? 1u : 0u;
    im->disabled_stack[idx] = d;
    bf->disabled_depth++;
    im->disabled_stack_count = bf->disabled_base + bf->disabled_depth;
    bf->disabled_count += d;
}

void wui_tk_imm_end_disabled(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || bf->disabled_depth == 0u) return;
    struct wui_tk_imm_impl *im = ctx->impl;
    bf->disabled_depth--;
    uint8_t d = im->disabled_stack[bf->disabled_base + bf->disabled_depth];
    im->disabled_stack_count = bf->disabled_base + bf->disabled_depth;
    if (bf->disabled_count >= d) {
        bf->disabled_count -= d;
    }
}

void wui_tk_imm_push_id(wui_tk_imm_ctx *ctx, wui_tk_str id) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || bf->id_depth >= IMM_MAX_ID_DEPTH) return;
    struct wui_tk_imm_impl *im = ctx->impl;
    uint32_t idx = bf->id_base + bf->id_depth;
    if (!WUI_TK_GROW(im->id_stack, im->id_stack_cap, idx + 1u)) {
        return;
    }
    wui_tk_id seed = bf->id_depth > 0u ? im->id_stack[idx - 1u] : WUI_TK_FNV1A64_BASIS;
    im->id_stack[idx] = imm_i_hash_str(seed, id);
    bf->id_depth++;
    im->id_stack_count = bf->id_base + bf->id_depth;
}

void wui_tk_imm_push_id_int(wui_tk_imm_ctx *ctx, int64_t id) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || bf->id_depth >= IMM_MAX_ID_DEPTH) return;
    struct wui_tk_imm_impl *im = ctx->impl;
    uint32_t idx = bf->id_base + bf->id_depth;
    if (!WUI_TK_GROW(im->id_stack, im->id_stack_cap, idx + 1u)) {
        return;
    }
    wui_tk_id seed = bf->id_depth > 0u ? im->id_stack[idx - 1u] : WUI_TK_FNV1A64_BASIS;
    im->id_stack[idx] = imm_i_hash_u64(seed, (uint64_t)id);
    bf->id_depth++;
    im->id_stack_count = bf->id_base + bf->id_depth;
}

void wui_tk_imm_pop_id(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf && bf->id_depth > 0u) {
        bf->id_depth--;
        ctx->impl->id_stack_count = bf->id_base + bf->id_depth;
    }
}

wui_tk_id wui_tk_imm_resolve_id(const wui_tk_imm_ctx *ctx, wui_tk_str label_or_id) {
    return wui_tk_imm_i_resolve_id_b(
        ctx ? ctx->impl : NULL, wui_tk_imm_i_active_builder(ctx), label_or_id);
}

void wui_tk_imm_push_padding(wui_tk_imm_ctx *ctx, wui_tk_vec2f padding) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || bf->padding_depth >= IMM_MAX_PADDING_DEPTH) return;
    struct wui_tk_imm_impl *im = ctx->impl;
    uint32_t idx = bf->padding_base + bf->padding_depth;
    if (!WUI_TK_GROW(im->padding_stack, im->padding_stack_cap, idx + 1u)) {
        return;
    }
    im->padding_stack[idx] = bf->padding;
    bf->padding_depth++;
    im->padding_stack_count = bf->padding_base + bf->padding_depth;
    bf->padding = padding;
}

void wui_tk_imm_pop_padding(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf && bf->padding_depth > 0u) {
        struct wui_tk_imm_impl *im = ctx->impl;
        bf->padding_depth--;
        bf->padding = im->padding_stack[bf->padding_base + bf->padding_depth];
        im->padding_stack_count = bf->padding_base + bf->padding_depth;
    }
}

wui_tk_vec2f wui_tk_imm_padding(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) return wui_tk_vec2f_make(0.0f, 0.0f);
    if (bf->padding.x > 0.0f || bf->padding.y > 0.0f) return bf->padding;
    return wui_tk_vec2f_make(
        wui_tk_imm_i_roundf(wui_tk_imm_i_px(ctx->impl, ctx->impl->metrics.frame_padding_x)),
        wui_tk_imm_i_roundf(wui_tk_imm_i_px(ctx->impl, ctx->impl->metrics.frame_padding_y)));
}

void wui_tk_imm_push_item_spacing(wui_tk_imm_ctx *ctx, wui_tk_vec2f spacing) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || bf->spacing_depth >= IMM_MAX_SPACING_DEPTH) return;
    struct wui_tk_imm_impl *im = ctx->impl;
    uint32_t idx = bf->spacing_base + bf->spacing_depth;
    if (!WUI_TK_GROW(im->spacing_stack, im->spacing_stack_cap, idx + 1u)) {
        return;
    }
    im->spacing_stack[idx] = bf->spacing;
    bf->spacing_depth++;
    im->spacing_stack_count = bf->spacing_base + bf->spacing_depth;
    bf->spacing = spacing;
}

void wui_tk_imm_pop_item_spacing(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf && bf->spacing_depth > 0u) {
        struct wui_tk_imm_impl *im = ctx->impl;
        bf->spacing_depth--;
        bf->spacing = im->spacing_stack[bf->spacing_base + bf->spacing_depth];
        im->spacing_stack_count = bf->spacing_base + bf->spacing_depth;
    }
}

wui_tk_vec2f wui_tk_imm_item_spacing(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf ? bf->spacing : wui_tk_vec2f_make(0.0f, 0.0f);
}

void wui_tk_imm_push_font(wui_tk_imm_ctx *ctx, wui_tk_font_role role, float unscaled_size_px) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || bf->font_depth >= IMM_MAX_FONT_DEPTH) return;
    struct wui_tk_imm_impl *im = ctx->impl;
    uint32_t idx = bf->font_base + bf->font_depth;
    if (!WUI_TK_GROW(im->font_stack, im->font_stack_cap, idx + 1u)) {
        return;
    }
    im->font_stack[idx].role = bf->font_role;
    im->font_stack[idx].size = bf->unscaled_font_size;
    bf->font_depth++;
    im->font_stack_count = bf->font_base + bf->font_depth;
    bf->font_role = role;
    if (unscaled_size_px > 0.0f) {
        bf->unscaled_font_size = unscaled_size_px;
    }
}

void wui_tk_imm_pop_font(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf && bf->font_depth > 0u) {
        struct wui_tk_imm_impl *im = ctx->impl;
        bf->font_depth--;
        imm_font_stack_entry prev = im->font_stack[bf->font_base + bf->font_depth];
        im->font_stack_count = bf->font_base + bf->font_depth;
        bf->font_role = prev.role;
        bf->unscaled_font_size = prev.size;
    }
}

wui_tk_font_role wui_tk_imm_font_role(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf ? bf->font_role : WUI_TK_FONT_REGULAR;
}

float wui_tk_imm_scaled_font_size(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !ctx->impl) return 13.0f;
    return wui_tk_imm_i_roundf(wui_tk_imm_i_px(ctx->impl, bf->unscaled_font_size));
}

uint8_t wui_tk_imm_push_clip_rect(wui_tk_imm_ctx *ctx, wui_tk_rect2f clip, bool intersect_current) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return 0u;
    (void)wui_tk_slice_push_clip(bf->slice, clip, intersect_current);
    return (uint8_t)bf->slice->current_clip_slot;
}

void wui_tk_imm_pop_clip_rect(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf && bf->slice) {
        (void)wui_tk_slice_pop_clip(bf->slice);
    }
}

wui_tk_rect2f wui_tk_imm_current_clip_rect(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f);
    if (bf->slice->current_clip_slot < bf->slice->clip_count) {
        return wui_tk_clip_rect_to_rect2f(bf->slice->clips[bf->slice->current_clip_slot]);
    }
    return bf->bounds;
}

uint8_t wui_tk_imm_push_transform(wui_tk_imm_ctx *ctx, wui_tk_xform xf) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return 0u;
    (void)wui_tk_slice_push_xform(bf->slice, xf, false);
    return (uint8_t)bf->slice->current_xform_slot;
}

void wui_tk_imm_pop_transform(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf && bf->slice) {
        (void)wui_tk_slice_pop_xform(bf->slice);
    }
}

void wui_tk_imm_set_next_item_width(wui_tk_imm_ctx *ctx, float width) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf) bf->next_item_width = width > 0.0f ? width : 0.0f;
}

wui_tk_rect2f wui_tk_imm_last_item_rect(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf ? bf->last_item_rect : wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f);
}

wui_tk_vec2f wui_tk_imm_cursor_pos(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf ? bf->cursor : wui_tk_vec2f_make(0.0f, 0.0f);
}

void wui_tk_imm_set_cursor_pos(wui_tk_imm_ctx *ctx, wui_tk_vec2f pos) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf) bf->cursor = pos;
}

wui_tk_vec2f wui_tk_imm_cursor_local_pos(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf ? wui_tk_vec2f_make(bf->cursor.x - bf->bounds.x, bf->cursor.y - bf->bounds.y)
              : wui_tk_vec2f_make(0.0f, 0.0f);
}

void wui_tk_imm_set_cursor_local_pos(wui_tk_imm_ctx *ctx, wui_tk_vec2f local_pos) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf) {
        bf->cursor = wui_tk_vec2f_make(bf->bounds.x + local_pos.x, bf->bounds.y + local_pos.y);
    }
}

void wui_tk_imm_set_cursor_local_x(wui_tk_imm_ctx *ctx, float local_x) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf) bf->cursor.x = bf->bounds.x + local_x;
}

void wui_tk_imm_set_cursor_local_y(wui_tk_imm_ctx *ctx, float local_y) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf) bf->cursor.y = bf->bounds.y + local_y;
}

wui_tk_vec2f wui_tk_imm_local_mouse_pos(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) return wui_tk_vec2f_make(-10000.0f, -10000.0f);
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || bf->slice->current_xform_slot >= bf->slice->xform_count) {
        return ctx->impl->input.mouse_pos;
    }
    return wui_tk_xform_inverse_apply(
        bf->slice->xforms[bf->slice->current_xform_slot], ctx->impl->input.mouse_pos);
}

wui_tk_vec2f wui_tk_imm_window_pos(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf ? wui_tk_vec2f_make(bf->bounds.x, bf->bounds.y) : wui_tk_vec2f_make(0.0f, 0.0f);
}

wui_tk_vec2f wui_tk_imm_window_size(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf ? wui_tk_vec2f_make(bf->bounds.width, bf->bounds.height) : wui_tk_vec2f_make(0.0f, 0.0f);
}

wui_tk_vec2f wui_tk_imm_content_region_avail(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) return wui_tk_vec2f_make(0.0f, 0.0f);
    wui_tk_vec2f pad = wui_tk_imm_padding(ctx);
    float w = wui_tk_max_f(0.0f, (bf->bounds.x + bf->bounds.width - pad.x) - bf->cursor.x);
    float h = wui_tk_max_f(0.0f, (bf->bounds.y + bf->bounds.height - pad.y) - bf->cursor.y);
    return wui_tk_vec2f_make(w, h);
}

void wui_tk_imm_submit_item(wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, wui_tk_id id, wui_tk_cursor cursor) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf) wui_tk_imm_i_submit_item_raw(ctx->impl, bf, rect, id, cursor, true);
}

void wui_tk_imm_submit_hit_box(wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, wui_tk_id id, wui_tk_cursor cursor) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (bf) wui_tk_imm_i_submit_item_raw(ctx->impl, bf, rect, id, cursor, false);
}

bool wui_tk_imm_is_item_hovered(const wui_tk_imm_ctx *ctx, bool allow_when_disabled) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf && bf->last_item_id != 0u &&
           wui_tk_imm_i_item_hovered(ctx->impl, bf, bf->last_item_id, allow_when_disabled);
}

bool wui_tk_imm_is_item_active(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || bf->last_item_disabled != 0u || bf->last_item_id == 0u || !ctx->impl) {
        return false;
    }
    return ctx->impl->active_id == bf->last_item_id ||
           ctx->impl->focused_field_id == bf->last_item_id;
}

bool wui_tk_imm_is_item_clicked(const wui_tk_imm_ctx *ctx, wui_tk_mouse_button btn) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    return bf && bf->last_item_id != 0u &&
           wui_tk_imm_i_item_clicked(ctx->impl, bf, bf->last_item_id, btn);
}

bool wui_tk_imm_is_item_deactivated(const wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || bf->last_item_id == 0u || !ctx->impl) return false;
    const struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_id id = bf->last_item_id;
    if (im->active_id == id || im->focused_field_id == id) return false;
    return im->prev_active_id == id ||
           im->prev_focused_field_id == id ||
           im->frame_start_focused_field_id == id;
}

bool wui_tk_imm_is_item_deactivated_after_edit(const wui_tk_imm_ctx *ctx) {
    if (!wui_tk_imm_is_item_deactivated(ctx)) return false;
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    const struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_id id = bf->last_item_id;
    return (im->prev_active_id == id && im->prev_active_edited != 0u) ||
           ((im->prev_focused_field_id == id || im->frame_start_focused_field_id == id) &&
            (im->prev_focused_field_edited != 0u || im->focused_field_edited != 0u));
}

size_t wui_tk_imm_add_instance(wui_tk_imm_ctx *ctx, wui_tk_instance inst) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return 0u;
    size_t idx = bf->slice->instance_count;
    (void)wui_tk_slice_add_instance(bf->slice, inst);
    return idx;
}

size_t wui_tk_imm_add_solid_rect(
    wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, wui_tk_color fill,
    float rounding_px, wui_tk_color border, float border_width_px, uint8_t corners) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return 0u;
    size_t idx = bf->slice->instance_count;
    (void)wui_tk_slice_add_rect(bf->slice, rect, fill, rounding_px, border, border_width_px, corners);
    return idx;
}

size_t wui_tk_imm_add_animated_box(
    wui_tk_imm_ctx *ctx, wui_tk_id anim_id, wui_tk_rect2f rect,
    wui_tk_color fill_target, wui_tk_color border_target,
    float rounding_px, float border_width_px, uint16_t snappy_ms,
    uint16_t expressive_ms, wui_tk_easing easing, uint8_t corners) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || wui_tk_rect2f_is_empty(rect)) {
        return (bf && bf->slice) ? bf->slice->instance_count : 0u;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_color eff_border = border_width_px > 0.0f ? border_target : wui_tk_rgba(0u, 0u, 0u, 0u);
    wui_tk_instance inst = {0};
    inst.x = rect.x;
    inst.y = rect.y;
    inst.width = rect.width;
    inst.height = rect.height;
    inst.radius_q4 = wui_tk_to_fixed_q4(rounding_px);
    inst.border_width_q4 = border_width_px > 0.0f ? wui_tk_to_fixed_q4(border_width_px) : 0u;
    inst.transform_slot = (uint8_t)bf->slice->current_xform_slot;
    inst.clip_slot = (uint8_t)bf->slice->current_clip_slot;
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_SOLID_RECT, corners);

    wui_tk_anim_table_apply_box_colors(
        &im->anims, anim_id, fill_target, eff_border,
        snappy_ms, expressive_ms, easing, 0u, &inst);

    if (inst.fill_from.a == 0u && inst.fill_to.a == 0u &&
        (inst.border_width_q4 == 0u || (inst.border_from.a == 0u && inst.border_to.a == 0u))) {
        return bf->slice->instance_count;
    }
    return wui_tk_imm_add_instance(ctx, inst);
}

size_t wui_tk_imm_add_shadow(
    wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, float rounding_px, float blur_px, wui_tk_color color) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return 0u;
    size_t idx = bf->slice->instance_count;
    (void)wui_tk_slice_add_shadow(bf->slice, rect, rounding_px, blur_px, color);
    return idx;
}

size_t wui_tk_imm_add_textured_rect(
    wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, uint8_t texture_slot, wui_tk_color tint,
    float rounding_px, wui_tk_vec2f uv_min, wui_tk_vec2f uv_max, uint16_t array_layer) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return 0u;
    size_t idx = bf->slice->instance_count;
    wui_tk_rect2f uv = wui_tk_rect2f_from_minmax(uv_min.x, uv_min.y, uv_max.x, uv_max.y);
    (void)wui_tk_slice_add_external_image(
        bf->slice, rect, texture_slot, array_layer, uv, tint, rounding_px, true);
    return idx;
}

size_t wui_tk_imm_add_chevron(
    wui_tk_imm_ctx *ctx, wui_tk_id anim_id, wui_tk_vec2f center, float size_px,
    float target_angle_deg, wui_tk_color color, float stroke_width_px) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || size_px <= 0.0f || color.a == 0u) {
        return (bf && bf->slice) ? bf->slice->instance_count : 0u;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_instance inst = {0};
    inst.x = center.x - size_px * 0.5f;
    inst.y = center.y - size_px * 0.5f;
    inst.width = size_px;
    inst.height = size_px;
    inst.fill_from = color;
    inst.fill_to = color;
    inst.border_width_q4 = wui_tk_to_fixed_q4(stroke_width_px);
    inst.transform_slot = (uint8_t)bf->slice->current_xform_slot;
    inst.clip_slot = (uint8_t)bf->slice->current_clip_slot;
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_CHEVRON, WUI_TK_CORNER_NONE);
    if (anim_id != 0u) {
        wui_tk_anim_table_apply_rotation(
            &im->anims, anim_id, target_angle_deg, 110u, 190u, &inst);
    } else {
        float steps = floorf(target_angle_deg * 0.5f + 0.5f);
        if (steps < -128.0f) steps = -128.0f;
        if (steps > 127.0f) steps = 127.0f;
        inst.angle_from_deg2 = (int8_t)steps;
        inst.angle_to_deg2 = (int8_t)steps;
    }
    return wui_tk_imm_add_instance(ctx, inst);
}

size_t wui_tk_imm_add_spinner(
    wui_tk_imm_ctx *ctx, wui_tk_vec2f center, float radius_px, float stroke_width_px, wui_tk_color color) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return 0u;
    size_t idx = bf->slice->instance_count;
    (void)wui_tk_slice_add_spinner(bf->slice, center, radius_px, stroke_width_px, color);
    return idx;
}

size_t wui_tk_imm_add_playhead_cap(
    wui_tk_imm_ctx *ctx, wui_tk_vec2f top_center, float width_px, float height_px, wui_tk_color color) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return 0u;
    size_t idx = bf->slice->instance_count;
    (void)wui_tk_slice_add_playhead_cap(bf->slice, top_center, width_px, height_px, color);
    return idx;
}

size_t wui_tk_imm_add_line(
    wui_tk_imm_ctx *ctx, wui_tk_vec2f a, wui_tk_vec2f b, wui_tk_color color, float thickness_px) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || thickness_px <= 0.0f || color.a == 0u) {
        return (bf && bf->slice) ? bf->slice->instance_count : 0u;
    }
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float half_t = thickness_px * 0.5f;
    if (fabsf(dy) <= 0.05f) {
        float x0 = wui_tk_min_f(a.x, b.x);
        float x1 = wui_tk_max_f(a.x, b.x);
        if (x1 <= x0) return bf->slice->instance_count;
        float my = (a.y + b.y) * 0.5f;
        return wui_tk_imm_add_solid_rect(
            ctx, wui_tk_rect2f_make(x0, my - half_t, x1 - x0, thickness_px),
            color, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
    }
    if (fabsf(dx) <= 0.05f) {
        float y0 = wui_tk_min_f(a.y, b.y);
        float y1 = wui_tk_max_f(a.y, b.y);
        if (y1 <= y0) return bf->slice->instance_count;
        float mx = (a.x + b.x) * 0.5f;
        return wui_tk_imm_add_solid_rect(
            ctx, wui_tk_rect2f_make(mx - half_t, y0, thickness_px, y1 - y0),
            color, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
    }
    float length = hypotf(dx, dy);
    if (length <= 0.05f) return bf->slice->instance_count;
    float angle_deg = atan2f(dy, dx) * (180.0f / 3.14159265358979323846f);
    float steps = floorf(angle_deg * 0.5f + 0.5f);
    if (steps < -128.0f) steps = -128.0f;
    if (steps > 127.0f) steps = 127.0f;
    int8_t deg2 = (int8_t)steps;

    wui_tk_instance inst = {0};
    inst.x = (a.x + b.x) * 0.5f - length * 0.5f;
    inst.y = (a.y + b.y) * 0.5f - half_t;
    inst.width = length;
    inst.height = thickness_px;
    inst.fill_from = color;
    inst.fill_to = color;
    inst.radius_q4 = wui_tk_to_fixed_q4(half_t);
    inst.angle_from_deg2 = deg2;
    inst.angle_to_deg2 = deg2;
    inst.transform_slot = (uint8_t)bf->slice->current_xform_slot;
    inst.clip_slot = (uint8_t)bf->slice->current_clip_slot;
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_SOLID_RECT, WUI_TK_CORNER_ALL);
    return wui_tk_imm_add_instance(ctx, inst);
}

size_t wui_tk_imm_add_waveform_rect(
    wui_tk_imm_ctx *ctx, wui_tk_rect2f rect, wui_tk_waveform_draw descriptor,
    wui_tk_color color, float gain_scale) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return 0u;
    size_t idx = bf->slice->instance_count;
    (void)wui_tk_slice_add_waveform(bf->slice, rect, descriptor, color, gain_scale);
    return idx;
}

wui_tk_vec2f wui_tk_imm_add_text(
    wui_tk_imm_ctx *ctx, wui_tk_vec2f pos, wui_tk_str utf8, wui_tk_color color, float wrap_width_px) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) return wui_tk_vec2f_make(0.0f, 0.0f);
    struct wui_tk_imm_impl *im = ctx->impl;
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    if (wui_tk_str_is_empty(utf8)) {
        return wui_tk_vec2f_make(0.0f, font_px);
    }

    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (fonts && im->arena) {
        wui_tk_glyph_atlas atlas_before = {0};
        wui_tk_glyph_atlas atlas_after = {0};
        (void)wui_tk_font_get_atlas(fonts, &atlas_before);
        uint32_t prev_inst_count = bf->slice->instance_count;
        wui_tk_shaped_glyph *glyphs = NULL;
        uint32_t gcount = 0u;
        wui_tk_text_bounds tb = {0};
        wui_tk_arena_mark mk = wui_tk_arena_save(im->arena);
        wui_tk_status st = wui_tk_font_shape_run_arena(
            fonts, (uint32_t)bf->font_role, font_px, pos, utf8, wrap_width_px,
            im->arena, &glyphs, &gcount, &tb);
        (void)wui_tk_font_get_atlas(fonts, &atlas_after);
        if (atlas_before.width > 0u && atlas_before.height > 0u &&
            (atlas_after.width != atlas_before.width || atlas_after.height != atlas_before.height)) {
            wui_tk_font_rescale_glyph_uvs(
                bf->slice->instances, prev_inst_count,
                atlas_before.width, atlas_before.height,
                atlas_after.width, atlas_after.height);
        }
        wui_tk_vec2f sz = (st == WUI_TK_OK)
            ? wui_tk_vec2f_make(tb.width, tb.height > 0.0f ? tb.height : font_px)
            : wui_tk_ui_measure_text(bf->font_role, font_px, utf8, wrap_width_px);
        wui_tk_rect2f tbox = wui_tk_rect2f_make(pos.x, pos.y, sz.x, sz.y);
        (void)wui_tk_slice_add_text_run(bf->slice, tbox, utf8, bf->font_role, font_px, wrap_width_px, color);

        if (st == WUI_TK_OK && glyphs && gcount > 0u) {
            wui_tk_slice *sl = bf->slice;
            uint32_t first_inst = sl->instance_count;
            if (wui_tk_slice_add_shaped_glyphs(sl, glyphs, gcount, color) == WUI_TK_OK) {
                uint32_t added_insts = sl->instance_count - first_inst;
                if (added_insts > 0u &&
                    added_insts <= UINT32_MAX - sl->glyph_audit_count &&
                    WUI_TK_GROW(sl->glyph_audits, sl->glyph_audit_cap,
                                sl->glyph_audit_count + added_insts)) {
                    wui_tk_slice_glyph_audit *aud_dst = sl->glyph_audits + sl->glyph_audit_count;
                    uint32_t aud_written = 0u;
                    uint32_t inst_idx = first_inst;
                    uint32_t role_u32 = (uint32_t)bf->font_role;
                    for (uint32_t i = 0u; i < gcount; i++) {
                        const wui_tk_shaped_glyph *g = &glyphs[i];
                        if ((g->flags & WUI_TK_GLYPH_VISIBLE) == 0u ||
                            g->quad.width <= 0.0f || g->quad.height <= 0.0f) {
                            continue;
                        }
                        if (!wui_tk_rect2f_is_empty(g->local_ink)) {
                            bool is_ic = (g->codepoint >= WUI_TK_ICON_FIRST_CP &&
                                          g->codepoint <= WUI_TK_ICON_LAST_CP);
                            wui_tk_rect2f ink = wui_tk_rect2f_make(
                                g->quad.x + g->local_ink.x,
                                g->quad.y + g->local_ink.y,
                                g->local_ink.width,
                                g->local_ink.height);
                            wui_tk_rect2f vis = ink;
                            float ltop = g->quad.y - g->offset_y;
                            if (!is_ic && g->cap_bottom_offset > g->cap_top_offset) {
                                vis.y = ltop + g->cap_top_offset;
                                vis.height = g->cap_bottom_offset - g->cap_top_offset;
                            }
                            wui_tk_slice_glyph_audit *aud = &aud_dst[aud_written++];
                            aud->instance_index = inst_idx;
                            aud->codepoint = g->codepoint;
                            aud->font_role = role_u32;
                            aud->font_size = font_px;
                            aud->ink_rect = ink;
                            aud->visual_rect = vis;
                            aud->is_icon = is_ic ? 1u : 0u;
                            aud->reserved[0] = 0u;
                            aud->reserved[1] = 0u;
                            aud->reserved[2] = 0u;
                        }
                        inst_idx++;
                    }
                    sl->glyph_audit_count += aud_written;
                }
            }
        }
        wui_tk_arena_rewind(im->arena, mk);
        return sz;
    }

    wui_tk_vec2f sz = wui_tk_ui_measure_text(bf->font_role, font_px, utf8, wrap_width_px);
    wui_tk_rect2f tbox = wui_tk_rect2f_make(pos.x, pos.y, sz.x, sz.y);
    (void)wui_tk_slice_add_text_run(bf->slice, tbox, utf8, bf->font_role, font_px, wrap_width_px, color);
    return sz;
}

wui_tk_vec2f wui_tk_imm_measure_text(
    const wui_tk_imm_ctx *ctx, wui_tk_str utf8, float wrap_width_px) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    float font_px = bf && ctx->impl
        ? wui_tk_imm_i_roundf(wui_tk_imm_i_px(ctx->impl, bf->unscaled_font_size))
        : 13.0f;
    wui_tk_font_role role = bf ? bf->font_role : WUI_TK_FONT_REGULAR;
    return wui_tk_ui_measure_text(role, font_px, utf8, wrap_width_px);
}
