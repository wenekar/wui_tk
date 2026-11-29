/* SIMD-accelerated CPU scene rasterizer for wui_tk_scene. */

#include "wui_tk/anim.h"
#include "wui_tk/render.h"
#include "render/cpu/blend.h"
#include "render/cpu/isa.h"
#include "render/cpu/kernels.h"
#include "scene/shadow.h"
#include "scene/shape_math.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define WUI_TK_CPU_CHUNK 256

static float clampf01(float v) {
    if (!(v > 0.0f)) {
        return 0.0f;
    }
    if (v >= 1.0f) {
        return 1.0f;
    }
    return v;
}

static uint8_t quantize_cov_f(float v) {
    if (!(v > 0.0f)) {
        return 0u;
    }
    if (v >= 1.0f) {
        return 255u;
    }
    return (uint8_t)(v * 255.0f + 0.5f);
}

static int32_t floor_i32(float v) {
    int32_t i = (int32_t)v;
    return v < (float)i ? (i - 1) : i;
}

static int32_t ceil_i32(float v) {
    int32_t i = (int32_t)v;
    return v > (float)i ? (i + 1) : i;
}

static float select_corner_radius(float px, float py, uint8_t mask, float radius) {
    uint8_t bit = (py < 0.0f)
        ? ((px < 0.0f) ? 1u : 2u)
        : ((px < 0.0f) ? 8u : 4u);
    return (mask & bit) != 0u ? radius : 0.0f;
}

static float sd_rounded_box(float px, float py, float hx, float hy, uint8_t mask, float radius) {
    float min_h = hx < hy ? hx : hy;
    float r = select_corner_radius(px, py, mask, radius);
    if (r > min_h) {
        r = min_h;
    }
    float qx = fabsf(px) - hx + r;
    float qy = fabsf(py) - hy + r;
    float max_q = qx > qy ? qx : qy;
    float in_d = max_q < 0.0f ? max_q : 0.0f;
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    return in_d + sqrtf(ox * ox + oy * oy) - r;
}

static float sd_segment(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax;
    float pay = py - ay;
    float bax = bx - ax;
    float bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = denom > 1e-6f ? clampf01((pax * bax + pay * bay) / denom) : 0.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return sqrtf(dx * dx + dy * dy);
}

static float sd_playhead_cap(float px, float py, float hx, float hy) {
    float w = hx > 0.5f ? hx : 0.5f;
    float h = hy > 0.5f ? hy : 0.5f;
    float sy = -h + 2.0f * h * 0.52f;
    float vx[5] = { -w, w, w, 0.0f, -w };
    float vy[5] = { -h, -h, sy, h, sy };
    float min_d2 = (px - vx[0]) * (px - vx[0]) + (py - vy[0]) * (py - vy[0]);
    float winding = 1.0f;
    int prev = 4;
    for (int i = 0; i < 5; i++) {
        float ex = vx[prev] - vx[i];
        float ey = vy[prev] - vy[i];
        float rx = px - vx[i];
        float ry = py - vy[i];
        float len2 = ex * ex + ey * ey;
        if (len2 < 1e-6f) {
            len2 = 1e-6f;
        }
        float t = clampf01((rx * ex + ry * ey) / len2);
        float dx = rx - ex * t;
        float dy = ry - ey * t;
        float d2 = dx * dx + dy * dy;
        if (d2 < min_d2) {
            min_d2 = d2;
        }
        bool c0 = py >= vy[i];
        bool c1 = py < vy[prev];
        bool c2 = ex * ry > ey * rx;
        if ((c0 && c1 && c2) || (!c0 && !c1 && !c2)) {
            winding = -winding;
        }
        prev = i;
    }
    return winding * sqrtf(min_d2);
}

static float shadow_erf(float x) {
    float s = x < 0.0f ? -1.0f : (x > 0.0f ? 1.0f : 0.0f);
    float a = fabsf(x);
    float poly = 1.0f + (0.278393f + (0.230389f + 0.078108f * (a * a)) * a) * a;
    float sq = poly * poly;
    return s - s / (sq * sq);
}

