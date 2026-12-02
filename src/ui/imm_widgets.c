/* Immediate-mode UI widgets, controls, formatted helpers, and redraw signaling. */

#include "ui/imm_internal.h"

#include "wui_tk/audit.h"
#include "wui_tk/icons.h"
#include "wui_tk/script.h"
#include "wui_tk/unicode.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(__STDC_NO_ATOMICS__)
#include <stdatomic.h>
#endif

static const char IMM_ELLIPSIS[] = "\xE2\x80\xA6";
static const char IMM_ICON_INFO[] = WUI_TK_ICON_INFO;
static const char IMM_ICON_WARNING[] = WUI_TK_ICON_TRIANGLE_ALERT;
static const char IMM_ICON_ERROR[] = WUI_TK_ICON_CIRCLE_ALERT;
static const char IMM_ICON_ROTATE_CCW[] = WUI_TK_ICON_ROTATE_CCW;

#if !defined(__STDC_NO_ATOMICS__)
static atomic_bool g_imm_redraw_requested = false;
static atomic_int g_imm_redraw_wait_ms = -1;
#else
static bool g_imm_redraw_requested = false;
static int32_t g_imm_redraw_wait_ms = -1;
#endif

static wui_tk_id imm_w_get_tab(const struct wui_tk_imm_impl *im, wui_tk_id bar_id, wui_tk_id fallback) {
    for (uint32_t i = 0u; i < im->tab_count; i++) {
        if (im->tabs[i].key == bar_id) {
            return im->tabs[i].value;
        }
    }
    return fallback;
}

static void imm_w_set_tab(struct wui_tk_imm_impl *im, wui_tk_id bar_id, wui_tk_id tab_id) {
    for (uint32_t i = 0u; i < im->tab_count; i++) {
        if (im->tabs[i].key == bar_id) {
            im->tabs[i].value = tab_id;
            return;
        }
    }
    if (!WUI_TK_GROW(im->tabs, im->tab_cap, im->tab_count + 1u)) {
        return;
    }
    im->tabs[im->tab_count].key = bar_id;
    im->tabs[im->tab_count].value = tab_id;
    im->tab_count++;
}

static imm_scrub_state *imm_w_get_scrub_state(struct wui_tk_imm_impl *im, wui_tk_id id) {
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

static imm_splitter_drag_entry *imm_w_get_splitter_state(struct wui_tk_imm_impl *im, wui_tk_id id) {
    for (uint32_t i = 0u; i < im->splitter_count; i++) {
        if (im->splitters[i].id == id) {
            return &im->splitters[i];
        }
    }
    if (!WUI_TK_GROW(im->splitters, im->splitter_cap, im->splitter_count + 1u)) {
        return NULL;
    }
    imm_splitter_drag_entry *sp = &im->splitters[im->splitter_count++];
    memset(sp, 0, sizeof(*sp));
    sp->id = id;
    return sp;
}

static void imm_w_push_undo(imm_text_field_state *st, const wui_tk_imm_text_buf *buf) {
    if (!st || !buf) {
        return;
    }
    if (st->undo_count > 0u) {
        size_t top_len = st->undo_lens[st->undo_count - 1u];
        if (top_len == buf->len &&
            (top_len == 0u || (buf->data && memcmp(st->undo_bufs[st->undo_count - 1u], buf->data, top_len) == 0))) {
            return;
        }
    }
    if (st->undo_count >= IMM_UNDO_MAX) {
        free(st->undo_bufs[0]);
        memmove(&st->undo_bufs[0], &st->undo_bufs[1], (IMM_UNDO_MAX - 1u) * sizeof(char *));
        memmove(&st->undo_lens[0], &st->undo_lens[1], (IMM_UNDO_MAX - 1u) * sizeof(size_t));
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

static bool imm_w_ensure_text_cap(wui_tk_imm_text_buf *buf, size_t needed_bytes) {
    if (!buf) {
        return false;
    }
    if (needed_bytes <= buf->cap && buf->data) {
        return true;
    }
    if (buf->grow) {
        return buf->grow(buf->grow_userdata, &buf->data, &buf->cap, needed_bytes);
    }
    return false;
}

static size_t imm_w_utf8_seq_len(unsigned char lead) {
    if (lead < 0x80u) return 1u;
    if ((lead >> 5) == 0x6u) return 2u;
    if ((lead >> 4) == 0xEu) return 3u;
    if ((lead >> 3) == 0x1Eu) return 4u;
    return 1u;
}

static bool imm_w_replace_range(
    wui_tk_imm_text_buf *buf,
    size_t start,
    size_t end,
    wui_tk_str replacement,
    bool multiline,
    size_t *out_inserted_bytes) {
    if (out_inserted_bytes) {
        *out_inserted_bytes = 0u;
    }
    if (!buf || start > end || end > buf->len) {
        return false;
    }
    char *sanitized = NULL;
    size_t san_len = 0u;
    if (replacement.len > 0u && replacement.data) {
        sanitized = (char *)malloc(replacement.len + 1u);
        if (!sanitized) {
            return false;
        }
        for (size_t i = 0u; i < replacement.len;) {
            unsigned char ch = (unsigned char)replacement.data[i];
            if (ch == '\r') {
                i++;
                continue;
            }
            if (ch == '\n') {
                sanitized[san_len++] = multiline ? '\n' : ' ';
                i++;
                continue;
            }
            if (ch < 0x20u && ch != '\t') {
                i++;
                continue;
            }
            size_t seq = imm_w_utf8_seq_len(ch);
            if (seq > replacement.len - i) {
                seq = replacement.len - i;
            }
            memcpy(sanitized + san_len, replacement.data + i, seq);
            san_len += seq;
            i += seq;
        }
    }

    size_t tail_len = buf->len - end;
    size_t target_len = start + san_len + tail_len;
    if (!imm_w_ensure_text_cap(buf, target_len + 1u)) {
        if (!buf->data || buf->cap == 0u) {
            free(sanitized);
            return false;
        }
        size_t max_insert = (buf->cap - 1u > start + tail_len) ? (buf->cap - 1u - start - tail_len) : 0u;
        wui_tk_str clipped = wui_tk_str_from(sanitized, san_len);
        size_t clamped_ins = wui_tk_utf8_clamp_boundary(clipped, max_insert);
        while (clamped_ins > max_insert && clamped_ins > 0u) {
            clamped_ins--;
        }
        san_len = clamped_ins;
        target_len = start + san_len + tail_len;
    }

    if (tail_len > 0u && start + san_len != end) {
        memmove(buf->data + start + san_len, buf->data + end, tail_len);
    }
    if (san_len > 0u && sanitized) {
        memcpy(buf->data + start, sanitized, san_len);
    }
    buf->len = target_len;
    buf->data[target_len] = '\0';
    free(sanitized);
    if (out_inserted_bytes) {
        *out_inserted_bytes = san_len;
    }
    return true;
}

static size_t imm_w_hit_test_line_x(
    wui_tk_font_role role,
    float font_px,
    float line_origin_x,
    wui_tk_str line,
    float click_x) {
    if (wui_tk_str_is_empty(line) || click_x <= line_origin_x) {
        return 0u;
    }
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (fonts) {
        size_t byte_off = 0u;
        if (wui_tk_font_hit_test_x(
                fonts, (uint32_t)role, font_px, line, click_x - line_origin_x,
                &byte_off, NULL) == WUI_TK_OK) {
            return wui_tk_utf8_clamp_boundary(line, byte_off);
        }
    }
    size_t prev_off = 0u;
    float prev_w = 0.0f;
    while (prev_off < line.len) {
        size_t next_off = wui_tk_utf8_next_grapheme(line, prev_off);
        if (next_off <= prev_off) {
            next_off = prev_off + 1u;
        }
        float next_w = wui_tk_ui_measure_text(
            role, font_px, wui_tk_str_slice(line, 0u, next_off), 0.0f).x;
        float mid_x = line_origin_x + (prev_w + next_w) * 0.5f;
        if (click_x < mid_x) {
            return prev_off;
        }
        prev_off = next_off;
        prev_w = next_w;
    }
    return line.len;
}

static float imm_w_line_step(wui_tk_font_role role, float font_px) {
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    if (fonts) {
        wui_tk_font_metrics fm = {0};
        if (wui_tk_font_get_metrics(fonts, role, font_px, &fm) == WUI_TK_OK && fm.line_height_px > 0.0f) {
            return fm.line_height_px;
        }
    }
    return font_px * 1.25f;
}

static wui_tk_vec2f imm_w_measure_caret_offset(
    wui_tk_font_role role,
    float font_px,
    wui_tk_str text,
    size_t byte_offset,
    bool multiline) {
    if (byte_offset > text.len) {
        byte_offset = text.len;
    }
    if (!multiline) {
        float x = byte_offset > 0u
            ? wui_tk_ui_measure_text(role, font_px, wui_tk_str_slice(text, 0u, byte_offset), 0.0f).x
            : 0.0f;
        return wui_tk_vec2f_make(x, 0.0f);
    }
    size_t line_start = 0u;
    size_t line_idx = 0u;
    for (size_t i = 0u; i < byte_offset; i++) {
        if (text.data && text.data[i] == '\n') {
            line_start = i + 1u;
            line_idx++;
        }
    }
    float x = byte_offset > line_start
        ? wui_tk_ui_measure_text(role, font_px, wui_tk_str_slice(text, line_start, byte_offset), 0.0f).x
        : 0.0f;
    float y = (float)line_idx * imm_w_line_step(role, font_px);
    return wui_tk_vec2f_make(x, y);
}

static size_t imm_w_hit_test_caret(
    wui_tk_font_role role,
    float font_px,
    wui_tk_vec2f origin,
    wui_tk_str text,
    wui_tk_vec2f click_pos,
    bool multiline) {
    if (!multiline) {
        return imm_w_hit_test_line_x(role, font_px, origin.x, text, click_pos.x);
    }
    float step = imm_w_line_step(role, font_px);
    int32_t target_line = (click_pos.y <= origin.y) ? 0 : (int32_t)floorf((click_pos.y - origin.y) / step);
    size_t cur_start = 0u;
    int32_t line_idx = 0;
    for (size_t i = 0u; i <= text.len; i++) {
        bool at_end = (i == text.len);
        bool at_nl = (!at_end && text.data && text.data[i] == '\n');
        if (at_end || at_nl) {
            if (line_idx == target_line || at_end) {
                wui_tk_str slice = wui_tk_str_slice(text, cur_start, i);
                return cur_start + imm_w_hit_test_line_x(role, font_px, origin.x, slice, click_pos.x);
            }
            cur_start = i + 1u;
            line_idx++;
        }
    }
    return text.len;
}

static size_t imm_w_move_vertical_line(
    wui_tk_font_role role,
    float font_px,
    wui_tk_str text,
    size_t cursor_byte,
    int32_t dir) {
    if (cursor_byte > text.len) {
        cursor_byte = text.len;
    }
    size_t cur_line_start = cursor_byte;
    while (cur_line_start > 0u && text.data && text.data[cur_line_start - 1u] != '\n') {
        cur_line_start--;
    }
    size_t cur_line_end = cursor_byte;
    while (cur_line_end < text.len && text.data && text.data[cur_line_end] != '\n') {
        cur_line_end++;
    }
    float cur_x = cursor_byte > cur_line_start
        ? wui_tk_ui_measure_text(
              role, font_px, wui_tk_str_slice(text, cur_line_start, cursor_byte), 0.0f).x
        : 0.0f;

    if (dir < 0) {
        if (cur_line_start == 0u) {
            return 0u;
        }
        size_t prev_end = cur_line_start - 1u;
        size_t prev_start = prev_end;
        while (prev_start > 0u && text.data && text.data[prev_start - 1u] != '\n') {
            prev_start--;
        }
        wui_tk_str prev_line = wui_tk_str_slice(text, prev_start, prev_end);
        return prev_start + imm_w_hit_test_line_x(role, font_px, 0.0f, prev_line, cur_x);
    }

    if (cur_line_end >= text.len) {
        return text.len;
    }
    size_t next_start = cur_line_end + 1u;
    size_t next_end = next_start;
    while (next_end < text.len && text.data && text.data[next_end] != '\n') {
        next_end++;
    }
    wui_tk_str next_line = wui_tk_str_slice(text, next_start, next_end);
    return next_start + imm_w_hit_test_line_x(role, font_px, 0.0f, next_line, cur_x);
}

/* Selects the UAX#29 word segment covering hit on the clicked line so
 * double-clicking at a line end selects the last word instead of '\n'. */
static void imm_w_select_word_at(
    wui_tk_str text,
    size_t hit,
    bool multiline,
    size_t *out_start,
    size_t *out_end) {
    if (wui_tk_str_is_empty(text)) {
        *out_start = 0u;
        *out_end = 0u;
        return;
    }
    if (hit > text.len) {
        hit = text.len;
    }
    size_t line_start = 0u;
    size_t line_end = text.len;
    if (multiline) {
        line_start = hit;
        while (line_start > 0u && text.data[line_start - 1u] != '\n') {
            line_start--;
        }
        line_end = hit;
        while (line_end < text.len && text.data[line_end] != '\n') {
            line_end++;
        }
    }
    wui_tk_str line = wui_tk_str_slice(text, line_start, line_end);
    if (line.len == 0u) {
        *out_start = line_start;
        *out_end = line_start;
        return;
    }
    size_t ws = 0u;
    size_t we = 0u;
    wui_tk_utf8_word_range(line, hit - line_start, &ws, &we);
    *out_start = line_start + ws;
    *out_end = line_start + we;
}

static wui_tk_color imm_w_dim_if_disabled(const imm_builder_frame *bf, wui_tk_color c) {
    return wui_tk_imm_i_is_disabled(bf) ? wui_tk_color_with_alpha(c, 0.5f) : c;
}

static void imm_w_draw_multiline_text(
    wui_tk_imm_ctx *ctx,
    struct wui_tk_imm_impl *im,
    imm_builder_frame *bf,
    wui_tk_vec2f origin,
    wui_tk_str text,
    wui_tk_color color,
    float wrap_w) {
    if (!ctx || !bf || !bf->slice || wui_tk_str_is_empty(text) || color.a == 0u) {
        return;
    }
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    float step = imm_w_line_step(bf->font_role, font_px);
    size_t ls = 0u;
    float y = origin.y;
    for (size_t i = 0u; i <= text.len; i++) {
        if (i == text.len || (text.data && text.data[i] == '\n')) {
            if (i > ls) {
                (void)wui_tk_imm_add_text(
                    ctx, wui_tk_vec2f_make(origin.x, y),
                    wui_tk_str_slice(text, ls, i), color, wrap_w);
            }
            ls = i + 1u;
            y += step;
        }
    }
}

/* ---- Redraw Signaling & Formatting Helpers ---- */

void wui_tk_imm_request_redraw(void) {
#if !defined(__STDC_NO_ATOMICS__)
    atomic_store_explicit(&g_imm_redraw_requested, true, memory_order_release);
#else
    g_imm_redraw_requested = true;
#endif
}

bool wui_tk_imm_take_redraw_request(void) {
#if !defined(__STDC_NO_ATOMICS__)
    return atomic_exchange_explicit(&g_imm_redraw_requested, false, memory_order_acq_rel);
#else
    bool v = g_imm_redraw_requested;
    g_imm_redraw_requested = false;
    return v;
#endif
}

void wui_tk_imm_request_redraw_in(int32_t milliseconds) {
    int32_t clamped = milliseconds < 0 ? 0 : milliseconds;
#if !defined(__STDC_NO_ATOMICS__)
    int cur = atomic_load_explicit(&g_imm_redraw_wait_ms, memory_order_acquire);
    while (cur < 0 || clamped < cur) {
        if (atomic_compare_exchange_weak_explicit(
                &g_imm_redraw_wait_ms, &cur, (int)clamped,
                memory_order_acq_rel, memory_order_acquire)) {
            break;
        }
    }
#else
    if (g_imm_redraw_wait_ms < 0 || clamped < g_imm_redraw_wait_ms) {
        g_imm_redraw_wait_ms = clamped;
    }
#endif
}

bool wui_tk_imm_take_redraw_wait_ms(int32_t *out_ms) {
#if !defined(__STDC_NO_ATOMICS__)
    int v = atomic_exchange_explicit(&g_imm_redraw_wait_ms, -1, memory_order_acq_rel);
    if (out_ms) {
        *out_ms = (int32_t)v;
    }
    return v >= 0;
#else
    int32_t v = g_imm_redraw_wait_ms;
    g_imm_redraw_wait_ms = -1;
    if (out_ms) {
        *out_ms = v;
    }
    return v >= 0;
#endif
}

bool wui_tk_imm_is_primary_modifier_down(const wui_tk_imm_input *input) {
    if (!input) {
        return false;
    }
#ifdef __APPLE__
    return (input->mods & WUI_TK_MOD_SUPER) != 0u;
#else
    return (input->mods & WUI_TK_MOD_CTRL) != 0u;
#endif
}

wui_tk_str wui_tk_imm_format_primary_shortcut(wui_tk_str key, wui_tk_arena *arena) {
    if (!arena) {
        return wui_tk_str_from(NULL, 0u);
    }
#ifdef __APPLE__
    const char *prefix = "Cmd+";
    size_t plen = 4u;
#else
    const char *prefix = "Ctrl+";
    size_t plen = 5u;
#endif
    size_t total = plen + key.len;
    char *dst = (char *)wui_tk_arena_alloc(arena, total + 1u, 1u);
    if (!dst) {
        return wui_tk_str_from(NULL, 0u);
    }
    memcpy(dst, prefix, plen);
    if (key.len > 0u && key.data) {
        memcpy(dst + plen, key.data, key.len);
    }
    dst[total] = '\0';
    return wui_tk_str_from(dst, total);
}

wui_tk_str wui_tk_imm_format_clock(double seconds, wui_tk_arena *arena) {
    if (!arena) {
        return wui_tk_str_from(NULL, 0u);
    }
    double clamped = (isfinite(seconds) && seconds > 0.0) ? seconds : 0.0;
    long long total = (long long)floor(clamped + 1e-6);
    long long hours = total / 3600ll;
    long long minutes = (total / 60ll) % 60ll;
    long long rest = total % 60ll;
    char tmp[64];
    int n = hours > 0ll
        ? snprintf(tmp, sizeof(tmp), "%lld:%02lld:%02lld", hours, minutes, rest)
        : snprintf(tmp, sizeof(tmp), "%lld:%02lld", minutes, rest);
    if (n <= 0) {
        return wui_tk_str_from(NULL, 0u);
    }
    return wui_tk_arena_dup_str(arena, wui_tk_str_from(tmp, (size_t)n));
}

static wui_tk_str imm_w_compute_ellipsized(
    wui_tk_font_role role,
    float font_px,
    wui_tk_str text,
    float max_width,
    wui_tk_arena *arena,
    bool *out_fits) {
    if (out_fits) {
        *out_fits = true;
    }
    if (!arena || wui_tk_str_is_empty(text)) {
        return wui_tk_str_from(NULL, 0u);
    }
    float full_w = wui_tk_ui_measure_text(role, font_px, text, 0.0f).x;
    if (max_width <= 0.0f || full_w <= max_width) {
        return wui_tk_arena_dup_str(arena, text);
    }
    if (out_fits) {
        *out_fits = false;
    }

    /* Record UTF-8 codepoint boundaries using decode helper. */
    size_t *starts = (size_t *)wui_tk_arena_alloc(arena, (text.len + 1u) * sizeof(size_t), 8u);
    char *cand = (char *)wui_tk_arena_alloc(arena, text.len + 4u, 1u);
    if (!starts || !cand) {
        return wui_tk_arena_dup_str(arena, text);
    }
    size_t cp_count = 0u;
    for (size_t i = 0u; i < text.len;) {
        starts[cp_count++] = i;
        uint32_t dec = 0u;
        int dec_len = wui_tk_utf8_decode_one(wui_tk_str_slice(text, i, text.len), &dec);
        i += (dec_len > 0) ? (size_t)dec_len : 1u;
    }
    starts[cp_count] = text.len;

    const size_t ell_len = 3u;
    size_t best_len = ell_len;
    char *best = (char *)wui_tk_arena_alloc(arena, text.len + 4u, 1u);
    if (!best) {
        return wui_tk_arena_dup_str(arena, wui_tk_str_from(IMM_ELLIPSIS, ell_len));
    }
    memcpy(best, IMM_ELLIPSIS, ell_len);
    best[ell_len] = '\0';

    if (cp_count > 3u) {
        size_t lo = 1u;
        size_t hi = cp_count - 1u;
        while (lo <= hi) {
            size_t mid = lo + (hi - lo) / 2u;
            size_t head = (mid + 1u) / 2u;
            size_t tail = mid - head;
            if (head >= cp_count || tail >= cp_count || head + tail >= cp_count) {
                break;
            }
            size_t head_bytes = starts[head];
            size_t tail_start = starts[cp_count - tail];
            size_t tail_bytes = text.len - tail_start;
            size_t clen = head_bytes + ell_len + tail_bytes;
            if (head_bytes > 0u) {
                memcpy(cand, text.data, head_bytes);
            }
            memcpy(cand + head_bytes, IMM_ELLIPSIS, ell_len);
            if (tail_bytes > 0u) {
                memcpy(cand + head_bytes + ell_len, text.data + tail_start, tail_bytes);
            }
            cand[clen] = '\0';
            float cw = wui_tk_ui_measure_text(role, font_px, wui_tk_str_from(cand, clen), 0.0f).x;
            if (cw <= max_width) {
                memcpy(best, cand, clen + 1u);
                best_len = clen;
                lo = mid + 1u;
            } else {
                if (mid == 0u) {
                    break;
                }
                hi = mid - 1u;
            }
        }
    }
    return wui_tk_str_from(best, best_len);
}

wui_tk_str wui_tk_imm_ellipsize_middle(
    const wui_tk_imm_ctx *ctx,
    wui_tk_str text,
    float max_width,
    wui_tk_arena *arena) {
    wui_tk_arena *dst_arena = arena;
    wui_tk_font_role role = WUI_TK_FONT_REGULAR;
    float font_px = 14.0f;
    struct wui_tk_imm_impl *im = ctx ? ctx->impl : NULL;
    if (im) {
        if (!dst_arena) {
            dst_arena = im->arena;
        }
        imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
        if (bf) {
            role = bf->font_role;
            font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
        } else {
            font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.body_size));
        }
    }
    if (!dst_arena || wui_tk_str_is_empty(text)) {
        return wui_tk_str_from(NULL, 0u);
    }

    if (im) {
        if (!im->ellipsize_cache) {
            im->ellipsize_cache = (imm_ellipsize_slot *)calloc(
                IMM_ELLIPSIZE_CACHE_CAP, sizeof(imm_ellipsize_slot));
        }
        if (im->ellipsize_cache) {
            int64_t width_half = (int64_t)llround((double)max_width * 2.0);
            uint64_t h = imm_i_hash_str(WUI_TK_FNV1A64_BASIS, text);
            h ^= (uint64_t)role * 0x9E3779B97F4A7C15ULL;
            uint32_t fbits = 0u;
            memcpy(&fbits, &font_px, sizeof(fbits));
            h ^= ((uint64_t)fbits << 17) ^ (uint64_t)width_half;

            uint32_t slot_base = (uint32_t)(h % (IMM_ELLIPSIZE_CACHE_CAP / 2u)) * 2u;
            for (uint32_t w = 0u; w < 2u; w++) {
                imm_ellipsize_slot *sl = &im->ellipsize_cache[slot_base + w];
                if (sl->hash == h && sl->role == role && sl->font_px == font_px &&
                    sl->width_half_px == width_half && sl->input_len == text.len &&
                    (text.len == 0u || (sl->input && memcmp(sl->input, text.data, text.len) == 0))) {
                    sl->last_used = ++im->ellipsize_clock;
                    return wui_tk_arena_dup_str(dst_arena, wui_tk_str_from(sl->output, sl->output_len));
                }
            }

            bool fits = true;
            wui_tk_str computed = imm_w_compute_ellipsized(role, font_px, text, max_width, dst_arena, &fits);
            imm_ellipsize_slot *sl0 = &im->ellipsize_cache[slot_base];
            imm_ellipsize_slot *sl1 = &im->ellipsize_cache[slot_base + 1u];
            imm_ellipsize_slot *victim = (sl0->last_used <= sl1->last_used) ? sl0 : sl1;

            char *in_copy = (char *)realloc(victim->input, text.len + 1u);
            char *out_copy = (char *)realloc(victim->output, computed.len + 1u);
            if (in_copy && out_copy) {
                if (text.len > 0u) memcpy(in_copy, text.data, text.len);
                in_copy[text.len] = '\0';
                if (computed.len > 0u) memcpy(out_copy, computed.data, computed.len);
                out_copy[computed.len] = '\0';
                victim->hash = h;
                victim->role = role;
                victim->font_px = font_px;
                victim->width_half_px = width_half;
                victim->fits = fits;
                victim->input = in_copy;
                victim->input_len = text.len;
                victim->output = out_copy;
                victim->output_len = computed.len;
                victim->last_used = ++im->ellipsize_clock;
            } else {
                if (in_copy) victim->input = in_copy;
                if (out_copy) victim->output = out_copy;
            }
            return computed;
        }
    }

    return imm_w_compute_ellipsized(role, font_px, text, max_width, dst_arena, NULL);
}

/* ---- Alignment & Text Helpers ---- */

void wui_tk_imm_align_text_to_frame(wui_tk_imm_ctx *ctx, float frame_height) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    im->aligned_slice = bf->slice;
    im->aligned_line_y = bf->cursor.y;
    im->aligned_frame_h = frame_height > 0.0f ? frame_height : wui_tk_metrics_frame_height(&im->metrics);
}

