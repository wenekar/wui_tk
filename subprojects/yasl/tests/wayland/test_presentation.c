/* Public-API wire tests for YASL_EVENT_PRESENTED on Wayland: token ownership, outcomes and
 * flags, clock conversion, the feedback pool, popups, GL swaps on the calling thread and on a
 * rendering thread, swaps that block in EGL, display loss, and the commit timestamp that the
 * presentation clock yields. The cases follow P1 to P14 of the presentation-feedback design,
 * and P15 covers the commit timestamp. */
#define _GNU_SOURCE

#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if !defined(YASL_HAS_WAYLAND_EGL) || YASL_HAS_WAYLAND_EGL
#define TEST_GL 1
#include "mock_egl.h"
#else
#define TEST_GL 0
#endif

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(disable_sanitizer_instrumentation)
#define NO_SAN __attribute__((disable_sanitizer_instrumentation))
#else
#define NO_SAN __attribute__((no_sanitize("address", "undefined", "thread")))
#endif
#else
#define NO_SAN __attribute__((no_sanitize_address, no_sanitize_undefined, no_sanitize("thread")))
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define COUNT_ALLOCATIONS 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
    __has_feature(memory_sanitizer)
#define COUNT_ALLOCATIONS 0
#endif
#endif
#ifndef COUNT_ALLOCATIONS
#define COUNT_ALLOCATIONS 1
#endif

/* The interposers are hidden, so only the static libyasl and this test bind to them;
 * libwayland and the sanitizer runtimes still bind the libc functions. */
static _Atomic int g_fail_clock = -1;
static _Atomic uintptr_t g_real_clock_gettime;

__attribute__((visibility("hidden"))) NO_SAN
int clock_gettime(clockid_t clk, struct timespec *ts)
{
    if ((int)clk == atomic_load(&g_fail_clock)) {
        errno = EINVAL;
        return -1;
    }
    uintptr_t addr = atomic_load(&g_real_clock_gettime);
    if (!addr) {
        addr = (uintptr_t)dlsym(RTLD_NEXT, "clock_gettime");
        assert(addr);
        atomic_store(&g_real_clock_gettime, addr);
    }
    union {
        uintptr_t u;
        int (*fn)(clockid_t, struct timespec *);
    } real = {.u = addr};
    return real.fn(clk, ts);
}

#if COUNT_ALLOCATIONS
/* Counts heap allocations that the static libyasl makes on the thread that sets t_count;
 * the mock compositor thread and libwayland allocate without being counted. */
static _Thread_local bool t_count;
static int g_allocations;
static _Atomic uintptr_t g_real_malloc, g_real_calloc, g_real_realloc;

static uintptr_t real_symbol(_Atomic uintptr_t *slot, const char *name)
{
    uintptr_t addr = atomic_load(slot);
    if (!addr) {
        addr = (uintptr_t)dlsym(RTLD_NEXT, name);
        assert(addr);
        atomic_store(slot, addr);
    }
    return addr;
}

__attribute__((visibility("hidden")))
void *malloc(size_t size)
{
    if (t_count)
        g_allocations++;
    union { uintptr_t u; void *(*fn)(size_t); } real = {.u = real_symbol(&g_real_malloc, "malloc")};
    return real.fn(size);
}

__attribute__((visibility("hidden")))
void *calloc(size_t count, size_t size)
{
    if (t_count)
        g_allocations++;
    union { uintptr_t u; void *(*fn)(size_t, size_t); } real = {
        .u = real_symbol(&g_real_calloc, "calloc")};
    return real.fn(count, size);
}

__attribute__((visibility("hidden")))
void *realloc(void *ptr, size_t size)
{
    if (t_count)
        g_allocations++;
    union { uintptr_t u; void *(*fn)(void *, size_t); } real = {
        .u = real_symbol(&g_real_realloc, "realloc")};
    return real.fn(ptr, size);
}
#endif

static uint64_t clock_now_ns(clockid_t clk)
{
    struct timespec ts = {0};
    assert(clock_gettime(clk, &ts) == 0);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static struct mc *start(const struct mc_config *cfg)
{
    struct mc *mc = mc_start(cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    return mc;
}

static void stop(struct mc *mc)
{
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
#if TEST_GL
    assert(mock_egl.window_creates == mock_egl.window_destroys);
    assert(mock_egl.context_creates == mock_egl.context_destroys);
    assert(mock_egl.surface_creates == mock_egl.surface_destroys);
#endif
}

static yasl_surface *create_window(struct mc *mc, enum yasl_surface_type type, size_t index)
{
    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "presentation", .width = 160, .height = 120, .type = type,
        .gl = {.major = 3, .minor = 3},
    });
    assert(s != NULL);
    assert(mc_wait_toplevel(mc, index, 0, NULL));
    assert(mc_display_roundtrip(s) == 0);
    mc_drain_events(NULL, 0, 0);
    return s;
}

/* Index of the latest commit of surface, which is the commit that a frame's feedback
 * attaches to. */
static size_t last_commit(struct mc *mc, yasl_surface *s)
{
    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, mc_surface_id(s), &si) && si.commit_count > 0);
    return si.commit_count - 1;
}

static void fill(const struct yasl_cpu_frame *frame)
{
    size_t stride = (size_t)frame->stride_bytes / sizeof(uint32_t);
    for (int y = 0; y < frame->pixel_height; y++)
        for (int x = 0; x < frame->pixel_width; x++)
            frame->pixels[(size_t)y * stride + (size_t)x] = 0xff204060u;
}

