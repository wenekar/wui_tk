#include "internal.h"
#include "common/keyboard.h"
#include "keymap.h"

#include <errno.h>

#define XKB_EVDEV_OFFSET 8
#define KEYMAP_MAX_BYTES (8u * 1024 * 1024)
#define INPUT_MOD_COUNT 9

static const char *const input_mod_names[INPUT_MOD_COUNT] = {
    XKB_MOD_NAME_SHIFT, XKB_MOD_NAME_ALT, XKB_MOD_NAME_CTRL, XKB_MOD_NAME_LOGO,
    XKB_MOD_NAME_CAPS, "Hyper", "Meta", "NumLock", "ScrollLock",
};

static bool push_composition(struct wayland_surface *w, const char *text, bool active)
{
    struct yasl_private_event ev = {
        .type = YASL_PRIVATE_EVENT_COMPOSITION, .surface = &w->base,
        .composition = {
            .data = text, .len = strlen(text), .begin = -1, .end = -1, .active = active,
            .revision = w->base.text_revision, .generation = w->base.text_generation,
        },
    };
    return input_queue_push(&w->input, &ev);
}

static void keyboard_compose_show(struct seat *s, struct wayland_surface *w, uint32_t key)
{
    const char *text = yasl_linux_dead_key_mark(
        xkb_state_key_get_one_sym(s->xkb_state, key + XKB_EVDEV_OFFSET));
    if (text && push_composition(w, text, true))
        s->compose_surface = w;
}

void keyboard_text_reset(struct seat *s)
{
    struct wayland_surface *w = s->compose_surface;
    s->compose_surface = NULL;
    if (w && !w->closed) push_composition(w, "", false);
    yasl_linux_xkb_compose_reset(&s->compose);
}

void keyboard_repeat_sync(struct seat *s)
{
    if (s->repeat_fd < 0) return;
    struct itimerspec timer = {0};
    if (s->repeat_held && s->repeat_rate > 0) {
        uint64_t iv = 1000000000ull / (uint32_t)s->repeat_rate;
        uint64_t dl = (uint64_t)s->repeat_delay * 1000000ull;
        iv = iv ? iv : 1;
        dl = dl ? dl : 1;
        timer.it_value = (struct timespec){(time_t)(dl / 1000000000ull), (long)(dl % 1000000000ull)};
        timer.it_interval = (struct timespec){(time_t)(iv / 1000000000ull), (long)(iv % 1000000000ull)};
    }
    timerfd_settime(s->repeat_fd, 0, &timer, NULL);
}

void keyboard_repeat_stop(struct seat *s)
{
    if (!s->repeat_held) return;
    s->repeat_held = false;
    keyboard_repeat_sync(s);
}

static void resolve_input_mod_masks(struct seat *s)
{
    memset(s->input_mod_masks, 0, sizeof(s->input_mod_masks));
    if (!s->xkb_keymap) return;
    struct xkb_state *probe = xkb_state_new(s->xkb_keymap);
    if (!probe) return;
    for (unsigned i = 0; i < INPUT_MOD_COUNT; i++) {
        xkb_mod_index_t idx = xkb_keymap_mod_get_index(s->xkb_keymap, input_mod_names[i]);
        if (idx == XKB_MOD_INVALID || idx >= 32) continue;
        xkb_mod_mask_t bit = (xkb_mod_mask_t)1u << idx;
        xkb_state_update_mask(probe, bit, 0, 0, 0, 0, 0);
        xkb_mod_mask_t ser = xkb_state_serialize_mods(probe, XKB_STATE_MODS_EFFECTIVE);
        /* Strip the virtual modifier's own bit when libxkbcommon expands it to
         * real bits so both libxkbcommon 1.7 and 1.10+ match compositor masks
         * (for example Mod2 for NumLock) and deduplicate aliases of Mod1/Mod4. */
        xkb_mod_mask_t mapped = ser & ~bit;
        s->input_mod_masks[i] = mapped ? mapped : (ser ? ser : bit);
    }
    xkb_state_unref(probe);
    s->input_mods_ready = true;
}

