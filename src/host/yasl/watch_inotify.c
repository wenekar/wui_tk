/* Linux inotify backend for wui_tk_fs_watch on yasl_loop. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include "host/yasl/watch_internal.h"

#include <errno.h>

#if defined(WUI_TK_ENABLE_YASL) && defined(__linux__)

#include <yasl/yasl.h>

#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>

struct inotify_backend {
    int fd;
    int watch_id;
    int wd;
    char *path;
};

static char *dup_cstr(const char *s) {
    size_t len = strlen(s);
    char *copy = malloc(len + 1u);
    if (copy) {
        memcpy(copy, s, len + 1u);
    }
    return copy;
}

static unsigned event_bits(uint32_t mask) {
    unsigned events = 0u;
    if (mask & IN_CREATE) {
        events |= WUI_TK_FS_WATCH_CREATED;
    }
    if (mask & (IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB)) {
        events |= WUI_TK_FS_WATCH_MODIFIED;
    }
    if (mask & (IN_DELETE | IN_DELETE_SELF)) {
        events |= WUI_TK_FS_WATCH_DELETED;
    }
    if (mask & (IN_MOVED_FROM | IN_MOVE_SELF)) {
        events |= WUI_TK_FS_WATCH_MOVED_FROM;
    }
    if (mask & IN_MOVED_TO) {
        events |= WUI_TK_FS_WATCH_MOVED_TO;
    }
    return events;
}

static void on_ready(void *userdata, int fd, short revents) {
    struct wui_tk_fs_watch *watch = userdata;
    struct inotify_backend *backend = watch->platform;
    (void)revents;
    _Alignas(struct inotify_event) char buffer[65536];
    char path[PATH_MAX];
    for (;;) {
        ssize_t length = read(fd, buffer, sizeof(buffer));
        if (length < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (length == 0) {
            break;
        }
        const char *end = buffer + length;
        for (const char *cursor = buffer;
             (size_t)(end - cursor) >= sizeof(struct inotify_event);) {
            struct inotify_event event;
            memcpy(&event, cursor, sizeof(event));
            const char *name_ptr = cursor + sizeof(event);
            size_t rem = (size_t)(end - name_ptr);
            if (event.len > rem) {
                break;
            }
            cursor = name_ptr + event.len;
            size_t name_len = event.len ? strnlen(name_ptr, event.len) : 0u;
            int written = name_len > 0u
                ? snprintf(path, sizeof(path), "%s/%.*s", backend->path, (int)name_len, name_ptr)
                : snprintf(path, sizeof(path), "%s", backend->path);
            if (written < 0 || (size_t)written >= sizeof(path)) {
                continue;
            }
            wui_tk_fs_watch_report(watch, path, event_bits(event.mask));
        }
    }
    wui_tk_fs_watch_flush(watch);
}

int wui_tk_fs_watch_platform_open(struct wui_tk_fs_watch *watch) {
    struct inotify_backend *backend = calloc(1u, sizeof(*backend));
    if (!backend) {
        return -1;
    }
    backend->wd = -1;
    backend->fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (backend->fd < 0) {
        free(backend);
        return -1;
    }
    backend->watch_id = yasl_loop_add_fd(watch->loop, backend->fd, POLLIN, on_ready, watch);
    if (backend->watch_id <= 0) {
        int error = errno;
        close(backend->fd);
        free(backend);
        errno = error;
        return -1;
    }
    watch->platform = backend;
    return 0;
}

int wui_tk_fs_watch_platform_add(struct wui_tk_fs_watch *watch, const char *path, bool directory) {
    struct inotify_backend *backend = watch->platform;
    uint32_t mask = IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF |
                    IN_MOVED_FROM | IN_MOVED_TO;
    if (directory) {
        mask |= IN_CREATE | IN_DELETE;
    }
    backend->wd = inotify_add_watch(backend->fd, path, mask);
    if (backend->wd < 0) {
        return -1;
    }
    backend->path = dup_cstr(path);
    if (!backend->path) {
        int error = errno;
        inotify_rm_watch(backend->fd, backend->wd);
        backend->wd = -1;
        errno = error;
        return -1;
    }
    return 0;
}

void wui_tk_fs_watch_platform_close(struct wui_tk_fs_watch *watch) {
    struct inotify_backend *backend = watch->platform;
    if (!backend) {
        return;
    }
    yasl_loop_del_fd(watch->loop, backend->watch_id);
    if (backend->wd >= 0) {
        inotify_rm_watch(backend->fd, backend->wd);
    }
    close(backend->fd);
    free(backend->path);
    free(backend);
    watch->platform = NULL;
}

#else

int wui_tk_fs_watch_platform_open(struct wui_tk_fs_watch *watch) {
    (void)watch;
    errno = ENOTSUP;
    return -1;
}

int wui_tk_fs_watch_platform_add(struct wui_tk_fs_watch *watch, const char *path, bool directory) {
    (void)watch;
    (void)path;
    (void)directory;
    errno = ENOTSUP;
    return -1;
}

void wui_tk_fs_watch_platform_close(struct wui_tk_fs_watch *watch) {
    (void)watch;
}

#endif
