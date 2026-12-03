#define _GNU_SOURCE

#include "host/yasl/accessibility_internal.h"

#include <wui_tk/accessibility.h>
#include <yasl/yasl.h>

#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* -------------------------------------------------------------------------
 * Minimal D-Bus v1 wire encoder/decoder for the mock AF_UNIX session bus.
 * ------------------------------------------------------------------------- */

struct buf {
    uint8_t *data;
    size_t len, cap;
};

static void buf_grow(struct buf *b, size_t extra)
{
    if (b->len + extra <= b->cap)
        return;
    size_t cap = b->cap ? b->cap : 256u;
    while (cap < b->len + extra)
        cap *= 2u;
    uint8_t *p = realloc(b->data, cap);
    assert(p != NULL);
    b->data = p;
    b->cap = cap;
}

static void buf_put(struct buf *b, const void *src, size_t n)
{
    if (!n)
        return;
    buf_grow(b, n);
    memcpy(b->data + b->len, src, n);
    b->len += n;
}

static void buf_u8(struct buf *b, uint8_t v)
{
    buf_put(b, &v, 1u);
}

static void buf_align(struct buf *b, size_t align)
{
    size_t rem = b->len & (align - 1u);
    if (!rem)
        return;
    static const uint8_t zeros[8] = {0};
    buf_put(b, zeros, align - rem);
}

static void put_u32_at(uint8_t *p, uint32_t v, bool be)
{
    if (be) {
        p[0] = (uint8_t)((v >> 24) & 0xffu);
        p[1] = (uint8_t)((v >> 16) & 0xffu);
        p[2] = (uint8_t)((v >> 8) & 0xffu);
        p[3] = (uint8_t)(v & 0xffu);
    } else {
        p[0] = (uint8_t)(v & 0xffu);
        p[1] = (uint8_t)((v >> 8) & 0xffu);
        p[2] = (uint8_t)((v >> 16) & 0xffu);
        p[3] = (uint8_t)((v >> 24) & 0xffu);
    }
}

static uint32_t get_u32_at(const uint8_t *p, bool be)
{
    if (be)
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
               ((uint32_t)p[2] << 8) | (uint32_t)p[3];
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void buf_u32(struct buf *b, uint32_t v, bool be)
{
    buf_align(b, 4u);
    uint8_t raw[4];
    put_u32_at(raw, v, be);
    buf_put(b, raw, 4u);
}

static void buf_str(struct buf *b, const char *s, bool be)
{
    size_t n = strlen(s);
    buf_u32(b, (uint32_t)n, be);
    buf_put(b, s, n + 1u);
}

static void buf_sig(struct buf *b, const char *s)
{
    size_t n = strlen(s);
    assert(n <= 255u);
    buf_u8(b, (uint8_t)n);
    buf_put(b, s, n + 1u);
}

static void buf_hdr_str(struct buf *b, uint8_t code, char type_c,
                        const char *val, bool be)
{
    buf_align(b, 8u);
    buf_u8(b, code);
    buf_u8(b, 1u);
    buf_u8(b, (uint8_t)type_c);
    buf_u8(b, 0u);
    buf_str(b, val, be);
}

static void buf_hdr_u32(struct buf *b, uint8_t code, uint32_t val, bool be)
{
    buf_align(b, 8u);
    buf_u8(b, code);
    buf_u8(b, 1u);
    buf_u8(b, (uint8_t)'u');
    buf_u8(b, 0u);
    buf_u32(b, val, be);
}

static void buf_hdr_sig(struct buf *b, const char *sig)
{
    buf_align(b, 8u);
    buf_u8(b, 8u);
    buf_u8(b, 1u);
    buf_u8(b, (uint8_t)'g');
    buf_u8(b, 0u);
    buf_sig(b, sig);
}

static void write_all(int fd, const void *data, size_t len)
{
    const uint8_t *p = data;
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        assert(n > 0);
        off += (size_t)n;
    }
}

