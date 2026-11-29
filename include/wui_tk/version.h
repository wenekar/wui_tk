/* Public version macros and runtime version query for wui_tk. */

#ifndef WUI_TK_VERSION_H
#define WUI_TK_VERSION_H

#include "wui_tk/types.h"

/* Major semantic version number. */
#define WUI_TK_VERSION_MAJOR 0

/* Minor semantic version number. */
#define WUI_TK_VERSION_MINOR 0

/* Patch semantic version number. */
#define WUI_TK_VERSION_PATCH 3

/* Static semantic version string literal. */
#define WUI_TK_VERSION_STRING "0.0.3"

/* Public C ABI and API revision counter. */
#define WUI_TK_API_VERSION 1u

#ifdef __cplusplus
extern "C" {
#endif

/* Returns the library semantic version as a static null-terminated ASCII string.
 * The returned string has static storage duration and must not be freed or modified. */
WUI_TK_EXPORT const char *wui_tk_version_string(void);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_VERSION_H */
