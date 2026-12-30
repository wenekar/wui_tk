/* Unified scene and retained slice recorder with O(1) translated slice commit. */

#include "wui_tk/scene.h"
#include "wui_tk/unicode.h"

#include "scene/internal.h"
#include "scene/spi/text_run.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

struct wui_tk_scene_pixel_clip {
    wui_tk_rect2i bounds;
    uint64_t hash;
};

typedef struct wui_tk_stream_ref {
    wui_tk_rect2f default_bounds;
    wui_tk_scene_op **ops;
    uint32_t *op_count;
    uint32_t *op_cap;
    wui_tk_instance **instances;
    uint32_t *instance_count;
    uint32_t *instance_cap;
    wui_tk_clip_rect **clips;
    uint32_t *clip_count;
    uint32_t *clip_cap;
    wui_tk_xform **xforms;
    uint32_t *xform_count;
    uint32_t *xform_cap;
    wui_tk_vec2f **points;
    uint32_t *point_count;
    uint32_t *point_cap;
    char **text_buf;
    uint32_t *text_len;
    uint32_t *text_cap;
    uint32_t **clip_stack;
    uint32_t *clip_depth;
    uint32_t *clip_stack_cap;
    uint32_t **xform_stack;
    uint32_t *xform_depth;
    uint32_t *xform_stack_cap;
    uint32_t *current_clip_slot;
    uint32_t *current_xform_slot;
    wui_tk_damage *damage;
    uint32_t *textured_instance_count;
    uint32_t *scene_flags;
    uint8_t *overflow;
} wui_tk_stream_ref;

static wui_tk_stream_ref stream_from_scene(wui_tk_scene *s) {
    wui_tk_stream_ref r;
    r.default_bounds = wui_tk_rect2f_is_empty(s->viewport)
        ? wui_tk_rect2f_make(0.0f, 0.0f, 32768.0f, 32768.0f)
        : s->viewport;
    r.ops = &s->ops;
    r.op_count = &s->op_count;
    r.op_cap = &s->op_cap;
    r.instances = &s->instances;
    r.instance_count = &s->instance_count;
    r.instance_cap = &s->instance_cap;
    r.clips = &s->clips;
    r.clip_count = &s->clip_count;
    r.clip_cap = &s->clip_cap;
    r.xforms = &s->xforms;
    r.xform_count = &s->xform_count;
    r.xform_cap = &s->xform_cap;
    r.points = &s->points;
    r.point_count = &s->point_count;
    r.point_cap = &s->point_cap;
    r.text_buf = &s->text_buf;
    r.text_len = &s->text_len;
    r.text_cap = &s->text_cap;
    r.clip_stack = &s->clip_stack;
    r.clip_depth = &s->clip_depth;
    r.clip_stack_cap = &s->clip_stack_cap;
    r.xform_stack = &s->xform_stack;
    r.xform_depth = &s->xform_depth;
    r.xform_stack_cap = &s->xform_stack_cap;
    r.current_clip_slot = &s->current_clip_slot;
    r.current_xform_slot = &s->current_xform_slot;
    r.damage = &s->damage;
    r.textured_instance_count = &s->textured_instance_count;
    r.scene_flags = &s->scene_flags;
    r.overflow = &s->overflow;
    return r;
}

static wui_tk_stream_ref stream_from_slice(wui_tk_slice *sl) {
    wui_tk_stream_ref r;
    r.default_bounds = wui_tk_rect2f_is_empty(sl->bounds)
        ? wui_tk_rect2f_make(0.0f, 0.0f, 32768.0f, 32768.0f)
        : sl->bounds;
    r.ops = &sl->ops;
    r.op_count = &sl->op_count;
    r.op_cap = &sl->op_cap;
    r.instances = &sl->instances;
    r.instance_count = &sl->instance_count;
    r.instance_cap = &sl->instance_cap;
    r.clips = &sl->clips;
    r.clip_count = &sl->clip_count;
    r.clip_cap = &sl->clip_cap;
    r.xforms = &sl->xforms;
    r.xform_count = &sl->xform_count;
    r.xform_cap = &sl->xform_cap;
    r.points = &sl->points;
    r.point_count = &sl->point_count;
    r.point_cap = &sl->point_cap;
    r.text_buf = &sl->text_buf;
    r.text_len = &sl->text_len;
    r.text_cap = &sl->text_cap;
    r.clip_stack = &sl->clip_stack;
    r.clip_depth = &sl->clip_depth;
    r.clip_stack_cap = &sl->clip_stack_cap;
    r.xform_stack = &sl->xform_stack;
    r.xform_depth = &sl->xform_depth;
    r.xform_stack_cap = &sl->xform_stack_cap;
    r.current_clip_slot = &sl->current_clip_slot;
    r.current_xform_slot = &sl->current_xform_slot;
    r.damage = &sl->damage;
    r.textured_instance_count = &sl->textured_instance_count;
    r.scene_flags = &sl->scene_flags;
    r.overflow = &sl->overflow;
    return r;
}

static float clamp01(float v) {
    if (!(v > 0.0f)) {
        return 0.0f;
    }
    if (v >= 1.0f) {
        return 1.0f;
    }
    return v;
}

static int32_t clamp_double_to_i32(double v) {
    if (isnan(v)) {
        return 0;
    }
    if (v <= (double)INT32_MIN) {
        return INT32_MIN;
    }
    if (v >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)v;
}

static int32_t floor_i32(float v) {
    return clamp_double_to_i32(floor((double)v));
}

static int32_t ceil_i32(float v) {
    return clamp_double_to_i32(ceil((double)v));
}

static int32_t round_i32(float v) {
    return clamp_double_to_i32(round((double)v));
}

static int8_t quantize_angle_deg2(float angle_deg) {
    if (isnan(angle_deg)) {
        return 0;
    }
    float steps = roundf(angle_deg * 0.5f);
    if (steps < -128.0f) {
        steps = -128.0f;
    } else if (steps > 127.0f) {
        steps = 127.0f;
    }
    return (int8_t)steps;
}

static uint8_t clamp_slot_u8(uint32_t slot) {
    return slot > 255u ? 255u : (uint8_t)slot;
}

static uint16_t clamp_slot_u16(uint32_t slot) {
    return slot > 65535u ? 65535u : (uint16_t)slot;
}

wui_tk_xform wui_tk_xform_identity(void) {
    wui_tk_xform xf;
    memset(&xf, 0, sizeof(xf));
    return xf;
}

wui_tk_xform wui_tk_xform_translate(float dx, float dy) {
    wui_tk_xform xf = wui_tk_xform_identity();
    xf.dx = dx;
    xf.dy = dy;
    return xf;
}

wui_tk_xform wui_tk_xform_scale(float sx, float sy) {
    wui_tk_xform xf = wui_tk_xform_identity();
    xf.xx = sx - 1.0f;
    xf.yy = sy - 1.0f;
    return xf;
}

wui_tk_xform wui_tk_xform_scale_translate_opacity(
    float sx, float sy, float dx, float dy, float opacity) {
    wui_tk_xform xf = wui_tk_xform_identity();
    xf.xx = sx - 1.0f;
    xf.yy = sy - 1.0f;
    xf.dx = dx;
    xf.dy = dy;
    xf.fade = 1.0f - clamp01(opacity);
    return xf;
}

float wui_tk_xform_opacity(wui_tk_xform xf) {
    return clamp01(1.0f - xf.fade);
}

wui_tk_vec2f wui_tk_xform_apply(wui_tk_xform xf, wui_tk_vec2f p) {
    return wui_tk_vec2f_make(
        p.x + xf.xx * p.x + xf.xy * p.y + xf.dx,
        p.y + xf.yx * p.x + xf.yy * p.y + xf.dy);
}

wui_tk_vec2f wui_tk_xform_inverse_apply(wui_tk_xform xf, wui_tk_vec2f p) {
    float a = 1.0f + xf.xx;
    float b = xf.xy;
    float c = xf.yx;
    float d = 1.0f + xf.yy;
    float det = a * d - b * c;
    if (fabsf(det) <= 1e-8f) {
        return p;
    }
    float tx = p.x - xf.dx;
    float ty = p.y - xf.dy;
    float inv_det = 1.0f / det;
    return wui_tk_vec2f_make(
        (d * tx - b * ty) * inv_det,
        (-c * tx + a * ty) * inv_det);
}

wui_tk_xform wui_tk_xform_compose(wui_tk_xform outer, wui_tk_xform inner) {
    float o00 = 1.0f + outer.xx;
    float o01 = outer.xy;
    float o10 = outer.yx;
    float o11 = 1.0f + outer.yy;

    float i00 = 1.0f + inner.xx;
    float i01 = inner.xy;
    float i10 = inner.yx;
    float i11 = 1.0f + inner.yy;

    wui_tk_xform res;
    res.xx = (o00 * i00 + o01 * i10) - 1.0f;
    res.xy = (o00 * i01 + o01 * i11);
    res.yx = (o10 * i00 + o11 * i10);
    res.yy = (o10 * i01 + o11 * i11) - 1.0f;
    res.dx = o00 * inner.dx + o01 * inner.dy + outer.dx;
    res.dy = o10 * inner.dx + o11 * inner.dy + outer.dy;
    res.fade = 1.0f - (wui_tk_xform_opacity(outer) * wui_tk_xform_opacity(inner));
    return res;
}

wui_tk_clip_rect wui_tk_clip_rect_from_rect2f(wui_tk_rect2f rect) {
    wui_tk_clip_rect c;
    c.min_x = rect.x;
    c.min_y = rect.y;
    c.max_x = rect.x + rect.width;
    c.max_y = rect.y + rect.height;
    return c;
}

wui_tk_rect2f wui_tk_clip_rect_to_rect2f(wui_tk_clip_rect clip) {
    return wui_tk_rect2f_from_minmax(clip.min_x, clip.min_y, clip.max_x, clip.max_y);
}

wui_tk_clip_rect wui_tk_clip_rect_intersect(wui_tk_clip_rect a, wui_tk_clip_rect b) {
    wui_tk_clip_rect c;
    c.min_x = a.min_x > b.min_x ? a.min_x : b.min_x;
    c.min_y = a.min_y > b.min_y ? a.min_y : b.min_y;
    c.max_x = a.max_x < b.max_x ? a.max_x : b.max_x;
    c.max_y = a.max_y < b.max_y ? a.max_y : b.max_y;
    if (c.max_x < c.min_x) {
        c.max_x = c.min_x;
    }
    if (c.max_y < c.min_y) {
        c.max_y = c.min_y;
    }
    return c;
}

static bool stream_ensure_roots(wui_tk_stream_ref s) {
    if (*s.overflow) {
        return false;
    }
    if ((*s.scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) == 0u &&
        *s.instance_count == 0u) {
        *s.textured_instance_count = 0u;
        *s.scene_flags |= WUI_TK_SCENE_FLAG_TEX_COUNT_VALID;
    }
    if ((*s.scene_flags & WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN) == 0u &&
        *s.op_count == 0u) {
        *s.scene_flags |= WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN | WUI_TK_SCENE_FLAG_NO_GPU_IMAGES;
    }
    if (*s.clip_count == 0u) {
        if (!WUI_TK_GROW(*s.clips, *s.clip_cap, 1u)) {
            *s.overflow = 1u;
            return false;
        }
        (*s.clips)[0] = wui_tk_clip_rect_from_rect2f(s.default_bounds);
        *s.clip_count = 1u;
    }
    if (*s.xform_count == 0u) {
        if (!WUI_TK_GROW(*s.xforms, *s.xform_cap, 1u)) {
            *s.overflow = 1u;
            return false;
        }
        (*s.xforms)[0] = wui_tk_xform_identity();
        *s.xform_count = 1u;
    }
    return true;
}

static wui_tk_status stream_reset(wui_tk_stream_ref s) {
    *s.op_count = 0u;
    *s.instance_count = 0u;
    *s.clip_count = 0u;
    *s.xform_count = 0u;
    *s.point_count = 0u;
    *s.text_len = 0u;
    *s.clip_depth = 0u;
    *s.xform_depth = 0u;
    *s.current_clip_slot = 0u;
    *s.current_xform_slot = 0u;
    *s.textured_instance_count = 0u;
    *s.scene_flags = WUI_TK_SCENE_FLAG_TEX_COUNT_VALID | WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN |
                     WUI_TK_SCENE_FLAG_NO_GPU_IMAGES;
    *s.overflow = 0u;
    wui_tk_damage_reset(s.damage);
    if (!stream_ensure_roots(s)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    return WUI_TK_OK;
}

static void stream_destroy(wui_tk_stream_ref s) {
    free(*s.ops);
    free(*s.instances);
    free(*s.clips);
    free(*s.xforms);
    free(*s.points);
    free(*s.text_buf);
    free(*s.clip_stack);
    free(*s.xform_stack);
}

static void stream_record_damage(wui_tk_stream_ref s, wui_tk_rect2f local_rect) {
    if ((s.damage->flags & WUI_TK_DAMAGE_ALL) != 0u || wui_tk_rect2f_is_empty(local_rect)) {
        return;
    }
    wui_tk_xform xf = (*s.current_xform_slot < *s.xform_count)
        ? (*s.xforms)[*s.current_xform_slot]
        : wui_tk_xform_identity();
    wui_tk_rect2f world;
    if (xf.xx == 0.0f && xf.xy == 0.0f && xf.yx == 0.0f && xf.yy == 0.0f) {
        world = wui_tk_rect2f_from_minmax(
            local_rect.x + xf.dx,
            local_rect.y + xf.dy,
            (local_rect.x + local_rect.width) + xf.dx,
            (local_rect.y + local_rect.height) + xf.dy);
    } else {
        wui_tk_vec2f corners[4] = {
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(local_rect.x, local_rect.y)),
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(local_rect.x + local_rect.width, local_rect.y)),
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(local_rect.x + local_rect.width, local_rect.y + local_rect.height)),
            wui_tk_xform_apply(xf, wui_tk_vec2f_make(local_rect.x, local_rect.y + local_rect.height))
        };
        float min_x = corners[0].x;
        float max_x = corners[0].x;
        float min_y = corners[0].y;
        float max_y = corners[0].y;
        for (int i = 1; i < 4; i++) {
            if (corners[i].x < min_x) min_x = corners[i].x;
            if (corners[i].x > max_x) max_x = corners[i].x;
            if (corners[i].y < min_y) min_y = corners[i].y;
            if (corners[i].y > max_y) max_y = corners[i].y;
        }
        world = wui_tk_rect2f_from_minmax(min_x, min_y, max_x, max_y);
    }
    if (*s.current_clip_slot < *s.clip_count) {
        wui_tk_rect2f clip = wui_tk_clip_rect_to_rect2f((*s.clips)[*s.current_clip_slot]);
        world = wui_tk_rect2f_intersect(world, clip);
    }
    if (wui_tk_rect2f_is_empty(world)) {
        return;
    }
    int32_t x0 = floor_i32(world.x);
    int32_t y0 = floor_i32(world.y);
    int32_t x1 = ceil_i32(world.x + world.width);
    int32_t y1 = ceil_i32(world.y + world.height);
    wui_tk_damage_add(
        s.damage,
        wui_tk_rect2i_make(x0, y0, wui_tk_sat_i32((int64_t)x1 - x0),
                           wui_tk_sat_i32((int64_t)y1 - y0)));
}

