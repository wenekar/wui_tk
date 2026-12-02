/* Shared dynamic Fontconfig loader for wui_tk FreeType font modules. */

#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_GNU_SOURCE)
#  define _GNU_SOURCE
#endif

#include "font/internal/fc_dl.h"

#ifdef WUI_TK_HAVE_FC_DLOPEN

#include <dlfcn.h>
#if defined(__SANITIZE_ADDRESS__)
#  define WUI_TK_FC_ASAN_ACTIVE 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer)
#    define WUI_TK_FC_ASAN_ACTIVE 1
#  endif
#endif

#if defined(__GLIBC__) && !defined(WUI_TK_FC_ASAN_ACTIVE)
#  include <malloc.h>
#endif
#include <pthread.h>
#include <string.h>

static pthread_mutex_t g_fc_ref_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_fc_query_mu = PTHREAD_MUTEX_INITIALIZER;
static wui_tk_fc_api g_fc_api;
static bool g_fc_load_tried = false;
static uint32_t g_fc_refs = 0u;

static bool fc_sym(void *lib, const char *name, void *out_fn) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return false;
    }
    memcpy(out_fn, &sym, sizeof(void *));
    return true;
}

static bool fc_load_locked(void) {
    if (g_fc_api.lib) {
        return true;
    }
    if (g_fc_load_tried) {
        return false;
    }
    g_fc_load_tried = true;

#ifdef __APPLE__
    static const char *const dylibs[] = {
        "libfontconfig.1.dylib",
        "libfontconfig.dylib",
        "/opt/homebrew/lib/libfontconfig.1.dylib",
        "/usr/local/lib/libfontconfig.1.dylib",
        "/opt/local/lib/libfontconfig.1.dylib",
    };
    void *lib = NULL;
    for (size_t i = 0u; i < sizeof(dylibs) / sizeof(dylibs[0]) && !lib; i++) {
        lib = dlopen(dylibs[i], RTLD_LAZY | RTLD_LOCAL);
    }
#else
    void *lib = dlopen("libfontconfig.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) {
        lib = dlopen("libfontconfig.so", RTLD_LAZY | RTLD_LOCAL);
    }
#endif
    if (!lib) {
        return false;
    }

    wui_tk_fc_api api;
    memset(&api, 0, sizeof(api));
    api.lib = lib;
    bool ok = fc_sym(lib, "FcInit", &api.FcInit) &&
              fc_sym(lib, "FcFini", &api.FcFini) &&
              fc_sym(lib, "FcInitLoadConfigAndFonts", &api.FcInitLoadConfigAndFonts) &&
              fc_sym(lib, "FcConfigReference", &api.FcConfigReference) &&
              fc_sym(lib, "FcConfigDestroy", &api.FcConfigDestroy) &&
              fc_sym(lib, "FcConfigAppFontAddDir", &api.FcConfigAppFontAddDir) &&
              fc_sym(lib, "FcConfigAppFontAddFile", &api.FcConfigAppFontAddFile) &&
              fc_sym(lib, "FcConfigGetFonts", &api.FcConfigGetFonts) &&
              fc_sym(lib, "FcPatternCreate", &api.FcPatternCreate) &&
              fc_sym(lib, "FcPatternDestroy", &api.FcPatternDestroy) &&
              fc_sym(lib, "FcNameParse", &api.FcNameParse) &&
              fc_sym(lib, "FcPatternAddString", &api.FcPatternAddString) &&
              fc_sym(lib, "FcPatternAddInteger", &api.FcPatternAddInteger) &&
              fc_sym(lib, "FcPatternAddCharSet", &api.FcPatternAddCharSet) &&
              fc_sym(lib, "FcPatternGetString", &api.FcPatternGetString) &&
              fc_sym(lib, "FcPatternGetInteger", &api.FcPatternGetInteger) &&
              fc_sym(lib, "FcPatternGetCharSet", &api.FcPatternGetCharSet) &&
              fc_sym(lib, "FcConfigSubstitute", &api.FcConfigSubstitute) &&
              fc_sym(lib, "FcDefaultSubstitute", &api.FcDefaultSubstitute) &&
              fc_sym(lib, "FcFontMatch", &api.FcFontMatch) &&
              fc_sym(lib, "FcFontSort", &api.FcFontSort) &&
              fc_sym(lib, "FcFontList", &api.FcFontList) &&
              fc_sym(lib, "FcFontSetDestroy", &api.FcFontSetDestroy) &&
              fc_sym(lib, "FcObjectSetCreate", &api.FcObjectSetCreate) &&
              fc_sym(lib, "FcObjectSetAdd", &api.FcObjectSetAdd) &&
              fc_sym(lib, "FcObjectSetDestroy", &api.FcObjectSetDestroy) &&
              fc_sym(lib, "FcCharSetCreate", &api.FcCharSetCreate) &&
              fc_sym(lib, "FcCharSetDestroy", &api.FcCharSetDestroy) &&
              fc_sym(lib, "FcCharSetAddChar", &api.FcCharSetAddChar) &&
              fc_sym(lib, "FcCharSetHasChar", &api.FcCharSetHasChar) &&
              fc_sym(lib, "FcCharSetFirstPage", &api.FcCharSetFirstPage) &&
              fc_sym(lib, "FcCharSetNextPage", &api.FcCharSetNextPage);
    if (!ok) {
        dlclose(lib);
        return false;
    }
    fc_sym(lib, "FcPatternGetBool", &api.FcPatternGetBool);
    fc_sym(lib, "FcFreeTypeQuery", &api.FcFreeTypeQuery);
    g_fc_api = api;
    return true;
}

