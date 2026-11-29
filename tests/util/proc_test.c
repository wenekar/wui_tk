#ifndef _POSIX_C_SOURCE
#  define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#  define _DEFAULT_SOURCE
#endif
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/platform.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static size_t read_all(int fd, char *out, size_t capacity) {
    size_t used = 0;
    for (;;) {
        struct pollfd polled = {.fd = fd, .events = POLLIN};
        int ready = poll(&polled, 1, 5000);
        assert(ready > 0);
        ssize_t length = read(fd, out + used, capacity - used - 1);
        if (length < 0) {
            assert(errno == EAGAIN || errno == EINTR);
            continue;
        }
        if (length == 0) {
            break;
        }
        used += (size_t)length;
        assert(used < capacity - 1);
    }
    out[used] = '\0';
    return used;
}

static void test_exit_code(void) {
    char *argv[] = {(char *)"sh", (char *)"-c", (char *)"exit 7", NULL};
    wui_tk_proc_child child = {0};
    assert(wui_tk_proc_spawn(argv, &child) == 0);
    assert(child.pid > 0);
    int status = 0;
    assert(wui_tk_proc_wait(&child, &status) == 0);
    assert(WIFEXITED(status));
    assert(WEXITSTATUS(status) == 7);
    wui_tk_proc_child_close(&child);
}

static void test_killed(void) {
    char *argv[] = {(char *)"sh", (char *)"-c", (char *)"kill -KILL $$", NULL};
    wui_tk_proc_child child = {0};
    assert(wui_tk_proc_spawn(argv, &child) == 0);
    int status = 0;
    assert(wui_tk_proc_wait(&child, &status) == 0);
    assert(WIFSIGNALED(status));
    assert(WTERMSIG(status) == SIGKILL);
    wui_tk_proc_child_close(&child);
}

static void test_pipe_close_early(void) {
    char *argv[] = {(char *)"sh", (char *)"-c",
                    (char *)"printf hello; printf oops >&2; exit 3", NULL};
    wui_tk_proc_child child = {0};
    assert(wui_tk_proc_spawn(argv, &child) == 0);
    char out[64];
    char err[64];
    assert(read_all(child.out_fd, out, sizeof(out)) == 5);
    assert(strcmp(out, "hello") == 0);
    assert(read_all(child.err_fd, err, sizeof(err)) == 4);
    assert(strcmp(err, "oops") == 0);
    int status = 0;
    assert(wui_tk_proc_wait(&child, &status) == 0);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 3);
    wui_tk_proc_child_close(&child);
}

static void test_bidirectional(void) {
    char *argv[] = {(char *)"sh", (char *)"-c",
                    (char *)"IFS= read -r line; printf '%s' \"$line\"", NULL};
    wui_tk_proc_child child = {0};
    assert(wui_tk_proc_spawn(argv, &child) == 0);
    assert(write(child.in_fd, "ping\n", 5) == 5);
    close(child.in_fd);
    child.in_fd = -1;
    char out[64];
    assert(read_all(child.out_fd, out, sizeof(out)) == 4);
    assert(strcmp(out, "ping") == 0);
    int status = 0;
    assert(wui_tk_proc_wait(&child, &status) == 0);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    wui_tk_proc_child_close(&child);
}

static void test_reap(void) {
    char *argv[] = {(char *)"sh", (char *)"-c", (char *)"sleep 0.2", NULL};
    wui_tk_proc_child child = {0};
    assert(wui_tk_proc_spawn(argv, &child) == 0);
    int status = 0;
    assert(wui_tk_proc_reap(&child, &status) == 0);
    uint64_t deadline = wui_tk_time_now_ms() + 5000u;
    int reaped = 0;
    while (!reaped && wui_tk_time_now_ms() < deadline) {
        reaped = wui_tk_proc_reap(&child, &status);
        assert(reaped >= 0);
        if (!reaped) {
            usleep(1000);
        }
    }
    assert(reaped == 1);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    wui_tk_proc_child_close(&child);

    wui_tk_proc_child none = {0};
    wui_tk_proc_child_close(&none);
    errno = 0;
    assert(wui_tk_proc_wait(&none, NULL) == -1);
    assert(errno == ECHILD);
}

int main(void) {
    test_exit_code();
    test_killed();
    test_pipe_close_early();
    test_bidirectional();
    test_reap();
    puts("proc-test: ok");
    return 0;
}