static wui_tk_scene_op *stream_alloc_op(wui_tk_stream_ref s, wui_tk_scene_op_kind kind) {
    if (!stream_ensure_roots(s)) {
        return NULL;
    }
    uint32_t next_count = *s.op_count + 1u;
    if (next_count == 0u || !WUI_TK_GROW(*s.ops, *s.op_cap, next_count)) {
        *s.overflow = 1u;
        return NULL;
    }
    wui_tk_scene_op *op = &(*s.ops)[(*s.op_count)++];
    memset(op, 0, sizeof(*op));
    op->kind = (uint8_t)kind;
    op->blend = (uint8_t)WUI_TK_BLEND_ALPHA;
    op->clip_slot = clamp_slot_u16(*s.current_clip_slot);
    op->xform_slot = clamp_slot_u16(*s.current_xform_slot);
    return op;
}

static bool kind_is_textured(uint8_t kind_and_corners) {
    wui_tk_primitive_kind kind = wui_tk_unpack_primitive_kind(kind_and_corners);
    return kind == WUI_TK_PRIM_TEXTURED || kind == WUI_TK_PRIM_TEXTURED_NEAREST;
}

static wui_tk_status stream_push_instance(wui_tk_stream_ref s, wui_tk_instance inst) {
    uint32_t next_count = *s.instance_count + 1u;
    if (next_count == 0u || !WUI_TK_GROW(*s.instances, *s.instance_cap, next_count)) {
        *s.overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (kind_is_textured(inst.kind_and_corners)) {
        (*s.textured_instance_count)++;
    }
    (*s.instances)[(*s.instance_count)++] = inst;
    return WUI_TK_OK;
}

static wui_tk_status stream_push_clip(wui_tk_stream_ref s, wui_tk_rect2f clip, bool intersect_current) {
    if (!stream_ensure_roots(s)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (*s.clip_depth == UINT32_MAX || *s.clip_count == UINT32_MAX ||
        !WUI_TK_GROW(*s.clip_stack, *s.clip_stack_cap, *s.clip_depth + 1u) ||
        !WUI_TK_GROW(*s.clips, *s.clip_cap, *s.clip_count + 1u)) {
        *s.overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_clip_rect eff = wui_tk_clip_rect_from_rect2f(clip);
    if (intersect_current && *s.current_clip_slot < *s.clip_count) {
        eff = wui_tk_clip_rect_intersect(eff, (*s.clips)[*s.current_clip_slot]);
    }
    uint32_t new_slot = (*s.clip_count)++;
    (*s.clips)[new_slot] = eff;
    (*s.clip_stack)[(*s.clip_depth)++] = *s.current_clip_slot;
    *s.current_clip_slot = new_slot;

    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_PUSH_CLIP);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = wui_tk_clip_rect_to_rect2f(eff);
    op->clip_slot = clamp_slot_u16(new_slot);
    return WUI_TK_OK;
}

static wui_tk_status stream_pop_clip(wui_tk_stream_ref s) {
    if (!stream_ensure_roots(s)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (*s.clip_depth == 0u) {
        *s.overflow = 1u;
        return WUI_TK_ERR_INVALID_ARG;
    }
    *s.current_clip_slot = (*s.clip_stack)[--(*s.clip_depth)];
    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_POP_CLIP);
    return op ? WUI_TK_OK : WUI_TK_ERR_OUT_OF_MEMORY;
}

static wui_tk_status stream_push_xform(wui_tk_stream_ref s, wui_tk_xform xf, bool compose_current) {
    if (!stream_ensure_roots(s)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (*s.xform_depth == UINT32_MAX || *s.xform_count == UINT32_MAX ||
        !WUI_TK_GROW(*s.xform_stack, *s.xform_stack_cap, *s.xform_depth + 1u) ||
        !WUI_TK_GROW(*s.xforms, *s.xform_cap, *s.xform_count + 1u)) {
        *s.overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    wui_tk_xform eff = xf;
    if (compose_current && *s.current_xform_slot < *s.xform_count) {
        eff = wui_tk_xform_compose((*s.xforms)[*s.current_xform_slot], xf);
    }
    uint32_t new_slot = (*s.xform_count)++;
    (*s.xforms)[new_slot] = eff;
    (*s.xform_stack)[(*s.xform_depth)++] = *s.current_xform_slot;
    *s.current_xform_slot = new_slot;

    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_PUSH_XFORM);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->xform_slot = clamp_slot_u16(new_slot);
    return WUI_TK_OK;
}

static wui_tk_status stream_pop_xform(wui_tk_stream_ref s) {
    if (!stream_ensure_roots(s)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (*s.xform_depth == 0u) {
        *s.overflow = 1u;
        return WUI_TK_ERR_INVALID_ARG;
    }
    *s.current_xform_slot = (*s.xform_stack)[--(*s.xform_depth)];
    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_POP_XFORM);
    return op ? WUI_TK_OK : WUI_TK_ERR_OUT_OF_MEMORY;
}

static wui_tk_status stream_add_rect_impl(
    wui_tk_stream_ref s, wui_tk_rect2f rect, wui_tk_color fill,
    const float radii_px[4], uint8_t corner_mask,
    wui_tk_color border, float border_width_px) {
    if (wui_tk_rect2f_is_empty(rect)) {
        return WUI_TK_OK;
    }
    bool has_border = border_width_px > 0.0f && border.a > 0u;
    if (fill.a == 0u && !has_border) {
        return WUI_TK_OK;
    }

    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_RECT);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = rect;
    op->color0 = fill;
    op->color1 = fill;
    op->border_color0 = has_border ? border : wui_tk_rgba(0, 0, 0, 0);
    op->border_color1 = op->border_color0;
    op->stroke_width = has_border ? border_width_px : 0.0f;
    op->corner_mask = corner_mask;
    float max_radius = 0.0f;
    for (int i = 0; i < 4; i++) {
        float r = radii_px[i] > 0.0f ? radii_px[i] : 0.0f;
        op->corner_radii[i] = r;
        if (r > max_radius) {
            max_radius = r;
        }
    }

    wui_tk_instance inst;
    memset(&inst, 0, sizeof(inst));
    inst.x = rect.x;
    inst.y = rect.y;
    inst.width = rect.width;
    inst.height = rect.height;
    inst.uv_max_x = 65535u;
    inst.uv_max_y = 65535u;
    inst.fill_from = fill;
    inst.fill_to = fill;
    inst.border_from = op->border_color0;
    inst.border_to = op->border_color1;
    inst.radius_q4 = wui_tk_to_fixed_q4(max_radius);
    inst.border_width_q4 = has_border ? wui_tk_to_fixed_q4(border_width_px) : 0u;
    inst.transform_slot = clamp_slot_u8(*s.current_xform_slot);
    inst.clip_slot = clamp_slot_u8(*s.current_clip_slot);
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_SOLID_RECT, corner_mask);
    inst.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);

    wui_tk_status st = stream_push_instance(s, inst);
    if (st == WUI_TK_OK) {
        stream_record_damage(s, rect);
    }
    return st;
}

static wui_tk_status stream_add_circle(
    wui_tk_stream_ref s, wui_tk_vec2f center, float radius_px, wui_tk_color color) {
    if (!(radius_px > 0.0f) || color.a == 0u) {
        return WUI_TK_OK;
    }
    wui_tk_rect2f box = wui_tk_rect2f_make(
        center.x - radius_px, center.y - radius_px, radius_px * 2.0f, radius_px * 2.0f);
    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_CIRCLE);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = box;
    op->color0 = color;
    op->color1 = color;
    op->param0 = radius_px;
    op->corner_mask = WUI_TK_CORNER_ALL;

    wui_tk_instance inst;
    memset(&inst, 0, sizeof(inst));
    inst.x = box.x;
    inst.y = box.y;
    inst.width = box.width;
    inst.height = box.height;
    inst.uv_max_x = 65535u;
    inst.uv_max_y = 65535u;
    inst.fill_from = color;
    inst.fill_to = color;
    inst.radius_q4 = wui_tk_to_fixed_q4(radius_px);
    inst.transform_slot = clamp_slot_u8(*s.current_xform_slot);
    inst.clip_slot = clamp_slot_u8(*s.current_clip_slot);
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_SOLID_RECT, WUI_TK_CORNER_ALL);
    inst.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);

    wui_tk_status st = stream_push_instance(s, inst);
    if (st == WUI_TK_OK) {
        stream_record_damage(s, box);
    }
    return st;
}

static wui_tk_status stream_add_shadow(
    wui_tk_stream_ref s, wui_tk_rect2f rect, float radius_px, float blur_px, wui_tk_color color) {
    if (wui_tk_rect2f_is_empty(rect) || !(blur_px > 0.0f) || color.a == 0u) {
        return WUI_TK_OK;
    }
    float r = radius_px > 0.0f ? radius_px : 0.0f;
    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_SHADOW);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = rect;
    op->color0 = color;
    op->color1 = color;
    op->corner_radii[0] = r;
    op->corner_radii[1] = r;
    op->corner_radii[2] = r;
    op->corner_radii[3] = r;
    op->stroke_width = blur_px;
    op->corner_mask = WUI_TK_CORNER_ALL;

    wui_tk_instance inst;
    memset(&inst, 0, sizeof(inst));
    inst.x = rect.x;
    inst.y = rect.y;
    inst.width = rect.width;
    inst.height = rect.height;
    inst.uv_max_x = 65535u;
    inst.uv_max_y = 65535u;
    inst.fill_from = color;
    inst.fill_to = color;
    inst.radius_q4 = wui_tk_to_fixed_q4(r);
    inst.border_width_q4 = wui_tk_to_fixed_q4(blur_px);
    inst.transform_slot = clamp_slot_u8(*s.current_xform_slot);
    inst.clip_slot = clamp_slot_u8(*s.current_clip_slot);
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_SHADOW, WUI_TK_CORNER_ALL);
    inst.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);

    wui_tk_status st = stream_push_instance(s, inst);
    if (st == WUI_TK_OK) {
        float extent = (blur_px * 3.0f + 1.0f) * 0.5f;
        stream_record_damage(s, wui_tk_rect2f_inset(rect, -extent));
    }
    return st;
}

static wui_tk_status stream_add_chevron(
    wui_tk_stream_ref s, wui_tk_vec2f center, float size_px, float angle_deg,
    wui_tk_color color, float stroke_width_px) {
    if (!(size_px > 0.0f) || color.a == 0u) {
        return WUI_TK_OK;
    }
    wui_tk_rect2f box = wui_tk_rect2f_make(
        center.x - size_px * 0.5f, center.y - size_px * 0.5f, size_px, size_px);
    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_CHEVRON);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = box;
    op->color0 = color;
    op->color1 = color;
    op->stroke_width = stroke_width_px > 0.0f ? stroke_width_px : 1.6f;
    op->param0 = angle_deg;
    op->param1 = angle_deg;

    int8_t deg2 = quantize_angle_deg2(angle_deg);
    wui_tk_instance inst;
    memset(&inst, 0, sizeof(inst));
    inst.x = box.x;
    inst.y = box.y;
    inst.width = box.width;
    inst.height = box.height;
    inst.uv_max_x = 65535u;
    inst.uv_max_y = 65535u;
    inst.fill_from = color;
    inst.fill_to = color;
    inst.border_width_q4 = wui_tk_to_fixed_q4(op->stroke_width);
    inst.angle_from_deg2 = deg2;
    inst.angle_to_deg2 = deg2;
    inst.transform_slot = clamp_slot_u8(*s.current_xform_slot);
    inst.clip_slot = clamp_slot_u8(*s.current_clip_slot);
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_CHEVRON, WUI_TK_CORNER_NONE);
    inst.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);

    wui_tk_status st = stream_push_instance(s, inst);
    if (st == WUI_TK_OK) {
        stream_record_damage(s, box);
    }
    return st;
}

static wui_tk_status stream_add_spinner(
    wui_tk_stream_ref s, wui_tk_vec2f center, float radius_px,
    float stroke_width_px, wui_tk_color color) {
    if (!(radius_px > 0.0f) || color.a == 0u) {
        return WUI_TK_OK;
    }
    wui_tk_rect2f box = wui_tk_rect2f_make(
        center.x - radius_px, center.y - radius_px, radius_px * 2.0f, radius_px * 2.0f);
    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_SPINNER);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = box;
    op->color0 = color;
    op->color1 = color;
    op->param0 = radius_px;
    op->stroke_width = stroke_width_px > 0.0f ? stroke_width_px : 2.0f;

    wui_tk_instance inst;
    memset(&inst, 0, sizeof(inst));
    inst.x = box.x;
    inst.y = box.y;
    inst.width = box.width;
    inst.height = box.height;
    inst.uv_max_x = 65535u;
    inst.uv_max_y = 65535u;
    inst.fill_from = color;
    inst.fill_to = color;
    inst.radius_q4 = wui_tk_to_fixed_q4(radius_px);
    inst.border_width_q4 = wui_tk_to_fixed_q4(op->stroke_width);
    inst.transform_slot = clamp_slot_u8(*s.current_xform_slot);
    inst.clip_slot = clamp_slot_u8(*s.current_clip_slot);
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_SPINNER, WUI_TK_CORNER_NONE);
    inst.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);

    wui_tk_status st = stream_push_instance(s, inst);
    if (st == WUI_TK_OK) {
        stream_record_damage(s, box);
    }
    return st;
}

