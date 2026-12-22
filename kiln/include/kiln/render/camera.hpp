#pragma once

// Perspective camera and the per-frame data the GPU reads (camera matrices, sun, its shadow matrix and sun occluders,
// time).
//
// Conventions: right-handed world, +Y up. A camera looks along its local -Z with +Y up; `orientation` rotates
// that frame into the world. Projections are reverse-Z with an infinite far plane (the near plane maps to
// depth 1, infinity to 0: matches the depth target cleared to 0 with compare GREATER) and target Vulkan clip
// space, where +Y points down: the projection flips Y so the viewport stays the standard positive-height one.

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kiln {

struct Camera {
    glm::vec3 position{0.0f};
    glm::quat orientation{1.0f, 0.0f, 0.0f, 0.0f};
    float vertical_fov = 1.0471976f; // radians (60°)
    float near_plane = 0.05f;        // metres; there is no far plane
};

// Orientation from yaw (radians around world +Y, 0 = looking along -Z, positive turns left) and pitch
// (radians around the camera's X axis, positive looks up).
[[nodiscard]] glm::quat yaw_pitch_orientation(float yaw, float pitch) noexcept;

[[nodiscard]] glm::mat4 view_matrix(const Camera& camera) noexcept;
// Reverse-Z, infinite far plane, Vulkan clip space (see above). `aspect` is width / height.
[[nodiscard]] glm::mat4 projection_matrix(const Camera& camera, float aspect) noexcept;

inline constexpr std::size_t kMaxSunOccluders = 4; // frame_data.glsl's kMaxSunOccluders

// Per-frame data, read by shaders through a buffer device address (kiln/shaders/frame_data.glsl, std430).
// Every member is 16-byte aligned so the C++ and GLSL layouts are identical.
struct FrameData {
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::mat4 view_projection{1.0f};
    glm::mat4 inverse_view_projection{1.0f};
    glm::vec4 camera_position{0.0f}; // xyz; w unused
    glm::vec4 sun_direction{0.0f, 1.0f, 0.0f, 0.0f}; // xyz: unit vector towards the sun; w unused
    glm::vec4 sun_color{0.0f}; // rgb: linear radiance scale; w unused
    glm::vec4 time{0.0f};      // x: seconds since start; y, z: MeshDraw::ripple's clock now and in the previous
                               // frame, in radians (equal: no motion); w reserved
    glm::mat4 sun_view_projection{1.0f}; // world → sun shadow map clip space (sun_shadow_matrix())
    glm::vec4 shadow{0.0f}; // x: shadow bounds radius, 0 = no sun shadows; y: sun occluder count; z: 1 with ambient occlusion
                            // (set by Renderer::draw_ambient_occlusion()); w reserved
    // The shadow map's second layer, a sharper view near the action (NearShadow). Without one, the matrix above again.
    glm::mat4 sun_near_view_projection{1.0f};
    glm::vec4 shadow_near{0.0f}; // x: the near view's radius, 0 = none; yzw reserved
    std::array<glm::vec4, kMaxSunOccluders> occluder_spheres{}; // xyz: centre, w: radius
    std::array<glm::vec4, kMaxSunOccluders> occluder_glass{};   // rgb: transmittance per diameter, a: IOR
    std::array<glm::vec4, kMaxSunOccluders> occluder_lens{}; // x: softness; yzw: contents colour (SunOccluder)
    // Dynamic reflection probe (PLAN 10.2g): xyz = capture anchor; w = flags (kProbeFlag* below, stored as a
    // float so the field stays a vec4; exact for these small integers).
    glm::vec4 probe_position{0.0f};
    glm::vec4 probe_marble{0.0f};            // xyz: marble centre recorded at capture; w: its radius
    glm::vec4 probe_box_centre{0.0f};        // xyz: fixed parallax-box centre; w: roughness LOD scale
    glm::vec4 probe_box_half_extents{0.0f};  // xyz: per-axis half extents; w: capture travel (rim guard)
    // Temporal anti-aliasing (PLAN 10.2k): world → the clip position where the previous frame's resolved image
    // holds that point. The previous frame's unjittered view_projection with this frame's jitter applied
    // (apply_temporal_jitter()); make_frame_data() sets it to view_projection, i.e. no camera motion.
    glm::mat4 previous_view_projection{1.0f};
    // The projection's sub-pixel jitter in NDC (PLAN 10.2k): xy this frame's, zw the previous frame's (what the
    // previous frame's motion vectors were rasterized with). Both 0 without TAA (make_frame_data()).
    glm::vec4 jitter{0.0f};
};
static_assert(sizeof(FrameData) == (7 * 64) + (11 * 16) + (3 * kMaxSunOccluders * 16),
              "FrameData must match frame_data.glsl");

// probe_position.w flags (PLAN 10.2g). They combine: a transparent draw inside a capture whose previous cube is
// already stale carries enabled|capturing|stale.
inline constexpr float kProbeFlagEnabled = 1.0f;   // the probe holds (or is capturing) a usable image
inline constexpr float kProbeFlagCapturing = 2.0f; // recording into the probe: no scene copies (dummy inputs)
inline constexpr float kProbeFlagStale = 4.0f;     // the marble moved past the trust limit since the capture
// The trust limit (PLAN 10.2g): a capture's marble image is trusted only while the marble's displacement
// from the recorded centre plus that capture's travel stays within this many metres.
inline constexpr float kProbeStaleLimit = 0.10f;

struct SunLight {
    glm::vec3 direction{0.0f, 1.0f, 0.0f}; // towards the sun; normalized by make_frame_data()
    glm::vec3 color{1.0f};
};

// The sphere the sun's shadow map covers (HANDBOOK A-040): every shadow caster and receiver must be inside it, and
// the smaller it is, the sharper the shadows. Radius 0: no sun shadows.
struct ShadowBounds {
    glm::vec3 centre{0.0f};
    float radius = 0.0f;
};

// The part of the shadow bounds drawn again at a higher resolution, around the action: across the sun's direction, the
// square of half side `radius` around `centre`. Radius 0, or not smaller than the shadow bounds': none.
struct NearShadow {
    glm::vec3 centre{0.0f};
    float radius = 0.0f;
    std::uint32_t map_size = 0; // the shadow map's texels per side (Renderer::shadow_map_size()); 0: none
};

// A transparent sphere between the sun and the scene (a glass ball), shading the sun analytically instead of through
// the shadow map (HANDBOOK A-044): lit surfaces behind it get its tinted, lens-focused light. Its mesh should not cast
// a shadow (MeshDraw::casts_shadow = false).
struct SunOccluder {
    glm::vec3 centre{0.0f};
    float radius = 0.0f;
    glm::vec3 transmittance{1.0f}; // light left after crossing one diameter, per channel
    float ior = 1.5f;              // index of refraction, >= 1
    // Extra blur of the shadow's and the focused spot's edges, as a fraction of the radius (0: only the sun disc's,
    // which is sharp). Stands in for the light's real spread (sky, bounce) that makes real glass shadows diffuse.
    float softness = 0.0f;
    // Average colour of what's inside the ball (a marble's swirl ribbons), linear; black: clear. Only the
    // reflection proxy reads it (lighting.glsl's glass_sphere_radiance): the shadow and caustic keep the
    // transmittance above, so a coloured marble still casts a glass-coloured shadow.
    glm::vec3 contents{0.0f};
};

// Orthographic sun view of `bounds`, in Vulkan clip space with reverse-Z: x and y in [-1, 1] across the sphere,
// depth 1 on the sun's side of it and 0 on the far side (nearer the sun is greater, like the main view). Shadow map
// texture coordinates are clip.xy * 0.5 + 0.5. `sun_direction` (towards the sun) must be a unit vector.
[[nodiscard]] glm::mat4 sun_shadow_matrix(glm::vec3 sun_direction, const ShadowBounds& bounds) noexcept;
// Likewise for `near_view`, with the depth range of `bounds`, so casters anywhere in them shade the near view. The view
// moves in whole texels, so the edges of still pieces don't crawl as the centre moves. Both must have a radius,
// `near_view` a size.
[[nodiscard]] glm::mat4 sun_near_shadow_matrix(glm::vec3 sun_direction, const ShadowBounds& bounds,
                                               const NearShadow& near_view) noexcept;

[[nodiscard]] FrameData make_frame_data(const Camera& camera, float aspect, const SunLight& sun, float time_seconds,
                                        const ShadowBounds& shadow = {},
                                        std::span<const SunOccluder> occluders = {},
                                        const NearShadow& near_view = {}) noexcept;

// Temporal anti-aliasing jitter (PLAN 10.2k). The sub-pixel offset, in NDC, for frame `index` of a repeating
// 16-frame Halton (2, 3) sequence: within ±half a pixel of a `width` × `height` target on each axis.
[[nodiscard]] glm::vec2 temporal_jitter(std::uint32_t index, std::uint32_t width, std::uint32_t height) noexcept;
// Shifts the frame's projection by `jitter_ndc` (every projected point moves by it after the perspective
// divide, whatever its depth) and recomputes the inverse view-projection from the jittered matrix, so depth
// reconstruction stays exact. `previous_view_projection` is the previous frame's *unjittered* view_projection
// (the one make_frame_data() returned before this call), or this frame's to mean "no history motion"; it gets
// this frame's jitter too, so a static camera reprojects every pixel onto itself. `previous_jitter_ndc` is the
// jitter the previous frame was rendered with (this frame's after a reset); both are stored in `data.jitter`.
void apply_temporal_jitter(FrameData& data, glm::vec2 jitter_ndc, const glm::mat4& previous_view_projection,
                           glm::vec2 previous_jitter_ndc) noexcept;

} // namespace kiln