/* Commits a CPU frame with token and returns the feedback ID of its commit, or 0. */
static uint32_t commit_cpu(struct mc *mc, yasl_surface *s, uint64_t token)
{
    struct yasl_cpu_frame frame = {0};
    assert(yasl_cpu_acquire(s, &frame) == 0);
    fill(&frame);
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_cpu_commit(s, NULL, 0, token) == 0);
    assert(mc_wait_obj_request(mc, mc_surface_id(s), MC_OP_SURFACE_COMMIT, seq, 0, NULL));
    return mc_surface_feedback_at(mc, mc_surface_id(s), last_commit(mc, s));
}

#if TEST_GL
/* Presents a GL frame on the calling thread and returns the feedback ID of its commit. */
static uint32_t present_gl(struct mc *mc, yasl_surface *s, int interval, uint64_t token)
{
    assert(yasl_gl_make_current(s) == 0);
    assert(yasl_gl_set_swap_interval(s, interval) == 0);
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_gl_present(s, token) == 0);
    mc_display_flush(s);
    assert(mc_wait_obj_request(mc, mc_surface_id(s), MC_OP_SURFACE_COMMIT, seq, 0, NULL));
    return mc_surface_feedback_at(mc, mc_surface_id(s), last_commit(mc, s));
}
#endif

static void send_presented(struct mc *mc, yasl_surface *s, uint32_t fb, uint64_t ns,
                           uint32_t refresh, uint32_t flags)
{
    assert(fb != 0);
    assert(mc_send_presentation_presented(mc, fb, ns / 1000000000ull,
                                          (uint32_t)(ns % 1000000000ull), refresh, 7, flags));
    assert(mc_display_roundtrip(s) == 0);
}

static void send_discarded(struct mc *mc, yasl_surface *s, uint32_t fb)
{
    assert(fb != 0 && mc_send_presentation_discarded(mc, fb));
    assert(mc_display_roundtrip(s) == 0);
}

/* Delivers every event that is ready, storing the PRESENTED ones in out, and returns how
 * many PRESENTED events arrived. Other events are dropped. */
static size_t take_presented(yasl_event *out, size_t max)
{
    size_t n = 0;
    yasl_event ev;
    while (yasl_wait_event(&ev, 0) > 0) {
        if (ev.type != YASL_EVENT_PRESENTED)
            continue;
        if (n < max)
            out[n] = ev;
        n++;
    }
    return n;
}

/* Requires exactly one PRESENTED event among the ready events and returns it. */
static yasl_event one_presented(void)
{
    yasl_event ev[4];
    size_t n = take_presented(ev, 4);
    if (n != 1) {
        fprintf(stderr, "expected one PRESENTED event, got %zu\n", n);
        abort();
    }
    return ev[0];
}

static void expect_none(void)
{
    yasl_event ev[4];
    assert(take_presented(ev, 4) == 0);
}

static void expect_outcome(const yasl_event *ev, yasl_surface *s, uint64_t token,
                           enum yasl_presented outcome)
{
    assert(ev->type == YASL_EVENT_PRESENTED && ev->surface == s);
    assert(ev->present.token == token && ev->action == (unsigned)outcome);
    if (outcome != YASL_PRESENTED_SHOWN)
        assert(ev->present.presented_ns == 0 && ev->present.flags == 0);
}

/* P1, P2, P3, P12: CPU tokens report SHOWN with the compositor time, refresh, and kinds,
 * and the fixed_rate and variable_rate kinds at bind version 3; token 0 reports nothing;
 * discarded frames report DISCARDED; a refresh of 0 reports the surface's frame interval.
 * Reports can come out of commit order. */
static void test_cpu_outcomes(void)
{
    for (uint32_t version = 1; version <= 3; version++) {
        struct mc_config cfg = {.presentation_version = version};
        struct mc *mc = start(&cfg);
        yasl_surface *s = create_window(mc, YASL_SURFACE_CPU, 0);
        assert(mc_presentation_version(mc) == version);

        /* presentation-time.xml: a compositor sets fixed_rate and variable_rate only from
         * version 3. */
        bool rate_kinds = version >= 3;
        uint32_t fb = commit_cpu(mc, s, 11);
        expect_none();
        uint64_t before = yasl_time_ns();
        uint64_t shown = clock_now_ns(CLOCK_MONOTONIC) - 2000000u;
        uint32_t kinds = MC_PRES_KIND_VSYNC | MC_PRES_KIND_HW_CLOCK | MC_PRES_KIND_HW_COMPLETION |
                         MC_PRES_KIND_ZERO_COPY | (rate_kinds ? MC_PRES_KIND_FIXED_RATE : 0u);
        send_presented(mc, s, fb, shown, 16666667u, kinds);
        yasl_event ev = one_presented();
        expect_outcome(&ev, s, 11, YASL_PRESENTED_SHOWN);
        assert(ev.present.presented_ns == shown && ev.present.refresh_ns == 16666667u);
        assert(ev.present.flags == (YASL_PRESENT_VSYNC | YASL_PRESENT_HW_CLOCK |
                                    YASL_PRESENT_HW_COMPLETION | YASL_PRESENT_ZERO_COPY |
                                    (rate_kinds ? YASL_PRESENT_FIXED_RATE : 0u)));
        assert(ev.time_ns >= before && ev.time_ns <= yasl_time_ns());

        /* Undefined kind bits are dropped. */
        fb = commit_cpu(mc, s, 12);
        send_presented(mc, s, fb, clock_now_ns(CLOCK_MONOTONIC), 6944444u,
                       (rate_kinds ? MC_PRES_KIND_VARIABLE_RATE : 0u) | 0x40u);
        ev = one_presented();
        expect_outcome(&ev, s, 12, YASL_PRESENTED_SHOWN);
        assert(ev.present.flags == (rate_kinds ? YASL_PRESENT_VARIABLE_RATE : 0u));
        assert(ev.present.refresh_ns == 6944444u);

        /* Token 0 still requests feedback for pacing, and its outcome reports nothing. */
        fb = commit_cpu(mc, s, 0);
        assert(fb != 0);
        send_presented(mc, s, fb, clock_now_ns(CLOCK_MONOTONIC), 16666667u, 0);
        expect_none();

        fb = commit_cpu(mc, s, 13);
        send_discarded(mc, s, fb);
        ev = one_presented();
        expect_outcome(&ev, s, 13, YASL_PRESENTED_DISCARDED);
        assert(ev.present.refresh_ns == yasl_surface_frame_interval_ns(s));

        fb = commit_cpu(mc, s, 14);
        send_presented(mc, s, fb, clock_now_ns(CLOCK_MONOTONIC), 0, MC_PRES_KIND_VSYNC);
        ev = one_presented();
        expect_outcome(&ev, s, 14, YASL_PRESENTED_SHOWN);
        assert(ev.present.refresh_ns == yasl_surface_frame_interval_ns(s));
        assert(ev.present.refresh_ns == 16666667u);

        /* The later frame reports first; each token reports once. */
        uint32_t first = commit_cpu(mc, s, 15);
        uint32_t second = commit_cpu(mc, s, 16);
        assert(first != 0 && second != 0 && first != second);
        send_presented(mc, s, second, clock_now_ns(CLOCK_MONOTONIC), 16666667u, 0);
        ev = one_presented();
        expect_outcome(&ev, s, 16, YASL_PRESENTED_SHOWN);
        send_discarded(mc, s, first);
        ev = one_presented();
        expect_outcome(&ev, s, 15, YASL_PRESENTED_DISCARDED);

        assert(yasl_surface_destroy(s) == 0);
        stop(mc);
    }
}

