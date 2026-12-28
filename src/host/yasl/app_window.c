#include "host/yasl/events.h"
#include "host/yasl/gpu_surface_internal.h"
#include "host/yasl/present.h"
#include "wui_tk/damage.h"
#include "wui_tk/host_spi.h"
#include "wui_tk/host_yasl.h"

#include <yasl/yasl.h>

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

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

typedef struct yasl_app_window {
    yasl_loop *loop;
    yasl_surface *surface;
    void *gpu_attachment;
#ifdef WUI_TK_ENABLE_METAL
    wui_tk_host_metal_observer_box *metal_observer;
#endif
    wui_tk_yasl_present_ring present;
    enum yasl_cursor cursor;
    int double_click_ms;
    bool initialized;
    bool display_lost;
    bool focused;
    /* The opacity that the surface declares, and whether it declared one. */
    bool opaque;
    bool opaque_set;
    /* An event callback is on the stack, so a frame would re-enter the UI. */
    bool dispatching;
    /* The loop timer that draws while the system blocks the pump, or 0, and how often it fired
     * during the current pump. */
    uint64_t frame_timer;
    unsigned frame_ticks;
} yasl_app_window;

static void cancel_frame_timer(yasl_app_window *state) {
    if (state->frame_timer) {
        (void)yasl_loop_del_timer(state->loop, state->frame_timer);
        state->frame_timer = 0u;
    }
}

/* A loop step calls its due timers once, after the wait. A second call during one pump means
 * that the system blocks the wait, as an open menu does on macOS, and YASL services the loop
 * from inside it. Only then does the timer draw. Otherwise the pump returns, and the runner
 * draws. */
static uint64_t frame_timer_due(void *userdata, uint64_t id, uint64_t interval_ns) {
    (void)id;
    (void)interval_ns;
    wui_tk_app_window *window = userdata;
    yasl_app_window *state = window->state;
    if (state->display_lost) {
        state->frame_timer = 0u;
        return 0u;
    }
    int wait_ms = 0;
    if (state->frame_ticks++ > 0u) {
        wait_ms = window->draw ? window->draw(window, false) : -1;
    }
    if (wait_ms < 0) {
        state->frame_timer = 0u;
        return 0u;
    }
    return UINT64_C(1000000) * (uint64_t)(wait_ms > 0 ? wait_ms : 1);
}

/* Arms the frame timer to fire after wait_ms, or cancels it when wait_ms is negative. */
static void schedule_frame(wui_tk_app_window *window, int wait_ms) {
    yasl_app_window *state = window->state;
    cancel_frame_timer(state);
    if (wait_ms >= 0) {
        state->frame_timer = yasl_loop_add_timer(
            state->loop, UINT64_C(1000000) * (uint64_t)wait_ms, frame_timer_due, window);
    }
}

/* YASL calls it when the frame must show together with a new size or scale. */
static void yasl_app_refresh(yasl_surface *surface) {
    wui_tk_app_window *window = yasl_surface_get_userdata(surface);
    yasl_app_window *state = window->state;
    if (state->display_lost) {
        return;
    }
    if (!window->draw || state->dispatching) {
        window->changed = true;
        return;
    }
    schedule_frame(window, window->draw(window, true));
}

static wui_tk_app_geometry yasl_app_geometry(wui_tk_app_window *window) {
    yasl_app_window *state = window->state;
    struct yasl_surface_info info = yasl_surface_get_info(state->surface);
    return (wui_tk_app_geometry){
        .size = { .x = info.width, .y = info.height },
        .pixels = { .x = info.pixel_width, .y = info.pixel_height },
        .suspended = (info.state & YASL_STATE_SUSPENDED) != 0,
    };
}

static double yasl_app_scale(const yasl_app_window *state) {
    struct yasl_surface_info info = yasl_surface_get_info(state->surface);
    if (info.scale > 0.0) {
        return info.scale;
    }
    if (info.width > 0 && info.pixel_width > 0) {
        return (double)info.pixel_width / (double)info.width;
    }
    return 1.0;
}

