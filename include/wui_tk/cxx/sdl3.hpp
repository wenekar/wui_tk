/* Header-only C++20 ergonomics for wui_tk SDL3 windowing, chrome, menus, dialogs, and resize pacing. */

#ifndef WUI_TK_CXX_SDL3_HPP
#define WUI_TK_CXX_SDL3_HPP

#include "wui_tk/cxx/render.hpp"
#include "wui_tk/cxx/ui.hpp"
#include "wui_tk/dialog.h"
#include "wui_tk/host_sdl3.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

    bool push_event(const union SDL_Event *event) noexcept {
        return wui_tk_host_sdl3_push_event(&m_state, event);
    }

    bool process_event(const union SDL_Event *event) noexcept {
        return wui_tk_host_sdl3_process_event(&m_state, event);
    }

    void begin_frame(
        struct SDL_Window *window,
        uint32_t now_ms,
        wui_tk_imm_input &out_input) noexcept {
        wui_tk_host_sdl3_begin_frame(&m_state, window, now_ms, &out_input);
    }

    void end_frame() noexcept { wui_tk_host_sdl3_end_frame(&m_state); }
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

    static void update_display_scale(
        struct SDL_Window *window,
        ImmContext *optional_imm,
        wui_tk_vec2f *out_logical_size = nullptr,
        float *out_dpr = nullptr) noexcept {
        wui_tk_host_sdl3_update_display_scale(
            window, optional_imm ? optional_imm->raw() : nullptr, out_logical_size, out_dpr);
    }

    [[nodiscard]] static std::string clipboard_text() {
        Arena scratch;
        const wui_tk_str s = wui_tk_host_sdl3_get_clipboard_text(scratch.raw());
        return (s.data && s.len > 0) ? std::string(s.data, s.len) : std::string{};
    }

    static void set_clipboard_text(std::string_view utf8) noexcept {
        wui_tk_host_sdl3_set_clipboard_text(to_str(utf8));
    }

    [[nodiscard]] static wui_tk_imm_clipboard_hooks clipboard_hooks() noexcept {
        return wui_tk_host_sdl3_clipboard_hooks();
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

    /* AutoEdit-compatible PascalCase aliases. */
    [[nodiscard]] bool IsActive() const noexcept { return is_active(); }
    [[nodiscard]] int32_t WaitMs() const noexcept { return wait_ms(); }
    int32_t Update(bool size_pending) noexcept { return update(size_pending); }
    void InvalidateTiming() noexcept { invalidate_timing(); }
    const char *BeginFrame(bool size_pending) noexcept { return begin_frame(size_pending); }
    void EndFrame(uint64_t elapsed_ns) noexcept { end_frame(elapsed_ns); }

private:
    wui_tk_wayland_resize m_wr{};
};

/* Move-only RAII wrapper around wui_tk_window_chrome. */
class WindowChrome {
public:
    WindowChrome() noexcept = default;
    explicit WindowChrome(
        struct SDL_Window *window,
        bool custom_decorations,
        const wui_tk_window_decoration_layout *optional_layout = nullptr) noexcept {
        (void)init(window, custom_decorations, optional_layout);
    }
    WindowChrome(
        struct SDL_Window *window,
        bool custom_decorations,
        const wui_tk_window_decoration_layout &layout) noexcept {
        (void)init(window, custom_decorations, &layout);
    }
    ~WindowChrome() noexcept { wui_tk_window_chrome_destroy(&m_wc); }

    WindowChrome(const WindowChrome &) = delete;
    WindowChrome &operator=(const WindowChrome &) = delete;

    WindowChrome(WindowChrome &&other) noexcept
        : m_wc(std::exchange(other.m_wc, wui_tk_window_chrome{})) {}

    WindowChrome &operator=(WindowChrome &&other) noexcept {
        if (this != &other) {
            wui_tk_window_chrome_destroy(&m_wc);
            m_wc = std::exchange(other.m_wc, wui_tk_window_chrome{});
        }
        return *this;
    }

    [[nodiscard]] wui_tk_status init(
        struct SDL_Window *window,
        bool custom_decorations,
        const wui_tk_window_decoration_layout *optional_layout = nullptr) noexcept {
        return wui_tk_window_chrome_init(&m_wc, window, custom_decorations, optional_layout);
    }

