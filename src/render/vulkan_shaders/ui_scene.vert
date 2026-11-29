#version 450

/* Instanced vertex shader for wui_tk_scene. Each wui_tk_instance expands from
 * 4 triangle-strip vertices without vertex buffers, evaluates GPU transitions
 * from uPush.frameTimeMs, and applies the 2D affine group transform. */

struct UiInstanceGpu {
    vec4 rect;
    vec2 delta;
    uvec2 uvPacked;
    uvec4 colors;
    uvec4 meta;
};

struct WuiTkTransformGpu {
    vec4 mat;   /* xx, xy, yx, yy */
    vec4 extra; /* dx, dy, opacity, minScale */
};

layout(std430, set = 0, binding = 0) readonly buffer InstanceBuffer {
    UiInstanceGpu instances[];
};

layout(std430, set = 0, binding = 1) readonly buffer TransformBuffer {
    WuiTkTransformGpu transforms[];
};

layout(push_constant) uniform PushConstants {
    float invViewportWidth;
    float invViewportHeight;
    float devicePixelRatio;
    uint frameTimeMs;
} uPush;

layout(location = 0) out vec2 vWorldPos;
layout(location = 1) out vec2 vLocalPos;
layout(location = 2) out vec2 vUv;
layout(location = 3) flat out vec2 vHalfSize;
layout(location = 4) flat out vec4 vFill;
layout(location = 5) flat out vec4 vBorder;
layout(location = 6) flat out vec4 vParams;
layout(location = 7) flat out uvec4 vFlags;
layout(location = 8) flat out uvec4 vRawUv;
layout(location = 9) flat out vec4 vGlyphPx;
layout(location = 10) flat out uint vLinearIdentity;

float evaluateEasing(uint easing, float t) {
    if (easing == 1u) {
        float inv = 1.0 - t;
        return 1.0 - inv * inv * inv;
    }
    if (easing == 2u) {
        if (t < 0.5) {
            return 4.0 * t * t * t;
        }
        float inv = -2.0 * t + 2.0;
        return 1.0 - 0.5 * inv * inv * inv;
    }
    if (easing == 3u) {
        const float omega = 8.0;
        const float norm = 1.0 / (1.0 - (1.0 + omega) * exp(-omega));
        return (1.0 - (1.0 + omega * t) * exp(-omega * t)) * norm;
    }
    if (easing == 4u) {
        const float decay = 6.0;
        const float freq = 7.5;
        const float ratio = decay / freq;
        const float tailAtOne = exp(-decay) * (cos(freq) + ratio * sin(freq));
        float osc = 1.0 - exp(-decay * t) * (cos(freq * t) + ratio * sin(freq * t));
        return osc + t * tailAtOne;
    }
    return t;
}

