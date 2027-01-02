#include "platform/win32/window.h"
#include "common/keyboard.h"
#include <imm.h>
#include <stdlib.h>
#include <windowsx.h>

static unsigned modifiers(void)
{
    unsigned mods = 0;
    if (GetKeyState(VK_SHIFT) < 0) mods |= YASL_MOD_SHIFT;
    if (GetKeyState(VK_MENU) < 0) mods |= YASL_MOD_ALT;
    if (GetKeyState(VK_CONTROL) < 0) mods |= YASL_MOD_CTRL;
    if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) mods |= YASL_MOD_SUPER;
    if (GetKeyState(VK_CAPITAL) & 1) mods |= YASL_MOD_CAPS;
    if (GetKeyState(VK_NUMLOCK) & 1) mods |= YASL_MOD_NUM_LOCK;
    if (GetKeyState(VK_SCROLL) & 1) mods |= YASL_MOD_SCROLL_LOCK;
    return mods;
}

/* PC set 1 scan codes identify the key even after a layout change. */
static enum yasl_key physical_key(UINT vk, UINT scan, bool ext)
{
    static const enum yasl_key keys[] = {
        [1] = YASL_KEY_ESCAPE,
        [2] = YASL_KEY_1, YASL_KEY_2, YASL_KEY_3, YASL_KEY_4, YASL_KEY_5, YASL_KEY_6,
        YASL_KEY_7, YASL_KEY_8, YASL_KEY_9, YASL_KEY_0, YASL_KEY_MINUS, YASL_KEY_EQUAL,
        YASL_KEY_BACKSPACE, YASL_KEY_TAB,
        [16] = YASL_KEY_Q, YASL_KEY_W, YASL_KEY_E, YASL_KEY_R, YASL_KEY_T, YASL_KEY_Y,
        YASL_KEY_U, YASL_KEY_I, YASL_KEY_O, YASL_KEY_P, YASL_KEY_LEFT_BRACKET,
        YASL_KEY_RIGHT_BRACKET, YASL_KEY_ENTER, YASL_KEY_LEFT_CONTROL,
        [30] = YASL_KEY_A, YASL_KEY_S, YASL_KEY_D, YASL_KEY_F, YASL_KEY_G, YASL_KEY_H,
        YASL_KEY_J, YASL_KEY_K, YASL_KEY_L, YASL_KEY_SEMICOLON, YASL_KEY_APOSTROPHE,
        YASL_KEY_GRAVE, YASL_KEY_LEFT_SHIFT, YASL_KEY_BACKSLASH,
        [44] = YASL_KEY_Z, YASL_KEY_X, YASL_KEY_C, YASL_KEY_V, YASL_KEY_B, YASL_KEY_N,
        YASL_KEY_M, YASL_KEY_COMMA, YASL_KEY_PERIOD, YASL_KEY_SLASH, YASL_KEY_RIGHT_SHIFT,
        YASL_KEY_KP_MULTIPLY, YASL_KEY_LEFT_ALT, YASL_KEY_SPACE, YASL_KEY_CAPS_LOCK,
        [70] = YASL_KEY_SCROLL_LOCK, YASL_KEY_KP_7, YASL_KEY_KP_8, YASL_KEY_KP_9,
        YASL_KEY_KP_SUBTRACT, YASL_KEY_KP_4, YASL_KEY_KP_5, YASL_KEY_KP_6, YASL_KEY_KP_ADD,
        YASL_KEY_KP_1, YASL_KEY_KP_2, YASL_KEY_KP_3, YASL_KEY_KP_0, YASL_KEY_KP_DECIMAL,
        [86] = YASL_KEY_ISO_BACKSLASH,
    };
    if (!ext && scan < sizeof(keys) / sizeof(*keys) && keys[scan]) return keys[scan];
    if (vk >= VK_F1 && vk <= VK_F24) return (enum yasl_key)(YASL_KEY_F1 + vk - VK_F1);
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return (enum yasl_key)vk;
    switch (vk) {
    case VK_RETURN: return ext ? YASL_KEY_KP_ENTER : YASL_KEY_ENTER;
    case VK_ESCAPE: return YASL_KEY_ESCAPE;
    case VK_BACK: return YASL_KEY_BACKSPACE;
    case VK_TAB: return YASL_KEY_TAB;
    case VK_SPACE: return YASL_KEY_SPACE;
    case VK_CONTROL: return ext ? YASL_KEY_RIGHT_CONTROL : YASL_KEY_LEFT_CONTROL;
    case VK_MENU: return ext ? YASL_KEY_RIGHT_ALT : YASL_KEY_LEFT_ALT;
    case VK_LWIN: return YASL_KEY_LEFT_SUPER;
    case VK_RWIN: return YASL_KEY_RIGHT_SUPER;
    case VK_APPS: return YASL_KEY_MENU;
    case VK_INSERT: return YASL_KEY_INSERT;
    case VK_DELETE: return YASL_KEY_DELETE;
    case VK_HOME: return YASL_KEY_HOME;
    case VK_END: return YASL_KEY_END;
    case VK_NEXT: return YASL_KEY_PAGE_DOWN;
    case VK_PRIOR: return YASL_KEY_PAGE_UP;
    case VK_UP: return YASL_KEY_UP;
    case VK_LEFT: return YASL_KEY_LEFT;
    case VK_DOWN: return YASL_KEY_DOWN;
    case VK_RIGHT: return YASL_KEY_RIGHT;
    case VK_NUMLOCK: return YASL_KEY_NUM_LOCK;
    case VK_DIVIDE: return YASL_KEY_KP_DIVIDE;
    case VK_PAUSE: return YASL_KEY_PAUSE;
    case VK_SNAPSHOT: return YASL_KEY_PRINT_SCREEN;
    case VK_VOLUME_UP: return YASL_KEY_VOLUME_UP;
    case VK_VOLUME_DOWN: return YASL_KEY_VOLUME_DOWN;
    case VK_VOLUME_MUTE: return YASL_KEY_MUTE;
    case VK_MEDIA_PLAY_PAUSE: return YASL_KEY_MEDIA_PLAY_PAUSE;
    case VK_MEDIA_STOP: return YASL_KEY_MEDIA_STOP;
    case VK_MEDIA_NEXT_TRACK: return YASL_KEY_MEDIA_NEXT;
    case VK_MEDIA_PREV_TRACK: return YASL_KEY_MEDIA_PREVIOUS;
    default: return YASL_KEY_UNKNOWN;
    }
}

