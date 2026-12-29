#version 460
#extension GL_GOOGLE_include_directive : require

// Procedural varnished wood (HANDBOOK G-006): growth rings around a per-plank grain axis, generated in object space,
// so the pattern stays fixed to the piece. Works per vertex, so one draw of a merged level mesh can hold many planks
// (Step 7):
//   - vertex color rgb (times the draw's color): the species' base albedo, linear;
//   - vertex color alpha: grain axis (bits 0-1: 0 = X, 1 = Y, 2 = Z, 3 = along a bent board) and a plank seed (bits 2-7), packed by
//     taw::wood_vertex_color() (game/src/wood.hpp);
//   - vertex uv: for a piece without seams, (cos, sin) of its turn about +Y (taw::paint_wood()), so a piece merged into
//     the level mesh at an angle (a rail) has its grain along its own axis rather than the level's. For a plank with
//     neighbours, its own coordinates across and along the grain (-1..1 edge to edge), plus 4 times whole numbers >= 1
//     that say which sides have a neighbour and how the plank is banked (taw::seam_offset()). For a bent board, metres
//     back along it and to the right;
//   - pc.params: x = per-draw seed (combined with the plank seed, so draws sharing a mesh differ), y = varnish
//     strength (0..1), z = varnish perceptual roughness (w unused).
// Rings: contours of a smooth, repeating field across the grain that wanders along it, bent round a few knots, with a
// gradual early-wood to late-wood darkening and a sharp return; fine fibres along the grain and a few pores. The rings,
// fibres and pores also tilt the normal a little (relief).
// Ring and fibre contrast fade out where they get finer than a few pixels, measured along the footprint's
// major axis from the pattern Jacobian (Step 10.2j), so distant and grazing planks don't shimmer.
// Lit like shade_surface() (Kiln's lighting.glsl) under a clear coat, the varnish, plus a highlight from the fibres.

#include "lighting.glsl"
#include "noise.glsl"
#include "groove.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec3 in_object_position;
layout(location = 4) in vec2 in_uv;

layout(location = 0) out vec4 out_color;

// Feature sizes are scaled to the game's world, not to real wood: pieces are oversized (a 0.5 m wide plank, a 1 m
// cube for a marble), so real 2-6 mm rings would be finer than a pixel over most of a piece and fade to a flat color.
// Rings per metre of depth; per plank 0.5..1.05 of that, and they spread out where the depth changes slowly.
const float kRingsPerMetre = 40.0;
// Fibres: frequency across and along the grain (per metre).
const float kFibreAcross = 140.0;
const float kFibreAlong = 3.0;
// Growth bands: frequency per ring, and along the grain (per metre).
const float kBandsPerRing = 0.16;
const float kBandsAlong = 0.35;
// Streaks of lighter and darker wood, wider than the fibres: the detail left on planks further away.
const float kStreakAcross = 13.0;
const float kStreakAlong = 0.6;

// Sunlight reflected by the wood fibres themselves, under the varnish (after Marschner et al. 2005, "Measuring and
// Modeling the Appearance of Finished Wood"): a highlight coloured by the wood, narrow along the fibres and wide across
// them. The fibres' tilt out of the surface varies over a board, so the light picks the figure out rather than hiding it.
const float kFibreShare = 0.3;        // of the wood's reflectance; the rest is diffuse
const float kFibreAlphaAlong = 0.2;   // GGX alphas
const float kFibreAlphaAcross = 0.65;
const float kFibreTilt = 0.16;        // largest slope of the fibres out of the surface

// The bevels in the joints between planks: albedo and varnish left, against the faces'.
const float kSeamStain = 0.5;
const float kSeamVarnish = 0.6;
const float kSeamLine = 0.4; // albedo left in a joint drawn as a line: the stain and the shade in the groove

