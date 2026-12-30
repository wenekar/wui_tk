#include <metal_stdlib>
using namespace metal;

/* Unified Metal scene shaders for wui_tk_scene matching Vulkan ui_scene.vert/frag. */

struct UiInstanceGpu {
    float4 rect;
    float2 delta;
    uint2 uvPacked;
    uint4 colors;
    uint4 meta;
};

struct WuiTkTransformGpu {
    float4 mat;
    float4 extra;
};

struct PushConstants {
    float invViewportWidth;
    float invViewportHeight;
    float devicePixelRatio;
    uint frameTimeMs;
};

struct SceneVertexOut {
    float4 position [[position]];
    float2 worldPos;
    float2 localPos;
    float2 uv;
    float2 halfSize [[flat]];
    float4 fill [[flat]];
    float4 border [[flat]];
    float4 params [[flat]];
    uint4 flags [[flat]];
    uint4 rawUv [[flat]];
    float4 glyphPx [[flat]];
    uint linearIdentity [[flat]];
};

static inline float4 unpackUnorm4x8_le(uint packed) {
    return float4(
        float(packed & 0xFFu) / 255.0f,
        float((packed >> 8u) & 0xFFu) / 255.0f,
        float((packed >> 16u) & 0xFFu) / 255.0f,
        float((packed >> 24u) & 0xFFu) / 255.0f);
}

static inline int signExtend8(uint v) {
    return (v & 0x80u) != 0u ? (int(v) - 256) : int(v);
}

static inline float evaluateEasing(uint easing, float t) {
    if (easing == 1u) {
        float inv = 1.0f - t;
        return 1.0f - inv * inv * inv;
    }
    if (easing == 2u) {
        if (t < 0.5f) {
            return 4.0f * t * t * t;
        }
        float inv = -2.0f * t + 2.0f;
        return 1.0f - 0.5f * inv * inv * inv;
    }
    if (easing == 3u) {
        const float omega = 8.0f;
        const float norm = 1.0f / (1.0f - (1.0f + omega) * exp(-omega));
        return (1.0f - (1.0f + omega * t) * exp(-omega * t)) * norm;
    }
    if (easing == 4u) {
        const float decay = 6.0f;
        const float freq = 7.5f;
        const float ratio = decay / freq;
        const float tailAtOne = exp(-decay) * (cos(freq) + ratio * sin(freq));
        float osc = 1.0f - exp(-decay * t) * (cos(freq * t) + ratio * sin(freq * t));
        return osc + t * tailAtOne;
    }
    return t;
}

