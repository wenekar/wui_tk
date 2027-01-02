#include <yasl/yasl.h>
#include <assert.h>
#include <string.h>
#include <windows.h>

static bool next(yasl_surface *s, enum yasl_event_type type, yasl_event *e)
{
    uint64_t start = yasl_time_ns();
    while (yasl_time_ns() - start < 3000000000ull) {
        int rc = yasl_wait_event(e, 100);
        assert(rc >= 0);
        if (rc && e->surface == s && e->type == type) return true;
    }
    return false;
}

static void test_popup_placement(yasl_surface *parent, yasl_surface *popup, HWND hwnd)
{
    /* Specify exact device pixels at any scale, including asymmetric shadow insets. */
    double scale = yasl_surface_get_info(parent).scale;
    struct yasl_popup_options options = {
        .width = 96, .height = 80, .x = 140 / scale, .y = 110 / scale,
        .anchor_width = 40 / scale, .anchor_height = 24 / scale,
        .content_x = 8 / scale, .content_y = 6 / scale,
        .content_width = 64 / scale, .content_height = 48 / scale,
    };
    static const struct { unsigned anchor, gravity; int x, y; } cases[] = {
        {YASL_EDGE_BOTTOM | YASL_EDGE_LEFT, YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT, 0, 24},
        {YASL_EDGE_TOP | YASL_EDGE_RIGHT, YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT, 40, 0},
        {YASL_EDGE_BOTTOM | YASL_EDGE_RIGHT, YASL_EDGE_TOP | YASL_EDGE_LEFT, -24, -24},
        {YASL_EDGE_TOP | YASL_EDGE_LEFT, YASL_EDGE_TOP | YASL_EDGE_RIGHT, 0, -48},
        {YASL_EDGE_LEFT, YASL_EDGE_RIGHT, 0, -12},
        {YASL_EDGE_RIGHT, YASL_EDGE_LEFT, -24, -12},
        {YASL_EDGE_TOP, YASL_EDGE_BOTTOM, -12, 0},
        {YASL_EDGE_BOTTOM, YASL_EDGE_TOP, -12, -24},
        {0, 0, -12, -12},
    };
    POINT origin = {140 - 8, 110 - 6};
    assert(ClientToScreen(GetWindow(hwnd, GW_OWNER), &origin));
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        options.anchor = cases[i].anchor;
        options.gravity = cases[i].gravity;
        assert(yasl_popup_reposition(popup, &options) == 0);
        RECT rect;
        assert(GetWindowRect(hwnd, &rect));
        assert(rect.left == origin.x + cases[i].x && rect.top == origin.y + cases[i].y);
    }
}

static void test_popup(yasl_surface *parent)
{
    struct yasl_popup_options options = {.width = 90, .height = 70, .x = 140, .y = 110};
    yasl_surface *popup = yasl_popup_create(parent, &options);
    struct yasl_native native;
    assert(popup && yasl_surface_get_native(popup, &native) == 0);
    HWND hwnd = native.hwnd;
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    assert((style & WS_EX_LAYERED) && (style & WS_EX_NOACTIVATE));
    assert(!(style & WS_EX_TRANSPARENT));

    struct yasl_cpu_frame f;
    assert(yasl_cpu_acquire(popup, &f) == 0 && !f.preserved);
    assert(f.pixel_width > 2 && f.pixel_height > 0);
    for (int i = 0; i < f.pixel_width * f.pixel_height; i++) f.pixels[i] = 0xff405060u;
    f.pixels[0] = 0;
    f.pixels[1] = 0x80000000u;
    assert(yasl_cpu_commit(popup, NULL, 0, 0) == 0);
    assert(InvalidateRect(hwnd, NULL, TRUE) && UpdateWindow(hwnd));
    assert(!GetUpdateRect(hwnd, NULL, FALSE));
    assert(yasl_cpu_acquire(popup, &f) == 0 && f.preserved);
    assert(f.pixels[0] == 0 && f.pixels[1] == 0x80000000u && f.pixels[2] == 0xff405060u);
    f.pixels[1] = 0;
    assert(yasl_cpu_commit(popup, &(struct yasl_damage){.x = 1, .width = 1, .height = 1}, 1, 0) == 0);

    options.x += 20;
    options.width += 10;
    assert(yasl_popup_reposition(popup, &options) == 0);
    RECT before, after;
    assert(GetWindowRect(hwnd, &before));
    assert(yasl_cpu_acquire(popup, &f) == 0 && !f.preserved);
    memset(f.pixels, 0, (size_t)f.stride_bytes * f.pixel_height);
    assert(yasl_cpu_commit(popup, NULL, 0, 0) == 0);
    assert(GetWindowRect(hwnd, &after) && EqualRect(&before, &after));
    test_popup_placement(parent, popup, hwnd);
    assert(yasl_surface_destroy(popup) == 0);
}

