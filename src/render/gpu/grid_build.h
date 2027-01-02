/* Internal CPU-side frame builder for GPU cell-grid and pixel-space UI rendering. */

#ifndef WUI_TK_RENDER_GPU_GRID_BUILD_H
#define WUI_TK_RENDER_GPU_GRID_BUILD_H

#include "wui_tk/cell_font.h"
#include "wui_tk/damage.h"
#include "wui_tk/geom.h"
#include "wui_tk/gpu.h"
#include "wui_tk/grid.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef WUI_TK_ENABLE_CELL_GRID
struct wui_tk_decor_cache;
#endif

#define WUI_TK_GPU_ATLAS_START_SIZE 512
#define WUI_TK_GPU_ATLAS_MAX_SIZE 4096
#define WUI_TK_GPU_SHELVES_MAX 1024
#define WUI_TK_GPU_STREAM_ALIGN 256

enum wui_tk_gpu_blend {
    WUI_TK_GPU_BLEND_PREMUL = 0,
    WUI_TK_GPU_BLEND_ALPHA = 1,
    WUI_TK_GPU_BLEND_ADDITIVE = 2,
    WUI_TK_GPU_BLEND_MULTIPLY = 3,
    WUI_TK_GPU_BLEND_NONE = 4,
    WUI_TK_GPU_BLEND_COUNT = 5
};

enum wui_tk_gpu_glyph_mode {
    WUI_TK_GPU_MODE_SOLID = 0,
    WUI_TK_GPU_MODE_ALPHA = 1,
    WUI_TK_GPU_MODE_COLOR = 2,
    WUI_TK_GPU_MODE_IMAGE = 3,
    WUI_TK_GPU_MODE_SUBPX = 4,
    WUI_TK_GPU_MODE_IMAGE_LINEAR = 5,
    /* Modes 6..9 are reserved in the Vulkan ubershader for analytic shapes and copy. */
    WUI_TK_GPU_MODE_GPU_IMAGE = 10,
    WUI_TK_GPU_MODE_GPU_IMAGE_LINEAR = 11,
    WUI_TK_GPU_MODE_LINE = 12,
    WUI_TK_GPU_MODE_TRIANGLE = 13,
    WUI_TK_GPU_MODE_LINEAR_GRAD = 14,
    WUI_TK_GPU_MODE_RADIAL_GRAD = 15
};

enum wui_tk_gpu_shape_mode {
    WUI_TK_GPU_SHAPE_ROUNDED = 1,
    WUI_TK_GPU_SHAPE_CIRCLE = 2,
    WUI_TK_GPU_SHAPE_SHADOW = 3
};

struct wui_tk_gpu_glyph_inst {
    float rect[4];
    float uv[4];
    float color[4];
    uint32_t mode;
    uint32_t blend;
    uint32_t pad[2];
};

struct wui_tk_gpu_shape_inst {
    float rect[4];
    float color[4];
    float radius;
    uint32_t mode;
    uint32_t blur;
    uint32_t blend;
};

WUI_TK_STATIC_ASSERT(sizeof(struct wui_tk_gpu_glyph_inst) == 64,
                     "the shaders read 64 byte glyph instances");
WUI_TK_STATIC_ASSERT(sizeof(struct wui_tk_gpu_shape_inst) == 48,
                     "the shaders read 48 byte shape instances");

enum wui_tk_gpu_stream_id {
    WUI_TK_GPU_ST_BG = 0,
    WUI_TK_GPU_ST_INK = 1,
    WUI_TK_GPU_ST_SUBPX = 2,
    WUI_TK_GPU_ST_DECO = 3,
    WUI_TK_GPU_ST_UI = 4,
    WUI_TK_GPU_ST_SHAPE = 5,
    WUI_TK_GPU_ST_COUNT = 6
};

struct wui_tk_gpu_stream {
    uint8_t *data;
    uint32_t n;
    uint32_t cap;
};

static inline size_t wui_tk_gpu_stream_stride(enum wui_tk_gpu_stream_id id) {
    return id == WUI_TK_GPU_ST_SHAPE
        ? sizeof(struct wui_tk_gpu_shape_inst)
        : sizeof(struct wui_tk_gpu_glyph_inst);
}

enum wui_tk_gpu_cmd_kind {
    WUI_TK_GPU_CMD_GLYPH = 0,
    WUI_TK_GPU_CMD_SUBPX = 1,
    WUI_TK_GPU_CMD_SHAPE = 2
};

