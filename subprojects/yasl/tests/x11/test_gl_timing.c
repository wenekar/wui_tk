/* X11 GL swap timing without an X server or a GPU. A stub replaces the EGL swap, and a
 * second thread swaps the way an application's rendering thread does while the loop
 * thread reads timing(), so a TSan build reports surface state that both threads
 * access without synchronization.
 * window.c comes first, so its feature-test macros reach the system headers. */
#define yasl_linux_egl_swap_buffers stub_swap_buffers
#include "../../src/platform/x11/window.c"
#undef yasl_linux_egl_swap_buffers

#define STUB_SURFACE ((EGLSurface)(uintptr_t)0x5a)
#define REFRESH_NS 16666666.0
#define THREAD_SWAPS 20000

static atomic_bool swap_fails;
static atomic_int swaps;

bool stub_swap_buffers(const struct yasl_linux_egl_display *d, EGLSurface surface)
{
    assert(d && d->initialized && surface == STUB_SURFACE);
    atomic_fetch_add(&swaps, 1);
    return !atomic_load(&swap_fails);
}

/* yasl_gl_present without its public surface checks, which require an open display:
 * the backend swap, then the swap time in presented_ns on success. It must match the
 * store in yasl_gl_present in src/common/surface.c. The fixture display lacks the Present
 * extension, so the swap does not claim a token. */
static bool present(struct x11_display *d, struct x11_surface *s)
{
    bool claimed = false;
    if (!gl_swap_buffers(&d->base, &s->base, 7, &claimed))
        return false;
    assert(!claimed);
    atomic_store(&s->base.presented_ns, yasl_private_loop_now_ns());
    return true;
}

static void open_gl_surface(struct x11_display *d, struct x11_surface *s)
{
    *d = (struct x11_display){0};
    *s = (struct x11_surface){0};
    assert(pthread_mutex_init(&d->egl_mutex, NULL) == 0);
    d->egl.initialized = true;
    s->base.display = &d->base;
    s->base.presenter = YASL_PRIVATE_PRESENTER_GL;
    s->gl_surface = STUB_SURFACE;
    s->clock.refresh_ns = REFRESH_NS;
}

static void close_gl_surface(struct x11_display *d)
{
    assert(pthread_mutex_destroy(&d->egl_mutex) == 0);
}

/* A swap reports its submission time through timing() and leaves the frame clock,
 * which the loop thread owns, unchanged. */
static void test_swap_reports_submission(void)
{
    struct x11_display d;
    struct x11_surface s;
    open_gl_surface(&d, &s);
    yasl_private_clock_note_resize(&s.clock, 3000);

    struct yasl_private_timing t = timing(&s.base);
    assert(t.last_present_ns == 0 && t.next_present_ns == 0);
    assert(t.source == YASL_PRIVATE_TIMING_UNKNOWN);
    assert(t.refresh_ns == REFRESH_NS);

    uint64_t before = yasl_private_loop_now_ns();
    assert(present(&d, &s));
    uint64_t swapped = atomic_load(&s.base.presented_ns);
    assert(swapped >= before);
    t = timing(&s.base);
    assert(t.last_present_ns == swapped);
    assert(t.next_present_ns == swapped + (uint64_t)REFRESH_NS);
    assert(t.source == YASL_PRIVATE_TIMING_SUBMISSION);
    assert(t.refresh_ns == REFRESH_NS);
    assert(t.resize.count == 1 && t.resize.max_us == 3.0);

    assert(s.clock.last_present_ns == 0);
    assert(s.clock.source == YASL_PRIVATE_TIMING_UNKNOWN);
    assert(!s.presented);
    close_gl_surface(&d);
}

/* A failed swap records no time. A swap without initialized EGL or on a CPU surface
 * fails without calling EGL. */
