#define _GNU_SOURCE

#include <errno.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <yasl/yasl.h>
#include "host/yasl/gpu_surface_internal.h"
#include "host/yasl/internal.h"
#include "host/yasl/native_input_internal.h"
#include "wui_tk/cell_font.h"
#include "wui_tk/font.h"
#include "wui_tk/platform.h"

WUI_TK_STATIC_ASSERT((int64_t)WUI_TK_YASL_CLIPBOARD == (int64_t)YASL_CLIPBOARD &&
                     (int64_t)WUI_TK_YASL_PRIMARY == (int64_t)YASL_PRIMARY,
                     "wui_tk_yasl_selection must match yasl_selection");

WUI_TK_STATIC_ASSERT((int64_t)WUI_TK_YASL_TITLEBAR_SYSTEM == (int64_t)YASL_TITLEBAR_SYSTEM &&
                     (int64_t)WUI_TK_YASL_TITLEBAR_TRANSPARENT == (int64_t)YASL_TITLEBAR_TRANSPARENT &&
                     (int64_t)WUI_TK_YASL_TITLEBAR_BUTTONS == (int64_t)YASL_TITLEBAR_BUTTONS,
                     "wui_tk_yasl_titlebar_style must match yasl_titlebar_style");

WUI_TK_STATIC_ASSERT((int64_t)WUI_TK_YASL_DROP_OVER == (int64_t)YASL_DROP_OVER &&
                     (int64_t)WUI_TK_YASL_DROP_LEAVE == (int64_t)YASL_DROP_LEAVE &&
                     (int64_t)WUI_TK_YASL_DROP_RELEASE == (int64_t)YASL_DROP_RELEASE &&
                     (int64_t)WUI_TK_YASL_DROP_CANCEL == (int64_t)YASL_DROP_CANCEL,
                     "wui_tk_yasl_drop_action must match yasl_drop_action");

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_yasl_geometry_info) == sizeof(struct yasl_surface_info) &&
                     offsetof(wui_tk_yasl_geometry_info, width) == offsetof(struct yasl_surface_info, width) &&
                     offsetof(wui_tk_yasl_geometry_info, height) == offsetof(struct yasl_surface_info, height) &&
                     offsetof(wui_tk_yasl_geometry_info, pixel_width) == offsetof(struct yasl_surface_info, pixel_width) &&
                     offsetof(wui_tk_yasl_geometry_info, pixel_height) == offsetof(struct yasl_surface_info, pixel_height) &&
                     offsetof(wui_tk_yasl_geometry_info, scale) == offsetof(struct yasl_surface_info, scale) &&
                     offsetof(wui_tk_yasl_geometry_info, state) == offsetof(struct yasl_surface_info, state) &&
                     offsetof(wui_tk_yasl_geometry_info, titlebar_height) == offsetof(struct yasl_surface_info, titlebar_height) &&
                     offsetof(wui_tk_yasl_geometry_info, controls_x) == offsetof(struct yasl_surface_info, controls_x) &&
                     offsetof(wui_tk_yasl_geometry_info, controls_y) == offsetof(struct yasl_surface_info, controls_y) &&
                     offsetof(wui_tk_yasl_geometry_info, controls_width) == offsetof(struct yasl_surface_info, controls_width) &&
                     offsetof(wui_tk_yasl_geometry_info, controls_height) == offsetof(struct yasl_surface_info, controls_height),
                     "wui_tk_yasl_geometry_info must match yasl_surface_info");

static struct wui_tk_yasl_native *native_find(
    wui_tk_yasl_window *w,
    const struct yasl_surface *s);
static void stats_collect_presented(wui_tk_yasl_window *w);
static void window_gpu_schedule(wui_tk_yasl_window *w);

/* The data types that a window takes from external drops, best first. */
static const char *const window_drop_types[] = {
    "image/png", "image/jpeg", "image/webp", "image/gif", "image/*",
    "text/uri-list", "text/plain;charset=utf-8", "UTF8_STRING", "text/plain",
};

/* Creates a window surface that takes `window_drop_types`. Returns NULL when
 * the surface cannot be created. */
static struct yasl_surface *window_surface_create(const struct yasl_surface_options *options)
{
    struct yasl_surface *s = yasl_surface_create(options);
    if (!s) {
        return NULL;
    }
    int status = yasl_surface_set_drop_types(
        s,
        window_drop_types,
        sizeof(window_drop_types) / sizeof(window_drop_types[0]));
    if (status < 0) {
        fprintf(stderr, "window: cannot set drop types: %s\n", strerror(-status));
    }
    return s;
}

wui_tk_vec2i wui_tk_yasl_default_size(
    const wui_tk_yasl_config *config,
    wui_tk_font_session *fonts)
{
    /* Querying metrics initializes the cell-font backend on demand when fonts
     * is non-NULL, so the default window size works before any UI mounts. */
    wui_tk_grid_cell_metrics m = {0};
    bool ok = fonts != NULL &&
        wui_tk_grid_get_cell_metrics(fonts, (wui_tk_grid_font){0}, &m) == WUI_TK_OK;
    int cw = ok && m.cell_w > 0 ? m.cell_w : 8;
    int ch = ok && m.cell_h > 0 ? m.cell_h : 16;
    wui_tk_vec2i cfg_size = config ? config->size : (wui_tk_vec2i){0};
    return (wui_tk_vec2i){
        .x = cfg_size.x ? cfg_size.x : WUI_TK_YASL_DEFAULT_COLS * cw,
        .y = cfg_size.y ? cfg_size.y : WUI_TK_YASL_DEFAULT_ROWS * ch,
    };
}

uint32_t wui_tk_yasl_window_scale_120(const wui_tk_yasl_window *w)
{
    if (!w) {
        return WUI_TK_YASL_SCALE_UNIT;
    }
    if (w->scale_120) {
        return w->scale_120;
    }
    if (!w->surface) {
        return WUI_TK_YASL_SCALE_UNIT;
    }
    return wui_tk_yasl_scale_120_of(yasl_surface_get_info(w->surface).scale);
}

double wui_tk_yasl_window_scale(const wui_tk_yasl_window *w)
{
    return (double)wui_tk_yasl_window_scale_120(w) / (double)WUI_TK_YASL_SCALE_UNIT;
}

/* Marks one native surface as due in the next host pass. A redraw asked for
 * during a draw stays for the next pass, so no intent is lost. */
void wui_tk_yasl_window_native_request_draw(
    wui_tk_yasl_window *w,
    struct yasl_surface *s)
{
    struct wui_tk_yasl_native *n = native_find(w, s);
    if (n) {
        n->needs_draw = true;
    }
}

static uint64_t window_frame_interval_ns(const wui_tk_yasl_window *w)
{
    return w->surface ? yasl_surface_frame_interval_ns(w->surface) : 0;
}

static void window_present_prepare(
    void *userdata,
    const wui_tk_gpu_present_info *info,
    wui_tk_gpu_present_request *areq)
{
    wui_tk_yasl_window *w = userdata;
    w->present_caps = info->caps;
#ifdef YASL_HAS_FIFO_PACING
    if ((info->caps & WUI_TK_GPU_PRESENT_CAP_FIFO) && !w->unpaced && !w->refreshing) {
        yasl_surface_prepare_fifo(w->surface);
    }
#endif
    if (!(info->caps & WUI_TK_GPU_PRESENT_CAP_FEEDBACK)) {
        return;
    }
    uint32_t plan_flags = (info->caps & WUI_TK_GPU_PRESENT_CAP_TARGET) ? w->active_plan.flags : 0u;
    areq->flags = WUI_TK_GPU_PRESENT_TRACK | plan_flags;
    areq->frame_start_ns = w->frame_start_ns;
    areq->target_ns = w->active_plan.target_ns;
    areq->refresh_hint_ns = window_frame_interval_ns(w);
    wui_tk_yasl_observer_box *box = w->host ? w->host->observer : NULL;
    if (box) {
        /* The report goes to the observer that is current now, even if
         * begin_present or a later call replaces it. */
        areq->cookie = wui_tk_yasl_observer_box_ref(box);
        areq->token = wui_tk_yasl_observer_box_begin_present(box);
    }
}

static void window_present_note(
    wui_tk_yasl_window *w,
    const wui_tk_gpu_present_report *r,
    const wui_tk_host_presentation *info)
{
    wui_tk_host_note_presentation(&w->pacer, &(wui_tk_host_pacer_sample){
        .frame_start_ns = r->frame_start_ns,
        .acquire_wait_ns = r->acquire_wait_ns,
        .submit_ns = r->submit_ns,
        .queue_done_ns = r->queue_done_ns,
        .presented_ns = info->presented_ns,
        .target_ns = r->target_ns,
        .refresh_ns = info->refresh_ns,
        .flags = info->flags,
    });
    if (!info->discarded) {
        wui_tk_yasl_present_watch_note_presented(w->main_watch);
    }
    if (r->cookie) {
        wui_tk_yasl_observer_box_on_presented(r->cookie, info);
        wui_tk_yasl_observer_box_unref(r->cookie);
    }
}

static void window_present_report_cpu(void *userdata, const wui_tk_gpu_present_report *r)
{
    window_present_note(userdata, r, &r->info);
}

