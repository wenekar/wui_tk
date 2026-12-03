/* Incremental cell-grid frame renderer adapted from wsap-framework. */

#define _GNU_SOURCE
#include "render/internal/grid_draw.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "font/spi/cell.h"
#include "render/internal/grid_walk.h"
#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#ifdef WUI_TK_ENABLE_CPU_RENDER
#include "render/cpu/blend.h"
#include "render/cpu/cell_cache.h"
#include "render/cpu/decor.h"
#include "render/cpu/isa.h"
#include "render/cpu/kernels.h"
#include "render/cpu/pool.h"
#include "render/cpu/raster.h"
#endif

#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) && defined(WUI_TK_ENABLE_CPU_RENDER)
#  include <malloc.h>
#endif

#define MOVE_PS_PER_BYTE_PRIOR 18
#define MOVE_SAMPLE_BYTES 65536
#define PAINT_SAMPLE_CELLS 64

enum grid_scroll_mode {
    GRID_SCROLL_AUTO = 0,
    GRID_SCROLL_MOVE = 1,
    GRID_SCROLL_PAINT = 2
};

struct wui_tk_grid_renderer {
    wui_tk_font_session *fonts;
#ifdef WUI_TK_ENABLE_CPU_RENDER
    wui_tk_raster_row_fn row;
    const struct wui_tk_render_kernels *k;
    struct wui_tk_pool *pool;
    struct wui_tk_raster_worker *workers;
    struct wui_tk_cell_cache_worker *cache_workers[WUI_TK_POOL_WORKERS_MAX + 1];
    struct wui_tk_cell_cache *cache;
    struct wui_tk_decor_cache *decor;
    struct wui_tk_raster_job *jobs;
    struct wui_tk_raster_worker *cursor_worker;
    uint32_t *cursor_band;
    size_t cursor_band_px;
#endif
    int64_t paint_ps;
    int64_t move_ps;
    int paint_samples;
    uint64_t *keys;
    wui_tk_plan_span *ui;
    uint16_t *reach;
    wui_tk_plan_row *ops;
    wui_tk_plan_move *moves;
    wui_tk_plan_window *windows;
    wui_tk_grid_surface scratch;

    int isa;
    int threads;
    ptrdiff_t cache_bytes;
    int n_workers;
    int walk_cols;
    int cap;
    enum grid_scroll_mode scroll_mode;

    bool cpu_initialized;
    bool pool_failed;
    bool force_full;
};

static void grid_surface_destroy(void *data) {
    wui_tk_grid_surface *s = (wui_tk_grid_surface *)data;
    wui_tk_grid_surface_release(s);
    free(s);
}

static wui_tk_grid_surface *grid_surface_of(wui_tk_framebuffer_history *h) {
    if (!h) {
        return NULL;
    }
    if (h->data) {
        return h->destroy == grid_surface_destroy ? (wui_tk_grid_surface *)h->data : NULL;
    }
    wui_tk_grid_surface *s = (wui_tk_grid_surface *)calloc(1u, sizeof(*s));
    if (!s) {
        return NULL;
    }
    wui_tk_grid_surface_init(s);
    h->data = s;
    h->destroy = grid_surface_destroy;
    return s;
}

static wui_tk_grid_result result_all(wui_tk_vec2i canvas) {
    wui_tk_grid_result res = {0};
    wui_tk_damage_add_all(&res.damage);
    if (canvas.x > 0 && canvas.y > 0) {
        wui_tk_damage_add(&res.damage, wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), canvas));
    }
    return res;
}

static bool pixels_ensure(wui_tk_framebuffer *fb) {
    if (!fb->pixels && fb->acquire_pixels) {
        fb->pixels = fb->acquire_pixels(fb->acquire_pixels_ud, fb->size);
    }
    return fb->pixels != NULL;
}

#ifdef WUI_TK_ENABLE_CPU_RENDER

static void *worker_alloc(size_t bytes) {
    size_t size = (bytes + 63u) & ~(size_t)63u;
#ifdef _WIN32
    return _aligned_malloc(size, 64);
#else
    return aligned_alloc(64, size);
#endif
}

static void worker_free(void *worker) {
#ifdef _WIN32
    _aligned_free(worker);
#else
    free(worker);
#endif
}

static void cpu_release(struct wui_tk_grid_renderer *gr) {
    wui_tk_pool_destroy(gr->pool);
    gr->pool = NULL;
    if (gr->workers) {
        for (int i = 0; i < gr->n_workers; i++) {
            wui_tk_raster_worker_release(&gr->workers[i]);
        }
        worker_free(gr->workers);
        gr->workers = NULL;
    }
    for (int i = 0; i < gr->n_workers; i++) {
        gr->cache_workers[i] = NULL;
    }
    gr->n_workers = 0;
    wui_tk_cell_cache_destroy(gr->cache);
    gr->cache = NULL;
    wui_tk_decor_cache_destroy(gr->decor);
    gr->decor = NULL;
    gr->cpu_initialized = false;
    gr->pool_failed = false;
}

