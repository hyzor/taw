#pragma once

// The player turning the follow camera round the marble (PLAN 16): the heading it looks along, turned while the stick
// is held and eased in and out, swung a fixed step for each tap of a key, and swung back to the course's own heading on
// request. It never turns by itself, so the roll controls, which push in screen directions, only change with the
// player's own hand (HANDBOOK G-114).

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace taw {

inline constexpr float kCameraTurnSpeed = 1.7f; // radians/s with the control held fully: a full circle in 3.7 s
inline constexpr float kCameraTurnEase = 14.0f; // 1/s: how fast the turning follows the control
// A key has no in-between: held, it turned too fast to steer by, so a tap turns this far and stops.
inline constexpr float kCameraStep = std::numbers::pi_v<float> / 4.0f;
inline constexpr float kCameraSwingStiffness = 9.0f; // 1/s: a step or the swing back takes about half a second
// Clicking the stick also tilts it a little: less than this doesn't stop a swing.
inline constexpr float kCameraSwingBreak = 0.5f;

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
        goal_.reset();
    }

    // One tick of `dt` seconds. `turn` is -1 (left) to 1 (right), while held; `steps` is the taps this tick, right
    // positive; `recentre` starts the swing back.
    void update(float turn, int steps, bool recentre, float dt) noexcept
    {
        turn = std::clamp(turn, -1.0f, 1.0f);
        if (recentre) {
            // The shorter way round. Full circles stay in it: dropping them would spin the blend between two ticks.
            goal_ = yaw_ - std::remainder(yaw_ - heading_, 2.0f * std::numbers::pi_v<float>);
        }
        if (steps != 0) {
            // From where a swing is going, not where it is: quick taps add up to whole steps.
            goal_ = goal_.value_or(yaw_) - (static_cast<float>(steps) * kCameraStep);
        }
        if (std::abs(turn) >= kCameraSwingBreak) {
            goal_.reset();
        }
        if (goal_) {
            // A critically damped spring, solved exactly for the tick.
            const float target = *goal_;
            const float offset = yaw_ - target;
            const float decay = std::exp(-kCameraSwingStiffness * dt);
            const float change = (rate_ + (kCameraSwingStiffness * offset)) * dt;
            rate_ = (rate_ - (kCameraSwingStiffness * change)) * decay;
            yaw_ = target + ((offset + change) * decay);
            if (std::abs(yaw_ - target) < kStill && std::abs(rate_) < kStill) {
                yaw_ = target;
                rate_ = 0.0f;
                goal_.reset();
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
    std::optional<float> goal_; // the yaw a step or the swing back is on its way to
};

} // namespace taw
