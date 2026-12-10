#version 460
#extension GL_GOOGLE_include_directive : require

// Forward lighting in linear HDR: Lambert diffuse and normalized Blinn-Phong specular from the sun, plus the sky as
// ambient light (a diffuse surface under a uniform sky of radiance L receives irradiance pi * L, so the albedo/pi
// diffuse term reduces to albedo * L). A placeholder until Step 5's physically based lighting.

#include "frame_data.glsl"
#include "mesh_push.glsl"
#include "sky.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_color;

const float kPi = 3.14159265;
const float kShininess = 64.0;
const float kSpecular = 0.04; // dielectric reflectance at normal incidence

void main()
{
    const vec3 n = normalize(in_world_normal);
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 h = normalize(l + v);
    const vec3 albedo = in_color.rgb;
    const vec3 sun = pc.frame.sun_color.rgb; // irradiance at normal incidence

    const float n_dot_l = max(dot(n, l), 0.0);
    const vec3 diffuse = albedo / kPi;
    const float specular = kSpecular * (kShininess + 8.0) / (8.0 * kPi) * pow(max(dot(n, h), 0.0), kShininess);
    const vec3 direct = (diffuse + specular) * sun * n_dot_l;
    const vec3 ambient = albedo * sky_radiance(n);
    out_color = vec4(direct + ambient, 1.0);
}
