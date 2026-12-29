/* Built-in incremental RFC 8259 JSON writer for wui_tk. */

#include "wui_tk/platform.h"

#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef WUI_TK_ENABLE_JSON

enum {
    JSON_CTX_OBJ = 1u << 0,
    JSON_CTX_HAS_ITEM = 1u << 1,
};

static bool ensure_cap(wui_tk_json_writer *j, size_t extra) {
    if (extra > SIZE_MAX - j->len) {
        j->failed = true;
        return false;
    }
    size_t need = j->len + extra;
    if (need <= j->cap) {
        return true;
    }
    size_t cap = j->cap ? j->cap : 64u;
    while (cap < need) {
        if (cap > SIZE_MAX / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    char *next = (char *)realloc(j->buf, cap);
    if (!next) {
        j->failed = true;
        return false;
    }
    j->buf = next;
    j->cap = cap;
    return true;
}

static bool append_byte(wui_tk_json_writer *j, char c) {
    if (!ensure_cap(j, 1u)) {
        return false;
    }
    j->buf[j->len++] = c;
    return true;
}

static bool append_bytes(wui_tk_json_writer *j, const char *s, size_t len) {
    if (len == 0u) {
        return true;
    }
    if (!ensure_cap(j, len)) {
        return false;
    }
    memcpy(j->buf + j->len, s, len);
    j->len += len;
    return true;
}

static bool is_valid_utf8(const char *s, size_t len) {
    size_t i = 0u;
    while (i < len) {
        uint8_t b0 = (uint8_t)s[i];
        if (b0 < 0x80u) {
            i++;
        } else if ((b0 & 0xE0u) == 0xC0u) {
            if (b0 < 0xC2u || i + 1u >= len) {
                return false;
            }
            uint8_t b1 = (uint8_t)s[i + 1u];
            if ((b1 & 0xC0u) != 0x80u) {
                return false;
            }
            i += 2u;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            if (i + 2u >= len) {
                return false;
            }
            uint8_t b1 = (uint8_t)s[i + 1u];
            uint8_t b2 = (uint8_t)s[i + 2u];
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) {
                return false;
            }
            if ((b0 == 0xE0u && b1 < 0xA0u) || (b0 == 0xEDu && b1 >= 0xA0u)) {
                return false;
            }
            i += 3u;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            if (b0 > 0xF4u || i + 3u >= len) {
                return false;
            }
            uint8_t b1 = (uint8_t)s[i + 1u];
            uint8_t b2 = (uint8_t)s[i + 2u];
            uint8_t b3 = (uint8_t)s[i + 3u];
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) {
                return false;
            }
            if ((b0 == 0xF0u && b1 < 0x90u) || (b0 == 0xF4u && b1 >= 0x90u)) {
                return false;
            }
            i += 4u;
        } else {
            return false;
        }
    }
    return true;
}

static bool append_escaped_str(wui_tk_json_writer *j, const char *s, size_t len) {
    static const char hex[] = "0123456789abcdef";
    if (len > SIZE_MAX - 2u || !ensure_cap(j, len + 2u)) {
        return false;
    }
    if (!append_byte(j, '"')) {
        return false;
    }
    for (size_t i = 0u; i < len; i++) {
        uint8_t c = (uint8_t)s[i];
        switch (c) {
        case '"':  if (!append_bytes(j, "\\\"", 2u)) return false; break;
        case '\\': if (!append_bytes(j, "\\\\", 2u)) return false; break;
        case '\b': if (!append_bytes(j, "\\b", 2u)) return false; break;
        case '\f': if (!append_bytes(j, "\\f", 2u)) return false; break;
        case '\n': if (!append_bytes(j, "\\n", 2u)) return false; break;
        case '\r': if (!append_bytes(j, "\\r", 2u)) return false; break;
        case '\t': if (!append_bytes(j, "\\t", 2u)) return false; break;
        default:
            if (c < 0x20u) {
                char esc[6] = { '\\', 'u', '0', '0', hex[c >> 4], hex[c & 0x0Fu] };
                if (!append_bytes(j, esc, 6u)) {
                    return false;
                }
            } else {
                if (!append_byte(j, (char)c)) {
                    return false;
                }
            }
            break;
        }
    }
    return append_byte(j, '"');
}

static bool begin_value(wui_tk_json_writer *j) {
    if (!j || j->failed) {
        return false;
    }
    if (j->depth == 0) {
        if (j->has_root) {
            j->failed = true;
            return false;
        }
        j->has_root = true;
        return true;
    }
    uint8_t *top = &j->stack[j->depth - 1];
    if ((*top & JSON_CTX_OBJ) != 0u) {
        if (!j->expect_val) {
            j->failed = true;
            return false;
        }
        j->expect_val = false;
        return true;
    }
    if ((*top & JSON_CTX_HAS_ITEM) != 0u && !append_byte(j, ',')) {
        return false;
    }
    *top |= JSON_CTX_HAS_ITEM;
    return true;
}

