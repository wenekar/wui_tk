/* Easing curves, retargetable color/scalar transitions, and analytical damped springs. */

#ifndef WUI_TK_ANIM_H
#define WUI_TK_ANIM_H

#include "wui_tk/color.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Transition easing curves shared by CPU evaluation and GPU scene shaders. */
typedef enum wui_tk_easing {
    WUI_TK_EASING_LINEAR = 0,
    WUI_TK_EASING_EASE_OUT_CUBIC = 1,
    WUI_TK_EASING_EASE_IN_OUT = 2,
    WUI_TK_EASING_SPRING_SNAPPY = 3,
    WUI_TK_EASING_SPRING_BOUNCY = 4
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

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_ANIM_H */
