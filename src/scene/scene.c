/* Unified scene and retained slice recorder with O(1) translated slice commit. */

#include "wui_tk/scene.h"

#include "base/grow.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct wui_tk_stream_ref {
    wui_tk_rect2f default_bounds;
    wui_tk_scene_op **ops;
    uint32_t *op_count;
    uint32_t *op_cap;
    wui_tk_instance **instances;
    uint32_t *instance_count;
    uint32_t *instance_cap;
    wui_tk_waveform_draw **waveforms;
    uint32_t *waveform_count;
    uint32_t *waveform_cap;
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
    r.waveforms = &s->waveforms;
    r.waveform_count = &s->waveform_count;
    r.waveform_cap = &s->waveform_cap;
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
    r.waveforms = &sl->waveforms;
    r.waveform_count = &sl->waveform_count;
    r.waveform_cap = &sl->waveform_cap;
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

static int32_t floor_i32(float v) {
    int32_t i = (int32_t)v;
    return v < (float)i ? (i - 1) : i;
}

static int32_t ceil_i32(float v) {
    int32_t i = (int32_t)v;
    return v > (float)i ? (i + 1) : i;
}

static int8_t quantize_angle_deg2(float angle_deg) {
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
    *s.waveform_count = 0u;
    *s.clip_count = 0u;
    *s.xform_count = 0u;
    *s.point_count = 0u;
    *s.text_len = 0u;
    *s.clip_depth = 0u;
    *s.xform_depth = 0u;
    *s.current_clip_slot = 0u;
    *s.current_xform_slot = 0u;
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
    free(*s.waveforms);
    free(*s.clips);
    free(*s.xforms);
    free(*s.points);
    free(*s.text_buf);
    free(*s.clip_stack);
    free(*s.xform_stack);
}

