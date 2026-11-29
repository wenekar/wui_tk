/* Ping-pong frame-arena immediate-mode UI implementation with zero per-widget heap allocations. */

#include "wui_tk/imm.h"

#include "base/grow.h"
#include "base/hash.h"
#include "base/unicode.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IMM_MAX_ID_DEPTH 64u
#define IMM_MAX_DISABLED_DEPTH 64u
#define IMM_MAX_TAB_DEPTH 16u
#define IMM_UNDO_MAX 8u
#define IMM_EDIT_BUF_CAP 128u

typedef struct imm_hit_entry {
    wui_tk_id id;
    wui_tk_rect2f rect;
    wui_tk_cursor cursor;
    uint8_t disabled;
    uint8_t is_overlay;
    uint8_t reserved[2];
} imm_hit_entry;

typedef struct imm_tab_scope {
    wui_tk_id bar_id;
    wui_tk_vec2f origin;
    float next_tab_x;
    float bar_height;
    float content_start_y;
    float content_max_end_y;
    uint32_t tab_index;
} imm_tab_scope;

typedef struct imm_text_field_state {
    wui_tk_id id;
    size_t cursor_byte;
    size_t sel_anchor_byte;
    float scroll_x;
    uint32_t last_blink_ms;
    char *undo_bufs[IMM_UNDO_MAX];
    size_t undo_lens[IMM_UNDO_MAX];
    uint32_t undo_count;
    uint8_t initialized;
    uint8_t reserved[3];
} imm_text_field_state;

typedef struct imm_scrub_state {
    wui_tk_id id;
    double drag_accum;
    char edit_buf[IMM_EDIT_BUF_CAP];
    size_t edit_len;
    uint8_t editing_text;
    uint8_t dragged_during_press;
    uint8_t reserved[6];
} imm_scrub_state;

typedef struct imm_bool_entry {
    wui_tk_id id;
    uint8_t value;
    uint8_t reserved[7];
} imm_bool_entry;

typedef struct imm_id_entry {
    wui_tk_id key;
    wui_tk_id value;
} imm_id_entry;

struct wui_tk_imm_impl {
    wui_tk_palette palette;
    wui_tk_metrics metrics;
    wui_tk_font_system *fonts;
    wui_tk_imm_clipboard_hooks clipboard;

    wui_tk_frame_arenas frame_arenas;
    wui_tk_arena *arena;
    uint64_t frame_index;

    wui_tk_scene *scene;
    wui_tk_rect2f viewport;
    wui_tk_imm_input input;
    uint8_t in_frame;

    wui_tk_slice *active_slice;
    wui_tk_slice owned_frame_slice;
    wui_tk_slice combo_slice;
    wui_tk_slice tooltip_slice;
    uint8_t owns_active_slice;

    /* Per-slice layout cursor state. */
    wui_tk_rect2f slice_bounds;
    wui_tk_vec2f cursor;
    wui_tk_vec2f prev_item_start;
    float prev_item_max_x;
    float row_max_y;
    float prev_row_max_y;
    float next_item_width;
    wui_tk_rect2f last_item_rect;
    wui_tk_id last_item_id;
    uint8_t last_item_hovered;

    /* Stacks allocated inside current frame arena or fixed depth. */
    wui_tk_id id_stack[IMM_MAX_ID_DEPTH];
    uint32_t id_depth;
    uint8_t disabled_stack[IMM_MAX_DISABLED_DEPTH];
    uint32_t disabled_depth;
    uint32_t disabled_count;

    imm_tab_scope tab_stack[IMM_MAX_TAB_DEPTH];
    uint32_t tab_depth;

    /* Frame-arena dynamic arrays (no free needed per frame). */
    imm_hit_entry *hits;
    size_t hit_count;
    size_t hit_cap;

    wui_tk_audit_entry *audits;
    size_t audit_count;
    size_t audit_cap;

    /* Combo popup state. */
    wui_tk_id open_combo_id;
    wui_tk_slice *saved_combo_parent_slice;
    wui_tk_rect2f saved_combo_parent_bounds;
    wui_tk_vec2f saved_combo_cursor;
    wui_tk_vec2f saved_combo_prev_start;
    float saved_combo_prev_max_x;
    float saved_combo_row_max_y;
    float saved_combo_prev_row_max_y;
    wui_tk_vec2f open_combo_anchor;
    float open_combo_width;
    uint8_t combo_recording;
    uint8_t combo_opened_this_frame;

    wui_tk_str tooltip_text;
    wui_tk_vec2f tooltip_pos;

    /* Cross-frame interaction state. */
    wui_tk_id hovered_id;
    wui_tk_id prev_hovered_id;
    wui_tk_id active_id;
    wui_tk_id prev_active_id;
    wui_tk_vec2f prev_mouse_pos;
    wui_tk_id focused_field_id;
    wui_tk_id focus_next_id_flag;
    uint8_t request_focus_next;
    wui_tk_cursor requested_cursor;

    /* Persistent tables freed in destroy(). */
    imm_text_field_state *text_fields;
    uint32_t text_field_count;
    uint32_t text_field_cap;

    imm_scrub_state *scrubs;
    uint32_t scrub_count;
    uint32_t scrub_cap;

    imm_bool_entry *bools;
    uint32_t bool_count;
    uint32_t bool_cap;

    imm_id_entry *tabs;
    uint32_t tab_count;
    uint32_t tab_cap;

    char *internal_clip;
    size_t internal_clip_len;
    size_t internal_clip_cap;
};

static float imm_roundf(float v) {
    return floorf(v + 0.5f);
}

static float imm_px(const struct wui_tk_imm_impl *im, float logical_px) {
    float s = im->metrics.scale > 0.0f ? im->metrics.scale : 1.0f;
    return logical_px * s;
}

static bool imm_is_disabled(const struct wui_tk_imm_impl *im) {
    return im->disabled_count > 0u;
}

static wui_tk_status imm_ensure_init(wui_tk_imm_ctx *ctx) {
    if (!ctx) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (ctx->impl) {
        return WUI_TK_OK;
    }
    return wui_tk_imm_init(ctx, NULL, NULL, NULL);
}

