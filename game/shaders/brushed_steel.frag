#version 460
#extension GL_GOOGLE_include_directive : require

// Dark brushed steel: the courses' pegs. Bare steel only shows what it mirrors, which hid the pegs among the planks and
// the sky, so this one has a grey of its own under the shine: a diffuse body, the sun's highlight stretched across the
// brush marks, and the surroundings as a soft sheen with most of their colour taken out. Nearly new: fine brushing in
// rings round the piece's local Y axis, a shine that varies a little from place to place, a few scratches, a rim
// polished by handling and a trace of grime at the foot. All of it is generated in object space, from the bottom face
// at y = 0, and fades out where it gets finer than a pixel.
// Per draw: pc.color (times the vertex color) is the body's albedo, pc.roughness the sheen's perceptual roughness,
// pc.params.x the seed of the marks.

#include "lighting.glsl"
#include "noise.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec3 in_object_position;

layout(location = 0) out vec4 out_color;

const vec3 kSteelF0 = vec3(0.19, 0.187, 0.182); // gunmetal: clean steel (~0.5) is lost against the clouds
const float kAnisotropy = 0.7;
const float kSheenColor = 0.15;  // share of the surroundings' colour left in the sheen
// The brush marks, coarse to fine: how many per metre across them (game-sized, as real ones would be sub-pixel), and
// how much each scale counts. The coarse ones carry the look at play distance, where the fine ones have faded out.
const int kBrushScales = 4;
const float kBrushMarks[kBrushScales] = float[](28.0, 75.0, 190.0, 460.0);
const float kBrushWeights[kBrushScales] = float[](0.30, 0.40, 0.45, 0.45);
const float kMarkBreaks = 2.2; // along them, per metre: long streaks
// Scratches: at most one in each cell of this size (metres), in this share of the cells.
const float kScratchCell = 0.16;
const float kScratchShare = 0.16;
const float kScratchWidth = 0.0017; // half width, metres
// The floor the pegs stand on, as light from below: maple planks.
const vec3 kFloorAlbedo = vec3(0.50, 0.30, 0.15);
const float kFloorReach = 2.5; // metres from the peg over which its reflected floor gives way to the sky

// A few fine scratches in the surface coordinates `p` (metres), whose x repeats after `period` cells (0: doesn't).
// `pixel` is a pixel's size there. xy: the direction across the scratch times its strength, signed by the side of it;
// z: its strength.
vec3 scratches(vec2 p, int period, float pixel, uint seed)
{
    const float width = max(kScratchWidth, 0.5 * pixel);
    const float contrast = kScratchWidth / width * (1.0 - smoothstep(0.006, 0.016, pixel));
    vec3 sum = vec3(0.0);
    if (contrast <= 0.0) {
        return sum;
    }
    const ivec2 home = ivec2(floor(p / kScratchCell));
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const ivec2 cell = home + ivec2(x, y);
            const int column = period > 0 ? (cell.x % period + period) % period : cell.x;
            const uint id = hash(uint(column) ^ hash(uint(cell.y) ^ seed));
            if (hash01(id, 1u) > kScratchShare) {
                continue;
            }
            const vec2 centre = (vec2(cell) + vec2(hash01(id, 2u), hash01(id, 3u))) * kScratchCell;
            const float angle = hash01(id, 4u) * kPi;
            const vec2 along = vec2(cos(angle), sin(angle));
            const float half_length = kScratchCell * mix(0.15, 0.5, hash01(id, 5u));
            const vec2 d = p - centre;
            const float t = dot(d, along) / half_length;
            const float side = (d.x * along.y - d.y * along.x + 0.05 * half_length * t * t) / width; // slightly curved
            const float strength = contrast * mix(0.4, 1.0, hash01(id, 6u)) * max(1.0 - abs(side), 0.0) *
                                   (1.0 - smoothstep(0.6, 1.0, abs(t)));
            sum += vec3(vec2(along.y, -along.x) * sign(side) * strength, strength);
        }
    }
    return sum;
}