void wui_tk_imm_text_colored(wui_tk_imm_ctx *ctx, wui_tk_color color, wui_tk_str text) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float aligned_h = 0.0f;
    if (im->aligned_slice == bf->slice && fabsf(im->aligned_line_y - bf->cursor.y) <= 0.5f) {
        aligned_h = im->aligned_frame_h;
        im->aligned_slice = NULL;
        im->aligned_frame_h = 0.0f;
    }
    wui_tk_vec2f pos = bf->cursor;
    if (aligned_h > 0.0f) {
        float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
        wui_tk_vec2f sz = wui_tk_ui_measure_text(bf->font_role, font_px, text, 0.0f);
        wui_tk_rect2f frame = wui_tk_rect2f_make(pos.x, pos.y, sz.x, aligned_h);
        wui_tk_imm_i_draw_aligned_text(im, bf, frame, text, color, false);
        wui_tk_imm_i_submit_item_raw(im, bf, frame, 0u, WUI_TK_CURSOR_ARROW, true);
    } else {
        wui_tk_vec2f added = wui_tk_imm_add_text(ctx, pos, text, color, 0.0f);
        wui_tk_imm_i_submit_item_raw(
            im, bf, wui_tk_rect2f_make(pos.x, pos.y, added.x, added.y), 0u, WUI_TK_CURSOR_ARROW, true);
    }
}

void wui_tk_imm_text_unformatted(wui_tk_imm_ctx *ctx, wui_tk_str text) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_color col = wui_tk_imm_i_is_disabled(bf) ? im->palette.text_muted : im->palette.text_primary;
    wui_tk_imm_text_colored(ctx, col, text);
}

void wui_tk_imm_bold_text(wui_tk_imm_ctx *ctx, wui_tk_str text, float unscaled_size) {
    if (!wui_tk_imm_i_active_builder(ctx)) {
        return;
    }
    wui_tk_imm_push_font(ctx, WUI_TK_FONT_BOLD, unscaled_size);
    wui_tk_imm_text_unformatted(ctx, text);
    wui_tk_imm_pop_font(ctx);
}

void wui_tk_imm_hint(wui_tk_imm_ctx *ctx, wui_tk_str text) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_vec2f pos = bf->cursor;
    float wrap_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    wui_tk_vec2f sz = wui_tk_imm_add_text(ctx, pos, text, im->palette.text_secondary, wrap_w);
    wui_tk_imm_i_submit_item_raw(
        im, bf, wui_tk_rect2f_make(pos.x, pos.y, sz.x, sz.y), 0u, WUI_TK_CURSOR_ARROW, true);
}

void wui_tk_imm_tool_header(wui_tk_imm_ctx *ctx, wui_tk_str title, wui_tk_str description) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_bold_text(ctx, title, im->metrics.title_size);
    if (!wui_tk_str_is_empty(description)) {
        wui_tk_imm_hint(ctx, description);
    }
    wui_tk_imm_dummy(ctx, wui_tk_vec2f_make(0.0f, wui_tk_imm_i_px(im, 4.0f)));
}

void wui_tk_imm_group_label(wui_tk_imm_ctx *ctx, wui_tk_str text) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_dummy(ctx, wui_tk_vec2f_make(0.0f, wui_tk_imm_i_px(im, 4.0f)));
    wui_tk_imm_push_font(ctx, WUI_TK_FONT_BOLD, im->metrics.small_size);
    wui_tk_imm_text_colored(ctx, im->palette.text_secondary, text);
    wui_tk_imm_pop_font(ctx);
}

void wui_tk_imm_item_tooltip(wui_tk_imm_ctx *ctx, wui_tk_str text) {
    if (!ctx || !ctx->impl || wui_tk_str_is_empty(text)) {
        return;
    }
    if (wui_tk_imm_is_item_hovered(ctx, true)) {
        wui_tk_imm_set_tooltip(ctx, text);
    }
}

/* ---- Core Widgets ---- */

float wui_tk_imm_measure_button_width(wui_tk_imm_ctx *ctx, wui_tk_str label, bool primary) {
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    wui_tk_metrics m = wui_tk_metrics_default(1.0f);
    wui_tk_font_role role = primary ? WUI_TK_FONT_BOLD : WUI_TK_FONT_REGULAR;
    float scaled_size = m.body_size;
    const imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (ctx && ctx->impl) {
        m = ctx->impl->metrics;
        if (!primary && bf) {
            role = bf->font_role;
        }
        scaled_size = bf
            ? wui_tk_imm_i_roundf(wui_tk_imm_i_px(ctx->impl, bf->unscaled_font_size))
            : wui_tk_imm_i_roundf(m.body_size * (m.scale > 0.0f ? m.scale : 1.0f));
    }
    float s = m.scale > 0.0f ? m.scale : 1.0f;
    float pad_x = primary ? floorf(16.0f * s + 0.5f) : floorf(m.frame_padding_x * s + 0.5f);
    float text_w = wui_tk_ui_measure_text(role, scaled_size, parsed.display, 0.0f).x;
    return ceilf(text_w) + pad_x * 2.0f;
}

static bool imm_w_button_impl(wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size, bool primary) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float standard_h = wui_tk_metrics_frame_height(&im->metrics);
    wui_tk_parsed_label parsed = wui_tk_split_label(label);

    wui_tk_font_role role = primary ? WUI_TK_FONT_BOLD : bf->font_role;
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    float pad_x = primary
        ? wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, 16.0f))
        : wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.frame_padding_x));
    wui_tk_vec2f text_sz = wui_tk_ui_measure_text(role, font_px, parsed.display, 0.0f);
    /* A negative width fills the available width less its magnitude, as in
     * wui_tk_imm_begin_child(); zero fits the label. */
    float w = size.x > 0.0f
        ? size.x
        : (size.x < 0.0f
              ? wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x + size.x)
              : (ceilf(text_sz.x) + pad_x * 2.0f));
    float h = size.y > 0.0f ? size.y : standard_h;

    wui_tk_rect2f rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, w, h);
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, label);
    wui_tk_imm_i_submit_item_raw(im, bf, rect, id, WUI_TK_CURSOR_ARROW, true);

    bool hovered = wui_tk_imm_i_item_hovered(im, bf, id, false);
    bool held = wui_tk_imm_i_item_active(im, bf, id);
    bool clicked = wui_tk_imm_i_item_clicked(im, bf, id, WUI_TK_MOUSE_LEFT);
    bool disabled = wui_tk_imm_i_is_disabled(bf);

    uint32_t flags = WUI_TK_STATE_NONE;
    if (hovered) flags |= WUI_TK_STATE_HOVERED;
    if (held) flags |= WUI_TK_STATE_ACTIVE;
    if (id == im->focused_field_id) {
        flags |= WUI_TK_STATE_FOCUSED;
    }
    if (primary) flags |= WUI_TK_STATE_PRIMARY;
    if (disabled) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = bf->slice->op_count;
    (void)wui_tk_paint_button(bf->slice, &im->palette, &im->metrics, rect, label, flags);
    uint32_t op_end = bf->slice->op_count;

    wui_tk_imm_i_record_audit(
        im, bf, id,
        primary ? WUI_TK_AUDIT_WIDGET_PRIMARY_BUTTON : WUI_TK_AUDIT_WIDGET_BUTTON,
        op_first, op_end, rect, parsed.display,
        size.x == 0.0f, size.y == 0.0f, primary, standard_h);
    wui_tk_button_audit_record(
        parsed.display, rect, size.x == 0.0f, size.y == 0.0f, primary, standard_h);
    return clicked;
}

bool wui_tk_imm_button(wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size) {
    return imm_w_button_impl(ctx, label, size, false);
}

bool wui_tk_imm_primary_button(wui_tk_imm_ctx *ctx, wui_tk_str label, wui_tk_vec2f size) {
    return imm_w_button_impl(ctx, label, size, true);
}

bool wui_tk_imm_icon_button(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str icon_utf8,
    wui_tk_str tooltip,
    float side_px,
    bool selected,
    bool solid_selected) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float standard_h = wui_tk_metrics_frame_height(&im->metrics);
    float side = side_px > 0.0f ? side_px : standard_h;

    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##IconBtn"));
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_rect2f rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, side, side);
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, WUI_TK_LIT("##Icon"));
    wui_tk_imm_i_submit_item_raw(im, bf, rect, id, WUI_TK_CURSOR_ARROW, true);

    bool hovered = wui_tk_imm_i_item_hovered(im, bf, id, false);
    bool held = wui_tk_imm_i_item_active(im, bf, id);
    bool clicked = wui_tk_imm_i_item_clicked(im, bf, id, WUI_TK_MOUSE_LEFT);

    uint32_t flags = WUI_TK_STATE_NONE;
    if (hovered) flags |= WUI_TK_STATE_HOVERED;
    if (held) flags |= WUI_TK_STATE_ACTIVE;
    if (id == im->focused_field_id) {
        flags |= WUI_TK_STATE_FOCUSED;
    }
    if (selected) flags |= WUI_TK_STATE_SELECTED;
    if (solid_selected) flags |= WUI_TK_STATE_SOLID_SELECTED;
    if (wui_tk_imm_i_is_disabled(bf)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = bf->slice->op_count;
    (void)wui_tk_paint_icon_button(bf->slice, &im->palette, &im->metrics, rect, icon_utf8, flags);
    uint32_t op_end = bf->slice->op_count;

    wui_tk_imm_i_record_audit(
        im, bf, id, WUI_TK_AUDIT_WIDGET_ICON_BUTTON, op_first, op_end,
        rect, icon_utf8, side_px <= 0.0f, side_px <= 0.0f, false, standard_h);

    if (!wui_tk_str_is_empty(tooltip)) {
        wui_tk_imm_item_tooltip(ctx, tooltip);
    }
    wui_tk_imm_pop_id(ctx);
    return clicked;
}

bool wui_tk_imm_checkbox(wui_tk_imm_ctx *ctx, wui_tk_str label, bool *io_checked) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || !io_checked) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float frame_h = wui_tk_metrics_frame_height(&im->metrics);
    float box_side = wui_tk_min_f(frame_h, wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, 18.0f)));
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    float text_w = wui_tk_ui_measure_text(bf->font_role, font_px, parsed.display, 0.0f).x;
    float total_w = box_side + (wui_tk_str_is_empty(parsed.display) ? 0.0f : (wui_tk_imm_i_px(im, 8.0f) + text_w));

    wui_tk_rect2f rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, total_w, frame_h);
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##Checkbox"));
    wui_tk_imm_i_submit_item_raw(im, bf, rect, id, WUI_TK_CURSOR_ARROW, true);

    bool clicked = wui_tk_imm_i_item_clicked(im, bf, id, WUI_TK_MOUSE_LEFT);
    if (clicked) {
        *io_checked = !(*io_checked);
    }

    uint32_t flags = WUI_TK_STATE_NONE;
    if (*io_checked) flags |= WUI_TK_STATE_CHECKED;
    if (wui_tk_imm_i_item_hovered(im, bf, id, false)) flags |= WUI_TK_STATE_HOVERED;
    if (wui_tk_imm_i_item_active(im, bf, id)) flags |= WUI_TK_STATE_ACTIVE;
    if (id == im->focused_field_id) {
        flags |= WUI_TK_STATE_FOCUSED;
    }
    if (wui_tk_imm_i_is_disabled(bf)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = bf->slice->op_count;
    (void)wui_tk_paint_checkbox(bf->slice, &im->palette, &im->metrics, rect, label, flags);
    uint32_t op_end = bf->slice->op_count;

    wui_tk_imm_i_record_audit(
        im, bf, id, WUI_TK_AUDIT_WIDGET_CHECKBOX, op_first, op_end,
        rect, parsed.display, true, true, false, frame_h);
    return clicked;
}

