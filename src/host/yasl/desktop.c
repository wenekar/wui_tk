#include "wui_tk/host_yasl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <yasl/yasl.h>

#include "wui_tk/color.h"
#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"
#include "wui_tk/widgets.h"

struct desktop_ctx {
    wui_tk_renderer *renderer;
    wui_tk_gpu_native_handles handles;
};

static void *acquire_device(void *userdata)
{
    struct desktop_ctx *ctx = userdata;
    if (!wui_tk_renderer_native_gpu_device(ctx->renderer, &ctx->handles)) {
        return NULL;
    }
    return &ctx->handles;
}

static void compose(
    wui_tk_yasl_window *w,
    wui_tk_yasl_frame *frame,
    void *userdata)
{
    struct desktop_ctx *ctx = userdata;
    uint64_t now_ms = wui_tk_yasl_window_frame_time_ms(w);
    bool is_main = (frame->surface == wui_tk_yasl_window_surface(w));
    if (is_main) {
        wui_tk_yasl_ui_prepare_frame(w, now_ms);
    }

    wui_tk_yasl_ui_frame ui = {0};
    bool built = wui_tk_yasl_ui_build_frame(w, frame->surface, now_ms, &ui);
    wui_tk_grid_frame render = {
        .base = ui.background,
        .ui = ui.scene,
        .ui_font = ui.font,
        .ui_damage = is_main ? &ui.damage : NULL,
        .repaint = !built || ui.repaint,
        .cpu_only = ui.gpu_off || ui.suspended,
    };
    wui_tk_grid_result result = wui_tk_renderer_draw_grid(
        ctx->renderer, &frame->target, &render);
    (void)wui_tk_yasl_window_present(w, frame, &result.damage, result.presented);
    wui_tk_yasl_ui_frame_done(w, frame, now_ms);
}

static void quit(void *userdata)
{
    yasl_loop_quit(userdata);
}

static void last_window_closed(void *userdata, wui_tk_yasl_window *last)
{
    (void)last;
    quit(userdata);
}

int wui_tk_desktop_run(const wui_tk_desktop_spec *spec)
{
    if (!spec || !spec->root || spec->size.x < 0 || spec->size.y < 0 ||
        yasl_get_backend() != YASL_BACKEND_AUTO) {
        return EXIT_FAILURE;
    }
    wui_tk_srgb_build_luts();
    wui_tk_cell_font_init();

    int result = EXIT_FAILURE;
    struct desktop_ctx ctx = { .renderer = wui_tk_renderer_create(NULL) };
    struct yasl_loop *loop = ctx.renderer ? yasl_loop_create() : NULL;
    if (!ctx.renderer) {
        fputs("wui_tk_desktop: cannot create the renderer\n", stderr);
    } else if (!loop) {
        fputs("wui_tk_desktop: cannot create the event loop\n", stderr);
    } else {
        wui_tk_yasl_config config = { .size = spec->size };
        wui_tk_yasl_host host;
        wui_tk_yasl_host_init(&host, loop, &config, &(wui_tk_yasl_host_hooks){
            .empty = last_window_closed,
            .quit = quit,
            .ud = loop,
        });
        wui_tk_yasl_window *w = wui_tk_yasl_window_open(&host, &(wui_tk_yasl_open_spec){
            .title = spec->title,
            .compose = compose,
            .compose_ud = &ctx,
            .acquire_device = acquire_device,
            .device_ud = &ctx,
        });
        if (!w) {
            fputs("wui_tk_desktop: cannot open the window\n", stderr);
        } else if (!wui_tk_yasl_ui_mount(w, &(wui_tk_yasl_ui_spec){ .root = spec->root })) {
            fputs("wui_tk_desktop: cannot mount the widget tree\n", stderr);
        } else {
            wui_tk_yasl_ui_set_style(w, NULL, NULL, 0xff000000u);
            int status = yasl_loop_run(loop);
            if (status < 0) {
                fprintf(stderr, "wui_tk_desktop: event loop: %s\n", strerror(-status));
            } else {
                result = EXIT_SUCCESS;
            }
        }
        wui_tk_yasl_host_destroy(&host);
        yasl_loop_destroy(loop);
    }
    wui_tk_renderer_destroy(ctx.renderer);
    wui_tk_shadow_release_thread_cache();
    wui_tk_grid_thread_scratch_release();
    wui_tk_cell_font_shutdown();
    return result;
}

int wui_tk_desktop_show_image(const char *title, const wui_tk_image_ref *image)
{
    if (!image || !image->pixels || image->size.x <= 0 || image->size.y <= 0) {
        return EXIT_FAILURE;
    }

    wui_tk_icon icon;
    wui_tk_icon_init(&icon);
    wui_tk_icon_set_image(&icon, image);
    wui_tk_widget *root = wui_tk_icon_widget(&icon);
    int result = wui_tk_desktop_run(&(wui_tk_desktop_spec){
        .root = root,
        .title = title,
        .size = image->size,
    });
    wui_tk_widget_destroy(root);
    return result;
}