static bool read_exact(int fd, void *dst, size_t len)
{
    uint8_t *p = dst;
    size_t off = 0;
    while (off < len) {
        ssize_t n = recv(fd, p + off, len - off, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        off += (size_t)n;
    }
    return true;
}

static bool read_line(int fd, char *out, size_t cap)
{
    size_t len = 0;
    while (len + 1 < cap) {
        char c;
        if (!read_exact(fd, &c, 1u))
            return false;
        out[len++] = c;
        if (len >= 2 && out[len - 2] == '\r' && out[len - 1] == '\n') {
            out[len - 2] = '\0';
            return true;
        }
    }
    return false;
}

struct parsed_call {
    uint8_t flags;
    uint32_t serial;
    char path[128];
    char iface[128];
    char member[128];
    char dest[128];
    char sig[32];
    char arg0[256];
    char arg1[128];
};

static bool read_method_call(int fd, struct parsed_call *out)
{
    memset(out, 0, sizeof(*out));
    uint8_t fixed[16];
    if (!read_exact(fd, fixed, sizeof(fixed)))
        return false;
    assert(fixed[0] == 'l');
    assert(fixed[1] == 1u);
    assert(fixed[3] == 1u);
    out->flags = fixed[2];
    uint32_t body_len = get_u32_at(fixed + 4, false);
    out->serial = get_u32_at(fixed + 8, false);
    uint32_t fields_len = get_u32_at(fixed + 12, false);
    size_t body_off = (16u + fields_len + 7u) & ~(size_t)7u;
    size_t total = body_off + body_len;

    uint8_t *msg = malloc(total);
    assert(msg != NULL);
    memcpy(msg, fixed, sizeof(fixed));
    assert(read_exact(fd, msg + 16, total - 16u));

    size_t pos = 16u;
    size_t fend = 16u + fields_len;
    while (pos < fend) {
        pos = (pos + 7u) & ~(size_t)7u;
        uint8_t code = msg[pos++];
        uint8_t slen = msg[pos++];
        char tc = (char)msg[pos];
        pos += (size_t)slen + 1u;
        if (tc == 's' || tc == 'o') {
            pos = (pos + 3u) & ~(size_t)3u;
            uint32_t n = get_u32_at(msg + pos, false);
            pos += 4u;
            const char *s = (const char *)(msg + pos);
            assert(msg[pos + n] == '\0');
            if (code == 1)
                snprintf(out->path, sizeof(out->path), "%.*s", (int)n, s);
            else if (code == 2)
                snprintf(out->iface, sizeof(out->iface), "%.*s", (int)n, s);
            else if (code == 3)
                snprintf(out->member, sizeof(out->member), "%.*s", (int)n, s);
            else if (code == 6)
                snprintf(out->dest, sizeof(out->dest), "%.*s", (int)n, s);
            pos += (size_t)n + 1u;
        } else if (tc == 'g') {
            uint8_t n = msg[pos++];
            const char *s = (const char *)(msg + pos);
            assert(msg[pos + n] == '\0');
            if (code == 8)
                snprintf(out->sig, sizeof(out->sig), "%.*s", (int)n, s);
            pos += (size_t)n + 1u;
        } else {
            assert(0 && "unexpected header field type");
        }
    }

    pos = body_off;
    if (strcmp(out->sig, "s") == 0 || strcmp(out->sig, "ss") == 0) {
        pos = (pos + 3u) & ~(size_t)3u;
        uint32_t n = get_u32_at(msg + pos, false);
        pos += 4u;
        assert(msg[pos + n] == '\0');
        snprintf(out->arg0, sizeof(out->arg0), "%.*s", (int)n,
                 (const char *)(msg + pos));
        pos += (size_t)n + 1u;
    }
    if (strcmp(out->sig, "ss") == 0) {
        pos = (pos + 3u) & ~(size_t)3u;
        uint32_t n = get_u32_at(msg + pos, false);
        pos += 4u;
        assert(msg[pos + n] == '\0');
        snprintf(out->arg1, sizeof(out->arg1), "%.*s", (int)n,
                 (const char *)(msg + pos));
    }

    free(msg);
    return true;
}

static void send_reply_string(int fd, uint32_t reply_serial, uint32_t serial,
                              const char *str, bool be)
{
    struct buf b = {0};
    buf_u8(&b, (uint8_t)(be ? 'B' : 'l'));
    buf_u8(&b, 2u); /* METHOD_RETURN */
    buf_u8(&b, 0u);
    buf_u8(&b, 1u);
    buf_u32(&b, 0u, be);
    buf_u32(&b, serial, be);
    buf_u32(&b, 0u, be);
    buf_hdr_u32(&b, 5u, reply_serial, be);
    buf_hdr_sig(&b, "s");
    put_u32_at(b.data + 12, (uint32_t)(b.len - 16u), be);
    buf_align(&b, 8u);
    size_t body_start = b.len;
    buf_str(&b, str, be);
    put_u32_at(b.data + 4, (uint32_t)(b.len - body_start), be);
    write_all(fd, b.data, b.len);
    free(b.data);
}

static void send_reply_empty(int fd, uint32_t reply_serial, uint32_t serial)
{
    struct buf b = {0};
    buf_u8(&b, (uint8_t)'l');
    buf_u8(&b, 2u);
    buf_u8(&b, 0u);
    buf_u8(&b, 1u);
    buf_u32(&b, 0u, false);
    buf_u32(&b, serial, false);
    buf_u32(&b, 0u, false);
    buf_hdr_u32(&b, 5u, reply_serial, false);
    put_u32_at(b.data + 12, (uint32_t)(b.len - 16u), false);
    buf_align(&b, 8u);
    write_all(fd, b.data, b.len);
    free(b.data);
}

static void send_reply_variant_bool(int fd, uint32_t reply_serial,
                                    uint32_t serial, bool value, bool be)
{
    struct buf b = {0};
    buf_u8(&b, (uint8_t)(be ? 'B' : 'l'));
    buf_u8(&b, 2u);
    buf_u8(&b, 0u);
    buf_u8(&b, 1u);
    buf_u32(&b, 0u, be);
    buf_u32(&b, serial, be);
    buf_u32(&b, 0u, be);
    buf_hdr_u32(&b, 5u, reply_serial, be);
    buf_hdr_sig(&b, "v");
    put_u32_at(b.data + 12, (uint32_t)(b.len - 16u), be);
    buf_align(&b, 8u);
    size_t body_start = b.len;
    buf_sig(&b, "b");
    buf_u32(&b, value ? 1u : 0u, be);
    put_u32_at(b.data + 4, (uint32_t)(b.len - body_start), be);
    write_all(fd, b.data, b.len);
    free(b.data);
}

static void send_reply_error(int fd, uint32_t reply_serial, uint32_t serial,
                             const char *err_name, const char *err_msg)
{
    struct buf b = {0};
    buf_u8(&b, (uint8_t)'l');
    buf_u8(&b, 3u); /* ERROR */
    buf_u8(&b, 0u);
    buf_u8(&b, 1u);
    buf_u32(&b, 0u, false);
    buf_u32(&b, serial, false);
    buf_u32(&b, 0u, false);
    buf_hdr_str(&b, 4u, 's', err_name, false);
    buf_hdr_u32(&b, 5u, reply_serial, false);
    buf_hdr_sig(&b, "s");
    put_u32_at(b.data + 12, (uint32_t)(b.len - 16u), false);
    buf_align(&b, 8u);
    size_t body_start = b.len;
    buf_str(&b, err_msg, false);
    put_u32_at(b.data + 4, (uint32_t)(b.len - body_start), false);
    write_all(fd, b.data, b.len);
    free(b.data);
}

/* Sends PropertiesChanged with non-boolean variant entries before
 * ScreenReaderEnabled so the test verifies skipping arbitrary D-Bus types. */
static void send_props_changed_rich(int fd, uint32_t serial,
                                    bool screen_reader_val, bool include_extras,
                                    bool be)
{
    struct buf b = {0};
    buf_u8(&b, (uint8_t)(be ? 'B' : 'l'));
    buf_u8(&b, 4u); /* SIGNAL */
    buf_u8(&b, 0u);
    buf_u8(&b, 1u);
    buf_u32(&b, 0u, be);
    buf_u32(&b, serial, be);
    buf_u32(&b, 0u, be);
    buf_hdr_str(&b, 1u, 'o', "/org/a11y/bus", be);
    buf_hdr_str(&b, 2u, 's', "org.freedesktop.DBus.Properties", be);
    buf_hdr_str(&b, 3u, 's', "PropertiesChanged", be);
    buf_hdr_sig(&b, "sa{sv}as");
    put_u32_at(b.data + 12, (uint32_t)(b.len - 16u), be);
    buf_align(&b, 8u);
    size_t body_start = b.len;

    buf_str(&b, "org.a11y.Status", be);

    buf_align(&b, 4u);
    size_t dict_len_off = b.len;
    buf_u32(&b, 0u, be);
    buf_align(&b, 8u);
    size_t dict_start = b.len;

    if (include_extras) {
        /* "Extra": variant u32(42) */
        buf_align(&b, 8u);
        buf_str(&b, "Extra", be);
        buf_sig(&b, "u");
        buf_u32(&b, 42u, be);

        /* "Str": variant string("abc") */
        buf_align(&b, 8u);
        buf_str(&b, "Str", be);
        buf_sig(&b, "s");
        buf_str(&b, "abc", be);

        /* "EmptyU64": variant empty array of uint64 (requires 8-byte pad) */
        buf_align(&b, 8u);
        buf_str(&b, "EmptyU64", be);
        buf_sig(&b, "at");
        buf_u32(&b, 0u, be);
        buf_align(&b, 8u);

        /* "Pair": variant struct (su) */
        buf_align(&b, 8u);
        buf_str(&b, "Pair", be);
        buf_sig(&b, "(su)");
        buf_align(&b, 8u);
        buf_str(&b, "ok", be);
        buf_u32(&b, 7u, be);

        /* "Nested": variant containing variant string */
        buf_align(&b, 8u);
        buf_str(&b, "Nested", be);
        buf_sig(&b, "v");
        buf_sig(&b, "s");
        buf_str(&b, "deep", be);
    }

    /* "ScreenReaderEnabled": variant bool */
    buf_align(&b, 8u);
    buf_str(&b, "ScreenReaderEnabled", be);
    buf_sig(&b, "b");
    buf_u32(&b, screen_reader_val ? 1u : 0u, be);

    put_u32_at(b.data + dict_len_off, (uint32_t)(b.len - dict_start), be);

    /* invalidated_properties: empty as */
    buf_u32(&b, 0u, be);

    put_u32_at(b.data + 4, (uint32_t)(b.len - body_start), be);
    write_all(fd, b.data, b.len);
    free(b.data);
}

/* -------------------------------------------------------------------------
 * /proc/self/maps inspection helper.
 * ------------------------------------------------------------------------- */

static bool maps_contains(const char *needle)
{
    FILE *f = fopen("/proc/self/maps", "r");
    assert(f != NULL);
    char line[1024];
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, needle)) {
            found = true;
            break;
        }
    }
    fclose(f);
    return found;
}

