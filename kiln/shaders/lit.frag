#version 460
#extension GL_GOOGLE_include_directive : require

// Forward lighting in linear HDR: physically based (GGX) direct light from the sun (brdf.glsl), plus the sky as
// diffuse ambient light (a diffuse surface under a uniform sky of radiance L receives irradiance pi * L, so the
// albedo/pi diffuse term reduces to albedo * L). The ambient term is a placeholder until image-based lighting
// (Step 5.3): it has no specular part, so metals are dark where the sun doesn't reach.

#include "frame_data.glsl"
#include "mesh_push.glsl"
#include "brdf.glsl"
#include "sky.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    const vec3 n = normalize(in_world_normal);
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const Material material = Material(in_color.rgb, pc.roughness, pc.metallic);

    const vec3 direct = brdf_directional(material, n, v, l, kSunSinRadius) * pc.frame.sun_color.rgb;
    const vec3 ambient = material.albedo * (1.0 - material.metallic) * sky_radiance(n);
    out_color = vec4(direct + ambient, 1.0);
}
