/* Public-API wire regression tests for Wayland SHM buffering, scaling, pacing,
 * and fixed-size limits. */
#define _GNU_SOURCE

#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(disable_sanitizer_instrumentation)
#define NO_SAN __attribute__((disable_sanitizer_instrumentation))
#else
#define NO_SAN __attribute__((no_sanitize("address", "undefined", "thread")))
#endif
#else
#define NO_SAN __attribute__((no_sanitize_address, no_sanitize_undefined, no_sanitize("thread")))
#endif

static _Atomic bool g_fail_pres_clock;
static _Atomic int g_fail_pres_clk_id = CLOCK_BOOTTIME;
static _Atomic int g_fail_pres_hits;
static _Atomic uintptr_t g_real_clock_gettime;

static _Atomic bool g_fail_memfd;
static _Atomic int g_fail_memfd_hits;
static _Atomic uintptr_t g_real_memfd_create;

/* Keep interposers hidden so sanitizer runtimes and shared libraries do not
 * resolve through them while static libyasl calls bind here. */
__attribute__((visibility("hidden"))) NO_SAN
int clock_gettime(clockid_t clk, struct timespec *ts)
{
    if (atomic_load(&g_fail_pres_clock) &&
        clk == (clockid_t)atomic_load(&g_fail_pres_clk_id)) {
        atomic_fetch_add(&g_fail_pres_hits, 1);
        errno = EINVAL;
        return -1;
    }
    uintptr_t addr = atomic_load(&g_real_clock_gettime);
    if (!addr) {
        void *sym = dlsym(RTLD_NEXT, "clock_gettime");
        assert(sym != NULL);
        addr = (uintptr_t)sym;
        atomic_store(&g_real_clock_gettime, addr);
    }
    union {
        uintptr_t u;
        int (*fn)(clockid_t, struct timespec *);
    } real_fn = {.u = addr};
    return real_fn.fn(clk, ts);
}

__attribute__((visibility("hidden"))) NO_SAN
int memfd_create(const char *name, unsigned int flags)
{
    if (atomic_load(&g_fail_memfd)) {
        atomic_fetch_add(&g_fail_memfd_hits, 1);
        errno = ENOMEM;
        return -1;
    }
    uintptr_t addr = atomic_load(&g_real_memfd_create);
    if (!addr) {
        void *sym = dlsym(RTLD_NEXT, "memfd_create");
        assert(sym != NULL);
        addr = (uintptr_t)sym;
        atomic_store(&g_real_memfd_create, addr);
    }
    union {
        uintptr_t u;
        int (*fn)(const char *, unsigned int);
    } real_fn = {.u = addr};
    return real_fn.fn(name, flags);
}

static uint32_t commit_cpu_frame(struct mc *mc, yasl_surface *s, uint32_t surf_id,
                                 uint32_t pixel, struct yasl_cpu_frame *out)
{
    struct yasl_cpu_frame frame = {0};
    assert(yasl_cpu_acquire(s, &frame) == 0);
    mc_fill_cpu_frame(&frame, pixel);
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_cpu_commit(s, NULL, 0, 0) == 0);
    assert(mc_wait_obj_request(mc, surf_id, MC_OP_SURFACE_COMMIT, seq, 0, NULL));
    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, surf_id, &si));
    if (out)
        *out = frame;
    return si.last_buffer_id;
}

static bool wait_window_scale(yasl_surface *surface, double scale)
{
    return mc_wait_window_scale(surface, scale, 0);
}

struct ptr_match {
    yasl_surface *surface;
    unsigned action;
};

static bool match_pointer_action(const yasl_event *ev, void *ud)
{
    const struct ptr_match *m = ud;
    return ev->type == YASL_EVENT_POINTER &&
           ev->surface == m->surface &&
           ev->action == m->action;
}

static bool wait_pointer_action(yasl_surface *surface, unsigned action)
{
    struct ptr_match m = {.surface = surface, .action = action};
    yasl_event ev;
    return mc_wait_event_matching(&ev, match_pointer_action, &m, 0);
}