static uint32_t key_label(UINT vk, UINT scan, bool shift)
{
    BYTE state[256] = {0};
    WCHAR units[4];
    if (shift) state[VK_SHIFT] = 0x80;
    /* Bit 2 prevents a label query from consuming a pending dead key. */
    int n = ToUnicodeEx(vk, scan, state, units, 4, 4, GetKeyboardLayout(0));
    return n == 1 || n == -1 ? yasl_private_key_label(units[0]) : 0;
}

static void push(struct win32_surface *w, struct yasl_private_event e)
{
    e.surface = &w->base;
    input_queue_push(&w->base.input, &e);
}

static void key_event(struct win32_surface *w, UINT vk, LPARAM lp, bool up)
{
    w->command_key = false;
    /* Injected text. WM_CHAR delivers it, and lp holds a character instead of a scan code. */
    if (vk == VK_PACKET) return;
    UINT scan = (lp >> 16) & 255u;
    bool extended = (lp & (1u << 24)) != 0;
    bool altgr = GetKeyState(VK_RMENU) < 0 && GetKeyState(VK_CONTROL) < 0;
    struct yasl_private_key_event key = {
        .key = physical_key(vk, scan, extended),
        .action = up ? YASL_KEY_RELEASE : lp & (1u << 30) ? YASL_KEY_REPEAT : YASL_KEY_PRESS,
        .mods = modifiers(), .native_code = scan | (extended ? 0xe000u : 0),
        .codepoint = key_label(vk, scan, false), .shifted = key_label(vk, scan, true),
        .consumed_mods = altgr ? YASL_MOD_CTRL | YASL_MOD_ALT : 0};
    if (w->composing || vk == VK_PROCESSKEY)
        key.text_input = YASL_KEY_TEXT_COMPOSITION;
    else if (!altgr && (key.mods & (YASL_MOD_CTRL | YASL_MOD_ALT | YASL_MOD_SUPER)))
        key.text_input = YASL_KEY_TEXT_NONE;
    /* Ctrl+Space also generates a space. Left Ctrl+Alt can stand in for AltGr and type text. */
    w->command_key = !up && key.text_input == YASL_KEY_TEXT_NONE && !(key.mods & YASL_MOD_ALT);
    push(w, (struct yasl_private_event){.type = YASL_PRIVATE_EVENT_KEY, .key = key});
}

