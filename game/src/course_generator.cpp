#include "course_generator.hpp"

#include "hash.hpp"
#include "marble.hpp"
#include "play_camera.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <format>
#include <initializer_list>
#include <limits>
#include <span>
#include <utility>

namespace taw {
namespace {

// Everything is laid out in whole centimetres (positions in millimetres: a middle between two edges), so the rounding
// of float arithmetic can't make two machines' courses differ, and the files read like hand-made ones.
float cm(float metres) noexcept
{
    return (std::round(metres * 100.0f) / 100.0f) + 0.0f; // never -0, which a file reads back as 0
}
glm::vec3 mm(const glm::vec3& v) noexcept
{
    return glm::round(v * 1000.0f) / 1000.0f;
}

// Our own random numbers: the standard library's distributions differ between implementations.
class Random {
public:
    explicit Random(std::uint32_t seed) noexcept : state_{hash32(seed)} {}

    // 0 to count - 1.
    [[nodiscard]] std::uint32_t below(std::uint32_t count) noexcept
    {
        state_ += 0x9e3779b9U; // a Weyl sequence, mixed by the hash
        return hash32(state_) % count;
    }
    // Low to high, in whole centimetres.
    [[nodiscard]] float between(float low, float high) noexcept
    {
        const float steps = std::round((high - low) * 100.0f);
        return cm(low + (static_cast<float>(below(static_cast<std::uint32_t>(steps) + 1)) / 100.0f));
    }
    [[nodiscard]] float sign() noexcept { return below(2) == 0 ? -1.0f : 1.0f; }

private:
    std::uint32_t state_;
};

// The numbers of one difficulty (metres, seconds, m/s, slopes as rise over length); PLAN 15.4d3 has the reasons.
struct Sizes {
    float track; // the ordinary width
    float slope_low; // of long descents
    float slope_high;
    float pace; // to steer round what a stretch of track misses or has standing on it; the other paces go with it
    float gap;  // how wide gaps are beside difficulty 3's
    float push; // of the full push, on the way to a jump
    float plank; // a plank's width: the marble is 1 m across, so only its middle has to stay on
    float open;  // beside a wall
    float narrow; // share of the track that a narrow stretch keeps
    float bend_low; // m, how tight curves are
    float bend_high;
    float rows;     // m, from one row of pegs or walls to the next
    std::uint32_t more_rows; // than two or three
    float peg_low;  // m, how far off the middle a peg to steer round stands: the nearer, the further aside to go
    float peg_high;
    std::uint32_t curve_pegs; // in ten level curves, how many have a peg
    float deck; // a shuttle's length
    float shuttle_dwell; // how long it stays at each side
    float shuttle_leg;   // and how long it takes across
    float ride_dwell;    // the same for lifts and ferries
    float ride_leg;
    float spinner_speed; // degrees per second
    std::uint32_t rope_speed; // a skipping rope's, at least
    std::uint32_t runs;
    std::uint32_t sections; // of a run, before the course's time adds or drops some
    float shortest; // s, for the test driver
    float longest;
};
constexpr std::array<Sizes, kMaxCourseDifficulty> kSizes{{
    {.track = 3.6f, .slope_low = 0.16f, .slope_high = 0.20f, .pace = 4.5f, .gap = 0.61f, .push = 0.4f, .plank = 1.3f, .open = 2.1f,
     .narrow = 0.43f, .bend_low = 7.0f, .bend_high = 10.0f, .rows = 6.0f, .more_rows = 0, .peg_low = 0.6f, .peg_high = 0.6f, .curve_pegs = 0,
     .deck = 3.2f, .shuttle_dwell = 0.6f, .shuttle_leg = 3.0f, .ride_dwell = 1.8f, .ride_leg = 2.6f, .spinner_speed = 48.0f,
     .rope_speed = 60, .runs = 2, .sections = 2, .shortest = 30.0f, .longest = 40.0f},
    {.track = 3.3f, .slope_low = 0.22f, .slope_high = 0.28f, .pace = 5.5f, .gap = 0.79f, .push = 0.5f, .plank = 1.1f, .open = 1.9f,
     .narrow = 0.43f, .bend_low = 6.0f, .bend_high = 9.0f, .rows = 6.0f, .more_rows = 0, .peg_low = 0.6f, .peg_high = 0.6f, .curve_pegs = 1,
     .deck = 2.8f, .shuttle_dwell = 0.5f, .shuttle_leg = 2.7f, .ride_dwell = 1.7f, .ride_leg = 2.5f, .spinner_speed = 62.0f,
     .rope_speed = 75, .runs = 3, .sections = 1, .shortest = 35.0f, .longest = 45.0f},
    {.track = 3.0f, .slope_low = 0.28f, .slope_high = 0.36f, .pace = 6.5f, .gap = 1.0f, .push = 0.6f, .plank = 0.9f, .open = 1.7f,
     .narrow = 0.43f, .bend_low = 5.5f, .bend_high = 8.5f, .rows = 6.0f, .more_rows = 0, .peg_low = 0.5f, .peg_high = 0.6f, .curve_pegs = 3,
     .deck = 2.4f, .shuttle_dwell = 0.4f, .shuttle_leg = 2.4f, .ride_dwell = 1.6f, .ride_leg = 2.4f, .spinner_speed = 78.0f,
     .rope_speed = 90, .runs = 3, .sections = 2, .shortest = 45.0f, .longest = 60.0f},
    {.track = 2.6f, .slope_low = 0.30f, .slope_high = 0.38f, .pace = 7.0f, .gap = 1.0f, .push = 0.75f, .plank = 0.7f, .open = 1.55f,
     .narrow = 0.43f, .bend_low = 5.0f, .bend_high = 7.5f, .rows = 6.4f, .more_rows = 1, .peg_low = 0.45f, .peg_high = 0.6f, .curve_pegs = 4,
     .deck = 2.2f, .shuttle_dwell = 0.35f, .shuttle_leg = 2.2f, .ride_dwell = 1.4f, .ride_leg = 2.3f, .spinner_speed = 100.0f,
     .rope_speed = 100, .runs = 4, .sections = 2, .shortest = 55.0f, .longest = 75.0f},
    {.track = 2.1f, .slope_low = 0.36f, .slope_high = 0.46f, .pace = 8.2f, .gap = 1.0f, .push = 0.9f, .plank = 0.42f, .open = 1.4f,
     .narrow = 0.36f, .bend_low = 4.0f, .bend_high = 6.0f, .rows = 6.2f, .more_rows = 2, .peg_low = 0.3f, .peg_high = 0.55f, .curve_pegs = 7,
     .deck = 1.9f, .shuttle_dwell = 0.2f, .shuttle_leg = 1.6f, .ride_dwell = 1.3f, .ride_leg = 2.1f, .spinner_speed = 135.0f,
     .rope_speed = 125, .runs = 5, .sections = 2, .shortest = 60.0f, .longest = 90.0f},
}};

constexpr float kThickness = 0.3f;
constexpr float kBlockHeight = 0.6f;
constexpr float kBlockDepth = 0.4f;
// New track keeps this far from older track beside it, or this far above or below it.
constexpr float kBeside = 0.9f;
constexpr float kAbove = 2.1f;

// A course folds, so later track lies below or beside older track, in reach of a fall. How much one may skip is limited
// (most_skipped(), HANDBOOK G-116): beyond that a piece stays out of reach of a marble leaving at kLeaveSpeed.
constexpr float kLeaveSpeed = kPushTopSpeed;
// A jump lifts it at this speed on top of a climb's, which slows it down to kClimbLeaveSpeed at most (as find_skip() launches it).
constexpr float kJumpRise = 3.14f;       // m/s, sqrt(2 g kJumpHeight) rounded up
constexpr float kClimbLeaveSpeed = 7.6f; // m/s
constexpr float kDownhill = 14.02f;      // m/s^2, twice what a slope gives a rolling marble per metre down (5/7 g)
constexpr float kHop = 0.25f;        // m, how much higher than the edge it may be: a bump, or its round underside
// A peg or block on its own section throws it steeper still: seen onto track 1.4 m higher.
constexpr float kThrowRise = 5.2f;  // m/s
constexpr float kThrowSpeed = 5.1f; // m/s, across: what is left of its full speed
// Thrown up like that and jumping right away, it gets higher and further still.
constexpr float kThrowJumpRise = 6.0f;  // m/s
constexpr float kThrowJumpSpeed = 6.5f; // m/s, across
// Pushed at a halfpipe's wall at the flat's top speed, and jumping on it, it leaves over the rim steeply.
constexpr float kRimRise = 6.0f;  // m/s
constexpr float kRimSpeed = 3.0f; // m/s, across
constexpr float kLandingEdge = 0.5f; // m, how far short of a piece its middle can be and still climb onto its edge
// It can also clip the next section's edge, which throws it up, a little slower: up to 3.1 m/s seen in find_skip(). It is a
// section further then, so this counts from one section more on.
constexpr float kClipRise = 3.2f;  // m/s
constexpr float kClipSpeed = 6.5f; // m/s, across
constexpr float kMostSkippedShare = 0.34f; // of a course's sections, by all falls together
constexpr float kClipAway = 1.5f;  // m, from the edge it left to the one it clips

// The route's speeds (m/s): what a careful player manages, not the fastest line. Those of a run are difficulty 3's
// (Builder::paced()).
constexpr float kCruise = 4.0f;
constexpr float kCareful = 2.6f;
constexpr float kJumpPace = 8.5f; // the gaps are made for this at most, however fast it comes
constexpr float kPadsPace = 7.0f;
constexpr float kWallsPace = 4.5f;
constexpr float kPegFieldPace = 5.0f;
constexpr float kPlankRunPace = 4.5f;
constexpr float kTimingPace = 4.8f; // onto a moving deck, over an arm
constexpr float kShapePace = 6.5f;  // Sizes::pace
// At every difficulty: a ramp ahead asks for speed.
constexpr float kKickerPace = 10.5f;
constexpr float kKickerPush = 0.9f;

constexpr float kCourseArea = 400.0f; // m, as wide as a course may get
constexpr float kBigDrop = 3.0f;      // m
constexpr float kRailHeight = 0.7f;   // m
constexpr float kRailWidth = 0.12f;
constexpr float kRailInside = 0.08f; // its middle, from the track's edge: flush with it, their sides would flicker

// How fast a marble that comes at `speed` is after `length` metres that fall by `drop`, with `share` of the full push.
float rolled(float speed, float length, float drop, float share) noexcept
{
    constexpr float kStep = 0.1f;
    const float downhill = kDownhill * 0.5f * drop / length;
    float squared = speed * speed;
    const auto steps = static_cast<int>(std::ceil(length / kStep));
    for (int step = 0; step < steps; ++step) {
        const float v = std::sqrt(squared);
        const float pushed = share * kPushAcceleration * std::max(1.0f - (v / kPushTopSpeed), 0.0f);
        squared = std::max(squared + (2.0f * kStep * (pushed + downhill - kRollingResistance - (kRollingDrag * v))), 1.0f);
    }
    return cm(std::sqrt(squared));
}

// How long a marble going up at `up` is in the air until it is `drop` lower.
float air_time(float up, float drop) noexcept
{
    return (up + std::sqrt((up * up) + (2.0f * 9.81f * drop))) / 9.81f;
}

// A piece's space: the box it takes (a mover's, all along its travel) and how its top slopes along X or Z.
struct Space {
    glm::vec3 low{0.0f};
    glm::vec3 high{0.0f};
    glm::vec3 rise{0.0f}; // per metre along x and z (one of them, or none), from the corner where the top is lowest
    std::size_t unit = 0;      // the section it belongs to, counting corners
    std::uint32_t section = 0; // the same, not counting corners and checkpoints
    float climb = 0.0f;        // the slope of a ramp the course goes up: a fast marble flies off its top as off a jump
    float rim = 0.0f;          // how high a halfpipe's walls stand over its bottom
    float speed = kLeaveSpeed; // the fastest a marble gets here along `way`: more than kLeaveSpeed after a descent
    glm::vec3 way{0.0f};       // the course's direction here
    std::uint32_t leg = 0;     // the checkpoints before it
    bool checkpoint = false;   // a checkpoint's own platform
    bool throws = false;       // pegs, blocks or walls stand on it
    bool pegged = false;       // a curve with a peg
    bool below_spiral = false; // the lower part of a spiral
    bool uneven = false;       // a falling or banked curve: its top is anywhere between low and high
    bool air = false;          // nothing to roll on: where the marble falls through
    bool moving = false;       // a mover's whole travel: kept clear, but not a wall in front of the camera
    float lift = 0.0f;         // a mover's fastest, up and across: a jump off it takes that along
    float drift = 0.0f;

