/* Internal CPU-side frame builder for GPU cell-grid and pixel-space UI rendering. */

#include "render/gpu/grid_build.h"
#include "render/internal/ink.h"
#include "render/internal/wave.h"

#ifdef WUI_TK_ENABLE_CELL_GRID
#include "render/cpu/decor.h"
#include "render/internal/grid_walk.h"
#endif
#include "base/spi/compiler.h"
#include "font/spi/cell.h"
#include "font/spi/scene_text.h"
#include "scene/spi/shape_math.h"
#include "wui_tk/str.h"
#include "wui_tk/scene.h"
#include "wui_tk/unicode.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

#define ATLAS_MAP_INITIAL_CAP (1u << 11)

/* Key namespace of a GPU atlas entry. SPACE_PROP entries copy glyphs of the role-based font
 * system: their ID packs the glyph's rectangle in that system's atlas, and their version is
 * the layout's cache key, which mixes the session ID into the session text epoch. The epoch
 * changes whenever a rectangle can hold a different bitmap, and the session ID separates the
 * atlases of sessions whose frames share one build state. */
enum atlas_space {
    SPACE_GRID = 0,
    SPACE_UI = 1,
    SPACE_DECOR = 2,
    SPACE_PROP = 3,
    SPACE_SHAPE = 4,
    SPACE_STROKE = 5,
    SPACE_IMAGE = 6
};

enum glyph_kind {
    KIND_NONE = 0,
    KIND_ALPHA = 1,
    KIND_SUBPX = 2,
    KIND_COLOR = 3
};

struct wui_tk_gpu_atlas_entry {
    uint64_t id;
    uint64_t version;
    uint32_t space;
    uint16_t x;
    uint16_t y;
    uint16_t w;
    uint16_t rows;
    int16_t x_offset;
    uint8_t kind;
    bool used;
};

struct wui_tk_gpu_shelf {
    uint16_t y;
    uint16_t h;
    uint16_t x;
};

#ifdef WUI_TK_ENABLE_CELL_GRID
/* Direct-indexed L0 cache for unshaped SPACE_GRID ASCII glyphs (4 style variants x 128). */
struct wui_tk_gpu_ascii_entry {
    uint16_t x;
    uint16_t y;
    uint16_t w;
    uint16_t rows;
    int16_t x_offset;
    uint8_t kind;
    uint8_t valid;
};

struct wui_tk_gpu_ascii_l0 {
    uint64_t font_version;
    uint64_t atlas_gen;
    struct wui_tk_gpu_ascii_entry entries[WUI_TK_FONT_VARIANT_COUNT][128];
};

struct gpu_row_cache_key {
    const wui_tk_grid_ops *ops;
    uint64_t font_version;
    uint64_t atlas_gen;
    uint64_t decor_version;
    uint64_t palette_gen;
    uint32_t intern_epoch;
    uint32_t default_fg;
    uint32_t default_bg;
    uint32_t cursor_color;
    uint32_t selection_fg;
    uint32_t selection_bg;
    int32_t rect_x;
    int32_t cw;
    int32_t ch;
    int32_t col_start;
    int32_t cols;
    int32_t cells_x;
    bool reverse_video;
    bool blink_on;
    bool has_decor;
};

struct gpu_row_slice {
    uint64_t key;
    int64_t row_y;
    uint8_t line_size;
    uint32_t off[4];
    uint32_t cnt[4];
};

/* Cross-frame per-row GPU instance cache. For the single-grid path, swapping
 * b->streams[0..3] with spare[0..3] at the start of build_grid turns the previous frame's
 * streams into a read-only source with zero extra copies. Embedded grid slots instead
 * copy their own stream slices through cur_spare[0..3] so multiple slots coexist in
 * b->streams[0..3] without overwriting each other. */
struct wui_tk_gpu_row_cache {
    struct gpu_row_cache_key key;
    struct wui_tk_gpu_stream spare[4];
    struct wui_tk_gpu_stream cur_spare[4];
    struct gpu_row_slice *prev_rows;
    struct gpu_row_slice *cur_rows;
    uint64_t prev_frame;
    int prev_r0;
    int prev_n;
    int prev_cap;
    int cur_cap;
    uint32_t *hash_slots;
    uint32_t hash_cap;
    uint8_t prev_swapped_mask;
    bool valid;
};
#endif

#define U8F_ROW(base) \
    ((float)((base) + 0) / 255.0f), ((float)((base) + 1) / 255.0f), \
    ((float)((base) + 2) / 255.0f), ((float)((base) + 3) / 255.0f), \
    ((float)((base) + 4) / 255.0f), ((float)((base) + 5) / 255.0f), \
    ((float)((base) + 6) / 255.0f), ((float)((base) + 7) / 255.0f), \
    ((float)((base) + 8) / 255.0f), ((float)((base) + 9) / 255.0f), \
    ((float)((base) + 10) / 255.0f), ((float)((base) + 11) / 255.0f), \
    ((float)((base) + 12) / 255.0f), ((float)((base) + 13) / 255.0f), \
    ((float)((base) + 14) / 255.0f), ((float)((base) + 15) / 255.0f)

static const float u8_to_f32[256] = {
    U8F_ROW(0),   U8F_ROW(16),  U8F_ROW(32),  U8F_ROW(48),
    U8F_ROW(64),  U8F_ROW(80),  U8F_ROW(96),  U8F_ROW(112),
    U8F_ROW(128), U8F_ROW(144), U8F_ROW(160), U8F_ROW(176),
    U8F_ROW(192), U8F_ROW(208), U8F_ROW(224), U8F_ROW(240),
};
#undef U8F_ROW

