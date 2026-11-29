/* Internal 64-bit hashing helpers adapted from wsap-framework. */

#ifndef WUI_TK_BASE_HASH_H
#define WUI_TK_BASE_HASH_H

#include <stddef.h>
#include <stdint.h>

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
uint64_t wui_tk_fnv1a64_bytes(const uint8_t *data, size_t len, uint64_t seed);

/* Mixes a 64-bit integer using SplitMix64 avalanche. */
uint64_t wui_tk_mix64(uint64_t x);

#endif /* WUI_TK_BASE_HASH_H */
