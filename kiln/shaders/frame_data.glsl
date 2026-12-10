// Per-frame data (camera, sun, time), read through a buffer device address passed in push constants.
// Mirrors kiln::FrameData (kiln/render/camera.hpp): keep both in sync.

#extension GL_EXT_buffer_reference : require

layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer FrameData {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 camera_position; // xyz
    vec4 sun_direction;   // xyz: unit vector towards the sun
    vec4 sun_color;       // rgb: linear radiance scale
    vec4 time;            // x: seconds since start
};
