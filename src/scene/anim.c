/* Easing curves, retargetable transitions, and analytical damped harmonic springs. */

#include "wui_tk/anim.h"

#include <math.h>

static float clamp_f(float v, float lo, float hi) {
    if (!(v > lo)) {
        return lo;
    }
    if (v >= hi) {
        return hi;
    }
    return v;
}

/* Preserves target RGB channels when fading from or to zero alpha so straight-alpha
 * interpolation never flashes black mid-transition. */
static wui_tk_color match_transparent_rgb(wui_tk_color candidate, wui_tk_color reference) {
    if (candidate.a == 0u && reference.a != 0u) {
        return wui_tk_rgba(reference.r, reference.g, reference.b, 0u);
    }
    return candidate;
}

static wui_tk_spring_desc normalize_spring_desc(const wui_tk_spring_desc *desc) {
    wui_tk_spring_desc d;
    d.omega = (desc && desc->omega > 0.0f) ? desc->omega : 26.0f;
    d.zeta = (desc && desc->zeta > 0.0f) ? desc->zeta : 1.0f;
    d.settle_epsilon = (desc && desc->settle_epsilon > 0.0f) ? desc->settle_epsilon : 0.25f;
    return d;
}

float wui_tk_easing_eval(wui_tk_easing easing, float t) {
    float u = clamp_f(t, 0.0f, 1.0f);
    if (u <= 0.0f) {
        return 0.0f;
    }
    if (u >= 1.0f) {
        return 1.0f;
    }

    switch (easing) {
        case WUI_TK_EASING_LINEAR:
            return u;
        case WUI_TK_EASING_EASE_OUT_CUBIC: {
            float inv = 1.0f - u;
            return 1.0f - inv * inv * inv;
        }
        case WUI_TK_EASING_EASE_IN_OUT: {
            if (u < 0.5f) {
                return 4.0f * u * u * u;
            }
            float k = -2.0f * u + 2.0f;
            return 1.0f - (k * k * k) * 0.5f;
        }
        case WUI_TK_EASING_SPRING_SNAPPY: {
            float raw = 1.0f - (1.0f + 6.0f * u) * expf(-6.0f * u);
            float norm = 1.0f - 7.0f * expf(-6.0f);
            return raw / norm;
        }
        case WUI_TK_EASING_SPRING_BOUNCY: {
            float raw = 1.0f - expf(-5.0f * u) * (cosf(7.0f * u) + (5.0f / 7.0f) * sinf(7.0f * u));
            float norm = 1.0f - expf(-5.0f) * (cosf(7.0f) + (5.0f / 7.0f) * sinf(7.0f));
            return raw / norm;
        }
    }
    return u;
}

wui_tk_str wui_tk_motion_preset_name(wui_tk_motion_preset preset) {
    switch (preset) {
        case WUI_TK_MOTION_SNAPPY:
            return WUI_TK_LIT("snappy");
        case WUI_TK_MOTION_EXPRESSIVE:
            return WUI_TK_LIT("expressive");
        case WUI_TK_MOTION_OFF:
            return WUI_TK_LIT("off");
    }
    return WUI_TK_LIT("snappy");
}

bool wui_tk_motion_preset_parse(wui_tk_str name, wui_tk_motion_preset *out_preset) {
    if (!out_preset) {
        return false;
    }
    wui_tk_str trimmed = wui_tk_str_trim(name);
    if (wui_tk_str_eq_ignore_case(trimmed, WUI_TK_LIT("snappy"))) {
        *out_preset = WUI_TK_MOTION_SNAPPY;
        return true;
    }
    if (wui_tk_str_eq_ignore_case(trimmed, WUI_TK_LIT("expressive"))) {
        *out_preset = WUI_TK_MOTION_EXPRESSIVE;
        return true;
    }
    if (wui_tk_str_eq_ignore_case(trimmed, WUI_TK_LIT("off"))) {
        *out_preset = WUI_TK_MOTION_OFF;
        return true;
    }
    return false;
}

uint16_t wui_tk_motion_duration_ms(wui_tk_motion_preset preset,
                                     uint16_t snappy_ms,
                                     uint16_t expressive_ms) {
    switch (preset) {
        case WUI_TK_MOTION_SNAPPY:
            return snappy_ms;
        case WUI_TK_MOTION_EXPRESSIVE:
            return expressive_ms;
        case WUI_TK_MOTION_OFF:
            return 0u;
    }
    return 0u;
}

wui_tk_easing wui_tk_motion_easing(wui_tk_motion_preset preset, bool allow_bounce) {
    switch (preset) {
        case WUI_TK_MOTION_SNAPPY:
            return WUI_TK_EASING_SPRING_SNAPPY;
        case WUI_TK_MOTION_EXPRESSIVE:
            return allow_bounce ? WUI_TK_EASING_SPRING_BOUNCY : WUI_TK_EASING_SPRING_SNAPPY;
        case WUI_TK_MOTION_OFF:
            return WUI_TK_EASING_LINEAR;
    }
    return WUI_TK_EASING_LINEAR;
}

