#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test backdrop for glass.frag (game/src/tests/glass.cpp): an opaque, unlit material whose color is a known,
// smooth function of the world position, so the test knows what any point behind the marble looks like. Mirrored by
// backdrop_color() in game/src/tests/glass.cpp. params.x scales the color (0: a black backdrop).

#include "frame_data.glsl"
#include "mesh_push.glsl"

layout(location = 0) in vec3 in_world_position;

layout(location = 0) out vec4 out_color;

void main()
{
    const vec3 p = in_world_position;
    out_color = vec4(pc.params.x * vec3(0.4 + 0.1 * p.x, 0.5 + 0.1 * p.y, 0.3 + 0.02 * p.z), 1.0);
}