/* Returns the number of events of type that arrive before the next LEFT key press. */
static int count_before_marker(yasl_surface *s, HWND hwnd, enum yasl_event_type type)
{
    assert(PostMessageW(hwnd, WM_KEYDOWN, VK_LEFT, 0x014b0001));
    yasl_event e;
    int count = 0;
    uint64_t start = yasl_time_ns();
    while (yasl_time_ns() - start < 3000000000ull) {
        if (yasl_wait_event(&e, 100) <= 0 || e.surface != s) continue;
        if (e.type == YASL_EVENT_KEY && e.key.key == YASL_KEY_LEFT && e.action == YASL_KEY_PRESS)
            return count;
        count += e.type == type;
    }
    assert(!"marker key did not arrive");
    return -1;
}

static void test_commands_are_not_text(yasl_surface *s, HWND hwnd)
{
    /* F10 and a tap of Alt must not enter the menu loop, which would block this call. */
    assert(SendMessageTimeoutW(hwnd, WM_SYSCOMMAND, SC_KEYMENU, 0, SMTO_BLOCK, 2000, NULL));
    GUITHREADINFO gui = {.cbSize = sizeof(gui)};
    assert(GetGUIThreadInfo(GetCurrentThreadId(), &gui));
    assert(!(gui.flags & (GUI_INMENUMODE | GUI_SYSTEMMENUMODE)));

    /* Ctrl+Space generates WM_CHAR with a space. */
    BYTE keys[256], held[256];
    assert(GetKeyboardState(keys));
    memcpy(held, keys, sizeof(held));
    held[VK_CONTROL] = held[VK_LCONTROL] = 0x80;
    assert(SetKeyboardState(held));
    SendMessageW(hwnd, WM_KEYDOWN, VK_SPACE, 0x00390001);
    SendMessageW(hwnd, WM_CHAR, ' ', 0x00390001);
    SendMessageW(hwnd, WM_KEYUP, VK_SPACE, (LPARAM)0xc0390001);
    assert(SetKeyboardState(keys));
    assert(count_before_marker(s, hwnd, YASL_EVENT_TEXT) == 0);

    /* Injected text carries a character where other keys carry a scan code. */
    SendMessageW(hwnd, WM_KEYDOWN, VK_PACKET, 0x001c0001);
    SendMessageW(hwnd, WM_CHAR, 0xfc, 1);
    SendMessageW(hwnd, WM_KEYUP, VK_PACKET, (LPARAM)0xc01c0001);
    yasl_event e;
    assert(next(s, YASL_EVENT_TEXT, &e) && e.length == 2);
    assert(count_before_marker(s, hwnd, YASL_EVENT_KEY) == 0);
}

static void test_activation_and_capture(yasl_surface *s, HWND hwnd)
{
    SendMessageW(hwnd, WM_ACTIVATE, WA_ACTIVE, 0);
    assert(yasl_surface_get_info(s).state & YASL_STATE_ACTIVATED);
    SendMessageW(hwnd, WM_ACTIVATE, WA_INACTIVE, 0);
    assert(!(yasl_surface_get_info(s).state & YASL_STATE_ACTIVATED));
    SendMessageW(hwnd, WM_ACTIVATE, WA_ACTIVE, 0);

    /* The second press captures again for the same window, which must not end the drag. */
    count_before_marker(s, hwnd, YASL_EVENT_INPUT_RESET);
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 60));
    SendMessageW(hwnd, WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, MAKELPARAM(40, 60));
    SendMessageW(hwnd, WM_RBUTTONUP, MK_LBUTTON, MAKELPARAM(40, 60));
    SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(40, 60));
    assert(count_before_marker(s, hwnd, YASL_EVENT_INPUT_RESET) == 0);
}

