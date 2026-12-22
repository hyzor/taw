#version 460
#extension GL_GOOGLE_include_directive : require

// Full-resolution ambient occlusion from ambient_occlusion.frag's half-resolution one: the average of the 4x4 texels
// around each pixel, which holds every direction of its pattern once, leaving out texels of other surfaces (their
// distance is off the pixel's own plane), so a block's shade doesn't bleed onto what is behind it.

#include "frame_data.glsl"

layout(push_constant, std430) uniform Push {
    FrameData frame;
    float radius;
    uint padding;
} pc;

layout(set = 0, binding = 0) uniform sampler2D scene_depth;
layout(set = 0, binding = 1) uniform sampler2D half_visibility; // r: visibility, g: view distance (0: sky)

layout(location = 0) out float out_visibility;

void main()
{
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const float depth = texelFetch(scene_depth, pixel, 0).r;
    if (depth <= 0.0) {
        out_visibility = 1.0;
        return;
    }
    const float near = pc.frame.projection[3][2];
    const float distance = near / depth;
    // Reverse-Z depth is linear across the screen on a plane, so its smaller one-sided differences give the plane.
    const ivec2 last = textureSize(scene_depth, 0) - 1;
    const float left = depth - texelFetch(scene_depth, max(pixel - ivec2(1, 0), ivec2(0)), 0).r;
    const float right = texelFetch(scene_depth, min(pixel + ivec2(1, 0), last), 0).r - depth;
    const float up = depth - texelFetch(scene_depth, max(pixel - ivec2(0, 1), ivec2(0)), 0).r;
    const float down = texelFetch(scene_depth, min(pixel + ivec2(0, 1), last), 0).r - depth;
    const vec2 slope = vec2(abs(left) < abs(right) ? left : right, abs(up) < abs(down) ? up : down);

    const ivec2 half_last = textureSize(half_visibility, 0) - 1;
    const ivec2 base = (pixel >> 1) - 1 - ((pixel + 1) & 1); // the 4x4 block centred nearest the pixel
    float sum = 0.0;
    float weights = 0.0;
    float nearest = 1.0;
    float nearest_error = 1e30;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const ivec2 texel = clamp(base + ivec2(x, y), ivec2(0), half_last);
            const vec2 s = texelFetch(half_visibility, texel, 0).rg;
            if (s.g <= 0.0) {
                continue;
            }
            const float expected = depth + dot(slope, vec2(texel * 2 - pixel));
            const float error = expected > 0.0 ? abs(near / expected - s.g) : 1e30;
            const float weight = 1.0 - smoothstep(0.01, 0.03, error / distance);
            sum += s.r * weight;
            weights += weight;
            if (error < nearest_error) {
                nearest_error = error;
                nearest = s.r;
            }
        }
    }
    // At an edge the plane can be off: the closest texel then, unless that is another surface (a strip so thin that the
    // half-resolution pass missed it).
    const float fallback = nearest_error < 0.1 * distance ? nearest : 1.0;
    out_visibility = weights > 0.01 ? sum / weights : fallback;
}
