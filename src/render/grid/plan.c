/* Incremental cell-grid damage planner adapted from wsap-framework. */

#include "wui_tk/grid.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "scene/spi/text_run.h"
#include "wui_tk/str.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#define WUI_TK_PLAN_CLIP_DEPTH 32

struct grid_geom {
    wui_tk_rect2i canvas;
    wui_tk_rect2i grid;
    int32_t rows;
    int32_t ch;
    int32_t rows_end;
    int32_t grid_end;
};

static bool geom_init(struct grid_geom *g, wui_tk_rect2i grid, int32_t rows, int32_t ch) {
    if (wui_tk_rect2i_is_empty(grid)) {
        grid = wui_tk_rect2i_make(0, 0, 0, 0);
    }
    int64_t height = rows > 0 && ch > 0 ? (int64_t)rows * ch : 0;
    bool fits = rows == 0 || (rows > 0 && ch > 0 && height <= grid.height);
    if (height > grid.height) {
        height = grid.height;
    }
    *g = (struct grid_geom){
        .grid = grid,
        .rows = rows > 0 ? rows : 0,
        .ch = ch,
        .rows_end = grid.y + (int32_t)height,
        .grid_end = grid.y + grid.height,
    };
    return fits;
}

static int32_t row_top(const struct grid_geom *g, int32_t r) {
    if (r < g->rows) {
        return g->grid.y + r * g->ch;
    }
    return r == g->rows ? g->rows_end : g->grid_end;
}

static int32_t row_at(const struct grid_geom *g, int32_t y) {
    return y >= g->rows_end ? g->rows : (y - g->grid.y) / g->ch;
}

static wui_tk_rect2i row_band(const struct grid_geom *g, int32_t r0, int32_t r1) {
    int32_t y0 = row_top(g, r0);
    return wui_tk_rect2i_make(g->grid.x, y0, g->grid.width, row_top(g, r1) - y0);
}

static wui_tk_rect2i snap_rows(const struct grid_geom *g, wui_tk_rect2i q) {
    int32_t y0 = q.y;
    int32_t y1 = q.y + q.height;
    if (y0 > g->grid.y && y0 < g->grid_end) {
        y0 = row_top(g, row_at(g, y0));
    }
    if (y1 > g->grid.y && y1 < g->grid_end) {
        y1 = row_top(g, row_at(g, y1 - 1) + 1);
    }
    q.y = y0;
    q.height = y1 - y0;
    return q;
}

static wui_tk_plan_span span_clip(wui_tk_plan_span s, int32_t x0, int32_t x1) {
    return (wui_tk_plan_span){
        .x0 = s.x0 > x0 ? s.x0 : x0,
        .x1 = s.x1 < x1 ? s.x1 : x1,
    };
}

static wui_tk_plan_span span_union(wui_tk_plan_span a, wui_tk_plan_span b) {
    if (wui_tk_plan_span_is_empty(a)) {
        return b;
    }
    if (wui_tk_plan_span_is_empty(b)) {
        return a;
    }
    return (wui_tk_plan_span){
        .x0 = a.x0 < b.x0 ? a.x0 : b.x0,
        .x1 = a.x1 > b.x1 ? a.x1 : b.x1,
    };
}

static void plan_all(const struct grid_geom *g, int32_t rows, wui_tk_plan_output *out) {
    (void)g;
    for (int32_t r = 0; r < rows; r++) {
        out->rows[r] = (wui_tk_plan_row){ .op = WUI_TK_PLAN_PAINT };
    }
    out->all = true;
    wui_tk_damage_add_all(&out->ui);
    wui_tk_damage_add_all(&out->damage);
}

static uint32_t key_slot(uint64_t key, uint32_t mask) {
    return (uint32_t)wui_tk_hash64_finish(key) & mask;
}

