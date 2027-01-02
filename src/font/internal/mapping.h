/* Shared POSIX storage for regular font files. */

#ifndef WUI_TK_FONT_INTERNAL_MAPPING_H
#define WUI_TK_FONT_INTERNAL_MAPPING_H

#include "font/internal.h"

#include <sys/stat.h>

/* Returns true if blob refers to the regular file version described by st. */
bool wui_tk_font_mapping_matches(const wui_tk_font_blob *blob, const struct stat *st);

/* Acquires the bytes of the open regular file described by st for an empty blob.
 * The caller retains fd. Returns WUI_TK_ERR_IO on a short read or a detected file
 * change and WUI_TK_ERR_OUT_OF_MEMORY on allocation failure. */
wui_tk_status wui_tk_font_mapping_acquire(int fd, const struct stat *st, wui_tk_font_blob *blob);

/* Releases a blob's reference. The final release frees the shared bytes. */
void wui_tk_font_mapping_release(struct wui_tk_font_mapping *mapping);

#endif