static yasl_surface *open_popup_on(struct mc *mc, yasl_surface *parent, uint32_t parent_id,
                                   int width, int height, struct mc_surface_info *popup_si_out)
{
    assert(mc_wait_seat(mc, 0, MC_SEAT_HAS_POINTER, 0, NULL));
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), parent_id, 20.0, 20.0));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_frame(mc, 0));
    assert(wait_pointer_action(parent, YASL_POINTER_DOWN));

    struct yasl_popup_options popts = {
        .width = width,
        .height = height,
        .x = 10.0,
        .y = 10.0,
        .anchor_width = 20.0,
        .anchor_height = 20.0,
        .anchor = YASL_EDGE_BOTTOM | YASL_EDGE_LEFT,
        .gravity = YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT,
    };
    yasl_surface *popup = yasl_popup_create(parent, &popts);
    assert(popup != NULL);
    mc_display_flush(popup);

    struct mc_surface_info psi = {0};
    assert(mc_wait_popup(mc, 0, 0, &psi));
    assert(mc_display_roundtrip(popup) == 0);
    mc_drain_events(NULL, 0, 0);

    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 110, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_RELEASED));
    assert(mc_send_pointer_frame(mc, 0));
    assert(wait_pointer_action(parent, YASL_POINTER_UP));
    mc_drain_events(NULL, 0, 0);

    if (popup_si_out)
        *popup_si_out = psi;
    return popup;
}

/* Finding 1: double-buffer rotation note (F1a), discard recovery (F1b-discard),
 * buffer exhaustion (-EAGAIN) and buffer_prepare failure recovery (F1b-prepare-fail). */
