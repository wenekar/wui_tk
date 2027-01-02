#include "internal.h"
#include "common/utf8.h"
#include <errno.h>
#include <signal.h>

/* Match the X11 paste limit; drops allow more bytes for image payloads. */
#define CLIPBOARD_TEXT_MAX (16u * 1024 * 1024)
#define CLIPBOARD_DROP_MAX (64u * 1024 * 1024)
#define CLIPBOARD_TRANSFER_TIMEOUT_NS (30ull * 1000000000ull)

enum sel_kind { SEL_CLIPBOARD = 0, SEL_PRIMARY = 1 };

struct offer {
    struct offer *next;
    void *proxy;
    char *mime, **mimes;
    const char *picked;
    size_t mime_count, mime_capacity;
    bool primary, tab;
};

struct sel_slot {
    struct offer *selection, *pending;
    void *device, *source;
    char *text;
};

struct transfer {
    struct transfer *next; struct clipboard *owner;
    struct offer *drop; struct wl_surface *drop_surface;
    int fd, id;
    yasl_private_timer_id timeout;
    char *text;
    size_t len, offset, capacity, limit;
    uint64_t request_id;
    struct yasl_private_vector2d drop_pos;
    char drop_mime[YASL_PRIVATE_DROP_MIME_MAX];
    bool sending, raw, paste, cancelled;
};

struct clipboard {
    struct wl_display *display;
    struct wl_data_device_manager *manager;
    struct zwp_primary_selection_device_manager_v1 *primary_manager;
    struct wl_seat *seat;
    struct yasl_loop *loop;
    struct sel_slot slot[2];
    struct offer *drag_offer;
    struct transfer *transfers;
    clipboard_receive_fn receive; clipboard_drag_fn drag; clipboard_drop_fn drop;
    void *ud, *drag_ud, *drop_ud;
    wl_fixed_t drag_x, drag_y;
    struct wl_surface *drag_surface;
};

const char *clipboard_drag_mime(void)
{
    static char mime[64];
    if (!mime[0]) snprintf(mime, sizeof(mime), "application/x-yasl-tab;pid=%ld", (long)getpid());
    return mime;
}

static void offer_free(struct offer *o)
{
    if (!o) return;
    if (o->primary) zwp_primary_selection_offer_v1_destroy(o->proxy);
    else wl_data_offer_destroy(o->proxy);
    for (size_t i = 0; i < o->mime_count; i++) free(o->mimes[i]);
    free(o->mimes); free(o->mime); free(o);
}

static void notify_hover(struct clipboard *c, struct offer *o, bool leaving)
{
    if (!o || !o->picked) return;
    double x = wl_fixed_to_double(c->drag_x), y = wl_fixed_to_double(c->drag_y);
    if (o->tab && c->drag)
        c->drag(leaving ? YASL_PRIVATE_DRAG_LEAVE : YASL_PRIVATE_DRAG_OVER, c->drag_surface, x, y, c->drag_ud);
    else if (!o->tab && c->drop && c->drag_surface)
        c->drop(leaving ? YASL_PRIVATE_DROP_LEAVE : YASL_PRIVATE_DROP_OVER,
                c->drag_surface, x, y, leaving ? NULL : o->picked, c->drop_ud);
}

static void transfer_end(struct transfer *t, bool complete)
{
    /* Unlink and tear down before notifying so re-entrant surface destruction cannot double-free the transfer. */
    struct clipboard *owner = t->owner;
    struct transfer **p = &owner->transfers;
    while (*p && *p != t) p = &(*p)->next;
    if (*p) *p = t->next;
    yasl_loop_del_fd(owner->loop, t->id);
    if (t->timeout) yasl_loop_del_timer(owner->loop, t->timeout);
    close(t->fd);
    if (t->drop) {
        if (complete && wl_data_offer_get_version(t->drop->proxy) >= WL_DATA_OFFER_FINISH_SINCE_VERSION)
            wl_data_offer_finish(t->drop->proxy);
        offer_free(t->drop);
        wl_display_flush(owner->display);
    }
    if (owner->receive && !t->cancelled && ((!t->sending && complete) || (t->paste && !complete)))
        owner->receive(complete ? (t->text ? t->text : "") : NULL, complete ? t->len : 0,
                       t->drop_mime[0] ? t->drop_mime : NULL, t->drop_surface, t->drop_pos,
                       t->request_id, complete ? YASL_PRIVATE_TRANSFER_OK : YASL_PRIVATE_TRANSFER_FAILED,
                       owner->ud);
    free(t->text); free(t);
}
static uint64_t transfer_timeout(void *ud, yasl_private_timer_id id, uint64_t interval)
{ (void)interval; struct transfer *t = ud; if (t->timeout == id) { t->timeout = 0; transfer_end(t, false); } return 0; }