static wui_tk_status stream_add_text_run(
    wui_tk_stream_ref s, wui_tk_rect2f bounds, wui_tk_str utf8,
    wui_tk_font_role font_role, float font_size_px, float wrap_width_px, wui_tk_color color) {
    if (wui_tk_str_is_empty(utf8) || color.a == 0u) {
        return WUI_TK_OK;
    }
    if (utf8.len > (size_t)(UINT32_MAX - *s.text_len)) {
        *s.overflow = 1u;
        return WUI_TK_ERR_OVERFLOW;
    }
    uint32_t len32 = (uint32_t)utf8.len;
    if (!WUI_TK_GROW(*s.text_buf, *s.text_cap, *s.text_len + len32)) {
        *s.overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t text_off = *s.text_len;
    memcpy(*s.text_buf + text_off, utf8.data, utf8.len);
    *s.text_len += len32;

    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_TEXT_RUN);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = bounds;
    op->color0 = color;
    op->color1 = color;
    op->data_offset = text_off;
    op->data_count = len32;
    op->font_role = (uint8_t)font_role;
    op->param0 = font_size_px > 0.0f ? font_size_px : 13.0f;
    op->param1 = wrap_width_px > 0.0f ? wrap_width_px : 0.0f;
    if (wrap_width_px > 0.0f) {
        op->flags |= WUI_TK_OP_FLAG_TEXT_WRAP;
    }
    stream_record_damage(s, bounds);
    return WUI_TK_OK;
}

static wui_tk_status stream_add_image(
    wui_tk_stream_ref s, wui_tk_rect2f rect, wui_tk_image_handle image,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter) {
    if (wui_tk_rect2f_is_empty(rect) || tint.a == 0u || wui_tk_image_handle_is_nil(image)) {
        return WUI_TK_OK;
    }

    wui_tk_rect2f norm_uv = wui_tk_rect2f_is_empty(uv)
        ? wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f)
        : uv;

    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_IMAGE);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = rect;
    op->color0 = tint;
    op->color1 = tint;
    *s.scene_flags &= ~WUI_TK_SCENE_FLAG_NO_GPU_IMAGES;
    op->uv = norm_uv;
    op->image = image;
    op->corner_radii[0] = radius_px > 0.0f ? radius_px : 0.0f;
    op->corner_radii[1] = op->corner_radii[0];
    op->corner_radii[2] = op->corner_radii[0];
    op->corner_radii[3] = op->corner_radii[0];
    op->corner_mask = WUI_TK_CORNER_ALL;
    op->flags = (uint16_t)(linear_filter ? WUI_TK_OP_FLAG_IMAGE_LINEAR : 0u);

    wui_tk_instance inst;
    memset(&inst, 0, sizeof(inst));
    inst.x = rect.x;
    inst.y = rect.y;
    inst.width = rect.width;
    inst.height = rect.height;
    inst.uv_min_x = wui_tk_to_unorm16(norm_uv.x);
    inst.uv_min_y = wui_tk_to_unorm16(norm_uv.y);
    inst.uv_max_x = wui_tk_to_unorm16(norm_uv.x + norm_uv.width);
    inst.uv_max_y = wui_tk_to_unorm16(norm_uv.y + norm_uv.height);
    inst.fill_from = tint;
    inst.fill_to = tint;
    inst.border_to = wui_tk_color_from_rgba32_le(image.generation);
    inst.anim_start_ms = image.index;
    inst.radius_q4 = wui_tk_to_fixed_q4(op->corner_radii[0]);
    inst.transform_slot = clamp_slot_u8(*s.current_xform_slot);
    inst.clip_slot = clamp_slot_u8(*s.current_clip_slot);
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(
        linear_filter ? WUI_TK_PRIM_TEXTURED : WUI_TK_PRIM_TEXTURED_NEAREST, WUI_TK_CORNER_ALL);
    inst.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);

    wui_tk_status st = stream_push_instance(s, inst);
    if (st == WUI_TK_OK) {
        stream_record_damage(s, rect);
    }
    return st;
}

static wui_tk_status stream_add_instance(wui_tk_stream_ref s, wui_tk_instance inst) {
    if (!stream_ensure_roots(s)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (inst.clip_slot == 0u) {
        inst.clip_slot = clamp_slot_u8(*s.current_clip_slot);
    }
    if (inst.transform_slot == 0u) {
        inst.transform_slot = clamp_slot_u8(*s.current_xform_slot);
    }
    wui_tk_status st = stream_push_instance(s, inst);
    if (st == WUI_TK_OK) {
        stream_record_damage(s, wui_tk_rect2f_make(inst.x, inst.y, inst.width, inst.height));
    }
    return st;
}

static wui_tk_status stream_add_instances(
    wui_tk_stream_ref s, const wui_tk_instance *instances, uint32_t count) {
    if (count == 0u) {
        return WUI_TK_OK;
    }
    if (!instances) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!stream_ensure_roots(s)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (count > UINT32_MAX - *s.instance_count ||
        !WUI_TK_GROW(*s.instances, *s.instance_cap, *s.instance_count + count)) {
        *s.overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    uint8_t cur_clip = clamp_slot_u8(*s.current_clip_slot);
    uint8_t cur_xform = clamp_slot_u8(*s.current_xform_slot);
    bool has_bounds = false;
    float min_x = 0.0f;
    float min_y = 0.0f;
    float max_x = 0.0f;
    float max_y = 0.0f;
    for (uint32_t i = 0u; i < count; i++) {
        wui_tk_instance inst = instances[i];
        if (inst.clip_slot == 0u) {
            inst.clip_slot = cur_clip;
        }
        if (inst.transform_slot == 0u) {
            inst.transform_slot = cur_xform;
        }
        if (kind_is_textured(inst.kind_and_corners)) {
            (*s.textured_instance_count)++;
        }
        (*s.instances)[(*s.instance_count)++] = inst;
        if (inst.width > 0.0f && inst.height > 0.0f) {
            float x0 = inst.x;
            float y0 = inst.y;
            float x1 = inst.x + inst.width;
            float y1 = inst.y + inst.height;
            if (!has_bounds) {
                min_x = x0;
                min_y = y0;
                max_x = x1;
                max_y = y1;
                has_bounds = true;
            } else {
                if (x0 < min_x) min_x = x0;
                if (y0 < min_y) min_y = y0;
                if (x1 > max_x) max_x = x1;
                if (y1 > max_y) max_y = y1;
            }
        }
    }
    if (has_bounds) {
        stream_record_damage(s, wui_tk_rect2f_from_minmax(min_x, min_y, max_x, max_y));
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_scene_reset(wui_tk_scene *scene, wui_tk_rect2f viewport) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    scene->viewport = viewport;
    scene->scope_count = 0u;
    scene->scope_depth = 0u;
    scene->scope_origin = wui_tk_vec2i_make(0, 0);
    scene->cpu_image_count = 0u;
    scene->pixel_clip_depth = 0u;
    scene->text_run_count = 0u;
    scene->op_key_count = 0u;
    return stream_reset(stream_from_scene(scene));
}

void wui_tk_scene_destroy(wui_tk_scene *scene) {
    if (!scene) {
        return;
    }
    stream_destroy(stream_from_scene(scene));
    free(scene->glyph_audits);
    free(scene->scopes);
    free(scene->scope_stack);
    free(scene->cpu_images);
    free(scene->pixel_clips);
    free(scene->text_runs);
    free(scene->op_keys);
    memset(scene, 0, sizeof(*scene));
}

bool wui_tk_scene_is_valid(const wui_tk_scene *scene) {
    return scene != NULL && scene->overflow == 0u &&
           scene->clip_depth == 0u && scene->xform_depth == 0u &&
           scene->pixel_clip_depth == 0u && scene->scope_depth <= 1u;
}

wui_tk_status wui_tk_slice_reset(wui_tk_slice *slice, wui_tk_rect2f bounds) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    slice->bounds = bounds;
    slice->dirty = 1u;
    slice->glyph_audit_count = 0u;
    return stream_reset(stream_from_slice(slice));
}

void wui_tk_slice_destroy(wui_tk_slice *slice) {
    if (!slice) {
        return;
    }
    stream_destroy(stream_from_slice(slice));
    free(slice->glyph_audits);
    memset(slice, 0, sizeof(*slice));
}

bool wui_tk_slice_is_valid(const wui_tk_slice *slice) {
    return slice != NULL && slice->overflow == 0u &&
           slice->clip_depth == 0u && slice->xform_depth == 0u;
}

wui_tk_status wui_tk_scene_push_clip(wui_tk_scene *scene, wui_tk_rect2f clip, bool intersect_current) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_push_clip(stream_from_scene(scene), clip, intersect_current);
}

wui_tk_status wui_tk_scene_pop_clip(wui_tk_scene *scene) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_pop_clip(stream_from_scene(scene));
}

wui_tk_status wui_tk_scene_push_xform(wui_tk_scene *scene, wui_tk_xform xf, bool compose_current) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_push_xform(stream_from_scene(scene), xf, compose_current);
}

wui_tk_status wui_tk_scene_pop_xform(wui_tk_scene *scene) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_pop_xform(stream_from_scene(scene));
}

wui_tk_status wui_tk_slice_push_clip(wui_tk_slice *slice, wui_tk_rect2f clip, bool intersect_current) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_push_clip(stream_from_slice(slice), clip, intersect_current);
}

wui_tk_status wui_tk_slice_pop_clip(wui_tk_slice *slice) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_pop_clip(stream_from_slice(slice));
}

wui_tk_status wui_tk_slice_push_xform(wui_tk_slice *slice, wui_tk_xform xf, bool compose_current) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_push_xform(stream_from_slice(slice), xf, compose_current);
}

wui_tk_status wui_tk_slice_pop_xform(wui_tk_slice *slice) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_pop_xform(stream_from_slice(slice));
}

wui_tk_status wui_tk_slice_commit(wui_tk_scene *dst, const wui_tk_slice *slice) {
    return wui_tk_slice_commit_translated(
        dst, slice, wui_tk_vec2f_make(0.0f, 0.0f), wui_tk_rect2f_make(0.0f, 0.0f, 0.0f, 0.0f));
}

static uint32_t remap_slot(uint32_t local_slot, uint32_t root_slot, uint32_t remap_base, uint32_t local_count) {
    if (local_slot == 0u || local_count <= 1u) {
        return root_slot;
    }
    if (local_slot >= local_count) {
        return root_slot;
    }
    return remap_base + (local_slot - 1u);
}