static inline void gpu_color_lut(uint32_t argb, float opacity, float out[4]) {
    out[0] = u8_to_f32[(argb >> 16) & 0xFFu];
    out[1] = u8_to_f32[(argb >> 8) & 0xFFu];
    out[2] = u8_to_f32[argb & 0xFFu];
    out[3] = u8_to_f32[argb >> 24] * opacity;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static inline void opaque_color_of(uint32_t argb, float opacity, float out[4]) {
    out[0] = u8_to_f32[(argb >> 16) & 0xFFu];
    out[1] = u8_to_f32[(argb >> 8) & 0xFFu];
    out[2] = u8_to_f32[argb & 0xFFu];
    out[3] = opacity;
}
#endif

static inline void white_of(float opacity, float out[4]) {
    out[0] = 1.0f;
    out[1] = 1.0f;
    out[2] = 1.0f;
    out[3] = opacity;
}

static inline void rect_to_vec4(float x, float y, float w, float h, float out[4]) {
    out[0] = x;
    out[1] = y;
    out[2] = w;
    out[3] = h;
}

static inline void rect2i_to_vec4(wui_tk_rect2i r, float out[4]) {
    rect_to_vec4((float)r.x, (float)r.y, (float)r.width, (float)r.height, out);
}

static inline bool rect2i_contains_rect(wui_tk_rect2i outer, wui_tk_rect2i inner) {
    return inner.x >= outer.x && inner.y >= outer.y &&
           (int64_t)inner.x + inner.width <= (int64_t)outer.x + outer.width &&
           (int64_t)inner.y + inner.height <= (int64_t)outer.y + outer.height;
}

/* Uses eff_clip when quad extends beyond eff_clip; otherwise reuses the previous command's
 * scissor when that scissor covers quad, or uses canvas_rect so unclipped geometry batches. */
static inline wui_tk_rect2i choose_scissor(
    const struct wui_tk_gpu_build *b, wui_tk_rect2i quad,
    wui_tk_rect2i eff_clip, wui_tk_rect2i canvas_rect) {
    if (!rect2i_contains_rect(eff_clip, quad)) {
        return eff_clip;
    }
    if (b->n_cmds > 0u) {
        wui_tk_rect2i prev = b->cmds[b->n_cmds - 1u].scissor;
        if (rect2i_contains_rect(prev, quad)) {
            return prev;
        }
    }
    return canvas_rect;
}

static bool stream_reserve(
    struct wui_tk_gpu_build *b, enum wui_tk_gpu_stream_id id, uint32_t extra) {
    struct wui_tk_gpu_stream *s = &b->streams[id];
    if (extra > UINT32_MAX - s->n) {
        b->failed = true;
        return false;
    }
    uint32_t need = s->n + extra;
    if (need <= s->cap) {
        return true;
    }
    uint32_t cap = s->cap ? s->cap : 256u;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    size_t stride = wui_tk_gpu_stream_stride(id);
    void *p = realloc(s->data, (size_t)cap * stride);
    if (!p) {
        b->failed = true;
        return false;
    }
    s->data = (uint8_t *)p;
    s->cap = cap;
    return true;
}

/* Returns an uninitialized instance slot; callers must initialize every field. */
static void *stream_push(struct wui_tk_gpu_build *b, enum wui_tk_gpu_stream_id id) {
    struct wui_tk_gpu_stream *s = &b->streams[id];
    size_t stride = wui_tk_gpu_stream_stride(id);
    if (WUI_TK_EXPECT(s->n == s->cap, 0)) {
        if (!stream_reserve(b, id, 1u)) {
            return NULL;
        }
    }
    return s->data + (size_t)s->n++ * stride;
}

static struct wui_tk_gpu_glyph_inst *push_glyph(
    struct wui_tk_gpu_build *b, enum wui_tk_gpu_stream_id id) {
    return (struct wui_tk_gpu_glyph_inst *)stream_push(b, id);
}

static struct wui_tk_gpu_cmd *cmd_open(
    struct wui_tk_gpu_build *b, enum wui_tk_gpu_cmd_kind kind,
    enum wui_tk_gpu_stream_id stream, wui_tk_rect2i scissor, int image, uint32_t blend) {
    uint32_t next = b->streams[stream].n;
    int16_t rclip = b->active_rclip;
    if (b->n_cmds > b->sealed_cmds) {
        struct wui_tk_gpu_cmd *last = &b->cmds[b->n_cmds - 1u];
        if (last->kind == (uint8_t)kind && last->stream == (uint8_t)stream &&
            last->image == image && last->rclip == rclip &&
            wui_tk_rect2i_eq(last->scissor, scissor) &&
            last->start + last->count == next &&
            wui_tk_gpu_stream_blend(b, stream, next - 1u) == blend) {
            return last;
        }
    }
    if (b->n_cmds == b->cap_cmds) {
        uint32_t cap = b->cap_cmds ? b->cap_cmds * 2u : 64u;
        struct wui_tk_gpu_cmd *p =
            (struct wui_tk_gpu_cmd *)realloc(b->cmds, (size_t)cap * sizeof(*p));
        if (!p) {
            b->failed = true;
            return NULL;
        }
        b->cmds = p;
        b->cap_cmds = cap;
    }
    struct wui_tk_gpu_cmd *c = &b->cmds[b->n_cmds++];
    *c = (struct wui_tk_gpu_cmd){
        .scissor = scissor,
        .start = next,
        .kind = (uint8_t)kind,
        .stream = (uint8_t)stream,
        .image = (int16_t)image,
        .rclip = rclip,
    };
    return c;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static void cmd_whole_stream(
    struct wui_tk_gpu_build *b, enum wui_tk_gpu_cmd_kind kind,
    enum wui_tk_gpu_stream_id stream, wui_tk_rect2i scissor, uint16_t mode_mask) {
    uint32_t n = b->streams[stream].n;
    if (!n) {
        return;
    }
    struct wui_tk_gpu_cmd *c =
        cmd_open(b, kind, stream, scissor, 0, WUI_TK_GPU_BLEND_PREMUL);
    if (!c) {
        return;
    }
    c->start = 0u;
    c->count = n;
    c->mode_mask |= mode_mask;
}

static void cmd_stream_range(
    struct wui_tk_gpu_build *b, enum wui_tk_gpu_cmd_kind kind,
    enum wui_tk_gpu_stream_id stream, uint32_t start, uint32_t count,
    wui_tk_rect2i scissor, uint16_t mode_mask) {
    if (!count) {
        return;
    }
    if (b->n_cmds == b->cap_cmds) {
        uint32_t cap = b->cap_cmds ? b->cap_cmds * 2u : 64u;
        struct wui_tk_gpu_cmd *p =
            (struct wui_tk_gpu_cmd *)realloc(b->cmds, (size_t)cap * sizeof(*p));
        if (!p) {
            b->failed = true;
            return;
        }
        b->cmds = p;
        b->cap_cmds = cap;
    }
    b->cmds[b->n_cmds++] = (struct wui_tk_gpu_cmd){
        .scissor = scissor,
        .start = start,
        .count = count,
        .kind = (uint8_t)kind,
        .stream = (uint8_t)stream,
        .image = 0,
        .rclip = b->active_rclip,
        .mode_mask = mode_mask,
    };
}
#endif

static void begin_build(struct wui_tk_gpu_build *b) {
#ifdef WUI_TK_ENABLE_CELL_GRID
    /* Every grid emits a background fill. UI-only frames leave all four grid
     * streams intact, so their previous owner can still swap them back. */
    if (b->streams[WUI_TK_GPU_ST_BG].n) {
        b->last_grid_frame = b->frame - 1u;
    }
#endif
    for (int i = 0; i < WUI_TK_GPU_ST_COUNT; i++) {
        b->streams[i].n = 0u;
    }
    b->n_cmds = 0u;
    b->sealed_cmds = 0u;
    b->n_gpu_images = 0;
    b->n_rclips = 0;
    b->active_rclip = -1;
    b->atlas.stage_used = 0u;
    b->atlas.n_uploads = 0u;
    b->atlas.full = false;
    b->failed = false;
}

static void atlas_clear(struct wui_tk_gpu_atlas *a) {
    if (a->map && a->map_cap) {
        memset(a->map, 0, (size_t)a->map_cap * sizeof(*a->map));
    }
    a->gen++;
    if (a->gen == 0u) {
        a->gen = 1u;
    }
    a->count = 0u;
    a->shape_texels = 0u;
    a->n_shelves = 0;
    a->next_y = 0;
    a->stage_used = 0u;
    a->n_uploads = 0u;
    a->full = false;
}

static inline uint64_t atlas_hash(const struct wui_tk_gpu_atlas_entry *k) {
    uint64_t h = k->id ^ (k->version * UINT64_C(0x9E3779B97F4A7C15)) ^
                 ((uint64_t)k->space << 56) ^ UINT64_C(0xA5A5A5A5);
    return wui_tk_hash64_finish(h);
}

static inline const struct wui_tk_gpu_atlas_entry *atlas_find_prehashed(
    const struct wui_tk_gpu_atlas *a, uint64_t id, uint64_t version,
    enum atlas_space space, uint64_t ver_space_mix) {
    if (!a->map || !a->map_cap) {
        return NULL;
    }
    uint32_t mask = a->map_cap - 1u;
    uint32_t i = (uint32_t)wui_tk_hash64_finish(id ^ ver_space_mix) & mask;
    for (;; i = (i + 1u) & mask) {
        const struct wui_tk_gpu_atlas_entry *e = &a->map[i];
        if (!e->used) {
            return NULL;
        }
        if (e->id == id && e->version == version && e->space == (uint32_t)space) {
            return e;
        }
    }
}

static inline const struct wui_tk_gpu_atlas_entry *atlas_find(
    const struct wui_tk_gpu_atlas *a, uint64_t id, uint64_t version, enum atlas_space space) {
    uint64_t ver_space_mix = (version * UINT64_C(0x9E3779B97F4A7C15)) ^
                             ((uint64_t)space << 56) ^ UINT64_C(0xA5A5A5A5);
    return atlas_find_prehashed(a, id, version, space, ver_space_mix);
}

static bool atlas_rehash(struct wui_tk_gpu_atlas *a, uint32_t new_cap) {
    struct wui_tk_gpu_atlas_entry *next =
        (struct wui_tk_gpu_atlas_entry *)calloc(new_cap, sizeof(*next));
    if (!next) {
        return false;
    }
    uint32_t mask = new_cap - 1u;
    for (uint32_t i = 0u; i < a->map_cap; i++) {
        if (!a->map[i].used) {
            continue;
        }
        uint32_t j = (uint32_t)atlas_hash(&a->map[i]) & mask;
        while (next[j].used) {
            j = (j + 1u) & mask;
        }
        next[j] = a->map[i];
    }
    free(a->map);
    a->map = next;
    a->map_cap = new_cap;
    return true;
}

static int32_t gpu_clamp_double_i32(double d) {
    if (!isfinite(d)) {
        return 0;
    }
    if (d <= (double)INT32_MIN) {
        return INT32_MIN;
    }
    if (d >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)d;
}

static int32_t gpu_nonneg_i32(float v) {
    if (!isfinite(v) || v <= 0.0f) {
        return 0;
    }
    double d = (double)v;
    if (d >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)d;
}

static bool atlas_insert(
    struct wui_tk_gpu_build *b, const struct wui_tk_gpu_atlas_entry *entry) {
    struct wui_tk_gpu_atlas *a = &b->atlas;
    if ((uint64_t)(a->count + 1u) * 10u > (uint64_t)a->map_cap * 7u) {
        if (a->map_cap > UINT32_MAX / 2u) {
            a->full = true;
            return false;
        }
        if (!atlas_rehash(a, a->map_cap * 2u)) {
            b->failed = true;
            return false;
        }
    }
    uint32_t mask = a->map_cap - 1u;
    uint32_t i = (uint32_t)atlas_hash(entry) & mask;
    while (a->map[i].used) {
        i = (i + 1u) & mask;
    }
    a->map[i] = *entry;
    a->map[i].used = true;
    a->count++;
    return true;
}

static bool atlas_place(
    struct wui_tk_gpu_atlas *a, int w, int h, uint16_t *x, uint16_t *y) {
    int quantized = (h + 3) & ~3;
    for (int i = 0; i < a->n_shelves; i++) {
        struct wui_tk_gpu_shelf *s = &a->shelves[i];
        if (s->h >= h && s->h <= quantized + quantized / 2 && s->x + w <= a->size) {
            *x = s->x;
            *y = s->y;
            s->x = (uint16_t)(s->x + w);
            return true;
        }
    }
    if (a->n_shelves == WUI_TK_GPU_SHELVES_MAX || a->next_y + quantized > a->size) {
        return false;
    }
    struct wui_tk_gpu_shelf *s = &a->shelves[a->n_shelves++];
    *s = (struct wui_tk_gpu_shelf){
        .y = (uint16_t)a->next_y, .h = (uint16_t)quantized, .x = (uint16_t)w
    };
    a->next_y += quantized;
    *x = 0;
    *y = s->y;
    return true;
}

static uint32_t *atlas_stage(
    struct wui_tk_gpu_build *b, int w, int h, uint16_t *x, uint16_t *y) {
    struct wui_tk_gpu_atlas *a = &b->atlas;
    if (w > a->size || h > a->size) {
        a->full = true;
        return NULL;
    }
    if (!atlas_place(a, w, h, x, y)) {
        a->full = true;
        return NULL;
    }
    size_t bytes = (size_t)w * (size_t)h * 4u;
    if (a->stage_used + bytes > a->stage_cap) {
        size_t cap = a->stage_cap ? a->stage_cap * 2u : ((size_t)128u << 10);
        while (cap < a->stage_used + bytes) {
            cap *= 2u;
        }
        uint8_t *p = (uint8_t *)realloc(a->stage, cap);
        if (!p) {
            b->failed = true;
            return NULL;
        }
        a->stage = p;
        a->stage_cap = cap;
    }
    if (a->n_uploads == a->cap_uploads) {
        uint32_t cap = a->cap_uploads ? a->cap_uploads * 2u : 128u;
        struct wui_tk_gpu_upload *p =
            (struct wui_tk_gpu_upload *)realloc(a->uploads, (size_t)cap * sizeof(*p));
        if (!p) {
            b->failed = true;
            return NULL;
        }
        a->uploads = p;
        a->cap_uploads = cap;
    }
    a->uploads[a->n_uploads++] = (struct wui_tk_gpu_upload){
        .x = *x, .y = *y, .w = (uint16_t)w, .h = (uint16_t)h, .offset = a->stage_used
    };
    uint32_t *texels = (uint32_t *)(void *)(a->stage + a->stage_used);
    a->stage_used += bytes;
    return texels;
}

static inline void expand_r8_alpha_row(uint32_t *dst, const uint8_t *src, int w) {
    int x = 0;
#if defined(__aarch64__)
    uint8_t *dst_b = (uint8_t *)dst;
    uint8x16_t z = vdupq_n_u8(0u);
    for (; x + 16 <= w; x += 16) {
        uint8x16x4_t bgra;
        bgra.val[0] = z;
        bgra.val[1] = z;
        bgra.val[2] = z;
        bgra.val[3] = vld1q_u8(src + x);
        vst4q_u8(dst_b + (size_t)x * 4u, bgra);
    }
    if (x + 8 <= w) {
        uint8x8_t z8 = vdup_n_u8(0u);
        uint8x8x4_t bgra8;
        bgra8.val[0] = z8;
        bgra8.val[1] = z8;
        bgra8.val[2] = z8;
        bgra8.val[3] = vld1_u8(src + x);
        vst4_u8(dst_b + (size_t)x * 4u, bgra8);
        x += 8;
    }
#endif
    for (; x < w; x++) {
        dst[x] = (uint32_t)src[x] << 24;
    }
}

static inline void expand_rgb24_subpx_row(uint32_t *dst, const uint8_t *src, int w) {
    int x = 0;
#if defined(__aarch64__)
    uint8_t *dst_b = (uint8_t *)dst;
    uint8x16_t ff = vdupq_n_u8(0xFFu);
    for (; x + 16 <= w; x += 16) {
        uint8x16x3_t rgb = vld3q_u8(src + (size_t)x * 3u);
        uint8x16x4_t bgra;
        bgra.val[0] = rgb.val[2];
        bgra.val[1] = rgb.val[1];
        bgra.val[2] = rgb.val[0];
        bgra.val[3] = ff;
        vst4q_u8(dst_b + (size_t)x * 4u, bgra);
    }
    if (x + 8 <= w) {
        uint8x8x3_t rgb8 = vld3_u8(src + (size_t)x * 3u);
        uint8x8x4_t bgra8;
        bgra8.val[0] = rgb8.val[2];
        bgra8.val[1] = rgb8.val[1];
        bgra8.val[2] = rgb8.val[0];
        bgra8.val[3] = vdup_n_u8(0xFFu);
        vst4_u8(dst_b + (size_t)x * 4u, bgra8);
        x += 8;
    }
#endif
    for (; x < w; x++) {
        dst[x] = 0xFF000000u | ((uint32_t)src[3 * x] << 16) |
                 ((uint32_t)src[3 * x + 1] << 8) | (uint32_t)src[3 * x + 2];
    }
}

static inline void expand_rgba32_subpx_row(uint32_t *dst, const uint8_t *src, int w) {
    int x = 0;
#if defined(__aarch64__)
    uint8_t *dst_b = (uint8_t *)dst;
    uint8x16_t ff = vdupq_n_u8(0xFFu);
    for (; x + 16 <= w; x += 16) {
        uint8x16x4_t rgba = vld4q_u8(src + (size_t)x * 4u);
        uint8x16x4_t bgra;
        bgra.val[0] = rgba.val[2];
        bgra.val[1] = rgba.val[1];
        bgra.val[2] = rgba.val[0];
        bgra.val[3] = ff;
        vst4q_u8(dst_b + (size_t)x * 4u, bgra);
    }
    if (x + 8 <= w) {
        uint8x8x4_t rgba8 = vld4_u8(src + (size_t)x * 4u);
        uint8x8x4_t bgra8;
        bgra8.val[0] = rgba8.val[2];
        bgra8.val[1] = rgba8.val[1];
        bgra8.val[2] = rgba8.val[0];
        bgra8.val[3] = vdup_n_u8(0xFFu);
        vst4_u8(dst_b + (size_t)x * 4u, bgra8);
        x += 8;
    }
#endif
    const uint8_t *p = src + (size_t)x * 4u;
    for (; x < w; x++, p += 4) {
        dst[x] = 0xFF000000u | ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
    }
}

#if defined(__aarch64__)
/* Exact (c * a + 127) / 255 for all uint8_t c, a via ((c * a + 128) + ((c * a + 128) >> 8)) >> 8. */
static inline uint8x8_t neon_premul_u8x8(uint8x8_t c, uint8x8_t a) {
    uint16x8_t t = vaddq_u16(vmull_u8(c, a), vdupq_n_u16(128u));
    return vshrn_n_u16(vsraq_n_u16(t, t, 8), 8);
}
#endif

static inline void expand_rgba32_premul_bgra_row(uint32_t *dst, const uint8_t *src, int w) {
    int x = 0;
#if defined(__aarch64__)
    uint8_t *dst_b = (uint8_t *)dst;
    for (; x + 8 <= w; x += 8) {
        uint8x8x4_t rgba = vld4_u8(src + (size_t)x * 4u);
        uint8x8x4_t bgra;
        bgra.val[0] = neon_premul_u8x8(rgba.val[2], rgba.val[3]);
        bgra.val[1] = neon_premul_u8x8(rgba.val[1], rgba.val[3]);
        bgra.val[2] = neon_premul_u8x8(rgba.val[0], rgba.val[3]);
        bgra.val[3] = rgba.val[3];
        vst4_u8(dst_b + (size_t)x * 4u, bgra);
    }
#endif
    const uint8_t *p = src + (size_t)x * 4u;
    for (; x < w; x++, p += 4) {
        uint32_t a = p[3];
        dst[x] = (a << 24) | ((((uint32_t)p[0] * a + 127u) / 255u) << 16) |
                 ((((uint32_t)p[1] * a + 127u) / 255u) << 8) |
                 (((uint32_t)p[2] * a + 127u) / 255u);
    }
}

static bool glyph_has_alpha_ink(const wui_tk_glyph *gl) {
    if (!gl->alpha) {
        return false;
    }
    if (gl->row_masks && gl->mask_words > 0u) {
        size_t total_words = (size_t)gl->height * (size_t)gl->mask_words;
        for (size_t i = 0u; i < total_words; i++) {
            if (gl->row_masks[i] != 0u) {
                return true;
            }
        }
        return false;
    }
    int w = (int)gl->width;
    int rows = (int)gl->height;
    for (int y = 0; y < rows; y++) {
        const uint8_t *row = gl->alpha[y];
        for (int x = 0; x < w; x++) {
            if (row[x] != 0u) {
                return true;
            }
        }
    }
    return false;
}

static enum glyph_kind glyph_kind_of(const wui_tk_glyph *gl) {
    if (!gl || !gl->width || !gl->height) {
        return KIND_NONE;
    }
    if (gl->has_color) {
        return gl->color ? KIND_COLOR : KIND_NONE;
    }
    if (gl->has_subpx_ink && gl->subpx) {
        return KIND_SUBPX;
    }
    return glyph_has_alpha_ink(gl) ? KIND_ALPHA : KIND_NONE;
}

static bool atlas_add_glyph(
    struct wui_tk_gpu_build *b, uint64_t id, uint64_t version, enum atlas_space space,
    const wui_tk_glyph *gl, bool cache, struct wui_tk_gpu_atlas_entry *out) {
    enum glyph_kind kind = glyph_kind_of(gl);
    struct wui_tk_gpu_atlas_entry e = {
        .id = id, .version = version, .space = (uint32_t)space, .kind = (uint8_t)kind
    };
    if (kind != KIND_NONE) {
        int w = (int)gl->width, rows = (int)gl->height;
        uint32_t *dst = atlas_stage(b, w, rows, &e.x, &e.y);
        if (!dst) {
            return false;
        }
        e.w = (uint16_t)w;
        e.rows = (uint16_t)rows;
        e.x_offset = gl->x_offset;
        if (kind == KIND_COLOR) {
            memcpy(dst, gl->color, (size_t)w * (size_t)rows * sizeof(*dst));
        } else if (kind == KIND_ALPHA) {
            for (int y = 0; y < rows; y++, dst += w) {
                expand_r8_alpha_row(dst, gl->alpha[y], w);
            }
        } else {
            for (int y = 0; y < rows; y++, dst += w) {
                expand_rgb24_subpx_row(dst, gl->subpx[y], w);
            }
        }
    }
    *out = e;
    return !cache || atlas_insert(b, &e);
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static bool atlas_add_mask(
    struct wui_tk_gpu_build *b, uint64_t id, uint64_t version, enum atlas_space space,
    const uint8_t *cov, int w, int rows, int stride, struct wui_tk_gpu_atlas_entry *out) {
    struct wui_tk_gpu_atlas_entry e = {
        .id = id, .version = version, .space = (uint32_t)space,
        .w = (uint16_t)w, .rows = (uint16_t)rows, .kind = KIND_ALPHA
    };
    uint32_t *dst = atlas_stage(b, w, rows, &e.x, &e.y);
    if (!dst) {
        return false;
    }
    for (int y = 0; y < rows; y++, dst += w) {
        expand_r8_alpha_row(dst, cov + (size_t)y * (size_t)stride, w);
    }
    *out = e;
    return atlas_insert(b, &e);
}
#endif

/* Copies the bitmap of a role-based glyph from the atlas snapshot src into the staging
 * buffer. The B8G8R8A8_UNORM texture reads a 0xAARRGGBB word as [B, G, R, A] bytes, so an
 * [R, G, B, luma] subpixel texel and a straight-alpha [R, G, B, A] color texel both reorder
 * their red and blue bytes, and a color texel is premultiplied for the premultiplied blend. */
static bool atlas_add_prop_glyph(
    struct wui_tk_gpu_build *b, uint64_t id, uint64_t version,
    const wui_tk_glyph_atlas *src, const wui_tk_font_run_glyph *g,
    struct wui_tk_gpu_atlas_entry *out) {
    enum glyph_kind kind = KIND_ALPHA;
    if (src->rgba8_pixels && (g->flags & WUI_TK_GLYPH_COLOR) != 0u) {
        kind = KIND_COLOR;
    } else if (src->rgba8_pixels && (g->flags & WUI_TK_GLYPH_SUBPX) != 0u) {
        kind = KIND_SUBPX;
    }
    struct wui_tk_gpu_atlas_entry e = {
        .id = id, .version = version, .space = (uint32_t)SPACE_PROP, .kind = (uint8_t)kind
    };
    const int w = (int)g->width;
    const int rows = (int)g->height;
    uint32_t *dst = atlas_stage(b, w, rows, &e.x, &e.y);
    if (!dst) {
        return false;
    }
    e.w = (uint16_t)w;
    e.rows = (uint16_t)rows;
    if (kind == KIND_ALPHA) {
        for (int y = 0; y < rows; y++, dst += w) {
            size_t row = (size_t)g->atlas_y + (size_t)y;
            expand_r8_alpha_row(dst, src->r8_pixels + row * src->r8_stride + g->atlas_x, w);
        }
    } else if (kind == KIND_SUBPX) {
        for (int y = 0; y < rows; y++, dst += w) {
            size_t row = (size_t)g->atlas_y + (size_t)y;
            const uint8_t *p =
                src->rgba8_pixels + row * src->rgba8_stride + (size_t)g->atlas_x * 4u;
            expand_rgba32_subpx_row(dst, p, w);
        }
    } else {
        for (int y = 0; y < rows; y++, dst += w) {
            size_t row = (size_t)g->atlas_y + (size_t)y;
            const uint8_t *p =
                src->rgba8_pixels + row * src->rgba8_stride + (size_t)g->atlas_x * 4u;
            expand_rgba32_premul_bgra_row(dst, p, w);
        }
    }
    *out = e;
    return atlas_insert(b, &e);
}

#ifdef WUI_TK_ENABLE_CELL_GRID
struct grid_geometry {
    const wui_tk_grid_view *grid;
    wui_tk_font_instance *font;
    wui_tk_rect2i rect;
    int cw;
    int ch;
    int cols;
    int rows;
};

static bool grid_geometry_of(
    wui_tk_font_session *fonts, const wui_tk_grid_view *grid,
    wui_tk_vec2i canvas, struct grid_geometry *out) {
    if (!fonts || !grid || !grid->ops) {
        return false;
    }
    /* The resolver retains the instance until the frame ends, so the geometry
     * and every later paint of this build can keep using it. */
    wui_tk_font_instance *font = wui_tk_grid_font_resolve(fonts, &grid->font);
    wui_tk_rect2i rect = grid->rect;
    if (!font || rect.x < 0 || rect.y < 0 || !wui_tk_rect2i_clip(&rect, canvas)) {
        return false;
    }
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(font);
    if (!m || m->cell_w <= 0 || m->cell_h <= 0) {
        return false;
    }
    *out = (struct grid_geometry){
        .grid = grid,
        .font = font,
        .rect = rect,
        .cw = m->cell_w,
        .ch = m->cell_h,
        .cols = wui_tk_min_i32(rect.width / m->cell_w, grid->cells.x),
        .rows = wui_tk_min_i32(rect.height / m->cell_h, grid->cells.y),
    };
    return true;
}

struct grid_walk {
    struct wui_tk_gpu_build *b;
    const struct grid_geometry *geo;
    const struct wui_tk_decor_set *decor;
    uint64_t font_version;
    uint64_t decor_version;
    uint32_t default_bg;
    uint32_t cursor_color;
    int row;
    wui_tk_grid_line_size line_size;
    bool run_open;
    bool row_uncacheable;
    int run_x0;
    int run_x1;
    uint32_t run_bg;
};

static const struct wui_tk_gpu_ascii_entry *ascii_l0_fill(
    struct wui_tk_gpu_build *b, wui_tk_font_instance *font,
    uint64_t font_version, uint32_t variant, uint32_t cp,
    const wui_tk_grid_glyph_ref *ref) {
    uint64_t id = (uint64_t)cp | ((uint64_t)variant << 32);
    struct wui_tk_gpu_atlas_entry e;
    const struct wui_tk_gpu_atlas_entry *hit =
        atlas_find(&b->atlas, id, font_version, SPACE_GRID);
    if (hit) {
        e = *hit;
    } else {
        const wui_tk_glyph *gl = ref
            ? wui_tk_grid_glyph_ref_get(ref)
            : wui_tk_glyph_cache_fetch(font, cp, (uint16_t)variant);
        if (!atlas_add_glyph(b, id, font_version, SPACE_GRID, gl, true, &e)) {
            return NULL;
        }
    }
    struct wui_tk_gpu_ascii_entry *slot = &b->atlas.ascii_l0->entries[variant][cp];
    *slot = (struct wui_tk_gpu_ascii_entry){
        .x = e.x,
        .y = e.y,
        .w = e.w,
        .rows = e.rows,
        .x_offset = e.x_offset,
        .kind = e.kind,
        .valid = 1u,
    };
    return slot;
}

static void bg_flush(struct grid_walk *w) {
    if (!w->run_open) {
        return;
    }
    w->run_open = false;
    struct wui_tk_gpu_glyph_inst *in = push_glyph(w->b, WUI_TK_GPU_ST_BG);
    if (!in) {
        return;
    }
    const struct grid_geometry *geo = w->geo;
    int cell_w = (w->line_size != WUI_TK_LINE_SINGLE) ? 2 * geo->cw : geo->cw;
    rect_to_vec4((float)((int64_t)geo->rect.x + (int64_t)w->run_x0 * cell_w),
                 (float)((int64_t)geo->rect.y + (int64_t)w->row * geo->ch),
                 (float)((int64_t)(w->run_x1 - w->run_x0) * cell_w), (float)geo->ch, in->rect);
    rect_to_vec4(0.0f, 0.0f, 0.0f, 0.0f, in->uv);
    opaque_color_of(w->run_bg, 1.0f, in->color);
    in->mode = WUI_TK_GPU_MODE_SOLID;
    in->blend = WUI_TK_GPU_BLEND_PREMUL;
    in->pad[0] = 0u;
    in->pad[1] = 0u;
}

static void bg_add(struct grid_walk *w, int c0, int c1, uint32_t bg) {
    bg |= 0xFF000000u;
    if (bg == w->default_bg) {
        if (w->run_open) {
            bg_flush(w);
        }
        return;
    }
    if (w->run_open && w->run_x1 == c0 && w->run_bg == bg) {
        w->run_x1 = c1;
        return;
    }
    bg_flush(w);
    w->run_open = true;
    w->run_x0 = c0;
    w->run_x1 = c1;
    w->run_bg = bg;
}

static void grid_run(void *ctx, int32_t c0, int32_t c1, uint32_t bg) {
    bg_add((struct grid_walk *)ctx, c0, c1, bg);
}

static inline void write_grid_glyph(
    struct wui_tk_gpu_glyph_inst *out,
    float x, float y, float w, float h,
    float u, float v, const float color[4], uint32_t mode) {
#if defined(__SSE2__)
    _mm_storeu_ps(out->rect, _mm_set_ps(h, w, y, x));
    _mm_storeu_ps(out->uv, _mm_set_ps(v + h, u + w, v, u));
    _mm_storeu_ps(out->color, _mm_loadu_ps(color));
    _mm_storeu_si128(
        (__m128i *)(void *)&out->mode,
        _mm_set_epi32(0, 0, (int)WUI_TK_GPU_BLEND_PREMUL, (int)mode));
#else
    out->rect[0] = x;
    out->rect[1] = y;
    out->rect[2] = w;
    out->rect[3] = h;
    out->uv[0] = u;
    out->uv[1] = v;
    out->uv[2] = u + w;
    out->uv[3] = v + h;
    out->color[0] = color[0];
    out->color[1] = color[1];
    out->color[2] = color[2];
    out->color[3] = color[3];
    out->mode = mode;
    out->blend = WUI_TK_GPU_BLEND_PREMUL;
    out->pad[0] = 0u;
    out->pad[1] = 0u;
#endif
}

static int32_t grid_text(
    void *ctx, int32_t first, int32_t end, uint32_t fg, uint32_t bg,
    uint16_t style, const uint32_t *text, int32_t stride) {
    struct grid_walk *w = (struct grid_walk *)ctx;
    if (first >= end) {
        return end;
    }
    struct wui_tk_gpu_build *b = w->b;
    if (b->failed || b->atlas.full) {
        return end;
    }
    if (WUI_TK_EXPECT(w->line_size != WUI_TK_LINE_SINGLE, 0)) {
        return -1;
    }
    bg_add(w, first, end, bg);
    if (b->failed) {
        return end;
    }

    const struct grid_geometry *geo = w->geo;
    const int cw = geo->cw;
    const int ch = geo->ch;
    const float row_y = (float)((int64_t)geo->rect.y + (int64_t)w->row * ch);
    int64_t cell_x = (int64_t)geo->rect.x + (int64_t)first * cw;

    float fg_color[4];
    opaque_color_of(fg, 1.0f, fg_color);
    static const float color_white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

    const uint32_t variant = (uint32_t)(style & WUI_TK_FONT_STYLE_VARIANT_MASK);
    const struct wui_tk_gpu_ascii_entry *l0_row = b->atlas.ascii_l0->entries[variant];
    /* Reserve ST_SUBPX and ST_INK lazily on first glyph of each kind so
     * subpixel-only frames avoid reserving ST_INK altogether. */
    struct wui_tk_gpu_stream *subpx_s = &b->streams[WUI_TK_GPU_ST_SUBPX];
    struct wui_tk_gpu_glyph_inst *subpx_base = NULL;
    struct wui_tk_gpu_glyph_inst *subpx_out = NULL;
    struct wui_tk_gpu_stream *ink_s = &b->streams[WUI_TK_GPU_ST_INK];
    struct wui_tk_gpu_glyph_inst *ink_base = NULL;
    struct wui_tk_gpu_glyph_inst *ink_out = NULL;

    for (int32_t col = first; col < end; col++, cell_x += cw, text += stride) {
        uint32_t cp = *text;
        const struct wui_tk_gpu_ascii_entry *e = &l0_row[cp];
        if (WUI_TK_EXPECT(!e->valid, 0)) {
            e = ascii_l0_fill(b, geo->font, w->font_version, variant, cp, NULL);
            if (!e) {
                break;
            }
        }
        uint8_t kind = e->kind;
        if (kind == KIND_NONE) {
            continue;
        }
        int rows = (int)e->rows < ch ? (int)e->rows : ch;
        if (WUI_TK_EXPECT(e->w == 0u || rows <= 0, 0)) {
            continue;
        }
        if (kind == KIND_SUBPX) {
            if (!subpx_out) {
                uint32_t rem = (uint32_t)(end - col);
                if (rem > subpx_s->cap - subpx_s->n &&
                    !stream_reserve(b, WUI_TK_GPU_ST_SUBPX, rem)) {
                    break;
                }
                subpx_base = (struct wui_tk_gpu_glyph_inst *)(void *)subpx_s->data;
                subpx_out = subpx_base + subpx_s->n;
            }
            write_grid_glyph(
                subpx_out++,
                (float)(cell_x + e->x_offset), row_y, (float)e->w, (float)rows,
                (float)e->x, (float)e->y, fg_color, WUI_TK_GPU_MODE_SUBPX);
        } else if (kind == KIND_ALPHA || kind == KIND_COLOR) {
            if (!ink_out) {
                uint32_t rem = (uint32_t)(end - col);
                if (rem > ink_s->cap - ink_s->n &&
                    !stream_reserve(b, WUI_TK_GPU_ST_INK, rem)) {
                    break;
                }
                ink_base = (struct wui_tk_gpu_glyph_inst *)(void *)ink_s->data;
                ink_out = ink_base + ink_s->n;
            }
            bool is_color = (kind == KIND_COLOR);
            write_grid_glyph(
                ink_out++,
                (float)(cell_x + e->x_offset), row_y, (float)e->w, (float)rows,
                (float)e->x, (float)e->y,
                is_color ? color_white : fg_color,
                is_color ? WUI_TK_GPU_MODE_COLOR : WUI_TK_GPU_MODE_ALPHA);
        }
    }
    if (subpx_out) {
        subpx_s->n = (uint32_t)(subpx_out - subpx_base);
    }
    if (ink_out) {
        ink_s->n = (uint32_t)(ink_out - ink_base);
    }
    return end;
}

static void emit_glyph_part(
    struct grid_walk *w, const struct wui_tk_gpu_atlas_entry *e,
    int c0, int c1, int64_t dest_x, uint32_t fg, bool faint) {
    const struct grid_geometry *geo = w->geo;
    int rows = wui_tk_min_i32((int)e->rows, geo->ch);
    if (c1 <= c0 || rows <= 0) {
        return;
    }
    bool subpx = (e->kind == KIND_SUBPX);
    struct wui_tk_gpu_glyph_inst *in =
        push_glyph(w->b, subpx ? WUI_TK_GPU_ST_SUBPX : WUI_TK_GPU_ST_INK);
    if (!in) {
        return;
    }
    bool double_w = (w->line_size != WUI_TK_LINE_SINGLE);
    bool double_h = (w->line_size == WUI_TK_LINE_DOUBLE_TOP ||
                     w->line_size == WUI_TK_LINE_DOUBLE_BOTTOM);
    float width = (float)(c1 - c0);
    float height = (float)rows;
    float v0 = (float)e->y;
    float v1 = (float)(e->y + rows);
    if (double_w) {
        width *= 2.0f;
    }
    if (double_h) {
        int half_h = geo->ch / 2;
        if (w->line_size == WUI_TK_LINE_DOUBLE_TOP) {
            int sub_rows = wui_tk_min_i32(rows, half_h);
            v1 = (float)(e->y + sub_rows);
            height = (float)(sub_rows * 2);
        } else {
            int start_row = wui_tk_min_i32(half_h, rows);
            int sub_rows = rows > half_h ? rows - half_h : 0;
            v0 = (float)(e->y + start_row);
            v1 = (float)(e->y + rows);
            height = (float)(sub_rows * 2);
        }
    }
    rect_to_vec4((float)dest_x, (float)((int64_t)geo->rect.y + (int64_t)w->row * geo->ch),
                 width, height, in->rect);
    rect_to_vec4((float)(e->x + c0), v0, (float)(e->x + c1), v1, in->uv);
    float opacity = faint ? u8_to_f32[128] : 1.0f;
    if (e->kind == KIND_COLOR) {
        white_of(opacity, in->color);
        in->mode = WUI_TK_GPU_MODE_COLOR;
    } else {
        opaque_color_of(fg, opacity, in->color);
        in->mode = subpx ? WUI_TK_GPU_MODE_SUBPX : WUI_TK_GPU_MODE_ALPHA;
    }
    in->blend = WUI_TK_GPU_BLEND_PREMUL;
    in->pad[0] = 0u;
    in->pad[1] = 0u;
}

static void emit_mask(
    struct grid_walk *w, int col, const struct wui_tk_decor_mask *m,
    int index, uint32_t color, bool faint) {
    if (!m || m->y0 >= m->y1) {
        return;
    }
    const struct grid_geometry *geo = w->geo;
    bool double_w = (w->line_size != WUI_TK_LINE_SINGLE);
    bool double_h = (w->line_size == WUI_TK_LINE_DOUBLE_TOP ||
                     w->line_size == WUI_TK_LINE_DOUBLE_BOTTOM);
    int cell_w = double_w ? 2 * geo->cw : geo->cw;
    int full_rows = m->y1 - m->y0;
    int rows = full_rows;
    int y0 = m->y0;
    float dest_y = (float)((int64_t)geo->rect.y + (int64_t)w->row * geo->ch);
    float height = (float)rows;
    if (double_h) {
        int half_h = geo->ch / 2;
        if (w->line_size == WUI_TK_LINE_DOUBLE_TOP) {
            if (y0 >= half_h) return;
            rows = wui_tk_min_i32(m->y1, half_h) - y0;
            height = (float)(rows * 2);
            dest_y += (float)(y0 * 2);
        } else {
            if (m->y1 <= half_h) return;
            y0 = wui_tk_max_i32(y0, half_h);
            rows = m->y1 - y0;
            height = (float)(rows * 2);
            dest_y += (float)((y0 - half_h) * 2);
        }
    } else {
        dest_y += (float)y0;
    }
    struct wui_tk_gpu_atlas_entry e = {0};
    if (!m->solid) {
        const struct wui_tk_gpu_atlas_entry *hit =
            atlas_find(&w->b->atlas, (uint64_t)index, w->decor_version, SPACE_DECOR);
        if (hit) {
            e = *hit;
        } else if (!atlas_add_mask(w->b, (uint64_t)index, w->decor_version, SPACE_DECOR,
                                   m->cov + (size_t)m->y0 * (size_t)geo->cw,
                                   geo->cw, full_rows, geo->cw, &e)) {
            return;
        }
    }
    struct wui_tk_gpu_glyph_inst *in = push_glyph(w->b, WUI_TK_GPU_ST_DECO);
    if (!in) {
        return;
    }
    rect_to_vec4((float)((int64_t)geo->rect.x + (int64_t)col * cell_w), dest_y,
                 (float)cell_w, height, in->rect);
    opaque_color_of(color, faint ? u8_to_f32[128] : 1.0f, in->color);
    if (m->solid) {
        rect_to_vec4(0.0f, 0.0f, 0.0f, 0.0f, in->uv);
        in->mode = WUI_TK_GPU_MODE_SOLID;
    } else {
        int uv_y0 = (int)e.y + (y0 - m->y0);
        rect_to_vec4((float)e.x, (float)uv_y0, (float)(e.x + geo->cw), (float)(uv_y0 + rows),
                     in->uv);
        in->mode = WUI_TK_GPU_MODE_ALPHA;
    }
    in->blend = WUI_TK_GPU_BLEND_PREMUL;
    in->pad[0] = 0u;
    in->pad[1] = 0u;
}

enum {
    MASK_STRIKE = 16,
    MASK_OVERLINE,
    MASK_CURSOR_BAR,
    MASK_CURSOR_UNDERLINE
};

static void emit_decor(struct grid_walk *w, int col, const wui_tk_grid_cell *cell) {
    const struct wui_tk_decor_set *dc = w->decor;
    uint16_t fl = cell->flags;
    if (!dc || !(fl & (WUI_TK_CELL_DECOR_MASK | WUI_TK_CELL_CURSOR_MASK))) {
        return;
    }
    bool faint = (fl & WUI_TK_CELL_FAINT) != 0;
    uint32_t ul = (fl & WUI_TK_CELL_UL_COLOR) ? cell->ul : cell->fg;
    unsigned underline = (unsigned)wui_tk_grid_cell_underline(fl);
    if (underline && underline < WUI_TK_DECOR_UNDERLINE_KINDS) {
        emit_mask(w, col, &dc->underline[underline], (int)underline, ul, faint);
    }
    if (fl & WUI_TK_CELL_STRIKE) {
        emit_mask(w, col, &dc->strike, MASK_STRIKE, cell->fg, faint);
    }
    if (fl & WUI_TK_CELL_OVERLINE) {
        emit_mask(w, col, &dc->overline, MASK_OVERLINE, cell->fg, faint);
    }
    if (fl & WUI_TK_CELL_CURSOR_BAR) {
        emit_mask(w, col, &dc->cursor_bar, MASK_CURSOR_BAR, w->cursor_color, false);
    }
    if (fl & WUI_TK_CELL_CURSOR_UNDERLINE) {
        emit_mask(w, col, &dc->cursor_underline, MASK_CURSOR_UNDERLINE, w->cursor_color, false);
    }
}

static void grid_cell(
    void *ctx, int32_t col, const wui_tk_grid_cell *cell,
    const wui_tk_grid_glyph_ref *ref) {
    struct grid_walk *w = (struct grid_walk *)ctx;
    const struct grid_geometry *geo = w->geo;
    if (w->b->failed || w->b->atlas.full) {
        return;
    }
    bg_add(w, col, col + 1, cell->bg);
    uint16_t fl = cell->flags;
    if (!(fl & WUI_TK_CELL_BLANK)) {
        struct wui_tk_gpu_atlas_entry e;
        /* Unshaped ASCII with only variant bits (0..3) resolves in O(1) via ascii_l0. */
        if (ref->id != 0u && (ref->id & ~UINT64_C(0x30000007F)) == 0u) {
            uint32_t cp = (uint32_t)(ref->id & 0x7Fu);
            uint32_t variant = (uint32_t)(ref->id >> 32);
            const struct wui_tk_gpu_ascii_entry *ae =
                &w->b->atlas.ascii_l0->entries[variant][cp];
            if (WUI_TK_EXPECT(!ae->valid, 0)) {
                ae = ascii_l0_fill(w->b, geo->font, w->font_version, variant, cp, ref);
                if (!ae) {
                    return;
                }
            }
            e = (struct wui_tk_gpu_atlas_entry){
                .x = ae->x,
                .y = ae->y,
                .w = ae->w,
                .rows = ae->rows,
                .x_offset = ae->x_offset,
                .kind = ae->kind,
            };
        } else {
            if (ref->id == 0u) {
                w->row_uncacheable = true;
            }
            const struct wui_tk_gpu_atlas_entry *hit = ref->id
                ? atlas_find(&w->b->atlas, ref->id, w->font_version, SPACE_GRID)
                : NULL;
            if (hit) {
                e = *hit;
            } else if (!atlas_add_glyph(w->b, ref->id, w->font_version, SPACE_GRID,
                                        wui_tk_grid_glyph_ref_get(ref), ref->id != 0u, &e)) {
                return;
            }
        }
        if (e.kind != KIND_NONE) {
            bool double_w = (w->line_size != WUI_TK_LINE_SINGLE);
            int cell_w = double_w ? 2 * geo->cw : geo->cw;
            int64_t cell_x = (int64_t)geo->rect.x + (int64_t)col * cell_w;
            int64_t x_off = double_w ? 2 * (int64_t)e.x_offset : (int64_t)e.x_offset;
            int split = geo->cw - e.x_offset;
            split = split < 0 ? 0 : (split > (int)e.w ? (int)e.w : split);
            bool faint = (fl & WUI_TK_CELL_FAINT) != 0;
            if (fl & WUI_TK_CELL_WIDE_TAIL) {
                emit_glyph_part(w, &e, split, (int)e.w,
                                double_w ? cell_x + 2 * (int64_t)(split - (geo->cw - e.x_offset))
                                         : cell_x + (int64_t)(split - (geo->cw - e.x_offset)),
                                cell->fg, faint);
            } else if (fl & WUI_TK_CELL_WIDE) {
                emit_glyph_part(w, &e, 0, split, cell_x + x_off, cell->fg, faint);
            } else {
                emit_glyph_part(w, &e, 0, (int)e.w, cell_x + x_off, cell->fg, faint);
            }
        }
    }
    emit_decor(w, col, cell);
}

static bool gpu_row_cache_key_eq(
    const struct gpu_row_cache_key *a, const struct gpu_row_cache_key *b) {
    return a->ops == b->ops &&
           a->font_version == b->font_version &&
           a->atlas_gen == b->atlas_gen &&
           a->decor_version == b->decor_version &&
           a->palette_gen == b->palette_gen &&
           a->intern_epoch == b->intern_epoch &&
           a->default_fg == b->default_fg &&
           a->default_bg == b->default_bg &&
           a->cursor_color == b->cursor_color &&
           a->selection_fg == b->selection_fg &&
           a->selection_bg == b->selection_bg &&
           a->rect_x == b->rect_x &&
           a->cw == b->cw &&
           a->ch == b->ch &&
           a->col_start == b->col_start &&
           a->cols == b->cols &&
           a->cells_x == b->cells_x &&
           a->reverse_video == b->reverse_video &&
           a->blink_on == b->blink_on &&
           a->has_decor == b->has_decor;
}

static void copy_glyph_insts_shift_y(
    struct wui_tk_gpu_glyph_inst *dst, const struct wui_tk_gpu_glyph_inst *src,
    uint32_t count, float dy) {
#if defined(__aarch64__)
    const float32x4_t v_dy = vsetq_lane_f32(dy, vdupq_n_f32(0.0f), 1);
    for (uint32_t i = 0u; i < count; i++) {
        float32x4_t r = vld1q_f32(src[i].rect);
        float32x4_t uv = vld1q_f32(src[i].uv);
        float32x4_t col = vld1q_f32(src[i].color);
        uint32x4_t meta = vld1q_u32(&src[i].mode);
        vst1q_f32(dst[i].rect, vaddq_f32(r, v_dy));
        vst1q_f32(dst[i].uv, uv);
        vst1q_f32(dst[i].color, col);
        vst1q_u32(&dst[i].mode, meta);
    }
#elif defined(__SSE2__)
    /* Fuse the shift in registers so GCC does not split this into memcpy plus a
     * store-forwarding-stalling read-modify-write loop on rect[1]. */
    const __m128 v_dy = _mm_set_ps(0.0f, 0.0f, dy, 0.0f);
    for (uint32_t i = 0u; i < count; i++) {
        __m128 r = _mm_loadu_ps(src[i].rect);
        __m128 uv = _mm_loadu_ps(src[i].uv);
        __m128 col = _mm_loadu_ps(src[i].color);
        __m128i meta = _mm_loadu_si128((const __m128i *)(const void *)&src[i].mode);
        _mm_storeu_ps(dst[i].rect, _mm_add_ps(r, v_dy));
        _mm_storeu_ps(dst[i].uv, uv);
        _mm_storeu_ps(dst[i].color, col);
        _mm_storeu_si128((__m128i *)(void *)&dst[i].mode, meta);
    }
#else
    for (uint32_t i = 0u; i < count; i++) {
        dst[i] = src[i];
        dst[i].rect[1] += dy;
    }
#endif
}

static bool row_cache_build_hash(struct wui_tk_gpu_row_cache *rc, uint32_t *out_mask) {
    uint32_t need = (uint32_t)rc->prev_n * 2u;
    uint32_t cap = 64u;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u) {
            return false;
        }
        cap *= 2u;
    }
    if (cap > rc->hash_cap) {
        uint32_t *p = (uint32_t *)realloc(rc->hash_slots, (size_t)cap * sizeof(*p));
        if (!p) {
            return false;
        }
        rc->hash_slots = p;
        rc->hash_cap = cap;
    }
    memset(rc->hash_slots, 0, (size_t)cap * sizeof(*rc->hash_slots));
    uint32_t mask = cap - 1u;
    for (int i = 0; i < rc->prev_n; i++) {
        uint64_t k = rc->prev_rows[i].key;
        if (!k) {
            continue;
        }
        uint8_t ls = rc->prev_rows[i].line_size;
        uint32_t slot = (uint32_t)wui_tk_hash64_finish(k) & mask;
        for (;; slot = (slot + 1u) & mask) {
            uint32_t v = rc->hash_slots[slot];
            if (v == 0u) {
                rc->hash_slots[slot] = (uint32_t)(i + 1);
                break;
            }
            const struct gpu_row_slice *existing = &rc->prev_rows[v - 1u];
            if (existing->key == k && existing->line_size == ls) {
                break;
            }
        }
    }
    *out_mask = mask;
    return true;
}

static int row_cache_find_hash(
    const struct wui_tk_gpu_row_cache *rc, uint32_t mask, uint64_t rk, uint8_t ls) {
    uint32_t slot = (uint32_t)wui_tk_hash64_finish(rk) & mask;
    for (;; slot = (slot + 1u) & mask) {
        uint32_t v = rc->hash_slots[slot];
        if (v == 0u) {
            return -1;
        }
        int idx = (int)(v - 1u);
        if (rc->prev_rows[idx].key == rk && rc->prev_rows[idx].line_size == ls) {
            return idx;
        }
    }
}

static inline bool row_slice_matches(
    const struct wui_tk_gpu_row_cache *rc, int idx, uint64_t rk, uint8_t ls) {
    return idx >= 0 && idx < rc->prev_n &&
           rc->prev_rows[idx].key == rk && rc->prev_rows[idx].line_size == ls;
}

static bool build_grid(
    struct wui_tk_gpu_build *b, const struct grid_geometry *geo, bool repaint) {
    const wui_tk_grid_view *grid = geo->grid;
    const wui_tk_cell_metrics *metrics = wui_tk_font_instance_metrics(geo->font);
    struct grid_walk w = {
        .b = b,
        .geo = geo,
        .decor = wui_tk_decor_get(b->decor, metrics),
        .font_version = wui_tk_font_instance_cache_key(geo->font),
        .default_bg = grid->default_bg | 0xFF000000u,
        .cursor_color = grid->cursor_color,
    };
    struct wui_tk_decor_key dk = wui_tk_decor_key_of(metrics);
    w.decor_version =
        wui_tk_hash64_finish(((uint64_t)(uint32_t)dk.cw << 32) | (uint32_t)dk.ch) ^
        wui_tk_hash64_finish(((uint64_t)(uint32_t)dk.baseline << 32) | (uint32_t)dk.thickness);

    struct wui_tk_gpu_ascii_l0 *l0 = b->atlas.ascii_l0;
    if (l0->font_version != w.font_version || l0->atlas_gen != b->atlas.gen) {
        memset(l0->entries, 0, sizeof(l0->entries));
        l0->font_version = w.font_version;
        l0->atlas_gen = b->atlas.gen;
    }

    wui_tk_font_session *session = wui_tk_font_instance_session(geo->font);
    struct gpu_row_cache_key cur_key = {
        .ops = grid->ops,
        .font_version = w.font_version,
        .atlas_gen = b->atlas.gen,
        .decor_version = w.decor_version,
        .palette_gen = grid->palette_gen,
        .intern_epoch = wui_tk_glyph_intern_epoch(session),
        .default_fg = grid->default_fg,
        .default_bg = grid->default_bg,
        .cursor_color = grid->cursor_color,
        .selection_fg = grid->selection_fg,
        .selection_bg = grid->selection_bg,
        .rect_x = geo->rect.x,
        .cw = geo->cw,
        .ch = geo->ch,
        .cols = geo->cols,
        .cells_x = grid->cells.x,
        .reverse_video = grid->reverse_video,
        .blink_on = grid->blink_on,
        .has_decor = (w.decor != NULL),
    };

    struct wui_tk_gpu_row_cache *rc = b->row_cache;
    bool use_cache = rc && rc->valid && !repaint && rc->prev_frame == b->last_grid_frame &&
                     gpu_row_cache_key_eq(&rc->key, &cur_key);
    if (use_cache) {
        for (int s = 0; s < 4; s++) {
            struct wui_tk_gpu_stream tmp = b->streams[s];
            b->streams[s] = rc->spare[s];
            rc->spare[s] = tmp;
            b->streams[s].n = 0u;
        }
        struct gpu_row_slice *tmp_rows = rc->prev_rows;
        rc->prev_rows = rc->cur_rows;
        rc->cur_rows = tmp_rows;
        int tmp_cap = rc->prev_cap;
        rc->prev_cap = rc->cur_cap;
        rc->cur_cap = tmp_cap;
    } else if (rc) {
        rc->valid = false;
    }

    bool record_rows = false;
    if (rc) {
        if (geo->rows <= rc->cur_cap) {
            record_rows = true;
        } else {
            struct gpu_row_slice *p = (struct gpu_row_slice *)realloc(
                rc->cur_rows, (size_t)geo->rows * sizeof(*p));
            if (p) {
                rc->cur_rows = p;
                rc->cur_cap = geo->rows;
                record_rows = true;
            }
        }
    }

    struct wui_tk_gpu_glyph_inst *fill = push_glyph(b, WUI_TK_GPU_ST_BG);
    if (!fill) {
        if (rc) {
            rc->valid = false;
        }
        return false;
    }
    rect2i_to_vec4(geo->rect, fill->rect);
    rect_to_vec4(0.0f, 0.0f, 0.0f, 0.0f, fill->uv);
    opaque_color_of(w.default_bg, 1.0f, fill->color);
    fill->mode = WUI_TK_GPU_MODE_SOLID;
    fill->blend = WUI_TK_GPU_BLEND_PREMUL;
    fill->pad[0] = 0u;
    fill->pad[1] = 0u;

    const wui_tk_grid_walk_sink sink = {
        .cell = grid_cell,
        .run = grid_run,
        .text = grid_text,
        .ctx = &w,
    };

    bool walk_reserved = false;
    bool hash_built = false;
    bool hash_failed = false;
    uint32_t hash_mask = 0u;
    int last_delta = 0;
    int32_t total = grid->cells.x;

    for (int row = 0; row < geo->rows && !b->failed && !b->atlas.full; row++) {
        uint64_t rk = grid->ops->row_key ? grid->ops->row_key(grid->source, row) : 0u;
        wui_tk_grid_line_size ls = grid->ops->line_size
            ? grid->ops->line_size(grid->source, row)
            : WUI_TK_LINE_SINGLE;
        int64_t cur_row_y = (int64_t)geo->rect.y + (int64_t)row * geo->ch;
        uint32_t start[4] = {
            b->streams[0].n, b->streams[1].n, b->streams[2].n, b->streams[3].n,
        };
        w.row_uncacheable = false;

        int hit_idx = -1;
        if (use_cache && rk != 0u) {
            uint8_t ls_u8 = (uint8_t)ls;
            if (row_slice_matches(rc, row, rk, ls_u8)) {
                hit_idx = row;
            } else if (row_slice_matches(rc, row + 1, rk, ls_u8)) {
                hit_idx = row + 1;
                last_delta = -1;
            } else if (row_slice_matches(rc, row - 1, rk, ls_u8)) {
                hit_idx = row - 1;
                last_delta = 1;
            } else if (last_delta != 0 && row_slice_matches(rc, row - last_delta, rk, ls_u8)) {
                hit_idx = row - last_delta;
            } else if (!hash_failed) {
                if (!hash_built) {
                    hash_built = row_cache_build_hash(rc, &hash_mask);
                    hash_failed = !hash_built;
                }
                if (hash_built) {
                    hit_idx = row_cache_find_hash(rc, hash_mask, rk, ls_u8);
                    if (hit_idx >= 0) {
                        last_delta = row - hit_idx;
                    }
                }
            }
        }

        if (hit_idx >= 0) {
            const struct gpu_row_slice *src = &rc->prev_rows[hit_idx];
            float dy = (float)(cur_row_y - src->row_y);
            for (int s = 0; s < 4; s++) {
                uint32_t cnt = src->cnt[s];
                if (cnt == 0u) {
                    continue;
                }
                if (!stream_reserve(b, (enum wui_tk_gpu_stream_id)s, cnt)) {
                    break;
                }
                const struct wui_tk_gpu_glyph_inst *s_ptr =
                    (const struct wui_tk_gpu_glyph_inst *)(const void *)rc->spare[s].data +
                    src->off[s];
                struct wui_tk_gpu_glyph_inst *d_ptr =
                    (struct wui_tk_gpu_glyph_inst *)(void *)b->streams[s].data +
                    b->streams[s].n;
                if (dy == 0.0f) {
                    memcpy(d_ptr, s_ptr, (size_t)cnt * sizeof(*d_ptr));
                } else {
                    copy_glyph_insts_shift_y(d_ptr, s_ptr, cnt, dy);
                }
                b->streams[s].n += cnt;
            }
        } else {
            if (!walk_reserved) {
                if (!wui_tk_grid_walk_reserve(total)) {
                    b->failed = true;
                    break;
                }
                walk_reserved = true;
            }
            w.row = row;
            w.line_size = ls;
            int32_t logical_cols = (ls != WUI_TK_LINE_SINGLE)
                ? (total / 2 > 0 ? total / 2 : (total > 0 ? 1 : 0))
                : total;
            int cols = (ls != WUI_TK_LINE_SINGLE)
                ? (geo->cols / 2 > 0 ? geo->cols / 2 : 1)
                : geo->cols;
            if (!wui_tk_grid_walk_row_cols(geo->font, grid, row, logical_cols, 0, cols,
                                           WUI_TK_GRID_WALK_PEEK, &sink)) {
                /* The build aborts, so the frame retries with a fresh plan
                 * instead of committing an incomplete atlas. */
                b->failed = true;
                break;
            }
            bg_flush(&w);
        }

        if (record_rows) {
            rc->cur_rows[row] = (struct gpu_row_slice){
                .key = w.row_uncacheable ? 0u : rk,
                .row_y = cur_row_y,
                .line_size = (uint8_t)ls,
                .off = { start[0], start[1], start[2], start[3] },
                .cnt = {
                    b->streams[0].n - start[0],
                    b->streams[1].n - start[1],
                    b->streams[2].n - start[2],
                    b->streams[3].n - start[3],
                },
            };
        }
    }

    bool ok = !b->failed && !b->atlas.full;
    if (rc) {
        if (ok && record_rows && wui_tk_glyph_intern_epoch(session) == cur_key.intern_epoch) {
            rc->key = cur_key;
            rc->prev_frame = b->frame;
            rc->prev_n = geo->rows;
            rc->valid = true;
        } else {
            rc->valid = false;
        }
    }
    return ok;
}

#define WUI_TK_GPU_SLOT_ROW_CACHE_LIMIT 256u

static void row_cache_release(struct wui_tk_gpu_row_cache *rc) {
    if (!rc) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        free(rc->spare[i].data);
        free(rc->cur_spare[i].data);
    }
    free(rc->prev_rows);
    free(rc->cur_rows);
    free(rc->hash_slots);
    *rc = (struct wui_tk_gpu_row_cache){0};
}

