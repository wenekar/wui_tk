/* SDL3 retained event translation, wake latch, resize pacer, clipboard, IME, cursor, and Vulkan host. */

#include "wui_tk/host_sdl3.h"
#include "wui_tk/unicode.h"

#include <SDL3/SDL.h>
#if defined(WUI_TK_ENABLE_VULKAN) || (defined(__has_include) && __has_include(<vulkan/vulkan.h>))
#  define WUI_TK_SDL3_HAS_VULKAN 1
#  include <SDL3/SDL_vulkan.h>
#endif

#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static atomic_bool g_hs3_wake_pending = false;

static uint32_t hs3_translate_ui_mods(SDL_Keymod m) {
    uint32_t out = 0u;
    if ((m & SDL_KMOD_SHIFT) != 0) out |= WUI_TK_UI_MOD_SHIFT;
    if ((m & SDL_KMOD_ALT) != 0) out |= WUI_TK_UI_MOD_ALT;
    if ((m & SDL_KMOD_CTRL) != 0) out |= WUI_TK_UI_MOD_CTRL;
    if ((m & SDL_KMOD_GUI) != 0) out |= WUI_TK_UI_MOD_SUPER;
    return out;
}

static wui_tk_ui_key hs3_translate_ui_key(SDL_Keycode key, uint32_t *out_text) {
    if (out_text) {
        *out_text = 0u;
    }
    switch (key) {
        case SDLK_LEFT: return WUI_TK_UI_KEY_LEFT;
        case SDLK_RIGHT: return WUI_TK_UI_KEY_RIGHT;
        case SDLK_UP: return WUI_TK_UI_KEY_UP;
        case SDLK_DOWN: return WUI_TK_UI_KEY_DOWN;
        case SDLK_PAGEUP: return WUI_TK_UI_KEY_PAGE_UP;
        case SDLK_PAGEDOWN: return WUI_TK_UI_KEY_PAGE_DOWN;
        case SDLK_HOME: return WUI_TK_UI_KEY_HOME;
        case SDLK_END: return WUI_TK_UI_KEY_END;
        case SDLK_BACKSPACE: return WUI_TK_UI_KEY_BACKSPACE;
        case SDLK_DELETE: return WUI_TK_UI_KEY_DELETE;
        case SDLK_INSERT: return WUI_TK_UI_KEY_INSERT;
        case SDLK_RETURN:
        case SDLK_KP_ENTER: return WUI_TK_UI_KEY_ENTER;
        case SDLK_ESCAPE: return WUI_TK_UI_KEY_ESCAPE;
        case SDLK_TAB: return WUI_TK_UI_KEY_TAB;
        case SDLK_F1: return WUI_TK_UI_KEY_F1;
        case SDLK_F2: return WUI_TK_UI_KEY_F2;
        case SDLK_F3: return WUI_TK_UI_KEY_F3;
        case SDLK_F4: return WUI_TK_UI_KEY_F4;
        case SDLK_F5: return WUI_TK_UI_KEY_F5;
        case SDLK_F6: return WUI_TK_UI_KEY_F6;
        case SDLK_F7: return WUI_TK_UI_KEY_F7;
        case SDLK_F8: return WUI_TK_UI_KEY_F8;
        case SDLK_F9: return WUI_TK_UI_KEY_F9;
        case SDLK_F10: return WUI_TK_UI_KEY_F10;
        case SDLK_F11: return WUI_TK_UI_KEY_F11;
        case SDLK_F12: return WUI_TK_UI_KEY_F12;
        case SDLK_APPLICATION: return WUI_TK_UI_KEY_MENU;
        default: break;
    }
    if ((key & (SDLK_SCANCODE_MASK | SDLK_EXTENDED_MASK)) == 0u &&
        key >= 32u && key != 127u && key <= 0x10FFFFu) {
        if (out_text) {
            *out_text = (uint32_t)key;
        }
        return WUI_TK_UI_KEY_CHAR;
    }
    return WUI_TK_UI_KEY_NONE;
}

static int hs3_translate_button(uint8_t btn) {
    if (btn == SDL_BUTTON_LEFT) return (int)WUI_TK_POINTER_BUTTON_PRIMARY;
    if (btn == SDL_BUTTON_MIDDLE) return (int)WUI_TK_POINTER_BUTTON_MIDDLE;
    if (btn == SDL_BUTTON_RIGHT) return (int)WUI_TK_POINTER_BUTTON_SECONDARY;
    return -1;
}

