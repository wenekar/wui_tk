#include "wui_tk/app.h"

#include "app/testing.h"
#include "wui_tk/desktop.h"
#ifdef WUI_TK_APP_HAS_YASL
#  include "wui_tk/host_yasl.h"
#endif
#include "wui_tk/cell_font.h"
#include "wui_tk/damage.h"
#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/host_spi.h"
#include "wui_tk/session_spi.h"
#include "wui_tk/types.h"

#if defined(WUI_TK_ENABLE_VULKAN) && defined(WUI_TK_ENABLE_CELL_GRID) && !defined(__APPLE__)
#define WUI_TK_APP_VULKAN
#endif

#if defined(WUI_TK_ENABLE_METAL) && defined(WUI_TK_ENABLE_CELL_GRID)
#define WUI_TK_APP_ASYNC_METAL
#endif

/* Linux and Windows window hosts report frames through the runner's present hooks, which
 * feed the frame pacer, and commit only the damage of CPU frames. On Apple platforms, Metal
 * reports through its observer box and does not feed the pacer, and Cocoa CPU frames commit
 * the whole surface. */
#ifndef __APPLE__
#define WUI_TK_APP_PRESENT_HOOKS
#endif

#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
typedef SRWLOCK app_mutex;
#  define APP_MUTEX_INIT SRWLOCK_INIT
static void lock(app_mutex *mutex) { AcquireSRWLockExclusive(mutex); }
static void unlock(app_mutex *mutex) { ReleaseSRWLockExclusive(mutex); }
static void destroy_mutex(app_mutex *mutex) { (void)mutex; }
#else
#  include <pthread.h>
typedef pthread_mutex_t app_mutex;
#  define APP_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
static void lock(app_mutex *mutex) { pthread_mutex_lock(mutex); }
static void unlock(app_mutex *mutex) { pthread_mutex_unlock(mutex); }
static void destroy_mutex(app_mutex *mutex) { pthread_mutex_destroy(mutex); }
#endif

/* Delay before the runner retries a frame that found no drawable or buffer. */
#define FRAME_RETRY_MS 16

typedef struct app_task {
    struct app_task *next;
    wui_tk_app_task_fn fn;
    void *userdata;
    uint64_t due_ns;
    wui_tk_app_timer_id id;
} app_task;

struct wui_tk_app {
    wui_tk_app_window window;
    wui_tk_session_track timing;
    const wui_tk_app_window_ops *ops;
    const wui_tk_app_desc *desc;
    wui_tk_css_sheet sheet;
    wui_tk_palette palette;
    wui_tk_theme_preset theme;
    bool changing_theme;
    bool desktop_active;
#ifdef WUI_TK_APP_HAS_YASL
    struct wui_tk_fs_watch *theme_watch;
#endif
    wui_tk_font_session *fonts;
    bool owns_fonts;
#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_framebuffer_history grid_history;
    bool use_grid_gpu;
#ifdef WUI_TK_APP_VULKAN
    wui_tk_gpu_loss loss;
    uint32_t restart_delay_ms;
    uint64_t restart_at_ms;
#endif
#endif
#ifdef WUI_TK_APP_ASYNC_METAL
    wui_tk_gpu_target *metal_target;
    wui_tk_damage_tracker metal_damage;
#endif
#ifdef WUI_TK_APP_PRESENT_HOOKS
    /* The hook of the renderer, whose reports the runner marks as fixed-rate estimates on
     * X11, and the hook of the window host's CPU frames, whose reports the host already
     * classifies. */
    wui_tk_gpu_present_hook present_hook;
    wui_tk_gpu_present_hook cpu_hook;
    wui_tk_host_pacer pacer;
    wui_tk_host_frame_plan plan;
    /* Planned start of the next frame, or 0 while no frame waits for its start. */
    uint64_t frame_due_ns;
    /* Time when the loop first saw that the next frame is needed, or 0 while no frame is
     * pending. */
    uint64_t request_ns;
    /* Time when the window host committed the newest tracked CPU frame. */
    uint64_t cpu_commit_ns;
    /* CPU frames that the window host tracks and has not reported yet. */
    _Atomic uint32_t cpu_outstanding;
    uint32_t present_caps;
    bool x11;
#endif
    /* Damage since the last presented frame, shared by CPU and GPU paths, and
     * the pixel size, scale, and clear color of that frame, which repaint every
     * pixel when they change. */
    wui_tk_damage_tracker scene_tracker;
    wui_tk_damage scene_damage;
    wui_tk_vec2i last_pixels;
    float last_dpr;
    wui_tk_color last_clear;
    bool presented_once;
    uint32_t scale_120;
    uint64_t font_epoch;
    /* The UI asked for a frame that has not been built yet. */
    bool frame_requested;
    /* Scene storage that every frame reuses. */
    wui_tk_scene scene;
    /* time_ms() value when the UI or a retry needs the next frame, or 0 for none. */
    uint64_t deadline;
    /* A frame is being built or presented. */
    bool drawing;
    /* Error of a frame that draw_in_pump() drew. It ends the run after pump() returns. */
    wui_tk_status draw_status;
#ifdef WUI_TK_APP_ASYNC_METAL
    /* A worker acquires the next drawable of metal_target. */
    bool metal_pending;
#endif
    wui_tk_app_info info;
    atomic_bool redraw;
    atomic_bool quit;
    app_mutex post_mutex;
    app_task *post_head;
    app_task *post_tail;
    atomic_bool post_pending;
    bool tasks_closed;
    app_task *timers;
    wui_tk_app_timer_id last_timer_id;
};

static atomic_flag g_app_active = ATOMIC_FLAG_INIT;
static _Thread_local wui_tk_app *g_current_app;

static uint64_t time_ms(void) {
    return wui_tk_time_now_ns() / UINT64_C(1000000);
}

static uint64_t frame_interval_ns(wui_tk_app *app) {
    return app->ops->frame_interval_ns ? app->ops->frame_interval_ns(&app->window) : 0u;
}

#ifdef WUI_TK_APP_PRESENT_HOOKS
/* The refresh interval assumed while the window host reports none. */
#define APP_DEFAULT_REFRESH_NS UINT64_C(16666667)

static void runner_present_prepare(
    void *userdata, const wui_tk_gpu_present_info *info, wui_tk_gpu_present_request *areq) {
    wui_tk_app *app = userdata;
    app->present_caps = info->caps;
    if (!(info->caps & WUI_TK_GPU_PRESENT_CAP_FEEDBACK)) {
        return;
    }
    uint32_t plan_flags = (info->caps & WUI_TK_GPU_PRESENT_CAP_TARGET) ? app->plan.flags : 0u;
    areq->flags = WUI_TK_GPU_PRESENT_TRACK | plan_flags;
    areq->frame_start_ns = app->window.frame_start_ns;
    areq->target_ns = app->plan.target_ns;
    areq->refresh_hint_ns = frame_interval_ns(app);
    if (app->window.observer.begin_present) {
        areq->token = app->window.observer.begin_present(app->window.observer.userdata);
    }
}

/* Runs on any thread. The runner never replaces its observer copy during a run, and target
 * destruction and ops->close() report every tracked frame before the run ends, so no report
 * outlives the observer. */
static void runner_present_note(
    wui_tk_app *app, const wui_tk_gpu_present_report *report, const wui_tk_host_presentation *info) {
    wui_tk_host_note_presentation(&app->pacer, &(wui_tk_host_pacer_sample){
        .frame_start_ns = report->frame_start_ns,
        .acquire_wait_ns = report->acquire_wait_ns,
        .submit_ns = report->submit_ns,
        .queue_done_ns = report->queue_done_ns,
        .presented_ns = info->presented_ns,
        .target_ns = report->target_ns,
        .refresh_ns = info->refresh_ns,
        .flags = info->flags,
    });
    if (app->window.observer.on_presented) {
        app->window.observer.on_presented(app->window.observer.userdata, info);
    }
}

static void runner_present_report(void *userdata, const wui_tk_gpu_present_report *report) {
    wui_tk_app *app = userdata;
    wui_tk_host_presentation info = report->info;
    if (app->x11 && !info.discarded) {
        /* X11 has no variable refresh handling, and Mesa reports the Present time of a copy
         * like that of a flip, so the time is an estimate. */
        info.flags &= ~(WUI_TK_HOST_PRESENT_VARIABLE_RATE | WUI_TK_HOST_PRESENT_VSYNC |
                        WUI_TK_HOST_PRESENT_HW_CLOCK | WUI_TK_HOST_PRESENT_HW_COMPLETION);
        info.flags |= WUI_TK_HOST_PRESENT_FIXED_RATE | WUI_TK_HOST_PRESENT_ESTIMATED;
    }
    runner_present_note(app, report, &info);
}