static void assert_zero_unwanted_libs(bool expect_accesskit_loaded)
{
    assert(!maps_contains("libdbus-1"));
    assert(!maps_contains("libsystemd"));
#ifdef WUI_TK_TEST_ACCESSKIT_DLOPEN
    if (expect_accesskit_loaded) {
        assert(maps_contains("libaccesskit-c"));
    } else {
        assert(!maps_contains("libaccesskit-c"));
        assert(dlopen("libaccesskit-c-0.23.so", RTLD_NOLOAD) == NULL);
        assert(dlopen("libaccesskit-c-0.23.so.0", RTLD_NOLOAD) == NULL);
    }
#else
    (void)expect_accesskit_loaded;
#endif
}

/* -------------------------------------------------------------------------
 * Mock AF_UNIX D-Bus server thread.
 * ------------------------------------------------------------------------- */

enum mock_mode {
    MOCK_MODE_EXPECT_NO_CONNECT = 0,
    MOCK_MODE_ERROR_REPLIES = 1,
    MOCK_MODE_TRUE_IMMEDIATE = 2,
    MOCK_MODE_FULL_LIFECYCLE = 3,
};

struct mock_server {
    int listen_fd;
    int ctrl_pipe[2];
    enum mock_mode mode;
    pthread_t thread;
    bool accepted_any;
    bool saw_hello;
    bool saw_add_match;
    bool saw_get_enabled;
    bool saw_get_screen_reader;
};