void wui_tk_host_sdl3_destroy(wui_tk_host_sdl3_state *state) {
    if (!state) {
        return;
    }
    for (size_t i = 0u; i < 9u; i++) {
        if (state->sdl_cursors[i]) {
            SDL_DestroyCursor((SDL_Cursor *)state->sdl_cursors[i]);
            state->sdl_cursors[i] = NULL;
        }
    }
    memset(state, 0, sizeof(*state));
}

static float hs3_surface_dpr(wui_tk_host_sdl3_surface_state *state) {
    if (state->window) {
        wui_tk_vec2f logical = wui_tk_vec2f_make(0.0f, 0.0f);
        float dpr = 1.0f;
        wui_tk_host_sdl3_update_display_scale(state->window, &logical, &dpr);
        state->dpr = dpr;
        return dpr;
    }
    return (isfinite(state->dpr) && state->dpr > 0.0f) ? state->dpr : 1.0f;
}

static wui_tk_vec2i hs3_window_pixel_size(struct SDL_Window *window) {
    int pw = 0;
    int ph = 0;
    if (window && SDL_GetWindowSizeInPixels(window, &pw, &ph) && pw > 0 && ph > 0) {
        return wui_tk_vec2i_make(pw, ph);
    }
    int lw = 0;
    int lh = 0;
    if (window && SDL_GetWindowSize(window, &lw, &lh) && lw > 0 && lh > 0) {
        return wui_tk_vec2i_make(lw, lh);
    }
    return wui_tk_vec2i_make(0, 0);
}

static void hs3_surface_copy(void *userdata, wui_tk_str text) {
    (void)userdata;
    wui_tk_host_sdl3_set_clipboard_text(text);
}

static void hs3_surface_paste(void *userdata) {
    wui_tk_host_sdl3_surface_state *state = (wui_tk_host_sdl3_surface_state *)userdata;
    if (state) {
        state->paste_pending = true;
    }
}

static uint32_t hs3_surface_double_click_interval(void *userdata) {
    wui_tk_host_sdl3_surface_state *state = (wui_tk_host_sdl3_surface_state *)userdata;
    if (!state) {
        return WUI_TK_DOUBLE_CLICK_FALLBACK_MS;
    }
    if (!state->double_click_queried) {
        state->double_click_queried = true;
        uint32_t ms = wui_tk_platform_double_click_ms();
        state->double_click_ms = (ms > 0u && ms <= 10000u)
            ? ms : WUI_TK_DOUBLE_CLICK_FALLBACK_MS;
    }
    return state->double_click_ms;
}

static void hs3_surface_text_input(void *userdata, const wui_tk_text_input *input) {
    wui_tk_host_sdl3_surface_state *state = (wui_tk_host_sdl3_surface_state *)userdata;
    if (!state) {
        return;
    }
    if (!input) {
        state->text_input_active = false;
        if (state->window && SDL_TextInputActive(state->window)) {
            (void)SDL_StopTextInput(state->window);
        }
        return;
    }
    state->text_input_active = true;
    if (!state->window) {
        return;
    }
    int32_t x = (int32_t)lroundf(input->caret_x);
    int32_t y = (int32_t)lroundf(input->caret_y);
    int32_t w = (int32_t)lroundf(input->caret_width);
    int32_t h = (int32_t)lroundf(input->caret_height);
    wui_tk_rect2i rect = wui_tk_rect2i_make(x, y, w > 0 ? w : 1, h > 0 ? h : 1);
    wui_tk_host_sdl3_set_text_input_rect(state->window, rect, 0);
}

static int32_t hs3_ime_offset(wui_tk_str text, int32_t characters) {
    size_t offset = 0u;
    for (int32_t i = 0; i < characters && offset < text.len; ++i) {
        uint32_t codepoint = 0u;
        int bytes = wui_tk_utf8_decode_one(
            wui_tk_str_from(text.data + offset, text.len - offset), &codepoint);
        offset += bytes > 0 ? (size_t)bytes : 1u;
    }
    return offset <= (size_t)INT32_MAX ? (int32_t)offset : INT32_MAX;
}

static float hs3_clamp_scroll(float lines) {
    if (!isfinite(lines)) {
        return 0.0f;
    }
    float limit = (float)WUI_TK_INPUT_SCROLL_MAX_LINES;
    if (lines > limit) {
        return limit;
    }
    if (lines < -limit) {
        return -limit;
    }
    return lines;
}

