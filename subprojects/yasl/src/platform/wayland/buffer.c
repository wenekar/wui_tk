#include "internal.h"
#include <errno.h>
#include <sys/resource.h>

static long minor_faults(void)
{
    struct rusage u;
    return getrusage(RUSAGE_SELF, &u) == 0 ? u.ru_minflt : 0;
}

bool buffer_size(int width, int height, size_t *bytes)
{
    if (width <= 0 || height <= 0 || width > INT32_MAX / 4 ||
        (size_t)height > INT32_MAX / ((size_t)width * 4))
        return false;
    *bytes = (size_t)width * 4 * (size_t)height;
    return true;
}

void buffer_destroy(struct buffer *b)
{
    if (b->proxy) wl_buffer_destroy(b->proxy);
    if (b->pool) wl_shm_pool_destroy(b->pool);
    if (b->pixels) munmap(b->pixels, b->capacity);
    *b = (struct buffer){0};
}

int buffer_pick_free_index(const struct buffer *bufs, int cur)
{
    /* wayland.xml (wl_buffer.release): rotate across allocated free slots after cur so
     * the shown buffer stays intact while another allocated slot is free; fall back to
     * lazy allocation so a 2-buffer steady state avoids mapping slot 2. */
    int start = (cur >= 0 && cur < NBUF) ? cur : NBUF - 1;
    for (int step = 1; step <= NBUF; step++) {
        int i = (start + step) % NBUF;
        if (!bufs[i].busy && bufs[i].pixels) return i;
    }
    for (int i = 0; i < NBUF; i++)
        if (!bufs[i].busy) return i;
    return -1;
}

static void buffer_release(void *data, struct wl_buffer *buffer)
{
    (void)buffer;
    struct buffer *b = data;
    b->busy = false;
    if (b->owner && b->owner->want_draw) wayland_surface_schedule_redraw(&b->owner->base);
}

static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static int buffer_reserve(struct wayland_surface *w, struct buffer *b, size_t needed)
{
    if (needed <= b->capacity) return 0;
    if (b->busy || needed > INT32_MAX) return -1;
    size_t capacity = b->capacity == 0 ? needed : needed + needed / 4;
    if (capacity > INT32_MAX) capacity = INT32_MAX;
    int fd = memfd_create("yasl_private_surface_buffer", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) return -1;
    int rc;
    do { rc = ftruncate(fd, (off_t)capacity); } while (rc < 0 && errno == EINTR);
    if (rc != 0 || fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL) < 0) {
        close(fd); return -1;
    }
    uint32_t *pixels = mmap(NULL, capacity, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED) { close(fd); return -1; }
    struct wl_shm_pool *pool = wl_shm_create_pool(w->conn->shm, fd, (int32_t)capacity);
    close(fd);
    if (!pool) { munmap(pixels, capacity); return -1; }
    buffer_destroy(b);
    b->pool = pool; b->pixels = pixels; b->capacity = capacity;
    return 0;
}

static int buffer_prepare(struct wayland_surface *w, struct buffer *b, int width, int height)
{
    if (b->proxy && !b->busy && b->width == width && b->height == height) return 0;
    long faults_before = minor_faults();
    uint64_t t0 = yasl_private_loop_now_ns();
    size_t bytes;
    if (!buffer_size(width, height, &bytes) || buffer_reserve(w, b, bytes) < 0) return -1;
    b->owner = w;
    struct wl_buffer *proxy = wl_shm_pool_create_buffer(b->pool, 0,
            width, height, width * 4, WL_SHM_FORMAT_ARGB8888);
    if (!proxy) return -1;
    if (b->proxy) wl_buffer_destroy(b->proxy);
    b->proxy = proxy; b->width = width; b->height = height;
    b->busy = b->presented = false;
    wl_buffer_add_listener(proxy, &buffer_listener, b);
    yasl_private_clock_note_resize(&w->clock, yasl_private_loop_now_ns() - t0);
    long faults = minor_faults() - faults_before;
    if (faults > 0) w->clock.resize_minflt += faults;
    return 0;
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t ms)
{
    struct wayland_surface *w = data;
    bool gl = w->base.presenter == YASL_PRIVATE_PRESENTER_GL;
    if (gl) pthread_mutex_lock(&w->conn->native_mutex);
    wl_callback_destroy(cb);
    w->frame_cb = NULL;
    atomic_store(&w->frame_in_flight, false);
    if (!w->conn->pres_clock_known || !w->conn->presentation) {
        uint64_t now = yasl_private_loop_now_ns();
        yasl_private_clock_presented(&w->clock, yasl_private_clock_extend_ms(ms, now), w->sample_refresh);
        w->clock.source = YASL_PRIVATE_TIMING_FRAME_CALLBACK;
    }
    if (gl) pthread_mutex_unlock(&w->conn->native_mutex);
    yasl_private_surface_notify_frame_shown(&w->base);
    if (w->base.presenter != YASL_PRIVATE_PRESENTER_CPU) yasl_private_surface_notify_refresh(&w->base);
    else if (w->want_draw) wayland_surface_schedule_redraw(&w->base);
}

