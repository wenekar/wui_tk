/* Unified zero-initialized scene, retained panel slice, and GPU/CPU primitive types. */

#ifndef WUI_TK_SCENE_H
#define WUI_TK_SCENE_H

#include "wui_tk/anim.h"
#include "wui_tk/color.h"
#include "wui_tk/damage.h"
#include "wui_tk/geom.h"
#include "wui_tk/handle.h"
#include "wui_tk/str.h"
#include "wui_tk/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Reserved texture binding slots matching GPU scene fragment descriptors. */
#define WUI_TK_TEX_SLOT_GLYPH_ATLAS 0u
#define WUI_TK_TEX_SLOT_FIRST_DYNAMIC 1u
#define WUI_TK_TEX_SLOT_COUNT 32u

/* Maximum per-frame transform and clip slots addressable by 8-bit GPU instance indices. */
#define WUI_TK_MAX_TRANSFORMS 256u
#define WUI_TK_MAX_CLIP_RECTS 256u

/* Bit in wui_tk_scene.scene_flags and wui_tk_slice.scene_flags indicating that
 * textured_instance_count accurately counts every WUI_TK_PRIM_TEXTURED and
 * WUI_TK_PRIM_TEXTURED_NEAREST instance. */
#define WUI_TK_SCENE_FLAG_TEX_COUNT_VALID 1u

/* Bit in wui_tk_scene.scene_flags indicating that scene->ops contains at least one
 * pixel-space operation (WUI_TK_OP_FLAG_PIXEL_COORDS). */
#define WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS 2u

/* Bit in wui_tk_scene.scene_flags indicating that WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS
 * accurately reflects whether scene->ops contains any pixel-space operation. */
#define WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN 4u

/* Set when no image op in the scene or slice references a mutable GPU image.
 * When clear, inspect the ops to determine whether any reference a GPU image. */
#define WUI_TK_SCENE_FLAG_NO_GPU_IMAGES 8u

/* Analytic or sampled GPU primitive kind packed into wui_tk_instance.kind_and_corners. */
typedef enum wui_tk_primitive_kind {
    WUI_TK_PRIM_SOLID_RECT = 0,
    WUI_TK_PRIM_TEXTURED = 1,
    WUI_TK_PRIM_GLYPH = 2,
    WUI_TK_PRIM_SHADOW = 3,
    WUI_TK_PRIM_CHEVRON = 4,
    WUI_TK_PRIM_SPINNER = 5,
    /* WUI_TK_PRIM_TEXTURED sampled with nearest-neighbor instead of bilinear filtering. */
    WUI_TK_PRIM_TEXTURED_NEAREST = 6
} wui_tk_primitive_kind;

/* Corner bitmask packed into the high 4 bits of wui_tk_instance.kind_and_corners. */
typedef enum wui_tk_corner_mask {
    WUI_TK_CORNER_NONE = 0,
    WUI_TK_CORNER_TOP_LEFT = 1 << 0,
    WUI_TK_CORNER_TOP_RIGHT = 1 << 1,
    WUI_TK_CORNER_BOTTOM_RIGHT = 1 << 2,
    WUI_TK_CORNER_BOTTOM_LEFT = 1 << 3,
    WUI_TK_CORNER_ALL = 0x0F
} wui_tk_corner_mask;

/* Logical scene command discriminant for CPU/damage and GPU scene consumers. */
typedef enum wui_tk_scene_op_kind {
    WUI_TK_OP_NONE = 0,
    WUI_TK_OP_PUSH_CLIP = 1,
    WUI_TK_OP_POP_CLIP = 2,
    WUI_TK_OP_PUSH_XFORM = 3,
    WUI_TK_OP_POP_XFORM = 4,
    WUI_TK_OP_RECT = 5,
    WUI_TK_OP_CIRCLE = 6,
    WUI_TK_OP_SHADOW = 7,
    WUI_TK_OP_CHEVRON = 8,
    WUI_TK_OP_SPINNER = 9,
    WUI_TK_OP_LINEAR_GRADIENT = 11,
    WUI_TK_OP_RADIAL_GRADIENT = 12,
    WUI_TK_OP_PATH = 13,
    WUI_TK_OP_TEXT_RUN = 15,
    WUI_TK_OP_IMAGE = 16,
    WUI_TK_OP_BLEND_RECT = 17,
    WUI_TK_OP_GRID_TEXT = 18,
    WUI_TK_OP_GRID_SLOT = 19,
    WUI_TK_OP_WAVY_UNDERLINE = 20
} wui_tk_scene_op_kind;

/* Option flags stored in wui_tk_scene_op.flags. */
typedef enum wui_tk_op_flag {
    WUI_TK_OP_FLAG_NONE = 0,
    WUI_TK_OP_FLAG_PATH_CLOSED = 1 << 0,
    WUI_TK_OP_FLAG_PATH_FILLED = 1 << 1,
    WUI_TK_OP_FLAG_IMAGE_LINEAR = 1 << 2,
    WUI_TK_OP_FLAG_TEXT_WRAP = 1 << 4,
    WUI_TK_OP_FLAG_PIXEL_COORDS = 1 << 5,
    WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS = 1 << 6,
    WUI_TK_OP_FLAG_RECT_F = 1 << 7
} wui_tk_op_flag;

/* 2D affine transform plus fade attenuation.
 * Zero-initialized {0} is the identity transform with 1.0 opacity:
 *   x' = x + xx * x + xy * y + dx
 *   y' = y + yx * x + yy * y + dy
 *   opacity = clamp(1.0 - fade, 0.0, 1.0) */
typedef struct wui_tk_xform {
    float xx;
    float xy;
    float yx;
    float yy;
    float dx;
    float dy;
    float fade;
} wui_tk_xform;

/* 16-byte scissor rectangle in logical window coordinates. */
typedef struct wui_tk_clip_rect {
    float min_x;
    float min_y;
    float max_x;
    float max_y;
} wui_tk_clip_rect;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_clip_rect) == 16, "wui_tk_clip_rect must be 16 bytes");

/* 16-byte push constants uploaded per frame without rebuilding instance buffers. */
typedef struct wui_tk_push_constants {
    float inv_viewport_width;
    float inv_viewport_height;
    float device_pixel_ratio;
    uint32_t frame_time_ms;
} wui_tk_push_constants;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_push_constants) == 16, "wui_tk_push_constants must be 16 bytes");

