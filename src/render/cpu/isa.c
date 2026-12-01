/* Runtime CPU ISA detection and dispatch resolution. */

#include "render/cpu/isa.h"

#if defined(WUI_TK_KERNEL_X86)
#  ifdef _WIN32
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#  else
#    include <pthread.h>
#  endif
#endif

static const char *const g_isa_names[] = {
    [WUI_TK_ISA_AUTO] = "auto",
    [WUI_TK_ISA_SCALAR] = "scalar",
    [WUI_TK_ISA_AVX2] = "avx2",
    [WUI_TK_ISA_AVX512] = "avx512",
    [WUI_TK_ISA_NEON] = "neon",
};

#if defined(WUI_TK_KERNEL_X86)
static int g_best_level = WUI_TK_ISA_SCALAR;

static void detect_best(void) {
    __builtin_cpu_init();
    if (__builtin_cpu_supports("x86-64-v4")) {
        g_best_level = WUI_TK_ISA_AVX512;
    } else if (__builtin_cpu_supports("x86-64-v3")) {
        g_best_level = WUI_TK_ISA_AVX2;
    }
}

#ifdef _WIN32
static BOOL CALLBACK detect_best_once(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once;
    (void)param;
    (void)context;
    detect_best();
    return TRUE;
}
#endif
#endif

int wui_tk_render_isa_best(void) {
#if defined(WUI_TK_KERNEL_X86)
#  ifdef _WIN32
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, detect_best_once, NULL, NULL);
#  else
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, detect_best);
#  endif
    return g_best_level;
#elif defined(WUI_TK_KERNEL_NEON)
    return WUI_TK_ISA_NEON;
#else
    return WUI_TK_ISA_SCALAR;
#endif
}

static int isa_rank(int isa) {
    switch (isa) {
    case WUI_TK_ISA_SCALAR:
        return 0;
#if defined(WUI_TK_KERNEL_X86)
    case WUI_TK_ISA_AVX2:
        return 1;
    case WUI_TK_ISA_AVX512:
        return 2;
#elif defined(WUI_TK_KERNEL_NEON)
    case WUI_TK_ISA_NEON:
        return 1;
#endif
    default:
        return -1;
    }
}

int wui_tk_render_isa_resolve(int requested) {
    int best = wui_tk_render_isa_best();
    if (requested == WUI_TK_ISA_AUTO) {
        return best;
    }
    int rank = isa_rank(requested);
    if (rank < 0 || rank > isa_rank(best)) {
        return best;
    }
    return requested;
}

wui_tk_str wui_tk_render_isa_name(int isa) {
    if (isa < WUI_TK_ISA_AUTO || isa > WUI_TK_ISA_NEON) {
        return WUI_TK_LIT("unknown");
    }
    return wui_tk_cstr(g_isa_names[isa]);
}
