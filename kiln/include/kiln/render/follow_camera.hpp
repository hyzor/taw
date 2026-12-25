#pragma once

// A third-person camera that follows a target point (HANDBOOK A-050): a set heading, pitch and distance, with the
// point it looks at (the focus) chasing the target through a critically damped spring: it settles as fast as it can
// without overshooting, and reacts to sudden moves (a bump, a collision) smoothly. Horizontal and vertical motion have
// their own stiffness, so the view can track steering closely while slopes and hops don't bob it. Below a floor height
// the focus stops following down, so a fall is watched from above.
//
// Framing from the target's velocity (off by default): while the target moves towards the camera, against its heading,
// the camera blends to a steeper pitch and another offset and aims ahead of it (a capped look-ahead added to the focus
// spring's aim), so what lies behind the target stays in view (HANDBOOK A-052, G-024, G-025). Driven by a smoothed
// copy of the target's velocity, so collisions don't jerk it. Both are
// smoothed by springs of their own. The camera never turns by itself: the heading is the caller's, who may turn it
// round the target by setting settings().yaw before each update() (unwrapped: the blend between ticks is linear), and
// tilt it by settings().tilt, which adds to the pitch of either framing.
//
// Updated once per simulation tick and interpolated between ticks for rendering, like FlyCamera. The springs are solved
// exactly for each tick (for a target that holds still during it), so the motion is the same at any tick rate.

#include "kiln/render/camera.hpp"

#include <glm/vec3.hpp>

#include <limits>

namespace kiln {

struct FollowSettings {
    float yaw = 0.0f;   // radians around world +Y, 0 = looking along -Z (yaw_pitch_orientation's convention)
    float pitch = 0.0f; // radians, negative looks down
    float tilt = 0.0f;  // the caller's own, added to `pitch` and `back_pitch`; the camera swings round the focus
    // From the focus to the camera, in camera space (the camera looks along -Z, so +Z is behind it).
    glm::vec3 offset{0.0f, 0.0f, 5.0f};
    // Spring stiffness (1/s): the focus lags a target moving at speed v by 2 v / stiffness, and after a jump it has
    // covered ~60 % of the way after 1 / stiffness seconds and ~95 % after 5 / stiffness.
    float horizontal_stiffness = 10.0f;
    float vertical_stiffness = 4.0f;
    float floor = std::numeric_limits<float>::lowest(); // the focus never goes below this height
    // Look-ahead while backing up: the focus aims `lead_time` seconds ahead along the target's (smoothed) horizontal
    // velocity, at most `max_lead` metres (0 = off), scaled by the backing-up framing, so there is none moving forward.
    // The focus spring trails a moving aim by 2 / horizontal_stiffness seconds; a lead_time near that keeps the target
    // centred instead of trailing.
    float lead_time = 0.0f;
    float max_lead = 0.0f;
    // Backing up: moving towards the camera at `back_speed` m/s or faster (0 = off) blends the pitch and offset fully
    // to these, with `back_stiffness`; slower blends partly.
    float back_speed = 0.0f;
    float back_pitch = 0.0f;
    glm::vec3 back_offset{0.0f, 0.0f, 5.0f};
    float back_stiffness = 3.0f;
    // The framing (look-ahead and backing-up) follows the target's velocity smoothed at this rate (1/s; 0 = raw), so a
    // collision's one-tick stop or bounce doesn't jerk it.
    float velocity_smoothing = 4.0f;
};

class FollowCamera {
public:
    explicit FollowCamera(const FollowSettings& settings = {}) noexcept
        : settings_{settings},
          yaw_{settings.yaw},
          previous_yaw_{settings.yaw},
          tilt_{settings.tilt},
          previous_tilt_{settings.tilt}
    {
    }

    // Jumps to `target` at rest, without interpolating from the old focus (a respawn).
    void place(const glm::vec3& target) noexcept;

    // Advances the focus one tick of `dt` seconds towards `target`, moving at `target_velocity` (for the framing).
    void update(const glm::vec3& target, float dt, const glm::vec3& target_velocity = glm::vec3{0.0f}) noexcept;

    // The camera between the previous tick (alpha 0) and the current one (alpha 1). `base` supplies the lens (field
    // of view, near plane); position and orientation are replaced.
    [[nodiscard]] Camera interpolated(float alpha, const Camera& base = {}) const noexcept;

    // The camera for a given focus, with the current look-ahead and framing.
    [[nodiscard]] Camera at(const glm::vec3& focus, const Camera& base = {}) const noexcept;

    [[nodiscard]] const glm::vec3& focus() const noexcept { return focus_; }
    [[nodiscard]] const glm::vec3& velocity() const noexcept { return velocity_; }
    [[nodiscard]] const glm::vec3& lead() const noexcept { return lead_; }  // horizontal look-ahead of the aim
    [[nodiscard]] float framing() const noexcept { return framing_; }        // 0 = normal, 1 = backing up
    // The pitch the camera looks down at now: between settings().pitch and back_pitch, by the framing, and the tilt.
    [[nodiscard]] float pitch() const noexcept;
    [[nodiscard]] const FollowSettings& settings() const noexcept { return settings_; }
    // For tuning while running (a debug panel): the next update() and interpolated() use what is set.
    [[nodiscard]] FollowSettings& settings() noexcept { return settings_; }

private:
    [[nodiscard]] Camera compose(const glm::vec3& focus, float yaw, float tilt, float framing,
                                 const Camera& base) const noexcept;

    FollowSettings settings_;
    float yaw_ = 0.0f; // the heading at the last tick, and at the one before
    float previous_yaw_ = 0.0f;
    float tilt_ = 0.0f; // likewise
    float previous_tilt_ = 0.0f;
    glm::vec3 focus_{0.0f};
    glm::vec3 previous_focus_{0.0f};
    glm::vec3 velocity_{0.0f};
    glm::vec3 lead_{0.0f};
    glm::vec3 smoothed_velocity_{0.0f};
    float framing_ = 0.0f;
    float previous_framing_ = 0.0f;
    float framing_velocity_ = 0.0f;
};

} // namespace kiln
