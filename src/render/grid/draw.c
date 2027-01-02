/* Incremental cell-grid frame renderer adapted from wsap-framework. */

#define _GNU_SOURCE
#include "render/internal/grid_draw.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "font/spi/cell.h"
#include "render/internal/grid_walk.h"
#include "render/internal/session.h"
#include "scene/spi/text_run.h"
#include "wui_tk/font.h"
#include "wui_tk/gpu.h"
#include "wui_tk/render.h"
#include "wui_tk/scene.h"

#ifdef WUI_TK_ENABLE_CPU_RENDER
#include "render/cpu/blend.h"
#include "render/cpu/cell_cache.h"
#include "render/cpu/decor.h"
#include "render/cpu/image_source.h"
#include "render/internal/ink.h"
#include "render/cpu/isa.h"
#include "render/cpu/kernels.h"
#include "render/cpu/pool.h"
#include "render/cpu/raster.h"
#endif

#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) && defined(WUI_TK_ENABLE_CPU_RENDER)
#  include <malloc.h>
#endif

#define MOVE_FS_PER_BYTE_PRIOR 18000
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
    uint32_t *slot_scratch;
    size_t slot_scratch_px;
#endif
    int64_t paint_ps;
    int64_t move_fs;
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

#define WUI_TK_GRID_SLOT_CACHE_LIMIT 256u

struct slot_history {
    wui_tk_grid_surface surface;
    wui_tk_rect2i grid_rect;
    wui_tk_rect2i slot_clip;
    int32_t r0;
    int32_t r1;
    bool has_meta;
};

struct grid_history {
    wui_tk_grid_surface main;
    struct slot_history *slots;
    uint32_t slot_cap;
    uint32_t slot_count;
    uint64_t image_revision;
};

static void grid_history_destroy(void *data) {
    struct grid_history *gh = (struct grid_history *)data;
    wui_tk_grid_surface_release(&gh->main);
    for (uint32_t i = 0u; i < gh->slot_cap; i++) {
        wui_tk_grid_surface_release(&gh->slots[i].surface);
    }
    free(gh->slots);
    free(gh);
}

static struct grid_history *grid_history_of(wui_tk_framebuffer_history *h) {
    if (!h) {
        return NULL;
    }
    if (h->data) {
        return h->destroy == grid_history_destroy ? (struct grid_history *)h->data : NULL;
    }
    struct grid_history *gh = (struct grid_history *)calloc(1u, sizeof(*gh));
    if (!gh) {
        return NULL;
    }
    wui_tk_grid_surface_init(&gh->main);
    h->data = gh;
    h->destroy = grid_history_destroy;
    return gh;
}

static struct slot_history *grid_slot_history_of(struct grid_history *gh, uint32_t slot) {
    if (!gh || slot >= WUI_TK_GRID_SLOT_CACHE_LIMIT) {
        return NULL;
    }
    if (slot >= gh->slot_cap) {
        uint32_t cap = slot + 1u;
        struct slot_history *p = (struct slot_history *)realloc(
            gh->slots, (size_t)cap * sizeof(*p));
        if (!p) {
            return NULL;
        }
        for (uint32_t i = gh->slot_cap; i < cap; i++) {
            memset(&p[i], 0, sizeof(p[i]));
            wui_tk_grid_surface_init(&p[i].surface);
        }
        gh->slots = p;
        gh->slot_cap = cap;
    }
    return &gh->slots[slot];
}

static wui_tk_grid_result result_all(wui_tk_vec2i canvas) {
    wui_tk_grid_result res = {0};
    wui_tk_damage_add_all(&res.damage);
    if (canvas.x > 0 && canvas.y > 0) {
        wui_tk_damage_add(&res.damage, wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), canvas));
    }
    return res;
}

static wui_tk_grid_result grid_draw_failed(
    wui_tk_grid_surface *surface, wui_tk_vec2i canvas,
    struct wui_tk_grid_trace *trace, const char *reason) {
    wui_tk_grid_surface_invalidate(surface);
    if (trace) {
        trace->skip_reason = reason;
    }
    return result_all(canvas);
}

static bool pixels_ensure(wui_tk_framebuffer *fb) {
    if (!fb->pixels && fb->acquire_pixels) {
        fb->pixels = fb->acquire_pixels(fb->acquire_pixels_ud, fb->size);
    }
    return fb->pixels != NULL;
}

#ifdef WUI_TK_ENABLE_CPU_RENDER

static void *worker_alloc(size_t bytes) {
    size_t align = WUI_TK_RASTER_WORKER_ALIGN;
    size_t size = (bytes + align - 1u) & ~(align - 1u);
#ifdef _WIN32
    return _aligned_malloc(size, align);
#else
    return aligned_alloc(align, size);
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
    free(gr->slot_scratch);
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

struct move_ctx {
    uint32_t *px;
    int stride;
    wui_tk_rect2i grid;
    int ch;
    const wui_tk_plan_move *moves;
    int n_moves;
    int n_stripes;
};

/* Partitions [0, grid.width) at 32-pixel (128-byte) boundaries so parallel workers
 * do not false-share cache lines while copying disjoint vertical stripes. */
static int move_stripe_x(wui_tk_rect2i grid, int s, int n_stripes) {
    if (s <= 0) {
        return 0;
    }
    if (s >= n_stripes) {
        return grid.width;
    }
    int raw = (int)(((int64_t)grid.width * s) / n_stripes);
    int x = ((grid.x + raw + 16) & ~31) - grid.x;
    if (x < 0) {
        x = 0;
    } else if (x > grid.width) {
        x = grid.width;
    }
    return x;
}

static inline void move_copy_row(uint32_t *dst, const uint32_t *src, int n) {
#if defined(WUI_TK_KERNEL_NEON)
    int x = 0;
    for (; x + 32 <= n; x += 32) {
        uint32x4_t v0 = vld1q_u32(src + x);
        uint32x4_t v1 = vld1q_u32(src + x + 4);
        uint32x4_t v2 = vld1q_u32(src + x + 8);
        uint32x4_t v3 = vld1q_u32(src + x + 12);
        uint32x4_t v4 = vld1q_u32(src + x + 16);
        uint32x4_t v5 = vld1q_u32(src + x + 20);
        uint32x4_t v6 = vld1q_u32(src + x + 24);
        uint32x4_t v7 = vld1q_u32(src + x + 28);
        vst1q_u32(dst + x, v0);
        vst1q_u32(dst + x + 4, v1);
        vst1q_u32(dst + x + 8, v2);
        vst1q_u32(dst + x + 12, v3);
        vst1q_u32(dst + x + 16, v4);
        vst1q_u32(dst + x + 20, v5);
        vst1q_u32(dst + x + 24, v6);
        vst1q_u32(dst + x + 28, v7);
    }
    for (; x + 8 <= n; x += 8) {
        uint32x4_t v0 = vld1q_u32(src + x);
        uint32x4_t v1 = vld1q_u32(src + x + 4);
        vst1q_u32(dst + x, v0);
        vst1q_u32(dst + x + 4, v1);
    }
    for (; x < n; x++) {
        dst[x] = src[x];
    }
#else
    memcpy(dst, src, (size_t)n * sizeof(*dst));
#endif
}

static void move_stripe_run(void *ctx, int worker, int begin, int end) {
    (void)worker;
    const struct move_ctx *mc = (const struct move_ctx *)ctx;
    int x0 = move_stripe_x(mc->grid, begin, mc->n_stripes);
    int x1 = move_stripe_x(mc->grid, end, mc->n_stripes);
    if (x0 >= x1) {
        return;
    }
    int n_px = x1 - x0;
    size_t stride = (size_t)mc->stride;
    for (int i = 0; i < mc->n_moves; i++) {
        const wui_tk_plan_move *m = &mc->moves[i];
        if (m->dst == m->src) {
            continue;
        }
        size_t lines = (size_t)m->count * (size_t)mc->ch;
        uint32_t *dst = mc->px + ((size_t)mc->grid.y + (size_t)m->dst * (size_t)mc->ch) * stride +
                        mc->grid.x + x0;
        const uint32_t *src =
            mc->px + ((size_t)mc->grid.y + (size_t)m->src * (size_t)mc->ch) * stride +
            mc->grid.x + x0;
        if (m->dst < m->src) {
            for (size_t l = 0; l < lines; l++) {
                move_copy_row(dst + l * stride, src + l * stride, n_px);
            }
        } else {
            for (size_t l = lines; l-- > 0;) {
                move_copy_row(dst + l * stride, src + l * stride, n_px);
            }
        }
    }
}

static void run_moves(
    const struct wui_tk_grid_renderer *gr, uint32_t *px, int stride, wui_tk_rect2i grid, int ch,
    const wui_tk_plan_move *moves, int n, int64_t moved_bytes) {
    if (gr->pool && gr->n_workers > 1 && grid.width >= 128 && moved_bytes >= MOVE_SAMPLE_BYTES) {
        struct move_ctx mc = {
            .px = px,
            .stride = stride,
            .grid = grid,
            .ch = ch,
            .moves = moves,
            .n_moves = n,
            .n_stripes = gr->n_workers,
        };
        wui_tk_pool_run(gr->pool, mc.n_stripes, 1, move_stripe_run, &mc);
        return;
    }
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
        /* Distinct source and destination rows cannot overlap on one scanline,
         * so a non-overlapping row copy is safe in the direction-ordered loop. */
        if (m->dst < m->src) {
            for (size_t l = 0; l < lines; l++) {
                move_copy_row(dst + l * (size_t)stride, src + l * (size_t)stride, grid.width);
            }
        } else {
            for (size_t l = lines; l-- > 0;) {
                move_copy_row(dst + l * (size_t)stride, src + l * (size_t)stride, grid.width);
            }
        }
    }
}

static bool image_rect_opaque(
    const uint32_t *pixels, int32_t stride, int32_t x0, int32_t y0, int32_t w, int32_t h) {
    for (int32_t y = 0; y < h; y++) {
        const uint32_t *s = pixels + (size_t)(y0 + y) * (size_t)stride + x0;
        int32_t x = 0;
#if defined(WUI_TK_KERNEL_NEON)
        for (; x + 16 <= w; x += 16) {
            uint32x4_t a0 = vandq_u32(vld1q_u32(s + x), vld1q_u32(s + x + 4));
            uint32x4_t a1 = vandq_u32(vld1q_u32(s + x + 8), vld1q_u32(s + x + 12));
            if (vminvq_u32(vandq_u32(a0, a1)) < 0xFF000000u) {
                return false;
            }
        }
        for (; x + 4 <= w; x += 4) {
            if (vminvq_u32(vld1q_u32(s + x)) < 0xFF000000u) {
                return false;
            }
        }
#endif
        for (; x < w; x++) {
            if ((s[x] >> 24) != 255u) {
                return false;
            }
        }
    }
    return true;
}

