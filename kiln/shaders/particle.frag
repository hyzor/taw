#version 460

// A particle: brightest in the middle, soft to the edge; a dot, or a twinkle with four thin rays along the quad's axes. Premultiplied: rgb adds light, a blocks what is behind.

layout(location = 0) in vec2 in_corner;
layout(location = 1) in vec4 in_color;
layout(location = 2) flat in float in_twinkle;

layout(location = 0) out vec4 out_color;

void main()
{
    const float inside = max(1.0 - dot(in_corner, in_corner), 0.0);
    const float dot_light = inside * inside;
    // Inside an astroid, whose four points reach the quad's edges.
    const float rays = min(1.6 * max(1.0 - sqrt(abs(in_corner.x)) - sqrt(abs(in_corner.y)), 0.0), 1.0);
    out_color = in_color * mix(dot_light, rays, in_twinkle);
}
