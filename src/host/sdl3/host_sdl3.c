/* SDL3 window, input, atomic wake-latch, resize-pacer, clipboard, IME, Vulkan, and MenuPopup host. */

#include "wui_tk/host_sdl3.h"

#include "base/grow.h"
#include "font/internal/shared.h"
#include "wui_tk/icons.h"
#include "wui_tk/unicode.h"

#include <SDL3/SDL.h>
#if defined(WUI_TK_ENABLE_VULKAN) || (defined(__has_include) && __has_include(<vulkan/vulkan.h>))
#  define WUI_TK_SDL3_HAS_VULKAN 1
#  include <SDL3/SDL_vulkan.h>
#endif

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static atomic_bool g_hs3_wake_pending = false;

static struct {
    wui_tk_host_sdl3_native_menu_hooks hooks;
    struct SDL_Window *default_window;
    bool replay;
    wui_tk_menu_style style;
    uint64_t title_open_frame;
    const wui_tk_imm_ctx *title_open_ctx;
} g_hs3_menu = { {0}, NULL, false, WUI_TK_MENU_STYLE_SYSTEM, 0u, NULL };

static uint32_t hs3_translate_mods(SDL_Keymod m) {
    uint32_t out = WUI_TK_MOD_NONE;
    if ((m & SDL_KMOD_CTRL) != 0) out |= WUI_TK_MOD_CTRL;
    if ((m & SDL_KMOD_SHIFT) != 0) out |= WUI_TK_MOD_SHIFT;
    if ((m & SDL_KMOD_ALT) != 0) out |= WUI_TK_MOD_ALT;
    if ((m & SDL_KMOD_GUI) != 0) out |= WUI_TK_MOD_SUPER;
    return out;
}

static uint32_t hs3_translate_keycode(SDL_Keycode key) {
    switch (key) {
        case SDLK_LEFT: return WUI_TK_KEY_LEFT;
        case SDLK_RIGHT: return WUI_TK_KEY_RIGHT;
        case SDLK_UP: return WUI_TK_KEY_UP;
        case SDLK_DOWN: return WUI_TK_KEY_DOWN;
        case SDLK_PAGEUP: return WUI_TK_KEY_PAGE_UP;
        case SDLK_PAGEDOWN: return WUI_TK_KEY_PAGE_DOWN;
        case SDLK_HOME: return WUI_TK_KEY_HOME;
        case SDLK_END: return WUI_TK_KEY_END;
        case SDLK_BACKSPACE: return WUI_TK_KEY_BACKSPACE;
        case SDLK_DELETE: return WUI_TK_KEY_DELETE;
        case SDLK_RETURN:
        case SDLK_KP_ENTER: return WUI_TK_KEY_RETURN;
        case SDLK_ESCAPE: return WUI_TK_KEY_ESCAPE;
        case SDLK_TAB: return WUI_TK_KEY_TAB;
        case SDLK_SPACE: return WUI_TK_KEY_SPACE;
        case SDLK_A: return WUI_TK_KEY_A;
        case SDLK_C: return WUI_TK_KEY_C;
        case SDLK_V: return WUI_TK_KEY_V;
        case SDLK_X: return WUI_TK_KEY_X;
        case SDLK_Z: return WUI_TK_KEY_Z;
        case SDLK_F1: return WUI_TK_KEY_F1;
        case SDLK_F2: return WUI_TK_KEY_F2;
        case SDLK_F3: return WUI_TK_KEY_F3;
        case SDLK_F4: return WUI_TK_KEY_F4;
        case SDLK_F5: return WUI_TK_KEY_F5;
        case SDLK_F6: return WUI_TK_KEY_F6;
        case SDLK_F7: return WUI_TK_KEY_F7;
        case SDLK_F8: return WUI_TK_KEY_F8;
        case SDLK_F9: return WUI_TK_KEY_F9;
        case SDLK_F10: return WUI_TK_KEY_F10;
        case SDLK_F11: return WUI_TK_KEY_F11;
        case SDLK_F12: return WUI_TK_KEY_F12;
        case SDLK_APPLICATION: return WUI_TK_KEY_MENU;
        default: return (uint32_t)key;
    }
}

static int hs3_translate_button(uint8_t btn) {
    if (btn == SDL_BUTTON_LEFT) return WUI_TK_MOUSE_LEFT;
    if (btn == SDL_BUTTON_RIGHT) return WUI_TK_MOUSE_RIGHT;
    if (btn == SDL_BUTTON_MIDDLE) return WUI_TK_MOUSE_MIDDLE;
    return -1;
}

static void hs3_keys_down_add(wui_tk_host_sdl3_state *st, uint32_t kc) {
    if (kc == WUI_TK_KEY_NONE) {
        return;
    }
    for (size_t i = 0u; i < st->keys_down_count; i++) {
        if (st->keys_down[i] == kc) {
            return;
        }
    }
    if (st->keys_down_count < WUI_TK_SDL3_MAX_FRAME_KEYS) {
        st->keys_down[st->keys_down_count++] = kc;
    }
}

static void hs3_keys_down_remove(wui_tk_host_sdl3_state *st, uint32_t kc) {
    for (size_t i = 0u; i < st->keys_down_count; i++) {
        if (st->keys_down[i] == kc) {
            if (i + 1u < st->keys_down_count) {
                memmove(&st->keys_down[i], &st->keys_down[i + 1u],
                        (st->keys_down_count - i - 1u) * sizeof(st->keys_down[0]));
            }
            st->keys_down_count--;
            return;
        }
    }
}

