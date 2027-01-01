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
#include <numbers>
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
    float max_rate;      // turning at `full_turning`
    float full_turning;  // m/s, the marble's surface: how fast it turns, not travels
    float rate_exponent; // of the share of that: below 1 it climbs most while slow, and little when fast already
    float turn_swell;    // how much louder and softer it gets in each turn of the marble (turn_swell())
    float lingers;       // s in the air until it is silent: a rolling marble skips, and cutting out each time is heard
};
inline constexpr float kRollingFullSpeed = 13.0f;  // m/s
inline constexpr float kRollingSilentBelow = 0.3f; // m/s: below, it fades out as the marble comes to rest
inline constexpr float kRollingSlide = 0.5f;       // of the speed the marble slides at, added to the speed heard: it scrapes
inline constexpr RollingSound kRollingOnWood{.max_gain = 0.42f, .gain_exponent = 1.0f, .low_cutoff = 350.0f, .high_cutoff = 5000.0f,
                                             .min_rate = 0.70f, .max_rate = 1.40f, .full_turning = kRollingFullSpeed, .rate_exponent = 1.0f,
                                             .turn_swell = 0.25f, .lingers = 0.12f};
// Steel is kept about 3 dB quieter to the ear than wood. On a rail the marble skips for up to 0.1 s at a time (measured on Insane
// courses). It is brighter than wood, and speeds up more: a rail is a ride. Between the wires the marble rolls on a smaller circle of
// itself, 0.37 m, and turns 1.36 times as fast as on a floor. The rate stops at 1.65: well above, it is out of tune and harsh. The
// clip must be noise more than hum: a hum whose rate climbs is a tape speeding up (HANDBOOK G-133).
inline constexpr RollingSound kRollingOnSteel{.max_gain = 0.28f, .gain_exponent = 0.8f, .low_cutoff = 900.0f, .high_cutoff = 9000.0f,
                                              .min_rate = 0.50f, .max_rate = 1.65f, .full_turning = 1.36f * kRollingFullSpeed, .rate_exponent = 0.6f,
                                              .turn_swell = 0.35f, .lingers = 0.25f};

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
            .rate = glm::mix(sound.min_rate, sound.max_rate,
                             std::pow(std::min(motion.turning / sound.full_turning, 1.0f), sound.rate_exponent))};
}

// What the marble's place in its turn (`angle`, radians) makes of the loop. No ball is quite round, and the ear takes how fast it
// rolls from the swell that comes round with each turn: 1.6 a second at 5 m/s, 4 at full speed.
[[nodiscard]] inline float turn_swell(float angle, float strength) noexcept
{
    return std::max(1.0f + (strength * std::sin(angle)), 0.0f);
}

// How much of the swells of turns and ties is left on a rail at `speed` (m/s): when they come many times a second they are a warble.
[[nodiscard]] inline float swells_left(float speed) noexcept
{
    return 1.0f - (0.75f * glm::smoothstep(6.0f, 12.0f, speed));
}
// How long the marble's turning takes to be heard (s): a landing makes it jump about.
inline constexpr float kTurningHeard = 0.15f;

// What a tie under a rail, `distance` metres off, makes of its loop: a swell as the marble passes it, a dip between two.
inline constexpr float kRollingTiePulse = 0.6f; // how strong; 0: none
[[nodiscard]] inline float tie_pulse(float distance, float strength) noexcept
{
    constexpr float kReach = 0.25f; // m
    const float near = distance / kReach;
    return std::max(1.0f + (strength * ((1.5f * std::exp(-near * near)) - 0.5f)), 0.0f);
}

// The impact knocks (A.2, HANDBOOK G-054), played once per impact, three takes per surface: walnut (the blocks and
// rails), steel, which sounds different as a peg, a spinner's beam, a disk's plate and a wire rail, and the rest of the wood
// (the planks of platforms, ramps and movers: landing on them, or hitting a ramp's side). A take is picked per knock so repeated
// hits don't sound identical.
// All peak at the same level, so the impact speed alone sets their volume.
inline constexpr std::array<std::string_view, 3> kImpactBlockSoundFiles{"impact_block_1.wav", "impact_block_2.wav",
                                                                        "impact_block_3.wav"};
