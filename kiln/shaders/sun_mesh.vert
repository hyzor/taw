#version 460
#extension GL_GOOGLE_include_directive : require

// Pool meshes seen from the sun, through the shadow map's view (mesh_vertex.glsl): materials' sun transmittance
// shaders (mesh_draw.hpp, HANDBOOK A-044).

#include "mesh_vertex.glsl"

void main()
{
    mesh_vertex(pc.frame.sun_view_projection);
}
