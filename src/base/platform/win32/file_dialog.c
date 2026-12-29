/* Windows COM Common Item Dialog (IFileOpenDialog / IFileSaveDialog) backend. */

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <process.h>
#include <shobjidl.h>

#include "base/file_dialog_internal.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct win32_filter_copy {
    wchar_t *name;
    wchar_t *spec;
} win32_filter_copy;

typedef HRESULT (WINAPI *pfn_co_initialize_ex)(LPVOID pvReserved, DWORD dwCoInit);
typedef HRESULT (WINAPI *pfn_co_create_instance)(
    REFCLSID rclsid, LPUNKNOWN pUnkOuter, DWORD dwClsContext, REFIID riid, LPVOID *ppv);
typedef void (WINAPI *pfn_co_task_mem_free)(LPVOID pv);
typedef void (WINAPI *pfn_co_uninitialize)(void);
typedef HRESULT (WINAPI *pfn_sh_create_item_from_parsing_name)(
    PCWSTR pszPath, IBindCtx *pbc, REFIID riid, void **ppv);

typedef struct win32_com_api {
    HMODULE ole32;
    HMODULE shell32;
    pfn_co_initialize_ex co_initialize_ex;
    pfn_co_create_instance co_create_instance;
    pfn_co_task_mem_free co_task_mem_free;
    pfn_co_uninitialize co_uninitialize;
    pfn_sh_create_item_from_parsing_name sh_create_item_from_parsing_name;
    bool ready;
} win32_com_api;

static INIT_ONCE g_com_once = INIT_ONCE_STATIC_INIT;
static win32_com_api g_com_api;

static bool win32_load_proc(HMODULE mod, const char *name, void *out_fn) {
    FARPROC proc = GetProcAddress(mod, name);
    if (!proc) {
        return false;
    }
    memcpy(out_fn, &proc, sizeof(proc));
    return true;
}

static BOOL CALLBACK win32_com_init_once(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once;
    (void)param;
    (void)context;
    /* Load ole32.dll and shell32.dll lazily on first dialog request so processes
     * that never open a file chooser do not map COM or Shell DLLs at startup. */
    HMODULE ole32 = LoadLibraryW(L"ole32.dll");
    if (!ole32) {
        return TRUE;
    }
    bool ok = win32_load_proc(ole32, "CoInitializeEx", &g_com_api.co_initialize_ex) &&
              win32_load_proc(ole32, "CoCreateInstance", &g_com_api.co_create_instance) &&
              win32_load_proc(ole32, "CoTaskMemFree", &g_com_api.co_task_mem_free) &&
              win32_load_proc(ole32, "CoUninitialize", &g_com_api.co_uninitialize);
    if (!ok) {
        FreeLibrary(ole32);
        memset(&g_com_api, 0, sizeof(g_com_api));
        return TRUE;
    }
    g_com_api.ole32 = ole32;
    HMODULE shell32 = LoadLibraryW(L"shell32.dll");
    if (shell32) {
        if (win32_load_proc(shell32, "SHCreateItemFromParsingName",
                            &g_com_api.sh_create_item_from_parsing_name)) {
            g_com_api.shell32 = shell32;
        } else {
            FreeLibrary(shell32);
        }
    }
    g_com_api.ready = true;
    return TRUE;
}

static const win32_com_api *win32_com_get(void) {
    InitOnceExecuteOnce(&g_com_once, win32_com_init_once, NULL, NULL);
    return g_com_api.ready ? &g_com_api : NULL;
}

typedef struct win32_dialog_ctx {
    wui_tk_file_dialog_kind kind;
    uint32_t flags;
    HWND owner;
    wchar_t *title;
    wchar_t *accept_label;
    wchar_t *default_dir;
    wchar_t *default_name;
    wchar_t *default_ext;
    win32_filter_copy *filters;
    size_t filter_count;
    wui_tk_file_dialog_done_fn done;
    void *userdata;
} win32_dialog_ctx;

static wchar_t *utf8_to_wide(const char *utf8) {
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

static char *wide_to_utf8(const wchar_t *wide) {
    if (!wide || !wide[0]) {
        return NULL;
    }
    int need = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    if (need <= 0) {
        return NULL;
    }
    char *out = (char *)malloc((size_t)need);
    if (!out) {
        return NULL;
    }
    if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, need, NULL, NULL) <= 0) {
        free(out);
        return NULL;
    }
    return out;
}