/* Bit i matches the YASL_PRIVATE_MOD_* bit for input_mod_names[i]. */
int seat_modifiers(struct seat *s)
{
    if (unlikely(!s || !s->xkb_state)) return 0;
    if (!s->input_mods_ready) resolve_input_mod_masks(s);
    /* Match against the serialized effective mask directly: on libxkbcommon
     * < 1.8, xkb_state_mod_name_is_active("NumLock") stays 0 when only Mod2 is
     * locked. */
    xkb_mod_mask_t eff = xkb_state_serialize_mods(s->xkb_state, XKB_STATE_MODS_EFFECTIVE);
    unsigned mods = 0;
    xkb_mod_mask_t reported = 0;
    for (unsigned i = 0; i < INPUT_MOD_COUNT; i++) {
        xkb_mod_mask_t mask = s->input_mod_masks[i];
        if (mask && (mask & ~reported) && (eff & mask) == mask) {
            mods |= 1u << i;
            reported |= mask;
        }
    }
    return (int)mods;
}

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard,
                            uint32_t format, int32_t fd, uint32_t size)
{
    (void)keyboard;
    struct seat *s = data;
    keyboard_repeat_stop(s);
    keyboard_text_reset(s);
    s->input_mods_ready = false;
    if (fd < 0) return;
    struct stat st;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0 || size > KEYMAP_MAX_BYTES ||
        fstat(fd, &st) < 0) {
        close(fd);
        return;
    }
    /* Guard regular files against a truncated mapping that would raise SIGBUS on read. */
    if (S_ISREG(st.st_mode) && (st.st_size < 0 || (uint64_t)st.st_size < size)) {
        close(fd);
        return;
    }
    /* wayland.xml (wl_keyboard.keymap): version 7+ requires MAP_PRIVATE because MAP_SHARED can fail. */
    void *mapped = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    char *buf = NULL;
    const char *src = NULL;
    if (mapped != MAP_FAILED) {
        /* Linux keeps the mapping active after closing the descriptor. */
        close(fd);
        src = mapped;
    } else {
        buf = malloc(size);
        if (!buf) { close(fd); return; }
        size_t off = 0;
        while (off < size) {
            ssize_t n = S_ISREG(st.st_mode)
                ? pread(fd, buf + off, size - off, (off_t)off)
                : read(fd, buf + off, size - off);
            if (n > 0) off += (size_t)n;
            else if (n == 0 || errno != EINTR) break;
        }
        close(fd);
        if (off < size) { free(buf); return; }
        src = buf;
    }

    size_t len = strnlen(src, size);
    struct xkb_keymap *keymap = xkb_keymap_new_from_buffer(
        s->conn->xkb_ctx, src, len, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (mapped != MAP_FAILED) munmap(mapped, size);
    else free(buf);

    if (s->xkb_keymap) xkb_keymap_unref(s->xkb_keymap);
    if (s->xkb_state) xkb_state_unref(s->xkb_state);
    s->xkb_keymap = keymap;
    s->xkb_state = NULL;
    if (!s->xkb_keymap) return;
    s->xkb_state = xkb_state_new(s->xkb_keymap);
    s->mod_alt = xkb_keymap_mod_get_index(s->xkb_keymap, XKB_MOD_NAME_ALT);
    resolve_input_mod_masks(s);
}

static void keyboard_reset_keys(struct seat *s)
{
    keyboard_repeat_stop(s);
    keyboard_text_reset(s);
    memset(s->key_text_input, 0, sizeof(s->key_text_input));
    memset(s->key_consumed_mods, 0, sizeof(s->key_consumed_mods));
}

bool conn_keyboard_on(const struct wayland_display *c, const struct wayland_surface *w,
                      const struct seat *except)
{
    for (const struct seat *s = c->seats; s; s = s->next)
        if (s != except && s->keyboard_focus == w) return true;
    return false;
}

static void push_focus(struct wayland_surface *w, bool focused)
{
    struct yasl_private_event ev = {
        .type = YASL_PRIVATE_EVENT_FOCUS, .surface = &w->base,
        .focus = {.focused = focused},
    };
    input_queue_push(&w->input, &ev);
}

static void seat_settle_focus(struct seat *s)
{
    struct wayland_surface *w = s->focus_leaving;
    if (!w) return;
    s->focus_leaving = NULL;
    if (!conn_keyboard_on(s->conn, w, NULL)) push_focus(w, false);
}