/* 64-byte cache-line GPU primitive instance matching UiInstance layout.
 * Zero-initialized {0} represents an empty SolidRect primitive.
 * A WUI_TK_PRIM_TEXTURED or WUI_TK_PRIM_TEXTURED_NEAREST instance without animation references its
 * image by handle: anim_start_ms contains the handle index, and border_to contains the handle
 * generation packed with wui_tk_color_from_rgba32_le(). Renderers sample a 1x1 white texture for a
 * handle that is stale or unknown to them, so the instance draws its tint. */
typedef struct wui_tk_instance {
    float x;
    float y;
    float width;
    float height;

    float delta_x;
    float delta_y;
    uint16_t uv_min_x;
    uint16_t uv_min_y;
    uint16_t uv_max_x;
    uint16_t uv_max_y;

    wui_tk_color fill_from;
    wui_tk_color fill_to;
    wui_tk_color border_from;
    wui_tk_color border_to;

    uint32_t anim_start_ms;
    uint16_t anim_duration_ms;
    uint16_t radius_q4;
    uint16_t border_width_q4;
    int8_t angle_from_deg2;
    int8_t angle_to_deg2;
    uint8_t transform_slot;
    uint8_t clip_slot;
    uint8_t kind_and_corners;
    uint8_t easing_and_texture;
} wui_tk_instance;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_instance) == 64, "wui_tk_instance must be exactly 64 bytes");

/* Non-owning CPU pixel image reference (premultiplied 0xAARRGGBB words).
 * Zero-initialized {0} represents an empty image reference. */
typedef struct wui_tk_image_ref {
    const uint32_t *pixels;
    wui_tk_vec2i size;
    uint64_t gen;
} wui_tk_image_ref;

/* Options for pixel-space CPU image draws.
 * Zero-initialized {0} samples the whole image with nearest filter, full opacity, sharp
 * corners, and no tint. */
typedef struct wui_tk_cpu_image_options {
    wui_tk_rect2i uv;
    wui_tk_color tint;
    uint8_t opacity;
    uint16_t flags;
    int32_t corner_radius_px;
} wui_tk_cpu_image_options;

/* Style for floating-point pixel-space scene operations.
 * Zero-initialized {0} uses transparent color, WUI_TK_BLEND_PREMUL, and identity xform. */
typedef struct wui_tk_scene_style {
    wui_tk_color color;
    wui_tk_blend blend;
    wui_tk_xform xform;
} wui_tk_scene_style;

/* Largest font size in physical pixels that wui_tk_scene_add_text_run_px() accepts. */
#define WUI_TK_SCENE_TEXT_MAX_SIZE_PX 2048.0f

/* Style of a proportional text run in pixel space (wui_tk_scene_add_text_run_px()). Every
 * length is in physical pixels. A zero field selects its default: the faces of
 * WUI_TK_FONT_REGULAR, weight 400, upright, the font size as line height, no wrapping, and
 * transparent color. size_px has no default, and wui_tk_scene_add_text_run_px() rejects 0: a
 * zero size of wui_tk_font_text_style selects 13 logical pixels, which a physical size can
 * match only at one device pixel ratio, so a caller sets the same physical size for measuring
 * and drawing. */
typedef struct wui_tk_scene_text_style {
    /* Comma-separated CSS font-family list, resolved like the family of the font text style
     * that the session text helpers measure with (wui_tk/font.h). NULL or an empty string
     * selects the faces of role. The scene copies the string. */
    const char *family;
    /* Role whose faces serve the code points that no listed family covers. */
    wui_tk_font_role role;
    /* CSS font weight in [0, 1000]; 0 selects 400. */
    uint32_t weight;
    /* Selects italic faces of the listed families. */
    bool italic;
    /* Font size (em height) in (0, WUI_TK_SCENE_TEXT_MAX_SIZE_PX]. */
    float size_px;
    /* Distance between the tops of consecutive lines; 0 selects the font size. A line height
     * larger than the font size adds half of the difference above each line (CSS half-leading). */
    float line_height_px;
    /* Width at which lines wrap at spaces, or inside a word wider than the width; 0 disables
     * wrapping. */
    float wrap_width_px;
    /* Text color; a zero alpha records nothing. */
    wui_tk_color color;
} wui_tk_scene_text_style;

/* One unwrapped run in a batch. The byte range addresses the batch's UTF-8
 * string. The font role, weight, italic flag, and color follow the rules of
 * wui_tk_scene_text_style. */
typedef struct wui_tk_scene_text_span {
    int32_t x, y, width;
    uint32_t text_offset, text_len;
    wui_tk_color color;
    uint16_t weight;
    uint8_t role;
    bool italic;
} wui_tk_scene_text_span;

/* Positioned text spans with a common family and metrics in physical pixels.
 * Each span starts at offset + (x, y) in the current node. The line height
 * also sets the height of every span's layout box. */
typedef struct wui_tk_scene_text_batch {
    const wui_tk_scene_text_span *spans;
    size_t count;
    wui_tk_str text;
    const char *family;
    wui_tk_vec2i offset;
    float size_px;
    int32_t line_height_px;
} wui_tk_scene_text_batch;

/* Monospace cell-grid text run flags for WUI_TK_OP_GRID_TEXT. */
typedef enum wui_tk_grid_text_flag {
    WUI_TK_GRID_TEXT_PLAIN = 0,
    WUI_TK_GRID_TEXT_BOLD = 1 << 0,
    WUI_TK_GRID_TEXT_ITALIC = 1 << 1
} wui_tk_grid_text_flag;

/* Monospace cell-grid text metrics and style for WUI_TK_OP_GRID_TEXT.
 * Zero-initialized {0} represents empty metrics. */
typedef struct wui_tk_grid_text_style {
    int32_t advance;
    int32_t cell_h;
    uint16_t flags;
    uint16_t reserved;
} wui_tk_grid_text_style;

/* Tracked UI node or part scope for incremental scene damage diffing.
 * Zero-initialized {0} represents an empty scope. */
typedef struct wui_tk_scene_scope {
    uint64_t key;
    uint64_t hash; /* Covers the scope's own ops and the position of its child scopes among them. */
    const void *owner;
    wui_tk_rect2i ink;
    int32_t depth;
    int32_t first_op;
    int32_t end_op;
    int32_t children;
    /* First entry of the scope's own operations in op_keys when key_count > 0. */
    int32_t first_key;
    int32_t key_count;
} wui_tk_scene_scope;