/* Block and drain SIGPIPE per write because a peer can close the pipe after poll reports writable. */
static ssize_t write_without_sigpipe(int fd, const void *data, size_t len)
{
    sigset_t blocked, old, pending;
    sigemptyset(&blocked); sigaddset(&blocked, SIGPIPE);
    int err = pthread_sigmask(SIG_BLOCK, &blocked, &old);
    if (err) { errno = err; return -1; }
    ssize_t n = -1;
    if (sigpending(&pending) == 0) {
        bool had = sigismember(&pending, SIGPIPE) == 1;
        n = write(fd, data, len); err = errno;
        if (n < 0 && err == EPIPE && !had)
            while (sigtimedwait(&blocked, NULL, &(struct timespec){0}) < 0 && errno == EINTR) {}
    } else { err = errno; }
    pthread_sigmask(SIG_SETMASK, &old, NULL); errno = err;
    return n;
}

static void transfer_io(void *ud, int fd, short events)
{
    struct transfer *t = ud;
    if (events & (POLLERR | POLLNVAL)) { transfer_end(t, false); return; }
    if (t->sending) {
        ssize_t n = write_without_sigpipe(fd, t->text + t->offset, t->len - t->offset);
        if (n > 0) t->offset += (size_t)n;
        if (t->offset == t->len || n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR))
            transfer_end(t, false);
        return;
    }
    if (t->capacity - t->len < 4096) {
        /* Reserve one extra byte so an oversized transfer reads past limit. */
        size_t cap = t->capacity ? t->capacity * 2 : 8192;
        if (cap > t->limit + 1) cap = t->limit + 1;
        char *text = cap > t->len ? realloc(t->text, cap) : NULL;
        if (!text) { transfer_end(t, false); return; }
        t->text = text; t->capacity = cap;
    }
    ssize_t n = read(fd, t->text + t->len, t->capacity - t->len);
    if (n > 0) { t->len += (size_t)n; if (t->len > t->limit) transfer_end(t, false); }
    else if (n == 0) transfer_end(t, t->raw || yasl_private_utf8_validate(t->text, t->len));
    else if (errno != EAGAIN && errno != EINTR) transfer_end(t, false);
}

static struct transfer *start_transfer(struct clipboard *c, int fd, bool sending, const char *send_text)
{
    struct transfer *t = calloc(1, sizeof(*t));
    if (!t) { close(fd); return NULL; }
    *t = (struct transfer){.owner = c, .fd = fd, .sending = sending, .limit = CLIPBOARD_TEXT_MAX};
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) goto fail;
    if (sending) {
        if (!(t->text = strdup(send_text ? send_text : ""))) goto fail;
        t->len = strlen(t->text);
    }
    if ((t->id = yasl_loop_add_fd(c->loop, fd, sending ? POLLOUT : POLLIN, transfer_io, t)) <= 0) goto fail;
    if (!(t->timeout = yasl_loop_add_timer(c->loop, CLIPBOARD_TRANSFER_TIMEOUT_NS, transfer_timeout, t))) {
        yasl_loop_del_fd(c->loop, t->id); goto fail;
    }
    t->next = c->transfers; c->transfers = t;
    return t;
fail:
    close(fd); free(t->text); free(t); return NULL;
}

