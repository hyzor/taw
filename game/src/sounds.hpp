#pragma once

// The game's sounds (PLAN Track A): which clips play, and how the marble drives them.

#include "hash.hpp"
#include "level.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace taw {

// The rolling loops (A.1): clips in the audio directory next to the executable, played as seamless loops: one on wood, one on
// the steel wires of a rail.
inline constexpr std::string_view kRollingSoundFile = "rolling.wav";
inline constexpr std::string_view kRollingSteelSoundFile = "rolling_steel.wav";

// How a loop follows the marble (playtested by ear, HANDBOOK G-049, G-054): it gets louder, brighter and a little faster, all
// the way to what a long descent gives, well beyond the push's top speed. Three rather than one: a playback rate that climbs
// much is heard as a tape speeding up, and one that stays, as a sound that isn't the marble's.
struct RollingSound {
    float max_gain;      // at kRollingFullSpeed
    float gain_exponent; // of the share of that speed; the cutoff takes more off the slow end
    float low_cutoff;    // Hz, at rest: a dull rumble (LoopVoice::set_cutoff())
    float high_cutoff;   // at full speed
    float min_rate;      // at rest, tempo and pitch together
    float max_rate;      // at full speed
    float turn_swell;    // how much louder and softer it gets in each turn of the marble (turn_swell())
    float lingers;       // s in the air until it is silent: a rolling marble skips, and cutting out each time is heard
};
inline constexpr float kRollingFullSpeed = 13.0f;  // m/s
inline constexpr float kRollingSilentBelow = 0.3f; // m/s: below, it fades out as the marble comes to rest
inline constexpr float kRollingSlide = 0.5f;       // of the speed the marble slides at, added to the speed heard: it scrapes
inline constexpr RollingSound kRollingOnWood{.max_gain = 0.42f, .gain_exponent = 1.0f, .low_cutoff = 350.0f, .high_cutoff = 5000.0f,
                                             .min_rate = 0.70f, .max_rate = 1.40f, .turn_swell = 0.25f, .lingers = 0.12f};
// At one level steel is about 3 dB louder to the ear than wood, so it is kept lower. On a rail the marble skips for up to 0.1 s
// at a time (measured on Insane courses).
inline constexpr RollingSound kRollingOnSteel{.max_gain = 0.22f, .gain_exponent = 0.8f, .low_cutoff = 600.0f, .high_cutoff = 4500.0f,
                                              .min_rate = 0.80f, .max_rate = 1.25f, .turn_swell = 0.15f, .lingers = 0.25f};

// The marble's motion over the surface under it, both relative to that (`normal`). A push, a brake or a landing makes it turn
// faster or slower than it travels until the surface has gripped it, on steel for longer. The velocity along the normal (a small
// hop) and spin about the normal (drilling, G-011) don't roll it over the surface and don't count.
struct RollingMotion {
    float travelling = 0.0f; // m/s
    float turning = 0.0f;    // m/s, its rotation's surface speed
    float sliding = 0.0f;    // m/s, its surface over the other at the contact; 0 rolling without slipping
};
[[nodiscard]] inline RollingMotion rolling_motion(const glm::vec3& velocity, const glm::vec3& angular_velocity,
                                                  const glm::vec3& normal, float radius) noexcept
{
    const glm::vec3 rolling = angular_velocity - (normal * glm::dot(angular_velocity, normal));
    const glm::vec3 travel = velocity - (normal * glm::dot(velocity, normal));
    const glm::vec3 contact = travel - (glm::cross(rolling, normal) * radius);
    return {.travelling = glm::length(travel), .turning = glm::length(rolling) * radius, .sliding = glm::length(contact)};
}

struct RollingMix {
    float gain = 0.0f;
    float cutoff = 0.0f; // Hz
    float rate = 1.0f;
};
// What the loop plays at for the marble's motion, `air` seconds after it last touched the surface: its rate follows how fast it
// turns; how loud and bright it is, how fast it travels and slides.
[[nodiscard]] inline RollingMix rolling_mix(const RollingSound& sound, const RollingMotion& motion, float air) noexcept
{
    const float speed = motion.travelling + (motion.sliding * kRollingSlide);
    const float share = std::min(speed / kRollingFullSpeed, 1.0f);
    const float fade = std::min(speed / kRollingSilentBelow, 1.0f);
    const float gone = std::min(air / sound.lingers, 1.0f);
    return {.gain = sound.max_gain * fade * std::pow(share, sound.gain_exponent) * (1.0f - (gone * gone)),
            .cutoff = sound.low_cutoff * std::pow(sound.high_cutoff / sound.low_cutoff, share),
            .rate = glm::mix(sound.min_rate, sound.max_rate, std::min(motion.turning / kRollingFullSpeed, 1.0f))};
}

