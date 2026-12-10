/* Compiles the public C headers without any internal header directory on the include
 * path, and links the public font API. font.h comes first so that it must compile on its
 * own; the build gives this test only include/ (wui_tk_dep), never src/. */
#include "wui_tk/font.h"

#include "wui_tk/cell_font.h"
#include "wui_tk/file_dialog.h"
#include "wui_tk/grid.h"
#include "wui_tk/host_spi.h"
#include "wui_tk/host_yasl.h"
#if defined(WUI_TK_ENABLE_SDL3) && WUI_TK_ENABLE_SDL3
#include "wui_tk/host_sdl3.h"
#endif
#include "wui_tk/wui_tk.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

int main(void) {
    wui_tk_font_raster_modes modes = {0};
    assert(wui_tk_font_get_raster_modes(&modes) == WUI_TK_OK);
    assert(modes.hinting != NULL && modes.antialias != NULL);

    wui_tk_font_session *fonts = NULL;
    assert(wui_tk_font_new_session(&fonts) == WUI_TK_OK);
    assert(fonts != NULL);

    wui_tk_font_settings settings = {0};
    assert(wui_tk_font_get_settings(fonts, &settings) == WUI_TK_OK);
    assert(wui_tk_font_set_settings(fonts, &settings) == WUI_TK_OK);

    uint64_t epoch = 0u;
    assert(wui_tk_font_get_epoch(fonts, &epoch) == WUI_TK_OK);

    /* The remaining public functions only need to link here; test_font_public and
     * test_font_text cover them. */
    wui_tk_status (*new_family_list)(wui_tk_font_session *, wui_tk_font_family_list **) =
        wui_tk_font_new_family_list;
    void (*done_family_list)(wui_tk_font_family_list *) = wui_tk_font_done_family_list;
    wui_tk_status (*attach_file)(wui_tk_font_session *, const char *,
                                 const wui_tk_font_attach_args *) = wui_tk_font_attach_file;
    wui_tk_status (*attach_memory)(wui_tk_font_session *, const void *, size_t,
                                   const wui_tk_font_attach_args *) = wui_tk_font_attach_memory;
    wui_tk_status (*attach_dir)(wui_tk_font_session *, const char *) = wui_tk_font_attach_dir;
    assert(new_family_list && done_family_list && attach_file && attach_memory && attach_dir);
    wui_tk_status (*get_text_metrics)(wui_tk_font_session *, const wui_tk_font_text_style *,
                                      wui_tk_font_text_metrics *) = wui_tk_font_get_text_metrics;
    wui_tk_status (*measure_text_px)(wui_tk_font_session *, const wui_tk_font_text_style *,
                                     wui_tk_str, float, wui_tk_font_text_extent *) =
        wui_tk_font_measure_text_px;
    wui_tk_status (*hit_test_text)(wui_tk_font_session *, const wui_tk_font_text_style *,
                                   wui_tk_str, float, size_t *, float *) = wui_tk_font_hit_test_text;
    wui_tk_status (*get_caret_x)(wui_tk_font_session *, const wui_tk_font_text_style *,
                                 wui_tk_str, size_t, float *) = wui_tk_font_get_caret_x;
    wui_tk_status (*fit_text)(wui_tk_font_session *, const wui_tk_font_text_style *, wui_tk_str,
                              float, size_t *, float *) = wui_tk_font_fit_text;
    assert(get_text_metrics && measure_text_px && hit_test_text && get_caret_x && fit_text);

    assert(wui_tk_file_dialog_show(NULL) == WUI_TK_ERR_INVALID_ARG);

    wui_tk_font_begin_frame(fonts, 1.0f);
    assert(!wui_tk_font_needs_frame(fonts) && !wui_tk_font_needs_frame(NULL));

    assert(wui_tk_grid_get_cell_metrics(fonts, (wui_tk_grid_font){0}, NULL) ==
           WUI_TK_ERR_INVALID_ARG);
    wui_tk_grid_cell_metrics cell_metrics = {0};
    wui_tk_status metrics_status = wui_tk_grid_get_cell_metrics(
        fonts, (wui_tk_grid_font){0}, &cell_metrics);
    assert(metrics_status == WUI_TK_OK || metrics_status == WUI_TK_ERR_UNSUPPORTED);
    if (metrics_status == WUI_TK_OK) {
        assert(cell_metrics.cell_w > 0 && cell_metrics.cell_h > 0);
    }

    assert(wui_tk_grid_intern_grapheme(fonts, NULL, 0) == 0u);
    const uint32_t single_cp = 'A';
    assert(wui_tk_grid_intern_grapheme(fonts, &single_cp, 1) == 'A');
    const uint32_t cluster[2] = { 'e', 0x0301u };
    uint32_t grapheme = wui_tk_grid_intern_grapheme(fonts, cluster, 2);
    assert(grapheme != 0u && wui_tk_grid_intern_grapheme(fonts, cluster, 2) == grapheme);

    wui_tk_framebuffer_history history = {0};
    wui_tk_framebuffer_history_release(NULL);
    wui_tk_framebuffer_history_release(&history);
    assert(history.data == NULL && history.destroy == NULL);

    wui_tk_surface surface = {0};
    wui_tk_widget root = {0};
    wui_tk_widget_init(&root, NULL, NULL);
    wui_tk_surface_init(&surface, NULL, NULL);
    assert(wui_tk_surface_set_root(&surface, &root));
    wui_tk_ui_event focus_ev = wui_tk_ui_event_window_focus(true, 0u);
    wui_tk_surface_deliver_window_focus(NULL, NULL, NULL);
    wui_tk_surface_deliver_window_focus(&surface, &root, &focus_ev);
    wui_tk_action commit_act = {0};
    commit_act.kind = WUI_TK_ACTION_COMMIT;
    commit_act.modifiers = WUI_TK_UI_MOD_SHIFT;
    assert(commit_act.kind == WUI_TK_ACTION_COMMIT && commit_act.modifiers == WUI_TK_UI_MOD_SHIFT);
#if defined(WUI_TK_ENABLE_SDL3) && WUI_TK_ENABLE_SDL3
    wui_tk_host_sdl3_surface_state sdl_state = {0};
    wui_tk_surface_host sdl_host = wui_tk_host_sdl3_surface_host(&sdl_state, NULL);
    assert(sdl_host.userdata == &sdl_state);
    assert(!wui_tk_host_sdl3_dispatch_surface_event(&sdl_state, &surface, NULL));
#endif
    wui_tk_surface_destroy(&surface);
    wui_tk_widget_destroy(&root);

    wui_tk_font_done_session(fonts);
    wui_tk_ui_shutdown();
    printf("test_public_c: ok\n");
    return 0;
}
