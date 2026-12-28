/* Live Vulkan Wayland lost-display recovery test. Opens a YASL Wayland window through
 * wui_tk_yasl_host with the Vulkan cell-grid renderer, draws a frame, injects a Wayland
 * protocol error to drop the connection while the compositor stays up, and requires the
 * process to survive, reconnect, and present frames on the restored display. Returns 77
 * when no Wayland display or presentable Vulkan surface is available. */

#ifndef _POSIX_C_SOURCE
#  define _POSIX_C_SOURCE 200809L
#endif
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"
#include "wui_tk/host_yasl.h"
#include "wui_tk/platform.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#include <wayland-client.h>
#include <yasl/yasl.h>

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define SKIP 77

enum {
    WIN_W = 320,
    WIN_H = 200,
    PHASE_TIMEOUT_MS = 5000,
    POST_RECONNECT_FRAMES = 2,
};

struct loss_test_state {
    wui_tk_renderer *renderer;
    wui_tk_scene scene;
    struct yasl_surface *surface;
    bool track_offline;
    bool saw_offline;
    bool restored;
    unsigned pre_loss_presented;
    unsigned post_restore_presented;
    bool close_requested;
};

static void check_offline_state(struct loss_test_state *st) {
    if (!st->track_offline || st->saw_offline || !st->surface) {
        return;
    }
    struct yasl_native nat = {0};
    if (yasl_surface_get_native(st->surface, &nat) == -ENOTCONN) {
        st->saw_offline = true;
    }
}

static void on_service(void *ud, uint64_t now_ms, bool modal) {
    (void)now_ms;
    (void)modal;
    check_offline_state((struct loss_test_state *)ud);
}

static bool on_close(void *ud, wui_tk_yasl_window *w) {
    (void)w;
    struct loss_test_state *st = (struct loss_test_state *)ud;
    st->close_requested = true;
    return false;
}

static void on_compose(wui_tk_yasl_window *w, wui_tk_yasl_frame *frame, void *ud) {
    struct loss_test_state *st = (struct loss_test_state *)ud;
    if (!st->surface) {
        st->surface = frame->surface;
    }
    wui_tk_grid_frame gf = {
        .ui = &st->scene,
        .base = 0xFF182430u,
        .repaint = true,
    };
    wui_tk_grid_result res = wui_tk_renderer_draw_grid(st->renderer, &frame->target, &gf);
    (void)wui_tk_yasl_window_present(w, frame, &res.damage, res.presented);
    if (res.presented) {
        if (st->restored) {
            st->post_restore_presented++;
        } else {
            st->pre_loss_presented++;
        }
    }
}

