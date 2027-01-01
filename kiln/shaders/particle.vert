#version 460
#extension GL_GOOGLE_include_directive : require

// One camera-facing quad per particle (kiln/render/particles.hpp), two triangles from gl_VertexIndex, no vertex buffer. A
// streak is the quad drawn out along its motion as seen on screen.

#include "frame_data.glsl"

struct Sprite { // kiln::ParticleSprite
    vec3 position;
    float size;
    vec3 streak;
    float twinkle;
    vec4 color;
};

layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Sprites {
    Sprite sprites[];
};

layout(push_constant) uniform Push {
    FrameData frame;
    Sprites list;
    float height; // of the target, in pixels
} pc;

layout(location = 0) out vec2 out_corner; // -1..1 across the quad
layout(location = 1) out vec4 out_color;
layout(location = 2) flat out float out_twinkle;

const vec2 kCorners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
const float kMinPixels = 1.0; // a smaller sprite would fall between pixel centres and blink

void main()
{
    const Sprite sprite = pc.list.sprites[gl_InstanceIndex];
    const vec2 corner = kCorners[gl_VertexIndex];
    vec3 centre = (pc.frame.view * vec4(sprite.position, 1.0)).xyz;

    // Kept at least kMinPixels, dimmed by the area that adds: the light it gives stays the same.
    const float pixel = 2.0 * max(-centre.z, 0.0) / (abs(pc.frame.projection[1][1]) * pc.height); // metres across one there
    const float size = max(sprite.size, kMinPixels * pixel);
    const vec2 streak = (mat3(pc.frame.view) * sprite.streak).xy;
    const float streak_length = length(streak);
    const float area = size * (size + 0.5 * streak_length);
    const float dim = area > 0.0 ? sprite.size * (sprite.size + 0.5 * streak_length) / area : 0.0;
    const vec2 along = streak_length > 1e-6 ? streak / streak_length : vec2(1.0, 0.0);
    const vec2 across = vec2(-along.y, along.x);
    centre.xy += (along * corner.x * (size + 0.5 * streak_length)) + (across * corner.y * size);

    vec4 clip = pc.frame.projection * vec4(centre, 1.0);
    clip.xy -= pc.frame.jitter.xy * clip.w;
    gl_Position = clip;
    out_corner = corner;
    out_color = sprite.color * dim;
    out_twinkle = sprite.twinkle;
}
