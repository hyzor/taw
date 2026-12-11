#version 460
#extension GL_GOOGLE_include_directive : require

// Self test sun transmittance shader: over a disc of radius params.x around the model's origin, seen from the sun,
// lets through params.yzw where the point lies more than 0.1 radius to the disc's -X side (off its centre, so
// filtered lookups there are unambiguous) and everything elsewhere. Only the sun-facing
// side writes (cull none, so each texel is filtered once).

#include "frame_data.glsl"
#include "mesh_push.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;

layout(location = 0) out vec4 out_transmittance;

void main()
{
    const vec3 l = pc.frame.sun_direction.xyz;
    if (dot(in_world_normal, l) <= 0.0) {
        discard;
    }
    vec3 lateral = in_world_position - pc.model[3].xyz;
    lateral -= dot(lateral, l) * l;
    if (length(lateral) > pc.params.x) {
        discard;
    }
    out_transmittance = vec4(lateral.x < -0.1 * pc.params.x ? pc.params.yzw : vec3(1.0), 1.0);
}