static int32_t vote_shift(int32_t rows, const uint64_t *old_keys, const uint64_t *new_keys,
                          const wui_tk_plan_row *ops, wui_tk_plan_window *scratch) {
    uint32_t size = 1u;
    while (size < 2u * (uint32_t)rows) {
        size <<= 1;
    }
    uint32_t mask = size - 1u;
    for (uint32_t i = 0u; i < size; i++) {
        scratch[i].row = 0;
    }
    for (int32_t r = 0; r < rows; r++) {
        if (!old_keys[r]) {
            continue;
        }
        uint32_t i = key_slot(old_keys[r], mask);
        while (scratch[i].row) {
            i = (i + 1u) & mask;
        }
        scratch[i].row = r + 1;
    }

    for (int32_t i = 0; i < 2 * rows - 1; i++) {
        scratch[i].x.x0 = 0;
    }
    for (int32_t r = 0; r < rows; r++) {
        uint64_t k = new_keys[r];
        if (ops[r].op == WUI_TK_PLAN_KEEP || !k) {
            continue;
        }
        for (uint32_t i = key_slot(k, mask); scratch[i].row; i = (i + 1u) & mask) {
            int32_t src = scratch[i].row - 1;
            if (old_keys[src] == k) {
                scratch[r - src + rows - 1].x.x0++;
            }
        }
    }

    int32_t best = 0;
    int32_t votes = 0;
    for (int32_t d = 1; d < rows; d++) {
        int32_t up = scratch[rows - 1 - d].x.x0;
        int32_t down = scratch[rows - 1 + d].x.x0;
        if (up > votes) {
            best = -d;
            votes = up;
        }
        if (down > votes) {
            best = d;
            votes = down;
        }
    }
    return best;
}

static void plan_rows(const wui_tk_plan_input *in, int32_t rows, wui_tk_plan_output *out) {
    const uint64_t *old_keys = in->old_keys;
    const uint64_t *new_keys = in->new_keys;
    int32_t n_changed = 0;
    int32_t changed_row = 0;
    int32_t up1 = 0;
    for (int32_t r = 0; r < rows; r++) {
        uint64_t k = new_keys[r];
        bool keep = k && old_keys[r] == k;
        out->rows[r] = (wui_tk_plan_row){ .op = keep ? WUI_TK_PLAN_KEEP : WUI_TK_PLAN_PAINT };
        if (!keep && k != 0u) {
            n_changed++;
            changed_row = r;
            if (r + 1 < rows && old_keys[r + 1] == k) {
                up1++;
            }
        }
    }
    int32_t shift = 0;
    if (n_changed > 0 && rows > 1) {
        if (n_changed == 1) {
            /* With one changed row, every shift gets at most one vote, so the
             * first match in vote_shift()'s (-d, +d) tie-breaking order wins. */
            uint64_t k = new_keys[changed_row];
            for (int32_t d = 1; d < rows; d++) {
                if (changed_row + d < rows && old_keys[changed_row + d] == k) {
                    shift = -d;
                    break;
                }
                if (changed_row - d >= 0 && old_keys[changed_row - d] == k) {
                    shift = d;
                    break;
                }
            }
        } else if (up1 > 0 && (up1 >= n_changed || up1 >= rows - 1)) {
            /* Shift -1 is checked first in vote_shift() and no shift can exceed
             * min(n_changed, rows - 1) votes. */
            shift = -1;
        } else {
            shift = vote_shift(rows, old_keys, new_keys, out->rows, out->windows);
        }
    }
    if (!shift) {
        return;
    }

    for (int32_t r = 0; r < rows; r++) {
        int32_t src = r - shift;
        if (out->rows[r].op == WUI_TK_PLAN_PAINT && new_keys[r] && src >= 0 && src < rows &&
            old_keys[src] == new_keys[r]) {
            out->rows[r] = (wui_tk_plan_row){ .src = src, .op = WUI_TK_PLAN_MOVE };
        }
    }

    int32_t n = 0;
    for (int32_t r = 0; r < rows;) {
        if (out->rows[r].op != WUI_TK_PLAN_MOVE) {
            r++;
            continue;
        }
        int32_t end = r + 1;
        while (end < rows && out->rows[end].op == WUI_TK_PLAN_MOVE) {
            end++;
        }
        out->moves[n++] = (wui_tk_plan_move){ .dst = r, .src = r - shift, .count = end - r };
        r = end;
    }
    if (shift > 0) {
        for (int32_t i = 0, j = n - 1; i < j; i++, j--) {
            wui_tk_plan_move tmp = out->moves[i];
            out->moves[i] = out->moves[j];
            out->moves[j] = tmp;
        }
    }
    out->n_moves = n;
    out->shift = n ? shift : 0;
}