static void hs3_map_keypad(SDL_Keycode key, SDL_Keymod mod, wui_tk_key_event *out) {
    uint32_t ch = 0u;
    switch (key) {
        case SDLK_KP_PLUS: ch = '+'; break;
        case SDLK_KP_MINUS: ch = '-'; break;
        case SDLK_KP_MULTIPLY: ch = '*'; break;
        case SDLK_KP_DIVIDE: ch = '/'; break;
        case SDLK_KP_EQUALS: ch = '='; break;
        case SDLK_KP_0: ch = '0'; break;
        case SDLK_KP_1: if ((mod & SDL_KMOD_NUM) != 0) ch = '1'; break;
        case SDLK_KP_2: if ((mod & SDL_KMOD_NUM) != 0) ch = '2'; break;
        case SDLK_KP_3: if ((mod & SDL_KMOD_NUM) != 0) ch = '3'; break;
        case SDLK_KP_4: if ((mod & SDL_KMOD_NUM) != 0) ch = '4'; break;
        case SDLK_KP_5: if ((mod & SDL_KMOD_NUM) != 0) ch = '5'; break;
        case SDLK_KP_6: if ((mod & SDL_KMOD_NUM) != 0) ch = '6'; break;
        case SDLK_KP_7: if ((mod & SDL_KMOD_NUM) != 0) ch = '7'; break;
        case SDLK_KP_8: if ((mod & SDL_KMOD_NUM) != 0) ch = '8'; break;
        case SDLK_KP_9: if ((mod & SDL_KMOD_NUM) != 0) ch = '9'; break;
        case SDLK_KP_PERIOD:
        case SDLK_KP_DECIMAL:
            if ((mod & SDL_KMOD_NUM) != 0) ch = '.';
            break;
        default: break;
    }
    if (ch != 0u) {
        out->key = (uint8_t)WUI_TK_UI_KEY_CHAR;
        out->text = ch;
    }
}

static void hs3_flush_paste(
    wui_tk_host_sdl3_surface_state *state,
    struct wui_tk_surface *surface,
    uint64_t now) {
    if (!state->paste_pending) {
        return;
    }
    state->paste_pending = false;
    char *text = SDL_GetClipboardText();
    wui_tk_str paste = wui_tk_cstr(text);
    wui_tk_ui_event ev = wui_tk_ui_event_paste(paste.data, paste.len, now);
    (void)wui_tk_surface_dispatch(surface, &ev);
    SDL_free(text);
}

wui_tk_surface_host wui_tk_host_sdl3_surface_host(
    wui_tk_host_sdl3_surface_state *state,
    struct SDL_Window *window) {
    if (!state) {
        return (wui_tk_surface_host){0};
    }
    memset(state, 0, sizeof(*state));
    state->window = window;
    state->dpr = 1.0f;
    if (window) {
        (void)hs3_surface_dpr(state);
    }
    return (wui_tk_surface_host){
        .copy_text = hs3_surface_copy,
        .paste_text = hs3_surface_paste,
        .set_text_input = hs3_surface_text_input,
        .double_click_interval_ms = hs3_surface_double_click_interval,
        .userdata = state,
    };
}

