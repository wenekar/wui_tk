/* Live X11 CPU PresentPixmap integration test: verifies presentation reports,
 * Expose repaint via XCopyArea, alternating double-buffer partial damage,
 * back-pressure (-EAGAIN), rapid resize with zero X11 errors, and zero SysV SHM
 * leaks on both Xwayland -shm and Xwayland glamor. */
#define _POSIX_C_SOURCE 200809L
#include <yasl/yasl.h>
#include "common/backend.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int x11_error_count;
static int last_error_code;
static int last_request_code;
static int last_minor_code;

static int count_x11_errors(Display *dpy, XErrorEvent *ev)
{
    (void)dpy;
    x11_error_count++;
    last_error_code = ev->error_code;
    last_request_code = ev->request_code;
    last_minor_code = ev->minor_code;
    fprintf(stderr, "unexpected X11 error: code=%d major=%d minor=%d serial=%lu\n",
            ev->error_code, ev->request_code, ev->minor_code, ev->serial);
    return 0;
}

static void fill_rect(const struct yasl_cpu_frame *cf, int x0, int y0, int w, int h, uint32_t argb)
{
    int stride = cf->stride_bytes / (int)sizeof(uint32_t);
    for (int y = y0; y < y0 + h; y++) {
        uint32_t *row = cf->pixels + (size_t)y * (size_t)stride;
        for (int x = x0; x < x0 + w; x++)
            row[x] = argb;
    }
}

static void fill_all(const struct yasl_cpu_frame *cf, uint32_t argb)
{
    fill_rect(cf, 0, 0, cf->pixel_width, cf->pixel_height, argb);
}

static void acquire_retry(yasl_surface *s, struct yasl_cpu_frame *cf)
{
    int rc = yasl_cpu_acquire(s, cf);
    for (int tries = 0; tries < 200 && rc == -EAGAIN; tries++) {
        yasl_event e;
        assert(yasl_wait_event(&e, 10) >= 0);
        rc = yasl_cpu_acquire(s, cf);
    }
    assert(rc == 0);
}

static yasl_event wait_presented(yasl_surface *s, uint64_t token)
{
    uint64_t deadline = yasl_time_ns() + 3000000000ull;
    while (yasl_time_ns() < deadline) {
        yasl_event e;
        int rc = yasl_wait_event(&e, 20);
        assert(rc >= 0);
        if (rc > 0 && e.type == YASL_EVENT_PRESENTED && e.surface == s &&
            e.present.token == token)
            return e;
    }
    fprintf(stderr, "timed out waiting for PRESENTED token %llu\n", (unsigned long long)token);
    abort();
}

static uint32_t x11_window_pixel(Display *dpy, Window win, int x, int y)
{
    XSync(dpy, False);
    XImage *img = XGetImage(dpy, win, x, y, 1, 1, AllPlanes, ZPixmap);
    assert(img != NULL);
    unsigned long px = XGetPixel(img, 0, 0);
    XDestroyImage(img);
    return (uint32_t)px & 0x00ffffffu;
}

static int count_own_sysv_shm(void)
{
    FILE *f = fopen("/proc/sysvipc/shm", "r");
    if (!f)
        return -1;
    pid_t self = getpid();
    int count = 0;
    char line[512];
    if (fgets(line, sizeof(line), f)) {
        while (fgets(line, sizeof(line), f)) {
            int key = 0, shmid = 0, perms = 0;
            unsigned long size = 0;
            long cpid = 0;
            if (sscanf(line, "%d %d %o %lu %ld", &key, &shmid, &perms, &size, &cpid) == 5 &&
                cpid == (long)self)
                count++;
        }
    }
    fclose(f);
    return count;
}

