/* Private validation and platform dispatch declarations for file dialogs. */

#ifndef WUI_TK_BASE_FILE_DIALOG_INTERNAL_H
#define WUI_TK_BASE_FILE_DIALOG_INTERNAL_H

#include "wui_tk/file_dialog.h"

wui_tk_status wui_tk_file_dialog_validate(const wui_tk_file_dialog_request *request);
wui_tk_status wui_tk_file_dialog_platform_show(const wui_tk_file_dialog_request *request);

#endif /* WUI_TK_BASE_FILE_DIALOG_INTERNAL_H */
