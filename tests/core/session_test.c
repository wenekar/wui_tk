#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "base/spi/session.h"
#include "../common/session_trace.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__linux__)
#include <unistd.h>
#endif

static uint64_t begin_submit(wui_tk_session_track *t, bool input) {
    if (input) {
        wui_tk_session_input dispatch;
        assert(wui_tk_session_input_begin(t, &dispatch));
        wui_tk_session_note_redraw(t);
        wui_tk_session_input_end(t, &dispatch, WUI_TK_SESSION_POINTER_PRESS);
    }
    const wui_tk_host_observer *o = wui_tk_session_observer(t->session);
    assert(wui_tk_session_track_begin(t));
    return o->begin_present(o->userdata);
}

static uint64_t submit(wui_tk_session_track *t, bool input) {
    uint64_t token = begin_submit(t, input);
    wui_tk_session_frame_end(t->session, true);
    return token;
}

static void report(wui_tk_session *s, uint64_t token, uint64_t shown, uint32_t flags,
                   bool discarded) {
    const wui_tk_host_observer *o = wui_tk_session_observer(s);
    o->on_presented(o->userdata, &(wui_tk_host_presentation){
        .token = token, .presented_ns = shown, .received_ns = shown + WUI_TK_MS_TO_NS(2000),
        .refresh_ns = 5555555u, .flags = flags, .discarded = discarded,
    });
}

static void test_feedback(void) {
    wui_tk_session *s = wui_tk_session_create();
    assert(s);
    wui_tk_session_track t;
    wui_tk_session_attach(&t, wui_tk_session_observer(s));
    assert(!wui_tk_session_track_begin(&t));
    wui_tk_session_set_live(s, true);
    assert(!wui_tk_session_current());
    uint64_t first = submit(&t, true);
    uint64_t before = wui_tk_time_now_ns();
    uint64_t second = submit(&t, true);
    uint64_t after = wui_tk_time_now_ns();
    report(s, second, after, 0, false);
    wui_tk_session_timing time = wui_tk_session_get_timing(s);
    assert(time.has_input_present && time.has_input_screen && time.has_present_screen);
    assert(time.input_to_screen_ns <= after - before);
    assert(time.input_to_present_ns + time.present_to_screen_ns == time.input_to_screen_ns);
    assert(time.refresh_ns == 5555555u && !time.input_screen_estimated);
    /* Older reports and duplicates cannot overwrite the latest display result. */
    report(s, first, after + WUI_TK_MS_TO_NS(500), 0, false);
    report(s, second, after + WUI_TK_MS_TO_NS(500), 0, false);
    report(s, submit(&t, true), 0, 0, true);
    report(s, submit(&t, true), 1, 0, false);
    assert(wui_tk_session_get_timing(s).input_to_screen_ns == time.input_to_screen_ns);

    uint64_t third = submit(&t, true);
    report(s, third, wui_tk_time_now_ns() + WUI_TK_MS_TO_NS(2100), 0, false);
    time = wui_tk_session_get_timing(s);
    assert(time.input_to_screen_ns >= WUI_TK_MS_TO_NS(2100));
    /* The display metric can advance while the input pair remains intact. */
    uint64_t idle = submit(&t, false);
    report(s, idle, wui_tk_time_now_ns(), WUI_TK_HOST_PRESENT_ESTIMATED, false);
    wui_tk_session_timing later = wui_tk_session_get_timing(s);
    assert(later.input_to_screen_ns == time.input_to_screen_ns);
    assert(later.present_screen_estimated && !later.input_screen_estimated);
    const wui_tk_host_observer *o = wui_tk_session_observer(s);
    uint64_t no_refresh = submit(&t, false);
    o->on_presented(o->userdata, &(wui_tk_host_presentation){
        .token = no_refresh, .presented_ns = wui_tk_time_now_ns(),
    });
    assert(!wui_tk_session_get_timing(s).refresh_ns);
    uint64_t estimated = submit(&t, true);
    report(s, estimated, wui_tk_time_now_ns(), WUI_TK_HOST_PRESENT_ESTIMATED, false);
    assert(wui_tk_session_get_timing(s).input_screen_estimated);
    report(s, submit(&t, true), 0, WUI_TK_HOST_PRESENT_UNTRACKED, true);
    time = wui_tk_session_get_timing(s);
    assert(time.has_input_present && !time.has_input_screen && !time.input_screen_estimated);

    uint64_t old = submit(&t, true);
    wui_tk_session_set_live(s, false);
    wui_tk_session_set_live(s, true);
    report(s, old, wui_tk_time_now_ns(), 0, false);
    assert(!wui_tk_session_get_timing(s).has_input_screen);
    old = submit(&t, true);
    for (unsigned i = 0; i < 64; ++i) {
        (void)submit(&t, true);
    }
    report(s, old, wui_tk_time_now_ns(), 0, false);
    assert(!wui_tk_session_get_timing(s).has_input_screen);
    assert(!wui_tk_session_get_stats(s).capacity);
    wui_tk_session_destroy(s);
}

