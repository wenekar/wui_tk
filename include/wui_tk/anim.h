/* Easing curves, retargetable color/scalar transitions, and analytical damped springs. */

#ifndef WUI_TK_ANIM_H
#define WUI_TK_ANIM_H

#include "wui_tk/color.h"
#include "wui_tk/geom.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

struct wui_tk_instance;

/* Transition easing curves shared by CPU evaluation and GPU scene shaders. */
typedef enum wui_tk_easing {
    WUI_TK_EASING_LINEAR = 0,
    WUI_TK_EASING_EASE_OUT_CUBIC = 1,
    WUI_TK_EASING_EASE_IN_OUT = 2,
    WUI_TK_EASING_SPRING_SNAPPY = 3,
    WUI_TK_EASING_SPRING_BOUNCY = 4,
    WUI_TK_EASING_IN_QUAD = 5,
    WUI_TK_EASING_OUT_QUAD = 6,
    WUI_TK_EASING_IN_OUT_CUBIC = 7,
    WUI_TK_EASING_OUT_EXPO = 8,
    WUI_TK_EASING_OUT_BACK = 9
} wui_tk_easing;

/* Global motion profile controlling transition durations and spring damping. */
typedef enum wui_tk_motion_preset {
    WUI_TK_MOTION_SNAPPY = 0,
    WUI_TK_MOTION_EXPRESSIVE = 1,
    WUI_TK_MOTION_OFF = 2
} wui_tk_motion_preset;

/* Analytical damped harmonic oscillator parameters.
 * Zero-initialized {0} uses default critically damped snappy settings
 * (omega = 26.0 rad/s, zeta = 1.0, settle_epsilon = 0.25). */
typedef struct wui_tk_spring_desc {
    float omega;
    float zeta;
    float settle_epsilon;
} wui_tk_spring_desc;

/* 1D damped spring state. Zero-initialized {0} represents an uninitialized spring at 0. */
typedef struct wui_tk_spring_state {
    float position;
    float velocity;
    float target;
    uint8_t initialized;
    uint8_t reserved[3];
} wui_tk_spring_state;

/* Retargetable RGBA8 color transition that reverses smoothly from its live sampled value.
 * Zero-initialized {0} represents an uninitialized transition. */
typedef struct wui_tk_color_anim {
    wui_tk_color from;
    wui_tk_color to;
    uint32_t start_ms;
    uint16_t duration_ms;
    uint8_t easing;
    uint8_t initialized;
} wui_tk_color_anim;

/* Retargetable 1D scalar offset transition whose residual offset decays to zero at target.
 * Zero-initialized {0} represents an uninitialized transition. */
typedef struct wui_tk_scalar_anim {
    float offset_at_start;
    float target;
    uint32_t start_ms;
    uint16_t duration_ms;
    uint8_t easing;
    uint8_t initialized;
    uint8_t reserved[2];
} wui_tk_scalar_anim;

/* Evaluates easing at normalized time t clamped to [0, 1]. */
WUI_TK_EXPORT float wui_tk_easing_eval(wui_tk_easing easing, float t);

/* Returns the canonical lowercase ASCII name for preset (borrowed static storage). */
WUI_TK_EXPORT wui_tk_str wui_tk_motion_preset_name(wui_tk_motion_preset preset);

/* Parses name (trimmed, ASCII case-insensitive) into *out_preset.
 * Returns false and leaves *out_preset unchanged when name is unrecognized or out_preset is NULL. */
WUI_TK_EXPORT bool wui_tk_motion_preset_parse(wui_tk_str name, wui_tk_motion_preset *out_preset);

/* Selects snappy_ms, expressive_ms, or 0 for WUI_TK_MOTION_OFF. */
WUI_TK_EXPORT uint16_t wui_tk_motion_duration_ms(wui_tk_motion_preset preset,
                                                 uint16_t snappy_ms,
                                                 uint16_t expressive_ms);