    [[nodiscard]] float top_at(float x, float z) const noexcept
    {
        const float along_x = rise.x > 0.0f ? (x - low.x) * rise.x : (x - high.x) * rise.x;
        const float along_z = rise.z > 0.0f ? (z - low.z) * rise.z : (z - high.z) * rise.z;
        return rise.x == 0.0f && rise.z == 0.0f ? high.y : low.y + kThickness + along_x + along_z;
    }
};

// A piece's part `index` of `count` along its slope, as a box whose low and high are its top's (all heights a mover's
// top takes).
Bounds top_part(const Space& space, int index, int count) noexcept
{
    glm::vec3 low = space.low;
    glm::vec3 high = space.high;
    if (space.moving || count == 1) {
        low.y += space.moving || space.uneven ? kThickness : high.y - low.y;
        return {.min = low, .max = high};
    }
    const int axis = space.rise.x != 0.0f ? 0 : 2;
    const float step = (high[axis] - low[axis]) / static_cast<float>(count);
    low[axis] += step * static_cast<float>(index);
    high[axis] = low[axis] + step;
    const float one_end = space.top_at(low.x, low.z);
    const float other_end = space.top_at(high.x, high.z);
    low.y = std::min(one_end, other_end);
    high.y = std::max(one_end, other_end);
    return {.min = low, .max = high};
}

// Whether a marble going up at `rise` and on at `speed`, straight from `from` to `to`, crosses `line` where it takes it: not
// past its end, nor too high.
bool passes_line(const CourseLine& line, const glm::vec3& from, const glm::vec3& to, float rise, float speed, bool slower) noexcept
{
    const glm::vec3 normal{-line.across.z, 0.0f, line.across.x};
    const float before = glm::dot(from - line.position, normal);
    const float after = glm::dot(to - line.position, normal);
    if (before * after >= 0.0f) {
        return false;
    }
    const glm::vec3 at = from + ((to - from) * (before / (before - after)));
    float seconds = glm::distance(glm::vec2{at.x, at.z}, glm::vec2{from.x, from.z}) / speed;
    if (slower) { // it may be at its highest there: a slower one takes longer to get there
        seconds = std::max(seconds, rise / 9.81f);
    }
    const float above = from.y + (rise * seconds) - (0.5f * 9.81f * seconds * seconds) - line.position.y;
    constexpr float kSafely = 0.2f; // m, below the highest that still counts
    return std::abs(glm::dot(at - line.position, line.across)) < line.half_length && above < kLineHeight - kSafely;
}

// Whether some straight way of at most `reach` from `a` to `b`, seen from above, misses `line`: tried between a few places
// on each.
bool gets_round(const Bounds& a, const Bounds& b, const CourseLine& line, float reach, float rise, float speed,
                bool throws) noexcept
{
    constexpr int kPlaces = 4;
    const auto place = [](const Bounds& box, int index) {
        const auto part = [](int i) { return static_cast<float>(i) / static_cast<float>(kPlaces - 1); };
        const glm::vec3 share{part(index % kPlaces), 1.0f, part(index / kPlaces)};
        return box.min + ((box.max - box.min) * share);
    };
    for (int i = 0; i < kPlaces * kPlaces; ++i) {
        for (int j = 0; j < kPlaces * kPlaces; ++j) {
            const glm::vec3 from = place(a, i);
            const glm::vec3 to = place(b, j);
            const float x = to.x - from.x;
            const float z = to.z - from.z;
            if ((x * x) + (z * z) < reach * reach &&
                (!passes_line(line, from, to, rise, speed, true) ||
                 (throws && !passes_line(line, from, to, kThrowJumpRise, kThrowJumpSpeed, false)))) {
                return true;
            }
        }
    }
    return false;
}

// Whether a marble leaving `from` at its fastest, rolling or jumping and steering on in the air, can come down on `to`;
// with `clipping`, off an edge of the track between them too. Track that would stop it is ignored. With `line`, only
// ways that miss that checkpoint count.
bool can_reach(const Space& from, const Space& to, bool clipping, const CourseLine* line = nullptr) noexcept
{
    // How far it gets in the air.
    const auto flight = [](float speed, float seconds) {
        return (speed * seconds) + (0.5f * kAssistAcceleration * seconds * seconds);
    };
    const auto reaches = [&](const Bounds& a, const Bounds& b, const CourseLine* past) {
        const float drop = a.max.y - b.min.y;
        // Thrown up at `up`, moving on at `speed`: how far it is when it comes down on `b`; 0 when that is too high.
        const auto thrown = [&](float up, float speed, float higher = 0.0f) { // from `higher` above `a`
            const float falling = (up * up) + (2.0f * 9.81f * (drop + kHop + higher)); // its speed there, squared
            return falling > 0.0f ? flight(speed, (up + std::sqrt(falling)) / 9.81f) : 0.0f;
        };
        const float x = std::max({a.min.x - b.max.x, b.min.x - a.max.x, 0.0f});
        const float z = std::max({a.min.z - b.max.z, b.min.z - a.max.z, 0.0f});
        // It is faster than kLeaveSpeed only the way the course goes.
        const bool along_x = from.way.x != 0.0f;
        const bool ahead = along_x ? (from.way.x > 0.0f ? b.max.x > a.min.x : b.min.x < a.max.x) && x >= z
                                   : (from.way.z > 0.0f ? b.max.z > a.min.z : b.min.z < a.max.z) && z >= x;
        const float speed = (ahead || from.uneven ? from.speed : kLeaveSpeed) + from.drift; // round a curve every way is ahead
        // Up a kicker it loses what the climb takes.
        const float lost = kDownhill * (from.high.y - from.low.y - kThickness);
        const float jump_speed = from.climb > 0.0f ? std::max(kClimbLeaveSpeed, std::sqrt(std::max((speed * speed) - lost, 0.0f))) : speed;
        const float jump_rise = (jump_speed * from.climb) + kJumpRise + from.lift;
        float reach = std::max(thrown(speed * from.climb, speed), thrown(jump_rise, jump_speed));
        if (clipping) {
            const float clipped = thrown(kClipRise, kClipSpeed);
            reach = std::max({reach, clipped > 0.0f ? kClipAway + clipped : 0.0f, thrown(kThrowRise, kThrowSpeed)});
        }
        if (from.throws) {
            reach = std::max(reach, thrown(kThrowJumpRise, kThrowJumpSpeed, kBlockHeight)); // off a block's top
        }
        if (from.rim > 0.0f) {
            reach = std::max(reach, thrown(kRimRise, kRimSpeed, from.rim)); // swung up its wall and over
        }
        if (reach <= 0.0f) {
            return false; // `to` is too high
        }
        reach += kLandingEdge;
        return (x * x) + (z * z) < reach * reach &&
               (past == nullptr || gets_round(a, b, *past, reach, jump_rise, jump_speed, from.throws));
    };
    const auto parts = [](const Space& space) { return space.rise == glm::vec3{0.0f} ? 1 : 8; };
    // The whole pieces first: most are far apart.
    if (!reaches({.min = from.low, .max = from.high}, {.min = to.low, .max = to.high}, nullptr)) {
        return false;
    }
    for (int i = 0; i < parts(from); ++i) {
        for (int j = 0; j < parts(to); ++j) {
            if (reaches(top_part(from, i, parts(from)), top_part(to, j, parts(to)), line)) {
                return true;
            }
        }
    }
    return false;
}

// What laying a section changes, so one that doesn't fit is undone by putting the copy back.
struct State {
    GeneratedCourse course;
    std::vector<Space> spaces;
    std::vector<glm::vec3> watched; // where the marble must be in view
    Bounds area = kEmptyBounds;     // around all of them
    glm::vec3 cursor{0.0f};         // the middle of the track's far edge, on the surface
    Direction heading = Direction::Forward;
    std::size_t units = 0;
    std::uint32_t sections = 0;
    float speed = kLeaveSpeed; // the fastest a marble gets here
    float pace = 0.0f;         // and what a careful player has here: a run's gaps are made for it
    // For each section, the most sections all falls on the way to it can skip together.
    std::vector<std::uint32_t> skipped{0};
};

// One section of a course of runs, planned before it is laid.
struct RunSection {
    SectionKind kind;
    bool new_run = false; // behind a pad to settle on, a turn and a checkpoint
    float descent = 18.0f; // m, how long a long descent is at least
};

// The first number drawn, so that a course's name needs no more than its recipe and version.
CourseTheme draw_theme(Random& random, std::uint8_t difficulty, std::uint32_t version) noexcept
{
    if (version >= kRunsVersion && difficulty == 1) {
        return static_cast<CourseTheme>(random.below(2)); // Speed or Jumps
    }
    return static_cast<CourseTheme>(random.below(version < kHeightVersion ? 4 : 5));
}

// Which runs a course holds (PLAN 15.4): its theme decides two in three of them. `sections`: how many in all, not counting
// the descent each run starts with.
std::vector<RunSection> plan_runs(Random random, std::uint8_t difficulty, std::uint32_t runs, std::uint32_t sections)
{
    using enum SectionKind;
    static constexpr std::array kGentleSpeedRun{Hills, Chute, Weave, Curve, SpinnerRow, Curve};
    static constexpr std::array kGentleJumpsRun{Hole, Hurdles, Pads, Hole, Hills, Curve, SpinnerRow};
    static constexpr std::array kSpeedRun{Pipe, Kicker, LongDescent, Curve, Hills, Chute, Weave, Curve, SpinnerRow};
    static constexpr std::array kJumpsRun{Hole, Hurdles, Pads, Kicker, Weave, Hills, Curve, SpinnerRow};
    static constexpr std::array kTimingRun{ShuttleHop, SkippingRope, SpinnerRow, Spinner, ShuttleHop, SpinnerRow, Ferry, Lift};
    static constexpr std::array kPrecisionRun{PlankRun, NarrowS, Walls, PegField, PlankRun, Weave, SpinnerRow};
    static constexpr std::array kHeightRun{RollingClimb, Spiral, BigDrop, WideFork, RollingClimb, Curve, BigDrop, Lift};
    static constexpr std::array<std::span<const SectionKind>, 2> kGentleRuns{kGentleSpeedRun, kGentleJumpsRun};
    static constexpr std::array<std::span<const SectionKind>, 5> kAllRuns{kSpeedRun, kJumpsRun, kTimingRun, kPrecisionRun,
                                                                          kHeightRun}; // CourseTheme's order
    const std::span<const std::span<const SectionKind>> choice =
        difficulty == 1 ? std::span<const std::span<const SectionKind>>{kGentleRuns} : kAllRuns;
    const auto count_of = static_cast<std::uint32_t>(choice.size());
    const auto theme = static_cast<std::uint32_t>(draw_theme(random, difficulty, kGeneratorVersion));
    const std::uint32_t runs_seed = random.below(std::numeric_limits<std::uint32_t>::max());
    std::vector<RunSection> plan;
    std::uint32_t pipes = 0; // hundreds of planks each
    bool forked = false;     // once is enough
    for (std::uint32_t run = 0; run < runs; ++run) {
        // Numbers of its own, so that a longer or shorter run leaves the others as they are.
        Random draw{hash32(runs_seed + run)};
        // The first run always shows the theme.
        const bool themed = run == 0 || draw.below(3) != 0;
        const std::uint32_t others = draw.below(count_of - 1);
        const std::uint32_t about = themed ? theme : (theme + 1 + others) % count_of;
        const std::span<const SectionKind> kinds = choice[about];
        // Slower sections need no long way down to them.
        const bool slow = about >= static_cast<std::uint32_t>(CourseTheme::Timing);
        plan.push_back({.kind = LongDescent, .new_run = run > 0, .descent = slow || difficulty == 1 ? 9.0f : 18.0f});
        const std::uint32_t count = (sections / runs) + (run < sections % runs ? 1U : 0U);
        const auto rides = [](SectionKind kind) { return kind == Ferry || kind == Lift; };
        bool ridden = false; // a ride stops the run: at most one
        bool spiralled = false;
        for (std::uint32_t laid = 0; laid < count;) {
            const SectionKind kind = kinds[draw.below(static_cast<std::uint32_t>(kinds.size()))];
            if (kind == plan.back().kind || (kind == Pipe && pipes == (runs > 2 ? 1U : 2U)) || (ridden && rides(kind)) ||
                (kind == WideFork && forked) || (kind == Spiral && (spiralled || laid + 1 == count))) {
                continue;
            }
            if (kind == Spiral && plan.back().kind != RollingClimb) {
                plan.push_back({.kind = RollingClimb}); // the spiral passes over it, so it must come up
                ++laid;
            }
            spiralled = spiralled || kind == Spiral;
            pipes += kind == Pipe ? 1U : 0U;
            ridden = ridden || rides(kind);
            forked = forked || kind == WideFork;
            plan.push_back({.kind = kind});
            ++laid;
        }
    }
    return plan;
}

Random plan_random(const CourseRecipe& recipe) noexcept
{
    return Random{hash32(recipe.seed) ^ recipe.difficulty};
}

// A State to go back to. Laying only adds to the lists, so cutting them short again is enough; copying a whole course for
// every try is most of the time a course takes.
class Mark {
public:
    explicit Mark(const State& s)
        : sizes_{sizes(s)}, area_{s.area}, cursor_{s.cursor}, heading_{s.heading}, units_{s.units}, sections_{s.sections},
          speed_{s.speed}, pace_{s.pace}, skipped_{s.skipped}
    {
    }
    void restore(State& s) const
    {
        std::size_t i = 0;
        each_list(s, [&](auto& list) { list.erase(list.begin() + static_cast<std::ptrdiff_t>(sizes_[i++]), list.end()); });
        s.area = area_;
        s.cursor = cursor_;
        s.heading = heading_;
        s.units = units_;
        s.sections = sections_;
        s.speed = speed_;
        s.pace = pace_;
        s.skipped = skipped_;
    }
    [[nodiscard]] std::size_t spaces() const noexcept { return sizes_[0]; }
    [[nodiscard]] std::size_t watched() const noexcept { return sizes_[1]; }

private:
    static constexpr std::size_t kLists = 27;

    template <class AnyState, class Visit>
    static void each_list(AnyState& s, const Visit& visit)
    {
        visit(s.spaces);
        visit(s.watched);
        visit(s.course.safe_route);
        visit(s.course.bold_route);
        visit(s.course.platform_sections);
        visit(s.course.ramp_sections);
        visit(s.course.platform_legs);
        visit(s.course.ramp_legs);
        visit(s.course.pipe_sections);
        visit(s.course.pipe_legs);
        visit(s.course.level.halfpipes);
        visit(s.course.bend_sections);
        visit(s.course.bend_legs);
        visit(s.course.level.bends);
        visit(s.course.hill_sections);
        visit(s.course.hill_legs);
        visit(s.course.level.hills);
        visit(s.course.sections);
        visit(s.course.level.platforms);
        visit(s.course.level.ramps);
        visit(s.course.level.blocks);
        visit(s.course.level.rails);
        visit(s.course.level.pegs);
        visit(s.course.level.movers);
        visit(s.course.level.spinners);
        visit(s.course.level.checkpoints);
        visit(s.course.level.views);
    }
    [[nodiscard]] static std::array<std::size_t, kLists> sizes(const State& s)
    {
        std::array<std::size_t, kLists> result{};
        std::size_t i = 0;
        each_list(s, [&](const auto& list) { result[i++] = list.size(); });
        return result;
    }

