#include "alloc_interpose.h"

#include <assert.h>
#include <stdio.h>

#include "wui_tk/damage.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"
#include "ui_test_helpers.h"

static bool wheel(wui_tk_surface *surface, int y, float delta) {
    return ui_test_wheel(
        surface, 40, y, delta > 0.0f ? WUI_TK_POINTER_WHEEL_UP : WUI_TK_POINTER_WHEEL_DOWN,
        delta, 0u);
}

static void frame(wui_tk_surface *surface, wui_tk_scene *scene, wui_tk_damage_tracker *tracker) {
    (void)wui_tk_surface_take_frame_request(surface);
    (void)wui_tk_surface_tick(surface, 0u);
    assert(wui_tk_surface_build_scene(surface, scene) == WUI_TK_OK);
    wui_tk_damage damage;
    wui_tk_damage_track(tracker, scene, &damage);
    assert(!wui_tk_damage_is_all(&damage));
}

/* One scroll cycle: wheel down through part of the list and back up, building a frame and
   tracking damage after each step, as a host frame loop does. */
static void scroll_cycle(wui_tk_surface *surface, wui_tk_scene *scene, wui_tk_damage_tracker *tracker) {
    for (int i = 0; i < 15; i++) {
        assert(wheel(surface, 120 + (i % 7) * 10, -0.75f));
        frame(surface, scene, tracker);
    }
    for (int i = 0; i < 15; i++) {
        assert(wheel(surface, 120 + (i % 7) * 10, 0.75f));
        frame(surface, scene, tracker);
    }
}

/* Scrolling a container of a few thousand labels allocates nothing per frame once the scene,
   the damage tracker, and the part caches reach their steady-state capacity. */
int main(void) {
    enum { LABELS = 3000 };
    wui_tk_css_sheet sheet = { 0 };
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".list { overflow-y: auto; align-items: stretch; padding: 4px; }"
        ".list .label:hover { color: #ffffff; }")) == WUI_TK_OK);
    wui_tk_widget *list = wui_tk_column_new(NULL);
    assert(list && wui_tk_widget_set_class(list, "list") == WUI_TK_OK);
    for (int i = 0; i < LABELS; i++) {
        char text[48];
        snprintf(text, sizeof(text), "Row %d of the scrolled list", i);
        assert(wui_tk_label_new(list, text));
    }
    wui_tk_surface surface = { 0 };
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_sheet(&surface, &sheet);
    assert(wui_tk_surface_set_root(&surface, list));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(320, 240));
    wui_tk_scene scene = { 0 };
    wui_tk_damage_tracker tracker = { 0 };
    assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
    wui_tk_damage first;
    wui_tk_damage_track(&tracker, &scene, &first);

    scroll_cycle(&surface, &scene, &tracker);
    scroll_cycle(&surface, &scene, &tracker);
    wui_tk_vec2i settled = wui_tk_widget_scroll_offset(list);

    alloc_interpose_start();
    scroll_cycle(&surface, &scene, &tracker);
    unsigned long allocations = alloc_interpose_stop();
    wui_tk_vec2i after = wui_tk_widget_scroll_offset(list);
    assert(after.x == settled.x && after.y == settled.y);
#ifndef WUI_TK_TEST_ALLOC_SANITIZED
    /* Verify the interposer counts allocations by creating one label. */
    alloc_interpose_start();
    wui_tk_label *probe = wui_tk_label_new(NULL, "probe");
    assert(probe && alloc_interpose_stop() > 0u);
    wui_tk_widget_destroy(wui_tk_label_widget(probe));
    if (allocations != 0u) {
        fprintf(stderr, "steady-state scrolling allocated %lu times\n", allocations);
    }
    assert(allocations == 0u);
#else
    (void)allocations;
#endif

    wui_tk_scene_destroy(&scene);
    wui_tk_damage_tracker_destroy(&tracker);
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(list);
    wui_tk_css_sheet_clear(&sheet);
    wui_tk_ui_shutdown();
    printf("PASS: overflow scrolling allocation test\n");
    return 0;
}
