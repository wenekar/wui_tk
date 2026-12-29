/* Internal cell decoration mask generator and small LRU cache adapted from wsap-framework. */

#include "render/cpu/decor.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "wui_tk/geom.h"

#include <stdlib.h>
#include <string.h>

#define DECOR_SETS 4
#define DECOR_MASKS (WUI_TK_DECOR_UNDERLINE_KINDS - 1 + 4)
#define DECOR_PLANES (1 + 2 * DECOR_MASKS)

#define SS 16
#define SS_AREA (SS * SS)

struct decor_entry {
    struct wui_tk_decor_set set;
    uint8_t *mem;
    size_t mem_size;
    uint64_t stamp;
    bool used;
};

struct wui_tk_decor_cache {
    struct decor_entry e[DECOR_SETS];
    uint64_t clock;
};

struct wui_tk_decor_key wui_tk_decor_key_of(const wui_tk_cell_metrics *m) {
    int t = (m->pixel_size * 3 + 32) / 64;
    return (struct wui_tk_decor_key){
        .cw = m->cell_w,
        .ch = m->cell_h,
        .baseline = m->baseline,
        .thickness = t < 1 ? 1 : t,
    };
}

struct decor_geom {
    int cw, ch, t;
    int u;
};

static void rows_fill(uint8_t *cov, const struct decor_geom *g, int y0, int y1,
                      int x0, int x1) {
    y0 = wui_tk_clamp_i32(y0, 0, g->ch);
    y1 = wui_tk_clamp_i32(y1, 0, g->ch);
    x0 = wui_tk_clamp_i32(x0, 0, g->cw);
    x1 = wui_tk_clamp_i32(x1, 0, g->cw);
    if (x1 <= x0) {
        return;
    }
    for (int y = y0; y < y1; y++) {
        memset(cov + (size_t)y * (size_t)g->cw + (size_t)x0, 255, (size_t)(x1 - x0));
    }
}

static unsigned phase_q16(const struct decor_geom *g, int k, int sx) {
    int64_t w2 = 2 * (int64_t)g->cw * SS;
    int64_t xs = 2 * (int64_t)sx + 1;
    return (unsigned)(((xs * k) % w2) * 65536 / w2);
}

static int sine_q16(unsigned p) {
    int64_t h = 32768;
    if ((int64_t)p < h) {
        return (int)((int64_t)p * (h - (int64_t)p) * 16 / 65536);
    }
    int64_t q = (int64_t)p - h;
    return -(int)(q * (65536 - (int64_t)p) * 16 / 65536);
}

enum decor_shape {
    DECOR_SHAPE_CURLY,
    DECOR_SHAPE_DOTTED,
    DECOR_SHAPE_DASHED
};

static int periods(const struct decor_geom *g, int target_x4) {
    int k = (g->cw * 4 + target_x4 / 2) / target_x4;
    return k < 1 ? 1 : k;
}

