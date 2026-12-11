#pragma once

// A third-person camera that follows a target point (HANDBOOK A-050): a fixed heading, pitch and distance, with the
// point it looks at (the focus) chasing the target through a critically damped spring: it settles as fast as it can
// without overshooting, and reacts to sudden moves (a bump, a collision) smoothly. Horizontal and vertical motion have
// their own stiffness, so the view can track steering closely while slopes and hops don't bob it. Below a floor height
// the focus stops following down, so a fall is watched from above.
//
// Updated once per simulation tick and interpolated between ticks for rendering, like FlyCamera. The spring is solved
// exactly for each tick (for a target that holds still during it), so the motion is the same at any tick rate.

#include "kiln/render/camera.hpp"

#include <glm/vec3.hpp>

#include <limits>

namespace kiln {

struct FollowSettings {
    float yaw = 0.0f;   // radians around world +Y, 0 = looking along -Z (yaw_pitch_orientation's convention)
    float pitch = 0.0f; // radians, negative looks down
    // From the focus to the camera, in camera space (the camera looks along -Z, so +Z is behind it).
    glm::vec3 offset{0.0f, 0.0f, 5.0f};
    // Spring stiffness (1/s): the focus lags a target moving at speed v by 2 v / stiffness, and after a jump it has
    // covered ~60 % of the way after 1 / stiffness seconds and ~95 % after 5 / stiffness.
    float horizontal_stiffness = 10.0f;
    float vertical_stiffness = 4.0f;
    float floor = std::numeric_limits<float>::lowest(); // the focus never goes below this height
};

class FollowCamera {
public:
    explicit FollowCamera(const FollowSettings& settings = {}) noexcept : settings_{settings} {}

    // Jumps to `target` at rest, without interpolating from the old focus (a respawn).
    void place(const glm::vec3& target) noexcept;

    // Advances the focus one tick of `dt` seconds towards `target`.
    void update(const glm::vec3& target, float dt) noexcept;

    // The camera between the previous tick (alpha 0) and the current one (alpha 1). `base` supplies the lens (field
    // of view, near plane); position and orientation are replaced.
    [[nodiscard]] Camera interpolated(float alpha, const Camera& base = {}) const noexcept;

    // The camera for a given focus (no smoothing).
    [[nodiscard]] Camera at(const glm::vec3& focus, const Camera& base = {}) const noexcept;

    [[nodiscard]] const glm::vec3& focus() const noexcept { return focus_; }
    [[nodiscard]] const glm::vec3& velocity() const noexcept { return velocity_; }
    [[nodiscard]] const FollowSettings& settings() const noexcept { return settings_; }

private:
    FollowSettings settings_;
    glm::vec3 focus_{0.0f};
    glm::vec3 previous_focus_{0.0f};
    glm::vec3 velocity_{0.0f};
};

} // namespace kiln