vertex SceneVertexOut scene_vertex(
    uint vertexId [[vertex_id]],
    uint instanceId [[instance_id]],
    const device UiInstanceGpu *instances [[buffer(0)]],
    const device WuiTkTransformGpu *transforms [[buffer(1)]],
    constant PushConstants &uPush [[buffer(2)]]) {
    UiInstanceGpu inst = instances[instanceId];

    uint uvMinX = inst.uvPacked.x & 0xFFFFu;
    uint uvMinY = (inst.uvPacked.x >> 16u) & 0xFFFFu;
    uint uvMaxX = inst.uvPacked.y & 0xFFFFu;
    uint uvMaxY = (inst.uvPacked.y >> 16u) & 0xFFFFu;

    uint animStartMs = inst.meta.x;
    uint animDurationMs = inst.meta.y & 0xFFFFu;
    uint radiusQ4 = (inst.meta.y >> 16u) & 0xFFFFu;

    uint borderWidthQ4 = inst.meta.z & 0xFFFFu;
    int angleFromDeg2 = signExtend8((inst.meta.z >> 16u) & 0xFFu);
    int angleToDeg2 = signExtend8((inst.meta.z >> 24u) & 0xFFu);

    uint transformSlot = inst.meta.w & 0xFFu;
    uint clipSlot = (inst.meta.w >> 8u) & 0xFFu;
    uint kindAndCorners = (inst.meta.w >> 16u) & 0xFFu;
    uint easingAndTex = (inst.meta.w >> 24u) & 0xFFu;

    uint kind = kindAndCorners & 0x0Fu;
    uint cornerMask = (kindAndCorners >> 4u) & 0x0Fu;
    uint easing = easingAndTex & 0x07u;
    uint texSlot = (easingAndTex >> 3u) & 0x1Fu;

    float t = 1.0f;
    if (animDurationMs > 0u) {
        int elapsed = int(uPush.frameTimeMs - animStartMs);
        t = clamp(float(max(elapsed, 0)) / float(animDurationMs), 0.0f, 1.0f);
    }
    float eased = evaluateEasing(easing, t);
    float colorT = clamp(eased, 0.0f, 1.0f);

    float4 fill = mix(unpackUnorm4x8_le(inst.colors.x), unpackUnorm4x8_le(inst.colors.y), colorT);
    float4 border = mix(unpackUnorm4x8_le(inst.colors.z), unpackUnorm4x8_le(inst.colors.w), colorT);
    float angleDeg = mix(float(angleFromDeg2) * 2.0f, float(angleToDeg2) * 2.0f, eased);
    float2 animOffset = inst.delta * (1.0f - eased);

    float radiusPx = float(radiusQ4) * (1.0f / 16.0f);
    float borderWidthPx = float(borderWidthQ4) * (1.0f / 16.0f);

    float2 boxPos = inst.rect.xy + animOffset;
    float2 boxSize = max(inst.rect.zw, float2(0.0f));
    float2 halfSize = boxSize * 0.5f;
    float2 center = boxPos + halfSize;

    float pad = 0.0f;
    if (kind == 3u) {
        pad = max(borderWidthPx, 1.0f) * 2.5f;
    } else if (kind == 0u || kind == 4u || kind == 5u) {
        pad = 1.0f;
    }

    float2 corner = float2(float(vertexId & 1u), float((vertexId >> 1u) & 1u));
    float2 localPos = (corner * 2.0f - 1.0f) * (halfSize + float2(pad));
    float2 worldOffset = localPos;
    if (kind == 0u && abs(angleDeg) > 0.01f) {
        float rad = angleDeg * (3.14159265f / 180.0f);
        float cs = cos(rad);
        float sn = sin(rad);
        worldOffset = float2(cs * localPos.x - sn * localPos.y,
                             sn * localPos.x + cs * localPos.y);
    }
    float2 preTransformPos = center + worldOffset;

    WuiTkTransformGpu tf = transforms[transformSlot];
    float maxMat = max(max(abs(tf.mat.x), abs(tf.mat.y)), max(abs(tf.mat.z), abs(tf.mat.w)));
    bool linearIdentity = (maxMat < 1e-4f) && (abs(angleDeg) <= 0.01f);

    float dpr = max(uPush.devicePixelRatio, 0.5f);
    float2 worldPos;
    float4 glyphPx = float4(0.0f);
    if (kind == 2u && linearIdentity) {
        float2 originWorld = boxPos + tf.extra.xy;
        float2 originPx = floor(originWorld * dpr + float2(0.5f));
        float2 snappedOrigin = originPx / dpr;
        worldPos = snappedOrigin + corner * boxSize;
        glyphPx = float4(originPx, boxSize * dpr);
    } else {
        worldPos = preTransformPos +
                   float2(dot(tf.mat.xy, preTransformPos), dot(tf.mat.zw, preTransformPos)) +
                   tf.extra.xy;
    }

    fill.a *= tf.extra.z;
    border.a *= tf.extra.z;

    float2 uvMin = float2(float(uvMinX), float(uvMinY)) * (1.0f / 65535.0f);
    float2 uvMax = float2(float(uvMaxX), float(uvMaxY)) * (1.0f / 65535.0f);
    float2 normPos = (boxSize.x > 1e-5f && boxSize.y > 1e-5f)
        ? ((localPos + halfSize) / boxSize)
        : corner;

    float minScale = max(tf.extra.w, 0.001f);
    float effDpr = dpr * minScale;

    SceneVertexOut out;
    out.worldPos = worldPos;
    out.localPos = localPos;
    out.uv = mix(uvMin, uvMax, normPos);
    out.halfSize = halfSize;
    out.fill = fill;
    out.border = border;
    out.params = float4(radiusPx, borderWidthPx, angleDeg, effDpr);
    out.flags = uint4(kind, cornerMask, texSlot, clipSlot);
    out.rawUv = uint4(uvMinX, uvMinY, uvMaxX, uvMaxY);
    out.glyphPx = glyphPx;
    out.linearIdentity = linearIdentity ? 1u : 0u;

    float ndcX = worldPos.x * 2.0f * uPush.invViewportWidth - 1.0f;
    float ndcY = 1.0f - worldPos.y * 2.0f * uPush.invViewportHeight;
    out.position = float4(ndcX, ndcY, 0.0f, 1.0f);
    return out;
}

static inline float selectCornerRadius(float2 p, uint cornerMask, float radius) {
    uint bit = (p.y < 0.0f)
        ? ((p.x < 0.0f) ? 1u : 2u)
        : ((p.x < 0.0f) ? 8u : 4u);
    return ((cornerMask & bit) != 0u) ? radius : 0.0f;
}

static inline float sdRoundedBox(float2 p, float2 halfSize, uint cornerMask, float radius) {
    float r = min(selectCornerRadius(p, cornerMask, radius), min(halfSize.x, halfSize.y));
    float2 q = abs(p) - halfSize + float2(r);
    return min(max(q.x, q.y), 0.0f) + length(max(q, float2(0.0f))) - r;
}

static inline float sdSegment(float2 p, float2 a, float2 b) {
    float2 pa = p - a;
    float2 ba = b - a;
    float denom = dot(ba, ba);
    float h = (denom > 1e-6f) ? clamp(dot(pa, ba) / denom, 0.0f, 1.0f) : 0.0f;
    return length(pa - ba * h);
}

static inline float shadowErf(float x) {
    float s = sign(x);
    float a = abs(x);
    float poly = 1.0f + (0.278393f + (0.230389f + 0.078108f * (a * a)) * a) * a;
    float sq = poly * poly;
    return s - s / (sq * sq);
}

static inline float4 blendInnerStroke(float4 fill, float4 border, float signedDist,
                                      float borderWidthPx, float effDpr) {
    if (borderWidthPx <= 0.0f || border.a <= 0.0f) {
        return fill;
    }
    float innerDist = signedDist + borderWidthPx;
    float strokeMix = clamp(0.5f + innerDist * effDpr, 0.0f, 1.0f);
    float outAlpha = mix(fill.a, border.a, strokeMix);
    float3 outRgb = (outAlpha > 1e-5f)
        ? (mix(fill.rgb * fill.a, border.rgb * border.a, strokeMix) / outAlpha)
        : border.rgb;
    return float4(outRgb, outAlpha);
}

struct FragOut {
    float4 color [[color(0), index(0)]];
    float4 mask [[color(0), index(1)]];
};

static inline float srgbChannelToLinear(float c) {
    return (c <= 0.04045f) ? (c / 12.92f) : pow((c + 0.055f) / 1.055f, 2.4f);
}

static inline float3 srgbToLinear(float3 srgb) {
    return float3(
        srgbChannelToLinear(srgb.r),
        srgbChannelToLinear(srgb.g),
        srgbChannelToLinear(srgb.b));
}

