/* Damage of short text runs in a retained UI scene. */

#include "font/spi/scene_text.h"
#include "font/internal/session.h"

#include <stdlib.h>
#include <string.h>

struct previous_run {
    uint64_t hash;
    uint64_t paint_key;
    uint64_t font_key;
    uint32_t color;
    uint32_t count;
    wui_tk_vec2i origin;
    wui_tk_rect2i clip;
    wui_tk_font_run_glyph glyphs[128];
};

/* The approximate history selects candidates. Only an exact match with
 * the tracker's previous operation can narrow damage. */
struct wui_tk_text_damage_cache {
    uint64_t history[512];
    struct previous_run runs[4];
    unsigned next;
};

static wui_tk_rect2i glyph_bounds(
    wui_tk_vec2i origin, wui_tk_rect2i clip, const wui_tk_font_run_glyph *glyphs, uint32_t count) {
    int64_t x0 = INT64_MAX, y0 = INT64_MAX;
    int64_t x1 = INT64_MIN, y1 = INT64_MIN;
    for (uint32_t i = 0; i < count; ++i) {
        const wui_tk_font_run_glyph *g = &glyphs[i];
        int64_t x = (int64_t)origin.x + g->x, y = (int64_t)origin.y + g->y;
        if (x < x0) x0 = x;
        if (y < y0) y0 = y;
        if (x + g->width > x1) x1 = x + g->width;
        if (y + g->height > y1) y1 = y + g->height;
    }
    if (x0 < clip.x) x0 = clip.x;
    if (y0 < clip.y) y0 = clip.y;
    if (x1 > (int64_t)clip.x + clip.width) x1 = (int64_t)clip.x + clip.width;
    if (y1 > (int64_t)clip.y + clip.height) y1 = (int64_t)clip.y + clip.height;
    if (x0 >= x1 || y0 >= y1 || x0 > INT32_MAX || y0 > INT32_MAX) {
        return (wui_tk_rect2i){0};
    }
    return wui_tk_rect2i_make((int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0));
}

/* An atlas rectangle identifies its bitmap within the epoch. A glyph can
 * survive a width change when it fits inside both right edges. */
static bool same_glyph(
    const wui_tk_font_run_glyph *a, const wui_tk_font_run_glyph *b, int64_t right) {
    return (int64_t)a->x + a->width <= right && !memcmp(a, b, sizeof(*a));
}

static void record_change(
    wui_tk_font_session *fonts, wui_tk_scene *scene, uint32_t run,
    uint32_t index, uint64_t previous_hash) {
    const wui_tk_scene_op *op = &scene->ops[index];
    wui_tk_scene_text_run_info info;
    wui_tk_font_text_run_layout layout;
    if (!wui_tk_scene_text_run_get(scene, op, &info) ||
        wui_tk_font_shape_scene_text(fonts, &info, &layout) != WUI_TK_OK || layout.dropped_count) {
        return;
    }
    struct wui_tk_text_damage_cache *cache = fonts->text_damage;
    struct previous_run *old = NULL;
    const unsigned slots = sizeof(cache->runs) / sizeof(cache->runs[0]);
    for (unsigned i = 0; i < slots; ++i) {
        if (cache->runs[i].hash == previous_hash && cache->runs[i].font_key == layout.cache_key) {
            old = &cache->runs[i];
            break;
        }
    }
    const wui_tk_scene_op_key *key = &scene->op_keys[index];
    const uint32_t color = wui_tk_color_to_argb32(info.color);
    const wui_tk_font_run_glyph *glyphs = layout.glyphs;
    if (old && old->paint_key == scene->text_runs[run].paint_key && old->color == color &&
        old->origin.x == op->bounds_px.x && old->origin.y == op->bounds_px.y) {
        uint32_t start = 0, end = layout.glyph_count, old_end = old->count;
        if (old->clip.x == key->ink.x && old->clip.y == key->ink.y &&
            old->clip.height == key->ink.height) {
            int64_t right = old->clip.width == key->ink.width ? INT64_MAX :
                (int64_t)key->ink.x + wui_tk_min_i32(old->clip.width, key->ink.width) - old->origin.x;
            while (start < end && start < old_end &&
                   same_glyph(&glyphs[start], &old->glyphs[start], right)) {
                ++start;
            }
            while (end > start && old_end > start &&
                   same_glyph(&glyphs[end - 1], &old->glyphs[old_end - 1], right)) {
                --end;
                --old_end;
            }
        }
        wui_tk_rect2i a = glyph_bounds(old->origin, old->clip, old->glyphs + start, old_end - start);
        wui_tk_rect2i b = glyph_bounds(old->origin, key->ink, glyphs ? glyphs + start : NULL,
                                        end - start);
        wui_tk_rect2i change = wui_tk_rect2i_union(a, b);
        if (change.width < INT32_MAX && change.height < INT32_MAX) {
            scene->text_runs[run].change_from = previous_hash;
            scene->text_runs[run].change = change;
        }
    }
    if (layout.glyph_count > sizeof(cache->runs[0].glyphs) / sizeof(*glyphs)) {
        return;
    }
    if (!old) old = &cache->runs[cache->next++ % slots];
    old->hash = key->hash;
    old->paint_key = scene->text_runs[run].paint_key;
    old->font_key = layout.cache_key;
    old->color = color;
    old->origin = wui_tk_vec2i_make(op->bounds_px.x, op->bounds_px.y);
    old->clip = key->ink;
    old->count = layout.glyph_count;
    if (old->count) {
        memcpy(old->glyphs, glyphs, old->count * sizeof(*glyphs));
    }
}

void wui_tk_font_prepare_text_damage(wui_tk_font_session *fonts, wui_tk_scene *scene) {
    if (scene->op_count != scene->op_key_count || !scene->text_run_count) {
        return;
    }
    struct wui_tk_text_damage_cache *cache = fonts->text_damage;
    if (!cache) {
        cache = calloc(1, sizeof(*cache));
        if (!cache) return;
        fonts->text_damage = cache;
    }
    uint32_t count = scene->text_run_count;
    const uint32_t capacity = sizeof(cache->history) / sizeof(cache->history[0]);
    if (count > capacity) count = capacity;
    unsigned budget = sizeof(cache->runs) / sizeof(cache->runs[0]);
    for (uint32_t run = 0; run < count; ++run) {
        uint32_t index = scene->text_runs[run].op_index;
        const wui_tk_scene_op_key *key = &scene->op_keys[index];
        uint64_t previous = cache->history[run];
        if (previous == key->hash) continue;
        cache->history[run] = key->hash;
        if (budget && previous && scene->ops[index].data_count <= WUI_TK_RUN_CACHE_MAX_KEY_LEN &&
            !wui_tk_rect2i_is_empty(key->ink)) {
            --budget;
            record_change(fonts, scene, run, index, previous);
        }
    }
}