int main(void) {
    if (!getenv("WAYLAND_DISPLAY")) {
        fprintf(stderr, "vk_display_loss_live: skipped, no WAYLAND_DISPLAY\n");
        return SKIP;
    }

    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);

    wui_tk_renderer *renderer = wui_tk_renderer_create(&(wui_tk_renderer_desc){
        .gpu = {
            .allow_software_vulkan = true,
        },
        .fonts = fonts,
    });
    assert(renderer != NULL);

    wui_tk_gpu_native_handles handles = {0};
    if (!wui_tk_renderer_native_gpu_device(renderer, &handles) ||
        handles.backend != WUI_TK_GPU_BACKEND_VULKAN || !handles.vk_instance) {
        fprintf(stderr, "vk_display_loss_live: skipped, Vulkan backend unavailable\n");
        wui_tk_renderer_destroy(renderer);
        wui_tk_font_done_session(fonts);
        return SKIP;
    }

    struct yasl_loop *loop = yasl_loop_create();
    assert(loop != NULL);

    struct loss_test_state st = {
        .renderer = renderer,
    };
    assert(wui_tk_scene_reset(&st.scene, wui_tk_rect2f_make(0.0f, 0.0f, WIN_W, WIN_H)) == WUI_TK_OK);
    assert(wui_tk_scene_add_rounded_rect_px(
               &st.scene, wui_tk_rect2i_make(16, 16, 120, 80), 8,
               wui_tk_rgb(60, 140, 220)) == WUI_TK_OK);

    const wui_tk_yasl_config cfg = { .size = { WIN_W, WIN_H } };
    const wui_tk_yasl_host_hooks hooks = {
        .close = on_close,
        .service = on_service,
        .ud = &st,
    };
    wui_tk_yasl_host host;
    wui_tk_yasl_host_init(&host, loop, &cfg, &hooks);
    wui_tk_yasl_host_set_fonts(&host, fonts);

    wui_tk_yasl_window *win = wui_tk_yasl_window_open(&host, &(wui_tk_yasl_open_spec){
        .title = "vk display loss test",
        .graphics_device = &handles,
        .compose = on_compose,
        .compose_ud = &st,
        .size = { WIN_W, WIN_H },
        .windowed = true,
    });
    if (!win) {
        fprintf(stderr, "vk_display_loss_live: skipped, could not open YASL window\n");
        wui_tk_yasl_host_destroy(&host);
        wui_tk_scene_destroy(&st.scene);
        wui_tk_renderer_destroy(renderer);
        wui_tk_font_done_session(fonts);
        yasl_loop_destroy(loop);
        return SKIP;
    }
    if (yasl_get_backend() != YASL_BACKEND_WAYLAND || !wui_tk_yasl_window_has_gpu(win)) {
        fprintf(stderr, "vk_display_loss_live: skipped, Wayland Vulkan surface unavailable\n");
        wui_tk_yasl_host_destroy(&host);
        wui_tk_scene_destroy(&st.scene);
        wui_tk_renderer_destroy(renderer);
        wui_tk_font_done_session(fonts);
        yasl_loop_destroy(loop);
        return SKIP;
    }

    /* Phase 1: present at least one Vulkan grid frame before injecting display loss. */
    uint64_t deadline = wui_tk_time_now_ns() + WUI_TK_MS_TO_NS(PHASE_TIMEOUT_MS);
    while (st.pre_loss_presented == 0u && wui_tk_time_now_ns() < deadline) {
        wui_tk_yasl_window_redraw(win);
        assert(yasl_loop_step(loop, 20) >= 0);
    }
    assert(st.pre_loss_presented >= 1u);
    assert(st.surface != NULL);

    struct yasl_native before_nat = {0};
    assert(yasl_surface_get_native(st.surface, &before_nat) == 0);
    assert(before_nat.wl_display != NULL && before_nat.wl_surface != NULL);

    /* Phase 2: trigger a fatal Wayland protocol error on wl_surface directly so this test
     * exercises display loss independently of YASL's title length cap. */
    st.track_offline = true;
    wl_surface_set_buffer_scale(before_nat.wl_surface, -1);
    (void)wl_display_flush(before_nat.wl_display);

    deadline = wui_tk_time_now_ns() + WUI_TK_MS_TO_NS(PHASE_TIMEOUT_MS);
    while (!st.saw_offline && wui_tk_time_now_ns() < deadline) {
        assert(yasl_loop_step(loop, 10) >= 0);
        check_offline_state(&st);
    }
    assert(st.saw_offline);

    /* Request a draw while offline to verify the host does not touch dead Vulkan handles
     * before YASL reconnects. */
    wui_tk_yasl_window_redraw(win);
    assert(yasl_loop_step(loop, 10) >= 0);

    /* Phase 3: wait for YASL to reconnect to the running compositor and rebuild the surface. */
    deadline = wui_tk_time_now_ns() + WUI_TK_MS_TO_NS(PHASE_TIMEOUT_MS);
    struct yasl_native after_nat = {0};
    while (!st.restored && wui_tk_time_now_ns() < deadline) {
        assert(yasl_loop_step(loop, 20) >= 0);
        if (yasl_surface_get_native(st.surface, &after_nat) == 0 &&
            after_nat.wl_display != NULL && after_nat.wl_surface != NULL) {
            st.restored = true;
        }
    }
    assert(st.restored);
    assert(!st.close_requested);

    /* Phase 4: present new Vulkan grid frames after reconnection. */
    deadline = wui_tk_time_now_ns() + WUI_TK_MS_TO_NS(PHASE_TIMEOUT_MS);
    while (st.post_restore_presented < POST_RECONNECT_FRAMES &&
           wui_tk_time_now_ns() < deadline) {
        wui_tk_yasl_window_redraw(win);
        assert(yasl_loop_step(loop, 20) >= 0);
    }
    assert(wui_tk_yasl_window_has_gpu(win));
    assert(st.post_restore_presented >= POST_RECONNECT_FRAMES);

    wui_tk_gpu_context *gpu = wui_tk_renderer_gpu(renderer);
    if (gpu) {
        assert(wui_tk_gpu_wait_serial(gpu, wui_tk_gpu_submitted_serial(gpu), UINT64_MAX));
    }

    wui_tk_yasl_host_destroy(&host);
    wui_tk_scene_destroy(&st.scene);
    wui_tk_renderer_destroy(renderer);
    wui_tk_font_done_session(fonts);
    yasl_loop_destroy(loop);
    puts("PASS: vk_display_loss_live");
    return 0;
}
