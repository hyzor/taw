#version 460
#extension GL_GOOGLE_include_directive : require

// Motion vectors (kiln/render/motion_vectors.hpp): a dynamic pool mesh at this frame's model, passing each vertex's
// world position under this frame's and the previous frame's model. The fragment shader projects both per
// fragment: interpolating already-projected positions would not give the interpolated point's motion where the
// vertices' depths differ (the perspective divide is nonlinear).

#include "frame_data.glsl"
#include "motion_push.glsl"
#include "ripple.glsl"

layout(location = 0) in vec3 in_position;

layout(location = 0) out vec3 out_world_position;
layout(location = 1) out vec3 out_previous_world_position;

// The same expression and inputs as mesh_vertex.glsl, which is invariant too: equal depth, so the pass's
// GREATER_OR_EQUAL test keeps exactly the visible part of the object.
invariant gl_Position;

void main()
{
    const float ripple = unpack_ripple(pc.identity >> 16u);
    const vec3 origin = pc.model[3].xyz;
    const vec3 previous_origin = vec3(pc.previous_rows[0].w, pc.previous_rows[1].w, pc.previous_rows[2].w);
    const vec4 world = pc.model * vec4(ripple_position(in_position, ripple, origin, pc.frame.time.y), 1.0);
    out_world_position = world.xyz;
    out_previous_world_position =
        vec4(ripple_position(in_position, ripple, previous_origin, pc.frame.time.z), 1.0) * pc.previous_rows;
    gl_Position = pc.frame.view_projection * world;
}
