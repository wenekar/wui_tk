/* X11 Present feedback without an X server or a GPU: the tracker rules, the wire
 * converter, the hand-built PresentSelectInput, GL swaps through a stub EGL swap, late
 * completions, display loss, the frame-request guard and pacing, the loop wake after a
 * swap on another thread, steady-state allocations, and a rendering thread that swaps
 * while the loop thread matches completions, which a TSan build checks.
 * window.c comes first, so its feature-test macros reach the system headers. */
#define _GNU_SOURCE
#define yasl_linux_egl_swap_buffers stub_swap_buffers
#define _XGetRequest stub_get_request
#define _XSetLastRequestRead stub_last_request_read
#define XFlush stub_flush
#include "../../src/platform/x11/window.c"
#undef yasl_linux_egl_swap_buffers
#undef _XGetRequest
#undef _XSetLastRequestRead
#undef XFlush

#include "common/loop.h"

#include <dlfcn.h>
#include <sched.h>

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

#define OPCODE 147
#define EID 0x1234u
#define WINDOW 42
#define STUB_SURFACE ((EGLSurface)(uintptr_t)0x5a)
#define DISPLAY_REFRESH 16666666u
#define SURFACE_REFRESH 33333333.0
#define STRESS_SWAPS 4000
#define SHOWN YASL_PRESENTED_SHOWN
#define DISCARDED YASL_PRESENTED_DISCARDED
#define UNTRACKED YASL_PRESENTED_UNTRACKED
#define HW_FLIP (YASL_PRESENT_HW_CLOCK | YASL_PRESENT_HW_COMPLETION | YASL_PRESENT_ZERO_COPY)
/* Mesa's swap interval range for X11 DRI3 configs without a vblank_mode override. */
#define MESA_SWAP_MAX 1000

/* The host's token ring (WUI_TK_YASL_PRESENT_SLOTS) is sized to hold every token that the
 * X11 tracker holds, and the host cannot include present.h to check the bound. */
_Static_assert(X11_PRESENT_RING == 16, "the X11 tracker holds 16 tokens");

#if COUNT_ALLOCATIONS
/* Counts heap allocations on the thread that sets t_count. The interposers are hidden,
 * so only this executable and the static libyasl bind to them. */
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
    if (t_count) g_allocations++;
    union { uintptr_t u; void *(*fn)(size_t); } real = {.u = real_symbol(&g_real_malloc, "malloc")};
    return real.fn(size);
}

__attribute__((visibility("hidden")))
void *calloc(size_t count, size_t size)
{
    if (t_count) g_allocations++;
    union { uintptr_t u; void *(*fn)(size_t, size_t); } real = {
        .u = real_symbol(&g_real_calloc, "calloc")};
    return real.fn(count, size);
}

__attribute__((visibility("hidden")))
void *realloc(void *ptr, size_t size)
{
    if (t_count) g_allocations++;
    union { uintptr_t u; void *(*fn)(void *, size_t); } real = {
        .u = real_symbol(&g_real_realloc, "realloc")};
    return real.fn(ptr, size);
}
#endif

/* Xlib stand-ins: a Display without a connection, a request buffer that records the
 * PresentSelectInput bytes, and a converter that Present events must not reach. */
static XID fake_alloc_id(Display *dpy)
{
    (void)dpy;
    return EID;
}

static struct _XDisplay fake_display = {.resource_alloc = fake_alloc_id};
static unsigned char request[64];
static size_t request_size;
static bool request_fails;
static int flushes, foreign_conversions;

void *stub_get_request(Display *dpy, CARD8 type, size_t len)
{
    assert(dpy == &fake_display && len <= sizeof(request) && len % 4 == 0);
    if (request_fails) return NULL;
    memset(request, 0xaa, sizeof(request));
    request[0] = type;
    uint16_t words = (uint16_t)(len / 4);
    memcpy(request + 2, &words, sizeof(words));
    request_size = len;
    return request;
}

unsigned long stub_last_request_read(Display *dpy, xGenericReply *reply)
{
    assert(dpy == &fake_display && reply);
    return 77;
}

int stub_flush(Display *dpy)
{
    assert(dpy == &fake_display);
    flushes++;
    return 1;
}

static Bool foreign_converter(Display *dpy, XEvent *re, xEvent *wire)
{
    (void)dpy; (void)re; (void)wire;
    foreign_conversions++;
    return False;
}

/* The stub swap numbers successful swaps as Mesa's DRI3 loader does. swap_hook runs inside
 * the swap with the serial that the swap sends, as the loop thread can while
 * eglSwapBuffers has not returned. */
static atomic_bool swap_fails;
static _Atomic uint32_t mesa_serial;
static void (*swap_hook)(uint32_t serial);
static _Thread_local uint32_t t_sent_serial;

bool stub_swap_buffers(const struct yasl_linux_egl_display *d, EGLSurface surface)
{
    assert(d && d->initialized && surface == STUB_SURFACE);
    uint32_t serial = atomic_load(&mesa_serial) + 1;
    if (swap_hook) swap_hook(serial);
    if (atomic_load(&swap_fails)) {
        errno = EIO;
        return false;
    }
    atomic_store(&mesa_serial, serial);
    t_sent_serial = serial;
    return true;
}

static struct x11_display fx_display;
static struct x11_surface fx_surface;

static void fixture_open(bool mesa_dri)
{
    struct x11_display *d = &fx_display;
    struct x11_surface *s = &fx_surface;
    memset(d, 0, sizeof(*d));
    memset(s, 0, sizeof(*s));
    d->base.ops = &yasl_x11_backend;
    d->loop = yasl_loop_create();
    assert(d->loop);
    d->base.loop = d->loop;
    assert(yasl_private_events_open(&d->base));
    assert(pthread_mutex_init(&d->egl_mutex, NULL) == 0);
    d->egl.initialized = true;
    d->egl.mesa_dri = mesa_dri;
    d->native = &fake_display;
    d->present_opcode = present_wire_opcode = OPCODE;
    previous_generic_converter = foreign_converter;
    atomic_store(&d->refresh_atomic, DISPLAY_REFRESH);
    s->base.display = &d->base;
    s->base.presenter = YASL_PRIVATE_PRESENTER_GL;
    s->gl_surface = STUB_SURFACE;
    s->window = WINDOW;
    s->swap_interval = 1;
    s->swap_min = 0;
    s->swap_max = MESA_SWAP_MAX;
    /* The surface retains the refresh copied at creation; reports use the display's. */
    s->clock.refresh_ns = SURFACE_REFRESH;
    assert(pthread_mutex_init(&s->present_lock, NULL) == 0);
    assert(yasl_private_events_register(&s->base));
    d->surfaces = s;
    atomic_store(&mesa_serial, 0);
    atomic_store(&swap_fails, false);
    swap_hook = NULL;
    request_fails = false;
    flushes = 0;
}