static int make_abstract_listener(const char *name)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(fd >= 0);
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    size_t n = strlen(name);
    assert(n + 1 <= sizeof(sa.sun_path));
    sa.sun_path[0] = '\0';
    memcpy(sa.sun_path + 1, name, n);
    socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
    assert(bind(fd, (const struct sockaddr *)&sa, len) == 0);
    assert(listen(fd, 8) == 0);
    return fd;
}

static void verify_sasl_handshake(int cfd)
{
    uint8_t nul = 1;
    assert(read_exact(cfd, &nul, 1u));
    assert(nul == 0u);

    char line[256];
    assert(read_line(cfd, line, sizeof(line)));

    static const char hex[] = "0123456789abcdef";
    char uid_dec[32];
    int ulen = snprintf(uid_dec, sizeof(uid_dec), "%lu",
                        (unsigned long)geteuid());
    assert(ulen > 0);
    char expected[128];
    size_t pos = (size_t)snprintf(expected, sizeof(expected), "AUTH EXTERNAL ");
    for (int i = 0; i < ulen; i++) {
        unsigned char c = (unsigned char)uid_dec[i];
        expected[pos++] = hex[c >> 4];
        expected[pos++] = hex[c & 0x0f];
    }
    expected[pos] = '\0';
    assert(strcmp(line, expected) == 0);

    static const char ok[] = "OK 0123456789abcdef0123456789abcdef\r\n";
    write_all(cfd, ok, sizeof(ok) - 1u);

    assert(read_line(cfd, line, sizeof(line)));
    assert(strcmp(line, "BEGIN") == 0);
}

