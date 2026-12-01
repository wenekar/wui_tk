/* Regression test for Wayland SHM buffering, scaling, and size limits. */
#include "platform/wayland/internal.h"
#include "wire.h"
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MOCK_MAX_SURFACES 16

struct mock_xdg_surface {
    uint32_t surface_id;
    uint32_t xdg_surface_id;
    uint32_t role_id;
    bool is_popup;
    bool configured;
};

struct mock_compositor {
    int sock;
    int stop_pipe[2];
    pthread_t thread;
    pthread_mutex_t mu;
    bool running;

    uint32_t registry_id;
    uint32_t compositor_id;
    uint32_t shm_id;
    uint32_t wm_base_id;
    uint32_t viewporter_id;
    uint32_t scale_mgr_id;
    uint32_t seat_id;
    uint32_t serial;

    struct mock_xdg_surface xdg[MOCK_MAX_SURFACES];
    size_t n_xdg;

    uint8_t *log;
    size_t log_len;
    size_t log_cap;
};

static void mock_log_append(struct mock_compositor *m, const uint8_t *data, size_t len)
{
    pthread_mutex_lock(&m->mu);
    if (m->log_len + len > m->log_cap) {
        size_t cap = m->log_cap ? m->log_cap * 2 : 16384;
        while (cap < m->log_len + len)
            cap *= 2;
        uint8_t *nb = realloc(m->log, cap);
        assert(nb);
        m->log = nb;
        m->log_cap = cap;
    }
    memcpy(m->log + m->log_len, data, len);
    m->log_len += len;
    pthread_mutex_unlock(&m->mu);
}

static struct mock_xdg_surface *mock_find_by_surface(struct mock_compositor *m, uint32_t surface_id)
{
    for (size_t i = 0; i < m->n_xdg; i++) {
        if (m->xdg[i].surface_id == surface_id)
            return &m->xdg[i];
    }
    return NULL;
}

static struct mock_xdg_surface *mock_find_by_xdg(struct mock_compositor *m, uint32_t xdg_id)
{
    for (size_t i = 0; i < m->n_xdg; i++) {
        if (m->xdg[i].xdg_surface_id == xdg_id)
            return &m->xdg[i];
    }
    return NULL;
}

static void mock_send_global(int sock, uint32_t registry_id, uint32_t name,
                             const char *iface, uint32_t version)
{
    uint8_t args[128];
    size_t off = 0;
    wire_put_u32(args + off, name);
    off += 4;
    off += wire_put_string(args + off, iface);
    wire_put_u32(args + off, version);
    off += 4;
    wire_event(sock, registry_id, 0 /* WL_REGISTRY_GLOBAL */, args, off, -1);
}

static void mock_send_configure(struct mock_compositor *m, struct mock_xdg_surface *xs)
{
    if (xs->is_popup) {
        uint8_t args[16];
        wire_put_u32(args + 0, 0);
        wire_put_u32(args + 4, 0);
        wire_put_u32(args + 8, 100);
        wire_put_u32(args + 12, 100);
        wire_event(m->sock, xs->role_id, 0 /* xdg_popup.configure */, args, sizeof(args), -1);
    } else {
        uint8_t args[12];
        wire_put_u32(args + 0, 0);
        wire_put_u32(args + 4, 0);
        wire_put_u32(args + 8, 0); /* empty wl_array states */
        wire_event(m->sock, xs->role_id, 0 /* xdg_toplevel.configure */, args, sizeof(args), -1);
    }
    uint8_t sargs[4];
    wire_put_u32(sargs, ++m->serial);
    wire_event(m->sock, xs->xdg_surface_id, 0 /* xdg_surface.configure */, sargs, sizeof(sargs), -1);
    xs->configured = true;
}