static void fixture_close(void)
{
    struct yasl_private_event e;
    while (yasl_private_display_poll_event(&fx_display.base, &e))
        assert(e.type != YASL_PRIVATE_EVENT_PRESENTED);
    if (fx_surface.present_guard)
        yasl_private_surface_del_timer(&fx_surface.base, fx_surface.present_guard);
    free(fx_surface.base.timers);
    yasl_private_events_unregister(&fx_surface.base);
    assert(pthread_mutex_destroy(&fx_surface.present_lock) == 0);
    assert(pthread_mutex_destroy(&fx_display.egl_mutex) == 0);
    yasl_private_events_close(&fx_display.base);
    assert(yasl_loop_destroy(fx_display.loop) == 0);
}

static bool swap(uint64_t token, bool *claimed)
{
    *claimed = false;
    return gl_swap_buffers(&fx_display.base, &fx_surface.base, token, claimed);
}

static void swap_claimed(uint64_t token, bool expect_claim)
{
    bool claimed;
    assert(swap(token, &claimed));
    assert(claimed == expect_claim);
}

/* Delivers a CompleteNotify as the loop thread does: through the wire converter, then
 * through the dispatch branch. */
static void complete_kind(uint32_t serial, uint64_t ust, uint8_t mode, uint8_t kind)
{
    unsigned char wire[40] = {GenericEvent, OPCODE};
    uint16_t evtype = PresentCompleteNotify;
    uint32_t eid = atomic_load(&fx_surface.present_eid);
    memcpy(wire + 8, &evtype, sizeof(evtype));
    wire[10] = kind;
    wire[11] = mode;
    memcpy(wire + 12, &eid, sizeof(eid));
    memcpy(wire + 20, &serial, sizeof(serial));
    memcpy(wire + 24, &ust, sizeof(ust));
    XEvent event;
    assert(present_wire_to_event(&fake_display, &event, (xEvent *)wire));
    assert(present_decoded(&fx_display, &event));
    struct x11_present_xevent pe;
    memcpy(&pe, &event, sizeof(pe));
    present_complete(&fx_display, &pe);
}

static void complete(uint32_t serial, uint64_t ust, uint8_t mode)
{
    complete_kind(serial, ust, mode, PresentCompleteKindPixmap);
}

/* Returns the next queued PRESENTED event, or false when none is queued. */
static bool next_report(struct yasl_private_present_event *out)
{
    struct yasl_private_event e;
    while (yasl_private_display_poll_event(&fx_display.base, &e)) {
        if (e.type != YASL_PRIVATE_EVENT_PRESENTED) continue;
        assert(e.surface == &fx_surface.base);
        *out = e.present;
        return true;
    }
    return false;
}

static void expect_report(uint64_t token, uint8_t outcome, uint64_t presented_ns, uint32_t flags)
{
    struct yasl_private_present_event p;
    assert(next_report(&p));
    assert(p.token == token && p.outcome == outcome);
    assert(p.presented_ns == presented_ns && p.flags == flags);
    assert(p.refresh_ns == DISPLAY_REFRESH);
}

static void expect_no_report(void)
{
    struct yasl_private_present_event p;
    assert(!next_report(&p));
}

/* Tracker helpers for the pure-logic cases. */
static struct x11_present_resolution res[2 * X11_PRESENT_RING];

static bool track_swap(struct x11_present_track *t, uint64_t token, bool sent, uint64_t now,
                       int *resolved)
{
    bool tagged, claimed;
    int n = x11_present_note(t, token, true, &tagged, res);
    n += x11_present_settle(t, sent, now, &claimed, res + n);
    if (resolved) *resolved = n;
    else assert(n == 0);
    return claimed;
}

static int track_complete_late(struct x11_present_track *t, uint32_t serial, uint8_t mode,
                               bool xwayland, uint64_t now, bool *late)
{
    struct x11_present_complete c = {.serial = serial, .ust_us = 1000u + serial, .mode = mode};
    return x11_present_complete(t, &c, xwayland, now, late, res);
}

static int track_complete(struct x11_present_track *t, uint32_t serial, uint8_t mode, bool xwayland)
{
    bool late;
    int n = track_complete_late(t, serial, mode, xwayland, 5000, &late);
    assert(!late);
    return n;
}

static void expect_res(int i, uint64_t token, uint8_t outcome)
{
    assert(res[i].token == token && res[i].outcome == outcome);
}

/* M1, M4, and the mode table: a completion resolves the swap with its serial. A Flip on
 * Xorg reports hardware flags, with VSYNC when the swap waited for a refresh; Copy,
 * SuboptimalCopy, and every mode on Xwayland report ESTIMATED; Skip is DISCARDED; a
 * completion without a time is UNTRACKED. */
static void test_modes(void)
{
    struct x11_present_track t = {0};
    assert(track_swap(&t, 1, true, 10, NULL));
    assert(x11_present_outstanding(&t) == 0);
    assert(track_complete(&t, 1, PresentCompleteModeCopy, false) == 1);
    expect_res(0, 1, SHOWN);
    assert(res[0].presented_ns == 1001000u && res[0].flags == YASL_PRESENT_ESTIMATED);
    assert(t.seen && !t.none && t.last_serial == 1);

    bool tagged, claimed;
    assert(x11_present_note(&t, 2, true, &tagged, res) == 0 && tagged);
    assert(x11_present_settle(&t, true, 20, &claimed, res) == 0 && claimed);
    assert(x11_present_note(&t, 3, false, &tagged, res) == 0 && tagged);
    assert(x11_present_settle(&t, true, 30, &claimed, res) == 0 && claimed);
    assert(track_complete(&t, 2, PresentCompleteModeFlip, false) == 1);
    expect_res(0, 2, SHOWN);
    assert(res[0].flags == (HW_FLIP | YASL_PRESENT_VSYNC));
    assert(track_complete(&t, 3, PresentCompleteModeFlip, false) == 1);
    expect_res(0, 3, SHOWN);
    assert(res[0].flags == HW_FLIP);

    assert(track_swap(&t, 4, true, 40, NULL));
    assert(track_complete(&t, 4, PresentCompleteModeFlip, true) == 1);
    expect_res(0, 4, SHOWN);
    assert(res[0].flags == YASL_PRESENT_ESTIMATED && res[0].presented_ns == 1004000u);
    assert(track_swap(&t, 5, true, 50, NULL));
    assert(track_complete(&t, 5, PresentCompleteModeSuboptimalCopy, false) == 1);
    assert(res[0].outcome == SHOWN && res[0].flags == YASL_PRESENT_ESTIMATED);
    assert(track_swap(&t, 6, true, 60, NULL));
    assert(track_complete(&t, 6, PresentCompleteModeSkip, false) == 1);
    expect_res(0, 6, DISCARDED);
    assert(res[0].presented_ns == 0 && res[0].flags == 0);
    assert(track_swap(&t, 7, true, 70, NULL));
    struct x11_present_complete no_time = {.serial = 7, .ust_us = 0, .mode = PresentCompleteModeFlip};
    bool late;
    assert(x11_present_complete(&t, &no_time, false, 80, &late, res) == 1 && !late);
    expect_res(0, 7, UNTRACKED);
    assert(res[0].presented_ns == 0 && res[0].flags == 0);
}

