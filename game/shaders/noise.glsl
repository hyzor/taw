// Procedural noise shared by Taw's material shaders (wood, metal), on hash.glsl's integer hash.

#include "hash.glsl"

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

// Contrast left for a pattern whose phase changes by `rate` per pixel: 1 while features span several pixels, 0 once
// they are finer than about two pixels (then only their average color shows).
float pattern_contrast(float rate)
{
    return 1.0 - smoothstep(0.25, 0.6, rate);
}
