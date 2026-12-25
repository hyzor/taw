#include "kiln/render/follow_camera.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace kiln {
namespace {

// One tick of a critically damped spring pulling `x` towards a fixed `target` with stiffness `omega`, solved exactly:
// x(t) = target + (c1 + c2 t) e^(-omega t), so the result doesn't depend on how the time is split into ticks.
void spring_step(float& x, float& v, float target, float omega, float dt) noexcept
{
    const float offset = x - target;
    const float decay = std::exp(-omega * dt);
    const float change = (v + (omega * offset)) * dt;
    v = (v - (omega * change)) * decay;
    x = target + ((offset + change) * decay);
}

} // namespace

void FollowCamera::place(const glm::vec3& target) noexcept
{
    focus_ = previous_focus_ = {target.x, std::max(target.y, settings_.floor), target.z};
    yaw_ = previous_yaw_ = settings_.yaw;
    tilt_ = previous_tilt_ = settings_.tilt;
    velocity_ = glm::vec3{0.0f};
    lead_ = smoothed_velocity_ = glm::vec3{0.0f};
    framing_ = previous_framing_ = framing_velocity_ = 0.0f;
}

void FollowCamera::update(const glm::vec3& target, float dt, const glm::vec3& target_velocity) noexcept
{
    previous_focus_ = focus_;
    previous_framing_ = framing_;
    previous_yaw_ = yaw_;
    yaw_ = settings_.yaw;
    previous_tilt_ = tilt_;
    tilt_ = settings_.tilt;

    // The framing follows a smoothed copy of the target's horizontal velocity, so a collision (top speed to a dead
    // stop, or a bounce back, in one tick) eases it instead of jerking it (HANDBOOK G-025).
    const glm::vec3 horizontal{target_velocity.x, 0.0f, target_velocity.z};
    if (settings_.velocity_smoothing > 0.0f) {
        smoothed_velocity_ += (horizontal - smoothed_velocity_) * (1.0f - std::exp(-settings_.velocity_smoothing * dt));
    } else {
        smoothed_velocity_ = horizontal;
    }

    float framing_target = 0.0f;
    if (settings_.back_speed > 0.0f) {
        // The camera's forward on the ground (yaw_pitch_orientation's convention: yaw 0 looks along -Z).
        const glm::vec3 forward{-std::sin(settings_.yaw), 0.0f, -std::cos(settings_.yaw)};
        framing_target = std::clamp(-glm::dot(smoothed_velocity_, forward) / settings_.back_speed, 0.0f, 1.0f);
    }
    spring_step(framing_, framing_velocity_, framing_target, settings_.back_stiffness, dt);
    framing_ = std::clamp(framing_, 0.0f, 1.0f); // critically damped, but a target change mid-motion can overshoot

    // The look-ahead moves the point the focus spring aims at (no spring of its own: two springs settling in opposite
    // directions made the camera lurch and creep back on a stop, G-024), and only while backing up, scaled by the
    // framing: there it cancels the focus spring's lag so the target sits higher on screen. Rolling forward there is
    // none, so a hard stop ahead behaves like the plain follow (G-025).
    lead_ = smoothed_velocity_ * (settings_.lead_time * framing_);
    if (const float length = glm::length(lead_); length > settings_.max_lead) {
        lead_ *= settings_.max_lead / length; // max_lead 0: no look-ahead
    }

    spring_step(focus_.x, velocity_.x, target.x + lead_.x, settings_.horizontal_stiffness, dt);
    spring_step(focus_.z, velocity_.z, target.z + lead_.z, settings_.horizontal_stiffness, dt);
    spring_step(focus_.y, velocity_.y, std::max(target.y, settings_.floor), settings_.vertical_stiffness, dt);
    if (focus_.y < settings_.floor) {
        // Already moving towards it, the spring can overshoot its target once: a target that dropped to the floor
        // leaves the focus moving down. Stop at the floor.
        focus_.y = settings_.floor;
        velocity_.y = std::max(velocity_.y, 0.0f);
    }
}

Camera FollowCamera::compose(const glm::vec3& focus, float yaw, float tilt, float framing,
                             const Camera& base) const noexcept
{
    Camera camera = base;
    camera.orientation = yaw_pitch_orientation(yaw, glm::mix(settings_.pitch, settings_.back_pitch, framing) + tilt);
    camera.position = focus + (camera.orientation * glm::mix(settings_.offset, settings_.back_offset, framing));
    return camera;
}

float FollowCamera::pitch() const noexcept
{
    return glm::mix(settings_.pitch, settings_.back_pitch, framing_) + tilt_;
}

Camera FollowCamera::at(const glm::vec3& focus, const Camera& base) const noexcept
{
    return compose(focus, yaw_, tilt_, framing_, base);
}

Camera FollowCamera::interpolated(float alpha, const Camera& base) const noexcept
{
    return compose(glm::mix(previous_focus_, focus_, alpha), glm::mix(previous_yaw_, yaw_, alpha),
                   glm::mix(previous_tilt_, tilt_, alpha), glm::mix(previous_framing_, framing_, alpha), base);
}

} // namespace kiln
