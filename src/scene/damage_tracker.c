/* Incremental scope-based damage diff tracker across frames. */

#include "wui_tk/scene.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#  include <arm_neon.h>
#endif

#if defined(__GNUC__) || defined(__clang__)
#  define WUI_TK_DT_UNLIKELY(x) __builtin_expect(!!(x), 0)
#  define WUI_TK_DT_COLD __attribute__((noinline, cold))
#else
#  define WUI_TK_DT_UNLIKELY(x) (x)
#  define WUI_TK_DT_COLD
#endif

static uint32_t damage_key_hash(uint64_t key) {
    key ^= key >> 33;
    key *= UINT64_C(0xff51afd7ed558ccd);
    key ^= key >> 33;
    return (uint32_t)key;
}

static void damage_slot_insert(wui_tk_damage_tracker *t, int32_t index) {
    uint32_t mask = (uint32_t)t->slot_cap - 1u;
    uint32_t i = damage_key_hash(t->records[index].key) & mask;
    while (t->slots[i]) {
        i = (i + 1u) & mask;
    }
    t->slots[i] = index + 1;
}

/* Builds the open-addressed key lookup table lazily on the first non-sequential probe so
 * steady-state and in-order updates never pay memset + hash insertion overhead. */
static void damage_slots_build(wui_tk_damage_tracker *t) {
    if (t->slot_cap <= 0) {
        return;
    }
    memset(t->slots, 0, (size_t)t->slot_cap * sizeof(*t->slots));
    for (int32_t i = 0; i < t->count; i++) {
        damage_slot_insert(t, i);
    }
}

static int32_t damage_slot_find(wui_tk_damage_tracker *t, uint64_t key) {
    if (!t->count) {
        return -1;
    }
    if (t->slots[0] < 0) {
        damage_slots_build(t);
    }
    uint32_t mask = (uint32_t)t->slot_cap - 1u;
    uint32_t i = damage_key_hash(key) & mask;
    for (;;) {
        int32_t slot = t->slots[i];
        if (!slot) {
            return -1;
        }
        int32_t j = slot - 1;
        if (!t->records[j].used && t->records[j].key == key) {
            return j;
        }
        i = (i + 1u) & mask;
    }
}

static int32_t damage_find_record(wui_tk_damage_tracker *t, uint64_t key, int32_t hint) {
    if (hint >= 0 && hint < t->count && !t->records[hint].used && t->records[hint].key == key) {
        return hint;
    }
    return damage_slot_find(t, key);
}

static WUI_TK_DT_COLD void damage_remember(wui_tk_damage_tracker *t, const wui_tk_scene *s) {
    if (s->scope_count > (uint32_t)(INT32_MAX / 2)) {
        wui_tk_damage_tracker_reset(t);
        return;
    }
    int32_t n = (int32_t)s->scope_count;
    if (!WUI_TK_GROW_I32(t->records, t->cap, n) ||
        !WUI_TK_GROW_I32(t->slots, t->slot_cap, n * 2)) {
        wui_tk_damage_tracker_reset(t);
        return;
    }
    t->count = n;
    if (t->slot_cap > 0) {
        /* Sentinel marking slots unbuilt until damage_slot_find() actually needs them. */
        t->slots[0] = -1;
    }
    for (int32_t i = 0; i < n; i++) {
        t->records[i] = (wui_tk_damage_record){
            .key = s->scopes[i].key,
            .hash = s->scopes[i].hash,
            .ink = s->scopes[i].ink,
            .used = false,
        };
    }
    t->valid = true;
}

static WUI_TK_DT_COLD void damage_track_invalid(
    wui_tk_damage_tracker *tracker,
    struct wui_tk_damage *out) {
    wui_tk_damage_add_all(out);
    if (tracker) {
        wui_tk_damage_tracker_reset(tracker);
    }
}

static WUI_TK_DT_COLD void damage_track_first(
    wui_tk_damage_tracker *tracker,
    const wui_tk_scene *scene,
    struct wui_tk_damage *out) {
    wui_tk_damage_add_all(out);
    damage_remember(tracker, scene);
}