static void window_present_report(void *userdata, const wui_tk_gpu_present_report *r)
{
    wui_tk_yasl_window *w = userdata;
    wui_tk_host_presentation info = r->info;
    if (w->x11 && !info.discarded) {
        /* X11 has no variable refresh handling, and Mesa reports the Present
         * time of a copy like that of a flip, so the time is an estimate. */
        info.flags &= ~(WUI_TK_HOST_PRESENT_VARIABLE_RATE | WUI_TK_HOST_PRESENT_VSYNC |
                        WUI_TK_HOST_PRESENT_HW_CLOCK | WUI_TK_HOST_PRESENT_HW_COMPLETION);
        info.flags |= WUI_TK_HOST_PRESENT_FIXED_RATE | WUI_TK_HOST_PRESENT_ESTIMATED;
    }
    window_present_note(w, r, &info);
}

void wui_tk_yasl_window_configure_pacer(
    wui_tk_yasl_window *w,
    bool x11,
    uint64_t refresh_hint_ns)
{
    w->x11 = x11;
    wui_tk_host_reset_pacer(&w->pacer, refresh_hint_ns,
                            x11 ? WUI_TK_HOST_PACER_FIXED_RATE_ONLY : 0u);
}

void wui_tk_yasl_window_plan_discard(wui_tk_yasl_window *w)
{
    if (w->plan_fresh) {
        wui_tk_host_cancel_frame_plan(&w->pacer, &w->plan);
        w->plan_fresh = false;
    }
}

void wui_tk_yasl_window_frame_timer_stop(wui_tk_yasl_window *w)
{
    if (w->frame_timer) {
        yasl_loop_del_timer(w->host->loop, w->frame_timer);
        w->frame_timer = 0;
        wui_tk_yasl_window_plan_discard(w);
    }
}

/* Starts a frame of the main surface with the plan that a REFRESH or native
 * redraw made, or with a plan that starts the frame at once. The frame starts
 * now, so a pending frame timer has nothing left to start. */
static wui_tk_session *window_frame_begin(wui_tk_yasl_window *w)
{
    uint64_t now = wui_tk_time_now_ns();
    wui_tk_yasl_window_frame_timer_stop(w);
#ifndef __APPLE__
    if (!w->plan_fresh) {
        wui_tk_host_plan_frame(&w->pacer, now,
                               w->unpaced ? WUI_TK_HOST_FRAME_UNPACED : WUI_TK_HOST_FRAME_ON_DEMAND,
                               w->present_caps, window_frame_interval_ns(w), &w->plan);
    }
#endif
    wui_tk_session *session = w->timing.session ? wui_tk_session_track_begin(&w->timing) : NULL;
    if (session) {
        wui_tk_session_frame_plan(&w->timing, w->plan_fresh ? w->plan.start_ns : 0,
                                  window_frame_interval_ns(w));
    }
    w->active_plan = w->plan;
    w->plan_fresh = false;
    w->input_since_frame = false;
    w->motion_since_frame = false;
    w->frame_start_ns = now;
    return session;
}

static uint64_t window_frame_due(void *userdata, uint64_t id, uint64_t interval_ns)
{
    (void)id;
    (void)interval_ns;
    wui_tk_yasl_window *w = userdata;
    w->frame_timer = 0;
    if (w->closed || w->suspended || !w->surface ||
        (w->display_lost && wui_tk_yasl_surface_offline(w->surface))) {
        return 0;
    }
    wui_tk_yasl_window_native_request_draw(w, w->surface);
    wui_tk_yasl_host_schedule(w->host);
    return 0;
}

#ifdef __APPLE__
bool wui_tk_yasl_window_defer_refresh(wui_tk_yasl_window *w)
{
    (void)w;
    return false;
}
#else
/* Schedules a paced frame for a native GPU main surface using the pacer's
 * just-in-time start instead of an open-loop frame-request timer. */
static void window_schedule_native_draw(
    wui_tk_yasl_window *w,
    struct wui_tk_yasl_native *n)
{
    /* The draw pass clears needs_draw before checking FIFO. The compositor
     * resumes a deferred draw through REFRESH. Keep its target so more input
     * cannot reserve a later refresh for the same frame. */
    if (n->needs_draw || (w->plan_fresh && !w->frame_timer &&
                          (w->present_caps & WUI_TK_GPU_PRESENT_CAP_FIFO))) {
        return;
    }
    if (w->frame_timer && !w->input_since_frame) {
        return;
    }
    uint64_t now = wui_tk_time_now_ns();
    uint64_t interval = window_frame_interval_ns(w);
    uint64_t period = interval ? interval : WUI_TK_HOST_DEFAULT_REFRESH_NS;
    bool continuous = w->frame_start_ns && now - w->frame_start_ns <= 2 * period;
    if (w->input_since_frame) {
        /* FIFO cannot replace a queued present. Share an armed timer during
         * a burst. Allow 1/16 of a refresh for jitter so input at the display
         * rate (about 1 ms of jitter at 60 Hz) rarely starts a new timer. */
        continuous = continuous && (w->present_caps & WUI_TK_GPU_PRESENT_CAP_FIFO) &&
                     (w->frame_timer || now - w->frame_start_ns <= period - period / 16u);
    }
    if (w->frame_timer) {
        if (continuous) {
            return;
        }
        wui_tk_yasl_window_frame_timer_stop(w);
    }
    wui_tk_host_plan_frame(&w->pacer, now,
                           continuous ? WUI_TK_HOST_FRAME_CONTINUOUS : WUI_TK_HOST_FRAME_ON_DEMAND,
                           w->present_caps, interval, &w->plan);
    w->plan_fresh = true;
    if (w->plan.start_ns > now && w->host && w->host->loop) {
        uint64_t wait_ns = w->plan.start_ns - now;
        uint64_t delay_ns = wait_ns > WUI_TK_MS_TO_NS(1) ? wait_ns - WUI_TK_MS_TO_NS(1) : 0;
        w->frame_timer = yasl_loop_add_timer(w->host->loop, delay_ns, window_frame_due, w);
        if (w->frame_timer) {
            return;
        }
    }
    n->needs_draw = true;
    wui_tk_yasl_host_schedule(w->host);
}

bool wui_tk_yasl_window_defer_refresh(wui_tk_yasl_window *w)
{
    if (w->frame_timer) {
        return true;
    }
    struct wui_tk_yasl_native *n = w->surface ? native_find(w, w->surface) : NULL;
    /* Native GPU surfaces plan in wui_tk_yasl_window_redraw() instead of
     * waiting for REFRESH. A draw that is already due retains the plan made
     * for it. */
    if (w->unpaced || !n || n->gpu_layer || n->needs_draw || !w->host || !w->host->loop) {
        return false;
    }
    uint64_t now = wui_tk_time_now_ns();
    uint64_t interval = window_frame_interval_ns(w);
    uint64_t period = interval ? interval : WUI_TK_HOST_DEFAULT_REFRESH_NS;
    /* A window that drew within two refreshes and saw no input since animates
     * or streams output, so its frame starts just in time for its refresh. */
    bool continuous = !w->input_since_frame && !w->motion_since_frame &&
                      w->frame_start_ns && now - w->frame_start_ns <= 2 * period;
    wui_tk_host_plan_frame(&w->pacer, now,
                           continuous ? WUI_TK_HOST_FRAME_CONTINUOUS : WUI_TK_HOST_FRAME_ON_DEMAND,
                           w->present_caps, interval, &w->plan);
    w->plan_fresh = true;
    /* Without a refresh phase the display paces the frame through the REFRESH
     * event alone. */
    if (!w->plan.target_ns || w->plan.start_ns <= now) {
        return false;
    }
    /* The loop rounds timer deadlines up to whole milliseconds, so the timer is
     * armed 1 ms before the planned start. */
    w->frame_timer = yasl_loop_add_timer(w->host->loop, w->plan.start_ns - now - WUI_TK_MS_TO_NS(1),
                                         window_frame_due, w);
    return w->frame_timer != 0;
}
#endif

void wui_tk_yasl_window_present_stop(wui_tk_yasl_window *w)
{
    wui_tk_yasl_window_frame_timer_stop(w);
    if (w->gpu_timer) {
        yasl_loop_del_timer(w->host->loop, w->gpu_timer);
        w->gpu_timer = 0;
    }
    if (w->settle_timer) {
        yasl_loop_del_timer(w->host->loop, w->settle_timer);
        w->settle_timer = 0;
    }
    wui_tk_yasl_window_plan_discard(w);
    wui_tk_yasl_present_flush(&w->present);
}

bool wui_tk_yasl_surface_offline(const struct yasl_surface *s)
{
    struct yasl_native nat = {0};
    return s && yasl_surface_get_native(s, &nat) == -ENOTCONN;
}

bool wui_tk_yasl_window_native_gpu_detached(
    const wui_tk_yasl_window *w,
    const struct yasl_surface *s)
{
    for (int i = 0; w && s && i < w->native_count; i++) {
        if (w->natives[i].surface == s) {
            return w->natives[i].gpu_detached;
        }
    }
    return false;
}

static void native_release_gpu(
    wui_tk_yasl_window *w,
    struct wui_tk_yasl_native *n,
    bool mark_detached)
{
    if (n->surface) {
        wui_tk_yasl_gpu_clear_cursor(n->surface);
        if (n->surface == w->surface) {
            w->cursor_overlay_active = false;
        }
    }
    /* Destroy renderer targets (VkSwapchainKHR) before detaching the GPU
     * surface (VkSurfaceKHR), while YASL still keeps the display open. */
    wui_tk_framebuffer_history_release(&n->history);
    if (n->gpu_layer) {
        wui_tk_yasl_gpu_detach(n->gpu_layer, n->surface);
        n->gpu_layer = NULL;
        if (mark_detached) {
            n->gpu_detached = true;
        }
    }
}