static wui_tk_vec2i yasl_app_ui_size(wui_tk_app_window *window) {
    wui_tk_app_geometry g = yasl_app_geometry(window);
    return (g.pixels.x > 0 && g.pixels.y > 0) ? g.pixels : g.size;
}

static bool ascii_ieq(const char *a, const char *b) {
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
}

static float clamp_scroll_lines(double value) {
    if (value > WUI_TK_INPUT_SCROLL_MAX_LINES) {
        return WUI_TK_INPUT_SCROLL_MAX_LINES;
    }
    if (value < -WUI_TK_INPUT_SCROLL_MAX_LINES) {
        return -WUI_TK_INPUT_SCROLL_MAX_LINES;
    }
    return (float)value;
}

static void yasl_app_dispatch(wui_tk_app_window *window, const yasl_event *event, uint64_t now) {
    yasl_app_window *state = window->state;
    wui_tk_surface *ui = window->ui;
    wui_tk_ui_event converted;
    switch (event->type) {
        case YASL_EVENT_CLIPBOARD:
            if (event->action != YASL_TRANSFER_OK) {
                return;
            }
            converted = wui_tk_ui_event_paste(event->text, event->length, now);
            converted.flags = event->clipboard.content == YASL_CLIPBOARD_FILE_PATHS
                ? WUI_TK_PASTE_FILE_PATHS : 0u;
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
        case YASL_EVENT_SCROLL: {
            double lines_x = event->scroll.lines_x;
            double lines_y = event->scroll.lines_y;
            if (lines_y == 0.0 && lines_x == 0.0) {
                lines_x = event->scroll.pixels_x / 20.0;
                lines_y = event->scroll.pixels_y / 20.0;
            }
            double up = -lines_y;
            double right = lines_x;
            double scale = yasl_app_scale(state);
            wui_tk_vec2i pos = wui_tk_vec2i_make(
                (int32_t)lround(event->x * scale), (int32_t)lround(event->y * scale));
            uint32_t mods = wui_tk_yasl_translate_mods(event->mods);
            if (up != 0.0) {
                wui_tk_ui_event ev = {
                    .kind = WUI_TK_EVENT_POINTER,
                    .time_ms = now,
                    .data.pointer = {
                        .kind = WUI_TK_POINTER_SCROLL,
                        .button = up > 0.0
                            ? (uint32_t)WUI_TK_POINTER_WHEEL_UP
                            : (uint32_t)WUI_TK_POINTER_WHEEL_DOWN,
                        .pos = pos,
                        .scroll_delta = clamp_scroll_lines(up),
                        .scroll_lines = up > 0.0 ? 1 : -1,
                        .mods = mods,
                    },
                };
                (void)wui_tk_surface_dispatch(ui, &ev);
            }
            if (right != 0.0) {
                wui_tk_ui_event ev = {
                    .kind = WUI_TK_EVENT_POINTER,
                    .time_ms = now,
                    .data.pointer = {
                        .kind = WUI_TK_POINTER_SCROLL,
                        .button = right > 0.0
                            ? (uint32_t)WUI_TK_POINTER_WHEEL_RIGHT
                            : (uint32_t)WUI_TK_POINTER_WHEEL_LEFT,
                        .pos = pos,
                        .scroll_delta = clamp_scroll_lines(right),
                        .scroll_lines = right > 0.0 ? 1 : -1,
                        .mods = mods,
                    },
                };
                (void)wui_tk_surface_dispatch(ui, &ev);
            }
            return;
        }
        case YASL_EVENT_DROP:
            if (event->action == YASL_DROP_RELEASE && event->text && event->length > 0u &&
                (!event->drop.mime[0] || ascii_ieq(event->drop.mime, "text/uri-list"))) {
                double scale = yasl_app_scale(state);
                wui_tk_vec2i pos = wui_tk_vec2i_make(
                    (int32_t)lround(event->x * scale), (int32_t)lround(event->y * scale));
                wui_tk_ui_event drop = wui_tk_ui_event_drop_files(event->text, event->length, now);
                wui_tk_surface_prepare(ui);
                wui_tk_widget *target = wui_tk_surface_drop_target(ui, pos);
                if (target) {
                    (void)wui_tk_surface_drop_event(ui, target, &drop);
                }
            }
            return;
        default:
            if (!wui_tk_host_yasl_translate_event(event, now, &converted)) {
                return;
            }
            if (event->type == YASL_EVENT_POINTER) {
                if (event->action != YASL_POINTER_LEAVE) {
                    double scale = yasl_app_scale(state);
                    converted.data.pointer.pos = wui_tk_vec2i_make(
                        (int32_t)lround(event->x * scale), (int32_t)lround(event->y * scale));
                }
            } else if (event->type == YASL_EVENT_KEY) {
                switch (event->key.key) {
                    case YASL_KEY_KP_ADD:
                        converted.data.key.key = (uint8_t)WUI_TK_UI_KEY_CHAR;
                        converted.data.key.text = '+';
                        break;
                    case YASL_KEY_KP_SUBTRACT:
                        converted.data.key.key = (uint8_t)WUI_TK_UI_KEY_CHAR;
                        converted.data.key.text = '-';
                        break;
                    case YASL_KEY_KP_0:
                        converted.data.key.key = (uint8_t)WUI_TK_UI_KEY_CHAR;
                        converted.data.key.text = '0';
                        break;
                    default: break;
                }
                if (event->key.text_input == YASL_KEY_TEXT_COMMIT ||
                    event->key.text_input == YASL_KEY_TEXT_COMPOSITION) {
                    converted.data.key.text_deferred = 1u;
                }
            }
            break;
    }
    (void)wui_tk_surface_dispatch(ui, &converted);
}