static bool imm_arena_grow_array(
    wui_tk_arena *arena,
    void **arr_ptr,
    size_t *cap_ptr,
    size_t need,
    size_t elem_size) {
    if (need <= *cap_ptr) {
        return true;
    }
    if (!arena || elem_size == 0u) {
        return false;
    }
    size_t new_cap = *cap_ptr > 0u ? *cap_ptr : 32u;
    while (new_cap < need) {
        if (new_cap > SIZE_MAX / 2u) {
            return false;
        }
        new_cap *= 2u;
    }
    if (new_cap > SIZE_MAX / elem_size) {
        return false;
    }
    void *next = wui_tk_arena_alloc_zero(arena, new_cap * elem_size, 16u);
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

static wui_tk_id imm_resolve_id(const struct wui_tk_imm_impl *im, wui_tk_str raw_label) {
    wui_tk_parsed_label parsed = wui_tk_split_label(raw_label);
    wui_tk_id seed = (parsed.global_scope || im->id_depth == 0u)
        ? WUI_TK_FNV1A64_BASIS
        : im->id_stack[im->id_depth - 1u];
    return wui_tk_id_hash_str(parsed.id_text, seed);
}

static void imm_submit_item(
    struct wui_tk_imm_impl *im,
    wui_tk_rect2f rect,
    wui_tk_id id,
    wui_tk_cursor cursor,
    bool advance_cursor) {
    im->last_item_rect = rect;
    im->last_item_id = id;
    im->last_item_hovered = 0u;

    if (advance_cursor) {
        float item_spacing_y = imm_roundf(imm_px(im, 6.0f));
        im->prev_item_start = wui_tk_vec2f_make(rect.x, rect.y);
        im->prev_item_max_x = rect.x + rect.width;
        float end_y = rect.y + rect.height;
        if (end_y > im->row_max_y) {
            im->row_max_y = end_y;
        }
        im->cursor.x = im->slice_bounds.x + imm_roundf(imm_px(im, im->metrics.frame_padding_x));
        im->cursor.y = im->row_max_y + item_spacing_y;
    }

    if (id == 0u) {
        return;
    }

    if (im->arena && imm_arena_grow_array(
            im->arena, (void **)&im->hits, &im->hit_cap,
            im->hit_count + 1u, sizeof(imm_hit_entry))) {
        imm_hit_entry *e = &im->hits[im->hit_count++];
        e->id = id;
        e->rect = rect;
        e->cursor = cursor;
        e->disabled = imm_is_disabled(im) ? 1u : 0u;
        e->is_overlay = im->combo_recording ? 1u : 0u;
    }

    if (!imm_is_disabled(im) && im->hovered_id == 0u &&
        (im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u ||
         im->input.mouse_double_clicked[WUI_TK_MOUSE_LEFT] != 0u) &&
        wui_tk_rect2f_contains(rect, im->input.mouse_pos)) {
        im->hovered_id = id;
        if (im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
            im->active_id = id;
        }
    }

    if (!imm_is_disabled(im) && im->hovered_id == id) {
        im->last_item_hovered = 1u;
        if (im->active_id == 0u || im->active_id == id) {
            im->requested_cursor = cursor;
        }
    }
    if (!imm_is_disabled(im) && im->active_id == id) {
        im->requested_cursor = cursor;
    }
}

static void imm_record_audit(
    struct wui_tk_imm_impl *im,
    wui_tk_id id,
    wui_tk_audit_widget_kind kind,
    uint32_t op_first,
    uint32_t op_end,
    wui_tk_rect2f rect,
    wui_tk_str label,
    bool auto_width,
    bool auto_height,
    bool primary,
    float standard_height) {
    if (!im->arena) {
        return;
    }
    if (!imm_arena_grow_array(
            im->arena, (void **)&im->audits, &im->audit_cap,
            im->audit_count + 1u, sizeof(wui_tk_audit_entry))) {
        return;
    }
    wui_tk_audit_entry *a = &im->audits[im->audit_count++];
    a->id = id;
    a->kind = (uint32_t)kind;
    a->op_first = op_first;
    a->op_end = op_end;
    a->rect = rect;
    a->label = wui_tk_arena_dup_str(im->arena, label);
    a->standard_height = standard_height;
    a->auto_width = auto_width ? 1u : 0u;
    a->auto_height = auto_height ? 1u : 0u;
    a->primary = primary ? 1u : 0u;
    a->reserved = 0u;
}

static bool imm_item_hovered(const struct wui_tk_imm_impl *im, wui_tk_id id, bool allow_disabled) {
    if (id == 0u || (!allow_disabled && imm_is_disabled(im))) {
        return false;
    }
    if (im->active_id != 0u && im->active_id != id) {
        return false;
    }
    return im->hovered_id == id;
}

static bool imm_item_active(const struct wui_tk_imm_impl *im, wui_tk_id id) {
    return id != 0u && !imm_is_disabled(im) && im->active_id == id;
}

static bool imm_item_clicked(const struct wui_tk_imm_impl *im, wui_tk_id id, wui_tk_mouse_button btn) {
    if (id == 0u || imm_is_disabled(im)) {
        return false;
    }
    if (btn == WUI_TK_MOUSE_LEFT) {
        return im->input.mouse_released[WUI_TK_MOUSE_LEFT] != 0u &&
               im->prev_active_id == id &&
               im->hovered_id == id;
    }
    return im->input.mouse_clicked[btn] != 0u && im->hovered_id == id;
}

static bool imm_primary_mod(const struct wui_tk_imm_impl *im) {
#ifdef __APPLE__
    return (im->input.mods & WUI_TK_MOD_SUPER) != 0u;
#else
    return (im->input.mods & WUI_TK_MOD_CTRL) != 0u;
#endif
}

static imm_text_field_state *imm_get_text_state(struct wui_tk_imm_impl *im, wui_tk_id id) {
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

static imm_scrub_state *imm_get_scrub_state(struct wui_tk_imm_impl *im, wui_tk_id id) {
    for (uint32_t i = 0u; i < im->scrub_count; i++) {
        if (im->scrubs[i].id == id) {
            return &im->scrubs[i];
        }
    }
    if (!WUI_TK_GROW(im->scrubs, im->scrub_cap, im->scrub_count + 1u)) {
        return NULL;
    }
    imm_scrub_state *st = &im->scrubs[im->scrub_count++];
    memset(st, 0, sizeof(*st));
    st->id = id;
    return st;
}

static bool imm_get_bool(struct wui_tk_imm_impl *im, wui_tk_id id, bool default_val) {
    for (uint32_t i = 0u; i < im->bool_count; i++) {
        if (im->bools[i].id == id) {
            return im->bools[i].value != 0u;
        }
    }
    return default_val;
}

static void imm_set_bool(struct wui_tk_imm_impl *im, wui_tk_id id, bool value) {
    for (uint32_t i = 0u; i < im->bool_count; i++) {
        if (im->bools[i].id == id) {
            im->bools[i].value = value ? 1u : 0u;
            return;
        }
    }
    if (WUI_TK_GROW(im->bools, im->bool_cap, im->bool_count + 1u)) {
        imm_bool_entry *e = &im->bools[im->bool_count++];
        e->id = id;
        e->value = value ? 1u : 0u;
    }
}

static wui_tk_id imm_get_tab(struct wui_tk_imm_impl *im, wui_tk_id bar_id, wui_tk_id fallback) {
    for (uint32_t i = 0u; i < im->tab_count; i++) {
        if (im->tabs[i].key == bar_id) {
            return im->tabs[i].value;
        }
    }
    if (fallback != 0u && WUI_TK_GROW(im->tabs, im->tab_cap, im->tab_count + 1u)) {
        imm_id_entry *e = &im->tabs[im->tab_count++];
        e->key = bar_id;
        e->value = fallback;
        return fallback;
    }
    return fallback;
}

static void imm_set_tab(struct wui_tk_imm_impl *im, wui_tk_id bar_id, wui_tk_id tab_id) {
    for (uint32_t i = 0u; i < im->tab_count; i++) {
        if (im->tabs[i].key == bar_id) {
            im->tabs[i].value = tab_id;
            return;
        }
    }
    if (WUI_TK_GROW(im->tabs, im->tab_cap, im->tab_count + 1u)) {
        imm_id_entry *e = &im->tabs[im->tab_count++];
        e->key = bar_id;
        e->value = tab_id;
    }
}

static float imm_consume_next_width(struct wui_tk_imm_impl *im, float default_w) {
    if (im->next_item_width > 0.0f) {
        float w = im->next_item_width;
        im->next_item_width = 0.0f;
        return w;
    }
    return default_w;
}

/* UTF-8 grapheme boundary helpers reusing wui_tk_utf8_decode_one(). */
static bool imm_is_combining_cp(uint32_t cp) {
    return (cp >= 0x0300u && cp <= 0x036Fu) ||
           (cp >= 0x1AB0u && cp <= 0x1AFFu) ||
           (cp >= 0x1DC0u && cp <= 0x1DFFu) ||
           (cp >= 0x20D0u && cp <= 0x20FFu) ||
           (cp >= 0xFE00u && cp <= 0xFE0Fu) ||
           (cp >= 0xFE20u && cp <= 0xFE2Fu) ||
           cp == 0x200Du;
}

static size_t imm_clamp_utf8_boundary(wui_tk_str s, size_t pos) {
    if (pos >= s.len) {
        return s.len;
    }
    while (pos > 0u && (((uint8_t)s.data[pos] & 0xC0u) == 0x80u)) {
        pos--;
    }
    return pos;
}

static size_t imm_next_grapheme(wui_tk_str s, size_t pos) {
    pos = imm_clamp_utf8_boundary(s, pos);
    if (pos >= s.len) {
        return s.len;
    }
    uint32_t cp = 0u;
    int step = wui_tk_utf8_decode_one(wui_tk_str_slice(s, pos, s.len), &cp);
    pos += step > 0 ? (size_t)step : 1u;
    while (pos < s.len) {
        int next_step = wui_tk_utf8_decode_one(wui_tk_str_slice(s, pos, s.len), &cp);
        if (next_step <= 0 || !imm_is_combining_cp(cp)) {
            break;
        }
        pos += (size_t)next_step;
    }
    return pos;
}

static size_t imm_prev_grapheme(wui_tk_str s, size_t pos) {
    pos = imm_clamp_utf8_boundary(s, pos);
    if (pos == 0u) {
        return 0u;
    }
    pos--;
    while (pos > 0u && (((uint8_t)s.data[pos] & 0xC0u) == 0x80u)) {
        pos--;
    }
    while (pos > 0u) {
        uint32_t cp = 0u;
        int step = wui_tk_utf8_decode_one(wui_tk_str_slice(s, pos, s.len), &cp);
        if (step <= 0 || !imm_is_combining_cp(cp)) {
            break;
        }
        pos--;
        while (pos > 0u && (((uint8_t)s.data[pos] & 0xC0u) == 0x80u)) {
            pos--;
        }
    }
    return pos;
}

static bool imm_is_word_byte(uint8_t c) {
    return c >= 0x80u || isalnum((int)c) != 0 || c == '_';
}

static size_t imm_prev_word(wui_tk_str s, size_t pos) {
    pos = imm_clamp_utf8_boundary(s, pos);
    while (pos > 0u) {
        size_t prev = imm_prev_grapheme(s, pos);
        if (imm_is_word_byte((uint8_t)s.data[prev])) {
            break;
        }
        pos = prev;
    }
    while (pos > 0u) {
        size_t prev = imm_prev_grapheme(s, pos);
        if (!imm_is_word_byte((uint8_t)s.data[prev])) {
            break;
        }
        pos = prev;
    }
    return pos;
}

static size_t imm_next_word(wui_tk_str s, size_t pos) {
    pos = imm_clamp_utf8_boundary(s, pos);
    while (pos < s.len && imm_is_word_byte((uint8_t)s.data[pos])) {
        pos = imm_next_grapheme(s, pos);
    }
    while (pos < s.len && !imm_is_word_byte((uint8_t)s.data[pos])) {
        pos = imm_next_grapheme(s, pos);
    }
    return pos;
}

static void imm_push_undo(imm_text_field_state *st, const wui_tk_imm_text_buf *buf) {
    if (!st || !buf) {
        return;
    }
    if (st->undo_count > 0u) {
        uint32_t top = st->undo_count - 1u;
        if (st->undo_lens[top] == buf->len &&
            (buf->len == 0u || memcmp(st->undo_bufs[top], buf->data, buf->len) == 0)) {
            return;
        }
    }
    if (st->undo_count == IMM_UNDO_MAX) {
        free(st->undo_bufs[0]);
        for (uint32_t i = 1u; i < IMM_UNDO_MAX; i++) {
            st->undo_bufs[i - 1u] = st->undo_bufs[i];
            st->undo_lens[i - 1u] = st->undo_lens[i];
        }
        st->undo_count--;
    }
    char *copy = (char *)malloc(buf->len + 1u);
    if (!copy) {
        return;
    }
    if (buf->len > 0u && buf->data) {
        memcpy(copy, buf->data, buf->len);
    }
    copy[buf->len] = '\0';
    st->undo_bufs[st->undo_count] = copy;
    st->undo_lens[st->undo_count] = buf->len;
    st->undo_count++;
}

static bool imm_replace_text_range(
    wui_tk_imm_text_buf *buf,
    size_t start,
    size_t end,
    wui_tk_str insert) {
    if (!buf || !buf->data || buf->cap == 0u) {
        return false;
    }
    if (start > buf->len) start = buf->len;
    if (end > buf->len) end = buf->len;
    if (end < start) {
        size_t tmp = start;
        start = end;
        end = tmp;
    }
    size_t remove_len = end - start;
    size_t avail = (buf->cap - 1u) - (buf->len - remove_len);
    size_t copy_len = insert.len <= avail ? insert.len : avail;
    if (copy_len == 0u && remove_len == 0u) {
        return false;
    }
    size_t tail_len = buf->len - end;
    if (tail_len > 0u) {
        memmove(buf->data + start + copy_len, buf->data + end, tail_len);
    }
    if (copy_len > 0u && insert.data) {
        memcpy(buf->data + start, insert.data, copy_len);
    }
    buf->len = (buf->len - remove_len) + copy_len;
    buf->data[buf->len] = '\0';
    return true;
}

static wui_tk_str imm_clipboard_get(struct wui_tk_imm_impl *im) {
    if (im->clipboard.get_text && im->arena) {
        return im->clipboard.get_text(im->clipboard.userdata, im->arena);
    }
    return wui_tk_str_from(im->internal_clip, im->internal_clip_len);
}

static void imm_clipboard_set(struct wui_tk_imm_impl *im, wui_tk_str utf8) {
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

static size_t imm_hit_test_caret_x(
    struct wui_tk_imm_impl *im,
    float font_px,
    float text_origin_x,
    wui_tk_str text,
    float mouse_x) {
    if (wui_tk_str_is_empty(text)) {
        return 0u;
    }
    float rel_x = mouse_x - text_origin_x;
    if (rel_x <= 0.0f) {
        return 0u;
    }
    if (im->fonts) {
        size_t out_off = 0u;
        float out_cx = 0.0f;
        if (wui_tk_font_hit_test_x(im->fonts, WUI_TK_FONT_REGULAR, font_px, text, rel_x, &out_off, &out_cx) == WUI_TK_OK) {
            return imm_clamp_utf8_boundary(text, out_off);
        }
    }
    size_t best_off = 0u;
    float best_dist = fabsf(rel_x);
    size_t pos = 0u;
    while (pos < text.len) {
        size_t next = imm_next_grapheme(text, pos);
        float w = wui_tk_ui_measure_text(
            im->fonts, WUI_TK_FONT_REGULAR, font_px, wui_tk_str_slice(text, 0u, next), 0.0f).x;
        float d = fabsf(rel_x - w);
        if (d <= best_dist) {
            best_dist = d;
            best_off = next;
        } else {
            break;
        }
        pos = next;
    }
    return best_off;
}

wui_tk_status wui_tk_imm_init(
    wui_tk_imm_ctx *ctx,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_font_system *fonts) {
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
    wui_tk_status st = wui_tk_frame_arenas_init(&im->frame_arenas, 64u * 1024u);
    if (st != WUI_TK_OK) {
        free(im);
        return st;
    }
    im->palette = palette ? *palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
    im->metrics = (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f)
        ? *metrics
        : wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);
    im->fonts = fonts;
    im->requested_cursor = WUI_TK_CURSOR_ARROW;
    ctx->impl = im;
    return WUI_TK_OK;
}

void wui_tk_imm_destroy(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    for (uint32_t i = 0u; i < im->text_field_count; i++) {
        for (uint32_t u = 0u; u < im->text_fields[i].undo_count; u++) {
            free(im->text_fields[i].undo_bufs[u]);
        }
    }
    free(im->text_fields);
    free(im->scrubs);
    free(im->bools);
    free(im->tabs);
    free(im->internal_clip);
    wui_tk_slice_destroy(&im->owned_frame_slice);
    wui_tk_slice_destroy(&im->combo_slice);
    wui_tk_slice_destroy(&im->tooltip_slice);
    wui_tk_frame_arenas_destroy(&im->frame_arenas);
    free(im);
    ctx->impl = NULL;
}

void wui_tk_imm_set_palette(wui_tk_imm_ctx *ctx, const wui_tk_palette *palette) {
    if (!ctx || imm_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    ctx->impl->palette = palette ? *palette : wui_tk_palette_preset(WUI_TK_THEME_DARK);
}

void wui_tk_imm_set_metrics(wui_tk_imm_ctx *ctx, const wui_tk_metrics *metrics) {
    if (!ctx || imm_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    ctx->impl->metrics = (metrics && metrics->scale > 0.0f && metrics->body_size > 0.0f)
        ? *metrics
        : wui_tk_metrics_default(metrics ? metrics->scale : 1.0f);
}

void wui_tk_imm_set_fonts(wui_tk_imm_ctx *ctx, wui_tk_font_system *fonts) {
    if (!ctx || imm_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    ctx->impl->fonts = fonts;
}

void wui_tk_imm_set_clipboard(wui_tk_imm_ctx *ctx, const wui_tk_imm_clipboard_hooks *hooks) {
    if (!ctx || imm_ensure_init(ctx) != WUI_TK_OK) {
        return;
    }
    if (hooks) {
        ctx->impl->clipboard = *hooks;
    } else {
        memset(&ctx->impl->clipboard, 0, sizeof(ctx->impl->clipboard));
    }
}

wui_tk_status wui_tk_imm_begin_frame(
    wui_tk_imm_ctx *ctx,
    wui_tk_scene *scene,
    wui_tk_rect2f viewport,
    const wui_tk_imm_input *input) {
    wui_tk_status st = imm_ensure_init(ctx);
    if (st != WUI_TK_OK) {
        return st;
    }
    struct wui_tk_imm_impl *im = ctx->impl;

    im->arena = wui_tk_frame_arenas_begin(&im->frame_arenas, im->frame_index++);
    if (!im->arena) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    im->scene = scene;
    im->viewport = viewport;
    if (input) {
        im->input = *input;
    } else {
        memset(&im->input, 0, sizeof(im->input));
        im->input.mouse_pos = wui_tk_vec2f_make(-10000.0f, -10000.0f);
    }

    if (scene) {
        st = wui_tk_scene_reset(scene, viewport);
        if (st != WUI_TK_OK) {
            return st;
        }
    }

    /* Reset frame-arena slice pointers (backing blocks already rewound in bulk). */
    im->hits = NULL;
    im->hit_count = 0u;
    im->hit_cap = 0u;
    im->audits = NULL;
    im->audit_count = 0u;
    im->audit_cap = 0u;

    im->id_depth = 0u;
    im->disabled_depth = 0u;
    im->disabled_count = 0u;
    im->tab_depth = 0u;
    im->next_item_width = 0.0f;
    im->requested_cursor = WUI_TK_CURSOR_ARROW;
    im->tooltip_text = wui_tk_str_from(NULL, 0u);
    im->combo_recording = 0u;
    im->combo_opened_this_frame = 0u;
    im->active_slice = NULL;
    im->owns_active_slice = 0u;
    im->in_frame = 1u;

    /* Carry hovered/active transitions from previous frame's hit test. */
    im->prev_active_id = im->active_id;
    im->prev_hovered_id = im->hovered_id;

    if (im->input.mouse_pos.x != im->prev_mouse_pos.x ||
        im->input.mouse_pos.y != im->prev_mouse_pos.y) {
        im->hovered_id = 0u;
        if (im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
            im->active_id = 0u;
        }
    }

    if (im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u && im->hovered_id != 0u) {
        im->active_id = im->hovered_id;
    }
    if (im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u && im->hovered_id == 0u) {
        im->focused_field_id = 0u;
    }

    return WUI_TK_OK;
}

wui_tk_status wui_tk_imm_begin_slice(
    wui_tk_imm_ctx *ctx,
    wui_tk_slice *slice,
    wui_tk_rect2f bounds) {
    if (!ctx || !ctx->impl) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (!im->arena) {
        im->arena = wui_tk_frame_arenas_begin(&im->frame_arenas, im->frame_index++);
        if (!im->arena) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }

    wui_tk_slice *target = slice ? slice : &im->owned_frame_slice;
    wui_tk_status st = wui_tk_slice_reset(target, bounds);
    if (st != WUI_TK_OK) {
        return st;
    }
    im->active_slice = target;
    im->owns_active_slice = (slice == NULL) ? 1u : 0u;
    im->slice_bounds = bounds;

    float pad_x = imm_roundf(imm_px(im, im->metrics.frame_padding_x));
    float pad_y = imm_roundf(imm_px(im, im->metrics.frame_padding_y));
    im->cursor = wui_tk_vec2f_make(bounds.x + pad_x, bounds.y + pad_y);
    im->prev_item_start = im->cursor;
    im->prev_item_max_x = im->cursor.x;
    im->row_max_y = im->cursor.y;
    im->prev_row_max_y = im->cursor.y;
    im->next_item_width = 0.0f;
    im->id_depth = 0u;
    im->disabled_depth = 0u;
    im->disabled_count = 0u;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_imm_end_slice(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    ctx->impl->active_slice = NULL;
    ctx->impl->owns_active_slice = 0u;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_imm_commit_slice(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_status st = WUI_TK_OK;
    if (im->scene) {
        st = wui_tk_slice_commit(im->scene, im->active_slice);
    }
    im->active_slice = NULL;
    im->owns_active_slice = 0u;
    return st;
}

wui_tk_status wui_tk_imm_end_frame(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->active_slice && im->owns_active_slice && im->scene) {
        (void)wui_tk_slice_commit(im->scene, im->active_slice);
        im->active_slice = NULL;
        im->owns_active_slice = 0u;
    }

    if (im->open_combo_id != 0u && im->scene && im->combo_slice.op_count > 0u) {
        (void)wui_tk_slice_commit(im->scene, &im->combo_slice);
    }

    if (!wui_tk_str_is_empty(im->tooltip_text) && im->scene) {
        float font_px = imm_roundf(imm_px(im, im->metrics.small_size));
        float pad_x = imm_px(im, 8.0f);
        float pad_y = imm_px(im, 5.0f);
        float max_wrap = imm_px(im, 320.0f);
        wui_tk_vec2f sz = wui_tk_ui_measure_text(
            im->fonts, WUI_TK_FONT_REGULAR, font_px, im->tooltip_text, max_wrap);
        float tip_w = sz.x + pad_x * 2.0f;
        float tip_h = sz.y + pad_y * 2.0f;
        float tip_x = wui_tk_clamp_f(
            im->tooltip_pos.x + imm_px(im, 12.0f),
            im->viewport.x + 4.0f,
            wui_tk_max_f(im->viewport.x + 4.0f, im->viewport.x + im->viewport.width - tip_w - 4.0f));
        float tip_y = wui_tk_clamp_f(
            im->tooltip_pos.y + imm_px(im, 16.0f),
            im->viewport.y + 4.0f,
            wui_tk_max_f(im->viewport.y + 4.0f, im->viewport.y + im->viewport.height - tip_h - 4.0f));
        wui_tk_rect2f tip_rect = wui_tk_rect2f_make(tip_x, tip_y, tip_w, tip_h);
        if (wui_tk_slice_reset(&im->tooltip_slice, tip_rect) == WUI_TK_OK) {
            if (wui_tk_paint_tooltip(&im->tooltip_slice, &im->palette, &im->metrics, im->fonts,
                                     tip_rect, im->tooltip_text) == WUI_TK_OK) {
                (void)wui_tk_slice_commit(im->scene, &im->tooltip_slice);
            }
        }
    }

    /* Resolve next frame's hovered_id from current frame's hit table (overlay items first). */
    wui_tk_id next_hover = 0u;
    for (int pass = 0; pass < 2 && next_hover == 0u; pass++) {
        uint8_t want_overlay = (pass == 0) ? 1u : 0u;
        for (size_t i = im->hit_count; i > 0u; i--) {
            const imm_hit_entry *e = &im->hits[i - 1u];
            if (e->is_overlay != want_overlay) {
                continue;
            }
            if (wui_tk_rect2f_contains(e->rect, im->input.mouse_pos)) {
                next_hover = e->id;
                break;
            }
        }
    }
    im->hovered_id = next_hover;

    /* Close combo popup if user clicked outside all overlay hits. */
    if (im->open_combo_id != 0u && !im->combo_opened_this_frame &&
        im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
        bool hit_overlay = false;
        for (size_t i = 0u; i < im->hit_count; i++) {
            if (im->hits[i].is_overlay != 0u &&
                wui_tk_rect2f_contains(im->hits[i].rect, im->input.mouse_pos)) {
                hit_overlay = true;
                break;
            }
        }
        if (!hit_overlay) {
            im->open_combo_id = 0u;
        }
    }

    if (im->input.mouse_down[WUI_TK_MOUSE_LEFT] == 0u) {
        im->active_id = 0u;
    }
    im->prev_mouse_pos = im->input.mouse_pos;

    im->in_frame = 0u;
    return WUI_TK_OK;
}

void wui_tk_imm_same_line(wui_tk_imm_ctx *ctx, float offset_x, float spacing) {
    if (!ctx || !ctx->impl) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float sp = spacing >= 0.0f ? spacing : imm_roundf(imm_px(im, 8.0f));
    if (offset_x > 0.0f) {
        im->cursor.x = im->slice_bounds.x + offset_x;
    } else {
        im->cursor.x = im->prev_item_max_x + sp;
    }
    im->cursor.y = im->prev_item_start.y;
}

void wui_tk_imm_new_line(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float pad_x = imm_roundf(imm_px(im, im->metrics.frame_padding_x));
    float spacing_y = imm_roundf(imm_px(im, 6.0f));
    im->cursor.x = im->slice_bounds.x + pad_x;
    im->cursor.y = im->row_max_y + spacing_y;
}

void wui_tk_imm_dummy(wui_tk_imm_ctx *ctx, wui_tk_vec2f size) {
    if (!ctx || !ctx->impl) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_rect2f rect = wui_tk_rect2f_make(
        im->cursor.x, im->cursor.y,
        wui_tk_max_f(0.0f, size.x), wui_tk_max_f(0.0f, size.y));
    imm_submit_item(im, rect, 0u, WUI_TK_CURSOR_ARROW, true);
}

void wui_tk_imm_separator(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float avail_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    wui_tk_rect2f rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, avail_w, 1.0f);
    (void)wui_tk_slice_add_rect(
        im->active_slice, rect, im->palette.border, 0.0f,
        wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
    imm_submit_item(im, rect, 0u, WUI_TK_CURSOR_ARROW, true);
}

void wui_tk_imm_begin_disabled(wui_tk_imm_ctx *ctx, bool disabled) {
    if (!ctx || !ctx->impl) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->disabled_depth < IMM_MAX_DISABLED_DEPTH) {
        im->disabled_stack[im->disabled_depth++] = disabled ? 1u : 0u;
        if (disabled) {
            im->disabled_count++;
        }
    }
}

void wui_tk_imm_end_disabled(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->disabled_depth > 0u) {
        uint8_t was = im->disabled_stack[--im->disabled_depth];
        if (was != 0u && im->disabled_count > 0u) {
            im->disabled_count--;
        }
    }
}

void wui_tk_imm_push_id(wui_tk_imm_ctx *ctx, wui_tk_str id) {
    if (!ctx || !ctx->impl) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->id_depth < IMM_MAX_ID_DEPTH) {
        wui_tk_id seed = im->id_depth == 0u ? WUI_TK_FNV1A64_BASIS : im->id_stack[im->id_depth - 1u];
        im->id_stack[im->id_depth++] = wui_tk_id_hash_str(id, seed);
    }
}

void wui_tk_imm_push_id_int(wui_tk_imm_ctx *ctx, int64_t id) {
    if (!ctx || !ctx->impl) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->id_depth < IMM_MAX_ID_DEPTH) {
        wui_tk_id seed = im->id_depth == 0u ? WUI_TK_FNV1A64_BASIS : im->id_stack[im->id_depth - 1u];
        im->id_stack[im->id_depth++] = wui_tk_id_hash_i64(id, seed);
    }
}

void wui_tk_imm_pop_id(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return;
    }
    if (ctx->impl->id_depth > 0u) {
        ctx->impl->id_depth--;
    }
}

void wui_tk_imm_set_next_item_width(wui_tk_imm_ctx *ctx, float width) {
    if (!ctx || !ctx->impl) {
        return;
    }
    ctx->impl->next_item_width = width > 0.0f ? width : 0.0f;
}

wui_tk_rect2f wui_tk_imm_last_item_rect(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f);
    }
    return ctx->impl->last_item_rect;
}