inline constexpr std::array<std::string_view, 3> kImpactSteelSoundFiles{"impact_steel_1.wav", "impact_steel_2.wav",
                                                                        "impact_steel_3.wav"};
inline constexpr std::array<std::string_view, 3> kImpactBeamSoundFiles{"impact_beam_1.wav", "impact_beam_2.wav",
                                                                      "impact_beam_3.wav"};
inline constexpr std::array<std::string_view, 3> kImpactPlateSoundFiles{"impact_plate_1.wav", "impact_plate_2.wav",
                                                                       "impact_plate_3.wav"};
inline constexpr std::array<std::string_view, 3> kImpactWireSoundFiles{"impact_wire_1.wav", "impact_wire_2.wav",
                                                                      "impact_wire_3.wav"};
inline constexpr std::array<std::string_view, 3> kImpactFloorSoundFiles{"impact_floor_1.wav", "impact_floor_2.wav",
                                                                        "impact_floor_3.wav"};
// A bumper's thunk as it throws the marble away (PLAN Step 21): not damped.
inline constexpr std::array<std::string_view, 3> kImpactBrassSoundFiles{"impact_brass_1.wav", "impact_brass_2.wav",
                                                                        "impact_brass_3.wav"};
// The steel takes ring for a long time; at load they are damped by exp(-t / kImpactSteelDamping) on top of their own
// decay (about -6 dB at 0.1 s, -12 dB at 0.2 s), so a peg hit stays a tap.
inline constexpr float kImpactSteelDamping = 0.15f; // s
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
inline constexpr float kImpactSteelGainScale = 0.44f; // × impact_gain(): the steel takes are bright; less than half (−7 dB)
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

// The wind high in the sky, always playing, the menus included, and faint: about 14 dB below the rolling at its loudest. One clip
// plays twice, half its length apart and at two speeds, so one's gusts fill the other's lulls, and each drifts in loudness,
// brightness and speed: no minute sounds like the last.
inline constexpr std::string_view kWindSoundFile = "wind.wav";
inline constexpr float kWindGain = 0.065f;
inline constexpr float kWindSeam = 1.0f;   // s: the clip's end blended into its start
inline constexpr float kWindFadeIn = 4.0f; // s
struct WindLayer {
    float gain;   // of kWindGain
    float cutoff; // Hz
    float rate;
    float phase; // of its drift, radians: the layers drift apart
};
inline constexpr std::array<WindLayer, 2> kWindLayers{{{.gain = 1.0f, .cutoff = 1600.0f, .rate = 1.0f, .phase = 0.0f},
                                                       {.gain = 0.75f, .cutoff = 800.0f, .rate = 0.8f, .phase = 2.4f}}};

// `layer` after `seconds` of wind. Periods that share no multiple, so the drift doesn't repeat within a session.
[[nodiscard]] inline WindLayer drifting(const WindLayer& layer, double seconds) noexcept
{
    const auto drift = [&](double period, double offset) {
        return static_cast<float>(std::sin((2.0 * std::numbers::pi * seconds / period) + static_cast<double>(layer.phase) + offset));
    };
    const float loudness = (0.6f * drift(31.0, 0.0)) + (0.4f * drift(13.7, 1.0));
    const float brightness = (0.6f * drift(43.0, 2.0)) + (0.4f * drift(19.3, 0.5));
    const float fade = std::min(static_cast<float>(seconds) / kWindFadeIn, 1.0f);
    return {.gain = layer.gain * (1.0f + (0.35f * loudness)) * fade,
            .cutoff = layer.cutoff * std::exp2(0.66f * brightness),
            .rate = layer.rate * (1.0f + (0.06f * drift(57.0, 1.5))),
            .phase = layer.phase};
}

inline constexpr float kPieceNear = 5.0f; // m from where a moving piece reaches: half as strong as there
inline constexpr float kPieceInaudible = 0.05f; // nearness()

