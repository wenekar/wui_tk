#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef SRWLOCK observer_mutex;
static int observer_init(observer_mutex *m) { InitializeSRWLock(m); return 0; }
static void observer_destroy(observer_mutex *m) { (void)m; }
static void observer_lock(observer_mutex *m) { AcquireSRWLockExclusive(m); }
static void observer_unlock(observer_mutex *m) { ReleaseSRWLockExclusive(m); }
#else
#include <pthread.h>
typedef pthread_mutex_t observer_mutex;
static int observer_init(observer_mutex *m) { return pthread_mutex_init(m, NULL); }
static void observer_destroy(observer_mutex *m) { pthread_mutex_destroy(m); }
static void observer_lock(observer_mutex *m) { pthread_mutex_lock(m); }
static void observer_unlock(observer_mutex *m) { pthread_mutex_unlock(m); }
#endif
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <yasl/yasl.h>
#include "host/yasl/gpu_surface_internal.h"
#include "host/yasl/internal.h"
#include "wui_tk/platform.h"
#include "wui_tk/types.h"

/* Mutex-guarded refcounted observer box shared between the UI thread and any
 * display-thread presentation callbacks. Detach acquires lock before clearing
 * active, guaranteeing that caller userdata is never read after detach returns. */
struct wui_tk_yasl_observer_box {
    observer_mutex lock;
    _Atomic unsigned refs;
    bool active;
    wui_tk_host_observer observer;
};

static wui_tk_yasl_observer_box *observer_box_new(
    const wui_tk_host_observer *observer)
{
    if (!observer) {
        return NULL;
    }
    wui_tk_yasl_observer_box *box = calloc(1u, sizeof(*box));
    if (!box) {
        return NULL;
    }
    if (observer_init(&box->lock) != 0) {
        free(box);
        return NULL;
    }
    atomic_store_explicit(&box->refs, 1u, memory_order_relaxed);
    box->active = true;
    box->observer = *observer;
    return box;
}

wui_tk_yasl_observer_box *wui_tk_yasl_observer_box_ref(
    wui_tk_yasl_observer_box *box)
{
    if (box) {
        atomic_fetch_add_explicit(&box->refs, 1u, memory_order_relaxed);
    }
    return box;
}

void wui_tk_yasl_observer_box_unref(wui_tk_yasl_observer_box *box)
{
    if (box && atomic_fetch_sub_explicit(&box->refs, 1u, memory_order_acq_rel) == 1u) {
        observer_destroy(&box->lock);
        free(box);
    }
}

static void observer_box_detach(wui_tk_yasl_observer_box *box)
{
    if (!box) {
        return;
    }
    observer_lock(&box->lock);
    box->active = false;
    box->observer = (wui_tk_host_observer){0};
    observer_unlock(&box->lock);
    wui_tk_yasl_observer_box_unref(box);
}

uint64_t wui_tk_yasl_observer_box_begin_present(wui_tk_yasl_observer_box *box)
{
    if (!box) {
        return 0u;
    }
    observer_lock(&box->lock);
    uint64_t (*fn)(void *) = box->active ? box->observer.begin_present : NULL;
    void *ud = box->observer.userdata;
    observer_unlock(&box->lock);
    return fn ? fn(ud) : 0u;
}

void wui_tk_yasl_observer_box_on_presented(
    wui_tk_yasl_observer_box *box,
    const wui_tk_host_presentation *info)
{
    if (!box || !info) {
        return;
    }
    observer_lock(&box->lock);
    if (box->active && box->observer.on_presented) {
        box->observer.on_presented(box->observer.userdata, info);
    }
    observer_unlock(&box->lock);
}

void wui_tk_yasl_host_set_observer(
    wui_tk_yasl_host *host,
    const wui_tk_host_observer *observer)
{
    if (!host) {
        return;
    }
    wui_tk_yasl_observer_box *next = observer ? observer_box_new(observer) : NULL;
    wui_tk_yasl_observer_box *prev = host->observer;
    host->observer = next;
    for (int i = 0; i < host->count; ++i) {
        wui_tk_session_attach(&host->windows[i]->timing, next ? &next->observer : NULL);
    }
    observer_box_detach(prev);
}