static void open_container(wui_tk_json_writer *j, bool object) {
    if (!j || j->failed) {
        return;
    }
    if (j->depth == INT_MAX ||
        !WUI_TK_GROW_I32(j->stack, j->depth_cap, j->depth + 1)) {
        j->failed = true;
        return;
    }
    if (!begin_value(j) || !append_byte(j, object ? '{' : '[')) {
        return;
    }
    j->stack[j->depth++] = object ? JSON_CTX_OBJ : 0u;
}

static void close_container(wui_tk_json_writer *j, bool object) {
    if (!j || j->failed) {
        return;
    }
    if (j->depth == 0 || j->expect_val ||
        ((j->stack[j->depth - 1] & JSON_CTX_OBJ) != 0u) != object) {
        j->failed = true;
        return;
    }
    if (!append_byte(j, object ? '}' : ']')) {
        return;
    }
    j->depth--;
}

void wui_tk_json_obj_begin(wui_tk_json_writer *j) { open_container(j, true); }
void wui_tk_json_obj_end(wui_tk_json_writer *j) { close_container(j, true); }
void wui_tk_json_arr_begin(wui_tk_json_writer *j) { open_container(j, false); }
void wui_tk_json_arr_end(wui_tk_json_writer *j) { close_container(j, false); }

void wui_tk_json_key(wui_tk_json_writer *j, const char *key) {
    if (!j || j->failed) {
        return;
    }
    if (j->depth == 0 || j->expect_val ||
        (j->stack[j->depth - 1] & JSON_CTX_OBJ) == 0u) {
        j->failed = true;
        return;
    }
    const char *text = key ? key : "";
    size_t len = strlen(text);
    if (!is_valid_utf8(text, len)) {
        j->failed = true;
        return;
    }
    uint8_t *top = &j->stack[j->depth - 1];
    if ((*top & JSON_CTX_HAS_ITEM) != 0u && !append_byte(j, ',')) {
        return;
    }
    if (!append_escaped_str(j, text, len) || !append_byte(j, ':')) {
        return;
    }
    *top |= JSON_CTX_HAS_ITEM;
    j->expect_val = true;
}

void wui_tk_json_strn(wui_tk_json_writer *j, const char *s, size_t len) {
    if (!j || j->failed) {
        return;
    }
    if (!s) {
        wui_tk_json_null(j);
        return;
    }
    if (!is_valid_utf8(s, len)) {
        j->failed = true;
        return;
    }
    if (begin_value(j)) {
        (void)append_escaped_str(j, s, len);
    }
}

void wui_tk_json_str(wui_tk_json_writer *j, const char *s) {
    wui_tk_json_strn(j, s, s ? strlen(s) : 0u);
}

void wui_tk_json_int(wui_tk_json_writer *j, int64_t v) {
    if (!begin_value(j)) {
        return;
    }
    char text[32];
    int n = snprintf(text, sizeof(text), "%" PRId64, v);
    if (n <= 0 || (size_t)n >= sizeof(text)) {
        j->failed = true;
        return;
    }
    (void)append_bytes(j, text, (size_t)n);
}

void wui_tk_json_uint(wui_tk_json_writer *j, uint64_t v) {
    if (!begin_value(j)) {
        return;
    }
    char text[32];
    int n = snprintf(text, sizeof(text), "%" PRIu64, v);
    if (n <= 0 || (size_t)n >= sizeof(text)) {
        j->failed = true;
        return;
    }
    (void)append_bytes(j, text, (size_t)n);
}

void wui_tk_json_hex(wui_tk_json_writer *j, uint64_t v) {
    char text[19];
    snprintf(text, sizeof(text), "0x%" PRIx64, v);
    wui_tk_json_str(j, text);
}

void wui_tk_json_double(wui_tk_json_writer *j, double v) {
    if (!isfinite(v)) {
        wui_tk_json_null(j);
        return;
    }
    if (!begin_value(j)) {
        return;
    }
    char raw[64];
    int n = snprintf(raw, sizeof(raw), "%.17g", v);
    if (n <= 0 || (size_t)n >= sizeof(raw)) {
        j->failed = true;
        return;
    }
    /* Normalize locale-dependent decimal separators (such as ',' under LC_NUMERIC) to '.'. */
    char norm[64];
    size_t out = 0u;
    bool in_sep = false;
    for (int i = 0; i < n; i++) {
        char c = raw[i];
        bool ok_char = (c >= '0' && c <= '9') || c == '-' || c == '+' ||
                       c == 'e' || c == 'E' || c == '.';
        if (ok_char) {
            in_sep = false;
            norm[out++] = c;
        } else if (!in_sep) {
            in_sep = true;
            norm[out++] = '.';
        }
    }
    (void)append_bytes(j, norm, out);
}