static void window_gpu_detach(wui_tk_yasl_window *w)
{
    wui_tk_yasl_window_present_stop(w);
    for (int i = 0; i < w->native_count; i++) {
        struct wui_tk_yasl_native *n = &w->natives[i];
        n->needs_draw = false;
        n->repaint = true;
        native_release_gpu(w, n, true);
    }
}

void wui_tk_yasl_window_display_lost(wui_tk_yasl_window *w)
{
    if (!w) {
        return;
    }
    w->display_lost = true;
    wui_tk_session_defer(&w->timing, WUI_TK_SESSION_DISPLAY_LOST, false);
    w->ui.cursor_surface = NULL;
    window_gpu_detach(w);
}

/* Attaches every detached surface of w to the GPU that its owner supplies now.
 * Returns false when a surface stays detached. */
static bool window_gpu_attach(wui_tk_yasl_window *w)
{
    bool acquired = false;
    for (int i = 0; i < w->native_count; i++) {
        struct wui_tk_yasl_native *n = &w->natives[i];
        if (!n->surface || !n->gpu_detached) {
            continue;
        }
        if (!acquired && w->acquire_device) {
            const wui_tk_gpu_native_handles *device = w->acquire_device(w->device_ud);
            if (!device) {
                return false;
            }
            w->gpu_device = *device;
            w->has_gpu_device = true;
            /* The device works, so a surface that fails below needs no new one. */
            w->gpu_loss = WUI_TK_GPU_LOSS_SURFACE;
            acquired = true;
        }
        if (!w->has_gpu_device) {
            return false;
        }
#if !defined(__APPLE__)
        if (!yasl_has_feature(YASL_FEATURE_VULKAN)) {
            return false;
        }
#endif
        void *layer = wui_tk_yasl_gpu_attach(n->surface, &w->gpu_device);
        if (!layer) {
            return false;
        }
        n->gpu_layer = layer;
        n->gpu_detached = false;
        n->failing = false;
    }
    w->gpu_loss = WUI_TK_GPU_LOSS_NONE;
    return true;
}

static bool window_uses_device(
    const wui_tk_yasl_window *w,
    const wui_tk_gpu_native_handles *device)
{
    return device->vk_device && w->gpu_device.vk_device == device->vk_device &&
           w->gpu_device.vk_instance == device->vk_instance;
}

/* Replaces the GPU surface of one window after a loss. A lost device takes
 * every window that uses it along, because a context owns the Vulkan instance
 * of its surfaces and must outlive them. */
static uint64_t window_gpu_recover(void *userdata, uint64_t id, uint64_t interval_ns)
{
    (void)id;
    (void)interval_ns;
    wui_tk_yasl_window *w = userdata;
    wui_tk_yasl_host *host = w->host;
    w->gpu_timer = 0;
    if (w->closed || w->display_lost) {
        return 0;
    }
    const wui_tk_gpu_native_handles lost = w->gpu_device;
    const bool device_lost = w->gpu_loss == WUI_TK_GPU_LOSS_DEVICE;
    enum { DETACH, RELEASE, ATTACH, STEPS };
    for (int step = 0; step < STEPS; step++) {
        for (int i = 0; i < host->count; i++) {
            wui_tk_yasl_window *x = host->windows[i];
            if (x != w && !(device_lost && window_uses_device(x, &lost))) {
                continue;
            }
            if (step == DETACH) {
                window_gpu_detach(x);
                if (device_lost) {
                    x->gpu_loss = WUI_TK_GPU_LOSS_DEVICE;
                }
            } else if (step == RELEASE && device_lost && x->release_device) {
                x->release_device(x->device_ud);
            } else if (step == ATTACH) {
                if (device_lost) {
                    /* Another window can own the lost device. Discard every copy
                     * before attaching, and retry only the surface on failure. */
                    x->gpu_device = (wui_tk_gpu_native_handles){0};
                    x->has_gpu_device = false;
                    x->gpu_loss = WUI_TK_GPU_LOSS_SURFACE;
                }
                if (x->display_lost) {
                    continue;
                }
                if (window_gpu_attach(x)) {
                    wui_tk_yasl_window_repaint_all(x);
                    wui_tk_yasl_window_native_request_draw(x, x->surface);
                    wui_tk_yasl_host_schedule(host);
                } else {
                    window_gpu_schedule(x);
                }
            }
        }
    }
    return 0;
}

/* Attaches the GPU of w again: at once after the first loss, then after 100 ms,
 * doubling up to 3.2 s while no frame reaches the display. */
static void window_gpu_schedule(wui_tk_yasl_window *w)
{
    if (w->gpu_timer || w->closed || w->display_lost || !w->host || !w->host->loop ||
        (!w->has_gpu_device && !w->acquire_device)) {
        return;
    }
    const unsigned n = w->gpu_attempts;
    if (n == 0u) {
        fprintf(stderr, "window: the GPU %s is lost, attaching it again\n",
                w->gpu_loss == WUI_TK_GPU_LOSS_DEVICE ? "device" : "surface");
    }
    if (n < 6u) {
        w->gpu_attempts = n + 1u;
    }
    w->gpu_timer = yasl_loop_add_timer(
        w->host->loop, n ? WUI_TK_MS_TO_NS(100) << (n - 1u) : 0u, window_gpu_recover, w);
}

/* The present hook calls it while a frame is drawn, so it only takes note. */
static void window_gpu_lost(void *userdata, wui_tk_gpu_loss loss)
{
    wui_tk_yasl_window *w = userdata;
    if (loss > w->gpu_loss) {
        w->gpu_loss = loss;
    }
}

static uint64_t window_settle_due(void *userdata, uint64_t id, uint64_t interval_ns)
{
    (void)id;
    (void)interval_ns;
    wui_tk_yasl_window *w = userdata;
    w->settle_timer = 0;
    wui_tk_yasl_window_redraw(w);
    return 0;
}

/* A live resize ends without an event that asks for a frame, so the last scaled
 * frame would stay on screen. Redraws it once the size holds for 100 ms. */
static void window_settle_schedule(wui_tk_yasl_window *w)
{
    if (!w->host || !w->host->loop) {
        return;
    }
    if (w->settle_timer) {
        yasl_loop_del_timer(w->host->loop, w->settle_timer);
    }
    w->settle_timer = yasl_loop_add_timer(
        w->host->loop, WUI_TK_MS_TO_NS(100), window_settle_due, w);
}

void wui_tk_yasl_window_display_restored(wui_tk_yasl_window *w)
{
    if (!w || w->closed) {
        return;
    }
    /* A second disconnect can occur before this event is delivered; wait for
     * the matching DISPLAY_LOST and the subsequent reconnect. */
    if (w->surface && wui_tk_yasl_surface_offline(w->surface)) {
        return;
    }
    w->display_lost = false;
    wui_tk_yasl_window_repaint_all(w);
    if (w->gpu_loss == WUI_TK_GPU_LOSS_DEVICE || !window_gpu_attach(w)) {
        window_gpu_schedule(w);
    }
    for (int i = 0; i < w->native_count; i++) {
        if (w->natives[i].surface && !w->natives[i].gpu_detached) {
            wui_tk_yasl_window_native_request_draw(w, w->natives[i].surface);
        }
    }
}

uint64_t wui_tk_yasl_window_test_mark_present(wui_tk_yasl_window *w)
{
    if (!w || !w->surface) {
        return 0;
    }
    wui_tk_session *session = window_frame_begin(w);
    uint64_t token = wui_tk_yasl_present_mark(&w->present, &w->cpu_hook, w->surface,
                                              w->frame_start_ns);
    wui_tk_yasl_present_settle(&w->present, token, 0, wui_tk_time_now_ns());
    wui_tk_session_frame_end(session, token != 0);
    return token;
}

/* Adds the main surface s of w with the presentation watch of the window. */
static bool window_main_native_add(wui_tk_yasl_window *w, struct yasl_surface *s)
{
    if (!wui_tk_yasl_window_native_add(w, s)) {
        return false;
    }
    w->natives[w->native_count - 1].watch = wui_tk_yasl_present_watch_ref(w->main_watch);
    return true;
}

void wui_tk_yasl_window_redraw(wui_tk_yasl_window *w)
{
    if (!w || !w->surface || w->closed || w->suspended || w->display_lost) {
        return;
    }
    if (w->timing.dispatch) {
        wui_tk_session_note_redraw(&w->timing);
    }
    if (w->unpaced) {
        /* The configuration asked for tearing, so a frame does not wait for
         * the display. */
        for (int i = 0; i < w->native_count; i++) {
            if (w->natives[i].surface && !w->natives[i].gpu_detached) {
                wui_tk_yasl_window_native_request_draw(w, w->natives[i].surface);
            }
        }
        wui_tk_yasl_host_schedule(w->host);
        return;
    }
    /* CPU surfaces request a REFRESH for back-pressure; native GPU surfaces
     * plan their start directly with the frame pacer so continuous frames start
     * just in time without an open-loop frame-request timer. */
    for (int i = 0; i < w->native_count; i++) {
        struct wui_tk_yasl_native *n = &w->natives[i];
        struct yasl_surface *s = n->surface;
        /* The attach redraws a surface that waits for the GPU. */
        if (!s || n->gpu_detached) {
            continue;
        }
#ifndef __APPLE__
        if (s == w->surface && n->gpu_layer) {
            window_schedule_native_draw(w, n);
            continue;
        }
#endif
        if (!(w->frame_timer && s == w->surface)) {
            yasl_surface_request_frame(s);
        }
    }
}