// What turns, a spinner's arms or a disk, sounds as long as it does, a loop each: louder and higher the faster it goes, fading
// with distance. A spinner swells as an arm comes past the marble, so a row of them has a rhythm that tells when to go (short
// swishes with silence between were too abrupt: user, by ear); a disk swells once a turn, heard to go round. Neighbours play on
// voices of their own; one further on takes over a voice when it is the louder of those that share it.
inline constexpr std::string_view kSpinnerSoundFile = "spinner.wav"; // its own swishes evened out: the arms make them
inline constexpr std::string_view kDiskSoundFile = "disk.wav";
inline constexpr std::size_t kSpinnerVoices = 4;
inline constexpr std::size_t kDiskVoices = 3;
inline constexpr float kSpinnerGain = 0.22f; // of a fast one, as it passes
inline constexpr float kDiskGain = 0.2f;     // on a fast one
inline constexpr float kSpinnerSwell = 0.5f; // how much of it is gone when the arm points away
inline constexpr float kDiskSwell = 0.25f;
inline constexpr float kTurningFast = 9.0f; // m/s at the tip or the edge, as on Insane

// How much of a moving piece's sound is left `distance` metres from where it reaches.
[[nodiscard]] inline float nearness(float distance) noexcept
{
    const float beyond = std::max(distance, 0.0f) / kPieceNear;
    return 1.0f / (1.0f + (beyond * beyond));
}
[[nodiscard]] inline float turning_nearness(const Spinner& spinner, const glm::vec3& marble) noexcept
{
    return nearness(glm::length(marble - spinner.position) - spinner.length); // 1 within its sweep or on the disk
}

// How far an arm is from pointing at the marble: 0 when it does, rising to 1 when the next one does.
[[nodiscard]] inline float past_marble(const Spinner& spinner, double seconds, const glm::vec3& marble) noexcept
{
    const glm::vec3 to = marble - spinner.position;
    const double turned = static_cast<double>(spinner.speed) * seconds * (spinner.clockwise ? -1.0 : 1.0);
    const double past = static_cast<double>(spinner.angle) + turned - static_cast<double>(glm::degrees(std::atan2(-to.z, to.x)));
    const double passes = (spinner.clockwise ? -past : past) * std::max(spinner.arms, 1) / 360.0;
    return static_cast<float>(passes - std::floor(passes));
}

struct TurningSound {
    float gain = 0.0f; // of kSpinnerGain or kDiskGain
    float rate = 1.0f;
};
// `index` is its place in the level: each spinner has a pitch a little its own, to be told from its neighbours.
[[nodiscard]] inline TurningSound turning_sound(const Spinner& spinner, double seconds, const glm::vec3& marble,
                                                std::uint32_t index, float spinner_swell) noexcept
{
    const float share = std::clamp(spinner_peaks(spinner).tip_speed / kTurningFast, 0.0f, 1.0f);
    const float gain = (0.5f + (0.5f * share)) * turning_nearness(spinner, marble);
    constexpr float kTurn = 2.0f * std::numbers::pi_v<float>;
    if (spinner.arms == 0) {
        const double turns = static_cast<double>(spinner.speed) * seconds / 360.0;
        return {.gain = gain * turn_swell(static_cast<float>(turns - std::floor(turns)) * kTurn, kDiskSwell),
                .rate = 0.7f + (0.5f * share)};
    }
    const float away = 0.5f - (0.5f * std::cos(past_marble(spinner, seconds, marble) * kTurn));
    return {.gain = gain * (1.0f - (spinner_swell * away)),
            .rate = (0.75f + (0.5f * share)) * (0.92f + (0.16f * hash01(index, 0)))};
}

// The wood creaks now and then, somewhere: faint, at any moment, nearer or further, from smaller or bigger planks.
inline constexpr std::array<std::string_view, 5> kCreakSoundFiles{"creak_1.wav", "creak_2.wav", "creak_3.wav", "creak_4.wav",
                                                                  "creak_5.wav"};
inline constexpr float kCreakGain = 0.1f; // of the nearest
struct Creak {
    float wait = 0.0f; // s since the one before
    float gain = 0.0f; // of kCreakGain
    float rate = 1.0f;
};
[[nodiscard]] inline Creak creak(std::uint32_t which) noexcept
{
    return {.wait = 2.0f + (6.0f * hash01(which, 11)), .gain = 0.35f + (0.65f * hash01(which, 12)),
            .rate = 0.6f + (0.45f * hash01(which, 13))};
}

// The track falling away behind the marble: knocks of dense wooden blocks, without their deep bass.
// Every piece that goes knocks at once and a few times more against its neighbours (Rattle), so it follows how fast the track falls.
inline constexpr std::array<std::string_view, 12> kCollapseSoundFiles{
    "collapse_1.wav", "collapse_2.wav", "collapse_3.wav", "collapse_4.wav",  "collapse_5.wav",  "collapse_6.wav",
    "collapse_7.wav", "collapse_8.wav", "collapse_9.wav", "collapse_10.wav", "collapse_11.wav", "collapse_12.wav"};
