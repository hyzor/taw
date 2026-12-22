#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_multiview : require

// Sun shadow map: pool mesh positions through the model matrix and the sun's view-projection (frame data). Depth
// only, no fragment shader (HANDBOOK A-040). Multiview: layer 0 the whole shadow bounds,
// layer 1 the near view. Same push constants as the lit pipelines (mesh_push.glsl).

#include "frame_data.glsl"
#include "mesh_push.glsl"
#include "ripple.glsl"

layout(location = 0) in vec3 in_position;

void main()
{
    const vec3 position =
        ripple_position(in_position, unpack_ripple(pc.ripple), pc.model[3].xyz, pc.frame.time.y);
    const mat4 view_projection = gl_ViewIndex == 0 ? pc.frame.sun_view_projection : pc.frame.sun_near_view_projection;
    gl_Position = view_projection * (pc.model * vec4(position, 1.0));
}
