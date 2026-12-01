#include "internal.h"
#include "yasl/yasl.h"

#include <errno.h>

#define IME_TEXT_MAX (256u * 1024)
#define IME_SURROUNDING_MAX 4000u

static bool is_utf8_cont(char c) { return ((unsigned char)c & 0xc0) == 0x80; }

static struct wayland_surface *ime_active_surface(struct seat *s)
{
    return s->ime_focus && s->ime_focus->base.text_input_active ? s->ime_focus : NULL;
}

static void show_preedit(struct wayland_surface *w, char *text, int begin, int end,
                         uint64_t revision, uint64_t generation)
{
    bool changed = (text || w->ime_shown) &&
                   (!text || !w->ime_shown || strcmp(text, w->ime_shown) ||
                    begin != w->ime_shown_begin || end != w->ime_shown_end ||
                    revision != w->ime_shown_revision || generation != w->ime_shown_generation);
    free(w->ime_shown);
    w->ime_shown = text;
    w->ime_shown_begin = begin; w->ime_shown_end = end;
    w->ime_shown_revision = revision; w->ime_shown_generation = generation;
    if (!changed) return;
    yasl_private_surface_notify_composition_at(&w->base, text, begin, end, revision, generation);
    wayland_surface_schedule_redraw(&w->base);
}

void ime_reset(struct wayland_surface *w)
{
    free(w->ime_preedit); free(w->ime_commit);
    w->ime_preedit = w->ime_commit = NULL;
    w->ime_delete_pending = false;
    show_preedit(w, NULL, -1, -1, w->base.text_revision, w->base.text_generation);
}

static uint32_t content_purpose(unsigned purpose)
{
    switch (purpose) {
    case YASL_TEXT_PASSWORD: return ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_PASSWORD;
    case YASL_TEXT_NUMBER:   return ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NUMBER;
    case YASL_TEXT_TERMINAL: return ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_TERMINAL;
    default:                 return ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL;
    }
}

void ime_snapshots_clear(struct seat *s)
{
    if (!s || !s->ime_snapshots) return;
    for (size_t i = 0; i < IME_SNAPSHOT_COUNT; i++)
        free(s->ime_snapshots[i].text);
    free(s->ime_snapshots);
    s->ime_snapshots = NULL;
}

static void ime_barrier_done(void *data, struct wl_callback *callback, uint32_t serial)
{
    (void)serial;
    struct seat *seat = data;
    wl_callback_destroy(callback);
    seat->ime_barrier = NULL;
    uint32_t retained = seat->ime_serial - seat->ime_barrier_serial;
    if (seat->ime_snapshots) {
        for (size_t i = 0; i < IME_SNAPSHOT_COUNT; i++) {
            struct ime_snapshot *snap = &seat->ime_snapshots[i];
            if (snap->valid && snap->serial - seat->ime_barrier_serial > retained) {
                free(snap->text);
                snap->text = NULL;
                snap->valid = false;
                snap->surrounding = false;
                snap->length = 0;
            }
        }
    }
    seat->ime_history_count = retained + 1;
    if (seat->ime_deferred && !seat->ime_wait_matching && seat->ime_focus) {
        seat->ime_deferred = false;
        wayland_surface_update_text_input(&seat->ime_focus->base);
    }
}

static const struct wl_callback_listener ime_barrier_listener = {.done = ime_barrier_done};

static void ime_record_commit(struct seat *seat, struct wayland_surface *w,
                              const char *text, size_t start, size_t length)
{
    uint32_t serial = ++seat->ime_serial;
    seat->ime_history_count++;
    if (!seat->ime_snapshots) return;
    struct ime_snapshot *snap = &seat->ime_snapshots[serial % IME_SNAPSHOT_COUNT];
    free(snap->text);
    *snap = (struct ime_snapshot){.serial = serial};
    if (!w || !w->base.text_surrounding) return;
    snap->valid = true;
    snap->surface = w;
    snap->revision = w->base.text_revision;
    snap->generation = w->base.text_generation;
    snap->begin = (uint32_t)w->base.text_begin;
    snap->end = (uint32_t)w->base.text_end;
    if (!text) return;
    if (length > 0) {
        snap->text = malloc(length + 1);
        if (!snap->text) {
            snap->valid = false;
            snap->surrounding = false;
            snap->length = 0;
            return;
        }
        memcpy(snap->text, text, length);
        snap->text[length] = '\0';
    }
    snap->surrounding = true;
    snap->offset = (uint32_t)start;
    snap->length = (uint16_t)length;
    snap->cursor = (uint16_t)(w->base.text_end - start);
}

