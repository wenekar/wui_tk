#version 450

/*
 * Unified fragment ubershader for the Vulkan cell-grid and pixel-space UI pipeline.
 * Renders solid fills, alpha/color/subpixel glyphs, CPU images, SDF rounded
 * boxes, circles, Gaussian drop shadows, and unblended framebuffer copies.
 *
 * Compiled by tools/embed_spirv.py (--dual-src --fast-premul):
 *   DUAL_SRC_BLEND=1: 1-pass dual-source output (out_color, out_mask) supporting
 *                     all blend modes, shadows, and 1-pass LCD subpixel text in one VkPipeline.
 *   DUAL_SRC_BLEND=0, UBER_FAST_PREMUL=1: lean single-output PREMUL/COPY shader omitting
 *                     the Gaussian shadow loop, subpixel branch, and non-premul blend switch
 *                     for full ROP fill rate and high register occupancy.
 *   DUAL_SRC_BLEND=0: full single-output fallback paired with blend-mode pipelines and
 *                     3-pass color-write-mask subpixel text when dualSrcBlend is unavailable.
 */

layout(constant_id = 0) const uint uOutputSrgbEncode = 0u;

layout(push_constant) uniform PushConstants {
    vec2 inv_viewport_size;
    uint channel;
    uint rclip_count;
    vec4 rclip0_rect;
    vec4 rclip0_radii;
    vec4 rclip1_rect;
    vec4 rclip1_radii;
} push;

layout(set = 0, binding = 0) uniform sampler2D tex;

layout(location = 0) in vec2 in_uv;
layout(location = 1) flat in vec4 in_geom;
layout(location = 2) flat in vec4 in_color;
layout(location = 3) flat in uvec4 in_meta;
layout(location = 4) in vec2 in_local;
layout(location = 5) flat in vec2 in_size;
#if !defined(UBER_FAST_PREMUL) || UBER_FAST_PREMUL == 0
layout(location = 6) in vec2 in_pos;
#endif

#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
layout(location = 0, index = 0) out vec4 out_color;
layout(location = 0, index = 1) out vec4 out_mask;
#else
layout(location = 0) out vec4 out_color;
#endif

#define MODE_SOLID            0u
#define MODE_ALPHA            1u
#define MODE_COLOR            2u
#define MODE_IMAGE            3u
#define MODE_SUBPX            4u
#define MODE_IMAGE_LINEAR     5u
#define MODE_SHAPE_RRECT      6u
#define MODE_SHAPE_CIRCLE     7u
#define MODE_SHAPE_SHADOW     8u
#define MODE_COPY             9u
#define MODE_GPU_IMAGE        10u
#define MODE_GPU_IMAGE_LINEAR 11u
#define MODE_LINE             12u
#define MODE_TRIANGLE         13u
#define MODE_LINEAR_GRAD      14u
#define MODE_RADIAL_GRAD      15u

#define BLEND_PREMUL   0u
#define BLEND_ALPHA    1u
#define BLEND_ADDITIVE 2u
#define BLEND_MULTIPLY 3u
#define BLEND_NONE     4u

float srgb_channel_to_linear(float c)
{
    return (c <= 0.04045) ? (c / 12.92) : pow((c + 0.055) / 1.055, 2.4);
}

vec3 maybe_srgb_encode(vec3 rgb)
{
    if (uOutputSrgbEncode == 0u)
        return rgb;
    return vec3(
        srgb_channel_to_linear(rgb.r),
        srgb_channel_to_linear(rgb.g),
        srgb_channel_to_linear(rgb.b));
}

/* Shape and Gaussian shadow coverage math matching src/scene/spi/shape_math.h. */

int shape_quantize(float v)
{
    if (!(v > 0.0))
        return 0;
    if (v >= 1.0)
        return 255;
    return int(v * 255.0 + 0.5);
}