/* Damage key of a pixel-space op. The hash covers the content of the op, its clip, and its
 * position among the child scopes; ink is the clipped surface area that it can paint. */
typedef struct wui_tk_scene_op_key {
    uint64_t hash;
    wui_tk_rect2i ink;
    int32_t next; /* Next key of the same scope; valid except in the last key. */
} wui_tk_scene_op_key;

/* Scope stack frame entry saved across nested begin_node / begin_part / end_scope calls. */
typedef struct wui_tk_scene_frame {
    int32_t scope;
    uint32_t clip_base;
    wui_tk_vec2i origin;
    int32_t last_key; /* Tail of the open scope's list of operations. */
} wui_tk_scene_frame;

/* A staircase underline repeats two half periods. Each half divides its
 * width in pixels into steps that rise or fall by one pixel each. */
typedef struct wui_tk_scene_wave {
    int32_t half_period;
    int32_t steps;
} wui_tk_scene_wave;

/* Unified logical scene command for CPU/damage painters and GPU scene builders.
 * Zero-initialized {0} represents WUI_TK_OP_NONE. */
typedef struct wui_tk_scene_op {
    uint8_t kind;
    uint8_t blend;
    uint8_t corner_mask;
    uint8_t opacity;
    uint16_t flags;
    uint16_t xform_slot;
    uint16_t clip_slot;
    uint8_t font_role;

    /* The first 64 bytes suffice to cull pixel operations and locate text runs. */
    wui_tk_rect2i bounds_px;
    wui_tk_color color0;
    wui_tk_color color1;
    uint32_t data_offset;
    uint32_t data_count;
    float stroke_width;
    float param0;
    float param1;
    float param2;
    float param3;

    wui_tk_rect2f bounds;
    wui_tk_color border_color0;
    wui_tk_color border_color1;
    float corner_radii[4];
    /* IMAGE selects image and either normalized uv or uv_px for CPU pixels.
     * GRID_TEXT selects grid_text. WAVY_UNDERLINE selects wave. Its stroke
     * thickness is bounds_px.height - wave.steps + 1. For a pixel TEXT_RUN,
     * text_change applies only to the nonzero previous operation hash
     * text_change_from. Other frames use the full ink bounds. */
    union {
        wui_tk_image_handle image;
        uint64_t text_change_from;
    };
    union {
        wui_tk_rect2f uv;
        wui_tk_rect2i uv_px;
        wui_tk_grid_text_style grid_text;
        wui_tk_rect2i text_change;
        wui_tk_scene_wave wave;
    };
} wui_tk_scene_op;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_scene_op) <= 128, "Scene operations must fit in 128 bytes");

/* Per-glyph visual/ink box recorded onto a slice for sub-pixel centering audits. */
typedef struct wui_tk_slice_glyph_audit {
    uint32_t instance_index;
    uint32_t codepoint;
    uint32_t font_role;
    float font_size;
    wui_tk_rect2f ink_rect;
    wui_tk_rect2f visual_rect;
    uint8_t is_icon;
    uint8_t reserved[3];
} wui_tk_slice_glyph_audit;

/* Retained command and GPU instance slice for a panel, toolbar, or overlay.
 * Zero-initialized {0} is a valid empty slice. */
typedef struct wui_tk_slice {
    wui_tk_rect2f bounds;
    wui_tk_id id;
    uint64_t theme_epoch;
    uint64_t font_epoch;
    float scale;
    uint32_t flags;

    wui_tk_scene_op *ops;
    uint32_t op_count;
    uint32_t op_cap;

    wui_tk_instance *instances;
    uint32_t instance_count;
    uint32_t instance_cap;

    wui_tk_slice_glyph_audit *glyph_audits;
    uint32_t glyph_audit_count;
    uint32_t glyph_audit_cap;

    wui_tk_clip_rect *clips;
    uint32_t clip_count;
    uint32_t clip_cap;

    wui_tk_xform *xforms;
    uint32_t xform_count;
    uint32_t xform_cap;

    wui_tk_vec2f *points;
    uint32_t point_count;
    uint32_t point_cap;

    char *text_buf;
    uint32_t text_len;
    uint32_t text_cap;

    uint32_t *clip_stack;
    uint32_t clip_depth;
    uint32_t clip_stack_cap;

    uint32_t *xform_stack;
    uint32_t xform_depth;
    uint32_t xform_stack_cap;

    uint32_t current_clip_slot;
    uint32_t current_xform_slot;

    wui_tk_damage damage;
    uint32_t textured_instance_count;
    uint32_t scene_flags;
    uint8_t dirty;
    uint8_t overflow;
    uint8_t reserved[2];
} wui_tk_slice;

/* Complete frame scene containing flattened operations, GPU instances, clips, and xforms.
 * Zero-initialized {0} is a valid empty scene. */
typedef struct wui_tk_scene {
    wui_tk_rect2f viewport;

    wui_tk_scene_op *ops;
    uint32_t op_count;
    uint32_t op_cap;

    wui_tk_instance *instances;
    uint32_t instance_count;
    uint32_t instance_cap;

    wui_tk_slice_glyph_audit *glyph_audits;
    uint32_t glyph_audit_count;
    uint32_t glyph_audit_cap;

    wui_tk_clip_rect *clips;
    uint32_t clip_count;
    uint32_t clip_cap;

    wui_tk_xform *xforms;
    uint32_t xform_count;
    uint32_t xform_cap;

    wui_tk_vec2f *points;
    uint32_t point_count;
    uint32_t point_cap;

    char *text_buf;
    uint32_t text_len;
    uint32_t text_cap;

    uint32_t *clip_stack;
    uint32_t clip_depth;
    uint32_t clip_stack_cap;

    uint32_t *xform_stack;
    uint32_t xform_depth;
    uint32_t xform_stack_cap;

    uint32_t current_clip_slot;
    uint32_t current_xform_slot;

    wui_tk_damage damage;
    uint32_t textured_instance_count;
    uint32_t scene_flags;
    uint8_t overflow;
    uint8_t reserved[3];

    wui_tk_scene_scope *scopes;
    uint32_t scope_count;
    uint32_t scope_cap;

    wui_tk_scene_frame *scope_stack;
    uint32_t scope_depth;
    uint32_t scope_stack_cap;

    wui_tk_vec2i scope_origin;

    wui_tk_image_ref *cpu_images;
    uint32_t cpu_image_count;
    uint32_t cpu_image_cap;

    /* Internal stack of pixel clip bounds and damage hashes. */
    struct wui_tk_scene_pixel_clip *pixel_clips;
    uint32_t pixel_clip_depth;
    uint32_t pixel_clip_cap;

    /* Style records of pixel-space WUI_TK_OP_TEXT_RUN ops, indexed by the data_offset of
     * each op; the record type is internal to wui_tk. */
    struct wui_tk_scene_text_run *text_runs;
    uint32_t text_run_count;
    uint32_t text_run_cap;

    /* Damage keys of the pixel-space ops in paint order. */
    wui_tk_scene_op_key *op_keys;
    uint32_t op_key_count;
    uint32_t op_key_cap;
} wui_tk_scene;

