#version 460

// Placeholder for the tonemap pass (Step 4.3): fills the screen with the pushed color and a slight vertical
// gradient, which shows the pipeline runs. Step 4.4 replaces it with AgX tonemapping of the HDR target.

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(push_constant) uniform PushConstants {
    vec4 color;
} pc;

void main()
{
    out_color = vec4(pc.color.rgb * mix(1.15, 0.85, in_uv.y), pc.color.a);
}