static void ime_disable(struct seat *seat, struct zwp_text_input_v3 *ti)
{
    if (!seat->ime_enabled) return;
    zwp_text_input_v3_disable(ti);
    zwp_text_input_v3_commit(ti);
    ime_record_commit(seat, NULL, NULL, 0, 0);
    seat->ime_enabled = false;
}

bool wayland_surface_update_text_input(struct yasl_surface *s)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || !w->conn) { errno = EINVAL; return false; }
    if (!w->conn->text_input_mgr) { errno = ENOTSUP; return false; }
    struct seat *seat = w->ime_seat;
    if (!seat || !seat->text_input || seat->ime_focus != w) return true;
    if (!seat->ime_snapshots) {
        seat->ime_snapshots = calloc(IME_SNAPSHOT_COUNT, sizeof(*seat->ime_snapshots));
        if (!seat->ime_snapshots) { errno = ENOMEM; return false; }
    }
    if (!w->base.text_input_active) {
        seat->ime_wait_matching = seat->ime_deferred = false;
        ime_disable(seat, seat->text_input);
        ime_reset(w);
        return true;
    }
    if (!seat->ime_barrier && seat->ime_history_count >= IME_SNAPSHOT_COUNT - 4) {
        struct wl_callback *cb = wl_display_sync(seat->conn->wl);
        if (!cb || wl_callback_add_listener(cb, &ime_barrier_listener, seat) < 0) {
            if (cb) wl_callback_destroy(cb);
            errno = ENOMEM;
            return false;
        }
        seat->ime_barrier = cb;
        seat->ime_barrier_serial = seat->ime_serial;
    }
    /* Hold updates until the sync barrier prunes snapshots older than the ring. */
    if (seat->ime_barrier || seat->ime_wait_matching) { seat->ime_deferred = true; return true; }

    size_t selection = w->base.text_end - w->base.text_begin;
    bool send_surrounding = selection <= IME_SURROUNDING_MAX;
    if (!send_surrounding && !seat->ime_no_surrounding) ime_disable(seat, seat->text_input);
    seat->ime_no_surrounding = !send_surrounding;
    if (!seat->ime_enabled) { zwp_text_input_v3_enable(seat->text_input); seat->ime_enabled = true; }
    zwp_text_input_v3_set_content_type(seat->text_input,
            ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE, content_purpose(w->base.text_purpose));

    size_t window_start = 0, window_length = 0;
    char window[IME_SURROUNDING_MAX + 1];
    /* text-input-unstable-v3.xml (set_surrounding_text): surrounding text cannot exceed 4000 UTF-8 bytes. */
    if (send_surrounding) {
        const char *text = w->base.text_surrounding;
        size_t len = text ? w->base.text_length : 0;
        size_t cursor = text && w->base.text_end < len ? w->base.text_end : len;
        size_t anchor = text && w->base.text_begin < len ? w->base.text_begin : len;
        size_t first = cursor < anchor ? cursor : anchor, last = cursor > anchor ? cursor : anchor;
        size_t extra = (IME_SURROUNDING_MAX - (last - first)) / 2;
        size_t start = first > extra ? first - extra : 0;
        while (start < first && is_utf8_cont(text[start])) start++;
        size_t end = len - start > IME_SURROUNDING_MAX ? start + IME_SURROUNDING_MAX : len;
        while (end > last && end < len && is_utf8_cont(text[end])) end--;
        window_start = start;
        window_length = end - start;
        if (window_length) memcpy(window, text + start, window_length);
        window[window_length] = '\0';
        zwp_text_input_v3_set_surrounding_text(seat->text_input, window,
                (int32_t)(cursor - start), (int32_t)(anchor - start));
    }
    struct yasl_private_rect2i c = w->ime_caret;
    zwp_text_input_v3_set_cursor_rectangle(seat->text_input,
            yasl_scale_logical_px(c.x, w->scale_120), yasl_scale_logical_px(c.y, w->scale_120),
            yasl_scale_logical_px(c.width, w->scale_120), yasl_scale_logical_px(c.height, w->scale_120));
    zwp_text_input_v3_commit(seat->text_input);
    ime_record_commit(seat, w, send_surrounding ? window : NULL, window_start, window_length);
    return true;
}

