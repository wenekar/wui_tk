/* Retained single-line text input widget implementation. */

#include "ui_internal.h"

#include "wui_tk/accessibility.h"
#include "wui_tk/unicode.h"
#include "wui_tk/widgets.h"

#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum {
    INPUT_CLEAN,
    INPUT_DIRTY,
    INPUT_SUBMITTING,
    INPUT_COMMIT_DEFERRED
};

static wui_tk_input *input_of(const wui_tk_widget *widget) {
    return WUI_TK_CONTAINER_OF((wui_tk_widget *)widget, wui_tk_input, widget);
}

static const wui_tk_css_scale_ctx *input_scale(const wui_tk_input *in) {
    return &in->widget.style_scale;
}

static wui_tk_rect2i content_rect(const wui_tk_input *in) {
    wui_tk_rect2i fill = wui_tk_rect2i_apply_insets(
        wui_tk_rect2i_make(0, 0, in->widget.bounds.width, in->widget.bounds.height),
        wui_tk_widget_border_insets(&in->widget));
    return wui_tk_rect2i_apply_insets(
        fill, wui_tk_css_ctx_insets(input_scale(in), in->widget.style.padding, 0));
}

int32_t wui_tk_input_text_inset(const wui_tk_input *in) {
    return in ? wui_tk_sat_i32(
                    (int64_t)wui_tk_widget_border_insets(&in->widget).left +
                    wui_tk_css_ctx_inset(input_scale(in), in->widget.style.padding.edges[3], 0))
              : 0;
}

static wui_tk_ui_font input_font(const wui_tk_input *in) {
    wui_tk_ui_font font;
    wui_tk_widget_font(&in->widget, NULL, 0u, &font);
    return font;
}

static int32_t caret_x(const wui_tk_input *in, const wui_tk_ui_font *font, size_t pos) {
    return wui_tk_ui_text_caret_x(
        font, wui_tk_str_from(wui_tk_input_text(in), in->state.len), pos);
}

static int32_t caret_width(const wui_tk_input *in) {
    int32_t width = wui_tk_ctx_px(&in->widget.style_scale, 2);
    return width > 0 ? width : 1;
}

static void sel_range(const wui_tk_input *in, size_t *lo, size_t *hi) {
    if (wui_tk_text_select_range(&in->state.select, lo, hi)) {
        return;
    }
    *lo = *hi = in->state.select.caret;
}

struct wui_tk_input_history {
    struct wui_tk_input_history *next;
    size_t len;
    size_t caret;
    size_t anchor;
};

static void history_free(struct wui_tk_input_history **stack) {
    while (*stack) {
        struct wui_tk_input_history *entry = *stack;
        *stack = entry->next;
        free(entry);
    }
}

static struct wui_tk_input_history *history_snapshot(const wui_tk_input *in) {
    struct wui_tk_input_history *entry = (struct wui_tk_input_history *)malloc(
        sizeof(*entry) + in->state.len + 1u);
    if (!entry) {
        return NULL;
    }
    *entry = (struct wui_tk_input_history){
        .len = in->state.len,
        .caret = in->state.select.caret,
        .anchor = in->state.select.anchor
    };
    memcpy(entry + 1, wui_tk_input_text(in), in->state.len + 1u);
    return entry;
}

static void history_drop(wui_tk_input *in) {
    history_free(&in->state.undo);
    history_free(&in->state.redo);
    in->state.undo_count = 0;
    in->state.edit_group = 0;
}

static void history_record(wui_tk_input *in, int32_t group) {
    if (!group || in->state.edit_group != group ||
        in->state.select.caret != in->state.edit_caret ||
        in->state.select.caret != in->state.select.anchor) {
        struct wui_tk_input_history *entry = history_snapshot(in);
        if (!entry) {
            history_drop(in);
            return;
        }
        entry->next = in->state.undo;
        in->state.undo = entry;
        in->state.undo_count++;
        if (in->state.undo_count > 128) {
            struct wui_tk_input_history *last = in->state.undo;
            for (int32_t i = 1; i < 128; i++) {
                last = last->next;
            }
            history_free(&last->next);
            in->state.undo_count = 128;
        }
    }
    history_free(&in->state.redo);
    in->state.edit_group = group;
}

static void update_scroll(wui_tk_input *in) {
    if (in->widget.bounds.width == 0) {
        return;
    }
    wui_tk_ui_font font = input_font(in);
    /* The view keeps room for the caret after the last character: a caret width with
     * proportional text, and a whole cell with cell metrics, whose scroll offsets stay
     * multiples of the cell width. */
    int32_t width = content_rect(in).width;
    int32_t room = caret_width(in);
    int32_t view = width;
    if (!font.session) {
        room = font.grid.advance > 0 ? font.grid.advance : 1;
        int32_t cap = width / room;
        view = (cap < 1 ? 1 : cap) * room;
    }
    int64_t max_scroll = (int64_t)caret_x(in, &font, in->state.len) - view + room;
    if (max_scroll < 0) {
        max_scroll = 0;
    }
    int64_t scroll = in->state.scroll_x;
    if (scroll > max_scroll) {
        scroll = max_scroll;
    }
    int64_t caret = caret_x(in, &font, in->state.select.caret);
    if (caret - scroll > (int64_t)view - room) {
        scroll = caret - view + room;
    }
    if (caret < scroll) {
        scroll = caret;
    }
    in->state.scroll_x = wui_tk_sat_i32(scroll < 0 ? 0 : scroll);
}

static void clear_preedit(wui_tk_input *in) {
    free(in->state.preedit);
    in->state.preedit = NULL;
    in->state.preedit_len = 0u;
    in->state.preedit_begin = -1;
    in->state.preedit_end = -1;
}

