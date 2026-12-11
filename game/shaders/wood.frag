#version 460
#extension GL_GOOGLE_include_directive : require

// Procedural varnished wood (HANDBOOK G-006): growth rings around a per-plank grain axis, generated in object space,
// so the pattern stays fixed to the piece. Works per vertex, so one draw of a merged level mesh can hold many planks
// (Step 7):
//   - vertex color rgb (times the draw's color): the species' base albedo, linear;
//   - vertex color alpha: grain axis (bits 0-1: 0 = X, 1 = Y, 2 = Z) and a plank seed (bits 2-7), packed by
//     taw::wood_vertex_color() (game/src/wood.hpp);
//   - pc.params: x = per-draw seed (combined with the plank seed, so draws sharing a mesh differ), y = varnish
//     strength (0..1), z = varnish perceptual roughness.
// Rings: distance from the pith (an axis parallel to the grain, off-centre per plank, slightly tilted, distorted by
// noise), with a gradual early-wood to late-wood darkening and a sharp return; fine fibres along the grain and a few
// pores. Ring and fibre contrast fade out where they get finer than a pixel (fwidth), so distant planks don't shimmer.
// Lit by shade_surface() (Kiln's lighting.glsl) under a clear coat: the varnish.

#include "lighting.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec3 in_object_position;

layout(location = 0) out vec4 out_color;

// Feature sizes are scaled to the game's world, not to real wood: pieces are oversized (a 0.5 m wide plank, a 1 m
// cube for a marble), so real 2-6 mm rings would be finer than a pixel over most of a piece and fade to a flat color.
// Average ring spacing ~2.5 cm; per plank 0.75..1.25 of that.
const float kRingsPerMetre = 40.0;
// Fibres: frequency across and along the grain (per metre).
const float kFibreAcross = 140.0;
const float kFibreAlong = 3.0;

// lowbias32 (Wellons): a well-mixed 32-bit hash.
uint hash(uint x)
{
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

// 0..1 from a seed and a stream index.
float hash01(uint seed, uint stream)
{
    return float(hash(seed ^ (stream * 0x9e3779b9u)) >> 8u) * (1.0 / 16777216.0);
}

// Value noise in -1..1 with smooth (cubic) interpolation between hashed lattice values.
float value_noise(vec3 p)
{
    const ivec3 cell = ivec3(floor(p));
    const vec3 f = p - vec3(cell);
    const vec3 u = f * f * (3.0 - 2.0 * f);
    const uvec3 c = uvec3(cell);
    float corners[8];
    for (uint i = 0u; i < 8u; ++i) {
        const uvec3 o = uvec3(i & 1u, (i >> 1u) & 1u, (i >> 2u) & 1u);
        const uvec3 q = c + o;
        corners[i] = float(hash(q.x ^ hash(q.y ^ hash(q.z))) >> 8u) * (2.0 / 16777216.0) - 1.0;
    }
    const float x00 = mix(corners[0], corners[1], u.x);
    const float x10 = mix(corners[2], corners[3], u.x);
    const float x01 = mix(corners[4], corners[5], u.x);
    const float x11 = mix(corners[6], corners[7], u.x);
    return mix(mix(x00, x10, u.y), mix(x01, x11, u.y), u.z);
}

float fbm2(vec3 p)
{
    return value_noise(p) * 0.65 + value_noise(p * 2.03 + 11.7) * 0.35;
}

// Contrast left for a pattern whose phase changes by `rate` per pixel: 1 while features span several pixels, 0 once
// they are finer than about two pixels (then only their average color shows).
float pattern_contrast(float rate)
{
    return 1.0 - smoothstep(0.25, 0.6, rate);
}

void main()
{
    const uint packed = uint(round(clamp(in_color.a, 0.0, 1.0) * 255.0));
    const uint axis = min(packed & 3u, 2u);
    const uint seed = hash((packed >> 2u) * 0x2c1b3c6du ^ hash(uint(max(pc.params.x, 0.0))));

    // Plank space: `along` the grain axis, `across` it (the other two axes, right-handed order).
    const vec3 p = in_object_position;
    const float along = p[axis];
    vec2 across = vec2(p[(axis + 1u) % 3u], p[(axis + 2u) % 3u]);

    // The pith: off the board (0.12..0.45 m from its axis, so most boards are flat-sawn: long stripes on the faces,
    // arcs on the ends), and tilted a little, so the stripes on the faces turn into slow cathedral arches.
    const float angle = 6.2831853 * hash01(seed, 1u);
    const float distance = mix(0.12, 0.45, hash01(seed, 2u));
    const vec2 pith = distance * vec2(cos(angle), sin(angle));
    const vec2 tilt = (vec2(hash01(seed, 3u), hash01(seed, 4u)) - 0.5) * 0.04;
    across += along * tilt;
    // Gentle wobble of the rings, stretched along the grain.
    const vec3 noise_point = vec3(along * 0.5, across * 3.0) + vec3(hash01(seed, 5u) * 100.0);
    across += 0.03 * vec2(fbm2(noise_point), fbm2(noise_point + 37.1));

    const float frequency = kRingsPerMetre * mix(0.75, 1.25, hash01(seed, 6u));
    const float rings = length(across - pith) * frequency + 1.5 * fbm2(noise_point * 0.5);
    // Early wood darkens gradually into late wood, then the next year starts light again.
    const float t = fract(rings);
    const float late_sharp = smoothstep(0.5, 0.88, t) * (1.0 - smoothstep(0.9, 1.0, t));
    const float late = mix(0.3, late_sharp, pattern_contrast(fwidth(rings)));

    const vec3 species = in_color.rgb;
    const vec3 early_color = species * 1.08;
    const vec3 late_color = species * vec3(0.58, 0.5, 0.45);
    vec3 albedo = mix(early_color, late_color, late);

    // Fibres along the grain, and pores (small dark streaks), both faded out when finer than a pixel.
    const vec3 fibre_point = vec3(along * kFibreAlong, across * kFibreAcross);
    const float across_rate = length(fwidth(across)); // metres across the grain per pixel
    const float fibre_contrast = pattern_contrast(across_rate * kFibreAcross);
    albedo *= 1.0 + 0.09 * value_noise(fibre_point) * fibre_contrast;
    // Pores are 2.2x finer than the fibres across the grain, so they fade out sooner.
    const vec3 kPoreScale = vec3(6.0, 2.2, 2.2);
    const float pore_contrast = pattern_contrast(across_rate * kFibreAcross * kPoreScale.y);
    const float pore = smoothstep(0.55, 0.85, value_noise(fibre_point * kPoreScale + 71.3));
    albedo *= 1.0 - 0.3 * pore * pore_contrast;

    // No two planks alike: brightness and a slight warm/cool shift per plank.
    const float brightness = mix(0.86, 1.12, hash01(seed, 7u));
    const float warmth = (hash01(seed, 8u) - 0.5) * 0.1;
    albedo *= brightness * vec3(1.0 + warmth, 1.0, 1.0 - warmth);

    // Late wood is denser, so it takes a slightly smoother finish under the varnish.
    const Material material = Material(albedo, mix(0.62, 0.5, late), 0.0);
    const ClearCoat varnish = ClearCoat(clamp(pc.params.y, 0.0, 1.0), pc.params.z);
    out_color = vec4(shade_surface(material, varnish, in_world_position, normalize(in_world_normal)), 1.0);
}