    void destroy() noexcept { wui_tk_window_chrome_destroy(&m_wc); }
    [[nodiscard]] bool is_custom() const noexcept { return wui_tk_window_chrome_is_custom(&m_wc); }
    [[nodiscard]] wui_tk_window_decoration_layout layout() const noexcept {
        return wui_tk_window_chrome_layout(&m_wc);
    }
    [[nodiscard]] bool controls_on_left() const noexcept {
        return wui_tk_window_chrome_controls_on_left(&m_wc);
    }

    void begin_frame(float title_bar_height) noexcept {
        wui_tk_window_chrome_begin_frame(&m_wc, title_bar_height);
    }
    void add_interactive_item(const ImmContext &imm) noexcept {
        wui_tk_window_chrome_add_interactive_item(&m_wc, imm.raw());
    }
    void add_interactive_rect(wui_tk_vec2f min, wui_tk_vec2f max) noexcept {
        wui_tk_window_chrome_add_interactive_rect(&m_wc, min, max);
    }
    void end_frame(bool draggable, float ui_scale) noexcept {
        wui_tk_window_chrome_end_frame(&m_wc, draggable, ui_scale);
    }
    [[nodiscard]] wui_tk_window_hit_area hit_test(float x, float y) noexcept {
        return wui_tk_window_chrome_hit_test(&m_wc, x, y);
    }
    [[nodiscard]] float controls_width(float ui_scale) const noexcept {
        return wui_tk_window_chrome_controls_width(&m_wc, ui_scale);
    }
    bool draw_controls(
        ImmContext &imm,
        wui_tk_vec2f origin,
        float height,
        std::string_view minimize_tooltip = {},
        std::string_view maximize_tooltip = {},
        std::string_view restore_tooltip = {},
        std::string_view close_tooltip = {}) noexcept {
        return wui_tk_window_chrome_draw_controls(
            &m_wc, imm.raw(), origin, height, to_str(minimize_tooltip), to_str(maximize_tooltip),
            to_str(restore_tooltip), to_str(close_tooltip));
    }

    [[nodiscard]] bool is_maximized() const noexcept { return wui_tk_window_chrome_is_maximized(&m_wc); }
    void toggle_maximized() noexcept { wui_tk_window_chrome_toggle_maximized(&m_wc); }
    [[nodiscard]] bool is_fullscreen() const noexcept { return wui_tk_window_chrome_is_fullscreen(&m_wc); }
    void toggle_fullscreen() noexcept { wui_tk_window_chrome_toggle_fullscreen(&m_wc); }
    [[nodiscard]] bool has_pending_tooltip(double now_seconds) const noexcept {
        return wui_tk_window_chrome_has_pending_tooltip(&m_wc, now_seconds);
    }
    void process_event(const union SDL_Event *event) noexcept {
        wui_tk_window_chrome_process_event(&m_wc, event);
    }

    /* AutoEdit-compatible PascalCase aliases using active theme scale and current imm context. */
    [[nodiscard]] bool IsCustom() const noexcept { return is_custom(); }
    [[nodiscard]] wui_tk_window_decoration_layout GetDecorationLayout() const noexcept { return layout(); }
    [[nodiscard]] bool AreWindowControlsOnLeft() const noexcept { return controls_on_left(); }
    void BeginFrame(float title_bar_height) noexcept { begin_frame(title_bar_height); }
    void AddInteractiveItem() noexcept {
        wui_tk_window_chrome_add_interactive_item(&m_wc, wui_tk_imm_current());
    }
    void AddInteractiveRect(wui_tk_vec2f min, wui_tk_vec2f max) noexcept { add_interactive_rect(min, max); }
    void EndFrame(bool draggable) noexcept { end_frame(draggable, wui_tk_theme_scale()); }
    [[nodiscard]] float GetWindowControlsWidth() const noexcept {
        return controls_width(wui_tk_theme_scale());
    }
    bool DrawWindowControls(
        wui_tk_vec2f origin,
        float height,
        detail::StrArg minimize_tooltip = {},
        detail::StrArg maximize_tooltip = {},
        detail::StrArg restore_tooltip = {},
        detail::StrArg close_tooltip = {}) noexcept {
        return wui_tk_window_chrome_draw_controls(
            &m_wc, wui_tk_imm_current(), origin, height,
            minimize_tooltip.c_str(), maximize_tooltip.c_str(),
            restore_tooltip.c_str(), close_tooltip.c_str());
    }
    [[nodiscard]] bool IsMaximized() const noexcept { return is_maximized(); }
    void ToggleMaximized() noexcept { toggle_maximized(); }
    [[nodiscard]] bool IsFullscreen() const noexcept { return is_fullscreen(); }
    void ToggleFullscreen() noexcept { toggle_fullscreen(); }
    [[nodiscard]] bool HasPendingTooltip(double now_seconds) const noexcept {
        return has_pending_tooltip(now_seconds);
    }
    void ProcessEvent(const union SDL_Event &event) noexcept { process_event(&event); }
    [[nodiscard]] wui_tk_window_hit_area HitTest(float x, float y) noexcept { return hit_test(x, y); }

private:
    wui_tk_window_chrome m_wc{};
};