static void runner_present_prepare_cpu(
    void *userdata, const wui_tk_gpu_present_info *info, wui_tk_gpu_present_request *areq) {
    wui_tk_app *app = userdata;
    runner_present_prepare(app, info, areq);
    if (areq->flags & WUI_TK_GPU_PRESENT_TRACK) {
        atomic_fetch_add_explicit(&app->cpu_outstanding, 1u, memory_order_acq_rel);
        app->cpu_commit_ns = wui_tk_time_now_ns();
    }
}

static void runner_present_report_cpu(void *userdata, const wui_tk_gpu_present_report *report) {
    wui_tk_app *app = userdata;
    uint32_t cur = atomic_load_explicit(&app->cpu_outstanding, memory_order_acquire);
    while (cur > 0u && !atomic_compare_exchange_weak_explicit(
               &app->cpu_outstanding, &cur, cur - 1u,
               memory_order_acq_rel, memory_order_acquire)) {
    }
    runner_present_note(app, report, &report->info);
}

#ifdef WUI_TK_APP_VULKAN
/* The renderer still owns the target until the draw returns. */
static void runner_gpu_lost(void *userdata, wui_tk_gpu_loss loss) {
    wui_tk_app *app = userdata;
    if (app->loss < loss) {
        app->loss = loss;
    }
}
#endif

static void attach_present_hooks(wui_tk_app *app) {
    /* YASL names the platform "X11", and SDL3 names its video driver "x11". */
    const char *platform = app->window.platform;
    app->x11 = platform && (!strcmp(platform, "X11") || !strcmp(platform, "x11"));
    wui_tk_host_reset_pacer(&app->pacer, frame_interval_ns(app),
                            app->x11 ? WUI_TK_HOST_PACER_FIXED_RATE_ONLY : 0u);
    app->plan = (wui_tk_host_frame_plan){0};
    app->frame_due_ns = 0u;
    app->request_ns = 0u;
    app->cpu_commit_ns = 0u;
    atomic_store_explicit(&app->cpu_outstanding, 0u, memory_order_relaxed);
    app->present_caps = 0u;
    app->present_hook = (wui_tk_gpu_present_hook){
        .prepare = runner_present_prepare, .report = runner_present_report, .userdata = app,
#ifdef WUI_TK_APP_VULKAN
        .lost = app->ops->bind_vulkan ? runner_gpu_lost : NULL,
#endif
    };
    app->cpu_hook = (wui_tk_gpu_present_hook){
        .prepare = runner_present_prepare_cpu, .report = runner_present_report_cpu, .userdata = app,
    };
    app->window.drawable.present = &app->present_hook;
    app->window.cpu_present = &app->cpu_hook;
}

/* Returns the kind of the pending frame, which the loop first saw at app->request_ns.
 * animation is true when a due deadline or a frame request of the UI, which input also makes,
 * triggered the frame, and neither the adapter's changed flag nor a wui_tk_app_request_frame()
 * call did. An animation frame requested within 2 refreshes of the previous frame start is
 * CONTINUOUS. The request time, not the planning time, decides, because the frame can wait
 * for the report of the previous frame, which a compositor that latches frames early sends
 * more than 2 refreshes after that frame started; an animation must not then lose its target
 * and start right after each report. */
static uint32_t frame_kind(wui_tk_app *app, bool animation) {
    if (app->window.drawable.allow_tearing) {
        return WUI_TK_HOST_FRAME_UNPACED;
    }
    uint64_t interval = frame_interval_ns(app);
    uint64_t period = interval ? interval : APP_DEFAULT_REFRESH_NS;
    uint64_t last_start = app->window.frame_start_ns;
    if (animation && last_start && app->request_ns >= last_start &&
        app->request_ns - last_start <= 2u * period) {
        return WUI_TK_HOST_FRAME_CONTINUOUS;
    }
    return WUI_TK_HOST_FRAME_ON_DEMAND;
}

/* Returns the milliseconds that a frame of the given kind waits at now_ns until every earlier
 * tracked CPU frame has reported, or 0 when it starts now. A window host commits CPU frames
 * in order, and each commit waits for the refresh of the previous one, so a frame committed
 * while another one waits for its refresh queues behind it, and the queue would delay every
 * later frame by a refresh. So CONTINUOUS and ON_DEMAND frames, including window events and
 * input, wait. The wait ends at the last report or, when the platform withholds a report, as
 * for a hidden window, max(4 refreshes, 100 ms) after the newest tracked commit; a frame
 * after a longer idle time therefore starts at once even while a report is withheld. */
static uint64_t report_wait_ms(wui_tk_app *app, uint64_t now_ns, uint32_t kind) {
    if (kind == WUI_TK_HOST_FRAME_UNPACED ||
        !atomic_load_explicit(&app->cpu_outstanding, memory_order_acquire)) {
        return 0u;
    }
    uint64_t interval = frame_interval_ns(app);
    uint64_t guard = 4u * (interval ? interval : APP_DEFAULT_REFRESH_NS);
    if (guard < UINT64_C(100000000)) {
        guard = UINT64_C(100000000);
    }
    uint64_t waited = now_ns > app->cpu_commit_ns ? now_ns - app->cpu_commit_ns : 0u;
    if (waited >= guard) {
        return 0u;
    }
    return (guard - waited + UINT64_C(999999)) / UINT64_C(1000000);
}

/* Plans the next frame, of the given kind, at now_ns. */
static void plan_frame(wui_tk_app *app, uint64_t now_ns, uint32_t kind) {
    wui_tk_host_plan_frame(&app->pacer, now_ns, kind, app->present_caps, frame_interval_ns(app),
                           &app->plan);
    app->frame_due_ns = app->plan.start_ns > now_ns ? app->plan.start_ns : 0u;
}
#endif

/* Tracks scene damage since the last presented frame. Retained drawing records
 * every painted change in the scene scopes except CPU images without a
 * generation, which can change under an unchanged scene. Returns true when
 * geometry, scale, clear color, or a CPU image without a generation forces a
 * full repaint. */
static bool track_scene_damage(
    wui_tk_app *app, const wui_tk_scene *scene, const wui_tk_app_geometry *geometry,
    float dpr, wui_tk_color clear) {
    wui_tk_damage_track(&app->scene_tracker, scene, &app->scene_damage);
    bool full = !app->presented_once ||
                geometry->pixels.x != app->last_pixels.x ||
                geometry->pixels.y != app->last_pixels.y ||
                dpr != app->last_dpr ||
                !wui_tk_color_eq(clear, app->last_clear);
    for (uint32_t i = 0u; i < scene->cpu_image_count && !full; i++) {
        full = !scene->cpu_images[i].gen;
    }
    return full;
}

typedef struct window_candidate {
    wui_tk_app_surface surface;
    const wui_tk_app_window_ops *ops;
} window_candidate;

static const window_candidate window_candidates[] = {
#ifdef WUI_TK_APP_HAS_YASL
    {WUI_TK_APP_SURFACE_YASL, &wui_tk_yasl_app_window_ops},
#endif
#ifdef WUI_TK_APP_HAS_SDL3
    {WUI_TK_APP_SURFACE_SDL3, &wui_tk_sdl3_app_window_ops},
#endif
};

const wui_tk_app_window *wui_tk_app_test_window(void) {
    return g_current_app ? &g_current_app->window : NULL;
}

bool wui_tk_app_test_has_gpu_feedback(void) {
#ifdef WUI_TK_APP_PRESENT_HOOKS
    return g_current_app && (g_current_app->present_caps & WUI_TK_GPU_PRESENT_CAP_FEEDBACK);
#else
    return false;
#endif
}

static const wui_tk_app_window_ops *g_test_window_ops;

void wui_tk_app_set_test_window_ops(const wui_tk_app_window_ops *ops) {
    g_test_window_ops = ops;
}

