#include <assert.h>

#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"

/*
 * wui_tk_yasl_window_present owns the repaint flag. A GPU present that fails
 * must ask for a full repaint, because the canvas lost its pixels. A GPU
 * present that succeeds must not.
 */

static int surface_token;

static wui_tk_yasl_frame gpu_frame(struct yasl_surface *surface)
{
    return (wui_tk_yasl_frame){
        .surface = surface,
        .target = { .drawable = &surface_token },
    };
}

static void failed_gpu_present_sets_repaint_test(void)
{
    wui_tk_yasl_window *w = wui_tk_yasl_window_create(NULL, &(wui_tk_yasl_open_spec){0});
    assert(w);
    struct yasl_surface *surface = (struct yasl_surface *)(void *)&surface_token;
    assert(wui_tk_yasl_window_native_add(w, surface));
    wui_tk_yasl_frame frame = gpu_frame(surface);

    assert(!wui_tk_yasl_window_present(w, &frame, NULL, false));
    assert(!wui_tk_yasl_window_native_submitted(w, 0));
    assert(wui_tk_yasl_window_native_repaint(w, 0));
    wui_tk_yasl_window_destroy(w);
}

static void submitted_gpu_frame_clears_repaint_test(void)
{
    wui_tk_yasl_window *w = wui_tk_yasl_window_create(NULL, &(wui_tk_yasl_open_spec){0});
    assert(w);
    struct yasl_surface *surface = (struct yasl_surface *)(void *)&surface_token;
    assert(wui_tk_yasl_window_native_add(w, surface));
    wui_tk_yasl_window_native_set_repaint(w, 0, true);
    wui_tk_yasl_frame frame = gpu_frame(surface);

    assert(wui_tk_yasl_window_present(w, &frame, NULL, true));
    assert(wui_tk_yasl_window_native_submitted(w, 0));
    assert(!wui_tk_yasl_window_native_repaint(w, 0));
    wui_tk_yasl_window_destroy(w);
}

int main(void)
{
    failed_gpu_present_sets_repaint_test();
    submitted_gpu_frame_clears_repaint_test();
    return 0;
}
