#version 460
#extension GL_GOOGLE_include_directive : require

// Pool meshes seen from the camera (mesh_vertex.glsl).

#include "mesh_vertex.glsl"

void main()
{
    mesh_vertex(pc.frame.view_projection);
}