// Relief: the grain's height, as slopes that tilt the normal (the surface itself stays flat). Dense late wood stands
// proud of the softer early wood, and the pores are dents. Heights in metres, scaled up with the rings.
const float kRingRelief = 0.002;
const float kFibreRelief = 0.0003;
const float kPoreRelief = 0.001;

// The field the rings are contours of: its scale across the grain (it repeats after 2 pi times that), and how far it
// wanders along it. Metres.
const float kTrunkScale = 0.35;
const float kTrunkBend = 0.06;
// Knots: the cells that hold at most one each (metres, along the grain and across it) and the share that do.
const vec2 kKnotCell = vec2(1.9, 0.7);
const float kKnotShare = 0.06;

float fbm2(vec3 p)
{
    return value_noise(p) * 0.65 + value_noise(p * 2.03 + 11.7) * 0.35;
}

// One ring year at phase `t` (wrapped by the caller): early wood darkens gradually into late wood, then the
// next year starts light again.
float ring_profile(float t)
{
    const float w = fract(t);
    return smoothstep(0.5, 0.88, w) * (1.0 - smoothstep(0.9, 1.0, w));
}

// The late wood at ring phase `t`, whose whole part numbers the year: some years leave a strong line, some a faint one.
// The profile is 0 where the number changes, so the lines join up.
const float kLateMean = 0.26 * 0.45; // over many years: the profile's mean times the strengths'
float late_wood(float t, uint seed)
{
    const float strength = mix(0.15, 0.75, hash01(seed ^ uint(int(floor(t)) + 4096), 12u));
    return strength * ring_profile(t);
}