uint64_t wui_tk_yasl_window_frame_time_ms(wui_tk_yasl_window *w)
{
    /* A host pass gives one time to its service step and to its frames. */
    if (w && w->host && w->host->frame_ms) {
        return w->host->frame_ms;
    }
    return yasl_time_ns() / 1000000;
}

/* The app ID of this process. It names the window when no title is set. */
static const char *window_app_id(void)
{
    const wui_tk_app_identity *identity = wui_tk_app_identity_current();
    return identity ? identity->id : "";
}

void wui_tk_yasl_window_set_title(wui_tk_yasl_window *w, const char *title)
{
    char *copy = NULL;
    if (title && !(copy = strdup(title))) {
        return;
    }
    free(w->title);
    w->title = copy;
    if (w->surface) {
        yasl_surface_set_title(w->surface, w->title ? w->title : window_app_id());
    }
}

const char *wui_tk_yasl_window_title(const wui_tk_yasl_window *w)
{
    return w ? w->title : NULL;
}

void wui_tk_yasl_window_set_background(wui_tk_yasl_window *w, uint32_t bg)
{
    if (!w) {
        return;
    }
    if (w->has_bg && w->bg == bg) {
        return;
    }
    w->bg = bg;
    w->has_bg = true;
    if (w->surface) {
        yasl_surface_set_background_color(w->surface, bg);
    }
}

uint32_t wui_tk_yasl_window_background(const wui_tk_yasl_window *w)
{
    return w ? w->bg : 0;
}

static bool fifo_push(struct wui_tk_yasl_fifo *f, const wui_tk_input_event *ev)
{
    if (f->len == f->cap) {
        size_t cap = f->cap ? f->cap * 2 : 256;
        wui_tk_input_event *grown = malloc(cap * sizeof(*grown));
        if (!grown) {
            return false;
        }
        for (size_t i = 0; i < f->len; i++) {
            grown[i] = f->ev[(f->head + i) % f->cap];
        }
        free(f->ev);
        f->ev = grown;
        f->head = 0;
        f->cap = cap;
    }
    f->ev[(f->head + f->len++) % f->cap] = *ev;
    return true;
}

static bool fifo_pop(struct wui_tk_yasl_fifo *f, wui_tk_input_event *out)
{
    if (!f->len) {
        return false;
    }
    *out = f->ev[f->head];
    f->head = (f->head + 1) % f->cap;
    f->len--;
    return true;
}

bool wui_tk_yasl_window_inject_input(
    wui_tk_yasl_window *w,
    const wui_tk_input_event *ev)
{
    if (fifo_push(&w->inject, ev)) {
        wui_tk_yasl_host_schedule(w->host);
        return true;
    }
    wui_tk_input_event owned = *ev;
    wui_tk_input_event_release(&owned);
    return false;
}

bool wui_tk_yasl_inject_pop(wui_tk_yasl_window *w, wui_tk_input_event *ev)
{
    return fifo_pop(&w->inject, ev);
}

static struct wui_tk_yasl_native *native_find(
    wui_tk_yasl_window *w,
    const struct yasl_surface *s)
{
    for (int i = 0; i < w->native_count; i++) {
        if (w->natives[i].surface == s) {
            return &w->natives[i];
        }
    }
    return NULL;
}

bool wui_tk_yasl_window_native_add(wui_tk_yasl_window *w, struct yasl_surface *s)
{
    if (w->native_count == WUI_TK_YASL_NATIVE_MAX) {
        return false;
    }
    w->natives[w->native_count++] = (struct wui_tk_yasl_native){ .surface = s };
    return true;
}

void wui_tk_yasl_window_native_remove(
    wui_tk_yasl_window *w,
    struct yasl_surface *s)
{
    struct wui_tk_yasl_native *n = native_find(w, s);
    if (!n) {
        return;
    }
    native_release_gpu(w, n, false);
    wui_tk_yasl_present_watch_unref(n->watch);
    free(n->pixels);
    *n = w->natives[--w->native_count];
    w->natives[w->native_count] = (struct wui_tk_yasl_native){0};
}

static bool native_report(
    struct wui_tk_yasl_native *n,
    bool ok,
    const char *what,
    int err)
{
    if (n && !ok && !n->failing) {
        fprintf(stderr, "window: %s: %s\n", what, err ? strerror(err) : "failed");
    }
    if (n) {
        n->failing = !ok;
    }
    return ok;
}

void wui_tk_yasl_window_native_compose_ptr(
    wui_tk_yasl_window *w,
    struct wui_tk_yasl_native *n,
    wui_tk_framebuffer target)
{
    n->generation++;
    /* A failed present lost the frame, so the next frame paints all. */
    target.fresh = target.fresh || n->repaint;
    n->repaint = false;
    target.history = &n->history;
    /* The frame goes to a drawable, whether the surface holds it already or
     * asks for it while the renderer encodes. */
    n->frame_drawable = target.drawable != NULL || target.acquire != NULL;
    n->frame_submitted = false;
    wui_tk_yasl_frame frame = {
        .surface = n->surface,
        .generation = n->generation,
        .target = target,
    };
    wui_tk_yasl_window_compose_frame(w, &frame);
}

void wui_tk_yasl_window_native_compose(
    wui_tk_yasl_window *w,
    int index,
    wui_tk_framebuffer target)
{
    if (!w || index < 0 || index >= w->native_count) {
        return;
    }
    wui_tk_yasl_window_native_compose_ptr(w, &w->natives[index], target);
}

/*
 * The CPU pixels of a native frame. The buffer grows by half and never
 * shrinks. A live resize changes the size at every frame, and each frame
 * would otherwise free and allocate a whole canvas.
 *
 * The renderer asks for these pixels only when the CPU paints the frame.
 * A frame that the GPU takes needs no canvas, so a window whose frames the
 * GPU draws allocates no canvas.
 */
static uint32_t *native_pixels(struct wui_tk_yasl_native *n, wui_tk_vec2i size)
{
    if (size.x <= 0 || size.y <= 0) {
        return NULL;
    }
    size_t need = (size_t)size.x * (size_t)size.y;
    if (n->pixels && need <= n->pixels_cap) {
        return n->pixels;
    }
    size_t cap = n->pixels_cap + n->pixels_cap / 2;
    if (cap < need) {
        cap = need;
    }
    /* The old pixels are stale, so do not copy them with realloc. A new
     * buffer has no pixels. A reallocation only happens when the size grew,
     * and the surface key then repaints every pixel. */
    free(n->pixels);
    n->pixels = malloc(cap * sizeof(*n->pixels));
    n->pixels_cap = n->pixels ? cap : 0;
    return n->pixels;
}

struct gpu_draw {
    wui_tk_yasl_window *w;
    struct wui_tk_yasl_native *n;
};

/* Asks for the next frame of one surface. Paced windows wait for the display;
 * unpaced main surfaces back off briefly (1 ms) on the event loop so a
 * transient drop avoids a full display-refresh stall while a persistent
 * failure still cannot tight-spin. */
static void window_retry(wui_tk_yasl_window *w, struct yasl_surface *s)
{
    if (!w || w->closed || w->display_lost || !s) {
        return;
    }
    if (w->unpaced && s == w->surface && w->host && w->host->loop) {
        if (w->frame_timer) {
            return;
        }
        w->frame_timer = yasl_loop_add_timer(
            w->host->loop, WUI_TK_MS_TO_NS(1), window_frame_due, w);
        if (w->frame_timer) {
            return;
        }
    }
    yasl_surface_request_frame(s);
}

/* The CPU canvas of one GPU frame, when the renderer paints it there. The
 * allocation happens on this call, so a frame that the GPU takes makes no
 * allocation. */
static uint32_t *gpu_cpu_pixels(void *ud, wui_tk_vec2i size)
{
    struct wui_tk_yasl_native *n = ud;
    uint32_t *pixels = native_pixels(n, size);
    (void)native_report(n, pixels != NULL, "gpu frame pixels", ENOMEM);
    return pixels;
}

static void gpu_compose(const wui_tk_yasl_gpu_frame *f, void *ud)
{
    struct gpu_draw *d = ud;
    /* The frame carries no canvas. The renderer asks for one only when the
     * CPU paints the frame. */
    wui_tk_yasl_window_native_compose_ptr(d->w, d->n, (wui_tk_framebuffer){
        .size = f->size,
        .drawable = f->drawable,
        .acquire = f->acquire,
        .acquire_ud = f->acquire_ud,
        .transaction = f->transaction,
        .unpaced = f->unpaced,
        .acquire_pixels = gpu_cpu_pixels,
        .acquire_pixels_ud = d->n,
    });
}

static int yasl_damage_rects(const wui_tk_damage *damage, struct yasl_damage *out)
{
    if (!damage || (unsigned)damage->count > WUI_TK_DAMAGE_MAX_RECTS) return 0;
    for (int i = 0; i < damage->count; i++) {
        wui_tk_rect2i r = damage->rects[i];
        out[i] = (struct yasl_damage){ r.x, r.y, r.width, r.height };
    }
    return damage->count;
}

#ifdef YASL_HAS_DEFER_CPU_RESTORE
struct cpu_restore {
    yasl_surface *surface;
    const struct yasl_cpu_frame *frame;
};