static bool cpu_ensure(struct wui_tk_grid_renderer *gr) {
    if (gr->cpu_initialized) {
        return true;
    }
    if (gr->cache_bytes > 0) {
        gr->cache = wui_tk_cell_cache_create((size_t)gr->cache_bytes);
    }
    int max_workers = 1 + (gr->threads > 0 ? gr->threads : 0);
    size_t workers_bytes = (size_t)max_workers * sizeof(*gr->workers);
    gr->workers = worker_alloc(workers_bytes);
    if (gr->workers) {
        memset(gr->workers, 0, workers_bytes);
    }
    if (!gr->decor) {
        gr->decor = wui_tk_decor_cache_create();
    }
    if (!gr->workers || !gr->decor) {
        goto fail;
    }
    if (!wui_tk_raster_worker_init(&gr->workers[0], gr->cache)) {
        goto fail;
    }
    gr->cache_workers[0] = gr->workers[0].cache;
    gr->n_workers = 1;
    gr->cpu_initialized = true;
    return true;
fail:
    cpu_release(gr);
    return false;
}

static void cpu_pool_ensure(struct wui_tk_grid_renderer *gr) {
    if (gr->pool || gr->pool_failed || gr->threads <= 0) {
        return;
    }
    gr->pool = wui_tk_pool_create(gr->threads, gr->fonts);
    if (!gr->pool) {
        gr->pool_failed = true;
        return;
    }
    int workers = wui_tk_pool_workers(gr->pool);
    for (int i = 1; i <= workers; i++) {
        if (!wui_tk_raster_worker_init(&gr->workers[i], gr->cache)) {
            for (int j = 1; j < i; j++) {
                wui_tk_raster_worker_release(&gr->workers[j]);
                gr->cache_workers[j] = NULL;
            }
            wui_tk_pool_destroy(gr->pool);
            gr->pool = NULL;
            gr->pool_failed = true;
            return;
        }
        gr->cache_workers[i] = gr->workers[i].cache;
    }
    gr->n_workers = 1 + workers;
    gr->walk_cols = 0;
}

#endif /* WUI_TK_ENABLE_CPU_RENDER */

struct wui_tk_grid_renderer *wui_tk_grid_renderer_create(
    wui_tk_font_session *fonts, int isa, int cpu_threads, ptrdiff_t cache_bytes) {
    struct wui_tk_grid_renderer *gr =
        (struct wui_tk_grid_renderer *)calloc(1u, sizeof(*gr));
    if (!gr) {
        return NULL;
    }
    gr->fonts = fonts;
    gr->isa = isa;
#ifdef WUI_TK_ENABLE_CPU_RENDER
    wui_tk_srgb_ensure_luts();
    gr->row = wui_tk_raster_row_for(isa);
    gr->k = wui_tk_render_kernels_for(isa);
    int threads = cpu_threads == 0 ? wui_tk_pool_default_workers()
                : (cpu_threads < 0 ? 0 : cpu_threads);
    if (threads > WUI_TK_POOL_WORKERS_MAX) {
        threads = WUI_TK_POOL_WORKERS_MAX;
    }
    gr->threads = threads;
#else
    (void)cpu_threads;
    gr->threads = 0;
#endif
    gr->cache_bytes = cache_bytes == 0 ? WUI_TK_RENDER_CACHE_DEFAULT_BYTES : cache_bytes;
    const char *full = getenv("WUI_TK_RENDER_FULL");
    gr->force_full = (full && strcmp(full, "1") == 0);
    const char *scroll = getenv("WUI_TK_RENDER_SCROLL");
    if (scroll && strcmp(scroll, "move") == 0) {
        gr->scroll_mode = GRID_SCROLL_MOVE;
    } else if (scroll && strcmp(scroll, "paint") == 0) {
        gr->scroll_mode = GRID_SCROLL_PAINT;
    }
    wui_tk_grid_surface_init(&gr->scratch);
    return gr;
}

void wui_tk_grid_renderer_destroy(struct wui_tk_grid_renderer *gr) {
    if (!gr) {
        return;
    }
#ifdef WUI_TK_ENABLE_CPU_RENDER
    cpu_release(gr);
    if (gr->cursor_worker) {
        wui_tk_raster_worker_release(gr->cursor_worker);
        worker_free(gr->cursor_worker);
    }
    free(gr->cursor_band);
    free(gr->jobs);
#endif
    wui_tk_grid_surface_release(&gr->scratch);
    free(gr->keys);
    free(gr->ui);
    free(gr->reach);
    free(gr->ops);
    free(gr->moves);
    free(gr->windows);
    free(gr);
}

static bool frame_reserve(struct wui_tk_grid_renderer *gr, int rows) {
    if (rows <= gr->cap && gr->keys) {
        return true;
    }
    int cap = rows > gr->cap ? rows : gr->cap;
    size_t n = (size_t)cap + 1u;
    size_t windows = (size_t)WUI_TK_GRID_PLAN_WINDOWS_MAX(cap);
#define GROW(field, count)                                                      \
    do {                                                                        \
        void *p_ = realloc(gr->field, (count) * sizeof(*gr->field));            \
        if (!p_) {                                                              \
            return false;                                                       \
        }                                                                       \
        gr->field = p_;                                                         \
    } while (0)
    GROW(keys, n);
    GROW(ui, n);
    GROW(reach, n);
    GROW(ops, n);
    GROW(moves, n);
    GROW(windows, windows);
#ifdef WUI_TK_ENABLE_CPU_RENDER
    GROW(jobs, n + windows);
#endif
#undef GROW
    gr->cap = cap;
    return true;
}

#ifdef WUI_TK_ENABLE_CPU_RENDER

static int64_t elapsed_ps(uint64_t start_ns) {
    return (int64_t)(wui_tk_time_now_ns() - start_ns) * 1000;
}

