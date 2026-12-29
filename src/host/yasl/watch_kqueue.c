/* macOS kqueue backend for wui_tk_fs_watch on yasl_loop.
 *
 * EVFILT_VNODE watches the vnode itself; the kqueue fd is registered with the
 * yasl loop as a pollable descriptor (poll(2) works on kqueue fds on macOS).
 *
 * Directory watches get child-level events like inotify by rescanning the
 * directory and diffing against a name snapshot whenever the vnode reports a
 * change. Content modifications inside unchanged files are therefore not
 * reported on a directory watch; watch the file itself for those.
 */

#include "host/yasl/watch_internal.h"

#include <errno.h>

#if defined(WUI_TK_ENABLE_YASL) && defined(__APPLE__)

#include <yasl/yasl.h>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <unistd.h>

struct kqueue_backend {
    int kq_fd;
    int watch_id;
    int vnode_fd;
    char *path;
    bool directory;
    char **names;
    size_t name_count;
    size_t name_cap;
};

static char *dup_cstr(const char *s) {
    size_t len = strlen(s);
    char *copy = malloc(len + 1u);
    if (copy) {
        memcpy(copy, s, len + 1u);
    }
    return copy;
}

static unsigned note_bits(uint32_t fflags) {
    unsigned events = 0u;
    if (fflags & (NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB)) {
        events |= WUI_TK_FS_WATCH_MODIFIED;
    }
    if (fflags & (NOTE_DELETE | NOTE_REVOKE)) {
        events |= WUI_TK_FS_WATCH_DELETED;
    }
    if (fflags & NOTE_RENAME) {
        events |= WUI_TK_FS_WATCH_MOVED_FROM;
    }
    return events;
}

static void snapshot_free(struct kqueue_backend *backend) {
    for (size_t i = 0u; i < backend->name_count; i++) {
        free(backend->names[i]);
    }
    free(backend->names);
    backend->names = NULL;
    backend->name_count = 0u;
    backend->name_cap = 0u;
}

static int cmp_cstr_ptr(const void *a, const void *b) {
    const char *const *sa = (const char *const *)a;
    const char *const *sb = (const char *const *)b;
    return strcmp(*sa, *sb);
}

static bool snapshot_add(struct kqueue_backend *backend, const char *name) {
    if (backend->name_count == backend->name_cap) {
        if (backend->name_cap > SIZE_MAX / 2u) {
            return false;
        }
        size_t cap = backend->name_cap ? backend->name_cap * 2u : 16u;
        if (cap > SIZE_MAX / sizeof(*backend->names)) {
            return false;
        }
        char **grown = realloc(backend->names, cap * sizeof(*grown));
        if (!grown) {
            return false;
        }
        backend->names = grown;
        backend->name_cap = cap;
    }
    char *copy = dup_cstr(name);
    if (!copy) {
        return false;
    }
    backend->names[backend->name_count++] = copy;
    return true;
}

static bool snapshot_read(const char *path, struct kqueue_backend *snapshot) {
    DIR *dir = opendir(path);
    if (!dir) {
        return false;
    }
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            break;
        }
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0 &&
            !snapshot_add(snapshot, entry->d_name)) {
            break;
        }
    }
    int error = errno;
    closedir(dir);
    if (error) {
        snapshot_free(snapshot);
        errno = error;
        return false;
    }
    if (snapshot->name_count > 1u) {
        qsort(snapshot->names, snapshot->name_count, sizeof(*snapshot->names), cmp_cstr_ptr);
    }
    return true;
}

static void report_child_event(struct wui_tk_fs_watch *watch, const char *name, unsigned events) {
    const struct kqueue_backend *backend = watch->platform;
    char child[PATH_MAX];
    int len = snprintf(child, sizeof(child), "%s/%s", backend->path, name);
    if (len >= 0 && (size_t)len < sizeof(child)) {
        wui_tk_fs_watch_report(watch, child, events);
    }
}

/* Rescans the directory and reports created/deleted children via O(N) merge of sorted snapshots. */
static void directory_diff(struct wui_tk_fs_watch *watch) {
    struct kqueue_backend *backend = watch->platform;
    struct kqueue_backend next = {0};
    if (!snapshot_read(backend->path, &next)) {
        return;
    }
    size_t i = 0u;
    size_t j = 0u;
    while (i < backend->name_count && j < next.name_count) {
        int cmp = strcmp(backend->names[i], next.names[j]);
        if (cmp < 0) {
            report_child_event(watch, backend->names[i++], WUI_TK_FS_WATCH_DELETED);
        } else if (cmp > 0) {
            report_child_event(watch, next.names[j++], WUI_TK_FS_WATCH_CREATED);
        } else {
            i++;
            j++;
        }
    }
    while (i < backend->name_count) {
        report_child_event(watch, backend->names[i++], WUI_TK_FS_WATCH_DELETED);
    }
    while (j < next.name_count) {
        report_child_event(watch, next.names[j++], WUI_TK_FS_WATCH_CREATED);
    }
    snapshot_free(backend);
    backend->names = next.names;
    backend->name_count = next.name_count;
    backend->name_cap = next.name_cap;
}