void keyboard_settle_focus(struct wayland_display *c)
{
    for (struct seat *s = c->seats; s; s = s->next)
        if (s->focus_leaving) seat_settle_focus(s);
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard,
                           uint32_t serial, struct wl_surface *surface, struct wl_array *keys)
{
    (void)keyboard; (void)keys;
    struct seat *s = data;
    struct wayland_surface *w = surface_root(surface ? wl_surface_get_user_data(surface) : NULL);
    bool same_window = w && w == s->focus_leaving;
    if (same_window) s->focus_leaving = NULL;
    if (!w) { s->keyboard_focus = NULL; return; }
    /* The enter serial is a valid input serial for selection requests. */
    seat_note_input(s, serial);
    bool focused = conn_keyboard_on(s->conn, w, s);
    s->keyboard_focus = w;
    keyboard_reset_keys(s);
    if (!same_window && !focused) push_focus(w, true);
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard,
                           uint32_t serial, struct wl_surface *surface)
{
    (void)keyboard; (void)serial; (void)surface;
    struct seat *s = data;
    struct wayland_surface *w = s->keyboard_focus;
    s->keyboard_focus = NULL;
    if (!w) return;
    keyboard_reset_keys(s);
    seat_settle_focus(s);
    s->focus_leaving = w;
}

static uint32_t key_codepoint_at_level(struct seat *s, uint32_t key,
                                       xkb_layout_index_t layout, xkb_level_index_t level)
{
    const xkb_keysym_t *syms;
    int n = xkb_keymap_key_get_syms_by_level(s->xkb_keymap, key + XKB_EVDEV_OFFSET,
                                             layout, level, &syms);
    return n == 1 ? xkb_keysym_to_utf32(syms[0]) : 0;
}

static struct yasl_private_key_event xkb_key_event(struct seat *s, uint32_t key,
                                                   enum yasl_key_action action)
{
    uint32_t code = key + XKB_EVDEV_OFFSET;
    xkb_layout_index_t layout = xkb_state_key_get_layout(s->xkb_state, code);
    enum yasl_key name = yasl_private_key_from_evdev(key);
    if (xkb_state_key_get_one_sym(s->xkb_state, code) == XKB_KEY_ISO_Level3_Shift)
        name = YASL_KEY_ISO_LEVEL3_SHIFT;
    xkb_level_index_t level = xkb_state_key_get_level(s->xkb_state, code, layout);
    if (level == XKB_LEVEL_INVALID) level = 0;
    uint32_t codepoint;
    uint32_t shifted;
    if (yasl_private_key_is_keypad(name)) {
        /* The lock state selects the single label of a keypad key. */
        codepoint = yasl_private_key_label(key_codepoint_at_level(s, key, layout, level));
        shifted = codepoint;
    } else {
        /* AltGr selects a level pair, and Shift selects the level within that pair. */
        xkb_level_index_t base_level = level & ~(xkb_level_index_t)1;
        codepoint = yasl_private_key_label(key_codepoint_at_level(s, key, layout, base_level));
        if (!codepoint) {
            base_level = 0;
            codepoint = yasl_private_key_label(key_codepoint_at_level(s, key, layout, 0));
        }
        shifted = yasl_private_key_label(
            key_codepoint_at_level(s, key, layout, base_level | 1));
    }
    return (struct yasl_private_key_event){
        .key = name, .action = action,
        .mods = seat_modifiers(s), .native_code = key, .text_input = YASL_KEY_TEXT_NONE,
        .codepoint = codepoint, .shifted = shifted,
    };
}

struct keyboard_text {
    enum yasl_key_text input;
    uint32_t consumed_mods;
    uint64_t key_id;
    size_t len;
    char *heap;
    char local[128];
    bool text_reset, input_reset;
};

static char *keyboard_text_buf(struct keyboard_text *t, size_t len)
{
    if (len < sizeof(t->local)) return t->local;
    t->heap = malloc(len + 1);
    if (!t->heap) t->input_reset = true;
    return t->heap;
}

