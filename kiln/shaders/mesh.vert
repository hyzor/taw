#version 460
#extension GL_GOOGLE_include_directive : require

// Pool meshes (kiln::Vertex) with a per-draw model matrix and color in push constants; camera from the per-frame
// data. Outputs world-space position and normal for lighting, and the object-space position for materials that
// generate their pattern in object space (procedural wood, glass).

#include "frame_data.glsl"
#include "mesh_push.glsl"

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color;

layout(location = 0) out vec3 out_world_position;
layout(location = 1) out vec3 out_world_normal;
layout(location = 2) out vec4 out_color;
layout(location = 3) out vec3 out_object_position;

void main()
{
    const vec4 world = pc.model * vec4(in_position, 1.0);
    // Inverse-transpose keeps normals perpendicular under non-uniform scale; per vertex, it is cheap enough.
    out_world_normal = transpose(inverse(mat3(pc.model))) * in_normal;
    out_world_position = world.xyz;
    out_color = in_color * pc.color;
    out_object_position = in_position;
    gl_Position = pc.frame.view_projection * world;
}
