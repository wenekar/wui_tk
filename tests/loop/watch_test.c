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

    close(fd);
    yasl_loop_destroy(loop);
    unlink(created);
    unlink(file);
    rmdir(directory);
    puts("watch-test: ok");
    return 0;
}