static uint8_t sample_atlas_cov(const wui_tk_glyph_atlas_view *atlas, uint8_t corner_mask, float u, float v) {
    if (!atlas || atlas->width == 0u || atlas->height == 0u) {
        return 0u;
    }
    int32_t ax = floor_i32(u * (float)atlas->width);
    int32_t ay = floor_i32(v * (float)atlas->height);
    if (ax < 0) ax = 0;
    if (ay < 0) ay = 0;
    if (ax >= (int32_t)atlas->width) ax = (int32_t)atlas->width - 1;
    if (ay >= (int32_t)atlas->height) ay = (int32_t)atlas->height - 1;

    if ((corner_mask == 1u || corner_mask == 2u) && atlas->rgba8_pixels.data && atlas->rgba8_pixels.len > 0u) {
        size_t row_bytes = (size_t)atlas->width * 4u;
        size_t stride = atlas->rgba8_stride_bytes >= row_bytes ? (size_t)atlas->rgba8_stride_bytes : row_bytes;
        size_t off = (size_t)ay * stride + (size_t)ax * 4u;
        if (off + 4u <= atlas->rgba8_pixels.len) {
            if (corner_mask == 2u) {
                const uint8_t *p = atlas->rgba8_pixels.data + off;
                return (uint8_t)(((unsigned int)p[0] * 77u + (unsigned int)p[1] * 150u + (unsigned int)p[2] * 29u) >> 8);
            }
            return atlas->rgba8_pixels.data[off + 3u];
        }
    }

    if (atlas->pixels.len == 0u || !atlas->pixels.data) {
        return 0u;
    }
    uint32_t bpp = atlas->format == WUI_TK_GLYPH_ATLAS_R8 ? 1u : 4u;
    size_t row_bytes = (size_t)atlas->width * (size_t)bpp;
    size_t stride = atlas->stride_bytes >= row_bytes ? (size_t)atlas->stride_bytes : row_bytes;
    size_t off = (size_t)ay * stride + (size_t)ax * (size_t)bpp;
    if (off + bpp > atlas->pixels.len) {
        return 0u;
    }
    if (bpp == 1u) {
        return atlas->pixels.data[off];
    }
    return atlas->pixels.data[off + 3u];
}

static wui_tk_rect2i compute_instance_bounds_px(
    wui_tk_rect2f local_box, float pad, wui_tk_xform xf,
    wui_tk_clip_rect clip, float dpr, wui_tk_rect2i target_clip) {
    float x0 = local_box.x - pad;
    float y0 = local_box.y - pad;
    float x1 = local_box.x + local_box.width + pad;
    float y1 = local_box.y + local_box.height + pad;
    wui_tk_vec2f pts[4] = {
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(x0, y0)),
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(x1, y0)),
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(x1, y1)),
        wui_tk_xform_apply(xf, wui_tk_vec2f_make(x0, y1)),
    };
    float min_x = pts[0].x, max_x = pts[0].x;
    float min_y = pts[0].y, max_y = pts[0].y;
    for (int i = 1; i < 4; i++) {
        if (pts[i].x < min_x) min_x = pts[i].x;
        if (pts[i].x > max_x) max_x = pts[i].x;
        if (pts[i].y < min_y) min_y = pts[i].y;
        if (pts[i].y > max_y) max_y = pts[i].y;
    }
    if (min_x < clip.min_x) min_x = clip.min_x;
    if (min_y < clip.min_y) min_y = clip.min_y;
    if (max_x > clip.max_x) max_x = clip.max_x;
    if (max_y > clip.max_y) max_y = clip.max_y;
    if (max_x <= min_x || max_y <= min_y) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    wui_tk_rect2i px_rect = wui_tk_rect2i_make(
        floor_i32(min_x * dpr) - 1,
        floor_i32(min_y * dpr) - 1,
        ceil_i32(max_x * dpr) - floor_i32(min_x * dpr) + 2,
        ceil_i32(max_y * dpr) - floor_i32(min_y * dpr) + 2);
    return wui_tk_rect2i_intersect(px_rect, target_clip);
}