wui_tk_vec2f wui_tk_imm_cursor_pos(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return wui_tk_vec2f_make(0.0f, 0.0f);
    }
    return ctx->impl->cursor;
}

void wui_tk_imm_set_cursor_pos(wui_tk_imm_ctx *ctx, wui_tk_vec2f pos) {
    if (!ctx || !ctx->impl) {
        return;
    }
    ctx->impl->cursor = pos;
}

wui_tk_vec2f wui_tk_imm_content_region_avail(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return wui_tk_vec2f_make(0.0f, 0.0f);
    }
    const struct wui_tk_imm_impl *im = ctx->impl;
    float pad_x = imm_roundf(imm_px(im, im->metrics.frame_padding_x));
    float pad_y = imm_roundf(imm_px(im, im->metrics.frame_padding_y));
    float w = wui_tk_max_f(0.0f, (im->slice_bounds.x + im->slice_bounds.width - pad_x) - im->cursor.x);
    float h = wui_tk_max_f(0.0f, (im->slice_bounds.y + im->slice_bounds.height - pad_y) - im->cursor.y);
    return wui_tk_vec2f_make(w, h);
}

static bool imm_button_impl(wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size, bool primary) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float standard_h = wui_tk_metrics_frame_height(&im->metrics);
    wui_tk_vec2f measured = wui_tk_measure_button(&im->metrics, im->fonts, label, primary);
    float w = size.x > 0.0f ? size.x : imm_consume_next_width(im, measured.x);
    float h = size.y > 0.0f ? size.y : standard_h;

    wui_tk_rect2f rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, w, h);
    wui_tk_id id = imm_resolve_id(im, label);
    imm_submit_item(im, rect, id, WUI_TK_CURSOR_HAND, true);

    bool hovered = imm_item_hovered(im, id, false);
    bool held = imm_item_active(im, id);
    bool clicked = imm_item_clicked(im, id, WUI_TK_MOUSE_LEFT);

    uint32_t flags = WUI_TK_STATE_NONE;
    if (primary) flags |= WUI_TK_STATE_PRIMARY;
    if (hovered) flags |= WUI_TK_STATE_HOVERED;
    if (held) flags |= WUI_TK_STATE_ACTIVE;
    if (imm_is_disabled(im)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = im->active_slice->op_count;
    (void)wui_tk_paint_button(im->active_slice, &im->palette, &im->metrics, im->fonts, rect, label, flags);
    uint32_t op_end = im->active_slice->op_count;

    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    imm_record_audit(
        im, id,
        primary ? WUI_TK_AUDIT_WIDGET_PRIMARY_BUTTON : WUI_TK_AUDIT_WIDGET_BUTTON,
        op_first, op_end, rect, parsed.display,
        size.x == 0.0f, size.y == 0.0f, primary, standard_h);
    return clicked;
}