static void keyboard_text_begin(struct seat *s, struct wayland_surface *w, uint32_t key,
                                enum yasl_key_action action, struct keyboard_text *t)
{
    *t = (struct keyboard_text){.input = YASL_KEY_TEXT_NONE};
    uint32_t code = key + XKB_EVDEV_OFFSET;
    unsigned mods = (unsigned)seat_modifiers(s);
    if ((mods & (YASL_PRIVATE_MOD_CTRL | YASL_PRIVATE_MOD_SUPER)) ||
        ((mods & YASL_PRIVATE_MOD_ALT) &&
         !xkb_state_mod_index_is_consumed(s->xkb_state, code, s->mod_alt))) {
        t->text_reset = true;
        return;
    }
    if (!s->compose_attempted) {
        s->compose_attempted = true;
        yasl_linux_xkb_compose_init(&s->compose, s->conn->xkb_ctx);
    }
    xkb_keysym_t sym = xkb_state_key_get_one_sym(s->xkb_state, code);
    bool composed = false;
    size_t len = 0;
    if (s->compose.state && action == YASL_KEY_REPEAT) {
        /* Holding a dead key must not feed it back into compose and cancel the sequence. */
        if (yasl_linux_xkb_compose_status(&s->compose) == YASL_LINUX_COMPOSE_COMPOSING) {
            t->input = YASL_KEY_TEXT_COMPOSITION;
            return;
        }
    } else if (s->compose.state) {
        switch (yasl_linux_xkb_compose_feed(&s->compose, sym, t->local,
                                            sizeof(t->local), &len, NULL)) {
        case YASL_LINUX_COMPOSE_COMPOSING: t->input = YASL_KEY_TEXT_COMPOSITION; return;
        /* Canceling a dead key consumes the key, matching the X11 backend. */
        case YASL_LINUX_COMPOSE_CANCELLED:
            t->input = YASL_KEY_TEXT_COMPOSITION;
            t->text_reset = true;
            return;
        case YASL_LINUX_COMPOSE_COMPOSED:  composed = t->text_reset = true; break;
        default: break;
        }
    }
    char *text = t->local;
    if (composed) {
        if (len == 0) return;
        if (len >= sizeof(t->local)) {
            text = keyboard_text_buf(t, len);
            if (!text || yasl_linux_xkb_compose_utf8(&s->compose, text, len + 1) != len) return;
        }
    } else if (sym != XKB_KEY_NoSymbol) {
        len = yasl_linux_keysym_to_utf8(sym, t->local, sizeof(t->local));
        if (len == 0) return;
    } else {
        int multi_len = xkb_state_key_get_utf8(s->xkb_state, code, NULL, 0);
        if (multi_len <= 0) return;
        len = (size_t)multi_len;
        text = keyboard_text_buf(t, len);
        if (!text || xkb_state_key_get_utf8(s->xkb_state, code, text, len + 1) < 0) return;
    }
    /* Control characters belong to key events rather than text insertion. */
    if ((unsigned char)text[0] < 0x20 || text[0] == 0x7f) return;
    t->input = YASL_KEY_TEXT_COMMIT;
    t->len = len;
    t->consumed_mods = mods & (YASL_PRIVATE_MOD_ALT | YASL_PRIVATE_MOD_CTRL |
                               YASL_PRIVATE_MOD_SUPER);
    if (++w->text_key_id == 0) ++w->text_key_id;
    t->key_id = w->text_key_id;
}

static void keyboard_text_emit(struct seat *s, struct wayland_surface *w, uint32_t key,
                               enum yasl_key_action action, struct keyboard_text *t,
                               uint64_t time_ns)
{
    if (t->input_reset) {
        struct yasl_private_event ev = {.type = YASL_PRIVATE_EVENT_INPUT_RESET,
                                        .surface = &w->base, .time_ns = time_ns};
        input_queue_push(&w->input, &ev);
        return;
    }
    if (t->input == YASL_KEY_TEXT_COMPOSITION) {
        if (t->text_reset) keyboard_text_reset(s);
        else if (action != YASL_KEY_REPEAT) keyboard_compose_show(s, w, key);
        return;
    }
    if (t->input == YASL_KEY_TEXT_COMMIT) {
        struct yasl_private_event ev = {
            .type = YASL_PRIVATE_EVENT_TEXT, .surface = &w->base, .time_ns = time_ns,
            .text = {.data = t->heap ? t->heap : t->local, .len = t->len, .text_key_id = t->key_id},
        };
        input_queue_push(&w->input, &ev);
    }
    if (t->text_reset) keyboard_text_reset(s);
}

