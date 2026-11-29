/* Minimal stored-deflate PNG encoder and file writer. */

#ifndef WUI_TK_PNG_H
#define WUI_TK_PNG_H

#include "wui_tk/geom.h"
#include "wui_tk/types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Streaming output callback invoked sequentially with PNG file bytes.
 * Returns true to continue encoding or false to abort with failure. */
typedef bool (*wui_tk_png_write_fn)(void *userdata, const void *bytes, size_t size);

/* Writes an XRGB8888 (0xXXRRGGBB) pixel buffer as a 24-bit RGB PNG file at path.
 * Returns true on success or false on invalid arguments or I/O failure. */
WUI_TK_EXPORT bool wui_tk_png_write_xrgb(
    const char *path,
    const uint32_t *px,
    wui_tk_vec2i size,
    int32_t stride_pixels);

/* Writes a straight-alpha RGBA8 byte buffer as a 32-bit RGBA PNG file at path.
 * Returns true on success or false on invalid arguments or I/O failure. */
WUI_TK_EXPORT bool wui_tk_png_write_rgba8(
    const char *path,
    const uint8_t *rgba,
    wui_tk_vec2i size,
    int32_t stride_bytes);

/* Encodes a straight-alpha RGBA8 byte buffer into PNG chunks streamed via write_fn.
 * Returns true when all chunks are emitted successfully, or false on invalid arguments
 * or callback failure. */
WUI_TK_EXPORT bool wui_tk_png_encode_rgba8(
    const uint8_t *rgba,
    wui_tk_vec2i size,
    int32_t stride_bytes,
    wui_tk_png_write_fn write_fn,
    void *userdata);

/* Encodes a straight-alpha RGBA8 byte buffer into a heap-allocated PNG byte buffer.
 * Caller owns *out_bytes and must release the allocation with free(). */
WUI_TK_EXPORT bool wui_tk_png_encode_rgba8_alloc(
    const uint8_t *rgba,
    wui_tk_vec2i size,
    int32_t stride_bytes,
    uint8_t **out_bytes,
    size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_PNG_H */