/* Packs primitive kind (low 4 bits) and corner mask (high 4 bits) into one byte. */
static inline uint8_t wui_tk_pack_kind_and_corners(wui_tk_primitive_kind kind, uint8_t corners) {
    return (uint8_t)(((uint32_t)kind & 0x0Fu) | (((uint32_t)corners & 0x0Fu) << 4));
}

/* Unpacks the primitive kind from wui_tk_instance.kind_and_corners. */
static inline wui_tk_primitive_kind wui_tk_unpack_primitive_kind(uint8_t packed) {
    return (wui_tk_primitive_kind)(packed & 0x0Fu);
}

/* Unpacks the corner mask from wui_tk_instance.kind_and_corners. */
static inline uint8_t wui_tk_unpack_corner_mask(uint8_t packed) {
    return (uint8_t)((packed >> 4) & 0x0Fu);
}

/* Packs easing (low 3 bits) and texture slot (high 5 bits) into one byte. */
static inline uint8_t wui_tk_pack_easing_and_texture(wui_tk_easing easing, uint8_t texture_slot) {
    return (uint8_t)(((uint32_t)easing & 0x07u) | (((uint32_t)texture_slot & 0x1Fu) << 3));
}

/* Unpacks the easing curve from wui_tk_instance.easing_and_texture. */
static inline wui_tk_easing wui_tk_unpack_easing(uint8_t packed) {
    return (wui_tk_easing)(packed & 0x07u);
}

/* Unpacks the texture binding slot from wui_tk_instance.easing_and_texture. */
static inline uint8_t wui_tk_unpack_texture_slot(uint8_t packed) {
    return (uint8_t)((packed >> 3) & 0x1Fu);
}

/* Converts logical pixels to Q12.4 fixed point clamped to [0, 65535]. */
static inline uint16_t wui_tk_to_fixed_q4(float pixels) {
    float scaled = pixels * 16.0f;
    if (!(scaled > 0.0f)) {
        return 0u;
    }
    if (scaled >= 65535.0f) {
        return 65535u;
    }
    return (uint16_t)(scaled + 0.5f);
}

/* Converts Q12.4 fixed point back to logical pixels. */
static inline float wui_tk_from_fixed_q4(uint16_t q4) {
    return (float)q4 / 16.0f;
}

/* Converts normalized UV coordinate in [0, 1] to UNORM16. */
static inline uint16_t wui_tk_to_unorm16(float uv) {
    if (!(uv > 0.0f)) {
        return 0u;
    }
    if (uv >= 1.0f) {
        return 65535u;
    }
    return (uint16_t)(uv * 65535.0f + 0.5f);
}

/* Converts UNORM16 back to normalized UV in [0, 1]. */
static inline float wui_tk_from_unorm16(uint16_t value) {
    return (float)value / 65535.0f;
}

/* Returns the identity transform {0} with 1.0 opacity. */
WUI_TK_EXPORT wui_tk_xform wui_tk_xform_identity(void);

/* Returns a pure translation transform by (dx, dy) with 1.0 opacity. */
WUI_TK_EXPORT wui_tk_xform wui_tk_xform_translate(float dx, float dy);

/* Returns a scaling transform around (0, 0) by (sx, sy) with 1.0 opacity. */
WUI_TK_EXPORT wui_tk_xform wui_tk_xform_scale(float sx, float sy);

/* Returns a combined scale, translation, and opacity transform. */
WUI_TK_EXPORT wui_tk_xform wui_tk_xform_scale_translate_opacity(
    float sx, float sy, float dx, float dy, float opacity);

/* Returns effective opacity clamp(1.0 - xf.fade, 0.0, 1.0). */
WUI_TK_EXPORT float wui_tk_xform_opacity(wui_tk_xform xf);

/* Applies affine transform xf to point p. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_xform_apply(wui_tk_xform xf, wui_tk_vec2f p);

/* Applies the inverse of affine transform xf to p; returns p unchanged when singular. */
WUI_TK_EXPORT wui_tk_vec2f wui_tk_xform_inverse_apply(wui_tk_xform xf, wui_tk_vec2f p);

/* Composes outer followed by inner: result(p) = outer(inner(p)), multiplying opacities. */
WUI_TK_EXPORT wui_tk_xform wui_tk_xform_compose(wui_tk_xform outer, wui_tk_xform inner);

/* Converts wui_tk_rect2f to wui_tk_clip_rect. */
WUI_TK_EXPORT wui_tk_clip_rect wui_tk_clip_rect_from_rect2f(wui_tk_rect2f rect);

/* Converts wui_tk_clip_rect to wui_tk_rect2f. */
WUI_TK_EXPORT wui_tk_rect2f wui_tk_clip_rect_to_rect2f(wui_tk_clip_rect clip);

/* Returns the intersection of two clip rectangles. */
WUI_TK_EXPORT wui_tk_clip_rect wui_tk_clip_rect_intersect(wui_tk_clip_rect a, wui_tk_clip_rect b);

/* Resets scene to an empty frame with viewport bounds and root clip/transform slots. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_reset(wui_tk_scene *scene, wui_tk_rect2f viewport);

/* Frees all heap buffers owned by scene and resets *scene to zero. */
WUI_TK_EXPORT void wui_tk_scene_destroy(wui_tk_scene *scene);

