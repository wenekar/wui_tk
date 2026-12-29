/* Input event queue, keyboard tracker, and shortcut routing for wui_tk. */

#include "wui_tk/input.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#  include <arm_neon.h>
#  define WUI_TK_INPUT_NEON_TAKE 1
#else
#  define WUI_TK_INPUT_NEON_TAKE 0
#endif

#if defined(__GNUC__) || defined(__clang__)
#  define WUI_TK_INPUT_UNLIKELY(x) __builtin_expect(!!(x), 0)
#  define WUI_TK_INPUT_COLD __attribute__((noinline, cold))
#else
#  define WUI_TK_INPUT_UNLIKELY(x) (x)
#  define WUI_TK_INPUT_COLD
#endif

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

/* Keep reversals separate at scroll limits. A zero axis must stay zero so
 * Shift can distinguish a vertical sample from a diagonal one. */
static bool scroll_axis_merges(float a, float b) {
    return (a == 0.0f && b == 0.0f) ||
           (a > 0.0f && b > 0.0f && (double)a + b <= FLT_MAX) ||
           (a < 0.0f && b < 0.0f && (double)a + b >= -FLT_MAX);
}

static bool merge_scroll(wui_tk_input_event *prev, const wui_tk_input_event *next) {
    wui_tk_input_mouse_event *a = &prev->mouse;
    const wui_tk_input_mouse_event *b = &next->mouse;
    if (prev->kind != WUI_TK_INPUT_KIND_MOUSE || a->kind != WUI_TK_PTR_SCROLL ||
        next->kind != WUI_TK_INPUT_KIND_MOUSE || b->kind != WUI_TK_PTR_SCROLL ||
        a->mods != b->mods || a->popup != b->popup || a->device != b->device ||
        !wui_tk_vec2i_eq(a->pos, b->pos) || a->button != b->button ||
        a->notches != b->notches || a->scroll_is_distance != b->scroll_is_distance ||
        (!a->scroll_lines && a->scroll_delta == 0.0f && a->scroll_x == 0.0f && a->scroll_y == 0.0f) ||
        !scroll_axis_merges(a->scroll_x, b->scroll_x) ||
        !scroll_axis_merges(a->scroll_y, b->scroll_y) ||
        !scroll_axis_merges(a->scroll_delta, b->scroll_delta) ||
        !scroll_axis_merges((float)a->scroll_lines, (float)b->scroll_lines)) {
        return false;
    }
    a->scroll_lines = wui_tk_input_scroll_clamp(
        wui_tk_sat_i32((int64_t)a->scroll_lines + b->scroll_lines));
    a->scroll_delta += b->scroll_delta;
    a->scroll_x += b->scroll_x;
    a->scroll_y += b->scroll_y;
    return true;
}

static inline bool queue_has_text_budget(const wui_tk_input_queue *q, size_t len) {
    return q->text_bytes <= WUI_TK_TEXT_LIMIT_INPUT &&
           len <= WUI_TK_TEXT_LIMIT_INPUT - q->text_bytes;
}

static inline void queue_release_text_bytes(wui_tk_input_queue *q, size_t len) {
    q->text_bytes = q->text_bytes >= len ? q->text_bytes - len : 0u;
}