wui_tk_status wui_tk_slice_commit_translated(
    wui_tk_scene *dst,
    const wui_tk_slice *slice,
    wui_tk_vec2f offset,
    wui_tk_rect2f clip_bounds) {
    if (!dst || !slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (slice->overflow) {
        dst->overflow = 1u;
        return WUI_TK_ERR_OVERFLOW;
    }
    if (slice->op_count == 0u && slice->instance_count == 0u) {
        return WUI_TK_OK;
    }
    wui_tk_stream_ref ds = stream_from_scene(dst);
    if (!stream_ensure_roots(ds)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    /* 1. Establish destination root clip slot for this slice commit. */
    uint32_t dst_clip_root = dst->current_clip_slot;
    if (!wui_tk_rect2f_is_empty(clip_bounds)) {
        if (dst->clip_count == UINT32_MAX ||
            !WUI_TK_GROW(dst->clips, dst->clip_cap, dst->clip_count + 1u)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        wui_tk_clip_rect c = wui_tk_clip_rect_from_rect2f(clip_bounds);
        if (dst->current_clip_slot < dst->clip_count) {
            c = wui_tk_clip_rect_intersect(c, dst->clips[dst->current_clip_slot]);
        }
        dst_clip_root = dst->clip_count++;
        dst->clips[dst_clip_root] = c;
    }

    uint32_t extra_clips = slice->clip_count > 1u ? (slice->clip_count - 1u) : 0u;
    uint32_t clip_remap_base = dst->clip_count;
    if (extra_clips > 0u) {
        if (extra_clips > UINT32_MAX - dst->clip_count ||
            !WUI_TK_GROW(dst->clips, dst->clip_cap, dst->clip_count + extra_clips)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        wui_tk_clip_rect root_clip = dst->clips[dst_clip_root];
        for (uint32_t i = 1u; i < slice->clip_count; i++) {
            wui_tk_clip_rect sc = slice->clips[i];
            sc.min_x += offset.x;
            sc.max_x += offset.x;
            sc.min_y += offset.y;
            sc.max_y += offset.y;
            dst->clips[dst->clip_count++] = wui_tk_clip_rect_intersect(sc, root_clip);
        }
    }

    /* 2. Establish destination root transform slot carrying translation offset. */
    wui_tk_xform dst_active_xf = (dst->current_xform_slot < dst->xform_count)
        ? dst->xforms[dst->current_xform_slot]
        : wui_tk_xform_identity();
    wui_tk_xform root_xf = wui_tk_xform_compose(
        dst_active_xf, wui_tk_xform_translate(offset.x, offset.y));

    uint32_t dst_xform_root = dst->current_xform_slot;
    if (offset.x != 0.0f || offset.y != 0.0f) {
        if (dst->xform_count == UINT32_MAX ||
            !WUI_TK_GROW(dst->xforms, dst->xform_cap, dst->xform_count + 1u)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        dst_xform_root = dst->xform_count++;
        dst->xforms[dst_xform_root] = root_xf;
    }

    uint32_t extra_xforms = slice->xform_count > 1u ? (slice->xform_count - 1u) : 0u;
    uint32_t xform_remap_base = dst->xform_count;
    if (extra_xforms > 0u) {
        if (extra_xforms > UINT32_MAX - dst->xform_count ||
            !WUI_TK_GROW(dst->xforms, dst->xform_cap, dst->xform_count + extra_xforms)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        for (uint32_t i = 1u; i < slice->xform_count; i++) {
            dst->xforms[dst->xform_count++] =
                wui_tk_xform_compose(root_xf, slice->xforms[i]);
        }
    }

    /* 3. Copy sidecar buffers (text and points) and track rebase offsets. */
    uint32_t text_base = dst->text_len;
    if (slice->text_len > 0u) {
        if (slice->text_len > UINT32_MAX - dst->text_len ||
            !WUI_TK_GROW(dst->text_buf, dst->text_cap, dst->text_len + slice->text_len)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        memcpy(dst->text_buf + text_base, slice->text_buf, slice->text_len);
        dst->text_len += slice->text_len;
    }

    uint32_t point_base = dst->point_count;
    if (slice->point_count > 0u) {
        if (slice->point_count > UINT32_MAX - dst->point_count ||
            !WUI_TK_GROW(dst->points, dst->point_cap, dst->point_count + slice->point_count)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        memcpy(dst->points + point_base, slice->points,
               (size_t)slice->point_count * sizeof(*dst->points));
        dst->point_count += slice->point_count;
    }

    /* 4. Append logical ops and rebase slot indices + sidecar offsets. */
    if (slice->op_count > 0u) {
        if (slice->op_count > UINT32_MAX - dst->op_count ||
            !WUI_TK_GROW(dst->ops, dst->op_cap, dst->op_count + slice->op_count)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        if (!(slice->scene_flags & WUI_TK_SCENE_FLAG_NO_GPU_IMAGES)) {
            dst->scene_flags &= ~WUI_TK_SCENE_FLAG_NO_GPU_IMAGES;
        }
        if (slice->clip_count <= 1u && slice->xform_count <= 1u &&
            dst_clip_root == 0u && dst_xform_root == 0u &&
            text_base == 0u && point_base == 0u) {
            memcpy(dst->ops + dst->op_count, slice->ops,
                   (size_t)slice->op_count * sizeof(*dst->ops));
            dst->op_count += slice->op_count;
        } else {
            for (uint32_t i = 0u; i < slice->op_count; i++) {
                wui_tk_scene_op op = slice->ops[i];
                op.clip_slot = clamp_slot_u16(
                    remap_slot(op.clip_slot, dst_clip_root, clip_remap_base, slice->clip_count));
                op.xform_slot = clamp_slot_u16(
                    remap_slot(op.xform_slot, dst_xform_root, xform_remap_base, slice->xform_count));
                if (op.kind == WUI_TK_OP_TEXT_RUN) {
                    op.data_offset += text_base;
                } else if (op.kind == WUI_TK_OP_PATH) {
                    op.data_offset += point_base;
                }
                dst->ops[dst->op_count++] = op;
            }
        }
    }

    /* 5. Append GPU instances with O(1) slot rebasing (zero coordinate rewrites). */
    if (slice->instance_count > 0u) {
        if (slice->instance_count > UINT32_MAX - dst->instance_count ||
            !WUI_TK_GROW(dst->instances, dst->instance_cap, dst->instance_count + slice->instance_count)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        if (slice->clip_count <= 1u && slice->xform_count <= 1u &&
            dst_clip_root == 0u && dst_xform_root == 0u) {
            memcpy(dst->instances + dst->instance_count, slice->instances,
                   (size_t)slice->instance_count * sizeof(*dst->instances));
            dst->instance_count += slice->instance_count;
        } else {
            for (uint32_t i = 0u; i < slice->instance_count; i++) {
                wui_tk_instance inst = slice->instances[i];
                inst.clip_slot = clamp_slot_u8(
                    remap_slot(inst.clip_slot, dst_clip_root, clip_remap_base, slice->clip_count));
                inst.transform_slot = clamp_slot_u8(
                    remap_slot(inst.transform_slot, dst_xform_root, xform_remap_base, slice->xform_count));
                dst->instances[dst->instance_count++] = inst;
            }
        }
        if ((slice->scene_flags & WUI_TK_SCENE_FLAG_TEX_COUNT_VALID) != 0u) {
            dst->textured_instance_count += slice->textured_instance_count;
        } else {
            for (uint32_t i = 0u; i < slice->instance_count; i++) {
                if (kind_is_textured(slice->instances[i].kind_and_corners)) {
                    dst->textured_instance_count++;
                }
            }
        }
    }

    /* 6. Propagate translated damage bounds to dst. */
    if (wui_tk_damage_is_all(&slice->damage)) {
        wui_tk_damage_add_all(&dst->damage);
    } else {
        wui_tk_vec2i idelta = wui_tk_vec2i_make(round_i32(offset.x), round_i32(offset.y));
        bool has_clip_box = !wui_tk_rect2f_is_empty(clip_bounds);
        wui_tk_rect2i clip_i = wui_tk_rect2i_make(0, 0, 0, 0);
        if (has_clip_box) {
            int32_t cx0 = floor_i32(clip_bounds.x);
            int32_t cy0 = floor_i32(clip_bounds.y);
            int32_t cx1 = ceil_i32(clip_bounds.x + clip_bounds.width);
            int32_t cy1 = ceil_i32(clip_bounds.y + clip_bounds.height);
            clip_i = wui_tk_rect2i_make(cx0, cy0, wui_tk_sat_i32((int64_t)cx1 - cx0),
                                        wui_tk_sat_i32((int64_t)cy1 - cy0));
        }
        for (int32_t i = 0; i < slice->damage.count; i++) {
            wui_tk_rect2i dr = wui_tk_rect2i_translate(slice->damage.rects[i], idelta);
            if (has_clip_box) {
                dr = wui_tk_rect2i_intersect(dr, clip_i);
            }
            wui_tk_damage_add(&dst->damage, dr);
        }
    }

    return WUI_TK_OK;
}

wui_tk_status wui_tk_scene_add_rect(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_color fill,
    float radius_px, wui_tk_color border, float border_width_px, uint8_t corner_mask) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    float radii[4] = {
        (corner_mask & WUI_TK_CORNER_TOP_LEFT) ? radius_px : 0.0f,
        (corner_mask & WUI_TK_CORNER_TOP_RIGHT) ? radius_px : 0.0f,
        (corner_mask & WUI_TK_CORNER_BOTTOM_RIGHT) ? radius_px : 0.0f,
        (corner_mask & WUI_TK_CORNER_BOTTOM_LEFT) ? radius_px : 0.0f
    };
    return stream_add_rect_impl(
        stream_from_scene(scene), rect, fill, radii, corner_mask, border, border_width_px);
}

wui_tk_status wui_tk_scene_add_rounded_rect_radii(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_color fill,
    const float radii_px[4], wui_tk_color border, float border_width_px) {
    if (!scene || !radii_px) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint8_t mask = (uint8_t)(
        ((radii_px[0] > 0.0f) ? WUI_TK_CORNER_TOP_LEFT : 0u) |
        ((radii_px[1] > 0.0f) ? WUI_TK_CORNER_TOP_RIGHT : 0u) |
        ((radii_px[2] > 0.0f) ? WUI_TK_CORNER_BOTTOM_RIGHT : 0u) |
        ((radii_px[3] > 0.0f) ? WUI_TK_CORNER_BOTTOM_LEFT : 0u));
    return stream_add_rect_impl(
        stream_from_scene(scene), rect, fill, radii_px, mask, border, border_width_px);
}

wui_tk_status wui_tk_scene_add_circle(
    wui_tk_scene *scene, wui_tk_vec2f center, float radius_px, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_circle(stream_from_scene(scene), center, radius_px, color);
}

wui_tk_status wui_tk_scene_add_shadow(
    wui_tk_scene *scene, wui_tk_rect2f rect, float radius_px, float blur_px, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_shadow(stream_from_scene(scene), rect, radius_px, blur_px, color);
}

wui_tk_status wui_tk_scene_add_chevron(
    wui_tk_scene *scene, wui_tk_vec2f center, float size_px, float angle_deg,
    wui_tk_color color, float stroke_width_px) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_chevron(
        stream_from_scene(scene), center, size_px, angle_deg, color, stroke_width_px);
}

wui_tk_status wui_tk_scene_add_spinner(
    wui_tk_scene *scene, wui_tk_vec2f center, float radius_px, float stroke_width_px, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_spinner(stream_from_scene(scene), center, radius_px, stroke_width_px, color);
}

wui_tk_status wui_tk_scene_add_text_run(
    wui_tk_scene *scene, wui_tk_rect2f bounds, wui_tk_str utf8,
    wui_tk_font_role font_role, float font_size_px, float wrap_width_px, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_text_run(
        stream_from_scene(scene), bounds, utf8, font_role, font_size_px, wrap_width_px, color);
}

wui_tk_status wui_tk_scene_add_image(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_image_handle image,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_image(stream_from_scene(scene), rect, image, uv, tint, radius_px, linear_filter);
}

wui_tk_status wui_tk_scene_add_instance(wui_tk_scene *scene, wui_tk_instance inst) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_instance(stream_from_scene(scene), inst);
}

wui_tk_status wui_tk_scene_add_instances(
    wui_tk_scene *scene, const wui_tk_instance *instances, uint32_t count) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_instances(stream_from_scene(scene), instances, count);
}

wui_tk_status wui_tk_slice_add_rect(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_color fill,
    float radius_px, wui_tk_color border, float border_width_px, uint8_t corner_mask) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    float radii[4] = {
        (corner_mask & WUI_TK_CORNER_TOP_LEFT) ? radius_px : 0.0f,
        (corner_mask & WUI_TK_CORNER_TOP_RIGHT) ? radius_px : 0.0f,
        (corner_mask & WUI_TK_CORNER_BOTTOM_RIGHT) ? radius_px : 0.0f,
        (corner_mask & WUI_TK_CORNER_BOTTOM_LEFT) ? radius_px : 0.0f
    };
    return stream_add_rect_impl(
        stream_from_slice(slice), rect, fill, radii, corner_mask, border, border_width_px);
}

wui_tk_status wui_tk_slice_add_rounded_rect_radii(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_color fill,
    const float radii_px[4], wui_tk_color border, float border_width_px) {
    if (!slice || !radii_px) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint8_t mask = (uint8_t)(
        ((radii_px[0] > 0.0f) ? WUI_TK_CORNER_TOP_LEFT : 0u) |
        ((radii_px[1] > 0.0f) ? WUI_TK_CORNER_TOP_RIGHT : 0u) |
        ((radii_px[2] > 0.0f) ? WUI_TK_CORNER_BOTTOM_RIGHT : 0u) |
        ((radii_px[3] > 0.0f) ? WUI_TK_CORNER_BOTTOM_LEFT : 0u));
    return stream_add_rect_impl(
        stream_from_slice(slice), rect, fill, radii_px, mask, border, border_width_px);
}

wui_tk_status wui_tk_slice_add_circle(
    wui_tk_slice *slice, wui_tk_vec2f center, float radius_px, wui_tk_color color) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_circle(stream_from_slice(slice), center, radius_px, color);
}

wui_tk_status wui_tk_slice_add_shadow(
    wui_tk_slice *slice, wui_tk_rect2f rect, float radius_px, float blur_px, wui_tk_color color) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_shadow(stream_from_slice(slice), rect, radius_px, blur_px, color);
}

wui_tk_status wui_tk_slice_add_chevron(
    wui_tk_slice *slice, wui_tk_vec2f center, float size_px, float angle_deg,
    wui_tk_color color, float stroke_width_px) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_chevron(
        stream_from_slice(slice), center, size_px, angle_deg, color, stroke_width_px);
}

wui_tk_status wui_tk_slice_add_spinner(
    wui_tk_slice *slice, wui_tk_vec2f center, float radius_px, float stroke_width_px, wui_tk_color color) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_spinner(stream_from_slice(slice), center, radius_px, stroke_width_px, color);
}

wui_tk_status wui_tk_slice_add_text_run(
    wui_tk_slice *slice, wui_tk_rect2f bounds, wui_tk_str utf8,
    wui_tk_font_role font_role, float font_size_px, float wrap_width_px, wui_tk_color color) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_text_run(
        stream_from_slice(slice), bounds, utf8, font_role, font_size_px, wrap_width_px, color);
}

wui_tk_status wui_tk_slice_add_image(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_image_handle image,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_image(stream_from_slice(slice), rect, image, uv, tint, radius_px, linear_filter);
}

wui_tk_status wui_tk_slice_add_instance(wui_tk_slice *slice, wui_tk_instance inst) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_instance(stream_from_slice(slice), inst);
}

wui_tk_status wui_tk_slice_add_instances(
    wui_tk_slice *slice, const wui_tk_instance *instances, uint32_t count) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_instances(stream_from_slice(slice), instances, count);
}

wui_tk_status wui_tk_slice_add_glyph_audit(
    wui_tk_slice *slice,
    wui_tk_slice_glyph_audit entry) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (slice->glyph_audit_count == UINT32_MAX ||
        !WUI_TK_GROW(slice->glyph_audits, slice->glyph_audit_cap, slice->glyph_audit_count + 1u)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    slice->glyph_audits[slice->glyph_audit_count++] = entry;
    return WUI_TK_OK;
}

static wui_tk_str lookup_op_text(const char *text_buf, uint32_t text_len, const wui_tk_scene_op *op) {
    if (!text_buf || !op ||
        (op->kind != WUI_TK_OP_TEXT_RUN && op->kind != WUI_TK_OP_GRID_TEXT) ||
        op->data_offset > text_len || op->data_count > text_len - op->data_offset) {
        return wui_tk_str_from(NULL, 0);
    }
    return wui_tk_str_from(text_buf + op->data_offset, op->data_count);
}

wui_tk_str wui_tk_scene_op_text(const wui_tk_scene *scene, const wui_tk_scene_op *op) {
    if (!scene) {
        return wui_tk_str_from(NULL, 0);
    }
    if (wui_tk_scene_op_is_text_run_px(op)) {
        wui_tk_scene_text_run_info info;
        return wui_tk_scene_text_run_get(scene, op, &info) ? info.text : wui_tk_str_from(NULL, 0);
    }
    return lookup_op_text(scene->text_buf, scene->text_len, op);
}

wui_tk_str wui_tk_slice_op_text(const wui_tk_slice *slice, const wui_tk_scene_op *op) {
    if (!slice) {
        return wui_tk_str_from(NULL, 0);
    }
    return lookup_op_text(slice->text_buf, slice->text_len, op);
}

/* ---- Pixel-space scene builders, scopes, hashing, and queries ---- */

static wui_tk_rect2f px_rect2i_to_rect2f(wui_tk_rect2i r) {
    return wui_tk_rect2f_make((float)r.x, (float)r.y, (float)r.width, (float)r.height);
}

static wui_tk_rect2i px_rect2f_to_rect2i_enclosing(wui_tk_rect2f r) {
    if (wui_tk_rect2f_is_empty(r)) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    int32_t x0 = floor_i32(r.x);
    int32_t y0 = floor_i32(r.y);
    int32_t x1 = ceil_i32(r.x + r.width);
    int32_t y1 = ceil_i32(r.y + r.height);
    return wui_tk_rect2i_make(x0, y0, wui_tk_sat_i32((int64_t)x1 - x0), wui_tk_sat_i32((int64_t)y1 - y0));
}

static inline uint64_t px_hash_u64(uint64_t h, uint64_t v) {
    h = (h ^ v) * WUI_TK_FNV1A64_PRIME;
    return h ^ (h >> 33);
}

static inline uint64_t px_hash_bytes(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    while (n >= 8u) {
        uint64_t v;
        memcpy(&v, b, sizeof(v));
        h = px_hash_u64(h, v);
        b += 8u;
        n -= 8u;
    }
    if (n >= 4u) {
        uint32_t v;
        memcpy(&v, b, sizeof(v));
        h = px_hash_u64(h, (uint64_t)v);
        b += 4u;
        n -= 4u;
    }
    while (n > 0u) {
        h = (h ^ (uint64_t)*b++) * WUI_TK_FNV1A64_PRIME;
        n--;
    }
    return h;
}

static int32_t px_scope_innermost(const wui_tk_scene *s) {
    return s->scope_depth > 0u ? s->scope_stack[s->scope_depth - 1u].scope : -1;
}

