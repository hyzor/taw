#version 460
#extension GL_GOOGLE_include_directive : require

// Sun shadow map: pool mesh positions through the model matrix and the sun's view-projection (frame data). Depth
// only, no fragment shader (HANDBOOK A-040). Same push constants as the lit pipelines (mesh_push.glsl).

#include "frame_data.glsl"
#include "mesh_push.glsl"

layout(location = 0) in vec3 in_position;

void main()
{
    gl_Position = pc.frame.sun_view_projection * (pc.model * vec4(in_position, 1.0));
}
