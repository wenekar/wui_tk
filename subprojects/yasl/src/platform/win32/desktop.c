#include "platform/win32/window.h"
#include "common/desktop.h"
#include <shellapi.h>
#include <shellscalingapi.h>
#include <stdlib.h>
#include <wchar.h>

#if YASL_HAS_VULKAN
#include <vulkan/vulkan.h>
#endif

WCHAR *win32_wide(const char *text)
{
    if (!text) return NULL;
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (count <= 0) return NULL;
    WCHAR *wide = malloc((size_t)count * sizeof(WCHAR));
    if (wide && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, count)) {
        free(wide);
        return NULL;
    }
    return wide;
}

char *win32_utf8(const WCHAR *text, int count)
{
    if (!text) return NULL;
    if (!count) return calloc(1, 1);
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text, count, NULL, 0, NULL, NULL);
    if (bytes <= 0) return NULL;
    char *utf8 = malloc((size_t)bytes + 1);
    if (!utf8) return NULL;
    if (!WideCharToMultiByte(CP_UTF8, 0, text, count, utf8, bytes, NULL, NULL)) {
        free(utf8);
        return NULL;
    }
    utf8[bytes] = 0;
    return utf8;
}

/* Clipboard history, remote desktops, and password managers hold the clipboard for a few
 * milliseconds after each change. */
static bool open_clipboard(HWND owner)
{
    for (int attempt = 0; attempt < 10; attempt++) {
        if (attempt) Sleep(5);
        if (OpenClipboard(owner)) return true;
    }
    return false;
}

bool win32_copy(struct yasl_private_display *d, enum yasl_private_selection sel, const char *text)
{
    if (!d->surfaces || sel != YASL_PRIVATE_CLIPBOARD) return false;
    WCHAR *wide = win32_wide(text);
    if (!wide) return false;
    size_t size = wcslen(wide) + 1;
    for (size_t i = 0; wide[i]; i++)
        if (wide[i] == '\n' && (!i || wide[i - 1] != '\r')) size++;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, size * sizeof(*wide));
    WCHAR *dest = mem ? GlobalLock(mem) : NULL;
    if (dest) {
        for (size_t i = 0; wide[i]; i++) {
            if (wide[i] == '\n' && (!i || wide[i - 1] != '\r')) *dest++ = '\r';
            *dest++ = wide[i];
        }
        *dest = 0;
        GlobalUnlock(mem);
    }
    free(wide);
    bool ok = false;
    if (dest && open_clipboard(d->surfaces->native_handle)) {
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem) != NULL;
        CloseClipboard();
    }
    if (!ok && mem) GlobalFree(mem);
    return ok;
}

static char *file_list(HDROP drop, bool uri, size_t *length)
{
    size_t used = 0, capacity = 0;
    char *list = NULL;
    UINT count = DragQueryFileW(drop, UINT_MAX, NULL, 0);
    for (UINT i = 0; i < count; i++) {
        UINT n = DragQueryFileW(drop, i, NULL, 0);
        if (!n || n > 32767) continue;
        WCHAR *wide = malloc(((size_t)n + 1) * sizeof(*wide));
        if (!wide) goto failed;
        char *path = DragQueryFileW(drop, i, wide, n + 1) == n ? win32_utf8(wide, (int)n) : NULL;
        free(wide);
        if (!path) goto failed;
        size_t needed = strlen(path) * 3 + 12;
        if (used > SIZE_MAX - needed) {
            free(path);
            goto failed;
        }
        if (capacity < used + needed) {
            capacity = used + needed;
            if (capacity <= SIZE_MAX / 2) capacity *= 2;
            char *next = realloc(list, capacity);
            if (!next) {
                free(path);
                goto failed;
            }
            list = next;
        }
        if (used) list[used++] = '\n';
        if (uri) {
            memcpy(list + used, "file://", 7);
            used += 7;
            if (path[0] != '\\') list[used++] = '/';
        }
        static const char hex[] = "0123456789ABCDEF";
        for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
            if (uri && (*p <= ' ' || *p == '%' || *p == '#' || *p == '?')) {
                list[used++] = '%';
                list[used++] = hex[*p >> 4];
                list[used++] = hex[*p & 15];
            } else {
                list[used++] = *p == '\\' ? '/' : (char)*p;
            }
        }
        free(path);
        list[used] = 0;
    }
    *length = used;
    return list;
failed:
    free(list);
    return NULL;
}

bool win32_paste(struct yasl_private_display *d, enum yasl_private_selection sel,
                 struct yasl_surface *s, uint64_t id)
{
    (void)d;
    if (sel != YASL_PRIVATE_CLIPBOARD) return false;
    enum yasl_private_transfer_status status = YASL_PRIVATE_TRANSFER_FAILED;
    char *text = NULL;
    bool paths = false;
    size_t length = 0;
    if (open_clipboard(s->native_handle)) {
        HGLOBAL mem = GetClipboardData(CF_UNICODETEXT);
        if (mem) {
            const WCHAR *wide = GlobalLock(mem);
            if (wide) {
                size_t capacity = GlobalSize(mem) / sizeof(*wide);
                size_t units = wcsnlen(wide, capacity);
                if (units < capacity && units <= INT_MAX) text = win32_utf8(wide, (int)units);
                GlobalUnlock(mem);
            }
            if (text) {
                for (size_t i = 0; text[i]; i++) {
                    if (text[i] == '\r' && text[i + 1] == '\n') continue;
                    text[length++] = text[i];
                }
                text[length] = 0;
            }
        } else if ((mem = GetClipboardData(CF_HDROP)) != NULL) {
            text = file_list((HDROP)mem, false, &length);
            paths = text != NULL;
        } else {
            status = YASL_PRIVATE_TRANSFER_UNAVAILABLE;
        }
        CloseClipboard();
    }
    if (paths) yasl_private_surface_complete_paste_files(s, id, text, length);
    else yasl_private_surface_complete_paste(s, id, text ? YASL_PRIVATE_TRANSFER_OK : status,
                                              text ? text : "", length);
    free(text);
    return true;
}