static WUI_TK_DT_COLD void damage_track_slow_diff(
    wui_tk_damage_tracker *tracker,
    const wui_tk_scene *scene,
    struct wui_tk_damage *out,
    int32_t start_hint) {
    if (start_hint >= 0 && scene->scope_count == (uint32_t)tracker->count) {
        int32_t n = tracker->count;
        const wui_tk_scene_scope *scopes = scene->scopes;
        wui_tk_damage_record *records = tracker->records;
        int32_t i = start_hint;
        for (; i < n; i++) {
            if (((records[i].key ^ scopes[i].key) | (records[i].hash ^ scopes[i].hash)) != 0u) {
                break;
            }
        }
        if (i == n) {
            return;
        }
        if (records[i].key == scopes[i].key) {
            /* Verify remaining keys match before mutating out and records in place so
             * the slow diff path never sees partial updates. */
            bool same_order = true;
            for (int32_t k = i + 1; k < n; k++) {
                if (records[k].key != scopes[k].key) {
                    same_order = false;
                    break;
                }
            }
            if (same_order) {
                /* Keys and indices are unchanged, so tracker->slots stays valid and records
                 * update in place without clearing or rebuilding the hash table. */
                for (; i < n; i++) {
                    if (records[i].hash != scopes[i].hash) {
                        if ((out->flags & WUI_TK_DAMAGE_ALL) == 0u) {
                            wui_tk_damage_add(out, records[i].ink);
                            wui_tk_damage_add(out, scopes[i].ink);
                        }
                        records[i].hash = scopes[i].hash;
                        records[i].ink = scopes[i].ink;
                    }
                }
                return;
            }
        }
    }
    int32_t last_match = -1;
    for (uint32_t i = 0u; i < scene->scope_count; i++) {
        const wui_tk_scene_scope *sc = &scene->scopes[i];
        int32_t j = damage_find_record(tracker, sc->key, last_match + 1);
        if (j < 0) {
            wui_tk_damage_add(out, sc->ink);
            continue;
        }
        if (j < last_match) {
            /* Existing scopes changed painter's order. A container can move
             * unchanged descendants in front of each other without painting
             * any ink itself. Insertions/removals alone keep this scan ordered. */
            wui_tk_damage_add_all(out);
            damage_remember(tracker, scene);
            return;
        }
        last_match = j;
        tracker->records[j].used = true;
        if (tracker->records[j].hash != sc->hash) {
            wui_tk_damage_add(out, tracker->records[j].ink);
            wui_tk_damage_add(out, sc->ink);
        }
    }
    for (int32_t j = 0; j < tracker->count; j++) {
        if (!tracker->records[j].used) {
            wui_tk_damage_add(out, tracker->records[j].ink);
        }
    }
    damage_remember(tracker, scene);
}

static WUI_TK_DT_COLD void damage_track_scan_large(
    wui_tk_damage_tracker *tracker,
    const wui_tk_scene *scene,
    struct wui_tk_damage *out,
    int32_t n) {
#if defined(__aarch64__)
    const uint8_t *rp = (const uint8_t *)tracker->records;
    const uint8_t *sp = (const uint8_t *)scene->scopes;
    const size_t rstride = sizeof(wui_tk_damage_record);
    const size_t sstride = sizeof(wui_tk_scene_scope);
#endif
    int32_t i = 0;
    while (i < n) {
        int32_t chunk_start = i;
        int32_t chunk_end = (n - i > 32) ? (i + 32) : n;
#if defined(__aarch64__)
        uint8x16_t d0 = vdupq_n_u8(0);
        uint8x16_t d1 = vdupq_n_u8(0);
        uint8x16_t d2 = vdupq_n_u8(0);
        uint8x16_t d3 = vdupq_n_u8(0);
        while (i + 4 <= chunk_end) {
            d0 = vorrq_u8(d0, veorq_u8(vld1q_u8(rp + 0u * rstride), vld1q_u8(sp + 0u * sstride)));
            d1 = vorrq_u8(d1, veorq_u8(vld1q_u8(rp + 1u * rstride), vld1q_u8(sp + 1u * sstride)));
            d2 = vorrq_u8(d2, veorq_u8(vld1q_u8(rp + 2u * rstride), vld1q_u8(sp + 2u * sstride)));
            d3 = vorrq_u8(d3, veorq_u8(vld1q_u8(rp + 3u * rstride), vld1q_u8(sp + 3u * sstride)));
            rp += 4u * rstride;
            sp += 4u * sstride;
            i += 4;
        }
#if defined(__clang__)
#  pragma clang loop unroll(disable)
#endif
        while (i < chunk_end) {
            d0 = vorrq_u8(d0, veorq_u8(vld1q_u8(rp), vld1q_u8(sp)));
            rp += rstride;
            sp += sstride;
            i++;
        }
        uint8x16_t acc = vorrq_u8(vorrq_u8(d0, d1), vorrq_u8(d2, d3));
        if (vmaxvq_u32(vreinterpretq_u32_u8(acc)) != 0u) {
            damage_track_slow_diff(tracker, scene, out, chunk_start);
            return;
        }
#else
        uint64_t diff = 0u;
        for (; i < chunk_end; i++) {
            diff |= (tracker->records[i].key ^ scene->scopes[i].key) |
                    (tracker->records[i].hash ^ scene->scopes[i].hash);
        }
        if (diff != 0u) {
            damage_track_slow_diff(tracker, scene, out, chunk_start);
            return;
        }
#endif
    }
}