bool wui_tk_imm_selectable(wui_tk_imm_ctx *ctx, wui_tk_str label, bool selected, wui_tk_vec2f size) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float frame_h = wui_tk_metrics_frame_height(&im->metrics);
    float avail_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    float w = size.x > 0.0f ? size.x : wui_tk_imm_i_consume_next_width(bf, avail_w);
    float h = size.y > 0.0f ? size.y : frame_h;

    wui_tk_rect2f rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, w, h);
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##Selectable"));
    wui_tk_imm_i_submit_item_raw(im, bf, rect, id, WUI_TK_CURSOR_ARROW, true);

    bool hovered = wui_tk_imm_i_item_hovered(im, bf, id, false);
    bool held = wui_tk_imm_i_item_active(im, bf, id);
    bool clicked = wui_tk_imm_i_item_clicked(im, bf, id, WUI_TK_MOUSE_LEFT);
    bool disabled = wui_tk_imm_i_is_disabled(bf);

    wui_tk_color fill = wui_tk_rgba(0u, 0u, 0u, 0u);
    if (selected) {
        fill = im->palette.surface_raised;
        if (held) fill = wui_tk_color_lighten(fill, 0.14f);
        else if (hovered) fill = wui_tk_color_lighten(fill, 0.07f);
    } else if (held) {
        fill = wui_tk_color_lighten(im->palette.surface_hover, 0.06f);
    } else if (hovered) {
        fill = im->palette.surface_hover;
    }
    if (disabled) fill = wui_tk_color_with_alpha(fill, 0.5f);

    bool focused = !disabled && id == im->focused_field_id;
    wui_tk_color border = focused ? im->palette.accent_hover : wui_tk_rgba(0u, 0u, 0u, 0u);
    float border_width = focused ? wui_tk_max_f(1.0f, wui_tk_imm_i_roundf(im->metrics.scale)) : 0.0f;
    uint32_t op_first = bf->slice->op_count;
    (void)wui_tk_imm_add_animated_box(
        ctx, id, rect, fill, border, wui_tk_imm_i_px(im, 3.0f), border_width,
        80u, 140u, WUI_TK_EASING_EASE_OUT_CUBIC, WUI_TK_CORNER_ALL);

    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    float pad_x = wui_tk_imm_i_px(im, 8.0f);
    wui_tk_rect2f text_frame = wui_tk_rect2f_make(
        rect.x + pad_x, rect.y, wui_tk_max_f(0.0f, rect.width - pad_x * 2.0f), rect.height);
    wui_tk_color text_col = disabled ? im->palette.text_muted : im->palette.text_primary;
    wui_tk_imm_i_draw_aligned_text(im, bf, text_frame, parsed.display, text_col, false);
    uint32_t op_end = bf->slice->op_count;

    wui_tk_imm_i_record_audit(
        im, bf, id, WUI_TK_AUDIT_WIDGET_SELECTABLE, op_first, op_end,
        rect, parsed.display, size.x == 0.0f, size.y == 0.0f, false, frame_h);

    if (clicked && im->combo_recording) {
        im->open_combo_id = 0u;
    }
    return clicked;
}

/* ---- Text Input & Multiline ---- */

bool wui_tk_imm_input_text(
    wui_tk_imm_ctx *ctx,
    wui_tk_str label,
    const wui_tk_imm_input_desc *desc,
    wui_tk_imm_text_buf *io_buf) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || !io_buf) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_input_desc d;
    if (desc) {
        d = *desc;
    } else {
        memset(&d, 0, sizeof(d));
    }
    bool multiline = (d.flags & WUI_TK_INPUT_MULTILINE) != 0u;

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
    float default_w = parsed.display.len == 0u
        ? avail_w
        : wui_tk_min_f(avail_w, wui_tk_imm_i_px(im, 220.0f));
    float box_w = d.size.x > 0.0f ? d.size.x : wui_tk_imm_i_consume_next_width(bf, default_w);
    float box_h = multiline
        ? (d.size.y > 0.0f ? d.size.y : frame_h * 4.0f)
        : (d.size.y > 0.0f ? d.size.y : frame_h);

    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    float label_gap = wui_tk_imm_i_px(im, 6.0f);
    float label_w = wui_tk_str_is_empty(parsed.display)
        ? 0.0f
        : (label_gap + wui_tk_ui_measure_text(bf->font_role, font_px, parsed.display, 0.0f).x);

    wui_tk_rect2f box_rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, box_w, box_h);
    wui_tk_rect2f item_rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, box_w + label_w, box_h);
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##Input"));
    wui_tk_imm_i_submit_item_raw(im, bf, item_rect, id, WUI_TK_CURSOR_TEXT_INPUT, true);

    imm_text_field_state *st = wui_tk_imm_i_get_text_state(im, id);
    if (!st) {
        return false;
    }

    wui_tk_str cur_str = wui_tk_str_from(io_buf->data, io_buf->len);
    st->cursor_byte = wui_tk_utf8_clamp_boundary(cur_str, st->cursor_byte);
    st->sel_anchor_byte = wui_tk_utf8_clamp_boundary(cur_str, st->sel_anchor_byte);

    float pad_x = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, 8.0f));
    float pad_y = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.frame_padding_y));
    wui_tk_font_system *fonts = wui_tk_font_shared_system_peek();
    float cap_center = fonts ? wui_tk_font_cap_center(fonts, bf->font_role, font_px) : font_px * 0.5f;
    wui_tk_vec2f text_origin = multiline
        ? wui_tk_vec2f_make(box_rect.x + pad_x - st->scroll_x, box_rect.y + pad_y - st->scroll_y)
        : wui_tk_vec2f_make(box_rect.x + pad_x - st->scroll_x, box_rect.y + box_rect.height * 0.5f - cap_center);

    bool disabled = wui_tk_imm_i_is_disabled(bf);
    bool read_only = disabled || (d.flags & WUI_TK_INPUT_READ_ONLY) != 0u;
    bool was_focused = (im->focused_field_id == id);
    bool focus_requested = (im->focus_next_item != 0u);
    if (focus_requested) {
        im->focus_next_item = 0u;
    }
    wui_tk_vec2f mouse = wui_tk_imm_local_mouse_pos(ctx);
    bool clicked_box = !disabled && wui_tk_imm_i_item_hovered(im, bf, id, false) &&
        im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u &&
        wui_tk_rect2f_contains(box_rect, mouse);

    if ((clicked_box || focus_requested) && !was_focused) {
        im->focused_field_id = id;
        was_focused = true;
        st->last_blink_ms = im->input.now_ms;
        st->initialized = 1u;
        if ((d.flags & WUI_TK_INPUT_AUTO_SELECT_ALL) != 0u || focus_requested) {
            st->sel_anchor_byte = 0u;
            st->cursor_byte = io_buf->len;
        } else {
            size_t hit = imm_w_hit_test_caret(bf->font_role, font_px, text_origin, cur_str, mouse, multiline);
            if (im->input.mouse_double_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
                imm_w_select_word_at(cur_str, hit, multiline, &st->sel_anchor_byte, &st->cursor_byte);
            } else {
                st->cursor_byte = hit;
                st->sel_anchor_byte = hit;
            }
        }
    } else if (clicked_box && was_focused) {
        st->last_blink_ms = im->input.now_ms;
        size_t hit = imm_w_hit_test_caret(bf->font_role, font_px, text_origin, cur_str, mouse, multiline);
        if (im->input.mouse_double_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
            imm_w_select_word_at(cur_str, hit, multiline, &st->sel_anchor_byte, &st->cursor_byte);
        } else {
            st->cursor_byte = hit;
            if ((im->input.mods & WUI_TK_MOD_SHIFT) == 0u) {
                st->sel_anchor_byte = hit;
            }
        }
    } else if (was_focused && wui_tk_imm_i_item_active(im, bf, id) &&
               im->input.mouse_down[WUI_TK_MOUSE_LEFT] != 0u &&
               wui_tk_imm_is_mouse_dragging(ctx, WUI_TK_MOUSE_LEFT, 2.0f)) {
        size_t hit = imm_w_hit_test_caret(bf->font_role, font_px, text_origin, cur_str, mouse, multiline);
        st->cursor_byte = hit;
        st->last_blink_ms = im->input.now_ms;
    }

    bool focused = (im->focused_field_id == id) && !disabled;
    bool modified = false;
    bool enter_pressed = false;

    if (focused) {
        bool shift = (im->input.mods & WUI_TK_MOD_SHIFT) != 0u;
#ifdef __APPLE__
        bool word_mod = (im->input.mods & WUI_TK_MOD_ALT) != 0u;
#else
        bool word_mod = (im->input.mods & WUI_TK_MOD_CTRL) != 0u;
#endif
        bool cmd = wui_tk_imm_is_primary_modifier_down(&im->input);

        for (size_t k = 0u; k < im->input.keys_pressed_count; k++) {
            uint32_t kc = im->input.keys_pressed[k].keycode;
            cur_str = wui_tk_str_from(io_buf->data, io_buf->len);
            size_t s0 = st->cursor_byte < st->sel_anchor_byte ? st->cursor_byte : st->sel_anchor_byte;
            size_t s1 = st->cursor_byte > st->sel_anchor_byte ? st->cursor_byte : st->sel_anchor_byte;

            if (kc == WUI_TK_KEY_LEFT) {
                if (!shift && s1 > s0) {
                    st->cursor_byte = s0;
                } else {
                    st->cursor_byte = word_mod
                        ? wui_tk_utf8_prev_word(cur_str, st->cursor_byte)
                        : wui_tk_utf8_prev_grapheme(cur_str, st->cursor_byte);
                }
                if (!shift) st->sel_anchor_byte = st->cursor_byte;
                st->last_blink_ms = im->input.now_ms;
            } else if (kc == WUI_TK_KEY_RIGHT) {
                if (!shift && s1 > s0) {
                    st->cursor_byte = s1;
                } else {
                    st->cursor_byte = word_mod
                        ? wui_tk_utf8_next_word(cur_str, st->cursor_byte)
                        : wui_tk_utf8_next_grapheme(cur_str, st->cursor_byte);
                }
                if (!shift) st->sel_anchor_byte = st->cursor_byte;
                st->last_blink_ms = im->input.now_ms;
            } else if (kc == WUI_TK_KEY_UP && multiline) {
                st->cursor_byte = imm_w_move_vertical_line(bf->font_role, font_px, cur_str, st->cursor_byte, -1);
                if (!shift) st->sel_anchor_byte = st->cursor_byte;
                st->last_blink_ms = im->input.now_ms;
            } else if (kc == WUI_TK_KEY_DOWN && multiline) {
                st->cursor_byte = imm_w_move_vertical_line(bf->font_role, font_px, cur_str, st->cursor_byte, 1);
                if (!shift) st->sel_anchor_byte = st->cursor_byte;
                st->last_blink_ms = im->input.now_ms;
            } else if (kc == WUI_TK_KEY_HOME) {
                if (multiline && !cmd) {
                    size_t p = st->cursor_byte;
                    while (p > 0u && cur_str.data && cur_str.data[p - 1u] != '\n') p--;
                    st->cursor_byte = p;
                } else {
                    st->cursor_byte = 0u;
                }
                if (!shift) st->sel_anchor_byte = st->cursor_byte;
                st->last_blink_ms = im->input.now_ms;
            } else if (kc == WUI_TK_KEY_END) {
                if (multiline && !cmd) {
                    size_t p = st->cursor_byte;
                    while (p < cur_str.len && cur_str.data && cur_str.data[p] != '\n') p++;
                    st->cursor_byte = p;
                } else {
                    st->cursor_byte = io_buf->len;
                }
                if (!shift) st->sel_anchor_byte = st->cursor_byte;
                st->last_blink_ms = im->input.now_ms;
            } else if (cmd && kc == WUI_TK_KEY_A) {
                st->sel_anchor_byte = 0u;
                st->cursor_byte = io_buf->len;
                st->last_blink_ms = im->input.now_ms;
            } else if (cmd && kc == WUI_TK_KEY_C) {
                if (s1 > s0) {
                    wui_tk_imm_i_clipboard_set(im, wui_tk_str_slice(cur_str, s0, s1));
                }
            } else if (cmd && kc == WUI_TK_KEY_X) {
                if (s1 > s0) {
                    wui_tk_imm_i_clipboard_set(im, wui_tk_str_slice(cur_str, s0, s1));
                    if (!read_only) {
                        imm_w_push_undo(st, io_buf);
                        if (imm_w_replace_range(io_buf, s0, s1, wui_tk_str_from(NULL, 0u), multiline, NULL)) {
                            st->cursor_byte = s0;
                            st->sel_anchor_byte = s0;
                            st->last_blink_ms = im->input.now_ms;
                            im->active_edited = 1u;
                            im->focused_field_edited = 1u;
                            modified = true;
                        }
                    }
                }
            } else if (cmd && kc == WUI_TK_KEY_V && !read_only) {
                wui_tk_str clip = wui_tk_imm_i_clipboard_get(im);
                if (!wui_tk_str_is_empty(clip)) {
                    imm_w_push_undo(st, io_buf);
                    size_t ins = 0u;
                    if (imm_w_replace_range(io_buf, s0, s1, clip, multiline, &ins)) {
                        st->cursor_byte = s0 + ins;
                        st->sel_anchor_byte = st->cursor_byte;
                        st->last_blink_ms = im->input.now_ms;
                        im->active_edited = 1u;
                        im->focused_field_edited = 1u;
                        modified = true;
                    }
                }
            } else if (cmd && kc == WUI_TK_KEY_Z && !read_only) {
                if (st->undo_count > 0u) {
                    uint32_t top = --st->undo_count;
                    size_t copy_len = st->undo_lens[top];
                    if (imm_w_ensure_text_cap(io_buf, copy_len + 1u) || (io_buf->cap > 0u && io_buf->data)) {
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
                        st->last_blink_ms = im->input.now_ms;
                        im->active_edited = 1u;
                        im->focused_field_edited = 1u;
                        modified = true;
                    }
                    free(st->undo_bufs[top]);
                    st->undo_bufs[top] = NULL;
                    st->undo_lens[top] = 0u;
                }
            } else if (kc == WUI_TK_KEY_BACKSPACE && !read_only) {
                if (s1 > s0) {
                    imm_w_push_undo(st, io_buf);
                    if (imm_w_replace_range(io_buf, s0, s1, wui_tk_str_from(NULL, 0u), multiline, NULL)) {
                        st->cursor_byte = s0;
                        st->sel_anchor_byte = s0;
                        im->active_edited = 1u;
                        im->focused_field_edited = 1u;
                        modified = true;
                    }
                } else if (st->cursor_byte > 0u) {
                    size_t prev = word_mod
                        ? wui_tk_utf8_prev_word(cur_str, st->cursor_byte)
                        : wui_tk_utf8_prev_grapheme(cur_str, st->cursor_byte);
                    imm_w_push_undo(st, io_buf);
                    if (imm_w_replace_range(io_buf, prev, st->cursor_byte, wui_tk_str_from(NULL, 0u), multiline, NULL)) {
                        st->cursor_byte = prev;
                        st->sel_anchor_byte = prev;
                        im->active_edited = 1u;
                        im->focused_field_edited = 1u;
                        modified = true;
                    }
                }
                st->last_blink_ms = im->input.now_ms;
            } else if (kc == WUI_TK_KEY_DELETE && !read_only) {
                if (s1 > s0) {
                    imm_w_push_undo(st, io_buf);
                    if (imm_w_replace_range(io_buf, s0, s1, wui_tk_str_from(NULL, 0u), multiline, NULL)) {
                        st->cursor_byte = s0;
                        st->sel_anchor_byte = s0;
                        im->active_edited = 1u;
                        im->focused_field_edited = 1u;
                        modified = true;
                    }
                } else if (st->cursor_byte < io_buf->len) {
                    size_t next = word_mod
                        ? wui_tk_utf8_next_word(cur_str, st->cursor_byte)
                        : wui_tk_utf8_next_grapheme(cur_str, st->cursor_byte);
                    imm_w_push_undo(st, io_buf);
                    if (imm_w_replace_range(io_buf, st->cursor_byte, next, wui_tk_str_from(NULL, 0u), multiline, NULL)) {
                        st->sel_anchor_byte = st->cursor_byte;
                        im->active_edited = 1u;
                        im->focused_field_edited = 1u;
                        modified = true;
                    }
                }
                st->last_blink_ms = im->input.now_ms;
            } else if (kc == WUI_TK_KEY_RETURN) {
                if (multiline && !cmd && !read_only && (d.flags & WUI_TK_INPUT_ENTER_RETURNS_TRUE) == 0u) {
                    imm_w_push_undo(st, io_buf);
                    size_t ins = 0u;
                    if (imm_w_replace_range(io_buf, s0, s1, WUI_TK_LIT("\n"), true, &ins)) {
                        st->cursor_byte = s0 + ins;
                        st->sel_anchor_byte = st->cursor_byte;
                        st->last_blink_ms = im->input.now_ms;
                        im->active_edited = 1u;
                        im->focused_field_edited = 1u;
                        modified = true;
                    }
                } else {
                    im->focused_field_id = 0u;
                    focused = false;
                    enter_pressed = (d.flags & WUI_TK_INPUT_ENTER_RETURNS_TRUE) != 0u;
                }
            } else if (kc == WUI_TK_KEY_ESCAPE && !cmd) {
                im->focused_field_id = 0u;
                focused = false;
            }
        }

        if (focused && !read_only && !wui_tk_str_is_empty(im->input.text_input)) {
            cur_str = wui_tk_str_from(io_buf->data, io_buf->len);
            size_t s0 = st->cursor_byte < st->sel_anchor_byte ? st->cursor_byte : st->sel_anchor_byte;
            size_t s1 = st->cursor_byte > st->sel_anchor_byte ? st->cursor_byte : st->sel_anchor_byte;
            imm_w_push_undo(st, io_buf);
            size_t ins = 0u;
            if (imm_w_replace_range(io_buf, s0, s1, im->input.text_input, multiline, &ins)) {
                st->cursor_byte = s0 + ins;
                st->sel_anchor_byte = st->cursor_byte;
                st->last_blink_ms = im->input.now_ms;
                im->active_edited = 1u;
                im->focused_field_edited = 1u;
                modified = true;
            }
        }
    }

    cur_str = wui_tk_str_from(io_buf->data, io_buf->len);
    wui_tk_vec2f caret_off = imm_w_measure_caret_offset(bf->font_role, font_px, cur_str, st->cursor_byte, multiline);
    float inner_w = wui_tk_max_f(1.0f, box_w - pad_x * 2.0f);
    if (caret_off.x - st->scroll_x > inner_w - wui_tk_imm_i_px(im, 2.0f)) {
        st->scroll_x = caret_off.x - (inner_w - wui_tk_imm_i_px(im, 2.0f));
    } else if (caret_off.x - st->scroll_x < 0.0f) {
        st->scroll_x = caret_off.x;
    }
    if (st->scroll_x < 0.0f || io_buf->len == 0u) {
        st->scroll_x = 0.0f;
    }
    if (multiline) {
        float inner_h = wui_tk_max_f(1.0f, box_h - pad_y * 2.0f);
        float lh = imm_w_line_step(bf->font_role, font_px);
        if (caret_off.y + lh - st->scroll_y > inner_h) {
            st->scroll_y = caret_off.y + lh - inner_h;
        } else if (caret_off.y - st->scroll_y < 0.0f) {
            st->scroll_y = caret_off.y;
        }
        if (st->scroll_y < 0.0f) {
            st->scroll_y = 0.0f;
        }
    }

    uint32_t pflags = WUI_TK_STATE_NONE;
    if (wui_tk_imm_i_item_hovered(im, bf, id, false)) pflags |= WUI_TK_STATE_HOVERED;
    if (focused) pflags |= WUI_TK_STATE_FOCUSED;
    if (disabled) pflags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = bf->slice->op_count;
    if (!multiline && wui_tk_str_is_empty(im->input.ime_composition)) {
        (void)wui_tk_paint_input(
            bf->slice, &im->palette, &im->metrics, box_rect,
            cur_str, d.hint, st->cursor_byte, st->sel_anchor_byte, st->scroll_x, pflags);
    } else {
        wui_tk_color fill = disabled
            ? wui_tk_color_with_alpha(im->palette.field, 0.5f)
            : (((pflags & (WUI_TK_STATE_HOVERED | WUI_TK_STATE_FOCUSED)) != 0u)
                ? wui_tk_color_lighten(im->palette.field, 0.04f)
                : im->palette.field);
        wui_tk_color border = disabled
            ? wui_tk_rgba(0u, 0u, 0u, 0u)
            : (focused ? im->palette.accent : im->palette.border_strong);
        float bw = disabled ? 0.0f
            : (focused ? wui_tk_max_f(1.5f, wui_tk_imm_i_px(im, 1.5f))
                       : wui_tk_max_f(1.0f, wui_tk_imm_i_roundf(im->metrics.scale)));
        (void)wui_tk_imm_add_animated_box(
            ctx, id, box_rect, fill, border, wui_tk_imm_i_px(im, 3.0f), bw,
            90u, 150u, WUI_TK_EASING_EASE_OUT_CUBIC, WUI_TK_CORNER_ALL);

        text_origin = multiline
            ? wui_tk_vec2f_make(box_rect.x + pad_x - st->scroll_x, box_rect.y + pad_y - st->scroll_y)
            : wui_tk_vec2f_make(box_rect.x + pad_x - st->scroll_x, box_rect.y + box_rect.height * 0.5f - cap_center);

        wui_tk_rect2f clip_r = wui_tk_rect2f_make(
            box_rect.x + pad_x * 0.5f, box_rect.y + wui_tk_imm_i_px(im, 2.0f),
            wui_tk_max_f(1.0f, box_rect.width - pad_x), wui_tk_max_f(1.0f, box_rect.height - wui_tk_imm_i_px(im, 4.0f)));
        (void)wui_tk_slice_push_clip(bf->slice, clip_r, true);

        if (focused && st->cursor_byte != st->sel_anchor_byte) {
            size_t s0 = st->cursor_byte < st->sel_anchor_byte ? st->cursor_byte : st->sel_anchor_byte;
            size_t s1 = st->cursor_byte > st->sel_anchor_byte ? st->cursor_byte : st->sel_anchor_byte;
            wui_tk_color sel_col = wui_tk_color_with_alpha(im->palette.accent, 0.38f);
            float sel_rad = wui_tk_imm_i_px(im, 2.0f);
            if (!multiline) {
                wui_tk_vec2f o0 = imm_w_measure_caret_offset(bf->font_role, font_px, cur_str, s0, false);
                wui_tk_vec2f o1 = imm_w_measure_caret_offset(bf->font_role, font_px, cur_str, s1, false);
                float top = box_rect.y + wui_tk_imm_i_px(im, 3.0f);
                float bot = box_rect.y + box_rect.height - wui_tk_imm_i_px(im, 3.0f);
                (void)wui_tk_slice_add_rect(
                    bf->slice,
                    wui_tk_rect2f_make(text_origin.x + o0.x, top, wui_tk_max_f(1.0f, o1.x - o0.x), bot - top),
                    sel_col, sel_rad, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
            } else {
                float step = imm_w_line_step(bf->font_role, font_px);
                size_t line_start = 0u;
                size_t line_idx = 0u;
                for (size_t i = 0u; i <= cur_str.len; i++) {
                    bool at_end = (i == cur_str.len);
                    bool at_nl = (!at_end && cur_str.data && cur_str.data[i] == '\n');
                    if (!at_end && !at_nl) {
                        continue;
                    }
                    size_t line_end = i;
                    if (s1 > line_start &&
                        (s0 < line_end || (at_nl && s0 <= line_end && s1 > line_end))) {
                        size_t seg0 = s0 > line_start ? s0 : line_start;
                        size_t seg1 = s1 < line_end ? s1 : line_end;
                        float x0 = seg0 > line_start
                            ? wui_tk_ui_measure_text(
                                  bf->font_role, font_px, wui_tk_str_slice(cur_str, line_start, seg0), 0.0f).x
                            : 0.0f;
                        float x1 = seg1 > line_start
                            ? wui_tk_ui_measure_text(
                                  bf->font_role, font_px, wui_tk_str_slice(cur_str, line_start, seg1), 0.0f).x
                            : 0.0f;
                        if (at_nl && s1 > line_end) {
                            x1 += font_px * 0.35f;
                        }
                        float top = text_origin.y + (float)line_idx * step;
                        (void)wui_tk_slice_add_rect(
                            bf->slice,
                            wui_tk_rect2f_make(text_origin.x + x0, top, wui_tk_max_f(1.0f, x1 - x0), font_px),
                            sel_col, sel_rad, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
                    }
                    line_start = i + 1u;
                    line_idx++;
                }
            }
        }

        if (io_buf->len == 0u && !wui_tk_str_is_empty(d.hint) &&
            (!focused || wui_tk_str_is_empty(im->input.ime_composition))) {
            imm_w_draw_multiline_text(ctx, im, bf, text_origin, d.hint, im->palette.text_muted, 0.0f);
        } else if (io_buf->len > 0u) {
            wui_tk_color tc = disabled ? im->palette.text_muted : im->palette.text_primary;
            imm_w_draw_multiline_text(ctx, im, bf, text_origin, cur_str, tc, 0.0f);
        }

        if (focused && !wui_tk_str_is_empty(im->input.ime_composition)) {
            wui_tk_vec2f ime_pos = wui_tk_vec2f_make(text_origin.x + caret_off.x, text_origin.y + caret_off.y);
            wui_tk_vec2f ime_sz = wui_tk_imm_add_text(ctx, ime_pos, im->input.ime_composition, im->palette.accent_hover, 0.0f);
            (void)wui_tk_imm_add_line(
                ctx,
                wui_tk_vec2f_make(ime_pos.x, ime_pos.y + font_px),
                wui_tk_vec2f_make(ime_pos.x + ime_sz.x, ime_pos.y + font_px),
                im->palette.accent, 1.0f);
        }

        if (focused && !read_only) {
            wui_tk_imm_request_redraw_in(80);
            uint32_t elapsed = im->input.now_ms - st->last_blink_ms;
            bool show_caret = (elapsed < 500u) || ((elapsed % 1060u) < 530u);
            if (show_caret) {
                float cx = wui_tk_imm_i_roundf(text_origin.x + caret_off.x);
                float top = multiline ? (text_origin.y + caret_off.y) : (box_rect.y + wui_tk_imm_i_px(im, 4.0f));
                float bot = multiline ? (top + font_px) : (box_rect.y + box_rect.height - wui_tk_imm_i_px(im, 4.0f));
                float cw = wui_tk_max_f(1.0f, wui_tk_imm_i_roundf(im->metrics.scale));
                (void)wui_tk_slice_add_rect(
                    bf->slice, wui_tk_rect2f_make(cx, top, cw, bot - top),
                    im->palette.text_primary, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);
            }
        }
        (void)wui_tk_slice_pop_clip(bf->slice);
    }

    if (!wui_tk_str_is_empty(parsed.display)) {
        wui_tk_rect2f lframe = wui_tk_rect2f_make(
            box_rect.x + box_rect.width + label_gap, box_rect.y,
            wui_tk_max_f(0.0f, item_rect.width - box_rect.width - label_gap), box_rect.height);
        wui_tk_color lcol = disabled ? im->palette.text_muted : im->palette.text_primary;
        wui_tk_imm_i_draw_aligned_text(im, bf, lframe, parsed.display, lcol, false);
    }
    uint32_t op_end = bf->slice->op_count;

    wui_tk_imm_i_record_audit(
        im, bf, id, WUI_TK_AUDIT_WIDGET_INPUT, op_first, op_end,
        box_rect, parsed.display, d.size.x == 0.0f, d.size.y == 0.0f, false, frame_h);

    return (d.flags & WUI_TK_INPUT_ENTER_RETURNS_TRUE) != 0u ? enter_pressed : modified;
}

bool wui_tk_imm_input_text_multiline(
    wui_tk_imm_ctx *ctx,
    wui_tk_str label,
    wui_tk_vec2f size,
    uint32_t flags,
    wui_tk_imm_text_buf *io_buf) {
    wui_tk_imm_input_desc d;
    memset(&d, 0, sizeof(d));
    d.size = size;
    d.flags = flags | WUI_TK_INPUT_MULTILINE;
    return wui_tk_imm_input_text(ctx, label, &d, io_buf);
}

/* ---- Numeric Scrub Boxes ---- */

static void imm_w_draw_scrub_affordance(wui_tk_imm_ctx *ctx, struct wui_tk_imm_impl *im, imm_builder_frame *bf) {
    if (bf->last_item_hovered != 0u && bf->last_item_id != im->active_id && !wui_tk_imm_i_is_disabled(bf)) {
        im->requested_cursor = WUI_TK_CURSOR_RESIZE_EW;
        wui_tk_rect2f r = bf->last_item_rect;
        (void)wui_tk_imm_add_line(
            ctx,
            wui_tk_vec2f_make(r.x + wui_tk_imm_i_px(im, 6.0f), r.y + r.height - wui_tk_imm_i_px(im, 2.0f)),
            wui_tk_vec2f_make(r.x + r.width - wui_tk_imm_i_px(im, 6.0f), r.y + r.height - wui_tk_imm_i_px(im, 2.0f)),
            wui_tk_color_with_alpha(im->palette.accent_hover, 0.65f),
            wui_tk_imm_i_px(im, 1.0f));
    }
}

static void imm_w_draw_axis_letter(struct wui_tk_imm_impl *im, imm_builder_frame *bf, char axis) {
    wui_tk_rect2f rect = bf->last_item_rect;
    char ch[2] = { axis, '\0' };
    wui_tk_str s = wui_tk_str_from(ch, 1u);
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    float lw = wui_tk_ui_measure_text(bf->font_role, font_px, s, 0.0f).x;
    if (rect.width * 0.5f < lw * 3.0f) {
        return;
    }
    wui_tk_rect2f frame = wui_tk_rect2f_make(rect.x + wui_tk_imm_i_px(im, 5.0f), rect.y, rect.width, rect.height);
    wui_tk_imm_i_draw_aligned_text(im, bf, frame, s, im->palette.text_muted, false);
}

static bool imm_w_scrub_scalar_box(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    double *io_val,
    double speed,
    double min_val,
    double max_val,
    wui_tk_str format,
    bool is_int,
    uint32_t flags) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || !io_val) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Scrub"));
    imm_scrub_state *st = imm_w_get_scrub_state(im, id);
    if (!st) {
        return false;
    }

    float avail_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    float default_w = wui_tk_clamp_f(avail_w, wui_tk_imm_i_px(im, 60.0f), wui_tk_imm_i_px(im, 160.0f));
    float width = wui_tk_imm_i_consume_next_width(bf, default_w);
    float height = wui_tk_metrics_frame_height(&im->metrics);
    bool has_bounds = (max_val > min_val) || (flags & WUI_TK_SCRUB_ALWAYS_CLAMP) != 0u;
    bool disabled = wui_tk_imm_i_is_disabled(bf);

    if (st->editing_text != 0u && !disabled) {
        wui_tk_imm_set_next_item_width(ctx, width);
        wui_tk_imm_input_desc idesc;
        memset(&idesc, 0, sizeof(idesc));
        idesc.flags = WUI_TK_INPUT_AUTO_SELECT_ALL | WUI_TK_INPUT_ENTER_RETURNS_TRUE;
        wui_tk_imm_text_buf tbuf;
        memset(&tbuf, 0, sizeof(tbuf));
        tbuf.data = st->edit_buf;
        tbuf.len = st->edit_len;
        tbuf.cap = sizeof(st->edit_buf);

        wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Scrub"));
        if (st->focus_edit != 0u) {
            im->focus_next_item = 1u;
            st->focus_edit = 0u;
        }
        bool committed = wui_tk_imm_input_text(ctx, WUI_TK_LIT("##ScrubEdit"), &idesc, &tbuf);
        st->edit_len = tbuf.len;
        bf = wui_tk_imm_i_active_builder(ctx);
        wui_tk_id edit_id = bf ? bf->last_item_id : 0u;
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

    wui_tk_rect2f rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, width, height);
    wui_tk_imm_i_submit_item_raw(im, bf, rect, id, WUI_TK_CURSOR_RESIZE_EW, true);

    bool hovered = wui_tk_imm_i_item_hovered(im, bf, id, false);
    bool active = wui_tk_imm_i_item_active(im, bf, id);
    bool changed = false;

    if (!disabled && hovered && im->input.mouse_double_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
        st->editing_text = 1u;
        st->focus_edit = 1u;
        st->dragged_during_press = 0u;
        int n = is_int
            ? snprintf(st->edit_buf, sizeof(st->edit_buf), "%lld", (long long)llround(*io_val))
            : snprintf(st->edit_buf, sizeof(st->edit_buf), "%.4g", *io_val);
        st->edit_len = n > 0 ? (size_t)n : 0u;
        if (st->edit_len >= sizeof(st->edit_buf)) {
            st->edit_len = sizeof(st->edit_buf) - 1u;
        }
        im->active_id = 0u;
        im->focus_next_item = 1u;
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
                im->active_edited = 1u;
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

    uint32_t op_first = bf->slice->op_count;
    (void)wui_tk_paint_scrub_box(
        bf->slice, &im->palette, &im->metrics, rect, disp_str, '\0', pflags);
    uint32_t op_end = bf->slice->op_count;

    wui_tk_imm_i_record_audit(
        im, bf, id, WUI_TK_AUDIT_WIDGET_SCRUB_BOX, op_first, op_end,
        rect, disp_str, false, true, false, height);
    return changed;
}