bool wui_tk_host_sdl3_dispatch_surface_event(
    wui_tk_host_sdl3_surface_state *state,
    struct wui_tk_surface *surface,
    const union SDL_Event *event) {
    if (!state || !surface || !event) {
        return false;
    }
    if (event->type == SDL_EVENT_WINDOW_RESIZED ||
        event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
        event->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
        float dpr = hs3_surface_dpr(state);
        wui_tk_vec2i size = wui_tk_vec2i_make(0, 0);
        if (state->window) {
            size = hs3_window_pixel_size(state->window);
        } else if (event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            size = wui_tk_vec2i_make(event->window.data1, event->window.data2);
        } else if (event->type == SDL_EVENT_WINDOW_RESIZED) {
            size = wui_tk_vec2i_make(
                (int32_t)lroundf((float)event->window.data1 * dpr),
                (int32_t)lroundf((float)event->window.data2 * dpr));
        }
        if (size.x > 0 && size.y > 0) {
            wui_tk_surface_resize(surface, size);
        }
        if (event->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
            wui_tk_css_scale_ctx scale = wui_tk_surface_scale(surface);
            scale.dpi_scale = dpr;
            wui_tk_surface_set_scale(surface, scale);
        }
        return true;
    }

    uint64_t now = wui_tk_time_now_ns() / UINT64_C(1000000);
    if (event->type == SDL_EVENT_DROP_FILE) {
        if (event->drop.data && event->drop.data[0]) {
            float dpr = hs3_surface_dpr(state);
            wui_tk_vec2i pos = wui_tk_vec2i_make(
                (int32_t)lroundf(event->drop.x * dpr),
                (int32_t)lroundf(event->drop.y * dpr));
            wui_tk_str path = wui_tk_cstr(event->drop.data);
            wui_tk_ui_event drop = wui_tk_ui_event_drop_files(path.data, path.len, now);
            wui_tk_surface_prepare(surface);
            wui_tk_widget *target = wui_tk_surface_drop_target(surface, pos);
            if (target) {
                (void)wui_tk_surface_drop_event(surface, target, &drop);
            }
        }
        hs3_flush_paste(state, surface, now);
        return true;
    }

    if (event->type == SDL_EVENT_MOUSE_WHEEL) {
        float dpr = hs3_surface_dpr(state);
        wui_tk_vec2i pos = wui_tk_vec2i_make(
            (int32_t)lroundf(event->wheel.mouse_x * dpr),
            (int32_t)lroundf(event->wheel.mouse_y * dpr));
        uint32_t mods = hs3_translate_ui_mods(SDL_GetModState());
        float wx = event->wheel.x;
        float wy = event->wheel.y;
        if (event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
            wx = -wx;
            wy = -wy;
        }
        if (isfinite(wy) && wy != 0.0f) {
            wui_tk_ui_event ev = {
                .kind = WUI_TK_EVENT_POINTER,
                .time_ms = now,
                .data.pointer = {
                    .kind = WUI_TK_POINTER_SCROLL,
                    .button = wy > 0.0f
                        ? (uint32_t)WUI_TK_POINTER_WHEEL_UP
                        : (uint32_t)WUI_TK_POINTER_WHEEL_DOWN,
                    .pos = pos,
                    .mods = mods,
                    .scroll_x = 0.0f,
                    .scroll_y = wy,
                    .scroll_delta = hs3_clamp_scroll(wy),
                    .scroll_lines = wy > 0.0f ? 1 : -1,
                },
            };
            (void)wui_tk_surface_dispatch(surface, &ev);
        }
        if (isfinite(wx) && wx != 0.0f) {
            wui_tk_ui_event ev = {
                .kind = WUI_TK_EVENT_POINTER,
                .time_ms = now,
                .data.pointer = {
                    .kind = WUI_TK_POINTER_SCROLL,
                    .button = wx > 0.0f
                        ? (uint32_t)WUI_TK_POINTER_WHEEL_RIGHT
                        : (uint32_t)WUI_TK_POINTER_WHEEL_LEFT,
                    .pos = pos,
                    .mods = mods,
                    .scroll_x = wx,
                    .scroll_y = 0.0f,
                    .scroll_delta = hs3_clamp_scroll(wx),
                    .scroll_lines = wx > 0.0f ? 1 : -1,
                },
            };
            (void)wui_tk_surface_dispatch(surface, &ev);
        }
        hs3_flush_paste(state, surface, now);
        return true;
    }

    wui_tk_ui_event converted;
    if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
        converted = (wui_tk_ui_event){
            .kind = WUI_TK_EVENT_POINTER,
            .time_ms = now,
            .data.pointer.kind = WUI_TK_POINTER_LEAVE,
        };
    } else if (event->type == SDL_EVENT_TEXT_EDITING) {
        wui_tk_str text = wui_tk_cstr(event->edit.text);
        int32_t start = event->edit.start > 0 ? event->edit.start : 0;
        int32_t length = event->edit.length > 0 ? event->edit.length : 0;
        int32_t end = length > INT32_MAX - start ? INT32_MAX : start + length;
        wui_tk_ime_text_event ime = {
            .data = text.data,
            .len = text.len,
            .begin = hs3_ime_offset(text, start),
            .end = hs3_ime_offset(text, end),
        };
        converted = wui_tk_ui_event_composition(&ime, now);
    } else if (!wui_tk_host_sdl3_translate_ui_event(event, &converted)) {
        return false;
    } else if (converted.kind == WUI_TK_EVENT_POINTER) {
        float dpr = hs3_surface_dpr(state);
        if (event->type == SDL_EVENT_MOUSE_MOTION) {
            converted.data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)lroundf(event->motion.x * dpr),
                (int32_t)lroundf(event->motion.y * dpr));
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                   event->type == SDL_EVENT_MOUSE_BUTTON_UP) {
            converted.data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)lroundf(event->button.x * dpr),
                (int32_t)lroundf(event->button.y * dpr));
        }
        converted.data.pointer.mods = hs3_translate_ui_mods(SDL_GetModState());
    } else if (event->type == SDL_EVENT_KEY_DOWN || event->type == SDL_EVENT_KEY_UP) {
        hs3_map_keypad(event->key.key, event->key.mod, &converted.data.key);
        bool ime_active = state->window
            ? SDL_TextInputActive(state->window)
            : state->text_input_active;
        if (event->type == SDL_EVENT_KEY_DOWN && ime_active) {
            converted.data.key.text_deferred = 1u;
        }
    }
    converted.time_ms = now;
    (void)wui_tk_surface_dispatch(surface, &converted);
    hs3_flush_paste(state, surface, now);
    return true;
}