/* P4: presentation clocks other than CLOCK_MONOTONIC convert to yasl_time_ns() within
 * 1 ms, and a clock that cannot be read reports UNTRACKED. */
static void test_clock_domains(void)
{
    static const clockid_t clocks[] = {CLOCK_MONOTONIC_RAW, CLOCK_BOOTTIME};
    for (size_t i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
        struct mc_config cfg = {.has_pres_clock = true, .pres_clock = (uint32_t)clocks[i]};
        struct mc *mc = start(&cfg);
        yasl_surface *s = create_window(mc, YASL_SURFACE_CPU, 0);

        uint32_t fb = commit_cpu(mc, s, 21);
        uint64_t pres = clock_now_ns(clocks[i]) - 3000000u;
        uint64_t mono = clock_now_ns(CLOCK_MONOTONIC) - 3000000u;
        send_presented(mc, s, fb, pres, 16666667u, MC_PRES_KIND_VSYNC);
        yasl_event ev = one_presented();
        expect_outcome(&ev, s, 21, YASL_PRESENTED_SHOWN);
        uint64_t diff = ev.present.presented_ns > mono ? ev.present.presented_ns - mono
                                                       : mono - ev.present.presented_ns;
        assert(diff < 1000000u);
        assert(ev.present.flags == YASL_PRESENT_VSYNC);

        fb = commit_cpu(mc, s, 22);
        pres = clock_now_ns(clocks[i]);
        atomic_store(&g_fail_clock, (int)clocks[i]);
        send_presented(mc, s, fb, pres, 16666667u, MC_PRES_KIND_VSYNC);
        atomic_store(&g_fail_clock, -1);
        ev = one_presented();
        expect_outcome(&ev, s, 22, YASL_PRESENTED_UNTRACKED);
        assert(ev.present.refresh_ns == yasl_surface_frame_interval_ns(s));

        assert(yasl_surface_destroy(s) == 0);
        stop(mc);
    }
}

static bool is_lost(const yasl_event *ev, void *ud)
{
    (void)ud;
    return ev->type == YASL_EVENT_DISPLAY_LOST;
}

/* P5: a commit that fails yields no event and requests no feedback: no acquired frame,
 * invalid damage, and an offline display. */
static void test_failed_commits(void)
{
    struct mc *mc = start(NULL);
    yasl_surface *s = create_window(mc, YASL_SURFACE_CPU, 0);
    uint64_t requests = mc_req_seq(mc);

    assert(yasl_cpu_commit(s, NULL, 0, 31) == -EINVAL);
    struct yasl_cpu_frame frame = {0};
    assert(yasl_cpu_acquire(s, &frame) == 0);
    struct yasl_damage bad = {.x = 0, .y = 0, .width = -1, .height = 4};
    assert(yasl_cpu_commit(s, &bad, 1, 32) == -EINVAL);
    assert(mc_display_roundtrip(s) == 0);
    expect_none();

    assert(yasl_cpu_acquire(s, &frame) == 0);
    mc_disconnect(mc);
    yasl_event ev;
    assert(mc_wait_event_matching(&ev, is_lost, NULL, 0));
    assert(yasl_cpu_commit(s, NULL, 0, 33) == -ENOTCONN);
    expect_none();
    assert(mc_count_kind_requests(mc, MC_OBJ_PRESENTATION, MC_OP_PRESENTATION_FEEDBACK,
                                  requests) == 0);

    assert(yasl_surface_destroy(s) == 0);
    stop(mc);
}