static void restore_pixels(void *ud, const wui_tk_damage *overwrite)
{
    const struct cpu_restore *ctx = ud;
    const struct yasl_cpu_frame *f = ctx->frame;
    struct yasl_damage rects[WUI_TK_DAMAGE_MAX_RECTS];
    int count;
    if (overwrite && wui_tk_damage_is_all(overwrite)) {
        rects[0] = (struct yasl_damage){ 0, 0, f->pixel_width, f->pixel_height };
        count = 1;
    } else {
        count = yasl_damage_rects(overwrite, rects);
    }
    f->restore(ctx->surface, rects, count);
}
#endif

void wui_tk_yasl_window_native_draw(
    wui_tk_yasl_window *w,
    struct yasl_surface *s)
{
    struct wui_tk_yasl_native *n = native_find(w, s);
    if (!n || w->closed || n->gpu_detached ||
        (w->display_lost && wui_tk_yasl_surface_offline(s))) {
        return;
    }
    bool is_main = (s == w->surface);
#ifdef YASL_HAS_FIFO_PACING
    /* A hidden Wayland surface can withhold a frame callback indefinitely.
     * Leave the input and frame plan intact until the compositor replies. */
    if (is_main && n->gpu_layer && (w->present_caps & WUI_TK_GPU_PRESENT_CAP_FIFO) &&
        yasl_surface_defer_present(s)) {
        wui_tk_session_defer(&w->timing, WUI_TK_SESSION_WAIT_COMPOSITOR, true);
        return;
    }
#endif
    wui_tk_session *session = NULL;
    if (is_main) {
        session = window_frame_begin(w);
        wui_tk_yasl_frame_stats_tick(&w->stats);
        wui_tk_yasl_render_begin(&w->stats);
        if (!w->suspended) {
            w->frame++;
        }
    }
    n->frame_drawable = false;
    n->frame_submitted = false;
    bool attempted = true;
    if (n->gpu_layer) {
        if (!n->watch) {
            n->watch = wui_tk_yasl_present_watch_new();
        }
        /* Retain the observer box across gpu_draw so a compose callback that
         * calls wui_tk_yasl_host_set_observer() cannot free it before acquire. */
        wui_tk_yasl_observer_box *observer =
            is_main && w->host ? wui_tk_yasl_observer_box_ref(w->host->observer) : NULL;
        struct gpu_draw d = { .w = w, .n = n };
        if (!wui_tk_yasl_gpu_draw(n->gpu_layer, s,
                                  (wui_tk_yasl_gpu_watch){
                                      .presents = n->watch,
                                      .observer = observer,
                                      .sample = is_main,
                                  },
                                  w->refreshing, gpu_compose, &d)) {
            wui_tk_session_frame_skip(session, WUI_TK_SESSION_NO_DRAWABLE);
            native_report(n, false, "gpu drawable", 0);
            attempted = false;
        }
        wui_tk_yasl_observer_box_unref(observer);
    } else {
        struct yasl_cpu_frame cf = {0};
        int acquired = yasl_cpu_acquire(s, &cf);
        if (acquired == -EAGAIN) {
            /* The surface is waiting for initial configure or a released
             * buffer, so mark the frame drawable to schedule a retry. */
            wui_tk_session_frame_skip(session, WUI_TK_SESSION_NO_BUFFER);
            n->frame_drawable = true;
            attempted = false;
        } else if (acquired != 0) {
            wui_tk_session_frame_skip(session, WUI_TK_SESSION_NO_BUFFER);
            native_report(n, false, "yasl_cpu_acquire", -acquired);
            attempted = false;
        } else if (!cf.pixels || cf.pixel_width <= 0 || cf.pixel_height <= 0 ||
                   (cf.stride_bytes != 0 &&
                    (cf.stride_bytes < 0 ||
                     (size_t)cf.stride_bytes != (size_t)cf.pixel_width * sizeof(uint32_t)))) {
            /* wui_tk_framebuffer assumes tightly packed 32-bit rows without a
             * separate stride field, so discard buffers with a mismatched row
             * stride or invalid dimensions. */
            wui_tk_session_frame_skip(session, WUI_TK_SESSION_INVALID_BUFFER);
            yasl_cpu_discard(s);
            native_report(n, false, "yasl_cpu_acquire", ENOTSUP);
            attempted = false;
        } else {
            n->cpu_direct = true;
            n->cpu_committed = false;
            wui_tk_framebuffer target = {
                .pixels = cf.pixels,
                .size = wui_tk_vec2i_make(cf.pixel_width, cf.pixel_height),
                .fresh = !cf.preserved,
            };
#ifdef YASL_HAS_DEFER_CPU_RESTORE
            struct cpu_restore restore = { s, &cf };
            if (cf.restore) {
                target.restore_pixels = restore_pixels;
                target.acquire_pixels_ud = &restore;
            }
#endif
            wui_tk_yasl_window_native_compose_ptr(w, n, target);
            struct wui_tk_yasl_native *cur = native_find(w, s);
            if (cur) {
                if (cur->cpu_direct && !cur->cpu_committed) {
                    yasl_cpu_discard(s);
                    /* The renderer history describes the discarded frame. */
                    cur->repaint = true;
                }
                cur->cpu_direct = false;
                cur->cpu_committed = false;
            }
        }
    }
    /* Re-lookup because compose callbacks may remove native surfaces or close popups. */
    n = native_find(w, s);
    bool recovering = false;
    bool retry = n && !w->closed && n->frame_drawable && !n->frame_submitted && !w->suspended;
    if (n && is_main && !w->closed && n->gpu_layer) {
        if (n->frame_submitted) {
            w->gpu_attempts = 0u;
            if (w->present_caps & WUI_TK_GPU_PRESENT_CAP_SCALED) {
                window_settle_schedule(w);
            }
        } else if (w->gpu_loss != WUI_TK_GPU_LOSS_NONE) {
            /* The recovery timer replaces the normal redraw. Keep the input
             * for the replacement frame only if this window can reattach. */
            retry = false;
            window_gpu_schedule(w);
            recovering = w->gpu_timer && !w->suspended &&
                (w->gpu_loss != WUI_TK_GPU_LOSS_DEVICE || w->acquire_device);
        }
    }
    if (session) {
        if (retry || recovering) {
            wui_tk_session_frame_retry(&w->timing);
        }
        wui_tk_session_frame_end(session, n && n->frame_submitted);
    }
    /* Three outcomes need the frame again: the GPU dropped it under load or the
     * presentation engine did not show it, no drawable was free, or the draw
     * reported no submit. A submitted frame is not on screen yet, so the
     * window never waits for it here. Ask for the next frame of this surface.
     * A paced retry waits for the display. An unpaced retry uses a timer
     * so a busy GPU cannot spin. */
    if (retry) {
#ifndef __APPLE__
        if (is_main && n->gpu_layer && !w->unpaced) {
            if (!w->frame_timer && !n->needs_draw) {
                window_schedule_native_draw(w, n);
            }
        } else
#endif
        {
            window_retry(w, s);
        }
    }
    if (is_main && !w->closed) {
        /* A pass that the layer could not start is neither submitted nor
         * dropped: there was no frame. */
        if (attempted) {
            if (n && n->frame_submitted) {
                w->stats.frames_submitted++;
            } else {
                w->stats.frames_dropped++;
            }
        }
        stats_collect_presented(w);
        wui_tk_yasl_render_end_and_count_frame(&w->stats);
    }
}

static void host_on_event(void *userdata, const struct yasl_event *ev)
{
    wui_tk_yasl_host_dispatch_event(userdata, ev);
}

/*
 * yasl calls this while the platform blocks the loop, as during a macOS live
 * resize, and when the window changes scale. No host pass runs then. The draw
 * runs a modal service step first, so the owner still applies its due
 * changes. The step and the frame use one time. yasl refuses to create or
 * destroy a surface here, so the modal step opens and closes no window. The
 * frame presents inside the Core Animation transaction of the change, so the
 * new size or scale and its frame show together.
 */
static void on_refresh(struct yasl_surface *s)
{
    wui_tk_yasl_window *w = yasl_surface_get_userdata(s);
    if (!w || w->closed || w->suspended || w->display_lost) {
        return;
    }
    wui_tk_yasl_host *host = w->host;
    uint64_t outer_ms = host ? host->frame_ms : 0;
    uint64_t now_ms = yasl_time_ns() / 1000000;
    if (host) {
        host->frame_ms = now_ms;
    }
    wui_tk_yasl_host_run_service(host, now_ms, true);
    if (!w->closed && s == w->surface && wui_tk_yasl_window_mounted(w)) {
        /* The system can draw before the WINDOW event reports a new size or
         * scale. Without a change, the call lays out nothing. */
        struct yasl_surface_info info = yasl_surface_get_info(s);
        wui_tk_yasl_apply_geometry(w, &info);
    }
    w->refreshing = true;
    wui_tk_yasl_window_native_draw(w, s);
    w->refreshing = false;
    if (host) {
        host->frame_ms = outer_ms;
    }
}

