#include "host/app_window.h"
#include "wui_tk/host_sdl3.h"
#include "wui_tk/unicode.h"

#include <SDL3/SDL.h>
#ifdef WUI_TK_ENABLE_VULKAN
#include <SDL3/SDL_vulkan.h>
#endif
#ifdef __APPLE__
#include <SDL3/SDL_metal.h>
#endif

#include <limits.h>
#include <math.h>
#include <stdlib.h>

typedef struct sdl3_app_window {
    SDL_Window *window;
    wui_tk_host_sdl3_state input;
    uint32_t *pixels;
    size_t pixel_capacity;
    bool initialized;
    bool paste_pending;
#ifdef WUI_TK_ENABLE_VULKAN
    VkInstance vk_instance;
    VkSurfaceKHR vk_surface;
#endif
#ifdef __APPLE__
    SDL_MetalView metal_view;
#endif
} sdl3_app_window;

static wui_tk_app_geometry sdl3_app_geometry(wui_tk_app_window *window) {
    sdl3_app_window *state = window->state;
    int width = 0, height = 0, pixel_width = 0, pixel_height = 0;
    (void)SDL_GetWindowSize(state->window, &width, &height);
    (void)SDL_GetWindowSizeInPixels(state->window, &pixel_width, &pixel_height);
    return (wui_tk_app_geometry){
        .size = { .x = width, .y = height }, .pixels = { .x = pixel_width, .y = pixel_height },
        .suspended = (SDL_GetWindowFlags(state->window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0,
    };
}

static float sdl3_app_dpr(SDL_Window *window) {
    int lw = 0, lh = 0, pw = 0, ph = 0;
    if (window && SDL_GetWindowSize(window, &lw, &lh) && lw > 0 &&
        SDL_GetWindowSizeInPixels(window, &pw, &ph) && pw > 0) {
        return (float)pw / (float)lw;
    }
    return 1.0f;
}

static wui_tk_vec2i sdl3_app_ui_size(wui_tk_app_window *window) {
    wui_tk_app_geometry g = sdl3_app_geometry(window);
    return (g.pixels.x > 0 && g.pixels.y > 0) ? g.pixels : g.size;
}

static uint32_t sdl3_app_ui_mods(SDL_Keymod m) {
    uint32_t out = 0u;
    if ((m & SDL_KMOD_SHIFT) != 0) out |= WUI_TK_UI_MOD_SHIFT;
    if ((m & SDL_KMOD_ALT) != 0) out |= WUI_TK_UI_MOD_ALT;
    if ((m & SDL_KMOD_CTRL) != 0) out |= WUI_TK_UI_MOD_CTRL;
    if ((m & SDL_KMOD_GUI) != 0) out |= WUI_TK_UI_MOD_SUPER;
    return out;
}

static void sdl3_app_copy(void *userdata, wui_tk_str text) {
    (void)userdata;
    wui_tk_host_sdl3_set_clipboard_text(text);
}

static void sdl3_app_paste(void *userdata) {
    sdl3_app_window *state = userdata;
    state->paste_pending = true;
}

static void sdl3_app_text_input(void *userdata, const wui_tk_text_input *input) {
    sdl3_app_window *state = userdata;
    if (!input) {
        if (SDL_TextInputActive(state->window)) {
            (void)SDL_StopTextInput(state->window);
        }
        return;
    }
    float dpr = sdl3_app_dpr(state->window);
    int32_t x = (int32_t)lroundf(input->caret_x / dpr);
    int32_t y = (int32_t)lroundf(input->caret_y / dpr);
    int32_t w = (int32_t)lroundf((input->caret_width >= 1.0f ? input->caret_width : 1.0f) / dpr);
    int32_t h = (int32_t)lroundf((input->caret_height >= 1.0f ? input->caret_height : 1.0f) / dpr);
    wui_tk_rect2i rect = wui_tk_rect2i_make(x, y, w > 0 ? w : 1, h > 0 ? h : 1);
    wui_tk_host_sdl3_set_text_input_rect(state->window, rect, 0);
}

static wui_tk_status sdl3_app_open(
    wui_tk_app_window *window, const char *title, const char *app_id, wui_tk_vec2i size) {
    sdl3_app_window *state = calloc(1u, sizeof(*state));
    if (!state) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    window->state = state;
    (void)SDL_SetAppMetadata(title, NULL, app_id);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    state->initialized = true;
    wui_tk_gpu_native_handles handles = {0};
    (void)wui_tk_renderer_native_gpu_device(window->renderer, &handles);
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (handles.backend == WUI_TK_GPU_BACKEND_VULKAN) {
        flags |= SDL_WINDOW_VULKAN;
    } else if (handles.backend == WUI_TK_GPU_BACKEND_METAL) {
        flags |= SDL_WINDOW_METAL;
    }
    state->window = SDL_CreateWindow(title, size.x, size.y, flags);
    if (!state->window) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    if (!handles.backend && !SDL_GetWindowSurface(state->window)) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
#ifdef WUI_TK_ENABLE_VULKAN
    if (handles.backend == WUI_TK_GPU_BACKEND_VULKAN) {
        state->vk_instance = (VkInstance)handles.vk_instance;
        if (!wui_tk_host_sdl3_create_vk_surface(
                state->window, handles.vk_instance, NULL, &state->vk_surface)) {
            return WUI_TK_ERR_UNSUPPORTED;
        }
        window->drawable.vk_surface = (void *)state->vk_surface;
    }
#endif
#ifdef __APPLE__
    if (handles.backend == WUI_TK_GPU_BACKEND_METAL) {
        state->metal_view = SDL_Metal_CreateView(state->window);
        if (!state->metal_view) {
            return WUI_TK_ERR_UNSUPPORTED;
        }
        window->drawable.metal_layer = SDL_Metal_GetLayer(state->metal_view);
        if (!window->drawable.metal_layer) {
            return WUI_TK_ERR_UNSUPPORTED;
        }
    }
#endif
    window->platform = SDL_GetCurrentVideoDriver();
    window->ui_host = (wui_tk_surface_host){
        .copy_text = sdl3_app_copy, .paste_text = sdl3_app_paste,
        .set_text_input = sdl3_app_text_input, .userdata = state,
    };
    window->clipboard = wui_tk_host_sdl3_clipboard_hooks();
    state->input.mouse_pos = wui_tk_vec2f_make(-10000.0f, -10000.0f);
    state->input.prev_mouse_pos = state->input.mouse_pos;
    if (!window->ui) {
        (void)SDL_StartTextInput(state->window);
    }
    return WUI_TK_OK;
}

static void sdl3_app_close(wui_tk_app_window *window) {
    sdl3_app_window *state = window->state;
#ifdef WUI_TK_ENABLE_VULKAN
    if (state->vk_surface) {
        SDL_Vulkan_DestroySurface(state->vk_instance, state->vk_surface, NULL);
    }
#endif
#ifdef __APPLE__
    if (state->metal_view) {
        SDL_Metal_DestroyView(state->metal_view);
    }
#endif
    wui_tk_host_sdl3_destroy(&state->input);
    if (state->window) {
        SDL_DestroyWindow(state->window);
    }
    if (state->initialized) {
        (void)wui_tk_host_sdl3_consume_wake_event(&(SDL_Event){ .type = SDL_EVENT_USER });
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    free(state->pixels);
    free(state);
}

static int32_t sdl3_ime_offset(wui_tk_str text, int32_t characters) {
    size_t offset = 0u;
    for (int32_t i = 0; i < characters && offset < text.len; ++i) {
        uint32_t codepoint;
        int bytes = wui_tk_utf8_decode_one(
            wui_tk_str_from(text.data + offset, text.len - offset), &codepoint);
        offset += bytes > 0 ? (size_t)bytes : 1u;
    }
    return offset <= INT32_MAX ? (int32_t)offset : INT32_MAX;
}

static void sdl3_app_dispatch(wui_tk_app_window *window, const SDL_Event *event) {
    sdl3_app_window *state = window->state;
    wui_tk_ui_event converted;
    uint64_t now = wui_tk_time_now_ns() / UINT64_C(1000000);
    if (event->type == SDL_EVENT_DROP_FILE) {
        if (event->drop.data && event->drop.data[0]) {
            float dpr = sdl3_app_dpr(state->window);
            wui_tk_vec2i pos = wui_tk_vec2i_make(
                (int32_t)lroundf(event->drop.x * dpr),
                (int32_t)lroundf(event->drop.y * dpr));
            wui_tk_str path = wui_tk_cstr(event->drop.data);
            wui_tk_ui_event drop = wui_tk_ui_event_drop_files(path.data, path.len, now);
            wui_tk_surface_prepare(window->ui);
            wui_tk_widget *target = wui_tk_surface_drop_target(window->ui, pos);
            if (target) {
                (void)wui_tk_surface_drop_event(window->ui, target, &drop);
            }
        }
        return;
    } else if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
        converted = (wui_tk_ui_event){
            .kind = WUI_TK_EVENT_POINTER, .time_ms = now,
            .data.pointer.kind = WUI_TK_POINTER_LEAVE,
        };
    } else if (event->type == SDL_EVENT_TEXT_EDITING) {
        wui_tk_str text = wui_tk_cstr(event->edit.text);
        int32_t start = event->edit.start > 0 ? event->edit.start : 0;
        int32_t length = event->edit.length > 0 ? event->edit.length : 0;
        int32_t end = length > INT32_MAX - start ? INT32_MAX : start + length;
        wui_tk_ime_text_event ime = {
            .data = text.data, .len = text.len,
            .begin = sdl3_ime_offset(text, start), .end = sdl3_ime_offset(text, end),
        };
        converted = wui_tk_ui_event_composition(&ime, now);
    } else if (!wui_tk_host_sdl3_translate_ui_event(event, &converted)) {
        return;
    } else if (converted.kind == WUI_TK_EVENT_POINTER) {
        float dpr = sdl3_app_dpr(state->window);
        if (event->type == SDL_EVENT_MOUSE_MOTION) {
            converted.data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)lroundf(event->motion.x * dpr), (int32_t)lroundf(event->motion.y * dpr));
        } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                   event->type == SDL_EVENT_MOUSE_BUTTON_UP) {
            converted.data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)lroundf(event->button.x * dpr), (int32_t)lroundf(event->button.y * dpr));
        } else if (event->type == SDL_EVENT_MOUSE_WHEEL) {
            converted.data.pointer.pos = wui_tk_vec2i_make(
                (int32_t)lroundf(event->wheel.mouse_x * dpr),
                (int32_t)lroundf(event->wheel.mouse_y * dpr));
        }
        converted.data.pointer.mods = sdl3_app_ui_mods(SDL_GetModState());
    } else if (event->type == SDL_EVENT_KEY_DOWN || event->type == SDL_EVENT_KEY_UP) {
        switch (event->key.key) {
            case SDLK_KP_PLUS: converted.data.key.keycode = '+'; break;
            case SDLK_KP_MINUS: converted.data.key.keycode = '-'; break;
            case SDLK_KP_0: converted.data.key.keycode = '0'; break;
            default: break;
        }
        if (event->type == SDL_EVENT_KEY_DOWN && SDL_TextInputActive(state->window)) {
            converted.data.key.text_deferred = 1u;
        }
    }
    converted.time_ms = now;
    (void)wui_tk_surface_dispatch(window->ui, &converted);
    if (state->paste_pending) {
        state->paste_pending = false;
        char *text = SDL_GetClipboardText();
        wui_tk_str paste = wui_tk_cstr(text);
        converted = wui_tk_ui_event_paste(paste.data, paste.len, now);
        (void)wui_tk_surface_dispatch(window->ui, &converted);
        SDL_free(text);
    }
}

