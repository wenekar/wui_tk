/* Wayland toplevel state, geometry, request, and configure-ack tests via the public API. */
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

struct drained_events {
    int window_count;
    int refresh_count;
    int close_count;
    struct yasl_surface_info last_window;
    yasl_surface *last_window_surface;
    yasl_surface *last_close_surface;
};

static struct drained_events sync_and_drain(yasl_surface *surface)
{
    assert(mc_display_roundtrip(surface) == 0);
    struct drained_events out = {0};
    yasl_event ev;
    while (yasl_wait_event(&ev, 0) > 0) {
        if (ev.type == YASL_EVENT_WINDOW) {
            out.window_count++;
            out.last_window = ev.window;
            out.last_window_surface = ev.surface;
        } else if (ev.type == YASL_EVENT_REFRESH) {
            out.refresh_count++;
        } else if (ev.type == YASL_EVENT_CLOSE) {
            out.close_count++;
            out.last_close_surface = ev.surface;
        }
    }
    return out;
}

static void drain_all_local(struct drained_events *out)
{
    *out = (struct drained_events){0};
    yasl_event ev;
    while (yasl_wait_event(&ev, 0) > 0) {
        if (ev.type == YASL_EVENT_WINDOW) {
            out->window_count++;
            out->last_window = ev.window;
            out->last_window_surface = ev.surface;
        } else if (ev.type == YASL_EVENT_REFRESH) {
            out->refresh_count++;
        } else if (ev.type == YASL_EVENT_CLOSE) {
            out->close_count++;
            out->last_close_surface = ev.surface;
        }
    }
}