static void imm_w_begin_scrub_row(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str label,
    float width_frac,
    float min_box_px,
    float max_box_px) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : (!wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##ScrubRow")));
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    if (!wui_tk_str_is_empty(parsed.display)) {
        wui_tk_imm_align_text_to_frame(ctx, wui_tk_metrics_frame_height(&im->metrics));
        wui_tk_imm_text_unformatted(ctx, parsed.display);
        bf = wui_tk_imm_i_active_builder(ctx);
        float avail = wui_tk_imm_content_region_avail(ctx).x;
        float box_w = wui_tk_clamp_f(
            avail * width_frac,
            wui_tk_imm_i_px(im, min_box_px),
            wui_tk_imm_i_px(im, max_box_px));
        float label_end = bf->last_item_rect.x + bf->last_item_rect.width;
        float right_limit = bf->bounds.x + bf->bounds.width - bf->padding.x;
        if (label_end + wui_tk_imm_i_px(im, 8.0f) + box_w <= right_limit) {
            float local_x = bf->cursor.x - bf->bounds.x;
            wui_tk_imm_same_line(ctx, local_x + wui_tk_max_f(0.0f, avail - box_w), -1.0f);
        } else {
            box_w = -1.0f;
        }
        wui_tk_imm_set_next_item_width(ctx, box_w);
    } else {
        wui_tk_imm_set_next_item_width(ctx, -1.0f);
    }
}

bool wui_tk_imm_scrub_float_box(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    float *io_value,
    const wui_tk_imm_scrub_float_desc *desc) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !io_value) {
        return false;
    }
    wui_tk_imm_scrub_float_desc d;
    if (desc) d = *desc; else memset(&d, 0, sizeof(d));
    double scalar = (double)(*io_value);
    wui_tk_str fmt = !wui_tk_str_is_empty(d.format) ? d.format : WUI_TK_LIT("%.0f px");
    bool changed = imm_w_scrub_scalar_box(
        ctx, id_str, &scalar, (double)d.speed, (double)d.min_value, (double)d.max_value,
        fmt, false, d.flags);
    if (changed) {
        *io_value = (float)scalar;
    }
    imm_w_draw_scrub_affordance(ctx, ctx->impl, wui_tk_imm_i_active_builder(ctx));
    return changed;
}

bool wui_tk_imm_scrub_float(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str label,
    float *io_value,
    const wui_tk_imm_scrub_float_desc *desc) {
    if (!wui_tk_imm_i_active_builder(ctx) || !io_value) {
        return false;
    }
    imm_w_begin_scrub_row(ctx, id_str, label, 0.42f, 88.0f, 132.0f);
    bool changed = wui_tk_imm_scrub_float_box(ctx, WUI_TK_LIT("##Scrub"), io_value, desc);
    wui_tk_imm_pop_id(ctx);
    return changed;
}

bool wui_tk_imm_scrub_int(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str label,
    int32_t *io_value,
    const wui_tk_imm_scrub_int_desc *desc) {
    if (!wui_tk_imm_i_active_builder(ctx) || !io_value) {
        return false;
    }
    wui_tk_imm_scrub_int_desc d;
    if (desc) d = *desc; else memset(&d, 0, sizeof(d));
    imm_w_begin_scrub_row(ctx, id_str, label, 0.42f, 88.0f, 132.0f);
    double scalar = (double)(*io_value);
    wui_tk_str fmt = !wui_tk_str_is_empty(d.format) ? d.format : WUI_TK_LIT("%d");
    bool changed = imm_w_scrub_scalar_box(
        ctx, WUI_TK_LIT("##Scrub"), &scalar, (double)d.speed, (double)d.min_value, (double)d.max_value,
        fmt, true, d.flags);
    if (changed) {
        *io_value = (int32_t)llround(scalar);
    }
    imm_w_draw_scrub_affordance(ctx, ctx->impl, wui_tk_imm_i_active_builder(ctx));
    wui_tk_imm_pop_id(ctx);
    return changed;
}