WUI_TK_STATIC_ASSERT(offsetof(wui_tk_damage_record, key) == 0u &&
                     offsetof(wui_tk_damage_record, hash) == 8u,
                     "damage_record key/hash must occupy the first 16 bytes");
WUI_TK_STATIC_ASSERT(offsetof(wui_tk_scene_scope, key) == 0u &&
                     offsetof(wui_tk_scene_scope, hash) == 8u,
                     "scene_scope key/hash must occupy the first 16 bytes");

void wui_tk_damage_track(
    wui_tk_damage_tracker *tracker,
    const wui_tk_scene *scene,
    struct wui_tk_damage *out) {
    if (WUI_TK_DT_UNLIKELY(!out)) {
        return;
    }
    out->count = 0;
    out->flags = WUI_TK_DAMAGE_NONE;
    if (WUI_TK_DT_UNLIKELY(!tracker || !scene ||
                           (scene->overflow | scene->clip_depth | scene->xform_depth |
                            scene->pixel_clip_depth | (scene->scope_depth >> 1)) != 0u)) {
        damage_track_invalid(tracker, out);
        return;
    }
    if (WUI_TK_DT_UNLIKELY(!tracker->valid)) {
        damage_track_first(tracker, scene, out);
        return;
    }
    int32_t n = tracker->count;
    if (WUI_TK_DT_UNLIKELY(scene->scope_count != (uint32_t)n)) {
        damage_track_slow_diff(tracker, scene, out, -1);
        return;
    }
    if (WUI_TK_DT_UNLIKELY(n > 64)) {
        damage_track_scan_large(tracker, scene, out, n);
        return;
    }
#if defined(__aarch64__)
    const uint8_t *rp = (const uint8_t *)tracker->records;
    const uint8_t *sp = (const uint8_t *)scene->scopes;
    const size_t rstride = sizeof(wui_tk_damage_record);
    const size_t sstride = sizeof(wui_tk_scene_scope);
    uint8x16_t d0 = vdupq_n_u8(0);
    uint8x16_t d1 = vdupq_n_u8(0);
    uint8x16_t d2 = vdupq_n_u8(0);
    uint8x16_t d3 = vdupq_n_u8(0);
    int32_t rem = n;
    while (rem >= 4) {
        d0 = vorrq_u8(d0, veorq_u8(vld1q_u8(rp + 0u * rstride), vld1q_u8(sp + 0u * sstride)));
        d1 = vorrq_u8(d1, veorq_u8(vld1q_u8(rp + 1u * rstride), vld1q_u8(sp + 1u * sstride)));
        d2 = vorrq_u8(d2, veorq_u8(vld1q_u8(rp + 2u * rstride), vld1q_u8(sp + 2u * sstride)));
        d3 = vorrq_u8(d3, veorq_u8(vld1q_u8(rp + 3u * rstride), vld1q_u8(sp + 3u * sstride)));
        rp += 4u * rstride;
        sp += 4u * sstride;
        rem -= 4;
    }
#if defined(__clang__)
#  pragma clang loop unroll(disable)
#endif
    while (rem > 0) {
        d0 = vorrq_u8(d0, veorq_u8(vld1q_u8(rp), vld1q_u8(sp)));
        rp += rstride;
        sp += sstride;
        rem--;
    }
    uint8x16_t acc = vorrq_u8(vorrq_u8(d0, d1), vorrq_u8(d2, d3));
    if (WUI_TK_DT_UNLIKELY(vmaxvq_u32(vreinterpretq_u32_u8(acc)) != 0u)) {
        damage_track_slow_diff(tracker, scene, out, 0);
    }
#else
    uint64_t diff = 0u;
    for (int32_t i = 0; i < n; i++) {
        diff |= (tracker->records[i].key ^ scene->scopes[i].key) |
                (tracker->records[i].hash ^ scene->scopes[i].hash);
    }
    if (WUI_TK_DT_UNLIKELY(diff != 0u)) {
        damage_track_slow_diff(tracker, scene, out, 0);
    }
#endif
}

void wui_tk_damage_tracker_reset(wui_tk_damage_tracker *tracker) {
    if (tracker) {
        tracker->count = 0;
        tracker->valid = false;
    }
}

void wui_tk_damage_tracker_destroy(wui_tk_damage_tracker *tracker) {
    if (!tracker) {
        return;
    }
    free(tracker->records);
    free(tracker->slots);
    memset(tracker, 0, sizeof(*tracker));
}