wui_tk_yasl_window *wui_tk_yasl_window_create(
    wui_tk_yasl_host *host,
    const wui_tk_yasl_open_spec *spec)
{
    wui_tk_yasl_window *w = calloc(1, sizeof(*w));
    if (!w) {
        return NULL;
    }
    if (spec && spec->title && !(w->title = strdup(spec->title))) {
        free(w);
        return NULL;
    }
    if (spec) {
        w->compose = spec->compose;
        w->compose_ud = spec->compose_ud;
        if (!spec->graphics_device) {
            w->acquire_device = spec->acquire_device;
            w->release_device = spec->release_device;
            w->device_ud = spec->device_ud;
        }
    }
    if (!wui_tk_yasl_host_add(host, w)) {
        free(w->title);
        free(w);
        return NULL;
    }
    w->host = host;
    /* The keymap of a window is complete at once, so a key that arrives
     * before the first frame still runs an app command. Every window copies
     * the keymap of its host, so the windows start with the same bindings. */
    if (host) {
        if (host->config) {
            w->unpaced = host->config->tearing;
        }
        if (!host->keymap_loaded) {
            wui_tk_input_config_load(&host->keymap);
            host->keymap_loaded = true;
        }
        for (uint8_t scope = 0; scope < WUI_TK_COMMAND_SCOPE_COUNT; scope++) {
            wui_tk_keymap_copy_scope(&w->keymap, &host->keymap, scope);
        }
    }
    w->stats = (wui_tk_yasl_frame_stats){
        .started_ns = yasl_time_ns(),
        .frame_min_ms = 1e18,
    };
    w->hook = (wui_tk_gpu_present_hook){
        .prepare = window_present_prepare,
        .report = window_present_report,
        .userdata = w,
        .lost = window_gpu_lost,
    };
    w->cpu_hook = (wui_tk_gpu_present_hook){
        .prepare = window_present_prepare,
        .report = window_present_report_cpu,
        .userdata = w,
    };
    w->main_watch = wui_tk_yasl_present_watch_new();
    wui_tk_host_reset_pacer(&w->pacer, 0, 0);
    return w;
}

void wui_tk_yasl_window_destroy(wui_tk_yasl_window *w)
{
    if (!w) {
        return;
    }
    wui_tk_yasl_host *host = w->host;
    if (wui_tk_yasl_window_mounted(w)) {
        wui_tk_yasl_ui_destroy(w);
    }
    wui_tk_yasl_host_remove(host, w);
    wui_tk_yasl_window_present_stop(w);
    /* Removing a native surface destroys its renderer target, which reports
     * the renderer's tracked frames through w->hook, so the watch of the main
     * surface goes after every native surface. */
    while (w->native_count) {
        wui_tk_yasl_window_native_remove(w, w->natives[w->native_count - 1].surface);
    }
    if (w->surface) {
        yasl_surface_destroy(w->surface);
    }
    wui_tk_yasl_present_watch_unref(w->main_watch);
    wui_tk_input_event ev;
    while (fifo_pop(&w->inject, &ev)) {
        wui_tk_input_event_release(&ev);
    }
    wui_tk_input_queue_reset(&w->input);
    wui_tk_keymap_free(&w->keymap);
    free(w->inject.ev);
    free(w->ime_preedit);
    free(w->titlebar_areas);
    free(w->title);
    free(w);
}

void wui_tk_yasl_window_close(wui_tk_yasl_window *w)
{
    if (!w || w->closed) {
        return;
    }
    wui_tk_yasl_host *host = w->host;
    w->closed = true;
    wui_tk_yasl_host_remove(host, w);
    if (host) {
        w->next_closing = host->closing;
        host->closing = w;
        wui_tk_yasl_host_schedule(host);
    }
    if (wui_tk_yasl_window_mounted(w)) {
        wui_tk_yasl_ui_closing(w);
    }
    wui_tk_yasl_window_present_stop(w);
    /* A menu popup whose dispatch called this function stays open until that dispatch
     * returns. YASL destroys popups with their parent, so leave both to window_destroy. */
    bool popup_busy = false;
    if (host && wui_tk_yasl_window_mounted(w) && wui_tk_yasl_ui_ptr(w)->menu_popup) {
        for (int d = 0; d < WUI_TK_MENU_MAX_LEVELS; d++) {
            popup_busy |= wui_tk_yasl_ui_ptr(w)->menu_popup[d].surface != NULL;
        }
    }
    if (!popup_busy) {
        wui_tk_yasl_window_native_remove(w, w->surface);
        yasl_surface_destroy(w->surface);
        w->surface = NULL;
    }
    if (host) {
        /* Report empty after teardown so hooks.empty may safely reap or destroy the host. */
        wui_tk_yasl_host_report_empty(host, w);
    } else {
        wui_tk_yasl_window_destroy(w);
    }
}

wui_tk_yasl_window *wui_tk_yasl_window_open(
    wui_tk_yasl_host *host,
    const wui_tk_yasl_open_spec *spec)
{
    static const wui_tk_yasl_config default_cfg = {0};
    const wui_tk_yasl_config *config = (host && host->config) ? host->config : &default_cfg;
    wui_tk_yasl_window *w = wui_tk_yasl_window_create(host, spec);
    if (!w) {
        return NULL;
    }

    wui_tk_vec2i size = wui_tk_yasl_default_size(config, wui_tk_yasl_host_fonts(host));
    if (spec && spec->size.x > 0) {
        size.x = spec->size.x;
    }
    if (spec && spec->size.y > 0) {
        size.y = spec->size.y;
    }

    int init = yasl_init(&(struct yasl_options){
        .app_id = window_app_id(),
        .loop = host ? host->loop : NULL,
        .on_event = host_on_event,
        .userdata = host,
    });
    if (init != 0 && init != -EALREADY) {
        goto fail;
    }

    bool wants_gpu = spec && (spec->graphics_device != NULL || spec->acquire_device != NULL);
#if !defined(__APPLE__)
    if (wants_gpu && !yasl_has_feature(YASL_FEATURE_VULKAN)) {
        wants_gpu = false;
    }
#endif
    void *device = spec ? spec->graphics_device : NULL;
    if (wants_gpu && !device && spec && spec->acquire_device) {
        device = spec->acquire_device(spec->device_ud);
    }
    if (!wants_gpu) {
        device = NULL;
    }

    struct yasl_surface_options options = {
        .title = w->title ? w->title : window_app_id(),
        .width = size.x,
        .height = size.y,
        .type = device ? YASL_SURFACE_NATIVE : YASL_SURFACE_CPU,
        .userdata = w,
        .refresh = on_refresh,
        /* Vsync is on unless the configuration asks for tearing. The platform
         * permits unpaced presentation only when this is set. */
        .tearing = config->tearing,
        .titlebar_overlay = spec && spec->titlebar_overlay,
        .undecorated = spec && spec->client_decorations,
#ifdef YASL_HAS_DEFER_CPU_RESTORE
        .defer_cpu_restore = spec && spec->defer_cpu_restore,
#endif
    };
    w->surface = window_surface_create(&options);
    w->unpaced = config->tearing;
    void *layer = NULL;
    if (w->surface && options.type == YASL_SURFACE_NATIVE &&
        !(layer = wui_tk_yasl_gpu_attach(w->surface, device))) {
        fprintf(stderr, "window: no GPU surface, drawing on the CPU: %s\n",
                strerror(errno));
        yasl_surface_destroy(w->surface);
        options.type = YASL_SURFACE_CPU;
        w->surface = window_surface_create(&options);
    }
    if (!w->surface || !window_main_native_add(w, w->surface)) {
        if (layer && w->surface) {
            wui_tk_yasl_gpu_detach(layer, w->surface);
        }
        goto fail;
    }
    w->natives[w->native_count - 1].gpu_layer = layer;
    if (layer && device) {
        w->gpu_device = *(const wui_tk_gpu_native_handles *)device;
        w->has_gpu_device = true;
    }
    wui_tk_yasl_window_configure_pacer(w, yasl_get_backend() == YASL_BACKEND_X11,
                                       yasl_surface_frame_interval_ns(w->surface));
    if (w->has_bg) {
        yasl_surface_set_background_color(w->surface, w->bg);
    }

    if (config->fullscreen && (!spec || !spec->windowed)) {
        yasl_surface_request(w->surface, YASL_REQUEST_FULLSCREEN);
    }

    struct yasl_surface_info info = yasl_surface_get_info(w->surface);
    w->scale_120 = wui_tk_yasl_scale_120_of(info.scale);
    w->titlebar = wui_tk_yasl_titlebar_of(&info);
    w->chrome_state = info.state;

    w->suspended = (info.state & YASL_STATE_SUSPENDED) != 0;
    w->focused = (info.state & YASL_STATE_ACTIVATED) != 0;
    if (w->focused) {
        wui_tk_yasl_host_observe_focus(host, true);
    }
    wui_tk_yasl_host_observe_fullscreen(host, (info.state & YASL_STATE_FULLSCREEN) != 0);

    wui_tk_yasl_window_redraw(w);
    return w;

fail:
    wui_tk_yasl_window_destroy(w);
    return NULL;
}

static int window_round_i32(double v)
{
    if (!isfinite(v)) {
        return 0;
    }
    if (v <= (double)INT32_MIN) {
        return INT32_MIN;
    }
    if (v >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int)llround(v);
}

wui_tk_yasl_titlebar wui_tk_yasl_titlebar_of(const struct yasl_surface_info *info)
{
    double scale = (isfinite(info->scale) && info->scale > 0.0) ? info->scale : 1.0;
    int x0 = window_round_i32(info->controls_x * scale);
    int y0 = window_round_i32(info->controls_y * scale);
    int x1 = window_round_i32((info->controls_x + info->controls_width) * scale);
    int y1 = window_round_i32((info->controls_y + info->controls_height) * scale);
    int cw = wui_tk_sat_i32((int64_t)x1 - (int64_t)x0);
    int ch = wui_tk_sat_i32((int64_t)y1 - (int64_t)y0);
    return (wui_tk_yasl_titlebar){
        .height = window_round_i32(info->titlebar_height * scale),
        .controls = { .x = x0, .y = y0, .width = cw, .height = ch },
    };
}

