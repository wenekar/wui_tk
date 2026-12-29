/* Linux OS platform implementation for wui_tk. */

#ifndef _GNU_SOURCE
#  define _GNU_SOURCE
#endif

#include "wui_tk/platform.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>

static char *dup_cstr(const char *s) {
    size_t len = strlen(s);
    char *copy = malloc(len + 1u);
    if (copy) {
        memcpy(copy, s, len + 1u);
    }
    return copy;
}

int wui_tk_platform_eventfd(int *wr_fd) {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (fd < 0) {
        if (wr_fd) {
            *wr_fd = -1;
        }
        return -1;
    }
    if (wr_fd) {
        *wr_fd = fd;
    }
    return fd;
}

int wui_tk_platform_exe_path(char *out, size_t n) {
    if (!out || n == 0u) {
        return -1;
    }
    ssize_t len = readlink("/proc/self/exe", out, n);
    if (len <= 0 || (size_t)len >= n) {
        return -1;
    }
    out[len] = '\0';
    return 0;
}

int wui_tk_platform_resource_dir(char *out, size_t n) {
    (void)out;
    (void)n;
    return -1;
}

bool wui_tk_platform_locale_valid(const char *loc) {
    if (!loc || !loc[0]) {
        return false;
    }
    locale_t l = newlocale(LC_CTYPE_MASK, loc, (locale_t)0);
    if (!l) {
        return false;
    }
    freelocale(l);
    return true;
}

void wui_tk_platform_locale_default(char *out, size_t n) {
    if (!out || n == 0u) {
        return;
    }
    snprintf(out, n, "en_US.UTF-8");
}

char **wui_tk_platform_locales_list(size_t *count) {
    if (!count) {
        return NULL;
    }
    *count = 0u;
    static const char *const COMMON[] = {
        "C.UTF-8", "en_US.UTF-8", "en_GB.UTF-8", "de_DE.UTF-8", "fr_FR.UTF-8",
        "es_ES.UTF-8", "it_IT.UTF-8", "pt_BR.UTF-8", "pt_PT.UTF-8", "ru_RU.UTF-8",
        "tr_TR.UTF-8", "zh_CN.UTF-8", "ja_JP.UTF-8", "ko_KR.UTF-8", "nl_NL.UTF-8",
        "pl_PL.UTF-8", "sv_SE.UTF-8", "uk_UA.UTF-8",
    };
    size_t total = sizeof(COMMON) / sizeof(COMMON[0]);
    char **out = calloc(total + 1u, sizeof(*out));
    if (!out) {
        return NULL;
    }
    for (size_t i = 0; i < total; i++) {
        out[*count] = dup_cstr(COMMON[i]);
        if (out[*count]) {
            (*count)++;
        }
    }
    return out;
}

void wui_tk_platform_close_fds_from(int first) {
    if (first < 0) {
        first = 0;
    }
    close_range((unsigned)first, ~0u, 0);
}

void wui_tk_platform_reserve_fds(void) {
    int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return;
    }
    int top = fcntl(fd, F_DUPFD_CLOEXEC, 1023);
    if (top >= 0) {
        close(top);
    }
    close(fd);
}

void wui_tk_platform_thread_interactive(void) {
}

void wui_tk_platform_open_url(const char *url) {
    if (!wui_tk_str_url_scheme_allowed(url)) {
        return;
    }
    char *const argv[] = { "xdg-open", (char *)url, NULL };
    wui_tk_proc_spawn_detached(argv);
}

static void format_notify_app_arg(char *out, size_t out_cap) {
    const wui_tk_app_identity *identity = wui_tk_app_identity_current();
    const char *start = NULL;
    size_t len = 0u;
    if (identity) {
        const char *id = identity->id;
        size_t max_len = sizeof(identity->id) - 1u;
        size_t i = 0u;
        while (i < max_len && id[i] != '\0' && (id[i] == ' ' || id[i] == '\t')) {
            i++;
        }
        size_t end = i;
        while (end < max_len && id[end] != '\0') {
            end++;
        }
        while (end > i && (id[end - 1u] == ' ' || id[end - 1u] == '\t')) {
            end--;
        }
        if (end > i) {
            start = id + i;
            len = end - i;
        }
    }
    if (!start) {
        start = "wui_tk";
        len = sizeof("wui_tk") - 1u;
    }
    snprintf(out, out_cap, "--app-name=%.*s", (int)len, start);
}

