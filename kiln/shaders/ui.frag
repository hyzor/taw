#version 460

// Kiln's own UI batch (PLAN 10.3c): glyph coverage comes from the R8 font atlas; solid panels carry a negative u to
// skip sampling. Output is premultiplied linear RGBA for the overlay stage's blend into the sRGB swapchain image.

layout(set = 0, binding = 0) uniform sampler2D atlas;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;
layout(location = 0) out vec4 out_color;

void main()
{
    const float coverage = in_uv.x < 0.0 ? 1.0 : texture(atlas, in_uv).r;
    const float alpha = in_color.a * coverage;
    out_color = vec4(in_color.rgb * alpha, alpha);
}
