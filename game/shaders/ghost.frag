#version 460
#extension GL_GOOGLE_include_directive : require

// A solid thing as a ghost: what is there only faintly, such as a star found in an earlier run. It looks as the race ghost does
// (glass.frag, which can only draw a ball): tinted glass faded into the scene behind it. Transparent, drawn after the scene
// colour copy. Nothing is refracted: its faces are told apart by how they are lit and by what they mirror.
// Per draw: pc.color rgb is its tint, a its opacity; pc.roughness the gloss of the sun's glint.

#include "lighting.glsl"
#include "scene_inputs.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;

layout(location = 0) out vec4 out_color;

void main()
{
    if (probe_capturing()) {
        discard; // no scene copy to fade into there, and too faint to be missed in a reflection
    }
    const vec3 n = normalize(in_world_normal);
    const vec3 v = normalize(pc.frame.camera_position.xyz - in_world_position);
    const vec3 l = pc.frame.sun_direction.xyz;
    const vec3 h = normalize(l + v);
    const float edge = pow(1.0 - clamp(dot(n, v), 0.0, 1.0), 3.0);
    const vec3 behind = texelFetch(scene_color, ivec2(gl_FragCoord.xy), 0).rgb;
    // Seen through its tint, lit on its faces, and a mirror where it is seen edge on.
    const float facing = max(dot(n, l), 0.0);
    const vec3 light = textureLod(irradiance_cube, n, 0.0).rgb + pc.frame.sun_color.rgb * facing / kPi;
    const vec3 mirrored = textureLod(specular_cube, reflect(-v, n), 0.0).rgb * (0.08 + 0.92 * edge);
    const float glint = d_ggx(max(dot(n, h), 0.0), pc.roughness * pc.roughness) * 0.04 * facing;
    const vec3 color = pc.color.rgb * (0.2 * behind + 0.45 * light) + mirrored + glint * pc.frame.sun_color.rgb;
    out_color = vec4(mix(behind, color, clamp(pc.color.a + 0.4 * edge, 0.0, 1.0)), 1.0);
}