/* Selects the easing curve for preset; uses WUI_TK_EASING_SPRING_BOUNCY only when
 * preset is WUI_TK_MOTION_EXPRESSIVE and allow_bounce is true. */
WUI_TK_EXPORT wui_tk_easing wui_tk_motion_easing(wui_tk_motion_preset preset, bool allow_bounce);

/* Returns spring parameters for preset (default snappy when preset is WUI_TK_MOTION_OFF). */
WUI_TK_EXPORT wui_tk_spring_desc wui_tk_spring_desc_for_preset(wui_tk_motion_preset preset,
                                                               bool allow_bounce);

/* Sets spring position and target to value, clears velocity, and marks state initialized. */
WUI_TK_EXPORT void wui_tk_spring_snap(wui_tk_spring_state *state, float value);

/* Updates spring target; snaps immediately when state was uninitialized. */
WUI_TK_EXPORT void wui_tk_spring_set_target(wui_tk_spring_state *state, float target);

/* Returns true when state is uninitialized or within settle_epsilon of target. */
WUI_TK_EXPORT bool wui_tk_spring_is_settled(const wui_tk_spring_state *state, float settle_epsilon);

/* Advances state analytically by dt_seconds under desc (NULL uses snappy defaults).
 * Supports underdamped (zeta < 1), critically damped (zeta == 1), and overdamped (zeta > 1).
 * Returns true while motion remains active, false once settled. */
WUI_TK_EXPORT bool wui_tk_spring_step(wui_tk_spring_state *state,
                                      const wui_tk_spring_desc *desc,
                                      float dt_seconds);

/* Advances state analytically by dt_seconds using preset; snaps immediately for WUI_TK_MOTION_OFF.
 * Returns true while motion remains active, false once settled. */
WUI_TK_EXPORT bool wui_tk_spring_step_preset(wui_tk_spring_state *state,
                                             wui_tk_motion_preset preset,
                                             bool allow_bounce,
                                             float dt_seconds,
                                             float settle_epsilon);

/* Samples the interpolated RGBA8 color at now_ms. */
WUI_TK_EXPORT wui_tk_color wui_tk_color_anim_sample(const wui_tk_color_anim *anim, uint32_t now_ms);

/* Retargets anim from its live color at now_ms to target over duration_ms.
 * Snaps immediately when anim was uninitialized or duration_ms is 0. */
WUI_TK_EXPORT void wui_tk_color_anim_retarget(wui_tk_color_anim *anim,
                                              wui_tk_color target,
                                              uint32_t now_ms,
                                              uint16_t duration_ms,
                                              wui_tk_easing easing);

/* Returns true while anim has remaining transition time past now_ms. */
WUI_TK_EXPORT bool wui_tk_color_anim_is_active(const wui_tk_color_anim *anim, uint32_t now_ms);

/* Samples the decaying residual offset at now_ms (0.0f once settled). */
WUI_TK_EXPORT float wui_tk_scalar_anim_sample_offset(const wui_tk_scalar_anim *anim, uint32_t now_ms);

/* Samples target + wui_tk_scalar_anim_sample_offset(anim, now_ms). */
WUI_TK_EXPORT float wui_tk_scalar_anim_sample(const wui_tk_scalar_anim *anim, uint32_t now_ms);

/* Retargets anim from its live value at now_ms to target over duration_ms. */
WUI_TK_EXPORT void wui_tk_scalar_anim_retarget(wui_tk_scalar_anim *anim,
                                               float target,
                                               uint32_t now_ms,
                                               uint16_t duration_ms,
                                               wui_tk_easing easing);

/* Returns true while anim has remaining transition time past now_ms. */
WUI_TK_EXPORT bool wui_tk_scalar_anim_is_active(const wui_tk_scalar_anim *anim, uint32_t now_ms);

/* Per-widget transition state stored across slice rebuilds.
 * Zero-initialized {0} represents an uninitialized widget animation slot. */
