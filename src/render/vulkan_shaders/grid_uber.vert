#version 450

/*
 * Unified vertex shader for the Vulkan cell-grid and pixel-space UI ubershader.
 * Expands each 64-byte instance quad into NDC and precomputes shape bounds once
 * per vertex.
 */

layout(push_constant) uniform PushConstants {
    vec2 inv_viewport_size;
    uint channel;
    uint rclip_count;
    vec4 rclip0_rect;
    vec4 rclip0_radii;
    vec4 rclip1_rect;
    vec4 rclip1_radii;
} push;

layout(location = 0) in vec4 in_rect;
layout(location = 1) in vec4 in_params;
layout(location = 2) in vec4 in_color;
layout(location = 3) in uvec4 in_meta;

layout(location = 0) out vec2 out_uv;
layout(location = 1) flat out vec4 out_geom;
layout(location = 2) flat out vec4 out_color;
layout(location = 3) flat out uvec4 out_meta;
layout(location = 4) out vec2 out_local;
layout(location = 5) flat out vec2 out_size;
layout(location = 6) out vec2 out_pos;

#define MODE_IMAGE            3u
#define MODE_IMAGE_LINEAR     5u
#define MODE_SHAPE_RRECT      6u
#define MODE_SHAPE_CIRCLE     7u
#define MODE_SHAPE_SHADOW     8u
#define MODE_GPU_IMAGE        10u
#define MODE_GPU_IMAGE_LINEAR 11u
#define MODE_LINE             12u
#define MODE_TRIANGLE         13u
#define MODE_LINEAR_GRAD      14u
#define MODE_RADIAL_GRAD      15u

void main()
{
    uint mode = in_meta.x;
    vec2 corner = vec2(float((0x16u >> gl_VertexIndex) & 1u),
                       float((0x34u >> gl_VertexIndex) & 1u));
    vec2 pos;
    if (mode == MODE_TRIANGLE) {
        if (gl_VertexIndex == 0) {
            pos = in_rect.xy;
        } else if (gl_VertexIndex == 1) {
            pos = in_rect.zw;
        } else if (gl_VertexIndex == 2) {
            pos = in_params.xy;
        } else {
            /* Degenerate second triangle produces zero fragments. */
            pos = in_rect.xy;
        }
    } else {
        pos = in_rect.xy + corner * in_rect.zw;
    }
    gl_Position = vec4(pos * push.inv_viewport_size - vec2(1.0), 0.0, 1.0);

    out_local = vec2(0.0);
    out_size = vec2(0.0);
    out_pos = pos;
    if (mode == MODE_SHAPE_RRECT) {
        /* Corner center bounds stay constant across the entire quad.
         * Passing pixel coordinates in out_uv lets the fragment shader avoid gl_FragCoord,
         * preventing RDNA4 from enabling SPI_PS_INPUT_ENA position inputs on solid fills. */
        float r = in_params.x;
        vec2 first = in_rect.xy + vec2(r);
        vec2 last = in_rect.xy + in_rect.zw - vec2(r + 1.0);
        out_geom = vec4(min(first, last), max(first, last));
        out_uv = pos;
        out_local = corner * in_rect.zw;
        out_size = in_rect.zw;
    } else if (mode == MODE_SHAPE_CIRCLE) {
        float r = in_params.x;
        out_geom = vec4(in_rect.xy + vec2(r - 0.5), r, 0.0);
        out_uv = pos;
    } else if (mode == MODE_SHAPE_SHADOW) {
        out_geom = in_rect;
        out_uv = pos;
    } else if (mode == MODE_LINE || mode == MODE_LINEAR_GRAD || mode == MODE_RADIAL_GRAD) {
        out_geom = in_params;
        out_uv = pos;
    } else if (mode == MODE_GPU_IMAGE || mode == MODE_GPU_IMAGE_LINEAR ||
               mode == MODE_IMAGE || mode == MODE_IMAGE_LINEAR) {
        out_geom = in_params;
        out_uv = mix(in_params.xy, in_params.zw, corner);
        out_local = corner * in_rect.zw;
        out_size = in_rect.zw;
    } else {
        out_geom = in_params;
        out_uv = mix(in_params.xy, in_params.zw, corner);
    }

    out_color = in_color;
    out_meta = uvec4(mode, in_meta.y, in_meta.z, floatBitsToUint(in_params.x));
}
