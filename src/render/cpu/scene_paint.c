/* SIMD-accelerated CPU scene rasterizer for wui_tk_scene. */

#include "wui_tk/anim.h"
#include "wui_tk/font.h"
#include "wui_tk/render.h"
#include "wui_tk/unicode.h"
#include "render/cpu/blend.h"
#include "render/cpu/isa.h"
#include "render/cpu/kernels.h"
#include "render/cpu/pair_lut.h"
#include "scene/shadow.h"
#include "scene/shape_math.h"

#include <limits.h>
#include <math.h>
#ifndef _WIN32
#include <pthread.h>
#endif
#include <stdatomic.h>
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

    bool has_px_ops = false;
    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if ((op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS) != 0u) {
            has_px_ops = true;
        } else if (op->kind == WUI_TK_OP_LINEAR_GRADIENT ||
                   op->kind == WUI_TK_OP_RADIAL_GRADIENT) {
            paint_cpu_gradient_op(scene, out_xrgb, stride_pixels, target, safe_dpr, op);
        }
    }
    if (has_px_ops) {
        wui_tk_render_scene_cpu_clipped(
            scene, NULL, fonts, out_xrgb, width, height, stride_pixels, target);
    }

    return WUI_TK_OK;
}

/* ---- Pixel-space scene painting (wsap-framework parity) ---- */

static _Atomic(const struct wui_tk_render_kernels *) g_px_kernels_cache;

static const struct wui_tk_render_kernels *px_scene_kernels(void) {
    const struct wui_tk_render_kernels *k =
        atomic_load_explicit(&g_px_kernels_cache, memory_order_acquire);
    if (!k) {
        k = wui_tk_render_kernels_for(wui_tk_render_isa_resolve(WUI_TK_ISA_AUTO));
        atomic_store_explicit(&g_px_kernels_cache, k, memory_order_release);
    }
    return k;
}

#ifndef _WIN32
static _Thread_local wui_tk_pair_lut *g_px_luts_tls;
static pthread_key_t g_px_luts_key;
static pthread_once_t g_px_luts_once = PTHREAD_ONCE_INIT;
static bool g_px_luts_key_ok;

static void px_luts_destroy(void *p) {
    wui_tk_pair_lut_destroy((wui_tk_pair_lut *)p);
    free(p);
}

static void px_luts_key_init(void) {
    g_px_luts_key_ok = pthread_key_create(&g_px_luts_key, px_luts_destroy) == 0;
}

static wui_tk_pair_lut *px_luts_get(void) {
    if (g_px_luts_tls) {
        return g_px_luts_tls;
    }
    pthread_once(&g_px_luts_once, px_luts_key_init);
    if (!g_px_luts_key_ok) {
        return NULL;
    }
    size_t sz = (sizeof(wui_tk_pair_lut) + 63u) & ~(size_t)63u;
    wui_tk_pair_lut *luts = (wui_tk_pair_lut *)aligned_alloc(64, sz);
    if (!luts) {
        return NULL;
    }
    memset(luts, 0, sizeof(*luts));
    if (pthread_setspecific(g_px_luts_key, luts) != 0) {
        free(luts);
        return NULL;
    }
    g_px_luts_tls = luts;
    return luts;
}
#else
static wui_tk_pair_lut *px_luts_get(void) {
    return NULL;
}
#endif

static void px_blend_run(
    const struct wui_tk_render_kernels *k, uint32_t *dst, int32_t n,
    uint32_t color, uint8_t a) {
    if (n <= 0 || !a) {
        return;
    }
    if (a == 255u) {
        k->fill(dst, n, color | 0xFF000000u);
    } else {
        k->blend_rect(dst, n, color, a);
    }
}

