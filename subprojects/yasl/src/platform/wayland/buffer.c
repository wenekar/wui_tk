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
    uint32_t format = w->cpu_opaque ? WL_SHM_FORMAT_XRGB8888 : WL_SHM_FORMAT_ARGB8888;
    if (b->proxy && !b->busy && b->width == width && b->height == height && b->format == format)
        return 0;
    long faults_before = minor_faults();
    uint64_t t0 = yasl_private_loop_now_ns();
    size_t bytes;
    if (!buffer_size(width, height, &bytes) || buffer_reserve(w, b, bytes) < 0) return -1;
    b->owner = w;
    struct wl_buffer *proxy = wl_shm_pool_create_buffer(b->pool, 0,
            width, height, width * 4, format);
    if (!proxy) return -1;
    if (b->proxy) wl_buffer_destroy(b->proxy);
    b->proxy = proxy; b->width = width; b->height = height; b->format = format;
    b->busy = b->presented = false;
    b->stale.n = -1;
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
    /* A GL swap arms the next callback under gl_state_mutex and reads the clock to decide
     * whether that frame samples the refresh, so this section also contains the clock update. */
    if (gl) pthread_mutex_lock(&w->gl_state_mutex);
    wl_callback_destroy(cb);
    w->frame_cb = NULL;
    atomic_store(&w->frame_in_flight, false);
    if (!w->conn->pres_clock_known || !w->conn->presentation) {
        uint64_t now = yasl_private_loop_now_ns();
        if (gl) pthread_mutex_lock(&w->fb_mutex);
        yasl_private_clock_presented(&w->clock, yasl_private_clock_extend_ms(ms, now),
                                     w->sample_refresh);
        w->clock.source = YASL_PRIVATE_TIMING_FRAME_CALLBACK;
        if (gl) pthread_mutex_unlock(&w->fb_mutex);
    }
    if (gl) pthread_mutex_unlock(&w->gl_state_mutex);
    yasl_private_surface_notify_frame_shown(&w->base);
    if (gl) yasl_private_surface_notify_refresh(&w->base);
    else if (w->base.presenter == YASL_PRIVATE_PRESENTER_CPU && w->want_draw)
        wayland_surface_schedule_redraw(&w->base);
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
    /* A native present can fail without committing this callback. */
    if (w->base.presenter == YASL_PRIVATE_PRESENTER_CPU ||
        w->base.presenter == YASL_PRIVATE_PRESENTER_GL)
        atomic_store(&w->frame_in_flight, true);
    return true;
}