void main()
{
    const vec3 p = in_object_position;
    const uint seed = hash(uint(max(pc.params.x, 0.0)));
    const vec3 surface_normal = normalize(in_world_normal);
    // Around the marks and across them, along the profile: down the side, outwards on the cap (any direction at its
    // centre).
    vec3 around = mat3(pc.model) * vec3(p.z, 0.0, -p.x);
    around -= surface_normal * dot(surface_normal, around);
    if (dot(around, around) < 1e-12) {
        around = abs(surface_normal.x) < 0.9 ? cross(surface_normal, vec3(1.0, 0.0, 0.0))
                                             : cross(surface_normal, vec3(0.0, 1.0, 0.0));
    }
    around = normalize(around);
    const vec3 across = normalize(cross(around, surface_normal));
    const float up = dot(surface_normal, normalize(mat3(pc.model) * vec3(0.0, 1.0, 0.0))); // 0: side, 1: cap
    const float radius = length(p.xz);

    // Brushing, at several scales, broken up along the marks.
    const float profile = p.y + radius;
    const float rate = length(vec2(dFdx(profile), dFdy(profile))); // metres per pixel
    // The coarse scales are left off the cap, whose fan-shaped highlight they would break up.
    const float coarse = 1.0 - smoothstep(0.5, 0.95, up);
    float marks = 0.0;
    for (int i = 0; i < kBrushScales; ++i) {
        const vec2 broken = p.xz * (kMarkBreaks * (1.0 + 0.6 * float(i))) + hash01(seed, uint(10 + i)) * 100.0;
        marks += kBrushWeights[i] * (i < 2 ? coarse : 1.0) * value_noise(vec3(profile * kBrushMarks[i], broken)) *
                 pattern_contrast(rate * kBrushMarks[i]);
    }

    // Broad, soft differences in the finish: patches, stretched along the brushing.
    const vec3 place = vec3(p.x, p.y * 2.5, p.z) + hash01(seed, 2u) * 50.0;
    const float patches = 0.65 * value_noise(place * 5.0) + 0.35 * value_noise(place * 13.0);

    // The scratches: on the side round the axis (a whole number of cells, so they meet), on the cap across it.
    const bool cap = up > 0.7;
    const int cells = max(int(round(2.0 * kPi * radius / kScratchCell)), 1);
    const vec2 unrolled = vec2(atan(p.z, p.x) / (2.0 * kPi) * float(cells) * kScratchCell, p.y);
    const float pixel = max(length(dFdx(p)), length(dFdy(p))); // not of `unrolled`, which jumps where the angle wraps
    const vec3 scratch = scratches(cap ? p.xz : unrolled, cap ? 0 : cells, pixel, cap ? hash(seed) : seed);
    const vec3 scratch_u = cap ? mat3(pc.model) * vec3(1.0, 0.0, 0.0) : -around;
    const vec3 scratch_v = cap ? mat3(pc.model) * vec3(0.0, 0.0, 1.0) : -across;

    // Handling polishes the rim; dust and wax gather at the foot.
    const float rim = smoothstep(0.05, 0.4, up) * (1.0 - smoothstep(0.75, 0.98, up));
    const float grime = (1.0 - smoothstep(0.0, 0.07 + 0.03 * patches, p.y)) * (1.0 - smoothstep(0.0, 0.3, up));

    const vec3 n = normalize(surface_normal + across * (0.13 * marks) +
                             0.6 * (scratch_u * scratch.x + scratch_v * scratch.y));
    const vec3 t = normalize(across - n * dot(n, across));
    // Less uneven on the cap, where a smooth patch would gather the sun into a small hard spot.
    const float uneven = mix(0.12, 0.45, coarse);
    const float roughness =
        clamp(pc.roughness * (1.0 + uneven * patches + 0.35 * marks - 0.3 * rim) + 0.25 * grime, 0.12, 0.8);
    const float bright = 1.0 + 0.55 * marks + 0.18 * patches + 0.5 * rim + 1.1 * scratch.z;
    const Conductor steel = Conductor(kSteelF0 * bright * (1.0 - 0.6 * grime), vec3(0.78), roughness, kAnisotropy);
    const vec3 albedo = in_color.rgb * (1.0 + 0.6 * marks + 0.3 * patches + 1.0 * scratch.z) *
                        mix(vec3(1.0), vec3(0.6, 0.48, 0.38), grime);

    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 sun = sun_light(in_world_position, surface_normal, l);
    const vec3 direct = (albedo * max(dot(n, l), 0.0) / kPi +
                         brdf_directional_conductor(steel, n, t, v, l, kSunSinRadius)) * sun;

    const float open = screen_ambient();
    const vec3 ambient = ball_ambient(in_world_position, surface_normal) * open;
    // The sunlit planks around the foot light the peg from below, which the environment (sky over dark ground) can't:
    // half of what the side sees is floor.
    const vec3 floor_light = kFloorAlbedo * (pc.frame.sun_color.rgb * max(l.y, 0.0) / kPi +
                                             textureLod(irradiance_cube, vec3(0.0, 1.0, 0.0), 0.0).rgb);
    const vec3 irradiance = textureLod(irradiance_cube, n, 0.0).rgb + floor_light * 0.5 * (1.0 - n.y);
    const vec3 r = conductor_reflection_vector(steel, n, t, v);
    const float mips = float(textureQueryLevels(specular_cube));
    // Never sharper than the plain finish: where the steel is smoother, clouds would show on the cap as blotches.
    vec3 mirrored = textureLod(specular_cube, r, max(roughness, pc.roughness) * (mips - 1.0)).rgb;
    const float floor_distance = max(p.y, 0.0) / max(-r.y, 1e-3);
    const float sees_floor = smoothstep(-0.05, 0.05 + roughness, -r.y) *
                             (1.0 - smoothstep(0.4 * kFloorReach, kFloorReach, floor_distance));
    mirrored = mix(mirrored, floor_light, sees_floor);
    // The floor keeps more of its colour than the sky: it warms the foot, where the sky's blue would tint the whole
    // peg.
    const float keep = mix(kSheenColor, 0.9, sees_floor);
    const vec3 sheen = mix(vec3(dot(mirrored, vec3(0.2126, 0.7152, 0.0722))), mirrored, keep);
    const vec2 ab = textureLod(brdf_lut, vec2(clamp(dot(n, v), 1e-4, 1.0), roughness), 0.0).rg;
    out_color = vec4(direct + (albedo * irradiance + (steel.f0 * ab.x + ab.y) * sheen) * ambient, 1.0);
}
