/* Common file and directory watch lifecycle and event coalescing for YASL loop. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include "host/yasl/watch_internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#if defined(WUI_TK_ENABLE_YASL) && !defined(_WIN32)

#include <sys/stat.h>

static char *dup_cstr(const char *s) {
    size_t len = strlen(s);
    char *copy = malloc(len + 1u);
    if (copy) {
        memcpy(copy, s, len + 1u);
    }
    return copy;
}

static void free_changes(struct wui_tk_fs_watch *watch) {
    for (size_t i = 0; i < watch->change_count; i++) {
        free(watch->changes[i].path);
    }
    watch->change_count = 0u;
}

static void free_watch(struct wui_tk_fs_watch *watch) {
    free_changes(watch);
    free(watch->changes);
    free(watch);
}

void wui_tk_fs_watch_report(struct wui_tk_fs_watch *watch, const char *path, unsigned events) {
    if (!events) {
        return;
    }
    for (size_t i = 0; i < watch->change_count; i++) {
        if (strcmp(watch->changes[i].path, path) == 0) {
            watch->changes[i].events |= events;
            return;
        }
    }
    if (watch->change_count == watch->change_capacity) {
        size_t capacity = watch->change_capacity ? watch->change_capacity * 2u : 8u;
        struct wui_tk_fs_watch_change *grown =
            realloc(watch->changes, capacity * sizeof(*grown));
        if (!grown) {
            return;
        }
        watch->changes = grown;
        watch->change_capacity = capacity;
    }
    char *copy = dup_cstr(path);
    if (!copy) {
        return;
    }
    watch->changes[watch->change_count++] = (struct wui_tk_fs_watch_change){
        .path = copy,
        .events = events,
    };
}

void wui_tk_fs_watch_flush(struct wui_tk_fs_watch *watch) {
    watch->delivering = true;
    size_t i = 0u;
    for (; i < watch->change_count; i++) {
        char *path = watch->changes[i].path;
        unsigned events = watch->changes[i].events;
        watch->changes[i] = (struct wui_tk_fs_watch_change){0};
        if (!watch->removed) {
            watch->callback(watch->context, path, events);
        }
        free(path);
        if (watch->removed) {
            break;
        }
    }
    for (; i < watch->change_count; i++) {
        free(watch->changes[i].path);
    }
    watch->change_count = 0u;
    watch->delivering = false;
    if (watch->removed) {
        free_watch(watch);
    }
}

bool wui_tk_fs_watch_removed(const struct wui_tk_fs_watch *watch) {
    return watch->removed;
}

struct wui_tk_fs_watch *wui_tk_fs_watch_add(
    struct yasl_loop *loop,
    const char *path,
    wui_tk_fs_watch_fn callback,
    void *context) {
    if (!loop || !path || !path[0] || !callback) {
        errno = EINVAL;
        return NULL;
    }
    struct stat info;
    if (stat(path, &info) < 0) {
        return NULL;
    }
    struct wui_tk_fs_watch *watch = calloc(1u, sizeof(*watch));
    if (!watch) {
        return NULL;
    }
    watch->loop = loop;
    watch->callback = callback;
    watch->context = context;
    int error = 0;
    if (wui_tk_fs_watch_platform_open(watch) < 0) {
        error = errno;
    } else if (wui_tk_fs_watch_platform_add(watch, path, S_ISDIR(info.st_mode)) < 0) {
        error = errno;
    }
    if (error) {
        wui_tk_fs_watch_remove(watch);
        errno = error;
        return NULL;
    }
    return watch;
}

void wui_tk_fs_watch_remove(struct wui_tk_fs_watch *watch) {
    if (!watch || watch->removed) {
        return;
    }
    watch->removed = true;
    wui_tk_fs_watch_platform_close(watch);
    if (!watch->delivering) {
        free_watch(watch);
    }
}

#else

void wui_tk_fs_watch_report(struct wui_tk_fs_watch *watch, const char *path, unsigned events) {
    (void)watch; (void)path; (void)events;
}
void wui_tk_fs_watch_flush(struct wui_tk_fs_watch *watch) { (void)watch; }
bool wui_tk_fs_watch_removed(const struct wui_tk_fs_watch *watch) {
    return watch ? watch->removed : true;
}
struct wui_tk_fs_watch *wui_tk_fs_watch_add(
    struct yasl_loop *loop, const char *path, wui_tk_fs_watch_fn callback, void *context) {
    (void)loop; (void)path; (void)callback; (void)context;
    errno = ENOSYS;
    return NULL;
}
void wui_tk_fs_watch_remove(struct wui_tk_fs_watch *watch) { (void)watch; }

#endif
