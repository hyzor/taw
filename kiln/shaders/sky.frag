#version 460
#extension GL_GOOGLE_include_directive : require

// Skybox: the visible sky (sky.glsl's gradient, the sun disk and sky_clouds.glsl's cloud sea) in linear HDR,
// computed analytically per pixel. Drawn first in the scene pass with a fullscreen triangle. The view direction comes
// from the per-frame camera, so the sky moves with the camera; FrameData.time drives the cloud drift. The environment cube (the lighting sky
// with the workshop panels) is deliberately not drawn here: it exists for reflections and ambient light (G-041).

#include "frame_data.glsl"
#include "sky.glsl"
#include "sky_clouds.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(push_constant) uniform Push {
    FrameData frame;
} pc;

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
    vec3 open_sky = sky_background_radiance(dir);
    const float sun = smoothstep(kSunCosRadius - 0.0002, kSunCosRadius, dot(dir, pc.frame.sun_direction.xyz));
    open_sky += sun * kSunDiskScale * pc.frame.sun_color.rgb;
    // The high clouds cover the gradient and the sun disk alike: inside the disk, this pixel's coverage is the
    // coverage toward the sun, so no separate sample is needed.
    out_color = vec4(visible_sky(dir, open_sky, pc.frame.sun_direction.xyz, pc.frame.time.x), 1.0);
}
