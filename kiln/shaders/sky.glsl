// Procedural sky radiance (linear HDR), shared by the sky background (sky.frag) and as ambient light (lit.frag).
// Mirrored on the CPU by the self tests: keep the constants in sync with sky_reference() in self_test.cpp.

const vec3 kZenith = vec3(0.10, 0.25, 0.80);
const vec3 kHorizon = vec3(0.70, 0.80, 1.00);
const vec3 kGround = vec3(0.12, 0.10, 0.09);
// Angular radius of the sun disk: 1.8°, larger than the real sun so it reads at low resolution. The sky draws the
// disk this size, and lit surfaces use it as the narrowest sun highlight (brdf.glsl, min_alpha).
const float kSunCosRadius = 0.9995;
const float kSunSinRadius = 0.0316; // sqrt(1 - kSunCosRadius²)

// Sky radiance seen along unit direction `dir`, without the sun.
vec3 sky_radiance(vec3 dir)
{
    const float up = dir.y;
    return up >= 0.0 ? mix(kHorizon, kZenith, sqrt(up)) : mix(kHorizon, kGround, sqrt(min(-up * 4.0, 1.0)));
}
