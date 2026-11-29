/* Header-only C++20 bindings for fonts, PresentedFrameWait, UI texture registry, and GPU/CPU render. */

#ifndef WUI_TK_CXX_RENDER_HPP
#define WUI_TK_CXX_RENDER_HPP

#include "wui_tk/cxx/scene.hpp"

#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/render.h"

#include <memory>
#include <span>
#include <string_view>

namespace wui_tk {

/* Owning RAII wrapper around wui_tk_font_system. */
class FontSystem {
public:
    FontSystem() noexcept = default;
    explicit FontSystem(const wui_tk_font_system_desc *desc) noexcept
        : m_sys(wui_tk_font_system_create(desc)) {}
    ~FontSystem() noexcept { wui_tk_font_system_destroy(m_sys); }

    FontSystem(const FontSystem&) = delete;
    FontSystem& operator=(const FontSystem&) = delete;

    FontSystem(FontSystem&& other) noexcept : m_sys(other.m_sys) { other.m_sys = nullptr; }
    FontSystem& operator=(FontSystem&& other) noexcept {
        if (this != &other) {
            wui_tk_font_system_destroy(m_sys);
            m_sys = other.m_sys;
            other.m_sys = nullptr;
        }
        return *this;
    }

    bool create(const wui_tk_font_system_desc *desc = nullptr) noexcept {
        wui_tk_font_system_destroy(m_sys);
        m_sys = wui_tk_font_system_create(desc);
        return m_sys != nullptr;
    }

    explicit operator bool() const noexcept { return m_sys != nullptr; }

    wui_tk_status add_file(
        uint32_t role, std::string_view path,
        const wui_tk_font_source_desc *desc = nullptr, wui_tk_font_face *out_face = nullptr) noexcept {
        return wui_tk_font_add_file(m_sys, role, to_str(path), desc, out_face);
    }

    wui_tk_status enable_system_fallback(uint32_t role, uint32_t weight = 400u) noexcept {
        return wui_tk_font_enable_system_fallback(m_sys, role, weight);
    }

    template <typename Fn>
    void start_system_scan(Fn&& on_ready) {
        auto *holder = new std::decay_t<Fn>(std::forward<Fn>(on_ready));
        wui_tk_font_start_system_scan(
            m_sys,
            +[](void *ud) {
                std::unique_ptr<std::decay_t<Fn>> fn(static_cast<std::decay_t<Fn> *>(ud));
                (*fn)();
            },
            holder);
    }

    void start_system_scan(wui_tk_font_scan_wake_fn on_ready = nullptr, void *userdata = nullptr) noexcept {
        wui_tk_font_start_system_scan(m_sys, on_ready, userdata);
    }

    bool poll_system_scan() noexcept { return wui_tk_font_poll_system_scan(m_sys); }
    bool system_scan_is_ready() const noexcept { return wui_tk_font_system_scan_is_ready(m_sys); }
    uint64_t fallback_epoch() const noexcept { return wui_tk_font_fallback_epoch(m_sys); }

    void prepare_cap_metrics(float scale) noexcept { wui_tk_font_prepare_cap_metrics(m_sys, scale); }
    bool discard_missing_glyphs() noexcept { return wui_tk_font_discard_missing_glyphs(m_sys); }

    wui_tk_status find_glyph(
        uint32_t role, float size_px, uint32_t cp, bool allow_fallback,
        wui_tk_shaped_glyph &out_glyph) noexcept {
        return wui_tk_font_find_glyph(m_sys, role, size_px, cp, allow_fallback, &out_glyph);
    }

    wui_tk_status measure_text(
        uint32_t role, float size_px, std::string_view utf8,
        wui_tk_text_bounds &out_bounds, float wrap_width_px = 0.0f) noexcept {
        return wui_tk_font_measure_text(m_sys, role, size_px, to_str(utf8), wrap_width_px, &out_bounds);
    }