static void fill_rect(
    const struct wui_tk_grid_renderer *gr, uint32_t *px, int stride,
    wui_tk_rect2i q, uint32_t color) {
    if (wui_tk_rect2i_is_empty(q)) {
        return;
    }
    uint32_t *p = px + (size_t)q.y * (size_t)stride + q.x;
    if (q.x == 0 && q.width == stride) {
        size_t n = (size_t)q.width * (size_t)q.height;
        while (n) {
            int m = n > ((size_t)1 << 30) ? (1 << 30) : (int)n;
            gr->k->fill(p, m, color);
            p += m;
            n -= (size_t)m;
        }
        return;
    }
    for (int y = 0; y < q.height; y++) {
        gr->k->fill(p + (size_t)y * (size_t)stride, q.width, color);
    }
}

static void fill_outside(
    const struct wui_tk_grid_renderer *gr, uint32_t *px, int stride,
    wui_tk_rect2i q, wui_tk_rect2i grid, uint32_t color) {
    wui_tk_rect2i in = wui_tk_rect2i_intersect(q, grid);
    if (wui_tk_rect2i_is_empty(in)) {
        fill_rect(gr, px, stride, q, color);
        return;
    }
    wui_tk_vec2i qe = wui_tk_rect2i_end(q);
    wui_tk_vec2i ie = wui_tk_rect2i_end(in);
    fill_rect(gr, px, stride, wui_tk_rect2i_make(q.x, q.y, q.width, in.y - q.y), color);
    fill_rect(gr, px, stride, wui_tk_rect2i_make(q.x, ie.y, q.width, qe.y - ie.y), color);
    fill_rect(gr, px, stride, wui_tk_rect2i_make(q.x, in.y, in.x - q.x, in.height), color);
    fill_rect(gr, px, stride, wui_tk_rect2i_make(ie.x, in.y, qe.x - ie.x, in.height), color);
}

static void run_moves(
    uint32_t *px, int stride, wui_tk_rect2i grid, int ch,
    const wui_tk_plan_move *moves, int n) {
    for (int i = 0; i < n; i++) {
        const wui_tk_plan_move *m = &moves[i];
        if (m->dst == m->src) {
            continue;
        }
        size_t lines = (size_t)m->count * (size_t)ch;
        uint32_t *dst = px + ((size_t)grid.y + (size_t)m->dst * (size_t)ch) * (size_t)stride + grid.x;
        uint32_t *src = px + ((size_t)grid.y + (size_t)m->src * (size_t)ch) * (size_t)stride + grid.x;
        if (grid.x == 0 && grid.width == stride) {
            memmove(dst, src, lines * (size_t)stride * sizeof(*px));
            continue;
        }
        size_t row_bytes = (size_t)grid.width * sizeof(*px);
        /* Distinct source and destination rows cannot overlap on one scanline,
         * so memcpy is safe in the direction-ordered scanline loop. */
        if (m->dst < m->src) {
            for (size_t l = 0; l < lines; l++) {
                memcpy(dst + l * (size_t)stride, src + l * (size_t)stride, row_bytes);
            }
        } else {
            for (size_t l = lines; l-- > 0;) {
                memcpy(dst + l * (size_t)stride, src + l * (size_t)stride, row_bytes);
            }
        }
    }
}

static bool paint_moves(
    const struct wui_tk_grid_renderer *gr, wui_tk_plan_output *out,
    const uint16_t *reach, int rows, int cols, int cw, int ch, int width) {
    if (!out->n_moves || gr->scroll_mode == GRID_SCROLL_MOVE) {
        return false;
    }
    if (gr->scroll_mode == GRID_SCROLL_AUTO) {
        if (gr->threads <= 0 || gr->pool_failed) {
            return false;
        }
        int64_t moved = 0;
        for (int i = 0; i < out->n_moves; i++) {
            moved += out->moves[i].count;
        }
        if (moved * (int64_t)cols < WUI_TK_POOL_SERIAL_CELLS) {
            return false;
        }
        /* Measure real move bandwidth first, then run warm parallel scroll
         * probes past the 2-hit cell-cache promotion frame so paint_ps reflects
         * steady-state L0-hit throughput. */
        if (!gr->move_ps) {
            return false;
        }
        if (gr->paint_samples >= 2 && gr->paint_ps) {
            int64_t painted = 0;
            for (int i = 0; i < rows; i++) {
                painted += (out->rows[i].op == WUI_TK_PLAN_PAINT) ? 1 : 0;
            }
            int64_t win_cells = 0, keep_win_cells = 0;
            int64_t win_jobs = 0, keep_win_jobs = 0;
            for (int i = 0; i < out->n_windows; i++) {
                const wui_tk_plan_window *w = &out->windows[i];
                if (w->row >= rows) {
                    continue;
                }
                bool is_move = (out->rows[w->row].op == WUI_TK_PLAN_MOVE);
                int src = is_move ? out->rows[w->row].src : w->row;
                int64_t wc = (w->x.x1 - w->x.x0 + 2 * (int)reach[src]) / cw + 2;
                win_cells += wc;
                win_jobs++;
                if (!is_move) {
                    keep_win_cells += wc;
                    keep_win_jobs++;
                }
            }
            int64_t pool_workers = gr->pool ? gr->n_workers : (1 + gr->threads);
            int64_t move_jobs = painted + win_jobs;
            int64_t move_cells = painted * (int64_t)cols + win_cells;
            int64_t threads_move = (move_jobs <= 1 || move_cells < WUI_TK_POOL_SERIAL_CELLS)
                ? 1
                : (move_jobs < pool_workers ? move_jobs : pool_workers);
            int64_t paint_jobs = moved + painted + keep_win_jobs;
            int64_t paint_cells = (moved + painted) * (int64_t)cols + keep_win_cells;
            int64_t threads_paint = (paint_jobs <= 1 || paint_cells < WUI_TK_POOL_SERIAL_CELLS)
                ? 1
                : (paint_jobs < pool_workers ? paint_jobs : pool_workers);
            int64_t moved_bytes = moved * (int64_t)ch * (int64_t)width *
                                  (int64_t)sizeof(uint32_t);
            int64_t move_est = moved_bytes * gr->move_ps +
                               move_cells * gr->paint_ps / threads_move;
            int64_t paint_est = paint_cells * gr->paint_ps / threads_paint;
            if (10 * paint_est >= 9 * move_est) {
                return false;
            }
        }
    }
    for (int i = 0; i < rows; i++) {
        if (out->rows[i].op == WUI_TK_PLAN_MOVE) {
            out->rows[i] = (wui_tk_plan_row){ .op = WUI_TK_PLAN_PAINT };
        }
    }
    out->n_moves = 0;
    int n = 0;
    for (int i = 0; i < out->n_windows; i++) {
        const wui_tk_plan_window *w = &out->windows[i];
        if (w->row >= rows || out->rows[w->row].op != WUI_TK_PLAN_PAINT) {
            out->windows[n++] = *w;
        }
    }
    out->n_windows = n;
    return true;
}

