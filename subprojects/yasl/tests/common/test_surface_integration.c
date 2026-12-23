#define _POSIX_C_SOURCE 200809L
#include <yasl/yasl.h>
#include "common/backend.h"
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#if YASL_HAS_COCOA
void yasl_test_live_resize(yasl_surface *surface, int width, int height);
#endif
static void drain(void)
{
    yasl_event e;
    int n = 0;
    while (yasl_wait_event(&e, 0) > 0)
        assert(++n < 1000);
}
static void acquire_cpu(yasl_surface *s, struct yasl_cpu_frame *out)
{
    int rc = yasl_cpu_acquire(s, out);
    for (int tries = 0; tries < 50 && rc == -EAGAIN; tries++) {
        yasl_event e;
        assert(yasl_wait_event(&e, 10) >= 0);
        rc = yasl_cpu_acquire(s, out);
    }
    assert(rc == 0);
    assert(out->pixels && out->pixel_width > 0 && out->pixel_height > 0 &&
           out->stride_bytes >= out->pixel_width * (int)sizeof(uint32_t));
}
static void fill_cpu(const struct yasl_cpu_frame *cf, uint32_t color)
{
    int stride = cf->stride_bytes / (int)sizeof(uint32_t);
    for (int y = 0; y < cf->pixel_height; y++) {
        uint32_t *row = cf->pixels + (size_t)y * (size_t)stride;
        for (int x = 0; x < cf->pixel_width; x++)
            row[x] = color;
    }
}
/* Waits up to 2 s for the window to enter or leave fullscreen; a system that
 * ignores the request leaves it as it is. */
static void wait_fullscreen(yasl_surface *s, bool want)
{
    uint64_t deadline = yasl_time_ns() + 2000000000ull;
    while (((yasl_surface_get_info(s).state & YASL_STATE_FULLSCREEN) != 0) != want &&
           yasl_time_ns() < deadline) {
        yasl_event e;
        assert(yasl_wait_event(&e, 20) >= 0);
    }
}
static void *wrong_thread(void *data)
{
    assert(yasl_surface_set_title(data, "wrong") == -EPERM);
    assert(yasl_surface_set_background_color(data, 0) == -EPERM);
    assert(yasl_surface_set_opaque(data, true) == -EPERM);
    struct yasl_cpu_frame cf = {.pixel_width = 1, .pixel_height = 1};
    assert(yasl_cpu_acquire(data, &cf) == -EPERM && !cf.pixel_width && !cf.pixel_height);
    assert(yasl_cpu_commit(data, NULL, 0, 0) == -EPERM);
    yasl_cpu_discard(data);
    struct yasl_native native;
    assert(yasl_surface_get_native(data, &native) == -EPERM && !native.wl_display && !native.x11_display);
    return NULL;
}
struct callback_state {
    yasl_loop *loop;
    yasl_surface *window;
    int refreshes, resizes, refreshes_at_resize, final_losses;
    bool animating;
    int wait_result, shutdown_result;
    yasl_surface *made;
    int made_destroy;
};
static void on_event(void *userdata, const yasl_event *e)
{
    struct callback_state *st = userdata;
    if (e->type == YASL_EVENT_DISPLAY_LOST && e->action == YASL_LOST_FINAL)
        st->final_losses++;
    if (e->type == YASL_EVENT_WINDOW && e->surface == st->window &&
        e->window.width == 120 && e->window.height == 80) {
        st->resizes++;
        st->refreshes_at_resize = st->refreshes;
    }
    if (e->type == YASL_EVENT_REFRESH && e->surface == st->window) {
        st->refreshes++;
        /* An animation asks for its next frame before it commits this one. */
        if (st->animating)
            assert(yasl_surface_request_frame(e->surface) == 0);
        struct yasl_cpu_frame cf;
        int rc = yasl_cpu_acquire(e->surface, &cf);
        assert(rc == 0 || rc == -EAGAIN);
        if (rc == 0) {
            assert(cf.pixels && cf.pixel_width > 0 && cf.pixel_height > 0 &&
                   cf.stride_bytes >= cf.pixel_width * (int)sizeof(uint32_t));
            fill_cpu(&cf, 0xff336699u);
            assert(yasl_cpu_commit(e->surface, NULL, 0, 0) == 0);
        }
    }
    yasl_event inner;
    st->wait_result = yasl_wait_event(&inner, 0);
    st->shutdown_result = yasl_shutdown();
}
/* A loop callback runs with the display idle, so surface creation and its
 * roundtrips are allowed there. */
