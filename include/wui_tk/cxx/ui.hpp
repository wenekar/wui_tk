/* Header-only C++20 ergonomics for wui_tk UI, CSS, look manager, audits, and InputScript. */

#ifndef WUI_TK_CXX_UI_HPP
#define WUI_TK_CXX_UI_HPP

#include "wui_tk/audit.h"
#include "wui_tk/chrome.h"
#include "wui_tk/css.h"
#include "wui_tk/cxx/scene.hpp"
#include "wui_tk/look.h"
#include "wui_tk/script.h"
#include "wui_tk/ui.h"
#include "wui_tk/view.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace wui_tk {

namespace detail {

/* Nullable string argument accepting const char*, nullptr, string_view, or std::string safely. */
struct StrArg {
    std::string_view sv{};

    constexpr StrArg() noexcept = default;
    constexpr StrArg(std::nullptr_t) noexcept {}
    constexpr StrArg(std::string_view s) noexcept : sv(s) {}
    StrArg(const char *s) noexcept : sv(s ? std::string_view(s) : std::string_view{}) {}
    StrArg(const std::string &s) noexcept : sv(s) {}

    [[nodiscard]] constexpr wui_tk_str c_str() const noexcept {
        return wui_tk_str{ sv.empty() ? nullptr : sv.data(), sv.size() };
    }
};

} /* namespace detail */

/* Distributes delta remaining_space across 1D flex items matching layout water-filling rules. */
inline float flex_distribute_space(
    std::span<wui_tk_flex_item> items,
    float remaining_space,
    std::span<size_t> scratch_indices = {}) noexcept {
    size_t *scratch = (scratch_indices.size() >= items.size() && !items.empty())
        ? scratch_indices.data()
        : nullptr;
    return wui_tk_flex_distribute_space(items.data(), items.size(), remaining_space, scratch);
}

/* RAII adapter binding a std::string to wui_tk_imm_text_buf with automatic trim on scope exit. */
class ScopedTextBuf {
public:
    explicit ScopedTextBuf(std::string &text) : m_target(&text) {
        const size_t orig_len = text.size();
        const size_t min_cap = std::max<size_t>(orig_len + 1u, 64u);
        if (text.size() < min_cap) {
            text.resize(min_cap);
        }
        m_buf.data = text.data();
        m_buf.len = orig_len;
        m_buf.cap = text.size();
        m_buf.grow_userdata = &text;
        m_buf.grow = &ScopedTextBuf::grow_cb;
    }

    ~ScopedTextBuf() noexcept {
        if (m_target) {
            m_target->resize(m_buf.len);
        }
    }

    ScopedTextBuf(const ScopedTextBuf &) = delete;
    ScopedTextBuf &operator=(const ScopedTextBuf &) = delete;
    ScopedTextBuf(ScopedTextBuf &&) = delete;
    ScopedTextBuf &operator=(ScopedTextBuf &&) = delete;

    [[nodiscard]] wui_tk_imm_text_buf *raw() noexcept { return &m_buf; }
    [[nodiscard]] operator wui_tk_imm_text_buf *() noexcept { return &m_buf; }
    [[nodiscard]] std::string_view view() const noexcept {
        return (m_buf.data && m_buf.len > 0)
            ? std::string_view{ m_buf.data, m_buf.len }
            : std::string_view{};
    }

private:
    static bool grow_cb(void *userdata, char **io_data, size_t *io_cap, size_t needed) {
        auto *str = static_cast<std::string *>(userdata);
        if (!str) {
            return false;
        }
        str->resize(needed);
        *io_data = str->data();
        *io_cap = str->size();
        return true;
    }

    std::string *m_target = nullptr;
    wui_tk_imm_text_buf m_buf{};
};

/* Move-only RAII wrapper around wui_tk_css_sheet. */
class CssSheet {
public:
    CssSheet() noexcept = default;
    ~CssSheet() noexcept { wui_tk_css_sheet_destroy(&m_sheet); }

    CssSheet(const CssSheet &) = delete;
    CssSheet &operator=(const CssSheet &) = delete;

    CssSheet(CssSheet &&other) noexcept : m_sheet(std::exchange(other.m_sheet, wui_tk_css_sheet{})) {}

    CssSheet &operator=(CssSheet &&other) noexcept {
        if (this != &other) {
            wui_tk_css_sheet_destroy(&m_sheet);
            m_sheet = std::exchange(other.m_sheet, wui_tk_css_sheet{});
        }
        return *this;
    }

    void clear() noexcept { wui_tk_css_sheet_clear(&m_sheet); }

    [[nodiscard]] wui_tk_status parse(
        std::string_view css_text,
        wui_tk_css_diagnostic_fn report = nullptr,
        void *userdata = nullptr) noexcept {
        if (report) {
            return wui_tk_css_parse_with_diagnostics(&m_sheet, to_str(css_text), report, userdata);
        }
        return wui_tk_css_parse(&m_sheet, to_str(css_text));
    }

    [[nodiscard]] wui_tk_status parse_deferred(
        std::string_view css_text,
        wui_tk_css_diagnostic_fn report = nullptr,
        void *userdata = nullptr) noexcept {
        return wui_tk_css_parse_deferred(&m_sheet, to_str(css_text), report, userdata);
    }

    [[nodiscard]] wui_tk_status append(const CssSheet &src) noexcept {
        return wui_tk_css_sheet_append(&m_sheet, &src.m_sheet);
    }

    [[nodiscard]] wui_tk_status from_palette(
        const wui_tk_palette *palette = nullptr,
        const wui_tk_metrics *metrics = nullptr) noexcept {
        return wui_tk_css_from_palette(&m_sheet, palette, metrics);
    }

