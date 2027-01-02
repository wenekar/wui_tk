/* Linux xdg-desktop-portal file chooser implementation via dlopen(libdbus-1). */

#define _POSIX_C_SOURCE 200809L

#include "base/file_dialog_internal.h"

#include <wui_tk/str.h>
#include <wui_tk/unicode.h>

#include <ctype.h>
#include <dlfcn.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Minimal libdbus-1 ABI declarations matching dbus/dbus-errors.h and
 * dbus/dbus-message.h so wui_tk_base does not require libdbus headers at
 * build time. */
typedef uint32_t dbus_bool_t;
typedef struct dbus_connection dbus_connection;
typedef struct dbus_message dbus_message;

typedef struct dbus_error {
    const char *name;
    const char *message;
    unsigned int dummy1 : 1;
    unsigned int dummy2 : 1;
    unsigned int dummy3 : 1;
    unsigned int dummy4 : 1;
    unsigned int dummy5 : 1;
    void *padding1;
} dbus_error;

typedef struct dbus_message_iter {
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
} dbus_message_iter;

enum {
    DBUS_FALSE = 0,
    DBUS_TRUE = 1,
    DBUS_TYPE_INVALID = '\0',
    DBUS_TYPE_BYTE = 'y',
    DBUS_TYPE_BOOLEAN = 'b',
    DBUS_TYPE_UINT32 = 'u',
    DBUS_TYPE_STRING = 's',
    DBUS_TYPE_OBJECT_PATH = 'o',
    DBUS_TYPE_ARRAY = 'a',
    DBUS_TYPE_VARIANT = 'v',
    DBUS_TYPE_STRUCT = 'r',
    DBUS_TYPE_DICT_ENTRY = 'e',
    DBUS_MESSAGE_TYPE_METHOD_RETURN = 2,
    DBUS_MESSAGE_TYPE_ERROR = 3,
    DBUS_MESSAGE_TYPE_SIGNAL = 4
};

#define PORTAL_DEST "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define PORTAL_FILE_CHOOSER_IFACE "org.freedesktop.portal.FileChooser"
#define PORTAL_REQUEST_IFACE "org.freedesktop.portal.Request"
#define PORTAL_CALL_TIMEOUT_MS 5000

typedef struct dbus_api {
    void *lib;
    bool loaded;
    dbus_bool_t (*threads_init_default)(void);
    void (*error_init)(dbus_error *error);
    void (*error_free)(dbus_error *error);
    dbus_bool_t (*error_is_set)(const dbus_error *error);
    char *(*address_escape_value)(const char *value);
    void (*free_mem)(void *memory);
    dbus_connection *(*connection_open_private)(const char *address, dbus_error *error);
    void (*connection_set_exit_on_disconnect)(dbus_connection *conn, dbus_bool_t exit_on_disconnect);
    dbus_bool_t (*connection_get_is_connected)(dbus_connection *conn);
    void (*connection_close)(dbus_connection *conn);
    void (*connection_unref)(dbus_connection *conn);
    dbus_bool_t (*connection_read_write)(dbus_connection *conn, int timeout_ms);
    dbus_message *(*connection_pop_message)(dbus_connection *conn);
    dbus_message *(*connection_send_with_reply_and_block)(
        dbus_connection *conn,
        dbus_message *msg,
        int timeout_ms,
        dbus_error *error);
    dbus_bool_t (*bus_register)(dbus_connection *conn, dbus_error *error);
    const char *(*bus_get_unique_name)(dbus_connection *conn);
    void (*bus_add_match)(dbus_connection *conn, const char *rule, dbus_error *error);
    dbus_message *(*message_new_method_call)(
        const char *destination,
        const char *path,
        const char *iface,
        const char *method);
    void (*message_unref)(dbus_message *msg);
    int (*message_get_type)(dbus_message *msg);
    dbus_bool_t (*message_is_signal)(dbus_message *msg, const char *iface, const char *name);
    const char *(*message_get_path)(dbus_message *msg);
    void (*message_iter_init_append)(dbus_message *msg, dbus_message_iter *iter);
    dbus_bool_t (*message_iter_init)(dbus_message *msg, dbus_message_iter *iter);
    int (*message_iter_get_arg_type)(dbus_message_iter *iter);
    dbus_bool_t (*message_iter_next)(dbus_message_iter *iter);
    void (*message_iter_recurse)(dbus_message_iter *iter, dbus_message_iter *sub);
    void (*message_iter_get_basic)(dbus_message_iter *iter, void *value);
    dbus_bool_t (*message_iter_append_basic)(dbus_message_iter *iter, int type, const void *value);
    dbus_bool_t (*message_iter_append_fixed_array)(
        dbus_message_iter *iter,
        int element_type,
        const void *value,
        int n_elements);
    dbus_bool_t (*message_iter_open_container)(
        dbus_message_iter *iter,
        int type,
        const char *contained_signature,
        dbus_message_iter *sub);
    dbus_bool_t (*message_iter_close_container)(dbus_message_iter *iter, dbus_message_iter *sub);
} dbus_api;

