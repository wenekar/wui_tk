/* Validation and Linux xdg-desktop-portal tests for wui_tk_file_dialog_show(). */

#define _POSIX_C_SOURCE 200809L

#include "wui_tk/file_dialog.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void unused_done(void *userdata, const wui_tk_file_dialog_result *result) {
    (void)result;
    int *count = (int *)userdata;
    if (count) {
        (*count)++;
    }
}

static void validation_test(void) {
    int calls = 0;
    assert(wui_tk_file_dialog_show(NULL) == WUI_TK_ERR_INVALID_ARG);

    const wui_tk_file_dialog_request invalid[] = {
        { 0 },
        { .kind = (wui_tk_file_dialog_kind)99, .done = unused_done, .userdata = &calls },
        { .kind = WUI_TK_FILE_DIALOG_OPEN, .flags = 1u << 7, .done = unused_done, .userdata = &calls },
        { .kind = WUI_TK_FILE_DIALOG_SAVE, .flags = WUI_TK_FILE_DIALOG_MULTIPLE, .done = unused_done, .userdata = &calls },
        { .kind = WUI_TK_FILE_DIALOG_OPEN, .parent = { .kind = (wui_tk_native_window_kind)99 }, .done = unused_done, .userdata = &calls },
        { .kind = WUI_TK_FILE_DIALOG_OPEN, .filter_count = 1u, .done = unused_done, .userdata = &calls },
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(wui_tk_file_dialog_show(&invalid[i]) == WUI_TK_ERR_INVALID_ARG);
    }
    assert(calls == 0);
}

#if defined(__linux__)

#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>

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
    DBUS_TYPE_BYTE = 'y',
    DBUS_TYPE_BOOLEAN = 'b',
    DBUS_TYPE_UINT32 = 'u',
    DBUS_TYPE_STRING = 's',
    DBUS_TYPE_OBJECT_PATH = 'o',
    DBUS_TYPE_ARRAY = 'a',
    DBUS_TYPE_VARIANT = 'v',
    DBUS_TYPE_STRUCT = 'r',
    DBUS_TYPE_DICT_ENTRY = 'e',
    DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER = 1
};

typedef struct mock_dbus_api {
    void *lib;
    dbus_bool_t (*threads_init_default)(void);
    void (*error_init)(dbus_error *err);
    void (*error_free)(dbus_error *err);
    dbus_connection *(*connection_open_private)(const char *addr, dbus_error *err);
    void (*connection_set_exit_on_disconnect)(dbus_connection *c, dbus_bool_t exit_on_dc);
    void (*connection_close)(dbus_connection *c);
    void (*connection_unref)(dbus_connection *c);
    dbus_bool_t (*connection_read_write)(dbus_connection *c, int timeout_ms);
    dbus_message *(*connection_pop_message)(dbus_connection *c);
    dbus_bool_t (*connection_send)(dbus_connection *c, dbus_message *m, uint32_t *serial);
    void (*connection_flush)(dbus_connection *c);
    dbus_bool_t (*bus_register)(dbus_connection *c, dbus_error *err);
    int (*bus_request_name)(dbus_connection *c, const char *name, unsigned int flags, dbus_error *err);
    int (*bus_release_name)(dbus_connection *c, const char *name, dbus_error *err);
    dbus_bool_t (*message_is_method_call)(dbus_message *m, const char *iface, const char *method);
    const char *(*message_get_sender)(dbus_message *m);
    dbus_message *(*message_new_method_return)(dbus_message *call);
    dbus_message *(*message_new_signal)(const char *path, const char *iface, const char *name);
    void (*message_unref)(dbus_message *m);
    dbus_bool_t (*message_iter_init)(dbus_message *m, dbus_message_iter *it);
    void (*message_iter_init_append)(dbus_message *m, dbus_message_iter *it);
    int (*message_iter_get_arg_type)(dbus_message_iter *it);
    dbus_bool_t (*message_iter_next)(dbus_message_iter *it);
    void (*message_iter_recurse)(dbus_message_iter *it, dbus_message_iter *sub);
    void (*message_iter_get_basic)(dbus_message_iter *it, void *val);
    void (*message_iter_get_fixed_array)(dbus_message_iter *it, void *val, int *n_elements);
    dbus_bool_t (*message_iter_append_basic)(dbus_message_iter *it, int type, const void *val);
    dbus_bool_t (*message_iter_open_container)(
        dbus_message_iter *it, int type, const char *sig, dbus_message_iter *sub);
    dbus_bool_t (*message_iter_close_container)(dbus_message_iter *it, dbus_message_iter *sub);
} mock_dbus_api;

