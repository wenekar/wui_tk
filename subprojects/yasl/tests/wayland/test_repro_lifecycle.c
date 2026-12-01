/* Regression probes for Wayland display initialization and read-loop lifecycle. */
#include "platform/wayland/internal.h"
#include "common/loop.h"
#include "wire.h"

#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum obj_kind {
    OBJ_NONE = 0,
    OBJ_DISPLAY,
    OBJ_REGISTRY,
    OBJ_COMPOSITOR,
    OBJ_SHM,
    OBJ_XDG_WM_BASE,
    OBJ_OUTPUT,
    OBJ_SEAT,
    OBJ_DATA_MGR,
    OBJ_POINTER,
    OBJ_KEYBOARD,
    OBJ_SURFACE,
    OBJ_XDG_SURFACE,
    OBJ_XDG_TOPLEVEL,
};

#define MAX_OBJS 1024

struct fake_server {
    int sock;
    int wake_pipe[2];
    pthread_t thread;
    pthread_mutex_t mu;
    enum obj_kind objs[MAX_OBJS];
    uint32_t wm_base_id;
    uint32_t serial;
    _Atomic uint32_t last_pong_serial;
};

static void wire_put_i32(uint8_t *out, int32_t v)
{
    memcpy(out, &v, sizeof(v));
}

static void send_global(int sock, uint32_t reg_id, uint32_t name,
                        const char *iface, uint32_t version)
{
    uint8_t args[128];
    size_t off = 0;
    wire_put_u32(args + off, name);
    off += 4;
    off += wire_put_string(args + off, iface);
    wire_put_u32(args + off, version);
    off += 4;
    wire_event(sock, reg_id, 0 /* wl_registry.global */, args, off, -1);
}

static void send_callback_done(int sock, uint32_t cb_id, uint32_t data)
{
    uint8_t args[4];
    wire_put_u32(args, data);
    wire_event(sock, cb_id, 0 /* wl_callback.done */, args, sizeof(args), -1);
    wire_put_u32(args, cb_id);
    wire_event(sock, 1 /* wl_display */, 1 /* delete_id */, args, sizeof(args), -1);
}

static void send_output_state(int sock, uint32_t output_id)
{
    uint8_t mode_args[16];
    wire_put_u32(mode_args + 0, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED);
    wire_put_i32(mode_args + 4, 1920);
    wire_put_i32(mode_args + 8, 1080);
    wire_put_i32(mode_args + 12, 60000);
    wire_event(sock, output_id, 1 /* wl_output.mode */, mode_args, sizeof(mode_args), -1);
    wire_event(sock, output_id, 2 /* wl_output.done */, NULL, 0, -1);
}

static void send_seat_capabilities(int sock, uint32_t seat_id, uint32_t caps)
{
    uint8_t args[4];
    wire_put_u32(args, caps);
    wire_event(sock, seat_id, 0 /* wl_seat.capabilities */, args, sizeof(args), -1);
}

static void send_toplevel_configure(int sock, uint32_t toplevel_id,
                                    uint32_t xdg_surf_id, uint32_t serial)
{
    uint8_t tl_args[12];
    wire_put_i32(tl_args + 0, 0);
    wire_put_i32(tl_args + 4, 0);
    wire_put_u32(tl_args + 8, 0); /* empty wl_array */
    wire_event(sock, toplevel_id, 0 /* xdg_toplevel.configure */, tl_args, sizeof(tl_args), -1);

    uint8_t xs_args[4];
    wire_put_u32(xs_args, serial);
    wire_event(sock, xdg_surf_id, 0 /* xdg_surface.configure */, xs_args, sizeof(xs_args), -1);
}

