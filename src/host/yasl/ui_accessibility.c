#define _GNU_SOURCE

#include "host/yasl/internal.h"

#ifdef WUI_TK_ENABLE_ACCESSIBILITY

#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "host/yasl/accessibility_internal.h"
#include "wui_tk/accessibility.h"
#include "wui_tk/platform.h"

struct queued_action {
    struct queued_action *next;
    wui_tk_accessibility_action_request request;
    char *value;
};

struct popup_accessibility {
    wui_tk_accessibility_provider provider;
    wui_tk_accessibility_tree tree;
};

struct wui_tk_yasl_accessibility {
    wui_tk_yasl_window *window;
    wui_tk_accessibility_provider provider;
    wui_tk_accessibility_tree tree;
    struct popup_accessibility popups[WUI_TK_MENU_MAX_LEVELS];
    pthread_mutex_t mutex;
    struct queued_action *head;
    struct queued_action *tail;
    int event_fd;
    int event_wr;
    int event_watch;
    bool active;
    bool stopped;
    bool refresh;
};

static void queued_action_free(struct queued_action *action)
{
    if (!action) {
        return;
    }
    free(action->value);
    free(action);
}

static void wake_owner_locked(struct wui_tk_yasl_accessibility *accessibility)
{
    if (accessibility->event_wr < 0) {
        return;
    }
    uint64_t wake = 1;
    /* The owner closes this fd under the same mutex, so the write never reaches a closed fd. */
    ssize_t ignored = write(accessibility->event_wr, &wake, sizeof(wake));
    (void)ignored;
}

static void action_sink(
    void *userdata,
    const wui_tk_accessibility_action_request *request)
{
    struct wui_tk_yasl_accessibility *accessibility = userdata;
    if (!accessibility || !request) {
        return;
    }
    if (!request->node_id && !request->action) {
        pthread_mutex_lock(&accessibility->mutex);
        if (accessibility->active) {
            accessibility->refresh = true;
            wake_owner_locked(accessibility);
        }
        pthread_mutex_unlock(&accessibility->mutex);
        return;
    }
    if (!request->node_id || !request->action) {
        return;
    }

    struct queued_action *action = calloc(1, sizeof(*action));
    if (!action) {
        return;
    }
    action->request = *request;
    if (request->value) {
        action->value = strdup(request->value);
        if (!action->value) {
            free(action);
            return;
        }
        action->request.value = action->value;
    }

    pthread_mutex_lock(&accessibility->mutex);
    if (!accessibility->active) {
        pthread_mutex_unlock(&accessibility->mutex);
        queued_action_free(action);
        return;
    }
    if (accessibility->tail) {
        accessibility->tail->next = action;
    } else {
        accessibility->head = action;
    }
    accessibility->tail = action;
    wake_owner_locked(accessibility);
    pthread_mutex_unlock(&accessibility->mutex);
}

static void actions_ready(void *userdata, int fd, short revents)
{
    (void)revents;
    struct wui_tk_yasl_accessibility *accessibility = userdata;
    uint64_t wake;
    while (read(fd, &wake, sizeof(wake)) > 0) {
    }

    pthread_mutex_lock(&accessibility->mutex);
    struct queued_action *actions = accessibility->head;
    accessibility->head = NULL;
    accessibility->tail = NULL;
    bool refresh = accessibility->refresh;
    accessibility->refresh = false;
    pthread_mutex_unlock(&accessibility->mutex);

    wui_tk_yasl_window *window = accessibility->window;
    /* The next frame publishes the snapshot. */
    if (refresh && !accessibility->stopped) {
        wui_tk_yasl_window_redraw(window);
    }
    while (actions) {
        struct queued_action *next = actions->next;
        if (!wui_tk_yasl_window_closed(window) && !accessibility->stopped) {
            bool handled = wui_tk_accessibility_dispatch_surface_action(
                &wui_tk_yasl_ui_ptr(window)->screen, &actions->request);
            for (int i = 0; !handled && i < wui_tk_yasl_ui_ptr(window)->menu_popups; i++) {
                handled = wui_tk_accessibility_dispatch_action(
                    &wui_tk_yasl_ui_ptr(window)->menu_popup[i].root, &actions->request);
            }
        }
        queued_action_free(actions);
        actions = next;
        if (wui_tk_yasl_window_closed(window) ||
            wui_tk_yasl_ui_ptr(window)->accessibility != accessibility ||
            accessibility->stopped) {
            while (actions) {
                struct queued_action *rem = actions->next;
                queued_action_free(actions);
                actions = rem;
            }
            break;
        }
    }
}