static void stream_record_damage(wui_tk_stream_ref s, wui_tk_rect2f local_rect) {
    if (wui_tk_rect2f_is_empty(local_rect)) {
        return;
    }
    wui_tk_xform xf = (*s.current_xform_slot < *s.xform_count)
        ? (*s.xforms)[*s.current_xform_slot]
        : wui_tk_xform_identity();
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
    wui_tk_rect2f world = wui_tk_rect2f_from_minmax(min_x, min_y, max_x, max_y);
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
    wui_tk_damage_add(s.damage, wui_tk_rect2i_make(x0, y0, x1 - x0, y1 - y0));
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

static wui_tk_status stream_push_instance(wui_tk_stream_ref s, wui_tk_instance inst) {
    uint32_t next_count = *s.instance_count + 1u;
    if (next_count == 0u || !WUI_TK_GROW(*s.instances, *s.instance_cap, next_count)) {
        *s.overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    (*s.instances)[(*s.instance_count)++] = inst;
    return WUI_TK_OK;
}

static wui_tk_status stream_push_clip(wui_tk_stream_ref s, wui_tk_rect2f clip, bool intersect_current) {
    if (!stream_ensure_roots(s)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    if (!WUI_TK_GROW(*s.clip_stack, *s.clip_stack_cap, *s.clip_depth + 1u) ||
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
    if (!WUI_TK_GROW(*s.xform_stack, *s.xform_stack_cap, *s.xform_depth + 1u) ||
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

static wui_tk_status stream_add_playhead_cap(
    wui_tk_stream_ref s, wui_tk_vec2f top_center, float width_px,
    float height_px, wui_tk_color color) {
    if (!(width_px > 0.0f) || !(height_px > 0.0f) || color.a == 0u) {
        return WUI_TK_OK;
    }
    wui_tk_rect2f box = wui_tk_rect2f_make(
        top_center.x - width_px * 0.5f, top_center.y, width_px, height_px);
    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_PLAYHEAD_CAP);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = box;
    op->color0 = color;
    op->color1 = color;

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
    inst.transform_slot = clamp_slot_u8(*s.current_xform_slot);
    inst.clip_slot = clamp_slot_u8(*s.current_clip_slot);
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_PLAYHEAD_CAP, WUI_TK_CORNER_NONE);
    inst.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);

    wui_tk_status st = stream_push_instance(s, inst);
    if (st == WUI_TK_OK) {
        stream_record_damage(s, box);
    }
    return st;
}

static wui_tk_status stream_add_linear_gradient(
    wui_tk_stream_ref s, wui_tk_rect2f rect, wui_tk_vec2f p0, wui_tk_vec2f p1,
    wui_tk_color color0, wui_tk_color color1) {
    if (wui_tk_rect2f_is_empty(rect) || (color0.a == 0u && color1.a == 0u)) {
        return WUI_TK_OK;
    }
    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_LINEAR_GRADIENT);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = rect;
    op->color0 = color0;
    op->color1 = color1;
    op->param0 = p0.x;
    op->param1 = p0.y;
    op->param2 = p1.x;
    op->param3 = p1.y;
    stream_record_damage(s, rect);
    return WUI_TK_OK;
}

static wui_tk_status stream_add_radial_gradient(
    wui_tk_stream_ref s, wui_tk_rect2f rect, wui_tk_vec2f center,
    float radius_px, wui_tk_color color0, wui_tk_color color1) {
    if (wui_tk_rect2f_is_empty(rect) || !(radius_px > 0.0f) ||
        (color0.a == 0u && color1.a == 0u)) {
        return WUI_TK_OK;
    }
    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_RADIAL_GRADIENT);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = rect;
    op->color0 = color0;
    op->color1 = color1;
    op->param0 = center.x;
    op->param1 = center.y;
    op->param2 = radius_px;
    stream_record_damage(s, rect);
    return WUI_TK_OK;
}

static wui_tk_status stream_add_path(
    wui_tk_stream_ref s, const wui_tk_vec2f *points, uint32_t count,
    bool closed, bool filled, float stroke_width_px, wui_tk_color color) {
    if (count < 2u) {
        return WUI_TK_OK;
    }
    if (!points) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (color.a == 0u) {
        return WUI_TK_OK;
    }
    if (count > UINT32_MAX - *s.point_count ||
        !WUI_TK_GROW(*s.points, *s.point_cap, *s.point_count + count)) {
        *s.overflow = 1u;
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    uint32_t offset = *s.point_count;
    float min_x = points[0].x;
    float max_x = points[0].x;
    float min_y = points[0].y;
    float max_y = points[0].y;
    for (uint32_t i = 0; i < count; i++) {
        (*s.points)[(*s.point_count)++] = points[i];
        if (points[i].x < min_x) min_x = points[i].x;
        if (points[i].x > max_x) max_x = points[i].x;
        if (points[i].y < min_y) min_y = points[i].y;
        if (points[i].y > max_y) max_y = points[i].y;
    }

    float width = stroke_width_px > 0.0f ? stroke_width_px : 1.0f;
    float pad = filled ? 1.0f : (width * 0.5f + 0.5f);
    wui_tk_rect2f bounds = wui_tk_rect2f_from_minmax(
        min_x - pad, min_y - pad, max_x + pad, max_y + pad);

    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_PATH);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = bounds;
    op->color0 = color;
    op->color1 = color;
    op->stroke_width = width;
    op->data_offset = offset;
    op->data_count = count;
    op->flags = (uint16_t)((closed ? WUI_TK_OP_FLAG_PATH_CLOSED : 0u) |
                           (filled ? WUI_TK_OP_FLAG_PATH_FILLED : 0u));
    stream_record_damage(s, bounds);
    return WUI_TK_OK;
}

static wui_tk_status stream_add_waveform(
    wui_tk_stream_ref s, wui_tk_rect2f rect, wui_tk_waveform_draw draw,
    wui_tk_color color, float gain_scale) {
    if (wui_tk_rect2f_is_empty(rect) || draw.sample_count == 0u || color.a == 0u) {
        return WUI_TK_OK;
    }
    if (*s.waveform_count >= 65535u ||
        !WUI_TK_GROW(*s.waveforms, *s.waveform_cap, *s.waveform_count + 1u)) {
        *s.overflow = 1u;
        return WUI_TK_ERR_OVERFLOW;
    }

    uint32_t wf_idx = (*s.waveform_count)++;
    (*s.waveforms)[wf_idx] = draw;

    wui_tk_scene_op *op = stream_alloc_op(s, WUI_TK_OP_WAVEFORM);
    if (!op) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    op->bounds = rect;
    op->color0 = color;
    op->color1 = color;
    op->data_offset = wf_idx;
    op->data_count = 1u;
    op->param0 = gain_scale > 0.0f ? gain_scale : 0.0f;

    float gain_q8 = op->param0 * 256.0f;
    uint16_t gain_u16 = (gain_q8 >= 65535.0f) ? 65535u : (uint16_t)(gain_q8 + 0.5f);

    wui_tk_instance inst;
    memset(&inst, 0, sizeof(inst));
    inst.x = rect.x;
    inst.y = rect.y;
    inst.width = rect.width;
    inst.height = rect.height;
    inst.uv_min_x = (uint16_t)wf_idx;
    inst.uv_min_y = gain_u16;
    inst.uv_max_x = 65535u;
    inst.uv_max_y = 65535u;
    inst.fill_from = color;
    inst.fill_to = color;
    inst.transform_slot = clamp_slot_u8(*s.current_xform_slot);
    inst.clip_slot = clamp_slot_u8(*s.current_clip_slot);
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_WAVEFORM_RECT, WUI_TK_CORNER_NONE);
    inst.easing_and_texture = wui_tk_pack_easing_and_texture(WUI_TK_EASING_LINEAR, 0u);

    wui_tk_status st = stream_push_instance(s, inst);
    if (st == WUI_TK_OK) {
        stream_record_damage(s, rect);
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

static wui_tk_status stream_add_image_common(
    wui_tk_stream_ref s, wui_tk_rect2f rect, wui_tk_image_handle image,
    uint16_t texture_slot, uint32_t array_layer, bool external,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter) {
    if (wui_tk_rect2f_is_empty(rect) || tint.a == 0u) {
        return WUI_TK_OK;
    }
    if (!external && wui_tk_image_handle_is_nil(image)) {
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
    op->uv = norm_uv;
    op->image = image;
    op->texture_slot = texture_slot;
    op->data_count = array_layer;
    op->corner_radii[0] = radius_px > 0.0f ? radius_px : 0.0f;
    op->corner_radii[1] = op->corner_radii[0];
    op->corner_radii[2] = op->corner_radii[0];
    op->corner_radii[3] = op->corner_radii[0];
    op->corner_mask = WUI_TK_CORNER_ALL;
    op->flags = (uint16_t)((linear_filter ? WUI_TK_OP_FLAG_IMAGE_LINEAR : 0u) |
                           (external ? WUI_TK_OP_FLAG_IMAGE_EXTERNAL : 0u));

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
    inst.border_from = wui_tk_color_from_rgba32_le(array_layer);
    inst.border_to = inst.border_from;
    inst.anim_start_ms = external ? texture_slot : image.index;
    inst.radius_q4 = wui_tk_to_fixed_q4(op->corner_radii[0]);
    inst.transform_slot = clamp_slot_u8(*s.current_xform_slot);
    inst.clip_slot = clamp_slot_u8(*s.current_clip_slot);
    inst.kind_and_corners = wui_tk_pack_kind_and_corners(WUI_TK_PRIM_TEXTURED, WUI_TK_CORNER_ALL);
    inst.easing_and_texture = wui_tk_pack_easing_and_texture(
        WUI_TK_EASING_LINEAR, (uint8_t)(texture_slot & 0x1Fu));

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

wui_tk_status wui_tk_scene_reset(wui_tk_scene *scene, wui_tk_rect2f viewport) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    scene->viewport = viewport;
    return stream_reset(stream_from_scene(scene));
}

void wui_tk_scene_destroy(wui_tk_scene *scene) {
    if (!scene) {
        return;
    }
    stream_destroy(stream_from_scene(scene));
    memset(scene, 0, sizeof(*scene));
}

bool wui_tk_scene_is_valid(const wui_tk_scene *scene) {
    return scene != NULL && scene->overflow == 0u &&
           scene->clip_depth == 0u && scene->xform_depth == 0u;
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
        if (!WUI_TK_GROW(dst->clips, dst->clip_cap, dst->clip_count + 1u)) {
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
        if (!WUI_TK_GROW(dst->xforms, dst->xform_cap, dst->xform_count + 1u)) {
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

    /* 3. Copy sidecar buffers (text, points, waveforms) and track rebase offsets. */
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

    uint32_t waveform_base = dst->waveform_count;
    if (slice->waveform_count > 0u) {
        if (slice->waveform_count > 65535u - dst->waveform_count ||
            !WUI_TK_GROW(dst->waveforms, dst->waveform_cap, dst->waveform_count + slice->waveform_count)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OVERFLOW;
        }
        memcpy(dst->waveforms + waveform_base, slice->waveforms,
               (size_t)slice->waveform_count * sizeof(*dst->waveforms));
        dst->waveform_count += slice->waveform_count;
    }

    /* 4. Append logical ops and rebase slot indices + sidecar offsets. */
    if (slice->op_count > 0u) {
        if (slice->op_count > UINT32_MAX - dst->op_count ||
            !WUI_TK_GROW(dst->ops, dst->op_cap, dst->op_count + slice->op_count)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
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
            } else if (op.kind == WUI_TK_OP_WAVEFORM) {
                op.data_offset += waveform_base;
            }
            dst->ops[dst->op_count++] = op;
        }
    }

    /* 5. Append GPU instances with O(1) slot rebasing (zero coordinate rewrites). */
    if (slice->instance_count > 0u) {
        if (slice->instance_count > UINT32_MAX - dst->instance_count ||
            !WUI_TK_GROW(dst->instances, dst->instance_cap, dst->instance_count + slice->instance_count)) {
            dst->overflow = 1u;
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        for (uint32_t i = 0u; i < slice->instance_count; i++) {
            wui_tk_instance inst = slice->instances[i];
            inst.clip_slot = clamp_slot_u8(
                remap_slot(inst.clip_slot, dst_clip_root, clip_remap_base, slice->clip_count));
            inst.transform_slot = clamp_slot_u8(
                remap_slot(inst.transform_slot, dst_xform_root, xform_remap_base, slice->xform_count));
            if (wui_tk_unpack_primitive_kind(inst.kind_and_corners) == WUI_TK_PRIM_WAVEFORM_RECT) {
                inst.uv_min_x = (uint16_t)(inst.uv_min_x + waveform_base);
            }
            dst->instances[dst->instance_count++] = inst;
        }
    }

    /* 6. Propagate translated damage bounds to dst. */
    if (wui_tk_damage_is_all(&slice->damage)) {
        wui_tk_damage_add_all(&dst->damage);
    } else {
        wui_tk_vec2i idelta = wui_tk_vec2i_make((int32_t)roundf(offset.x), (int32_t)roundf(offset.y));
        bool has_clip_box = !wui_tk_rect2f_is_empty(clip_bounds);
        wui_tk_rect2i clip_i = has_clip_box
            ? wui_tk_rect2i_make(
                  floor_i32(clip_bounds.x), floor_i32(clip_bounds.y),
                  ceil_i32(clip_bounds.x + clip_bounds.width) - floor_i32(clip_bounds.x),
                  ceil_i32(clip_bounds.y + clip_bounds.height) - floor_i32(clip_bounds.y))
            : wui_tk_rect2i_make(0, 0, 0, 0);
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

wui_tk_status wui_tk_scene_add_playhead_cap(
    wui_tk_scene *scene, wui_tk_vec2f top_center, float width_px, float height_px, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_playhead_cap(stream_from_scene(scene), top_center, width_px, height_px, color);
}

wui_tk_status wui_tk_scene_add_linear_gradient(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_vec2f p0, wui_tk_vec2f p1,
    wui_tk_color color0, wui_tk_color color1) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_linear_gradient(stream_from_scene(scene), rect, p0, p1, color0, color1);
}

wui_tk_status wui_tk_scene_add_radial_gradient(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_vec2f center, float radius_px,
    wui_tk_color color0, wui_tk_color color1) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_radial_gradient(
        stream_from_scene(scene), rect, center, radius_px, color0, color1);
}

wui_tk_status wui_tk_scene_add_path(
    wui_tk_scene *scene, const wui_tk_vec2f *points, uint32_t count,
    bool closed, bool filled, float stroke_width_px, wui_tk_color color) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_path(
        stream_from_scene(scene), points, count, closed, filled, stroke_width_px, color);
}

wui_tk_status wui_tk_scene_add_waveform(
    wui_tk_scene *scene, wui_tk_rect2f rect, wui_tk_waveform_draw draw,
    wui_tk_color color, float gain_scale) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_waveform(stream_from_scene(scene), rect, draw, color, gain_scale);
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
    uint8_t slot = (uint8_t)(WUI_TK_TEX_SLOT_FIRST_DYNAMIC +
                             ((image.index > 0u ? (image.index - 1u) : 0u) %
                              (WUI_TK_TEX_SLOT_PROGRAM_MONITOR - WUI_TK_TEX_SLOT_FIRST_DYNAMIC)));
    return stream_add_image_common(
        stream_from_scene(scene), rect, image, slot, 0u, false, uv, tint, radius_px, linear_filter);
}

wui_tk_status wui_tk_scene_add_external_image(
    wui_tk_scene *scene, wui_tk_rect2f rect, uint16_t texture_slot, uint32_t array_layer,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_image_common(
        stream_from_scene(scene), rect, wui_tk_image_handle_nil(),
        texture_slot, array_layer, true, uv, tint, radius_px, linear_filter);
}

wui_tk_status wui_tk_scene_add_instance(wui_tk_scene *scene, wui_tk_instance inst) {
    if (!scene) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_instance(stream_from_scene(scene), inst);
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

wui_tk_status wui_tk_slice_add_playhead_cap(
    wui_tk_slice *slice, wui_tk_vec2f top_center, float width_px, float height_px, wui_tk_color color) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_playhead_cap(stream_from_slice(slice), top_center, width_px, height_px, color);
}

wui_tk_status wui_tk_slice_add_linear_gradient(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_vec2f p0, wui_tk_vec2f p1,
    wui_tk_color color0, wui_tk_color color1) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_linear_gradient(stream_from_slice(slice), rect, p0, p1, color0, color1);
}

wui_tk_status wui_tk_slice_add_radial_gradient(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_vec2f center, float radius_px,
    wui_tk_color color0, wui_tk_color color1) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_radial_gradient(
        stream_from_slice(slice), rect, center, radius_px, color0, color1);
}

wui_tk_status wui_tk_slice_add_path(
    wui_tk_slice *slice, const wui_tk_vec2f *points, uint32_t count,
    bool closed, bool filled, float stroke_width_px, wui_tk_color color) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_path(
        stream_from_slice(slice), points, count, closed, filled, stroke_width_px, color);
}

