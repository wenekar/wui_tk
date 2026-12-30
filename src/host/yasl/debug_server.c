#ifdef _WIN32
#include "host/yasl/debug_internal.h"

bool wui_tk_yasl_debug_server_start(struct yasl_loop *loop, wui_tk_yasl_host *host, const char *path)
{
    (void)loop;
    (void)host;
    (void)path;
    return false;
}

void wui_tk_yasl_debug_server_stop(void) {}

/* Only the Unix socket server can enqueue frame captures. */
bool wui_tk_yasl_debug_wants_pixels(const wui_tk_yasl_window *w, int surface)
{
    (void)w;
    (void)surface;
    return false;
}

void wui_tk_yasl_debug_presented(wui_tk_yasl_window *w, int surface,
                                  const wui_tk_yasl_frame *frame)
{
    (void)w;
    (void)surface;
    (void)frame;
}

void wui_tk_yasl_debug_destroy(wui_tk_yasl_window *w)
{
    wui_tk_yasl_debug_free(w);
}
#else
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <yasl/yasl.h>
#include "host/yasl/debug_internal.h"
#include "wui_tk/png.h"
#include "wui_tk/types.h"

#define DBG_TIMEOUT_MS 3000
#define DBG_TICK_MS 50
#define DBG_MAX_IN_BUF (16u * 1024u * 1024u)
#define DBG_MAX_OUT_BUF (64u * 1024u * 1024u)

#ifndef MSG_NOSIGNAL
#  define MSG_NOSIGNAL 0
#endif

struct dbg_pending {
    struct wui_tk_yasl_dbg_client *client;
    wui_tk_yasl_window *window;
    int surface;
    enum wui_tk_yasl_dbg_pending_kind kind;
    uint64_t deadline_ns;
    char *path;
};

struct dbg_server {
    struct yasl_loop *loop;
    int listen_fd;
    int listen_watch;
    uint64_t timer;
    uint64_t resume_timer;
    struct wui_tk_yasl_dbg_client *clients;
    struct dbg_pending *pending;
    int n_pending, pending_cap;
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    wui_tk_yasl_host *host;
};

static struct dbg_server srv = { .listen_fd = -1, .listen_watch = -1 };

static wui_tk_yasl_debug_hooks hooks;

void wui_tk_yasl_debug_set_hooks(const wui_tk_yasl_debug_hooks *h)
{
    hooks = h ? *h : (wui_tk_yasl_debug_hooks){0};
}

const wui_tk_yasl_debug_hooks *wui_tk_yasl_dbg_hooks(void)
{
    return &hooks;
}

static void client_ready(void *ud, int fd, short revents);

/* Returns the number of reply bytes that wait to be sent. */
static size_t client_unsent(const struct wui_tk_yasl_dbg_client *c)
{
    return c->out_len - c->out_off;
}

/* Sets the poll events of a client from its state. The client wants input
 * until its input ends. It wants output while bytes wait. A client that wants
 * neither has no watch. Poll would keep reporting its hangup. */
static void client_watch_sync(struct wui_tk_yasl_dbg_client *c)
{
    if (c->fd < 0 || c->dead) {
        return;
    }
    short events = (short)((c->read_closed ? 0 : POLLIN) | (client_unsent(c) ? POLLOUT : 0));
    if (!events) {
        if (c->watch > 0) {
            yasl_loop_del_fd(srv.loop, c->watch);
        }
        c->watch = 0;
    } else if (c->watch > 0) {
        yasl_loop_set_fd_events(srv.loop, c->watch, events);
    } else {
        c->watch = yasl_loop_add_fd(srv.loop, c->fd, events, client_ready, c);
        if (c->watch < 0) {
            c->watch = 0;
            c->dead = true;
        }
    }
}

/* Sends queued output until the socket is full or the client dies. Call it
 * after queuing output and on POLLOUT. */
static void client_flush(struct wui_tk_yasl_dbg_client *c)
{
    if (c->fd < 0) {
        return;
    }
    while (client_unsent(c) && !c->dead) {
        ssize_t n = send(c->fd, c->out + c->out_off, client_unsent(c), MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                c->dead = true;
            }
            break;
        }
        c->out_off += (size_t)n;
    }
    if (!client_unsent(c)) {
        c->out_off = c->out_len = 0;
    }
    client_watch_sync(c);
}