bool wui_tk_imm_scrub_float2_box(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    float values[2],
    const wui_tk_imm_scrub_float_desc *desc) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !values) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Scrub2Box"));
    bf = wui_tk_imm_i_active_builder(ctx);
    float gap = wui_tk_imm_i_px(im, 6.0f);
    float total_w = wui_tk_imm_i_consume_next_width(bf, wui_tk_imm_content_region_avail(ctx).x);
    float half = wui_tk_max_f(1.0f, (total_w - gap) * 0.5f);
    wui_tk_rect2f first_r = {0};
    wui_tk_rect2f last_r = {0};
    bool edited = false;
    for (int axis = 0; axis < 2; axis++) {
        if (axis != 0) {
            wui_tk_imm_same_line(ctx, 0.0f, gap);
        }
        wui_tk_imm_set_next_item_width(ctx, half);
        if (wui_tk_imm_scrub_float_box(ctx, axis == 0 ? WUI_TK_LIT("##X") : WUI_TK_LIT("##Y"), &values[axis], desc)) {
            edited = true;
        }
        bf = wui_tk_imm_i_active_builder(ctx);
        imm_w_draw_axis_letter(im, bf, axis == 0 ? 'X' : 'Y');
        if (axis == 0) first_r = bf->last_item_rect;
        last_r = bf->last_item_rect;
    }
    im->last_two_value_rect = wui_tk_rect2f_make(
        first_r.x, first_r.y,
        wui_tk_max_f(0.0f, (last_r.x + last_r.width) - first_r.x),
        wui_tk_max_f(first_r.height, last_r.height));
    wui_tk_imm_pop_id(ctx);
    return edited;
}

bool wui_tk_imm_scrub_float2(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str label,
    float values[2],
    const wui_tk_imm_scrub_float_desc *desc) {
    if (!wui_tk_imm_i_active_builder(ctx) || !values) {
        return false;
    }
    imm_w_begin_scrub_row(ctx, id_str, label, 0.50f, 112.0f, 160.0f);
    bool edited = wui_tk_imm_scrub_float2_box(ctx, id_str, values, desc);
    wui_tk_imm_pop_id(ctx);
    return edited;
}

bool wui_tk_imm_last_two_value_rect(const wui_tk_imm_ctx *ctx, wui_tk_rect2f *out_rect) {
    if (!ctx || !ctx->impl || !out_rect) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (im->last_two_value_rect.width <= 0.0f) {
        return false;
    }
    *out_rect = im->last_two_value_rect;
    memset(&im->last_two_value_rect, 0, sizeof(im->last_two_value_rect));
    return true;
}

/* ---- Zoom Scrollbar ---- */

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
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || !io_view_start || !io_view_end || !state) {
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
    double clamped_end = *io_view_end < clamped_start + min_span
        ? clamped_start + min_span
        : (*io_view_end > range ? range : *io_view_end);

    float radius = wui_tk_clamp_f(rect.height * 0.34f, wui_tk_imm_i_px(im, 3.5f), wui_tk_imm_i_px(im, 5.5f));
    float pad_x = radius + wui_tk_imm_i_px(im, 3.0f);
    float track_left = rect.x + pad_x;
    float track_right = wui_tk_max_f(track_left + 1.0f, rect.x + rect.width - pad_x);
    float track_span = track_right - track_left;

    float min_vis = wui_tk_min_f(track_span, radius * 2.6f);
    float draw_x0 = track_left + wui_tk_clamp_f((float)(clamped_start / range), 0.0f, 1.0f) * track_span;
    float draw_x1 = track_left + wui_tk_clamp_f((float)(clamped_end / range), 0.0f, 1.0f) * track_span;
    if (draw_x1 - draw_x0 < min_vis) {
        float c = wui_tk_clamp_f((draw_x0 + draw_x1) * 0.5f, track_left + min_vis * 0.5f, track_right - min_vis * 0.5f);
        draw_x0 = c - min_vis * 0.5f;
        draw_x1 = c + min_vis * 0.5f;
    }

    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##ZoomScroll"));
    wui_tk_imm_i_submit_item_raw(im, bf, rect, id, WUI_TK_CURSOR_ARROW, false);

    bool hovered = wui_tk_imm_i_item_hovered(im, bf, id, false);
    bool active = wui_tk_imm_i_item_active(im, bf, id);
    bool just_activated = active && (im->prev_active_id != id || im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u);
    wui_tk_vec2f mouse = im->input.mouse_pos;

    int32_t hover_part = 0;
    float max_hit_r = wui_tk_max_f(radius + wui_tk_imm_i_px(im, 6.0f), rect.height * 0.7f);
    float hit_r = wui_tk_min_f(max_hit_r, wui_tk_max_f(radius + wui_tk_imm_i_px(im, 2.0f), (draw_x1 - draw_x0) * 0.3f));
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
        im->requested_cursor = WUI_TK_CURSOR_ARROW;
    }

    if (changed) {
        clamped_start = *io_view_start < 0.0 ? 0.0 : (*io_view_start > max_start ? max_start : *io_view_start);
        clamped_end = *io_view_end < clamped_start + min_span
            ? clamped_start + min_span
            : (*io_view_end > range ? range : *io_view_end);
        draw_x0 = track_left + wui_tk_clamp_f((float)(clamped_start / range), 0.0f, 1.0f) * track_span;
        draw_x1 = track_left + wui_tk_clamp_f((float)(clamped_end / range), 0.0f, 1.0f) * track_span;
        if (draw_x1 - draw_x0 < min_vis) {
            float c = wui_tk_clamp_f((draw_x0 + draw_x1) * 0.5f, track_left + min_vis * 0.5f, track_right - min_vis * 0.5f);
            draw_x0 = c - min_vis * 0.5f;
            draw_x1 = c + min_vis * 0.5f;
        }
    }

    (void)wui_tk_paint_zoom_scrollbar(bf->slice, &im->palette, &im->metrics, rect, draw_x0, draw_x1, active_part);
    return changed;
}

/* ---- Combo, TabBar, TreeRow, CollapsibleSection, Splitter, MenuPopup ---- */

bool wui_tk_imm_begin_combo(wui_tk_imm_ctx *ctx, wui_tk_str id_str, wui_tk_str preview) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_parsed_label parsed = wui_tk_split_label(id_str);
    float avail_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    float default_w = wui_tk_min_f(avail_w, wui_tk_imm_i_px(im, 200.0f));
    float box_w = wui_tk_imm_i_consume_next_width(bf, default_w);
    float frame_h = wui_tk_metrics_frame_height(&im->metrics);
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    float label_gap = wui_tk_imm_i_px(im, 6.0f);
    float label_w = wui_tk_str_is_empty(parsed.display)
        ? 0.0f
        : (label_gap + wui_tk_ui_measure_text(bf->font_role, font_px, parsed.display, 0.0f).x);

    wui_tk_rect2f box_rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, box_w, frame_h);
    wui_tk_rect2f item_rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, box_w + label_w, frame_h);
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Combo"));
    wui_tk_imm_i_submit_item_raw(im, bf, item_rect, id, WUI_TK_CURSOR_ARROW, true);

    bool clicked = wui_tk_imm_i_item_clicked(im, bf, id, WUI_TK_MOUSE_LEFT);
    bool disabled = wui_tk_imm_i_is_disabled(bf);
    if (clicked && !disabled) {
        if (im->open_combo_id == id) {
            im->open_combo_id = 0u;
        } else {
            im->open_combo_id = id;
            im->open_combo_anchor = wui_tk_vec2f_make(box_rect.x, box_rect.y + box_rect.height + wui_tk_imm_i_px(im, 2.0f));
            im->open_combo_width = box_w;
            im->combo_opened_this_frame = 1u;
        }
    }
    bool is_open = (im->open_combo_id == id);
    bool hovered = wui_tk_imm_i_item_hovered(im, bf, id, false);
    bool held = wui_tk_imm_i_item_active(im, bf, id);
    bool focused = id == im->focused_field_id;

    wui_tk_color fill = im->palette.field;
    if (disabled) {
        fill = wui_tk_color_with_alpha(fill, 0.5f);
    } else {
        if (is_open) fill = wui_tk_color_lighten(fill, 0.04f);
        if (held) fill = wui_tk_color_lighten(fill, 0.12f);
        else if (hovered) fill = wui_tk_color_lighten(fill, 0.06f);
    }
    wui_tk_color border = im->palette.border_strong;
    if (disabled) border = wui_tk_rgba(0u, 0u, 0u, 0u);
    else if (focused) border = im->palette.accent_hover;
    else if (is_open) border = im->palette.accent;
    float border_w = disabled ? 0.0f : wui_tk_max_f(1.0f, wui_tk_imm_i_roundf(im->metrics.scale));

    uint32_t op_first = bf->slice->op_count;
    (void)wui_tk_slice_add_rect(
        bf->slice, box_rect, fill, wui_tk_imm_i_px(im, 3.0f), border, border_w, WUI_TK_CORNER_ALL);

    float arrow_zone = wui_tk_imm_i_px(im, 22.0f);
    wui_tk_rect2f text_clip = wui_tk_rect2f_make(
        box_rect.x + wui_tk_imm_i_px(im, 8.0f), box_rect.y,
        wui_tk_max_f(1.0f, box_rect.width - wui_tk_imm_i_px(im, 8.0f) - arrow_zone), box_rect.height);
    if (wui_tk_slice_push_clip(bf->slice, text_clip, true) == WUI_TK_OK) {
        if (!wui_tk_str_is_empty(preview)) {
            wui_tk_color pcol = disabled ? im->palette.text_muted : im->palette.text_primary;
            wui_tk_imm_i_draw_aligned_text(im, bf, text_clip, preview, pcol, false);
        }
        (void)wui_tk_slice_pop_clip(bf->slice);
    }

    (void)wui_tk_imm_add_chevron(
        ctx, id ^ 0x434D4255ULL,
        wui_tk_vec2f_make(box_rect.x + box_rect.width - arrow_zone * 0.5f, box_rect.y + box_rect.height * 0.5f),
        wui_tk_imm_i_px(im, 8.0f),
        is_open ? -90.0f : 90.0f,
        disabled ? im->palette.text_muted : im->palette.text_secondary,
        wui_tk_imm_i_px(im, 1.5f));

    if (!wui_tk_str_is_empty(parsed.display)) {
        wui_tk_rect2f lframe = wui_tk_rect2f_make(
            box_rect.x + box_rect.width + label_gap, box_rect.y,
            wui_tk_max_f(0.0f, item_rect.width - box_rect.width - label_gap), box_rect.height);
        wui_tk_color lcol = disabled ? im->palette.text_muted : im->palette.text_primary;
        wui_tk_imm_i_draw_aligned_text(im, bf, lframe, parsed.display, lcol, false);
    }
    uint32_t op_end = bf->slice->op_count;

    wui_tk_imm_i_record_audit(
        im, bf, id, WUI_TK_AUDIT_WIDGET_COMBO, op_first, op_end,
        box_rect, preview, false, true, false, frame_h);

    if (!is_open || im->builder_depth >= IMM_MAX_SLICE_DEPTH) {
        return false;
    }

    float popup_h = wui_tk_imm_i_px(im, 220.0f);
    wui_tk_rect2f popup_rect = wui_tk_rect2f_make(
        im->open_combo_anchor.x, im->open_combo_anchor.y, im->open_combo_width, popup_h);
    if (wui_tk_slice_reset(&im->combo_slice, popup_rect) != WUI_TK_OK) {
        return false;
    }

    wui_tk_vec2f parent_spacing = bf->spacing;
    wui_tk_font_role parent_role = bf->font_role;
    float parent_fsz = bf->unscaled_font_size;
    wui_tk_id parent_id = bf->id_depth > 0u
        ? im->id_stack[bf->id_base + bf->id_depth - 1u]
        : WUI_TK_FNV1A64_BASIS;

    if (!WUI_TK_GROW(im->builders, im->builder_cap, im->builder_depth + 1u)) {
        return false;
    }

    imm_builder_frame *ov = &im->builders[im->builder_depth++];
    memset(ov, 0, sizeof(*ov));
    ov->slice = &im->combo_slice;
    ov->bounds = popup_rect;
    ov->is_overlay = 1u;
    ov->id_base = im->id_stack_count;
    ov->disabled_base = im->disabled_stack_count;
    ov->padding_base = im->padding_stack_count;
    ov->spacing_base = im->spacing_stack_count;
    ov->font_base = im->font_stack_count;
    wui_tk_imm_i_current_atlas_dims(&ov->entry_atlas_w, &ov->entry_atlas_h);
    float pad_x = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.frame_padding_x));
    float pad_y = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.frame_padding_y));
    ov->padding = wui_tk_vec2f_make(pad_x * 0.5f, pad_y);
    ov->spacing = parent_spacing;
    ov->font_role = parent_role;
    ov->unscaled_font_size = parent_fsz;
    ov->cursor = wui_tk_vec2f_make(popup_rect.x + pad_x * 0.5f, popup_rect.y + pad_y);
    ov->prev_item_start = ov->cursor;
    ov->prev_item_max_x = ov->cursor.x;
    ov->row_max_y = ov->cursor.y;
    if (WUI_TK_GROW(im->id_stack, im->id_stack_cap, im->id_stack_count + 1u)) {
        im->id_stack[im->id_stack_count++] = parent_id;
        ov->id_depth = 1u;
    }
    im->combo_recording = 1u;

    (void)wui_tk_slice_add_rect(
        &im->combo_slice, popup_rect, im->palette.surface_raised, wui_tk_imm_i_px(im, 4.0f),
        im->palette.border, wui_tk_max_f(1.0f, wui_tk_imm_i_roundf(im->metrics.scale)), WUI_TK_CORNER_ALL);
    return true;
}

bool wui_tk_imm_begin_labeled_combo(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str label,
    wui_tk_str preview) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_align_text_to_frame(ctx, wui_tk_metrics_frame_height(&im->metrics));
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    wui_tk_imm_text_unformatted(ctx, parsed.display);

    bf = wui_tk_imm_i_active_builder(ctx);
    float avail = wui_tk_imm_content_region_avail(ctx).x;
    float box_w = wui_tk_clamp_f(avail * 0.5f, wui_tk_imm_i_px(im, 112.0f), wui_tk_imm_i_px(im, 180.0f));
    float label_end = bf->last_item_rect.x + bf->last_item_rect.width;
    float win_right = bf->bounds.x + bf->bounds.width - bf->padding.x;
    if (label_end + wui_tk_imm_i_px(im, 8.0f) + box_w <= win_right) {
        float local_x = bf->cursor.x - bf->bounds.x;
        wui_tk_imm_same_line(ctx, local_x + wui_tk_max_f(0.0f, avail - box_w), -1.0f);
    } else {
        box_w = -1.0f;
    }
    wui_tk_imm_set_next_item_width(ctx, box_w);
    return wui_tk_imm_begin_combo(ctx, id_str, preview);
}

void wui_tk_imm_end_combo(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl || ctx->impl->combo_recording == 0u || ctx->impl->builder_depth == 0u) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_builder_frame *ov = &im->builders[im->builder_depth - 1u];
    float ov_row_max_y = ov->row_max_y;
    float ov_bounds_y = ov->bounds.y;
    uint32_t entry_w = ov->entry_atlas_w;
    uint32_t entry_h = ov->entry_atlas_h;
    wui_tk_imm_i_rewind_builder_stacks(im, ov);
    im->builder_depth--;
    wui_tk_imm_i_rescale_outer_builders(im, &im->combo_slice, entry_w, entry_h);
    float pad_y = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, im->metrics.frame_padding_y));
    float final_h = wui_tk_max_f(
        wui_tk_metrics_frame_height(&im->metrics) + pad_y * 2.0f,
        ov_row_max_y - ov_bounds_y + pad_y);
    if (im->combo_slice.op_count > 0u) {
        im->combo_slice.ops[0].bounds.height = final_h;
    }
    if (im->combo_slice.instance_count > 0u) {
        im->combo_slice.instances[0].height = final_h;
    }
    im->combo_slice.bounds.height = final_h;
    wui_tk_imm_i_current_atlas_dims(&im->combo_atlas_w, &im->combo_atlas_h);
    im->combo_recording = 0u;
}

bool wui_tk_imm_begin_tab_bar(wui_tk_imm_ctx *ctx, wui_tk_str id_str) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || ctx->impl->tab_depth >= IMM_MAX_TAB_DEPTH) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (!WUI_TK_GROW(im->tab_stack, im->tab_stack_cap, im->tab_depth + 1u)) {
        return false;
    }
    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##TabBar"));
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_id bar_id = wui_tk_imm_i_resolve_id_b(im, bf, WUI_TK_LIT("##Bar"));
    float bar_h = wui_tk_metrics_frame_height(&im->metrics);
    float avail_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);

    (void)wui_tk_slice_add_rect(
        bf->slice,
        wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y + bar_h - 1.0f, avail_w, 1.0f),
        im->palette.border, 0.0f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_NONE);

    imm_tab_scope *sc = &im->tab_stack[im->tab_depth++];
    sc->bar_id = bar_id;
    sc->origin = bf->cursor;
    sc->next_tab_x = bf->cursor.x;
    sc->bar_height = bar_h;
    sc->content_start_y = bf->cursor.y + bar_h + wui_tk_imm_i_px(im, 6.0f);
    sc->content_max_end_y = sc->content_start_y;
    sc->tab_index = 0u;
    return true;
}

bool wui_tk_imm_begin_tab_item(wui_tk_imm_ctx *ctx, wui_tk_str label) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || ctx->impl->tab_depth == 0u) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_tab_scope *bar = &im->tab_stack[im->tab_depth - 1u];
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    wui_tk_id tab_id = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##Tab"));

    wui_tk_id active_tab = imm_w_get_tab(im, bar->bar_id, bar->tab_index == 0u ? tab_id : 0u);
    bar->tab_index++;

    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    float tab_w = ceilf(wui_tk_ui_measure_text(bf->font_role, font_px, parsed.display, 0.0f).x)
        + wui_tk_imm_i_px(im, 20.0f);
    wui_tk_rect2f tab_rect = wui_tk_rect2f_make(bar->next_tab_x, bar->origin.y, tab_w, bar->bar_height);
    bar->next_tab_x = tab_rect.x + tab_rect.width + wui_tk_imm_i_px(im, 2.0f);

    bf->cursor = wui_tk_vec2f_make(tab_rect.x, tab_rect.y);
    wui_tk_imm_i_submit_item_raw(im, bf, tab_rect, tab_id, WUI_TK_CURSOR_ARROW, true);

    if (wui_tk_imm_i_item_clicked(im, bf, tab_id, WUI_TK_MOUSE_LEFT)) {
        imm_w_set_tab(im, bar->bar_id, tab_id);
        active_tab = tab_id;
    }
    bool selected = (active_tab == tab_id);

    uint32_t flags = WUI_TK_STATE_NONE;
    if (selected) flags |= WUI_TK_STATE_SELECTED;
    if (wui_tk_imm_i_item_hovered(im, bf, tab_id, false)) flags |= WUI_TK_STATE_HOVERED;
    if (wui_tk_imm_i_item_active(im, bf, tab_id)) flags |= WUI_TK_STATE_ACTIVE;
    if (tab_id == im->focused_field_id) {
        flags |= WUI_TK_STATE_FOCUSED;
    }
    if (wui_tk_imm_i_is_disabled(bf)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = bf->slice->op_count;
    (void)wui_tk_paint_tab(bf->slice, &im->palette, &im->metrics, tab_rect, label, flags);
    uint32_t op_end = bf->slice->op_count;

    wui_tk_imm_i_record_audit(
        im, bf, tab_id, WUI_TK_AUDIT_WIDGET_TAB, op_first, op_end,
        tab_rect, parsed.display, true, true, false, bar->bar_height);

    if (selected) {
        bf->cursor = wui_tk_vec2f_make(bar->origin.x, bar->content_start_y);
        bf->prev_item_start = bf->cursor;
        bf->prev_item_max_x = bf->cursor.x;
        bf->row_max_y = bar->content_start_y;
        return true;
    }
    return false;
}