static void accessibility_stop_instance(
    struct wui_tk_yasl_accessibility *accessibility)
{
    if (!accessibility || accessibility->stopped) {
        return;
    }
    accessibility->stopped = true;
    wui_tk_accessibility_provider_detach(&accessibility->provider);
    for (int i = 0; i < WUI_TK_MENU_MAX_LEVELS; i++) {
        wui_tk_accessibility_provider_detach(&accessibility->popups[i].provider);
        wui_tk_accessibility_tree_clear(&accessibility->popups[i].tree);
    }

    int event_watch = accessibility->event_watch;
    accessibility->event_watch = -1;
    if (event_watch >= 0) {
        yasl_loop_del_fd(wui_tk_yasl_window_host(accessibility->window)->loop, event_watch);
    }

    pthread_mutex_lock(&accessibility->mutex);
    accessibility->active = false;
    struct queued_action *actions = accessibility->head;
    accessibility->head = NULL;
    accessibility->tail = NULL;
    int event_fd = accessibility->event_fd;
    int event_wr = accessibility->event_wr;
    accessibility->event_fd = -1;
    accessibility->event_wr = -1;
    if (event_fd >= 0) {
        close(event_fd);
    }
    if (event_wr >= 0 && event_wr != event_fd) {
        close(event_wr);
    }
    pthread_mutex_unlock(&accessibility->mutex);

    while (actions) {
        struct queued_action *next = actions->next;
        queued_action_free(actions);
        actions = next;
    }
}

void wui_tk_yasl_accessibility_stop(wui_tk_yasl_window *window)
{
    if (window) {
        accessibility_stop_instance(wui_tk_yasl_ui_ptr(window)->accessibility);
    }
}

static void accessibility_free(struct wui_tk_yasl_accessibility *accessibility)
{
    if (!accessibility) {
        return;
    }
    accessibility_stop_instance(accessibility);
    wui_tk_accessibility_tree_destroy(&accessibility->tree);
    for (int i = 0; i < WUI_TK_MENU_MAX_LEVELS; i++) {
        wui_tk_accessibility_tree_destroy(&accessibility->popups[i].tree);
    }
    pthread_mutex_destroy(&accessibility->mutex);
    free(accessibility);
}

void wui_tk_yasl_accessibility_create(wui_tk_yasl_window *window)
{
    struct yasl_surface *surface = wui_tk_yasl_window_surface(window);
    wui_tk_yasl_host *host = wui_tk_yasl_window_host(window);
    if (!window || !host || !host->loop || !surface ||
        wui_tk_yasl_ui_ptr(window)->accessibility) {
        return;
    }
    const wui_tk_accessibility_provider_ops *ops =
        wui_tk_yasl_accessibility_provider_ops();
    if (!ops) {
        return;
    }

    struct wui_tk_yasl_accessibility *accessibility =
        calloc(1, sizeof(*accessibility));
    if (!accessibility) {
        return;
    }
    accessibility->window = window;
    accessibility->event_fd = -1;
    accessibility->event_wr = -1;
    accessibility->event_watch = -1;
    if (pthread_mutex_init(&accessibility->mutex, NULL) != 0) {
        free(accessibility);
        return;
    }

    accessibility->event_fd = wui_tk_platform_eventfd(&accessibility->event_wr);
    if (accessibility->event_fd < 0) {
        goto fail;
    }
    accessibility->event_watch = yasl_loop_add_fd(
        host->loop, accessibility->event_fd, POLLIN,
        actions_ready, accessibility);
    if (accessibility->event_watch < 0) {
        goto fail;
    }

    accessibility->active = true;
    wui_tk_yasl_accessibility_set_loop(host->loop);
    if (!wui_tk_accessibility_provider_attach(
            &accessibility->provider, ops,
            wui_tk_yasl_accessibility_native_handle(surface),
            action_sink, accessibility)) {
        goto fail;
    }
    wui_tk_yasl_ui_ptr(window)->accessibility = accessibility;
    return;

fail:
    accessibility_free(accessibility);
}

void wui_tk_yasl_accessibility_destroy(wui_tk_yasl_window *window)
{
    if (!window || !wui_tk_yasl_ui_ptr(window)->accessibility) {
        return;
    }
    struct wui_tk_yasl_accessibility *accessibility =
        wui_tk_yasl_ui_ptr(window)->accessibility;
    wui_tk_yasl_ui_ptr(window)->accessibility = NULL;
    accessibility_free(accessibility);
}