static int test_finding_1(void)
{
    int failures = 0;
    struct mc_config cfg = {
        .manual_buffer_release = true,
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    struct yasl_surface_options opts = {
        .title = "f1",
        .width = 100,
        .height = 100,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *s = yasl_surface_create(&opts);
    assert(s != NULL);
    uint32_t surf_id = mc_surface_id(s);
    assert(surf_id != 0);
    mc_drain_events(NULL, 0, 0);

    /* F1a: 3-buffer SHM rotation succeeds on frame 3 while buffers A and B stay busy. */
    struct yasl_cpu_frame f1 = {0}, f2 = {0}, f3 = {0};
    uint32_t buf_a = commit_cpu_frame(mc, s, surf_id, 0x11223344u, &f1);
    assert(f1.pixel_width == 100 && f1.pixel_height == 100 && buf_a != 0);

    uint32_t buf_b = commit_cpu_frame(mc, s, surf_id, 0x55667788u, &f2);
    assert(f2.pixels != f1.pixels && buf_b != 0 && buf_b != buf_a);

    uint32_t buf_c = commit_cpu_frame(mc, s, surf_id, 0xaabbccddu, &f3);
    assert(f3.pixels != f1.pixels && f3.pixels != f2.pixels);
    assert(buf_c != 0 && buf_c != buf_a && buf_c != buf_b);

    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, surf_id, &si));

    /* All three SHM slots are busy, so a fourth acquire must return -EAGAIN. */
    struct yasl_cpu_frame f_busy = {0};
    int busy_rc = yasl_cpu_acquire(s, &f_busy);
    if (busy_rc != -EAGAIN) {
        fprintf(stderr, "FAIL [F1b-exhausted]: expected -EAGAIN with all 3 buffers busy, got %d\n",
                busy_rc);
        failures++;
    }

    /* Release all three buffers; buffer C is the last shown slot so rotation picks buffer A next. */
    assert(mc_send_buffer_release(mc, buf_c));
    assert(mc_send_buffer_release(mc, buf_b));
    assert(mc_send_buffer_release(mc, buf_a));
    assert(mc_display_roundtrip(s) == 0);

    /* F1b-discard: acquire + discard must not commit or lose existing committed buffer contents. */
    uint32_t commits_before_discard = si.commit_count;
    struct yasl_cpu_frame f4 = {0};
    assert(yasl_cpu_acquire(s, &f4) == 0);
    /* Buffer A receives the last committed frame, which buffer C holds. */
    assert(f4.pixels == f1.pixels && f4.preserved && f4.pixels[0] == 0xaabbccddu);
    assert(yasl_cpu_acquire(s, &f_busy) == -EBUSY);
    yasl_cpu_discard(s);
    if (yasl_cpu_commit(s, NULL, 0, 0) != -EINVAL) {
        fprintf(stderr, "FAIL [F1b-discard]: commit after discard did not return -EINVAL\n");
        failures++;
    }
    assert(mc_display_roundtrip(s) == 0);
    assert(mc_get_surface(mc, surf_id, &si));
    if (si.commit_count != commits_before_discard) {
        fprintf(stderr, "FAIL [F1b-discard]: discard emitted unexpected surface commit\n");
        failures++;
    }

    struct yasl_cpu_frame f5 = {0};
    assert(yasl_cpu_acquire(s, &f5) == 0);
    if (f5.pixels != f4.pixels || !f5.preserved || f5.pixels[0] != 0xaabbccddu) {
        fprintf(stderr, "FAIL [F1b-discard]: post-discard acquire did not restore buffer A "
                "(pixel=0x%08x)\n", f5.pixels[0]);
        failures++;
    }
    mc_fill_cpu_frame(&f5, 0xdeadbeefu);
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_cpu_commit(s, NULL, 0, 0) == 0);
    assert(mc_wait_obj_request(mc, surf_id, MC_OP_SURFACE_COMMIT, seq, 0, NULL));
    assert(mc_get_surface(mc, surf_id, &si));
    assert(si.commit_count == commits_before_discard + 1 && si.last_buffer_id == buf_a);
    assert(mc_send_buffer_release(mc, buf_a));
    assert(mc_display_roundtrip(s) == 0);

    /* F1b-prepare-fail: fail memfd_create on growth so buffer_prepare fails, then
     * confirm the previously committed 100x100 slots remain intact and reusable. */
    assert(yasl_surface_request_size(s, 200, 200) == 0);
    atomic_store(&g_fail_memfd_hits, 0);
    atomic_store(&g_fail_memfd, true);
    struct yasl_cpu_frame f_fail = {0};
    int prep_rc = yasl_cpu_acquire(s, &f_fail);
    if (prep_rc != -ENOMEM || atomic_load(&g_fail_memfd_hits) <= 0) {
        fprintf(stderr, "FAIL [F1b-prepare-fail]: expected -ENOMEM from memfd fault, got %d (hits=%d)\n",
                prep_rc, atomic_load(&g_fail_memfd_hits));
        failures++;
    }
    assert(yasl_surface_request_size(s, 100, 100) == 0);
    struct yasl_cpu_frame f_recover = {0};
    int rec_rc = yasl_cpu_acquire(s, &f_recover);
    atomic_store(&g_fail_memfd, false);
    if (rec_rc != 0 || f_recover.pixels != f2.pixels || f_recover.pixels[0] != 0x55667788u) {
        fprintf(stderr, "FAIL [F1b-prepare-fail]: failed prepare corrupted existing slot "
                "(rc=%d pixel=0x%08x)\n", rec_rc,
                rec_rc == 0 && f_recover.pixels ? f_recover.pixels[0] : 0u);
        failures++;
    } else {
        seq = mc_req_seq(mc);
        assert(yasl_cpu_commit(s, NULL, 0, 0) == 0);
        assert(mc_wait_obj_request(mc, surf_id, MC_OP_SURFACE_COMMIT, seq, 0, NULL));
        assert(mc_get_surface(mc, surf_id, &si));
        assert(si.last_buffer_id == buf_b);
        assert(mc_send_buffer_release(mc, buf_b));
        assert(mc_display_roundtrip(s) == 0);
    }

    /* Confirm allocation succeeds once memfd fault injection is disabled. */
    assert(yasl_surface_request_size(s, 200, 200) == 0);
    struct yasl_cpu_frame f_big = {0};
    (void)commit_cpu_frame(mc, s, surf_id, 0x22334455u, &f_big);
    assert(f_big.pixel_width == 200 && f_big.pixel_height == 200);

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
    return failures;
}

/* Finding 3a: fixed_size at 2x scale must send logical 400x300 min/max limits,
 * not 800x600 device pixels. */
