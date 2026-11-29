/* XDG directory resolution and recursive parent mkdir helpers for wui_tk. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include "wui_tk/platform.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <direct.h>
#else
#  include <sys/stat.h>
#endif

static bool is_abs_path(const char *p) {
    if (!p || !p[0]) {
        return false;
    }
#ifdef _WIN32
    return p[0] == '/' || p[0] == '\\' ||
           (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
            p[1] == ':');
#else
    return p[0] == '/';
#endif
}

static bool xdg_home(char *out, size_t sz, const char *var, const char *suffix) {
    if (!out || sz == 0u) {
        return false;
    }
    const char *base = getenv(var);
    const char *tail = "";
    if (!is_abs_path(base)) {
        base = wui_tk_proc_home_dir();
        if (!base || !base[0]) {
            return false;
        }
        tail = suffix;
    }
    int n = snprintf(out, sz, "%s%s", base, tail);
    return n > 0 && (size_t)n < sz;
}

bool wui_tk_path_xdg_config_home(char *out, size_t sz) {
    return xdg_home(out, sz, "XDG_CONFIG_HOME", "/.config");
}

bool wui_tk_path_xdg_cache_home(char *out, size_t sz) {
    return xdg_home(out, sz, "XDG_CACHE_HOME", "/.cache");
}

bool wui_tk_path_xdg_config_path(char *out, size_t sz, const char *file) {
    if (!file) {
        return false;
    }
    char base[WUI_TK_APP_IDENTITY_PATH_MAX];
    if (!wui_tk_path_xdg_config_home(base, sizeof(base))) {
        return false;
    }
    int n = snprintf(out, sz, "%s/%s", base, file);
    return n > 0 && (size_t)n < sz;
}

static bool mkdir_step(const char *dir) {
#ifdef _WIN32
    return _mkdir(dir) == 0 || errno == EEXIST;
#else
    return mkdir(dir, 0700) == 0 || errno == EEXIST;
#endif
}

bool wui_tk_path_mkdir_parents(const char *path) {
    if (!path) {
        errno = EINVAL;
        return false;
    }
    char dir[4096];
    int n = snprintf(dir, sizeof(dir), "%s", path);
    if (n < 0 || (size_t)n >= sizeof(dir)) {
        errno = ENAMETOOLONG;
        return false;
    }
    char *slash = strrchr(dir, '/');
#ifdef _WIN32
    char *bslash = strrchr(dir, '\\');
    if (bslash && (!slash || bslash > slash)) {
        slash = bslash;
    }
#endif
    if (!slash) {
        return true;
    }
    *slash = '\0';
    if (!dir[0]) {
        return true;
    }
    for (char *p = dir + 1; *p; p++) {
        if (*p == '/'
#ifdef _WIN32
            || *p == '\\'
#endif
        ) {
            char saved = *p;
            *p = '\0';
            bool ok = mkdir_step(dir);
            *p = saved;
            if (!ok) {
                return false;
            }
        }
    }
    return mkdir_step(dir);
}