// Steel rails that fall clank, deep and dull: they don't ring as a peg that is hit.
inline constexpr std::array<std::string_view, 3> kCollapseSteelSoundFiles{"collapse_steel_1.wav", "collapse_steel_2.wav",
                                                                          "collapse_steel_3.wav"};
inline constexpr int kRattles = 2; // knocks of a wooden piece after its first
struct Rattle {
    float wait = 0.0f; // s after the piece went
    float gain = 1.0f; // of its first knock's
    float rate = 1.0f;
};
[[nodiscard]] inline Rattle rattle(std::uint32_t piece, int which) noexcept
{
    const std::uint32_t salt = 20U + (3U * static_cast<std::uint32_t>(which));
    return {.wait = (0.13f * static_cast<float>(which)) + 0.03f + (0.13f * hash01(piece, salt)),
            .gain = 0.45f + (0.35f * hash01(piece, salt + 1)), .rate = 0.75f + (0.55f * hash01(piece, salt + 2))};
}

// What travels whooshes once a move, loudest halfway, when it is fastest: the slower it goes the longer and deeper. A block that
// slides across the way or rises out of it has three short takes; a shuttle or a lift, a soft one stretched over its whole move.
inline constexpr std::array<std::string_view, 3> kBlockSoundFiles{"whoosh_1.wav", "whoosh_2.wav", "whoosh_3.wav"};
inline constexpr std::string_view kShortDeckSoundFile = "deck_short.wav";
inline constexpr std::string_view kLongDeckSoundFile = "deck_long.wav";
inline constexpr float kBlockGain = 0.3f;   // of a fast one, right beside it
inline constexpr float kDeckGain = 0.2f;    // on a fast one

enum class MoverKind : std::uint8_t { Block, ShortDeck, LongDeck };
struct Whoosh {
    MoverKind kind = MoverKind::Block;
    bool starts = false; // in the tick that ends at `seconds`
    float peak = 0.0f;   // s from its start to its loudest
    float gain = 0.0f;   // of kBlockGain or kDeckGain
    float rate = 1.0f;
};
// `index` is its place in the level: no two moves in a row, and no two movers, sound quite the same.
[[nodiscard]] inline Whoosh whoosh(const Mover& mover, double seconds, double dt, std::uint32_t index) noexcept
{
    const double half = static_cast<double>(mover.period) / 2.0; // from one move to the next
    const double leg = half - static_cast<double>(mover.dwell);
    const auto lasts = static_cast<float>(leg);
    // The takes: the move each fits as recorded, and where it is loudest (s), measured. A deck's is heard a little into its
    // rests; the one that needs the least stretching plays.
    struct Take {
        float fits;
        float peak;
    };
    constexpr Take kBlock{.fits = 0.65f, .peak = 0.32f};
    constexpr Take kShort{.fits = 1.61f, .peak = 1.24f};
    constexpr Take kLong{.fits = 2.56f, .peak = 1.99f};
    Whoosh sound;
    Take take = kBlock;
    float fastest = 7.0f; // m/s, as on Insane
    float highest_rate = 1.15f;
    if (mover.size.y < kBlockHeight) {
        const bool is_short = lasts * lasts < kShort.fits * kLong.fits;
        sound.kind = is_short ? MoverKind::ShortDeck : MoverKind::LongDeck;
        take = is_short ? kShort : kLong;
        fastest = 5.0f;
        highest_rate = 1.4f;
    }
    // Moves are halfway, and so fastest, `half` apart. The one coming up:
    const double before = seconds - dt + static_cast<double>(mover.phase) - static_cast<double>(mover.dwell) - (leg / 2.0);
    const double move = std::floor(before / half) + 1.0;
    const float varied = hash01(index, static_cast<std::uint32_t>(static_cast<std::int64_t>(move)));
    sound.rate = std::clamp(take.fits / lasts, 0.6f, highest_rate) * (0.93f + (0.14f * varied));
    sound.peak = take.peak / sound.rate;
    sound.gain = 0.45f + (0.55f * std::clamp(mover_peaks(mover).speed / fastest, 0.0f, 1.0f));
    const double wait = (move * half) - before - static_cast<double>(sound.peak); // until it is due
    sound.starts = wait > 0.0 && wait <= dt;
    return sound;
}