static void shape_fill(uint8_t *cov, const struct decor_geom *g, enum decor_shape shape) {
    int cw = g->cw, ch = g->ch, t = g->t;
    int amp = t < 1 ? 1 : t;
    int yc = g->u * SS + t * SS / 2;
    int k;
    switch (shape) {
    case DECOR_SHAPE_CURLY: {
        k = periods(g, 4 * (4 * t + 2));
        int lo = amp * SS + t * SS / 2;
        int hi = ch * SS - lo;
        yc = lo > hi ? ch * SS / 2 : wui_tk_clamp_i32(yc, lo, hi);
        break;
    }
    case DECOR_SHAPE_DOTTED:
        k = periods(g, 4 * (2 * t + 1));
        break;
    default:
        k = periods(g, 4 * (4 * t + 1));
        break;
    }
    int ya = 0, yb = ch;
    if (shape != DECOR_SHAPE_CURLY) {
        ya = g->u;
        yb = g->u + t;
    }
    for (int y = ya; y < yb; y++) {
        for (int x = 0; x < cw; x++) {
            unsigned count = 0;
            for (int sx = x * SS; sx < (x + 1) * SS; sx++) {
                unsigned p = phase_q16(g, k, sx);
                int cy = yc;
                if (shape == DECOR_SHAPE_CURLY) {
                    cy += (int)((int64_t)amp * SS * sine_q16(p) / 65536);
                }
                for (int sy = y * SS; sy < (y + 1) * SS; sy++) {
                    int64_t dy2 = 2 * (int64_t)sy + 1 - 2 * (int64_t)cy;
                    int64_t dxn = (int64_t)p - 32768;
                    bool in;
                    if (shape == DECOR_SHAPE_CURLY) {
                        in = dy2 >= -t * SS && dy2 < t * SS;
                    } else if (shape == DECOR_SHAPE_DOTTED) {
                        int64_t b2 = (int64_t)t * SS;
                        in = (4 * dxn) * (4 * dxn) * b2 * b2 +
                             (dy2 * 65536) * (dy2 * 65536) <= (65536 * b2) * (65536 * b2);
                    } else {
                        in = (dxn < 0 ? -dxn : dxn) * 3 < 65536 &&
                             dy2 >= -t * SS && dy2 < t * SS;
                    }
                    count += in ? 1u : 0u;
                }
            }
            cov[(size_t)y * (size_t)cw + (size_t)x] =
                (uint8_t)((count * 255u + SS_AREA / 2u) / SS_AREA);
        }
    }
}

static void mask_scan(struct wui_tk_decor_mask *m, const uint8_t *cov, int cw, int ch) {
    int y0 = ch, y1 = 0;
    bool solid = true;
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            uint8_t v = cov[(size_t)y * (size_t)cw + (size_t)x];
            if (!v) {
                continue;
            }
            if (y < y0) {
                y0 = y;
            }
            y1 = y + 1;
            break;
        }
    }
    if (y1 <= y0) {
        return;
    }
    for (int y = y0; y < y1; y++) {
        for (int x = 0; x < cw; x++) {
            solid &= cov[(size_t)y * (size_t)cw + (size_t)x] == 255u;
        }
    }
    m->y0 = (int16_t)y0;
    m->y1 = (int16_t)y1;
    m->solid = solid;
}

