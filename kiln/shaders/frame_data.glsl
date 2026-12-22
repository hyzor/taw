// Per-frame data (camera, sun, its shadow and sun occluders, time), read through a buffer device address passed in push constants.
// Mirrors kiln::FrameData (kiln/render/camera.hpp): keep both in sync.

#extension GL_EXT_buffer_reference : require

const int kMaxSunOccluders = 4; // kiln::kMaxSunOccluders

layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer FrameData {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 camera_position; // xyz
    vec4 sun_direction;   // xyz: unit vector towards the sun
    vec4 sun_color;       // rgb: linear radiance scale
    vec4 time;            // x: seconds since start; y, z: the ripple clock now and in the previous frame (radians)
    mat4 sun_view_projection; // world → sun shadow map clip space (reverse-Z, uv = xy * 0.5 + 0.5)
    vec4 shadow;          // x: shadow bounds radius, 0 = no sun shadows; y: sun occluder count; z: 1 when screen_occlusion is bound
    mat4 sun_near_view_projection; // the shadow map's near layer; without one, sun_view_projection
    vec4 shadow_near;     // x: the near layer's radius, 0 = none
    vec4 occluder_spheres[kMaxSunOccluders]; // xyz: centre, w: radius
    vec4 occluder_glass[kMaxSunOccluders];   // rgb: light left after one diameter, a: index of refraction
    vec4 occluder_lens[kMaxSunOccluders];    // x: softness, yzw: contents colour (SunOccluder)
    vec4 probe_position;         // xyz: reflection-probe capture anchor; w: flags (1 enabled, 2 capturing, 4 stale)
    vec4 probe_marble;           // xyz: marble centre recorded at capture; w: its radius
    vec4 probe_box_centre;       // xyz: fixed parallax-box centre; w: roughness LOD scale
    vec4 probe_box_half_extents; // xyz: per-axis half extents; w: capture travel (rim guard)
    mat4 previous_view_projection; // world → clip where the previous resolved frame holds the point (TAA)
    vec4 jitter;                   // NDC sub-pixel jitter: xy this frame's, zw the previous frame's (TAA)
};