static int test_finding_3(void)
{
    int failures = 0;
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    struct yasl_surface_options opts = {
        .title = "f3a",
        .width = 400,
        .height = 300,
        .type = YASL_SURFACE_CPU,
        .fixed_size = true,
    };
    yasl_surface *s = yasl_surface_create(&opts);
    assert(s != NULL);
    uint32_t surf_id = mc_surface_id(s);
    assert(surf_id != 0);

    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, surf_id, &si));
    assert(si.toplevel_id != 0 && si.frac_scale_id != 0);
    mc_drain_events(NULL, 0, 0);

    assert(mc_send_fractional_scale(mc, si.frac_scale_id, 240));
    assert(wait_window_scale(s, 2.0));

    struct yasl_surface_info info = yasl_surface_get_info(s);
    assert(info.width == 400 && info.height == 300);
    assert(info.pixel_width == 800 && info.pixel_height == 600);
    assert(info.scale > 1.999 && info.scale < 2.001);

    uint64_t seq = mc_req_seq(mc);
    assert(yasl_surface_request_size(s, 400, 300) == 0);
    mc_display_flush(s);
    assert(mc_wait_obj_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_SET_MIN_SIZE, seq, 0, NULL));
    assert(mc_wait_obj_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_SET_MAX_SIZE, seq, 0, NULL));

    assert(mc_get_surface(mc, surf_id, &si));
    if (si.min_w != 400 || si.min_h != 300 || si.max_w != 400 || si.max_h != 300) {
        fprintf(stderr,
                "FAIL [F3a]: fixed_size at 2x sent min=(%d,%d) max=(%d,%d), expected (400,300)\n",
                si.min_w, si.min_h, si.max_w, si.max_h);
        failures++;
    }

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
    return failures;
}

/* Finding 4: clock_gettime failure on a non-monotonic presentation clock must
 * suppress wp_commit_timer_v1.set_timestamp rather than emitting an underflowed
 * or bogus timestamp. */
static int test_finding_4(void)
{
    int failures = 0;
    struct timespec probe_ts = {0};
    clockid_t pres_clock = CLOCK_BOOTTIME;
    if (clock_gettime(pres_clock, &probe_ts) != 0)
        pres_clock = CLOCK_REALTIME;
    assert(clock_gettime(pres_clock, &probe_ts) == 0);

    struct mc_config cfg = {
        .has_pres_clock = true,
        .pres_clock = (uint32_t)pres_clock,
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    struct yasl_surface_options opts = {
        .title = "f4",
        .width = 100,
        .height = 100,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *s = yasl_surface_create(&opts);
    assert(s != NULL);
    uint32_t surf_id = mc_surface_id(s);
    assert(surf_id != 0);
    mc_drain_events(NULL, 0, 0);

    /* Commit frame 1 to create presentation feedback and commit timer objects. */
    (void)commit_cpu_frame(mc, s, surf_id, 0x01020304u, NULL);
    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, surf_id, &si));
    assert(si.last_pres_fb_id != 0 && si.commit_timer_id != 0);

    /* Use a 100 ms refresh interval so next_present stays comfortably in the
     * pacing window even under sanitizer overhead. */
    const uint32_t refresh_ns = 100000000u;
    struct timespec now_pres = {0};
    assert(clock_gettime(pres_clock, &now_pres) == 0);
    assert(mc_send_presentation_presented(mc, si.last_pres_fb_id,
                                          (uint64_t)now_pres.tv_sec,
                                          (uint32_t)now_pres.tv_nsec,
                                          refresh_ns, 1, MC_PRES_KIND_VSYNC));
    assert(mc_display_roundtrip(s) == 0);

    /* Baseline frame 2 confirms wp_commit_timer_v1 pacing is active. */
    (void)commit_cpu_frame(mc, s, surf_id, 0x05060708u, NULL);
    assert(mc_get_surface(mc, surf_id, &si));
    assert(si.commit_timer_set_count == 1);
    assert(si.last_commit_timer_ns > 0 && si.last_commit_timer_ns < (1ull << 62));

    assert(clock_gettime(pres_clock, &now_pres) == 0);
    assert(mc_send_presentation_presented(mc, si.last_pres_fb_id,
                                          (uint64_t)now_pres.tv_sec,
                                          (uint32_t)now_pres.tv_nsec,
                                          refresh_ns, 2, MC_PRES_KIND_VSYNC));
    assert(mc_display_roundtrip(s) == 0);

    /* Frame 3 commits while clock_gettime(pres_clock) fails with EINVAL. */
    struct yasl_cpu_frame frame = {0};
    assert(yasl_cpu_acquire(s, &frame) == 0);
    mc_fill_cpu_frame(&frame, 0x090a0b0cu);
    uint32_t timer_sets_before = si.commit_timer_set_count;
    uint64_t seq = mc_req_seq(mc);

    atomic_store(&g_fail_pres_clk_id, (int)pres_clock);
    atomic_store(&g_fail_pres_hits, 0);
    atomic_store(&g_fail_pres_clock, true);
    int commit_rc = yasl_cpu_commit(s, NULL, 0, 0);
    atomic_store(&g_fail_pres_clock, false);

    assert(commit_rc == 0);
    assert(mc_wait_obj_request(mc, surf_id, MC_OP_SURFACE_COMMIT, seq, 0, NULL));
    assert(mc_get_surface(mc, surf_id, &si));

    if (atomic_load(&g_fail_pres_hits) <= 0) {
        fprintf(stderr, "FAIL [F4]: commit did not query presentation clock %d\n", (int)pres_clock);
        failures++;
    }
    if (si.commit_timer_set_count != timer_sets_before || si.last_commit_timer_ns >= (1ull << 62)) {
        fprintf(stderr,
                "FAIL [F4]: commit timer sent bogus timestamp %llu (count %u -> %u) on clock failure\n",
                (unsigned long long)si.last_commit_timer_ns,
                timer_sets_before, si.commit_timer_set_count);
        failures++;
    }

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
    return failures;
}