static pthread_once_t g_dbus_once = PTHREAD_ONCE_INIT;
static dbus_api g_dbus;
static atomic_uint_fast64_t g_token_seq = 0;

static bool load_sym(void *lib, const char *name, void *dst, size_t size) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return false;
    }
    memcpy(dst, &sym, size);
    return true;
}

#define LOAD_DBUS_SYM(field, sym_name) \
    load_sym(lib, (sym_name), &api.field, sizeof(api.field))

static void init_dbus_api(void) {
    void *lib = dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) {
        lib = dlopen("libdbus-1.so", RTLD_LAZY | RTLD_LOCAL);
    }
    if (!lib) {
        return;
    }
    dbus_api api = {0};
    api.lib = lib;
    bool ok =
        LOAD_DBUS_SYM(threads_init_default, "dbus_threads_init_default") &&
        LOAD_DBUS_SYM(error_init, "dbus_error_init") &&
        LOAD_DBUS_SYM(error_free, "dbus_error_free") &&
        LOAD_DBUS_SYM(error_is_set, "dbus_error_is_set") &&
        LOAD_DBUS_SYM(address_escape_value, "dbus_address_escape_value") &&
        LOAD_DBUS_SYM(free_mem, "dbus_free") &&
        LOAD_DBUS_SYM(connection_open_private, "dbus_connection_open_private") &&
        LOAD_DBUS_SYM(connection_set_exit_on_disconnect, "dbus_connection_set_exit_on_disconnect") &&
        LOAD_DBUS_SYM(connection_get_is_connected, "dbus_connection_get_is_connected") &&
        LOAD_DBUS_SYM(connection_close, "dbus_connection_close") &&
        LOAD_DBUS_SYM(connection_unref, "dbus_connection_unref") &&
        LOAD_DBUS_SYM(connection_read_write, "dbus_connection_read_write") &&
        LOAD_DBUS_SYM(connection_pop_message, "dbus_connection_pop_message") &&
        LOAD_DBUS_SYM(connection_send_with_reply_and_block, "dbus_connection_send_with_reply_and_block") &&
        LOAD_DBUS_SYM(bus_register, "dbus_bus_register") &&
        LOAD_DBUS_SYM(bus_get_unique_name, "dbus_bus_get_unique_name") &&
        LOAD_DBUS_SYM(bus_add_match, "dbus_bus_add_match") &&
        LOAD_DBUS_SYM(message_new_method_call, "dbus_message_new_method_call") &&
        LOAD_DBUS_SYM(message_unref, "dbus_message_unref") &&
        LOAD_DBUS_SYM(message_get_type, "dbus_message_get_type") &&
        LOAD_DBUS_SYM(message_is_signal, "dbus_message_is_signal") &&
        LOAD_DBUS_SYM(message_get_path, "dbus_message_get_path") &&
        LOAD_DBUS_SYM(message_iter_init_append, "dbus_message_iter_init_append") &&
        LOAD_DBUS_SYM(message_iter_init, "dbus_message_iter_init") &&
        LOAD_DBUS_SYM(message_iter_get_arg_type, "dbus_message_iter_get_arg_type") &&
        LOAD_DBUS_SYM(message_iter_next, "dbus_message_iter_next") &&
        LOAD_DBUS_SYM(message_iter_recurse, "dbus_message_iter_recurse") &&
        LOAD_DBUS_SYM(message_iter_get_basic, "dbus_message_iter_get_basic") &&
        LOAD_DBUS_SYM(message_iter_append_basic, "dbus_message_iter_append_basic") &&
        LOAD_DBUS_SYM(message_iter_append_fixed_array, "dbus_message_iter_append_fixed_array") &&
        LOAD_DBUS_SYM(message_iter_open_container, "dbus_message_iter_open_container") &&
        LOAD_DBUS_SYM(message_iter_close_container, "dbus_message_iter_close_container");
    if (!ok || !api.threads_init_default()) {
        dlclose(lib);
        return;
    }
    api.loaded = true;
    g_dbus = api;
}