static void *mock_server_main(void *arg)
{
    struct mock_server *s = arg;
    uint32_t srv_serial = 100u;

    if (s->mode == MOCK_MODE_EXPECT_NO_CONNECT) {
        struct pollfd pfds[2] = {
            { .fd = s->listen_fd, .events = POLLIN },
            { .fd = s->ctrl_pipe[0], .events = POLLIN },
        };
        int rc = poll(pfds, 2, 5000);
        assert(rc > 0);
        if (pfds[0].revents & POLLIN) {
            s->accepted_any = true;
            int cfd = accept(s->listen_fd, NULL, NULL);
            if (cfd >= 0)
                close(cfd);
        }
        return NULL;
    }

    struct pollfd wait_accept[2] = {
        { .fd = s->listen_fd, .events = POLLIN },
        { .fd = s->ctrl_pipe[0], .events = POLLIN },
    };
    int rc = poll(wait_accept, 2, 5000);
    assert(rc > 0 && (wait_accept[0].revents & POLLIN));
    int cfd = accept(s->listen_fd, NULL, NULL);
    assert(cfd >= 0);
    s->accepted_any = true;

    verify_sasl_handshake(cfd);

    /* Read initial calls: Hello(1), AddMatch(2), Get IsEnabled(3),
     * Get ScreenReaderEnabled(4), plus optional NameOwnerChanged AddMatch(5). */
    for (int i = 0; i < 4; i++) {
        struct parsed_call call;
        assert(read_method_call(cfd, &call));
        if (call.serial == 1u) {
            assert(strcmp(call.dest, "org.freedesktop.DBus") == 0);
            assert(strcmp(call.path, "/org/freedesktop/DBus") == 0);
            assert(strcmp(call.iface, "org.freedesktop.DBus") == 0);
            assert(strcmp(call.member, "Hello") == 0);
            s->saw_hello = true;
            send_reply_string(cfd, call.serial, srv_serial++, ":1.42", false);
        } else if (call.serial == 2u) {
            assert(strcmp(call.dest, "org.freedesktop.DBus") == 0);
            assert(strcmp(call.member, "AddMatch") == 0);
            assert(strstr(call.arg0, "PropertiesChanged") != NULL);
            assert(strstr(call.arg0, "org.a11y.Status") != NULL);
            s->saw_add_match = true;
            send_reply_empty(cfd, call.serial, srv_serial++);
        } else if (call.serial == 3u) {
            assert(strcmp(call.dest, "org.a11y.Bus") == 0);
            assert(strcmp(call.path, "/org/a11y/bus") == 0);
            assert(strcmp(call.iface, "org.freedesktop.DBus.Properties") == 0);
            assert(strcmp(call.member, "Get") == 0);
            assert((call.flags & 0x02u) != 0u);
            assert(strcmp(call.arg0, "org.a11y.Status") == 0);
            assert(strcmp(call.arg1, "IsEnabled") == 0);
            s->saw_get_enabled = true;
            if (s->mode == MOCK_MODE_ERROR_REPLIES) {
                send_reply_error(cfd, call.serial, srv_serial++,
                                 "org.freedesktop.DBus.Error.NameHasNoOwner",
                                 "at-spi not running");
            } else if (s->mode == MOCK_MODE_TRUE_IMMEDIATE) {
                send_reply_variant_bool(cfd, call.serial, srv_serial++,
                                        true, false);
            } else {
                send_reply_variant_bool(cfd, call.serial, srv_serial++,
                                        false, false);
            }
        } else if (call.serial == 4u) {
            assert(strcmp(call.dest, "org.a11y.Bus") == 0);
            assert(strcmp(call.path, "/org/a11y/bus") == 0);
            assert(strcmp(call.iface, "org.freedesktop.DBus.Properties") == 0);
            assert(strcmp(call.member, "Get") == 0);
            assert((call.flags & 0x02u) != 0u);
            assert(strcmp(call.arg0, "org.a11y.Status") == 0);
            assert(strcmp(call.arg1, "ScreenReaderEnabled") == 0);
            s->saw_get_screen_reader = true;
            if (s->mode == MOCK_MODE_ERROR_REPLIES) {
                send_reply_error(cfd, call.serial, srv_serial++,
                                 "org.freedesktop.DBus.Error.NameHasNoOwner",
                                 "at-spi not running");
            } else {
                /* Send this reply in big-endian ('B') to exercise both endiannesses. */
                send_reply_variant_bool(cfd, call.serial, srv_serial++,
                                        false, true);
            }
        }
    }

    /* Drive phase commands from the main thread while also rejecting any extra
     * connections from accesskit_unix's background zbus thread immediately so
     * adapter teardown never stalls waiting on our mock listener. */
    for (;;) {
        struct pollfd pfds[3] = {
            { .fd = s->ctrl_pipe[0], .events = POLLIN },
            { .fd = s->listen_fd, .events = POLLIN },
            { .fd = cfd, .events = POLLIN },
        };
        int pr = poll(pfds, 3, 5000);
        if (pr <= 0)
            break;
        if (pfds[1].revents & POLLIN) {
            int extra = accept(s->listen_fd, NULL, NULL);
            if (extra >= 0)
                close(extra);
        }
        if (pfds[2].revents & POLLIN) {
            struct parsed_call extra_call;
            if (!read_method_call(cfd, &extra_call)) {
                pfds[2].fd = -1;
            } else if (strcmp(extra_call.member, "AddMatch") == 0) {
                send_reply_empty(cfd, extra_call.serial, srv_serial++);
            }
        }
        if (pfds[0].revents & POLLIN) {
            char cmd = 0;
            ssize_t n = read(s->ctrl_pipe[0], &cmd, 1u);
            if (n <= 0 || cmd == 'Q')
                break;
            if (cmd == '1') {
                send_props_changed_rich(cfd, srv_serial++, true, true, false);
            } else if (cmd == '0') {
                /* Big-endian PropertiesChanged flipping ScreenReaderEnabled back to false. */
                send_props_changed_rich(cfd, srv_serial++, false, false, true);
            }
        }
    }

    close(cfd);
    return NULL;
}