/* Move-only RAII wrapper around wui_tk_menu_popup with lambda support and leak-free closure storage. */
class MenuPopup {
private:
    struct ActionSlot {
        std::function<void()> fn;
    };

    struct ActionBag {
        std::vector<std::unique_ptr<ActionSlot>> slots;
    };

    struct SubmenuState {
        std::shared_ptr<ActionBag> bag;
        const std::function<void(MenuPopup &)> *build = nullptr;
    };

    MenuPopup(
        wui_tk_menu_popup *borrowed,
        wui_tk_imm_ctx *bound_imm,
        std::shared_ptr<ActionBag> bag) noexcept
        : m_borrow_ptr(borrowed),
          m_bound_imm(bound_imm),
          m_borrowed(true),
          m_bag(std::move(bag)) {}

public:
    MenuPopup() noexcept = default;
    explicit MenuPopup(detail::StrArg id) noexcept { (void)init(id); }
    ~MenuPopup() noexcept {
        if (!m_borrowed) {
            wui_tk_menu_popup_destroy(&m_menu);
        }
    }

    MenuPopup(const MenuPopup &) = delete;
    MenuPopup &operator=(const MenuPopup &) = delete;

    MenuPopup(MenuPopup &&other) noexcept
        : m_menu(std::exchange(other.m_menu, wui_tk_menu_popup{})),
          m_borrow_ptr(std::exchange(other.m_borrow_ptr, nullptr)),
          m_bound_imm(std::exchange(other.m_bound_imm, nullptr)),
          m_borrowed(std::exchange(other.m_borrowed, false)),
          m_bag(std::move(other.m_bag)) {}

    MenuPopup &operator=(MenuPopup &&other) noexcept {
        if (this != &other) {
            if (!m_borrowed) {
                wui_tk_menu_popup_destroy(&m_menu);
            }
            m_menu = std::exchange(other.m_menu, wui_tk_menu_popup{});
            m_borrow_ptr = std::exchange(other.m_borrow_ptr, nullptr);
            m_bound_imm = std::exchange(other.m_bound_imm, nullptr);
            m_borrowed = std::exchange(other.m_borrowed, false);
            m_bag = std::move(other.m_bag);
        }
        return *this;
    }

    [[nodiscard]] wui_tk_status init(detail::StrArg id) noexcept {
        if (m_borrowed) {
            m_borrow_ptr = nullptr;
            m_bound_imm = nullptr;
            m_borrowed = false;
        }
        m_bag.reset();
        return wui_tk_menu_popup_init(&m_menu, id.c_str());
    }

    bool begin_item() noexcept { return begin_item_raw(active_imm()); }
    bool begin_at(bool open) noexcept { return begin_at_raw(active_imm(), open); }
    bool begin_title(bool open) noexcept { return begin_title_raw(active_imm(), open); }

    bool begin_item(ImmContext &imm) noexcept { return begin_item_raw(imm.raw()); }
    bool begin_at(ImmContext &imm, bool open) noexcept { return begin_at_raw(imm.raw(), open); }
    bool begin_title(ImmContext &imm, bool open) noexcept { return begin_title_raw(imm.raw(), open); }
    [[nodiscard]] bool is_native() const noexcept { return wui_tk_menu_popup_is_native(raw()); }

