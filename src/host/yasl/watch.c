/* Common file and directory watch lifecycle and event coalescing for YASL loop. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include "host/yasl/watch_internal.h"
#include "wui_tk/desktop.h"

#include <errno.h>
#include <stdint.h>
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

static uint64_t hash_cstr(const char *s) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)*p;
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static bool watch_hash_rehash(struct wui_tk_fs_watch *watch, size_t new_cap) {
    if (new_cap == 0u || new_cap > SIZE_MAX / sizeof(*watch->hash_slots)) {
        return false;
    }
    size_t *slots = calloc(new_cap, sizeof(*slots));
    if (!slots) {
        return false;
    }
    size_t mask = new_cap - 1u;
    for (size_t i = 0u; i < watch->change_count; i++) {
        size_t pos = (size_t)hash_cstr(watch->changes[i].path) & mask;
        while (slots[pos] != 0u) {
            pos = (pos + 1u) & mask;
        }
        slots[pos] = i + 1u;
    }
    free(watch->hash_slots);
    watch->hash_slots = slots;
    watch->hash_cap = new_cap;
    return true;
}

static void free_changes(struct wui_tk_fs_watch *watch) {
    for (size_t i = 0; i < watch->change_count; i++) {
        free(watch->changes[i].path);
    }
    watch->change_count = 0u;
    if (watch->hash_slots) {
        memset(watch->hash_slots, 0, watch->hash_cap * sizeof(*watch->hash_slots));
    }
}

static void free_watch(struct wui_tk_fs_watch *watch) {
    free_changes(watch);
    free(watch->changes);
    free(watch->hash_slots);
    free(watch);
}

void wui_tk_fs_watch_report(struct wui_tk_fs_watch *watch, const char *path, unsigned events) {
    if (!watch || !path || !events) {
        return;
    }
    if (watch->basename) {
        const char *name = strrchr(path, '/');
        if (strcmp(name ? name + 1 : path, watch->basename) != 0) return;
    }
    uint64_t h = hash_cstr(path);
    if (watch->hash_slots && watch->hash_cap > 0u) {
        size_t mask = watch->hash_cap - 1u;
        size_t pos = (size_t)h & mask;
        while (watch->hash_slots[pos] != 0u) {
            size_t idx = watch->hash_slots[pos] - 1u;
            if (strcmp(watch->changes[idx].path, path) == 0) {
                watch->changes[idx].events |= events;
                return;
            }
            pos = (pos + 1u) & mask;
        }
    } else {
        for (size_t i = 0; i < watch->change_count; i++) {
            if (strcmp(watch->changes[i].path, path) == 0) {
                watch->changes[i].events |= events;
                return;
            }
        }
    }
    if (watch->change_count == watch->change_capacity) {
        if (watch->change_capacity > SIZE_MAX / 2u) {
            return;
        }
        size_t capacity = watch->change_capacity ? watch->change_capacity * 2u : 8u;
        if (capacity > SIZE_MAX / sizeof(*watch->changes)) {
            return;
        }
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
    size_t idx = watch->change_count++;
    watch->changes[idx] = (struct wui_tk_fs_watch_change){
        .path = copy,
        .events = events,
    };
    if (watch->change_count > SIZE_MAX / 2u || watch->change_count * 2u >= watch->hash_cap) {
        bool rehashed = false;
        if (watch->change_count <= SIZE_MAX / 2u) {
            size_t next_cap = watch->hash_cap ? watch->hash_cap : 16u;
            while (next_cap <= watch->change_count * 2u && next_cap <= SIZE_MAX / 2u) {
                next_cap *= 2u;
            }
            if (next_cap > watch->change_count) {
                rehashed = watch_hash_rehash(watch, next_cap);
            }
        }
        if (!rehashed) {
            /* Fall back to linear dedup on OOM rather than leaving hash_slots stale or full. */
            free(watch->hash_slots);
            watch->hash_slots = NULL;
            watch->hash_cap = 0u;
        }
    } else if (watch->hash_slots) {
        size_t mask = watch->hash_cap - 1u;
        size_t pos = (size_t)h & mask;
        while (watch->hash_slots[pos] != 0u) {
            pos = (pos + 1u) & mask;
        }
        watch->hash_slots[pos] = idx + 1u;
    }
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
    if (watch->hash_slots) {
        memset(watch->hash_slots, 0, watch->hash_cap * sizeof(*watch->hash_slots));
    }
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

struct wui_tk_fs_watch *wui_tk_yasl_watch_desktop_theme(
    struct yasl_loop *loop, wui_tk_fs_watch_fn callback, void *context) {
#if defined(WUI_TK_ENABLE_YASL) && defined(__linux__)
    if (!loop || !callback) {
        errno = EINVAL;
        return NULL;
    }
    char path[WUI_TK_APP_IDENTITY_PATH_MAX];
    if (!wui_tk_path_xdg_config_path(path, sizeof(path), WUI_TK_DESKTOP_PATH)) {
        errno = EINVAL;
        return NULL;
    }
    if (!wui_tk_path_mkdir_parents(path)) return NULL;
    /* An atomic rename replaces the watched inode. Watch the directory and
     * exclude the publisher's temporary file before coalescing changes. */
    *strrchr(path, '/') = '\0';
    struct wui_tk_fs_watch *watch = wui_tk_fs_watch_add(loop, path, callback, context);
    if (watch) watch->basename = strrchr(WUI_TK_DESKTOP_PATH, '/') + 1;
    return watch;
#else
    (void)loop;
    (void)callback;
    (void)context;
    errno = ENOSYS;
    return NULL;
#endif
}