int main(void)
{
    const struct yasl_options opts = {
        .backend = YASL_BACKEND_X11,
        .app_id = "org.yasl.cpu-present-test",
    };
    assert(yasl_init(&opts) == 0);

    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "CPU PresentPixmap",
        .width = 128,
        .height = 96,
    });
    assert(s != NULL);

    struct yasl_native native = {0};
    assert(yasl_surface_get_native(s, &native) == 0);
    Display *dpy = native.x11_display;
    Window win = (Window)native.x11_window;
    assert(dpy && win);
    XSetErrorHandler(count_x11_errors);

    /* Wait for initial WINDOW + REFRESH so the window is mapped. */
    bool got_window = false, got_refresh = false;
    uint64_t deadline = yasl_time_ns() + 3000000000ull;
    while ((!got_window || !got_refresh) && yasl_time_ns() < deadline) {
        yasl_event e;
        int rc = yasl_wait_event(&e, 20);
        assert(rc >= 0);
        if (rc > 0 && e.surface == s) {
            if (e.type == YASL_EVENT_WINDOW)
                got_window = true;
            else if (e.type == YASL_EVENT_REFRESH)
                got_refresh = true;
        }
    }
    assert(got_window && got_refresh);

    /* 1. Tagged commits report SHOWN | ESTIMATED with monotonic ust * 1000.
     * Queue an odd-word X11 request (XDefineCursor, 12 bytes -> dpy->bufptr at 4 mod 8)
     * immediately before committing so UBSan verifies PresentPixmap alignment. */
    uint64_t prev_shown = 0;
    for (uint64_t tok = 1; tok <= 4; tok++) {
        struct yasl_cpu_frame cf = {0};
        acquire_retry(s, &cf);
        fill_all(&cf, 0xff102030u + (uint32_t)tok * 0x010101u);
        if (tok == 1)
            assert(yasl_surface_set_cursor(s, YASL_CURSOR_LINK) == 0);
        else if (tok == 2)
            assert(yasl_surface_set_cursor(s, YASL_CURSOR_ARROW) == 0);
        uint64_t committed = yasl_time_ns();
        assert(yasl_cpu_commit(s, NULL, 0, tok) == 0);
        yasl_event r = wait_presented(s, tok);
        assert(r.action == YASL_PRESENTED_SHOWN);
        assert(r.present.flags == YASL_PRESENT_ESTIMATED);
        assert(r.present.refresh_ns >= 1000000ull && r.present.refresh_ns <= 1000000000ull);
        assert(r.present.presented_ns >= committed);
        assert(r.present.presented_ns <= committed + 6 * r.present.refresh_ns);
        assert(r.present.presented_ns > prev_shown);
        prev_shown = r.present.presented_ns;
    }

    /* 2. Expose repaint via XCopyArea restores exact pixels with no spurious REFRESH. */
    {
        struct yasl_cpu_frame cf = {0};
        acquire_retry(s, &cf);
        fill_all(&cf, 0xff112233u);
        fill_rect(&cf, 16, 12, 8, 8, 0xffcc8844u);
        assert(yasl_cpu_commit(s, NULL, 0, 10) == 0);
        yasl_event r = wait_presented(s, 10);
        assert(r.action == YASL_PRESENTED_SHOWN);

        /* Verify read_pixels matches immediately. */
        size_t total = (size_t)cf.pixel_width * (size_t)cf.pixel_height;
        uint32_t *rb = malloc(total * sizeof(*rb));
        struct yasl_private_vector2i rb_size = {0};
        assert(rb && yasl_private_surface_read_pixels(s, rb, total, &rb_size));
        assert(rb_size.x == cf.pixel_width && rb_size.y == cf.pixel_height);
        assert(rb[0] == 0xff112233u);
        assert(rb[(size_t)14 * (size_t)cf.pixel_width + 18] == 0xffcc8844u);
        free(rb);

        /* Wipe the window on the server and request Expose; YASL must XCopyArea back. */
        XSetWindowBackground(dpy, win, 0);
        XClearArea(dpy, win, 0, 0, 0, 0, True);
        XFlush(dpy);
        uint64_t end = yasl_time_ns() + 150000000ull;
        while (yasl_time_ns() < end) {
            yasl_event e;
            int rc = yasl_wait_event(&e, 20);
            assert(rc >= 0);
            if (rc > 0)
                assert(e.type != YASL_EVENT_REFRESH);
        }
        assert(x11_window_pixel(dpy, win, 2, 2) == 0x112233u);
        assert(x11_window_pixel(dpy, win, 18, 14) == 0xcc8844u);
    }

    /* 3. Alternating double-buffer partial damage (sequential + pipelined). */
    {
        const uint32_t bg = 0xff203040u;
        const uint32_t c1 = 0xffff0000u;
        const uint32_t c2 = 0xff00ff00u;
        const uint32_t c3 = 0xff0000ffu;
        const uint32_t c4 = 0xffffff00u;
        const uint32_t c5 = 0xff00ffffu;

        /* Frame A: full scene with R1. */
        struct yasl_cpu_frame cf = {0};
        acquire_retry(s, &cf);
        fill_all(&cf, bg);
        fill_rect(&cf, 10, 10, 16, 16, c1);
        assert(yasl_cpu_commit(s, NULL, 0, 20) == 0);
        assert(wait_presented(s, 20).action == YASL_PRESENTED_SHOWN);

        /* Frame B (other SHM buffer): full scene + R2, partial damage {R2}. */
        acquire_retry(s, &cf);
        fill_all(&cf, bg);
        fill_rect(&cf, 10, 10, 16, 16, c1);
        fill_rect(&cf, 34, 10, 16, 16, c2);
        struct yasl_damage d2 = {34, 10, 16, 16};
        assert(yasl_cpu_commit(s, &d2, 1, 21) == 0);
        assert(wait_presented(s, 21).action == YASL_PRESENTED_SHOWN);

        /* Frame C (first SHM buffer): full scene + R3, partial damage {R3}. */
        acquire_retry(s, &cf);
        fill_all(&cf, bg);
        fill_rect(&cf, 10, 10, 16, 16, c1);
        fill_rect(&cf, 34, 10, 16, 16, c2);
        fill_rect(&cf, 58, 10, 16, 16, c3);
        struct yasl_damage d3 = {58, 10, 16, 16};
        assert(yasl_cpu_commit(s, &d3, 1, 22) == 0);
        assert(wait_presented(s, 22).action == YASL_PRESENTED_SHOWN);

        /* Frames D and E pipelined back-to-back with disjoint partial damages:
         * even if D is skipped by Present, E's update region must carry D's damage too. */
        acquire_retry(s, &cf);
        fill_all(&cf, bg);
        fill_rect(&cf, 10, 10, 16, 16, c1);
        fill_rect(&cf, 34, 10, 16, 16, c2);
        fill_rect(&cf, 58, 10, 16, 16, c3);
        fill_rect(&cf, 10, 40, 16, 16, c4);
        struct yasl_damage d4 = {10, 40, 16, 16};
        assert(yasl_cpu_commit(s, &d4, 1, 23) == 0);

        struct yasl_cpu_frame cf2 = {0};
        assert(yasl_cpu_acquire(s, &cf2) == 0);
        fill_all(&cf2, bg);
        fill_rect(&cf2, 10, 10, 16, 16, c1);
        fill_rect(&cf2, 34, 10, 16, 16, c2);
        fill_rect(&cf2, 58, 10, 16, 16, c3);
        fill_rect(&cf2, 10, 40, 16, 16, c4);
        fill_rect(&cf2, 34, 40, 16, 16, c5);
        struct yasl_damage d5 = {34, 40, 16, 16};
        assert(yasl_cpu_commit(s, &d5, 1, 24) == 0);

        /* 4. Both buffers are busy right now: a third acquire must return -EAGAIN. */
        struct yasl_cpu_frame cf3 = {0};
        assert(yasl_cpu_acquire(s, &cf3) == -EAGAIN);

        bool got23 = false, got24 = false;
        deadline = yasl_time_ns() + 3000000000ull;
        while ((!got23 || !got24) && yasl_time_ns() < deadline) {
            yasl_event e;
            int rc = yasl_wait_event(&e, 20);
            assert(rc >= 0);
            if (rc > 0 && e.type == YASL_EVENT_PRESENTED && e.surface == s) {
                if (e.present.token == 23) {
                    assert(e.action == YASL_PRESENTED_SHOWN ||
                           e.action == YASL_PRESENTED_DISCARDED);
                    got23 = true;
                } else if (e.present.token == 24) {
                    assert(e.action == YASL_PRESENTED_SHOWN);
                    got24 = true;
                }
            }
        }
        assert(got23 && got24);

        /* Verify every region on the actual X11 window via XGetImage. */
        assert(x11_window_pixel(dpy, win, 2, 2) == (bg & 0x00ffffffu));
        assert(x11_window_pixel(dpy, win, 18, 18) == (c1 & 0x00ffffffu));
        assert(x11_window_pixel(dpy, win, 42, 18) == (c2 & 0x00ffffffu));
        assert(x11_window_pixel(dpy, win, 66, 18) == (c3 & 0x00ffffffu));
        assert(x11_window_pixel(dpy, win, 18, 48) == (c4 & 0x00ffffffu));
        assert(x11_window_pixel(dpy, win, 42, 48) == (c5 & 0x00ffffffu));
    }

    /* 5. Rapid resize stress with in-flight commits: 0 X11 errors and valid final frame. */
    {
        uint64_t next_tok = 100;
        for (int i = 0; i < 20; i++) {
            int w = 100 + (i % 7) * 23;
            int h = 80 + (i % 5) * 19;
            assert(yasl_surface_request_size(s, w, h) == 0);
            struct yasl_cpu_frame cf = {0};
            int rc = yasl_cpu_acquire(s, &cf);
            assert(rc == 0 || rc == -EAGAIN);
            if (rc == 0) {
                fill_all(&cf, 0xff304050u + (uint32_t)i * 0x020202u);
                assert(yasl_cpu_commit(s, NULL, 0, next_tok++) == 0);
            }
            yasl_event e;
            assert(yasl_wait_event(&e, 5) >= 0);
        }
        /* Settle on final size and verify a clean commit + readback. */
        assert(yasl_surface_request_size(s, 160, 120) == 0);
        deadline = yasl_time_ns() + 3000000000ull;
        while (yasl_time_ns() < deadline) {
            struct yasl_surface_info info = yasl_surface_get_info(s);
            if (info.width == 160 && info.height == 120)
                break;
            yasl_event e;
            assert(yasl_wait_event(&e, 20) >= 0);
        }
        struct yasl_surface_info info = yasl_surface_get_info(s);
        assert(info.width == 160 && info.height == 120);

        struct yasl_cpu_frame cf = {0};
        acquire_retry(s, &cf);
        assert(cf.pixel_width == info.pixel_width && cf.pixel_height == info.pixel_height);
        fill_all(&cf, 0xff778899u);
        uint64_t final_tok = next_tok++;
        assert(yasl_cpu_commit(s, NULL, 0, final_tok) == 0);
        assert(wait_presented(s, final_tok).action == YASL_PRESENTED_SHOWN);
        assert(x11_window_pixel(dpy, win, 10, 10) == 0x778899u);
    }

    XSync(dpy, False);
    assert(x11_error_count == 0);

    assert(yasl_surface_destroy(s) == 0);
    XSync(dpy, False);
    assert(x11_error_count == 0);
    assert(yasl_shutdown() == 0);

    /* Confirm zero leaked SysV SHM segments owned by this process. */
    int shm_left = count_own_sysv_shm();
    for (int tries = 0; tries < 20 && shm_left > 0; tries++) {
        struct timespec pause = {.tv_nsec = 10000000};
        nanosleep(&pause, NULL);
        shm_left = count_own_sysv_shm();
    }
    if (shm_left > 0) {
        fprintf(stderr, "leaked %d SysV SHM segments after teardown\n", shm_left);
        return 1;
    }

    puts("live X11 CPU PresentPixmap test passed");
    return 0;
}