static void hs3_release_text_and_buttons(wui_tk_host_sdl3_state *st) {
    st->keys_down_count = 0u;
    memset(st->mouse_down, 0, sizeof(st->mouse_down));
    st->ime_comp_len = 0u;
    st->ime_cursor = 0;
    st->ime_selection_len = 0;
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

bool wui_tk_host_sdl3_push_event(
    wui_tk_host_sdl3_state *state,
    const union SDL_Event *event) {
    if (!state || !event) {
        return false;
    }
    if (wui_tk_host_sdl3_consume_wake_event(event)) {
        return true;
    }

    switch (event->type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            state->quit_requested = 1u;
            return true;

        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            state->window_resized = 1u;
            return true;

        case SDL_EVENT_WINDOW_EXPOSED:
            state->window_exposed = 1u;
            return true;

        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            state->window_focused = 1u;
            return true;

        case SDL_EVENT_WINDOW_FOCUS_LOST:
            state->window_focused = 0u;
            hs3_release_text_and_buttons(state);
            return true;

        case SDL_EVENT_MOUSE_MOTION:
            state->mouse_pos = wui_tk_vec2f_make(event->motion.x, event->motion.y);
            return true;

        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            int b = hs3_translate_button(event->button.button);
            if (b >= 0 && b < WUI_TK_MOUSE_COUNT) {
                state->mouse_pos = wui_tk_vec2f_make(event->button.x, event->button.y);
                state->mouse_down[b] = 1u;
                state->mouse_clicked[b] = 1u;
                if (event->button.clicks >= 2u) {
                    state->mouse_double_clicked[b] = 1u;
                }
                state->mouse_click_origin[b] = state->mouse_pos;
            }
            return true;
        }

        case SDL_EVENT_MOUSE_BUTTON_UP: {
            int b = hs3_translate_button(event->button.button);
            if (b >= 0 && b < WUI_TK_MOUSE_COUNT) {
                state->mouse_pos = wui_tk_vec2f_make(event->button.x, event->button.y);
                state->mouse_down[b] = 0u;
                state->mouse_released[b] = 1u;
            }
            return true;
        }

        case SDL_EVENT_MOUSE_WHEEL:
            state->wheel_x += event->wheel.x;
            state->wheel_y += event->wheel.y;
            return true;

        case SDL_EVENT_KEY_DOWN: {
            uint32_t kc = hs3_translate_keycode(event->key.key);
            state->mods = hs3_translate_mods(event->key.mod);
            hs3_keys_down_add(state, kc);
            if (state->keys_pressed_count < WUI_TK_SDL3_MAX_FRAME_KEYS) {
                wui_tk_imm_key_event *ke = &state->keys_pressed[state->keys_pressed_count++];
                ke->keycode = kc;
                ke->repeat = event->key.repeat ? 1u : 0u;
                ke->reserved[0] = ke->reserved[1] = ke->reserved[2] = 0u;
            }
            return true;
        }

        case SDL_EVENT_KEY_UP:
            state->mods = hs3_translate_mods(event->key.mod);
            hs3_keys_down_remove(state, hs3_translate_keycode(event->key.key));
            return true;

        case SDL_EVENT_TEXT_INPUT:
            if (event->text.text) {
                size_t len = strlen(event->text.text);
                size_t avail = sizeof(state->text_buf) - state->text_len;
                size_t copy = len < avail ? len : avail;
                if (copy > 0u) {
                    memcpy(state->text_buf + state->text_len, event->text.text, copy);
                    state->text_len += copy;
                }
            }
            state->ime_comp_len = 0u;
            state->ime_cursor = 0;
            state->ime_selection_len = 0;
            return true;

        case SDL_EVENT_TEXT_EDITING:
            if (event->edit.text) {
                size_t len = strlen(event->edit.text);
                size_t copy = len < (sizeof(state->ime_comp_buf) - 1u)
                    ? len
                    : (sizeof(state->ime_comp_buf) - 1u);
                if (copy > 0u) {
                    memcpy(state->ime_comp_buf, event->edit.text, copy);
                }
                state->ime_comp_buf[copy] = '\0';
                state->ime_comp_len = copy;
                state->ime_cursor = (int32_t)event->edit.start;
                state->ime_selection_len = (int32_t)event->edit.length;
            } else {
                state->ime_comp_len = 0u;
                state->ime_cursor = 0;
                state->ime_selection_len = 0;
            }
            return true;

        default:
            return false;
    }
}

bool wui_tk_host_sdl3_process_event(
    wui_tk_host_sdl3_state *state,
    const union SDL_Event *event) {
    return wui_tk_host_sdl3_push_event(state, event);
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
            out_event->data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)event->button.x, (int32_t)event->button.y);
            return true;
        }

        case SDL_EVENT_MOUSE_WHEEL:
            out_event->kind = WUI_TK_EVENT_POINTER;
            out_event->data.pointer.kind = WUI_TK_POINTER_SCROLL;
            out_event->data.pointer.scroll_x = event->wheel.x;
            out_event->data.pointer.scroll_y = event->wheel.y;
            out_event->data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)event->wheel.mouse_x, (int32_t)event->wheel.mouse_y);
            return true;

        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            out_event->kind = WUI_TK_EVENT_KEY;
            out_event->data.key.keycode = hs3_translate_keycode(event->key.key);
            out_event->data.key.mods = hs3_translate_mods(event->key.mod);
            out_event->data.key.pressed = (event->type == SDL_EVENT_KEY_DOWN) ? 1u : 0u;
            out_event->data.key.repeat = event->key.repeat ? 1u : 0u;
            return true;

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