int shape_corner_cov(float dx, float dy, float r)
{
    float x = min(abs(dx), abs(dy)) - 0.5;
    float y = max(abs(dx), abs(dy)) - 0.5;
    float x1 = x + 1.0, y1 = y + 1.0;
    float rr = r * r;
    if (x1 * x1 + y1 * y1 <= rr)
        return 255;
    if (x * x + y * y >= rr)
        return 0;
    if (r == 1.0)
        return 200;
    float a = x * x + y1 * y1 < rr ? sqrt(rr - y1 * y1) : x;
    float b = x1 * x1 + y * y > rr ? sqrt(rr - y * y) : x1;
    float mid = 0.5 * (a + b);
    float delta = 0.288675135 * (b - a);
    float u = mid - delta, v = mid + delta;
    float h = 0.5 * (sqrt(rr - u * u) + sqrt(rr - v * v));
    return shape_quantize((a - x) + (b - a) * (h - y));
}

int shape_circle_cov(float x, float y, float cx, float cy, float r)
{
    return shape_corner_cov(x - cx, y - cy, r);
}

int shape_rrect_cov_eval(vec2 p, vec4 geom, float radius, uint stroke_u, vec2 local_p, vec2 box_size)
{
    vec2 d = p - clamp(p, geom.xy, geom.zw);
    int outer_c = (d.x == 0.0 || d.y == 0.0) ? 255 : shape_corner_cov(d.x, d.y, radius);
    if (stroke_u != 0u && outer_c > 0) {
        float stroke = float(stroke_u);
        if (local_p.x >= stroke && local_p.x < box_size.x - stroke &&
            local_p.y >= stroke && local_p.y < box_size.y - stroke) {
            float ir = radius - stroke;
            int inner_c = (ir > 0.0)
                ? ((d.x == 0.0 || d.y == 0.0) ? 255 : shape_corner_cov(d.x, d.y, ir))
                : 255;
            outer_c = max(outer_c - inner_c, 0);
        }
    }
    return outer_c;
}

float image_corner_cov(vec2 local_pos, vec2 box_size, float radius)
{
    if (!(radius > 0.0))
        return 1.0;
    vec2 p = floor(local_pos);
    vec2 first = vec2(radius - 0.5);
    vec2 last = box_size - vec2(radius + 0.5);
    vec2 d = p - clamp(p, first, last);
    return (d.x == 0.0 || d.y == 0.0)
        ? 1.0
        : float(shape_corner_cov(d.x, d.y, radius)) / 255.0;
}

#if !defined(UBER_FAST_PREMUL) || UBER_FAST_PREMUL == 0
int shape_rrect_radii_cov(vec2 p, vec4 rect, vec4 radii)
{
    if (p.x < rect.x || p.x >= rect.x + rect.z ||
        p.y < rect.y || p.y >= rect.y + rect.w)
        return 0;
    float x0 = rect.x;
    float y0 = rect.y;
    p += vec2(0.5);
    float x1 = rect.x + rect.z;
    float y1 = rect.y + rect.w;
    float tl = radii.x;
    if (tl > 0.0) {
        float cx = x0 + tl;
        float cy = y0 + tl;
        if (p.x < cx && p.y < cy)
            return shape_corner_cov(p.x - cx, p.y - cy, tl);
    }
    float tr = radii.y;
    if (tr > 0.0) {
        float cx = x1 - tr;
        float cy = y0 + tr;
        if (p.x > cx && p.y < cy)
            return shape_corner_cov(p.x - cx, p.y - cy, tr);
    }
    float br = radii.z;
    if (br > 0.0) {
        float cx = x1 - br;
        float cy = y1 - br;
        if (p.x > cx && p.y > cy)
            return shape_corner_cov(p.x - cx, p.y - cy, br);
    }
    float bl = radii.w;
    if (bl > 0.0) {
        float cx = x0 + bl;
        float cy = y1 - bl;
        if (p.x < cx && p.y > cy)
            return shape_corner_cov(p.x - cx, p.y - cy, bl);
    }
    return 255;
}

float eval_rclip(vec2 p)
{
    if (push.rclip_count == 0u)
        return 1.0;
    int c = shape_rrect_radii_cov(p, push.rclip0_rect, push.rclip0_radii);
    if (c <= 0)
        return 0.0;
    if (push.rclip_count > 1u) {
        int c2 = shape_rrect_radii_cov(p, push.rclip1_rect, push.rclip1_radii);
        c = (c * c2 + 127) / 255;
    }
    return float(c) / 255.0;
}
#endif