void wui_tk_yasl_host_set_fonts(
    wui_tk_yasl_host *host,
    wui_tk_font_session *fonts)
{
    if (!host) {
        return;
    }
    host->fonts = fonts;
}

wui_tk_font_session *wui_tk_yasl_host_fonts(const wui_tk_yasl_host *host)
{
    return host ? host->fonts : NULL;
}

void wui_tk_yasl_host_observe_focus(wui_tk_yasl_host *host, bool focused)
{
    wui_tk_yasl_observer_box *box = host ? host->observer : NULL;
    if (!box) {
        return;
    }
    wui_tk_host_observer obs = box->observer;
    if (obs.on_focus) {
        obs.on_focus(obs.userdata, focused);
    }
}

void wui_tk_yasl_host_observe_fullscreen(wui_tk_yasl_host *host, bool fullscreen)
{
    wui_tk_yasl_observer_box *box = host ? host->observer : NULL;
    if (!box) {
        return;
    }
    wui_tk_host_observer obs = box->observer;
    if (obs.on_fullscreen) {
        obs.on_fullscreen(obs.userdata, fullscreen);
    }
}

void wui_tk_yasl_host_observe_key_input(wui_tk_yasl_host *host)
{
    wui_tk_yasl_observer_box *box = host ? host->observer : NULL;
    if (!box) {
        return;
    }
    wui_tk_host_observer obs = box->observer;
    if (obs.on_key_input) {
        obs.on_key_input(obs.userdata);
    }
}

/* The live hosts of the process. The debugger reads this array, so it must
 * stay a global array with external linkage. A host enters on init and leaves
 * on destroy. */
wui_tk_yasl_host *wui_tk_yasl_host_registry[WUI_TK_YASL_HOST_REGISTRY_MAX];
int wui_tk_yasl_host_registry_num;

void wui_tk_yasl_host_registry_add(wui_tk_yasl_host *host)
{
    for (int i = 0; i < wui_tk_yasl_host_registry_num; i++) {
        if (wui_tk_yasl_host_registry[i] == host) {
            return;
        }
    }
    if (wui_tk_yasl_host_registry_num == WUI_TK_YASL_HOST_REGISTRY_MAX) {
        return;
    }
    wui_tk_yasl_host_registry[wui_tk_yasl_host_registry_num++] = host;
}

void wui_tk_yasl_host_registry_remove(wui_tk_yasl_host *host)
{
    for (int i = 0; i < wui_tk_yasl_host_registry_num; i++) {
        if (wui_tk_yasl_host_registry[i] != host) {
            continue;
        }
        memmove(&wui_tk_yasl_host_registry[i], &wui_tk_yasl_host_registry[i + 1],
                (size_t)(wui_tk_yasl_host_registry_num - i - 1) *
                    sizeof(*wui_tk_yasl_host_registry));
        wui_tk_yasl_host_registry[--wui_tk_yasl_host_registry_num] = NULL;
        return;
    }
}

int wui_tk_yasl_host_registry_count(void)
{
    return wui_tk_yasl_host_registry_num;
}

wui_tk_yasl_host *wui_tk_yasl_host_registry_at(int index)
{
    if (index < 0 || index >= wui_tk_yasl_host_registry_num) {
        return NULL;
    }
    return wui_tk_yasl_host_registry[index];
}

wui_tk_yasl_host *wui_tk_yasl_host_registry_first(void)
{
    return wui_tk_yasl_host_registry_num > 0 ? wui_tk_yasl_host_registry[0] : NULL;
}

void wui_tk_yasl_host_init(
    wui_tk_yasl_host *host,
    struct yasl_loop *loop,
    const wui_tk_yasl_config *config,
    const wui_tk_yasl_host_hooks *hooks)
{
    *host = (wui_tk_yasl_host){
        .loop = loop,
        .config = config,
        .hooks = hooks ? *hooks : (wui_tk_yasl_host_hooks){0},
    };
    wui_tk_yasl_host_registry_add(host);
}

