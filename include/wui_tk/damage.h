/* Bounded damage rectangle tracker for incremental CPU and GPU surface updates. */

#ifndef WUI_TK_DAMAGE_H
#define WUI_TK_DAMAGE_H

#include "wui_tk/geom.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum disjoint damage rectangles tracked before coalescing by minimum area growth. */
#define WUI_TK_DAMAGE_MAX_RECTS 32

/* Bit flags describing whole-surface damage state. */
typedef enum wui_tk_damage_flag {
    WUI_TK_DAMAGE_NONE = 0,
    WUI_TK_DAMAGE_ALL = 1 << 0
} wui_tk_damage_flag;

/* Bounded list of merged integer damage rectangles.
 * Zero-initialized {0} represents an empty damage state. */
typedef struct wui_tk_damage {
    wui_tk_rect2i rects[WUI_TK_DAMAGE_MAX_RECTS];
    int32_t count;
    uint32_t flags;
} wui_tk_damage;

/* Clears all recorded rectangles and flags in damage. */
WUI_TK_EXPORT void wui_tk_damage_reset(wui_tk_damage *damage);

/* Adds rect to damage, merging touching rectangles and coalescing by minimum area growth
 * when the list reaches WUI_TK_DAMAGE_MAX_RECTS. Ignores empty rectangles and NULL damage. */
WUI_TK_EXPORT void wui_tk_damage_add(wui_tk_damage *damage, wui_tk_rect2i rect);

/* Marks the entire surface as damaged. */
WUI_TK_EXPORT void wui_tk_damage_add_all(wui_tk_damage *damage);

/* Returns true when damage contains no rectangles and WUI_TK_DAMAGE_ALL is unset. */
WUI_TK_EXPORT bool wui_tk_damage_is_empty(const wui_tk_damage *damage);

/* Returns true when damage has WUI_TK_DAMAGE_ALL set. */
WUI_TK_EXPORT bool wui_tk_damage_is_all(const wui_tk_damage *damage);

/* Returns the union bounding rectangle of all recorded damage rectangles, or empty when none. */
WUI_TK_EXPORT wui_tk_rect2i wui_tk_damage_bounds(const wui_tk_damage *damage);

/* Returns true when rect overlaps any recorded damage rectangle or WUI_TK_DAMAGE_ALL is set. */
WUI_TK_EXPORT bool wui_tk_damage_intersects(const wui_tk_damage *damage, wui_tk_rect2i rect);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_DAMAGE_H */