fragment FragOut scene_fragment(
    SceneVertexOut in [[stage_in]],
    const device float4 *clipRects [[buffer(0)]],
    constant PushConstants &uPush [[buffer(3)]],
    texture2d<float> glyphAtlas [[texture(0)]],
    array<texture2d<float>, 32> textures [[texture(1)]],
    texture2d<float> glyphAtlasRgba [[texture(33)]],
    sampler linearSampler [[sampler(0)]]) {
    uint kind = in.flags.x;
    uint cornerMask = in.flags.y;
    uint texSlot = in.flags.z;
    uint clipSlot = in.flags.w;

    float4 clip = clipRects[clipSlot];
    if (clip.z <= clip.x || clip.w <= clip.y) {
        discard_fragment();
    }
    float dpr = max(uPush.devicePixelRatio, 0.5f);
    float2 clipDist = min(in.worldPos - clip.xy, clip.zw - in.worldPos);
    float clipAlpha = clamp(min(clipDist.x, clipDist.y) * dpr + 0.5f, 0.0f, 1.0f);
    if (clipAlpha <= 0.001f) {
        discard_fragment();
    }

    float radiusPx = in.params.x;
    float borderWidthPx = in.params.y;
    float angleDeg = in.params.z;
    float effDpr = in.params.w;

    float4 color = float4(0.0f);

    if (kind == 0u) {
        float d = sdRoundedBox(in.localPos, in.halfSize, cornerMask, radiusPx);
        float outerCov = clamp(0.5f - d * effDpr, 0.0f, 1.0f);
        color = blendInnerStroke(in.fill, in.border, d, borderWidthPx, effDpr);
        color.a *= outerCov;
    } else if (kind == 1u || kind == 6u) {
        float d = sdRoundedBox(in.localPos, in.halfSize, cornerMask, radiusPx);
        float outerCov = clamp(0.5f - d * effDpr, 0.0f, 1.0f);
        float2 uv = in.uv;
        if (kind == 6u) {
            /* The linear sampler returns a single texel unfiltered when sampled at its center. */
            float2 texSize = float2(textures[texSlot & 31u].get_width(),
                                    textures[texSlot & 31u].get_height());
            uv = (floor(uv * texSize) + 0.5f) / texSize;
        }
        float4 texel = textures[texSlot & 31u].sample(linearSampler, uv, level(0.0f));
        float4 base = float4(texel.rgb * in.fill.rgb, texel.a * in.fill.a);
        color = blendInnerStroke(base, in.border, d, borderWidthPx, effDpr);
        color.a *= outerCov;
    } else if (kind == 2u) {
        float4 sampleTex;
        if (texSlot == 0u) {
            bool useRgbaAtlas = (cornerMask == 1u || cornerMask == 2u);
            float2 texSize = useRgbaAtlas
                ? float2(float(glyphAtlasRgba.get_width()), float(glyphAtlasRgba.get_height()))
                : float2(float(glyphAtlas.get_width()), float(glyphAtlas.get_height()));
            float2 uvMinF = float2(float(in.rawUv.x), float(in.rawUv.y)) * (1.0f / 65535.0f);
            float2 uvMaxF = float2(float(in.rawUv.z), float(in.rawUv.w)) * (1.0f / 65535.0f);
            int2 texMin = int2(round(uvMinF * texSize));
            int2 texMax = max(int2(round(uvMaxF * texSize)), texMin + int2(1));
            float2 texSpan = float2(texMax - texMin);
            bool oneToOne = (in.linearIdentity != 0u) && (texSize.x > 0.0f) && (texSize.y > 0.0f) &&
                            abs(in.glyphPx.z - texSpan.x) < 0.25f && abs(in.glyphPx.w - texSpan.y) < 0.25f;
            if (oneToOne) {
                int2 localPx = int2(floor(in.position.xy - in.glyphPx.xy));
                uint2 coord = uint2(clamp(texMin + localPx, texMin, texMax - int2(1)));
                sampleTex = useRgbaAtlas ? glyphAtlasRgba.read(coord, 0) : glyphAtlas.read(coord, 0);
            } else {
                float2 halfTexel = 0.5f / max(texSize, float2(1.0f));
                float2 clampedUv = clamp(
                    in.uv,
                    float2(texMin) / max(texSize, float2(1.0f)) + halfTexel,
                    float2(texMax) / max(texSize, float2(1.0f)) - halfTexel);
                sampleTex = useRgbaAtlas
                    ? glyphAtlasRgba.sample(linearSampler, clampedUv, level(0.0f))
                    : glyphAtlas.sample(linearSampler, clampedUv, level(0.0f));
            }
        } else {
            sampleTex = textures[texSlot & 31u].sample(linearSampler, in.uv, level(0.0f));
        }

        if (cornerMask == 1u) {
            color = float4(sampleTex.rgb, sampleTex.a * in.fill.a);
        } else if (cornerMask == 2u) {
            float3 covRgb = clamp(sampleTex.rgb, 0.0f, 1.0f);
            float3 maskRgb = covRgb * in.fill.a * clipAlpha;
            float maskA = max(max(maskRgb.r, maskRgb.g), maskRgb.b);
            if (maskA <= 0.001f) {
                discard_fragment();
            }
            float lumaA = dot(maskRgb, float3(0.2126f, 0.7152f, 0.0722f));
            FragOut fo;
            fo.color = float4(in.fill.rgb * maskRgb, lumaA);
            fo.mask = float4(maskRgb, lumaA);
            return fo;
        } else {
            float cov = sampleTex.r;
            color = float4(in.fill.rgb, in.fill.a * cov);
        }
    } else if (kind == 3u) {
        float blurSigma = max(borderWidthPx * 0.5f, 0.5f);
        float d = sdRoundedBox(in.localPos, in.halfSize, cornerMask, radiusPx);
        float falloff = 0.5f * (1.0f - shadowErf(d / (blurSigma * 1.41421356f)));
        color = float4(in.fill.rgb, in.fill.a * clamp(falloff, 0.0f, 1.0f));
    } else if (kind == 4u) {
        float rad = angleDeg * (3.14159265f / 180.0f);
        float cs = cos(rad);
        float sn = sin(rad);
        float2 p = float2(cs * in.localPos.x + sn * in.localPos.y,
                          -sn * in.localPos.x + cs * in.localPos.y);
        float arm = min(in.halfSize.x, in.halfSize.y) * 0.72f;
        float2 upper = float2(-arm * 0.48f, -arm * 0.88f);
        float2 tip = float2(arm * 0.48f, 0.0f);
        float2 lower = float2(-arm * 0.48f, arm * 0.88f);
        float strokeHalf = max(borderWidthPx, 1.2f) * 0.5f;
        float d = min(sdSegment(p, upper, tip), sdSegment(p, tip, lower)) - strokeHalf;
        float cov = clamp(0.5f - d * effDpr, 0.0f, 1.0f);
        color = float4(in.fill.rgb, in.fill.a * cov);
    } else if (kind == 5u) {
        float strokeWidth = max(borderWidthPx, 1.8f);
        float ringRadius = max(min(in.halfSize.x, in.halfSize.y) - strokeWidth * 0.5f, 1.0f);
        float phase = float(uPush.frameTimeMs % 1000u) * 0.0062831853f;
        float cs = cos(phase);
        float sn = sin(phase);
        float2 p = float2(cs * in.localPos.x + sn * in.localPos.y,
                          -sn * in.localPos.x + cs * in.localPos.y);
        p.x = abs(p.x);
        const float2 arcSc = float2(0.81915204f, -0.57357644f);
        float dRing = (arcSc.y * p.x > arcSc.x * p.y)
            ? length(p - arcSc * ringRadius)
            : abs(length(p) - ringRadius);
        float d = dRing - strokeWidth * 0.5f;
        float cov = clamp(0.5f - d * effDpr, 0.0f, 1.0f);
        color = float4(in.fill.rgb, in.fill.a * cov);
    }

    color.a *= clipAlpha;
    if (color.a <= 0.001f) {
        discard_fragment();
    }
    FragOut fo;
    fo.color = float4(color.rgb * color.a, color.a);
    fo.mask = float4(color.a);
    return fo;
}

