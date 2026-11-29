/* Header-only C++20 bindings for palette builder, active theme, animation table, springs, and scene. */

#ifndef WUI_TK_CXX_SCENE_HPP
#define WUI_TK_CXX_SCENE_HPP

#include "wui_tk/cxx/base.hpp"

#include "wui_tk/anim.h"
#include "wui_tk/palette.h"
#include "wui_tk/scene.h"

#include <span>
#include <string_view>

namespace wui_tk {

/* Fluent palette constructor backed by wui_tk_palette_builder. */
class PaletteBuilder {
public:
    explicit PaletteBuilder(const wui_tk_palette *base = nullptr) noexcept {
        wui_tk_palette_builder_init(&m_builder, base);
    }

    PaletteBuilder& surfaces(wui_tk_color bg, wui_tk_color surface, wui_tk_color raised) noexcept {
        (void)wui_tk_palette_builder_surfaces(&m_builder, bg, surface, raised);
        return *this;
    }

    PaletteBuilder& surface_hover(wui_tk_color hover) noexcept {
        (void)wui_tk_palette_builder_surface_hover(&m_builder, hover);
        return *this;
    }

    PaletteBuilder& field(wui_tk_color c) noexcept {
        (void)wui_tk_palette_builder_field(&m_builder, c);
        return *this;
    }

    PaletteBuilder& monitor(wui_tk_color c) noexcept {
        (void)wui_tk_palette_builder_monitor(&m_builder, c);
        return *this;
    }

    PaletteBuilder& borders(wui_tk_color border, wui_tk_color border_strong) noexcept {
        (void)wui_tk_palette_builder_borders(&m_builder, border, border_strong);
        return *this;
    }

    PaletteBuilder& text(wui_tk_color primary, wui_tk_color secondary, wui_tk_color muted) noexcept {
        (void)wui_tk_palette_builder_text(&m_builder, primary, secondary, muted);
        return *this;
    }

    PaletteBuilder& accent(wui_tk_color c) noexcept {
        (void)wui_tk_palette_builder_accent(&m_builder, c);
        return *this;
    }

    PaletteBuilder& accent_derived(wui_tk_color hover, wui_tk_color soft, wui_tk_color marked_range) noexcept {
        (void)wui_tk_palette_builder_accent_derived(&m_builder, hover, soft, marked_range);
        return *this;
    }

    PaletteBuilder& actions(wui_tk_color action, wui_tk_color hover, wui_tk_color active) noexcept {
        (void)wui_tk_palette_builder_actions(&m_builder, action, hover, active);
        return *this;
    }

    PaletteBuilder& semantics(wui_tk_color success, wui_tk_color warning, wui_tk_color danger) noexcept {
        (void)wui_tk_palette_builder_semantics(&m_builder, success, warning, danger);
        return *this;
    }

    PaletteBuilder& clip_colors(
        wui_tk_color full, wui_tk_color split, wui_tk_color material,
        wui_tk_color sequence, wui_tk_color audio) noexcept {
        (void)wui_tk_palette_builder_clip_colors(&m_builder, full, split, material, sequence, audio);
        return *this;
    }

    PaletteBuilder& color_label(size_t index, wui_tk_color color) noexcept {
        (void)wui_tk_palette_builder_color_label(&m_builder, index, color);
        return *this;
    }

    wui_tk_status build(wui_tk_palette &out_palette, wui_tk_str *out_error = nullptr) const noexcept {
        return wui_tk_palette_builder_build(&m_builder, &out_palette, out_error);
    }

private:
    wui_tk_palette_builder m_builder{};
};

/* Global theme palette & DPI scale accessors. */
namespace theme {

inline wui_tk_palette get() noexcept { return wui_tk_theme_get(); }
inline void set(const wui_tk_palette &pal) noexcept { wui_tk_theme_set(&pal); }
inline wui_tk_status apply_palette(const wui_tk_palette &pal, wui_tk_str *out_error = nullptr) noexcept {
    return wui_tk_theme_apply_palette(&pal, out_error);
}
inline void apply_preset(wui_tk_theme_preset preset) noexcept { wui_tk_theme_apply_preset(preset); }
inline uint64_t epoch() noexcept { return wui_tk_theme_epoch(); }
inline void set_scale(float s) noexcept { wui_tk_theme_set_scale(s); }
inline float scale() noexcept { return wui_tk_theme_scale(); }
inline float px(float logical_px) noexcept { return wui_tk_theme_px(logical_px); }
inline float frame_height() noexcept { return wui_tk_theme_frame_height(); }
inline wui_tk_metrics metrics() noexcept { return wui_tk_theme_metrics(); }

} // namespace theme

/* Lightweight C++ wrapper around 1D damped spring state. */
class Spring1D {
public:
    Spring1D() noexcept = default;

