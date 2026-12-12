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
    velocity_ = glm::vec3{0.0f};
    lead_ = previous_lead_ = lead_velocity_ = glm::vec3{0.0f};
    framing_ = previous_framing_ = framing_velocity_ = 0.0f;
}

void FollowCamera::update(const glm::vec3& target, float dt, const glm::vec3& target_velocity) noexcept
{
    previous_focus_ = focus_;
    previous_lead_ = lead_;
    previous_framing_ = framing_;

    const glm::vec3 horizontal{target_velocity.x, 0.0f, target_velocity.z};
    glm::vec3 lead_target = horizontal * settings_.lead_time;
    if (const float length = glm::length(lead_target); length > settings_.max_lead) {
        lead_target *= settings_.max_lead / length; // max_lead 0: no look-ahead
    }
    spring_step(lead_.x, lead_velocity_.x, lead_target.x, settings_.lead_stiffness, dt);
    spring_step(lead_.z, lead_velocity_.z, lead_target.z, settings_.lead_stiffness, dt);

    float framing_target = 0.0f;
    if (settings_.back_speed > 0.0f) {
        // The camera's forward on the ground (yaw_pitch_orientation's convention: yaw 0 looks along -Z).
        const glm::vec3 forward{-std::sin(settings_.yaw), 0.0f, -std::cos(settings_.yaw)};
        framing_target = std::clamp(-glm::dot(horizontal, forward) / settings_.back_speed, 0.0f, 1.0f);
    }
    spring_step(framing_, framing_velocity_, framing_target, settings_.back_stiffness, dt);
    framing_ = std::clamp(framing_, 0.0f, 1.0f); // critically damped, but a target change mid-motion can overshoot

    spring_step(focus_.x, velocity_.x, target.x, settings_.horizontal_stiffness, dt);
    spring_step(focus_.z, velocity_.z, target.z, settings_.horizontal_stiffness, dt);
    spring_step(focus_.y, velocity_.y, std::max(target.y, settings_.floor), settings_.vertical_stiffness, dt);
    if (focus_.y < settings_.floor) {
        // Already moving towards it, the spring can overshoot its target once: a target that dropped to the floor
        // leaves the focus moving down. Stop at the floor.
        focus_.y = settings_.floor;
        velocity_.y = std::max(velocity_.y, 0.0f);
    }
}

Camera FollowCamera::compose(const glm::vec3& focus, const glm::vec3& lead, float framing,
                             const Camera& base) const noexcept
{
    Camera camera = base;
    const float pitch = glm::mix(settings_.pitch, settings_.back_pitch, framing);
    camera.orientation = yaw_pitch_orientation(settings_.yaw, pitch);
    camera.position = focus + lead + (camera.orientation * glm::mix(settings_.offset, settings_.back_offset, framing));
    return camera;
}

Camera FollowCamera::at(const glm::vec3& focus, const Camera& base) const noexcept
{
    return compose(focus, lead_, framing_, base);
}

Camera FollowCamera::interpolated(float alpha, const Camera& base) const noexcept
{
    return compose(glm::mix(previous_focus_, focus_, alpha), glm::mix(previous_lead_, lead_, alpha),
                   glm::mix(previous_framing_, framing_, alpha), base);
}

} // namespace kiln
