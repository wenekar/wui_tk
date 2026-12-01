#define _GNU_SOURCE
#include "common/backend.h"
#include "common/desktop.h"
#include "platform/freedesktop/dbus.h"
#include "common/private_desktop.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if YASL_HAS_DBUS
#include <dbus/dbus.h>
#include <pthread.h>
#endif

static int mock_double_click_ms;

static int get_mock_double_click_ms(const struct yasl_private_display *d)
{
    (void)d;
    return mock_double_click_ms;
}

static void test_appearance_fallback(void)
{
    const struct yasl_private_backend_ops ops = {
        .display_double_click_ms = get_mock_double_click_ms,
    };
    struct yasl_private_display display = {.ops = &ops};

    assert(yasl_get_appearance() == 0);
    assert(yasl_get_double_click_ms() == YASL_PRIVATE_DOUBLE_CLICK_MS_DEFAULT);
    assert(yasl_private_display_double_click_ms(NULL) == YASL_PRIVATE_DOUBLE_CLICK_MS_DEFAULT);
    mock_double_click_ms = 325;
    assert(yasl_private_display_double_click_ms(&display) == 325);
    mock_double_click_ms = 0;
    assert(yasl_private_display_double_click_ms(&display) == YASL_PRIVATE_DOUBLE_CLICK_MS_DEFAULT);
    mock_double_click_ms = -10;
    assert(yasl_private_display_double_click_ms(&display) == YASL_PRIVATE_DOUBLE_CLICK_MS_DEFAULT);
    mock_double_click_ms = 10001;
    assert(yasl_private_display_double_click_ms(&display) == YASL_PRIVATE_DOUBLE_CLICK_MS_DEFAULT);
    assert(portal_double_click_ms() == 0);

    assert(yasl_private_display_appearance(NULL) == 0);
    unsetenv("GTK_THEME");
    assert(desktop_appearance() == 0);
    assert(yasl_private_display_appearance(&display) == 0);
    setenv("GTK_THEME", "Adwaita:dark", 1);
    assert(desktop_appearance() == YASL_PRIVATE_APPEARANCE_DARK);
    assert(yasl_private_display_appearance(&display) == YASL_PRIVATE_APPEARANCE_DARK);
    setenv("GTK_THEME", "HighContrast", 1);
    assert(desktop_appearance() == YASL_PRIVATE_APPEARANCE_HIGH_CONTRAST);
    assert(yasl_private_display_appearance(&display) == YASL_PRIVATE_APPEARANCE_HIGH_CONTRAST);
    setenv("GTK_THEME", "HighContrastInverse", 1);
    assert(desktop_appearance() ==
           (YASL_PRIVATE_APPEARANCE_HIGH_CONTRAST | YASL_PRIVATE_APPEARANCE_DARK));
    assert(yasl_private_display_appearance(&display) ==
           (YASL_PRIVATE_APPEARANCE_HIGH_CONTRAST | YASL_PRIVATE_APPEARANCE_DARK));
    unsetenv("GTK_THEME");
}

#if YASL_HAS_DBUS
static dbus_int32_t fake_slot = -1;

/* Fake Settings portal on a private session bus. */
struct fake_bus {
    DBusConnection *conn;
    _Atomic bool read_one;
    _Atomic bool kde;
    _Atomic bool stop;
};

static void reply_setting(DBusConnection *c, DBusMessage *msg, bool nested)
{
    const char *ns = NULL, *key = NULL;
    dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &ns, DBUS_TYPE_STRING, &key,
                          DBUS_TYPE_INVALID);
    struct fake_bus *fb = dbus_connection_get_data(c, fake_slot);
    dbus_uint32_t value = 1;
    dbus_int32_t gnome_ms = 333;
    const char *kde_ms = "250";
    int type = DBUS_TYPE_UINT32;
    const void *data = &value;
    if (!ns || !key) {
        type = DBUS_TYPE_INVALID;
    } else if (strcmp(ns, "org.freedesktop.appearance") == 0 &&
               (strcmp(key, "color-scheme") == 0 || strcmp(key, "contrast") == 0)) {
    } else if (strcmp(ns, "org.gnome.desktop.peripherals.mouse") == 0 &&
               strcmp(key, "double-click") == 0) {
        type = DBUS_TYPE_INT32;
        data = &gnome_ms;
    } else if (fb->kde && strcmp(ns, "org.kde.kdeglobals.KDE") == 0 &&
               strcmp(key, "DoubleClickInterval") == 0) {
        type = DBUS_TYPE_STRING;
        data = &kde_ms;
    } else {
        type = DBUS_TYPE_INVALID;
    }
    if (type == DBUS_TYPE_INVALID) {
        DBusMessage *err = dbus_message_new_error(msg,
                "org.freedesktop.portal.Error.NotFound", "Requested setting not found");
        dbus_connection_send(c, err, NULL);
        dbus_message_unref(err);
        return;
    }
    DBusMessage *reply = dbus_message_new_method_return(msg);
    DBusMessageIter it, outer, inner;
    const char signature[2] = {(char)type, '\0'};
    dbus_message_iter_init_append(reply, &it);
    if (nested) {
        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "v", &outer);
        dbus_message_iter_open_container(&outer, DBUS_TYPE_VARIANT, signature, &inner);
        dbus_message_iter_append_basic(&inner, type, data);
        dbus_message_iter_close_container(&outer, &inner);
        dbus_message_iter_close_container(&it, &outer);
    } else {
        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, signature, &outer);
        dbus_message_iter_append_basic(&outer, type, data);
        dbus_message_iter_close_container(&it, &outer);
    }
    dbus_connection_send(c, reply, NULL);
    dbus_message_unref(reply);
}

