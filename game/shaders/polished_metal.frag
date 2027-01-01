#version 460
#extension GL_GOOGLE_include_directive : require

// Bright polished metal: the steel wire rails and the brass bumpers. A mirror, unlike the pegs' dark brushed steel (brushed_steel.frag): sharp
// reflections of the sky and of the ground under it, and a hard glint of the sun. A thin round wire shows all of that across
// a few pixels, bright above and dark below, which is what tells it from the clouds behind it.
// Per draw: pc.color is its reflectance head on, pc.roughness its perceptual roughness, pc.params.x how much of what it sees below
// the horizon is floor, beyond a wire's share (1: all), pc.params.y how much of its surroundings' colour is taken out: yellow
// brass under a blue sky would look green. pc.params.z how much deeper its darks are (0: none): the environment has nothing dark
// to mirror between the sky and the floor, which is what tells polished metal from yellow paint. pc.params.w how much of its own
// colour it keeps where it is seen edge on (0: white there): a whole flat face seen so would look grey, not gold.

#include "lighting.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_color;

// Below the horizon: the courses' sunlit maple, more of it the steeper down.
const vec3 kWoodAlbedo = vec3(0.50, 0.30, 0.15);
const float kWoodShare = 0.35;

void main()
{
    const vec3 n = normalize(in_world_normal);
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 t = normalize(abs(n.y) < 0.9 ? cross(n, vec3(0.0, 1.0, 0.0)) : cross(n, vec3(1.0, 0.0, 0.0)));
    // A wire is a few pixels thick: where its normal turns much within one, the reflection is that of a rougher one.
    const vec3 dx = dFdx(n);
    const vec3 dy = dFdy(n);
    const float turn = min(0.5 * (dot(dx, dx) + dot(dy, dy)), 0.18);
    const float roughness = sqrt(sqrt(clamp(pow(pc.roughness, 4.0) + turn * turn, 0.0, 1.0)));
    const vec3 edge_tint = mix(vec3(0.9), in_color.rgb, pc.params.w);
    const Conductor metal = Conductor(in_color.rgb, edge_tint, roughness, 0.0);

    const vec3 direct = brdf_directional_conductor(metal, n, t, v, l, kSunSinRadius) * sun_light(in_world_position, n, l);

    const vec3 r = reflect(-v, n);
    const float mips = float(textureQueryLevels(specular_cube));
    vec3 mirrored = textureLod(specular_cube, r, roughness * (mips - 1.0)).rgb;
    const vec3 wood = kWoodAlbedo * (pc.frame.sun_color.rgb * max(l.y, 0.0) / kPi +
                                     textureLod(irradiance_cube, vec3(0.0, 1.0, 0.0), 0.0).rgb);
    mirrored = mix(mirrored, wood, mix(kWoodShare * smoothstep(0.1, 0.8, -r.y), smoothstep(-0.05, 0.15, -r.y), pc.params.x));
    mirrored = mix(mirrored, vec3(dot(mirrored, vec3(0.2126, 0.7152, 0.0722))), pc.params.y);
    const float dark = smoothstep(0.0, 0.55, r.y) + 0.75 * smoothstep(0.12, 0.6, -r.y);
    mirrored *= mix(1.0, 0.10 + 1.15 * dark, pc.params.z);
    const vec2 ab = textureLod(brdf_lut, vec2(clamp(dot(n, v), 1e-4, 1.0), roughness), 0.0).rg;
    const vec3 ambient = ball_ambient(in_world_position, n) * screen_ambient();
    out_color = vec4(direct + (metal.f0 * ab.x + mix(vec3(1.0), in_color.rgb, pc.params.w) * ab.y) * mirrored * ambient, 1.0);
}