static void sdl3_app_event(wui_tk_app_window *window, const SDL_Event *event) {
    sdl3_app_window *state = window->state;
    if (event->type == SDL_EVENT_QUIT || event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        window->close_requested = true;
        return;
    }
    if (wui_tk_host_sdl3_consume_wake_event(event)) {
        window->changed = true;
        return;
    }
    if (event->type >= SDL_EVENT_WINDOW_FIRST && event->type <= SDL_EVENT_WINDOW_LAST) {
        window->changed = true;
    }
    if (window->ui) {
        if (event->type == SDL_EVENT_WINDOW_RESIZED || event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            wui_tk_surface_resize(window->ui, sdl3_app_ui_size(window));
        }
        sdl3_app_dispatch(window, event);
    } else if (wui_tk_host_sdl3_push_event(&state->input, event)) {
        window->changed = true;
    }
}

static wui_tk_status sdl3_app_pump(wui_tk_app_window *window, int timeout_ms) {
    SDL_Event event;
    bool received;
    if (timeout_ms == 0) {
        received = SDL_PollEvent(&event);
    } else {
        SDL_ClearError();
        received = timeout_ms < 0 ? SDL_WaitEvent(&event) : SDL_WaitEventTimeout(&event, timeout_ms);
        if (!received && *SDL_GetError()) {
            return WUI_TK_ERR_IO;
        }
    }
    while (received) {
        sdl3_app_event(window, &event);
        if (window->closed || window->close_requested) {
            break;
        }
        received = SDL_PollEvent(&event);
    }
    return WUI_TK_OK;
}