static void mock_handle_message(struct mock_compositor *m, const struct wire_message *msg)
{
    if (msg->object == 1 && msg->opcode == WL_DISPLAY_SYNC) {
        uint32_t cb_id = wire_u32(msg->args);
        uint8_t done_args[4];
        wire_put_u32(done_args, 0);
        wire_event(m->sock, cb_id, 0 /* wl_callback.done */, done_args, sizeof(done_args), -1);
        uint8_t del_args[4];
        wire_put_u32(del_args, cb_id);
        wire_event(m->sock, 1, 1 /* wl_display.delete_id */, del_args, sizeof(del_args), -1);
        return;
    }
    if (msg->object == 1 && msg->opcode == WL_DISPLAY_GET_REGISTRY) {
        m->registry_id = wire_u32(msg->args);
        mock_send_global(m->sock, m->registry_id, 1, wl_compositor_interface.name, 6);
        mock_send_global(m->sock, m->registry_id, 2, wl_shm_interface.name, 1);
        mock_send_global(m->sock, m->registry_id, 3, xdg_wm_base_interface.name, 3);
        mock_send_global(m->sock, m->registry_id, 4, wp_viewporter_interface.name, 1);
        mock_send_global(m->sock, m->registry_id, 5, wp_fractional_scale_manager_v1_interface.name, 1);
        mock_send_global(m->sock, m->registry_id, 6, wl_seat_interface.name, 5);
        return;
    }
    if (msg->object == m->registry_id && msg->opcode == WL_REGISTRY_BIND) {
        uint32_t name = wire_u32(msg->args);
        size_t off = 4;
        (void)wire_get_string(msg->args, &off);
        (void)wire_u32(msg->args + off);
        uint32_t new_id = wire_u32(msg->args + off + 4);
        switch (name) {
        case 1: m->compositor_id = new_id; break;
        case 2: m->shm_id = new_id; break;
        case 3: m->wm_base_id = new_id; break;
        case 4: m->viewporter_id = new_id; break;
        case 5: m->scale_mgr_id = new_id; break;
        case 6: m->seat_id = new_id; break;
        default: break;
        }
        return;
    }
    if (m->wm_base_id && msg->object == m->wm_base_id && msg->opcode == XDG_WM_BASE_GET_XDG_SURFACE) {
        if (m->n_xdg < MOCK_MAX_SURFACES) {
            uint32_t xdg_id = wire_u32(msg->args);
            uint32_t surf_id = wire_u32(msg->args + 4);
            m->xdg[m->n_xdg++] = (struct mock_xdg_surface){
                .surface_id = surf_id,
                .xdg_surface_id = xdg_id,
            };
        }
        return;
    }
    struct mock_xdg_surface *xs = mock_find_by_xdg(m, msg->object);
    if (xs && (msg->opcode == XDG_SURFACE_GET_TOPLEVEL || msg->opcode == XDG_SURFACE_GET_POPUP)) {
        xs->role_id = wire_u32(msg->args);
        xs->is_popup = (msg->opcode == XDG_SURFACE_GET_POPUP);
        return;
    }
    /* wl_surface.commit is opcode 6 on wl_surface. */
    struct mock_xdg_surface *cs = mock_find_by_surface(m, msg->object);
    if (cs && msg->opcode == 6 && cs->role_id && !cs->configured) {
        mock_send_configure(m, cs);
        return;
    }
}

