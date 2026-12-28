/* Verifies that steady hover over tooltip owners, with the tooltip pending or visible,
 * allocates no memory in pointer dispatch, ticks, or scene builds. */

#include "alloc_interpose.h"

#include <assert.h>

#include "ui_test_helpers.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

static const wui_tk_widget_ops ROOT_OPS = { .name = "test-root" };

static const char *region_tooltip(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    return wui_tk_widget_to_local(widget, pos).x < 50 ? "Clip A" : "Clip B";
}

static const wui_tk_widget_ops REGION_OPS = { .name = "test-region", .tooltip_px = region_tooltip };

static wui_tk_widget *place(wui_tk_widget *widget, int32_t x, int32_t y, int32_t w, int32_t h) {
    wui_tk_widget_set_fixed_size(widget, wui_tk_vec2i_make(w, h));
    wui_tk_widget_set_placement(widget, (wui_tk_placement){
        .anchor = wui_tk_rect2i_make(x, y, w, h),
        .kind = WUI_TK_PLACE_AT,
    });
    return widget;
}

static void move(wui_tk_surface *surface, int32_t x, int32_t y, uint64_t time_ms) {
    (void)ui_test_motion(surface, x, y, time_ms);
}

/* Moves the pointer within an owner region from time_ms and returns the allocation count. */
static unsigned long steady_hover(
    wui_tk_surface *surface, wui_tk_scene *scene, int32_t x, int32_t y, uint64_t time_ms) {
    alloc_interpose_start();
    for (int32_t i = 0; i < 20; i++) {
        move(surface, x + (i % 5), y + (i % 3), time_ms + (uint64_t)i * 10u);
        (void)wui_tk_surface_tick(surface, time_ms + (uint64_t)i * 10u);
        assert(wui_tk_surface_build_scene(surface, scene) == WUI_TK_OK);
    }
    return alloc_interpose_stop();
}

int main(void) {
    wui_tk_surface surface;
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, &ROOT_OPS, NULL);
    wui_tk_widget *button = place(wui_tk_button_widget(wui_tk_button_new(&root, "Save")), 10, 10, 60, 20);
    assert(wui_tk_widget_set_tooltip(button, "Save the project") == WUI_TK_OK);
    wui_tk_widget region = {0};
    wui_tk_widget_init(&region, &REGION_OPS, NULL);
    assert(wui_tk_widget_add_child(&root, place(&region, 10, 100, 200, 40)));
    assert(wui_tk_surface_set_root(&surface, &root));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(400, 300));
    wui_tk_scene scene = {0};

    /* Warm up: the first hover creates the tooltip state and label, and the first visible
       frames size the label line cache and the scene buffers. */
    (void)wui_tk_surface_tick(&surface, 1000u);
    alloc_interpose_start();
    move(&surface, 20, 15, 1000u);
    (void)wui_tk_surface_tick(&surface, 1500u);
    unsigned long warm_up = alloc_interpose_stop();
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    move(&surface, 20, 110, 1600u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    move(&surface, 300, 250, 1700u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);

    unsigned long pending = 0u;
    unsigned long visible = 0u;
    unsigned long region_visible = 0u;
    /* Pending: the delay has not elapsed during the loop. */
    (void)wui_tk_surface_tick(&surface, 5000u);
    move(&surface, 20, 15, 5000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    pending = steady_hover(&surface, &scene, 20, 15, 5000u);
    /* Visible. */
    (void)wui_tk_surface_tick(&surface, 6000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    visible = steady_hover(&surface, &scene, 20, 15, 6000u);
    /* Visible over a region callback. */
    move(&surface, 20, 110, 7000u);
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    region_visible = steady_hover(&surface, &scene, 20, 110, 7000u);

#ifndef WUI_TK_TEST_ALLOC_SANITIZED
    /* The interposer sees library allocations: showing the first tooltip allocates. */
    assert(warm_up > 0u);
    assert(pending == 0u);
    assert(visible == 0u);
    assert(region_visible == 0u);
#else
    (void)warm_up;
    (void)pending;
    (void)visible;
    (void)region_visible;
#endif

    assert(wui_tk_surface_finish(&surface));
    wui_tk_widget_destroy(&region);
    wui_tk_widget_destroy(&root);
    wui_tk_scene_destroy(&scene);
    wui_tk_ui_shutdown();
    return 0;
}
