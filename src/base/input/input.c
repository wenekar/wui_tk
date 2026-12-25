/* Input event queue, keyboard tracker, and shortcut routing for wui_tk. */

#include "wui_tk/input.h"

#include <stdlib.h>
#include <string.h>

static char *dup_cstr(const char *s) {
    size_t len = strlen(s);
    char *copy = malloc(len + 1u);
    if (copy) {
        memcpy(copy, s, len + 1u);
    }
    return copy;
}

void wui_tk_input_keyboard_reset(wui_tk_input_keyboard_state *s) {
    if (s) {
        *s = (wui_tk_input_keyboard_state){0};
    }
}

void wui_tk_input_keyboard_update(
    wui_tk_input_keyboard_state *s,
    const wui_tk_input_key_event *ev) {
    if (!s || !ev || ev->key <= WUI_TK_INPUT_KEY_NONE ||
        (unsigned)ev->key >= WUI_TK_INPUT_KEY_COUNT) {
        return;
    }
    if (ev->action == WUI_TK_INPUT_RELEASE) {
        s->down[ev->key >> 6] &= ~(1ull << (ev->key & 63));
    } else if (ev->action == WUI_TK_INPUT_PRESS || ev->action == WUI_TK_INPUT_REPEAT) {
        s->down[ev->key >> 6] |= 1ull << (ev->key & 63);
    }
}

const wui_tk_shortcut_policy wui_tk_platform_shortcuts = {
#ifdef __APPLE__
    .accel = WUI_TK_INPUT_MOD_SUPER,
    .accel_alt = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
    .zoom = WUI_TK_INPUT_MOD_SUPER | WUI_TK_INPUT_MOD_SHIFT,
    .tab_accel = WUI_TK_INPUT_MOD_SUPER,
#else
    .accel = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
    .accel_alt = 0,
    .zoom = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
    .tab_accel = WUI_TK_INPUT_MOD_CTRL | WUI_TK_INPUT_MOD_SHIFT,
#endif
};

static inline unsigned queue_next(unsigned i) {
    return (i + 1u) & (WUI_TK_INPUT_QUEUE_SIZE - 1u);
}

static bool is_motion(const wui_tk_input_event *ev) {
    return ev->kind == WUI_TK_INPUT_KIND_MOUSE && ev->mouse.kind == WUI_TK_PTR_MOTION;
}

static bool scrolls_merge(const wui_tk_input_event *a, const wui_tk_input_event *b) {
    return a->kind == WUI_TK_INPUT_KIND_MOUSE && a->mouse.kind == WUI_TK_PTR_SCROLL &&
           b->kind == WUI_TK_INPUT_KIND_MOUSE && b->mouse.kind == WUI_TK_PTR_SCROLL &&
           a->mouse.mods == b->mouse.mods &&
           a->mouse.popup == b->mouse.popup &&
           a->mouse.notches == b->mouse.notches &&
           wui_tk_pointer_wheel_is_horizontal(a->mouse.button) ==
               wui_tk_pointer_wheel_is_horizontal(b->mouse.button);
}

