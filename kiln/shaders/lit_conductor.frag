#version 460
#extension GL_GOOGLE_include_directive : require

// A uniform conductor (brdf.glsl's Conductor) lit by the sun alone: f0 is the draw's color times the vertex color,
// MeshDraw::params.xyz its F82 tint and params.w its anisotropy, roughness the draw's; the tangent is the model's
// object-space X axis. The self tests use it to check the conductor BRDF against the CPU reference; games write their
// own metal shaders on the same functions, with the ambient light their look needs.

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
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 l = pc.frame.sun_direction.xyz;
    out_color = vec4(brdf_directional_conductor(conductor, n, t, v, l, kSunSinRadius) *
                         sun_light(in_world_position, n, l),
                     1.0);
}