/* Returns true when scene is non-NULL, not overflowed, and has balanced clip/xform stacks. */
WUI_TK_EXPORT bool wui_tk_scene_is_valid(const wui_tk_scene *scene);

/* Resets slice for recording within bounds while reusing previously allocated buffers. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_reset(wui_tk_slice *slice, wui_tk_rect2f bounds);

/* Frees all heap buffers owned by slice and resets *slice to zero. */
WUI_TK_EXPORT void wui_tk_slice_destroy(wui_tk_slice *slice);

/* Returns true when slice is non-NULL, not overflowed, and has balanced clip/xform stacks. */
WUI_TK_EXPORT bool wui_tk_slice_is_valid(const wui_tk_slice *slice);

/* Pushes a clip rectangle onto scene (intersected with current clip when intersect_current is true). */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_push_clip(wui_tk_scene *scene, wui_tk_rect2f clip, bool intersect_current);

/* Pops the top clip rectangle from scene. Returns WUI_TK_ERR_INVALID_ARG on underflow. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_pop_clip(wui_tk_scene *scene);

/* Pushes a transform onto scene, composing with the current transform when compose_current is true. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_push_xform(wui_tk_scene *scene, wui_tk_xform xf, bool compose_current);

/* Pops the top transform from scene. Returns WUI_TK_ERR_INVALID_ARG on underflow. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_pop_xform(wui_tk_scene *scene);

/* Pushes a clip rectangle onto slice (intersected with current clip when intersect_current is true). */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_push_clip(wui_tk_slice *slice, wui_tk_rect2f clip, bool intersect_current);

/* Pops the top clip rectangle from slice. Returns WUI_TK_ERR_INVALID_ARG on underflow. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_pop_clip(wui_tk_slice *slice);

/* Pushes a transform onto slice, composing with the current transform when compose_current is true. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_push_xform(wui_tk_slice *slice, wui_tk_xform xf, bool compose_current);

/* Pops the top transform from slice. Returns WUI_TK_ERR_INVALID_ARG on underflow. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_pop_xform(wui_tk_slice *slice);

/* Commits slice into dst without modifying slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_commit(wui_tk_scene *dst, const wui_tk_slice *slice);

/* Commits slice into dst with translation offset and optional clip_bounds (ignored when empty).
 * Appends translated clips and composed xforms and rebases op/instance slot indices and sidecar
 * data offsets in O(1) slice-rebuild cost without mutating slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_commit_translated(
    wui_tk_scene *dst,
    const wui_tk_slice *slice,
    wui_tk_vec2f offset,
    wui_tk_rect2f clip_bounds);

/* Appends a solid or uniform-rounded rectangle with optional inner border to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_rect(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_color fill,
    float radius_px, wui_tk_color border, float border_width_px, uint8_t corner_mask);

/* Appends a rounded SDF rectangle with per-corner radii {tl, tr, br, bl} to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_rounded_rect_radii(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_color fill,
    const float radii_px[4], wui_tk_color border, float border_width_px);

/* Appends a filled circle centered at center with radius_px to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_circle(
    wui_tk_scene *scene, wui_tk_vec2f center, float radius_px, wui_tk_color color);

/* Appends an analytic Gaussian box shadow for rect to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_shadow(
    wui_tk_scene *scene, wui_tk_rect2f rect, float radius_px, float blur_px, wui_tk_color color);

/* Appends a rotatable chevron centered at center to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_chevron(
    wui_tk_scene *scene, wui_tk_vec2f center, float size_px, float angle_deg,
    wui_tk_color color, float stroke_width_px);

/* Appends an animated loading spinner centered at center to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_spinner(
    wui_tk_scene *scene, wui_tk_vec2f center, float radius_px, float stroke_width_px, wui_tk_color color);

/* Appends a logical UTF-8 text run copying utf8 bytes into scene.
 * Never reads utf8.data when utf8.len == 0. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_text_run(
    wui_tk_scene *scene, wui_tk_rect2f bounds, wui_tk_str utf8,
    wui_tk_font_role font_role, float font_size_px, float wrap_width_px, wui_tk_color color);

/* Appends a draw of image to scene, sampled bilinearly when linear_filter is true and with the
 * nearest texel otherwise. Records nothing for the nil handle. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_image(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_image_handle image,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter);

/* Appends a raw pre-built 64-byte GPU instance to scene using scene's current clip and xform. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_instance(wui_tk_scene *scene, wui_tk_instance inst);

/* Appends a solid or uniform-rounded rectangle with optional inner border to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_rect(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_color fill,
    float radius_px, wui_tk_color border, float border_width_px, uint8_t corner_mask);

/* Appends a rounded SDF rectangle with per-corner radii {tl, tr, br, bl} to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_rounded_rect_radii(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_color fill,
    const float radii_px[4], wui_tk_color border, float border_width_px);

/* Appends a filled circle centered at center with radius_px to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_circle(
    wui_tk_slice *slice, wui_tk_vec2f center, float radius_px, wui_tk_color color);

/* Appends an analytic Gaussian box shadow for rect to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_shadow(
    wui_tk_slice *slice, wui_tk_rect2f rect, float radius_px, float blur_px, wui_tk_color color);

/* Appends a rotatable chevron centered at center to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_chevron(
    wui_tk_slice *slice, wui_tk_vec2f center, float size_px, float angle_deg,
    wui_tk_color color, float stroke_width_px);

/* Appends an animated loading spinner centered at center to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_spinner(
    wui_tk_slice *slice, wui_tk_vec2f center, float radius_px, float stroke_width_px, wui_tk_color color);

/* Appends a logical UTF-8 text run copying utf8 bytes into slice.
 * Never reads utf8.data when utf8.len == 0. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_text_run(
    wui_tk_slice *slice, wui_tk_rect2f bounds, wui_tk_str utf8,
    wui_tk_font_role font_role, float font_size_px, float wrap_width_px, wui_tk_color color);

/* Appends a draw of image to slice, sampled bilinearly when linear_filter is true and with the
 * nearest texel otherwise. Records nothing for the nil handle. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_image(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_image_handle image,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter);

/* Appends a raw pre-built 64-byte GPU instance to slice using slice's current clip and xform. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_instance(wui_tk_slice *slice, wui_tk_instance inst);

/* Appends a per-glyph visual/ink audit record onto slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_glyph_audit(
    wui_tk_slice *slice,
    wui_tk_slice_glyph_audit entry);

/* Returns the borrowed text slice for a WUI_TK_OP_TEXT_RUN or WUI_TK_OP_GRID_TEXT op inside scene, or empty if invalid. */
WUI_TK_EXPORT wui_tk_str wui_tk_scene_op_text(const wui_tk_scene *scene, const wui_tk_scene_op *op);