static void sync_text_input(wui_tk_input *in, bool bump_revision) {
    wui_tk_surface *surface = wui_tk_widget_surface(&in->widget);
    if (!surface || !wui_tk_widget_has_focus(&in->widget)) {
        return;
    }
    if (bump_revision || in->state.ime_revision == 0u) {
        if (++in->state.ime_revision == 0u) {
            in->state.ime_revision = 1u;
        }
    }
    wui_tk_rect2i content = content_rect(in);
    wui_tk_ui_font font = input_font(in);
    int32_t ch = font.line_h;
    int32_t text_y = wui_tk_ui_text_center_y(&font, content.y, content.height, false);
    int32_t local_x = wui_tk_sat_i32(
        (int64_t)content.x + caret_x(in, &font, in->state.select.caret) - in->state.scroll_x);
    int64_t max_local = (int64_t)content.x + content.width;
    if (local_x < content.x) {
        local_x = content.x;
    } else if ((int64_t)local_x > max_local) {
        local_x = wui_tk_sat_i32(max_local);
    }
    int32_t caret_w = caret_width(in);
    float scale = input_scale(in)->dpi_scale > 0.0f ? input_scale(in)->dpi_scale : 1.0f;
    size_t lo = 0u, hi = 0u;
    sel_range(in, &lo, &hi);
    wui_tk_text_input ti = {
        .purpose = WUI_TK_TEXT_NORMAL,
        .text = wui_tk_input_text(in),
        .length = in->state.len,
        .selection_begin = lo,
        .selection_end = hi,
        .revision = in->state.ime_revision,
        .caret_x = (float)(((double)in->widget.bounds.x + (double)local_x) / (double)scale),
        .caret_y = (float)(((double)in->widget.bounds.y + (double)text_y) / (double)scale),
        .caret_width = (float)caret_w / scale,
        .caret_height = (float)(ch > 0 ? ch : 1) / scale,
    };
    wui_tk_surface_set_text_input(surface, &ti);
}

