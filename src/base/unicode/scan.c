/* UTF-8 decoding/scanning and Unicode 18.0.0 table lookup implementation. */

#include "wui_tk/unicode.h"

#include <stdlib.h>
#include <string.h>

#define WUI_TK_UTF8_3BYTE_MIN 0x800u
#define WUI_TK_UTF8_SURROGATE_LO 0xD800u
#define WUI_TK_UTF8_SURROGATE_HI 0xDFFFu

#define WUI_TK_BYTE_HIGH UINT64_C(0x8080808080808080)
#define WUI_TK_BYTE_ONES UINT64_C(0x0101010101010101)

struct unicode_range {
    uint32_t lo;
    uint32_t hi;
};

#include "base/unicode/unicode_data.inc"

static const uint8_t g_utf8d[] = {
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,
    7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,
    8,8,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,
    0xa,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x4,0x3,0x3,
    0xb,0x6,0x6,0x6,0x5,0x8,0x8,0x8,0x8,0x8,0x8,0x8,0x8,0x8,0x8,0x8,
    0x0,0x1,0x2,0x3,0x5,0x8,0x7,0x1,0x1,0x1,0x4,0x6,0x1,0x1,0x1,0x1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,1,1,1,1,1,0,1,0,1,1,1,1,1,1,
    1,2,1,1,1,1,1,2,1,2,1,1,1,1,1,1,1,1,1,1,1,1,1,2,1,1,1,1,1,1,1,1,
    1,2,1,1,1,1,1,1,1,2,1,1,1,1,1,1,1,1,1,1,1,1,1,3,1,3,1,1,1,1,1,1,
    1,3,1,1,1,1,1,3,1,3,1,1,1,1,1,1,1,3,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
};

static bool unicode_in_ranges(const struct unicode_range *ranges, size_t count, uint32_t cp) {
    if (count == 0 || cp < ranges[0].lo || cp > ranges[count - 1].hi) {
        return false;
    }
    const struct unicode_range *base = ranges;
    size_t n = count;
    while (n > 1) {
        size_t half = n / 2;
        base = (base[half].lo <= cp) ? base + half : base;
        n -= half;
    }
    return cp <= base->hi;
}

#define WUI_TK_IN_TABLE(table, cp) \
    unicode_in_ranges((table), sizeof(table) / sizeof((table)[0]), (cp))

int wui_tk_unicode_width(uint32_t cp) {
    if (cp > 0x10FFFFu || WUI_TK_IN_TABLE(unicode_table_nonprintable, cp)) {
        return -1;
    }
    if (WUI_TK_IN_TABLE(unicode_table_zero_width, cp)) {
        return 0;
    }
    return WUI_TK_IN_TABLE(unicode_table_wide, cp) ? 2 : 1;
}

bool wui_tk_unicode_extended_pictographic(uint32_t cp) {
    return WUI_TK_IN_TABLE(unicode_table_extended_pictographic, cp);
}

bool wui_tk_unicode_emoji_presentation(uint32_t cp) {
    return WUI_TK_IN_TABLE(unicode_table_emoji_presentation, cp);
}

bool wui_tk_unicode_spacing_mark(uint32_t cp) {
    if (cp < 0x903u || ((cp - 0xABEDu) < (0x11000u - 0xABEDu)) || cp > 0x1D281u) {
        return false;
    }
    return WUI_TK_IN_TABLE(unicode_table_spacing_mark, cp);
}

uint32_t wui_tk_utf8_decode_step(uint32_t *state, uint32_t *codep, uint32_t byte) {
    byte &= 0xFFu;
    uint32_t type = g_utf8d[byte];
    *codep = (*state != WUI_TK_UTF8_ACCEPT)
        ? ((byte & 0x3Fu) | (*codep << 6))
        : ((0xFFu >> type) & byte);
    *state = g_utf8d[256u + (*state) * 16u + type];
    return *state;
}

