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

struct UiWaveformDrawGpu {
    uint sampleOffset;
    uint sampleCount;
    float sourceStartSample;
    float samplesPerLogicalPx;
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
    } else if (kind == 0u || kind == 4u || kind == 5u || kind == 6u) {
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

static inline float sdPlayheadCap(float2 p, float2 halfSize) {
    float w = max(halfSize.x, 0.5f);
    float h = max(halfSize.y, 0.5f);
    float shoulderY = -h + 2.0f * h * 0.52f;

    float2 verts[5] = {
        float2(-w, -h),
        float2(w, -h),
        float2(w, shoulderY),
        float2(0.0f, h),
        float2(-w, shoulderY)
    };

    float minDistSq = dot(p - verts[0], p - verts[0]);
    float winding = 1.0f;
    int prev = 4;
    for (int i = 0; i < 5; i++) {
        float2 edge = verts[prev] - verts[i];
        float2 rel = p - verts[i];
        float edgeLenSq = max(dot(edge, edge), 1e-6f);
        float2 perp = rel - edge * clamp(dot(rel, edge) / edgeLenSq, 0.0f, 1.0f);
        minDistSq = min(minDistSq, dot(perp, perp));

        bool3 cond = bool3(p.y >= verts[i].y, p.y < verts[prev].y, edge.x * rel.y > edge.y * rel.x);
        if (all(cond) || all(!cond)) {
            winding = -winding;
        }
        prev = i;
    }
    return winding * sqrt(minDistSq);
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

static inline uint readWaveformPeak16(const device uint *packedPeaks, uint sampleIndex) {
    uint word = packedPeaks[sampleIndex >> 1u];
    return ((sampleIndex & 1u) == 0u) ? (word & 0xFFFFu) : ((word >> 16u) & 0xFFFFu);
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

static inline float linearChannelToSrgb(float u) {
    return (u <= 0.0031308f) ? (u * 12.92f) : (1.055f * pow(max(u, 0.0f), 1.0f / 2.4f) - 0.055f);
}

static inline float3 linearToSrgb(float3 lin) {
    return float3(
        linearChannelToSrgb(lin.r),
        linearChannelToSrgb(lin.g),
        linearChannelToSrgb(lin.b));
}

static inline float3 adjustGlyphCoverageSrgb(float3 cov, float3 fgSrgb) {
    float fgLum = clamp(dot(srgbToLinear(fgSrgb), float3(0.2126f, 0.7152f, 0.0722f)), 0.0f, 1.0f);
    float3 c = clamp(cov, 0.0f, 1.0f);
    float3 darkCurve = float3(1.0f) - linearToSrgb(float3(1.0f) - c);
    float3 lightCurve = linearToSrgb(c);
    return mix(darkCurve, lightCurve, fgLum);
}

fragment FragOut scene_fragment(
    SceneVertexOut in [[stage_in]],
    const device float4 *clipRects [[buffer(0)]],
    const device UiWaveformDrawGpu *waveformDraws [[buffer(1)]],
    const device uint *packedPeaks [[buffer(2)]],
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
    } else if (kind == 1u) {
        float d = sdRoundedBox(in.localPos, in.halfSize, cornerMask, radiusPx);
        float outerCov = clamp(0.5f - d * effDpr, 0.0f, 1.0f);
        float4 texel = textures[texSlot & 31u].sample(linearSampler, in.uv, level(0.0f));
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
            float3 covRgb = adjustGlyphCoverageSrgb(sampleTex.rgb, in.fill.rgb);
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
            float cov = adjustGlyphCoverageSrgb(float3(sampleTex.r), in.fill.rgb).r;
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
    } else if (kind == 6u) {
        float d = sdPlayheadCap(in.localPos, in.halfSize);
        float cov = clamp(0.5f - d * effDpr, 0.0f, 1.0f);
        color = blendInnerStroke(in.fill, in.border, d, borderWidthPx, effDpr);
        color.a *= cov;
    } else if (kind == 7u) {
        UiWaveformDrawGpu wf = waveformDraws[in.rawUv.x];
        if (wf.sampleCount == 0u) {
            discard_fragment();
        }
        float relX = clamp(in.localPos.x + in.halfSize.x, 0.0f, in.halfSize.x * 2.0f);
        float s0 = wf.sourceStartSample + relX * wf.samplesPerLogicalPx;
        float s1 = s0 + max(wf.samplesPerLogicalPx, 1.0f);
        uint maxPeak = 0u;
        if (s1 >= 0.0f && s0 < float(wf.sampleCount)) {
            int i0 = clamp(int(floor(s0)), 0, int(wf.sampleCount) - 1);
            int i1 = clamp(int(ceil(s1)), i0 + 1, int(wf.sampleCount));
            int span = i1 - i0;
            int taps = min(span, 32);
            for (int k = 0; k < taps; k++) {
                uint sampleIndex = wf.sampleOffset + uint(i0 + (k * span) / taps);
                maxPeak = max(maxPeak, readWaveformPeak16(packedPeaks, sampleIndex));
            }
        }
        float gain = (in.rawUv.y > 0u) ? (float(in.rawUv.y) * (1.0f / 256.0f)) : 1.0f;
        float amp = clamp((float(maxPeak) * (1.0f / 65535.0f)) * gain, 0.0f, 1.0f);
        float dBar = abs(in.localPos.y) - amp * in.halfSize.y;
        float cov = clamp(0.5f - dBar * effDpr, 0.0f, 1.0f);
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
