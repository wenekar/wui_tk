/* Easing curves, retargetable transitions, and analytical damped harmonic springs. */

#include "wui_tk/anim.h"
#include "wui_tk/scene.h"
#include "base/hash.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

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
        case WUI_TK_EASING_IN_QUAD:
            return u * u;
        case WUI_TK_EASING_OUT_QUAD:
            return u * (2.0f - u);
        case WUI_TK_EASING_IN_OUT_CUBIC: {
            if (u < 0.5f) {
                return 4.0f * u * u * u;
            }
            float k = 2.0f * u - 2.0f;
            return (u - 1.0f) * k * k + 1.0f;
        }
        case WUI_TK_EASING_OUT_EXPO:
            return u >= 1.0f ? 1.0f : 1.0f - exp2f(-10.0f * u);
        case WUI_TK_EASING_OUT_BACK: {
            float f = u - 1.0f;
            return 1.0f + 2.70158f * f * f * f + 1.70158f * f * f;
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

enum {
    WUI_TK_ANIM_SLOT_EMPTY = 0u,
    WUI_TK_ANIM_SLOT_USED = 1u,
    WUI_TK_ANIM_SLOT_TOMB = 2u
};

static int8_t anim_quantize_angle_deg2(float angle_deg) {
    float steps = roundf(angle_deg * 0.5f);
    if (steps < -128.0f) {
        steps = -128.0f;
    } else if (steps > 127.0f) {
        steps = 127.0f;
    }
    return (int8_t)steps;
}

static bool anim_end_after(uint32_t candidate_end_ms, uint32_t reference_ms) {
    return (int32_t)(candidate_end_ms - reference_ms) > 0;
}

static bool anim_table_rehash(wui_tk_anim_table *table, size_t new_cap) {
    wui_tk_anim_entry *next = (wui_tk_anim_entry *)calloc(new_cap, sizeof(*next));
    if (!next) {
        return false;
    }
    size_t mask = new_cap - 1u;
    size_t live = 0u;
    for (size_t i = 0u; i < table->cap; i++) {
        const wui_tk_anim_entry *old = &table->entries[i];
        if (old->state_tag != WUI_TK_ANIM_SLOT_USED) {
            continue;
        }
        size_t idx = (size_t)wui_tk_mix64(old->id) & mask;
        while (next[idx].state_tag == WUI_TK_ANIM_SLOT_USED) {
            idx = (idx + 1u) & mask;
        }
        next[idx] = *old;
        next[idx].state_tag = WUI_TK_ANIM_SLOT_USED;
        live++;
    }
    free(table->entries);
    table->entries = next;
    table->cap = new_cap;
    table->count = live;
    table->tombstones = 0u;
    return true;
}

static wui_tk_widget_anim_state *anim_table_touch(wui_tk_anim_table *table, wui_tk_id id) {
    if (!table || id == 0u) {
        return NULL;
    }
    if (table->cap == 0u) {
        if (!anim_table_rehash(table, 64u)) {
            return NULL;
        }
    } else if ((table->count + table->tombstones + 1u) * 10u >= table->cap * 7u) {
        size_t target_cap = (table->count * 2u >= table->cap) ? (table->cap * 2u) : table->cap;
        if (!anim_table_rehash(table, target_cap)) {
            return NULL;
        }
    }

    size_t mask = table->cap - 1u;
    size_t idx = (size_t)wui_tk_mix64(id) & mask;
    size_t first_tomb = SIZE_MAX;
    for (size_t probe = 0u; probe < table->cap; probe++) {
        wui_tk_anim_entry *e = &table->entries[idx];
        if (e->state_tag == WUI_TK_ANIM_SLOT_EMPTY) {
            size_t dst = (first_tomb != SIZE_MAX) ? first_tomb : idx;
            wui_tk_anim_entry *slot = &table->entries[dst];
            if (slot->state_tag == WUI_TK_ANIM_SLOT_TOMB) {
                table->tombstones--;
            }
            memset(slot, 0, sizeof(*slot));
            slot->id = id;
            slot->state_tag = WUI_TK_ANIM_SLOT_USED;
            slot->state.last_touched_frame = table->frame_index;
            table->count++;
            return &slot->state;
        }
        if (e->state_tag == WUI_TK_ANIM_SLOT_USED && e->id == id) {
            e->state.last_touched_frame = table->frame_index;
            return &e->state;
        }
        if (e->state_tag == WUI_TK_ANIM_SLOT_TOMB && first_tomb == SIZE_MAX) {
            first_tomb = idx;
        }
        idx = (idx + 1u) & mask;
    }
    return NULL;
}

void wui_tk_anim_table_init(wui_tk_anim_table *table) {
    if (!table) {
        return;
    }
    memset(table, 0, sizeof(*table));
}

void wui_tk_anim_table_destroy(wui_tk_anim_table *table) {
    if (!table) {
        return;
    }
    free(table->entries);
    memset(table, 0, sizeof(*table));
}

void wui_tk_anim_table_clear(wui_tk_anim_table *table) {
    if (!table) {
        return;
    }
    if (table->entries && table->cap > 0u) {
        memset(table->entries, 0, table->cap * sizeof(*table->entries));
    }
    table->count = 0u;
    table->tombstones = 0u;
    table->latest_end_ms = 0u;
}

void wui_tk_anim_table_begin_frame(
    wui_tk_anim_table *table,
    uint64_t frame_index,
    uint32_t now_ms,
    wui_tk_motion_preset preset) {
    if (!table) {
        return;
    }
    table->frame_index = frame_index;
    table->now_ms = now_ms;
    table->preset = preset;
    if (preset == WUI_TK_MOTION_OFF) {
        table->latest_end_ms = now_ms;
    }
}

void wui_tk_anim_table_prune_stale(wui_tk_anim_table *table, uint64_t max_age_frames) {
    if (!table || table->count <= 4096u || !table->entries) {
        return;
    }
    for (size_t i = 0u; i < table->cap; i++) {
        wui_tk_anim_entry *e = &table->entries[i];
        if (e->state_tag == WUI_TK_ANIM_SLOT_USED &&
            table->frame_index > e->state.last_touched_frame &&
            (table->frame_index - e->state.last_touched_frame) > max_age_frames) {
            e->state_tag = WUI_TK_ANIM_SLOT_TOMB;
            table->count--;
            table->tombstones++;
        }
    }
    if (table->tombstones * 4u >= table->cap) {
        size_t next_cap = 64u;
        while (next_cap < table->count * 2u) {
            next_cap *= 2u;
        }
        (void)anim_table_rehash(table, next_cap);
    }
}

void wui_tk_anim_table_apply_box_colors(
    wui_tk_anim_table *table,
    wui_tk_id id,
    wui_tk_color fill_target,
    wui_tk_color border_target,
    uint16_t snappy_ms,
    uint16_t expressive_ms,
    wui_tk_easing easing,
    uint8_t texture_slot,
    struct wui_tk_instance *inst) {
    if (!inst) {
        return;
    }
    inst->easing_and_texture = wui_tk_pack_easing_and_texture((uint8_t)easing, texture_slot);
    if (!table || id == 0u) {
        inst->fill_from = fill_target;
        inst->fill_to = fill_target;
        inst->border_from = border_target;
        inst->border_to = border_target;
        inst->anim_start_ms = table ? table->now_ms : 0u;
        inst->anim_duration_ms = 0u;
        return;
    }
    uint16_t duration_ms = wui_tk_motion_duration_ms(table->preset, snappy_ms, expressive_ms);
    wui_tk_widget_anim_state *state = anim_table_touch(table, id);
    if (!state) {
        inst->fill_from = fill_target;
        inst->fill_to = fill_target;
        inst->border_from = border_target;
        inst->border_to = border_target;
        inst->anim_start_ms = table->now_ms;
        inst->anim_duration_ms = 0u;
        return;
    }
    if (!state->fill.initialized || !state->border.initialized || duration_ms == 0u) {
        wui_tk_color_anim_retarget(&state->fill, fill_target, table->now_ms, 0u, easing);
        wui_tk_color_anim_retarget(&state->border, border_target, table->now_ms, 0u, easing);
    } else if (!wui_tk_color_eq(fill_target, state->fill.to) ||
               !wui_tk_color_eq(border_target, state->border.to)) {
        wui_tk_color cur_fill = wui_tk_color_anim_sample(&state->fill, table->now_ms);
        wui_tk_color cur_border = wui_tk_color_anim_sample(&state->border, table->now_ms);
        uint16_t sync_dur = (wui_tk_color_eq(cur_fill, fill_target) &&
                             wui_tk_color_eq(cur_border, border_target)) ? 0u : duration_ms;

        state->fill.from = match_transparent_rgb(cur_fill, fill_target);
        state->fill.to = fill_target;
        state->fill.start_ms = table->now_ms;
        state->fill.duration_ms = sync_dur;
        state->fill.easing = (uint8_t)easing;

        state->border.from = match_transparent_rgb(cur_border, border_target);
        state->border.to = border_target;
        state->border.start_ms = table->now_ms;
        state->border.duration_ms = sync_dur;
        state->border.easing = (uint8_t)easing;
    }

    if (wui_tk_color_anim_is_active(&state->fill, table->now_ms) ||
        wui_tk_color_anim_is_active(&state->border, table->now_ms)) {
        uint16_t dur = state->fill.duration_ms >= state->border.duration_ms
            ? state->fill.duration_ms : state->border.duration_ms;
        uint32_t start = state->fill.duration_ms >= state->border.duration_ms
            ? state->fill.start_ms : state->border.start_ms;
        inst->fill_from = state->fill.from;
        inst->fill_to = match_transparent_rgb(state->fill.to, state->fill.from);
        inst->border_from = state->border.from;
        inst->border_to = match_transparent_rgb(state->border.to, state->border.from);
        inst->anim_start_ms = start;
        inst->anim_duration_ms = dur;
        uint32_t end_ms = start + (uint32_t)dur;
        if (table->latest_end_ms == 0u || anim_end_after(end_ms, table->latest_end_ms)) {
            table->latest_end_ms = end_ms;
        }
    } else {
        inst->fill_from = state->fill.to;
        inst->fill_to = state->fill.to;
        inst->border_from = state->border.to;
        inst->border_to = state->border.to;
        inst->anim_start_ms = table->now_ms;
        inst->anim_duration_ms = 0u;
    }
}

void wui_tk_anim_table_apply_spatial_glide(
    wui_tk_anim_table *table,
    wui_tk_id id,
    float target_x,
    float target_y,
    uint16_t snappy_ms,
    uint16_t expressive_ms,
    bool allow_bounce,
    uint8_t texture_slot,
    struct wui_tk_instance *inst) {
    if (!inst) {
        return;
    }
    wui_tk_easing easing = table
        ? wui_tk_motion_easing(table->preset, allow_bounce)
        : WUI_TK_EASING_LINEAR;
    inst->easing_and_texture = wui_tk_pack_easing_and_texture((uint8_t)easing, texture_slot);
    inst->x = target_x;
    inst->y = target_y;

    if (!table || id == 0u) {
        inst->delta_x = 0.0f;
        inst->delta_y = 0.0f;
        return;
    }
    uint16_t duration_ms = wui_tk_motion_duration_ms(table->preset, snappy_ms, expressive_ms);
    wui_tk_widget_anim_state *state = anim_table_touch(table, id);
    if (!state) {
        inst->delta_x = 0.0f;
        inst->delta_y = 0.0f;
        return;
    }

    if (!state->offset_x.initialized || !state->offset_y.initialized || duration_ms == 0u) {
        wui_tk_scalar_anim_retarget(&state->offset_x, target_x, table->now_ms, 0u, easing);
        wui_tk_scalar_anim_retarget(&state->offset_y, target_y, table->now_ms, 0u, easing);
    } else if (fabsf(target_x - state->offset_x.target) > 1e-3f ||
               fabsf(target_y - state->offset_y.target) > 1e-3f) {
        float cur_x = wui_tk_scalar_anim_sample(&state->offset_x, table->now_ms);
        float cur_y = wui_tk_scalar_anim_sample(&state->offset_y, table->now_ms);
        float dx = cur_x - target_x;
        float dy = cur_y - target_y;
        bool moved = fabsf(dx) > 1e-3f || fabsf(dy) > 1e-3f;
        state->offset_x.offset_at_start = moved ? dx : 0.0f;
        state->offset_x.target = target_x;
        state->offset_x.start_ms = table->now_ms;
        state->offset_x.duration_ms = moved ? duration_ms : 0u;
        state->offset_x.easing = (uint8_t)easing;

        state->offset_y.offset_at_start = moved ? dy : 0.0f;
        state->offset_y.target = target_y;
        state->offset_y.start_ms = table->now_ms;
        state->offset_y.duration_ms = moved ? duration_ms : 0u;
        state->offset_y.easing = (uint8_t)easing;
    }

    if (wui_tk_scalar_anim_is_active(&state->offset_x, table->now_ms) ||
        wui_tk_scalar_anim_is_active(&state->offset_y, table->now_ms)) {
        uint16_t dur = state->offset_x.duration_ms >= state->offset_y.duration_ms
            ? state->offset_x.duration_ms : state->offset_y.duration_ms;
        inst->delta_x = state->offset_x.offset_at_start;
        inst->delta_y = state->offset_y.offset_at_start;
        inst->anim_start_ms = state->offset_x.start_ms;
        inst->anim_duration_ms = dur;
        uint32_t end_ms = inst->anim_start_ms + (uint32_t)dur;
        if (table->latest_end_ms == 0u || anim_end_after(end_ms, table->latest_end_ms)) {
            table->latest_end_ms = end_ms;
        }
    } else {
        inst->delta_x = 0.0f;
        inst->delta_y = 0.0f;
    }
}

void wui_tk_anim_table_apply_rotation(
    wui_tk_anim_table *table,
    wui_tk_id id,
    float target_angle_deg,
    uint16_t snappy_ms,
    uint16_t expressive_ms,
    struct wui_tk_instance *inst) {
    if (!inst) {
        return;
    }
    wui_tk_easing easing = table
        ? wui_tk_motion_easing(table->preset, true)
        : WUI_TK_EASING_LINEAR;
    uint8_t tex_slot = wui_tk_unpack_texture_slot(inst->easing_and_texture);
    inst->easing_and_texture = wui_tk_pack_easing_and_texture((uint8_t)easing, tex_slot);

    if (!table || id == 0u) {
        int8_t deg2 = anim_quantize_angle_deg2(target_angle_deg);
        inst->angle_from_deg2 = deg2;
        inst->angle_to_deg2 = deg2;
        return;
    }
    uint16_t duration_ms = wui_tk_motion_duration_ms(table->preset, snappy_ms, expressive_ms);
    wui_tk_widget_anim_state *state = anim_table_touch(table, id);
    if (!state) {
        int8_t deg2 = anim_quantize_angle_deg2(target_angle_deg);
        inst->angle_from_deg2 = deg2;
        inst->angle_to_deg2 = deg2;
        return;
    }
    wui_tk_scalar_anim_retarget(&state->angle_deg, target_angle_deg, table->now_ms, duration_ms, easing);
    if (wui_tk_scalar_anim_is_active(&state->angle_deg, table->now_ms)) {
        float from_deg = state->angle_deg.target + state->angle_deg.offset_at_start;
        inst->angle_from_deg2 = anim_quantize_angle_deg2(from_deg);
        inst->angle_to_deg2 = anim_quantize_angle_deg2(state->angle_deg.target);
        inst->anim_start_ms = state->angle_deg.start_ms;
        inst->anim_duration_ms = state->angle_deg.duration_ms;
        inst->easing_and_texture = wui_tk_pack_easing_and_texture(state->angle_deg.easing, tex_slot);
        uint32_t end_ms = inst->anim_start_ms + (uint32_t)inst->anim_duration_ms;
        if (table->latest_end_ms == 0u || anim_end_after(end_ms, table->latest_end_ms)) {
            table->latest_end_ms = end_ms;
        }
    } else {
        int8_t deg2 = anim_quantize_angle_deg2(target_angle_deg);
        inst->angle_from_deg2 = deg2;
        inst->angle_to_deg2 = deg2;
    }
}

wui_tk_color wui_tk_anim_table_animate_text_color(
    wui_tk_anim_table *table,
    wui_tk_id id,
    wui_tk_color target,
    uint16_t snappy_ms,
    uint16_t expressive_ms) {
    if (!table || id == 0u) {
        return target;
    }
    uint16_t duration_ms = wui_tk_motion_duration_ms(table->preset, snappy_ms, expressive_ms);
    wui_tk_widget_anim_state *state = anim_table_touch(table, id);
    if (!state) {
        return target;
    }
    wui_tk_color_anim_retarget(
        &state->text, target, table->now_ms, duration_ms, WUI_TK_EASING_EASE_OUT_CUBIC);
    if (wui_tk_color_anim_is_active(&state->text, table->now_ms)) {
        uint32_t end_ms = state->text.start_ms + (uint32_t)state->text.duration_ms;
        if (table->latest_end_ms == 0u || anim_end_after(end_ms, table->latest_end_ms)) {
            table->latest_end_ms = end_ms;
        }
    }
    return wui_tk_color_anim_sample(&state->text, table->now_ms);
}

bool wui_tk_anim_table_has_active_transitions(
    const wui_tk_anim_table *table,
    uint32_t now_ms) {
    if (!table || table->preset == WUI_TK_MOTION_OFF || table->latest_end_ms == 0u) {
        return false;
    }
    return anim_end_after(table->latest_end_ms, now_ms);
}

uint32_t wui_tk_anim_table_latest_end_ms(const wui_tk_anim_table *table) {
    return table ? table->latest_end_ms : 0u;
}

#define WUI_TK_METER_ATTACK_TAU_S 0.0015f
#define WUI_TK_METER_FALLOFF_NEPER_S 2.30258509f
#define WUI_TK_METER_PEAK_HOLD_S 1.2f
#define WUI_TK_METER_SILENCE_FLOOR 1e-4f

void wui_tk_meter_ballistics_update(
    wui_tk_meter_ballistics *meter,
    float current_peak_linear,
    float dt_seconds) {
    if (!meter) {
        return;
    }
    float peak = current_peak_linear > 0.0f ? current_peak_linear : 0.0f;
    if (peak >= 1.0f) {
        meter->clipped = true;
    }
    float dt = clamp_f(dt_seconds, 0.0f, 0.5f);
    if (peak > meter->display_linear) {
        float alpha = dt > 0.0f ? (1.0f - expf(-dt / WUI_TK_METER_ATTACK_TAU_S)) : 1.0f;
        meter->display_linear += (peak - meter->display_linear) * alpha;
        if (fabsf(peak - meter->display_linear) <= WUI_TK_METER_SILENCE_FLOOR) {
            meter->display_linear = peak;
        }
    } else {
        float decay = expf(-WUI_TK_METER_FALLOFF_NEPER_S * dt);
        float decayed = meter->display_linear * decay;
        meter->display_linear = peak > decayed ? peak : decayed;
        if (meter->display_linear < WUI_TK_METER_SILENCE_FLOOR &&
            peak < WUI_TK_METER_SILENCE_FLOOR) {
            meter->display_linear = 0.0f;
        }
    }

    if (peak >= meter->peak_hold_linear) {
        meter->peak_hold_linear = peak;
        meter->peak_hold_remaining_s =
            peak > WUI_TK_METER_SILENCE_FLOOR ? WUI_TK_METER_PEAK_HOLD_S : 0.0f;
    } else if (meter->peak_hold_remaining_s > 0.0f) {
        float next_hold = meter->peak_hold_remaining_s - dt;
        meter->peak_hold_remaining_s = next_hold > 0.0f ? next_hold : 0.0f;
    } else {
        float decay = expf(-WUI_TK_METER_FALLOFF_NEPER_S * dt);
        float decayed = meter->peak_hold_linear * decay;
        meter->peak_hold_linear = meter->display_linear > decayed ? meter->display_linear : decayed;
        if (meter->peak_hold_linear < WUI_TK_METER_SILENCE_FLOOR &&
            meter->display_linear == 0.0f) {
            meter->peak_hold_linear = 0.0f;
        }
    }
}

void wui_tk_meter_ballistics_reset_clip(wui_tk_meter_ballistics *meter) {
    if (meter) {
        meter->clipped = false;
    }
}

bool wui_tk_meter_ballistics_is_animating(
    const wui_tk_meter_ballistics *meter,
    float current_peak_linear) {
    if (!meter) {
        return false;
    }
    float target = current_peak_linear > 0.0f ? current_peak_linear : 0.0f;
    return fabsf(meter->display_linear - target) > WUI_TK_METER_SILENCE_FLOOR ||
           meter->peak_hold_linear > target + WUI_TK_METER_SILENCE_FLOOR ||
           meter->peak_hold_remaining_s > 0.0f;
}

float wui_tk_tween_eval(wui_tk_tween t, uint64_t now_ms, bool *out_finished) {
    if (t.duration_ms == 0u ||
        (now_ms >= t.start_ms && (now_ms - t.start_ms) >= (uint64_t)t.duration_ms)) {
        if (out_finished) {
            *out_finished = true;
        }
        return t.to;
    }
    if (now_ms <= t.start_ms) {
        if (out_finished) {
            *out_finished = false;
        }
        return t.from;
    }
    if (out_finished) {
        *out_finished = false;
    }
    float p = (float)(now_ms - t.start_ms) / (float)t.duration_ms;
    return t.from + (t.to - t.from) * wui_tk_easing_eval(t.easing, p);
}

void wui_tk_hover_anim_set_target(wui_tk_hover_anim *a, float target, uint64_t now_ms) {
    if (!a || !isfinite(target) || a->to == target) {
        return;
    }
    a->from = a->value;
    a->to = target;
    a->start_ms = now_ms;
}

bool wui_tk_hover_anim_tick(wui_tk_hover_anim *a,
                            uint64_t now_ms,
                            uint32_t duration_ms,
                            wui_tk_easing easing) {
    if (!a || a->value == a->to) {
        return false;
    }
    if (!a->start_ms || !duration_ms) {
        a->value = a->to;
        return false;
    }
    bool finished = false;
    wui_tk_tween t = {
        .from = a->from,
        .to = a->to,
        .start_ms = a->start_ms,
        .duration_ms = duration_ms,
        .easing = easing
    };
    a->value = wui_tk_tween_eval(t, now_ms, &finished);
    return !finished;
}

float wui_tk_hover_anim_value(const wui_tk_hover_anim *a) {
    return a ? a->value : 0.0f;
}

void wui_tk_ripple_start(wui_tk_ripple *r,
                         wui_tk_rect2i bounds,
                         wui_tk_vec2i click_pos,
                         wui_tk_color color,
                         uint64_t now_ms,
                         uint32_t duration_ms) {
    if (!r) {
        return;
    }
    r->origin = click_pos;
    r->start_ms = now_ms;
    r->duration_ms = duration_ms > 0u ? duration_ms : 300u;
    r->color = color;
    r->active = true;

    wui_tk_vec2i end = wui_tk_rect2i_end(bounds);
    int64_t dx1 = (int64_t)click_pos.x - bounds.x;
    int64_t dx2 = (int64_t)end.x - click_pos.x;
    int64_t dy1 = (int64_t)click_pos.y - bounds.y;
    int64_t dy2 = (int64_t)end.y - click_pos.y;
    double dx = (double)(dx1 > dx2 ? dx1 : dx2);
    double dy = (double)(dy1 > dy2 ? dy1 : dy2);
    double d2 = dx * dx + dy * dy;
    r->max_radius = d2 > 0.0 ? (int32_t)ceil(sqrt(d2)) + 4 : 4;
}

bool wui_tk_ripple_eval(const wui_tk_ripple *r,
                        uint64_t now_ms,
                        int32_t *out_radius,
                        uint8_t *out_alpha) {
    if (!r || !r->active) {
        return false;
    }
    if (now_ms < r->start_ms) {
        if (out_radius) {
            *out_radius = 0;
        }
        if (out_alpha) {
            *out_alpha = r->color.a;
        }
        return true;
    }
    if ((now_ms - r->start_ms) >= (uint64_t)r->duration_ms) {
        return false;
    }
    float p = (float)(now_ms - r->start_ms) / (float)r->duration_ms;
    float rad_p = wui_tk_easing_eval(WUI_TK_EASING_EASE_OUT_CUBIC, p);
    float alpha_p = 1.0f - wui_tk_easing_eval(WUI_TK_EASING_OUT_QUAD, p);
    if (out_radius) {
        *out_radius = (int32_t)((float)r->max_radius * rad_p);
    }
    if (out_alpha) {
        *out_alpha = (uint8_t)((float)r->color.a * alpha_p + 0.5f);
    }
    return true;
}