    void item(
        ImmContext &imm,
        detail::StrArg label,
        wui_tk_menu_action_fn action,
        void *userdata = nullptr,
        detail::StrArg shortcut = {},
        bool checked = false,
        bool enabled = true,
        detail::StrArg tooltip = {}) noexcept {
        wui_tk_menu_popup_item(
            raw(), imm.raw(), label.c_str(), action, userdata, shortcut.c_str(),
            checked, enabled, tooltip.c_str());
    }

    void item(
        ImmContext &imm,
        detail::StrArg label,
        std::function<void()> action,
        detail::StrArg shortcut = {},
        bool checked = false,
        bool enabled = true,
        detail::StrArg tooltip = {}) {
        item_raw(imm.raw(), label, std::move(action), shortcut, checked, enabled, tooltip);
    }

    void item(
        detail::StrArg label,
        std::function<void()> action,
        detail::StrArg shortcut = {},
        bool checked = false,
        bool enabled = true,
        detail::StrArg tooltip = {}) {
        item_raw(active_imm(), label, std::move(action), shortcut, checked, enabled, tooltip);
    }

    void submenu(
        ImmContext &imm,
        detail::StrArg label,
        wui_tk_menu_submenu_fn build,
        void *userdata = nullptr,
        bool enabled = true) noexcept {
        wui_tk_menu_popup_submenu(raw(), imm.raw(), label.c_str(), build, userdata, enabled);
    }

    void submenu(
        ImmContext &imm,
        detail::StrArg label,
        const std::function<void(MenuPopup &)> &build,
        bool enabled = true) {
        submenu_raw(imm.raw(), label, build, enabled);
    }

    void submenu(
        detail::StrArg label,
        const std::function<void(MenuPopup &)> &build,
        bool enabled = true) {
        submenu_raw(active_imm(), label, build, enabled);
    }

    void separator() noexcept { wui_tk_menu_popup_separator(raw(), active_imm()); }
    void separator(ImmContext &imm) noexcept { wui_tk_menu_popup_separator(raw(), imm.raw()); }

    void label(detail::StrArg text) noexcept { wui_tk_menu_popup_label(raw(), active_imm(), text.c_str()); }
    void label(ImmContext &imm, detail::StrArg text) noexcept {
        wui_tk_menu_popup_label(raw(), imm.raw(), text.c_str());
    }

    void info(detail::StrArg text) noexcept { wui_tk_menu_popup_info(raw(), active_imm(), text.c_str()); }
    void info(ImmContext &imm, detail::StrArg text) noexcept {
        wui_tk_menu_popup_info(raw(), imm.raw(), text.c_str());
    }

    void end() noexcept { end_raw(active_imm()); }
    void end(ImmContext &imm) noexcept { end_raw(imm.raw()); }

    static void set_native_hooks(const wui_tk_host_sdl3_native_menu_hooks *hooks) noexcept {
        wui_tk_menu_set_native_hooks(hooks);
    }
    static void set_native_replay(bool replay) noexcept { wui_tk_menu_set_native_replay(replay); }
    static void set_style(wui_tk_menu_style style) noexcept { wui_tk_menu_set_style(style); }
    [[nodiscard]] static bool uses_native() noexcept { return wui_tk_menu_uses_native(); }

    /* AutoEdit-compatible PascalCase aliases forwarding directly to the snake_case API. */
    bool BeginItem() noexcept { return begin_item(); }
    bool BeginAt(bool open) noexcept { return begin_at(open); }
    bool BeginTitle(bool open) noexcept { return begin_title(open); }
    [[nodiscard]] bool IsNative() const noexcept { return is_native(); }
    void Item(
        detail::StrArg label_arg,
        std::function<void()> action,
        detail::StrArg shortcut = {},
        bool checked = false,
        bool enabled = true,
        detail::StrArg tooltip = {}) {
        item(label_arg, std::move(action), shortcut, checked, enabled, tooltip);
    }
    void Submenu(
        detail::StrArg label_arg,
        const std::function<void(MenuPopup &)> &build,
        bool enabled = true) {
        submenu(label_arg, build, enabled);
    }
    void Separator() noexcept { separator(); }
    void Label(detail::StrArg text) noexcept { label(text); }
    void Info(detail::StrArg text) noexcept { info(text); }
    void End() noexcept { end(); }

private:
    [[nodiscard]] wui_tk_menu_popup *raw() noexcept {
        return m_borrowed ? m_borrow_ptr : &m_menu;
    }
    [[nodiscard]] const wui_tk_menu_popup *raw() const noexcept {
        return m_borrowed ? m_borrow_ptr : &m_menu;
    }
    [[nodiscard]] wui_tk_imm_ctx *active_imm() const noexcept {
        return m_bound_imm ? m_bound_imm : wui_tk_imm_current();
    }