static struct wui_tk_gpu_row_cache *slot_row_cache_get(
    struct wui_tk_gpu_build *b, uint32_t slot) {
    if (slot >= WUI_TK_GPU_SLOT_ROW_CACHE_LIMIT) {
        return NULL;
    }
    if (slot >= b->slot_row_cache_count) {
        uint32_t next_count = slot + 1u;
        struct wui_tk_gpu_row_cache *p = (struct wui_tk_gpu_row_cache *)realloc(
            b->slot_row_caches, (size_t)next_count * sizeof(*p));
        if (!p) {
            return NULL;
        }
        memset(p + b->slot_row_cache_count, 0,
               (size_t)(next_count - b->slot_row_cache_count) * sizeof(*p));
        b->slot_row_caches = p;
        b->slot_row_cache_count = next_count;
    }
    return &b->slot_row_caches[slot];
}

static wui_tk_font_instance *slot_font(
    wui_tk_font_session *fonts, const wui_tk_grid_view *grid, const wui_tk_cell_metrics **out) {
    wui_tk_font_instance *font = wui_tk_grid_font_resolve(fonts, &grid->font);
    const wui_tk_cell_metrics *m = font ? wui_tk_font_instance_metrics(font) : NULL;
    if (!m || m->cell_w <= 0 || m->cell_h <= 0) {
        return NULL;
    }
    *out = m;
    return font;
}

static void slot_row_range(
    const wui_tk_grid_view *grid, wui_tk_rect2i fill_rect, int32_t ch,
    int32_t *first, int32_t *end) {
    int32_t r0 = 0;
    if (fill_rect.y > grid->rect.y) {
        int64_t top = ((int64_t)fill_rect.y - grid->rect.y) / ch;
        r0 = top > grid->cells.y ? grid->cells.y : (int32_t)top;
    }
    int64_t r1_64 = ((int64_t)fill_rect.y + fill_rect.height - grid->rect.y + ch - 1) / ch;
    int32_t r1 = r1_64 <= r0 ? r0 : (r1_64 > grid->cells.y ? grid->cells.y : (int32_t)r1_64);
    *first = r0;
    *end = r1;
}

struct wui_tk_gpu_slot_rows {
    wui_tk_grid_surface_key key;
    wui_tk_rect2i bounds;
    wui_tk_rect2i clip;
    uint64_t *keys;
    int32_t capacity;
};

void wui_tk_gpu_slot_history_release(struct wui_tk_gpu_slot_history *history) {
    if (history->slots) {
        for (uint32_t i = 0u; i < history->count; i++) {
            free(history->slots[i].keys);
        }
        free(history->slots);
    }
    *history = (struct wui_tk_gpu_slot_history){0};
}

static bool slot_changes(
    struct wui_tk_gpu_slot_rows *rows, const wui_tk_gpu_grid_frame *frame,
    uint32_t slot, wui_tk_vec2i canvas, wui_tk_damage *damage) {
    const wui_tk_grid_view *grid = &frame->grid_slots[slot];
    wui_tk_rect2i clip = {0};
    if (!wui_tk_rect2i_is_empty(rows->clip) && grid->ops &&
        grid->cells.x > 0 && grid->cells.y > 0) {
        clip = wui_tk_rect2i_intersect(grid->rect, rows->clip);
    }
    rows->clip = (wui_tk_rect2i){0};
    if (wui_tk_rect2i_is_empty(clip)) {
        wui_tk_damage_add(damage, rows->bounds);
        rows->bounds = (wui_tk_rect2i){0};
        return true;
    }
    const wui_tk_cell_metrics *m;
    wui_tk_font_instance *font = slot_font(frame->fonts, grid, &m);
    if (!font) {
        return false;
    }
    int32_t ch = m->cell_h;
    int32_t first, end;
    slot_row_range(grid, clip, ch, &first, &end);
    int32_t count = end - first;
    if (count > rows->capacity) {
        if ((uint64_t)count * sizeof(uint64_t) > SIZE_MAX) {
            return false;
        }
        uint64_t *keys = (uint64_t *)realloc(rows->keys, (size_t)count * sizeof(*keys));
        if (!keys) {
            return false;
        }
        rows->keys = keys;
        rows->capacity = count;
    }
    wui_tk_grid_surface_key key = wui_tk_grid_surface_key_make(
        canvas, grid, grid->rect, font, m->cell_w, ch, frame->base);
    bool same = wui_tk_rect2i_eq(rows->bounds, clip) &&
                wui_tk_grid_surface_key_eq(&rows->key, &key);
    if (!same) {
        wui_tk_damage_add(damage, rows->bounds);
        wui_tk_damage_add(damage, clip);
        rows->key = key;
        rows->bounds = clip;
    }
    for (int32_t r = first; r < end; r++) {
        uint64_t k = grid->ops->row_key ? grid->ops->row_key(grid->source, r) : 0u;
        if (same && (!k || k != rows->keys[r - first])) {
            /* The lower half of a double-height glyph can extend one pixel
             * into the following row when the cell height is odd. */
            int64_t y = (int64_t)grid->rect.y + (int64_t)r * ch;
            int32_t top = y < clip.y ? clip.y : (int32_t)y;
            int64_t bottom = y + ch + (ch & 1);
            if (bottom > (int64_t)clip.y + clip.height) {
                bottom = (int64_t)clip.y + clip.height;
            }
            wui_tk_damage_add(damage, wui_tk_rect2i_make(
                clip.x, top, clip.width, (int32_t)(bottom - top)));
        }
        rows->keys[r - first] = k;
    }
    return true;
}

void wui_tk_gpu_external_damage(
    struct wui_tk_gpu_slot_history *history, const wui_tk_gpu_grid_frame *frame,
    wui_tk_vec2i canvas, wui_tk_damage *damage) {
    uint32_t n = frame->grid_slot_count;
    if (history->count && !history->slots) {
        wui_tk_damage_add_all(damage);
        history->count = 0u;
    }
    if (history->count != n) {
        for (uint32_t i = 0u; i < history->count; i++) {
            wui_tk_damage_add(damage, history->slots[i].bounds);
        }
        wui_tk_gpu_slot_history_release(history);
    }
    if (!frame->ui || !wui_tk_scene_is_valid(frame->ui) ||
        n > WUI_TK_GPU_SLOT_ROW_CACHE_LIMIT || (n && (!frame->grid_slots || !frame->fonts))) {
        goto fail;
    }
    if (n && !history->slots) {
        history->slots = (struct wui_tk_gpu_slot_rows *)calloc(n, sizeof(*history->slots));
        if (!history->slots) {
            goto fail;
        }
        history->count = n;
    }
    /* A scene can omit a slot or reference it through several clips. */
    for (uint32_t i = 0u; i < frame->ui->op_count; i++) {
        const wui_tk_scene_op *op = &frame->ui->ops[i];
        if (op->kind == WUI_TK_OP_IMAGE) {
            wui_tk_render_damage_image(op, canvas, damage);
        } else if (op->kind == WUI_TK_OP_GRID_SLOT && op->data_offset < n) {
            wui_tk_rect2i clip = op->bounds_px;
            if (wui_tk_rect2i_clip(&clip, canvas)) {
                struct wui_tk_gpu_slot_rows *rows = &history->slots[op->data_offset];
                rows->clip = wui_tk_rect2i_union(rows->clip, clip);
            }
        }
    }
    for (uint32_t i = 0u; i < n; i++) {
        if (!slot_changes(&history->slots[i], frame, i, canvas, damage)) {
            goto fail;
        }
    }
    return;

fail:
    wui_tk_gpu_slot_history_release(history);
    history->count = n;
    wui_tk_damage_add_all(damage);
}