void wui_tk_yasl_accessibility_publish(wui_tk_yasl_window *window)
{
    if (!window || !wui_tk_yasl_ui_ptr(window)->accessibility ||
        wui_tk_yasl_window_closed(window)) {
        return;
    }
    struct wui_tk_yasl_accessibility *accessibility =
        wui_tk_yasl_ui_ptr(window)->accessibility;
    if (!wui_tk_accessibility_provider_is_active(&accessibility->provider)) {
        return;
    }
    if (!wui_tk_accessibility_tree_build_surface(
            &wui_tk_yasl_ui_ptr(window)->screen, &accessibility->tree)) {
        return;
    }
    wui_tk_accessibility_provider_publish_snapshot(
        &accessibility->provider, &accessibility->tree);
    for (int i = 0; i < wui_tk_yasl_ui_ptr(window)->menu_popups; i++) {
        struct wui_tk_yasl_menu_popup *popup = &wui_tk_yasl_ui_ptr(window)->menu_popup[i];
        struct popup_accessibility *popup_accessibility =
            &accessibility->popups[i];
        if (!popup->surface || !popup_accessibility->provider.instance) {
            continue;
        }
        if (!wui_tk_accessibility_provider_is_active(&popup_accessibility->provider)) {
            continue;
        }
        /* The frame path already prepared the popup. A prepare here would
         * run layout a second time inside the publish. */
        if (!wui_tk_accessibility_tree_build(
                &popup->root, &popup_accessibility->tree)) {
            continue;
        }
        wui_tk_accessibility_provider_publish_snapshot(
            &popup_accessibility->provider, &popup_accessibility->tree);
    }
}

void wui_tk_yasl_accessibility_menu_popup_open(
    wui_tk_yasl_window *window,
    int depth)
{
    wui_tk_yasl_host *host = wui_tk_yasl_window_host(window);
    if (!window || !host || !host->loop ||
        depth < 0 || depth >= WUI_TK_MENU_MAX_LEVELS ||
        !wui_tk_yasl_ui_ptr(window)->accessibility ||
        wui_tk_yasl_ui_ptr(window)->accessibility->stopped) {
        return;
    }
    struct wui_tk_yasl_accessibility *accessibility =
        wui_tk_yasl_ui_ptr(window)->accessibility;
    struct wui_tk_yasl_menu_popup *popup = &wui_tk_yasl_ui_ptr(window)->menu_popup[depth];
    struct popup_accessibility *popup_accessibility =
        &accessibility->popups[depth];
    const wui_tk_accessibility_provider_ops *ops =
        wui_tk_yasl_accessibility_provider_ops();
    if (!popup->surface || !ops) {
        return;
    }
    wui_tk_yasl_accessibility_set_loop(host->loop);
    if (!wui_tk_accessibility_provider_attach(
            &popup_accessibility->provider, ops,
            wui_tk_yasl_accessibility_native_handle(popup->surface),
            action_sink, accessibility)) {
        return;
    }
    wui_tk_yasl_accessibility_set_menu_popup_depth(
        &popup_accessibility->provider, depth);
    if (!wui_tk_accessibility_provider_is_active(&popup_accessibility->provider)) {
        return;
    }
    /* open_popup() resized the popup surface, and a resize lays it out. A
     * prepare here would run layout a second time inside the publish. */
    if (wui_tk_accessibility_tree_build(&popup->root, &popup_accessibility->tree)) {
        wui_tk_accessibility_provider_publish_snapshot(
            &popup_accessibility->provider, &popup_accessibility->tree);
    }
}

void wui_tk_yasl_accessibility_menu_popup_close(
    wui_tk_yasl_window *window,
    int depth)
{
    if (!window || !wui_tk_yasl_ui_ptr(window)->accessibility ||
        depth < 0 || depth >= WUI_TK_MENU_MAX_LEVELS) {
        return;
    }
    struct popup_accessibility *popup =
        &wui_tk_yasl_ui_ptr(window)->accessibility->popups[depth];
    wui_tk_accessibility_provider_detach(&popup->provider);
    wui_tk_accessibility_tree_clear(&popup->tree);
}

#else /* !WUI_TK_ENABLE_ACCESSIBILITY */

void wui_tk_yasl_accessibility_create(wui_tk_yasl_window *window)
{
    (void)window;
}

void wui_tk_yasl_accessibility_stop(wui_tk_yasl_window *window)
{
    (void)window;
}

void wui_tk_yasl_accessibility_destroy(wui_tk_yasl_window *window)
{
    (void)window;
}

void wui_tk_yasl_accessibility_publish(wui_tk_yasl_window *window)
{
    (void)window;
}

void wui_tk_yasl_accessibility_menu_popup_open(
    wui_tk_yasl_window *window,
    int depth)
{
    (void)window;
    (void)depth;
}

void wui_tk_yasl_accessibility_menu_popup_close(
    wui_tk_yasl_window *window,
    int depth)
{
    (void)window;
    (void)depth;
}

#endif /* WUI_TK_ENABLE_ACCESSIBILITY */
