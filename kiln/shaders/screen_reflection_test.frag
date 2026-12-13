#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test material for the reflective pass (screen_reflection.glsl): marches a reflection ray in the direction
// pc.params.xyz (world space) at roughness pc.params.w from the fragment's surface point, and writes the hit's
// radiance blended by its confidence over a flat grey, so a mirror facing a coloured box reads the box's colour
// and a ray that leaves the screen reads the grey.

#include "lighting.glsl"
#include "scene_inputs.glsl"
#include "screen_reflection.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;

layout(location = 0) out vec4 out_color;

void main()
{
    const ScreenReflection screen =
        screen_reflection(in_world_position, normalize(in_world_normal), normalize(pc.params.xyz), pc.params.w);
    out_color = vec4(mix(vec3(0.25), screen.radiance, screen.confidence), 1.0);
}