#undef LOAD_DBUS_SYM

static const dbus_api *get_dbus_api(void) {
    pthread_once(&g_dbus_once, init_dbus_api);
    return g_dbus.loaded ? &g_dbus : NULL;
}

/* Resolves the session bus address without triggering libdbus X11 autolaunch. */
static char *session_bus_address(const dbus_api *dbus) {
    const char *env = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (env && env[0]) {
        return strdup(env);
    }
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || !runtime[0]) {
        return NULL;
    }
    char sock[PATH_MAX];
    int n = snprintf(sock, sizeof(sock), "%s/bus", runtime);
    if (n < 0 || (size_t)n >= sizeof(sock)) {
        return NULL;
    }
    struct stat st;
    if (stat(sock, &st) != 0 || !S_ISSOCK(st.st_mode)) {
        return NULL;
    }
    char *escaped = dbus->address_escape_value(sock);
    if (!escaped) {
        return NULL;
    }
    size_t addr_len = sizeof("unix:path=") + strlen(escaped);
    char *addr = malloc(addr_len);
    if (addr) {
        snprintf(addr, addr_len, "unix:path=%s", escaped);
    }
    dbus->free_mem(escaped);
    return addr;
}

/* Appends text without its invalid UTF-8 sequences. libdbus aborts the process for a string that
 * is not valid UTF-8, and a file name can contain any bytes. */
static bool append_text(const dbus_api *dbus, dbus_message_iter *iter, const char *text) {
    char *clean = wui_tk_utf8_sanitize_dup(wui_tk_cstr(text));
    if (!clean) {
        return false;
    }
    const char *value = clean;
    bool ok = dbus->message_iter_append_basic(iter, DBUS_TYPE_STRING, &value);
    free(clean);
    return ok;
}

static bool append_dict_string(
    const dbus_api *dbus,
    dbus_message_iter *dict,
    const char *key,
    const char *val) {
    dbus_message_iter entry, var;
    if (!dbus->message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry)) {
        return false;
    }
    bool ok = dbus->message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    if (ok && dbus->message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var)) {
        ok = append_text(dbus, &var, val);
        if (!dbus->message_iter_close_container(&entry, &var)) {
            ok = false;
        }
    } else {
        ok = false;
    }
    if (!dbus->message_iter_close_container(dict, &entry)) {
        ok = false;
    }
    return ok;
}

static bool append_dict_bool(
    const dbus_api *dbus,
    dbus_message_iter *dict,
    const char *key,
    bool val) {
    dbus_bool_t b = val ? DBUS_TRUE : DBUS_FALSE;
    dbus_message_iter entry, var;
    if (!dbus->message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry)) {
        return false;
    }
    bool ok = dbus->message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    if (ok && dbus->message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &var)) {
        ok = dbus->message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
        if (!dbus->message_iter_close_container(&entry, &var)) {
            ok = false;
        }
    } else {
        ok = false;
    }
    if (!dbus->message_iter_close_container(dict, &entry)) {
        ok = false;
    }
    return ok;
}

