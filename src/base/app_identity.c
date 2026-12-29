/* Application identity and directory resolution for wui_tk. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#  ifndef _DEFAULT_SOURCE
#    define _DEFAULT_SOURCE
#  endif
#endif

#include "wui_tk/platform.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#  include <sys/stat.h>
#  include <unistd.h>
#endif

#ifdef __APPLE__
#  include <mach-o/dyld.h>
#endif

static const wui_tk_app_identity *g_current_identity;

static bool join_rel(const char *base, const char *rel, char *out, size_t sz) {
    if (!base || !base[0] || !rel || !out || sz == 0u) {
        return false;
    }
    int n = snprintf(out, sz, "%s/%s", base, rel);
    return n > 0 && (size_t)n < sz;
}

static bool exe_dir(char *out, size_t sz) {
#if defined(__linux__)
    char path[WUI_TK_APP_IDENTITY_PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1u);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return false;
    }
    path[n] = '\0';
#elif defined(__APPLE__)
    char path[WUI_TK_APP_IDENTITY_PATH_MAX];
    uint32_t len = (uint32_t)sizeof(path);
    if (_NSGetExecutablePath(path, &len) != 0 || len > sizeof(path)) {
        return false;
    }
#else
    (void)out;
    (void)sz;
    return false;
#endif
#if defined(__linux__) || defined(__APPLE__)
    char *slash = strrchr(path, '/');
    if (!slash || slash == path) {
        return false;
    }
    *slash = '\0';
    int w = snprintf(out, sz, "%s", path);
    return w > 0 && (size_t)w < sz;
#endif
}

static bool installed_data_dir(const char *app_id, char *out, size_t sz) {
#ifndef _WIN32
    char dir[WUI_TK_APP_IDENTITY_PATH_MAX];
    if (!exe_dir(dir, sizeof(dir))) {
        return false;
    }
    char candidate[WUI_TK_APP_IDENTITY_PATH_MAX];
    int n = snprintf(candidate, sizeof(candidate), "%s/../share/%s", dir, app_id);
    if (n <= 0 || (size_t)n >= sizeof(candidate)) {
        return false;
    }
    char *resolved = realpath(candidate, NULL);
    if (!resolved) {
        return false;
    }
    struct stat st;
    bool is_dir = stat(resolved, &st) == 0 && S_ISDIR(st.st_mode);
    n = is_dir ? snprintf(out, sz, "%s", resolved) : -1;
    free(resolved);
    return is_dir && n > 0 && (size_t)n < sz;
#else
    (void)app_id;
    (void)out;
    (void)sz;
    return false;
#endif
}

bool wui_tk_app_identity_init(wui_tk_app_identity *out, const char *app_id) {
    if (!out || !app_id || !app_id[0]) {
        return false;
    }
    *out = (wui_tk_app_identity){0};
    if (strlen(app_id) >= sizeof(out->id)) {
        return false;
    }
    snprintf(out->id, sizeof(out->id), "%s", app_id);
    if (!wui_tk_path_xdg_config_home(out->config_dir, sizeof(out->config_dir)) ||
        !wui_tk_path_xdg_cache_home(out->cache_dir, sizeof(out->cache_dir))) {
        return false;
    }
    size_t len = strlen(out->config_dir);
    int n = snprintf(out->config_dir + len, sizeof(out->config_dir) - len, "/%s",
                     app_id);
    if (n < 0 || (size_t)n >= sizeof(out->config_dir) - len) {
        return false;
    }
    len = strlen(out->cache_dir);
    n = snprintf(out->cache_dir + len, sizeof(out->cache_dir) - len, "/%s",
                 app_id);
    if (n < 0 || (size_t)n >= sizeof(out->cache_dir) - len) {
        return false;
    }
    if (!installed_data_dir(app_id, out->data_dir, sizeof(out->data_dir))) {
#ifdef WUI_TK_DATADIR
        if (!join_rel(WUI_TK_DATADIR, app_id, out->data_dir, sizeof(out->data_dir))) {
            return false;
        }
#endif
    }
    return true;
}

bool wui_tk_app_identity_config_path(
    const wui_tk_app_identity *identity,
    char *out,
    size_t sz,
    const char *rel) {
    return identity && join_rel(identity->config_dir, rel, out, sz);
}

bool wui_tk_app_identity_cache_path(
    const wui_tk_app_identity *identity,
    char *out,
    size_t sz,
    const char *rel) {
    return identity && join_rel(identity->cache_dir, rel, out, sz);
}

bool wui_tk_app_identity_data_path(
    const wui_tk_app_identity *identity,
    char *out,
    size_t sz,
    const char *rel) {
    return identity && join_rel(identity->data_dir, rel, out, sz);
}

void wui_tk_app_identity_set_current(const wui_tk_app_identity *identity) {
    g_current_identity = identity;
}

const wui_tk_app_identity *wui_tk_app_identity_current(void) {
    return g_current_identity;
}