static void *serve(void *ud)
{
    struct fake_bus *fb = ud;
    while (!fb->stop && dbus_connection_read_write(fb->conn, 50)) {
        DBusMessage *msg;
        while ((msg = dbus_connection_pop_message(fb->conn))) {
            if (dbus_message_is_method_call(msg, "org.freedesktop.portal.Settings", "ReadOne")) {
                if (fb->read_one) {
                    reply_setting(fb->conn, msg, false);
                } else {
                    DBusMessage *err = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_METHOD, "old");
                    dbus_connection_send(fb->conn, err, NULL);
                    dbus_message_unref(err);
                }
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.portal.Settings", "Read")) {
                reply_setting(fb->conn, msg, true);
            }
            dbus_message_unref(msg);
        }
    }
    return NULL;
}

struct read_worker { bool ok; };

static void *read_settings(void *ud)
{
    struct read_worker *worker = ud;
    for (int i = 0; i < 8; i++)
        if (portal_double_click_ms() != 333)
            worker->ok = false;
    return NULL;
}

static void test_bus(const char *address)
{
    DBusError err;
    dbus_error_init(&err);
    struct fake_bus fb = {.read_one = true};
    fb.conn = dbus_connection_open_private(address, &err);
    assert(fb.conn && dbus_bus_register(fb.conn, &err));
    assert(dbus_connection_allocate_data_slot(&fake_slot));
    assert(dbus_connection_set_data(fb.conn, fake_slot, &fb, NULL));
    assert(dbus_bus_request_name(fb.conn, "org.freedesktop.portal.Desktop", 0, &err) ==
           DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER);
    pthread_t thread;
    assert(pthread_create(&thread, NULL, serve, &fb) == 0);

    struct yasl_private_display display = {0};

    /* Portal settings override GTK_THEME through ReadOne or the older Read method. */
    setenv("GTK_THEME", "Adwaita", 1);
    uint32_t want = YASL_PRIVATE_APPEARANCE_DARK | YASL_PRIVATE_APPEARANCE_HIGH_CONTRAST;
    assert(desktop_appearance() == want);
    assert(yasl_private_display_appearance(&display) == want);
    fb.read_one = false;
    assert(desktop_appearance() == want);
    assert(yasl_private_display_appearance(&display) == want);
    unsetenv("GTK_THEME");

    /* Concurrent callers share one connection and receive the same result. */
    struct read_worker workers[3] = {{.ok = true}, {.ok = true}, {.ok = true}};
    pthread_t threads[3];
    for (int i = 0; i < 3; i++)
        assert(pthread_create(&threads[i], NULL, read_settings, &workers[i]) == 0);
    for (int i = 0; i < 3; i++) {
        pthread_join(threads[i], NULL);
        assert(workers[i].ok);
    }

    /* A KDE string value overrides the GNOME integer key. */
    assert(portal_double_click_ms() == 333);
    fb.kde = true;
    assert(portal_double_click_ms() == 250);
    fb.read_one = true;
    assert(portal_double_click_ms() == 250);

    fb.stop = true;
    pthread_join(thread, NULL);
    dbus_connection_close(fb.conn);
    dbus_connection_unref(fb.conn);
    dbus_connection_free_data_slot(&fake_slot);
}
#endif

int main(void)
{
    /* Hide the session bus so desktop appearance and double-click queries use fallbacks. */
    char *address = getenv("DBUS_SESSION_BUS_ADDRESS");
    address = address ? strdup(address) : NULL;
    unsetenv("DBUS_SESSION_BUS_ADDRESS");
    unsetenv("XDG_RUNTIME_DIR");
    test_appearance_fallback();
#if YASL_HAS_DBUS
    if (address) {
        setenv("DBUS_SESSION_BUS_ADDRESS", address, 1);
        test_bus(address);
    } else {
        printf("Skipping D-Bus checks: no session bus.\n");
    }
#endif
    free(address);
    printf("Desktop tests passed.\n");
    return 0;
}
