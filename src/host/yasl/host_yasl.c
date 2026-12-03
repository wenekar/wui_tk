/* Translates YASL input into retained UI events. */

#include "wui_tk/host_yasl.h"

#ifdef WUI_TK_ENABLE_YASL
#  include "host/yasl/events.h"
#  include <yasl/yasl.h>
#  include <string.h>

uint32_t wui_tk_yasl_translate_mods(unsigned mods) {
    uint32_t out = 0u;
    if ((mods & YASL_MOD_SHIFT) != 0u) out |= WUI_TK_UI_MOD_SHIFT;
    if ((mods & YASL_MOD_ALT) != 0u) out |= WUI_TK_UI_MOD_ALT;
    if ((mods & YASL_MOD_CTRL) != 0u) out |= WUI_TK_UI_MOD_CTRL;
    if ((mods & YASL_MOD_SUPER) != 0u) out |= WUI_TK_UI_MOD_SUPER;
    return out;
}

wui_tk_ui_key wui_tk_yasl_translate_key(enum yasl_key key, uint32_t *out_text) {
    if (out_text) {
        *out_text = 0u;
    }
    switch (key) {
        case YASL_KEY_LEFT: return WUI_TK_UI_KEY_LEFT;
        case YASL_KEY_RIGHT: return WUI_TK_UI_KEY_RIGHT;
        case YASL_KEY_UP: return WUI_TK_UI_KEY_UP;
        case YASL_KEY_DOWN: return WUI_TK_UI_KEY_DOWN;
        case YASL_KEY_PAGE_UP: return WUI_TK_UI_KEY_PAGE_UP;
        case YASL_KEY_PAGE_DOWN: return WUI_TK_UI_KEY_PAGE_DOWN;
        case YASL_KEY_HOME: return WUI_TK_UI_KEY_HOME;
        case YASL_KEY_END: return WUI_TK_UI_KEY_END;
        case YASL_KEY_BACKSPACE: return WUI_TK_UI_KEY_BACKSPACE;
        case YASL_KEY_DELETE: return WUI_TK_UI_KEY_DELETE;
        case YASL_KEY_INSERT: return WUI_TK_UI_KEY_INSERT;
        case YASL_KEY_ENTER:
        case YASL_KEY_KP_ENTER: return WUI_TK_UI_KEY_ENTER;
        case YASL_KEY_ESCAPE: return WUI_TK_UI_KEY_ESCAPE;
        case YASL_KEY_TAB: return WUI_TK_UI_KEY_TAB;
        case YASL_KEY_MENU: return WUI_TK_UI_KEY_MENU;
        default: break;
    }
    if (key >= YASL_KEY_F1 && key <= YASL_KEY_F25) {
        return (wui_tk_ui_key)(WUI_TK_UI_KEY_F1 + (key - YASL_KEY_F1));
    }
    if (key >= YASL_KEY_F26 && key <= YASL_KEY_F35) {
        return (wui_tk_ui_key)(WUI_TK_UI_KEY_F26 + (key - YASL_KEY_F26));
    }
    if (key >= YASL_KEY_A && key <= YASL_KEY_Z) {
        if (out_text) {
            *out_text = (uint32_t)('a' + (key - YASL_KEY_A));
        }
        return WUI_TK_UI_KEY_CHAR;
    }
    if (key >= 32 && key <= 126) {
        if (out_text) {
            *out_text = (uint32_t)key;
        }
        return WUI_TK_UI_KEY_CHAR;
    }
    return WUI_TK_UI_KEY_NONE;
}

int wui_tk_yasl_translate_button(unsigned button) {
    switch (button) {
        case YASL_BUTTON_PRIMARY: return (int)WUI_TK_POINTER_BUTTON_PRIMARY;
        case YASL_BUTTON_MIDDLE: return (int)WUI_TK_POINTER_BUTTON_MIDDLE;
        case YASL_BUTTON_SECONDARY: return (int)WUI_TK_POINTER_BUTTON_SECONDARY;
        default: return -1;
    }
}

