/* White-box tests of the host frame pacer: plans per frame kind and rate, phase eligibility,
 * convergence against a model display, including latch leads of more than one refresh and a
 * lead that shrinks, steady hits, ring overflow, concurrent producers, the storage assertion,
 * and allocation-free operation. On glibc builds without a sanitizer, the test replaces
 * malloc, calloc, and realloc to count calls. */

#include <stdlib.h>

#include "host/pacer.h"
#include "wui_tk/host_spi.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* ThreadSanitizer intercepts pthread_create but not glibc's thrd_create, so POSIX builds use
 * pthreads for the concurrent producers. */
#ifdef _WIN32
#  include <threads.h>
typedef thrd_t test_thread;
#else
#  include <pthread.h>
typedef pthread_t test_thread;
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#  define PACER_TEST_SANITIZED 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
      __has_feature(memory_sanitizer)
#    define PACER_TEST_SANITIZED 1
#  endif
#endif

#if defined(__GLIBC__) && !defined(PACER_TEST_SANITIZED)
#  define PACER_TEST_COUNTING 1

extern void *__libc_malloc(size_t size);
extern void *__libc_calloc(size_t count, size_t size);
extern void *__libc_realloc(void *ptr, size_t size);
extern void __libc_free(void *ptr);

static _Atomic int g_counting = 0;
static _Atomic unsigned long g_allocs = 0u;

static void count_alloc(void) {
    if (atomic_load_explicit(&g_counting, memory_order_relaxed)) {
        atomic_fetch_add_explicit(&g_allocs, 1u, memory_order_relaxed);
    }
}

void *malloc(size_t size) {
    count_alloc();
    return __libc_malloc(size);
}

void *calloc(size_t count, size_t size) {
    count_alloc();
    return __libc_calloc(count, size);
}

void *realloc(void *ptr, size_t size) {
    count_alloc();
    return __libc_realloc(ptr, size);
}

void free(void *ptr) {
    __libc_free(ptr);
}
#endif

_Static_assert(sizeof(wui_tk_pacer_state) <= sizeof(wui_tk_host_pacer),
               "the pacer state fits the public storage");

#define MS UINT64_C(1000000)
#define US UINT64_C(1000)
#define P50 UINT64_C(20000000)
#define P60 UINT64_C(16666667)
#define P144 UINT64_C(6944444)
#define P180 UINT64_C(5555556)
#define T0 (UINT64_C(1000) * 1000u * MS)

static wui_tk_pacer_state *state(wui_tk_host_pacer *pacer) {
    return (wui_tk_pacer_state *)(void *)pacer->opaque;
}

/* A shown sample whose frame took work_ns from start to submission and showed latency_ns after
 * it finished. */
static wui_tk_host_pacer_sample shown(uint64_t presented_ns, uint64_t work_ns,
                                      uint64_t latency_ns, uint32_t refresh_ns, uint32_t flags) {
    uint64_t end = presented_ns - latency_ns;
    return (wui_tk_host_pacer_sample){
        .frame_start_ns = end - work_ns,
        .submit_ns = end,
        .presented_ns = presented_ns,
        .refresh_ns = refresh_ns,
        .flags = flags,
    };
}

static wui_tk_host_frame_plan plan(wui_tk_host_pacer *pacer, uint64_t now_ns, uint32_t kind,
                                   uint32_t caps) {
    wui_tk_host_frame_plan out;
    memset(&out, 0xA5, sizeof(out));
    wui_tk_host_plan_frame(pacer, now_ns, kind, caps, 0u, &out);
    assert(out.start_ns >= now_ns);
    return out;
}

static bool on_grid(uint64_t t, uint64_t phase, uint64_t refresh) {
    return t >= phase ? (t - phase) % refresh == 0u : (phase - t) % refresh == 0u;
}

static void test_storage(void) {
    wui_tk_host_pacer pacer;
    assert(_Alignof(wui_tk_pacer_state) <= _Alignof(wui_tk_host_pacer));
    wui_tk_host_reset_pacer(&pacer, 0u, WUI_TK_HOST_PACER_FIXED_RATE_ONLY | 0x80u);
    wui_tk_pacer_state *st = state(&pacer);
    assert(st->flags == WUI_TK_HOST_PACER_FIXED_RATE_ONLY);
    assert(st->head == 0u && atomic_load(&st->tail) == 0u && atomic_load(&st->dropped) == 0u);
    for (unsigned int i = 0u; i < WUI_TK_PACER_RING; i++) {
        assert(atomic_load(&st->slots[i].seq) == i);
    }

    /* NULL arguments do not crash, and a NULL pacer still yields an immediate plan. */
    wui_tk_host_reset_pacer(NULL, P60, 0u);
    wui_tk_host_note_presentation(NULL, NULL);
    wui_tk_host_note_presentation(&pacer, NULL);
    wui_tk_host_plan_frame(&pacer, T0, WUI_TK_HOST_FRAME_CONTINUOUS, 0u, 0u, NULL);
    wui_tk_host_frame_plan p = plan(NULL, T0, WUI_TK_HOST_FRAME_CONTINUOUS,
                                    WUI_TK_GPU_PRESENT_CAP_TARGET);
    assert(p.start_ns == T0 && p.target_ns == 0u && p.flags == 0u);
}

static void test_on_demand_and_unpaced(void) {
    wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    wui_tk_host_pacer_sample s = shown(T0, 2u * MS, 12u * MS, (uint32_t)P60,
                                       WUI_TK_HOST_PRESENT_VSYNC | WUI_TK_HOST_PRESENT_FIXED_RATE);
    wui_tk_host_note_presentation(&pacer, &s);

    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    wui_tk_host_frame_plan p = plan(&pacer, T0 + 3u * MS, WUI_TK_HOST_FRAME_ON_DEMAND, caps);
    assert(p.start_ns == T0 + 3u * MS && p.target_ns == 0u && p.flags == 0u);
    p = plan(&pacer, T0 + 3u * MS, WUI_TK_HOST_FRAME_ON_DEMAND, caps);
    assert(p.start_ns == T0 + 3u * MS && p.target_ns == 0u);
    p = plan(&pacer, T0 + 4u * MS, WUI_TK_HOST_FRAME_UNPACED, caps);
    assert(p.start_ns == T0 + 4u * MS && p.target_ns == 0u && p.flags == 0u);
    p = plan(&pacer, T0 + 4u * MS, 77u, caps);
    assert(p.start_ns == T0 + 4u * MS && p.target_ns == 0u && p.flags == 0u);
    /* The phase sample was consumed even though no plan used it. */
    assert(state(&pacer)->phase_ns == T0);
}