/* M3 and M5: a completion past a waiting entry resolves that entry UNTRACKED, because its
 * own completion can no longer arrive; completions of untagged swaps do not resolve tokens. */
static void test_missing_and_untagged(void)
{
    struct x11_present_track t = {0};
    assert(!track_swap(&t, 0, true, 1, NULL));
    assert(!track_swap(&t, 0, true, 2, NULL));
    assert(track_swap(&t, 1, true, 3, NULL));
    assert(track_swap(&t, 2, true, 4, NULL));
    assert(track_swap(&t, 3, true, 5, NULL));
    assert(track_complete(&t, 1, PresentCompleteModeCopy, false) == 0);
    assert(track_complete(&t, 2, PresentCompleteModeCopy, false) == 0);
    assert(x11_present_outstanding(&t) == 3);
    assert(track_complete(&t, 4, PresentCompleteModeCopy, false) == 2);
    expect_res(0, 1, UNTRACKED);
    expect_res(1, 2, SHOWN);
    assert(track_complete(&t, 5, PresentCompleteModeCopy, false) == 1);
    expect_res(0, 3, SHOWN);
    assert(x11_present_outstanding(&t) == 0 && t.count == 0);
}

/* A completion at or below the newest completion serial is late, as a Flip completion is
 * on Xorg when the Copy of the next swap executes first. The newer completion resolved the
 * late swap's token UNTRACKED, the late completion changes nothing, and later swaps still
 * match their own serials. */
static void test_late_completion(void)
{
    struct x11_present_track t = {0};
    for (uint64_t token = 1; token <= 3; token++)
        assert(track_swap(&t, token, true, token, NULL));
    assert(track_complete(&t, 1, PresentCompleteModeFlip, false) == 1);
    expect_res(0, 1, SHOWN);
    bool late;
    assert(track_complete_late(&t, 3, PresentCompleteModeCopy, false, 20, &late) == 2 && !late);
    expect_res(0, 2, UNTRACKED);
    expect_res(1, 3, SHOWN);
    assert(t.wait_ns == 20);
    assert(track_complete_late(&t, 2, PresentCompleteModeFlip, false, 30, &late) == 0 && late);
    assert(track_complete_late(&t, 3, PresentCompleteModeCopy, false, 40, &late) == 0 && late);
    assert(t.sent == 3 && t.last_serial == 3 && t.wait_ns == 20 && t.count == 0);
    for (uint64_t token = 4; token <= 5; token++)
        assert(track_swap(&t, token, true, 50, NULL));
    assert(track_complete(&t, 4, PresentCompleteModeFlip, false) == 1);
    expect_res(0, 4, SHOWN);
    assert(res[0].presented_ns == 1004000u);
    assert(track_complete(&t, 5, PresentCompleteModeFlip, false) == 1);
    expect_res(0, 5, SHOWN);
    assert(res[0].presented_ns == 1005000u);

    /* The first completion is never late, even when it passes waiting entries. */
    struct x11_present_track fresh = {0};
    assert(track_swap(&fresh, 1, true, 1, NULL));
    assert(track_swap(&fresh, 2, true, 2, NULL));
    assert(track_complete(&fresh, 2, PresentCompleteModeCopy, false) == 2);
    expect_res(0, 1, UNTRACKED);
    expect_res(1, 2, SHOWN);
    assert(track_complete_late(&fresh, 1, PresentCompleteModeFlip, false, 60, &late) == 0 && late);
}

/* Serials compare across the 32-bit wrap. */
static void test_serial_wrap(void)
{
    struct x11_present_track t = {.sent = UINT32_MAX - 1, .last_serial = UINT32_MAX - 1, .seen = true};
    assert(track_swap(&t, 1, true, 1, NULL));
    assert(track_swap(&t, 2, true, 2, NULL));
    assert(x11_present_outstanding(&t) == 2);
    assert(track_complete(&t, UINT32_MAX, PresentCompleteModeCopy, false) == 1);
    expect_res(0, 1, SHOWN);
    assert(track_complete(&t, 0, PresentCompleteModeCopy, false) == 1);
    expect_res(0, 2, SHOWN);
    assert(x11_present_outstanding(&t) == 0);
    bool late;
    assert(track_complete_late(&t, UINT32_MAX, PresentCompleteModeFlip, false, 1, &late) == 0);
    assert(late && t.last_serial == 0);
}

/* A failed swap retracts its note and does not yield a resolution, and the next swap takes
 * the serial that the failed swap would have sent. */
static void test_retract(void)
{
    struct x11_present_track t = {0};
    assert(!track_swap(&t, 1, false, 1, NULL));
    assert(t.sent == 0 && t.count == 0);
    assert(track_swap(&t, 2, true, 2, NULL));
    assert(track_complete(&t, 1, PresentCompleteModeCopy, false) == 1);
    expect_res(0, 2, SHOWN);
}

/* A completion that overtakes the return of its swap waits for the settle, which delivers
 * it when the swap succeeded and drops it when the swap failed. */
static void test_overtaking_completion(void)
{
    struct x11_present_track t = {0};
    bool tagged, claimed;
    assert(x11_present_note(&t, 1, true, &tagged, res) == 0 && tagged);
    assert(track_complete(&t, 1, PresentCompleteModeFlip, false) == 0);
    assert(x11_present_settle(&t, true, 1, &claimed, res) == 1 && claimed);
    expect_res(0, 1, SHOWN);
    assert(res[0].flags == (HW_FLIP | YASL_PRESENT_VSYNC));
    assert(t.count == 0 && x11_present_outstanding(&t) == 0);

    assert(x11_present_note(&t, 2, true, &tagged, res) == 0 && tagged);
    assert(track_complete(&t, 2, PresentCompleteModeCopy, false) == 0);
    assert(x11_present_settle(&t, false, 2, &claimed, res) == 0 && !claimed);
    assert(t.count == 0 && !t.result_ready);

    /* A completion past the noted serial means the swap's own completion cannot come. */
    assert(x11_present_note(&t, 3, true, &tagged, res) == 0 && tagged);
    assert(track_complete(&t, t.sent + 2, PresentCompleteModeCopy, false) == 0);
    assert(x11_present_settle(&t, true, 3, &claimed, res) == 1 && claimed);
    expect_res(0, 3, UNTRACKED);
}