typedef struct wui_tk_widget_anim_state {
    wui_tk_color_anim fill;
    wui_tk_color_anim border;
    wui_tk_color_anim text;
    wui_tk_scalar_anim offset_x;
    wui_tk_scalar_anim offset_y;
    wui_tk_scalar_anim angle_deg;
    uint64_t last_touched_frame;
} wui_tk_widget_anim_state;

typedef struct wui_tk_anim_entry {
    wui_tk_id id;
    wui_tk_widget_anim_state state;
    uint8_t state_tag;
    uint8_t reserved[7];
} wui_tk_anim_entry;

/* Hash-table tracking per-widget transitions across immediate/retained rebuilds.
 * Zero-initialized {0} is valid for immediate use without init(). */
typedef struct wui_tk_anim_table {
    wui_tk_anim_entry *entries;
    size_t count;
    size_t tombstones;
    size_t cap;
    uint64_t frame_index;
    uint32_t now_ms;
    uint32_t latest_end_ms;
    wui_tk_motion_preset preset;
} wui_tk_anim_table;

/* Broadcast-style audio meter ballistics: fast attack, 20 dB/s falloff, 1.2 s peak hold.
 * Zero-initialized {0} represents silence at 0.0 linear amplitude. */
typedef struct wui_tk_meter_ballistics {
    float display_linear;
    float peak_hold_linear;
    float peak_hold_remaining_s;
    bool clipped;
} wui_tk_meter_ballistics;

/* Initializes table to empty state. Safe on zero-initialized structs. */
WUI_TK_EXPORT void wui_tk_anim_table_init(wui_tk_anim_table *table);

/* Releases internal hash storage owned by table and zeroes all fields. */
WUI_TK_EXPORT void wui_tk_anim_table_destroy(wui_tk_anim_table *table);

/* Clears tracked states without releasing backing table capacity. */
WUI_TK_EXPORT void wui_tk_anim_table_clear(wui_tk_anim_table *table);

/* Begins frame frame_index at now_ms under preset. */
WUI_TK_EXPORT void wui_tk_anim_table_begin_frame(
    wui_tk_anim_table *table,
    uint64_t frame_index,
    uint32_t now_ms,
    wui_tk_motion_preset preset);

/* Removes entries untouched for more than max_age_frames when tracked count exceeds 4096. */
WUI_TK_EXPORT void wui_tk_anim_table_prune_stale(
    wui_tk_anim_table *table,
    uint64_t max_age_frames);

/* Updates fill/border transitions for id and stamps inst transition fields cleanly. */
WUI_TK_EXPORT void wui_tk_anim_table_apply_box_colors(
    wui_tk_anim_table *table,
    wui_tk_id id,
    wui_tk_color fill_target,
    wui_tk_color border_target,
    uint16_t snappy_ms,
    uint16_t expressive_ms,
    wui_tk_easing easing,
    uint8_t texture_slot,
    struct wui_tk_instance *inst);

/* Updates sliding pill/indicator X/Y glide for id and stamps inst DeltaX/DeltaY fields. */
WUI_TK_EXPORT void wui_tk_anim_table_apply_spatial_glide(
    wui_tk_anim_table *table,
    wui_tk_id id,
    float target_x,
    float target_y,
    uint16_t snappy_ms,
    uint16_t expressive_ms,
    bool allow_bounce,
    uint8_t texture_slot,
    struct wui_tk_instance *inst);

/* Updates chevron/knob rotation in degrees for id and stamps AngleFromDeg2/AngleToDeg2. */
WUI_TK_EXPORT void wui_tk_anim_table_apply_rotation(
    wui_tk_anim_table *table,
    wui_tk_id id,
    float target_angle_deg,
    uint16_t snappy_ms,
    uint16_t expressive_ms,
    struct wui_tk_instance *inst);