static void add_region(const struct grid_geom *g, wui_tk_damage *ui, wui_tk_rect2i q) {
    if (wui_tk_rect2i_clip(&q, wui_tk_rect2i_size(g->canvas))) {
        wui_tk_damage_add(ui, snap_rows(g, q));
    }
}

static void add_damage(const struct grid_geom *g, wui_tk_damage *d, wui_tk_rect2i r) {
    if (wui_tk_rect2i_clip(&r, wui_tk_rect2i_size(g->canvas))) {
        wui_tk_damage_add(d, r);
    }
}

static void plan_regions(const struct grid_geom *g, const wui_tk_plan_input *in,
                         wui_tk_plan_output *out) {
    const wui_tk_damage *ud = in->ui_damage;
    if (!ud || wui_tk_damage_is_all(ud)) {
        wui_tk_damage_add_all(&out->ui);
        if (!wui_tk_rect2i_is_empty(g->canvas)) {
            wui_tk_damage_add(&out->damage, g->canvas);
        }
        return;
    }

    for (int32_t r = 0; r < g->rows;) {
        if (out->rows[r].op == WUI_TK_PLAN_KEEP) {
            r++;
            continue;
        }
        int32_t end = r + 1;
        while (end < g->rows && out->rows[end].op != WUI_TK_PLAN_KEEP) {
            end++;
        }
        wui_tk_rect2i band = row_band(g, r, end);
        add_region(g, &out->ui, band);
        add_damage(g, &out->damage, band);
        r = end;
    }
    int32_t n = ud->count < 0 ? 0 : (ud->count > WUI_TK_DAMAGE_MAX_RECTS ? WUI_TK_DAMAGE_MAX_RECTS : ud->count);
    for (int32_t i = 0; i < n; i++) {
        add_region(g, &out->ui, ud->rects[i]);
        add_damage(g, &out->damage, ud->rects[i]);
    }
}

static int32_t join_row_windows(wui_tk_plan_window *w, int32_t first, int32_t n) {
    for (int32_t i = first + 1; i < n; i++) {
        wui_tk_plan_window v = w[i];
        int32_t j = i;
        for (; j > first && w[j - 1].x.x0 > v.x.x0; j--) {
            w[j] = w[j - 1];
        }
        w[j] = v;
    }
    int32_t end = first;
    for (int32_t i = first; i < n; i++) {
        if (end > first && w[i].x.x0 <= w[end - 1].x.x1) {
            if (w[i].x.x1 > w[end - 1].x.x1) {
                w[end - 1].x.x1 = w[i].x.x1;
            }
        } else {
            w[end++] = w[i];
        }
    }
    return end;
}

static void plan_windows(const struct grid_geom *g, const wui_tk_plan_input *in,
                         wui_tk_plan_output *out) {
    bool ui_all = wui_tk_damage_is_all(&out->ui);
    int32_t ui_count = ui_all ? (wui_tk_rect2i_is_empty(g->canvas) ? 0 : 1) : out->ui.count;
    int32_t n = 0;
    for (int32_t r = 0; r <= g->rows && ui_count > 0; r++) {
        int32_t src = r;
        if (r < g->rows) {
            if (out->rows[r].op == WUI_TK_PLAN_PAINT) {
                continue;
            }
            if (out->rows[r].op == WUI_TK_PLAN_MOVE) {
                src = out->rows[r].src;
            }
        }
        wui_tk_plan_span ink = span_clip(in->old_ui[src], 0, g->grid.width);
        int32_t y0 = row_top(g, r);
        int32_t y1 = row_top(g, r + 1);
        if (wui_tk_plan_span_is_empty(ink) || y1 <= y0) {
            continue;
        }
        int32_t first = n;
        for (int32_t i = 0; i < ui_count; i++) {
            wui_tk_rect2i q = ui_all ? g->canvas : out->ui.rects[i];
            if (q.y >= y1 || q.y + q.height <= y0) {
                continue;
            }
            wui_tk_plan_span x = span_clip(ink, q.x - g->grid.x, q.x + q.width - g->grid.x);
            if (!wui_tk_plan_span_is_empty(x)) {
                out->windows[n++] = (wui_tk_plan_window){ .row = r, .x = x };
            }
        }
        n = join_row_windows(out->windows, first, n);
    }
    out->n_windows = n;
}