static void *mock_thread(void *arg)
{
    struct mock_compositor *m = arg;
    uint8_t buf[8192];
    size_t have = 0;

    for (;;) {
        struct pollfd fds[2] = {
            {.fd = m->sock, .events = POLLIN},
            {.fd = m->stop_pipe[0], .events = POLLIN},
        };
        int pr = poll(fds, 2, -1);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (fds[1].revents & POLLIN)
            break;
        if (!(fds[0].revents & (POLLIN | POLLHUP | POLLERR)))
            continue;

        for (;;) {
            char control[CMSG_SPACE(sizeof(int) * 16)];
            struct iovec iov = {.iov_base = buf + have, .iov_len = sizeof(buf) - have};
            struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1,
                                 .msg_control = control, .msg_controllen = sizeof(control)};
            ssize_t n = recvmsg(m->sock, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    break;
                return NULL;
            }
            for (struct cmsghdr *cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
                if (cm->cmsg_level != SOL_SOCKET || cm->cmsg_type != SCM_RIGHTS)
                    continue;
                size_t count = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                for (size_t i = 0; i < count; i++) {
                    int fd = -1;
                    memcpy(&fd, (char *)CMSG_DATA(cm) + i * sizeof(int), sizeof(int));
                    if (fd >= 0)
                        close(fd);
                }
            }
            if (n == 0)
                return NULL;
            have += (size_t)n;
            size_t pos = 0;
            while (have - pos >= 8) {
                uint32_t hdr[2];
                memcpy(hdr, buf + pos, sizeof(hdr));
                size_t size = hdr[1] >> 16;
                if (size < 8 || pos + size > have)
                    break;
                mock_log_append(m, buf + pos, size);
                struct wire_message wm = {
                    .object = hdr[0],
                    .opcode = (uint16_t)(hdr[1] & 0xffff),
                    .args = buf + pos + 8,
                    .args_len = size - 8,
                };
                mock_handle_message(m, &wm);
                pos += size;
            }
            if (pos > 0) {
                memmove(buf, buf + pos, have - pos);
                have -= pos;
            }
        }
    }
    return NULL;
}

static struct wayland_display *mock_display_open(struct mock_compositor *m)
{
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    memset(m, 0, sizeof(*m));
    m->sock = sockets[1];
    assert(pipe(m->stop_pipe) == 0);
    assert(pthread_mutex_init(&m->mu, NULL) == 0);
    m->running = true;
    assert(pthread_create(&m->thread, NULL, mock_thread, m) == 0);

    struct wayland_display *c = calloc(1, sizeof(*c));
    assert(c);
    assert(pthread_mutex_init(&c->native_mutex, NULL) == 0);
    c->base.ops = &yasl_private_wayland_backend;
    c->base.reconnects = true;
    c->loop = yasl_loop_create();
    assert(c->loop);
    c->owns_loop = true;
    c->base.loop = c->loop;
    c->wl = wl_display_connect_to_fd(sockets[0]);
    assert(c->wl);
    c->base.native_handle = c->wl;
    c->registry = wl_display_get_registry(c->wl);
    assert(c->registry);
    wl_registry_add_listener(c->registry, &registry_listener, c);
    assert(wl_display_roundtrip(c->wl) >= 0);
    assert(c->compositor && c->shm && c->wm_base && c->viewporter && c->scale_mgr && c->seats);
    return c;
}

static void mock_display_close(struct mock_compositor *m, struct wayland_display *c)
{
    wayland_display_close(c);
    if (m->running) {
        char b = 1;
        ssize_t wr = write(m->stop_pipe[1], &b, 1);
        (void)wr;
        pthread_join(m->thread, NULL);
        m->running = false;
    }
    close(m->stop_pipe[0]);
    close(m->stop_pipe[1]);
    close(m->sock);
    pthread_mutex_destroy(&m->mu);
    free(m->log);
}

static size_t mock_log_mark(struct mock_compositor *m)
{
    pthread_mutex_lock(&m->mu);
    size_t pos = m->log_len;
    pthread_mutex_unlock(&m->mu);
    return pos;
}

