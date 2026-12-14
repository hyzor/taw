// Clouds of the visible sky (PLAN 10.2h, G-042): the viewer is up among the clouds. A cloud deck fills the view below
// the horizon, a thin layer of scattered clouds drifts overhead, and both merge into a bright haze band at the horizon.
// Drawn by sky.frag only: kept out of sky.glsl so the lit shaders that include sky.glsl don't compile noise they never
// use. Mirrored on the CPU by the sky_*_reference() functions in self_test.cpp: keep the constants in sync.
//
// Each layer is a plane at a fixed distance along y (deck below, high layer above), at infinity like the gradient:
// a pixel's direction is projected onto its plane, so cloud cells shrink toward the horizon (the perspective that
// reads as "above a layer") and never move with the camera's position, only with time. With distance a layer's detail
// fades into the haze; the noise isn't evaluated once it would be invisible, so the horizon band costs no fbm.

#include "lattice_noise.glsl"

const int kCloudOctaves = 3;
const vec2 kCloudWind = vec2(0.012, 0.005); // layer units per second (each plane is 1 unit from the viewer)
const float kCloudEvolve = 0.01;            // noise units per second along the unused axis: shapes change slowly
const float kCloudMinDetail = 0.004;        // below this a layer is pure haze: skip the noise
const vec3 kCloudHaze = vec3(0.78, 0.92, 1.25); // the horizon band: distant cloud tops seen edge-on

// Deck below the viewer: mostly covered, sunlit tops, gaps into deep blue haze.
const float kDeckScale = 2.5;       // lattice cells per layer unit
const float kDeckFade = 6.0;        // distance (layer units) over which detail fades into the haze, 1/e
const float kDeckCoverageLow = 0.42;
const float kDeckCoverageHigh = 0.58;
const float kDeckTopWidth = 0.15;   // fbm past kDeckCoverageHigh over which a cloud brightens to kDeckLit (thicker = higher tops)
const vec3 kDeckGap = vec3(0.18, 0.32, 0.72);
const vec3 kDeckShadow = vec3(0.45, 0.58, 0.95);
const vec3 kDeckLit = vec3(1.25, 1.32, 1.50);

// Scattered clouds above, seen from below: thin edges sunlit, thick cores in their own shadow.
const float kHighScale = 1.2;
const float kHighFade = 4.0;
const float kHighCoverageLow = 0.55;
const float kHighCoverageHigh = 0.68;
const float kHighCoreWidth = 0.12;
const vec3 kHighShadow = vec3(0.45, 0.56, 0.92);
const vec3 kHighLit = vec3(1.12, 1.18, 1.35);

const float kHazeHeight = 0.03; // |dir.y| over which the horizon haze band fades, 1/e

// fbm of a cloud layer at point `xz` of its plane at `time` seconds.
float cloud_layer_noise(vec2 xz, float scale, float time)
{
    const vec2 drifted = (xz + kCloudWind * time) * scale;
    return lattice_fbm(vec3(drifted.x, kCloudEvolve * time, drifted.y), kCloudOctaves);
}

// The visible sky along unit direction `dir`: `open_sky` (gradient plus sun, used above the horizon) under the high
// clouds, the cloud deck below, and the horizon haze between them. Continuous across the horizon: both sides reach
// kCloudHaze there.
vec3 visible_sky(vec3 dir, vec3 open_sky, float time)
{
    vec3 radiance;
    if (dir.y > 0.0) {
        const float distance = 1.0 / dir.y;
        const float detail = exp(-distance / kHighFade);
        radiance = open_sky;
        if (detail > kCloudMinDetail) {
            const float n = cloud_layer_noise(dir.xz * distance, kHighScale, time);
            const float coverage = smoothstep(kHighCoverageLow, kHighCoverageHigh, n) * detail;
            const float core = smoothstep(kHighCoverageHigh, kHighCoverageHigh + kHighCoreWidth, n);
            radiance = mix(open_sky, mix(kHighLit, kHighShadow, core), coverage);
        }
    } else {
        const float distance = 1.0 / max(-dir.y, 1e-6);
        const float detail = exp(-distance / kDeckFade);
        radiance = kCloudHaze;
        if (detail > kCloudMinDetail) {
            const float n = cloud_layer_noise(dir.xz * distance, kDeckScale, time);
            const float coverage = smoothstep(kDeckCoverageLow, kDeckCoverageHigh, n);
            const float top = smoothstep(kDeckCoverageLow, kDeckCoverageHigh + kDeckTopWidth, n);
            const vec3 deck = mix(kDeckGap, mix(kDeckShadow, kDeckLit, top), coverage);
            radiance = mix(kCloudHaze, deck, detail);
        }
    }
    return mix(radiance, kCloudHaze, exp(-abs(dir.y) / kHazeHeight));
}
