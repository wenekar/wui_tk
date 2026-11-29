/* SDL3 window, event, atomic wake-latch, resize-pacer, clipboard, IME, Vulkan, and menu host. */

#include "wui_tk/host_sdl3.h"

#include <SDL3/SDL.h>
#if defined(WUI_TK_ENABLE_VULKAN) || (defined(__has_include) && __has_include(<vulkan/vulkan.h>))
#  define WUI_TK_SDL3_HAS_VULKAN 1
#  include <SDL3/SDL_vulkan.h>
#endif

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static atomic_bool s_wake_pending = false;

static uint32_t sdl3_translate_mods(SDL_Keymod m) {
    uint32_t out = WUI_TK_MOD_NONE;
    if ((m & SDL_KMOD_CTRL) != 0) out |= WUI_TK_MOD_CTRL;
    if ((m & SDL_KMOD_SHIFT) != 0) out |= WUI_TK_MOD_SHIFT;
    if ((m & SDL_KMOD_ALT) != 0) out |= WUI_TK_MOD_ALT;
    if ((m & SDL_KMOD_GUI) != 0) out |= WUI_TK_MOD_SUPER;
    return out;
}

static uint32_t sdl3_translate_keycode(SDL_Keycode key) {
    switch (key) {
        case SDLK_LEFT: return WUI_TK_KEY_LEFT;
        case SDLK_RIGHT: return WUI_TK_KEY_RIGHT;
        case SDLK_HOME: return WUI_TK_KEY_HOME;
        case SDLK_END: return WUI_TK_KEY_END;
        case SDLK_BACKSPACE: return WUI_TK_KEY_BACKSPACE;
        case SDLK_DELETE: return WUI_TK_KEY_DELETE;
        case SDLK_RETURN:
        case SDLK_KP_ENTER: return WUI_TK_KEY_RETURN;
        case SDLK_ESCAPE: return WUI_TK_KEY_ESCAPE;
        case SDLK_TAB: return WUI_TK_KEY_TAB;
        case SDLK_A: return WUI_TK_KEY_A;
        case SDLK_C: return WUI_TK_KEY_C;
        case SDLK_V: return WUI_TK_KEY_V;
        case SDLK_X: return WUI_TK_KEY_X;
        case SDLK_Z: return WUI_TK_KEY_Z;
        default: return (uint32_t)key;
    }
}

static int sdl3_translate_button(uint8_t btn) {
    if (btn == SDL_BUTTON_LEFT) return WUI_TK_MOUSE_LEFT;
    if (btn == SDL_BUTTON_RIGHT) return WUI_TK_MOUSE_RIGHT;
    if (btn == SDL_BUTTON_MIDDLE) return WUI_TK_MOUSE_MIDDLE;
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
            return true;

        case SDL_EVENT_MOUSE_MOTION:
            state->mouse_pos = wui_tk_vec2f_make(event->motion.x, event->motion.y);
            return true;

        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            int b = sdl3_translate_button(event->button.button);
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
            int b = sdl3_translate_button(event->button.button);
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

        case SDL_EVENT_KEY_DOWN:
            state->mods = sdl3_translate_mods(event->key.mod);
            if (state->keys_pressed_count < WUI_TK_SDL3_MAX_FRAME_KEYS) {
                wui_tk_imm_key_event *ke = &state->keys_pressed[state->keys_pressed_count++];
                ke->keycode = sdl3_translate_keycode(event->key.key);
                ke->repeat = event->key.repeat ? 1u : 0u;
                ke->reserved[0] = ke->reserved[1] = ke->reserved[2] = 0u;
            }
            return true;

        case SDL_EVENT_KEY_UP:
            state->mods = sdl3_translate_mods(event->key.mod);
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
            return true;

        default:
            return false;
    }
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
            int b = sdl3_translate_button(event->button.button);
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
            out_event->data.key.keycode = sdl3_translate_keycode(event->key.key);
            out_event->data.key.mods = sdl3_translate_mods(event->key.mod);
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