wui_tk_input_push_result wui_tk_input_queue_add(
    wui_tk_input_queue *q,
    const wui_tk_input_event *ev) {
    if (!q || !ev || ev->kind == WUI_TK_INPUT_KIND_NONE) {
        return WUI_TK_INPUT_PUSH_DROPPED;
    }
    if ((ev->kind == WUI_TK_INPUT_KIND_PASTE || ev->kind == WUI_TK_INPUT_KIND_DROP_FILES) &&
        ((!ev->paste.data && ev->paste.len) ||
         ev->paste.len > WUI_TK_TEXT_LIMIT_INPUT - q->text_bytes)) {
        return WUI_TK_INPUT_PUSH_DROPPED;
    }
    if (ev->kind == WUI_TK_INPUT_KIND_KEY &&
        ((!ev->key.text_utf8 && ev->key.text_len) ||
         ev->key.text_len > WUI_TK_TEXT_LIMIT_INPUT - q->text_bytes)) {
        return WUI_TK_INPUT_PUSH_DROPPED;
    }

    if (q->head != q->tail) {
        unsigned last = (q->tail - 1u) & (WUI_TK_INPUT_QUEUE_SIZE - 1u);
        wui_tk_input_event *prev = &q->ev[last];
        if (is_motion(ev) && is_motion(prev) &&
            prev->mouse.button == ev->mouse.button &&
            prev->mouse.mods == ev->mouse.mods) {
            *prev = *ev;
            return WUI_TK_INPUT_PUSH_OK;
        }
        if (scrolls_merge(prev, ev)) {
            prev->mouse.scroll_lines = wui_tk_input_scroll_clamp(
                prev->mouse.scroll_lines + ev->mouse.scroll_lines);
            prev->mouse.scroll_delta += ev->mouse.scroll_delta;
            prev->mouse.pos = ev->mouse.pos;
            prev->mouse.button = ev->mouse.button;
            return WUI_TK_INPUT_PUSH_OK;
        }
    }

    unsigned next = queue_next(q->tail);
    bool evicted = false;
    if (next == q->head) {
        if (is_motion(&q->ev[q->head])) {
            q->head = queue_next(q->head);
            evicted = true;
        } else {
            return WUI_TK_INPUT_PUSH_DROPPED;
        }
    }
    if (ev->kind == WUI_TK_INPUT_KIND_PASTE || ev->kind == WUI_TK_INPUT_KIND_DROP_FILES) {
        q->text_bytes += ev->paste.len;
    }
    if (ev->kind == WUI_TK_INPUT_KIND_KEY) {
        q->text_bytes += ev->key.text_len;
    }
    q->ev[q->tail] = *ev;
    q->tail = queue_next(q->tail);
    return evicted ? WUI_TK_INPUT_PUSH_EVICTED_MOTION : WUI_TK_INPUT_PUSH_OK;
}

static size_t push_data(
    wui_tk_input_queue *q,
    wui_tk_input_kind kind,
    const char *data,
    size_t len,
    const wui_tk_vec2i *drop_pos,
    bool file_paths) {
    if (!q || !data || !len || len > WUI_TK_TEXT_LIMIT_INPUT - q->text_bytes) {
        return 0u;
    }
    wui_tk_input_event ev = { .kind = kind };
    ev.paste.file_paths = file_paths;
    if (drop_pos) {
        ev.paste.pos = *drop_pos;
        ev.paste.dropped = true;
    }
    ev.paste.data = malloc(len);
    if (!ev.paste.data) {
        return 0u;
    }
    memcpy(ev.paste.data, data, len);
    ev.paste.len = len;
    if (wui_tk_input_queue_add(q, &ev) == WUI_TK_INPUT_PUSH_DROPPED) {
        free(ev.paste.data);
        return 0u;
    }
    return len;
}

size_t wui_tk_input_queue_push_paste(
    wui_tk_input_queue *q,
    const char *data,
    size_t len) {
    return push_data(q, WUI_TK_INPUT_KIND_PASTE, data, len, NULL, false);
}

size_t wui_tk_input_queue_push_paste_files(
    wui_tk_input_queue *q,
    const char *paths,
    size_t len) {
    return push_data(q, WUI_TK_INPUT_KIND_PASTE, paths, len, NULL, true);
}

size_t wui_tk_input_queue_push_drop_text(
    wui_tk_input_queue *q,
    const char *data,
    size_t len,
    wui_tk_vec2i pos) {
    return push_data(q, WUI_TK_INPUT_KIND_PASTE, data, len, &pos, false);
}

size_t wui_tk_input_queue_push_drop_files(
    wui_tk_input_queue *q,
    const char *uris,
    size_t len,
    wui_tk_vec2i pos) {
    return push_data(q, WUI_TK_INPUT_KIND_DROP_FILES, uris, len, &pos, false);
}