    ActionBag &ensure_bag() {
        if (!m_bag) {
            m_bag = std::make_shared<ActionBag>();
        }
        return *m_bag;
    }

    bool begin_item_raw(wui_tk_imm_ctx *imm) noexcept {
        if (!m_borrowed) {
            m_bag.reset();
        }
        return wui_tk_menu_popup_begin_item(raw(), imm);
    }

    bool begin_at_raw(wui_tk_imm_ctx *imm, bool open) noexcept {
        if (!m_borrowed) {
            m_bag.reset();
        }
        return wui_tk_menu_popup_begin_at(raw(), imm, open);
    }

    bool begin_title_raw(wui_tk_imm_ctx *imm, bool open) noexcept {
        if (!m_borrowed) {
            m_bag.reset();
        }
        return wui_tk_menu_popup_begin_title(raw(), imm, open);
    }

    void item_raw(
        wui_tk_imm_ctx *imm,
        detail::StrArg label_arg,
        std::function<void()> action,
        detail::StrArg shortcut,
        bool checked,
        bool enabled,
        detail::StrArg tooltip) {
        if (!action) {
            wui_tk_menu_popup_item(
                raw(), imm, label_arg.c_str(), nullptr, nullptr, shortcut.c_str(),
                checked, enabled, tooltip.c_str());
            return;
        }
        ActionBag &bag = ensure_bag();
        auto slot = std::make_unique<ActionSlot>();
        slot->fn = std::move(action);
        ActionSlot *slot_ptr = slot.get();
        bag.slots.push_back(std::move(slot));
        wui_tk_menu_popup_item(
            raw(), imm, label_arg.c_str(), &MenuPopup::invoke_slot_cb, slot_ptr,
            shortcut.c_str(), checked, enabled, tooltip.c_str());
    }

    void submenu_raw(
        wui_tk_imm_ctx *imm,
        detail::StrArg label_arg,
        const std::function<void(MenuPopup &)> &build,
        bool enabled) {
        if (!build) {
            return;
        }
        ensure_bag();
        SubmenuState st{ m_bag, &build };
        wui_tk_menu_popup_submenu(
            raw(), imm, label_arg.c_str(), &MenuPopup::submenu_cb, &st, enabled);
    }

    void end_raw(wui_tk_imm_ctx *imm) noexcept {
        wui_tk_menu_popup_end(raw(), imm);
        if (!m_borrowed && imm && m_bag && !m_bag->slots.empty()) {
            auto *held = new std::shared_ptr<ActionBag>(std::move(m_bag));
            wui_tk_imm_defer_action(imm, &MenuPopup::release_bag_cb, held);
        }
    }

    static void invoke_slot_cb(void *userdata) {
        auto *slot = static_cast<ActionSlot *>(userdata);
        if (slot && slot->fn) {
            slot->fn();
        }
    }

    static void release_bag_cb(void *userdata) {
        auto *held = static_cast<std::shared_ptr<ActionBag> *>(userdata);
        delete held;
    }

    static void submenu_cb(wui_tk_menu_popup *c_menu, wui_tk_imm_ctx *imm, void *userdata) {
        auto *st = static_cast<SubmenuState *>(userdata);
        if (!st || !st->build || !*st->build) {
            return;
        }
        MenuPopup sub(c_menu, imm, st->bag);
        (*st->build)(sub);
    }

    wui_tk_menu_popup m_menu{};
    wui_tk_menu_popup *m_borrow_ptr = nullptr;
    wui_tk_imm_ctx *m_bound_imm = nullptr;
    bool m_borrowed = false;
    std::shared_ptr<ActionBag> m_bag;
};