void wui_tk_platform_notify(const char *title, const char *body) {
    const char *safe_title = title ? title : "";
    const char *safe_body = body ? body : "";
    /* Use the '=' form so leading dashes in the application ID stay inside the
     * option value rather than starting another flag. */
    char app_arg[sizeof("--app-name=") + sizeof(((wui_tk_app_identity *)0)->id)];
    format_notify_app_arg(app_arg, sizeof(app_arg));

    /* Insert U+200C after '<' and '&' so notification daemons that interpret
     * body text as Pango markup display tags and entities as literal text. */
    char *escaped_alloc = NULL;
    const char *escaped_body = safe_body;
    size_t body_len = strlen(safe_body);
    size_t markup_chars = 0u;
    for (size_t i = 0u; i < body_len; i++) {
        if (safe_body[i] == '<' || safe_body[i] == '&') {
            markup_chars++;
        }
    }
    if (markup_chars > 0u) {
        if (markup_chars > (SIZE_MAX - 1u - body_len) / 3u) {
            return;
        }
        escaped_alloc = malloc(body_len + markup_chars * 3u + 1u);
        if (!escaped_alloc) {
            return;
        }
        size_t pos = 0u;
        for (size_t i = 0u; i < body_len; i++) {
            char c = safe_body[i];
            escaped_alloc[pos++] = c;
            if (c == '<' || c == '&') {
                escaped_alloc[pos++] = '\xe2';
                escaped_alloc[pos++] = '\x80';
                escaped_alloc[pos++] = '\x8c';
            }
        }
        escaped_alloc[pos] = '\0';
        escaped_body = escaped_alloc;
    }

    char *const argv[] = {
        "notify-send", app_arg, "--", (char *)safe_title, (char *)escaped_body, NULL,
    };
    wui_tk_proc_spawn_detached(argv);
    free(escaped_alloc);
}

void wui_tk_platform_bell(void) {
}

bool wui_tk_platform_prefers_high_contrast(void) {
    const char *gtk_theme = getenv("GTK_THEME");
    return (gtk_theme && strstr(gtk_theme, "HighContrast")) ||
           getenv("ACCESSIBILITY_HIGH_CONTRAST");
}

/* Minimal libdbus-1 ABI declarations matching dbus/dbus-errors.h and
 * dbus/dbus-message.h so wui_tk_base does not require libdbus headers at
 * build time. */
typedef uint32_t portal_dbus_bool_t;
typedef struct portal_dbus_connection portal_dbus_connection;
typedef struct portal_dbus_message portal_dbus_message;

typedef struct portal_dbus_error {
    const char *name;
    const char *message;
    unsigned int dummy1 : 1;
    unsigned int dummy2 : 1;
    unsigned int dummy3 : 1;
    unsigned int dummy4 : 1;
    unsigned int dummy5 : 1;
    void *padding1;
} portal_dbus_error;

typedef struct portal_dbus_message_iter {
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ > 8
    void *dummy[16];
#else
    void *dummy1;
    void *dummy2;
    uint32_t dummy3;
    int dummy4;
    int dummy5;
    int dummy6;
    int dummy7;
    int dummy8;
    int dummy9;
    int dummy10;
    int dummy11;
    int pad1;
    void *pad2;
    void *pad3;
#endif
} portal_dbus_message_iter;

enum {
    PORTAL_DBUS_FALSE = 0,
    PORTAL_DBUS_TYPE_BYTE = 'y',
    PORTAL_DBUS_TYPE_INT16 = 'n',
    PORTAL_DBUS_TYPE_UINT16 = 'q',
    PORTAL_DBUS_TYPE_INT32 = 'i',
    PORTAL_DBUS_TYPE_UINT32 = 'u',
    PORTAL_DBUS_TYPE_INT64 = 'x',
    PORTAL_DBUS_TYPE_UINT64 = 't',
    PORTAL_DBUS_TYPE_STRING = 's',
    PORTAL_DBUS_TYPE_VARIANT = 'v'
};