static bool load_sym(void *lib, const char *name, void *dst, size_t sz) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return false;
    }
    memcpy(dst, &sym, sz);
    return true;
}

#define LOAD_SYM(field, name) load_sym(lib, (name), &api->field, sizeof(api->field))

static bool load_mock_dbus(mock_dbus_api *api) {
    memset(api, 0, sizeof(*api));
    void *lib = dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) {
        lib = dlopen("libdbus-1.so", RTLD_LAZY | RTLD_LOCAL);
    }
    if (!lib) {
        return false;
    }
    api->lib = lib;
    bool ok =
        LOAD_SYM(threads_init_default, "dbus_threads_init_default") &&
        LOAD_SYM(error_init, "dbus_error_init") &&
        LOAD_SYM(error_free, "dbus_error_free") &&
        LOAD_SYM(connection_open_private, "dbus_connection_open_private") &&
        LOAD_SYM(connection_set_exit_on_disconnect, "dbus_connection_set_exit_on_disconnect") &&
        LOAD_SYM(connection_close, "dbus_connection_close") &&
        LOAD_SYM(connection_unref, "dbus_connection_unref") &&
        LOAD_SYM(connection_read_write, "dbus_connection_read_write") &&
        LOAD_SYM(connection_pop_message, "dbus_connection_pop_message") &&
        LOAD_SYM(connection_send, "dbus_connection_send") &&
        LOAD_SYM(connection_flush, "dbus_connection_flush") &&
        LOAD_SYM(bus_register, "dbus_bus_register") &&
        LOAD_SYM(bus_request_name, "dbus_bus_request_name") &&
        LOAD_SYM(bus_release_name, "dbus_bus_release_name") &&
        LOAD_SYM(message_is_method_call, "dbus_message_is_method_call") &&
        LOAD_SYM(message_get_sender, "dbus_message_get_sender") &&
        LOAD_SYM(message_new_method_return, "dbus_message_new_method_return") &&
        LOAD_SYM(message_new_signal, "dbus_message_new_signal") &&
        LOAD_SYM(message_unref, "dbus_message_unref") &&
        LOAD_SYM(message_iter_init, "dbus_message_iter_init") &&
        LOAD_SYM(message_iter_init_append, "dbus_message_iter_init_append") &&
        LOAD_SYM(message_iter_get_arg_type, "dbus_message_iter_get_arg_type") &&
        LOAD_SYM(message_iter_next, "dbus_message_iter_next") &&
        LOAD_SYM(message_iter_recurse, "dbus_message_iter_recurse") &&
        LOAD_SYM(message_iter_get_basic, "dbus_message_iter_get_basic") &&
        LOAD_SYM(message_iter_get_fixed_array, "dbus_message_iter_get_fixed_array") &&
        LOAD_SYM(message_iter_append_basic, "dbus_message_iter_append_basic") &&
        LOAD_SYM(message_iter_open_container, "dbus_message_iter_open_container") &&
        LOAD_SYM(message_iter_close_container, "dbus_message_iter_close_container");
    if (!ok || !api->threads_init_default()) {
        dlclose(lib);
        return false;
    }
    return true;
}

#undef LOAD_SYM

typedef struct mock_portal {
    mock_dbus_api dbus;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool ready;
    bool stop;
    /* Scripted response for the next call. */
    uint32_t response_code;
    const char *uris[4];
    size_t uri_count;
    /* Captured call fields from the last portal request. */
    char method[32];
    char parent[128];
    char title[128];
    char accept_label[64];
    char current_name[128];
    char current_folder[256];
    bool current_folder_nul;
    bool multiple;
    bool directory;
    int filter_count;
    char first_filter_name[64];
    char first_pattern[64];
    char second_pattern[64];
} mock_portal;