wui_tk_status wui_tk_slice_add_waveform(
    wui_tk_slice *slice, wui_tk_rect2f rect, wui_tk_waveform_draw draw,
    wui_tk_color color, float gain_scale) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_waveform(stream_from_slice(slice), rect, draw, color, gain_scale);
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
    uint8_t slot = (uint8_t)(WUI_TK_TEX_SLOT_FIRST_DYNAMIC +
                             ((image.index > 0u ? (image.index - 1u) : 0u) %
                              (WUI_TK_TEX_SLOT_PROGRAM_MONITOR - WUI_TK_TEX_SLOT_FIRST_DYNAMIC)));
    return stream_add_image_common(
        stream_from_slice(slice), rect, image, slot, 0u, false, uv, tint, radius_px, linear_filter);
}

wui_tk_status wui_tk_slice_add_external_image(
    wui_tk_slice *slice, wui_tk_rect2f rect, uint16_t texture_slot, uint32_t array_layer,
    wui_tk_rect2f uv, wui_tk_color tint, float radius_px, bool linear_filter) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_image_common(
        stream_from_slice(slice), rect, wui_tk_image_handle_nil(),
        texture_slot, array_layer, true, uv, tint, radius_px, linear_filter);
}

wui_tk_status wui_tk_slice_add_instance(wui_tk_slice *slice, wui_tk_instance inst) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    return stream_add_instance(stream_from_slice(slice), inst);
}

