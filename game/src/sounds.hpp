#pragma once

// The game's sounds (PLAN Track A): which clips play, and how the marble drives them.

#include <algorithm>
#include <string_view>

namespace taw {

// The rolling loop (A.1): a clip in the audio directory next to the executable, played as a seamless loop.
inline constexpr std::string_view kRollingSoundFile = "rolling.wav";

// Its volume follows the marble's rolling speed (relative to the surface under it) and nothing else: pitch, tempo and
// filtering were tried and rejected by ear (PLAN Track A). Full volume at kRollingReferenceSpeed, rising in proportion
// to speed up to kRollingMaxGain, fading to silence below kRollingSilentBelow; silent in the air.
inline constexpr float kRollingReferenceSpeed = 3.0f; // m/s: the clip at its own level
inline constexpr float kRollingMaxGain = 1.6f;        // reached at 4.8 m/s
inline constexpr float kRollingSilentBelow = 0.3f;    // m/s: a marble coming to rest goes quiet smoothly

[[nodiscard]] constexpr float rolling_gain(float speed, bool grounded) noexcept
{
    if (!grounded || speed <= 0.0f) {
        return 0.0f;
    }
    const float fade = std::min(speed / kRollingSilentBelow, 1.0f);
    return std::min(speed / kRollingReferenceSpeed, kRollingMaxGain) * fade;
}

} // namespace taw