static void client_send(
    struct wui_tk_yasl_dbg_client *c,
    const char *data,
    size_t len)
{
    if (!c || c->dead || (len > 0u && !data)) {
        return;
    }
    /* Moves the waiting bytes to the front when the sent prefix fills half
     * the buffer. A move copies no more bytes than it frees, so the copies
     * stay linear in the size of the reply. */
    if (c->out_off && c->out_off >= c->out_cap / 2) {
        size_t unsent = client_unsent(c);
        if (unsent > 0u) {
            memmove(c->out, c->out + c->out_off, unsent);
        }
        c->out_len = unsent;
        c->out_off = 0;
    }
    if (len > DBG_MAX_OUT_BUF - 1u || c->out_len > DBG_MAX_OUT_BUF - 1u - len) {
        c->dead = true;
        return;
    }
    size_t need = c->out_len + len + 1u;
    if (need > c->out_cap) {
        size_t cap = c->out_cap ? c->out_cap : 4096u;
        while (cap < need) {
            if (cap > DBG_MAX_OUT_BUF / 2u) {
                cap = DBG_MAX_OUT_BUF;
                break;
            }
            cap *= 2u;
        }
        char *out = realloc(c->out, cap);
        if (!out) {
            c->dead = true;
            return;
        }
        c->out = out;
        c->out_cap = cap;
    }
    if (len > 0u) {
        memcpy(c->out + c->out_len, data, len);
    }
    c->out_len += len;
    c->out[c->out_len++] = '\n';
    client_flush(c);
}

static void send_json(struct wui_tk_yasl_dbg_client *c, wui_tk_json_writer *j)
{
    size_t len;
    char *line = wui_tk_json_take(j, &len);
    if (line) {
        client_send(c, line, len);
    } else {
        static const char error[] = "{\"ok\":false,\"error\":\"JSON encoding failed\"}";
        client_send(c, error, sizeof(error) - 1);
    }
    free(line);
}

void wui_tk_yasl_dbg_reply_ok(
    struct wui_tk_yasl_dbg_client *c,
    wui_tk_json_writer *result)
{
    wui_tk_json_writer j = {0};
    wui_tk_json_obj_begin(&j);
    wui_tk_json_key(&j, "ok"); wui_tk_json_bool(&j, true);
    wui_tk_json_key(&j, "result");
    if (result) {
        wui_tk_json_append(&j, result);
    } else {
        wui_tk_json_null(&j);
    }
    wui_tk_json_obj_end(&j);
    send_json(c, &j);
}

void wui_tk_yasl_dbg_reply_err(
    struct wui_tk_yasl_dbg_client *c,
    const char *msg)
{
    wui_tk_json_writer j = {0};
    wui_tk_json_obj_begin(&j);
    wui_tk_json_key(&j, "ok"); wui_tk_json_bool(&j, false);
    wui_tk_json_key(&j, "error"); wui_tk_json_str(&j, msg);
    wui_tk_json_obj_end(&j);
    send_json(c, &j);
}

static void client_process(struct wui_tk_yasl_dbg_client *c);
static void client_update(struct wui_tk_yasl_dbg_client *c);

/* Runs the buffered commands of each client, then closes or syncs it. It
 * saves the next pointer first, because a close frees the client. */
static uint64_t resume_clients(void *ud, uint64_t id, uint64_t interval_ns)
{
    (void)ud;
    (void)id;
    (void)interval_ns;
    srv.resume_timer = 0;
    struct wui_tk_yasl_dbg_client *c = srv.clients;
    while (c) {
        struct wui_tk_yasl_dbg_client *next = c->next;
        client_process(c);
        client_update(c);
        c = next;
    }
    return 0;
}

static void pending_finish(int i)
{
    struct wui_tk_yasl_dbg_client *c = srv.pending[i].client;
    free(srv.pending[i].path);
    srv.pending[i] = srv.pending[--srv.n_pending];
    if (!c) {
        return;
    }
    c->waiting = false;
    if (!srv.resume_timer) {
        srv.resume_timer = yasl_loop_add_timer(
            srv.loop, WUI_TK_MS_TO_NS(1), resume_clients, NULL);
    }
}

static uint64_t pending_timer(void *ud, uint64_t id, uint64_t interval_ns);

static void arm_timer(void)
{
    if (!srv.timer && srv.n_pending > 0) {
        srv.timer = yasl_loop_add_timer(
            srv.loop, WUI_TK_MS_TO_NS(DBG_TICK_MS), pending_timer, NULL);
    }
}

static uint64_t pending_timer(void *ud, uint64_t id, uint64_t interval_ns)
{
    (void)ud;
    (void)id;
    (void)interval_ns;
    srv.timer = 0;
    uint64_t now = yasl_time_ns();
    for (int i = srv.n_pending - 1; i >= 0; i--) {
        if (now < srv.pending[i].deadline_ns) {
            continue;
        }
        if (srv.pending[i].client) {
            wui_tk_yasl_dbg_reply_err(
                srv.pending[i].client, "timed out waiting for a frame");
        }
        pending_finish(i);
    }
    arm_timer();
    return 0;
}