static struct transfer *offer_receive(struct clipboard *c, struct offer *o, const char *mime)
{
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0) return NULL;
    if (o->primary) zwp_primary_selection_offer_v1_receive(o->proxy, mime, fds[1]);
    else wl_data_offer_receive(o->proxy, mime, fds[1]);
    close(fds[1]);
    return start_transfer(c, fds[0], false, NULL);
}

/* STRING and TEXT require Latin-1 bytes; omit them if UTF-8 cannot convert. */
static void send_text_for_target(struct clipboard *c, int fd, const char *mime, const char *text)
{
    if (!text) text = "";
    if (!mime || (strcasecmp(mime, "STRING") && strcasecmp(mime, "TEXT"))) { start_transfer(c, fd, true, text); return; }
    size_t len = 0;
    char *latin1 = yasl_private_utf8_to_latin1(text, &len);
    if (!latin1) { close(fd); return; }
    start_transfer(c, fd, true, latin1); free(latin1);
}

static void offer_record_text_mime(struct offer *o, const char *mime)
{
    static const char *const mimes[] = {
        "text/plain;charset=utf-8", "text/plain;charset=utf8", "text/plain", "UTF8_STRING", "STRING", "TEXT",
    };
    if (!mime || (o->mime && strcasecmp(mime, mimes[0]) != 0)) return;
    for (size_t i = 0; i < sizeof(mimes) / sizeof(mimes[0]); i++)
        if (!strcasecmp(mime, mimes[i])) {
            char *copy = strdup(mime);
            if (copy) { free(o->mime); o->mime = copy; }
            return;
        }
}
static void pending_prune(struct sel_slot *slot, struct offer *keep)
{
    while (slot->pending) {
        struct offer *o = slot->pending;
        slot->pending = o->next; o->next = NULL;
        if (o != keep) offer_free(o);
    }
}
static void slot_set_selection(struct clipboard *c, enum sel_kind kind, struct offer *o)
{
    struct sel_slot *slot = &c->slot[kind];
    pending_prune(slot, o);
    if (kind == SEL_CLIPBOARD && o && c->drag_offer == o) c->drag_offer = NULL;
    if (slot->selection != o) offer_free(slot->selection);
    slot->selection = o;
}
static void slot_source_cancelled(struct clipboard *c, enum sel_kind kind, void *s)
{
    if (c->slot[kind].source == s) c->slot[kind].source = NULL;
    if (kind == SEL_PRIMARY) zwp_primary_selection_source_v1_destroy(s); else wl_data_source_destroy(s);
}
static void slot_destroy_device(struct sel_slot *slot, enum sel_kind kind)
{
    if (!slot->device) return;
    if (kind == SEL_PRIMARY) zwp_primary_selection_device_v1_destroy(slot->device); else wl_data_device_destroy(slot->device);
    slot->device = NULL;
}
static void slot_reset(struct clipboard *c, enum sel_kind kind, bool free_text)
{
    struct sel_slot *slot = &c->slot[kind];
    offer_free(slot->selection); slot->selection = NULL;
    pending_prune(slot, NULL);
    if (slot->source) slot_source_cancelled(c, kind, slot->source);
    slot_destroy_device(slot, kind);
    if (free_text) { free(slot->text); slot->text = NULL; }
}

static void offer_mime(void *ud, struct wl_data_offer *p, const char *mime)
{
    (void)p;
    struct offer *o = ud;
    if (!strcmp(mime, clipboard_drag_mime())) o->tab = true;
    if (o->mime_count == o->mime_capacity && o->mime_capacity <= SIZE_MAX / (2 * sizeof(*o->mimes))) {
        size_t next = o->mime_capacity ? o->mime_capacity * 2 : 16;
        char **grown = realloc(o->mimes, next * sizeof(*o->mimes));
        if (grown) { o->mimes = grown; o->mime_capacity = next; }
    }
    char *copy = o->mime_count < o->mime_capacity ? strdup(mime) : NULL;
    if (copy) o->mimes[o->mime_count++] = copy;
    offer_record_text_mime(o, mime);
}
static void offer_source_actions(void *ud, struct wl_data_offer *p, uint32_t a) { (void)ud; (void)p; (void)a; }
static void offer_action(void *ud, struct wl_data_offer *p, uint32_t a) { (void)ud; (void)p; (void)a; }
static const struct wl_data_offer_listener offer_listener = {
    .offer = offer_mime, .source_actions = offer_source_actions, .action = offer_action,
};
static void primary_offer_mime(void *ud, struct zwp_primary_selection_offer_v1 *p, const char *mime) { (void)p; offer_record_text_mime(ud, mime); }
static const struct zwp_primary_selection_offer_v1_listener primary_offer_listener = {.offer = primary_offer_mime};

