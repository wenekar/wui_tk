#define _GNU_SOURCE
#include "platform/freedesktop/dbus.h"

#if YASL_HAS_DBUS

#include <dbus/dbus.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* The portal may need activation on first use; bound how long a query blocks. */
#define PORTAL_TIMEOUT_MS 1000

#define DBUS_LIB_SYMS(X) \
    X(dbus_address_escape_value) \
    X(dbus_free) \
    X(dbus_threads_init_default) \
    X(dbus_error_init) \
    X(dbus_error_free) \
    X(dbus_error_has_name) \
    X(dbus_connection_open_private) \
    X(dbus_connection_set_exit_on_disconnect) \
    X(dbus_connection_get_is_connected) \
    X(dbus_connection_close) \
    X(dbus_connection_unref) \
    X(dbus_connection_send_with_reply_and_block) \
    X(dbus_bus_register) \
    X(dbus_message_new_method_call) \
    X(dbus_message_append_args) \
    X(dbus_message_unref) \
    X(dbus_message_iter_init) \
    X(dbus_message_iter_get_arg_type) \
    X(dbus_message_iter_recurse) \
    X(dbus_message_iter_get_basic)

struct dbus_dl_entry {
    const char *name;
    size_t offset;
};

struct dbus_dl_table {
    void *lib;
    bool tried;
    bool ready;
#define DBUS_FIELD(sym) __typeof__(sym) *fn_##sym;
    DBUS_LIB_SYMS(DBUS_FIELD)
#undef DBUS_FIELD
};

/* One private connection serves every caller. The lock serializes libdbus
 * loading and calls on the connection, along with its creation and release. */
static pthread_mutex_t bus_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct dbus_dl_table dbus_dl;
static DBusConnection *bus;

/* Call with bus_mutex held. */
static bool dbus_dl_load_locked(void)
{
    if (dbus_dl.ready) return true;
    if (dbus_dl.tried) return false;
    dbus_dl.tried = true;

#define DBUS_ENTRY(sym) { #sym, offsetof(struct dbus_dl_table, fn_##sym) },
    static const struct dbus_dl_entry entries[] = { DBUS_LIB_SYMS(DBUS_ENTRY) };
#undef DBUS_ENTRY

    void *lib = dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) return false;
    for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); i++) {
        void *sym = dlsym(lib, entries[i].name);
        if (!sym) {
            dlclose(lib);
            memset(&dbus_dl, 0, sizeof(dbus_dl));
            dbus_dl.tried = true;
            return false;
        }
        memcpy((char *)&dbus_dl + entries[i].offset, &sym, sizeof(sym));
    }
    /* Libdbus requires default thread locks before threads share the library. */
    if (!dbus_dl.fn_dbus_threads_init_default()) {
        dlclose(lib);
        memset(&dbus_dl, 0, sizeof(dbus_dl));
        dbus_dl.tried = true;
        return false;
    }
    dbus_dl.lib = lib;
    dbus_dl.ready = true;
    return true;
}

/* Returns the session bus address for the caller to free, or NULL. It skips
 * libdbus's X11 autolaunch fallback and avoids loading libdbus when no session
 * bus socket is present. Call with bus_mutex held. */
static char *session_address_locked(void)
{
    const char *env = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (env && *env) return strdup(env);
    const char *run = getenv("XDG_RUNTIME_DIR");
    if (!run || !*run) return NULL;
    char path[4096];
    struct stat st;
    if (snprintf(path, sizeof(path), "%s/bus", run) >= (int)sizeof(path) ||
        stat(path, &st) != 0 || !S_ISSOCK(st.st_mode))
        return NULL;
    if (!dbus_dl_load_locked()) return NULL;
    char *escaped = dbus_dl.fn_dbus_address_escape_value(path);
    if (!escaped) return NULL;
    char *address = NULL;
    if (asprintf(&address, "unix:path=%s", escaped) < 0) address = NULL;
    dbus_dl.fn_dbus_free(escaped);
    return address;
}

/* Call with bus_mutex held. */
static DBusConnection *session_bus_locked(void)
{
    if (bus && dbus_dl.fn_dbus_connection_get_is_connected(bus)) return bus;
    if (bus) {
        dbus_dl.fn_dbus_connection_close(bus);
        dbus_dl.fn_dbus_connection_unref(bus);
        bus = NULL;
    }
    char *address = session_address_locked();
    if (!address) return NULL;
    if (!dbus_dl_load_locked()) {
        free(address);
        return NULL;
    }
    DBusError err;
    dbus_dl.fn_dbus_error_init(&err);
    DBusConnection *c = dbus_dl.fn_dbus_connection_open_private(address, &err);
    free(address);
    if (!c) {
        dbus_dl.fn_dbus_error_free(&err);
        return NULL;
    }
    dbus_dl.fn_dbus_connection_set_exit_on_disconnect(c, FALSE);
    if (!dbus_dl.fn_dbus_bus_register(c, &err)) {
        dbus_dl.fn_dbus_error_free(&err);
        dbus_dl.fn_dbus_connection_close(c);
        dbus_dl.fn_dbus_connection_unref(c);
        return NULL;
    }
    bus = c;
    return bus;
}