static void subtract_opaque_rect(
    wui_tk_rect2i cov, wui_tk_rect2i grid, int rows, int ch,
    wui_tk_plan_window *windows, int *n_windows) {
    cov = wui_tk_rect2i_intersect(cov, grid);
    if (wui_tk_rect2i_is_empty(cov)) {
        return;
    }
    int32_t rx0 = cov.x - grid.x;
    int32_t rx1 = cov.x + cov.width - grid.x;
    int out_n = 0;
    for (int i = 0; i < *n_windows; i++) {
        wui_tk_plan_window win = windows[i];
        int32_t y0 = win.row < rows ? grid.y + win.row * ch : grid.y + rows * ch;
        int32_t y1 = win.row < rows ? y0 + ch : grid.y + grid.height;
        if (cov.y <= y0 && cov.y + cov.height >= y1) {
            if (rx0 <= win.x.x0 && rx1 >= win.x.x1) {
                continue;
            }
            if (rx0 <= win.x.x0 && rx1 > win.x.x0) {
                win.x.x0 = rx1;
            } else if (rx0 < win.x.x1 && rx1 >= win.x.x1) {
                win.x.x1 = rx0;
            }
        }
        if (win.x.x0 < win.x.x1) {
            windows[out_n++] = win;
        }
    }
    *n_windows = out_n;
}

/* Drops or trims underlay window spans that an unclipped, 100% opaque op in scene
 * will overwrite completely during the subsequent UI pass. Leaves out.damage and
 * retained UI ink unchanged so future frames still repaint uncovered areas. */