void wui_tk_grid_plan_frame(const wui_tk_plan_input *in, wui_tk_plan_output *out) {
    if (!in || !out) {
        return;
    }
    out->n_moves = 0;
    out->n_windows = 0;
    wui_tk_damage_reset(&out->ui);
    wui_tk_damage_reset(&out->damage);
    out->shift = 0;
    out->all = false;

    wui_tk_vec2i csize = wui_tk_vec2i_max(in->canvas, wui_tk_vec2i_splat(0));
    wui_tk_rect2i canvas = wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), csize);
    struct grid_geom g = {0};
    bool fits = geom_init(&g, wui_tk_rect2i_intersect(in->grid, canvas), in->rows, in->ch);
    g.canvas = canvas;
    bool keys = g.rows == 0 || (in->old_keys && in->new_keys);
    if (in->invalid || !fits || !keys || !in->old_ui) {
        plan_all(&g, in->rows, out);
        return;
    }
    plan_rows(in, g.rows, out);
    plan_regions(&g, in, out);
    plan_windows(&g, in, out);
}

static wui_tk_rect2i op_ink_rect(const wui_tk_scene *scene, const wui_tk_scene_op *op) {
    if (op->kind == WUI_TK_OP_GRID_TEXT) {
        return wui_tk_scene_grid_text_ink(scene, op);
    }
    if (wui_tk_scene_op_is_text_run_px(op)) {
        return wui_tk_scene_text_run_ink(op);
    }
    if ((op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS) != 0u) {
        return op->bounds_px;
    }
    return wui_tk_rect2i_make(
        (int32_t)floorf(op->bounds.x), (int32_t)floorf(op->bounds.y),
        (int32_t)ceilf(op->bounds.width), (int32_t)ceilf(op->bounds.height));
}

void wui_tk_grid_plan_ui_ink(
    const wui_tk_scene *scene, wui_tk_rect2i grid, int32_t ch, int32_t rows,
    wui_tk_plan_span *out) {
    if (!out || rows < 0) {
        return;
    }
    memset(out, 0, ((size_t)rows + 1u) * sizeof(*out));
    if (!scene || scene->op_count == 0u) {
        return;
    }
    struct grid_geom g = {0};
    geom_init(&g, grid, rows, ch);
    if (!wui_tk_scene_is_valid(scene) || wui_tk_rect2i_is_empty(g.grid)) {
        return;
    }
    if (scene->scope_count > 0u &&
        wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(wui_tk_scene_bounds_px(scene), g.grid))) {
        return;
    }

    wui_tk_rect2i stack[WUI_TK_PLAN_CLIP_DEPTH];
    int32_t depth = 0;
    wui_tk_rect2i clip = g.grid;
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind == WUI_TK_OP_PUSH_CLIP) {
            if (depth < WUI_TK_PLAN_CLIP_DEPTH) {
                stack[depth] = clip;
                if (!wui_tk_rect2i_is_empty(clip)) {
                    wui_tk_rect2i cr = op_ink_rect(scene, op);
                    clip = wui_tk_rect2i_intersect(clip, cr);
                }
            }
            depth++;
            continue;
        }
        if (op->kind == WUI_TK_OP_POP_CLIP) {
            if (depth > 0 && --depth < WUI_TK_PLAN_CLIP_DEPTH) {
                clip = stack[depth];
            }
            continue;
        }
        if (wui_tk_rect2i_is_empty(clip) || !wui_tk_scene_op_draws(op)) {
            continue;
        }
        wui_tk_rect2i ink = op_ink_rect(scene, op);
        ink = wui_tk_rect2i_intersect(ink, clip);
        if (wui_tk_rect2i_is_empty(ink)) {
            continue;
        }
        wui_tk_plan_span x = { ink.x - g.grid.x, ink.x + ink.width - g.grid.x };
        int32_t last = row_at(&g, ink.y + ink.height - 1);
        for (int32_t r = row_at(&g, ink.y); r <= last; r++) {
            out[r] = span_union(out[r], x);
        }
    }
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