// From the marble to the box a mover travels within.
[[nodiscard]] inline float distance_to_travel(const Mover& mover, const glm::vec3& marble) noexcept
{
    const glm::vec3 half{mover.size.x / 2.0f, 0.0f, mover.size.z / 2.0f};
    const glm::vec3 end = mover.position + mover.travel;
    const glm::vec3 low = glm::min(mover.position, end) - half - glm::vec3{0.0f, mover.size.y, 0.0f};
    return glm::length(marble - glm::clamp(marble, low, glm::max(mover.position, end) + half));
}

// What the debug panel (F1, PLAN 10.3b) tunes while playing: the rolling loops, the knocks' scales (kImpactWoodGainScale,
// kImpactSteelGainScale) the cues' gains (kCheckpointGain, kFinishGain), the wind's and the moving pieces'. Defaults are the constants; nothing is saved.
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
    float brass_knock_gain = 0.3f; // a bumper's thunk, about as loud as the hardest wood knock
    float checkpoint_gain = kCheckpointGain;
    float finish_gain = kFinishGain;
    float crack_gain = 0.3f; // track falling away behind the marble
    float rail_gain = 0.22f;  // and steel rails
    float wind_gain = kWindGain;
    float creak_gain = kCreakGain;
    float spinner_gain = kSpinnerGain;
    float spinner_swell = kSpinnerSwell;
    float disk_gain = kDiskGain;
    float block_gain = kBlockGain;
    float deck_gain = kDeckGain;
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
    // The next impact counts however soon after the last it comes: a bumper's kick, right after landing beside it.
    void rearm() noexcept { cooldown_ = 0.0f; }

private:
    float cooldown_ = 0.0f;
};

// Steel: a peg. Beam: a spinner's arm or hub; Plate: a disk; Wire: a wire rail: steel too, but each with its own sound.
enum class ImpactSurface : std::uint8_t { Floor, Walnut, Steel, Brass, Beam, Plate, Wire };
[[nodiscard]] constexpr bool is_metal(ImpactSurface surface) noexcept
{
    return surface != ImpactSurface::Floor && surface != ImpactSurface::Walnut;
}

// What an impact hit: the surface and the size of the piece, which sets the knock's pitch (knock_rate()): a peg's
// radius, a walnut box's thickness (its smallest dimension); 0 for the floor and for brass (a bumper that kicked).
struct ImpactHit {
    ImpactSurface surface = ImpactSurface::Floor;
    float size = 0.0f; // m
};

// A box of walnut where it is now: a block, a rail, or a spinner's arm or hub posed by its body this tick.
struct WalnutBox {
    glm::vec3 centre{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 half_extents{0.0f};
    bool steel = false; // not walnut after all: a spinner's arm or hub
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
// impact's push (`impulse`, the sudden change of its velocity; HANDBOOK G-054): a steel peg, a walnut box (a block or a
// rail) or a spinner's steel one if the marble is against it (within kPegContactSlack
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

// Whether the marble, `local` from the middle of a disk's top, was pushed (`impulse`) by the disk: off its top or its rim.
[[nodiscard]] inline bool hits_disk(const glm::vec3& local, float disk_radius, const glm::vec3& impulse) noexcept
{
    const glm::vec2 across{local.x, local.z};
    const float out = glm::length(across);
    const glm::vec2 near = out > disk_radius ? across * (disk_radius / out) : across;
    const glm::vec3 offset = local - glm::vec3{near.x, std::clamp(local.y, -kDiskThickness, 0.0f), near.y};
    const float distance = glm::length(offset);
    return distance <= kMarbleRadius + kPegContactSlack && glm::dot(offset, impulse) >= kImpactFacing * distance * glm::length(impulse);
}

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
            if (box.steel) {
                return {.surface = ImpactSurface::Beam};
            }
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
// Walnut: 0.4 m plays as recorded, within ±4 semitones: a 0.8 m block ≈ 4 lower, a 0.6 m block 2.4 lower
// and a 0.18 m speed bump 4 higher. The floor plays as recorded.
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