    void snap(float value) noexcept { wui_tk_spring_snap(&m_state, value); }
    void set_target(float target) noexcept { wui_tk_spring_set_target(&m_state, target); }
    bool step(float dt_seconds, const wui_tk_spring_desc *desc = nullptr) noexcept {
        return wui_tk_spring_step(&m_state, desc, dt_seconds);
    }
    bool step(float dt_seconds, wui_tk_motion_preset preset, bool allow_bounce = false,
              float settle_eps = 0.25f) noexcept {
        return wui_tk_spring_step_preset(&m_state, preset, allow_bounce, dt_seconds, settle_eps);
    }
    bool is_settled(float settle_eps = 0.25f) const noexcept {
        return wui_tk_spring_is_settled(&m_state, settle_eps);
    }

    float position() const noexcept { return m_state.position; }
    float target() const noexcept { return m_state.target; }
    float velocity() const noexcept { return m_state.velocity; }
    wui_tk_spring_state *raw() noexcept { return &m_state; }
    const wui_tk_spring_state *raw() const noexcept { return &m_state; }

private:
    wui_tk_spring_state m_state{};
};

/* Broadcast audio meter ballistics wrapper. */
class MeterBallistics {
public:
    MeterBallistics() noexcept = default;

    void update(float peak_linear, float dt_seconds) noexcept {
        wui_tk_meter_ballistics_update(&m_state, peak_linear, dt_seconds);
    }
    void reset_clip() noexcept { wui_tk_meter_ballistics_reset_clip(&m_state); }
    bool is_animating(float peak_linear) const noexcept {
        return wui_tk_meter_ballistics_is_animating(&m_state, peak_linear);
    }

    float display_linear() const noexcept { return m_state.display_linear; }
    float peak_hold_linear() const noexcept { return m_state.peak_hold_linear; }
    bool clipped() const noexcept { return m_state.clipped; }
    wui_tk_meter_ballistics *raw() noexcept { return &m_state; }
    const wui_tk_meter_ballistics *raw() const noexcept { return &m_state; }

private:
    wui_tk_meter_ballistics m_state{};
};

/* Owning RAII wrapper around wui_tk_anim_table. */
class AnimTable {
public:
    AnimTable() noexcept { wui_tk_anim_table_init(&m_table); }
    ~AnimTable() noexcept { wui_tk_anim_table_destroy(&m_table); }

    AnimTable(const AnimTable&) = delete;
    AnimTable& operator=(const AnimTable&) = delete;

    AnimTable(AnimTable&& other) noexcept : m_table(other.m_table) {
        other.m_table = wui_tk_anim_table{};
    }

    AnimTable& operator=(AnimTable&& other) noexcept {
        if (this != &other) {
            wui_tk_anim_table_destroy(&m_table);
            m_table = other.m_table;
            other.m_table = wui_tk_anim_table{};
        }
        return *this;
    }

    void clear() noexcept { wui_tk_anim_table_clear(&m_table); }
    void begin_frame(uint64_t frame_index, uint32_t now_ms, wui_tk_motion_preset preset) noexcept {
        wui_tk_anim_table_begin_frame(&m_table, frame_index, now_ms, preset);
    }
    void prune_stale(uint64_t max_age_frames = 600u) noexcept {
        wui_tk_anim_table_prune_stale(&m_table, max_age_frames);
    }

    void apply_box_colors(
        wui_tk_id id, wui_tk_color fill_target, wui_tk_color border_target,
        uint16_t snappy_ms, uint16_t expressive_ms, wui_tk_easing easing,
        uint8_t texture_slot, wui_tk_instance &inst) noexcept {
        wui_tk_anim_table_apply_box_colors(
            &m_table, id, fill_target, border_target,
            snappy_ms, expressive_ms, easing, texture_slot, &inst);
    }

    void apply_spatial_glide(
        wui_tk_id id, float target_x, float target_y,
        uint16_t snappy_ms, uint16_t expressive_ms, bool allow_bounce,
        uint8_t texture_slot, wui_tk_instance &inst) noexcept {
        wui_tk_anim_table_apply_spatial_glide(
            &m_table, id, target_x, target_y, snappy_ms, expressive_ms,
            allow_bounce, texture_slot, &inst);
    }