static void handle_event(wui_tk_app_window *window, const yasl_event *event) {
    yasl_app_window *state = window->state;
    if (event->type == YASL_EVENT_DISPLAY_LOST) {
        state->display_lost = true;
        cancel_frame_timer(state);
        wui_tk_yasl_present_flush(&state->present);
        return;
    }
    if (state->display_lost) {
        return;
    }
    if (event->surface && event->surface != state->surface) {
        return;
    }
    uint64_t now = wui_tk_time_now_ns() / UINT64_C(1000000);
    switch (event->type) {
        case YASL_EVENT_CLOSE:
        case YASL_EVENT_QUIT:
            window->close_requested = true;
            break;
        case YASL_EVENT_WINDOW:
            wui_tk_surface_resize(window->ui, yasl_app_ui_size(window));
            {
                bool fullscreen = (event->window.state & YASL_STATE_FULLSCREEN) != 0;
                if (window->observer.on_fullscreen) {
                    window->observer.on_fullscreen(window->observer.userdata, fullscreen);
                }
                bool focused = (event->window.state & YASL_STATE_ACTIVATED) != 0;
                if (focused != state->focused) {
                    state->focused = focused;
                    if (window->observer.on_focus) {
                        window->observer.on_focus(window->observer.userdata, focused);
                    }
                }
                wui_tk_ui_event focus = wui_tk_ui_event_window_focus(focused, now);
                (void)wui_tk_surface_dispatch(window->ui, &focus);
            }
            window->changed = true;
            break;
        case YASL_EVENT_REFRESH:
            window->changed = true;
            break;
        case YASL_EVENT_PRESENTED:
            wui_tk_yasl_present_complete(&state->present, event);
            break;
        default:
            if (event->type == YASL_EVENT_KEY && event->action == YASL_KEY_PRESS &&
                window->observer.on_key_input) {
                window->observer.on_key_input(window->observer.userdata);
            }
            yasl_app_dispatch(window, event, now);
            break;
    }
}