void wui_tk_host_sdl3_update_display_scale(
    struct SDL_Window *window,
    wui_tk_imm_ctx *optional_imm,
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
        g_hs3_menu.default_window = window;
    }
    if (out_logical_size) *out_logical_size = logical;
    if (out_dpr) *out_dpr = dpr;
    if (optional_imm && logical.x > 0.0f && logical.y > 0.0f) {
        wui_tk_imm_set_display_size(optional_imm, logical, dpr);
    }
}

void wui_tk_host_sdl3_begin_frame(
    wui_tk_host_sdl3_state *state,
    struct SDL_Window *window,
    uint32_t now_ms,
    wui_tk_imm_input *out_input) {
    if (window) {
        g_hs3_menu.default_window = window;
    }
    /* The host has no init call, so it registers on every frame; the store is idempotent. */
    wui_tk_font_shared_set_wake(wui_tk_host_sdl3_wake_main_loop);
    if (!state || !out_input) {
        return;
    }
    memset(out_input, 0, sizeof(*out_input));
    out_input->mouse_pos = state->mouse_pos;
    out_input->mouse_delta = wui_tk_vec2f_sub(state->mouse_pos, state->prev_mouse_pos);
    for (int i = 0; i < WUI_TK_MOUSE_COUNT; i++) {
        out_input->mouse_down[i] = state->mouse_down[i];
        out_input->mouse_clicked[i] = state->mouse_clicked[i];
        out_input->mouse_double_clicked[i] = state->mouse_double_clicked[i];
        out_input->mouse_released[i] = state->mouse_released[i];
        out_input->mouse_click_origin[i] = state->mouse_click_origin[i];
    }
    out_input->wheel_x = state->wheel_x;
    out_input->wheel_y = state->wheel_y;
    out_input->mods = state->mods;
    out_input->keys_pressed = state->keys_pressed_count > 0u ? state->keys_pressed : NULL;
    out_input->keys_pressed_count = state->keys_pressed_count;
    out_input->keys_down = state->keys_down_count > 0u ? state->keys_down : NULL;
    out_input->keys_down_count = state->keys_down_count;
    out_input->text_input = state->text_len > 0u
        ? wui_tk_str_from(state->text_buf, state->text_len)
        : wui_tk_str_from(NULL, 0u);
    out_input->ime_composition = state->ime_comp_len > 0u
        ? wui_tk_str_from(state->ime_comp_buf, state->ime_comp_len)
        : wui_tk_str_from(NULL, 0u);
    out_input->ime_cursor = state->ime_cursor;
    out_input->ime_selection_len = state->ime_selection_len;
    out_input->now_ms = now_ms;
}