static void mock_server_start(struct mock_server *s, const char *abs_name,
                              enum mock_mode mode)
{
    memset(s, 0, sizeof(*s));
    s->mode = mode;
    s->listen_fd = make_abstract_listener(abs_name);
    assert(pipe(s->ctrl_pipe) == 0);
    assert(pthread_create(&s->thread, NULL, mock_server_main, s) == 0);
}

static void mock_server_cmd(struct mock_server *s, char cmd)
{
    ssize_t n = write(s->ctrl_pipe[1], &cmd, 1u);
    assert(n == 1);
}

static void mock_server_stop(struct mock_server *s)
{
    mock_server_cmd(s, 'Q');
    assert(pthread_join(s->thread, NULL) == 0);
    close(s->listen_fd);
    close(s->ctrl_pipe[0]);
    close(s->ctrl_pipe[1]);
}

/* -------------------------------------------------------------------------
 * Test cases.
 * ------------------------------------------------------------------------- */

struct sink_state {
    int refresh_count;
};

static void test_action_sink(void *userdata,
                             const wui_tk_accessibility_action_request *req)
{
    struct sink_state *st = userdata;
    if (req && !req->node_id && !req->action)
        st->refresh_count++;
}

static void pump_loop_ms(yasl_loop *loop, int total_ms)
{
    for (int elapsed = 0; elapsed < total_ms; elapsed += 10)
        yasl_loop_step(loop, 10);
}

static bool wait_for_active(yasl_loop *loop,
                            wui_tk_accessibility_provider *provider,
                            bool want_active, int timeout_ms)
{
    for (int elapsed = 0; elapsed < timeout_ms; elapsed += 10) {
        if (wui_tk_accessibility_provider_is_active(provider) == want_active)
            return true;
        yasl_loop_step(loop, 10);
    }
    return wui_tk_accessibility_provider_is_active(provider) == want_active;
}

