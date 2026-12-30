#define _POSIX_C_SOURCE 200809L

#include <yasl/yasl.h>
#include "wui_tk/host_yasl.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../common/temp_path.h"

#define SPIKE_NS 10000000ull
#define QUIET_LIMIT_US 5000.0

static void frame(wui_tk_yasl_frame_stats *st, uint64_t hold_ns)
{
    wui_tk_yasl_render_begin(st);
    uint64_t until = yasl_time_ns() + hold_ns;
    while (yasl_time_ns() < until) {
    }
    wui_tk_yasl_render_end_and_count_frame(st);
}

/* Captures one wui_tk_yasl_frame_stats_print report into `line`. */
static void print_line(wui_tk_yasl_frame_stats *st, char *line, size_t size)
{
    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    char path[PATH_MAX];
    int fd = wui_tk_test_temp_file(path, sizeof(path), "yasl-stats-XXXXXX");
    assert(fd >= 0);
    FILE *cap = fdopen(fd, "w+b");
    assert(saved >= 0 && cap);
    dup2(fileno(cap), STDOUT_FILENO);
    wui_tk_yasl_frame_stats_print(st);
    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);
    rewind(cap);
    size_t n = fread(line, 1, size - 1, cap);
    fclose(cap);
    assert(!unlink(path));
    line[n] = '\0';
}

/* The value of `key=` in the report line. */
static unsigned long long reported(const char *line, const char *key)
{
    char pattern[32];
    snprintf(pattern, sizeof(pattern), "%s=", key);
    const char *at = strstr(line, pattern);
    assert(at);
    return strtoull(at + strlen(pattern), NULL, 10);
}

static double print_render_max(wui_tk_yasl_frame_stats *st)
{
    char line[512];
    print_line(st, line, sizeof(line));
    const char *render = strstr(line, "render(us)");
    assert(render);
    const char *max = strstr(render, "max=");
    assert(max);
    return strtod(max + strlen("max="), NULL);
}

int main(void)
{
    wui_tk_yasl_frame_stats st = { .started_ns = yasl_time_ns(), .frame_min_ms = 1e18 };

    frame(&st, 1000);
    frame(&st, SPIKE_NS);
    frame(&st, 1000);
    assert(print_render_max(&st) >= SPIKE_NS / 1000.0);

    for (int i = 0; i < 5; i++) {
        frame(&st, 1000);
    }
    assert(print_render_max(&st) < QUIET_LIMIT_US);

    /* The counts stay apart: a draw can be dropped, submitted, or presented,
     * and a submitted frame is not presented yet. */
    wui_tk_yasl_frame_stats counted = { .started_ns = yasl_time_ns(), .frame_min_ms = 1e18 };
    for (int i = 0; i < 4; i++) {
        frame(&counted, 1000);
    }
    counted.frames_submitted = 3;
    counted.frames_dropped = 1;
    counted.frames_presented = 2;
    char line[512];
    print_line(&counted, line, sizeof(line));
    assert(reported(line, "frames") == 4);
    assert(reported(line, "drop") == 1);
    assert(reported(line, "submit") == 3);
    assert(reported(line, "present") == 2);

    /* Each presentation that the display reports adds one count, and a
     * reference keeps the watch alive after the creator unrefs it. */
    wui_tk_yasl_present_watch *watch = wui_tk_yasl_present_watch_new();
    assert(watch);
    assert(wui_tk_yasl_present_watch_take_presented(watch) == 0);
    wui_tk_yasl_present_watch_note_presented(watch);
    wui_tk_yasl_present_watch_note_presented(watch);
    assert(wui_tk_yasl_present_watch_take_presented(watch) == 2);
    assert(wui_tk_yasl_present_watch_take_presented(watch) == 0);
    /* The frame that waits for the display holds a reference of its own. */
    wui_tk_yasl_present_watch *handler = wui_tk_yasl_present_watch_ref(watch);
    wui_tk_yasl_present_watch_unref(watch);
    wui_tk_yasl_present_watch_note_presented(handler);
    assert(wui_tk_yasl_present_watch_take_presented(handler) == 1);
    wui_tk_yasl_present_watch_unref(handler);

    /* No watch is not an error. */
    wui_tk_yasl_present_watch_note_presented(NULL);
    assert(wui_tk_yasl_present_watch_take_presented(NULL) == 0);
    wui_tk_yasl_present_watch_unref(NULL);

    return 0;
}