/* Without completions, the eighth tagged swap resolves every waiting token UNTRACKED and
 * later swaps do not accept tokens. The first completion restores tracking, and serials stay
 * aligned because refused swaps still count. */
static void test_no_feedback(void)
{
    struct x11_present_track t = {0};
    for (uint64_t token = 1; token < X11_PRESENT_UNANSWERED; token++)
        assert(track_swap(&t, token, true, token, NULL));
    bool tagged, claimed;
    int n = x11_present_note(&t, 8, true, &tagged, res);
    assert(n == X11_PRESENT_UNANSWERED - 1 && !tagged && t.none);
    for (int i = 0; i < n; i++)
        expect_res(i, (uint64_t)i + 1, UNTRACKED);
    assert(x11_present_settle(&t, true, 8, &claimed, res) == 0 && !claimed);
    assert(x11_present_note(&t, 9, true, &tagged, res) == 0 && !tagged);
    assert(x11_present_settle(&t, true, 9, &claimed, res) == 0 && !claimed);
    assert(x11_present_outstanding(&t) == 0 && t.sent == 9);

    assert(track_complete(&t, 3, PresentCompleteModeCopy, false) == 0);
    assert(t.seen && !t.none && x11_present_outstanding(&t) == 6);
    assert(track_swap(&t, 10, true, 10, NULL));
    for (uint32_t serial = 4; serial <= 9; serial++)
        assert(track_complete(&t, serial, PresentCompleteModeCopy, false) == 0);
    assert(track_complete(&t, 10, PresentCompleteModeCopy, false) == 1);
    expect_res(0, 10, SHOWN);
    /* Once completions arrived, swaps without them never count as missing feedback. */
    for (uint64_t token = 11; token < 40; token++)
        assert(track_swap(&t, token, true, token, &n) && !t.none);
}

/* A tagged note into a full tracker pushes the oldest token out UNTRACKED before the swap,
 * so the tracker never holds more than X11_PRESENT_RING tokens; the others still match. */
static void test_overflow(void)
{
    struct x11_present_track t = {0};
    assert(!track_swap(&t, 0, true, 1, NULL));
    assert(track_complete(&t, 1, PresentCompleteModeCopy, false) == 0);
    for (uint64_t token = 1; token <= X11_PRESENT_RING; token++)
        assert(track_swap(&t, token, true, token, NULL));
    assert(t.count == X11_PRESENT_RING);
    bool tagged, claimed;
    assert(x11_present_note(&t, X11_PRESENT_RING + 1, true, &tagged, res) == 1 && tagged);
    expect_res(0, 1, UNTRACKED);
    assert(t.count + t.swap_tagged == X11_PRESENT_RING);
    assert(x11_present_settle(&t, true, 99, &claimed, res) == 0 && claimed);
    assert(t.count == X11_PRESENT_RING);
    for (uint32_t serial = 3; serial <= X11_PRESENT_RING + 2; serial++) {
        assert(track_complete(&t, serial, PresentCompleteModeCopy, false) == 1);
        expect_res(0, serial - 1, SHOWN);
    }
    assert(t.count == 0);
}

/* A drain resolves waiting tokens; a swap between note and settle retains its resolution for
 * the settle, which delivers it only for a successful swap. */
static void test_drain(void)
{
    struct x11_present_track t = {0};
    assert(track_swap(&t, 1, true, 1, NULL));
    assert(track_swap(&t, 2, true, 2, NULL));
    bool tagged, claimed;
    assert(x11_present_note(&t, 3, true, &tagged, res) == 0 && tagged);
    assert(x11_present_drain(&t, UNTRACKED, res) == 2);
    expect_res(0, 1, UNTRACKED);
    expect_res(1, 2, UNTRACKED);
    assert(x11_present_drain(&t, UNTRACKED, res) == 0);
    assert(x11_present_settle(&t, true, 3, &claimed, res) == 1 && claimed);
    expect_res(0, 3, UNTRACKED);

    assert(x11_present_note(&t, 4, true, &tagged, res) == 0 && tagged);
    assert(x11_present_drain(&t, UNTRACKED, res) == 0);
    assert(x11_present_settle(&t, false, 4, &claimed, res) == 0 && !claimed);
    assert(t.count == 0);
}

/* The wait for a completion starts at the first swap without one and restarts at each
 * completion. */
static void test_wait_start(void)
{
    struct x11_present_track t = {0};
    assert(track_swap(&t, 1, true, 100, NULL));
    assert(track_complete(&t, 1, PresentCompleteModeCopy, false) == 1);
    assert(t.wait_ns == 5000);
    assert(track_swap(&t, 2, true, 6000, NULL));
    assert(t.wait_ns == 6000 && x11_present_outstanding(&t) == 1);
    assert(track_swap(&t, 3, true, 7000, NULL));
    assert(t.wait_ns == 6000 && x11_present_outstanding(&t) == 2);
    struct x11_present_complete c = {.serial = 2, .ust_us = 1, .mode = PresentCompleteModeCopy};
    bool late;
    assert(x11_present_complete(&t, &c, false, 8000, &late, res) == 1 && !late);
    assert(t.wait_ns == 8000 && x11_present_outstanding(&t) == 1);
}

/* The converter decodes a 40-byte CompleteNotify at its wire offsets into an event with
 * cookie 0 and data NULL, reads evtype as 16 bits, and passes the GenericEvents of other
 * extensions to the converter it replaced. Dispatch takes only the decoded events: a
 * cookie converter that another library registers for Present takes precedence in Xlib,
 * and its events carry a nonzero cookie. */