/* A backend can report failure before its submission call returns. Only
 * the host knows whether the frame was actually accepted. */
static void test_acceptance(void) {
    wui_tk_session *s = wui_tk_session_create();
    assert(s);
    wui_tk_session_track t;
    wui_tk_session_attach(&t, wui_tk_session_observer(s));
    wui_tk_session_set_live(s, true);
    uint64_t token = submit(&t, true);
    report(s, token, wui_tk_time_now_ns(), 0, false);
    wui_tk_session_timing good = wui_tk_session_get_timing(s);
    assert(good.has_input_screen);

    assert(wui_tk_session_start(s, 32) == WUI_TK_OK);
    token = begin_submit(&t, true);
    report(s, token, wui_tk_time_now_ns(), WUI_TK_HOST_PRESENT_UNTRACKED, true);
    wui_tk_session_frame_end(s, false);
    assert(wui_tk_session_get_timing(s).has_input_screen);
    token = begin_submit(&t, true);
    wui_tk_session_frame_end(s, false);
    report(s, token, wui_tk_time_now_ns(), WUI_TK_HOST_PRESENT_ESTIMATED, false);
    wui_tk_session_timing after = wui_tk_session_get_timing(s);
    assert(after.input_to_screen_ns == good.input_to_screen_ns && !after.input_screen_estimated);
    assert(after.frame_elapsed_ns == good.frame_elapsed_ns && after.frame_cpu_ns == good.frame_cpu_ns);
    char *trace = read_session_trace(s);
    assert(!strstr(trace, "\"cat\":\"present\"") && !strstr(trace, "\"cat\":\"display\""));
    assert(strstr(trace, "\"cat\":\"skip\""));
    free(trace);

    token = begin_submit(&t, true);
    report(s, token, wui_tk_time_now_ns(), WUI_TK_HOST_PRESENT_ESTIMATED, false);
    assert(!wui_tk_session_get_timing(s).input_screen_estimated);
    wui_tk_session_frame_end(s, true);
    assert(wui_tk_session_get_timing(s).input_screen_estimated);
    token = begin_submit(&t, true);
    report(s, token, wui_tk_time_now_ns(), WUI_TK_HOST_PRESENT_UNTRACKED, true);
    wui_tk_session_frame_end(s, true);
    assert(!wui_tk_session_get_timing(s).has_input_screen);
    wui_tk_session_destroy(s);
}