#define PORTAL_SETTINGS_TIMEOUT_MS 250
#define PORTAL_DBUS_ERROR_UNKNOWN_METHOD "org.freedesktop.DBus.Error.UnknownMethod"

typedef struct portal_dbus_api {
    void *lib;
    bool loaded;
    portal_dbus_bool_t (*threads_init_default)(void);
    void (*error_init)(portal_dbus_error *error);
    void (*error_free)(portal_dbus_error *error);
    portal_dbus_bool_t (*error_has_name)(const portal_dbus_error *error, const char *name);
    char *(*address_escape_value)(const char *value);
    void (*free_mem)(void *memory);
    portal_dbus_connection *(*connection_open_private)(
        const char *address,
        portal_dbus_error *error);
    void (*connection_set_exit_on_disconnect)(
        portal_dbus_connection *conn,
        portal_dbus_bool_t exit_on_disconnect);
    void (*connection_close)(portal_dbus_connection *conn);
    void (*connection_unref)(portal_dbus_connection *conn);
    portal_dbus_message *(*connection_send_with_reply_and_block)(
        portal_dbus_connection *conn,
        portal_dbus_message *msg,
        int timeout_ms,
        portal_dbus_error *error);
    portal_dbus_bool_t (*bus_register)(portal_dbus_connection *conn, portal_dbus_error *error);
    portal_dbus_message *(*message_new_method_call)(
        const char *destination,
        const char *path,
        const char *iface,
        const char *method);
    void (*message_unref)(portal_dbus_message *msg);
    void (*message_iter_init_append)(portal_dbus_message *msg, portal_dbus_message_iter *iter);
    portal_dbus_bool_t (*message_iter_append_basic)(
        portal_dbus_message_iter *iter,
        int type,
        const void *value);
    portal_dbus_bool_t (*message_iter_init)(
        portal_dbus_message *msg,
        portal_dbus_message_iter *iter);
    int (*message_iter_get_arg_type)(portal_dbus_message_iter *iter);
    void (*message_iter_recurse)(
        portal_dbus_message_iter *iter,
        portal_dbus_message_iter *sub);
    void (*message_iter_get_basic)(portal_dbus_message_iter *iter, void *value);
} portal_dbus_api;

static pthread_once_t g_portal_dbus_once = PTHREAD_ONCE_INIT;
static portal_dbus_api g_portal_dbus;

static bool portal_load_sym(void *lib, const char *name, void *dst, size_t size) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return false;
    }
    memcpy(dst, &sym, size);
    return true;
}

#define PORTAL_LOAD_DBUS_SYM(field, sym_name) \
    portal_load_sym(lib, (sym_name), &api.field, sizeof(api.field))

static void init_portal_dbus_api(void) {
    void *lib = dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) {
        lib = dlopen("libdbus-1.so", RTLD_LAZY | RTLD_LOCAL);
    }
    if (!lib) {
        return;
    }
    portal_dbus_api api = {0};
    api.lib = lib;
    bool ok =
        PORTAL_LOAD_DBUS_SYM(threads_init_default, "dbus_threads_init_default") &&
        PORTAL_LOAD_DBUS_SYM(error_init, "dbus_error_init") &&
        PORTAL_LOAD_DBUS_SYM(error_free, "dbus_error_free") &&
        PORTAL_LOAD_DBUS_SYM(error_has_name, "dbus_error_has_name") &&
        PORTAL_LOAD_DBUS_SYM(address_escape_value, "dbus_address_escape_value") &&
        PORTAL_LOAD_DBUS_SYM(free_mem, "dbus_free") &&
        PORTAL_LOAD_DBUS_SYM(connection_open_private, "dbus_connection_open_private") &&
        PORTAL_LOAD_DBUS_SYM(connection_set_exit_on_disconnect, "dbus_connection_set_exit_on_disconnect") &&
        PORTAL_LOAD_DBUS_SYM(connection_close, "dbus_connection_close") &&
        PORTAL_LOAD_DBUS_SYM(connection_unref, "dbus_connection_unref") &&
        PORTAL_LOAD_DBUS_SYM(connection_send_with_reply_and_block, "dbus_connection_send_with_reply_and_block") &&
        PORTAL_LOAD_DBUS_SYM(bus_register, "dbus_bus_register") &&
        PORTAL_LOAD_DBUS_SYM(message_new_method_call, "dbus_message_new_method_call") &&
        PORTAL_LOAD_DBUS_SYM(message_unref, "dbus_message_unref") &&
        PORTAL_LOAD_DBUS_SYM(message_iter_init_append, "dbus_message_iter_init_append") &&
        PORTAL_LOAD_DBUS_SYM(message_iter_append_basic, "dbus_message_iter_append_basic") &&
        PORTAL_LOAD_DBUS_SYM(message_iter_init, "dbus_message_iter_init") &&
        PORTAL_LOAD_DBUS_SYM(message_iter_get_arg_type, "dbus_message_iter_get_arg_type") &&
        PORTAL_LOAD_DBUS_SYM(message_iter_recurse, "dbus_message_iter_recurse") &&
        PORTAL_LOAD_DBUS_SYM(message_iter_get_basic, "dbus_message_iter_get_basic");
    if (!ok || !api.threads_init_default()) {
        dlclose(lib);
        return;
    }
    api.loaded = true;
    g_portal_dbus = api;
}