    std::array<std::size_t, kLists> sizes_;
    Bounds area_;
    glm::vec3 cursor_;
    Direction heading_;
    std::size_t units_;
    std::uint32_t sections_;
    float speed_;
    float pace_;
    std::vector<std::uint32_t> skipped_;
};

glm::vec3 vector_of(Direction direction) noexcept
{
    switch (direction) {
    case Direction::Forward:
        return {0.0f, 0.0f, -1.0f};
    case Direction::Back:
        return {0.0f, 0.0f, 1.0f};
    case Direction::Left:
        return {-1.0f, 0.0f, 0.0f};
    case Direction::Right:
        return {1.0f, 0.0f, 0.0f};
    }
    return {};
}

// Degrees about +Y from forward, positive to the left.
float yaw_of(Direction direction) noexcept
{
    const glm::vec3 way = vector_of(direction);
    return way.x != 0.0f ? -90.0f * way.x : (way.z > 0.0f ? 180.0f : 0.0f);
}

// `direction` turned right (side > 0) or left.
Direction turned(Direction direction, float side) noexcept
{
    constexpr std::array kClockwise{Direction::Forward, Direction::Right, Direction::Back, Direction::Left};
    const auto at = static_cast<std::size_t>(std::ranges::find(kClockwise, direction) - kClockwise.begin());
    return kClockwise[(at + (side > 0.0f ? 1U : 3U)) % kClockwise.size()];
}

// One try at a course. Sections are laid in the cursor's own directions: `ahead` along the heading, `side` to its right.
class Builder {
public:
    Builder(const CourseRecipe& recipe, std::uint32_t seed)
        : random_{seed}, difficulty_{recipe.difficulty}, sizes_{kSizes[recipe.difficulty - 1U]}, push_{sizes_.push}
    {
    }

    // Lays `plan`'s runs: each a long way down to build speed and a few sections taken at that speed, then a wide pad to
    // settle on, a turn and a checkpoint. None when it ran into itself with no way on.
    [[nodiscard]] std::optional<GeneratedCourse> build(std::span<const RunSection> plan)
    {
        start();
        s_.pace = kCruise;
        sections_ = static_cast<std::uint32_t>(plan.size()) + 1;
        std::vector<State> steps{s_};
        for (std::size_t dead_ends = 0;;) {
            s_ = steps.back();
            const std::size_t laid = steps.size() - 1;
            if (laid == plan.size() && attempt([&] { finish(s_.pace); })) {
                break;
            }
            if (laid < plan.size() && lay_run_section(plan[laid])) {
                steps.push_back(s_);
                continue;
            }
            const std::size_t back = 1 + (dead_ends++ / 3);
            if (back >= steps.size()) {
                return std::nullopt;
            }
            steps.resize(steps.size() - back);
        }
        add_overview();
        return std::move(s_.course);
    }

private:
    [[nodiscard]] bool lay_run_section(const RunSection& section)
    {
        for (tries_ = 0; tries_ < 24; ++tries_) {
            if (attempt([&] {
                    if (section.new_run) {
                        // Round a corner, over the checkpoint and most often round another: the next run comes back beside this one.
                        turn_off({Turn::Quarter, Turn::Quarter, Turn::Half, Turn::Zigzag}, false, random_.between(3.0f, 5.0f));
                        checkpoint(rolled(s_.pace, 3.5f, 0.0f, sizes_.push), rolled(s_.pace, 7.0f, 0.0f, sizes_.push));
                        s_.pace = rolled(s_.pace, 7.0f, 0.0f, sizes_.push);
                        if (random_.below(3) != 0) {
                            turn_off({Turn::Quarter}, false);
                        }
                    }
                    descent_ = section.descent;
                    lay(section.kind);
                    if (!ends_in_curve(section.kind) && random_.below(3) != 0) {
                        turn_off({Turn::Quarter, Turn::Half, Turn::S, Turn::Quarter, Turn::Zigzag}, random_.below(2) == 0);
                    }
                })) {
                return true;
            }
        }
        return false;
    }

    // Lays something and keeps it only if it fits.
    template <class Lay>
    [[nodiscard]] bool attempt(const Lay& lay)
    {
        const Mark before{s_};
        lay();
        if (fits(before)) {
            return true;
        }
        before.restore(s_);
        return false;
    }

    // Whether a fall or jump from `from` onto the new `to` can't happen or skips little, and no checkpoint; if it can, adds
    // what it skips.
    [[nodiscard]] bool allow_fall(const Space& from, const Space& to)
    {
        if (from.air || to.air) {
            return true;
        }
        if (const std::uint32_t taken = from.leg + (from.checkpoint ? 1U : 0U); to.leg > taken) {
            // Over the next checkpoint's line is the way on; past two never is.
            const CourseLine* line = to.leg == taken + 1 ? &s_.course.level.checkpoints[taken] : nullptr;
            if (can_reach(from, to, to.section > from.section + 1, line)) {
                return false;
            }
        }
        // Nothing leads past a spiral but its own ramp.
        const std::span<const SectionKind> kinds{s_.course.sections};
        const auto between = [&] { // section n is kinds[n - 1]
            const std::size_t end = std::min<std::size_t>(to.section - 1U, kinds.size());
            return from.section < end && std::ranges::contains(kinds.subspan(from.section, end - from.section), SectionKind::Spiral);
        };
        if (to.section > from.section && (from.below_spiral || between()) && can_reach(from, to, false)) {
            return false;
        }
        if (to.section < from.section + 2) {
            return true;
        }
        const std::uint32_t skips = to.section - from.section - 1;
        const std::uint32_t most = most_skipped(to.section, sections_);
        if (skips > most) {
            return !can_reach(from, to, skips > most + 1);
        }
        if (can_reach(from, to, false)) {
            std::uint32_t& skipped = s_.skipped[to.section];
            skipped = std::max(skipped, s_.skipped[from.section] + skips);
            return skipped <= static_cast<std::uint32_t>(kMostSkippedShare * static_cast<float>(sections_));
        }
        return true;
    }

    // The cheap checks go first, over every new piece: most tries fail one of them.
    [[nodiscard]] bool fits(const Mark& before)
    {
        const std::span<const Space> spaces{s_.spaces};
        const std::span<const Space> old = spaces.first(before.spaces());
        const std::span<const Space> added = spaces.subspan(before.spaces());
        const auto crosses = [](const Space& space, const Space& other) {
            // Pieces that join, and those round a corner from each other, may touch but not overlap.
            const bool joined = other.unit + 2 >= space.unit;
            const float beside = joined ? -0.02f : kBeside;
            const bool near = space.low.x < other.high.x + beside && other.low.x < space.high.x + beside &&
                              space.low.z < other.high.z + beside && other.low.z < space.high.z + beside;
            return near && space.low.y < other.high.y + kAbove && other.low.y < space.high.y + kAbove;
        };
        for (const Space& space : added) {
            s_.area = {.min = glm::min(s_.area.min, space.low), .max = glm::max(s_.area.max, space.high)};
        }
        const glm::vec3 size = s_.area.max - s_.area.min;
        if (std::max(size.x, size.z) > kCourseArea) {
            return false;
        }
        for (const Space& space : added) {
            // Among the new ones, only those beyond a curve can meet: neighbours overlap where they join.
            const std::span<const Space> earlier{added.data(), &space};
            if (std::ranges::any_of(old, [&](const Space& other) { return crosses(space, other); }) ||
                std::ranges::any_of(earlier, [&](const Space& other) { return other.unit + 1 < space.unit && crosses(space, other); })) {
                return false;
            }
        }
        for (std::size_t i = 0; i < s_.watched.size(); ++i) {
            // Old places against the new pieces, new ones against all.
            const std::size_t from = i < before.watched() ? before.spaces() : 0;
            if (hidden(s_.watched[i], std::span{s_.spaces}.subspan(from))) {
                return false;
            }
        }
        for (const Space& space : added) {
            // What falls skip up to here is at least what they skip up to the section before.
            s_.skipped.resize(std::max<std::size_t>(s_.skipped.size(), space.section + 1U), s_.skipped.back());
            // From all track before it, what was laid in the same go too: a turn, a checkpoint and the section behind it.
            const std::span<const Space> earlier{spaces.data(), &space};
            if (!std::ranges::all_of(earlier, [&](const Space& other) { return allow_fall(other, space); })) {
                return false;
            }
        }
        return true;
    }

    // Whether a piece stands between the camera and a marble on the surface at `place`.
    [[nodiscard]] static bool hidden(const glm::vec3& place, std::span<const Space> spaces) noexcept
    {
        return hidden_from(mm(to_camera(kCameraPitch, kCameraOffset)), place, spaces) ||
               hidden_from(mm(to_camera(kCameraBackPitch, kCameraBackOffset)), place, spaces);
    }

    [[nodiscard]] static bool hidden_from(const glm::vec3& to_eye, const glm::vec3& place,
                                          std::span<const Space> spaces) noexcept
    {
        constexpr int kSteps = 48;
        const glm::vec3 marble = place + glm::vec3{0.0f, kMarbleRadius, 0.0f};
        for (const Space& space : spaces) {
            // Only pieces the line can meet: it goes up and towards +Z.
            if (space.moving || space.air || space.high.y < marble.y || space.high.z < marble.z || space.low.z > marble.z + to_eye.z ||
                space.low.x > marble.x || space.high.x < marble.x) {
                continue;
            }
            for (int step = 2; step < kSteps; ++step) {
                const glm::vec3 p = marble + (to_eye * (static_cast<float>(step) / static_cast<float>(kSteps)));
                if (p.z >= space.low.z && p.z <= space.high.z && p.y >= space.low.y && p.y <= space.top_at(p.x, p.z)) {
                    return true;
                }
            }
        }
        return false;
    }

    void lay(SectionKind kind)
    {
        begin(kind);
        switch (kind) {
        case SectionKind::Ferry:
            slow_down();
            ride(random_.sign() * random_.between(2.6f, 3.4f), 0.0f);
            break;
        case SectionKind::Lift:
            slow_down();
            ride(0.0f, random_.between(2.9f, 3.6f)); // high enough to pass over older track
            break;
        case SectionKind::Spinner:
            slow_down();
            spinner();
            break;
        case SectionKind::SpinnerRow:
            slow_down();
            spinner_row();
            break;
        case SectionKind::LongDescent:
            long_descent();
            break;
        case SectionKind::Pipe:
            pipe();
            break;
        case SectionKind::Kicker:
            kicker();
            break;
        case SectionKind::Hole:
            hole();
            break;
        case SectionKind::Hurdles:
            hurdles();
            break;
        case SectionKind::Pads:
            pads();
            break;
        case SectionKind::Weave:
            weave();
            break;
        case SectionKind::Hills:
            hills();
            break;
        case SectionKind::Curve:
            curve();
            break;
        case SectionKind::ShuttleHop:
            shuttle_hop();
            break;
        case SectionKind::SkippingRope:
            skipping_rope();
            break;
        case SectionKind::PlankRun:
            plank_run();
            break;
        case SectionKind::NarrowS:
            narrow_s();
            break;
        case SectionKind::Walls:
            stretch(Shape::Walls, 0.0f);
            break;
        case SectionKind::PegField:
            peg_field();
            break;
        case SectionKind::Chute:
            chute();
            break;
        case SectionKind::RollingClimb:
            rolling_climb();
            break;
        case SectionKind::Spiral:
            spiral();
            break;
        case SectionKind::BigDrop:
            big_drop();
            break;
        case SectionKind::WideFork:
            wide_fork();
            break;
        case SectionKind::Start:
        case SectionKind::Checkpoint:
        case SectionKind::Finish:
            break; // laid by build()
        }
    }

    // ---- Pieces -----------------------------------------------------------------------------------------------------

    void begin(SectionKind kind)
    {
        section_ = kind;
        ++s_.units;
        if (kind != SectionKind::Checkpoint) {
            ++s_.sections;
            if (kind != SectionKind::Finish) {
                s_.course.sections.push_back(kind);
            }
        }
        // A view of every section, from where the player's camera is as they get there.
        std::vector<View>& views = s_.course.level.views;
        const glm::vec3 near = mm(s_.cursor - (0.6f * ahead_axis()));
        views.push_back({.name = std::format("{:02}-{}", views.size(), section_name(kind)),
                         .camera = near + mm(to_camera(kCameraPitch, kCameraOffset)) + glm::vec3{0.0f, kMarbleRadius, 0.0f},
                         .target = near + glm::vec3{0.0f, 1.2f, 0.0f},
                         .marble = near});
    }

    [[nodiscard]] glm::vec3 ahead_axis() const noexcept { return vector_of(s_.heading); }
    [[nodiscard]] glm::vec3 side_axis() const noexcept { return vector_of(turned(s_.heading, 1.0f)); }

    [[nodiscard]] glm::vec3 at(float ahead, float side = 0.0f, float up = 0.0f) const noexcept
    {
        return mm(s_.cursor + (ahead * ahead_axis()) + (side * side_axis()) + glm::vec3{0.0f, up, 0.0f});
    }
    // Full extents of something `width` across the course and `length` along it.
    [[nodiscard]] glm::vec3 extents(float width, float height, float length) const noexcept
    {
        const bool along_z = s_.heading == Direction::Forward || s_.heading == Direction::Back;
        return along_z ? glm::vec3{width, height, length} : glm::vec3{length, height, width};
    }

    // How many checkpoints are laid.
    [[nodiscard]] std::uint32_t leg() const noexcept
    {
        return static_cast<std::uint32_t>(s_.course.level.checkpoints.size());
    }

    enum class Way : std::uint8_t { Both, Safe, Bold };

    // A point of the route; `seen`: the camera must see the marble there. Between two points
    // an upper layer may hide it for a moment.
    void via(const glm::vec3& position, float speed, Way way = Way::Both, bool seen = true, Wait wait = Wait::None,
             std::size_t piece = 0)
    {
        const RoutePoint point{.position = position, .speed = speed, .section = section_, .fastest = s_.speed, .wait = wait,
                               .piece = static_cast<std::uint32_t>(piece)};
        std::vector<RoutePoint>& route = way == Way::Bold ? s_.course.bold_route : s_.course.safe_route;
        if (seen) {
            s_.watched.push_back(position);
        }
        route.push_back(point);
        if (way == Way::Both) {
            s_.course.bold_route.push_back(point);
        }
    }

    // A new piece's space, with what its place on the course says about it.
    void add_space(Space space)
    {
        space.unit = s_.units;
        space.section = s_.sections;
        space.speed = s_.speed;
        space.way = ahead_axis();
        space.leg = leg();
        space.throws = section_ == SectionKind::Hurdles || section_ == SectionKind::LongDescent ||
                       section_ == SectionKind::Weave || section_ == SectionKind::Chute ||
                       section_ == SectionKind::SkippingRope || section_ == SectionKind::SpinnerRow || section_ == SectionKind::Walls ||
                       section_ == SectionKind::PegField;
        space.checkpoint = section_ == SectionKind::Checkpoint;
        s_.spaces.push_back(space);
    }

