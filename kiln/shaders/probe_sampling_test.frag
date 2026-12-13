#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test material for reflection probe sampling (PLAN 10.2g slice 2): a polished white conductor whose
// reflection ray is the draw's params.xyz (unit) at roughness params.w, so a test can aim the ray at a known
// probe feature, a glass sphere's centre or its rim without turning geometry to match. The normal is the one
// that reflects the view direction onto that ray; the screen-space reflection marches along it, as a game's
// metal shader does, so the probe/SSR arbitration in shade_conductor() is the production one. No ground proxy:
// the probe (or, disabled, the environment and sphere proxy) is the whole fallback.

#include "lighting.glsl"
#include "scene_inputs.glsl"
#include "screen_reflection.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 r = normalize(pc.params.xyz);
    const vec3 n = normalize(v + r); // reflects -v onto r
    const vec3 axis = abs(n.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(axis, n));
    const Conductor conductor = Conductor(in_color.rgb, vec3(1.0), pc.params.w, 0.0);
    const ScreenReflection screen = screen_reflection(in_world_position, n, r, pc.params.w);
    out_color = vec4(shade_conductor(conductor, in_world_position, n, t, kNoGround, screen), 1.0);
}
