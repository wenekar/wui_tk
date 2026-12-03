#ifndef WUI_TK_BASE_COMPILER_H
#define WUI_TK_BASE_COMPILER_H

#include <stdint.h>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
#  include <intrin.h>
#endif

#if defined(__GNUC__) || defined(__clang__)
#  define WUI_TK_EXPECT(condition, expected) __builtin_expect((condition), (expected))
#else
#  define WUI_TK_EXPECT(condition, expected) (condition)
#endif

static inline int wui_tk_trailing_zeros64(uint64_t bits) {
#if defined(__GNUC__) || defined(__clang__)
    return bits ? __builtin_ctzll(bits) : 64;
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
    unsigned long index = 0;
    return _BitScanForward64(&index, bits) ? (int)index : 64;
#else
    int zeros = 0;
    while (bits && !(bits & 1u)) {
        bits >>= 1;
        zeros++;
    }
    return bits ? zeros : 64;
#endif
}

static inline int wui_tk_leading_zeros64(uint64_t bits) {
#if defined(__GNUC__) || defined(__clang__)
    return bits ? __builtin_clzll(bits) : 64;
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
    unsigned long index = 0;
    return _BitScanReverse64(&index, bits) ? 63 - (int)index : 64;
#else
    int zeros = 0;
    while (bits && !(bits & (UINT64_C(1) << 63))) {
        bits <<= 1;
        zeros++;
    }
    return bits ? zeros : 64;
#endif
}

#endif
