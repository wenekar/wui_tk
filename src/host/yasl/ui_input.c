/*
 * Step 2 of the input path.
 *
 * It turns an input event into a UI event. Step 1 is `native_input.c`. Step 3
 * is `ui_route.c`.
 */

#include "host/yasl/ui_input_internal.h"
#include "host/yasl/native_input_internal.h"

static wui_tk_ui_key_action key_action(wui_tk_input_action action)
{
    switch (action) {
    case WUI_TK_INPUT_REPEAT:  return WUI_TK_UI_KEY_REPEAT;
    case WUI_TK_INPUT_RELEASE: return WUI_TK_UI_KEY_RELEASE;
    default:                   return WUI_TK_UI_KEY_PRESS;
    }
}

static wui_tk_key_event raw_key_from_input(const wui_tk_input_key_event *ev)
{
    wui_tk_key_event out = { .key = WUI_TK_UI_KEY_NONE };
    if (!ev) {
        return out;
    }
    out.mods = ev->mods;
#if defined(__APPLE__)
    out.edit_unit = (uint8_t)wui_tk_edit_unit_for_mods(out.mods, WUI_TK_EDIT_BINDINGS_MACOS);
#else
    out.edit_unit = (uint8_t)wui_tk_edit_unit_for_mods(out.mods, WUI_TK_EDIT_BINDINGS_DEFAULT);
#endif
    out.action = (uint8_t)key_action(ev->action);
    out.pressed = (out.action != WUI_TK_UI_KEY_RELEASE) ? 1u : 0u;
    out.repeat = (out.action == WUI_TK_UI_KEY_REPEAT) ? 1u : 0u;
    out.native = ev;
    switch (ev->key) {
    case WUI_TK_INPUT_KEY_RETURN:
    case WUI_TK_INPUT_KEY_KP_ENTER:
        out.key = WUI_TK_UI_KEY_ENTER;
        return out;
    case WUI_TK_INPUT_KEY_ESCAPE:    out.key = WUI_TK_UI_KEY_ESCAPE;    return out;
    case WUI_TK_INPUT_KEY_TAB:       out.key = WUI_TK_UI_KEY_TAB;       return out;
    case WUI_TK_INPUT_KEY_BACKSPACE: out.key = WUI_TK_UI_KEY_BACKSPACE; return out;
    case WUI_TK_INPUT_KEY_DELETE:
    case WUI_TK_INPUT_KEY_KP_DELETE:
        out.key = WUI_TK_UI_KEY_DELETE;
        return out;
    case WUI_TK_INPUT_KEY_UP:
    case WUI_TK_INPUT_KEY_KP_UP:     out.key = WUI_TK_UI_KEY_UP;        return out;
    case WUI_TK_INPUT_KEY_DOWN:
    case WUI_TK_INPUT_KEY_KP_DOWN:   out.key = WUI_TK_UI_KEY_DOWN;      return out;
    case WUI_TK_INPUT_KEY_LEFT:
    case WUI_TK_INPUT_KEY_KP_LEFT:   out.key = WUI_TK_UI_KEY_LEFT;      return out;
    case WUI_TK_INPUT_KEY_RIGHT:
    case WUI_TK_INPUT_KEY_KP_RIGHT:  out.key = WUI_TK_UI_KEY_RIGHT;     return out;
    case WUI_TK_INPUT_KEY_HOME:
    case WUI_TK_INPUT_KEY_KP_HOME:   out.key = WUI_TK_UI_KEY_HOME;      return out;
    case WUI_TK_INPUT_KEY_END:
    case WUI_TK_INPUT_KEY_KP_END:    out.key = WUI_TK_UI_KEY_END;       return out;
    case WUI_TK_INPUT_KEY_PAGE_UP:
    case WUI_TK_INPUT_KEY_KP_PAGE_UP:
        out.key = WUI_TK_UI_KEY_PAGE_UP;
        return out;
    case WUI_TK_INPUT_KEY_PAGE_DOWN:
    case WUI_TK_INPUT_KEY_KP_PAGE_DOWN:
        out.key = WUI_TK_UI_KEY_PAGE_DOWN;
        return out;
    case WUI_TK_INPUT_KEY_INSERT:
    case WUI_TK_INPUT_KEY_KP_INSERT:
        out.key = WUI_TK_UI_KEY_INSERT;
        return out;
    default:
        break;
    }
    if (ev->key >= WUI_TK_INPUT_KEY_F1 && ev->key <= WUI_TK_INPUT_KEY_F35) {
        out.key = (uint8_t)(WUI_TK_UI_KEY_F1 + (ev->key - WUI_TK_INPUT_KEY_F1));
        return out;
    }
    if (ev->key >= WUI_TK_INPUT_KEY_KP_0 && ev->key <= WUI_TK_INPUT_KEY_KP_BEGIN) {
        out.key = (uint8_t)(WUI_TK_UI_KEY_KP_0 + (ev->key - WUI_TK_INPUT_KEY_KP_0));
        return out;
    }
    if (ev->key >= WUI_TK_INPUT_KEY_CAPS_LOCK && ev->key <= WUI_TK_INPUT_KEY_ISO_LEVEL5_SHIFT) {
        out.key = (uint8_t)(WUI_TK_UI_KEY_CAPS_LOCK + (ev->key - WUI_TK_INPUT_KEY_CAPS_LOCK));
        return out;
    }
    if (ev->codepoint || ev->shifted) {
        out.key = WUI_TK_UI_KEY_CHAR;
        bool letter = wui_tk_yasl_input_key_is_letter(ev->codepoint, ev->shifted);
        bool shift = (ev->mods & WUI_TK_INPUT_MOD_SHIFT) != 0;
        bool caps = (ev->mods & WUI_TK_INPUT_MOD_CAPS) != 0;
        if (wui_tk_yasl_input_key_selects_shifted(letter, shift, caps) && ev->shifted) {
            out.text = ev->shifted;
        } else {
            out.text = ev->codepoint ? ev->codepoint : ev->shifted;
        }
    }
    return out;
}