static bool mock_find_request_since(struct mock_compositor *m, size_t start,
                                    uint32_t obj, uint16_t opcode,
                                    int32_t *arg0_out, int32_t *arg1_out)
{
    bool found = false;
    pthread_mutex_lock(&m->mu);
    size_t pos = start;
    while (m->log_len - pos >= 8) {
        uint32_t hdr[2];
        memcpy(hdr, m->log + pos, sizeof(hdr));
        size_t size = hdr[1] >> 16;
        if (size < 8 || pos + size > m->log_len)
            break;
        if (hdr[0] == obj && (uint16_t)(hdr[1] & 0xffff) == opcode && size >= 16) {
            int32_t a0, a1;
            memcpy(&a0, m->log + pos + 8, sizeof(a0));
            memcpy(&a1, m->log + pos + 12, sizeof(a1));
            *arg0_out = a0;
            *arg1_out = a1;
            found = true;
        }
        pos += size;
    }
    pthread_mutex_unlock(&m->mu);
    return found;
}

static void fill_frame(const struct yasl_private_framebuffer *fb, uint32_t pixel)
{
    assert(fb->pixels && fb->size.x > 0 && fb->size.y > 0);
    int stride_bytes = fb->stride_bytes ? fb->stride_bytes : fb->size.x * (int)sizeof(uint32_t);
    assert(stride_bytes >= fb->size.x * (int)sizeof(uint32_t));
    assert(stride_bytes % (int)sizeof(uint32_t) == 0);
    size_t stride = (size_t)stride_bytes / sizeof(uint32_t);
    for (int y = 0; y < fb->size.y; y++) {
        uint32_t *row = fb->pixels + (size_t)y * stride;
        for (int x = 0; x < fb->size.x; x++)
            row[x] = pixel;
    }
}

/* Finding 1:
 * 1a) wayland_surface_cpu_acquire/commit with NBUF = 2 when compositor holds buffer 0 busy.
 * 1b) wayland_surface_cpu_acquire clearing w->has_shown before buffer_prepare
 *     succeeds or commit happens (cpu_discard / buffer_prepare failure). */
