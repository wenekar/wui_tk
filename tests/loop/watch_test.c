#ifndef _POSIX_C_SOURCE
#  define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#  define _DEFAULT_SOURCE
#endif
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/host_yasl.h"
#include "wui_tk/desktop.h"
#include "../common/temp_path.h"

#include <yasl/yasl.h>

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct capture {
    int count;
    char last[PATH_MAX];
    unsigned bits;
    bool remove_on_first;
    struct wui_tk_fs_watch *watch;
};

static void on_change(void *userdata, const char *path, unsigned events) {
    struct capture *capture = userdata;
    capture->count++;
    snprintf(capture->last, sizeof(capture->last), "%s", path);
    capture->bits = events;
    if (capture->remove_on_first && capture->count == 1) {
        wui_tk_fs_watch_remove(capture->watch);
    }
}

static bool step_until(struct capture *capture, yasl_loop *loop, int target, int timeout_ms) {
    uint64_t deadline = wui_tk_time_now_ns() + WUI_TK_MS_TO_NS((uint64_t)timeout_ms);
    while (capture->count < target && wui_tk_time_now_ns() < deadline) {
        yasl_loop_step(loop, 5);
    }
    return capture->count >= target;
}

static void pump_quiet(yasl_loop *loop, int steps) {
    for (int i = 0; i < steps; i++) {
        yasl_loop_step(loop, 5);
    }
}

#ifdef __linux__
static void desktop_change(yasl_loop *loop, const char *directory) {
    assert(setenv("XDG_CONFIG_HOME", directory, 1) == 0);
    struct capture events = {0};
    events.watch = wui_tk_yasl_watch_desktop_theme(loop, on_change, &events);
    assert(events.watch && events.count == 0);
    wui_tk_desktop_theme theme = {
        .palette = wui_tk_palette_preset(WUI_TK_THEME_DARK),
        .accent_fg = wui_tk_rgb(10, 12, 14),
        .surface_active = wui_tk_rgb(40, 50, 60),
        .selection_bg = wui_tk_rgb(88, 98, 108),
    };
    assert(wui_tk_desktop_theme_publish(&theme) == WUI_TK_OK);
    assert(step_until(&events, loop, 1, 3000));
    assert(events.count == 1 && (events.bits & WUI_TK_FS_WATCH_MOVED_TO));
    assert(strstr(events.last, "/wui_tk/desktop.css"));
    assert(wui_tk_desktop_theme_publish(&theme) == WUI_TK_OK);
    pump_quiet(loop, 3);
    assert(events.count == 1);
    theme.palette.accent = wui_tk_rgb(11, 22, 33);
    assert(wui_tk_desktop_theme_publish(&theme) == WUI_TK_OK);
    assert(step_until(&events, loop, 2, 3000));
    wui_tk_desktop_theme readback;
    assert(wui_tk_desktop_theme_load(&readback) == WUI_TK_OK);
    assert(!memcmp(&readback, &theme, sizeof(theme)));
    events.remove_on_first = true;
    events.count = 0;
    assert(unlink(events.last) == 0);
    assert(step_until(&events, loop, 1, 3000));
    assert(events.count == 1 && (events.bits & WUI_TK_FS_WATCH_DELETED));
    assert(wui_tk_desktop_theme_load(&readback) == WUI_TK_ERR_NOT_FOUND);
    char dir[PATH_MAX + 32];
    snprintf(dir, sizeof(dir), "%s/wui_tk", directory);
    assert(rmdir(dir) == 0);
}
#endif

int main(void) {
    char directory[PATH_MAX];
    assert(wui_tk_test_temp_dir(directory, sizeof(directory), "wui-tk-watch-XXXXXX"));
    char file[PATH_MAX + 32];
    assert(snprintf(file, sizeof(file), "%s/file.txt", directory) > 0);
    int fd = open(file, O_CREAT | O_WRONLY | O_APPEND, 0600);
    assert(fd >= 0);

    yasl_loop *loop = yasl_loop_create();
    assert(loop);

    struct capture file_events = {0};
    struct wui_tk_fs_watch *watch = wui_tk_fs_watch_add(loop, file, on_change, &file_events);
    assert(watch);
    assert(write(fd, "a", 1) == 1);
    assert(step_until(&file_events, loop, 1, 5000));
    assert(file_events.count == 1);
    assert(file_events.bits & WUI_TK_FS_WATCH_MODIFIED);
    assert(strcmp(file_events.last, file) == 0);

    int before = file_events.count;
    for (int i = 0; i < 32; i++) {
        assert(write(fd, "x", 1) == 1);
    }
    assert(step_until(&file_events, loop, before + 1, 5000));
    assert(file_events.count == before + 1);
    assert(file_events.bits & WUI_TK_FS_WATCH_MODIFIED);
    pump_quiet(loop, 4);
    assert(file_events.count == before + 1);

    wui_tk_fs_watch_remove(watch);
    assert(write(fd, "y", 1) == 1);
    pump_quiet(loop, 4);
    assert(file_events.count == before + 1);

    char missing[PATH_MAX + 32];
    assert(snprintf(missing, sizeof(missing), "%s/missing.txt", directory) > 0);
    errno = 0;
    assert(wui_tk_fs_watch_add(loop, missing, on_change, &file_events) == NULL);
    assert(errno == ENOENT);

    struct capture directory_events = {0};
    struct wui_tk_fs_watch *directory_watch =
        wui_tk_fs_watch_add(loop, directory, on_change, &directory_events);
    assert(directory_watch);
    char created[PATH_MAX + 32];
    assert(snprintf(created, sizeof(created), "%s/new.txt", directory) > 0);
    int created_fd = open(created, O_CREAT | O_WRONLY, 0600);
    assert(created_fd >= 0);
    close(created_fd);
    assert(step_until(&directory_events, loop, 1, 5000));
    assert(directory_events.bits & WUI_TK_FS_WATCH_CREATED);
    assert(strcmp(directory_events.last, created) == 0);
    wui_tk_fs_watch_remove(directory_watch);

    struct capture one_shot = {.remove_on_first = true};
    one_shot.watch = wui_tk_fs_watch_add(loop, file, on_change, &one_shot);
    assert(one_shot.watch);
    assert(write(fd, "z", 1) == 1);
    assert(step_until(&one_shot, loop, 1, 5000));
    assert(write(fd, "w", 1) == 1);
    pump_quiet(loop, 6);
    assert(one_shot.count == 1);

#ifdef __linux__
    desktop_change(loop, directory);
#endif
    close(fd);
    yasl_loop_destroy(loop);
    unlink(created);
    unlink(file);
    rmdir(directory);
    puts("watch-test: ok");
    return 0;
}