bool wui_tk_yasl_dbg_pending_add(
    struct wui_tk_yasl_dbg_client *c,
    wui_tk_yasl_window *w,
    int surface,
    enum wui_tk_yasl_dbg_pending_kind kind,
    const char *path,
    char *err,
    size_t err_size)
{
    if (!wui_tk_yasl_window_surface(w)) {
        snprintf(err, err_size, "window has no surface, so it draws no frames");
        return false;
    }
    if (wui_tk_yasl_window_suspended(w)) {
        snprintf(err, err_size, "window is suspended, so it draws no frames");
        return false;
    }
    char *owned = path ? strdup(path) : NULL;
    if ((path && !owned) ||
        !WUI_TK_GROW_I32(srv.pending, srv.pending_cap, srv.n_pending + 1)) {
        free(owned);
        snprintf(err, err_size, "out of memory");
        return false;
    }
    srv.pending[srv.n_pending++] = (struct dbg_pending){
        .client = c,
        .window = w,
        .surface = surface,
        .kind = kind,
        .deadline_ns = yasl_time_ns() + (uint64_t)DBG_TIMEOUT_MS * 1000000u,
        .path = owned,
    };
    c->waiting = true;
    arm_timer();
    wui_tk_yasl_dbg_redraw(w, surface);
    return true;
}

bool wui_tk_yasl_debug_wants_pixels(
    const wui_tk_yasl_window *w,
    int surface)
{
    for (int i = 0; i < srv.n_pending; i++) {
        if (srv.pending[i].window == w && srv.pending[i].surface == surface &&
            srv.pending[i].kind == WUI_TK_YASL_DBG_PENDING_SHOT) {
            return true;
        }
    }
    return false;
}

static void answer(
    struct dbg_pending *p,
    const wui_tk_yasl_window *w,
    const wui_tk_yasl_frame *frame)
{
    wui_tk_json_writer j = {0};
    if (p->kind == WUI_TK_YASL_DBG_PENDING_FRAME) {
        wui_tk_json_obj_begin(&j);
        wui_tk_json_key(&j, "frame");
        wui_tk_json_uint(&j, wui_tk_yasl_window_frame_count(w));
        wui_tk_json_obj_end(&j);
        wui_tk_yasl_dbg_reply_ok(p->client, &j);
    } else if (!frame || !frame->target.pixels) {
        wui_tk_yasl_dbg_reply_err(p->client, "surface has no CPU pixels to capture");
    } else if (!wui_tk_png_write_xrgb(
                   p->path,
                   frame->target.pixels,
                   frame->target.size,
                   frame->target.size.x)) {
        char msg[512];
        snprintf(msg, sizeof(msg), "cannot write %s: %s", p->path, strerror(errno));
        wui_tk_yasl_dbg_reply_err(p->client, msg);
    } else {
        wui_tk_json_obj_begin(&j);
        wui_tk_json_key(&j, "path"); wui_tk_json_str(&j, p->path);
        wui_tk_json_key(&j, "size");
        wui_tk_json_vec(&j, frame->target.size);
        wui_tk_json_obj_end(&j);
        wui_tk_yasl_dbg_reply_ok(p->client, &j);
    }
}

void wui_tk_yasl_debug_presented(
    wui_tk_yasl_window *w,
    int surface,
    const wui_tk_yasl_frame *frame)
{
    for (int i = srv.n_pending - 1; i >= 0; i--) {
        struct dbg_pending *p = &srv.pending[i];
        if (p->window != w || p->surface != surface) {
            continue;
        }
        if (p->client) {
            answer(p, w, frame);
        }
        pending_finish(i);
    }
}

void wui_tk_yasl_debug_destroy(wui_tk_yasl_window *w)
{
    for (int i = srv.n_pending - 1; i >= 0; i--) {
        if (srv.pending[i].window != w) {
            continue;
        }
        if (srv.pending[i].client) {
            wui_tk_yasl_dbg_reply_err(srv.pending[i].client, "window closed");
        }
        pending_finish(i);
    }
    wui_tk_yasl_debug_free(w);
}