    void take_space(const glm::vec3& top_centre, const glm::vec3& size, const glm::vec3& travel = {})
    {
        const glm::vec3 half{size.x * 0.5f, 0.0f, size.z * 0.5f};
        const glm::vec3 low = top_centre - half - glm::vec3{0.0f, size.y, 0.0f};
        const glm::vec3 high = top_centre + half;
        add_space({.low = glm::min(low, low + travel), .high = glm::max(high, high + travel), .moving = travel != glm::vec3{0.0f}});
    }

    // A platform whose near edge is `ahead` of the cursor.
    void slab(float ahead, float length, float width, float side = 0.0f, float up = 0.0f)
    {
        const glm::vec3 size = extents(cm(width), kThickness, cm(length));
        const glm::vec3 position = at(ahead + (length * 0.5f), side, up);
        s_.course.level.platforms.push_back({.position = position, .size = size});
        s_.course.platform_sections.push_back(s_.sections);
        s_.course.platform_legs.push_back(leg());
        take_space(position, size);
    }

    // A ramp down by `drop`, from `ahead` on.
    void ramp_down(float ahead, float length, float drop, float width, float side = 0.0f, float up = 0.0f)
    {
        const glm::vec3 low_edge = at(ahead + length, side, up - drop);
        s_.course.level.ramps.push_back({.position = low_edge,
                                         .width = cm(width),
                                         .length = cm(length),
                                         .rise = cm(drop),
                                         .thickness = kThickness,
                                         .direction = turned(turned(s_.heading, 1.0f), 1.0f)});
        s_.course.ramp_sections.push_back(s_.sections);
        s_.course.ramp_legs.push_back(leg());
        const glm::vec3 half = extents(width, 0.0f, length) * 0.5f;
        const glm::vec3 centre = at(ahead + (length * 0.5f), side, up);
        s_.speed = std::sqrt((s_.speed * s_.speed) + (kDownhill * drop));
        add_space({.low = centre - half - glm::vec3{0.0f, drop + kThickness, 0.0f},
                   .high = centre + half,
                   .rise = ahead_axis() * (-drop / length)});
    }

    // A ramp up by `rise`, from the cursor on.
    void ramp_up(float length, float rise, float width)
    {
        s_.course.level.ramps.push_back({.position = at(0.0f),
                                         .width = cm(width),
                                         .length = cm(length),
                                         .rise = cm(rise),
                                         .thickness = kThickness,
                                         .direction = s_.heading});
        s_.course.ramp_sections.push_back(s_.sections);
        s_.course.ramp_legs.push_back(leg());
        const glm::vec3 half = extents(width, 0.0f, length) * 0.5f;
        const glm::vec3 centre = at(length * 0.5f);
        add_space({.low = centre - half - glm::vec3{0.0f, kThickness, 0.0f},
                   .high = centre + half + glm::vec3{0.0f, rise, 0.0f},
                   .rise = ahead_axis() * (rise / length),
                   .climb = rise / length});
        s_.speed = std::sqrt(std::max((s_.speed * s_.speed) - (kDownhill * rise), kLeaveSpeed * kLeaveSpeed));
    }

    void block(float ahead, float side, float width, float height, float depth)
    {
        s_.course.level.blocks.push_back({.position = at(ahead, side), .size = extents(cm(width), height, depth)});
    }

    void advance(float ahead, float up = 0.0f, float side = 0.0f) { s_.cursor = at(ahead, side, up); }

    // ---- Sections ---------------------------------------------------------------------------------------------------

    void start()
    {
        s_.cursor = {0.0f, 0.0f, 3.0f};
        slab(0.0f, 6.0f, std::max(sizes_.track, 3.0f));
        s_.course.level.start = at(1.5f);
        via(at(1.5f), kCruise);
        via(at(6.0f), kCruise);
        advance(6.0f);
    }

    void checkpoint(float speed = kCruise, float leaving = kCruise)
    {
        begin(SectionKind::Checkpoint);
        // Long enough that a marble thrown up by a block before it, and jumping too, comes down on it.
        constexpr float kPad = 7.0f;
        slab(0.0f, kPad, sizes_.track + 0.6f);
        s_.course.level.checkpoints.push_back(line());
        via(at(kPad * 0.5f), speed);
        advance(kPad);
        via(at(0.0f), leaving);
    }

    // A line across the last platform.
    [[nodiscard]] CourseLine line() const noexcept
    {
        const Platform& platform = s_.course.level.platforms.back();
        const glm::vec3 across = glm::abs(side_axis());
        return {.position = platform.position,
                .across = across,
                .half_length = glm::dot(platform.size, across) * 0.5f,
                .room = glm::dot(platform.size, glm::abs(ahead_axis())) * 0.5f};
    }

    // ---- The sections ------------------------------------------------------------------------------------------------

    // One of difficulty 3's paces, at this one.
    [[nodiscard]] float paced(float speed) const noexcept { return cm(speed * sizes_.pace / kShapePace); }

    // Between rows of pegs or walls to weave through; down a steep slope the fast ones need more.
    [[nodiscard]] float rows_apart(float slope = 0.0f) const noexcept
    {
        return slope > 0.0f && difficulty_ > 3 ? cm(paced(6.0f) * 1.1f) : sizes_.rows;
    }
    // How far off the middle the next peg stands, and how far to pass it on its other side.
    [[nodiscard]] float peg_offset() noexcept { return random_.between(sizes_.peg_low, sizes_.peg_high); }
    [[nodiscard]] float past_peg(float offset) const noexcept
    {
        const float touching = offset - kMarbleRadius - 0.15f;
        const float room = touching + (sizes_.track * 0.5f); // to the edge
        return touching - std::min(0.55f, 0.4f * room);
    }

    // The fastest that still gets `aside` to the side within `along` metres.
    [[nodiscard]] static float weave_pace(float along, float aside) noexcept
    {
        return along * std::sqrt(kPushAcceleration / (4.0f * std::max(aside, 0.05f)));
    }

    // And before the first: room to come down on, flying in off a slope, and to see it.
    [[nodiscard]] float first_row(float slope = 0.0f) const noexcept { return cm(rows_apart(slope) + faster_room(1.5f)); }
    // What the two hardest difficulties need more, as a faster marble flies further off a slope and bounces longer.
    [[nodiscard]] float faster_room(float metres) const noexcept { return difficulty_ > 3 ? metres : 0.0f; }

    // `length` metres of track rolled at the run's pace.
    void run_flat(float length) { run_flat(length, sizes_.track); }
    void run_flat(float length, float width)
    {
        slab(0.0f, length, width);
        advance(length);
        keep_rolling(length, 0.0f);
    }
    // The same up to an edge to jump off, at `most` or slower.
    void run_up_to_edge(float length, float most)
    {
        slab(0.0f, length, sizes_.track);
        advance(length);
        s_.speed = std::max(rolled(s_.speed, length, 0.0f, 1.0f), kLeaveSpeed);
        s_.pace = std::min(rolled(s_.pace, length, 0.0f, sizes_.push), most);
        jump_at(at(-0.25f));
    }
    void run_down(float length, float slope)
    {
        const float drop = cm(length * slope);
        const float fastest = s_.speed;
        ramp_down(0.0f, length, drop, sizes_.track);
        advance(length, -drop);
        s_.speed = fastest;
        keep_rolling(length, drop);
    }
    // What `length` metres falling by `drop` make of both speeds.
    void keep_rolling(float length, float drop)
    {
        s_.speed = std::max(rolled(s_.speed, length, drop, 1.0f), kLeaveSpeed);
        s_.pace = rolled(s_.pace, length, drop, push_);
        via(at(0.0f), s_.pace);
    }
    // A route point to jump at, a little before the track's end or a beam.
    void jump_at(const glm::vec3& position)
    {
        via(position, s_.pace);
        s_.course.safe_route.back().jump = true;
        s_.course.bold_route.back().jump = true;
    }
    void land(float across, float down, float rise = 0.0f) { land(across, down, rise, sizes_.track); }
    // The far side of a gap `across`, `down` lower: long enough to land on at any speed, leaving the edge at `rise` for
    // each metre along.
    void land(float across, float down, float rise, float width)
    {
        advance(across, -down);
        const float up = kJumpRise + (s_.speed * rise);
        const float most = rise > 0.0f ? kJumpPace : paced(kJumpPace);
        const float seconds = air_time(up, down);
        float length = std::max((s_.speed * seconds) - across + 1.5f, difficulty_ == 1 ? 8.0f : 5.0f);
        if (difficulty_ == 5 || random_.below(3) != 0) {
            // A peg to steer round, once a careful player has landed and had time to see it.
            const float room = difficulty_ == 1 ? 8.0f : (difficulty_ > 3 ? rows_apart() : 5.0f);
            const float along = cm(std::max((s_.pace * seconds) - across, 0.0f) + room);
            const float side = random_.sign();
            const float offset = std::max(peg_offset(), 0.5f); // it may still be bouncing
            peg(along, side * offset);
            via(at(along, side * past_peg(offset)), std::min(s_.pace, most)); // slower, the driver would brake in the air
            length = std::max(length, along + 2.5f);
        }
        s_.pace = std::min(s_.pace, most);
        run_flat(cm(length), width);
    }

    void peg(float along, float side, float slope = 0.0f)
    {
        // On a slope it is sunk a little, so its foot meets it all round.
        const float up = slope > 0.0f ? (-along * slope) - 0.08f : 0.0f;
        s_.course.level.pegs.push_back({.position = at(along, side, up), .height = slope > 0.0f ? 1.0f : 0.8f});
    }

    // What a stretch of a run's track looks like, on the flat or downhill: always something to steer round or jump.
    enum class Shape : std::uint8_t {
        Pegs,    // to weave through
        Gates,   // pairs of pegs, off the middle
        Lanes,   // two, either side of a hole or, on the flat, a wall
        Notches, // bitten out of one side and then the other
        Offset,  // plates that step aside
        Narrow,
        Break,   // a gap in a slope
        Walls,   // on the flat: taller than a jump, open on one side and then the other
    };

    // The sides a piece of track has rails on.
    enum class Rails : std::uint8_t { None, Left, Right, Both };

    // Rails along a piece of track, one fence with those of the piece before it.
    void rail_along(float ahead, float length, float width, float side, float slope, Rails rails)
    {
        for (const float edge : {-1.0f, 1.0f}) {
            if (rails != Rails::Both && rails != (edge < 0.0f ? Rails::Left : Rails::Right)) {
                continue;
            }
            const float middle = ahead + (length * 0.5f);
            s_.course.level.rails.push_back({.position = at(middle, side + (edge * ((width * 0.5f) - kRailInside)), -middle * slope),
                                             .length = cm(length), .height = kRailHeight, .width = kRailWidth,
                                             .yaw = glm::radians(yaw_of(s_.heading)), .rise = cm(-length * slope)});
        }
    }

    // Flat track between two railed pieces: on the easiest courses the fence goes on.
    void run_railed(float length)
    {
        if (difficulty_ == 1) {
            rail_along(0.0f, length, sizes_.track, 0.0f, 0.0f, Rails::Both);
        }
        run_flat(length);
    }

    // The shapes to choose from. The easiest courses have none that breaks the track right across.
    [[nodiscard]] std::vector<Shape> shapes() const
    {
        std::vector<Shape> all{Shape::Pegs, Shape::Gates, Shape::Lanes, Shape::Notches, Shape::Offset, Shape::Narrow};
        if (difficulty_ == 1) {
            all.resize(4);
        }
        return all;
    }