void main() {
    UiInstanceGpu inst = instances[gl_InstanceIndex];

    uint uvMinX = inst.uvPacked.x & 0xFFFFu;
    uint uvMinY = (inst.uvPacked.x >> 16u) & 0xFFFFu;
    uint uvMaxX = inst.uvPacked.y & 0xFFFFu;
    uint uvMaxY = (inst.uvPacked.y >> 16u) & 0xFFFFu;

    uint animStartMs = inst.meta.x;
    uint animDurationMs = inst.meta.y & 0xFFFFu;
    uint radiusQ4 = (inst.meta.y >> 16u) & 0xFFFFu;

    uint borderWidthQ4 = inst.meta.z & 0xFFFFu;
    int angleFromDeg2 = bitfieldExtract(int(inst.meta.z), 16, 8);
    int angleToDeg2 = bitfieldExtract(int(inst.meta.z), 24, 8);

    uint transformSlot = inst.meta.w & 0xFFu;
    uint clipSlot = (inst.meta.w >> 8u) & 0xFFu;
    uint kindAndCorners = (inst.meta.w >> 16u) & 0xFFu;
    uint easingAndTex = (inst.meta.w >> 24u) & 0xFFu;

    uint kind = kindAndCorners & 0x0Fu;
    uint cornerMask = (kindAndCorners >> 4u) & 0x0Fu;
    uint easing = easingAndTex & 0x07u;
    uint texSlot = (easingAndTex >> 3u) & 0x1Fu;

    float t = 1.0;
    if (animDurationMs > 0u) {
        int elapsed = int(uPush.frameTimeMs - animStartMs);
        t = clamp(float(max(elapsed, 0)) / float(animDurationMs), 0.0, 1.0);
    }
    float eased = evaluateEasing(easing, t);
    float colorT = clamp(eased, 0.0, 1.0);

    vec4 fill = mix(unpackUnorm4x8(inst.colors.x), unpackUnorm4x8(inst.colors.y), colorT);
    vec4 border = mix(unpackUnorm4x8(inst.colors.z), unpackUnorm4x8(inst.colors.w), colorT);
    float angleDeg = mix(float(angleFromDeg2) * 2.0, float(angleToDeg2) * 2.0, eased);
    vec2 animOffset = inst.delta * (1.0 - eased);

    float radiusPx = float(radiusQ4) * (1.0 / 16.0);
    float borderWidthPx = float(borderWidthQ4) * (1.0 / 16.0);

    vec2 boxPos = inst.rect.xy + animOffset;
    vec2 boxSize = max(inst.rect.zw, vec2(0.0));
    vec2 halfSize = boxSize * 0.5;
    vec2 center = boxPos + halfSize;

    float pad = 0.0;
    if (kind == 3u) {
        pad = max(borderWidthPx, 1.0) * 2.5;
    } else if (kind == 0u || kind == 4u || kind == 5u || kind == 6u) {
        pad = 1.0;
    }

    vec2 corner = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
    vec2 localPos = (corner * 2.0 - 1.0) * (halfSize + vec2(pad));
    vec2 worldOffset = localPos;
    if (kind == 0u && abs(angleDeg) > 0.01) {
        float rad = radians(angleDeg);
        float cs = cos(rad);
        float sn = sin(rad);
        worldOffset = vec2(cs * localPos.x - sn * localPos.y,
                           sn * localPos.x + cs * localPos.y);
    }
    vec2 preTransformPos = center + worldOffset;

    WuiTkTransformGpu tf = transforms[transformSlot];
    float maxMat = max(max(abs(tf.mat.x), abs(tf.mat.y)), max(abs(tf.mat.z), abs(tf.mat.w)));
    bool linearIdentity = (maxMat < 1e-4) && (abs(angleDeg) <= 0.01);

    float dpr = max(uPush.devicePixelRatio, 0.5);
    vec2 worldPos;
    vec4 glyphPx = vec4(0.0);
    if (kind == 2u && linearIdentity) {
        vec2 originWorld = boxPos + tf.extra.xy;
        vec2 originPx = floor(originWorld * dpr + vec2(0.5));
        vec2 snappedOrigin = originPx / dpr;
        worldPos = snappedOrigin + corner * boxSize;
        glyphPx = vec4(originPx, boxSize * dpr);
    } else {
        worldPos = preTransformPos +
                   vec2(dot(tf.mat.xy, preTransformPos), dot(tf.mat.zw, preTransformPos)) +
                   tf.extra.xy;
    }

    fill.a *= tf.extra.z;
    border.a *= tf.extra.z;

    vec2 uvMin = vec2(float(uvMinX), float(uvMinY)) * (1.0 / 65535.0);
    vec2 uvMax = vec2(float(uvMaxX), float(uvMaxY)) * (1.0 / 65535.0);
    vec2 normPos = (boxSize.x > 1e-5 && boxSize.y > 1e-5)
        ? ((localPos + halfSize) / boxSize)
        : corner;

    float minScale = max(tf.extra.w, 0.001);
    float effDpr = dpr * minScale;

    vWorldPos = worldPos;
    vLocalPos = localPos;
    vUv = mix(uvMin, uvMax, normPos);
    vHalfSize = halfSize;
    vFill = fill;
    vBorder = border;
    vParams = vec4(radiusPx, borderWidthPx, angleDeg, effDpr);
    vFlags = uvec4(kind, cornerMask, texSlot, clipSlot);
    vRawUv = uvec4(uvMinX, uvMinY, uvMaxX, uvMaxY);
    vGlyphPx = glyphPx;
    vLinearIdentity = linearIdentity ? 1u : 0u;

    float ndcX = worldPos.x * 2.0 * uPush.invViewportWidth - 1.0;
    float ndcY = worldPos.y * 2.0 * uPush.invViewportHeight - 1.0;
    gl_Position = vec4(ndcX, ndcY, 0.0, 1.0);
}