size_t wui_tk_input_queue_push_drop(
    wui_tk_input_queue *q,
    const char *mime,
    const char *data,
    size_t len,
    wui_tk_vec2i pos) {
    if (!q || !mime || !mime[0] || !data || !len ||
        len > WUI_TK_TEXT_LIMIT_INPUT - q->text_bytes) {
        return 0u;
    }
    wui_tk_input_event ev = { .kind = WUI_TK_INPUT_KIND_DROP };
    ev.drop_type.pos = pos;
    ev.drop_type.mime = dup_cstr(mime);
    ev.drop_type.data = malloc(len);
    if (!ev.drop_type.mime || !ev.drop_type.data) {
        free(ev.drop_type.mime);
        free(ev.drop_type.data);
        return 0u;
    }
    memcpy(ev.drop_type.data, data, len);
    ev.drop_type.len = len;
    if (wui_tk_input_queue_add(q, &ev) == WUI_TK_INPUT_PUSH_DROPPED) {
        free(ev.drop_type.mime);
        free(ev.drop_type.data);
        return 0u;
    }
    return len;
}

size_t wui_tk_input_queue_push_drag(
    wui_tk_input_queue *q,
    const char *mime,
    wui_tk_vec2i pos) {
    if (!q || !mime) {
        return 0u;
    }
    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_DRAG,
        .drop_type = { .pos = pos, .leave = !mime[0] },
    };
    if (mime[0]) {
        ev.drop_type.mime = dup_cstr(mime);
        if (!ev.drop_type.mime) {
            return 0u;
        }
    }
    if (wui_tk_input_queue_add(q, &ev) == WUI_TK_INPUT_PUSH_DROPPED) {
        free(ev.drop_type.mime);
        return 0u;
    }
    return mime[0] ? strlen(mime) : 1u;
}

size_t wui_tk_input_queue_push_ime(
    wui_tk_input_queue *q,
    const char *data,
    size_t len,
    int begin,
    int end,
    uint64_t revision,
    bool edit) {
    if (!q || (!data && len) || len > WUI_TK_TEXT_LIMIT_INPUT - q->text_bytes) {
        return 0u;
    }
    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_IME,
        .ime = { .begin = begin, .end = end, .revision = revision, .edit = edit },
    };
    if (len) {
        ev.ime.data = malloc(len);
        if (!ev.ime.data) {
            return 0u;
        }
        memcpy(ev.ime.data, data, len);
        ev.ime.len = len;
    }
    if (wui_tk_input_queue_add(q, &ev) == WUI_TK_INPUT_PUSH_DROPPED) {
        free(ev.ime.data);
        return 0u;
    }
    return len;
}

bool wui_tk_input_queue_take(wui_tk_input_queue *q, wui_tk_input_event *out) {
    if (!q || !out || q->head == q->tail) {
        return false;
    }
    *out = q->ev[q->head];
    if (out->kind == WUI_TK_INPUT_KIND_PASTE || out->kind == WUI_TK_INPUT_KIND_DROP_FILES) {
        q->text_bytes -= out->paste.len;
    }
    if (out->kind == WUI_TK_INPUT_KIND_KEY) {
        q->text_bytes -= out->key.text_len;
    }
    q->head = queue_next(q->head);

    while (q->head != q->tail) {
        const wui_tk_input_event *next = &q->ev[q->head];
        if (!scrolls_merge(out, next)) {
            break;
        }
        out->mouse.scroll_lines = wui_tk_input_scroll_clamp(
            out->mouse.scroll_lines + next->mouse.scroll_lines);
        out->mouse.scroll_delta += next->mouse.scroll_delta;
        out->mouse.pos = next->mouse.pos;
        out->mouse.button = next->mouse.button;
        q->head = queue_next(q->head);
    }
    return true;
}

void wui_tk_input_queue_reset(wui_tk_input_queue *q) {
    if (!q) {
        return;
    }
    wui_tk_input_event ev;
    while (wui_tk_input_queue_take(q, &ev)) {
        wui_tk_input_event_release(&ev);
    }
    q->head = 0u;
    q->tail = 0u;
}