    [[nodiscard]] wui_tk_css_style resolve(
        std::string_view class_name,
        std::string_view id_name = {},
        std::string_view tag_name = {},
        uint32_t pseudo_flags = 0u) const noexcept {
        wui_tk_css_style out{};
        wui_tk_css_style_resolve(
            &m_sheet, to_str(class_name), to_str(id_name), to_str(tag_name), pseudo_flags, &out);
        return out;
    }

    [[nodiscard]] wui_tk_css_style resolve_node(
        const wui_tk_css_element &element,
        uint32_t pseudo_flags = 0u,
        std::span<const wui_tk_css_element> ancestors = {}) const noexcept {
        wui_tk_css_style out{};
        wui_tk_css_style_resolve_node(
            &m_sheet, &element, pseudo_flags, ancestors.data(), ancestors.size(), &out);
        return out;
    }

    [[nodiscard]] wui_tk_css_sheet *raw() noexcept { return &m_sheet; }
    [[nodiscard]] const wui_tk_css_sheet *raw() const noexcept { return &m_sheet; }

private:
    wui_tk_css_sheet m_sheet{};
};

/* Move-only RAII wrapper around wui_tk_look. */
class Look {
public:
    Look() noexcept = default;
    ~Look() noexcept { wui_tk_look_destroy(&m_look); }

    Look(const Look &) = delete;
    Look &operator=(const Look &) = delete;

    Look(Look &&other) noexcept : m_look(std::exchange(other.m_look, wui_tk_look{})) {}

    Look &operator=(Look &&other) noexcept {
        if (this != &other) {
            wui_tk_look_destroy(&m_look);
            m_look = std::exchange(other.m_look, wui_tk_look{});
        }
        return *this;
    }

    [[nodiscard]] wui_tk_status init(
        wui_tk_theme_preset initial_preset = WUI_TK_THEME_DARK,
        const wui_tk_metrics *metrics = nullptr) noexcept {
        return wui_tk_look_init(&m_look, initial_preset, metrics);
    }

    void destroy() noexcept { wui_tk_look_destroy(&m_look); }

    void set_listener(wui_tk_look_changed_fn changed, void *userdata = nullptr) noexcept {
        wui_tk_look_set_listener(&m_look, changed, userdata);
    }

    [[nodiscard]] wui_tk_status register_theme(
        std::string_view name,
        std::string_view label,
        wui_tk_theme_polarity polarity,
        const wui_tk_palette &palette,
        std::string_view css_overlay = {}) noexcept {
        return wui_tk_look_register_theme(
            &m_look, to_str(name), to_str(label), polarity, &palette, to_str(css_overlay));
    }

    [[nodiscard]] wui_tk_status set_metrics(const wui_tk_metrics &metrics) noexcept {
        return wui_tk_look_set_metrics(&m_look, &metrics);
    }

    [[nodiscard]] size_t theme_count() const noexcept { return wui_tk_look_theme_count(&m_look); }

    bool theme_at(size_t index, wui_tk_look_theme &out_theme) const noexcept {
        return wui_tk_look_theme_at(&m_look, index, &out_theme);
    }

    bool preview(size_t index) noexcept { return wui_tk_look_preview(&m_look, index); }
    [[nodiscard]] int32_t previewed() const noexcept { return wui_tk_look_previewed(&m_look); }
    void commit() noexcept { wui_tk_look_commit(&m_look); }
    void cancel() noexcept { wui_tk_look_cancel(&m_look); }

    [[nodiscard]] wui_tk_status apply_name(std::string_view name) noexcept {
        return wui_tk_look_apply_name(&m_look, to_str(name));
    }

    [[nodiscard]] wui_tk_status apply_preset(wui_tk_theme_preset preset) noexcept {
        return wui_tk_look_apply_preset(&m_look, preset);
    }

    [[nodiscard]] wui_tk_status apply_custom(
        const wui_tk_palette &palette,
        std::string_view css_overlay = {}) noexcept {
        return wui_tk_look_apply_custom(&m_look, &palette, to_str(css_overlay));
    }

    [[nodiscard]] const wui_tk_css_sheet *sheet() const noexcept { return wui_tk_look_sheet(&m_look); }
    [[nodiscard]] const wui_tk_palette *palette() const noexcept { return wui_tk_look_palette(&m_look); }
    [[nodiscard]] uint64_t epoch() const noexcept { return wui_tk_look_epoch(&m_look); }
    [[nodiscard]] std::string_view committed_name() const noexcept {
        return to_sv(wui_tk_look_committed_name(&m_look));
    }

    [[nodiscard]] wui_tk_look *raw() noexcept { return &m_look; }
    [[nodiscard]] const wui_tk_look *raw() const noexcept { return &m_look; }

private:
    wui_tk_look m_look{};
};

/* Move-only RAII wrapper around retained wui_tk_view. */
class View {
public:
    View() noexcept = default;
    explicit View(struct wui_tk_view *handle) noexcept : m_view(handle) {}
    ~View() noexcept { wui_tk_view_destroy(m_view); }

    View(const View &) = delete;
    View &operator=(const View &) = delete;

    View(View &&other) noexcept : m_view(std::exchange(other.m_view, nullptr)) {}

    View &operator=(View &&other) noexcept {
        if (this != &other) {
            wui_tk_view_destroy(m_view);
            m_view = std::exchange(other.m_view, nullptr);
        }
        return *this;
    }

    [[nodiscard]] static View mount(
        const wui_tk_node_desc &root_desc,
        wui_tk_view_diagnostic *out_diag = nullptr) noexcept {
        return View{ wui_tk_view_mount(&root_desc, out_diag) };
    }

    bool update(const wui_tk_node_desc &root_desc, wui_tk_view_diagnostic *out_diag = nullptr) noexcept {
        return wui_tk_view_update(m_view, &root_desc, out_diag);
    }