static uint64_t create_in_timer(void *userdata, uint64_t id, uint64_t delay_ns)
{
    (void)id; (void)delay_ns;
    struct callback_state *st = userdata;
    st->made = yasl_surface_create(&(struct yasl_surface_options){
        .title = "made by a timer", .width = 64, .height = 64});
    assert(st->made);
    st->made_destroy = yasl_surface_destroy(st->made);
    return 0;
}
static uint64_t quit_in_timer(void *userdata, uint64_t id, uint64_t delay_ns)
{
    (void)id; (void)delay_ns;
    yasl_loop_quit(userdata);
    return 0;
}
static void step_until(struct callback_state *st, const int *counter, int want)
{
    uint64_t deadline = yasl_time_ns() + 5000000000ull;
    while (*counter < want && yasl_time_ns() < deadline)
        assert(yasl_loop_step(st->loop, 50) >= 0);
    assert(*counter >= want);
}
static void test_callback_mode(enum yasl_backend backend)
{
    struct callback_state st = {.loop = yasl_loop_create()};
    assert(st.loop);
    const struct yasl_options options = {
        .backend = backend, .loop = st.loop, .on_event = on_event, .userdata = &st};
    assert(yasl_init(&options) == 0);
    assert(yasl_init(&options) == -EALREADY);
    assert(yasl_loop_destroy(st.loop) == -EBUSY);
    yasl_event e;
    assert(yasl_wait_event(&e, 0) == -EBUSY);
    st.window = yasl_surface_create(&(struct yasl_surface_options){
        .title = "callback mode", .width = 96, .height = 64});
    assert(st.window);

    /* Events reach on_event during the step, where waiting and shutdown are refused. */
    step_until(&st, &st.refreshes, 1);
    assert(st.wait_result == -EBUSY && st.shutdown_result == -EBUSY);

    /* Frame requests coalesce into one REFRESH, sent once the window can
     * show a frame. */
    int before = st.refreshes;
    assert(yasl_surface_request_frame(st.window) == 0);
    assert(yasl_surface_request_frame(st.window) == 0);
    step_until(&st, &st.refreshes, before + 1);
    for (int i = 0; i < 4; i++)
        assert(yasl_loop_step(st.loop, 25) >= 0);
    assert(st.refreshes == before + 1);

    /* A burst of requests in one display frame asks for one frame. A request
     * must not schedule a raw redraw: a backend that answers one at once would
     * answer every request itself and bypass the pacing of the surface. */
    uint64_t interval = yasl_surface_frame_interval_ns(st.window);
    assert(interval >= 1000000ull && interval <= 1000000000ull);
    before = st.refreshes;
    for (int i = 0; i < 4; i++)
        assert(yasl_surface_request_frame(st.window) == 0);
    uint64_t burst_end = yasl_time_ns() + 2 * interval + interval / 2;
    while (yasl_time_ns() < burst_end)
        assert(yasl_loop_step(st.loop, 50) >= 0);
    fprintf(stderr, "%d REFRESH events for 4 requests in 2.5 frames of %llu ns\n",
            st.refreshes - before, (unsigned long long)interval);
    assert(st.refreshes - before >= 1 && st.refreshes - before <= 3);

    /* The frame an animation presents after its request is the frame the
     * request waits for: one REFRESH per display refresh, not two. The bound
     * follows the display, so it holds at 60 Hz and at 240 Hz. */
    st.animating = true;
    assert(yasl_surface_request_frame(st.window) == 0);
    before = st.refreshes;
    uint64_t start = yasl_time_ns();
    while (yasl_time_ns() - start < 1000000000ull)
        assert(yasl_loop_step(st.loop, 50) >= 0);
    st.animating = false;
    int frames = st.refreshes - before;
    int expected = (int)(1000000000ull / interval);
    fprintf(stderr, "%d REFRESH events in 1 s of animation, %d frames of %llu ns\n",
            frames, expected, (unsigned long long)interval);
    /* A frame waits for the one before it, and a live window draws each
     * frame it is asked for. */
    assert(frames >= expected / 2 && frames <= expected + expected / 2 + 2);

    /* A resize owes one REFRESH, after its WINDOW event. */
    for (int i = 0; i < 6; i++)
        assert(yasl_loop_step(st.loop, 25) >= 0);
    before = st.refreshes;
    assert(yasl_surface_request_size(st.window, 120, 80) == 0);
    step_until(&st, &st.resizes, 1);
    for (int i = 0; i < 8; i++)
        assert(yasl_loop_step(st.loop, 25) >= 0);
    fprintf(stderr, "%d REFRESH events for one resize, %d before its WINDOW event\n",
            st.refreshes - before, st.refreshes_at_resize - before);
    assert(st.resizes == 1 && st.refreshes_at_resize == before);
    assert(st.refreshes == before + 1);

    /* An idle loop waits instead of spinning. */
    int steps = 0;
    uint64_t end = yasl_time_ns() + 300000000ull;
    while (yasl_time_ns() < end) {
        assert(yasl_loop_step(st.loop, 100) >= 0);
        steps++;
    }
    assert(steps < 30);

    assert(yasl_loop_add_timer(st.loop, 0, create_in_timer, &st));
    while (!st.made)
        assert(yasl_loop_step(st.loop, 50) >= 0);
    assert(st.made_destroy == 0);

    /* A lost event ends the session: on_event hears it as a final loss. A
     * string event with no text cannot be queued. */
    struct yasl_private_event broken = {.type = YASL_PRIVATE_EVENT_PASTE, .surface = st.window,
                                        .text = {.len = 1}};
    assert(!yasl_private_events_push(st.window->display, st.window, &broken));
    step_until(&st, &st.final_losses, 1);

    assert(yasl_loop_add_timer(st.loop, YASL_PRIVATE_MS_TO_NS(10), quit_in_timer, st.loop));
    assert(yasl_loop_run(st.loop) == 0);
    assert(yasl_shutdown() == 0);
    assert(yasl_loop_destroy(st.loop) == 0);
}
static void push(yasl_surface *s, struct yasl_private_event event)
{
    event.surface = s;
    assert(yasl_private_events_push(s->display, s, &event));
}
/* Drains the queue; returns how many WINDOW events came, each of this pixel size. */
static int windows_of(int pixel_width, int pixel_height)
{
    yasl_event e;
    int n = 0;
    while (yasl_wait_event(&e, 0) > 0)
        if (e.type == YASL_EVENT_WINDOW) {
            assert(e.window.pixel_width == pixel_width && e.window.pixel_height == pixel_height);
            n++;
        }
    return n;
}
static int refreshes;
/* Whether the display still lists the surface with this address; compared, never dereferenced. */
static bool listed(struct yasl_private_display *d, uintptr_t id)
{
    for (yasl_surface *p = d->surfaces; p; p = p->event_next)
        if ((uintptr_t)p == id)
            return true;
    return false;
}
static void refresh(yasl_surface *s)
{
    refreshes++;
    yasl_event e;
    assert(yasl_wait_event(&e, 0) == -EBUSY);
    assert(errno == EBUSY);
    assert(yasl_surface_destroy(s) == -EBUSY);
    struct yasl_surface_options options = {.width = 32, .height = 32};
    assert(!yasl_surface_create(&options) && errno == EBUSY);
    options.type = YASL_SURFACE_GL;
    assert(!yasl_surface_create(&options) && errno == EBUSY);
    /* The geometry being drawn is already current; its WINDOW event comes later. */
    struct yasl_surface_info info = yasl_surface_get_info(s);
    struct yasl_cpu_frame cf;
    assert(yasl_cpu_acquire(s, &cf) == 0);
    assert(cf.pixel_width == info.pixel_width && cf.pixel_height == info.pixel_height);
    fill_cpu(&cf, 0);
    assert(yasl_cpu_commit(s, NULL, 0, 0) == 0);
}
/* Commits a CPU frame with token, waits up to 3 s for its PRESENTED event, and returns that
 * event; committed_ns receives the commit time. */