static void set_build(struct wui_tk_decor_set *s, uint8_t *mem, struct wui_tk_decor_key key) {
    size_t plane = (size_t)key.cw * (size_t)key.ch;
    memset(mem, 0, plane * DECOR_PLANES);
    struct decor_geom g = {
        .cw = key.cw,
        .ch = key.ch,
        .t = wui_tk_clamp_i32(key.thickness, 1, key.ch),
    };
    int t = g.t, ch = g.ch, cw = g.cw;
    g.u = wui_tk_clamp_i32(key.baseline + (ch - key.baseline) / 2, 0, ch - t);

    struct wui_tk_decor_mask *masks[DECOR_MASKS];
    int n = 0;
    masks[n++] = &s->underline[WUI_TK_UNDERLINE_SINGLE];
    masks[n++] = &s->underline[WUI_TK_UNDERLINE_DOUBLE];
    masks[n++] = &s->underline[WUI_TK_UNDERLINE_CURLY];
    masks[n++] = &s->underline[WUI_TK_UNDERLINE_DOTTED];
    masks[n++] = &s->underline[WUI_TK_UNDERLINE_DASHED];
    masks[n++] = &s->strike;
    masks[n++] = &s->overline;
    masks[n++] = &s->cursor_bar;
    masks[n++] = &s->cursor_underline;

    for (int i = 0; i < WUI_TK_DECOR_UNDERLINE_KINDS; i++) {
        s->underline[i] = (struct wui_tk_decor_mask){ .cov = mem, .faint = mem };
    }
    s->strike = s->overline = s->cursor_bar = s->cursor_underline =
        (struct wui_tk_decor_mask){ .cov = mem, .faint = mem };

    for (int i = 0; i < n; i++) {
        masks[i]->cov = mem + (size_t)(1 + 2 * i) * plane;
        masks[i]->faint = mem + (size_t)(2 + 2 * i) * plane;
    }
    struct wui_tk_decor_mask *const *mk = masks;
    uint8_t *c;

    c = (uint8_t *)mk[0]->cov;
    rows_fill(c, &g, g.u, g.u + t, 0, cw);
    c = (uint8_t *)mk[1]->cov;
    int e = g.u + 2 * t < ch ? g.u + 2 * t : ch;
    rows_fill(c, &g, e - 3 * t, e - 2 * t, 0, cw);
    rows_fill(c, &g, e - t, e, 0, cw);
    shape_fill((uint8_t *)mk[2]->cov, &g, DECOR_SHAPE_CURLY);
    shape_fill((uint8_t *)mk[3]->cov, &g, DECOR_SHAPE_DOTTED);
    shape_fill((uint8_t *)mk[4]->cov, &g, DECOR_SHAPE_DASHED);
    int sy = (ch - t + 1) / 2;
    rows_fill((uint8_t *)mk[5]->cov, &g, sy, sy + t, 0, cw);
    int oy = ch - t < 1 ? ch - t : 1;
    rows_fill((uint8_t *)mk[6]->cov, &g, oy, oy + t, 0, cw);
    rows_fill((uint8_t *)mk[7]->cov, &g, 0, ch, 0, 2 * t);
    int cu = ch < 2 * t ? ch : 2 * t;
    rows_fill((uint8_t *)mk[8]->cov, &g, ch - cu, ch, 0, cw);

    for (int i = 0; i < n; i++) {
        const uint8_t *full = masks[i]->cov;
        uint8_t *faint = (uint8_t *)masks[i]->faint;
        for (size_t j = 0; j < plane; j++) {
            faint[j] = (uint8_t)((full[j] + 1u) >> 1);
        }
        mask_scan(masks[i], full, cw, ch);
    }
    s->key = key;
}

void wui_tk_decor_cache_destroy(struct wui_tk_decor_cache *c) {
    if (!c) {
        return;
    }
    for (int i = 0; i < DECOR_SETS; i++) {
        free(c->e[i].mem);
    }
    free(c);
}

struct wui_tk_decor_cache *wui_tk_decor_cache_create(void) {
    return (struct wui_tk_decor_cache *)calloc(1, sizeof(struct wui_tk_decor_cache));
}

const struct wui_tk_decor_set *wui_tk_decor_get(
    struct wui_tk_decor_cache *c, const wui_tk_cell_metrics *m) {
    if (!c || !m) {
        return NULL;
    }
    struct wui_tk_decor_key key = wui_tk_decor_key_of(m);
    if (key.cw <= 0 || key.ch <= 0 || key.ch > INT16_MAX) {
        return NULL;
    }
    struct decor_entry *victim = NULL;
    for (int i = 0; i < DECOR_SETS; i++) {
        struct decor_entry *e = &c->e[i];
        if (e->used && !memcmp(&e->set.key, &key, sizeof(key))) {
            e->stamp = ++c->clock;
            return &e->set;
        }
        if (!victim || e->used < victim->used ||
            (e->used == victim->used && e->stamp < victim->stamp)) {
            victim = e;
        }
    }
    size_t need = (size_t)key.cw * (size_t)key.ch * DECOR_PLANES;
    victim->used = false;
    if (victim->mem_size < need) {
        uint8_t *mem = (uint8_t *)realloc(victim->mem, need);
        if (!mem) {
            return NULL;
        }
        victim->mem = mem;
        victim->mem_size = need;
    }
    memset(&victim->set, 0, sizeof(victim->set));
    set_build(&victim->set, victim->mem, key);
    victim->used = true;
    victim->stamp = ++c->clock;
    return &victim->set;
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