bool wui_tk_host_yasl_translate_event(
    const struct yasl_event *event,
    uint64_t time_ms,
    wui_tk_ui_event *out_event) {
    if (!event || !out_event) {
        return false;
    }
    memset(out_event, 0, sizeof(*out_event));
    out_event->time_ms = time_ms;

    switch (event->type) {
        case YASL_EVENT_POINTER:
            out_event->kind = WUI_TK_EVENT_POINTER;
            out_event->data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)event->x, (int32_t)event->y);
            out_event->data.pointer.mods = wui_tk_yasl_translate_mods(event->mods);
            switch (event->action) {
                case YASL_POINTER_MOVE:
                    out_event->data.pointer.kind = WUI_TK_POINTER_MOTION;
                    return true;
                case YASL_POINTER_DOWN:
                case YASL_POINTER_UP: {
                    int button = wui_tk_yasl_translate_button(event->pointer.button);
                    if (button < 0) {
                        return false;
                    }
                    out_event->data.pointer.kind = event->action == YASL_POINTER_DOWN
                        ? WUI_TK_POINTER_PRESS : WUI_TK_POINTER_RELEASE;
                    out_event->data.pointer.button = (uint32_t)button;
                    out_event->data.pointer.clicks = event->pointer.click_count > UINT8_MAX
                        ? UINT8_MAX : (uint8_t)event->pointer.click_count;
                    return true;
                }
                case YASL_POINTER_LEAVE:
                    out_event->data.pointer.kind = WUI_TK_POINTER_LEAVE;
                    return true;
                default:
                    return false;
            }

        case YASL_EVENT_SCROLL:
            out_event->kind = WUI_TK_EVENT_POINTER;
            out_event->data.pointer.kind = WUI_TK_POINTER_SCROLL;
            out_event->data.pointer.scroll_x = event->scroll.pixels_x != 0.0
                ? (float)event->scroll.pixels_x
                : (float)(event->scroll.lines_x * 24.0);
            out_event->data.pointer.scroll_y = event->scroll.pixels_y != 0.0
                ? (float)event->scroll.pixels_y
                : (float)(event->scroll.lines_y * 24.0);
            out_event->data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)event->x, (int32_t)event->y);
            out_event->data.pointer.mods = wui_tk_yasl_translate_mods(event->mods);
            return true;

        case YASL_EVENT_KEY: {
            uint32_t text = 0u;
            wui_tk_ui_key key = wui_tk_yasl_translate_key(event->key.key, &text);
            if (event->key.codepoint != 0u &&
                (key == WUI_TK_UI_KEY_CHAR || key == WUI_TK_UI_KEY_NONE)) {
                key = WUI_TK_UI_KEY_CHAR;
                text = event->key.codepoint;
            }
            uint32_t mods = wui_tk_yasl_translate_mods(event->mods);
#ifdef __APPLE__
            const wui_tk_edit_bindings bindings = WUI_TK_EDIT_BINDINGS_MACOS;
#else
            const wui_tk_edit_bindings bindings = WUI_TK_EDIT_BINDINGS_DEFAULT;
#endif
            out_event->kind = WUI_TK_EVENT_KEY;
            out_event->data.key.key = (uint8_t)key;
            out_event->data.key.text = text;
            out_event->data.key.mods = mods;
            out_event->data.key.action = event->action == YASL_KEY_PRESS
                ? (uint8_t)WUI_TK_UI_KEY_PRESS
                : (event->action == YASL_KEY_REPEAT
                    ? (uint8_t)WUI_TK_UI_KEY_REPEAT
                    : (uint8_t)WUI_TK_UI_KEY_RELEASE);
            out_event->data.key.pressed =
                (event->action == YASL_KEY_PRESS || event->action == YASL_KEY_REPEAT) ? 1u : 0u;
            out_event->data.key.repeat = (event->action == YASL_KEY_REPEAT) ? 1u : 0u;
            out_event->data.key.edit_unit = (uint8_t)wui_tk_edit_unit_for_mods(mods, bindings);
            out_event->data.key.edit_command = (uint8_t)wui_tk_edit_command_for_key(
                key, text, mods, bindings);
            return true;
        }

        case YASL_EVENT_TEXT:
            out_event->kind = WUI_TK_EVENT_TEXT;
            out_event->data.text = wui_tk_str_from(event->text, event->length);
            return true;

        default:
            return false;
    }
}

#endif