/* Returns the borrowed text slice for a WUI_TK_OP_TEXT_RUN or WUI_TK_OP_GRID_TEXT op inside slice, or empty if invalid. */
WUI_TK_EXPORT wui_tk_str wui_tk_slice_op_text(const wui_tk_slice *slice, const wui_tk_scene_op *op);

/* Deep-copies src into dst, reusing dst's allocated heap buffers where possible. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_copy(wui_tk_scene *dst, const wui_tk_scene *src);

/* Returns the union of all recorded scope ink rectangles in scene, or empty when invalid/empty. */
WUI_TK_EXPORT wui_tk_rect2i wui_tk_scene_bounds_px(const wui_tk_scene *scene);

/* Returns true when any visible op in scene intersects rect under its active clip stack. */
WUI_TK_EXPORT bool wui_tk_scene_intersects_rect(const wui_tk_scene *scene, wui_tk_rect2i rect);

/* Returns true when op produces visible pixels. */
WUI_TK_EXPORT bool wui_tk_scene_op_draws(const wui_tk_scene_op *op);

/* Begins a keyed UI node scope with local pixel origin for subsequent pixel-space ops. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_begin_node(
    wui_tk_scene *scene,
    const void *owner,
    wui_tk_vec2i origin);

/* Begins a keyed child part scope nested within the current scope. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_begin_part(wui_tk_scene *scene, uint64_t id);

/* Ends the current node or part scope and validates clip stack balance. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_end_scope(wui_tk_scene *scene);

/* Pushes an integer pixel-space clip rectangle onto scene (intersected with active pixel clip). */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_push_clip_px(wui_tk_scene *scene, wui_tk_rect2i rect);

/* Pushes an integer pixel-space rounded clip rectangle with uniform corner radius in physical
 * pixels onto scene. Delegates to wui_tk_scene_push_clip_px() when radius <= 0.
 * Errors: WUI_TK_ERR_INVALID_ARG when scene is NULL; WUI_TK_ERR_OVERFLOW when scene has
 * overflowed; WUI_TK_ERR_OUT_OF_MEMORY when allocation fails, which marks scene overflowed. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_push_rounded_clip_px(
    wui_tk_scene *scene, wui_tk_rect2i rect, int32_t radius);

/* Pushes an integer pixel-space rounded clip rectangle with per-corner radii {tl, tr, br, bl}
 * in physical pixels onto scene. Delegates to wui_tk_scene_push_clip_px() when radii is NULL
 * or every entry is <= 0.
 * Errors: WUI_TK_ERR_INVALID_ARG when scene is NULL; WUI_TK_ERR_OVERFLOW when scene has
 * overflowed; WUI_TK_ERR_OUT_OF_MEMORY when allocation fails, which marks scene overflowed. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_push_rounded_clip_radii_px(
    wui_tk_scene *scene, wui_tk_rect2i rect, const int32_t radii[4]);

/* Pops the top pixel-space clip rectangle from scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_pop_clip_px(wui_tk_scene *scene);

/* Appends an integer pixel-space solid rectangle to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_rect_px(
    wui_tk_scene *scene, wui_tk_rect2i rect, wui_tk_color color);

/* Outlines box with non-overlapping integer pixel rectangles of width pixels. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_rect_stroke_px(
    wui_tk_scene *scene, wui_tk_rect2i box, int32_t width, wui_tk_color color);

/* Emits one integer pixel rectangle per side with width > 0 without corner overlap. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_rect_border_px(
    wui_tk_scene *scene, wui_tk_rect2i box, wui_tk_insets2i widths, wui_tk_color color);

/* Records a staircase underline from run.x to run.x + run.width. The top
 * step starts at run.y. Each half period has at least one pixel and contains
 * up to amplitude steps. The renderer clips the steps without shifting them. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_wavy_underline_px(
    wui_tk_scene *scene, wui_tk_rect2i run, int32_t amplitude, int32_t period,
    int32_t thickness, wui_tk_color color);

/* Appends a pixel-space alpha-overlaid rectangle using separate color and alpha override. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_blend_rect_px(
    wui_tk_scene *scene, wui_tk_rect2i rect, wui_tk_color color, uint8_t alpha);

/* Appends a pixel-space uniform-rounded rectangle (delegates to rect_px when radius <= 0). */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_rounded_rect_px(
    wui_tk_scene *scene, wui_tk_rect2i rect, int32_t radius, wui_tk_color color);

/* Appends a pixel-space uniform-rounded rectangle border ring inside box with corner radius
 * and inward stroke width in physical pixels. Delegates to wui_tk_scene_add_rect_stroke_px()
 * when radius <= 0, and fills a rounded rectangle when 2 * width covers box. Records nothing
 * when width <= 0, box is empty, or color is transparent.
 * Errors: WUI_TK_ERR_INVALID_ARG when scene is NULL; WUI_TK_ERR_OVERFLOW when scene has
 * overflowed; WUI_TK_ERR_OUT_OF_MEMORY when allocation fails, which marks scene overflowed. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_rounded_rect_stroke_px(
    wui_tk_scene *scene, wui_tk_rect2i box, int32_t radius, int32_t width, wui_tk_color color);

/* Appends a pixel-space filled circle centered at center with radius and alpha override. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_circle_px(
    wui_tk_scene *scene, wui_tk_vec2i center, int32_t radius, wui_tk_color color, uint8_t alpha);

/* Appends a pixel-space Gaussian drop shadow around box (delegates to rounded_rect_px when blur <= 0). */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_shadow_px(
    wui_tk_scene *scene, wui_tk_rect2i box, int32_t radius, int32_t blur, wui_tk_color color);

