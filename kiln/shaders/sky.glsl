// Procedural sky radiance (linear HDR). Two skies have their own gradient (G-041):
// - sky_radiance(): the lighting sky, with a dark ground below the horizon, baked into the environment cube
//   (environment.glsl, with the workshop panels) for image-based light and reflection fallbacks.
// - sky_background_radiance(): the visible sky's open gradient above the horizon (sky.frag); sky_clouds.glsl adds
//   the clouds above and the cloud deck that fills the view below the horizon.
// Mirrored on the CPU by the self tests: keep the constants in sync with sky_reference() and
// sky_background_reference() in src/render/tests/sky.cpp.

const vec3 kZenith = vec3(0.10, 0.25, 0.80);
const vec3 kHorizon = vec3(0.70, 0.80, 1.00);
// The visible sky's: a deeper, more saturated blue than the lighting sky, whose colours set the ambient light.
const vec3 kVisibleZenith = vec3(0.015, 0.10, 0.62);
const vec3 kVisibleHorizon = vec3(0.30, 0.62, 1.30);
const vec3 kGround = vec3(0.12, 0.10, 0.09);
// Angular radius of the sun disk: 1.8°, larger than the real sun so it reads at low resolution. The sky draws the
// disk this size, and lit surfaces use it as the narrowest sun highlight (brdf.glsl, min_alpha).
const float kSunCosRadius = 0.9995;
const float kSunSinRadius = 0.0316; // sqrt(1 - kSunCosRadius²)

// Lighting sky radiance along unit direction `dir`, without the sun.
vec3 sky_radiance(vec3 dir)
{
    const float up = dir.y;
    return up >= 0.0 ? mix(kHorizon, kZenith, sqrt(up)) : mix(kHorizon, kGround, sqrt(min(-up * 4.0, 1.0)));
}

// Visible open-sky gradient along unit direction `dir`, without the sun or clouds. Only used above the horizon (the
// cloud deck covers everything below); clamped there to the horizon colour so it stays defined.
vec3 sky_background_radiance(vec3 dir)
{
    return mix(kVisibleHorizon, kVisibleZenith, sqrt(max(dir.y, 0.0)));
}