bool wui_tk_host_sdl3_translate_ui_event(
    const union SDL_Event *event,
    wui_tk_ui_event *out_event) {
    if (!event || !out_event) {
        return false;
    }
    memset(out_event, 0, sizeof(*out_event));
    out_event->time_ms = event->common.timestamp / UINT64_C(1000000);

    switch (event->type) {
        case SDL_EVENT_MOUSE_MOTION:
            out_event->kind = WUI_TK_EVENT_POINTER;
            out_event->data.pointer.kind = WUI_TK_POINTER_MOTION;
            out_event->data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)event->motion.x, (int32_t)event->motion.y);
            return true;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            int b = hs3_translate_button(event->button.button);
            if (b < 0) return false;
            out_event->kind = WUI_TK_EVENT_POINTER;
            out_event->data.pointer.kind = (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN)
                ? WUI_TK_POINTER_PRESS : WUI_TK_POINTER_RELEASE;
            out_event->data.pointer.button = (uint32_t)b;
            out_event->data.pointer.clicks = event->button.clicks;
            out_event->data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)event->button.x, (int32_t)event->button.y);
            return true;
        }

        case SDL_EVENT_MOUSE_WHEEL:
            out_event->kind = WUI_TK_EVENT_POINTER;
            out_event->data.pointer.kind = WUI_TK_POINTER_SCROLL;
            out_event->data.pointer.notches = true;
            out_event->data.pointer.scroll_x = event->wheel.x;
            out_event->data.pointer.scroll_y = event->wheel.y;
            out_event->data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)event->wheel.mouse_x, (int32_t)event->wheel.mouse_y);
            return true;

        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            uint32_t text = 0u;
            wui_tk_ui_key key = hs3_translate_ui_key(event->key.key, &text);
            uint32_t mods = hs3_translate_ui_mods(event->key.mod);
#ifdef __APPLE__
            const wui_tk_edit_bindings bindings = WUI_TK_EDIT_BINDINGS_MACOS;
#else
            const wui_tk_edit_bindings bindings = WUI_TK_EDIT_BINDINGS_DEFAULT;
#endif
            out_event->kind = WUI_TK_EVENT_KEY;
            out_event->data.key.key = (uint8_t)key;
            out_event->data.key.text = text;
            out_event->data.key.mods = mods;
            out_event->data.key.action = (event->type == SDL_EVENT_KEY_DOWN)
                ? (event->key.repeat ? (uint8_t)WUI_TK_UI_KEY_REPEAT : (uint8_t)WUI_TK_UI_KEY_PRESS)
                : (uint8_t)WUI_TK_UI_KEY_RELEASE;
            out_event->data.key.pressed = (event->type == SDL_EVENT_KEY_DOWN) ? 1u : 0u;
            out_event->data.key.repeat = event->key.repeat ? 1u : 0u;
            out_event->data.key.edit_unit = (uint8_t)wui_tk_edit_unit_for_mods(mods, bindings);
            out_event->data.key.edit_command = (uint8_t)wui_tk_edit_command_for_key(
                key, text, mods, bindings);
            return true;
        }

        case SDL_EVENT_TEXT_INPUT:
            out_event->kind = WUI_TK_EVENT_TEXT;
            out_event->data.text = wui_tk_cstr(event->text.text);
            return true;

        case SDL_EVENT_WINDOW_FOCUS_GAINED:
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            out_event->kind = WUI_TK_EVENT_WINDOW_FOCUS;
            out_event->data.window_focused = (event->type == SDL_EVENT_WINDOW_FOCUS_GAINED) ? 1u : 0u;
            return true;

        default:
            return false;
    }
}

void wui_tk_host_sdl3_observe_event(
    const wui_tk_host_observer *observer,
    const union SDL_Event *event) {
    if (!observer || !event) {
        return;
    }
    switch (event->type) {
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            if (observer->on_focus) {
                observer->on_focus(observer->userdata, true);
            }
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            if (observer->on_focus) {
                observer->on_focus(observer->userdata, false);
            }
            break;
        case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
            if (observer->on_fullscreen) {
                observer->on_fullscreen(observer->userdata, true);
            }
            break;
        case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
            if (observer->on_fullscreen) {
                observer->on_fullscreen(observer->userdata, false);
            }
            break;
        case SDL_EVENT_KEY_DOWN:
            if (!event->key.repeat && observer->on_key_input) {
                observer->on_key_input(observer->userdata);
            }
            break;
        default:
            break;
    }
}