bool wayland_surface_frame_in_flight(const struct yasl_surface *s)
{
    const struct wayland_surface *w = (const struct wayland_surface *)s;
    /* Read atomically without a lock: driver_prepare calls wayland_surface_frame_in_flight
     * after wl_display_prepare_read, and a rendering thread inside eglSwapBuffers can wait in
     * libwayland's reader_cond for that read intent, so waiting for a lock in this function
     * could deadlock. */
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

/* A token that a feedback entry resolved, reported after fb_mutex is released. */
struct feedback_report {
    uint64_t token, presented_ns, refresh_ns;
    uint32_t flags;
    unsigned outcome;
};

static void feedback_notify(struct wayland_surface *w, const struct feedback_report *r)
{
    yasl_private_surface_notify_presented(&w->base, r->token, r->outcome, r->presented_ns,
                                          r->refresh_ns, r->flags);
}

/* Requires fb_mutex. The proxy becomes a zombie, so its later events are dropped. Feedback
 * handlers read window without fb_mutex while a rendering thread can evict the slot, so
 * window is never stored again and only the other fields are cleared. */
static void feedback_destroy_locked(struct latency_feedback *fb)
{
    struct latency_feedback **link = &fb->window->latency_feedbacks;
    while (*link && *link != fb) link = &(*link)->next;
    if (*link) *link = fb->next;
    wp_presentation_feedback_destroy(fb->proxy);
    fb->proxy = NULL;
    fb->next = NULL;
    fb->token = 0;
    fb->result = (struct feedback_result){0};
    fb->in_swap = false;
}

int surface_feedback_init(struct wayland_surface *w)
{
    int err = pthread_mutex_init(&w->fb_mutex, NULL);
    for (int i = 0; !err && i < FEEDBACK_POOL; i++) w->latency_pool[i].window = w;
    return err;
}

void surface_feedback_fini(struct wayland_surface *w) { pthread_mutex_destroy(&w->fb_mutex); }

/* Callers hold gl_swap_mutex for GL surfaces, so no swap has an entry in_swap. A token still
 * pending at release resolves UNTRACKED; after yasl_surface_destroy the event queue drops it. */
void surface_feedback_destroy(struct wayland_surface *w)
{
    uint64_t tokens[FEEDBACK_POOL];
    int n = 0;
    pthread_mutex_lock(&w->fb_mutex);
    while (w->latency_feedbacks) {
        if (w->latency_feedbacks->token && n < FEEDBACK_POOL) tokens[n++] = w->latency_feedbacks->token;
        feedback_destroy_locked(w->latency_feedbacks);
    }
    pthread_mutex_unlock(&w->fb_mutex);
    for (int i = 0; i < n; i++)
        feedback_notify(w, &(struct feedback_report){ .token = tokens[i],
                                                      .outcome = YASL_PRESENTED_UNTRACKED });
}

/* display_lose calls surface_feedback_lose after setting offline. The proxies stay until
 * connection_release, but no outcome can reach them any more, so every token resolves
 * UNTRACKED now, ahead of DISPLAY_LOST; an entry in a GL swap retains its token for the
 * settle. */
void surface_feedback_lose(struct wayland_surface *w)
{
    pthread_mutex_lock(&w->fb_mutex);
    for (struct latency_feedback *fb = w->latency_feedbacks; fb; fb = fb->next) {
        if (!fb->token) continue;
        if (fb->in_swap) {
            if (!fb->result.ready)
                fb->result = (struct feedback_result){ .outcome = YASL_PRESENTED_UNTRACKED, .ready = true };
            continue;
        }
        feedback_notify(w, &(struct feedback_report){ .token = fb->token,
                                                      .outcome = YASL_PRESENTED_UNTRACKED });
        fb->token = 0;
    }
    pthread_mutex_unlock(&w->fb_mutex);
}

/* Requires fb_mutex. An entry in a GL swap stores the outcome for the settle; any other
 * entry is done and returns its report. */
static struct feedback_report feedback_resolve_locked(struct latency_feedback *fb, unsigned outcome,
        uint64_t presented_ns, uint64_t refresh_ns, uint32_t flags)
{
    if (fb->in_swap) {
        if (!fb->result.ready)
            fb->result = (struct feedback_result){ presented_ns, refresh_ns, flags, (uint8_t)outcome, true };
        return (struct feedback_report){0};
    }
    struct feedback_report r = { fb->token, presented_ns, refresh_ns, flags, outcome };
    feedback_destroy_locked(fb);
    return r;
}

void surface_feedback_settle(struct wayland_surface *w, struct latency_feedback *fb, bool swapped)
{
    struct feedback_report r = {0};
    pthread_mutex_lock(&w->fb_mutex);
    fb->in_swap = false;
    /* A failed call yields no event. Mesa's swap fails only before its commit, so the
     * feedback of a failed swap has received no events. */
    if (!swapped) {
        feedback_destroy_locked(fb);
    } else if (fb->result.ready) {
        r = (struct feedback_report){ fb->token, fb->result.presented_ns, fb->result.refresh_ns,
                                      fb->result.flags, fb->result.outcome };
        feedback_destroy_locked(fb);
    }
    pthread_mutex_unlock(&w->fb_mutex);
    feedback_notify(w, &r);
}

static void sync_output(void *data, struct wp_presentation_feedback *fb, struct wl_output *output)
{ (void)data; (void)fb; (void)output; }

/* presentation-time.xml (wp_presentation_feedback.kind): bits above variable_rate are
 * undefined, and the compositor sets fixed_rate and variable_rate only from version 3. */
#define FEEDBACK_KINDS 0x3Fu

static void presented(void *data, struct wp_presentation_feedback *proxy,
        uint32_t tv_sec_hi, uint32_t tv_sec_lo, uint32_t tv_nsec,
        uint32_t refresh, uint32_t seq_hi, uint32_t seq_lo, uint32_t flags)
{
    (void)seq_hi; (void)seq_lo;
    struct latency_feedback *feedback = data;
    struct wayland_surface *w = feedback->window;
    pthread_mutex_lock(&w->fb_mutex);
    /* A GL swap can evict and reuse this slot while the handler waits for the lock. */
    if (feedback->proxy != proxy) { pthread_mutex_unlock(&w->fb_mutex); return; }
    uint64_t ns = 0;
    if (w->conn->pres_clock_known) {
        ns = conn_pres_to_mono(w->conn,
                (((uint64_t)tv_sec_hi << 32) | tv_sec_lo) * 1000000000ull + tv_nsec);
        if (refresh) w->clock.refresh_ns = refresh;
        if (ns) {
            w->clock.last_present_ns = ns;
            w->clock.source = YASL_PRIVATE_TIMING_PRESENTATION;
            w->variable_rate = flags & WP_PRESENTATION_FEEDBACK_KIND_VARIABLE_RATE;
        }
    }
    struct feedback_report r = feedback_resolve_locked(feedback,
            ns ? YASL_PRESENTED_SHOWN : YASL_PRESENTED_UNTRACKED, ns, ns ? refresh : 0,
            ns ? flags & FEEDBACK_KINDS : 0);
    pthread_mutex_unlock(&w->fb_mutex);
    feedback_notify(w, &r);
}

static void discarded(void *data, struct wp_presentation_feedback *proxy)
{
    struct latency_feedback *feedback = data;
    struct wayland_surface *w = feedback->window;
    pthread_mutex_lock(&w->fb_mutex);
    if (feedback->proxy != proxy) { pthread_mutex_unlock(&w->fb_mutex); return; }
    w->frames_skipped++;
    struct feedback_report r = feedback_resolve_locked(feedback, YASL_PRESENTED_DISCARDED, 0, 0, 0);
    pthread_mutex_unlock(&w->fb_mutex);
    feedback_notify(w, &r);
}

static const struct wp_presentation_feedback_listener feedback_listener = {
    .sync_output = sync_output, .presented = presented, .discarded = discarded,
};

struct latency_feedback *surface_request_presentation_feedback(struct wayland_surface *w,
                                                               uint64_t token, bool in_swap)
{
    struct wayland_display *c = w->conn;
    struct feedback_report evicted = { .outcome = YASL_PRESENTED_UNTRACKED };
    struct latency_feedback *feedback = NULL;
    pthread_mutex_lock(&w->fb_mutex);
    /* display_lose sets offline before it resolves the pending tokens under this lock, so an
     * entry made after that sweep would resolve only at the reconnect, after DISPLAY_LOST. */
    if (c->presentation && !atomic_load(&c->base.offline)) {
        for (int i = 0; i < FEEDBACK_POOL && !feedback; i++)
            if (!w->latency_pool[i].proxy) feedback = &w->latency_pool[i];
        if (!feedback) {
            /* The list runs newest first, so the tail is the oldest entry; a GL swap's own
             * entry is always the head. */
            feedback = w->latency_feedbacks;
            while (feedback->next) feedback = feedback->next;
            evicted.token = feedback->token;
            feedback_destroy_locked(feedback);
        }
        struct wp_presentation_feedback *proxy = wp_presentation_feedback(c->presentation, w->surface);
        if (proxy) {
            /* A free slot has a cleared result, and window was set at surface creation. */
            feedback->proxy = proxy;
            feedback->next = w->latency_feedbacks;
            feedback->token = token;
            feedback->in_swap = in_swap;
            w->latency_feedbacks = feedback;
            wp_presentation_feedback_add_listener(proxy, &feedback_listener, feedback);
        } else {
            feedback = NULL;
        }
    }
    pthread_mutex_unlock(&w->fb_mutex);
    feedback_notify(w, &evicted);
    return feedback;
}

/* Frame-callback times have an undefined base and millisecond resolution (wayland.xml,
 * wl_surface.frame), so only a clock fed by presentation feedback yields targets in the
 * presentation clock. Without a bound wp_presentation, YASL requests no new feedback, so the
 * clock goes stale once the outstanding feedback resolves, and commits stay untimed until
 * feedback from a new global arrives. GL callers hold native_mutex, which guards presentation
 * and the presentation clock, and fb_mutex, under which the owner thread writes the frame
 * clock and variable_rate of a GL surface. */
bool surface_time_commit(struct wayland_surface *w)
{
    /* presentation-time.xml (variable_rate): the compositor already shows the update no
     * sooner than refresh after the previous presentation and otherwise as soon as it is
     * ready, so a timestamp could only delay it. */
    if (!w->commit_timer || !w->conn->presentation ||
        w->clock.source != YASL_PRIVATE_TIMING_PRESENTATION || w->variable_rate)
        return false;
    /* commit-timing-v1.xml (set_timestamp): the update shows at the first refresh at or after
     * the timestamp, so YASL targets the next refresh after the last presentation, and only
     * when it lies within 1.5 intervals. A timestamp at exactly that refresh sits on the
     * compositor's boundary, and the round trip through CLOCK_MONOTONIC moves it by
     * microseconds. Weston compares the timestamp with a refresh boundary to the nanosecond,
     * both against a scheduled repaint (commit-timing.c) and when it rounds the timestamp up
     * to the refresh that contains it on an idle output (weston_output_repaint_from_present),
     * so a timestamp 1 ns past the boundary selects the following refresh; KWin's render loop
     * selects the first refresh strictly after the timestamp. So the timestamp aims a quarter
     * interval early. The previous refresh is already past, so the early timestamp still
     * selects the next one. */
    uint64_t now = yasl_private_loop_now_ns();
    uint64_t next = yasl_private_clock_next_present_ns(&w->clock);
    if (next <= now || next - now >= (uint64_t)(w->clock.refresh_ns * 1.5)) return false;
    uint64_t target = conn_mono_to_pres(w->conn, next - (uint64_t)(w->clock.refresh_ns / 4));
    if (!target) return false;
    uint64_t sec = target / 1000000000ull;
    wp_commit_timer_v1_set_timestamp(w->commit_timer,
            (uint32_t)(sec >> 32), (uint32_t)sec, (uint32_t)(target % 1000000000ull));
    return true;
}

static void commit_buffer(struct wayland_surface *w, int idx,
                          const struct yasl_private_damage_list *d)
{
    wl_surface_attach(w->surface, w->buffers[idx].proxy, 0, 0);
    if (wl_proxy_get_version((struct wl_proxy *)w->surface) < WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION)
        wl_surface_damage(w->surface, 0, 0, INT32_MAX, INT32_MAX);
    else if (d->n < 0 || !w->buffers[idx].presented)
        wl_surface_damage_buffer(w->surface, 0, 0, w->width, w->height);
    else
        wl_damage_list(w->surface, d);

    /* Toplevels request feedback for pacing; a popup requests it only for a token. Nothing
     * after this point fails the commit, so a claimed token is never retracted. */
    if ((!w->parent || w->base.cpu_token) &&
        surface_request_presentation_feedback(w, w->base.cpu_token, false))
        w->base.cpu_token = 0;
    if (!w->parent) surface_attach_pacing(w);
    /* fifo-v1.xml (set_barrier/wait_barrier) and commit-timing-v1.xml (set_timestamp):
     * pace non-tearing commits to display refresh deadlines. */
    if (!w->tearing && w->fifo) { wp_fifo_v1_wait_barrier(w->fifo); wp_fifo_v1_set_barrier(w->fifo); }
    if (!w->tearing) surface_time_commit(w);
    if (w->has_pending_serial) {
        xdg_surface_ack_configure(w->xdg_surface, w->pending_serial);
        w->has_pending_serial = false;
    }
    wl_surface_commit(w->surface);
    w->buffers[idx].busy = w->buffers[idx].presented = true;
}

/* The longest run of acquires that skip a large copy. */
#define SYNC_BACKOFF_MAX 16

/* Returns true if damage covers at least half of the surface. */
static bool damage_is_large(const struct wayland_surface *w, const struct yasl_private_damage_list *damage)
{
    int64_t area = 0;
    for (int i = 0; i < damage->n; i++)
        area += (int64_t)damage->rects[i].width * damage->rects[i].height;
    return damage->n < 0 || area >= (int64_t)w->width * w->height / 2;
}

static void copy_rect(struct buffer *dst, const struct buffer *src, struct yasl_private_rect2i r)
{
    size_t stride = (size_t)dst->width, at = (size_t)r.y * stride + (size_t)r.x;
    if (r.width == dst->width) {
        memcpy(dst->pixels + at, src->pixels + at, (size_t)r.height * stride * sizeof(uint32_t));
        return;
    }
    for (int y = 0; y < r.height; y++, at += stride)
        memcpy(dst->pixels + at, src->pixels + at, (size_t)r.width * sizeof(uint32_t));
}

static bool can_restore(struct wayland_surface *w, const struct buffer *b)
{
    const struct buffer *shown = &w->buffers[w->shown];
    if (!w->has_shown || w->parent || shown->stale.n != 0 || !shown->pixels ||
        shown->width != b->width || shown->height != b->height || shown->format != b->format)
        return false;
    if (!w->base.defer_cpu_restore && damage_is_large(w, &b->stale)) {
        /* A caller that redraws most of the surface at each frame gains nothing from this copy. */
        if (w->sync_skip > 0) { w->sync_skip--; return false; }
        w->synced_large = true;
    }
    return true;
}

static void restore_pixels(struct wayland_surface *w, const struct yasl_damage *overwrite, int count)
{
    struct buffer *b = &w->buffers[w->cur];
    const struct buffer *shown = &w->buffers[w->shown];
    int n = b->stale.n < 0 ? 1 : b->stale.n;
    for (int i = 0; i < n; i++) {
        struct yasl_private_rect2i r = b->stale.n < 0
            ? (struct yasl_private_rect2i){ 0, 0, b->width, b->height } : b->stale.rects[i];
        /* A bounding box around multiple writes could hide a gap between them. */
        bool covered = false;
        for (int j = 0; j < count; j++) {
            const struct yasl_damage *p = &overwrite[j];
            if (p->x <= r.x && p->y <= r.y &&
                (int64_t)p->x + p->width >= r.x + r.width &&
                (int64_t)p->y + p->height >= r.y + r.height) {
                covered = true;
                break;
            }
        }
        if (!covered) copy_rect(b, shown, r);
    }
}

static void restore_frame(yasl_surface *s, const struct yasl_damage *overwrite, int count)
{
    if (!s || s->cpu_frame.restore != restore_frame) return;
    struct wayland_surface *w = (struct wayland_surface *)s;
    restore_pixels(w, overwrite, overwrite ? count : 0);
    w->buffers[w->cur].stale.n = -1;
    s->cpu_frame.restore = NULL;
}

/* Records damage of the frame in buffer cur for the buffers that lack it, and skips more large
 * copies while the caller still redraws most of the surface after such a copy. */
static void buffers_note_commit(struct wayland_surface *w, const struct yasl_private_damage_list *damage)
{
    for (int i = 0; i < NBUF; i++) {
        struct buffer *b = &w->buffers[i];
        if (i == w->cur) {
            b->stale.n = 0;
            b->stale.merged = false;
        } else if (damage->n != 0)
            yasl_private_damage_union(&b->stale, damage->n < 0 ? NULL : damage->rects, damage->n);
    }
    if (!damage_is_large(w, damage)) {
        w->sync_skip = w->sync_backoff = 0;
    } else if (w->synced_large) {
        w->sync_backoff = w->sync_backoff ? (uint8_t)(w->sync_backoff * 2) : 1;
        if (w->sync_backoff > SYNC_BACKOFF_MAX) w->sync_backoff = SYNC_BACKOFF_MAX;
        w->sync_skip = w->sync_backoff;
    }
}

static bool submit_current_buffer(struct wayland_surface *w, const struct yasl_private_damage_list *damage)
{
    if (!wayland_surface_arm_frame(w)) { surface_fail(w); return false; }
    commit_buffer(w, w->cur, damage);
    buffers_note_commit(w, damage);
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
    w->synced_large = false;
    bool preserved = can_restore(w, b);
    bool defer = preserved && b->stale.n != 0 && s->defer_cpu_restore;
    if (!defer) {
        if (preserved) restore_pixels(w, NULL, 0);
        /* The caller can write any pixel after restoration, even on a discarded frame. */
        b->stale.n = -1;
    }
    w->direct_acquired = true;
    *out = (struct yasl_private_framebuffer){
        .generation = yasl_private_frame_begin(&w->base), .pixels = b->pixels,
        .size = { .x = w->width, .y = w->height }, .stride_bytes = w->width * (int)sizeof(uint32_t),
        .preserved = preserved,
        .restore = defer ? restore_frame : NULL,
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