    // Lays one, falling by `slope` per metre, and returns its length.
    float stretch(Shape shape, float slope)
    {
        const float fastest = s_.speed;
        const float cap = shape == Shape::Walls ? paced(kWallsPace) : paced(kShapePace);
        const float pace = std::min(s_.pace, cap);
        const auto down = [&](float along) { return cm(along * slope); };
        const auto piece = [&](float along, float length, float width, float side = 0.0f, Rails rails = Rails::Both) {
            s_.speed = std::sqrt((fastest * fastest) + (kDownhill * down(along)));
            if (slope > 0.0f) {
                ramp_down(along, length, down(along + length) - down(along), width, side, -down(along));
                if (difficulty_ == 1) {
                    rail_along(along, length, width, side, slope, rails);
                }
            } else {
                slab(along, length, width, side);
            }
        };
        glm::vec2 passed{0.0f}; // the last place, along and aside
        const auto pass = [&](float along, float side) {
            const float weaving = weave_pace(along - passed.x, std::abs(side - passed.y));
            passed = {along, side};
            via(at(along, side, -down(along)), std::min({rolled(pace, along, down(along), sizes_.push), cap, weaving}));
        };
        float length = 0.0f;
        float aside = 0.0f;
        float turn = random_.sign();
        switch (shape) {
        case Shape::Pegs:
        case Shape::Gates: {
            const bool gates = shape == Shape::Gates;
            const float apart = rows_apart(slope);
            const float first = first_row(slope);
            constexpr float kHalfGate = 1.1f;
            const std::uint32_t rows = 2 + random_.below(2 + sizes_.more_rows);
            length = first + (static_cast<float>(rows - 1) * apart) + 2.0f;
            piece(0.0f, length, gates ? std::max(sizes_.track + 0.8f, 3.6f) : sizes_.track);
            for (std::uint32_t i = 0; i < rows; ++i) {
                const float along = first + (static_cast<float>(i) * apart);
                if (gates) {
                    peg(along, (turn * 0.5f) - kHalfGate, slope);
                    peg(along, (turn * 0.5f) + kHalfGate, slope);
                    pass(along, turn * 0.5f);
                } else {
                    const float offset = peg_offset();
                    peg(along, turn * offset, slope);
                    pass(along, turn * past_peg(offset));
                }
                turn = -turn;
            }
            break;
        }
        case Shape::Lanes: {
            const float lane = cm(std::max(sizes_.track * 0.5f, 1.4f)); // beside a wall too
            constexpr float kBetween = 1.0f;
            const float width = (2.0f * lane) + kBetween;
            const float middle = (lane + kBetween) * 0.5f; // of a lane
            const float lead = first_row(slope) - 0.5f;
            const float lanes = std::round(random_.between(4.0f, 7.0f));
            length = lead + lanes + 2.5f;
            if (slope == 0.0f && random_.below(2) == 0) {
                piece(0.0f, length, width);
                block(lead + (lanes * 0.5f), 0.0f, kBetween, kBlockHeight, lanes);
            } else {
                piece(0.0f, lead, width);
                piece(lead, lanes, lane, -middle, Rails::Left);
                piece(lead, lanes, lane, middle, Rails::Right);
                piece(lead + lanes, 2.5f, width);
            }
            pass(lead - 1.0f, turn * (middle - 0.1f));
            pass(lead, turn * (middle - 0.1f));
            pass(lead + lanes, turn * (middle - 0.1f));
            break;
        }
        case Shape::Notches: {
            const float wide = cm(sizes_.track * 1.2f);
            const float left = cm(sizes_.track * 0.7f); // beside a notch
            const float past = cm(sizes_.track * 0.2f);
            constexpr float kNotch = 2.5f;
            const float between = cm(rows_apart(slope) * (difficulty_ > 3 ? 0.85f : 0.75f));
            const std::uint32_t notches = 2 + random_.below(2);
            length = first_row(slope);
            piece(0.0f, length, wide);
            for (std::uint32_t i = 0; i < notches; ++i) {
                piece(length, kNotch, left, turn * (wide - left) * 0.5f, turn > 0.0f ? Rails::Right : Rails::Left);
                pass(length, turn * past);
                pass(length + kNotch, turn * past);
                const float whole = i + 1 < notches ? between : 2.0f;
                piece(length + kNotch, whole, wide);
                length += kNotch + whole;
                turn = -turn;
            }
            break;
        }
        case Shape::Offset: {
            const float plate = cm(rows_apart(slope) * (5.0f / 6.0f));
            const float step = cm(sizes_.track * 0.43f);
            const std::uint32_t plates = 3 + random_.below(2);
            for (std::uint32_t i = 0; i < plates; ++i) {
                piece(length, plate, sizes_.track, aside);
                length += plate;
                if (i + 1 < plates) {
                    pass(length, aside + (turn * step * 0.5f));
                    aside = cm(aside + (turn * step));
                    turn = random_.sign();
                }
            }
            break;
        }
        case Shape::Narrow: {
            const float narrow = std::round(random_.between(5.0f, 8.0f));
            piece(0.0f, 3.0f, sizes_.track);
            piece(3.0f, narrow, cm(sizes_.track * sizes_.narrow));
            piece(3.0f + narrow, 2.0f, sizes_.track);
            pass(3.0f, 0.0f);
            pass(3.0f + narrow, 0.0f);
            length = narrow + 5.0f;
            break;
        }
        case Shape::Walls: {
            const float wide = sizes_.track + 0.8f;
            const float open = sizes_.open;
            const float apart = rows_apart(slope);
            const float first = first_row(slope);
            const std::uint32_t rows = 3 + random_.below(2);
            length = first + (static_cast<float>(rows - 1) * apart) + 3.0f;
            piece(0.0f, length, wide);
            for (std::uint32_t i = 0; i < rows; ++i) {
                const float along = first + (static_cast<float>(i) * apart);
                block(along, -turn * open * 0.5f, wide - open, 1.2f, kBlockDepth);
                pass(along - 0.6f, turn * (wide - open) * 0.5f);
                pass(along + 0.6f, turn * (wide - open) * 0.5f);
                turn = -turn;
            }
            break;
        }
        case Shape::Break: {
            const float before = 7.5f + faster_room(1.5f); // it may have flown onto the slope
            constexpr float kSeconds = 2.0f * kJumpRise / 9.81f; // in the air, seen from the slope
            piece(0.0f, before, sizes_.track);
            s_.pace = std::min(rolled(s_.pace, before, down(before), sizes_.push), paced(kJumpPace));
            const float across = cm(s_.pace * kSeconds * sizes_.gap * (random_.between(0.58f, 0.74f) - faster_room(0.06f)));
            jump_at(at(before - 0.25f, 0.0f, -down(before - 0.25f)));
            const float landing = cm(std::max((s_.speed * kSeconds) - across + 1.5f, 5.0f));
            piece(before + across, landing, sizes_.track);
            length = cm(before + across + landing);
            advance(length, -down(length));
            s_.speed = std::max(rolled(fastest, length, down(length), 1.0f), kLeaveSpeed);
            s_.pace = rolled(s_.pace, landing, down(landing), sizes_.push);
            via(at(0.0f), s_.pace);
            return length;
        }
        }
        advance(length, -down(length), aside);
        s_.speed = fastest;
        s_.pace = pace;
        keep_rolling(length, down(length));
        return length;
    }

    // 18 m down or more, in stretches of different shapes, with curves or a flat step to fly off between them.
    void long_descent()
    {
        std::vector<Shape> left = shapes();
        const float slope = random_.between(sizes_.slope_low, sizes_.slope_high);
        bool broken = false;
        for (float length = 0.0f; length < descent_;) {
            if (length > 0.0f && !broken && difficulty_ > 1 && random_.below(3) == 0) {
                // Only where it rolls down the slope already: it may fly in onto the first stretch and past the edge.
                broken = true;
                length += stretch(Shape::Break, slope);
                continue;
            }
            if (length > 0.0f && random_.below(3) != 0) {
                length += turn_off({Turn::Quarter, Turn::S, Turn::Half}, true);
            } else if (length > 0.0f && random_.below(2) == 0) {
                run_railed(random_.between(3.0f, 4.0f));
            }
            length += stretch(take(left), slope);
        }
        run_flat(4.5f + faster_room(2.5f)); // it bounces where the slope ends
    }

    [[nodiscard]] Shape take(std::vector<Shape>& left)
    {
        const auto at = left.begin() + static_cast<std::ptrdiff_t>(random_.below(static_cast<std::uint32_t>(left.size())));
        const Shape shape = *at;
        left.erase(at);
        return shape;
    }

    // One or two such stretches on the flat.
    void weave()
    {
        std::vector<Shape> left = shapes();
        const std::uint32_t count = 1 + random_.below(2);
        for (std::uint32_t i = 0; i < count; ++i) {
            if (i > 0 && random_.below(2) == 0) {
                turn_off({Turn::Quarter, Turn::S}, false);
            }
            stretch(take(left), 0.0f);
        }
    }

    // Smooth hills, one after another: a fast marble leaves their tops.
    void hills()
    {
        const std::uint32_t count = 1 + random_.below(3);
        s_.pace = std::min(s_.pace, paced(kPadsPace));
        run_flat(1.5f);
        for (std::uint32_t i = 0; i < count; ++i) {
            const float length = std::round(random_.between(7.0f, 11.0f));
            const float rise = cm(length * random_.between(0.09f, 0.13f));
            const Hill hill{.position = at(0.0f), .width = sizes_.track, .length = length, .rise = rise, .direction = s_.heading};
            s_.course.level.hills.push_back(hill);
            s_.course.hill_sections.push_back(s_.sections);
            s_.course.hill_legs.push_back(leg());
            constexpr int kParts = 6;
            const float part = length / static_cast<float>(kParts);
            for (int p = 0; p < kParts; ++p) {
                const float from = hill_height(hill, part * static_cast<float>(p));
                const float to = hill_height(hill, part * static_cast<float>(p + 1));
                const glm::vec3 a = at(part * static_cast<float>(p), -hill.width * 0.5f, std::min(from, to) - kThickness);
                const glm::vec3 b = at(part * static_cast<float>(p + 1), hill.width * 0.5f, std::max(from, to));
                add_space({.low = glm::min(a, b), .high = glm::max(a, b), .rise = ahead_axis() * ((to - from) / part),
                           .climb = std::max((to - from) / part, 0.0f)});
            }
            const float pace = s_.pace;
            via(at(length * 0.5f, 0.0f, rise), rolled(pace, length * 0.5f, -rise, sizes_.push));
            advance(length);
            keep_rolling(length, 0.0f);
            s_.pace = std::min(s_.pace, paced(kPadsPace));
            if (i + 1 < count) {
                run_flat(1.0f);
            }
        }
        run_flat(2.0f);
    }

    // The rails of a level curve that turns to `side`: difficulty 3 has them only round the wide ones.
    [[nodiscard]] Rails curve_rails(float side, bool wide) const noexcept
    {
        if (difficulty_ == 1) {
            return Rails::Both;
        }
        return difficulty_ == 2 || (difficulty_ == 3 && wide) ? outside_of(side) : Rails::None;
    }
    [[nodiscard]] static Rails outside_of(float side) noexcept { return side > 0.0f ? Rails::Left : Rails::Right; }

    struct Arc {
        float radius = 6.0f;
        float angle = 90.0f; // degrees, to the right or, negative, to the left
        Rails rails = Rails::None; // to lean on, round its outside or both
        float drop = 0.0f;
        float bank = 0.0f; // degrees
        bool peg = false;  // to steer round, about halfway
    };

    // A bend from the cursor on. The cursor is at its end after, still in the old heading.
    void bend(const Arc& arc, float yaw, float pace, float width, Way way = Way::Both)
    {
        const Bend piece{.position = s_.cursor, .radius = arc.radius, .angle = arc.angle, .width = width, .yaw = yaw,
                         .drop = arc.drop, .bank = arc.bank};
        s_.course.level.bends.push_back(piece);
        s_.course.bend_sections.push_back(s_.sections);
        s_.course.bend_legs.push_back(leg());
        glm::vec3 low = s_.cursor;
        glm::vec3 high = s_.cursor;
        const auto parts = static_cast<int>(std::ceil(std::abs(arc.angle) / 15.0f));
        const float step = arc.angle / static_cast<float>(parts);
        const int peg_part = arc.peg ? (parts / 2) - 1 + static_cast<int>(random_.below(2)) : -1;
        const float offset = arc.peg ? peg_offset() : 0.0f;
        const float peg_side = arc.peg ? random_.sign() : 0.0f;
        for (int i = 0; i < parts; ++i) {
            const float to = step * static_cast<float>(i + 1);
            for (const float side : {-0.5f, 0.5f}) {
                for (const float along : {to - step, to - (step * 0.5f), to}) {
                    const glm::vec3 edge = bend_place(piece, along, side * width).position;
                    low = glm::min(low, edge);
                    high = glm::max(high, edge);
                }
            }
            for (const float side : {-1.0f, 1.0f}) {
                if (arc.rails == Rails::None ||
                    (arc.rails != Rails::Both && arc.rails != (side < 0.0f ? Rails::Left : Rails::Right))) {
                    continue;
                }
                const float aside = side * ((width * 0.5f) - kRailInside);
                const glm::vec3 from = bend_place(piece, to - step, aside).position;
                const glm::vec3 end = bend_place(piece, to, aside).position;
                const float edge = side * std::copysign(width * 0.5f, -arc.angle); // further out than the middle of the track
                const float length = cm(2.0f * (arc.radius + edge) * std::tan(glm::radians(std::abs(step) * 0.5f)));
                glm::vec3 middle = bend_place(piece, to - (step * 0.5f), aside).position;
                middle.y = (from.y + end.y) * 0.5f;
                s_.course.level.rails.push_back({.position = mm(middle), .length = length, .height = kRailHeight, .width = kRailWidth,
                                                 .yaw = glm::radians(bend_place(piece, to - (step * 0.5f)).yaw), .rise = cm(end.y - from.y)});
            }
            const bool pegged = i == peg_part;
            if (pegged) {
                const glm::vec3 foot = mm(bend_place(piece, to, peg_side * offset).position);
                const float sunk = arc.drop > 0.0f ? 0.08f : 0.0f; // so it meets the slope all round
                s_.course.level.pegs.push_back({.position = foot - glm::vec3{0.0f, sunk, 0.0f}, .height = 0.8f + sunk});
            }
            via(mm(bend_place(piece, to, pegged ? peg_side * past_peg(offset) : 0.0f).position), pace, way);
            if ((i + 1) % 3 == 0 || i + 1 == parts) { // not one box, which would fill the bend's inside
                add_space({.low = low - glm::vec3{0.0f, kThickness, 0.0f}, .high = high,
                           .climb = 0.6f * std::tan(glm::radians(arc.bank)), .uneven = true}); // flying off its outside at a slant
                s_.spaces.back().pegged = arc.peg;
                low = glm::vec3{std::numeric_limits<float>::max()};
                high = glm::vec3{std::numeric_limits<float>::lowest()};
                if (arc.rails == Rails::None) { // a faster one has left it by now
                    s_.speed = std::min(s_.speed, std::max(bend_pace(arc.radius, arc.bank) * 1.25f, kLeaveSpeed));
                }
            }
        }
        s_.cursor = mm(bend_place(piece, arc.angle).position);
    }

    // A bend of whole quarter turns, `angle` a multiple of 90, and the course's heading with it.
    void quarters(const Arc& arc, float pace, Way way = Way::Both)
    {
        bend(arc, yaw_of(s_.heading), pace, sizes_.track, way);
        const auto count = static_cast<int>(std::lround(std::abs(arc.angle) / 90.0f));
        for (int i = 0; i < count; ++i) {
            s_.heading = turned(s_.heading, arc.angle);
        }
        s_.cursor = {cm(s_.cursor.x), s_.cursor.y, cm(s_.cursor.z)};
        s_.speed = kLeaveSpeed;
    }
    // What the push and the bank hold round a bend, with some to spare.
    [[nodiscard]] static float bend_pace(float radius, float bank = 0.0f) noexcept
    {
        constexpr float kPushShare = 0.72f;
        constexpr float kBankShare = 0.7f; // its ends are level
        const float rolling = (kDownhill * 0.5f) * std::sin(glm::radians(bank)); // what a slope gives a rolling marble
        return std::sqrt(radius * ((kPushShare * kPushAcceleration) + (kBankShare * rolling)));
    }

    // How a course turns between its stretches.
    enum class Turn : std::uint8_t {
        Quarter,
        Half,   // and back beside the way here
        S,
        Zigzag, // a quarter one way, then the other
    };

