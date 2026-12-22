#version 460
#extension GL_GOOGLE_include_directive : require

// Motion vectors (kiln/render/motion_vectors.hpp): rg = this pixel minus where its surface point was in the previous
// frame (pixels), b = the object's own motion (pixels; or a sentinel), a = the object's identity.

#include "frame_data.glsl"
#include "motion_push.glsl"

layout(location = 0) in vec3 world_position;
layout(location = 1) in vec3 previous_world_position;

layout(location = 0) out vec4 out_motion;

const float kMotionInvalid = -2.0; // kiln::kMotionInvalid: no valid previous position
const float kUnknownOwnMotion = 60000.0; // the camera-only position isn't drawn either: treat as moving (FP16 max 65504)

// The previous frame drew the point: in front of its camera and not nearer than its near plane (reverse-Z depth
// z / w above 1), as taa_resolve.frag tests for the camera path.
bool drawn(vec4 clip)
{
    return clip.w > 0.0 && clip.z <= clip.w;
}

vec2 to_pixels(vec4 clip, vec2 size)
{
    return ((clip.xy / clip.w) * 0.5 + 0.5) * size;
}

void main()
{
    const vec2 size = vec2(float(pc.packed_size & 0xFFFFu), float(pc.packed_size >> 16u));
    const float identity = float(pc.identity & 0xFFFFu);
    const vec4 previous_clip = pc.frame.previous_view_projection * vec4(previous_world_position, 1.0);
    if (!drawn(previous_clip)) {
        out_motion = vec4(0.0, 0.0, kMotionInvalid, identity);
        return;
    }
    const vec2 previous_pixel = to_pixels(previous_clip, size);
    // Where the camera alone would have put this point: the slice-1 reprojection of a still surface.
    const vec4 camera_clip = pc.frame.previous_view_projection * vec4(world_position, 1.0);
    const float own = drawn(camera_clip) ? length(to_pixels(camera_clip, size) - previous_pixel) : kUnknownOwnMotion;
    out_motion = vec4(gl_FragCoord.xy - previous_pixel, own, identity);
}