/* Finding 5: popups bind wp_fractional_scale_v1 (F5a), track wl_surface
 * preferred_buffer_scale (F5b), and follow parent scale changes (F5c). */
static int test_finding_5(void)
{
    int failures = 0;

    /* F5a and F5c with wp_fractional_scale_v1 and wp_viewporter enabled. */
    {
        struct mc *mc = mc_start(NULL);
        assert(mc != NULL);
        assert(mc_init_yasl(mc, NULL) == 0);

        struct yasl_surface_options popts = {
            .title = "f5-parent",
            .width = 400,
            .height = 300,
            .type = YASL_SURFACE_CPU,
        };
        yasl_surface *parent = yasl_surface_create(&popts);
        assert(parent != NULL);
        uint32_t parent_id = mc_surface_id(parent);
        struct mc_surface_info parent_si = {0};
        assert(mc_get_surface(mc, parent_id, &parent_si));
        assert(parent_si.frac_scale_id != 0);
        mc_drain_events(NULL, 0, 0);

        struct mc_surface_info popup_si = {0};
        yasl_surface *popup = open_popup_on(mc, parent, parent_id, 120, 80, &popup_si);
        assert(popup_si.viewport_id != 0);

        if (popup_si.frac_scale_id == 0) {
            fprintf(stderr, "FAIL [F5a]: popup did not bind wp_fractional_scale_v1\n");
            failures++;
        }

        struct yasl_surface_info pinfo = yasl_surface_get_info(popup);
        assert(pinfo.scale > 0.999 && pinfo.scale < 1.001);
        assert(pinfo.pixel_width == 120 && pinfo.pixel_height == 80);

        assert(mc_send_fractional_scale(mc, parent_si.frac_scale_id, 240));
        if (!wait_window_scale(popup, 2.0)) {
            fprintf(stderr, "FAIL [F5c]: popup did not receive scale 2.0 WINDOW event from parent\n");
            failures++;
        } else {
            struct yasl_surface_info parent_info = yasl_surface_get_info(parent);
            pinfo = yasl_surface_get_info(popup);
            assert(parent_info.scale > 1.999 && parent_info.scale < 2.001);
            if (!(pinfo.scale > 1.999 && pinfo.scale < 2.001) ||
                pinfo.pixel_width != 240 || pinfo.pixel_height != 160) {
                fprintf(stderr,
                        "FAIL [F5c]: popup info scale=%.2f px=%dx%d after parent 2x, expected 2.0 240x160\n",
                        pinfo.scale, pinfo.pixel_width, pinfo.pixel_height);
                failures++;
            }
        }

        assert(yasl_surface_destroy(popup) == 0);
        assert(yasl_surface_destroy(parent) == 0);
        assert(yasl_shutdown() == 0);
        mc_stop(mc);
    }

    /* F5b: wl_surface.preferred_buffer_scale(2) on a popup without fractional scale. */
    {
        struct mc_config cfg = {
            .no_fractional_scale = true,
            .compositor_version = 6,
        };
        struct mc *mc = mc_start(&cfg);
        assert(mc != NULL);
        assert(mc_init_yasl(mc, NULL) == 0);

        struct yasl_surface_options popts = {
            .title = "f5b-parent",
            .width = 400,
            .height = 300,
            .type = YASL_SURFACE_CPU,
        };
        yasl_surface *parent = yasl_surface_create(&popts);
        assert(parent != NULL);
        uint32_t parent_id = mc_surface_id(parent);
        mc_drain_events(NULL, 0, 0);

        struct mc_surface_info popup_si = {0};
        yasl_surface *popup = open_popup_on(mc, parent, parent_id, 120, 80, &popup_si);
        assert(popup_si.frac_scale_id == 0);

        struct yasl_surface_info pinfo = yasl_surface_get_info(popup);
        assert(pinfo.scale > 0.999 && pinfo.scale < 1.001);
        assert(pinfo.pixel_width == 120 && pinfo.pixel_height == 80);

        assert(mc_send_surface_preferred_scale(mc, popup_si.surface_id, 2));
        if (!wait_window_scale(popup, 2.0)) {
            fprintf(stderr, "FAIL [F5b]: popup ignored wl_surface.preferred_buffer_scale(2)\n");
            failures++;
        } else {
            pinfo = yasl_surface_get_info(popup);
            if (!(pinfo.scale > 1.999 && pinfo.scale < 2.001) ||
                pinfo.pixel_width != 240 || pinfo.pixel_height != 160) {
                fprintf(stderr,
                        "FAIL [F5b]: popup info scale=%.2f px=%dx%d after preferred_buffer_scale(2), "
                        "expected 2.0 240x160\n",
                        pinfo.scale, pinfo.pixel_width, pinfo.pixel_height);
                failures++;
            }
        }

        assert(yasl_surface_destroy(popup) == 0);
        assert(yasl_surface_destroy(parent) == 0);
        assert(yasl_shutdown() == 0);
        mc_stop(mc);
    }

    return failures;
}