static void paint_cpu_instance(
    const struct wui_tk_render_kernels *k,
    const wui_tk_scene *scene,
    const wui_tk_glyph_atlas_view *atlas,
    uint32_t *px,
    int32_t stride_px,
    wui_tk_rect2i target_clip,
    float dpr,
    uint32_t frame_time_ms,
    const wui_tk_instance *inst) {
    uint8_t kind = (uint8_t)wui_tk_unpack_primitive_kind(inst->kind_and_corners);
    uint8_t corner_mask = wui_tk_unpack_corner_mask(inst->kind_and_corners);
    wui_tk_easing easing = wui_tk_unpack_easing(inst->easing_and_texture);

    float t = 1.0f;
    if (inst->anim_duration_ms > 0u) {
        int32_t elapsed = (int32_t)(frame_time_ms - inst->anim_start_ms);
        if (elapsed < 0) elapsed = 0;
        t = clampf01((float)elapsed / (float)inst->anim_duration_ms);
    }
    float eased = wui_tk_easing_eval(easing, t);
    float color_t = clampf01(eased);

    wui_tk_color fill = wui_tk_color_lerp(inst->fill_from, inst->fill_to, color_t);
    wui_tk_color border = wui_tk_color_lerp(inst->border_from, inst->border_to, color_t);

    wui_tk_xform xf = inst->transform_slot < scene->xform_count
        ? scene->xforms[inst->transform_slot]
        : wui_tk_xform_identity();
    wui_tk_clip_rect clip = inst->clip_slot < scene->clip_count
        ? scene->clips[inst->clip_slot]
        : (wui_tk_clip_rect){ 0.0f, 0.0f, 32768.0f, 32768.0f };

    float opacity = wui_tk_xform_opacity(xf);
    fill = wui_tk_color_with_alpha(fill, opacity);
    border = wui_tk_color_with_alpha(border, opacity);
    if (fill.a == 0u && border.a == 0u) {
        return;
    }

    float radius_px = wui_tk_from_fixed_q4(inst->radius_q4);
    float border_px = wui_tk_from_fixed_q4(inst->border_width_q4);
    float angle_deg = (float)inst->angle_from_deg2 * 2.0f +
                      ((float)inst->angle_to_deg2 * 2.0f - (float)inst->angle_from_deg2 * 2.0f) * eased;

    float box_x = inst->x + inst->delta_x * (1.0f - eased);
    float box_y = inst->y + inst->delta_y * (1.0f - eased);
    float box_w = inst->width > 0.0f ? inst->width : 0.0f;
    float box_h = inst->height > 0.0f ? inst->height : 0.0f;
    float hx = box_w * 0.5f;
    float hy = box_h * 0.5f;
    float cx = box_x + hx;
    float cy = box_y + hy;

    float pad = 0.0f;
    if (kind == WUI_TK_PRIM_SHADOW) {
        pad = (border_px > 1.0f ? border_px : 1.0f) * 2.5f;
    } else if (kind == WUI_TK_PRIM_SOLID_RECT || kind == WUI_TK_PRIM_CHEVRON ||
               kind == WUI_TK_PRIM_SPINNER || kind == WUI_TK_PRIM_PLAYHEAD_CAP) {
        pad = 1.0f;
    }

    wui_tk_rect2i vis = compute_instance_bounds_px(
        wui_tk_rect2f_make(box_x, box_y, box_w, box_h), pad, xf, clip, dpr, target_clip);
    if (wui_tk_rect2i_is_empty(vis)) {
        return;
    }

    float a00 = 1.0f + xf.xx;
    float a01 = xf.xy;
    float a10 = xf.yx;
    float a11 = 1.0f + xf.yy;
    float sx = sqrtf(a00 * a00 + a10 * a10);
    float sy = sqrtf(a01 * a01 + a11 * a11);
    float min_scale = sx < sy ? sx : sy;
    if (min_scale < 0.001f) min_scale = 0.001f;
    float eff_dpr = (dpr > 0.5f ? dpr : 0.5f) * min_scale;

    /* Fast path: unrotated axis-aligned opaque/translucent rect with no border or radius. */
    if (kind == WUI_TK_PRIM_SOLID_RECT && radius_px <= 0.0f && border_px <= 0.0f &&
        fabsf(angle_deg) <= 0.01f && xf.xy == 0.0f && xf.yx == 0.0f) {
        wui_tk_vec2f p0 = wui_tk_xform_apply(xf, wui_tk_vec2f_make(box_x, box_y));
        wui_tk_vec2f p1 = wui_tk_xform_apply(xf, wui_tk_vec2f_make(box_x + box_w, box_y + box_h));
        if (p0.x >= clip.min_x && p0.y >= clip.min_y && p1.x <= clip.max_x && p1.y <= clip.max_y) {
            int32_t rx0 = (int32_t)floorf(p0.x * dpr + 0.5f);
            int32_t ry0 = (int32_t)floorf(p0.y * dpr + 0.5f);
            int32_t rx1 = (int32_t)floorf(p1.x * dpr + 0.5f);
            int32_t ry1 = (int32_t)floorf(p1.y * dpr + 0.5f);
            wui_tk_rect2i r = wui_tk_rect2i_intersect(
                wui_tk_rect2i_make(rx0, ry0, rx1 - rx0, ry1 - ry0), target_clip);
            if (!wui_tk_rect2i_is_empty(r)) {
                uint32_t fill_argb = wui_tk_color_to_argb32(fill);
                uint32_t opaque_argb = fill_argb | 0xFF000000u;
                for (int32_t y = r.y; y < r.y + r.height; y++) {
                    k->blend_rect(px + (size_t)y * (size_t)stride_px + r.x,
                                  r.width, opaque_argb, fill.a);
                }
                return;
            }
        }
    }

    float uv_min_x = wui_tk_from_unorm16(inst->uv_min_x);
    float uv_min_y = wui_tk_from_unorm16(inst->uv_min_y);
    float uv_max_x = wui_tk_from_unorm16(inst->uv_max_x);
    float uv_max_y = wui_tk_from_unorm16(inst->uv_max_y);

    uint32_t fill_opaque = wui_tk_color_to_argb32(fill) | 0xFF000000u;
    uint32_t border_opaque = wui_tk_color_to_argb32(border) | 0xFF000000u;
    uint8_t cov_buf[WUI_TK_CPU_CHUNK];
    uint8_t border_cov_buf[WUI_TK_CPU_CHUNK];

    int32_t y_end = vis.y + vis.height;
    int32_t x_end = vis.x + vis.width;

    for (int32_t py = vis.y; py < y_end; py++) {
        uint32_t *row = px + (size_t)py * (size_t)stride_px;
        float wy = ((float)py + 0.5f) / dpr;

        for (int32_t px0 = vis.x; px0 < x_end; px0 += WUI_TK_CPU_CHUNK) {
            int32_t n = x_end - px0;
            if (n > WUI_TK_CPU_CHUNK) {
                n = WUI_TK_CPU_CHUNK;
            }
            bool any_border = false;

            for (int32_t j = 0; j < n; j++) {
                float wx = ((float)(px0 + j) + 0.5f) / dpr;
                cov_buf[j] = 0u;
                border_cov_buf[j] = 0u;

                if (wx < clip.min_x || wx > clip.max_x || wy < clip.min_y || wy > clip.max_y) {
                    continue;
                }
                float dx0 = wx - clip.min_x;
                float dx1 = clip.max_x - wx;
                float dy0 = wy - clip.min_y;
                float dy1 = clip.max_y - wy;
                float min_cd = dx0 < dx1 ? dx0 : dx1;
                if (dy0 < min_cd) min_cd = dy0;
                if (dy1 < min_cd) min_cd = dy1;
                float clip_alpha = clampf01(min_cd * (dpr > 0.5f ? dpr : 0.5f) + 0.5f);
                if (clip_alpha <= 0.001f) {
                    continue;
                }

                wui_tk_vec2f pre = wui_tk_xform_inverse_apply(xf, wui_tk_vec2f_make(wx, wy));
                float lx = pre.x - cx;
                float ly = pre.y - cy;

                if (kind == WUI_TK_PRIM_SOLID_RECT || kind == WUI_TK_PRIM_TEXTURED) {
                    float rx = lx, ry = ly;
                    if (kind == WUI_TK_PRIM_SOLID_RECT && fabsf(angle_deg) > 0.01f) {
                        float rad = angle_deg * (3.14159265f / 180.0f);
                        float cs = cosf(rad);
                        float sn = sinf(rad);
                        rx = cs * lx + sn * ly;
                        ry = -sn * lx + cs * ly;
                    }
                    float d = sd_rounded_box(rx, ry, hx, hy, corner_mask, radius_px);
                    float outer_cov = clampf01(0.5f - d * eff_dpr) * clip_alpha;
                    if (outer_cov <= 0.0f) {
                        continue;
                    }
                    if (border_px > 0.0f && border.a > 0u) {
                        float stroke_mix = clampf01(0.5f + (d + border_px) * eff_dpr);
                        float fill_a = ((float)fill.a / 255.0f) * (1.0f - stroke_mix) * outer_cov;
                        float bord_a = ((float)border.a / 255.0f) * stroke_mix * outer_cov;
                        cov_buf[j] = quantize_cov_f(fill_a);
                        border_cov_buf[j] = quantize_cov_f(bord_a);
                        if (border_cov_buf[j] > 0u) {
                            any_border = true;
                        }
                    } else {
                        cov_buf[j] = quantize_cov_f(((float)fill.a / 255.0f) * outer_cov);
                    }
                } else if (kind == WUI_TK_PRIM_GLYPH) {
                    if (lx < -hx || lx > hx || ly < -hy || ly > hy) {
                        continue;
                    }
                    float nx = box_w > 1e-5f ? ((lx + hx) / box_w) : 0.0f;
                    float ny = box_h > 1e-5f ? ((ly + hy) / box_h) : 0.0f;
                    float u = uv_min_x + (uv_max_x - uv_min_x) * nx;
                    float v = uv_min_y + (uv_max_y - uv_min_y) * ny;
                    uint8_t gcov = sample_atlas_cov(atlas, corner_mask, u, v);
                    cov_buf[j] = quantize_cov_f(
                        ((float)fill.a / 255.0f) * ((float)gcov / 255.0f) * clip_alpha);
                } else if (kind == WUI_TK_PRIM_SHADOW) {
                    float blur_sigma = border_px * 0.5f;
                    if (blur_sigma < 0.5f) blur_sigma = 0.5f;
                    float d = sd_rounded_box(lx, ly, hx, hy, corner_mask, radius_px);
                    float falloff = clampf01(0.5f * (1.0f - shadow_erf(d / (blur_sigma * 1.41421356f))));
                    cov_buf[j] = quantize_cov_f(((float)fill.a / 255.0f) * falloff * clip_alpha);
                } else if (kind == WUI_TK_PRIM_CHEVRON) {
                    float rad = angle_deg * (3.14159265f / 180.0f);
                    float cs = cosf(rad);
                    float sn = sinf(rad);
                    float rx = cs * lx + sn * ly;
                    float ry = -sn * lx + cs * ly;
                    float arm = (hx < hy ? hx : hy) * 0.72f;
                    float d0 = sd_segment(rx, ry, -arm * 0.48f, -arm * 0.88f, arm * 0.48f, 0.0f);
                    float d1 = sd_segment(rx, ry, arm * 0.48f, 0.0f, -arm * 0.48f, arm * 0.88f);
                    float stroke_half = (border_px > 1.2f ? border_px : 1.2f) * 0.5f;
                    float d = (d0 < d1 ? d0 : d1) - stroke_half;
                    float cov = clampf01(0.5f - d * eff_dpr) * clip_alpha;
                    cov_buf[j] = quantize_cov_f(((float)fill.a / 255.0f) * cov);
                } else if (kind == WUI_TK_PRIM_SPINNER) {
                    float sw = border_px > 1.8f ? border_px : 1.8f;
                    float min_h = hx < hy ? hx : hy;
                    float ring_r = min_h - sw * 0.5f;
                    if (ring_r < 1.0f) ring_r = 1.0f;
                    float phase = (float)(frame_time_ms % 1000u) * 0.0062831853f;
                    float cs = cosf(phase);
                    float sn = sinf(phase);
                    float rx = fabsf(cs * lx + sn * ly);
                    float ry = -sn * lx + cs * ly;
                    const float ax = 0.81915204f;
                    const float ay = -0.57357644f;
                    float d_ring;
                    if (ay * rx > ax * ry) {
                        float dx = rx - ax * ring_r;
                        float dy = ry - ay * ring_r;
                        d_ring = sqrtf(dx * dx + dy * dy);
                    } else {
                        d_ring = fabsf(sqrtf(rx * rx + ry * ry) - ring_r);
                    }
                    float d = d_ring - sw * 0.5f;
                    float cov = clampf01(0.5f - d * eff_dpr) * clip_alpha;
                    cov_buf[j] = quantize_cov_f(((float)fill.a / 255.0f) * cov);
                } else if (kind == WUI_TK_PRIM_PLAYHEAD_CAP) {
                    float d = sd_playhead_cap(lx, ly, hx, hy);
                    float cov = clampf01(0.5f - d * eff_dpr) * clip_alpha;
                    cov_buf[j] = quantize_cov_f(((float)fill.a / 255.0f) * cov);
                }
            }

            k->blend_any(row + px0, cov_buf, n, fill_opaque);
            if (any_border) {
                k->blend_any(row + px0, border_cov_buf, n, border_opaque);
            }
        }
    }
}

