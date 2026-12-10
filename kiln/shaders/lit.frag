#version 460
#extension GL_GOOGLE_include_directive : require

// Forward lighting in linear HDR: physically based (GGX) direct light from the sun (brdf.glsl), plus image-based
// ambient light from the environment (HANDBOOK A-039): diffuse irradiance and split-sum specular (prefiltered cube
// times the BRDF LUT's f0 scale and bias), with multiple-scattering energy compensation (Fdez-Aguera 2019), so rough
// metals don't lose the energy single-scattering GGX drops. Mirrored on the CPU by the self tests (lit_reference()).

#include "frame_data.glsl"
#include "mesh_push.glsl"
#include "brdf.glsl"
#include "sky.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform samplerCube irradiance_cube; // E / pi per normal
layout(set = 0, binding = 1) uniform samplerCube specular_cube;   // mip m: roughness m / (mips - 1)
layout(set = 0, binding = 2) uniform sampler2D brdf_lut;          // (A, B) per (n·v, roughness)

// Ambient light reflected towards v: diffuse and specular image-based lighting.
vec3 image_based_light(Material m, vec3 n, vec3 v)
{
    const float n_dot_v = clamp(dot(n, v), 1e-4, 1.0);
    const float roughness = clamp(m.roughness, kMinRoughness, 1.0);
    const vec3 f0 = mix(vec3(kDielectricF0), m.albedo, m.metallic);
    const vec3 r = reflect(-v, n);

    const vec2 ab = textureLod(brdf_lut, vec2(n_dot_v, roughness), 0.0).rg;
    const float mips = float(textureQueryLevels(specular_cube));
    const vec3 radiance = textureLod(specular_cube, r, roughness * (mips - 1.0)).rgb;
    const vec3 irradiance = textureLod(irradiance_cube, n, 0.0).rgb;

    // Single scattering f0 * A + B; the energy it misses (1 - A - B) comes back as multiple scattering, tinted by
    // the average Fresnel, and diffuse gets what neither reflects.
    const vec3 single = f0 * ab.x + ab.y;
    const float missing = 1.0 - (ab.x + ab.y);
    const vec3 f_average = f0 + (1.0 - f0) / 21.0;
    const vec3 multiple = single * f_average / (1.0 - missing * f_average) * missing;
    const vec3 diffuse = m.albedo * (1.0 - m.metallic) * (1.0 - single - multiple);
    return single * radiance + (multiple + diffuse) * irradiance;
}

void main()
{
    const vec3 n = normalize(in_world_normal);
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const Material material = Material(in_color.rgb, pc.roughness, pc.metallic);

    const vec3 direct = brdf_directional(material, n, v, l, kSunSinRadius) * pc.frame.sun_color.rgb;
    out_color = vec4(direct + image_based_light(material, n, v), 1.0);
}