static void client_close(struct wui_tk_yasl_dbg_client *c)
{
    for (int i = 0; i < srv.n_pending; i++) {
        if (srv.pending[i].client == c) {
            srv.pending[i].client = NULL;
        }
    }
    for (struct wui_tk_yasl_dbg_client **pp = &srv.clients; *pp; pp = &(*pp)->next) {
        if (*pp == c) {
            *pp = c->next;
            break;
        }
    }
    if (c->watch > 0) {
        yasl_loop_del_fd(srv.loop, c->watch);
    }
    close(c->fd);
    free(c->out);
    free(c->in);
    free(c);
}

/* Tells whether a client can close. That is so when it is dead, or when its
 * input ended and it owes no reply. */
static bool client_done(const struct wui_tk_yasl_dbg_client *c)
{
    return c->dead || (c->read_closed && !c->waiting && client_unsent(c) == 0);
}

/* Closes a client that is done. Otherwise it syncs the poll events. Call it
 * after each step that can change what the client needs. */
static void client_update(struct wui_tk_yasl_dbg_client *c)
{
    if (client_done(c)) {
        client_close(c);
    } else {
        client_watch_sync(c);
    }
}

static void client_process(struct wui_tk_yasl_dbg_client *c)
{
    while (!c->waiting && !c->dead) {
        char *nl = c->in_len ? memchr(c->in, '\n', c->in_len) : NULL;
        if (!nl) {
            break;
        }
        size_t used = (size_t)(nl - c->in) + 1;
        char *line = malloc(used);
        if (line) {
            memcpy(line, c->in, used - 1);
            line[used - 1] = '\0';
        }
        if (c->in_len > used) {
            memmove(c->in, c->in + used, c->in_len - used);
        }
        c->in_len -= used;
        if (!line) {
            c->dead = true;
            break;
        }
        size_t len = strlen(line);
        if (len && line[len - 1] == '\r') {
            line[len - 1] = '\0';
        }
        wui_tk_yasl_dbg_run_line(c, line);
        free(line);
    }
}

/* Reads the input that the socket holds now and runs each complete line.
 * Returns false on a read error. EOF sets read_closed and returns true, so
 * the client keeps its replies. */
static bool client_read(struct wui_tk_yasl_dbg_client *c)
{
    for (;;) {
        if (c->in_len == c->in_cap) {
            if (c->in_cap >= DBG_MAX_IN_BUF) {
                return false;
            }
            size_t cap = c->in_cap ? c->in_cap * 2u : 4096u;
            if (cap > DBG_MAX_IN_BUF) {
                cap = DBG_MAX_IN_BUF;
            }
            char *grown = realloc(c->in, cap);
            if (!grown) {
                return false;
            }
            c->in = grown;
            c->in_cap = cap;
        }
        ssize_t n = recv(c->fd, c->in + c->in_len, c->in_cap - c->in_len, 0);
        if (n > 0) {
            c->in_len += (size_t)n;
            client_process(c);
            continue;
        }
        if (n == 0) {
            c->read_closed = true;
            return true;
        }
        if (errno == EINTR) {
            continue;
        }
        return errno == EAGAIN || errno == EWOULDBLOCK;
    }
}

/* Handles poll events. Output goes out on POLLOUT. Input is read until EOF.
 * A poll error or a read error closes the client at once. */
static void client_ready(void *ud, int fd, short revents)
{
    (void)fd;
    struct wui_tk_yasl_dbg_client *c = ud;
    if (revents & (POLLERR | POLLNVAL)) {
        c->dead = true;
    }
    if (revents & POLLOUT) {
        client_flush(c);
    }
    if (!c->dead && !c->read_closed && (revents & (POLLIN | POLLHUP)) &&
        !client_read(c)) {
        c->dead = true;
    }
    client_update(c);
}

static bool peer_is_owner(int fd)
{
#ifdef SO_PEERCRED
    struct ucred cred;
    socklen_t len = sizeof(cred);
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0 &&
           cred.uid == getuid();
#else
    uid_t uid;
    gid_t gid;
    return getpeereid(fd, &uid, &gid) == 0 && uid == getuid();
#endif
}