    float cap_center(uint32_t role, float size_px) noexcept {
        return wui_tk_font_cap_center(m_sys, role, size_px);
    }

    float baseline(uint32_t role, float size_px) noexcept {
        return wui_tk_font_baseline(m_sys, role, size_px);
    }

    wui_tk_font_system *raw() noexcept { return m_sys; }
    const wui_tk_font_system *raw() const noexcept { return m_sys; }

private:
    wui_tk_font_system *m_sys = nullptr;
};

/* Thread-safe monotonically increasing presented-frame waiter (PresentedFrameWait). */
class FrameWait {
public:
    FrameWait() noexcept { (void)wui_tk_frame_wait_init(&m_fw); }
    ~FrameWait() noexcept { wui_tk_frame_wait_destroy(&m_fw); }

    FrameWait(const FrameWait&) = delete;
    FrameWait& operator=(const FrameWait&) = delete;

    FrameWait(FrameWait&& other) noexcept : m_fw(other.m_fw) { other.m_fw = wui_tk_frame_wait{}; }
    FrameWait& operator=(FrameWait&& other) noexcept {
        if (this != &other) {
            wui_tk_frame_wait_destroy(&m_fw);
            m_fw = other.m_fw;
            other.m_fw = wui_tk_frame_wait{};
        }
        return *this;
    }

    void complete(uint64_t serial) noexcept { wui_tk_frame_wait_complete(&m_fw, serial); }
    bool wait_for(uint64_t serial, uint64_t timeout_ms) noexcept {
        return wui_tk_frame_wait_for(&m_fw, serial, timeout_ms);
    }
    bool wait_for_ns(uint64_t serial, uint64_t timeout_ns) noexcept {
        return wui_tk_frame_wait_for_ns(&m_fw, serial, timeout_ns);
    }
    void stop() noexcept { wui_tk_frame_wait_stop(&m_fw); }

    wui_tk_frame_wait *raw() noexcept { return &m_fw; }
    const wui_tk_frame_wait *raw() const noexcept { return &m_fw; }

private:
    wui_tk_frame_wait m_fw{};
};

/* Owning RAII wrapper around a thread-safe wui_tk_ui_texture handle. */
class UiTexture {
public:
    UiTexture() noexcept { wui_tk_ui_texture_init(&m_tex); }
    ~UiTexture() noexcept { wui_tk_ui_texture_release(&m_tex); }

    UiTexture(const UiTexture&) = delete;
    UiTexture& operator=(const UiTexture&) = delete;

    UiTexture(UiTexture&& other) noexcept : m_tex(other.m_tex) {
        other.m_tex = wui_tk_ui_texture{};
    }
    UiTexture& operator=(UiTexture&& other) noexcept {
        if (this != &other) {
            wui_tk_ui_texture_release(&m_tex);
            m_tex = other.m_tex;
            other.m_tex = wui_tk_ui_texture{};
        }
        return *this;
    }

    bool update_rgba(std::span<const uint8_t> rgba, int32_t w, int32_t h, uint64_t serial) noexcept {
        if (w <= 0 || h <= 0 || rgba.size() < static_cast<size_t>(w) * static_cast<size_t>(h) * 4u) {
            return false;
        }
        return wui_tk_ui_texture_update_rgba(&m_tex, rgba.data(), w, h, serial);
    }

    void retire() noexcept { wui_tk_ui_texture_retire(&m_tex); }
    void release() noexcept { wui_tk_ui_texture_release(&m_tex); }
    uint64_t id() const noexcept { return m_tex.data ? m_tex.data->id : 0u; }
    wui_tk_image_handle gpu_handle() const noexcept {
        return m_tex.data ? m_tex.data->gpu_handle : wui_tk_image_handle{};
    }

