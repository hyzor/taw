#version 460

// Fullscreen triangle generated from gl_VertexIndex; draw with 3 vertices, no vertex buffer.
// Used by post-processing passes (tonemapping and later effects).

layout(location = 0) out vec2 out_uv;

void main()
{
    out_uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(out_uv * 2.0 - 1.0, 0.0, 1.0);
}
