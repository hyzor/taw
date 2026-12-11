#version 460
#extension GL_GOOGLE_include_directive : require

// Self-test material for the transparent pass (scene_color.hpp): writes the scene color copy at its own pixel (rgb)
// and the scene depth there as a view distance (a), so a transparent draw over the opaque scene must reproduce the
// opaque image exactly and report the opaque surfaces' distance. With params.w > 0 it writes params.rgb instead: a
// marker for depth-test checks.

#include "lighting.glsl"
#include "scene_inputs.glsl"

layout(location = 0) out vec4 out_color;

void main()
{
    if (pc.params.w > 0.0) {
        out_color = vec4(pc.params.rgb, 0.0);
        return;
    }
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const vec2 uv = gl_FragCoord.xy / vec2(textureSize(scene_color, 0));
    out_color = vec4(texelFetch(scene_color, pixel, 0).rgb, view_depth(scene_depth_at(uv)));
}
