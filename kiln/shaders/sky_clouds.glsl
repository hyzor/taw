// Clouds of the visible sky (PLAN 10.2h, G-042): the viewer is up among the clouds. A cloud deck fills the view below
// the horizon, a thin layer of scattered clouds drifts overhead, and both merge into a bright haze band at the horizon.
// Drawn by sky.frag only: kept out of sky.glsl so the lit shaders that include sky.glsl don't compile noise they never
// use. Mirrored on the CPU by the sky_*_reference() functions in src/render/tests/sky.cpp: keep the constants in sync.
//
// Each layer is a plane at a fixed distance along y (deck below, high layer above), at infinity like the gradient:
// a pixel's direction is projected onto its plane, so cloud cells shrink toward the horizon (the perspective that
// reads as "above a layer") and never move with the camera's position, only with time. The deck's clouds also stand up
// from their plane: a short march through their height field makes them pile up and hide each other. With distance a
// layer's detail fades into the haze; the noise isn't evaluated once it would be invisible, so the horizon band costs
// no noise.

#include "lattice_noise.glsl"

const vec2 kCloudWind = vec2(0.012, 0.005);   // layer units per second (each plane is 1 unit from the viewer)
const vec2 kCloudEvolve = vec2(-0.012, 0.02); // the puffs' drift over their cloud, noise units per second: shapes change
// Each octave is turned (by about 37 degrees, scaled by 2) against the one before, and the deck's clouds are bent by a
// slow noise, so the lattice's axes don't show as rows of alike clouds.
const mat2 kCloudOctave = mat2(1.6, 1.2, -1.2, 1.6);
const float kDeckWarp = 0.9;       // how far, in base noise cells
const float kDeckWarpScale = 0.55; // the bending noise's frequency over the base's
const float kCloudMinDetail = 0.004;          // below this a layer is pure haze: skip the noise
const vec3 kCloudHaze = vec3(0.62, 0.90, 1.40); // the horizon band: distant cloud tops seen edge-on

// Shape: two smooth octaves place the clouds, and billowed noise (|2n - 1|: round bumps with sharp creases between
// them) breaks them into cauliflower puffs. The puffs are the finest detail, so they fade out with distance before they
// get smaller than a few pixels. Relief: the density a step towards the sun is compared with the density here, so sides
// facing the sun are lit and the far sides fall into shadow.
const int kCloudPuffOctaves = 3;
const float kCloudPuffScale = 3.1;    // first puff octave's frequency over the base's
const float kCloudPuffMean = 0.3;     // about the mean of |2n - 1|: puffs neither grow nor shrink clouds
const float kCloudPuffStrength = 0.40;
const float kCloudPuffMax = 0.7;      // most the puffs can add, over their strength: 0.55 (1 + 1/2 + 1/4) (1 - mean)
const float kCloudPuffFade = 3.0;     // distance (layer units) over which the puffs fade out, 1/e at its square
const float kCloudPuffMinimum = 0.01; // below this strength the puffs are skipped
const float kCloudSunStep = 0.13;     // step towards the sun, in base noise cells
const float kCloudRelief = 2.2;       // light gained per density lost over that step
const float kCloudLight = 0.56;       // light on a level top

// Deck below the viewer: broken cloud, sunlit tops, gaps into deep blue haze.
const float kDeckScale = 1.7;       // lattice cells per layer unit
const float kDeckFade = 6.0;        // distance (layer units) over which detail fades into the haze, 1/e
const float kDeckLevel = 0.60;      // density at which a cloud starts to rise from the plane
const float kDeckDepth = 0.36;      // density above that at which it reaches the full height
const float kDeckHeight = 0.14;     // full height over the plane, in layer units
const int kDeckSteps = 8;           // march steps from the full height down to the plane: coarser ones show as stacked outlines
const int kDeckMarchOctaves = 2;    // puff octaves the march sees: the detail of the clouds' outlines
const float kDeckSoftness = 0.34;   // edges blend over this share of the full height
const vec3 kDeckGap = vec3(0.025, 0.14, 0.62);
const vec3 kDeckShadow = vec3(0.46, 0.66, 1.12);
const vec3 kDeckLit = vec3(2.30, 2.32, 2.40);

// Scattered clouds above, seen from below: thin edges sunlit, thick cores in their own shadow.
const float kHighScale = 1.0;
const float kHighFade = 4.0;
const float kHighCoverageLow = 0.55;
const float kHighCoverageHigh = 0.66;
const float kHighCoreWidth = 0.3;
const vec3 kHighShadow = vec3(0.48, 0.66, 1.10);
const vec3 kHighLit = vec3(3.00, 2.95, 2.90);

const float kHazeHeight = 0.03; // |dir.y| over which the horizon haze band fades, 1/e

// The smooth octaves of a cloud layer's density at noise point `p`.
float cloud_base(vec2 p)
{
    return (2.0 * lattice_noise2(p) + lattice_noise2(kCloudOctave * p + vec2(17.3, 11.1))) / 3.0;
}

// The puffs' share of the density at noise point `p`, with `octaves` octaves of `puff_strength`.
float cloud_puff_density(vec2 p, float puff_strength, int octaves, float time)
{
    float puffs = 0.0;
    if (puff_strength > kCloudPuffMinimum) {
        float weight = 0.55;
        vec2 q = kCloudOctave * p * (0.5 * kCloudPuffScale) + vec2(5.2, 8.7) + kCloudEvolve * time;
        for (int o = 0; o < octaves; ++o) {
            puffs += weight * (abs(2.0 * lattice_noise2(q) - 1.0) - kCloudPuffMean);
            q = kCloudOctave * q + vec2(17.3, 11.1);
            weight *= 0.5;
        }
    }
    return puff_strength * puffs;
}