struct walk_reserve {
    int cols;
    _Atomic bool failed;
};

static void walk_reserve_run(void *ctx, int worker) {
    struct walk_reserve *w = (struct walk_reserve *)ctx;
    (void)worker;
    if (!wui_tk_grid_walk_reserve(w->cols)) {
        atomic_store_explicit(&w->failed, true, memory_order_relaxed);
    }
}

static void reserve_walk(struct wui_tk_grid_renderer *gr, int cols) {
    if (cols <= gr->walk_cols) {
        return;
    }
    struct walk_reserve w = { .cols = cols };
    wui_tk_pool_each(gr->pool, walk_reserve_run, &w);
    if (!atomic_load_explicit(&w.failed, memory_order_relaxed)) {
        gr->walk_cols = cols;
    }
}

struct phase {
    const struct wui_tk_grid_renderer *gr;
    const struct wui_tk_raster_frame *rf;
    const struct wui_tk_raster_job *jobs;
    int n_full;
    uint16_t *reach;
    _Atomic bool failed;
};

static void phase_run(void *ctx, int worker, int begin, int end) {
    struct phase *p = (struct phase *)ctx;
    struct wui_tk_raster_worker *w = &p->gr->workers[worker];
    for (int i = begin; i < end; i++) {
        int reach = p->gr->row(p->rf, w, &p->jobs[i]);
        if (reach < 0) {
            atomic_store_explicit(&p->failed, true, memory_order_relaxed);
            continue;
        }
        if (i < p->n_full) {
            p->reach[p->jobs[i].row] =
                (uint16_t)(reach > UINT16_MAX ? UINT16_MAX : reach);
        }
    }
}

struct background_walk {
    const struct wui_tk_grid_renderer *gr;
    uint32_t *pixels;
    wui_tk_rect2i clip;
    wui_tk_vec2i origin, cell;
    int stride;
    uint32_t base;
};

static void background_run(void *ud, int32_t first, int32_t end, uint32_t color) {
    const struct background_walk *w = (const struct background_walk *)ud;
    if (color == w->base) {
        return;
    }
    wui_tk_rect2i rect = wui_tk_rect2i_make(
        w->origin.x + first * w->cell.x, w->origin.y,
        (end - first) * w->cell.x, w->cell.y);
    rect = wui_tk_rect2i_intersect(rect, w->clip);
    if (!wui_tk_rect2i_is_empty(rect)) {
        fill_rect(w->gr, w->pixels, w->stride, rect, color);
    }
}

static void background_cell(
    void *ud, int32_t col, const wui_tk_grid_cell *cell,
    const wui_tk_grid_glyph_ref *ref) {
    (void)ref;
    background_run(ud, col, col + 1, cell->bg);
}

static int32_t background_text(
    void *ud, int32_t first, int32_t end, uint32_t fg, uint32_t bg,
    uint16_t style, const uint32_t *text, int32_t stride) {
    (void)fg; (void)style; (void)text; (void)stride;
    background_run(ud, first, end, bg);
    return end;
}

static int32_t background_span(
    void *ud, int32_t first, int32_t end, uint32_t fg, uint32_t bg,
    const uint64_t *ids) {
    (void)fg; (void)ids;
    background_run(ud, first, end, bg);
    return end;
}

