#include "kiln/render/follow_camera.hpp"

#include <glm/common.hpp>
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
}

void FollowCamera::update(const glm::vec3& target, float dt) noexcept
{
    previous_focus_ = focus_;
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

Camera FollowCamera::at(const glm::vec3& focus, const Camera& base) const noexcept
{
    Camera camera = base;
    camera.orientation = yaw_pitch_orientation(settings_.yaw, settings_.pitch);
    camera.position = focus + (camera.orientation * settings_.offset);
    return camera;
}

Camera FollowCamera::interpolated(float alpha, const Camera& base) const noexcept
{
    return at(glm::mix(previous_focus_, focus_, alpha), base);
}

} // namespace kiln