float cloud_density(vec2 p, float puff_strength, int octaves, float time)
{
    return cloud_base(p) + cloud_puff_density(p, puff_strength, octaves, time);
}

// Puff strength at `distance` layer units along the ray.
float cloud_puffs(float distance)
{
    const float fade = distance / kCloudPuffFade;
    return kCloudPuffStrength * exp(-fade * fade);
}

// Sunlight on a cloud at noise point `p` with the given `density`: 0 (shadow side) to 1 (facing the sun).
float cloud_light(vec2 p, float density, float puffs, vec2 sun_xz, float time)
{
    const float toward_sun = cloud_density(p + kCloudSunStep * sun_xz, puffs, kCloudPuffOctaves, time);
    return clamp(kCloudLight + kCloudRelief * (density - toward_sun), 0.0, 1.0);
}

// The deck along a ray that meets its plane at `plane`, `distance` layer units away: marched from the clouds' full
// height down to the plane, against the height of the clouds below it (their density past kDeckLevel).
vec3 cloud_deck(vec2 plane, float distance, vec2 sun_xz, float time)
{
    const float puffs = cloud_puffs(distance);
    // The bend is taken once per ray, at the plane: it varies little over the march.
    const vec2 bend_point = (plane + kCloudWind * time) * kDeckScale * kDeckWarpScale;
    const vec2 bend = vec2(lattice_noise2(bend_point + vec2(3.7, 41.9)), lattice_noise2(bend_point + vec2(29.3, 7.1)));
    const vec2 drift = kCloudWind * time + (bend - 0.5) * (kDeckWarp / kDeckScale);
    float height = 1.0;    // the ray's, as a share of the full height
    float previous = -1.0; // the clouds' height over the ray's, one step before
    float nearest = -1.0;  // its largest value: how close the ray came to a cloud
    for (int i = 0; i <= kDeckSteps; ++i) {
        const float ray = 1.0 - float(i) / float(kDeckSteps);
        const vec2 p = (plane * (1.0 - kDeckHeight * ray) + drift) * kDeckScale;
        // Most steps pass well over the clouds: where even the highest puff couldn't reach the ray, skip their noise.
        float density = cloud_base(p) + kCloudPuffMax * puffs;
        if ((density - kDeckLevel) / kDeckDepth - ray > -kDeckSoftness) {
            density += cloud_puff_density(p, puffs, kDeckMarchOctaves, time) - kCloudPuffMax * puffs;
        }
        const float over = (density - kDeckLevel) / kDeckDepth - ray;
        if (over > nearest) {
            nearest = over;
            height = ray;
        }
        if (over >= 0.0) {
            if (i > 0) { // between the two steps, where the ray crossed the surface
                height = ray + over / (over - previous) / float(kDeckSteps);
            }
            break;
        }
        previous = over;
    }
    const float coverage = smoothstep(-kDeckSoftness, 0.0, nearest);
    if (coverage <= 0.0) {
        return kDeckGap;
    }
    const vec2 p = (plane * (1.0 - kDeckHeight * height) + drift) * kDeckScale;
    const float density = cloud_density(p, puffs, kCloudPuffOctaves, time);
    const float light = cloud_light(p, density, puffs, sun_xz, time) * (0.6 + 0.4 * height); // low parts see less sky
    return mix(kDeckGap, mix(kDeckShadow, kDeckLit, light), coverage);
}

// The visible sky along unit direction `dir`: `open_sky` (gradient plus sun, used above the horizon) under the high
// clouds, the cloud deck below, and the horizon haze between them, lit from `sun_dir` (unit, towards the sun).
// Continuous across the horizon: both sides reach kCloudHaze there.
vec3 visible_sky(vec3 dir, vec3 open_sky, vec3 sun_dir, float time)
{
    vec3 radiance;
    if (dir.y > 0.0) {
        const float distance = 1.0 / dir.y;
        const float detail = exp(-distance / kHighFade);
        radiance = open_sky;
        if (detail > kCloudMinDetail) {
            const vec2 p = (dir.xz * distance + kCloudWind * time) * kHighScale;
            const float puffs = cloud_puffs(distance);
            const float density = cloud_density(p, puffs, kCloudPuffOctaves, time);
            const float coverage = smoothstep(kHighCoverageLow, kHighCoverageHigh, density) * detail;
            if (coverage > 0.0) {
                const float core = smoothstep(kHighCoverageHigh, kHighCoverageHigh + kHighCoreWidth, density);
                const float light = cloud_light(p, density, puffs, sun_dir.xz, time) * (1.0 - 0.6 * core);
                radiance = mix(open_sky, mix(kHighShadow, kHighLit, light), coverage);
            }
        }
    } else {
        const float distance = 1.0 / max(-dir.y, 1e-6);
        const float detail = exp(-distance / kDeckFade);
        radiance = kCloudHaze;
        if (detail > kCloudMinDetail) {
            radiance = mix(kCloudHaze, cloud_deck(dir.xz * distance, distance, sun_dir.xz, time), detail);
        }
    }
    return mix(radiance, kCloudHaze, exp(-abs(dir.y) / kHazeHeight));
}