/* Commits a frame of s with the damage rectangle rect, or full damage when rect is NULL, checks
 * the format and the damage of the commit, and releases the buffer, so the next frame reuses
 * it. Returns the committed buffer. */
static uint32_t commit_checked(struct mc *mc, yasl_surface *s, uint32_t surf_id,
                               const struct yasl_damage *rect, uint32_t format,
                               struct mc_damage_rect want)
{
    struct yasl_cpu_frame f = {0};
    assert(yasl_cpu_acquire(s, &f) == 0);
    mc_fill_cpu_frame(&f, 0xff336699u);
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_cpu_commit(s, rect, rect ? 1 : 0, 0) == 0);
    assert(mc_wait_obj_request(mc, surf_id, MC_OP_SURFACE_COMMIT, seq, 0, NULL));
    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, surf_id, &si));
    uint32_t got = 0xffffffffu;
    assert(mc_get_buffer_format(mc, si.last_buffer_id, &got));
    assert(got == format);
    assert(si.last_damage_was_buffer);
    assert(si.last_damage.x == want.x && si.last_damage.y == want.y &&
           si.last_damage.width == want.width && si.last_damage.height == want.height);
    assert(mc_send_buffer_release(mc, si.last_buffer_id));
    assert(mc_display_roundtrip(s) == 0);
    return si.last_buffer_id;
}

/* yasl_surface_set_opaque: an opaque CPU surface commits XRGB8888 buffers from the next
 * acquire on, and a non-opaque one ARGB8888. A new wl_buffer receives full damage, so damage
 * that covers only the changed pixels never meets a buffer that the compositor has not seen
 * whole; later commits of that buffer carry the damage that the application passed. */
static int test_opaque_format(void)
{
    struct mc *mc = mc_start(&(struct mc_config){ .manual_buffer_release = true });
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "opaque", .width = 100, .height = 100, .type = YASL_SURFACE_CPU,
    });
    assert(s != NULL);
    uint32_t surf_id = mc_surface_id(s);
    assert(surf_id != 0);
    mc_drain_events(NULL, 0, 0);
    const struct yasl_damage rect = {10, 20, 5, 6};
    const struct mc_damage_rect full = {0, 0, 100, 100};
    const struct mc_damage_rect part = {10, 20, 5, 6};
    uint32_t argb = commit_checked(mc, s, surf_id, &rect, WL_SHM_FORMAT_ARGB8888, full);
    assert(commit_checked(mc, s, surf_id, &rect, WL_SHM_FORMAT_ARGB8888, part) == argb);

    assert(yasl_surface_set_opaque(s, true) == 0);
    uint32_t xrgb = commit_checked(mc, s, surf_id, &rect, WL_SHM_FORMAT_XRGB8888, full);
    assert(xrgb != argb);
    assert(commit_checked(mc, s, surf_id, &rect, WL_SHM_FORMAT_XRGB8888, part) == xrgb);
    (void)commit_checked(mc, s, surf_id, NULL, WL_SHM_FORMAT_XRGB8888, full);
    /* Declaring the same opacity again preserves the buffers. */
    assert(yasl_surface_set_opaque(s, true) == 0);
    (void)commit_checked(mc, s, surf_id, &rect, WL_SHM_FORMAT_XRGB8888, part);

    assert(yasl_surface_set_opaque(s, false) == 0);
    (void)commit_checked(mc, s, surf_id, &rect, WL_SHM_FORMAT_ARGB8888, full);
    assert(mc_protocol_errors(mc) == 0);
    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
    printf("opaque format: ok\n");
    return 0;
}

