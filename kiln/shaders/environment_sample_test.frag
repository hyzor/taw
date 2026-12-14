#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test shader: the environment cube sampled along each pixel's view direction, as a fullscreen triangle. Checks
// that the cube's faces are oriented as the hardware samples them (sky.frag sampled the cube until 10.2h, G-041).

#include "frame_data.glsl"

layout(set = 0, binding = 0) uniform samplerCube environment_cube;

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(push_constant) uniform Push {
    FrameData frame;
} pc;

void main()
{
    const vec2 ndc = in_uv * 2.0 - 1.0;
    const vec4 near_point = pc.frame.inverse_view_projection * vec4(ndc, 1.0, 1.0);
    const vec3 dir = normalize(near_point.xyz / near_point.w - pc.frame.camera_position.xyz);
    // Level 0: an explicit level avoids derivative-based selection, which picks blurry mips in tiny test targets.
    out_color = vec4(textureLod(environment_cube, dir, 0.0).rgb, 1.0);
}
