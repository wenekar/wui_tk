/* Stub file-watch backend for platforms without an active watcher implementation. */

#include "host/yasl/watch_internal.h"

#include <errno.h>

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