const char *wayland_surface_ime_preedit(const struct yasl_surface *s)
{
    const struct wayland_surface *w = (const struct wayland_surface *)s;
    return w ? w->ime_shown : NULL;
}

bool wayland_surface_ime_preedit_cursor(const struct yasl_surface *s, int *begin, int *end)
{
    const struct wayland_surface *w = (const struct wayland_surface *)s;
    if (!w || !w->ime_shown || w->ime_shown_begin < 0) return false;
    *begin = w->ime_shown_begin; *end = w->ime_shown_end;
    return true;
}

void wayland_surface_set_ime_caret(struct yasl_surface *s, struct yasl_private_rect2i caret)
{
    struct wayland_surface *w = (struct wayland_surface *)s;
    if (!w || (w->ime_caret.x == caret.x && w->ime_caret.y == caret.y &&
               w->ime_caret.width == caret.width && w->ime_caret.height == caret.height))
        return;
    w->ime_caret = caret;
    wayland_surface_update_text_input(s);
}

static void text_input_enter(void *data, struct zwp_text_input_v3 *ti, struct wl_surface *surface)
{
    (void)ti;
    struct seat *s = data;
    struct wayland_surface *w = surface_root(surface ? wl_surface_get_user_data(surface) : NULL);
    s->ime_focus = w;
    if (!w) return;
    w->ime_seat = s;
    wayland_surface_update_text_input(&w->base);
}

static void text_input_leave(void *data, struct zwp_text_input_v3 *ti, struct wl_surface *surface)
{
    (void)surface;
    struct seat *s = data;
    struct wayland_surface *w = s->ime_focus;
    s->ime_focus = NULL;
    s->ime_wait_matching = s->ime_deferred = false;
    if (!w) return;
    ime_disable(s, ti);
    if (w->ime_seat == s) w->ime_seat = NULL;
    ime_reset(w);
}

/* Measure with strlen because libwayland always NUL-terminates protocol strings;
 * strnlen triggers false GCC out-of-bounds warnings on short buffers. */
static char *copy_text(const char *text)
{
    size_t len = strlen(text);
    if (len > IME_TEXT_MAX) len = IME_TEXT_MAX;
    char *copy = malloc(len + 1);
    if (!copy) return NULL;
    memcpy(copy, text, len);
    copy[len] = '\0';
    return copy;
}

static void text_input_preedit_string(void *data, struct zwp_text_input_v3 *ti,
                                      const char *text, int32_t begin, int32_t end)
{
    (void)ti;
    struct wayland_surface *w = ime_active_surface(data);
    if (!w) return;
    keyboard_text_reset(data);
    free(w->ime_preedit);
    w->ime_preedit = text ? copy_text(text) : NULL;
    int len = w->ime_preedit ? (int)strlen(w->ime_preedit) : 0;
    bool shown = begin >= 0 && end >= 0 && begin <= len && end <= len;
    if (shown && end < begin) { int32_t tmp = begin; begin = end; end = tmp; }
    w->ime_cursor_begin = shown ? begin : -1;
    w->ime_cursor_end = shown ? end : -1;
}

static void text_input_commit_string(void *data, struct zwp_text_input_v3 *ti, const char *text)
{
    (void)ti;
    struct wayland_surface *w = ime_active_surface(data);
    if (!w) return;
    keyboard_text_reset(data);
    free(w->ime_commit);
    w->ime_commit = (text && text[0]) ? copy_text(text) : NULL;
}

static void text_input_delete_surrounding_text(void *data, struct zwp_text_input_v3 *ti,
                                               uint32_t before, uint32_t after)
{
    (void)ti;
    struct wayland_surface *w = ime_active_surface(data);
    if (!w) return;
    w->ime_delete_pending = true;
    w->ime_delete_before = before;
    w->ime_delete_after = after;
}

static void ime_delete_range(const char *text, size_t length, size_t cursor, size_t offset,
                             uint32_t before, uint32_t after, size_t *out_begin, size_t *out_end)
{
    size_t begin = before > cursor ? 0 : cursor - before;
    size_t end = after > length - cursor ? length : cursor + after;
    /* Bound both scans by length because cursor can equal length. */
    while (begin && begin < length && is_utf8_cont(text[begin])) begin--;
    while (end < length && is_utf8_cont(text[end])) end++;
    *out_begin = begin + offset;
    *out_end = end + offset;
}

