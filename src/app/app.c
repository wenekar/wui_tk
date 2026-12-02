#include "wui_tk/app.h"

#include "base/clock.h"
#include "font/frame.h"
#include "host/app_window.h"
#include "render/internal/metal_target.h"
#include "wui_tk/font.h"

#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct wui_tk_app {
    wui_tk_app_window window;
    const wui_tk_app_window_ops *ops;
    wui_tk_gpu_target *target;
    wui_tk_vec2i target_size;
    wui_tk_app_info info;
    atomic_bool redraw;
    atomic_bool quit;
};

static atomic_flag g_app_active = ATOMIC_FLAG_INIT;
static _Thread_local wui_tk_app *g_current_app;

static uint64_t time_ms(void) {
    return wui_tk_time_now_ns() / UINT64_C(1000000);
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

static wui_tk_status resolve_options(
    wui_tk_app_surface *surface, wui_tk_app_renderer *renderer, bool *metal_immediate) {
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
    value = getenv("WUI_TK_METAL_PRESENT");
    if (value && *value) {
        if (!strcmp(value, "immediate")) {
            *metal_immediate = true;
        } else if (strcmp(value, "sync")) {
            fputs("wui_tk_app: WUI_TK_METAL_PRESENT accepts sync or immediate\n", stderr);
            return WUI_TK_ERR_INVALID_ARG;
        }
    }
    return WUI_TK_OK;
}

static void close_window(wui_tk_app *app) {
    wui_tk_gpu_target_destroy(app->target);
    app->target = NULL;
    if (app->window.state) {
        app->ops->close(&app->window);
    }
    wui_tk_renderer_destroy(app->window.renderer);
    app->window = (wui_tk_app_window){0};
}

static wui_tk_status try_window(
    wui_tk_app *app, const window_candidate *candidate, wui_tk_app_renderer backend,
    const wui_tk_app_desc *desc, wui_tk_surface *ui, bool metal_immediate) {
    app->ops = candidate->ops;
    bool cpu = backend == WUI_TK_APP_RENDERER_CPU;
#ifndef WUI_TK_ENABLE_CPU_RENDER
    if (cpu) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
#endif
    app->window.renderer = wui_tk_renderer_create(&(wui_tk_renderer_desc){ .disable_gpu = cpu });
    if (!app->window.renderer) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_gpu_context *gpu = wui_tk_renderer_gpu(app->window.renderer);
    if (!cpu) {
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
    wui_tk_status status = app->ops->open(
        &app->window, title, desc->app_id ? desc->app_id : title, size);
    if (status == WUI_TK_OK && gpu) {
        if (backend == WUI_TK_APP_RENDERER_METAL && metal_immediate) {
            app->window.drawable.allow_tearing = true;
        }
        wui_tk_app_geometry geometry = app->ops->geometry(&app->window);
        if (!geometry.suspended && geometry.pixels.x > 0 && geometry.pixels.y > 0) {
            app->window.drawable.width = (uint32_t)geometry.pixels.x;
            app->window.drawable.height = (uint32_t)geometry.pixels.y;
        }
        app->target = wui_tk_gpu_target_create(gpu, &app->window.drawable);
        if (!app->target) {
            status = WUI_TK_ERR_UNSUPPORTED;
        } else {
            app->target_size = wui_tk_vec2i_make((int32_t)app->window.drawable.width,
                                                (int32_t)app->window.drawable.height);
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
    bool metal_immediate = false;
    wui_tk_status status = resolve_options(&surface, &renderer, &metal_immediate);
    if (status != WUI_TK_OK) {
        return status;
    }
    wui_tk_app_renderer backends[] = {
#if defined(WUI_TK_ENABLE_VULKAN)
        WUI_TK_APP_RENDERER_VULKAN,
#elif defined(__APPLE__)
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
    for (size_t i = 0u; i < sizeof(window_candidates) / sizeof(*window_candidates); ++i) {
        const window_candidate *candidate = &window_candidates[i];
        if (surface != WUI_TK_APP_SURFACE_AUTO && surface != candidate->surface) {
            continue;
        }
        for (size_t j = 0u; j < count; ++j) {
            status = try_window(app, candidate, choices[j], desc, ui, metal_immediate);
            if (status == WUI_TK_OK || status == WUI_TK_ERR_OUT_OF_MEMORY) {
                return status;
            }
            if (status != WUI_TK_ERR_UNSUPPORTED) {
                result = status;
            }
        }
    }
    fputs("wui_tk_app: cannot open the requested window and renderer\n", stderr);
    return result;
}

void wui_tk_app_get_info(const wui_tk_app *app, wui_tk_app_info *ainfo) {
    if (ainfo) {
        *ainfo = app ? app->info : (wui_tk_app_info){0};
    }
}

void wui_tk_app_request_frame(wui_tk_app *app) {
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

static wui_tk_status build_immediate(
    wui_tk_app *app, const wui_tk_app_desc *desc, wui_tk_imm_ctx *imm,
    wui_tk_scene *scene, uint32_t now_ms, uint64_t *deadline, wui_tk_metal_frame_timing *timing) {
    wui_tk_imm_input input;
    app->ops->begin_input(&app->window, now_ms, &input);
#ifdef __APPLE__
    if (timing) {
        timing->input_sample_ns = wui_tk_time_now_ns();
        timing->pointer_queued_ns = app->window.pointer_queued_ns;
        timing->pointer_delivered_ns = app->window.pointer_delivered_ns;
        timing->pointer_moves = app->window.pointer_moves;
        timing->refresh_hint_ns = app->window.refresh_hint_ns;
        timing->left_down = input.mouse_down[WUI_TK_MOUSE_LEFT] != 0u;
    }
#else
    (void)timing;
#endif
    wui_tk_vec2f size = wui_tk_vec2f_make((float)app->info.size.x, (float)app->info.size.y);
    wui_tk_imm_set_display_size(imm, size, app->info.dpr);
    wui_tk_rect2f bounds = wui_tk_rect2f_make(0.0f, 0.0f, size.x, size.y);
    wui_tk_status status = wui_tk_imm_begin_frame(imm, scene, bounds, &input);
    if (status == WUI_TK_OK) {
        status = wui_tk_imm_begin_slice(imm, NULL, bounds);
        if (status == WUI_TK_OK) {
            desc->frame(app, imm, desc->userdata);
        }
        wui_tk_status end_status = wui_tk_imm_end_frame(imm);
        if (status == WUI_TK_OK) {
            status = end_status;
        }
    }
    app->ops->end_input(&app->window);
    app->ops->cursor(&app->window, wui_tk_imm_cursor(imm));

    int32_t delay = -1;
    (void)wui_tk_imm_take_redraw_wait_ms(&delay);
    if (wui_tk_imm_take_redraw_request()) {
        delay = 0;
    } else if (wui_tk_imm_needs_animation_frame(imm) && (delay < 0 || delay > 16)) {
        delay = 16;
    } else if (wui_tk_imm_has_pending_hover_delay(imm) && (delay < 0 || delay > 50)) {
        delay = 50;
    }
    *deadline = delay >= 0 ? time_ms() + (uint64_t)delay : 0u;
    return status;
}

static wui_tk_status present(
    wui_tk_app *app, const wui_tk_scene *scene, const wui_tk_app_geometry *geometry,
    wui_tk_color clear, uint32_t now_ms, wui_tk_metal_frame_timing *timing) {
    wui_tk_renderer *renderer = app->window.renderer;
    wui_tk_status status = wui_tk_renderer_sync_font_atlas(renderer);
    if (status != WUI_TK_OK) {
        return status;
    }
    if (!app->target) {
        app->window.retry_frame = false;
        return app->ops->present_cpu(&app->window, scene, geometry, app->info.dpr, clear, now_ms);
    }
    if (!wui_tk_vec2i_eq(app->target_size, geometry->pixels)) {
        status = wui_tk_gpu_target_resize(app->target, (uint32_t)geometry->pixels.x,
                                          (uint32_t)geometry->pixels.y);
        if (status != WUI_TK_OK) {
            return status;
        }
        app->target_size = geometry->pixels;
    }
#ifdef __APPLE__
    if (timing) {
        return wui_tk_metal_target_present_frame(app->target, scene, app->info.dpr, clear, now_ms, timing);
    }
#else
    (void)timing;
#endif
    return wui_tk_renderer_present_target(renderer, app->target, scene, app->info.dpr, clear, now_ms);
}

#ifdef __APPLE__
static void wake_for_drawable(void *userdata) {
    wui_tk_app *app = userdata;
    app->ops->wake(&app->window);
}

static void log_frame(
    wui_tk_app *app, wui_tk_metal_frame_timing *timing, const char *result, wui_tk_status status) {
    if (timing) {
        timing->end_ns = wui_tk_time_now_ns();
        wui_tk_metal_target_log_frame(app->target, *timing, result, status);
    }
}
#endif

static wui_tk_status run_loop(wui_tk_app *app, const wui_tk_app_desc *desc, wui_tk_imm_ctx *imm,
                              wui_tk_palette palette) {
    wui_tk_scene scene = {0};
    wui_tk_surface *ui = app->window.ui;
    uint64_t deadline = 0u;
    wui_tk_status status = WUI_TK_OK;
#ifdef __APPLE__
    bool prepare_metal = !ui && app->info.surface == WUI_TK_APP_SURFACE_YASL &&
                         app->info.renderer == WUI_TK_APP_RENDERER_METAL;
    uint64_t log_frame_number = 0u;
#endif
    const char *frame_log_path = getenv("WUI_TK_FRAME_LOG");
    if (frame_log_path && *frame_log_path) {
#ifdef __APPLE__
        if (prepare_metal) {
            app->window.frame_log_enabled = wui_tk_metal_target_open_frame_log(app->target, frame_log_path);
        } else
#endif
        {
            fputs("wui_tk_app: WUI_TK_FRAME_LOG requires the immediate-mode Cocoa/Metal runner\n", stderr);
        }
    }
    while (!app->window.closed && !atomic_load_explicit(&app->quit, memory_order_acquire)) {
        wui_tk_app_geometry geometry = app->ops->geometry(&app->window);
        bool drawable = !geometry.suspended && geometry.size.x > 0 && geometry.size.y > 0 &&
                        geometry.pixels.x > 0 && geometry.pixels.y > 0;
        uint64_t now = time_ms();
        bool due = deadline && deadline <= now;
        bool needs_frame = app->window.changed || due ||
            atomic_load_explicit(&app->redraw, memory_order_acquire);
        if (ui && wui_tk_surface_take_frame_request(ui)) {
            app->window.changed = true;
            needs_frame = true;
        }
        if (drawable && needs_frame) {
            wui_tk_status drawable_status = WUI_TK_OK;
            uint64_t acquire_ns = 0u;
            wui_tk_metal_frame_timing *timing = NULL;
#ifdef __APPLE__
            wui_tk_metal_frame_timing frame_timing;
            if (prepare_metal) {
                wui_tk_metal_drawable_result acquired;
                if (!wui_tk_metal_target_prepare(app->target, wake_for_drawable, app, &acquired)) {
                    /* Keep taking events while Metal waits. The worker normally
                     * wakes the loop. The timeout covers a failed wake post. */
                    status = app->ops->pump(&app->window, 50);
                    if (status != WUI_TK_OK) {
                        break;
                    }
                    continue;
                }
                drawable_status = acquired.status;
                acquire_ns = acquired.end_ns - acquired.start_ns;
                if (app->window.frame_log_enabled) {
                    frame_timing = (wui_tk_metal_frame_timing){
                        .frame = ++log_frame_number,
                        .acquire_start_ns = acquired.start_ns,
                        .acquire_end_ns = acquired.end_ns,
                    };
                    timing = &frame_timing;
                }
                if (drawable_status == WUI_TK_OK) {
                    /* Drain events already queued when the worker woke us. */
                    status = app->ops->pump(&app->window, 0);
                    if (status != WUI_TK_OK || app->window.closed ||
                        atomic_load_explicit(&app->quit, memory_order_acquire)) {
                        wui_tk_metal_target_cancel(app->target);
                        log_frame(app, timing, "cancelled", status);
                        break;
                    }
                    wui_tk_app_geometry current = app->ops->geometry(&app->window);
                    if (current.suspended || !wui_tk_vec2i_eq(current.pixels, geometry.pixels) ||
                        !wui_tk_vec2i_eq(current.size, geometry.size) ||
                        acquired.width != (uint32_t)current.pixels.x ||
                        acquired.height != (uint32_t)current.pixels.y) {
                        wui_tk_metal_target_cancel(app->target);
                        log_frame(app, timing, "geometry_changed", WUI_TK_OK);
                        app->window.changed = true;
                        continue;
                    }
                }
                now = time_ms();
            }
#endif
            (void)atomic_exchange_explicit(&app->redraw, false, memory_order_acq_rel);
            app->window.changed = false;
            app->info.size = geometry.size;
            app->info.pixel_size = geometry.pixels;
            app->info.dpr = (float)geometry.pixels.x / (float)geometry.size.x;
            ++app->info.frame_index;
            wui_tk_color clear = palette.background;
            if (ui) {
                wui_tk_font_shared_begin_frame(app->info.dpr);
                wui_tk_surface_resize(ui, geometry.size);
                (void)wui_tk_surface_tick(ui, now);
                status = wui_tk_surface_build_scene(ui, &scene);
                app->ops->cursor(&app->window, wui_tk_surface_cursor(ui));
                deadline = wui_tk_surface_next_deadline(ui);
                (void)wui_tk_surface_take_frame_request(ui);
            } else {
                status = build_immediate(app, desc, imm, &scene, (uint32_t)now, &deadline, timing);
                clear = wui_tk_imm_palette(imm).background;
            }
            if (status != WUI_TK_OK || atomic_load_explicit(&app->quit, memory_order_acquire)) {
#ifdef __APPLE__
                if (prepare_metal) {
                    wui_tk_metal_target_cancel(app->target);
                }
                log_frame(app, timing, status == WUI_TK_OK ? "cancelled" : "build_failed", status);
#endif
                break;
            }
            uint64_t begin = wui_tk_time_now_ns();
#ifdef __APPLE__
            if (timing) {
                timing->submit_start_ns = begin;
            }
#endif
            status = drawable_status == WUI_TK_OK
                ? present(app, &scene, &geometry, clear, (uint32_t)now, timing)
                : drawable_status;
#ifdef __APPLE__
            if (prepare_metal) {
                wui_tk_metal_target_cancel(app->target);
            }
#endif
            app->info.render_ms = (double)(wui_tk_time_now_ns() - begin + acquire_ns) / 1e6;
#ifdef __APPLE__
            const char *result = status == WUI_TK_OK ? "submitted" :
                (drawable_status == WUI_TK_OK ? "submit_failed" : "drawable_unavailable");
            log_frame(app, timing, result, status);
#endif
            if (status == WUI_TK_ERR_IO && (app->target || app->window.retry_frame)) {
                /* A drawable can be temporarily unavailable during a resize. */
                uint64_t retry = time_ms() + 16u;
                if (!deadline || retry < deadline) {
                    deadline = retry;
                }
            } else if (status != WUI_TK_OK) {
                break;
            }
            status = app->ops->pump(&app->window, 0);
        } else {
            if (!drawable && !ui) {
                app->ops->end_input(&app->window);
            }
            int wait = -1;
            if (drawable && deadline) {
                uint64_t remaining = deadline > now ? deadline - now : 0u;
                wait = remaining > INT_MAX ? INT_MAX : (int)remaining;
            }
            status = app->ops->pump(&app->window, wait);
        }
        if (status != WUI_TK_OK) {
            break;
        }
    }
    wui_tk_scene_destroy(&scene);
    return status;
}

wui_tk_status wui_tk_app_run(const wui_tk_app_desc *desc) {
    if (!desc || (!!desc->root == !!desc->frame) ||
        desc->size.x < 0 || desc->size.y < 0 ||
        (unsigned)desc->surface > WUI_TK_APP_SURFACE_SDL3 ||
        (unsigned)desc->renderer > WUI_TK_APP_RENDERER_METAL ||
        (desc->root && (!desc->root->impl.accessibility_id || desc->root->impl.destroyed ||
                        desc->root->parent || wui_tk_widget_surface(desc->root)))) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (atomic_flag_test_and_set_explicit(&g_app_active, memory_order_acquire)) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    wui_tk_app app = {0};
    atomic_init(&app.redraw, true);
    atomic_init(&app.quit, false);
    wui_tk_surface retained = {0};
    wui_tk_imm_ctx imm = {0};
    wui_tk_imm_ctx *previous_imm = wui_tk_imm_current();
    wui_tk_palette palette = wui_tk_palette_preset(desc->theme);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_srgb_build_luts();
    wui_tk_status status = open_window(&app, desc, desc->root ? &retained : NULL);
    bool mounted = false;
    if (status == WUI_TK_OK) {
        g_current_app = &app;
        if (desc->root) {
            wui_tk_surface_init(&retained, &app.window.ui_host, NULL);
            wui_tk_surface_set_theme(&retained, &palette, &metrics);
            wui_tk_surface_set_sheet(&retained, desc->sheet);
            wui_tk_font_shared_begin_frame(1.0f);
            wui_tk_app_geometry geometry = app.ops->geometry(&app.window);
            wui_tk_surface_resize(&retained, geometry.size);
            mounted = wui_tk_surface_set_root(&retained, desc->root);
            status = mounted ? WUI_TK_OK : WUI_TK_ERR_INVALID_ARG;
        } else {
            status = wui_tk_imm_init(&imm, &palette, &metrics);
            if (status == WUI_TK_OK) {
                wui_tk_imm_set_current(&imm);
                wui_tk_imm_set_clipboard(&imm, &app.window.clipboard);
            }
        }
        if (status == WUI_TK_OK) {
            status = run_loop(&app, desc, &imm, palette);
            if (desc->stop) {
                desc->stop(desc->userdata);
            }
        }
        g_current_app = NULL;
    }

    if (desc->root) {
        wui_tk_widget_destroy(mounted ? wui_tk_surface_root(&retained) : desc->root);
        (void)wui_tk_surface_finish(&retained);
    } else {
        wui_tk_imm_destroy(&imm);
        wui_tk_imm_set_current(previous_imm);
    }
    close_window(&app);
    wui_tk_shadow_release_thread_cache();
    wui_tk_font_done();
    atomic_flag_clear_explicit(&g_app_active, memory_order_release);
    return status;
}