static int test_finding_1(void)
{
    int failures = 0;
    struct mock_compositor mock;
    struct wayland_display *c = mock_display_open(&mock);

    struct yasl_private_window_spec spec = {
        .size = {100, 100},
        .flags = YASL_PRIVATE_SURFACE_CPU,
        .title = "f1",
    };
    struct wayland_surface *w = wayland_surface_create_toplevel(c, &spec, NULL);
    assert(w && w->configured);

    struct yasl_private_framebuffer fb = {0};
    struct yasl_private_damage_list full = {.n = -1};

    /* Precondition: frame 1 commits into buffer 0. */
    assert(wayland_surface_cpu_acquire(w, &fb));
    assert(!fb.preserved);
    fill_frame(&fb, 0x11223344u);
    assert(wayland_surface_cpu_commit(w, &fb, &full));
    assert(wl_display_roundtrip(c->wl) >= 0);
    assert(w->has_shown && w->shown == 0);
    assert(w->buffers[0].busy && w->buffers[0].presented);
    assert(w->buffers[0].width == 100 && w->buffers[0].height == 100);

    uint32_t px_buf[100 * 100];
    struct yasl_private_vector2i rb_size = {0};
    assert(wayland_surface_read_pixels(w, px_buf, sizeof(px_buf) / sizeof(px_buf[0]), &rb_size));
    assert(rb_size.x == 100 && rb_size.y == 100 && px_buf[0] == 0x11223344u);

    /* Sub-case 1a (non-failing note): Compositor holds buffer 0 busy; frame 2 picks
     * buffer 1. Under NBUF = 2, buffer 1 lacks frame 1 pixels so preserved is false;
     * 3-buffer rotation is tracked separately as a Stage 6 improvement. */
    int shown_before = w->shown;
    assert(wayland_surface_cpu_acquire(w, &fb));
    int cur_at_draw = w->cur;
    bool last_preserved = fb.preserved;
    fill_frame(&fb, 0x55667788u);
    assert(wayland_surface_cpu_commit(w, &fb, &full));
    assert(w->cur == 1);
    printf("[F1a] frame 2 drew with buffer 0 busy: cur=%d shown_before=%d preserved=%d (size unchanged 100x100)\n",
           cur_at_draw, shown_before, (int)last_preserved);
    if (!last_preserved) {
        printf("[F1a] NOTE: fb.preserved is false on idx=1 != shown=0 (buffer 1 lacks frame 1 pixels)\n");
    }

    /* Release buffer 1 so buffer 1 is free and w->shown == 1. */
    uint32_t buf1_id = wl_proxy_get_id((struct wl_proxy *)w->buffers[1].proxy);
    wire_event(mock.sock, buf1_id, 0 /* wl_buffer.release */, NULL, 0, -1);
    assert(wl_display_roundtrip(c->wl) >= 0);
    assert(!w->buffers[1].busy);
    /* Also release buffer 0 so both buffers are free, then re-present into buffer 0
     * so w->shown == 0 and buffers[0].busy == false. */
    uint32_t buf0_id = wl_proxy_get_id((struct wl_proxy *)w->buffers[0].proxy);
    wire_event(mock.sock, buf0_id, 0 /* wl_buffer.release */, NULL, 0, -1);
    assert(wl_display_roundtrip(c->wl) >= 0);
    assert(!w->buffers[0].busy);

    /* Draw frame 3 into buffer 0, then release buffer 0. */
    assert(wayland_surface_cpu_acquire(w, &fb));
    fill_frame(&fb, 0xaabbccddu);
    assert(wayland_surface_cpu_commit(w, &fb, &full));
    assert(w->shown == 0 && w->has_shown);
    buf0_id = wl_proxy_get_id((struct wl_proxy *)w->buffers[0].proxy);
    wire_event(mock.sock, buf0_id, 0 /* wl_buffer.release */, NULL, 0, -1);
    assert(wl_display_roundtrip(c->wl) >= 0);
    assert(!w->buffers[0].busy);

    /* Precondition before cpu_acquire + cpu_discard: read_pixels works. */
    assert(wayland_surface_read_pixels(w, px_buf, sizeof(px_buf) / sizeof(px_buf[0]), &rb_size));
    assert(px_buf[0] == 0xaabbccddu);

    /* Sub-case 1b-i: cpu_acquire followed by cpu_discard must preserve last shown frame. */
    fb = (struct yasl_private_framebuffer){0};
    assert(wayland_surface_cpu_acquire(w, &fb));
    wayland_surface_cpu_discard(w);
    bool rb_after_discard = wayland_surface_read_pixels(w, px_buf, sizeof(px_buf) / sizeof(px_buf[0]), &rb_size);
    if (!rb_after_discard) {
        fprintf(stderr, "FAIL [F1b-discard]: wayland_surface_read_pixels returned false after cpu_acquire + cpu_discard (w->has_shown=%d)\n",
                (int)w->has_shown);
        failures++;
    }

    /* Sub-case 1b-ii: cpu_acquire when buffer_prepare fails must preserve w->has_shown. */
    assert(wayland_surface_cpu_acquire(w, &fb));
    assert(wayland_surface_cpu_commit(w, &fb, &full));
    buf0_id = wl_proxy_get_id((struct wl_proxy *)w->buffers[0].proxy);
    wire_event(mock.sock, buf0_id, 0 /* wl_buffer.release */, NULL, 0, -1);
    assert(wl_display_roundtrip(c->wl) >= 0);
    assert(w->has_shown && w->shown == 0 && !w->buffers[0].busy);

    /* Force buffer_prepare to fail inside buffer_size() without touching buffers[0]. */
    int saved_w = w->width, saved_h = w->height;
    w->width = 100000;
    w->height = 100000;
    assert(!wayland_surface_cpu_acquire(w, &fb));
    w->width = saved_w;
    w->height = saved_h;
    bool rb_after_fail = wayland_surface_read_pixels(w, px_buf, sizeof(px_buf) / sizeof(px_buf[0]), &rb_size);
    if (!w->has_shown || !rb_after_fail) {
        fprintf(stderr, "FAIL [F1b-prepare-fail]: w->has_shown=%d read_pixels=%d after failed buffer_prepare\n",
                (int)w->has_shown, (int)rb_after_fail);
        failures++;
    }

    wayland_surface_destroy(w);
    mock_display_close(&mock, c);
    return failures;
}