/* Normalizes a semicolon-separated glob list for COMDLG_FILTERSPEC ("*" -> "*.*")
 * and optionally extracts the first concrete extension for SetDefaultExtension. */
static char *normalize_win32_spec(const char *patterns, char **first_ext) {
    if (!patterns || !patterns[0]) {
        return NULL;
    }
    size_t plen = strlen(patterns);
    if (plen > (SIZE_MAX - 8u) / 3u) {
        return NULL;
    }
    size_t cap = plen * 3u + 8u;
    char *buf = (char *)malloc(cap);
    if (!buf) {
        return NULL;
    }
    size_t used = 0u;
    const char *p = patterns;
    while (*p) {
        while (*p == ';' || isspace((unsigned char)*p)) {
            p++;
        }
        if (!*p) {
            break;
        }
        const char *start = p;
        while (*p && *p != ';') {
            p++;
        }
        const char *end = p;
        while (end > start && isspace((unsigned char)end[-1])) {
            end--;
        }
        size_t len = (size_t)(end - start);
        if (len == 0u) {
            continue;
        }
        const char *emit = start;
        size_t emit_len = len;
        if (len == 1u && start[0] == '*') {
            emit = "*.*";
            emit_len = 3u;
        } else if (first_ext && !*first_ext && len > 2u &&
                   start[0] == '*' && start[1] == '.') {
            bool simple = true;
            for (size_t i = 2u; i < len; i++) {
                if (start[i] == '*' || start[i] == '?' || start[i] == '/' || start[i] == '\\') {
                    simple = false;
                    break;
                }
            }
            if (simple) {
                char *ext = (char *)malloc(len - 1u);
                if (ext) {
                    memcpy(ext, start + 2u, len - 2u);
                    ext[len - 2u] = '\0';
                    *first_ext = ext;
                }
            }
        }
        if (used + emit_len + 2u > cap) {
            break;
        }
        if (used > 0u) {
            buf[used++] = ';';
        }
        memcpy(buf + used, emit, emit_len);
        used += emit_len;
    }
    if (used == 0u) {
        free(buf);
        return NULL;
    }
    buf[used] = '\0';
    return buf;
}

static void win32_ctx_free(win32_dialog_ctx *ctx) {
    if (!ctx) {
        return;
    }
    free(ctx->title);
    free(ctx->accept_label);
    free(ctx->default_dir);
    free(ctx->default_name);
    free(ctx->default_ext);
    if (ctx->filters) {
        for (size_t i = 0; i < ctx->filter_count; i++) {
            free(ctx->filters[i].name);
            free(ctx->filters[i].spec);
        }
        free(ctx->filters);
    }
    free(ctx);
}

static void free_paths(char **paths, size_t count) {
    if (!paths) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        free(paths[i]);
    }
    free(paths);
}

static void apply_common_options(
    IFileDialog *dlg,
    const win32_dialog_ctx *ctx,
    const win32_com_api *com) {
    if (ctx->title) {
        IFileDialog_SetTitle(dlg, ctx->title);
    }
    if (ctx->accept_label) {
        IFileDialog_SetOkButtonLabel(dlg, ctx->accept_label);
    }
    if (ctx->default_dir && com->sh_create_item_from_parsing_name) {
        IShellItem *folder = NULL;
        if (SUCCEEDED(com->sh_create_item_from_parsing_name(
                ctx->default_dir, NULL, &IID_IShellItem, (void **)&folder)) &&
            folder) {
            IFileDialog_SetFolder(dlg, folder);
            IShellItem_Release(folder);
        }
    }
    if (ctx->kind != WUI_TK_FILE_DIALOG_OPEN_FOLDER && ctx->filter_count > 0u) {
        COMDLG_FILTERSPEC *specs = (COMDLG_FILTERSPEC *)calloc(
            ctx->filter_count, sizeof(*specs));
        if (specs) {
            UINT n = 0u;
            for (size_t i = 0; i < ctx->filter_count; i++) {
                if (ctx->filters[i].name && ctx->filters[i].spec) {
                    specs[n].pszName = ctx->filters[i].name;
                    specs[n].pszSpec = ctx->filters[i].spec;
                    n++;
                }
            }
            if (n > 0u) {
                IFileDialog_SetFileTypes(dlg, n, specs);
                IFileDialog_SetFileTypeIndex(dlg, 1u);
            }
            free(specs);
        }
    }
}

