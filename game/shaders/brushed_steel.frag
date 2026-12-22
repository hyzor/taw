#version 460
#extension GL_GOOGLE_include_directive : require

// Dark brushed steel: the courses' pegs. Bare steel only shows what it mirrors, which hid the pegs among the planks and
// the sky, so this one has a grey of its own under the shine: a diffuse body, the sun's highlight stretched across the
// brush marks, and the surroundings as a soft sheen with most of their colour taken out. The marks are fine rings
// round the piece's local Y axis, generated in object space.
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
const float kSheenColor = 0.15;     // share of the surroundings' colour left in the sheen
const float kMarksPerMetre = 160.0; // across the marks; game-sized, as real ones would be sub-pixel
const float kMarkBreaks = 5.0;      // along them, per metre

void main()
{
    const vec3 p = in_object_position;
    const vec3 surface_normal = normalize(in_world_normal);
    // Across the marks, along the profile: up the side, outwards on the cap (any direction at its centre).
    vec3 around = mat3(pc.model) * vec3(p.z, 0.0, -p.x);
    around -= surface_normal * dot(surface_normal, around);
    if (dot(around, around) < 1e-12) {
        around = abs(surface_normal.x) < 0.9 ? cross(surface_normal, vec3(1.0, 0.0, 0.0))
                                             : cross(surface_normal, vec3(0.0, 1.0, 0.0));
    }
    const vec3 across = normalize(cross(normalize(around), surface_normal));

    const float profile = p.y + length(p.xz);
    const float rate = length(vec2(dFdx(profile), dFdy(profile))); // metres per pixel
    const vec3 broken = vec3(p.xz * kMarkBreaks, 0.0) + hash01(hash(uint(max(pc.params.x, 0.0))), 1u) * 100.0;
    const float fine = value_noise(vec3(profile * kMarksPerMetre, broken.xy)) * pattern_contrast(rate * kMarksPerMetre);
    const float coarse = value_noise(vec3(profile * kMarksPerMetre * 0.25, broken.yx)) *
                         pattern_contrast(rate * kMarksPerMetre * 0.25);
    const float marks = 0.6 * fine + 0.4 * coarse;

    const vec3 n = normalize(surface_normal + across * (0.06 * marks));
    const vec3 t = normalize(across - n * dot(n, across));
    const Conductor steel = Conductor(kSteelF0 * (1.0 + 0.35 * marks), vec3(0.78), pc.roughness, kAnisotropy);
    const vec3 albedo = in_color.rgb * (1.0 + 0.25 * marks);

    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 sun = sun_light(in_world_position, surface_normal, l);
    const vec3 direct = (albedo * max(dot(n, l), 0.0) / kPi +
                         brdf_directional_conductor(steel, n, t, v, l, kSunSinRadius)) * sun;

    const float open = screen_ambient();
    const vec3 ambient = ball_ambient(in_world_position, surface_normal) * open;
    const vec3 irradiance = textureLod(irradiance_cube, n, 0.0).rgb;
    const vec3 r = conductor_reflection_vector(steel, n, t, v);
    const float mips = float(textureQueryLevels(specular_cube));
    const vec3 mirrored = textureLod(specular_cube, r, pc.roughness * (mips - 1.0)).rgb;
    const vec3 sheen = mix(vec3(dot(mirrored, vec3(0.2126, 0.7152, 0.0722))), mirrored, kSheenColor);
    const vec2 ab = textureLod(brdf_lut, vec2(clamp(dot(n, v), 1e-4, 1.0), pc.roughness), 0.0).rg;
    out_color = vec4(direct + (albedo * irradiance + (steel.f0 * ab.x + ab.y) * sheen) * ambient, 1.0);
}