/* Finding 3a: apply_size_limits uses w->base.size (device pixels) for FIXED_SIZE
 * instead of logical dimensions. */
static int test_finding_3(void)
{
    int failures = 0;
    struct mock_compositor mock;
    struct wayland_display *c = mock_display_open(&mock);

    /* 3a: FIXED_SIZE at 2x scale (logical 400x300, device 800x600). */
    struct yasl_private_window_spec fixed_spec = {
        .size = {400, 300},
        .flags = YASL_PRIVATE_SURFACE_CPU | YASL_PRIVATE_SURFACE_FIXED_SIZE,
        .title = "f3a",
    };
    struct wayland_surface *wf = wayland_surface_create_toplevel(c, &fixed_spec, NULL);
    assert(wf && wf->configured && wf->frac_scale && wf->toplevel);

    uint32_t frac_id = wl_proxy_get_id((struct wl_proxy *)wf->frac_scale);
    uint8_t sargs[4];
    wire_put_u32(sargs, 240); /* 2.0x scale */
    wire_event(mock.sock, frac_id, 0 /* wp_fractional_scale_v1.preferred_scale */, sargs, sizeof(sargs), -1);
    assert(wl_display_roundtrip(c->wl) >= 0);
    assert(apply_pending_geometry(wf) == 0);

    /* Preconditions: logical 400x300, device 800x600, base.size 800x600. */
    assert(wf->scale_120 == 240);
    assert(wf->logical_width == 400 && wf->logical_height == 300);
    assert(wf->width == 800 && wf->height == 600);
    assert(wf->base.size.x == 800 && wf->base.size.y == 600);

    size_t mark = mock_log_mark(&mock);
    assert(yasl_private_wayland_backend.surface_set_size(&wf->base,
            (struct yasl_private_vector2i){400, 300}));
    assert(wl_display_roundtrip(c->wl) >= 0);

    uint32_t toplevel_id = wl_proxy_get_id((struct wl_proxy *)wf->toplevel);
    int32_t min_x = -1, min_y = -1, max_x = -1, max_y = -1;
    assert(mock_find_request_since(&mock, mark, toplevel_id, XDG_TOPLEVEL_SET_MIN_SIZE, &min_x, &min_y));
    assert(mock_find_request_since(&mock, mark, toplevel_id, XDG_TOPLEVEL_SET_MAX_SIZE, &max_x, &max_y));
    if (min_x != 400 || min_y != 300 || max_x != 400 || max_y != 300) {
        fprintf(stderr, "FAIL [F3a]: FIXED_SIZE at 2x sent min=(%d,%d) max=(%d,%d) over wire, expected logical (400,300)\n",
                min_x, min_y, max_x, max_y);
        failures++;
    }

    wayland_surface_destroy(wf);
    mock_display_close(&mock, c);
    return failures;
}