static void test_converter(void)
{
    present_wire_opcode = OPCODE;
    previous_generic_converter = foreign_converter;
    unsigned char wire[40] = {0};
    wire[0] = GenericEvent;
    wire[1] = OPCODE;
    uint32_t length = 2, eid = EID, window = WINDOW, serial = 0x01020304u;
    uint64_t ust = 0x1122334455667788ull, msc = 0x99aabbccddeeff00ull;
    uint16_t evtype = PresentCompleteNotify;
    memcpy(wire + 4, &length, 4);
    memcpy(wire + 8, &evtype, 2);
    wire[10] = PresentCompleteKindPixmap;
    wire[11] = PresentCompleteModeFlip;
    memcpy(wire + 12, &eid, 4);
    memcpy(wire + 16, &window, 4);
    memcpy(wire + 20, &serial, 4);
    memcpy(wire + 24, &ust, 8);
    memcpy(wire + 32, &msc, 8);
    XEvent event;
    memset(&event, 0xff, sizeof(event));
    assert(present_wire_to_event(&fake_display, &event, (xEvent *)wire));
    struct x11_present_xevent pe;
    memcpy(&pe, &event, sizeof(pe));
    assert(pe.header.type == GenericEvent && pe.header.extension == OPCODE);
    assert(pe.header.evtype == PresentCompleteNotify && pe.header.serial == 77);
    assert(pe.header.display == &fake_display && !pe.header.send_event);
    assert(pe.header.cookie == 0 && pe.header.data == NULL);
    assert(pe.kind == PresentCompleteKindPixmap && pe.mode == PresentCompleteModeFlip);
    assert(pe.eid == EID && pe.serial == serial && pe.ust == ust && pe.msc == msc);
    static struct x11_display decoder = {.present_opcode = OPCODE};
    assert(present_decoded(&decoder, &event));
    XEvent cookie = event;
    cookie.xcookie.cookie = 3;
    cookie.xcookie.data = &decoder;
    assert(!present_decoded(&decoder, &cookie));
    cookie.xcookie.cookie = 0;
    cookie.xcookie.extension = OPCODE + 1;
    assert(!present_decoded(&decoder, &cookie));
    decoder.present_opcode = 0;
    assert(!present_decoded(&decoder, &event));

    /* A high evtype byte belongs to the event type, so this event is not a completion. */
    wire[0] = GenericEvent | 0x80;
    wire[9] = 1;
    memset(&event, 0, sizeof(event));
    assert(present_wire_to_event(&fake_display, &event, (xEvent *)wire));
    memcpy(&pe, &event, sizeof(pe));
    assert(pe.header.evtype == 0x0101 && pe.header.send_event);
    assert(pe.kind == 0 && pe.eid == 0 && pe.serial == 0 && pe.ust == 0);

    wire[1] = OPCODE + 1;
    assert(!present_wire_to_event(&fake_display, &event, (xEvent *)wire));
    assert(foreign_conversions == 1);
}

/* PresentSelectInput carries the major opcode, minor opcode 3, a length of 4 words, the
 * new event context, the window, and CompleteNotify alone, and is flushed at once. */
static void test_select_request(void)
{
    present_wire_opcode = OPCODE;
    flushes = 0;
    assert(present_select(&fake_display, WINDOW) == EID);
    assert(request_size == 16 && flushes == 1);
    uint16_t length;
    uint32_t eid, window, mask;
    memcpy(&length, request + 2, 2);
    memcpy(&eid, request + 4, 4);
    memcpy(&window, request + 8, 4);
    memcpy(&mask, request + 12, 4);
    assert(request[0] == OPCODE && request[1] == X_PresentSelectInput);
    assert(length == 4 && eid == EID && window == WINDOW && mask == PresentCompleteNotifyMask);
    request_fails = true;
    assert(present_select(&fake_display, WINDOW) == 0);
    request_fails = false;
}

/* GL swaps through the backend: untagged swaps count toward the serials without selecting
 * an event context, the first tagged swap selects one, completions of the earlier swaps do
 * not resolve tokens, and the tagged frame reports SHOWN with the display refresh. A
 * completion updates the frame clock and answers a waiting frame request; NotifyMSC
 * completions do neither. */
static void test_gl_swaps(void)
{
    fixture_open(true);
    struct x11_surface *s = &fx_surface;
    swap_claimed(0, false);
    swap_claimed(0, false);
    assert(atomic_load(&s->present_eid) == 0 && flushes == 0);
    swap_claimed(5, true);
    assert(atomic_load(&s->present_eid) == EID && flushes == 1);
    swap_claimed(6, true);
    assert(flushes == 1);
    expect_no_report();

    s->base.frame_requested = true;
    complete_kind(1, 500, PresentCompleteModeCopy, PresentCompleteKindNotifyMSC);
    assert(s->base.frame_requested && s->clock.source == YASL_PRIVATE_TIMING_UNKNOWN);
    complete(1, 1000, PresentCompleteModeCopy);
    assert(!s->base.frame_requested && s->base.refresh_owed);
    complete(2, 2000, PresentCompleteModeCopy);
    expect_no_report();
    complete(3, 3000, PresentCompleteModeCopy);
    expect_report(5, SHOWN, 3000000u, YASL_PRESENT_ESTIMATED);
    assert(s->clock.last_present_ns == 3000000u);
    assert(s->clock.source == YASL_PRIVATE_TIMING_PRESENTATION);
    fx_display.xwayland = true;
    complete(4, 4000, PresentCompleteModeFlip);
    expect_report(6, SHOWN, 4000000u, YASL_PRESENT_ESTIMATED);
    fx_display.xwayland = false;

    /* A completion for another event context or of another extension event type is not
     * this surface's. */
    swap_claimed(7, true);
    struct x11_present_xevent other = {
        .header = {.type = GenericEvent, .extension = OPCODE, .evtype = PresentCompleteNotify},
        .kind = PresentCompleteKindPixmap, .eid = EID + 1, .serial = 5, .ust = 1,
    };
    present_complete(&fx_display, &other);
    other.eid = EID;
    other.header.evtype = PresentIdleNotify;
    present_complete(&fx_display, &other);
    expect_no_report();
    complete(5, 5000, PresentCompleteModeSkip);
    expect_report(7, DISCARDED, 0, 0);
    assert(s->clock.last_present_ns == 4000000u);

    /* A failed swap does not report and leaves the serials aligned. */
    atomic_store(&swap_fails, true);
    bool claimed;
    errno = 0;
    assert(!swap(8, &claimed) && errno == EIO);
    atomic_store(&swap_fails, false);
    swap_claimed(9, true);
    complete(6, 6000, PresentCompleteModeCopy);
    expect_report(9, SHOWN, 6000000u, YASL_PRESENT_ESTIMATED);
    fixture_close();
}

/* Without a Mesa DRI driver or without Present, swaps neither select an event context nor
 * claim tokens, so the common layer reports them UNTRACKED. */
static void test_untracked_drivers(void)
{
    fixture_open(false);
    swap_claimed(1, false);
    swap_claimed(2, false);
    assert(atomic_load(&fx_surface.present_eid) == 0 && flushes == 0);
    assert(fx_surface.present.sent == 0);
    expect_no_report();
    fixture_close();

    fixture_open(true);
    fx_display.present_opcode = 0;
    swap_claimed(1, false);
    assert(atomic_load(&fx_surface.present_eid) == 0 && flushes == 0);
    fixture_close();
}

