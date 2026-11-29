/* Internal dynamic buffer growth helper adapted from wsap-framework. */

#ifndef WUI_TK_BASE_GROW_H
#define WUI_TK_BASE_GROW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Expands buffer *buf to hold at least need elements of elem bytes and updates *cap.
 * Returns false when allocation fails or capacity overflows uint32_t / size_t. */
static inline bool wui_tk_grow(void *buf, uint32_t *cap, uint32_t need, size_t elem) {
    if (need <= *cap) {
        return true;
    }
    if (elem == 0) {
        return false;
    }
    uint32_t n = *cap > 0 ? *cap : 8u;
    while (n < need) {
        if (n > UINT32_MAX / 2u) {
            n = need;
            break;
        }
        n *= 2u;
    }
    if ((size_t)n > SIZE_MAX / elem) {
        return false;
    }
    void *old = NULL;
    memcpy(&old, buf, sizeof(old));
    void *grown = realloc(old, (size_t)n * elem);
    if (!grown) {
        return false;
    }
    memcpy(buf, &grown, sizeof(grown));
    *cap = n;
    return true;
}

#define WUI_TK_GROW(arr, cap, need) \
    wui_tk_grow(&(arr), &(cap), (need), sizeof(*(arr)))

#endif /* WUI_TK_BASE_GROW_H */
