#include "host/app_window.h"
#include "host/yasl/events.h"
#include "host/yasl/gpu_surface_internal.h"
#include "wui_tk/host_yasl.h"

#include <yasl/yasl.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define YASL_APP_MAX_FRAME_KEYS 32u
#define YASL_APP_MAX_TEXT_BYTES 256u

/* Persistent pointer, keyboard, and text input accumulated from YASL events. */
typedef struct yasl_app_input_state {
    wui_tk_vec2f mouse_pos;
    wui_tk_vec2f prev_mouse_pos;
    wui_tk_vec2f mouse_click_origin[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_down[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_clicked[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_double_clicked[WUI_TK_MOUSE_COUNT];
    uint8_t mouse_released[WUI_TK_MOUSE_COUNT];
    uint64_t last_click_ns[WUI_TK_MOUSE_COUNT];
    wui_tk_vec2f last_click_pos[WUI_TK_MOUSE_COUNT];
    float wheel_x;
    float wheel_y;
    uint32_t mods;
    wui_tk_imm_key_event keys_pressed[YASL_APP_MAX_FRAME_KEYS];
    size_t keys_pressed_count;
    uint32_t keys_down[YASL_APP_MAX_FRAME_KEYS];
    size_t keys_down_count;
    char text_buf[YASL_APP_MAX_TEXT_BYTES];
    size_t text_len;
    bool has_mouse_pos;
    char ime[256];
    size_t ime_len;
    int32_t ime_begin;
    int32_t ime_end;
} yasl_app_input_state;

static enum yasl_cursor translate_cursor(wui_tk_cursor cursor) {
    switch (cursor) {
        case WUI_TK_CURSOR_TEXT_INPUT:  return YASL_CURSOR_TEXT;
        case WUI_TK_CURSOR_RESIZE_ALL:  return YASL_CURSOR_MOVE;
        case WUI_TK_CURSOR_RESIZE_NS:   return YASL_CURSOR_RESIZE_NS;
        case WUI_TK_CURSOR_RESIZE_EW:   return YASL_CURSOR_RESIZE_EW;
        case WUI_TK_CURSOR_RESIZE_NESW: return YASL_CURSOR_RESIZE_NESW;
        case WUI_TK_CURSOR_RESIZE_NWSE: return YASL_CURSOR_RESIZE_NWSE;
        case WUI_TK_CURSOR_HAND:        return YASL_CURSOR_LINK;
        case WUI_TK_CURSOR_CROSSHAIR:   return YASL_CURSOR_CROSSHAIR;
        case WUI_TK_CURSOR_GRAB:        return YASL_CURSOR_MOVE;
        case WUI_TK_CURSOR_NONE:        return YASL_CURSOR_HIDDEN;
        default:                        return YASL_CURSOR_ARROW;
    }
}

static void keys_down_add(yasl_app_input_state *st, uint32_t kc) {
    if (kc == WUI_TK_KEY_NONE) {
        return;
    }
    for (size_t i = 0u; i < st->keys_down_count; i++) {
        if (st->keys_down[i] == kc) {
            return;
        }
    }
    if (st->keys_down_count < YASL_APP_MAX_FRAME_KEYS) {
        st->keys_down[st->keys_down_count++] = kc;
    }
}

static void keys_down_remove(yasl_app_input_state *st, uint32_t kc) {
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

static void yasl_app_input_push_event(yasl_app_input_state *st, const yasl_event *ev, int *double_click_ms) {
    switch (ev->type) {
        case YASL_EVENT_POINTER: {
            st->mods = wui_tk_yasl_translate_mods(ev->mods);
            if (ev->action == YASL_POINTER_LEAVE) {
                bool any_down = st->mouse_down[0] || st->mouse_down[1] || st->mouse_down[2];
                if (!any_down) {
                    st->mouse_pos = wui_tk_vec2f_make(-10000.0f, -10000.0f);
                    st->prev_mouse_pos = st->mouse_pos;
                    st->has_mouse_pos = false;
                }
                break;
            }

            wui_tk_vec2f pos = wui_tk_vec2f_make((float)ev->x, (float)ev->y);
            if (!st->has_mouse_pos) {
                st->prev_mouse_pos = pos;
                st->has_mouse_pos = true;
            }
            st->mouse_pos = pos;

            if (ev->action == YASL_POINTER_DOWN) {
                if (*double_click_ms < 0) {
                    *double_click_ms = yasl_get_double_click_ms();
                    if (*double_click_ms < 0) {
                        *double_click_ms = WUI_TK_DOUBLE_CLICK_FALLBACK_MS;
                    }
                }
                int b = wui_tk_yasl_translate_button(ev->pointer.button);
                if (b >= 0 && b < WUI_TK_MOUSE_COUNT) {
                    st->mouse_down[b] = 1u;
                    st->mouse_clicked[b] = 1u;
                    st->mouse_click_origin[b] = pos;
                    uint64_t dt_ns = (ev->time_ns > st->last_click_ns[b])
                        ? (ev->time_ns - st->last_click_ns[b])
                        : UINT64_MAX;
                    float dx = pos.x - st->last_click_pos[b].x;
                    float dy = pos.y - st->last_click_pos[b].y;
                    if (st->last_click_ns[b] > 0u &&
                        dt_ns <= (uint64_t)(*double_click_ms) * UINT64_C(1000000) &&
                        (dx * dx + dy * dy) <= 16.0f) {
                        st->mouse_double_clicked[b] = 1u;
                        st->last_click_ns[b] = 0u;
                    } else {
                        st->last_click_ns[b] = ev->time_ns;
                        st->last_click_pos[b] = pos;
                    }
                }
            } else if (ev->action == YASL_POINTER_UP) {
                int b = wui_tk_yasl_translate_button(ev->pointer.button);
                if (b >= 0 && b < WUI_TK_MOUSE_COUNT) {
                    st->mouse_down[b] = 0u;
                    st->mouse_released[b] = 1u;
                }
            }
            break;
        }

        case YASL_EVENT_SCROLL:
            st->mods = wui_tk_yasl_translate_mods(ev->mods);
            st->wheel_x += (float)ev->scroll.lines_x;
            st->wheel_y += (float)ev->scroll.lines_y;
            break;

        case YASL_EVENT_KEY: {
            st->mods = wui_tk_yasl_translate_mods(ev->mods);
            uint32_t kc = wui_tk_yasl_translate_keycode(ev->key.key);
            if (ev->action == YASL_KEY_PRESS || ev->action == YASL_KEY_REPEAT) {
                keys_down_add(st, kc);
                if (kc != WUI_TK_KEY_NONE && st->keys_pressed_count < YASL_APP_MAX_FRAME_KEYS) {
                    wui_tk_imm_key_event *ke = &st->keys_pressed[st->keys_pressed_count++];
                    ke->keycode = kc;
                    ke->repeat = (ev->action == YASL_KEY_REPEAT) ? 1u : 0u;
                    ke->reserved[0] = ke->reserved[1] = ke->reserved[2] = 0u;
                }
            } else if (ev->action == YASL_KEY_RELEASE) {
                keys_down_remove(st, kc);
            }
            break;
        }

        case YASL_EVENT_CLIPBOARD:
        case YASL_EVENT_TEXT_EDIT:
        case YASL_EVENT_TEXT:
            if (ev->type == YASL_EVENT_CLIPBOARD && ev->action != YASL_TRANSFER_OK) {
                break;
            }
            if (ev->text && ev->length > 0u) {
                size_t avail = sizeof(st->text_buf) - st->text_len;
                size_t copy = ev->length < avail ? ev->length : avail;
                if (copy > 0u) {
                    memcpy(st->text_buf + st->text_len, ev->text, copy);
                    st->text_len += copy;
                }
            }
            break;

        case YASL_EVENT_COMPOSITION:
            st->ime_len = ev->text && ev->length < sizeof(st->ime) ? ev->length : 0u;
            if (st->ime_len) {
                memcpy(st->ime, ev->text, st->ime_len);
            }
            st->ime_begin = ev->ime.begin <= st->ime_len ? (int32_t)ev->ime.begin : 0;
            st->ime_end = ev->ime.end <= st->ime_len ? (int32_t)ev->ime.end : st->ime_begin;
            break;

        case YASL_EVENT_INPUT_RESET:
            st->ime_len = 0u;
            memset(st->mouse_down, 0, sizeof(st->mouse_down));
            st->keys_down_count = 0u;
            st->mods = 0u;
            break;

        default:
            break;
    }
}

static void yasl_app_input_snapshot(const yasl_app_input_state *st, uint32_t now_ms, wui_tk_imm_input *out) {
    memset(out, 0, sizeof(*out));
    out->mouse_pos = st->mouse_pos;
    out->mouse_delta = wui_tk_vec2f_sub(st->mouse_pos, st->prev_mouse_pos);
    for (int i = 0; i < WUI_TK_MOUSE_COUNT; i++) {
        out->mouse_down[i] = st->mouse_down[i];
        out->mouse_clicked[i] = st->mouse_clicked[i];
        out->mouse_double_clicked[i] = st->mouse_double_clicked[i];
        out->mouse_released[i] = st->mouse_released[i];
        out->mouse_click_origin[i] = st->mouse_click_origin[i];
    }
    out->wheel_x = st->wheel_x;
    out->wheel_y = st->wheel_y;
    out->mods = st->mods;
    out->keys_pressed = st->keys_pressed_count > 0u ? st->keys_pressed : NULL;
    out->keys_pressed_count = st->keys_pressed_count;
    out->keys_down = st->keys_down_count > 0u ? st->keys_down : NULL;
    out->keys_down_count = st->keys_down_count;
    out->text_input = st->text_len > 0u
        ? wui_tk_str_from(st->text_buf, st->text_len)
        : wui_tk_str_from(NULL, 0u);
    out->ime_composition = wui_tk_str_from(st->ime, st->ime_len);
    out->ime_cursor = st->ime_begin;
    out->ime_selection_len = st->ime_end - st->ime_begin;
    out->now_ms = now_ms;
}

static void yasl_app_input_end_frame(yasl_app_input_state *st) {
    st->prev_mouse_pos = st->mouse_pos;
    memset(st->mouse_clicked, 0, sizeof(st->mouse_clicked));
    memset(st->mouse_double_clicked, 0, sizeof(st->mouse_double_clicked));
    memset(st->mouse_released, 0, sizeof(st->mouse_released));
    st->wheel_x = 0.0f;
    st->wheel_y = 0.0f;
    st->keys_pressed_count = 0u;
    st->text_len = 0u;
}

typedef struct yasl_app_window {
    yasl_loop *loop;
    yasl_surface *surface;
    void *gpu_attachment;
    yasl_app_input_state input;
    enum yasl_cursor cursor;
    int double_click_ms;
    bool initialized;
    bool display_lost;
} yasl_app_window;

static wui_tk_app_geometry yasl_app_geometry(wui_tk_app_window *window) {
    yasl_app_window *state = window->state;
    struct yasl_surface_info info = yasl_surface_get_info(state->surface);
    return (wui_tk_app_geometry){
        .size = { .x = info.width, .y = info.height },
        .pixels = { .x = info.pixel_width, .y = info.pixel_height },
        .suspended = (info.state & YASL_STATE_SUSPENDED) != 0,
    };
}

static void yasl_app_dispatch(wui_tk_surface *ui, const yasl_event *event, uint64_t now) {
    wui_tk_ui_event converted;
    switch (event->type) {
        case YASL_EVENT_CLIPBOARD:
            if (event->action != YASL_TRANSFER_OK) {
                return;
            }
            converted = wui_tk_ui_event_paste(event->text, event->length, now);
            break;
        case YASL_EVENT_COMPOSITION:
        case YASL_EVENT_TEXT_EDIT: {
            wui_tk_ime_text_event ime = {
                .data = event->text, .len = event->length,
                .begin = event->ime.begin <= INT32_MAX ? (int32_t)event->ime.begin : INT32_MAX,
                .end = event->ime.end <= INT32_MAX ? (int32_t)event->ime.end : INT32_MAX,
                .revision = event->ime.revision,
            };
            converted = event->type == YASL_EVENT_COMPOSITION
                ? wui_tk_ui_event_composition(&ime, now) : wui_tk_ui_event_text_edit(&ime, now);
            break;
        }
        case YASL_EVENT_INPUT_RESET:
            converted = wui_tk_ui_event_window_focus(false, now);
            break;
        default:
            if (!wui_tk_host_yasl_translate_event(event, now, &converted)) {
                return;
            }
            if (event->type == YASL_EVENT_KEY) {
                converted.data.key.text = event->key.codepoint;
            }
            break;
    }
    (void)wui_tk_surface_dispatch(ui, &converted);
}

static void yasl_app_on_event(void *userdata, const yasl_event *event) {
    wui_tk_app_window *window = userdata;
    yasl_app_window *state = window->state;
    if (event->type == YASL_EVENT_DISPLAY_LOST) {
        state->display_lost = true;
        return;
    }
    if (event->surface && event->surface != state->surface) {
        return;
    }
    uint64_t now_ns = wui_tk_time_now_ns();
    uint64_t now = now_ns / UINT64_C(1000000);
    switch (event->type) {
        case YASL_EVENT_CLOSE:
        case YASL_EVENT_QUIT:
            window->closed = true;
            break;
        case YASL_EVENT_WINDOW:
            if (window->ui) {
                wui_tk_surface_resize(window->ui, yasl_app_geometry(window).size);
                wui_tk_ui_event focus = wui_tk_ui_event_window_focus(
                    (event->window.state & YASL_STATE_ACTIVATED) != 0, now);
                (void)wui_tk_surface_dispatch(window->ui, &focus);
            }
            window->changed = true;
            break;
        case YASL_EVENT_REFRESH:
            window->changed = true;
            break;
        default:
            if (window->ui) {
                yasl_app_dispatch(window->ui, event, now);
            } else {
#ifdef __APPLE__
                if (window->frame_log_enabled && event->type == YASL_EVENT_POINTER &&
                    event->action == YASL_POINTER_MOVE) {
                    window->pointer_queued_ns = event->time_ns;
                    window->pointer_delivered_ns = now_ns;
                    ++window->pointer_moves;
                }
#endif
                yasl_app_input_push_event(&state->input, event, &state->double_click_ms);
                window->changed = true;
            }
            break;
    }
}

static void yasl_app_copy(void *userdata, wui_tk_str text) {
    (void)userdata;
    if (text.len == SIZE_MAX) {
        return;
    }
    char *copy = malloc(text.len + 1u);
    if (!copy) {
        return;
    }
    if (text.len) {
        memcpy(copy, text.data, text.len);
    }
    copy[text.len] = '\0';
    (void)yasl_clipboard_set(YASL_CLIPBOARD, copy);
    free(copy);
}

static void yasl_app_paste(void *userdata) {
    yasl_app_window *state = userdata;
    (void)yasl_clipboard_request(state->surface, YASL_CLIPBOARD);
}

static wui_tk_str yasl_app_clipboard_get(void *userdata, wui_tk_arena *scratch) {
    (void)scratch;
    yasl_app_paste(userdata);
    return (wui_tk_str){0};
}

static uint32_t yasl_app_double_click_interval(void *userdata) {
    yasl_app_window *state = userdata;
    if (state->double_click_ms < 0) {
        state->double_click_ms = yasl_get_double_click_ms();
    }
    return state->double_click_ms > 0 ? (uint32_t)state->double_click_ms : WUI_TK_DOUBLE_CLICK_FALLBACK_MS;
}

static void yasl_app_text_input(void *userdata, const wui_tk_text_input *input) {
    yasl_app_window *state = userdata;
    if (!input) {
        (void)yasl_surface_set_text_input(state->surface, NULL);
        return;
    }
    struct yasl_text_input native = {
        .purpose = (enum yasl_text_purpose)input->purpose,
        .text = input->text,
        .length = input->length,
        .selection_begin = input->selection_begin,
        .selection_end = input->selection_end,
        .revision = input->revision,
        .caret_x = input->caret_x,
        .caret_y = input->caret_y,
        .caret_width = input->caret_width,
        .caret_height = input->caret_height,
    };
    (void)yasl_surface_set_text_input(state->surface, &native);
}

static wui_tk_status yasl_app_open(
    wui_tk_app_window *window, const char *title, const char *app_id, wui_tk_vec2i size) {
    yasl_app_window *state = calloc(1u, sizeof(*state));
    if (!state) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    state->double_click_ms = -1;
    state->input.mouse_pos = wui_tk_vec2f_make(-10000.0f, -10000.0f);
    state->input.prev_mouse_pos = state->input.mouse_pos;
    window->state = state;
    state->loop = yasl_loop_create();
    if (!state->loop) {
        return errno == ENOMEM ? WUI_TK_ERR_OUT_OF_MEMORY : WUI_TK_ERR_IO;
    }
    int init_status = yasl_init(&(struct yasl_options){
        .loop = state->loop, .on_event = yasl_app_on_event, .userdata = window, .app_id = app_id,
    });
    if (init_status != 0) {
        return init_status == -ENOMEM ? WUI_TK_ERR_OUT_OF_MEMORY : WUI_TK_ERR_UNSUPPORTED;
    }
    state->initialized = true;

    wui_tk_gpu_native_handles handles;
    bool gpu = wui_tk_renderer_native_gpu_device(window->renderer, &handles);
    if (gpu && handles.backend == WUI_TK_GPU_BACKEND_VULKAN && !yasl_has_feature(YASL_FEATURE_VULKAN)) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    state->surface = yasl_surface_create(&(struct yasl_surface_options){
        .title = title, .width = size.x, .height = size.y,
        .type = gpu ? YASL_SURFACE_NATIVE : YASL_SURFACE_CPU,
    });
    if (!state->surface) {
        return errno == ENOMEM ? WUI_TK_ERR_OUT_OF_MEMORY : WUI_TK_ERR_UNSUPPORTED;
    }
    if (gpu) {
        state->gpu_attachment = wui_tk_yasl_gpu_attach(state->surface, &handles);
        if (!state->gpu_attachment) {
            return WUI_TK_ERR_UNSUPPORTED;
        }
        if (handles.backend == WUI_TK_GPU_BACKEND_METAL) {
            window->drawable.metal_layer = state->gpu_attachment;
        }
#if defined(WUI_TK_ENABLE_VULKAN) && !defined(__APPLE__)
        else {
            window->drawable.vk_surface = wui_tk_yasl_vulkan_attachment_surface(state->gpu_attachment);
        }
#endif
    }
    window->ui_host = (wui_tk_surface_host){
        .copy_text = yasl_app_copy,
        .paste_text = yasl_app_paste,
        .userdata = state,
        .double_click_interval_ms = yasl_app_double_click_interval,
        .set_text_input = yasl_app_text_input,
    };
    window->clipboard = (wui_tk_imm_clipboard_hooks){
        .get_text = yasl_app_clipboard_get, .set_text = yasl_app_copy, .userdata = state,
    };
    if (!window->ui) {
        yasl_app_text_input(state, &(wui_tk_text_input){0});
    }
    switch (yasl_get_backend()) {
        case YASL_BACKEND_WAYLAND: window->platform = "Wayland"; break;
        case YASL_BACKEND_X11: window->platform = "X11"; break;
        case YASL_BACKEND_COCOA: window->platform = "Cocoa"; break;
        default: window->platform = "YASL"; break;
    }
    return WUI_TK_OK;
}

static void yasl_app_close(wui_tk_app_window *window) {
    yasl_app_window *state = window->state;
    if (state->surface) {
        if (state->gpu_attachment) {
            wui_tk_yasl_gpu_detach(state->gpu_attachment, state->surface);
        }
        (void)yasl_surface_destroy(state->surface);
    }
    if (state->initialized) {
        (void)yasl_shutdown();
    }
    if (state->loop) {
        (void)yasl_loop_destroy(state->loop);
    }
    free(state);
}

static wui_tk_status yasl_app_pump(wui_tk_app_window *window, int timeout_ms) {
    yasl_app_window *state = window->state;
    int result = yasl_loop_step(state->loop, timeout_ms);
    return result < 0 || state->display_lost ? WUI_TK_ERR_IO : WUI_TK_OK;
}

static void yasl_app_woken(void *userdata) {
    (void)userdata;
}

static void yasl_app_wake(wui_tk_app_window *window) {
    yasl_app_window *state = window->state;
    (void)yasl_loop_post(state->loop, yasl_app_woken, NULL);
}

static void yasl_app_begin_input(wui_tk_app_window *window, uint32_t now_ms, wui_tk_imm_input *input) {
    yasl_app_window *state = window->state;
    yasl_app_input_snapshot(&state->input, now_ms, input);
#ifdef __APPLE__
    if (window->frame_log_enabled) {
        window->refresh_hint_ns = yasl_surface_frame_interval_ns(state->surface);
    }
#endif
}

static void yasl_app_end_input(wui_tk_app_window *window) {
    yasl_app_window *state = window->state;
    yasl_app_input_end_frame(&state->input);
#ifdef __APPLE__
    if (window->frame_log_enabled) {
        window->pointer_queued_ns = 0u;
        window->pointer_delivered_ns = 0u;
        window->pointer_moves = 0u;
    }
#endif
}

static void yasl_app_cursor(wui_tk_app_window *window, wui_tk_cursor cursor) {
    yasl_app_window *state = window->state;
    enum yasl_cursor native = translate_cursor(cursor);
    if (state->cursor != native) {
        (void)yasl_surface_set_cursor(state->surface, native);
        state->cursor = native;
    }
}

static wui_tk_status yasl_app_present_cpu(
    wui_tk_app_window *window, const wui_tk_scene *scene, const wui_tk_app_geometry *geometry,
    float dpr, wui_tk_color clear, uint32_t now_ms) {
    (void)geometry;
#ifdef WUI_TK_ENABLE_CPU_RENDER
    yasl_app_window *state = window->state;
    struct yasl_cpu_frame frame = {0};
    int result = yasl_cpu_acquire(state->surface, &frame);
    if (result != 0) {
        window->retry_frame = result == -EAGAIN;
        return WUI_TK_ERR_IO;
    }
    wui_tk_status status = wui_tk_renderer_render_xrgb(
        window->renderer, scene, frame.pixels,
        frame.pixel_width, frame.pixel_height, frame.stride_bytes / (int)sizeof(uint32_t),
        wui_tk_rect2i_make(0, 0, frame.pixel_width, frame.pixel_height), clear, dpr, now_ms);
    if (status != WUI_TK_OK) {
        yasl_cpu_discard(state->surface);
        return status;
    }
    result = yasl_cpu_commit(state->surface, NULL, 0);
    window->retry_frame = result == -ESTALE;
    return result == 0 ? WUI_TK_OK : WUI_TK_ERR_IO;
#else
    (void)window;
    (void)scene;
    (void)dpr;
    (void)clear;
    (void)now_ms;
    return WUI_TK_ERR_UNSUPPORTED;
#endif
}

const wui_tk_app_window_ops wui_tk_yasl_app_window_ops = {
    .open = yasl_app_open,
    .close = yasl_app_close,
    .pump = yasl_app_pump,
    .wake = yasl_app_wake,
    .geometry = yasl_app_geometry,
    .begin_input = yasl_app_begin_input,
    .end_input = yasl_app_end_input,
    .cursor = yasl_app_cursor,
    .present_cpu = yasl_app_present_cpu,
};