    [[nodiscard]] struct wui_tk_widget *root() const noexcept { return wui_tk_view_root(m_view); }

    [[nodiscard]] struct wui_tk_widget *find_key(std::string_view key) const noexcept {
        return wui_tk_view_find_key(m_view, to_str(key));
    }

    [[nodiscard]] explicit operator bool() const noexcept { return m_view != nullptr; }
    [[nodiscard]] struct wui_tk_view *raw() const noexcept { return m_view; }

private:
    struct wui_tk_view *m_view = nullptr;
};

/* Move-only RAII wrapper around retained wui_tk_surface. */
class Surface {
public:
    Surface() noexcept = default;
    explicit Surface(const wui_tk_surface_host *host) noexcept
        : m_surface(wui_tk_surface_create(host)) {}
    ~Surface() noexcept { wui_tk_surface_destroy(m_surface); }

    Surface(const Surface &) = delete;
    Surface &operator=(const Surface &) = delete;

    Surface(Surface &&other) noexcept : m_surface(std::exchange(other.m_surface, nullptr)) {}

    Surface &operator=(Surface &&other) noexcept {
        if (this != &other) {
            wui_tk_surface_destroy(m_surface);
            m_surface = std::exchange(other.m_surface, nullptr);
        }
        return *this;
    }

    bool set_root(struct wui_tk_widget *root) noexcept { return wui_tk_surface_set_root(m_surface, root); }
    bool set_root(const View &view) noexcept { return wui_tk_surface_set_root(m_surface, view.root()); }
    [[nodiscard]] struct wui_tk_widget *root() const noexcept { return wui_tk_surface_root(m_surface); }

    void set_sheet(const wui_tk_css_sheet *sheet) noexcept { wui_tk_surface_set_sheet(m_surface, sheet); }
    void set_overlay_sheet(const wui_tk_css_sheet *sheet) noexcept {
        wui_tk_surface_set_overlay_sheet(m_surface, sheet);
    }
    void set_theme(
        const wui_tk_palette *palette,
        const wui_tk_metrics *metrics,
        wui_tk_font_system *fonts) noexcept {
        wui_tk_surface_set_theme(m_surface, palette, metrics, fonts);
    }
    void set_scale(wui_tk_css_scale_ctx scale) noexcept { wui_tk_surface_set_scale(m_surface, scale); }
    void resize(wui_tk_vec2i viewport) noexcept { wui_tk_surface_resize(m_surface, viewport); }
    [[nodiscard]] wui_tk_vec2i viewport() const noexcept { return wui_tk_surface_viewport(m_surface); }
    bool dispatch(const wui_tk_ui_event &event) noexcept { return wui_tk_surface_dispatch(m_surface, &event); }
    bool tick(uint64_t now_ms) noexcept { return wui_tk_surface_tick(m_surface, now_ms); }
    void prepare() noexcept { wui_tk_surface_prepare(m_surface); }
    [[nodiscard]] wui_tk_status build_scene(wui_tk_scene *scene) noexcept {
        return wui_tk_surface_build_scene(m_surface, scene);
    }
    [[nodiscard]] wui_tk_cursor cursor() const noexcept { return wui_tk_surface_cursor(m_surface); }
    [[nodiscard]] struct wui_tk_widget *focused() const noexcept { return wui_tk_surface_focused(m_surface); }
    void focus(struct wui_tk_widget *widget) noexcept { wui_tk_surface_focus(m_surface, widget); }
    [[nodiscard]] struct wui_tk_widget *hit_test(wui_tk_vec2i pos) const noexcept {
        return wui_tk_surface_hit_test(m_surface, pos);
    }

    [[nodiscard]] explicit operator bool() const noexcept { return m_surface != nullptr; }
    [[nodiscard]] struct wui_tk_surface *raw() const noexcept { return m_surface; }

private:
    struct wui_tk_surface *m_surface = nullptr;
};

/* Non-owning or owning ergonomic C++20 facade around wui_tk_imm_ctx. */
class ImmContext {
public:
    ImmContext() noexcept = default;
    ~ImmContext() noexcept { wui_tk_imm_destroy(&m_ctx); }

    ImmContext(const ImmContext &) = delete;
    ImmContext &operator=(const ImmContext &) = delete;

    ImmContext(ImmContext &&other) noexcept : m_ctx(std::exchange(other.m_ctx, wui_tk_imm_ctx{})) {}

    ImmContext &operator=(ImmContext &&other) noexcept {
        if (this != &other) {
            wui_tk_imm_destroy(&m_ctx);
            m_ctx = std::exchange(other.m_ctx, wui_tk_imm_ctx{});
        }
        return *this;
    }

    [[nodiscard]] wui_tk_status init(
        const wui_tk_palette *palette = nullptr,
        const wui_tk_metrics *metrics = nullptr,
        wui_tk_font_system *fonts = nullptr) noexcept {
        return wui_tk_imm_init(&m_ctx, palette, metrics, fonts);
    }

    void destroy() noexcept { wui_tk_imm_destroy(&m_ctx); }

    void set_palette(const wui_tk_palette &palette) noexcept { wui_tk_imm_set_palette(&m_ctx, &palette); }
    [[nodiscard]] wui_tk_palette palette() const noexcept { return wui_tk_imm_palette(&m_ctx); }
    void set_metrics(const wui_tk_metrics &metrics) noexcept { wui_tk_imm_set_metrics(&m_ctx, &metrics); }
    [[nodiscard]] wui_tk_metrics metrics() const noexcept { return wui_tk_imm_metrics(&m_ctx); }
    void set_fonts(wui_tk_font_system *fonts) noexcept { wui_tk_imm_set_fonts(&m_ctx, fonts); }
    [[nodiscard]] wui_tk_font_system *fonts() const noexcept { return wui_tk_imm_fonts(&m_ctx); }
    void set_clipboard(const wui_tk_imm_clipboard_hooks &hooks) noexcept {
        wui_tk_imm_set_clipboard(&m_ctx, &hooks);
    }

