/* Internal 64-bit hashing implementations. */

#include "wui_tk/str.h"

uint64_t wui_tk_fnv1a64_bytes(const uint8_t *data, size_t len, uint64_t seed) {
    uint64_t h = seed;
    if (len == 0 || !data) {
        return h;
    }
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)data[i];
        h *= WUI_TK_FNV1A64_PRIME;
    }
    return h;
}

uint64_t wui_tk_mix64(uint64_t x) {
    x ^= x >> 30;
    x *= UINT64_C(0xBF58476D1CE4E5B9);
    x ^= x >> 27;
    x *= UINT64_C(0x94D049BB133111EB);
    return x ^ (x >> 31);
}
