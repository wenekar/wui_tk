/* Steady-state allocation test for pixel-space text runs: once the glyphs, size buckets, family
 * chains, scratch buffers, and GPU atlas entries of a scene exist, rendering the unchanged scene
 * again on the CPU and building it again for the GPU performs no heap allocation. On glibc builds
 * without a sanitizer, the test replaces malloc, calloc, and realloc to count calls; other builds
 * run the same frames and check their results only. */

#include <stdlib.h>

#include "font/internal.h"
#include "font/internal/shared.h"
#include "wui_tk/font.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#ifdef WUI_TK_ENABLE_CELL_GRID
#include "render/gpu/grid_build.h"
#endif

#include "../font/fixture_font.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#  define TEXT_ALLOC_SANITIZED 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
      __has_feature(memory_sanitizer)
#    define TEXT_ALLOC_SANITIZED 1
#  endif
#endif

#if defined(__GLIBC__) && !defined(TEXT_ALLOC_SANITIZED)
#  define TEXT_ALLOC_COUNTING 1

extern void *__libc_malloc(size_t size);
extern void *__libc_calloc(size_t count, size_t size);
extern void *__libc_realloc(void *ptr, size_t size);
extern void __libc_free(void *ptr);

static _Atomic int g_counting = 0;
static _Atomic unsigned long g_allocs = 0u;

static void count_alloc(void) {
    if (atomic_load_explicit(&g_counting, memory_order_relaxed)) {
        atomic_fetch_add_explicit(&g_allocs, 1u, memory_order_relaxed);
    }
}

void *malloc(size_t size) {
    count_alloc();
    return __libc_malloc(size);
}

void *calloc(size_t count, size_t size) {
    count_alloc();
    return __libc_calloc(count, size);
}

void *realloc(void *ptr, size_t size) {
    count_alloc();
    return __libc_realloc(ptr, size);
}

void free(void *ptr) {
    __libc_free(ptr);
}
#endif

enum { W = 320, H = 200, FRAMES = 200 };

static uint64_t checksum(const uint32_t *px) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0u; i < (size_t)W * H; i++) {
        h = (h ^ px[i]) * 1099511628211ull;
    }
    return h;
}

int main(void) {
    static uint8_t fixture[FIXTURE_FONT_MAX_BYTES];
    size_t fixture_len = fixture_font_build("WUI TK ALLOC FIXTURE", fixture, sizeof(fixture));
    assert(fixture_len > 0u);
    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    const wui_tk_font_attach_args args = { .role = WUI_TK_FONT_REGULAR };
    assert(wui_tk_font_attach_memory(s, fixture, fixture_len, &args) == WUI_TK_OK);
    wui_tk_font_begin_frame(s, 1.0f);

    /* Role text, a family chain with a synthetic style, wrapping with a line height, a clipped
     * run, and an unassigned code point (U+0378) whose failed fallback lookup is recorded. */
    wui_tk_scene scene = {0};
    wui_tk_scene_text_style st = { .size_px = 16.0f, .color = wui_tk_rgba(240, 240, 240, 255) };
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(8, 8, 300, 20),
                                        WUI_TK_LIT("Hello brave new world \xCD\xB8"), &st) ==
           WUI_TK_OK);
    st.family = "sans-serif, WUI TK ALLOC FIXTURE";
    st.weight = 700u;
    st.italic = true;
    st.size_px = 22.0f;
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(8, 40, 300, 30),
                                        WUI_TK_LIT("Family chain text"), &st) == WUI_TK_OK);
    st = (wui_tk_scene_text_style){
        .size_px = 14.0f, .wrap_width_px = 90.0f, .line_height_px = 20.0f,
        .color = wui_tk_rgba(255, 200, 100, 200),
    };
    assert(wui_tk_scene_push_clip_px(&scene, wui_tk_rect2i_make(0, 80, 200, 50)) == WUI_TK_OK);
    assert(wui_tk_scene_add_text_run_px(&scene, wui_tk_rect2i_make(8, 80, 100, 100),
                                        WUI_TK_LIT("wrapped words in a narrow box"), &st) ==
           WUI_TK_OK);
    assert(wui_tk_scene_pop_clip_px(&scene) == WUI_TK_OK);
    assert(wui_tk_scene_is_valid(&scene));

    static uint32_t px[W * H];
#ifdef WUI_TK_ENABLE_CELL_GRID
    struct wui_tk_gpu_build b = {0};
    assert(wui_tk_gpu_build_init(&b));
    const wui_tk_gpu_grid_frame frame = { .fonts = s, .ui = &scene };
#endif
    uint64_t warm = 0u;
    for (int round = 0; round < 4; round++) {
        wui_tk_font_begin_frame(s, 1.0f);
        memset(px, 0, sizeof(px));
        wui_tk_render_scene_cpu_clipped(&scene, s, NULL, px, W, H, W, wui_tk_rect2i_make(0, 0, W, H));
        warm = checksum(px);
#ifdef WUI_TK_ENABLE_CELL_GRID
        assert(wui_tk_gpu_build_frame(&b, &frame, wui_tk_vec2i_make(W, H)));
        wui_tk_gpu_build_commit(&b);
#endif
    }
    uint64_t epoch = 0u;
    assert(wui_tk_font_get_epoch(s, &epoch) == WUI_TK_OK);

#ifdef TEXT_ALLOC_COUNTING
    atomic_store(&g_allocs, 0u);
    atomic_store(&g_counting, 1);
#endif
    for (int f = 0; f < FRAMES; f++) {
        /* A frame starts as an application frame does, which also runs the atlas policy. */
        wui_tk_font_begin_frame(s, 1.0f);
        memset(px, 0, sizeof(px));
        wui_tk_render_scene_cpu_clipped(&scene, s, NULL, px, W, H, W, wui_tk_rect2i_make(0, 0, W, H));
        assert(checksum(px) == warm);
#ifdef WUI_TK_ENABLE_CELL_GRID
        assert(wui_tk_gpu_build_frame(&b, &frame, wui_tk_vec2i_make(W, H)));
        assert(b.atlas.n_uploads == 0u);
        wui_tk_gpu_build_commit(&b);
#endif
    }
#ifdef TEXT_ALLOC_COUNTING
    atomic_store(&g_counting, 0);
    unsigned long allocs = atomic_load(&g_allocs);
    printf("text_run_alloc: %lu allocations in %d steady-state CPU and GPU text run frames\n",
           allocs, FRAMES);
    assert(allocs == 0u);
#else
    printf("text_run_alloc: allocation counting unavailable; checked results only\n");
#endif
    /* Steady-state frames change no font state. */
    uint64_t after = 0u;
    assert(wui_tk_font_get_epoch(s, &after) == WUI_TK_OK && after == epoch);

#ifdef WUI_TK_ENABLE_CELL_GRID
    wui_tk_gpu_build_release(&b);
#endif
    wui_tk_scene_destroy(&scene);
    wui_tk_font_done_session(s);
    printf("text_run_alloc: OK\n");
    return 0;
}
