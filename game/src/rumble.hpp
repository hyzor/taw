#pragma once

// What the marble feels like in the hands (PLAN 14.5): the controller's motors thump when it hits something or lands,
// by how hard, and the thump dies away; heavy on wood, a sharper tap on steel. Rolling alone is never felt: a constant
// hum gets annoying quickly (user, 2026-12-23).

#include "sounds.hpp"

#include <algorithm>

namespace taw {

// The strength the debug panel (F1) tunes while playing; not saved.
struct RumbleTuning {
    float impact = 1.0f; // the hardest hit's thump
};

// Both motors, 0 to 1: the strong, low one and the weak, high one.
struct RumbleLevel {
    float low = 0.0f;
    float high = 0.0f;
};

// The gentlest impact that is felt (a sudden change of velocity, as ImpactDetector's). Lower than the knocks' for
// what is surely an impact: a piece hit, or a landing after kRumbleLandingAirTime without the ground. On the floor
// without that it is the knocks' own: rolling over a ramp's foot changes the velocity too (G-052).
inline constexpr float kRumbleWalnutMinDelta = 1.8f;    // m/s
inline constexpr float kRumbleSteelMinDelta = 1.0f;     // m/s
inline constexpr float kRumbleLandingMinDelta = 1.2f;   // m/s: a drop of about 5 cm
inline constexpr float kRumbleLandingAirTime = 0.08f;   // s

// The jump the marble is in, or has just landed from: the physics reports the ground a tick before the impact, so a
// jump's time counts until the marble has been back on the ground for kSettled.
class AirTime {
public:
    void update(bool grounded, float dt) noexcept
    {
        on_ground_ = grounded ? on_ground_ + dt : 0.0f;
        if (!grounded) {
            seconds_ += dt;
        } else if (on_ground_ >= kSettled) {
            seconds_ = 0.0f;
        }
    }
    [[nodiscard]] float seconds() const noexcept { return seconds_; }

private:
    static constexpr float kSettled = 0.03f; // s
    float seconds_ = 0.0f;
    float on_ground_ = 0.0f;
};

inline constexpr float kRumbleSoftestHit = 0.45f;   // of a full thump, for the gentlest impact
inline constexpr float kRumbleWoodSeconds = 0.22f;  // how long a thump takes to die away
inline constexpr float kRumbleSteelSeconds = 0.13f;

// `air_time`: how long the marble had been off the ground.
[[nodiscard]] constexpr float rumble_min_delta(ImpactSurface surface, float air_time) noexcept
{
    if (surface == ImpactSurface::Steel) {
        return kRumbleSteelMinDelta;
    }
    if (air_time >= kRumbleLandingAirTime) {
        return kRumbleLandingMinDelta;
    }
    return surface == ImpactSurface::Walnut ? kRumbleWalnutMinDelta : kImpactWoodMinDelta;
}

class MarbleRumble {
public:
    // An impact of strength `delta`, at least `min_delta`. A weaker one doesn't cut a stronger one short.
    void hit(float delta, float min_delta, bool steel) noexcept
    {
        const float hardness = std::clamp((delta - min_delta) / (kImpactFullDelta - min_delta), 0.0f, 1.0f);
        const float strength = kRumbleSoftestHit + ((1.0f - kRumbleSoftestHit) * hardness);
        if (strength >= thump_) {
            thump_ = strength;
            fade_ = strength / (steel ? kRumbleSteelSeconds : kRumbleWoodSeconds);
            steel_ = steel;
        }
    }

    // The motors for this tick, then `dt` seconds of dying away.
    [[nodiscard]] RumbleLevel update(float dt, const RumbleTuning& tuning) noexcept
    {
        const float thump = tuning.impact * thump_;
        thump_ = std::max(thump_ - (fade_ * dt), 0.0f);
        return {.low = std::min(thump * (steel_ ? 0.4f : 1.0f), 1.0f),
                .high = std::min(thump * (steel_ ? 1.0f : 0.6f), 1.0f)};
    }

    void stop() noexcept { thump_ = 0.0f; }

private:
    float thump_ = 0.0f; // the last hit's strength, dying away
    float fade_ = 0.0f;  // per second
    bool steel_ = false;
};

} // namespace taw
