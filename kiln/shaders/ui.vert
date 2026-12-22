#version 460

// Kiln's own UI batch (PLAN 10.3c): positions are in units of 1/1080 of the target's height from the top-left.
// The push constant carries the target's size in those units, so the same vertices lay out identically at any
// resolution. No depth; the renderer's overlay stage sets viewport and scissor over the swapchain image.

layout(location = 0) in vec2 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec4 in_frame_color;
layout(location = 4) in vec4 in_shape;
layout(location = 5) in vec2 in_kind;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color;
layout(location = 2) flat out vec4 out_frame_color;
layout(location = 3) flat out vec4 out_shape;
layout(location = 4) flat out vec2 out_kind;

layout(push_constant) uniform PushConstants {
    vec2 viewport_units; // x: width in units, y: height in units
} pc;

void main()
{
    // Vulkan NDC: x -1..1 left to right, y -1..1 top to bottom (with the renderer's positive-height viewport).
    const vec2 ndc = vec2((in_position.x / pc.viewport_units.x) * 2.0 - 1.0,
                          (in_position.y / pc.viewport_units.y) * 2.0 - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    out_uv = in_uv;
    out_color = in_color;
    out_frame_color = in_frame_color;
    out_shape = in_shape;
    out_kind = in_kind;
}
