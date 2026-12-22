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

// Contrast left for a noise pattern whose point moves by `rate` cells per pixel along the footprint's major axis:
// 1 while features span several pixels, 0 once they are finer than about three pixels. This is for fibre/pore
// speckle and metal tool marks: at follow-camera distances and beyond they are sub-pixel noise, and any residual
// contrast shimmers — so they fade out fully (by ~3 m). The wood rings are different (visible lines that must
// persist): wood.frag averages their profile over the footprint extent along the ring normal instead — the
// procedural equivalent of mip/anisotropic filtering a texture — so they compress into averaged bands rather
// than fading a point sample to nothing or crawling.
float pattern_contrast(float rate)
{
    return 1.0 - smoothstep(0.08, 0.35, rate);
}

// value_noise() averaged along a pixel's footprint, whose sides move the pattern's point by `dx` and `dy`: up to four taps along
// the longer side, as anisotropic filtering does for a texture. Seen at a low angle a footprint is long and thin, so
// this keeps the detail across its short side where one tap would have to fade out for its long one.
const int kNoiseTaps = 4;
float filtered_noise(vec3 p, vec3 dx, vec3 dy)
{
    const bool x_longer = dot(dx, dx) > dot(dy, dy);
    const vec3 longer = x_longer ? dx : dy;
    const float contrast =
        pattern_contrast(max(length(x_longer ? dy : dx), length(longer) / float(kNoiseTaps)));
    if (contrast <= 0.0) {
        return 0.0;
    }
    // As many taps as keep them within the step a single one shows at full contrast (pattern_contrast()): one up close.
    const int taps = clamp(int(ceil(length(longer) / 0.08)), 1, kNoiseTaps);
    float sum = 0.0;
    for (int i = 0; i < taps; ++i) {
        sum += value_noise(p + longer * ((float(i) + 0.5) / float(taps) - 0.5));
    }
    return sum / float(taps) * contrast;
}

// The largest singular value of a 3D pattern point's 3x2 Jacobian (columns `dx` and `dy`), from the
// larger eigenvalue of its 2x2 Gram matrix. This is the rate at which the sampled noise itself moves per pixel
// along the footprint's major axis — at grazing angles that axis runs along the surface, so a pattern that is
// stretched along the grain still aliases row-to-row even when its across-grain rate is small.
float footprint_major3(vec3 dx, vec3 dy)
{
    const float g00 = dot(dx, dx);
    const float g11 = dot(dy, dy);
    const float g01 = dot(dx, dy);
    const float disc = sqrt(max((g00 - g11) * (g00 - g11) + 4.0 * g01 * g01, 0.0));
    return sqrt(0.5 * (g00 + g11 + disc));
}
