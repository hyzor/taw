#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test material for the reflective pass: lit_conductor.frag's uniform conductor (f0 from the draw's color, F82
// tint params.xyz, anisotropy params.w, the draw's roughness, tangent the model's X axis, no ground proxy), shaded by
// the production shade_conductor() with a screen-space reflection marched along the conductor's own reflection
// vector, as a game's metal shader does (game/shaders/metal.frag). Where the march finds nothing, the result must be
// the plain conductor's: the environment through the local proxies (HANDBOOK A-062).

#include "lighting.glsl"
#include "scene_inputs.glsl"
#include "screen_reflection.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    const vec3 n = normalize(in_world_normal);
    const vec3 x = mat3(pc.model) * vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(x - n * dot(n, x));
    const Conductor conductor = Conductor(in_color.rgb, pc.params.xyz, pc.roughness, pc.params.w);
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 r = conductor_reflection_vector(conductor, n, t, v);
    const ScreenReflection screen = screen_reflection(in_world_position, n, r, pc.roughness);
    out_color = vec4(shade_conductor(conductor, in_world_position, n, t, kNoGround, screen), 1.0);
}