/* Appends a transformed floating-point pixel-space rectangle using style. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_rect_f_px(
    wui_tk_scene *scene, wui_tk_rect2f rect, const wui_tk_scene_style *style);

/* Appends a transformed floating-point pixel-space polyline or polygon path using style. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_path_px(
    wui_tk_scene *scene, const wui_tk_vec2f *points, uint32_t count,
    bool closed, bool filled, float width, const wui_tk_scene_style *style);

/* Appends a transformed pixel-space linear gradient inside rect using style. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_linear_gradient_px(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_vec2f from, wui_tk_vec2f to,
    wui_tk_color color0, wui_tk_color color1, const wui_tk_scene_style *style);

/* Appends a transformed pixel-space radial gradient inside rect using style. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_radial_gradient_px(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_vec2f center, float radius,
    wui_tk_color color0, wui_tk_color color1, const wui_tk_scene_style *style);

/* Appends a monospace cell-grid text run in pixel space copying utf8 bytes into scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_grid_text_px(
    wui_tk_scene *scene, wui_tk_rect2i bounds, wui_tk_grid_text_style style,
    wui_tk_color color, wui_tk_str utf8);

/* Appends a pixel-space placeholder op for an embedded cell grid slot to scene, placing
 * bounds in current scope coordinates and storing slot in op->data_offset. Renderers
 * draw the matching grid view from wui_tk_grid_frame.grid_slots in op order, clipped to
 * bounds and the active clip stack; renderers without grid slots skip the op. Records
 * nothing for empty bounds.
 * Errors: WUI_TK_ERR_INVALID_ARG when scene is NULL; WUI_TK_ERR_OVERFLOW when scene has
 * overflowed; WUI_TK_ERR_OUT_OF_MEMORY when allocation fails, which marks scene
 * overflowed. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_grid_slot_px(
    wui_tk_scene *scene, wui_tk_rect2i bounds, uint32_t slot);

/* Appends a proportional UTF-8 text run in pixel space to scene, copying the bytes of utf8 and
 * of style->family into scene. bounds is the layout box in the coordinates of the current
 * node scope: the first line box starts at its top-left corner, and lines start at its left
 * edge. Pass a box that contains the laid-out text, such as one sized with
 * wui_tk_font_measure_text_px() at the same physical size and at the device pixel ratio of the
 * session's frames. The run's ink box extends bounds by the font size, rounded up, on every
 * side, and renderers clip the glyphs to the ink box. Renderers shape the run with the
 * role-based font system of their font session at the device pixel ratio that
 * wui_tk_font_begin_frame() applied, and skip the run without a font session or without that
 * font system. Records nothing for an empty string, empty bounds, or a zero alpha.
 * Errors: WUI_TK_ERR_INVALID_ARG when scene or style is NULL, utf8.data is NULL with a
 * nonzero utf8.len, or style fails validation (role out of range, weight above 1000, a size
 * that is not in (0, WUI_TK_SCENE_TEXT_MAX_SIZE_PX], or a line height or wrap width that is
 * negative or not finite), in which case scene is unchanged; WUI_TK_ERR_OVERFLOW when
 * scene has overflowed; WUI_TK_ERR_OUT_OF_MEMORY when allocation fails, which marks scene
 * overflowed. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_text_run_px(
    wui_tk_scene *scene, wui_tk_rect2i bounds, wui_tk_str utf8,
    const wui_tk_scene_text_style *style);

/* Appends the spans in order, copying the text and family once. Empty
 * ranges, nonpositive widths, and transparent colors record nothing. Byte
 * ranges can overlap. The batch can include up to INT32_MAX spans and
 * UINT32_MAX text bytes. Inputs must remain valid throughout the call.
 * Returns WUI_TK_ERR_INVALID_ARG without recording any spans for an invalid
 * pointer, range, font role, weight, size, or line height. The size has the
 * same limits as wui_tk_scene_add_text_run_px(). Line height must be in
 * [1, 32768]. Returns WUI_TK_ERR_OVERFLOW for an overflowed scene. Storage
 * failure marks the scene overflowed and returns WUI_TK_ERR_OUT_OF_MEMORY. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_text_spans_px(
    wui_tk_scene *scene, const wui_tk_scene_text_batch *batch);

/* Appends a pixel-space draw of image into dst (in current scope coordinates), sampled
 * bilinearly when linear_filter is true and with the nearest texel otherwise. uv is the
 * normalized source crop rectangle {x, y, width, height} in [0, 1]; an empty uv (such as {0})
 * samples the full image [0, 1] x [0, 1]. tint multiplies sampled straight-alpha RGBA (pass
 * opaque white for unmodified pixels, or wui_tk_rgba(255, 255, 255, opacity) to scale opacity
 * alone). radius rounds all four corners in physical pixels; values <= 0 draw sharp corners.
 * Records nothing for a nil handle, empty dst, or zero tint alpha. Stale or unknown handles
 * fall back to a 1x1 white texture so the draw displays tint.
 * Errors: WUI_TK_ERR_INVALID_ARG when scene is NULL; WUI_TK_ERR_OVERFLOW when scene has
 * overflowed; WUI_TK_ERR_OUT_OF_MEMORY when allocation fails, which marks scene overflowed. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_image_px(
    wui_tk_scene *scene, wui_tk_rect2i dst, wui_tk_image_handle image,
    wui_tk_rect2f uv, wui_tk_color tint, int32_t radius, bool linear_filter);

/* Appends a 1:1 CPU pixel image draw at pixel position pos. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_cpu_image_px(
    wui_tk_scene *scene, wui_tk_vec2i pos, const wui_tk_image_ref *image);

/* Appends a scaled/cropped CPU pixel image draw into pixel rectangle dst (opt may be NULL). */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_cpu_image_rect_px(
    wui_tk_scene *scene, wui_tk_rect2i dst, const wui_tk_image_ref *image,
    const wui_tk_cpu_image_options *opt);

/* Returns the CPU pixel image descriptor for an image op with WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS, or NULL. */
WUI_TK_EXPORT const wui_tk_image_ref *wui_tk_scene_op_cpu_image(
    const wui_tk_scene *scene, const wui_tk_scene_op *op);

/* Computes the logical cell bounding box of a WUI_TK_OP_GRID_TEXT op. */
WUI_TK_EXPORT wui_tk_rect2i wui_tk_scene_grid_text_box(
    const wui_tk_scene *scene, const wui_tk_scene_op *op);

