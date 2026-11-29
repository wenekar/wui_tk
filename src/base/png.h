/* Internal uncompressed PNG writer adapted from wsap-framework. */

#ifndef WUI_TK_BASE_PNG_H
#define WUI_TK_BASE_PNG_H

#include "wui_tk/geom.h"

#include <stdbool.h>
#include <stdint.h>

/* Writes an XRGB8888 (0xXXRRGGBB) pixel buffer as an RGB PNG file at path.
 * Returns true on success or false on invalid arguments or I/O failure. */
bool wui_tk_png_write_xrgb(const char *path, const uint32_t *px,
                           wui_tk_vec2i size, int32_t stride_pixels);

/* Writes a straight-alpha RGBA8 byte buffer as an RGBA PNG file at path.
 * Returns true on success or false on invalid arguments or I/O failure. */
bool wui_tk_png_write_rgba8(const char *path, const uint8_t *rgba,
                            wui_tk_vec2i size, int32_t stride_bytes);

#endif /* WUI_TK_BASE_PNG_H */
