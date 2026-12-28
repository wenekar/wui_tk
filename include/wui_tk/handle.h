/* Generational image handles with zero-initialized nil sentinels. */

#ifndef WUI_TK_HANDLE_H
#define WUI_TK_HANDLE_H

#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Generational handle identifying a texture or image slot.
 * Zero-initialized {0, 0} is the invalid/fallback nil sentinel. */
typedef struct wui_tk_image_handle {
    uint32_t index;
    uint32_t generation;
} wui_tk_image_handle;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_image_handle) == 8, "wui_tk_image_handle must be 8 bytes");

/* Returns the nil image handle {0, 0}. */
static inline wui_tk_image_handle wui_tk_image_handle_nil(void) {
    wui_tk_image_handle h;
    h.index = 0u;
    h.generation = 0u;
    return h;
}

/* Returns true when h is the nil image sentinel (index == 0 or generation == 0). */
static inline bool wui_tk_image_handle_is_nil(wui_tk_image_handle h) {
    return h.index == 0u || h.generation == 0u;
}

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_HANDLE_H */
