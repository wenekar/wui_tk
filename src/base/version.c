/* Version string and status string implementations for wui_tk. */

#include "wui_tk/types.h"
#include "wui_tk/version.h"

#define WUI_TK_STRINGIFY_INNER(x) #x
#define WUI_TK_STRINGIFY(x) WUI_TK_STRINGIFY_INNER(x)

const char *wui_tk_version_string(void) {
    return WUI_TK_STRINGIFY(WUI_TK_VERSION_MAJOR) "."
           WUI_TK_STRINGIFY(WUI_TK_VERSION_MINOR) "."
           WUI_TK_STRINGIFY(WUI_TK_VERSION_PATCH);
}

const char *wui_tk_status_string(wui_tk_status status) {
    switch (status) {
        case WUI_TK_OK:
            return "ok";
        case WUI_TK_ERR_INVALID_ARG:
            return "invalid argument";
        case WUI_TK_ERR_OUT_OF_MEMORY:
            return "out of memory";
        case WUI_TK_ERR_OVERFLOW:
            return "overflow";
        case WUI_TK_ERR_NOT_FOUND:
            return "not found";
        case WUI_TK_ERR_VALIDATION:
            return "validation failed";
        case WUI_TK_ERR_IO:
            return "i/o error";
        case WUI_TK_ERR_UNSUPPORTED:
            return "unsupported";
    }
    return "unknown status";
}