    wui_tk_ui_texture *raw() noexcept { return &m_tex; }
    const wui_tk_ui_texture *raw() const noexcept { return &m_tex; }

private:
    wui_tk_ui_texture m_tex{};
};

/* Owning RAII wrapper around wui_tk_gpu_target. */
class GpuTarget {
public:
    GpuTarget() noexcept = default;
    explicit GpuTarget(wui_tk_gpu_target *t) noexcept : m_target(t) {}
    ~GpuTarget() noexcept { wui_tk_gpu_target_destroy(m_target); }

    GpuTarget(const GpuTarget&) = delete;
    GpuTarget& operator=(const GpuTarget&) = delete;
    GpuTarget(GpuTarget&& other) noexcept : m_target(other.m_target) { other.m_target = nullptr; }
    GpuTarget& operator=(GpuTarget&& other) noexcept {
        if (this != &other) {
            wui_tk_gpu_target_destroy(m_target);
            m_target = other.m_target;
            other.m_target = nullptr;
        }
        return *this;
    }

    explicit operator bool() const noexcept { return m_target != nullptr; }
    void reset(wui_tk_gpu_target *t = nullptr) noexcept {
        wui_tk_gpu_target_destroy(m_target);
        m_target = t;
    }

    wui_tk_status resize(uint32_t w, uint32_t h) noexcept {
        return wui_tk_gpu_target_resize(m_target, w, h);
    }
    wui_tk_status present(
        const wui_tk_scene &scene, float dpr, wui_tk_color clear, uint32_t frame_time_ms) noexcept {
        return wui_tk_gpu_target_present(m_target, &scene, dpr, clear, frame_time_ms);
    }
    wui_tk_status capture(
        const wui_tk_scene &scene, float dpr, wui_tk_color clear, uint32_t frame_time_ms,
        std::span<uint8_t> out_rgba8, uint32_t *out_w = nullptr, uint32_t *out_h = nullptr) noexcept {
        return wui_tk_gpu_target_capture(
            m_target, &scene, dpr, clear, frame_time_ms,
            out_rgba8.data(), out_rgba8.size(), out_w, out_h);
    }

    wui_tk_gpu_target *raw() noexcept { return m_target; }
    const wui_tk_gpu_target *raw() const noexcept { return m_target; }

private:
    wui_tk_gpu_target *m_target = nullptr;
};

/* Owning RAII wrapper around wui_tk_gpu_context. */
class GpuContext {
public:
    GpuContext() noexcept = default;
    explicit GpuContext(const wui_tk_gpu_desc *desc) noexcept : m_ctx(wui_tk_gpu_create(desc)) {}
    ~GpuContext() noexcept { wui_tk_gpu_destroy(m_ctx); }

    GpuContext(const GpuContext&) = delete;
    GpuContext& operator=(const GpuContext&) = delete;
    GpuContext(GpuContext&& other) noexcept : m_ctx(other.m_ctx) { other.m_ctx = nullptr; }
    GpuContext& operator=(GpuContext&& other) noexcept {
        if (this != &other) {
            wui_tk_gpu_destroy(m_ctx);
            m_ctx = other.m_ctx;
            other.m_ctx = nullptr;
        }
        return *this;
    }

    bool create(const wui_tk_gpu_desc *desc = nullptr) noexcept {
        wui_tk_gpu_destroy(m_ctx);
        m_ctx = wui_tk_gpu_create(desc);
        return m_ctx != nullptr;
    }

    explicit operator bool() const noexcept { return m_ctx != nullptr; }
    wui_tk_gpu_backend_kind backend() const noexcept { return wui_tk_gpu_backend(m_ctx); }
    bool is_software() const noexcept { return wui_tk_gpu_is_software(m_ctx); }
    std::string_view description() const noexcept { return to_sv(wui_tk_gpu_description(m_ctx)); }
    void *native_device() const noexcept { return wui_tk_gpu_native_device(m_ctx); }

