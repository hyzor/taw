#pragma once

// A free-flying camera for inspecting a scene (debug aid): yaw/pitch (no roll, the horizon stays level), moved and
// turned at fixed rates by input axes once per simulation tick. It keeps the previous tick's state so rendering can
// interpolate between ticks like scene transforms (game_loop.hpp), which keeps motion smooth when the frame rate and
// the tick rate differ. Input mapping stays with the game (ActionMap); this only takes axis values.

#include "kiln/render/camera.hpp"

#include <glm/vec3.hpp>

namespace kiln {

// One tick's input. Axes are -1..1 (larger values are clamped).
struct FlyInput {
    glm::vec3 move{0.0f}; // x: right, y: up (world), z: forward (along the view)
    float turn = 0.0f;    // positive turns left (yaw_pitch_orientation's convention)
    float look = 0.0f;    // positive looks up
    bool fast = false;    // move FlySettings::fast_factor times faster
};

struct FlySettings {
    float speed = 4.0f;        // metres per second
    float fast_factor = 4.0f;  // speed multiplier while `fast`
    float turn_rate = 1.5f;    // radians per second, for both yaw and pitch
    float max_pitch = 1.5f;    // radians: just short of straight up/down, so the view never flips
};

class FlyCamera {
public:
    explicit FlyCamera(const FlySettings& settings = {}) noexcept : settings_{settings} {}

    // Jumps to a pose without interpolating from the old one (both ticks' states are set).
    void place(const glm::vec3& position, float yaw, float pitch) noexcept;

    // Advances one tick of `dt` seconds.
    void update(const FlyInput& input, float dt) noexcept;

    // The camera between the previous tick (alpha 0) and the current one (alpha 1). `base` supplies the lens (field
    // of view, near plane); position and orientation are replaced.
    [[nodiscard]] Camera interpolated(float alpha, const Camera& base = {}) const noexcept;

    [[nodiscard]] const glm::vec3& position() const noexcept { return position_; }
    [[nodiscard]] float yaw() const noexcept { return yaw_; }
    [[nodiscard]] float pitch() const noexcept { return pitch_; }

private:
    FlySettings settings_;
    glm::vec3 position_{0.0f};
    glm::vec3 previous_position_{0.0f};
    float yaw_ = 0.0f;
    float pitch_ = 0.0f;
    float previous_yaw_ = 0.0f;
    float previous_pitch_ = 0.0f;
};

} // namespace kiln