static bool build_grid_slot(
    struct wui_tk_gpu_build *b, wui_tk_font_session *fonts,
    const wui_tk_grid_view *grid, uint32_t slot, wui_tk_rect2i eff_clip,
    bool has_later_slot, bool repaint) {
    if (!fonts || !grid || !grid->ops || grid->cells.x <= 0 || grid->cells.y <= 0 ||
        wui_tk_rect2i_is_empty(eff_clip)) {
        return true;
    }
    const wui_tk_cell_metrics *metrics;
    wui_tk_font_instance *font = slot_font(fonts, grid, &metrics);
    if (!font) {
        return true;
    }
    wui_tk_rect2i fill_rect = wui_tk_rect2i_intersect(grid->rect, eff_clip);
    if (wui_tk_rect2i_is_empty(fill_rect)) {
        return true;
    }

    int32_t cw = metrics->cell_w;
    int32_t ch = metrics->cell_h;
    int32_t r0, r1;
    slot_row_range(grid, fill_rect, ch, &r0, &r1);

    int32_t c0 = 0;
    if (fill_rect.x > grid->rect.x) {
        int64_t left = ((int64_t)fill_rect.x - grid->rect.x) / cw;
        /* Include one neighbor column so glyph overhang and wide heads stay intact. */
        if (left > 0) {
            left--;
        }
        c0 = left > grid->cells.x ? grid->cells.x : (int32_t)left;
    }
    int64_t c1_64 = ((int64_t)fill_rect.x + fill_rect.width - grid->rect.x + cw - 1) / cw + 1;
    int32_t c1 = c1_64 <= c0 ? c0 : (c1_64 > grid->cells.x ? grid->cells.x : (int32_t)c1_64);

    struct grid_geometry geo = {
        .grid = grid,
        .font = font,
        .rect = grid->rect,
        .cw = cw,
        .ch = ch,
        .cols = c1,
        .rows = r1,
    };
    struct grid_walk w = {
        .b = b,
        .geo = &geo,
        .decor = wui_tk_decor_get(b->decor, metrics),
        .font_version = wui_tk_font_instance_cache_key(font),
        .default_bg = grid->default_bg | 0xFF000000u,
        .cursor_color = grid->cursor_color,
    };
    struct wui_tk_decor_key dk = wui_tk_decor_key_of(metrics);
    w.decor_version =
        wui_tk_hash64_finish(((uint64_t)(uint32_t)dk.cw << 32) | (uint32_t)dk.ch) ^
        wui_tk_hash64_finish(((uint64_t)(uint32_t)dk.baseline << 32) | (uint32_t)dk.thickness);

    struct wui_tk_gpu_ascii_l0 *l0 = b->atlas.ascii_l0;
    if (l0->font_version != w.font_version || l0->atlas_gen != b->atlas.gen) {
        memset(l0->entries, 0, sizeof(l0->entries));
        l0->font_version = w.font_version;
        l0->atlas_gen = b->atlas.gen;
    }

    wui_tk_font_session *session = wui_tk_font_instance_session(font);
    struct gpu_row_cache_key cur_key = {
        .ops = grid->ops,
        .font_version = w.font_version,
        .atlas_gen = b->atlas.gen,
        .decor_version = w.decor_version,
        .palette_gen = grid->palette_gen,
        .intern_epoch = wui_tk_glyph_intern_epoch(session),
        .default_fg = grid->default_fg,
        .default_bg = grid->default_bg,
        .cursor_color = grid->cursor_color,
        .selection_fg = grid->selection_fg,
        .selection_bg = grid->selection_bg,
        .rect_x = geo.rect.x,
        .cw = cw,
        .ch = ch,
        .col_start = c0,
        .cols = c1 - c0,
        .cells_x = grid->cells.x,
        .reverse_video = grid->reverse_video,
        .blink_on = grid->blink_on,
        .has_decor = (w.decor != NULL),
    };

    int32_t vis_rows = r1 - r0;
    struct wui_tk_gpu_row_cache *rc = slot_row_cache_get(b, slot);
    /* Swap empty streams directly with rc->spare[s] when no later grid slot can append
     * to them, matching build_grid()'s zero-copy path without touching cur_spare. */
    uint8_t swapped_mask = 0u;
    if (rc && !has_later_slot) {
        for (int s = 0; s < 4; s++) {
            if (b->streams[s].n == 0u) {
                swapped_mask |= (uint8_t)(1u << s);
            }
        }
    }
    bool swap_match = rc && swapped_mask == rc->prev_swapped_mask &&
                      (swapped_mask == 0u || rc->prev_frame == b->last_grid_frame);
    bool use_cache = rc && rc->valid && !repaint && swap_match &&
                     gpu_row_cache_key_eq(&rc->key, &cur_key);
    for (int s = 0; s < 4; s++) {
        if ((swapped_mask & (1u << s)) != 0u) {
            struct wui_tk_gpu_stream tmp = b->streams[s];
            b->streams[s] = rc->spare[s];
            rc->spare[s] = tmp;
            b->streams[s].n = 0u;
        }
    }
    if (swapped_mask != 0u && b->row_cache) {
        b->row_cache->valid = false;
    }
    if (use_cache) {
        struct gpu_row_slice *tmp_rows = rc->prev_rows;
        rc->prev_rows = rc->cur_rows;
        rc->cur_rows = tmp_rows;
        int tmp_cap = rc->prev_cap;
        rc->prev_cap = rc->cur_cap;
        rc->cur_cap = tmp_cap;
    } else if (rc) {
        rc->valid = false;
    }
    uint32_t read_base[4] = {
        (rc && (rc->prev_swapped_mask & 1u) != 0u) ? 1u : 0u, 0u, 0u, 0u,
    };

    bool record_rows = false;
    if (rc && vis_rows > 0) {
        if (vis_rows <= rc->cur_cap) {
            record_rows = true;
        } else {
            struct gpu_row_slice *p = (struct gpu_row_slice *)realloc(
                rc->cur_rows, (size_t)vis_rows * sizeof(*p));
            if (p) {
                rc->cur_rows = p;
                rc->cur_cap = vis_rows;
                record_rows = true;
            }
        }
    }

    uint32_t base[4] = {
        b->streams[0].n, b->streams[1].n, b->streams[2].n, b->streams[3].n,
    };
    struct wui_tk_gpu_glyph_inst *fill = push_glyph(b, WUI_TK_GPU_ST_BG);
    if (!fill) {
        if (rc) {
            rc->valid = false;
        }
        return false;
    }
    rect2i_to_vec4(fill_rect, fill->rect);
    rect_to_vec4(0.0f, 0.0f, 0.0f, 0.0f, fill->uv);
    opaque_color_of(w.default_bg, 1.0f, fill->color);
    fill->mode = WUI_TK_GPU_MODE_SOLID;
    fill->blend = WUI_TK_GPU_BLEND_PREMUL;
    fill->pad[0] = 0u;
    fill->pad[1] = 0u;

    uint32_t row_base[4] = {
        b->streams[0].n, b->streams[1].n, b->streams[2].n, b->streams[3].n,
    };

    const wui_tk_grid_walk_sink sink = {
        .cell = grid_cell,
        .run = grid_run,
        .text = grid_text,
        .ctx = &w,
    };

    bool walk_reserved = false;
    bool hash_built = false;
    bool hash_failed = false;
    uint32_t hash_mask = 0u;
    int last_delta = 0;
    int32_t total = grid->cells.x;
    bool all_hit_unmoved = use_cache && r0 == rc->prev_r0 && vis_rows == rc->prev_n;

    for (int32_t row = r0; row < r1 && !b->failed && !b->atlas.full; row++) {
        int row_idx = row - r0;
        uint64_t rk = grid->ops->row_key ? grid->ops->row_key(grid->source, row) : 0u;
        wui_tk_grid_line_size ls = grid->ops->line_size
            ? grid->ops->line_size(grid->source, row)
            : WUI_TK_LINE_SINGLE;
        int64_t cur_row_y = (int64_t)geo.rect.y + (int64_t)row * ch;
        uint32_t start[4] = {
            b->streams[0].n - row_base[0],
            b->streams[1].n - row_base[1],
            b->streams[2].n - row_base[2],
            b->streams[3].n - row_base[3],
        };
        w.row_uncacheable = false;

        int hit_idx = -1;
        if (use_cache && rk != 0u) {
            uint8_t ls_u8 = (uint8_t)ls;
            if (row_slice_matches(rc, row_idx, rk, ls_u8)) {
                hit_idx = row_idx;
            } else if (row_slice_matches(rc, row_idx + 1, rk, ls_u8)) {
                hit_idx = row_idx + 1;
                last_delta = -1;
            } else if (row_slice_matches(rc, row_idx - 1, rk, ls_u8)) {
                hit_idx = row_idx - 1;
                last_delta = 1;
            } else if (last_delta != 0 && row_slice_matches(rc, row_idx - last_delta, rk, ls_u8)) {
                hit_idx = row_idx - last_delta;
            } else if (!hash_failed) {
                if (!hash_built) {
                    hash_built = row_cache_build_hash(rc, &hash_mask);
                    hash_failed = !hash_built;
                }
                if (hash_built) {
                    hit_idx = row_cache_find_hash(rc, hash_mask, rk, ls_u8);
                    if (hit_idx >= 0) {
                        last_delta = row_idx - hit_idx;
                    }
                }
            }
        }

        if (hit_idx >= 0) {
            const struct gpu_row_slice *src = &rc->prev_rows[hit_idx];
            float dy = (float)(cur_row_y - src->row_y);
            if (hit_idx != row_idx || dy != 0.0f) {
                all_hit_unmoved = false;
            }
            for (int s = 0; s < 4; s++) {
                uint32_t cnt = src->cnt[s];
                if (cnt == 0u) {
                    continue;
                }
                if (!stream_reserve(b, (enum wui_tk_gpu_stream_id)s, cnt)) {
                    break;
                }
                const struct wui_tk_gpu_glyph_inst *s_ptr =
                    (const struct wui_tk_gpu_glyph_inst *)(const void *)rc->spare[s].data +
                    read_base[s] + src->off[s];
                struct wui_tk_gpu_glyph_inst *d_ptr =
                    (struct wui_tk_gpu_glyph_inst *)(void *)b->streams[s].data +
                    b->streams[s].n;
                if (dy == 0.0f) {
                    memcpy(d_ptr, s_ptr, (size_t)cnt * sizeof(*d_ptr));
                } else {
                    copy_glyph_insts_shift_y(d_ptr, s_ptr, cnt, dy);
                }
                b->streams[s].n += cnt;
            }
        } else {
            all_hit_unmoved = false;
            if (!walk_reserved) {
                if (!wui_tk_grid_walk_reserve(total)) {
                    b->failed = true;
                    break;
                }
                walk_reserved = true;
            }
            w.row = row;
            w.line_size = ls;
            bool double_w = (ls != WUI_TK_LINE_SINGLE);
            int32_t logical_cols = double_w
                ? (total / 2 > 0 ? total / 2 : (total > 0 ? 1 : 0))
                : total;
            int32_t c0_walk = double_w ? c0 / 2 : c0;
            int32_t c1_walk = double_w ? (c1 + 1) / 2 : c1;
            if (c1_walk > logical_cols) {
                c1_walk = logical_cols;
            }
            if (c0_walk < c1_walk) {
                if (!wui_tk_grid_walk_row_cols(font, grid, row, logical_cols, c0_walk, c1_walk,
                                               WUI_TK_GRID_WALK_PEEK, &sink)) {
                    b->failed = true;
                    break;
                }
                bg_flush(&w);
            }
        }

        if (record_rows) {
            rc->cur_rows[row_idx] = (struct gpu_row_slice){
                .key = w.row_uncacheable ? 0u : rk,
                .row_y = cur_row_y,
                .line_size = (uint8_t)ls,
                .off = { start[0], start[1], start[2], start[3] },
                .cnt = {
                    (b->streams[0].n - row_base[0]) - start[0],
                    (b->streams[1].n - row_base[1]) - start[1],
                    (b->streams[2].n - row_base[2]) - start[2],
                    (b->streams[3].n - row_base[3]) - start[3],
                },
            };
        }
    }

    bool ok = !b->failed && !b->atlas.full;
    if (rc) {
        if (ok && record_rows && wui_tk_glyph_intern_epoch(session) == cur_key.intern_epoch) {
            bool copy_ok = true;
            if (!all_hit_unmoved && swapped_mask != 0x0Fu) {
                for (int s = 0; s < 4; s++) {
                    if ((swapped_mask & (1u << s)) != 0u) {
                        continue;
                    }
                    uint32_t cnt = b->streams[s].n - row_base[s];
                    if (cnt > rc->cur_spare[s].cap) {
                        uint32_t cap = rc->cur_spare[s].cap ? rc->cur_spare[s].cap : 256u;
                        while (cap < cnt) {
                            cap = cap > UINT32_MAX / 2u ? cnt : cap * 2u;
                        }
                        uint8_t *p = (uint8_t *)realloc(
                            rc->cur_spare[s].data,
                            (size_t)cap * sizeof(struct wui_tk_gpu_glyph_inst));
                        if (!p) {
                            copy_ok = false;
                            break;
                        }
                        rc->cur_spare[s].data = p;
                        rc->cur_spare[s].cap = cap;
                    }
                    if (cnt > 0u) {
                        memcpy(rc->cur_spare[s].data,
                               b->streams[s].data +
                                   (size_t)row_base[s] * sizeof(struct wui_tk_gpu_glyph_inst),
                               (size_t)cnt * sizeof(struct wui_tk_gpu_glyph_inst));
                    }
                    rc->cur_spare[s].n = cnt;
                }
                if (copy_ok) {
                    for (int s = 0; s < 4; s++) {
                        if ((swapped_mask & (1u << s)) != 0u) {
                            continue;
                        }
                        struct wui_tk_gpu_stream tmp = rc->spare[s];
                        rc->spare[s] = rc->cur_spare[s];
                        rc->cur_spare[s] = tmp;
                    }
                }
            } else if (all_hit_unmoved && swapped_mask == 0u) {
                struct gpu_row_slice *tmp_rows = rc->prev_rows;
                rc->prev_rows = rc->cur_rows;
                rc->cur_rows = tmp_rows;
                int tmp_cap = rc->prev_cap;
                rc->prev_cap = rc->cur_cap;
                rc->cur_cap = tmp_cap;
            }
            if (copy_ok) {
                rc->key = cur_key;
                rc->prev_frame = b->frame;
                rc->prev_r0 = r0;
                rc->prev_n = vis_rows;
                rc->prev_swapped_mask = swapped_mask;
                rc->valid = true;
            } else {
                rc->valid = false;
            }
        } else {
            rc->valid = false;
        }
    }
    if (!ok) {
        return false;
    }

    int64_t gx1 = (int64_t)grid->rect.x + (int64_t)grid->cells.x * (int64_t)cw;
    int64_t gy1 = (int64_t)grid->rect.y + (int64_t)grid->cells.y * (int64_t)ch;
    int64_t cx0 = fill_rect.x > grid->rect.x ? fill_rect.x : grid->rect.x;
    int64_t cy0 = fill_rect.y > grid->rect.y ? fill_rect.y : grid->rect.y;
    int64_t cx1 = (int64_t)fill_rect.x + fill_rect.width;
    int64_t cy1 = (int64_t)fill_rect.y + fill_rect.height;
    if (gx1 < cx1) cx1 = gx1;
    if (gy1 < cy1) cy1 = gy1;
    wui_tk_rect2i cell_scissor = (cx1 > cx0 && cy1 > cy0)
        ? wui_tk_rect2i_make((int32_t)cx0, (int32_t)cy0, (int32_t)(cx1 - cx0), (int32_t)(cy1 - cy0))
        : wui_tk_rect2i_make(0, 0, 0, 0);

    cmd_stream_range(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_BG,
                     base[0], b->streams[0].n - base[0], eff_clip, WUI_TK_GPU_CMD_MODE_SOLID);
    cmd_stream_range(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_INK,
                     base[1], b->streams[1].n - base[1], cell_scissor,
                     WUI_TK_GPU_CMD_MODE_ALPHA | WUI_TK_GPU_CMD_MODE_COLOR);
    cmd_stream_range(b, WUI_TK_GPU_CMD_SUBPX, WUI_TK_GPU_ST_SUBPX,
                     base[2], b->streams[2].n - base[2], cell_scissor, WUI_TK_GPU_CMD_MODE_SUBPX);
    cmd_stream_range(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_DECO,
                     base[3], b->streams[3].n - base[3], cell_scissor,
                     WUI_TK_GPU_CMD_MODE_SOLID | WUI_TK_GPU_CMD_MODE_ALPHA);
    return !b->failed && !b->atlas.full;
}
#endif /* WUI_TK_ENABLE_CELL_GRID */

static void emit_solid(
    struct wui_tk_gpu_build *b, wui_tk_rect2i r, const float color[4],
    uint32_t blend, wui_tk_rect2i canvas_rect) {
    struct wui_tk_gpu_cmd *c =
        cmd_open(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_UI, canvas_rect, 0, blend);
    struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
    if (!c || !in) {
        return;
    }
    c->count++;
    c->mode_mask |= WUI_TK_GPU_CMD_MODE_SOLID;
    if (color[3] < 1.0f) {
        c->mode_mask |= WUI_TK_GPU_CMD_MODE_ALPHA_LT1;
    }
    rect2i_to_vec4(r, in->rect);
    rect_to_vec4(0.0f, 0.0f, 0.0f, 0.0f, in->uv);
    memcpy(in->color, color, sizeof(in->color));
    in->mode = WUI_TK_GPU_MODE_SOLID;
    in->blend = blend;
    in->pad[0] = 0u;
    in->pad[1] = 0u;
}

static void emit_shape(
    struct wui_tk_gpu_build *b, wui_tk_rect2i scissor, wui_tk_rect2i shape,
    const float color[4], float radius, enum wui_tk_gpu_shape_mode mode, uint32_t blur) {
    struct wui_tk_gpu_cmd *c = cmd_open(
        b, WUI_TK_GPU_CMD_SHAPE, WUI_TK_GPU_ST_SHAPE, scissor, 0, WUI_TK_GPU_BLEND_PREMUL);
    struct wui_tk_gpu_shape_inst *in =
        (struct wui_tk_gpu_shape_inst *)stream_push(b, WUI_TK_GPU_ST_SHAPE);
    if (!c || !in) {
        return;
    }
    c->count++;
    rect2i_to_vec4(shape, in->rect);
    memcpy(in->color, color, sizeof(in->color));
    in->radius = radius;
    in->mode = (uint32_t)mode;
    in->blur = blur;
    in->blend = WUI_TK_GPU_BLEND_PREMUL;
}

/* Rounded corners and Gaussian shadows both use one symmetric alpha tile.
 * For shadows the final row and column additionally hold the edge profiles. */
static const struct wui_tk_gpu_atlas_entry *shape_mask(
    struct wui_tk_gpu_build *b, int radius, int blur, int side) {
    const struct wui_tk_gpu_atlas_entry *cached = atlas_find(
        &b->atlas, (uint64_t)radius, (uint64_t)blur, SPACE_SHAPE);
    if (cached) {
        return cached;
    }
    /* Optional masks must not evict glyphs or grow the atlas by themselves. */
    uint32_t pixels = (uint32_t)(side * side);
    if (b->atlas.shape_texels + pixels > (uint32_t)(b->atlas.size * b->atlas.size / 4)) {
        return NULL;
    }
    struct wui_tk_gpu_atlas_entry entry = {
        .id = (uint64_t)radius, .version = (uint64_t)blur, .space = SPACE_SHAPE,
        .w = (uint16_t)side, .rows = (uint16_t)side, .kind = KIND_ALPHA,
    };
    uint32_t *dst = atlas_stage(b, side, side, &entry.x, &entry.y);
    if (!dst) {
        b->atlas.full = false;
        return NULL;
    }
    if (blur) {
        const wui_tk_shadow_mask *mask = wui_tk_shadow_mask_shape(radius, blur);
        if (!mask || (radius && !mask->tile)) {
            /* A CPU allocation failure leaves this reservation unused. */
            memset(dst, 0, (size_t)pixels * sizeof(*dst));
            b->atlas.shape_texels += pixels;
            return NULL;
        }
        int span = 2 * (radius + mask->extent) + 2;
        wui_tk_rect2i box = { mask->extent, mask->extent, span, span };
        for (int y = 0; y < side; y++) {
            for (int x = 0; x < side; x++) {
                *dst++ = (uint32_t)wui_tk_shadow_coverage(mask, box, wui_tk_vec2i_make(x, y)) << 24;
            }
        }
    } else {
        for (int y = 0; y < side; y++) {
            for (int x = 0; x < side; x++) {
                *dst++ = (uint32_t)wui_tk_shape_corner_cov(
                    (float)(x - radius) + 0.5f, (float)(y - radius) + 0.5f, (float)radius) << 24;
            }
        }
    }
    b->atlas.shape_texels += pixels;
    if (!atlas_insert(b, &entry)) {
        return NULL;
    }
    return atlas_find(&b->atlas, entry.id, entry.version, SPACE_SHAPE);
}

static const struct wui_tk_gpu_atlas_entry *stroke_mask(
    struct wui_tk_gpu_build *b, int radius, int stroke, int side) {
    const struct wui_tk_gpu_atlas_entry *cached = atlas_find(
        &b->atlas, (uint64_t)radius, (uint64_t)stroke, SPACE_STROKE);
    if (cached) {
        return cached;
    }
    uint32_t pixels = (uint32_t)(side * side);
    if (b->atlas.shape_texels + pixels > (uint32_t)(b->atlas.size * b->atlas.size / 4)) {
        return NULL;
    }
    struct wui_tk_gpu_atlas_entry entry = {
        .id = (uint64_t)radius, .version = (uint64_t)stroke, .space = SPACE_STROKE,
        .w = (uint16_t)side, .rows = (uint16_t)side, .kind = KIND_ALPHA,
    };
    uint32_t *dst = atlas_stage(b, side, side, &entry.x, &entry.y);
    if (!dst) {
        b->atlas.full = false;
        return NULL;
    }
    float rf = (float)radius;
    float ir = (float)(radius - stroke);
    for (int y = 0; y < side; y++) {
        float dy = (y < radius) ? (float)(y - radius) + 0.5f : 0.0f;
        for (int x = 0; x < side; x++) {
            float dx = (x < radius) ? (float)(x - radius) + 0.5f : 0.0f;
            int outer_c = (dx == 0.0f || dy == 0.0f)
                ? 255 : wui_tk_shape_corner_cov(dx, dy, rf);
            if (outer_c > 0 && x >= stroke && y >= stroke) {
                int inner_c = (ir > 0.0f)
                    ? ((dx == 0.0f || dy == 0.0f) ? 255 : wui_tk_shape_corner_cov(dx, dy, ir))
                    : 255;
                outer_c = outer_c > inner_c ? outer_c - inner_c : 0;
            }
            *dst++ = (uint32_t)outer_c << 24;
        }
    }
    b->atlas.shape_texels += pixels;
    if (!atlas_insert(b, &entry)) {
        return NULL;
    }
    return atlas_find(&b->atlas, entry.id, entry.version, SPACE_STROKE);
}

static void emit_mask_patch(
    struct wui_tk_gpu_build *b, wui_tk_rect2i dst, wui_tk_rect2i clip,
    wui_tk_rect2i canvas, const float color[4], float u, float v, int du, int dv) {
    wui_tk_rect2i paint = wui_tk_rect2i_intersect(dst, clip);
    if (wui_tk_rect2i_is_empty(paint)) {
        return;
    }
    struct wui_tk_gpu_cmd *c = cmd_open(
        b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_UI, canvas, 0, WUI_TK_GPU_BLEND_PREMUL);
    struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
    if (!c || !in) {
        return;
    }
    c->count++;
    c->mode_mask |= WUI_TK_GPU_CMD_MODE_ALPHA;
    u += (float)(paint.x - dst.x) * (float)du;
    v += (float)(paint.y - dst.y) * (float)dv;
    rect2i_to_vec4(paint, in->rect);
    rect_to_vec4(u, v, u + (float)paint.width * (float)du,
                 v + (float)paint.height * (float)dv, in->uv);
    memcpy(in->color, color, sizeof(in->color));
    in->mode = WUI_TK_GPU_MODE_ALPHA;
    in->blend = WUI_TK_GPU_BLEND_PREMUL;
    in->pad[0] = 0u;
    in->pad[1] = 0u;
}