static void parse_portal_call(mock_portal *m, dbus_message *msg, const char *method,
                              char *token_out, size_t token_cap) {
    const mock_dbus_api *d = &m->dbus;
    snprintf(m->method, sizeof(m->method), "%s", method);
    m->parent[0] = m->title[0] = m->accept_label[0] = '\0';
    m->current_name[0] = m->current_folder[0] = '\0';
    m->first_filter_name[0] = m->first_pattern[0] = m->second_pattern[0] = '\0';
    m->current_folder_nul = false;
    m->multiple = false;
    m->directory = false;
    m->filter_count = 0;
    token_out[0] = '\0';

    dbus_message_iter it;
    assert(d->message_iter_init(msg, &it));
    assert(d->message_iter_get_arg_type(&it) == DBUS_TYPE_STRING);
    const char *s = NULL;
    d->message_iter_get_basic(&it, &s);
    snprintf(m->parent, sizeof(m->parent), "%s", s ? s : "");

    assert(d->message_iter_next(&it));
    assert(d->message_iter_get_arg_type(&it) == DBUS_TYPE_STRING);
    d->message_iter_get_basic(&it, &s);
    snprintf(m->title, sizeof(m->title), "%s", s ? s : "");

    assert(d->message_iter_next(&it));
    assert(d->message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY);
    dbus_message_iter dict;
    d->message_iter_recurse(&it, &dict);
    while (d->message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
        dbus_message_iter entry, var;
        d->message_iter_recurse(&dict, &entry);
        const char *key = NULL;
        d->message_iter_get_basic(&entry, &key);
        assert(d->message_iter_next(&entry));
        assert(d->message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT);
        d->message_iter_recurse(&entry, &var);
        int vtype = d->message_iter_get_arg_type(&var);
        if (strcmp(key, "handle_token") == 0 && vtype == DBUS_TYPE_STRING) {
            d->message_iter_get_basic(&var, &s);
            snprintf(token_out, token_cap, "%s", s ? s : "");
        } else if (strcmp(key, "accept_label") == 0 && vtype == DBUS_TYPE_STRING) {
            d->message_iter_get_basic(&var, &s);
            snprintf(m->accept_label, sizeof(m->accept_label), "%s", s ? s : "");
        } else if (strcmp(key, "current_name") == 0 && vtype == DBUS_TYPE_STRING) {
            d->message_iter_get_basic(&var, &s);
            snprintf(m->current_name, sizeof(m->current_name), "%s", s ? s : "");
        } else if (strcmp(key, "multiple") == 0 && vtype == DBUS_TYPE_BOOLEAN) {
            dbus_bool_t b = DBUS_FALSE;
            d->message_iter_get_basic(&var, &b);
            m->multiple = (b != DBUS_FALSE);
        } else if (strcmp(key, "directory") == 0 && vtype == DBUS_TYPE_BOOLEAN) {
            dbus_bool_t b = DBUS_FALSE;
            d->message_iter_get_basic(&var, &b);
            m->directory = (b != DBUS_FALSE);
        } else if (strcmp(key, "current_folder") == 0 && vtype == DBUS_TYPE_ARRAY) {
            dbus_message_iter bytes;
            d->message_iter_recurse(&var, &bytes);
            const uint8_t *raw = NULL;
            int n = 0;
            d->message_iter_get_fixed_array(&bytes, &raw, &n);
            if (raw && n > 0) {
                m->current_folder_nul = (raw[n - 1] == 0u);
                size_t copy_len = (size_t)n < sizeof(m->current_folder)
                    ? (size_t)n : sizeof(m->current_folder) - 1u;
                memcpy(m->current_folder, raw, copy_len);
                m->current_folder[copy_len] = '\0';
            }
        } else if (strcmp(key, "filters") == 0 && vtype == DBUS_TYPE_ARRAY) {
            dbus_message_iter arr;
            d->message_iter_recurse(&var, &arr);
            while (d->message_iter_get_arg_type(&arr) == DBUS_TYPE_STRUCT) {
                dbus_message_iter fs, parr;
                d->message_iter_recurse(&arr, &fs);
                const char *fname = NULL;
                d->message_iter_get_basic(&fs, &fname);
                if (m->filter_count == 0 && fname) {
                    snprintf(m->first_filter_name, sizeof(m->first_filter_name), "%s", fname);
                }
                assert(d->message_iter_next(&fs));
                d->message_iter_recurse(&fs, &parr);
                int pi = 0;
                while (d->message_iter_get_arg_type(&parr) == DBUS_TYPE_STRUCT) {
                    dbus_message_iter ps;
                    d->message_iter_recurse(&parr, &ps);
                    uint32_t kind = 99u;
                    const char *pat = NULL;
                    d->message_iter_get_basic(&ps, &kind);
                    assert(kind == 0u);
                    assert(d->message_iter_next(&ps));
                    d->message_iter_get_basic(&ps, &pat);
                    if (m->filter_count == 0 && pat) {
                        if (pi == 0) {
                            snprintf(m->first_pattern, sizeof(m->first_pattern), "%s", pat);
                        } else if (pi == 1) {
                            snprintf(m->second_pattern, sizeof(m->second_pattern), "%s", pat);
                        }
                    }
                    pi++;
                    d->message_iter_next(&parr);
                }
                m->filter_count++;
                d->message_iter_next(&arr);
            }
        }
        d->message_iter_next(&dict);
    }
}