static void server_handle_msg(struct fake_server *s, uint32_t obj, uint16_t opcode,
                              const uint8_t *args, size_t args_len)
{
    (void)args_len;
    enum obj_kind kind = obj < MAX_OBJS ? s->objs[obj] : OBJ_NONE;

    if (kind == OBJ_DISPLAY) {
        if (opcode == 0 /* sync */) {
            uint32_t cb_id = wire_u32(args);
            send_callback_done(s->sock, cb_id, 0);
        } else if (opcode == 1 /* get_registry */) {
            uint32_t reg_id = wire_u32(args);
            if (reg_id < MAX_OBJS)
                s->objs[reg_id] = OBJ_REGISTRY;
            send_global(s->sock, reg_id, 1, "wl_compositor", 4);
            send_global(s->sock, reg_id, 2, "wl_shm", 1);
            send_global(s->sock, reg_id, 3, "xdg_wm_base", 2);
            send_global(s->sock, reg_id, 4, "wl_output", 4);
            send_global(s->sock, reg_id, 5, "wl_seat", 8);
            send_global(s->sock, reg_id, 6, "wl_data_device_manager", 3);
        }
        return;
    }

    if (kind == OBJ_REGISTRY && opcode == 0 /* bind */) {
        uint32_t name = wire_u32(args);
        size_t off = 4;
        (void)wire_get_string(args, &off);
        (void)wire_u32(args + off); /* version */
        uint32_t new_id = wire_u32(args + off + 4);
        if (new_id >= MAX_OBJS)
            return;
        switch (name) {
        case 1:
            s->objs[new_id] = OBJ_COMPOSITOR;
            break;
        case 2:
            s->objs[new_id] = OBJ_SHM;
            break;
        case 3:
            s->objs[new_id] = OBJ_XDG_WM_BASE;
            s->wm_base_id = new_id;
            break;
        case 4:
            s->objs[new_id] = OBJ_OUTPUT;
            send_output_state(s->sock, new_id);
            break;
        case 5:
            s->objs[new_id] = OBJ_SEAT;
            send_seat_capabilities(s->sock, new_id,
                                   WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
            break;
        case 6:
            s->objs[new_id] = OBJ_DATA_MGR;
            break;
        default:
            break;
        }
        return;
    }

    if (kind == OBJ_SEAT) {
        if (opcode == 0 /* get_pointer */) {
            uint32_t ptr_id = wire_u32(args);
            if (ptr_id < MAX_OBJS)
                s->objs[ptr_id] = OBJ_POINTER;
        } else if (opcode == 1 /* get_keyboard */) {
            uint32_t kbd_id = wire_u32(args);
            if (kbd_id < MAX_OBJS)
                s->objs[kbd_id] = OBJ_KEYBOARD;
        }
        return;
    }

    if (kind == OBJ_COMPOSITOR && opcode == 0 /* create_surface */) {
        uint32_t surf_id = wire_u32(args);
        if (surf_id < MAX_OBJS)
            s->objs[surf_id] = OBJ_SURFACE;
        return;
    }

    if (kind == OBJ_XDG_WM_BASE) {
        if (opcode == 2 /* get_xdg_surface */) {
            uint32_t xs_id = wire_u32(args);
            if (xs_id < MAX_OBJS)
                s->objs[xs_id] = OBJ_XDG_SURFACE;
        } else if (opcode == 3 /* pong */) {
            atomic_store(&s->last_pong_serial, wire_u32(args));
        }
        return;
    }

    if (kind == OBJ_XDG_SURFACE && opcode == 1 /* get_toplevel */) {
        uint32_t tl_id = wire_u32(args);
        if (tl_id < MAX_OBJS)
            s->objs[tl_id] = OBJ_XDG_TOPLEVEL;
        send_toplevel_configure(s->sock, tl_id, obj, ++s->serial);
        return;
    }
}

static void *server_thread_main(void *arg)
{
    struct fake_server *s = arg;
    uint8_t buf[65536];
    size_t len = 0;

    for (;;) {
        struct pollfd fds[2] = {
            {.fd = s->sock, .events = POLLIN},
            {.fd = s->wake_pipe[0], .events = POLLIN},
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

        char control[CMSG_SPACE(sizeof(int) * 16)];
        struct iovec iov = {.iov_base = buf + len, .iov_len = sizeof(buf) - len};
        struct msghdr msg = {
            .msg_iov = &iov,
            .msg_iovlen = 1,
            .msg_control = control,
            .msg_controllen = sizeof(control),
        };
        ssize_t n = recvmsg(s->sock, &msg, MSG_CMSG_CLOEXEC);
        for (struct cmsghdr *cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
            if (cm->cmsg_level != SOL_SOCKET || cm->cmsg_type != SCM_RIGHTS)
                continue;
            size_t nfds = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t i = 0; i < nfds; i++) {
                int rfd;
                memcpy(&rfd, (char *)CMSG_DATA(cm) + i * sizeof(int), sizeof(int));
                close(rfd);
            }
        }
        if (n <= 0)
            break;
        len += (size_t)n;

        size_t pos = 0;
        while (len - pos >= 8) {
            uint32_t hdr[2];
            memcpy(hdr, buf + pos, sizeof(hdr));
            size_t size = hdr[1] >> 16;
            if (size < 8 || len - pos < size)
                break;
            pthread_mutex_lock(&s->mu);
            server_handle_msg(s, hdr[0], (uint16_t)(hdr[1] & 0xffffu),
                              buf + pos + 8, size - 8);
            pthread_mutex_unlock(&s->mu);
            pos += size;
        }
        if (pos > 0) {
            memmove(buf, buf + pos, len - pos);
            len -= pos;
        }
    }
    return NULL;
}

static struct fake_server *server_start(int sock)
{
    struct fake_server *s = calloc(1, sizeof(*s));
    assert(s);
    s->sock = sock;
    s->objs[1] = OBJ_DISPLAY;
    s->serial = 100;
    assert(pipe2(s->wake_pipe, O_CLOEXEC) == 0);
    assert(pthread_mutex_init(&s->mu, NULL) == 0);
    assert(pthread_create(&s->thread, NULL, server_thread_main, s) == 0);
    return s;
}

static void server_stop(struct fake_server *s)
{
    char b = 1;
    ssize_t unused = write(s->wake_pipe[1], &b, 1);
    (void)unused;
    pthread_join(s->thread, NULL);
    close(s->wake_pipe[0]);
    close(s->wake_pipe[1]);
    close(s->sock);
    pthread_mutex_destroy(&s->mu);
    free(s);
}

static struct wayland_display *open_with_socket(int client_fd)
{
    char fd_str[32];
    snprintf(fd_str, sizeof(fd_str), "%d", client_fd);
    assert(setenv("WAYLAND_SOCKET", fd_str, 1) == 0);
    return wayland_display_open(NULL, NULL);
}

/* Finding 1: connection_open performs only one wl_display_roundtrip. */
static int run_finding_1(void)
{
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    struct fake_server *srv = server_start(sockets[1]);

    struct wayland_display *c = open_with_socket(sockets[0]);
    assert(c != NULL);

    /* Preconditions: first roundtrip bound all advertised globals. */
    assert(c->compositor != NULL);
    assert(c->shm != NULL);
    assert(c->wm_base != NULL);
    assert(c->outputs != NULL);
    assert(c->seats != NULL);
    assert(c->data_manager != NULL);

    uint32_t caps_before = wayland_display_caps(c);
    int monitors_before = conn_display_monitors(&c->base, NULL, 0);
    struct wl_pointer *ptr_before = c->seats->pointer;
    struct wl_keyboard *kbd_before = c->seats->keyboard;

    printf("[Finding 1] immediate: monitors=%d pointer=%p keyboard=%p CAP_DRAG=%d\n",
           monitors_before, (void *)ptr_before, (void *)kbd_before,
           (caps_before & YASL_PRIVATE_CAP_DRAG) ? 1 : 0);

    /* Drain a second roundtrip to verify the server did send the events on bind. */
    assert(wl_display_roundtrip(c->wl) >= 0);
    int monitors_after = conn_display_monitors(&c->base, NULL, 0);
    struct wl_pointer *ptr_after = c->seats->pointer;
    struct wl_keyboard *kbd_after = c->seats->keyboard;
    printf("[Finding 1] after 2nd roundtrip: monitors=%d pointer=%p keyboard=%p\n",
           monitors_after, (void *)ptr_after, (void *)kbd_after);
    assert(monitors_after == 1);
    assert(ptr_after != NULL);
    assert(kbd_after != NULL);

    /* Expected correct state immediately after connection_open: */
    assert(monitors_before == 1);
    assert(ptr_before != NULL);
    assert(kbd_before != NULL);

    wayland_display_close(c);
    server_stop(srv);
    return 0;
}

/* Finding 3: wayland_surface_create_toplevel cancels reading and does not re-arm it,
 * causing wayland_display_check to bail out early and miss socket events. */
static int run_finding_3(void)
{
    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    struct fake_server *srv = server_start(sockets[1]);

    struct wayland_display *c = open_with_socket(sockets[0]);
    assert(c != NULL);
    assert(wl_display_roundtrip(c->wl) >= 0);

    /* Arm reading phase (as the event loop does before polling). */
    (void)wayland_display_prepare(c);
    assert(c->reading == true);

    /* Create a toplevel while reading is armed. */
    struct yasl_private_window_spec spec = {.size = {320, 240}, .title = "repro3"};
    struct wayland_surface *w = wayland_surface_create_toplevel(c, &spec, NULL);
    assert(w != NULL);

    /* Server sends xdg_wm_base.ping(4242) after create_toplevel's internal roundtrip. */
    pthread_mutex_lock(&srv->mu);
    uint32_t wm_base_id = srv->wm_base_id;
    assert(wm_base_id != 0);
    uint8_t ping_args[4];
    wire_put_u32(ping_args, 4242);
    wire_event(srv->sock, wm_base_id, 0 /* xdg_wm_base.ping */,
               ping_args, sizeof(ping_args), -1);
    pthread_mutex_unlock(&srv->mu);

    /* Poll loop fds so revents reflects POLLIN on the Wayland socket. */
    const struct pollfd *cfds = NULL;
    int nfds = yasl_private_loop_poll_set(c->loop, &cfds);
    assert(nfds > 0);
    struct pollfd *fds = (struct pollfd *)cfds;
    int wl_fd = wl_display_get_fd(c->wl);
    bool saw_pollin = false;
    for (int spin = 0; spin < 20 && !saw_pollin; spin++) {
        assert(poll(fds, (nfds_t)nfds, 50) >= 0);
        for (int i = 0; i < nfds; i++) {
            if (fds[i].fd == wl_fd && (fds[i].revents & POLLIN))
                saw_pollin = true;
        }
    }
    assert(saw_pollin);

    /* Now complete the check phase; it should read & dispatch the pending ping. */
    wayland_display_check(c);
    assert(wl_display_flush(c->wl) >= 0);

    /* Give the server thread a brief window to receive pong if one was sent. */
    for (int i = 0; i < 10 && atomic_load(&srv->last_pong_serial) != 4242; i++)
        usleep(5000);

    uint32_t pong = atomic_load(&srv->last_pong_serial);
    printf("[Finding 3] reading_after_create=%d saw_pollin=%d pong_serial=%u (expected 4242)\n",
           c->reading ? 1 : 0, saw_pollin ? 1 : 0, pong);

    assert(pong == 4242);

    wayland_surface_destroy(w);
    wayland_display_close(c);
    server_stop(srv);
    return 0;
}

static bool run_in_child(const char *name, int (*fn)(void))
{
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        alarm(5);
        int rc = fn();
        _exit(rc);
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (ok) {
        printf("[PASS] %s\n", name);
    } else if (WIFSIGNALED(status)) {
        printf("[FAIL] %s: child terminated by signal %d (%s)\n",
               name, WTERMSIG(status), strsignal(WTERMSIG(status)));
    } else {
        printf("[FAIL] %s: child exited with status %d\n", name, WEXITSTATUS(status));
    }
    return ok;
}

int main(void)
{
    bool ok1 = run_in_child("Finding 1", run_finding_1);
    bool ok3 = run_in_child("Finding 3", run_finding_3);
    return (ok1 && ok3) ? 0 : 1;
}