#if defined(CLOCK_THREAD_CPUTIME_ID) && defined(__linux__)
static void test_thread_time(const char *path) {
    wui_tk_session *s = wui_tk_session_create();
    assert(s);
    wui_tk_session_track t;
    wui_tk_session_attach(&t, wui_tk_session_observer(s));
    wui_tk_session_set_live(s, true);
    assert(!wui_tk_session_get_timing(s).frame_elapsed_ns);
    wui_tk_session_task task;
    assert(!wui_tk_session_task_begin(s, &task));
    assert(wui_tk_session_start(s, 16) == WUI_TK_OK);
    assert(!wui_tk_session_task_begin(s, NULL));
    /* Neither window has presentation feedback. Input uses the period
     * of its own window. The shared I/O poll uses the latest frame plan. */
    wui_tk_session_track other;
    wui_tk_session_attach(&other, wui_tk_session_observer(s));
    assert(wui_tk_session_track_begin(&t));
    wui_tk_session_frame_plan(&t, 0, 8333333);
    wui_tk_session_frame_end(s, true);
    assert(wui_tk_session_track_begin(&other));
    wui_tk_session_frame_plan(&other, 0, 5555555);
    wui_tk_session_frame_end(s, true);
    uint64_t due = wui_tk_time_now_ns();
    wui_tk_session_input input;
    assert(wui_tk_session_input_begin(&t, &input));
    struct timespec wait = { .tv_nsec = 24000000 };
    assert(nanosleep(&wait, NULL) == 0);
    wui_tk_session_note_redraw(&t);
    wui_tk_session_input_end(&t, &input, WUI_TK_SESSION_SCROLL);
    assert(wui_tk_session_task_begin(s, &task));
    assert(nanosleep(&wait, NULL) == 0);
    wui_tk_session_task_end(s, &task, WUI_TK_SESSION_IO_POLL, due);
    assert(wui_tk_session_track_begin(&t));
    assert(nanosleep(&wait, NULL) == 0);
    wui_tk_session_frame_end(s, true);
    wui_tk_session_timing time = wui_tk_session_get_timing(s);
    assert(time.frame_cpu_ns && time.frame_elapsed_ns >= time.frame_cpu_ns + WUI_TK_MS_TO_NS(12));
    wui_tk_session_stop(s);
    assert(wui_tk_session_save(s, path) == WUI_TK_OK);
    FILE *f = fopen(path, "rb");
    assert(f);
    char line[512];
    int samples = 0;
    unsigned timers = 0, input_lane = 0, timer_lane = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "Input dispatch")) {
            assert(strstr(line, "\"refresh_us\":8333.333"));
            assert(sscanf(strstr(line, "\"tid\""), "\"tid\":%u", &input_lane) == 1);
        }
        if (strstr(line, "Timer overdue")) {
            assert(sscanf(strstr(line, "\"tid\""), "\"tid\":%u", &timer_lane) == 1);
            assert(!strstr(line, "cpu_us") && !strstr(line, "window"));
            ++timers;
        }
        if (strstr(line, "I/O poll")) {
            assert(strstr(line, "\"refresh_us\":5555.555"));
            assert(strstr(line, "cpu_us") && !strstr(line, "frame"));
            ++timers;
        }
        if (strstr(line, "\"frame\":2") &&
            (strstr(line, "\"cat\":\"input\"") || strstr(line, "\"cat\":\"frame\"") ||
             strstr(line, "\"name\":\"Input dispatch\"") || strstr(line, "\"name\":\"Frame work\""))) {
            assert(strstr(line, "\"cpu_us\":"));
            ++samples;
        }
    }
    assert(!ferror(f) && samples == 4 && timers == 2);
    assert(input_lane && timer_lane && input_lane != timer_lane);
    fclose(f);
    assert(remove(path) == 0);
    wui_tk_session_destroy(s);
}
#endif