/* ---- Cell-grid & pixel-space UI shaders (wsap-framework parity) ---- */

#define WUI_TK_SHAPE_FN static inline
#define WUI_TK_SHAPE_SQRT(x) sqrt(x)
#define WUI_TK_SHAPE_EXP(x) exp(x)
#include "scene/spi/shape_math.h"

#define GRID_MODE_SOLID 0u
#define GRID_MODE_ALPHA 1u
#define GRID_MODE_COLOR 2u
#define GRID_MODE_IMAGE 3u
#define GRID_MODE_SUBPX 4u
#define GRID_MODE_IMAGE_LINEAR 5u
#define GRID_MODE_GPU_IMAGE 10u
#define GRID_MODE_GPU_IMAGE_LINEAR 11u
#define GRID_MODE_LINE 12u
#define GRID_MODE_TRIANGLE 13u
#define GRID_MODE_LINEAR_GRAD 14u
#define GRID_MODE_RADIAL_GRAD 15u

#define GRID_BLEND_MULTIPLY 3u
#define GRID_BLEND_NONE 4u

#define GRID_SHAPE_ROUNDED 1u
#define GRID_SHAPE_CIRCLE 2u
#define GRID_SHAPE_SHADOW 3u

struct GridUniforms {
    float2 ndc_scale;
};

static inline float2 grid_quad_corner(uint vertex_id) {
    return float2(float(vertex_id & 1u), float((vertex_id >> 1u) & 1u));
}

static inline float4 grid_pixel_to_ndc(float2 pos, float2 ndc_scale) {
    return float4(fma(pos, ndc_scale, float2(-1.0f, 1.0f)), 0.0f, 1.0f);
}

struct GridGlyphInstance {
    float4 rect;
    float4 uv;
    float4 color;
    uint mode;
    uint blend;
    uint pad0;
    uint pad1;
};

struct GridFragUniforms {
    uint channel;
    uint rclip_count;
    uint pad0;
    uint pad1;
    float4 rclip0_rect;
    float4 rclip0_radii;
    float4 rclip1_rect;
    float4 rclip1_radii;
};

static inline float grid_eval_rclip(float2 p, constant GridFragUniforms &u) {
    if (u.rclip_count == 0u) {
        return 1.0f;
    }
    int c = wui_tk_shape_rrect_radii_cov(
        p.x, p.y, u.rclip0_rect.x, u.rclip0_rect.y, u.rclip0_rect.z, u.rclip0_rect.w,
        u.rclip0_radii.x, u.rclip0_radii.y, u.rclip0_radii.z, u.rclip0_radii.w);
    if (c <= 0) {
        return 0.0f;
    }
    if (u.rclip_count > 1u) {
        int c2 = wui_tk_shape_rrect_radii_cov(
            p.x, p.y, u.rclip1_rect.x, u.rclip1_rect.y, u.rclip1_rect.z, u.rclip1_rect.w,
            u.rclip1_radii.x, u.rclip1_radii.y, u.rclip1_radii.z, u.rclip1_radii.w);
        c = (c * c2 + 127) / 255;
    }
    return float(c) / 255.0f;
}

