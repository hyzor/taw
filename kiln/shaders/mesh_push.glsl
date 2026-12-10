// Per-draw push constants for pool meshes. Mirrors kiln::MeshPushConstants (renderer.cpp): keep both in sync.

layout(push_constant, std430) uniform MeshPush {
    mat4 model;
    vec4 color;      // linear albedo (rgb), multiplied with the vertex color
    FrameData frame; // per-frame data (frame_data.glsl)
} pc;
