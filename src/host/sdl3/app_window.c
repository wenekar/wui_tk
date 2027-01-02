#include "wui_tk/host_sdl3.h"
#include "wui_tk/host_spi.h"

#include <SDL3/SDL.h>
#ifdef WUI_TK_ENABLE_VULKAN
#include <SDL3/SDL_vulkan.h>
#endif
#ifdef WUI_TK_ENABLE_METAL
#include <SDL3/SDL_metal.h>
#endif

#include <limits.h>
#include <math.h>
#include <stdlib.h>

typedef struct sdl3_app_window {
    SDL_Window *window;
    wui_tk_host_sdl3_state input;
    wui_tk_host_sdl3_surface_state surface_state;
    uint32_t *pixels;
    size_t pixel_capacity;
    bool initialized;
    bool focused;
#ifdef WUI_TK_ENABLE_VULKAN
    VkInstance vk_instance;
    VkSurfaceKHR vk_surface;
#endif
#ifdef WUI_TK_ENABLE_METAL
    SDL_MetalView metal_view;
    wui_tk_host_metal_observer_box *metal_observer;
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

#ifdef WUI_TK_ENABLE_VULKAN
static bool sdl3_app_bind_vulkan(wui_tk_app_window *window, wui_tk_gpu_native_handles *handles) {
    sdl3_app_window *state = window->state;
    if (state->vk_surface) {
        SDL_Vulkan_DestroySurface(state->vk_instance, state->vk_surface, NULL);
        state->vk_surface = 0;
        state->vk_instance = 0;
        window->drawable.vk_surface = NULL;
    }
    if (!handles) {
        return true;
    }
    VkSurfaceKHR surface = 0;
    if (!wui_tk_host_sdl3_create_vk_surface(state->window, handles->vk_instance, NULL, &surface)) {
        return false;
    }
    state->vk_instance = (VkInstance)handles->vk_instance;
    state->vk_surface = surface;
    window->drawable.vk_surface = (void *)surface;
    return true;
}
#endif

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
#ifdef WUI_TK_ENABLE_METAL
    } else if (handles.backend == WUI_TK_GPU_BACKEND_METAL) {
        flags |= SDL_WINDOW_METAL;
#endif
    }
    state->window = SDL_CreateWindow(title, size.x, size.y, flags);
    if (!state->window) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    if (!handles.backend && !SDL_GetWindowSurface(state->window)) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
#ifdef WUI_TK_ENABLE_VULKAN
    if (handles.backend == WUI_TK_GPU_BACKEND_VULKAN &&
        !sdl3_app_bind_vulkan(window, &handles)) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
#endif
#ifdef WUI_TK_ENABLE_METAL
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
    window->ui_host = wui_tk_host_sdl3_surface_host(&state->surface_state, state->window);
#ifdef WUI_TK_ENABLE_METAL
    if (window->observer.begin_present || window->observer.on_presented) {
        state->metal_observer = wui_tk_host_metal_observer_new(&window->observer);
        if (!state->metal_observer) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }
#endif
    SDL_WindowFlags cur_flags = SDL_GetWindowFlags(state->window);
    state->focused = (cur_flags & SDL_WINDOW_INPUT_FOCUS) != 0;
    window->initial_focused = state->focused;
    window->initial_fullscreen = (cur_flags & SDL_WINDOW_FULLSCREEN) != 0;
    return WUI_TK_OK;
}

