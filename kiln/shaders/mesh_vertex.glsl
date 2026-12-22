// The vertex stage shared by mesh.vert (camera view) and sun_mesh.vert (sun view, for the sun transmittance map):
// pool meshes (kiln::Vertex) with a per-draw model matrix and color in push constants. Outputs world-space position
// and normal for lighting, the object-space position for materials that generate their pattern in object space
// (procedural wood, glass), and the vertex uv for materials that read it (any meaning is the material's own).

#include "frame_data.glsl"
#include "mesh_push.glsl"
#include "ripple.glsl"

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color;

layout(location = 0) out vec3 out_world_position;
layout(location = 1) out vec3 out_world_normal;
layout(location = 2) out vec4 out_color;
layout(location = 3) out vec3 out_object_position;
layout(location = 4) out vec2 out_uv;

// Invariant, as in motion.vert: the TAA motion pass redraws dynamic meshes with the same expression and must get
// the same depth (kiln/render/motion_vectors.hpp).
invariant gl_Position;

void mesh_vertex(mat4 view_projection)
{
    const float ripple = unpack_ripple(pc.ripple);
    const vec3 origin = pc.model[3].xyz;
    const vec4 world = pc.model * vec4(ripple_position(in_position, ripple, origin, pc.frame.time.y), 1.0);
    // Inverse-transpose keeps normals perpendicular under non-uniform scale; per vertex, it is cheap enough.
    out_world_normal = transpose(inverse(mat3(pc.model))) *
                       ripple_normal(in_normal, in_position, ripple, origin, pc.frame.time.y);
    out_world_position = world.xyz;
    out_color = in_color * pc.color;
    out_object_position = in_position;
    out_uv = in_uv;
    gl_Position = view_projection * world;
}