// What the marble's place in its turn (`angle`, radians) makes of the loop. No ball is quite round, and the ear takes how fast it
// rolls from the swell that comes round with each turn: 1.6 a second at 5 m/s, 4 at full speed.
[[nodiscard]] inline float turn_swell(float angle, float strength) noexcept
{
    return std::max(1.0f + (strength * std::sin(angle)), 0.0f);
}

// What a tie under a rail, `distance` metres off, makes of its loop: a swell as the marble passes it, a dip between two.
inline constexpr float kRollingTiePulse = 0.6f; // how strong; 0: none
[[nodiscard]] inline float tie_pulse(float distance, float strength) noexcept
{
    constexpr float kReach = 0.25f; // m
    const float near = distance / kReach;
    return std::max(1.0f + (strength * ((1.5f * std::exp(-near * near)) - 0.5f)), 0.0f);
}

// The impact knocks (A.2, HANDBOOK G-054), played once per impact, three takes per surface: walnut (the blocks and
// the spinners' hubs), the steel pegs, and the rest of the wood (the planks of platforms, ramps, movers and spinner
// arms: landing on them, or hitting a ramp's side). A take is picked per knock so repeated hits don't sound identical.
// All peak at the same level, so the impact speed alone sets their volume.
inline constexpr std::array<std::string_view, 3> kImpactBlockSoundFiles{"impact_block_1.wav", "impact_block_2.wav",
                                                                        "impact_block_3.wav"};
inline constexpr std::array<std::string_view, 3> kImpactSteelSoundFiles{"impact_steel_1.wav", "impact_steel_2.wav",
                                                                        "impact_steel_3.wav"};
inline constexpr std::array<std::string_view, 3> kImpactFloorSoundFiles{"impact_floor_1.wav", "impact_floor_2.wav",
                                                                        "impact_floor_3.wav"};
// The steel takes ring for a long time; at load they are damped by exp(-t / kImpactSteelDamping) on top of their own
// decay (about -6 dB at 0.2 s, -14 dB at 0.5 s), so a peg hit stays a tap.
inline constexpr float kImpactSteelDamping = 0.3f; // s
// The walnut takes are damped too, more gently against their short decay (about −4 dB at 50 ms, −9 dB at 0.1 s).
inline constexpr float kImpactWalnutDamping = 0.1f; // s

// An impact is a sudden change of the marble's velocity over one physics step, beyond what gravity accounts for:
// rolling, flying or riding a mover change it by a few cm/s per tick, a hit by (1 + restitution) × the closing
// speed at once (a 2 m/s bump into a block ≈ 2.6 m/s, landing from a 0.3 m drop ≈ 3 m/s). The push (4.25 m/s², under
// 0.02 m/s per tick) is too small to matter. Jolt can spread one impact over two steps, so after a knock the next
// kImpactCooldown seconds don't knock again.
//
// The threshold is per surface (G-052): wood's was 0.8 m/s for both, but merely rolling over a ramp's foot or a
// speed bump's crest rotates the velocity vector by that much at cruising speed, so the wood knock fired on plain
// rolling. Raised again after a playtest (knocks on too many small impacts): wood needs 2.5 m/s (≈ 1.9 m/s into a
// block, or a ≈ 20 cm drop); a steel peg 1.2 (≈ 0.7 m/s closing at e = 0.7), lower since a peg tap is a distinct
// event rolling rarely mimics. Wood also sits a little under
// steel in volume at the same impact (kImpactWoodGainScale, applied where the knock is played).
inline constexpr float kImpactWoodMinDelta = 2.5f;   // m/s: gentler touches make no sound
inline constexpr float kImpactSteelMinDelta = 1.2f;  // m/s
inline constexpr float kImpactWoodGainScale = 0.8f;  // × impact_gain(): wood knocks play slightly quieter
inline constexpr float kImpactSteelGainScale = 0.5f; // × impact_gain(): the steel takes are bright; half (−6 dB)
inline constexpr float kImpactFullDelta = 6.0f;     // m/s: the loudest knock
inline constexpr float kImpactGainExponent = 1.5f;
inline constexpr float kImpactMaxGain = 1.0f;
inline constexpr float kImpactCooldown = 0.08f; // s

