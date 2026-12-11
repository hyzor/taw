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
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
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
    glm::vec4 time{0.0f};      // x: seconds since start; yzw reserved
    glm::mat4 sun_view_projection{1.0f}; // world → sun shadow map clip space (sun_shadow_matrix())
    glm::vec4 shadow{0.0f}; // x: shadow bounds radius, 0 = no sun shadows; y: sun occluder count; zw reserved
    std::array<glm::vec4, kMaxSunOccluders> occluder_spheres{}; // xyz: centre, w: radius
    std::array<glm::vec4, kMaxSunOccluders> occluder_glass{};   // rgb: transmittance per diameter, a: IOR
    std::array<glm::vec4, kMaxSunOccluders> occluder_lens{}; // x: smallest magnification (max_focus), y: softness
};
static_assert(sizeof(FrameData) == (5 * 64) + (5 * 16) + (3 * kMaxSunOccluders * 16),
              "FrameData must match frame_data.glsl");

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

// A transparent sphere between the sun and the scene (a glass ball), shading the sun analytically instead of through
// the shadow map (HANDBOOK A-044): lit surfaces behind it get its tinted, lens-focused light. Its mesh should not cast
// a shadow (MeshDraw::casts_shadow = false).
struct SunOccluder {
    glm::vec3 centre{0.0f};
    float radius = 0.0f;
    glm::vec3 transmittance{1.0f}; // light left after crossing one diameter, per channel
    float ior = 1.5f;              // index of refraction, >= 1
    // Largest brightening by the lens (1 / m²), 0: as focused as the sun disc allows. A real ball focuses sunlight to
    // tens of times its brightness, a spot that saturates to a featureless blob; a cap of ~1.5 spreads the light over
    // most of the shadow, so the transmittance map's pattern (e.g. a marble's swirl) stays readable.
    float max_focus = 0.0f;
    // Extra blur of the shadow's and the focused spot's edges, as a fraction of the radius (0: only the sun disc's,
    // which is sharp). Stands in for the light's real spread (sky, bounce) that makes real glass shadows diffuse.
    float softness = 0.0f;
};

// Orthographic sun view of `bounds`, in Vulkan clip space with reverse-Z: x and y in [-1, 1] across the sphere,
// depth 1 on the sun's side of it and 0 on the far side (nearer the sun is greater, like the main view). Shadow map
// texture coordinates are clip.xy * 0.5 + 0.5. `sun_direction` (towards the sun) must be a unit vector.
[[nodiscard]] glm::mat4 sun_shadow_matrix(glm::vec3 sun_direction, const ShadowBounds& bounds) noexcept;

[[nodiscard]] FrameData make_frame_data(const Camera& camera, float aspect, const SunLight& sun, float time_seconds,
                                        const ShadowBounds& shadow = {},
                                        std::span<const SunOccluder> occluders = {}) noexcept;

} // namespace kiln