static wui_tk_status resolve_options(
    wui_tk_app_surface *surface, wui_tk_app_renderer *renderer, bool *present_immediate) {
    static const char *const surfaces[] = {"auto", "yasl", "sdl3"};
    static const char *const renderers[] = {"auto", "cpu", "vulkan", "metal"};
    const char *value = getenv("WUI_TK_SURFACE");
    if (value && *value) {
        size_t i = 0u;
        while (i < sizeof(surfaces) / sizeof(*surfaces) && strcmp(value, surfaces[i]) != 0) {
            ++i;
        }
        if (i == sizeof(surfaces) / sizeof(*surfaces)) {
            fputs("wui_tk_app: WUI_TK_SURFACE accepts auto, yasl, or sdl3\n", stderr);
            return WUI_TK_ERR_INVALID_ARG;
        }
        *surface = (wui_tk_app_surface)i;
    }
    value = getenv("WUI_TK_RENDERER");
    if (value && *value) {
        if (!strcmp(value, "opengl") || !strcmp(value, "d3d12") || !strcmp(value, "dx12")) {
            fprintf(stderr, "wui_tk_app: renderer %s is unavailable\n", value);
            return WUI_TK_ERR_UNSUPPORTED;
        }
        size_t i = 0u;
        while (i < sizeof(renderers) / sizeof(*renderers) && strcmp(value, renderers[i]) != 0) {
            ++i;
        }
        if (i == sizeof(renderers) / sizeof(*renderers)) {
            fputs("wui_tk_app: WUI_TK_RENDERER accepts auto, cpu, vulkan, or metal\n", stderr);
            return WUI_TK_ERR_INVALID_ARG;
        }
        *renderer = (wui_tk_app_renderer)i;
    }
    value = getenv("WUI_TK_PRESENT");
    if (value && *value) {
        if (!strcmp(value, "immediate")) {
            *present_immediate = true;
        } else if (strcmp(value, "sync")) {
            fputs("wui_tk_app: WUI_TK_PRESENT accepts sync or immediate\n", stderr);
            return WUI_TK_ERR_INVALID_ARG;
        }
    }
    return WUI_TK_OK;
}

static void close_window(wui_tk_app *app) {
#ifdef __APPLE__
    /* Wait for submitted Metal frames before destroying drawables or CAMetalLayer so
     * in-flight commands cannot reference a torn-down surface. On Vulkan, target destruction
     * inside wui_tk_framebuffer_history_release() waits only on that target's own fences and
     * frames. */
    wui_tk_gpu_context *gpu = app->window.renderer ? wui_tk_renderer_gpu(app->window.renderer) : NULL;
    if (gpu) {
        uint64_t submitted = wui_tk_gpu_submitted_serial(gpu);
        if (submitted > 0u) {
            (void)wui_tk_gpu_wait_serial(gpu, submitted, UINT64_MAX);
        }
    }
#endif
#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_framebuffer_history_release(&app->grid_history);
    app->use_grid_gpu = false;
#endif
#ifdef WUI_TK_APP_ASYNC_METAL
    /* Disconnect any outstanding drawable wake before destroying the host loop. */
    wui_tk_gpu_target_destroy(app->metal_target);
    app->metal_target = NULL;
    wui_tk_damage_tracker_destroy(&app->metal_damage);
#endif
    wui_tk_damage_tracker_destroy(&app->scene_tracker);
    app->presented_once = false;
    if (app->window.state) {
        app->ops->close(&app->window);
    }
    wui_tk_renderer_destroy(app->window.renderer);
    app->window = (wui_tk_app_window){0};
}

static wui_tk_status try_window(
    wui_tk_app *app, const window_candidate *candidate, wui_tk_app_renderer backend,
    const wui_tk_app_desc *desc, wui_tk_surface *ui, bool present_immediate, bool force_vulkan) {
    app->ops = candidate->ops;
    bool cpu = backend == WUI_TK_APP_RENDERER_CPU;
#ifndef WUI_TK_ENABLE_CPU_RENDER
    if (cpu) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
#endif
#ifndef WUI_TK_ENABLE_CELL_GRID
    if (!cpu) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
#endif
#ifdef WUI_TK_ENABLE_CELL_GRID
    bool fake_gpu = !cpu && g_test_window_ops != NULL && candidate->ops->present_gpu != NULL;
#else
    bool fake_gpu = false;
#endif
    app->window.renderer = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        /* An explicit Vulkan request also accepts a software ICD. Auto mode
         * prefers the CPU renderer when there is no hardware device. */
        .gpu.allow_software_vulkan = force_vulkan,
        .disable_gpu = cpu || fake_gpu,
        .fonts = app->fonts,
    });
    if (!app->window.renderer) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    app->window.fonts = app->fonts;
    wui_tk_gpu_context *gpu = wui_tk_renderer_gpu(app->window.renderer);
    if (!cpu && !fake_gpu) {
        wui_tk_gpu_backend_kind expected = backend == WUI_TK_APP_RENDERER_VULKAN
            ? WUI_TK_GPU_BACKEND_VULKAN : WUI_TK_GPU_BACKEND_METAL;
        if (!gpu || wui_tk_gpu_backend(gpu) != expected) {
            close_window(app);
            return WUI_TK_ERR_UNSUPPORTED;
        }
    }
    wui_tk_vec2i size = wui_tk_vec2i_make(desc->size.x ? desc->size.x : 800,
                                         desc->size.y ? desc->size.y : 600);
    const char *title = desc->title ? desc->title : "wui_tk";
    app->window.ui = ui;
    app->window.observer = desc->observer ? *desc->observer : (wui_tk_host_observer){0};
    wui_tk_status status = app->ops->open(
        &app->window, title, desc->app_id ? desc->app_id : title, size);
    if (status == WUI_TK_OK) {
        wui_tk_damage_tracker_reset(&app->scene_tracker);
        app->presented_once = false;
#ifdef WUI_TK_APP_PRESENT_HOOKS
        attach_present_hooks(app);
#endif
    }
    if (status == WUI_TK_OK && fake_gpu) {
#ifdef WUI_TK_ENABLE_CELL_GRID
        app->use_grid_gpu = true;
#endif
    } else if (status == WUI_TK_OK && gpu) {
        if ((backend == WUI_TK_APP_RENDERER_VULKAN || backend == WUI_TK_APP_RENDERER_METAL) &&
            present_immediate) {
            app->window.drawable.allow_tearing = true;
        }
        wui_tk_app_geometry geometry = app->ops->geometry(&app->window);
        if (!geometry.suspended && geometry.pixels.x > 0 && geometry.pixels.y > 0) {
            app->window.drawable.width = (uint32_t)geometry.pixels.x;
            app->window.drawable.height = (uint32_t)geometry.pixels.y;
        }
        /* The probe target presents no frame, so it carries no present hook. */
        wui_tk_gpu_target_desc probe = app->window.drawable;
        probe.present = NULL;
        wui_tk_gpu_target *target = wui_tk_gpu_target_create(gpu, &probe);
        if (!target) {
            status = WUI_TK_ERR_UNSUPPORTED;
        } else {
            /* The grid renderer owns its swapchain. Keep the Metal target only to
             * reserve drawables ahead of building a frame. */
#ifdef WUI_TK_APP_ASYNC_METAL
            if (backend == WUI_TK_APP_RENDERER_METAL) {
                app->metal_target = target;
            } else
#endif
            {
                wui_tk_gpu_target_destroy(target);
            }
#ifdef WUI_TK_ENABLE_CELL_GRID
            app->use_grid_gpu = true;
#else
            status = WUI_TK_ERR_UNSUPPORTED;
#endif
        }
    }
    if (status != WUI_TK_OK) {
        close_window(app);
        return status;
    }
    app->info.surface = candidate->surface;
    app->info.renderer = backend;
    app->info.platform = wui_tk_cstr(app->window.platform);
    return WUI_TK_OK;
}