static bool emit_sliced_shape(
    struct wui_tk_gpu_build *b, wui_tk_rect2i box, wui_tk_rect2i visible,
    wui_tk_rect2i canvas, const float color[4], int radius, int blur) {
    int margin_x, margin_y, side;
    if (blur) {
        margin_x = margin_y = radius + 2 * wui_tk_shadow_extent(blur);
        if (box.width < 2 * margin_x || box.height < 2 * margin_y) {
            return false; /* Opposite sides of a narrow shadow can overlap. */
        }
        side = margin_x + 1;
    } else {
        if (radius <= 0 || radius > 64) {
            return false;
        }
        margin_x = margin_y = radius;
        side = radius;
    }
    const struct wui_tk_gpu_atlas_entry *mask = shape_mask(b, radius, blur, side);
    if (!mask) {
        return false;
    }
    wui_tk_rect2i scissor = choose_scissor(b, visible, visible, canvas);
    wui_tk_vec2i end = wui_tk_rect2i_end(box);
    int x[] = { box.x, wui_tk_sat_i32((int64_t)box.x + margin_x), end.x - margin_x, end.x };
    int y[] = { box.y, wui_tk_sat_i32((int64_t)box.y + margin_y), end.y - margin_y, end.y };
    int edge = blur ? side - 1 : side;
    const float u[] = { (float)(mask->x + edge - margin_x),
                        (float)(mask->x + edge) + 0.5f, (float)(mask->x + edge) };
    const float v[] = { (float)(mask->y + edge - margin_y),
                        (float)(mask->y + edge) + 0.5f, (float)(mask->y + edge) };
    const int step[] = { 1, 0, -1 };
    if (!blur) {
        /* Three nonoverlapping solid strips; only the four corners sample the atlas. */
        wui_tk_rect2i strips[] = {
            { x[1], box.y, x[2] - x[1], box.height },
            { box.x, y[1], margin_x, y[2] - y[1] },
            { x[2], y[1], margin_x, y[2] - y[1] },
        };
        for (size_t i = 0; i < sizeof(strips) / sizeof(strips[0]); i++) {
            wui_tk_rect2i r = wui_tk_rect2i_intersect(strips[i], visible);
            if (!wui_tk_rect2i_is_empty(r)) {
                emit_solid(b, r, color, WUI_TK_GPU_BLEND_PREMUL, scissor);
            }
        }
    }
    for (int j = 0; j < 3; j++) {
        for (int i = 0; i < 3; i++) {
            if (!blur && (i == 1 || j == 1)) {
                continue;
            }
            wui_tk_rect2i dst = { x[i], y[j], x[i + 1] - x[i], y[j + 1] - y[j] };
            emit_mask_patch(b, dst, visible, scissor, color, u[i], v[j], step[i], step[j]);
        }
    }
    return true;
}

static bool emit_sliced_rounded_stroke(
    struct wui_tk_gpu_build *b, wui_tk_rect2i box, wui_tk_rect2i visible,
    wui_tk_rect2i canvas, const float color[4], int radius, int stroke) {
    if (radius <= 0 || stroke <= 0) {
        return false;
    }
    if (!b->cache_shape_masks && (int64_t)visible.width * visible.height < 1024) {
        return false;
    }
    int m = wui_tk_max_i32(radius, stroke);
    if (box.width <= 2 * m || box.height <= 2 * m) {
        return false;
    }
    wui_tk_vec2i end = wui_tk_rect2i_end(box);
    int inner_x = wui_tk_sat_i32((int64_t)box.x + m);
    int inner_y = wui_tk_sat_i32((int64_t)box.y + m);
    int inner_w = (end.x - m) - inner_x;
    int inner_h = (end.y - m) - inner_y;
    if (inner_w <= 0 || inner_h <= 0) {
        return false;
    }
    wui_tk_rect2i scissor = choose_scissor(b, visible, visible, canvas);
    /* Four solid straight border strips between the corner quadrants. */
    wui_tk_rect2i edges[] = {
        { inner_x,        box.y,          inner_w, stroke  },
        { inner_x,        end.y - stroke, inner_w, stroke  },
        { box.x,          inner_y,        stroke,  inner_h },
        { end.x - stroke, inner_y,        stroke,  inner_h },
    };
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        wui_tk_rect2i r = wui_tk_rect2i_intersect(edges[i], visible);
        if (!wui_tk_rect2i_is_empty(r)) {
            emit_solid(b, r, color, WUI_TK_GPU_BLEND_PREMUL, scissor);
        }
    }
    /* Even on backends that draw fills analytically, a shared corner mask keeps
     * sliced strokes in one batch instead of changing the scissor at each corner. */
    const struct wui_tk_gpu_atlas_entry *mask =
        m <= 64 ? stroke_mask(b, radius, stroke, m) : NULL;
    wui_tk_rect2i corners[] = {
        { box.x,     box.y,     m, m },
        { end.x - m, box.y,     m, m },
        { box.x,     end.y - m, m, m },
        { end.x - m, end.y - m, m, m },
    };
    if (mask) {
        const float ux[4] = {
            (float)mask->x, (float)(mask->x + m),
            (float)mask->x, (float)(mask->x + m),
        };
        const float vy[4] = {
            (float)mask->y, (float)mask->y,
            (float)(mask->y + m), (float)(mask->y + m),
        };
        const int du[4] = { 1, -1, 1, -1 };
        const int dv[4] = { 1, 1, -1, -1 };
        for (size_t i = 0; i < 4u; i++) {
            emit_mask_patch(b, corners[i], visible, scissor, color, ux[i], vy[i], du[i], dv[i]);
        }
        return true;
    }
    for (size_t i = 0; i < sizeof(corners) / sizeof(corners[0]); i++) {
        wui_tk_rect2i sc = wui_tk_rect2i_intersect(corners[i], visible);
        if (!wui_tk_rect2i_is_empty(sc)) {
            emit_shape(b, sc, box, color, (float)radius,
                       WUI_TK_GPU_SHAPE_ROUNDED, (uint32_t)stroke);
        }
    }
    return true;
}

static int image_slot(struct wui_tk_gpu_build *b, const wui_tk_image_ref *image) {
    struct wui_tk_gpu_image_slot *victim = NULL;
    for (int i = 0; i < b->n_images; i++) {
        struct wui_tk_gpu_image_slot *e = &b->images[i];
        bool same_buffer = (e->pixels == image->pixels && wui_tk_vec2i_eq(e->size, image->size));
        if (same_buffer && e->gen == image->gen && (image->gen || e->frame == b->frame)) {
            e->used = ++b->image_clock;
            e->frame = b->frame;
            return i;
        }
        if (e->frame == b->frame) {
            continue;
        }
        bool victim_same = victim && victim->pixels == image->pixels &&
                           wui_tk_vec2i_eq(victim->size, image->size);
        if (!victim || (same_buffer && !victim_same) ||
            (same_buffer == victim_same && e->used < victim->used)) {
            victim = e;
        }
    }
    if (!victim) {
        if (b->n_images >= 32766) {
            return -1;
        }
        if (!wui_tk_grow_i32(&b->images, &b->cap_images, b->n_images + 1, sizeof(*b->images))) {
            return -1;
        }
        victim = &b->images[b->n_images++];
    }
    *victim = (struct wui_tk_gpu_image_slot){
        .pixels = image->pixels,
        .gen = image->gen,
        .size = image->size,
        .used = ++b->image_clock,
        .frame = b->frame,
        .dirty = true,
    };
    return (int)(victim - b->images);
}

static int gpu_image_ref(struct wui_tk_gpu_build *b, wui_tk_image_handle image) {
    for (int i = 0; i < b->n_gpu_images; i++) {
        if (b->gpu_images[i].index == image.index &&
            b->gpu_images[i].generation == image.generation) {
            return -(i + 1);
        }
    }
    if (b->n_gpu_images >= 32767) {
        return 0;
    }
    if (!wui_tk_grow_i32(&b->gpu_images, &b->cap_gpu_images, b->n_gpu_images + 1,
                         sizeof(*b->gpu_images))) {
        return 0;
    }
    int idx = b->n_gpu_images++;
    b->gpu_images[idx] = image;
    return -(idx + 1);
}

static uint32_t float_to_u32(float v) {
    uint32_t bits = 0u;
    memcpy(&bits, &v, sizeof(bits));
    return bits;
}

static void scene_gpu_image(
    struct wui_tk_gpu_build *b, const wui_tk_scene_op *op,
    wui_tk_rect2i clip, wui_tk_rect2i canvas_rect) {
    if (wui_tk_image_handle_is_nil(op->image) || op->color0.a == 0u) {
        return;
    }
    wui_tk_rect2i dst = op->bounds_px;
    if (wui_tk_rect2i_is_empty(dst)) {
        return;
    }
    wui_tk_rect2i vis = wui_tk_rect2i_intersect(dst, clip);
    wui_tk_vec2i canvas_size = { canvas_rect.width, canvas_rect.height };
    if (!wui_tk_rect2i_clip(&vis, canvas_size)) {
        return;
    }
    int img_ref = gpu_image_ref(b, op->image);
    if (img_ref == 0) {
        b->failed = true;
        return;
    }
    wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(clip, canvas_rect);
    wui_tk_rect2i scissor = choose_scissor(b, dst, eff_clip, canvas_rect);
    struct wui_tk_gpu_cmd *c = cmd_open(
        b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_UI, scissor, img_ref, WUI_TK_GPU_BLEND_PREMUL);
    struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
    if (!c || !in) {
        return;
    }
    c->count++;
    c->mode_mask |= WUI_TK_GPU_CMD_MODE_COMPLEX;
    wui_tk_rect2f uv = wui_tk_rect2f_is_empty(op->uv)
        ? wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f)
        : op->uv;
    int32_t r = gpu_nonneg_i32(op->corner_radii[0]);
    int32_t max_r = wui_tk_min_i32(dst.width, dst.height) / 2;
    if (r > max_r) r = max_r;

    rect2i_to_vec4(dst, in->rect);
    rect_to_vec4(uv.x, uv.y, uv.x + uv.width, uv.y + uv.height, in->uv);
    gpu_color_lut(wui_tk_color_to_argb32(op->color0), 1.0f, in->color);
    in->mode = (op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR)
        ? WUI_TK_GPU_MODE_GPU_IMAGE_LINEAR
        : WUI_TK_GPU_MODE_GPU_IMAGE;
    in->blend = WUI_TK_GPU_BLEND_PREMUL;
    in->pad[0] = float_to_u32((float)r);
    in->pad[1] = 0u;
}

static const struct wui_tk_gpu_atlas_entry *atlas_pack_cpu_image(
    struct wui_tk_gpu_build *b, const wui_tk_image_ref *image) {
    int w = image->size.x;
    int h = image->size.y;
    if (w > b->atlas.size || h > b->atlas.size) {
        return NULL;
    }
    uint64_t id = (uint64_t)(uintptr_t)image->pixels;
    uint64_t ver = image->gen ^ ((uint64_t)(uint32_t)w << 32) ^ ((uint64_t)(uint32_t)h << 48);
    const struct wui_tk_gpu_atlas_entry *cached =
        atlas_find(&b->atlas, id, ver, SPACE_IMAGE);
    if (cached) {
        return cached;
    }
    uint32_t pixels = (uint32_t)(w * h);
    if (b->atlas.shape_texels + pixels > (uint32_t)(b->atlas.size * b->atlas.size / 4)) {
        return NULL;
    }
    struct wui_tk_gpu_atlas_entry entry = {
        .id = id, .version = ver, .space = SPACE_IMAGE,
        .w = (uint16_t)w, .rows = (uint16_t)h, .kind = KIND_COLOR,
    };
    bool prev_full = b->atlas.full;
    uint32_t *dst = atlas_stage(b, w, h, &entry.x, &entry.y);
    if (!dst) {
        b->atlas.full = prev_full;
        return NULL;
    }
    memcpy(dst, image->pixels, (size_t)pixels * 4u);
    b->atlas.shape_texels += pixels;
    if (!atlas_insert(b, &entry)) {
        return NULL;
    }
    return atlas_find(&b->atlas, id, ver, SPACE_IMAGE);
}

/* A few solid spans can share the UI draw call and avoid a texture upload
 * for a changing strip. Bound both the scan and the extra instance count. */
static bool emit_repeated_strip(
    struct wui_tk_gpu_build *b, const wui_tk_image_ref *image, wui_tk_rect2i dst,
    wui_tk_rect2i r, wui_tk_rect2i scissor) {
    const uint32_t *px = image->pixels;
    int w = image->size.x, h = image->size.y;
    if (memcmp(px, px + w, (size_t)(h - 1) * (size_t)w * sizeof(*px))) {
        return false;
    }
    px += r.x - dst.x;
    enum { MAX_SPANS = 16 };
    struct { int first, width; } spans[MAX_SPANS];
    int count = 0;
    for (int x = 0; x < r.width;) {
        int first = x++;
        while (x < r.width && px[x] == px[first]) x++;
        if (!(px[first] >> 24)) continue;
        if (count == MAX_SPANS) return false;
        spans[count].first = first;
        spans[count++].width = x - first;
    }
    for (int i = 0; i < count; i++) {
        int first = spans[i].first;
        wui_tk_rect2i rect = { r.x + first, r.y, spans[i].width, r.height };
        /* The image stores premultiplied channels. The solid shader expects
         * straight RGB and multiplies by alpha after color conversion. */
        float color[4];
        gpu_color_lut(px[first], 1.0f, color);
        for (int j = 0; j < 3; j++) color[j] /= color[3];
        emit_solid(b, rect, color, WUI_TK_GPU_BLEND_PREMUL, scissor);
    }
    return true;
}

static void scene_image(
    struct wui_tk_gpu_build *b, const wui_tk_scene *s, const wui_tk_scene_op *op,
    wui_tk_rect2i clip, wui_tk_rect2i canvas_rect) {
    if (!(op->flags & WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS)) {
        scene_gpu_image(b, op, clip, canvas_rect);
        return;
    }
    const wui_tk_image_ref *image = wui_tk_scene_op_cpu_image(s, op);
    if (!image || !image->pixels || image->size.x <= 0 || image->size.y <= 0) {
        return;
    }
    wui_tk_rect2i dst = op->bounds_px, uv = op->uv_px;
    if (wui_tk_rect2i_is_empty(dst) || wui_tk_rect2i_is_empty(uv)) {
        return;
    }
    wui_tk_rect2i r = wui_tk_rect2i_intersect(dst, clip);
    wui_tk_vec2i canvas_size = { canvas_rect.width, canvas_rect.height };
    if (!wui_tk_rect2i_clip(&r, canvas_size)) {
        return;
    }
    int32_t radius = gpu_nonneg_i32(op->corner_radii[0]);
    int32_t max_r = wui_tk_min_i32(dst.width, dst.height) / 2;
    if (radius > max_r) radius = max_r;

    wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(clip, canvas_rect);
    uint32_t tint = wui_tk_color_to_argb32(op->color0);
    if (!b->cache_shape_masks && image->size.y <= 8 &&
        image->size.x >= 16 && image->size.x <= 512 &&
        radius == 0 && !(op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) &&
        op->opacity == 255u && (tint == 0u || tint == 0xFFFFFFFFu) &&
        dst.width == image->size.x && dst.height == image->size.y &&
        uv.x == 0 && uv.y == 0 && uv.width == dst.width && uv.height == dst.height &&
        emit_repeated_strip(b, image, dst, r, choose_scissor(b, r, eff_clip, canvas_rect))) {
        return;
    }
    /* Pack small 1:1 untinted nearest-sampled cached icons and thin dot strips
     * directly into the shared atlas so they batch into the main UI draw call. */
    if (b->cache_shape_masks && radius == 0 && !(op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) &&
        image->gen != 0u && image->size.x <= 1200 && image->size.y <= 64 &&
        (int64_t)image->size.x * image->size.y <= 8192 &&
        dst.width == uv.width && dst.height == uv.height &&
        uv.x >= 0 && uv.y >= 0 &&
        (int64_t)uv.x + uv.width <= image->size.x &&
        (int64_t)uv.y + uv.height <= image->size.y &&
        (tint == 0u || tint == 0xFFFFFFFFu)) {
        const struct wui_tk_gpu_atlas_entry *e = atlas_pack_cpu_image(b, image);
        if (e) {
            wui_tk_rect2i scissor = choose_scissor(b, r, eff_clip, canvas_rect);
            struct wui_tk_gpu_cmd *c = cmd_open(
                b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_UI, scissor, 0, WUI_TK_GPU_BLEND_PREMUL);
            struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
            if (!c || !in) {
                return;
            }
            c->count++;
            c->mode_mask |= WUI_TK_GPU_CMD_MODE_COLOR;
            int64_t ax = (int64_t)e->x + uv.x + ((int64_t)r.x - dst.x);
            int64_t ay = (int64_t)e->y + uv.y + ((int64_t)r.y - dst.y);
            rect2i_to_vec4(r, in->rect);
            rect_to_vec4((float)ax, (float)ay, (float)(ax + r.width), (float)(ay + r.height),
                         in->uv);
            white_of(u8_to_f32[op->opacity], in->color);
            in->mode = WUI_TK_GPU_MODE_COLOR;
            in->blend = WUI_TK_GPU_BLEND_PREMUL;
            in->pad[0] = 0u;
            in->pad[1] = 0u;
            return;
        }
    }
    int slot = image_slot(b, image);
    if (slot < 0) {
        b->failed = true;
        return;
    }
    if (radius > 0) {
        wui_tk_rect2i scissor = choose_scissor(b, dst, eff_clip, canvas_rect);
        struct wui_tk_gpu_cmd *c = cmd_open(
            b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_UI, scissor, slot + 1, WUI_TK_GPU_BLEND_PREMUL);
        struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
        if (!c || !in) {
            return;
        }
        c->count++;
        c->mode_mask |= WUI_TK_GPU_CMD_MODE_COMPLEX;
        rect2i_to_vec4(dst, in->rect);
        rect_to_vec4((float)uv.x, (float)uv.y,
                     (float)((int64_t)uv.x + uv.width), (float)((int64_t)uv.y + uv.height), in->uv);
        gpu_color_lut(tint ? tint : 0xFFFFFFFFu, u8_to_f32[op->opacity], in->color);
        in->mode = (op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR)
            ? WUI_TK_GPU_MODE_IMAGE_LINEAR
            : WUI_TK_GPU_MODE_IMAGE;
        in->blend = WUI_TK_GPU_BLEND_PREMUL;
        in->pad[0] = float_to_u32((float)radius);
        in->pad[1] = 0u;
        return;
    }
    wui_tk_rect2i scissor = choose_scissor(b, r, eff_clip, canvas_rect);
    struct wui_tk_gpu_cmd *c = cmd_open(
        b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_UI, scissor, slot + 1, WUI_TK_GPU_BLEND_PREMUL);
    struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
    if (!c || !in) {
        return;
    }
    c->count++;
    c->mode_mask |= WUI_TK_GPU_CMD_MODE_COMPLEX;
    float sx = (float)((int64_t)r.x - dst.x), sy = (float)((int64_t)r.y - dst.y);
    float dx = (float)uv.width / (float)dst.width, dy = (float)uv.height / (float)dst.height;
    rect2i_to_vec4(r, in->rect);
    rect_to_vec4((float)uv.x + sx * dx, (float)uv.y + sy * dy,
                 (float)uv.x + (sx + (float)r.width) * dx,
                 (float)uv.y + (sy + (float)r.height) * dy, in->uv);
    gpu_color_lut(tint ? tint : 0xFFFFFFFFu, u8_to_f32[op->opacity], in->color);
    in->mode = (op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR)
        ? WUI_TK_GPU_MODE_IMAGE_LINEAR
        : WUI_TK_GPU_MODE_IMAGE;
    in->blend = WUI_TK_GPU_BLEND_PREMUL;
    in->pad[0] = 0u;
    in->pad[1] = 0u;
}

static void scene_text(
    struct wui_tk_gpu_build *b, wui_tk_font_instance *fi, const wui_tk_scene *s,
    const wui_tk_scene_op *op, wui_tk_rect2i clip, wui_tk_rect2i canvas_rect) {
    if (!fi || op->grid_text.advance <= 0 || op->grid_text.cell_h <= 0) {
        return;
    }
    wui_tk_str text = wui_tk_scene_op_text(s, op);
    if (wui_tk_str_is_empty(text)) {
        return;
    }
    wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(clip, wui_tk_scene_grid_text_ink(s, op));
    wui_tk_vec2i canvas_size = { canvas_rect.width, canvas_rect.height };
    if (!wui_tk_rect2i_clip(&eff_clip, canvas_size)) {
        return;
    }
    const int max_rows = wui_tk_min_i32(
        op->grid_text.cell_h, (int)wui_tk_font_instance_metrics(fi)->cell_h);
    const uint16_t flags = wui_tk_font_style_of_grid_text(op->grid_text.flags);
    const uint64_t version = wui_tk_font_instance_cache_key(fi);
    float color[4];
    gpu_color_lut(wui_tk_color_to_argb32(op->color0), 1.0f, color);
    const int64_t eff_x0 = eff_clip.x;
    const int64_t eff_y0 = eff_clip.y;
    const int64_t eff_x1 = (int64_t)eff_clip.x + eff_clip.width;
    const int64_t eff_y1 = (int64_t)eff_clip.y + eff_clip.height;
    const uint64_t ver_mix = (version * UINT64_C(0x9E3779B97F4A7C15)) ^
                             ((uint64_t)SPACE_UI << 56) ^ UINT64_C(0xA5A5A5A5);
    int64_t tx = op->bounds_px.x;
    for (size_t i = 0u; i < text.len;) {
        uint32_t cp = 0u;
        int32_t cells = 1;
        int adv = wui_tk_utf8_run_next(wui_tk_str_from(text.data + i, text.len - i), &cp, &cells);
        if (adv <= 0) {
            break;
        }
        i += (size_t)adv;
        if (tx + 382 > eff_x0) {
            uint64_t id = (uint64_t)cp | ((uint64_t)flags << 32);
            struct wui_tk_gpu_atlas_entry e;
            const struct wui_tk_gpu_atlas_entry *hit =
                atlas_find_prehashed(&b->atlas, id, version, SPACE_UI, ver_mix);
            if (hit) {
                e = *hit;
            } else if (!atlas_add_glyph(b, id, version, SPACE_UI,
                                        wui_tk_glyph_cache_fetch(fi, cp, flags), true, &e)) {
                return;
            }
            int rows = wui_tk_min_i32((int)e.rows, max_rows);
            if (e.kind != KIND_NONE && rows > 0) {
                int64_t gx = tx + e.x_offset;
                int64_t gy = op->bounds_px.y;
                if (gx < eff_x1 && gy < eff_y1 && gx + e.w > eff_x0 && gy + rows > eff_y0) {
                    wui_tk_rect2i quad = {
                        wui_tk_sat_i32(gx), wui_tk_sat_i32(gy), (int32_t)e.w, rows
                    };
                    wui_tk_rect2i scissor = choose_scissor(b, quad, eff_clip, canvas_rect);
                    bool subpx = (e.kind == KIND_SUBPX);
                    enum wui_tk_gpu_cmd_kind kind =
                        subpx ? WUI_TK_GPU_CMD_SUBPX : WUI_TK_GPU_CMD_GLYPH;
                    struct wui_tk_gpu_cmd *c = cmd_open(
                        b, kind, WUI_TK_GPU_ST_UI, scissor, 0, WUI_TK_GPU_BLEND_PREMUL);
                    struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
                    if (!c || !in) {
                        return;
                    }
                    c->count++;
                    rect_to_vec4((float)gx, (float)gy, (float)e.w, (float)rows, in->rect);
                    rect_to_vec4((float)e.x, (float)e.y, (float)(e.x + e.w), (float)(e.y + rows),
                                 in->uv);
                    if (e.kind == KIND_COLOR) {
                        white_of(color[3], in->color);
                        in->mode = WUI_TK_GPU_MODE_COLOR;
                        c->mode_mask |= WUI_TK_GPU_CMD_MODE_COLOR;
                    } else if (subpx) {
                        memcpy(in->color, color, sizeof(in->color));
                        in->mode = WUI_TK_GPU_MODE_SUBPX;
                        c->mode_mask |= WUI_TK_GPU_CMD_MODE_SUBPX;
                    } else {
                        memcpy(in->color, color, sizeof(in->color));
                        in->mode = WUI_TK_GPU_MODE_ALPHA;
                        c->mode_mask |= WUI_TK_GPU_CMD_MODE_ALPHA;
                    }
                    in->blend = WUI_TK_GPU_BLEND_PREMUL;
                    in->pad[0] = 0u;
                    in->pad[1] = 0u;
                }
            }
        }
        tx += (int64_t)cells * op->grid_text.advance;
        if (tx >= eff_x1 + 128) {
            break;
        }
    }
}

/* The pending instances start at the stream cursor. Opening the command
 * before advancing the cursor preserves batching with the preceding run. */