    void set_viewport_id(uint32_t viewport_id) noexcept { wui_tk_imm_set_viewport_id(&m_ctx, viewport_id); }
    void set_display_size(wui_tk_vec2f logical_size, float dpr) noexcept {
        wui_tk_imm_set_display_size(&m_ctx, logical_size, dpr);
    }
    [[nodiscard]] wui_tk_vec2f display_size() const noexcept { return wui_tk_imm_display_size(&m_ctx); }
    [[nodiscard]] float device_pixel_ratio() const noexcept { return wui_tk_imm_device_pixel_ratio(&m_ctx); }

    void set_motion_preset(wui_tk_motion_preset preset) noexcept {
        wui_tk_imm_set_motion_preset(&m_ctx, preset);
    }
    [[nodiscard]] wui_tk_motion_preset motion_preset() const noexcept {
        return wui_tk_imm_motion_preset(&m_ctx);
    }
    void set_script_force_motion_off(bool force_off) noexcept {
        wui_tk_imm_set_script_force_motion_off(&m_ctx, force_off);
    }

    [[nodiscard]] wui_tk_status begin_frame(
        wui_tk_scene *scene,
        wui_tk_rect2f viewport,
        const wui_tk_imm_input *input = nullptr) noexcept {
        return wui_tk_imm_begin_frame(&m_ctx, scene, viewport, input);
    }

    [[nodiscard]] wui_tk_status begin_frame(
        Scene &scene,
        wui_tk_rect2f viewport,
        const wui_tk_imm_input *input = nullptr) noexcept {
        return wui_tk_imm_begin_frame(&m_ctx, scene.raw(), viewport, input);
    }

    [[nodiscard]] wui_tk_status end_frame() noexcept { return wui_tk_imm_end_frame(&m_ctx); }

    [[nodiscard]] wui_tk_status begin_slice(wui_tk_slice *slice, wui_tk_rect2f bounds) noexcept {
        return wui_tk_imm_begin_slice(&m_ctx, slice, bounds);
    }

    wui_tk_slice *begin_named_slice(
        std::string_view name,
        wui_tk_rect2f bounds,
        bool force_rebuild = false) noexcept {
        return wui_tk_imm_begin_named_slice(&m_ctx, to_str(name), bounds, force_rebuild);
    }

    [[nodiscard]] wui_tk_status end_slice() noexcept { return wui_tk_imm_end_slice(&m_ctx); }
    [[nodiscard]] wui_tk_status commit_slice() noexcept { return wui_tk_imm_commit_slice(&m_ctx); }

    [[nodiscard]] const wui_tk_slice *find_slice(std::string_view name) const noexcept {
        return wui_tk_imm_find_slice(&m_ctx, to_str(name));
    }

    [[nodiscard]] std::span<const wui_tk_slice *const> ordered_slices() const noexcept {
        size_t count = 0;
        const wui_tk_slice *const *ptr = wui_tk_imm_ordered_slices(&m_ctx, &count);
        return (ptr && count > 0) ? std::span<const wui_tk_slice *const>{ ptr, count }
                                  : std::span<const wui_tk_slice *const>{};
    }

    bool begin_child(
        std::string_view id,
        wui_tk_vec2f size = { 0.0f, 0.0f },
        bool padded = false,
        bool scrollable = true) noexcept {
        return wui_tk_imm_begin_child(&m_ctx, to_str(id), size, padded, scrollable);
    }
    void end_child() noexcept { wui_tk_imm_end_child(&m_ctx); }

    uint32_t upload_waveform_peaks(
        const void *cache_key,
        std::span<const float> normalized_samples) noexcept {
        return wui_tk_imm_upload_waveform_peaks(
            &m_ctx, cache_key, normalized_samples.data(), normalized_samples.size());
    }

    void begin_drag_drop_payload(
        std::string_view type,
        const void *data,
        size_t bytes,
        std::string_view preview_label = {},
        wui_tk_id source_id = 0u) noexcept {
        wui_tk_imm_begin_drag_drop_payload(
            &m_ctx, to_str(type), data, bytes, to_str(preview_label), source_id);
    }

    [[nodiscard]] const wui_tk_drag_drop_payload *get_drag_drop_payload() const noexcept {
        return wui_tk_imm_get_drag_drop_payload(&m_ctx);
    }

    [[nodiscard]] const wui_tk_drag_drop_payload *accept_drag_drop_payload(
        std::string_view type) noexcept {
        return wui_tk_imm_accept_drag_drop_payload(&m_ctx, to_str(type));
    }

    void open_popup(
        std::string_view id,
        wui_tk_vec2f anchor = { 0.0f, 0.0f },
        bool has_anchor = false) noexcept {
        wui_tk_imm_open_popup(&m_ctx, to_str(id), anchor, has_anchor);
    }

    bool begin_popup(std::string_view id, wui_tk_vec2f min_size = { 0.0f, 0.0f }) noexcept {
        return wui_tk_imm_begin_popup(&m_ctx, to_str(id), min_size);
    }
    void end_popup() noexcept { wui_tk_imm_end_popup(&m_ctx); }
    void close_current_popup() noexcept { wui_tk_imm_close_current_popup(&m_ctx); }
    void close_all_popups() noexcept { wui_tk_imm_close_all_popups(&m_ctx); }
    [[nodiscard]] bool is_popup_open(std::string_view id) const noexcept {
        return wui_tk_imm_is_popup_open(&m_ctx, to_str(id));
    }
    [[nodiscard]] int32_t popup_depth() const noexcept { return wui_tk_imm_popup_depth(&m_ctx); }