void wui_tk_imm_end_tab_item(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || ctx->impl->tab_depth == 0u) {
        return;
    }
    imm_tab_scope *bar = &ctx->impl->tab_stack[ctx->impl->tab_depth - 1u];
    if (bf->cursor.y > bar->content_max_end_y) {
        bar->content_max_end_y = bf->cursor.y;
    }
}

void wui_tk_imm_end_tab_bar(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || ctx->impl->tab_depth == 0u) {
        return;
    }
    imm_tab_scope bar = ctx->impl->tab_stack[--ctx->impl->tab_depth];
    bf->cursor = wui_tk_vec2f_make(bar.origin.x, bar.content_max_end_y);
    bf->prev_item_start = bf->cursor;
    bf->prev_item_max_x = bf->cursor.x;
    bf->row_max_y = bar.content_max_end_y;
    wui_tk_imm_pop_id(ctx);
}

bool wui_tk_imm_tree_folder_row(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str label,
    wui_tk_str folder_icon_utf8,
    bool default_open,
    bool force_open) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_id key = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##TreeRow"));
    bool open = wui_tk_imm_get_bool_state(ctx, key, default_open);

    float row_h = wui_tk_metrics_frame_height(&im->metrics);
    float width = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    wui_tk_rect2f rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, width, row_h);

    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##TreeRow"));
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_id hit_id = wui_tk_imm_i_resolve_id_b(im, bf, WUI_TK_LIT("##Folder"));
    wui_tk_imm_i_submit_item_raw(im, bf, rect, hit_id, WUI_TK_CURSOR_ARROW, true);
    bool clicked = wui_tk_imm_i_item_clicked(im, bf, hit_id, WUI_TK_MOUSE_LEFT);
    bool hovered = wui_tk_imm_i_item_hovered(im, bf, hit_id, false);
    wui_tk_imm_pop_id(ctx);
    bf = wui_tk_imm_i_active_builder(ctx);

    if (clicked && !force_open) {
        open = !open;
        wui_tk_imm_set_bool_state(ctx, key, open);
    }
    bool shown = open || force_open;

    uint32_t flags = WUI_TK_STATE_NONE;
    if (hovered) flags |= WUI_TK_STATE_HOVERED;
    if (shown) flags |= WUI_TK_STATE_OPEN;
    if (wui_tk_imm_i_is_disabled(bf)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = bf->slice->op_count;
    (void)wui_tk_paint_tree_row(
        bf->slice, &im->palette, &im->metrics, rect, label, folder_icon_utf8, flags);
    uint32_t op_end = bf->slice->op_count;

    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    wui_tk_imm_i_record_audit(
        im, bf, hit_id, WUI_TK_AUDIT_WIDGET_TREE_ROW, op_first, op_end,
        rect, parsed.display, true, true, false, row_h);
    return shown;
}

float wui_tk_imm_tree_item_indent(const wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return 16.0f;
    }
    return wui_tk_imm_i_px(ctx->impl, 16.0f);
}

bool wui_tk_imm_collapsible_section(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str title,
    bool *io_open,
    bool *out_reset_clicked,
    wui_tk_str reset_tooltip) {
    if (out_reset_clicked) {
        *out_reset_clicked = false;
    }
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || !io_open) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Section"));
    bf = wui_tk_imm_i_active_builder(ctx);

    float row_h = wui_tk_metrics_frame_height(&im->metrics);
    float full_w = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    float reset_gap = out_reset_clicked ? wui_tk_imm_i_px(im, 4.0f) : 0.0f;
    float reset_w = out_reset_clicked ? row_h : 0.0f;
    float toggle_w = wui_tk_max_f(1.0f, full_w - reset_w - reset_gap);

    wui_tk_rect2f toggle_rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, toggle_w, row_h);
    wui_tk_id toggle_id = wui_tk_imm_i_resolve_id_b(im, bf, WUI_TK_LIT("##Header"));
    wui_tk_imm_i_submit_item_raw(im, bf, toggle_rect, toggle_id, WUI_TK_CURSOR_ARROW, true);

    if (wui_tk_imm_i_item_clicked(im, bf, toggle_id, WUI_TK_MOUSE_LEFT)) {
        *io_open = !(*io_open);
    }
    bool hovered = wui_tk_imm_i_item_hovered(im, bf, toggle_id, false);
    wui_tk_color hdr_fill = hovered ? im->palette.surface_hover : im->palette.surface_raised;
    (void)wui_tk_imm_add_animated_box(
        ctx, toggle_id, toggle_rect, hdr_fill, wui_tk_rgba(0u, 0u, 0u, 0u),
        wui_tk_imm_i_px(im, 4.0f), 0.0f, 90u, 150u, WUI_TK_EASING_EASE_OUT_CUBIC, WUI_TK_CORNER_ALL);

    (void)wui_tk_imm_add_chevron(
        ctx, toggle_id ^ 0x534543ULL,
        wui_tk_vec2f_make(toggle_rect.x + wui_tk_imm_i_px(im, 10.0f), toggle_rect.y + toggle_rect.height * 0.5f),
        wui_tk_imm_i_px(im, 8.0f),
        *io_open ? 90.0f : 0.0f,
        im->palette.text_secondary,
        wui_tk_imm_i_px(im, 1.6f));

    wui_tk_imm_push_font(ctx, WUI_TK_FONT_BOLD, im->metrics.small_size);
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_parsed_label parsed = wui_tk_split_label(title);
    wui_tk_rect2f tframe = wui_tk_rect2f_make(
        toggle_rect.x + wui_tk_imm_i_px(im, 22.0f), toggle_rect.y,
        wui_tk_max_f(1.0f, toggle_rect.width - wui_tk_imm_i_px(im, 28.0f)), toggle_rect.height);
    wui_tk_imm_i_draw_aligned_text(im, bf, tframe, parsed.display, im->palette.text_primary, false);
    wui_tk_imm_pop_font(ctx);

    if (out_reset_clicked) {
        wui_tk_imm_same_line(ctx, 0.0f, reset_gap);
        *out_reset_clicked = wui_tk_imm_icon_button(
            ctx, WUI_TK_LIT("##Reset"), WUI_TK_LIT(IMM_ICON_ROTATE_CCW), reset_tooltip, row_h, false, false);
    }

    wui_tk_imm_pop_id(ctx);
    return *io_open;
}

wui_tk_splitter_action wui_tk_imm_splitter(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_splitter_edge edge,
    bool area_before,
    float *io_size,
    float min_size,
    float max_size) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || !io_size) {
        return WUI_TK_SPLITTER_NONE;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Splitter"));
    bool along_x = (edge.axis == WUI_TK_SPLITTER_X);
    float pos = edge.position;
    float grab = edge.gap * 0.5f + wui_tk_imm_i_px(im, 4.0f);
    wui_tk_rect2f bounds = along_x
        ? wui_tk_rect2f_make(pos - grab, edge.start, grab * 2.0f, wui_tk_max_f(1.0f, edge.end - edge.start))
        : wui_tk_rect2f_make(edge.start, pos - grab, wui_tk_max_f(1.0f, edge.end - edge.start), grab * 2.0f);

    wui_tk_cursor split_cursor = along_x ? WUI_TK_CURSOR_RESIZE_EW : WUI_TK_CURSOR_RESIZE_NS;
    wui_tk_imm_i_submit_item_raw(im, bf, bounds, id, split_cursor, false);

    bool disabled = wui_tk_imm_i_is_disabled(bf);
    bool hovered = !disabled && (im->hovered_id == id ||
        (im->active_id == 0u && im->popup_count == 0u && wui_tk_rect2f_contains(bounds, im->input.mouse_pos)));
    if (hovered && im->input.mouse_clicked[WUI_TK_MOUSE_LEFT] != 0u && im->active_id == 0u) {
        im->active_id = id;
    }
    bool held = !disabled && (im->active_id == id);

    imm_splitter_drag_entry *drag = imm_w_get_splitter_state(im, id);
    wui_tk_splitter_action action = WUI_TK_SPLITTER_NONE;

    if (!held) {
        if (drag) drag->ignore_drag = 0u;
    } else if (drag) {
        if (im->prev_active_id != id) {
            drag->click_offset = along_x
                ? (im->input.mouse_pos.x - bounds.x)
                : (im->input.mouse_pos.y - bounds.y);
        }
        if (drag->ignore_drag == 0u && im->input.mouse_double_clicked[WUI_TK_MOUSE_LEFT] != 0u) {
            drag->ignore_drag = 1u;
            action = WUI_TK_SPLITTER_DOUBLE_CLICK;
        } else if (drag->ignore_drag == 0u) {
            float delta = along_x
                ? (im->input.mouse_pos.x - drag->click_offset - bounds.x)
                : (im->input.mouse_pos.y - drag->click_offset - bounds.y);
            float lo = wui_tk_min_f(min_size, *io_size);
            float hi = wui_tk_max_f(max_size, *io_size);
            float resized = wui_tk_clamp_f(*io_size + (area_before ? delta : -delta), lo, hi);
            if (resized != *io_size) {
                pos += area_before ? (resized - *io_size) : (*io_size - resized);
                *io_size = resized;
                im->active_edited = 1u;
                action = WUI_TK_SPLITTER_MOVE;
            }
        }
    }

    if (hovered || held) {
        im->requested_cursor = split_cursor;
        float thick = wui_tk_imm_i_px(im, 2.0f);
        wui_tk_rect2f bar = along_x
            ? wui_tk_rect2f_make(pos - thick * 0.5f, edge.start, thick, wui_tk_max_f(1.0f, edge.end - edge.start))
            : wui_tk_rect2f_make(edge.start, pos - thick * 0.5f, wui_tk_max_f(1.0f, edge.end - edge.start), thick);
        (void)wui_tk_slice_add_rect(
            bf->slice, bar, held ? im->palette.accent : im->palette.accent_hover,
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
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    float label_w = wui_tk_ui_measure_text(bf->font_role, font_px, parsed.display, 0.0f).x;
    float sc_w = wui_tk_str_is_empty(shortcut)
        ? 0.0f
        : (wui_tk_imm_i_px(im, 24.0f) + wui_tk_ui_measure_text(bf->font_role, font_px, shortcut, 0.0f).x);
    float gutter = checked ? wui_tk_imm_i_px(im, 22.0f) : wui_tk_imm_i_px(im, 8.0f);
    float min_w = gutter + label_w + sc_w + wui_tk_imm_i_px(im, 10.0f);
    float avail_w = wui_tk_imm_content_region_avail(ctx).x;
    float width = wui_tk_max_f(avail_w, min_w);
    float height = wui_tk_metrics_frame_height(&im->metrics);

    if (!enabled) {
        wui_tk_imm_begin_disabled(ctx, true);
    }
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_rect2f rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, width, height);
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##MenuItem"));
    wui_tk_imm_i_submit_item_raw(im, bf, rect, id, WUI_TK_CURSOR_ARROW, true);

    bool hovered = wui_tk_imm_i_item_hovered(im, bf, id, false);
    bool clicked = enabled && wui_tk_imm_i_item_clicked(im, bf, id, WUI_TK_MOUSE_LEFT);

    uint32_t flags = WUI_TK_STATE_NONE;
    if (hovered) flags |= WUI_TK_STATE_HOVERED;
    if (wui_tk_imm_i_item_active(im, bf, id)) flags |= WUI_TK_STATE_ACTIVE;
    if (id == im->focused_field_id) {
        flags |= WUI_TK_STATE_FOCUSED;
    }
    if (checked) flags |= WUI_TK_STATE_CHECKED;
    if (!enabled || wui_tk_imm_i_is_disabled(bf)) flags |= WUI_TK_STATE_DISABLED;

    uint32_t op_first = bf->slice->op_count;
    (void)wui_tk_paint_menu_item(
        bf->slice, &im->palette, &im->metrics, rect, label, shortcut, flags);
    uint32_t op_end = bf->slice->op_count;

    wui_tk_imm_i_record_audit(
        im, bf, id, WUI_TK_AUDIT_WIDGET_MENU_ITEM, op_first, op_end,
        rect, parsed.display, true, true, false, height);

    if (!enabled) {
        wui_tk_imm_end_disabled(ctx);
    }
    if (clicked) {
        if (im->combo_recording) {
            im->open_combo_id = 0u;
        }
        if (im->popup_count > 0u) {
            wui_tk_imm_close_all_popups(ctx);
        }
    }
    return clicked;
}

bool wui_tk_imm_begin_menu_popup(wui_tk_imm_ctx *ctx, wui_tk_str id) {
    if (!ctx || !ctx->impl || wui_tk_str_is_empty(id)) {
        return false;
    }
    if (!wui_tk_imm_begin_popup(ctx, id, wui_tk_vec2f_make(0.0f, 0.0f))) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float sy = wui_tk_max_f(2.0f, 2.0f * wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, 6.0f) * 0.5f));
    wui_tk_imm_push_item_spacing(ctx, wui_tk_vec2f_make(wui_tk_imm_i_px(im, 8.0f), sy));
    return true;
}

bool wui_tk_imm_begin_menu_popup_context_item(wui_tk_imm_ctx *ctx, wui_tk_str id) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (wui_tk_imm_is_item_hovered(ctx, true) && im->input.mouse_released[WUI_TK_MOUSE_RIGHT] != 0u) {
        wui_tk_imm_open_popup(
            ctx,
            !wui_tk_str_is_empty(id) ? id : WUI_TK_LIT("##Ctx"),
            im->input.mouse_pos,
            true);
    }
    return wui_tk_imm_begin_menu_popup(ctx, id);
}

void wui_tk_imm_end_menu_popup(wui_tk_imm_ctx *ctx) {
    if (!ctx || !ctx->impl) {
        return;
    }
    if (wui_tk_imm_i_active_builder(ctx)) {
        wui_tk_imm_pop_item_spacing(ctx);
    }
    wui_tk_imm_end_popup(ctx);
}

/* ---- Callouts, Chips, Segmented Controls, Cards, Pictograms ---- */

bool wui_tk_imm_header_with_icon_action(
    wui_tk_imm_ctx *ctx,
    wui_tk_str title,
    wui_tk_str button_id,
    wui_tk_str icon_utf8,
    wui_tk_str tooltip) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float frame = wui_tk_metrics_frame_height(&im->metrics);
    float action_x = bf->bounds.width - bf->padding.x - frame;
    float local_x = bf->cursor.x - bf->bounds.x;
    float wrap_limit = wui_tk_max_f(wui_tk_imm_i_px(im, 60.0f), action_x - local_x - wui_tk_imm_i_px(im, 8.0f));

    wui_tk_imm_push_font(ctx, WUI_TK_FONT_BOLD, im->metrics.title_size);
    bf = wui_tk_imm_i_active_builder(ctx);
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    wui_tk_vec2f row_pos = bf->cursor;
    wui_tk_vec2f measured = wui_tk_ui_measure_text(bf->font_role, font_px, title, wrap_limit);
    float row_h = wui_tk_max_f(frame, measured.y);
    wui_tk_rect2f title_frame = wui_tk_rect2f_make(row_pos.x, row_pos.y, measured.x, row_h);
    if (measured.y <= font_px * 1.3f) {
        wui_tk_imm_i_draw_aligned_text(im, bf, title_frame, title, im->palette.text_primary, false);
    } else {
        (void)wui_tk_imm_add_text(ctx, row_pos, title, im->palette.text_primary, wrap_limit);
    }
    wui_tk_imm_i_submit_item_raw(im, bf, title_frame, 0u, WUI_TK_CURSOR_ARROW, true);
    wui_tk_imm_pop_font(ctx);

    wui_tk_imm_same_line(ctx, action_x, -1.0f);
    return wui_tk_imm_icon_button(ctx, button_id, icon_utf8, tooltip, 0.0f, false, false);
}

static bool imm_w_link_button(wui_tk_imm_ctx *ctx, wui_tk_str label, bool selected, wui_tk_cursor cursor) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    wui_tk_vec2f sz = wui_tk_ui_measure_text(bf->font_role, font_px, parsed.display, 0.0f);
    wui_tk_vec2f pos = bf->cursor;
    wui_tk_rect2f rect = wui_tk_rect2f_make(pos.x, pos.y, sz.x, sz.y);
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##Link"));
    wui_tk_imm_i_submit_item_raw(im, bf, rect, id, cursor, true);

    bool clicked = wui_tk_imm_i_item_clicked(im, bf, id, WUI_TK_MOUSE_LEFT);
    bool hovered = wui_tk_imm_i_item_hovered(im, bf, id, false);
    bool disabled = wui_tk_imm_i_is_disabled(bf);
    bool held = wui_tk_imm_i_item_active(im, bf, id);
    wui_tk_color col = im->palette.accent;
    if (disabled) {
        col = im->palette.text_muted;
    } else if (held) {
        col = im->palette.action_active;
    } else if (hovered) {
        col = im->palette.accent_hover;
    }
    (void)wui_tk_imm_add_text(ctx, pos, parsed.display, col, 0.0f);
    bool focused = id == im->focused_field_id;
    if ((hovered || held || selected || focused) && !disabled) {
        (void)wui_tk_imm_add_line(
            ctx,
            wui_tk_vec2f_make(rect.x, rect.y + rect.height),
            wui_tk_vec2f_make(rect.x + rect.width, rect.y + rect.height),
            col, selected ? 2.0f : 1.0f);
    }
    return clicked;
}

bool wui_tk_imm_link_button(wui_tk_imm_ctx *ctx, wui_tk_str label) {
    return imm_w_link_button(ctx, label, false, WUI_TK_CURSOR_HAND);
}