void wui_tk_host_sdl3_update_display_scale(
    struct SDL_Window *window,
    wui_tk_vec2f *out_logical_size,
    float *out_dpr) {
    wui_tk_vec2f logical = wui_tk_vec2f_make(0.0f, 0.0f);
    float dpr = 1.0f;
    if (window) {
        int lw = 0;
        int lh = 0;
        if (SDL_GetWindowSize(window, &lw, &lh) && lw > 0 && lh > 0) {
            logical = wui_tk_vec2f_make((float)lw, (float)lh);
            int pw = 0;
            int ph = 0;
            if (SDL_GetWindowSizeInPixels(window, &pw, &ph) && pw > 0) {
                dpr = (float)pw / (float)lw;
            } else {
                float disp = SDL_GetWindowDisplayScale(window);
                if (isfinite(disp) && disp > 0.0f) {
                    dpr = disp;
                }
            }
        }
    }
    if (out_logical_size) *out_logical_size = logical;
    if (out_dpr) *out_dpr = dpr;
}

void wui_tk_host_sdl3_wake_main_loop(void) {
    if (atomic_exchange(&g_hs3_wake_pending, true)) {
        return;
    }
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_USER;
    if (!SDL_PushEvent(&ev)) {
        atomic_store(&g_hs3_wake_pending, false);
    }
}

bool wui_tk_host_sdl3_consume_wake_event(const union SDL_Event *event) {
    if (!event || event->type != SDL_EVENT_USER) {
        return false;
    }
    atomic_store(&g_hs3_wake_pending, false);
    return true;
}

wui_tk_str wui_tk_host_sdl3_get_clipboard_text(wui_tk_arena *scratch_arena) {
    if (!scratch_arena || !SDL_HasClipboardText()) {
        return wui_tk_str_from(NULL, 0u);
    }
    char *txt = SDL_GetClipboardText();
    if (!txt) {
        return wui_tk_str_from(NULL, 0u);
    }
    wui_tk_str out = wui_tk_arena_dup_str(scratch_arena, wui_tk_cstr(txt));
    SDL_free(txt);
    return out;
}

void wui_tk_host_sdl3_set_clipboard_text(wui_tk_str utf8) {
    if (wui_tk_str_is_empty(utf8)) {
        (void)SDL_SetClipboardText("");
        return;
    }
    char *tmp = (char *)malloc(utf8.len + 1u);
    if (!tmp) {
        return;
    }
    memcpy(tmp, utf8.data, utf8.len);
    tmp[utf8.len] = '\0';
    (void)SDL_SetClipboardText(tmp);
    free(tmp);
}

void wui_tk_host_sdl3_set_text_input_rect(
    struct SDL_Window *window,
    wui_tk_rect2i rect,
    int32_t cursor_offset_px) {
    if (!window) {
        return;
    }
    if (wui_tk_rect2i_is_empty(rect)) {
        if (SDL_TextInputActive(window)) {
            (void)SDL_StopTextInput(window);
        }
        return;
    }
    if (!SDL_TextInputActive(window)) {
        (void)SDL_StartTextInput(window);
    }
    SDL_Rect r;
    r.x = rect.x;
    r.y = rect.y;
    r.w = rect.width;
    r.h = rect.height;
    (void)SDL_SetTextInputArea(window, &r, cursor_offset_px);
}

static SDL_SystemCursor hs3_system_cursor(wui_tk_cursor c) {
    switch (c) {
        case WUI_TK_CURSOR_TEXT_INPUT: return SDL_SYSTEM_CURSOR_TEXT;
        case WUI_TK_CURSOR_RESIZE_ALL: return SDL_SYSTEM_CURSOR_MOVE;
        case WUI_TK_CURSOR_RESIZE_NS: return SDL_SYSTEM_CURSOR_NS_RESIZE;
        case WUI_TK_CURSOR_RESIZE_EW: return SDL_SYSTEM_CURSOR_EW_RESIZE;
        case WUI_TK_CURSOR_RESIZE_NESW: return SDL_SYSTEM_CURSOR_NESW_RESIZE;
        case WUI_TK_CURSOR_RESIZE_NWSE: return SDL_SYSTEM_CURSOR_NWSE_RESIZE;
        case WUI_TK_CURSOR_HAND: return SDL_SYSTEM_CURSOR_POINTER;
        case WUI_TK_CURSOR_NOT_ALLOWED: return SDL_SYSTEM_CURSOR_NOT_ALLOWED;
        case WUI_TK_CURSOR_ARROW:
        default:
            return SDL_SYSTEM_CURSOR_DEFAULT;
    }
}