/* Computes the padded ink bounding box (accounting for overhang) of a WUI_TK_OP_GRID_TEXT op. */
WUI_TK_EXPORT wui_tk_rect2i wui_tk_scene_grid_text_ink(
    const wui_tk_scene *scene, const wui_tk_scene_op *op);

/* Cached scope snapshot entry used by wui_tk_damage_tracker. */
typedef struct wui_tk_damage_record {
    uint64_t key;
    uint64_t hash;
    int32_t first_key;
    int32_t key_count;
    int32_t depth;
} wui_tk_damage_record;

/* Incremental damage diff tracker across frames. It compares scopes, and then the ops of each
 * changed scope. Zero-initialized {0} is valid and triggers full damage on the first frame. */
typedef struct wui_tk_damage_tracker {
    wui_tk_damage_record *records;
    int32_t *slots;
    int32_t count;
    int32_t cap;
    int32_t slot_cap;
    wui_tk_scene_op_key *op_keys;
    int32_t op_key_cap;
    int32_t scratch_cap;
    int32_t *scratch;
    bool valid;
} wui_tk_damage_tracker;

/* Computes incremental damage rectangles between the previous tracked frame and scene into out.
 * Compares the operations of changed scopes and uses the complete paint order when a scope
 * appears or disappears. Falls back to the whole scope or frame if scratch space runs out.
 * Reports full damage when scopes present in both frames change relative paint order or when
 * a scope moves to another parent. */
WUI_TK_EXPORT void wui_tk_damage_track(
    wui_tk_damage_tracker *tracker,
    const wui_tk_scene *scene,
    struct wui_tk_damage *out);

/* Clears tracked scope history while retaining allocated capacity. */
WUI_TK_EXPORT void wui_tk_damage_tracker_reset(wui_tk_damage_tracker *tracker);

/* Frees heap storage owned by tracker and zeroes all fields. */
WUI_TK_EXPORT void wui_tk_damage_tracker_destroy(wui_tk_damage_tracker *tracker);

#define WUI_TK_SHADOW_MAX_BLUR 64
#define WUI_TK_SHADOW_MAX_RADIUS 48
#define WUI_TK_SHADOW_MAX_EXTENT ((WUI_TK_SHADOW_MAX_BLUR * 3 + 1) / 2)

/* Returns the padded halo extent (in pixels) for Gaussian shadow blur radius. */
static inline int32_t wui_tk_shadow_extent(int32_t blur) {
    if (blur <= 0) {
        return 0;
    }
    blur = wui_tk_min_i32(blur, WUI_TK_SHADOW_MAX_BLUR);
    return (blur * 3 + 1) / 2;
}

/* Cached analytical Gaussian drop-shadow tile and 1D edge profile. */
typedef struct wui_tk_shadow_mask {
    int32_t radius;
    int32_t blur;
    int32_t extent;
    int32_t corner;
    const uint8_t *tile;
    const uint8_t *edge;
} wui_tk_shadow_mask;

/* Builds or returns a cached shadow mask for (radius, blur) on the calling thread.
 * Returns NULL when blur <= 0. */
WUI_TK_EXPORT const wui_tk_shadow_mask *wui_tk_shadow_mask_shape(int32_t radius, int32_t blur);

/* Frees cached shadow masks owned by the calling thread. */
WUI_TK_EXPORT void wui_tk_shadow_cache_destroy(void);

static inline uint8_t wui_tk_shadow_edge_at(const wui_tk_shadow_mask *m, int32_t p) {
    int32_t i = p + m->extent;
    if (i < 0) {
        return 0u;
    }
    if (i > 2 * m->extent) {
        return 255u;
    }
    return m->edge[i];
}

static inline uint8_t wui_tk_shadow_slab(const wui_tk_shadow_mask *m, int32_t p, int32_t len) {
    uint32_t near_cov = wui_tk_shadow_edge_at(m, p);
    uint32_t far_cov = wui_tk_shadow_edge_at(m, len - 1 - p);
    return (near_cov + far_cov > 255u) ? (uint8_t)(near_cov + far_cov - 255u) : 0u;
}

/* Evaluates cached analytical Gaussian shadow coverage [0, 255] at pixel p for box. */
static inline uint8_t wui_tk_shadow_coverage(const wui_tk_shadow_mask *m,
                                             wui_tk_rect2i box,
                                             wui_tk_vec2i p) {
    int32_t px = p.x - box.x;
    int32_t py = p.y - box.y;
    int32_t span = 2 * (m->radius + m->extent);
    if (m->tile && box.width >= span && box.height >= span) {
        int32_t cx = px + m->extent;
        int32_t cy = py + m->extent;
        int32_t mx = box.width - 1 - px + m->extent;
        int32_t my = box.height - 1 - py + m->extent;
        if (mx < cx) {
            cx = mx;
        }
        if (my < cy) {
            cy = my;
        }
        if (cx < m->corner && cy < m->corner) {
            return (cx < 0 || cy < 0) ? 0u : m->tile[(size_t)cy * (size_t)m->corner + (size_t)cx];
        }
    }
    uint32_t sx = wui_tk_shadow_slab(m, px, box.width);
    uint32_t sy = wui_tk_shadow_slab(m, py, box.height);
    return (uint8_t)((sx * sy + 127u) / 255u);
}

/* Computes the padded halo extent (in pixels) for Gaussian shadow blur radius. */
WUI_TK_EXPORT int32_t wui_tk_shadow_blur_extent(int32_t blur);

/* Evaluates the analytical Gaussian drop-shadow coverage [0, 255] at pixel p for
 * rounded rectangle box with corner radius and blur radius. */
WUI_TK_EXPORT uint8_t wui_tk_shadow_box_alpha(
    wui_tk_rect2i box,
    int32_t radius,
    int32_t blur,
    wui_tk_vec2i p);

/* Evaluates count horizontal pixels starting at (x0, y) of the analytical Gaussian
 * shadow coverage into out_alpha[0..count). */
WUI_TK_EXPORT void wui_tk_shadow_box_row(
    wui_tk_rect2i box,
    int32_t radius,
    int32_t blur,
    int32_t y,
    int32_t x0,
    int32_t count,
    uint8_t *out_alpha);

/* Frees analytical shadow masks cached on the calling thread. */
WUI_TK_EXPORT void wui_tk_shadow_release_thread_cache(void);

#ifdef __cplusplus
}
#endif

#endif /* WUI_TK_SCENE_H */