static void test_dispatch_boundaries(void) {
    wui_tk_session *s = wui_tk_session_create();
    assert(s);
    wui_tk_session_track t;
    wui_tk_session_attach(&t, wui_tk_session_observer(s));
    wui_tk_session_input input;
    assert(!wui_tk_session_input_begin(&t, &input));
    assert(wui_tk_session_start(s, 128) == WUI_TK_OK);
    wui_tk_session_set_live(s, true);
    assert(wui_tk_session_input_begin(&t, &input));
    wui_tk_session_note_redraw(&t);
    wui_tk_session_input_end(&t, &input, WUI_TK_SESSION_TEXT);
    wui_tk_session_defer(&t, WUI_TK_SESSION_SUSPENDED, false);
    uint64_t token = submit(&t, false);
    report(s, token, wui_tk_time_now_ns(), 0, false);
    assert(!wui_tk_session_get_timing(s).has_input_screen);

    assert(wui_tk_session_input_begin(&t, &input));
    wui_tk_session_note_redraw(&t);
    wui_tk_session_input_end(&t, &input, WUI_TK_SESSION_SCROLL);
    wui_tk_session_defer(&t, WUI_TK_SESSION_WAIT_COMPOSITOR, true);
    token = submit(&t, false);
    report(s, token, wui_tk_time_now_ns(), 0, false);
    assert(wui_tk_session_get_timing(s).has_input_screen);
    assert(wui_tk_session_get_stats(s).count > 0);

    token = submit(&t, true);
    wui_tk_session_stop(s);
    assert(wui_tk_session_start(s, 10) == WUI_TK_OK);
    report(s, token, wui_tk_time_now_ns(), 0, false);
    assert(!wui_tk_session_get_stats(s).count);
    wui_tk_session_set_live(s, false);
    assert(wui_tk_session_input_begin(&t, &input));
    wui_tk_session_attach(&t, NULL);
    wui_tk_session_input_end(&t, &input, WUI_TK_SESSION_KEY_PRESS);
    assert(!wui_tk_session_get_stats(s).count);
    assert(!wui_tk_session_track_begin(&t));
    wui_tk_session_destroy(s);
}

static void test_submission_clock(void) {
    wui_tk_session_submission_begin();
    wui_tk_session *s = wui_tk_session_create();
    assert(s);
    wui_tk_session_track t;
    wui_tk_session_attach(&t, wui_tk_session_observer(s));
    for (int recording = 0; recording <= 1; ++recording) {
        wui_tk_session_set_live(s, true);
        if (recording) assert(wui_tk_session_start(s, 16) == WUI_TK_OK);
        uint64_t token = begin_submit(&t, true);
        uint64_t before = wui_tk_time_now_ns();
        wui_tk_session_submission_begin();
        uint64_t after = wui_tk_time_now_ns();
        uint64_t shown = after + WUI_TK_MS_TO_NS(3);
        report(s, token, shown, 0, false);
        wui_tk_session_frame_end(s, true);
        wui_tk_session_timing time = wui_tk_session_get_timing(s);
        assert(time.has_input_screen && time.has_present_screen);
        uint64_t commit = shown - time.present_to_screen_ns;
        assert(before <= commit && commit <= after);
        assert(time.input_to_present_ns + time.present_to_screen_ns == time.input_to_screen_ns);
        wui_tk_session_set_live(s, false);
    }
    wui_tk_session_destroy(s);
}

static void test_input_retry(void) {
    wui_tk_session *s = wui_tk_session_create();
    assert(s && wui_tk_session_start(s, 48) == WUI_TK_OK);
    wui_tk_session_set_live(s, true);
    wui_tk_session_track t;
    wui_tk_session_attach(&t, wui_tk_session_observer(s));
    wui_tk_session_input first;
    assert(wui_tk_session_input_begin(&t, &first));
    wui_tk_session_note_redraw(&t);
    wui_tk_session_input_end(&t, &first, WUI_TK_SESSION_KEY_PRESS);
    for (unsigned i = 0; i < 2; ++i) {
        assert(wui_tk_session_track_begin(&t));
        wui_tk_session_frame_skip(s, WUI_TK_SESSION_NO_BUFFER);
        wui_tk_session_frame_retry(&t);
        wui_tk_session_frame_end(s, false);
        assert(t.input_ns == first.start_ns);
        assert(!wui_tk_session_get_timing(s).has_input_present);
    }
    uint64_t token = submit(&t, true);
    uint64_t shown = wui_tk_time_now_ns();
    report(s, token, shown, 0, false);
    wui_tk_session_timing timing = wui_tk_session_get_timing(s);
    assert(timing.has_input_screen && timing.input_to_screen_ns == shown - first.start_ns);
    assert(t.frame == 3 && !t.input_ns);
    char *trace = read_session_trace(s);
    assert(strstr(trace, "Retry scheduled") && strstr(trace, "\"input_to_present_us\""));
    free(trace);

    /* Losing the window before the retry expires the request. */
    wui_tk_session_set_live(s, false);
    wui_tk_session_set_live(s, true);
    assert(wui_tk_session_input_begin(&t, &first));
    wui_tk_session_note_redraw(&t);
    wui_tk_session_input_end(&t, &first, WUI_TK_SESSION_KEY_PRESS);
    assert(wui_tk_session_track_begin(&t));
    wui_tk_session_frame_retry(&t);
    wui_tk_session_frame_end(s, false);
    assert(t.input_ns == first.start_ns);
    wui_tk_session_defer(&t, WUI_TK_SESSION_DISPLAY_LOST, false);
    token = submit(&t, false);
    report(s, token, wui_tk_time_now_ns(), 0, false);
    assert(!wui_tk_session_get_timing(s).has_input_present);
    wui_tk_session_destroy(s);
}