void wui_tk_host_sdl3_apply_cursor(
    wui_tk_host_sdl3_state *state,
    wui_tk_cursor cursor) {
    if (!state) {
        return;
    }
    uint32_t idx = (uint32_t)cursor;
    if (idx >= 9u) {
        idx = 0u;
    }
    if (state->last_cursor_applied != 0u && state->active_cursor == (wui_tk_cursor)idx) {
        return;
    }
    if (!state->sdl_cursors[idx]) {
        state->sdl_cursors[idx] = SDL_CreateSystemCursor(hs3_system_cursor((wui_tk_cursor)idx));
    }
    if (state->sdl_cursors[idx]) {
        (void)SDL_SetCursor((SDL_Cursor *)state->sdl_cursors[idx]);
    }
    state->active_cursor = (wui_tk_cursor)idx;
    state->last_cursor_applied = 1u;
}

const char *const *wui_tk_host_sdl3_vk_instance_extensions(uint32_t *out_count) {
    if (out_count) {
        *out_count = 0u;
    }
#ifdef WUI_TK_SDL3_HAS_VULKAN
    Uint32 cnt = 0u;
    const char *const *exts = SDL_Vulkan_GetInstanceExtensions(&cnt);
    if (out_count) {
        *out_count = (uint32_t)cnt;
    }
    return exts;
#else
    return NULL;
#endif
}

bool wui_tk_host_sdl3_create_vk_surface(
    struct SDL_Window *window,
    void *vk_instance,
    const void *vk_alloc,
    void *out_vk_surface) {
#ifdef WUI_TK_SDL3_HAS_VULKAN
    if (!window || !vk_instance || !out_vk_surface) {
        return false;
    }
    return SDL_Vulkan_CreateSurface(
        window,
        (VkInstance)vk_instance,
        (const struct VkAllocationCallbacks *)vk_alloc,
        (VkSurfaceKHR *)out_vk_surface);
#else
    (void)window;
    (void)vk_instance;
    (void)vk_alloc;
    (void)out_vk_surface;
    return false;
#endif
}

/* ---- ResizeFramePacer C17 implementation ---- */

static const uint64_t HS3_CUTOFF_PCTS[4] = { 60u, 50u, 70u, 40u };
#define HS3_MS_TO_NS(ms) ((uint64_t)(ms) * UINT64_C(1000000))
#define HS3_US_TO_NS(us) ((uint64_t)(us) * UINT64_C(1000))
#define HS3_MARGIN_NS HS3_US_TO_NS(500u)

bool wui_tk_resize_timing_is_fresh(wui_tk_resize_timing timing, uint64_t now_ns) {
    if (timing.period_ns < HS3_MS_TO_NS(1u) || timing.period_ns > HS3_MS_TO_NS(100u)) {
        return false;
    }
    if (timing.presented_ns == 0u || timing.presented_ns > now_ns + HS3_MS_TO_NS(1u)) {
        return false;
    }
    return (now_ns >= timing.presented_ns) ? ((now_ns - timing.presented_ns) <= 3u * timing.period_ns) : true;
}

bool wui_tk_resize_pacer_has_budget(const wui_tk_resize_pacer *pacer, uint64_t period_ns) {
    if (!pacer) {
        return false;
    }
    return pacer->frame_cost_ns + HS3_MARGIN_NS < period_ns;
}

bool wui_tk_resize_pacer_can_schedule(const wui_tk_resize_pacer *pacer) {
    if (!pacer) {
        return false;
    }
    return pacer->cutoff_attempt < 4u;
}

static void hs3_pacer_clear_schedule(wui_tk_resize_pacer *p) {
    p->has_cutoff = 0u;
    p->has_target = 0u;
    p->has_previous_cutoff = 0u;
    p->has_last_draw = 0u;
    p->cutoff_ns = 0u;
    p->target_ns = 0u;
    p->previous_cutoff_ns = 0u;
    p->period_ns = 0u;
    p->last_draw_ns = 0u;
    p->last_sample_ns = 0u;
    p->variable = 0u;
    p->drew_first_size = 0u;
}

