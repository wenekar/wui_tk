/* Safe length-delimited string and byte slice operations for wui_tk. */

#include "wui_tk/str.h"

#include "base/hash.h"

static bool is_ascii_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

static unsigned char to_ascii_lower(unsigned char c) {
    if (c >= 'A' && c <= 'Z') {
        return (unsigned char)(c + ('a' - 'A'));
    }
    return c;
}

bool wui_tk_str_is_empty(wui_tk_str s) {
    return s.len == 0 || s.data == NULL;
}

bool wui_tk_str_eq(wui_tk_str a, wui_tk_str b) {
    bool empty_a = wui_tk_str_is_empty(a);
    bool empty_b = wui_tk_str_is_empty(b);
    if (empty_a || empty_b) {
        return empty_a && empty_b;
    }
    if (a.len != b.len) {
        return false;
    }
    return memcmp(a.data, b.data, a.len) == 0;
}

bool wui_tk_str_eq_ignore_case(wui_tk_str a, wui_tk_str b) {
    bool empty_a = wui_tk_str_is_empty(a);
    bool empty_b = wui_tk_str_is_empty(b);
    if (empty_a || empty_b) {
        return empty_a && empty_b;
    }
    if (a.len != b.len) {
        return false;
    }
    for (size_t i = 0; i < a.len; i++) {
        if (to_ascii_lower((unsigned char)a.data[i]) != to_ascii_lower((unsigned char)b.data[i])) {
            return false;
        }
    }
    return true;
}

int wui_tk_str_cmp(wui_tk_str a, wui_tk_str b) {
    size_t len_a = wui_tk_str_is_empty(a) ? 0u : a.len;
    size_t len_b = wui_tk_str_is_empty(b) ? 0u : b.len;
    size_t min_len = len_a < len_b ? len_a : len_b;
    if (min_len > 0) {
        int cmp = memcmp(a.data, b.data, min_len);
        if (cmp != 0) {
            return cmp < 0 ? -1 : 1;
        }
    }
    if (len_a < len_b) {
        return -1;
    }
    if (len_a > len_b) {
        return 1;
    }
    return 0;
}

bool wui_tk_str_starts_with(wui_tk_str s, wui_tk_str prefix) {
    if (wui_tk_str_is_empty(prefix)) {
        return true;
    }
    if (wui_tk_str_is_empty(s) || s.len < prefix.len) {
        return false;
    }
    return memcmp(s.data, prefix.data, prefix.len) == 0;
}

bool wui_tk_str_ends_with(wui_tk_str s, wui_tk_str suffix) {
    if (wui_tk_str_is_empty(suffix)) {
        return true;
    }
    if (wui_tk_str_is_empty(s) || s.len < suffix.len) {
        return false;
    }
    return memcmp(s.data + (s.len - suffix.len), suffix.data, suffix.len) == 0;
}

wui_tk_str wui_tk_str_slice(wui_tk_str s, size_t start, size_t end) {
    if (wui_tk_str_is_empty(s) || start >= s.len) {
        return wui_tk_str_from(NULL, 0);
    }
    if (end > s.len) {
        end = s.len;
    }
    if (start >= end) {
        return wui_tk_str_from(NULL, 0);
    }
    return wui_tk_str_from(s.data + start, end - start);
}

wui_tk_str wui_tk_str_trim(wui_tk_str s) {
    if (wui_tk_str_is_empty(s)) {
        return wui_tk_str_from(NULL, 0);
    }
    size_t start = 0;
    size_t end = s.len;
    while (start < end && is_ascii_space((unsigned char)s.data[start])) {
        start++;
    }
    while (end > start && is_ascii_space((unsigned char)s.data[end - 1])) {
        end--;
    }
    if (start == end) {
        return wui_tk_str_from(NULL, 0);
    }
    return wui_tk_str_from(s.data + start, end - start);
}

bool wui_tk_str_find_char(wui_tk_str s, char ch, size_t *out_index) {
    if (wui_tk_str_is_empty(s)) {
        return false;
    }
    const void *found = memchr(s.data, (unsigned char)ch, s.len);
    if (!found) {
        return false;
    }
    if (out_index) {
        *out_index = (size_t)((const char *)found - s.data);
    }
    return true;
}

