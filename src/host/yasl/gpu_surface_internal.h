#ifndef WUI_TK_HOST_YASL_GPU_SURFACE_INTERNAL_H
#define WUI_TK_HOST_YASL_GPU_SURFACE_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "wui_tk/geom.h"
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"

struct yasl_surface;
void *wui_tk_yasl_vulkan_attachment_surface(void *attachment);

wui_tk_yasl_observer_box *wui_tk_yasl_observer_box_ref(
    wui_tk_yasl_observer_box *box);
void wui_tk_yasl_observer_box_unref(wui_tk_yasl_observer_box *box);
uint64_t wui_tk_yasl_observer_box_begin_present(
    wui_tk_yasl_observer_box *box);
void wui_tk_yasl_observer_box_on_presented(
    wui_tk_yasl_observer_box *box,
    const wui_tk_host_presentation *info);

/* Platform overlay sublayer for idle cursor blinking without frame redraws. */
bool wui_tk_yasl_gpu_cursor_supported(struct yasl_surface *s);
bool wui_tk_yasl_gpu_set_cursor(
    struct yasl_surface *s,
    bool active,
    bool visible,
    wui_tk_rect2i rect,
    uint32_t color,
    const uint32_t *pixels,
    uint64_t key);
bool wui_tk_yasl_gpu_set_cursor_visible(struct yasl_surface *s, bool visible);
void wui_tk_yasl_gpu_clear_cursor(struct yasl_surface *s);

#endif /* WUI_TK_HOST_YASL_GPU_SURFACE_INTERNAL_H */