static bool commit_run_glyphs(
    struct wui_tk_gpu_build *b, uint8_t kind, wui_tk_rect2i scissor,
    uint32_t end, uint16_t mask) {
    struct wui_tk_gpu_cmd *cmd = cmd_open(
        b, (enum wui_tk_gpu_cmd_kind)kind, WUI_TK_GPU_ST_UI, scissor, 0,
        WUI_TK_GPU_BLEND_PREMUL);
    if (!cmd) {
        return false;
    }
    struct wui_tk_gpu_stream *stream = &b->streams[WUI_TK_GPU_ST_UI];
    cmd->count += end - stream->n;
    cmd->mode_mask |= mask;
    stream->n = end;
    return true;
}

/* Shapes the pixel-space text run op with the role-based font system of fonts and emits a
 * glyph instance per visible glyph. Use paint to reject glyphs outside the repaint and clip
 * for the scissor. The caller restricts drawing to the actual damage rectangles. Copy glyph
 * texels before the next shaping call can grow or reclaim the role-based atlas. */
static void scene_text_run(
    struct wui_tk_gpu_build *b, wui_tk_font_session *fonts, const wui_tk_scene *s,
    const wui_tk_scene_op *op, wui_tk_rect2i clip, wui_tk_rect2i paint,
    wui_tk_rect2i canvas_rect) {
    wui_tk_scene_text_run_info info;
    if (!fonts || !wui_tk_scene_text_run_get(s, op, &info) || info.color.a == 0u) {
        return;
    }
    wui_tk_font_text_run_layout layout;
    wui_tk_status st = wui_tk_font_shape_scene_text(fonts, &info, &layout);
    if (st != WUI_TK_OK) {
        if (st == WUI_TK_ERR_OUT_OF_MEMORY) {
            b->failed = true;
        }
        return;
    }
    if (layout.glyph_count == 0u) {
        return;
    }

    const int64_t eff_x0 = paint.x;
    const int64_t eff_y0 = paint.y;
    const int64_t eff_x1 = (int64_t)paint.x + paint.width;
    const int64_t eff_y1 = (int64_t)paint.y + paint.height;
    const int64_t ox = op->bounds_px.x;
    const int64_t oy = op->bounds_px.y;
    const uint32_t atlas_w = layout.atlas.width;
    const uint32_t atlas_h = layout.atlas.height;

    float color[4];
    gpu_color_lut(wui_tk_color_to_argb32(info.color), 1.0f, color);

    const uint64_t cache_key = layout.cache_key;
    const uint64_t ver_mix = (cache_key * UINT64_C(0x9E3779B97F4A7C15)) ^
                             ((uint64_t)SPACE_PROP << 56) ^ UINT64_C(0xA5A5A5A5);

    struct wui_tk_gpu_stream *ui_s = &b->streams[WUI_TK_GPU_ST_UI];
    wui_tk_rect2i scissor = canvas_rect;
    const int32_t right = clip.x + clip.width;
    const int32_t bottom = clip.y + clip.height;
    uint8_t active_kind = WUI_TK_GPU_CMD_GLYPH;
    uint32_t end = ui_s->n;
    uint16_t pending_mask = 0u;

    for (uint32_t i = 0u; i < layout.glyph_count; i++) {
        const wui_tk_font_run_glyph *g = &layout.glyphs[i];
        if (g->width == 0u || g->height == 0u ||
            (uint32_t)g->atlas_x + g->width > atlas_w ||
            (uint32_t)g->atlas_y + g->height > atlas_h) {
            continue;
        }
        int64_t gx = ox + g->x;
        int64_t gy = oy + g->y;
        if (gx >= eff_x1 || gy >= eff_y1 || gx + g->width <= eff_x0 || gy + g->height <= eff_y0) {
            continue;
        }
        uint64_t id = (uint64_t)g->atlas_x | ((uint64_t)g->atlas_y << 16) |
                      ((uint64_t)g->width << 32) | ((uint64_t)g->height << 48);
        struct wui_tk_gpu_atlas_entry e;
        const struct wui_tk_gpu_atlas_entry *hit =
            atlas_find_prehashed(&b->atlas, id, cache_key, SPACE_PROP, ver_mix);
        if (hit) {
            e = *hit;
        } else if (!atlas_add_prop_glyph(b, id, cache_key, &layout.atlas, g, &e)) {
            return;
        }
        bool subpx = (e.kind == KIND_SUBPX);
        uint8_t kind = (uint8_t)(subpx ? WUI_TK_GPU_CMD_SUBPX : WUI_TK_GPU_CMD_GLYPH);
        if (kind != active_kind) {
            if (pending_mask && !commit_run_glyphs(b, active_kind, scissor, end, pending_mask)) {
                return;
            }
            active_kind = kind;
            pending_mask = 0;
            scissor = canvas_rect;
        }
        if (gx < clip.x || gy < clip.y || gx + g->width > right || gy + g->height > bottom) {
            scissor = clip;
        }
        if (WUI_TK_EXPECT(end == ui_s->cap, 0) &&
            !stream_reserve(b, WUI_TK_GPU_ST_UI, end - ui_s->n + 1u)) {
            return;
        }
        struct wui_tk_gpu_glyph_inst *out =
            (struct wui_tk_gpu_glyph_inst *)(void *)ui_s->data + end++;
        out->rect[0] = (float)gx;
        out->rect[1] = (float)gy;
        out->rect[2] = (float)e.w;
        out->rect[3] = (float)e.rows;
        out->uv[0] = (float)e.x;
        out->uv[1] = (float)e.y;
        out->uv[2] = (float)(e.x + e.w);
        out->uv[3] = (float)(e.y + e.rows);
        if (e.kind == KIND_COLOR) {
            white_of(color[3], out->color);
            out->mode = WUI_TK_GPU_MODE_COLOR;
            pending_mask |= WUI_TK_GPU_CMD_MODE_COLOR;
        } else {
            memcpy(out->color, color, sizeof(out->color));
            out->mode = subpx ? WUI_TK_GPU_MODE_SUBPX : WUI_TK_GPU_MODE_ALPHA;
            pending_mask |= subpx ? WUI_TK_GPU_CMD_MODE_SUBPX : WUI_TK_GPU_CMD_MODE_ALPHA;
        }
        out->blend = WUI_TK_GPU_BLEND_PREMUL;
        out->pad[0] = 0u;
        out->pad[1] = 0u;
    }
    if (pending_mask) {
        commit_run_glyphs(b, active_kind, scissor, end, pending_mask);
    }
}

static bool op_outside_clip(
    const wui_tk_scene *s, const wui_tk_scene_op *op, wui_tk_rect2i clip) {
    wui_tk_rect2i ink = (op->kind == WUI_TK_OP_GRID_TEXT)
        ? wui_tk_scene_grid_text_ink(s, op)
        : wui_tk_scene_op_is_text_run_px(op) ? wui_tk_scene_text_run_ink(op)
        : op->bounds_px;
    return wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(ink, clip));
}

static void scene_rect(
    struct wui_tk_gpu_build *b, wui_tk_rect2i rect, wui_tk_rect2i clip,
    uint32_t color, float opacity_mult, uint32_t blend, wui_tk_rect2i canvas_rect) {
    wui_tk_rect2i r = wui_tk_rect2i_intersect(rect, clip);
    wui_tk_vec2i canvas_size = { canvas_rect.width, canvas_rect.height };
    if (!wui_tk_rect2i_clip(&r, canvas_size)) {
        return;
    }
    wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(clip, canvas_rect);
    wui_tk_rect2i scissor = choose_scissor(b, r, eff_clip, canvas_rect);
    float c[4];
    gpu_color_lut(color, opacity_mult, c);
    emit_solid(b, r, c, blend, scissor);
}

static void emit_triangle(
    struct wui_tk_gpu_build *b, wui_tk_vec2f v0, wui_tk_vec2f v1, wui_tk_vec2f v2,
    const float color[4], uint32_t blend, wui_tk_rect2i scissor) {
    struct wui_tk_gpu_cmd *c =
        cmd_open(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_UI, scissor, 0, blend);
    struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
    if (!c || !in) {
        return;
    }
    c->count++;
    c->mode_mask |= WUI_TK_GPU_CMD_MODE_COMPLEX;
    rect_to_vec4(v0.x, v0.y, v1.x, v1.y, in->rect);
    rect_to_vec4(v2.x, v2.y, 0.0f, 0.0f, in->uv);
    memcpy(in->color, color, sizeof(in->color));
    in->mode = WUI_TK_GPU_MODE_TRIANGLE;
    in->blend = blend;
    in->pad[0] = 0u;
    in->pad[1] = 0u;
}

static void scene_rect_f(
    struct wui_tk_gpu_build *b, const wui_tk_scene *s, const wui_tk_scene_op *op,
    wui_tk_rect2i clip, wui_tk_rect2i canvas_rect) {
    wui_tk_rect2i vis = wui_tk_rect2i_intersect(op->bounds_px, clip);
    wui_tk_vec2i canvas_size = { canvas_rect.width, canvas_rect.height };
    if (!wui_tk_rect2i_clip(&vis, canvas_size)) {
        return;
    }
    wui_tk_xform xf = (op->xform_slot < s->xform_count)
        ? s->xforms[op->xform_slot]
        : wui_tk_xform_identity();
    float color[4];
    gpu_color_lut(wui_tk_color_to_argb32(op->color0), wui_tk_xform_opacity(xf), color);
    uint32_t blend = (uint32_t)op->blend;
    if (blend >= WUI_TK_GPU_BLEND_COUNT) {
        blend = WUI_TK_GPU_BLEND_PREMUL;
    }
    if (blend != WUI_TK_GPU_BLEND_NONE && color[3] <= 0.0f) {
        return;
    }
    wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(clip, canvas_rect);
    wui_tk_rect2f br = op->bounds;
    if (xf.xy == 0.0f && xf.yx == 0.0f) {
        wui_tk_vec2f p0 = wui_tk_xform_apply(xf, wui_tk_vec2f_make(br.x, br.y));
        wui_tk_vec2f p1 = wui_tk_xform_apply(
            xf, wui_tk_vec2f_make(br.x + br.width, br.y + br.height));
        float x0 = fmaxf(fminf(p0.x, p1.x), (float)eff_clip.x);
        float y0 = fmaxf(fminf(p0.y, p1.y), (float)eff_clip.y);
        float x1 = fminf(fmaxf(p0.x, p1.x), (float)(eff_clip.x + eff_clip.width));
        float y1 = fminf(fmaxf(p0.y, p1.y), (float)(eff_clip.y + eff_clip.height));
        if (!(x1 > x0 && y1 > y0)) {
            return;
        }
        wui_tk_rect2i scissor = choose_scissor(b, vis, eff_clip, canvas_rect);
        struct wui_tk_gpu_cmd *c =
            cmd_open(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_UI, scissor, 0, blend);
        struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
        if (!c || !in) {
            return;
        }
        c->count++;
        c->mode_mask |= WUI_TK_GPU_CMD_MODE_SOLID;
        if (color[3] < 1.0f) {
            c->mode_mask |= WUI_TK_GPU_CMD_MODE_ALPHA_LT1;
        }
        rect_to_vec4(x0, y0, x1 - x0, y1 - y0, in->rect);
        rect_to_vec4(0.0f, 0.0f, 0.0f, 0.0f, in->uv);
        memcpy(in->color, color, sizeof(in->color));
        in->mode = WUI_TK_GPU_MODE_SOLID;
        in->blend = blend;
        in->pad[0] = 0u;
        in->pad[1] = 0u;
        return;
    }
    wui_tk_rect2i scissor = choose_scissor(b, op->bounds_px, eff_clip, canvas_rect);
    wui_tk_vec2f c0 = wui_tk_xform_apply(xf, wui_tk_vec2f_make(br.x, br.y));
    wui_tk_vec2f c1 = wui_tk_xform_apply(xf, wui_tk_vec2f_make(br.x + br.width, br.y));
    wui_tk_vec2f c2 = wui_tk_xform_apply(xf, wui_tk_vec2f_make(br.x + br.width, br.y + br.height));
    wui_tk_vec2f c3 = wui_tk_xform_apply(xf, wui_tk_vec2f_make(br.x, br.y + br.height));
    emit_triangle(b, c0, c1, c2, color, blend, scissor);
    emit_triangle(b, c0, c2, c3, color, blend, scissor);
}

static inline float poly_cross(wui_tk_vec2f a, wui_tk_vec2f b, wui_tk_vec2f c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

static inline bool point_in_ccw_tri(wui_tk_vec2f p, wui_tk_vec2f a, wui_tk_vec2f b, wui_tk_vec2f c) {
    return poly_cross(a, b, p) >= -1e-5f &&
           poly_cross(b, c, p) >= -1e-5f &&
           poly_cross(c, a, p) >= -1e-5f;
}

static void emit_filled_polygon(
    struct wui_tk_gpu_build *b, const wui_tk_vec2f *pts, int count,
    const float color[4], uint32_t blend, wui_tk_rect2i scissor) {
    /* Deduplicate consecutive vertices and any closing duplicate of pts[0]. */
    wui_tk_vec2f local_clean[64];
    wui_tk_vec2f *p = local_clean;
    if (count > (int)(sizeof(local_clean) / sizeof(local_clean[0]))) {
        if (!wui_tk_grow_i32(&b->poly_pts, &b->cap_poly_pts, count, sizeof(*b->poly_pts))) {
            b->failed = true;
            return;
        }
        p = b->poly_pts;
    }
    int n = 0;
    for (int i = 0; i < count; i++) {
        if (n > 0 && fabsf(pts[i].x - p[n - 1].x) <= 1e-5f &&
            fabsf(pts[i].y - p[n - 1].y) <= 1e-5f) {
            continue;
        }
        p[n++] = pts[i];
    }
    while (n > 1 && fabsf(p[n - 1].x - p[0].x) <= 1e-5f &&
           fabsf(p[n - 1].y - p[0].y) <= 1e-5f) {
        n--;
    }
    if (n < 3) {
        return;
    }

    float area2 = 0.0f;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        area2 += p[i].x * p[j].y - p[j].x * p[i].y;
    }
    if (fabsf(area2) <= 1e-5f) {
        return;
    }

    bool convex = true;
    int sign = area2 > 0.0f ? 1 : -1;
    for (int i = 0; i < n; i++) {
        float cr = poly_cross(p[i], p[(i + 1) % n], p[(i + 2) % n]);
        if (cr * (float)sign < -1e-4f) {
            convex = false;
            break;
        }
    }

    if (convex) {
        for (int i = 1; i + 1 < n && !b->failed; i++) {
            emit_triangle(b, p[0], p[i], p[i + 1], color, blend, scissor);
        }
        return;
    }

    /* Ear-clipping triangulation for concave simple polygons. */
    int local_idx[64];
    int *idx = local_idx;
    if (n > (int)(sizeof(local_idx) / sizeof(local_idx[0]))) {
        if (!wui_tk_grow_i32(&b->poly_idx, &b->cap_poly_idx, n, sizeof(*b->poly_idx))) {
            b->failed = true;
            return;
        }
        idx = b->poly_idx;
    }
    if (area2 > 0.0f) {
        for (int i = 0; i < n; i++) idx[i] = i;
    } else {
        for (int i = 0; i < n; i++) idx[i] = n - 1 - i;
    }

    int m = n;
    while (m > 3 && !b->failed) {
        int ear = -1;
        for (int i = 0; i < m; i++) {
            int i_prev = (i + m - 1) % m;
            int i_next = (i + 1) % m;
            wui_tk_vec2f a = p[idx[i_prev]];
            wui_tk_vec2f v = p[idx[i]];
            wui_tk_vec2f c = p[idx[i_next]];
            if (poly_cross(a, v, c) <= 1e-5f) {
                continue;
            }
            bool contains_other = false;
            for (int k = 0; k < m; k++) {
                if (k == i_prev || k == i || k == i_next) {
                    continue;
                }
                wui_tk_vec2f q = p[idx[k]];
                if ((fabsf(q.x - a.x) <= 1e-5f && fabsf(q.y - a.y) <= 1e-5f) ||
                    (fabsf(q.x - v.x) <= 1e-5f && fabsf(q.y - v.y) <= 1e-5f) ||
                    (fabsf(q.x - c.x) <= 1e-5f && fabsf(q.y - c.y) <= 1e-5f)) {
                    continue;
                }
                if (point_in_ccw_tri(q, a, v, c)) {
                    contains_other = true;
                    break;
                }
            }
            if (!contains_other) {
                ear = i;
                break;
            }
        }
        if (ear < 0) {
            /* Degenerate/collinear fallback: clip the most convex vertex to guarantee progress. */
            float best = -1e30f;
            ear = 0;
            for (int i = 0; i < m; i++) {
                float cr = poly_cross(p[idx[(i + m - 1) % m]], p[idx[i]], p[idx[(i + 1) % m]]);
                if (cr > best) {
                    best = cr;
                    ear = i;
                }
            }
        }
        wui_tk_vec2f a = p[idx[(ear + m - 1) % m]];
        wui_tk_vec2f v = p[idx[ear]];
        wui_tk_vec2f c = p[idx[(ear + 1) % m]];
        if (fabsf(poly_cross(a, v, c)) > 1e-5f) {
            emit_triangle(b, a, v, c, color, blend, scissor);
        }
        for (int k = ear; k + 1 < m; k++) {
            idx[k] = idx[k + 1];
        }
        m--;
    }
    if (m == 3 && !b->failed) {
        emit_triangle(b, p[idx[0]], p[idx[1]], p[idx[2]], color, blend, scissor);
    }
}

static void scene_path(
    struct wui_tk_gpu_build *b, const wui_tk_scene *s, const wui_tk_scene_op *op,
    wui_tk_rect2i clip, wui_tk_rect2i canvas_rect) {
    if (!op->data_count || op->data_offset > s->point_count ||
        op->data_count > s->point_count - op->data_offset) {
        return;
    }
    wui_tk_rect2i vis = wui_tk_rect2i_intersect(op->bounds_px, clip);
    wui_tk_vec2i canvas_size = { canvas_rect.width, canvas_rect.height };
    if (!wui_tk_rect2i_clip(&vis, canvas_size)) {
        return;
    }
    wui_tk_xform xf = (op->xform_slot < s->xform_count)
        ? s->xforms[op->xform_slot]
        : wui_tk_xform_identity();
    float color[4];
    gpu_color_lut(wui_tk_color_to_argb32(op->color0), wui_tk_xform_opacity(xf), color);
    uint32_t blend = (uint32_t)op->blend;
    if (blend >= WUI_TK_GPU_BLEND_COUNT) {
        blend = WUI_TK_GPU_BLEND_PREMUL;
    }
    if (blend != WUI_TK_GPU_BLEND_NONE && color[3] <= 0.0f) {
        return;
    }

    int n = (int)op->data_count;
    wui_tk_vec2f local_pts[64];
    wui_tk_vec2f *pts = local_pts;
    if (n > (int)(sizeof(local_pts) / sizeof(local_pts[0]))) {
        if (!wui_tk_grow_i32(&b->path_pts, &b->cap_path_pts, n, sizeof(*b->path_pts))) {
            b->failed = true;
            return;
        }
        pts = b->path_pts;
    }
    for (int i = 0; i < n; i++) {
        pts[i] = wui_tk_xform_apply(xf, s->points[op->data_offset + (uint32_t)i]);
    }

    wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(clip, canvas_rect);
    bool filled = (op->flags & WUI_TK_OP_FLAG_PATH_FILLED) != 0u;
    if (filled) {
        wui_tk_rect2i scissor = choose_scissor(b, op->bounds_px, eff_clip, canvas_rect);
        emit_filled_polygon(b, pts, n, color, blend, scissor);
    } else {
        bool closed = (op->flags & WUI_TK_OP_FLAG_PATH_CLOSED) != 0u;
        float half = op->stroke_width > 0.0f ? op->stroke_width * 0.5f : 0.5f;
        float pad = ceilf(half) + 1.0f;
        uint32_t half_bits = float_to_u32(half);
        int segs = closed ? n : n - 1;
        for (int i = 0; i < segs && !b->failed; i++) {
            wui_tk_vec2f pa = pts[i];
            wui_tk_vec2f pb = pts[(i + 1) % n];
            float x0 = fminf(pa.x, pb.x) - pad;
            float y0 = fminf(pa.y, pb.y) - pad;
            float x1 = fmaxf(pa.x, pb.x) + pad;
            float y1 = fmaxf(pa.y, pb.y) + pad;
            if (!isfinite(x0) || !isfinite(y0) || !isfinite(x1) || !isfinite(y1)) {
                continue;
            }
            int32_t ix0 = gpu_clamp_double_i32(floor((double)x0));
            int32_t iy0 = gpu_clamp_double_i32(floor((double)y0));
            int32_t ix1 = gpu_clamp_double_i32(ceil((double)x1));
            int32_t iy1 = gpu_clamp_double_i32(ceil((double)y1));
            wui_tk_rect2i seg_px = wui_tk_rect2i_make(
                ix0, iy0, wui_tk_sat_i32((int64_t)ix1 - ix0), wui_tk_sat_i32((int64_t)iy1 - iy0));
            if (wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(seg_px, eff_clip))) {
                continue;
            }
            wui_tk_rect2i scissor = choose_scissor(b, seg_px, eff_clip, canvas_rect);
            struct wui_tk_gpu_cmd *c =
                cmd_open(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_UI, scissor, 0, blend);
            struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
            if (!c || !in) {
                break;
            }
            c->count++;
            c->mode_mask |= WUI_TK_GPU_CMD_MODE_COMPLEX;
            rect_to_vec4(x0, y0, x1 - x0, y1 - y0, in->rect);
            rect_to_vec4(pa.x, pa.y, pb.x, pb.y, in->uv);
            memcpy(in->color, color, sizeof(in->color));
            in->mode = WUI_TK_GPU_MODE_LINE;
            in->blend = blend;
            in->pad[0] = half_bits;
            in->pad[1] = 0u;
        }
    }
}

static void scene_gradient(
    struct wui_tk_gpu_build *b, const wui_tk_scene *s, const wui_tk_scene_op *op,
    wui_tk_rect2i clip, wui_tk_rect2i canvas_rect) {
    wui_tk_rect2i vis = wui_tk_rect2i_intersect(op->bounds_px, clip);
    wui_tk_vec2i canvas_size = { canvas_rect.width, canvas_rect.height };
    if (!wui_tk_rect2i_clip(&vis, canvas_size)) {
        return;
    }
    wui_tk_xform xf = (op->xform_slot < s->xform_count)
        ? s->xforms[op->xform_slot]
        : wui_tk_xform_identity();
    if (xf.xy != 0.0f || xf.yx != 0.0f) {
        b->failed = true;
        return;
    }
    wui_tk_rect2f br = op->bounds;
    wui_tk_vec2f p0 = wui_tk_xform_apply(xf, wui_tk_vec2f_make(br.x, br.y));
    wui_tk_vec2f p1 = wui_tk_xform_apply(xf, wui_tk_vec2f_make(br.x + br.width, br.y + br.height));
    float x0 = fminf(p0.x, p1.x);
    float y0 = fminf(p0.y, p1.y);
    float x1 = fmaxf(p0.x, p1.x);
    float y1 = fmaxf(p0.y, p1.y);
    if (!(x1 > x0 && y1 > y0)) {
        return;
    }
    uint32_t blend = (uint32_t)op->blend;
    if (blend >= WUI_TK_GPU_BLEND_COUNT) {
        blend = WUI_TK_GPU_BLEND_PREMUL;
    }
    float opacity = wui_tk_xform_opacity(xf);
    float color0[4];
    gpu_color_lut(wui_tk_color_to_argb32(op->color0), opacity, color0);
    wui_tk_color c1 = wui_tk_color_scale_alpha(op->color1, opacity);
    wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(clip, canvas_rect);
    wui_tk_rect2i scissor = choose_scissor(b, op->bounds_px, eff_clip, canvas_rect);
    struct wui_tk_gpu_cmd *c =
        cmd_open(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_UI, scissor, 0, blend);
    struct wui_tk_gpu_glyph_inst *in = push_glyph(b, WUI_TK_GPU_ST_UI);
    if (!c || !in) {
        return;
    }
    c->count++;
    c->mode_mask |= WUI_TK_GPU_CMD_MODE_COMPLEX;
    rect_to_vec4(x0, y0, x1 - x0, y1 - y0, in->rect);
    rect_to_vec4(op->param0, op->param1, op->param2, op->param3, in->uv);
    memcpy(in->color, color0, sizeof(in->color));
    in->mode = (op->kind == WUI_TK_OP_RADIAL_GRADIENT)
        ? WUI_TK_GPU_MODE_RADIAL_GRAD
        : WUI_TK_GPU_MODE_LINEAR_GRAD;
    in->blend = blend;
    in->pad[0] = wui_tk_color_to_rgba32_le(c1);
    in->pad[1] = 0u;
}

struct gpu_rclip_stack_entry {
    wui_tk_rect2i box;
    float radii[4];
    int push_depth;
};