static inline uint32_t px_blend_mode_word(uint8_t mode, uint32_t src, uint32_t dst) {
    unsigned sa = src >> 24;
    if (mode == WUI_TK_BLEND_NONE) {
        return src;
    }
    unsigned sr = (src >> 16) & 0xFFu;
    unsigned sg = (src >> 8) & 0xFFu;
    unsigned sb = src & 0xFFu;
    unsigned da = dst >> 24;
    unsigned dr = (dst >> 16) & 0xFFu;
    unsigned dg = (dst >> 8) & 0xFFu;
    unsigned db = dst & 0xFFu;
    unsigned pr = sr, pg = sg, pb = sb;
    if (mode == WUI_TK_BLEND_ALPHA || mode == WUI_TK_BLEND_ADDITIVE ||
        mode == WUI_TK_BLEND_MULTIPLY) {
        pr = (sr * sa + 127u) / 255u;
        pg = (sg * sa + 127u) / 255u;
        pb = (sb * sa + 127u) / 255u;
    }
    unsigned r, g, b, a;
    switch (mode) {
    case WUI_TK_BLEND_ADDITIVE:
        r = pr + dr; if (r > 255u) r = 255u;
        g = pg + dg; if (g > 255u) g = 255u;
        b = pb + db; if (b > 255u) b = 255u;
        a = sa + da; if (a > 255u) a = 255u;
        break;
    case WUI_TK_BLEND_MULTIPLY:
        r = (pr * dr + 127u) / 255u;
        g = (pg * dg + 127u) / 255u;
        b = (pb * db + 127u) / 255u;
        a = sa + (da * (255u - sa) + 127u) / 255u;
        break;
    case WUI_TK_BLEND_PREMUL:
    case WUI_TK_BLEND_ALPHA:
    default: {
        unsigned inv = 255u - sa;
        r = pr + (dr * inv + 127u) / 255u; if (r > 255u) r = 255u;
        g = pg + (dg * inv + 127u) / 255u; if (g > 255u) g = 255u;
        b = pb + (db * inv + 127u) / 255u; if (b > 255u) b = 255u;
        a = sa + (da * inv + 127u) / 255u;
        break;
    }
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void px_paint_rect(
    const struct wui_tk_render_kernels *k, uint32_t *px, int32_t stride,
    int32_t width, int32_t height, wui_tk_rect2i r, wui_tk_rect2i clip,
    uint32_t color, int alpha) {
    r = wui_tk_rect2i_intersect(r, clip);
    r = wui_tk_rect2i_intersect(r, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(r)) {
        return;
    }
    uint8_t a = alpha >= 0 ? (uint8_t)alpha : (uint8_t)(color >> 24);
    if (alpha >= 0) {
        color |= 0xFF000000u;
    }
    int32_t end_y = r.y + r.height;
    for (int32_t y = r.y; y < end_y; y++) {
        px_blend_run(k, px + (size_t)y * (size_t)stride + r.x, r.width, color, a);
    }
}

static void px_paint_rect_mode(
    uint32_t *px, int32_t stride, int32_t width, int32_t height,
    wui_tk_rect2i r, wui_tk_rect2i clip, uint32_t color, int alpha, uint8_t mode) {
    r = wui_tk_rect2i_intersect(r, clip);
    r = wui_tk_rect2i_intersect(r, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(r)) {
        return;
    }
    uint32_t a = alpha >= 0 ? (uint32_t)alpha : (color >> 24);
    color = (color & 0x00FFFFFFu) | (a << 24);
    for (int32_t y = r.y; y < r.y + r.height; y++) {
        uint32_t *row = px + (size_t)y * (size_t)stride;
        for (int32_t x = r.x; x < r.x + r.width; x++) {
            row[x] = px_blend_mode_word(mode, color, row[x]);
        }
    }
}

static inline uint8_t px_scale_cov(unsigned alpha, int cov) {
    return cov == 255 ? (uint8_t)alpha
                      : (uint8_t)((alpha * (unsigned)cov + 127u) / 255u);
}

static void px_paint_rounded_rect(
    const struct wui_tk_render_kernels *k, uint32_t *px, int32_t stride,
    int32_t width, int32_t height, wui_tk_rect2i r, int32_t radius,
    wui_tk_rect2i clip, uint32_t color) {
    if (radius <= 0) {
        px_paint_rect(k, px, stride, width, height, r, clip, color, -1);
        return;
    }
    wui_tk_rect2i visible = wui_tk_rect2i_intersect(r, clip);
    visible = wui_tk_rect2i_intersect(visible, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(visible)) {
        return;
    }
    unsigned alpha = color >> 24;
    if (!alpha) {
        return;
    }
    if (radius > r.width / 2) {
        radius = r.width / 2;
    }
    if (radius > r.height / 2) {
        radius = r.height / 2;
    }
    int64_t ctl_x = (int64_t)r.x + radius, ctl_y = (int64_t)r.y + radius;
    int64_t ctr_x = (int64_t)r.x + r.width - radius - 1;
    int64_t cbl_y = (int64_t)r.y + r.height - radius - 1;
    int32_t x0 = visible.x, x1 = visible.x + visible.width;
    int64_t left_end64 = ctl_x < x1 ? ctl_x : x1;
    int64_t band_start64 = ctl_x > x0 ? ctl_x : x0;
    int64_t band_end64 = ctr_x + 1 < x1 ? ctr_x + 1 : x1;
    int64_t right_start64 = ctl_x > ctr_x + 1 ? ctl_x : ctr_x + 1;
    if (right_start64 < x0) {
        right_start64 = x0;
    }
    int32_t left_end = (int32_t)left_end64;
    int32_t band_start = (int32_t)band_start64;
    int32_t band_end = (int32_t)band_end64;
    int32_t right_start = (int32_t)right_start64;
    uint32_t opaque = color | 0xFF000000u;
    uint8_t cov[WUI_TK_CPU_CHUNK];

    for (int32_t y = visible.y; y < visible.y + visible.height; y++) {
        uint32_t *row = px + (size_t)y * (size_t)stride;
        if (y >= ctl_y && y <= cbl_y) {
            px_blend_run(k, row + x0, x1 - x0, color, (uint8_t)alpha);
            continue;
        }
        for (int i = 0; i < 2; i++) {
            int32_t s = i ? right_start : x0;
            int32_t e = i ? x1 : left_end;
            while (s < e) {
                int32_t n = e - s < WUI_TK_CPU_CHUNK ? e - s : WUI_TK_CPU_CHUNK;
                for (int32_t j = 0; j < n; j++) {
                    cov[j] = px_scale_cov(alpha, wui_tk_shape_rrect_cov(
                        (float)(s + j), (float)y, (float)r.x, (float)r.y,
                        (float)r.width, (float)r.height, (float)radius));
                }
                k->blend_any(row + s, cov, n, opaque);
                s += n;
            }
        }
        if (band_end > band_start) {
            px_blend_run(k, row + band_start, band_end - band_start, color, (uint8_t)alpha);
        }
    }
}

static void px_paint_circle(
    const struct wui_tk_render_kernels *k, uint32_t *px, int32_t stride,
    int32_t width, int32_t height, wui_tk_rect2i bounds, int32_t radius,
    wui_tk_rect2i clip, uint32_t color, uint8_t alpha) {
    if (radius <= 0 || !alpha) {
        return;
    }
    wui_tk_rect2i visible = wui_tk_rect2i_intersect(bounds, clip);
    visible = wui_tk_rect2i_intersect(visible, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(visible)) {
        return;
    }
    float cx = (float)bounds.x + (float)radius - 0.5f;
    float cy = (float)bounds.y + (float)radius - 0.5f;
    uint32_t opaque = color | 0xFF000000u;
    uint8_t cov[WUI_TK_CPU_CHUNK];
    for (int32_t y = visible.y; y < visible.y + visible.height; y++) {
        uint32_t *row = px + (size_t)y * (size_t)stride;
        for (int32_t s = visible.x; s < visible.x + visible.width;) {
            int32_t n = (visible.x + visible.width) - s < WUI_TK_CPU_CHUNK
                ? (visible.x + visible.width) - s
                : WUI_TK_CPU_CHUNK;
            for (int32_t j = 0; j < n; j++) {
                cov[j] = px_scale_cov(alpha, wui_tk_shape_circle_cov(
                    (float)(s + j), (float)y, cx, cy, (float)radius));
            }
            k->blend_any(row + s, cov, n, opaque);
            s += n;
        }
    }
}

static void px_paint_shadow(
    const struct wui_tk_render_kernels *k, uint32_t *px, int32_t stride,
    int32_t width, int32_t height, wui_tk_rect2i painted, int32_t radius,
    int32_t blur, wui_tk_rect2i clip, uint32_t color) {
    uint8_t base = (uint8_t)(color >> 24);
    int32_t extent = wui_tk_shadow_extent(blur);
    if (!base || extent <= 0) {
        return;
    }
    wui_tk_rect2i box = wui_tk_rect2i_inset(painted, extent);
    if (wui_tk_rect2i_is_empty(box)) {
        return;
    }
    wui_tk_rect2i visible = wui_tk_rect2i_intersect(painted, clip);
    visible = wui_tk_rect2i_intersect(visible, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(visible)) {
        return;
    }
    uint32_t opaque = color | 0xFF000000u;
    uint8_t cov[WUI_TK_CPU_CHUNK];
    for (int32_t y = visible.y; y < visible.y + visible.height; y++) {
        uint32_t *row = px + (size_t)y * (size_t)stride;
        for (int32_t s = visible.x; s < visible.x + visible.width;) {
            int32_t n = (visible.x + visible.width) - s < WUI_TK_CPU_CHUNK
                ? (visible.x + visible.width) - s
                : WUI_TK_CPU_CHUNK;
            wui_tk_shadow_box_row(box, radius, blur, y, s, n, cov);
            if (base != 255u) {
                for (int32_t j = 0; j < n; j++) {
                    cov[j] = px_scale_cov(base, cov[j]);
                }
            }
            k->blend_any(row + s, cov, n, opaque);
            s += n;
        }
    }
}

static bool px_polygon_inside(const wui_tk_vec2f *p, int n, float x, float y) {
    bool inside = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        if ((p[i].y > y) != (p[j].y > y)) {
            float cross = (p[j].x - p[i].x) * (y - p[i].y) / (p[j].y - p[i].y) + p[i].x;
            if (x < cross) {
                inside = !inside;
            }
        }
    }
    return inside;
}

static float px_segment_distance2(wui_tk_vec2f a, wui_tk_vec2f b, float x, float y) {
    float vx = b.x - a.x, vy = b.y - a.y;
    float wx = x - a.x, wy = y - a.y;
    float len = vx * vx + vy * vy;
    float t = len > 0.0f ? (wx * vx + wy * vy) / len : 0.0f;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    float dx = wx - t * vx, dy = wy - t * vy;
    return dx * dx + dy * dy;
}

static uint32_t px_gradient_color(const wui_tk_scene_op *op, float x, float y) {
    float t;
    if (op->kind == WUI_TK_OP_RADIAL_GRADIENT) {
        float dx = x - op->param0, dy = y - op->param1;
        float radius = op->param2;
        t = radius > 0.0f ? sqrtf(dx * dx + dy * dy) / radius : 1.0f;
    } else {
        float vx = op->param2 - op->param0, vy = op->param3 - op->param1;
        float len = vx * vx + vy * vy;
        t = len > 0.0f ? ((x - op->param0) * vx + (y - op->param1) * vy) / len : 0.0f;
    }
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    uint32_t c0 = wui_tk_color_to_argb32(op->color0);
    uint32_t c1 = wui_tk_color_to_argb32(op->color1);
    unsigned q = (unsigned)(t * 255.0f + 0.5f);
    unsigned r = (((c0 >> 16) & 0xFFu) * (255u - q) + ((c1 >> 16) & 0xFFu) * q + 127u) / 255u;
    unsigned g = (((c0 >> 8) & 0xFFu) * (255u - q) + ((c1 >> 8) & 0xFFu) * q + 127u) / 255u;
    unsigned b = ((c0 & 0xFFu) * (255u - q) + (c1 & 0xFFu) * q + 127u) / 255u;
    unsigned a = (((c0 >> 24) & 0xFFu) * (255u - q) + ((c1 >> 24) & 0xFFu) * q + 127u) / 255u;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void px_paint_float_op(
    uint32_t *px, int32_t stride, int32_t width, int32_t height,
    const wui_tk_scene *s, const wui_tk_scene_op *op, wui_tk_rect2i clip) {
    wui_tk_xform xf = (op->xform_slot < s->xform_count)
        ? s->xforms[op->xform_slot]
        : wui_tk_xform_identity();
    bool is_path = (op->kind == WUI_TK_OP_PATH);
    bool is_grad = (op->kind == WUI_TK_OP_LINEAR_GRADIENT ||
                    op->kind == WUI_TK_OP_RADIAL_GRADIENT);
    bool is_rect_f = (op->kind == WUI_TK_OP_RECT && (op->flags & WUI_TK_OP_FLAG_RECT_F) != 0u);
    if (!is_path && !is_grad && !is_rect_f) {
        return;
    }

    wui_tk_rect2i r = wui_tk_rect2i_intersect(op->bounds_px, clip);
    r = wui_tk_rect2i_intersect(r, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(r)) {
        return;
    }

    wui_tk_vec2f pts[64], corners[4];
    wui_tk_vec2f *p = pts;
    bool heap = false;
    int n = 0;
    bool filled = true;
    bool closed = true;
    float half = op->stroke_width > 0.0f ? op->stroke_width * 0.5f : 0.5f;

    if (is_path) {
        if (!op->data_count || op->data_offset > s->point_count ||
            op->data_count > s->point_count - op->data_offset) {
            return;
        }
        n = (int)op->data_count;
        if (n > (int)(sizeof(pts) / sizeof(pts[0]))) {
            p = (wui_tk_vec2f *)malloc((size_t)n * sizeof(*p));
            if (!p) {
                return;
            }
            heap = true;
        }
        for (int i = 0; i < n; i++) {
            p[i] = wui_tk_xform_apply(xf, s->points[op->data_offset + (uint32_t)i]);
        }
        filled = (op->flags & WUI_TK_OP_FLAG_PATH_FILLED) != 0u;
        closed = (op->flags & WUI_TK_OP_FLAG_PATH_CLOSED) != 0u || filled;
    } else {
        wui_tk_rect2f br = op->bounds;
        wui_tk_vec2f quad[4] = {
            wui_tk_vec2f_make(br.x, br.y),
            wui_tk_vec2f_make(br.x + br.width, br.y),
            wui_tk_vec2f_make(br.x + br.width, br.y + br.height),
            wui_tk_vec2f_make(br.x, br.y + br.height),
        };
        for (int i = 0; i < 4; i++) {
            corners[i] = wui_tk_xform_apply(xf, quad[i]);
        }
        p = corners;
        n = 4;
    }

    uint8_t *cov = (uint8_t *)malloc((size_t)r.width);
    if (!cov) {
        if (heap) {
            free(p);
        }
        return;
    }
    uint32_t solid_color = wui_tk_color_to_argb32(op->color0);
    for (int32_t y = r.y; y < r.y + r.height; y++) {
        float fy = (float)y + 0.5f;
        for (int32_t x = 0; x < r.width; x++) {
            float fx = (float)(r.x + x) + 0.5f;
            bool in = false;
            if (filled) {
                in = px_polygon_inside(p, n, fx, fy);
            } else {
                int segments = closed ? n : n - 1;
                for (int i = 0; i < segments; i++) {
                    wui_tk_vec2f a = p[i];
                    wui_tk_vec2f b = p[(i + 1) % n];
                    if (px_segment_distance2(a, b, fx, fy) <= half * half) {
                        in = true;
                        break;
                    }
                }
            }
            cov[x] = in ? 255u : 0u;
        }
        uint32_t *row = px + (size_t)y * (size_t)stride + r.x;
        for (int32_t x = 0; x < r.width; x++) {
            if (!cov[x]) {
                continue;
            }
            uint32_t color = is_grad
                ? px_gradient_color(op, (float)(r.x + x) + 0.5f, fy)
                : solid_color;
            row[x] = px_blend_mode_word(op->blend, color, row[x]);
        }
    }
    free(cov);
    if (heap) {
        free(p);
    }
}

static bool px_uniform_opaque(const uint32_t *dst, int32_t n) {
    uint32_t c = dst[0];
    if ((c >> 24) != 255u) {
        return false;
    }
    for (int32_t i = 1; i < n; i++) {
        if (dst[i] != c) {
            return false;
        }
    }
    return true;
}

static void px_blend_alpha_span(
    const struct wui_tk_render_kernels *k, uint32_t *dst,
    const uint8_t *cov, int32_t n, uint32_t fg) {
    if (px_uniform_opaque(dst, n)) {
        wui_tk_pair_lut *luts = px_luts_get();
        const uint32_t *lut = luts ? wui_tk_pair_lut_alpha(luts, fg, dst[0], false) : NULL;
        if (lut) {
            k->compose_alpha_lut(dst, cov, n, lut);
            return;
        }
    }
    k->blend_any(dst, cov, n, fg);
}

static void px_blend_subpx_span(
    const struct wui_tk_render_kernels *k, uint32_t *dst,
    const uint8_t *cov, int32_t n, uint32_t fg) {
    if (px_uniform_opaque(dst, n)) {
        uint32_t bg = dst[0];
        wui_tk_pair_lut *luts = px_luts_get();
        const wui_tk_subpx_lut *lut =
            luts ? wui_tk_pair_lut_subpx(luts, fg, bg, false) : NULL;
        if (lut) {
            k->compose_subpx_lut(dst, cov, n, lut, bg);
            return;
        }
    }
    k->blend_any_subpx(dst, cov, n, fg);
}

static inline uint8_t px_scale_opacity(uint8_t c, unsigned opacity) {
    return (uint8_t)(((unsigned)c * opacity + 127u) / 255u);
}

static void px_paint_glyph(
    const struct wui_tk_render_kernels *k, uint32_t *px, int32_t stride,
    int32_t width, int32_t height, int32_t x0, int32_t y0,
    const wui_tk_glyph *g, uint32_t fg, int32_t cell_h, int32_t glyph_rows,
    wui_tk_rect2i clip) {
    if (!g || !g->width || cell_h <= 0) {
        return;
    }
    bool subpx = g->has_subpx_ink && g->subpx;
    if (!subpx && !g->alpha && !g->has_color) {
        return;
    }
    int64_t gx = (int64_t)x0 + g->x_offset;
    int64_t sx = gx > clip.x ? gx : clip.x;
    int64_t ex = gx + g->width;
    if (ex > (int64_t)clip.x + clip.width) ex = (int64_t)clip.x + clip.width;
    if (ex > width) ex = width;
    if (sx < 0) sx = 0;
    if (sx >= ex) {
        return;
    }
    int32_t n = (int32_t)(ex - sx);
    int32_t off = (int32_t)(sx - gx);
    unsigned opacity = fg >> 24;
    int32_t max_y = cell_h < glyph_rows ? cell_h : glyph_rows;
    if (g->height > 0 && (int32_t)g->height < max_y) {
        max_y = (int32_t)g->height;
    }
    if (g->has_color && g->color) {
        for (int32_t y = 0; y < max_y; y++) {
            int64_t py = (int64_t)y0 + y;
            if (py < clip.y || py >= (int64_t)clip.y + clip.height || py >= height) {
                continue;
            }
            uint32_t *row = px + (size_t)py * (size_t)stride + sx;
            k->compose_color(row, g->color + (size_t)y * (size_t)g->width + off, n, false);
        }
        return;
    }
    int32_t cstride = subpx ? 3 : 1;
    uint8_t buf[WUI_TK_CPU_CHUNK * 3];
    for (int32_t y = 0; y < max_y; y++) {
        int64_t py = (int64_t)y0 + y;
        if (py < clip.y || py >= (int64_t)clip.y + clip.height || py >= height) {
            continue;
        }
        uint32_t *row = px + (size_t)py * (size_t)stride + sx;
        const uint8_t *src = (subpx ? g->subpx[y] : g->alpha[y]) + (size_t)off * (size_t)cstride;
        if (opacity == 255u) {
            if (subpx) {
                px_blend_subpx_span(k, row, src, n, fg);
            } else {
                px_blend_alpha_span(k, row, src, n, fg);
            }
            continue;
        }
        if (!opacity) {
            continue;
        }
        for (int32_t s = 0; s < n; s += WUI_TK_CPU_CHUNK) {
            int32_t m = n - s < WUI_TK_CPU_CHUNK ? n - s : WUI_TK_CPU_CHUNK;
            for (int32_t j = 0; j < m * cstride; j++) {
                buf[j] = px_scale_opacity(src[(size_t)s * (size_t)cstride + (size_t)j], opacity);
            }
            if (subpx) {
                px_blend_subpx_span(k, row + s, buf, m, fg);
            } else {
                px_blend_alpha_span(k, row + s, buf, m, fg);
            }
        }
    }
}

static void px_paint_text(
    const struct wui_tk_render_kernels *k, wui_tk_font_instance *fi,
    uint32_t *px, int32_t stride, int32_t width, int32_t height,
    const wui_tk_scene *s, const wui_tk_scene_op *op, wui_tk_rect2i clip) {
    if (!fi || op->grid_text.advance <= 0 || op->grid_text.cell_h <= 0) {
        return;
    }
    wui_tk_str text = wui_tk_scene_op_text(s, op);
    if (wui_tk_str_is_empty(text)) {
        return;
    }
    clip = wui_tk_rect2i_intersect(clip, wui_tk_scene_grid_text_ink(s, op));
    if (wui_tk_rect2i_is_empty(clip)) {
        return;
    }
    int32_t glyph_rows = (int32_t)wui_tk_font_instance_metrics(fi)->cell_h;
    uint16_t flags = (uint16_t)(
        ((op->grid_text.flags & WUI_TK_GRID_TEXT_BOLD) ? WUI_TK_FONT_STYLE_BOLD : 0u) |
        ((op->grid_text.flags & WUI_TK_GRID_TEXT_ITALIC) ? WUI_TK_FONT_STYLE_ITALIC : 0u));
    uint32_t fg = wui_tk_color_to_argb32(op->color0);
    int64_t tx = op->bounds_px.x;
    for (size_t i = 0u; i < text.len;) {
        uint32_t cp = 0u;
        int32_t cells = 1;
        int adv = wui_tk_utf8_run_next(wui_tk_str_from(text.data + i, text.len - i), &cp, &cells);
        if (adv <= 0) {
            break;
        }
        i += (size_t)adv;
        const wui_tk_glyph *g =
            (tx + 382 <= clip.x) ? NULL : wui_tk_glyph_cache_fetch(fi, cp, flags);
        int32_t gx = tx > INT32_MAX ? INT32_MAX : (tx < INT32_MIN ? INT32_MIN : (int32_t)tx);
        px_paint_glyph(k, px, stride, width, height, gx, op->bounds_px.y,
                       g, fg, op->grid_text.cell_h, glyph_rows, clip);
        tx += (int64_t)cells * op->grid_text.advance;
        if (tx >= (int64_t)clip.x + clip.width + 128) {
            break;
        }
    }
}

struct px_image_tap {
    int32_t pos;
    int32_t frac;
};

static int64_t px_image_coord(int32_t i, int32_t n, int32_t src) {
    return ((int64_t)(2 * i + 1) * src << 15) / n;
}

static struct px_image_tap px_image_tap_nearest(int32_t i, int32_t n, int32_t src) {
    return (struct px_image_tap){ .pos = (int32_t)(px_image_coord(i, n, src) >> 16), .frac = 0 };
}

static struct px_image_tap px_image_tap_linear(int32_t i, int32_t n, int32_t src) {
    int64_t u = px_image_coord(i, n, src) - 32768;
    int64_t last = (int64_t)(src - 1) << 16;
    if (u < 0) u = 0;
    if (u > last) u = last;
    return (struct px_image_tap){ .pos = (int32_t)(u >> 16), .frac = (int32_t)(u & 0xFFFF) };
}

static int32_t px_image_scale(uint32_t value, uint32_t alpha) {
    return (int32_t)((uint64_t)value * alpha * 65536u / (255u * 255u * 255u));
}

static inline uint32_t px_image_scaled(uint32_t value, int32_t scale) {
    return (value * (uint32_t)scale + 32768u) >> 16;
}

static inline uint32_t px_image_over_channel(uint32_t src, uint32_t bg, uint32_t inv) {
    uint32_t v = src + (bg * inv + 127u) / 255u;
    return v > 255u ? 255u : v;
}

static inline uint32_t px_image_over(uint32_t src, uint32_t bg) {
    uint32_t a = src >> 24;
    if (!a) {
        return bg;
    }
    uint32_t inv = 255u - a;
    uint32_t r = px_image_over_channel((src >> 16) & 0xFFu, (bg >> 16) & 0xFFu, inv);
    uint32_t g = px_image_over_channel((src >> 8) & 0xFFu, (bg >> 8) & 0xFFu, inv);
    uint32_t b = px_image_over_channel(src & 0xFFu, bg & 0xFFu, inv);
    uint32_t out_a = px_image_over_channel(a, bg >> 24, inv);
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

static inline uint32_t px_image_mix4(
    uint32_t t00, uint32_t t10, uint32_t t01, uint32_t t11, int32_t wx, int32_t wy) {
    uint64_t sx = (uint64_t)(uint32_t)(65536 - wx);
    uint64_t sy = (uint64_t)(uint32_t)(65536 - wy);
    uint64_t w00 = sx * sy;
    uint64_t w10 = (uint64_t)(uint32_t)wx * sy;
    uint64_t w01 = sx * (uint64_t)(uint32_t)wy;
    uint64_t w11 = (uint64_t)(uint32_t)wx * (uint64_t)(uint32_t)wy;
    uint32_t out = 0u;
    for (int shift = 0; shift < 32; shift += 8) {
        uint64_t v = (uint64_t)((t00 >> shift) & 0xFFu) * w00 +
                     (uint64_t)((t10 >> shift) & 0xFFu) * w10 +
                     (uint64_t)((t01 >> shift) & 0xFFu) * w01 +
                     (uint64_t)((t11 >> shift) & 0xFFu) * w11;
        out |= (uint32_t)((v + (1ULL << 31)) >> 32) << shift;
    }
    return out;
}

static bool px_paint_image(
    uint32_t *px, int32_t stride, int32_t width, int32_t height,
    const wui_tk_scene *s, const wui_tk_scene_op *op, wui_tk_rect2i clip) {
    const wui_tk_image_ref *image = wui_tk_scene_op_cpu_image(s, op);
    if (!image || !image->pixels || image->size.x <= 0 || image->size.y <= 0) {
        return true;
    }
    wui_tk_rect2i dst = op->bounds_px, uv = op->uv_px;
    wui_tk_rect2i r = wui_tk_rect2i_intersect(dst, clip);
    r = wui_tk_rect2i_intersect(r, wui_tk_rect2i_make(0, 0, width, height));
    if (wui_tk_rect2i_is_empty(r) || dst.width <= 0 || dst.height <= 0 ||
        uv.width <= 0 || uv.height <= 0) {
        return true;
    }

    uint32_t tint_word = wui_tk_color_to_argb32(op->color0);
    uint32_t tint = tint_word ? tint_word : 0xFFFFFFFFu;
    bool plain = op->opacity >= 255u && tint == 0xFFFFFFFFu;
    uint32_t tint_alpha = (tint >> 24) * (uint32_t)op->opacity;
    int32_t scale_r = px_image_scale((tint >> 16) & 0xFFu, tint_alpha);
    int32_t scale_g = px_image_scale((tint >> 8) & 0xFFu, tint_alpha);
    int32_t scale_b = px_image_scale(tint & 0xFFu, tint_alpha);
    int32_t scale_a = (int32_t)((uint64_t)tint_alpha * 65536u / (255u * 255u));
    bool linear = (op->flags & WUI_TK_OP_FLAG_IMAGE_LINEAR) != 0u;

    struct px_image_tap inline_taps[WUI_TK_CPU_CHUNK];
    struct px_image_tap *taps = inline_taps;
    if (r.width > WUI_TK_CPU_CHUNK) {
        taps = (struct px_image_tap *)malloc((size_t)r.width * sizeof(*taps));
        if (!taps) {
            return false;
        }
    }
    for (int32_t i = 0; i < r.width; i++) {
        int32_t step = r.x - dst.x + i;
        taps[i] = linear ? px_image_tap_linear(step, dst.width, uv.width)
                         : px_image_tap_nearest(step, dst.width, uv.width);
    }

    int32_t last_x = uv.x + uv.width - 1, last_y = uv.y + uv.height - 1;
    for (int32_t j = 0; j < r.height; j++) {
        int32_t step = r.y - dst.y + j;
        struct px_image_tap ty = linear ? px_image_tap_linear(step, dst.height, uv.height)
                                        : px_image_tap_nearest(step, dst.height, uv.height);
        int32_t sy0 = uv.y + ty.pos, sy1 = sy0 < last_y ? sy0 + 1 : sy0;
        const uint32_t *row0 = image->pixels + (size_t)sy0 * (size_t)image->size.x;
        const uint32_t *row1 = image->pixels + (size_t)sy1 * (size_t)image->size.x;
        uint32_t *out = px + (size_t)(r.y + j) * (size_t)stride + r.x;
        for (int32_t i = 0; i < r.width; i++) {
            int32_t tx0 = uv.x + taps[i].pos, tx1 = tx0 < last_x ? tx0 + 1 : tx0;
            uint32_t texel = linear
                ? px_image_mix4(row0[tx0], row0[tx1], row1[tx0], row1[tx1],
                                taps[i].frac, ty.frac)
                : row0[tx0];
            if (!plain) {
                texel = (px_image_scaled(texel >> 24, scale_a) << 24) |
                        (px_image_scaled((texel >> 16) & 0xFFu, scale_r) << 16) |
                        (px_image_scaled((texel >> 8) & 0xFFu, scale_g) << 8) |
                        px_image_scaled(texel & 0xFFu, scale_b);
            }
            out[i] = px_image_over(texel, out[i]);
        }
    }
    if (taps != inline_taps) {
        free(taps);
    }
    return true;
}

static bool px_op_outside_clip(
    const wui_tk_scene *s, const wui_tk_scene_op *op, wui_tk_rect2i clip) {
    wui_tk_rect2i ink = (op->kind == WUI_TK_OP_GRID_TEXT)
        ? wui_tk_scene_grid_text_ink(s, op)
        : op->bounds_px;
    return wui_tk_rect2i_is_empty(wui_tk_rect2i_intersect(ink, clip));
}

void wui_tk_render_scene_cpu_clipped(
    const wui_tk_scene *scene,
    struct wui_tk_font_instance *ui_font,
    struct wui_tk_font_system *fonts,
    uint32_t *out_xrgb,
    int32_t width,
    int32_t height,
    int32_t stride_pixels,
    wui_tk_rect2i clip) {
    (void)fonts;
    if (!out_xrgb || !wui_tk_scene_is_valid(scene) ||
        width <= 0 || height <= 0 || stride_pixels < width) {
        return;
    }
    wui_tk_rect2i full = wui_tk_rect2i_make(0, 0, width, height);
    wui_tk_rect2i active = wui_tk_rect2i_is_empty(clip)
        ? full
        : wui_tk_rect2i_intersect(clip, full);
    if (wui_tk_rect2i_is_empty(active)) {
        return;
    }

    wui_tk_font_instance *fi = ui_font ? ui_font : wui_tk_font_instance_default();
    if (fi) {
        wui_tk_glyph_cache_refresh(fi);
    }
    const struct wui_tk_render_kernels *k = px_scene_kernels();
    wui_tk_srgb_ensure_luts();

    wui_tk_rect2i clip_stack[32];
    int clip_n = 0;

    for (uint32_t i = 0u; i < scene->op_count; i++) {
        const wui_tk_scene_op *op = &scene->ops[i];
        if (!(op->flags & WUI_TK_OP_FLAG_PIXEL_COORDS)) {
            continue;
        }
        switch (op->kind) {
        case WUI_TK_OP_PUSH_CLIP:
            if (clip_n < (int)(sizeof(clip_stack) / sizeof(clip_stack[0]))) {
                clip_stack[clip_n++] = active;
            }
            active = wui_tk_rect2i_intersect(active, op->bounds_px);
            break;
        case WUI_TK_OP_POP_CLIP:
            if (clip_n > 0) {
                active = clip_stack[--clip_n];
            }
            break;
        case WUI_TK_OP_RECT:
        case WUI_TK_OP_BLEND_RECT: {
            if (px_op_outside_clip(scene, op, active)) {
                break;
            }
            if ((op->flags & WUI_TK_OP_FLAG_RECT_F) != 0u) {
                px_paint_float_op(out_xrgb, stride_pixels, width, height, scene, op, active);
                break;
            }
            uint32_t col = wui_tk_color_to_argb32(op->color0);
            int32_t radius = (int32_t)op->corner_radii[0];
            if (op->kind == WUI_TK_OP_RECT && radius > 0 &&
                op->blend == WUI_TK_BLEND_PREMUL) {
                px_paint_rounded_rect(k, out_xrgb, stride_pixels, width, height,
                                      op->bounds_px, radius, active, col);
                break;
            }
            int alpha = (op->kind == WUI_TK_OP_BLEND_RECT) ? (int)op->opacity : -1;
            if (op->blend != WUI_TK_BLEND_PREMUL) {
                px_paint_rect_mode(out_xrgb, stride_pixels, width, height,
                                   op->bounds_px, active, col, alpha, op->blend);
                break;
            }
            px_paint_rect(k, out_xrgb, stride_pixels, width, height,
                          op->bounds_px, active, col, alpha);
            break;
        }
        case WUI_TK_OP_PATH:
        case WUI_TK_OP_LINEAR_GRADIENT:
        case WUI_TK_OP_RADIAL_GRADIENT:
            if (!px_op_outside_clip(scene, op, active)) {
                px_paint_float_op(out_xrgb, stride_pixels, width, height, scene, op, active);
            }
            break;
        case WUI_TK_OP_CIRCLE:
            if (!px_op_outside_clip(scene, op, active)) {
                px_paint_circle(k, out_xrgb, stride_pixels, width, height,
                                op->bounds_px, (int32_t)op->param0, active,
                                wui_tk_color_to_argb32(op->color0), op->opacity);
            }
            break;
        case WUI_TK_OP_SHADOW:
            if (!px_op_outside_clip(scene, op, active)) {
                px_paint_shadow(k, out_xrgb, stride_pixels, width, height,
                                op->bounds_px, (int32_t)op->corner_radii[0],
                                (int32_t)op->stroke_width, active,
                                wui_tk_color_to_argb32(op->color0));
            }
            break;
        case WUI_TK_OP_GRID_TEXT:
            if (!px_op_outside_clip(scene, op, active)) {
                px_paint_text(k, fi, out_xrgb, stride_pixels, width, height,
                              scene, op, active);
            }
            break;
        case WUI_TK_OP_IMAGE:
            if ((op->flags & WUI_TK_OP_FLAG_IMAGE_CPU_PIXELS) != 0u &&
                !px_op_outside_clip(scene, op, active)) {
                (void)px_paint_image(out_xrgb, stride_pixels, width, height, scene, op, active);
            }
            break;
        default:
            break;
        }
    }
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
