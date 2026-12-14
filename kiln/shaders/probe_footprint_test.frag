#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test material for probe footprint sampling (HANDBOOK G-047): outputs probe_reflection() along a ray
// that rotates about Y by params.x radians per screen pixel (centred on +Z at the 65x65 test extent's centre
// pixel) at roughness params.y, so a test can give the centre pixel a wide anisotropic footprint -- the
// direction sweeping many probe texels per pixel horizontally, none vertically, as on a peg's side -- or a
// magnifying one, and read back how much of the captured scene the footprint averaged in.

#include "lighting.glsl"

layout(location = 0) in vec3 in_world_position;
layout(location = 1) in vec3 in_world_normal;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    const float angle = (gl_FragCoord.x - 32.5) * pc.params.x;
    const vec3 r = vec3(sin(angle), 0.0, cos(angle));
    out_color = vec4(probe_reflection(in_world_position, r, pc.params.y), 1.0);
}
