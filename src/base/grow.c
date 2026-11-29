/* Dynamic buffer growth helpers for wui_tk. */

#include "wui_tk/types.h"

#include <stdlib.h>
#include <string.h>

bool wui_tk_grow(void *buf, uint32_t *cap, uint32_t need, size_t elem) {
    if (!buf || !cap) {
        return false;
    }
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

bool wui_tk_grow_i32(void *buf, int *cap, int need, size_t elem) {
    if (!buf || !cap) {
        return false;
    }
    if (need <= *cap) {
        return true;
    }
    if (need < 0 || elem == 0) {
        return false;
    }
    int n = *cap > 0 ? *cap : 8;
    while (n < need) {
        if (n > INT32_MAX / 2) {
            return false;
        }
        n *= 2;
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
