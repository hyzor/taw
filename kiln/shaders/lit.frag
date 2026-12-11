#version 460
#extension GL_GOOGLE_include_directive : require

// The default lit material: a uniform metallic/roughness surface, its albedo the draw's color times the vertex color,
// lit by shade_surface() (lighting.glsl). No clear coat.

#include "lighting.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    const Material material = Material(in_color.rgb, pc.roughness, pc.metallic);
    const ClearCoat no_coat = ClearCoat(0.0, 0.0);
    out_color = vec4(shade_surface(material, no_coat, in_world_position, normalize(in_world_normal)), 1.0);
}
