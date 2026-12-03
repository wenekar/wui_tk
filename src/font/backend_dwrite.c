/* Windows cell-font adapter stub. */

#include "font/internal/backend.h"

#if defined(_WIN32) && defined(WUI_TK_USE_DIRECTWRITE)

static bool dw_cell_init(wui_tk_font_session *session) {
    (void)session;
    return true;
}

static void dw_cell_destroy(wui_tk_font_session *session) {
    (void)session;
}

static wui_tk_cell_font_handle *dw_cell_open(wui_tk_font_session *session,
                                             const wui_tk_font_instance_desc *desc) {
    (void)session;
    (void)desc;
    return NULL;
}

static void dw_cell_close(wui_tk_cell_font_handle *face) {
    (void)face;
}

static bool dw_cell_measure(wui_tk_cell_font_handle *face, wui_tk_cell_metrics *out) {
    (void)face;
    if (!out) {
        return false;
    }
    out->cell_w = (WUI_TK_FONT_DEFAULT_PIXEL_SIZE * 3 + 4) / 5;
    out->cell_h = WUI_TK_FONT_DEFAULT_PIXEL_SIZE * 5 / 4;
    out->baseline = WUI_TK_FONT_DEFAULT_PIXEL_SIZE;
    out->pixel_size = WUI_TK_FONT_DEFAULT_PIXEL_SIZE;
    out->ink_rows = out->cell_h;
    return true;
}

static bool dw_cell_rasterize(wui_tk_cell_font_handle *face, uint32_t codepoint,
                              uint16_t style, uint8_t phase,
                              const wui_tk_cell_metrics *m, wui_tk_glyph *out) {
    (void)face;
    (void)codepoint;
    (void)style;
    (void)phase;
    (void)m;
    (void)out;
    return false;
}

static wui_tk_font_run_result dw_cell_shape_run(wui_tk_cell_font_handle *face,
                                                const wui_tk_font_window *w,
                                                const wui_tk_cell_metrics *m,
                                                wui_tk_glyph *cells) {
    (void)face;
    (void)w;
    (void)m;
    (void)cells;
    return WUI_TK_FONT_RUN_UNAVAILABLE;
}

const wui_tk_cell_font_backend wui_tk_cell_backend_dwrite = {
    .name = "directwrite",
    .init = dw_cell_init,
    .destroy = dw_cell_destroy,
    .thread_attach = NULL,
    .thread_detach = NULL,
    .open = dw_cell_open,
    .close = dw_cell_close,
    .measure = dw_cell_measure,
    .rasterize_glyph = dw_cell_rasterize,
    .scan_run = NULL,
    .shape_run = dw_cell_shape_run,
    .layout_face = NULL
};

void wui_tk_font_global_set_hint_style(wui_tk_font_session *session,
                                       wui_tk_font_hint_style style) {
    (void)session;
    (void)style;
}

void wui_tk_font_global_set_aa_mode(wui_tk_font_session *session,
                                    wui_tk_font_aa_mode aa) {
    (void)session;
    (void)aa;
}

char **wui_tk_font_list_families(wui_tk_font_session *session, size_t *count) {
    (void)session;
    if (count) {
        *count = 0u;
    }
    return NULL;
}

#endif