static wui_tk_status open_window(wui_tk_app *app, const wui_tk_app_desc *desc, wui_tk_surface *ui) {
    wui_tk_app_surface surface = desc->surface;
    wui_tk_app_renderer renderer = desc->renderer;
    bool present_immediate = false;
    wui_tk_status status = resolve_options(&surface, &renderer, &present_immediate);
    if (status != WUI_TK_OK) {
        return status;
    }
    if (g_test_window_ops) {
        window_candidate test = { WUI_TK_APP_SURFACE_YASL, g_test_window_ops };
        return try_window(app, &test,
                          renderer == WUI_TK_APP_RENDERER_AUTO ? WUI_TK_APP_RENDERER_CPU : renderer,
                          desc, ui, present_immediate, renderer == WUI_TK_APP_RENDERER_VULKAN);
    }
    wui_tk_app_renderer backends[] = {
#if defined(WUI_TK_ENABLE_VULKAN)
        WUI_TK_APP_RENDERER_VULKAN,
#elif defined(WUI_TK_ENABLE_METAL)
        WUI_TK_APP_RENDERER_METAL,
#endif
        WUI_TK_APP_RENDERER_CPU
    };
    const wui_tk_app_renderer *choices = backends;
    size_t count = sizeof(backends) / sizeof(*backends);
    if (renderer != WUI_TK_APP_RENDERER_AUTO) {
        choices = &renderer;
        count = 1u;
    }
    wui_tk_status result = WUI_TK_ERR_UNSUPPORTED;
    bool matched_surface = false;
    for (size_t i = 0u; i < sizeof(window_candidates) / sizeof(*window_candidates); ++i) {
        const window_candidate *candidate = &window_candidates[i];
        if (surface != WUI_TK_APP_SURFACE_AUTO && surface != candidate->surface) {
            continue;
        }
        matched_surface = true;
        for (size_t j = 0u; j < count; ++j) {
            status = try_window(app, candidate, choices[j], desc, ui, present_immediate,
                                renderer == WUI_TK_APP_RENDERER_VULKAN);
            if (status == WUI_TK_OK || status == WUI_TK_ERR_OUT_OF_MEMORY) {
                return status;
            }
            if (status != WUI_TK_ERR_UNSUPPORTED) {
                result = status;
            }
        }
    }
    if (!matched_surface) {
        if (surface == WUI_TK_APP_SURFACE_YASL) {
            fputs("wui_tk_app: surface yasl is not enabled in this build\n", stderr);
        } else if (surface == WUI_TK_APP_SURFACE_SDL3) {
            fputs("wui_tk_app: surface sdl3 is not enabled in this build\n", stderr);
        } else {
            fputs("wui_tk_app: no window host is enabled in this build\n", stderr);
        }
    } else {
        fputs("wui_tk_app: cannot open the requested window and renderer\n", stderr);
    }
    return result;
}

void wui_tk_app_get_info(const wui_tk_app *app, wui_tk_app_info *ainfo) {
    app = app ? app : g_current_app;
    if (ainfo) {
        *ainfo = app ? app->info : (wui_tk_app_info){0};
    }
}

void wui_tk_app_set_title(wui_tk_app *app, const char *title) {
    app = app ? app : g_current_app;
    if (app && title && app->ops && app->ops->set_title) {
        app->ops->set_title(&app->window, title);
    }
}

wui_tk_native_window wui_tk_app_native_window(const wui_tk_app *app) {
    app = app ? app : g_current_app;
    if (!app || !app->ops || !app->ops->native_window) {
        return (wui_tk_native_window){0};
    }
    return app->ops->native_window(&app->window);
}

wui_tk_font_session *wui_tk_app_fonts(const wui_tk_app *app) {
    app = app ? app : g_current_app;
    return app ? app->fonts : NULL;
}

void wui_tk_app_request_frame(wui_tk_app *app) {
    /* Workers can request a frame. Only the UI thread owns the active dispatch. */
    if (app && app == g_current_app && app->timing.dispatch) {
        wui_tk_session_note_redraw(&app->timing);
    }
    if (app && !atomic_exchange_explicit(&app->redraw, true, memory_order_acq_rel)) {
        app->ops->wake(&app->window);
    }
}

void wui_tk_app_request_quit(wui_tk_app *app) {
    app = app ? app : g_current_app;
    if (app) {
        atomic_store_explicit(&app->quit, true, memory_order_release);
        app->ops->wake(&app->window);
    }
}