static bool px_scope_push(wui_tk_scene *s, uint64_t key, const void *owner, wui_tk_vec2i origin) {
    if (s->scope_depth == UINT32_MAX || s->scope_count >= (uint32_t)INT32_MAX ||
        !WUI_TK_GROW(s->scope_stack, s->scope_stack_cap, s->scope_depth + 1u) ||
        !WUI_TK_GROW(s->scopes, s->scope_cap, s->scope_count + 1u)) {
        s->overflow = 1u;
        return false;
    }
    int32_t parent = px_scope_innermost(s);
    int32_t idx = (int32_t)s->scope_count++;
    int32_t ordinal = parent >= 0 ? s->scopes[parent].children++ : 0;
    wui_tk_scene_scope sc;
    memset(&sc, 0, sizeof(sc));
    sc.key = key;
    sc.hash = px_hash_bytes(WUI_TK_FNV1A64_BASIS, &ordinal, sizeof(ordinal));
    sc.owner = owner;
    sc.depth = (int32_t)s->scope_depth;
    sc.first_op = (int32_t)s->op_count;
    sc.end_op = (int32_t)s->op_count;
    s->scopes[idx] = sc;

    wui_tk_scene_frame frame;
    frame.scope = idx;
    frame.clip_base = s->pixel_clip_depth;
    frame.origin = s->scope_origin;
    frame.last_key = -1;
    s->scope_stack[s->scope_depth++] = frame;
    s->scope_origin = origin;
    return true;
}

static wui_tk_scene_scope *px_scope_current(wui_tk_scene *s) {
    if (s->scope_depth == 0u && !px_scope_push(s, 0u, NULL, s->scope_origin)) {
        return NULL;
    }
    int32_t idx = px_scope_innermost(s);
    return idx >= 0 ? &s->scopes[idx] : NULL;
}

