#version 460
#extension GL_GOOGLE_include_directive : require

// Temporal anti-aliasing resolve (PLAN 10.2k, kiln/render/temporal_resolve.hpp): this frame's jittered HDR image
// blended with the previous resolved image (the history). Static pixels reproject the history by camera motion: each
// pixel's world point (from its depth, or its view direction for the sky) is projected with the previous frame's
// view-projection. Pixels showing a dynamic object reproject by that object's own motion, from the motion-vector
// image (slice 3, kiln/render/motion_vectors.hpp). The history sample is then clipped to the current 3×3
// neighbourhood's mean ± its standard deviation (within its colour range), which rejects what the reprojection
// still gets wrong (disocclusions it can't see, the animated sky, an object's rim). The blend runs on colours
// compressed by c / (1 + max(c)) (Karis, "High Quality Temporal Supersampling", 2014): in linear HDR a bright
// highlight on a sub-pixel edge dominates the average and the edge stays jagged after tonemapping.
//
// Motion-based rejection (slice 3), with the previous frame's motion image (its visible dynamic coverage):
//   (b) a static pixel whose history footprint held a dynamic object that itself moved (or whose motion was
//       unknown) was covered by it and now is not: the history is that object, rejected;
//   (c) a dynamic pixel whose history footprint held a *different* object (identity in alpha) is a surface just
//       revealed by it: rejected too. Identity, not motion, decides: a still foreground has no own motion.
// The footprint is the history fetch's 2×2 bilinear texels, shifted by the jitter difference (the previous motion
// image was rasterized with the previous frame's jitter).

#include "frame_data.glsl"

layout(set = 0, binding = 0) uniform sampler2D current_color; // this frame's HDR image (texelFetch)
layout(set = 0, binding = 1) uniform sampler2D current_depth; // its depth, reverse-Z: 0 is the sky (texelFetch)
layout(set = 0, binding = 2) uniform sampler2D history;       // the previous resolved image (bilinear, clamped)
layout(set = 0, binding = 3) uniform sampler2D motion;          // this frame's motion vectors (texelFetch)
layout(set = 0, binding = 4) uniform sampler2D previous_motion; // the previous frame's (textureGather, clamped)

layout(location = 0) out vec4 out_color;

layout(push_constant) uniform Push {
    FrameData frame;
    float history_weight; // the history's share, 1 - 1/samples; 0: no valid history, output = this frame
    uint flags;           // kMotionNow, kMotionBefore: which frames drew motion vectors (else that image isn't read)
} pc;

const float kClipSigma = 1.0; // the clip box's half-width in neighbourhood standard deviations
const uint kMotionNow = 1u;    // binding 3 holds this frame's motion vectors
const uint kMotionBefore = 2u; // binding 4 holds the previous frame's
// A previous dynamic texel counts as moved above this own motion (pixels per rendered frame). Below it, a still
// object's rim (rasterized with a different jitter each frame, shifted by parallax) never costs its neighbours
// their history; slower motion leaves a sub-pixel trail the clip handles. A slice-2 tuning value (0.5-1).
const float kMovingPixels = 0.75;

// A texel shows a dynamic object when its identity (alpha) is set: cleared texels are all 0. The b-channel sentinel
// for an invalid previous projection is kiln::kMotionInvalid = -2.
bool invalid_motion(float b)
{
    return b <= -1.5;
}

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

    const vec2 uv = gl_FragCoord.xy / vec2(size);
    vec4 own_motion = vec4(0.0); // no dynamic object
    if ((pc.flags & kMotionNow) != 0u) {
        own_motion = texelFetch(motion, px, 0);
    }
    const bool dynamic = own_motion.a > 0.5;
    vec2 previous_uv;
    if (dynamic) {
        // The object's previous position wasn't drawn (it came from behind the previous camera): no history.
        if (invalid_motion(own_motion.b)) {
            out_color = current;
            return;
        }
        previous_uv = uv - own_motion.rg / vec2(size);
    } else {
        // Where this pixel's point was in the previous frame. Reverse-Z with an infinite far plane: depth 0 (sky)
        // is a point at infinity, whose homogeneous w is 0, so the direction is projected instead of dividing by 0.
        const vec2 ndc = uv * 2.0 - 1.0;
        const float depth = texelFetch(current_depth, px, 0).r;
        vec4 world = pc.frame.inverse_view_projection * vec4(ndc, depth, 1.0);
        world = depth > 0.0 ? world / world.w : vec4(world.xyz, 0.0);
        const vec4 previous_clip = pc.frame.previous_view_projection * world;
        // Behind the previous camera, or nearer than its near plane (reverse-Z depth z / w above 1; the sky's z
        // is 0): the previous frame did not draw this point, nothing to accumulate.
        if (previous_clip.w <= 0.0 || previous_clip.z > previous_clip.w) {
            out_color = current;
            return;
        }
        previous_uv = (previous_clip.xy / previous_clip.w) * 0.5 + 0.5;
    }
    if (any(lessThan(previous_uv, vec2(0.0))) || any(greaterThan(previous_uv, vec2(1.0)))) {
        out_color = current; // off-screen in the previous frame
        return;
    }
    if ((pc.flags & kMotionBefore) != 0u) {
        // The previous motion image at the history fetch's texels: it was rasterized with the previous jitter,
        // the history is addressed with this frame's (FrameData::previous_view_projection), hence the shift.
        const vec2 lookup = previous_uv + (pc.frame.jitter.zw - pc.frame.jitter.xy) * 0.5;
        // The texels a bilinear fetch at `lookup` weights, in textureGather's order (i0j1, i1j1, i1j0, i0j0):
        // a texel with (almost) no weight, e.g. the right and lower neighbours at an exact texel centre, can't
        // leak into the history and must not reject it (below the 8-bit sub-texel precision GPUs filter with).
        const vec2 f = fract(lookup * vec2(size) - 0.5);
        const vec4 weights = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
        const bvec4 weighted = greaterThanEqual(weights, vec4(1.0 / 256.0));
        bool reject = false;
        if (dynamic) {
            // (c) another object's previous texels: this surface was behind it.
            const vec4 identities = textureGather(previous_motion, lookup, 3);
            for (int i = 0; i < 4; ++i) {
                reject = reject || (weighted[i] && identities[i] > 0.5 && abs(identities[i] - own_motion.a) > 0.5);
            }
        } else {
            // (b) a moving (or unknown-motion) object's previous texels: it covered this pixel and moved away.
            const vec4 moved = textureGather(previous_motion, lookup, 2);
            for (int i = 0; i < 4; ++i) {
                reject = reject || (weighted[i] && (invalid_motion(moved[i]) || moved[i] > kMovingPixels));
            }
        }
        if (reject) {
            out_color = current;
            return;
        }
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
