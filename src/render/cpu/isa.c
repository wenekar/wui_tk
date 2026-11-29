/* Runtime CPU ISA detection and dispatch resolution. */

#include "render/cpu/isa.h"

#include <pthread.h>
#include <string.h>

static const char *const g_isa_names[] = {
    [WUI_TK_ISA_AUTO] = "auto",
    [WUI_TK_ISA_SCALAR] = "scalar",
    [WUI_TK_ISA_AVX2] = "avx2",
    [WUI_TK_ISA_AVX512] = "avx512",
    [WUI_TK_ISA_NEON] = "neon",
};

static pthread_once_t g_best_once = PTHREAD_ONCE_INIT;
static int g_best_level = WUI_TK_ISA_SCALAR;

static void detect_best(void) {
#if defined(WUI_TK_KERNEL_X86)
    __builtin_cpu_init();
    if (__builtin_cpu_supports("x86-64-v4")) {
        g_best_level = WUI_TK_ISA_AVX512;
    } else if (__builtin_cpu_supports("x86-64-v3")) {
        g_best_level = WUI_TK_ISA_AVX2;
    } else {
        g_best_level = WUI_TK_ISA_SCALAR;
    }
#elif defined(WUI_TK_KERNEL_NEON)
    g_best_level = WUI_TK_ISA_NEON;
#else
    g_best_level = WUI_TK_ISA_SCALAR;
#endif
}

int wui_tk_render_isa_best(void) {
    pthread_once(&g_best_once, detect_best);
    return g_best_level;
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
