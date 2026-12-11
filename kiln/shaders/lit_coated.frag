#version 460
#extension GL_GOOGLE_include_directive : require

// lit.frag under a clear coat (varnish, lacquer): MeshDraw::params.x is the coat's strength (0..1), params.y its
// perceptual roughness. Registered with Renderer::add_material(); the self tests use it to check custom material
// pipelines and the clear-coat lighting against the CPU reference.

#include "lighting.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    const Material material = Material(in_color.rgb, pc.roughness, pc.metallic);
    const ClearCoat coat = ClearCoat(clamp(pc.params.x, 0.0, 1.0), pc.params.y);
    out_color = vec4(shade_surface(material, coat, in_world_position, normalize(in_world_normal)), 1.0);
}
