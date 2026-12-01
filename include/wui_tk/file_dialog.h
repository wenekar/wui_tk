/* Cross-platform native file and folder picker dialog API. */

#ifndef WUI_TK_FILE_DIALOG_H
#define WUI_TK_FILE_DIALOG_H

#include "wui_tk/types.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Dialog operation mode for wui_tk_file_dialog_show(). */
typedef enum wui_tk_file_dialog_kind {
    WUI_TK_FILE_DIALOG_OPEN = 0,
    WUI_TK_FILE_DIALOG_SAVE = 1,
    WUI_TK_FILE_DIALOG_OPEN_FOLDER = 2
} wui_tk_file_dialog_kind;

/* Option bit flags for wui_tk_file_dialog_request. */
typedef enum wui_tk_file_dialog_flag {
    /* Allows selecting multiple files or folders in OPEN and OPEN_FOLDER dialogs.
     * Rejected with WUI_TK_ERR_INVALID_ARG when combined with WUI_TK_FILE_DIALOG_SAVE. */
    WUI_TK_FILE_DIALOG_MULTIPLE = 1u << 0
} wui_tk_file_dialog_flag;

/* Platform window handle kind used to attach a file dialog to a parent window. */
typedef enum wui_tk_native_window_kind {
    WUI_TK_NATIVE_WINDOW_NONE = 0,
    WUI_TK_NATIVE_WINDOW_X11 = 1,
    WUI_TK_NATIVE_WINDOW_WAYLAND = 2,
    WUI_TK_NATIVE_WINDOW_NSWINDOW = 3,
    WUI_TK_NATIVE_WINDOW_HWND = 4
} wui_tk_native_window_kind;

/* Borrowed native parent window handle for modal dialog attachment.
 * Zero-initialized {0} opens an unparented dialog. */
typedef struct wui_tk_native_window {
    wui_tk_native_window_kind kind;
    /* Borrowed platform handle: NSWindow * for WUI_TK_NATIVE_WINDOW_NSWINDOW,
     * HWND for WUI_TK_NATIVE_WINDOW_HWND, or a NUL-terminated xdg_foreign
     * exported handle string for WUI_TK_NATIVE_WINDOW_WAYLAND. Ignored for
     * NONE and X11. */
    const void *ptr;
    /* X11 Window ID for WUI_TK_NATIVE_WINDOW_X11; ignored for other kinds. */
    uint64_t handle;
} wui_tk_native_window;

/* File type filter entry for wui_tk_file_dialog_request. */
typedef struct wui_tk_file_filter {
    /* Optional UTF-8 display label shown in the filter list (e.g. "Text files"). */
    const char *name;
    /* Semicolon-separated glob patterns (e.g. "*.txt;*.md" or "*"). */
    const char *patterns;
} wui_tk_file_filter;

/* Completion outcome delivered to wui_tk_file_dialog_done_fn. */
typedef struct wui_tk_file_dialog_result {
    /* Completion status: WUI_TK_OK on confirmation, WUI_TK_ERR_NOT_FOUND when
     * the user cancels the dialog, or an error status on platform failure. */
    wui_tk_status status;
    /* Borrowed array of count NUL-terminated UTF-8 filesystem paths, valid until
     * the completion callback returns. NULL when count is 0. */
    const char *const *paths;
    /* Number of filesystem paths in paths; zero unless status is WUI_TK_OK. */
    size_t count;
} wui_tk_file_dialog_result;

/* Completion callback invoked once after wui_tk_file_dialog_show() returns WUI_TK_OK.
 * On macOS the callback runs on the main thread; on Linux and Windows it runs on
 * a background worker thread, so callers must copy result->paths and marshal UI
 * updates onto their UI thread. */
typedef void (*wui_tk_file_dialog_done_fn)(
    void *userdata,
    const wui_tk_file_dialog_result *result);

/* Configuration for wui_tk_file_dialog_show().
 * wui_tk copies all referenced strings and filter entries before returning, so
 * the caller does not need to keep the request alive after the call returns. */
typedef struct wui_tk_file_dialog_request {
    wui_tk_file_dialog_kind kind;
    /* Combination of wui_tk_file_dialog_flag bits, or 0. */
    uint32_t flags;
    /* Optional borrowed parent window; must remain valid while the dialog runs. */
    wui_tk_native_window parent;
    /* Optional UTF-8 dialog title; NULL selects the platform default. */
    const char *title;
    /* Optional UTF-8 confirm button label; NULL selects the platform default. */
    const char *accept_label;
    /* Optional UTF-8 initial directory path; NULL uses the platform default. */
    const char *default_dir;
    /* Optional UTF-8 suggested filename for WUI_TK_FILE_DIALOG_SAVE; ignored
     * for OPEN and OPEN_FOLDER. */
    const char *default_name;
    /* Optional array of filter_count file filters; ignored for OPEN_FOLDER. */
    const wui_tk_file_filter *filters;
    /* Number of entries in filters; must be 0 when filters is NULL. */
    size_t filter_count;
    /* Required completion callback invoked once when the dialog finishes. */
    wui_tk_file_dialog_done_fn done;
    /* Opaque pointer forwarded unchanged to done. */
    void *userdata;
} wui_tk_file_dialog_request;

/* Opens a platform-native file or folder picker asynchronously.
 * Uses xdg-desktop-portal (org.freedesktop.portal.FileChooser) on Linux,
 * NSOpenPanel or NSSavePanel on macOS, and the COM Common Item Dialog on Windows.
 *
 * When this function returns WUI_TK_OK, request->done is guaranteed to run
 * once with the dialog result. When this function returns any error status,
 * request->done is never invoked.
 *
 * Errors:
 *   WUI_TK_ERR_INVALID_ARG when request or request->done is NULL, kind or
 *     parent.kind is out of range, unknown flags are set, MULTIPLE is set on
 *     SAVE, or filter_count is nonzero while filters is NULL
 *   WUI_TK_ERR_UNSUPPORTED when the platform file picker service is unavailable
 *     (for example, no D-Bus session or xdg-desktop-portal on Linux)
 *   WUI_TK_ERR_OUT_OF_MEMORY when staging request state fails
 *   WUI_TK_ERR_IO when starting the platform dialog or waiter thread fails */
WUI_TK_EXPORT wui_tk_status wui_tk_file_dialog_show(
    const wui_tk_file_dialog_request *request);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_FILE_DIALOG_H */