static void on_ready(void *userdata, int fd, short revents) {
    struct wui_tk_fs_watch *watch = userdata;
    struct kqueue_backend *backend = watch->platform;
    (void)revents;
    if (backend->kq_fd != fd) {
        return;
    }
    struct kevent events[16];
    struct timespec zero = {0, 0};
    for (;;) {
        int n = kevent(backend->kq_fd, NULL, 0u, events, 16, &zero);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        for (int i = 0; i < n; i++) {
            if (backend->directory) {
                if (events[i].fflags & (NOTE_WRITE | NOTE_DELETE | NOTE_RENAME)) {
                    directory_diff(watch);
                }
                if (events[i].fflags & (NOTE_DELETE | NOTE_REVOKE)) {
                    wui_tk_fs_watch_report(watch, backend->path, WUI_TK_FS_WATCH_DELETED);
                } else if (events[i].fflags & NOTE_ATTRIB) {
                    wui_tk_fs_watch_report(watch, backend->path, WUI_TK_FS_WATCH_MODIFIED);
                }
            } else {
                unsigned bits = note_bits(events[i].fflags);
                if (bits) {
                    wui_tk_fs_watch_report(watch, backend->path, bits);
                }
            }
        }
    }
    wui_tk_fs_watch_flush(watch);
}

int wui_tk_fs_watch_platform_open(struct wui_tk_fs_watch *watch) {
    struct kqueue_backend *backend = calloc(1u, sizeof(*backend));
    if (!backend) {
        return -1;
    }
    backend->vnode_fd = -1;
    backend->kq_fd = kqueue();
    if (backend->kq_fd < 0) {
        free(backend);
        return -1;
    }
    fcntl(backend->kq_fd, F_SETFD, FD_CLOEXEC);
    backend->watch_id = yasl_loop_add_fd(watch->loop, backend->kq_fd, POLLIN, on_ready, watch);
    if (backend->watch_id <= 0) {
        int error = errno;
        close(backend->kq_fd);
        free(backend);
        errno = error;
        return -1;
    }
    watch->platform = backend;
    return 0;
}

int wui_tk_fs_watch_platform_add(struct wui_tk_fs_watch *watch, const char *path, bool directory) {
    struct kqueue_backend *backend = watch->platform;
    backend->vnode_fd = open(path, O_RDONLY | O_CLOEXEC | O_EVTONLY);
    if (backend->vnode_fd < 0) {
        return -1;
    }
    backend->directory = directory;
    backend->path = dup_cstr(path);
    if (!backend->path) {
        int error = errno;
        close(backend->vnode_fd);
        backend->vnode_fd = -1;
        errno = error;
        return -1;
    }
    uint32_t fflags = NOTE_WRITE | NOTE_EXTEND | NOTE_DELETE | NOTE_RENAME |
                      NOTE_REVOKE | NOTE_ATTRIB;
    struct kevent change;
    EV_SET(&change, (uintptr_t)backend->vnode_fd, EVFILT_VNODE, EV_ADD | EV_CLEAR, fflags, 0, NULL);
    int krc;
    do {
        krc = kevent(backend->kq_fd, &change, 1u, NULL, 0u, NULL);
    } while (krc < 0 && errno == EINTR);
    if (krc < 0 ||
        (directory && !snapshot_read(path, backend))) {
        int error = errno;
        snapshot_free(backend);
        free(backend->path);
        backend->path = NULL;
        close(backend->vnode_fd);
        backend->vnode_fd = -1;
        errno = error;
        return -1;
    }
    return 0;
}

void wui_tk_fs_watch_platform_close(struct wui_tk_fs_watch *watch) {
    struct kqueue_backend *backend = watch->platform;
    if (!backend) {
        return;
    }
    yasl_loop_del_fd(watch->loop, backend->watch_id);
    if (backend->vnode_fd >= 0) {
        close(backend->vnode_fd);
    }
    close(backend->kq_fd);
    snapshot_free(backend);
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