bool wui_tk_str_find(wui_tk_str haystack, wui_tk_str needle, size_t *out_index) {
    if (wui_tk_str_is_empty(needle)) {
        if (out_index) {
            *out_index = 0;
        }
        return true;
    }
    if (wui_tk_str_is_empty(haystack) || needle.len > haystack.len) {
        return false;
    }
    size_t limit = haystack.len - needle.len;
    for (size_t i = 0; i <= limit; i++) {
        if (haystack.data[i] == needle.data[0] &&
            memcmp(haystack.data + i, needle.data, needle.len) == 0) {
            if (out_index) {
                *out_index = i;
            }
            return true;
        }
    }
    return false;
}

uint64_t wui_tk_str_hash64(wui_tk_str s) {
    return wui_tk_str_hash64_seed(s, WUI_TK_FNV1A64_BASIS);
}

uint64_t wui_tk_str_hash64_seed(wui_tk_str s, uint64_t seed) {
    if (wui_tk_str_is_empty(s)) {
        return seed;
    }
    return wui_tk_fnv1a64_bytes((const uint8_t *)s.data, s.len, seed);
}

wui_tk_id wui_tk_id_hash_str(wui_tk_str s, wui_tk_id seed) {
    uint64_t h = seed == 0 ? WUI_TK_FNV1A64_BASIS : seed;
    if (!wui_tk_str_is_empty(s)) {
        h = wui_tk_fnv1a64_bytes((const uint8_t *)s.data, s.len, h);
    }
    return h == 0 ? 1u : h;
}

wui_tk_id wui_tk_id_hash_i64(int64_t value, wui_tk_id seed) {
    uint64_t bits = (uint64_t)value;
    uint64_t h = seed == 0 ? WUI_TK_FNV1A64_BASIS : seed;
    for (int i = 0; i < 8; i++) {
        h ^= (bits >> (i * 8)) & 0xFFu;
        h *= WUI_TK_FNV1A64_PRIME;
    }
    return h == 0 ? 1u : h;
}

bool wui_tk_bytes_is_empty(wui_tk_bytes b) {
    return b.len == 0 || b.data == NULL;
}

bool wui_tk_bytes_eq(wui_tk_bytes a, wui_tk_bytes b) {
    bool empty_a = wui_tk_bytes_is_empty(a);
    bool empty_b = wui_tk_bytes_is_empty(b);
    if (empty_a || empty_b) {
        return empty_a && empty_b;
    }
    if (a.len != b.len) {
        return false;
    }
    return memcmp(a.data, b.data, a.len) == 0;
}

wui_tk_bytes wui_tk_bytes_slice(wui_tk_bytes b, size_t start, size_t end) {
    if (wui_tk_bytes_is_empty(b) || start >= b.len) {
        return wui_tk_bytes_from(NULL, 0);
    }
    if (end > b.len) {
        end = b.len;
    }
    if (start >= end) {
        return wui_tk_bytes_from(NULL, 0);
    }
    return wui_tk_bytes_from(b.data + start, end - start);
}

uint64_t wui_tk_bytes_hash64(wui_tk_bytes b) {
    if (wui_tk_bytes_is_empty(b)) {
        return WUI_TK_FNV1A64_BASIS;
    }
    return wui_tk_fnv1a64_bytes(b.data, b.len, WUI_TK_FNV1A64_BASIS);
}

bool wui_tk_str_url_scheme_allowed(const char *url) {
    static const wui_tk_str schemes[] = {
        { "http://", 7u },
        { "https://", 8u },
        { "ftp://", 6u },
        { "mailto:", 7u },
    };
    if (!url || url[0] == '-') {
        return false;
    }
    wui_tk_str s = wui_tk_cstr(url);
    for (size_t i = 0; i < sizeof(schemes) / sizeof(schemes[0]); i++) {
        if (s.len >= schemes[i].len &&
            wui_tk_str_eq_ignore_case(wui_tk_str_slice(s, 0u, schemes[i].len),
                                      schemes[i])) {
            return true;
        }
    }
    return false;
}