static void commit(struct win32_surface *w, const WCHAR *units, int count)
{
    char local[8];
    int bytes = WideCharToMultiByte(CP_UTF8, 0, units, count, local, sizeof(local) - 1, NULL, NULL);
    char *text = local;
    if (bytes > 0) local[bytes] = 0;
    else if (count > 0) text = win32_utf8(units, count);
    else return;
    if (text) push(w, (struct yasl_private_event){.type = YASL_PRIVATE_EVENT_TEXT,
        .text = {.data = text, .len = bytes > 0 ? (size_t)bytes : strlen(text)}});
    if (text != local) free(text);
}

static void character(struct win32_surface *w, uint32_t cp)
{
    if (cp >= 0xd800 && cp <= 0xdbff) {
        w->high_surrogate = (WCHAR)cp;
        return;
    }
    WCHAR high = w->high_surrogate;
    w->high_surrogate = 0;
    if (cp < 0x20 || (cp >= 0x7f && cp <= 0x9f) || cp > 0x10ffff) return;
    if (cp > 0xffff) {
        cp -= 0x10000;
        high = (WCHAR)(0xd800 + (cp >> 10));
        cp = 0xdc00 + (cp & 1023);
    }
    WCHAR pair[] = {high, (WCHAR)cp};
    if (high && cp >= 0xdc00 && cp <= 0xdfff) commit(w, pair, 2);
    else commit(w, pair + 1, 1);
}

static void pointer_event(struct win32_surface *w, UINT msg, WPARAM wp, LPARAM lp)
{
    struct yasl_private_event e = {.type = YASL_PRIVATE_EVENT_POINTER_MOTION};
    struct yasl_private_pointer_event *p = &e.pointer;
    POINT at = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    p->mods = modifiers();
    if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
        ScreenToClient(w->hwnd, &at);
        double steps = GET_WHEEL_DELTA_WPARAM(wp) / (double)WHEEL_DELTA;
        e.type = YASL_PRIVATE_EVENT_POINTER_SCROLL;
        if (msg == WM_MOUSEWHEEL) p->scroll.y = -steps;
        else p->scroll.x = steps;
        p->scroll_valid = YASL_PRIVATE_SCROLL_LINES;
        p->scroll_source = YASL_SCROLL_WHEEL;
        p->scroll_phase = YASL_SCROLL_UPDATE;
    } else if (msg == WM_MOUSEMOVE) {
        if (!w->tracking) {
            TRACKMOUSEEVENT tracking = {.cbSize = sizeof(tracking), .dwFlags = TME_LEAVE,
                                        .hwndTrack = w->hwnd};
            w->tracking = TrackMouseEvent(&tracking) != FALSE;
        }
    } else if (msg == WM_MOUSELEAVE) {
        w->tracking = false;
        at.x = w->base.input.last_pos.x;
        at.y = w->base.input.last_pos.y;
        e.type = YASL_PRIVATE_EVENT_POINTER_LEAVE;
    } else {
        bool down = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN ||
                    msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN;
        e.type = down ? YASL_PRIVATE_EVENT_POINTER_DOWN : YASL_PRIVATE_EVENT_POINTER_UP;
        if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) p->button = YASL_PRIVATE_BUTTON_SECONDARY;
        else if (msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP) p->button = YASL_PRIVATE_BUTTON_MIDDLE;
        else if (msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP)
            p->button = GET_XBUTTON_WPARAM(wp) == XBUTTON1
                ? YASL_PRIVATE_BUTTON_BACK : YASL_PRIVATE_BUTTON_FORWARD;
        else p->button = YASL_PRIVATE_BUTTON_PRIMARY;
        if (down) {
            SetCapture(w->hwnd);
            DWORD now = (DWORD)GetMessageTime();
            bool again = p->button == w->click_button && now - w->click_ms <= GetDoubleClickTime() &&
                abs(at.x - w->click.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
                abs(at.y - w->click.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2;
            w->click_count = again ? w->click_count + 1 : 1;
            w->click_ms = now;
            w->click_button = p->button;
            w->click = at;
        }
        p->click_count = w->click_count;
    }
    p->pos = (struct yasl_private_vector2i){at.x, at.y};
    push(w, e);
    if (e.type == YASL_PRIVATE_EVENT_POINTER_UP && !w->base.input.buttons &&
        GetCapture() == w->hwnd) ReleaseCapture();
}

static void clear_composition(struct win32_surface *w)
{
    if (w->preedit) {
        free(w->preedit);
        w->preedit = NULL;
        yasl_private_surface_notify_composition(&w->base, "", -1, -1);
    }
    w->composing = false;
}