/* P6: a popup requests feedback only for a tagged commit. */
static void test_popup_token(void)
{
    struct mc *mc = start(NULL);
    yasl_surface *parent = create_window(mc, YASL_SURFACE_CPU, 0);
    uint32_t parent_id = mc_surface_id(parent);
    assert(mc_send_pointer_enter(mc, 0, mc_next_serial(mc), parent_id, 20.0, 20.0));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_send_pointer_button(mc, 0, mc_next_serial(mc), 100, BTN_LEFT,
                                  WL_POINTER_BUTTON_STATE_PRESSED));
    assert(mc_send_pointer_frame(mc, 0));
    assert(mc_display_roundtrip(parent) == 0);
    mc_drain_events(NULL, 0, 0);

    yasl_surface *popup = yasl_popup_create(parent, &(struct yasl_popup_options){
        .width = 64, .height = 48, .x = 10, .y = 10, .anchor_width = 4, .anchor_height = 4,
    });
    assert(popup != NULL);
    assert(mc_display_roundtrip(popup) == 0);
    assert(mc_wait_popup(mc, 0, 0, NULL));
    assert(mc_display_roundtrip(popup) == 0);
    mc_drain_events(NULL, 0, 0);

    uint64_t seq = mc_req_seq(mc);
    assert(commit_cpu(mc, popup, 0) == 0);
    assert(mc_count_kind_requests(mc, MC_OBJ_PRESENTATION, MC_OP_PRESENTATION_FEEDBACK, seq) == 0);
    uint32_t fb = commit_cpu(mc, popup, 41);
    assert(fb != 0);
    uint64_t shown = clock_now_ns(CLOCK_MONOTONIC);
    send_presented(mc, popup, fb, shown, 16666667u, MC_PRES_KIND_VSYNC);
    yasl_event ev = one_presented();
    expect_outcome(&ev, popup, 41, YASL_PRESENTED_SHOWN);
    assert(ev.present.presented_ns == shown);

    assert(yasl_surface_destroy(popup) == 0);
    assert(yasl_surface_destroy(parent) == 0);
    stop(mc);
}

/* P7: without wp_presentation, a tagged commit or swap reports UNTRACKED at once. */
static void test_no_presentation(void)
{
#if TEST_GL
    mock_egl_reset();
#endif
    struct mc_config cfg = {.no_presentation = true};
    struct mc *mc = start(&cfg);
    yasl_surface *s = create_window(mc, YASL_SURFACE_CPU, 0);
    assert(commit_cpu(mc, s, 51) == 0);
    yasl_event ev = one_presented();
    expect_outcome(&ev, s, 51, YASL_PRESENTED_UNTRACKED);
    assert(ev.present.refresh_ns == yasl_surface_frame_interval_ns(s));
#if TEST_GL
    yasl_surface *gl = create_window(mc, YASL_SURFACE_GL, 1);
    assert(present_gl(mc, gl, 1, 52) == 0);
    ev = one_presented();
    expect_outcome(&ev, gl, 52, YASL_PRESENTED_UNTRACKED);
    assert(yasl_gl_make_current(NULL) == 0);
    assert(yasl_surface_destroy(gl) == 0);
#endif
    assert(yasl_surface_destroy(s) == 0);
    stop(mc);
}

/* P8: the 17th outstanding frame evicts the oldest entry, whose token reports UNTRACKED,
 * and the pool allocates nothing on that path. The evicted proxy ignores a late outcome. */
static void test_pool_eviction(void)
{
    struct mc *mc = start(NULL);
    yasl_surface *s = create_window(mc, YASL_SURFACE_CPU, 0);

    /* Reported frames return event nodes to the queue's pool before the measured frame. */
    for (uint64_t t = 90; t < 94; t++) {
        uint32_t fb = commit_cpu(mc, s, t);
        send_presented(mc, s, fb, clock_now_ns(CLOCK_MONOTONIC), 16666667u, 0);
        yasl_event ev = one_presented();
        expect_outcome(&ev, s, t, YASL_PRESENTED_SHOWN);
    }

    /* The roundtrips dispatch the buffer releases, so every frame finds a free buffer. */
    uint32_t fbs[17] = {0};
    for (int i = 0; i < 16; i++) {
        fbs[i] = commit_cpu(mc, s, 101 + (uint64_t)i);
        assert(mc_display_roundtrip(s) == 0);
    }
    expect_none();

    struct yasl_cpu_frame frame = {0};
#if COUNT_ALLOCATIONS
    g_allocations = 0;
    t_count = true;
#endif
    int acquired = yasl_cpu_acquire(s, &frame);
    if (acquired == 0) {
        fill(&frame);
        acquired = yasl_cpu_commit(s, NULL, 0, 117);
    }
#if COUNT_ALLOCATIONS
    t_count = false;
    if (g_allocations != 0) {
        fprintf(stderr, "a CPU frame that evicts feedback made %d allocations\n", g_allocations);
        abort();
    }
#endif
    assert(acquired == 0);
    mc_display_flush(s);
    assert(mc_display_roundtrip(s) == 0);
    fbs[16] = mc_surface_feedback_at(mc, mc_surface_id(s), last_commit(mc, s));
    yasl_event ev = one_presented();
    expect_outcome(&ev, s, 101, YASL_PRESENTED_UNTRACKED);

    send_presented(mc, s, fbs[0], clock_now_ns(CLOCK_MONOTONIC), 16666667u, 0);
    expect_none();
    send_presented(mc, s, fbs[16], clock_now_ns(CLOCK_MONOTONIC), 16666667u, 0);
    ev = one_presented();
    expect_outcome(&ev, s, 117, YASL_PRESENTED_SHOWN);
    send_discarded(mc, s, fbs[1]);
    ev = one_presented();
    expect_outcome(&ev, s, 102, YASL_PRESENTED_DISCARDED);

    assert(yasl_surface_destroy(s) == 0);
    stop(mc);
}