wui_tk_spring_desc wui_tk_spring_desc_for_preset(wui_tk_motion_preset preset, bool allow_bounce) {
    wui_tk_spring_desc d;
    d.settle_epsilon = 0.25f;
    if (preset == WUI_TK_MOTION_EXPRESSIVE) {
        d.omega = 20.0f;
        d.zeta = allow_bounce ? 0.72f : 0.95f;
    } else {
        d.omega = 26.0f;
        d.zeta = 1.0f;
    }
    return d;
}

void wui_tk_spring_snap(wui_tk_spring_state *state, float value) {
    if (!state) {
        return;
    }
    state->position = value;
    state->velocity = 0.0f;
    state->target = value;
    state->initialized = 1u;
}

void wui_tk_spring_set_target(wui_tk_spring_state *state, float target) {
    if (!state) {
        return;
    }
    if (!state->initialized) {
        wui_tk_spring_snap(state, target);
        return;
    }
    state->target = target;
}

bool wui_tk_spring_is_settled(const wui_tk_spring_state *state, float settle_epsilon) {
    if (!state || !state->initialized) {
        return true;
    }
    float eps = settle_epsilon > 0.0f ? settle_epsilon : 0.25f;
    return fabsf(state->position - state->target) <= eps &&
           fabsf(state->velocity) <= eps * 4.0f;
}

bool wui_tk_spring_step(wui_tk_spring_state *state,
                        const wui_tk_spring_desc *desc,
                        float dt_seconds) {
    if (!state) {
        return false;
    }
    wui_tk_spring_desc d = normalize_spring_desc(desc);
    if (!state->initialized) {
        wui_tk_spring_snap(state, state->target);
        return false;
    }
    if (wui_tk_spring_is_settled(state, d.settle_epsilon)) {
        state->position = state->target;
        state->velocity = 0.0f;
        return false;
    }

    float dt = clamp_f(dt_seconds, 0.0f, 0.25f);
    if (dt <= 0.0f) {
        return true;
    }

    float x0 = state->position - state->target;
    float v0 = state->velocity;
    float omega = d.omega;
    float zeta = d.zeta;
    float next_x = 0.0f;
    float next_v = 0.0f;

    if (fabsf(zeta - 1.0f) < 1e-4f) {
        float decay = expf(-omega * dt);
        float c2 = v0 + omega * x0;
        next_x = (x0 + c2 * dt) * decay;
        next_v = (v0 - c2 * omega * dt) * decay;
    } else if (zeta < 1.0f) {
        float omega_d = omega * sqrtf(1.0f - zeta * zeta);
        float decay = expf(-zeta * omega * dt);
        float c1 = x0;
        float c2 = (v0 + zeta * omega * x0) / omega_d;
        float cos_term = cosf(omega_d * dt);
        float sin_term = sinf(omega_d * dt);
        next_x = decay * (c1 * cos_term + c2 * sin_term);
        next_v = decay * ((c2 * omega_d - zeta * omega * c1) * cos_term -
                          (c1 * omega_d + zeta * omega * c2) * sin_term);
    } else {
        float gamma = omega * sqrtf(zeta * zeta - 1.0f);
        float r1 = -zeta * omega + gamma;
        float r2 = -zeta * omega - gamma;
        float c1 = (v0 - r2 * x0) / (r1 - r2);
        float c2 = x0 - c1;
        float e1 = expf(r1 * dt);
        float e2 = expf(r2 * dt);
        next_x = c1 * e1 + c2 * e2;
        next_v = c1 * r1 * e1 + c2 * r2 * e2;
    }

    state->position = state->target + next_x;
    state->velocity = next_v;
    if (wui_tk_spring_is_settled(state, d.settle_epsilon)) {
        state->position = state->target;
        state->velocity = 0.0f;
        return false;
    }
    return true;
}

bool wui_tk_spring_step_preset(wui_tk_spring_state *state,
                               wui_tk_motion_preset preset,
                               bool allow_bounce,
                               float dt_seconds,
                               float settle_epsilon) {
    if (!state) {
        return false;
    }
    if (!state->initialized || preset == WUI_TK_MOTION_OFF) {
        wui_tk_spring_snap(state, state->target);
        return false;
    }
    wui_tk_spring_desc d = wui_tk_spring_desc_for_preset(preset, allow_bounce);
    if (settle_epsilon > 0.0f) {
        d.settle_epsilon = settle_epsilon;
    }
    return wui_tk_spring_step(state, &d, dt_seconds);
}