void main()
{
    const uint packed = uint(round(clamp(in_color.a, 0.0, 1.0) * 255.0));
    const uint axis = min(packed & 3u, 2u);
    const uint seed = hash((packed >> 2u) * 0x2c1b3c6du ^ hash(uint(max(pc.params.x, 0.0))));

    // Plank space: `along` the grain axis, `across` it (the other two axes, right-handed order), with the plank's turn
    // about +Y undone (identity for pieces on the level's axes). A rotation, so the derivatives below stay exact.
    const bool bent = (packed & 3u) == 3u;
    const bool seamed = !bent && in_uv.x > 2.0;
    const vec3 o = in_object_position;
    vec2 yaw = seamed ? vec2(1.0, 0.0) : in_uv;
    if (bent) {
        // Its turn here: the way its coordinates along it and to the right grow over the surface. A side face shows only
        // the first, the end only the second; both together always give a direction.
        const vec3 ox = dFdx(o);
        const vec3 oy = dFdy(o);
        const vec3 facing_out = cross(ox, oy);
        // Divided by the pixel's area, squared, or the test below would depend on how far away the board is.
        const float area = 1.0 / max(dot(facing_out, facing_out), 1e-30);
        const vec3 gx = cross(oy, facing_out) * area;
        const vec3 gy = cross(facing_out, ox) * area;
        const vec3 back = gx * dFdx(in_uv.x) + gy * dFdy(in_uv.x);
        const vec3 right = gx * dFdx(in_uv.y) + gy * dFdy(in_uv.y);
        const vec2 turn = vec2(back.z + right.x, back.x - right.z);
        yaw = dot(turn, turn) > 1e-6 ? normalize(turn) : vec2(1.0, 0.0);
    }
    const vec3 p = bent ? vec3(in_uv.y, o.y, in_uv.x)
                        : vec3((yaw.x * o.x) - (yaw.y * o.z), o.y, (yaw.y * o.x) + (yaw.x * o.z));
    const float along = p[axis];
    vec2 across = vec2(p[(axis + 1u) % 3u], p[(axis + 2u) % 3u]);

    // The trunk isn't straight, so the board cuts its rings at a slowly changing depth: arches and ovals on the faces.
    const vec2 bend = vec2(1.7, 1.15) * along + 6.2831853 * vec2(hash01(seed, 3u), hash01(seed, 4u));
    across += kTrunkBend * sin(bend);
    const vec2 tilt = kTrunkBend * vec2(1.7, 1.15) * cos(bend); // its slope along the grain
    // Gentle wobble of the rings, stretched along the grain.
    const vec3 noise_point = vec3(along * 0.5, across * 3.0) + vec3(hash01(seed, 5u) * 100.0);
    across += 0.03 * vec2(fbm2(noise_point), fbm2(noise_point + 37.1));

    const float frequency = kRingsPerMetre * mix(0.5, 1.05, hash01(seed, 6u));
    // The rings' depth, in metres. Not the distance to a pith: a merged level mesh doesn't say where a board's middle
    // is, and a pith far from it leaves only straight, even lines. This field looks alike everywhere; around its highs
    // and lows the rings close.
    const float angle = 6.2831853 * hash01(seed, 1u);
    const mat2 turn = mat2(cos(angle), sin(angle), -sin(angle), cos(angle));
    const vec2 trunk = (across * turn) / kTrunkScale + 6.2831853 * vec2(hash01(seed, 2u), hash01(seed, 15u));
    float depth = 0.7 * kTrunkScale * (sin(trunk.x) + sin(trunk.y));
    const vec2 ring_dir = turn * (0.7 * cos(trunk)); // the depth's gradient: shorter than 1 where the rings spread out

    // Knots, on the faces that look up or down: at most one in each cell, in few of them. The rings swell round it.
    vec2 swell = vec2(0.0); // the depth's extra gradient, along the grain and across it
    float knot = 0.0;
    const uint side = axis == 0u ? 2u : 0u;
    const float facing = axis == 1u ? 0.0 : smoothstep(0.7, 0.9, abs(normalize(cross(dFdx(p), dFdy(p))).y));
    if (facing > 0.0) {
        const vec2 place = vec2(along, p[side]);
        const vec2 cell = floor(place / kKnotCell);
        const uint id = hash(uint(int(cell.x) + 4096) ^ hash(uint(int(cell.y) + 4096) ^ seed));
        if (hash01(id, 1u) < kKnotShare) {
            const float size = mix(0.025, 0.05, hash01(id, 2u));
            const vec2 middle = (cell + mix(vec2(0.3), vec2(0.7), vec2(hash01(id, 3u), hash01(id, 4u)))) * kKnotCell;
            const vec2 reach = size * vec2(5.0, 2.2); // stretched along the grain
            const vec2 d = (place - middle) / reach;
            const float height = facing * 2.4 * size * exp(-dot(d, d));
            depth += max(height - facing * 2.4 * size * 0.03, 0.0); // exactly 0 before the cell's edge: no step there
            swell = -2.0 * height * d / reach;
            const float pixel = length(fwidth(place));
            const float from_middle = length((place - middle) * vec2(0.7, 1.0));
            knot = facing * (1.0 - smoothstep(0.8 * size - pixel, size + pixel, from_middle));
        }
    }
    const float even_rings = depth * frequency + 1.5 * fbm2(noise_point * 0.5);
    // Good and bad years: the rings bunch up and spread out, by a sum of sines so that `density`, how much closer than
    // average they are here, is exact (0.2 to 1.8: never negative, so no ring turns back on itself).
    const vec2 year = vec2(0.6, 1.4) * even_rings + 6.2831853 * vec2(hash01(seed, 13u), hash01(seed, 14u));
    const float rings = even_rings + dot(vec2(0.75, 0.25), sin(year));
    const float density = 1.0 + dot(vec2(0.45, 0.35), cos(year));
    // Footprint of the undistorted plank coordinates (object-space derivatives are exact and smooth; the wobble
    // above is pixel noise by comparison): the Jacobian of `across` (tilt included) per screen axis.
    const vec3 dp_dx = dFdx(p);
    const vec3 dp_dy = dFdy(p);
    const vec2 across_dx = vec2(dp_dx[(axis + 1u) % 3u], dp_dx[(axis + 2u) % 3u]) + tilt * dp_dx[axis];
    const vec2 across_dy = vec2(dp_dy[(axis + 1u) % 3u], dp_dy[(axis + 2u) % 3u]) + tilt * dp_dy[axis];
    // Ring phase extent across the pixel footprint along the ring normal, from the same Jacobian (the fbm term
    // is a small, slow distortion next to the ring frequency, and its own derivative would only add flicker).
    const vec2 rings_step =
        frequency * density * vec2(dot(ring_dir, across_dx) + dot(swell, vec2(dp_dx[axis], dp_dx[side])),
                                   dot(ring_dir, across_dy) + dot(swell, vec2(dp_dy[axis], dp_dy[side])));
    const float ring_extent = length(rings_step); // cycles per footprint
    // Average the rings over that extent (8 taps along the normal, like anisotropic filtering averages a texture over
    // its footprint): lines compress into averaged bands instead of crawling or vanishing. The average settles to the
    // mean once the extent spans a whole ring, and no sooner: fading it earlier too smudged the ramps' fine grain.
    float late_sum = 0.0;
    for (int i = 0; i < 8; ++i) {
        late_sum += late_wood(rings + ring_extent * (float(i) + 0.5) / 8.0 - 0.5 * ring_extent, seed);
    }
    const float late_avg = late_sum * 0.125;
    const float late = mix(late_avg, kLateMean, smoothstep(0.6, 1.1, ring_extent));

    // The rings' slope per metre of depth, averaged over the same extent: for a box filter that is the difference
    // between its ends. It fades by itself as the footprint takes in a whole ring.
    const float slope_extent = max(ring_extent, 0.02);
    const float rise = late_wood(rings + 0.5 * slope_extent, seed) - late_wood(rings - 0.5 * slope_extent, seed);
    const float ring_slope = kRingRelief * frequency * density * rise / slope_extent;

    const vec3 species = in_color.rgb;
    const vec3 early_color = species * 1.08;
    const vec3 late_color = species * vec3(0.58, 0.5, 0.45);
    vec3 albedo = mix(early_color, late_color, late);

    // Growth bands: runs of good and bad years, tinting groups of rings. They follow the rings but are several times
    // wider, so the figure of the board still reads where single rings have averaged out.
    const float band = filtered_noise(vec3(rings * kBandsPerRing, along * kBandsAlong, hash01(seed, 9u) * 100.0),
                                      vec3(rings_step.x * kBandsPerRing, dp_dx[axis] * kBandsAlong, 0.0),
                                      vec3(rings_step.y * kBandsPerRing, dp_dy[axis] * kBandsAlong, 0.0));
    albedo *= 1.0 + band * vec3(0.20, 0.27, 0.33);

    const float streak = filtered_noise(vec3(along * kStreakAlong, across * kStreakAcross) + hash01(seed, 11u) * 100.0,
                                        vec3(dp_dx[axis] * kStreakAlong, across_dx * kStreakAcross),
                                        vec3(dp_dy[axis] * kStreakAlong, across_dy * kStreakAcross));
    albedo *= 1.0 + streak * vec3(0.13, 0.17, 0.20);

    // Fibres along the grain, and pores (small dark streaks), both faded out when finer than a few pixels.
    const vec3 fibre_point = vec3(along * kFibreAlong, across * kFibreAcross);
    // Rate from the full pattern-point Jacobian: at grazing angles the footprint stretches along the grain, and
    // the fibre noise (slow along the grain, fast across it) still aliases row-to-row.
    const vec3 fibre_dx = vec3(dp_dx[axis] * kFibreAlong, across_dx * kFibreAcross);
    const vec3 fibre_dy = vec3(dp_dy[axis] * kFibreAlong, across_dy * kFibreAcross);
    // One tap: they are too fine for more to carry them further; the streaks take over.
    const float fibre_contrast = pattern_contrast(footprint_major3(fibre_dx, fibre_dy));
    float fine_height = 0.0;
    if (fibre_contrast > 0.0) {
        const float fibre = value_noise(fibre_point) * fibre_contrast;
        albedo *= 1.0 + 0.09 * fibre;
        fine_height = kFibreRelief * fibre;
    }
    // Pores are 2.2x finer than the fibres across the grain, so they fade out sooner. The contrast fades to zero,
    // but the term itself settles at its measured mean (0.028 for this noise and threshold, sampled offline), so
    // distance changes pore contrast without shifting average brightness — do not tune it as if the far term were 0.
    const vec3 kPoreScale = vec3(6.0, 2.2, 2.2);
    const float pore_contrast = pattern_contrast(footprint_major3(fibre_dx * kPoreScale, fibre_dy * kPoreScale));
    const float pore = pore_contrast > 0.0 ? smoothstep(0.55, 0.85, value_noise(fibre_point * kPoreScale + 71.3)) : 0.0;
    albedo *= 1.0 - 0.3 * mix(0.028, pore, pore_contrast);
    fine_height -= kPoreRelief * pore * pore_contrast;
    const vec2 fine_step = vec2(dFdx(fine_height), dFdy(fine_height));

    // A knot is the end of a branch: dark, dense wood.
    albedo *= mix(vec3(1.0), vec3(0.55, 0.47, 0.42), knot * mix(0.75, 1.0, late));

    // No two planks alike: brightness and a slight warm/cool shift per plank.
    const float brightness = mix(0.86, 1.12, hash01(seed, 7u));
    const float warmth = (hash01(seed, 8u) - 0.5) * 0.1;
    albedo *= brightness * vec3(1.0 + warmth, 1.0, 1.0 - warmth);

    // The light's geometry, and the grain's direction.
    vec3 n = normalize(in_world_normal);
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 l = pc.frame.sun_direction.xyz;
    vec3 grain_object = vec3(0.0);
    grain_object[axis] = 1.0;
    // Plank space to object space: the inverse of the turn above.
    grain_object = vec3((yaw.x * grain_object.x) + (yaw.y * grain_object.z), grain_object.y,
                        (yaw.x * grain_object.z) - (yaw.y * grain_object.x));
    const vec3 grain = normalize(mat3(pc.model) * grain_object);

    // Grooves to the neighbouring planks. Seamed pieces have their grain along X or Z and no yaw; across it they may be
    // banked (their side towards +X or +Z raised).
    Groove groove = open_groove(n);
    if (seamed) {
        const vec2 offset = round(in_uv * 0.25);
        const uvec2 code = uvec2(offset) - 1u;
        const vec2 place = in_uv - 4.0 * offset; // across and along the plank, -1..1
        const float bank = (float((code.x >> 2u) * 32u + (code.y >> 2u)) / 1022.0 - 0.5) * 3.14159265;
        const vec3 across_level = axis == 2u ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 0.0, 1.0);
        const mat3 model = mat3(pc.model);
        const vec3 across_object = cos(bank) * across_level + sin(bank) * vec3(0.0, 1.0, 0.0);
        const vec3 across_world = normalize(model * across_object);
        // The plank's size follows from how fast its coordinates and the position change across the screen.
        const vec3 dw_dx = dFdx(in_world_position);
        const vec3 dw_dy = dFdy(in_world_position);
        const vec2 moved = vec2(abs(dot(dw_dx, across_world)) + abs(dot(dw_dy, across_world)),
                                abs(dot(dw_dx, grain)) + abs(dot(dw_dy, grain)));
        const vec2 half_size = max(moved, 1e-7) / max(abs(dFdx(in_uv)) + abs(dFdy(in_uv)), 1e-9);
        // Distances and footprint where the view ray crosses the plank's face, not on the bevel below it: a bevel facing
        // the camera has a smaller footprint than the face beside it, which broke fine joints into dashes.
        const vec2 lean = vec2(((code.x & 1u) != 0u ? min(dot(n, across_world), 0.0) : 0.0) +
                                   ((code.x & 2u) != 0u ? max(dot(n, across_world), 0.0) : 0.0),
                               ((code.y & 1u) != 0u ? min(dot(n, grain), 0.0) : 0.0) +
                                   ((code.y & 2u) != 0u ? max(dot(n, grain), 0.0) : 0.0));
        const vec3 upright = n - lean.x * across_world - lean.y * grain;
        const vec3 face = dot(upright, upright) > 1e-4 ? normalize(upright) : n;
        const vec3 slant = v / max(dot(v, face), 0.02);
        const vec3 lift = slant * kSeamBevel * (1.0 - dot(n, face));
        const vec3 face_dx = dw_dx - slant * dot(dw_dx, face);
        const vec3 face_dy = dw_dy - slant * dot(dw_dy, face);
        const vec2 footprint = max(vec2(abs(dot(face_dx, across_world)) + abs(dot(face_dy, across_world)),
                                        abs(dot(face_dx, grain)) + abs(dot(face_dy, grain))), 1e-7);
        const vec2 shifted = place * half_size + vec2(dot(lift, across_world), dot(lift, grain));
        const vec2 to_low = half_size + shifted;
        const vec2 to_high = half_size - shifted;
        const vec3 r = reflect(-v, n);
        const float lobe = 0.1 + clamp(pc.params.z, 0.0, 1.0);
        if ((code.x & 1u) != 0u) {
            add_seam(groove, -across_world, n, l, r, lobe, SeamDistance(to_low.x, footprint.x, half_size.x));
        }
        if ((code.x & 2u) != 0u) {
            add_seam(groove, across_world, n, l, r, lobe, SeamDistance(to_high.x, footprint.x, half_size.x));
        }
        if ((code.y & 1u) != 0u) {
            add_seam(groove, -grain, n, l, r, lobe, SeamDistance(to_low.y, footprint.y, half_size.y));
        }
        if ((code.y & 2u) != 0u) {
            add_seam(groove, grain, n, l, r, lobe, SeamDistance(to_high.y, footprint.y, half_size.y));
        }
        n = groove.normal;
    }
    // Stain and dust settle in the joints, and the varnish doesn't fill them: the bevels are darker and duller than the
    // faces. Without it a bevel facing the sun reads as a light line, not a gap.
    const float stained = smoothstep(0.1, 0.55, groove.lean);
    albedo *= mix(1.0, kSeamStain, stained) * mix(1.0, kSeamLine, groove.line);

    // The relief's gradient along the surface: the rings' from their depth's gradient, the fine detail's from how
    // its height changes across the screen (Mikkelsen 2010, "Bump Mapping Unparametrized Surfaces on the GPU").
    const vec3 smooth_n = n;
    vec3 ring_plank = vec3(0.0);
    ring_plank[(axis + 1u) % 3u] = ring_dir.x;
    ring_plank[(axis + 2u) % 3u] = ring_dir.y;
    ring_plank[axis] += swell.x;
    ring_plank[side] += swell.y;
    const vec3 ring_object = vec3((yaw.x * ring_plank.x) + (yaw.y * ring_plank.z), ring_plank.y,
                                  (yaw.x * ring_plank.z) - (yaw.y * ring_plank.x));
    vec3 gradient = ring_slope * (mat3(pc.model) * ring_object);
    const vec3 position_dx = dFdx(in_world_position);
    const vec3 position_dy = dFdy(in_world_position);
    const vec3 r1 = cross(position_dy, smooth_n);
    const vec3 r2 = cross(smooth_n, position_dx);
    const float area = dot(position_dx, r1);
    gradient += sign(area) / max(abs(area), 1e-12) * (fine_step.x * r1 + fine_step.y * r2);
    gradient -= dot(gradient, smooth_n) * smooth_n;
    gradient *= (1.0 - stained) * (1.0 - groove.line);
    n = normalize(smooth_n - gradient);

    // Late wood is denser, so it takes a slightly smoother finish under the varnish. The varnish follows the grain too:
    // it stands on the dense late wood and sinks into the open early wood and the pores, which reflect less and more
    // broadly. So the grain shows in the reflections as well, where the sun or a grazing sky outshines the wood's colour.
    const float open_grain = clamp((1.0 - late) * 0.6 + 0.4 * pore * pore_contrast - 0.35 * band, 0.0, 1.0);
    const Material material = Material(albedo, mix(0.62, 0.5, late), 0.0);
    const ClearCoat varnish = ClearCoat(clamp(pc.params.y, 0.0, 1.0) * mix(1.0, 0.35, open_grain) *
                                            mix(1.0, kSeamVarnish, max(stained, groove.line)),
                                        clamp(pc.params.z + 0.16 * open_grain, 0.0, 1.0));

    // shade_surface(), with the fibres' share of the sunlight moved from the diffuse lobe to theirs.
    // End grain shows cut fibres, with no direction along the surface: the lobe fades out there.
    const vec3 in_surface = grain - dot(grain, n) * n;
    const float side_grain = smoothstep(0.3, 0.8, length(in_surface));
    const float fibre_share = kFibreShare * side_grain;
    const vec3 diffuse_albedo = albedo * (1.0 - fibre_share);
    vec3 brdf = brdf_directional_coated(Material(diffuse_albedo, material.roughness, 0.0), varnish, n, v, l,
                                        kSunSinRadius);
    if (fibre_share > 0.0 && dot(n, l) > 0.0) {
        const vec3 t = normalize(in_surface);
        const float tilt_noise = value_noise(vec3(along * 1.3, across * 9.0) + hash01(seed, 10u) * 100.0) *
                                 pattern_contrast(footprint_major3(vec3(dp_dx[axis] * 1.3, across_dx * 9.0),
                                                                   vec3(dp_dy[axis] * 1.3, across_dy * 9.0)));
        const vec3 fibre_n = normalize(n + kFibreTilt * (tilt_noise + 0.5 * band) * t);
        const vec3 fibre_t = normalize(t - dot(t, fibre_n) * fibre_n);
        const vec3 h = normalize(l + v);
        const vec3 b = cross(fibre_n, fibre_t);
        const vec3 tbn_v = vec3(dot(fibre_t, v), dot(b, v), max(dot(fibre_n, v), 1e-4));
        const vec3 tbn_l = vec3(dot(fibre_t, l), dot(b, l), max(dot(fibre_n, l), 1e-4));
        const float d = d_ggx_anisotropic(max(dot(fibre_n, h), 0.0), dot(fibre_t, h), dot(b, h), kFibreAlphaAlong,
                                          kFibreAlphaAcross);
        const float visibility =
            v_smith_ggx_correlated_anisotropic(tbn_v, tbn_l, kFibreAlphaAlong, kFibreAlphaAcross);
        // Light crosses the varnish on the way in and out.
        const float through = 1.0 - varnish.strength * f_schlick(vec3(kDielectricF0), max(dot(v, h), 0.0)).x;
        brdf += fibre_share * albedo * d * visibility * dot(n, l) * through;
    }

    // Light bouncing between the groove's walls takes on the wood's colour (Jimenez et al. 2016, multi-bounce).
    const vec3 bounced = groove.visible / (1.0 - albedo * (1.0 - groove.visible));
    const AmbientVisibility ambient =
        AmbientVisibility(bounced * ball_ambient(in_world_position, smooth_n), normalize(groove.bent - gradient),
                          groove.mirror);
    const vec3 direct = brdf * sun_light(in_world_position, smooth_n, l) * groove.sun;
    out_color = vec4(direct + image_based_light(material, varnish, n, v, ambient), 1.0);
}
