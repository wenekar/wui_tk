/* Shared validation and entry point for wui_tk_file_dialog_show(). */

#include "base/file_dialog_internal.h"

wui_tk_status wui_tk_file_dialog_validate(const wui_tk_file_dialog_request *request) {
    if (!request || !request->done) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if ((unsigned)request->kind > (unsigned)WUI_TK_FILE_DIALOG_OPEN_FOLDER) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if ((request->flags & ~(uint32_t)WUI_TK_FILE_DIALOG_MULTIPLE) != 0u) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (request->kind == WUI_TK_FILE_DIALOG_SAVE &&
        (request->flags & WUI_TK_FILE_DIALOG_MULTIPLE) != 0u) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if ((unsigned)request->parent.kind > (unsigned)WUI_TK_NATIVE_WINDOW_HWND) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (request->filter_count > 0u && !request->filters) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_file_dialog_show(const wui_tk_file_dialog_request *request) {
    wui_tk_status st = wui_tk_file_dialog_validate(request);
    if (st != WUI_TK_OK) {
        return st;
    }
    return wui_tk_file_dialog_platform_show(request);
}