wui_tk_status wui_tk_app_post(wui_tk_app *app, wui_tk_app_task_fn fn, void *userdata) {
    app = app ? app : g_current_app;
    if (!app || !fn || atomic_load_explicit(&app->quit, memory_order_acquire)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    app_task *task = malloc(sizeof(*task));
    if (!task) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    *task = (app_task){.fn = fn, .userdata = userdata};
    lock(&app->post_mutex);
    if (app->tasks_closed) {
        unlock(&app->post_mutex);
        free(task);
        return WUI_TK_ERR_INVALID_ARG;
    }
    bool wake = !app->post_tail;
    if (wake) {
        app->post_head = task;
    } else {
        app->post_tail->next = task;
    }
    app->post_tail = task;
    atomic_store_explicit(&app->post_pending, true, memory_order_release);
    unlock(&app->post_mutex);
    if (wake && app != g_current_app) {
        app->ops->wake(&app->window);
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_app_timer(wui_tk_app *app, uint32_t delay_ms, wui_tk_app_task_fn fn,
                              void *userdata, wui_tk_app_timer_id *atimer) {
    if (atimer) {
        *atimer = 0;
    }
    app = app ? app : g_current_app;
    if (!app || app != g_current_app || !fn || app->tasks_closed ||
        atomic_load_explicit(&app->quit, memory_order_relaxed)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (app->last_timer_id == UINT64_MAX) {
        return WUI_TK_ERR_OVERFLOW;
    }
    app_task *task = malloc(sizeof(*task));
    if (!task) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    uint64_t now = wui_tk_time_now_ns();
    uint64_t delay_ns = UINT64_C(1000000) * delay_ms;
    uint64_t due = delay_ns > UINT64_MAX - now ? UINT64_MAX : now + delay_ns;
    *task = (app_task){.fn = fn, .userdata = userdata, .due_ns = due, .id = ++app->last_timer_id};
    app_task **next = &app->timers;
    while (*next && (*next)->due_ns <= due) {
        next = &(*next)->next;
    }
    task->next = *next;
    *next = task;
    if (atimer) {
        *atimer = task->id;
    }
    return WUI_TK_OK;
}

bool wui_tk_app_cancel_timer(wui_tk_app *app, wui_tk_app_timer_id timer) {
    app = app ? app : g_current_app;
    if (!app || app != g_current_app || !timer) {
        return false;
    }
    for (app_task **next = &app->timers; *next; next = &(*next)->next) {
        app_task *task = *next;
        if (task->id == timer) {
            *next = task->next;
            free(task);
            return true;
        }
    }
    return false;
}

static void free_tasks(app_task *task) {
    while (task) {
        app_task *next = task->next;
        free(task);
        task = next;
    }
}

static app_task *take_posts(wui_tk_app *app) {
    app_task *tasks = app->post_head;
    app->post_head = NULL;
    app->post_tail = NULL;
    atomic_store_explicit(&app->post_pending, false, memory_order_release);
    return tasks;
}

static void close_tasks(wui_tk_app *app) {
    lock(&app->post_mutex);
    app->tasks_closed = true;
    app_task *posts = take_posts(app);
    unlock(&app->post_mutex);
    free_tasks(posts);
    free_tasks(app->timers);
    app->timers = NULL;
}

static void run_task(wui_tk_app *app, app_task *task) {
    wui_tk_session *s = app->timing.session;
    wui_tk_session_task timing;
    bool timed = s && wui_tk_session_task_begin(s, &timing);
    task->fn(app, task->userdata);
    if (timed) {
        wui_tk_session_task_end(s, &timing, WUI_TK_SESSION_UI_TASK, task->due_ns);
    }
    free(task);
}

static void run_tasks(wui_tk_app *app) {
    if (atomic_load_explicit(&app->post_pending, memory_order_acquire)) {
        lock(&app->post_mutex);
        app_task *task = take_posts(app);
        unlock(&app->post_mutex);
        while (task && !atomic_load_explicit(&app->quit, memory_order_acquire)) {
            app_task *next = task->next;
            run_task(app, task);
            task = next;
        }
        free_tasks(task);
    }
    if (app->timers) {
        uint64_t now = wui_tk_time_now_ns();
        wui_tk_app_timer_id last = app->last_timer_id;
        while (app->timers && app->timers->due_ns <= now && app->timers->id <= last &&
                !atomic_load_explicit(&app->quit, memory_order_acquire)) {
            app_task *task = app->timers;
            app->timers = task->next;
            run_task(app, task);
        }
    }
}

static wui_tk_status pump(wui_tk_app *app, int wait_ms) {
    if (atomic_load_explicit(&app->post_pending, memory_order_acquire)) {
        wait_ms = 0;
    } else if (wait_ms != 0 && app->timers) {
        uint64_t now = wui_tk_time_now_ns();
        uint64_t due = app->timers->due_ns;
        uint64_t remaining = due > now ? due - now : 0u;
        uint64_t ms = remaining / UINT64_C(1000000) + (remaining % UINT64_C(1000000) != 0u);
        if (wait_ms < 0 || ms < (uint64_t)wait_ms) {
            wait_ms = ms > INT_MAX ? INT_MAX : (int)ms;
        }
    }
    wui_tk_status status = app->ops->pump(&app->window, wait_ms);
    if (status == WUI_TK_OK) {
        status = app->draw_status;
    }
    /* Sync the pointer cursor right after input even when no frame runs, so
       widgets with cursor changes (such as inputs or selectable labels) update
       the OS cursor without drawing. */
    if (status == WUI_TK_OK && !app->window.closed && app->window.ui && app->ops->cursor) {
        app->ops->cursor(&app->window, wui_tk_surface_cursor(app->window.ui));
    }
    return status;
}

static void sync_retained_scale(wui_tk_app *app, wui_tk_surface *ui, float dpr) {
    float safe_dpr = (isfinite(dpr) && dpr > 0.0f) ? dpr : 1.0f;
    double scaled_d = (double)safe_dpr * 120.0;
    uint32_t scale_120 = 120u;
    if (isfinite(scaled_d) && scaled_d >= 1.0) {
        scale_120 = scaled_d >= (double)UINT32_MAX ? UINT32_MAX : (uint32_t)llround(scaled_d);
        if (scale_120 == 0u) {
            scale_120 = 120u;
        }
    }
    uint64_t epoch = 0u;
    (void)wui_tk_font_get_epoch(app->fonts, &epoch);
    if (app->scale_120 == scale_120 && app->font_epoch == epoch) {
        return;
    }
    wui_tk_css_scale_ctx scale = { .dpi_scale = safe_dpr };
    wui_tk_grid_cell_metrics metrics = {0};
    if (wui_tk_grid_get_cell_metrics(
            app->fonts, (wui_tk_grid_font){ .scale_120 = scale_120 }, &metrics) == WUI_TK_OK &&
        metrics.cell_w > 0 && metrics.cell_h > 0) {
        scale.cell_w = (float)metrics.cell_w;
        scale.cell_h = (float)metrics.cell_h;
        scale.font_size = (float)metrics.pixel_size;
    }
    /* The surface supplies scaled fallback cells and tracks the font epoch. */
    wui_tk_surface_set_scale(ui, scale);
    app->scale_120 = scale_120;
    app->font_epoch = epoch;
}

#ifdef WUI_TK_APP_VULKAN
/* Also limit attempts during animations, which can request a frame sooner
 * than the retry deadline. A successful submission resets the delay. */
static void defer_vulkan(wui_tk_app *app) {
    if (!app->restart_delay_ms) {
        app->restart_delay_ms = FRAME_RETRY_MS;
    } else if (app->restart_delay_ms < 2000u) {
        app->restart_delay_ms *= 2u;
    }
    app->restart_at_ms = time_ms() + app->restart_delay_ms;
}

static bool restart_vulkan(wui_tk_app *app) {
    if (time_ms() < app->restart_at_ms) {
        return false;
    }
    wui_tk_gpu_native_handles handles;
    if (!wui_tk_renderer_native_gpu_device(app->window.renderer, &handles) ||
        !app->ops->bind_vulkan(&app->window, &handles)) {
        defer_vulkan(app);
        return false;
    }
    app->restart_at_ms = 0;
    attach_present_hooks(app);
    return true;
}

static void detach_vulkan(wui_tk_app *app) {
    /* The swapchain owns references to the surface, whose instance in
     * turn belongs to the device context. Release them in that order. */
    wui_tk_framebuffer_history_release(&app->grid_history);
    (void)app->ops->bind_vulkan(&app->window, NULL);
    if (app->loss == WUI_TK_GPU_LOSS_DEVICE) {
        wui_tk_renderer_drop_gpu(app->window.renderer);
    }
    app->loss = WUI_TK_GPU_LOSS_NONE;
    app->presented_once = false;
    defer_vulkan(app);
}
#endif

static wui_tk_status present(
    wui_tk_app *app, const wui_tk_scene *scene, const wui_tk_app_geometry *geometry,
    wui_tk_color clear, uint32_t now_ms) {
    wui_tk_renderer *renderer = app->window.renderer;
#ifdef WUI_TK_ENABLE_CELL_GRID
    if (app->use_grid_gpu) {
#ifdef WUI_TK_APP_VULKAN
        if (app->restart_at_ms && !restart_vulkan(app)) {
            app->window.retry_frame = true;
            return WUI_TK_ERR_IO;
        }
#endif
        wui_tk_grid_frame frame = {
            .ui = scene,
            .ui_font = { .scale_120 = app->scale_120 },
            .base = wui_tk_color_to_argb32(clear) | 0xFF000000u,
            .repaint = true,
        };
        if (app->window.drawable.vk_surface) {
            frame.ui_damage = &app->scene_damage;
            frame.repaint = wui_tk_damage_is_all(&app->scene_damage);
        }
        app->window.retry_frame = false;
#ifdef WUI_TK_APP_ASYNC_METAL
        wui_tk_damage damage;
        if (app->metal_target) {
            app->window.drawable.userdata = wui_tk_metal_target_prepared_drawable(app->metal_target);
            wui_tk_damage_track(&app->metal_damage, scene, &damage);
            for (uint32_t i = 0u; i < scene->cpu_image_count; i++) {
                if (!scene->cpu_images[i].gen) {
                    wui_tk_damage_add_all(&damage);
                    break;
                }
            }
            frame.ui_damage = &damage;
            frame.repaint = wui_tk_damage_is_all(&damage);
        }
#endif
        wui_tk_grid_result res;
        if (app->ops->present_gpu) {
            res = app->ops->present_gpu(&app->window, &app->grid_history, &frame, geometry);
        } else {
            wui_tk_gpu_target_desc drawable = app->window.drawable;
            drawable.width = (uint32_t)geometry->pixels.x;
            drawable.height = (uint32_t)geometry->pixels.y;
            wui_tk_framebuffer fb = {
                .history = &app->grid_history,
                .drawable = &drawable,
                .size = geometry->pixels,
            };
            res = wui_tk_renderer_draw_grid(renderer, &fb, &frame);
        }
#ifdef WUI_TK_APP_ASYNC_METAL
        if (app->metal_target) {
            app->window.drawable.userdata = NULL;
            wui_tk_metal_target_cancel(app->metal_target);
            if (!res.presented) {
                wui_tk_damage_tracker_reset(&app->metal_damage);
            }
        }
#endif
        if (res.presented) {
#ifdef WUI_TK_APP_VULKAN
            app->restart_delay_ms = 0;
#endif
            return WUI_TK_OK;
        }
#ifdef WUI_TK_APP_VULKAN
        if (app->loss != WUI_TK_GPU_LOSS_NONE) {
            detach_vulkan(app);
        }
#endif
        app->window.retry_frame = true;
        return WUI_TK_ERR_IO;
    }
#endif
    wui_tk_status status = wui_tk_renderer_sync_font_atlas(renderer);
    if (status != WUI_TK_OK) {
        return status;
    }
    app->window.retry_frame = false;
    return app->ops->present_cpu(&app->window, scene, geometry, app->info.dpr, clear, now_ms);
}

#ifdef WUI_TK_APP_ASYNC_METAL
static void wake_for_metal_drawable(void *userdata) {
    wui_tk_app *app = userdata;
    app->ops->wake(&app->window);
}

/* Returns true when metal_target does not have the pixel size of geometry. */
static bool metal_target_differs(const wui_tk_app *app, const wui_tk_app_geometry *geometry) {
    uint32_t width, height;
    wui_tk_gpu_target_extent(app->metal_target, &width, &height);
    return width != (uint32_t)geometry->pixels.x || height != (uint32_t)geometry->pixels.y;
}

static void resize_metal_target(wui_tk_app *app, const wui_tk_app_geometry *geometry) {
    (void)wui_tk_gpu_target_resize(app->metal_target, (uint32_t)geometry->pixels.x,
                                   (uint32_t)geometry->pixels.y);
}
#endif

/* Builds a frame and presents it, unless nothing changed since the last presented frame. due
 * is true when the deadline of the UI triggered the frame. Returns WUI_TK_OK after a skipped
 * frame and after a transient failure, which schedules a retry; any other status ends the run. */
static wui_tk_status build_and_present(
    wui_tk_app *app, const wui_tk_app_geometry *geometry, uint64_t now, bool due,
    wui_tk_session *session, bool *submitted) {
    wui_tk_surface *ui = app->window.ui;
    bool redraw_requested =
        atomic_exchange_explicit(&app->redraw, false, memory_order_acq_rel);
    bool window_changed = app->window.changed;
    app->window.changed = false;
    app->frame_requested = false;
    app->info.size = geometry->size;
    app->info.pixel_size = geometry->pixels;
    app->info.dpr = (float)geometry->pixels.x / (float)geometry->size.x;
    bool resized = !wui_tk_vec2i_eq(wui_tk_surface_viewport(ui), geometry->pixels);
    bool forced_redraw = !app->presented_once || redraw_requested ||
                         window_changed || resized;
    ++app->info.frame_index;
    wui_tk_font_begin_frame(app->fonts, app->info.dpr);
    sync_retained_scale(app, ui, app->info.dpr);
    if (resized) {
        wui_tk_surface_resize(ui, geometry->pixels);
    }
    uint64_t prev_frame_start_ns = app->window.frame_start_ns;
    app->window.frame_start_ns = wui_tk_time_now_ns();
    (void)wui_tk_surface_tick(ui, now);
    wui_tk_color clear = ui->impl.palette.background;
    wui_tk_status status = wui_tk_surface_build_scene(ui, &app->scene);
    if (app->ops->cursor) {
        app->ops->cursor(&app->window, wui_tk_surface_cursor(ui));
    }
    app->deadline = wui_tk_surface_next_deadline(ui);
    (void)wui_tk_surface_take_frame_request(ui);
    if (status != WUI_TK_OK || atomic_load_explicit(&app->quit, memory_order_acquire)) {
        if (session) {
            wui_tk_session_frame_skip(session, status != WUI_TK_OK
                ? WUI_TK_SESSION_SCENE_FAILED : WUI_TK_SESSION_CLOSING);
        }
        return status;
    }
    bool full_repaint = track_scene_damage(app, &app->scene, geometry, app->info.dpr, clear);
    if (!forced_redraw && !due && !full_repaint &&
        wui_tk_damage_is_empty(&app->scene_damage)) {
        --app->info.frame_index;
        app->window.frame_start_ns = prev_frame_start_ns;
#ifdef WUI_TK_APP_ASYNC_METAL
        if (app->metal_target) {
            wui_tk_metal_target_cancel(app->metal_target);
        }
#endif
        if (session) wui_tk_session_frame_skip(session, WUI_TK_SESSION_NO_DAMAGE);
        return WUI_TK_OK;
    }
    /* A forced or deadline frame without scene changes still commits, and
     * full damage makes every compositor repaint and report the frame. */
    if (full_repaint || wui_tk_damage_is_empty(&app->scene_damage)) {
        wui_tk_damage_add_all(&app->scene_damage);
    }
    app->last_pixels = geometry->pixels;
    app->last_dpr = app->info.dpr;
    app->last_clear = clear;
#ifdef WUI_TK_APP_PRESENT_HOOKS
    app->window.cpu_damage =
        wui_tk_damage_is_all(&app->scene_damage) ? NULL : &app->scene_damage;
#endif
    uint64_t begin = wui_tk_time_now_ns();
    status = present(app, &app->scene, geometry, clear, (uint32_t)now);
    app->info.render_ms = (double)(wui_tk_time_now_ns() - begin) / 1e6;
#ifdef WUI_TK_APP_PRESENT_HOOKS
    app->window.cpu_damage = NULL;
#endif
    if (status == WUI_TK_OK) {
        *submitted = true;
        app->presented_once = true;
    } else {
        if (session) wui_tk_session_frame_skip(session, WUI_TK_SESSION_PRESENT_FAILED);
        /* The compositor still shows an older frame than the scene that the tracker saw. */
        wui_tk_damage_tracker_reset(&app->scene_tracker);
    }
    if (status == WUI_TK_ERR_IO && app->window.retry_frame) {
        /* A drawable can be temporarily unavailable during a resize. */
        if (session) wui_tk_session_frame_retry(&app->timing);
        uint64_t retry = time_ms() + FRAME_RETRY_MS;
#ifdef WUI_TK_APP_VULKAN
        if (app->restart_at_ms) {
            retry = app->restart_at_ms;
        }
#endif
        if (!app->deadline || retry < app->deadline) {
            app->deadline = retry;
        }
    } else if (status != WUI_TK_OK) {
        return status;
    }
    if (wui_tk_font_needs_frame(app->fonts)) {
        /* The frame dropped glyphs because the glyph atlas was full, and the next
         * frame start empties the atlas, so a frame without other changes draws
         * them. The caller reads redraw before it waits, so no wake-up is needed. The
         * next scene can match this one, whose text lacks the dropped glyphs, so the
         * next frame repaints every pixel. */
        atomic_store_explicit(&app->redraw, true, memory_order_release);
        wui_tk_damage_tracker_reset(&app->scene_tracker);
    }
    return WUI_TK_OK;
}

static wui_tk_status draw_frame(
    wui_tk_app *app, const wui_tk_app_geometry *geometry, uint64_t now, bool due,
    uint64_t planned_start_ns) {
    app->drawing = true;
    wui_tk_session *session = app->timing.session ? wui_tk_session_track_begin(&app->timing) : NULL;
    if (session) {
        wui_tk_session_frame_plan(&app->timing, planned_start_ns, frame_interval_ns(app));
    }
    bool submitted = false;
    wui_tk_status status = build_and_present(app, geometry, now, due, session, &submitted);
    if (session) wui_tk_session_frame_end(session, submitted);
    app->drawing = false;
    return status;
}

static bool is_drawable(const wui_tk_app_geometry *geometry) {
    return !geometry->suspended && geometry->size.x > 0 && geometry->size.y > 0 &&
           geometry->pixels.x > 0 && geometry->pixels.y > 0;
}

/* Implements wui_tk_app_window.draw. The frame acquires its drawable synchronously, because a
 * worker wake cannot end the blocked pump, and it skips frame pacing. */
static int draw_in_pump(wui_tk_app_window *window, bool force) {
    wui_tk_app *app = g_current_app;
    if (!app || window != &app->window || app->drawing || window->closed ||
        app->draw_status != WUI_TK_OK || atomic_load_explicit(&app->quit, memory_order_acquire)) {
        return -1;
    }
    if (force) {
        window->changed = true;
    }
    wui_tk_app_geometry geometry = app->ops->geometry(window);
    if (!is_drawable(&geometry)) {
        if (app->timing.session && (window->changed || app->timing.input_ns)) {
            wui_tk_session_defer(&app->timing, WUI_TK_SESSION_SUSPENDED, false);
        }
        return -1;
    }
    uint64_t now = time_ms();
    bool due = app->deadline && app->deadline <= now;
    if (wui_tk_surface_take_frame_request(window->ui)) {
        app->frame_requested = true;
    }
    if (window->changed || due || app->frame_requested ||
        atomic_load_explicit(&app->redraw, memory_order_acquire)) {
#ifdef WUI_TK_APP_ASYNC_METAL
        if (app->metal_target) {
            /* The layer must not change while the worker acquires a drawable from it. */
            wui_tk_metal_drawable_result acquired;
            if (app->metal_pending &&
                !wui_tk_metal_target_prepare(app->metal_target, wake_for_metal_drawable, app,
                                             &acquired)) {
                return FRAME_RETRY_MS;
            }
            app->metal_pending = false;
            wui_tk_metal_target_cancel(app->metal_target);
            if (metal_target_differs(app, &geometry)) {
                resize_metal_target(app, &geometry);
            }
        }
#endif
#ifdef WUI_TK_APP_PRESENT_HOOKS
        app->frame_due_ns = 0u;
        app->request_ns = 0u;
#endif
        app->draw_status = draw_frame(app, &geometry, now, due, 0);
        if (app->draw_status != WUI_TK_OK) {
            return -1;
        }
        if (atomic_load_explicit(&app->redraw, memory_order_acquire)) {
            return 0;
        }
        now = time_ms();
    }
    if (!app->deadline) {
        return -1;
    }
    uint64_t wait = app->deadline > now ? app->deadline - now : 0u;
    return wait > INT_MAX ? INT_MAX : (int)wait;
}

static wui_tk_status run_loop(wui_tk_app *app, const wui_tk_app_desc *desc) {
    wui_tk_surface *ui = app->window.ui;
    app->window.draw = draw_in_pump;
    wui_tk_status status = WUI_TK_OK;
    bool suspended = false;
    while (!app->window.closed && !atomic_load_explicit(&app->quit, memory_order_acquire)) {
        if (app->window.close_requested) {
            app->window.close_requested = false;
            if (!desc->close || desc->close(desc->userdata)) {
                app->window.closed = true;
                break;
            }
            app->window.changed = true;
        }
        run_tasks(app);
        if (atomic_load_explicit(&app->quit, memory_order_acquire)) {
            break;
        }
        wui_tk_app_geometry geometry = app->ops->geometry(&app->window);
        bool drawable = is_drawable(&geometry);
        uint64_t now = time_ms();
        bool due = app->deadline && app->deadline <= now;
        bool on_demand = app->window.changed ||
            atomic_load_explicit(&app->redraw, memory_order_acquire);
        if (wui_tk_surface_take_frame_request(ui)) {
            app->frame_requested = true;
        }
        bool needs_frame = on_demand || due || app->frame_requested;
        if (app->timing.session) {
            if (!drawable && needs_frame && (!suspended || app->timing.input_ns)) {
                wui_tk_session_defer(&app->timing, WUI_TK_SESSION_SUSPENDED, false);
            }
            suspended = !drawable && needs_frame;
        }
#ifdef WUI_TK_APP_ASYNC_METAL
        if (app->metal_target && (app->metal_pending || (drawable && needs_frame))) {
            bool resized = drawable && metal_target_differs(app, &geometry);
            if (!app->metal_pending && resized) {
                resize_metal_target(app, &geometry);
            }
            wui_tk_metal_drawable_result acquired;
            bool was_pending = app->metal_pending;
            app->metal_pending = !wui_tk_metal_target_prepare(
                app->metal_target, wake_for_metal_drawable, app, &acquired);
            if (app->metal_pending) {
                if (!was_pending && app->timing.session) {
                    wui_tk_session_defer(&app->timing, WUI_TK_SESSION_NO_DRAWABLE, true);
                }
                /* Coalesce redraws and dispatch input until the drawable arrives.
                 * The timeout covers a failed worker wake post. */
                status = pump(app, 50);
                if (status != WUI_TK_OK) {
                    break;
                }
                continue;
            }
            if (acquired.status == WUI_TK_ERR_OUT_OF_MEMORY) {
                if (app->timing.session) {
                    wui_tk_session_defer(&app->timing, WUI_TK_SESSION_NO_DRAWABLE, false);
                }
                status = acquired.status;
                break;
            }
            if (!drawable || !needs_frame || acquired.status != WUI_TK_OK ||
                acquired.width != (uint32_t)geometry.pixels.x ||
                acquired.height != (uint32_t)geometry.pixels.y) {
                /* Drop a stale reservation after resize or suspension. Retry a
                 * transient acquisition failure without spinning. */
                wui_tk_metal_target_cancel(app->metal_target);
                if (drawable && needs_frame && app->timing.session) {
                    wui_tk_session_defer(&app->timing, WUI_TK_SESSION_NO_DRAWABLE, true);
                }
                if (drawable && !resized) {
                    status = pump(app, FRAME_RETRY_MS);
                    if (status != WUI_TK_OK) {
                        break;
                    }
                }
                continue;
            }
        }
#endif
        uint64_t planned_start_ns = 0u;
#ifdef WUI_TK_APP_PRESENT_HOOKS
        if (drawable && needs_frame) {
            uint64_t now_ns = wui_tk_time_now_ns();
            if (!app->frame_due_ns) {
                bool first_request = !app->request_ns;
                if (first_request) {
                    app->request_ns = now_ns;
                }
                bool animation = !on_demand && (due || app->frame_requested);
                uint32_t kind = frame_kind(app, animation);
                uint64_t wait = report_wait_ms(app, now_ns, kind);
                if (wait) {
                    if (first_request && app->timing.session) {
                        wui_tk_session_defer(&app->timing, WUI_TK_SESSION_WAIT_COMPOSITOR, true);
                    }
                    status = pump(app, wait > INT_MAX ? INT_MAX : (int)wait);
                    if (status != WUI_TK_OK) {
                        break;
                    }
                    continue;
                }
                plan_frame(app, now_ns, kind);
            }
            /* Input dispatched while the frame waits joins it. The wait rounds down to whole
             * milliseconds, so the frame starts up to 1 ms early instead of late, and a wait
             * below 1 ms starts the frame at once instead of polling. */
            if (app->frame_due_ns > now_ns &&
                app->frame_due_ns - now_ns >= UINT64_C(1000000)) {
                uint64_t wait = (app->frame_due_ns - now_ns) / UINT64_C(1000000);
                status = pump(app, wait > INT_MAX ? INT_MAX : (int)wait);
                if (status != WUI_TK_OK) {
                    break;
                }
                continue;
            }
            planned_start_ns = app->plan.start_ns;
        }
        app->frame_due_ns = 0u;
        app->request_ns = 0u;
#endif
        if (drawable && needs_frame) {
            status = draw_frame(app, &geometry, now, due, planned_start_ns);
            if (status != WUI_TK_OK || atomic_load_explicit(&app->quit, memory_order_acquire)) {
                break;
            }
            status = pump(app, 0);
        } else {
            int wait = -1;
            if (drawable && app->deadline) {
                uint64_t remaining = app->deadline > now ? app->deadline - now : 0u;
                wait = remaining > INT_MAX ? INT_MAX : (int)remaining;
            }
            status = pump(app, wait);
        }
        if (status != WUI_TK_OK) {
            break;
        }
    }
    app->window.draw = NULL;
    if (app->timing.input_ns) {
        wui_tk_session_defer(&app->timing, WUI_TK_SESSION_CLOSING, false);
    }
    wui_tk_scene_destroy(&app->scene);
    return status;
}

typedef struct app_css_report {
    const wui_tk_app_desc *desc;
    bool syntax_error;
} app_css_report;

static void report_css(const wui_tk_css_diagnostic *diagnostic, void *userdata) {
    app_css_report *report = userdata;
    if (diagnostic->kind == WUI_TK_CSS_DIAG_INVALID_SYNTAX) {
        report->syntax_error = true;
    }
    if (report->desc->css_diagnostic) {
        report->desc->css_diagnostic(diagnostic, report->desc->userdata);
        return;
    }
    static const char *const reasons[] = {
        [WUI_TK_CSS_DIAG_UNKNOWN_PROPERTY] = "unknown property",
        [WUI_TK_CSS_DIAG_INVALID_VALUE] = "invalid value",
        [WUI_TK_CSS_DIAG_INVALID_SYNTAX] = "invalid syntax",
        [WUI_TK_CSS_DIAG_UNSUPPORTED_SELECTOR] = "unsupported selector",
    };
    const char *reason = diagnostic->kind < sizeof(reasons) / sizeof(reasons[0])
        ? reasons[diagnostic->kind] : "invalid CSS";
    fprintf(stderr, "wui_tk_app: CSS %zu:%zu: %s", diagnostic->line, diagnostic->column, reason);
    if (diagnostic->property.len && diagnostic->property.data) {
        size_t length = diagnostic->property.len;
        fprintf(stderr, " (%.*s)", length > INT_MAX ? INT_MAX : (int)length,
                diagnostic->property.data);
    }
    fputc('\n', stderr);
}

static wui_tk_status build_app_sheet(
    const wui_tk_app_desc *desc,
    const wui_tk_palette *palette,
    const wui_tk_metrics *metrics,
    wui_tk_css_sheet *sheet) {
    wui_tk_status status = WUI_TK_OK;
    if (!wui_tk_css_sheet_has_defaults(desc->sheet)) {
        status = wui_tk_css_init_default(sheet);
    }
    if (status != WUI_TK_OK) {
        return status;
    }
    if (desc->sheet) {
        status = wui_tk_css_sheet_append(sheet, desc->sheet);
    } else {
        wui_tk_css_sheet theme = {0};
        status = wui_tk_css_from_palette(&theme, palette, metrics);
        if (status == WUI_TK_OK) {
            status = wui_tk_css_sheet_append(sheet, &theme);
        }
        wui_tk_css_sheet_destroy(&theme);
    }
    if (status != WUI_TK_OK || !desc->css) {
        return status;
    }
    app_css_report report = {.desc = desc};
    status = wui_tk_css_parse_with_diagnostics(sheet, wui_tk_cstr(desc->css), report_css, &report);
    return status == WUI_TK_OK && report.syntax_error ? WUI_TK_ERR_VALIDATION : status;
}

static wui_tk_status apply_colors(wui_tk_app *app, wui_tk_theme_preset theme,
                                  const wui_tk_desktop_theme *desktop) {
    if (!desktop && !app->desktop_active && app->theme == theme) {
        return WUI_TK_OK;
    }
    wui_tk_palette palette = desktop ? desktop->palette : wui_tk_palette_preset(theme);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    const wui_tk_css_sheet *sheet = app->desc->sheet;
    wui_tk_css_sheet next = {0};
    if (desktop || !sheet || app->desc->css) {
        app->changing_theme = true;
        wui_tk_status status = build_app_sheet(app->desc, &palette, &metrics, &next);
        if (status == WUI_TK_OK && desktop) {
            status = wui_tk_css_append_desktop_theme(&next, desktop);
        }
        app->changing_theme = false;
        if (status != WUI_TK_OK) {
            wui_tk_css_sheet_destroy(&next);
            return status;
        }
        sheet = &app->sheet;
    }
    wui_tk_css_sheet_destroy(&app->sheet);
    app->sheet = next;
    app->theme = theme;
    app->desktop_active = desktop != NULL;
    app->palette = palette;
    wui_tk_surface_set_sheet(app->window.ui, sheet);
    wui_tk_surface_set_theme(app->window.ui, &app->palette, &metrics);
    return WUI_TK_OK;
}

static void stop_theme_watch(wui_tk_app *app) {
#ifdef WUI_TK_APP_HAS_YASL
    if (app->theme_watch) {
        wui_tk_fs_watch_remove(app->theme_watch);
        app->theme_watch = NULL;
    }
#else
    (void)app;
#endif
}

static wui_tk_status refresh_desktop(wui_tk_app *app) {
    wui_tk_desktop_theme theme;
    wui_tk_status status = wui_tk_desktop_theme_load(&theme);
    if (status == WUI_TK_ERR_NOT_FOUND) return apply_colors(app, app->theme, NULL);
    if (status != WUI_TK_OK) return status;
    return apply_colors(app, app->theme, &theme);
}

#ifdef WUI_TK_APP_HAS_YASL
static void desktop_changed(void *context, const char *path, unsigned events) {
    (void)path;
    (void)events;
    (void)refresh_desktop(context);
}
#endif

wui_tk_status wui_tk_app_follow_desktop_theme(wui_tk_app *app) {
    app = app ? app : g_current_app;
    if (!app || app != g_current_app || app->changing_theme) return WUI_TK_ERR_INVALID_ARG;
#ifdef WUI_TK_APP_HAS_YASL
    if (!app->theme_watch && app->ops == &wui_tk_yasl_app_window_ops) {
        app->theme_watch = wui_tk_yasl_watch_desktop_theme(
            wui_tk_yasl_app_loop(&app->window), desktop_changed, app);
    }
#endif
    return refresh_desktop(app);
}

wui_tk_status wui_tk_app_set_theme(wui_tk_app *app, wui_tk_theme_preset theme) {
    app = app ? app : g_current_app;
    if (!app || app != g_current_app || app->changing_theme ||
        (unsigned)theme > WUI_TK_THEME_LIGHT) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_status status = apply_colors(app, theme, NULL);
    if (status == WUI_TK_OK) stop_theme_watch(app);
    return status;
}

wui_tk_status wui_tk_app_run(const wui_tk_app_desc *desc) {
    if (!desc || !desc->root ||
        desc->size.x < 0 || desc->size.y < 0 ||
        (unsigned)desc->surface > WUI_TK_APP_SURFACE_SDL3 ||
        (unsigned)desc->renderer > WUI_TK_APP_RENDERER_METAL ||
        !desc->root->impl.accessibility_id || desc->root->impl.destroyed ||
        desc->root->parent || wui_tk_widget_surface(desc->root)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (atomic_flag_test_and_set_explicit(&g_app_active, memory_order_acquire)) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    wui_tk_app app = {
        .desc = desc,
        .theme = desc->theme,
        .palette = wui_tk_palette_preset(desc->theme),
        .post_mutex = APP_MUTEX_INIT,
    };
    atomic_init(&app.redraw, true);
    atomic_init(&app.quit, false);
    atomic_init(&app.post_pending, false);
    wui_tk_surface retained = {0};
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_srgb_build_luts();
    const wui_tk_css_sheet *sheet = desc->sheet;
    wui_tk_status status = WUI_TK_OK;
    if (!sheet || desc->css) {
        status = build_app_sheet(desc, &app.palette, &metrics, &app.sheet);
        sheet = &app.sheet;
    }
    if (status == WUI_TK_OK && desc->fonts) {
        app.fonts = desc->fonts;
    } else if (status == WUI_TK_OK) {
        status = wui_tk_font_new_session(&app.fonts);
        app.owns_fonts = (status == WUI_TK_OK);
    }
    if (status == WUI_TK_OK) {
        status = open_window(&app, desc, &retained);
    }
    bool mounted = false;
    if (status == WUI_TK_OK) {
        g_current_app = &app;
        wui_tk_app_geometry geometry = app.ops->geometry(&app.window);
        app.info.size = geometry.size;
        app.info.pixel_size = geometry.pixels;
        app.info.dpr = (geometry.size.x > 0 && geometry.pixels.x > 0)
            ? (float)geometry.pixels.x / (float)geometry.size.x : 1.0f;
        wui_tk_surface_init(&retained, &app.window.ui_host, NULL);
        wui_tk_session_attach(&app.timing, &app.window.observer);
        if (app.timing.session) retained.impl.timing = &app.timing;
        wui_tk_surface_set_fonts(&retained, app.fonts);
        wui_tk_surface_set_theme(&retained, &app.palette, &metrics);
        wui_tk_surface_set_sheet(&retained, sheet);
        wui_tk_vec2i ui_size = (geometry.pixels.x > 0 && geometry.pixels.y > 0)
            ? geometry.pixels : geometry.size;
        wui_tk_font_begin_frame(app.fonts, app.info.dpr);
        sync_retained_scale(&app, &retained, app.info.dpr);
        wui_tk_surface_resize(&retained, ui_size);
        mounted = wui_tk_surface_set_root(&retained, desc->root);
        status = mounted ? WUI_TK_OK : WUI_TK_ERR_INVALID_ARG;
        if (status == WUI_TK_OK) {
            if (app.window.initial_focused && app.window.observer.on_focus) {
                app.window.observer.on_focus(app.window.observer.userdata, true);
            }
            if (app.window.observer.on_fullscreen) {
                app.window.observer.on_fullscreen(
                    app.window.observer.userdata, app.window.initial_fullscreen);
            }
            if (desc->start) {
                desc->start(&app, desc->userdata);
            }
            if (!atomic_load_explicit(&app.quit, memory_order_acquire)) {
                status = run_loop(&app, desc);
            }
            close_tasks(&app);
            if (desc->stop) {
                desc->stop(desc->userdata);
            }
        }
        stop_theme_watch(&app);
        g_current_app = NULL;
    }

    wui_tk_widget_destroy(mounted ? wui_tk_surface_root(&retained) : desc->root);
    (void)wui_tk_surface_finish(&retained);
    wui_tk_css_sheet_destroy(&app.sheet);
    close_window(&app);
#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_grid_thread_scratch_release();
#endif
    wui_tk_shadow_release_thread_cache();
    if (app.owns_fonts) {
        wui_tk_font_done_session(app.fonts);
    }
    destroy_mutex(&app.post_mutex);
    atomic_flag_clear_explicit(&g_app_active, memory_order_release);
    return status;
}
