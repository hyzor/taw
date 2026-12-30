#pragma once

// The player turning and tilting the follow camera round the marble (PLAN 16): the heading it looks along and a tilt on
// top of its own pitch. The stick and the arrow keys turn and tilt it while held, eased in and out; the mouse
// moves it directly; and it swings back to the course's own view on request. It never turns by itself, so the roll
// controls, which push in screen directions, only change with the player's own hand (HANDBOOK G-114).

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace taw {

inline constexpr float kCameraTurnSpeed = 1.7f; // radians/s with the control held fully: a full circle in 3.7 s
inline constexpr float kCameraTiltSpeed = 1.1f; // radians/s: from the lowest view to the highest in about a second
inline constexpr float kCameraTurnEase = 14.0f; // 1/s: how fast the turning follows the control
inline constexpr float kCameraSwingStiffness = 9.0f; // 1/s: the swing back takes about half a second
// Clicking the stick also tilts it a little: less than this doesn't stop the swing back.
inline constexpr float kCameraSwingBreak = 0.5f;
// The tilt's ends, on top of a pitch of -33 to -40 degrees (play_camera.hpp): from close behind the marble, about 9
// degrees down, to nearly straight above it, never past.
inline constexpr float kCameraTiltUp = 0.42f;
inline constexpr float kCameraTiltDown = -0.80f;
inline constexpr float kMouseTurn = 0.0025f; // radians per count of the mouse

// The controls this tick. Right and up are positive.
struct CameraControls {
    float turn = 0.0f; // -1 to 1, while held
    float tilt = 0.0f;
    float look_right = 0.0f; // radians, the mouse's motion
    float look_up = 0.0f;
    bool recentre = false; // starts the swing back
};

class CameraTurn {
public:
    // Looks along `heading` (FollowSettings::yaw's convention) at once, and swings back to it from now on.
    void set_heading(float heading) noexcept
    {
        heading_ = heading;
        reset();
    }

    // Swings back to `heading` from now on; the view stays where it is.
    void aim(float heading) noexcept { heading_ = heading; }

    // Back to the course's view at once (a restart or a fall: a cut anyway).
    void reset() noexcept
    {
        yaw_ = {.at = heading_, .rate = 0.0f, .goal = std::nullopt};
        tilt_ = {.at = 0.0f, .rate = 0.0f, .goal = std::nullopt};
    }

    // One tick of `dt` seconds.
    void update(const CameraControls& controls, float dt) noexcept
    {
        if (controls.recentre) {
            // The shorter way round. Full circles stay in it: dropping them would spin the blend between two ticks.
            yaw_.goal = yaw_.at - std::remainder(yaw_.at - heading_, 2.0f * std::numbers::pi_v<float>);
            tilt_.goal = 0.0f;
        }
        // Turning right looks right: a smaller yaw.
        yaw_.shift(-controls.look_right);
        yaw_.move(-controls.turn, kCameraTurnSpeed, dt);
        tilt_.shift(controls.look_up);
        tilt_.move(controls.tilt, kCameraTiltSpeed, dt);
        if (const float inside = std::clamp(tilt_.at, kCameraTiltDown, kCameraTiltUp); inside != tilt_.at) {
            tilt_ = {.at = inside, .rate = 0.0f, .goal = tilt_.goal};
        }
        if (tilt_.goal) {
            tilt_.goal = std::clamp(*tilt_.goal, kCameraTiltDown, kCameraTiltUp);
        }
    }

    [[nodiscard]] float yaw() const noexcept { return yaw_.at; } // not wrapped: it can pass a full circle
    [[nodiscard]] float tilt() const noexcept { return tilt_.at; }

private:
    static constexpr float kStill = 1e-3f; // radians, and radians/s

    struct Axis {
        float at = 0.0f;
        float rate = 0.0f;
        std::optional<float> goal; // where the swing back is on its way to

        // By the mouse: at once, and the swing back goes on from there, so a nudge of the mouse doesn't stop it.
        void shift(float by) noexcept
        {
            at += by;
            if (goal) {
                *goal += by;
            }
        }

        void move(float control, float speed, float dt) noexcept
        {
            control = std::clamp(control, -1.0f, 1.0f);
            if (std::abs(control) >= kCameraSwingBreak) {
                goal.reset();
            }
            if (goal) {
                // A critically damped spring, solved exactly for the tick.
                const float target = *goal;
                const float offset = at - target;
                const float decay = std::exp(-kCameraSwingStiffness * dt);
                const float change = (rate + (kCameraSwingStiffness * offset)) * dt;
                rate = (rate - (kCameraSwingStiffness * change)) * decay;
                at = target + ((offset + change) * decay);
                if (std::abs(at - target) < kStill && std::abs(rate) < kStill) {
                    at = target;
                    rate = 0.0f;
                    goal.reset();
                }
                return;
            }
            rate += ((control * speed) - rate) * (1.0f - std::exp(-kCameraTurnEase * dt));
            if (control == 0.0f && std::abs(rate) < kStill) {
                rate = 0.0f;
            }
            at += rate * dt;
        }
    };

    float heading_ = 0.0f;
    Axis yaw_;
    Axis tilt_;
};

} // namespace taw