static void sdl3_app_wake(wui_tk_app_window *window) {
    (void)window;
    wui_tk_host_sdl3_wake_main_loop();
}

static void sdl3_app_begin_input(wui_tk_app_window *window, uint32_t now_ms, wui_tk_imm_input *input) {
    sdl3_app_window *state = window->state;
    wui_tk_host_sdl3_begin_frame(&state->input, state->window, now_ms, input);
}

static void sdl3_app_end_input(wui_tk_app_window *window) {
    sdl3_app_window *state = window->state;
    wui_tk_host_sdl3_end_frame(&state->input);
}

static void sdl3_app_cursor(wui_tk_app_window *window, wui_tk_cursor cursor) {
    sdl3_app_window *state = window->state;
    wui_tk_host_sdl3_apply_cursor(&state->input, cursor);
}

static void sdl3_app_set_title(wui_tk_app_window *window, const char *title) {
    sdl3_app_window *state = window->state;
    if (state && state->window && title) {
        (void)SDL_SetWindowTitle(state->window, title);
    }
}

static wui_tk_native_window sdl3_app_native_window(const wui_tk_app_window *window) {
    const sdl3_app_window *state = window->state;
    wui_tk_native_window out = {0};
    if (!state || !state->window) {
        return out;
    }
    SDL_PropertiesID props = SDL_GetWindowProperties(state->window);
    if (!props) {
        return out;
    }
    void *ns = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
    if (ns) {
        out.kind = WUI_TK_NATIVE_WINDOW_NSWINDOW;
        out.ptr = ns;
        return out;
    }
    void *hwnd = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    if (hwnd) {
        out.kind = WUI_TK_NATIVE_WINDOW_HWND;
        out.ptr = hwnd;
        return out;
    }
    Sint64 x11 = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    if (x11 > 0) {
        out.kind = WUI_TK_NATIVE_WINDOW_X11;
        out.handle = (uint64_t)x11;
    }
    return out;
}

