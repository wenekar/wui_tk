#version 450

/* Unified analytic SDF, glyph coverage, and textured quad fragment shader for
 * wui_tk_scene. Outputs straight-alpha sRGB RGBA for SRC_ALPHA /
 * ONE_MINUS_SRC_ALPHA blending on UNORM targets, with optional sRGB-to-linear
 * conversion when targeting an _SRGB swapchain. */

layout(constant_id = 0) const uint uOutputSrgbEncode = 0u;

layout(std430, set = 0, binding = 2) readonly buffer ClipBuffer {
    vec4 clipRects[];
};

layout(set = 0, binding = 5) uniform sampler2D uGlyphAtlas;
layout(set = 0, binding = 6) uniform sampler2D uTextures[32];
layout(set = 0, binding = 7) uniform sampler2D uGlyphAtlasRgba;

layout(push_constant) uniform PushConstants {
    float invViewportWidth;
    float invViewportHeight;
    float devicePixelRatio;
    uint frameTimeMs;
} uPush;

layout(location = 0) in vec2 vWorldPos;
layout(location = 1) in vec2 vLocalPos;
layout(location = 2) in vec2 vUv;
layout(location = 3) flat in vec2 vHalfSize;
layout(location = 4) flat in vec4 vFill;
layout(location = 5) flat in vec4 vBorder;
layout(location = 6) flat in vec4 vParams;
layout(location = 7) flat in uvec4 vFlags;
layout(location = 8) flat in uvec4 vRawUv;
layout(location = 9) flat in vec4 vGlyphPx;
layout(location = 10) flat in uint vLinearIdentity;

#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
layout(location = 0, index = 0) out vec4 outColor;
layout(location = 0, index = 1) out vec4 outMask;
#else
layout(location = 0) out vec4 outColor;
#endif

float srgbChannelToLinear(float c) {
    return (c <= 0.04045) ? (c / 12.92) : pow((c + 0.055) / 1.055, 2.4);
}

vec3 srgbToLinear(vec3 srgb) {
    return vec3(
        srgbChannelToLinear(srgb.r),
        srgbChannelToLinear(srgb.g),
        srgbChannelToLinear(srgb.b));
}

float selectCornerRadius(vec2 p, uint cornerMask, float radius) {
    uint bit = (p.y < 0.0)
        ? ((p.x < 0.0) ? 1u : 2u)
        : ((p.x < 0.0) ? 8u : 4u);
    return ((cornerMask & bit) != 0u) ? radius : 0.0;
}

float sdRoundedBox(vec2 p, vec2 halfSize, uint cornerMask, float radius) {
    float r = min(selectCornerRadius(p, cornerMask, radius), min(halfSize.x, halfSize.y));
    vec2 q = abs(p) - halfSize + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}

float sdSegment(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a;
    vec2 ba = b - a;
    float denom = dot(ba, ba);
    float h = (denom > 1e-6) ? clamp(dot(pa, ba) / denom, 0.0, 1.0) : 0.0;
    return length(pa - ba * h);
}

float shadowErf(float x) {
    float s = sign(x);
    float a = abs(x);
    float poly = 1.0 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a;
    float sq = poly * poly;
    return s - s / (sq * sq);
}

vec4 blendInnerStroke(vec4 fill, vec4 border, float signedDist, float borderWidthPx, float effDpr) {
    if (borderWidthPx <= 0.0 || border.a <= 0.0) {
        return fill;
    }
    float innerDist = signedDist + borderWidthPx;
    float strokeMix = clamp(0.5 + innerDist * effDpr, 0.0, 1.0);
    float outAlpha = mix(fill.a, border.a, strokeMix);
    vec3 outRgb = (outAlpha > 1e-5)
        ? (mix(fill.rgb * fill.a, border.rgb * border.a, strokeMix) / outAlpha)
        : border.rgb;
    return vec4(outRgb, outAlpha);
}

/* Constant-index switch avoids requiring shaderSampledImageArrayDynamicIndexing
 * on baseline Vulkan 1.3 devices. */