/* Reads an integer through the iterator, unwrapping nested variants: a
 * Settings.Read reply nests one more variant than ReadOne. */
static bool iter_int(DBusMessageIter *it, int64_t *out)
{
    DBusMessageIter inner[4];
    int depth = 0;
    while (dbus_dl.fn_dbus_message_iter_get_arg_type(it) == DBUS_TYPE_VARIANT && depth < 4) {
        dbus_dl.fn_dbus_message_iter_recurse(it, &inner[depth]);
        it = &inner[depth++];
    }
    DBusBasicValue v;
    switch (dbus_dl.fn_dbus_message_iter_get_arg_type(it)) {
    case DBUS_TYPE_STRING: {
        dbus_dl.fn_dbus_message_iter_get_basic(it, &v);
        char *end;
        errno = 0;
        long long n = strtoll(v.str, &end, 10);
        if (errno || end == v.str || *end) return false;
        *out = n;
        return true;
    }
    case DBUS_TYPE_BYTE: dbus_dl.fn_dbus_message_iter_get_basic(it, &v); *out = v.byt; return true;
    case DBUS_TYPE_BOOLEAN: dbus_dl.fn_dbus_message_iter_get_basic(it, &v); *out = v.bool_val; return true;
    case DBUS_TYPE_INT16: dbus_dl.fn_dbus_message_iter_get_basic(it, &v); *out = v.i16; return true;
    case DBUS_TYPE_UINT16: dbus_dl.fn_dbus_message_iter_get_basic(it, &v); *out = v.u16; return true;
    case DBUS_TYPE_INT32: dbus_dl.fn_dbus_message_iter_get_basic(it, &v); *out = v.i32; return true;
    case DBUS_TYPE_UINT32: dbus_dl.fn_dbus_message_iter_get_basic(it, &v); *out = v.u32; return true;
    case DBUS_TYPE_INT64: dbus_dl.fn_dbus_message_iter_get_basic(it, &v); *out = v.i64; return true;
    case DBUS_TYPE_UINT64:
        dbus_dl.fn_dbus_message_iter_get_basic(it, &v);
        if (v.u64 > INT64_MAX) return false;
        *out = (int64_t)v.u64;
        return true;
    default: return false;
    }
}

bool portal_read_int(const char *ns, const char *key, int64_t *out)
{
    bool result = false;
    pthread_mutex_lock(&bus_mutex);
    DBusConnection *c = session_bus_locked();
    if (!c) goto done;
    /* ReadOne needs Settings interface version 2; older portals offer only Read. */
    static const char *const methods[] = {"ReadOne", "Read"};
    for (int i = 0; i < 2; i++) {
        DBusMessage *msg = dbus_dl.fn_dbus_message_new_method_call("org.freedesktop.portal.Desktop",
                "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Settings", methods[i]);
        if (!msg) break;
        if (!dbus_dl.fn_dbus_message_append_args(msg, DBUS_TYPE_STRING, &ns, DBUS_TYPE_STRING, &key,
                                                 DBUS_TYPE_INVALID)) {
            dbus_dl.fn_dbus_message_unref(msg);
            break;
        }
        DBusError err;
        dbus_dl.fn_dbus_error_init(&err);
        DBusMessage *reply = dbus_dl.fn_dbus_connection_send_with_reply_and_block(c, msg,
                PORTAL_TIMEOUT_MS, &err);
        dbus_dl.fn_dbus_message_unref(msg);
        if (!reply) {
            bool retry = dbus_dl.fn_dbus_error_has_name(&err, DBUS_ERROR_UNKNOWN_METHOD);
            dbus_dl.fn_dbus_error_free(&err);
            if (retry) continue;
            break;
        }
        DBusMessageIter it;
        result = dbus_dl.fn_dbus_message_iter_init(reply, &it) && iter_int(&it, out);
        dbus_dl.fn_dbus_message_unref(reply);
        break;
    }
done:
    pthread_mutex_unlock(&bus_mutex);
    return result;
}

void yasl_private_dbus_shutdown(void)
{
    pthread_mutex_lock(&bus_mutex);
    if (bus) {
        dbus_dl.fn_dbus_connection_close(bus);
        dbus_dl.fn_dbus_connection_unref(bus);
        bus = NULL;
    }
    pthread_mutex_unlock(&bus_mutex);
}

#else

void yasl_private_dbus_shutdown(void)
{
}

bool portal_read_int(const char *ns, const char *key, int64_t *out)
{
    (void)ns;
    (void)key;
    (void)out;
    return false;
}

#endif

int portal_double_click_ms(void)
{
    /* Prefer KDE: kdeglobals holds only values the user changed, while the
     * GNOME key can hold a default from another portal backend. */
    int64_t ms;
    if (portal_read_int("org.kde.kdeglobals.KDE", "DoubleClickInterval", &ms) ||
        portal_read_int("org.gnome.desktop.peripherals.mouse", "double-click", &ms))
        return ms > 0 && ms <= INT32_MAX ? (int)ms : 0;
    return 0;
}
