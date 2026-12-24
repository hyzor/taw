#pragma once

// The player turning the follow camera round the marble (PLAN 16): the heading it looks along, turned while a control
// is held and eased in and out, and swung back to the course's own heading on request. It never turns by itself, so the
// roll controls, which push in screen directions, only change with the player's own hand (HANDBOOK G-114).

#include <algorithm>
#include <cmath>
#include <numbers>

namespace taw {

inline constexpr float kCameraTurnSpeed = 1.7f; // radians/s with the control held fully: a full circle in 3.7 s
inline constexpr float kCameraTurnEase = 14.0f; // 1/s: how fast the turning follows the control
inline constexpr float kCameraRecentreStiffness = 9.0f; // 1/s: back at the course's heading in about half a second
// Clicking the stick also tilts it a little: less than this doesn't stop the swing back.
inline constexpr float kCameraRecentreBreak = 0.5f;

class CameraTurn {
public:
    // Looks along `heading` (FollowSettings::yaw's convention) at once, and swings back to it from now on.
    void set_heading(float heading) noexcept
    {
        heading_ = heading;
        reset();
    }

    // Back to the course's heading at once (a restart: a cut anyway).
    void reset() noexcept
    {
        yaw_ = heading_;
        rate_ = 0.0f;
        recentring_ = false;
    }

    // One tick of `dt` seconds. `turn` is -1 (left) to 1 (right); `recentre` starts the swing back.
    void update(float turn, bool recentre, float dt) noexcept
    {
        turn = std::clamp(turn, -1.0f, 1.0f);
        recentring_ = (recentring_ || recentre) && std::abs(turn) < kCameraRecentreBreak;
        if (recentring_) {
            // A critically damped spring, solved exactly for the tick, the shorter way round.
            const float offset = std::remainder(yaw_ - heading_, 2.0f * std::numbers::pi_v<float>);
            const float target = yaw_ - offset;
            const float decay = std::exp(-kCameraRecentreStiffness * dt);
            const float change = (rate_ + (kCameraRecentreStiffness * offset)) * dt;
            rate_ = (rate_ - (kCameraRecentreStiffness * change)) * decay;
            yaw_ = target + ((offset + change) * decay);
            if (std::abs(yaw_ - target) < kStill && std::abs(rate_) < kStill) {
                yaw_ = target; // full circles stay in it: dropping them would spin the blend between two ticks
                rate_ = 0.0f;
                recentring_ = false;
            }
            return;
        }
        // Turning right looks right: a smaller yaw.
        rate_ += ((-turn * kCameraTurnSpeed) - rate_) * (1.0f - std::exp(-kCameraTurnEase * dt));
        if (turn == 0.0f && std::abs(rate_) < kStill) {
            rate_ = 0.0f;
        }
        yaw_ += rate_ * dt;
    }

    [[nodiscard]] float yaw() const noexcept { return yaw_; } // not wrapped: it can pass a full circle

private:
    static constexpr float kStill = 1e-3f; // radians, and radians/s

    float heading_ = 0.0f;
    float yaw_ = 0.0f;
    float rate_ = 0.0f;
    bool recentring_ = false;
};

} // namespace taw