static inline float grid_image_corner_cov(float2 local_px, float2 box_size, float radius) {
    if (!(radius > 0.0f)) {
        return 1.0f;
    }
    float2 p = floor(local_px);
    float2 first = float2(radius - 0.5f);
    float2 last = box_size - float2(radius + 0.5f);
    float2 d = p - clamp(p, first, last);
    return any(d == 0.0f)
        ? 1.0f
        : float(wui_tk_shape_corner_cov(d.x, d.y, radius)) / 255.0f;
}

struct GridDualFragOut {
    half4 color [[color(0), index(0)]];
    half4 mask [[color(0), index(1)]];
};

/* ---- Ultra-lean specialized pipelines (no rclip, minimal varyings) ---- */

struct GridSolidVertexOut {
    float4 position [[position]];
    half4 color [[flat]];
};

vertex GridSolidVertexOut grid_solid_vertex(
    uint vertex_id [[vertex_id]],
    uint instance_id [[instance_id]],
    const device GridGlyphInstance *instances [[buffer(0)]],
    constant GridUniforms &uniforms [[buffer(1)]]) {
    GridGlyphInstance in = instances[instance_id];
    float2 corner = grid_quad_corner(vertex_id);
    float2 pos = in.rect.xy + corner * in.rect.zw;
    float dim = (in.blend == GRID_BLEND_NONE) ? 1.0f : in.color.a;
    GridSolidVertexOut out;
    out.position = grid_pixel_to_ndc(pos, uniforms.ndc_scale);
    out.color = half4(half3(in.color.rgb * dim), half(in.color.a));
    return out;
}

fragment half4 grid_solid_fragment(GridSolidVertexOut in [[stage_in]]) {
    return in.color;
}

struct GridAlphaVertexOut {
    float4 position [[position]];
    float2 uv;
    half4 color [[flat]];
};

vertex GridAlphaVertexOut grid_alpha_vertex(
    uint vertex_id [[vertex_id]],
    uint instance_id [[instance_id]],
    const device GridGlyphInstance *instances [[buffer(0)]],
    constant GridUniforms &uniforms [[buffer(1)]]) {
    GridGlyphInstance in = instances[instance_id];
    float2 corner = grid_quad_corner(vertex_id);
    float2 pos = in.rect.xy + corner * in.rect.zw;
    GridAlphaVertexOut out;
    out.position = grid_pixel_to_ndc(pos, uniforms.ndc_scale);
    out.uv = mix(in.uv.xy, in.uv.zw, corner);
    out.color = half4(in.color);
    return out;
}

fragment half4 grid_alpha_fragment(
    GridAlphaVertexOut in [[stage_in]],
    texture2d<half, access::read> atlas [[texture(0)]]) {
    half a = in.color.a * atlas.read(uint2(in.uv)).a;
    return half4(in.color.rgb * a, a);
}

fragment GridDualFragOut grid_subpx_fast_fragment(
    GridAlphaVertexOut in [[stage_in]],
    texture2d<half, access::read> atlas [[texture(0)]]) {
    half3 cov = atlas.read(uint2(in.uv)).rgb;
    half3 mask_rgb = cov * in.color.a;
    GridDualFragOut out;
    out.color = half4(in.color.rgb * mask_rgb, half(0.0));
    out.mask = half4(mask_rgb, half(0.0));
    return out;
}

fragment GridDualFragOut grid_subpx_rclip_fragment(
    GridAlphaVertexOut in [[stage_in]],
    texture2d<half, access::read> atlas [[texture(0)]],
    constant GridFragUniforms &u [[buffer(0)]]) {
    float rclip_cov = grid_eval_rclip(floor(in.position.xy), u);
    if (rclip_cov <= 0.0f) {
        discard_fragment();
    }
    half3 cov = atlas.read(uint2(in.uv)).rgb;
    half3 mask_rgb = cov * (in.color.a * half(rclip_cov));
    GridDualFragOut out;
    out.color = half4(in.color.rgb * mask_rgb, half(0.0));
    out.mask = half4(mask_rgb, half(0.0));
    return out;
}

fragment half4 grid_copy_fragment(
    GridAlphaVertexOut in [[stage_in]],
    texture2d<half, access::read> pixels [[texture(0)]]) {
    return pixels.read(uint2(in.uv));
}

struct GridFastVertexOut {
    float4 position [[position]];
    float2 uv;
    half4 color [[flat]];
    uint mode [[flat]];
};

vertex GridFastVertexOut grid_fast_vertex(
    uint vertex_id [[vertex_id]],
    uint instance_id [[instance_id]],
    const device GridGlyphInstance *instances [[buffer(0)]],
    constant GridUniforms &uniforms [[buffer(1)]]) {
    GridGlyphInstance in = instances[instance_id];
    float2 corner = grid_quad_corner(vertex_id);
    float2 pos = in.rect.xy + corner * in.rect.zw;
    GridFastVertexOut out;
    out.position = grid_pixel_to_ndc(pos, uniforms.ndc_scale);
    out.uv = mix(in.uv.xy, in.uv.zw, corner);
    if (in.mode == GRID_MODE_SOLID) {
        float dim = (in.blend == GRID_BLEND_NONE) ? 1.0f : in.color.a;
        out.color = half4(half3(in.color.rgb * dim), half(in.color.a));
    } else if (in.mode == GRID_MODE_COLOR) {
        float dim = (in.blend == GRID_BLEND_NONE) ? 1.0f : in.color.a;
        out.color = half4(half(1.0), half(1.0), half(1.0), half(dim));
    } else {
        out.color = half4(in.color);
    }
    out.mode = in.mode;
    return out;
}