/* On Xwayland -shm, Mesa presents GL frames without Present, so the eighth tagged swap
 * resolves the waiting tokens and later swaps do not claim tokens. */
static void test_gl_no_feedback(void)
{
    fixture_open(true);
    for (uint64_t token = 1; token < X11_PRESENT_UNANSWERED; token++)
        swap_claimed(token, true);
    expect_no_report();
    swap_claimed(X11_PRESENT_UNANSWERED, false);
    for (uint64_t token = 1; token < X11_PRESENT_UNANSWERED; token++)
        expect_report(token, UNTRACKED, 0, 0);
    expect_no_report();
    swap_claimed(20, false);
    assert(atomic_load(&fx_surface.present_outstanding) == 0);
    fixture_close();
}

static void drain_during_swap(uint32_t serial)
{
    (void)serial;
    fx_display.lost = true;
    atomic_store(&fx_display.base.offline, true);
    present_drain_lost(&fx_display);
}

/* After the loss, the loop thread resolves every waiting token once, swaps that start after
 * the loss do not claim tokens, and a swap in progress during the drain yields one report
 * only when it succeeds. */
static void test_display_loss(void)
{
    fixture_open(true);
    swap_claimed(1, true);
    swap_claimed(2, true);
    fx_display.lost = true;
    atomic_store(&fx_display.base.offline, true);
    swap_claimed(3, false);
    expect_no_report();
    present_drain_lost(&fx_display);
    expect_report(1, UNTRACKED, 0, 0);
    expect_report(2, UNTRACKED, 0, 0);
    present_drain_lost(&fx_display);
    expect_no_report();
    fixture_close();

    fixture_open(true);
    swap_claimed(1, true);
    swap_hook = drain_during_swap;
    swap_claimed(2, true);
    swap_hook = NULL;
    expect_report(1, UNTRACKED, 0, 0);
    expect_report(2, UNTRACKED, 0, 0);
    expect_no_report();
    fixture_close();

    fixture_open(true);
    swap_claimed(1, true);
    swap_hook = drain_during_swap;
    atomic_store(&swap_fails, true);
    bool claimed;
    assert(!swap(2, &claimed));
    atomic_store(&swap_fails, false);
    swap_hook = NULL;
    expect_report(1, UNTRACKED, 0, 0);
    expect_no_report();
    fixture_close();
}

static void expect_display_lost(void)
{
    struct yasl_private_event e;
    assert(yasl_private_display_poll_event(&fx_display.base, &e));
    assert(e.type == YASL_PRIVATE_EVENT_DISPLAY_LOST);
}

/* The loop's prepare() and check() run the drain: every waiting token reports UNTRACKED
 * once, after DISPLAY_LOST. The drain waits until the offline flag is visible, because a
 * presenting thread that does not yet see the flag can still claim a token. */
static void test_loop_drain(void)
{
    fixture_open(true);
    swap_claimed(1, true);
    swap_claimed(2, true);
    display_lost(&fx_display);
    assert(!prepare(&fx_display.base));
    expect_display_lost();
    expect_report(1, UNTRACKED, 0, 0);
    expect_report(2, UNTRACKED, 0, 0);
    assert(!prepare(&fx_display.base));
    check(&fx_display.base);
    expect_no_report();
    fixture_close();

    fixture_open(true);
    swap_claimed(1, true);
    fx_display.lost = true;
    check(&fx_display.base);
    assert(!fx_display.present_drained);
    swap_claimed(2, true);
    expect_no_report();
    atomic_store(&fx_display.base.offline, true);
    check(&fx_display.base);
    assert(fx_display.present_drained);
    expect_report(1, UNTRACKED, 0, 0);
    expect_report(2, UNTRACKED, 0, 0);
    expect_no_report();
    fixture_close();
}

static void complete_during_swap(uint32_t serial)
{
    complete(serial, 1000u * serial, PresentCompleteModeCopy);
    expect_no_report();
}

/* A completion that the loop thread reads before eglSwapBuffers returns is reported after
 * the swap succeeds, and never for a failed swap. */
static void test_completion_during_swap(void)
{
    fixture_open(true);
    swap_claimed(1, true);
    complete(1, 1000, PresentCompleteModeCopy);
    expect_report(1, SHOWN, 1000000u, YASL_PRESENT_ESTIMATED);
    swap_hook = complete_during_swap;
    swap_claimed(2, true);
    swap_hook = NULL;
    expect_report(2, SHOWN, 2000000u, YASL_PRESENT_ESTIMATED);
    assert(atomic_load(&fx_surface.present_outstanding) == 0);
    swap_hook = complete_during_swap;
    atomic_store(&swap_fails, true);
    bool claimed;
    assert(!swap(3, &claimed));
    atomic_store(&swap_fails, false);
    swap_hook = NULL;
    expect_no_report();
    fixture_close();
}

/* A frame request waits on an outstanding swap only after the first completion and for at
 * most max(4 * refresh, 100 ms); the guard timer answers it at that deadline, and a
 * completion answers it earlier and retires the guard. */
static void test_frame_request_guard(void)
{
    fixture_open(true);
    struct x11_surface *s = &fx_surface;
    assert(present_guard_ns(&fx_display) == YASL_PRIVATE_MS_TO_NS(100));
    atomic_store(&fx_display.refresh_atomic, 40000000u);
    assert(present_guard_ns(&fx_display) == YASL_PRIVATE_MS_TO_NS(160));
    atomic_store(&fx_display.refresh_atomic, DISPLAY_REFRESH);

    swap_claimed(1, true);
    assert(!present_in_flight(&s->base) && !s->present_guard);
    complete(1, 1000, PresentCompleteModeCopy);
    expect_report(1, SHOWN, 1000000u, YASL_PRESENT_ESTIMATED);
    assert(!present_in_flight(&s->base));

    swap_claimed(2, true);
    assert(atomic_load(&s->present_outstanding) == 1);
    uint64_t now = yasl_private_loop_now_ns();
    atomic_store(&s->present_wait_ns, now - YASL_PRIVATE_MS_TO_NS(101));
    assert(!present_in_flight(&s->base) && !s->present_guard);
    atomic_store(&s->present_wait_ns, now);
    s->base.frame_requested = true;
    assert(present_in_flight(&s->base));
    yasl_private_timer_id guard = s->present_guard;
    assert(guard && yasl_private_loop_timer_armed(fx_display.loop, guard));
    assert(present_in_flight(&s->base) && s->present_guard == guard);
    int timeout = yasl_private_loop_next_timeout_ms(fx_display.loop);
    assert(timeout >= 90 && timeout <= 101);

    uint64_t deadline = now + YASL_PRIVATE_MS_TO_NS(2000);
    while (s->base.frame_requested && yasl_private_loop_now_ns() < deadline)
        assert(yasl_loop_step(fx_display.loop, 50) >= 0);
    assert(!s->base.frame_requested && s->base.refresh_owed);
    assert(yasl_private_loop_now_ns() - now >= YASL_PRIVATE_MS_TO_NS(100));
    assert(!s->present_guard && !present_in_flight(&s->base));

    /* A completion retires the guard and answers the request. */
    s->base.refresh_owed = false;
    complete(2, 2000, PresentCompleteModeCopy);
    expect_report(2, SHOWN, 2000000u, YASL_PRESENT_ESTIMATED);
    swap_claimed(3, true);
    s->base.frame_requested = true;
    assert(present_in_flight(&s->base) && s->present_guard);
    guard = s->present_guard;
    complete(3, 3000, PresentCompleteModeCopy);
    expect_report(3, SHOWN, 3000000u, YASL_PRESENT_ESTIMATED);
    assert(!s->base.frame_requested && s->base.refresh_owed);
    assert(!s->present_guard && !yasl_private_loop_timer_armed(fx_display.loop, guard));
    assert(!present_in_flight(&s->base));
    fixture_close();
}