/* Advances and returns the animated text color for widget id at current table time. */
WUI_TK_EXPORT wui_tk_color wui_tk_anim_table_animate_text_color(
    wui_tk_anim_table *table,
    wui_tk_id id,
    wui_tk_color target,
    uint16_t snappy_ms,
    uint16_t expressive_ms);

/* Returns true while any tracked transition finishes strictly after now_ms. */
WUI_TK_EXPORT bool wui_tk_anim_table_has_active_transitions(
    const wui_tk_anim_table *table,
    uint32_t now_ms);

/* Returns the latest transition completion timestamp in milliseconds. */
WUI_TK_EXPORT uint32_t wui_tk_anim_table_latest_end_ms(const wui_tk_anim_table *table);

/* Advances audio meter ballistics by dt_seconds with peak current_peak_linear. */
WUI_TK_EXPORT void wui_tk_meter_ballistics_update(
    wui_tk_meter_ballistics *meter,
    float current_peak_linear,
    float dt_seconds);

/* Clears the latched clip indicator on meter. */
WUI_TK_EXPORT void wui_tk_meter_ballistics_reset_clip(wui_tk_meter_ballistics *meter);

/* Returns true while meter display or peak-hold indicator is still settling toward current_peak_linear. */
WUI_TK_EXPORT bool wui_tk_meter_ballistics_is_animating(
    const wui_tk_meter_ballistics *meter,
    float current_peak_linear);

/* Scalar tween between from and to over [start_ms, start_ms + duration_ms].
 * Zero-initialized {0} represents a finished tween at 0.0f. */
typedef struct wui_tk_tween {
    float from;
    float to;
    uint64_t start_ms;
    uint32_t duration_ms;
    wui_tk_easing easing;
} wui_tk_tween;

/* Evaluates tween at now_ms and optionally writes whether it has finished. */
WUI_TK_EXPORT float wui_tk_tween_eval(wui_tk_tween t, uint64_t now_ms, bool *out_finished);

/* Retargetable 0..1 hover/focus progress transition.
 * Zero-initialized {0} represents settled value 0.0f. */
typedef struct wui_tk_hover_anim {
    uint64_t start_ms;
    float value;
    float from;
    float to;
} wui_tk_hover_anim;

/* Sets a new target for hover animation a starting at now_ms. */
WUI_TK_EXPORT void wui_tk_hover_anim_set_target(
    wui_tk_hover_anim *a,
    float target,
    uint64_t now_ms);

/* Advances hover animation a to now_ms over duration_ms using easing; returns true while active. */
WUI_TK_EXPORT bool wui_tk_hover_anim_tick(
    wui_tk_hover_anim *a,
    uint64_t now_ms,
    uint32_t duration_ms,
    wui_tk_easing easing);

/* Returns the current hover animation progress value (0.0f if a is NULL). */
WUI_TK_EXPORT float wui_tk_hover_anim_value(const wui_tk_hover_anim *a);

/* Expanding circular ripple animation clipped to widget bounds.
 * Zero-initialized {0} represents an inactive ripple. */
typedef struct wui_tk_ripple {
    wui_tk_vec2i origin;
    uint64_t start_ms;
    uint32_t duration_ms;
    int32_t max_radius;
    wui_tk_color color;
    bool active;
} wui_tk_ripple;

/* Starts a ripple expanding from click_pos to cover bounds over duration_ms. */
WUI_TK_EXPORT void wui_tk_ripple_start(
    wui_tk_ripple *r,
    wui_tk_rect2i bounds,
    wui_tk_vec2i click_pos,
    wui_tk_color color,
    uint64_t now_ms,
    uint32_t duration_ms);

/* Evaluates ripple at now_ms into out_radius and out_alpha; returns false once inactive or finished. */
WUI_TK_EXPORT bool wui_tk_ripple_eval(
    const wui_tk_ripple *r,
    uint64_t now_ms,
    int32_t *out_radius,
    uint8_t *out_alpha);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_ANIM_H */