// The course's cues (A.3), played once each as recorded: a chime when a checkpoint's flags turn green (once per
// checkpoint and run), a short piano flourish on the finish line. Both clips peak at the knocks' level.
inline constexpr std::string_view kCheckpointSoundFile = "checkpoint.wav";
inline constexpr std::string_view kFinishSoundFile = "finish.wav";
inline constexpr float kCheckpointGain = 0.6f;
inline constexpr float kFinishGain = 0.6f;

// What the debug panel (F1, PLAN 10.3b) tunes while playing: the rolling loops, the knocks' scales (kImpactWoodGainScale,
// kImpactSteelGainScale) and the cues' gains (kCheckpointGain, kFinishGain). Defaults are the constants; nothing is saved.
struct SoundTuning {
    struct Rolling {
        float max_gain = 0.0f;
        float brightness = 1.0f; // times its cutoff
        float speeding = 1.0f;   // times how far its rate is from the clip's own
        float turn_swell = 0.0f;
    };
    Rolling wood{.max_gain = kRollingOnWood.max_gain, .turn_swell = kRollingOnWood.turn_swell};
    Rolling steel{.max_gain = kRollingOnSteel.max_gain, .turn_swell = kRollingOnSteel.turn_swell};
    float rolling_tie_pulse = kRollingTiePulse;
    float wood_knock_gain = kImpactWoodGainScale;
    float steel_knock_gain = kImpactSteelGainScale;
    float checkpoint_gain = kCheckpointGain;
    float finish_gain = kFinishGain;
};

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

enum class ImpactSurface : std::uint8_t { Floor, Walnut, Steel };

// What an impact hit: the surface and the size of the piece, which sets the knock's pitch (knock_rate()): a peg's
// radius, a walnut box's thickness (its smallest dimension); 0 for the floor.
struct ImpactHit {
    ImpactSurface surface = ImpactSurface::Floor;
    float size = 0.0f; // m
};