static void yasl_app_on_event(void *userdata, const yasl_event *event) {
    wui_tk_app_window *window = userdata;
    yasl_app_window *state = window->state;
    state->dispatching = true;
    handle_event(window, event);
    state->dispatching = false;
    if (state->display_lost) {
        cancel_frame_timer(state);
    } else {
        schedule_frame(window, 0);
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
        .userdata = window, .refresh = yasl_app_refresh,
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
#ifdef WUI_TK_ENABLE_VULKAN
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
    switch (yasl_get_backend()) {
        case YASL_BACKEND_WAYLAND: window->platform = "Wayland"; break;
        case YASL_BACKEND_X11: window->platform = "X11"; break;
        case YASL_BACKEND_COCOA: window->platform = "Cocoa"; break;
        default: window->platform = "YASL"; break;
    }
#ifdef WUI_TK_ENABLE_METAL
    if (window->observer.begin_present || window->observer.on_presented) {
        state->metal_observer = wui_tk_host_metal_observer_new(&window->observer);
        if (!state->metal_observer) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }
#endif
    struct yasl_surface_info info = yasl_surface_get_info(state->surface);
    state->focused = (info.state & YASL_STATE_ACTIVATED) != 0;
    window->initial_focused = state->focused;
    window->initial_fullscreen = (info.state & YASL_STATE_FULLSCREEN) != 0;
    return WUI_TK_OK;
}

static void yasl_app_close(wui_tk_app_window *window) {
    yasl_app_window *state = window->state;
#ifdef WUI_TK_ENABLE_METAL
    wui_tk_host_metal_observer_detach(state->metal_observer);
    state->metal_observer = NULL;
#endif
    cancel_frame_timer(state);
    wui_tk_yasl_present_flush(&state->present);
    if (state->surface) {
        if (state->gpu_attachment) {
            wui_tk_yasl_gpu_detach(state->gpu_attachment, state->surface);
            state->gpu_attachment = NULL;
        }
        (void)yasl_surface_destroy(state->surface);
        state->surface = NULL;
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
    if (state->display_lost) {
        return WUI_TK_ERR_IO;
    }
    state->frame_ticks = 0u;
    schedule_frame(window, timeout_ms > 0 ? timeout_ms : -1);
    int result = yasl_loop_step(state->loop, timeout_ms);
    cancel_frame_timer(state);
    return result < 0 || state->display_lost ? WUI_TK_ERR_IO : WUI_TK_OK;
}

#ifndef YASL_HAS_LOOP_WAKE
static void yasl_app_woken(void *userdata) {
    (void)userdata;
}
#endif

static void yasl_app_wake(wui_tk_app_window *window) {
    yasl_app_window *state = window->state;
#ifdef YASL_HAS_LOOP_WAKE
    yasl_loop_wake(state->loop);
#else
    (void)yasl_loop_post(state->loop, yasl_app_woken, NULL);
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

static void yasl_app_set_title(wui_tk_app_window *window, const char *title) {
    yasl_app_window *state = window->state;
    if (state && state->surface && title) {
        (void)yasl_surface_set_title(state->surface, title);
    }
}

static wui_tk_native_window yasl_app_native_window(const wui_tk_app_window *window) {
    const yasl_app_window *state = window->state;
    wui_tk_native_window out = {0};
    struct yasl_native native = {0};
    if (!state || !state->surface || yasl_surface_get_native(state->surface, &native) != 0) {
        return out;
    }
    if (native.ns_window) {
        out.kind = WUI_TK_NATIVE_WINDOW_NSWINDOW;
        out.ptr = native.ns_window;
    } else if (native.x11_window) {
        out.kind = WUI_TK_NATIVE_WINDOW_X11;
        out.handle = (uint64_t)native.x11_window;
    }
    return out;
}

static uint64_t yasl_app_frame_interval_ns(wui_tk_app_window *window) {
    yasl_app_window *state = window->state;
    return yasl_surface_frame_interval_ns(state->surface);
}

static wui_tk_status yasl_app_present_cpu(
    wui_tk_app_window *window, const wui_tk_scene *scene, const wui_tk_app_geometry *geometry,
    float dpr, wui_tk_color clear, uint32_t now_ms) {
    (void)geometry;
#ifdef WUI_TK_ENABLE_CPU_RENDER
    yasl_app_window *state = window->state;
    if (state->display_lost) {
        window->retry_frame = false;
        return WUI_TK_ERR_IO;
    }
    /* An opaque clear color covers every pixel, so the compositor can skip what lies under
     * the window and, with an XRGB8888 buffer, blending. */
    bool opaque = clear.a == 255u;
    if (!state->opaque_set || opaque != state->opaque) {
        state->opaque_set = yasl_surface_set_opaque(state->surface, opaque) == 0;
        state->opaque = opaque;
    }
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
    uint64_t token = 0;
    struct yasl_damage damage[WUI_TK_DAMAGE_MAX_RECTS];
    int damage_count = 0;
#ifndef __APPLE__
    /* Cocoa gives CPU frames no presentation feedback, so they stay untagged. */
    token = wui_tk_yasl_present_mark(&state->present, window->cpu_present, state->surface,
                                     window->frame_start_ns);
    /* The frame renders every pixel, so each buffer is complete, and the surface damage only
     * has to cover the pixels that differ from the previous commit. */
    const wui_tk_damage *d = window->cpu_damage;
    if (d && !wui_tk_damage_is_all(d)) {
        for (int32_t i = 0; i < d->count; i++) {
            damage[i] = (struct yasl_damage){
                d->rects[i].x, d->rects[i].y, d->rects[i].width, d->rects[i].height,
            };
        }
        damage_count = d->count;
    }
#endif
    result = yasl_cpu_commit(state->surface, damage_count ? damage : NULL, damage_count, token);
    if (token) {
        wui_tk_yasl_present_settle(&state->present, token, result, wui_tk_time_now_ns());
    }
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

#if defined(WUI_TK_ENABLE_METAL) && defined(WUI_TK_ENABLE_CELL_GRID)
static wui_tk_grid_result yasl_app_present_gpu(
    wui_tk_app_window *window,
    wui_tk_framebuffer_history *history,
    const wui_tk_grid_frame *frame,
    const wui_tk_app_geometry *geometry) {
    yasl_app_window *state = window->state;
    if (window->drawable.metal_layer && state->metal_observer) {
        uint32_t refresh_ns = (uint32_t)yasl_surface_frame_interval_ns(state->surface);
        return wui_tk_host_metal_draw_grid(
            window->renderer, history, frame, &window->drawable,
            geometry->pixels, refresh_ns, state->metal_observer);
    }
    wui_tk_gpu_target_desc drawable = window->drawable;
    drawable.width = (uint32_t)geometry->pixels.x;
    drawable.height = (uint32_t)geometry->pixels.y;
    wui_tk_framebuffer fb = {
        .history = history,
        .drawable = &drawable,
        .size = geometry->pixels,
    };
    return wui_tk_renderer_draw_grid(window->renderer, &fb, frame);
}
#endif

const wui_tk_app_window_ops wui_tk_yasl_app_window_ops = {
    .open = yasl_app_open,
    .close = yasl_app_close,
    .pump = yasl_app_pump,
    .wake = yasl_app_wake,
    .geometry = yasl_app_geometry,
    .cursor = yasl_app_cursor,
    .set_title = yasl_app_set_title,
    .native_window = yasl_app_native_window,
    .frame_interval_ns = yasl_app_frame_interval_ns,
    .present_cpu = yasl_app_present_cpu,
#if defined(WUI_TK_ENABLE_METAL) && defined(WUI_TK_ENABLE_CELL_GRID)
    .present_gpu = yasl_app_present_gpu,
#endif
};