bool wui_tk_imm_button(wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size) {
    return imm_button_impl(ctx, label, size, false);
}

bool wui_tk_imm_primary_button(wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size) {
    return imm_button_impl(ctx, label, size, true);
}

bool wui_tk_imm_icon_button(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str icon_utf8,
    wui_tk_str tooltip,
    float side_px,
    bool selected,
    bool solid_selected) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float standard_h = wui_tk_metrics_frame_height(&im->metrics);
    float side = side_px > 0.0f ? side_px : standard_h;

    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##IconBtn"));
    wui_tk_rect2f rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, side, side);
    wui_tk_id id = imm_resolve_id(im, WUI_TK_LIT("##Icon"));
    imm_submit_item(im, rect, id, WUI_TK_CURSOR_HAND, true);

    bool hovered = imm_item_hovered(im, id, false);
    bool held = imm_item_active(im, id);
    bool clicked = imm_item_clicked(im, id, WUI_TK_MOUSE_LEFT);

    uint32_t flags = WUI_TK_STATE_NONE;
    if (hovered) flags |= WUI_TK_STATE_HOVERED;
    if (held) flags |= WUI_TK_STATE_ACTIVE;
    if (selected) flags |= WUI_TK_STATE_SELECTED;
    if (solid_selected) flags |= WUI_TK_STATE_SOLID_SELECTED;
    if (imm_is_disabled(im)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = im->active_slice->op_count;
    (void)wui_tk_paint_icon_button(im->active_slice, &im->palette, &im->metrics, im->fonts, rect, icon_utf8, flags);
    uint32_t op_end = im->active_slice->op_count;

    imm_record_audit(
        im, id, WUI_TK_AUDIT_WIDGET_ICON_BUTTON, op_first, op_end,
        rect, icon_utf8, side_px <= 0.0f, side_px <= 0.0f, false, standard_h);

    if (!wui_tk_str_is_empty(tooltip)) {
        wui_tk_imm_item_tooltip(ctx, tooltip);
    }
    wui_tk_imm_pop_id(ctx);
    return clicked;
}

bool wui_tk_imm_checkbox(wui_tk_imm_ctx *ctx, wui_tk_str label, bool *io_checked) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice || !io_checked) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float frame_h = wui_tk_metrics_frame_height(&im->metrics);
    float box_side = wui_tk_min_f(frame_h, imm_roundf(imm_px(im, 18.0f)));
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    float font_px = imm_roundf(imm_px(im, im->metrics.body_size));
    float text_w = wui_tk_ui_measure_text(im->fonts, WUI_TK_FONT_REGULAR, font_px, parsed.display, 0.0f).x;
    float total_w = box_side + (wui_tk_str_is_empty(parsed.display) ? 0.0f : (imm_px(im, 8.0f) + text_w));

    wui_tk_rect2f rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, total_w, frame_h);
    wui_tk_id id = imm_resolve_id(im, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##Checkbox"));
    imm_submit_item(im, rect, id, WUI_TK_CURSOR_HAND, true);

    bool clicked = imm_item_clicked(im, id, WUI_TK_MOUSE_LEFT);
    if (clicked) {
        *io_checked = !(*io_checked);
    }

    uint32_t flags = WUI_TK_STATE_NONE;
    if (*io_checked) flags |= WUI_TK_STATE_CHECKED;
    if (imm_item_hovered(im, id, false)) flags |= WUI_TK_STATE_HOVERED;
    if (imm_is_disabled(im)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = im->active_slice->op_count;
    (void)wui_tk_paint_checkbox(im->active_slice, &im->palette, &im->metrics, im->fonts, rect, label, flags);
    uint32_t op_end = im->active_slice->op_count;

    imm_record_audit(
        im, id, WUI_TK_AUDIT_WIDGET_CHECKBOX, op_first, op_end,
        rect, parsed.display, true, true, false, frame_h);
    return clicked;
}

bool wui_tk_imm_selectable(wui_tk_imm_ctx *ctx, wui_tk_str label, bool selected, wui_tk_vec2f size) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float frame_h = wui_tk_metrics_frame_height(&im->metrics);
    float avail_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    float w = size.x > 0.0f ? size.x : imm_consume_next_width(im, avail_w);
    float h = size.y > 0.0f ? size.y : frame_h;

    wui_tk_rect2f rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, w, h);
    wui_tk_id id = imm_resolve_id(im, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##Selectable"));
    imm_submit_item(im, rect, id, WUI_TK_CURSOR_HAND, true);

    bool hovered = imm_item_hovered(im, id, false);
    bool held = imm_item_active(im, id);
    bool clicked = imm_item_clicked(im, id, WUI_TK_MOUSE_LEFT);
    bool disabled = imm_is_disabled(im);

    wui_tk_color fill = wui_tk_rgba(0u, 0u, 0u, 0u);
    if (held) fill = wui_tk_color_lighten(im->palette.surface_hover, 0.06f);
    else if (hovered) fill = im->palette.surface_hover;
    else if (selected) fill = im->palette.surface_raised;
    if (disabled) fill = wui_tk_color_with_alpha(fill, 0.5f);

    uint32_t op_first = im->active_slice->op_count;
    (void)wui_tk_slice_add_rect(
        im->active_slice, rect, fill, imm_px(im, 3.0f),
        wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);

    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    float pad_x = imm_px(im, 8.0f);
    wui_tk_rect2f text_frame = wui_tk_rect2f_make(
        rect.x + pad_x, rect.y, wui_tk_max_f(0.0f, rect.width - pad_x * 2.0f), rect.height);
    float font_px = imm_roundf(imm_px(im, im->metrics.body_size));
    wui_tk_color text_col = disabled ? im->palette.text_muted : im->palette.text_primary;
    (void)wui_tk_paint_aligned_text(
        im->active_slice, &im->metrics, im->fonts, text_frame, parsed.display,
        WUI_TK_FONT_REGULAR, font_px, text_col, false);
    uint32_t op_end = im->active_slice->op_count;

    imm_record_audit(
        im, id, WUI_TK_AUDIT_WIDGET_SELECTABLE, op_first, op_end,
        rect, parsed.display, size.x == 0.0f, size.y == 0.0f, false, frame_h);

    if (clicked && im->combo_recording) {
        im->open_combo_id = 0u;
    }
    return clicked;
}

