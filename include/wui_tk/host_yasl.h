/* Optional YASL native window host adapter bridging wui_tk_view and wui_tk_surface. */

#ifndef WUI_TK_HOST_YASL_H
#define WUI_TK_HOST_YASL_H

#include "wui_tk/geom.h"
#include "wui_tk/palette.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"
#include "wui_tk/view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Options configuring a standalone YASL window running a retained wui_tk_widget tree.
 * Zero-initialized {0} uses default size (800x600) and dark palette. */
typedef struct wui_tk_yasl_window_spec {
    struct wui_tk_widget *root;
    wui_tk_str title;
    wui_tk_vec2i size;
    const wui_tk_palette *palette;
    const wui_tk_metrics *metrics;
    const wui_tk_css_sheet *sheet;
    uint32_t flags;
    uint32_t reserved;
} wui_tk_yasl_window_spec;

#ifdef WUI_TK_ENABLE_YASL
struct yasl_event;
struct yasl_surface;

/* Opens a YASL desktop window, mounts spec->root on a wui_tk_surface, and runs the event loop
 * until close or quit. Returns WUI_TK_OK on normal exit or an error status on setup failure. */
WUI_TK_EXPORT wui_tk_status wui_tk_host_yasl_run_window(const wui_tk_yasl_window_spec *spec);

/* Translates a yasl_event into a wui_tk_ui_event; returns true when translated. */
WUI_TK_EXPORT bool wui_tk_host_yasl_translate_event(
    const struct yasl_event *event,
    uint64_t time_ms,
    wui_tk_ui_event *out_event);
#else
/* Returns WUI_TK_ERR_UNSUPPORTED when built without WUI_TK_ENABLE_YASL. */
WUI_TK_EXPORT wui_tk_status wui_tk_host_yasl_run_window(const wui_tk_yasl_window_spec *spec);
#endif

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HOST_YASL_H */