#undef PORTAL_LOAD_DBUS_SYM

static const portal_dbus_api *get_portal_dbus_api(void) {
    pthread_once(&g_portal_dbus_once, init_portal_dbus_api);
    return g_portal_dbus.loaded ? &g_portal_dbus : NULL;
}

/* Checks for a session bus address or socket before mapping libdbus so headless
 * environments skip both dlopen() and libdbus X11 autolaunch. */
static bool session_bus_available(const char **out_env, char sock[PATH_MAX]) {
    const char *env = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (env && env[0]) {
        *out_env = env;
        return true;
    }
    *out_env = NULL;
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || !runtime[0]) {
        return false;
    }
    int n = snprintf(sock, PATH_MAX, "%s/bus", runtime);
    if (n < 0 || (size_t)n >= PATH_MAX) {
        return false;
    }
    struct stat st;
    return stat(sock, &st) == 0 && S_ISSOCK(st.st_mode);
}

/* Unwraps nested D-Bus variants because Settings.Read nests one more variant
 * layer than Settings.ReadOne. */
static bool portal_iter_read_int(
    const portal_dbus_api *dbus,
    portal_dbus_message_iter *it,
    int64_t *out) {
    portal_dbus_message_iter inner[4];
    int depth = 0;
    while (dbus->message_iter_get_arg_type(it) == PORTAL_DBUS_TYPE_VARIANT && depth < 4) {
        dbus->message_iter_recurse(it, &inner[depth]);
        it = &inner[depth++];
    }
    switch (dbus->message_iter_get_arg_type(it)) {
    case PORTAL_DBUS_TYPE_STRING: {
        const char *str = NULL;
        dbus->message_iter_get_basic(it, &str);
        if (!str || !str[0]) {
            return false;
        }
        char *end = NULL;
        errno = 0;
        long long val = strtoll(str, &end, 10);
        if (errno != 0 || end == str || *end != '\0') {
            return false;
        }
        *out = (int64_t)val;
        return true;
    }
    case PORTAL_DBUS_TYPE_BYTE: {
        uint8_t v = 0u;
        dbus->message_iter_get_basic(it, &v);
        *out = (int64_t)v;
        return true;
    }
    case PORTAL_DBUS_TYPE_INT16: {
        int16_t v = 0;
        dbus->message_iter_get_basic(it, &v);
        *out = (int64_t)v;
        return true;
    }
    case PORTAL_DBUS_TYPE_UINT16: {
        uint16_t v = 0u;
        dbus->message_iter_get_basic(it, &v);
        *out = (int64_t)v;
        return true;
    }
    case PORTAL_DBUS_TYPE_INT32: {
        int32_t v = 0;
        dbus->message_iter_get_basic(it, &v);
        *out = (int64_t)v;
        return true;
    }
    case PORTAL_DBUS_TYPE_UINT32: {
        uint32_t v = 0u;
        dbus->message_iter_get_basic(it, &v);
        *out = (int64_t)v;
        return true;
    }
    case PORTAL_DBUS_TYPE_INT64: {
        int64_t v = 0;
        dbus->message_iter_get_basic(it, &v);
        *out = v;
        return true;
    }
    case PORTAL_DBUS_TYPE_UINT64: {
        uint64_t v = 0u;
        dbus->message_iter_get_basic(it, &v);
        if (v > (uint64_t)INT64_MAX) {
            return false;
        }
        *out = (int64_t)v;
        return true;
    }
    default:
        return false;
    }
}