    void set_tooltip(std::string_view text) noexcept { wui_tk_imm_set_tooltip(&m_ctx, to_str(text)); }
    void item_tooltip(std::string_view text) noexcept { wui_tk_imm_item_tooltip(&m_ctx, to_str(text)); }
    void defer_action(wui_tk_imm_defer_fn fn, void *userdata = nullptr) noexcept {
        wui_tk_imm_defer_action(&m_ctx, fn, userdata);
    }
    [[nodiscard]] bool needs_animation_frame() const noexcept {
        return wui_tk_imm_needs_animation_frame(&m_ctx);
    }

    void same_line(float offset_x = 0.0f, float spacing = -1.0f) noexcept {
        wui_tk_imm_same_line(&m_ctx, offset_x, spacing);
    }
    void new_line() noexcept { wui_tk_imm_new_line(&m_ctx); }
    void dummy(wui_tk_vec2f size) noexcept { wui_tk_imm_dummy(&m_ctx, size); }
    void separator() noexcept { wui_tk_imm_separator(&m_ctx); }
    void indent(float width_px = 0.0f) noexcept { wui_tk_imm_indent(&m_ctx, width_px); }
    void unindent(float width_px = 0.0f) noexcept { wui_tk_imm_unindent(&m_ctx, width_px); }
    void begin_disabled(bool disabled = true) noexcept { wui_tk_imm_begin_disabled(&m_ctx, disabled); }
    void end_disabled() noexcept { wui_tk_imm_end_disabled(&m_ctx); }
    void push_id(std::string_view id) noexcept { wui_tk_imm_push_id(&m_ctx, to_str(id)); }
    void push_id(int64_t id) noexcept { wui_tk_imm_push_id_int(&m_ctx, id); }
    void pop_id() noexcept { wui_tk_imm_pop_id(&m_ctx); }
    void set_next_item_width(float width) noexcept { wui_tk_imm_set_next_item_width(&m_ctx, width); }

    bool button(std::string_view label, wui_tk_vec2f size = { 0.0f, 0.0f }) noexcept {
        return wui_tk_imm_button(&m_ctx, to_str(label), size);
    }
    bool primary_button(std::string_view label, wui_tk_vec2f size = { 0.0f, 0.0f }) noexcept {
        return wui_tk_imm_primary_button(&m_ctx, to_str(label), size);
    }
    bool icon_button(
        std::string_view id,
        std::string_view icon_utf8,
        std::string_view tooltip = {},
        float side_px = 0.0f,
        bool selected = false,
        bool solid_selected = false) noexcept {
        return wui_tk_imm_icon_button(
            &m_ctx, to_str(id), to_str(icon_utf8), to_str(tooltip), side_px, selected, solid_selected);
    }
    bool checkbox(std::string_view label, bool &io_checked) noexcept {
        return wui_tk_imm_checkbox(&m_ctx, to_str(label), &io_checked);
    }
    bool selectable(
        std::string_view label,
        bool selected = false,
        wui_tk_vec2f size = { 0.0f, 0.0f }) noexcept {
        return wui_tk_imm_selectable(&m_ctx, to_str(label), selected, size);
    }

    bool input_text(
        std::string_view label,
        std::string &io_text,
        const wui_tk_imm_input_desc *desc = nullptr) {
        ScopedTextBuf buf(io_text);
        return wui_tk_imm_input_text(&m_ctx, to_str(label), desc, buf.raw());
    }

    bool input_text_multiline(
        std::string_view label,
        std::string &io_text,
        wui_tk_vec2f size = { 0.0f, 0.0f },
        uint32_t flags = WUI_TK_INPUT_NONE) {
        ScopedTextBuf buf(io_text);
        return wui_tk_imm_input_text_multiline(&m_ctx, to_str(label), size, flags, buf.raw());
    }

    bool scrub_float(
        std::string_view id,
        std::string_view label,
        float &io_value,
        const wui_tk_imm_scrub_float_desc *desc = nullptr) noexcept {
        return wui_tk_imm_scrub_float(&m_ctx, to_str(id), to_str(label), &io_value, desc);
    }
    bool scrub_int(
        std::string_view id,
        std::string_view label,
        int32_t &io_value,
        const wui_tk_imm_scrub_int_desc *desc = nullptr) noexcept {
        return wui_tk_imm_scrub_int(&m_ctx, to_str(id), to_str(label), &io_value, desc);
    }
    bool zoom_scrollbar(
        std::string_view id,
        wui_tk_rect2f rect,
        double total_range,
        double min_view_span,
        double &io_view_start,
        double &io_view_end,
        wui_tk_zoom_scroll_state &state,
        bool *out_fit_requested = nullptr) noexcept {
        return wui_tk_imm_zoom_scrollbar(
            &m_ctx, to_str(id), rect, total_range, min_view_span,
            &io_view_start, &io_view_end, &state, out_fit_requested);
    }

    bool begin_combo(std::string_view id, std::string_view preview) noexcept {
        return wui_tk_imm_begin_combo(&m_ctx, to_str(id), to_str(preview));
    }
    bool begin_labeled_combo(
        std::string_view id,
        std::string_view label,
        std::string_view preview) noexcept {
        return wui_tk_imm_begin_labeled_combo(&m_ctx, to_str(id), to_str(label), to_str(preview));
    }
    void end_combo() noexcept { wui_tk_imm_end_combo(&m_ctx); }

