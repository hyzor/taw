#pragma once

// What the marble feels like in the hands (PLAN 14.5): the controller's motors follow the same impacts and rolling
// speed as the sounds (sounds.hpp). A hit is a thump that dies away, heavy on wood and a sharper tap on steel; rolling
// is a faint hum that grows with speed and stops in the air, so a jump and its landing are felt.

#include "sounds.hpp"

#include <algorithm>
#include <cmath>

namespace taw {

// The strengths the debug panel (F1) tunes while playing; nothing is saved.
struct RumbleTuning {
    float impact = 1.0f;   // the hardest hit's thump
    float rolling = 0.14f; // the hum at kRollingFullSpeed
};

// Both motors, 0 to 1: the strong, low one and the weak, high one.
struct RumbleLevel {
    float low = 0.0f;
    float high = 0.0f;
};

inline constexpr float kRumbleSoftestHit = 0.3f;    // of a full thump, for a hit just at its surface's threshold
inline constexpr float kRumbleWoodSeconds = 0.16f;  // how long a thump takes to die away
inline constexpr float kRumbleSteelSeconds = 0.09f;

class MarbleRumble {
public:
    // An impact of strength `delta` (ImpactDetector). A weaker one doesn't cut a stronger one short.
    void hit(float delta, bool steel) noexcept
    {
        const float threshold = steel ? kImpactSteelMinDelta : kImpactWoodMinDelta;
        const float hardness = std::clamp((delta - threshold) / (kImpactFullDelta - threshold), 0.0f, 1.0f);
        const float strength = kRumbleSoftestHit + ((1.0f - kRumbleSoftestHit) * hardness);
        if (strength >= thump_) {
            thump_ = strength;
            fade_ = strength / (steel ? kRumbleSteelSeconds : kRumbleWoodSeconds);
            steel_ = steel;
        }
    }

    // The motors for this tick, the marble rolling at `speed` (0 in the air), then `dt` seconds of dying away.
    [[nodiscard]] RumbleLevel update(float speed, float dt, const RumbleTuning& tuning) noexcept
    {
        const float hum = tuning.rolling * std::pow(std::clamp(speed / kRollingFullSpeed, 0.0f, 1.0f), 1.5f);
        const float thump = tuning.impact * thump_;
        thump_ = std::max(thump_ - (fade_ * dt), 0.0f);
        return {.low = std::min(std::max(thump * (steel_ ? 0.35f : 1.0f), hum), 1.0f),
                .high = std::min(std::max(thump * (steel_ ? 1.0f : 0.4f), hum), 1.0f)};
    }

    void stop() noexcept { thump_ = 0.0f; }

private:
    float thump_ = 0.0f; // the last hit's strength, dying away
    float fade_ = 0.0f;  // per second
    bool steel_ = false;
};

} // namespace taw
