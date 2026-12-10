#version 460
#extension GL_GOOGLE_include_directive : require

// Forward lighting in linear HDR: physically based (GGX) direct light from the sun (brdf.glsl), plus image-based
// ambient light from the environment (HANDBOOK A-039): diffuse irradiance and split-sum specular (prefiltered cube
// times the BRDF LUT's f0 scale and bias), with multiple-scattering energy compensation (Fdez-Aguera 2019), so rough
// metals don't lose the energy single-scattering GGX drops. The sun is shadowed through the shadow map with PCF
// (HANDBOOK A-040); ambient light is not (no ambient occlusion yet). Mirrored on the CPU by the self tests
// (lit_reference()).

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
layout(set = 0, binding = 3) uniform sampler2DShadow shadow_map;  // reverse-Z sun depth; compare ref >= texel: lit

// Normal offset in shadow map texels, scaled up as the surface turns away from the sun: moves the lookup off the
// surface so it doesn't shadow itself (acne), without the large depth bias that detaches shadows (peter-panning).
const float kShadowNormalOffset = 1.5;

// Fraction of the sun visible from `position` (1 = fully lit): 4×4 taps one texel apart, each a hardware 2×2
// comparison, so edges blur over ~5 texels.
float sun_visibility(vec3 position, vec3 n, vec3 l)
{
    const float radius = pc.frame.shadow.x;
    if (radius <= 0.0) {
        return 1.0;
    }
    const vec2 size = vec2(textureSize(shadow_map, 0));
    const float texel = 2.0 * radius / size.x; // world size of one texel
    const float offset = kShadowNormalOffset * texel * (1.0 - 0.5 * clamp(dot(n, l), 0.0, 1.0));
    const vec4 clip = pc.frame.sun_view_projection * vec4(position + n * offset, 1.0); // orthographic: w = 1
    const vec2 uv = clip.xy * 0.5 + 0.5;
    const float reference = clamp(clip.z, 0.0, 1.0); // beyond the bounds: compare against the clear (lit)
    float lit = 0.0;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            lit += texture(shadow_map, vec3(uv + (vec2(x, y) - 1.5) / size, reference));
        }
    }
    return lit / 16.0;
}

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

    const vec3 direct = brdf_directional(material, n, v, l, kSunSinRadius) * pc.frame.sun_color.rgb *
                        sun_visibility(in_world_position, n, l);
    out_color = vec4(direct + image_based_light(material, n, v), 1.0);
}
