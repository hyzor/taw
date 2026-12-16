#version 460
#extension GL_GOOGLE_include_directive : require

// Motion vectors (kiln/render/motion_vectors.hpp): a dynamic pool mesh at this frame's model, passing each vertex's
// world position under this frame's and the previous frame's model. The fragment shader projects both per
// fragment: interpolating already-projected positions would not give the interpolated point's motion where the
// vertices' depths differ (the perspective divide is nonlinear).

#include "frame_data.glsl"
#include "motion_push.glsl"

layout(location = 0) in vec3 in_position;

layout(location = 0) out vec3 out_world_position;
layout(location = 1) out vec3 out_previous_world_position;

// The same expression and inputs as mesh_vertex.glsl, which is invariant too: equal depth, so the pass's
// GREATER_OR_EQUAL test keeps exactly the visible part of the object.
invariant gl_Position;

void main()
{
    const vec4 world = pc.model * vec4(in_position, 1.0);
    out_world_position = world.xyz;
    out_previous_world_position = vec4(in_position, 1.0) * pc.previous_rows;
    gl_Position = pc.frame.view_projection * world;
}