bool wui_tk_imm_show_advanced_toggle(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id,
    wui_tk_str show_label,
    wui_tk_str hide_label,
    bool *io_open) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !io_open) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_str text = *io_open ? hide_label : show_label;
    wui_tk_str label = text;
    if (im->arena && !wui_tk_str_is_empty(id)) {
        size_t total = text.len + 3u + id.len;
        char *buf = (char *)wui_tk_arena_alloc(im->arena, total + 1u, 1u);
        if (buf) {
            if (text.len > 0u && text.data) memcpy(buf, text.data, text.len);
            memcpy(buf + text.len, "###", 3u);
            if (id.len > 0u && id.data) memcpy(buf + text.len + 3u, id.data, id.len);
            buf[total] = '\0';
            label = wui_tk_str_from(buf, total);
        }
    }
    if (imm_w_link_button(ctx, label, *io_open, WUI_TK_CURSOR_ARROW)) {
        *io_open = !(*io_open);
    }
    return *io_open;
}

bool wui_tk_imm_callout(
    wui_tk_imm_ctx *ctx,
    wui_tk_severity level,
    wui_tk_str text,
    wui_tk_str action_label) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_color color = im->palette.accent;
    const char *icon = IMM_ICON_INFO;
    if (level == WUI_TK_SEVERITY_ERROR) {
        color = im->palette.danger;
        icon = IMM_ICON_ERROR;
    } else if (level == WUI_TK_SEVERITY_WARNING) {
        color = im->palette.warning;
        icon = IMM_ICON_WARNING;
    }

    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(text) ? text : WUI_TK_LIT("##Callout"));
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_vec2f start = bf->cursor;
    float width = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    float padding = wui_tk_imm_i_px(im, 12.0f);
    float scaled_fs = wui_tk_imm_scaled_font_size(ctx);
    float icon_w = scaled_fs + wui_tk_imm_i_px(im, 10.0f);
    float body_w = wui_tk_max_f(1.0f, width - padding * 2.0f - icon_w);

    size_t bg_slot = bf->slice->instance_count;
    size_t op_slot = bf->slice->op_count;
    wui_tk_rect2f placeholder = wui_tk_rect2f_make(start.x, start.y, width, wui_tk_max_f(1.0f, padding * 2.0f));
    (void)wui_tk_slice_add_rect(
        bf->slice, placeholder,
        wui_tk_color_with_alpha(color, 0.12f),
        wui_tk_imm_i_px(im, 8.0f),
        wui_tk_color_with_alpha(color, 0.35f),
        1.0f, WUI_TK_CORNER_ALL);

    wui_tk_vec2f body_pos = wui_tk_vec2f_make(start.x + padding + icon_w, start.y + padding);
    bf->cursor = body_pos;
    wui_tk_vec2f text_sz = wui_tk_imm_add_text(ctx, body_pos, text, im->palette.text_primary, body_w);
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_imm_i_submit_item_raw(
        im, bf, wui_tk_rect2f_make(body_pos.x, body_pos.y, text_sz.x, text_sz.y), 0u, WUI_TK_CURSOR_ARROW, true);

    bool clicked = false;
    float content_bottom = body_pos.y + text_sz.y;
    if (!wui_tk_str_is_empty(action_label)) {
        bf->cursor = wui_tk_vec2f_make(body_pos.x, content_bottom + wui_tk_imm_i_px(im, 6.0f));
        float label_w = wui_tk_imm_measure_button_width(ctx, action_label, false);
        clicked = wui_tk_imm_button(
            ctx, action_label, label_w > body_w ? wui_tk_vec2f_make(body_w, 0.0f) : wui_tk_vec2f_make(0.0f, 0.0f));
        bf = wui_tk_imm_i_active_builder(ctx);
        content_bottom = bf->last_item_rect.y + bf->last_item_rect.height;
    }

    float box_h = wui_tk_max_f(1.0f, (content_bottom + padding) - start.y);
    if (bg_slot < bf->slice->instance_count) {
        bf->slice->instances[bg_slot].height = box_h;
    }
    if (op_slot < bf->slice->op_count) {
        bf->slice->ops[op_slot].bounds.height = box_h;
    }

    wui_tk_imm_draw_icon_at(
        ctx, wui_tk_cstr(icon),
        wui_tk_vec2f_make(start.x + padding + scaled_fs * 0.5f, start.y + padding + scaled_fs * 0.5f),
        im->metrics.body_size, color);

    bf = wui_tk_imm_i_active_builder(ctx);
    bf->cursor = wui_tk_vec2f_make(start.x, start.y + box_h);
    wui_tk_imm_dummy(ctx, wui_tk_vec2f_make(width, wui_tk_imm_i_px(im, 2.0f)));
    wui_tk_imm_pop_id(ctx);
    return clicked;
}

void wui_tk_imm_chip(wui_tk_imm_ctx *ctx, wui_tk_str text, wui_tk_color color) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_push_font(ctx, WUI_TK_FONT_BOLD, im->metrics.small_size);
    bf = wui_tk_imm_i_active_builder(ctx);
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    wui_tk_vec2f tsz = wui_tk_ui_measure_text(bf->font_role, font_px, text, 0.0f);
    float px = wui_tk_imm_i_px(im, 8.0f);
    float py = wui_tk_imm_i_px(im, 3.0f);
    wui_tk_vec2f pos = bf->cursor;
    float w = tsz.x + px * 2.0f;
    float h = tsz.y + py * 2.0f;
    wui_tk_rect2f rect = wui_tk_rect2f_make(pos.x, pos.y, w, h);
    wui_tk_imm_i_submit_item_raw(im, bf, rect, 0u, WUI_TK_CURSOR_ARROW, true);
    (void)wui_tk_slice_add_rect(
        bf->slice, rect, wui_tk_color_with_alpha(color, 0.18f), h * 0.5f,
        wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    wui_tk_imm_i_draw_aligned_text(im, bf, rect, text, color, true);
    wui_tk_imm_pop_font(ctx);
}

float wui_tk_imm_measure_chip_width(wui_tk_imm_ctx *ctx, wui_tk_str text) {
    wui_tk_metrics m = wui_tk_metrics_default(1.0f);
    if (ctx && ctx->impl) {
        m = ctx->impl->metrics;
    }
    float s = m.scale > 0.0f ? m.scale : 1.0f;
    float font_px = floorf(m.small_size * s + 0.5f);
    return wui_tk_ui_measure_text(WUI_TK_FONT_BOLD, font_px, text, 0.0f).x + 16.0f * s;
}

bool wui_tk_imm_segmented_control(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    const wui_tk_str *labels,
    size_t count,
    int32_t *io_index,
    float width,
    const wui_tk_str *optional_tooltips) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || !labels || count == 0u || !io_index) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Segmented"));
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_id group_id = wui_tk_imm_i_resolve_id_b(im, bf, WUI_TK_LIT("##Group"));

    float avail = wui_tk_imm_content_region_avail(ctx).x;
    float total = wui_tk_max_f(1.0f, width <= 0.0f ? avail : width);
    float seg_w = total / (float)count;
    float height = wui_tk_metrics_frame_height(&im->metrics);
    wui_tk_vec2f origin = bf->cursor;
    wui_tk_rect2f outer = wui_tk_rect2f_make(origin.x, origin.y, total, height);

    bool disabled = wui_tk_imm_i_is_disabled(bf);
    float rounding = wui_tk_imm_i_px(im, 3.0f);
    (void)wui_tk_slice_add_rect(
        bf->slice, outer,
        disabled ? im->palette.surface_raised : im->palette.field,
        rounding,
        disabled ? wui_tk_rgba(0u, 0u, 0u, 0u) : im->palette.border_strong,
        disabled ? 0.0f : 1.0f,
        WUI_TK_CORNER_ALL);

    /* Reserve an explicit instance slot for the sliding active pill underneath
     * segment labels; wui_tk_slice_add_rect skips zero-area transparent rects. */
    size_t pill_inst_idx = bf->slice->instance_count;
    wui_tk_instance pill_placeholder = {0};
    (void)wui_tk_slice_add_instance(bf->slice, pill_placeholder);

    bool changed = false;
    float x = origin.x;
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    for (size_t i = 0u; i < count; i++) {
        bf = wui_tk_imm_i_active_builder(ctx);
        bf->cursor = wui_tk_vec2f_make(x, origin.y);
        wui_tk_imm_push_id_int(ctx, (int64_t)i);
        bf = wui_tk_imm_i_active_builder(ctx);
        wui_tk_rect2f seg_rect = wui_tk_rect2f_make(x, origin.y, seg_w, height);
        wui_tk_id seg_id = wui_tk_imm_i_resolve_id_b(im, bf, WUI_TK_LIT("##Segment"));
        wui_tk_imm_i_submit_item_raw(im, bf, seg_rect, seg_id, WUI_TK_CURSOR_ARROW, true);
        if (wui_tk_imm_i_item_clicked(im, bf, seg_id, WUI_TK_MOUSE_LEFT) && *io_index != (int32_t)i) {
            *io_index = (int32_t)i;
            changed = true;
        }
        bool hovered = wui_tk_imm_i_item_hovered(im, bf, seg_id, false);
        wui_tk_imm_pop_id(ctx);
        bf = wui_tk_imm_i_active_builder(ctx);

        bool selected = (*io_index == (int32_t)i);
        float inset = wui_tk_imm_i_px(im, 2.0f);
        if (!selected && hovered && !disabled) {
            (void)wui_tk_imm_add_animated_box(
                ctx, seg_id,
                wui_tk_rect2f_make(x + inset, origin.y + inset, wui_tk_max_f(1.0f, seg_w - inset * 2.0f), wui_tk_max_f(1.0f, height - inset * 2.0f)),
                im->palette.surface_hover, wui_tk_rgba(0u, 0u, 0u, 0u),
                wui_tk_max_f(0.0f, rounding - wui_tk_imm_i_px(im, 1.0f)), 0.0f,
                80u, 140u, WUI_TK_EASING_EASE_OUT_CUBIC, WUI_TK_CORNER_ALL);
        }

        wui_tk_parsed_label parsed = wui_tk_split_label(labels[i]);
        wui_tk_str disp = wui_tk_imm_ellipsize_middle(
            ctx, parsed.display, wui_tk_max_f(1.0f, seg_w - wui_tk_imm_i_px(im, 8.0f)), im->arena);
        wui_tk_color lcol = disabled
            ? im->palette.text_muted
            : (selected ? wui_tk_rgba(255u, 255u, 255u, 255u) : im->palette.text_secondary);
        (void)wui_tk_paint_aligned_text(
            bf->slice, &im->metrics, seg_rect, disp, bf->font_role, font_px, lcol, true);

        if (hovered) {
            if (optional_tooltips && !wui_tk_str_is_empty(optional_tooltips[i])) {
                wui_tk_imm_set_tooltip(ctx, optional_tooltips[i]);
            } else if (!wui_tk_str_eq(disp, parsed.display)) {
                wui_tk_imm_set_tooltip(ctx, parsed.display);
            }
        }
        x += seg_w;
    }

    bf = wui_tk_imm_i_active_builder(ctx);
    if (*io_index >= 0 && (size_t)(*io_index) < count && pill_inst_idx < bf->slice->instance_count) {
        float inset = wui_tk_imm_i_px(im, 2.0f);
        float px = origin.x + seg_w * (float)(*io_index) + inset;
        float py = origin.y + inset;
        float pw = wui_tk_max_f(1.0f, seg_w - inset * 2.0f);
        float ph = wui_tk_max_f(1.0f, height - inset * 2.0f);
        wui_tk_color pcol = disabled ? im->palette.surface_hover : im->palette.action;
        wui_tk_instance pill = {0};
        pill.x = px;
        pill.y = py;
        pill.width = pw;
        pill.height = ph;
        pill.fill_from = pcol;
        pill.fill_to = pcol;
        pill.radius_q4 = wui_tk_to_fixed_q4(wui_tk_max_f(0.0f, rounding - wui_tk_imm_i_px(im, 1.0f)));
        pill.transform_slot = (uint8_t)bf->slice->current_xform_slot;
        pill.clip_slot = (uint8_t)bf->slice->current_clip_slot;
        pill.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_SOLID_RECT, WUI_TK_CORNER_ALL);
        pill.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);
        wui_tk_anim_table_apply_spatial_glide(
            &im->anims, group_id ^ 0x50494C4CULL, px, py, 120u, 210u, true, 0u, &pill);
        bf->slice->instances[pill_inst_idx] = pill;
    }

    bf->cursor = origin;
    wui_tk_imm_dummy(ctx, wui_tk_vec2f_make(total, height));
    wui_tk_imm_pop_id(ctx);
    return changed;
}

bool wui_tk_imm_pill(
    wui_tk_imm_ctx *ctx,
    wui_tk_str id_str,
    wui_tk_str label,
    bool selected,
    float row_right,
    bool first) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_parsed_label parsed = wui_tk_split_label(label);
    float font_px = wui_tk_imm_i_roundf(wui_tk_imm_i_px(im, bf->unscaled_font_size));
    float width = ceilf(wui_tk_ui_measure_text(bf->font_role, font_px, parsed.display, 0.0f).x)
        + wui_tk_imm_i_px(im, 20.0f);
    float height = wui_tk_metrics_frame_height(&im->metrics);
    float spacing = wui_tk_imm_i_px(im, 6.0f);

    if (!first && (bf->last_item_rect.x + bf->last_item_rect.width + spacing + width) <= row_right) {
        wui_tk_imm_same_line(ctx, 0.0f, spacing);
        bf = wui_tk_imm_i_active_builder(ctx);
    }

    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##PillScope"));
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_rect2f rect = wui_tk_rect2f_make(bf->cursor.x, bf->cursor.y, width, height);
    wui_tk_id id = wui_tk_imm_i_resolve_id_b(im, bf, WUI_TK_LIT("##Pill"));
    wui_tk_imm_i_submit_item_raw(im, bf, rect, id, WUI_TK_CURSOR_ARROW, true);

    bool clicked = wui_tk_imm_i_item_clicked(im, bf, id, WUI_TK_MOUSE_LEFT);
    bool hovered = wui_tk_imm_i_item_hovered(im, bf, id, false);
    wui_tk_color fill = selected
        ? im->palette.accent_soft
        : (hovered ? wui_tk_color_lighten(im->palette.surface_hover, 0.05f) : im->palette.surface_hover);
    wui_tk_color border = selected ? im->palette.accent : wui_tk_rgba(0u, 0u, 0u, 0u);
    (void)wui_tk_imm_add_animated_box(
        ctx, id, rect, imm_w_dim_if_disabled(bf, fill), border,
        height * 0.5f, selected ? 1.0f : 0.0f, 90u, 150u, WUI_TK_EASING_EASE_OUT_CUBIC, WUI_TK_CORNER_ALL);

    wui_tk_color text_col = wui_tk_imm_i_is_disabled(bf)
        ? im->palette.text_muted
        : (selected ? im->palette.text_primary : im->palette.text_secondary);
    wui_tk_imm_i_draw_aligned_text(im, bf, rect, parsed.display, text_col, true);
    wui_tk_imm_pop_id(ctx);
    return clicked;
}

bool wui_tk_imm_begin_card(wui_tk_imm_ctx *ctx, wui_tk_str id_str, wui_tk_color background, float padding) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || ctx->impl->card_depth >= IMM_MAX_CARD_DEPTH) {
        return false;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    if (!WUI_TK_GROW(im->card_stack, im->card_stack_cap, im->card_depth + 1u)) {
        return false;
    }
    wui_tk_imm_push_id(ctx, !wui_tk_str_is_empty(id_str) ? id_str : WUI_TK_LIT("##Card"));
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_vec2f start = bf->cursor;
    float width = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    float pad_px = wui_tk_imm_i_px(im, padding);
    wui_tk_color fill = background.a != 0u ? background : im->palette.surface_raised;
    float rounding_px = wui_tk_imm_i_px(im, 10.0f);

    imm_card_scope *sc = &im->card_stack[im->card_depth++];
    sc->bg_instance_idx = bf->slice->instance_count;
    sc->bg_op_idx = bf->slice->op_count;
    sc->fill = fill;
    sc->rounding_px = rounding_px;
    sc->padding_px = pad_px;
    sc->start_x = start.x;
    sc->start_y = start.y;
    sc->width = width;

    (void)wui_tk_slice_add_rect(
        bf->slice, wui_tk_rect2f_make(start.x, start.y, width, wui_tk_max_f(1.0f, pad_px * 2.0f)),
        fill, rounding_px, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);

    wui_tk_imm_indent(ctx, pad_px);
    wui_tk_imm_push_padding(ctx, wui_tk_vec2f_make(bf->padding.x + pad_px, bf->padding.y));
    bf = wui_tk_imm_i_active_builder(ctx);
    bf->cursor = wui_tk_vec2f_make(start.x + pad_px, start.y + pad_px);
    bf->prev_item_start = bf->cursor;
    bf->prev_item_max_x = bf->cursor.x;
    bf->row_max_y = bf->cursor.y;
    return true;
}

void wui_tk_imm_end_card(wui_tk_imm_ctx *ctx) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || ctx->impl->card_depth == 0u) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    imm_card_scope sc = im->card_stack[--im->card_depth];

    float content_end = wui_tk_max_f(sc.start_y + sc.padding_px, bf->cursor.y - bf->spacing.y);
    float card_bottom = content_end + sc.padding_px;
    float h = wui_tk_max_f(1.0f, card_bottom - sc.start_y);

    wui_tk_imm_pop_padding(ctx);
    wui_tk_imm_unindent(ctx, sc.padding_px);
    bf = wui_tk_imm_i_active_builder(ctx);

    if (sc.bg_instance_idx < bf->slice->instance_count) {
        bf->slice->instances[sc.bg_instance_idx].height = h;
    }
    if (sc.bg_op_idx < bf->slice->op_count) {
        bf->slice->ops[sc.bg_op_idx].bounds.height = h;
    }

    bf->cursor = wui_tk_vec2f_make(sc.start_x, sc.start_y);
    wui_tk_imm_i_submit_item_raw(
        im, bf, wui_tk_rect2f_make(sc.start_x, sc.start_y, sc.width, h),
        0u, WUI_TK_CURSOR_ARROW, true);
    wui_tk_imm_pop_id(ctx);
}

void wui_tk_imm_spinner(wui_tk_imm_ctx *ctx, float radius, wui_tk_color color) {
    wui_tk_imm_request_redraw_in(16);
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_vec2f pos = bf->cursor;
    wui_tk_imm_dummy(ctx, wui_tk_vec2f_make(radius * 2.0f, radius * 2.0f));
    wui_tk_vec2f center = wui_tk_vec2f_make(pos.x + radius, pos.y + radius);
    (void)wui_tk_imm_add_spinner(
        ctx, center,
        wui_tk_max_f(1.0f, radius - wui_tk_imm_i_px(im, 1.5f)),
        wui_tk_imm_i_px(im, 2.5f),
        color);
}