// A box of walnut where it is now: a block, a rail, or a spinner's arm or hub posed by its body this tick.
struct WalnutBox {
    glm::vec3 centre{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 half_extents{0.0f};
};

// A block's box (`position` is the centre of its bottom face).
[[nodiscard]] inline WalnutBox walnut_box(const Block& block) noexcept
{
    return {.centre = block.position + glm::vec3{0.0f, 0.5f * block.size.y, 0.0f}, .half_extents = 0.5f * block.size};
}

// A body-space collision box of a body at `position`, `rotation`, in the world.
[[nodiscard]] inline WalnutBox walnut_box(const CollisionShape& shape, const glm::vec3& position,
                                          const glm::quat& rotation) noexcept
{
    return {.centre = position + (rotation * shape.centre),
            .rotation = rotation * shape.rotation,
            .half_extents = shape.half_extents};
}

// What the marble (centre `marble`, radius `marble_radius`) hit, from where it is just after an impact and the
// impact's push (`impulse`, the sudden change of its velocity; HANDBOOK G-054): a steel peg or a walnut box (a block, a
// rail or a spinner's hub; its cherry arm knocks as floor planks) if the marble is against it (within kPegContactSlack
// of touching) *and* the push came from it, pointing from the piece towards the marble within kImpactFacing; else the
// floor planks. Being against a piece isn't enough:
// a marble falling off a block lands on the floor right beside it, pushed up, not away from the block's side. The
// physics' deepest contact can't decide either: it is often the floor the marble rolls on as it hits a peg or a block.
// Without a push (no impact this tick) it is the floor. The facing test is tight: a real hit pushes along the line
// from the piece's nearest point to the marble's centre (the contact normal), tilted by friction at most
// atan(0.5) ≈ 27°, while a marble rolling off a speed bump lands on the floor within the slack of the bump's top edge,
// ≈ 50° from straight up.
inline constexpr float kPegContactSlack = 0.05f; // m: the marble has started bouncing off by the time we look
inline constexpr float kImpactFacing = 0.85f;    // cos 32°: the push's direction against the direction off the piece

[[nodiscard]] inline ImpactHit impact_surface(const glm::vec3& marble, float marble_radius, const glm::vec3& impulse,
                                              std::span<const Peg> pegs, std::span<const WalnutBox> walnut) noexcept
{
    const float push = glm::length(impulse);
    if (push < 1e-4f) {
        return {};
    }
    const float reach = marble_radius + kPegContactSlack;
    // `offset` runs from the piece's nearest point to the marble's centre.
    const auto hit_from = [&](const glm::vec3& offset) {
        const float distance = glm::length(offset);
        return distance <= reach && glm::dot(offset, impulse) >= kImpactFacing * distance * push;
    };
    for (const Peg& peg : pegs) {
        const glm::vec3 local = marble - peg.position;
        glm::vec2 across{local.x, local.z};
        if (const float out = glm::length(across); out > peg.radius) {
            across *= peg.radius / out;
        }
        const glm::vec3 nearest{across.x, std::clamp(local.y, 0.0f, peg.height), across.y};
        if (hit_from(local - nearest)) {
            return {.surface = ImpactSurface::Steel, .size = peg.radius};
        }
    }
    for (const WalnutBox& box : walnut) {
        const glm::vec3 local = glm::conjugate(box.rotation) * (marble - box.centre);
        const glm::vec3 offset = local - glm::clamp(local, -box.half_extents, box.half_extents);
        if (hit_from(box.rotation * offset)) {
            const glm::vec3& h = box.half_extents;
            return {.surface = ImpactSurface::Walnut, .size = 2.0f * std::min({h.x, h.y, h.z})};
        }
    }
    return {};
}

// The knock's playback rate from the size of what was hit: a bigger piece rings lower and longer, as real ones do,
// so the take plays slower (pitch and length together). Physically the pitch goes about as 1 / size; that swings too
// far across the pieces, so it is softened to (reference / size)^exponent and clamped.
// Steel: the takes sound like a thin peg already, so the thinnest peg (0.15 m) plays as recorded and nothing plays
// higher; bigger pegs drop steeply, so the sizes stay apart: 0.2 m ≈ 3 semitones lower, the 0.5 m peg at the 7
// semitone floor (a playtest: 0.15 and 0.2 m sounded alike, and pitching the thin one up sounded shrill).
// Walnut: 0.4 m plays as recorded, within ±4 semitones: a 0.8 m block ≈ 4 lower, a 0.6 m block 2.4 lower, the
// spinner's 0.48 m hub 1 lower and a 0.18 m speed bump 4 higher. The floor plays as recorded.
inline constexpr float kPegReferenceRadius = 0.15f;        // m
inline constexpr float kPegSizeExponent = 0.6f;
inline constexpr float kPegMinRate = 0.6674f;              // 2^(-7/12): 7 semitones down
inline constexpr float kWalnutReferenceThickness = 0.4f;   // m
inline constexpr float kWalnutSizeExponent = 0.35f;
inline constexpr float kWalnutMinRate = 0.7937f;           // 2^(-4/12): 4 semitones down
inline constexpr float kWalnutMaxRate = 1.2599f;           // 2^(4/12): 4 semitones up

[[nodiscard]] inline float knock_rate(const ImpactHit& hit) noexcept
{
    if (hit.surface == ImpactSurface::Floor || hit.size <= 0.0f) {
        return 1.0f;
    }
    if (hit.surface == ImpactSurface::Steel) {
        return std::clamp(std::pow(kPegReferenceRadius / hit.size, kPegSizeExponent), kPegMinRate, 1.0f);
    }
    return std::clamp(std::pow(kWalnutReferenceThickness / hit.size, kWalnutSizeExponent), kWalnutMinRate,
                      kWalnutMaxRate);
}

// Which of `count` takes the `knock`th knock on a surface plays: a hashed pick that never repeats the previous take,
// so back-to-back hits always differ.
[[nodiscard]] constexpr std::uint32_t next_take(std::uint32_t knock, std::uint32_t previous,
                                                 std::uint32_t count) noexcept
{
    if (count < 2) {
        return 0;
    }
    const std::uint32_t step = 1 + (hash32(knock) % (count - 1)); // 1..count-1: anything but the previous take
    return (previous + step) % count;
}

// The knock's volume before the wood scale: quiet at a threshold (≈ 0.27 wood, ≈ 0.09 steel), rising to
// kImpactMaxGain at kImpactFullDelta.
[[nodiscard]] inline float impact_gain(float delta) noexcept
{
    return kImpactMaxGain * std::pow(std::clamp(delta / kImpactFullDelta, 0.0f, 1.0f), kImpactGainExponent);
}

} // namespace taw