const wui_tk_fc_api *wui_tk_fc_get(void) {
    pthread_mutex_lock(&g_fc_ref_mu);
    const wui_tk_fc_api *api = (g_fc_refs > 0u && g_fc_api.lib) ? &g_fc_api : NULL;
    pthread_mutex_unlock(&g_fc_ref_mu);
    return api;
}

bool wui_tk_fc_retain(void) {
    pthread_mutex_lock(&g_fc_ref_mu);
    if (!fc_load_locked()) {
        pthread_mutex_unlock(&g_fc_ref_mu);
        return false;
    }
    /* fontconfig 2.18 takes a reference on its current configuration for every FcInit()
     * call and drops one per FcFini(), so only the first retain initializes; the last
     * release calls FcFini() once. */
    bool ok = g_fc_refs > 0u || g_fc_api.FcInit() != WUI_TK_FC_FALSE;
    if (ok) {
        g_fc_refs++;
    } else if (g_fc_refs == 0u && g_fc_api.lib) {
        void *lib = g_fc_api.lib;
        memset(&g_fc_api, 0, sizeof(g_fc_api));
        g_fc_load_tried = false;
        dlclose(lib);
    }
    pthread_mutex_unlock(&g_fc_ref_mu);
    return ok;
}

void wui_tk_fc_release_ref(void) {
    pthread_mutex_lock(&g_fc_ref_mu);
    if (g_fc_api.lib && g_fc_refs > 0u) {
        g_fc_refs--;
        if (g_fc_refs == 0u) {
            if (g_fc_api.FcFini) {
                g_fc_api.FcFini();
            }
            void *lib = g_fc_api.lib;
            memset(&g_fc_api, 0, sizeof(g_fc_api));
            g_fc_load_tried = false;
            dlclose(lib);
#if defined(__GLIBC__) && !defined(WUI_TK_FC_ASAN_ACTIVE)
            (void)malloc_trim(0);
#endif
        }
    }
    pthread_mutex_unlock(&g_fc_ref_mu);
}

FcConfig *wui_tk_fc_acquire_config(void) {
    if (!wui_tk_fc_retain()) {
        return NULL;
    }
    /* Reuse the configuration loaded by FcInit() instead of parsing Fontconfig XML twice. */
    pthread_mutex_lock(&g_fc_query_mu);
    FcConfig *cfg = g_fc_api.FcConfigReference(NULL);
    pthread_mutex_unlock(&g_fc_query_mu);
    if (!cfg) {
        wui_tk_fc_release_ref();
        return NULL;
    }
    return cfg;
}

void wui_tk_fc_release_config(FcConfig *cfg) {
    if (!cfg) {
        return;
    }
    if (g_fc_api.lib && g_fc_api.FcConfigDestroy) {
        pthread_mutex_lock(&g_fc_query_mu);
        g_fc_api.FcConfigDestroy(cfg);
        pthread_mutex_unlock(&g_fc_query_mu);
    }
    wui_tk_fc_release_ref();
}

void wui_tk_fc_query_lock(void) {
    pthread_mutex_lock(&g_fc_query_mu);
}

void wui_tk_fc_query_unlock(void) {
    pthread_mutex_unlock(&g_fc_query_mu);
}

#else

/* Empty translation unit guard for strict ISO C17. */
typedef int wui_tk_fc_dl_unused_t;

#endif /* WUI_TK_HAVE_FC_DLOPEN */
