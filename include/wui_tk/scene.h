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
#define WUI_TK_TEX_SLOT_PROGRAM_MONITOR 29u
#define WUI_TK_TEX_SLOT_SOURCE_MONITOR 30u
#define WUI_TK_TEX_SLOT_THUMBNAIL_ARRAY 31u

/* Maximum per-frame transform and clip slots addressable by 8-bit GPU instance indices. */
#define WUI_TK_MAX_TRANSFORMS 256u
#define WUI_TK_MAX_CLIP_RECTS 256u

/* Analytic or sampled GPU primitive kind packed into wui_tk_instance.kind_and_corners. */
typedef enum wui_tk_primitive_kind {
    WUI_TK_PRIM_SOLID_RECT = 0,
    WUI_TK_PRIM_TEXTURED = 1,
    WUI_TK_PRIM_GLYPH = 2,
    WUI_TK_PRIM_SHADOW = 3,
    WUI_TK_PRIM_CHEVRON = 4,
    WUI_TK_PRIM_SPINNER = 5,
    WUI_TK_PRIM_PLAYHEAD_CAP = 6,
    WUI_TK_PRIM_WAVEFORM_RECT = 7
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
    WUI_TK_OP_PLAYHEAD_CAP = 10,
    WUI_TK_OP_LINEAR_GRADIENT = 11,
    WUI_TK_OP_RADIAL_GRADIENT = 12,
    WUI_TK_OP_PATH = 13,
    WUI_TK_OP_WAVEFORM = 14,
    WUI_TK_OP_TEXT_RUN = 15,
    WUI_TK_OP_IMAGE = 16
} wui_tk_scene_op_kind;

/* Option flags stored in wui_tk_scene_op.flags. */
typedef enum wui_tk_op_flag {
    WUI_TK_OP_FLAG_NONE = 0,
    WUI_TK_OP_FLAG_PATH_CLOSED = 1 << 0,
    WUI_TK_OP_FLAG_PATH_FILLED = 1 << 1,
    WUI_TK_OP_FLAG_IMAGE_LINEAR = 1 << 2,
    WUI_TK_OP_FLAG_IMAGE_EXTERNAL = 1 << 3,
    WUI_TK_OP_FLAG_TEXT_WRAP = 1 << 4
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

/* 16-byte descriptor read by waveform shaders to draw an audio clip envelope. */
typedef struct wui_tk_waveform_draw {
    uint32_t sample_offset;
    uint32_t sample_count;
    float source_start_sample;
    float samples_per_logical_px;
} wui_tk_waveform_draw;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_waveform_draw) == 16, "wui_tk_waveform_draw must be 16 bytes");

/* 16-byte push constants uploaded per frame without rebuilding instance buffers. */
typedef struct wui_tk_push_constants {
    float inv_viewport_width;
    float inv_viewport_height;
    float device_pixel_ratio;
    uint32_t frame_time_ms;
} wui_tk_push_constants;

WUI_TK_STATIC_ASSERT(sizeof(wui_tk_push_constants) == 16, "wui_tk_push_constants must be 16 bytes");

/* 64-byte cache-line GPU primitive instance matching UiInstance layout.
 * Zero-initialized {0} represents an empty SolidRect primitive. */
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

/* Unified logical scene command for CPU/damage painters and GPU scene builders.
 * Zero-initialized {0} represents WUI_TK_OP_NONE. */
typedef struct wui_tk_scene_op {
    uint8_t kind;
    uint8_t blend;
    uint8_t corner_mask;
    uint8_t easing;
    uint16_t flags;
    uint16_t xform_slot;
    uint16_t clip_slot;
    uint16_t texture_slot;

    wui_tk_rect2f bounds;
    wui_tk_color color0;
    wui_tk_color color1;
    wui_tk_color border_color0;
    wui_tk_color border_color1;

    float corner_radii[4];
    float stroke_width;
    float param0;
    float param1;
    float param2;
    float param3;

    wui_tk_rect2f uv;
    wui_tk_image_handle image;

    uint32_t data_offset;
    uint32_t data_count;
    uint32_t anim_start_ms;
    uint16_t anim_duration_ms;
    uint8_t font_role;
    uint8_t reserved;

    float delta_x;
    float delta_y;
} wui_tk_scene_op;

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

    wui_tk_waveform_draw *waveforms;
    uint32_t waveform_count;
    uint32_t waveform_cap;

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

    wui_tk_waveform_draw *waveforms;
    uint32_t waveform_count;
    uint32_t waveform_cap;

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
    uint8_t overflow;
    uint8_t reserved[3];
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

