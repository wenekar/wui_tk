#include "platform/win32/window.h"
#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#include <windowsx.h>
#include <errno.h>
#include <stdlib.h>

static const WCHAR class_name[] = L"YASL.Window.0.2";

struct win32_display {
    struct yasl_private_display base;
    bool owns_loop;
    HWND moving;
    DPI_AWARENESS_CONTEXT old_dpi;
};

static struct yasl_private_geometry geometry(const struct yasl_surface *s)
{
    const struct win32_surface *w = (const struct win32_surface *)s;
    RECT r;
    if (!GetClientRect(w->hwnd, &r) || r.right <= 0 || r.bottom <= 0)
        return (struct yasl_private_geometry){s->size, s->scale_120};
    /* The caller sizes a popup in pixels of its parent, also on a monitor with another DPI. */
    UINT dpi = GetDpiForWindow(s->popup && s->parent ? s->parent->native_handle : w->hwnd);
    return (struct yasl_private_geometry){
        .size = {r.right, r.bottom}, .scale_120 = dpi ? (dpi * 5 + 2) / 4 : 120};
}

static void configure(struct win32_surface *w)
{
    struct yasl_surface *s = &w->base;
    unsigned state = s->state & (YASL_PRIVATE_STATE_CSD | YASL_PRIVATE_STATE_FULLSCREEN);
    if (w->active) state |= YASL_PRIVATE_STATE_ACTIVATED;
    if (IsIconic(w->hwnd)) state |= YASL_PRIVATE_STATE_MINIMIZED | YASL_PRIVATE_STATE_SUSPENDED;
    else if (IsZoomed(w->hwnd)) state |= YASL_PRIVATE_STATE_MAXIMIZED;

    struct yasl_private_geometry g = geometry(s);
    if (!s->id) {
        s->state = state;
        s->size = g.size;
        s->scale_120 = g.scale_120;
        return;
    }
    if (state != s->state) yasl_private_surface_notify_state(s, state);
    if (!(state & YASL_PRIVATE_STATE_MINIMIZED) &&
        (g.size.x != s->size.x || g.size.y != s->size.y || g.scale_120 != s->scale_120)) {
        yasl_private_surface_notify_configure(s, g);
        if (s->display->modal) yasl_private_surface_draw_now(s);
    }
}

static LRESULT hit_test(struct win32_surface *w, LPARAM lp)
{
    if (IsZoomed(w->hwnd) || (w->base.state & YASL_PRIVATE_STATE_FULLSCREEN) ||
        (w->base.creation_flags & YASL_PRIVATE_SURFACE_FIXED_SIZE)) return HTCLIENT;
    POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(w->hwnd, &p);
    int edge = GetSystemMetricsForDpi(SM_CXSIZEFRAME, GetDpiForWindow(w->hwnd));
    bool left = p.x < edge, right = p.x >= w->base.size.x - edge;
    bool top = p.y < edge, bottom = p.y >= w->base.size.y - edge;
    if (top) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
    if (bottom) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
    return left ? HTLEFT : right ? HTRIGHT : HTCLIENT;
}