static bool portal_settings_read_int(
    const portal_dbus_api *dbus,
    portal_dbus_connection *conn,
    const char *ns,
    const char *key,
    int64_t *out) {
    /* Settings.ReadOne requires portal Settings v2; fall back to Settings.Read
     * when an older portal responds with UnknownMethod. */
    static const char *const METHODS[2] = { "ReadOne", "Read" };
    for (size_t i = 0u; i < 2u; i++) {
        portal_dbus_message *msg = dbus->message_new_method_call(
            "org.freedesktop.portal.Desktop",
            "/org/freedesktop/portal/desktop",
            "org.freedesktop.portal.Settings",
            METHODS[i]);
        if (!msg) {
            return false;
        }
        portal_dbus_message_iter args;
        dbus->message_iter_init_append(msg, &args);
        if (!dbus->message_iter_append_basic(&args, PORTAL_DBUS_TYPE_STRING, &ns) ||
            !dbus->message_iter_append_basic(&args, PORTAL_DBUS_TYPE_STRING, &key)) {
            dbus->message_unref(msg);
            return false;
        }
        portal_dbus_error err;
        dbus->error_init(&err);
        portal_dbus_message *reply = dbus->connection_send_with_reply_and_block(
            conn, msg, PORTAL_SETTINGS_TIMEOUT_MS, &err);
        dbus->message_unref(msg);
        if (!reply) {
            bool retry = dbus->error_has_name(&err, PORTAL_DBUS_ERROR_UNKNOWN_METHOD) != 0u;
            dbus->error_free(&err);
            if (retry) {
                continue;
            }
            return false;
        }
        dbus->error_free(&err);
        portal_dbus_message_iter it;
        bool ok = dbus->message_iter_init(reply, &it) &&
                  portal_iter_read_int(dbus, &it, out);
        dbus->message_unref(reply);
        return ok;
    }
    return false;
}

uint32_t wui_tk_platform_double_click_ms(void) {
    const char *env_addr = NULL;
    char sock[PATH_MAX];
    if (!session_bus_available(&env_addr, sock)) {
        return 0u;
    }
    const portal_dbus_api *dbus = get_portal_dbus_api();
    if (!dbus) {
        return 0u;
    }
    char *addr = NULL;
    if (env_addr) {
        addr = dup_cstr(env_addr);
    } else {
        char *escaped = dbus->address_escape_value(sock);
        if (!escaped) {
            return 0u;
        }
        size_t addr_len = sizeof("unix:path=") + strlen(escaped);
        addr = malloc(addr_len);
        if (addr) {
            snprintf(addr, addr_len, "unix:path=%s", escaped);
        }
        dbus->free_mem(escaped);
    }
    if (!addr) {
        return 0u;
    }
    portal_dbus_error err;
    dbus->error_init(&err);
    portal_dbus_connection *conn = dbus->connection_open_private(addr, &err);
    free(addr);
    if (!conn) {
        dbus->error_free(&err);
        return 0u;
    }
    dbus->connection_set_exit_on_disconnect(conn, PORTAL_DBUS_FALSE);
    if (!dbus->bus_register(conn, &err)) {
        dbus->error_free(&err);
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return 0u;
    }
    dbus->error_free(&err);
    /* Prefer KDE before GNOME because kdeglobals reports user overrides while
     * the GNOME key can report a fallback default from another portal backend. */
    uint32_t result = 0u;
    int64_t ms = 0;
    if (portal_settings_read_int(
            dbus, conn, "org.kde.kdeglobals.KDE", "DoubleClickInterval", &ms) &&
        ms > 0 && ms <= 10000) {
        result = (uint32_t)ms;
    } else if (portal_settings_read_int(
                   dbus, conn, "org.gnome.desktop.peripherals.mouse", "double-click", &ms) &&
               ms > 0 && ms <= 10000) {
        result = (uint32_t)ms;
    }
    dbus->connection_close(conn);
    dbus->connection_unref(conn);
    return result;
}