static bool append_dict_byte_path(
    const dbus_api *dbus,
    dbus_message_iter *dict,
    const char *key,
    const char *path) {
    size_t len = strlen(path);
    if (len >= (size_t)INT_MAX) {
        return false;
    }
    dbus_message_iter entry, var, arr;
    if (!dbus->message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry)) {
        return false;
    }
    bool ok = dbus->message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    if (ok && dbus->message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "ay", &var)) {
        if (dbus->message_iter_open_container(&var, DBUS_TYPE_ARRAY, "y", &arr)) {
            /* FileChooser current_folder requires a NUL-terminated byte array. */
            const uint8_t *bytes = (const uint8_t *)path;
            ok = dbus->message_iter_append_fixed_array(&arr, DBUS_TYPE_BYTE, &bytes, (int)(len + 1u));
            if (!dbus->message_iter_close_container(&var, &arr)) {
                ok = false;
            }
        } else {
            ok = false;
        }
        if (!dbus->message_iter_close_container(&entry, &var)) {
            ok = false;
        }
    } else {
        ok = false;
    }
    if (!dbus->message_iter_close_container(dict, &entry)) {
        ok = false;
    }
    return ok;
}

static bool filter_has_patterns(const char *patterns) {
    if (!patterns) {
        return false;
    }
    const char *p = patterns;
    while (*p) {
        while (*p == ';' || isspace((unsigned char)*p)) {
            p++;
        }
        if (*p) {
            return true;
        }
    }
    return false;
}

static bool append_dict_filters(
    const dbus_api *dbus,
    dbus_message_iter *dict,
    const wui_tk_file_filter *filters,
    size_t count) {
    bool any = false;
    for (size_t i = 0; i < count; i++) {
        if (filter_has_patterns(filters[i].patterns)) {
            any = true;
            break;
        }
    }
    if (!any) {
        return true;
    }
    const char *key = "filters";
    dbus_message_iter entry, var, arr;
    if (!dbus->message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry)) {
        return false;
    }
    bool ok = dbus->message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    if (ok && dbus->message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a(sa(us))", &var)) {
        if (dbus->message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(sa(us))", &arr)) {
            for (size_t i = 0; ok && i < count; i++) {
                if (!filter_has_patterns(filters[i].patterns)) {
                    continue;
                }
                const char *label = (filters[i].name && filters[i].name[0])
                    ? filters[i].name : "Files";
                dbus_message_iter fstruct, parr;
                if (!dbus->message_iter_open_container(&arr, DBUS_TYPE_STRUCT, NULL, &fstruct)) {
                    ok = false;
                    break;
                }
                ok = append_text(dbus, &fstruct, label);
                if (ok && dbus->message_iter_open_container(&fstruct, DBUS_TYPE_ARRAY, "(us)", &parr)) {
                    const char *p = filters[i].patterns;
                    while (ok && *p) {
                        while (*p == ';' || isspace((unsigned char)*p)) {
                            p++;
                        }
                        if (!*p) {
                            break;
                        }
                        const char *start = p;
                        while (*p && *p != ';') {
                            p++;
                        }
                        const char *end = p;
                        while (end > start && isspace((unsigned char)end[-1])) {
                            end--;
                        }
                        size_t plen = (size_t)(end - start);
                        if (plen == 0u) {
                            continue;
                        }
                        char *glob = malloc(plen + 1u);
                        if (!glob) {
                            ok = false;
                            break;
                        }
                        memcpy(glob, start, plen);
                        glob[plen] = '\0';
                        dbus_message_iter pstruct;
                        if (dbus->message_iter_open_container(&parr, DBUS_TYPE_STRUCT, NULL, &pstruct)) {
                            uint32_t kind = 0u; /* 0 = glob pattern */
                            ok = dbus->message_iter_append_basic(&pstruct, DBUS_TYPE_UINT32, &kind) &&
                                 append_text(dbus, &pstruct, glob);
                            if (!dbus->message_iter_close_container(&parr, &pstruct)) {
                                ok = false;
                            }
                        } else {
                            ok = false;
                        }
                        free(glob);
                    }
                    if (!dbus->message_iter_close_container(&fstruct, &parr)) {
                        ok = false;
                    }
                } else {
                    ok = false;
                }
                if (!dbus->message_iter_close_container(&arr, &fstruct)) {
                    ok = false;
                }
            }
            if (!dbus->message_iter_close_container(&var, &arr)) {
                ok = false;
            }
        } else {
            ok = false;
        }
        if (!dbus->message_iter_close_container(&entry, &var)) {
            ok = false;
        }
    } else {
        ok = false;
    }
    if (!dbus->message_iter_close_container(dict, &entry)) {
        ok = false;
    }
    return ok;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

