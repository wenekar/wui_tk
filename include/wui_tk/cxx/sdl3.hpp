/* Header-only C++20 ergonomics for wui_tk SDL3 retained host integration and resize pacing. */

#ifndef WUI_TK_CXX_SDL3_HPP
#define WUI_TK_CXX_SDL3_HPP

#include "wui_tk/cxx/base.hpp"
#include "wui_tk/host_sdl3.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace wui_tk {

/* Move-only RAII wrapper around wui_tk_host_sdl3_state. */
class HostSdl3 {
public:
    HostSdl3() noexcept = default;
    ~HostSdl3() noexcept { wui_tk_host_sdl3_destroy(&m_state); }

    HostSdl3(const HostSdl3 &) = delete;
    HostSdl3 &operator=(const HostSdl3 &) = delete;

    HostSdl3(HostSdl3 &&other) noexcept
        : m_state(std::exchange(other.m_state, wui_tk_host_sdl3_state{})) {}

    HostSdl3 &operator=(HostSdl3 &&other) noexcept {
        if (this != &other) {
            wui_tk_host_sdl3_destroy(&m_state);
            m_state = std::exchange(other.m_state, wui_tk_host_sdl3_state{});
        }
        return *this;
    }

    void apply_cursor(wui_tk_cursor cursor) noexcept { wui_tk_host_sdl3_apply_cursor(&m_state, cursor); }

    [[nodiscard]] wui_tk_host_sdl3_state *raw() noexcept { return &m_state; }
    [[nodiscard]] const wui_tk_host_sdl3_state *raw() const noexcept { return &m_state; }

    static void wake_main_loop() noexcept { wui_tk_host_sdl3_wake_main_loop(); }
    static bool consume_wake_event(const union SDL_Event *event) noexcept {
        return wui_tk_host_sdl3_consume_wake_event(event);
    }

    static bool translate_ui_event(const union SDL_Event *event, wui_tk_ui_event &out_event) noexcept {
        return wui_tk_host_sdl3_translate_ui_event(event, &out_event);
    }

    [[nodiscard]] static wui_tk_surface_host surface_host(
        wui_tk_host_sdl3_surface_state &state,
        struct SDL_Window *window) noexcept {
        return wui_tk_host_sdl3_surface_host(&state, window);
    }

    static bool dispatch_surface_event(
        wui_tk_host_sdl3_surface_state &state,
        struct wui_tk_surface *surface,
        const union SDL_Event *event) noexcept {
        return wui_tk_host_sdl3_dispatch_surface_event(&state, surface, event);
    }

    static void observe_event(const wui_tk_host_observer *observer, const union SDL_Event *event) noexcept {
        wui_tk_host_sdl3_observe_event(observer, event);
    }

    static void update_display_scale(
        struct SDL_Window *window,
        wui_tk_vec2f *out_logical_size = nullptr,
        float *out_dpr = nullptr) noexcept {
        wui_tk_host_sdl3_update_display_scale(window, out_logical_size, out_dpr);
    }

    [[nodiscard]] static std::string clipboard_text() {
        Arena scratch;
        const wui_tk_str s = wui_tk_host_sdl3_get_clipboard_text(scratch.raw());
        return (s.data && s.len > 0) ? std::string(s.data, s.len) : std::string{};
    }

    static void set_clipboard_text(std::string_view utf8) noexcept {
        wui_tk_host_sdl3_set_clipboard_text(to_str(utf8));
    }

    static void set_text_input_rect(
        struct SDL_Window *window,
        wui_tk_rect2i rect,
        int32_t cursor_offset_px = 0) noexcept {
        wui_tk_host_sdl3_set_text_input_rect(window, rect, cursor_offset_px);
    }

    [[nodiscard]] static std::span<const char *const> vk_instance_extensions() noexcept {
        uint32_t count = 0;
        const char *const *exts = wui_tk_host_sdl3_vk_instance_extensions(&count);
        return (exts && count > 0) ? std::span<const char *const>{ exts, count }
                                   : std::span<const char *const>{};
    }

    static bool create_vk_surface(
        struct SDL_Window *window,
        void *vk_instance,
        const void *vk_alloc,
        void *out_vk_surface) noexcept {
        return wui_tk_host_sdl3_create_vk_surface(window, vk_instance, vk_alloc, out_vk_surface);
    }

private:
    wui_tk_host_sdl3_state m_state{};
};

