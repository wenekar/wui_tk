#ifndef YASL_COCOA_CPU_ROWS_H
#define YASL_COCOA_CPU_ROWS_H

#include <stddef.h>
#include <string.h>
#include <IOSurface/IOSurface.h>

static inline size_t cocoa_cpu_row_stride(size_t packed)
{
    return IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, packed);
}

static inline void cocoa_cpu_copy_rows(
    void *out, size_t out_stride, const void *pixels, size_t stride,
    size_t rows, size_t packed)
{
    if (out_stride == packed && stride == packed) {
        memcpy(out, pixels, rows * packed);
        return;
    }
    char *dst = out;
    const char *src = pixels;
    for (size_t y = 0; y < rows; y++)
        memcpy(dst + y * out_stride, src + y * stride, packed);
}

#endif