    GpuTarget create_target(const wui_tk_gpu_target_desc &desc) noexcept {
        return GpuTarget(wui_tk_gpu_target_create(m_ctx, &desc));
    }
    wui_tk_status bind_external_vk_slot(uint8_t slot, const wui_tk_external_vk_image_desc &desc) noexcept {
        return wui_tk_gpu_bind_external_vk_slot(m_ctx, slot, &desc);
    }
    void unbind_external_slot(uint8_t slot) noexcept { wui_tk_gpu_unbind_external_slot(m_ctx, slot); }
    void clear_external_slots() noexcept { wui_tk_gpu_clear_external_slots(m_ctx); }

    wui_tk_status sync_font_atlas(FontSystem &fonts) noexcept {
        return wui_tk_gpu_sync_font_atlas(m_ctx, fonts.raw());
    }
    wui_tk_status sync_ui_textures() noexcept { return wui_tk_gpu_sync_ui_textures(m_ctx); }
    wui_tk_image_handle lookup_ui_texture(uint64_t ui_texture_id) const noexcept {
        return wui_tk_gpu_lookup_ui_texture(m_ctx, ui_texture_id);
    }
    wui_tk_status upload_waveform_peaks(std::span<const uint16_t> peaks) noexcept {
        return wui_tk_gpu_upload_waveform_peaks(m_ctx, peaks.data(), peaks.size());
    }

    wui_tk_status render_offscreen(
        const Scene &scene, uint32_t w, uint32_t h, float dpr, wui_tk_color clear,
        uint32_t frame_time_ms, std::span<uint8_t> out_rgba8) noexcept {
        return wui_tk_gpu_render_offscreen_at(
            m_ctx, scene.raw(), w, h, dpr, clear, frame_time_ms, out_rgba8.data(), out_rgba8.size());
    }

    wui_tk_gpu_context *raw() noexcept { return m_ctx; }
    const wui_tk_gpu_context *raw() const noexcept { return m_ctx; }

private:
    wui_tk_gpu_context *m_ctx = nullptr;
};

/* Owning RAII wrapper around wui_tk_renderer. */
class Renderer {
public:
    Renderer() noexcept = default;
    explicit Renderer(const wui_tk_renderer_desc *desc) noexcept
        : m_renderer(wui_tk_renderer_create(desc)) {}
    ~Renderer() noexcept { wui_tk_renderer_destroy(m_renderer); }

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&& other) noexcept : m_renderer(other.m_renderer) { other.m_renderer = nullptr; }
    Renderer& operator=(Renderer&& other) noexcept {
        if (this != &other) {
            wui_tk_renderer_destroy(m_renderer);
            m_renderer = other.m_renderer;
            other.m_renderer = nullptr;
        }
        return *this;
    }

    explicit operator bool() const noexcept { return m_renderer != nullptr; }
    wui_tk_gpu_context *gpu() noexcept { return wui_tk_renderer_gpu(m_renderer); }
    int isa() const noexcept { return wui_tk_renderer_isa(m_renderer); }

    wui_tk_status sync_font_atlas(FontSystem &fonts) noexcept {
        return wui_tk_renderer_sync_font_atlas(m_renderer, fonts.raw());
    }
    wui_tk_status present_target(
        GpuTarget &target, const Scene &scene, float dpr, wui_tk_color clear, uint32_t ms) noexcept {
        return wui_tk_renderer_present_target(m_renderer, target.raw(), scene.raw(), dpr, clear, ms);
    }
    wui_tk_status render_offscreen(
        const Scene &scene, uint32_t w, uint32_t h, float dpr, wui_tk_color clear,
        uint32_t frame_time_ms, std::span<uint8_t> out_rgba8) noexcept {
        return wui_tk_renderer_render_offscreen(
            m_renderer, scene.raw(), w, h, dpr, clear, frame_time_ms,
            out_rgba8.data(), out_rgba8.size());
    }

    wui_tk_renderer *raw() noexcept { return m_renderer; }
    const wui_tk_renderer *raw() const noexcept { return m_renderer; }

private:
    wui_tk_renderer *m_renderer = nullptr;
};

} // namespace wui_tk

#endif /* WUI_TK_CXX_RENDER_HPP */