    // Lays one of `turns`, falling or level, with `after` metres of track behind it, and returns its length. Of three drawn it takes the one that heads nearer to the start,
    // so a course folds back and forth over a small place instead of wandering off.
    float turn_off(std::initializer_list<Turn> turns, bool falling, float after = 1.5f)
    {
        struct Choice {
            Turn turn = Turn::Quarter;
            float side = 1.0f;
            float radius = 6.0f;
        };
        const auto draw = [&] {
            Choice choice{.turn = *(turns.begin() + random_.below(static_cast<std::uint32_t>(turns.size()))), .side = random_.sign()};
            choice.radius = std::round(random_.between(sizes_.bend_low, sizes_.bend_high) * 2.0f) * 0.5f;
            if (choice.turn == Turn::Half) {
                choice.radius += 1.0f; // the way back mustn't be a jump from the way there
            }
            return choice;
        };
        const auto away = [&](const Choice& choice) {
            constexpr float kOn = 20.0f; // m, further that way
            const float r = choice.radius;
            const float back = choice.turn == Turn::Half ? -1.0f : 1.0f;
            const glm::vec3 to = choice.turn == Turn::Quarter  ? at(r, choice.side * (r + kOn))
                                 : choice.turn == Turn::Half   ? at(back * kOn, choice.side * 2.0f * r)
                                 : choice.turn == Turn::Zigzag ? at((2.0f * r) + kOn, choice.side * 2.0f * r)
                                                               : at((1.5f * r) + kOn, choice.side * 0.5f * r);
            return glm::distance(glm::vec2{to.x, to.z}, glm::vec2{s_.course.level.start.x, s_.course.level.start.z});
        };
        // Where that keeps failing there is no room left that way: then any, and at last the one that heads out.
        std::array<Choice, 3> drawn{draw(), draw(), draw()};
        std::ranges::stable_sort(drawn, {}, away);
        const auto [turn, side, radius] = tries_ < 8 ? drawn.front() : tries_ < 14 ? drawn[1] : drawn.back();

        ++s_.units;
        const std::size_t first_space = s_.spaces.size();
        const float slope = falling ? random_.between(0.05f, sizes_.slope_low * 0.6f) : 0.0f;
        const bool banked = random_.below(2) == 0;
        const float bank = banked ? static_cast<float>(15U + (5U * random_.below(3))) : 0.0f;
        const bool wide = turn == Turn::Quarter || turn == Turn::Half;
        const float pace = std::min(s_.pace, bend_pace(radius, wide ? bank : 0.0f));
        const float before = s_.pace > pace + 1.0f ? 3.0f + faster_room(1.0f) : 1.5f; // to slow down on
        run_railed(before);
        float length = before;
        const auto arc = [&](float angle) {
            const float metres = glm::radians(std::abs(angle)) * radius;
            length += metres;
            const Rails rails = banked && difficulty_ > 1 ? Rails::None : curve_rails(angle, wide);
            const bool pegged = wide && !banked && random_.below(10) < sizes_.curve_pegs;
            return Arc{.radius = radius, .angle = angle, .rails = rails, .drop = cm(metres * slope), .bank = wide ? bank : bank * 0.6f, .peg = pegged};
        };
        switch (turn) {
        case Turn::Quarter:
        case Turn::Half:
            quarters(arc(side * (turn == Turn::Half ? 180.0f : 90.0f)), pace);
            break;
        case Turn::S: {
            const float yaw = yaw_of(s_.heading);
            const float angle = side * static_cast<float>(45U + (5U * random_.below(6)));
            bend(arc(angle), yaw, pace, sizes_.track);
            bend(arc(-angle), yaw - angle, pace, sizes_.track);
            s_.cursor = {cm(s_.cursor.x), s_.cursor.y, cm(s_.cursor.z)};
            s_.speed = kLeaveSpeed;
            break;
        }
        case Turn::Zigzag:
            quarters(arc(side * 90.0f), pace);
            s_.pace = pace;
            run_railed(random_.between(1.0f, 5.0f));
            quarters(arc(-side * 90.0f), pace);
            break;
        }
        s_.pace = pace;
        ++s_.units;
        run_railed(after);
        for (Space& space : std::span{s_.spaces}.subspan(first_space)) {
            space.throws = space.pegged; // whatever stands on the section before it
        }
        return length + after;
    }

    // Winding track: a few turns, one straight after another.
    void curve()
    {
        const std::uint32_t count = 2 + random_.below(2);
        const bool falling = random_.below(3) != 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            turn_off({Turn::Quarter, Turn::Half, Turn::S, Turn::Zigzag}, falling);
        }
    }
    [[nodiscard]] static bool ends_in_curve(SectionKind kind) noexcept
    {
        return kind == SectionKind::Curve || kind == SectionKind::NarrowS;
    }

    // Up and a little down again, each crest higher than the last: speed is what gets it up.
    void rolling_climb()
    {
        const std::uint32_t crests = 2 + random_.below(2);
        run_flat(2.0f);
        for (std::uint32_t i = 0; i < crests; ++i) {
            const float length = std::round(random_.between(4.0f, 6.0f));
            const float rise = cm(length * random_.between(0.2f, 0.28f));
            ramp_up(length, rise, sizes_.track);
            advance(length, rise);
            s_.pace = rolled(s_.pace, length, -rise, 1.0f);
            via(at(0.0f), s_.pace);
            run_flat(2.5f, cm(sizes_.track * random_.between(0.67f, 1.0f)));
            if (i + 1 < crests) {
                run_down(3.0f, rise * random_.between(0.3f, 0.5f) / 3.0f);
                run_flat(1.0f);
            }
        }
        run_flat(3.0f);
    }

    // Up in a spiral, over the way in: a C-curve, a ramp and a quarter turn onto a bridge across it. Downwards, its lower half
    // would be a drop away from the way in (user, 2026-12-28); from up here a fall only leads back.
    void spiral()
    {
        const float side = random_.sign();
        const auto radius = static_cast<float>(5U + random_.below(2));
        const std::size_t first = s_.spaces.size();
        run_flat(3.0f);
        s_.pace = std::min(s_.pace, bend_pace(radius));
        quarters({.radius = radius, .angle = side * 180.0f, .rails = curve_rails(side, true)}, s_.pace);
        for (Space& space : std::span{s_.spaces}.subspan(first)) {
            space.below_spiral = true;
        }
        const float length = std::round(random_.between(8.0f, 10.0f));
        const float rise = cm(random_.between(2.4f, 3.0f));
        ramp_up(length, rise, sizes_.track);
        advance(length, rise);
        s_.pace = rolled(s_.pace, length, -rise, 1.0f);
        via(at(0.0f), s_.pace);
        run_flat(1.0f);
        s_.pace = std::min(s_.pace, bend_pace(radius));
        quarters({.radius = radius, .angle = side * 90.0f, .rails = curve_rails(side, true)}, s_.pace);
        // The bridge, `radius` from the way in's middle.
        std::vector<Shape> left{Shape::Notches, Shape::Offset, Shape::Narrow};
        const float laid = stretch(take(left), 0.0f);
        run_flat(std::max(radius + 3.0f - laid, 2.0f));
    }

    // Off an edge onto a wide pad 3 m lower, once or twice.
    void big_drop()
    {
        const std::uint32_t drops = 1 + random_.below(2);
        for (std::uint32_t i = 0; i < drops; ++i) {
            run_flat(3.0f);
            const glm::vec3 a = at(0.0f, -sizes_.track * 0.5f, -kBigDrop);
            const glm::vec3 b = at(8.0f, sizes_.track * 0.5f, 0.5f);
            add_space({.low = glm::min(a, b), .high = glm::max(a, b), .air = true});
            land(random_.between(1.0f, 1.8f), kBigDrop, 0.0f, 5.0f);
        }
    }

    // A deck of two lanes. One ends at an edge: 3 m down, along a plank and over two gaps. The other goes round on railed curves
    // and down a ramp, further but safe. They meet on a deck below.
    void wide_fork()
    {
        constexpr float kDeck = 6.2f;  // across
        constexpr float kLane = 1.55f; // from the middle
        constexpr float kBefore = 6.0f;
        constexpr float kRadius = 5.0f;
        const float side = random_.sign(); // of the way round
        const float down = std::round(random_.between(9.0f, 10.0f));
        const float along = (4.0f * kRadius) + down; // from deck to deck
        slab(0.0f, kBefore, kDeck);
        peg(kBefore - 0.6f, 0.0f);
        const float pace = std::min(rolled(s_.pace, kBefore, 0.0f, sizes_.push), paced(kPadsPace));
        const float fastest = s_.speed;
        advance(kBefore);

        // Straight on: shorter, so it must be the harder way (user, 2026-12-28).
        const float bold = -side * kLane;
        const float slow = std::min(pace, paced(kPlankRunPace));
        via(at(-3.0f, bold), slow, Way::Bold);
        via(at(-0.2f, bold), slow, Way::Bold);
        s_.speed = std::max(rolled(fastest, kBefore, 0.0f, 1.0f), kLeaveSpeed);
        float ahead = 1.4f;
        const auto on = [&](float length, float width, float speed) {
            slab(ahead, length, width, bold, -kBigDrop);
            ahead = cm(ahead + length);
            via(at(ahead - 0.25f, bold, -kBigDrop), speed, Way::Bold);
        };
        on(6.0f, 2.4f, slow);
        on(6.0f, sizes_.plank, slow);
        const float jumping = rolled(slow, 3.4f, 0.0f, sizes_.push);
        const float jump = cm(jumping * 0.64f * 0.78f);
        for (const float pad : {3.6f, 3.0f}) {
            on(pad, 2.0f, jumping);
            s_.course.bold_route.back().jump = true;
            ahead = cm(ahead + jump);
        }
        on(along - ahead, 2.4f, jumping);

        // And round.
        const glm::vec3 entry = s_.cursor;
        const float round_pace = std::min(pace, bend_pace(kRadius));
        via(at(-3.0f, side * kLane), round_pace, Way::Safe);
        via(at(0.0f, side * kLane), round_pace, Way::Safe);
        s_.cursor = at(0.0f, side * kLane);
        const auto round = [&](float to) {
            quarters({.radius = kRadius, .angle = to * 90.0f, .rails = difficulty_ < 4 ? outside_of(to) : Rails::None}, round_pace, Way::Safe);
        };
        round(side);
        round(-side);
        ramp_down(0.0f, down, kBigDrop, sizes_.track);
        advance(down, -kBigDrop);
        via(at(0.0f), round_pace, Way::Safe);
        round(-side);
        round(side);

        s_.cursor = entry;
        advance(along, -kBigDrop);
        slab(0.0f, 5.0f, kDeck);
        s_.pace = round_pace;
        advance(5.0f);
        via(at(0.0f), s_.pace);
        run_flat(3.0f);
    }

    // Room to slow down in before something to wait for.
    void slow_down()
    {
        slab(0.0f, 5.0f, sizes_.track);
        advance(5.0f);
        s_.pace = kCareful;
    }

    // A gap wider than a jump with a deck sliding from side to side in it (level 4's): jump onto it and off again.
    void shuttle_hop()
    {
        constexpr float kBefore = 5.0f;
        constexpr float kGap = 6.5f;
        constexpr float kAside = 1.8f;
        constexpr float kAfter = 5.0f;
        const float side = random_.sign();
        slab(0.0f, kBefore, sizes_.track);
        const glm::vec3 size = extents(2.6f, kThickness, sizes_.deck);
        const std::size_t deck = add_mover(at(kBefore + (kGap * 0.5f), -side * kAside), size, 2.0f * kAside * side * side_axis(),
                                           sizes_.shuttle_dwell, sizes_.shuttle_leg);
        via(at(1.5f), kCareful, Way::Both, true, Wait::Cross, deck);
        advance(kBefore);
        s_.pace = paced(kTimingPace);
        jump_at(at(-0.25f));
        jump_at(at(((kGap + sizes_.deck) * 0.5f) - 0.3f));
        advance(kGap);
        slab(0.0f, kAfter, 4.0f); // wide: the deck is still sliding when the marble leaves it
        via(at(kAfter * 0.5f), s_.pace);
        advance(kAfter);
        via(at(0.0f), s_.pace);
    }

    // Two low arms on a post beside a lane, coming along it at the marble (level 4's): hop them.
    void skipping_rope()
    {
        constexpr float kBefore = 5.0f;
        constexpr float kLane = 5.0f;
        constexpr float kPost = 1.8f; // from the lane's middle
        const float side = random_.sign();
        slab(0.0f, kBefore, sizes_.track);
        slab(kBefore, kLane, 2.4f);
        slab(kBefore + ((kLane - 1.2f) * 0.5f), 1.2f, 1.2f, side * kPost);
        std::vector<Spinner>& spinners = s_.course.level.spinners;
        spinners.push_back({.position = at(kBefore + (kLane * 0.5f), side * kPost),
                            .length = 3.0f,
                            .width = 0.3f,
                            .height = 0.3f,
                            .speed = static_cast<float>(sizes_.rope_speed + (10U * random_.below(4))),
                            .clockwise = side < 0.0f,
                            .angle = static_cast<float>(random_.below(360)),
                            .arms = 2});
        via(at(1.5f), kCareful, Way::Both, true, Wait::Cross, spinners.size() - 1);
        s_.pace = paced(kTimingPace);
        jump_at(at(kBefore + (kLane * 0.5f) - 1.5f));
        advance(kBefore + kLane);
        via(at(0.0f), s_.pace);
        run_flat(3.0f);
    }

    // Planks about as wide as the marble or narrower, taken at speed: straight on, downhill, and stepping aside between two.
    void plank_run()
    {
        run_flat(3.0f + faster_room(2.5f)); // it may come from the side
        s_.pace = std::min(s_.pace, paced(kPlankRunPace));
        const std::uint32_t planks = 2 + random_.below(2);
        for (std::uint32_t i = 0; i < planks; ++i) {
            const float length = std::round(random_.between(4.0f, 7.0f));
            const float drop = random_.below(2) == 0 ? cm(length * 0.12f) : 0.0f;
            const float fastest = s_.speed;
            if (drop > 0.0f) {
                ramp_down(0.0f, length, drop, sizes_.plank);
            } else {
                slab(0.0f, length, sizes_.plank);
            }
            s_.speed = fastest;
            via(at(0.0f), s_.pace);
            advance(length, -drop);
            keep_rolling(length, drop);
            s_.pace = std::min(s_.pace, paced(kPlankRunPace));
            const float aside = i + 1 < planks ? cm(random_.sign() * random_.between(0.4f, 0.8f)) : 0.0f;
            constexpr float kPad = 3.5f;
            s_.pace = std::min(s_.pace, weave_pace(kPad, std::abs(aside)));
            slab(0.0f, kPad, 2.6f, aside * 0.5f);
            advance(kPad, 0.0f, aside);
        }
        via(at(0.0f), s_.pace);
        run_flat(2.0f);
    }