#if TEST_GL
struct render_job {
    yasl_surface *surface;
    uint64_t first_token;
    int frames, interval;
    /* Number of frames that the rendering thread can present beyond answered, the count of
     * frames whose outcome the owner thread has sent. At 2 the feedback pool never evicts. */
    int ahead;
    _Atomic int answered;
    _Atomic int presented;
    int status;
};

static void *render_frames(void *arg)
{
    struct render_job *job = arg;
    job->status = yasl_gl_make_current(job->surface);
    if (!job->status)
        job->status = yasl_gl_set_swap_interval(job->surface, job->interval);
    for (int i = 0; i < job->frames && !job->status; i++) {
        while (atomic_load(&job->answered) + job->ahead <= i)
            nanosleep(&(struct timespec){.tv_nsec = 100000}, NULL);
        job->status = yasl_gl_present(job->surface, job->first_token + (uint64_t)i);
        atomic_fetch_add(&job->presented, 1);
    }
    yasl_gl_make_current(NULL);
    return NULL;
}

/* The time that the owner thread sends for the frame of token index idx, as presented_ns. */
static uint64_t frame_time_ns(uint64_t idx) { return 1000000000ull + idx; }

/* Records the rendering-thread reports in out; each token must report once, with the
 * outcome and, when shown, the time that the owner thread sent for its frame. */
static int note_reports(const struct render_job *job, const yasl_event *out, size_t n, bool *seen)
{
    for (size_t k = 0; k < n; k++) {
        uint64_t idx = out[k].present.token - job->first_token;
        assert(idx < (uint64_t)job->frames && !seen[idx]);
        assert(out[k].action == (idx % 3 == 2 ? YASL_PRESENTED_DISCARDED : YASL_PRESENTED_SHOWN));
        assert(out[k].action != YASL_PRESENTED_SHOWN ||
               out[k].present.presented_ns == frame_time_ns(idx));
        seen[idx] = true;
    }
    return (int)n;
}

struct feedback_wait {
    uint32_t surface_id;
    size_t commit;
};

static bool feedback_ready(struct mc *mc, void *ud)
{
    const struct feedback_wait *w = ud;
    return mc_surface_feedback_at(mc, w->surface_id, w->commit) != 0;
}

/* Records the reports of a rendering thread that runs ahead; each token must report once,
 * SHOWN with the time that the owner thread sent for its frame, or UNTRACKED when a later swap
 * evicted its entry. A handler that put an evicted frame's outcome on the entry that reused
 * its slot would report the wrong time. */
static int note_evicting_reports(const struct render_job *job, const yasl_event *out, size_t n,
                                 bool *seen)
{
    for (size_t k = 0; k < n; k++) {
        uint64_t idx = out[k].present.token - job->first_token;
        assert(idx < (uint64_t)job->frames && !seen[idx]);
        assert(out[k].action == YASL_PRESENTED_SHOWN || out[k].action == YASL_PRESENTED_UNTRACKED);
        assert(out[k].action != YASL_PRESENTED_SHOWN ||
               out[k].present.presented_ns == frame_time_ns(idx));
        seen[idx] = true;
    }
    return (int)n;
}

/* P9: a rendering thread that runs more frames ahead of the outcomes than the feedback pool
 * has slots evicts entries while the owner thread dispatches outcomes for them, which TSan
 * checks for races on the pool slots; each token still reports once. */
static void test_gl_thread_eviction(struct mc *mc, yasl_surface *s)
{
    enum { FRAMES = 96 };
    struct render_job job = {
        .surface = s, .first_token = 1001, .frames = FRAMES, .interval = 0, .ahead = 20};
    size_t base = last_commit(mc, s) + 1;
    pthread_t thread;
    assert(pthread_create(&thread, NULL, render_frames, &job) == 0);
    bool seen[FRAMES] = {false};
    yasl_event out[FRAMES];
    int reports = 0;
    for (int i = 0; i < FRAMES; i++) {
        struct feedback_wait w = {mc_surface_id(s), base + (size_t)i};
        assert(mc_wait_until(mc, feedback_ready, &w, 5000));
        uint32_t fb = mc_surface_feedback_at(mc, w.surface_id, w.commit);
        assert(mc_send_presentation_presented(mc, fb, 1, (uint32_t)i, 16666667u, 1, 0));
        atomic_fetch_add(&job.answered, 1);
        reports += note_evicting_reports(&job, out, take_presented(out, FRAMES), seen);
    }
    assert(pthread_join(thread, NULL) == 0);
    assert(job.status == 0 && atomic_load(&job.presented) == FRAMES);
    for (int tries = 0; reports < FRAMES && tries < 200; tries++) {
        assert(mc_display_roundtrip(s) == 0);
        reports += note_evicting_reports(&job, out, take_presented(out, FRAMES), seen);
    }
    assert(reports == FRAMES);
}

/* P9: GL tokens report at intervals 1 and 0; a failed swap reports nothing and its
 * orphaned feedback, which attaches to the next commit, is ignored; a rendering thread
 * presents while the owner thread receives the outcomes. */