static void paint_cpu_gradient_op(
    const wui_tk_scene *scene,
    uint32_t *px,
    int32_t stride_px,
    wui_tk_rect2i target_clip,
    float dpr,
    const wui_tk_scene_op *op) {
    wui_tk_xform xf = op->xform_slot < scene->xform_count
        ? scene->xforms[op->xform_slot]
        : wui_tk_xform_identity();
    wui_tk_clip_rect clip = op->clip_slot < scene->clip_count
        ? scene->clips[op->clip_slot]
        : (wui_tk_clip_rect){ 0.0f, 0.0f, 32768.0f, 32768.0f };
    wui_tk_rect2i vis = compute_instance_bounds_px(op->bounds, 0.0f, xf, clip, dpr, target_clip);
    if (wui_tk_rect2i_is_empty(vis)) {
        return;
    }

    float opacity = wui_tk_xform_opacity(xf);
    float dx = op->param2 - op->param0;
    float dy = op->param3 - op->param1;
    float len2 = dx * dx + dy * dy;

    for (int32_t py = vis.y; py < vis.y + vis.height; py++) {
        uint32_t *row = px + (size_t)py * (size_t)stride_px;
        float wy = ((float)py + 0.5f) / dpr;
        for (int32_t pxx = vis.x; pxx < vis.x + vis.width; pxx++) {
            float wx = ((float)pxx + 0.5f) / dpr;
            if (wx < clip.min_x || wx > clip.max_x || wy < clip.min_y || wy > clip.max_y) {
                continue;
            }
            wui_tk_vec2f p = wui_tk_xform_inverse_apply(xf, wui_tk_vec2f_make(wx, wy));
            if (p.x < op->bounds.x || p.x > op->bounds.x + op->bounds.width ||
                p.y < op->bounds.y || p.y > op->bounds.y + op->bounds.height) {
                continue;
            }
            float t = 0.0f;
            if (op->kind == WUI_TK_OP_LINEAR_GRADIENT) {
                if (len2 > 1e-6f) {
                    t = clampf01(((p.x - op->param0) * dx + (p.y - op->param1) * dy) / len2);
                }
            } else {
                float r = op->param2 > 1e-6f ? op->param2 : 1.0f;
                float rx = p.x - op->param0;
                float ry = p.y - op->param1;
                t = clampf01(sqrtf(rx * rx + ry * ry) / r);
            }
            wui_tk_color c = wui_tk_color_with_alpha(
                wui_tk_color_lerp(op->color0, op->color1, t), opacity);
            if (c.a > 0u) {
                uint32_t fg = wui_tk_color_to_argb32(c) | 0xFF000000u;
                row[pxx] = wui_tk_blend_px(fg, row[pxx], c.a);
            }
        }
    }
}