#if !defined(UBER_FAST_PREMUL) || UBER_FAST_PREMUL == 0
float shape_phi(float z)
{
    float x = abs(z) * 0.70710678;
    float t = 1.0 / (1.0 + 0.3275911 * x);
    float poly = ((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t
                   - 0.284496736) * t + 0.254829592) * t;
    float cdf = 0.5 * poly * exp(-x * x);
    return z < 0.0 ? cdf : 1.0 - cdf;
}

int shape_shadow_edge(int p, float sigma)
{
    return shape_quantize(shape_phi((float(p) + 0.5) / sigma));
}

float shape_shadow_slice(float r, int k, int n)
{
    return (float(k) + 0.5) * (r / float(n));
}

float shape_shadow_row_term(float p, float v, float r, int n, float sigma)
{
    float t = (p - v) / sigma;
    float norm = 1.0 / (sigma * sqrt(6.28318530717958647692));
    return norm * exp(-0.5 * t * t) * (r / float(n));
}

float shape_shadow_col_term(float p, float v, float r, float sigma)
{
    float l = r - sqrt(max(v * (2.0 * r - v), 0.0));
    return shape_phi((p - l) / sigma);
}

int shape_shadow_tile(float sum, float x, float y, float r, float sigma)
{
    float tail = shape_phi((y - r) / sigma);
    return shape_quantize(sum + shape_phi(x / sigma) * tail);
}

int shadow_edge_at(int p, int extent, float sigma)
{
    if (p < -extent)
        return 0;
    if (p > extent)
        return 255;
    return shape_shadow_edge(p, sigma);
}

int shadow_slab(int p, int len, int extent, float sigma)
{
    int near_edge = shadow_edge_at(p, extent, sigma);
    int far_edge = shadow_edge_at(len - 1 - p, extent, sigma);
    return near_edge + far_edge > 255 ? near_edge + far_edge - 255 : 0;
}

int shadow_coverage(ivec2 pixel, vec4 painted, int radius, int blur)
{
    if (blur <= 0)
        return 0;
    float sigma = float(blur) * 0.5;
    int extent = (blur * 3 + 1) / 2;
    ivec2 box_pos = ivec2(painted.xy) + extent;
    ivec2 box_size = max(ivec2(painted.zw) - 2 * extent, ivec2(0));
    int px = pixel.x - box_pos.x;
    int py = pixel.y - box_pos.y;
    if (px < -extent || px >= box_size.x + extent ||
        py < -extent || py >= box_size.y + extent)
        return 0;
    int span = 2 * (radius + extent);
    if (radius > 0 && box_size.x >= span && box_size.y >= span) {
        int cx = min(px + extent, box_size.x - 1 - px + extent);
        int cy = min(py + extent, box_size.y - 1 - py + extent);
        if (cx < radius + 2 * extent && cy < radius + 2 * extent) {
            if (cx < 0 || cy < 0)
                return 0;
            float x = float(cx - extent) + 0.5;
            float y = float(cy - extent) + 0.5;
            float r = float(radius);
            int n = radius * 4 < 32 ? 32 : radius * 4;
            float sum = 0.0;
            for (int k = 0; k < n; k++) {
                float v = shape_shadow_slice(r, k, n);
                sum += shape_shadow_row_term(y, v, r, n, sigma) *
                       shape_shadow_col_term(x, v, r, sigma);
            }
            return shape_shadow_tile(sum, x, y, r, sigma);
        }
    }
    int sx = shadow_slab(px, box_size.x, extent, sigma);
    if (sx == 0)
        return 0;
    int sy = shadow_slab(py, box_size.y, extent, sigma);
    return (sx * sy + 127) / 255;
}
#endif

vec4 texel_in(ivec2 uv, ivec2 lo, ivec2 hi)
{
    return texelFetch(tex, clamp(uv, lo, hi), 0);
}