static char *decode_file_uri(const char *uri) {
    if (!uri || strncmp(uri, "file://", 7u) != 0) {
        return NULL;
    }
    const char *p = uri + 7u;
    if (*p != '/') {
        if (strncmp(p, "localhost/", 10u) == 0) {
            p += 9u;
        } else {
            return NULL;
        }
    }
    size_t cap = strlen(p) + 1u;
    char *out = malloc(cap);
    if (!out) {
        return NULL;
    }
    size_t j = 0u;
    while (*p) {
        if (*p == '%') {
            int hi = hex_value(p[1]);
            int lo = hi >= 0 ? hex_value(p[2]) : -1;
            if (hi < 0 || lo < 0) {
                free(out);
                return NULL;
            }
            unsigned char byte = (unsigned char)((hi << 4) | lo);
            if (byte == 0u) {
                free(out);
                return NULL;
            }
            out[j++] = (char)byte;
            p += 3;
        } else {
            out[j++] = *p++;
        }
    }
    out[j] = '\0';
    return out;
}

static void free_paths(char **paths, size_t count) {
    if (!paths) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        free(paths[i]);
    }
    free(paths);
}

static wui_tk_status parse_response_signal(
    const dbus_api *dbus,
    dbus_message *msg,
    char ***out_paths,
    size_t *out_count) {
    *out_paths = NULL;
    *out_count = 0u;
    dbus_message_iter iter;
    if (!dbus->message_iter_init(msg, &iter) ||
        dbus->message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32) {
        return WUI_TK_ERR_IO;
    }
    uint32_t code = 2u;
    dbus->message_iter_get_basic(&iter, &code);
    if (code == 1u) {
        return WUI_TK_ERR_NOT_FOUND;
    }
    if (code != 0u) {
        return WUI_TK_ERR_IO;
    }
    if (!dbus->message_iter_next(&iter) ||
        dbus->message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) {
        return WUI_TK_ERR_IO;
    }
    dbus_message_iter dict;
    dbus->message_iter_recurse(&iter, &dict);
    char **paths = NULL;
    size_t count = 0u;
    size_t cap = 0u;
    while (dbus->message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        dbus_message_iter entry;
        dbus->message_iter_recurse(&dict, &entry);
        if (dbus->message_iter_get_arg_type(&entry) == DBUS_TYPE_STRING) {
            const char *key = NULL;
            dbus->message_iter_get_basic(&entry, &key);
            if (key && strcmp(key, "uris") == 0 &&
                dbus->message_iter_next(&entry) &&
                dbus->message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT) {
                dbus_message_iter var;
                dbus->message_iter_recurse(&entry, &var);
                if (dbus->message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
                    dbus_message_iter uris;
                    dbus->message_iter_recurse(&var, &uris);
                    while (dbus->message_iter_get_arg_type(&uris) == DBUS_TYPE_STRING) {
                        const char *uri = NULL;
                        dbus->message_iter_get_basic(&uris, &uri);
                        char *decoded = decode_file_uri(uri);
                        if (decoded) {
                            if (count == cap) {
                                if (cap > SIZE_MAX / 2u) {
                                    free(decoded);
                                    free_paths(paths, count);
                                    return WUI_TK_ERR_OUT_OF_MEMORY;
                                }
                                size_t next = cap ? cap * 2u : 4u;
                                if (next > SIZE_MAX / sizeof(*paths)) {
                                    free(decoded);
                                    free_paths(paths, count);
                                    return WUI_TK_ERR_OUT_OF_MEMORY;
                                }
                                char **grown = realloc(paths, next * sizeof(*grown));
                                if (!grown) {
                                    free(decoded);
                                    free_paths(paths, count);
                                    return WUI_TK_ERR_OUT_OF_MEMORY;
                                }
                                paths = grown;
                                cap = next;
                            }
                            paths[count++] = decoded;
                        }
                        dbus->message_iter_next(&uris);
                    }
                }
            }
        }
        dbus->message_iter_next(&dict);
    }
    if (count == 0u) {
        free_paths(paths, count);
        return WUI_TK_ERR_NOT_FOUND;
    }
    *out_paths = paths;
    *out_count = count;
    return WUI_TK_OK;
}

