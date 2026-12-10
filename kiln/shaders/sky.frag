#version 460
#extension GL_GOOGLE_include_directive : require

// Procedural sky: a vertical gradient by view direction plus a sun disk, in linear HDR. Drawn first in the
// scene pass with a fullscreen triangle. The view direction comes from the per-frame camera, so the sky moves
// with the camera (the check that camera data reaches the GPU).

#include "frame_data.glsl"
#include "sky.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(push_constant) uniform Push {
    FrameData frame;
} pc;

const float kSunCosRadius = 0.9995; // 1.8° radius: larger than the real sun, so it reads at low resolution
// frame.sun_color is the sun's irradiance (what lights surfaces); the disk is drawn this many times brighter so it
// reads as a light source and AgX compresses it, without the real (~10^4) ratio of a tiny, intense disk.
const float kSunDiskScale = 15.0;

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
    vec3 sky = sky_radiance(dir);

    const float sun = smoothstep(kSunCosRadius - 0.0002, kSunCosRadius, dot(dir, pc.frame.sun_direction.xyz));
    sky += sun * kSunDiskScale * pc.frame.sun_color.rgb;
    out_color = vec4(sky, 1.0);
}
