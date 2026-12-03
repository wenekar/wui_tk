/* Platform backend interface for terminal cell-font rendering and run shaping. */

#ifndef WUI_TK_FONT_INTERNAL_BACKEND_H
#define WUI_TK_FONT_INTERNAL_BACKEND_H

#include "font/internal/cell_font.h"

#if !defined(WUI_TK_USE_DIRECTWRITE)
#  include <hb.h>
#else
typedef struct hb_face_t hb_face_t;
#endif

typedef struct wui_tk_cell_font_handle wui_tk_cell_font_handle;

typedef struct wui_tk_font_window {
    const uint32_t *cps;
    int len;
    int core;
    int core_len;
    uint32_t script;
    uint16_t style;
} wui_tk_font_window;

typedef struct wui_tk_cell_font_backend {
    const char *name;

    bool (*init)(wui_tk_font_session *session);
    void (*destroy)(wui_tk_font_session *session);
    bool (*thread_attach)(wui_tk_font_session *session);
    void (*thread_detach)(void);

    wui_tk_cell_font_handle *(*open)(wui_tk_font_session *session,
                                     const wui_tk_font_instance_desc *desc);
    void (*close)(wui_tk_cell_font_handle *face);
    bool (*measure)(wui_tk_cell_font_handle *face, wui_tk_cell_metrics *out);

    /* phase is the subpixel placement in quarter pixels [0, 3]. */
    bool (*rasterize_glyph)(wui_tk_cell_font_handle *face, uint32_t codepoint, uint16_t style,
                            uint8_t phase, const wui_tk_cell_metrics *m,
                            wui_tk_glyph *out);

    uint64_t (*scan_run)(wui_tk_font_session *session, const uint32_t *cps, int len,
                         uint16_t style, uint64_t *hash, int *dead_at);

    wui_tk_font_run_result (*shape_run)(wui_tk_cell_font_handle *face, const wui_tk_font_window *w,
                                        const wui_tk_cell_metrics *m, wui_tk_glyph *cells);

    hb_face_t *(*layout_face)(wui_tk_cell_font_handle *face, uint16_t style);

    /* Makes the families of the font file at path resolvable by family name for session.
     * NULL when the platform resolver cannot register a single file. */
    bool (*register_file)(wui_tk_font_session *session, const char *path);

    /* Registers the supported font files of the directory at path for session and reports
     * in changed whether the registration added faces. Returns WUI_TK_ERR_INVALID_ARG for a
     * null or empty path, WUI_TK_ERR_IO when the directory cannot be read or registration
     * fails, and WUI_TK_ERR_OUT_OF_MEMORY when allocation fails. Faces registered before an
     * error stay registered. NULL when the platform resolver cannot register a directory. */
    wui_tk_status (*register_dir)(wui_tk_font_session *session, const char *path, bool *changed);
} wui_tk_cell_font_backend;

#if defined(__APPLE__) && defined(WUI_TK_USE_CORETEXT)
extern const wui_tk_cell_font_backend wui_tk_cell_backend_coretext;
#  define WUI_TK_CELL_BACKEND (&wui_tk_cell_backend_coretext)
#elif defined(_WIN32) && defined(WUI_TK_USE_DIRECTWRITE)
extern const wui_tk_cell_font_backend wui_tk_cell_backend_dwrite;
#  define WUI_TK_CELL_BACKEND (&wui_tk_cell_backend_dwrite)
#else
extern const wui_tk_cell_font_backend wui_tk_cell_backend_freetype;
#  define WUI_TK_CELL_BACKEND (&wui_tk_cell_backend_freetype)
#endif

#endif /* WUI_TK_FONT_INTERNAL_BACKEND_H */