static void test_toplevel_states_decor_and_close(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    struct yasl_surface_options opts = {
        .title = "state-test",
        .width = 640,
        .height = 480,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *s = yasl_surface_create(&opts);
    assert(s != NULL);

    struct mc_surface_info si = {0};
    assert(mc_wait_toplevel(mc, 0, 0, &si));
    assert(si.surface_id == mc_surface_id(s));
    assert(si.toplevel_id != 0 && si.decor_id != 0);

    struct drained_events evs = sync_and_drain(s);
    assert(evs.window_count == 1);
    assert(evs.last_window_surface == s);
    assert(evs.last_window.width == 640 && evs.last_window.height == 480);
    assert(evs.last_window.state == YASL_STATE_CSD);
    assert(yasl_surface_get_info(s).state == YASL_STATE_CSD);

    /* Duplicate and unknown xdg_toplevel states must map cleanly without double delivery. */
    uint32_t fullscreen[] = {
        MC_XDG_TOPLEVEL_STATE_FULLSCREEN,
        MC_XDG_TOPLEVEL_STATE_ACTIVATED,
        MC_XDG_TOPLEVEL_STATE_FULLSCREEN,
        31,
        UINT32_MAX,
    };
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 640, 480,
                                      fullscreen, sizeof(fullscreen) / sizeof(*fullscreen),
                                      mc_next_serial(mc)));
    evs = sync_and_drain(s);
    assert(evs.window_count == 1);
    assert(evs.last_window.state ==
           (YASL_STATE_CSD | YASL_STATE_FULLSCREEN | YASL_STATE_ACTIVATED));
    assert(yasl_surface_get_info(s).state == evs.last_window.state);

    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 640, 480,
                                      fullscreen, sizeof(fullscreen) / sizeof(*fullscreen),
                                      mc_next_serial(mc)));
    evs = sync_and_drain(s);
    assert(evs.window_count == 0);

    /* Decoration changes preserve other state bits and suppress redundant notifications. */
    assert(mc_send_decor_configure(mc, si.decor_id, MC_DECOR_MODE_SERVER_SIDE));
    evs = sync_and_drain(s);
    assert(evs.window_count == 1);
    assert(evs.last_window.state == (YASL_STATE_FULLSCREEN | YASL_STATE_ACTIVATED));
    assert(yasl_surface_get_info(s).state == evs.last_window.state);

    assert(mc_send_decor_configure(mc, si.decor_id, MC_DECOR_MODE_SERVER_SIDE));
    evs = sync_and_drain(s);
    assert(evs.window_count == 0);

    uint32_t maximized[] = {
        MC_XDG_TOPLEVEL_STATE_MAXIMIZED,
        MC_XDG_TOPLEVEL_STATE_SUSPENDED,
    };
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 640, 480,
                                      maximized, sizeof(maximized) / sizeof(*maximized),
                                      mc_next_serial(mc)));
    evs = sync_and_drain(s);
    assert(evs.window_count == 1);
    assert(evs.last_window.state == (YASL_STATE_MAXIMIZED | YASL_STATE_SUSPENDED));

    assert(mc_send_decor_configure(mc, si.decor_id, MC_DECOR_MODE_CLIENT_SIDE));
    evs = sync_and_drain(s);
    assert(evs.window_count == 1);
    assert(evs.last_window.state ==
           (YASL_STATE_CSD | YASL_STATE_MAXIMIZED | YASL_STATE_SUSPENDED));

    /* All four tiled edge states map to YASL_STATE_TILED, so switching edges does not re-notify. */
    uint32_t edges[] = {
        MC_XDG_TOPLEVEL_STATE_TILED_LEFT,
        MC_XDG_TOPLEVEL_STATE_TILED_RIGHT,
        MC_XDG_TOPLEVEL_STATE_TILED_TOP,
        MC_XDG_TOPLEVEL_STATE_TILED_BOTTOM,
    };
    for (size_t i = 0; i < sizeof(edges) / sizeof(*edges); i++) {
        assert(mc_send_toplevel_configure(mc, si.toplevel_id, 640, 480,
                                          &edges[i], 1, mc_next_serial(mc)));
        evs = sync_and_drain(s);
        assert(evs.window_count == (i == 0 ? 1 : 0));
        assert(yasl_surface_get_info(s).state == (YASL_STATE_CSD | YASL_STATE_TILED));
    }

    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 640, 480,
                                      NULL, 0, mc_next_serial(mc)));
    evs = sync_and_drain(s);
    assert(evs.window_count == 1);
    assert(evs.last_window.state == YASL_STATE_CSD);

    /* Authoritative state from yasl_surface_get_info advances before the queued event is drained. */
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 640, 480,
                                      fullscreen, sizeof(fullscreen) / sizeof(*fullscreen),
                                      mc_next_serial(mc)));
    assert(mc_display_roundtrip(s) == 0);
    assert(yasl_surface_get_info(s).state ==
           (YASL_STATE_CSD | YASL_STATE_FULLSCREEN | YASL_STATE_ACTIVATED));
    drain_all_local(&evs);
    assert(evs.window_count == 1);
    assert(evs.last_window.state ==
           (YASL_STATE_CSD | YASL_STATE_FULLSCREEN | YASL_STATE_ACTIVATED));

    /* Combined geometry and state change reports the new size and state. */
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 800, 600,
                                      maximized, 1, mc_next_serial(mc)));
    evs = sync_and_drain(s);
    assert(evs.window_count >= 1);
    assert(evs.last_window.width == 800 && evs.last_window.height == 600);
    assert(evs.last_window.pixel_width == 800 && evs.last_window.pixel_height == 600);
    assert(evs.last_window.state == (YASL_STATE_CSD | YASL_STATE_MAXIMIZED));

    /* Compositor close request delivers YASL_EVENT_CLOSE on the target surface. */
    assert(mc_send_toplevel_close(mc, si.toplevel_id));
    evs = sync_and_drain(s);
    assert(evs.close_count == 1);
    assert(evs.last_close_surface == s);

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_floating_size_and_requests(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    struct yasl_surface_options opts = {
        .title = "floating-test",
        .width = 400,
        .height = 300,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *s = yasl_surface_create(&opts);
    assert(s != NULL);

    struct mc_surface_info si = {0};
    assert(mc_wait_toplevel(mc, 0, 0, &si));
    (void)sync_and_drain(s);

    struct yasl_surface_info info = yasl_surface_get_info(s);
    assert(info.width == 400 && info.height == 300);

    /* Maximize request sends set_maximized; compositor configures a larger maximized size. */
    uint64_t seq = mc_req_seq(mc);
    assert(yasl_surface_request(s, YASL_REQUEST_MAXIMIZE) == 0);
    mc_display_flush(s);
    assert(mc_wait_obj_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_SET_MAXIMIZED, seq, 0, NULL));

    uint32_t max_state = MC_XDG_TOPLEVEL_STATE_MAXIMIZED;
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 1920, 1080,
                                      &max_state, 1, mc_next_serial(mc)));
    struct drained_events evs = sync_and_drain(s);
    assert(evs.window_count >= 1);
    info = yasl_surface_get_info(s);
    assert(info.width == 1920 && info.height == 1080);
    assert((info.state & YASL_STATE_MAXIMIZED) != 0);

    /* Fullscreen request sends set_fullscreen; compositor configures fullscreen size. */
    seq = mc_req_seq(mc);
    assert(yasl_surface_request(s, YASL_REQUEST_FULLSCREEN) == 0);
    mc_display_flush(s);
    assert(mc_wait_obj_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_SET_FULLSCREEN, seq, 0, NULL));

    uint32_t fs_state = MC_XDG_TOPLEVEL_STATE_FULLSCREEN;
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 2560, 1440,
                                      &fs_state, 1, mc_next_serial(mc)));
    (void)sync_and_drain(s);
    info = yasl_surface_get_info(s);
    assert(info.width == 2560 && info.height == 1440);
    assert((info.state & YASL_STATE_FULLSCREEN) != 0);

    /* Restoring from fullscreen sends unset_fullscreen, and a 0x0 configure restores floating size. */
    seq = mc_req_seq(mc);
    assert(yasl_surface_request(s, YASL_REQUEST_RESTORE) == 0);
    mc_display_flush(s);
    assert(mc_wait_obj_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_UNSET_FULLSCREEN, seq, 0, NULL));

    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 0, 0, NULL, 0, mc_next_serial(mc)));
    evs = sync_and_drain(s);
    assert(evs.window_count >= 1);
    assert(evs.last_window.width == 400 && evs.last_window.height == 300);
    info = yasl_surface_get_info(s);
    assert(info.width == 400 && info.height == 300);
    assert((info.state & (YASL_STATE_FULLSCREEN | YASL_STATE_MAXIMIZED)) == 0);

    /* Requesting a new size while floating updates geometry and emits a WINDOW event. */
    assert(yasl_surface_request_size(s, 520, 360) == 0);
    drain_all_local(&evs);
    assert(evs.window_count == 1);
    assert(evs.last_window.width == 520 && evs.last_window.height == 360);
    info = yasl_surface_get_info(s);
    assert(info.width == 520 && info.height == 360);

    /* Requesting a size while maximized stores it as the deferred floating size until restore. */
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 1920, 1080,
                                      &max_state, 1, mc_next_serial(mc)));
    (void)sync_and_drain(s);
    assert(yasl_surface_get_info(s).width == 1920);

    assert(yasl_surface_request_size(s, 480, 320) == 0);
    drain_all_local(&evs);
    assert(evs.window_count == 0);
    assert(yasl_surface_get_info(s).width == 1920 && yasl_surface_get_info(s).height == 1080);

    seq = mc_req_seq(mc);
    assert(yasl_surface_request(s, YASL_REQUEST_RESTORE) == 0);
    mc_display_flush(s);
    assert(mc_wait_obj_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_UNSET_MAXIMIZED, seq, 0, NULL));

    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 0, 0, NULL, 0, mc_next_serial(mc)));
    evs = sync_and_drain(s);
    assert(evs.window_count >= 1);
    assert(evs.last_window.width == 480 && evs.last_window.height == 320);

    /* Minimize request sends set_minimized on the toplevel. */
    seq = mc_req_seq(mc);
    assert(yasl_surface_request(s, YASL_REQUEST_MINIMIZE) == 0);
    mc_display_flush(s);
    assert(mc_wait_obj_request(mc, si.toplevel_id, MC_OP_XDG_TOPLEVEL_SET_MINIMIZED, seq, 0, NULL));

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_ack_configure_cpu_vs_native(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    /* CPU surfaces defer xdg_surface.ack_configure until yasl_cpu_commit submits an SHM buffer. */
    struct yasl_surface_options cpu_opts = {
        .title = "cpu-ack",
        .width = 200,
        .height = 150,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *cpu = yasl_surface_create(&cpu_opts);
    assert(cpu != NULL);

    struct mc_surface_info si = {0};
    assert(mc_wait_toplevel(mc, 0, 0, &si));
    (void)sync_and_drain(cpu);
    assert(mc_get_surface(mc, mc_surface_id(cpu), &si));
    assert(si.ack_count == 0);

    uint32_t serial1 = 5678;
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 240, 180, NULL, 0, serial1));
    struct drained_events evs = sync_and_drain(cpu);
    assert(evs.window_count == 1);
    assert(evs.last_window.width == 240 && evs.last_window.height == 180);

    assert(mc_get_surface(mc, mc_surface_id(cpu), &si));
    assert(si.ack_count == 0);

    struct yasl_cpu_frame frame = {0};
    assert(yasl_cpu_acquire(cpu, &frame) == 0);
    assert(frame.pixel_width == 240 && frame.pixel_height == 180);
    memset(frame.pixels, 0xff, (size_t)frame.stride_bytes * (size_t)frame.pixel_height);
    assert(yasl_cpu_commit(cpu, NULL, 0, 0) == 0);

    assert(mc_display_roundtrip(cpu) == 0);
    assert(mc_get_surface(mc, mc_surface_id(cpu), &si));
    assert(si.ack_count == 1);
    assert(si.last_ack_serial == serial1);

    uint32_t serial2 = 5679;
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 300, 200, NULL, 0, serial2));
    (void)sync_and_drain(cpu);
    assert(mc_get_surface(mc, mc_surface_id(cpu), &si));
    assert(si.ack_count == 1);

    assert(yasl_cpu_acquire(cpu, &frame) == 0);
    assert(frame.pixel_width == 300 && frame.pixel_height == 200);
    memset(frame.pixels, 0xaa, (size_t)frame.stride_bytes * (size_t)frame.pixel_height);
    assert(yasl_cpu_commit(cpu, NULL, 0, 0) == 0);

    assert(mc_display_roundtrip(cpu) == 0);
    assert(mc_get_surface(mc, mc_surface_id(cpu), &si));
    assert(si.ack_count == 2);
    assert(si.last_ack_serial == serial2);

    /* External presenters acknowledge configures immediately before renderer submission. */
    struct yasl_surface_options nat_opts = {
        .title = "native-ack",
        .width = 64,
        .height = 64,
        .type = YASL_SURFACE_NATIVE,
    };
    yasl_surface *nat = yasl_surface_create(&nat_opts);
    assert(nat != NULL);

    struct mc_surface_info nsi = {0};
    assert(mc_wait_toplevel(mc, 1, 0, &nsi));
    (void)sync_and_drain(nat);
    assert(mc_get_surface(mc, mc_surface_id(nat), &nsi));
    assert(nsi.ack_count == 1);
    assert(nsi.frac_scale_id != 0);

    uint32_t nat_serial = 1234;
    assert(mc_send_fractional_scale(mc, nsi.frac_scale_id, 180));
    assert(mc_send_toplevel_configure(mc, nsi.toplevel_id, 64, 64, NULL, 0, nat_serial));
    /* First roundtrip dispatches configure and queues ack_configure; second flushes it. */
    assert(mc_display_roundtrip(nat) == 0);
    assert(mc_display_roundtrip(nat) == 0);
    assert(mc_get_surface(mc, mc_surface_id(nat), &nsi));
    assert(nsi.ack_count == 2);
    assert(nsi.last_ack_serial == nat_serial);

    struct yasl_surface_info ninfo = yasl_surface_get_info(nat);
    assert(ninfo.width == 64 && ninfo.height == 64);
    assert(ninfo.pixel_width == 96 && ninfo.pixel_height == 96);
    assert(ninfo.scale == 1.5);

    assert(yasl_surface_destroy(nat) == 0);
    assert(yasl_surface_destroy(cpu) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_output_v1_mode_timing(void)
{
    /* wl_output version 1 emits mode changes without a following done event. */
    struct mc_config cfg = {
        .output_version = 1,
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    struct yasl_surface_options opts = {
        .title = "v1-output",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *s = yasl_surface_create(&opts);
    assert(s != NULL);
    (void)sync_and_drain(s);

    assert(mc_send_surface_enter(mc, mc_surface_id(s), 0));
    assert(mc_send_output_mode(mc, 0, WL_OUTPUT_MODE_CURRENT, 1920, 1080, 100000));
    (void)sync_and_drain(s);
    assert(yasl_surface_frame_interval_ns(s) == 10000000ull);

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_vulkan_feature_globals(void)
{
    /* Vulkan requires zwp_linux_dmabuf_v1 or wl_drm, not zwlr_export_dmabuf_manager_v1. */
    struct mc_config none_cfg = {
        .extra_global_count = 1,
        .extra_globals = {{.interface = "zwlr_export_dmabuf_manager_v1", .version = 1}},
    };
    struct mc *mc = mc_start(&none_cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    assert((yasl_get_features() & YASL_FEATURE_VULKAN) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);

    struct mc_config dmabuf_cfg = {
        .advertise_dmabuf = true,
    };
    mc = mc_start(&dmabuf_cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    unsigned dmabuf_features = yasl_get_features();
    (void)dmabuf_features;
#if defined(YASL_HAS_VULKAN) && YASL_HAS_VULKAN
    assert((dmabuf_features & YASL_FEATURE_VULKAN) != 0);
#endif
    assert(yasl_shutdown() == 0);
    mc_stop(mc);

    struct mc_config drm_cfg = {
        .advertise_wl_drm = true,
    };
    mc = mc_start(&drm_cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);
    unsigned drm_features = yasl_get_features();
    (void)drm_features;
#if defined(YASL_HAS_VULKAN) && YASL_HAS_VULKAN
    assert((drm_features & YASL_FEATURE_VULKAN) != 0);
#endif
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

static void test_state_only_configure_no_spurious_refresh(void)
{
    struct mc *mc = mc_start(NULL);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "state-only-configure",
        .width = 320,
        .height = 240,
        .type = YASL_SURFACE_CPU,
    });
    assert(s != NULL);

    struct mc_surface_info si = {0};
    assert(mc_wait_toplevel(mc, 0, 0, &si));
    assert(si.toplevel_id != 0);
    (void)sync_and_drain(s);

    /* Activation configure with unchanged size emits WINDOW state without a spurious REFRESH. */
    uint32_t activated[] = {MC_XDG_TOPLEVEL_STATE_ACTIVATED};
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 320, 240,
                                      activated, 1, mc_next_serial(mc)));
    struct drained_events evs = sync_and_drain(s);
    assert(evs.window_count == 1);
    assert((evs.last_window.state & YASL_STATE_ACTIVATED) != 0);
    assert(evs.refresh_count == 0);

    /* A real resize configure still emits both WINDOW and REFRESH. */
    assert(mc_send_toplevel_configure(mc, si.toplevel_id, 400, 300,
                                      activated, 1, mc_next_serial(mc)));
    evs = sync_and_drain(s);
    assert(evs.window_count == 1);
    assert(evs.last_window.width == 400 && evs.last_window.height == 300);
    assert(evs.refresh_count == 1);

    assert(yasl_surface_destroy(s) == 0);
    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_toplevel_states_decor_and_close();
    test_floating_size_and_requests();
    test_ack_configure_cpu_vs_native();
    test_output_v1_mode_timing();
    test_vulkan_feature_globals();
    test_state_only_configure_no_spurious_refresh();
    return 0;
}
