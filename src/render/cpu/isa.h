/* Internal SIMD target attribute and runtime ISA detection helpers. */

#ifndef WUI_TK_RENDER_CPU_ISA_H
#define WUI_TK_RENDER_CPU_ISA_H

#include "wui_tk/render.h"

#if defined(__GNUC__) || defined(__clang__)
#define WUI_TK_ALWAYS_INLINE __attribute__((always_inline))
#define WUI_TK_NOINLINE __attribute__((noinline))
#else
#define WUI_TK_ALWAYS_INLINE
#define WUI_TK_NOINLINE
#endif

#if defined(__clang__) && ((defined(__apple_build_version__) && __clang_major__ >= 17) || \
    (!defined(__apple_build_version__) && __clang_major__ >= 18 && __clang_major__ <= 21))
#define WUI_TK_EVEX512 ",evex512"
#else
#define WUI_TK_EVEX512 ""
#endif

#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__))
#define WUI_TK_KERNEL_X86 1
#define WUI_TK_TARGET_AVX2 \
    __attribute__((target("avx2,bmi,bmi2,fma,lzcnt,popcnt,movbe,f16c")))
#define WUI_TK_TARGET_AVX512 \
    __attribute__((target("avx2,bmi,bmi2,fma,lzcnt,popcnt,movbe,f16c,avx512f,avx512bw," \
                          "avx512cd,avx512dq,avx512vl" WUI_TK_EVEX512)))
#else
#define WUI_TK_TARGET_AVX2
#define WUI_TK_TARGET_AVX512
#endif

#if defined(__aarch64__)
#define WUI_TK_KERNEL_NEON 1
#endif

#endif /* WUI_TK_RENDER_CPU_ISA_H */