static WUI_TK_INPUT_COLD wui_tk_input_push_result queue_add_slow(
    wui_tk_input_queue *q,
    const wui_tk_input_event *ev) {
    wui_tk_input_kind kind = ev->kind;
    if (kind == WUI_TK_INPUT_KIND_NONE) {
        return WUI_TK_INPUT_PUSH_DROPPED;
    }
    size_t add_len = 0u;
    if (kind == WUI_TK_INPUT_KIND_KEY) {
        if (ev->key.text_len) {
            if (!ev->key.text_utf8 || !queue_has_text_budget(q, ev->key.text_len)) {
                return WUI_TK_INPUT_PUSH_DROPPED;
            }
            add_len = ev->key.text_len;
        }
    } else if (kind == WUI_TK_INPUT_KIND_PASTE || kind == WUI_TK_INPUT_KIND_DROP_FILES) {
        if (ev->paste.len) {
            if (!ev->paste.data || !queue_has_text_budget(q, ev->paste.len)) {
                return WUI_TK_INPUT_PUSH_DROPPED;
            }
            add_len = ev->paste.len;
        }
    } else if (kind == WUI_TK_INPUT_KIND_DROP) {
        if (ev->drop_type.len) {
            if (!ev->drop_type.data || !queue_has_text_budget(q, ev->drop_type.len)) {
                return WUI_TK_INPUT_PUSH_DROPPED;
            }
            add_len = ev->drop_type.len;
        }
    } else if (kind == WUI_TK_INPUT_KIND_IME) {
        if (ev->ime.len) {
            if (!ev->ime.data || !queue_has_text_budget(q, ev->ime.len)) {
                return WUI_TK_INPUT_PUSH_DROPPED;
            }
            add_len = ev->ime.len;
        }
    }

    unsigned head = q->head;
    unsigned tail = q->tail;
    if (head != tail && kind == WUI_TK_INPUT_KIND_MOUSE) {
        unsigned last = (tail - 1u) & (WUI_TK_INPUT_QUEUE_SIZE - 1u);
        wui_tk_input_event *prev = &q->ev[last];
        if (ev->mouse.kind == WUI_TK_PTR_MOTION) {
            if (is_motion(prev) &&
                prev->mouse.button == ev->mouse.button &&
                prev->mouse.mods == ev->mouse.mods) {
                *prev = *ev;
                return WUI_TK_INPUT_PUSH_OK;
            }
        } else if (ev->mouse.kind == WUI_TK_PTR_SCROLL && merge_scroll(prev, ev)) {
            return WUI_TK_INPUT_PUSH_OK;
        }
    }

    unsigned next = queue_next(tail);
    bool evicted = false;
    if (next == head) {
        if (is_motion(&q->ev[head])) {
            q->head = queue_next(head);
            evicted = true;
        } else {
            return WUI_TK_INPUT_PUSH_DROPPED;
        }
    }
    if (add_len) {
        q->text_bytes += add_len;
    }
    q->ev[tail] = *ev;
    q->tail = next;
    return evicted ? WUI_TK_INPUT_PUSH_EVICTED_MOTION : WUI_TK_INPUT_PUSH_OK;
}

wui_tk_input_push_result wui_tk_input_queue_add(
    wui_tk_input_queue *q,
    const wui_tk_input_event *ev) {
    if (WUI_TK_INPUT_UNLIKELY(!q || !ev)) {
        return WUI_TK_INPUT_PUSH_DROPPED;
    }
    unsigned head = q->head;
    unsigned tail = q->tail;
    unsigned next = queue_next(tail);
    wui_tk_input_kind kind = ev->kind;
    if (WUI_TK_INPUT_UNLIKELY(next == head ||
                              kind == WUI_TK_INPUT_KIND_NONE ||
                              kind == WUI_TK_INPUT_KIND_PASTE ||
                              kind == WUI_TK_INPUT_KIND_DROP_FILES ||
                              kind == WUI_TK_INPUT_KIND_DROP ||
                              kind == WUI_TK_INPUT_KIND_IME ||
                              (kind == WUI_TK_INPUT_KIND_KEY && ev->key.text_len != 0u) ||
                              (kind == WUI_TK_INPUT_KIND_MOUSE && head != tail))) {
        return queue_add_slow(q, ev);
    }
    q->ev[tail] = *ev;
    q->tail = next;
    return WUI_TK_INPUT_PUSH_OK;
}