void wui_tk_input_event_release(wui_tk_input_event *ev) {
    if (ev && ev->kind == WUI_TK_INPUT_KIND_KEY) {
        free(ev->key.text_utf8);
        ev->key.text_utf8 = NULL;
        ev->key.text_len = 0u;
        return;
    }
    if (ev && (ev->kind == WUI_TK_INPUT_KIND_DROP || ev->kind == WUI_TK_INPUT_KIND_DRAG)) {
        free(ev->drop_type.mime);
        free(ev->drop_type.data);
        ev->drop_type.mime = NULL;
        ev->drop_type.data = NULL;
        ev->drop_type.len = 0u;
        return;
    }
    if (ev && ev->kind == WUI_TK_INPUT_KIND_IME) {
        free(ev->ime.data);
        ev->ime.data = NULL;
        ev->ime.len = 0u;
        return;
    }
    if (!ev || (ev->kind != WUI_TK_INPUT_KIND_PASTE &&
                ev->kind != WUI_TK_INPUT_KIND_DROP_FILES)) {
        return;
    }
    free(ev->paste.data);
    ev->paste.data = NULL;
    ev->paste.len = 0u;
}

size_t wui_tk_input_queue_push_text(
    wui_tk_input_queue *q,
    const char *text,
    size_t len,
    wui_tk_input_text_source source) {
    if (!q || !text) {
        return 0u;
    }
    size_t off = 0u;
    while (off < len) {
        wui_tk_input_event ev = {
            .kind = WUI_TK_INPUT_KIND_TEXT,
            .text = { .source = (uint8_t)source },
        };
        size_t n = len - off;
        if (n > sizeof(ev.text.utf8)) {
            n = sizeof(ev.text.utf8);
            while (n && ((unsigned char)text[off + n] & 0xC0u) == 0x80u) {
                n--;
            }
            if (!n) {
                break;
            }
        }
        memcpy(ev.text.utf8, text + off, n);
        ev.text.len = (uint8_t)n;
        if (wui_tk_input_queue_add(q, &ev) == WUI_TK_INPUT_PUSH_DROPPED) {
            break;
        }
        off += n;
    }
    return off;
}

enum shortcut_key_route_internal {
    SHORTCUT_KEY_PASSTHROUGH = 0,
    SHORTCUT_KEY_CONSUMED,
    SHORTCUT_KEY_FONT_LARGER,
    SHORTCUT_KEY_FONT_SMALLER,
    SHORTCUT_KEY_SCROLL_UP,
    SHORTCUT_KEY_SCROLL_DOWN
};

static enum shortcut_key_route_internal shortcut_key_route(wui_tk_command_id action) {
    switch (action) {
    case WUI_TK_COMMAND_FONT_LARGER:  return SHORTCUT_KEY_FONT_LARGER;
    case WUI_TK_COMMAND_FONT_SMALLER: return SHORTCUT_KEY_FONT_SMALLER;
    case WUI_TK_COMMAND_SCROLL_UP:    return SHORTCUT_KEY_SCROLL_UP;
    case WUI_TK_COMMAND_SCROLL_DOWN:  return SHORTCUT_KEY_SCROLL_DOWN;
    default:                          return SHORTCUT_KEY_CONSUMED;
    }
}

static void shortcut_set_route(
    wui_tk_input_shortcut_state *st,
    unsigned key_id,
    enum shortcut_key_route_internal route) {
    unsigned shift = (key_id % 2u) * 4u;
    uint8_t *entry = &st->routes[key_id / 2u];
    *entry = (uint8_t)((*entry & ~(15u << shift)) | ((unsigned)route << shift));
}

unsigned wui_tk_input_key_id(const wui_tk_input_key_event *ev) {
    if (!ev) {
        return 0u;
    }
    return ev->key != WUI_TK_INPUT_KEY_NONE
        ? (unsigned)ev->key
        : 512u + (ev->base < 256u ? ev->base : 0u);
}