wui_tk_color wui_tk_color_anim_sample(const wui_tk_color_anim *anim, uint32_t now_ms) {
    if (!anim) {
        return wui_tk_rgba(0, 0, 0, 0);
    }
    if (!anim->initialized || anim->duration_ms == 0u ||
        wui_tk_color_eq(anim->from, anim->to)) {
        return anim->to;
    }
    int32_t signed_elapsed = (int32_t)(now_ms - anim->start_ms);
    if (signed_elapsed <= 0) {
        return anim->from;
    }
    uint32_t elapsed = (uint32_t)signed_elapsed;
    if (elapsed >= (uint32_t)anim->duration_ms) {
        return anim->to;
    }
    float u = (float)elapsed / (float)anim->duration_ms;
    return wui_tk_color_lerp(anim->from, anim->to,
                             wui_tk_easing_eval((wui_tk_easing)anim->easing, u));
}

void wui_tk_color_anim_retarget(wui_tk_color_anim *anim,
                                wui_tk_color target,
                                uint32_t now_ms,
                                uint16_t duration_ms,
                                wui_tk_easing easing) {
    if (!anim) {
        return;
    }
    if (!anim->initialized || duration_ms == 0u) {
        anim->from = target;
        anim->to = target;
        anim->start_ms = now_ms;
        anim->duration_ms = 0u;
        anim->easing = (uint8_t)easing;
        anim->initialized = 1u;
        return;
    }
    if (wui_tk_color_eq(target, anim->to)) {
        return;
    }
    wui_tk_color current = wui_tk_color_anim_sample(anim, now_ms);
    anim->from = match_transparent_rgb(current, target);
    anim->to = target;
    anim->start_ms = now_ms;
    anim->duration_ms = wui_tk_color_eq(current, target) ? 0u : duration_ms;
    anim->easing = (uint8_t)easing;
}

bool wui_tk_color_anim_is_active(const wui_tk_color_anim *anim, uint32_t now_ms) {
    if (!anim || !anim->initialized || anim->duration_ms == 0u ||
        wui_tk_color_eq(anim->from, anim->to)) {
        return false;
    }
    int32_t signed_elapsed = (int32_t)(now_ms - anim->start_ms);
    return signed_elapsed < (int32_t)anim->duration_ms;
}

float wui_tk_scalar_anim_sample_offset(const wui_tk_scalar_anim *anim, uint32_t now_ms) {
    if (!anim || !anim->initialized || anim->duration_ms == 0u ||
        fabsf(anim->offset_at_start) <= 1e-5f) {
        return 0.0f;
    }
    int32_t signed_elapsed = (int32_t)(now_ms - anim->start_ms);
    if (signed_elapsed <= 0) {
        return anim->offset_at_start;
    }
    uint32_t elapsed = (uint32_t)signed_elapsed;
    if (elapsed >= (uint32_t)anim->duration_ms) {
        return 0.0f;
    }
    float u = (float)elapsed / (float)anim->duration_ms;
    return anim->offset_at_start *
           (1.0f - wui_tk_easing_eval((wui_tk_easing)anim->easing, u));
}

float wui_tk_scalar_anim_sample(const wui_tk_scalar_anim *anim, uint32_t now_ms) {
    if (!anim) {
        return 0.0f;
    }
    return anim->target + wui_tk_scalar_anim_sample_offset(anim, now_ms);
}

void wui_tk_scalar_anim_retarget(wui_tk_scalar_anim *anim,
                                 float target,
                                 uint32_t now_ms,
                                 uint16_t duration_ms,
                                 wui_tk_easing easing) {
    if (!anim) {
        return;
    }
    if (!anim->initialized || duration_ms == 0u) {
        anim->offset_at_start = 0.0f;
        anim->target = target;
        anim->start_ms = now_ms;
        anim->duration_ms = 0u;
        anim->easing = (uint8_t)easing;
        anim->initialized = 1u;
        return;
    }
    if (fabsf(target - anim->target) <= 1e-4f) {
        return;
    }
    float current = wui_tk_scalar_anim_sample(anim, now_ms);
    float new_offset = current - target;
    anim->target = target;
    anim->start_ms = now_ms;
    anim->easing = (uint8_t)easing;
    if (fabsf(new_offset) <= 1e-4f) {
        anim->offset_at_start = 0.0f;
        anim->duration_ms = 0u;
    } else {
        anim->offset_at_start = new_offset;
        anim->duration_ms = duration_ms;
    }
}

bool wui_tk_scalar_anim_is_active(const wui_tk_scalar_anim *anim, uint32_t now_ms) {
    if (!anim || !anim->initialized || anim->duration_ms == 0u ||
        fabsf(anim->offset_at_start) <= 1e-4f) {
        return false;
    }
    int32_t signed_elapsed = (int32_t)(now_ms - anim->start_ms);
    return signed_elapsed < (int32_t)anim->duration_ms;
}