/* Appends a pentagonal NLE playhead cap anchored at top_center to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_playhead_cap(
    wui_tk_scene *scene, wui_tk_vec2f top_center, float width_px, float height_px, wui_tk_color color);

/* Appends a linear gradient filling rect from color0 at p0 to color1 at p1 to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_linear_gradient(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_vec2f p0, wui_tk_vec2f p1,
    wui_tk_color color0, wui_tk_color color1);

/* Appends a radial gradient filling rect from color0 at center to color1 at radius_px to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_radial_gradient(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_vec2f center, float radius_px,
    wui_tk_color color0, wui_tk_color color1);

/* Appends a stroked or filled polyline/polygon path copying count points into scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_path(
    wui_tk_scene *scene, const wui_tk_vec2f *points, uint32_t count,
    bool closed, bool filled, float stroke_width_px, wui_tk_color color);

/* Appends an audio waveform peak draw descriptor to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_waveform(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_waveform_draw draw,
    wui_tk_color color, float gain_scale);

/* Appends a logical UTF-8 text run copying utf8 bytes into scene.
 * Never reads utf8.data when utf8.len == 0. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_text_run(
    wui_tk_scene *scene, wui_tk_rect2f bounds, wui_tk_str utf8,
    wui_tk_font_role font_role, float font_size_px, float wrap_width_px, wui_tk_color color);

/* Appends an internal image draw referencing image handle to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_image(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_image_handle image,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter);

/* Appends an external texture slot/array layer draw to scene. */
WUI_TK_EXPORT wui_tk_status wui_tk_scene_add_external_image(
    wui_tk_scene *scene, wui_tk_rect2f rect, uint16_t texture_slot, uint32_t array_layer,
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

/* Appends a pentagonal NLE playhead cap anchored at top_center to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_playhead_cap(
    wui_tk_slice *slice, wui_tk_vec2f top_center, float width_px, float height_px, wui_tk_color color);

/* Appends a linear gradient filling rect from color0 at p0 to color1 at p1 to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_linear_gradient(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_vec2f p0, wui_tk_vec2f p1,
    wui_tk_color color0, wui_tk_color color1);

/* Appends a radial gradient filling rect from color0 at center to color1 at radius_px to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_radial_gradient(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_vec2f center, float radius_px,
    wui_tk_color color0, wui_tk_color color1);

/* Appends a stroked or filled polyline/polygon path copying count points into slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_path(
    wui_tk_slice *slice, const wui_tk_vec2f *points, uint32_t count,
    bool closed, bool filled, float stroke_width_px, wui_tk_color color);

/* Appends an audio waveform peak draw descriptor to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_waveform(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_waveform_draw draw,
    wui_tk_color color, float gain_scale);

/* Appends a logical UTF-8 text run copying utf8 bytes into slice.
 * Never reads utf8.data when utf8.len == 0. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_text_run(
    wui_tk_slice *slice, wui_tk_rect2f bounds, wui_tk_str utf8,
    wui_tk_font_role font_role, float font_size_px, float wrap_width_px, wui_tk_color color);

/* Appends an internal image draw referencing image handle to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_image(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_image_handle image,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter);

/* Appends an external texture slot/array layer draw to slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_external_image(
    wui_tk_slice *slice, wui_tk_rect2f rect, uint16_t texture_slot, uint32_t array_layer,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter);

/* Appends a raw pre-built 64-byte GPU instance to slice using slice's current clip and xform. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_instance(wui_tk_slice *slice, wui_tk_instance inst);

/* Appends a per-glyph visual/ink audit record onto slice. */
WUI_TK_EXPORT wui_tk_status wui_tk_slice_add_glyph_audit(
    wui_tk_slice *slice,
    wui_tk_slice_glyph_audit entry);

/* Returns the borrowed text slice for a WUI_TK_OP_TEXT_RUN op inside scene, or empty if invalid. */
WUI_TK_EXPORT wui_tk_str wui_tk_scene_op_text(const wui_tk_scene *scene, const wui_tk_scene_op *op);

/* Returns the borrowed text slice for a WUI_TK_OP_TEXT_RUN op inside slice, or empty if invalid. */
WUI_TK_EXPORT wui_tk_str wui_tk_slice_op_text(const wui_tk_slice *slice, const wui_tk_scene_op *op);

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