enum wui_tk_gpu_cmd_mode_bits {
    WUI_TK_GPU_CMD_MODE_SOLID     = 1u << 0,
    WUI_TK_GPU_CMD_MODE_ALPHA     = 1u << 1,
    WUI_TK_GPU_CMD_MODE_COLOR     = 1u << 2,
    WUI_TK_GPU_CMD_MODE_SUBPX     = 1u << 3,
    WUI_TK_GPU_CMD_MODE_COMPLEX   = 1u << 4,
    WUI_TK_GPU_CMD_MODE_ALPHA_LT1 = 1u << 5
};

struct wui_tk_gpu_rclip {
    uint32_t count;
    float rect[2][4];
    float radii[2][4];
};

struct wui_tk_gpu_cmd {
    wui_tk_rect2i scissor;
    uint32_t start;
    uint32_t count;
    uint8_t kind;
    uint8_t stream;
    int16_t image;
    int16_t rclip;
    uint16_t mode_mask;
};

WUI_TK_STATIC_ASSERT(sizeof(struct wui_tk_gpu_cmd) == 32,
                     "wui_tk_gpu_cmd packs to 32 bytes");

struct wui_tk_gpu_upload {
    uint16_t x;
    uint16_t y;
    uint16_t w;
    uint16_t h;
    size_t offset;
};

struct wui_tk_gpu_atlas_entry;
struct wui_tk_gpu_shelf;
#ifdef WUI_TK_ENABLE_CELL_GRID
struct wui_tk_gpu_ascii_l0;
struct wui_tk_gpu_row_cache;
struct wui_tk_gpu_ui_cache;
#endif

struct wui_tk_gpu_atlas {
    uint8_t *stage;
    size_t stage_used;
    size_t stage_cap;
    struct wui_tk_gpu_upload *uploads;
    uint32_t n_uploads;
    uint32_t cap_uploads;
    struct wui_tk_gpu_atlas_entry *map;
    struct wui_tk_gpu_shelf *shelves;
#ifdef WUI_TK_ENABLE_CELL_GRID
    struct wui_tk_gpu_ascii_l0 *ascii_l0;
#endif
    uint64_t gen;
    uint32_t map_cap;
    uint32_t count;
    int n_shelves;
    int next_y;
    int size;
    uint32_t shape_texels;
    bool full;
};

struct wui_tk_gpu_image_slot {
    const uint32_t *pixels;
    uint64_t gen;
    wui_tk_vec2i size;
    uint64_t used;
    uint64_t frame;
    bool dirty;
};

struct wui_tk_gpu_build {
    struct wui_tk_gpu_stream streams[WUI_TK_GPU_ST_COUNT];
    struct wui_tk_gpu_cmd *cmds;
    uint32_t n_cmds;
    uint32_t cap_cmds;
    /* Commands below this index take no more instances, because the UI cache holds a copy. */
    uint32_t sealed_cmds;
    struct wui_tk_gpu_atlas atlas;
    struct wui_tk_gpu_image_slot *images;
    int n_images;
    int cap_images;
    wui_tk_image_handle *gpu_images;
    int n_gpu_images;
    int cap_gpu_images;
    struct wui_tk_gpu_rclip *rclips;
    int n_rclips;
    int cap_rclips;
    int16_t active_rclip;
    uint64_t frame;

#ifdef WUI_TK_ENABLE_CELL_GRID
    struct wui_tk_decor_cache *decor;
    struct wui_tk_gpu_row_cache *row_cache;
    struct wui_tk_gpu_row_cache *slot_row_caches;
    uint64_t last_grid_frame;
    uint32_t slot_row_cache_count;
    struct wui_tk_gpu_ui_cache *ui_cache;
#endif
    wui_tk_rect2i *clips;
    struct gpu_rclip_stack_entry *rounded_clips;
    wui_tk_vec2f *path_pts;
    wui_tk_vec2f *poly_pts;
    int *poly_idx;
    /* When not NULL, a scene build skips the ops that draw nothing inside these rectangles. The
     * caller supplies nonempty rectangles clipped to the canvas for one build and
     * then restricts drawing to the same rectangles. */
    const wui_tk_damage *region;
    uint64_t image_clock;
    int cap_clips;
    int cap_rounded_clips;
    int cap_path_pts;
    int cap_poly_pts;
    int cap_poly_idx;
    bool cache_shape_masks;
    bool failed;
};

#ifdef WUI_TK_ENABLE_CELL_GRID
/* Per-surface grid rows from the preceding frame, including a dropped frame. */
struct wui_tk_gpu_slot_history {
    struct wui_tk_gpu_slot_rows *slots;
    uint32_t count;
};

/* Adds mutable GPU images and changed grid rows to damage. Records the current
 * slot state or forces a full redraw if the history cannot track the slots. */
void wui_tk_gpu_external_damage(
    struct wui_tk_gpu_slot_history *history, const wui_tk_gpu_grid_frame *frame,
    wui_tk_vec2i canvas, wui_tk_damage *damage);

