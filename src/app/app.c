#include "wui_tk/app.h"

#include "wui_tk/cell_font.h"
#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/host_spi.h"
#include "wui_tk/types.h"

#if defined(__APPLE__) && defined(WUI_TK_ENABLE_CELL_GRID)
#define WUI_TK_APP_ASYNC_METAL
#endif

#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct wui_tk_app {
    wui_tk_app_window window;
    const wui_tk_app_window_ops *ops;
    wui_tk_font_session *fonts;
    bool owns_fonts;
#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_framebuffer_history grid_history;
    bool use_grid_gpu;
#endif
#ifdef WUI_TK_APP_ASYNC_METAL
    wui_tk_gpu_target *metal_target;
    wui_tk_damage_tracker metal_damage;
#endif
    uint32_t scale_120;
    uint64_t font_epoch;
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
    /* Wait for submitted GPU frames before destroying swapchains or window
     * surfaces so in-flight Metal or Vulkan commands cannot reference a
     * torn-down drawable or CAMetalLayer. */
    wui_tk_gpu_context *gpu = app->window.renderer ? wui_tk_renderer_gpu(app->window.renderer) : NULL;
    if (gpu) {
        uint64_t submitted = wui_tk_gpu_submitted_serial(gpu);
        if (submitted > 0u) {
            (void)wui_tk_gpu_wait_serial(gpu, submitted, UINT64_MAX);
        }
    }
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
#ifndef WUI_TK_ENABLE_CELL_GRID
    if (!cpu) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