    // An S little wider than the marble.
    void narrow_s()
    {
        const float width = cm(sizes_.track * (sizes_.narrow + 0.04f));
        run_flat(5.0f);
        const float angle = random_.sign() * static_cast<float>(30U + (5U * random_.below(4)));
        const float yaw = yaw_of(s_.heading);
        const auto radius = static_cast<float>(7U + random_.below(3));
        const float pace = std::min(s_.pace, paced(kPlankRunPace));
        bend({.radius = radius, .angle = angle}, yaw, pace, width);
        bend({.radius = radius, .angle = -angle}, yaw - angle, pace, width);
        s_.cursor = {cm(s_.cursor.x), s_.cursor.y, cm(s_.cursor.z)};
        s_.pace = pace;
        run_flat(3.0f);
    }

    // Rows of pegs right across, each with one way through, a place further aside each time.
    void peg_field()
    {
        constexpr std::uint32_t kPlaces = 4;
        constexpr float kPlace = 1.1f; // from one to the next: too narrow to pass between
        const float first = first_row();
        const float apart = rows_apart() - 1.0f;
        const auto side_of = [](std::uint32_t place) { return (static_cast<float>(place) - (static_cast<float>(kPlaces - 1) * 0.5f)) * kPlace; };
        const std::uint32_t rows = 3 + random_.below(2);
        const float length = first + (static_cast<float>(rows - 1) * apart) + 3.0f;
        slab(0.0f, length, 4.4f);
        s_.pace = std::min({s_.pace, paced(kPegFieldPace), weave_pace(apart, kPlace)});
        std::uint32_t open = 1 + random_.below(2);
        for (std::uint32_t row = 0; row < rows; ++row) {
            const float along = first + (static_cast<float>(row) * apart);
            for (std::uint32_t place = 0; place < kPlaces; ++place) {
                if (place != open) {
                    peg(along, side_of(place));
                }
            }
            via(at(along - 0.4f, side_of(open)), s_.pace);
            via(at(along + 0.4f, side_of(open)), s_.pace);
            const bool up = open == 0 || (open + 1 < kPlaces && random_.below(2) == 0);
            open = up ? open + 1 : open - 1;
        }
        advance(length);
        s_.speed = std::max(rolled(s_.speed, length, 0.0f, 1.0f), kLeaveSpeed);
        via(at(0.0f), s_.pace);
    }

    // A V of two banked planks, with pegs down its middle: ride its sides.
    void chute()
    {
        constexpr float kPlank = 2.0f;
        const float apart = std::max(rows_apart(), paced(6.0f)); // from one side right over to the other
        const float first = first_row() - (difficulty_ > 3 ? 0.0f : 2.0f);
        constexpr float kStepOut = 0.03f;
        const float bank = glm::radians(20.0f);
        const float high = cm(kPlank * std::sin(bank)); // its rims, level with the track before it
        const float half = kPlank * std::cos(bank) * 0.5f;
        const std::uint32_t count = 2 + random_.below(2);
        const float length = first + (static_cast<float>(count - 1) * apart) + 3.0f;
        run_flat(2.0f);
        s_.pace = std::min({s_.pace, paced(kShapePace), weave_pace(apart, 1.6f)});
        advance(0.0f, -high);
        const glm::vec3 size = extents(kPlank, kThickness, length);
        for (const float side : {-1.0f, 1.0f}) {
            const glm::vec3 outwards = side * side_axis();
            const glm::vec3 position = at(length * 0.5f, side * half, high * 0.5f);
            s_.course.level.platforms.push_back(
                {.position = position, .size = size, .bank = std::copysign(bank, outwards.x + outwards.z)});
            s_.course.platform_sections.push_back(s_.sections);
            s_.course.platform_legs.push_back(leg());
            take_space(position + glm::vec3{0.0f, high * 0.5f, 0.0f}, extents(2.0f * half, high + kThickness, length));
        }
        float side = random_.sign();
        for (std::uint32_t i = 0; i < count; ++i) {
            const float along = first + (static_cast<float>(i) * apart);
            peg(along, 0.0f);
            via(at(along, side * 0.9f, 0.9f * std::tan(bank)), s_.pace);
            side = -side;
        }
        advance(length, -kStepOut);
        keep_rolling(length, 0.0f);
        run_flat(3.0f, 3.8f);
    }

    // A halfpipe downhill, 6 m across (level 5's). Half of them miss their floor for 12 m, further than a jump: ride a wall.
    void pipe()
    {
        constexpr float kRadius = 3.0f;
        constexpr float kWalls = 77.0f; // degrees either side
        constexpr float kNoFloor = 21.0f;
        constexpr float kStepIn = 0.27f; // from the track before it onto its round floor
        constexpr float kStepOut = 0.03f;
        constexpr float kHole = 12.0f;
        const float slope = static_cast<float>(18U + random_.below(7)) / 100.0f;
        const bool hole = random_.below(2) == 0;
        slab(0.0f, 2.0f, 2.4f);
        advance(2.0f, -kStepIn);
        const auto stave = [&](float length, float from, float to) {
            const float drop = cm(length * slope);
            s_.course.level.halfpipes.push_back({.position = at(0.0f), .radius = kRadius, .length = length, .drop = drop,
                                                 .from = glm::radians(from), .to = glm::radians(to), .direction = s_.heading});
            s_.course.pipe_sections.push_back(s_.sections);
            s_.course.pipe_legs.push_back(leg());
            const float left = kRadius * std::sin(glm::radians(from));
            const float right = kRadius * std::sin(glm::radians(to));
            const float rim = kRadius * (1.0f - std::cos(glm::radians(kWalls)));
            const glm::vec3 a = at(0.0f, left, -drop - kThickness);
            const glm::vec3 b = at(length, right, rim);
            add_space({.low = glm::min(a, b), .high = glm::max(a, b), .rise = ahead_axis() * (-drop / length), .rim = rim});
        };
        const auto on = [&](float length) {
            const float drop = cm(length * slope);
            advance(length, -drop);
            keep_rolling(length, drop);
        };
        const float before = std::round(random_.between(8.0f, 11.0f)) + faster_room(2.0f);
        stave(before, -kWalls, kWalls);
        if (hole) {
            const float side = random_.sign();
            const auto on_wall = [&](float ahead, float aside) {
                const float up = kRadius - std::sqrt((kRadius * kRadius) - (aside * aside));
                via(at(ahead, side * aside, up - (ahead * slope)), s_.pace);
            };
            on_wall(before * 0.25f, 0.0f);
            advance(before, -cm(before * slope));
            s_.pace = rolled(s_.pace, before, cm(before * slope), sizes_.push);
            on_wall(-1.5f, 2.1f);
            stave(kHole, -kWalls, -kNoFloor);
            stave(kHole, kNoFloor, kWalls);
            on_wall(kHole * 0.5f, 2.0f);
            on_wall(kHole + 0.5f, 2.0f);
            advance(kHole, -cm(kHole * slope));
            s_.speed = std::max(rolled(s_.speed, before + kHole, cm((before + kHole) * slope), 1.0f), kLeaveSpeed);
            s_.pace = rolled(s_.pace, kHole, cm(kHole * slope), sizes_.push);
        } else {
            on(before);
        }
        const float after = std::round(random_.between(8.0f, 12.0f));
        stave(after, -kWalls, kWalls);
        on(after);
        advance(0.0f, -kStepOut);
        run_flat(5.0f, 5.0f);
    }

    // A short ramp up and a wide gap: even the fastest marble falls short of the far side unless it jumps off the lip.
    void kicker()
    {
        constexpr float kLength = 4.0f;
        constexpr float kRise = 0.6f;
        constexpr float kSlope = kRise / kLength;
        constexpr float kMargin = 0.7f; // the edge catches a marble whose middle is a little short of it,
        constexpr float kLift = 0.4f;   // or lower than it: it rolls up over the edge
        push_ = kKickerPush;
        run_down(difficulty_ == 2 ? 16.0f : 12.0f, 0.26f);
        run_flat(4.0f); // so it rolls again when it gets to the ramp
        push_ = sizes_.push;
        ramp_up(kLength, kRise, sizes_.track);
        advance(kLength, kRise);
        s_.pace = rolled(std::min(s_.pace, kKickerPace), kLength, -kRise, sizes_.push);
        const float pace = s_.pace;
        s_.pace += 1.0f; // told the lip's own speed, the driver would brake up the ramp
        jump_at(at(-0.2f));
        s_.pace = pace - 0.4f; // it stays a little under what it is told
        // The lowest landing that leaves room between how far the fastest one rolls off and a careful one jumps.
        float down = 1.0f;
        float least = 0.0f;
        float most = 0.0f;
        for (int lower = 0; lower <= 17; ++lower) {
            down = 1.0f - (0.1f * static_cast<float>(lower));
            const float up = s_.speed * kSlope;
            const float seconds = (up * up) + (2.0f * 9.81f * (down + kLift)) > 0.0f ? air_time(up, down + kLift) : 0.0f;
            least = (s_.speed * seconds) + (0.5f * kAssistAcceleration * seconds * seconds) + kMargin;
            const float share = down < 0.0f ? 0.78f : 0.82f; // up to a landing, a little too slow is much too short
            most = s_.pace * air_time((s_.pace * kSlope) + kJumpRise, down) * share;
            if (most > least + 0.3f) {
                break;
            }
        }
        const float widest = cm(std::max(least, most));
        land(random_.between(cm(std::clamp(most * 0.92f, least, widest)), widest), cm(down), kSlope);
    }

    void hole()
    {
        run_up_to_edge(5.0f, paced(kJumpPace));
        constexpr float kDown = 0.3f;
        const float across = cm(s_.pace * air_time(kJumpRise, kDown) * sizes_.gap * random_.between(0.6f, 0.76f));
        if (difficulty_ == 1) {
            catch_below(across, kDown);
        }
        land(across, kDown);
    }

    // Under a gap `across` that lands `down` lower, a slab for who falls short, and a ramp beside the landing back up to it
    // (level 1's).
    void catch_below(float across, float down)
    {
        constexpr float kBelow = 1.4f; // under the edge
        constexpr float kLane = 1.8f;
        constexpr float kRamp = 4.0f;
        constexpr float kPad = 1.5f;
        const float side = random_.sign();
        const float beside = cm(side * ((sizes_.track + kLane) * 0.5f));
        const float slab_length = cm(across + 1.5f);
        slab(-1.0f, slab_length, sizes_.track + (2.0f * kLane), 0.0f, -kBelow);
        const float ramp = slab_length - 1.0f; // where it starts
        const glm::vec3 edge = s_.cursor;
        const float fastest = s_.speed;
        s_.speed = kLeaveSpeed;
        s_.cursor = at(ramp, beside, -kBelow);
        ramp_up(kRamp, kBelow - down, kLane);
        s_.cursor = edge;
        slab(ramp + kRamp, kPad, kLane, beside, -down);
        // The bold way falls in and rolls out, so the test driver tries it.
        s_.course.bold_route.back() = {.position = at(-0.4f), .speed = 1.0f, .section = section_, .fastest = fastest};
        via(at(across * 0.5f, 0.0f, -kBelow), 1.0f, Way::Bold, false);
        via(at(across * 0.5f, beside, -kBelow), 1.0f, Way::Bold, false);
        via(at(ramp + kRamp + (kPad * 0.5f), beside, -down), kCareful, Way::Bold);
        via(at(ramp + kRamp + (kPad * 0.5f) + 1.0f, 0.0f, -down), 1.0f, Way::Bold);
        s_.speed = fastest;
    }

    void hurdles()
    {
        constexpr float kHeight = 0.3f;
        run_flat(4.0f);
        s_.pace = std::min(s_.pace, paced(kJumpPace));
        const float before = cm((s_.pace * 0.32f) + 0.2f); // so it is highest over the beam
        const float apart = cm((s_.pace * 0.64f) + random_.between(2.0f, 3.5f));
        const std::uint32_t count = 2 + random_.below(2);
        const float length = cm(before + 0.5f + (static_cast<float>(count - 1) * apart) + before + 1.5f);
        slab(0.0f, length, sizes_.track);
        for (std::uint32_t i = 0; i < count; ++i) {
            const float along = cm(before + 0.5f + (static_cast<float>(i) * apart));
            block(along, 0.0f, sizes_.track, kHeight, kHeight);
            jump_at(at(along - before));
        }
        advance(length);
        via(at(0.0f), s_.pace);
    }

    // Small platforms with gaps between them, one jump each.
    void pads()
    {
        run_up_to_edge(4.0f + faster_room(2.0f), paced(kPadsPace));
        const float jump = s_.pace * 0.64f;
        const std::uint32_t count = 2 + random_.below(2);
        for (std::uint32_t i = 0; i < count; ++i) {
            advance(cm(jump * sizes_.gap * random_.between(0.55f, 0.68f)));
            const float pad = random_.between(3.4f, 4.2f) + faster_room(0.4f);
            const float aside = random_.sign() * random_.between(0.0f, 0.8f);
            advance(0.0f, 0.0f, aside);
            slab(0.0f, pad, cm(sizes_.track * random_.between(0.73f, 1.0f)));
            via(at(0.8f), s_.pace);
            advance(pad);
            jump_at(at(-0.25f));
        }
        land(cm(jump * sizes_.gap * 0.6f), 0.0f);
    }

    // A platform to ride, sideways by `side` or up by `up`.
    void ride(float side, float up)
    {
        constexpr float kBefore = 1.8f;
        constexpr float kDeck = 2.4f;
        slab(0.0f, kBefore, sizes_.track);
        const glm::vec3 size = extents(kDeck, kThickness, kDeck - 0.1f);
        const std::size_t index = add_mover(at(kBefore + (kDeck * 0.5f)), size, mm((side * side_axis()) + glm::vec3{0.0f, up, 0.0f}),
                                            sizes_.ride_dwell, sizes_.ride_leg);
        slab(kBefore + kDeck, 1.8f, sizes_.track, side, up);
        via(at(kBefore - 0.75f), kCareful, Way::Both, true, Wait::Board, index);
        via(at(kBefore + (kDeck * 0.5f)), kCareful, Way::Both, true, Wait::Leave, index);
        advance(kBefore + kDeck + 1.8f, up, side);
        via(at(-1.0f), kCareful);
        via(at(0.0f), kCareful);
    }