void wui_tk_yasl_host_destroy(wui_tk_yasl_host *host)
{
    host->destroying = true;
    while (host->count > 0) {
        wui_tk_yasl_window_close(host->windows[host->count - 1]);
    }
    wui_tk_yasl_host_reap(host);
    wui_tk_yasl_host_set_observer(host, NULL);
    yasl_loop_del_timer(host->loop, host->service);
    yasl_loop_del_timer(host->loop, host->wake);
    int status = yasl_shutdown();
    if (status < 0) {
        fprintf(stderr, "window host: yasl_shutdown: %s\n", strerror(-status));
    }
    wui_tk_yasl_host_registry_remove(host);
    free(host->windows);
    wui_tk_keymap_free(&host->keymap);
    *host = (wui_tk_yasl_host){0};
}

bool wui_tk_yasl_host_add(wui_tk_yasl_host *host, wui_tk_yasl_window *w)
{
    if (!host) {
        return true;
    }
    if (host->count == host->cap) {
        int cap = host->cap ? host->cap * 2 : 4;
        wui_tk_yasl_window **ws = realloc(host->windows, (size_t)cap * sizeof(*ws));
        if (!ws) {
            return false;
        }
        host->windows = ws;
        host->cap = cap;
    }
    host->windows[host->count++] = w;
    if (host->observer) {
        wui_tk_session_attach(&w->timing, &host->observer->observer);
    }
    if (!host->primary) {
        host->primary = w;
    }
    return true;
}

void wui_tk_yasl_host_remove(wui_tk_yasl_host *host, wui_tk_yasl_window *w)
{
    if (!host) {
        return;
    }
    for (int i = 0; i < host->count; i++) {
        if (host->windows[i] == w) {
            /* Display loss still visits closing windows. Drop the borrowed
             * session before observer replacement stops updating this window. */
            if (w->timing.input_ns) {
                wui_tk_session_defer(&w->timing, WUI_TK_SESSION_CLOSING, false);
            }
            wui_tk_session_attach(&w->timing, NULL);
            memmove(&host->windows[i], &host->windows[i + 1],
                    (size_t)(host->count - i - 1) * sizeof(*host->windows));
            host->windows[--host->count] = NULL;
            break;
        }
    }
    if (host->primary == w) {
        host->primary = host->count ? host->windows[0] : NULL;
    }
}

bool wui_tk_yasl_host_request_close(wui_tk_yasl_window *w)
{
    wui_tk_yasl_host *host = w->host;
    return !host || !host->hooks.close || host->hooks.close(host->hooks.ud, w);
}

bool wui_tk_yasl_host_request_quit(wui_tk_yasl_host *host)
{
    return !host->hooks.quit_request || host->hooks.quit_request(host->hooks.ud);
}

void wui_tk_yasl_host_reap(wui_tk_yasl_host *host)
{
    while (host->closing) {
        wui_tk_yasl_window *w = host->closing;
        host->closing = w->next_closing;
        wui_tk_yasl_window_destroy(w);
    }
}

static void draw_windows(wui_tk_yasl_host *host)
{
    for (int i = 0; i < host->count; i++) {
        wui_tk_yasl_window *w = host->windows[i];
        if (!w->surface || w->closed || w->suspended ||
            (w->display_lost && wui_tk_yasl_surface_offline(w->surface))) {
            continue;
        }
        /* The main surface first, then the popups that are due. Take the intent
         * of each surface before it draws, so a redraw asked for during the
         * draw stays for the next pass, and no surface draws twice in one. */
        struct yasl_surface *due[WUI_TK_YASL_NATIVE_MAX];
        int count = 0;
        for (int pass = 0; pass < 2; pass++) {
            for (int j = 0; j < w->native_count && count < WUI_TK_YASL_NATIVE_MAX; j++) {
                struct wui_tk_yasl_native *n = &w->natives[j];
                if (!n->surface || !n->needs_draw ||
                    (n->surface == w->surface) != (pass == 0)) {
                    continue;
                }
                n->needs_draw = false;
                due[count++] = n->surface;
            }
        }
        for (int d = 0; d < count && !w->closed; d++) {
            wui_tk_yasl_window_native_draw(w, due[d]);
        }
        if (i >= host->count) {
            break;
        }
        if (host->windows[i] != w) {
            i = -1;
        }
    }
}