#endif
    app->window.renderer = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .disable_gpu = cpu,
        .fonts = app->fonts,
    });
    if (!app->window.renderer) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    app->window.fonts = app->fonts;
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
    app->window.observer = desc->observer ? *desc->observer : (wui_tk_host_observer){0};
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
        wui_tk_gpu_target *target = wui_tk_gpu_target_create(gpu, &app->window.drawable);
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
    bool matched_surface = false;
    for (size_t i = 0u; i < sizeof(window_candidates) / sizeof(*window_candidates); ++i) {
        const window_candidate *candidate = &window_candidates[i];
        if (surface != WUI_TK_APP_SURFACE_AUTO && surface != candidate->surface) {
            continue;
        }
        matched_surface = true;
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

static void sync_retained_scale(wui_tk_app *app, wui_tk_surface *ui, float dpr) {
    float safe_dpr = dpr > 0.0f ? dpr : 1.0f;
    long scaled = lroundf(safe_dpr * 120.0f);
    uint32_t scale_120 = scaled > 0L ? (uint32_t)scaled : 120u;
    uint64_t epoch = 0u;
    (void)wui_tk_font_get_epoch(app->fonts, &epoch);
    if (app->scale_120 == scale_120 && app->font_epoch == epoch) {
        return;
    }
    int32_t cell_w = (int32_t)lroundf((float)WUI_TK_DEFAULT_CELL_W * safe_dpr);
    int32_t cell_h = (int32_t)lroundf((float)WUI_TK_DEFAULT_CELL_H * safe_dpr);
    wui_tk_grid_cell_metrics metrics = {0};
    if (wui_tk_grid_get_cell_metrics(
            app->fonts, (wui_tk_grid_font){ .scale_120 = scale_120 }, &metrics) == WUI_TK_OK &&
        metrics.cell_w > 0 && metrics.cell_h > 0) {
        cell_w = metrics.cell_w;
        cell_h = metrics.cell_h;
    }
    if (cell_w <= 0) cell_w = 1;
    if (cell_h <= 0) cell_h = 1;
    bool font_changed = app->font_epoch != epoch;
    wui_tk_surface_set_scale(ui, (wui_tk_css_scale_ctx){
        .dpi_scale = safe_dpr,
        .cell_w = (float)cell_w,
        .cell_h = (float)cell_h,
    });
    if (font_changed && wui_tk_surface_root(ui)) {
        wui_tk_widget_invalidate_flags(
            wui_tk_surface_root(ui),
            WUI_TK_WIDGET_INVALIDATE_MEASURE | WUI_TK_WIDGET_INVALIDATE_PAINT);
    }
    app->scale_120 = scale_120;
    app->font_epoch = epoch;
}

static wui_tk_status present(
    wui_tk_app *app, const wui_tk_scene *scene, const wui_tk_app_geometry *geometry,
    wui_tk_color clear, uint32_t now_ms) {
    wui_tk_renderer *renderer = app->window.renderer;
#ifdef WUI_TK_ENABLE_CELL_GRID
    if (app->use_grid_gpu) {
        wui_tk_grid_frame frame = {
            .ui = scene,
            .ui_font = { .scale_120 = app->scale_120 },
            .base = wui_tk_color_to_argb32(clear) | 0xFF000000u,
            .repaint = true,
        };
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
            return WUI_TK_OK;
        }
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
#endif

static wui_tk_status run_loop(wui_tk_app *app, const wui_tk_app_desc *desc, wui_tk_palette palette) {
    wui_tk_scene scene = {0};
    wui_tk_surface *ui = app->window.ui;
#ifdef WUI_TK_APP_ASYNC_METAL
    bool metal_pending = false;
#endif
    uint64_t deadline = 0u;
    wui_tk_status status = WUI_TK_OK;
    while (!app->window.closed && !atomic_load_explicit(&app->quit, memory_order_acquire)) {
        if (app->window.close_requested) {
            app->window.close_requested = false;
            if (!desc->close || desc->close(desc->userdata)) {
                app->window.closed = true;
                break;
            }
            app->window.changed = true;
        }
        wui_tk_app_geometry geometry = app->ops->geometry(&app->window);
        bool drawable = !geometry.suspended && geometry.size.x > 0 && geometry.size.y > 0 &&
                        geometry.pixels.x > 0 && geometry.pixels.y > 0;
        uint64_t now = time_ms();
        bool due = deadline && deadline <= now;
        bool needs_frame = app->window.changed || due ||
            atomic_load_explicit(&app->redraw, memory_order_acquire);
        if (wui_tk_surface_take_frame_request(ui)) {
            app->window.changed = true;
            needs_frame = true;
        }
#ifdef WUI_TK_APP_ASYNC_METAL
        if (app->metal_target && (metal_pending || (drawable && needs_frame))) {
            uint32_t width, height;
            wui_tk_gpu_target_extent(app->metal_target, &width, &height);
            bool resized = drawable && (width != (uint32_t)geometry.pixels.x ||
                                        height != (uint32_t)geometry.pixels.y);
            if (!metal_pending && resized) {
                (void)wui_tk_gpu_target_resize(app->metal_target, (uint32_t)geometry.pixels.x,
                                               (uint32_t)geometry.pixels.y);
            }
            wui_tk_metal_drawable_result acquired;
            metal_pending = !wui_tk_metal_target_prepare(app->metal_target, wake_for_metal_drawable,
                                                          app, &acquired);
            if (metal_pending) {
                /* Coalesce redraws and dispatch input until the drawable arrives.
                 * The timeout covers a failed worker wake post. */
                status = app->ops->pump(&app->window, 50);
                if (status != WUI_TK_OK) {
                    break;
                }
                continue;
            }
            if (acquired.status == WUI_TK_ERR_OUT_OF_MEMORY) {
                status = acquired.status;
                break;
            }
            if (!drawable || !needs_frame || acquired.status != WUI_TK_OK ||
                acquired.width != (uint32_t)geometry.pixels.x ||
                acquired.height != (uint32_t)geometry.pixels.y) {
                /* Drop a stale reservation after resize or suspension. Retry a
                 * transient acquisition failure without spinning. */
                wui_tk_metal_target_cancel(app->metal_target);
                if (drawable && !resized) {
                    status = app->ops->pump(&app->window, 16);
                    if (status != WUI_TK_OK) {
                        break;
                    }
                }
                continue;
            }
        }
#endif
        if (drawable && needs_frame) {
            (void)atomic_exchange_explicit(&app->redraw, false, memory_order_acq_rel);
            app->window.changed = false;
            app->info.size = geometry.size;
            app->info.pixel_size = geometry.pixels;
            app->info.dpr = (float)geometry.pixels.x / (float)geometry.size.x;
            ++app->info.frame_index;
            wui_tk_color clear = palette.background;
            wui_tk_font_begin_frame(app->fonts, app->info.dpr);
            sync_retained_scale(app, ui, app->info.dpr);
            wui_tk_surface_resize(ui, geometry.pixels);
            (void)wui_tk_surface_tick(ui, now);
            status = wui_tk_surface_build_scene(ui, &scene);
            app->ops->cursor(&app->window, wui_tk_surface_cursor(ui));
            deadline = wui_tk_surface_next_deadline(ui);
            (void)wui_tk_surface_take_frame_request(ui);
            if (status != WUI_TK_OK || atomic_load_explicit(&app->quit, memory_order_acquire)) {
                break;
            }
            uint64_t begin = wui_tk_time_now_ns();
            status = present(app, &scene, &geometry, clear, (uint32_t)now);
            app->info.render_ms = (double)(wui_tk_time_now_ns() - begin) / 1e6;
            if (status == WUI_TK_ERR_IO && app->window.retry_frame) {
                /* A drawable can be temporarily unavailable during a resize. */
                uint64_t retry = time_ms() + 16u;
                if (!deadline || retry < deadline) {
                    deadline = retry;
                }
            } else if (status != WUI_TK_OK) {
                break;
            }
            if (wui_tk_font_needs_frame(app->fonts)) {
                /* The frame dropped glyphs because the glyph atlas was full, and the next
                 * frame start empties the atlas, so a frame without other changes draws
                 * them. The loop reads redraw after this pump, so no wake-up is needed. */
                atomic_store_explicit(&app->redraw, true, memory_order_release);
            }
            status = app->ops->pump(&app->window, 0);
        } else {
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

    wui_tk_app app = {0};
    atomic_init(&app.redraw, true);
    atomic_init(&app.quit, false);
    wui_tk_surface retained = {0};
    wui_tk_palette palette = wui_tk_palette_preset(desc->theme);
    wui_tk_metrics metrics = wui_tk_metrics_default(1.0f);
    wui_tk_srgb_build_luts();
    wui_tk_status status = WUI_TK_OK;
    if (desc->fonts) {
        app.fonts = desc->fonts;
    } else {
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
        wui_tk_surface_set_theme(&retained, &palette, &metrics);
        wui_tk_surface_set_sheet(&retained, desc->sheet);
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
                status = run_loop(&app, desc, palette);
            }
            if (desc->stop) {
                desc->stop(desc->userdata);
            }
        }
        g_current_app = NULL;
    }

    wui_tk_widget_destroy(mounted ? wui_tk_surface_root(&retained) : desc->root);
    (void)wui_tk_surface_finish(&retained);
    close_window(&app);
#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_grid_thread_scratch_release();
#endif
    wui_tk_shadow_release_thread_cache();
    if (app.owns_fonts) {
        wui_tk_font_done_session(app.fonts);
    }
    atomic_flag_clear_explicit(&g_app_active, memory_order_release);
    return status;
}