static void paint_cell_backgrounds(
    struct background_walk *w, const wui_tk_grid_view *grid,
    wui_tk_font_instance *font, int cols, int rows) {
    const wui_tk_grid_walk_sink sink = {
        .cell = background_cell,
        .run = background_run,
        .text = background_text,
        .span = background_span,
        .ctx = w,
    };
    int cw = w->cell.x;
    int32_t total = grid->cells.x;
    for (int y = 0; y < rows; y++, w->origin.y += w->cell.y) {
        bool wide = grid->ops->line_size &&
                    grid->ops->line_size(grid->source, y) != WUI_TK_LINE_SINGLE;
        w->cell.x = wide ? 2 * cw : cw;
        int32_t row_cols = wide ? (total / 2 > 0 ? total / 2 : (total > 0 ? 1 : 0)) : total;
        int32_t c1 = wide ? wui_tk_max_i32(1, cols / 2) : cols;
        /* Background painting is best effort, so a failed row-buffer growth
         * skips the row instead of failing the frame. */
        (void)wui_tk_grid_walk_row_cols(
            font, grid, y, row_cols, 0, c1,
            WUI_TK_GRID_WALK_PEEK | WUI_TK_GRID_WALK_NO_SHAPE, &sink);
    }
}

#endif /* WUI_TK_ENABLE_CPU_RENDER */

static inline bool grid_font_eq(wui_tk_grid_font a, wui_tk_grid_font b) {
    bool same_pt = (a.size_pt == b.size_pt) || (a.size_pt <= 0 && b.size_pt <= 0);
    uint32_t sa = a.scale_120 ? a.scale_120 : 120u;
    uint32_t sb = b.scale_120 ? b.scale_120 : 120u;
    return same_pt && sa == sb;
}