static void test_env_disabled(unsigned long pid)
{
    char abs_name[64];
    snprintf(abs_name, sizeof(abs_name), "wui_tk_a11y_test_%lu_0", pid);
    char addr[128];
    snprintf(addr, sizeof(addr), "unix:abstract=%s", abs_name);
    assert(setenv("DBUS_SESSION_BUS_ADDRESS", addr, 1) == 0);
    assert(setenv("WUI_TK_ACCESSIBILITY", "0", 1) == 0);

    struct mock_server srv;
    mock_server_start(&srv, abs_name, MOCK_MODE_EXPECT_NO_CONNECT);

    yasl_loop *loop = yasl_loop_create();
    assert(loop != NULL);
    wui_tk_yasl_accessibility_set_loop(loop);

    int dummy_surface = 0;
    struct sink_state sink = {0};
    wui_tk_accessibility_provider provider = {0};
    assert(wui_tk_accessibility_provider_attach(
        &provider, wui_tk_yasl_accessibility_provider_ops(),
        &dummy_surface, test_action_sink, &sink));

    pump_loop_ms(loop, 50);
    assert(!wui_tk_accessibility_provider_is_active(&provider));
    assert_zero_unwanted_libs(false);

    wui_tk_accessibility_provider_detach(&provider);
    mock_server_stop(&srv);
    assert(!srv.accepted_any);
    assert(yasl_loop_destroy(loop) == 0);
    unsetenv("WUI_TK_ACCESSIBILITY");
}

static void test_error_replies_and_addr_fallback(unsigned long pid)
{
    char abs_name[64];
    snprintf(abs_name, sizeof(abs_name), "wui_tk_a11y_test_%lu_err", pid);
    /* Exercise ';'-separated fallback and '%XX' unescaping ('%5f' == '_'). */
    char addr[256];
    snprintf(addr, sizeof(addr),
             "unix:path=/nonexistent/wui_tk_missing_bus;"
             "unix:guid=deadbeef,abstract=wui_tk_a11y%%5ftest_%lu_err",
             pid);
    assert(setenv("DBUS_SESSION_BUS_ADDRESS", addr, 1) == 0);
    unsetenv("WUI_TK_ACCESSIBILITY");

    struct mock_server srv;
    mock_server_start(&srv, abs_name, MOCK_MODE_ERROR_REPLIES);

    yasl_loop *loop = yasl_loop_create();
    assert(loop != NULL);
    wui_tk_yasl_accessibility_set_loop(loop);

    int dummy_surface = 0;
    struct sink_state sink = {0};
    wui_tk_accessibility_provider provider = {0};
    assert(wui_tk_accessibility_provider_attach(
        &provider, wui_tk_yasl_accessibility_provider_ops(),
        &dummy_surface, test_action_sink, &sink));

    pump_loop_ms(loop, 120);
    assert(!wui_tk_accessibility_provider_is_active(&provider));
    assert(sink.refresh_count == 0);
    assert_zero_unwanted_libs(false);

    wui_tk_accessibility_provider_detach(&provider);
    mock_server_stop(&srv);
    assert(srv.accepted_any && srv.saw_hello && srv.saw_add_match &&
           srv.saw_get_enabled && srv.saw_get_screen_reader);
    assert(yasl_loop_destroy(loop) == 0);
}

#ifdef WUI_TK_TEST_ACCESSKIT_DLOPEN
static void test_missing_sidecar_fails_gracefully(unsigned long pid)
{
    char abs_name[64];
    snprintf(abs_name, sizeof(abs_name), "wui_tk_a11y_test_%lu_missing", pid);
    char addr[128];
    snprintf(addr, sizeof(addr), "unix:abstract=%s", abs_name);
    assert(setenv("DBUS_SESSION_BUS_ADDRESS", addr, 1) == 0);
    assert(setenv("WUI_TK_ACCESSKIT_LIB",
                  "/nonexistent/libaccesskit-c-0.23.so", 1) == 0);
    unsetenv("WUI_TK_ACCESSIBILITY");

    struct mock_server srv;
    mock_server_start(&srv, abs_name, MOCK_MODE_TRUE_IMMEDIATE);

    yasl_loop *loop = yasl_loop_create();
    assert(loop != NULL);
    wui_tk_yasl_accessibility_set_loop(loop);

    int dummy_surface = 0;
    struct sink_state sink = {0};
    wui_tk_accessibility_provider provider = {0};
    assert(wui_tk_accessibility_provider_attach(
        &provider, wui_tk_yasl_accessibility_provider_ops(),
        &dummy_surface, test_action_sink, &sink));

    pump_loop_ms(loop, 120);
    assert(!wui_tk_accessibility_provider_is_active(&provider));
    assert_zero_unwanted_libs(false);

    wui_tk_accessibility_provider_detach(&provider);
    mock_server_stop(&srv);
    assert(srv.saw_get_enabled);
    assert(yasl_loop_destroy(loop) == 0);
    unsetenv("WUI_TK_ACCESSKIT_LIB");
}
#endif

