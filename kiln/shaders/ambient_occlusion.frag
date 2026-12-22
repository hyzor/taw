#version 460
#extension GL_GOOGLE_include_directive : require

// Screen-space ambient occlusion (PLAN 12.2): how much of the sky the surfaces around each point leave open, from the
// scene's depth alone. Ground-truth AO (Jimenez et al. 2016, "Practical Realtime Strategies for Accurate Indirect
// Occlusion"): in a few slices through the view direction, find the horizon either way, then integrate the cosine-weighted
// open arc between them exactly. Drawn at half resolution; ambient_occlusion_upsample.frag smooths it.
// Writes r: visibility (1 = open), g: distance along the view axis (0 = sky), which the upsample weighs by.

#include "frame_data.glsl"

layout(push_constant, std430) uniform Push {
    FrameData frame;
    float radius; // metres
    uint padding;
} pc;

layout(set = 0, binding = 0) uniform sampler2D scene_depth; // reverse-Z, infinite far plane

layout(location = 0) out vec2 out_visibility;

const float kPi = 3.14159265;
const int kSlices = 2;
const int kSteps = 6;           // per side of a slice
const float kMaxPixels = 160.0; // full-resolution pixels a radius may span: bounds the cost of a close-up
const float kFalloffStart = 0.4; // of the radius: an occluder's effect fades from here to the radius

// Distance along the view axis; 0 for the sky and outside the view, where nothing is known.
float view_distance(ivec2 texel)
{
    if (any(lessThan(texel, ivec2(0))) || any(greaterThanEqual(texel, textureSize(scene_depth, 0)))) {
        return 0.0;
    }
    const float depth = texelFetch(scene_depth, texel, 0).r;
    return depth > 0.0 ? pc.frame.projection[3][2] / depth : 0.0;
}

// View-space position (camera at 0, looking along -z) of a texel's centre at `distance` along the view axis.
vec3 view_position(ivec2 texel, float distance)
{
    const mat4 projection = pc.frame.projection;
    const vec2 ndc = (vec2(texel) + 0.5) / vec2(textureSize(scene_depth, 0)) * 2.0 - 1.0;
    return vec3((ndc + vec2(projection[2][0], projection[2][1])) / vec2(projection[0][0], projection[1][1]), -1.0) *
           distance;
}

// The surface's tangent along `step`, from the neighbour whose depth differs least, so edges don't bend the normal;
// 0 without a neighbour.
vec3 tangent(ivec2 texel, vec3 centre, ivec2 offset)
{
    const float before = view_distance(texel - offset);
    const float after = view_distance(texel + offset);
    if (before <= 0.0 && after <= 0.0) {
        return vec3(0.0);
    }
    const bool use_after = after > 0.0 && (before <= 0.0 || abs(after + centre.z) < abs(before + centre.z));
    return use_after ? view_position(texel + offset, after) - centre
                     : centre - view_position(texel - offset, before);
}

void main()
{
    const ivec2 texel = ivec2(gl_FragCoord.xy) * 2;
    const float distance = view_distance(texel);
    if (distance <= 0.0) {
        out_visibility = vec2(1.0, 0.0);
        return;
    }
    const vec3 position = view_position(texel, distance);
    const vec3 v = normalize(-position);
    const vec3 across = cross(tangent(texel, position, ivec2(1, 0)), tangent(texel, position, ivec2(0, 1)));
    const float across_length = length(across);
    if (across_length <= 0.0) {
        out_visibility = vec2(1.0, distance); // a lone pixel or line: no surface to take a normal from
        return;
    }
    const vec3 n = across * (dot(across, v) < 0.0 ? -1.0 : 1.0) / across_length;

    const vec2 pixels_per_metre =
        0.5 * vec2(textureSize(scene_depth, 0)) * vec2(pc.frame.projection[0][0], pc.frame.projection[1][1]) / distance;
    const float reach = min(pc.radius * abs(pixels_per_metre.y), kMaxPixels);
    if (reach < 2.0) {
        out_visibility = vec2(1.0, distance); // finer than the pixels it would sample
        return;
    }
    const float radius = reach / abs(pixels_per_metre.y);

    // Each texel of a 4x4 tile takes its own direction and step offset; the upsample averages whole tiles, so the pattern
    // cancels out. The sub-pixel jitter turns it from frame to frame (still without TAA), and TAA averages that too.
    const uvec2 tile = uvec2(gl_FragCoord.xy) & 3u;
    const float turn = fract(float(((tile.x + tile.y) & 3u) * 4u + (tile.x & 3u)) / 16.0 +
                             dot(pc.frame.jitter.xy, vec2(textureSize(scene_depth, 0))) * 0.618034);
    const float shift = fract(float((tile.y - tile.x) & 3u) * 0.25 + turn * 0.25 + 0.125);

    float visibility = 0.0;
    for (int slice = 0; slice < kSlices; ++slice) {
        const float phi = (float(slice) + turn) * kPi / float(kSlices);
        const vec2 omega = vec2(cos(phi), sin(phi));
        // The slice's plane holds v and this direction; the normal's part in it, and its angle from v.
        const vec3 along = vec3(omega, 0.0);
        const vec3 ortho = along - dot(along, v) * v;
        const vec3 axis = normalize(cross(ortho, v));
        const vec3 projected = n - axis * dot(n, axis);
        const float projected_length = length(projected);
        if (projected_length < 1e-4) {
            visibility += 1.0;
            continue;
        }
        const float cos_n = clamp(dot(projected, v) / projected_length, -1.0, 1.0);
        const float angle_n = (dot(ortho, projected) < 0.0 ? -1.0 : 1.0) * acos(cos_n);

        // The highest horizon each way, as a cosine from v: at least the surface's own.
        const vec2 lowest = vec2(cos(angle_n + 0.5 * kPi), cos(angle_n - 0.5 * kPi));
        vec2 horizon = lowest;
        const vec2 pixel_step = omega * pixels_per_metre / abs(pixels_per_metre.y); // view-space direction on screen
        for (int i = 0; i < kSteps; ++i) {
            const float t = (float(i) + shift) / float(kSteps);
            const vec2 offset = pixel_step * max(t * t * reach, float(i) + 1.0); // denser near the point
            for (int side = 0; side < 2; ++side) {
                const ivec2 s = texel + ivec2(round(side == 0 ? offset : -offset));
                const float d = view_distance(s);
                if (d <= 0.0) {
                    continue;
                }
                const vec3 delta = view_position(s, d) - position;
                const float far = length(delta);
                const float weight = 1.0 - smoothstep(kFalloffStart * radius, radius, far);
                const float cosine = mix(lowest[side], dot(delta, v) / max(far, 1e-5), weight);
                horizon[side] = max(horizon[side], cosine);
            }
        }
        const float h0 = acos(clamp(horizon.x, -1.0, 1.0));
        const float h1 = -acos(clamp(horizon.y, -1.0, 1.0));
        const float sin_n = sin(angle_n);
        visibility += projected_length * 0.25 *
                      ((cos_n + 2.0 * h0 * sin_n - cos(2.0 * h0 - angle_n)) +
                       (cos_n + 2.0 * h1 * sin_n - cos(2.0 * h1 - angle_n)));
    }
    out_visibility = vec2(clamp(visibility / float(kSlices), 0.0, 1.0), distance);
}
