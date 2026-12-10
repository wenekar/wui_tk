/* Header-only C++20 bindings for GPU and CPU scene rendering. */

#ifndef WUI_TK_CXX_RENDER_HPP
#define WUI_TK_CXX_RENDER_HPP

#include "wui_tk/cxx/scene.hpp"

#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/render.h"

#include <span>
#include <string_view>

namespace wui_tk {

/* Owning RAII wrapper around wui_tk_font_session. */
class FontSession {
public:
    FontSession() noexcept = default;
    explicit FontSession(wui_tk_font_session *s) noexcept : m_session(s) {}
    ~FontSession() noexcept { wui_tk_font_done_session(m_session); }

    FontSession(const FontSession&) = delete;
    FontSession& operator=(const FontSession&) = delete;
    FontSession(FontSession&& other) noexcept : m_session(other.m_session) {
        other.m_session = nullptr;
    }
    FontSession& operator=(FontSession&& other) noexcept {
        if (this != &other) {
            wui_tk_font_done_session(m_session);
            m_session = other.m_session;
            other.m_session = nullptr;
        }
        return *this;
    }

    wui_tk_status create() noexcept {
        wui_tk_font_done_session(m_session);
        m_session = nullptr;
        return wui_tk_font_new_session(&m_session);
    }

    void reset(wui_tk_font_session *s = nullptr) noexcept {
        wui_tk_font_done_session(m_session);
        m_session = s;
    }

    explicit operator bool() const noexcept { return m_session != nullptr; }

    wui_tk_status set_settings(const wui_tk_font_settings *settings) noexcept {
        return wui_tk_font_set_settings(m_session, settings);
    }
    wui_tk_status get_settings(wui_tk_font_settings &asettings) const noexcept {
        return wui_tk_font_get_settings(m_session, &asettings);
    }
    wui_tk_status attach_file(const char *path, const wui_tk_font_attach_args *args = nullptr) noexcept {
        return wui_tk_font_attach_file(m_session, path, args);
    }
    wui_tk_status attach_memory(
        const void *base, size_t size, const wui_tk_font_attach_args *args = nullptr) noexcept {
        return wui_tk_font_attach_memory(m_session, base, size, args);
    }
    wui_tk_status attach_dir(const char *path) noexcept {
        return wui_tk_font_attach_dir(m_session, path);
    }
    wui_tk_status get_epoch(uint64_t &aepoch) const noexcept {
        return wui_tk_font_get_epoch(m_session, &aepoch);
    }
    void begin_frame(float dpr) noexcept { wui_tk_font_begin_frame(m_session, dpr); }
    bool needs_frame() const noexcept { return wui_tk_font_needs_frame(m_session); }

    wui_tk_status get_text_metrics(
        const wui_tk_font_text_style *style, wui_tk_font_text_metrics &ametrics) noexcept {
        return wui_tk_font_get_text_metrics(m_session, style, &ametrics);
    }
    wui_tk_status measure_text_px(const wui_tk_font_text_style *style, std::string_view text,
                                  float wrap_width_px, wui_tk_font_text_extent &aextent) noexcept {
        return wui_tk_font_measure_text_px(
            m_session, style, to_str(text), wrap_width_px, &aextent);
    }
    wui_tk_status hit_test_text(const wui_tk_font_text_style *style, std::string_view text,
                                float x_px, size_t &aoffset, float *acaret_x_px = nullptr) noexcept {
        return wui_tk_font_hit_test_text(
            m_session, style, to_str(text), x_px, &aoffset, acaret_x_px);
    }
    wui_tk_status get_caret_x(const wui_tk_font_text_style *style, std::string_view text,
                              size_t offset, float &ax_px) noexcept {
        return wui_tk_font_get_caret_x(m_session, style, to_str(text), offset, &ax_px);
    }
    wui_tk_status fit_text(const wui_tk_font_text_style *style, std::string_view text,
                           float max_width_px, size_t &alen, float *awidth_px = nullptr) noexcept {
        return wui_tk_font_fit_text(
            m_session, style, to_str(text), max_width_px, &alen, awidth_px);
    }

    wui_tk_font_session *raw() noexcept { return m_session; }
    const wui_tk_font_session *raw() const noexcept { return m_session; }

private:
    wui_tk_font_session *m_session = nullptr;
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

    wui_tk_status sync_font_atlas(wui_tk_font_session *fonts) noexcept {
        return wui_tk_gpu_sync_font_atlas(m_ctx, fonts);
    }
    wui_tk_status sync_font_atlas(FontSession &fonts) noexcept {
        return wui_tk_gpu_sync_font_atlas(m_ctx, fonts.raw());
    }
    void set_font_session(wui_tk_font_session *fonts) noexcept {
        wui_tk_gpu_set_font_session(m_ctx, fonts);
    }
    void set_font_session(FontSession &fonts) noexcept {
        wui_tk_gpu_set_font_session(m_ctx, fonts.raw());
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

    wui_tk_status sync_font_atlas() noexcept { return wui_tk_renderer_sync_font_atlas(m_renderer); }
    wui_tk_status present_target(
        GpuTarget &target, const Scene &scene, float dpr, wui_tk_color clear, uint32_t ms) noexcept {
        return wui_tk_renderer_present_target(m_renderer, target.raw(), scene.raw(), dpr, clear, ms);
    }
    wui_tk_status capture_target(
        GpuTarget &target, const Scene &scene, float dpr, wui_tk_color clear, uint32_t ms,
        std::span<uint8_t> out_rgba8, uint32_t *out_w = nullptr, uint32_t *out_h = nullptr) noexcept {
        return wui_tk_renderer_capture_target(
            m_renderer, target.raw(), scene.raw(), dpr, clear, ms,
            out_rgba8.data(), out_rgba8.size(), out_w, out_h);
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