wui_tk_status wui_tk_render_scene_cpu(
    const wui_tk_scene *scene,
    const wui_tk_glyph_atlas_view *atlas,
    struct wui_tk_font_system *fonts,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms) {
    (void)fonts;
    if (!scene || !out_xrgb || width <= 0 || height <= 0 || stride_pixels < width) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!wui_tk_scene_is_valid(scene)) {
        return WUI_TK_ERR_VALIDATION;
    }

    wui_tk_rect2i target = wui_tk_rect2i_make(0, 0, width, height);
    if (!wui_tk_rect2i_is_empty(paint_clip)) {
        target = wui_tk_rect2i_intersect(target, paint_clip);
        if (wui_tk_rect2i_is_empty(target)) {
            return WUI_TK_OK;
        }
    }

    float safe_dpr = dpr > 0.0f ? dpr : 1.0f;
    int isa = wui_tk_render_isa_resolve(WUI_TK_ISA_AUTO);
    const struct wui_tk_render_kernels *k = wui_tk_render_kernels_for(isa);
    wui_tk_srgb_ensure_luts();

    uint32_t clear_word = wui_tk_color_to_argb32(clear);
    for (int32_t y = target.y; y < target.y + target.height; y++) {
        k->fill(out_xrgb + (size_t)y * (size_t)stride_pixels + target.x, target.width, clear_word);
    }

    for (uint32_t i = 0u; i < scene->instance_count; i++) {
        paint_cpu_instance(k, scene, atlas, out_xrgb, stride_pixels, target,
                           safe_dpr, frame_time_ms, &scene->instances[i]);
    }

    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (op->kind == WUI_TK_OP_LINEAR_GRADIENT || op->kind == WUI_TK_OP_RADIAL_GRADIENT) {
            paint_cpu_gradient_op(scene, out_xrgb, stride_pixels, target, safe_dpr, op);
        }
    }

    return WUI_TK_OK;
}