static void test_gl_tokens(void)
{
    mock_egl_reset();
    struct mc *mc = start(NULL);
    yasl_surface *s = create_window(mc, YASL_SURFACE_GL, 0);

    for (int interval = 1; interval >= 0; interval--) {
        uint64_t token = 201 + (uint64_t)(1 - interval);
        uint32_t fb = present_gl(mc, s, interval, token);
        uint64_t shown = clock_now_ns(CLOCK_MONOTONIC);
        send_presented(mc, s, fb, shown, 16666667u, MC_PRES_KIND_VSYNC);
        yasl_event ev = one_presented();
        expect_outcome(&ev, s, token, YASL_PRESENTED_SHOWN);
        assert(ev.present.presented_ns == shown);
    }

    uint64_t seq = mc_req_seq(mc);
    mock_egl.fail_swap = true;
    assert(yasl_gl_present(s, 203) < 0);
    mock_egl.fail_swap = false;
    mc_display_flush(s);
    assert(mc_wait_request(mc, MC_OBJ_PRESENTATION, MC_OP_PRESENTATION_FEEDBACK, seq, 0, NULL));
    expect_none();
    uint32_t orphan = present_gl(mc, s, 1, 204);
    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, mc_surface_id(s), &si));
    assert(orphan != 0 && si.last_pres_fb_id != orphan);
    send_presented(mc, s, orphan, clock_now_ns(CLOCK_MONOTONIC), 16666667u, 0);
    expect_none();
    send_presented(mc, s, si.last_pres_fb_id, clock_now_ns(CLOCK_MONOTONIC), 16666667u, 0);
    yasl_event ev = one_presented();
    expect_outcome(&ev, s, 204, YASL_PRESENTED_SHOWN);

    /* The owner thread sends each frame's outcome while the next swaps run. */
    assert(yasl_gl_make_current(NULL) == 0);
    enum { FRAMES = 24 };
    struct render_job job = {
        .surface = s, .first_token = 301, .frames = FRAMES, .interval = 1, .ahead = 2};
    size_t base = last_commit(mc, s) + 1;
    pthread_t thread;
    assert(pthread_create(&thread, NULL, render_frames, &job) == 0);
    bool seen[FRAMES] = {false};
    yasl_event out[FRAMES];
    int reports = 0;
    for (int i = 0; i < FRAMES; i++) {
        struct feedback_wait w = {mc_surface_id(s), base + (size_t)i};
        assert(mc_wait_until(mc, feedback_ready, &w, 5000));
        uint32_t fb = mc_surface_feedback_at(mc, w.surface_id, w.commit);
        if (i % 3 == 2)
            assert(mc_send_presentation_discarded(mc, fb));
        else
            assert(mc_send_presentation_presented(mc, fb, 1, (uint32_t)i, 16666667u, 1, 0));
        atomic_fetch_add(&job.answered, 1);
        reports += note_reports(&job, out, take_presented(out, FRAMES), seen);
    }
    assert(pthread_join(thread, NULL) == 0);
    assert(job.status == 0 && atomic_load(&job.presented) == FRAMES);
    for (int tries = 0; reports < FRAMES && tries < 200; tries++) {
        assert(mc_display_roundtrip(s) == 0);
        reports += note_reports(&job, out, take_presented(out, FRAMES), seen);
    }
    assert(reports == FRAMES);

    test_gl_thread_eviction(mc, s);
    assert(yasl_surface_destroy(s) == 0);
    stop(mc);
}
#endif

/* P10: a display loss reports every pending token UNTRACKED ahead of DISPLAY_LOST, and a
 * frame submitted after the loss reports nothing. */
static void test_disconnect(void)
{
#if TEST_GL
    mock_egl_reset();
#endif
    struct mc *mc = start(NULL);
    yasl_surface *s = create_window(mc, YASL_SURFACE_CPU, 0);
    assert(commit_cpu(mc, s, 401) != 0);
#if TEST_GL
    yasl_surface *gl = create_window(mc, YASL_SURFACE_GL, 1);
    assert(present_gl(mc, gl, 1, 402) != 0);
    assert(yasl_gl_make_current(NULL) == 0);
#endif
    expect_none();
    mc_disconnect(mc);
    bool lost = false;
    int untracked = 0;
    yasl_event ev;
    for (int tries = 0; !lost && tries < 400; tries++) {
        if (yasl_wait_event(&ev, 10) <= 0)
            continue;
        if (ev.type == YASL_EVENT_DISPLAY_LOST) {
            lost = true;
        } else if (ev.type == YASL_EVENT_PRESENTED) {
            assert(ev.action == YASL_PRESENTED_UNTRACKED);
            assert(ev.present.token == 401 || ev.present.token == 402);
            untracked++;
        }
    }
    assert(lost);
    assert(untracked == 1 + TEST_GL);
    struct yasl_cpu_frame frame = {0};
    assert(yasl_cpu_acquire(s, &frame) == -ENOTCONN);
#if TEST_GL
    assert(yasl_gl_present(gl, 403) == -ENOTCONN);
#endif
    expect_none();

#if TEST_GL
    assert(yasl_surface_destroy(gl) == 0);
#endif
    assert(yasl_surface_destroy(s) == 0);
    stop(mc);
}

/* P11: destroying a surface with pending tokens reports nothing for them. */
static void test_destroy_pending(void)
{
#if TEST_GL
    mock_egl_reset();
#endif
    struct mc *mc = start(NULL);
    yasl_surface *s = create_window(mc, YASL_SURFACE_CPU, 0);
    uint32_t fb = commit_cpu(mc, s, 501);
    assert(commit_cpu(mc, s, 502) != 0);
#if TEST_GL
    yasl_surface *gl = create_window(mc, YASL_SURFACE_GL, 1);
    assert(present_gl(mc, gl, 1, 503) != 0);
    assert(yasl_gl_make_current(NULL) == 0);
    assert(yasl_surface_destroy(gl) == 0);
#endif
    yasl_surface *other = create_window(mc, YASL_SURFACE_CPU, 1 + TEST_GL);
    assert(yasl_surface_destroy(s) == 0);
    assert(mc_send_presentation_presented(mc, fb, 1, 0, 16666667u, 1, 0));
    assert(mc_display_roundtrip(other) == 0);
    expect_none();
    assert(yasl_surface_destroy(other) == 0);
    stop(mc);
}