static yasl_event commit_tagged(yasl_surface *s, uint64_t token, uint64_t *committed_ns)
{
    struct yasl_cpu_frame cf = {0};
    yasl_event e;
    int rc = yasl_cpu_acquire(s, &cf);
    for (int tries = 0; tries < 100 && rc == -EAGAIN; tries++) {
        assert(yasl_wait_event(&e, 10) >= 0);
        assert(e.type != YASL_EVENT_PRESENTED);
        rc = yasl_cpu_acquire(s, &cf);
    }
    assert(rc == 0);
    fill_cpu(&cf, 0xff000000u | (uint32_t)token * 0x101010u);
    *committed_ns = yasl_time_ns();
    assert(yasl_cpu_commit(s, NULL, 0, token) == 0);
    yasl_event report = {0};
    uint64_t deadline = *committed_ns + 3000000000ull;
    while (report.type != YASL_EVENT_PRESENTED && yasl_time_ns() < deadline) {
        assert(yasl_wait_event(&e, 20) >= 0);
        if (e.type == YASL_EVENT_PRESENTED)
            report = e;
    }
    assert(report.type == YASL_EVENT_PRESENTED && report.surface == s &&
           report.present.token == token);
    return report;
}
/* Commits tagged frames one at a time and requires one PRESENTED event per token. On
 * Wayland the compositor shows each frame within four refresh intervals of the commit, at
 * the refresh that YASL_TEST_REFRESH_NS names when set; on X11 CPU PresentPixmap shows
 * each frame ESTIMATED within six refresh intervals; Cocoa CPU frames report UNTRACKED. */