/* Stateful C++20 wrapper around wui_tk_resize_pacer. */
class ResizePacer {
public:
    ResizePacer() noexcept = default;

    [[nodiscard]] static bool timing_is_fresh(wui_tk_resize_timing timing, uint64_t now_ns) noexcept {
        return wui_tk_resize_timing_is_fresh(timing, now_ns);
    }

    [[nodiscard]] bool has_budget(uint64_t period_ns) const noexcept {
        return wui_tk_resize_pacer_has_budget(&m_pacer, period_ns);
    }

    [[nodiscard]] bool can_schedule() const noexcept {
        return wui_tk_resize_pacer_can_schedule(&m_pacer);
    }

    void update(
        uint64_t now_ns,
        wui_tk_resize_timing timing,
        bool interactive,
        bool size_pending) noexcept {
        wui_tk_resize_pacer_update(&m_pacer, now_ns, timing, interactive, size_pending);
    }

    [[nodiscard]] int32_t wait_ms(uint64_t now_ns) const noexcept {
        return wui_tk_resize_pacer_wait_ms(&m_pacer, now_ns);
    }

    bool begin_frame(uint64_t now_ns, uint64_t *out_target_ns = nullptr) noexcept {
        return wui_tk_resize_pacer_begin_frame(&m_pacer, now_ns, out_target_ns);
    }

    void record_cost(uint64_t elapsed_ns) noexcept {
        wui_tk_resize_pacer_record_cost(&m_pacer, elapsed_ns);
    }

    void note_missed_refresh() noexcept { wui_tk_resize_pacer_note_missed_refresh(&m_pacer); }
    void reset() noexcept { wui_tk_resize_pacer_reset(&m_pacer); }

    [[nodiscard]] wui_tk_resize_pacer *raw() noexcept { return &m_pacer; }
    [[nodiscard]] const wui_tk_resize_pacer *raw() const noexcept { return &m_pacer; }

private:
    wui_tk_resize_pacer m_pacer{};
};

/* Move-only RAII wrapper around wui_tk_wayland_resize. */
class WaylandResize {
public:
    WaylandResize() noexcept = default;
    WaylandResize(struct SDL_Window *window, bool mailbox) noexcept {
        (void)init(window, mailbox);
    }
    ~WaylandResize() noexcept { wui_tk_wayland_resize_destroy(&m_wr); }

    WaylandResize(const WaylandResize &) = delete;
    WaylandResize &operator=(const WaylandResize &) = delete;

    WaylandResize(WaylandResize &&other) noexcept
        : m_wr(std::exchange(other.m_wr, wui_tk_wayland_resize{})) {}

    WaylandResize &operator=(WaylandResize &&other) noexcept {
        if (this != &other) {
            wui_tk_wayland_resize_destroy(&m_wr);
            m_wr = std::exchange(other.m_wr, wui_tk_wayland_resize{});
        }
        return *this;
    }

    [[nodiscard]] wui_tk_status init(struct SDL_Window *window, bool mailbox) noexcept {
        return wui_tk_wayland_resize_init(&m_wr, window, mailbox);
    }

    void destroy() noexcept { wui_tk_wayland_resize_destroy(&m_wr); }
    [[nodiscard]] bool is_active() const noexcept { return wui_tk_wayland_resize_is_active(&m_wr); }
    [[nodiscard]] int32_t wait_ms() const noexcept { return wui_tk_wayland_resize_wait_ms(&m_wr); }
    int32_t update(bool size_pending) noexcept { return wui_tk_wayland_resize_update(&m_wr, size_pending); }
    void invalidate_timing() noexcept { wui_tk_wayland_resize_invalidate_timing(&m_wr); }
    const char *begin_frame(bool size_pending) noexcept {
        return wui_tk_wayland_resize_begin_frame(&m_wr, size_pending);
    }
    void end_frame(uint64_t elapsed_ns) noexcept { wui_tk_wayland_resize_end_frame(&m_wr, elapsed_ns); }

private:
    wui_tk_wayland_resize m_wr{};
};

} /* namespace wui_tk */

#endif /* WUI_TK_CXX_SDL3_HPP */
