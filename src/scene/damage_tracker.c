/* Incremental scope-based damage diff tracker across frames. */

#include "wui_tk/scene.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static uint32_t damage_key_hash(uint64_t key) {
    key ^= key >> 33;
    key *= UINT64_C(0xff51afd7ed558ccd);
    key ^= key >> 33;
    return (uint32_t)key;
}

static int32_t damage_slot_find(const wui_tk_damage_tracker *t, uint64_t key) {
    if (!t->slot_cap) {
        return -1;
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

static void damage_slot_insert(wui_tk_damage_tracker *t, int32_t index) {
    uint32_t mask = (uint32_t)t->slot_cap - 1u;
    uint32_t i = damage_key_hash(t->records[index].key) & mask;
    while (t->slots[i]) {
        i = (i + 1u) & mask;
    }
    t->slots[i] = index + 1;
}

static int32_t damage_find_record(const wui_tk_damage_tracker *t, uint64_t key, int32_t hint) {
    if (hint < t->count && !t->records[hint].used && t->records[hint].key == key) {
        return hint;
    }
    return damage_slot_find(t, key);
}

static void damage_remember(wui_tk_damage_tracker *t, const wui_tk_scene *s) {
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
    /* An empty scene has no records. Skipping the clear keeps a tracker that
     * never saw a record from clearing an unallocated table. */
    if (t->count > 0) {
        memset(t->slots, 0, (size_t)t->slot_cap * sizeof(*t->slots));
    }
    for (int32_t i = 0; i < n; i++) {
        wui_tk_damage_record rec = {0};
        rec.key = s->scopes[i].key;
        rec.hash = s->scopes[i].hash;
        rec.ink = s->scopes[i].ink;
        t->records[i] = rec;
        damage_slot_insert(t, i);
    }
    t->valid = true;
}

void wui_tk_damage_track(
    wui_tk_damage_tracker *tracker,
    const wui_tk_scene *scene,
    struct wui_tk_damage *out) {
    if (!out) {
        return;
    }
    wui_tk_damage_reset(out);
    if (!tracker || !wui_tk_scene_is_valid(scene)) {
        wui_tk_damage_add_all(out);
        if (tracker) {
            wui_tk_damage_tracker_reset(tracker);
        }
        return;
    }
    if (!tracker->valid) {
        wui_tk_damage_add_all(out);
        damage_remember(tracker, scene);
        return;
    }
    if (scene->scope_count == (uint32_t)tracker->count) {
        int32_t n = tracker->count;
        bool same_order = true;
        for (int32_t i = 0; i < n; i++) {
            if (tracker->records[i].key != scene->scopes[i].key) {
                same_order = false;
                break;
            }
        }
        if (same_order) {
            /* Keys and indices are unchanged, so tracker->slots stays valid and records
             * update in place without clearing or rebuilding the hash table. */
            for (int32_t i = 0; i < n; i++) {
                const wui_tk_scene_scope *sc = &scene->scopes[i];
                wui_tk_damage_record *rec = &tracker->records[i];
                if (rec->hash != sc->hash) {
                    wui_tk_damage_add(out, rec->ink);
                    wui_tk_damage_add(out, sc->ink);
                    rec->hash = sc->hash;
                    rec->ink = sc->ink;
                }
            }
            return;
        }
    }
    int32_t last_match = -1;
    for (uint32_t i = 0u; i < scene->scope_count; i++) {
        const wui_tk_scene_scope *sc = &scene->scopes[i];
        int32_t j = damage_find_record(tracker, sc->key, (int32_t)i);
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