bool wui_tk_imm_input_text(
    wui_tk_imm_ctx *ctx,
    wui_tk_str label,
    const wui_tk_imm_input_desc *desc,
    wui_tk_imm_text_buf *io_buf) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice || !io_buf) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_input_desc d;
    if (desc) {
        d = *desc;
    } else {
        memset(&d, 0, sizeof(d));
    }

    if (io_buf->cap > 0u && io_buf->data) {
        if (io_buf->len >= io_buf->cap) {
            io_buf->len = io_buf->cap - 1u;
        }
        io_buf->data[io_buf->len] = '\0';
    } else {
        io_buf->len = 0u;
    }

    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    float frame_h = wui_tk_metrics_frame_height(&im->metrics);
    float avail_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    float default_w = wui_tk_min_f(avail_w, imm_px(im, 220.0f));
    float box_w = d.size.x > 0.0f ? d.size.x : imm_consume_next_width(im, default_w);
    float box_h = d.size.y > 0.0f ? d.size.y : frame_h;

    float font_px = imm_roundf(imm_px(im, im->metrics.body_size));
    float label_gap = imm_px(im, 6.0f);
    float label_w = wui_tk_str_is_empty(parsed.display)
        ? 0.0f
        : (label_gap + wui_tk_ui_measure_text(im->fonts, WUI_TK_FONT_REGULAR, font_px, parsed.display, 0.0f).x);

    wui_tk_rect2f box_rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, box_w, box_h);
    wui_tk_rect2f item_rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, box_w + label_w, box_h);
    wui_tk_id id = imm_resolve_id(im, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##Input"));
    imm_submit_item(im, item_rect, id, WUI_TK_CURSOR_TEXT_INPUT, true);

    imm_text_field_state *st = imm_get_text_state(im, id);
    if (!st) {
        return false;
    }
    wui_tk_str cur_str = wui_tk_str_from(io_buf->data, io_buf->len);
    st->cursor_byte = imm_clamp_utf8_boundary(cur_str, st->cursor_byte);
    st->sel_anchor_byte = imm_clamp_utf8_boundary(cur_str, st->sel_anchor_byte);

    float pad_x = imm_roundf(imm_px(im, 8.0f));
    float text_origin_x = box_rect.x + pad_x - st->scroll_x;

    bool disabled = imm_is_disabled(im);
    bool was_focused = (im->focused_field_id == id);
    bool focus_requested = (im->request_focus_next != 0u);
    if (focus_requested) {
        im->request_focus_next = 0u;
    }
    bool clicked_box = !disabled && imm_item_hovered(im, id, false) &&
        im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u &&
        wui_tk_rect2f_contains(box_rect, im->input.mouse_pos);

    if ((clicked_box || focus_requested) && !was_focused) {
        im->focused_field_id = id;
        was_focused = true;
        st->last_blink_ms = im->input.now_ms;
        st->initialized = 1u;
        if ((d.flags & WUI_TK_INPUT_AUTO_SELECT_ALL) != 0u || focus_requested) {
            st->sel_anchor_byte = 0u;
            st->cursor_byte = io_buf->len;
        } else {
            size_t hit = imm_hit_test_caret_x(im, font_px, text_origin_x, cur_str, im->input.mouse_pos.x);
            st->cursor_byte = hit;
            st->sel_anchor_byte = hit;
        }
    } else if (clicked_box && was_focused) {
        st->last_blink_ms = im->input.now_ms;
        if (im->input.mouse_double_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
            st->sel_anchor_byte = 0u;
            st->cursor_byte = io_buf->len;
        } else {
            size_t hit = imm_hit_test_caret_x(im, font_px, text_origin_x, cur_str, im->input.mouse_pos.x);
            st->cursor_byte = hit;
            if ((im->input.mods & WUI_TK_MOD_SHIFT) == 0u) {
                st->sel_anchor_byte = hit;
            }
        }
    } else if (was_focused && imm_item_active(im, id) &&
               im->input.mouse_down[WUI_TK_MOUSE_LEFT] != 0u &&
               fabsf(im->input.mouse_pos.x - im->input.mouse_click_origin[WUI_TK_MOUSE_LEFT].x) >= 2.0f) {
        size_t hit = imm_hit_test_caret_x(im, font_px, text_origin_x, cur_str, im->input.mouse_pos.x);
        st->cursor_byte = hit;
    }

    bool focused = (im->focused_field_id == id) && !disabled;
    bool read_only = (d.flags & WUI_TK_INPUT_READ_ONLY) != 0u;
    bool modified = false;
    bool enter_pressed = false;

    if (focused) {
        bool shift = (im->input.mods & WUI_TK_MOD_SHIFT) != 0u;
        bool ctrl_word = (im->input.mods & (WUI_TK_MOD_CTRL | WUI_TK_MOD_ALT)) != 0u;
        bool cmd = imm_primary_mod(im);

        for (size_t k = 0u; k < im->input.keys_pressed_count; k++) {
            uint32_t kc = im->input.keys_pressed[k].keycode;
            cur_str = wui_tk_str_from(io_buf->data, io_buf->len);
            size_t s0 = st->cursor_byte < st->sel_anchor_byte ? st->cursor_byte : st->sel_anchor_byte;
            size_t s1 = st->cursor_byte > st->sel_anchor_byte ? st->cursor_byte : st->sel_anchor_byte;

            if (kc == WUI_TK_KEY_LEFT) {
                st->cursor_byte = ctrl_word ? imm_prev_word(cur_str, st->cursor_byte)
                                            : imm_prev_grapheme(cur_str, st->cursor_byte);
                if (!shift) st->sel_anchor_byte = st->cursor_byte;
            } else if (kc == WUI_TK_KEY_RIGHT) {
                st->cursor_byte = ctrl_word ? imm_next_word(cur_str, st->cursor_byte)
                                            : imm_next_grapheme(cur_str, st->cursor_byte);
                if (!shift) st->sel_anchor_byte = st->cursor_byte;
            } else if (kc == WUI_TK_KEY_HOME) {
                st->cursor_byte = 0u;
                if (!shift) st->sel_anchor_byte = 0u;
            } else if (kc == WUI_TK_KEY_END) {
                st->cursor_byte = io_buf->len;
                if (!shift) st->sel_anchor_byte = io_buf->len;
            } else if (cmd && kc == WUI_TK_KEY_A) {
                st->sel_anchor_byte = 0u;
                st->cursor_byte = io_buf->len;
            } else if (cmd && kc == WUI_TK_KEY_C) {
                if (s1 > s0) {
                    imm_clipboard_set(im, wui_tk_str_slice(cur_str, s0, s1));
                }
            } else if (cmd && kc == WUI_TK_KEY_X && !read_only) {
                if (s1 > s0) {
                    imm_push_undo(st, io_buf);
                    imm_clipboard_set(im, wui_tk_str_slice(cur_str, s0, s1));
                    if (imm_replace_text_range(io_buf, s0, s1, wui_tk_str_from(NULL, 0u))) {
                        st->cursor_byte = s0;
                        st->sel_anchor_byte = s0;
                        modified = true;
                    }
                }
            } else if (cmd && kc == WUI_TK_KEY_V && !read_only) {
                wui_tk_str clip = imm_clipboard_get(im);
                if (!wui_tk_str_is_empty(clip)) {
                    imm_push_undo(st, io_buf);
                    if (imm_replace_text_range(io_buf, s0, s1, clip)) {
                        size_t inserted = io_buf->len - (cur_str.len - (s1 - s0));
                        st->cursor_byte = s0 + inserted;
                        st->sel_anchor_byte = st->cursor_byte;
                        modified = true;
                    }
                }
            } else if (cmd && kc == WUI_TK_KEY_Z && !read_only) {
                if (st->undo_count > 0u) {
                    uint32_t top = --st->undo_count;
                    size_t copy_len = st->undo_lens[top];
                    if (io_buf->cap > 0u && io_buf->data) {
                        if (copy_len >= io_buf->cap) {
                            copy_len = io_buf->cap - 1u;
                        }
                        if (copy_len > 0u) {
                            memcpy(io_buf->data, st->undo_bufs[top], copy_len);
                        }
                        io_buf->data[copy_len] = '\0';
                        io_buf->len = copy_len;
                        st->cursor_byte = copy_len;
                        st->sel_anchor_byte = copy_len;
                        modified = true;
                    }
                    free(st->undo_bufs[top]);
                    st->undo_bufs[top] = NULL;
                    st->undo_lens[top] = 0u;
                }
            } else if (kc == WUI_TK_KEY_BACKSPACE && !read_only) {
                if (s1 > s0) {
                    imm_push_undo(st, io_buf);
                    if (imm_replace_text_range(io_buf, s0, s1, wui_tk_str_from(NULL, 0u))) {
                        st->cursor_byte = s0;
                        st->sel_anchor_byte = s0;
                        modified = true;
                    }
                } else if (st->cursor_byte > 0u) {
                    size_t prev = ctrl_word ? imm_prev_word(cur_str, st->cursor_byte)
                                            : imm_prev_grapheme(cur_str, st->cursor_byte);
                    imm_push_undo(st, io_buf);
                    if (imm_replace_text_range(io_buf, prev, st->cursor_byte, wui_tk_str_from(NULL, 0u))) {
                        st->cursor_byte = prev;
                        st->sel_anchor_byte = prev;
                        modified = true;
                    }
                }
            } else if (kc == WUI_TK_KEY_DELETE && !read_only) {
                if (s1 > s0) {
                    imm_push_undo(st, io_buf);
                    if (imm_replace_text_range(io_buf, s0, s1, wui_tk_str_from(NULL, 0u))) {
                        st->cursor_byte = s0;
                        st->sel_anchor_byte = s0;
                        modified = true;
                    }
                } else if (st->cursor_byte < io_buf->len) {
                    size_t next = ctrl_word ? imm_next_word(cur_str, st->cursor_byte)
                                            : imm_next_grapheme(cur_str, st->cursor_byte);
                    imm_push_undo(st, io_buf);
                    if (imm_replace_text_range(io_buf, st->cursor_byte, next, wui_tk_str_from(NULL, 0u))) {
                        st->sel_anchor_byte = st->cursor_byte;
                        modified = true;
                    }
                }
            } else if (kc == WUI_TK_KEY_RETURN) {
                enter_pressed = true;
                im->focused_field_id = 0u;
                focused = false;
            } else if (kc == WUI_TK_KEY_ESCAPE) {
                im->focused_field_id = 0u;
                focused = false;
            }
        }

        if (focused && !read_only && !wui_tk_str_is_empty(im->input.text_input)) {
            cur_str = wui_tk_str_from(io_buf->data, io_buf->len);
            size_t s0 = st->cursor_byte < st->sel_anchor_byte ? st->cursor_byte : st->sel_anchor_byte;
            size_t s1 = st->cursor_byte > st->sel_anchor_byte ? st->cursor_byte : st->sel_anchor_byte;
            imm_push_undo(st, io_buf);
            size_t prev_len = io_buf->len;
            if (imm_replace_text_range(io_buf, s0, s1, im->input.text_input)) {
                size_t inserted = io_buf->len - (prev_len - (s1 - s0));
                st->cursor_byte = s0 + inserted;
                st->sel_anchor_byte = st->cursor_byte;
                modified = true;
            }
        }
    }

    /* Update horizontal scroll to keep cursor visible inside box. */
    cur_str = wui_tk_str_from(io_buf->data, io_buf->len);
    float caret_rel_x = st->cursor_byte > 0u
        ? wui_tk_ui_measure_text(
              im->fonts, WUI_TK_FONT_REGULAR, font_px,
              wui_tk_str_slice(cur_str, 0u, st->cursor_byte), 0.0f).x
        : 0.0f;
    float visible_w = wui_tk_max_f(1.0f, box_w - pad_x * 2.0f);
    if (caret_rel_x - st->scroll_x > visible_w) {
        st->scroll_x = caret_rel_x - visible_w;
    } else if (caret_rel_x - st->scroll_x < 0.0f) {
        st->scroll_x = caret_rel_x;
    }
    if (st->scroll_x < 0.0f) {
        st->scroll_x = 0.0f;
    }

    uint32_t flags = WUI_TK_STATE_NONE;
    if (imm_item_hovered(im, id, false)) flags |= WUI_TK_STATE_HOVERED;
    if (focused) flags |= WUI_TK_STATE_FOCUSED;
    if (disabled) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = im->active_slice->op_count;
    (void)wui_tk_paint_input(
        im->active_slice, &im->palette, &im->metrics, im->fonts, box_rect,
        cur_str, d.hint, st->cursor_byte, st->sel_anchor_byte, st->scroll_x, flags);

    if (!wui_tk_str_is_empty(parsed.display)) {
        wui_tk_rect2f label_frame = wui_tk_rect2f_make(
            box_rect.x + box_rect.width + label_gap, box_rect.y,
            wui_tk_max_f(0.0f, item_rect.width - box_rect.width - label_gap), box_rect.height);
        wui_tk_color label_col = disabled ? im->palette.text_muted : im->palette.text_primary;
        (void)wui_tk_paint_aligned_text(
            im->active_slice, &im->metrics, im->fonts, label_frame, parsed.display,
            WUI_TK_FONT_REGULAR, font_px, label_col, false);
    }
    uint32_t op_end = im->active_slice->op_count;

    imm_record_audit(
        im, id, WUI_TK_AUDIT_WIDGET_INPUT, op_first, op_end,
        box_rect, parsed.display, d.size.x == 0.0f, d.size.y == 0.0f, false, frame_h);

    return (d.flags & WUI_TK_INPUT_ENTER_RETURNS_TRUE) != 0u ? enter_pressed : modified;
}