static wui_tk_status px_scope_begin(
    wui_tk_scene *s, uint64_t key, const void *owner, wui_tk_vec2i origin) {
    if (!s) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (s->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (!px_scope_current(s)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (!px_scope_push(s, key, owner, origin)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    return WUI_TK_OK;
}

wui_tk_status wui_tk_scene_begin_node(
    wui_tk_scene *scene, const void *owner, wui_tk_vec2i origin) {
    return px_scope_begin(scene, (uint64_t)(uintptr_t)owner, owner, origin);
}

wui_tk_status wui_tk_scene_begin_part(wui_tk_scene *scene, uint64_t id) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    wui_tk_scene_scope *cur = px_scope_current(scene);
    if (!cur) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    uint64_t key = wui_tk_mix64(cur->key ^ wui_tk_mix64(id + 1u));
    return px_scope_begin(scene, key, NULL, scene->scope_origin);
}

wui_tk_status wui_tk_scene_end_scope(wui_tk_scene *scene) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->scope_depth <= 1u) {
        scene->overflow = 1u;
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_scene_frame f = scene->scope_stack[--scene->scope_depth];
    scene->scope_origin = f.origin;
    scene->scopes[f.scope].end_op = (int32_t)scene->op_count;
    if (scene->pixel_clip_depth != f.clip_base) {
        scene->overflow = 1u;
        return WUI_TK_ERR_INVALID_ARG;
    }
    return WUI_TK_OK;
}

static wui_tk_scene_op *px_alloc_op(
    wui_tk_scene *s, wui_tk_scene_op_kind kind, wui_tk_rect2i local) {
    if (!s || s->overflow || s->op_count == UINT32_MAX ||
        !WUI_TK_GROW(s->ops, s->op_cap, s->op_count + 1u)) {
        if (s) {
            s->overflow = 1u;
        }
        return NULL;
    }
    wui_tk_scene_op *op = &s->ops[s->op_count];
    memset(op, 0, sizeof(*op));
    op->kind = (uint8_t)kind;
    op->blend = (uint8_t)WUI_TK_BLEND_PREMUL;
    op->flags = WUI_TK_OP_FLAG_PIXEL_COORDS;
    op->bounds_px = wui_tk_rect2i_translate(local, s->scope_origin);
    op->bounds = px_rect2i_to_rect2f(op->bounds_px);
    return op;
}

static wui_tk_rect2i px_op_ink(const wui_tk_scene *s, const wui_tk_scene_op *op) {
    switch (op->kind) {
    case WUI_TK_OP_NONE:
    case WUI_TK_OP_PUSH_CLIP:
    case WUI_TK_OP_POP_CLIP:
    case WUI_TK_OP_PUSH_XFORM:
    case WUI_TK_OP_POP_XFORM:
        return wui_tk_rect2i_make(0, 0, 0, 0);
    case WUI_TK_OP_GRID_TEXT:
        return wui_tk_scene_grid_text_ink(s, op);
    case WUI_TK_OP_TEXT_RUN:
        if (op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS) {
            return wui_tk_scene_text_run_ink(op);
        }
        return px_rect2f_to_rect2i_enclosing(op->bounds);
    default:
        return (op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)
            ? op->bounds_px
            : px_rect2f_to_rect2i_enclosing(op->bounds);
    }
}

/* Returns the record of the pixel-space text run op, or NULL when op is not one or its
 * record or text lies outside scene. */
static const struct wui_tk_scene_text_run *px_text_run_record(
    const wui_tk_scene *s, const wui_tk_scene_op *op) {
    if (!s || !wui_tk_scene_op_is_text_run_px(op) || op->data_offset >= s->text_run_count) {
        return NULL;
    }
    const struct wui_tk_scene_text_run *r = &s->text_runs[op->data_offset];
    if (r->text_offset > s->text_len || op->data_count > s->text_len - r->text_offset ||
        r->family_offset > s->text_len || r->family_len > s->text_len - r->family_offset) {
        return NULL;
    }
    return r;
}

static uint64_t px_hash_op(uint64_t h, const wui_tk_scene *s, const wui_tk_scene_op *op) {
    uint64_t hdr = (uint64_t)op->kind |
                   ((uint64_t)op->opacity << 8) |
                   ((uint64_t)op->blend << 16) |
                   ((uint64_t)op->flags << 24);
    h = px_hash_u64(h, hdr);
    h = px_hash_bytes(h, &op->bounds_px, sizeof(op->bounds_px));
    h = px_hash_bytes(h, &op->color0, sizeof(op->color0));
    h = px_hash_bytes(h, op->corner_radii, sizeof(op->corner_radii));
    if (op->kind == WUI_TK_OP_SHADOW || (op->kind == WUI_TK_OP_RECT && op->stroke_width > 0.0f)) {
        h = px_hash_bytes(h, &op->stroke_width, sizeof(op->stroke_width));
    }
    if (op->kind == WUI_TK_OP_CIRCLE) {
        h = px_hash_bytes(h, &op->param0, sizeof(op->param0));
    }
    if (op->kind == WUI_TK_OP_WAVY_UNDERLINE) {
        h = px_hash_bytes(h, &op->wave, sizeof(op->wave));
    }
    if (op->kind == WUI_TK_OP_IMAGE) {
        if (op->flags & WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS) {
            const wui_tk_image_ref *img = wui_tk_scene_op_cpu_image(s, op);
            h = px_hash_bytes(h, &op->uv_px, sizeof(op->uv_px));
            if (img) {
                h = px_hash_u64(h, (uint64_t)(uintptr_t)img->pixels);
                h = px_hash_bytes(h, &img->size, sizeof(img->size));
                h = px_hash_u64(h, img->gen);
            }
        } else {
            h = px_hash_u64(h, ((uint64_t)op->image.index << 32) | (uint64_t)op->image.generation);
            h = px_hash_bytes(h, &op->uv, sizeof(op->uv));
        }
    }
    if ((op->flags & WUI_TK_OP_FLAG_RECT_F) ||
        op->kind == WUI_TK_OP_PATH ||
        op->kind == WUI_TK_OP_LINEAR_GRADIENT ||
        op->kind == WUI_TK_OP_RADIAL_GRADIENT) {
        h = px_hash_bytes(h, &op->bounds, sizeof(op->bounds));
        h = px_hash_bytes(h, &op->color1, sizeof(op->color1));
        const float params[5] = {
            op->stroke_width, op->param0, op->param1, op->param2, op->param3,
        };
        h = px_hash_bytes(h, params, sizeof(params));
        h = px_hash_u64(h, (uint64_t)op->data_count);
        if (op->xform_slot > 0u && op->xform_slot < s->xform_count) {
            h = px_hash_bytes(h, &s->xforms[op->xform_slot], sizeof(s->xforms[op->xform_slot]));
        }
        if (op->kind == WUI_TK_OP_PATH && op->data_count > 0u && s->points &&
            op->data_offset <= s->point_count &&
            op->data_count <= s->point_count - op->data_offset) {
            h = px_hash_bytes(h, s->points + op->data_offset,
                              (size_t)op->data_count * sizeof(*s->points));
        }
    }
    if (op->kind == WUI_TK_OP_GRID_SLOT) {
        h = px_hash_u64(h, (uint64_t)op->data_offset);
    }
    if (op->kind == WUI_TK_OP_GRID_TEXT) {
        uint64_t gt0 = (uint64_t)(uint32_t)op->grid_text.advance |
                       ((uint64_t)(uint32_t)op->grid_text.cell_h << 32);
        uint64_t gt1 = (uint64_t)op->grid_text.flags |
                       ((uint64_t)op->data_count << 16);
        h = px_hash_u64(h, gt0);
        h = px_hash_u64(h, gt1);
        if (op->data_count > 0u && s->text_buf &&
            op->data_offset <= s->text_len && op->data_count <= s->text_len - op->data_offset) {
            h = px_hash_bytes(h, s->text_buf + op->data_offset, op->data_count);
        }
    }
    return h;
}

/* Link a contiguous group after the scope's previous operation. Child scopes
 * can occupy the intervening keys. */
static inline void px_link_keys(wui_tk_scene *s, wui_tk_scene_scope *sc, int32_t first) {
    wui_tk_scene_frame *frame = &s->scope_stack[s->scope_depth - 1u];
    if (sc->key_count) {
        s->op_keys[frame->last_key].next = first;
    } else {
        sc->first_key = first;
    }
    int32_t end = (int32_t)s->op_key_count;
    frame->last_key = end - 1;
    s->op_keys[end - 1].next = -1;
    sc->key_count += end - first;
    sc->end_op = (int32_t)s->op_count;
    s->scopes[0].end_op = sc->end_op;
    s->scene_flags |= WUI_TK_SCENE_FLAG_HAS_PIXEL_OPS | WUI_TK_SCENE_FLAG_PIXEL_OPS_KNOWN;
}

static wui_tk_status px_commit_op(wui_tk_scene *s, wui_tk_scene_op *op) {
    wui_tk_scene_scope *sc = px_scope_current(s);
    if (!sc || s->op_key_count >= (uint32_t)INT32_MAX ||
        !WUI_TK_GROW(s->op_keys, s->op_key_cap, s->op_key_count + 1u)) {
        s->overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    s->op_count++;
    wui_tk_rect2i ink = px_op_ink(s, op);
    uint64_t h = WUI_TK_FNV1A64_BASIS;
    if (s->pixel_clip_depth > 0u) {
        const struct wui_tk_scene_pixel_clip *clip = &s->pixel_clips[s->pixel_clip_depth - 1u];
        h = clip->hash;
        ink = wui_tk_rect2i_intersect(ink, clip->bounds);
    }
    h = px_hash_op(h, s, op);
    if (op->kind == WUI_TK_OP_PUSH_CLIP) {
        /* Descendants inherit the complete shape, including rounded corners
         * that the rectangular intersection alone cannot describe. */
        struct wui_tk_scene_pixel_clip *clip = &s->pixel_clips[s->pixel_clip_depth];
        clip->hash = h;
        clip->bounds = op->bounds_px;
        if (s->pixel_clip_depth) {
            clip->bounds = wui_tk_rect2i_intersect(clip->bounds, clip[-1].bounds);
        }
        ++s->pixel_clip_depth;
    }
    h = px_hash_u64(h, (uint64_t)sc->children);
    sc->hash = px_hash_u64(sc->hash, h);
    sc->ink = wui_tk_rect2i_union(sc->ink, ink);
    int32_t key = (int32_t)s->op_key_count++;
    s->op_keys[key] = (wui_tk_scene_op_key){ .hash = h, .ink = ink, .next = -1 };
    px_link_keys(s, sc, key);
    wui_tk_damage_add(&s->damage, ink);
    return WUI_TK_OK;
}

static bool px_copy_array(void *dst_ptr, uint32_t *dst_cap, const void *src, uint32_t count, size_t elem) {
    if (count == 0u) {
        return true;
    }
    if (!src || !wui_tk_grow(dst_ptr, dst_cap, count, elem)) {
        return false;
    }
    void *dst_buf = NULL;
    memcpy(&dst_buf, dst_ptr, sizeof(dst_buf));
    memcpy(dst_buf, src, (size_t)count * elem);
    return true;
}

wui_tk_status wui_tk_scene_copy(wui_tk_scene *dst, const wui_tk_scene *src) {
    if (!dst || !src) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (dst == src) {
        return WUI_TK_OK;
    }
    dst->viewport = src->viewport;
    dst->op_count = 0u;
    dst->instance_count = 0u;
    dst->glyph_audit_count = 0u;
    dst->clip_count = 0u;
    dst->xform_count = 0u;
    dst->point_count = 0u;
    dst->text_len = 0u;
    dst->clip_depth = 0u;
    dst->xform_depth = 0u;
    dst->current_clip_slot = 0u;
    dst->current_xform_slot = 0u;
    dst->scope_count = 0u;
    dst->scope_depth = 0u;
    dst->scope_origin = wui_tk_vec2i_make(0, 0);
    dst->cpu_image_count = 0u;
    dst->pixel_clip_depth = 0u;
    dst->text_run_count = 0u;
    dst->op_key_count = 0u;
    dst->textured_instance_count = 0u;
    dst->scene_flags = 0u;
    dst->overflow = 0u;
    wui_tk_damage_reset(&dst->damage);

    if (!px_copy_array(&dst->ops, &dst->op_cap, src->ops, src->op_count, sizeof(*src->ops)) ||
        !px_copy_array(&dst->instances, &dst->instance_cap, src->instances, src->instance_count, sizeof(*src->instances)) ||
        !px_copy_array(&dst->glyph_audits, &dst->glyph_audit_cap, src->glyph_audits, src->glyph_audit_count, sizeof(*src->glyph_audits)) ||
        !px_copy_array(&dst->clips, &dst->clip_cap, src->clips, src->clip_count, sizeof(*src->clips)) ||
        !px_copy_array(&dst->xforms, &dst->xform_cap, src->xforms, src->xform_count, sizeof(*src->xforms)) ||
        !px_copy_array(&dst->points, &dst->point_cap, src->points, src->point_count, sizeof(*src->points)) ||
        !px_copy_array(&dst->text_buf, &dst->text_cap, src->text_buf, src->text_len, 1u) ||
        !px_copy_array(&dst->clip_stack, &dst->clip_stack_cap, src->clip_stack, src->clip_depth, sizeof(*src->clip_stack)) ||
        !px_copy_array(&dst->xform_stack, &dst->xform_stack_cap, src->xform_stack, src->xform_depth, sizeof(*src->xform_stack)) ||
        !px_copy_array(&dst->scopes, &dst->scope_cap, src->scopes, src->scope_count, sizeof(*src->scopes)) ||
        !px_copy_array(&dst->scope_stack, &dst->scope_stack_cap, src->scope_stack, src->scope_depth, sizeof(*src->scope_stack)) ||
        !px_copy_array(&dst->cpu_images, &dst->cpu_image_cap, src->cpu_images, src->cpu_image_count, sizeof(*src->cpu_images)) ||
        !px_copy_array(&dst->pixel_clips, &dst->pixel_clip_cap, src->pixel_clips, src->pixel_clip_depth, sizeof(*src->pixel_clips)) ||
        !px_copy_array(&dst->text_runs, &dst->text_run_cap, src->text_runs, src->text_run_count, sizeof(*src->text_runs)) ||
        !px_copy_array(&dst->op_keys, &dst->op_key_cap, src->op_keys, src->op_key_count, sizeof(*src->op_keys))) {
        dst->overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    dst->op_count = src->op_count;
    dst->instance_count = src->instance_count;
    dst->glyph_audit_count = src->glyph_audit_count;
    dst->clip_count = src->clip_count;
    dst->xform_count = src->xform_count;
    dst->point_count = src->point_count;
    dst->text_len = src->text_len;
    dst->clip_depth = src->clip_depth;
    dst->xform_depth = src->xform_depth;
    dst->current_clip_slot = src->current_clip_slot;
    dst->current_xform_slot = src->current_xform_slot;
    dst->scope_count = src->scope_count;
    dst->scope_depth = src->scope_depth;
    dst->scope_origin = src->scope_origin;
    dst->cpu_image_count = src->cpu_image_count;
    dst->pixel_clip_depth = src->pixel_clip_depth;
    dst->text_run_count = src->text_run_count;
    dst->op_key_count = src->op_key_count;
    dst->textured_instance_count = src->textured_instance_count;
    dst->scene_flags = src->scene_flags;
    dst->damage = src->damage;
    dst->overflow = src->overflow;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_scene_push_clip_px(wui_tk_scene *scene, wui_tk_rect2i rect) {
    return wui_tk_scene_push_rounded_clip_radii_px(scene, rect, NULL);
}

wui_tk_status wui_tk_scene_push_rounded_clip_px(
    wui_tk_scene *scene, wui_tk_rect2i rect, int32_t radius) {
    if (radius <= 0) {
        return wui_tk_scene_push_rounded_clip_radii_px(scene, rect, NULL);
    }
    int32_t radii[4] = { radius, radius, radius, radius };
    return wui_tk_scene_push_rounded_clip_radii_px(scene, rect, radii);
}

wui_tk_status wui_tk_scene_push_rounded_clip_radii_px(
    wui_tk_scene *scene, wui_tk_rect2i rect, const int32_t radii[4]) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (scene->pixel_clip_depth == UINT32_MAX ||
        !WUI_TK_GROW(scene->pixel_clips, scene->pixel_clip_cap, scene->pixel_clip_depth + 1u)) {
        scene->overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_PUSH_CLIP, rect);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (radii && rect.width > 0 && rect.height > 0) {
        int32_t max_r = wui_tk_min_i32(rect.width, rect.height) / 2;
        uint8_t mask = WUI_TK_CORNER_NONE;
        for (int i = 0; i < 4; i++) {
            int32_t r = radii[i] > 0 ? wui_tk_min_i32(radii[i], max_r) : 0;
            op->corner_radii[i] = (float)r;
            if (r > 0) {
                mask |= (uint8_t)(1u << i);
            }
        }
        op->corner_mask = mask;
    }
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_pop_clip_px(wui_tk_scene *scene) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint32_t base = scene->scope_depth > 0u
        ? scene->scope_stack[scene->scope_depth - 1u].clip_base
        : 0u;
    if (scene->overflow || scene->pixel_clip_depth <= base) {
        scene->overflow = 1u;
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_POP_CLIP, wui_tk_rect2i_make(0, 0, 0, 0));
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    scene->pixel_clip_depth--;
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_rect_px(
    wui_tk_scene *scene, wui_tk_rect2i rect, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_RECT, rect);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->color0 = color;
    op->color1 = color;
    op->opacity = color.a;
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_rect_stroke_px(
    wui_tk_scene *scene, wui_tk_rect2i box, int32_t width, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (width <= 0 || wui_tk_rect2i_is_empty(box) || color.a == 0u) {
        return WUI_TK_OK;
    }
    wui_tk_rect2i inner = wui_tk_rect2i_inset(box, width);
    if (wui_tk_rect2i_is_empty(inner)) {
        return wui_tk_scene_add_rect_px(scene, box, color);
    }
    int32_t right_x = wui_tk_sat_i32((int64_t)box.x + box.width - width);
    int32_t bottom_y = wui_tk_sat_i32((int64_t)box.y + box.height - width);
    int32_t side_y = wui_tk_sat_i32((int64_t)box.y + width);
    wui_tk_status st = wui_tk_scene_add_rect_px(
        scene, wui_tk_rect2i_make(box.x, box.y, box.width, width), color);
    if (st == WUI_TK_OK) {
        st = wui_tk_scene_add_rect_px(
            scene, wui_tk_rect2i_make(box.x, bottom_y, box.width, width), color);
    }
    if (st == WUI_TK_OK) {
        st = wui_tk_scene_add_rect_px(
            scene, wui_tk_rect2i_make(box.x, side_y, width, inner.height), color);
    }
    if (st == WUI_TK_OK) {
        st = wui_tk_scene_add_rect_px(
            scene, wui_tk_rect2i_make(right_x, side_y, width, inner.height), color);
    }
    return st;
}

wui_tk_status wui_tk_scene_add_rect_border_px(
    wui_tk_scene *scene, wui_tk_rect2i box, wui_tk_insets2i widths, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (wui_tk_rect2i_is_empty(box) || color.a == 0u) {
        return WUI_TK_OK;
    }
    if (widths.left < 0) widths.left = 0;
    if (widths.top < 0) widths.top = 0;
    if (widths.right < 0) widths.right = 0;
    if (widths.bottom < 0) widths.bottom = 0;
    if (widths.top > box.height) widths.top = box.height;
    if (widths.bottom > box.height - widths.top) {
        widths.bottom = box.height - widths.top;
    }
    if (widths.left > box.width) widths.left = box.width;
    if (widths.right > box.width - widths.left) {
        widths.right = box.width - widths.left;
    }
    int32_t top = widths.top;
    int32_t bottom = widths.bottom;
    int32_t left = widths.left;
    int32_t right = widths.right;
    wui_tk_status st = WUI_TK_OK;
    if (top > 0) {
        st = wui_tk_scene_add_rect_px(
            scene, wui_tk_rect2i_make(box.x, box.y, box.width, top), color);
    }
    if (st == WUI_TK_OK && bottom > 0) {
        st = wui_tk_scene_add_rect_px(
            scene,
            wui_tk_rect2i_make(box.x, wui_tk_sat_i32((int64_t)box.y + box.height - bottom),
                               box.width, bottom),
            color);
    }
    int32_t side_y = wui_tk_sat_i32((int64_t)box.y + top);
    int32_t side_h = box.height - top - bottom;
    if (st == WUI_TK_OK && left > 0 && side_h > 0) {
        st = wui_tk_scene_add_rect_px(
            scene, wui_tk_rect2i_make(box.x, side_y, left, side_h), color);
    }
    if (st == WUI_TK_OK && right > 0 && side_h > 0) {
        st = wui_tk_scene_add_rect_px(
            scene,
            wui_tk_rect2i_make(wui_tk_sat_i32((int64_t)box.x + box.width - right), side_y,
                               right, side_h),
            color);
    }
    return st;
}

wui_tk_status wui_tk_scene_add_wavy_underline_px(
    wui_tk_scene *scene, wui_tk_rect2i run, int32_t amplitude, int32_t period,
    int32_t thickness, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (run.width <= 0 || color.a == 0u) {
        return WUI_TK_OK;
    }
    if (amplitude < 1) amplitude = 1;
    if (thickness < 1) thickness = 1;
    int32_t half = period / 2;
    if (half < 1) half = 1;
    int32_t steps = amplitude < half ? amplitude : half;
    run.width = wui_tk_sat_i32((int64_t)run.x + run.width) - run.x;
    if (!run.width) {
        return WUI_TK_OK;
    }
    if (steps == 1) {
        run.height = thickness;
        return wui_tk_scene_add_rect_px(scene, run, color);
    }
    /* Split a stroke taller than the largest representable ink box. */
    int32_t limit = INT32_MAX - (steps - 1);
    if (thickness > limit) {
        wui_tk_status st = wui_tk_scene_add_wavy_underline_px(
            scene, run, steps, period, limit, color);
        if (st != WUI_TK_OK) {
            return st;
        }
        run.y = wui_tk_sat_i32((int64_t)run.y + limit);
        thickness -= limit;
    }
    run.height = thickness + (steps - 1);
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_WAVY_UNDERLINE, run);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->wave.half_period = half;
    op->wave.steps = steps;
    op->color0 = color;
    op->opacity = color.a;
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_blend_rect_px(
    wui_tk_scene *scene, wui_tk_rect2i rect, wui_tk_color color, uint8_t alpha) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_BLEND_RECT, rect);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->color0 = color;
    op->color1 = color;
    op->opacity = alpha;
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_rounded_rect_px(
    wui_tk_scene *scene, wui_tk_rect2i rect, int32_t radius, wui_tk_color color) {
    if (radius <= 0) {
        return wui_tk_scene_add_rect_px(scene, rect, color);
    }
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_RECT, rect);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    float rf = (float)radius;
    op->corner_radii[0] = rf;
    op->corner_radii[1] = rf;
    op->corner_radii[2] = rf;
    op->corner_radii[3] = rf;
    op->corner_mask = WUI_TK_CORNER_ALL;
    op->color0 = color;
    op->color1 = color;
    op->opacity = color.a;
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_rounded_rect_stroke_px(
    wui_tk_scene *scene, wui_tk_rect2i box, int32_t radius, int32_t width, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (width <= 0 || wui_tk_rect2i_is_empty(box) || color.a == 0u) {
        return WUI_TK_OK;
    }
    if (radius <= 0) {
        return wui_tk_scene_add_rect_stroke_px(scene, box, width, color);
    }
    wui_tk_rect2i inner = wui_tk_rect2i_inset(box, width);
    if (wui_tk_rect2i_is_empty(inner)) {
        return wui_tk_scene_add_rounded_rect_px(scene, box, radius, color);
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_RECT, box);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    float rf = (float)radius;
    op->corner_radii[0] = rf;
    op->corner_radii[1] = rf;
    op->corner_radii[2] = rf;
    op->corner_radii[3] = rf;
    op->corner_mask = WUI_TK_CORNER_ALL;
    op->stroke_width = (float)width;
    op->color0 = color;
    op->color1 = color;
    op->opacity = color.a;
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_circle_px(
    wui_tk_scene *scene, wui_tk_vec2i center, int32_t radius, wui_tk_color color, uint8_t alpha) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (radius <= 0 || alpha == 0u) {
        return WUI_TK_OK;
    }
    wui_tk_rect2i box = wui_tk_rect2i_make(
        wui_tk_sat_i32((int64_t)center.x - radius),
        wui_tk_sat_i32((int64_t)center.y - radius),
        wui_tk_sat_i32((int64_t)radius * 2),
        wui_tk_sat_i32((int64_t)radius * 2));
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_CIRCLE, box);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->param0 = (float)radius;
    op->corner_mask = WUI_TK_CORNER_ALL;
    op->color0 = color;
    op->color1 = color;
    op->opacity = alpha;
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_shadow_px(
    wui_tk_scene *scene, wui_tk_rect2i box, int32_t radius, int32_t blur, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (wui_tk_rect2i_is_empty(box) || color.a == 0u) {
        return WUI_TK_OK;
    }
    blur = wui_tk_min_i32(blur, WUI_TK_SHADOW_MAX_BLUR);
    radius = wui_tk_clamp_i32(
        radius, 0,
        wui_tk_min_i32(WUI_TK_SHADOW_MAX_RADIUS, wui_tk_min_i32(box.width, box.height) / 2));
    if (blur <= 0) {
        return wui_tk_scene_add_rounded_rect_px(scene, box, radius, color);
    }
    wui_tk_scene_op *op = px_alloc_op(
        scene, WUI_TK_OP_SHADOW, wui_tk_rect2i_inset(box, -wui_tk_shadow_extent(blur)));
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    float rf = (float)radius;
    op->corner_radii[0] = rf;
    op->corner_radii[1] = rf;
    op->corner_radii[2] = rf;
    op->corner_radii[3] = rf;
    op->corner_mask = WUI_TK_CORNER_ALL;
    op->stroke_width = (float)blur;
    op->color0 = color;
    op->color1 = color;
    op->opacity = color.a;
    return px_commit_op(scene, op);
}

static wui_tk_rect2i px_point_ink(const wui_tk_vec2f *p, uint32_t n, float pad) {
    if (!p || n == 0u) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    float x0 = p[0].x, x1 = p[0].x, y0 = p[0].y, y1 = p[0].y;
    for (uint32_t i = 1u; i < n; i++) {
        if (p[i].x < x0) x0 = p[i].x;
        if (p[i].x > x1) x1 = p[i].x;
        if (p[i].y < y0) y0 = p[i].y;
        if (p[i].y > y1) y1 = p[i].y;
    }
    int32_t ix0 = floor_i32(x0 - pad);
    int32_t iy0 = floor_i32(y0 - pad);
    int32_t ix1 = ceil_i32(x1 + pad);
    int32_t iy1 = ceil_i32(y1 + pad);
    return wui_tk_rect2i_make(ix0, iy0, wui_tk_sat_i32((int64_t)ix1 - ix0), wui_tk_sat_i32((int64_t)iy1 - iy0));
}

static bool px_alloc_style_xform(
    wui_tk_scene *s, const wui_tk_scene_style *style, uint16_t *out_slot) {
    *out_slot = 0u;
    wui_tk_xform xf = style ? style->xform : wui_tk_xform_identity();
    xf.dx += (float)s->scope_origin.x;
    xf.dy += (float)s->scope_origin.y;
    wui_tk_xform id = wui_tk_xform_identity();
    if (memcmp(&xf, &id, sizeof(id)) == 0) {
        return true;
    }
    if (s->xform_count == 0u) {
        if (!WUI_TK_GROW(s->xforms, s->xform_cap, 1u)) {
            s->overflow = 1u;
            return false;
        }
        s->xforms[0] = id;
        s->xform_count = 1u;
    }
    if (s->xform_count >= 65535u || !WUI_TK_GROW(s->xforms, s->xform_cap, s->xform_count + 1u)) {
        s->overflow = 1u;
        return false;
    }
    uint32_t slot = s->xform_count++;
    s->xforms[slot] = xf;
    *out_slot = (uint16_t)slot;
    return true;
}

wui_tk_status wui_tk_scene_add_rect_f_px(
    wui_tk_scene *scene, wui_tk_rect2f rect, const wui_tk_scene_style *style) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (wui_tk_rect2f_is_empty(rect)) {
        return WUI_TK_OK;
    }
    wui_tk_xform xf = style ? style->xform : wui_tk_xform_identity();
    wui_tk_vec2f corners[4] = {
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(rect.x, rect.y)),
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(rect.x + rect.width, rect.y)),
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(rect.x + rect.width, rect.y + rect.height)),
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(rect.x, rect.y + rect.height)),
    };
    wui_tk_rect2i ink = px_point_ink(corners, 4u, 0.0f);
    uint16_t xform_slot = 0u;
    if (!px_alloc_style_xform(scene, style, &xform_slot)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_RECT, ink);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->flags |= WUI_TK_OP_FLAG_RECT_F;
    op->bounds = rect;
    op->blend = (uint8_t)(style ? style->blend : WUI_TK_BLEND_PREMUL);
    op->color0 = style ? style->color : wui_tk_rgba(0u, 0u, 0u, 0u);
    op->color1 = op->color0;
    op->opacity = op->color0.a;
    op->xform_slot = xform_slot;
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_path_px(
    wui_tk_scene *scene, const wui_tk_vec2f *points, uint32_t count,
    bool closed, bool filled, float width, const wui_tk_scene_style *style) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (count < 2u) {
        return WUI_TK_OK;
    }
    if (!points) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_xform xf = style ? style->xform : wui_tk_xform_identity();
    wui_tk_vec2f local[64];
    wui_tk_vec2f *tmp = local;
    if (count > (uint32_t)(sizeof(local) / sizeof(local[0]))) {
        tmp = (wui_tk_vec2f *)calloc((size_t)count, sizeof(*tmp));
        if (!tmp) {
            scene->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
    }
    for (uint32_t i = 0u; i < count; i++) {
        tmp[i] = wui_tk_xform_apply(xf, points[i]);
    }
    float pad = filled ? 1.0f : ((width > 0.0f ? width * 0.5f : 0.5f) + 1.0f);
    wui_tk_rect2i ink = px_point_ink(tmp, count, pad);
    if (tmp != local) {
        free(tmp);
    }

    if (count > UINT32_MAX - scene->point_count ||
        !WUI_TK_GROW(scene->points, scene->point_cap, scene->point_count + count)) {
        scene->overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    uint16_t xform_slot = 0u;
    if (!px_alloc_style_xform(scene, style, &xform_slot)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_PATH, ink);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    uint32_t point_off = scene->point_count;
    memcpy(scene->points + point_off, points, (size_t)count * sizeof(*points));
    scene->point_count += count;

    op->flags |= (uint16_t)((closed ? WUI_TK_OP_FLAG_PATH_CLOSED : 0u) |
                            (filled ? WUI_TK_OP_FLAG_PATH_FILLED : 0u));
    op->blend = (uint8_t)(style ? style->blend : WUI_TK_BLEND_PREMUL);
    op->color0 = style ? style->color : wui_tk_rgba(0u, 0u, 0u, 0u);
    op->color1 = op->color0;
    op->opacity = op->color0.a;
    op->stroke_width = width > 0.0f ? width : 1.0f;
    op->data_offset = point_off;
    op->data_count = count;
    op->xform_slot = xform_slot;
    return px_commit_op(scene, op);
}

static wui_tk_status px_gradient_emit(
    wui_tk_scene *scene, wui_tk_scene_op_kind kind, wui_tk_rect2f rect,
    wui_tk_vec2f p0, wui_tk_vec2f p1, float radius,
    wui_tk_color color0, wui_tk_color color1, const wui_tk_scene_style *style) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (wui_tk_rect2f_is_empty(rect)) {
        return WUI_TK_OK;
    }
    wui_tk_xform xf = style ? style->xform : wui_tk_xform_identity();
    wui_tk_vec2f corners[4] = {
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(rect.x, rect.y)),
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(rect.x + rect.width, rect.y)),
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(rect.x + rect.width, rect.y + rect.height)),
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(rect.x, rect.y + rect.height)),
    };
    wui_tk_rect2i ink = px_point_ink(corners, 4u, 0.0f);
    uint16_t xform_slot = 0u;
    if (!px_alloc_style_xform(scene, style, &xform_slot)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, kind, ink);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = rect;
    op->blend = (uint8_t)(style ? style->blend : WUI_TK_BLEND_PREMUL);
    op->color0 = color0;
    op->color1 = color1;
    op->opacity = color0.a;
    op->param0 = p0.x + (float)scene->scope_origin.x;
    op->param1 = p0.y + (float)scene->scope_origin.y;
    op->param2 = (kind == WUI_TK_OP_RADIAL_GRADIENT) ? radius : (p1.x + (float)scene->scope_origin.x);
    op->param3 = (kind == WUI_TK_OP_RADIAL_GRADIENT) ? 0.0f : (p1.y + (float)scene->scope_origin.y);
    op->xform_slot = xform_slot;
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_linear_gradient_px(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_vec2f from, wui_tk_vec2f to,
    wui_tk_color color0, wui_tk_color color1, const wui_tk_scene_style *style) {
    return px_gradient_emit(
        scene, WUI_TK_OP_LINEAR_GRADIENT, rect, from, to, 0.0f, color0, color1, style);
}