#if defined(__linux__)
/* Stands in for a file system without hard links while no_links is set. */
static bool no_links;

int link(const char *from, const char *to) {
    if (no_links) {
        errno = EPERM;
        return -1;
    }
    return linkat(AT_FDCWD, from, AT_FDCWD, to, 0);
}
#endif

static void test_save(const char *path) {
    wui_tk_session *s = wui_tk_session_create();
    assert(s);
    wui_tk_session_track a, b;
    wui_tk_session_attach(&a, wui_tk_session_observer(s));
    wui_tk_session_attach(&b, wui_tk_session_observer(s));
    assert(a.window && a.window != b.window);
    assert(wui_tk_session_save(s, path) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_session_start(s, SIZE_MAX) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_session_start(s, 0) == WUI_TK_OK);
    assert(wui_tk_session_get_stats(s).capacity == 65536u);
    assert(wui_tk_session_start(s, 1u) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_session_save(s, path) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_session_input input;
    assert(wui_tk_session_input_begin(&b, &input));
    wui_tk_session_input_end(&b, &input, WUI_TK_SESSION_POINTER_MOVE);
    assert(!b.input_ns);
    /* The frame can be canceled synchronously during input dispatch.
     * Its input still belongs to the canceled frame. */
    assert(wui_tk_session_input_begin(&b, &input));
    wui_tk_session_note_redraw(&b);
    wui_tk_session_defer(&b, WUI_TK_SESSION_SUSPENDED, false);
    wui_tk_session_input_end(&b, &input, WUI_TK_SESSION_KEY_PRESS);
    uint64_t token = submit(&a, true);
    report(s, token, wui_tk_time_now_ns(), WUI_TK_HOST_PRESENT_ESTIMATED, false);
    uint64_t planned_start = wui_tk_time_now_ns();
    assert(wui_tk_session_track_begin(&b));
    wui_tk_session_frame_plan(&b, planned_start, 8333333);
    assert(wui_tk_session_current() == s);
    wui_tk_session_render(s, "Draw \"grid\"", wui_tk_time_now_ns(), "CPU", "No damage");
    wui_tk_session_frame_skip(s, WUI_TK_SESSION_NO_DRAWABLE);
    wui_tk_session_frame_end(s, false);
    assert(!wui_tk_session_current());
    uint64_t pending = submit(&b, false);
    wui_tk_session_stop(s);
    wui_tk_session_stats stopped = wui_tk_session_get_stats(s);
    assert(stopped.count > 5 && !stopped.recording && stopped.dropped == 0);
    report(s, pending, wui_tk_time_now_ns(), 0, false);
    wui_tk_session_stop(s);
    assert(wui_tk_session_get_stats(s).count == stopped.count);
    assert(wui_tk_session_get_stats(s).duration_ns == stopped.duration_ns);
    assert(wui_tk_session_save(s, "") == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_session_save(s, path) == WUI_TK_OK);
    assert(wui_tk_session_start(s, 2) == WUI_TK_OK);
    assert(wui_tk_session_track_begin(&a));
    wui_tk_session_render(s, "Evicted", wui_tk_time_now_ns(), "CPU", NULL);
    wui_tk_session_skip(s, "Oldest");
    wui_tk_session_skip(s, "Middle");
    wui_tk_session_skip(s, "Newest");
    wui_tk_session_stop(s);
    wui_tk_session_frame_end(s, false);
    stopped = wui_tk_session_get_stats(s);
    assert(stopped.count == 2 && stopped.dropped == 2 && stopped.capacity == 2);
    assert(wui_tk_session_save(s, path) == WUI_TK_ERR_IO);
    char buf[16384];
    FILE *f = fopen(path, "rb");
    assert(f);
    size_t n = fread(buf, 1, sizeof(buf) - 1u, f);
    assert(feof(f) && !ferror(f) && n > 0);
    buf[n] = '\0';
    fclose(f);
    assert(strstr(buf, "\"traceEvents\":[") && strstr(buf, "\"input_to_screen_us\":"));
    assert(strstr(buf, "\"planned_start_us\":") && strstr(buf, "\"refresh_us\":8333.333"));
    assert(!strstr(buf, "No drawable"));
    assert(strstr(buf, "\"estimated\":true") && strstr(buf, "Draw \\\"grid\\\""));
    assert(strstr(buf, "\"reason\":\"No damage\"") && strstr(buf, "No redraw requested"));
    assert(strstr(buf, "\"window\":1,\"frame\":1") && strstr(buf, "\"window\":2,\"frame\":1"));
    const char *key = strstr(buf, "\"name\":\"Key press\"");
    const char *id = key ? strstr(key, "\"window\":2,\"frame\":1") : NULL;
    assert(id && id < strchr(key, '\n'));
    assert(remove(path) == 0);
    assert(wui_tk_session_save(s, path) == WUI_TK_OK);
    f = fopen(path, "rb");
    assert(f);
    n = fread(buf, 1, sizeof(buf) - 1u, f);
    assert(feof(f) && !ferror(f) && n > 0);
    buf[n] = '\0';
    fclose(f);
    assert(!strstr(buf, "Evicted") && !strstr(buf, "Oldest"));
    assert(strstr(buf, "\"dropped\":2") && strstr(buf, "Middle") && strstr(buf, "Newest"));
    assert(strstr(buf, "Middle") < strstr(buf, "Newest"));
    assert(remove(path) == 0);
#if defined(__linux__)
    /* FAT and exFAT reject link(). Saving still works there and still keeps an existing file. */
    no_links = true;
    assert(wui_tk_session_save(s, path) == WUI_TK_OK);
    char again[sizeof(buf)];
    f = fopen(path, "rb");
    assert(f && fread(again, 1, sizeof(again), f) == n && memcmp(again, buf, n) == 0);
    fclose(f);
    assert(wui_tk_session_save(s, path) == WUI_TK_ERR_IO);
    f = fopen(path, "rb");
    assert(f && fread(again, 1, sizeof(again), f) == n);
    fclose(f);
    no_links = false;
    assert(remove(path) == 0);
#endif
    wui_tk_session_clear(s);
    assert(!wui_tk_session_get_stats(s).capacity);
    assert(wui_tk_session_save(s, path) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_session_destroy(s);
}

int main(void) {
    test_feedback();
    test_dispatch_boundaries();
    test_input_retry();
    test_submission_clock();
    char dir[PATH_MAX];
    assert(wui_tk_test_temp_dir(dir, sizeof(dir), "wui-session-XXXXXX"));
    char path[PATH_MAX + 32];
    int n = snprintf(path, sizeof(path), "%s/session.wui.json", dir);
    assert(n > 0 && (size_t)n < sizeof(path));
    test_acceptance();
#if defined(CLOCK_THREAD_CPUTIME_ID) && defined(__linux__)
    test_thread_time(path);
#endif
    test_save(path);
#ifdef _WIN32
    assert(_rmdir(dir) == 0);
#else
    assert(rmdir(dir) == 0);
#endif
    return 0;
}