void wui_tk_json_bool(wui_tk_json_writer *j, bool v) {
    if (begin_value(j)) {
        (void)append_bytes(j, v ? "true" : "false", v ? 4u : 5u);
    }
}

void wui_tk_json_null(wui_tk_json_writer *j) {
    if (begin_value(j)) {
        (void)append_bytes(j, "null", 4u);
    }
}

void wui_tk_json_append(wui_tk_json_writer *j, wui_tk_json_writer *source) {
    if (!j || !source) {
        return;
    }
    if (j == source) {
        j->failed = true;
        return;
    }
    if (!j->failed) {
        if (source->failed || source->depth != 0 || source->expect_val) {
            j->failed = true;
        } else if (!source->has_root) {
            wui_tk_json_null(j);
        } else if (begin_value(j)) {
            (void)append_bytes(j, source->buf, source->len);
        }
    }
    wui_tk_json_reset(source);
}

char *wui_tk_json_take(wui_tk_json_writer *j, size_t *len) {
    if (len) {
        *len = 0u;
    }
    if (!j) {
        return NULL;
    }
    char *out = NULL;
    if (!j->failed && j->has_root && j->depth == 0 && !j->expect_val &&
        append_byte(j, '\0')) {
        out = j->buf;
        if (len) {
            *len = j->len - 1u;
        }
        j->buf = NULL;
    }
    wui_tk_json_reset(j);
    return out;
}

void wui_tk_json_reset(wui_tk_json_writer *j) {
    if (!j) {
        return;
    }
    free(j->buf);
    free(j->stack);
    *j = (wui_tk_json_writer){0};
}

#else

void wui_tk_json_obj_begin(wui_tk_json_writer *j) { if (j) j->failed = true; }
void wui_tk_json_obj_end(wui_tk_json_writer *j) { if (j) j->failed = true; }
void wui_tk_json_arr_begin(wui_tk_json_writer *j) { if (j) j->failed = true; }
void wui_tk_json_arr_end(wui_tk_json_writer *j) { if (j) j->failed = true; }
void wui_tk_json_key(wui_tk_json_writer *j, const char *key) { (void)key; if (j) j->failed = true; }
void wui_tk_json_strn(wui_tk_json_writer *j, const char *s, size_t len) { (void)s; (void)len; if (j) j->failed = true; }
void wui_tk_json_str(wui_tk_json_writer *j, const char *s) { (void)s; if (j) j->failed = true; }
void wui_tk_json_int(wui_tk_json_writer *j, int64_t v) { (void)v; if (j) j->failed = true; }
void wui_tk_json_uint(wui_tk_json_writer *j, uint64_t v) { (void)v; if (j) j->failed = true; }
void wui_tk_json_hex(wui_tk_json_writer *j, uint64_t v) { (void)v; if (j) j->failed = true; }
void wui_tk_json_double(wui_tk_json_writer *j, double v) { (void)v; if (j) j->failed = true; }
void wui_tk_json_bool(wui_tk_json_writer *j, bool v) { (void)v; if (j) j->failed = true; }
void wui_tk_json_null(wui_tk_json_writer *j) { if (j) j->failed = true; }
void wui_tk_json_append(wui_tk_json_writer *j, wui_tk_json_writer *source) {
    if (j) j->failed = true;
    wui_tk_json_reset(source);
}
char *wui_tk_json_take(wui_tk_json_writer *j, size_t *len) {
    if (len) *len = 0u;
    wui_tk_json_reset(j);
    return NULL;
}
void wui_tk_json_reset(wui_tk_json_writer *j) {
    if (!j) return;
    free(j->buf);
    free(j->stack);
    *j = (wui_tk_json_writer){0};
}

#endif

void wui_tk_json_rect(wui_tk_json_writer *j, wui_tk_rect2i r) {
    wui_tk_json_arr_begin(j);
    wui_tk_json_int(j, r.x);
    wui_tk_json_int(j, r.y);
    wui_tk_json_int(j, r.width);
    wui_tk_json_int(j, r.height);
    wui_tk_json_arr_end(j);
}

void wui_tk_json_vec(wui_tk_json_writer *j, wui_tk_vec2i v) {
    wui_tk_json_arr_begin(j);
    wui_tk_json_int(j, v.x);
    wui_tk_json_int(j, v.y);
    wui_tk_json_arr_end(j);
}

void wui_tk_json_insets(wui_tk_json_writer *j, wui_tk_insets2i i) {
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "t"); wui_tk_json_int(j, i.top);
    wui_tk_json_key(j, "r"); wui_tk_json_int(j, i.right);
    wui_tk_json_key(j, "b"); wui_tk_json_int(j, i.bottom);
    wui_tk_json_key(j, "l"); wui_tk_json_int(j, i.left);
    wui_tk_json_obj_end(j);
}
