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

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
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

/* Move-only owner of a retained surface. Destroy a Surface or assign to it only
 * when its current surface is idle. Releasing a busy surface calls std::terminate().
 * A callback can transfer ownership to an object that outlives the operation. */
class Surface {
public:
    Surface() noexcept = default;
    explicit Surface(const wui_tk_surface_host *host) noexcept
        : m_surface(wui_tk_surface_create(host)) {}
    ~Surface() noexcept { destroy_owned(); }

    Surface(const Surface &) = delete;
    Surface &operator=(const Surface &) = delete;

    Surface(Surface &&other) noexcept : m_surface(std::exchange(other.m_surface, nullptr)) {}

    Surface &operator=(Surface &&other) noexcept {
        if (this != &other) {
            destroy_owned();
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
    void set_theme(const wui_tk_palette *palette, const wui_tk_metrics *metrics) noexcept {
        wui_tk_surface_set_theme(m_surface, palette, metrics);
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
    void destroy_owned() noexcept {
        if (wui_tk_surface_busy(m_surface)) {
            std::terminate();
        }
        wui_tk_surface_destroy(m_surface);
    }

    struct wui_tk_surface *m_surface = nullptr;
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

inline void prepare(float scale, wui_tk_font_session *fonts = nullptr) noexcept {
    wui_tk_audit_prepare(fonts, scale);
}

[[nodiscard]] inline wui_tk_status centering(
    const wui_tk_scene *scene,
    float scale,
    CenteringAudit &out_audit,
    wui_tk_font_session *fonts = nullptr,
    wui_tk_arena *arena = nullptr) noexcept {
    wui_tk_centering_audit_destroy(out_audit.raw());
    return wui_tk_audit_centering(scene, fonts, scale, arena, out_audit.raw());
}

[[nodiscard]] inline wui_tk_status scene_lint(
    const wui_tk_scene *scene,
    SceneLintReport &out_report,
    wui_tk_font_session *fonts = nullptr,
    wui_tk_arena *arena = nullptr) noexcept {
    wui_tk_scene_lint_report_destroy(out_report.raw());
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
        wui_tk_script_destroy(&m_script);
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
        wui_tk_surface *surface,
        double now_seconds,
        bool is_idle = true,
        const wui_tk_script_host *host = nullptr) noexcept {
        return wui_tk_script_runner_step(&m_runner, surface, now_seconds, is_idle, host);
    }

    wui_tk_script_run_status step(
        Surface &surface,
        double now_seconds,
        bool is_idle = true,
        const wui_tk_script_host *host = nullptr) noexcept {
        return wui_tk_script_runner_step(&m_runner, surface.raw(), now_seconds, is_idle, host);
    }

    [[nodiscard]] wui_tk_status push_log(std::string_view line) noexcept {
        return wui_tk_script_runner_push_log(&m_runner, to_str(line));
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

} /* namespace wui_tk */

#endif /* WUI_TK_CXX_UI_HPP */