wui_tk_status wui_tk_slice_add_glyph_audit(
    wui_tk_slice *slice,
    wui_tk_slice_glyph_audit entry) {
    if (!slice) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!WUI_TK_GROW(slice->glyph_audits, slice->glyph_audit_cap, slice->glyph_audit_count + 1u)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    slice->glyph_audits[slice->glyph_audit_count++] = entry;
    return WUI_TK_OK;
}

static wui_tk_str lookup_op_text(const char *text_buf, uint32_t text_len, const wui_tk_scene_op *op) {
    if (!text_buf || !op || op->kind != WUI_TK_OP_TEXT_RUN ||
        op->data_offset > text_len || op->data_count > text_len - op->data_offset) {
        return wui_tk_str_from(NULL, 0);
    }
    return wui_tk_str_from(text_buf + op->data_offset, op->data_count);
}

wui_tk_str wui_tk_scene_op_text(const wui_tk_scene *scene, const wui_tk_scene_op *op) {
    if (!scene) {
        return wui_tk_str_from(NULL, 0);
    }
    return lookup_op_text(scene->text_buf, scene->text_len, op);
}

wui_tk_str wui_tk_slice_op_text(const wui_tk_slice *slice, const wui_tk_scene_op *op) {
    if (!slice) {
        return wui_tk_str_from(NULL, 0);
    }
    return lookup_op_text(slice->text_buf, slice->text_len, op);
}