vec4 sampleUiTexture(uint slot, vec2 uv) {
    switch (slot & 31u) {
        case 0u:  return textureLod(uTextures[0], uv, 0.0);
        case 1u:  return textureLod(uTextures[1], uv, 0.0);
        case 2u:  return textureLod(uTextures[2], uv, 0.0);
        case 3u:  return textureLod(uTextures[3], uv, 0.0);
        case 4u:  return textureLod(uTextures[4], uv, 0.0);
        case 5u:  return textureLod(uTextures[5], uv, 0.0);
        case 6u:  return textureLod(uTextures[6], uv, 0.0);
        case 7u:  return textureLod(uTextures[7], uv, 0.0);
        case 8u:  return textureLod(uTextures[8], uv, 0.0);
        case 9u:  return textureLod(uTextures[9], uv, 0.0);
        case 10u: return textureLod(uTextures[10], uv, 0.0);
        case 11u: return textureLod(uTextures[11], uv, 0.0);
        case 12u: return textureLod(uTextures[12], uv, 0.0);
        case 13u: return textureLod(uTextures[13], uv, 0.0);
        case 14u: return textureLod(uTextures[14], uv, 0.0);
        case 15u: return textureLod(uTextures[15], uv, 0.0);
        case 16u: return textureLod(uTextures[16], uv, 0.0);
        case 17u: return textureLod(uTextures[17], uv, 0.0);
        case 18u: return textureLod(uTextures[18], uv, 0.0);
        case 19u: return textureLod(uTextures[19], uv, 0.0);
        case 20u: return textureLod(uTextures[20], uv, 0.0);
        case 21u: return textureLod(uTextures[21], uv, 0.0);
        case 22u: return textureLod(uTextures[22], uv, 0.0);
        case 23u: return textureLod(uTextures[23], uv, 0.0);
        case 24u: return textureLod(uTextures[24], uv, 0.0);
        case 25u: return textureLod(uTextures[25], uv, 0.0);
        case 26u: return textureLod(uTextures[26], uv, 0.0);
        case 27u: return textureLod(uTextures[27], uv, 0.0);
        case 28u: return textureLod(uTextures[28], uv, 0.0);
        case 29u: return textureLod(uTextures[29], uv, 0.0);
        case 30u: return textureLod(uTextures[30], uv, 0.0);
        default:  return textureLod(uTextures[31], uv, 0.0);
    }
}

ivec2 uiTextureSize(uint slot) {
    switch (slot & 31u) {
        case 0u:  return textureSize(uTextures[0], 0);
        case 1u:  return textureSize(uTextures[1], 0);
        case 2u:  return textureSize(uTextures[2], 0);
        case 3u:  return textureSize(uTextures[3], 0);
        case 4u:  return textureSize(uTextures[4], 0);
        case 5u:  return textureSize(uTextures[5], 0);
        case 6u:  return textureSize(uTextures[6], 0);
        case 7u:  return textureSize(uTextures[7], 0);
        case 8u:  return textureSize(uTextures[8], 0);
        case 9u:  return textureSize(uTextures[9], 0);
        case 10u: return textureSize(uTextures[10], 0);
        case 11u: return textureSize(uTextures[11], 0);
        case 12u: return textureSize(uTextures[12], 0);
        case 13u: return textureSize(uTextures[13], 0);
        case 14u: return textureSize(uTextures[14], 0);
        case 15u: return textureSize(uTextures[15], 0);
        case 16u: return textureSize(uTextures[16], 0);
        case 17u: return textureSize(uTextures[17], 0);
        case 18u: return textureSize(uTextures[18], 0);
        case 19u: return textureSize(uTextures[19], 0);
        case 20u: return textureSize(uTextures[20], 0);
        case 21u: return textureSize(uTextures[21], 0);
        case 22u: return textureSize(uTextures[22], 0);
        case 23u: return textureSize(uTextures[23], 0);
        case 24u: return textureSize(uTextures[24], 0);
        case 25u: return textureSize(uTextures[25], 0);
        case 26u: return textureSize(uTextures[26], 0);
        case 27u: return textureSize(uTextures[27], 0);
        case 28u: return textureSize(uTextures[28], 0);
        case 29u: return textureSize(uTextures[29], 0);
        case 30u: return textureSize(uTextures[30], 0);
        default:  return textureSize(uTextures[31], 0);
    }
}

