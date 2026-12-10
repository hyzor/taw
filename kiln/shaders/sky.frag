#version 460
#extension GL_GOOGLE_include_directive : require

// Procedural sky: a vertical gradient by view direction plus a sun disk, in linear HDR. Drawn first in the
// scene pass with a fullscreen triangle. The view direction comes from the per-frame camera, so the sky moves
// with the camera (the check that camera data reaches the GPU).

#include "frame_data.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(push_constant) uniform Push {
    FrameData frame;
} pc;

const vec3 kZenith = vec3(0.10, 0.25, 0.80);
const vec3 kHorizon = vec3(0.70, 0.80, 1.00);
const vec3 kGround = vec3(0.12, 0.10, 0.09);
const float kSunCosRadius = 0.9995; // 1.8° radius: larger than the real sun, so it reads at low resolution

// World-space direction through this pixel: unproject a point on the near plane (depth 1 in reverse-Z).
vec3 view_direction()
{
    const vec2 ndc = in_uv * 2.0 - 1.0;
    const vec4 near_point = pc.frame.inverse_view_projection * vec4(ndc, 1.0, 1.0);
    return normalize(near_point.xyz / near_point.w - pc.frame.camera_position.xyz);
}

void main()
{
    const vec3 dir = view_direction();
    const float up = dir.y;
    vec3 sky = up >= 0.0 ? mix(kHorizon, kZenith, sqrt(up)) : mix(kHorizon, kGround, sqrt(min(-up * 4.0, 1.0)));

    const float sun = smoothstep(kSunCosRadius - 0.0002, kSunCosRadius, dot(dir, pc.frame.sun_direction.xyz));
    sky += sun * pc.frame.sun_color.rgb;
    out_color = vec4(sky, 1.0);
}