static bool titlebar_equal(wui_tk_yasl_titlebar a, wui_tk_yasl_titlebar b)
{
    return a.height == b.height && wui_tk_rect2i_eq(a.controls, b.controls);
}

wui_tk_yasl_titlebar wui_tk_yasl_window_titlebar(const wui_tk_yasl_window *w)
{
    return w ? w->titlebar : (wui_tk_yasl_titlebar){0};
}

/* Stores `titlebar` as the system title bar of `w`. Returns true when it
 * changed. */
static bool store_titlebar(wui_tk_yasl_window *w, wui_tk_yasl_titlebar titlebar)
{
    if (titlebar_equal(w->titlebar, titlebar)) {
        return false;
    }
    w->titlebar = titlebar;
    return true;
}

void wui_tk_yasl_apply_geometry(
    wui_tk_yasl_window *w,
    const struct yasl_surface_info *info)
{
    wui_tk_yasl_geometry g = {
        .size = { .x = info->pixel_width, .y = info->pixel_height },
        .scale_120 = wui_tk_yasl_scale_120_of(info->scale),
    };
    w->scale_120 = g.scale_120;
    /* A new scale also changes the title bar in device pixels. Store it
     * without a layout of its own: wui_tk_yasl_ui_configure lays out once for
     * all three, after it builds the fonts for the new scale. */
    bool retitled = store_titlebar(w, wui_tk_yasl_titlebar_of(info));
    /* A compositor can change decorations without changing the viewport. */
    unsigned changed = w->chrome_state ^ info->state;
    w->chrome_state = info->state;
    retitled |= (changed & (YASL_STATE_CSD | YASL_STATE_FULLSCREEN |
                            YASL_STATE_MAXIMIZED | YASL_STATE_TILED)) != 0u;
    if (wui_tk_yasl_window_mounted(w)) {
        wui_tk_yasl_ui_configure(w, g, retitled);
    } else {
        wui_tk_yasl_window_repaint_all(w);
        wui_tk_yasl_window_redraw(w);
    }
}

void wui_tk_yasl_window_test_apply_geometry(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_geometry_info *info)
{
    if (!w || !info) {
        return;
    }
    struct yasl_surface_info yasl_info = {
        .width = info->width,
        .height = info->height,
        .pixel_width = info->pixel_width,
        .pixel_height = info->pixel_height,
        .scale = info->scale,
        .state = info->state,
        .titlebar_height = info->titlebar_height,
        .controls_x = info->controls_x,
        .controls_y = info->controls_y,
        .controls_width = info->controls_width,
        .controls_height = info->controls_height,
    };
    wui_tk_yasl_apply_geometry(w, &yasl_info);
}

void wui_tk_yasl_window_test_set_titlebar(
    wui_tk_yasl_window *w,
    wui_tk_yasl_titlebar titlebar)
{
    if (store_titlebar(w, titlebar) && wui_tk_yasl_window_mounted(w)) {
        wui_tk_yasl_ui_configure(
            w,
            (wui_tk_yasl_geometry){
                .size = wui_tk_surface_viewport(&w->ui.screen),
                .scale_120 = w->scale_120,
            },
            true);
    }
}

void wui_tk_yasl_window_set_titlebar_style(
    wui_tk_yasl_window *w,
    wui_tk_yasl_titlebar_style style)
{
    if (!w || w->titlebar_style == style) {
        return;
    }
    w->titlebar_style = style;
    if (w->surface) {
        yasl_surface_set_titlebar_style(w->surface, (enum yasl_titlebar_style)style);
    }
}

wui_tk_yasl_titlebar_style wui_tk_yasl_window_titlebar_style(
    const wui_tk_yasl_window *w)
{
    return w ? w->titlebar_style : WUI_TK_YASL_TITLEBAR_SYSTEM;
}

bool wui_tk_yasl_window_set_titlebar_areas(
    wui_tk_yasl_window *w,
    const wui_tk_rect2i *areas,
    int count)
{
    if (!w || count < 0 || (count && !areas)) {
        return false;
    }
    bool same = count == w->titlebar_area_count;
    for (int i = 0; same && i < count; i++) {
        same = wui_tk_rect2i_eq(areas[i], w->titlebar_areas[i]);
    }
    if (same) {
        return true;
    }
    wui_tk_rect2i *copy = NULL;
    if (count) {
        copy = malloc((size_t)count * sizeof(*copy));
        if (!copy) {
            return false;
        }
        memcpy(copy, areas, (size_t)count * sizeof(*copy));
    }
    free(w->titlebar_areas);
    w->titlebar_areas = copy;
    w->titlebar_area_count = count;
    if (!w->surface) {
        return false;
    }
    if (w->chrome_state & YASL_STATE_CSD) {
        return true;
    }
    double scale = wui_tk_yasl_window_scale(w);
    struct yasl_rect *logical = count ? malloc((size_t)count * sizeof(*logical)) : NULL;
    if (count && !logical) {
        return false;
    }
    for (int i = 0; i < count; i++) {
        logical[i] = (struct yasl_rect){
            .x = areas[i].x / scale,
            .y = areas[i].y / scale,
            .width = areas[i].width / scale,
            .height = areas[i].height / scale,
        };
    }
    bool set = yasl_surface_set_titlebar_areas(w->surface, logical, (size_t)count) == 0;
    free(logical);
    return set;
}

const wui_tk_rect2i *wui_tk_yasl_window_titlebar_areas(
    const wui_tk_yasl_window *w,
    int *count)
{
    if (count) {
        *count = w ? w->titlebar_area_count : 0;
    }
    return w ? w->titlebar_areas : NULL;
}

bool wui_tk_yasl_window_has_gpu(const wui_tk_yasl_window *w)
{
    for (int i = 0; w && i < w->native_count; i++) {
        if (w->natives[i].gpu_layer) {
            return true;
        }
    }
    return false;
}

void wui_tk_yasl_window_compose_frame(
    wui_tk_yasl_window *w,
    wui_tk_yasl_frame *frame)
{
    if (w && !w->closed && w->compose) {
        w->compose(w, frame, w->compose_ud);
    } else if (w && frame) {
        wui_tk_damage damage = {0};
        wui_tk_damage_add_all(&damage);
        (void)wui_tk_yasl_window_present(w, frame, &damage, false);
    }
}

bool wui_tk_yasl_window_present(
    wui_tk_yasl_window *w,
    wui_tk_yasl_frame *frame,
    const wui_tk_damage *damage,
    bool presented)
{
    if (!w || w->closed || !frame || !frame->surface) {
        return false;
    }
    struct wui_tk_yasl_native *n = native_find(w, frame->surface);
    if (frame->target.drawable || frame->target.acquire) {
        /* A drop is not an error: the GPU reports that it presented nothing.
         * A true result means that the presentation engine accepted the frame,
         * not that the frame reached the screen. The display reports that
         * later, through the presentation handler. The window asks for the next
         * frame when the result is false. A failed present loses the pixels of
         * the canvas, so the next frame paints every pixel again. */
        if (n) {
            n->frame_submitted = presented;
            n->repaint = !presented;
        }
        if (presented) {
            yasl_surface_note_present(frame->surface);
        }
        return presented;
    }
    const struct yasl_damage *yd_ptr = NULL;
    int yd_count = 0;
    struct yasl_damage yd[WUI_TK_DAMAGE_MAX_RECTS];
    if (damage && !wui_tk_damage_is_all(damage) &&
        (unsigned)damage->count <= WUI_TK_DAMAGE_MAX_RECTS) {
        yd_ptr = yd;
        yd_count = yasl_damage_rects(damage, yd);
        if (yd_count == 0) {
            /* A compositor can leave a commit without damage unreported, and
             * the next frame waits for that report. One pixel is enough. */
            yd[yd_count++] = (struct yasl_damage){ 0, 0, 1, 1 };
        }
    }
    uint64_t token = 0;
#ifndef __APPLE__
    /* Cocoa gives CPU frames no presentation feedback, so they stay untagged. */
    if (frame->surface == w->surface) {
        token = wui_tk_yasl_present_mark(&w->present, &w->cpu_hook, frame->surface,
                                         w->frame_start_ns);
    }
#endif
    int status = yasl_cpu_commit(frame->surface, yd_ptr, yd_count, token);
    if (token) {
        wui_tk_yasl_present_settle(&w->present, token, status, wui_tk_time_now_ns());
    }
    if (status && frame->surface == w->surface) {
        wui_tk_session_frame_skip(w->timing.session, WUI_TK_SESSION_PRESENT_FAILED);
    }
    if (n) {
        n->cpu_committed = true;
        n->cpu_direct = false;
        n->frame_submitted = (status == 0);
        n->repaint = (status != 0);
    }
    return native_report(n, status == 0, "yasl_cpu_commit", -status);
}

wui_tk_yasl_host *wui_tk_yasl_window_host(const wui_tk_yasl_window *w)
{
    return w ? w->host : NULL;
}

uint32_t wui_tk_yasl_window_double_click_ms(const wui_tk_yasl_window *w)
{
    return (w && w->double_click_ms)
        ? w->double_click_ms
        : (uint32_t)yasl_get_double_click_ms();
}

struct yasl_surface *wui_tk_yasl_window_surface(const wui_tk_yasl_window *w)
{
    return w ? w->surface : NULL;
}

/*
 * Moves the reports that the display sent since the last read into the counts
 * of the window. A report arrives on a thread of the display at any time, so a
 * read of the stats includes a report that arrived since the last draw.
 */