fragment half4 grid_fast_fragment(
    GridFastVertexOut in [[stage_in]],
    texture2d<half, access::read> atlas [[texture(0)]]) {
    half4 c = in.color;
    if (in.mode == GRID_MODE_ALPHA) {
        half a = c.a * atlas.read(uint2(in.uv)).a;
        return half4(c.rgb * a, a);
    }
    if (in.mode == GRID_MODE_SOLID) {
        return c;
    }
    return atlas.read(uint2(in.uv)) * c.a;
}

fragment GridDualFragOut grid_fast_dual_fragment(
    GridFastVertexOut in [[stage_in]],
    texture2d<half, access::read> atlas [[texture(0)]]) {
    half4 c = in.color;
    GridDualFragOut out;
    if (in.mode == GRID_MODE_SUBPX) {
        half3 mask_rgb = atlas.read(uint2(in.uv)).rgb * c.a;
        out.color = half4(c.rgb * mask_rgb, half(0.0));
        out.mask = half4(mask_rgb, half(0.0));
        return out;
    }
    if (in.mode == GRID_MODE_ALPHA) {
        half a = c.a * atlas.read(uint2(in.uv)).a;
        out.color = half4(c.rgb * a, a);
        out.mask = half4(a);
        return out;
    }
    if (in.mode == GRID_MODE_SOLID) {
        out.color = c;
        out.mask = half4(c.a);
        return out;
    }
    half4 t = atlas.read(uint2(in.uv)) * c.a;
    out.color = t;
    out.mask = half4(t.a);
    return out;
}

/* ---- General UI pipeline (images, lines, triangles, gradients, rclips) ---- */

struct GridGlyphVertexOut {
    float4 position [[position]];
    float2 uv;
    float4 uv_rect [[flat]];
    float4 color [[flat]];
    float2 local_px;
    float2 box_size [[flat]];
    uint mode [[flat]];
    uint blend [[flat]];
    uint extra0 [[flat]];
};

vertex GridGlyphVertexOut grid_glyph_vertex(
    uint vertex_id [[vertex_id]],
    uint instance_id [[instance_id]],
    const device GridGlyphInstance *instances [[buffer(0)]],
    constant GridUniforms &uniforms [[buffer(1)]]) {
    GridGlyphInstance in = instances[instance_id];
    float2 corner = grid_quad_corner(vertex_id);
    float2 pos;
    if (in.mode == GRID_MODE_TRIANGLE) {
        if (vertex_id == 0u) {
            pos = in.rect.xy;
        } else if (vertex_id == 1u) {
            pos = in.rect.zw;
        } else {
            pos = in.uv.xy;
        }
    } else {
        pos = in.rect.xy + corner * in.rect.zw;
    }
    GridGlyphVertexOut out;
    out.position = grid_pixel_to_ndc(pos, uniforms.ndc_scale);
    out.local_px = float2(0.0f);
    out.box_size = float2(0.0f);
    out.uv_rect = in.uv;
    if (in.mode == GRID_MODE_ALPHA || in.mode == GRID_MODE_SOLID ||
        in.mode == GRID_MODE_SUBPX || in.mode == GRID_MODE_COLOR) {
        out.uv = mix(in.uv.xy, in.uv.zw, corner);
    } else if (in.mode == GRID_MODE_LINE || in.mode == GRID_MODE_LINEAR_GRAD ||
               in.mode == GRID_MODE_RADIAL_GRAD) {
        out.uv = pos;
    } else if (in.mode == GRID_MODE_GPU_IMAGE || in.mode == GRID_MODE_GPU_IMAGE_LINEAR ||
               in.mode == GRID_MODE_IMAGE || in.mode == GRID_MODE_IMAGE_LINEAR) {
        out.uv = mix(in.uv.xy, in.uv.zw, corner);
        out.local_px = corner * in.rect.zw;
        out.box_size = in.rect.zw;
    } else {
        out.uv = mix(in.uv.xy, in.uv.zw, corner);
    }
    out.color = in.color;
    out.mode = in.mode;
    out.blend = in.blend;
    out.extra0 = in.pad0;
    return out;
}

static inline float4 grid_image_sample(
    texture2d<float> image, float2 uv, bool linear, float4 uv_rect) {
    int2 lo = int2(uv_rect.xy);
    int2 hi = max(int2(uv_rect.zw) - int2(1), lo);
    if (!linear) {
        return image.read(uint2(clamp(int2(floor(uv)), lo, hi)));
    }
    /* Clamp to the source rectangle's texel centers, not just to the texture.
     * This prevents filtering into adjacent texels in a crop or clipped quad. */
    constexpr sampler bilinear(coord::pixel, address::clamp_to_edge, filter::linear);
    return image.sample(bilinear, clamp(uv, float2(lo) + 0.5f, float2(hi) + 0.5f));
}

static inline float4 grid_apply_rclip(float4 src, uint blend, float rclip_cov, bool has_rclip) {
    if (!has_rclip) {
        return src;
    }
    if (blend == GRID_BLEND_MULTIPLY) {
        return mix(float4(1.0f, 1.0f, 1.0f, 0.0f), src, rclip_cov);
    }
    if (blend == GRID_BLEND_NONE) {
        return float4(src.rgb, rclip_cov);
    }
    return src * rclip_cov;
}