    std::size_t add_mover(const glm::vec3& position, const glm::vec3& size, const glm::vec3& travel, float dwell, float leg)
    {
        std::vector<Mover>& movers = s_.course.level.movers;
        const float period = cm(2.0f * (dwell + leg));
        movers.push_back({.position = position,
                          .size = size,
                          .travel = travel,
                          .period = period,
                          .dwell = dwell,
                          .phase = random_.between(0.0f, period)});
        take_space(position, size, travel);
        const glm::vec3 fastest = glm::abs(glm::normalize(travel)) * mover_peaks(movers.back()).speed;
        s_.spaces.back().lift = fastest.y;
        s_.spaces.back().drift = std::max(fastest.x, fastest.z);
        return movers.size() - 1;
    }

    // A round trip of an arm over a square pad, crossed on either side of its hub.
    void spinner()
    {
        constexpr float kArm = 2.05f;
        constexpr float kPad = 4.6f;
        constexpr float kBefore = 1.4f;
        constexpr float kAfter = 1.4f;
        const float hub = kBefore + (kPad * 0.5f);
        slab(0.0f, kBefore, sizes_.track);
        slab(kBefore, kPad, kPad);
        slab(kBefore + kPad, kAfter, sizes_.track);
        std::vector<Spinner>& spinners = s_.course.level.spinners;
        spinners.push_back({.position = at(hub),
                            .length = kArm,
                            .speed = sizes_.spinner_speed,
                            .clockwise = random_.below(2) == 0,
                            .angle = static_cast<float>(random_.below(360))});
        // Round the side where the arm moves the marble's way: against a fast one there is no gap to pass in.
        const float side = spinners.back().clockwise ? -1.1f : 1.1f;
        via(at(0.6f), kCareful, Way::Both, true, Wait::Cross, spinners.size() - 1);
        via(at(hub - 1.0f, side), kCruise);
        via(at(hub + 1.0f, side), kCruise);
        via(at(hub + (kPad * 0.5f) + 0.5f), kCareful);
        advance(kBefore + kPad + kAfter);
        via(at(0.0f), kCareful);
    }

    // One-armed spinners one after another, on posts beside a lane or down the middle of a wide one, each arm sweeping all of
    // the way past it. They turn equally fast, so the way through opens once a turn: every arm points away from a marble that
    // set off at the right moment.
    void spinner_row()
    {
        constexpr float kFrom = 2.5f;   // m, where it waits
        const bool middle = difficulty_ > 1 && random_.below(3) == 0;
        const float lane = middle ? 4.6f : cm(std::max(sizes_.track * 0.9f, 2.2f));
        const float pace = std::min(paced(kTimingPace), 5.5f);
        const std::uint32_t count = 3 + random_.below(difficulty_ > 3 ? 3 : 2);
        const float apart = random_.between(4.2f, 5.4f);
        const float first = 6.5f;
        const float length = cm(first + (static_cast<float>(count - 1) * apart) + 3.0f);
        const float speed = std::round(sizes_.spinner_speed * random_.between(0.9f, 1.05f));
        const float aside = middle ? random_.sign() * 1.35f : 0.0f; // of the way through
        slab(0.0f, length, lane);
        std::vector<Spinner>& spinners = s_.course.level.spinners;
        via(at(0.6f), kCareful);
        via(at(kFrom, aside), kCareful, Way::Both, true, Wait::Cross, spinners.size());
        s_.course.safe_route.back().pieces = count;
        s_.course.bold_route.back().pieces = count;
        float side = random_.sign();
        const bool alternate = random_.below(3) != 0;
        constexpr float kStep = 0.01f; // s
        float seconds = 0.0f;
        float speed_now = 0.0f;
        float rolled_to = kFrom;
        for (std::uint32_t i = 0; i < count; ++i) {
            const float along = cm(first + (static_cast<float>(i) * apart));
            const float post = middle ? 0.0f : side * ((lane * 0.5f) + 0.45f);
            if (!middle) {
                slab(along - 0.6f, 1.2f, 1.2f, side * ((lane * 0.5f) + 0.6f));
            }
            // When a marble that set off at 0 s passes it, and the arm's direction then: away from it, roughly.
            while (rolled_to < along) {
                speed_now = std::min(speed_now + (push_gain(speed_now) * kStep), pace);
                rolled_to += speed_now * kStep;
                seconds += kStep;
            }
            const glm::vec3 away = (middle ? -aside : side) * side_axis();
            const bool clockwise = random_.below(2) == 0;
            const float then = glm::degrees(std::atan2(-away.z, away.x)) + random_.between(-10.0f, 10.0f);
            const float turned_by = speed * seconds * (clockwise ? -1.0f : 1.0f);
            const float angle = std::round(then - turned_by);
            spinners.push_back({.position = at(along, post),
                                .length = middle ? 2.1f : cm(0.45f + (lane * (difficulty_ == 1 ? 0.75f : 0.95f))),
                                .speed = speed,
                                .clockwise = clockwise,
                                .angle = angle - (360.0f * std::floor(angle / 360.0f))});
            side = alternate ? -side : side;
        }
        s_.pace = pace;
        via(at(length, aside), pace);
        advance(length);
        s_.speed = kLeaveSpeed;
        run_flat(3.0f);
    }

    void finish(float speed = kCruise)
    {
        begin(SectionKind::Finish);
        slab(0.0f, 5.0f, sizes_.track + 0.6f);
        s_.course.level.goal = line();
        via(at(2.5f), speed);
        via(at(4.6f), speed);
        advance(5.0f);
    }

    // The whole course from above and in front.
    void add_overview()
    {
        Bounds bounds = kEmptyBounds;
        for (const Space& space : s_.spaces) {
            bounds = {.min = glm::min(bounds.min, space.low), .max = glm::max(bounds.max, space.high)};
        }
        const glm::vec3 middle = (bounds.min + bounds.max) * 0.5f;
        const float reach = glm::length(bounds.max - bounds.min) * 0.5f;
        std::vector<View>& views = s_.course.level.views;
        views.insert(views.begin(), View{.name = "overview",
                                         .camera = mm(middle + (glm::vec3{0.42f, 1.5f, 1.26f} * reach)),
                                         .target = mm(middle),
                                         .marble = s_.course.level.start});
    }

    Random random_;
    std::uint8_t difficulty_;
    Sizes sizes_;
    std::uint32_t sections_ = 0; // in the whole course, the finish included
    State s_;
    SectionKind section_ = SectionKind::Start;
    float descent_ = 18.0f; // m, how long the next long descent is at least
    float push_; // of the full push, by a careful player here
    int tries_ = 0; // at the section being laid
};

} // namespace

std::uint32_t most_skipped(std::uint32_t section, std::uint32_t sections) noexcept
{
    // The last quarter is always played: no fall skips into it.
    return section > sections - std::max(sections / 4U, 2U) ? 0U : sections / 6U;
}

namespace {

// About how long the test driver takes the safe way, which is a little longer than a careful player.
float route_seconds(const GeneratedCourse& course)
{
    constexpr float kFaster = 3.0f; // m/s^2, on the way to a faster point
    constexpr float kSlower = 2.0f; // and to a slower one
    const std::span<const RoutePoint> route{course.safe_route};
    std::vector<float> speeds(route.size());
    const auto limit = [&](std::size_t from, std::size_t to, float rate) {
        const float reached = std::sqrt((speeds[from] * speeds[from]) + (2.0f * rate * glm::distance(route[from].position, route[to].position)));
        speeds[to] = std::min(speeds[to], reached);
    };
    for (std::size_t i = 0; i < route.size(); ++i) {
        speeds[i] = i == 0 || route[i].wait != Wait::None ? 0.0f : route[i].speed;
    }
    for (std::size_t i = 1; i < route.size(); ++i) {
        limit(i - 1, i, kFaster);
    }
    for (std::size_t i = route.size() - 1; i > 0; --i) {
        limit(i, i - 1, kSlower);
    }
    float seconds = 0.0f;
    for (std::size_t i = 1; i < route.size(); ++i) {
        const float metres = glm::distance(route[i - 1].position, route[i].position);
        seconds += metres / std::max((speeds[i - 1] + speeds[i]) * 0.5f, 0.5f);
        // What it waits on average, measured with the driver; to cross something, hardly longer than it takes to stop, and before
        // a row of spinners not even that.
        const bool rides = route[i].wait == Wait::Board || route[i].wait == Wait::Leave;
        seconds += rides ? 0.7f : (route[i].pieces > 1 ? -2.5f : 0.0f);
    }
    return seconds;
}

} // namespace

GeneratedCourse generate_course(const CourseRecipe& recipe)
{
    const CourseRecipe valid{.difficulty = std::clamp<std::uint8_t>(recipe.difficulty, 1, kMaxCourseDifficulty),
                             .seed = recipe.seed};
    const Sizes& sizes = kSizes[valid.difficulty - 1U];
    // The plan gets a section more or fewer until the course takes about as long as the time drawn for it. One that finds no
    // place in kTries layouts gets shorter, and so does one that takes too many planks.
    constexpr std::uint32_t kTries = 30;
    constexpr std::uint32_t kFits = 24; // layouts to choose the best of, if none is good enough
    constexpr float kNear = 2.5f;       // s
    constexpr float kSpare = 3.5f;      // s, from the difficulty's shortest and longest: the test driver isn't as exact as the estimate
    const float wanted = Random{hash32(valid.seed) + valid.difficulty}.between(sizes.shortest + kSpare, sizes.longest - kSpare);
    std::uint32_t runs = sizes.runs;
    std::uint32_t sections = runs * sizes.sections;
    std::uint32_t dropped = 0;
    const auto shorten = [&] {
        if (sections > runs) {
            --sections;
        } else if (runs > 1) {
            --runs; // the others get its section
        } else {
            sections = 1;
        }
    };
    constexpr float kPace = 5.0f;     // m/s, about
    constexpr float kFar = 0.2f;      // of a course's length, from its start to its finish as the crow flies
    constexpr float kPerMetre = 0.1f; // s, what each metre further counts as
    const auto start_to_finish = [](const GeneratedCourse& course) {
        const glm::vec3 way = course.level.goal.position - course.level.start;
        return glm::length(glm::vec2{way.x, way.z});
    };
    std::optional<GeneratedCourse> nearest;
    float least_miss = 0.0f;
    std::uint32_t unfitting = 0; // layouts in a row
    std::uint32_t fitting = 0;
    std::uint32_t layout = 0;
    for (; fitting < kFits || !nearest; ++layout) {
        const std::vector<RunSection> plan = plan_runs(plan_random(valid), valid.difficulty, runs, sections);
        const std::uint32_t seed = hash32(valid.seed ^ (std::uint32_t{valid.difficulty} << 24U)) + (layout * 0x632be5abU);
        std::optional<GeneratedCourse> course = Builder{valid, seed}.build(plan);
        if (!course) {
            if (++unfitting % kTries == 0) {
                shorten();
                ++dropped;
            }
            continue;
        }
        unfitting = 0;
        ++fitting;
        if (level_pieces(course->level) > kMaxLevelPieces) {
            shorten();
            ++dropped;
            continue;
        }
        course->seconds = route_seconds(*course);
        const float over = course->seconds - wanted;
        // Of those near enough in time, one whose finish isn't far from its start.
        const float beyond = std::max(start_to_finish(*course) - (kFar * kPace * course->seconds), 0.0f);
        const float miss = std::max(std::abs(over) - kNear, 0.0f) + (beyond * kPerMetre);
        if (!nearest || miss < least_miss) {
            nearest = std::move(course);
            least_miss = miss;
        }
        if (miss <= 0.0f) {
            break;
        }
        if (std::abs(over) <= kNear) {
            continue;
        }
        if (over > 0.0f) {
            shorten();
        } else {
            ++sections;
        }
    }
    nearest->level.name = course_name(valid);
    nearest->level.difficulty = valid.difficulty;
    nearest->layouts = layout + 1;
    nearest->dropped = dropped;
    return std::move(*nearest);
}

std::string recipe_text(const CourseRecipe& recipe)
{
    return std::format("{}-{}", recipe.difficulty, recipe.seed);
}

std::optional<CourseRecipe> parse_recipe(std::string_view text)
{
    if (text.size() < 3 || text[0] < '1' || text[0] > '5' || text[1] != '-') {
        return std::nullopt;
    }
    CourseRecipe recipe{.difficulty = static_cast<std::uint8_t>(text[0] - '0')};
    const std::string_view digits = text.substr(2);
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), recipe.seed);
    // Only as recipe_text() writes it: no leading zeros.
    if (error != std::errc{} || recipe_text(recipe) != text) {
        return std::nullopt;
    }
    return recipe;
}

std::string_view section_name(SectionKind section) noexcept
{
    constexpr std::array<std::string_view, 27> kNames{
        "start", "checkpoint", "ferry", "lift", "spinner", "spinner-row", "long-descent", "halfpipe", "kicker", "hole", "hurdles",
        "pads", "weave", "hills", "chute", "curve", "shuttle-hop", "skipping-rope", "plank-run", "narrow-s", "walls",
        "peg-field", "rolling-climb", "spiral", "big-drop", "wide-fork", "finish"};
    return kNames[static_cast<std::size_t>(section)];
}

std::optional<CourseTheme> course_theme(const CourseRecipe& recipe, std::uint32_t version)
{
    if (version < kRunsVersion && recipe.difficulty != 3) {
        return std::nullopt; // only difficulty 3 had runs
    }
    Random random = plan_random(recipe);
    return draw_theme(random, recipe.difficulty, version);
}

std::string_view theme_name(CourseTheme theme) noexcept
{
    constexpr std::array<std::string_view, 5> kNames{"Speed", "Jumps", "Timing", "Precision", "Height"};
    return kNames[static_cast<std::size_t>(theme)];
}

std::string course_name(const CourseRecipe& recipe, std::uint32_t version)
{
    if (const auto theme = version >= kThemesVersion ? course_theme(recipe, version) : std::nullopt) {
        return std::format("Random {} · {} · {}", recipe.difficulty, theme_name(*theme), recipe.seed);
    }
    return std::format("Random {} · {}", recipe.difficulty, recipe.seed);
}

} // namespace taw