    void text(std::string_view s) noexcept { wui_tk_imm_text_unformatted(&m_ctx, to_str(s)); }
    void text_colored(wui_tk_color color, std::string_view s) noexcept {
        wui_tk_imm_text_colored(&m_ctx, color, to_str(s));
    }
    void bold_text(std::string_view s, float unscaled_size = 0.0f) noexcept {
        wui_tk_imm_bold_text(&m_ctx, to_str(s), unscaled_size);
    }
    void tool_header(std::string_view title, std::string_view description = {}) noexcept {
        wui_tk_imm_tool_header(&m_ctx, to_str(title), to_str(description));
    }
    void group_label(std::string_view s) noexcept { wui_tk_imm_group_label(&m_ctx, to_str(s)); }
    void hint(std::string_view s) noexcept { wui_tk_imm_hint(&m_ctx, to_str(s)); }

    [[nodiscard]] wui_tk_rect2f last_item_rect() const noexcept {
        return wui_tk_imm_last_item_rect(&m_ctx);
    }
    [[nodiscard]] wui_tk_id last_item_id() const noexcept {
        return wui_tk_imm_last_item_id(&m_ctx);
    }
    [[nodiscard]] wui_tk_id hovered_id() const noexcept { return wui_tk_imm_hovered_id(&m_ctx); }
    [[nodiscard]] wui_tk_id prev_hovered_id() const noexcept { return wui_tk_imm_prev_hovered_id(&m_ctx); }
    [[nodiscard]] wui_tk_id active_id() const noexcept { return wui_tk_imm_active_id(&m_ctx); }
    [[nodiscard]] wui_tk_id prev_active_id() const noexcept { return wui_tk_imm_prev_active_id(&m_ctx); }
    [[nodiscard]] wui_tk_id focused_field_id() const noexcept {
        return wui_tk_imm_focused_field_id(&m_ctx);
    }
    [[nodiscard]] bool wants_keyboard_capture() const noexcept {
        return wui_tk_imm_wants_keyboard_capture(&m_ctx);
    }
    [[nodiscard]] bool is_item_hovered(bool allow_when_disabled = false) const noexcept {
        return wui_tk_imm_is_item_hovered(&m_ctx, allow_when_disabled);
    }
    [[nodiscard]] bool is_item_active() const noexcept { return wui_tk_imm_is_item_active(&m_ctx); }
    [[nodiscard]] bool is_item_clicked(wui_tk_mouse_button btn = WUI_TK_MOUSE_LEFT) const noexcept {
        return wui_tk_imm_is_item_clicked(&m_ctx, btn);
    }
    [[nodiscard]] bool is_item_deactivated() const noexcept {
        return wui_tk_imm_is_item_deactivated(&m_ctx);
    }
    [[nodiscard]] bool is_item_deactivated_after_edit() const noexcept {
        return wui_tk_imm_is_item_deactivated_after_edit(&m_ctx);
    }
    [[nodiscard]] float delta_time() const noexcept { return wui_tk_imm_delta_time(&m_ctx); }
    [[nodiscard]] uint32_t now_ms() const noexcept { return wui_tk_imm_now_ms(&m_ctx); }
    [[nodiscard]] double time_seconds() const noexcept { return wui_tk_imm_time_seconds(&m_ctx); }
    [[nodiscard]] uint64_t frame_index() const noexcept { return wui_tk_imm_frame_index(&m_ctx); }
    [[nodiscard]] wui_tk_slice *active_slice() const noexcept { return wui_tk_imm_active_slice(&m_ctx); }
    [[nodiscard]] wui_tk_cursor cursor() const noexcept { return wui_tk_imm_cursor(&m_ctx); }
    void set_cursor(wui_tk_cursor cursor) noexcept { wui_tk_imm_set_cursor(&m_ctx, cursor); }
    void set_current() noexcept { wui_tk_imm_set_current(&m_ctx); }

    [[nodiscard]] std::span<const wui_tk_audit_entry> audit_entries() const noexcept {
        size_t count = 0;
        const wui_tk_audit_entry *ptr = wui_tk_imm_audit_entries(&m_ctx, &count);
        return (ptr && count > 0) ? std::span<const wui_tk_audit_entry>{ ptr, count }
                                  : std::span<const wui_tk_audit_entry>{};
    }

    [[nodiscard]] wui_tk_imm_ctx *raw() noexcept { return &m_ctx; }
    [[nodiscard]] const wui_tk_imm_ctx *raw() const noexcept { return &m_ctx; }

private:
    wui_tk_imm_ctx m_ctx{};
};

/* Move-only RAII wrapper owning wui_tk_centering_audit results. */
class CenteringAudit {
public:
    CenteringAudit() noexcept = default;
    ~CenteringAudit() noexcept { wui_tk_centering_audit_destroy(&m_audit); }

    CenteringAudit(const CenteringAudit &) = delete;
    CenteringAudit &operator=(const CenteringAudit &) = delete;

    CenteringAudit(CenteringAudit &&other) noexcept
        : m_audit(std::exchange(other.m_audit, wui_tk_centering_audit{})) {}

    CenteringAudit &operator=(CenteringAudit &&other) noexcept {
        if (this != &other) {
            wui_tk_centering_audit_destroy(&m_audit);
            m_audit = std::exchange(other.m_audit, wui_tk_centering_audit{});
        }
        return *this;
    }

    [[nodiscard]] std::span<const wui_tk_centering_item> items() const noexcept {
        return (m_audit.items && m_audit.item_count > 0)
            ? std::span<const wui_tk_centering_item>{ m_audit.items, m_audit.item_count }
            : std::span<const wui_tk_centering_item>{};
    }