int wui_tk_utf8_decode_one(wui_tk_str s, uint32_t *out_cp) {
    if (wui_tk_str_is_empty(s) || !out_cp) {
        return 0;
    }
    const unsigned char *p = (const unsigned char *)s.data;
    unsigned c0 = p[0];
    if (c0 < 0x80u) {
        *out_cp = c0;
        return 1;
    }
    if (c0 < 0xC2u || c0 > 0xF4u) {
        return 0;
    }
    if (c0 <= 0xDFu) {
        if (s.len < 2u) {
            return 0;
        }
        unsigned c1 = p[1];
        if ((c1 & 0xC0u) != 0x80u) {
            return 0;
        }
        *out_cp = ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
        return 2;
    }
    if (c0 <= 0xEFu) {
        if (s.len < 3u) {
            return 0;
        }
        unsigned c1 = p[1];
        unsigned c2 = p[2];
        if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u) {
            return 0;
        }
        uint32_t cp = ((uint32_t)(c0 & 0x0Fu) << 12) |
                      ((uint32_t)(c1 & 0x3Fu) << 6) |
                      (uint32_t)(c2 & 0x3Fu);
        if (cp < WUI_TK_UTF8_3BYTE_MIN ||
            (cp >= WUI_TK_UTF8_SURROGATE_LO && cp <= WUI_TK_UTF8_SURROGATE_HI)) {
            return 0;
        }
        *out_cp = cp;
        return 3;
    }
    if (s.len < 4u) {
        return 0;
    }
    unsigned c1 = p[1];
    unsigned c2 = p[2];
    unsigned c3 = p[3];
    if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u || (c3 & 0xC0u) != 0x80u) {
        return 0;
    }
    uint32_t cp = ((uint32_t)(c0 & 0x07u) << 18) |
                  ((uint32_t)(c1 & 0x3Fu) << 12) |
                  ((uint32_t)(c2 & 0x3Fu) << 6) |
                  (uint32_t)(c3 & 0x3Fu);
    if (cp < 0x10000u || cp > 0x10FFFFu) {
        return 0;
    }
    *out_cp = cp;
    return 4;
}

int wui_tk_utf8_encode(uint32_t cp, char out[WUI_TK_UTF8_MAX_BYTES]) {
    if (!out) {
        return 0;
    }
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        cp = 0xFFFDu;
    }
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

static inline uint64_t outside_bytes(uint64_t word, uint64_t limit) {
    uint64_t subject = word | WUI_TK_BYTE_HIGH;
    uint64_t below = ~(subject - UINT64_C(0x20) * WUI_TK_BYTE_ONES) & WUI_TK_BYTE_HIGH;
    uint64_t above = (subject - limit) & WUI_TK_BYTE_HIGH;
    return below | above | (word & WUI_TK_BYTE_HIGH);
}

size_t wui_tk_utf8_printable_span(wui_tk_str s, unsigned char hi) {
    if (wui_tk_str_is_empty(s) || hi <= 0x20u) {
        return 0;
    }
    size_t i = 0;
    if (hi <= 0x80u) {
        uint64_t limit = (uint64_t)hi * WUI_TK_BYTE_ONES;
        for (; i + sizeof(uint64_t) <= s.len; i += sizeof(uint64_t)) {
            uint64_t word = 0;
            memcpy(&word, s.data + i, sizeof(word));
            if (outside_bytes(word, limit) == 0) {
                continue;
            }
            for (size_t k = 0; k < sizeof(uint64_t); k++) {
                unsigned char c = (unsigned char)s.data[i + k];
                if (c < 0x20u || c >= hi) {
                    return i + k;
                }
            }
        }
    }
    for (; i < s.len; i++) {
        unsigned char c = (unsigned char)s.data[i];
        if (c < 0x20u || c >= hi) {
            return i;
        }
    }
    return s.len;
}

size_t wui_tk_utf8_sanitize(char *dst, size_t cap, wui_tk_str src) {
    if (!dst || cap == 0) {
        return 0;
    }
    if (wui_tk_str_is_empty(src)) {
        dst[0] = '\0';
        return 0;
    }
    size_t out_len = 0;
    size_t off = 0;
    while (off < src.len && out_len + 1u < cap) {
        uint32_t cp = 0;
        wui_tk_str sub = wui_tk_str_from(src.data + off, src.len - off);
        int n = wui_tk_utf8_decode_one(sub, &cp);
        if (n <= 0 || out_len + (size_t)n >= cap) {
            off++;
            continue;
        }
        memcpy(dst + out_len, src.data + off, (size_t)n);
        out_len += (size_t)n;
        off += (size_t)n;
    }
    dst[out_len] = '\0';
    return out_len;
}

char *wui_tk_utf8_sanitize_dup(wui_tk_str src) {
    size_t cap = src.len + 1u;
    char *dst = (char *)malloc(cap);
    if (!dst) {
        return NULL;
    }
    (void)wui_tk_utf8_sanitize(dst, cap, src);
    return dst;
}

int wui_tk_utf8_cell_width(wui_tk_str s) {
    if (wui_tk_str_is_empty(s)) {
        return 0;
    }
    size_t off = 0;
    int cells = 0;
    while (off < s.len) {
        wui_tk_str rem = wui_tk_str_from(s.data + off, s.len - off);
        size_t span = wui_tk_utf8_printable_span(rem, 0x7Fu);
        if (span > 0) {
            cells += (int)span;
            off += span;
            if (off >= s.len) {
                break;
            }
            rem = wui_tk_str_from(s.data + off, s.len - off);
        }
        uint32_t cp = 0;
        int n = wui_tk_utf8_decode_one(rem, &cp);
        if (n <= 0) {
            cells += 1;
            off += 1;
            continue;
        }
        int w = wui_tk_unicode_width(cp);
        cells += (w < 0) ? 1 : w;
        off += (size_t)n;
    }
    return cells;
}