wui_tk_key_event wui_tk_yasl_ui_key_from_input(const wui_tk_input_key_event *ev)
{
    wui_tk_key_event out = raw_key_from_input(ev);
#if defined(__APPLE__)
    wui_tk_edit_bindings bindings = WUI_TK_EDIT_BINDINGS_MACOS;
#else
    wui_tk_edit_bindings bindings = WUI_TK_EDIT_BINDINGS_DEFAULT;
#endif
    out.edit_command = (uint8_t)wui_tk_edit_command_for_key(
        (wui_tk_ui_key)out.key, out.text, out.mods, bindings);
    out.text_deferred = (ev && ev->text_deferred) ? 1u : 0u;
    return out;
}

wui_tk_pointer_event wui_tk_yasl_ui_pointer_from_input(
    const wui_tk_input_mouse_event *ev)
{
    wui_tk_pointer_event out = {0};
    if (!ev) {
        return out;
    }
    out.pos = ev->pos;
    out.button = (uint32_t)ev->button;
    out.scroll_lines = ev->scroll_lines;
    out.scroll_delta = ev->scroll_delta;
    out.scroll_x = ev->scroll_x;
    out.scroll_y = ev->scroll_y;
    out.scroll_is_distance = ev->scroll_is_distance;
    out.mods = ev->mods;
    out.device = ev->device;
    out.clicks = ev->clicks;
    out.notches = ev->notches;
    out.pen = ev->pen;
    switch (ev->kind) {
    case WUI_TK_PTR_PRESS:   out.kind = WUI_TK_POINTER_PRESS; break;
    case WUI_TK_PTR_RELEASE: out.kind = WUI_TK_POINTER_RELEASE; break;
    case WUI_TK_PTR_MOTION:  out.kind = WUI_TK_POINTER_MOTION; break;
    case WUI_TK_PTR_SCROLL:  out.kind = WUI_TK_POINTER_SCROLL; break;
    case WUI_TK_PTR_LEAVE:   out.kind = WUI_TK_POINTER_LEAVE; break;
    }
    return out;
}
