#version 460
#extension GL_GOOGLE_include_directive : require

// Temporal anti-aliasing resolve (PLAN 10.2k, kiln/render/temporal_resolve.hpp): this frame's jittered HDR image
// blended with the previous resolved image (the history). The history is reprojected by camera motion only: each
// pixel's world point (from its depth, or its view direction for the sky) is projected with the previous frame's
// view-projection. The history sample is then clipped to the current 3×3 neighbourhood's mean ± its standard
// deviation (within its colour range), which rejects what the camera-only reprojection gets wrong (disocclusions, moving
// objects, the animated sky). The blend runs on colours compressed by c / (1 + max(c)) (Karis, "High Quality
// Temporal Supersampling", 2014): in linear HDR a bright highlight on a sub-pixel edge dominates the average and
// the edge stays jagged after tonemapping.

#include "frame_data.glsl"

layout(set = 0, binding = 0) uniform sampler2D current_color; // this frame's HDR image (texelFetch)
layout(set = 0, binding = 1) uniform sampler2D current_depth; // its depth, reverse-Z: 0 is the sky (texelFetch)
layout(set = 0, binding = 2) uniform sampler2D history;       // the previous resolved image (bilinear, clamped)

layout(location = 0) out vec4 out_color;

layout(push_constant) uniform Push {
    FrameData frame;
    float history_weight; // the history's share, 1 - 1/samples; 0: no valid history, output = this frame
} pc;

const float kClipSigma = 1.0; // the clip box's half-width in neighbourhood standard deviations

vec3 compress(vec3 c)
{
    return c / (1.0 + max(c.r, max(c.g, c.b)));
}

vec3 uncompress(vec3 c)
{
    // Floor at 1 / 65504: compress() maps the whole RGBA16F range (max 65504) above it, so nothing is clamped.
    return c / max(1.0 - max(c.r, max(c.g, c.b)), 1.0 / 65504.0);
}

void main()
{
    const ivec2 size = textureSize(current_color, 0);
    const ivec2 px = ivec2(gl_FragCoord.xy);
    const vec4 current = texelFetch(current_color, px, 0);
    if (pc.history_weight <= 0.0) {
        out_color = current;
        return;
    }

    // Where this pixel's point was in the previous frame. Reverse-Z with an infinite far plane: depth 0 (sky) is
    // a point at infinity, whose homogeneous w is 0, so the direction is projected instead of dividing by 0.
    const vec2 ndc = (gl_FragCoord.xy / vec2(size)) * 2.0 - 1.0;
    const float depth = texelFetch(current_depth, px, 0).r;
    vec4 world = pc.frame.inverse_view_projection * vec4(ndc, depth, 1.0);
    world = depth > 0.0 ? world / world.w : vec4(world.xyz, 0.0);
    const vec4 previous_clip = pc.frame.previous_view_projection * world;
    const vec2 previous_uv = (previous_clip.xy / previous_clip.w) * 0.5 + 0.5;
    // Off-screen, behind the previous camera, or nearer than its near plane (reverse-Z depth z / w above 1; the
    // sky's z is 0): the previous frame did not draw this point, nothing to accumulate.
    if (previous_clip.w <= 0.0 || previous_clip.z > previous_clip.w || any(lessThan(previous_uv, vec2(0.0))) ||
        any(greaterThan(previous_uv, vec2(1.0)))) {
        out_color = current;
        return;
    }

    // The current neighbourhood's range and spread (compressed colours).
    vec3 lo = vec3(1.0);
    vec3 hi = vec3(0.0);
    vec3 sum = vec3(0.0);
    vec3 sum_squares = vec3(0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const ivec2 p = clamp(px + ivec2(x, y), ivec2(0), size - 1);
            const vec3 c = compress(texelFetch(current_color, p, 0).rgb);
            lo = min(lo, c);
            hi = max(hi, c);
            sum += c;
            sum_squares += c * c;
        }
    }
    const vec3 mean = sum / 9.0;
    const vec3 sigma = sqrt(max(sum_squares / 9.0 - mean * mean, vec3(0.0)));

    // Variance clip (Salvi 2016): mean ± kClipSigma standard deviations, kept inside the neighbourhood's range.
    // Tighter than the range itself, so a glass marble whose colours resemble the wood behind it still rejects the
    // wood the camera-only reprojection fetches for it (PLAN 10.2k slice 2).
    // Each end clamped into [lo, hi]: on a flat patch rounding can put the mean just outside the range, and
    // clamp() is undefined for lo > hi.
    const vec3 box_lo = clamp(mean - kClipSigma * sigma, lo, hi);
    const vec3 box_hi = clamp(mean + kClipSigma * sigma, lo, hi);
    // Explicit LOD: implicit derivatives are undefined after the early returns above (non-uniform control flow).
    const vec3 previous = clamp(compress(textureLod(history, previous_uv, 0.0).rgb), box_lo, box_hi);
    const vec3 resolved = mix(compress(current.rgb), previous, pc.history_weight);
    out_color = vec4(uncompress(resolved), current.a);
}