wui_tk_grid_result wui_tk_grid_draw_exec(
    wui_tk_renderer *r, struct wui_tk_grid_renderer *gr,
    wui_tk_framebuffer *fb, const wui_tk_grid_frame *frame) {
    if (!r || !gr || !fb || !frame) {
        return (wui_tk_grid_result){0};
    }

    wui_tk_grid_surface *s = fb->history ? grid_surface_of(fb->history) : NULL;
    bool keep = (s != NULL);
    if (!s) {
        s = &gr->scratch;
    }
    const bool gpu_first = (fb->drawable || fb->acquire) && !frame->cpu_only;
    if (fb->size.x <= 0 || fb->size.y <= 0 || (!gpu_first && !pixels_ensure(fb))) {
        wui_tk_grid_surface_invalidate(s);
        return result_all(fb->size);
    }
    const wui_tk_vec2i canvas = fb->size;
    const int stride = canvas.x;

    const wui_tk_grid_view *grid_view = frame->grid;
    /* Resolve the UI font separately only when a UI scene is present with a
     * different normalized font descriptor than the grid. */
    wui_tk_grid_font gdesc = grid_view ? grid_view->font : (wui_tk_grid_font){0};
    wui_tk_font_instance *gfont = wui_tk_grid_font_resolve(
        gr->fonts, grid_view ? &grid_view->font : NULL);
    bool same_ui_font = !frame->ui || grid_font_eq(frame->ui_font, gdesc);
    wui_tk_font_instance *ufont = same_ui_font
        ? gfont
        : wui_tk_grid_font_resolve(gr->fonts, &frame->ui_font);

    wui_tk_rect2i grid = grid_view ? grid_view->rect : (wui_tk_rect2i){0};
    int cw = 0, ch = 0, cols = 0, rows = 0;
    bool has_grid = grid_view && grid_view->ops && gfont &&
                    grid.x >= 0 && grid.y >= 0 &&
                    wui_tk_rect2i_clip(&grid, canvas);
    if (has_grid) {
        const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(gfont);
        cw = m ? m->cell_w : 0;
        ch = m ? m->cell_h : 0;
        has_grid = cw > 0 && ch > 0;
    }
    if (has_grid) {
        cols = grid.width / cw < grid_view->cells.x ? grid.width / cw : grid_view->cells.x;
        rows = grid.height / ch < grid_view->cells.y ? grid.height / ch : grid_view->cells.y;
    } else {
        grid = (wui_tk_rect2i){0};
        grid_view = NULL;
    }

    wui_tk_grid_surface_key key = { .canvas = canvas, .base = frame->base };
    if (has_grid) {
        key.grid = grid;
        key.cells = grid_view->cells;
        key.cell = wui_tk_vec2i_make(cw, ch);
        key.font_version = wui_tk_font_instance_cache_key(gfont);
        key.palette_gen = grid_view->palette_gen;
        key.default_fg = grid_view->default_fg;
        key.default_bg = grid_view->default_bg;
        key.cursor_color = grid_view->cursor_color;
        key.selection_fg = grid_view->selection_fg;
        key.selection_bg = grid_view->selection_bg;
        key.reverse_video = grid_view->reverse_video;
        key.blink_on = grid_view->blink_on;
    }

    if (!frame_reserve(gr, rows) || !wui_tk_grid_surface_reserve(s, rows)) {
        wui_tk_grid_surface_invalidate(s);
        return result_all(canvas);
    }
    const wui_tk_scene *scene = frame->ui;
    bool scene_ok = scene && wui_tk_scene_is_valid(scene);
    bool scene_draws = scene_ok && scene->op_count > 0u;
    for (int i = 0; i < rows; i++) {
        gr->keys[i] = grid_view->ops->row_key(grid_view->source, i);
    }
    wui_tk_grid_plan_ui_ink(scene_draws ? scene : NULL, grid, ch, rows, gr->ui);

    uint64_t ufont_version = (same_ui_font && has_grid)
        ? key.font_version
        : (ufont ? wui_tk_font_instance_cache_key(ufont) : 0u);
    /* Pixel-space text runs render with the role-based font system, whose epoch changes
     * with attached faces, raster settings, display scale, fallback faces, and atlas
     * reclaims, none of which changes the cell-font cache key. */
    uint64_t text_epoch = 0u;
    if (gr->fonts && wui_tk_font_get_epoch(gr->fonts, &text_epoch) == WUI_TK_OK) {
        ufont_version = wui_tk_mix64(ufont_version ^ wui_tk_mix64(text_epoch));
    }
    const wui_tk_damage *ui_damage = frame->ui_damage;
    if ((scene && !scene_ok) || ufont_version != s->ui_font_version) {
        ui_damage = NULL;
    }
    const wui_tk_scene *graphics = frame->graphics;
    bool graphics_ok = graphics && wui_tk_scene_is_valid(graphics);
    bool behind_cells = has_grid && frame->behind_cells && wui_tk_scene_is_valid(frame->behind_cells);
    bool behind_text = has_grid && frame->behind_text && wui_tk_scene_is_valid(frame->behind_text);
    bool underlay = behind_cells || behind_text;
    bool invalid = !keep || !s->valid || fb->fresh || frame->repaint || gr->force_full ||
                   graphics_ok || underlay || !wui_tk_grid_surface_key_eq(&s->key, &key);

    wui_tk_plan_input in = {
        .canvas = canvas,
        .grid = grid,
        .old_keys = s->keys,
        .new_keys = gr->keys,
        .old_ui = s->ui,
        .ui_damage = ui_damage,
        .rows = rows,
        .ch = ch,
        .invalid = invalid,
    };
    wui_tk_plan_output out = {
        .rows = gr->ops,
        .moves = gr->moves,
        .windows = gr->windows,
    };
    wui_tk_grid_plan_frame(&in, &out);

    if (gpu_first) {
        (void)wui_tk_renderer_start_gpu(r);
        wui_tk_gpu_context *gpu = wui_tk_renderer_gpu(r);
        wui_tk_gpu_grid_frame gf = {
            .fonts = gr->fonts,
            .grid = grid_view,
            .graphics = frame->graphics,
            .behind_text = frame->behind_text,
            .behind_cells = frame->behind_cells,
            .ui = frame->ui,
            .ui_font = frame->ui_font,
            .ui_damage = frame->ui_damage,
            .base = frame->base,
            .repaint = frame->repaint,
        };
        switch (wui_tk_gpu_draw_grid_frame(gpu, fb, s, &gf)) {
        case WUI_TK_GPU_GRID_PRESENTED: {
            wui_tk_grid_surface_invalidate(s);
            wui_tk_grid_result res = result_all(canvas);
            res.presented = true;
            return res;
        }
        case WUI_TK_GPU_GRID_DROPPED:
            return (wui_tk_grid_result){0};
        case WUI_TK_GPU_GRID_UNUSED:
            break;
        }
    }

#ifndef WUI_TK_ENABLE_CPU_RENDER
    wui_tk_grid_surface_invalidate(s);
    return result_all(canvas);
#else
    if (!pixels_ensure(fb) || !cpu_ensure(gr)) {
        wui_tk_grid_surface_invalidate(s);
        return result_all(canvas);
    }
    uint32_t *px = fb->pixels;
    const bool cold = !s->valid || fb->fresh;

    bool painted_moves = paint_moves(gr, &out, s->reach, rows, cols, cw, ch, grid.width);
    if (out.n_moves) {
        int64_t moved_rows = 0;
        for (int i = 0; i < out.n_moves; i++) {
            moved_rows += out.moves[i].count;
        }
        int64_t moved_bytes = moved_rows * (int64_t)ch * (int64_t)grid.width *
                              (int64_t)sizeof(uint32_t);
        bool sample_move = moved_bytes >= MOVE_SAMPLE_BYTES;
        uint64_t mt0 = sample_move ? wui_tk_time_now_ns() : 0;
        run_moves(px, stride, grid, ch, out.moves, out.n_moves);
        if (sample_move) {
            int64_t dt = elapsed_ps(mt0);
            int64_t sample = dt > 0 ? dt / moved_bytes : MOVE_PS_PER_BYTE_PRIOR;
            if (sample < 1) {
                sample = 1;
            }
            gr->move_ps = gr->move_ps ? (3 * gr->move_ps + sample) / 4 : sample;
        }
    }

    int n_jobs = 0, n_full = 0;
    long cells = 0;
    for (int i = 0; i < rows; i++) {
        switch (out.rows[i].op) {
        case WUI_TK_PLAN_PAINT:
            gr->jobs[n_jobs++] = (struct wui_tk_raster_job){ .row = i, .x1 = grid.width };
            cells += cols;
            break;
        case WUI_TK_PLAN_KEEP:
            gr->reach[i] = s->reach[i];
            break;
        case WUI_TK_PLAN_MOVE:
            gr->reach[i] = s->reach[out.rows[i].src];
            break;
        }
    }
    n_full = n_jobs;
    wui_tk_rect2i margin = wui_tk_rect2i_make(
        grid.x, grid.y + rows * ch, grid.width, grid.height - rows * ch);
    if (underlay) {
        fill_rect(gr, px, stride, grid, grid_view->default_bg);
        if (behind_cells) {
            wui_tk_render_scene_cpu_clipped(
                frame->behind_cells, gr->fonts, &frame->ui_font, px, canvas.x, canvas.y, stride, grid);
        }
        reserve_walk(gr, grid_view->cells.x);
        struct background_walk bg = {
            .gr = gr,
            .pixels = px,
            .clip = grid,
            .origin = wui_tk_rect2i_pos(grid),
            .cell = wui_tk_vec2i_make(cw, ch),
            .stride = stride,
            .base = grid_view->default_bg,
        };
        paint_cell_backgrounds(&bg, grid_view, gfont, cols, rows);
        if (behind_text) {
            wui_tk_render_scene_cpu_clipped(
                frame->behind_text, gr->fonts, &frame->ui_font, px, canvas.x, canvas.y, stride, grid);
        }
    } else if (out.all) {
        fill_rect(gr, px, stride, margin, has_grid ? grid_view->default_bg : frame->base);
    }
    for (int i = 0; i < out.n_windows; i++) {
        const wui_tk_plan_window *win = &out.windows[i];
        if (win->row >= rows) {
            wui_tk_rect2i q = margin;
            q.x = grid.x + win->x.x0;
            q.width = win->x.x1 - win->x.x0;
            fill_rect(gr, px, stride, q, has_grid ? grid_view->default_bg : frame->base);
            continue;
        }
        int src = out.rows[win->row].op == WUI_TK_PLAN_MOVE ? out.rows[win->row].src : win->row;
        gr->jobs[n_jobs++] = (struct wui_tk_raster_job){
            .row = win->row, .x0 = win->x.x0, .x1 = win->x.x1, .reach = s->reach[src],
        };
        cells += (win->x.x1 - win->x.x0 + 2 * (int)s->reach[src]) / cw + 2;
    }
    if (n_jobs) {
        if (n_jobs > 1 && cells >= WUI_TK_POOL_SERIAL_CELLS) {
            cpu_pool_ensure(gr);
        }
        const struct wui_tk_decor_set *decor =
            wui_tk_decor_get(gr->decor, wui_tk_font_instance_metrics(gfont));
        uint32_t l0_fg = grid_view->reverse_video ? grid_view->default_bg : grid_view->default_fg;
        uint32_t l0_bg = grid_view->reverse_video ? grid_view->default_fg : grid_view->default_bg;
        bool serial = n_jobs <= 1 || cells < WUI_TK_POOL_SERIAL_CELLS || !gr->pool;
        int n_cache = serial ? 1 : gr->n_workers;
        struct wui_tk_cell_class *klass = underlay ? NULL :
            wui_tk_cell_cache_begin(
                gr->cache, key.cell, key.font_version, l0_fg, l0_bg,
                cells > INT32_MAX ? INT32_MAX : (int)cells,
                gr->cache_workers, n_cache);
        struct wui_tk_raster_frame rf = {
            .font = gfont,
            .grid = grid_view,
            .decor = decor,
            .cache = klass,
            .font_version = key.font_version,
            .origin = px + (size_t)grid.y * (size_t)stride + grid.x,
            .stride = stride,
            .cw = cw,
            .ch = ch,
            .cols = cols,
            .width = grid.width,
            .preserve_background = underlay,
        };
        struct phase ph = {
            .gr = gr, .rf = &rf, .jobs = gr->jobs, .n_full = n_full, .reach = gr->reach,
        };
        reserve_walk(gr, grid_view->cells.x);
        /* Exclude cold, serial, and window-mixed frames so paint_ps tracks warm
         * parallel full-row throughput accurately. */
        bool sample_paint = !cold && !serial && cells >= PAINT_SAMPLE_CELLS &&
                            (n_jobs == n_full || (painted_moves && gr->paint_samples < 2));
        uint64_t t0 = sample_paint ? wui_tk_time_now_ns() : 0;
        if (!serial) {
            wui_tk_glyph_cache_set_parallel(gr->fonts, true);
        }
        int grain = serial ? n_jobs : (n_jobs >= 4 * gr->n_workers ? 2 : 1);
        wui_tk_pool_run(gr->pool, n_jobs, grain, phase_run, &ph);
        if (!serial) {
            wui_tk_glyph_cache_set_parallel(gr->fonts, false);
        }
        if (atomic_load_explicit(&ph.failed, memory_order_relaxed)) {
            /* A failed row buffer left rows unpainted; keep the history
             * incomplete so the next frame repaints them. */
            wui_tk_grid_surface_invalidate(s);
            return result_all(canvas);
        }
        if (sample_paint) {
            int active_workers = n_jobs < gr->n_workers ? n_jobs : gr->n_workers;
            int64_t dt = elapsed_ps(t0);
            if (dt > 0) {
                int64_t sample = dt * active_workers / cells;
                if (sample < 1) {
                    sample = 1;
                }
                if (gr->paint_samples < 2) {
                    gr->paint_ps = sample;
                    gr->paint_samples++;
                } else {
                    gr->paint_ps = (3 * gr->paint_ps + sample) / 4;
                }
            }
        }
        if (!serial) {
            wui_tk_raster_workers_balance(gr->workers, gr->n_workers);
        }
        wui_tk_cell_cache_publish(gr->cache, klass, gr->cache_workers, n_cache);
    }

    if (graphics_ok) {
        wui_tk_render_scene_cpu_clipped(
            graphics, gr->fonts, &frame->ui_font, px, canvas.x, canvas.y, stride, grid);
    }
    wui_tk_rect2i bounds = wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), canvas);
    if (scene_draws && scene->scope_count > 0u) {
        bounds = wui_tk_scene_bounds_px(scene);
    }
    if (wui_tk_damage_is_all(&out.ui)) {
        out.ui = (wui_tk_damage){
            .rects = { wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), canvas) },
            .count = 1,
        };
    }
    for (int i = 0; i < out.ui.count; i++) {
        wui_tk_rect2i q = out.ui.rects[i];
        if (!wui_tk_rect2i_clip(&q, canvas)) {
            continue;
        }
        fill_outside(gr, px, stride, q, grid, frame->base);
        wui_tk_rect2i p = wui_tk_rect2i_intersect(q, bounds);
        if (scene_draws && !wui_tk_rect2i_is_empty(p)) {
            wui_tk_render_scene_cpu_clipped(
                scene, gr->fonts, &frame->ui_font, px, canvas.x, canvas.y, stride, p);
        }
    }

    if (n_jobs || graphics_ok || underlay || (out.ui.count > 0 && scene_draws)) {
        wui_tk_glyph_cache_flush_frame(gr->fonts);
    }
    if (keep && !graphics_ok && !underlay) {
        wui_tk_grid_surface_commit(s, &key, rows, gr->keys, gr->ui, gr->reach);
        s->ui_font_version = ufont_version;
    } else {
        wui_tk_grid_surface_invalidate(s);
    }

    wui_tk_grid_result res = { .damage = out.damage };
    if (wui_tk_damage_is_all(&res.damage) && res.damage.count == 0) {
        res.damage.rects[0] = wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), canvas);
        res.damage.count = 1;
    }
    if (fb->drawable || fb->acquire) {
        (void)wui_tk_renderer_start_gpu(r);
        wui_tk_gpu_context *gpu = wui_tk_renderer_gpu(r);
        res.presented =
            (wui_tk_gpu_present_pixels(gpu, s, fb, &res.damage) == WUI_TK_GPU_GRID_PRESENTED);
    }
    return res;