void wui_tk_resize_pacer_update(
    wui_tk_resize_pacer *pacer,
    uint64_t now_ns,
    wui_tk_resize_timing timing,
    bool interactive,
    bool size_pending) {
    if (!pacer) {
        return;
    }
    if ((!timing.variable && !wui_tk_resize_pacer_can_schedule(pacer)) ||
        !interactive ||
        !wui_tk_resize_timing_is_fresh(timing, now_ns) ||
        !wui_tk_resize_pacer_has_budget(pacer, timing.period_ns)) {
        hs3_pacer_clear_schedule(pacer);
        return;
    }
    if (pacer->period_ns != timing.period_ns || pacer->variable != timing.variable) {
        hs3_pacer_clear_schedule(pacer);
        pacer->period_ns = timing.period_ns;
        pacer->variable = timing.variable;
    }
    if (!size_pending || !pacer->drew_first_size || pacer->has_cutoff) {
        return;
    }

    uint64_t frame_reserve = pacer->frame_cost_ns + HS3_MARGIN_NS;
    if (timing.variable) {
        uint64_t two_fifths = (timing.period_ns * 2u) / 5u;
        uint64_t reserve = frame_reserve > two_fifths ? frame_reserve : two_fifths;
        bool submitted = timing.sampled_ns > 0u && pacer->last_sample_ns > timing.sampled_ns;
        uint64_t earliest = timing.presented_ns + timing.period_ns * (submitted ? 2u : 1u);
        uint64_t cand = earliest > reserve ? (earliest - reserve) : 0u;
        uint64_t min_draw = (pacer->has_last_draw ? pacer->last_draw_ns : 0u) + timing.period_ns;
        pacer->cutoff_ns = cand > min_draw ? cand : min_draw;
        pacer->has_cutoff = 1u;
        return;
    }

    uint64_t phase = (now_ns >= timing.presented_ns)
        ? ((now_ns - timing.presented_ns) % timing.period_ns)
        : 0u;
    uint64_t pct_dur = (timing.period_ns * HS3_CUTOFF_PCTS[pacer->cutoff_attempt]) / 100u;
    uint64_t max_dur = timing.period_ns > frame_reserve ? (timing.period_ns - frame_reserve) : 0u;
    uint64_t sample_dur = max_dur < pct_dur ? max_dur : pct_dur;
    uint64_t cutoff = (now_ns - phase) + sample_dur;
    if (cutoff <= now_ns ||
        (pacer->has_previous_cutoff && cutoff <= pacer->previous_cutoff_ns + timing.period_ns / 2u)) {
        cutoff += timing.period_ns;
    }
    pacer->cutoff_ns = cutoff;
    pacer->has_cutoff = 1u;
    pacer->target_ns = cutoff + timing.period_ns - sample_dur;
    pacer->has_target = 1u;
}

int32_t wui_tk_resize_pacer_wait_ms(const wui_tk_resize_pacer *pacer, uint64_t now_ns) {
    if (!pacer || !pacer->has_cutoff || now_ns >= pacer->cutoff_ns) {
        return 0;
    }
    uint64_t diff = pacer->cutoff_ns - now_ns;
    return (int32_t)(diff / HS3_MS_TO_NS(1u));
}

bool wui_tk_resize_pacer_begin_frame(
    wui_tk_resize_pacer *pacer,
    uint64_t now_ns,
    uint64_t *out_target_ns) {
    if (out_target_ns) {
        *out_target_ns = 0u;
    }
    if (!pacer) {
        return false;
    }
    pacer->drew_first_size = pacer->period_ns > 0u ? 1u : 0u;
    pacer->last_draw_ns = (pacer->variable && pacer->has_cutoff && pacer->cutoff_ns > now_ns)
        ? pacer->cutoff_ns : now_ns;
    pacer->has_last_draw = 1u;
    pacer->last_sample_ns = now_ns;
    if (pacer->has_cutoff) {
        pacer->previous_cutoff_ns = pacer->cutoff_ns;
        pacer->has_previous_cutoff = 1u;
    }
    bool had_target = pacer->has_target != 0u;
    if (out_target_ns && had_target) {
        *out_target_ns = pacer->target_ns;
    }
    pacer->has_cutoff = 0u;
    pacer->has_target = 0u;
    return had_target;
}

void wui_tk_resize_pacer_record_cost(wui_tk_resize_pacer *pacer, uint64_t elapsed_ns) {
    if (!pacer) {
        return;
    }
    if (elapsed_ns >= pacer->frame_cost_ns) {
        pacer->frame_cost_ns = elapsed_ns;
    } else {
        pacer->frame_cost_ns = elapsed_ns + ((pacer->frame_cost_ns - elapsed_ns) * 7u) / 8u;
    }
}

void wui_tk_resize_pacer_note_missed_refresh(wui_tk_resize_pacer *pacer) {
    if (!pacer) {
        return;
    }
    if (wui_tk_resize_pacer_can_schedule(pacer)) {
        pacer->cutoff_attempt++;
    }
    hs3_pacer_clear_schedule(pacer);
}

void wui_tk_resize_pacer_reset(wui_tk_resize_pacer *pacer) {
    if (!pacer) {
        return;
    }
    hs3_pacer_clear_schedule(pacer);
    pacer->cutoff_attempt = 0u;
}
