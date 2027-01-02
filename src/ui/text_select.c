/* Shared caret, anchor, and multi-click selection model for text widgets. */

#include "wui_tk/view.h"
#include "wui_tk/unicode.h"

#include <stdlib.h>

static size_t clamp_offset(const char *text, size_t len, size_t offset) {
    return text ? wui_tk_utf8_clamp_boundary(wui_tk_str_from(text, len), offset) : 0u;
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

static void unit_range(
    const char *text,
    size_t len,
    size_t pos,
    wui_tk_edit_unit unit,
    size_t *start,
    size_t *end) {
    if (!text || len == 0u) {
        *start = 0u;
        *end = 0u;
        return;
    }
    wui_tk_str s = wui_tk_str_from(text, len);
    if (unit == WUI_TK_EDIT_CHARACTER) {
        wui_tk_utf8_grapheme_range(s, pos, start, end);
    } else if (unit == WUI_TK_EDIT_WORD || unit == WUI_TK_EDIT_WORD_END) {
        wui_tk_utf8_word_range(s, pos, start, end);
    } else {
        wui_tk_utf8_line_range(s, pos, start, end);
    }
}

static void select_unit(
    wui_tk_text_select *sel,
    const char *text,
    size_t len,
    size_t at,
    uint32_t clicks) {
    if (clicks < 2u) {
        return;
    }
    if (clicks >= 4u) {
        sel->gesture_start = 0u;
        sel->gesture_end = len;
        sel->anchor = 0u;
        sel->caret = len;
        return;
    }
    unit_range(text, len, at,
               clicks >= 3u ? WUI_TK_EDIT_LINE : WUI_TK_EDIT_WORD,
               &sel->gesture_start, &sel->gesture_end);
    sel->anchor = sel->gesture_start;
    sel->caret = sel->gesture_end;
}

void wui_tk_text_select_clear(wui_tk_text_select *sel) {
    if (!sel) {
        return;
    }
    *sel = (wui_tk_text_select){ 0 };
}

void wui_tk_text_select_end(wui_tk_text_select *sel) {
    if (!sel) {
        return;
    }
    sel->pressed = false;
    sel->dragged = false;
    sel->clicks = 0u;
}

void wui_tk_text_select_to(wui_tk_text_select *sel, size_t offset, bool extend) {
    if (!sel) {
        return;
    }
    sel->caret = offset;
    if (!extend) {
        sel->anchor = offset;
    }
}

void wui_tk_text_select_move(
    wui_tk_text_select *sel,
    const char *text,
    size_t len,
    wui_tk_edit_unit unit,
    bool backward,
    bool extend) {
    if (!sel) {
        return;
    }
    size_t lo = 0u;
    size_t hi = 0u;
    if (!extend && unit == WUI_TK_EDIT_CHARACTER &&
        wui_tk_text_select_range(sel, &lo, &hi)) {
        wui_tk_text_select_to(sel, backward ? lo : hi, false);
        return;
    }
    wui_tk_text_select_to(sel, move_pos(text, len, sel->caret, unit, backward), extend);
}

void wui_tk_text_select_all(wui_tk_text_select *sel, size_t len) {
    if (!sel) {
        return;
    }
    sel->anchor = 0u;
    sel->caret = len;
}

void wui_tk_text_select_apply(
    wui_tk_text_select *sel,
    const char *text,
    size_t len,
    size_t start,
    size_t end,
    size_t caret) {
    if (!sel) {
        return;
    }
    if (start == end) {
        sel->caret = clamp_offset(text, len, caret);
        sel->anchor = sel->caret;
        return;
    }
    sel->anchor = clamp_offset(text, len, start);
    sel->caret = clamp_offset(text, len, end);
}

void wui_tk_text_select_press(
    wui_tk_text_select *sel,
    const char *text,
    size_t len,
    const wui_tk_text_select_click *click) {
    if (!sel || !click) {
        return;
    }
    uint32_t max_clicks = click->multiline ? 4u : 3u;
    if (click->clicks > 0u) {
        sel->clicks = ((click->clicks - 1u) % max_clicks) + 1u;
    } else {
        wui_tk_vec2i delta = wui_tk_vec2i_sub(click->pos, sel->click_pos);
        bool repeated = sel->clicks != 0u && click->interval_ms != 0u &&
                        click->time_ms >= sel->click_at &&
                        click->time_ms - sel->click_at <= click->interval_ms &&
                        llabs((long long)delta.x) <= click->threshold_px &&
                        llabs((long long)delta.y) <= click->threshold_px;
        sel->clicks = repeated ? (sel->clicks % max_clicks) + 1u : 1u;
    }
    sel->click_at = click->time_ms;
    sel->click_pos = sel->press_pos = click->pos;
    sel->pressed = true;
    sel->dragged = false;
    sel->selects = click->selects;
    size_t at = click->offset <= len ? click->offset : len;
    if (click->selects && sel->clicks > 1u) {
        select_unit(sel, text, len, at, sel->clicks);
        return;
    }
    if (!click->selects) {
        sel->caret = sel->anchor = at;
        return;
    }
    wui_tk_text_select_to(sel, at, (click->mods & WUI_TK_UI_MOD_SHIFT) != 0u);
}

bool wui_tk_text_select_drag(
    wui_tk_text_select *sel,
    const char *text,
    size_t len,
    size_t offset,
    wui_tk_vec2i pos,
    int32_t threshold_px) {
    if (!sel || !sel->pressed) {
        return false;
    }
    wui_tk_vec2i delta = wui_tk_vec2i_sub(pos, sel->press_pos);
    if (llabs((long long)delta.x) > threshold_px ||
        llabs((long long)delta.y) > threshold_px) {
        sel->dragged = true;
    }
    if (!sel->dragged || !sel->selects) {
        return false;
    }
    sel->gesture_start = clamp_offset(text, len, sel->gesture_start);
    sel->gesture_end = clamp_offset(text, len, sel->gesture_end);
    size_t at = offset <= len ? offset : len;
    if (sel->clicks >= 4u) {
        sel->anchor = 0u;
        sel->caret = len;
    } else if (sel->clicks > 1u) {
        size_t lo = 0u;
        size_t hi = 0u;
        unit_range(text, len, at,
                   sel->clicks >= 3u ? WUI_TK_EDIT_LINE : WUI_TK_EDIT_WORD,
                   &lo, &hi);
        sel->anchor = lo < sel->gesture_start ? sel->gesture_end : sel->gesture_start;
        sel->caret = lo < sel->gesture_start ? lo
                   : hi > sel->gesture_end ? hi : sel->gesture_end;
    } else {
        sel->caret = at;
    }
    return true;
}

void wui_tk_text_select_release(wui_tk_text_select *sel) {
    if (!sel) {
        return;
    }
    sel->pressed = false;
}

bool wui_tk_text_select_range(
    const wui_tk_text_select *sel,
    size_t *start,
    size_t *end) {
    if (!sel || sel->anchor == sel->caret) {
        return false;
    }
    if (start) {
        *start = sel->anchor < sel->caret ? sel->anchor : sel->caret;
    }
    if (end) {
        *end = sel->anchor > sel->caret ? sel->anchor : sel->caret;
    }
    return true;
}