static unsigned __stdcall dialog_thread(void *arg) {
    win32_dialog_ctx *ctx = (win32_dialog_ctx *)arg;
    const win32_com_api *com = win32_com_get();
    HRESULT co_hr = com
        ? com->co_initialize_ex(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)
        : E_FAIL;
    bool should_uninit = com != NULL && SUCCEEDED(co_hr);

    wui_tk_status status = WUI_TK_ERR_IO;
    char **paths = NULL;
    size_t count = 0u;

    if (com && (SUCCEEDED(co_hr) || co_hr == RPC_E_CHANGED_MODE)) {
        if (ctx->kind == WUI_TK_FILE_DIALOG_SAVE) {
            IFileSaveDialog *dlg = NULL;
            HRESULT hr = com->co_create_instance(
                &CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER,
                &IID_IFileSaveDialog, (void **)&dlg);
            if (SUCCEEDED(hr) && dlg) {
                DWORD opts = 0;
                IFileSaveDialog_GetOptions(dlg, &opts);
                opts |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR |
                        FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST;
                IFileSaveDialog_SetOptions(dlg, opts);
                apply_common_options((IFileDialog *)dlg, ctx, com);
                if (ctx->default_name) {
                    IFileSaveDialog_SetFileName(dlg, ctx->default_name);
                }
                if (ctx->default_ext) {
                    IFileSaveDialog_SetDefaultExtension(dlg, ctx->default_ext);
                }
                hr = IFileSaveDialog_Show(dlg, ctx->owner);
                if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                    status = WUI_TK_ERR_NOT_FOUND;
                } else if (SUCCEEDED(hr)) {
                    IShellItem *item = NULL;
                    if (SUCCEEDED(IFileSaveDialog_GetResult(dlg, &item)) && item) {
                        PWSTR wpath = NULL;
                        if (SUCCEEDED(IShellItem_GetDisplayName(
                                item, SIGDN_FILESYSPATH, &wpath)) && wpath) {
                            char *utf8 = wide_to_utf8(wpath);
                            com->co_task_mem_free(wpath);
                            if (utf8) {
                                paths = (char **)malloc(sizeof(*paths));
                                if (paths) {
                                    paths[0] = utf8;
                                    count = 1u;
                                    status = WUI_TK_OK;
                                } else {
                                    free(utf8);
                                    status = WUI_TK_ERR_OUT_OF_MEMORY;
                                }
                            }
                        }
                        IShellItem_Release(item);
                    }
                }
                IFileSaveDialog_Release(dlg);
            }
        } else {
            IFileOpenDialog *dlg = NULL;
            HRESULT hr = com->co_create_instance(
                &CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                &IID_IFileOpenDialog, (void **)&dlg);
            if (SUCCEEDED(hr) && dlg) {
                DWORD opts = 0;
                IFileOpenDialog_GetOptions(dlg, &opts);
                opts |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST;
                if (ctx->kind == WUI_TK_FILE_DIALOG_OPEN_FOLDER) {
                    opts |= FOS_PICKFOLDERS;
                } else {
                    opts |= FOS_FILEMUSTEXIST;
                }
                if ((ctx->flags & WUI_TK_FILE_DIALOG_MULTIPLE) != 0u) {
                    opts |= FOS_ALLOWMULTISELECT;
                }
                IFileOpenDialog_SetOptions(dlg, opts);
                apply_common_options((IFileDialog *)dlg, ctx, com);
                hr = IFileOpenDialog_Show(dlg, ctx->owner);
                if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                    status = WUI_TK_ERR_NOT_FOUND;
                } else if (SUCCEEDED(hr)) {
                    IShellItemArray *items = NULL;
                    if (SUCCEEDED(IFileOpenDialog_GetResults(dlg, &items)) && items) {
                        DWORD n = 0;
                        if (SUCCEEDED(IShellItemArray_GetCount(items, &n)) && n > 0u) {
                            paths = (char **)calloc((size_t)n, sizeof(*paths));
                            if (!paths) {
                                status = WUI_TK_ERR_OUT_OF_MEMORY;
                            } else {
                                status = WUI_TK_OK;
                                for (DWORD i = 0; i < n; i++) {
                                    IShellItem *item = NULL;
                                    if (SUCCEEDED(IShellItemArray_GetItemAt(items, i, &item)) && item) {
                                        PWSTR wpath = NULL;
                                        if (SUCCEEDED(IShellItem_GetDisplayName(
                                                item, SIGDN_FILESYSPATH, &wpath)) && wpath) {
                                            char *utf8 = wide_to_utf8(wpath);
                                            com->co_task_mem_free(wpath);
                                            if (utf8) {
                                                paths[count++] = utf8;
                                            }
                                        }
                                        IShellItem_Release(item);
                                    }
                                }
                                if (count == 0u) {
                                    status = WUI_TK_ERR_NOT_FOUND;
                                }
                            }
                        }
                        IShellItemArray_Release(items);
                    }
                }
                IFileOpenDialog_Release(dlg);
            }
        }
    }

    if (should_uninit) {
        com->co_uninitialize();
    }

    wui_tk_file_dialog_result res = {
        .status = status,
        .paths = (status == WUI_TK_OK) ? (const char *const *)paths : NULL,
        .count = (status == WUI_TK_OK) ? count : 0u,
    };
    ctx->done(ctx->userdata, &res);

    free_paths(paths, count);
    win32_ctx_free(ctx);
    return 0u;
}