#if TEST_GL
struct blocked_swap {
    yasl_surface *surface;
    uint64_t token;
    int status;
    /* yasl_time_ns() when yasl_gl_present returned. */
    uint64_t returned_ns;
};

static void *swap_once(void *arg)
{
    struct blocked_swap *job = arg;
    job->status = yasl_gl_make_current(job->surface);
    if (!job->status)
        job->status = yasl_gl_present(job->surface, job->token);
    job->returned_ns = yasl_time_ns();
    yasl_gl_make_current(NULL);
    return NULL;
}

/* Presents without a separate yasl_gl_make_current call, so the swap makes the context
 * current itself under the surface's swap lock. */
static void *present_once(void *arg)
{
    struct blocked_swap *job = arg;
    job->status = yasl_gl_present(job->surface, job->token);
    job->returned_ns = yasl_time_ns();
    yasl_gl_make_current(NULL);
    return NULL;
}

struct commit_wait {
    uint32_t surface_id;
    uint32_t commits;
};

static bool committed(struct mc *mc, void *ud)
{
    const struct commit_wait *w = ud;
    struct mc_surface_info si = {0};
    return mc_get_surface(mc, w->surface_id, &si) && si.commit_count > w->commits;
}

/* Starts a swap with token on a rendering thread and waits until EGL blocks it after the
 * swap's commit reached the compositor. Returns the feedback ID of that commit. */
static uint32_t start_blocked_swap(struct mc *mc, yasl_surface *s, struct blocked_swap *job,
                                   pthread_t *thread)
{
    struct mc_surface_info si = {0};
    assert(mc_get_surface(mc, mc_surface_id(s), &si));
    struct commit_wait w = {mc_surface_id(s), si.commit_count};
    mock_egl.block_swap = true;
    assert(pthread_create(thread, NULL, swap_once, job) == 0);
    assert(mock_egl_wait_blocked(5000));
    assert(mc_wait_until(mc, committed, &w, 5000));
    return mc_surface_feedback_at(mc, w.surface_id, w.commits);
}

/* P13: an outcome that arrives while EGL blocks the swap is delivered once, by the settle
 * after the swap returns; feedback handlers do not wait for the swap. A failed swap reports
 * nothing. */
static void test_gl_blocked_swap(void)
{
    mock_egl_reset();
    struct mc_config cfg = {.manual_frame_done = true};
    struct mc *mc = start(&cfg);
    yasl_surface *s = create_window(mc, YASL_SURFACE_GL, 0);

    struct blocked_swap job = {.surface = s, .token = 601};
    pthread_t thread;
    uint32_t fb = start_blocked_swap(mc, s, &job, &thread);
    uint64_t shown = clock_now_ns(CLOCK_MONOTONIC);
    send_presented(mc, s, fb, shown, 16666667u, MC_PRES_KIND_VSYNC);
    expect_none();
    mock_egl_release();
    assert(pthread_join(thread, NULL) == 0);
    assert(job.status == 0);
    yasl_event ev = one_presented();
    expect_outcome(&ev, s, 601, YASL_PRESENTED_SHOWN);
    assert(ev.present.presented_ns == shown && ev.present.flags == YASL_PRESENT_VSYNC);

    mock_egl.block_swap = false;
    uint64_t seq = mc_req_seq(mc);
    mock_egl.fail_swap = true;
    job = (struct blocked_swap){.surface = s, .token = 602};
    assert(pthread_create(&thread, NULL, swap_once, &job) == 0);
    assert(pthread_join(thread, NULL) == 0);
    mock_egl.fail_swap = false;
    assert(job.status < 0);
    mc_display_flush(s);
    assert(mc_wait_request(mc, MC_OBJ_PRESENTATION, MC_OP_PRESENTATION_FEEDBACK, seq, 0, NULL));
    assert(mc_display_roundtrip(s) == 0);
    expect_none();

    assert(yasl_surface_destroy(s) == 0);
    stop(mc);
}

/* P14: a display loss while EGL blocks a swap reports the swap's claimed token UNTRACKED
 * exactly once, after DISPLAY_LOST, when the settle runs; a call made after the loss fails
 * the common offline check before it reaches the backend, and reports nothing. */
static void test_gl_loss_race(void)
{
    mock_egl_reset();
    struct mc_config cfg = {.manual_frame_done = true};
    struct mc *mc = start(&cfg);
    yasl_surface *s = create_window(mc, YASL_SURFACE_GL, 0);
    yasl_surface *cpu = create_window(mc, YASL_SURFACE_CPU, 1);
    assert(commit_cpu(mc, cpu, 701) != 0);

    struct blocked_swap job = {.surface = s, .token = 702};
    pthread_t thread;
    assert(start_blocked_swap(mc, s, &job, &thread) != 0);
    mc_disconnect(mc);
    /* The loss reports the CPU token at once. The swap's token waits for the settle, so
     * nothing reports it before DISPLAY_LOST. */
    yasl_event ev;
    int cpu_reports = 0;
    for (;;) {
        assert(yasl_wait_event(&ev, 2000) == 1);
        if (ev.type == YASL_EVENT_DISPLAY_LOST)
            break;
        if (ev.type == YASL_EVENT_PRESENTED) {
            expect_outcome(&ev, cpu, 701, YASL_PRESENTED_UNTRACKED);
            cpu_reports++;
        }
    }
    assert(cpu_reports == 1);
    /* Release the swap before the next step: the reconnect timer releases the native
     * surfaces, which waits for the swap. */
    mock_egl_release();
    assert(pthread_join(thread, NULL) == 0);
    assert(job.status == 0);
    mock_egl.block_swap = false;
    ev = one_presented();
    expect_outcome(&ev, s, 702, YASL_PRESENTED_UNTRACKED);

    job = (struct blocked_swap){.surface = s, .token = 703};
    assert(pthread_create(&thread, NULL, swap_once, &job) == 0);
    assert(pthread_join(thread, NULL) == 0);
    assert(job.status == -ENOTCONN);
    expect_none();

    assert(yasl_surface_destroy(cpu) == 0);
    assert(yasl_surface_destroy(s) == 0);
    stop(mc);
}