static void slot_add_offer(struct clipboard *c, enum sel_kind kind, void *proxy)
{
    bool primary = kind == SEL_PRIMARY;
    struct offer *o = calloc(1, sizeof(*o));
    if (!o) { if (primary) zwp_primary_selection_offer_v1_destroy(proxy); else wl_data_offer_destroy(proxy); return; }
    *o = (struct offer){.next = c->slot[kind].pending, .proxy = proxy, .primary = primary};
    c->slot[kind].pending = o;
    if (primary) zwp_primary_selection_offer_v1_add_listener(proxy, &primary_offer_listener, o);
    else wl_data_offer_add_listener(proxy, &offer_listener, o);
}

static void drag_offer_clear(void *ud, struct wl_data_device *dev)
{
    (void)dev;
    struct clipboard *c = ud;
    notify_hover(c, c->drag_offer, true);
    offer_free(c->drag_offer);
    c->drag_offer = NULL; c->drag_surface = NULL;
}
static void drag_motion(void *ud, struct wl_data_device *dev, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{ (void)dev; (void)time; struct clipboard *c = ud; c->drag_x = x; c->drag_y = y; notify_hover(c, c->drag_offer, false); }

static void drag_offer_enter(void *ud, struct wl_data_device *dev, uint32_t serial,
                             struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y,
                             struct wl_data_offer *proxy)
{
    struct clipboard *c = ud;
    struct sel_slot *slot = &c->slot[SEL_CLIPBOARD];
    if (!proxy) { pending_prune(slot, NULL); drag_offer_clear(c, dev); return; }
    struct offer *o = wl_data_offer_get_user_data(proxy);
    pending_prune(slot, o);
    if (slot->selection == o) slot->selection = NULL;
    if (c->drag_offer && c->drag_offer != o) offer_free(c->drag_offer);
    c->drag_offer = o;
    const char *mime = NULL;
    if (o) {
        /* Popups and closed surfaces cannot accept drags or drops; only a live toplevel root accepts them. */
        struct wayland_surface *w = surface ? wl_surface_get_user_data(surface) : NULL;
        struct wayland_surface *root = (!w || w->parent || w->popup || w->closed || w->destroyed) ? NULL : w;
        o->picked = !root ? NULL : o->tab ? clipboard_drag_mime()
            : yasl_private_surface_pick_drop_type(&root->base, (const char *const *)o->mimes, o->mime_count);
        mime = o->picked;
    }
    wl_data_offer_accept(proxy, serial, mime);
    if (o && mime && wl_data_offer_get_version(proxy) >= 3) {
        uint32_t act = o->tab ? WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE : WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
        wl_data_offer_set_actions(proxy, act, act);
    }
    c->drag_x = x; c->drag_y = y; c->drag_surface = surface;
    notify_hover(c, o, false);
}

static void drag_drop(void *ud, struct wl_data_device *dev)
{
    (void)dev;
    struct clipboard *c = ud;
    struct offer *o = c->drag_offer;
    if (!o) return;
    c->drag_offer = NULL;
    if (o->picked) {
        double x = wl_fixed_to_double(c->drag_x), y = wl_fixed_to_double(c->drag_y);
        if (o->tab) {
            if (c->drag) c->drag(YASL_PRIVATE_DRAG_DROP, c->drag_surface, x, y, c->drag_ud);
            if (wl_data_offer_get_version(o->proxy) >= WL_DATA_OFFER_FINISH_SINCE_VERSION)
                wl_data_offer_finish(o->proxy);
        } else {
            notify_hover(c, o, true);
            struct transfer *t = offer_receive(c, o, o->picked);
            if (t) {
                t->limit = CLIPBOARD_DROP_MAX;
                t->raw = strncasecmp(o->picked, "text/", 5) && strcasecmp(o->picked, "UTF8_STRING");
                snprintf(t->drop_mime, sizeof(t->drop_mime), "%s", o->picked);
                t->drop = o; o = NULL;
                t->drop_surface = c->drag_surface;
                t->drop_pos = (struct yasl_private_vector2d){.x = x, .y = y};
            }
            wl_display_flush(c->display);
        }
    }
    c->drag_surface = NULL;
    offer_free(o);
}

static void data_offer(void *ud, struct wl_data_device *d, struct wl_data_offer *p) { (void)d; slot_add_offer(ud, SEL_CLIPBOARD, p); }
static void selection(void *ud, struct wl_data_device *d, struct wl_data_offer *p) { (void)d; slot_set_selection(ud, SEL_CLIPBOARD, p ? wl_data_offer_get_user_data(p) : NULL); }
static const struct wl_data_device_listener device_listener = {
    .data_offer = data_offer, .selection = selection, .enter = drag_offer_enter,
    .leave = drag_offer_clear, .motion = drag_motion, .drop = drag_drop,
};
static void source_target(void *ud, struct wl_data_source *s, const char *m) { (void)ud; (void)s; (void)m; }
static void source_dnd_drop(void *ud, struct wl_data_source *s) { (void)ud; (void)s; }
static void source_dnd_finished(void *ud, struct wl_data_source *s) { (void)ud; (void)s; }
static void source_action(void *ud, struct wl_data_source *s, uint32_t a) { (void)ud; (void)s; (void)a; }
static void source_send(void *ud, struct wl_data_source *s, const char *m, int32_t fd) { (void)s; send_text_for_target(ud, fd, m, ((struct clipboard *)ud)->slot[SEL_CLIPBOARD].text); }
static void source_cancelled(void *ud, struct wl_data_source *s) { slot_source_cancelled(ud, SEL_CLIPBOARD, s); }
static const struct wl_data_source_listener source_listener = {
    .target = source_target, .send = source_send, .cancelled = source_cancelled,
    .dnd_drop_performed = source_dnd_drop, .dnd_finished = source_dnd_finished, .action = source_action,
};
static void primary_data_offer(void *ud, struct zwp_primary_selection_device_v1 *d, struct zwp_primary_selection_offer_v1 *p) { (void)d; slot_add_offer(ud, SEL_PRIMARY, p); }
static void primary_selection(void *ud, struct zwp_primary_selection_device_v1 *d, struct zwp_primary_selection_offer_v1 *p) { (void)d; slot_set_selection(ud, SEL_PRIMARY, p ? zwp_primary_selection_offer_v1_get_user_data(p) : NULL); }
static const struct zwp_primary_selection_device_v1_listener primary_device_listener = { .data_offer = primary_data_offer, .selection = primary_selection };
static void primary_source_send(void *ud, struct zwp_primary_selection_source_v1 *s, const char *m, int32_t fd) { (void)s; send_text_for_target(ud, fd, m, ((struct clipboard *)ud)->slot[SEL_PRIMARY].text); }
static void primary_source_cancelled(void *ud, struct zwp_primary_selection_source_v1 *s) { slot_source_cancelled(ud, SEL_PRIMARY, s); }
static const struct zwp_primary_selection_source_v1_listener primary_source_listener = { .send = primary_source_send, .cancelled = primary_source_cancelled };

static void slot_bind_device(struct clipboard *c, enum sel_kind kind)
{
    struct sel_slot *slot = &c->slot[kind];
    slot_destroy_device(slot, kind);
    if (!c->seat) return;
    if (kind == SEL_PRIMARY && c->primary_manager) {
        slot->device = zwp_primary_selection_device_manager_v1_get_device(c->primary_manager, c->seat);
        if (slot->device) zwp_primary_selection_device_v1_add_listener(slot->device, &primary_device_listener, c);
    } else if (kind == SEL_CLIPBOARD && c->manager) {
        slot->device = wl_data_device_manager_get_data_device(c->manager, c->seat);
        if (slot->device) wl_data_device_add_listener(slot->device, &device_listener, c);
    }
}

/* ISO-8859-1 (U+0000..U+00FF) encodes in UTF-8 as 0x00..0x7F or 0xC2..0xC3 followed by 0x80..0xBF. */
static bool utf8_is_latin1(const char *s)
{
    for (const unsigned char *p = (const unsigned char *)s; *p; ) {
        if (*p < 0x80) p++;
        else if ((*p == 0xc2 || *p == 0xc3) && (p[1] & 0xc0) == 0x80) p += 2;
        else return false;
    }
    return true;
}

static bool slot_copy(struct clipboard *c, enum sel_kind kind, const char *text, uint32_t serial)
{
    bool primary = kind == SEL_PRIMARY;
    if (!c || !c->slot[kind].device || (primary ? !c->primary_manager : !c->manager)) { errno = ENOTSUP; return false; }
    if (!text) { errno = EINVAL; return false; }
    if (!serial) { errno = EAGAIN; return false; }
    char *copy = strdup(text);
    if (!copy) { errno = ENOMEM; return false; }
    struct sel_slot *slot = &c->slot[kind];
    if (slot->source) slot_source_cancelled(c, kind, slot->source);
    free(slot->text); slot->text = copy;
    void *src = primary
        ? (void *)zwp_primary_selection_device_manager_v1_create_source(c->primary_manager)
        : (void *)wl_data_device_manager_create_data_source(c->manager);
    if (!src) { errno = ENOMEM; return false; }
    slot->source = src;
    static const char *const mimes[] = {"text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "STRING", "TEXT"};
    size_t n = utf8_is_latin1(copy) ? 5 : 3;
    if (primary) {
        zwp_primary_selection_source_v1_add_listener(src, &primary_source_listener, c);
        for (size_t i = 0; i < n; i++) zwp_primary_selection_source_v1_offer(src, mimes[i]);
        zwp_primary_selection_device_v1_set_selection(slot->device, src, serial);
    } else {
        wl_data_source_add_listener(src, &source_listener, c);
        for (size_t i = 0; i < n; i++) wl_data_source_offer(src, mimes[i]);
        wl_data_device_set_selection(slot->device, src, serial);
    }
    return true;
}

void clipboard_set_primary_manager(struct clipboard *c, struct zwp_primary_selection_device_manager_v1 *mgr) { if (c) { c->primary_manager = mgr; slot_bind_device(c, SEL_PRIMARY); } }
void clipboard_set_drag_handler(struct clipboard *c, clipboard_drag_fn fn, void *ud) { if (c) { c->drag = fn; c->drag_ud = ud; } }
void clipboard_set_drop_handler(struct clipboard *c, clipboard_drop_fn fn, void *ud) { if (c) { c->drop = fn; c->drop_ud = ud; } }
struct wl_data_device *clipboard_data_device(const struct clipboard *c) { return c ? c->slot[SEL_CLIPBOARD].device : NULL; }
bool clipboard_copy(struct clipboard *c, const char *text, uint32_t serial) { return slot_copy(c, SEL_CLIPBOARD, text, serial); }
bool clipboard_copy_primary(struct clipboard *c, const char *text, uint32_t serial) { return slot_copy(c, SEL_PRIMARY, text, serial); }

struct clipboard *clipboard_create(struct wl_display *display, struct wl_data_device_manager *manager,
                                   struct wl_seat *seat, struct yasl_loop *loop, clipboard_receive_fn receive, void *ud)
{
    if (!manager || !seat) return NULL;
    struct clipboard *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    *c = (struct clipboard){.display = display, .manager = manager, .seat = seat, .loop = loop, .receive = receive, .ud = ud};
    slot_bind_device(c, SEL_CLIPBOARD);
    if (!c->slot[SEL_CLIPBOARD].device) { free(c); return NULL; }
    return c;
}

bool clipboard_set_seat(struct clipboard *c, struct wl_seat *seat)
{
    if (!c || c->seat == seat) return false;
    c->seat = seat;
    drag_offer_clear(c, c->slot[SEL_CLIPBOARD].device);
    for (enum sel_kind i = SEL_CLIPBOARD; i <= SEL_PRIMARY; i++) { slot_reset(c, i, false); if (seat) slot_bind_device(c, i); }
    return true;
}

bool clipboard_request_paste(struct clipboard *c, enum yasl_private_selection selection,
                             struct wl_surface *target, uint64_t request_id)
{
    if (!c || !target || !c->receive) return false;
    struct sel_slot *slot = &c->slot[selection == YASL_PRIVATE_PRIMARY ? SEL_PRIMARY : SEL_CLIPBOARD];
    if (slot->source && slot->text) {
        /* Deliver the active local selection directly so an immediate self-paste
         * returns the new text instead of reading a stale pre-copy offer. */
        c->receive(slot->text, strlen(slot->text), NULL, target,
                   (struct yasl_private_vector2d){0}, request_id,
                   YASL_PRIVATE_TRANSFER_OK, c->ud);
        return true;
    }
    struct offer *offer = slot->selection;
    bool avail = slot->device && offer && offer->mime;
    struct transfer *t = avail ? offer_receive(c, offer, offer->mime) : NULL;
    if (!t) {
        c->receive(NULL, 0, NULL, target, (struct yasl_private_vector2d){0}, request_id,
                   avail ? YASL_PRIVATE_TRANSFER_FAILED : YASL_PRIVATE_TRANSFER_UNAVAILABLE, c->ud);
        return true;
    }
    t->drop_surface = target; t->request_id = request_id; t->paste = true;
    if (wl_display_flush(c->display) < 0 && errno != EAGAIN) transfer_end(t, false);
    return true;
}

void clipboard_forget_surface(struct clipboard *c, struct wl_surface *surface)
{
    if (!c || !surface) return;
    for (struct transfer *t = c->transfers, *next; t; t = next) {
        next = t->next;
        if (t->drop_surface == surface) { t->cancelled = true; transfer_end(t, false); }
    }
    if (c->drag_surface == surface) c->drag_surface = NULL;
}

void clipboard_destroy(struct clipboard *c)
{
    if (!c) return;
    /* Transfers start at the head. Report failed pastes in request order. */
    struct transfer *pending = c->transfers;
    c->transfers = NULL;
    while (pending) {
        struct transfer *next = pending->next;
        pending->next = c->transfers;
        c->transfers = pending;
        pending = next;
    }
    while (c->transfers) transfer_end(c->transfers, false);
    offer_free(c->drag_offer);
    for (enum sel_kind i = SEL_CLIPBOARD; i <= SEL_PRIMARY; i++) slot_reset(c, i, true);
    free(c);
}

static struct seat *display_seat(struct yasl_private_display *d)
{ struct wayland_display *c = (struct wayland_display *)d; return c ? (c->active_seat ? c->active_seat : c->seats) : NULL; }

bool wayland_display_copy_text(struct yasl_private_display *d, enum yasl_private_selection sel, const char *text)
{
    struct seat *s = display_seat(d);
    if (!text) { errno = EINVAL; return false; }
    if (!s || !s->keyboard_focus || !s->input_serial) { errno = ESTALE; return false; }
    if (!s->clipboard) { errno = ENOTSUP; return false; }
    errno = 0;
    bool ok = slot_copy(s->clipboard, sel == YASL_PRIVATE_PRIMARY ? SEL_PRIMARY : SEL_CLIPBOARD, text, s->input_serial);
    if (!ok && !errno) errno = ENOTSUP;
    return ok;
}

bool wayland_display_request_paste(struct yasl_private_display *d, enum yasl_private_selection sel,
                                   struct yasl_surface *target, uint64_t request_id)
{
    struct wayland_surface *w = (struct wayland_surface *)target;
    struct seat *s = display_seat(d);
    if (!w || w->closed || w->destroyed || !request_id) { errno = EINVAL; return false; }
    if (!s || !s->clipboard) { errno = ENOTSUP; return false; }
    errno = 0;
    if (!clipboard_request_paste(s->clipboard, sel, w->surface, request_id)) { errno = ENOMEM; return false; }
    return true;
}
