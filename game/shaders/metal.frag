#version 460
#extension GL_GOOGLE_include_directive : require

// Turned metal (PLAN Step 10.2d, HANDBOOK G-029): steel pegs and brass fittings, lit by Kiln's conductor model
// (shade_conductor(): anisotropic GGX, F82-tint Fresnel). No texture: the lathe's marks are generated in object space,
// around the piece's local Y axis (its turning axis):
//   - the tool marks are fine rings around the axis, so the surface is rougher across them than along them: an
//     anisotropic highlight stretched along the profile (up and down a peg's side, out from the centre of its cap);
//   - their pattern (fine grooves of varying depth, and slower bands where the tool chattered) modulates the normal
//     (the marks' flanks) and, slightly, the roughness and the reflectance, fading out where it gets finer than a
//     pixel (then the anisotropy alone carries its effect).
// Reflections mirror the scene around the piece (screen-space reflections, HANDBOOK A-062: this is a reflective
// material, drawn after the scene copy) and the glass marble beside it. With the reflection probe enabled
// (PLAN 10.2g, lighting.glsl) the probe image fills where the march finds nothing trustworthy, marble and
// swirl included, and the analytic sphere proxy (A-054) only arbitrates distance against the march (and shades
// stale sphere hits). Probe disabled, the sphere proxy shades the marble, downward rays fall back to the maple
// floor plane through the piece's origin (the ground proxy, reach pc.params.w) and the rest to the
// environment. The floor proxy is only that fallback, under any march hit: as the primary reflection it read
// as a flat tan tint (G-034), but pale sky or near-black under a miss read worse (G-037).
// Per draw: pc.params.x = metal kind (taw::MetalKind), y = anisotropy (-1..1), z = seed (tool marks), w = the
// floor proxy's reach in metres, or a debug output when negative (self tests: -1 = the kind's F0, -2 = its F82
// tint); pc.roughness = perceptual
// roughness; pc.color (times the vertex color) scales F0. Kinds and their Fresnel: taw::kMetalPresets
// (game/src/metal.hpp), which the self tests check against these constants.

#include "lighting.glsl"
#include "noise.glsl"
#include "scene_inputs.glsl"
#include "screen_reflection.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec3 in_object_position;

layout(location = 0) out vec4 out_color;

// The floor the fallback sees below a piece: maple (taw::species_albedo) at wood.frag's average over its
// rings, 0.9 of the early wood.
const vec3 kFloorAlbedo = vec3(0.52, 0.26, 0.09) * 0.9;

const int kMetalKinds = 2;
const vec3 kMetalF0[kMetalKinds] = vec3[](vec3(0.5312, 0.5124, 0.4958),  // steel
                                          vec3(0.8872, 0.7887, 0.4339)); // brass
const vec3 kMetalF82Tint[kMetalKinds] = vec3[](vec3(0.7656, 0.7651, 0.7978), vec3(0.9561, 0.9737, 1.0210));

// Tool marks per metre along the profile, scaled up like wood's rings (game-sized pieces: a 0.3 m peg would show real
// 0.1 mm marks only as a flat average): a pitch of ~4 mm, and chatter bands ~10 cm apart.
const float kMarksPerMetre = 250.0;
const float kBandsPerMetre = 10.0;
const float kGrooveSlope = 0.035; // steepest flank of a tool mark: a light finishing cut

void main()
{
    const int kind = clamp(int(round(pc.params.x)), 0, kMetalKinds - 1);
    const uint seed = hash(uint(max(pc.params.z, 0.0)));
    const int debug = int(round(-pc.params.w));
    if (debug == 1) {
        out_color = vec4(kMetalF0[kind], 1.0);
        return;
    }
    if (debug == 2) {
        out_color = vec4(kMetalF82Tint[kind], 1.0);
        return;
    }

    const vec3 p = in_object_position;
    const vec3 surface_normal = normalize(in_world_normal);
    vec3 n = surface_normal;
    // Around the turning axis (local Y); at the axis itself (a cap's centre) any direction will do.
    vec3 around = mat3(pc.model) * vec3(p.z, 0.0, -p.x);
    around -= n * dot(n, around);
    if (dot(around, around) < 1e-12) {
        around = abs(n.x) < 0.9 ? cross(n, vec3(1.0, 0.0, 0.0)) : cross(n, vec3(0.0, 1.0, 0.0));
    }
    // The rougher direction, across the marks: along the profile.
    vec3 t = normalize(cross(normalize(around), n));

    // Distance along the profile, near enough: height on the side, distance from the axis on a cap.
    const float profile = p.y + length(p.xz);
    const float phase = hash01(seed, 1u) * 100.0;
    const float marks_coordinate = profile * kMarksPerMetre;
    const float profile_rate = length(vec2(dFdx(profile), dFdy(profile))); // profile metres per pixel
    const float marks = value_noise(vec3(marks_coordinate, phase, 0.0)) *
                        pattern_contrast(profile_rate * kMarksPerMetre);
    const float bands_coordinate = profile * kBandsPerMetre;
    const float bands =
        value_noise(vec3(bands_coordinate, phase, 7.3)) * pattern_contrast(profile_rate * kBandsPerMetre);

    // Polishing takes the tool marks off with the grain: they show in full from anisotropy 0.4 (turned) and fade out
    // towards a polished, even finish (anisotropy 0).
    const float tooling = clamp(abs(pc.params.y) / 0.4, 0.0, 1.0);
    // The grooves' flanks tilt the surface along the profile, so what it mirrors breaks up into fine rings round the
    // piece. Where they are finer than a pixel the anisotropic roughness stands for them.
    const float flank = tooling * kGrooveSlope * marks;
    n = normalize(surface_normal + t * flank);
    t = normalize(t - n * dot(n, t));
    // Kept slight, and the anisotropy even: both bend the reflection, and a bend that varies reads as dents.
    const float roughness = clamp(pc.roughness * (1.0 + tooling * (0.1 * marks + 0.05 * bands)), 0.0, 1.0);
    const float anisotropy = clamp(pc.params.y, -1.0, 1.0);
    const vec3 f0 = kMetalF0[kind] * in_color.rgb * (1.0 + tooling * 0.015 * bands);
    const Conductor conductor = Conductor(f0, kMetalF82Tint[kind], roughness, anisotropy);
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 r = conductor_reflection_vector(conductor, n, t, v);
    const ScreenReflection screen = screen_reflection(in_world_position, surface_normal, r, roughness);
    const GroundProxy floor =
        GroundProxy((pc.model * vec4(0.0, 0.0, 0.0, 1.0)).y, kFloorAlbedo, max(pc.params.w, 0.0));
    out_color = vec4(shade_conductor(conductor, in_world_position, n, t, floor, screen), 1.0);
}
