#include "platform/win32/window.h"
#include <errno.h>

void win32_frame_free(struct win32_surface *w)
{
    if (!w->canvas) return;
    if (w->original) SelectObject(w->canvas, w->original);
    if (w->bitmap) DeleteObject(w->bitmap);
    DeleteDC(w->canvas);
    w->canvas = NULL;
    w->bitmap = NULL;
    w->pixels = NULL;
    w->valid = false;
    w->extent = (struct yasl_private_vector2i){0};
}

static bool resize_frame(struct win32_surface *w, struct yasl_private_vector2i size)
{
    if (size.x <= 0 || size.y <= 0 || (uint64_t)size.x * size.y > INT32_MAX / 4) {
        errno = EOVERFLOW;
        return false;
    }
    /* A top-down DIB has exactly the byte order and stride of the CPU renderer.
     * Drawing directly into it also leaves a backing store for WM_PAINT. */
    BITMAPINFO info = {.bmiHeader = {
        .biSize = sizeof(BITMAPINFOHEADER), .biWidth = size.x, .biHeight = -size.y,
        .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB}};
    if (!w->canvas) w->canvas = CreateCompatibleDC(NULL);
    void *pixels = NULL;
    HBITMAP bitmap = w->canvas
        ? CreateDIBSection(w->canvas, &info, DIB_RGB_COLORS, &pixels, NULL, 0) : NULL;
    HGDIOBJ previous = bitmap ? SelectObject(w->canvas, bitmap) : NULL;
    if (!previous) {
        if (bitmap) DeleteObject(bitmap);
        errno = ENOMEM;
        return false;
    }
    if (!w->original) w->original = previous;
    if (w->bitmap) DeleteObject(w->bitmap);
    w->bitmap = bitmap;
    w->pixels = pixels;
    w->extent = size;
    w->valid = false;
    return true;
}

bool win32_frame_acquire(struct yasl_surface *s, struct yasl_private_framebuffer *out)
{
    struct win32_surface *w = (struct win32_surface *)s;
    if ((s->size.x != w->extent.x || s->size.y != w->extent.y) && !resize_frame(w, s->size))
        return false;
    if (w->valid) GdiFlush();
    *out = (struct yasl_private_framebuffer){
        .generation = yasl_private_frame_begin(s), .pixels = w->pixels,
        .size = w->extent, .stride_bytes = w->extent.x * 4, .preserved = w->valid};
    return true;
}

void win32_frame_discard(struct yasl_surface *s)
{
    ((struct win32_surface *)s)->valid = false;
}

bool win32_frame_commit(struct yasl_surface *s, const struct yasl_private_framebuffer *fb,
                        const struct yasl_private_damage_list *damage)
{
    struct win32_surface *w = (struct win32_surface *)s;
    if (fb->size.x != s->size.x || fb->size.y != s->size.y) {
        w->valid = false;
        errno = ESTALE;
        return false;
    }
    if (w->valid && damage->n == 0) return true;
    if (s->popup) {
        /* The DIB already holds premultiplied BGRA. BitBlt would discard the
         * alpha in rounded corners and shadows. */
        POINT origin = {0};
        SIZE size = {fb->size.x, fb->size.y};
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        w->valid = UpdateLayeredWindow(w->hwnd, NULL, NULL, &size, w->canvas,
                                       &origin, 0, &blend, ULW_ALPHA) != FALSE;
        return w->valid;
    }
    HDC dc = GetDC(w->hwnd);
    bool ok = dc != NULL;
    if (ok && (damage->n < 0 || !w->valid)) {
        ok = BitBlt(dc, 0, 0, s->size.x, s->size.y, w->canvas, 0, 0, SRCCOPY) != FALSE;
    } else {
        for (int i = 0; ok && i < damage->n; i++) {
            struct yasl_private_rect2i r = damage->rects[i];
            ok = BitBlt(dc, r.x, r.y, r.width, r.height, w->canvas, r.x, r.y, SRCCOPY) != FALSE;
        }
    }
    if (dc) ReleaseDC(w->hwnd, dc);
    w->valid = ok;
    return ok;
}

bool win32_read_pixels(struct yasl_surface *s, uint32_t *out, size_t capacity,
                       struct yasl_private_vector2i *size)
{
    struct win32_surface *w = (struct win32_surface *)s;
    return w->valid && !s->cpu_acquired &&
           yasl_private_copy_frame(w->pixels, w->extent, out, capacity, size);
}

void win32_paint(struct win32_surface *w)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w->hwnd, &ps);
    RECT r = ps.rcPaint;
    struct yasl_surface *s = &w->base;
    /* Windows retains the last layered image across WM_PAINT. */
    bool restored = w->valid && !s->cpu_acquired &&
        r.right <= w->extent.x && r.bottom <= w->extent.y &&
        (s->popup || BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top,
                            w->canvas, r.left, r.top, SRCCOPY));
    EndPaint(w->hwnd, &ps);
    if (!restored && s->id && !s->cpu_acquired)
        yasl_private_surface_notify_refresh(s);
}