static void stats_collect_presented(wui_tk_yasl_window *w)
{
    struct wui_tk_yasl_native *n = w->surface ? native_find(w, w->surface) : NULL;
    if (n && n->watch) {
        w->stats.frames_presented += wui_tk_yasl_present_watch_take_presented(n->watch);
    }
}

wui_tk_yasl_frame_stats *wui_tk_yasl_window_stats(wui_tk_yasl_window *w)
{
    if (!w) {
        return NULL;
    }
    stats_collect_presented(w);
    return &w->stats;
}

bool wui_tk_yasl_window_closed(const wui_tk_yasl_window *w)
{
    return !w || w->closed;
}

wui_tk_vec2i wui_tk_yasl_window_size(const wui_tk_yasl_window *w)
{
    if (!w || !w->surface) {
        return (wui_tk_vec2i){0};
    }
    struct yasl_surface_info info = yasl_surface_get_info(w->surface);
    return (wui_tk_vec2i){ .x = info.pixel_width, .y = info.pixel_height };
}

bool wui_tk_yasl_window_suspended(const wui_tk_yasl_window *w)
{
    return w->suspended;
}

uint32_t wui_tk_yasl_window_frame_count(const wui_tk_yasl_window *w)
{
    return w->frame;
}

wui_tk_yasl_pointer wui_tk_yasl_window_pointer(const wui_tk_yasl_window *w)
{
    return w->pointer;
}

void wui_tk_yasl_window_repaint_all(wui_tk_yasl_window *w)
{
    if (w) {
        w->repaint = true;
    }
}

bool wui_tk_yasl_window_take_repaint(wui_tk_yasl_window *w)
{
    bool repaint = w && w->repaint;
    if (w) {
        w->repaint = false;
    }
    return repaint;
}

const wui_tk_input_keyboard_state *wui_tk_yasl_window_keyboard(
    const wui_tk_yasl_window *w)
{
    return &w->keyboard;
}

const wui_tk_keymap *wui_tk_yasl_window_keymap(const wui_tk_yasl_window *w)
{
    return w ? &w->keymap : NULL;
}

wui_tk_keymap *wui_tk_yasl_window_keymap_mut(wui_tk_yasl_window *w)
{
    return w ? &w->keymap : NULL;
}

wui_tk_input_queue *wui_tk_yasl_window_input_queue(wui_tk_yasl_window *w)
{
    return w ? &w->input : NULL;
}

int wui_tk_yasl_window_native_count(const wui_tk_yasl_window *w)
{
    return w ? w->native_count : 0;
}

struct yasl_surface *wui_tk_yasl_window_native_surface_at(
    const wui_tk_yasl_window *w,
    int index)
{
    if (!w || index < 0 || index >= w->native_count) {
        return NULL;
    }
    return w->natives[index].surface;
}

bool wui_tk_yasl_window_native_submitted(
    const wui_tk_yasl_window *w,
    int index)
{
    if (!w || index < 0 || index >= w->native_count) {
        return false;
    }
    return w->natives[index].frame_submitted;
}

bool wui_tk_yasl_window_native_repaint(
    const wui_tk_yasl_window *w,
    int index)
{
    if (!w || index < 0 || index >= w->native_count) {
        return false;
    }
    return w->natives[index].repaint;
}

void wui_tk_yasl_window_native_set_repaint(
    wui_tk_yasl_window *w,
    int index,
    bool repaint)
{
    if (!w || index < 0 || index >= w->native_count) {
        return;
    }
    w->natives[index].repaint = repaint;
}

wui_tk_yasl_present_watch *wui_tk_yasl_window_native_watch(
    const wui_tk_yasl_window *w,
    int index)
{
    if (!w || index < 0 || index >= w->native_count) {
        return NULL;
    }
    return w->natives[index].watch;
}

void wui_tk_yasl_window_native_history_release(
    wui_tk_yasl_window *w,
    int index)
{
    if (!w || index < 0 || index >= w->native_count) {
        return;
    }
    wui_tk_framebuffer_history_release(&w->natives[index].history);
}

void wui_tk_yasl_window_test_set_surface(
    wui_tk_yasl_window *w,
    struct yasl_surface *s)
{
    if (!w) {
        return;
    }
    w->surface = s;
    if (s && !native_find(w, s)) {
        (void)window_main_native_add(w, s);
    }
}

void wui_tk_yasl_host_reload_input(wui_tk_yasl_host *host)
{
    if (!host) {
        return;
    }
    wui_tk_input_config_load(&host->keymap);
    host->keymap_loaded = true;
    /* The shortcut state of each window stays. A key that is down keeps the
     * route of its press, so its repeats and its release do not reach the
     * content. */
    for (int i = 0; i < host->count; i++) {
        wui_tk_keymap_copy_scope(&host->windows[i]->keymap, &host->keymap,
                                 WUI_TK_COMMAND_SCOPE_APP);
    }
}

bool wui_tk_yasl_host_bind_scope(
    wui_tk_yasl_host *host,
    const wui_tk_command_registry *reg,
    uint8_t scope,
    const char *spec)
{
    /* The app scope belongs to input.conf, and a reload replaces it. */
    if (!host || scope == WUI_TK_COMMAND_SCOPE_APP ||
        !wui_tk_keymap_apply_spec_registry(&host->keymap, reg, scope, spec)) {
        return false;
    }
    bool copied = true;
    for (int i = 0; i < host->count; i++) {
        copied &= wui_tk_keymap_copy_scope(&host->windows[i]->keymap,
                                           &host->keymap, scope);
    }
    return copied;
}

void wui_tk_yasl_host_release_scope(wui_tk_yasl_host *host, uint8_t scope)
{
    if (scope == WUI_TK_COMMAND_SCOPE_APP || scope >= WUI_TK_COMMAND_SCOPE_COUNT) {
        return;
    }
    if (host) {
        wui_tk_keymap_clear_scope(&host->keymap, scope);
        for (int i = 0; i < host->count; i++) {
            wui_tk_keymap_clear_scope(&host->windows[i]->keymap, scope);
        }
    }
    wui_tk_command_scope_release(scope);
}

wui_tk_status wui_tk_yasl_window_copy(
    wui_tk_yasl_window *w,
    wui_tk_yasl_selection sel,
    const char *text)
{
    (void)w;
    return yasl_clipboard_set((enum yasl_selection)sel, text) == 0 ? WUI_TK_OK : WUI_TK_ERR_IO;
}

void wui_tk_yasl_window_paste(wui_tk_yasl_window *w, wui_tk_yasl_selection sel)
{
    if (w && w->surface) {
        yasl_clipboard_request(w->surface, (enum yasl_selection)sel);
    }
}

int wui_tk_yasl_window_modifiers(const wui_tk_yasl_window *w)
{
    return w ? w->modifiers : 0;
}

wui_tk_yasl_logical_point wui_tk_yasl_window_logical(
    const wui_tk_yasl_window *w,
    wui_tk_vec2i device)
{
    double scale = wui_tk_yasl_window_scale(w);
    return (wui_tk_yasl_logical_point){
        .x = device.x / scale,
        .y = device.y / scale,
    };
}

bool wui_tk_yasl_window_place_under_pointer(
    wui_tk_yasl_window *w,
    wui_tk_yasl_logical_point at)
{
    return w && w->surface &&
           yasl_surface_place_under_pointer(w->surface, at.x, at.y) == 0;
}

bool wui_tk_yasl_window_drag_carry(
    wui_tk_yasl_window *w,
    wui_tk_yasl_logical_point at)
{
    return w && w->surface && yasl_drag_carry(w->surface, at.x, at.y) == 0;
}

void wui_tk_yasl_window_set_drag_target(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_drag_target *t,
    void *ud)
{
    w->drag_target = t;
    w->drag_ud = ud;
}

const char *wui_tk_yasl_window_ime_preedit(const wui_tk_yasl_window *w)
{
    return w ? w->ime_preedit : NULL;
}

int wui_tk_yasl_window_ime_preedit_begin(const wui_tk_yasl_window *w)
{
    return w ? w->ime_begin : 0;
}

int wui_tk_yasl_window_ime_preedit_end(const wui_tk_yasl_window *w)
{
    return w ? w->ime_end : 0;
}

bool wui_tk_yasl_window_cursor_overlay_supported(const wui_tk_yasl_window *w)
{
    return w && w->surface && wui_tk_yasl_gpu_cursor_supported(w->surface);
}

bool wui_tk_yasl_window_set_cursor_overlay(
    wui_tk_yasl_window *w,
    const wui_tk_yasl_cursor_overlay *ov)
{
    if (!w || !w->surface || !ov) {
        return false;
    }
    bool ok = wui_tk_yasl_gpu_set_cursor(
        w->surface, ov->active, ov->visible, ov->rect,
        ov->color, ov->pixels, ov->key);
    w->cursor_overlay_active = ov->active && ok;
    return w->cursor_overlay_active;
}

bool wui_tk_yasl_window_cursor_overlay_visible(
    wui_tk_yasl_window *w,
    bool visible)
{
    if (!w || !w->surface || !w->cursor_overlay_active) {
        return false;
    }
    return wui_tk_yasl_gpu_set_cursor_visible(w->surface, visible);
}

bool wui_tk_yasl_window_cursor_overlay_active(const wui_tk_yasl_window *w)
{
    return w && w->cursor_overlay_active;
}

bool wui_tk_yasl_window_has_popup(const wui_tk_yasl_window *w)
{
    return w && w->ui.menu_popups > 0;
}