/* Releases all saved row keys and resets history to an empty state. */
void wui_tk_gpu_slot_history_release(struct wui_tk_gpu_slot_history *history);

/* Builds frame for a canvas of size, draws it into an offscreen B8G8R8A8_UNORM image with the
 * pipelines that present grid frames, waits for the GPU, and copies the pixels to out_argb as
 * 0xAARRGGBB words, rows packed without padding. Tests compare GPU and CPU grid frames with it;
 * only the Vulkan backend implements it.
 * Errors: WUI_TK_ERR_INVALID_ARG when an argument is NULL, size is not positive, or out_bytes
 * is too small; WUI_TK_ERR_UNSUPPORTED when ctx has no grid pipeline state;
 * WUI_TK_ERR_VALIDATION when the frame cannot be built for the GPU; WUI_TK_ERR_OUT_OF_MEMORY
 * or WUI_TK_ERR_IO when a resource or a submission fails. */
wui_tk_status wui_tk_gpu_grid_render_offscreen(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_grid_frame *frame, wui_tk_vec2i size,
    uint32_t *out_argb, size_t out_bytes);

/* Like wui_tk_gpu_grid_render_offscreen(), but argb holds the previous frame on entry and only
 * the rectangles of region are redrawn, as in a swapchain image that kept its pixels. region is
 * not NULL and lies inside size. frame can include grid slots in the UI scene. */
wui_tk_status wui_tk_gpu_grid_redraw_offscreen(
    wui_tk_gpu_context *ctx, const wui_tk_gpu_grid_frame *frame, const wui_tk_damage *region,
    wui_tk_vec2i size, uint32_t *argb, size_t bytes);
#endif

bool wui_tk_gpu_build_init(struct wui_tk_gpu_build *b);
void wui_tk_gpu_build_release(struct wui_tk_gpu_build *b);

#ifdef WUI_TK_ENABLE_CELL_GRID
bool wui_tk_gpu_build_frame(
    struct wui_tk_gpu_build *b, const wui_tk_gpu_grid_frame *frame, wui_tk_vec2i canvas);
#endif

bool wui_tk_gpu_build_scene(
    struct wui_tk_gpu_build *b, const wui_tk_scene *scene,
    wui_tk_font_session *fonts, const wui_tk_grid_font *ui_font, wui_tk_vec2i canvas);

void wui_tk_gpu_build_commit(struct wui_tk_gpu_build *b);
void wui_tk_gpu_build_abort(struct wui_tk_gpu_build *b);

static inline bool wui_tk_gpu_image_needs_upload(
    const struct wui_tk_gpu_build *b, int index) {
    return b->images[index].frame == b->frame && b->images[index].dirty;
}

size_t wui_tk_gpu_build_instance_layout(
    const struct wui_tk_gpu_build *b, size_t offsets[WUI_TK_GPU_ST_COUNT]);
void wui_tk_gpu_build_copy_instances(
    const struct wui_tk_gpu_build *b, const size_t offsets[WUI_TK_GPU_ST_COUNT], void *dst);

uint32_t wui_tk_gpu_stream_blend(
    const struct wui_tk_gpu_build *b, enum wui_tk_gpu_stream_id stream, uint32_t index);

static inline void wui_tk_gpu_color(uint32_t argb, float opacity, float out[4]) {
    out[0] = ((argb >> 16) & 0xFFu) / 255.0f;
    out[1] = ((argb >> 8) & 0xFFu) / 255.0f;
    out[2] = (argb & 0xFFu) / 255.0f;
    out[3] = ((argb >> 24) & 0xFFu) / 255.0f * opacity;
}

static inline bool wui_tk_scene_has_pixel_ops(const wui_tk_scene *scene) {
    if (!scene || scene->op_count == 0u) {
        return false;
    }
    if ((scene->scene_flags & WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS) != 0u) {
        return true;
    }
    if ((scene->scene_flags & WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN) != 0u) {
        return false;
    }
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        if ((scene->ops[i].flags & WUI_TK_OP_FLAG_PIXEL_COORDS) != 0u) {
            return true;
        }
    }
    return false;
}

#ifdef WUI_TK_ENABLE_CELL_GRID
int wui_tk_gpu_pixels_rects(
    const wui_tk_framebuffer *fb, const wui_tk_damage *damage, bool whole,
    wui_tk_rect2i *rects, size_t *bytes);
void wui_tk_gpu_pixels_pack(
    const wui_tk_framebuffer *fb, const wui_tk_rect2i *rects, int n, void *dst);
void wui_tk_gpu_pixels_quad(wui_tk_vec2i size, struct wui_tk_gpu_glyph_inst *quad);
#endif

#endif /* WUI_TK_RENDER_GPU_GRID_BUILD_H */