static void test_presented_tokens(yasl_surface *s, enum yasl_backend backend)
{
    const char *refresh_env = getenv("YASL_TEST_REFRESH_NS");
    uint64_t expected_refresh = refresh_env ? strtoull(refresh_env, NULL, 10) : 0;
    /* Each earlier commit waits for the fifo barrier of the commit before it, so a frame
     * committed now can wait behind them. The compositor applies commits in order, so once
     * the report of a tagged frame arrives, the timed frames start on an idle surface. */
    uint64_t committed;
    yasl_event report = commit_tagged(s, 100, &committed);
    assert(backend == YASL_BACKEND_COCOA || report.action == YASL_PRESENTED_SHOWN);
    uint64_t last_shown = report.present.presented_ns;
    for (uint64_t token = 1; token <= 8; token++) {
        report = commit_tagged(s, token, &committed);
        if (backend == YASL_BACKEND_COCOA) {
            assert(report.action == YASL_PRESENTED_UNTRACKED && report.present.presented_ns == 0);
            assert(report.present.refresh_ns == yasl_surface_frame_interval_ns(s));
            continue;
        }
        uint64_t refresh = report.present.refresh_ns;
        fprintf(stderr, "CPU token %llu: outcome %u, presented %lld ns after the commit, refresh %llu ns, flags %#x\n",
                (unsigned long long)token, report.action,
                (long long)(report.present.presented_ns - committed), (unsigned long long)refresh,
                report.present.flags);
        assert(report.action == YASL_PRESENTED_SHOWN);
        assert(refresh >= 1000000ull && refresh <= 1000000000ull);
        if (backend == YASL_BACKEND_WAYLAND) {
            assert(!expected_refresh || refresh == expected_refresh);
            assert(report.present.presented_ns >= committed &&
                   report.present.presented_ns <= committed + 4 * refresh);
        } else {
            assert(report.present.flags == YASL_PRESENT_ESTIMATED);
            /* Xwayland reports the refresh of its own mode, which can be shorter than the
             * compositor's frame interval that paces its frame steps. */
            assert(report.present.presented_ns >= committed &&
                   report.present.presented_ns <= committed + 6 * refresh);
        }
        assert(report.present.presented_ns > last_shown);
        last_shown = report.present.presented_ns;
    }
    yasl_event e;
    while (yasl_wait_event(&e, 0) > 0)
        assert(e.type != YASL_EVENT_PRESENTED);
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    enum yasl_backend backend = !strcmp(argv[1], "wayland") ? YASL_BACKEND_WAYLAND
                                : !strcmp(argv[1], "x11")   ? YASL_BACKEND_X11
                                                            : YASL_BACKEND_COCOA;
    const struct yasl_options options = {.backend = backend, .app_id = "org.yasl.surface-test"};
    assert(yasl_init(&options) == 0);
    assert(yasl_init(&options) == -EALREADY);
    /* Other options would need another display. */
    assert(yasl_init(&(struct yasl_options){.backend = backend}) == -EBUSY);
    assert(yasl_get_backend() == backend);
    unsigned features = yasl_get_features();
    yasl_surface *s = yasl_surface_create(
        &(struct yasl_surface_options){.title = "CPU contract", .width = 96, .height = 80, .refresh = refresh});
    if (!s) {
        fprintf(stderr, "surface: %s\n", strerror(errno));
        return 1;
    }
    assert(yasl_surface_set_userdata(s, &backend) == 0);
    assert(yasl_surface_get_userdata(s) == &backend);
    struct yasl_native native;
    assert(yasl_surface_get_native(s, &native) == 0);
    assert(backend != YASL_BACKEND_WAYLAND || (native.wl_display && native.wl_surface));
    assert(backend != YASL_BACKEND_X11 || (native.x11_display && native.x11_window));
    assert(backend != YASL_BACKEND_COCOA || (native.ns_window && native.ns_view));
    assert(yasl_surface_get_native(s, NULL) == -EINVAL);
    assert(!yasl_metal_get_layer(s) && errno == EBUSY);
    if (backend == YASL_BACKEND_COCOA) {
        assert(!(features & YASL_FEATURE_OPENGL));
        assert(!yasl_surface_create(&(struct yasl_surface_options){
            .title = "unsupported GL", .width = 64, .height = 64, .type = YASL_SURFACE_GL}));
        assert(errno == ENOTSUP);
        assert(yasl_gl_make_current(NULL) == 0);
        assert(!yasl_gl_get_proc_address("glClear") && errno == ENOTSUP);
    }
    /* The first events report the window size, then ask for a frame. */
    yasl_event e;
    int fw = 0, fh = 0;
    bool window = false;
    for (int i = 0; i < 1000; i++) {
        assert(yasl_wait_event(&e, i ? 20 : 0) >= 0);
        if (e.type == YASL_EVENT_WINDOW) {
            window = true;
            fw = e.window.pixel_width;
            fh = e.window.pixel_height;
        }
        if (e.type == YASL_EVENT_REFRESH) {
            assert(window && fw > 0 && fh > 0 && e.surface == s);
            break;
        }
    }
    assert(e.type == YASL_EVENT_REFRESH);

    struct yasl_surface_info info = yasl_surface_get_info(s);
    assert(info.pixel_width == fw && info.pixel_height == fh && info.scale > 0);

    /* Direct CPU acquire/commit/discard and readback. */
    struct yasl_cpu_frame cf = {0};
    acquire_cpu(s, &cf);
    assert(cf.pixel_width == fw && cf.pixel_height == fh);
    struct yasl_cpu_frame dup = {0};
    assert(yasl_cpu_acquire(s, &dup) == -EBUSY);
    fill_cpu(&cf, 0xff102030u);
    int stride = cf.stride_bytes / (int)sizeof(uint32_t);
    cf.pixels[(size_t)3 * (size_t)stride + 2] = 0xffaabbccu;
    struct yasl_damage full_rect = {0, 0, cf.pixel_width, cf.pixel_height};
    assert(yasl_cpu_commit(s, &full_rect, 1, 0) == 0);
    size_t total_px = (size_t)fw * (size_t)fh;
    uint32_t *rb = malloc(total_px * sizeof(*rb));
    struct yasl_private_vector2i rb_size = {0};
    assert(rb && yasl_private_surface_read_pixels(s, rb, total_px, &rb_size));
    assert(rb_size.x == fw && rb_size.y == fh && rb[0] == 0xff102030u &&
           rb[(size_t)3 * (size_t)fw + 2] == 0xffaabbccu);
    free(rb);

    /* Partial damage commit and readback. */
    acquire_cpu(s, &cf);
    fill_cpu(&cf, 0xff102030u);
    stride = cf.stride_bytes / (int)sizeof(uint32_t);
    cf.pixels[(size_t)4 * (size_t)stride + 5] = 0xff556677u;
    struct yasl_damage patch = {.x = 5, .y = 4, .width = 1, .height = 1};
    assert(yasl_cpu_commit(s, &patch, 1, 0) == 0);
    rb = malloc(total_px * sizeof(*rb));
    rb_size = (struct yasl_private_vector2i){0};
    assert(rb && yasl_private_surface_read_pixels(s, rb, total_px, &rb_size));
    assert(rb_size.x == fw && rb_size.y == fh && rb[(size_t)4 * (size_t)fw + 5] == 0xff556677u);
    free(rb);

    /* Invalid damage discards the acquired frame; explicit discard behaves the same. */
    acquire_cpu(s, &cf);
    struct yasl_damage bad = {.x = 0, .y = 0, .width = -1, .height = 1};
    assert(yasl_cpu_commit(s, &bad, 1, 0) == -EINVAL);
    assert(yasl_cpu_commit(s, NULL, 0, 0) == -EINVAL);
    acquire_cpu(s, &cf);
    yasl_cpu_discard(s);
    assert(yasl_cpu_commit(s, NULL, 0, 0) == -EINVAL);
    acquire_cpu(s, &cf);
    fill_cpu(&cf, 0xff113355u);
    assert(yasl_cpu_commit(s, NULL, 0, 0) == 0);
    test_presented_tokens(s, backend);

    /* Waiting ends on an event or the timeout, never early. */
    drain();
    uint64_t start = yasl_time_ns();
    int n = yasl_wait_event(&e, 200);
    assert(n == 1 || yasl_time_ns() - start >= 190000000ull);
    drain();
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, wrong_thread, s));
    pthread_join(thread, NULL);

    yasl_surface *second = yasl_surface_create(
        &(struct yasl_surface_options){.width = 32, .height = 32, .userdata = &backend});
    assert(second && yasl_surface_get_userdata(second) == &backend);
    assert(yasl_surface_destroy(second) == 0);

    /* Text input */
    int ime = yasl_surface_set_text_input(s, &(struct yasl_text_input){
        .text = "a\xc3\xa9z", .length = 4, .selection_begin = 1, .selection_end = 3,
        .revision = 7, .caret_x = 1, .caret_y = 2, .caret_width = 1, .caret_height = 10});
    assert(ime == 0 || ime == -ENOTSUP);
    assert(yasl_surface_set_text_input(s, &(struct yasl_text_input){
               .text = "a\xc3\xa9z", .length = 4, .selection_begin = 2, .selection_end = 3}) == -EILSEQ);
    assert(yasl_surface_set_text_input(s, &(struct yasl_text_input){
               .text = "\xc0\xaf", .length = 2}) == -EILSEQ);
    assert(yasl_surface_set_text_input(s, &(struct yasl_text_input){
               .text = "ab", .length = 2, .selection_end = 3}) == -EINVAL);
    assert(yasl_surface_set_text_input(s, &(struct yasl_text_input){.caret_x = 1e300}) == -EOVERFLOW);
    assert(yasl_surface_set_text_input(s, NULL) == 0 || ime == -ENOTSUP);

    /* Title bar areas. The window has no overlay, so it reports no title bar. */
    struct yasl_surface_info plain = yasl_surface_get_info(s);
    assert(!plain.titlebar_height && !plain.controls_width && !plain.controls_height);
    assert(yasl_surface_set_titlebar_areas(s, NULL, 1) == -EINVAL);
    assert(yasl_surface_set_titlebar_areas(s, &(struct yasl_rect){.width = -1}, 1) == -EINVAL);
    assert(yasl_surface_set_titlebar_areas(s, &(struct yasl_rect){.x = NAN}, 1) == -EINVAL);
    int areas = yasl_surface_set_titlebar_areas(s, &(struct yasl_rect){.width = 50, .height = 20}, 1);
    assert(areas == ((features & YASL_FEATURE_TITLEBAR_OVERLAY) ? 0 : -ENOTSUP));
    assert(yasl_surface_set_titlebar_areas(s, NULL, 0) == areas);
    assert(yasl_surface_set_titlebar_style(s, (enum yasl_titlebar_style)3) == -EINVAL);
    int style = yasl_surface_set_titlebar_style(s, YASL_TITLEBAR_TRANSPARENT);
    assert(style == ((features & YASL_FEATURE_TITLEBAR_OVERLAY) ? -EINVAL : -ENOTSUP));

    /* Arguments are checked before the backend sees them. */
    assert(yasl_surface_request(s, (enum yasl_request)9) == -EINVAL);
    assert(yasl_surface_request_size(s, 0, 10) == -EINVAL);
    assert(yasl_surface_set_cursor(s, (enum yasl_cursor)99) == -EINVAL);
    int locked = yasl_surface_set_cursor(s, YASL_CURSOR_LOCKED);
    assert(locked == ((features & YASL_FEATURE_LOCKED_CURSOR) ? 0 : -ENOTSUP));
    assert(yasl_surface_set_cursor(s, YASL_CURSOR_ARROW) == 0);
    assert(yasl_drag_start(s, &(struct yasl_drag_image){.pixel_width = 4, .pixel_height = 4}) == -EINVAL);
    uint32_t icon[4] = {0};
    assert(yasl_drag_start(s, &(struct yasl_drag_image){
               .pixels = icon, .pixel_width = 2, .pixel_height = 2, .hotspot_x = 2}) == -EINVAL);
    assert(!yasl_popup_create(s, &(struct yasl_popup_options){.width = 10, .height = 10,
                                                              .anchor = YASL_EDGE_LEFT | YASL_EDGE_RIGHT}) &&
           errno == EINVAL);
    assert(yasl_clipboard_set((enum yasl_selection)5, "x") == -EINVAL);
    assert(yasl_clipboard_set(YASL_CLIPBOARD, NULL) == -EINVAL);
    assert(yasl_clipboard_set(YASL_CLIPBOARD, "\xff") == -EILSEQ);
    /* Offering a selection needs input on one of our windows; on a live desktop the new
     * window may not have keyboard focus yet. */
    int primary = yasl_clipboard_set(YASL_PRIMARY, "x");
    assert((features & YASL_FEATURE_PRIMARY_SELECTION) ? primary == 0 || primary == -ESTALE
                                                         : primary == -ENOTSUP);
    drain();

    /* Event conversion: positions are logical, text is owned until the next wait. Pushed
     * events are returned before the server is read, so draining first keeps a live
     * desktop's input out of their way. */
    drain();
    uint32_t real_scale = s->scale_120;
    s->scale_120 = 240;
    push(s, (struct yasl_private_event){
                .type = YASL_PRIVATE_EVENT_PEN,
                .pen = {.device_id = 10, .x = 25, .y = 18.5, .pressure = 0.3,
                        .axes_valid = YASL_PRIVATE_PEN_PRESSURE, .action = YASL_PRIVATE_PEN_DOWN,
                        .in_contact = true}});
    assert(yasl_wait_event(&e, 0) == 1 && e.type == YASL_EVENT_PEN && e.action == YASL_PEN_DOWN);
    assert(e.x == 12.5 && e.y == 9.25 && e.pen.device_id == 10 && e.pen.pressure == 0.3 &&
           (e.pen.axes & YASL_PEN_PRESSURE) && e.pen.in_contact);
    push(s, (struct yasl_private_event){
                .type = YASL_PRIVATE_EVENT_POINTER_DOWN,
                .pointer = {.pos = {20, 10}, .button = YASL_PRIVATE_BUTTON_SECONDARY,
                            .buttons = 4, .mods = YASL_PRIVATE_MOD_CTRL}});
    assert(yasl_wait_event(&e, 0) == 1 && e.type == YASL_EVENT_POINTER &&
           e.action == YASL_POINTER_DOWN && e.x == 10 && e.y == 5 && e.mods == YASL_MOD_CTRL &&
           e.pointer.button == YASL_BUTTON_SECONDARY && e.pointer.buttons == 4);
    s->scale_120 = real_scale;
    push(s, (struct yasl_private_event){.type = YASL_PRIVATE_EVENT_TEXT,
                                        .text = {.data = "owned", .len = 5}});
    assert(yasl_wait_event(&e, 0) == 1 && e.type == YASL_EVENT_TEXT);
    assert(e.length == 5 && !strcmp(e.text, "owned"));
    push(s, (struct yasl_private_event){
                .type = YASL_PRIVATE_EVENT_PASTE,
                .paste = {.data = "", .request_id = 1, .status = YASL_PRIVATE_TRANSFER_UNAVAILABLE}});
    assert(yasl_wait_event(&e, 0) == 1 && e.type == YASL_EVENT_CLIPBOARD &&
           e.action == YASL_TRANSFER_UNAVAILABLE && e.length == 0);
    yasl_private_surface_complete_paste_files(s, 2, "/a b\n/c", 7);
    yasl_private_surface_complete_paste(s, 3, YASL_PRIVATE_TRANSFER_OK, "/a b", 4);
    assert(yasl_wait_event(&e, 0) == 1 && e.type == YASL_EVENT_CLIPBOARD &&
           e.action == YASL_TRANSFER_OK && e.clipboard.content == YASL_CLIPBOARD_FILE_PATHS &&
           e.length == 7 && !strcmp(e.text, "/a b\n/c"));
    assert(yasl_wait_event(&e, 0) == 1 && e.type == YASL_EVENT_CLIPBOARD &&
           e.clipboard.content == YASL_CLIPBOARD_TEXT && !strcmp(e.text, "/a b"));
    /* Losing focus releases held input; activation itself comes from the window state. */
    push(s, (struct yasl_private_event){.type = YASL_PRIVATE_EVENT_FOCUS, .focus = {.focused = false}});
    assert(yasl_wait_event(&e, 0) == 1 && e.type == YASL_EVENT_INPUT_RESET);
    push(s, (struct yasl_private_event){.type = YASL_PRIVATE_EVENT_FOCUS, .focus = {.focused = true}});
    /* Gaining focus reports nothing; an empty queue makes this wait read the server too. */
    while (yasl_wait_event(&e, 0) > 0)
        assert(e.type != YASL_EVENT_INPUT_RESET);
    push(s, (struct yasl_private_event){.type = YASL_PRIVATE_EVENT_DROP_HOVER,
                                        .drop = {.action = YASL_PRIVATE_DROP_LEAVE}});
    assert(yasl_wait_event(&e, 0) == 1 && e.type == YASL_EVENT_DROP && e.action == YASL_DROP_LEAVE);

    /* Resizing updates the acquired CPU framebuffer dimensions. */
    static const int sizes[][2] = {{112, 96}, {104, 88}, {240, 200}, {112, 96}};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        assert(yasl_surface_request_size(s, sizes[i][0], sizes[i][1]) == 0);
        uint64_t resize_deadline = yasl_time_ns() + 3000000000ull;
        do {
            assert(yasl_wait_event(&e, 20) >= 0);
            info = yasl_surface_get_info(s);
        } while ((info.width != sizes[i][0] || info.height != sizes[i][1]) &&
                 yasl_time_ns() < resize_deadline);
        assert(info.width == sizes[i][0] && info.height == sizes[i][1]);
        acquire_cpu(s, &cf);
        assert(cf.pixel_width == info.pixel_width && cf.pixel_height == info.pixel_height &&
               cf.pixel_width > fw && cf.pixel_height > fh);
        fill_cpu(&cf, 0xff224466u);
        assert(yasl_cpu_commit(s, NULL, 0, 0) == 0);
        size_t sz_px = (size_t)cf.pixel_width * (size_t)cf.pixel_height;
        rb = malloc(sz_px * sizeof(*rb));
        rb_size = (struct yasl_private_vector2i){0};
        assert(rb && yasl_private_surface_read_pixels(s, rb, sz_px, &rb_size));
        assert(rb_size.x == cf.pixel_width && rb_size.y == cf.pixel_height && rb[0] == 0xff224466u);
        free(rb);
    }

    int pos_x = 0, pos_y = 0;
    int pos = yasl_surface_get_position(s, &pos_x, &pos_y);
    assert(pos == 0 || pos == -ENOTSUP);
    double scr_x = 0, scr_y = 0;
    assert(yasl_surface_client_to_screen(s, 10.0, 20.0, &scr_x, &scr_y) == pos);
    if (pos == 0)
        assert(scr_x == (double)pos_x + 10.0 && scr_y == (double)pos_y + 20.0);
    assert(yasl_surface_get_position(s, NULL, &pos_y) == -EINVAL);
    assert(yasl_surface_client_to_screen(s, 0, 0, NULL, &scr_y) == -EINVAL);

    /* A frame request outside a modal loop delivers a REFRESH event. */
    drain();
    assert(yasl_surface_request_frame(s) == 0);
    uint64_t deadline = yasl_time_ns() + 2000000000ull;
    do {
        assert(yasl_wait_event(&e, 20) >= 0);
    } while (e.type != YASL_EVENT_REFRESH && yasl_time_ns() < deadline);
    assert(e.type == YASL_EVENT_REFRESH && e.surface == s && refreshes == 0);