static void listen_ready(void *ud, int fd, short revents)
{
    (void)revents;
    (void)ud;
    for (;;) {
#ifdef __linux__
        int cfd = accept4(fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
#else
        int cfd = accept(fd, NULL, NULL);
#endif
        if (cfd < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
#ifndef __linux__
        int flags = fcntl(cfd, F_GETFL);
        if (fcntl(cfd, F_SETFD, FD_CLOEXEC) < 0 ||
            flags < 0 ||
            fcntl(cfd, F_SETFL, flags | O_NONBLOCK) < 0) {
            close(cfd);
            continue;
        }
#endif
#ifdef SO_NOSIGPIPE
        int nosigpipe = 1;
        (void)setsockopt(cfd, SOL_SOCKET, SO_NOSIGPIPE, &nosigpipe, sizeof(nosigpipe));
#endif
        if (!peer_is_owner(cfd)) {
            close(cfd);
            continue;
        }
        struct wui_tk_yasl_dbg_client *c = calloc(1, sizeof(*c));
        if (!c) {
            close(cfd);
            continue;
        }
        c->fd = cfd;
        c->watch = yasl_loop_add_fd(srv.loop, cfd, POLLIN, client_ready, c);
        if (c->watch < 0) {
            close(cfd);
            free(c);
            continue;
        }
        c->next = srv.clients;
        srv.clients = c;
    }
}

static int unix_socket(bool nonblock)
{
#ifdef __linux__
    int type = SOCK_STREAM | SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0);
    return socket(AF_UNIX, type, 0);
#else
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    int flags = fcntl(fd, F_GETFL);
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 ||
        (nonblock && (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0))) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
#endif
}

static bool clear_stale_socket(const char *path)
{
    struct stat st;
    if (lstat(path, &st) < 0) {
        return errno == ENOENT;
    }
    if (!S_ISSOCK(st.st_mode) || st.st_uid != getuid()) {
        return false;
    }
    int probe = unix_socket(false);
    if (probe < 0) {
        return false;
    }
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    memcpy(addr.sun_path, path, strlen(path) + 1);
    bool live = connect(probe, (struct sockaddr *)&addr, sizeof(addr)) == 0;
    close(probe);
    return !live && unlink(path) == 0;
}

char *wui_tk_yasl_debug_eval(const char *line)
{
    struct wui_tk_yasl_dbg_client c = { .fd = -1 };
    char *buf = strdup(line ? line : "");
    if (buf) {
        wui_tk_yasl_dbg_run_line(&c, buf);
    }
    free(buf);
    free(c.in);
    if (c.out && c.out_len) {
        c.out[c.out_len - 1] = '\0';
    }
    return c.out;
}

bool wui_tk_yasl_debug_server_start(
    struct yasl_loop *loop,
    wui_tk_yasl_host *host,
    const char *path)
{
    if (!loop || !host || srv.listen_fd >= 0 || !path || !*path) {
        return false;
    }
    if (strlen(path) >= sizeof(srv.path)) {
        fprintf(stderr, "[debug] socket path too long: %s\n", path);
        return false;
    }
    if (!clear_stale_socket(path)) {
        fprintf(stderr, "[debug] %s exists and is not a stale socket\n", path);
        return false;
    }
    int fd = unix_socket(true);
    if (fd < 0) {
        perror("[debug] socket");
        return false;
    }
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    memcpy(addr.sun_path, path, strlen(path) + 1);
    mode_t old_mask = umask(0177);
    int bound = bind(fd, (struct sockaddr *)&addr, sizeof(addr));
    umask(old_mask);
    if (bound < 0 || listen(fd, 8) < 0) {
        fprintf(stderr, "[debug] cannot listen on %s: %s\n", path, strerror(errno));
        close(fd);
        if (bound == 0) {
            unlink(path);
        }
        return false;
    }
    int watch = yasl_loop_add_fd(loop, fd, POLLIN, listen_ready, NULL);
    if (watch < 0) {
        close(fd);
        unlink(path);
        return false;
    }
    srv.loop = loop;
    srv.listen_fd = fd;
    srv.listen_watch = watch;
    memcpy(srv.path, path, strlen(path) + 1);
    srv.host = host;
    host->debug_capture = true;
    fprintf(stderr, "[debug] UI inspector listening on %s\n", path);
    for (int i = 0; i < host->count; i++) {
        wui_tk_yasl_dbg_redraw(host->windows[i], WUI_TK_YASL_DEBUG_MAIN);
    }
    return true;
}

void wui_tk_yasl_debug_server_stop(void)
{
    if (srv.listen_fd < 0) {
        return;
    }
    while (srv.clients) {
        client_close(srv.clients);
    }
    while (srv.n_pending) {
        pending_finish(srv.n_pending - 1);
    }
    free(srv.pending);
    if (srv.timer) {
        yasl_loop_del_timer(srv.loop, srv.timer);
    }
    if (srv.resume_timer) {
        yasl_loop_del_timer(srv.loop, srv.resume_timer);
    }
    if (srv.listen_watch >= 0) {
        yasl_loop_del_fd(srv.loop, srv.listen_watch);
    }
    close(srv.listen_fd);
    unlink(srv.path);
    if (srv.host) {
        srv.host->debug_capture = false;
    }
    srv = (struct dbg_server){ .listen_fd = -1, .listen_watch = -1 };
}
#endif
