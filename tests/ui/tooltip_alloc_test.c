/* Verifies that steady hover over tooltip owners, with the tooltip pending or visible,
 * allocates no memory in pointer dispatch, ticks, or scene builds. */

#ifndef _GNU_SOURCE
#  define _GNU_SOURCE
#endif
#include <assert.h>
#include <dlfcn.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

#ifndef __has_feature
#  define __has_feature(x) 0
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#  define SANITIZED 1
#elif __has_feature(address_sanitizer) || __has_feature(memory_sanitizer) || \
    __has_feature(thread_sanitizer)
#  define SANITIZED 1
#endif

static _Atomic unsigned long alloc_count;
static _Atomic int counting;

#ifndef SANITIZED

static void *(*real_malloc)(size_t);
static void *(*real_realloc)(void *, size_t);

static void count_alloc(void) {
    if (atomic_load_explicit(&counting, memory_order_relaxed)) {
        atomic_fetch_add_explicit(&alloc_count, 1u, memory_order_relaxed);
    }
}

void *malloc(size_t n) {
    if (!real_malloc) {
        void *sym = dlsym(RTLD_NEXT, "malloc");
        memcpy(&real_malloc, &sym, sizeof(real_malloc));
    }
    count_alloc();
    return real_malloc(n);
}

void *calloc(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) {
        return NULL;
    }
    void *p = malloc(count * size);
    if (p) {
        memset(p, 0, count * size);
    }
    return p;
}

void *realloc(void *p, size_t n) {
    if (!real_realloc) {
        void *sym = dlsym(RTLD_NEXT, "realloc");
        memcpy(&real_realloc, &sym, sizeof(real_realloc));
    }
    count_alloc();
    return real_realloc(p, n);
}

#endif

static void start_counting(void) {
    atomic_store_explicit(&alloc_count, 0u, memory_order_relaxed);
    atomic_store_explicit(&counting, 1, memory_order_relaxed);
}

static unsigned long stop_counting(void) {
    atomic_store_explicit(&counting, 0, memory_order_relaxed);
    return atomic_load_explicit(&alloc_count, memory_order_relaxed);
}

static const wui_tk_widget_ops ROOT_OPS = { .name = "test-root" };

static const char *region_tooltip(const wui_tk_widget *widget, wui_tk_vec2i pos) {
    return wui_tk_widget_to_local(widget, pos).x < 50 ? "Clip A" : "Clip B";
}

static const wui_tk_widget_ops REGION_OPS = { .name = "test-region", .tooltip = region_tooltip };

static wui_tk_widget *place(wui_tk_widget *widget, int32_t x, int32_t y, int32_t w, int32_t h) {
    wui_tk_widget_set_fixed_size(widget, wui_tk_vec2i_make(w, h));
    wui_tk_widget_set_placement(widget, (wui_tk_placement){
        .anchor = wui_tk_rect2i_make(x, y, w, h),
        .kind = WUI_TK_PLACE_AT,
    });
    return widget;
}

static void move(wui_tk_surface *surface, int32_t x, int32_t y, uint64_t time_ms) {
    wui_tk_pointer_event pe = { .kind = WUI_TK_POINTER_MOTION, .pos = wui_tk_vec2i_make(x, y) };
    wui_tk_ui_event ev = wui_tk_ui_event_pointer(pe, time_ms);
    (void)wui_tk_surface_dispatch(surface, &ev);
}

/* Moves the pointer within an owner region from time_ms and returns the allocation count. */
static unsigned long steady_hover(
    wui_tk_surface *surface, wui_tk_scene *scene, int32_t x, int32_t y, uint64_t time_ms) {
    start_counting();
    for (int32_t i = 0; i < 20; i++) {
        move(surface, x + (i % 5), y + (i % 3), time_ms + (uint64_t)i * 10u);
        (void)wui_tk_surface_tick(surface, time_ms + (uint64_t)i * 10u);
        assert(wui_tk_surface_build_scene(surface, scene) == WUI_TK_OK);
    }
    return stop_counting();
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
    start_counting();
    move(&surface, 20, 15, 1000u);
    (void)wui_tk_surface_tick(&surface, 1500u);
    unsigned long warm_up = stop_counting();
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

#ifndef SANITIZED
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