void wui_tk_imm_progress_bar(wui_tk_imm_ctx *ctx, float fraction, wui_tk_vec2f size) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_vec2f pos = bf->cursor;
    float width = size.x <= 0.0f ? wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x) : size.x;
    float height = size.y > 0.0f ? size.y : wui_tk_imm_i_px(im, 6.0f);
    wui_tk_rect2f track = wui_tk_rect2f_make(pos.x, pos.y, width, height);
    wui_tk_imm_i_submit_item_raw(im, bf, track, 0u, WUI_TK_CURSOR_ARROW, true);
    (void)wui_tk_slice_add_rect(
        bf->slice, track, im->palette.surface_hover, height * 0.5f,
        wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    float filled = width * wui_tk_clamp_f(fraction, 0.0f, 1.0f);
    if (filled > 0.5f) {
        float fw = wui_tk_min_f(width, wui_tk_max_f(filled, height));
        (void)wui_tk_slice_add_rect(
            bf->slice, wui_tk_rect2f_make(pos.x, pos.y, fw, height),
            im->palette.accent, height * 0.5f,
            wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    }
}

void wui_tk_imm_draw_icon_at(
    wui_tk_imm_ctx *ctx,
    wui_tk_str icon_utf8,
    wui_tk_vec2f center,
    float unscaled_size,
    wui_tk_color color) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || wui_tk_str_is_empty(icon_utf8)) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_imm_push_font(ctx, bf->font_role, unscaled_size);
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_rect2f target = wui_tk_rect2f_make(center.x - 32.0f, center.y - 32.0f, 64.0f, 64.0f);
    wui_tk_imm_i_draw_aligned_text(im, bf, target, icon_utf8, color, true);
    wui_tk_imm_pop_font(ctx);
}

static void imm_w_dashed_edge(
    wui_tk_imm_ctx *ctx,
    wui_tk_vec2f a,
    wui_tk_vec2f b,
    wui_tk_color color,
    float thickness,
    float dash_px,
    float step_px) {
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float length = sqrtf(dx * dx + dy * dy);
    if (length <= 0.5f) {
        return;
    }
    float ux = dx / length;
    float uy = dy / length;
    for (float t = 0.0f; t < length; t += step_px) {
        float end = wui_tk_min_f(length, t + dash_px);
        (void)wui_tk_imm_add_line(
            ctx,
            wui_tk_vec2f_make(a.x + ux * t, a.y + uy * t),
            wui_tk_vec2f_make(a.x + ux * end, a.y + uy * end),
            color, thickness);
    }
}

void wui_tk_imm_dashed_rect(
    wui_tk_imm_ctx *ctx,
    wui_tk_rect2f rect,
    wui_tk_color color,
    float thickness,
    float rounding,
    float dash,
    float gap) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float scaled_dash = wui_tk_imm_i_px(im, dash);
    float scaled_gap = wui_tk_imm_i_px(im, gap);
    float step = wui_tk_max_f(1.0f, scaled_dash + scaled_gap);
    float r = wui_tk_clamp_f(rounding, 0.0f, wui_tk_min_f(rect.width, rect.height) * 0.5f);

    float min_x = rect.x;
    float min_y = rect.y;
    float max_x = rect.x + rect.width;
    float max_y = rect.y + rect.height;

    imm_w_dashed_edge(ctx, wui_tk_vec2f_make(min_x + r, min_y), wui_tk_vec2f_make(max_x - r, min_y), color, thickness, scaled_dash, step);
    imm_w_dashed_edge(ctx, wui_tk_vec2f_make(max_x, min_y + r), wui_tk_vec2f_make(max_x, max_y - r), color, thickness, scaled_dash, step);
    imm_w_dashed_edge(ctx, wui_tk_vec2f_make(max_x - r, max_y), wui_tk_vec2f_make(min_x + r, max_y), color, thickness, scaled_dash, step);
    imm_w_dashed_edge(ctx, wui_tk_vec2f_make(min_x, max_y - r), wui_tk_vec2f_make(min_x, min_y + r), color, thickness, scaled_dash, step);

    if (r <= 0.5f) {
        return;
    }
    const float pi = 3.14159265358979323846f;
    wui_tk_vec2f centers[4] = {
        { min_x + r, min_y + r },
        { max_x - r, min_y + r },
        { max_x - r, max_y - r },
        { min_x + r, max_y - r }
    };
    for (int corner = 0; corner < 4; corner++) {
        float start_a = pi * (1.0f + 0.5f * (float)corner);
        for (int s = 0; s < 4; s++) {
            float a0 = start_a + (pi * 0.5f) * ((float)s / 4.0f);
            float a1 = start_a + (pi * 0.5f) * ((float)(s + 1) / 4.0f);
            (void)wui_tk_imm_add_line(
                ctx,
                wui_tk_vec2f_make(centers[corner].x + cosf(a0) * r, centers[corner].y + sinf(a0) * r),
                wui_tk_vec2f_make(centers[corner].x + cosf(a1) * r, centers[corner].y + sinf(a1) * r),
                color, thickness);
        }
    }
}

void wui_tk_imm_draw_playhead(
    wui_tk_imm_ctx *ctx,
    float x,
    float top,
    float bottom,
    wui_tk_color color,
    bool show_line) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float cap_top = top + wui_tk_imm_i_px(im, 1.0f);
    float cap_w = wui_tk_imm_i_px(im, 9.0f);
    float cap_h = wui_tk_imm_i_px(im, 8.5f);
    float cap_tip = cap_top + cap_h;
    (void)wui_tk_imm_add_playhead_cap(ctx, wui_tk_vec2f_make(x, cap_top), cap_w, cap_h, color);
    if (show_line && bottom > cap_tip) {
        (void)wui_tk_imm_add_line(
            ctx,
            wui_tk_vec2f_make(x, cap_tip - 1.0f),
            wui_tk_vec2f_make(x, bottom),
            color,
            wui_tk_imm_i_px(im, 1.5f));
    }
}

void wui_tk_imm_draw_scrim_label(
    wui_tk_imm_ctx *ctx,
    wui_tk_vec2f pos,
    wui_tk_color color,
    wui_tk_str text) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice || wui_tk_str_is_empty(text)) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    wui_tk_vec2f sz = wui_tk_imm_measure_text(ctx, text, 0.0f);
    float pad = wui_tk_imm_i_px(im, 3.0f);
    float pad_y = wui_tk_imm_i_px(im, 1.0f);
    wui_tk_rect2f scrim = wui_tk_rect2f_make(
        pos.x - pad, pos.y - pad_y, sz.x + pad * 2.0f, sz.y + pad_y * 2.0f);
    (void)wui_tk_slice_add_rect(
        bf->slice, scrim, wui_tk_color_with_alpha(im->palette.background, 0.72f),
        wui_tk_imm_i_px(im, 2.0f), wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    (void)wui_tk_imm_add_text(ctx, pos, text, color, 0.0f);
}

static void imm_w_picto_person(wui_tk_imm_ctx *ctx, wui_tk_rect2f r, wui_tk_color col) {
    float scale = wui_tk_min_f(r.width, r.height);
    float cx = r.x + r.width * 0.5f;
    float cy = r.y + r.height * 0.38f;
    float head_r = scale * 0.16f;
    (void)wui_tk_imm_add_solid_rect(
        ctx, wui_tk_rect2f_make(cx - head_r, cy - head_r, head_r * 2.0f, head_r * 2.0f),
        col, head_r, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    float body_hw = scale * 0.32f;
    float body_top = cy + head_r * 1.25f;
    float body_bot = r.y + r.height - r.height * 0.04f;
    if (body_bot > body_top) {
        (void)wui_tk_imm_add_solid_rect(
            ctx, wui_tk_rect2f_make(cx - body_hw, body_top, body_hw * 2.0f, body_bot - body_top),
            col, body_hw, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f,
            WUI_TK_CORNER_TOP_LEFT | WUI_TK_CORNER_TOP_RIGHT);
    }
}

static void imm_w_picto_picture(wui_tk_imm_ctx *ctx, wui_tk_rect2f r, float rounding, wui_tk_color col) {
    (void)wui_tk_imm_add_solid_rect(
        ctx, r, wui_tk_color_with_alpha(col, 0.35f), rounding,
        wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    float sun_r = wui_tk_min_f(r.width, r.height) * 0.10f;
    float sx = r.x + r.width * 0.72f;
    float sy = r.y + r.height * 0.30f;
    (void)wui_tk_imm_add_solid_rect(
        ctx, wui_tk_rect2f_make(sx - sun_r, sy - sun_r, sun_r * 2.0f, sun_r * 2.0f),
        col, sun_r, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    (void)wui_tk_imm_push_clip_rect(ctx, r, true);
    float p1w = r.width * 0.48f;
    float p1y = r.y + r.height * 0.46f;
    (void)wui_tk_imm_add_solid_rect(
        ctx, wui_tk_rect2f_make(r.x + r.width * 0.14f, p1y, p1w, (r.y + r.height) - p1y),
        col, p1w * 0.38f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f,
        WUI_TK_CORNER_TOP_LEFT | WUI_TK_CORNER_TOP_RIGHT);
    float p2w = r.width * 0.38f;
    float p2y = r.y + r.height * 0.58f;
    (void)wui_tk_imm_add_solid_rect(
        ctx, wui_tk_rect2f_make(r.x + r.width * 0.48f, p2y, p2w, (r.y + r.height) - p2y),
        wui_tk_color_lighten(col, 0.08f), p2w * 0.38f, wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f,
        WUI_TK_CORNER_TOP_LEFT | WUI_TK_CORNER_TOP_RIGHT);
    wui_tk_imm_pop_clip_rect(ctx);
}

void wui_tk_imm_draw_layout_pictogram(
    wui_tk_imm_ctx *ctx,
    wui_tk_layout_pictogram pictogram,
    wui_tk_rect2f rect,
    wui_tk_color footage_color,
    wui_tk_color material_color) {
    if (!wui_tk_imm_i_active_builder(ctx) || rect.width <= 1.0f || rect.height <= 1.0f) {
        return;
    }
    float rounding = wui_tk_min_f(rect.width, rect.height) * 0.08f;
    (void)wui_tk_imm_add_solid_rect(
        ctx, rect, wui_tk_rgba(12u, 12u, 15u, 255u), rounding,
        wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
    float half_h = rect.height * 0.5f;
    float gap = wui_tk_max_f(1.0f, rect.height * 0.02f);
    wui_tk_rect2f top_r = wui_tk_rect2f_make(rect.x, rect.y, rect.width, wui_tk_max_f(1.0f, half_h - gap));
    wui_tk_rect2f bot_r = wui_tk_rect2f_make(rect.x, rect.y + half_h + gap, rect.width, wui_tk_max_f(1.0f, half_h - gap));
    switch (pictogram) {
        case WUI_TK_PICTOGRAM_FULL:
            imm_w_picto_person(ctx, rect, footage_color);
            break;
        case WUI_TK_PICTOGRAM_SPLIT_TOP:
            imm_w_picto_picture(ctx, top_r, rounding, material_color);
            imm_w_picto_person(ctx, bot_r, footage_color);
            break;
        case WUI_TK_PICTOGRAM_SPLIT_BOTTOM:
            imm_w_picto_person(ctx, top_r, footage_color);
            imm_w_picto_picture(ctx, bot_r, rounding, material_color);
            break;
        case WUI_TK_PICTOGRAM_MATERIAL:
            imm_w_picto_picture(ctx, rect, rounding, material_color);
            break;
    }
    (void)wui_tk_imm_add_solid_rect(
        ctx, rect, wui_tk_rgba(0u, 0u, 0u, 0u), rounding,
        wui_tk_color_with_alpha(wui_tk_rgba(255u, 255u, 255u, 255u), 0.12f), 1.0f, WUI_TK_CORNER_ALL);
}

int32_t wui_tk_imm_dialog_buttons(
    wui_tk_imm_ctx *ctx,
    const wui_tk_dialog_button_desc *buttons,
    size_t count,
    float min_width,
    wui_tk_str note) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !buttons || count == 0u) {
        return -1;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float spacing = bf->spacing.x;
    float avail = wui_tk_imm_content_region_avail(ctx).x;
    float fcount = (float)count;
    float width = wui_tk_imm_i_px(im, min_width);
    for (size_t i = 0u; i < count; i++) {
        float bw = wui_tk_imm_measure_button_width(ctx, buttons[i].label, buttons[i].primary != 0u);
        if (bw > width) width = bw;
    }
    float max_per = wui_tk_max_f(1.0f, (avail - spacing * (fcount - 1.0f)) / fcount);
    if (width > max_per) width = max_per;
    float total = width * fcount + spacing * (fcount - 1.0f);

    if (!wui_tk_str_is_empty(note)) {
        if (wui_tk_imm_measure_text(ctx, note, 0.0f).x + spacing + total <= avail) {
            wui_tk_imm_align_text_to_frame(ctx, wui_tk_metrics_frame_height(&im->metrics));
            wui_tk_imm_text_colored(ctx, im->palette.text_muted, note);
            wui_tk_imm_same_line(ctx, 0.0f, -1.0f);
        } else {
            bf = wui_tk_imm_i_active_builder(ctx);
            wui_tk_vec2f pos = bf->cursor;
            wui_tk_vec2f sz = wui_tk_imm_add_text(ctx, pos, note, im->palette.text_muted, wui_tk_max_f(1.0f, avail));
            bf = wui_tk_imm_i_active_builder(ctx);
            wui_tk_imm_i_submit_item_raw(
                im, bf, wui_tk_rect2f_make(pos.x, pos.y, sz.x, sz.y), 0u, WUI_TK_CURSOR_ARROW, true);
        }
    }

    bf = wui_tk_imm_i_active_builder(ctx);
    float right_local_x = wui_tk_max_f(bf->padding.x, bf->bounds.width - bf->padding.x - total);
    wui_tk_imm_set_cursor_local_x(ctx, right_local_x);

    int32_t clicked = -1;
    for (size_t i = 0u; i < count; i++) {
        if (i > 0u) {
            wui_tk_imm_same_line(ctx, 0.0f, -1.0f);
        }
        wui_tk_imm_begin_disabled(ctx, buttons[i].enabled == 0u);
        bool hit = buttons[i].primary != 0u
            ? wui_tk_imm_primary_button(ctx, buttons[i].label, wui_tk_vec2f_make(width, 0.0f))
            : wui_tk_imm_button(ctx, buttons[i].label, wui_tk_vec2f_make(width, 0.0f));
        if (!wui_tk_str_is_empty(buttons[i].script_target)) {
            wui_tk_script_targets_mark(ctx, buttons[i].script_target);
        }
        if (hit && clicked < 0) {
            clicked = (int32_t)i;
        }
        wui_tk_imm_end_disabled(ctx);
    }
    return clicked;
}

bool wui_tk_imm_centered_button(wui_tk_imm_ctx *ctx, wui_tk_str label, bool primary, float min_width) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf) {
        return false;
    }
    float width = wui_tk_max_f(wui_tk_imm_i_px(ctx->impl, min_width), wui_tk_imm_measure_button_width(ctx, label, primary));
    float offset = wui_tk_max_f(0.0f, (wui_tk_imm_content_region_avail(ctx).x - width) * 0.5f);
    wui_tk_imm_set_cursor_local_x(ctx, wui_tk_imm_cursor_local_pos(ctx).x + offset);
    return primary
        ? wui_tk_imm_primary_button(ctx, label, wui_tk_vec2f_make(width, 0.0f))
        : wui_tk_imm_button(ctx, label, wui_tk_vec2f_make(width, 0.0f));
}

static void imm_w_centered_wrapped_text(
    wui_tk_imm_ctx *ctx,
    wui_tk_str text,
    wui_tk_color color,
    float width) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || wui_tk_str_is_empty(text)) {
        return;
    }
    wui_tk_vec2f measured = wui_tk_imm_measure_text(ctx, text, width);
    wui_tk_vec2f pos = bf->cursor;
    float start_x = pos.x + wui_tk_max_f(0.0f, (width - measured.x) * 0.5f);
    (void)wui_tk_imm_add_text(ctx, wui_tk_vec2f_make(start_x, pos.y), text, color, width);
    bf = wui_tk_imm_i_active_builder(ctx);
    wui_tk_imm_i_submit_item_raw(
        ctx->impl, bf, wui_tk_rect2f_make(pos.x, pos.y, width, measured.y),
        0u, WUI_TK_CURSOR_ARROW, true);
}

void wui_tk_imm_centered_status(
    wui_tk_imm_ctx *ctx,
    wui_tk_str icon_utf8,
    wui_tk_color color,
    wui_tk_str title,
    wui_tk_str subtitle) {
    imm_builder_frame *bf = wui_tk_imm_i_active_builder(ctx);
    if (!bf || !bf->slice) {
        return;
    }
    struct wui_tk_imm_impl *im = ctx->impl;
    float width = wui_tk_max_f(1.0f, wui_tk_imm_content_region_avail(ctx).x);
    if (!wui_tk_str_is_empty(icon_utf8)) {
        float radius = wui_tk_imm_i_px(im, 30.0f);
        wui_tk_vec2f pos = bf->cursor;
        wui_tk_vec2f center = wui_tk_vec2f_make(pos.x + width * 0.5f, pos.y + radius);
        wui_tk_imm_dummy(ctx, wui_tk_vec2f_make(width, radius * 2.0f));
        (void)wui_tk_imm_add_solid_rect(
            ctx,
            wui_tk_rect2f_make(center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f),
            wui_tk_color_with_alpha(color, 0.16f), radius,
            wui_tk_rgba(0u, 0u, 0u, 0u), 0.0f, WUI_TK_CORNER_ALL);
        wui_tk_imm_draw_icon_at(ctx, icon_utf8, center, 26.0f, color);
    } else {
        float radius = wui_tk_imm_i_px(im, 22.0f);
        wui_tk_imm_set_cursor_local_x(
            ctx, wui_tk_imm_cursor_local_pos(ctx).x + wui_tk_max_f(0.0f, (width - radius * 2.0f) * 0.5f));
        wui_tk_imm_spinner(ctx, radius, color);
    }

    wui_tk_imm_push_font(ctx, WUI_TK_FONT_BOLD, im->metrics.title_size);
    imm_w_centered_wrapped_text(ctx, title, im->palette.text_primary, width);
    wui_tk_imm_pop_font(ctx);
    if (!wui_tk_str_is_empty(subtitle)) {
        imm_w_centered_wrapped_text(ctx, subtitle, im->palette.text_secondary, width);
    }
}
