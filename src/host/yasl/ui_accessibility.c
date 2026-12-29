#define _GNU_SOURCE

#include "host/yasl/internal.h"

#ifdef WUI_TK_ENABLE_ACCESSIBILITY

#include <errno.h>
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

#define WUI_TK_YASL_A11Y_ACTIVE_INTERVAL_NS WUI_TK_MS_TO_NS(50)
#define WUI_TK_YASL_A11Y_IDLE_INTERVAL_NS   WUI_TK_MS_TO_NS(250)

struct wui_tk_yasl_accessibility {
    wui_tk_yasl_window *window;
    wui_tk_accessibility_provider provider;
    wui_tk_accessibility_tree tree;
    struct popup_accessibility popups[WUI_TK_MENU_MAX_LEVELS];
    pthread_mutex_t mutex;
    struct queued_action *head;
    struct queued_action *tail;
    uint64_t publish_timer;
    uint64_t last_publish_ns;
    uint64_t last_state_sig;
    uint64_t last_scene_sig;
    int event_fd;
    int event_wr;
    int event_watch;
    bool active;
    bool stopped;
    bool refresh;
    bool published_once;
    bool force_publish;
};

static void accessibility_cancel_timer(struct wui_tk_yasl_accessibility *accessibility)
{
    if (!accessibility || !accessibility->publish_timer) {
        return;
    }
    uint64_t timer = accessibility->publish_timer;
    accessibility->publish_timer = 0;
    wui_tk_yasl_host *host = accessibility->window
        ? wui_tk_yasl_window_host(accessibility->window)
        : NULL;
    if (host && host->loop) {
        yasl_loop_del_timer(host->loop, timer);
    }
}

static inline uint64_t a11y_hash_u64(uint64_t h, uint64_t v)
{
    h = wui_tk_hash64_step(h, (uint32_t)v);
    return wui_tk_hash64_step(h, (uint32_t)(v >> 32));
}

static uint64_t accessibility_state_sig(const wui_tk_yasl_window *window)
{
    const struct wui_tk_yasl_ui *ui = wui_tk_yasl_ui_ptr(window);
    const wui_tk_surface *screen = &ui->screen;
    uint64_t h = WUI_TK_HASH64_BASIS;
    h = a11y_hash_u64(h, (uint64_t)(uintptr_t)screen->impl.root);
    h = a11y_hash_u64(h, (uint64_t)(uintptr_t)screen->impl.focused);
    h = a11y_hash_u64(h, (uint64_t)(uintptr_t)screen->impl.modal);
    h = wui_tk_hash64_step(h, (uint32_t)screen->impl.overlay_count);
    h = wui_tk_hash64_step(h, (uint32_t)screen->impl.viewport.x);
    h = wui_tk_hash64_step(h, (uint32_t)screen->impl.viewport.y);
    h = a11y_hash_u64(h, screen->impl.style.generation);
    h = wui_tk_hash64_step(h, (uint32_t)ui->menu_popups);
    h = wui_tk_hash64_step(h, window->focused ? 1u : 0u);
    if (window->title) {
        h = wui_tk_fnv1a64_bytes((const uint8_t *)window->title, strlen(window->title), h);
    }
    return wui_tk_hash64_finish(h);
}

static uint64_t accessibility_scene_sig(const wui_tk_yasl_window *window)
{
    const wui_tk_scene *scene = wui_tk_yasl_ui_ptr(window)->scene_scratch;
    if (!scene) {
        return 0u;
    }
    uint64_t h = WUI_TK_HASH64_BASIS;
    h = wui_tk_hash64_step(h, scene->scope_count);
    h = wui_tk_hash64_step(h, scene->op_count);
    const wui_tk_scene_scope *scopes = scene->scopes;
    uint32_t n = scene->scope_count;
    for (uint32_t i = 0u; i < n; i++) {
        h = a11y_hash_u64(h, scopes[i].key ^ (scopes[i].hash * UINT64_C(0x9E3779B97F4A7C15)));
    }
    return wui_tk_hash64_finish(h);
}