static void sdl3_app_close(wui_tk_app_window *window) {
    sdl3_app_window *state = window->state;
#ifdef WUI_TK_ENABLE_METAL
    wui_tk_host_metal_observer_detach(state->metal_observer);
    state->metal_observer = NULL;
#endif
#ifdef WUI_TK_ENABLE_VULKAN
    (void)sdl3_app_bind_vulkan(window, NULL);
#endif
#ifdef WUI_TK_ENABLE_METAL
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

static void sdl3_app_event(wui_tk_app_window *window, const SDL_Event *event) {
    if (event->type == SDL_EVENT_QUIT || event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        window->close_requested = true;
        return;
    }
    if (wui_tk_host_sdl3_consume_wake_event(event)) {
        /* A wake only interrupts pump. Redraw requests have their own flag,
         * and a drawable worker wake must not schedule another frame. */
        return;
    }
    if (event->type >= SDL_EVENT_WINDOW_FIRST && event->type <= SDL_EVENT_WINDOW_LAST &&
        event->type != SDL_EVENT_WINDOW_MOUSE_ENTER &&
        event->type != SDL_EVENT_WINDOW_MOUSE_LEAVE) {
        window->changed = true;
    }
    sdl3_app_window *state = window->state;
    if (event->type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
        if (!state->focused) {
            state->focused = true;
            wui_tk_host_sdl3_observe_event(&window->observer, event);
        }
    } else if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        if (state->focused) {
            state->focused = false;
            wui_tk_host_sdl3_observe_event(&window->observer, event);
        }
    } else {
        wui_tk_host_sdl3_observe_event(&window->observer, event);
    }
    (void)wui_tk_host_sdl3_dispatch_surface_event(&state->surface_state, window->ui, event);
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
    if (surface->w <= 0 || surface->h <= 0 || surface->pitch < 0) {
        return WUI_TK_ERR_IO;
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

static uint32_t sdl3_app_refresh_ns(SDL_Window *window) {
    SDL_DisplayID display = SDL_GetDisplayForWindow(window);
    const SDL_DisplayMode *mode = display ? SDL_GetCurrentDisplayMode(display) : NULL;
    if (!mode) {
        return 0u;
    }
    if (mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0) {
        double ns = (double)mode->refresh_rate_denominator * 1e9 /
                    (double)mode->refresh_rate_numerator;
        if (isfinite(ns) && ns >= 1.0 && ns <= (double)UINT32_MAX) {
            return (uint32_t)(ns + 0.5);
        }
    } else if (isfinite(mode->refresh_rate) && mode->refresh_rate > 0.0f) {
        double ns = 1e9 / (double)mode->refresh_rate;
        if (isfinite(ns) && ns >= 1.0 && ns <= (double)UINT32_MAX) {
            return (uint32_t)(ns + 0.5);
        }
    }
    return 0u;
}

static uint64_t sdl3_app_frame_interval_ns(wui_tk_app_window *window) {
    sdl3_app_window *state = window->state;
    return sdl3_app_refresh_ns(state->window);
}

#if defined(WUI_TK_ENABLE_METAL) && defined(WUI_TK_ENABLE_CELL_GRID)
static wui_tk_grid_result sdl3_app_present_gpu(
    wui_tk_app_window *window,
    wui_tk_framebuffer_history *history,
    const wui_tk_grid_frame *frame,
    const wui_tk_app_geometry *geometry) {
    if (!window || !frame || !geometry ||
        geometry->pixels.x <= 0 || geometry->pixels.y <= 0) {
        return (wui_tk_grid_result){0};
    }
    sdl3_app_window *state = window->state;
    if (window->drawable.metal_layer && state->metal_observer) {
        uint32_t refresh_ns = sdl3_app_refresh_ns(state->window);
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

const wui_tk_app_window_ops wui_tk_sdl3_app_window_ops = {
    .open = sdl3_app_open,
    .close = sdl3_app_close,
#ifdef WUI_TK_ENABLE_VULKAN
    .bind_vulkan = sdl3_app_bind_vulkan,
#endif
    .pump = sdl3_app_pump,
    .wake = sdl3_app_wake,
    .geometry = sdl3_app_geometry,
    .cursor = sdl3_app_cursor,
    .set_title = sdl3_app_set_title,
    .native_window = sdl3_app_native_window,
    .frame_interval_ns = sdl3_app_frame_interval_ns,
    .present_cpu = sdl3_app_present_cpu,
#if defined(WUI_TK_ENABLE_METAL) && defined(WUI_TK_ENABLE_CELL_GRID)
    .present_gpu = sdl3_app_present_gpu,
#endif
};