namespace dialog {

[[nodiscard]] inline wui_tk_dialog_options options_default() noexcept {
    return wui_tk_dialog_options_default();
}

inline void open(std::string_view id) noexcept { wui_tk_dialog_open(to_str(id)); }

inline bool begin(
    ImmContext &caller_ctx,
    std::string_view id,
    std::string_view title,
    const wui_tk_dialog_options *options = nullptr,
    bool *out_open = nullptr) noexcept {
    return wui_tk_dialog_begin(caller_ctx.raw(), to_str(id), to_str(title), options, out_open);
}

inline void end(ImmContext &caller_ctx) noexcept { wui_tk_dialog_end(caller_ctx.raw()); }
inline void close() noexcept { wui_tk_dialog_close(); }
[[nodiscard]] inline bool is_open(std::string_view id) noexcept { return wui_tk_dialog_is_open(to_str(id)); }
[[nodiscard]] inline bool is_any_open() noexcept { return wui_tk_dialog_is_any_open(); }

inline bool enable_windows(
    struct SDL_Window *main_window,
    uint64_t renderer_window_flags,
    const wui_tk_dialog_window_hooks *hooks = nullptr) noexcept {
    return wui_tk_dialog_enable_windows(main_window, renderer_window_flags, hooks);
}

inline void disable_windows() noexcept { wui_tk_dialog_disable_windows(); }
[[nodiscard]] inline bool windows_enabled() noexcept { return wui_tk_dialog_windows_enabled(); }
[[nodiscard]] inline bool window_failed() noexcept { return wui_tk_dialog_window_failed(); }
inline void shutdown() noexcept { wui_tk_dialog_shutdown(); }

inline void begin_windows_frame(
    float dt_seconds,
    uint32_t now_ms,
    wui_tk_motion_preset motion_preset,
    const wui_tk_palette &palette,
    const wui_tk_metrics &metrics,
    wui_tk_font_system *fonts) noexcept {
    wui_tk_dialog_begin_windows_frame(dt_seconds, now_ms, motion_preset, &palette, &metrics, fonts);
}

[[nodiscard]] inline std::span<const wui_tk_dialog_scene_view> end_windows_frame() noexcept {
    const wui_tk_dialog_scene_view *views = nullptr;
    size_t count = 0;
    wui_tk_dialog_end_windows_frame(&views, &count);
    return (views && count > 0) ? std::span<const wui_tk_dialog_scene_view>{ views, count }
                                : std::span<const wui_tk_dialog_scene_view>{};
}

inline bool filter_event(const union SDL_Event *event) noexcept {
    return wui_tk_dialog_filter_event(event);
}

[[nodiscard]] inline wui_tk_ui_viewport_info input_viewport(
    struct SDL_Window *main_window,
    const ImmContext *fallback_ctx = nullptr) noexcept {
    return wui_tk_dialog_input_viewport(main_window, fallback_ctx ? fallback_ctx->raw() : nullptr);
}

[[nodiscard]] inline wui_tk_imm_ctx *active_context() noexcept {
    return wui_tk_dialog_active_context();
}

[[nodiscard]] inline struct SDL_Window *parent_window(struct SDL_Window *window) noexcept {
    return wui_tk_dialog_parent_window(window);
}

} /* namespace dialog */

/* RAII guard invoking wui_tk_dialog_begin / wui_tk_dialog_end automatically when begun. */
class DialogScope {
public:
    DialogScope(
        ImmContext &caller_ctx,
        std::string_view id,
        std::string_view title,
        const wui_tk_dialog_options *options = nullptr,
        bool *out_open = nullptr) noexcept
        : m_ctx(&caller_ctx),
          m_active(wui_tk_dialog_begin(caller_ctx.raw(), to_str(id), to_str(title), options, out_open)) {}

    ~DialogScope() noexcept {
        if (m_active && m_ctx) {
            wui_tk_dialog_end(m_ctx->raw());
        }
    }

    DialogScope(const DialogScope &) = delete;
    DialogScope &operator=(const DialogScope &) = delete;

    [[nodiscard]] explicit operator bool() const noexcept { return m_active; }

private:
    ImmContext *m_ctx = nullptr;
    bool m_active = false;
};

} /* namespace wui_tk */

#endif /* WUI_TK_CXX_SDL3_HPP */