void win32_drop_files(struct yasl_surface *s, HANDLE drop)
{
    const char *types[] = {"text/uri-list"};
    if (yasl_private_surface_pick_drop_type(s, types, 1)) {
        POINT point = {0};
        DragQueryPoint((HDROP)drop, &point);
        size_t len = 0;
        char *list = file_list((HDROP)drop, true, &len);
        if (list) {
            struct yasl_private_event e = {.type = YASL_PRIVATE_EVENT_DROP, .surface = s,
                .text = {.data = list, .len = len, .mime = "text/uri-list",
                         .pos = {point.x, point.y}}};
            input_queue_push(&s->input, &e);
            free(list);
        }
    }
    DragFinish((HDROP)drop);
}

uint32_t desktop_appearance(void)
{
    DWORD value, length = sizeof(value);
    uint32_t flags = 0;
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &value, &length) == ERROR_SUCCESS)
        flags = value ? YASL_APPEARANCE_LIGHT : YASL_APPEARANCE_DARK;
    HIGHCONTRASTW high = {.cbSize = sizeof(high)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(high), &high, 0) &&
        (high.dwFlags & HCF_HIGHCONTRASTON)) flags |= YASL_APPEARANCE_HIGH_CONTRAST;
    return flags;
}

struct monitor_list {
    struct yasl_monitor_info *out;
    int count, capacity;
};

static BOOL CALLBACK monitor(HMONITOR handle, HDC dc, LPRECT bounds, LPARAM data)
{
    (void)dc;
    (void)bounds;
    struct monitor_list *list = (struct monitor_list *)data;
    MONITORINFOEXW m = {.cbSize = sizeof(m)};
    if (!GetMonitorInfoW(handle, (MONITORINFO *)&m)) return TRUE;
    int index = list->count++;
    if (index >= list->capacity) return TRUE;
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &dx, &dy);
    double scale = (dx ? dx : 96) / 96.0;
    struct yasl_monitor_info *entry = &list->out[index];
    *entry = (struct yasl_monitor_info){
        .x = (int)round(m.rcMonitor.left / scale), .y = (int)round(m.rcMonitor.top / scale),
        .width = (int)round((m.rcMonitor.right - m.rcMonitor.left) / scale),
        .height = (int)round((m.rcMonitor.bottom - m.rcMonitor.top) / scale),
        .work_x = (int)round(m.rcWork.left / scale), .work_y = (int)round(m.rcWork.top / scale),
        .work_width = (int)round((m.rcWork.right - m.rcWork.left) / scale),
        .work_height = (int)round((m.rcWork.bottom - m.rcWork.top) / scale),
        .scale = scale, .primary = (m.dwFlags & MONITORINFOF_PRIMARY) != 0};
    if (SUCCEEDED(GetDpiForMonitor(handle, MDT_RAW_DPI, &dx, &dy))) entry->dpi = dx;
    WideCharToMultiByte(CP_UTF8, 0, m.szDevice, -1, entry->name, sizeof(entry->name), NULL, NULL);
    DEVMODEW mode = {.dmSize = sizeof(mode)};
    if (EnumDisplaySettingsW(m.szDevice, ENUM_CURRENT_SETTINGS, &mode)) {
        if (mode.dmDisplayFrequency > 1) entry->refresh_hz = mode.dmDisplayFrequency;
        if (mode.dmDisplayOrientation <= DMDO_270)
            entry->orientation = (enum yasl_orientation)mode.dmDisplayOrientation;
    }
    return TRUE;
}

int win32_monitors(struct yasl_private_display *d, struct yasl_monitor_info *out, int capacity)
{
    (void)d;
    struct monitor_list list = {.out = out, .capacity = capacity};
    EnumDisplayMonitors(NULL, NULL, monitor, (LPARAM)&list);
    return list.count;
}

#if YASL_HAS_VULKAN
/* A Vulkan SDK alone does not imply an installed presentation driver. */
bool yasl_private_runtime_has_vulkan(const char *extension)
{
    if (!extension) return false;
    HMODULE dll = LoadLibraryExW(L"vulkan-1.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return false;
    PFN_vkEnumerateInstanceExtensionProperties enumerate =
        (PFN_vkEnumerateInstanceExtensionProperties)GetProcAddress(dll, "vkEnumerateInstanceExtensionProperties");
    uint32_t count = 0;
    bool surface = false, platform = false;
    if (enumerate && enumerate(NULL, &count, NULL) == VK_SUCCESS) {
        VkExtensionProperties *properties = calloc(count, sizeof(*properties));
        if (properties && enumerate(NULL, &count, properties) == VK_SUCCESS) {
            for (uint32_t i = 0; i < count; i++) {
                if (!strcmp(properties[i].extensionName, "VK_KHR_surface")) surface = true;
                if (!strcmp(properties[i].extensionName, extension)) platform = true;
            }
        }
        free(properties);
    }
    FreeLibrary(dll);
    return surface && platform;
}
#endif
