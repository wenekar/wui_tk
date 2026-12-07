#ifndef _GNU_SOURCE
#  define _GNU_SOURCE
#endif
#include <assert.h>
#include <dlfcn.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wui_tk/damage.h"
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

/* calloc goes through malloc because dlsym() can call calloc before the real one is known. */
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

static bool wheel(wui_tk_surface *surface, int y, float delta) {
    wui_tk_pointer_event p = { 0 };
    p.kind = WUI_TK_POINTER_SCROLL;
    p.pos = wui_tk_vec2i_make(40, y);
    p.button = delta > 0.0f ? WUI_TK_POINTER_WHEEL_UP : WUI_TK_POINTER_WHEEL_DOWN;
    p.scroll_delta = delta;
    p.scroll_lines = delta > 0.0f ? 1 : -1;
    wui_tk_ui_event ev = wui_tk_ui_event_pointer(p, 0u);
    return wui_tk_surface_dispatch(surface, &ev);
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
    for (int i = 0; i < 30; i++) {
        assert(wheel(surface, 120 + (i % 7) * 10, -0.75f));
        frame(surface, scene, tracker);
    }
    for (int i = 0; i < 30; i++) {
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

    atomic_store_explicit(&alloc_count, 0u, memory_order_relaxed);
    atomic_store_explicit(&counting, 1, memory_order_relaxed);
    scroll_cycle(&surface, &scene, &tracker);
    atomic_store_explicit(&counting, 0, memory_order_relaxed);
    unsigned long allocations = atomic_load_explicit(&alloc_count, memory_order_relaxed);
    wui_tk_vec2i after = wui_tk_widget_scroll_offset(list);
    assert(after.x == settled.x && after.y == settled.y);
#ifndef SANITIZED
    /* The interposer counts: creating a label allocates. */
    atomic_store_explicit(&alloc_count, 0u, memory_order_relaxed);
    atomic_store_explicit(&counting, 1, memory_order_relaxed);
    wui_tk_label *probe = wui_tk_label_new(NULL, "probe");
    atomic_store_explicit(&counting, 0, memory_order_relaxed);
    assert(probe && atomic_load_explicit(&alloc_count, memory_order_relaxed) > 0u);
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