static inline float4 grid_glyph_eval(
    GridGlyphVertexOut in,
    texture2d<float, access::read> atlas,
    texture2d<float> image,
    float rclip_cov,
    bool has_rclip) {
    float4 c = in.color;
    if (in.mode == GRID_MODE_ALPHA) {
        float a = c.a * atlas.read(uint2(in.uv)).a;
        return grid_apply_rclip(float4(c.rgb * a, a), in.blend, rclip_cov, has_rclip);
    }
    float dim = (in.blend == GRID_BLEND_NONE) ? 1.0f : c.a;
    if (in.mode == GRID_MODE_SOLID || in.mode == GRID_MODE_TRIANGLE) {
        return grid_apply_rclip(float4(c.rgb * dim, c.a), in.blend, rclip_cov, has_rclip);
    }
    if (in.mode == GRID_MODE_COLOR) {
        return grid_apply_rclip(atlas.read(uint2(in.uv)) * dim, in.blend, rclip_cov, has_rclip);
    }
    if (in.mode == GRID_MODE_IMAGE || in.mode == GRID_MODE_IMAGE_LINEAR) {
        float cov = grid_image_corner_cov(in.local_px, in.box_size, as_type<float>(in.extra0));
        if (cov <= 0.0f) {
            discard_fragment();
        }
        float4 t = grid_image_sample(image, in.uv, in.mode == GRID_MODE_IMAGE_LINEAR, in.uv_rect);
        float a = t.a * c.a * cov;
        return grid_apply_rclip(float4(t.rgb * c.rgb * (dim * cov), a), in.blend, rclip_cov, has_rclip);
    }
    if (in.mode == GRID_MODE_GPU_IMAGE || in.mode == GRID_MODE_GPU_IMAGE_LINEAR) {
        float cov = grid_image_corner_cov(in.local_px, in.box_size, as_type<float>(in.extra0));
        if (cov <= 0.0f) {
            discard_fragment();
        }
        int2 tex_sz = max(int2(image.get_width(), image.get_height()), int2(1));
        float2 tex_sz_f = float2(tex_sz);
        int2 lo = clamp(int2(floor(in.uv_rect.xy * tex_sz_f)), int2(0), tex_sz - int2(1));
        int2 hi = clamp(int2(ceil(in.uv_rect.zw * tex_sz_f)) - int2(1), lo, tex_sz - int2(1));
        float4 t;
        if (in.mode == GRID_MODE_GPU_IMAGE) {
            t = image.read(uint2(clamp(int2(floor(in.uv * tex_sz_f)), lo, hi)));
        } else {
            constexpr sampler bilinear(coord::pixel, address::clamp_to_edge, filter::linear);
            t = image.sample(bilinear, clamp(in.uv * tex_sz_f, float2(lo) + 0.5f, float2(hi) + 0.5f));
        }
        float a = t.a * c.a * cov;
        if (a <= 0.0f) {
            discard_fragment();
        }
        float dim_a = (in.blend == GRID_BLEND_NONE) ? 1.0f : a;
        return grid_apply_rclip(float4(t.rgb * c.rgb * dim_a, a), in.blend, rclip_cov, has_rclip);
    }
    if (in.mode == GRID_MODE_LINE) {
        float half_w = as_type<float>(in.extra0);
        float dist = sdSegment(in.uv, in.uv_rect.xy, in.uv_rect.zw);
        float cov = clamp(half_w + 0.5f - dist, 0.0f, 1.0f);
        if (cov <= 0.0f) {
            discard_fragment();
        }
        float a = c.a * cov;
        if (in.blend != GRID_BLEND_NONE && a <= 0.0f) {
            discard_fragment();
        }
        float dim_a = (in.blend == GRID_BLEND_NONE) ? 1.0f : a;
        return grid_apply_rclip(float4(c.rgb * dim_a, a), in.blend, rclip_cov, has_rclip);
    }
    float t;
    if (in.mode == GRID_MODE_RADIAL_GRAD) {
        float radius = in.uv_rect.z;
        t = radius > 0.0f ? length(in.uv - in.uv_rect.xy) / radius : 1.0f;
    } else {
        float2 v = in.uv_rect.zw - in.uv_rect.xy;
        float len2 = dot(v, v);
        t = len2 > 0.0f ? dot(in.uv - in.uv_rect.xy, v) / len2 : 0.0f;
    }
    t = clamp(t, 0.0f, 1.0f);
    float4 c1 = unpackUnorm4x8_le(in.extra0);
    float4 g = mix(c, c1, t);
    if (in.blend != GRID_BLEND_NONE && g.a <= 0.0f) {
        discard_fragment();
    }
    float dim_g = (in.blend == GRID_BLEND_NONE) ? 1.0f : g.a;
    return grid_apply_rclip(float4(g.rgb * dim_g, g.a), in.blend, rclip_cov, has_rclip);
}

fragment float4 grid_glyph_fragment(
    GridGlyphVertexOut in [[stage_in]],
    texture2d<float, access::read> atlas [[texture(0)]],
    texture2d<float> image [[texture(1)]]) {
    return grid_glyph_eval(in, atlas, image, 1.0f, false);
}

fragment float4 grid_glyph_rclip_fragment(
    GridGlyphVertexOut in [[stage_in]],
    texture2d<float, access::read> atlas [[texture(0)]],
    texture2d<float> image [[texture(1)]],
    constant GridFragUniforms &u [[buffer(0)]]) {
    float rclip_cov = grid_eval_rclip(floor(in.position.xy), u);
    if (rclip_cov <= 0.0f) {
        discard_fragment();
    }
    return grid_glyph_eval(in, atlas, image, rclip_cov, true);
}

struct GridShapeInstance {
    float4 rect;
    float4 color;
    float radius;
    uint mode;
    uint blur;
    uint blend;
};

struct GridShapeVertexOut {
    float4 position [[position]];
    // Rounded rect: inner bounds. Circle: center in xy. Shadow: painted rect.
    float4 bounds [[flat]];
    float4 color [[flat]];
    float2 local_px;
    float2 box_size [[flat]];
    float radius [[flat]];
    uint mode [[flat]];
    uint blur [[flat]];
};

