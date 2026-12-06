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

layout(push_constant) uniform PushConstants {
    vec2 inv_viewport_size;
    uint channel;
    uint pad;
} push;

layout(set = 0, binding = 0) uniform sampler2D tex;

layout(location = 0) in vec2 in_uv;
layout(location = 1) flat in vec4 in_geom;
layout(location = 2) flat in vec4 in_color;
layout(location = 3) flat in uvec4 in_meta;

#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
layout(location = 0, index = 0) out vec4 out_color;
layout(location = 0, index = 1) out vec4 out_mask;
#else
layout(location = 0) out vec4 out_color;
#endif

#define MODE_SOLID        0u
#define MODE_ALPHA        1u
#define MODE_COLOR        2u
#define MODE_IMAGE        3u
#define MODE_SUBPX        4u
#define MODE_IMAGE_LINEAR 5u
#define MODE_SHAPE_RRECT  6u
#define MODE_SHAPE_CIRCLE 7u
#define MODE_SHAPE_SHADOW 8u
#define MODE_COPY         9u

#define BLEND_PREMUL   0u
#define BLEND_ALPHA    1u
#define BLEND_ADDITIVE 2u
#define BLEND_MULTIPLY 3u
#define BLEND_NONE     4u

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
    float d2 = dx * dx + dy * dy;
    float in_r = r - 1.0;
    float out_r = r + 1.0;
    if (in_r > 0.0 && d2 <= in_r * in_r)
        return 255;
    if (d2 >= out_r * out_r)
        return 0;
    return shape_quantize(r + 0.5 - sqrt(d2));
}

int shape_circle_cov(float x, float y, float cx, float cy, float r)
{
    return shape_corner_cov(x - cx, y - cy, r);
}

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

void emit_blended(vec4 src, uint blend)
{
#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
    if (blend == BLEND_NONE) {
        out_color = src;
        out_mask = vec4(1.0);
    } else if (blend == BLEND_ADDITIVE) {
        out_color = src;
        out_mask = vec4(0.0);
    } else if (blend == BLEND_MULTIPLY) {
        out_color = vec4(0.0, 0.0, 0.0, src.a);
        out_mask = vec4(vec3(1.0) - src.rgb, src.a);
    } else {
        out_color = src;
        out_mask = vec4(src.a);
    }
#else
    out_color = src;
#endif
}

void main()
{
    uint mode = in_meta.x;

#if defined(UBER_FAST_PREMUL) && UBER_FAST_PREMUL != 0
    if (mode == MODE_SOLID) {
        out_color = vec4(in_color.rgb * in_color.a, in_color.a);
        return;
    }

    if (mode == MODE_COPY) {
        out_color = texelFetch(tex, ivec2(in_uv), 0);
        return;
    }

    if (in_color.a <= 0.0)
        discard;

    if (mode >= MODE_SHAPE_RRECT) {
        vec2 p = floor(in_uv);
        float radius = uintBitsToFloat(in_meta.w);
        float cov;
        if (mode == MODE_SHAPE_RRECT) {
            vec2 d = p - clamp(p, in_geom.xy, in_geom.zw);
            cov = (d.x == 0.0 || d.y == 0.0)
                ? 1.0
                : float(shape_corner_cov(d.x, d.y, radius)) / 255.0;
        } else {
            cov = float(shape_circle_cov(p.x, p.y, in_geom.x, in_geom.y, radius)) / 255.0;
        }
        if (cov <= 0.0)
            discard;
        float a = in_color.a * cov;
        out_color = vec4(in_color.rgb * a, a);
        return;
    }

    if (mode == MODE_IMAGE || mode == MODE_IMAGE_LINEAR) {
        vec4 t = image_sample(in_uv, mode == MODE_IMAGE_LINEAR, in_geom);
        float a = t.a * in_color.a;
        if (a <= 0.0)
            discard;
        out_color = vec4(t.rgb * in_color.rgb * in_color.a, a);
        return;
    }

    vec4 t = texelFetch(tex, ivec2(in_uv), 0);
    if (mode == MODE_COLOR) {
        float a = t.a * in_color.a;
        if (a <= 0.0)
            discard;
        out_color = t * in_color.a;
        return;
    }

    float a = in_color.a * t.a;
    if (a <= 0.0)
        discard;
    out_color = vec4(in_color.rgb * a, a);
#else
    uint blend = in_meta.y;

    if (mode == MODE_COPY) {
        vec4 px = texelFetch(tex, ivec2(in_uv), 0);
#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
        out_color = px;
        out_mask = vec4(1.0);
#else
        out_color = px;
#endif
        return;
    }

    if (mode == MODE_SOLID) {
        float dim = (blend == BLEND_NONE) ? 1.0 : in_color.a;
        emit_blended(vec4(in_color.rgb * dim, in_color.a), blend);
        return;
    }

    if (in_color.a <= 0.0)
        discard;

    if (mode >= MODE_SHAPE_RRECT) {
        vec2 p = floor(in_uv);
        float radius = uintBitsToFloat(in_meta.w);
        float cov;
        if (mode == MODE_SHAPE_RRECT) {
            vec2 d = p - clamp(p, in_geom.xy, in_geom.zw);
            cov = (d.x == 0.0 || d.y == 0.0)
                ? 1.0
                : float(shape_corner_cov(d.x, d.y, radius)) / 255.0;
        } else if (mode == MODE_SHAPE_CIRCLE) {
            cov = float(shape_circle_cov(p.x, p.y, in_geom.x, in_geom.y, radius)) / 255.0;
        } else {
            cov = float(shadow_coverage(ivec2(p), in_geom, int(radius), int(in_meta.z))) / 255.0;
        }
        if (cov <= 0.0)
            discard;
        float a = in_color.a * cov;
        emit_blended(vec4(in_color.rgb * a, a), blend);
        return;
    }

    float dim = (blend == BLEND_NONE) ? 1.0 : in_color.a;

    if (mode == MODE_IMAGE || mode == MODE_IMAGE_LINEAR) {
        vec4 t = image_sample(in_uv, mode == MODE_IMAGE_LINEAR, in_geom);
        float a = t.a * in_color.a;
        if (a <= 0.0)
            discard;
        emit_blended(vec4(t.rgb * in_color.rgb * dim, a), blend);
        return;
    }

    vec4 t = texelFetch(tex, ivec2(in_uv), 0);
    if (mode == MODE_COLOR) {
        float a = t.a * in_color.a;
        if (a <= 0.0)
            discard;
        emit_blended(t * dim, blend);
        return;
    }

    if (mode == MODE_ALPHA) {
        float a = in_color.a * t.a;
        if (a <= 0.0)
            discard;
        emit_blended(vec4(in_color.rgb * a, a), blend);
        return;
    }

    /* MODE_SUBPX: per-channel LCD coverage. */
#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
    vec3 mask_rgb = in_color.a * t.rgb;
    if (max(mask_rgb.r, max(mask_rgb.g, mask_rgb.b)) <= 0.0)
        discard;
    out_color = vec4(in_color.rgb * mask_rgb, 0.0);
    out_mask = vec4(mask_rgb, 0.0);
#else
    float a = in_color.a * t[push.channel];
    if (a <= 0.0)
        discard;
    out_color = vec4(in_color.rgb * a, a);
#endif
#endif
}