wui_tk_status wui_tk_scene_add_radial_gradient_px(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_vec2f center, float radius,
    wui_tk_color color0, wui_tk_color color1, const wui_tk_scene_style *style) {
    return px_gradient_emit(
        scene, WUI_TK_OP_RADIAL_GRADIENT, rect, center, center, radius, color0, color1, style);
}

wui_tk_status wui_tk_scene_add_grid_text_px(
    wui_tk_scene *scene, wui_tk_rect2i bounds, wui_tk_grid_text_style style,
    wui_tk_color color, wui_tk_str utf8) {
    if (!scene || (!utf8.data && utf8.len > 0u)) {
        if (scene) {
            scene->overflow = 1u;
        }
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (utf8.len == 0u) {
        return WUI_TK_OK;
    }
    if (utf8.len > (size_t)(UINT32_MAX - scene->text_len) ||
        !WUI_TK_GROW(scene->text_buf, scene->text_cap, scene->text_len + (uint32_t)utf8.len)) {
        scene->overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_GRID_TEXT, bounds);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    uint32_t off = scene->text_len;
    uint32_t len32 = (uint32_t)utf8.len;
    memcpy(scene->text_buf + off, utf8.data, utf8.len);
    scene->text_len += len32;

    op->color0 = color;
    op->color1 = color;
    op->opacity = color.a;
    op->grid_text = style;
    op->grid_text.reserved = 0u;
    op->data_offset = off;
    op->data_count = len32;
    /* Cache short run cell counts as cells + 1 (0 means uncached) so ink queries
     * during recording and rendering avoid repeating the UTF-8 scan. */
    if (style.advance > 0 && style.cell_h > 0 && len32 < UINT16_MAX) {
        int32_t cells = wui_tk_utf8_run_cells(utf8);
        if (cells >= 0 && cells < UINT16_MAX) {
            op->grid_text.reserved = (uint16_t)(cells + 1);
        }
    }
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_grid_slot_px(
    wui_tk_scene *scene, wui_tk_rect2i bounds, uint32_t slot) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (wui_tk_rect2i_is_empty(bounds)) {
        return WUI_TK_OK;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_GRID_SLOT, bounds);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->data_offset = slot;
    return px_commit_op(scene, op);
}

static bool px_text_length_valid(float v, float max) {
    return isfinite(v) && v >= 0.0f && v <= max;
}

/* Both entry points validate before reserving scene storage. A scalar run
 * can have a layout box taller than its line height and can wrap. */
static wui_tk_status px_append_text(
    wui_tk_scene *s, const wui_tk_scene_text_batch *batch,
    float line_height, float wrap_width, float center_y_offset) {
    size_t family_len = batch->family ? strlen(batch->family) : 0u;
    uint32_t family_offset = s->text_len;
    size_t extra = family_len;
    if (family_len && s->text_run_count) {
        const struct wui_tk_scene_text_run *prev = &s->text_runs[s->text_run_count - 1u];
        if (family_len == prev->family_len &&
            memcmp(s->text_buf + prev->family_offset, batch->family, family_len) == 0) {
            family_offset = prev->family_offset;
            extra = 0u;
        }
    }
    uint32_t count = (uint32_t)batch->count;
    size_t bytes = batch->text.len;
    if (bytes > UINT32_MAX - s->text_len || extra > UINT32_MAX - s->text_len - bytes ||
        count > UINT32_MAX - s->text_run_count || s->op_count > (uint32_t)INT32_MAX - count ||
        s->op_key_count > (uint32_t)INT32_MAX - count ||
        !WUI_TK_GROW(s->text_buf, s->text_cap, s->text_len + (uint32_t)(bytes + extra)) ||
        !WUI_TK_GROW(s->text_runs, s->text_run_cap, s->text_run_count + count) ||
        !WUI_TK_GROW(s->ops, s->op_cap, s->op_count + count) ||
        !WUI_TK_GROW(s->op_keys, s->op_key_cap, s->op_key_count + count)) {
        s->overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_scene_scope *sc = px_scope_current(s);
    if (!sc) {
        s->overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    if (extra) memcpy(s->text_buf + s->text_len, batch->family, extra);
    uint32_t text_offset = s->text_len + (uint32_t)extra;
    memcpy(s->text_buf + text_offset, batch->text.data, bytes);
    s->text_len = text_offset + (uint32_t)bytes;

    const struct wui_tk_scene_pixel_clip *clip =
        s->pixel_clip_depth ? &s->pixel_clips[s->pixel_clip_depth - 1u] : NULL;
    uint64_t seed = clip ? clip->hash : WUI_TK_FNV1A64_BASIS;
    uint64_t paint_key = px_hash_u64(seed, (uint64_t)sc->children);
    const float metrics[] = { batch->size_px, line_height, wrap_width, center_y_offset };
    seed = px_hash_bytes(seed, metrics, sizeof(metrics));
    seed = px_hash_u64(seed, family_len);
    if (family_len) seed = px_hash_bytes(seed, s->text_buf + family_offset, family_len);

    /* A background covering the clip already accounts for all the ink. */
    bool covered = count > 1u && clip && s->damage.count > 0 &&
        wui_tk_rect2i_eq(wui_tk_rect2i_intersect(s->damage.rects[0], clip->bounds), clip->bounds);
    int32_t padding = (int32_t)ceilf(batch->size_px);
    uint32_t op = s->op_count, run = s->text_run_count;
    int32_t first = (int32_t)s->op_key_count, key = first;
    uint64_t hash = sc->hash;
    wui_tk_rect2i area = sc->ink;
    for (uint32_t i = 0; i < count; ++i) {
        const wui_tk_scene_text_span *span = &batch->spans[i];
        if (!span->color.a || !span->text_len || span->width <= 0) continue;
        wui_tk_rect2i bounds = { span->x, span->y, span->width, batch->line_height_px };
        bounds = wui_tk_rect2i_translate(bounds, batch->offset);
        bounds = wui_tk_rect2i_translate(bounds, s->scope_origin);
        s->ops[op] = (wui_tk_scene_op){
            .kind = WUI_TK_OP_TEXT_RUN, .blend = WUI_TK_BLEND_PREMUL,
            .flags = WUI_TK_OP_FLAG_PIXEL_COORDS | (wrap_width > 0.0f ? WUI_TK_OP_FLAG_TEXT_WRAP : 0),
            .bounds_px = bounds, .bounds = px_rect2i_to_rect2f(bounds),
            .color0 = span->color, .color1 = span->color,
            .opacity = span->color.a, .font_role = span->role,
            .param0 = batch->size_px, .param1 = wrap_width, .param2 = line_height,
            .data_offset = run, .data_count = span->text_len,
        };
        s->text_runs[run++] = (struct wui_tk_scene_text_run){
            .family_offset = family_offset, .family_len = (uint32_t)family_len,
            .text_offset = text_offset + span->text_offset, .op_index = op++,
            .weight = span->weight, .italic = span->italic, .center_y_offset_px = center_y_offset,
            .paint_key = paint_key,
        };
        wui_tk_rect2i ink = wui_tk_rect2i_inset(bounds, -padding);
        if (clip) ink = wui_tk_rect2i_intersect(ink, clip->bounds);
        uint64_t header = (uint64_t)WUI_TK_OP_TEXT_RUN | ((uint64_t)span->italic << 8) |
                          ((uint64_t)span->weight << 16) | ((uint64_t)span->role << 32);
        uint64_t h = px_hash_u64(seed, header);
        h = px_hash_bytes(h, &bounds, sizeof(bounds));
        h = px_hash_bytes(h, &span->color, sizeof(span->color));
        h = px_hash_u64(h, span->text_len);
        h = px_hash_bytes(h, batch->text.data + span->text_offset, span->text_len);
        h = px_hash_u64(h, (uint64_t)sc->children);
        hash = px_hash_u64(hash, h);
        area = wui_tk_rect2i_union(area, ink);
        s->op_keys[key] = (wui_tk_scene_op_key){ .hash = h, .ink = ink, .next = key + 1 };
        ++key;
        if (!covered) wui_tk_damage_add(&s->damage, ink);
    }
    s->op_count = op;
    s->text_run_count = run;
    s->op_key_count = (uint32_t)key;
    sc->hash = hash;
    sc->ink = area;
    px_link_keys(s, sc, first);
    return WUI_TK_OK;
}

wui_tk_status wui_tk_scene_add_text_spans_px(
    wui_tk_scene *s, const wui_tk_scene_text_batch *batch) {
    if (!s || !batch || (!batch->spans && batch->count) || batch->count > INT32_MAX ||
        (!batch->text.data && batch->text.len) || batch->text.len > UINT32_MAX ||
        !(batch->size_px > 0.0f && batch->size_px <= WUI_TK_SCENE_TEXT_MAX_SIZE_PX) ||
        batch->line_height_px <= 0 || batch->line_height_px > 16 * (int)WUI_TK_SCENE_TEXT_MAX_SIZE_PX) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (s->overflow) return WUI_TK_ERR_OVERFLOW;
    bool visible = false;
    for (size_t i = 0; i < batch->count; ++i) {
        const wui_tk_scene_text_span *span = &batch->spans[i];
        if (span->role >= WUI_TK_FONT_ROLE_COUNT || span->weight > 1000u ||
            span->text_offset > batch->text.len ||
            span->text_len > batch->text.len - span->text_offset) {
            return WUI_TK_ERR_INVALID_ARG;
        }
        visible |= span->color.a && span->text_len && span->width > 0;
    }
    if (!visible) return WUI_TK_OK;
    return px_append_text(s, batch, (float)batch->line_height_px, 0.0f, 0.0f);
}

wui_tk_status wui_tk_scene_add_text_run_px_aligned(
    wui_tk_scene *scene, wui_tk_rect2i bounds, wui_tk_str utf8,
    const wui_tk_scene_text_style *style, float center_y_offset_px) {
    const wui_tk_scene_text_style *st = style;
    if (!scene || !st || (!utf8.data && utf8.len > 0u) ||
        (uint32_t)st->role >= (uint32_t)WUI_TK_FONT_ROLE_COUNT || st->weight > 1000u ||
        !px_text_length_valid(st->size_px, WUI_TK_SCENE_TEXT_MAX_SIZE_PX) ||
        !(st->size_px > 0.0f) ||
        !px_text_length_valid(st->line_height_px, 16.0f * WUI_TK_SCENE_TEXT_MAX_SIZE_PX) ||
        !px_text_length_valid(st->wrap_width_px, FLT_MAX) ||
        !isfinite(center_y_offset_px)) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (utf8.len == 0u || st->color.a == 0u || wui_tk_rect2i_is_empty(bounds)) {
        return WUI_TK_OK;
    }
    if (utf8.len > UINT32_MAX) {
        scene->overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_scene_text_span span = {
        .x = bounds.x, .y = bounds.y, .width = bounds.width,
        .text_len = (uint32_t)utf8.len, .color = st->color,
        .weight = (uint16_t)st->weight, .role = (uint8_t)st->role, .italic = st->italic,
    };
    wui_tk_scene_text_batch batch = {
        .spans = &span, .count = 1u, .text = utf8,
        .family = st->family, .size_px = st->size_px, .line_height_px = bounds.height,
    };
    return px_append_text(scene, &batch, st->line_height_px, st->wrap_width_px, center_y_offset_px);
}

wui_tk_status wui_tk_scene_add_text_run_px(
    wui_tk_scene *scene, wui_tk_rect2i bounds, wui_tk_str utf8,
    const wui_tk_scene_text_style *style) {
    return wui_tk_scene_add_text_run_px_aligned(scene, bounds, utf8, style, 0.0f);
}

bool wui_tk_scene_op_is_text_run_px(const wui_tk_scene_op *op) {
    return op && op->kind == WUI_TK_OP_TEXT_RUN && (op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS) != 0u;
}

bool wui_tk_scene_text_run_get(
    const wui_tk_scene *scene, const wui_tk_scene_op *op, wui_tk_scene_text_run_info *ainfo) {
    if (!ainfo) {
        return false;
    }
    memset(ainfo, 0, sizeof(*ainfo));
    const struct wui_tk_scene_text_run *r = px_text_run_record(scene, op);
    if (!r) {
        return false;
    }
    ainfo->text = wui_tk_str_from(
        (op->data_count > 0u && scene->text_buf) ? scene->text_buf + r->text_offset : "",
        op->data_count);
    ainfo->family = wui_tk_str_from(
        (r->family_len > 0u && scene->text_buf) ? scene->text_buf + r->family_offset : "",
        r->family_len);
    ainfo->role = op->font_role;
    ainfo->weight = r->weight;
    ainfo->italic = r->italic;
    ainfo->size_px = op->param0;
    ainfo->line_height_px = op->param2;
    ainfo->wrap_width_px = op->param1;
    ainfo->center_y_offset_px = r->center_y_offset_px;
    ainfo->color = op->color0;
    return true;
}

wui_tk_rect2i wui_tk_scene_text_run_ink(const wui_tk_scene_op *op) {
    if (!wui_tk_scene_op_is_text_run_px(op) || wui_tk_rect2i_is_empty(op->bounds_px)) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    int64_t pad = 0;
    if (op->param0 > 0.0f) {
        double p = ceil((double)op->param0);
        if (!isfinite(p) || p >= (double)INT32_MAX) {
            pad = INT32_MAX;
        } else {
            pad = (int64_t)p;
        }
    }
    return wui_tk_rect2i_make(
        wui_tk_sat_i32((int64_t)op->bounds_px.x - pad),
        wui_tk_sat_i32((int64_t)op->bounds_px.y - pad),
        wui_tk_sat_i32((int64_t)op->bounds_px.width + 2 * pad),
        wui_tk_sat_i32((int64_t)op->bounds_px.height + 2 * pad));
}

wui_tk_status wui_tk_scene_add_image_px(
    wui_tk_scene *scene, wui_tk_rect2i dst, wui_tk_image_handle image,
    wui_tk_rect2f uv, wui_tk_color tint, int32_t radius, bool linear_filter) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (wui_tk_rect2i_is_empty(dst) || tint.a == 0u || wui_tk_image_handle_is_nil(image)) {
        return WUI_TK_OK;
    }
    wui_tk_rect2f norm_uv = wui_tk_rect2f_make(0.0f, 0.0f, 1.0f, 1.0f);
    if (isfinite(uv.x) && isfinite(uv.y) && isfinite(uv.width) && isfinite(uv.height) &&
        !wui_tk_rect2f_is_empty(uv)) {
        float u0 = clamp01(uv.x);
        float v0 = clamp01(uv.y);
        float u1 = clamp01(uv.x + uv.width);
        float v1 = clamp01(uv.y + uv.height);
        if (u1 > u0 && v1 > v0) {
            norm_uv = wui_tk_rect2f_make(u0, v0, u1 - u0, v1 - v0);
        }
    }
    int32_t clamped_r = radius > 0
        ? wui_tk_min_i32(radius, wui_tk_min_i32(dst.width, dst.height) / 2)
        : 0;
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_IMAGE, dst);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    scene->scene_flags &= ~WUI_TK_SCENE_FLAG_NO_GPU_IMAGES;
    op->image = image;
    op->uv = norm_uv;
    op->color0 = tint;
    op->color1 = tint;
    op->opacity = tint.a;
    op->corner_radii[0] = (float)clamped_r;
    op->corner_radii[1] = (float)clamped_r;
    op->corner_radii[2] = (float)clamped_r;
    op->corner_radii[3] = (float)clamped_r;
    op->corner_mask = clamped_r > 0 ? WUI_TK_CORNER_ALL : WUI_TK_CORNER_NONE;
    op->flags |= (uint16_t)(linear_filter ? WUI_TK_OP_FLAG_IMAGE_LINEAR : 0u);
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_cpu_image_rect_px(
    wui_tk_scene *scene, wui_tk_rect2i dst, const wui_tk_image_ref *image,
    const wui_tk_cpu_image_options *opt) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (scene->overflow) {
        return WUI_TK_ERR_OVERFLOW;
    }
    if (!image || !image->pixels || image->size.x <= 0 || image->size.y <= 0) {
        return WUI_TK_OK;
    }
    wui_tk_cpu_image_options options = {0};
    if (opt) {
        options = *opt;
    }
    wui_tk_rect2i full = wui_tk_rect2i_make(0, 0, image->size.x, image->size.y);
    wui_tk_rect2i uv = wui_tk_rect2i_is_empty(options.uv)
        ? full
        : wui_tk_rect2i_intersect(options.uv, full);
    if (wui_tk_rect2i_is_empty(dst) || wui_tk_rect2i_is_empty(uv)) {
        return WUI_TK_OK;
    }
    if (scene->cpu_image_count == UINT32_MAX ||
        !WUI_TK_GROW(scene->cpu_images, scene->cpu_image_cap, scene->cpu_image_count + 1u)) {
        scene->overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_scene_op *op = px_alloc_op(scene, WUI_TK_OP_IMAGE, dst);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    uint32_t img_idx = scene->cpu_image_count++;
    scene->cpu_images[img_idx] = *image;

    int32_t clamped_r = options.corner_radius_px > 0
        ? wui_tk_min_i32(options.corner_radius_px, wui_tk_min_i32(dst.width, dst.height) / 2)
        : 0;
    op->data_offset = img_idx;
    op->uv_px = uv;
    op->color0 = options.tint;
    op->color1 = options.tint;
    op->opacity = options.opacity ? options.opacity : 255u;
    op->corner_radii[0] = (float)clamped_r;
    op->corner_radii[1] = (float)clamped_r;
    op->corner_radii[2] = (float)clamped_r;
    op->corner_radii[3] = (float)clamped_r;
    op->corner_mask = clamped_r > 0 ? WUI_TK_CORNER_ALL : WUI_TK_CORNER_NONE;
    op->flags |= (uint16_t)(WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS |
                            (options.flags & WUI_TK_OP_FLAG_IMAGE_LINEAR));
    return px_commit_op(scene, op);
}

wui_tk_status wui_tk_scene_add_cpu_image_px(
    wui_tk_scene *scene, wui_tk_vec2i pos, const wui_tk_image_ref *image) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!image) {
        return WUI_TK_OK;
    }
    return wui_tk_scene_add_cpu_image_rect_px(
        scene, wui_tk_rect2i_from_pos_size(pos, image->size), image, NULL);
}

const wui_tk_image_ref *wui_tk_scene_op_cpu_image(
    const wui_tk_scene *scene, const wui_tk_scene_op *op) {
    if (!scene || !op || op->kind != WUI_TK_OP_IMAGE ||
        !(op->flags & WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS) ||
        op->data_offset >= scene->cpu_image_count) {
        return NULL;
    }
    return &scene->cpu_images[op->data_offset];
}

wui_tk_rect2i wui_tk_scene_grid_text_box(
    const wui_tk_scene *scene, const wui_tk_scene_op *op) {
    wui_tk_str text = wui_tk_scene_op_text(scene, op);
    if (!op || op->kind != WUI_TK_OP_GRID_TEXT ||
        wui_tk_str_is_empty(text) ||
        op->grid_text.advance <= 0 || op->grid_text.cell_h <= 0) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    int64_t cells = op->grid_text.reserved != 0u
        ? (int64_t)(op->grid_text.reserved - 1u)
        : (int64_t)wui_tk_utf8_run_cells(text);
    return wui_tk_rect2i_make(
        op->bounds_px.x,
        op->bounds_px.y,
        wui_tk_sat_i32(cells * (int64_t)op->grid_text.advance),
        op->grid_text.cell_h);
}

wui_tk_rect2i wui_tk_scene_grid_text_ink(
    const wui_tk_scene *scene, const wui_tk_scene_op *op) {
    wui_tk_rect2i box = wui_tk_scene_grid_text_box(scene, op);
    if (wui_tk_rect2i_is_empty(box)) {
        return box;
    }
    int32_t adv = op->grid_text.advance;
    box.x = wui_tk_sat_i32((int64_t)box.x - adv);
    box.width = wui_tk_sat_i32((int64_t)box.width + 2 * (int64_t)adv);
    return box;
}

wui_tk_rect2i wui_tk_scene_bounds_px(const wui_tk_scene *scene) {
    wui_tk_rect2i bounds = wui_tk_rect2i_make(0, 0, 0, 0);
    if (!wui_tk_scene_is_valid(scene)) {
        return bounds;
    }
    for (uint32_t i = 0u; i < scene->scope_count; i++) {
        bounds = wui_tk_rect2i_union(bounds, scene->scopes[i].ink);
    }
    return bounds;
}

bool wui_tk_scene_op_draws(const wui_tk_scene_op *op) {
    if (!op) {
        return false;
    }
    switch (op->kind) {
    case WUI_TK_OP_NONE:
    case WUI_TK_OP_PUSH_CLIP:
    case WUI_TK_OP_POP_CLIP:
    case WUI_TK_OP_PUSH_XFORM:
    case WUI_TK_OP_POP_XFORM:
        return false;
    case WUI_TK_OP_GRID_SLOT:
        return !wui_tk_rect2i_is_empty(op->bounds_px);
    case WUI_TK_OP_BLEND_RECT:
        return op->opacity > 0u;
    case WUI_TK_OP_CIRCLE:
        return (op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)
            ? (op->opacity > 0u)
            : (op->color0.a > 0u);
    case WUI_TK_OP_IMAGE:
        return (op->flags & WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS)
            ? (op->opacity > 0u)
            : (op->color0.a > 0u);
    case WUI_TK_OP_RECT:
        if (op->flags & WUI_TK_OP_FLAG_RECT_F) {
            return true;
        }
        return op->color0.a > 0u || (op->stroke_width > 0.0f && op->border_color0.a > 0u);
    case WUI_TK_OP_PATH:
    case WUI_TK_OP_LINEAR_GRADIENT:
    case WUI_TK_OP_RADIAL_GRADIENT:
        if (op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS) {
            return true;
        }
        return op->color0.a > 0u || op->color1.a > 0u;
    default:
        return op->color0.a > 0u;
    }
}

bool wui_tk_scene_intersects_rect(const wui_tk_scene *scene, wui_tk_rect2i rect) {
    if (!wui_tk_scene_is_valid(scene) || wui_tk_rect2i_is_empty(rect)) {
        return false;
    }
    wui_tk_rect2i clips[32];
    int depth = 0;
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind == WUI_TK_OP_PUSH_CLIP) {
            if (depth >= 32) {
                return true;
            }
            wui_tk_rect2i c = (op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)
                ? op->bounds_px
                : px_rect2f_to_rect2i_enclosing(op->bounds);
            if (depth > 0) {
                c = wui_tk_rect2i_intersect(c, clips[depth - 1]);
            }
            clips[depth++] = c;
            continue;
        }
        if (op->kind == WUI_TK_OP_POP_CLIP) {
            if (depth > 0) {
                depth--;
            }
            continue;
        }
        if (!wui_tk_scene_op_draws(op)) {
            continue;
        }
        wui_tk_rect2i ink = px_op_ink(scene, op);
        if (depth > 0) {
            ink = wui_tk_rect2i_intersect(ink, clips[depth - 1]);
        }
        if (!wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(ink, rect))) {
            return true;
        }
    }
    return false;
}