static const struct wl_callback_listener frame_listener = { .done = frame_done };

bool wayland_surface_arm_frame(struct wayland_surface *w)
{
    if (!w->configured || w->closed || w->frame_cb) return true;
    w->frame_cb = wl_surface_frame(w->surface);
    if (!w->frame_cb) return false;
    w->sample_refresh = w->clock.last_present_ns &&
        yasl_private_loop_now_ns() - w->clock.last_present_ns < (uint64_t)(w->clock.refresh_ns / 2);
    if (wl_callback_add_listener(w->frame_cb, &frame_listener, w) < 0) {
        wl_callback_destroy(w->frame_cb); w->frame_cb = NULL; return false;
    }
    atomic_store(&w->frame_in_flight, true);
    return true;
}

bool wayland_surface_frame_in_flight(const struct yasl_surface *s)
{
    const struct wayland_surface *w = (const struct wayland_surface *)s;
    /* Read atomically without locking native_mutex: driver_prepare calls this after
     * wl_display_prepare_read, so blocking on a render thread inside eglSwapBuffers
     * would invert lock order with libwayland's reader_cond. */
    return w && atomic_load(&w->frame_in_flight);
}

struct yasl_private_timing wayland_surface_timing(const struct yasl_surface *s)
{
    const struct wayland_surface *w = (const struct wayland_surface *)s;
    if (!w) return (struct yasl_private_timing){0};
    struct yasl_private_timing t = {
        .refresh_ns = w->clock.refresh_ns, .last_present_ns = w->clock.last_present_ns,
        .next_present_ns = yasl_private_clock_next_present_ns(&w->clock),
        .frames_skipped = w->frames_skipped, .source = w->clock.source,
    };
    yasl_private_clock_resize_stats(&w->clock, &t.resize);
    return t;
}

static void feedback_destroy(struct latency_feedback *fb)
{
    struct latency_feedback **link = &fb->window->latency_feedbacks;
    while (*link && *link != fb) link = &(*link)->next;
    if (*link) *link = fb->next;
    wp_presentation_feedback_destroy(fb->proxy);
    if (fb->in_pool) *fb = (struct latency_feedback){0};
    else free(fb);
}

void surface_feedback_destroy(struct wayland_surface *w)
{ while (w->latency_feedbacks) feedback_destroy(w->latency_feedbacks); }

void surface_feedback_rollback(struct wayland_surface *w, struct latency_feedback *previous)
{ while (w->latency_feedbacks && w->latency_feedbacks != previous) feedback_destroy(w->latency_feedbacks); }

static void sync_output(void *data, struct wp_presentation_feedback *fb, struct wl_output *output)
{ (void)data; (void)fb; (void)output; }

static void presented(void *data, struct wp_presentation_feedback *fb,
        uint32_t tv_sec_hi, uint32_t tv_sec_lo, uint32_t tv_nsec,
        uint32_t refresh, uint32_t seq_hi, uint32_t seq_lo, uint32_t flags)
{
    (void)fb; (void)seq_hi; (void)seq_lo; (void)flags;
    struct latency_feedback *feedback = data;
    struct wayland_surface *w = feedback->window;
    bool gl = w->base.presenter == YASL_PRIVATE_PRESENTER_GL;
    if (gl) pthread_mutex_lock(&w->conn->native_mutex);
    if (w->conn->pres_clock_known) {
        uint64_t ns = conn_pres_to_mono(w->conn,
                (((uint64_t)tv_sec_hi << 32) | tv_sec_lo) * 1000000000ull + tv_nsec);
        if (refresh) w->clock.refresh_ns = refresh;
        if (ns) { w->clock.last_present_ns = ns; w->clock.source = YASL_PRIVATE_TIMING_PRESENTATION; }
    }
    feedback_destroy(feedback);
    if (gl) pthread_mutex_unlock(&w->conn->native_mutex);
}

