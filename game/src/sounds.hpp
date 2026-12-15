#pragma once

// The game's sounds (PLAN Track A): which clips play, and how the marble drives them.

#include "level.hpp"

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace taw {

// The rolling loop (A.1): a clip in the audio directory next to the executable, played as a seamless loop.
inline constexpr std::string_view kRollingSoundFile = "rolling.wav";

// The loop follows the marble's rolling speed (relative to the surface under it); silent in the air. Playtested
// (HANDBOOK G-048, G-049, G-052): volume and pitch must change late, or the marble sounds faster than it
// moves and the pitch sounds synthetic (the push reaches 3 m/s in under a second) — but G-049's narrow rate span
// then read as disconnected from the roll. With the grain clip both sat too far the other way (too loud,
// speeding up too fast), so gain and rate are now pulled back partway.
//
// Volume: kRollingMaxGain × (speed / kRollingFullSpeed)^kRollingGainExponent: about 0.06 (−24 dB) at 3 m/s, 0.19 at
// 5 m/s, its maximum only at the push's top speed; fading to silence below kRollingSilentBelow so a marble coming to
// rest goes quiet smoothly.
inline constexpr float kRollingFullSpeed = 7.0f;   // m/s: kPushTopSpeed
inline constexpr float kRollingGainExponent = 2.25f;
inline constexpr float kRollingMaxGain = 0.4f;
inline constexpr float kRollingSilentBelow = 0.3f; // m/s
// Playback rate (tempo and pitch together): from kRollingMinRate at rest to kRollingMaxRate at kRollingFullSpeed,
// in proportion to speed. The top is kept low (≈ +1.6 semitones: the pitch must not climb much), the bottom
// lower (≈ −4 semitones) so a crawl still sounds slower; the clip plays at its own tempo near 4.7 m/s.
inline constexpr float kRollingMinRate = 0.80f;
inline constexpr float kRollingMaxRate = 1.10f;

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

// The speed the loop follows, from the marble's motion relative to the surface under it (`normal`): the faster of
// its centre's travel across the surface and its own rotation's surface speed (|ω| × radius, ω about a rolling
// axis). Rolling without slipping the two are equal; sliding, the travel wins; turning without travelling (held
// against a wall), the rotation wins — so the sound follows whichever the marble actually does, never trailing
// both. The velocity along the normal (a small hop while still counted grounded) and spin about the normal
// (drilling, G-011) don't roll it over the surface and don't count.
[[nodiscard]] inline float rolling_speed(const glm::vec3& velocity, const glm::vec3& angular_velocity,
                                         const glm::vec3& normal, float radius) noexcept
{
    const glm::vec3 travel = velocity - (normal * glm::dot(velocity, normal));
    const glm::vec3 rolling = angular_velocity - (normal * glm::dot(angular_velocity, normal));
    return std::max(glm::length(travel), glm::length(rolling) * radius);
}

// The impact knocks (A.2): one clip per surface, played once per impact. Both peak at the same level, so the impact
// speed alone sets their volume.
inline constexpr std::string_view kImpactWoodSoundFile = "impact_wood.wav";
inline constexpr std::string_view kImpactSteelSoundFile = "impact_steel.wav";

// An impact is a sudden change of the marble's velocity over one physics step, beyond what gravity accounts for:
// rolling, flying or riding a mover change it by a few cm/s per tick, a hit by (1 + restitution) × the closing
// speed at once (a 2 m/s bump into a block ≈ 2.6 m/s, landing from a 0.3 m drop ≈ 3 m/s). The push (4 m/s², under
// 0.02 m/s per tick) is too small to matter. Jolt can spread one impact over two steps, so after a knock the next
// kImpactCooldown seconds don't knock again.
//
// The threshold is per surface (G-052): wood's was 0.8 m/s for both, but merely rolling over a ramp's foot or a
// speed bump's crest rotates the velocity vector by that much at cruising speed, so the wood knock fired on plain
// rolling. Wood now needs 1.8 m/s (≈ 1.4 m/s into a block, or a ≈ 10 cm drop); a steel peg keeps 0.8 (≈ 0.5 m/s
// closing at e = 0.7), since a peg tap is a distinct event rolling rarely mimics. Wood also sits a little under
// steel in volume at the same impact (kImpactWoodGainScale, applied where the knock is played).
inline constexpr float kImpactWoodMinDelta = 1.8f;   // m/s: gentler touches make no sound
inline constexpr float kImpactSteelMinDelta = 0.8f;  // m/s
inline constexpr float kImpactWoodGainScale = 0.8f;  // × impact_gain(): wood knocks play slightly quieter
inline constexpr float kImpactFullDelta = 6.0f;     // m/s: the loudest knock
inline constexpr float kImpactGainExponent = 1.5f;
inline constexpr float kImpactMaxGain = 1.0f;
inline constexpr float kImpactCooldown = 0.08f; // s

class ImpactDetector {
public:
    // The marble's velocity before and after a step of `dt` seconds under `gravity`: the impact's strength (the
    // sudden change of velocity, m/s) if it hit something harder than `min_delta` (the surface's threshold), else
    // nothing.
    [[nodiscard]] std::optional<float> update(const glm::vec3& before, const glm::vec3& after, const glm::vec3& gravity,
                                              float dt, float min_delta = kImpactWoodMinDelta) noexcept
    {
        cooldown_ = std::max(cooldown_ - dt, 0.0f);
        const float delta = glm::length(after - before - (gravity * dt));
        if (delta < min_delta || cooldown_ > 0.0f) {
            return std::nullopt;
        }
        cooldown_ = kImpactCooldown;
        return delta;
    }

private:
    float cooldown_ = 0.0f;
};

enum class ImpactSurface : std::uint8_t { Wood, Steel };

// What the marble (centre `marble`, radius `marble_radius`) hit, just after an impact: a steel peg if it is against
// one (its centre within kPegContactSlack of touching the peg's side, between its base and top), else wood (planks,
// blocks, movers and spinners are all wood). The velocity can't tell, and the physics' deepest contact would often
// be the floor the marble rolls on as it hits a peg.
inline constexpr float kPegContactSlack = 0.05f; // m: the marble has started bouncing off by the time we look

[[nodiscard]] inline ImpactSurface impact_surface(const glm::vec3& marble, float marble_radius,
                                                  std::span<const Peg> pegs) noexcept
{
    for (const Peg& peg : pegs) {
        const glm::vec3 offset = marble - peg.position;
        const float reach = peg.radius + marble_radius + kPegContactSlack;
        if ((offset.x * offset.x) + (offset.z * offset.z) <= reach * reach && offset.y >= -marble_radius &&
            offset.y <= peg.height + marble_radius) {
            return ImpactSurface::Steel;
        }
    }
    return ImpactSurface::Wood;
}

// The knock's volume before the wood scale: quiet at a threshold (≈ 0.16 wood, ≈ 0.05 steel), rising to
// kImpactMaxGain at kImpactFullDelta.
[[nodiscard]] inline float impact_gain(float delta) noexcept
{
    return kImpactMaxGain * std::pow(std::clamp(delta / kImpactFullDelta, 0.0f, 1.0f), kImpactGainExponent);
}

} // namespace taw
