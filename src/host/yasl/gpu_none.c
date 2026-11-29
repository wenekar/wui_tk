#include "host/yasl/gpu_surface_internal.h"

#include <errno.h>
#include <stddef.h>

/*
 * The GPU surface of a build with no GPU. It attaches no layer, so the surface
 * draws on the CPU.
 */

void *wui_tk_yasl_gpu_attach(struct yasl_surface *s, void *device)
{
    (void)s;
    (void)device;
    errno = ENOTSUP;
    return NULL;
}

void wui_tk_yasl_gpu_detach(void *layer, struct yasl_surface *s)
{
    (void)layer;
    (void)s;
}

bool wui_tk_yasl_gpu_draw(
    void *layer,
    struct yasl_surface *s,
    wui_tk_yasl_gpu_watch watch,
    bool transaction,
    wui_tk_yasl_gpu_draw_fn draw,
    void *ud)
{
    (void)layer;
    (void)s;
    (void)watch;
    (void)transaction;
    (void)draw;
    (void)ud;
    return false;
}

bool wui_tk_yasl_gpu_cursor_supported(struct yasl_surface *s)
{
    (void)s;
    return false;
}

bool wui_tk_yasl_gpu_set_cursor(
    struct yasl_surface *s,
    bool active,
    bool visible,
    wui_tk_rect2i rect,
    uint32_t color,
    const uint32_t *pixels,
    uint64_t key)
{
    (void)s;
    (void)active;
    (void)visible;
    (void)rect;
    (void)color;
    (void)pixels;
    (void)key;
    return false;
}

bool wui_tk_yasl_gpu_set_cursor_visible(struct yasl_surface *s, bool visible)
{
    (void)s;
    (void)visible;
    return false;
}

void wui_tk_yasl_gpu_clear_cursor(struct yasl_surface *s)
{
    (void)s;
}
