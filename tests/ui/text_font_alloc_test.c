/* Steady-state allocation test for retained widget typography: once a surface with a font
 * session has measured and painted its widgets, repainting the unchanged label, button,
 * input, checkbox, list, and tab bar with proportional text performs no heap allocation.
 * On glibc builds without a sanitizer, the test replaces malloc, calloc, and realloc to count
 * calls; other builds run the same frames and check their results only. */

#include <stdlib.h>

#include "../font/fixture_font.h"
#include "wui_tk/font.h"
#include "wui_tk/scene.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"
#include "wui_tk/widgets.h"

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

#define FAMILY "WUI TK UI ALLOC FIXTURE"
#define FRAMES 200

static uint8_t g_font[FIXTURE_FONT_MAX_BYTES];

static int count_runs(const wui_tk_scene *scene) {
    int n = 0;
    for (uint32_t i = 0; i < scene->op_count; i++) {
        n += scene->ops[i].kind == WUI_TK_OP_TEXT_RUN;
    }
    return n;
}

int main(void) {
    size_t len = fixture_font_build(FAMILY, g_font, sizeof(g_font));
    assert(len > 0u);
    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    const wui_tk_font_attach_args args = { .role = WUI_TK_FONT_REGULAR };
    assert(wui_tk_font_attach_memory(fonts, g_font, len, &args) == WUI_TK_OK);

    wui_tk_css_sheet sheet = {0};
    assert(wui_tk_css_parse(&sheet, WUI_TK_LIT(
        ".app { color: #ffffff; font-family: \"" FAMILY "\"; font-size: 15px; }"
        ".label { color: #ffffff; } .strong { font-weight: 700; font-style: italic; }"
        "tab-bar { width: 300px; color: #ffffff; }")) == WUI_TK_OK);
    wui_tk_surface surface;
    wui_tk_surface_init(&surface, NULL, NULL);
    wui_tk_surface_set_scale(&surface, (wui_tk_css_scale_ctx){
        .dpi_scale = 1.5f, .cell_w = 12.0f, .cell_h = 24.0f });
    wui_tk_surface_set_fonts(&surface, fonts);
    wui_tk_surface_set_sheet(&surface, &sheet);

    wui_tk_widget *root = wui_tk_column_new(NULL);
    assert(root && wui_tk_widget_set_class(root, "app") == WUI_TK_OK);
    wui_tk_label *label = wui_tk_label_new(root, "A wrapped label that spans several lines of text");
    wui_tk_label *strong = wui_tk_label_new(root, "Strong label");
    assert(label && strong);
    assert(wui_tk_widget_set_class(wui_tk_label_widget(strong), "strong") == WUI_TK_OK);
    wui_tk_label_set_selectable(label, true);
    wui_tk_label_select_all(label);
    assert(wui_tk_button_new(root, "Apply") && wui_tk_checkbox_new(root, "Check", true));
    wui_tk_input *input = wui_tk_input_new(root, "Editable value");
    assert(input);
    wui_tk_list *list = wui_tk_list_new(root);
    const wui_tk_list_item items[] = {
        { .label = "Open" },
        { .label = "Save", .shortcut = "Ctrl+S" },
        { .label = "A list item whose label needs an ellipsis to fit the row" },
    };
    assert(list && wui_tk_list_set_items(list, items, 3) == WUI_TK_OK);
    wui_tk_tabbar *tabbar = wui_tk_tabbar_new(root);
    const wui_tk_tab_label tabs[] = { { .text = "One", .active = true }, { .text = "Two" } };
    assert(tabbar);
    wui_tk_tabbar_set_tabs(tabbar, tabs, 2);
    assert(wui_tk_surface_set_root(&surface, root));
    wui_tk_surface_resize(&surface, wui_tk_vec2i_make(240, 600));
    wui_tk_surface_focus(&surface, wui_tk_input_widget(input));
    wui_tk_input_select_all(input);

    wui_tk_scene scene = {0};
    int runs = 0;
    for (int frame = 0; frame < 4; frame++) {
        wui_tk_font_begin_frame(fonts, 1.5f);
        assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
        runs = count_runs(&scene);
    }
    /* The wrapped label, the strong label, the button, the checkbox, the input, three list
     * labels with a shortcut and an ellipsis, and two tab titles with marks. */
    assert(runs >= 12);
    uint64_t epoch = 0u;
    assert(wui_tk_font_get_epoch(fonts, &epoch) == WUI_TK_OK);

#ifdef TEXT_ALLOC_COUNTING
    atomic_store(&g_allocs, 0u);
    atomic_store(&g_counting, 1);
#endif
    for (int frame = 0; frame < FRAMES; frame++) {
        wui_tk_font_begin_frame(fonts, 1.5f);
        assert(wui_tk_surface_build_scene(&surface, &scene) == WUI_TK_OK);
        assert(count_runs(&scene) == runs);
    }
#ifdef TEXT_ALLOC_COUNTING
    atomic_store(&g_counting, 0);
    unsigned long allocs = atomic_load(&g_allocs);
    printf("wui_tk_ui_text_font_alloc: %lu allocations in %d steady-state frames\n",
           allocs, FRAMES);
    assert(allocs == 0u);
#else
    printf("wui_tk_ui_text_font_alloc: allocation counting unavailable; checked results only\n");
#endif
    uint64_t after = 0u;
    assert(wui_tk_font_get_epoch(fonts, &after) == WUI_TK_OK && after == epoch);

    wui_tk_scene_destroy(&scene);
    wui_tk_surface_finish(&surface);
    wui_tk_widget_destroy(root);
    wui_tk_css_sheet_destroy(&sheet);
    wui_tk_font_done_session(fonts);
    wui_tk_ui_shutdown();
    printf("wui_tk_ui_text_font_alloc: OK\n");
    return 0;
}