typedef struct portal_wait_ctx {
    const dbus_api *dbus;
    dbus_connection *conn;
    char *request_path;
    wui_tk_file_dialog_done_fn done;
    void *userdata;
} portal_wait_ctx;

static void *portal_wait_thread(void *arg) {
    portal_wait_ctx *ctx = (portal_wait_ctx *)arg;
    const dbus_api *dbus = ctx->dbus;
    wui_tk_status status = WUI_TK_ERR_IO;
    char **paths = NULL;
    size_t count = 0u;
    bool finished = false;

    while (!finished) {
        /* Drain buffered messages before waiting so a fast portal response
         * buffered during send_with_reply_and_block is handled immediately. */
        dbus_message *msg = dbus->connection_pop_message(ctx->conn);
        if (!msg) {
            if (!dbus->connection_get_is_connected(ctx->conn)) {
                break;
            }
            if (!dbus->connection_read_write(ctx->conn, 250)) {
                break;
            }
            continue;
        }
        if (dbus->message_is_signal(msg, PORTAL_REQUEST_IFACE, "Response")) {
            const char *path = dbus->message_get_path(msg);
            if (path && strcmp(path, ctx->request_path) == 0) {
                status = parse_response_signal(dbus, msg, &paths, &count);
                finished = true;
            }
        } else if (dbus->message_is_signal(
                       msg, "org.freedesktop.DBus.Local", "Disconnected")) {
            finished = true;
        }
        dbus->message_unref(msg);
    }

    dbus->connection_close(ctx->conn);
    dbus->connection_unref(ctx->conn);
    free(ctx->request_path);

    wui_tk_file_dialog_result res = {
        .status = status,
        .paths = (const char *const *)paths,
        .count = count,
    };
    ctx->done(ctx->userdata, &res);

    free_paths(paths, count);
    free(ctx);
    return NULL;
}

static bool format_parent_window(const wui_tk_native_window *parent, char *out, size_t cap) {
    if (!parent || cap == 0u) {
        return false;
    }
    out[0] = '\0';
    if (parent->kind == WUI_TK_NATIVE_WINDOW_X11 && parent->handle != 0u) {
        int n = snprintf(out, cap, "x11:%" PRIx64, parent->handle);
        return n >= 0 && (size_t)n < cap;
    }
    if (parent->kind == WUI_TK_NATIVE_WINDOW_WAYLAND && parent->ptr) {
        const char *handle = (const char *)parent->ptr;
        if (handle[0]) {
            int n = snprintf(out, cap, "wayland:%s", handle);
            return n >= 0 && (size_t)n < cap;
        }
    }
    return true;
}