static void test_failed_swap(void)
{
    struct x11_display d;
    struct x11_surface s;
    open_gl_surface(&d, &s);
    assert(present(&d, &s));
    uint64_t swapped = atomic_load(&s.base.presented_ns);

    atomic_store(&swap_fails, true);
    assert(!present(&d, &s));
    atomic_store(&swap_fails, false);
    assert(atomic_load(&s.base.presented_ns) == swapped);
    assert(timing(&s.base).last_present_ns == swapped);

    int calls = atomic_load(&swaps);
    d.egl.initialized = false;
    errno = 0;
    bool claimed = false;
    assert(!gl_swap_buffers(&d.base, &s.base, 0, &claimed) && errno == ENOTSUP);
    d.egl.initialized = true;
    s.base.presenter = YASL_PRIVATE_PRESENTER_CPU;
    errno = 0;
    assert(!gl_swap_buffers(&d.base, &s.base, 0, &claimed) && errno == EINVAL && !claimed);
    assert(atomic_load(&swaps) == calls);
    close_gl_surface(&d);
}

/* timing() reports the later of the frame clock and the GL swap time, so a newer
 * clock sample, such as a presentation time, keeps its own source. For CPU surfaces,
 * timing() reports the frame clock unchanged, because CPU commits write it on the
 * loop thread. */
static void test_later_sample_wins(void)
{
    struct x11_display d;
    struct x11_surface s;
    open_gl_surface(&d, &s);
    assert(present(&d, &s));
    uint64_t swapped = atomic_load(&s.base.presented_ns);

    s.clock.last_present_ns = swapped + 1000;
    s.clock.source = YASL_PRIVATE_TIMING_PRESENTATION;
    struct yasl_private_timing t = timing(&s.base);
    assert(t.last_present_ns == swapped + 1000);
    assert(t.source == YASL_PRIVATE_TIMING_PRESENTATION);
    assert(t.next_present_ns == swapped + 1000 + (uint64_t)REFRESH_NS);

    s.clock.last_present_ns = swapped - 1000;
    t = timing(&s.base);
    assert(t.last_present_ns == swapped);
    assert(t.source == YASL_PRIVATE_TIMING_SUBMISSION);

    s.base.presenter = YASL_PRIVATE_PRESENTER_CPU;
    s.clock.source = YASL_PRIVATE_TIMING_SUBMISSION;
    t = timing(&s.base);
    assert(t.last_present_ns == swapped - 1000);
    assert(t.source == YASL_PRIVATE_TIMING_SUBMISSION);
    close_gl_surface(&d);
}

struct render_thread {
    struct x11_display *display;
    struct x11_surface *surface;
    atomic_bool reading;
    atomic_bool done;
    atomic_int failures;
};

static void *render_frames(void *arg)
{
    struct render_thread *r = arg;
    /* Swapping starts once the loop thread begins reading timing(), so the two threads
     * overlap. */
    while (!atomic_load(&r->reading))
        sched_yield();
    for (int i = 0; i < THREAD_SWAPS; i++) {
        if (!present(r->display, r->surface))
            atomic_fetch_add(&r->failures, 1);
    }
    atomic_store(&r->done, true);
    return NULL;
}

/* The loop thread reads timing() while a rendering thread swaps, as the YASL loop does
 * when it decides how to answer a frame request. */
static void test_render_thread(void)
{
    struct x11_display d;
    struct x11_surface s;
    open_gl_surface(&d, &s);
    struct render_thread r = {.display = &d, .surface = &s};
    pthread_t thread;
    assert(pthread_create(&thread, NULL, render_frames, &r) == 0);

    uint64_t last = 0;
    long reads = 0;
    atomic_store(&r.reading, true);
    while (!atomic_load(&r.done)) {
        struct yasl_private_timing t = timing(&s.base);
        assert(t.last_present_ns >= last);
        assert(t.refresh_ns == REFRESH_NS);
        if (t.last_present_ns) {
            assert(t.source == YASL_PRIVATE_TIMING_SUBMISSION);
            assert(t.next_present_ns == t.last_present_ns + (uint64_t)REFRESH_NS);
        }
        last = t.last_present_ns;
        reads++;
    }
    assert(pthread_join(thread, NULL) == 0);

    assert(reads > 0 && atomic_load(&r.failures) == 0);
    struct yasl_private_timing t = timing(&s.base);
    assert(t.last_present_ns == atomic_load(&s.base.presented_ns) && t.last_present_ns >= last);
    assert(t.source == YASL_PRIVATE_TIMING_SUBMISSION);
    assert(s.clock.last_present_ns == 0 && !s.presented);
    close_gl_surface(&d);
}

int main(void)
{
    test_swap_reports_submission();
    test_failed_swap();
    test_later_sample_wins();
    test_render_thread();
    return 0;
}