static wui_tk_status sdl3_app_present_cpu(
    wui_tk_app_window *window, const wui_tk_scene *scene, const wui_tk_app_geometry *geometry,
    float dpr, wui_tk_color clear, uint32_t now_ms) {
#ifdef WUI_TK_ENABLE_CPU_RENDER
    sdl3_app_window *state = window->state;
    SDL_Surface *surface = SDL_GetWindowSurface(state->window);
    if (!surface) {
        return WUI_TK_ERR_IO;
    }
    if (surface->w != geometry->pixels.x || surface->h != geometry->pixels.y) {
        /* Force SDL to recreate a cached window surface whose pixel size lags
         * behind a Retina backing scale or resize event. */
        (void)SDL_DestroyWindowSurface(state->window);
        surface = SDL_GetWindowSurface(state->window);
        if (!surface || surface->w != geometry->pixels.x || surface->h != geometry->pixels.y) {
            window->retry_frame = true;
            return WUI_TK_ERR_IO;
        }
    }
    bool convert = surface->format != SDL_PIXELFORMAT_XRGB8888 ||
                   (surface->pitch % (int)sizeof(uint32_t)) != 0;
    if (convert) {
        if (surface->w > INT_MAX / (int)sizeof(uint32_t) ||
            (size_t)surface->h > SIZE_MAX / sizeof(uint32_t) / (size_t)surface->w) {
            return WUI_TK_ERR_OVERFLOW;
        }
        size_t count = (size_t)surface->w * (size_t)surface->h;
        if (count > state->pixel_capacity) {
            uint32_t *pixels = realloc(state->pixels, count * sizeof(*pixels));
            if (!pixels) {
                return WUI_TK_ERR_OUT_OF_MEMORY;
            }
            state->pixels = pixels;
            state->pixel_capacity = count;
        }
    }

    if (!SDL_LockSurface(surface)) {
        return WUI_TK_ERR_IO;
    }
    uint32_t *pixels = convert ? state->pixels : surface->pixels;
    int32_t stride = convert ? surface->w : surface->pitch / (int)sizeof(uint32_t);
    wui_tk_status status = wui_tk_renderer_render_xrgb(
        window->renderer, scene, pixels, surface->w, surface->h, stride,
        wui_tk_rect2i_make(0, 0, surface->w, surface->h), clear, dpr, now_ms);
    if (status == WUI_TK_OK && convert &&
        !SDL_ConvertPixels(surface->w, surface->h, SDL_PIXELFORMAT_XRGB8888,
                           pixels, stride * (int)sizeof(uint32_t),
                           surface->format, surface->pixels, surface->pitch)) {
        status = WUI_TK_ERR_IO;
    }
    SDL_UnlockSurface(surface);
    if (status == WUI_TK_OK && !SDL_UpdateWindowSurface(state->window)) {
        status = WUI_TK_ERR_IO;
    }
    return status;
#else
    (void)window;
    (void)scene;
    (void)geometry;
    (void)dpr;
    (void)clear;
    (void)now_ms;
    return WUI_TK_ERR_UNSUPPORTED;
#endif
}

const wui_tk_app_window_ops wui_tk_sdl3_app_window_ops = {
    .open = sdl3_app_open,
    .close = sdl3_app_close,
    .pump = sdl3_app_pump,
    .wake = sdl3_app_wake,
    .geometry = sdl3_app_geometry,
    .begin_input = sdl3_app_begin_input,
    .end_input = sdl3_app_end_input,
    .cursor = sdl3_app_cursor,
    .set_title = sdl3_app_set_title,
    .native_window = sdl3_app_native_window,
    .present_cpu = sdl3_app_present_cpu,
};