vertex GridShapeVertexOut grid_shape_vertex(
    uint vertex_id [[vertex_id]],
    uint instance_id [[instance_id]],
    const device GridShapeInstance *instances [[buffer(0)]],
    constant GridUniforms &uniforms [[buffer(1)]]) {
    GridShapeInstance in = instances[instance_id];
    float2 corner = grid_quad_corner(vertex_id);
    float2 pos = in.rect.xy + corner * in.rect.zw;
    GridShapeVertexOut out;
    out.position = grid_pixel_to_ndc(pos, uniforms.ndc_scale);
    out.bounds = in.rect;
    out.local_px = corner * in.rect.zw;
    out.box_size = in.rect.zw;
    if (in.mode == GRID_SHAPE_ROUNDED) {
        /* Opposite corner centers are constant across the whole quad. */
        float2 first = in.rect.xy + in.radius - 0.5f;
        float2 last = in.rect.xy + in.rect.zw - in.radius - 0.5f;
        out.bounds = float4(first, last);
    } else if (in.mode == GRID_SHAPE_CIRCLE) {
        out.bounds.xy = in.rect.xy + in.radius - 0.5f;
    }
    out.color = in.color;
    out.radius = in.radius;
    out.mode = in.mode;
    out.blur = in.blur;
    return out;
}

static inline int grid_shadow_edge_at(int p, int extent, float sigma) {
    if (p < -extent) return 0;
    if (p > extent) return 255;
    return wui_tk_shape_shadow_edge(p, sigma);
}

static inline int grid_shadow_slab(int p, int len, int extent, float sigma) {
    int near_edge = grid_shadow_edge_at(p, extent, sigma);
    int far_edge = grid_shadow_edge_at(len - 1 - p, extent, sigma);
    return near_edge + far_edge > 255 ? near_edge + far_edge - 255 : 0;
}

static inline int grid_shadow_coverage(int2 pixel, float4 painted, int radius, int blur) {
    float sigma = float(blur) * 0.5f;
    int extent = (blur * 3 + 1) / 2;
    int2 box_pos = int2(painted.xy) + extent;
    int2 box_size = max(int2(painted.zw) - 2 * extent, int2(0));
    int px = pixel.x - box_pos.x;
    int py = pixel.y - box_pos.y;
    int span = 2 * (radius + extent);
    if (radius > 0 && box_size.x >= span && box_size.y >= span) {
        int cx = min(px + extent, box_size.x - 1 - px + extent);
        int cy = min(py + extent, box_size.y - 1 - py + extent);
        if (cx < radius + 2 * extent && cy < radius + 2 * extent) {
            if (cx < 0 || cy < 0) return 0;
            float x = float(cx - extent) + 0.5f;
            float y = float(cy - extent) + 0.5f;
            float r = float(radius);
            int n = radius * 4 < 32 ? 32 : radius * 4;
            float sum = 0.0f;
            for (int k = 0; k < n; k++) {
                float v = wui_tk_shape_shadow_slice(r, k, n);
                sum += wui_tk_shape_shadow_row_term(y, v, r, n, sigma) *
                       wui_tk_shape_shadow_col_term(x, v, r, sigma);
            }
            return wui_tk_shape_shadow_tile(sum, x, y, r, sigma);
        }
    }
    int sx = grid_shadow_slab(px, box_size.x, extent, sigma);
    int sy = grid_shadow_slab(py, box_size.y, extent, sigma);
    return (sx * sy + 127) / 255;
}

static inline float4 grid_shape_eval(GridShapeVertexOut in, float rclip_cov) {
    float2 p = floor(in.position.xy);
    float cov;
    if (in.mode == GRID_SHAPE_ROUNDED) {
        float2 d = p - clamp(p, in.bounds.xy, in.bounds.zw);
        int outer_c = any(d == 0.0f)
            ? 255 : wui_tk_shape_corner_cov(d.x, d.y, in.radius);
        if (in.blur != 0u && outer_c > 0) {
            float stroke = float(in.blur);
            float2 lp = floor(in.local_px);
            if (lp.x >= stroke && lp.x < in.box_size.x - stroke &&
                lp.y >= stroke && lp.y < in.box_size.y - stroke) {
                float ir = in.radius - stroke;
                int inner_c = (ir > 0.0f)
                    ? (any(d == 0.0f) ? 255 : wui_tk_shape_corner_cov(d.x, d.y, ir))
                    : 255;
                outer_c = max(outer_c - inner_c, 0);
            }
        }
        cov = float(outer_c) / 255.0f;
    } else if (in.mode == GRID_SHAPE_CIRCLE) {
        cov = float(wui_tk_shape_circle_cov(p.x, p.y, in.bounds.x, in.bounds.y, in.radius)) / 255.0f;
    } else {
        cov = float(grid_shadow_coverage(int2(p), in.bounds, int(in.radius), int(in.blur))) / 255.0f;
    }
    float a = in.color.a * cov * rclip_cov;
    return float4(in.color.rgb * a, a);
}

fragment float4 grid_shape_fragment(GridShapeVertexOut in [[stage_in]]) {
    return grid_shape_eval(in, 1.0f);
}

fragment float4 grid_shape_rclip_fragment(
    GridShapeVertexOut in [[stage_in]],
    constant GridFragUniforms &u [[buffer(0)]]) {
    float rclip_cov = grid_eval_rclip(floor(in.position.xy), u);
    if (rclip_cov <= 0.0f) {
        discard_fragment();
    }
    return grid_shape_eval(in, rclip_cov);
}
