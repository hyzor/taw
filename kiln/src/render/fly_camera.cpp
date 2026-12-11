#include "kiln/render/fly_camera.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>

namespace kiln {

void FlyCamera::place(const glm::vec3& position, float yaw, float pitch) noexcept
{
    position_ = previous_position_ = position;
    yaw_ = previous_yaw_ = yaw;
    pitch_ = previous_pitch_ = std::clamp(pitch, -settings_.max_pitch, settings_.max_pitch);
}

void FlyCamera::update(const FlyInput& input, float dt) noexcept
{
    previous_position_ = position_;
    previous_yaw_ = yaw_;
    previous_pitch_ = pitch_;

    // Turn first, then move along the new view, so holding turn + forward curves smoothly.
    const float turn_step = settings_.turn_rate * dt;
    yaw_ += std::clamp(input.turn, -1.0f, 1.0f) * turn_step;
    pitch_ = std::clamp(pitch_ + (std::clamp(input.look, -1.0f, 1.0f) * turn_step), -settings_.max_pitch,
                        settings_.max_pitch);

    // Forward follows the view (pitch included: flying where you look); right stays horizontal; up is world up.
    const glm::quat orientation = yaw_pitch_orientation(yaw_, pitch_);
    const glm::vec3 forward = orientation * glm::vec3{0.0f, 0.0f, -1.0f};
    const glm::vec3 right = orientation * glm::vec3{1.0f, 0.0f, 0.0f};
    const glm::vec3 move = glm::clamp(input.move, glm::vec3{-1.0f}, glm::vec3{1.0f});
    glm::vec3 direction = (right * move.x) + (glm::vec3{0.0f, 1.0f, 0.0f} * move.y) + (forward * move.z);
    // Diagonals aren't faster than straight moves.
    if (const float length = glm::length(direction); length > 1.0f) {
        direction /= length;
    }
    const float speed = settings_.speed * (input.fast ? settings_.fast_factor : 1.0f);
    position_ += direction * (speed * dt);
}

Camera FlyCamera::interpolated(float alpha, const Camera& base) const noexcept
{
    Camera camera = base;
    camera.position = glm::mix(previous_position_, position_, alpha);
    // Yaw isn't wrapped, so interpolating the angles never takes the long way round.
    camera.orientation = yaw_pitch_orientation(glm::mix(previous_yaw_, yaw_, alpha),
                                               glm::mix(previous_pitch_, pitch_, alpha));
    return camera;
}

} // namespace kiln