vec4 image_sample(vec2 uv, bool linear, vec4 uv_rect)
{
    ivec2 lo = ivec2(uv_rect.xy);
    ivec2 hi = max(ivec2(uv_rect.zw) - ivec2(1), lo);
    if (!linear)
        return texel_in(ivec2(floor(uv)), lo, hi);
    vec2 p = clamp(uv - 0.5, vec2(lo), vec2(hi));
    vec2 f = fract(p);
    ivec2 i = ivec2(p);
    vec4 top = mix(texel_in(i, lo, hi), texel_in(i + ivec2(1, 0), lo, hi), f.x);
    vec4 bottom = mix(texel_in(i + ivec2(0, 1), lo, hi), texel_in(i + ivec2(1, 1), lo, hi), f.x);
    return mix(top, bottom, f.y);
}

void emit_blended(vec4 src, uint blend, float rclip_cov)
{
#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
    if (blend == BLEND_NONE) {
        out_color = src * rclip_cov;
        out_mask = vec4(rclip_cov);
    } else if (blend == BLEND_ADDITIVE) {
        out_color = src * rclip_cov;
        out_mask = vec4(0.0);
    } else if (blend == BLEND_MULTIPLY) {
        out_color = vec4(0.0, 0.0, 0.0, src.a * rclip_cov);
        out_mask = vec4((vec3(1.0) - src.rgb) * rclip_cov, src.a * rclip_cov);
    } else {
        out_color = src * rclip_cov;
        out_mask = vec4(src.a * rclip_cov);
    }
#else
    if (blend == BLEND_MULTIPLY) {
        out_color = mix(vec4(1.0, 1.0, 1.0, 0.0), src, rclip_cov);
    } else if (blend == BLEND_NONE && push.rclip_count > 0u) {
        /* Paired with PIPE_FB_BLEND_NONE_RCLIP (SRC_ALPHA / ONE_MINUS_SRC_ALPHA) so
         * rounded-clip edge pixels blend smoothly over destination instead of darkening. */
        out_color = vec4(src.rgb, rclip_cov);
    } else {
        out_color = src * rclip_cov;
    }
#endif
}

