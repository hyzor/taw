#version 460

// A particle: brightest in the middle, soft to the edge. Premultiplied: rgb adds light, a blocks what is behind.

layout(location = 0) in vec2 in_corner;
layout(location = 1) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    const float inside = max(1.0 - dot(in_corner, in_corner), 0.0);
    out_color = in_color * (inside * inside);
}
