// Inputs of reflective and transparent materials (MaterialPass::Reflective / ::Transparent, HANDBOOK A-043, A-062):
// the copies of the scene drawn before them (sky and opaque meshes, plus the reflective ones for the transparent
// pass) and its depth, bindings 5 and 6 of the lit set, pushed only for those passes. Include after lighting.glsl
// (or frame_data.glsl and mesh_push.glsl): the helpers read pc.frame.

layout(set = 0, binding = 5) uniform sampler2D scene_color; // HDR, linear; bilinear, clamped
layout(set = 0, binding = 6) uniform sampler2D scene_depth; // depth copy, reverse-Z, infinite far plane: 0 = sky

// True while recording into the reflection probe (PLAN 10.2g): bindings 5-6 hold dummy 1x1 copies, not the
// scene, so nothing may sample them; reflective and transparent shaders take their no-scene fallback instead.
bool probe_capturing()
{
    return (uint(pc.frame.probe_position.w) & 2u) != 0u;
}

// Screen position of the world point `p`: xy = UV across the target (0..1, origin top left, as gl_FragCoord / size),
// z = reverse-Z depth, w = clip w (the distance in front of the camera along its view axis; <= 0 behind it).
vec4 project_to_screen(vec3 p)
{
    const vec4 clip = pc.frame.view_projection * vec4(p, 1.0);
    return vec4(clip.xy / clip.w * 0.5 + 0.5, clip.z / clip.w, clip.w);
}

// The scene's depth at `uv` (nearest texel, clamped to the target).
float scene_depth_at(vec2 uv)
{
    const ivec2 size = textureSize(scene_depth, 0);
    const ivec2 texel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    return texelFetch(scene_depth, texel, 0).r;
}

// Distance along the camera's view axis of a reverse-Z depth: near / depth (camera.cpp's infinite projection keeps
// the near plane in projection[3][2]). The sky (depth 0) is returned as 1e30.
float view_depth(float depth)
{
    return depth > 0.0 ? pc.frame.projection[3][2] / depth : 1e30;
}