static void *mock_portal_thread(void *arg) {
    mock_portal *m = (mock_portal *)arg;
    const mock_dbus_api *d = &m->dbus;
    const char *addr = getenv("DBUS_SESSION_BUS_ADDRESS");
    assert(addr && addr[0]);

    dbus_error err;
    d->error_init(&err);
    dbus_connection *conn = d->connection_open_private(addr, &err);
    assert(conn);
    d->connection_set_exit_on_disconnect(conn, DBUS_FALSE);
    assert(d->bus_register(conn, &err));
    int rn = d->bus_request_name(conn, "org.freedesktop.portal.Desktop", 0u, &err);
    assert(rn == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER);
    d->error_free(&err);

    pthread_mutex_lock(&m->lock);
    m->ready = true;
    pthread_cond_broadcast(&m->cond);
    pthread_mutex_unlock(&m->lock);

    for (;;) {
        pthread_mutex_lock(&m->lock);
        bool stop = m->stop;
        pthread_mutex_unlock(&m->lock);
        if (stop) {
            break;
        }
        dbus_message *msg = d->connection_pop_message(conn);
        if (!msg) {
            if (!d->connection_read_write(conn, 25)) {
                break;
            }
            continue;
        }
        const char *method = NULL;
        if (d->message_is_method_call(msg, "org.freedesktop.portal.FileChooser", "OpenFile")) {
            method = "OpenFile";
        } else if (d->message_is_method_call(msg, "org.freedesktop.portal.FileChooser", "SaveFile")) {
            method = "SaveFile";
        }
        if (method) {
            char token[128];
            pthread_mutex_lock(&m->lock);
            parse_portal_call(m, msg, method, token, sizeof(token));
            uint32_t resp = m->response_code;
            const char *uris[4];
            size_t n_uris = m->uri_count;
            for (size_t i = 0; i < n_uris; i++) {
                uris[i] = m->uris[i];
            }
            pthread_mutex_unlock(&m->lock);

            const char *sender = d->message_get_sender(msg);
            char clean_sender[128];
            size_t si = 0u;
            for (const char *p = sender && sender[0] == ':' ? sender + 1 : sender;
                 p && *p && si + 1u < sizeof(clean_sender); p++) {
                clean_sender[si++] = (*p == '.') ? '_' : *p;
            }
            clean_sender[si] = '\0';

            char req_path[320];
            snprintf(req_path, sizeof(req_path),
                     "/org/freedesktop/portal/desktop/request/%s/%s",
                     clean_sender, token);
            const char *req_path_ptr = req_path;

            dbus_message *reply = d->message_new_method_return(msg);
            assert(reply);
            dbus_message_iter rit;
            d->message_iter_init_append(reply, &rit);
            assert(d->message_iter_append_basic(&rit, DBUS_TYPE_OBJECT_PATH, &req_path_ptr));
            assert(d->connection_send(conn, reply, NULL));
            d->message_unref(reply);

            dbus_message *sig = d->message_new_signal(
                req_path, "org.freedesktop.portal.Request", "Response");
            assert(sig);
            dbus_message_iter sit, dict, entry, var, arr;
            d->message_iter_init_append(sig, &sit);
            assert(d->message_iter_append_basic(&sit, DBUS_TYPE_UINT32, &resp));
            assert(d->message_iter_open_container(&sit, DBUS_TYPE_ARRAY, "{sv}", &dict));
            if (resp == 0u) {
                const char *k = "uris";
                assert(d->message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry));
                assert(d->message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k));
                assert(d->message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "as", &var));
                assert(d->message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr));
                for (size_t i = 0; i < n_uris; i++) {
                    assert(d->message_iter_append_basic(&arr, DBUS_TYPE_STRING, &uris[i]));
                }
                assert(d->message_iter_close_container(&var, &arr));
                assert(d->message_iter_close_container(&entry, &var));
                assert(d->message_iter_close_container(&dict, &entry));
            }
            assert(d->message_iter_close_container(&sit, &dict));
            assert(d->connection_send(conn, sig, NULL));
            d->connection_flush(conn);
            d->message_unref(sig);
        }
        d->message_unref(msg);
    }

    d->bus_release_name(conn, "org.freedesktop.portal.Desktop", &err);
    d->error_free(&err);
    d->connection_close(conn);
    d->connection_unref(conn);
    return NULL;
}

