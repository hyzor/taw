#version 460
#extension GL_GOOGLE_include_directive : require

// A uniform conductor (brdf.glsl's Conductor) lit by shade_conductor(): f0 is the draw's color times the vertex color,
// MeshDraw::params.xyz its F82 tint and params.w its anisotropy, roughness the draw's; the tangent is the model's
// object-space X axis. pc.metallic > 0 adds a ground proxy at y = -1 (albedo 0.6, 0.5, 0.4) with that reach. The self
// tests use it to check the conductor lighting against the CPU reference; games write their own metal shaders on the
// same functions.

#include "lighting.glsl"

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
    const GroundProxy ground = GroundProxy(-1.0, vec3(0.6, 0.5, 0.4), pc.metallic);
    out_color = vec4(shade_conductor(conductor, in_world_position, n, t, ground), 1.0);
}