static void test_continuous_without_phase(void) {
    wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_TARGET;
    wui_tk_host_frame_plan p = plan(&pacer, T0, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.start_ns == T0 && p.target_ns == 0u && p.flags == 0u);
    /* At most one start per refresh interval: the open loop runs at the host hint. */
    p = plan(&pacer, T0 + 2u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.start_ns == T0 + P60 && p.target_ns == 0u);
    /* A start within 1 ms of the planning time starts at once. */
    p = plan(&pacer, T0 + 2u * P60 - 500u * US, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.start_ns == T0 + 2u * P60 - 500u * US);
    /* A later host hint replaces the reset hint. */
    wui_tk_host_frame_plan q;
    wui_tk_host_plan_frame(&pacer, p.start_ns + 1u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps,
                           P144, &q);
    assert(q.start_ns == p.start_ns + P144 && q.target_ns == 0u);

    /* Reset hint 0 selects 60 Hz. */
    wui_tk_host_reset_pacer(&pacer, 0u, 0u);
    p = plan(&pacer, T0, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    p = plan(&pacer, T0 + 1u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.start_ns == T0 + P60);

    /* An on-demand frame counts as a start; an unpaced frame does not. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    p = plan(&pacer, T0, WUI_TK_HOST_FRAME_UNPACED, caps);
    p = plan(&pacer, T0 + 1u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.start_ns == T0 + 1u * MS);
    p = plan(&pacer, T0 + 100u * MS, WUI_TK_HOST_FRAME_ON_DEMAND, caps);
    p = plan(&pacer, T0 + 101u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.start_ns == T0 + 100u * MS + P60);
}

static void test_work_estimate(void) {
    wui_tk_host_pacer pacer;
    wui_tk_pacer_state *st = state(&pacer);
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    /* The swapchain image wait (3 ms) does not count as work; with fewer than half the window,
     * the estimator returns the maximum observed sample. */
    wui_tk_host_pacer_sample s = {
        .frame_start_ns = T0,
        .acquire_wait_ns = 3u * MS,
        .submit_ns = T0 + 5u * MS,
        .presented_ns = T0 + 10u * MS,
        .refresh_ns = (uint32_t)P60,
    };
    wui_tk_host_note_presentation(&pacer, &s);
    (void)plan(&pacer, T0 + 10u * MS, WUI_TK_HOST_FRAME_ON_DEMAND, 0u);
    assert(st->work_count == 1u && st->work_samples[0] == (uint32_t)(2u * MS));
    /* GPU completion, when known, ends the work instead of the submission: 6 ms of work raises
     * the rolling maximum to 6 ms. */
    s = (wui_tk_host_pacer_sample){
        .frame_start_ns = T0 + 20u * MS,
        .submit_ns = T0 + 25u * MS,
        .queue_done_ns = T0 + 26u * MS,
        .presented_ns = T0 + 30u * MS,
        .refresh_ns = (uint32_t)P60,
    };
    wui_tk_host_note_presentation(&pacer, &s);
    (void)plan(&pacer, T0 + 30u * MS, WUI_TK_HOST_FRAME_ON_DEMAND, 0u);
    assert(st->work_count == 2u && st->work_samples[1] == (uint32_t)(6u * MS));

    /* Once at least half the window (16 samples) is full, the estimator returns the second
     * largest sample, so a single 100 ms stall does not inflate the lead, and 32 newer samples
     * evict an older spike completely. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    uint64_t t = T0;
    for (unsigned i = 0u; i < 15u; i++) {
        t += P60;
        s = shown(t, 2u * MS, 12u * MS, (uint32_t)P60, WUI_TK_HOST_PRESENT_FIXED_RATE);
        wui_tk_host_note_presentation(&pacer, &s);
        (void)plan(&pacer, t, WUI_TK_HOST_FRAME_ON_DEMAND, 0u);
    }
    t += P60;
    s = (wui_tk_host_pacer_sample){
        .frame_start_ns = t - 1010u * MS,
        .submit_ns = t - 10u * MS,
        .presented_ns = t,
        .refresh_ns = (uint32_t)P60,
        .flags = WUI_TK_HOST_PRESENT_FIXED_RATE,
    };
    wui_tk_host_note_presentation(&pacer, &s);
    /* Sample 16 is clamped to 100 ms in the window, yet rejected as the single largest outlier:
     * the lead stays 2 ms + P/2 (not 100 ms + P/2). */
    wui_tk_host_frame_plan p = plan(&pacer, t + 1u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(st->work_count == 16u && st->work_samples[15] == (uint32_t)(100u * MS));
    assert(p.target_ns - p.start_ns == 2u * MS + P60 / 2u);
    /* A second 100 ms stall enters the 2nd-largest slot; 32 normal samples evict both. */
    t += P60;
    s = shown(t, 5u * MS, 12u * MS, (uint32_t)P60, WUI_TK_HOST_PRESENT_FIXED_RATE);
    wui_tk_host_note_presentation(&pacer, &s);
    p = plan(&pacer, t + 1u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns - p.start_ns == 5u * MS + P60 / 2u);
    for (unsigned i = 0u; i < WUI_TK_PACER_WORK_WINDOW; i++) {
        t += P60;
        s = shown(t, 1u * MS, 12u * MS, (uint32_t)P60, WUI_TK_HOST_PRESENT_FIXED_RATE);
        wui_tk_host_note_presentation(&pacer, &s);
        (void)plan(&pacer, t, WUI_TK_HOST_FRAME_ON_DEMAND, 0u);
    }
    p = plan(&pacer, t + 1u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(st->work_count == WUI_TK_PACER_WORK_WINDOW);
    assert(p.target_ns - p.start_ns == 1u * MS + P60 / 2u);

    /* A sample without a frame start, or with a wait longer than the frame, feeds no work. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    s = (wui_tk_host_pacer_sample){
        .frame_start_ns = 0u,
        .submit_ns = T0 + 1000u * MS,
        .presented_ns = T0 + 1010u * MS,
        .refresh_ns = (uint32_t)P60,
    };
    wui_tk_host_note_presentation(&pacer, &s);
    s.frame_start_ns = T0;
    s.acquire_wait_ns = 2000u * MS;
    wui_tk_host_note_presentation(&pacer, &s);
    (void)plan(&pacer, T0 + 1010u * MS, WUI_TK_HOST_FRAME_ON_DEMAND, 0u);
    assert(st->work_count == 0u && st->head == 2u && st->phase_ns == T0 + 1010u * MS);
}

static void test_fixed_grid(uint32_t rate_flag) {
    wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    /* Work 2 ms: the first sample estimates 2 ms. Latency 12 ms exceeds the initial allowance
     * P/2, so the allowance stays P/2 and the lead is 10.333333 ms. */
    wui_tk_host_pacer_sample s = shown(T0, 2u * MS, 12u * MS, (uint32_t)P60,
                                       WUI_TK_HOST_PRESENT_VSYNC | rate_flag);
    wui_tk_host_note_presentation(&pacer, &s);
    uint64_t lead = 2u * MS + P60 / 2u;
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;

    wui_tk_host_frame_plan p = plan(&pacer, T0 + 6u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == T0 + P60);
    assert(p.flags == WUI_TK_GPU_PRESENT_NEAREST);
    /* target - lead is 0.33 ms after now, so the frame starts at once. */
    assert(p.start_ns == T0 + 6u * MS);

    /* The next frame targets the next refresh and starts lead before it. */
    p = plan(&pacer, T0 + 8u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == T0 + 2u * P60);
    assert(p.start_ns == T0 + 2u * P60 - lead);
    assert(p.flags == WUI_TK_GPU_PRESENT_NEAREST);

    /* Without a target capability the target is informational and carries no NEAREST. */
    p = plan(&pacer, T0 + 2u * P60, WUI_TK_HOST_FRAME_CONTINUOUS, WUI_TK_GPU_PRESENT_CAP_FEEDBACK);
    assert(p.target_ns == T0 + 3u * P60 && p.flags == 0u);
    assert(on_grid(p.target_ns, T0, P60));

    /* A phase sample from a slightly earlier grid does not skip a refresh. */
    s = shown(T0 + 3u * P60 - 200u * US, 2u * MS, 12u * MS, (uint32_t)P60,
              WUI_TK_HOST_PRESENT_VSYNC | rate_flag);
    wui_tk_host_note_presentation(&pacer, &s);
    p = plan(&pacer, T0 + 3u * P60 - 10u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == T0 + 4u * P60 - 200u * US);
}

static void test_variable(void) {
    wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    wui_tk_host_pacer_sample s = shown(T0, 2u * MS, 10u * MS, (uint32_t)P144,
                                       WUI_TK_HOST_PRESENT_VARIABLE_RATE);
    wui_tk_host_note_presentation(&pacer, &s);
    uint64_t lead = 2u * MS + P144 / 2u;
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;

    /* As soon as the frame is ready: now + lead, after the shortest interval since the last
     * present, without NEAREST. */
    wui_tk_host_frame_plan p = plan(&pacer, T0 + 3u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.flags == 0u);
    assert(p.target_ns == T0 + 3u * MS + lead);
    assert(p.start_ns == T0 + 3u * MS);

    /* The previous target plus the shortest interval bounds the next target. */
    uint64_t first = p.target_ns;
    p = plan(&pacer, T0 + 4u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == first + P144);
    assert(p.start_ns == first + P144 - lead);

    /* Planning long after the last present: now + lead dominates. */
    p = plan(&pacer, T0 + 300u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == T0 + 300u * MS + lead && p.start_ns == T0 + 300u * MS);

    /* A lead shorter than the rest of the shortest interval: the previous present plus that
     * interval dominates. 0.5 ms of work estimates 0.5 ms, and 1 ms from the end to the
     * display bounds the allowance at 1.25 ms. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    s = shown(T0, 500u * US, 1u * MS, (uint32_t)P60, WUI_TK_HOST_PRESENT_VARIABLE_RATE);
    wui_tk_host_note_presentation(&pacer, &s);
    p = plan(&pacer, T0 + 1u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == T0 + P60);
    assert(p.start_ns == T0 + P60 - 1750u * US);
}

static void test_estimated(void) {
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    wui_tk_host_pacer pacer;
    wui_tk_host_pacer_sample s = shown(T0, 2u * MS, 12u * MS, (uint32_t)P60,
                                       WUI_TK_HOST_PRESENT_ESTIMATED);

    /* ESTIMATED samples give no phase without FIXED_RATE_ONLY, but still feed the work time. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    wui_tk_host_note_presentation(&pacer, &s);
    wui_tk_host_frame_plan p = plan(&pacer, T0 + 3u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == 0u && p.flags == 0u);
    assert(state(&pacer)->work_count == 1u && state(&pacer)->phase_ns == 0u);
    assert(!state(&pacer)->allow_known);

    /* With FIXED_RATE_ONLY, ESTIMATED samples give the grid phase. */
    wui_tk_host_reset_pacer(&pacer, P60, WUI_TK_HOST_PACER_FIXED_RATE_ONLY);
    wui_tk_host_note_presentation(&pacer, &s);
    p = plan(&pacer, T0 + 3u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == T0 + P60 && p.flags == WUI_TK_GPU_PRESENT_NEAREST);
}

/* X11: Mesa reports refreshInterval UINT64_MAX, which a renderer reports as VARIABLE_RATE with
 * the refreshDuration interval; a fixed-rate-only pacer plans a FIXED grid at that interval. */
static void test_x11_fixed_rate_only(void) {
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    static const uint32_t flags[] = { WUI_TK_HOST_PACER_FIXED_RATE_ONLY, 0u };
    for (size_t f = 0u; f < sizeof(flags) / sizeof(*flags); f++) {
        wui_tk_host_pacer pacer;
        wui_tk_host_reset_pacer(&pacer, P60, flags[f]);
        for (uint64_t i = 0u; i < 4u; i++) {
            wui_tk_host_pacer_sample s = shown(T0 + i * P144, 2u * MS, 5u * MS, (uint32_t)P144,
                                               WUI_TK_HOST_PRESENT_VARIABLE_RATE |
                                                   WUI_TK_HOST_PRESENT_ESTIMATED);
            wui_tk_host_note_presentation(&pacer, &s);
        }
        wui_tk_host_frame_plan p = plan(&pacer, T0 + 3u * P144 + 1u * MS,
                                        WUI_TK_HOST_FRAME_CONTINUOUS, caps);
        if (flags[f]) {
            assert(!state(&pacer)->variable);
            assert(p.flags == WUI_TK_GPU_PRESENT_NEAREST);
            assert(on_grid(p.target_ns, T0, P144));
            assert(p.target_ns > T0 + 3u * P144 + 1u * MS);
        } else {
            /* Without FIXED_RATE_ONLY, ESTIMATED samples give no phase. */
            assert(p.target_ns == 0u);
        }
    }
}

static void test_stale_and_discarded(void) {
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    wui_tk_host_pacer_sample s = shown(T0, 2u * MS, 12u * MS, (uint32_t)P60, 0u);
    wui_tk_host_note_presentation(&pacer, &s);
    /* Within 500 ms the phase holds; UNKNOWN rate plans like FIXED. */
    wui_tk_host_frame_plan p = plan(&pacer, T0 + 400u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns != 0u && on_grid(p.target_ns, T0, P60));
    assert(p.flags == WUI_TK_GPU_PRESENT_NEAREST);
    /* After 500 ms the phase is stale and the plan runs open loop. */
    p = plan(&pacer, T0 + 600u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == 0u && p.flags == 0u);

    /* A late sample of an older frame does not move the phase back. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    wui_tk_host_pacer_sample newer = shown(T0 + 2u * P60, 2u * MS, 12u * MS, (uint32_t)P60, 0u);
    wui_tk_host_pacer_sample older = shown(T0 + 1u * P60 + 3u * MS, 2u * MS, 12u * MS,
                                           (uint32_t)P144, WUI_TK_HOST_PRESENT_VARIABLE_RATE);
    wui_tk_host_note_presentation(&pacer, &newer);
    wui_tk_host_note_presentation(&pacer, &older);
    p = plan(&pacer, T0 + 2u * P60 + 1u * MS, WUI_TK_HOST_FRAME_ON_DEMAND, caps);
    assert(state(&pacer)->phase_ns == T0 + 2u * P60);
    assert(state(&pacer)->phase_refresh_ns == P60 && !state(&pacer)->variable);

    /* Discarded and untracked samples give no phase and feed no estimator. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    wui_tk_host_pacer_sample dropped = s;
    dropped.presented_ns = 0u;
    wui_tk_host_note_presentation(&pacer, &dropped);
    wui_tk_host_pacer_sample untracked = s;
    untracked.flags = WUI_TK_HOST_PRESENT_UNTRACKED;
    wui_tk_host_note_presentation(&pacer, &untracked);
    p = plan(&pacer, T0 + 3u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == 0u);
    assert(state(&pacer)->work_count == 0u && !state(&pacer)->allow_known);
    assert(state(&pacer)->head == 2u);

    /* An interval above 1 s is not a display refresh, so the sample gives no phase. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    wui_tk_host_pacer_sample slow = shown(T0, 2u * MS, 12u * MS, UINT32_C(2000000000), 0u);
    wui_tk_host_note_presentation(&pacer, &slow);
    p = plan(&pacer, T0 + 3u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == 0u && state(&pacer)->phase_ns == 0u);

    /* A targeted plan records its start, so the open loop after the phase turns stale starts
     * a refresh after it. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    wui_tk_host_note_presentation(&pacer, &s);
    wui_tk_host_frame_plan first = plan(&pacer, T0 + 499u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(first.target_ns != 0u && first.start_ns > T0 + 499u * MS);
    p = plan(&pacer, T0 + 501u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == 0u && p.start_ns == first.start_ns + P60);

    /* A sample without a refresh interval uses the host hint for its phase. */
    wui_tk_host_reset_pacer(&pacer, 0u, 0u);
    s.refresh_ns = 0u;
    wui_tk_host_note_presentation(&pacer, &s);
    p = plan(&pacer, T0 + 3u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p.target_ns == 0u);
    wui_tk_host_note_presentation(&pacer, &s);
    wui_tk_host_plan_frame(&pacer, T0 + 3u * MS, WUI_TK_HOST_FRAME_CONTINUOUS, caps, P60, &p);
    assert(p.target_ns == T0 + P60);
}

/* Notes sample and drains it with an on-demand plan at the sample's presentation time. */
static void feed(wui_tk_host_pacer *pacer, const wui_tk_host_pacer_sample *sample) {
    wui_tk_host_note_presentation(pacer, sample);
    (void)plan(pacer, sample->presented_ns, WUI_TK_HOST_FRAME_ON_DEMAND, 0u);
}

/* A sample of a frame that targeted target_ns, finished at end_ns, and showed at presented_ns. */
static wui_tk_host_pacer_sample targeted(uint64_t target_ns, uint64_t end_ns,
                                         uint64_t presented_ns, uint32_t refresh_ns,
                                         uint32_t flags) {
    return (wui_tk_host_pacer_sample){
        .frame_start_ns = end_ns - 2u * MS,
        .submit_ns = end_ns,
        .presented_ns = presented_ns,
        .target_ns = target_ns,
        .refresh_ns = refresh_ns,
        .flags = flags,
    };
}

static void feed_hit(wui_tk_host_pacer *pacer, uint64_t *t, uint64_t refresh,
                     uint64_t lead, uint32_t flags) {
    *t += refresh;
    wui_tk_host_pacer_sample s = targeted(*t, *t - lead, *t, (uint32_t)refresh, flags);
    feed(pacer, &s);
}

static void feed_hits(wui_tk_host_pacer *pacer, uint64_t *t, uint64_t refresh,
                      uint64_t lead, unsigned count, uint32_t flags) {
    for (unsigned i = 0u; i < count; i++) {
        feed_hit(pacer, t, refresh, lead, flags);
    }
}

static unsigned feed_hits_until(wui_tk_host_pacer *pacer, uint64_t *t, uint64_t refresh,
                                uint64_t lead, uint64_t stop_at, uint32_t flags) {
    unsigned n = 0u;
    while (*t + refresh < stop_at) {
        feed_hit(pacer, t, refresh, lead, flags);
        n++;
    }
    return n;
}

static void test_allowance_rules(void) {
    wui_tk_host_pacer pacer;
    wui_tk_pacer_state *st = state(&pacer);
    uint32_t fixed = WUI_TK_HOST_PRESENT_FIXED_RATE;
    uint32_t variable = WUI_TK_HOST_PRESENT_VARIABLE_RATE;

    /* FIXED: a frame shown more than P/2 after its target missed; the allowance exceeded
     * target - end (9 ms) and rises to that bound plus max(P/16, 0.25 ms). */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    wui_tk_host_pacer_sample s = shown(T0, 2u * MS, 12u * MS, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->allow_known && st->allow_ns == (int64_t)(P60 / 2u));
    uint64_t target = T0 + 2u * P60;
    s = targeted(target, target - 9u * MS, target + P60, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(9u * MS + P60 / 16u));
    assert(st->hits == 0u && st->last_miss_ns == target + P60);
    /* A frame shown P/2 after its target still hit. */
    target += 2u * P60;
    s = targeted(target, target - 12u * MS, target + P60 / 2u, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->hits == 1u && st->allow_ns == (int64_t)(9u * MS + P60 / 16u));
    /* A frame that finished after its target missed because of its work, not the allowance. */
    target += 2u * P60;
    s = targeted(target, target + 1u * MS, target + P60, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->hits == 0u && st->allow_ns == (int64_t)(9u * MS + P60 / 16u));
    /* A miss can raise the allowance above one refresh interval, but not above two. */
    target += 4u * P60;
    s = targeted(target, target - 20u * MS, target + P60, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(20u * MS + P60 / 16u));
    /* A late frame without an end time records the miss but bounds no allowance. */
    target += 4u * P60;
    s = targeted(target, target - 1u * MS, target + P60, (uint32_t)P60, fixed);
    s.submit_ns = 0u;
    s.queue_done_ns = 0u;
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(20u * MS + P60 / 16u) && st->hits == 0u);
    assert(st->last_miss_ns == target + P60);
    target += 4u * P60;
    s = targeted(target, target - 40u * MS, target + P60, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(2u * P60));
    /* The miss margin is at least 0.25 ms: P/16 at a 2 ms refresh is only 0.125 ms. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    s = shown(T0, 1u * MS, 5u * MS, UINT32_C(2000000), fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(1u * MS));
    target = T0 + 10u * MS;
    s = targeted(target, target - 1500u * US, target + 2u * MS, UINT32_C(2000000), fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(1750u * US));

    /* VARIABLE: late means more than max(1 ms, P/8) after the target, and the allowance exceeded
     * presented - end, because the display refreshed when the frame was ready. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    s = shown(T0, 2u * MS, 10u * MS, (uint32_t)P144, variable);
    feed(&pacer, &s);
    assert(st->variable && st->allow_ns == (int64_t)(P144 / 2u));
    target = T0 + 3u * P144;
    s = targeted(target, target - 3u * MS, target + 900u * US, (uint32_t)P144, variable);
    feed(&pacer, &s);
    assert(st->hits == 1u && st->allow_ns == (int64_t)(P144 / 2u));
    target += 2u * P144;
    s = targeted(target, target - 3u * MS, target + 2u * MS, (uint32_t)P144, variable);
    feed(&pacer, &s);
    assert(st->hits == 0u && st->allow_ns == (int64_t)(5u * MS + P144 / 16u));

    /* Every shown sample bounds the allowance by the smallest presented - end of the last 1 to
     * 2 s plus 0.25 ms. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    s = shown(T0, 2u * MS, 3u * MS, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(3u * MS + 250u * US));
    s = shown(T0 + 500u * MS, 2u * MS, 6u * MS, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->latch_min_ns == 3u * MS);
    /* A sample 2 s after the first bucket drops both old buckets. */
    s = shown(T0 + 2100u * MS, 2u * MS, 7u * MS, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->latch_min_ns == 7u * MS && st->latch_prev_min_ns == UINT64_MAX);
    assert(st->allow_ns == (int64_t)(3u * MS + 250u * US));

    /* Probing: 240 hits with the last miss at least 8 s ago lower the allowance by
     * max(A/16, 0.1 ms) down to 0.5 ms, and never raise an allowance below 0.5 ms. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    s = shown(T0, 2u * MS, 300u * US, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(550u * US));
    uint64_t t = T0;
    feed_hits(&pacer, &t, P60, 5u * MS, 240u, fixed);
    assert(st->allow_ns == (int64_t)(500u * US) && st->hits == 0u);
    feed_hits(&pacer, &t, P60, 5u * MS, 240u, fixed);
    assert(st->allow_ns == (int64_t)(500u * US));
    s = shown(t + P60, 2u * MS, 0u, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(250u * US));
    t += P60;
    feed_hits(&pacer, &t, P60, 5u * MS, 240u, fixed);
    assert(st->allow_ns == (int64_t)(250u * US));

    /* After a miss, probing waits until 8 s passed, even after 240 hits. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    t = T0;
    s = targeted(t, t - 4u * MS, t + P60, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    int64_t raised = st->allow_ns;
    assert(raised == (int64_t)(P60 / 2u));
    uint64_t miss_at = t + P60;
    t = miss_at;
    unsigned hits = feed_hits_until(&pacer, &t, P60, 12u * MS, miss_at + 8000u * MS, fixed);
    assert(hits > 240u && st->hits == hits && st->allow_ns == raised);
    feed_hit(&pacer, &t, P60, 12u * MS, fixed);
    assert(st->hits == 0u && st->allow_ns == raised - raised / 16);

    /* Above one refresh interval, probes start 128 hits and 2 s after the last miss and repeat
     * every 16 hits, and each lowers the allowance by one miss margin, max(P/16, 0.25 ms). */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    t = T0;
    s = targeted(t, t - 21u * MS, t + P60, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    raised = (int64_t)(21u * MS + P60 / 16u);
    assert(st->allow_ns == raised);
    miss_at = t + P60;
    t = miss_at;
    feed_hits(&pacer, &t, P60, 25u * MS, 127u, fixed);
    assert(t >= miss_at + 2000u * MS && st->hits == 127u && st->allow_ns == raised);
    feed_hit(&pacer, &t, P60, 25u * MS, fixed);
    assert(st->hits == 128u && st->allow_ns == raised - (int64_t)(P60 / 16u));
    for (unsigned i = 0u; i < 16u; i++) {
        assert(st->allow_ns == raised - (int64_t)(P60 / 16u));
        feed_hit(&pacer, &t, P60, 25u * MS, fixed);
    }
    assert(st->hits == 144u && st->allow_ns == raised - 2 * (int64_t)(P60 / 16u));
    /* 128 hits within 2 s of the last miss do not probe: at 144 Hz they take 0.9 s. */
    wui_tk_host_reset_pacer(&pacer, P144, 0u);
    t = T0;
    s = targeted(t, t - 9u * MS, t + P144, (uint32_t)P144, fixed);
    feed(&pacer, &s);
    int64_t raised144 = st->allow_ns;
    assert(raised144 == (int64_t)(9u * MS + P144 / 16u) && raised144 > (int64_t)P144);
    miss_at = t + P144;
    t = miss_at;
    (void)feed_hits_until(&pacer, &t, P144, 12u * MS, miss_at + 2000u * MS, fixed);
    assert(st->hits > 128u && st->allow_ns == raised144);
    while (st->allow_ns == raised144) {
        feed_hit(&pacer, &t, P144, 12u * MS, fixed);
    }
    assert(st->hits % 16u == 0u && t >= miss_at + 2000u * MS);
    assert(t < miss_at + 2000u * MS + 16u * P144);
    assert(st->allow_ns == raised144 - (int64_t)(P144 / 16u));
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    t = T0;
    s = targeted(t, t - 21u * MS, t + P60, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    miss_at = t + P60;
    t = miss_at;
    /* At one refresh interval or below, probing returns to 240 hits and 8 s. */
    while (st->allow_ns > (int64_t)P60) {
        feed_hit(&pacer, &t, P60, 25u * MS, fixed);
    }
    int64_t settled = st->allow_ns;
    (void)feed_hits_until(&pacer, &t, P60, 25u * MS, miss_at + 8000u * MS, fixed);
    assert(st->allow_ns == settled && st->hits >= 240u);
    feed_hit(&pacer, &t, P60, 25u * MS, fixed);
    assert(st->hits == 0u && st->allow_ns == settled - settled / 16);

    /* Fast-probe exponential backoff: a miss that raises the allowance back above one refresh
     * after a fast probe doubles the quiet period (2 s -> 4 s -> 8 s, capped at 8 s); three
     * consecutive successful steps or a latch bound at or below one refresh reset it. */
    wui_tk_host_reset_pacer(&pacer, P144, 0u);
    t = T0;
    s = targeted(t, t - 9u * MS, t + P144, (uint32_t)P144, fixed);
    feed(&pacer, &s);
    raised144 = st->allow_ns;
    assert(st->fast_probe_backoff == 0u);
    for (unsigned step = 0u; step < 3u; step++) {
        uint64_t want_quiet = (2000u * MS) << (step < 2u ? step : 2u);
        miss_at = st->last_miss_ns;
        t = miss_at;
        (void)feed_hits_until(&pacer, &t, P144, 12u * MS, miss_at + want_quiet, fixed);
        assert(st->allow_ns == raised144);
        while (st->allow_ns == raised144) {
            feed_hit(&pacer, &t, P144, 12u * MS, fixed);
        }
        assert(t >= miss_at + want_quiet && st->fast_probe_steps == 1u);
        /* The probe misses and raises the allowance back up, doubling the backoff up to 2. */
        t += P144;
        s = targeted(t, t - 9u * MS, t + P144, (uint32_t)P144, fixed);
        feed(&pacer, &s);
        assert(st->allow_ns == raised144 && st->fast_probe_steps == 0u);
        assert(st->fast_probe_backoff == (step + 1u < 2u ? step + 1u : 2u));
    }
    /* Three consecutive successful fast probes reset the backoff to 0. */
    miss_at = st->last_miss_ns;
    t = miss_at;
    while (st->fast_probe_steps < 3u) {
        feed_hit(&pacer, &t, P144, 12u * MS, fixed);
    }
    assert(st->fast_probe_backoff == 0u);
    /* A latch bound at or below one refresh also resets backoff. */
    st->fast_probe_backoff = 2u;
    st->fast_probe_steps = 1u;
    t += P144;
    s = shown(t, 1u * MS, 2u * MS, (uint32_t)P144, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns <= (int64_t)P144 && st->fast_probe_backoff == 0u &&
           st->fast_probe_steps == 0u);

    /* A shorter refresh interval than the one that raised the allowance bounds the plan: at
     * 144 Hz, the plan uses at most two 144 Hz intervals of the 30 ms allowance. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    t = T0;
    s = targeted(t, t - 29u * MS, t + P60, (uint32_t)P60, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns > (int64_t)(2u * P144));
    s = shown(t + 2u * P60, 2u * MS, 40u * MS, (uint32_t)P144, fixed);
    wui_tk_host_note_presentation(&pacer, &s);
    uint64_t now = t + 2u * P60 + 1u * MS;
    wui_tk_host_frame_plan p = plan(&pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS,
                                    WUI_TK_GPU_PRESENT_CAP_TARGET);
    uint64_t work = 2u * MS;
    assert(st->phase_refresh_ns == P144 && p.target_ns != 0u);
    assert(p.target_ns - p.start_ns < work + 2u * P144 + 1u * MS);
}

/* A display with a refresh grid at phase + k * refresh that latches a frame only when the frame
 * finished at least allowance before the refresh, and holds a frame until its target. With fifo,
 * consecutive frames cannot share a refresh (at >= prev_presented + refresh), matching a strict
 * FIFO presentation queue such as Wayland wp_fifo_v1. jitter_ns adds periodic timer-wakeup delay
 * to each frame start, and spike_frame / spike_ns inject a scheduling delay on selected frames to
 * force a real mid-run miss. now is the planning time of the next frame, 0 before the first run.
 * With wait_report, the host plans each frame only after the previous frame's report, as the app
 * runner does for CPU frames; otherwise it plans each frame when the previous one finishes. */
typedef struct model {
    uint64_t phase;
    uint64_t refresh;
    uint64_t allowance;
    uint64_t work;
    uint64_t now;
    bool wait_report;
    bool fifo;
    uint64_t prev_presented;
    uint64_t jitter_ns;
    unsigned spike_frame_a;
    unsigned spike_frame_b;
    uint64_t spike_ns;
    wui_tk_host_pacer_sample pending[64];
    size_t head, count;
} model;

static uint64_t grid_at_or_after_test(uint64_t phase, uint64_t refresh, uint64_t at) {
    if (at <= phase) {
        return phase - ((phase - at) / refresh) * refresh;
    }
    return phase + ((at - phase + refresh - 1u) / refresh) * refresh;
}

static uint64_t model_show(model *m, uint64_t end, uint64_t target) {
    uint64_t at = end + m->allowance;
    if (target > at) {
        at = target;
    }
    if (m->fifo && m->prev_presented != 0u) {
        uint64_t next_slot = m->prev_presented + m->refresh;
        if (next_slot > at) {
            at = next_slot;
        }
    }
    uint64_t shown_ns = grid_at_or_after_test(m->phase, m->refresh, at);
    m->prev_presented = shown_ns;
    return shown_ns;
}

typedef struct run_stats {
    unsigned misses_total;
    unsigned misses_after_warmup;
    unsigned targeted;
    uint64_t lead_first;
    uint64_t lead_last;
    uint64_t lead_max_after_warmup;
    uint64_t display_sum_after_warmup;
    uint64_t display_max_after_warmup;
    unsigned display_count_after_warmup;
    bool lead_grew_after_warmup;
} run_stats;

static run_stats run_model(model *m, wui_tk_host_pacer *pacer, unsigned frames, unsigned warmup,
                           uint32_t caps) {
    run_stats rs = {0};
    uint64_t now = m->now ? m->now : m->phase + 3u * MS;
    uint64_t prev_lead = 0u;
    for (unsigned f = 0u; f < frames; f++) {
        while (m->count > 0u && m->pending[m->head % 64u].presented_ns <= now) {
            wui_tk_host_note_presentation(pacer, &m->pending[m->head % 64u]);
            m->head++;
            m->count--;
        }
        wui_tk_host_frame_plan p;
        wui_tk_host_plan_frame(pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS, caps, m->refresh, &p);
        assert(p.start_ns >= now);
        uint64_t start = p.start_ns;
        if (m->jitter_ns != 0u) {
            unsigned phase_j = f % 3u;
            start += phase_j == 0u ? m->jitter_ns : (phase_j == 1u ? m->jitter_ns / 2u : 0u);
        }
        if (m->spike_ns != 0u &&
            ((m->spike_frame_a != 0u && f == m->spike_frame_a) ||
             (m->spike_frame_b != 0u && f == m->spike_frame_b))) {
            start += m->spike_ns;
        }
        uint64_t end = start + m->work;
        uint64_t presented = model_show(m, end, p.target_ns);
        if (p.target_ns != 0u) {
            uint64_t lead = p.target_ns - p.start_ns;
            if (rs.targeted == 0u) {
                rs.lead_first = lead;
            }
            rs.targeted++;
            rs.lead_last = lead;
            bool miss = presented > p.target_ns + m->refresh / 2u;
            rs.misses_total += miss ? 1u : 0u;
            if (f >= warmup) {
                rs.misses_after_warmup += miss ? 1u : 0u;
                if (prev_lead != 0u && lead > prev_lead) {
                    rs.lead_grew_after_warmup = true;
                }
                if (lead > rs.lead_max_after_warmup) {
                    rs.lead_max_after_warmup = lead;
                }
                uint64_t disp = presented > start ? presented - start : 0u;
                rs.display_sum_after_warmup += disp;
                rs.display_count_after_warmup++;
                if (disp > rs.display_max_after_warmup) {
                    rs.display_max_after_warmup = disp;
                }
            }
            prev_lead = lead;
        }
        assert(m->count < 64u);
        m->pending[(m->head + m->count) % 64u] = (wui_tk_host_pacer_sample){
            .frame_start_ns = start,
            .submit_ns = end,
            .queue_done_ns = end,
            .presented_ns = presented,
            .target_ns = p.target_ns,
            .refresh_ns = (uint32_t)m->refresh,
            .flags = WUI_TK_HOST_PRESENT_VSYNC | WUI_TK_HOST_PRESENT_FIXED_RATE,
        };
        m->count++;
        now = m->wait_report && presented > end ? presented : end;
    }
    m->now = now;
    return rs;
}

static void test_convergence(void) {
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    /* The true allowance (10 ms) exceeds the initial P/2, so early frames miss until the misses
     * raise the allowance. A miss raises the allowance to the exceeded bound, which is below
     * the true allowance, plus one margin of max(P/16, 0.25 ms); a downward probe after 8 s
     * without a miss lowers it by at most a sixteenth. */
    model m = { .phase = T0, .refresh = P60, .allowance = 10u * MS, .work = 3u * MS };
    uint64_t margin = P60 / 16u;
    wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    run_stats rs = run_model(&m, &pacer, 500u, 100u, caps);
    wui_tk_pacer_state *st = state(&pacer);
    printf("convergence: targeted=%u misses=%u after-warmup=%u lead first=%llu last=%llu "
           "max-after-warmup=%llu allow=%lld\n",
           rs.targeted, rs.misses_total, rs.misses_after_warmup,
           (unsigned long long)rs.lead_first, (unsigned long long)rs.lead_last,
           (unsigned long long)rs.lead_max_after_warmup, (long long)st->allow_ns);
    assert(rs.targeted >= 490u);
    assert(rs.misses_total > 0u);
    /* Miss rate below 1 % after warm-up. */
    assert(rs.misses_after_warmup * 100u < 400u);
    /* The lead converges to the work time plus the allowance and never runs away: it stays
     * within one miss margin above the true allowance. */
    assert(rs.lead_max_after_warmup <= m.work + m.allowance + margin + 50u * US);
    assert(rs.lead_last >= m.work + m.allowance - m.allowance / 16u);
    assert(st->allow_ns <= (int64_t)(m.allowance + margin));
    assert(st->work_count == WUI_TK_PACER_WORK_WINDOW);
    assert(st->work_samples[0] == (uint32_t)m.work);
}

static void test_steady_hits(void) {
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    /* The true allowance (1 ms) is far below the initial P/2, so every frame hits; 1000 hits
     * never lengthen the lead, and probing after 240 hits shortens it. */
    model m = { .phase = T0, .refresh = P60, .allowance = 1u * MS, .work = 2u * MS };
    wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    run_stats rs = run_model(&m, &pacer, 1000u, 0u, caps);
    printf("steady: targeted=%u misses=%u lead first=%llu last=%llu allow=%lld\n",
           rs.targeted, rs.misses_total, (unsigned long long)rs.lead_first,
           (unsigned long long)rs.lead_last, (long long)state(&pacer)->allow_ns);
    assert(rs.targeted >= 990u);
    assert(rs.misses_total == 0u);
    assert(!rs.lead_grew_after_warmup);
    assert(rs.lead_last < rs.lead_first);
    assert(state(&pacer)->allow_ns < (int64_t)(P60 / 2u));
}

/* KWin composites one refresh earlier while it triple-buffers, so its latch lead exceeds one
 * refresh. A lead of 1.2 to 1.9 refreshes converges to hits: misses raise the allowance
 * above one refresh, and for a host that waits for each report, each probe below the latch
 * costs a single miss, at least 128 frames and 2 s after the previous one. */
static void test_triple_buffered(void) {
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    static const uint64_t refreshes[] = { P60, P180 };
    static const uint64_t percents[] = { 120u, 150u, 190u };
    for (size_t r = 0u; r < sizeof(refreshes) / sizeof(*refreshes); r++) {
        for (size_t l = 0u; l < sizeof(percents) / sizeof(*percents); l++) {
            uint64_t refresh = refreshes[r];
            model m = { .phase = T0, .refresh = refresh, .allowance = refresh * percents[l] / 100u,
                        .work = refresh / 5u, .wait_report = true };
            uint64_t margin = refresh / 16u;
            wui_tk_host_pacer pacer;
            wui_tk_host_reset_pacer(&pacer, refresh, 0u);
            run_stats rs = run_model(&m, &pacer, 3000u, 300u, caps);
            wui_tk_pacer_state *st = state(&pacer);
            printf("triple-buffered: refresh=%llu lead=%llu%% targeted=%u misses=%u "
                   "after-warmup=%u lead last=%llu max-after-warmup=%llu allow=%lld\n",
                   (unsigned long long)refresh, (unsigned long long)percents[l], rs.targeted,
                   rs.misses_total, rs.misses_after_warmup, (unsigned long long)rs.lead_last,
                   (unsigned long long)rs.lead_max_after_warmup, (long long)st->allow_ns);
            assert(rs.targeted >= 2990u);
            /* Miss rate below 1 % of the 2700 frames after warm-up (and below 0.25 % at 180 Hz
             * thanks to fast-probe backoff capping probes to at most one per 8 s). */
            assert(rs.misses_after_warmup * 100u < 2700u);
            if (refresh == P180) {
                assert(rs.misses_after_warmup * 400u < 2700u);
            }
            assert(rs.lead_max_after_warmup <= m.work + m.allowance + 2u * margin);
            assert(st->allow_ns > (int64_t)refresh && st->allow_ns <= (int64_t)(2u * refresh));
        }
    }
}

/* When the latch lead shrinks from 1.5 to 0.6 refreshes, as when KWin returns to double
 * buffering, a display that holds frames until their targets shows no early frame that could
 * bound the allowance, so only probes lower it. A short burst (before any fast probe fails)
 * starts draining after max(2 s, 128 frames), while a sustained episode (after backoff reached
 * 8 s) starts draining after max(8 s, 128 frames); each subsequent probe follows 16 frames
 * later and lowers the allowance by P/16. */
static void test_allowance_drop(void) {
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    static const uint64_t refreshes[] = { P60, P180 };
    static const unsigned bursts[] = { 40u, 1500u };
    for (size_t r = 0u; r < sizeof(refreshes) / sizeof(*refreshes); r++) {
        for (size_t b = 0u; b < sizeof(bursts) / sizeof(*bursts); b++) {
            uint64_t refresh = refreshes[r];
            model m = { .phase = T0, .refresh = refresh, .allowance = refresh * 3u / 2u,
                        .work = refresh / 5u, .wait_report = true };
            wui_tk_host_pacer pacer;
            wui_tk_host_reset_pacer(&pacer, refresh, 0u);
            (void)run_model(&m, &pacer, bursts[b], 0u, caps);
            wui_tk_pacer_state *st = state(&pacer);
            assert(st->allow_ns > (int64_t)refresh);
            uint64_t quiet_ns = (2000u * MS) << st->fast_probe_backoff;
            m.allowance = refresh * 3u / 5u;
            uint64_t drop = m.now;
            unsigned misses = 0u;
            while (st->allow_ns >= (int64_t)refresh && m.now < drop + 20000u * MS) {
                run_stats rs = run_model(&m, &pacer, 1u, 0u, caps);
                misses += rs.misses_total;
            }
            uint64_t took = m.now - drop;
            printf("allowance drop: refresh=%llu burst=%u below one refresh after %.3f s, "
                   "%u misses\n",
                   (unsigned long long)refresh, bursts[b], (double)took / 1e9, misses);
            uint64_t first = 128u * 2u * refresh > quiet_ns ? 128u * 2u * refresh : quiet_ns;
            assert(misses == 0u);
            assert(st->allow_ns < (int64_t)refresh);
            assert(st->fast_probe_backoff == 0u);
            assert(took <= first + (8u * 16u + 2u) * 2u * refresh);
            /* The lead then follows the shorter latch: the next frames hit. */
            run_stats rs = run_model(&m, &pacer, 200u, 0u, caps);
            assert(rs.misses_total == 0u);
        }
    }
}

/* Strict FIFO presentation queues (such as Wayland wp_fifo_v1) serialize frames across
 * refreshes: a single miss shifts every already-planned in-flight frame by one refresh. Verify
 * the white-box FIFO-drain, cascaded-miss, pre-miss latch reset, and jitter-safe slack rules,
 * then verify closed-loop convergence without runaway at 50 Hz (Weston-like) and 180 Hz
 * triple-buffered FIFO under timer jitter and injected misses. */
static void test_fifo_serialization_no_runaway(void) {
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    uint32_t fixed = WUI_TK_HOST_PRESENT_VSYNC | WUI_TK_HOST_PRESENT_FIXED_RATE;

    /* 1. White-box FIFO backlog drain, cascaded-miss suppression, and pre-miss latch reset. */
    wui_tk_host_pacer pacer;
    wui_tk_pacer_state *st = state(&pacer);
    wui_tk_host_reset_pacer(&pacer, P50, 0u);
    wui_tk_host_pacer_sample s = shown(T0, 500u * US, 10u * MS, (uint32_t)P50, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(10u * MS));

    /* Targeted hit with +0.8 ms wakeup jitter keeps allow_ns intact because targeted slack is
     * one miss margin (1.25 ms at 50 Hz), preventing downward creep into the repaint deadline. */
    s = targeted(T0 + P50, T0 + P50 - 9200u * US, T0 + P50, (uint32_t)P50, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == (int64_t)(10u * MS));
    assert(st->latch_start_ns != 0u && st->latch_min_ns == 9200u * US);

    /* Plan two consecutive fixed-rate frames before either reports, then miss the first. */
    wui_tk_host_frame_plan p1 = plan(&pacer, T0 + P50 + 2u * MS, WUI_TK_HOST_FRAME_CONTINUOUS,
                                     caps);
    wui_tk_host_frame_plan p2 = plan(&pacer, T0 + P50 + 3u * MS, WUI_TK_HOST_FRAME_CONTINUOUS,
                                     caps);
    assert(p1.target_ns == T0 + 2u * P50);
    assert(p2.target_ns == T0 + 3u * P50);
    assert(st->last_target_ns == T0 + 3u * P50);

    /* Frame 1 misses its target by one refresh: allow_ns rises, pre-miss latch bounds clear,
     * miss_drain_target_ns records p2's target, and last_target_ns shifts to T0 + 4*P50. */
    s = targeted(p1.target_ns, p1.target_ns - 9500u * US, p1.target_ns + P50, (uint32_t)P50,
                 fixed);
    feed(&pacer, &s);
    int64_t raised = (int64_t)(9500u * US + P50 / 16u);
    assert(st->allow_ns == raised);
    assert(st->miss_drain_target_ns == p2.target_ns);
    assert(st->last_target_ns == p2.target_ns + P50);
    assert(st->latch_start_ns == 0u && st->latch_min_ns == UINT64_MAX &&
           st->latch_prev_min_ns == UINT64_MAX);

    /* Next plan skips the shifted slot and lands on an empty refresh (T0 + 5*P50). */
    wui_tk_host_frame_plan p3 = plan(&pacer, p1.target_ns + P50 + 1u * MS,
                                     WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p3.target_ns == p2.target_ns + 2u * P50);

    /* Frame 2 reports its cascaded FIFO miss: allow_ns does not ratchet and last_target_ns does
     * not advance past p3. */
    s = targeted(p2.target_ns, p2.target_ns - 10u * MS, p2.target_ns + P50, (uint32_t)P50, fixed);
    feed(&pacer, &s);
    assert(st->allow_ns == raised);
    assert(st->last_target_ns == p3.target_ns);

    /* 2. Weston-like 50 Hz FIFO model with +0.9 ms timer jitter and no forced spikes: zero
     * misses and steady latency well below W + P. */
    wui_tk_host_reset_pacer(&pacer, P50, 0u);
    model m_jitter = {
        .phase = T0,
        .refresh = P50,
        .allowance = 7u * MS,
        .work = 300u * US,
        .fifo = true,
        .jitter_ns = 900u * US,
    };
    run_stats rs = run_model(&m_jitter, &pacer, 500u, 50u, caps);
    uint64_t mean_disp = rs.display_sum_after_warmup / rs.display_count_after_warmup;
    printf("fifo-jitter: targeted=%u misses=%u after-warmup=%u disp-mean=%.2f ms "
           "disp-max=%.2f ms allow=%.2f ms\n",
           rs.targeted, rs.misses_total, rs.misses_after_warmup, (double)mean_disp / 1e6,
           (double)rs.display_max_after_warmup / 1e6, (double)st->allow_ns / 1e6);
    assert(rs.targeted >= 490u);
    assert(rs.misses_after_warmup == 0u);
    assert(st->allow_ns <= (int64_t)(12u * MS));
    assert(rs.display_max_after_warmup <= m_jitter.work + m_jitter.refresh);

    /* 3. Weston-like 50 Hz FIFO model with +0.9 ms jitter AND injected +4.5 ms scheduling spikes
     * at frames 30 and 250 that force real misses while in-flight frames sit in the FIFO queue:
     * drains cleanly without lock-in, < 1% miss rate after warm-up, mean display <= W + P. */
    wui_tk_host_reset_pacer(&pacer, P50, 0u);
    model m_spike = {
        .phase = T0,
        .refresh = P50,
        .allowance = 7u * MS,
        .work = 300u * US,
        .fifo = true,
        .jitter_ns = 900u * US,
        .spike_frame_a = 30u,
        .spike_frame_b = 250u,
        .spike_ns = 4500u * US,
    };
    rs = run_model(&m_spike, &pacer, 500u, 50u, caps);
    mean_disp = rs.display_sum_after_warmup / rs.display_count_after_warmup;
    printf("fifo-spike: targeted=%u misses=%u after-warmup=%u disp-mean=%.2f ms "
           "lead-last=%.2f ms allow=%.2f ms\n",
           rs.targeted, rs.misses_total, rs.misses_after_warmup, (double)mean_disp / 1e6,
           (double)rs.lead_last / 1e6, (double)st->allow_ns / 1e6);
    assert(rs.targeted >= 490u);
    assert(rs.misses_total >= 2u);
    assert(rs.misses_after_warmup * 100u < 450u);
    assert(st->allow_ns < (int64_t)P50);
    assert(mean_disp <= m_spike.work + m_spike.refresh);
    assert(rs.lead_last <= m_spike.work + m_spike.refresh);

    /* 4. Triple-buffered 180 Hz FIFO (L = 1.35 * P, wait_report = false) with jitter and two
     * mid-run +3 ms spikes: converges above L without runaway to 2 * P, < 1% post-warmup misses. */
    wui_tk_host_reset_pacer(&pacer, P180, 0u);
    model m_tb = {
        .phase = T0,
        .refresh = P180,
        .allowance = P180 * 135u / 100u,
        .work = 600u * US,
        .fifo = true,
        .jitter_ns = 200u * US,
        .spike_frame_a = 600u,
        .spike_frame_b = 1800u,
        .spike_ns = 3u * MS,
    };
    rs = run_model(&m_tb, &pacer, 3000u, 300u, caps);
    mean_disp = rs.display_sum_after_warmup / rs.display_count_after_warmup;
    printf("fifo-triple: targeted=%u misses=%u after-warmup=%u disp-mean=%.2f ms "
           "allow=%.2f ms (L=%.2f ms)\n",
           rs.targeted, rs.misses_total, rs.misses_after_warmup, (double)mean_disp / 1e6,
           (double)st->allow_ns / 1e6, (double)m_tb.allowance / 1e6);
    assert(rs.targeted >= 2990u);
    assert(rs.misses_after_warmup * 100u < 2700u);
    assert(st->allow_ns > (int64_t)P180 && st->allow_ns < (int64_t)(2u * P180));
    assert(mean_disp <= m_tb.work + 2u * m_tb.refresh);
}

static void test_ring_overflow(void) {
    wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    for (uint64_t i = 0u; i < WUI_TK_PACER_RING + 1u; i++) {
        wui_tk_host_pacer_sample s = shown(T0 + i * P60, 2u * MS, 5u * MS, (uint32_t)P60,
                                           WUI_TK_HOST_PRESENT_FIXED_RATE);
        wui_tk_host_note_presentation(&pacer, &s);
    }
    wui_tk_pacer_state *st = state(&pacer);
    assert(atomic_load(&st->dropped) == 1u);
    assert(atomic_load(&st->tail) == WUI_TK_PACER_RING);
    wui_tk_host_frame_plan p = plan(&pacer, T0 + 16u * P60, WUI_TK_HOST_FRAME_ON_DEMAND, 0u);
    (void)p;
    /* The 17th sample, the newest, was dropped: the phase is the 16th. */
    assert(st->head == WUI_TK_PACER_RING);
    assert(st->phase_ns == T0 + (WUI_TK_PACER_RING - 1u) * P60);
    /* The ring accepts samples again after the drain. */
    wui_tk_host_pacer_sample s = shown(T0 + 20u * P60, 2u * MS, 5u * MS, (uint32_t)P60, 0u);
    wui_tk_host_note_presentation(&pacer, &s);
    p = plan(&pacer, T0 + 20u * P60, WUI_TK_HOST_FRAME_ON_DEMAND, 0u);
    assert(st->head == WUI_TK_PACER_RING + 1u && st->phase_ns == T0 + 20u * P60);
    assert(atomic_load(&st->dropped) == 1u);
}

enum { PRODUCERS = 4, PER_PRODUCER = 20000 };

typedef struct producer_arg {
    wui_tk_host_pacer *pacer;
    unsigned id;
    atomic_int *done;
} producer_arg;

static void produce(producer_arg *pa) {
    for (unsigned i = 0u; i < PER_PRODUCER; i++) {
        uint64_t t = T0 + ((uint64_t)i * PRODUCERS + pa->id) * US;
        wui_tk_host_pacer_sample s = shown(t, 2u * MS, 5u * MS, (uint32_t)P60,
                                           WUI_TK_HOST_PRESENT_FIXED_RATE);
        wui_tk_host_note_presentation(pa->pacer, &s);
    }
    atomic_fetch_add(pa->done, 1);
}

#ifdef _WIN32
static int producer(void *arg) {
    produce(arg);
    return 0;
}

static bool thread_start(test_thread *thread, producer_arg *arg) {
    return thrd_create(thread, producer, arg) == thrd_success;
}

static bool thread_join(test_thread thread) {
    return thrd_join(thread, NULL) == thrd_success;
}
#else
static void *producer(void *arg) {
    produce(arg);
    return NULL;
}

static bool thread_start(test_thread *thread, producer_arg *arg) {
    return pthread_create(thread, NULL, producer, arg) == 0;
}

static bool thread_join(test_thread thread) {
    return pthread_join(thread, NULL) == 0;
}
#endif

static void test_concurrent_producers(void) {
    static wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    atomic_int done = 0;
    test_thread threads[PRODUCERS];
    producer_arg args[PRODUCERS];
    for (unsigned i = 0u; i < PRODUCERS; i++) {
        args[i] = (producer_arg){ .pacer = &pacer, .id = i, .done = &done };
        assert(thread_start(&threads[i], &args[i]));
    }
    uint64_t now = T0;
    while (atomic_load(&done) < PRODUCERS) {
        wui_tk_host_frame_plan p;
        wui_tk_host_plan_frame(&pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS,
                               WUI_TK_GPU_PRESENT_CAP_TARGET, 0u, &p);
        now += 100u * US;
    }
    for (unsigned i = 0u; i < PRODUCERS; i++) {
        assert(thread_join(threads[i]));
    }
    wui_tk_pacer_state *st = state(&pacer);
    while (st->head != atomic_load(&st->tail)) {
        wui_tk_host_frame_plan p;
        wui_tk_host_plan_frame(&pacer, now, WUI_TK_HOST_FRAME_ON_DEMAND, 0u, 0u, &p);
    }
    unsigned dropped = atomic_load(&st->dropped);
    printf("concurrent: consumed=%u dropped=%u\n", st->head, dropped);
    assert(st->head + dropped == PRODUCERS * PER_PRODUCER);
    assert(st->head > 0u);
}

static void test_no_allocation(void) {
    wui_tk_host_pacer pacer;
#ifdef PACER_TEST_COUNTING
    atomic_store(&g_allocs, 0u);
    atomic_store(&g_counting, 1);
#endif
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    model m = { .phase = T0, .refresh = P60, .allowance = 4u * MS, .work = 3u * MS };
    run_stats rs = run_model(&m, &pacer, 200u, 0u, WUI_TK_GPU_PRESENT_CAP_TARGET);
    for (unsigned i = 0u; i < 3u * WUI_TK_PACER_RING; i++) {
        wui_tk_host_pacer_sample s = shown(T0 + i * P60, 2u * MS, 5u * MS, (uint32_t)P60, 0u);
        wui_tk_host_note_presentation(&pacer, &s);
    }
    wui_tk_host_frame_plan p = plan(&pacer, T0 + 64u * P60, WUI_TK_HOST_FRAME_UNPACED, 0u);
#ifdef PACER_TEST_COUNTING
    atomic_store(&g_counting, 0);
    unsigned long allocs = atomic_load(&g_allocs);
    printf("no-allocation: %lu allocations\n", allocs);
    assert(allocs == 0u);
#else
    printf("no-allocation: counting unavailable in this build\n");
#endif
    assert(rs.targeted > 0u && p.target_ns == 0u);
}

static void test_cancel_plan_no_runaway(void) {
    uint32_t caps = WUI_TK_GPU_PRESENT_CAP_FEEDBACK | WUI_TK_GPU_PRESENT_CAP_TARGET;
    wui_tk_host_pacer pacer;
    wui_tk_host_reset_pacer(&pacer, P50, 0u);
    wui_tk_pacer_state *st = state(&pacer);

    /* Fixed-rate: cancelling an unbuilt CONTINUOUS plan restores last_target_ns so
     * repeated cancel -> ON_DEMAND -> CONTINUOUS cycles never ratchet ahead. */
    wui_tk_host_pacer_sample s = shown(
        T0, 2u * MS, 3u * MS, (uint32_t)P50,
        WUI_TK_HOST_PRESENT_VSYNC | WUI_TK_HOST_PRESENT_FIXED_RATE);
    wui_tk_host_note_presentation(&pacer, &s);

    uint64_t now = T0 + 1u * MS;
    wui_tk_host_frame_plan p0 = plan(&pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p0.target_ns != 0u);

    wui_tk_host_frame_plan cur = p0;
    for (unsigned i = 0u; i < 50u; i++) {
        wui_tk_host_cancel_frame_plan(&pacer, &cur);
        /* A second cancel in a row is a no-op. */
        wui_tk_host_cancel_frame_plan(&pacer, &cur);
        (void)plan(&pacer, now, WUI_TK_HOST_FRAME_ON_DEMAND, caps);
        cur = plan(&pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
        assert(cur.target_ns == p0.target_ns);
        assert(cur.start_ns == p0.start_ns);
    }

    /* Without cancelling, the next CONTINUOUS plan reserves the following refresh. */
    wui_tk_host_frame_plan p_next = plan(&pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p_next.target_ns == p0.target_ns + P50);

    /* Cancelling rolls back only the latest unbuilt plan, keeping p0 reserved. */
    wui_tk_host_cancel_frame_plan(&pacer, &p_next);
    assert(st->last_target_ns == p0.target_ns);

    /* Variable-rate: repeated cancellations do not ratchet target_ns ahead. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    s = shown(T0, 500u * US, 1u * MS, (uint32_t)P60, WUI_TK_HOST_PRESENT_VARIABLE_RATE);
    wui_tk_host_note_presentation(&pacer, &s);
    p0 = plan(&pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
    assert(p0.target_ns == T0 + P60 && p0.flags == 0u && p0.start_ns > now);
    cur = p0;
    for (unsigned i = 0u; i < 50u; i++) {
        wui_tk_host_cancel_frame_plan(&pacer, &cur);
        (void)plan(&pacer, now, WUI_TK_HOST_FRAME_ON_DEMAND, caps);
        cur = plan(&pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS, caps);
        assert(cur.target_ns == p0.target_ns && cur.start_ns == p0.start_ns);
    }

    /* Phase-less CONTINUOUS: cancelling restores last_start_ns, so repeated cancel ->
     * ON_DEMAND -> CONTINUOUS cycles stay at later + P60 instead of ratcheting ahead. */
    wui_tk_host_reset_pacer(&pacer, P60, 0u);
    (void)plan(&pacer, now, WUI_TK_HOST_FRAME_CONTINUOUS, 0u);
    uint64_t later = now + 1u * MS;
    p0 = plan(&pacer, later, WUI_TK_HOST_FRAME_CONTINUOUS, 0u);
    assert(p0.target_ns == 0u && p0.start_ns == now + P60);
    wui_tk_host_cancel_frame_plan(&pacer, &p0);
    assert(st->last_start_ns == now);
    cur = plan(&pacer, later, WUI_TK_HOST_FRAME_CONTINUOUS, 0u);
    assert(cur.start_ns == p0.start_ns);
    for (unsigned i = 0u; i < 50u; i++) {
        wui_tk_host_cancel_frame_plan(&pacer, &cur);
        (void)plan(&pacer, later, WUI_TK_HOST_FRAME_ON_DEMAND, 0u);
        cur = plan(&pacer, later, WUI_TK_HOST_FRAME_CONTINUOUS, 0u);
        assert(cur.start_ns == later + P60);
    }
}

int main(void) {
    test_storage();
    test_on_demand_and_unpaced();
    test_continuous_without_phase();
    test_work_estimate();
    test_fixed_grid(WUI_TK_HOST_PRESENT_FIXED_RATE);
    test_fixed_grid(0u);
    test_variable();
    test_estimated();
    test_x11_fixed_rate_only();
    test_stale_and_discarded();
    test_allowance_rules();
    test_convergence();
    test_steady_hits();
    test_triple_buffered();
    test_allowance_drop();
    test_fifo_serialization_no_runaway();
    test_ring_overflow();
    test_concurrent_producers();
    test_no_allocation();
    test_cancel_plan_no_runaway();
    printf("pacer: all tests passed\n");
    return 0;
}