void wui_tk_yasl_host_run_service(
    wui_tk_yasl_host *host,
    uint64_t now_ms,
    bool modal)
{
    if (host && host->hooks.service) {
        wui_tk_session *s = host->primary ? host->primary->timing.session : NULL;
        wui_tk_session_task task;
        bool timed = s && wui_tk_session_task_begin(s, &task);
        host->hooks.service(host->hooks.ud, now_ms, modal);
        /* The callback can close windows or replace the observer. */
        if (timed && host->primary && host->primary->timing.session == s) {
            wui_tk_session_task_end(s, &task, WUI_TK_SESSION_HOST_SERVICE, 0);
        }
    }
}

static bool host_has_window(const wui_tk_yasl_host *host, const wui_tk_yasl_window *w)
{
    for (int i = 0; i < host->count; i++) {
        if (host->windows[i] == w) {
            return true;
        }
    }
    return false;
}

static uint64_t host_service(void *ud, uint64_t id, uint64_t interval_ns)
{
    (void)id;
    (void)interval_ns;
    wui_tk_yasl_host *host = ud;
    host->service = 0;
    wui_tk_yasl_host_reap(host);
    /* The owner changes its model outside every frame. The first step
     * follows the reap. */
    wui_tk_yasl_host_run_service(host, yasl_time_ns() / 1000000, false);
    for (int i = host->count - 1; i >= 0; i--) {
        if (i >= host->count) {
            i = host->count - 1;
            if (i < 0) {
                break;
            }
        }
        wui_tk_yasl_window *w = host->windows[i];
        if (w && w->surface && !w->closed) {
            wui_tk_yasl_window_drain_input(w);
        }
    }
    /* The second step follows the input. It and the frames of this pass use
     * one time, so no frame sees a deadline that the step did not apply. */
    host->frame_ms = yasl_time_ns() / 1000000;
    wui_tk_yasl_host_run_service(host, host->frame_ms, false);
    draw_windows(host);
    host->frame_ms = 0;
    return 0;
}

void wui_tk_yasl_host_schedule(wui_tk_yasl_host *host)
{
    if (!host || !host->loop || host->destroying || host->service) {
        return;
    }
    host->service = yasl_loop_add_timer(host->loop, 0, host_service, host);
}

static void arm_wake(wui_tk_yasl_host *host);

static uint64_t host_wake(void *ud, uint64_t id, uint64_t interval_ns)
{
    (void)id;
    (void)interval_ns;
    wui_tk_yasl_host *host = ud;
    host->wake = 0;
    host->wake_at_ms = 0;
    uint64_t now_ms = yasl_time_ns() / 1000000;
    for (int i = host->count - 1; i >= 0; i--) {
        if (i >= host->count) {
            i = host->count - 1;
            if (i < 0) {
                break;
            }
        }
        wui_tk_yasl_window *w = host->windows[i];
        if (w && w->wake_ms && w->wake_ms <= now_ms) {
            w->wake_ms = 0;
            if (!host->hooks.wake || !host->hooks.wake(host->hooks.ud, w, now_ms)) {
                if (host_has_window(host, w) && !w->closed) {
                    wui_tk_yasl_window_redraw(w);
                }
            }
        }
    }
    arm_wake(host);
    return 0;
}