typedef struct done_capture {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool finished;
    wui_tk_status status;
    char *paths[4];
    size_t count;
} done_capture;

static void capture_done(void *userdata, const wui_tk_file_dialog_result *result) {
    done_capture *cap = (done_capture *)userdata;
    pthread_mutex_lock(&cap->lock);
    cap->status = result->status;
    cap->count = result->count;
    for (size_t i = 0; i < result->count && i < 4u; i++) {
        cap->paths[i] = strdup(result->paths[i]);
        assert(cap->paths[i] != NULL);
    }
    cap->finished = true;
    pthread_cond_broadcast(&cap->cond);
    pthread_mutex_unlock(&cap->lock);
}

static void capture_wait(done_capture *cap) {
    pthread_mutex_lock(&cap->lock);
    while (!cap->finished) {
        pthread_cond_wait(&cap->cond, &cap->lock);
    }
    pthread_mutex_unlock(&cap->lock);
}

static void capture_reset(done_capture *cap) {
    for (size_t i = 0; i < cap->count && i < 4u; i++) {
        free(cap->paths[i]);
        cap->paths[i] = NULL;
    }
    cap->count = 0u;
    cap->finished = false;
    cap->status = WUI_TK_ERR_IO;
}

static void linux_no_bus_test(void) {
    int calls = 0;
    const char *prev_bus = getenv("DBUS_SESSION_BUS_ADDRESS");
    const char *prev_run = getenv("XDG_RUNTIME_DIR");
    char *saved_bus = prev_bus ? strdup(prev_bus) : NULL;
    char *saved_run = prev_run ? strdup(prev_run) : NULL;

    unsetenv("DBUS_SESSION_BUS_ADDRESS");
    unsetenv("XDG_RUNTIME_DIR");

    wui_tk_file_dialog_request req = {
        .kind = WUI_TK_FILE_DIALOG_OPEN,
        .done = unused_done,
        .userdata = &calls,
    };
    assert(wui_tk_file_dialog_show(&req) == WUI_TK_ERR_UNSUPPORTED);
    assert(calls == 0);

    if (saved_bus) {
        setenv("DBUS_SESSION_BUS_ADDRESS", saved_bus, 1);
        free(saved_bus);
    }
    if (saved_run) {
        setenv("XDG_RUNTIME_DIR", saved_run, 1);
        free(saved_run);
    }
}