    void apply_rotation(
        wui_tk_id id, float target_angle_deg,
        uint16_t snappy_ms, uint16_t expressive_ms, wui_tk_instance &inst) noexcept {
        wui_tk_anim_table_apply_rotation(
            &m_table, id, target_angle_deg, snappy_ms, expressive_ms, &inst);
    }

    wui_tk_color animate_text_color(
        wui_tk_id id, wui_tk_color target, uint16_t snappy_ms, uint16_t expressive_ms) noexcept {
        return wui_tk_anim_table_animate_text_color(&m_table, id, target, snappy_ms, expressive_ms);
    }

    bool has_active_transitions(uint32_t now_ms) const noexcept {
        return wui_tk_anim_table_has_active_transitions(&m_table, now_ms);
    }

    uint32_t latest_end_ms() const noexcept { return wui_tk_anim_table_latest_end_ms(&m_table); }

    wui_tk_anim_table *raw() noexcept { return &m_table; }
    const wui_tk_anim_table *raw() const noexcept { return &m_table; }

private:
    wui_tk_anim_table m_table{};
};

/* Owning RAII wrapper around wui_tk_slice. */
class Slice {
public:
    Slice() noexcept = default;
    ~Slice() noexcept { wui_tk_slice_destroy(&m_slice); }

    Slice(const Slice&) = delete;
    Slice& operator=(const Slice&) = delete;

    Slice(Slice&& other) noexcept : m_slice(other.m_slice) {
        other.m_slice = wui_tk_slice{};
    }

    Slice& operator=(Slice&& other) noexcept {
        if (this != &other) {
            wui_tk_slice_destroy(&m_slice);
            m_slice = other.m_slice;
            other.m_slice = wui_tk_slice{};
        }
        return *this;
    }

    wui_tk_status reset(wui_tk_rect2f bounds) noexcept {
        return wui_tk_slice_reset(&m_slice, bounds);
    }

    bool is_valid() const noexcept { return wui_tk_slice_is_valid(&m_slice); }

    std::span<const wui_tk_scene_op> ops() const noexcept {
        return { m_slice.ops, m_slice.op_count };
    }

    std::span<const wui_tk_instance> instances() const noexcept {
        return { m_slice.instances, m_slice.instance_count };
    }

    wui_tk_slice *raw() noexcept { return &m_slice; }
    const wui_tk_slice *raw() const noexcept { return &m_slice; }

private:
    wui_tk_slice m_slice{};
};

/* Owning RAII wrapper around wui_tk_scene. */
class Scene {
public:
    Scene() noexcept = default;
    ~Scene() noexcept { wui_tk_scene_destroy(&m_scene); }

    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    Scene(Scene&& other) noexcept : m_scene(other.m_scene) {
        other.m_scene = wui_tk_scene{};
    }

    Scene& operator=(Scene&& other) noexcept {
        if (this != &other) {
            wui_tk_scene_destroy(&m_scene);
            m_scene = other.m_scene;
            other.m_scene = wui_tk_scene{};
        }
        return *this;
    }

    wui_tk_status reset(wui_tk_rect2f viewport) noexcept {
        return wui_tk_scene_reset(&m_scene, viewport);
    }

    wui_tk_status commit(const Slice& slice) noexcept {
        return wui_tk_slice_commit(&m_scene, slice.raw());
    }

    wui_tk_status commit(const wui_tk_slice *slice) noexcept {
        return wui_tk_slice_commit(&m_scene, slice);
    }

    wui_tk_status commit_translated(
        const Slice& slice, wui_tk_vec2f offset, wui_tk_rect2f clip_bounds = {}) noexcept {
        return wui_tk_slice_commit_translated(&m_scene, slice.raw(), offset, clip_bounds);
    }

    bool is_valid() const noexcept { return wui_tk_scene_is_valid(&m_scene); }

    std::span<const wui_tk_scene_op> ops() const noexcept {
        return { m_scene.ops, m_scene.op_count };
    }

    std::span<const wui_tk_instance> instances() const noexcept {
        return { m_scene.instances, m_scene.instance_count };
    }

    wui_tk_scene *raw() noexcept { return &m_scene; }
    const wui_tk_scene *raw() const noexcept { return &m_scene; }

private:
    wui_tk_scene m_scene{};
};

} // namespace wui_tk

#endif /* WUI_TK_CXX_SCENE_HPP */