static void arm_wake(wui_tk_yasl_host *host)
{
    if (!host || !host->loop) {
        return;
    }
    uint64_t next = 0;
    for (int i = 0; i < host->count; i++) {
        uint64_t at = host->windows[i]->wake_ms;
        if (at && (!next || at < next)) {
            next = at;
        }
    }
    if (host->wake && next == host->wake_at_ms) {
        return;
    }
    yasl_loop_del_timer(host->loop, host->wake);
    host->wake = 0;
    host->wake_at_ms = 0;
    if (!next || host->destroying) {
        return;
    }
    uint64_t now_ms = yasl_time_ns() / 1000000;
    host->wake = yasl_loop_add_timer(
        host->loop,
        next > now_ms ? WUI_TK_MS_TO_NS(next - now_ms) : 0,
        host_wake,
        host);
    if (host->wake) {
        host->wake_at_ms = next;
    }
}

void wui_tk_yasl_window_wake_at(wui_tk_yasl_window *w, uint64_t at_ms)
{
    w->wake_ms = at_ms;
    arm_wake(w->host);
}

bool wui_tk_yasl_host_command(wui_tk_yasl_window *w, wui_tk_command_id action)
{
    wui_tk_yasl_host *host = w->host;
    return host && host->hooks.command && host->hooks.command(host->hooks.ud, w, action);
}

void wui_tk_yasl_host_hold(wui_tk_yasl_host *host)
{
    host->holds++;
}

void wui_tk_yasl_host_release(wui_tk_yasl_host *host)
{
    if (host->holds == 0) {
        return;
    }
    host->holds--;
    wui_tk_yasl_host_report_empty(host, NULL);
}

bool wui_tk_yasl_host_destroying(const wui_tk_yasl_host *host)
{
    return host->destroying;
}

static wui_tk_yasl_window *window_of_surface(
    wui_tk_yasl_host *host,
    const struct yasl_surface *s,
    bool *is_main)
{
    for (int i = 0; s && i < host->count; i++) {
        wui_tk_yasl_window *w = host->windows[i];
        for (int j = 0; j < w->native_count; j++) {
            if (w->natives[j].surface == s) {
                *is_main = (s == w->surface);
                return w;
            }
        }
    }
    return NULL;
}

static void window_geometry_event(
    wui_tk_yasl_window *w,
    const struct yasl_event *ev)
{
    wui_tk_yasl_host_observe_fullscreen(w->host, (ev->window.state & YASL_STATE_FULLSCREEN) != 0);
    bool focused = (ev->window.state & YASL_STATE_ACTIVATED) != 0;
    if (focused != w->focused) {
        wui_tk_yasl_host_observe_focus(w->host, focused);
        w->focused = focused;
        if (!focused) {
            wui_tk_input_keyboard_reset(&w->keyboard);
        } else {
            w->double_click_ms = (uint32_t)yasl_get_double_click_ms();
        }
        wui_tk_input_queue_add(&w->input, &(wui_tk_input_event){
            .kind = WUI_TK_INPUT_KIND_FOCUS,
            .focus = { .focused = focused },
        });
    }
    bool suspended = (ev->window.state & YASL_STATE_SUSPENDED) != 0;
    if (suspended != w->suspended) {
        w->suspended = suspended;
        if (w->suspended) {
            wui_tk_session_defer(&w->timing, WUI_TK_SESSION_SUSPENDED, false);
            wui_tk_yasl_window_frame_timer_stop(w);
            wui_tk_yasl_window_plan_discard(w);
        } else {
            wui_tk_yasl_window_redraw(w);
        }
        if (wui_tk_yasl_window_mounted(w)) {
            wui_tk_yasl_ui_state_changed(w);
        }
    }
    wui_tk_yasl_apply_geometry(w, &ev->window);
}

/* Returns true when the event can change what a window shows, so the host
 * schedules a pass. */