static void discarded(void *data, struct wp_presentation_feedback *fb)
{
    (void)fb;
    struct latency_feedback *feedback = data;
    struct wayland_surface *w = feedback->window;
    bool gl = w->base.presenter == YASL_PRIVATE_PRESENTER_GL;
    if (gl) pthread_mutex_lock(&w->conn->native_mutex);
    w->frames_skipped++;
    feedback_destroy(feedback);
    if (gl) pthread_mutex_unlock(&w->conn->native_mutex);
}

static const struct wp_presentation_feedback_listener feedback_listener = {
    .sync_output = sync_output, .presented = presented, .discarded = discarded,
};

void surface_request_presentation_feedback(struct wayland_surface *w)
{
    if (!w || !w->conn->presentation) return;
    struct wp_presentation_feedback *fb = wp_presentation_feedback(w->conn->presentation, w->surface);
    if (!fb) return;
    struct latency_feedback *feedback = NULL;
    for (int i = 0; i < 8; i++)
        if (!w->latency_pool[i].window) { feedback = &w->latency_pool[i]; feedback->in_pool = true; break; }
    if (!feedback && !(feedback = calloc(1, sizeof(*feedback)))) {
        wp_presentation_feedback_destroy(fb); return;
    }
    feedback->window = w; feedback->proxy = fb;
    feedback->next = w->latency_feedbacks; w->latency_feedbacks = feedback;
    wp_presentation_feedback_add_listener(fb, &feedback_listener, feedback);
}

static void commit_buffer(struct wayland_surface *w, int idx)
{
    wl_surface_attach(w->surface, w->buffers[idx].proxy, 0, 0);
    const struct yasl_private_damage_list *d = &w->damage;
    if (wl_proxy_get_version((struct wl_proxy *)w->surface) < WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION)
        wl_surface_damage(w->surface, 0, 0, INT32_MAX, INT32_MAX);
    else if (d->n < 0 || !w->buffers[idx].presented)
        wl_surface_damage_buffer(w->surface, 0, 0, w->width, w->height);
    else
        wl_damage_list(w->surface, d);

    if (!w->parent) {
        surface_request_presentation_feedback(w);
        if (!w->tearing && w->conn->fifo_mgr && !w->fifo)
            w->fifo = wp_fifo_manager_v1_get_fifo(w->conn->fifo_mgr, w->surface);
        if (!w->tearing && w->conn->commit_timing_mgr && !w->commit_timer)
            w->commit_timer = wp_commit_timing_manager_v1_get_timer(w->conn->commit_timing_mgr, w->surface);
        if (w->tearing && w->conn->tearing_mgr && !w->tearing_control) {
            w->tearing_control = wp_tearing_control_manager_v1_get_tearing_control(w->conn->tearing_mgr, w->surface);
            if (w->tearing_control)
                wp_tearing_control_v1_set_presentation_hint(w->tearing_control,
                        WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC);
        }
    }
    /* fifo-v1.xml (set_barrier/wait_barrier) and commit-timing-v1.xml (set_timestamp):
     * pace non-tearing commits to display refresh deadlines. */
    if (!w->tearing && w->fifo) { wp_fifo_v1_wait_barrier(w->fifo); wp_fifo_v1_set_barrier(w->fifo); }
    /* Frame-callback times have an undefined base and millisecond resolution (wayland.xml,
     * wl_surface.frame), so only a clock fed by presentation feedback yields targets in
     * the presentation clock. */
    if (!w->tearing && w->commit_timer && w->conn->presentation &&
        w->clock.source == YASL_PRIVATE_TIMING_PRESENTATION) {
        uint64_t now = yasl_private_loop_now_ns();
        uint64_t next = yasl_private_clock_next_present_ns(&w->clock);
        if (next > now && next - now < (uint64_t)(w->clock.refresh_ns * 1.5)) {
            uint64_t target = conn_mono_to_pres(w->conn, next);
            if (target) {
                uint64_t sec = target / 1000000000ull;
                wp_commit_timer_v1_set_timestamp(w->commit_timer,
                        (uint32_t)(sec >> 32), (uint32_t)sec, (uint32_t)(target % 1000000000ull));
            }
        }
    }
    if (w->has_pending_serial) {
        xdg_surface_ack_configure(w->xdg_surface, w->pending_serial);
        w->has_pending_serial = false;
    }
    wl_surface_commit(w->surface);
    w->buffers[idx].busy = w->buffers[idx].presented = true;
}