static bool keyboard_dispatch_key(struct seat *s, struct wayland_surface *w, uint32_t key,
                                  enum yasl_key_action action, uint64_t time_ns)
{
    if (!s->xkb_state) return false;
    struct yasl_private_key_event k = xkb_key_event(s, key, action);
    struct keyboard_text text = {0};
    if (key < KEY_CNT) {
        if (action == YASL_KEY_RELEASE) {
            if (s->key_text_input[key] != YASL_KEY_TEXT_UNSPECIFIED)
                k.text_input = s->key_text_input[key];
            k.consumed_mods = s->key_consumed_mods[key];
            s->key_text_input[key] = YASL_KEY_TEXT_UNSPECIFIED;
            s->key_consumed_mods[key] = 0;
        } else {
            keyboard_text_begin(s, w, key, action, &text);
            k.text_input = s->key_text_input[key] = text.input;
            k.consumed_mods = s->key_consumed_mods[key] = text.consumed_mods;
            k.text_id = text.key_id;
        }
    }
    struct yasl_private_event ev = {
        .type = YASL_PRIVATE_EVENT_KEY, .surface = &w->base, .key = k, .time_ns = time_ns,
    };
    bool pushed = input_queue_push(&w->input, &ev);
    if (!pushed) keyboard_text_reset(s);
    else if (action != YASL_KEY_RELEASE) keyboard_text_emit(s, w, key, action, &text, time_ns);
    free(text.heap);
    return pushed && action != YASL_KEY_RELEASE;
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard,
                         uint32_t serial, uint32_t time, uint32_t key, uint32_t state)
{
    (void)keyboard;
    struct seat *s = data;
    struct wayland_surface *w = s->keyboard_focus;
    if (!w) return;
    uint64_t time_ns = seat_time_ms_to_ns(s, time);
    seat_note_input(s, serial);
    if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        if (s->repeat_held && key == s->repeat_key) keyboard_repeat_stop(s);
        keyboard_dispatch_key(s, w, key, YASL_KEY_RELEASE, time_ns);
        return;
    }
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) return;
    s->grab_serial = serial;
    if (!s->xkb_keymap) return;
    bool repeatable = xkb_keymap_key_repeats(s->xkb_keymap, key + XKB_EVDEV_OFFSET);
    if (repeatable) keyboard_repeat_stop(s);
    if (keyboard_dispatch_key(s, w, key, YASL_KEY_PRESS, time_ns) && repeatable) {
        s->repeat_key = key;
        s->repeat_held = true;
        s->repeat_started_ns = yasl_private_loop_now_ns();
        keyboard_repeat_sync(s);
    }
}

static void keyboard_repeat_ready(void *data, int fd, short revents)
{
    struct seat *s = data;
    uint64_t count;
    if (!(revents & POLLIN) || read(fd, &count, sizeof(count)) != sizeof(count)) return;
    struct wayland_surface *w = s->keyboard_focus;
    if (!w) { keyboard_repeat_stop(s); return; }
    if (count > 32) count = 32;
    while (count-- && s->repeat_held && s->repeat_rate > 0) {
        /* Repeats have no compositor timestamp, so stamp the loop clock instead of mixing 32-bit wire times. */
        if (!keyboard_dispatch_key(s, w, s->repeat_key, YASL_KEY_REPEAT,
                                   yasl_private_loop_now_ns()))
            keyboard_repeat_stop(s);
    }
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                               uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group)
{
    (void)keyboard; (void)serial;
    struct seat *s = data;
    if (s->xkb_state)
        xkb_state_update_mask(s->xkb_state, depressed, latched, locked, 0, 0, group);
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard, int32_t rate, int32_t delay)
{
    (void)keyboard;
    struct seat *s = data;
    s->repeat_rate = rate > 0 ? rate : 0;
    s->repeat_delay = delay > 0 ? delay : 0;
    keyboard_repeat_sync(s);
}

const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap, .enter = keyboard_enter, .leave = keyboard_leave,
    .key = keyboard_key, .modifiers = keyboard_modifiers, .repeat_info = keyboard_repeat_info,
};

int keyboard_repeat_init(struct seat *s)
{
    if (s->repeat_fd >= 0) return 0;
    int fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (fd < 0) return -1;
    int watch = yasl_loop_add_fd(s->conn->loop, fd, POLLIN, keyboard_repeat_ready, s);
    if (watch <= 0) { close(fd); return -1; }
    s->repeat_fd = fd;
    s->repeat_watch = watch;
    keyboard_repeat_sync(s);
    return 0;
}