static wui_tk_status status_from_dbus_error(const dbus_error *err) {
    if (!err || !err->name) {
        return WUI_TK_ERR_IO;
    }
    if (strcmp(err->name, "org.freedesktop.DBus.Error.ServiceUnknown") == 0 ||
        strcmp(err->name, "org.freedesktop.DBus.Error.NameHasNoOwner") == 0 ||
        strcmp(err->name, "org.freedesktop.DBus.Error.UnknownMethod") == 0 ||
        strcmp(err->name, "org.freedesktop.DBus.Error.UnknownInterface") == 0 ||
        strcmp(err->name, "org.freedesktop.DBus.Error.UnknownObject") == 0) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    return WUI_TK_ERR_IO;
}

wui_tk_status wui_tk_file_dialog_platform_show(const wui_tk_file_dialog_request *request) {
    const dbus_api *dbus = get_dbus_api();
    if (!dbus) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    char *address = session_bus_address(dbus);
    if (!address) {
        return WUI_TK_ERR_UNSUPPORTED;
    }

    dbus_error err;
    dbus->error_init(&err);
    dbus_connection *conn = dbus->connection_open_private(address, &err);
    free(address);
    if (!conn) {
        dbus->error_free(&err);
        return WUI_TK_ERR_UNSUPPORTED;
    }
    dbus->connection_set_exit_on_disconnect(conn, DBUS_FALSE);
    if (!dbus->bus_register(conn, &err)) {
        dbus->error_free(&err);
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return WUI_TK_ERR_UNSUPPORTED;
    }

    const char *unique = dbus->bus_get_unique_name(conn);
    if (!unique || !unique[0]) {
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return WUI_TK_ERR_IO;
    }

    /* Sanitize unique bus name (":1.42" -> "1_42") to predict the portal
     * Request object path and subscribe before calling OpenFile / SaveFile. */
    char sender[128];
    size_t si = 0u;
    for (const char *p = unique[0] == ':' ? unique + 1 : unique;
         *p && si + 1u < sizeof(sender); p++) {
        sender[si++] = (*p == '.') ? '_' : *p;
    }
    sender[si] = '\0';

    uint64_t seq = atomic_fetch_add(&g_token_seq, 1u) + 1u;
    char token[64];
    snprintf(token, sizeof(token), "wui_tk_%lu_%" PRIu64, (unsigned long)getpid(), seq);

    char expected_path[320];
    snprintf(expected_path, sizeof(expected_path),
             "/org/freedesktop/portal/desktop/request/%s/%s", sender, token);

    char match_rule[512];
    snprintf(match_rule, sizeof(match_rule),
             "type='signal',sender='%s',interface='%s',member='Response',path='%s'",
             PORTAL_DEST, PORTAL_REQUEST_IFACE, expected_path);
    dbus->bus_add_match(conn, match_rule, &err);
    if (dbus->error_is_set(&err)) {
        dbus->error_free(&err);
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return WUI_TK_ERR_IO;
    }

    const char *method = (request->kind == WUI_TK_FILE_DIALOG_SAVE) ? "SaveFile" : "OpenFile";
    dbus_message *msg = dbus->message_new_method_call(
        PORTAL_DEST, PORTAL_PATH, PORTAL_FILE_CHOOSER_IFACE, method);
    if (!msg) {
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    char parent_buf[256];
    if (!format_parent_window(&request->parent, parent_buf, sizeof(parent_buf))) {
        parent_buf[0] = '\0';
    }
    const char *parent_str = parent_buf;
    const char *title = (request->title && request->title[0])
        ? request->title
        : (request->kind == WUI_TK_FILE_DIALOG_SAVE
               ? "Save File"
               : (request->kind == WUI_TK_FILE_DIALOG_OPEN_FOLDER ? "Open Folder" : "Open File"));

    dbus_message_iter iter, opts;
    dbus->message_iter_init_append(msg, &iter);
    bool ok = dbus->message_iter_append_basic(&iter, DBUS_TYPE_STRING, &parent_str) &&
              append_text(dbus, &iter, title);
    if (ok && dbus->message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &opts)) {
        ok = append_dict_string(dbus, &opts, "handle_token", token) &&
             append_dict_bool(dbus, &opts, "modal", true);
        if (ok && request->accept_label && request->accept_label[0]) {
            ok = append_dict_string(dbus, &opts, "accept_label", request->accept_label);
        }
        if (ok && request->kind != WUI_TK_FILE_DIALOG_SAVE &&
            (request->flags & WUI_TK_FILE_DIALOG_MULTIPLE) != 0u) {
            ok = append_dict_bool(dbus, &opts, "multiple", true);
        }
        if (ok && request->kind == WUI_TK_FILE_DIALOG_OPEN_FOLDER) {
            ok = append_dict_bool(dbus, &opts, "directory", true);
        }
        if (ok && request->kind == WUI_TK_FILE_DIALOG_SAVE &&
            request->default_name && request->default_name[0]) {
            ok = append_dict_string(dbus, &opts, "current_name", request->default_name);
        }
        if (ok && request->default_dir && request->default_dir[0]) {
            ok = append_dict_byte_path(dbus, &opts, "current_folder", request->default_dir);
        }
        if (ok && request->kind != WUI_TK_FILE_DIALOG_OPEN_FOLDER &&
            request->filter_count > 0u) {
            ok = append_dict_filters(dbus, &opts, request->filters, request->filter_count);
        }
        if (!dbus->message_iter_close_container(&iter, &opts)) {
            ok = false;
        }
    } else {
        ok = false;
    }

    if (!ok) {
        dbus->message_unref(msg);
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    dbus_message *reply = dbus->connection_send_with_reply_and_block(
        conn, msg, PORTAL_CALL_TIMEOUT_MS, &err);
    dbus->message_unref(msg);
    if (!reply) {
        wui_tk_status st = status_from_dbus_error(&err);
        dbus->error_free(&err);
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return st;
    }

    dbus_message_iter riter;
    const char *reply_path = NULL;
    if (dbus->message_get_type(reply) == DBUS_MESSAGE_TYPE_METHOD_RETURN &&
        dbus->message_iter_init(reply, &riter) &&
        dbus->message_iter_get_arg_type(&riter) == DBUS_TYPE_OBJECT_PATH) {
        dbus->message_iter_get_basic(&riter, &reply_path);
    }
    char *req_path = reply_path ? strdup(reply_path) : NULL;
    dbus->message_unref(reply);
    if (!req_path) {
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return WUI_TK_ERR_IO;
    }

    if (strcmp(req_path, expected_path) != 0) {
        int mn = snprintf(match_rule, sizeof(match_rule),
                          "type='signal',sender='%s',interface='%s',member='Response',path='%s'",
                          PORTAL_DEST, PORTAL_REQUEST_IFACE, req_path);
        if (mn < 0 || (size_t)mn >= sizeof(match_rule)) {
            free(req_path);
            dbus->connection_close(conn);
            dbus->connection_unref(conn);
            return WUI_TK_ERR_IO;
        }
        dbus->bus_add_match(conn, match_rule, &err);
        if (dbus->error_is_set(&err)) {
            dbus->error_free(&err);
            free(req_path);
            dbus->connection_close(conn);
            dbus->connection_unref(conn);
            return WUI_TK_ERR_IO;
        }
    }

    portal_wait_ctx *ctx = malloc(sizeof(*ctx));
    if (!ctx) {
        free(req_path);
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    *ctx = (portal_wait_ctx){
        .dbus = dbus,
        .conn = conn,
        .request_path = req_path,
        .done = request->done,
        .userdata = request->userdata,
    };

    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) {
        free(req_path);
        free(ctx);
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return WUI_TK_ERR_IO;
    }
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t tid;
    int rc = pthread_create(&tid, &attr, portal_wait_thread, ctx);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(req_path);
        free(ctx);
        dbus->connection_close(conn);
        dbus->connection_unref(conn);
        return WUI_TK_ERR_IO;
    }
    return WUI_TK_OK;
}