static bool submit_current_buffer(struct wayland_surface *w, const struct yasl_private_damage_list *damage)
{
    w->damage.n = damage->n;
    w->damage.bounds = damage->bounds;
    if (damage->n > 0)
        memcpy(w->damage.rects, damage->rects, (size_t)damage->n * sizeof(damage->rects[0]));
    if (!wayland_surface_arm_frame(w)) { surface_fail(w); return false; }
    commit_buffer(w, w->cur);
    w->shown = w->cur;
    w->has_shown = true;
    return true;
}

bool wayland_surface_cpu_acquire(struct yasl_surface *s, struct yasl_private_framebuffer *out)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || !out || w->destroyed || w->closed || w->base.presenter != YASL_PRIVATE_PRESENTER_CPU) {
        errno = EINVAL; return false;
    }
    if (w->conn && w->conn->lost) { errno = ENOTCONN; return false; }
    if (w->direct_acquired) { errno = EBUSY; return false; }
    if (!w->configured || !w->surface) { errno = EAGAIN; return false; }
    if (apply_pending_geometry(w) < 0) { surface_fail(w); errno = EIO; return false; }
    if (w->closed) { errno = EPIPE; return false; }
    int idx = buffer_pick_free_index(w->buffers, w->has_shown ? w->shown : -1);
    if (idx < 0) { w->frames_skipped++; errno = EAGAIN; return false; }
    struct buffer *b = &w->buffers[idx];
    uint32_t *prev_pixels = b->pixels;
    int prev_width = b->width, prev_height = b->height;
    /* Preserve w->has_shown unless the shown slot is reallocated, resized, or
     * cleared, so a failed preparation or discard leaves the last frame readable. */
    errno = 0;
    if (buffer_prepare(w, b, w->width, w->height) < 0) {
        if (w->has_shown && idx == w->shown &&
            (b->pixels != prev_pixels || b->width != prev_width || b->height != prev_height))
            w->has_shown = false;
        w->frames_skipped++;
        if (!errno) errno = ENOMEM;
        return false;
    }
    if (w->has_shown && idx == w->shown &&
        (w->parent || b->pixels != prev_pixels || b->width != prev_width || b->height != prev_height))
        w->has_shown = false;
    w->cur = idx; w->want_draw = false;
    if (w->parent) memset(b->pixels, 0, (size_t)w->width * (size_t)w->height * sizeof(uint32_t));
    w->damage = (struct yasl_private_damage_list){0};
    w->direct_acquired = true;
    *out = (struct yasl_private_framebuffer){
        .generation = yasl_private_frame_begin(&w->base), .pixels = b->pixels,
        .size = { .x = w->width, .y = w->height }, .stride_bytes = w->width * (int)sizeof(uint32_t),
    };
    return true;
}

bool wayland_surface_cpu_commit(struct yasl_surface *s, const struct yasl_private_framebuffer *fb,
        const struct yasl_private_damage_list *damage)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w) { errno = EINVAL; return false; }
    bool was_acquired = w->direct_acquired;
    w->direct_acquired = false;
    if (!was_acquired || w->destroyed || w->closed || w->base.presenter != YASL_PRIVATE_PRESENTER_CPU) {
        errno = EINVAL; return false;
    }
    if (w->conn && w->conn->lost) { errno = ENOTCONN; return false; }
    if (!fb || !damage || fb->pixels != w->buffers[w->cur].pixels ||
        fb->size.x != w->width || fb->size.y != w->height) {
        errno = EINVAL; return false;
    }
    if (!submit_current_buffer(w, damage)) { errno = EIO; return false; }
    wayland_conn_flush(w->conn);
    return true;
}

void wayland_surface_cpu_discard(struct yasl_surface *s)
{ if (s) ((struct wayland_surface *)s)->direct_acquired = false; }

bool wayland_surface_read_pixels(struct yasl_surface *s, uint32_t *out, size_t cap,
        struct yasl_private_vector2i *size)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || w->closed || w->direct_acquired || !w->has_shown) return false;
    const struct buffer *b = &w->buffers[w->shown];
    return b->pixels && yasl_private_copy_frame(b->pixels,
            (struct yasl_private_vector2i){ b->width, b->height }, out, cap, size);
}