static bool rect2i_overlaps_i64(
    wui_tk_rect2i vis, int64_t rx, int64_t ry, int64_t rw, int64_t rh) {
    if (rw <= 0 || rh <= 0 || wui_tk_rect2i_is_empty(vis)) {
        return false;
    }
    int64_t vx0 = vis.x;
    int64_t vy0 = vis.y;
    int64_t vx1 = (int64_t)vis.x + vis.width;
    int64_t vy1 = (int64_t)vis.y + vis.height;
    return vx0 < rx + rw && rx < vx1 && vy0 < ry + rh && ry < vy1;
}

static bool gpu_rclip_touches_rect(const struct gpu_rclip_stack_entry *rc, wui_tk_rect2i vis) {
    int64_t x0 = rc->box.x;
    int64_t y0 = rc->box.y;
    int64_t x1 = (int64_t)rc->box.x + rc->box.width;
    int64_t y1 = (int64_t)rc->box.y + rc->box.height;
    int32_t tl = gpu_nonneg_i32(rc->radii[0]);
    int32_t tr = gpu_nonneg_i32(rc->radii[1]);
    int32_t br = gpu_nonneg_i32(rc->radii[2]);
    int32_t bl = gpu_nonneg_i32(rc->radii[3]);
    if (tl > 0 && rect2i_overlaps_i64(vis, x0, y0, tl, tl)) return true;
    if (tr > 0 && rect2i_overlaps_i64(vis, x1 - tr, y0, tr, tr)) return true;
    if (br > 0 && rect2i_overlaps_i64(vis, x1 - br, y1 - br, br, br)) return true;
    if (bl > 0 && rect2i_overlaps_i64(vis, x0, y1 - bl, bl, bl)) return true;
    return false;
}

static int16_t gpu_rclip_resolve(
    struct wui_tk_gpu_build *b,
    const struct gpu_rclip_stack_entry *rclips, int rclip_count,
    wui_tk_rect2i vis) {
    if (rclip_count <= 0 || wui_tk_rect2i_is_empty(vis)) {
        return -1;
    }
    struct wui_tk_gpu_rclip entry = {0};
    /* Walk innermost-first so if more than two rounded clips overlap a single quad's corners,
     * the two innermost clips govern. */
    for (int i = rclip_count - 1; i >= 0 && entry.count < 2u; i--) {
        if (!gpu_rclip_touches_rect(&rclips[i], vis)) {
            continue;
        }
        uint32_t slot = entry.count++;
        rect2i_to_vec4(rclips[i].box, entry.rect[slot]);
        memcpy(entry.radii[slot], rclips[i].radii, sizeof(entry.radii[slot]));
    }
    if (entry.count == 0u) {
        return -1;
    }
    for (int i = b->n_rclips - 1; i >= 0; i--) {
        if (memcmp(&b->rclips[i], &entry, sizeof(entry)) == 0) {
            return (int16_t)i;
        }
    }
    if (b->n_rclips >= 32767) {
        b->failed = true;
        return -1;
    }
    if (!wui_tk_grow_i32(&b->rclips, &b->cap_rclips, b->n_rclips + 1, sizeof(*b->rclips))) {
        b->failed = true;
        return -1;
    }
    int idx = b->n_rclips++;
    b->rclips[idx] = entry;
    return (int16_t)idx;
}

/* The swapchain and offscreen paths clip each repaint to the canvas. */
static inline int32_t first_ink_hit(
    const wui_tk_damage *region, wui_tk_rect2i ink, int32_t first) {
    for (int32_t i = first; i < region->count; ++i) {
        if (!wui_tk_render_ink_outside(ink, region->rects[i])) {
            return i;
        }
    }
    return -1;
}

static wui_tk_rect2i gpu_op_vis(
    const wui_tk_scene *s, const wui_tk_scene_op *op,
    wui_tk_rect2i clip, wui_tk_rect2i canvas_rect) {
    wui_tk_rect2i ink = (op->kind == WUI_TK_OP_GRID_TEXT)
        ? wui_tk_scene_grid_text_ink(s, op)
        : wui_tk_scene_op_is_text_run_px(op) ? wui_tk_scene_text_run_ink(op)
        : op->bounds_px;
    wui_tk_rect2i vis = wui_tk_rect2i_intersect(ink, clip);
    return wui_tk_rect2i_intersect(vis, canvas_rect);
}

#ifdef WUI_TK_ENABLE_CELL_GRID
struct gpu_ui_cache_key {
    const wui_tk_font_session *fonts;
    wui_tk_rect2i canvas_rect;
    wui_tk_grid_font ui_font;
    uint64_t font_epoch;
    uint64_t atlas_gen;
    uint64_t scene_hash;
    uint32_t op_count;
    uint32_t point_count;
    uint32_t text_len;
    uint32_t text_run_count;
    uint32_t xform_count;
    uint32_t cpu_image_count;
    uint32_t scope_count;
    uint32_t grid_slot_count;
    bool has_grid_slots;
    bool cache_shape_masks;
};

struct gpu_ui_cache_seg {
    uint32_t cmd_start;
    uint32_t cmd_count;
    uint32_t slot;
    wui_tk_rect2i eff_clip;
    int16_t rclip;
    bool has_later_slot;
    bool is_slot;
};

/* Compiled ST_UI/ST_SHAPE streams and draw commands for a static scoped UI scene,
 * split around WUI_TK_OP_GRID_SLOT segments so slot updates replay without re-emitting
 * UI geometry, ear-clipped paths, or proportional text runs. */
struct wui_tk_gpu_ui_cache {
    struct gpu_ui_cache_key key;
    uint64_t ufont_version;
    struct wui_tk_gpu_stream ui_stream;
    struct wui_tk_gpu_stream shape_stream;
    struct wui_tk_gpu_cmd *cmds;
    uint32_t n_cmds;
    uint32_t cap_cmds;
    struct gpu_ui_cache_seg *segs;
    uint32_t n_segs;
    uint32_t cap_segs;
    struct wui_tk_gpu_rclip *rclips;
    int n_rclips;
    int cap_rclips;
    wui_tk_image_handle *gpu_images;
    int n_gpu_images;
    int cap_gpu_images;
    uint32_t cmd_cursor;
    uint32_t seg_cmd_start;
    bool used_ufont;
    bool recording;
    bool uncacheable;
    bool valid;
};

static void ui_cache_release(struct wui_tk_gpu_ui_cache *c) {
    if (!c) {
        return;
    }
    free(c->ui_stream.data);
    free(c->shape_stream.data);
    free(c->cmds);
    free(c->segs);
    free(c->rclips);
    free(c->gpu_images);
    *c = (struct wui_tk_gpu_ui_cache){0};
}

static bool ui_cache_key_eq(
    const struct gpu_ui_cache_key *a, const struct gpu_ui_cache_key *b) {
    return a->fonts == b->fonts &&
           wui_tk_rect2i_eq(a->canvas_rect, b->canvas_rect) &&
           a->ui_font.size_pt == b->ui_font.size_pt &&
           a->ui_font.scale_120 == b->ui_font.scale_120 &&
           a->font_epoch == b->font_epoch &&
           a->atlas_gen == b->atlas_gen &&
           a->scene_hash == b->scene_hash &&
           a->op_count == b->op_count &&
           a->point_count == b->point_count &&
           a->text_len == b->text_len &&
           a->text_run_count == b->text_run_count &&
           a->xform_count == b->xform_count &&
           a->cpu_image_count == b->cpu_image_count &&
           a->scope_count == b->scope_count &&
           a->grid_slot_count == b->grid_slot_count &&
           a->has_grid_slots == b->has_grid_slots &&
           a->cache_shape_masks == b->cache_shape_masks;
}

static struct gpu_ui_cache_key ui_cache_key_of(
    const struct wui_tk_gpu_build *b, const struct wui_tk_gpu_grid_frame *frame,
    const wui_tk_scene *scene, wui_tk_rect2i canvas_rect) {
    uint64_t font_epoch = 0u;
    if (frame->fonts) {
        (void)wui_tk_font_get_epoch(frame->fonts, &font_epoch);
    }
    uint64_t h = UINT64_C(14695981039346656037);
    for (uint32_t i = 0u; i < scene->scope_count; i++) {
        const wui_tk_scene_scope *sc = &scene->scopes[i];
        uint64_t ink0 = ((uint64_t)(uint32_t)sc->ink.x << 32) | (uint32_t)sc->ink.y;
        uint64_t ink1 = ((uint64_t)(uint32_t)sc->ink.width << 32) | (uint32_t)sc->ink.height;
        uint64_t range = ((uint64_t)(uint32_t)sc->first_op << 32) | (uint32_t)sc->end_op;
        h = (h ^ sc->key) * UINT64_C(1099511628211);
        h = (h ^ sc->hash) * UINT64_C(1099511628211);
        h = (h ^ ink0) * UINT64_C(1099511628211);
        h = (h ^ ink1) * UINT64_C(1099511628211);
        h = (h ^ range) * UINT64_C(1099511628211);
    }
    wui_tk_grid_font norm_font = {
        .size_pt = frame->ui_font.size_pt > 0 ? frame->ui_font.size_pt : 0,
        .scale_120 = frame->ui_font.scale_120 ? frame->ui_font.scale_120 : 120u,
    };
    return (struct gpu_ui_cache_key){
        .fonts = frame->fonts,
        .canvas_rect = canvas_rect,
        .ui_font = norm_font,
        .font_epoch = font_epoch,
        .atlas_gen = b->atlas.gen,
        .scene_hash = h,
        .op_count = scene->op_count,
        .point_count = scene->point_count,
        .text_len = scene->text_len,
        .text_run_count = scene->text_run_count,
        .xform_count = scene->xform_count,
        .cpu_image_count = scene->cpu_image_count,
        .scope_count = scene->scope_count,
        .grid_slot_count = frame->grid_slot_count,
        .has_grid_slots = frame->grid_slots != NULL,
        .cache_shape_masks = b->cache_shape_masks,
    };
}

static bool ui_cache_grow_buf(void **ptr, uint32_t *cap, uint32_t need, size_t elem) {
    if (need <= *cap) {
        return true;
    }
    uint32_t next = *cap ? *cap : 64u;
    while (next < need) {
        next = next > UINT32_MAX / 2u ? need : next * 2u;
    }
    void *p = realloc(*ptr, (size_t)next * elem);
    if (!p) {
        return false;
    }
    *ptr = p;
    *cap = next;
    return true;
}

static void ui_cache_flush_cmds(
    struct wui_tk_gpu_ui_cache *c, struct wui_tk_gpu_build *b) {
    if (!c || !c->recording || c->uncacheable) {
        return;
    }
    uint32_t avail = b->n_cmds > c->cmd_cursor ? b->n_cmds - c->cmd_cursor : 0u;
    if (avail > 0u) {
        for (uint32_t k = 0u; k < avail; k++) {
            if (b->cmds[c->cmd_cursor + k].image > 0) {
                /* External CPU image slots rely on per-frame upload tracking (b->images[].frame). */
                c->uncacheable = true;
                return;
            }
        }
        if (avail > UINT32_MAX - c->n_cmds ||
            !ui_cache_grow_buf((void **)&c->cmds, &c->cap_cmds, c->n_cmds + avail,
                               sizeof(*c->cmds))) {
            c->uncacheable = true;
            return;
        }
        memcpy(c->cmds + c->n_cmds, b->cmds + c->cmd_cursor,
               (size_t)avail * sizeof(*c->cmds));
        c->n_cmds += avail;
    }
    c->cmd_cursor = b->n_cmds;
    b->sealed_cmds = b->n_cmds;
    if (c->n_cmds > c->seg_cmd_start) {
        if (c->n_segs == UINT32_MAX ||
            !ui_cache_grow_buf((void **)&c->segs, &c->cap_segs, c->n_segs + 1u,
                               sizeof(*c->segs))) {
            c->uncacheable = true;
            return;
        }
        c->segs[c->n_segs++] = (struct gpu_ui_cache_seg){
            .cmd_start = c->seg_cmd_start,
            .cmd_count = c->n_cmds - c->seg_cmd_start,
            .is_slot = false,
        };
        c->seg_cmd_start = c->n_cmds;
    }
}

static void ui_cache_record_slot(
    struct wui_tk_gpu_ui_cache *c, struct wui_tk_gpu_build *b,
    uint32_t slot, wui_tk_rect2i eff_clip, int16_t rclip, bool has_later_slot) {
    if (!c || !c->recording || c->uncacheable) {
        return;
    }
    ui_cache_flush_cmds(c, b);
    if (c->uncacheable) {
        return;
    }
    if (c->n_segs == UINT32_MAX ||
        !ui_cache_grow_buf((void **)&c->segs, &c->cap_segs, c->n_segs + 1u,
                           sizeof(*c->segs))) {
        c->uncacheable = true;
        return;
    }
    c->segs[c->n_segs++] = (struct gpu_ui_cache_seg){
        .slot = slot,
        .eff_clip = eff_clip,
        .rclip = rclip,
        .has_later_slot = has_later_slot,
        .is_slot = true,
    };
}

static void ui_cache_finish_record(
    struct wui_tk_gpu_ui_cache *c, struct wui_tk_gpu_build *b,
    const struct gpu_ui_cache_key *key, wui_tk_font_instance *ufont, bool used_ufont) {
    if (!c || !c->recording) {
        return;
    }
    if (c->uncacheable || b->failed || b->atlas.full) {
        c->recording = false;
        c->valid = false;
        return;
    }
    ui_cache_flush_cmds(c, b);
    c->recording = false;
    if (c->uncacheable) {
        c->valid = false;
        return;
    }
    uint32_t ui_n = b->streams[WUI_TK_GPU_ST_UI].n;
    uint32_t shape_n = b->streams[WUI_TK_GPU_ST_SHAPE].n;
    if (ui_n > 0u) {
        if (!ui_cache_grow_buf((void **)&c->ui_stream.data, &c->ui_stream.cap, ui_n,
                               sizeof(struct wui_tk_gpu_glyph_inst))) {
            c->valid = false;
            return;
        }
        memcpy(c->ui_stream.data, b->streams[WUI_TK_GPU_ST_UI].data,
               (size_t)ui_n * sizeof(struct wui_tk_gpu_glyph_inst));
    }
    c->ui_stream.n = ui_n;

    if (shape_n > 0u) {
        if (!ui_cache_grow_buf((void **)&c->shape_stream.data, &c->shape_stream.cap, shape_n,
                               sizeof(struct wui_tk_gpu_shape_inst))) {
            c->valid = false;
            return;
        }
        memcpy(c->shape_stream.data, b->streams[WUI_TK_GPU_ST_SHAPE].data,
               (size_t)shape_n * sizeof(struct wui_tk_gpu_shape_inst));
    }
    c->shape_stream.n = shape_n;

    if (b->n_rclips > 0) {
        uint32_t rc_cap = c->cap_rclips > 0 ? (uint32_t)c->cap_rclips : 0u;
        if (!ui_cache_grow_buf((void **)&c->rclips, &rc_cap, (uint32_t)b->n_rclips,
                               sizeof(*c->rclips))) {
            c->valid = false;
            return;
        }
        c->cap_rclips = (int)rc_cap;
        memcpy(c->rclips, b->rclips, (size_t)b->n_rclips * sizeof(*c->rclips));
    }
    c->n_rclips = b->n_rclips;

    if (b->n_gpu_images > 0) {
        uint32_t gi_cap = c->cap_gpu_images > 0 ? (uint32_t)c->cap_gpu_images : 0u;
        if (!ui_cache_grow_buf((void **)&c->gpu_images, &gi_cap, (uint32_t)b->n_gpu_images,
                               sizeof(*c->gpu_images))) {
            c->valid = false;
            return;
        }
        c->cap_gpu_images = (int)gi_cap;
        memcpy(c->gpu_images, b->gpu_images, (size_t)b->n_gpu_images * sizeof(*c->gpu_images));
    }
    c->n_gpu_images = b->n_gpu_images;

    c->key = *key;
    c->used_ufont = used_ufont;
    c->ufont_version = (used_ufont && ufont) ? wui_tk_font_instance_cache_key(ufont) : 0u;
    c->valid = true;
}

static bool ui_cache_replay(
    struct wui_tk_gpu_build *b, const struct wui_tk_gpu_ui_cache *c,
    const struct wui_tk_gpu_grid_frame *frame) {
    if (c->n_rclips > 0) {
        if (!wui_tk_grow_i32(&b->rclips, &b->cap_rclips, c->n_rclips, sizeof(*b->rclips))) {
            b->failed = true;
            return false;
        }
        memcpy(b->rclips, c->rclips, (size_t)c->n_rclips * sizeof(*c->rclips));
        b->n_rclips = c->n_rclips;
    }
    if (c->n_gpu_images > 0) {
        if (!wui_tk_grow_i32(&b->gpu_images, &b->cap_gpu_images, c->n_gpu_images,
                             sizeof(*b->gpu_images))) {
            b->failed = true;
            return false;
        }
        memcpy(b->gpu_images, c->gpu_images, (size_t)c->n_gpu_images * sizeof(*c->gpu_images));
        b->n_gpu_images = c->n_gpu_images;
    }
    if (c->ui_stream.n > 0u) {
        if (!stream_reserve(b, WUI_TK_GPU_ST_UI, c->ui_stream.n)) {
            return false;
        }
        memcpy(b->streams[WUI_TK_GPU_ST_UI].data, c->ui_stream.data,
               (size_t)c->ui_stream.n * sizeof(struct wui_tk_gpu_glyph_inst));
        b->streams[WUI_TK_GPU_ST_UI].n = c->ui_stream.n;
    }
    if (c->shape_stream.n > 0u) {
        if (!stream_reserve(b, WUI_TK_GPU_ST_SHAPE, c->shape_stream.n)) {
            return false;
        }
        memcpy(b->streams[WUI_TK_GPU_ST_SHAPE].data, c->shape_stream.data,
               (size_t)c->shape_stream.n * sizeof(struct wui_tk_gpu_shape_inst));
        b->streams[WUI_TK_GPU_ST_SHAPE].n = c->shape_stream.n;
    }
    for (uint32_t i = 0u; i < c->n_segs && !b->failed && !b->atlas.full; i++) {
        const struct gpu_ui_cache_seg *seg = &c->segs[i];
        if (!seg->is_slot) {
            if (seg->cmd_count > UINT32_MAX - b->n_cmds ||
                !WUI_TK_GROW(b->cmds, b->cap_cmds, b->n_cmds + seg->cmd_count)) {
                b->failed = true;
                return false;
            }
            memcpy(b->cmds + b->n_cmds, c->cmds + seg->cmd_start,
                   (size_t)seg->cmd_count * sizeof(*b->cmds));
            b->n_cmds += seg->cmd_count;
        } else {
            b->active_rclip = seg->rclip;
            (void)build_grid_slot(
                b, frame->fonts, &frame->grid_slots[seg->slot], seg->slot,
                seg->eff_clip, seg->has_later_slot, frame->repaint);
            b->active_rclip = -1;
        }
    }
    b->active_rclip = -1;
    return !b->failed && !b->atlas.full;
}
#endif

/* Only the cell grid build defines this type; other builds pass NULL to build_scene(). */
struct wui_tk_gpu_ui_cache;