    [[nodiscard]] size_t off_center_count() const noexcept { return m_audit.off_center_count; }
    [[nodiscard]] wui_tk_centering_audit *raw() noexcept { return &m_audit; }
    [[nodiscard]] const wui_tk_centering_audit *raw() const noexcept { return &m_audit; }

private:
    wui_tk_centering_audit m_audit{};
};

/* Move-only RAII wrapper owning wui_tk_button_size_audit results. */
class ButtonSizeAudit {
public:
    ButtonSizeAudit() noexcept = default;
    ~ButtonSizeAudit() noexcept { wui_tk_button_size_audit_destroy(&m_audit); }

    ButtonSizeAudit(const ButtonSizeAudit &) = delete;
    ButtonSizeAudit &operator=(const ButtonSizeAudit &) = delete;

    ButtonSizeAudit(ButtonSizeAudit &&other) noexcept
        : m_audit(std::exchange(other.m_audit, wui_tk_button_size_audit{})) {}

    ButtonSizeAudit &operator=(ButtonSizeAudit &&other) noexcept {
        if (this != &other) {
            wui_tk_button_size_audit_destroy(&m_audit);
            m_audit = std::exchange(other.m_audit, wui_tk_button_size_audit{});
        }
        return *this;
    }

    [[nodiscard]] std::span<const wui_tk_button_size_item> buttons() const noexcept {
        return (m_audit.buttons && m_audit.button_count > 0)
            ? std::span<const wui_tk_button_size_item>{ m_audit.buttons, m_audit.button_count }
            : std::span<const wui_tk_button_size_item>{};
    }

    [[nodiscard]] size_t mismatched_count() const noexcept { return m_audit.mismatched_count; }
    [[nodiscard]] wui_tk_button_size_audit *raw() noexcept { return &m_audit; }
    [[nodiscard]] const wui_tk_button_size_audit *raw() const noexcept { return &m_audit; }

private:
    wui_tk_button_size_audit m_audit{};
};

/* Move-only RAII wrapper owning wui_tk_scene_lint_report results. */
class SceneLintReport {
public:
    SceneLintReport() noexcept = default;
    ~SceneLintReport() noexcept { wui_tk_scene_lint_report_destroy(&m_report); }

    SceneLintReport(const SceneLintReport &) = delete;
    SceneLintReport &operator=(const SceneLintReport &) = delete;

    SceneLintReport(SceneLintReport &&other) noexcept
        : m_report(std::exchange(other.m_report, wui_tk_scene_lint_report{})) {}

    SceneLintReport &operator=(SceneLintReport &&other) noexcept {
        if (this != &other) {
            wui_tk_scene_lint_report_destroy(&m_report);
            m_report = std::exchange(other.m_report, wui_tk_scene_lint_report{});
        }
        return *this;
    }

    [[nodiscard]] std::span<const wui_tk_scene_lint_item> items() const noexcept {
        return (m_report.items && m_report.item_count > 0)
            ? std::span<const wui_tk_scene_lint_item>{ m_report.items, m_report.item_count }
            : std::span<const wui_tk_scene_lint_item>{};
    }

    [[nodiscard]] wui_tk_scene_lint_report *raw() noexcept { return &m_report; }
    [[nodiscard]] const wui_tk_scene_lint_report *raw() const noexcept { return &m_report; }

private:
    wui_tk_scene_lint_report m_report{};
};

namespace audit {

[[nodiscard]] inline std::array<float, WUI_TK_AUDIT_SCALE_COUNT> standard_scales() noexcept {
    std::array<float, WUI_TK_AUDIT_SCALE_COUNT> scales{};
    wui_tk_audit_standard_scales(scales.data());
    return scales;
}

[[nodiscard]] inline wui_tk_centering_tolerance tolerance_for_scale(float scale) noexcept {
    return wui_tk_centering_tolerance_for_scale(scale);
}

inline void prepare(wui_tk_font_system *fonts, float scale) noexcept {
    wui_tk_audit_prepare(fonts, scale);
}

[[nodiscard]] inline wui_tk_status centering(
    const wui_tk_scene *scene,
    wui_tk_font_system *fonts,
    float scale,
    CenteringAudit &out_audit,
    wui_tk_arena *arena = nullptr) noexcept {
    return wui_tk_audit_centering(scene, fonts, scale, arena, out_audit.raw());
}

[[nodiscard]] inline wui_tk_status centering_imm(
    const ImmContext &imm,
    float scale,
    CenteringAudit &out_audit,
    wui_tk_arena *arena = nullptr) noexcept {
    return wui_tk_audit_centering_imm(imm.raw(), scale, arena, out_audit.raw());
}

[[nodiscard]] inline wui_tk_status buttons(
    const ImmContext &imm,
    float scale,
    ButtonSizeAudit &out_audit,
    wui_tk_arena *arena = nullptr) noexcept {
    return wui_tk_audit_buttons(imm.raw(), scale, arena, out_audit.raw());
}

[[nodiscard]] inline wui_tk_status scene_lint(
    const wui_tk_scene *scene,
    wui_tk_font_system *fonts,
    SceneLintReport &out_report,
    wui_tk_arena *arena = nullptr) noexcept {
    return wui_tk_audit_scene_lint(scene, fonts, arena, out_report.raw());
}

} /* namespace audit */

namespace chrome {

[[nodiscard]] inline wui_tk_window_decoration_layout resolve_layout(
    wui_tk_host_platform platform,
    const wui_tk_platform_decoration_env *env = nullptr) noexcept {
    return wui_tk_chrome_resolve_layout(platform, env);
}

[[nodiscard]] inline wui_tk_window_decoration_layout detect_layout() noexcept {
    return wui_tk_chrome_detect_layout();
}

[[nodiscard]] inline wui_tk_window_hit_area compute_hit_area(
    const wui_tk_window_hit_test_input &input,
    float x,
    float y) noexcept {
    return wui_tk_chrome_compute_hit_area(&input, x, y);
}

} /* namespace chrome */