static bool imm_scrub_scalar_box(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    double *io_val,
    double speed,
    double min_val,
    double max_val,
    wui_tk_str format,
    bool is_int,
    uint32_t flags) {
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_id id = imm_resolve_id(im, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Scrub"));
    imm_scrub_state *st = imm_get_scrub_state(im, id);
    if (!st) {
        return false;
    }

    float avail_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    float default_w = wui_tk_clamp_f(avail_w, imm_px(im, 60.0f), imm_px(im, 160.0f));
    float width = imm_consume_next_width(im, default_w);
    float height = wui_tk_metrics_frame_height(&im->metrics);
    bool has_bounds = (max_val > min_val) || (flags & WUI_TK_SCRUB_ALWAYS_CLAMP) != 0u;

    if (st->editing_text != 0u && !imm_is_disabled(im)) {
        wui_tk_imm_set_next_item_width(ctx, width);
        wui_tk_imm_input_desc idesc;
        memset(&idesc, 0, sizeof(idesc));
        idesc.flags = WUI_TK_INPUT_AUTO_SELECT_ALL | WUI_TK_INPUT_ENTER_RETURNS_TRUE;
        wui_tk_imm_text_buf tbuf;
        tbuf.data = st->edit_buf;
        tbuf.len = st->edit_len;
        tbuf.cap = sizeof(st->edit_buf);

        wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Scrub"));
        bool committed = wui_tk_imm_input_text(ctx, WUI_TK_LIT("##ScrubEdit"), &idesc, &tbuf);
        st->edit_len = tbuf.len;
        wui_tk_id edit_id = im->last_item_id;
        wui_tk_imm_pop_id(ctx);

        if (committed || im->focused_field_id != edit_id) {
            st->editing_text = 0u;
            char *end_ptr = NULL;
            double parsed = strtod(st->edit_buf, &end_ptr);
            if (end_ptr && end_ptr > st->edit_buf && isfinite(parsed)) {
                if (has_bounds && max_val >= min_val) {
                    parsed = parsed < min_val ? min_val : (parsed > max_val ? max_val : parsed);
                }
                if (is_int) {
                    parsed = floor(parsed + 0.5);
                }
                if (parsed != *io_val) {
                    *io_val = parsed;
                    return true;
                }
            }
        }
        return false;
    }

    wui_tk_rect2f rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, width, height);
    imm_submit_item(im, rect, id, WUI_TK_CURSOR_RESIZE_EW, true);

    bool hovered = imm_item_hovered(im, id, false);
    bool active = imm_item_active(im, id);
    bool disabled = imm_is_disabled(im);
    bool changed = false;

    if (!disabled && hovered && im->input.mouse_double_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
        st->editing_text = 1u;
        st->dragged_during_press = 0u;
        int n = is_int
            ? snprintf(st->edit_buf, sizeof(st->edit_buf), "%lld", (long long)llround(*io_val))
            : snprintf(st->edit_buf, sizeof(st->edit_buf), "%.4g", *io_val);
        st->edit_len = n > 0 ? (size_t)n : 0u;
        if (st->edit_len >= sizeof(st->edit_buf)) {
            st->edit_len = sizeof(st->edit_buf) - 1u;
        }
        im->active_id = 0u;
        im->request_focus_next = 1u;
    } else if (!disabled && active) {
        if (im->prev_active_id != id) {
            st->dragged_during_press = 0u;
            st->drag_accum = *io_val;
        }
        float dx = im->input.mouse_delta.x;
        if (fabsf(im->input.mouse_pos.x - im->input.mouse_click_origin[WUI_TK_MOUSE_LEFT].x) >= 2.0f) {
            st->dragged_during_press = 1u;
        }
        if (st->dragged_during_press != 0u && dx != 0.0f) {
            double step_scale = ((im->input.mods & WUI_TK_MOD_SHIFT) != 0u) ? 0.1 : 1.0;
            double eff_speed = speed > 0.0 ? speed : 1.0;
            st->drag_accum += (double)dx * eff_speed * step_scale;
            double next_val = st->drag_accum;
            if (has_bounds && max_val >= min_val) {
                next_val = next_val < min_val ? min_val : (next_val > max_val ? max_val : next_val);
            }
            if (is_int) {
                next_val = floor(next_val + 0.5);
            }
            if (next_val != *io_val) {
                *io_val = next_val;
                changed = true;
            }
        }
    }

    char fmt_buf[64];
    const char *fmt_c = is_int ? "%lld" : "%.1f";
    if (!wui_tk_str_is_empty(format) && format.len < sizeof(fmt_buf)) {
        memcpy(fmt_buf, format.data, format.len);
        fmt_buf[format.len] = '\0';
        fmt_c = fmt_buf;
    }
    char disp[128];
    int dn = is_int
        ? snprintf(disp, sizeof(disp), fmt_c, (long long)llround(*io_val))
        : snprintf(disp, sizeof(disp), fmt_c, *io_val);
    size_t disp_len = dn > 0 ? (size_t)dn : 0u;
    if (disp_len >= sizeof(disp)) {
        disp_len = sizeof(disp) - 1u;
    }
    wui_tk_str disp_str = wui_tk_str_from(disp, disp_len);

    uint32_t pflags = WUI_TK_STATE_NONE;
    if (hovered) pflags |= WUI_TK_STATE_HOVERED;
    if (active) pflags |= WUI_TK_STATE_ACTIVE;
    if (disabled) pflags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = im->active_slice->op_count;
    (void)wui_tk_paint_scrub_box(
        im->active_slice, &im->palette, &im->metrics, im->fonts, rect, disp_str, '\0', pflags);
    uint32_t op_end = im->active_slice->op_count;

    imm_record_audit(
        im, id, WUI_TK_AUDIT_WIDGET_SCRUB_BOX, op_first, op_end,
        rect, disp_str, false, true, false, height);
    return changed;
}

bool wui_tk_imm_scrub_float(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str label,
    float *io_value,
    const wui_tk_imm_scrub_float_desc *desc) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice || !io_value) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_scrub_float_desc d;
    if (desc) {
        d = *desc;
    } else {
        memset(&d, 0, sizeof(d));
    }
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    if (!wui_tk_str_is_empty(parsed.display)) {
        float frame_h = wui_tk_metrics_frame_height(&im->metrics);
        float font_px = imm_roundf(imm_px(im, im->metrics.body_size));
        float lw = wui_tk_ui_measure_text(im->fonts, WUI_TK_FONT_REGULAR, font_px, parsed.display, 0.0f).x;
        wui_tk_rect2f lrect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, lw, frame_h);
        (void)wui_tk_paint_aligned_text(
            im->active_slice, &im->metrics, im->fonts, lrect, parsed.display,
            WUI_TK_FONT_REGULAR, font_px, im->palette.text_secondary, false);
        imm_submit_item(im, lrect, 0u, WUI_TK_CURSOR_ARROW, true);
        wui_tk_imm_same_line(ctx, 0.0f, imm_px(im, 8.0f));
    }

    double scalar = (double)(*io_value);
    bool changed = imm_scrub_scalar_box(
        ctx, id_str, &scalar, (double)d.speed, (double)d.min_value, (double)d.max_value,
        d.format, false, d.flags);
    if (changed) {
        *io_value = (float)scalar;
    }
    return changed;
}

bool wui_tk_imm_scrub_int(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str label,
    int32_t *io_value,
    const wui_tk_imm_scrub_int_desc *desc) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice || !io_value) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_scrub_int_desc d;
    if (desc) {
        d = *desc;
    } else {
        memset(&d, 0, sizeof(d));
    }
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    if (!wui_tk_str_is_empty(parsed.display)) {
        float frame_h = wui_tk_metrics_frame_height(&im->metrics);
        float font_px = imm_roundf(imm_px(im, im->metrics.body_size));
        float lw = wui_tk_ui_measure_text(im->fonts, WUI_TK_FONT_REGULAR, font_px, parsed.display, 0.0f).x;
        wui_tk_rect2f lrect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, lw, frame_h);
        (void)wui_tk_paint_aligned_text(
            im->active_slice, &im->metrics, im->fonts, lrect, parsed.display,
            WUI_TK_FONT_REGULAR, font_px, im->palette.text_secondary, false);
        imm_submit_item(im, lrect, 0u, WUI_TK_CURSOR_ARROW, true);
        wui_tk_imm_same_line(ctx, 0.0f, imm_px(im, 8.0f));
    }

    double scalar = (double)(*io_value);
    bool changed = imm_scrub_scalar_box(
        ctx, id_str, &scalar, (double)d.speed, (double)d.min_value, (double)d.max_value,
        d.format, true, d.flags);
    if (changed) {
        *io_value = (int32_t)llround(scalar);
    }
    return changed;
}

