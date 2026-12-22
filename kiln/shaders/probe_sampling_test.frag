#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test material for reflection probe sampling (PLAN 10.2g): what the ray params.xyz from the surface sees, as a
// game's glass shader looks it up: the probe where one is enabled, else the environment. A test can so aim the ray at a
// known feature of the capture without turning geometry to match.

#include "lighting.glsl"

layout(location = 0) in vec3 in_world_position;

layout(location = 0) out vec4 out_color;

void main()
{
    const vec3 r = normalize(pc.params.xyz);
    out_color = vec4(probe_enabled() ? probe_reflection(in_world_position, r, 0.0)
                                     : textureLod(specular_cube, r, 0.0).rgb,
                     1.0);
}