#endif /* WUI_TK_ENABLE_CPU_RENDER */
}

bool wui_tk_grid_cursor_band_exec(
    struct wui_tk_grid_renderer *gr, const wui_tk_grid_view *grid,
    int32_t row, int32_t span_begin, int32_t span_cols,
    uint32_t *out, size_t max_px, int32_t *out_w, int32_t *out_h) {
#ifndef WUI_TK_ENABLE_CPU_RENDER
    (void)gr; (void)grid; (void)row; (void)span_begin; (void)span_cols;
    (void)out; (void)max_px; (void)out_w; (void)out_h;
    return false;
#else
    if (!gr || !grid || !grid->ops || !out || !out_w || !out_h ||
        span_cols < 1 || span_cols > 2 || span_begin < 0 ||
        span_begin + span_cols > grid->cells.x || row < 0 || row >= grid->cells.y ||
        (grid->ops->line_size && grid->ops->line_size(grid->source, row) != WUI_TK_LINE_SINGLE)) {
        return false;
    }
    wui_tk_font_instance *gfont = wui_tk_grid_font_resolve(gr->fonts, &grid->font);
    if (!gfont) {
        return false;
    }
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(gfont);
    if (!m || m->cell_w <= 0 || m->cell_h <= 0) {
        return false;
    }
    const int cw = m->cell_w, ch = m->cell_h;
    const int x0 = span_begin * cw, width = span_cols * cw;
    size_t need = (size_t)width * (size_t)ch;
    if (need > max_px) {
        return false;
    }

    if (!gr->decor) {
        gr->decor = wui_tk_decor_cache_create();
    }
    if (!gr->cursor_worker) {
        size_t bytes = (sizeof(*gr->cursor_worker) + 63u) & ~(size_t)63u;
        gr->cursor_worker = worker_alloc(bytes);
        if (gr->cursor_worker) {
            memset(gr->cursor_worker, 0, bytes);
        }
    }
    size_t band_px = (size_t)x0 + need;
    if (band_px > gr->cursor_band_px) {
        uint32_t *band = (uint32_t *)realloc(gr->cursor_band, band_px * sizeof(*band));
        if (band) {
            gr->cursor_band = band;
            gr->cursor_band_px = band_px;
        }
    }
    if (!gr->decor || !gr->cursor_worker || band_px > gr->cursor_band_px) {
        return false;
    }

    struct wui_tk_raster_frame rf = {
        .font = gfont,
        .grid = grid,
        .decor = wui_tk_decor_get(gr->decor, m),
        .font_version = wui_tk_font_instance_cache_key(gfont),
        .origin = gr->cursor_band,
        .stride = width,
        .cw = cw,
        .ch = ch,
        .cols = grid->cells.x,
        .width = grid->cells.x * cw,
        .row0 = row,
    };
    struct wui_tk_raster_job job = {
        .row = row,
        .x0 = x0,
        .x1 = x0 + width,
        .reach = rf.width,
    };
    (void)wui_tk_grid_walk_reserve(grid->cells.x);
    int reach = gr->row(&rf, gr->cursor_worker, &job);
    wui_tk_glyph_cache_flush_frame(gr->fonts);
    if (reach < 0) {
        return false;
    }

    memcpy(out, gr->cursor_band + x0, need * sizeof(*out));
    *out_w = width;
    *out_h = ch;
    return true;
#endif
}

#endif /* WUI_TK_ENABLE_CELL_GRID */
