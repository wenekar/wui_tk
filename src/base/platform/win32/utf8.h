/* UTF-8 path and label conversion for Windows APIs. */

#ifndef WUI_TK_BASE_WIN32_UTF8_H
#define WUI_TK_BASE_WIN32_UTF8_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdlib.h>

static inline wchar_t *wui_tk_win32_wide(const char *utf8) {
    if (!utf8 || !utf8[0]) {
        return NULL;
    }
    int need = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (need <= 0) {
        return NULL;
    }
    wchar_t *out = (wchar_t *)malloc((size_t)need * sizeof(*out));
    if (!out) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, need) <= 0) {
        free(out);
        return NULL;
    }
    return out;
}

#endif /* WUI_TK_BASE_WIN32_UTF8_H */