bool wui_tk_imm_zoom_scrollbar(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_rect2f rect,
    double total_range,
    double min_view_span,
    double *io_view_start,
    double *io_view_end,
    wui_tk_zoom_scroll_state *state,
    bool *out_fit_requested) {
    if (out_fit_requested) {
        *out_fit_requested = false;
    }
    if (!ctx || !ctx->impl || !ctx->impl->active_slice ||
        !io_view_start || !io_view_end || !state) {
        return false;
    }
    if (rect.width <= 4.0f || rect.height <= 4.0f) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;

    double min_span = min_view_span > 1e-6 ? min_view_span : 1e-6;
    double range = total_range > *io_view_end ? total_range : *io_view_end;
    if (range < min_span) range = min_span;
    if (state->drag_part != 0) range = state->drag_range;

    double max_start = range - min_span;
    if (max_start < 0.0) max_start = 0.0;
    double clamped_start = *io_view_start < 0.0 ? 0.0 : (*io_view_start > max_start ? max_start : *io_view_start);
    double clamped_end = *io_view_end < clamped_start + min_span ? clamped_start + min_span : (*io_view_end > range ? range : *io_view_end);

    float radius = wui_tk_clamp_f(rect.height * 0.34f, imm_px(im, 3.5f), imm_px(im, 5.5f));
    float pad_x = radius + imm_px(im, 3.0f);
    float track_left = rect.x + pad_x;
    float track_right = wui_tk_max_f(track_left + 1.0f, rect.x + rect.width - pad_x);
    float track_span = track_right - track_left;

    float t0 = (float)(clamped_start / range);
    float t1 = (float)(clamped_end / range);
    float draw_x0 = track_left + wui_tk_clamp_f(t0, 0.0f, 1.0f) * track_span;
    float draw_x1 = track_left + wui_tk_clamp_f(t1, 0.0f, 1.0f) * track_span;
    float min_vis = wui_tk_min_f(track_span, radius * 2.6f);
    if (draw_x1 - draw_x0 < min_vis) {
        float c = wui_tk_clamp_f((draw_x0 + draw_x1) * 0.5f, track_left + min_vis * 0.5f, track_right - min_vis * 0.5f);
        draw_x0 = c - min_vis * 0.5f;
        draw_x1 = c + min_vis * 0.5f;
    }

    wui_tk_id id = imm_resolve_id(im, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##ZoomScroll"));
    imm_submit_item(im, rect, id, WUI_TK_CURSOR_ARROW, false);

    bool hovered = imm_item_hovered(im, id, false);
    bool active = imm_item_active(im, id);
    bool just_activated = active && (im->prev_active_id != id || im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u);
    wui_tk_vec2f mouse = im->input.mouse_pos;

    int32_t hover_part = 0;
    float max_hit_r = wui_tk_max_f(radius + imm_px(im, 6.0f), rect.height * 0.7f);
    float hit_r = wui_tk_min_f(max_hit_r, wui_tk_max_f(radius + imm_px(im, 2.0f), (draw_x1 - draw_x0) * 0.3f));
    if (hovered) {
        float d0 = fabsf(mouse.x - draw_x0);
        float d1 = fabsf(mouse.x - draw_x1);
        if (d0 <= hit_r && d1 <= hit_r) hover_part = (d0 <= d1) ? 1 : 2;
        else if (d0 <= hit_r) hover_part = 1;
        else if (d1 <= hit_r) hover_part = 2;
        else if (mouse.x > draw_x0 && mouse.x < draw_x1) hover_part = 3;
    }

    bool changed = false;
    if (hovered && im->input.mouse_double_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
        state->drag_part = 0;
        *io_view_start = 0.0;
        *io_view_end = range;
        if (out_fit_requested) *out_fit_requested = true;
        changed = true;
    } else if (just_activated) {
        state->drag_range = range;
        state->drag_start = clamped_start;
        state->drag_end = clamped_end;
        state->drag_start_mouse_x = mouse.x;
        if (hover_part != 0) {
            state->drag_part = hover_part;
        } else {
            double span = clamped_end - clamped_start;
            double click_pos = ((double)(mouse.x - track_left) / (double)track_span) * range;
            if (click_pos < 0.0) click_pos = 0.0;
            if (click_pos > range) click_pos = range;
            double next_start = click_pos - span * 0.5;
            if (next_start < 0.0) next_start = 0.0;
            if (next_start > range - span) next_start = range - span;
            if (next_start < 0.0) next_start = 0.0;
            state->drag_start = next_start;
            state->drag_end = next_start + span;
            state->drag_part = 3;
            *io_view_start = state->drag_start;
            *io_view_end = state->drag_end;
            changed = true;
        }
    } else if (active && state->drag_part != 0) {
        double delta = ((double)(mouse.x - state->drag_start_mouse_x) / (double)track_span) * state->drag_range;
        if (state->drag_part == 1) {
            double ns = state->drag_start + delta;
            if (ns < 0.0) ns = 0.0;
            if (ns > state->drag_end - min_span) ns = state->drag_end - min_span;
            if (ns != *io_view_start || state->drag_end != *io_view_end) {
                *io_view_start = ns;
                *io_view_end = state->drag_end;
                changed = true;
            }
        } else if (state->drag_part == 2) {
            double ne = state->drag_end + delta;
            if (ne < state->drag_start + min_span) ne = state->drag_start + min_span;
            if (ne > state->drag_range) ne = state->drag_range;
            if (state->drag_start != *io_view_start || ne != *io_view_end) {
                *io_view_start = state->drag_start;
                *io_view_end = ne;
                changed = true;
            }
        } else if (state->drag_part == 3) {
            double span = state->drag_end - state->drag_start;
            double max_s = state->drag_range - span;
            if (max_s < 0.0) max_s = 0.0;
            double ns = state->drag_start + delta;
            if (ns < 0.0) ns = 0.0;
            if (ns > max_s) ns = max_s;
            double ne = ns + span;
            if (ns != *io_view_start || ne != *io_view_end) {
                *io_view_start = ns;
                *io_view_end = ne;
                changed = true;
            }
        }
    } else if (!active) {
        state->drag_part = 0;
    }

    int32_t active_part = state->drag_part != 0 ? state->drag_part : hover_part;
    if (active_part == 1 || active_part == 2) {
        im->requested_cursor = WUI_TK_CURSOR_RESIZE_EW;
    } else if (active_part == 3) {
        im->requested_cursor = WUI_TK_CURSOR_HAND;
    }

    if (changed) {
        clamped_start = *io_view_start < 0.0 ? 0.0 : (*io_view_start > max_start ? max_start : *io_view_start);
        clamped_end = *io_view_end < clamped_start + min_span ? clamped_start + min_span : (*io_view_end > range ? range : *io_view_end);
        draw_x0 = track_left + wui_tk_clamp_f((float)(clamped_start / range), 0.0f, 1.0f) * track_span;
        draw_x1 = track_left + wui_tk_clamp_f((float)(clamped_end / range), 0.0f, 1.0f) * track_span;
        if (draw_x1 - draw_x0 < min_vis) {
            float c = wui_tk_clamp_f((draw_x0 + draw_x1) * 0.5f, track_left + min_vis * 0.5f, track_right - min_vis * 0.5f);
            draw_x0 = c - min_vis * 0.5f;
            draw_x1 = c + min_vis * 0.5f;
        }
    }

    (void)wui_tk_paint_zoom_scrollbar(
        im->active_slice, &im->palette, &im->metrics, rect, draw_x0, draw_x1, active_part);
    return changed;
}

bool wui_tk_imm_begin_combo(wui_tk_imm_ctx *ctx, wui_tk_str id_str, wui_tk_str preview) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_parsed_label parsed = wui_tk_split_label(id_str);
    float avail_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    float default_w = wui_tk_min_f(avail_w, imm_px(im, 200.0f));
    float box_w = imm_consume_next_width(im, default_w);
    float frame_h = wui_tk_metrics_frame_height(&im->metrics);
    float font_px = imm_roundf(imm_px(im, im->metrics.body_size));
    float label_gap = imm_px(im, 6.0f);
    float label_w = wui_tk_str_is_empty(parsed.display)
        ? 0.0f
        : (label_gap + wui_tk_ui_measure_text(im->fonts, WUI_TK_FONT_REGULAR, font_px, parsed.display, 0.0f).x);

    wui_tk_rect2f box_rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, box_w, frame_h);
    wui_tk_rect2f item_rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, box_w + label_w, frame_h);
    wui_tk_id id = imm_resolve_id(im, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Combo"));
    imm_submit_item(im, item_rect, id, WUI_TK_CURSOR_HAND, true);

    bool clicked = imm_item_clicked(im, id, WUI_TK_MOUSE_LEFT);
    if (clicked && !imm_is_disabled(im)) {
        if (im->open_combo_id == id) {
            im->open_combo_id = 0u;
        } else {
            im->open_combo_id = id;
            im->open_combo_anchor = wui_tk_vec2f_make(box_rect.x, box_rect.y + box_rect.height + imm_px(im, 2.0f));
            im->open_combo_width = box_w;
            im->combo_opened_this_frame = 1u;
        }
    }
    bool is_open = (im->open_combo_id == id);
    bool hovered = imm_item_hovered(im, id, false);
    bool disabled = imm_is_disabled(im);

    wui_tk_color fill = disabled
        ? wui_tk_color_with_alpha(im->palette.field, 0.5f)
        : ((hovered || is_open) ? wui_tk_color_lighten(im->palette.field, 0.04f) : im->palette.field);
    wui_tk_color border = disabled
        ? wui_tk_rgba(0u, 0u, 0u, 0u)
        : (is_open ? im->palette.accent : im->palette.border_strong);
    float border_w = disabled ? 0.0f : wui_tk_max_f(1.0f, imm_roundf(im->metrics.scale));

    uint32_t op_first = im->active_slice->op_count;
    (void)wui_tk_slice_add_rect(
        im->active_slice, box_rect, fill, imm_px(im, 3.0f), border, border_w, WUI_TK_CORNER_ALL);

    float arrow_zone = imm_px(im, 22.0f);
    wui_tk_rect2f text_clip = wui_tk_rect2f_make(
        box_rect.x + imm_px(im, 8.0f), box_rect.y,
        wui_tk_max_f(1.0f, box_rect.width - imm_px(im, 8.0f) - arrow_zone), box_rect.height);
    if (wui_tk_slice_push_clip(im->active_slice, text_clip, true) == WUI_TK_OK) {
        if (!wui_tk_str_is_empty(preview)) {
            wui_tk_color pcol = disabled ? im->palette.text_muted : im->palette.text_primary;
            (void)wui_tk_paint_aligned_text(
                im->active_slice, &im->metrics, im->fonts, text_clip, preview,
                WUI_TK_FONT_REGULAR, font_px, pcol, false);
        }
        (void)wui_tk_slice_pop_clip(im->active_slice);
    }

    (void)wui_tk_slice_add_chevron(
        im->active_slice,
        wui_tk_vec2f_make(box_rect.x + box_rect.width - arrow_zone * 0.5f, box_rect.y + box_rect.height * 0.5f),
        imm_px(im, 8.0f),
        is_open ? -90.0f : 90.0f,
        disabled ? im->palette.text_muted : im->palette.text_secondary,
        imm_px(im, 1.5f));

    if (!wui_tk_str_is_empty(parsed.display)) {
        wui_tk_rect2f lframe = wui_tk_rect2f_make(
            box_rect.x + box_rect.width + label_gap, box_rect.y,
            wui_tk_max_f(0.0f, item_rect.width - box_rect.width - label_gap), box_rect.height);
        wui_tk_color lcol = disabled ? im->palette.text_muted : im->palette.text_primary;
        (void)wui_tk_paint_aligned_text(
            im->active_slice, &im->metrics, im->fonts, lframe, parsed.display,
            WUI_TK_FONT_REGULAR, font_px, lcol, false);
    }
    uint32_t op_end = im->active_slice->op_count;

    imm_record_audit(
        im, id, WUI_TK_AUDIT_WIDGET_COMBO, op_first, op_end,
        box_rect, preview, false, true, false, frame_h);

    if (!is_open) {
        return false;
    }

    float popup_h = imm_px(im, 220.0f);
    wui_tk_rect2f popup_rect = wui_tk_rect2f_make(
        im->open_combo_anchor.x, im->open_combo_anchor.y, im->open_combo_width, popup_h);
    if (wui_tk_slice_reset(&im->combo_slice, popup_rect) != WUI_TK_OK) {
        return false;
    }
    im->saved_combo_parent_slice = im->active_slice;
    im->saved_combo_parent_bounds = im->slice_bounds;
    im->saved_combo_cursor = im->cursor;
    im->saved_combo_prev_start = im->prev_item_start;
    im->saved_combo_prev_max_x = im->prev_item_max_x;
    im->saved_combo_row_max_y = im->row_max_y;
    im->saved_combo_prev_row_max_y = im->prev_row_max_y;

    im->active_slice = &im->combo_slice;
    im->slice_bounds = popup_rect;
    float pad_x = imm_roundf(imm_px(im, im->metrics.frame_padding_x));
    float pad_y = imm_roundf(imm_px(im, im->metrics.frame_padding_y));
    im->cursor = wui_tk_vec2f_make(popup_rect.x + pad_x * 0.5f, popup_rect.y + pad_y);
    im->prev_item_start = im->cursor;
    im->prev_item_max_x = im->cursor.x;
    im->row_max_y = im->cursor.y;
    im->combo_recording = 1u;

    /* Reserve background slot 0 in combo_slice. */
    (void)wui_tk_slice_add_rect(
        im->active_slice, popup_rect, im->palette.surface_raised, imm_px(im, 4.0f),
        im->palette.border, wui_tk_max_f(1.0f, imm_roundf(im->metrics.scale)), WUI_TK_CORNER_ALL);
    return true;
}

void wui_tk_imm_end_combo(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->combo_recording == 0u) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float pad_y = imm_roundf(imm_px(im, im->metrics.frame_padding_y));
    float final_h = wui_tk_max_f(
        wui_tk_metrics_frame_height(&im->metrics) + pad_y * 2.0f,
        im->row_max_y - im->slice_bounds.y + pad_y);
    if (im->combo_slice.op_count > 0u) {
        im->combo_slice.ops[0].bounds.height = final_h;
    }
    if (im->combo_slice.instance_count > 0u) {
        im->combo_slice.instances[0].height = final_h;
    }
    im->combo_slice.bounds.height = final_h;

    im->active_slice = im->saved_combo_parent_slice;
    im->slice_bounds = im->saved_combo_parent_bounds;
    im->cursor = im->saved_combo_cursor;
    im->prev_item_start = im->saved_combo_prev_start;
    im->prev_item_max_x = im->saved_combo_prev_max_x;
    im->row_max_y = im->saved_combo_row_max_y;
    im->prev_row_max_y = im->saved_combo_prev_row_max_y;
    im->combo_recording = 0u;
}

