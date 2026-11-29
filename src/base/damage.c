/* Bounded damage rectangle tracker adapted from wsap-framework. */

#include "wui_tk/damage.h"

#include <string.h>

static int64_t rect_area(wui_tk_rect2i r) {
    return (int64_t)r.width * (int64_t)r.height;
}

void wui_tk_damage_reset(wui_tk_damage *damage) {
    if (!damage) {
        return;
    }
    memset(damage, 0, sizeof(*damage));
}

void wui_tk_damage_add(wui_tk_damage *damage, wui_tk_rect2i rect) {
    if (!damage || (damage->flags & WUI_TK_DAMAGE_ALL) != 0u || wui_tk_rect2i_is_empty(rect)) {
        return;
    }
    if (damage->count < 0) {
        return;
    }
    if (damage->count > WUI_TK_DAMAGE_MAX_RECTS) {
        damage->count = WUI_TK_DAMAGE_MAX_RECTS;
    }

    for (;;) {
        bool merged;
        do {
            merged = false;
            for (int32_t i = 0; i < damage->count;) {
                if (wui_tk_rect2i_touches(damage->rects[i], rect)) {
                    rect = wui_tk_rect2i_union(damage->rects[i], rect);
                    damage->rects[i] = damage->rects[--damage->count];
                    merged = true;
                    continue;
                }
                i++;
            }
        } while (merged && damage->count > 0);

        if (damage->count < WUI_TK_DAMAGE_MAX_RECTS) {
            damage->rects[damage->count++] = rect;
            return;
        }

        int32_t best = 0;
        int64_t best_growth = INT64_MAX;
        for (int32_t i = 0; i < damage->count; i++) {
            wui_tk_rect2i u = wui_tk_rect2i_union(damage->rects[i], rect);
            int64_t growth = rect_area(u) - rect_area(damage->rects[i]);
            if (growth < best_growth) {
                best_growth = growth;
                best = i;
            }
        }
        rect = wui_tk_rect2i_union(damage->rects[best], rect);
        damage->rects[best] = damage->rects[--damage->count];
    }
}

void wui_tk_damage_add_all(wui_tk_damage *damage) {
    if (!damage) {
        return;
    }
    damage->flags |= WUI_TK_DAMAGE_ALL;
}

bool wui_tk_damage_is_empty(const wui_tk_damage *damage) {
    if (!damage) {
        return true;
    }
    return (damage->flags & WUI_TK_DAMAGE_ALL) == 0u && damage->count <= 0;
}

bool wui_tk_damage_is_all(const wui_tk_damage *damage) {
    if (!damage) {
        return false;
    }
    return (damage->flags & WUI_TK_DAMAGE_ALL) != 0u;
}

wui_tk_rect2i wui_tk_damage_bounds(const wui_tk_damage *damage) {
    if (!damage || damage->count <= 0) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    wui_tk_rect2i u = damage->rects[0];
    for (int32_t i = 1; i < damage->count; i++) {
        u = wui_tk_rect2i_union(u, damage->rects[i]);
    }
    return u;
}

bool wui_tk_damage_intersects(const wui_tk_damage *damage, wui_tk_rect2i rect) {
    if (!damage || wui_tk_rect2i_is_empty(rect)) {
        return false;
    }
    if ((damage->flags & WUI_TK_DAMAGE_ALL) != 0u) {
        return true;
    }
    for (int32_t i = 0; i < damage->count; i++) {
        if (wui_tk_rect2i_overlaps(damage->rects[i], rect)) {
            return true;
        }
    }
    return false;
}