/* Finding 4: conn_mono_to_pres underflows when clock_gettime(c->pres_clock) fails (pres == 0). */
static int test_finding_4(void)
{
    struct timespec ts;
    assert(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    clockid_t bad_clock = (clockid_t)999;
    assert(clock_gettime(bad_clock, &ts) != 0);

    struct wayland_display d = {
        .pres_clock = bad_clock,
        .pres_clock_known = true,
    };
    /* Pick a valid monotonic timestamp slightly before current CLOCK_MONOTONIC so ns < mono. */
    uint64_t now_ns = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    uint64_t ns = now_ns > 1000000ull ? now_ns - 1000000ull : 1000000ull;

    uint64_t pres = conn_mono_to_pres(&d, ns);
    if (pres >= (1ull << 62)) {
        fprintf(stderr, "FAIL [F4]: conn_mono_to_pres(&d, %llu) underflowed to %llu\n",
                (unsigned long long)ns, (unsigned long long)pres);
        return 1;
    }
    return 0;
}

/* Finding 5: Popups disable fractional scaling and preferred_buffer_scale tracking, and
 * do not follow parent scale changes. */
static int test_finding_5(void)
{
    int failures = 0;
    struct mock_compositor mock;
    struct wayland_display *c = mock_display_open(&mock);

    struct yasl_private_window_spec parent_spec = {
        .size = {400, 300},
        .flags = YASL_PRIVATE_SURFACE_CPU,
        .title = "f5-parent",
    };
    struct wayland_surface *parent = wayland_surface_create_toplevel(c, &parent_spec, NULL);
    assert(parent && parent->configured && parent->frac_scale);
    assert(parent->scale_120 == 120);

    c->seats->input_serial = 1;
    struct yasl_private_popup_spec pspec = {
        .size = {120, 80},
        .anchor = {10, 10, 20, 20},
        .anchor_edges = XDG_POSITIONER_ANCHOR_BOTTOM_LEFT,
        .gravity = XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT,
    };
    struct wayland_surface *popup = wayland_surface_create_popup(parent, &pspec);
    assert(popup);
    assert(wl_display_roundtrip(c->wl) >= 0);
    assert(popup->configured && popup->parent == parent && popup->viewport);
    assert(popup->scale_120 == 120);

    /* 5a: surface_init_scaling skipped wp_fractional_scale_v1 because w->parent != NULL. */
    if (!popup->frac_scale) {
        fprintf(stderr, "FAIL [F5a]: popup->frac_scale is NULL despite scale_mgr and viewport\n");
        failures++;
    }

    /* 5b: wl_surface.preferred_buffer_scale(2) sent on popup->surface is ignored. */
    uint32_t popup_surf_id = wl_proxy_get_id((struct wl_proxy *)popup->surface);
    uint8_t scale_args[4];
    wire_put_u32(scale_args, 2);
    wire_event(mock.sock, popup_surf_id, 2 /* wl_surface.preferred_buffer_scale */, scale_args, sizeof(scale_args), -1);
    assert(wl_display_roundtrip(c->wl) >= 0);
    assert(apply_pending_geometry(popup) == 0);
    if (popup->scale_120 != 240) {
        fprintf(stderr, "FAIL [F5b]: popup->scale_120=%u after wl_surface.preferred_buffer_scale(2), expected 240\n",
                popup->scale_120);
        failures++;
    }

    /* 5c: parent scale changes to 240 via fractional scale, popup scale stays 120. */
    uint32_t parent_frac_id = wl_proxy_get_id((struct wl_proxy *)parent->frac_scale);
    wire_put_u32(scale_args, 240);
    wire_event(mock.sock, parent_frac_id, 0 /* wp_fractional_scale_v1.preferred_scale */, scale_args, sizeof(scale_args), -1);
    assert(wl_display_roundtrip(c->wl) >= 0);
    assert(apply_pending_geometry(parent) == 0);
    assert(parent->scale_120 == 240); /* Precondition: parent updated to 2x. */
    assert(apply_pending_geometry(popup) == 0);
    if (popup->scale_120 != 240) {
        fprintf(stderr, "FAIL [F5c]: popup->scale_120=%u after parent scale changed to 240, expected 240\n",
                popup->scale_120);
        failures++;
    }

    wayland_surface_destroy(popup);
    wayland_surface_destroy(parent);
    mock_display_close(&mock, c);
    return failures;
}

int main(void)
{
    int total_failures = 0;
    total_failures += test_finding_1();
    total_failures += test_finding_3();
    total_failures += test_finding_4();
    total_failures += test_finding_5();
    printf("Summary: %d failing check(s)\n", total_failures);
    return total_failures ? 1 : 0;
}