static void test_full_lazy_dlopen_lifecycle(unsigned long pid)
{
    char abs_name[64];
    snprintf(abs_name, sizeof(abs_name), "wui_tk_a11y_test_%lu_full", pid);
    char addr[128];
    snprintf(addr, sizeof(addr), "unix:abstract=%s", abs_name);
    assert(setenv("DBUS_SESSION_BUS_ADDRESS", addr, 1) == 0);
    unsetenv("WUI_TK_ACCESSKIT_LIB");
    unsetenv("WUI_TK_ACCESSIBILITY");

    struct mock_server srv;
    mock_server_start(&srv, abs_name, MOCK_MODE_FULL_LIFECYCLE);

    yasl_loop *loop = yasl_loop_create();
    assert(loop != NULL);
    wui_tk_yasl_accessibility_set_loop(loop);

    int dummy_surface = 0;
    struct sink_state sink = {0};
    wui_tk_accessibility_provider provider = {0};
    assert(wui_tk_accessibility_provider_attach(
        &provider, wui_tk_yasl_accessibility_provider_ops(),
        &dummy_surface, test_action_sink, &sink));

    /* Both IsEnabled and ScreenReaderEnabled returned false: stay inactive and
     * do not map libaccesskit-c, libdbus-1, or libsystemd. */
    pump_loop_ms(loop, 120);
    assert(!wui_tk_accessibility_provider_is_active(&provider));
    assert(sink.refresh_count == 0);
    assert_zero_unwanted_libs(false);

    /* Send PropertiesChanged with extra non-boolean variants and
     * ScreenReaderEnabled=true: triggers lazy dlopen and activates adapter. */
    mock_server_cmd(&srv, '1');
    assert(wait_for_active(loop, &provider, true, 3000));
    assert(sink.refresh_count >= 1);
    assert_zero_unwanted_libs(true);

    /* Publish a snapshot through the dynamically loaded AccessKit API. */
    wui_tk_accessibility_tree tree = {0};
    assert(wui_tk_accessibility_tree_add(&tree, &(wui_tk_accessibility_node_spec){
        .id = 1u,
        .role = WUI_TK_ACCESSIBILITY_ROLE_WINDOW,
        .name = "Test Window",
        .bounds = { .x = 0, .y = 0, .width = 400, .height = 300 },
    }));
    assert(wui_tk_accessibility_tree_add(&tree, &(wui_tk_accessibility_node_spec){
        .id = 2u,
        .parent_id = 1u,
        .order = 0u,
        .role = WUI_TK_ACCESSIBILITY_ROLE_TEXT_FIELD,
        .states = WUI_TK_ACCESSIBILITY_STATE_FOCUSED,
        .actions = WUI_TK_ACCESSIBILITY_ACTION_FOCUS |
                   WUI_TK_ACCESSIBILITY_ACTION_SET_VALUE |
                   WUI_TK_ACCESSIBILITY_ACTION_SET_SELECTION,
        .name = "Editor",
        .value = "hello world",
        .caret_offset = 5u,
        .bounds = { .x = 10, .y = 10, .width = 200, .height = 30 },
    }));
    assert(wui_tk_accessibility_provider_publish_snapshot(&provider, &tree));
    wui_tk_accessibility_tree_destroy(&tree);

    /* Send PropertiesChanged flipping ScreenReaderEnabled back to false. */
    mock_server_cmd(&srv, '0');
    assert(wait_for_active(loop, &provider, false, 3000));

    wui_tk_accessibility_provider_detach(&provider);
    mock_server_stop(&srv);
    assert(srv.saw_hello && srv.saw_add_match &&
           srv.saw_get_enabled && srv.saw_get_screen_reader);
    assert(yasl_loop_destroy(loop) == 0);
}

int main(void)
{
    unsigned long pid = (unsigned long)getpid();
    /* Isolate accesskit_unix from any real desktop AT-SPI bus during tests. */
    char isolated_atspi[96];
    snprintf(isolated_atspi, sizeof(isolated_atspi),
             "unix:abstract=wui_tk_a11y_isolated_atspi_%lu", pid);
    assert(setenv("AT_SPI_BUS_ADDRESS", isolated_atspi, 1) == 0);

    test_env_disabled(pid);
    test_error_replies_and_addr_fallback(pid);
#ifdef WUI_TK_TEST_ACCESSKIT_DLOPEN
    test_missing_sidecar_fails_gracefully(pid);
#endif
    test_full_lazy_dlopen_lifecycle(pid);

    puts("PASS: yasl accessibility direct Unix-socket D-Bus and lazy AccessKit dlopen");
    return 0;
}