/* Acquires a frame, checks whether it is preserved, and checks that preserved pixels match
 * the content that shown holds. */
static struct yasl_cpu_frame acquire_checked(yasl_surface *s, bool preserved, const uint32_t *shown)
{
    struct yasl_cpu_frame f = {0};
    assert(yasl_cpu_acquire(s, &f) == 0);
    assert(f.preserved == preserved && !f.restore);
    for (int i = 0; preserved && i < f.pixel_width * f.pixel_height; i++)
        assert(f.pixels[i] == shown[i]);
    return f;
}

/* Paints rect of the frame and of shown with color, commits it, and returns the buffer. */
static uint32_t paint_commit(struct mc *mc, yasl_surface *s, uint32_t surf_id,
                             const struct yasl_cpu_frame *f, uint32_t *shown,
                             struct yasl_damage rect, uint32_t color)
{
    for (int y = rect.y; y < rect.y + rect.height; y++)
        for (int x = rect.x; x < rect.x + rect.width; x++)
            f->pixels[y * f->pixel_width + x] = shown[y * f->pixel_width + x] = color;
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_cpu_commit(s, &rect, 1, 0) == 0);
    assert(mc_wait_obj_request(mc, surf_id, MC_OP_SURFACE_COMMIT, seq, 0, NULL));
    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, surf_id, &si));
    return si.last_buffer_id;
}

/* yasl_cpu_frame.preserved: a new buffer receives the last committed frame, so a caller can
 * paint only what changed, across buffer rotation and after a discarded frame. A resize gives
 * undefined pixels, and a caller that repaints everything stops paying for the copy. */
static int test_preserved_frames(void)
{
    enum { W = 100, H = 80 };
    static uint32_t shown[W * H];
    struct mc *mc = mc_start(&(struct mc_config){ .manual_buffer_release = true });
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "preserved", .width = W, .height = H, .type = YASL_SURFACE_CPU,
    });
    assert(s != NULL);
    uint32_t surf_id = mc_surface_id(s);
    assert(surf_id != 0);
    mc_drain_events(NULL, 0, 0);
    const struct yasl_damage full = {0, 0, W, H};

    struct yasl_cpu_frame f = acquire_checked(s, false, NULL);
    uint32_t held = paint_commit(mc, s, surf_id, &f, shown, full, 0xff101010u);
    /* Small paints at new places, while two buffers take turns. */
    for (int i = 0; i < 12; i++) {
        f = acquire_checked(s, true, shown);
        uint32_t next = paint_commit(mc, s, surf_id, &f, shown,
                                     (struct yasl_damage){ i * 7, i * 5, 9, 6 },
                                     0xff000000u + (uint32_t)i * 0x050301u);
        assert(next != held);
        assert(mc_send_buffer_release(mc, held));
        assert(mc_display_roundtrip(s) == 0);
        held = next;
    }

    /* The pixels of a discarded frame never show, so they must not reach the next one. */
    f = acquire_checked(s, true, shown);
    memset(f.pixels, 0x5a, sizeof(shown));
    yasl_cpu_discard(s);
    f = acquire_checked(s, true, shown);
    uint32_t next = paint_commit(mc, s, surf_id, &f, shown, (struct yasl_damage){ 0, 0, 1, 1 },
                                 0xffabcdefu);
    assert(mc_send_buffer_release(mc, held));
    assert(mc_display_roundtrip(s) == 0);
    held = next;

    /* Full repaints soon get buffers without a copy, and small ones get copies again. */
    int copies = 0;
    for (int i = 0; i < 40; i++) {
        assert(yasl_cpu_acquire(s, &f) == 0);
        copies += f.preserved;
        next = paint_commit(mc, s, surf_id, &f, shown, full, 0xff000000u + (uint32_t)i);
        assert(mc_send_buffer_release(mc, held));
        assert(mc_display_roundtrip(s) == 0);
        held = next;
    }
    assert(copies <= 8);
    bool resumed = false;
    for (int i = 0; i < 20 && !resumed; i++) {
        assert(yasl_cpu_acquire(s, &f) == 0);
        resumed = f.preserved;
        if (!resumed) memcpy(f.pixels, shown, sizeof(shown));
        next = paint_commit(mc, s, surf_id, &f, shown, (struct yasl_damage){ i, i, 3, 3 },
                            0xffffffffu);
        assert(mc_send_buffer_release(mc, held));
        assert(mc_display_roundtrip(s) == 0);
        held = next;
    }
    assert(resumed);
    (void)acquire_checked(s, true, shown);
    yasl_cpu_discard(s);

    assert(yasl_surface_request_size(s, W + 20, H) == 0);
    assert(mc_display_roundtrip(s) == 0);
    mc_drain_events(NULL, 0, 0);
    (void)acquire_checked(s, false, NULL);
    yasl_cpu_discard(s);
    assert(mc_protocol_errors(mc) == 0);
    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
    printf("preserved frames: ok\n");
    return 0;
}