static void end_move(struct win32_display *d, HWND hwnd)
{
    if (d->moving != hwnd) return;
    KillTimer(hwnd, (UINT_PTR)d);
    d->moving = NULL;
    d->base.modal = false;
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    struct win32_surface *w = (struct win32_surface *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (message == WM_NCCREATE) {
        w = ((CREATESTRUCTW *)lp)->lpCreateParams;
        w->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)w);
    }
    if (!w) return DefWindowProcW(hwnd, message, wp, lp);
    struct yasl_surface *s = &w->base;
    struct win32_display *d = (struct win32_display *)s->display;
    switch (message) {
    case WM_NCCALCSIZE:
        if (s->state & YASL_PRIVATE_STATE_CSD) {
            if (wp && IsZoomed(hwnd) && !(s->state & YASL_PRIVATE_STATE_FULLSCREEN)) {
                /* The window itself can still be on the monitor that it is leaving. */
                RECT *next = &((NCCALCSIZE_PARAMS *)lp)->rgrc[0];
                MONITORINFO monitor = {.cbSize = sizeof(monitor)};
                if (GetMonitorInfoW(MonitorFromRect(next, MONITOR_DEFAULTTONEAREST), &monitor))
                    *next = monitor.rcWork;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
        if (s->state & YASL_PRIVATE_STATE_CSD) return hit_test(w, lp);
        break;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(w->cursor);
            return TRUE;
        }
        break;
    case WM_MOUSEACTIVATE:
        if (s->popup) return MA_NOACTIVATE;
        break;
    case WM_CLOSE:
        if (s->id) yasl_private_surface_notify_close(s);
        return 0;
    case WM_QUERYENDSESSION:
        if (!yasl_private_quit_ready() && s->id)
            yasl_private_display_notify_event(s->display, YASL_PRIVATE_EVENT_DISPLAY_QUIT);
        return yasl_private_quit_ready();
    case WM_PAINT:
        win32_paint(w);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_ENTERSIZEMOVE:
        /* The system pumps messages but does not wait on our handles. A
         * window timer keeps terminal output live even with no pointer motion. */
        if (d->moving) end_move(d, d->moving);
        d->moving = hwnd;
        d->base.modal = true;
        SetTimer(hwnd, (UINT_PTR)d, 16, NULL);
        return 0;
    case WM_TIMER:
        if (wp != (UINT_PTR)d) break;
        if (d->moving == hwnd && !yasl_private_surface_refreshing()) {
            /* A callback can close the moving window. The display stays
             * alive until the outer step returns. */
            int timeout_ms;
            d->base.modal = false;
            yasl_private_loop_service(d->base.loop, &timeout_ms);
            d->base.modal = d->moving != NULL;
        }
        return 0;
    case WM_EXITSIZEMOVE:
        end_move(d, hwnd);
        configure(w);
        if (s->id) yasl_private_surface_notify_refresh(s);
        return 0;
    case WM_SYSCOMMAND:
        /* F10 and a tap of Alt open the window menu, whose loop takes the keys that follow.
         * Alt+Space stays available. */
        if ((wp & 0xfff0) == SC_KEYMENU && lp != ' ') return 0;
        break;
    case WM_ACTIVATE:
        /* GetActiveWindow() still returns this window while it is being deactivated. */
        w->active = LOWORD(wp) != WA_INACTIVE;
        configure(w);
        break;
    case WM_SIZE:
        configure(w);
        break;
    case WM_DPICHANGED: {
        if (s->popup) return 0;
        const RECT *r = (const RECT *)lp;
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        configure(w);
        return 0;
    }
    case WM_DISPLAYCHANGE:
        if (s->id) yasl_private_display_notify_event(s->display, YASL_PRIVATE_EVENT_MONITORS);
        break;
    case WM_DROPFILES:
        win32_drop_files(s, (HANDLE)wp);
        return 0;
    default:
        if (s->id) {
            bool handled = false;
            LRESULT result = win32_input(w, message, wp, lp, &handled);
            if (handled) return result;
        }
        break;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

static void display_close(struct yasl_private_display *base)
{
    struct win32_display *d = (struct win32_display *)base;
    if (d->owns_loop) yasl_loop_destroy(base->loop);
    if (d->old_dpi) SetThreadDpiAwarenessContext(d->old_dpi);
    UnregisterClassW(class_name, GetModuleHandleW(NULL));
    free(d);
}

static struct yasl_private_display *display_open(struct yasl_loop *loop,
                                                 const struct yasl_private_display_spec *spec)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSEXW cls = {
        .cbSize = sizeof(cls), .lpfnWndProc = window_proc, .hInstance = instance,
        .hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1)), .lpszClassName = class_name,
        .hCursor = LoadCursorW(NULL, IDC_ARROW)};
    struct win32_display *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    if (!RegisterClassExW(&cls)) {
        free(d);
        errno = EIO;
        return NULL;
    }
    d->base.ops = &yasl_win32_backend;
    d->base.app_id = spec ? spec->app_id : NULL;
    d->base.loop = loop ? loop : yasl_loop_create();
    if (!d->base.loop) {
        display_close(&d->base);
        return NULL;
    }
    d->owns_loop = loop == NULL;
    d->old_dpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    return &d->base;
}