static void composition(struct win32_surface *w, HIMC context, DWORD kind)
{
    LONG bytes = ImmGetCompositionStringW(context, kind, NULL, 0);
    if (bytes <= 0) {
        clear_composition(w);
        return;
    }
    WCHAR *units = malloc((size_t)bytes);
    if (!units) return;
    LONG got = ImmGetCompositionStringW(context, kind, units, (DWORD)bytes);
    if (got > 0 && got <= bytes) {
        int count = got / (int)sizeof(*units);
        if (kind == GCS_RESULTSTR) {
            clear_composition(w);
            commit(w, units, count);
        } else {
            LONG caret = ImmGetCompositionStringW(context, GCS_CURSORPOS, NULL, 0);
            int offset = caret > 0 && caret <= count ?
                WideCharToMultiByte(CP_UTF8, 0, units, caret, NULL, 0, NULL, NULL) : 0;
            char *text = win32_utf8(units, count);
            if (text) {
                free(w->preedit);
                w->preedit = text;
                w->preedit_caret = offset;
                w->composing = true;
                yasl_private_surface_notify_composition(&w->base, text, offset, offset);
            }
        }
    }
    free(units);
}

void win32_ime_caret(struct yasl_surface *s, struct yasl_private_rect2i caret)
{
    HWND hwnd = s->native_handle;
    HIMC context = ImmGetContext(hwnd);
    if (!context) return;
    COMPOSITIONFORM composition_form = {.dwStyle = CFS_POINT,
                                         .ptCurrentPos = {caret.x, caret.y}};
    CANDIDATEFORM candidates = {.dwStyle = CFS_EXCLUDE,
        .ptCurrentPos = {caret.x, caret.y + caret.height},
        .rcArea = {caret.x, caret.y, caret.x + caret.width, caret.y + caret.height}};
    ImmSetCompositionWindow(context, &composition_form);
    ImmSetCandidateWindow(context, &candidates);
    ImmReleaseContext(hwnd, context);
}

bool win32_text_input(struct yasl_surface *s)
{
    if (!s->text_input_active) clear_composition((struct win32_surface *)s);
    return ImmAssociateContextEx(s->native_handle, NULL, s->text_input_active ? IACE_DEFAULT : 0) != FALSE;
}

LRESULT win32_input(struct win32_surface *w, UINT msg, WPARAM wp, LPARAM lp, bool *handled)
{
    *handled = true;
    switch (msg) {
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        if (msg == WM_KILLFOCUS) {
            clear_composition(w);
            w->high_surrogate = 0;
        }
        push(w, (struct yasl_private_event){.type = YASL_PRIVATE_EVENT_FOCUS,
                                             .focus.focused = msg == WM_SETFOCUS});
        *handled = false;
        break;
    case WM_CAPTURECHANGED:
        /* A second button press captures again for the same window. */
        if (w->base.input.buttons && (HWND)lp != w->hwnd)
            push(w, (struct yasl_private_event){.type = YASL_PRIVATE_EVENT_INPUT_RESET});
        break;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP:
    case WM_XBUTTONDOWN: case WM_XBUTTONUP:
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
        pointer_event(w, msg, wp, lp);
        return msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP;
    case WM_SYSKEYDOWN: case WM_KEYDOWN:
    case WM_SYSKEYUP: case WM_KEYUP:
        key_event(w, (UINT)wp, lp, msg == WM_KEYUP || msg == WM_SYSKEYUP);
        if (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) *handled = false;
        break;
    case WM_UNICHAR:
        if (wp == UNICODE_NOCHAR) return TRUE;
        character(w, (uint32_t)wp);
        break;
    case WM_CHAR:
        if (!w->command_key) character(w, (uint32_t)wp);
        break;
    case WM_IME_SETCONTEXT:
        return DefWindowProcW(w->hwnd, msg, wp, lp & ~ISC_SHOWUICOMPOSITIONWINDOW);
    case WM_IME_STARTCOMPOSITION:
        w->composing = true;
        break;
    case WM_IME_ENDCOMPOSITION:
        clear_composition(w);
        break;
    case WM_IME_COMPOSITION: {
        HIMC context = ImmGetContext(w->hwnd);
        if (context) {
            if (lp & GCS_RESULTSTR) composition(w, context, GCS_RESULTSTR);
            if (lp & (GCS_COMPSTR | GCS_CURSORPOS)) composition(w, context, GCS_COMPSTR);
            ImmReleaseContext(w->hwnd, context);
        }
        break;
    }
    default:
        *handled = false;
        break;
    }
    return 0;
}
