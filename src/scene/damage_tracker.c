/* Incremental damage diff tracker across frames: scopes first, then the ops of changed scopes. */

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
        if (t->records[j].first_key >= 0 && t->records[j].key == key) {
            return j;
        }
        i = (i + 1u) & mask;
    }
}

static int32_t damage_find_record(wui_tk_damage_tracker *t, uint64_t key, int32_t hint) {
    if (hint >= 0 && hint < t->count && t->records[hint].first_key >= 0 &&
        t->records[hint].key == key) {
        return hint;
    }
    return damage_slot_find(t, key);
}

/* Copies the op keys of s, which every record then refers to. Returns false without memory. */
static bool damage_remember_ops(wui_tk_damage_tracker *t, const wui_tk_scene *s) {
    if (s->op_key_count > (uint32_t)INT32_MAX ||
        !WUI_TK_GROW_I32(t->op_keys, t->op_key_cap, (int32_t)s->op_key_count)) {
        return false;
    }
    if (s->op_key_count > 0u) {
        memcpy(t->op_keys, s->op_keys, (size_t)s->op_key_count * sizeof(*t->op_keys));
    }
    return true;
}

static WUI_TK_DT_COLD void damage_remember(wui_tk_damage_tracker *t, const wui_tk_scene *s) {
    if (s->scope_count > (uint32_t)(INT32_MAX / 2)) {
        wui_tk_damage_tracker_reset(t);
        return;
    }
    int32_t n = (int32_t)s->scope_count;
    if (!WUI_TK_GROW_I32(t->records, t->cap, n) ||
        !WUI_TK_GROW_I32(t->slots, t->slot_cap, n * 2) || !damage_remember_ops(t, s)) {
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
            .first_key = s->scopes[i].key_count ? s->scopes[i].first_key : 0,
            .key_count = s->scopes[i].key_count,
            .depth = s->scopes[i].depth,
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

/* Limits the scratch size of a diff. A larger scope damages its whole ink. */
#define DAMAGE_DIFF_MAX_OPS (1 << 20)

static bool damage_op_eq(const wui_tk_scene_op_key *a, const wui_tk_scene_op_key *b) {
    return a->hash == b->hash && wui_tk_rect2i_eq(a->ink, b->ink);
}

static void damage_gather_ops(const wui_tk_scene_op_key *keys, int32_t key, int32_t n, int32_t *ids) {
    if (key < 0) {
        /* The whole frame already has consecutive keys in paint order. */
        for (int32_t i = 0; i < n; i++) ids[i] = i;
        return;
    }
    for (int32_t i = 0; i < n; i++, key = keys[key].next) {
        ids[i] = key;
    }
}

/* Returns the slot of hash: its value is the first remaining old op with that hash, or -1. */
static uint32_t damage_op_slot(
    const int32_t *slots, uint32_t mask, const wui_tk_scene_op_key *keys, const int32_t *ids,
    uint64_t hash) {
    uint32_t s = damage_key_hash(hash) & mask;
    while (slots[s] >= 0 && keys[ids[slots[s]]].hash != hash) {
        s = (s + 1u) & mask;
    }
    return s;
}

/* A thin highlight can cross a tall column of changing text. Keep the
 * exposed end of the highlight separate so the column stays narrow. */
static bool damage_split_band(wui_tk_damage *out, wui_tk_rect2i ink) {
    if (out->count >= WUI_TK_DAMAGE_MAX_RECTS) return false;
    for (int32_t i = 0; i < out->count; ++i) {
        wui_tk_rect2i r = out->rects[i];
        if (r.width > ink.width / 2 || r.height / 4 < ink.height ||
            r.y > ink.y || (int64_t)r.y + r.height < (int64_t)ink.y + ink.height)
            continue;
        int64_t right = (int64_t)r.x + r.width;
        int64_t end = (int64_t)ink.x + ink.width;
        if (r.x <= ink.x && ink.x <= right && right < end && right <= INT32_MAX) {
            ink.x = (int32_t)right;
            ink.width = (int32_t)(end - right);
        } else if (ink.x < r.x && r.x <= end && end <= right) {
            ink.width = (int32_t)((int64_t)r.x - ink.x);
        } else {
            continue;
        }
        for (int32_t j = 0; j < out->count; ++j) {
            if (j != i && wui_tk_rect2i_overlaps(ink, out->rects[j])) return false;
        }
        out->rects[out->count++] = ink;
        return true;
    }
    return false;
}

/* A short gap between highlighted rows costs less to repaint than a
 * separate clip. Never bridge the gap into another dirty region, since
 * that would widen the entire column to the width of an intersecting row. */
static void damage_add_ink(wui_tk_damage *out, wui_tk_rect2i ink) {
    if (ink.height >= 10 && ink.width > 0) {
        for (int32_t i = out->count; i-- > 0;) {
            wui_tk_rect2i r = out->rects[i];
            int64_t gap = r.y < ink.y
                ? (int64_t)ink.y - r.y - r.height
                : (int64_t)r.y - ink.y - ink.height;
            if (gap <= 0 || gap > wui_tk_min_i32(r.height, ink.height) / 10) {
                continue;
            }
            wui_tk_rect2i u = wui_tk_rect2i_union(r, ink);
            int32_t w = wui_tk_min_i32(r.width, ink.width);
            if (u.width == INT32_MAX || u.height == INT32_MAX || u.width - w > w / 3) {
                continue;
            }
            int32_t j = 0;
            while (j < out->count && (j == i || !wui_tk_rect2i_touches(u, out->rects[j]))) {
                ++j;
            }
            if (j == out->count) {
                out->rects[i] = u;
                return;
            }
        }
    }
    wui_tk_damage_add(out, ink);
}

/* Most edits replace just a few operations in place. Check for a short
 * list of replacements before allocating scratch space for a sequence diff. */
static bool damage_replacements(
    const wui_tk_damage_tracker *t, const wui_tk_damage_record *rec,
    const wui_tk_scene *scene, const wui_tk_scene_scope *sc, wui_tk_damage *out) {
    if (rec->key_count != sc->key_count || (uint32_t)rec->key_count > DAMAGE_DIFF_MAX_OPS) {
        return false;
    }
    struct { int32_t before, after; } pair[8];
    size_t n = 0;
    int32_t old = rec->first_key, now = sc->first_key;
    for (int32_t k = 0; k < rec->key_count; ++k) {
        const wui_tk_scene_op_key *a = &t->op_keys[old];
        const wui_tk_scene_op_key *b = &scene->op_keys[now];
        if (!damage_op_eq(a, b)) {
            if (n == sizeof(pair) / sizeof(pair[0])) return false;
            /* A matching neighbor indicates a shift. The sequence diff can
             * preserve it even when the overall operation count is stable. */
            for (size_t j = 0; j < n; ++j) {
                if (a->hash == scene->op_keys[pair[j].after].hash ||
                    b->hash == t->op_keys[pair[j].before].hash) {
                    return false;
                }
            }
            pair[n].before = old;
            pair[n].after = now;
            ++n;
        }
        old = a->next;
        now = b->next;
    }
    for (size_t k = 0; k < n; ++k) {
        const wui_tk_scene_op_key *a = &t->op_keys[pair[k].before];
        uint32_t index = (uint32_t)pair[k].after;
        if (scene->op_count == scene->op_key_count && scene->ops && a->hash &&
            scene->ops[index].kind == WUI_TK_OP_TEXT_RUN &&
            (scene->ops[index].flags & WUI_TK_OP_FLAG_PIXEL_COORDS) &&
            scene->ops[index].text_change_from == a->hash) {
            damage_add_ink(out, scene->ops[index].text_change);
            continue;
        }
        damage_add_ink(out, a->ink);
        if (!wui_tk_rect2i_eq(a->ink, scene->op_keys[index].ink)) {
            damage_add_ink(out, scene->op_keys[index].ink);
        }
    }
    return true;
}

/* Add thin horizontal regions after the columns that cross them.
 * Their extent is often much wider than the content moving below. */
static inline void damage_queue_ink(wui_tk_damage *out, wui_tk_damage *bands,
                                    wui_tk_rect2i ink) {
    if (ink.width >= 256 && ink.width / 16 >= ink.height && ink.height > 0) {
        wui_tk_damage_add(bands, ink);
    } else {
        damage_add_ink(out, ink);
    }
}

/* Within a stable tree each scope can compare its own operations. When
 * a child appears or disappears, a parent's operations can cross surviving
 * children, so compare both complete paint sequences in that case. */
static WUI_TK_DT_COLD void damage_diff_ops(
    wui_tk_damage_tracker *t, const wui_tk_damage_record *rec,
    const wui_tk_scene *scene, const wui_tk_scene_scope *sc, struct wui_tk_damage *out) {
    if (rec && damage_replacements(t, rec, scene, sc, out)) {
        return;
    }
    const wui_tk_scene_op_key *was = t->op_keys;
    const wui_tk_scene_op_key *now = scene->op_keys;
    int32_t m = 0, n = 0;
    if (rec) {
        m = rec->key_count;
        n = sc->key_count;
    } else {
        for (int32_t i = 0; i < t->count; ++i) {
            m += t->records[i].key_count;
        }
        n = (int32_t)scene->op_key_count;
    }
    if ((rec && m <= 1 && n <= 1) || m < 0 || n < 0 ||
        m > DAMAGE_DIFF_MAX_OPS || n > DAMAGE_DIFF_MAX_OPS ||
        !WUI_TK_GROW_I32(t->scratch, t->scratch_cap, 6 * m + 4 * n + 4)) {
        if (!rec) {
            wui_tk_damage_add_all(out);
        } else {
            /* Usually a single operation disappeared. Only a failed or
             * oversized diff needs the bounds of a longer list. */
            wui_tk_rect2i ink = {0};
            int32_t key = rec->first_key;
            for (int32_t i = 0; i < m; ++i) {
                ink = wui_tk_rect2i_union(ink, was[key].ink);
                key = was[key].next;
            }
            wui_tk_damage_add(out, ink);
            wui_tk_damage_add(out, sc->ink);
        }
        return;
    }
    int32_t *old_ids = t->scratch;
    int32_t *new_ids = old_ids + m;
    int32_t *match = new_ids + n;  /* Per new op: the equal old op, or -1. */
    int32_t *prev = match + n;     /* Per new op: the preceding op of its subsequence. */
    int32_t *tails = prev + n;     /* Per length: the last op of the best subsequence. */
    int32_t *next = tails + n;     /* Per old op: the next op with that hash, -1, or -2. */
    int32_t *slots = next + m;
    damage_gather_ops(was, rec ? rec->first_key : -1, m, old_ids);
    damage_gather_ops(now, sc ? sc->first_key : -1, n, new_ids);
    while (m > 0 && n > 0 && damage_op_eq(&was[old_ids[0]], &now[new_ids[0]])) {
        old_ids++;
        new_ids++;
        m--;
        n--;
    }
    while (m > 0 && n > 0 && damage_op_eq(&was[old_ids[m - 1]], &now[new_ids[n - 1]])) {
        m--;
        n--;
    }
    if (m <= 1 && n <= 1) {
        if (m) damage_add_ink(out, was[old_ids[0]].ink);
        if (n) damage_add_ink(out, now[new_ids[0]].ink);
        return;
    }

    /* Find a common subsequence of equal ops. They paint the same pixels
     * outside the ink of all other ops. */
    uint32_t cap = 4u;
    while (cap < 2u * (uint32_t)m) {
        cap *= 2u;
    }
    memset(slots, 0xFF, (size_t)cap * sizeof(*slots));
    for (int32_t i = m - 1; i >= 0; i--) {
        uint32_t s = damage_op_slot(slots, cap - 1u, was, old_ids, was[old_ids[i]].hash);
        next[i] = slots[s];
        slots[s] = i;
    }
    int32_t len = 0;
    for (int32_t j = 0; j < n; j++) {
        uint32_t s = damage_op_slot(slots, cap - 1u, was, old_ids, now[new_ids[j]].hash);
        int32_t i = slots[s];
        match[j] = -1;
        if (i < 0 || next[i] == -2) {
            continue;
        }
        if (next[i] >= 0) {
            slots[s] = next[i];
        } else {
            next[i] = -2; /* The slot must stay occupied for the probes of other hashes. */
        }
        if (!damage_op_eq(&was[old_ids[i]], &now[new_ids[j]])) {
            continue;
        }
        match[j] = i;
        int32_t lo = 0;
        for (int32_t hi = len; lo < hi;) {
            int32_t mid = lo + (hi - lo) / 2;
            if (match[tails[mid]] < i) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        prev[j] = lo > 0 ? tails[lo - 1] : -1;
        tails[lo] = j;
        len += lo == len;
    }

    wui_tk_damage bands;
    wui_tk_damage_reset(&bands);
    int32_t keep = len > 0 ? tails[len - 1] : -1;
    for (int32_t j = n - 1; j >= 0; j--) {
        if (j != keep) {
            damage_queue_ink(out, &bands, now[new_ids[j]].ink);
            continue;
        }
        while (--m > match[j]) {
            damage_queue_ink(out, &bands, was[old_ids[m]].ink);
        }
        keep = prev[j];
    }
    while (--m >= 0) {
        damage_queue_ink(out, &bands, was[old_ids[m]].ink);
    }
    for (int32_t i = 0; i < bands.count; ++i) {
        if (!damage_split_band(out, bands.rects[i])) {
            damage_add_ink(out, bands.rects[i]);
        }
    }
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
            bool same_parents = true;
            for (int32_t k = i; k < n; k++) {
                if (records[k].key != scopes[k].key) {
                    same_order = false;
                    break;
                }
                same_parents &= records[k].depth == scopes[k].depth;
            }
            if (same_order && !same_parents) {
                /* A scope moved out of its parent without leaving the preorder, so it can now
                 * paint on the other side of its former ancestors' ops. */
                wui_tk_damage_add_all(out);
                damage_remember(tracker, scene);
                return;
            }
            if (same_order) {
                /* Keys and indices are unchanged, so tracker->slots stays valid and records
                 * update in place without clearing or rebuilding the hash table. */
                for (; i < n; i++) {
                    if (records[i].hash != scopes[i].hash) {
                        damage_diff_ops(tracker, &records[i], scene, &scopes[i], out);
                        records[i].hash = scopes[i].hash;
                    }
                }
                /* A changed op count moves the keys of unchanged scopes as well. */
                for (i = 0; i < n; i++) {
                    records[i].first_key = scopes[i].key_count ? scopes[i].first_key : 0;
                    records[i].key_count = scopes[i].key_count;
                }
                if (!damage_remember_ops(tracker, scene)) {
                    wui_tk_damage_tracker_reset(tracker);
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
        /* The whole-scene diff walks the operations in paint order. It no
         * longer needs each scope's first index, so mark this match until
         * damage_remember() replaces the records. */
        tracker->records[j].first_key = -1;
    }
    damage_diff_ops(tracker, NULL, scene, NULL, out);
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
    free(tracker->op_keys);
    free(tracker->scratch);
    memset(tracker, 0, sizeof(*tracker));
}