wui_tk_status wui_tk_file_dialog_platform_show(const wui_tk_file_dialog_request *request) {
    win32_dialog_ctx *ctx = (win32_dialog_ctx *)calloc(1u, sizeof(*ctx));
    if (!ctx) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    ctx->kind = request->kind;
    ctx->flags = request->flags;
    if (request->parent.kind == WUI_TK_NATIVE_WINDOW_HWND) {
        ctx->owner = (HWND)(uintptr_t)request->parent.ptr;
    }
    ctx->done = request->done;
    ctx->userdata = request->userdata;

    if (request->title && request->title[0]) {
        ctx->title = utf8_to_wide(request->title);
        if (!ctx->title) {
            win32_ctx_free(ctx);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }
    if (request->accept_label && request->accept_label[0]) {
        ctx->accept_label = utf8_to_wide(request->accept_label);
        if (!ctx->accept_label) {
            win32_ctx_free(ctx);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }
    if (request->default_dir && request->default_dir[0]) {
        ctx->default_dir = utf8_to_wide(request->default_dir);
        if (!ctx->default_dir) {
            win32_ctx_free(ctx);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        /* SHCreateItemFromParsingName rejects forward slashes on Windows. */
        for (wchar_t *p = ctx->default_dir; *p; p++) {
            if (*p == L'/') {
                *p = L'\\';
            }
        }
    }
    if (request->default_name && request->default_name[0]) {
        ctx->default_name = utf8_to_wide(request->default_name);
        if (!ctx->default_name) {
            win32_ctx_free(ctx);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }
    if (request->kind != WUI_TK_FILE_DIALOG_OPEN_FOLDER && request->filter_count > 0u) {
        ctx->filters = (win32_filter_copy *)calloc(request->filter_count, sizeof(*ctx->filters));
        if (!ctx->filters) {
            win32_ctx_free(ctx);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        ctx->filter_count = request->filter_count;
        char *first_ext = NULL;
        for (size_t i = 0; i < request->filter_count; i++) {
            char *spec_utf8 = normalize_win32_spec(
                request->filters[i].patterns,
                request->kind == WUI_TK_FILE_DIALOG_SAVE ? &first_ext : NULL);
            if (!spec_utf8) {
                continue;
            }
            const char *name_utf8 = (request->filters[i].name && request->filters[i].name[0])
                ? request->filters[i].name : "Files";
            ctx->filters[i].name = utf8_to_wide(name_utf8);
            ctx->filters[i].spec = utf8_to_wide(spec_utf8);
            free(spec_utf8);
            if (!ctx->filters[i].name || !ctx->filters[i].spec) {
                free(first_ext);
                win32_ctx_free(ctx);
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
        }
        if (first_ext) {
            ctx->default_ext = utf8_to_wide(first_ext);
            free(first_ext);
        }
    }

    uintptr_t handle = _beginthreadex(NULL, 0u, dialog_thread, ctx, 0u, NULL);
    if (handle == 0u) {
        win32_ctx_free(ctx);
        return WUI_TK_ERR_IO;
    }
    CloseHandle((HANDLE)handle);
    return WUI_TK_OK;
}