static void caret_moved(wui_tk_input *in) {
    in->state.blink_on = true;
    in->state.blink_at = 0u;
    update_scroll(in);
    sync_text_input(in, true);
    wui_tk_widget_invalidate_flags(&in->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
}

static bool input_dispatch_action(wui_tk_widget *source, const wui_tk_action *action) {
    wui_tk_input *in = input_of(source);
    if (action->kind == WUI_TK_ACTION_CHANGE && in->state.on_change) {
        in->state.on_change(in, in->state.change_userdata);
        return true;
    }
    if (action->kind == WUI_TK_ACTION_ACTIVATE && in->state.on_submit) {
        in->state.on_submit(in, in->state.submit_userdata);
        return true;
    }
    return false;
}

static void changed(wui_tk_input *in, uint32_t modifiers) {
    in->state.edit_caret = in->state.select.caret;
    in->state.commit_state = INPUT_DIRTY;
    caret_moved(in);
    wui_tk_action act = {0};
    act.kind = WUI_TK_ACTION_CHANGE;
    act.id = in->state.action_id;
    act.index = -1;
    act.modifiers = modifiers;
    wui_tk_widget_notify_with_fallback(&in->widget, act, input_dispatch_action);
}

static void delete_range(wui_tk_input *in, size_t lo, size_t hi, uint32_t modifiers) {
    if (hi > in->state.len) {
        hi = in->state.len;
    }
    if (lo >= hi) {
        return;
    }
    history_record(in, 0);
    memmove(in->state.buf + lo, in->state.buf + hi, in->state.len - hi + 1u);
    in->state.len -= hi - lo;
    in->state.select.caret = in->state.select.anchor = lo;
    changed(in, modifiers);
}

static bool normalized_text_eq(
    const char *text,
    size_t len,
    bool value,
    const char *cur,
    size_t cur_len) {
    size_t offset = 0u;
    size_t used = 0u;
    while (offset < len && text[offset]) {
        uint32_t cp = 0u;
        int n = wui_tk_utf8_decode_one(
            wui_tk_str_from(text + offset, len - offset), &cp);
        if (n <= 0) {
            offset++;
            continue;
        }
        if (!value || (cp >= 0x20u && cp != 0x7fu)) {
            if ((size_t)n > cur_len - used ||
                memcmp(cur + used, text + offset, (size_t)n) != 0) {
                return false;
            }
            used += (size_t)n;
        }
        offset += (size_t)n;
    }
    return used == cur_len;
}

static wui_tk_status copy_text(
    const char *text,
    size_t len,
    bool value,
    char **out,
    size_t *out_len) {
    if (len > (size_t)INT_MAX) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (len == 0u) {
        *out = NULL;
        if (out_len) {
            *out_len = 0u;
        }
        return WUI_TK_OK;
    }
    char *copy = (char *)malloc(len + 1u);
    if (!copy) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    size_t offset = 0u;
    size_t used = 0u;
    while (offset < len && text[offset]) {
        uint32_t cp = 0u;
        int n = wui_tk_utf8_decode_one(
            wui_tk_str_from(text + offset, len - offset), &cp);
        if (n <= 0) {
            offset++;
            continue;
        }
        if (!value || (cp >= 0x20u && cp != 0x7fu)) {
            memcpy(copy + used, text + offset, (size_t)n);
            used += (size_t)n;
        }
        offset += (size_t)n;
    }
    copy[used] = '\0';
    *out = copy;
    if (out_len) {
        *out_len = used;
    }
    return WUI_TK_OK;
}

static bool reserve_text(wui_tk_input *in, size_t len) {
    if (len > (size_t)INT_MAX) {
        return false;
    }
    size_t need = len + 1u;
    if (need <= in->state.capacity) {
        return true;
    }
    size_t capacity = in->state.capacity ? in->state.capacity : 32u;
    while (capacity < need) {
        size_t next = capacity * 2u;
        if (next > (size_t)INT_MAX + 1u || next < capacity) {
            capacity = need;
            break;
        }
        capacity = next;
    }
    bool empty = (in->state.buf == NULL);
    char *buf = (char *)realloc(in->state.buf, capacity);
    if (!buf) {
        return false;
    }
    if (empty) {
        buf[0] = '\0';
    }
    in->state.buf = buf;
    in->state.capacity = capacity;
    return true;
}

static void caret_move_to(wui_tk_input *in, size_t pos, bool extend) {
    in->state.edit_group = 0;
    if (pos > in->state.len) {
        pos = in->state.len;
    }
    wui_tk_text_select_to(&in->state.select, pos, extend);
    caret_moved(in);
}

static void caret_move(
    wui_tk_input *in,
    wui_tk_edit_unit unit,
    bool backward,
    bool extend) {
    in->state.edit_group = 0;
    wui_tk_text_select_move(
        &in->state.select, wui_tk_input_text(in),
        in->state.len, unit, backward, extend);
    caret_moved(in);
}


wui_tk_input *wui_tk_input_new(wui_tk_widget *parent, const char *text) {
    wui_tk_input *control = malloc(sizeof(*control));
    if (!control) {
        return NULL;
    }
    wui_tk_input_init(control);
    bool initialized = wui_tk_input_set_text(control, text) == WUI_TK_OK;
    return wui_tk_widget_finish_new(&control->widget, parent, initialized) ? control : NULL;
}

void wui_tk_input_on_change(wui_tk_input *in, wui_tk_input_change_fn fn, void *userdata) {
    if (!in || in->widget.impl.destroyed) {
        return;
    }
    in->state.on_change = fn;
    in->state.change_userdata = userdata;
}

void wui_tk_input_on_submit(wui_tk_input *in, wui_tk_input_submit_fn fn, void *userdata) {
    if (!in || in->widget.impl.destroyed) {
        return;
    }
    in->state.on_submit = fn;
    in->state.submit_userdata = userdata;
}

const char *wui_tk_input_text(const wui_tk_input *in) {
    return (in && in->state.buf) ? in->state.buf : "";
}

size_t wui_tk_input_caret(const wui_tk_input *in) {
    return in ? in->state.select.caret : 0u;
}

bool wui_tk_input_selection(const wui_tk_input *in, size_t *start, size_t *end) {
    return wui_tk_text_select_range(in ? &in->state.select : NULL, start, end);
}

typedef struct input_parts_ids_s {
    uint32_t epoch;
    wui_tk_part_id text;
    wui_tk_part_id empty;
    wui_tk_part_id selection;
    wui_tk_part_id caret;
} input_parts_ids_s;

static input_parts_ids_s input_parts_cache;

static const input_parts_ids_s *input_parts(void) {
    uint32_t epoch = wui_tk_part_epoch();
    if (input_parts_cache.epoch != epoch) {
        input_parts_cache.epoch = epoch;
        input_parts_cache.text = wui_tk_part_intern("text-input-text");
        input_parts_cache.empty = wui_tk_part_intern("text-input-text empty");
        input_parts_cache.selection = wui_tk_part_intern("text-input-selection");
        input_parts_cache.caret = wui_tk_part_intern("text-input-caret");
    }
    return &input_parts_cache;
}

static void input_ensure_init(wui_tk_input *in);

wui_tk_status wui_tk_input_set_text(wui_tk_input *in, const char *utf8) {
    if (!in || in->widget.impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    bool initialized = (in->widget.ops != NULL);
    input_ensure_init(in);
    if (!utf8) {
        utf8 = "";
    }
    size_t raw_len = strlen(utf8);
    if (raw_len > (size_t)INT_MAX) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (initialized &&
        normalized_text_eq(utf8, raw_len, true, wui_tk_input_text(in), in->state.len)) {
        return WUI_TK_OK;
    }
    char *copy = NULL;
    size_t len = 0u;
    wui_tk_status status = copy_text(utf8, raw_len, true, &copy, &len);
    if (status != WUI_TK_OK) {
        return status;
    }
    history_drop(in);
    clear_preedit(in);
    in->state.commit_state = INPUT_CLEAN;
    free(in->state.buf);
    in->state.buf = copy;
    in->state.len = len;
    in->state.capacity = copy ? len + 1u : 0u;
    in->state.select.caret = in->state.select.anchor = in->state.len;
    in->state.edit_caret = in->state.select.caret;
    caret_moved(in);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_input_set_placeholder(wui_tk_input *in, const char *utf8) {
    if (!in || in->widget.impl.destroyed) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    input_ensure_init(in);
    if (!utf8) {
        utf8 = "";
    }
    size_t raw_len = strlen(utf8);
    if (raw_len > (size_t)INT_MAX) {
        return WUI_TK_ERR_OVERFLOW;
    }
    const char *cur = in->state.placeholder ? in->state.placeholder : "";
    if (normalized_text_eq(utf8, raw_len, false, cur, strlen(cur))) {
        return WUI_TK_OK;
    }
    char *copy = NULL;
    wui_tk_status status = copy_text(utf8, raw_len, false, &copy, NULL);
    if (status != WUI_TK_OK) {
        return status;
    }
    free(in->state.placeholder);
    in->state.placeholder = copy;
    wui_tk_widget_invalidate_flags(&in->widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    return WUI_TK_OK;
}

void wui_tk_input_set_action_id(wui_tk_input *in, int32_t id) {
    if (!in) {
        return;
    }
    input_ensure_init(in);
    in->state.action_id = id;
}

void wui_tk_input_select_all(wui_tk_input *in) {
    if (!in) {
        return;
    }
    input_ensure_init(in);
    wui_tk_text_select_all(&in->state.select, in->state.len);
    caret_moved(in);
}

void wui_tk_input_clear(wui_tk_input *in) {
    if (!in) {
        return;
    }
    input_ensure_init(in);
    history_record(in, 0);
    in->state.len = 0u;
    if (in->state.buf) {
        in->state.buf[0] = '\0';
    }
    in->state.select.caret = in->state.select.anchor = 0u;
    in->state.scroll_x = 0;
    changed(in, 0u);
}

static bool input_insert_text(
    wui_tk_input *in,
    const char *utf8,
    size_t len,
    int32_t group,
    uint32_t modifiers) {
    if (!in || !utf8) {
        return false;
    }
    input_ensure_init(in);
    char *clean = NULL;
    size_t n = 0u;
    if (copy_text(utf8, len, true, &clean, &n) != WUI_TK_OK) {
        return false;
    }
    size_t lo = 0u, hi = 0u;
    sel_range(in, &lo, &hi);
    size_t result_len = in->state.len - (hi - lo) + n;
    if ((n == 0u && lo == hi) || !reserve_text(in, result_len)) {
        free(clean);
        return false;
    }
    history_record(in, group);
    memmove(in->state.buf + lo + n, in->state.buf + hi, in->state.len - hi + 1u);
    if (n > 0u) {
        memcpy(in->state.buf + lo, clean, n);
    }
    free(clean);
    in->state.len = result_len;
    in->state.select.caret = in->state.select.anchor = lo + n;
    changed(in, modifiers);
    return true;
}

bool wui_tk_input_insert_text(wui_tk_input *in, const char *utf8) {
    return utf8 && input_insert_text(in, utf8, strlen(utf8), 0, 0u);
}

static char *dup_slice(const wui_tk_input *in, size_t lo, size_t hi) {
    size_t len = hi - lo;
    char *text = (char *)malloc(len + 1u);
    if (!text) {
        return NULL;
    }
    if (len > 0u) {
        memcpy(text, wui_tk_input_text(in) + lo, len);
    }
    text[len] = '\0';
    return text;
}

static size_t move_pos(
    const char *text,
    size_t len,
    size_t pos,
    wui_tk_edit_unit unit,
    bool backward) {
    if (!text || len == 0u) {
        return 0u;
    }
    if (pos > len) {
        pos = len;
    }
    if (unit == WUI_TK_EDIT_LINE) {
        return backward ? 0u : len;
    }
    wui_tk_str s = wui_tk_str_from(text, len);
    if (unit == WUI_TK_EDIT_CHARACTER) {
        return backward ? wui_tk_utf8_prev_grapheme(s, pos)
                        : wui_tk_utf8_next_grapheme(s, pos);
    }
    if (backward) {
        return wui_tk_utf8_prev_word(s, pos);
    }
    return unit == WUI_TK_EDIT_WORD_END
        ? wui_tk_utf8_next_word_end(s, pos)
        : wui_tk_utf8_next_word(s, pos);
}

static size_t edit_move(
    const wui_tk_input *in,
    wui_tk_edit_unit unit,
    bool backward) {
    return move_pos(wui_tk_input_text(in), in->state.len, in->state.select.caret, unit, backward);
}

static void edit_range(
    const wui_tk_input *in,
    wui_tk_edit_unit unit,
    bool backward,
    bool to_edge,
    size_t *lo,
    size_t *hi) {
    sel_range(in, lo, hi);
    if (*lo != *hi) {
        return;
    }
    if (backward) {
        *lo = to_edge ? 0u : edit_move(in, unit, true);
    } else {
        *hi = to_edge ? in->state.len : edit_move(in, unit, false);
    }
}

bool wui_tk_input_can_command(const wui_tk_input *in, wui_tk_edit_command command) {
    if (!in) {
        return false;
    }
    struct wui_tk_surface *surface = wui_tk_widget_surface(&in->widget);
    switch (command) {
    case WUI_TK_EDIT_UNDO: return in->state.undo != NULL;
    case WUI_TK_EDIT_REDO: return in->state.redo != NULL;
    case WUI_TK_EDIT_COPY:
    case WUI_TK_EDIT_CUT:
        return in->state.select.caret != in->state.select.anchor &&
               wui_tk_surface_can_copy(surface);
    case WUI_TK_EDIT_PASTE: return wui_tk_surface_can_paste(surface);
    case WUI_TK_EDIT_SELECT_ALL: return in->state.len > 0u;
    case WUI_TK_EDIT_YANK:
    case WUI_TK_EDIT_DELETE_BACK:
    case WUI_TK_EDIT_DELETE_FORWARD:
    case WUI_TK_EDIT_KILL_START:
    case WUI_TK_EDIT_KILL_END:
    case WUI_TK_EDIT_KILL_WORD:
    case WUI_TK_EDIT_TRANSPOSE:
        return true;
    default: return false;
    }
}

static bool history_restore(wui_tk_input *in, bool redo, uint32_t modifiers) {
    struct wui_tk_input_history **from = redo ? &in->state.redo : &in->state.undo;
    struct wui_tk_input_history **to = redo ? &in->state.undo : &in->state.redo;
    if (!*from) {
        return true;
    }
    struct wui_tk_input_history *current = history_snapshot(in);
    if (!current) {
        return false;
    }
    if (!reserve_text(in, (*from)->len)) {
        free(current);
        return false;
    }
    current->next = *to;
    *to = current;
    struct wui_tk_input_history *entry = *from;
    *from = entry->next;
    in->state.len = entry->len;
    in->state.select.caret = entry->caret;
    in->state.select.anchor = entry->anchor;
    memcpy(in->state.buf, entry + 1, entry->len + 1u);
    free(entry);
    in->state.undo_count += redo ? 1 : -1;
    in->state.edit_group = 0;
    changed(in, modifiers);
    return true;
}

enum input_cmd_flag {
    CMD_BACKWARD = 1u << 0,
    CMD_EDGE     = 1u << 1,
    CMD_KILL     = 1u << 2,
    CMD_CUT      = 1u << 3,
    CMD_REDO     = 1u << 4
};

typedef struct input_cmd {
    bool (*run)(wui_tk_input *in, const struct input_cmd *cmd, uint32_t modifiers);
    wui_tk_edit_command command;
    wui_tk_edit_unit unit;
    uint8_t flags;
} input_cmd;

static bool cmd_history(wui_tk_input *in, const input_cmd *cmd, uint32_t modifiers) {
    return history_restore(in, (cmd->flags & CMD_REDO) != 0u, modifiers);
}

static bool cmd_select_all(wui_tk_input *in, const input_cmd *cmd, uint32_t modifiers) {
    (void)cmd;
    (void)modifiers;
    wui_tk_input_select_all(in);
    return true;
}

static bool cmd_clipboard(wui_tk_input *in, const input_cmd *cmd, uint32_t modifiers) {
    size_t lo = 0u, hi = 0u;
    sel_range(in, &lo, &hi);
    if (lo == hi) {
        return true;
    }
    char *text = dup_slice(in, lo, hi);
    if (!text) {
        return true;
    }
    bool copied = wui_tk_surface_copy_text(wui_tk_widget_surface(&in->widget), text);
    free(text);
    if (copied && (cmd->flags & CMD_CUT) != 0u) {
        delete_range(in, lo, hi, modifiers);
    }
    return true;
}

static bool cmd_paste(wui_tk_input *in, const input_cmd *cmd, uint32_t modifiers) {
    (void)cmd;
    (void)modifiers;
    wui_tk_surface_paste_text(wui_tk_widget_surface(&in->widget));
    return true;
}

static bool cmd_yank(wui_tk_input *in, const input_cmd *cmd, uint32_t modifiers) {
    (void)cmd;
    if (in->state.kill) {
        input_insert_text(in, in->state.kill, strlen(in->state.kill), 0, modifiers);
    }
    return true;
}

static bool cmd_delete(wui_tk_input *in, const input_cmd *cmd, uint32_t modifiers) {
    size_t lo = 0u, hi = 0u;
    edit_range(
        in, cmd->unit,
        (cmd->flags & CMD_BACKWARD) != 0u,
        (cmd->flags & CMD_EDGE) != 0u,
        &lo, &hi);
    if ((cmd->flags & CMD_KILL) != 0u) {
        char *kill = dup_slice(in, lo, hi);
        if (!kill) {
            return true;
        }
        free(in->state.kill);
        in->state.kill = kill;
    }
    delete_range(in, lo, hi, modifiers);
    return true;
}

static bool cmd_transpose(wui_tk_input *in, const input_cmd *cmd, uint32_t modifiers) {
    (void)cmd;
    size_t lo = 0u, hi = 0u;
    sel_range(in, &lo, &hi);
    if (lo != hi || in->state.len == 0u || in->state.select.caret == 0u) {
        return true;
    }
    size_t end = (in->state.select.caret == in->state.len)
        ? in->state.len
        : edit_move(in, WUI_TK_EDIT_CHARACTER, false);
    size_t middle = move_pos(in->state.buf, in->state.len, end, WUI_TK_EDIT_CHARACTER, true);
    size_t start = move_pos(in->state.buf, in->state.len, middle, WUI_TK_EDIT_CHARACTER, true);
    if (start == middle) {
        return true;
    }
    size_t first = middle - start;
    size_t second = end - middle;
    char *text = (char *)malloc(first);
    if (!text) {
        return true;
    }
    history_record(in, 0);
    memcpy(text, in->state.buf + start, first);
    memmove(in->state.buf + start, in->state.buf + middle, second);
    memcpy(in->state.buf + start + second, text, first);
    free(text);
    in->state.select.caret = in->state.select.anchor = end;
    changed(in, modifiers);
    return true;
}

static const input_cmd INPUT_CMDS[] = {
    { .command = WUI_TK_EDIT_UNDO,           .run = cmd_history },
    { .command = WUI_TK_EDIT_REDO,           .run = cmd_history,    .flags = CMD_REDO },
    { .command = WUI_TK_EDIT_SELECT_ALL,     .run = cmd_select_all },
    { .command = WUI_TK_EDIT_COPY,           .run = cmd_clipboard },
    { .command = WUI_TK_EDIT_CUT,            .run = cmd_clipboard,  .flags = CMD_CUT },
    { .command = WUI_TK_EDIT_PASTE,          .run = cmd_paste },
    { .command = WUI_TK_EDIT_YANK,           .run = cmd_yank },
    { .command = WUI_TK_EDIT_DELETE_BACK,    .run = cmd_delete,
      .unit = WUI_TK_EDIT_CHARACTER, .flags = CMD_BACKWARD },
    { .command = WUI_TK_EDIT_DELETE_FORWARD, .run = cmd_delete,
      .unit = WUI_TK_EDIT_CHARACTER },
    { .command = WUI_TK_EDIT_KILL_START,     .run = cmd_delete,
      .flags = CMD_BACKWARD | CMD_EDGE | CMD_KILL },
    { .command = WUI_TK_EDIT_KILL_END,       .run = cmd_delete,
      .flags = CMD_EDGE | CMD_KILL },
    { .command = WUI_TK_EDIT_KILL_WORD,      .run = cmd_delete,
      .unit = WUI_TK_EDIT_WORD_END, .flags = CMD_BACKWARD | CMD_KILL },
    { .command = WUI_TK_EDIT_TRANSPOSE,      .run = cmd_transpose }
};

static bool input_command_mods(
    wui_tk_input *in,
    wui_tk_edit_command command,
    uint32_t modifiers) {
    if (!in) {
        return false;
    }
    input_ensure_init(in);
    for (size_t i = 0u; i < sizeof(INPUT_CMDS) / sizeof(INPUT_CMDS[0]); i++) {
        if (INPUT_CMDS[i].command == command) {
            return INPUT_CMDS[i].run(in, &INPUT_CMDS[i], modifiers);
        }
    }
    return false;
}

bool wui_tk_input_command(wui_tk_input *in, wui_tk_edit_command command) {
    return input_command_mods(in, command, 0u);
}

static bool input_edit(
    wui_tk_input *in,
    wui_tk_edit_command command,
    bool extend,
    uint32_t modifiers) {
    switch (command) {
    case WUI_TK_EDIT_NONE:
        return false;
    case WUI_TK_EDIT_START:
        caret_move_to(in, 0u, extend);
        return true;
    case WUI_TK_EDIT_END:
        caret_move_to(in, in->state.len, extend);
        return true;
    case WUI_TK_EDIT_LEFT:
    case WUI_TK_EDIT_RIGHT:
        caret_move(in, WUI_TK_EDIT_CHARACTER, command == WUI_TK_EDIT_LEFT, extend);
        return true;
    default:
        return input_command_mods(in, command, modifiers);
    }
}

static bool handle_key(wui_tk_input *in, const wui_tk_key_event *ev) {
    bool shift = (ev->mods & WUI_TK_UI_MOD_SHIFT) != 0u;
    if (input_edit(in, (wui_tk_edit_command)ev->edit_command, shift, ev->mods)) {
        return true;
    }
    size_t lo = 0u, hi = 0u;
    switch (ev->key) {
    case WUI_TK_UI_KEY_LEFT:
    case WUI_TK_UI_KEY_RIGHT:
        caret_move(in, (wui_tk_edit_unit)ev->edit_unit, ev->key == WUI_TK_UI_KEY_LEFT, shift);
        return true;
    case WUI_TK_UI_KEY_HOME:
    case WUI_TK_UI_KEY_END:
        caret_move_to(in, ev->key == WUI_TK_UI_KEY_HOME ? 0u : in->state.len, shift);
        return true;
    case WUI_TK_UI_KEY_BACKSPACE:
    case WUI_TK_UI_KEY_DELETE:
        edit_range(in, (wui_tk_edit_unit)ev->edit_unit, ev->key == WUI_TK_UI_KEY_BACKSPACE, false, &lo, &hi);
        delete_range(in, lo, hi, ev->mods);
        return true;
    case WUI_TK_UI_KEY_CHAR: {
        if ((ev->mods & (WUI_TK_UI_MOD_CTRL | WUI_TK_UI_MOD_ALT | WUI_TK_UI_MOD_SUPER)) != 0u) {
            return false;
        }
        if (ev->text_deferred || ev->text < 0x20u || ev->text == 0x7fu) {
            return false;
        }
        char enc[WUI_TK_UTF8_MAX_BYTES + 1];
        int n = wui_tk_utf8_encode(ev->text, enc);
        if (n <= 0) {
            return false;
        }
        enc[n] = '\0';
        return input_insert_text(in, enc, (size_t)n, 1, ev->mods);
    }
    default:
        return false;
    }
}

static size_t offset_at_x(const wui_tk_input *in, int32_t x) {
    wui_tk_ui_font font = input_font(in);
    int64_t rel = (int64_t)x - wui_tk_input_text_inset(in) + in->state.scroll_x;
    return wui_tk_ui_text_offset_at(
        &font,
        wui_tk_str_from(wui_tk_input_text(in), in->state.len),
        wui_tk_sat_i32(rel));
}

static bool handle_pointer(
    wui_tk_input *in,
    const wui_tk_pointer_event *p,
    uint64_t time_ms) {
    wui_tk_widget *widget = &in->widget;
    int32_t x = wui_tk_widget_to_local(widget, p->pos).x;
    int32_t threshold = wui_tk_px(widget->style_scale.dpi_scale, WUI_TK_TEXT_SELECT_DRAG_PX);
    switch (p->kind) {
    case WUI_TK_POINTER_PRESS: {
        if (!wui_tk_rect2i_contains(widget->bounds, p->pos)) {
            return false;
        }
        if (p->button == 2u) {
            wui_tk_widget_focus(widget);
            if (widget->impl.destroyed) {
                return true;
            }
            wui_tk_action act = {0};
            act.kind = WUI_TK_ACTION_MENU;
            act.index = -1;
            act.pos = p->pos;
            act.modifiers = p->mods;
            wui_tk_widget_notify(widget, act);
            return true;
        }
        if (p->button != 0u) {
            return false;
        }
        wui_tk_widget_focus(widget);
        if (widget->impl.destroyed) {
            return true;
        }
        wui_tk_widget_capture_pointer(widget);
        in->state.edit_group = 0;
        wui_tk_text_select_click click = {
            .pos = p->pos,
            .time_ms = time_ms,
            .offset = offset_at_x(in, x),
            .interval_ms = wui_tk_surface_double_click_interval_ms(wui_tk_widget_surface(widget)),
            .threshold_px = threshold,
            .mods = p->mods,
            .clicks = p->clicks,
            .selects = true,
            .multiline = false
        };
        wui_tk_text_select_press(
            &in->state.select, wui_tk_input_text(in), in->state.len, &click);
        caret_moved(in);
        return true;
    }
    case WUI_TK_POINTER_MOTION:
        if (!wui_tk_text_select_drag(
                &in->state.select, wui_tk_input_text(in), in->state.len,
                offset_at_x(in, x), p->pos, threshold)) {
            return in->state.select.pressed;
        }
        caret_moved(in);
        return true;
    case WUI_TK_POINTER_RELEASE:
        if (!in->state.select.pressed) {
            return false;
        }
        wui_tk_text_select_release(&in->state.select);
        wui_tk_widget_release_pointer(widget);
        return true;
    default:
        return false;
    }
}

static bool input_can_commit(const wui_tk_widget *widget) {
    for (const wui_tk_widget *w = widget; w; w = w->parent) {
        if (w->impl.destroyed || w->impl.disabled || w->impl.hidden) {
            return false;
        }
    }
    return true;
}

static void input_commit(wui_tk_input *in) {
    wui_tk_widget_notify(&in->widget, (wui_tk_action){
        .kind = WUI_TK_ACTION_COMMIT,
        .id = in->state.action_id,
        .index = -1,
    });
}

static bool input_submit(wui_tk_input *in, const wui_tk_key_event *key) {
    if (key->action != WUI_TK_UI_KEY_PRESS || key->repeat || key->mods || in->state.preedit_len) {
        return false;
    }
    /* A handler can move focus before the submission result is known. A new edit or
     * replacement supersedes the pending commit, even if the handler returns false. */
    uint8_t previous = in->state.commit_state;
    if (previous == INPUT_DIRTY) {
        in->state.commit_state = INPUT_SUBMITTING;
    }
    bool handled = wui_tk_widget_notify_with_fallback(&in->widget, (wui_tk_action){
        .kind = WUI_TK_ACTION_ACTIVATE,
        .id = in->state.action_id,
        .index = -1,
        .modifiers = key->mods,
    }, input_dispatch_action);
    if (in->widget.impl.destroyed) {
        return handled;
    }
    if (in->state.commit_state == INPUT_SUBMITTING) {
        in->state.commit_state = handled ? INPUT_CLEAN : previous;
    } else if (in->state.commit_state == INPUT_COMMIT_DEFERRED && (handled || previous == INPUT_DIRTY)) {
        /* An unhandled nested Enter must wait for the outer submission result. */
        in->state.commit_state = INPUT_CLEAN;
        if (!handled && input_can_commit(&in->widget)) {
            input_commit(in);
        }
    }
    return handled;
}

static bool input_event(wui_tk_widget *widget, const wui_tk_ui_event *event) {
    wui_tk_input *in = input_of(widget);
    switch (event->kind) {
    case WUI_TK_EVENT_FOCUS_IN:
        in->state.edit_group = 0;
        if (in->state.commit_state != INPUT_COMMIT_DEFERRED) {
            in->state.commit_state = INPUT_CLEAN;
        }
        wui_tk_text_select_end(&in->state.select);
        wui_tk_widget_set_style_pseudo(widget, WUI_TK_CSS_PSEUDO_FOCUS);
        caret_moved(in);
        return true;
    case WUI_TK_EVENT_FOCUS_OUT: {
        uint8_t pending = in->state.commit_state;
        bool eligible = pending != INPUT_CLEAN && input_can_commit(widget);
        in->state.edit_group = 0;
        in->state.commit_state = eligible && pending != INPUT_DIRTY ? INPUT_COMMIT_DEFERRED : INPUT_CLEAN;
        wui_tk_text_select_end(&in->state.select);
        wui_tk_widget_set_style_pseudo(widget, 0u);
        clear_preedit(in);
        wui_tk_surface_set_text_input(wui_tk_widget_surface(widget), NULL);
        caret_moved(in);
        if (eligible && pending == INPUT_DIRTY) {
            input_commit(in);
        }
        return true;
    }
    case WUI_TK_EVENT_CAPTURE_LOST:
        wui_tk_text_select_end(&in->state.select);
        return true;
    case WUI_TK_EVENT_TEXT:
    case WUI_TK_EVENT_PASTE: {
        size_t len = event->data.text.len;
        if (!event->data.text.data || len == 0u) {
            return false;
        }
        clear_preedit(in);
        return input_insert_text(
            in, event->data.text.data, len,
            event->kind == WUI_TK_EVENT_TEXT ? 1 : 0, 0u);
    }
    case WUI_TK_EVENT_TEXT_EDIT: {
        const wui_tk_ime_text_event *ime = &event->data.ime;
        if (ime->revision == 0u || ime->revision != in->state.ime_revision ||
            ime->begin < 0 || ime->end < ime->begin || (size_t)ime->end > in->state.len) {
            return false;
        }
        clear_preedit(in);
        wui_tk_str cur = wui_tk_str_from(wui_tk_input_text(in), in->state.len);
        size_t begin = wui_tk_utf8_clamp_boundary(cur, (size_t)ime->begin);
        size_t end = wui_tk_utf8_clamp_boundary(cur, (size_t)ime->end);
        if (end < begin) {
            end = begin;
        }
        in->state.select.anchor = begin;
        in->state.select.caret = end;
        if (ime->len == 0u || !ime->data) {
            if (begin < end) {
                delete_range(in, begin, end, 0u);
            } else {
                caret_moved(in);
            }
            return true;
        }
        if (!input_insert_text(in, ime->data, ime->len, 1, 0u)) {
            caret_moved(in);
            return false;
        }
        return true;
    }
    case WUI_TK_EVENT_COMPOSITION: {
        const wui_tk_ime_text_event *ime = &event->data.ime;
        clear_preedit(in);
        if (ime->data && ime->len > 0u) {
            char *copy = NULL;
            size_t len = 0u;
            if (copy_text(ime->data, ime->len, true, &copy, &len) == WUI_TK_OK) {
                in->state.preedit = copy;
                in->state.preedit_len = len;
                in->state.preedit_begin = ime->begin;
                in->state.preedit_end = ime->end;
            }
        }
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
        return true;
    }
    case WUI_TK_EVENT_KEY:
        switch (event->data.key.key) {
        case WUI_TK_UI_KEY_ENTER:
            return input_submit(in, &event->data.key);
        case WUI_TK_UI_KEY_ESCAPE:
        case WUI_TK_UI_KEY_TAB:
        case WUI_TK_UI_KEY_UP:
        case WUI_TK_UI_KEY_DOWN:
        case WUI_TK_UI_KEY_PAGE_UP:
        case WUI_TK_UI_KEY_PAGE_DOWN:
            return false;
        default:
            return handle_key(in, &event->data.key);
        }
    case WUI_TK_EVENT_POINTER:
        return handle_pointer(in, &event->data.pointer, event->time_ms);
    case WUI_TK_EVENT_SHORTCUT:
        return input_edit(in, (wui_tk_edit_command)event->data.shortcut.edit, false, 0u);
    default:
        return false;
    }
}

static bool input_accessibility(
    const wui_tk_widget *widget,
    wui_tk_accessibility_node_spec *out) {
    const wui_tk_input *in = input_of(widget);
    size_t start = 0u, end = 0u;
    sel_range(in, &start, &end);
    out->role = WUI_TK_ACCESSIBILITY_ROLE_TEXT_FIELD;
    out->value = wui_tk_input_text(in);
    out->caret_offset = in->state.select.caret;
    out->selection_start = start;
    out->selection_end = end;
    out->states |= WUI_TK_ACCESSIBILITY_STATE_EDITABLE;
    out->actions |= WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE |
                    WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION;
    return true;
}

static void apply_accessible_selection(
    wui_tk_input *in,
    const wui_tk_accessibility_action_request *request) {
    wui_tk_text_select_apply(
        &in->state.select, wui_tk_input_text(in), in->state.len,
        request->selection_start, request->selection_end, request->caret_offset);
}

static bool input_accessibility_action(
    wui_tk_widget *widget,
    uint64_t node_id,
    const wui_tk_accessibility_action_request *request) {
    wui_tk_input *in = input_of(widget);
    if (node_id != wui_tk_widget_accessibility_id(widget)) {
        return false;
    }
    if (request->action == WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE) {
        if (!request->value || wui_tk_input_set_text(in, request->value) != WUI_TK_OK) {
            return false;
        }
        apply_accessible_selection(in, request);
        changed(in, 0u);
        return true;
    }
    if (request->action == WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION) {
        apply_accessible_selection(in, request);
        in->state.edit_group = 0;
        caret_moved(in);
        return true;
    }
    return false;
}

static uint64_t input_tick(wui_tk_widget *widget, uint64_t now_ms) {
    wui_tk_input *in = input_of(widget);
    if (!wui_tk_widget_has_focus(widget)) {
        return 0u;
    }
    if (in->state.blink_at == 0u) {
        in->state.blink_at = now_ms > UINT64_MAX - WUI_TK_INPUT_BLINK_MS
            ? UINT64_MAX : now_ms + WUI_TK_INPUT_BLINK_MS;
    } else if (now_ms >= in->state.blink_at) {
        in->state.blink_on = !in->state.blink_on;
        uint64_t cur = in->state.blink_at;
        uint64_t steps = (now_ms - cur) / WUI_TK_INPUT_BLINK_MS + 1u;
        in->state.blink_at = steps > (UINT64_MAX - cur) / WUI_TK_INPUT_BLINK_MS
            ? UINT64_MAX : cur + steps * WUI_TK_INPUT_BLINK_MS;
        wui_tk_widget_invalidate_flags(widget, WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
    return in->state.blink_at;
}

static wui_tk_vec2i input_measure(
    const wui_tk_widget *widget,
    wui_tk_constraints constraints) {
    const wui_tk_input *in = input_of(widget);
    wui_tk_insets2i pad = wui_tk_css_ctx_insets(input_scale(in), widget->style.padding, 0);
    wui_tk_vec2i border = wui_tk_insets2i_extent(wui_tk_widget_border_insets(&in->widget));
    wui_tk_ui_font font = input_font(in);
    wui_tk_vec2i size = wui_tk_vec2i_make(
        wui_tk_sat_i32((int64_t)8 * wui_tk_widget_cell_w(&in->widget) + pad.left + pad.right + border.x),
        wui_tk_sat_i32((int64_t)font.line_h + pad.top + pad.bottom + border.y));
    return wui_tk_constraints_clamp(constraints, size);
}

static void input_layout(wui_tk_widget *widget, wui_tk_rect2i bounds) {
    (void)bounds;
    wui_tk_input *in = input_of(widget);
    update_scroll(in);
    /* Refresh the caret rect without bumping ime_revision so an active IME
     * composition or press-and-hold popup stays synchronized. */
    sync_text_input(in, false);
}

static wui_tk_color part_color(
    const wui_tk_widget *widget,
    wui_tk_part_id part,
    bool bg,
    wui_tk_color fallback) {
    wui_tk_css_style s = wui_tk_widget_part(widget, part, 0u);
    wui_tk_color color = bg
        ? ((s.has_flags & WUI_TK_CSS_HAS_BG_COLOR) != 0u ? s.bg_color : fallback)
        : ((s.has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u ? s.text_color : fallback);
    return wui_tk_color_opacity(
        color,
        wui_tk_css_effective_opacity(&widget->style) * wui_tk_css_effective_opacity(&s));
}

static void input_paint(const wui_tk_widget *widget, wui_tk_paint_context *paint) {
    const wui_tk_input *in = input_of(widget);
    const wui_tk_css_style *rs = &widget->style;
    const wui_tk_css_scale_ctx *scale = input_scale(in);
    wui_tk_paint_box_style box = wui_tk_paint_box_style_of(rs, scale);
    wui_tk_rect2i fill = {0};
    if (!wui_tk_paint_box(paint, wui_tk_paint_bounds(paint), &box, &fill)) {
        return;
    }
    wui_tk_rect2i content = wui_tk_rect2i_apply_insets(
        fill, wui_tk_css_ctx_insets(scale, rs->padding, 0));
    /* The clip follows the content sideways, where the value scrolls, and the fill vertically,
     * so glyph ink that a face draws outside its line box shows inside the padding. */
    wui_tk_rect2i clip = { content.x, fill.y, content.width, fill.height };
    if (wui_tk_rect2i_is_empty(content) || !wui_tk_paint_push_clip(paint, clip)) {
        return;
    }
    wui_tk_ui_font font = input_font(in);
    int32_t ch = font.line_h;
    float text_y_off = 0.0f;
    int32_t text_y = wui_tk_ui_text_center_y_offset(
        &font, content.y, content.height, false, &text_y_off);
    int64_t scroll = in->state.scroll_x;
    size_t lo = 0u, hi = 0u;
    sel_range(in, &lo, &hi);
    if (lo != hi) {
        wui_tk_color color = part_color(widget, input_parts()->selection, true, (wui_tk_color){0});
        int32_t lo_x = caret_x(in, &font, lo);
        wui_tk_paint_rect(
            paint,
            wui_tk_rect2i_make(
                wui_tk_sat_i32((int64_t)content.x + lo_x - scroll),
                content.y,
                wui_tk_sat_i32((int64_t)caret_x(in, &font, hi) - lo_x),
                content.height),
            color);
    }

    const char *text = wui_tk_input_text(in);
    size_t len = in->state.len;
    wui_tk_color base_fg = (rs->has_flags & WUI_TK_CSS_HAS_TEXT_COLOR) != 0u
        ? rs->text_color : (wui_tk_color){0};
    wui_tk_color fg = {0};
    if (len == 0u && in->state.placeholder && in->state.placeholder[0]) {
        text = in->state.placeholder;
        len = strlen(text);
        fg = part_color(widget, input_parts()->empty, false, base_fg);
    } else {
        fg = part_color(widget, input_parts()->text, false, base_fg);
    }
    if (len > 0u) {
        wui_tk_str value = wui_tk_str_from(text, len);
        wui_tk_ui_text_draw_offset(
            &font, paint->scene,
            wui_tk_rect2i_make(
                wui_tk_sat_i32((int64_t)content.x - scroll),
                text_y,
                wui_tk_sat_i32(scroll + wui_tk_ui_text_width(&font, value)),
                ch),
            fg, value, text_y_off);
    }

    if (wui_tk_widget_has_focus(widget) && in->state.preedit_len > 0u) {
        wui_tk_str preedit = wui_tk_str_from(in->state.preedit, in->state.preedit_len);
        int32_t pre_x = wui_tk_sat_i32(
            (int64_t)content.x + caret_x(in, &font, in->state.select.caret) - scroll);
        int32_t pre_w = wui_tk_ui_text_width(&font, preedit);
        wui_tk_color sel_bg = part_color(widget, input_parts()->selection, true, (wui_tk_color){0});
        wui_tk_paint_rect(paint, wui_tk_rect2i_make(pre_x, text_y, pre_w, ch), sel_bg);
        wui_tk_ui_text_draw_offset(
            &font, paint->scene, wui_tk_rect2i_make(pre_x, text_y, pre_w, ch),
            fg, preedit, text_y_off);
        int32_t ul_h = wui_tk_ctx_px(scale, 1);
        if (ul_h <= 0) {
            ul_h = 1;
        }
        wui_tk_paint_rect(
            paint,
            wui_tk_rect2i_make(pre_x, wui_tk_sat_i32((int64_t)text_y + ch - ul_h), pre_w, ul_h),
            fg);
    } else if (in->state.blink_on && wui_tk_widget_has_focus(widget)) {
        wui_tk_color color = part_color(widget, input_parts()->caret, true, (wui_tk_color){0});
        wui_tk_paint_rect(
            paint,
            wui_tk_rect2i_make(
                wui_tk_sat_i32(
                    (int64_t)content.x + caret_x(in, &font, in->state.select.caret) - scroll),
                text_y,
                caret_width(in),
                ch),
            color);
    }
    wui_tk_paint_pop_clip(paint);
}

static void input_destroy(wui_tk_widget *widget) {
    wui_tk_input *in = input_of(widget);
    if (wui_tk_widget_has_focus(widget)) {
        wui_tk_surface_set_text_input(wui_tk_widget_surface(widget), NULL);
    }
    history_free(&in->state.undo);
    history_free(&in->state.redo);
    free(in->state.buf);
    free(in->state.placeholder);
    free(in->state.kill);
    clear_preedit(in);
    in->state.buf = NULL;
    in->state.placeholder = NULL;
    in->state.kill = NULL;
    in->state.len = 0u;
    in->state.capacity = 0u;
    wui_tk_text_select_clear(&in->state.select);
}

static const wui_tk_widget_ops INPUT_OPS = {
    .name = "input",
    .destroy = input_destroy,
    .measure_px = input_measure,
    .layout_px = input_layout,
    .event_px = input_event,
    .tick = input_tick,
    .paint_px = input_paint,
    .accessibility = input_accessibility,
    .accessibility_action = input_accessibility_action
};

static void input_ensure_init(wui_tk_input *in) {
    if (!in || in->widget.ops) {
        return;
    }
    in->state.blink_on = true;
    wui_tk_widget_init(&in->widget, &INPUT_OPS, NULL);
    wui_tk_widget_set_builtin_identity(&in->widget, "text-input", "input");
    wui_tk_widget_set_focusable(&in->widget, true);
}

void wui_tk_input_init(wui_tk_input *in) {
    if (!in) {
        return;
    }
    *in = (wui_tk_input){0};
    input_ensure_init(in);
}

wui_tk_widget *wui_tk_input_widget(wui_tk_input *in) {
    return in ? &in->widget : NULL;
}

wui_tk_input *wui_tk_input_of(wui_tk_widget *widget) {
    return (widget && widget->ops == &INPUT_OPS) ? input_of(widget) : NULL;
}