static bool display_prepare(struct yasl_private_display *d)
{
    (void)d;
    MSG msg;
    return PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE) != 0;
}

static void display_check(struct yasl_private_display *d)
{
    /* Bound a burst so that the application can draw and service timers. */
    MSG msg;
    for (unsigned i = 0; i < 256 && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE); i++) {
        if (msg.message == WM_QUIT) {
            yasl_private_display_notify_event(d, YASL_PRIVATE_EVENT_DISPLAY_QUIT);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

static uint32_t display_caps(const struct yasl_private_display *d)
{
    (void)d;
    return YASL_PRIVATE_CAP_POPUPS | YASL_PRIVATE_CAP_PLACE_WINDOW |
           YASL_PRIVATE_CAP_CSD | YASL_PRIVATE_CAP_TEXT_INPUT |
           (YASL_HAS_VULKAN ? YASL_PRIVATE_CAP_VULKAN | YASL_PRIVATE_CAP_NATIVE_GRAPHICS : 0);
}

static int double_click_ms(const struct yasl_private_display *d)
{
    (void)d;
    return (int)GetDoubleClickTime();
}

static void destroy_surface(struct yasl_surface *s)
{
    struct win32_surface *w = (struct win32_surface *)s;
    if (w->hwnd) {
        end_move((struct win32_display *)s->display, w->hwnd);
        SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(w->hwnd);
    }
    win32_frame_free(w);
    free(w->preedit);
    free(w);
}

static bool fullscreen(struct yasl_surface *s, bool enable)
{
    struct win32_surface *w = (struct win32_surface *)s;
    if (enable == !!(s->state & YASL_PRIVATE_STATE_FULLSCREEN)) return true;
    if (enable) {
        MONITORINFO m = {.cbSize = sizeof(m)};
        w->restored.length = sizeof(WINDOWPLACEMENT);
        if (!GetMonitorInfoW(MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST), &m) ||
            !GetWindowPlacement(w->hwnd, &w->restored)) return false;
        w->windowed_style = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
        yasl_private_surface_notify_state(s, s->state | YASL_PRIVATE_STATE_FULLSCREEN);
        SetWindowLongPtrW(w->hwnd, GWL_STYLE, w->windowed_style & ~WS_OVERLAPPEDWINDOW);
        return SetWindowPos(w->hwnd, HWND_TOP, m.rcMonitor.left, m.rcMonitor.top,
                            m.rcMonitor.right - m.rcMonitor.left,
                            m.rcMonitor.bottom - m.rcMonitor.top, SWP_FRAMECHANGED) != FALSE;
    }
    yasl_private_surface_notify_state(s, s->state & ~YASL_PRIVATE_STATE_FULLSCREEN);
    SetWindowLongPtrW(w->hwnd, GWL_STYLE, w->windowed_style);
    SetWindowPlacement(w->hwnd, &w->restored);
    return SetWindowPos(w->hwnd, NULL, 0, 0, 0, 0,
                        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER) != FALSE;
}

static bool client_extent(RECT *r, DWORD style, unsigned state, UINT dpi)
{
    return (state & (YASL_PRIVATE_STATE_CSD | YASL_PRIVATE_STATE_FULLSCREEN)) ||
           AdjustWindowRectExForDpi(r, style, FALSE, 0, dpi);
}

static struct yasl_surface *toplevel(struct yasl_private_display *d,
                                     const struct yasl_private_window_spec *spec, void *device)
{
    (void)device;
    struct win32_surface *w = calloc(1, sizeof(*w));
    if (!w) return NULL;
    struct yasl_surface *s = &w->base;
    s->display = d;
    s->creation_flags = spec->flags;
    w->cursor = LoadCursorW(NULL, IDC_ARROW);
    DWORD style = WS_OVERLAPPEDWINDOW;
    if (spec->flags & YASL_PRIVATE_SURFACE_FIXED_SIZE) style &= ~(WS_MAXIMIZEBOX | WS_THICKFRAME);
    if (spec->flags & YASL_PRIVATE_SURFACE_UNDECORATED) s->state = YASL_PRIVATE_STATE_CSD;
    UINT dpi = GetDpiForSystem();
    RECT r = {0, 0, MulDiv(spec->size.x, dpi, 96), MulDiv(spec->size.y, dpi, 96)};
    WCHAR *title = win32_wide(spec->title ? spec->title : "");
    if (!title || !client_extent(&r, style, s->state, dpi)) {
        free(title);
        free(w);
        return NULL;
    }
    HWND hwnd = CreateWindowExW(0, class_name, title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                                r.right - r.left, r.bottom - r.top, NULL, NULL,
                                GetModuleHandleW(NULL), w);
    free(title);
    if (!hwnd) {
        free(w);
        errno = EIO;
        return NULL;
    }
    s->native_handle = hwnd;
    DragAcceptFiles(hwnd, TRUE);
    ImmAssociateContextEx(hwnd, NULL, 0);
    if (s->state & YASL_PRIVATE_STATE_CSD) {
        DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    }
    if (!(spec->flags & YASL_PRIVATE_SURFACE_HIDDEN))
        ShowWindow(hwnd, spec->maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    if (spec->fullscreen) fullscreen(s, true);
    configure(w);
    return s;
}

static int popup_axis(int origin, int length, int extent, int lo, int hi,
                      unsigned edges, unsigned gravity, unsigned adjust,
                      unsigned before, unsigned after, unsigned flip, unsigned slide)
{
    int anchor = (edges & before) ? 0 : (edges & after) ? length : length / 2;
    int offset = (gravity & before) ? extent : (gravity & after) ? 0 : extent / 2;
    int pos = origin + anchor - offset;
    if ((adjust & flip) && (pos < lo || pos + extent > hi)) {
        int other = origin + length - anchor - (extent - offset);
        if (other >= lo && other + extent <= hi) pos = other;
    }
    if (adjust & slide) {
        if (pos + extent > hi) pos = hi - extent;
        if (pos < lo) pos = lo;
    }
    return pos;
}

static bool reposition(struct yasl_surface *s, const struct yasl_private_popup_spec *p)
{
    /* Convert xdg_positioner indices back to edge flags for each axis. */
    static const unsigned char edges[] = {
        0, YASL_EDGE_TOP, YASL_EDGE_BOTTOM, YASL_EDGE_LEFT, YASL_EDGE_RIGHT,
        YASL_EDGE_TOP | YASL_EDGE_LEFT, YASL_EDGE_BOTTOM | YASL_EDGE_LEFT,
        YASL_EDGE_TOP | YASL_EDGE_RIGHT, YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT,
    };
    if (p->anchor_edges >= ARRAYSIZE(edges) || p->gravity >= ARRAYSIZE(edges)) {
        errno = EINVAL;
        return false;
    }
    unsigned anchor = edges[p->anchor_edges], gravity = edges[p->gravity];
    POINT at = {p->anchor.x, p->anchor.y};
    if (!ClientToScreen(s->parent->native_handle, &at)) return false;
    MONITORINFO m = {.cbSize = sizeof(m)};
    if (!GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &m)) return false;
    int width = p->content_size.x ? p->content_size.x : p->size.x - p->content_offset.x;
    int height = p->content_size.y ? p->content_size.y : p->size.y - p->content_offset.y;
    int x = popup_axis(at.x, p->anchor.width, width, m.rcWork.left, m.rcWork.right,
                       anchor, gravity, p->constraints, YASL_EDGE_LEFT, YASL_EDGE_RIGHT,
                       YASL_ADJUST_FLIP_X, YASL_ADJUST_SLIDE_X);
    int y = popup_axis(at.y, p->anchor.height, height, m.rcWork.top, m.rcWork.bottom,
                       anchor, gravity, p->constraints, YASL_EDGE_TOP, YASL_EDGE_BOTTOM,
                       YASL_ADJUST_FLIP_Y, YASL_ADJUST_SLIDE_Y);
    return SetWindowPos(s->native_handle, HWND_TOP, x - p->content_offset.x,
                        y - p->content_offset.y, p->size.x, p->size.y,
                        SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE;
}

static struct yasl_surface *popup(struct yasl_surface *parent,
                                  const struct yasl_private_popup_spec *spec)
{
    struct win32_surface *w = calloc(1, sizeof(*w));
    if (!w) return NULL;
    struct yasl_surface *s = &w->base;
    s->parent = parent;
    s->display = parent->display;
    s->popup = true;
    w->cursor = LoadCursorW(NULL, IDC_ARROW);
    DWORD ex_style = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED;
    POINT at = {0};
    ClientToScreen(parent->native_handle, &at);
    s->native_handle = CreateWindowExW(ex_style, class_name, L"", WS_POPUP,
        at.x, at.y, spec->size.x, spec->size.y, parent->native_handle, NULL,
        GetModuleHandleW(NULL), w);
    if (!s->native_handle || !reposition(s, spec)) {
        destroy_surface(s);
        return NULL;
    }
    configure(w);
    return s;
}

static bool window_size(struct yasl_surface *s, struct yasl_private_vector2i size)
{
    HWND hwnd = s->native_handle;
    UINT dpi = GetDpiForWindow(hwnd);
    RECT r = {0, 0, MulDiv(size.x, dpi, 96), MulDiv(size.y, dpi, 96)};
    return client_extent(&r, (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE), s->state, dpi) &&
           SetWindowPos(hwnd, NULL, 0, 0, r.right - r.left, r.bottom - r.top,
                        SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
}

static bool place(struct yasl_surface *s, struct yasl_private_vector2i offset)
{
    POINT p, zero = {0};
    RECT r;
    HWND hwnd = s->native_handle;
    if (!GetCursorPos(&p) || !GetWindowRect(hwnd, &r) || !ClientToScreen(hwnd, &zero)) return false;
    return SetWindowPos(hwnd, NULL, p.x - offset.x - zero.x + r.left,
                        p.y - offset.y - zero.y + r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER) != FALSE;
}

static bool move_resize(struct yasl_surface *s, unsigned edges)
{
    if (GetKeyState(VK_LBUTTON) >= 0) {
        errno = ESTALE;
        return false;
    }
    WPARAM hit = HTCAPTION;
    if (edges & YASL_EDGE_TOP)
        hit = edges & YASL_EDGE_LEFT ? HTTOPLEFT : edges & YASL_EDGE_RIGHT ? HTTOPRIGHT : HTTOP;
    else if (edges & YASL_EDGE_BOTTOM)
        hit = edges & YASL_EDGE_LEFT ? HTBOTTOMLEFT : edges & YASL_EDGE_RIGHT ? HTBOTTOMRIGHT : HTBOTTOM;
    else if (edges) hit = edges & YASL_EDGE_LEFT ? HTLEFT : HTRIGHT;
    ReleaseCapture();
    /* Defer the system's modal loop until the application's press callback returns. */
    return PostMessageW(s->native_handle, WM_NCLBUTTONDOWN, hit, GetMessagePos()) != FALSE;
}

static bool position(const struct yasl_surface *s, struct yasl_private_vector2i *out)
{
    POINT p = {0};
    if (!ClientToScreen(s->native_handle, &p)) return false;
    out->x = yasl_private_scale_to_logical(p.x, s->scale_120);
    out->y = yasl_private_scale_to_logical(p.y, s->scale_120);
    return true;
}

static bool maximize(struct yasl_surface *s, bool enabled)
{
    ShowWindow(s->native_handle, enabled ? SW_MAXIMIZE : SW_RESTORE);
    return true;
}

static bool minimize(struct yasl_surface *s)
{
    ShowWindow(s->native_handle, SW_MINIMIZE);
    return true;
}

static void title(struct yasl_surface *s, const char *text)
{
    WCHAR *wide = win32_wide(text);
    if (wide) SetWindowTextW(s->native_handle, wide);
    free(wide);
}

static void cursor(struct yasl_surface *s, enum yasl_private_cursor shape)
{
    static const LPCWSTR cursors[] = {
        IDC_ARROW, IDC_IBEAM, IDC_HAND, IDC_CROSS, IDC_SIZEALL, IDC_SIZENWSE, IDC_SIZENESW,
        IDC_SIZEWE, IDC_SIZENS, NULL};
    struct win32_surface *w = (struct win32_surface *)s;
    if ((unsigned)shape >= sizeof(cursors) / sizeof(*cursors)) return;
    w->cursor = cursors[shape] ? LoadCursorW(NULL, cursors[shape]) : NULL;
    POINT p;
    if (GetCursorPos(&p) && WindowFromPoint(p) == w->hwnd) SetCursor(w->cursor);
}

static struct input_queue *input(struct yasl_surface *s)
{
    return &s->input;
}

static void *native(struct yasl_surface *s)
{
    return s->native_handle;
}

static const char *preedit(const struct yasl_surface *s)
{
    return ((const struct win32_surface *)s)->preedit;
}

static bool preedit_cursor(const struct yasl_surface *s, int *begin, int *end)
{
    const struct win32_surface *w = (const struct win32_surface *)s;
    if (!w->preedit) return false;
    *begin = *end = w->preedit_caret;
    return true;
}

const struct yasl_backend_ops yasl_win32_backend = {
    .type = YASL_PRIVATE_BACKEND_WIN32,
    .display_open = display_open,
    .display_close = display_close,
    .display_prepare = display_prepare,
    .display_check = display_check,
    .display_caps = display_caps,
    .display_monitors = win32_monitors,
    .display_double_click_ms = double_click_ms,
    .display_copy_text = win32_copy,
    .display_request_paste = win32_paste,
    .surface_create_toplevel = toplevel,
    .surface_create_popup = popup,
    .surface_popup_reposition = reposition,
    .surface_destroy = destroy_surface,
    .surface_input_queue = input,
    .surface_get_native_handle = native,
    .surface_geometry = geometry,
    .surface_set_size = window_size,
    .surface_set_fullscreen = fullscreen,
    .surface_set_maximized = maximize,
    .surface_minimize = minimize,
    .surface_set_title = title,
    .surface_set_cursor = cursor,
    .surface_schedule_redraw = yasl_private_surface_notify_refresh,
    .surface_get_position = position,
    .surface_place_under_pointer = place,
    .surface_start_interactive_move_resize = move_resize,
    .surface_update_text_input = win32_text_input,
    .surface_set_ime_caret = win32_ime_caret,
    .surface_ime_preedit = preedit,
    .surface_ime_preedit_cursor = preedit_cursor,
    .surface_cpu_acquire = win32_frame_acquire,
    .surface_cpu_commit = win32_frame_commit,
    .surface_cpu_discard = win32_frame_discard,
    .surface_read_pixels = win32_read_pixels,
};