/* After a swap at interval 0, the refresh interval paces frame requests and a completion
 * does not answer a waiting request, because the server completes such a swap as soon as
 * it executes the swap. The next swap at interval 1 restores pacing by completions. */
static void test_async_pacing(void)
{
    fixture_open(true);
    struct x11_surface *s = &fx_surface;
    swap_claimed(1, true);
    complete(1, 1000, PresentCompleteModeCopy);
    expect_report(1, SHOWN, 1000000u, YASL_PRESENT_ESTIMATED);
    s->swap_interval = 0;
    swap_claimed(2, true);
    assert(atomic_load(&s->present_outstanding) == 1 && !atomic_load(&s->present_synced));
    s->base.frame_requested = true;
    assert(!present_in_flight(&s->base) && !s->present_guard);
    complete(2, 2000, PresentCompleteModeFlip);
    expect_report(2, SHOWN, 2000000u, HW_FLIP);
    assert(s->base.frame_requested && !s->base.refresh_owed);

    s->swap_interval = 1;
    swap_claimed(3, true);
    assert(atomic_load(&s->present_synced));
    assert(present_in_flight(&s->base) && s->present_guard);
    complete(3, 3000, PresentCompleteModeCopy);
    expect_report(3, SHOWN, 3000000u, YASL_PRESENT_ESTIMATED);
    assert(!s->base.frame_requested && s->base.refresh_owed && !s->present_guard);
    fixture_close();
}

/* On Xorg, the Copy completion of a swap can arrive before the Flip completion of the swap
 * before it. That Flip completion arrives late: it does not report, move the frame clock,
 * restart the wait, answer a frame request, or retire the guard, and later swaps report
 * their own times. */
static void test_gl_late_completion(void)
{
    fixture_open(true);
    struct x11_surface *s = &fx_surface;
    s->swap_interval = 0;
    swap_claimed(101, true);
    complete(1, 1000, PresentCompleteModeFlip);
    expect_report(101, SHOWN, 1000000u, HW_FLIP);
    swap_claimed(102, true);
    swap_claimed(103, true);
    complete(3, 3000, PresentCompleteModeCopy);
    expect_report(102, UNTRACKED, 0, 0);
    expect_report(103, SHOWN, 3000000u, YASL_PRESENT_ESTIMATED);

    s->swap_interval = 1;
    swap_claimed(104, true);
    s->base.frame_requested = true;
    assert(present_in_flight(&s->base) && s->present_guard);
    yasl_private_timer_id guard = s->present_guard;
    uint64_t wait = atomic_load(&s->present_wait_ns);
    complete(2, 2500, PresentCompleteModeFlip);
    expect_no_report();
    assert(s->clock.last_present_ns == 3000000u);
    assert(s->base.frame_requested && !s->base.refresh_owed);
    assert(s->present_guard == guard && yasl_private_loop_timer_armed(fx_display.loop, guard));
    assert(atomic_load(&s->present_wait_ns) == wait);
    assert(atomic_load(&s->present_outstanding) == 1);

    swap_claimed(105, true);
    swap_claimed(106, true);
    for (uint32_t serial = 4; serial <= 6; serial++) {
        complete(serial, 1000u * serial, PresentCompleteModeFlip);
        expect_report(100u + serial, SHOWN, 1000000u * serial, HW_FLIP | YASL_PRESENT_VSYNC);
    }
    assert(!s->base.frame_requested && s->base.refresh_owed && !s->present_guard);
    assert(s->clock.last_present_ns == 6000000u);
    fixture_close();
}

/* EGL clamps the swap interval to the config's range, which Mesa narrows under its
 * vblank_mode option. With vblank_mode=0 (range 0 to 0), an interval 1 swap does not wait
 * for a refresh: its Flip lacks VSYNC, the refresh interval paces frame requests, and its
 * completion does not answer a request. With vblank_mode=3 (range 1 to 1000), an
 * interval 0 swap waits for a refresh. */
static void test_swap_range(void)
{
    fixture_open(true);
    struct x11_surface *s = &fx_surface;
    s->swap_max = 0;
    swap_claimed(1, true);
    complete(1, 1000, PresentCompleteModeCopy);
    expect_report(1, SHOWN, 1000000u, YASL_PRESENT_ESTIMATED);
    swap_claimed(2, true);
    assert(!atomic_load(&s->present_synced));
    s->base.frame_requested = true;
    assert(!present_in_flight(&s->base) && !s->present_guard);
    complete(2, 2000, PresentCompleteModeFlip);
    expect_report(2, SHOWN, 2000000u, HW_FLIP);
    assert(s->base.frame_requested && !s->base.refresh_owed);
    fixture_close();

    fixture_open(true);
    s->swap_interval = 0;
    s->swap_min = 1;
    swap_claimed(1, true);
    complete(1, 1000, PresentCompleteModeCopy);
    expect_report(1, SHOWN, 1000000u, YASL_PRESENT_ESTIMATED);
    swap_claimed(2, true);
    assert(atomic_load(&s->present_synced));
    s->base.frame_requested = true;
    assert(present_in_flight(&s->base) && s->present_guard);
    complete(2, 2000, PresentCompleteModeFlip);
    expect_report(2, SHOWN, 2000000u, HW_FLIP | YASL_PRESENT_VSYNC);
    assert(!s->base.frame_requested && s->base.refresh_owed && !s->present_guard);
    fixture_close();
}

static void *swap_on_thread(void *arg)
{
    bool claimed = false;
    bool ok = gl_swap_buffers(&fx_display.base, &fx_surface.base, (uint64_t)(uintptr_t)arg,
                              &claimed);
    assert(ok && claimed);
    return NULL;
}