static void clip_windows_opaque_scene(
    const wui_tk_scene *scene, wui_tk_rect2i canvas, wui_tk_rect2i grid, int rows, int ch,
    const wui_tk_damage *ui, wui_tk_plan_window *windows, int *n_windows) {
    if (!scene || *n_windows <= 0 || wui_tk_rect2i_is_empty(grid)) {
        return;
    }
    bool ui_all = wui_tk_damage_is_all(ui);
    if (!ui_all && ui->count <= 0) {
        return;
    }
    wui_tk_rect2i bounds = scene->scope_count > 0u ? wui_tk_scene_bounds_px(scene) : canvas;
    wui_tk_rect2i active = wui_tk_rect2i_intersect(canvas, bounds);
    if (wui_tk_rect2i_is_empty(active)) {
        return;
    }

    wui_tk_rect2i stack[32];
    uint32_t depth = 0u;
    uint32_t rclip_depths[16];
    uint32_t rclip_count = 0u;

    for (uint32_t i = 0u; i < scene->op_count && *n_windows > 0; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (!(op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)) {
            continue;
        }
        if (op->kind == WUI_TK_OP_PUSH_CLIP) {
            if (depth < 32u) {
                stack[depth] = active;
            }
            depth++;
            active = wui_tk_rect2i_intersect(active, op->bounds_px);
            bool any_r = op->corner_radii[0] > 0.0f || op->corner_radii[1] > 0.0f ||
                         op->corner_radii[2] > 0.0f || op->corner_radii[3] > 0.0f;
            if (any_r) {
                if (rclip_count >= 16u) {
                    return;
                }
                rclip_depths[rclip_count++] = depth;
            }
            continue;
        }
        if (op->kind == WUI_TK_OP_POP_CLIP) {
            if (depth > 0u) {
                while (rclip_count > 0u && rclip_depths[rclip_count - 1u] >= depth) {
                    rclip_count--;
                }
                depth--;
                if (depth < 32u) {
                    active = stack[depth];
                } else {
                    return;
                }
            }
            continue;
        }
        if (depth > 32u || rclip_count > 0u || wui_tk_rect2i_is_empty(active)) {
            continue;
        }

        wui_tk_rect2i opaque_r = wui_tk_rect2i_make(0, 0, 0, 0);
        if (op->kind == WUI_TK_OP_RECT && !(op->flags & WUI_TK_OP_FLAG_RECT_F) &&
            isfinite(op->corner_radii[0]) && op->corner_radii[0] < 1.0f && op->color0.a == 255u &&
            (op->blend == WUI_TK_BLEND_PREMUL || op->blend == WUI_TK_BLEND_NONE)) {
            opaque_r = wui_tk_rect2i_intersect(op->bounds_px, active);
        } else if (op->kind == WUI_TK_OP_BLEND_RECT && op->opacity == 255u &&
                   (op->blend == WUI_TK_BLEND_PREMUL || op->blend == WUI_TK_BLEND_NONE)) {
            opaque_r = wui_tk_rect2i_intersect(op->bounds_px, active);
        } else if (op->kind == WUI_TK_OP_IMAGE &&
                   (op->flags & WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS) != 0u &&
                   (op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) == 0u &&
                   isfinite(op->corner_radii[0]) && op->corner_radii[0] < 1.0f &&
                   op->opacity >= 255u) {
            uint32_t tint = wui_tk_color_to_argb32(op->color0);
            const wui_tk_image_ref *img = (tint == 0u || tint == 0xFFFFFFFFu)
                ? wui_tk_scene_op_cpu_image(scene, op)
                : NULL;
            wui_tk_rect2i dst = op->bounds_px;
            wui_tk_rect2i uv = op->uv_px;
            if (img && img->pixels && img->size.x > 0 && img->size.y > 0 &&
                dst.width > 0 && dst.height > 0 &&
                dst.width == uv.width && dst.height == uv.height &&
                uv.x >= 0 && uv.y >= 0 &&
                uv.x + uv.width <= img->size.x && uv.y + uv.height <= img->size.y) {
                wui_tk_rect2i cand = wui_tk_rect2i_intersect(
                    wui_tk_rect2i_intersect(dst, active), grid);
                if (!wui_tk_rect2i_is_empty(cand)) {
                    int32_t min_y = cand.y + cand.height;
                    int32_t max_y = cand.y;
                    int32_t rx0 = cand.x - grid.x;
                    int32_t rx1 = cand.x + cand.width - grid.x;
                    for (int w = 0; w < *n_windows; w++) {
                        const wui_tk_plan_window *win = &windows[w];
                        int32_t y0 = win->row < rows ? grid.y + win->row * ch : grid.y + rows * ch;
                        int32_t y1 = win->row < rows ? y0 + ch : grid.y + grid.height;
                        if (cand.y <= y0 && cand.y + cand.height >= y1 &&
                            rx0 < win->x.x1 && rx1 > win->x.x0) {
                            if (y0 < min_y) min_y = y0;
                            if (y1 > max_y) max_y = y1;
                        }
                    }
                    if (min_y < max_y) {
                        int32_t sx0 = uv.x + (cand.x - dst.x);
                        int32_t sy0 = uv.y + (min_y - dst.y);
                        if (image_rect_opaque(img->pixels, img->size.x, sx0, sy0,
                                              cand.width, max_y - min_y)) {
                            opaque_r = wui_tk_rect2i_make(cand.x, min_y, cand.width, max_y - min_y);
                        }
                    }
                }
            }
        }
        if (wui_tk_rect2i_is_empty(opaque_r)) {
            continue;
        }
        if (ui_all) {
            subtract_opaque_rect(opaque_r, grid, rows, ch, windows, n_windows);
        } else {
            for (int j = 0; j < ui->count && *n_windows > 0; j++) {
                subtract_opaque_rect(wui_tk_rect2i_intersect(opaque_r, ui->rects[j]),
                                     grid, rows, ch, windows, n_windows);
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
        /* Measure real parallel move bandwidth first, then run warm parallel scroll
         * probes past the 2-hit cell-cache promotion frame so paint_ps reflects
         * steady-state L0-hit throughput. */
        if (!gr->move_fs) {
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
            /* gr->move_fs already reflects parallel striped move wall-clock rate. */
            int64_t move_est = (moved_bytes * gr->move_fs) / 1000 +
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

static wui_tk_rect2i scene_op_ink_px(const wui_tk_scene *scene, const wui_tk_scene_op *op) {
    if (op->kind == WUI_TK_OP_GRID_TEXT) {
        return wui_tk_scene_grid_text_ink(scene, op);
    }
    if (wui_tk_scene_op_is_text_run_px(op)) {
        return wui_tk_scene_text_run_ink(op);
    }
    if ((op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS) != 0u) {
        return op->bounds_px;
    }
    return wui_tk_rect2i_make(0, 0, 0, 0);
}

/* Computes horizontal ink spans across [0, vis_rows] from drawing ops at or after
 * op_start in scene, seeding the clip stack from op 0 so ancestor clips apply. */
static void plan_ui_ink_after(
    const wui_tk_scene *scene, uint32_t op_start, wui_tk_rect2i aligned_grid,
    int32_t ch, int32_t vis_rows, wui_tk_rect2i slot_clip,
    wui_tk_plan_span *out, bool *out_any) {
    *out_any = false;
    if (!out || vis_rows < 0) {
        return;
    }
    memset(out, 0, ((size_t)vis_rows + 1u) * sizeof(*out));
    if (!scene || op_start >= scene->op_count || wui_tk_rect2i_is_empty(slot_clip) || ch <= 0) {
        return;
    }
    wui_tk_rect2i stack[32];
    int32_t depth = 0;
    wui_tk_rect2i clip = slot_clip;
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (!(op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)) {
            continue;
        }
        if (op->kind == WUI_TK_OP_PUSH_CLIP) {
            if (depth < 32) {
                stack[depth] = clip;
                clip = wui_tk_rect2i_intersect(clip, op->bounds_px);
            }
            depth++;
            continue;
        }
        if (op->kind == WUI_TK_OP_POP_CLIP) {
            if (depth > 0 && --depth < 32) {
                clip = stack[depth];
            }
            continue;
        }
        if (i < op_start || wui_tk_rect2i_is_empty(clip) || !wui_tk_scene_op_draws(op)) {
            continue;
        }
        wui_tk_rect2i ink = wui_tk_rect2i_intersect(scene_op_ink_px(scene, op), clip);
        if (wui_tk_rect2i_is_empty(ink)) {
            continue;
        }
        int64_t grid_x0 = aligned_grid.x;
        int64_t grid_x1 = (int64_t)aligned_grid.x + aligned_grid.width;
        int64_t grid_y0 = aligned_grid.y;
        int64_t ix0 = ink.x;
        int64_t ix1 = (int64_t)ink.x + ink.width;
        int64_t iy0 = ink.y;
        int64_t iy1 = (int64_t)ink.y + ink.height;
        if (ix1 <= grid_x0 || ix0 >= grid_x1 || iy1 <= grid_y0) {
            continue;
        }
        int32_t x0 = (int32_t)(ix0 > grid_x0 ? ix0 - grid_x0 : 0);
        int32_t x1 = (int32_t)((ix1 < grid_x1 ? ix1 : grid_x1) - grid_x0);
        if (x1 <= x0) {
            continue;
        }
        *out_any = true;
        int64_t first64 = iy0 <= grid_y0 ? 0 : (iy0 - grid_y0) / ch;
        int64_t last64 = (iy1 - 1 - grid_y0) / ch;
        if (first64 > vis_rows) {
            first64 = vis_rows;
        }
        if (last64 < 0) {
            last64 = 0;
        }
        if (last64 > vis_rows) {
            last64 = vis_rows;
        }
        int32_t first_r = (int32_t)first64;
        int32_t last_r = (int32_t)last64;
        for (int32_t r = first_r; r <= last_r; r++) {
            if (wui_tk_plan_span_is_empty(out[r])) {
                out[r] = (wui_tk_plan_span){ x0, x1 };
            } else {
                if (x0 < out[r].x0) out[r].x0 = x0;
                if (x1 > out[r].x1) out[r].x1 = x1;
            }
        }
    }
}

static bool slot_scratch_ensure(struct wui_tk_grid_renderer *gr, size_t need_px) {
    if (need_px <= gr->slot_scratch_px && gr->slot_scratch) {
        return true;
    }
    uint32_t *p = (uint32_t *)realloc(gr->slot_scratch, need_px * sizeof(*p));
    if (!p) {
        return false;
    }
    gr->slot_scratch = p;
    gr->slot_scratch_px = need_px;
    return true;
}

static bool slot_row_needs_scratch(
    wui_tk_rect2i grid_rect, int32_t grid_w, int64_t row_y, int32_t ch,
    wui_tk_rect2i clip, wui_tk_vec2i canvas) {
    return grid_rect.x < 0 ||
           (int64_t)grid_rect.x + grid_w > canvas.x ||
           row_y < clip.y ||
           row_y + ch > (int64_t)clip.y + clip.height;
}

static int32_t slot_render_clipped_row(
    struct wui_tk_grid_renderer *gr, const struct wui_tk_raster_frame *base_rf,
    wui_tk_rect2i grid_rect, int32_t grid_w, wui_tk_rect2i clip,
    uint32_t *px, int32_t stride, const struct wui_tk_raster_job *job, bool *out_failed) {
    if (grid_w <= 0 || base_rf->ch <= 0 || (size_t)grid_w > SIZE_MAX / (size_t)base_rf->ch ||
        !slot_scratch_ensure(gr, (size_t)grid_w * (size_t)base_rf->ch)) {
        *out_failed = true;
        return 0;
    }
    struct wui_tk_raster_frame tmp = *base_rf;
    tmp.origin = gr->slot_scratch;
    tmp.stride = grid_w;
    tmp.width = grid_w;
    tmp.row0 = job->row;
    int reach = gr->row(&tmp, &gr->workers[0], job);
    if (reach < 0) {
        *out_failed = true;
        return 0;
    }
    int64_t row_y = (int64_t)grid_rect.y + (int64_t)job->row * base_rf->ch;
    int64_t clip_y1 = (int64_t)clip.y + clip.height;
    int64_t clip_x1 = (int64_t)clip.x + clip.width;
    int64_t y0_64 = row_y > clip.y ? row_y : clip.y;
    int64_t y1_64 = row_y + base_rf->ch < clip_y1 ? row_y + base_rf->ch : clip_y1;
    int64_t jx0 = (int64_t)grid_rect.x + wui_tk_max_i32(job->x0, 0);
    int64_t jx1 = (int64_t)grid_rect.x + wui_tk_min_i32(job->x1, grid_w);
    int64_t x0_64 = jx0 > clip.x ? jx0 : clip.x;
    int64_t x1_64 = jx1 < clip_x1 ? jx1 : clip_x1;
    if (x0_64 < x1_64 && y0_64 < y1_64) {
        size_t copy_bytes = (size_t)(x1_64 - x0_64) * sizeof(*px);
        size_t src_x = (size_t)(x0_64 - grid_rect.x);
        for (int64_t y = y0_64; y < y1_64; y++) {
            const uint32_t *src =
                gr->slot_scratch + (size_t)(y - row_y) * (size_t)grid_w + src_x;
            uint32_t *dst = px + (size_t)y * (size_t)stride + (size_t)x0_64;
            memcpy(dst, src, copy_bytes);
        }
    }
    return reach;
}

static bool slot_geom_of(
    struct wui_tk_grid_renderer *gr, const wui_tk_grid_view *gv, wui_tk_rect2i clip,
    wui_tk_font_instance **out_font, int32_t *out_cw, int32_t *out_ch,
    int32_t *out_cols, int32_t *out_r0, int32_t *out_r1, wui_tk_rect2i *out_fill) {
    if (!gv || !gv->ops || gv->cells.x <= 0 || gv->cells.y <= 0 ||
        wui_tk_rect2i_is_empty(clip)) {
        return false;
    }
    wui_tk_rect2i fill = wui_tk_rect2i_intersect(gv->rect, clip);
    if (wui_tk_rect2i_is_empty(fill)) {
        return false;
    }
    wui_tk_font_instance *gfont = wui_tk_grid_font_resolve(gr->fonts, &gv->font);
    const wui_tk_cell_metrics *m = gfont ? wui_tk_font_instance_metrics(gfont) : NULL;
    if (!m || m->cell_w <= 0 || m->cell_h <= 0) {
        return false;
    }
    int32_t cw = m->cell_w;
    int32_t ch = m->cell_h;
    int32_t cols = gv->rect.width / cw < gv->cells.x ? gv->rect.width / cw : gv->cells.x;
    int32_t r0 = 0;
    if (fill.y > gv->rect.y) {
        int64_t top = ((int64_t)fill.y - gv->rect.y) / ch;
        r0 = top > gv->cells.y ? gv->cells.y : (int32_t)top;
    }
    int64_t r1_64 = ((int64_t)fill.y + fill.height - gv->rect.y + ch - 1) / ch;
    int32_t r1 = r1_64 <= r0 ? r0 : (r1_64 > gv->cells.y ? gv->cells.y : (int32_t)r1_64);
    *out_font = gfont;
    *out_cw = cw;
    *out_ch = ch;
    *out_cols = cols;
    *out_r0 = r0;
    *out_r1 = r1;
    *out_fill = fill;
    return true;
}

/* The row rasterizer fills each right margin using the line's actual cell width. */
static void slot_fill_bottom_margin(
    const struct wui_tk_grid_renderer *gr, uint32_t *px, int32_t stride,
    const wui_tk_grid_view *gv, wui_tk_rect2i fill, int32_t ch) {
    int64_t rows_end = (int64_t)gv->rect.y + (int64_t)gv->cells.y * ch;
    int64_t fill_end_y = (int64_t)fill.y + fill.height;
    if (rows_end < fill_end_y) {
        int32_t my = rows_end > fill.y ? (int32_t)rows_end : fill.y;
        fill_rect(gr, px, stride,
                  wui_tk_rect2i_make(fill.x, my, fill.width, (int32_t)(fill_end_y - my)),
                  gv->default_bg);
    }
}

struct slot_phase {
    const struct wui_tk_grid_renderer *gr;
    const struct wui_tk_raster_frame *rf;
    const struct wui_tk_raster_job *jobs;
    int n_full;
    int32_t r0;
    uint16_t *reach;
    _Atomic bool failed;
};

static int32_t min_job_row(const struct wui_tk_raster_job *jobs, int n) {
    int32_t min_row = jobs[0].row;
    for (int i = 1; i < n; i++) {
        if (jobs[i].row < min_row) {
            min_row = jobs[i].row;
        }
    }
    return min_row;
}

static void slot_phase_run(void *ctx, int worker, int begin, int end) {
    struct slot_phase *p = (struct slot_phase *)ctx;
    struct wui_tk_raster_worker *w = &p->gr->workers[worker];
    for (int i = begin; i < end; i++) {
        int reach = p->gr->row(p->rf, w, &p->jobs[i]);
        if (reach < 0) {
            atomic_store_explicit(&p->failed, true, memory_order_relaxed);
            continue;
        }
        if (i < p->n_full) {
            p->reach[p->jobs[i].row - p->r0] =
                (uint16_t)(reach > UINT16_MAX ? UINT16_MAX : reach);
        }
    }
}

/* Paints rows [r0, r1) of gv intersected with clip using the multi-threaded pool and
 * cell cache for unclipped interior rows and scratch-clipped copies for edge rows. */
static bool slot_paint_region(
    struct wui_tk_grid_renderer *gr, const wui_tk_grid_view *gv,
    wui_tk_rect2i clip, uint32_t *px, wui_tk_vec2i canvas, int32_t stride,
    struct slot_history *sh, bool record_reach) {
    wui_tk_font_instance *gfont = NULL;
    int32_t cw = 0, ch = 0, cols = 0, r0 = 0, r1 = 0;
    wui_tk_rect2i fill = {0};
    if (!slot_geom_of(gr, gv, clip, &gfont, &cw, &ch, &cols, &r0, &r1, &fill)) {
        return true;
    }
    if (!cpu_ensure(gr)) {
        return false;
    }
    int32_t vis_rows = r1 - r0;
    if (!frame_reserve(gr, vis_rows) ||
        (record_reach && sh && !wui_tk_grid_surface_reserve(&sh->surface, vis_rows))) {
        return false;
    }
    slot_fill_bottom_margin(gr, px, stride, gv, fill, ch);
    if (vis_rows <= 0) {
        return true;
    }

    int32_t grid_w = gv->rect.width;
    int64_t x0_64 = (int64_t)fill.x - gv->rect.x;
    int64_t x1_64 = (int64_t)fill.x + fill.width - gv->rect.x;
    int32_t x0 = x0_64 <= 0 ? 0 : (x0_64 >= grid_w ? grid_w : (int32_t)x0_64);
    int32_t x1 = x1_64 <= 0 ? 0 : (x1_64 >= grid_w ? grid_w : (int32_t)x1_64);
    if (x0 >= x1) {
        return true;
    }
    bool full_x = (x0 == 0 && x1 == grid_w);
    bool store_reach = record_reach && full_x && sh != NULL;
    uint16_t *reach_dst = store_reach ? sh->surface.reach : gr->reach;
    uint64_t font_version = wui_tk_font_instance_cache_key(gfont);
    const struct wui_tk_decor_set *decor =
        wui_tk_decor_get(gr->decor, wui_tk_font_instance_metrics(gfont));
    bool have_reach = !full_x && sh && sh->has_meta && sh->surface.valid &&
                      sh->r0 <= r0 && sh->r1 >= r1 &&
                      wui_tk_rect2i_eq(sh->grid_rect, gv->rect);
    if (have_reach) {
        /* The damage clip can be smaller than the slot used to measure the row. */
        wui_tk_grid_surface_key key = wui_tk_grid_surface_key_make(
            canvas, gv, sh->slot_clip, gfont, cw, ch, sh->surface.key.base);
        have_reach = wui_tk_grid_surface_key_eq(&key, &sh->surface.key);
    }

    int n_direct = 0;
    int n_clipped = 0;
    int32_t clipped_rows[2];
    struct wui_tk_raster_job clipped_jobs[2];
    long cells = 0;

    for (int32_t row = r0; row < r1; row++) {
        int64_t row_y = (int64_t)gv->rect.y + (int64_t)row * ch;
        int reach = full_x ? 0 : grid_w;
        if (have_reach) {
            uint64_t key = gv->ops->row_key(gv->source, row);
            if (key && key == sh->surface.keys[row - sh->r0]) {
                reach = sh->surface.reach[row - sh->r0];
            }
        }
        struct wui_tk_raster_job job = {
            .row = row, .x0 = x0, .x1 = x1, .reach = reach,
        };
        if (slot_row_needs_scratch(gv->rect, grid_w, row_y, ch, fill, canvas)) {
            if (n_clipped < 2) {
                clipped_rows[n_clipped] = row;
                clipped_jobs[n_clipped] = job;
                n_clipped++;
            } else {
                struct wui_tk_raster_frame rf_single = {
                    .font = gfont,
                    .grid = gv,
                    .decor = decor,
                    .font_version = font_version,
                    .cw = cw,
                    .ch = ch,
                    .cols = cols,
                    .width = grid_w,
                };
                bool failed = false;
                int32_t r = slot_render_clipped_row(
                    gr, &rf_single, gv->rect, grid_w, fill, px, stride, &job, &failed);
                if (failed) {
                    return false;
                }
                if (store_reach) {
                    reach_dst[row - r0] = (uint16_t)(r > UINT16_MAX ? UINT16_MAX : r);
                }
            }
        } else {
            gr->jobs[n_direct++] = job;
            cells += (full_x || reach == grid_w) ? cols : ((x1 - x0 + 2 * reach) / cw + 2);
        }
    }

    if (n_direct > 0) {
        if (n_direct > 1 && cells >= WUI_TK_POOL_SERIAL_CELLS) {
            cpu_pool_ensure(gr);
        }
        uint32_t l0_fg = gv->reverse_video ? gv->default_bg : gv->default_fg;
        uint32_t l0_bg = gv->reverse_video ? gv->default_fg : gv->default_bg;
        bool serial = n_direct <= 1 || cells < WUI_TK_POOL_SERIAL_CELLS || !gr->pool;
        int n_cache = serial ? 1 : gr->n_workers;
        struct wui_tk_cell_class *klass = wui_tk_cell_cache_begin(
            gr->cache, wui_tk_vec2i_make(cw, ch), font_version, l0_fg, l0_bg,
            cells > INT32_MAX ? INT32_MAX : (int)cells,
            gr->cache_workers, n_cache);
        /* Anchor origin at the smallest direct row so row offsets stay nonnegative
         * and within fb->pixels. */
        int32_t origin_row0 = min_job_row(gr->jobs, n_direct);
        int64_t origin_y = (int64_t)gv->rect.y + (int64_t)origin_row0 * ch;
        struct wui_tk_raster_frame rf = {
            .font = gfont,
            .grid = gv,
            .decor = decor,
            .cache = klass,
            .font_version = font_version,
            .origin = px + (size_t)origin_y * (size_t)stride + (size_t)gv->rect.x,
            .stride = stride,
            .cw = cw,
            .ch = ch,
            .cols = cols,
            .width = grid_w,
            .row0 = origin_row0,
        };
        struct slot_phase ph = {
            .gr = gr,
            .rf = &rf,
            .jobs = gr->jobs,
            .n_full = store_reach ? n_direct : 0,
            .r0 = r0,
            .reach = reach_dst,
        };
        reserve_walk(gr, gv->cells.x);
        if (!serial) {
            wui_tk_glyph_cache_set_parallel(gr->fonts, true);
        }
        int grain = serial ? n_direct : (n_direct >= 4 * gr->n_workers ? 2 : 1);
        wui_tk_pool_run(gr->pool, n_direct, grain, slot_phase_run, &ph);
        if (!serial) {
            wui_tk_glyph_cache_set_parallel(gr->fonts, false);
            wui_tk_raster_workers_balance(gr->workers, gr->n_workers);
        }
        wui_tk_cell_cache_publish(gr->cache, klass, gr->cache_workers, n_cache);
        if (atomic_load_explicit(&ph.failed, memory_order_relaxed)) {
            return false;
        }
    }

    if (n_clipped > 0) {
        struct wui_tk_raster_frame rf_clip = {
            .font = gfont,
            .grid = gv,
            .decor = decor,
            .font_version = font_version,
            .cw = cw,
            .ch = ch,
            .cols = cols,
            .width = grid_w,
        };
        for (int i = 0; i < n_clipped; i++) {
            bool failed = false;
            int32_t r = slot_render_clipped_row(
                gr, &rf_clip, gv->rect, grid_w, fill, px, stride, &clipped_jobs[i], &failed);
            if (failed) {
                return false;
            }
            if (store_reach) {
                reach_dst[clipped_rows[i] - r0] = (uint16_t)(r > UINT16_MAX ? UINT16_MAX : r);
            }
        }
    }
    return true;
}

struct slot_entry {
    uint32_t op_index;
    uint32_t slot;
    wui_tk_rect2i slot_clip;
    bool has_rclip;
    bool overlaps;
    bool covered_by_ui;
    bool duplicate;
    bool touched_by_ui;
};

struct slot_cb_ctx {
    struct wui_tk_grid_renderer *gr;
    struct grid_history *gh;
    const wui_tk_grid_view *slots;
    uint32_t slot_count;
    wui_tk_vec2i canvas;
    bool record_reach;
    bool failed;
};

static void slot_draw_cb(
    void *user, uint32_t slot, wui_tk_rect2i bounds_px, wui_tk_rect2i clip_px,
    uint32_t *out_xrgb, int32_t width, int32_t height, int32_t stride_pixels) {
    (void)bounds_px;
    (void)width;
    (void)height;
    struct slot_cb_ctx *sc = (struct slot_cb_ctx *)user;
    if (!sc->slots || slot >= sc->slot_count) {
        return;
    }
    struct slot_history *sh = sc->gh ? &sc->gh->slots[slot] : NULL;
    if (!slot_paint_region(sc->gr, &sc->slots[slot], clip_px, out_xrgb,
                           sc->canvas, stride_pixels, sh, sc->record_reach)) {
        sc->failed = true;
    }
}

static bool rect_contains_rect(wui_tk_rect2i outer, wui_tk_rect2i inner) {
    return inner.x >= outer.x && inner.y >= outer.y &&
           (int64_t)inner.x + inner.width <= (int64_t)outer.x + outer.width &&
           (int64_t)inner.y + inner.height <= (int64_t)outer.y + outer.height;
}

/* Return a leading opaque fill that covers this repaint. The saved ink
 * already accounts for rectangular clips. A rounded mask can expose pixels
 * behind a fill, so stop before the first such mask that overlaps the clip. */
static uint32_t ui_opaque_start(const wui_tk_scene *scene, wui_tk_rect2i clip) {
    if (!scene->op_keys || scene->op_key_count != scene->op_count) {
        return UINT32_MAX;
    }
    uint32_t start = UINT32_MAX;
    for (uint32_t i = 0; i < scene->op_count; ++i) {
        const wui_tk_scene_op *op = &scene->ops[i];
        wui_tk_rect2i ink = scene->op_keys[i].ink;
        if (wui_tk_rect2i_is_empty(ink)) {
            if (op->kind == WUI_TK_OP_PUSH_CLIP && op->corner_mask &&
                wui_tk_rect2i_overlaps(op->bounds_px, clip)) {
                break;
            }
            continue;
        }
        if (wui_tk_render_ink_outside(ink, clip)) {
            continue;
        }
        if (op->kind != WUI_TK_OP_RECT || op->blend != WUI_TK_BLEND_PREMUL ||
            op->flags != WUI_TK_OP_FLAG_PIXEL_COORDS || op->color0.a != 255u ||
            op->corner_radii[0] != 0.0f || op->stroke_width != 0.0f ||
            !rect_contains_rect(ink, clip)) {
            break;
        }
        start = i;
    }
    return start;
}

static bool slot_update_incremental(
    struct wui_tk_grid_renderer *gr, const wui_tk_cpu_image_source *images,
    const wui_tk_grid_frame *frame,
    const struct slot_entry *entry, struct slot_history *sh,
    uint32_t *px, wui_tk_vec2i canvas, int32_t stride,
    struct slot_cb_ctx *cb_ctx, wui_tk_damage *out_damage) {
    const wui_tk_grid_view *gv = &frame->grid_slots[entry->slot];
    wui_tk_font_instance *gfont = NULL;
    int32_t cw = 0, ch = 0, cols = 0, r0 = 0, r1 = 0;
    wui_tk_rect2i fill = {0};
    if (!slot_geom_of(gr, gv, entry->slot_clip, &gfont, &cw, &ch, &cols, &r0, &r1, &fill)) {
        if (sh) {
            wui_tk_grid_surface_invalidate(&sh->surface);
            sh->has_meta = false;
        }
        return true;
    }
    int32_t vis_rows = r1 - r0;
    if (!frame_reserve(gr, vis_rows) || (sh && !wui_tk_grid_surface_reserve(&sh->surface, vis_rows))) {
        if (sh) {
            wui_tk_grid_surface_invalidate(&sh->surface);
            sh->has_meta = false;
        }
        return false;
    }

    int64_t ag_y = (int64_t)gv->rect.y + (int64_t)r0 * ch;
    int64_t ag_h = (int64_t)vis_rows * ch;
    if (ag_y < INT32_MIN || ag_y > INT32_MAX || ag_h < 0 || ag_h > INT32_MAX) {
        if (sh) {
            wui_tk_grid_surface_invalidate(&sh->surface);
            sh->has_meta = false;
        }
        return false;
    }
    wui_tk_rect2i aligned_grid = wui_tk_rect2i_make(
        gv->rect.x, (int32_t)ag_y, gv->rect.width, (int32_t)ag_h);
    wui_tk_grid_surface_key key = wui_tk_grid_surface_key_make(
        canvas, gv, entry->slot_clip, gfont, cw, ch, frame->base);
    bool key_ok = sh && sh->has_meta && sh->surface.valid &&
                  wui_tk_grid_surface_key_eq(&sh->surface.key, &key) &&
                  wui_tk_rect2i_eq(sh->grid_rect, gv->rect) &&
                  wui_tk_rect2i_eq(sh->slot_clip, entry->slot_clip) &&
                  sh->r0 == r0 && sh->r1 == r1;
    for (int32_t i = 0; i < vis_rows; i++) {
        gr->keys[i] = gv->ops->row_key(gv->source, r0 + i);
    }
    bool has_overlay = false;
    plan_ui_ink_after(frame->ui, entry->op_index + 1u, aligned_grid, ch, vis_rows,
                      entry->slot_clip, gr->ui, &has_overlay);

    wui_tk_damage empty_ui = {0};
    wui_tk_plan_input in = {
        .canvas = wui_tk_vec2i_make(
            wui_tk_max_i32(canvas.x, wui_tk_sat_i32((int64_t)aligned_grid.x + aligned_grid.width)),
            wui_tk_max_i32(canvas.y, wui_tk_sat_i32((int64_t)aligned_grid.y + aligned_grid.height))),
        .grid = aligned_grid,
        .old_keys = sh ? sh->surface.keys : NULL,
        .new_keys = gr->keys,
        .old_ui = sh ? sh->surface.ui : NULL,
        .ui_damage = &empty_ui,
        .rows = vis_rows,
        .ch = ch,
        .invalid = !key_ok || gr->force_full,
    };
    wui_tk_plan_output out = {
        .rows = gr->ops,
        .moves = gr->moves,
        .windows = gr->windows,
    };
    if (in.grid.x < 0 || in.grid.y < 0 ||
        (int64_t)aligned_grid.x + aligned_grid.width > INT32_MAX ||
        (int64_t)aligned_grid.y + aligned_grid.height > INT32_MAX) {
        in.invalid = true;
    }
    wui_tk_grid_plan_frame(&in, &out);

    bool any_change = out.all;
    for (int32_t i = 0; i < vis_rows && !any_change; i++) {
        if (out.rows[i].op != WUI_TK_PLAN_KEEP) {
            any_change = true;
        }
    }
    if (!any_change) {
        if (sh) {
            wui_tk_grid_surface_commit(&sh->surface, &key, vis_rows, gr->keys, gr->ui, sh->surface.reach);
            sh->grid_rect = gv->rect;
            sh->slot_clip = entry->slot_clip;
            sh->r0 = r0;
            sh->r1 = r1;
            sh->has_meta = true;
        }
        return true;
    }

    if (!cpu_ensure(gr)) {
        if (sh) {
            wui_tk_grid_surface_invalidate(&sh->surface);
            sh->has_meta = false;
        }
        return false;
    }

    int32_t grid_w = gv->rect.width;
    bool can_move = gv->rect.x >= 0 && (int64_t)gv->rect.x + grid_w <= canvas.x &&
                    fill.x <= gv->rect.x && (int64_t)fill.x + fill.width >= (int64_t)gv->rect.x + grid_w;
    if (out.n_moves > 0) {
        if (!can_move) {
            for (int32_t i = 0; i < vis_rows; i++) {
                if (out.rows[i].op == WUI_TK_PLAN_MOVE) {
                    out.rows[i] = (wui_tk_plan_row){ .op = WUI_TK_PLAN_PAINT };
                }
            }
            out.n_moves = 0;
            int n = 0;
            for (int i = 0; i < out.n_windows; i++) {
                const wui_tk_plan_window *w = &out.windows[i];
                if (w->row >= vis_rows || out.rows[w->row].op != WUI_TK_PLAN_PAINT) {
                    out.windows[n++] = *w;
                }
            }
            out.n_windows = n;
        } else {
            /* Only move rows whose source and destination both fit vertically inside fill. */
            int32_t full_r0 = 0;
            while (full_r0 < vis_rows && (int64_t)aligned_grid.y + (int64_t)full_r0 * ch < fill.y) {
                full_r0++;
            }
            int32_t full_r1 = vis_rows;
            while (full_r1 > full_r0 &&
                   (int64_t)aligned_grid.y + (int64_t)full_r1 * ch > (int64_t)fill.y + fill.height) {
                full_r1--;
            }
            int32_t n_kept = 0;
            for (int32_t i = 0; i < out.n_moves; i++) {
                wui_tk_plan_move m = out.moves[i];
                int32_t shift = m.dst - m.src;
                int32_t d_lo = wui_tk_max_i32(m.dst, wui_tk_max_i32(full_r0, full_r0 + shift));
                int32_t d_hi = wui_tk_min_i32(m.dst + m.count, wui_tk_min_i32(full_r1, full_r1 + shift));
                for (int32_t r = m.dst; r < m.dst + m.count; r++) {
                    if (r < d_lo || r >= d_hi) {
                        out.rows[r] = (wui_tk_plan_row){ .op = WUI_TK_PLAN_PAINT };
                    }
                }
                if (d_hi > d_lo) {
                    out.moves[n_kept++] = (wui_tk_plan_move){
                        .dst = d_lo, .src = d_lo - shift, .count = d_hi - d_lo,
                    };
                }
            }
            out.n_moves = n_kept;
            int n = 0;
            for (int i = 0; i < out.n_windows; i++) {
                const wui_tk_plan_window *w = &out.windows[i];
                if (w->row >= vis_rows || out.rows[w->row].op != WUI_TK_PLAN_PAINT) {
                    out.windows[n++] = *w;
                }
            }
            out.n_windows = n;
        }
    }

    if (out.n_moves > 0) {
        (void)paint_moves(gr, &out, sh->surface.reach, vis_rows, cols, cw, ch, grid_w);
    }
    if (out.n_moves > 0) {
        int64_t moved_rows = 0;
        for (int i = 0; i < out.n_moves; i++) {
            moved_rows += out.moves[i].count;
        }
        int64_t moved_bytes = moved_rows * (int64_t)ch * (int64_t)grid_w * (int64_t)sizeof(uint32_t);
        if (moved_bytes >= MOVE_SAMPLE_BYTES && grid_w >= 128) {
            cpu_pool_ensure(gr);
        }
        run_moves(gr, px, stride, aligned_grid, ch, out.moves, out.n_moves, moved_bytes);
    }

    int64_t x0_64 = (int64_t)fill.x - gv->rect.x;
    int64_t x1_64 = (int64_t)fill.x + fill.width - gv->rect.x;
    int32_t x0 = x0_64 <= 0 ? 0 : (x0_64 >= grid_w ? grid_w : (int32_t)x0_64);
    int32_t x1 = x1_64 <= 0 ? 0 : (x1_64 >= grid_w ? grid_w : (int32_t)x1_64);
    bool full_x = (x0 == 0 && x1 == grid_w);

    int n_direct = 0;
    int n_full = 0;
    struct wui_tk_raster_frame rf_clip = {
        .font = gfont,
        .grid = gv,
        .decor = wui_tk_decor_get(gr->decor, wui_tk_font_instance_metrics(gfont)),
        .font_version = key.font_version,
        .cw = cw,
        .ch = ch,
        .cols = cols,
        .width = grid_w,
    };
    long cells = 0;

    for (int32_t i = 0; i < vis_rows; i++) {
        int32_t row = r0 + i;
        if (out.rows[i].op == WUI_TK_PLAN_KEEP) {
            gr->reach[i] = sh->surface.reach[i];
            continue;
        }
        if (out.rows[i].op == WUI_TK_PLAN_MOVE) {
            gr->reach[i] = sh->surface.reach[out.rows[i].src];
            continue;
        }
        int64_t row_y = (int64_t)gv->rect.y + (int64_t)row * ch;
        /* A changed row can introduce ink from outside either edge of the clip. */
        struct wui_tk_raster_job job = {
            .row = row, .x0 = x0, .x1 = x1, .reach = full_x ? 0 : grid_w,
        };
        if (slot_row_needs_scratch(gv->rect, grid_w, row_y, ch, fill, canvas)) {
            bool failed = false;
            int32_t r = slot_render_clipped_row(
                gr, &rf_clip, gv->rect, grid_w, fill, px, stride, &job, &failed);
            if (failed) {
                if (sh) {
                    wui_tk_grid_surface_invalidate(&sh->surface);
                    sh->has_meta = false;
                }
                return false;
            }
            gr->reach[i] = (uint16_t)(r > UINT16_MAX ? UINT16_MAX : r);
        } else {
            gr->jobs[n_direct++] = job;
            cells += cols;
        }
    }
    n_full = n_direct;

    for (int i = 0; i < out.n_windows; i++) {
        const wui_tk_plan_window *win = &out.windows[i];
        if (win->row >= vis_rows) {
            continue;
        }
        int32_t src = out.rows[win->row].op == WUI_TK_PLAN_MOVE ? out.rows[win->row].src : win->row;
        int32_t row = r0 + win->row;
        int32_t wx0 = wui_tk_max_i32(x0, win->x.x0);
        int32_t wx1 = wui_tk_min_i32(x1, win->x.x1);
        if (wx0 >= wx1) {
            continue;
        }
        int64_t row_y = (int64_t)gv->rect.y + (int64_t)row * ch;
        struct wui_tk_raster_job job = {
            .row = row, .x0 = wx0, .x1 = wx1, .reach = sh->surface.reach[src],
        };
        if (slot_row_needs_scratch(gv->rect, grid_w, row_y, ch, fill, canvas)) {
            bool failed = false;
            (void)slot_render_clipped_row(
                gr, &rf_clip, gv->rect, grid_w, fill, px, stride, &job, &failed);
            if (failed) {
                if (sh) {
                    wui_tk_grid_surface_invalidate(&sh->surface);
                    sh->has_meta = false;
                }
                return false;
            }
        } else {
            gr->jobs[n_direct++] = job;
            cells += (wx1 - wx0 + 2 * (int)sh->surface.reach[src]) / cw + 2;
        }
    }

    if (out.all) {
        slot_fill_bottom_margin(gr, px, stride, gv, fill, ch);
    }

    if (n_direct > 0) {
        if (n_direct > 1 && cells >= WUI_TK_POOL_SERIAL_CELLS) {
            cpu_pool_ensure(gr);
        }
        uint32_t l0_fg = gv->reverse_video ? gv->default_bg : gv->default_fg;
        uint32_t l0_bg = gv->reverse_video ? gv->default_fg : gv->default_bg;
        bool serial = n_direct <= 1 || cells < WUI_TK_POOL_SERIAL_CELLS || !gr->pool;
        int n_cache = serial ? 1 : gr->n_workers;
        struct wui_tk_cell_class *klass = wui_tk_cell_cache_begin(
            gr->cache, wui_tk_vec2i_make(cw, ch), key.font_version, l0_fg, l0_bg,
            cells > INT32_MAX ? INT32_MAX : (int)cells,
            gr->cache_workers, n_cache);
        /* Anchor origin at the smallest direct row so row offsets stay nonnegative
         * and within fb->pixels. */
        int32_t origin_row0 = min_job_row(gr->jobs, n_direct);
        int64_t origin_y = (int64_t)gv->rect.y + (int64_t)origin_row0 * ch;
        struct wui_tk_raster_frame rf = {
            .font = gfont,
            .grid = gv,
            .decor = rf_clip.decor,
            .cache = klass,
            .font_version = key.font_version,
            .origin = px + (size_t)origin_y * (size_t)stride + (size_t)gv->rect.x,
            .stride = stride,
            .cw = cw,
            .ch = ch,
            .cols = cols,
            .width = grid_w,
            .row0 = origin_row0,
        };
        struct slot_phase ph = {
            .gr = gr, .rf = &rf, .jobs = gr->jobs, .n_full = n_full, .r0 = r0, .reach = gr->reach,
        };
        reserve_walk(gr, gv->cells.x);
        if (!serial) {
            wui_tk_glyph_cache_set_parallel(gr->fonts, true);
        }
        int grain = serial ? n_direct : (n_direct >= 4 * gr->n_workers ? 2 : 1);
        wui_tk_pool_run(gr->pool, n_direct, grain, slot_phase_run, &ph);
        if (!serial) {
            wui_tk_glyph_cache_set_parallel(gr->fonts, false);
            wui_tk_raster_workers_balance(gr->workers, gr->n_workers);
        }
        wui_tk_cell_cache_publish(gr->cache, klass, gr->cache_workers, n_cache);
        if (atomic_load_explicit(&ph.failed, memory_order_relaxed)) {
            if (sh) {
                wui_tk_grid_surface_invalidate(&sh->surface);
                sh->has_meta = false;
            }
            return false;
        }
    }

    if (out.all) {
        wui_tk_damage_add(out_damage, fill);
        if (has_overlay) {
            wui_tk_render_scene_cpu_clipped_ex(
                frame->ui, gr->fonts, &frame->ui_font, images, px, canvas.x, canvas.y, stride,
                fill, entry->op_index + 1u, slot_draw_cb, cb_ctx);
        }
    } else {
        for (int32_t r = 0; r < vis_rows;) {
            if (out.rows[r].op == WUI_TK_PLAN_KEEP) {
                r++;
                continue;
            }
            int32_t end = r + 1;
            while (end < vis_rows && out.rows[end].op != WUI_TK_PLAN_KEEP) {
                end++;
            }
            wui_tk_rect2i band = wui_tk_rect2i_intersect(
                wui_tk_rect2i_make(aligned_grid.x,
                                   wui_tk_sat_i32((int64_t)aligned_grid.y + (int64_t)r * ch),
                                   aligned_grid.width,
                                   wui_tk_sat_i32((int64_t)(end - r) * ch)),
                fill);
            if (!wui_tk_rect2i_is_empty(band)) {
                wui_tk_damage_add(out_damage, band);
                if (has_overlay) {
                    wui_tk_render_scene_cpu_clipped_ex(
                        frame->ui, gr->fonts, &frame->ui_font, images, px, canvas.x, canvas.y, stride,
                        band, entry->op_index + 1u, slot_draw_cb, cb_ctx);
                }
            }
            r = end;
        }
    }

    if (sh) {
        wui_tk_grid_surface_commit(&sh->surface, &key, vis_rows, gr->keys, gr->ui, gr->reach);
        sh->grid_rect = gv->rect;
        sh->slot_clip = entry->slot_clip;
        sh->r0 = r0;
        sh->r1 = r1;
        sh->has_meta = true;
    }
    return true;
}

static wui_tk_grid_result grid_draw_exec_slots(
    struct wui_tk_grid_renderer *gr, const wui_tk_cpu_image_source *images,
    wui_tk_framebuffer *fb,
    struct grid_history *gh, const wui_tk_grid_frame *frame,
    const wui_tk_grid_surface_key *surface_key, uint64_t ufont_version,
    wui_tk_damage *ui_dmg, struct wui_tk_grid_trace *trace) {
    const wui_tk_vec2i canvas = fb->size;
    const int32_t stride = canvas.x;
    const wui_tk_rect2i canvas_rect = wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), canvas);
    uint32_t *px = fb->pixels;
    const wui_tk_scene *scene = frame->ui;

    struct slot_entry inline_entries[16];
    struct slot_entry *entries = inline_entries;
    uint32_t entry_count = 0u;
    uint32_t entry_cap = (uint32_t)(sizeof(inline_entries) / sizeof(inline_entries[0]));

    wui_tk_rect2i clip_stack[32];
    int32_t clip_depth = 0;
    uint32_t rclip_depths[16];
    uint32_t rclip_count = 0u;
    wui_tk_rect2i active = canvas_rect;

    for (uint32_t i = 0u; gh && i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (!(op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)) {
            continue;
        }
        if (op->kind == WUI_TK_OP_PUSH_CLIP) {
            if (clip_depth < 32) {
                clip_stack[clip_depth] = active;
                active = wui_tk_rect2i_intersect(active, op->bounds_px);
            }
            clip_depth++;
            bool any_r = op->corner_radii[0] > 0.0f || op->corner_radii[1] > 0.0f ||
                         op->corner_radii[2] > 0.0f || op->corner_radii[3] > 0.0f;
            if (any_r && rclip_count < 16u) {
                rclip_depths[rclip_count++] = (uint32_t)clip_depth;
            }
            continue;
        }
        if (op->kind == WUI_TK_OP_POP_CLIP) {
            if (clip_depth > 0) {
                while (rclip_count > 0u && rclip_depths[rclip_count - 1u] >= (uint32_t)clip_depth) {
                    rclip_count--;
                }
                if (--clip_depth < 32) {
                    active = clip_stack[clip_depth];
                }
            }
            continue;
        }
        if (op->kind != WUI_TK_OP_GRID_SLOT || op->data_offset >= frame->grid_slot_count) {
            continue;
        }
        const wui_tk_grid_view *gv = &frame->grid_slots[op->data_offset];
        bool populated = gv->ops && gv->cells.x > 0 && gv->cells.y > 0;
        struct slot_history *sh = grid_slot_history_of(gh, op->data_offset);
        if (!sh) {
            wui_tk_grid_surface_invalidate(&gh->main);
            gh = NULL;
            break;
        }
        if (sh->has_meta && (!populated || !wui_tk_rect2i_eq(sh->grid_rect, gv->rect))) {
            /* The same view can appear under several clips. Restore the scene
             * beneath its old position even if the slot operation did not change. */
            wui_tk_damage_add(ui_dmg, wui_tk_rect2i_intersect(canvas_rect, sh->grid_rect));
            wui_tk_grid_surface_invalidate(&sh->surface);
            sh->has_meta = false;
        }
        wui_tk_rect2i slot_clip = wui_tk_rect2i_intersect(active, op->bounds_px);
        if (!populated || !wui_tk_rect2i_overlaps(slot_clip, gv->rect)) {
            continue;
        }
        if (entry_count == entry_cap) {
            uint32_t next_cap = entry_cap * 2u;
            struct slot_entry *p = (struct slot_entry *)malloc((size_t)next_cap * sizeof(*p));
            if (!p) {
                wui_tk_grid_surface_invalidate(&gh->main);
                gh = NULL;
                break;
            }
            memcpy(p, entries, (size_t)entry_count * sizeof(*p));
            if (entries != inline_entries) {
                free(entries);
            }
            entries = p;
            entry_cap = next_cap;
        }
        bool dup = false;
        bool overlaps = false;
        for (uint32_t k = 0u; k < entry_count; k++) {
            bool same = entries[k].slot == op->data_offset;
            if (same || wui_tk_rect2i_overlaps(entries[k].slot_clip, slot_clip)) {
                entries[k].overlaps = true;
                overlaps = true;
                dup = dup || same;
            }
        }
        entries[entry_count++] = (struct slot_entry){
            .op_index = i,
            .slot = op->data_offset,
            .slot_clip = slot_clip,
            .has_rclip = rclip_count > 0u,
            .overlaps = overlaps,
            .duplicate = dup,
        };
    }

    bool ui_all = !gh || wui_tk_damage_is_all(ui_dmg);
    if (ui_all) {
        wui_tk_damage_reset(ui_dmg);
        wui_tk_damage_add(ui_dmg, canvas_rect);
    }

    for (uint32_t k = 0u; k < entry_count; k++) {
        struct slot_entry *e = &entries[k];
        if (ui_all) {
            e->covered_by_ui = true;
            e->touched_by_ui = true;
            continue;
        }
        for (int32_t i = 0; i < ui_dmg->count; i++) {
            if (rect_contains_rect(ui_dmg->rects[i], e->slot_clip)) {
                e->covered_by_ui = true;
                e->touched_by_ui = true;
                break;
            }
            if (!wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(ui_dmg->rects[i], e->slot_clip))) {
                e->touched_by_ui = true;
            }
        }
        /* Rounded-clip slots delegate dirty redraws to Phase 2 so rclip_save masks corners. */
        if ((e->has_rclip || e->overlaps) && !e->covered_by_ui && gh) {
            struct slot_history *sh = &gh->slots[e->slot];
            const wui_tk_grid_view *gv = &frame->grid_slots[e->slot];
            wui_tk_font_instance *gfont = NULL;
            int32_t cw = 0, ch = 0, cols = 0, r0 = 0, r1 = 0;
            wui_tk_rect2i fill = {0};
            bool dirty = true;
            if (sh->has_meta && sh->surface.valid &&
                slot_geom_of(gr, gv, e->slot_clip, &gfont, &cw, &ch, &cols, &r0, &r1, &fill)) {
                wui_tk_grid_surface_key key = wui_tk_grid_surface_key_make(
                    canvas, gv, e->slot_clip, gfont, cw, ch, frame->base);
                if (wui_tk_grid_surface_key_eq(&sh->surface.key, &key) &&
                    wui_tk_rect2i_eq(sh->grid_rect, gv->rect) &&
                    wui_tk_rect2i_eq(sh->slot_clip, e->slot_clip) &&
                    sh->r0 == r0 && sh->r1 == r1) {
                    dirty = false;
                    for (int32_t r = r0; r < r1; r++) {
                        uint64_t rk = gv->ops->row_key(gv->source, r);
                        if (!rk || sh->surface.keys[r - r0] != rk) {
                            dirty = true;
                            break;
                        }
                    }
                }
            }
            if (dirty) {
                wui_tk_damage_add(ui_dmg, e->slot_clip);
                e->covered_by_ui = true;
                e->touched_by_ui = true;
            }
        }
    }

    wui_tk_grid_result res = {0};
    struct slot_cb_ctx cb_ctx = {
        .gr = gr,
        .gh = gh,
        .slots = frame->grid_slots,
        .slot_count = frame->grid_slot_count,
        .canvas = canvas,
    };

    for (uint32_t k = 0u; gh && k < entry_count; k++) {
        const struct slot_entry *e = &entries[k];
        if (e->covered_by_ui || e->has_rclip || e->overlaps) {
            continue;
        }
        struct slot_history *sh = &gh->slots[e->slot];
        if (!slot_update_incremental(gr, images, frame, e, sh, px, canvas, stride, &cb_ctx, &res.damage)) {
            cb_ctx.failed = true;
        }
    }

    for (int32_t i = 0; i < ui_dmg->count; i++) {
        wui_tk_rect2i q = ui_dmg->rects[i];
        if (!wui_tk_rect2i_clip(&q, canvas)) {
            continue;
        }
        cb_ctx.record_reach = (ui_dmg->count == 1 && ui_all) ||
                              rect_contains_rect(q, canvas_rect);
        fill_rect(gr, px, stride, q, frame->base);
        wui_tk_render_scene_cpu_clipped_ex(
            scene, gr->fonts, &frame->ui_font, images, px, canvas.x, canvas.y, stride, q,
            0u, slot_draw_cb, &cb_ctx);
        wui_tk_damage_add(&res.damage, q);
    }
    cb_ctx.record_reach = false;

    for (uint32_t k = 0u; k < entry_count && gh; k++) {
        const struct slot_entry *e = &entries[k];
        if (!e->touched_by_ui || e->duplicate) {
            continue;
        }
        struct slot_history *sh = &gh->slots[e->slot];
        const wui_tk_grid_view *gv = &frame->grid_slots[e->slot];
        wui_tk_font_instance *gfont = NULL;
        int32_t cw = 0, ch = 0, cols = 0, r0 = 0, r1 = 0;
        wui_tk_rect2i fill = {0};
        if (!slot_geom_of(gr, gv, e->slot_clip, &gfont, &cw, &ch, &cols, &r0, &r1, &fill)) {
            continue;
        }
        int32_t vis_rows = r1 - r0;
        if (!frame_reserve(gr, vis_rows) || !wui_tk_grid_surface_reserve(&sh->surface, vis_rows)) {
            wui_tk_grid_surface_invalidate(&sh->surface);
            sh->has_meta = false;
            continue;
        }
        int64_t ag_y = (int64_t)gv->rect.y + (int64_t)r0 * ch;
        int64_t ag_h = (int64_t)vis_rows * ch;
        if (ag_y < INT32_MIN || ag_y > INT32_MAX || ag_h < 0 || ag_h > INT32_MAX) {
            wui_tk_grid_surface_invalidate(&sh->surface);
            sh->has_meta = false;
            continue;
        }
        wui_tk_rect2i aligned_grid = wui_tk_rect2i_make(
            gv->rect.x, (int32_t)ag_y, gv->rect.width, (int32_t)ag_h);
        wui_tk_grid_surface_key key = wui_tk_grid_surface_key_make(
            canvas, gv, e->slot_clip, gfont, cw, ch, frame->base);
        for (int32_t r = 0; r < vis_rows; r++) {
            gr->keys[r] = gv->ops->row_key(gv->source, r0 + r);
        }
        bool has_overlay = false;
        plan_ui_ink_after(scene, e->op_index + 1u, aligned_grid, ch, vis_rows,
                          e->slot_clip, gr->ui, &has_overlay);
        (void)has_overlay;
        if (e->covered_by_ui) {
            bool had_exact_reach = ((ui_dmg->count == 1 && ui_all) ||
                                    (ui_dmg->count > 0 && rect_contains_rect(ui_dmg->rects[0], canvas_rect))) &&
                                   fill.x <= gv->rect.x &&
                                   (int64_t)fill.x + fill.width >= (int64_t)gv->rect.x + gv->rect.width;
            if (!had_exact_reach) {
                for (int32_t r = 0; r < vis_rows; r++) {
                    sh->surface.reach[r] =
                        (uint16_t)(gv->rect.width > UINT16_MAX ? UINT16_MAX : gv->rect.width);
                }
            }
            wui_tk_grid_surface_commit(&sh->surface, &key, vis_rows, gr->keys, gr->ui, sh->surface.reach);
            sh->grid_rect = gv->rect;
            sh->slot_clip = e->slot_clip;
            sh->r0 = r0;
            sh->r1 = r1;
            sh->has_meta = true;
        } else if (sh->has_meta && sh->surface.valid &&
                   sh->r0 == r0 && sh->r1 == r1) {
            wui_tk_grid_surface_commit(&sh->surface, &key, vis_rows, gr->keys, gr->ui, sh->surface.reach);
        }
    }

    if (entries != inline_entries) {
        free(entries);
    }
    wui_tk_glyph_cache_flush_frame(gr->fonts);
    if (cb_ctx.failed) {
        if (trace) {
            trace->skip_reason = "Grid slot rasterization failed";
        }
        if (gh) {
            wui_tk_grid_surface_invalidate(&gh->main);
            for (uint32_t i = 0u; i < gh->slot_cap; i++) {
                wui_tk_grid_surface_invalidate(&gh->slots[i].surface);
                gh->slots[i].has_meta = false;
            }
        }
        return result_all(canvas);
    }
    if (gh) {
        wui_tk_grid_surface_commit(&gh->main, surface_key, 0, NULL, NULL, NULL);
        gh->main.ui_font_version = ufont_version;
    }
    if (ui_all) {
        wui_tk_damage_add_all(&res.damage);
        if (res.damage.count == 0) {
            res.damage.rects[0] = canvas_rect;
            res.damage.count = 1;
        }
    }
    return res;
}

#endif /* WUI_TK_ENABLE_CPU_RENDER */

static const char *grid_drop_reason(const wui_tk_grid_surface *surface) {
#ifdef WUI_TK_ENABLE_VULKAN
    return wui_tk_vk_grid_drop_reason(surface);
#else
    (void)surface;
    return "GPU dropped frame";
#endif
}

#ifdef WUI_TK_ENABLE_CPU_RENDER
static void present_cpu_grid(
    wui_tk_renderer *r, wui_tk_grid_surface *surface, const wui_tk_framebuffer *fb,
    wui_tk_grid_result *result, struct wui_tk_grid_trace *trace) {
    if (!fb->drawable && !fb->acquire) {
        return;
    }
    (void)wui_tk_renderer_start_gpu(r);
    wui_tk_gpu_context *gpu = wui_tk_renderer_gpu(r);
    wui_tk_gpu_grid_status status = wui_tk_gpu_present_pixels(gpu, surface, fb, &result->damage);
    result->presented = status == WUI_TK_GPU_GRID_PRESENTED;
    if (trace && status != WUI_TK_GPU_GRID_UNUSED) {
        trace->renderer = wui_tk_render_backend(gpu, true);
        if (status == WUI_TK_GPU_GRID_DROPPED && !trace->skip_reason) {
            trace->skip_reason = grid_drop_reason(surface);
        }
    }
}
#endif

static inline bool grid_font_eq(wui_tk_grid_font a, wui_tk_grid_font b) {
    bool same_pt = (a.size_pt == b.size_pt) || (a.size_pt <= 0 && b.size_pt <= 0);
    uint32_t sa = a.scale_120 ? a.scale_120 : 120u;
    uint32_t sb = b.scale_120 ? b.scale_120 : 120u;
    return same_pt && sa == sb;
}

wui_tk_grid_result wui_tk_grid_draw_exec(
    wui_tk_renderer *r, struct wui_tk_grid_renderer *gr,
    const struct wui_tk_cpu_image_source *images,
    wui_tk_framebuffer *fb, const wui_tk_grid_frame *frame, struct wui_tk_grid_trace *trace) {
#ifndef WUI_TK_ENABLE_CPU_RENDER
    (void)images;
#endif
    if (!r || !gr || !fb || !frame) {
        if (trace) {
            trace->renderer = "None";
            trace->skip_reason = "Invalid grid frame";
        }
        return (wui_tk_grid_result){0};
    }

    struct grid_history *gh = fb->history ? grid_history_of(fb->history) : NULL;
    wui_tk_grid_surface *s = gh ? &gh->main : NULL;
    bool keep = (s != NULL);
    if (!s) {
        s = &gr->scratch;
    }
    const bool gpu_first = (fb->drawable || fb->acquire) && !frame->cpu_only;
    if (fb->size.x <= 0 || fb->size.y <= 0) {
        if (trace) {
            trace->renderer = "None";
        }
        return grid_draw_failed(s, fb->size, trace, "Empty framebuffer");
    }
    if (!gpu_first && !pixels_ensure(fb)) {
        return grid_draw_failed(s, fb->size, trace, "No CPU pixels");
    }
    const wui_tk_vec2i canvas = fb->size;
    const int stride = canvas.x;

    const wui_tk_grid_view *grid_view = frame->grid;
    /* Resolve the UI font separately only when a UI scene is present with a
     * different normalized font descriptor than the grid. */
    wui_tk_grid_font gdesc = grid_view ? grid_view->font : (wui_tk_grid_font){0};
    wui_tk_font_instance *gfont = wui_tk_grid_font_resolve(
        gr->fonts, grid_view ? &grid_view->font : NULL);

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

    /* Dispatch to the GPU grid renderer before running CPU planning, row-key hashing,
     * and UI ink scanning so GPU-presented frames skip all unused CPU planning work. */
    if (gpu_first) {
        (void)wui_tk_renderer_start_gpu(r);
        wui_tk_gpu_context *gpu = wui_tk_renderer_gpu(r);
        wui_tk_renderer_sync_gpu_images(r);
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
            .grid_slots = frame->grid_slots,
            .grid_slot_count = frame->grid_slot_count,
        };
        wui_tk_gpu_grid_status status = wui_tk_gpu_draw_grid_frame(gpu, fb, s, &gf);
        if (trace) {
            trace->renderer = status == WUI_TK_GPU_GRID_UNUSED
                ? "CPU fallback" : wui_tk_render_backend(gpu, false);
        }
        switch (status) {
        case WUI_TK_GPU_GRID_PRESENTED: {
            wui_tk_grid_surface_invalidate(s);
            wui_tk_grid_result res = result_all(canvas);
            res.presented = true;
            return res;
        }
        case WUI_TK_GPU_GRID_DROPPED:
            if (trace) {
                trace->skip_reason = grid_drop_reason(s);
            }
            return (wui_tk_grid_result){0};
        case WUI_TK_GPU_GRID_UNUSED:
            break;
        }
    }

    bool same_ui_font = !frame->ui || grid_font_eq(frame->ui_font, gdesc);
    wui_tk_font_instance *ufont = same_ui_font
        ? gfont
        : wui_tk_grid_font_resolve(gr->fonts, &frame->ui_font);

    wui_tk_grid_surface_key key = has_grid
        ? wui_tk_grid_surface_key_make(canvas, grid_view, grid, gfont, cw, ch, frame->base)
        : (wui_tk_grid_surface_key){ .canvas = canvas, .base = frame->base };

    if (!frame_reserve(gr, rows) || !wui_tk_grid_surface_reserve(s, rows)) {
        return grid_draw_failed(s, canvas, trace, "Grid allocation failed");
    }
    const wui_tk_scene *scene = frame->ui;
    bool scene_ok = scene && wui_tk_scene_is_valid(scene);
    bool scene_draws = scene_ok && scene->op_count > 0u;
    const wui_tk_scene *graphics = frame->graphics;
    bool graphics_ok = graphics && wui_tk_scene_is_valid(graphics);
    bool behind_cells = has_grid && frame->behind_cells && wui_tk_scene_is_valid(frame->behind_cells);
    bool behind_text = has_grid && frame->behind_text && wui_tk_scene_is_valid(frame->behind_text);
    bool underlay = behind_cells || behind_text;
    bool will_commit = keep && !graphics_ok && !underlay;
    if (will_commit) {
        for (int i = 0; i < rows; i++) {
            gr->keys[i] = grid_view->ops->row_key(grid_view->source, i);
        }
        wui_tk_grid_plan_ui_ink(scene_draws ? scene : NULL, grid, ch, rows, gr->ui);
    }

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
    uint32_t slot_count = !has_grid && frame->grid_slots && scene_draws ? frame->grid_slot_count : 0u;
    bool invalid = !will_commit || !s->valid || fb->fresh || frame->repaint || gr->force_full ||
                   (gh && gh->slot_count != slot_count) || !wui_tk_grid_surface_key_eq(&s->key, &key);

#ifdef WUI_TK_ENABLE_CPU_RENDER
    wui_tk_damage combined;
    if (!invalid && gh && images && gh->image_revision != images->revision &&
        scene_draws && !(scene->scene_flags & WUI_TK_SCENE_FLAG_NO_GPU_IMAGES) &&
        ui_damage && !wui_tk_damage_is_all(ui_damage)) {
        combined = *ui_damage;
        combined.count = wui_tk_clamp_i32(combined.count, 0, WUI_TK_DAMAGE_MAX_RECTS);
        for (uint32_t i = 0; i < scene->op_count; i++) {
            if (scene->ops[i].kind == WUI_TK_OP_IMAGE) {
                wui_tk_render_damage_image(&scene->ops[i], canvas, &combined);
            }
        }
        ui_damage = &combined;
    }
#endif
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

#ifndef WUI_TK_ENABLE_CPU_RENDER
    return grid_draw_failed(s, canvas, trace, "CPU renderer unavailable");
#else
    if (!pixels_ensure(fb) || !cpu_ensure(gr)) {
        return grid_draw_failed(s, canvas, trace, fb->pixels ? "CPU renderer unavailable" : "No CPU pixels");
    }
    if (fb->restore_pixels) {
        /* A grid can scroll from the previous frame. A UI-only plan fills
         * each damaged region or starts at an opaque operation covering it. */
        const wui_tk_damage *overwrite = has_grid || frame->grid_slot_count || graphics_ok
                                            ? NULL : &out.ui;
        fb->restore_pixels(fb->acquire_pixels_ud, overwrite);
    }
    if (gh) {
        gh->slot_count = slot_count;
        gh->image_revision = images ? images->revision : 0u;
    }
    if (slot_count) {
        wui_tk_grid_result res = grid_draw_exec_slots(
            gr, images, fb, gh, frame, &key, ufont_version, &out.ui, trace);
        present_cpu_grid(r, s, fb, &res, trace);
        return res;
    }
    uint32_t *px = fb->pixels;
    const bool cold = !s->valid || fb->fresh;

    if (scene_draws && out.n_windows > 0 && !underlay && !graphics_ok) {
        clip_windows_opaque_scene(
            scene, wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), canvas),
            grid, rows, ch, &out.ui, out.windows, &out.n_windows);
    }

    bool painted_moves = paint_moves(gr, &out, s->reach, rows, cols, cw, ch, grid.width);
    if (out.n_moves) {
        int64_t moved_rows = 0;
        for (int i = 0; i < out.n_moves; i++) {
            moved_rows += out.moves[i].count;
        }
        int64_t moved_bytes = moved_rows * (int64_t)ch * (int64_t)grid.width *
                              (int64_t)sizeof(uint32_t);
        if (moved_bytes >= MOVE_SAMPLE_BYTES && grid.width >= 128) {
            cpu_pool_ensure(gr);
        }
        bool sample_move = moved_bytes >= MOVE_SAMPLE_BYTES;
        uint64_t mt0 = sample_move ? wui_tk_time_now_ns() : 0;
        run_moves(gr, px, stride, grid, ch, out.moves, out.n_moves, moved_bytes);
        if (sample_move) {
            int64_t dt_ns = (int64_t)(wui_tk_time_now_ns() - mt0);
            int64_t sample = MOVE_FS_PER_BYTE_PRIOR;
            if (dt_ns > 0) {
                sample = dt_ns <= INT64_MAX / 1000000
                    ? (dt_ns * 1000000) / moved_bytes
                    : (dt_ns / moved_bytes) * 1000000;
            }
            if (sample < 1) {
                sample = 1;
            }
            gr->move_fs = gr->move_fs ? (3 * gr->move_fs + sample) / 4 : sample;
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
            wui_tk_render_scene_cpu_clipped_ex(
                frame->behind_cells, gr->fonts, &frame->ui_font, images,
                px, canvas.x, canvas.y, stride, grid, 0u, NULL, NULL);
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
            wui_tk_render_scene_cpu_clipped_ex(
                frame->behind_text, gr->fonts, &frame->ui_font, images,
                px, canvas.x, canvas.y, stride, grid, 0u, NULL, NULL);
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
            /* Publish any claimed cache slots and flush glyph frame state before
             * aborting so failed frames never leak cell-cache capacity. */
            if (!serial) {
                wui_tk_raster_workers_balance(gr->workers, gr->n_workers);
            }
            wui_tk_cell_cache_publish(gr->cache, klass, gr->cache_workers, n_cache);
            wui_tk_glyph_cache_flush_frame(gr->fonts);
            return grid_draw_failed(s, canvas, trace, "Grid rasterization failed");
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
        wui_tk_render_scene_cpu_clipped_ex(
            graphics, gr->fonts, &frame->ui_font, images,
            px, canvas.x, canvas.y, stride, grid, 0u, NULL, NULL);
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
        uint32_t start = scene_draws ? ui_opaque_start(scene, q) : UINT32_MAX;
        if (start == UINT32_MAX) {
            fill_outside(gr, px, stride, q, grid, frame->base);
            start = 0;
        }
        wui_tk_rect2i p = wui_tk_rect2i_intersect(q, bounds);
        if (scene_draws && !wui_tk_rect2i_is_empty(p)) {
            wui_tk_render_scene_cpu_clipped_ex(
                scene, gr->fonts, &frame->ui_font, images,
                px, canvas.x, canvas.y, stride, p, start, NULL, NULL);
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
    present_cpu_grid(r, s, fb, &res, trace);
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
        (int64_t)span_begin + span_cols > grid->cells.x || row < 0 || row >= grid->cells.y ||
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
    int64_t x0_64 = (int64_t)span_begin * cw;
    int64_t width_64 = (int64_t)span_cols * cw;
    int64_t total_w_64 = (int64_t)grid->cells.x * cw;
    if (x0_64 < 0 || width_64 <= 0 || total_w_64 <= 0 ||
        x0_64 > INT32_MAX || width_64 > INT32_MAX || total_w_64 > INT32_MAX ||
        x0_64 + width_64 > INT32_MAX) {
        return false;
    }
    const int x0 = (int)x0_64;
    const int width = (int)width_64;
    if ((size_t)width > SIZE_MAX / (size_t)ch) {
        return false;
    }
    size_t need = (size_t)width * (size_t)ch;
    if (need > max_px || (size_t)x0 > SIZE_MAX - need) {
        return false;
    }
    size_t band_px = (size_t)x0 + need;
    if (band_px > SIZE_MAX / sizeof(*gr->cursor_band)) {
        return false;
    }

    if (!gr->decor) {
        gr->decor = wui_tk_decor_cache_create();
    }
    if (!gr->cursor_worker) {
        size_t align = WUI_TK_RASTER_WORKER_ALIGN;
        size_t bytes = (sizeof(*gr->cursor_worker) + align - 1u) & ~(align - 1u);
        gr->cursor_worker = worker_alloc(bytes);
        if (gr->cursor_worker) {
            memset(gr->cursor_worker, 0, bytes);
        }
    }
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
        .width = (int)total_w_64,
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