static bool build_scene(
    struct wui_tk_gpu_build *b, wui_tk_font_session *fonts, wui_tk_font_instance *ufont,
    const wui_tk_grid_font *ui_font_desc, const wui_tk_scene *scene,
    wui_tk_rect2i canvas_rect, wui_tk_rect2i clip, bool allow_mixed_instances,
    const struct wui_tk_grid_view *grid_slots, uint32_t grid_slot_count, bool repaint,
    struct wui_tk_gpu_ui_cache *ui_rec, bool *out_used_ufont,
    wui_tk_font_instance **out_ufont) {
    wui_tk_rect2i inline_stack[32];
    wui_tk_rect2i *stack = b->clips ? b->clips : inline_stack;
    int stack_cap = b->clips ? b->cap_clips : (int)(sizeof(inline_stack) / sizeof(inline_stack[0]));
    int depth = 0;
    struct gpu_rclip_stack_entry inline_rclips[16];
    struct gpu_rclip_stack_entry *rclip_stack = b->rounded_clips ? b->rounded_clips : inline_rclips;
    int rclip_cap = b->rounded_clips ? b->cap_rounded_clips
                                    : (int)(sizeof(inline_rclips) / sizeof(inline_rclips[0]));
    int rclip_count = 0;
    bool ufont_resolved = (ufont != NULL);
    bool used_ufont = false;
    const wui_tk_vec2i canvas_size = { canvas_rect.width, canvas_rect.height };

    if (!allow_mixed_instances && scene->instance_count > 0u) {
        b->failed = true;
        return false;
    }

    /* Pixel scenes have one clipped ink box per operation. Reject misses
     * before loading the operation. Empty boxes include clip pushes and
     * pops, which must still update the stack. */
    const wui_tk_damage *region = b->region;
    const wui_tk_scene_op_key *keys = region && !wui_tk_damage_is_all(region) &&
        scene->op_key_count == scene->op_count && wui_tk_rect2i_eq(clip, canvas_rect)
        ? scene->op_keys : NULL;
    for (uint32_t i = 0u; i < scene->op_count && !b->failed && !b->atlas.full; i++) {
        bool tracked = keys && keys[i].ink.width > 0;
        int32_t hit = -1;
        if (tracked) {
            if (keys[i].ink.height <= 0) {
                continue;
            }
            hit = first_ink_hit(region, keys[i].ink, 0);
            if (hit < 0) {
                continue;
            }
        }
        const wui_tk_scene_op *op = &scene->ops[i];
        if (!(op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)) {
            if (allow_mixed_instances) {
                continue;
            }
            b->failed = true;
            break;
        }
        if (!tracked && region && op->kind > WUI_TK_OP_POP_XFORM &&
            !wui_tk_damage_intersects(region, gpu_op_vis(scene, op, clip, canvas_rect))) {
            continue;
        }
        switch (op->kind) {
        case WUI_TK_OP_PUSH_CLIP:
            if (depth == stack_cap) {
                bool was_inline = stack == inline_stack;
                if (depth == INT_MAX || !WUI_TK_GROW_I32(b->clips, b->cap_clips, depth + 1)) {
                    b->failed = true;
                    b->active_rclip = -1;
                    return false;
                }
                if (was_inline) {
                    memcpy(b->clips, inline_stack, sizeof(inline_stack));
                }
                stack = b->clips;
                stack_cap = b->cap_clips;
            }
            stack[depth++] = clip;
            clip = wui_tk_rect2i_intersect(clip, op->bounds_px);
            if (!wui_tk_rect2i_is_empty(op->bounds_px)) {
                int32_t max_r = wui_tk_min_i32(op->bounds_px.width, op->bounds_px.height) / 2;
                float clamped[4];
                bool any_r = false;
                for (int c = 0; c < 4; c++) {
                    int32_t rv = gpu_nonneg_i32(op->corner_radii[c]);
                    if (rv > max_r) rv = max_r;
                    clamped[c] = (float)rv;
                    if (rv > 0) any_r = true;
                }
                if (any_r) {
                    /* The innermost masks touching a draw can be arbitrarily deep. */
                    if (rclip_count == rclip_cap) {
                        bool was_inline = rclip_stack == inline_rclips;
                        if (rclip_count == INT_MAX ||
                            !WUI_TK_GROW_I32(b->rounded_clips, b->cap_rounded_clips, rclip_count + 1)) {
                            b->failed = true;
                            b->active_rclip = -1;
                            return false;
                        }
                        if (was_inline) {
                            memcpy(b->rounded_clips, inline_rclips, sizeof(inline_rclips));
                        }
                        rclip_stack = b->rounded_clips;
                        rclip_cap = b->cap_rounded_clips;
                    }
                    rclip_stack[rclip_count++] = (struct gpu_rclip_stack_entry){
                        .box = op->bounds_px,
                        .radii = { clamped[0], clamped[1], clamped[2], clamped[3] },
                        .push_depth = depth,
                    };
                }
            }
            break;
        case WUI_TK_OP_POP_CLIP:
            if (depth > 0) {
                while (rclip_count > 0 && rclip_stack[rclip_count - 1].push_depth >= depth) {
                    rclip_count--;
                }
                clip = stack[--depth];
            }
            break;
        case WUI_TK_OP_RECT: {
            if (op_outside_clip(scene, op, clip)) {
                break;
            }
            b->active_rclip = gpu_rclip_resolve(
                b, rclip_stack, rclip_count, gpu_op_vis(scene, op, clip, canvas_rect));
            if ((op->flags & WUI_TK_OP_FLAG_RECT_F) != 0u) {
                scene_rect_f(b, scene, op, clip, canvas_rect);
                break;
            }
            uint32_t color = wui_tk_color_to_argb32(op->color0);
            int32_t r = gpu_nonneg_i32(op->corner_radii[0]);
            int32_t stroke = gpu_nonneg_i32(op->stroke_width);
            if (r > 0) {
                if (op->blend != WUI_TK_BLEND_PREMUL) {
                    b->failed = true;
                    break;
                }
                wui_tk_rect2i visible = wui_tk_rect2i_intersect(op->bounds_px, clip);
                if (!wui_tk_rect2i_clip(&visible, canvas_size) || !(color >> 24)) {
                    break;
                }
                int radius = wui_tk_min_i32(
                    r, wui_tk_min_i32(op->bounds_px.width / 2, op->bounds_px.height / 2));
                if (stroke > 0 && wui_tk_rect2i_is_empty(wui_tk_rect2i_inset(op->bounds_px, stroke))) {
                    stroke = 0;
                }
                float c[4];
                gpu_color_lut(color, 1.0f, c);
                bool sliced = stroke > 0
                    ? emit_sliced_rounded_stroke(
                          b, op->bounds_px, visible, canvas_rect, c, radius, stroke)
                    : (b->cache_shape_masks &&
                       emit_sliced_shape(b, op->bounds_px, visible, canvas_rect, c, radius, 0));
                if (!sliced) {
                    wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(clip, canvas_rect);
                    wui_tk_rect2i scissor = choose_scissor(b, op->bounds_px, eff_clip, canvas_rect);
                    emit_shape(b, scissor, op->bounds_px, c, (float)radius,
                               WUI_TK_GPU_SHAPE_ROUNDED, stroke > 0 ? (uint32_t)stroke : 0u);
                }
                break;
            }
            scene_rect(b, op->bounds_px, clip, color, 1.0f, (uint32_t)op->blend, canvas_rect);
            break;
        }
        case WUI_TK_OP_WAVY_UNDERLINE: {
            wui_tk_rect2i vis = gpu_op_vis(scene, op, clip, canvas_rect);
            struct wui_tk_wave_walk walk;
            if (!wui_tk_wave_begin(&walk, op, vis)) {
                break;
            }
            b->active_rclip = gpu_rclip_resolve(b, rclip_stack, rclip_count, vis);
            float color[4];
            gpu_color_lut(wui_tk_color_to_argb32(op->color0), 1.0f, color);
            wui_tk_rect2i scissor = choose_scissor(b, vis, clip, canvas_rect);
            wui_tk_rect2i r;
            while (!b->failed && wui_tk_wave_next(&walk, &r)) {
                emit_solid(b, r, color, op->blend, scissor);
            }
            break;
        }
        case WUI_TK_OP_BLEND_RECT:
            if (!op_outside_clip(scene, op, clip)) {
                b->active_rclip = gpu_rclip_resolve(
                    b, rclip_stack, rclip_count, gpu_op_vis(scene, op, clip, canvas_rect));
                scene_rect(b, op->bounds_px, clip,
                           wui_tk_color_to_argb32(op->color0) | 0xFF000000u,
                           u8_to_f32[op->opacity], (uint32_t)op->blend, canvas_rect);
            }
            break;
        case WUI_TK_OP_PATH:
            if (!op_outside_clip(scene, op, clip)) {
                b->active_rclip = gpu_rclip_resolve(
                    b, rclip_stack, rclip_count, gpu_op_vis(scene, op, clip, canvas_rect));
                scene_path(b, scene, op, clip, canvas_rect);
            }
            break;
        case WUI_TK_OP_LINEAR_GRADIENT:
        case WUI_TK_OP_RADIAL_GRADIENT:
            if (!op_outside_clip(scene, op, clip)) {
                b->active_rclip = gpu_rclip_resolve(
                    b, rclip_stack, rclip_count, gpu_op_vis(scene, op, clip, canvas_rect));
                scene_gradient(b, scene, op, clip, canvas_rect);
            }
            break;
        case WUI_TK_OP_CIRCLE: {
            int32_t radius = gpu_nonneg_i32(op->param0);
            if (op_outside_clip(scene, op, clip) || radius <= 0 || !op->opacity) {
                break;
            }
            wui_tk_rect2i visible = wui_tk_rect2i_intersect(op->bounds_px, clip);
            if (!wui_tk_rect2i_clip(&visible, canvas_size)) {
                break;
            }
            b->active_rclip = gpu_rclip_resolve(b, rclip_stack, rclip_count, visible);
            float c[4];
            gpu_color_lut(wui_tk_color_to_argb32(op->color0) | 0xFF000000u,
                          u8_to_f32[op->opacity], c);
            wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(clip, canvas_rect);
            wui_tk_rect2i scissor = choose_scissor(b, op->bounds_px, eff_clip, canvas_rect);
            emit_shape(b, scissor, op->bounds_px, c, (float)radius,
                       WUI_TK_GPU_SHAPE_CIRCLE, 0u);
            break;
        }
        case WUI_TK_OP_SHADOW: {
            uint32_t color = wui_tk_color_to_argb32(op->color0);
            int32_t blur = gpu_nonneg_i32(op->stroke_width);
            int32_t r = gpu_nonneg_i32(op->corner_radii[0]);
            if (op_outside_clip(scene, op, clip) || blur <= 0 || !(color >> 24)) {
                break;
            }
            blur = wui_tk_min_i32(blur, WUI_TK_SHADOW_MAX_BLUR);
            int32_t radius = wui_tk_clamp_i32(r, 0, WUI_TK_SHADOW_MAX_RADIUS);
            if (wui_tk_rect2i_is_empty(
                    wui_tk_rect2i_inset(op->bounds_px, wui_tk_shadow_extent(blur)))) {
                break;
            }
            wui_tk_rect2i visible = wui_tk_rect2i_intersect(op->bounds_px, clip);
            if (!wui_tk_rect2i_clip(&visible, canvas_size)) {
                break;
            }
            b->active_rclip = gpu_rclip_resolve(b, rclip_stack, rclip_count, visible);
            float c[4];
            gpu_color_lut(color, 1.0f, c);
            if (!b->cache_shape_masks ||
                !emit_sliced_shape(b, op->bounds_px, visible, canvas_rect, c, radius, blur)) {
                wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(clip, canvas_rect);
                wui_tk_rect2i scissor = choose_scissor(b, op->bounds_px, eff_clip, canvas_rect);
                emit_shape(b, scissor, op->bounds_px, c, (float)radius,
                           WUI_TK_GPU_SHAPE_SHADOW, (uint32_t)blur);
            }
            break;
        }
        case WUI_TK_OP_GRID_SLOT:
#ifdef WUI_TK_ENABLE_CELL_GRID
            if (grid_slots && op->data_offset < grid_slot_count && fonts &&
                !op_outside_clip(scene, op, clip)) {
                wui_tk_rect2i eff_clip = wui_tk_rect2i_intersect(
                    wui_tk_rect2i_intersect(clip, op->bounds_px), canvas_rect);
                if (!wui_tk_rect2i_is_empty(eff_clip)) {
                    bool has_later_slot = false;
                    for (uint32_t j = i + 1u; j < scene->op_count; j++) {
                        if (scene->ops[j].kind == WUI_TK_OP_GRID_SLOT &&
                            scene->ops[j].data_offset < grid_slot_count) {
                            has_later_slot = true;
                            break;
                        }
                    }
                    b->active_rclip = gpu_rclip_resolve(
                        b, rclip_stack, rclip_count, eff_clip);
                    if (ui_rec) {
                        ui_cache_record_slot(
                            ui_rec, b, op->data_offset, eff_clip, b->active_rclip,
                            has_later_slot);
                    }
                    (void)build_grid_slot(
                        b, fonts, &grid_slots[op->data_offset], op->data_offset,
                        eff_clip, has_later_slot, repaint);
                    if (ui_rec && ui_rec->recording) {
                        ui_rec->cmd_cursor = b->n_cmds;
                        b->sealed_cmds = b->n_cmds;
                    }
                    b->active_rclip = -1;
                }
            }
#else
            (void)grid_slots;
            (void)grid_slot_count;
            (void)repaint;
            (void)ui_rec;
#endif
            break;
        case WUI_TK_OP_GRID_TEXT:
            if (!op_outside_clip(scene, op, clip)) {
                if (!ufont_resolved && fonts) {
                    ufont = wui_tk_grid_font_resolve(fonts, ui_font_desc);
                    ufont_resolved = true;
                }
                used_ufont = true;
                b->active_rclip = gpu_rclip_resolve(
                    b, rclip_stack, rclip_count, gpu_op_vis(scene, op, clip, canvas_rect));
                scene_text(b, ufont, scene, op, clip, canvas_rect);
            }
            break;
        case WUI_TK_OP_TEXT_RUN: {
            wui_tk_rect2i vis = tracked
                ? wui_tk_rect2i_intersect(keys[i].ink, canvas_rect)
                : gpu_op_vis(scene, op, clip, canvas_rect);
            if (!wui_tk_rect2i_is_empty(vis)) {
                b->active_rclip = gpu_rclip_resolve(b, rclip_stack, rclip_count, vis);
                wui_tk_rect2i paint = vis;
                if (hit >= 0) {
                    wui_tk_rect2i dirty = region->rects[hit];
                    while ((hit = first_ink_hit(region, vis, hit + 1)) >= 0) {
                        dirty = wui_tk_rect2i_union(dirty, region->rects[hit]);
                    }
                    paint = wui_tk_rect2i_intersect(vis, dirty);
                }
                scene_text_run(b, fonts, scene, op, vis, paint, canvas_rect);
            }
            break;
        }
        case WUI_TK_OP_IMAGE:
            if (!op_outside_clip(scene, op, clip)) {
                b->active_rclip = gpu_rclip_resolve(
                    b, rclip_stack, rclip_count, gpu_op_vis(scene, op, clip, canvas_rect));
                scene_image(b, scene, op, clip, canvas_rect);
            }
            break;
        default:
            break;
        }
    }
    b->active_rclip = -1;
    if (out_used_ufont) {
        *out_used_ufont = used_ufont;
    }
    if (out_ufont) {
        *out_ufont = ufont;
    }
    return !b->failed && !b->atlas.full;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
static bool build_frame(
    struct wui_tk_gpu_build *b, const wui_tk_gpu_grid_frame *frame, wui_tk_vec2i canvas) {
    begin_build(b);
    const wui_tk_rect2i canvas_rect = wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), canvas);

    struct grid_geometry geo;
    if (grid_geometry_of(frame->fonts, frame->grid, canvas, &geo)) {
        if (!build_grid(b, &geo, frame->repaint)) {
            return false;
        }
        if (frame->behind_cells && wui_tk_scene_is_valid(frame->behind_cells)) {
            struct wui_tk_gpu_cmd *base = cmd_open(
                b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_BG, canvas_rect, 0,
                WUI_TK_GPU_BLEND_PREMUL);
            if (!base) {
                return false;
            }
            base->start = 0u;
            base->count = 1u;
            base->mode_mask |= WUI_TK_GPU_CMD_MODE_SOLID;
            if (!build_scene(b, frame->fonts, geo.font, NULL, frame->behind_cells,
                             canvas_rect, geo.rect, false, NULL, 0u, false,
                             NULL, NULL, NULL)) {
                return false;
            }
            if (b->streams[WUI_TK_GPU_ST_BG].n > 1u) {
                struct wui_tk_gpu_cmd *cells = cmd_open(
                    b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_BG, canvas_rect, 0,
                    WUI_TK_GPU_BLEND_PREMUL);
                if (!cells) {
                    return false;
                }
                cells->start = 1u;
                cells->count = b->streams[WUI_TK_GPU_ST_BG].n - 1u;
                cells->mode_mask |= WUI_TK_GPU_CMD_MODE_SOLID;
            }
        } else {
            cmd_whole_stream(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_BG, canvas_rect,
                             WUI_TK_GPU_CMD_MODE_SOLID);
        }
        if (frame->behind_text && wui_tk_scene_is_valid(frame->behind_text) &&
            !build_scene(b, frame->fonts, geo.font, NULL, frame->behind_text,
                         canvas_rect, geo.rect, false, NULL, 0u, false,
                         NULL, NULL, NULL)) {
            return false;
        }
        wui_tk_rect2i cell_scissor = wui_tk_rect2i_make(
            geo.rect.x, geo.rect.y, geo.cols * geo.cw, geo.rows * geo.ch);
        cmd_whole_stream(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_INK, cell_scissor,
                         WUI_TK_GPU_CMD_MODE_ALPHA | WUI_TK_GPU_CMD_MODE_COLOR);
        cmd_whole_stream(b, WUI_TK_GPU_CMD_SUBPX, WUI_TK_GPU_ST_SUBPX, cell_scissor,
                         WUI_TK_GPU_CMD_MODE_SUBPX);
        cmd_whole_stream(b, WUI_TK_GPU_CMD_GLYPH, WUI_TK_GPU_ST_DECO, cell_scissor,
                         WUI_TK_GPU_CMD_MODE_SOLID | WUI_TK_GPU_CMD_MODE_ALPHA);
        if (frame->graphics && wui_tk_scene_is_valid(frame->graphics) &&
            !build_scene(b, frame->fonts, geo.font, NULL, frame->graphics,
                         canvas_rect, geo.rect, false, NULL, 0u, false,
                         NULL, NULL, NULL)) {
            return false;
        }
    }
    const wui_tk_scene *scene = frame->ui;
    if (scene && wui_tk_scene_is_valid(scene)) {
        /* Restrict compiled UI caching to embedded grid-slot frames so single-grid
         * callers and text-run parity fixtures (which redirect baked glyphs in place
         * via shape_epoch without bumping wui_tk_font_get_epoch) are unaffected. */
        bool cacheable = !b->region && frame->grid_slot_count > 0u &&
                         scene->scope_count > 0u &&
                         scene->instance_count == 0u &&
                         b->streams[WUI_TK_GPU_ST_UI].n == 0u &&
                         b->streams[WUI_TK_GPU_ST_SHAPE].n == 0u &&
                         b->n_cmds == 0u &&
                         b->n_rclips == 0 &&
                         b->n_gpu_images == 0;
        if (cacheable) {
            if (!b->ui_cache) {
                b->ui_cache = (struct wui_tk_gpu_ui_cache *)calloc(1u, sizeof(*b->ui_cache));
            }
            struct wui_tk_gpu_ui_cache *c = b->ui_cache;
            if (c) {
                struct gpu_ui_cache_key key = ui_cache_key_of(b, frame, scene, canvas_rect);
                bool hit = c->valid && ui_cache_key_eq(&c->key, &key);
                if (hit && c->used_ufont && frame->fonts) {
                    wui_tk_font_instance *ufont =
                        wui_tk_grid_font_resolve(frame->fonts, &frame->ui_font);
                    hit = ufont && wui_tk_font_instance_cache_key(ufont) == c->ufont_version;
                }
                if (hit) {
                    return ui_cache_replay(b, c, frame);
                }
                c->n_cmds = 0u;
                c->n_segs = 0u;
                c->cmd_cursor = 0u;
                c->seg_cmd_start = 0u;
                c->used_ufont = false;
                c->uncacheable = false;
                c->valid = false;
                c->recording = true;
                bool used_ufont = false;
                wui_tk_font_instance *ufont = NULL;
                bool ok = build_scene(
                    b, frame->fonts, NULL, &frame->ui_font, scene,
                    canvas_rect, canvas_rect, false,
                    frame->grid_slots, frame->grid_slot_count, frame->repaint,
                    c, &used_ufont, &ufont);
                ui_cache_finish_record(c, b, &key, ufont, used_ufont);
                return ok;
            }
        }
        if (!build_scene(b, frame->fonts, NULL, &frame->ui_font, scene,
                         canvas_rect, canvas_rect, false,
                         frame->grid_slots, frame->grid_slot_count, frame->repaint,
                         NULL, NULL, NULL)) {
            return false;
        }
    }
    return !b->failed && !b->atlas.full;
}
#endif

static bool build_scene_only(
    struct wui_tk_gpu_build *b, const wui_tk_scene *scene,
    wui_tk_font_session *fonts, const wui_tk_grid_font *ui_font, wui_tk_vec2i canvas) {
    begin_build(b);
    const wui_tk_rect2i canvas_rect = wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), canvas);
    if (scene && wui_tk_scene_is_valid(scene)) {
        if (!build_scene(b, fonts, NULL, ui_font, scene, canvas_rect, canvas_rect, true,
                         NULL, 0u, false, NULL, NULL, NULL)) {
            return false;
        }
    }
    return !b->failed && !b->atlas.full;
}

bool wui_tk_gpu_build_init(struct wui_tk_gpu_build *b) {
    b->atlas.size = WUI_TK_GPU_ATLAS_START_SIZE;
    b->atlas.gen = 1u;
    b->atlas.map_cap = ATLAS_MAP_INITIAL_CAP;
    b->atlas.map = (struct wui_tk_gpu_atlas_entry *)calloc(
        b->atlas.map_cap, sizeof(*b->atlas.map));
    b->atlas.shelves = (struct wui_tk_gpu_shelf *)calloc(
        WUI_TK_GPU_SHELVES_MAX, sizeof(*b->atlas.shelves));
#ifdef WUI_TK_ENABLE_CELL_GRID
    b->atlas.ascii_l0 = (struct wui_tk_gpu_ascii_l0 *)calloc(1u, sizeof(*b->atlas.ascii_l0));
    b->row_cache = (struct wui_tk_gpu_row_cache *)calloc(1u, sizeof(*b->row_cache));
    b->decor = wui_tk_decor_cache_create();
    return b->atlas.map && b->atlas.shelves && b->atlas.ascii_l0 && b->row_cache && b->decor;
#else
    return b->atlas.map && b->atlas.shelves;
#endif
}

void wui_tk_gpu_build_release(struct wui_tk_gpu_build *b) {
    if (!b) {
        return;
    }
    for (int i = 0; i < WUI_TK_GPU_ST_COUNT; i++) {
        free(b->streams[i].data);
    }
    free(b->cmds);
    free(b->clips);
    free(b->rounded_clips);
    free(b->path_pts);
    free(b->poly_pts);
    free(b->poly_idx);
    free(b->images);
    free(b->gpu_images);
    free(b->rclips);
    free(b->atlas.map);
    free(b->atlas.shelves);
    free(b->atlas.stage);
    free(b->atlas.uploads);
#ifdef WUI_TK_ENABLE_CELL_GRID
    free(b->atlas.ascii_l0);
    row_cache_release(b->row_cache);
    free(b->row_cache);
    for (uint32_t i = 0u; i < b->slot_row_cache_count; i++) {
        row_cache_release(&b->slot_row_caches[i]);
    }
    free(b->slot_row_caches);
    ui_cache_release(b->ui_cache);
    free(b->ui_cache);
    wui_tk_decor_cache_destroy(b->decor);
#endif
    *b = (struct wui_tk_gpu_build){0};
}

#ifdef WUI_TK_ENABLE_CELL_GRID
bool wui_tk_gpu_build_frame(
    struct wui_tk_gpu_build *b, const wui_tk_gpu_grid_frame *frame, wui_tk_vec2i canvas) {
    b->frame++;
    bool built = build_frame(b, frame, canvas);
    if (!built && b->atlas.full) {
        if (b->atlas.size < WUI_TK_GPU_ATLAS_MAX_SIZE) {
            b->atlas.size *= 2;
        }
        atlas_clear(&b->atlas);
        built = build_frame(b, frame, canvas);
    }
    wui_tk_glyph_cache_flush_frame(frame->fonts);
    if (!built) {
        wui_tk_gpu_build_abort(b);
    }
    return built;
}
#endif

bool wui_tk_gpu_build_scene(
    struct wui_tk_gpu_build *b, const wui_tk_scene *scene,
    wui_tk_font_session *fonts, const wui_tk_grid_font *ui_font, wui_tk_vec2i canvas) {
    b->frame++;
    bool built = build_scene_only(b, scene, fonts, ui_font, canvas);
    if (!built && b->atlas.full) {
        if (b->atlas.size < WUI_TK_GPU_ATLAS_MAX_SIZE) {
            b->atlas.size *= 2;
        }
        atlas_clear(&b->atlas);
        built = build_scene_only(b, scene, fonts, ui_font, canvas);
    }
    if (fonts) {
        wui_tk_glyph_cache_flush_frame(fonts);
    }
    if (!built) {
        wui_tk_gpu_build_abort(b);
    }
    return built;
}

void wui_tk_gpu_build_commit(struct wui_tk_gpu_build *b) {
    b->atlas.stage_used = 0u;
    b->atlas.n_uploads = 0u;
    for (int i = 0; i < b->n_images; i++) {
        if (b->images[i].frame == b->frame) {
            b->images[i].dirty = false;
        }
    }
}

void wui_tk_gpu_build_abort(struct wui_tk_gpu_build *b) {
    atlas_clear(&b->atlas);
#ifdef WUI_TK_ENABLE_CELL_GRID
    if (b->row_cache) {
        b->row_cache->valid = false;
    }
    for (uint32_t i = 0u; i < b->slot_row_cache_count; i++) {
        b->slot_row_caches[i].valid = false;
    }
    if (b->ui_cache) {
        b->ui_cache->valid = false;
        b->ui_cache->recording = false;
    }
#endif
}

size_t wui_tk_gpu_build_instance_layout(
    const struct wui_tk_gpu_build *b, size_t offsets[WUI_TK_GPU_ST_COUNT]) {
    size_t total = 0u;
    for (int i = 0; i < WUI_TK_GPU_ST_COUNT; i++) {
        offsets[i] = total;
        size_t bytes = (size_t)b->streams[i].n * wui_tk_gpu_stream_stride((enum wui_tk_gpu_stream_id)i);
        total += (bytes + WUI_TK_GPU_STREAM_ALIGN - 1u) & ~(size_t)(WUI_TK_GPU_STREAM_ALIGN - 1u);
    }
    return total ? total : WUI_TK_GPU_STREAM_ALIGN;
}

void wui_tk_gpu_build_copy_instances(
    const struct wui_tk_gpu_build *b, const size_t offsets[WUI_TK_GPU_ST_COUNT], void *dst) {
    for (int i = 0; i < WUI_TK_GPU_ST_COUNT; i++) {
        if (b->streams[i].n) {
            memcpy((uint8_t *)dst + offsets[i], b->streams[i].data,
                   (size_t)b->streams[i].n * wui_tk_gpu_stream_stride((enum wui_tk_gpu_stream_id)i));
        }
    }
}

uint32_t wui_tk_gpu_stream_blend(
    const struct wui_tk_gpu_build *b, enum wui_tk_gpu_stream_id stream, uint32_t index) {
    const struct wui_tk_gpu_stream *s = &b->streams[stream];
    if (index >= s->n) {
        return WUI_TK_GPU_BLEND_PREMUL;
    }
    const uint8_t *e = s->data + (size_t)index * wui_tk_gpu_stream_stride(stream);
    if (stream == WUI_TK_GPU_ST_SHAPE) {
        return ((const struct wui_tk_gpu_shape_inst *)e)->blend;
    }
    return ((const struct wui_tk_gpu_glyph_inst *)e)->blend;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
int wui_tk_gpu_pixels_rects(
    const wui_tk_framebuffer *fb, const wui_tk_damage *damage, bool whole,
    wui_tk_rect2i *rects, size_t *bytes) {
    int n = 0;
    if (whole || !damage || wui_tk_damage_is_all(damage)) {
        rects[n++] = wui_tk_rect2i_from_pos_size(wui_tk_vec2i_splat(0), fb->size);
    } else {
        for (int32_t i = 0; i < damage->count && i < WUI_TK_DAMAGE_MAX_RECTS; i++) {
            rects[n] = damage->rects[i];
            if (wui_tk_rect2i_clip(&rects[n], fb->size)) {
                n++;
            }
        }
    }
    *bytes = 0u;
    for (int i = 0; i < n; i++) {
        *bytes += (size_t)rects[i].width * (size_t)rects[i].height * 4u;
    }
    return n;
}

void wui_tk_gpu_pixels_pack(
    const wui_tk_framebuffer *fb, const wui_tk_rect2i *rects, int n, void *dst) {
    uint8_t *out = (uint8_t *)dst;
    for (int i = 0; i < n; i++) {
        const wui_tk_rect2i *r = &rects[i];
        size_t row_bytes = (size_t)r->width * 4u;
        const uint32_t *src = fb->pixels + (size_t)r->y * (size_t)fb->size.x + (size_t)r->x;
        if (r->width == fb->size.x) {
            memcpy(out, src, row_bytes * (size_t)r->height);
            out += row_bytes * (size_t)r->height;
            continue;
        }
        for (int y = 0; y < r->height; y++, out += row_bytes, src += fb->size.x) {
            memcpy(out, src, row_bytes);
        }
    }
}

void wui_tk_gpu_pixels_quad(wui_tk_vec2i size, struct wui_tk_gpu_glyph_inst *quad) {
    *quad = (struct wui_tk_gpu_glyph_inst){ .mode = WUI_TK_GPU_MODE_IMAGE };
    rect_to_vec4(0.0f, 0.0f, (float)size.x, (float)size.y, quad->rect);
    rect_to_vec4(0.0f, 0.0f, (float)size.x, (float)size.y, quad->uv);
    white_of(1.0f, quad->color);
}
#endif /* WUI_TK_ENABLE_CELL_GRID */