/* P14: a swap that passed the common offline check before the loss, but reaches the backend
 * after it, finds the display offline and claims nothing, so yasl_gl_present reports the
 * token UNTRACKED before it returns instead of leaving it for the reconnect. */
static void test_gl_late_claim(void)
{
    mock_egl_reset();
    struct mc *mc = start(NULL);
    yasl_surface *s = create_window(mc, YASL_SURFACE_GL, 0);

    struct blocked_swap job = {.surface = s, .token = 704};
    mock_egl.block_make_current = true;
    pthread_t thread;
    assert(pthread_create(&thread, NULL, present_once, &job) == 0);
    assert(mock_egl_wait_blocked(5000));
    mc_disconnect(mc);
    yasl_event ev;
    for (;;) {
        assert(yasl_wait_event(&ev, 2000) == 1);
        assert(ev.type != YASL_EVENT_PRESENTED);
        if (ev.type == YASL_EVENT_DISPLAY_LOST)
            break;
    }
    /* Release the swap before the next step: the reconnect timer releases the native
     * surfaces, which waits for the swap. */
    mock_egl_release();
    assert(pthread_join(thread, NULL) == 0);
    mock_egl.block_make_current = false;
    assert(job.status == 0);
    ev = one_presented();
    expect_outcome(&ev, s, 704, YASL_PRESENTED_UNTRACKED);
    assert(ev.time_ns <= job.returned_ns);

    assert(yasl_surface_destroy(s) == 0);
    stop(mc);
}
#endif

/* Commits a CPU frame or presents a GL frame with token 0 and returns its feedback ID. */
static uint32_t paced_frame(struct mc *mc, yasl_surface *s, bool gl)
{
#if TEST_GL
    if (gl)
        return present_gl(mc, s, 1, 0);
#else
    (void)gl;
#endif
    return commit_cpu(mc, s, 0);
}

/* P15: a commit aims its timestamp a quarter refresh ahead of the refresh after the last
 * presentation (design 3.2.2), so the compositor's comparison with its predicted refresh
 * cannot put the frame one refresh late, and a commit after a variable_rate presentation
 * carries no timestamp. The mock presentation clock is CLOCK_MONOTONIC, so the timestamp is
 * exact. */
static void test_commit_timestamp(void)
{
    /* At 200 ms, the next refresh comes after each commit, even under sanitizers. */
    const uint32_t refresh = 200000000u;
    for (int gl = 0; gl <= TEST_GL; gl++) {
#if TEST_GL
        mock_egl_reset();
#endif
        struct mc *mc = start(NULL);
        yasl_surface *s = create_window(mc, gl ? YASL_SURFACE_GL : YASL_SURFACE_CPU, 0);
        uint32_t id = mc_surface_id(s);
        struct mc_surface_info si = {0};
        uint32_t fb = paced_frame(mc, s, gl);
        uint64_t shown = clock_now_ns(CLOCK_MONOTONIC);
        send_presented(mc, s, fb, shown, refresh, MC_PRES_KIND_VSYNC | MC_PRES_KIND_FIXED_RATE);
        fb = paced_frame(mc, s, gl);
        assert(mc_get_surface(mc, id, &si));
        assert(si.commit_timer_set_count == 1);
        assert(si.last_commit_timer_ns == shown + refresh - refresh / 4);

        send_presented(mc, s, fb, clock_now_ns(CLOCK_MONOTONIC), refresh,
                       MC_PRES_KIND_VSYNC | MC_PRES_KIND_VARIABLE_RATE);
        fb = paced_frame(mc, s, gl);
        assert(mc_get_surface(mc, id, &si));
        assert(si.commit_timer_set_count == 1);

        /* Without a rate kind, as from a version 2 compositor, the display can refresh at a
         * fixed rate, so the commit is timed again. */
        shown = clock_now_ns(CLOCK_MONOTONIC);
        send_presented(mc, s, fb, shown, refresh, MC_PRES_KIND_VSYNC);
        (void)paced_frame(mc, s, gl);
        assert(mc_get_surface(mc, id, &si));
        assert(si.commit_timer_set_count == 2);
        assert(si.last_commit_timer_ns == shown + refresh - refresh / 4);

#if TEST_GL
        if (gl)
            assert(yasl_gl_make_current(NULL) == 0);
#endif
        mc_drain_events(NULL, 0, 0);
        assert(yasl_surface_destroy(s) == 0);
        stop(mc);
    }
}

int main(void)
{
    /* libwayland retries a lost connection through WAYLAND_DISPLAY once WAYLAND_SOCKET is
     * consumed, so the loss cases must not reach the session's compositor. */
    setenv("WAYLAND_DISPLAY", "yasl-test-no-such-display", 1);
    test_cpu_outcomes();
    test_clock_domains();
    test_failed_commits();
    test_popup_token();
    test_no_presentation();
    test_pool_eviction();
#if TEST_GL
    test_gl_tokens();
#endif
    test_disconnect();
    test_destroy_pending();
#if TEST_GL
    test_gl_blocked_swap();
    test_gl_loss_race();
    test_gl_late_claim();
#endif
    test_commit_timestamp();
    puts("presentation: all cases passed");
    return 0;
}