/* Move-only RAII wrapper around parsed wui_tk_script. */
class Script {
public:
    Script() noexcept = default;
    ~Script() noexcept { wui_tk_script_destroy(&m_script); }

    Script(const Script &) = delete;
    Script &operator=(const Script &) = delete;

    Script(Script &&other) noexcept : m_script(std::exchange(other.m_script, wui_tk_script{})) {}

    Script &operator=(Script &&other) noexcept {
        if (this != &other) {
            wui_tk_script_destroy(&m_script);
            m_script = std::exchange(other.m_script, wui_tk_script{});
        }
        return *this;
    }

    [[nodiscard]] wui_tk_status parse(std::string_view text, std::string *out_error = nullptr) {
        wui_tk_str err{};
        const wui_tk_status st = wui_tk_script_parse(to_str(text), &m_script, out_error ? &err : nullptr);
        if (out_error) {
            *out_error = (err.data && err.len > 0) ? std::string(err.data, err.len) : std::string{};
        }
        return st;
    }

    [[nodiscard]] std::span<const wui_tk_script_cmd> commands() const noexcept {
        return (m_script.commands && m_script.count > 0)
            ? std::span<const wui_tk_script_cmd>{ m_script.commands, m_script.count }
            : std::span<const wui_tk_script_cmd>{};
    }

    [[nodiscard]] size_t count() const noexcept { return m_script.count; }
    [[nodiscard]] const wui_tk_script *raw() const noexcept { return &m_script; }

private:
    wui_tk_script m_script{};
};

/* Move-only RAII wrapper around wui_tk_script_runner. */
class ScriptRunner {
public:
    ScriptRunner() noexcept = default;
    explicit ScriptRunner(const Script &script) noexcept {
        wui_tk_script_runner_init(&m_runner, script.raw());
    }
    ~ScriptRunner() noexcept { wui_tk_script_runner_destroy(&m_runner); }

    ScriptRunner(const ScriptRunner &) = delete;
    ScriptRunner &operator=(const ScriptRunner &) = delete;

    ScriptRunner(ScriptRunner &&other) noexcept
        : m_runner(std::exchange(other.m_runner, wui_tk_script_runner{})) {}

    ScriptRunner &operator=(ScriptRunner &&other) noexcept {
        if (this != &other) {
            wui_tk_script_runner_destroy(&m_runner);
            m_runner = std::exchange(other.m_runner, wui_tk_script_runner{});
        }
        return *this;
    }

    void init(const Script &script) noexcept {
        wui_tk_script_runner_destroy(&m_runner);
        wui_tk_script_runner_init(&m_runner, script.raw());
    }

    wui_tk_script_run_status step(
        double now_seconds,
        bool is_idle,
        const wui_tk_script_host *host,
        wui_tk_imm_input &out_input) noexcept {
        return wui_tk_script_runner_step(&m_runner, now_seconds, is_idle, host, &out_input);
    }

    [[nodiscard]] bool failed() const noexcept { return m_runner.failed != 0u; }
    [[nodiscard]] bool done() const noexcept { return m_runner.done != 0u; }
    [[nodiscard]] int32_t failure_line() const noexcept { return m_runner.failure_line; }
    [[nodiscard]] std::string_view failure_reason() const noexcept {
        return to_sv(m_runner.failure_reason);
    }
    [[nodiscard]] uint32_t clicks() const noexcept { return m_runner.clicks; }
    [[nodiscard]] uint32_t drags() const noexcept { return m_runner.drags; }
    [[nodiscard]] uint32_t drops() const noexcept { return m_runner.drops; }
    [[nodiscard]] uint32_t wheels() const noexcept { return m_runner.wheels; }
    [[nodiscard]] uint32_t keys() const noexcept { return m_runner.keys; }
    [[nodiscard]] uint32_t texts() const noexcept { return m_runner.texts; }
    [[nodiscard]] wui_tk_script_runner *raw() noexcept { return &m_runner; }
    [[nodiscard]] const wui_tk_script_runner *raw() const noexcept { return &m_runner; }

private:
    wui_tk_script_runner m_runner{};
};

namespace script_targets {

inline void enable(bool enabled) noexcept { wui_tk_script_targets_enable(enabled); }
[[nodiscard]] inline bool is_enabled() noexcept { return wui_tk_script_targets_is_enabled(); }
inline void begin_frame() noexcept { wui_tk_script_targets_begin_frame(); }
inline void end_frame() noexcept { wui_tk_script_targets_end_frame(); }
inline void clear() noexcept { wui_tk_script_targets_clear(); }

inline void mark(ImmContext &ctx, std::string_view name) noexcept {
    wui_tk_script_targets_mark(ctx.raw(), to_str(name));
}

inline void mark_rect(
    ImmContext &ctx,
    std::string_view name,
    wui_tk_rect2f local_rect,
    bool enabled = true,
    wui_tk_id id = 0u) noexcept {
    wui_tk_script_targets_mark_rect(ctx.raw(), to_str(name), local_rect, enabled, id);
}

inline bool find(
    const ImmContext *ctx,
    std::string_view name,
    wui_tk_script_target &out_target) noexcept {
    return wui_tk_script_targets_find(ctx ? ctx->raw() : nullptr, to_str(name), &out_target);
}

inline void capture_log_line(std::string_view line) noexcept {
    wui_tk_script_capture_log_line(to_str(line));
}

inline void clear_captured_logs() noexcept { wui_tk_script_clear_captured_logs(); }

} /* namespace script_targets */

} /* namespace wui_tk */

#endif /* WUI_TK_CXX_UI_HPP */