bool wui_tk_imm_begin_tab_bar(wui_tk_imm_ctx *ctx, wui_tk_str id_str) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->tab_depth >= IMM_MAX_TAB_DEPTH) {
        return false;
    }
    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##TabBar"));
    wui_tk_id bar_id = imm_resolve_id(im, WUI_TK_LIT("##Bar"));
    float bar_h = wui_tk_metrics_frame_height(&im->metrics);
    float avail_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);

    (void)wui_tk_slice_add_rect(
        im->active_slice,
        wui_tk_rect2f_make(im->cursor.x, im->cursor.y + bar_h - 1.0f, avail_w, 1.0f),
        im->palette.border, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);

    imm_tab_scope *sc = &im->tab_stack[im->tab_depth++];
    sc->bar_id = bar_id;
    sc->origin = im->cursor;
    sc->next_tab_x = im->cursor.x;
    sc->bar_height = bar_h;
    sc->content_start_y = im->cursor.y + bar_h + imm_px(im, 6.0f);
    sc->content_max_end_y = sc->content_start_y;
    sc->tab_index = 0u;
    return true;
}

bool wui_tk_imm_begin_tab_item(wui_tk_imm_ctx *ctx, wui_tk_str label) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice || ctx->impl->tab_depth == 0u) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_tab_scope *bar = &im->tab_stack[im->tab_depth - 1u];
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    wui_tk_id tab_id = imm_resolve_id(im, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##Tab"));

    wui_tk_id active_tab = imm_get_tab(im, bar->bar_id, bar->tab_index == 0u ? tab_id : 0u);
    bar->tab_index++;

    float font_px = imm_roundf(imm_px(im, im->metrics.body_size));
    float tab_w = ceilf(wui_tk_ui_measure_text(im->fonts, WUI_TK_FONT_REGULAR, font_px, parsed.display, 0.0f).x)
        + imm_px(im, 20.0f);
    wui_tk_rect2f tab_rect = wui_tk_rect2f_make(bar->next_tab_x, bar->origin.y, tab_w, bar->bar_height);
    bar->next_tab_x = tab_rect.x + tab_rect.width + imm_px(im, 2.0f);

    im->cursor = wui_tk_vec2f_make(tab_rect.x, tab_rect.y);
    imm_submit_item(im, tab_rect, tab_id, WUI_TK_CURSOR_HAND, true);

    if (imm_item_clicked(im, tab_id, WUI_TK_MOUSE_LEFT)) {
        imm_set_tab(im, bar->bar_id, tab_id);
        active_tab = tab_id;
    }
    bool selected = (active_tab == tab_id);

    uint32_t flags = WUI_TK_STATE_NONE;
    if (selected) flags |= WUI_TK_STATE_SELECTED;
    if (imm_item_hovered(im, tab_id, false)) flags |= WUI_TK_STATE_HOVERED;
    if (imm_is_disabled(im)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = im->active_slice->op_count;
    (void)wui_tk_paint_tab(im->active_slice, &im->palette, &im->metrics, im->fonts, tab_rect, label, flags);
    uint32_t op_end = im->active_slice->op_count;

    imm_record_audit(
        im, tab_id, WUI_TK_AUDIT_WIDGET_TAB, op_first, op_end,
        tab_rect, parsed.display, true, true, false, bar->bar_height);

    if (selected) {
        im->cursor = wui_tk_vec2f_make(bar->origin.x, bar->content_start_y);
        im->row_max_y = bar->content_start_y;
        return true;
    }
    return false;
}

void wui_tk_imm_end_tab_item(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->tab_depth == 0u) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_tab_scope *bar = &im->tab_stack[im->tab_depth - 1u];
    if (im->cursor.y > bar->content_max_end_y) {
        bar->content_max_end_y = im->cursor.y;
    }
}

void wui_tk_imm_end_tab_bar(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->tab_depth == 0u) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_tab_scope bar = im->tab_stack[--im->tab_depth];
    im->cursor = wui_tk_vec2f_make(bar.origin.x, bar.content_max_end_y);
    im->row_max_y = bar.content_max_end_y;
    wui_tk_imm_pop_id(ctx);
}

bool wui_tk_imm_tree_folder_row(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str label,
    wui_tk_str folder_icon_utf8,
    bool default_open,
    bool force_open) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_id key = imm_resolve_id(im, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##TreeRow"));
    bool open = imm_get_bool(im, key, default_open);

    float row_h = wui_tk_metrics_frame_height(&im->metrics);
    float width = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    wui_tk_rect2f rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, width, row_h);

    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##TreeRow"));
    wui_tk_id hit_id = imm_resolve_id(im, WUI_TK_LIT("##Folder"));
    imm_submit_item(im, rect, hit_id, WUI_TK_CURSOR_HAND, true);
    bool clicked = imm_item_clicked(im, hit_id, WUI_TK_MOUSE_LEFT);
    bool hovered = imm_item_hovered(im, hit_id, false);
    wui_tk_imm_pop_id(ctx);

    if (clicked && !force_open) {
        open = !open;
        imm_set_bool(im, key, open);
    }
    bool shown = open || force_open;

    uint32_t flags = WUI_TK_STATE_NONE;
    if (hovered) flags |= WUI_TK_STATE_HOVERED;
    if (shown) flags |= WUI_TK_STATE_OPEN;
    if (imm_is_disabled(im)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = im->active_slice->op_count;
    (void)wui_tk_paint_tree_row(
        im->active_slice, &im->palette, &im->metrics, im->fonts, rect, label, folder_icon_utf8, flags);
    uint32_t op_end = im->active_slice->op_count;

    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    imm_record_audit(
        im, hit_id, WUI_TK_AUDIT_WIDGET_TREE_ROW, op_first, op_end,
        rect, parsed.display, true, true, false, row_h);
    return shown;
}

wui_tk_splitter_action wui_tk_imm_splitter(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_splitter_edge edge,
    bool area_before,
    float *io_size,
    float min_size,
    float max_size) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice || !io_size) {
        return WUI_TK_SPLITTER_NONE;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_id id = imm_resolve_id(im, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Splitter"));
    bool along_x = (edge.axis == WUI_TK_SPLITTER_X);
    float pos = edge.position;
    float grab = edge.gap * 0.5f + imm_px(im, 4.0f);
    wui_tk_rect2f bounds = along_x
        ? wui_tk_rect2f_make(pos - grab, edge.start, grab * 2.0f, wui_tk_max_f(1.0f, edge.end - edge.start))
        : wui_tk_rect2f_make(edge.start, pos - grab, wui_tk_max_f(1.0f, edge.end - edge.start), grab * 2.0f);

    wui_tk_cursor split_cursor = along_x ? WUI_TK_CURSOR_RESIZE_EW : WUI_TK_CURSOR_RESIZE_NS;
    imm_submit_item(im, bounds, id, split_cursor, false);

    bool hovered = imm_item_hovered(im, id, false);
    bool held = imm_item_active(im, id);
    wui_tk_splitter_action action = WUI_TK_SPLITTER_NONE;

    if (held) {
        if (im->input.mouse_double_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
            action = WUI_TK_SPLITTER_DOUBLE_CLICK;
        } else {
            float delta = along_x ? im->input.mouse_delta.x : im->input.mouse_delta.y;
            if (delta != 0.0f) {
                float lo = wui_tk_min_f(min_size, *io_size);
                float hi = wui_tk_max_f(max_size, *io_size);
                float resized = wui_tk_clamp_f(*io_size + (area_before ? delta : -delta), lo, hi);
                if (resized != *io_size) {
                    pos += area_before ? (resized - *io_size) : (*io_size - resized);
                    *io_size = resized;
                    action = WUI_TK_SPLITTER_MOVE;
                }
            }
        }
    }

    if (hovered || held) {
        im->requested_cursor = split_cursor;
        float thick = imm_px(im, 2.0f);
        wui_tk_rect2f bar = along_x
            ? wui_tk_rect2f_make(pos - thick * 0.5f, edge.start, thick, wui_tk_max_f(1.0f, edge.end - edge.start))
            : wui_tk_rect2f_make(edge.start, pos - thick * 0.5f, wui_tk_max_f(1.0f, edge.end - edge.start), thick);
        (void)wui_tk_slice_add_rect(
            im->active_slice, bar, held ? im->palette.accent : im->palette.accent_hover,
            0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
    }
    return action;
}

bool wui_tk_imm_menu_item(
    wui_tk_imm_ctx *ctx,
    wui_tk_str label,
    wui_tk_str shortcut,
    bool checked,
    bool enabled) {
    if (!ctx || !ctx->impl || !ctx->impl->active_slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    float font_px = imm_roundf(imm_px(im, im->metrics.body_size));
    float label_w = wui_tk_ui_measure_text(im->fonts, WUI_TK_FONT_REGULAR, font_px, parsed.display, 0.0f).x;
    float sc_w = wui_tk_str_is_empty(shortcut)
        ? 0.0f
        : (imm_px(im, 24.0f) + wui_tk_ui_measure_text(im->fonts, WUI_TK_FONT_REGULAR, font_px, shortcut, 0.0f).x);
    float gutter = checked ? imm_px(im, 22.0f) : imm_px(im, 8.0f);
    float min_w = gutter + label_w + sc_w + imm_px(im, 10.0f);
    float avail_w = wui_tk_imm_content_region_avail(ctx).x;
    float width = wui_tk_max_f(avail_w, min_w);
    float height = wui_tk_metrics_frame_height(&im->metrics);

    if (!enabled) {
        wui_tk_imm_begin_disabled(ctx, true);
    }
    wui_tk_rect2f rect = wui_tk_rect2f_make(im->cursor.x, im->cursor.y, width, height);
    wui_tk_id id = imm_resolve_id(im, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##MenuItem"));
    imm_submit_item(im, rect, id, enabled ? WUI_TK_CURSOR_HAND : WUI_TK_CURSOR_ARROW, true);

    bool hovered = imm_item_hovered(im, id, false);
    bool clicked = enabled && imm_item_clicked(im, id, WUI_TK_MOUSE_LEFT);

    uint32_t flags = WUI_TK_STATE_NONE;
    if (hovered) flags |= WUI_TK_STATE_HOVERED;
    if (checked) flags |= WUI_TK_STATE_CHECKED;
    if (!enabled || imm_is_disabled(im)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = im->active_slice->op_count;
    (void)wui_tk_paint_menu_item(
        im->active_slice, &im->palette, &im->metrics, im->fonts, rect, label, shortcut, flags);
    uint32_t op_end = im->active_slice->op_count;

    imm_record_audit(
        im, id, WUI_TK_AUDIT_WIDGET_MENU_ITEM, op_first, op_end,
        rect, parsed.display, true, true, false, height);

    if (!enabled) {
        wui_tk_imm_end_disabled(ctx);
    }
    if (clicked && im->combo_recording) {
        im->open_combo_id = 0u;
    }
    return clicked;
}

void wui_tk_imm_item_tooltip(wui_tk_imm_ctx *ctx, wui_tk_str text) {
    if (!ctx || !ctx->impl || wui_tk_str_is_empty(text)) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->last_item_hovered != 0u && im->arena) {
        im->tooltip_text = wui_tk_arena_dup_str(im->arena, text);
        im->tooltip_pos = im->input.mouse_pos;
    }
}

const wui_tk_audit_entry *wui_tk_imm_audit_entries(const wui_tk_imm_ctx *ctx, size_t *out_count) {
    if (out_count) {
        *out_count = 0u;
    }
    if (!ctx || !ctx->impl) {
        return NULL;
    }
    if (out_count) {
        *out_count = ctx->impl->audit_count;
    }
    return ctx->impl->audits;
}

wui_tk_cursor wui_tk_imm_cursor(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return WUI_TK_CURSOR_ARROW;
    }
    return ctx->impl->requested_cursor;
}

wui_tk_slice *wui_tk_imm_active_slice(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return NULL;
    }
    return ctx->impl->active_slice;
}

wui_tk_arena *wui_tk_imm_frame_arena(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return NULL;
    }
    return ctx->impl->arena;
}