#if YASL_HAS_COCOA
    /* Live resize draws synchronously, before the event loop runs again. */
    yasl_test_live_resize(s, 120, 100);
    assert(refreshes > 0);
    info = yasl_surface_get_info(s);
    assert(info.width == 120 && info.height == 100);
    int callbacks = refreshes;
    deadline = yasl_time_ns() + 2000000000ull;
    bool resized = false;
    do {
        assert(yasl_wait_event(&e, 20) >= 0);
        resized = e.type == YASL_EVENT_WINDOW && e.surface == s &&
                  e.window.width == 120 && e.window.height == 100;
    } while (!resized && yasl_time_ns() < deadline);
    assert(resized && refreshes == callbacks);
#endif

    /* WINDOW events report the current geometry: resizes queued while the
     * application was away fold into one, and a size it already has reports
     * nothing. */
    drain();
    struct yasl_private_geometry real = {s->size, s->scale_120};
    struct yasl_private_geometry wider = {{real.size.x + 8, real.size.y}, real.scale_120};
    struct yasl_private_geometry larger = {{real.size.x + 16, real.size.y + 8}, real.scale_120};
    yasl_private_surface_notify_configure(s, wider);
    yasl_private_surface_notify_configure(s, larger);
    assert(windows_of(larger.size.x, larger.size.y) == 1);
    yasl_private_surface_notify_configure(s, wider);
    yasl_private_surface_notify_configure(s, larger);
    assert(windows_of(0, 0) == 0);
    yasl_private_surface_notify_configure(s, real);
    assert(windows_of(real.size.x, real.size.y) == 1);

    /* Title and window requests: each either works or reports ENOTSUP. */
    assert(yasl_surface_set_title(s, "CPU contract renamed") == 0);
    assert(yasl_surface_set_background_color(s, 0xff1e1e2e) == 0);
    /* Every backend accepts the opacity declaration; only Wayland CPU surfaces apply it. */
    assert(yasl_surface_set_opaque(s, true) == 0);
    assert(yasl_surface_set_opaque(s, false) == 0);
    /* Weston configures a minimized fullscreen window at 0 x 0, then rejects
     * every frame, so the window leaves fullscreen before it minimizes. */
    int fullscreen = yasl_surface_request(s, YASL_REQUEST_FULLSCREEN);
    assert(fullscreen == 0 || fullscreen == -ENOTSUP);
    if (fullscreen == 0)
        wait_fullscreen(s, true);
    static const enum yasl_request requests[] = {YASL_REQUEST_RESTORE, YASL_REQUEST_MAXIMIZE,
                                                 YASL_REQUEST_MINIMIZE};
    for (size_t i = 0; i < sizeof requests / sizeof requests[0]; i++) {
        int r = yasl_surface_request(s, requests[i]);
        assert(r == 0 || r == -ENOTSUP);
        if (i == 0 && r == 0)
            wait_fullscreen(s, false);
    }
    drain();
    int restored = yasl_surface_request(s, YASL_REQUEST_RESTORE);
    assert(restored == 0 || restored == -ENOTSUP);
    drain();

    /* Desktop queries and the drag cancel, which is a no-op without a drag. */
    assert(yasl_get_appearance() <= 7);
    int double_click = yasl_get_double_click_ms();
    assert(double_click >= 1 && double_click <= 10000);
    assert(yasl_drag_cancel() == 0);

    /* No button is pressed, so starting a drag returns -ESTALE or -ENOTSUP. */
    int drag = yasl_drag_start(s, NULL);
    assert(drag == -ESTALE || drag == -ENOTSUP);
    drain();

    /* A popup needs an input grab to open; if it opens, its parent owns it. */
    struct yasl_private_display *display = s->display;
    struct yasl_popup_options popup_options = {
        .width = 40, .height = 30, .anchor_width = 1, .anchor_height = 1};
    errno = 0;
    yasl_surface *popup = yasl_popup_create(s, &popup_options);
    uintptr_t popup_id = (uintptr_t)popup;
    if (!popup) {
        assert(errno == ESTALE);
    } else {
        assert(listed(display, popup_id));
        assert(yasl_popup_reposition(popup, &popup_options) <= 0);
        struct yasl_cpu_frame pf = {0};
        int prc = yasl_cpu_acquire(popup, &pf);
        assert(prc == 0 || prc == -EAGAIN);
        if (prc == 0) {
            assert(pf.pixels && pf.pixel_width > 0 && pf.pixel_height > 0);
            yasl_cpu_discard(popup);
        }
    }

    /* Clipboard: offering text may be refused without input; if accepted, it comes back. */
    int offered = yasl_clipboard_set(YASL_CLIPBOARD, "yasl");
    assert(offered <= 0);
    if (offered == 0) {
        assert(yasl_clipboard_request(s, YASL_CLIPBOARD) == 0);
        bool got = false;
        uint64_t clipboard_deadline = yasl_time_ns() + 2000000000ull;
        while (!got && yasl_time_ns() < clipboard_deadline) {
            assert(yasl_wait_event(&e, 50) >= 0);
            if (e.type != YASL_EVENT_CLIPBOARD)
                continue;
            got = true;
            assert(e.surface == s && e.action <= YASL_TRANSFER_FAILED);
            if (e.action == YASL_TRANSFER_OK)
                assert(e.length == 4 && !strcmp(e.text, "yasl"));
        }
        assert(got);
    }

    /* Destroying the parent also destroys its popup. */
    assert(yasl_surface_destroy(s) == 0);
    if (popup)
        assert(!listed(display, popup_id));
    assert(yasl_init(&options) == -EALREADY);
    s = yasl_surface_create(&(struct yasl_surface_options){.title = "shared backend remains",
                                                           .width = 64, .height = 64});
    assert(s);
    yasl_shutdown();
    assert(yasl_init(&(struct yasl_options){.backend = backend}) == 0);
    s = yasl_surface_create(
        &(struct yasl_surface_options){.title = "reinitialized", .width = 64, .height = 64});
    assert(s);
    yasl_shutdown();
    test_callback_mode(backend);
    puts("public surface lifecycle, cpu frames, ownership, input, refresh, and callback mode passed");
    return 0;
}