bool wui_tk_keymap_match(
    const wui_tk_keymap *km,
    const wui_tk_input_key_event *ev) {
    return wui_tk_keymap_lookup(km, ev) != WUI_TK_COMMAND_NONE;
}

wui_tk_input_key_route wui_tk_shortcut_route_key(
    const wui_tk_keymap *km,
    wui_tk_input_queue *q,
    wui_tk_input_shortcut_state *st,
    const wui_tk_input_key_event *key,
    unsigned key_id,
    wui_tk_command_id *out_sc) {
    return wui_tk_shortcut_route_key_scoped(km, q, st, key, key_id,
                                            WUI_TK_COMMAND_SCOPE_APP, out_sc);
}

wui_tk_input_key_route wui_tk_shortcut_route_key_scoped(
    const wui_tk_keymap *km,
    wui_tk_input_queue *q,
    wui_tk_input_shortcut_state *st,
    const wui_tk_input_key_event *key,
    unsigned key_id,
    uint8_t scope,
    wui_tk_command_id *out_sc) {
    if (out_sc) {
        *out_sc = WUI_TK_COMMAND_NONE;
    }
    if (!km || !q || !st || !key || key_id >= WUI_TK_INPUT_SHORTCUT_KEY_COUNT) {
        return WUI_TK_INPUT_KEY_PASSTHROUGH;
    }
    if (key->action != WUI_TK_INPUT_PRESS && key->action != WUI_TK_INPUT_REPEAT &&
        key->action != WUI_TK_INPUT_RELEASE) {
        return WUI_TK_INPUT_KEY_PASSTHROUGH;
    }

    unsigned shift = (key_id % 2u) * 4u;
    enum shortcut_key_route_internal route =
        (enum shortcut_key_route_internal)((st->routes[key_id / 2u] >> shift) & 15u);
    if (key->action == WUI_TK_INPUT_RELEASE) {
        shortcut_set_route(st, key_id, SHORTCUT_KEY_PASSTHROUGH);
        return route ? WUI_TK_INPUT_KEY_SWALLOWED : WUI_TK_INPUT_KEY_PASSTHROUGH;
    }
    if (key->action == WUI_TK_INPUT_REPEAT) {
        if (route == SHORTCUT_KEY_PASSTHROUGH) {
            return WUI_TK_INPUT_KEY_PASSTHROUGH;
        }
        if (route == SHORTCUT_KEY_CONSUMED) {
            return WUI_TK_INPUT_KEY_SWALLOWED;
        }
    }
    if (key->action == WUI_TK_INPUT_PRESS) {
        shortcut_set_route(st, key_id, SHORTCUT_KEY_PASSTHROUGH);
    }

    wui_tk_command_id sc = wui_tk_keymap_lookup_scoped(km, key, scope);
    if (sc == WUI_TK_COMMAND_NONE) {
        return key->action == WUI_TK_INPUT_REPEAT
            ? WUI_TK_INPUT_KEY_SWALLOWED : WUI_TK_INPUT_KEY_PASSTHROUGH;
    }

    enum shortcut_key_route_internal matched = shortcut_key_route(sc);
    if (key->action == WUI_TK_INPUT_REPEAT && route != matched) {
        return WUI_TK_INPUT_KEY_SWALLOWED;
    }
    shortcut_set_route(st, key_id, matched);

    wui_tk_input_event ev = {
        .kind = WUI_TK_INPUT_KIND_SHORTCUT,
        .shortcut = { .action = sc },
    };
    if (wui_tk_input_queue_add(q, &ev) == WUI_TK_INPUT_PUSH_DROPPED) {
        shortcut_set_route(st, key_id, SHORTCUT_KEY_CONSUMED);
        return WUI_TK_INPUT_KEY_DROPPED;
    }
    if (out_sc) {
        *out_sc = sc;
    }
    return WUI_TK_INPUT_KEY_SHORTCUT;
}