/* A swap on another thread wakes the loop thread while the surface listens for
 * completions, because Mesa's swap can read the completion into xcb's queue, where the
 * loop's poll does not see it. */
static void test_offthread_wake(void)
{
    fixture_open(true);
    swap_claimed(1, true);
    uint64_t start = yasl_private_loop_now_ns();
    assert(yasl_loop_step(fx_display.loop, 50) >= 0);
    assert(yasl_private_loop_now_ns() - start >= YASL_PRIVATE_MS_TO_NS(40));

    pthread_t thread;
    assert(pthread_create(&thread, NULL, swap_on_thread, (void *)(uintptr_t)2) == 0);
    assert(pthread_join(thread, NULL) == 0);
    start = yasl_private_loop_now_ns();
    assert(yasl_loop_step(fx_display.loop, 2000) >= 0);
    assert(yasl_private_loop_now_ns() - start < YASL_PRIVATE_MS_TO_NS(1000));
    complete(1, 1000, PresentCompleteModeCopy);
    complete(2, 2000, PresentCompleteModeCopy);
    expect_report(1, SHOWN, 1000000u, YASL_PRESENT_ESTIMATED);
    expect_report(2, SHOWN, 2000000u, YASL_PRESENT_ESTIMATED);
    fixture_close();
}

/* Swapping, converting the completion, and matching a frame do not allocate once the
 * event pool is warm. */
static void test_steady_state_allocations(void)
{
#if COUNT_ALLOCATIONS
    fixture_open(true);
    struct yasl_private_present_event p;
    for (uint32_t i = 1; i <= 2; i++) {
        swap_claimed(i, true);
        complete(i, 1000u * i, PresentCompleteModeCopy);
        assert(next_report(&p));
    }
    t_count = true;
    for (uint32_t i = 3; i < 200; i++) {
        bool claimed;
        assert(swap(i, &claimed) && claimed);
        complete(i, 1000u * i, PresentCompleteModeCopy);
        assert(next_report(&p) && p.token == i && p.outcome == SHOWN);
    }
    t_count = false;
    assert(g_allocations == 0);
    fixture_close();
#endif
}

/* A rendering thread swaps tagged frames, some of which fail, while the loop thread reads
 * each sent serial as a completion, often before the swap returns. Every token of a
 * successful swap reports exactly once, with the outcome of its serial's mode unless the
 * ring pushed it out; tokens of failed swaps do not report. */
struct stress {
    atomic_bool done;
    bool claimed[STRESS_SWAPS + 1];
    uint32_t serial[STRESS_SWAPS + 1];
    int reports[STRESS_SWAPS + 1];
    struct yasl_private_present_event report[STRESS_SWAPS + 1];
};

static uint8_t stress_mode(uint32_t serial)
{
    return serial % 7 == 0 ? PresentCompleteModeSkip
         : serial % 5 == 0 ? PresentCompleteModeFlip : PresentCompleteModeCopy;
}

static void *stress_render(void *arg)
{
    struct stress *st = arg;
    for (uint64_t token = 1; token <= STRESS_SWAPS; token++) {
        bool fails = token % 13 == 0, claimed = false;
        if (fails) atomic_store(&swap_fails, true);
        t_sent_serial = 0;
        bool ok = gl_swap_buffers(&fx_display.base, &fx_surface.base, token, &claimed);
        if (fails) atomic_store(&swap_fails, false);
        assert(ok == !fails);
        st->claimed[token] = ok && claimed;
        st->serial[token] = t_sent_serial;
    }
    atomic_store(&st->done, true);
    return NULL;
}

static void stress_collect(struct stress *st)
{
    struct yasl_private_present_event p;
    while (next_report(&p)) {
        assert(p.token >= 1 && p.token <= STRESS_SWAPS && p.refresh_ns == DISPLAY_REFRESH);
        st->reports[p.token]++;
        st->report[p.token] = p;
    }
}

static void test_stress(void)
{
    fixture_open(true);
    static struct stress st;
    memset(&st, 0, sizeof(st));
    /* One completion first, so the tracker knows that completions arrive. */
    swap_claimed(UINT64_MAX, true);
    complete(1, 1000, PresentCompleteModeCopy);
    struct yasl_private_present_event p;
    assert(next_report(&p) && p.token == UINT64_MAX);
    uint32_t completed = 1;

    pthread_t thread;
    assert(pthread_create(&thread, NULL, stress_render, &st) == 0);
    for (;;) {
        bool done = atomic_load(&st.done);
        uint32_t sent = atomic_load(&mesa_serial);
        while (completed != sent) {
            completed++;
            complete(completed, 1000u * completed, stress_mode(completed));
        }
        stress_collect(&st);
        if (done && completed == atomic_load(&mesa_serial)) break;
        sched_yield();
    }
    assert(pthread_join(thread, NULL) == 0);
    stress_collect(&st);

    int pushed_out = 0;
    for (uint64_t token = 1; token <= STRESS_SWAPS; token++) {
        assert(st.claimed[token] == (token % 13 != 0));
        assert(st.reports[token] == (st.claimed[token] ? 1 : 0));
        if (!st.claimed[token]) continue;
        const struct yasl_private_present_event *r = &st.report[token];
        if (r->outcome == UNTRACKED) {
            pushed_out++;
            continue;
        }
        uint32_t serial = st.serial[token];
        uint8_t mode = stress_mode(serial);
        if (mode == PresentCompleteModeSkip) {
            assert(r->outcome == DISCARDED && !r->presented_ns && !r->flags);
            continue;
        }
        assert(r->outcome == SHOWN && r->presented_ns == 1000000ull * serial);
        assert(r->flags == (mode == PresentCompleteModeFlip ? (HW_FLIP | YASL_PRESENT_VSYNC)
                                                            : YASL_PRESENT_ESTIMATED));
    }
    fprintf(stderr, "stress: %d swaps, %d reports pushed out of the ring\n", STRESS_SWAPS,
            pushed_out);
    fixture_close();
}

int main(void)
{
    test_modes();
    test_missing_and_untagged();
    test_late_completion();
    test_serial_wrap();
    test_retract();
    test_overtaking_completion();
    test_no_feedback();
    test_overflow();
    test_drain();
    test_wait_start();
    test_converter();
    test_select_request();
    test_gl_swaps();
    test_untracked_drivers();
    test_gl_no_feedback();
    test_display_loss();
    test_loop_drain();
    test_completion_during_swap();
    test_frame_request_guard();
    test_async_pacing();
    test_gl_late_completion();
    test_swap_range();
    test_offthread_wake();
    test_steady_state_allocations();
    test_stress();
    return 0;
}
