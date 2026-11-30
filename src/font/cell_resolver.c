/* Retained LRU of cell-font instances keyed by the normalized point size and
 * display scale of a wui_tk_grid_font descriptor. */

#include "font/internal/cell_resolver.h"

#include "wui_tk/grid.h"

#include <stddef.h>

#define WUI_TK_GRID_FONT_SLOTS 8

struct wui_tk_grid_font_slot {
    wui_tk_font_instance *fi;
    int32_t size_pt;
    uint32_t scale_120;
    uint64_t stamp;
};

static struct wui_tk_grid_font_slot resolver_slots[WUI_TK_GRID_FONT_SLOTS];
static uint64_t resolver_stamp;

static int32_t resolver_size_pt(int32_t size_pt) {
    int32_t pt = size_pt > 0 ? size_pt : wui_tk_font_configured_size();
    if (pt < WUI_TK_FONT_MIN_SIZE_PT) {
        return WUI_TK_FONT_MIN_SIZE_PT;
    }
    if (pt > WUI_TK_FONT_MAX_SIZE_PT) {
        return WUI_TK_FONT_MAX_SIZE_PT;
    }
    return pt;
}

wui_tk_font_instance *wui_tk_grid_font_resolve(const wui_tk_grid_font *font) {
    wui_tk_grid_font desc = font ? *font : (wui_tk_grid_font){0};
    int32_t size_pt = resolver_size_pt(desc.size_pt);
    uint32_t scale_120 = desc.scale_120 ? desc.scale_120 : 120u;
    struct wui_tk_grid_font_slot *free_slot = NULL;
    struct wui_tk_grid_font_slot *oldest = &resolver_slots[0];
    for (int i = 0; i < WUI_TK_GRID_FONT_SLOTS; i++) {
        struct wui_tk_grid_font_slot *s = &resolver_slots[i];
        if (s->fi && s->size_pt == size_pt && s->scale_120 == scale_120) {
            /* A settings change can invalidate the retained instance between
             * resolves, so every hit rebuilds a stale instance in place. */
            wui_tk_glyph_cache_refresh(s->fi);
            s->stamp = ++resolver_stamp;
            return s->fi;
        }
        if (!s->fi && !free_slot) {
            free_slot = s;
        }
        if (s->fi && s->stamp < oldest->stamp) {
            oldest = s;
        }
    }
    if (!wui_tk_cell_font_init()) {
        return NULL;
    }
    struct wui_tk_grid_font_slot *s = free_slot ? free_slot : oldest;
    wui_tk_font_instance_unref(s->fi);
    s->fi = NULL;
    /* acquire interns by the same descriptor, so an instance evicted earlier
     * this frame is found again and rebuilt in place when it went stale. */
    wui_tk_font_instance *fi = wui_tk_font_instance_acquire(
        &(wui_tk_font_instance_desc){
            .size = { .pt = size_pt, .scale_120 = scale_120 },
        });
    if (!fi) {
        return NULL;
    }
    s->fi = fi;
    s->size_pt = size_pt;
    s->scale_120 = scale_120;
    s->stamp = ++resolver_stamp;
    return fi;
}

void wui_tk_grid_font_release_all(void) {
    for (int i = 0; i < WUI_TK_GRID_FONT_SLOTS; i++) {
        wui_tk_font_instance_unref(resolver_slots[i].fi);
        resolver_slots[i] = (struct wui_tk_grid_font_slot){0};
    }
}

int wui_tk_grid_font_test_retained(void) {
    int n = 0;
    for (int i = 0; i < WUI_TK_GRID_FONT_SLOTS; i++) {
        n += resolver_slots[i].fi ? 1 : 0;
    }
    return n;
}

#ifdef WUI_TK_ENABLE_CELL_GRID

wui_tk_status wui_tk_grid_get_cell_metrics(wui_tk_grid_font font,
                                           wui_tk_grid_cell_metrics *ametrics) {
    if (!ametrics) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!wui_tk_cell_font_init()) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    wui_tk_font_instance *fi = wui_tk_grid_font_resolve(&font);
    if (!fi) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    if (!m || m->cell_w <= 0 || m->cell_h <= 0) {
        return WUI_TK_ERR_UNSUPPORTED;
    }
    *ametrics = (wui_tk_grid_cell_metrics){
        .cell_w = m->cell_w,
        .cell_h = m->cell_h,
        .baseline = m->baseline,
        .pixel_size = m->pixel_size,
    };
    return WUI_TK_OK;
}

uint32_t wui_tk_grid_intern_grapheme(const uint32_t *cps, int len) {
    return wui_tk_glyph_intern(cps, len);
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
