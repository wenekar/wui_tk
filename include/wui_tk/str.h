/* Borrowed length-delimited string and byte slices for wui_tk.
 * Built-in widget constructors, text setters, and item models accept NUL-terminated UTF-8.
 * Use wui_tk_str when an API takes a byte count or returns a borrowed slice.
 *
 * Contract: A slice with len == 0 is always empty even when data is non-NULL.
 * No wui_tk function reads or dereferences data when len == 0. */

#ifndef WUI_TK_STR_H
#define WUI_TK_STR_H

#include "wui_tk/types.h"

#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Borrowed UTF-8 string slice. Zero-initialized {NULL, 0} represents empty text. */
typedef struct wui_tk_str {
    const char *data;
    size_t len;
} wui_tk_str;

/* Borrowed byte buffer slice. Zero-initialized {NULL, 0} represents an empty buffer. */
typedef struct wui_tk_bytes {
    const uint8_t *data;
    size_t len;
} wui_tk_bytes;

/* Constructs a wui_tk_str from a string literal at compile time. */
#ifdef __cplusplus
#  define WUI_TK_LIT(s) wui_tk_str{ (s), sizeof(s) - 1u }
#else
#  define WUI_TK_LIT(s) ((wui_tk_str){ (s), sizeof(s) - 1u })
#endif

/* Returns a wui_tk_str wrapping a null-terminated C string, or empty when cstr is NULL. */
static inline wui_tk_str wui_tk_cstr(const char *cstr) {
    wui_tk_str out;
    out.data = cstr;
    out.len = cstr != NULL ? strlen(cstr) : 0u;
    return out;
}

/* Returns a wui_tk_str from a pointer and explicit byte length. */
static inline wui_tk_str wui_tk_str_from(const char *data, size_t len) {
    wui_tk_str out;
    out.data = data;
    out.len = len;
    return out;
}

/* Returns a wui_tk_bytes slice from a pointer and explicit byte length. */
static inline wui_tk_bytes wui_tk_bytes_from(const uint8_t *data, size_t len) {
    wui_tk_bytes out;
    out.data = data;
    out.len = len;
    return out;
}

/* Returns true when s has zero length or a NULL data pointer. */
WUI_TK_EXPORT bool wui_tk_str_is_empty(wui_tk_str s);

/* Returns true when a and b contain identical bytes.
 * Never reads data when len == 0. */
WUI_TK_EXPORT bool wui_tk_str_eq(wui_tk_str a, wui_tk_str b);

/* Returns true when a and b match under ASCII case-insensitive comparison.
 * Never reads data when len == 0. */
WUI_TK_EXPORT bool wui_tk_str_eq_ignore_case(wui_tk_str a, wui_tk_str b);

/* Compares a and b lexicographically by unsigned byte value, returning < 0, 0, or > 0.
 * Never reads data when len == 0. */
WUI_TK_EXPORT int wui_tk_str_cmp(wui_tk_str a, wui_tk_str b);

/* Returns true when s starts with prefix. Empty prefix always returns true. */
WUI_TK_EXPORT bool wui_tk_str_starts_with(wui_tk_str s, wui_tk_str prefix);

/* Returns true when s ends with suffix. Empty suffix always returns true. */
WUI_TK_EXPORT bool wui_tk_str_ends_with(wui_tk_str s, wui_tk_str suffix);

/* Returns the subslice [start, end) clamped to s.len.
 * Returns an empty slice when start >= end or start >= s.len. */
WUI_TK_EXPORT wui_tk_str wui_tk_str_slice(wui_tk_str s, size_t start, size_t end);

/* Returns s with leading and trailing ASCII whitespace removed. */
WUI_TK_EXPORT wui_tk_str wui_tk_str_trim(wui_tk_str s);

/* Finds the first occurrence of byte ch in s starting at offset 0.
 * Writes the byte index to out_index when non-NULL and returns true, else false. */
WUI_TK_EXPORT bool wui_tk_str_find_char(wui_tk_str s, char ch, size_t *out_index);

/* Finds the first occurrence of needle in haystack.
 * Writes the byte index to out_index when non-NULL and returns true, else false. */
WUI_TK_EXPORT bool wui_tk_str_find(wui_tk_str haystack, wui_tk_str needle, size_t *out_index);

/* Computes a 64-bit FNV-1a hash of s using the standard offset basis.
 * Never reads data when s.len == 0. */
WUI_TK_EXPORT uint64_t wui_tk_str_hash64(wui_tk_str s);

/* Computes a 64-bit FNV-1a hash of s chained from seed.
 * Never reads data when s.len == 0. */
WUI_TK_EXPORT uint64_t wui_tk_str_hash64_seed(wui_tk_str s, uint64_t seed);

/* Computes a non-zero 64-bit widget identifier from s chained from seed.
 * Passing seed == 0 starts from the default FNV-1a offset basis. */
WUI_TK_EXPORT wui_tk_id wui_tk_id_hash_str(wui_tk_str s, wui_tk_id seed);

/* Computes a non-zero 64-bit widget identifier from a 64-bit integer chained from seed.
 * Passing seed == 0 starts from the default FNV-1a offset basis. */
WUI_TK_EXPORT wui_tk_id wui_tk_id_hash_i64(int64_t value, wui_tk_id seed);

/* Returns true when b has zero length or a NULL data pointer. */
WUI_TK_EXPORT bool wui_tk_bytes_is_empty(wui_tk_bytes b);

/* Returns true when a and b have equal lengths and identical bytes. */
WUI_TK_EXPORT bool wui_tk_bytes_eq(wui_tk_bytes a, wui_tk_bytes b);

/* Returns the byte subslice [start, end) clamped to b.len. */
WUI_TK_EXPORT wui_tk_bytes wui_tk_bytes_slice(wui_tk_bytes b, size_t start, size_t end);

/* Computes a 64-bit hash of b. Never reads data when b.len == 0. */
WUI_TK_EXPORT uint64_t wui_tk_bytes_hash64(wui_tk_bytes b);

#define WUI_TK_HASH64_BASIS UINT64_C(0x9E3779B97F4A7C15)
#define WUI_TK_KNUTH_HASH_MULT UINT32_C(2654435761)
#define WUI_TK_FNV1A64_BASIS UINT64_C(14695981039346656037)
#define WUI_TK_FNV1A64_PRIME UINT64_C(1099511628211)

/* Mixes a 32-bit value into a running 64-bit hash initialized with WUI_TK_HASH64_BASIS. */
static inline uint64_t wui_tk_hash64_step(uint64_t hash, uint32_t value) {
    hash ^= value;
    hash *= WUI_TK_HASH64_BASIS;
    return hash ^ (hash >> 29);
}

/* Finalizes a hash produced by wui_tk_hash64_step(). */
static inline uint64_t wui_tk_hash64_finish(uint64_t hash) {
    hash ^= hash >> 32;
    hash *= UINT64_C(0xD6E8FEB86659FD93);
    hash ^= hash >> 32;
    return hash;
}

/* Hashes len bytes starting from seed using FNV-1a. Never reads data when len == 0. */
WUI_TK_EXPORT uint64_t wui_tk_fnv1a64_bytes(const uint8_t *data, size_t len, uint64_t seed);

/* Mixes a 64-bit integer using SplitMix64 avalanche. */
WUI_TK_EXPORT uint64_t wui_tk_mix64(uint64_t x);

/* Returns true when url uses an allowed scheme (http://, https://, ftp://, mailto:).
 * Rejects NULL pointers and option-like strings beginning with '-'. */
WUI_TK_EXPORT bool wui_tk_str_url_scheme_allowed(const char *url);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_STR_H */