static void portal_run(mock_portal *m, done_capture *cap,
                       uint32_t code, const char *u0, const char *u1,
                       wui_tk_file_dialog_request req) {
    pthread_mutex_lock(&m->lock);
    m->response_code = code;
    m->uris[0] = u0;
    m->uris[1] = u1;
    m->uri_count = (u0 != NULL) + (u1 != NULL);
    pthread_mutex_unlock(&m->lock);
    req.done = capture_done;
    req.userdata = cap;
    assert(wui_tk_file_dialog_show(&req) == WUI_TK_OK);
    capture_wait(cap);
}

static void linux_portal_mock_test(void) {
    mock_portal portal = {0};
    assert(load_mock_dbus(&portal.dbus));
    assert(pthread_mutex_init(&portal.lock, NULL) == 0);
    assert(pthread_cond_init(&portal.cond, NULL) == 0);

    pthread_t tid;
    assert(pthread_create(&tid, NULL, mock_portal_thread, &portal) == 0);

    pthread_mutex_lock(&portal.lock);
    while (!portal.ready) {
        pthread_cond_wait(&portal.cond, &portal.lock);
    }
    pthread_mutex_unlock(&portal.lock);

    done_capture cap = {0};
    assert(pthread_mutex_init(&cap.lock, NULL) == 0);
    assert(pthread_cond_init(&cap.cond, NULL) == 0);

    /* 1. Single OpenFile with filters, X11 parent, and percent-encoded Turkish UTF-8 path. */
    static const wui_tk_file_filter filters[] = {
        { .name = "Text files", .patterns = "*.txt; *.md" },
        { .name = "All files", .patterns = "*" },
    };
    portal_run(&portal, &cap, 0u, "file:///tmp/notlar/%C4%9F_%C4%B1.txt", NULL,
               (wui_tk_file_dialog_request){
                   .kind = WUI_TK_FILE_DIALOG_OPEN,
                   .parent = { .kind = WUI_TK_NATIVE_WINDOW_X11, .handle = 0x1a2bu },
                   .title = "Open Note",
                   .accept_label = "Open",
                   .default_dir = "/tmp/notlar",
                   .filters = filters,
                   .filter_count = 2u,
               });
    assert(cap.status == WUI_TK_OK && cap.count == 1u);
    assert(strcmp(cap.paths[0], "/tmp/notlar/\xc4\x9f_\xc4\xb1.txt") == 0);
    assert(strcmp(portal.method, "OpenFile") == 0);
    assert(strcmp(portal.parent, "x11:1a2b") == 0);
    assert(strcmp(portal.title, "Open Note") == 0);
    assert(strcmp(portal.accept_label, "Open") == 0);
    assert(strcmp(portal.current_folder, "/tmp/notlar") == 0 && portal.current_folder_nul);
    assert(!portal.multiple && !portal.directory && portal.filter_count == 2);
    assert(strcmp(portal.first_filter_name, "Text files") == 0);
    assert(strcmp(portal.first_pattern, "*.txt") == 0);
    assert(strcmp(portal.second_pattern, "*.md") == 0);
    capture_reset(&cap);

    /* 2. Multi-select OpenFile with Wayland foreign handle and file://localhost/ URI. */
    portal_run(&portal, &cap, 0u, "file://localhost/tmp/a%20b.txt", "file:///tmp/c.txt",
               (wui_tk_file_dialog_request){
                   .kind = WUI_TK_FILE_DIALOG_OPEN,
                   .flags = WUI_TK_FILE_DIALOG_MULTIPLE,
                   .parent = { .kind = WUI_TK_NATIVE_WINDOW_WAYLAND, .ptr = "tok-7" },
               });
    assert(cap.status == WUI_TK_OK && cap.count == 2u);
    assert(strcmp(cap.paths[0], "/tmp/a b.txt") == 0);
    assert(strcmp(cap.paths[1], "/tmp/c.txt") == 0);
    assert(strcmp(portal.parent, "wayland:tok-7") == 0);
    assert(portal.multiple && !portal.directory);
    capture_reset(&cap);

    /* 3. OpenFolder sets directory = true. */
    portal_run(&portal, &cap, 0u, "file:///tmp/project", NULL,
               (wui_tk_file_dialog_request){ .kind = WUI_TK_FILE_DIALOG_OPEN_FOLDER });
    assert(cap.status == WUI_TK_OK && cap.count == 1u);
    assert(strcmp(cap.paths[0], "/tmp/project") == 0);
    assert(strcmp(portal.method, "OpenFile") == 0 && portal.directory);
    capture_reset(&cap);

    /* 4. SaveFile sends current_name, current_folder, and filters. */
    portal_run(&portal, &cap, 0u, "file:///tmp/saved.txt", NULL,
               (wui_tk_file_dialog_request){
                   .kind = WUI_TK_FILE_DIALOG_SAVE,
                   .title = "Save As",
                   .accept_label = "Save",
                   .default_dir = "/tmp",
                   .default_name = "Untitled.txt",
                   .filters = filters,
                   .filter_count = 2u,
               });
    assert(cap.status == WUI_TK_OK && cap.count == 1u);
    assert(strcmp(cap.paths[0], "/tmp/saved.txt") == 0);
    assert(strcmp(portal.method, "SaveFile") == 0);
    assert(strcmp(portal.current_name, "Untitled.txt") == 0);
    assert(strcmp(portal.current_folder, "/tmp") == 0 && portal.current_folder_nul);
    capture_reset(&cap);

    /* 5. A name with bytes that are not UTF-8 reaches the dialog without them. libdbus would abort
     * the process for such a string. */
    static const wui_tk_file_filter latin1_filters[] = { { .name = "B\xfc" "cher", .patterns = "*.\xfc" "b" } };
    portal_run(&portal, &cap, 0u, "file:///tmp/saved.txt", NULL,
               (wui_tk_file_dialog_request){
                   .kind = WUI_TK_FILE_DIALOG_SAVE,
                   .title = "Save caf\xe9",
                   .accept_label = "S\xe4ve",
                   .default_name = "caf\xe9.txt",
                   .filters = latin1_filters,
                   .filter_count = 1u,
               });
    assert(cap.status == WUI_TK_OK && cap.count == 1u);
    assert(strcmp(portal.title, "Save caf") == 0);
    assert(strcmp(portal.accept_label, "Sve") == 0);
    assert(strcmp(portal.current_name, "caf.txt") == 0);
    assert(strcmp(portal.first_filter_name, "Bcher") == 0);
    assert(strcmp(portal.first_pattern, "*.b") == 0);
    capture_reset(&cap);

    /* 6. Cancel response (code = 1) maps to WUI_TK_ERR_NOT_FOUND. */
    portal_run(&portal, &cap, 1u, NULL, NULL,
               (wui_tk_file_dialog_request){ .kind = WUI_TK_FILE_DIALOG_OPEN });
    assert(cap.status == WUI_TK_ERR_NOT_FOUND && cap.count == 0u);
    capture_reset(&cap);

    /* Stop mock portal so org.freedesktop.portal.Desktop is absent, then verify
     * wui_tk_file_dialog_show() fails synchronously with WUI_TK_ERR_UNSUPPORTED. */
    pthread_mutex_lock(&portal.lock);
    portal.stop = true;
    pthread_mutex_unlock(&portal.lock);
    pthread_join(tid, NULL);

    int calls = 0;
    wui_tk_file_dialog_request req = {
        .kind = WUI_TK_FILE_DIALOG_OPEN,
        .done = unused_done,
        .userdata = &calls,
    };
    assert(wui_tk_file_dialog_show(&req) == WUI_TK_ERR_UNSUPPORTED);
    assert(calls == 0);

    pthread_cond_destroy(&cap.cond);
    pthread_mutex_destroy(&cap.lock);
    pthread_cond_destroy(&portal.cond);
    pthread_mutex_destroy(&portal.lock);
    dlclose(portal.dbus.lib);
}

#endif /* __linux__ */

int main(int argc, char **argv) {
    validation_test();
#if defined(__linux__)
    if (argc > 1 && strcmp(argv[1], "--portal-mock") == 0) {
        linux_portal_mock_test();
        puts("PASS: file_dialog portal mock tests");
        return 0;
    }
    linux_no_bus_test();
#else
    (void)argc;
    (void)argv;
#endif
    puts("PASS: file_dialog tests");
    return 0;
}
