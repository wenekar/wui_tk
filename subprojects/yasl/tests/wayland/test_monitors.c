/* Wayland monitor enumeration, transform/scale geometry, and dynamic hotplug tests. */
#include "mock_compositor.h"
#include "yasl/yasl.h"

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>

static int sync_count_monitor_events(yasl_surface *sync_surface)
{
    assert(mc_display_roundtrip(sync_surface) == 0);
    int count = 0;
    yasl_event ev;
    while (yasl_wait_event(&ev, 0) > 0) {
        if (ev.type == YASL_EVENT_MONITORS_CHANGED)
            count++;
    }
    return count;
}

static void test_dynamic_outputs_and_transforms(void)
{
    struct yasl_monitor_info m = {0};

    /* Monitor queries fail cleanly before yasl_init(). */
    assert(yasl_get_monitor_count() == 0);
    assert(yasl_get_monitor(0, &m) == -ENOTSUP);
    assert(yasl_get_primary_monitor(&m) == -ENOTSUP);

    /* Start with no initial outputs and verify empty monitor state. */
    struct mc_config cfg = {
        .no_initial_output = true,
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    assert(yasl_get_monitor_count() == 0);
    assert(yasl_get_monitor(0, &m) == -EINVAL);
    assert(yasl_get_monitor(-1, &m) == -EINVAL);
    assert(yasl_get_monitor(0, NULL) == -EINVAL);
    assert(yasl_get_primary_monitor(&m) == -ENOENT);
    assert(yasl_get_primary_monitor(NULL) == -EINVAL);

    /* Add a rotated HiDPI output dynamically and verify logical bounds, DPI, and refresh. */
    struct mc_output_config o0 = {
        .x = 1920,
        .y = 100,
        .width = 3840,
        .height = 2160,
        .refresh_mhz = 60000,
        .physical_w_mm = 600,
        .physical_h_mm = 340,
        .scale = 2,
        .transform = WL_OUTPUT_TRANSFORM_90,
        .name = "DP-1",
    };
    size_t idx0 = 0;
    assert(mc_add_output(mc, &o0, &idx0) != 0);

    yasl_event ev = {0};
    assert(mc_wait_event(&ev, YASL_EVENT_MONITORS_CHANGED, 0));
    assert(yasl_wait_event(&ev, 0) == 0);

    assert(yasl_get_monitor_count() == 1);
    assert(yasl_get_monitor(0, &m) == 0);
    assert(strcmp(m.name, "DP-1") == 0);
    assert(m.x == 1920 && m.y == 100);
    assert(m.width == 1080 && m.height == 1920);
    assert(m.work_x == m.x && m.work_y == m.y);
    assert(m.work_width == m.width && m.work_height == m.height);
    assert(m.physical_width_mm == 600 && m.physical_height_mm == 340);
    assert(m.scale == 2.0);
    assert(m.dpi > 160.0 && m.dpi < 164.0);
    assert(m.refresh_hz > 59.9 && m.refresh_hz < 60.1);
    assert(m.orientation == YASL_ORIENTATION_90);
    assert(!m.primary);

    /* Wayland reports no primary flag, so yasl_get_primary_monitor falls back to a lone output. */
    struct yasl_monitor_info primary = {0};
    assert(yasl_get_primary_monitor(&primary) == 0);
    assert(strcmp(primary.name, "DP-1") == 0);
    assert(primary.width == 1080 && primary.height == 1920);

    /* Create an un-entered surface purely for deterministic wl_display_roundtrip synchronization. */
    struct yasl_surface_options sopt = {
        .title = "monitors-sync",
        .width = 160,
        .height = 120,
        .type = YASL_SURFACE_CPU,
    };
    yasl_surface *sync_surf = yasl_surface_create(&sopt);
    assert(sync_surf != NULL);
    (void)sync_count_monitor_events(sync_surf);

    /* Add a second output dynamically; primary fallback disappears when multiple outputs exist. */
    struct mc_output_config o1 = {
        .x = 0,
        .y = 0,
        .width = 1280,
        .height = 1024,
        .refresh_mhz = 75000,
        .physical_w_mm = 300,
        .physical_h_mm = 200,
        .scale = 1,
        .transform = WL_OUTPUT_TRANSFORM_NORMAL,
        .name = "HDMI-A-1",
    };
    size_t idx1 = 0;
    assert(mc_add_output(mc, &o1, &idx1) != 0);
    assert(mc_wait_event(&ev, YASL_EVENT_MONITORS_CHANGED, 0));
    assert(sync_count_monitor_events(sync_surf) == 0);

    assert(yasl_get_monitor_count() == 2);
    assert(yasl_get_monitor(0, &m) == 0);
    assert(strcmp(m.name, "DP-1") == 0 && m.width == 1080 && m.height == 1920);
    assert(yasl_get_monitor(1, &m) == 0);
    assert(strcmp(m.name, "HDMI-A-1") == 0);
    assert(m.x == 0 && m.y == 0 && m.width == 1280 && m.height == 1024);
    assert(m.scale == 1.0);
    assert(m.dpi > 108.0 && m.dpi < 109.0);
    assert(m.refresh_hz > 74.9 && m.refresh_hz < 75.1);
    assert(m.orientation == YASL_ORIENTATION_0);
    assert(yasl_get_monitor(2, &m) == -EINVAL);
    assert(yasl_get_primary_monitor(&primary) == -ENOENT);

    /* A done event without state changes and non-current modes emit no notification. */
    assert(mc_send_output_done(mc, idx0));
    assert(sync_count_monitor_events(sync_surf) == 0);

    assert(mc_send_output_mode(mc, idx0, 0, 800, 600, 50000));
    assert(mc_send_output_description(mc, idx0, "Mock Panel"));
    assert(mc_send_output_done(mc, idx0));
    assert(sync_count_monitor_events(sync_surf) == 0);

    /* Exercise all four orientations and verify quarter-turn dimension swapping. */
    assert(mc_send_output_geometry(mc, idx0, 1920, 100, 600, 340,
                                   WL_OUTPUT_SUBPIXEL_UNKNOWN, "Mock", "Display",
                                   WL_OUTPUT_TRANSFORM_180));
    assert(mc_send_output_done(mc, idx0));
    assert(sync_count_monitor_events(sync_surf) == 1);
    assert(yasl_get_monitor(0, &m) == 0);
    assert(m.orientation == YASL_ORIENTATION_180);
    assert(m.width == 1920 && m.height == 1080);

    assert(mc_send_output_geometry(mc, idx0, 1920, 100, 600, 340,
                                   WL_OUTPUT_SUBPIXEL_UNKNOWN, "Mock", "Display",
                                   WL_OUTPUT_TRANSFORM_270));
    assert(mc_send_output_done(mc, idx0));
    assert(sync_count_monitor_events(sync_surf) == 1);
    assert(yasl_get_monitor(0, &m) == 0);
    assert(m.orientation == YASL_ORIENTATION_270);
    assert(m.width == 1080 && m.height == 1920);

    assert(mc_send_output_geometry(mc, idx0, 1920, 100, 600, 340,
                                   WL_OUTPUT_SUBPIXEL_UNKNOWN, "Mock", "Display",
                                   WL_OUTPUT_TRANSFORM_NORMAL));
    assert(mc_send_output_done(mc, idx0));
    assert(sync_count_monitor_events(sync_surf) == 1);
    assert(yasl_get_monitor(0, &m) == 0);
    assert(m.orientation == YASL_ORIENTATION_0);
    assert(m.width == 1920 && m.height == 1080);

    /* Modify scale, mode, position, physical mm (0 -> unknown DPI), and name atomically. */
    assert(mc_send_output_scale(mc, idx1, 2));
    assert(mc_send_output_mode(mc, idx1, WL_OUTPUT_MODE_CURRENT, 2560, 1440, 144000));
    assert(mc_send_output_geometry(mc, idx1, 100, 200, 0, 0,
                                   WL_OUTPUT_SUBPIXEL_UNKNOWN, "Mock", "Display",
                                   WL_OUTPUT_TRANSFORM_FLIPPED_90));
    assert(mc_send_output_name(mc, idx1, "eDP-1"));
    assert(mc_send_output_done(mc, idx1));
    assert(sync_count_monitor_events(sync_surf) == 1);

    assert(yasl_get_monitor(1, &m) == 0);
    assert(strcmp(m.name, "eDP-1") == 0);
    assert(m.x == 100 && m.y == 200);
    assert(m.width == 720 && m.height == 1280);
    assert(m.scale == 2.0);
    assert(m.physical_width_mm == 0 && m.physical_height_mm == 0);
    assert(m.dpi == 0.0);
    assert(m.refresh_hz > 143.9 && m.refresh_hz < 144.1);
    assert(m.orientation == YASL_ORIENTATION_90);

    /* Remove the first output; count drops to 1 and primary fallback resumes. */
    assert(mc_remove_output(mc, idx0));
    assert(sync_count_monitor_events(sync_surf) == 1);
    assert(yasl_get_monitor_count() == 1);
    assert(yasl_get_monitor(0, &m) == 0);
    assert(strcmp(m.name, "eDP-1") == 0);
    assert(yasl_get_primary_monitor(&primary) == 0);
    assert(strcmp(primary.name, "eDP-1") == 0);

    /* Remove the remaining output; count returns to 0. */
    assert(mc_remove_output(mc, idx1));
    assert(sync_count_monitor_events(sync_surf) == 1);
    assert(yasl_get_monitor_count() == 0);
    assert(yasl_get_primary_monitor(&primary) == -ENOENT);

    assert(yasl_surface_destroy(sync_surf) == 0);
    assert(yasl_shutdown() == 0);
    assert(yasl_get_monitor_count() == 0);
    assert(yasl_get_monitor(0, &m) == -ENOTSUP);
    mc_stop(mc);
}

static void test_initial_multi_outputs(void)
{
    struct mc_config cfg = {
        .output_count = 2,
        .outputs = {
            {
                .x = 0,
                .y = 0,
                .width = 1920,
                .height = 1080,
                .refresh_mhz = 60000,
                .physical_w_mm = 530,
                .physical_h_mm = 300,
                .scale = 1,
                .transform = WL_OUTPUT_TRANSFORM_NORMAL,
                .name = "DP-2",
            },
            {
                .x = 1920,
                .y = 0,
                .width = 2560,
                .height = 1440,
                .refresh_mhz = -1,
                .physical_w_mm = 597,
                .physical_h_mm = 336,
                .scale = 2,
                .transform = WL_OUTPUT_TRANSFORM_NORMAL,
                .name = "HDMI-A-2",
            },
        },
    };
    struct mc *mc = mc_start(&cfg);
    assert(mc != NULL);
    assert(mc_init_yasl(mc, NULL) == 0);

    assert(yasl_get_monitor_count() == 2);

    struct yasl_monitor_info m = {0};
    assert(yasl_get_monitor(0, &m) == 0);
    assert(strcmp(m.name, "DP-2") == 0);
    assert(m.x == 0 && m.y == 0 && m.width == 1920 && m.height == 1080);
    assert(m.refresh_hz > 59.9 && m.refresh_hz < 60.1);

    assert(yasl_get_monitor(1, &m) == 0);
    assert(strcmp(m.name, "HDMI-A-2") == 0);
    assert(m.x == 1920 && m.y == 0 && m.width == 1280 && m.height == 720);
    assert(m.scale == 2.0);
    assert(m.refresh_hz == 0.0);
    assert(yasl_get_primary_monitor(&m) == -ENOENT);

    assert(yasl_shutdown() == 0);
    mc_stop(mc);
}

int main(void)
{
    test_dynamic_outputs_and_transforms();
    test_initial_multi_outputs();
    return 0;
}