void main() {
    uint kind = vFlags.x;
    uint cornerMask = vFlags.y;
    uint texSlot = vFlags.z;
    uint clipSlot = vFlags.w;

    vec4 clip = clipRects[clipSlot];
    if (clip.z <= clip.x || clip.w <= clip.y) {
        discard;
    }
    float dpr = max(uPush.devicePixelRatio, 0.5);
    vec2 clipDist = min(vWorldPos - clip.xy, clip.zw - vWorldPos);
    float clipAlpha = clamp(min(clipDist.x, clipDist.y) * dpr + 0.5, 0.0, 1.0);
    if (clipAlpha <= 0.001) {
        discard;
    }

    float radiusPx = vParams.x;
    float borderWidthPx = vParams.y;
    float angleDeg = vParams.z;
    float effDpr = vParams.w;

    vec4 color = vec4(0.0);

    if (kind == 0u) {
        float d = sdRoundedBox(vLocalPos, vHalfSize, cornerMask, radiusPx);
        float outerCov = clamp(0.5 - d * effDpr, 0.0, 1.0);
        color = blendInnerStroke(vFill, vBorder, d, borderWidthPx, effDpr);
        color.a *= outerCov;
    } else if (kind == 1u || kind == 6u) {
        float d = sdRoundedBox(vLocalPos, vHalfSize, cornerMask, radiusPx);
        float outerCov = clamp(0.5 - d * effDpr, 0.0, 1.0);
        vec2 uv = vUv;
        if (kind == 6u) {
            /* The linear sampler returns a single texel unfiltered when sampled at its center. */
            vec2 texSize = vec2(uiTextureSize(texSlot));
            uv = (floor(uv * texSize) + 0.5) / texSize;
        }
        vec4 texel = sampleUiTexture(texSlot, uv);
        vec4 base = vec4(texel.rgb * vFill.rgb, texel.a * vFill.a);
        color = blendInnerStroke(base, vBorder, d, borderWidthPx, effDpr);
        color.a *= outerCov;
    } else if (kind == 2u) {
        vec4 sampleTex;
        if (texSlot == 0u) {
            bool useRgbaAtlas = (cornerMask == 1u || cornerMask == 2u);
            vec2 texSize = useRgbaAtlas
                ? vec2(textureSize(uGlyphAtlasRgba, 0))
                : vec2(textureSize(uGlyphAtlas, 0));
            vec2 uvMinF = vec2(float(vRawUv.x), float(vRawUv.y)) * (1.0 / 65535.0);
            vec2 uvMaxF = vec2(float(vRawUv.z), float(vRawUv.w)) * (1.0 / 65535.0);
            ivec2 texMin = ivec2(round(uvMinF * texSize));
            ivec2 texMax = max(ivec2(round(uvMaxF * texSize)), texMin + ivec2(1));
            vec2 texSpan = vec2(texMax - texMin);
            bool oneToOne = (vLinearIdentity != 0u) && (texSize.x > 0.0) && (texSize.y > 0.0) &&
                            abs(vGlyphPx.z - texSpan.x) < 0.25 && abs(vGlyphPx.w - texSpan.y) < 0.25;
            if (oneToOne) {
                ivec2 localPx = ivec2(floor(gl_FragCoord.xy - vGlyphPx.xy));
                ivec2 coord = clamp(texMin + localPx, texMin, texMax - ivec2(1));
                sampleTex = useRgbaAtlas
                    ? texelFetch(uGlyphAtlasRgba, coord, 0)
                    : texelFetch(uGlyphAtlas, coord, 0);
            } else {
                vec2 halfTexel = 0.5 / max(texSize, vec2(1.0));
                vec2 clampedUv = clamp(
                    vUv,
                    vec2(texMin) / max(texSize, vec2(1.0)) + halfTexel,
                    vec2(texMax) / max(texSize, vec2(1.0)) - halfTexel);
                sampleTex = useRgbaAtlas
                    ? textureLod(uGlyphAtlasRgba, clampedUv, 0.0)
                    : textureLod(uGlyphAtlas, clampedUv, 0.0);
            }
        } else {
            sampleTex = sampleUiTexture(texSlot, vUv);
        }

        if (cornerMask == 1u) {
            color = vec4(sampleTex.rgb, sampleTex.a * vFill.a);
        } else if (cornerMask == 2u) {
            vec3 covRgb = clamp(sampleTex.rgb, 0.0, 1.0);
            vec3 maskRgb = covRgb * vFill.a * clipAlpha;
            float maskA = max(max(maskRgb.r, maskRgb.g), maskRgb.b);
            if (maskA <= 0.001) {
                discard;
            }
            vec3 fgRgb = (uOutputSrgbEncode != 0u) ? srgbToLinear(vFill.rgb) : vFill.rgb;
#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
            outColor = vec4(fgRgb * maskRgb, dot(maskRgb, vec3(0.2126, 0.7152, 0.0722)));
            outMask = vec4(maskRgb, dot(maskRgb, vec3(0.2126, 0.7152, 0.0722)));
#else
            outColor = vec4(fgRgb, dot(maskRgb, vec3(0.2126, 0.7152, 0.0722)));
#endif
            return;
        } else {
            float cov = sampleTex.r;
            color = vec4(vFill.rgb, vFill.a * cov);
        }
    } else if (kind == 3u) {
        float blurSigma = max(borderWidthPx * 0.5, 0.5);
        float d = sdRoundedBox(vLocalPos, vHalfSize, cornerMask, radiusPx);
        float falloff = 0.5 * (1.0 - shadowErf(d / (blurSigma * 1.41421356)));
        color = vec4(vFill.rgb, vFill.a * clamp(falloff, 0.0, 1.0));
    } else if (kind == 4u) {
        float rad = radians(angleDeg);
        float cs = cos(rad);
        float sn = sin(rad);
        vec2 p = vec2(cs * vLocalPos.x + sn * vLocalPos.y,
                      -sn * vLocalPos.x + cs * vLocalPos.y);
        float arm = min(vHalfSize.x, vHalfSize.y) * 0.72;
        vec2 upper = vec2(-arm * 0.48, -arm * 0.88);
        vec2 tip = vec2(arm * 0.48, 0.0);
        vec2 lower = vec2(-arm * 0.48, arm * 0.88);
        float strokeHalf = max(borderWidthPx, 1.2) * 0.5;
        float d = min(sdSegment(p, upper, tip), sdSegment(p, tip, lower)) - strokeHalf;
        float cov = clamp(0.5 - d * effDpr, 0.0, 1.0);
        color = vec4(vFill.rgb, vFill.a * cov);
    } else if (kind == 5u) {
        float strokeWidth = max(borderWidthPx, 1.8);
        float ringRadius = max(min(vHalfSize.x, vHalfSize.y) - strokeWidth * 0.5, 1.0);
        float phase = float(uPush.frameTimeMs % 1000u) * 0.0062831853;
        float cs = cos(phase);
        float sn = sin(phase);
        vec2 p = vec2(cs * vLocalPos.x + sn * vLocalPos.y,
                      -sn * vLocalPos.x + cs * vLocalPos.y);
        p.x = abs(p.x);
        const vec2 arcSc = vec2(0.81915204, -0.57357644);
        float dRing = (arcSc.y * p.x > arcSc.x * p.y)
            ? length(p - arcSc * ringRadius)
            : abs(length(p) - ringRadius);
        float d = dRing - strokeWidth * 0.5;
        float cov = clamp(0.5 - d * effDpr, 0.0, 1.0);
        color = vec4(vFill.rgb, vFill.a * cov);
    }

    color.a *= clipAlpha;
    if (color.a <= 0.001) {
        discard;
    }
    if (uOutputSrgbEncode != 0u) {
        color.rgb = srgbToLinear(color.rgb);
    }
#if defined(DUAL_SRC_BLEND) && DUAL_SRC_BLEND != 0
    outColor = vec4(color.rgb * color.a, color.a);
    outMask = vec4(color.a);
#else
    outColor = color;
#endif
}