wui_tk_status wui_tk_render_scene_cpu_rgba8(
    const wui_tk_scene *scene,
    const wui_tk_glyph_atlas_view *atlas,
    struct wui_tk_font_system *fonts,
    uint8_t *out_rgba8,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    wui_tk_rect2i paint_clip,
    wui_tk_color clear,
    float dpr,
    uint32_t frame_time_ms) {
    if (!scene || !out_rgba8 || width <= 0 || height <= 0 || stride_bytes < width * 4) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if ((size_t)width > SIZE_MAX / sizeof(uint32_t) ||
        (size_t)height > SIZE_MAX / ((size_t)width * sizeof(uint32_t))) {
        return WUI_TK_ERR_OVERFLOW;
    }
    uint32_t *tmp = (uint32_t *)malloc((size_t)width * (size_t)height * sizeof(uint32_t));
    if (!tmp) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_status st = wui_tk_render_scene_cpu(
        scene, atlas, fonts, tmp, width, height, width, paint_clip, clear, dpr, frame_time_ms);
    if (st == WUI_TK_OK) {
        for (int32_t y = 0; y < height; y++) {
            uint8_t *dst = out_rgba8 + (size_t)y * (size_t)stride_bytes;
            const uint32_t *src = tmp + (size_t)y * (size_t)width;
            for (int32_t x = 0; x < width; x++) {
                wui_tk_color c = wui_tk_color_from_argb32(src[x]);
                dst[4 * x + 0] = c.r;
                dst[4 * x + 1] = c.g;
                dst[4 * x + 2] = c.b;
                dst[4 * x + 3] = c.a;
            }
        }
    }
    free(tmp);
    return st;
}
