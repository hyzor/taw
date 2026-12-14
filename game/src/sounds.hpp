#pragma once

// The game's sounds (PLAN Track A): which clips play, and how the marble drives them.

#include <algorithm>
#include <cmath>
#include <string_view>

namespace taw {

// The rolling loop (A.1): a clip in the audio directory next to the executable, played as a seamless loop.
inline constexpr std::string_view kRollingSoundFile = "rolling.wav";

// The loop follows the marble's rolling speed (relative to the surface under it); silent in the air. Playtested
// (HANDBOOK G-048, G-049): volume and pitch must change little and late, or the marble sounds faster than it moves
// and the pitch sounds synthetic (the push reaches 3 m/s in under a second).
//
// Volume: kRollingMaxGain × (speed / kRollingFullSpeed)^kRollingGainExponent: about 0.09 (−21 dB) at 3 m/s, 0.26 at
// 5 m/s, its maximum only at the push's top speed; fading to silence below kRollingSilentBelow so a marble coming to
// rest goes quiet smoothly.
inline constexpr float kRollingFullSpeed = 7.0f;   // m/s: kPushTopSpeed
inline constexpr float kRollingGainExponent = 2.0f;
inline constexpr float kRollingMaxGain = 0.5f;
inline constexpr float kRollingSilentBelow = 0.3f; // m/s
// Playback rate (tempo and pitch together): from kRollingMinRate at rest to kRollingMaxRate at kRollingFullSpeed,
// in proportion to speed (≈ −3 to +1.6 semitones; the clip at its own tempo near 4.9 m/s).
inline constexpr float kRollingMinRate = 0.85f;
inline constexpr float kRollingMaxRate = 1.1f;

[[nodiscard]] inline float rolling_gain(float speed, bool grounded) noexcept
{
    if (!grounded || speed <= 0.0f) {
        return 0.0f;
    }
    const float fade = std::min(speed / kRollingSilentBelow, 1.0f);
    const float level = std::pow(std::min(speed / kRollingFullSpeed, 1.0f), kRollingGainExponent);
    return kRollingMaxGain * level * fade;
}

[[nodiscard]] constexpr float rolling_rate(float speed) noexcept
{
    const float t = std::clamp(speed / kRollingFullSpeed, 0.0f, 1.0f);
    return kRollingMinRate + (kRollingMaxRate - kRollingMinRate) * t;
}

} // namespace taw
