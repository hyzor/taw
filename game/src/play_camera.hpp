#pragma once

// Where the player's camera stands, the same on every level (user, 2026-12-24; G-113): shared by the game's follow
// camera and the course generator, which checks that no piece hides the marble from it.

#include <glm/vec3.hpp>

#include <cmath>

namespace taw {

// Offsets are from the marble in camera space (the camera looks along -Z); pitches in radians, looking down.
inline constexpr float kCameraPitch = -0.57f; // 33°
inline constexpr glm::vec3 kCameraOffset{0.0f, 1.1f, 9.3f};
// While the marble rolls towards the camera (A-052): steeper, from a little further back.
inline constexpr float kCameraBackPitch = -0.70f; // 40°
inline constexpr glm::vec3 kCameraBackOffset{0.0f, 1.1f, 10.8f};

// From the marble to the camera in a level with heading 0.
[[nodiscard]] inline glm::vec3 to_camera(float pitch, const glm::vec3& offset) noexcept
{
    const float c = std::cos(pitch);
    const float s = std::sin(pitch);
    return {offset.x, (offset.y * c) - (offset.z * s), (offset.y * s) + (offset.z * c)};
}

} // namespace taw