void main()
{
    uint mode = in_meta.x;

#if defined(UBER_FAST_PREMUL) && UBER_FAST_PREMUL != 0
    if (mode == MODE_SOLID || mode == MODE_TRIANGLE) {
        vec3 rgb = maybe_srgb_encode(in_color.rgb);
        out_color = vec4(rgb * in_color.a, in_color.a);
        return;
    }

    if (mode == MODE_COPY) {
        vec4 px = texelFetch(tex, ivec2(in_uv), 0);
        out_color = vec4(maybe_srgb_encode(px.rgb), px.a);
        return;
    }

    if (in_color.a <= 0.0)
        discard;

    if (mode >= MODE_SHAPE_RRECT && mode <= MODE_SHAPE_SHADOW) {
        vec2 p = floor(in_uv);
        float radius = uintBitsToFloat(in_meta.w);
        float cov;
        if (mode == MODE_SHAPE_RRECT) {
            cov = float(shape_rrect_cov_eval(p, in_geom, radius, in_meta.z, floor(in_local), in_size)) / 255.0;
        } else {
            cov = float(shape_circle_cov(p.x, p.y, in_geom.x, in_geom.y, radius)) / 255.0;
        }
        if (cov <= 0.0)
            discard;
        float a = in_color.a * cov;
        out_color = vec4(maybe_srgb_encode(in_color.rgb) * a, a);
        return;
    }

    if (mode == MODE_IMAGE || mode == MODE_IMAGE_LINEAR) {
        float cov = image_corner_cov(in_local, in_size, uintBitsToFloat(in_meta.z));
        if (cov <= 0.0)
            discard;
        vec4 t = image_sample(in_uv, mode == MODE_IMAGE_LINEAR, in_geom);
        float a = t.a * in_color.a * cov;
        if (a <= 0.0)
            discard;
        vec3 rgb;
        if (uOutputSrgbEncode != 0u) {
            vec3 straight = (t.rgb / max(t.a, 1e-6)) * in_color.rgb;
            rgb = maybe_srgb_encode(straight) * a;
        } else {
            rgb = t.rgb * in_color.rgb * (in_color.a * cov);
        }
        out_color = vec4(rgb, a);
        return;
    }

    vec4 t = texelFetch(tex, ivec2(in_uv), 0);
    if (mode == MODE_COLOR) {
        float a = t.a * in_color.a;
        if (a <= 0.0)
            discard;
        vec3 rgb;
        if (uOutputSrgbEncode != 0u) {
            vec3 straight = t.rgb / max(t.a, 1e-6);
            rgb = maybe_srgb_encode(straight) * a;
        } else {
            rgb = t.rgb * in_color.a;
        }
        out_color = vec4(rgb, a);
        return;
    }

    float a = in_color.a * t.a;
    if (a <= 0.0)
        discard;
    out_color = vec4(maybe_srgb_encode(in_color.rgb) * a, a);
#else
    uint blend = in_meta.y;

    if (mode == MODE_COPY) {
        vec4 px = texelFetch(tex, ivec2(in_uv), 0);
        px.rgb = maybe_srgb_encode(px.rgb);
#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
        out_color = px;
        out_mask = vec4(1.0);
#else
        out_color = px;
#endif
        return;
    }

    float rclip_cov = eval_rclip(floor(in_pos));
    if (rclip_cov <= 0.0)
        discard;

    if (mode == MODE_SOLID || mode == MODE_TRIANGLE) {
        float dim = (blend == BLEND_NONE) ? 1.0 : in_color.a;
        emit_blended(vec4(maybe_srgb_encode(in_color.rgb) * dim, in_color.a), blend, rclip_cov);
        return;
    }

    if (mode == MODE_LINEAR_GRAD || mode == MODE_RADIAL_GRAD) {
        float t;
        if (mode == MODE_RADIAL_GRAD) {
            float radius = in_geom.z;
            t = radius > 0.0 ? length(in_uv - in_geom.xy) / radius : 1.0;
        } else {
            vec2 v = in_geom.zw - in_geom.xy;
            float len2 = dot(v, v);
            t = len2 > 0.0 ? dot(in_uv - in_geom.xy, v) / len2 : 0.0;
        }
        t = clamp(t, 0.0, 1.0);
        vec4 c1 = unpackUnorm4x8(in_meta.z);
        vec4 g = mix(in_color, c1, t);
        if (blend != BLEND_NONE && g.a <= 0.0)
            discard;
        float dim = (blend == BLEND_NONE) ? 1.0 : g.a;
        emit_blended(vec4(maybe_srgb_encode(g.rgb) * dim, g.a), blend, rclip_cov);
        return;
    }

    if (in_color.a <= 0.0 && blend != BLEND_NONE)
        discard;

    if (mode == MODE_LINE) {
        float half_w = uintBitsToFloat(in_meta.z);
        vec2 pa = in_uv - in_geom.xy;
        vec2 ba = in_geom.zw - in_geom.xy;
        float denom = dot(ba, ba);
        float h = (denom > 1e-6) ? clamp(dot(pa, ba) / denom, 0.0, 1.0) : 0.0;
        float dist = length(pa - ba * h);
        float cov = clamp(half_w + 0.5 - dist, 0.0, 1.0);
        if (cov <= 0.0)
            discard;
        float a = in_color.a * cov;
        if (blend != BLEND_NONE && a <= 0.0)
            discard;
        float dim = (blend == BLEND_NONE) ? 1.0 : a;
        emit_blended(vec4(maybe_srgb_encode(in_color.rgb) * dim, a), blend, rclip_cov);
        return;
    }

    if (mode == MODE_GPU_IMAGE || mode == MODE_GPU_IMAGE_LINEAR) {
        float cov = image_corner_cov(in_local, in_size, uintBitsToFloat(in_meta.z));
        if (cov <= 0.0)
            discard;
        ivec2 tex_sz = max(textureSize(tex, 0), ivec2(1));
        vec2 tex_sz_f = vec2(tex_sz);
        ivec2 lo = clamp(ivec2(floor(in_geom.xy * tex_sz_f)), ivec2(0), tex_sz - ivec2(1));
        ivec2 hi = clamp(ivec2(ceil(in_geom.zw * tex_sz_f)) - ivec2(1), lo, tex_sz - ivec2(1));
        vec4 t;
        if (mode == MODE_GPU_IMAGE) {
            t = texel_in(ivec2(floor(in_uv * tex_sz_f)), lo, hi);
        } else {
            vec2 p = clamp(in_uv * tex_sz_f - 0.5, vec2(lo), vec2(hi));
            vec2 f = fract(p);
            ivec2 i = ivec2(floor(p));
            vec4 top = mix(texel_in(i, lo, hi), texel_in(i + ivec2(1, 0), lo, hi), f.x);
            vec4 bot = mix(texel_in(i + ivec2(0, 1), lo, hi), texel_in(i + ivec2(1, 1), lo, hi), f.x);
            t = mix(top, bot, f.y);
        }
        float a = t.a * in_color.a * cov;
        if (a <= 0.0)
            discard;
        vec3 rgb = maybe_srgb_encode(t.rgb * in_color.rgb);
        float dim_a = (blend == BLEND_NONE) ? 1.0 : a;
        emit_blended(vec4(rgb * dim_a, a), blend, rclip_cov);
        return;
    }

    if (mode >= MODE_SHAPE_RRECT && mode <= MODE_SHAPE_SHADOW) {
        vec2 p = floor(in_uv);
        float radius = uintBitsToFloat(in_meta.w);
        float cov;
        if (mode == MODE_SHAPE_RRECT) {
            cov = float(shape_rrect_cov_eval(p, in_geom, radius, in_meta.z, floor(in_local), in_size)) / 255.0;
        } else if (mode == MODE_SHAPE_CIRCLE) {
            cov = float(shape_circle_cov(p.x, p.y, in_geom.x, in_geom.y, radius)) / 255.0;
        } else {
            cov = float(shadow_coverage(ivec2(p), in_geom, int(radius), int(in_meta.z))) / 255.0;
        }
        if (cov <= 0.0)
            discard;
        float a = in_color.a * cov;
        emit_blended(vec4(maybe_srgb_encode(in_color.rgb) * a, a), blend, rclip_cov);
        return;
    }

    float dim = (blend == BLEND_NONE) ? 1.0 : in_color.a;

    if (mode == MODE_IMAGE || mode == MODE_IMAGE_LINEAR) {
        float cov = image_corner_cov(in_local, in_size, uintBitsToFloat(in_meta.z));
        if (cov <= 0.0)
            discard;
        vec4 t = image_sample(in_uv, mode == MODE_IMAGE_LINEAR, in_geom);
        float a = t.a * in_color.a * cov;
        if (a <= 0.0)
            discard;
        vec3 rgb;
        if (uOutputSrgbEncode != 0u) {
            vec3 straight = (t.rgb / max(t.a, 1e-6)) * in_color.rgb;
            rgb = maybe_srgb_encode(straight) * (t.a * dim * cov);
        } else {
            rgb = t.rgb * in_color.rgb * (dim * cov);
        }
        emit_blended(vec4(rgb, a), blend, rclip_cov);
        return;
    }

    vec4 t = texelFetch(tex, ivec2(in_uv), 0);
    if (mode == MODE_COLOR) {
        float a = t.a * in_color.a;
        if (a <= 0.0)
            discard;
        vec3 rgb;
        if (uOutputSrgbEncode != 0u) {
            vec3 straight = t.rgb / max(t.a, 1e-6);
            rgb = maybe_srgb_encode(straight) * (t.a * dim);
        } else {
            rgb = t.rgb * dim;
        }
        emit_blended(vec4(rgb, a), blend, rclip_cov);
        return;
    }

    if (mode == MODE_ALPHA) {
        float a = in_color.a * t.a;
        if (a <= 0.0)
            discard;
        emit_blended(vec4(maybe_srgb_encode(in_color.rgb) * a, a), blend, rclip_cov);
        return;
    }

    /* MODE_SUBPX: per-channel LCD coverage. */
    vec3 fg_rgb = maybe_srgb_encode(in_color.rgb);
#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
    vec3 mask_rgb = in_color.a * rclip_cov * t.rgb;
    if (max(mask_rgb.r, max(mask_rgb.g, mask_rgb.b)) <= 0.0)
        discard;
    out_color = vec4(fg_rgb * mask_rgb, 0.0);
    out_mask = vec4(mask_rgb, 0.0);
#else
    float a = in_color.a * rclip_cov * t[push.channel];
    if (a <= 0.0)
        discard;
    out_color = vec4(fg_rgb * a, a);
#endif
#endif
}