static size_t push_data(
    wui_tk_input_queue *q,
    wui_tk_input_kind kind,
    const char *data,
    size_t len,
    const wui_tk_vec2i *drop_pos,
    bool file_paths) {
    if (!q || !data || !len || !queue_has_text_budget(q, len)) {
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
        !queue_has_text_budget(q, len)) {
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
    if (!q || (!data && len) || !queue_has_text_budget(q, len)) {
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

static WUI_TK_INPUT_COLD bool queue_take_slow(
    wui_tk_input_queue *q,
    wui_tk_input_event *out,
    wui_tk_input_kind kind,
    unsigned head,
    unsigned tail) {
    if (kind == WUI_TK_INPUT_KIND_PASTE || kind == WUI_TK_INPUT_KIND_DROP_FILES) {
        if (out->paste.len) {
            queue_release_text_bytes(q, out->paste.len);
        }
    } else if (kind == WUI_TK_INPUT_KIND_DROP) {
        if (out->drop_type.len) {
            queue_release_text_bytes(q, out->drop_type.len);
        }
    } else if (kind == WUI_TK_INPUT_KIND_IME) {
        if (out->ime.len) {
            queue_release_text_bytes(q, out->ime.len);
        }
    } else if (kind == WUI_TK_INPUT_KIND_KEY) {
        if (out->key.text_len) {
            queue_release_text_bytes(q, out->key.text_len);
        }
    } else if (kind == WUI_TK_INPUT_KIND_MOUSE && head != tail &&
               out->mouse.kind == WUI_TK_PTR_SCROLL) {
        while (head != tail && merge_scroll(out, &q->ev[head])) {
            head = queue_next(head);
        }
        q->head = head;
    }
    return true;
}

#if WUI_TK_INPUT_NEON_TAKE
WUI_TK_STATIC_ASSERT(offsetof(wui_tk_input_event, kind) == 56u,
                     "NEON take expects kind at byte offset 56");
WUI_TK_STATIC_ASSERT(offsetof(wui_tk_input_event, key.text_len) == 40u,
                     "NEON take expects key.text_len at byte offset 40");
#endif

bool wui_tk_input_queue_take(wui_tk_input_queue *q, wui_tk_input_event *out) {
    if (WUI_TK_INPUT_UNLIKELY(!q || !out)) {
        return false;
    }
    unsigned head = q->head;
    unsigned tail = q->tail;
    if (WUI_TK_INPUT_UNLIKELY(head == tail)) {
        return false;
    }
    const wui_tk_input_event *src = &q->ev[head];
#if WUI_TK_INPUT_NEON_TAKE
    /* Copy with 128-bit loads matching queue_add's 16-byte stores and extract
     * kind / key.text_len from the loaded vectors to avoid narrow store-to-load
     * forwarding stalls. */
    const uint8_t *sp = (const uint8_t *)src;
    uint8x16_t v0 = vld1q_u8(sp + 0);
    uint8x16_t v1 = vld1q_u8(sp + 16);
    uint8x16_t v2 = vld1q_u8(sp + 32);
    uint8x16_t v3 = vld1q_u8(sp + 48);
    uint8_t *dp = (uint8_t *)out;
    vst1q_u8(dp + 0, v0);
    vst1q_u8(dp + 16, v1);
    vst1q_u8(dp + 32, v2);
    vst1q_u8(dp + 48, v3);
    wui_tk_input_kind kind = (wui_tk_input_kind)vgetq_lane_u32(vreinterpretq_u32_u8(v3), 2);
    uint64_t key_tlen = (kind == WUI_TK_INPUT_KIND_KEY)
        ? vgetq_lane_u64(vreinterpretq_u64_u8(v2), 1)
        : 0u;
#else
    *out = *src;
    wui_tk_input_kind kind = out->kind;
    uint64_t key_tlen = (kind == WUI_TK_INPUT_KIND_KEY) ? out->key.text_len : 0u;
#endif
    head = queue_next(head);
    q->head = head;
    if (WUI_TK_INPUT_UNLIKELY(kind == WUI_TK_INPUT_KIND_PASTE ||
                              kind == WUI_TK_INPUT_KIND_DROP_FILES ||
                              kind == WUI_TK_INPUT_KIND_DROP ||
                              kind == WUI_TK_INPUT_KIND_IME ||
                              key_tlen != 0u ||
                              (kind == WUI_TK_INPUT_KIND_MOUSE && head != tail))) {
        return queue_take_slow(q, out, kind, head, tail);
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
    q->text_bytes = 0u;
}

void wui_tk_input_event_release(wui_tk_input_event *ev) {
    if (!ev) {
        return;
    }
    switch (ev->kind) {
    case WUI_TK_INPUT_KIND_PASTE:
    case WUI_TK_INPUT_KIND_DROP_FILES:
        free(ev->paste.data);
        ev->paste.data = NULL;
        ev->paste.len = 0u;
        break;
    case WUI_TK_INPUT_KIND_KEY:
        free(ev->key.text_utf8);
        ev->key.text_utf8 = NULL;
        ev->key.text_len = 0u;
        break;
    case WUI_TK_INPUT_KIND_DROP:
    case WUI_TK_INPUT_KIND_DRAG:
        free(ev->drop_type.mime);
        free(ev->drop_type.data);
        ev->drop_type.mime = NULL;
        ev->drop_type.data = NULL;
        ev->drop_type.len = 0u;
        break;
    case WUI_TK_INPUT_KIND_IME:
        free(ev->ime.data);
        ev->ime.data = NULL;
        ev->ime.len = 0u;
        break;
    default:
        break;
    }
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
