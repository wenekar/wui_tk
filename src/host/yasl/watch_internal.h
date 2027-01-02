/* Internal file-watch coalescing interface for YASL host backends. */

#ifndef WUI_TK_HOST_YASL_WATCH_INTERNAL_H
#define WUI_TK_HOST_YASL_WATCH_INTERNAL_H

#include "wui_tk/host_yasl.h"

#include <stdbool.h>
#include <stddef.h>

struct wui_tk_fs_watch_change {
    char *path;
    unsigned events;
};

struct wui_tk_fs_watch {
    struct yasl_loop *loop;
    wui_tk_fs_watch_fn callback;
    void *context;
    void *platform;
    const char *basename;
    bool removed;
    bool delivering;
    struct wui_tk_fs_watch_change *changes;
    size_t change_count;
    size_t change_capacity;
    size_t *hash_slots;
    size_t hash_cap;
};

void wui_tk_fs_watch_report(struct wui_tk_fs_watch *watch, const char *path, unsigned events);
void wui_tk_fs_watch_flush(struct wui_tk_fs_watch *watch);
bool wui_tk_fs_watch_removed(const struct wui_tk_fs_watch *watch);

int wui_tk_fs_watch_platform_open(struct wui_tk_fs_watch *watch);
int wui_tk_fs_watch_platform_add(struct wui_tk_fs_watch *watch, const char *path, bool directory);
void wui_tk_fs_watch_platform_close(struct wui_tk_fs_watch *watch);

#endif /* WUI_TK_HOST_YASL_WATCH_INTERNAL_H */