static void test_clipboard(yasl_surface *s)
{
    yasl_event e;
    assert(yasl_clipboard_set(YASL_CLIPBOARD, "first\nsecond") == 0);
    assert(yasl_clipboard_request(s, YASL_CLIPBOARD) == 0);
    assert(next(s, YASL_EVENT_CLIPBOARD, &e) && !strcmp(e.text, "first\nsecond"));
}

int main(void)
{
    assert(yasl_init(&(struct yasl_options){.backend = YASL_BACKEND_WIN32}) == 0);
    assert(yasl_get_backend() == YASL_BACKEND_WIN32);
    struct yasl_monitor_info monitor;
    assert(yasl_get_primary_monitor(&monitor) == 0 && monitor.scale > 0.0);

    yasl_surface *s = yasl_surface_create(&(struct yasl_surface_options){
        .title = "YASL – İstanbul", .width = 360, .height = 240, .undecorated = true});
    assert(s && (yasl_surface_get_info(s).state & YASL_STATE_CSD));
    struct yasl_native native;
    assert(yasl_surface_get_native(s, &native) == 0 && IsWindow(native.hwnd));
    assert(!(GetWindowLongPtrW(native.hwnd, GWL_EXSTYLE) & WS_EX_LAYERED));
    WCHAR title[64];
    assert(GetWindowTextW(native.hwnd, title, 64) > 0 && !wcscmp(title, L"YASL – İstanbul"));
    yasl_event e;
    assert(next(s, YASL_EVENT_REFRESH, &e));

    struct yasl_cpu_frame f;
    assert(yasl_cpu_acquire(s, &f) == 0 && !f.preserved);
    assert(f.pixel_width > 0 && f.pixel_height > 0 && f.stride_bytes == f.pixel_width * 4);
    for (int i = 0; i < f.pixel_width * f.pixel_height; i++) f.pixels[i] = 0xff453020u;
    assert(yasl_cpu_commit(s, NULL, 0, 1) == 0);
    assert(yasl_cpu_acquire(s, &f) == 0 && f.preserved && f.pixels[0] == 0xff453020u);
    f.pixels[0] = 0xff00ff00u;
    assert(yasl_cpu_commit(s, &(struct yasl_damage){.width = 1, .height = 1}, 1, 0) == 0);
    assert(yasl_cpu_acquire(s, &f) == 0 && f.preserved);
    assert(yasl_surface_request_size(s, 400, 300) == 0);
    assert(yasl_cpu_commit(s, NULL, 0, 0) == -ESTALE);
    assert(yasl_cpu_acquire(s, &f) == 0 && !f.preserved);
    yasl_cpu_discard(s);

    assert(PostMessageW(native.hwnd, WM_CHAR, 0xd83d, 0));
    assert(PostMessageW(native.hwnd, WM_CHAR, 0xde00, 0));
    assert(next(s, YASL_EVENT_TEXT, &e));
    assert(e.length == 4 && !memcmp(e.text, "\xf0\x9f\x98\x80", 4));
    assert(PostMessageW(native.hwnd, WM_KEYDOWN, VK_LEFT, 0x014b0001));
    assert(next(s, YASL_EVENT_KEY, &e));
    assert(e.key.key == YASL_KEY_LEFT && e.action == YASL_KEY_PRESS);
    assert(PostMessageW(native.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 60)));
    assert(next(s, YASL_EVENT_POINTER, &e) && e.action == YASL_POINTER_DOWN);
    assert(PostMessageW(native.hwnd, WM_LBUTTONUP, 0, MAKELPARAM(40, 60)));
    assert(next(s, YASL_EVENT_POINTER, &e) && e.action == YASL_POINTER_UP);

    const char *cursor = "file:///C:/a%20b/%23name\r\n";
    char path[64];
    assert(yasl_drop_next_path(&cursor, path, sizeof(path)) == strlen("C:/a b/#name"));
    assert(!strcmp(path, "C:/a b/#name"));
    test_popup(s);
    test_commands_are_not_text(s, native.hwnd);
    test_activation_and_capture(s, native.hwnd);
    test_clipboard(s);
    assert(PostMessageW(native.hwnd, WM_CLOSE, 0, 0));
    assert(next(s, YASL_EVENT_CLOSE, &e) && IsWindow(native.hwnd));
    assert(yasl_surface_destroy(s) == 0 && !IsWindow(native.hwnd));
    assert(yasl_shutdown() == 0);
    return 0;
}
