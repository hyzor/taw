// Per-draw push constants for pool meshes. Mirrors kiln::MeshPushConstants (mesh_draw.cpp): keep both in sync.

layout(push_constant, std430) uniform MeshPush {
    mat4 model;
    vec4 color;      // linear albedo (rgb), multiplied with the vertex color
    vec4 params;     // material-specific (MeshDraw::params); unused by lit.frag
    float roughness; // perceptual, 0..1
    float metallic;  // 0..1
    FrameData frame; // per-frame data (frame_data.glsl)
    uint ripple;     // cloth: unpack_ripple() (ripple.glsl)
} pc;