void wui_tk_host_sdl3_end_frame(wui_tk_host_sdl3_state *state) {
    if (!state) {
        return;
    }
    state->prev_mouse_pos = state->mouse_pos;
    memset(state->mouse_clicked, 0, sizeof(state->mouse_clicked));
    memset(state->mouse_double_clicked, 0, sizeof(state->mouse_double_clicked));
    memset(state->mouse_released, 0, sizeof(state->mouse_released));
    state->wheel_x = 0.0f;
    state->wheel_y = 0.0f;
    state->keys_pressed_count = 0u;
    state->text_len = 0u;
    state->window_resized = 0u;
    state->window_exposed = 0u;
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

static wui_tk_str hs3_clip_get_cb(void *userdata, wui_tk_arena *scratch) {
    (void)userdata;
    return wui_tk_host_sdl3_get_clipboard_text(scratch);
}

static void hs3_clip_set_cb(void *userdata, wui_tk_str utf8) {
    (void)userdata;
    wui_tk_host_sdl3_set_clipboard_text(utf8);
}

wui_tk_imm_clipboard_hooks wui_tk_host_sdl3_clipboard_hooks(void) {
    wui_tk_imm_clipboard_hooks hooks;
    hooks.userdata = NULL;
    hooks.get_text = hs3_clip_get_cb;
    hooks.set_text = hs3_clip_set_cb;
    return hooks;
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

bool wui_tk_host_sdl3_show_menu(
    const wui_tk_host_sdl3_menu_hooks *hooks,
    struct SDL_Window *window,
    wui_tk_vec2f anchor_pos,
    const wui_tk_menu_item_desc *items,
    size_t item_count) {
    if (!hooks || !hooks->show_popup) {
        return false;
    }
    return hooks->show_popup(hooks->userdata, window, anchor_pos, items, item_count);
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

/* ---- MenuPopup Controller (System Native Hooks or Custom GPU Popups) ---- */

typedef struct hs3_menu_action_slot {
    wui_tk_menu_action_fn fn;
    void *userdata;
} hs3_menu_action_slot;

typedef struct hs3_menu_node {
    wui_tk_native_menu_item_kind kind;
    int32_t command_id;
    char *label;
    char *shortcut;
    uint8_t checked;
    uint8_t enabled;
    struct hs3_menu_node *children;
    uint32_t child_count;
    uint32_t child_cap;
} hs3_menu_node;

struct wui_tk_menu_popup_impl {
    char *id;
    uint8_t native;
    uint8_t open;
    uint8_t is_title;
    float anchor[2];
    hs3_menu_node root;
    hs3_menu_node *active_target;
    hs3_menu_action_slot *actions;
    uint32_t action_count;
    uint32_t action_cap;
    int32_t next_command;
};

static char *hs3_prepare_native_label(wui_tk_str raw) {
    wui_tk_parsed_label parsed = wui_tk_split_label(raw);
    if (wui_tk_str_is_empty(parsed.display)) {
        return NULL;
    }
    char *tmp = (char *)malloc(parsed.display.len + 1u);
    if (!tmp) {
        return NULL;
    }
    size_t flen = 0u;
    for (size_t i = 0u; i < parsed.display.len;) {
        uint32_t cp = 0u;
        int adv = wui_tk_utf8_decode_one(wui_tk_str_slice(parsed.display, i, parsed.display.len), &cp);
        size_t step = adv > 0 ? (size_t)adv : 1u;
        if (adv <= 0 || !wui_tk_icon_is_pua(cp)) {
            memcpy(tmp + flen, parsed.display.data + i, step);
            flen += step;
        }
        i += step;
    }

    size_t out_len = 0u;
    for (size_t i = 0u; i < flen; i++) {
        char ch = tmp[i];
        if (ch == ' ') {
            if (out_len > 0u && tmp[out_len - 1u] != ' ') {
                tmp[out_len++] = ch;
            }
        } else {
            tmp[out_len++] = ch;
        }
    }
    while (out_len > 0u && tmp[out_len - 1u] == ' ') {
        out_len--;
    }
    tmp[out_len] = '\0';
    if (out_len == 0u) {
        free(tmp);
        return NULL;
    }
    return tmp;
}

static char *hs3_strdup_str(wui_tk_str s) {
    if (wui_tk_str_is_empty(s)) {
        return NULL;
    }
    char *p = (char *)malloc(s.len + 1u);
    if (!p) {
        return NULL;
    }
    memcpy(p, s.data, s.len);
    p[s.len] = '\0';
    return p;
}

static void hs3_free_node_children(hs3_menu_node *node) {
    if (!node) {
        return;
    }
    for (uint32_t i = 0u; i < node->child_count; i++) {
        free(node->children[i].label);
        free(node->children[i].shortcut);
        hs3_free_node_children(&node->children[i]);
    }
    free(node->children);
    node->children = NULL;
    node->child_count = 0u;
    node->child_cap = 0u;
}

static void hs3_normalize_nodes(hs3_menu_node *node) {
    if (!node || node->child_count == 0u) {
        return;
    }
    for (uint32_t i = 0u; i < node->child_count; i++) {
        hs3_normalize_nodes(&node->children[i]);
    }
    uint32_t keep = 0u;
    for (uint32_t i = 0u; i < node->child_count; i++) {
        bool is_sep = (node->children[i].kind == WUI_TK_NATIVE_MENU_SEPARATOR);
        if (is_sep && (keep == 0u || node->children[keep - 1u].kind == WUI_TK_NATIVE_MENU_SEPARATOR)) {
            free(node->children[i].label);
            free(node->children[i].shortcut);
            hs3_free_node_children(&node->children[i]);
            continue;
        }
        if (keep != i) {
            node->children[keep] = node->children[i];
        }
        keep++;
    }
    while (keep > 0u && node->children[keep - 1u].kind == WUI_TK_NATIVE_MENU_SEPARATOR) {
        keep--;
        free(node->children[keep].label);
        free(node->children[keep].shortcut);
        hs3_free_node_children(&node->children[keep]);
    }
    node->child_count = keep;
}

static wui_tk_native_menu_item *hs3_flatten_native_tree(
    const hs3_menu_node *nodes,
    uint32_t count,
    wui_tk_arena *arena) {
    if (!nodes || count == 0u || !arena) {
        return NULL;
    }
    wui_tk_native_menu_item *out = (wui_tk_native_menu_item *)wui_tk_arena_alloc_zero(
        arena, (size_t)count * sizeof(wui_tk_native_menu_item), 8u);
    if (!out) {
        return NULL;
    }
    for (uint32_t i = 0u; i < count; i++) {
        out[i].kind = nodes[i].kind;
        out[i].command_id = nodes[i].command_id;
        out[i].label = nodes[i].label ? nodes[i].label : "";
        out[i].shortcut = nodes[i].shortcut ? nodes[i].shortcut : "";
        out[i].checked = nodes[i].checked;
        out[i].enabled = nodes[i].enabled;
        out[i].children = hs3_flatten_native_tree(nodes[i].children, nodes[i].child_count, arena);
        out[i].child_count = nodes[i].child_count;
    }
    return out;
}

static bool hs3_is_key_pressed(const wui_tk_imm_ctx *imm, uint32_t kc) {
    const wui_tk_imm_input *inp = wui_tk_imm_input_state(imm);
    if (!inp || !inp->keys_pressed) {
        return false;
    }
    for (size_t i = 0u; i < inp->keys_pressed_count; i++) {
        if (inp->keys_pressed[i].keycode == kc && inp->keys_pressed[i].repeat == 0u) {
            return true;
        }
    }
    return false;
}

void wui_tk_menu_set_native_hooks(const wui_tk_host_sdl3_native_menu_hooks *hooks) {
    if (hooks) {
        g_hs3_menu.hooks = *hooks;
    } else {
        memset(&g_hs3_menu.hooks, 0, sizeof(g_hs3_menu.hooks));
    }
}

void wui_tk_menu_set_native_replay(bool replay) {
    g_hs3_menu.replay = replay;
}

void wui_tk_menu_set_style(wui_tk_menu_style style) {
    g_hs3_menu.style = style;
}

bool wui_tk_menu_uses_native(void) {
    if (g_hs3_menu.style != WUI_TK_MENU_STYLE_SYSTEM || g_hs3_menu.replay) {
        return false;
    }
    if (g_hs3_menu.hooks.uses_native_controls) {
        return g_hs3_menu.hooks.uses_native_controls(g_hs3_menu.hooks.userdata);
    }
    return false;
}

wui_tk_status wui_tk_menu_popup_init(wui_tk_menu_popup *menu, wui_tk_str id) {
    if (!menu) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (menu->impl) {
        wui_tk_menu_popup_destroy(menu);
    }
    struct wui_tk_menu_popup_impl *im = (struct wui_tk_menu_popup_impl *)calloc(1u, sizeof(*im));
    if (!im) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    im->id = hs3_strdup_str(id);
    im->native = wui_tk_menu_uses_native() ? 1u : 0u;
    im->next_command = 1;
    im->active_target = &im->root;
    menu->impl = im;
    return WUI_TK_OK;
}

void wui_tk_menu_popup_destroy(wui_tk_menu_popup *menu) {
    if (!menu || !menu->impl) {
        return;
    }
    struct wui_tk_menu_popup_impl *im = menu->impl;
    free(im->id);
    hs3_free_node_children(&im->root);
    free(im->actions);
    free(im);
    menu->impl = NULL;
}

bool wui_tk_menu_popup_is_native(const wui_tk_menu_popup *menu) {
    return menu && menu->impl && menu->impl->native != 0u;
}

bool wui_tk_menu_popup_begin_item(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm) {
    if (!menu || !menu->impl || !imm || !menu->impl->id || menu->impl->open != 0u) {
        return false;
    }
    struct wui_tk_menu_popup_impl *im = menu->impl;
    im->native = wui_tk_menu_uses_native() ? 1u : 0u;
    const wui_tk_imm_input *inp = wui_tk_imm_input_state(imm);
    bool shift = inp && (inp->mods & WUI_TK_MOD_SHIFT) != 0u;
    bool hovered = wui_tk_imm_is_item_hovered(imm, true);
    bool key_trig = hovered && (hs3_is_key_pressed(imm, WUI_TK_KEY_MENU) ||
        (shift && hs3_is_key_pressed(imm, WUI_TK_KEY_F10)));

    wui_tk_str id_str = wui_tk_cstr(im->id);
    if (im->native == 0u) {
        if (key_trig) {
            wui_tk_rect2f lr = wui_tk_imm_last_item_rect(imm);
            wui_tk_imm_open_popup(imm, id_str, wui_tk_vec2f_make(lr.x, lr.y + lr.height), true);
        }
        bool open = wui_tk_imm_begin_menu_popup_context_item(imm, id_str);
        im->open = open ? 1u : 0u;
        return open;
    }

    bool mouse_trig = hovered && inp && inp->mouse_released[WUI_TK_MOUSE_RIGHT] != 0u;
    if (!mouse_trig && !key_trig) {
        return false;
    }
    im->open = 1u;
    im->is_title = 0u;
    im->active_target = &im->root;
    hs3_free_node_children(&im->root);
    im->action_count = 0u;
    im->next_command = 1;
    return true;
}

bool wui_tk_menu_popup_begin_at(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm, bool open) {
    if (!menu || !menu->impl || !imm || !menu->impl->id || menu->impl->open != 0u) {
        return false;
    }
    struct wui_tk_menu_popup_impl *im = menu->impl;
    im->native = wui_tk_menu_uses_native() ? 1u : 0u;
    wui_tk_str id_str = wui_tk_cstr(im->id);
    if (im->native == 0u) {
        if (open) {
            wui_tk_rect2f last = wui_tk_imm_last_item_rect(imm);
            wui_tk_metrics m = wui_tk_imm_metrics(imm);
            float scale = m.scale > 0.0f ? m.scale : 1.0f;
            const wui_tk_imm_input *inp = wui_tk_imm_input_state(imm);
            wui_tk_vec2f anchor = !wui_tk_rect2f_is_empty(last)
                ? wui_tk_vec2f_make(last.x, last.y + last.height + 2.0f * scale)
                : (inp ? inp->mouse_pos : wui_tk_vec2f_make(0.0f, 0.0f));
            wui_tk_imm_open_popup(imm, id_str, anchor, true);
        }
        bool res = wui_tk_imm_begin_menu_popup(imm, id_str);
        im->open = res ? 1u : 0u;
        return res;
    }
    if (!open) {
        return false;
    }
    im->open = 1u;
    im->is_title = 0u;
    im->active_target = &im->root;
    hs3_free_node_children(&im->root);
    im->action_count = 0u;
    im->next_command = 1;
    return true;
}

bool wui_tk_menu_popup_begin_title(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm, bool open) {
    if (!menu || !menu->impl || !imm || !menu->impl->id || menu->impl->open != 0u) {
        return false;
    }
    struct wui_tk_menu_popup_impl *im = menu->impl;
    im->native = wui_tk_menu_uses_native() ? 1u : 0u;
    im->is_title = 1u;

    wui_tk_vec2f cpos = wui_tk_imm_cursor_local_pos(imm);
    wui_tk_vec2f pad = wui_tk_imm_padding(imm);
    if (fabsf(cpos.x - pad.x) <= 0.5f && cpos.y > pad.y + 0.5f) {
        wui_tk_imm_same_line(imm, 0.0f, 0.0f);
    }

    wui_tk_str id_str = wui_tk_cstr(im->id);
    wui_tk_parsed_label parsed = wui_tk_split_label(id_str);
    wui_tk_metrics m = wui_tk_imm_metrics(imm);
    wui_tk_palette pal = wui_tk_imm_palette(imm);
    float s = m.scale > 0.0f ? m.scale : 1.0f;
    float pad_x = 10.0f * s;
    float w = ceilf(wui_tk_imm_measure_text(imm, parsed.display, 0.0f).x) + pad_x * 2.0f;
    float h = wui_tk_metrics_frame_height(&m);
    wui_tk_vec2f spos = wui_tk_imm_cursor_pos(imm);
    wui_tk_rect2f rect = wui_tk_rect2f_make(spos.x, spos.y, w, h);
    wui_tk_id title_id = wui_tk_imm_resolve_id(imm, id_str);
    wui_tk_imm_submit_item(imm, rect, title_id, WUI_TK_CURSOR_HAND);

    im->anchor[0] = rect.x;
    im->anchor[1] = rect.y + rect.height;

    bool clicked = wui_tk_imm_is_item_clicked(imm, WUI_TK_MOUSE_LEFT);
    bool hovered = wui_tk_imm_is_item_hovered(imm, false);

    if (im->native == 0u) {
        bool was_open = wui_tk_imm_is_popup_open(imm, id_str);
        uint64_t fidx = wui_tk_imm_frame_index(imm);
        bool sibling_open = (g_hs3_menu.title_open_ctx == imm) &&
            (g_hs3_menu.title_open_frame + 1u >= fidx) &&
            (wui_tk_imm_popup_depth(imm) > 0);
        if (open || clicked) {
            if (was_open && clicked && !open) {
                wui_tk_imm_close_all_popups(imm);
            } else {
                wui_tk_imm_open_popup(imm, id_str, wui_tk_vec2f_make(im->anchor[0], im->anchor[1]), true);
            }
        } else if (!was_open && hovered && sibling_open) {
            wui_tk_imm_open_popup(imm, id_str, wui_tk_vec2f_make(im->anchor[0], im->anchor[1]), true);
        }

        bool is_open = wui_tk_imm_is_popup_open(imm, id_str);
        if (is_open) {
            g_hs3_menu.title_open_ctx = imm;
            g_hs3_menu.title_open_frame = fidx;
        }
        wui_tk_color fill = (is_open || hovered) ? pal.surface_hover : wui_tk_rgba(0u, 0u, 0u, 0u);
        (void)wui_tk_imm_add_animated_box(
            imm, title_id, rect, fill, wui_tk_rgba(0u, 0u, 0u, 0u),
            4.0f * s, 0.0f, 80u, 140u, WUI_TK_EASING_EASE_OUT_CUBIC, WUI_TK_CORNER_ALL);
        wui_tk_slice *sl = wui_tk_imm_active_slice(imm);
        if (sl) {
            float fsz = floorf(m.body_size * s + 0.5f);
            (void)wui_tk_paint_aligned_text(
                sl, &m, wui_tk_imm_fonts(imm),
                wui_tk_rect2f_make(rect.x + pad_x, rect.y, wui_tk_max_f(1.0f, rect.width - pad_x * 2.0f), rect.height),
                parsed.display, wui_tk_imm_font_role(imm), fsz, pal.text_primary, false);
        }
        bool popup_open = wui_tk_imm_begin_menu_popup(imm, id_str);
        im->open = popup_open ? 1u : 0u;
        return popup_open;
    }

    wui_tk_color fill = hovered ? pal.surface_hover : wui_tk_rgba(0u, 0u, 0u, 0u);
    (void)wui_tk_imm_add_animated_box(
        imm, title_id, rect, fill, wui_tk_rgba(0u, 0u, 0u, 0u),
        4.0f * s, 0.0f, 80u, 140u, WUI_TK_EASING_EASE_OUT_CUBIC, WUI_TK_CORNER_ALL);
    wui_tk_slice *sl = wui_tk_imm_active_slice(imm);
    if (sl) {
        float fsz = floorf(m.body_size * s + 0.5f);
        (void)wui_tk_paint_aligned_text(
            sl, &m, NULL,
            wui_tk_rect2f_make(rect.x + pad_x, rect.y, wui_tk_max_f(1.0f, rect.width - pad_x * 2.0f), rect.height),
            parsed.display, wui_tk_imm_font_role(imm), fsz, pal.text_primary, false);
    }

    if (!clicked && !open) {
        return false;
    }
    im->open = 1u;
    im->active_target = &im->root;
    hs3_free_node_children(&im->root);
    im->action_count = 0u;
    im->next_command = 1;
    return true;
}

static hs3_menu_node *hs3_push_menu_node(hs3_menu_node *parent) {
    if (!parent || !WUI_TK_GROW(parent->children, parent->child_cap, parent->child_count + 1u)) {
        return NULL;
    }
    hs3_menu_node *n = &parent->children[parent->child_count++];
    memset(n, 0, sizeof(*n));
    return n;
}

void wui_tk_menu_popup_item(
    wui_tk_menu_popup *menu,
    wui_tk_imm_ctx *imm,
    wui_tk_str label,
    wui_tk_menu_action_fn action,
    void *userdata,
    wui_tk_str shortcut,
    bool checked,
    bool enabled,
    wui_tk_str tooltip) {
    if (!menu || !menu->impl || !imm) {
        return;
    }
    struct wui_tk_menu_popup_impl *im = menu->impl;
    if (im->native == 0u) {
        bool clicked = wui_tk_imm_menu_item(imm, label, shortcut, checked, enabled);
        if (!wui_tk_str_is_empty(tooltip)) {
            wui_tk_imm_item_tooltip(imm, tooltip);
        }
        if (clicked && enabled && action) {
            wui_tk_imm_defer_action(imm, action, userdata);
        }
        return;
    }

    char *cleaned = hs3_prepare_native_label(label);
    if (!cleaned) {
        return;
    }
    hs3_menu_node *node = hs3_push_menu_node(im->active_target);
    if (!node) {
        free(cleaned);
        return;
    }
    node->kind = WUI_TK_NATIVE_MENU_COMMAND;
    node->label = cleaned;
    node->shortcut = hs3_strdup_str(shortcut);
    node->checked = checked ? 1u : 0u;
    node->enabled = (enabled && action != NULL) ? 1u : 0u;
    if (action && WUI_TK_GROW(im->actions, im->action_cap, im->action_count + 1u)) {
        node->command_id = im->next_command++;
        im->actions[im->action_count].fn = action;
        im->actions[im->action_count].userdata = userdata;
        im->action_count++;
    }
}

void wui_tk_menu_popup_submenu(
    wui_tk_menu_popup *menu,
    wui_tk_imm_ctx *imm,
    wui_tk_str label,
    wui_tk_menu_submenu_fn build,
    void *userdata,
    bool enabled) {
    if (!menu || !menu->impl || !imm || !build) {
        return;
    }
    struct wui_tk_menu_popup_impl *im = menu->impl;
    if (im->native == 0u) {
        wui_tk_metrics m = wui_tk_imm_metrics(imm);
        wui_tk_palette pal = wui_tk_imm_palette(imm);
        float s = m.scale > 0.0f ? m.scale : 1.0f;
        wui_tk_parsed_label parsed = wui_tk_split_label(label);
        float label_w = wui_tk_imm_measure_text(imm, parsed.display, 0.0f).x;
        float min_w = 8.0f * s + label_w + 28.0f * s;
        float w = wui_tk_max_f(wui_tk_imm_content_region_avail(imm).x, min_w);
        float h = wui_tk_metrics_frame_height(&m);

        if (!enabled) {
            wui_tk_imm_begin_disabled(imm, true);
        }
        wui_tk_vec2f pos = wui_tk_imm_cursor_pos(imm);
        wui_tk_rect2f rect = wui_tk_rect2f_make(pos.x, pos.y, w, h);
        wui_tk_id sub_id = wui_tk_imm_resolve_id(imm, !wui_tk_str_is_empty(label) ? label : WUI_TK_LIT("##Submenu"));
        wui_tk_imm_submit_item(imm, rect, sub_id, enabled ? WUI_TK_CURSOR_HAND : WUI_TK_CURSOR_ARROW);

        char sub_popup_buf[48];
        int spn = snprintf(sub_popup_buf, sizeof(sub_popup_buf), "##SubMenu_%llX", (unsigned long long)sub_id);
        wui_tk_str sub_popup_id = wui_tk_str_from(sub_popup_buf, spn > 0 ? (size_t)spn : 0u);
        const wui_tk_imm_input *inp = wui_tk_imm_input_state(imm);
        bool hovered = wui_tk_imm_is_item_hovered(imm, false);
        bool pointer_over = hovered && inp && wui_tk_rect2f_contains(rect, inp->mouse_pos);
        bool clicked = enabled && wui_tk_imm_is_item_clicked(imm, WUI_TK_MOUSE_LEFT);
        bool key_open = enabled && hovered && hs3_is_key_pressed(imm, WUI_TK_KEY_RIGHT);
        if (enabled && (pointer_over || clicked || key_open)) {
            wui_tk_imm_open_popup(
                imm, sub_popup_id,
                wui_tk_vec2f_make(rect.x + rect.width + 2.0f * s, rect.y - 8.0f * s), true);
        }

        bool is_open = enabled && wui_tk_imm_is_popup_open(imm, sub_popup_id);
        wui_tk_color fill = (enabled && (hovered || is_open)) ? pal.surface_hover : wui_tk_rgba(0u, 0u, 0u, 0u);
        (void)wui_tk_imm_add_animated_box(
            imm, sub_id, rect, fill, wui_tk_rgba(0u, 0u, 0u, 0u),
            4.0f * s, 0.0f, 80u, 140u, WUI_TK_EASING_EASE_OUT_CUBIC, WUI_TK_CORNER_ALL);

        wui_tk_slice *sl = wui_tk_imm_active_slice(imm);
        if (sl) {
            float fsz = floorf(m.body_size * s + 0.5f);
            (void)wui_tk_paint_aligned_text(
                sl, &m, wui_tk_imm_fonts(imm),
                wui_tk_rect2f_make(rect.x + 8.0f * s, rect.y, wui_tk_max_f(1.0f, rect.width - 28.0f * s), rect.height),
                parsed.display, wui_tk_imm_font_role(imm), fsz,
                enabled ? pal.text_primary : pal.text_muted, false);
        }
        (void)wui_tk_imm_add_chevron(
            imm, sub_id ^ UINT64_C(0x535542),
            wui_tk_vec2f_make(rect.x + rect.width - 10.0f * s, rect.y + rect.height * 0.5f),
            7.0f * s, 0.0f,
            enabled ? pal.text_secondary : pal.text_muted, 1.5f * s);

        if (!enabled) {
            wui_tk_imm_end_disabled(imm);
        }
        if (enabled && wui_tk_imm_begin_menu_popup(imm, sub_popup_id)) {
            hs3_menu_node *prev = im->active_target;
            build(menu, imm, userdata);
            im->active_target = prev;
            wui_tk_imm_end_menu_popup(imm);
        }
        return;
    }

    char *cleaned = hs3_prepare_native_label(label);
    if (!cleaned) {
        return;
    }
    hs3_menu_node *sub = hs3_push_menu_node(im->active_target);
    if (!sub) {
        free(cleaned);
        return;
    }
    sub->kind = WUI_TK_NATIVE_MENU_SUBMENU;
    sub->label = cleaned;
    sub->enabled = enabled ? 1u : 0u;
    hs3_menu_node *prev = im->active_target;
    im->active_target = sub;
    build(menu, imm, userdata);
    im->active_target = prev;
}

void wui_tk_menu_popup_separator(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm) {
    if (!menu || !menu->impl || !imm) {
        return;
    }
    struct wui_tk_menu_popup_impl *im = menu->impl;
    if (im->native == 0u) {
        wui_tk_imm_separator(imm);
        return;
    }
    hs3_menu_node *n = hs3_push_menu_node(im->active_target);
    if (n) {
        n->kind = WUI_TK_NATIVE_MENU_SEPARATOR;
    }
}

void wui_tk_menu_popup_label(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm, wui_tk_str text) {
    if (!menu || !menu->impl || !imm) {
        return;
    }
    struct wui_tk_menu_popup_impl *im = menu->impl;
    if (im->native == 0u) {
        wui_tk_imm_group_label(imm, text);
        return;
    }
    char *cleaned = hs3_prepare_native_label(text);
    if (!cleaned) {
        return;
    }
    hs3_menu_node *n = hs3_push_menu_node(im->active_target);
    if (!n) {
        free(cleaned);
        return;
    }
    n->kind = WUI_TK_NATIVE_MENU_LABEL;
    n->label = cleaned;
}

void wui_tk_menu_popup_info(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm, wui_tk_str text) {
    if (!menu || !menu->impl || !imm) {
        return;
    }
    struct wui_tk_menu_popup_impl *im = menu->impl;
    if (im->native == 0u) {
        wui_tk_palette pal = wui_tk_imm_palette(imm);
        wui_tk_imm_text_colored(imm, pal.text_muted, text);
        return;
    }
    char *cleaned = hs3_prepare_native_label(text);
    if (!cleaned) {
        return;
    }
    hs3_menu_node *n = hs3_push_menu_node(im->active_target);
    if (!n) {
        free(cleaned);
        return;
    }
    n->kind = WUI_TK_NATIVE_MENU_LABEL;
    n->label = cleaned;
}

void wui_tk_menu_popup_end(wui_tk_menu_popup *menu, wui_tk_imm_ctx *imm) {
    if (!menu || !menu->impl || !imm || menu->impl->open == 0u) {
        return;
    }
    struct wui_tk_menu_popup_impl *im = menu->impl;
    im->open = 0u;
    if (im->native == 0u) {
        wui_tk_imm_end_menu_popup(imm);
        return;
    }

    hs3_normalize_nodes(&im->root);
    wui_tk_menu_action_fn selected_fn = NULL;
    void *selected_ud = NULL;
    if (g_hs3_menu.hooks.show_native_menu && g_hs3_menu.default_window && im->root.child_count > 0u) {
        wui_tk_arena scratch = {0};
        if (wui_tk_arena_init(&scratch, 8u * 1024u) == WUI_TK_OK) {
            wui_tk_native_menu_item *flat = hs3_flatten_native_tree(
                im->root.children, im->root.child_count, &scratch);
            if (flat) {
                int32_t cmd = g_hs3_menu.hooks.show_native_menu(
                    g_hs3_menu.hooks.userdata,
                    g_hs3_menu.default_window,
                    flat,
                    im->root.child_count,
                    im->is_title != 0u ? im->anchor : NULL);
                if (cmd > 0 && (uint32_t)cmd <= im->action_count) {
                    selected_fn = im->actions[(uint32_t)cmd - 1u].fn;
                    selected_ud = im->actions[(uint32_t)cmd - 1u].userdata;
                }
            }
            wui_tk_arena_destroy(&scratch);
        }
    }

    hs3_free_node_children(&im->root);
    im->active_target = &im->root;
    im->action_count = 0u;
    im->next_command = 1;

    if (selected_fn) {
        wui_tk_imm_defer_action(imm, selected_fn, selected_ud);
    }
    wui_tk_imm_request_redraw();
}