static void test_deferred_restore(void)
{
    enum { W = 100, H = 80 };
    uint32_t shown[W * H];
    struct mc *mc = mc_start(&(struct mc_config){ .manual_buffer_release = true });
    assert(mc && mc_init_yasl(mc, NULL) == 0);
    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "restore", .width = W, .height = H, .type = YASL_SURFACE_CPU,
        .defer_cpu_restore = true,
    });
    assert(s);
    uint32_t id = mc_surface_id(s);
    mc_drain_events(NULL, 0, 0);
    const struct yasl_damage full = { 0, 0, W, H }, band = { 4, 3, 20, 7 };
    struct yasl_cpu_frame f = acquire_checked(s, false, NULL);
    uint32_t held = paint_commit(mc, s, id, &f, shown, full, 0xff111111u);
    assert(yasl_cpu_acquire(s, &f) == 0 && f.preserved && f.restore);
    yasl_cpu_discard(s);
    assert(yasl_cpu_acquire(s, &f) == 0 && f.restore);
    assert(yasl_cpu_commit(s, NULL, 0, 0) == -EINVAL);

    for (int step = 0; step < 4; step++) {
        assert(yasl_cpu_acquire(s, &f) == 0 && f.preserved && f.restore);
        if (step == 1) {
            /* The entire stale band will be overwritten. The previous contents
             * of this slot identify an unnecessary copy. */
            f.restore(s, &band, 1);
            assert(f.pixels[3 * W + 4] == 0xff111111u);
        } else {
            /* The gap in the middle must survive even though the two writes
             * together span the stale band. */
            const struct yasl_damage writes[] = {
                { 4, 3, 8, 7 }, { 15, 3, 9, 7 }, { INT32_MIN, 0, INT32_MAX, H },
            };
            if (step == 2) f.restore(s, writes, 3);
            else f.restore(s, NULL, 0);
            if (step == 2) assert(f.pixels[3 * W + 13] == shown[3 * W + 13]);
            else assert(!memcmp(f.pixels, shown, sizeof(shown)));
        }
        uint32_t next = paint_commit(mc, s, id, &f, shown, band, 0xff222222u + (uint32_t)step);
        assert(next != held && mc_send_buffer_release(mc, held));
        assert(mc_display_roundtrip(s) == 0);
        held = next;
    }
    assert(yasl_cpu_acquire(s, &f) == 0 && f.restore);
    f.restore(s, &full, 1);
    memset(f.pixels, 0, sizeof(shown));
    yasl_cpu_discard(s);
    assert(yasl_cpu_acquire(s, &f) == 0 && f.restore);
    f.restore(s, NULL, 0);
    assert(!memcmp(f.pixels, shown, sizeof(shown)));
    yasl_cpu_discard(s);
    assert(mc_protocol_errors(mc) == 0);
    assert(yasl_surface_destroy(s) == 0 && yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    int total_failures = 0;
    test_deferred_restore();
    total_failures += test_preserved_frames();
    total_failures += test_opaque_format();
    total_failures += test_finding_1();
    total_failures += test_finding_3();
    total_failures += test_finding_4();
    total_failures += test_finding_5();
    printf("Summary: %d failing check(s)\n", total_failures);
    return total_failures ? 1 : 0;
}