static void accessibility_publish_now(
    struct wui_tk_yasl_accessibility *accessibility,
    uint64_t now_ns,
    uint64_t state_sig,
    uint64_t scene_sig)
{
    wui_tk_yasl_window *window = accessibility->window;
    accessibility_cancel_timer(accessibility);
    if (!wui_tk_accessibility_tree_build_surface(
            &wui_tk_yasl_ui_ptr(window)->screen, &accessibility->tree)) {
        return;
    }
    wui_tk_accessibility_provider_publish_snapshot(
        &accessibility->provider, &accessibility->tree);
    accessibility->last_publish_ns = now_ns;
    accessibility->last_state_sig = state_sig;
    accessibility->last_scene_sig = scene_sig;
    accessibility->published_once = true;
    accessibility->force_publish = false;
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

static uint64_t deferred_publish_cb(void *userdata, uint64_t id, uint64_t interval_ns)
{
    (void)id;
    (void)interval_ns;
    struct wui_tk_yasl_accessibility *accessibility = userdata;
    if (!accessibility) {
        return 0;
    }
    accessibility->publish_timer = 0;
    wui_tk_yasl_window *window = accessibility->window;
    if (accessibility->stopped || !window || wui_tk_yasl_window_closed(window) ||
        wui_tk_yasl_ui_ptr(window)->accessibility != accessibility) {
        return 0;
    }
    if (!wui_tk_accessibility_provider_is_active(&accessibility->provider)) {
        accessibility->published_once = false;
        return 0;
    }
    uint64_t now_ns = wui_tk_time_now_ns();
    accessibility_publish_now(accessibility, now_ns,
                              accessibility_state_sig(window),
                              accessibility_scene_sig(window));
    return 0;
}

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
    ssize_t written;
    do {
        written = write(accessibility->event_wr, &wake, sizeof(wake));
    } while (written < 0 && errno == EINTR);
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
    uint64_t wake[8];
    for (;;) {
        ssize_t n = read(fd, wake, sizeof(wake));
        if (n > 0 || (n < 0 && errno == EINTR)) {
            continue;
        }
        break;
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
        accessibility->force_publish = true;
        wui_tk_yasl_window_redraw(window);
    }
    while (actions) {
        struct queued_action *next = actions->next;
        if (!wui_tk_yasl_window_closed(window) && !accessibility->stopped) {
            accessibility->force_publish = true;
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
    accessibility_cancel_timer(accessibility);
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
        accessibility->published_once = false;
        accessibility_cancel_timer(accessibility);
        return;
    }
    uint64_t now_ns = wui_tk_time_now_ns();
    uint64_t state_sig = accessibility_state_sig(window);
    uint64_t scene_sig = accessibility_scene_sig(window);
    if (!accessibility->published_once ||
        accessibility->force_publish ||
        state_sig != accessibility->last_state_sig) {
        accessibility_publish_now(accessibility, now_ns, state_sig, scene_sig);
        return;
    }
    uint64_t elapsed_ns = now_ns >= accessibility->last_publish_ns
        ? (now_ns - accessibility->last_publish_ns)
        : WUI_TK_YASL_A11Y_IDLE_INTERVAL_NS;
    if (scene_sig == accessibility->last_scene_sig) {
        if (elapsed_ns < WUI_TK_YASL_A11Y_IDLE_INTERVAL_NS) {
            return;
        }
        accessibility_publish_now(accessibility, now_ns, state_sig, scene_sig);
        return;
    }
    if (elapsed_ns >= WUI_TK_YASL_A11Y_ACTIVE_INTERVAL_NS) {
        accessibility_publish_now(accessibility, now_ns, state_sig, scene_sig);
        return;
    }
    if (!accessibility->publish_timer) {
        wui_tk_yasl_host *host = wui_tk_yasl_window_host(window);
        if (host && host->loop) {
            accessibility->publish_timer = yasl_loop_add_timer(
                host->loop,
                WUI_TK_YASL_A11Y_ACTIVE_INTERVAL_NS - elapsed_ns,
                deferred_publish_cb,
                accessibility);
        }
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
    accessibility->force_publish = true;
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
    wui_tk_yasl_ui_ptr(window)->accessibility->force_publish = true;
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