static void text_input_done(void *data, struct zwp_text_input_v3 *ti, uint32_t serial)
{
    (void)ti;
    struct seat *seat = data;
    struct wayland_surface *w = ime_active_surface(seat);
    if (!w) return;
    /* Compositors can omit done for cursor-only commits, so a mismatched serial must not stall later commits. */
    seat->ime_wait_matching = false;
    struct ime_snapshot *snap = NULL;
    if (seat->ime_snapshots) {
        struct ime_snapshot *cand = &seat->ime_snapshots[serial % IME_SNAPSHOT_COUNT];
        if (cand->serial == serial && cand->valid && cand->surface == w) snap = cand;
    }
    uint64_t rev = snap ? snap->revision : w->base.text_revision;
    uint64_t gen = snap ? snap->generation : w->base.text_generation;
    bool has_commit = w->ime_commit && w->ime_commit[0];
    bool edit = w->ime_delete_pending || (snap && has_commit);
    if (edit) {
        size_t begin = snap ? snap->begin : 0, end = snap ? snap->end : 0;
        if (snap && w->ime_delete_pending && snap->surrounding) {
            if (snap->text) {
                ime_delete_range(snap->text, snap->length, snap->cursor, snap->offset,
                                 w->ime_delete_before, w->ime_delete_after, &begin, &end);
            } else {
                begin = end = snap->offset;
            }
        } else if (!snap && w->base.text_surrounding) {
            size_t len = w->base.text_length;
            size_t cur = w->base.text_end > len ? len : w->base.text_end;
            ime_delete_range(w->base.text_surrounding, len, cur, 0,
                             w->ime_delete_before, w->ime_delete_after, &begin, &end);
        }
        struct yasl_private_event ev = {
            .type = YASL_PRIVATE_EVENT_TEXT_EDIT, .surface = &w->base,
            .text_edit = {
                .data = has_commit ? w->ime_commit : "",
                .len = has_commit ? strlen(w->ime_commit) : 0,
                .revision = rev, .generation = gen, .begin = begin, .end = end,
            },
        };
        input_queue_push(&w->input, &ev);
    } else if (w->ime_commit) {
        struct yasl_private_event ev = {
            .type = YASL_PRIVATE_EVENT_TEXT, .surface = &w->base,
            .text = {.data = w->ime_commit, .len = strlen(w->ime_commit)},
        };
        input_queue_push(&w->input, &ev);
    }
    w->ime_delete_pending = false;
    free(w->ime_commit); w->ime_commit = NULL;
    char *preedit = w->ime_preedit && w->ime_preedit[0] ? w->ime_preedit : NULL;
    if (!preedit) free(w->ime_preedit);
    w->ime_preedit = NULL;
    show_preedit(w, preedit, preedit ? w->ime_cursor_begin : -1,
                 preedit ? w->ime_cursor_end : -1, rev, gen);
    w->ime_cursor_begin = w->ime_cursor_end = -1;
    if (!seat->ime_barrier && seat->ime_deferred) {
        seat->ime_deferred = false;
        wayland_surface_update_text_input(&w->base);
    }
}

static void text_input_noop_action(void *d, struct zwp_text_input_v3 *ti, uint32_t a, uint32_t s)
{ (void)d; (void)ti; (void)a; (void)s; }
static void text_input_noop_lang(void *d, struct zwp_text_input_v3 *ti, const char *lang)
{ (void)d; (void)ti; (void)lang; }
static void text_input_noop_hint(void *d, struct zwp_text_input_v3 *ti, uint32_t s, uint32_t e, uint32_t h)
{ (void)d; (void)ti; (void)s; (void)e; (void)h; }

const struct zwp_text_input_v3_listener text_input_listener = {
    .action = text_input_noop_action, .language = text_input_noop_lang,
    .preedit_hint = text_input_noop_hint, .enter = text_input_enter, .leave = text_input_leave,
    .preedit_string = text_input_preedit_string, .commit_string = text_input_commit_string,
    .delete_surrounding_text = text_input_delete_surrounding_text, .done = text_input_done,
};