static bool dispatch_event(wui_tk_yasl_host *host, const struct yasl_event *ev)
{
    switch (ev->type) {
    case YASL_EVENT_QUIT:
        if (wui_tk_yasl_host_request_quit(host) && host->hooks.quit) {
            host->hooks.quit(host->hooks.ud);
        }
        return true;
    case YASL_EVENT_REOPEN:
        if (host->hooks.reopen) {
            host->hooks.reopen(host->hooks.ud);
        }
        return true;
    case YASL_EVENT_DISPLAY_LOST:
        /* Release renderer targets and GPU surfaces while YASL still keeps the
         * old display open, and stop frame pacing until the display returns. */
        for (int i = 0; i < host->count; i++) {
            wui_tk_yasl_window_display_lost(host->windows[i]);
        }
        for (wui_tk_yasl_window *cw = host->closing; cw; cw = cw->next_closing) {
            wui_tk_yasl_window_display_lost(cw);
        }
        if (ev->action == YASL_LOST_FINAL &&
            wui_tk_yasl_host_request_quit(host) && host->hooks.quit) {
            host->hooks.quit(host->hooks.ud);
        }
        return true;
    case YASL_EVENT_DISPLAY_RESTORED:
        /* Rebuild detached GPU surfaces and request a fresh draw for every
         * live surface on the restored display. */
        for (int i = 0; i < host->count; i++) {
            wui_tk_yasl_window_display_restored(host->windows[i]);
        }
        return true;
    default:
        break;
    }

    bool is_main = false;
    wui_tk_yasl_window *w = window_of_surface(host, ev->surface, &is_main);
    if (ev->type == YASL_EVENT_PRESENTED) {
        /* A report changes no content, so it never schedules a frame. */
        if (w && is_main) {
            wui_tk_yasl_present_complete(&w->present, ev);
        }
        return false;
    }
    if (!w) {
        return true;
    }
    switch (ev->type) {
    case YASL_EVENT_CLOSE:
        if (!is_main) {
            wui_tk_yasl_menu_close(w);
        } else if (wui_tk_yasl_host_request_close(w)) {
            wui_tk_yasl_window_close(w);
        }
        break;
    case YASL_EVENT_WINDOW:
        if (is_main) {
            w->input_since_frame = true;
            window_geometry_event(w, ev);
        }
        break;
    case YASL_EVENT_REFRESH:
        if ((w->display_lost && wui_tk_yasl_surface_offline(ev->surface)) ||
            wui_tk_yasl_window_native_gpu_detached(w, ev->surface)) {
            return false;
        }
        /* A refresh is the paced answer to a redraw request. It names one
         * surface, so only that surface draws. An unpaced window draws from
         * its own intent instead. A main surface frame that the pacer plans
         * for later starts from the frame timer. */
        if (!is_main || !wui_tk_yasl_window_defer_refresh(w)) {
            wui_tk_yasl_window_native_request_draw(w, ev->surface);
        }
        break;
    default:
        if (ev->type == YASL_EVENT_SCROLL ||
            (ev->type == YASL_EVENT_POINTER && ev->action == YASL_POINTER_MOVE)) {
            w->motion_since_frame = true;
        } else {
            w->input_since_frame = true;
        }
        wui_tk_yasl_window_native_input(w, ev);
        break;
    }
    return true;
}

void wui_tk_yasl_host_dispatch_event(
    wui_tk_yasl_host *host,
    const struct yasl_event *ev)
{
    if (dispatch_event(host, ev)) {
        wui_tk_yasl_host_schedule(host);
    }
}

void wui_tk_yasl_host_report_empty(
    wui_tk_yasl_host *host,
    wui_tk_yasl_window *last)
{
    if (host && !host->destroying && host->count == 0 && host->holds == 0 &&
        host->hooks.empty) {
        host->hooks.empty(host->hooks.ud, last);
    }
}

void wui_tk_yasl_host_test_set_destroying(
    wui_tk_yasl_host *host,
    bool destroying)
{
    if (host) {
        host->destroying = destroying;
    }
}

void wui_tk_yasl_host_test_cleanup(wui_tk_yasl_host *host)
{
    if (!host) {
        return;
    }
    wui_tk_yasl_host_set_observer(host, NULL);
    wui_tk_yasl_host_registry_remove(host);
    free(host->windows);
    wui_tk_keymap_free(&host->keymap);
    *host = (wui_tk_yasl_host){0};
}