void wui_tk_host_sdl3_begin_frame(
    wui_tk_host_sdl3_state *state,
    struct SDL_Window *window,
    uint32_t now_ms,
    wui_tk_imm_input *out_input) {
    (void)window;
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
    out_input->text_input = state->text_len > 0u
        ? wui_tk_str_from(state->text_buf, state->text_len)
        : wui_tk_str_from(NULL, 0u);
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
    if (atomic_exchange(&s_wake_pending, true)) {
        return;
    }
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_USER;
    if (!SDL_PushEvent(&ev)) {
        atomic_store(&s_wake_pending, false);
    }
}

bool wui_tk_host_sdl3_consume_wake_event(const union SDL_Event *event) {
    if (!event || event->type != SDL_EVENT_USER) {
        return false;
    }
    atomic_store(&s_wake_pending, false);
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

static wui_tk_str sdl3_clip_get_cb(void *userdata, wui_tk_arena *scratch) {
    (void)userdata;
    return wui_tk_host_sdl3_get_clipboard_text(scratch);
}

static void sdl3_clip_set_cb(void *userdata, wui_tk_str utf8) {
    (void)userdata;
    wui_tk_host_sdl3_set_clipboard_text(utf8);
}

wui_tk_imm_clipboard_hooks wui_tk_host_sdl3_clipboard_hooks(void) {
    wui_tk_imm_clipboard_hooks hooks;
    hooks.userdata = NULL;
    hooks.get_text = sdl3_clip_get_cb;
    hooks.set_text = sdl3_clip_set_cb;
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

static SDL_SystemCursor sdl3_system_cursor(wui_tk_cursor c) {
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
        state->sdl_cursors[idx] = SDL_CreateSystemCursor(sdl3_system_cursor((wui_tk_cursor)idx));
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

/* ResizeFramePacer C17 implementation */
static const uint64_t PACER_CUTOFF_PCTS[4] = { 60u, 50u, 70u, 40u };
#define PACER_MS_TO_NS(ms) ((uint64_t)(ms) * UINT64_C(1000000))
#define PACER_US_TO_NS(us) ((uint64_t)(us) * UINT64_C(1000))
#define PACER_MARGIN_NS PACER_US_TO_NS(500u)

static bool pacer_timing_fresh(wui_tk_resize_timing t, uint64_t now_ns) {
    if (t.period_ns < PACER_MS_TO_NS(1u) || t.period_ns > PACER_MS_TO_NS(100u)) {
        return false;
    }
    if (t.presented_ns == 0u || t.presented_ns > now_ns + PACER_MS_TO_NS(1u)) {
        return false;
    }
    return (now_ns >= t.presented_ns) ? ((now_ns - t.presented_ns) <= 3u * t.period_ns) : true;
}

static bool pacer_can_schedule(const wui_tk_resize_pacer *p) {
    return p->cutoff_attempt < 4u;
}

static bool pacer_has_budget(const wui_tk_resize_pacer *p, uint64_t period_ns) {
    return p->frame_cost_ns + PACER_MARGIN_NS < period_ns;
}

static void pacer_clear_schedule(wui_tk_resize_pacer *p) {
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
    if ((!timing.variable && !pacer_can_schedule(pacer)) ||
        !interactive ||
        !pacer_timing_fresh(timing, now_ns) ||
        !pacer_has_budget(pacer, timing.period_ns)) {
        pacer_clear_schedule(pacer);
        return;
    }
    if (pacer->period_ns != timing.period_ns || pacer->variable != timing.variable) {
        pacer_clear_schedule(pacer);
        pacer->period_ns = timing.period_ns;
        pacer->variable = timing.variable;
    }
    if (!size_pending || !pacer->drew_first_size || pacer->has_cutoff) {
        return;
    }

    uint64_t frame_reserve = pacer->frame_cost_ns + PACER_MARGIN_NS;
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
    uint64_t pct_dur = (timing.period_ns * PACER_CUTOFF_PCTS[pacer->cutoff_attempt]) / 100u;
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
    return (int32_t)(diff / PACER_MS_TO_NS(1u));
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
    if (pacer_can_schedule(pacer)) {
        pacer->cutoff_attempt++;
    }
    pacer_clear_schedule(pacer);
}

void wui_tk_resize_pacer_reset(wui_tk_resize_pacer *pacer) {
    if (!pacer) {
        return;
    }
    pacer_clear_schedule(pacer);
    pacer->cutoff_attempt = 0u;
}
