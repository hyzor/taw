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
#include <limits>
#include <span>
#include <utility>

namespace taw {
namespace {

// Everything is laid out in whole centimetres (positions in millimetres: a middle between two edges), so the rounding
// of float arithmetic can't make two machines' courses differ, and the files read like hand-made ones.
float cm(float metres) noexcept
{
    return std::round(metres * 100.0f) / 100.0f;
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

// The numbers of one difficulty (metres, seconds, slopes as rise over length).
struct Sizes {
    float track;         // the ordinary width
    float bridge;        // a narrow bridge's width, and a fork's lower path's
    float plank;         // a plank's width: the marble is 1 m across, so only its middle has to stay on
    float gate;          // between a gate's blocks
    float slope;         // of descents, and at most kClimbSlope of climbs
    float gap;           // the widest jump
    float obstacle_step; // between a slalom's rows
    float corner;        // a corner's square pad
    float shuttle_width;
    float shuttle_dwell; // how long a shuttle stays in line
    float shuttle_leg;   // and how long it takes to slide aside
    float ride_dwell;    // the same for lifts and ferries
    float ride_leg;
    float spinner_speed; // degrees per second
    std::size_t checkpoints;
    float area; // a course fits in a square this wide, so it folds and passes over itself instead of leaving
};
constexpr std::array<Sizes, kMaxCourseDifficulty> kSizes{{
    {.track = 3.2f, .bridge = 1.8f, .plank = 0.9f, .gate = 1.7f, .slope = 0.25f, .gap = 1.0f, .obstacle_step = 3.6f,
     .corner = 3.4f, .shuttle_width = 2.8f, .shuttle_dwell = 1.4f, .shuttle_leg = 2.2f, .ride_dwell = 1.8f, .ride_leg = 2.6f,
     .spinner_speed = 50.0f, .checkpoints = 1, .area = 46.0f},
    {.track = 2.8f, .bridge = 1.5f, .plank = 0.7f, .gate = 1.45f, .slope = 0.30f, .gap = 1.3f, .obstacle_step = 3.2f,
     .corner = 3.0f, .shuttle_width = 2.6f, .shuttle_dwell = 1.2f, .shuttle_leg = 1.9f, .ride_dwell = 1.7f, .ride_leg = 2.5f,
     .spinner_speed = 55.0f, .checkpoints = 1, .area = 57.0f},
    {.track = 2.4f, .bridge = 1.25f, .plank = 0.55f, .gate = 1.25f, .slope = 0.36f, .gap = 1.7f, .obstacle_step = 2.9f,
     .corner = 2.6f, .shuttle_width = 2.3f, .shuttle_dwell = 0.9f, .shuttle_leg = 1.7f, .ride_dwell = 1.6f, .ride_leg = 2.4f,
     .spinner_speed = 65.0f, .checkpoints = 2, .area = 63.0f},
    {.track = 2.2f, .bridge = 1.1f, .plank = 0.45f, .gate = 1.15f, .slope = 0.42f, .gap = 2.0f, .obstacle_step = 2.6f,
     .corner = 2.4f, .shuttle_width = 2.0f, .shuttle_dwell = 0.7f, .shuttle_leg = 1.5f, .ride_dwell = 1.4f, .ride_leg = 2.3f,
     .spinner_speed = 80.0f, .checkpoints = 2, .area = 68.0f},
    {.track = 2.0f, .bridge = 1.0f, .plank = 0.38f, .gate = 1.1f, .slope = 0.46f, .gap = 2.2f, .obstacle_step = 2.4f,
     .corner = 2.2f, .shuttle_width = 1.8f, .shuttle_dwell = 0.55f, .shuttle_leg = 1.4f, .ride_dwell = 1.3f, .ride_leg = 2.2f,
     .spinner_speed = 95.0f, .checkpoints = 3, .area = 72.0f},
}};

// What a course of each difficulty is made of, in a random order: difficulty is mostly this, not widths, since static
// track can be crawled whatever its width (GAME_DESIGN §4).
constexpr std::array kVeryEasy{SectionKind::Descent, SectionKind::Loop,    SectionKind::Bump, SectionKind::Bridge,
                               SectionKind::Slalom,  SectionKind::Fork,    SectionKind::Gate,
                               SectionKind::Plank,   SectionKind::Climb};
constexpr std::array kEasy{SectionKind::Descent, SectionKind::Loop,    SectionKind::Gap,    SectionKind::Shuttle,
                           SectionKind::Fork,    SectionKind::Fork,    SectionKind::Slalom, SectionKind::Pegs,
                           SectionKind::Plank,   SectionKind::Plank,   SectionKind::Climb,  SectionKind::Lift};
constexpr std::array kIntermediate{SectionKind::Descent, SectionKind::PegDescent, SectionKind::Gap,
                                   SectionKind::Shuttle, SectionKind::Spinner,    SectionKind::Lift,
                                   SectionKind::Ferry,   SectionKind::Fork,       SectionKind::Fork,
                                   SectionKind::Slalom,  SectionKind::Gate,       SectionKind::Plank,
                                   SectionKind::Plank,   SectionKind::Climb,      SectionKind::Lift,
                                   SectionKind::Loop};
constexpr std::array kExpert{SectionKind::PegDescent, SectionKind::PegDescent, SectionKind::Gap,     SectionKind::Gap,
                             SectionKind::Shuttle,    SectionKind::Shuttle,    SectionKind::Spinner, SectionKind::Lift,
                             SectionKind::Ferry,      SectionKind::Fork,       SectionKind::Fork,    SectionKind::Gate,
                             SectionKind::Slalom,     SectionKind::Plank,      SectionKind::Plank,   SectionKind::Climb,
                             SectionKind::Lift,       SectionKind::Loop};
constexpr std::array kInsane{SectionKind::PegDescent, SectionKind::PegDescent, SectionKind::Loop,       SectionKind::Gap,
                             SectionKind::Gap,        SectionKind::Shuttle,    SectionKind::Shuttle,    SectionKind::Loop,   
                             SectionKind::Spinner,    SectionKind::Spinner,    SectionKind::Lift,       SectionKind::Ferry,
                             SectionKind::Fork,       SectionKind::Fork,       SectionKind::Gate,       SectionKind::Slalom,
                             SectionKind::Plank,      SectionKind::Plank,      SectionKind::Plank,      SectionKind::Climb,
                             SectionKind::Climb,      SectionKind::Lift};
constexpr std::array<std::span<const SectionKind>, kMaxCourseDifficulty> kContents{kVeryEasy, kEasy, kIntermediate, kExpert,
                                                                                   kInsane};

constexpr float kThickness = 0.3f;
constexpr float kBlockHeight = 0.6f;
constexpr float kBlockDepth = 0.4f;
constexpr float kPegOffset = 0.6f;   // either side of the middle: a straight line down it hits every peg
constexpr float kGapDrop = 0.8f;     // from a gap's edge to its landing
constexpr float kClimbSlope = 0.36f; // the push still wins well from a standstill
constexpr float kForkDrop = 2.6f;    // from a fork's hole to the path below
constexpr float kMoreRoom = 0.01f;     // how much wider each new try at a course may get, so a hard one still fits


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

// The route's speeds (m/s): what a careful player manages, not the fastest line.
constexpr float kFast = 6.0f;
constexpr float kCruise = 4.0f;
constexpr float kCareful = 2.6f;
constexpr float kPlankSpeed = 2.0f;
constexpr float kCorner = 1.6f;
constexpr float kDropSpeed = 1.3f;

// Runs (PLAN 15.4c).
constexpr std::uint8_t kRunsDifficulty = 3; // the only one with them, as a trial
constexpr float kRunWidth = 3.0f;
constexpr float kRunsArea = 400.0f;    // as wide as they get
constexpr float kCarefulPush = 0.6f;   // of the full push, on the way to a jump
constexpr float kJumpPace = 8.5f;      // m/s: the gaps are made for this at most, however fast it comes
constexpr float kPadsPace = 7.0f;
constexpr float kKickerPace = 10.5f;
constexpr float kKickerPush = 0.9f; // a ramp ahead asks for speed
constexpr float kWallsPace = 4.5f;
constexpr float kPegFieldPace = 5.0f;
constexpr float kPlankRunPace = 4.5f;
constexpr float kBigDrop = 3.0f; // m
constexpr float kTimingPace = 4.8f; // onto a moving deck, over an arm
constexpr float kShapePace = 6.5f; // steering round what a stretch of track misses or has standing on it

// How far from rest, pushing on the flat, the marble needs to reach `speed` (push(), rolling resistance).
float run_up(float speed) noexcept
{
    constexpr float kStep = 0.05f;
    float squared = 0.0f;
    float distance = 0.0f;
    while (squared < speed * speed && distance < 20.0f) {
        const float v = std::sqrt(squared);
        const float acceleration =
            (kPushAcceleration * (1.0f - (v / kPushTopSpeed))) - kRollingResistance - (kRollingDrag * v);
        squared += 2.0f * acceleration * kStep;
        distance += kStep;
    }
    return cm(distance);
}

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
    bool below_spiral = false; // the lower part of a spiral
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
        low.y += space.moving ? kThickness : high.y - low.y;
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
        const float speed = (ahead ? from.speed : kLeaveSpeed) + from.drift;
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

struct RunPlan {
    CourseTheme theme;
    std::vector<RunSection> sections;
};

// The first number drawn, so that a course's name needs no more than its recipe and version.
CourseTheme draw_theme(Random& random, std::uint32_t version) noexcept
{
    return static_cast<CourseTheme>(random.below(version < kHeightVersion ? 4 : 5));
}

// Which runs a course of runs holds (PLAN 15.4): its theme decides two in three of them.
RunPlan plan_runs(Random random)
{
    using enum SectionKind;
    static constexpr std::array kSpeedRun{Pipe, Kicker, LongDescent, Pipe, Hills, Chute, Weave, Curve};
    static constexpr std::array kJumpsRun{Hole, Hurdles, Pads, Kicker, Weave, Hills, Curve};
    static constexpr std::array kTimingRun{ShuttleHop, SkippingRope, Spinner, ShuttleHop, SkippingRope, Ferry, Lift};
    static constexpr std::array kPrecisionRun{PlankRun, NarrowS, Walls, PegField, PlankRun, Weave};
    static constexpr std::array kHeightRun{RollingClimb, Spiral, BigDrop, WideFork, RollingClimb, Spiral, BigDrop, Lift};
    static constexpr std::array<std::span<const SectionKind>, 5> kRuns{kSpeedRun, kJumpsRun, kTimingRun, kPrecisionRun,
                                                                       kHeightRun}; // CourseTheme's order
    const auto theme = static_cast<std::uint32_t>(draw_theme(random, kGeneratorVersion));
    const std::uint32_t runs = 2 + random.below(3);
    std::vector<RunSection> plan;
    std::uint32_t pipes = 0; // hundreds of planks each
    bool forked = false;     // once is enough
    for (std::uint32_t run = 0; run < runs; ++run) {
        // The first run always shows the theme.
        const bool themed = run == 0 || random.below(3) != 0;
        const std::uint32_t others = random.below(std::uint32_t{kRuns.size()} - 1);
        const std::span<const SectionKind> kinds = kRuns[themed ? theme : (theme + 1 + others) % kRuns.size()];
        // Slower sections need no long way down to them.
        const bool slow = kinds.data() == kTimingRun.data() || kinds.data() == kPrecisionRun.data() || kinds.data() == kHeightRun.data();
        plan.push_back({.kind = LongDescent, .new_run = run > 0, .descent = slow ? 9.0f : 18.0f});
        const std::uint32_t count = 2 + random.below(5 - runs); // more runs, shorter ones: a level has at most kMaxLevelPieces
        const auto rides = [](SectionKind kind) { return kind == Ferry || kind == Lift; };
        bool ridden = false; // a ride stops the run: at most one
        bool spiralled = false;
        for (std::uint32_t laid = 0; laid < count;) {
            const SectionKind kind = kinds[random.below(static_cast<std::uint32_t>(kinds.size()))];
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
    return {.theme = static_cast<CourseTheme>(theme), .sections = std::move(plan)};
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
    // `dropped`: how many of the difficulty's sections to leave out. `room`: how much wider than usual it may get.
    Builder(const CourseRecipe& recipe, std::uint32_t seed, std::size_t dropped, float room)
        : random_{seed}, difficulty_{recipe.difficulty}, sizes_{kSizes[recipe.difficulty - 1U]}, dropped_{dropped}
    {
        sizes_.area = cm(sizes_.area * room);
    }

    // None when the layout ran into itself with no way on.
    [[nodiscard]] std::optional<GeneratedCourse> build()
    {
        start();
        const std::span<const SectionKind> contents = kContents[difficulty_ - 1U];
        const std::size_t count = contents.size() - std::min(dropped_, contents.size() - 1);
        sections_ = static_cast<std::uint32_t>(count) + 1;
        // Where each section was laid from, so a dead end is left by going back a few and on another way.
        std::vector<Step> steps{{.state = s_, .left = {contents.begin(), contents.end()}}};
        for (std::size_t dead_ends = 0;;) {
            s_ = steps.back().state;
            const std::size_t laid = steps.size() - 1;
            if (laid == count && attempt([&] { finish(); })) {
                break;
            }
            if (std::optional<Step> next = laid < count ? lay_next(steps.back(), laid, count) : std::nullopt) {
                steps.push_back(std::move(*next));
                continue;
            }
            const std::size_t back = 1 + (dead_ends++ / 3); // further each time: the way in is what is wrong
            if (back >= steps.size()) {
                return std::nullopt;
            }
            steps.resize(steps.size() - back);
        }
        add_overview();
        return std::move(s_.course);
    }

    // The same for a course of runs (PLAN 15.4c): each a long way down to build speed and a few sections taken at that
    // speed, then a wide pad to settle on, a turn and a checkpoint. None when `plan` found no place.
    [[nodiscard]] std::optional<GeneratedCourse> build(std::span<const RunSection> plan)
    {
        sizes_.area = kRunsArea;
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
        for (int tries = 0; tries < 20; ++tries) {
            if (attempt([&] {
                    if (section.new_run) {
                        settle(random_.sign());
                        checkpoint(rolled(s_.pace, 3.5f, 0.0f, kCarefulPush), rolled(s_.pace, 7.0f, 0.0f, kCarefulPush));
                        s_.pace = rolled(s_.pace, 7.0f, 0.0f, kCarefulPush);
                    }
                    descent_ = section.descent;
                    lay(section.kind);
                })) {
                return true;
            }
        }
        return false;
    }

    // A course so far, and what is left to lay.
    struct Step {
        State state;
        std::vector<SectionKind> left;
        SectionKind last = SectionKind::Start;
        int straight = 0; // sections since the last turn
    };

    // Lays one more section after `from`'s `laid` of `count`, with a checkpoint before it where one is due; none when
    // nothing fits.
    [[nodiscard]] std::optional<Step> lay_next(const Step& from, std::size_t laid, std::size_t count)
    {
        const std::size_t checkpoints = s_.course.level.checkpoints.size();
        if (checkpoints < sizes_.checkpoints && laid >= ((checkpoints + 1) * count) / (sizes_.checkpoints + 1) &&
            !attempt([&] { checkpoint(); })) {
            return std::nullopt;
        }
        // Straight on after a checkpoint: a turn could be jumped to from before it, past the end of its line.
        const bool checkpointed = s_.course.level.checkpoints.size() > checkpoints;
        for (int tries = 0; tries < 30; ++tries) {
            const std::size_t pick = random_.below(static_cast<std::uint32_t>(from.left.size()));
            const SectionKind kind = from.left[pick];
            const bool repeated = kind == from.last && tries < 15;
            if (repeated || (from.last == SectionKind::Start && !gentle(kind))) {
                continue;
            }
            const bool turn = laid > 0 && !checkpointed && (from.straight >= 2 || random_.below(4) != 0);
            const float side = random_.sign();
            if (attempt([&] {
                    if (turn) {
                        corner(side);
                    }
                    lay(kind);
                })) {
                // A fork and a loop turn by themselves.
                const bool turned = turn || kind == SectionKind::Fork || kind == SectionKind::Loop;
                Step next{.state = s_, .left = from.left, .last = kind, .straight = turned ? 0 : from.straight + 1};
                next.left.erase(next.left.begin() + static_cast<std::ptrdiff_t>(pick));
                return next;
            }
        }
        return std::nullopt;
    }

    // The first section shows the controls before anything can go wrong fast.
    [[nodiscard]] static bool gentle(SectionKind kind) noexcept
    {
        return kind == SectionKind::Descent || kind == SectionKind::Slalom || kind == SectionKind::Gate ||
               kind == SectionKind::Bridge || kind == SectionKind::Bump || kind == SectionKind::Climb;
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
        for (const Space& space : added) {
            s_.area = {.min = glm::min(s_.area.min, space.low), .max = glm::max(s_.area.max, space.high)};
        }
        const glm::vec3 size = s_.area.max - s_.area.min;
        if (std::max(size.x, size.z) > sizes_.area) {
            return false;
        }
        for (const Space& space : added) {
            for (const Space& other : old) {
                // Pieces that join, and those round a corner from each other, may touch but not overlap.
                const bool joined = other.unit + 2 >= space.unit;
                const float beside = joined ? -0.02f : kBeside;
                const bool near = space.low.x < other.high.x + beside && other.low.x < space.high.x + beside &&
                                  space.low.z < other.high.z + beside && other.low.z < space.high.z + beside;
                if (near && space.low.y < other.high.y + kAbove && other.low.y < space.high.y + kAbove) {
                    return false;
                }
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
            if (space.moving || space.high.y < marble.y || space.high.z < marble.z || space.low.z > marble.z + to_eye.z ||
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
        case SectionKind::Descent:
        case SectionKind::PegDescent:
            descent(kind == SectionKind::PegDescent);
            break;
        case SectionKind::Loop:
            loop();
            break;
        case SectionKind::Climb:
            climb();
            break;
        case SectionKind::Bridge:
            bridge();
            break;
        case SectionKind::Plank:
            plank();
            break;
        case SectionKind::Gate:
            gate();
            break;
        case SectionKind::Slalom:
            slalom();
            break;
        case SectionKind::Pegs:
            pegs();
            break;
        case SectionKind::Gap:
            gap();
            break;
        case SectionKind::Bump:
            bump();
            break;
        case SectionKind::Fork:
            fork();
            break;
        case SectionKind::Shuttle:
            shuttle();
            break;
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
        case SectionKind::Corner:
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
        if (kind != SectionKind::Corner && kind != SectionKind::Checkpoint) {
            ++s_.sections;
            if (kind != SectionKind::Finish) {
                s_.course.sections.push_back(kind);
            }
        }
        if (kind != SectionKind::Corner) {
            // A view of every section, from where the player's camera is as they get there.
            std::vector<View>& views = s_.course.level.views;
            const glm::vec3 near = mm(s_.cursor - (0.6f * ahead_axis()));
            views.push_back({.name = std::format("{:02}-{}", views.size(), section_name(kind)),
                             .camera = near + mm(to_camera(kCameraPitch, kCameraOffset)) + glm::vec3{0.0f, kMarbleRadius, 0.0f},
                             .target = near + glm::vec3{0.0f, 1.2f, 0.0f},
                             .marble = near});
        }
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
        space.throws = section_ == SectionKind::PegDescent || section_ == SectionKind::Gate ||
                       section_ == SectionKind::Slalom || section_ == SectionKind::Pegs || section_ == SectionKind::Bump ||
                       section_ == SectionKind::Hurdles || section_ == SectionKind::LongDescent ||
                       section_ == SectionKind::Weave || section_ == SectionKind::Chute ||
                       section_ == SectionKind::SkippingRope || section_ == SectionKind::Walls ||
                       section_ == SectionKind::PegField ||
                       (difficulty_ <= 3 && (section_ == SectionKind::Corner || section_ == SectionKind::Loop)); // walls round pads
        space.throws = space.throws && (difficulty_ != kRunsDifficulty || section_ != SectionKind::Corner); // tall ones don't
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

    // A wall along the edge of a pad, `length` long, across the course or along it. Over the marble's middle: a lower one
    // throws a fast marble up and over, far enough to skip half a course.
    void wall(const glm::vec3& position, float length, bool across, float height = kBlockHeight)
    {
        const bool along_z = (s_.heading == Direction::Forward || s_.heading == Direction::Back) != across;
        s_.course.level.rails.push_back({.position = position, .length = length, .height = height, .width = 0.12f,
                                         .yaw = along_z ? 0.0f : glm::radians(90.0f)});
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

    // Three turns the same way, down or up by a storey, and out under or over the way in: off one onto the other is a
    // small shortcut.
    void loop()
    {
        const float pad = sizes_.corner;
        const float width = std::min(sizes_.track, pad);
        const float side = random_.sign();
        const float aside = random_.between(3.6f, 4.6f);
        const float back = random_.between(3.4f, 4.2f);
        constexpr float kStorey = 2.6f;
        // The last leg crosses the first just after its start.
        const float ahead = cm(back + ((pad + width) * 0.5f) + 0.3f);
        const float under = cm((width * 0.5f) + 0.4f); // flat from here on
        const float last = cm(aside + (pad * 0.5f) - under);
        const float slope = (random_.below(2) == 0 ? -kStorey : kStorey) / (aside + back + last);
        const auto leg = [&](float length, float rise) {
            if (rise > 0.0f) {
                ramp_up(length, rise, width);
            } else {
                ramp_down(0.0f, length, -rise, width);
            }
            advance(length, rise);
            via(at(0.0f), kCareful);
        };
        slab(0.0f, ahead, width);
        advance(ahead);
        via(at(0.0f), kCareful);
        turn_pad(side);
        leg(aside, cm(slope * aside));
        turn_pad(side);
        leg(back, cm(slope * back));
        turn_pad(side);
        leg(last, cm(std::copysign(kStorey, slope) - cm(slope * aside) - cm(slope * back)));
        const float out = cm((2.0f * under) + 1.0f);
        slab(0.0f, out, width);
        advance(out);
        via(at(0.0f), kCareful);
    }

    // A square pad, left by the side `side` points to. The easier courses have walls to roll against.
    void corner(float side)
    {
        begin(SectionKind::Corner);
        turn_pad(side);
        via(s_.cursor, kCareful);
    }
    void turn_pad(float side)
    {
        const float pad = sizes_.corner;
        slab(0.0f, pad, pad);
        if (difficulty_ <= 3) {
            wall(at(pad - 0.06f), pad, true);
        }
        if (difficulty_ <= 2) {
            wall(at(pad * 0.5f, -side * ((pad * 0.5f) - 0.06f)), pad - 0.3f, false);
        }
        via(at(pad * 0.5f), kCorner);
        s_.cursor = at(pad * 0.5f, side * pad * 0.5f);
        s_.heading = turned(s_.heading, side);
        s_.speed = kLeaveSpeed; // no faster round a corner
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

    void descent(bool with_pegs)
    {
        const float length = with_pegs ? random_.between(7.0f, 9.0f) : random_.between(5.0f, 7.0f);
        const float slope = with_pegs ? sizes_.slope * 0.8f : sizes_.slope;
        const float drop = cm(length * slope);
        const float width = with_pegs ? std::max(sizes_.track, 2.8f) : sizes_.track;
        ramp_down(0.0f, length, drop, width);
        if (with_pegs) {
            const std::uint32_t count = difficulty_ >= 4 ? 3 : 2;
            float side = random_.sign();
            for (std::uint32_t i = 0; i < count; ++i) {
                const float along = cm(2.0f + (static_cast<float>(i) * (length - 2.8f) / static_cast<float>(count)));
                // Sunk a little, so its foot meets the slope all round.
                s_.course.level.pegs.push_back(
                    {.position = at(along, side * kPegOffset, (-along * slope) - 0.08f), .height = 0.7f});
                via(at(along, -side * 0.45f, -along * slope), kCareful);
                side = -side;
            }
        }
        via(at(length, 0.0f, -drop), with_pegs ? kCareful : kFast);
        advance(length, -drop);
        const float landing = with_pegs ? 1.5f : 2.2f;
        slab(0.0f, landing, width);
        via(at(landing), kCruise);
        advance(landing);
    }

    // A ramp up, back to a height the descents took: later track passes over older track.
    void climb()
    {
        const float length = random_.between(5.0f, 7.0f);
        const float rise = cm(length * std::min(sizes_.slope, kClimbSlope));
        via(at(0.0f), kCruise); // before the ramp slows it down
        ramp_up(length, rise, sizes_.track);
        advance(length, rise);
        via(at(0.0f), kCruise);
        slab(0.0f, 1.8f, sizes_.track);
        advance(1.8f);
        via(at(0.0f), kCareful);
    }

    // ---- The sections of runs ---------------------------------------------------------------------------------------

    // `length` metres of track rolled at the run's pace.
    void run_flat(float length, float width = kRunWidth)
    {
        slab(0.0f, length, width);
        advance(length);
        keep_rolling(length, 0.0f);
    }
    // The same up to an edge to jump off, at `most` or slower.
    void run_up_to_edge(float length, float most)
    {
        slab(0.0f, length, kRunWidth);
        advance(length);
        s_.speed = std::max(rolled(s_.speed, length, 0.0f, 1.0f), kLeaveSpeed);
        s_.pace = std::min(rolled(s_.pace, length, 0.0f, kCarefulPush), most);
        jump_at(at(-0.25f));
    }
    void run_down(float length, float slope)
    {
        const float drop = cm(length * slope);
        const float fastest = s_.speed;
        ramp_down(0.0f, length, drop, kRunWidth);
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
    // The far side of a gap `across`, `down` lower: long enough to land on at any speed, leaving the edge at `rise` for
    // each metre along.
    void land(float across, float down, float rise = 0.0f, float width = kRunWidth)
    {
        advance(across, -down);
        const float up = kJumpRise + (s_.speed * rise);
        const float seconds = air_time(up, down);
        float length = std::max((s_.speed * seconds) - across + 1.5f, 5.0f);
        if (random_.below(3) != 0) {
            // A peg to steer round, once a careful player has landed and had time to see it.
            const float along = cm(std::max((s_.pace * seconds) - across, 0.0f) + 5.0f);
            const float side = random_.sign();
            peg(along, side * kPegOffset);
            via(at(along, -side * 0.6f), std::min(s_.pace, kJumpPace)); // slower, the driver would brake in the air
            length = std::max(length, along + 2.5f);
        }
        s_.pace = std::min(s_.pace, kJumpPace);
        run_flat(cm(length), width);
    }

    // The end of a run: a wide pad with walls to roll against, left by the side `side` points to.
    void settle(float side)
    {
        begin(SectionKind::Corner);
        constexpr float kWidth = 5.0f;
        constexpr float kWall = 1.0f; // the tallest a rail may be
        constexpr float kTurn = 2.2f; // m/s, and m from the far edge
        const float length = random_.between(7.0f, 10.0f);
        slab(0.0f, length, kWidth);
        wall(at(length - 0.06f), kWidth, true, kWall);
        wall(at(length * 0.5f, -side * ((kWidth * 0.5f) - 0.06f)), length - 0.3f, false, kWall);
        const float peg_side = random_.sign();
        peg(2.5f, peg_side * kPegOffset);
        thrower(2.5f, peg_side * kPegOffset);
        via(at(2.5f, -peg_side * 0.6f), std::min(s_.pace, 5.0f));
        via(at(length - kTurn - 1.2f), kCareful);
        via(at(length - kTurn), kTurn);
        s_.cursor = at(length - kTurn, side * kWidth * 0.5f);
        s_.heading = turned(s_.heading, side);
        s_.speed = kLeaveSpeed;
        s_.pace = kTurn;
        via(at(0.0f), kTurn);
        // Room between the way in and the track behind the checkpoint.
        const float room = random_.between(1.0f, 7.0f);
        if (room > 3.5f) {
            const float half = cm(room * 0.5f);
            peg(half, peg_side * kPegOffset);
            thrower(half, peg_side * kPegOffset);
            via(at(half, -peg_side * 0.6f), kCareful);
        }
        run_flat(room);
    }

    // A peg's place on a pad that otherwise throws nothing: what a marble it knocks up could reach.
    void thrower(float along, float side)
    {
        const glm::vec3 half = extents(1.0f, 0.0f, 1.0f) * 0.5f; // the marble's middle, touching it
        const glm::vec3 place = at(along, side);
        add_space({.low = place - half - glm::vec3{0.0f, kThickness, 0.0f}, .high = place + half});
        s_.spaces.back().throws = true;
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

    // Lays one, falling by `slope` per metre, and returns its length.
    float stretch(Shape shape, float slope)
    {
        const float fastest = s_.speed;
        const float cap = shape == Shape::Walls ? kWallsPace : kShapePace;
        const float pace = std::min(s_.pace, cap);
        const auto down = [&](float along) { return cm(along * slope); };
        const auto piece = [&](float along, float length, float width, float side = 0.0f) {
            s_.speed = std::sqrt((fastest * fastest) + (kDownhill * down(along)));
            if (slope > 0.0f) {
                ramp_down(along, length, down(along + length) - down(along), width, side, -down(along));
            } else {
                slab(along, length, width, side);
            }
        };
        const auto pass = [&](float along, float side) {
            via(at(along, side, -down(along)), std::min(rolled(pace, along, down(along), kCarefulPush), cap));
        };
        float length = 0.0f;
        float aside = 0.0f;
        float turn = random_.sign();
        switch (shape) {
        case Shape::Pegs:
        case Shape::Gates: {
            const bool gates = shape == Shape::Gates;
            constexpr float kApart = 6.0f;
            constexpr float kFirst = 6.0f; // room to come down on, flying in off a slope, and to see them
            constexpr float kHalfGate = 1.1f;
            const std::uint32_t rows = 2 + random_.below(2);
            length = kFirst + (static_cast<float>(rows - 1) * kApart) + 2.0f;
            piece(0.0f, length, gates ? 3.8f : kRunWidth);
            for (std::uint32_t i = 0; i < rows; ++i) {
                const float along = kFirst + (static_cast<float>(i) * kApart);
                if (gates) {
                    peg(along, (turn * 0.5f) - kHalfGate, slope);
                    peg(along, (turn * 0.5f) + kHalfGate, slope);
                    pass(along, turn * 0.5f);
                } else {
                    peg(along, turn * kPegOffset, slope);
                    pass(along, -turn * 0.6f);
                }
                turn = -turn;
            }
            break;
        }
        case Shape::Lanes: {
            constexpr float kLane = 1.5f;
            constexpr float kBetween = 1.0f;
            constexpr float kLanesWidth = (2.0f * kLane) + kBetween;
            constexpr float kLanesSide = (kLane + kBetween) * 0.5f;
            constexpr float kLead = 5.5f;
            const float lanes = std::round(random_.between(4.0f, 7.0f));
            length = kLead + lanes + 2.5f;
            if (slope == 0.0f && random_.below(2) == 0) {
                piece(0.0f, length, kLanesWidth);
                block(kLead + (lanes * 0.5f), 0.0f, kBetween, kBlockHeight, lanes);
            } else {
                piece(0.0f, kLead, kLanesWidth);
                piece(kLead, lanes, kLane, -kLanesSide);
                piece(kLead, lanes, kLane, kLanesSide);
                piece(kLead + lanes, 2.5f, kLanesWidth);
            }
            pass(kLead, turn * 1.15f);
            pass(kLead + lanes, turn * 1.15f);
            break;
        }
        case Shape::Notches: {
            constexpr float kWhole = 3.6f;
            constexpr float kLeft = 2.1f; // beside a notch
            constexpr float kNotch = 2.5f;
            constexpr float kBetween = 4.5f;
            const std::uint32_t notches = 2 + random_.below(2);
            piece(0.0f, 6.0f, kWhole);
            length = 6.0f;
            for (std::uint32_t i = 0; i < notches; ++i) {
                piece(length, kNotch, kLeft, turn * (kWhole - kLeft) * 0.5f);
                pass(length, turn * 0.6f);
                pass(length + kNotch, turn * 0.6f);
                const float whole = i + 1 < notches ? kBetween : 2.0f;
                piece(length + kNotch, whole, kWhole);
                length += kNotch + whole;
                turn = -turn;
            }
            break;
        }
        case Shape::Offset: {
            constexpr float kPlate = 5.0f;
            constexpr float kAside = 1.3f;
            const std::uint32_t plates = 3 + random_.below(2);
            for (std::uint32_t i = 0; i < plates; ++i) {
                piece(length, kPlate, kRunWidth, aside);
                length += kPlate;
                if (i + 1 < plates) {
                    pass(length, aside + (turn * kAside * 0.5f));
                    aside = cm(aside + (turn * kAside));
                    turn = random_.sign();
                }
            }
            break;
        }
        case Shape::Narrow: {
            const float narrow = std::round(random_.between(5.0f, 8.0f));
            piece(0.0f, 3.0f, kRunWidth);
            piece(3.0f, narrow, 1.3f);
            piece(3.0f + narrow, 2.0f, kRunWidth);
            pass(3.0f, 0.0f);
            pass(3.0f + narrow, 0.0f);
            length = narrow + 5.0f;
            break;
        }
        case Shape::Walls: {
            constexpr float kWide = 3.8f;
            constexpr float kOpen = 1.7f;
            constexpr float kApart = 6.0f;
            constexpr float kFirst = 6.0f;
            const std::uint32_t rows = 3 + random_.below(2);
            length = kFirst + (static_cast<float>(rows - 1) * kApart) + 3.0f;
            piece(0.0f, length, kWide);
            for (std::uint32_t i = 0; i < rows; ++i) {
                const float along = kFirst + (static_cast<float>(i) * kApart);
                block(along, -turn * kOpen * 0.5f, kWide - kOpen, 1.2f, kBlockDepth);
                pass(along - 0.6f, turn * (kWide - kOpen) * 0.5f);
                pass(along + 0.6f, turn * (kWide - kOpen) * 0.5f);
                turn = -turn;
            }
            break;
        }
        case Shape::Break: {
            constexpr float kBefore = 7.5f; // it may have flown onto the slope
            constexpr float kSeconds = 2.0f * kJumpRise / 9.81f; // in the air, seen from the slope
            piece(0.0f, kBefore, kRunWidth);
            s_.pace = std::min(rolled(s_.pace, kBefore, down(kBefore), kCarefulPush), kJumpPace);
            const float across = cm(s_.pace * kSeconds * random_.between(0.58f, 0.74f));
            jump_at(at(kBefore - 0.25f, 0.0f, -down(kBefore - 0.25f)));
            const float landing = cm(std::max((s_.speed * kSeconds) - across + 1.5f, 5.0f));
            piece(kBefore + across, landing, kRunWidth);
            length = cm(kBefore + across + landing);
            advance(length, -down(length));
            s_.speed = std::max(rolled(fastest, length, down(length), 1.0f), kLeaveSpeed);
            s_.pace = rolled(s_.pace, landing, down(landing), kCarefulPush);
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

    // 18 m down or more, in stretches of different shapes, some with a flat step between them to fly off.
    void long_descent()
    {
        std::vector<Shape> left{Shape::Pegs, Shape::Gates, Shape::Lanes, Shape::Notches, Shape::Offset, Shape::Narrow};
        const float slope = static_cast<float>(28U + random_.below(9)) / 100.0f;
        bool broken = false;
        for (float length = 0.0f; length < descent_;) {
            if (length > 0.0f && !broken && random_.below(3) == 0) {
                // Only where it rolls down the slope already: it may fly in onto the first stretch and past the edge.
                broken = true;
                length += stretch(Shape::Break, slope);
                continue;
            }
            if (length > 0.0f && random_.below(3) == 0) {
                run_flat(random_.between(3.0f, 4.0f));
            }
            length += stretch(take(left), slope);
        }
        run_flat(4.5f); // it bounces where the slope ends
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
        std::vector<Shape> left{Shape::Pegs, Shape::Gates, Shape::Lanes, Shape::Notches, Shape::Offset, Shape::Narrow};
        const std::uint32_t count = 1 + random_.below(2);
        for (std::uint32_t i = 0; i < count; ++i) {
            stretch(take(left), 0.0f);
        }
    }

    // Smooth hills, one after another: a fast marble leaves their tops.
    void hills()
    {
        const std::uint32_t count = 1 + random_.below(3);
        s_.pace = std::min(s_.pace, kPadsPace);
        run_flat(1.5f);
        for (std::uint32_t i = 0; i < count; ++i) {
            const float length = std::round(random_.between(7.0f, 11.0f));
            const float rise = cm(length * random_.between(0.09f, 0.13f));
            const Hill hill{.position = at(0.0f), .width = kRunWidth, .length = length, .rise = rise, .direction = s_.heading};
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
            via(at(length * 0.5f, 0.0f, rise), rolled(pace, length * 0.5f, -rise, kCarefulPush));
            advance(length);
            keep_rolling(length, 0.0f);
            s_.pace = std::min(s_.pace, kPadsPace);
            if (i + 1 < count) {
                run_flat(1.0f);
            }
        }
        run_flat(2.0f);
    }

    // A bend from the cursor on, `angle` degrees to the right or, negative, to the left. The cursor is at its end after, still
    // in the old heading. `railed`: with a rail round its outside to lean on.
    void bend(float radius, float angle, float yaw, bool railed, float pace, float width = kRunWidth, Way way = Way::Both)
    {
        const Bend piece{.position = s_.cursor, .radius = radius, .angle = angle, .width = width, .yaw = yaw};
        s_.course.level.bends.push_back(piece);
        s_.course.bend_sections.push_back(s_.sections);
        s_.course.bend_legs.push_back(leg());
        glm::vec3 low = s_.cursor;
        glm::vec3 high = s_.cursor;
        const auto parts = static_cast<int>(std::ceil(std::abs(angle) / 15.0f));
        const float step = angle / static_cast<float>(parts);
        const float outside = std::copysign((width * 0.5f) - 0.06f, -angle);
        for (int i = 0; i < parts; ++i) {
            const float to = step * static_cast<float>(i + 1);
            for (const float side : {-0.5f, 0.5f}) {
                for (const float along : {to - step, to - (step * 0.5f), to}) {
                    const glm::vec3 edge = bend_place(piece, along, side * width).position;
                    low = glm::min(low, edge);
                    high = glm::max(high, edge);
                }
            }
            if (railed) {
                const BendPlace middle = bend_place(piece, to - (step * 0.5f), outside);
                const float length = cm(2.0f * (radius + (width * 0.5f)) * std::tan(glm::radians(std::abs(step) * 0.5f)));
                s_.course.level.rails.push_back({.position = mm(middle.position), .length = length, .height = 0.7f, .width = 0.12f,
                                                 .yaw = glm::radians(middle.yaw)});
            }
            via(mm(bend_place(piece, to).position), pace, way);
            if ((i + 1) % 3 == 0 || i + 1 == parts) { // not one box, which would fill the bend's inside
                add_space({.low = low - glm::vec3{0.0f, kThickness, 0.0f}, .high = high});
                low = glm::vec3{std::numeric_limits<float>::max()};
                high = glm::vec3{std::numeric_limits<float>::lowest()};
            }
        }
        s_.cursor = mm(bend_place(piece, angle).position);
    }

    // Curved track: an S, a quarter turn or a C that sends the course back the way it came.
    void curve()
    {
        run_flat(3.0f);
        const float side = random_.sign();
        const float yaw = yaw_of(s_.heading);
        const std::uint32_t shape = random_.below(3);
        // A C is wider: the way back mustn't be a jump from the way there.
        const auto radius = static_cast<float>((shape == 1 ? 8U : 6U) + random_.below(3));
        const float pace = std::min(s_.pace, 0.85f * std::sqrt(kPushAcceleration * radius)); // what the push holds round it
        if (shape == 0) {
            const float angle = side * static_cast<float>(45U + (5U * random_.below(4)));
            bend(radius, angle, yaw, false, pace);
            bend(radius, -angle, yaw - angle, false, pace);
        } else {
            const std::uint32_t quarters = shape == 1 ? 2 : 1;
            bend(radius, side * 90.0f * static_cast<float>(quarters), yaw, true, pace);
            for (std::uint32_t i = 0; i < quarters; ++i) {
                s_.heading = turned(s_.heading, side);
            }
            s_.speed = kLeaveSpeed;
        }
        s_.cursor = {cm(s_.cursor.x), s_.cursor.y, cm(s_.cursor.z)};
        s_.pace = pace;
        run_flat(3.0f);
    }

    // A bend of whole quarter turns, and the course's heading with it.
    void quarters(float radius, std::uint32_t count, float side, float pace, Way way = Way::Both)
    {
        bend(radius, side * 90.0f * static_cast<float>(count), yaw_of(s_.heading), true, pace, kRunWidth, way);
        for (std::uint32_t i = 0; i < count; ++i) {
            s_.heading = turned(s_.heading, side);
        }
        s_.cursor = {cm(s_.cursor.x), s_.cursor.y, cm(s_.cursor.z)};
        s_.speed = kLeaveSpeed;
    }
    // What the push holds round a bend, with some to spare.
    [[nodiscard]] static float bend_pace(float radius) noexcept { return 0.85f * std::sqrt(kPushAcceleration * radius); }

    // Up and a little down again, each crest higher than the last: speed is what gets it up.
    void rolling_climb()
    {
        const std::uint32_t crests = 2 + random_.below(2);
        run_flat(2.0f);
        for (std::uint32_t i = 0; i < crests; ++i) {
            const float length = std::round(random_.between(4.0f, 6.0f));
            const float rise = cm(length * random_.between(0.2f, 0.28f));
            ramp_up(length, rise, kRunWidth);
            advance(length, rise);
            s_.pace = rolled(s_.pace, length, -rise, 1.0f);
            via(at(0.0f), s_.pace);
            run_flat(2.5f, random_.between(2.0f, 3.0f));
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
        quarters(radius, 2, side, s_.pace);
        for (Space& space : std::span{s_.spaces}.subspan(first)) {
            space.below_spiral = true;
        }
        const float length = std::round(random_.between(8.0f, 10.0f));
        const float rise = cm(random_.between(2.4f, 3.0f));
        ramp_up(length, rise, kRunWidth);
        advance(length, rise);
        s_.pace = rolled(s_.pace, length, -rise, 1.0f);
        via(at(0.0f), s_.pace);
        run_flat(1.0f);
        s_.pace = std::min(s_.pace, bend_pace(radius));
        quarters(radius, 1, side, s_.pace);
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
        const float pace = std::min(rolled(s_.pace, kBefore, 0.0f, kCarefulPush), kPadsPace);
        const float fastest = s_.speed;
        advance(kBefore);

        // Straight on: shorter, so it must be the harder way (user, 2026-12-28).
        const float bold = -side * kLane;
        const float slow = std::min(pace, kPlankRunPace);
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
        on(6.0f, 0.9f, slow); // narrower than the marble
        const float jumping = rolled(slow, 3.4f, 0.0f, kCarefulPush);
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
        quarters(kRadius, 1, side, round_pace, Way::Safe);
        quarters(kRadius, 1, -side, round_pace, Way::Safe);
        ramp_down(0.0f, down, kBigDrop, kRunWidth);
        advance(down, -kBigDrop);
        via(at(0.0f), round_pace, Way::Safe);
        quarters(kRadius, 1, -side, round_pace, Way::Safe);
        quarters(kRadius, 1, side, round_pace, Way::Safe);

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
        if (difficulty_ == kRunsDifficulty) {
            slab(0.0f, 5.0f, kRunWidth);
            advance(5.0f);
            s_.pace = kCareful;
        }
    }

    // A gap wider than a jump with a deck sliding from side to side in it (level 4's): jump onto it and off again.
    void shuttle_hop()
    {
        constexpr float kBefore = 5.0f;
        constexpr float kGap = 6.5f;
        constexpr float kDeck = 2.4f; // along the course
        constexpr float kAside = 1.8f;
        constexpr float kAfter = 5.0f;
        const float side = random_.sign();
        slab(0.0f, kBefore, kRunWidth);
        const glm::vec3 size = extents(2.6f, kThickness, kDeck);
        const std::size_t deck = add_mover(at(kBefore + (kGap * 0.5f), -side * kAside), size, 2.0f * kAside * side * side_axis(), 0.4f, 2.4f);
        via(at(1.5f), kCareful, Way::Both, true, Wait::Cross, deck);
        advance(kBefore);
        s_.pace = kTimingPace;
        jump_at(at(-0.25f));
        jump_at(at(((kGap + kDeck) * 0.5f) - 0.3f));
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
        slab(0.0f, kBefore, kRunWidth);
        slab(kBefore, kLane, 2.4f);
        slab(kBefore + ((kLane - 1.2f) * 0.5f), 1.2f, 1.2f, side * kPost);
        std::vector<Spinner>& spinners = s_.course.level.spinners;
        spinners.push_back({.position = at(kBefore + (kLane * 0.5f), side * kPost),
                            .length = 3.0f,
                            .width = 0.3f,
                            .height = 0.3f,
                            .speed = static_cast<float>(90U + (10U * random_.below(4))),
                            .clockwise = side < 0.0f,
                            .angle = static_cast<float>(random_.below(360)),
                            .arms = 2});
        via(at(1.5f), kCareful, Way::Both, true, Wait::Cross, spinners.size() - 1);
        s_.pace = kTimingPace;
        jump_at(at(kBefore + (kLane * 0.5f) - 1.5f));
        advance(kBefore + kLane);
        via(at(0.0f), s_.pace);
        run_flat(3.0f);
    }

    // Planks narrower than the marble, taken at speed: straight on, downhill, and stepping aside between two.
    void plank_run()
    {
        constexpr float kPlank = 0.9f;
        run_flat(3.0f);
        s_.pace = std::min(s_.pace, kPlankRunPace);
        const std::uint32_t planks = 2 + random_.below(2);
        for (std::uint32_t i = 0; i < planks; ++i) {
            const float length = std::round(random_.between(4.0f, 7.0f));
            const float drop = random_.below(2) == 0 ? cm(length * 0.12f) : 0.0f;
            const float fastest = s_.speed;
            if (drop > 0.0f) {
                ramp_down(0.0f, length, drop, kPlank);
            } else {
                slab(0.0f, length, kPlank);
            }
            s_.speed = fastest;
            via(at(0.0f), s_.pace);
            advance(length, -drop);
            keep_rolling(length, drop);
            s_.pace = std::min(s_.pace, kPlankRunPace);
            const float aside = i + 1 < planks ? cm(random_.sign() * random_.between(0.4f, 0.8f)) : 0.0f;
            constexpr float kPad = 3.5f;
            slab(0.0f, kPad, 2.6f, aside * 0.5f);
            advance(kPad, 0.0f, aside);
        }
        via(at(0.0f), s_.pace);
        run_flat(2.0f);
    }

    // An S little wider than the marble.
    void narrow_s()
    {
        constexpr float kWidth = 1.4f;
        run_flat(5.0f);
        const float angle = random_.sign() * static_cast<float>(30U + (5U * random_.below(4)));
        const float yaw = yaw_of(s_.heading);
        const auto radius = static_cast<float>(7U + random_.below(3));
        const float pace = std::min(s_.pace, kPlankRunPace);
        bend(radius, angle, yaw, false, pace, kWidth);
        bend(radius, -angle, yaw - angle, false, pace, kWidth);
        s_.cursor = {cm(s_.cursor.x), s_.cursor.y, cm(s_.cursor.z)};
        s_.pace = pace;
        run_flat(3.0f);
    }

    // Rows of pegs right across, each with one way through, a place further aside each time.
    void peg_field()
    {
        constexpr std::uint32_t kPlaces = 4;
        constexpr float kPlace = 1.1f; // from one to the next: too narrow to pass between
        constexpr float kFirst = 6.0f;
        constexpr float kApart = 5.0f;
        const auto side_of = [](std::uint32_t place) { return (static_cast<float>(place) - (static_cast<float>(kPlaces - 1) * 0.5f)) * kPlace; };
        const std::uint32_t rows = 3 + random_.below(2);
        const float length = kFirst + (static_cast<float>(rows - 1) * kApart) + 3.0f;
        slab(0.0f, length, 4.4f);
        s_.pace = std::min(s_.pace, kPegFieldPace);
        std::uint32_t open = 1 + random_.below(2);
        for (std::uint32_t row = 0; row < rows; ++row) {
            const float along = kFirst + (static_cast<float>(row) * kApart);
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
        constexpr float kApart = 6.0f;
        constexpr float kStepOut = 0.03f;
        const float bank = glm::radians(20.0f);
        const float high = cm(kPlank * std::sin(bank)); // its rims, level with the track before it
        const float half = kPlank * std::cos(bank) * 0.5f;
        const std::uint32_t count = 2 + random_.below(2);
        const float length = 4.0f + (static_cast<float>(count - 1) * kApart) + 3.0f;
        run_flat(2.0f);
        s_.pace = std::min(s_.pace, kShapePace);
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
            const float along = 4.0f + (static_cast<float>(i) * kApart);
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
        const float before = std::round(random_.between(8.0f, 11.0f));
        stave(before, -kWalls, kWalls);
        if (hole) {
            const float side = random_.sign();
            const auto on_wall = [&](float ahead, float aside) {
                const float up = kRadius - std::sqrt((kRadius * kRadius) - (aside * aside));
                via(at(ahead, side * aside, up - (ahead * slope)), s_.pace);
            };
            on_wall(before * 0.25f, 0.0f);
            advance(before, -cm(before * slope));
            s_.pace = rolled(s_.pace, before, cm(before * slope), kCarefulPush);
            on_wall(-1.5f, 2.1f);
            stave(kHole, -kWalls, -kNoFloor);
            stave(kHole, kNoFloor, kWalls);
            on_wall(kHole * 0.5f, 2.0f);
            on_wall(kHole + 0.5f, 2.0f);
            advance(kHole, -cm(kHole * slope));
            s_.speed = std::max(rolled(s_.speed, before + kHole, cm((before + kHole) * slope), 1.0f), kLeaveSpeed);
            s_.pace = rolled(s_.pace, kHole, cm(kHole * slope), kCarefulPush);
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
        run_down(12.0f, 0.26f);
        run_flat(4.0f); // so it rolls again when it gets to the ramp
        push_ = kCarefulPush;
        ramp_up(kLength, kRise, kRunWidth);
        advance(kLength, kRise);
        s_.pace = rolled(std::min(s_.pace, kKickerPace), kLength, -kRise, kCarefulPush);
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
            most = s_.pace * air_time((s_.pace * kSlope) + kJumpRise, down) * 0.82f;
            if (most > least + 0.3f) {
                break;
            }
        }
        const float widest = cm(std::max(least, most));
        land(random_.between(cm(std::clamp(most * 0.92f, least, widest)), widest), cm(down), kSlope);
    }

    void hole()
    {
        run_up_to_edge(5.0f, kJumpPace);
        constexpr float kDown = 0.3f;
        land(cm(s_.pace * air_time(kJumpRise, kDown) * random_.between(0.6f, 0.76f)), kDown);
    }

    void hurdles()
    {
        constexpr float kHeight = 0.3f;
        run_flat(4.0f);
        s_.pace = std::min(s_.pace, kJumpPace);
        const float before = cm((s_.pace * 0.32f) + 0.2f); // so it is highest over the beam
        const float apart = cm((s_.pace * 0.64f) + random_.between(2.0f, 3.5f));
        const std::uint32_t count = 2 + random_.below(2);
        const float length = cm(before + 0.5f + (static_cast<float>(count - 1) * apart) + before + 1.5f);
        slab(0.0f, length, kRunWidth);
        for (std::uint32_t i = 0; i < count; ++i) {
            const float along = cm(before + 0.5f + (static_cast<float>(i) * apart));
            block(along, 0.0f, kRunWidth, kHeight, kHeight);
            jump_at(at(along - before));
        }
        advance(length);
        via(at(0.0f), s_.pace);
    }

    // Small platforms with gaps between them, one jump each.
    void pads()
    {
        run_up_to_edge(4.0f, kPadsPace);
        const float jump = s_.pace * 0.64f;
        const std::uint32_t count = 2 + random_.below(2);
        for (std::uint32_t i = 0; i < count; ++i) {
            advance(cm(jump * random_.between(0.55f, 0.68f)));
            const float pad = random_.between(3.4f, 4.2f);
            const float aside = random_.sign() * random_.between(0.0f, 0.8f);
            advance(0.0f, 0.0f, aside);
            slab(0.0f, pad, random_.between(2.2f, 3.0f));
            via(at(0.8f), s_.pace);
            advance(pad);
            jump_at(at(-0.25f));
        }
        land(cm(jump * 0.6f), 0.0f);
    }

    void bridge()
    {
        const float length = random_.between(4.0f, 7.0f);
        slab(0.0f, length, sizes_.bridge);
        via(at(0.0f), kCareful);
        via(at(length), kCareful);
        advance(length);
    }

    // A single plank, narrower than the marble. A flat straight one can be crawled, so from difficulty 2 on it may run
    // downhill, and from 3 on step aside: along, across and along again, with a small pad at each turn.
    void plank()
    {
        constexpr float kEnd = 1.2f; // the ordinary track before and after
        const float width = sizes_.plank;
        slab(0.0f, kEnd, sizes_.track);
        via(at(kEnd - 0.4f), kPlankSpeed);
        advance(kEnd);
        const std::uint32_t shape = random_.below(difficulty_ >= 3 ? 3 : difficulty_);
        if (shape == 0) {
            const float length = random_.between(4.0f, 6.0f);
            slab(0.0f, length, width);
            advance(length);
        } else if (shape == 1) {
            const float length = random_.between(4.5f, 6.0f);
            const float drop = cm(length * sizes_.slope * 0.5f);
            ramp_down(0.0f, length, drop, width);
            advance(length, -drop);
        } else {
            constexpr float kPad = 1.2f;
            const float side = random_.sign();
            const float along = random_.between(2.4f, 3.4f);
            const float across = random_.between(2.0f, 3.0f); // between the pads
            slab(0.0f, along, width);
            slab(along, kPad, kPad);
            via(at(along + (kPad * 0.5f)), kDropSpeed);
            slab(along + ((kPad - width) * 0.5f), width, across, side * (kPad + across) * 0.5f);
            advance(along, 0.0f, side * (kPad + across));
            slab(0.0f, kPad, kPad);
            via(at(kPad * 0.5f), kDropSpeed);
            slab(kPad, along, width);
            advance(kPad + along);
        }
        via(at(0.0f), kPlankSpeed);
        slab(0.0f, kEnd, sizes_.track);
        advance(kEnd);
        via(at(0.0f), kCareful);
    }

    void gate()
    {
        const float width = cm(sizes_.track + 1.0f);
        const std::uint32_t gates = difficulty_ >= 3 ? 2 : 1;
        const float spacing = cm(sizes_.obstacle_step + 0.3f);
        const float length = cm(2.4f + (static_cast<float>(gates - 1) * spacing) + 1.5f);
        slab(0.0f, length, width);
        // Off the middle, so a straight line doesn't pass; both walls stay thick enough to see.
        const float most = cm((width * 0.5f) - (sizes_.gate * 0.5f) - 0.3f);
        float side = random_.sign();
        for (std::uint32_t i = 0; i < gates; ++i) {
            const float along = cm(2.4f + (static_cast<float>(i) * spacing));
            const float offset = cm(side * random_.between(most * 0.6f, most));
            const float left_wall = cm(offset - (sizes_.gate * 0.5f) + (width * 0.5f));
            const float right_wall = cm((width * 0.5f) - offset - (sizes_.gate * 0.5f));
            block(along, (left_wall - width) * 0.5f, left_wall, kBlockHeight, kBlockDepth);
            block(along, (width - right_wall) * 0.5f, right_wall, kBlockHeight, kBlockDepth);
            via(at(along - 0.8f, offset), kCareful);
            via(at(along + 0.5f, offset), kCareful);
            side = -side;
        }
        advance(length);
        via(at(0.0f), kCareful);
    }

    void slalom()
    {
        const float width = cm(sizes_.track + 0.8f);
        const float lane = cm(sizes_.gate + 0.15f);
        const std::uint32_t rows = difficulty_ >= 3 ? 3 : 2;
        const float length = cm(2.0f + (static_cast<float>(rows - 1) * sizes_.obstacle_step) + 1.8f);
        slab(0.0f, length, width);
        float side = random_.sign(); // the open side
        for (std::uint32_t i = 0; i < rows; ++i) {
            const float along = cm(2.0f + (static_cast<float>(i) * sizes_.obstacle_step));
            block(along, -side * lane * 0.5f, width - lane, kBlockHeight, kBlockDepth);
            const float open = side * (width - lane) * 0.5f;
            via(at(along - 0.5f, open), kCareful);
            via(at(along + 0.5f, open), kCareful);
            side = -side;
        }
        advance(length);
        via(at(0.0f), kCareful);
    }

    void pegs()
    {
        const float step = cm(sizes_.obstacle_step - 0.6f);
        const std::uint32_t count = 3 + random_.below(2);
        const float length = cm(1.8f + (static_cast<float>(count - 1) * step) + 1.4f);
        slab(0.0f, length, 3.2f);
        float side = random_.sign();
        for (std::uint32_t i = 0; i < count; ++i) {
            const float along = cm(1.8f + (static_cast<float>(i) * step));
            s_.course.level.pegs.push_back({.position = at(along, side * kPegOffset)});
            via(at(along, -side * 0.4f), kCareful);
            side = -side;
        }
        advance(length);
        via(at(0.0f), kCareful);
    }

    void gap()
    {
        const float across = random_.between(sizes_.gap * 0.8f, sizes_.gap);
        const float fall_seconds = std::sqrt(2.0f * kGapDrop / 9.81f);
        const float needed = across / fall_seconds;
        // Reachable from a standstill on the pad itself, so stopping before the jump never strands the marble.
        const float length = cm(run_up(needed * 1.12f) + 0.8f);
        slab(0.0f, length, sizes_.track);
        via(at(length - 0.1f), std::min((needed * 1.15f) + 0.4f, kFast));
        advance(length + across, -kGapDrop);
        // Long enough to land on at any speed.
        const float landing = cm((kPushTopSpeed * fall_seconds) - across + 1.8f);
        slab(0.0f, landing, sizes_.track + 0.4f);
        via(at(1.0f), kFast);
        via(at(landing), kCareful);
        advance(landing);
    }

    void bump()
    {
        const float width = cm((sizes_.track + sizes_.bridge) * 0.5f);
        slab(0.0f, 6.0f, width);
        block(2.0f, 0.0f, width, 0.18f, 0.3f);
        block(4.0f, 0.0f, width, 0.18f, 0.3f);
        via(at(0.0f), kCruise);
        advance(6.0f);
        via(at(0.0f), kCruise);
    }

    // A deck with a hole. Through it, a narrow path below leads straight aside to the meeting pad; past it, the track goes
    // on ahead, aside and back down to the same pad.
    void fork()
    {
        const float side = random_.sign();
        const float ledge = std::max(sizes_.bridge, 1.2f);
        constexpr float kHole = 2.0f;  // across
        constexpr float kHoleLength = 2.8f;
        constexpr float kLip = 0.45f; // the deck's far edge beside the hole
        constexpr float kBefore = 1.6f;
        constexpr float kAfter = 1.4f;
        const float width = cm(ledge + kHole + kLip);
        const float ledge_middle = -side * (width - ledge) * 0.5f;
        const float hole_middle = side * ((width * 0.5f) - kLip - (kHole * 0.5f));
        const float hole_along = kBefore + (kHoleLength * 0.5f);
        slab(0.0f, kBefore, width);
        slab(kBefore, kHoleLength, ledge, ledge_middle);
        slab(kBefore, kHoleLength, kLip, side * (width - kLip) * 0.5f);
        slab(kBefore + kHoleLength, kAfter, width);

        // Below: a landing pad under the hole, then the narrow path to the meeting pad.
        const float pad = std::max(sizes_.corner, 2.4f);
        const float meeting = cm((width * 0.5f) + random_.between(5.5f, 7.0f)); // its middle, to the side
        const float landing_edge = (width * 0.5f) + 0.6f;                       // the landing pad's far edge, to the side
        const float landing_width = cm(landing_edge - (side * hole_middle) + (kHole * 0.5f) + 0.2f);
        slab(hole_along - (kHoleLength * 0.5f) - 0.2f, kHoleLength + 0.6f, landing_width,
             side * (landing_edge - (landing_width * 0.5f)), -kForkDrop);
        const float path = cm(meeting - (pad * 0.5f) - landing_edge);
        const float path_width = std::max(sizes_.bridge, 1.0f);
        slab(hole_along - (path_width * 0.5f), path_width, path, side * (landing_edge + (path * 0.5f)), -kForkDrop);
        slab(hole_along - (pad * 0.5f), pad, pad, side * meeting, -kForkDrop);
        // Rolling slowly over the hole's edge; the deck hides the marble for a moment as it lands.
        via(at(kBefore - 0.8f, hole_middle), kDropSpeed, Way::Bold);
        via(at(hole_along, hole_middle), kDropSpeed, Way::Bold);
        via(at(hole_along, hole_middle, -kForkDrop), kDropSpeed, Way::Bold, false);
        via(at(hole_along, side * landing_edge, -kForkDrop), kCorner, Way::Bold, false);
        via(at(hole_along, side * (meeting - (pad * 0.5f)), -kForkDrop), kCorner, Way::Bold);

        // Above: past the hole, a corner, a ramp aside, a corner, and a ramp back down to the meeting pad.
        const float turn = kBefore + kHoleLength + kAfter; // the first corner's near edge
        const float back_length = cm(turn - hole_along - (pad * 0.5f) + random_.between(1.4f, 2.2f));
        const float corners = hole_along + (pad * 0.5f) + back_length; // the corners' near edges
        const float link = corners - turn;                            // the straight before the first one
        const float aside = cm(meeting - pad);                         // between the corners
        const float drop_aside = cm(kForkDrop * aside / (aside + back_length));
        const float drop_back = kForkDrop - drop_aside;
        if (link > 0.2f) {
            slab(turn, link, sizes_.bridge);
        }
        slab(corners, pad, pad);
        via(at(kBefore - 0.4f, ledge_middle), kCareful, Way::Safe);
        via(at(kBefore + kHoleLength + 0.4f, ledge_middle), kCareful, Way::Safe);
        via(at(turn), kCorner, Way::Safe);
        via(at(corners + (pad * 0.5f)), kCorner, Way::Safe);
        const glm::vec3 entry = s_.cursor;
        const Direction heading = s_.heading;
        // The ramp aside, laid from the first corner's side.
        s_.cursor = at(corners + (pad * 0.5f), side * pad * 0.5f);
        s_.heading = turned(heading, side);
        s_.speed = kLeaveSpeed;
        const float ramp_width = std::min(sizes_.track, pad);
        ramp_down(0.0f, aside, drop_aside, ramp_width);
        via(at(aside, 0.0f, -drop_aside), kCorner, Way::Safe);
        slab(aside, pad, pad, 0.0f, -drop_aside);
        via(at(aside + (pad * 0.5f), 0.0f, -drop_aside), kCorner, Way::Safe);
        // And back.
        s_.cursor = at(aside + (pad * 0.5f), side * pad * 0.5f, -drop_aside);
        s_.heading = turned(s_.heading, side);
        s_.speed = kLeaveSpeed;
        ramp_down(0.0f, back_length, drop_back, ramp_width);
        via(at(back_length, 0.0f, -drop_back), kCorner, Way::Safe);
        // On from the meeting pad, away from the hole.
        s_.speed = kLeaveSpeed;
        s_.cursor = entry;
        s_.heading = heading;
        s_.cursor = at(hole_along, side * meeting, -kForkDrop);
        s_.heading = turned(heading, side);
        via(at(0.0f), kCorner);
        advance(pad * 0.5f);
        via(at(0.0f), kCareful);
    }

    // A shuttle in a gap, sliding aside and back: in line for a moment, then gone.
    void shuttle()
    {
        const float across = random_.between(2.2f, 2.8f);
        const float travel = random_.sign() * random_.between(3.0f, 4.0f);
        constexpr float kBefore = 1.8f;
        slab(0.0f, kBefore, sizes_.track);
        const glm::vec3 size = extents(sizes_.shuttle_width, kThickness, across - 0.1f);
        const std::size_t index = add_mover(at(kBefore + (across * 0.5f)), size, travel * side_axis(), sizes_.shuttle_dwell,
                                            sizes_.shuttle_leg);
        slab(kBefore + across, 1.8f, sizes_.track);
        via(at(kBefore - 0.75f), kCareful, Way::Both, true, Wait::Cross, index);
        via(at(kBefore + across + 0.7f), kCruise);
        advance(kBefore + across + 1.8f);
        via(at(0.0f), kCareful);
    }

    // A platform to ride, sideways by `side` or up by `up`.
    void ride(float side, float up)
    {
        constexpr float kBefore = 1.8f;
        const float deck = std::max(sizes_.shuttle_width, 2.2f);
        slab(0.0f, kBefore, sizes_.track);
        const glm::vec3 size = extents(deck, kThickness, deck - 0.1f);
        const std::size_t index = add_mover(at(kBefore + (deck * 0.5f)), size, mm((side * side_axis()) + glm::vec3{0.0f, up, 0.0f}),
                                            sizes_.ride_dwell, sizes_.ride_leg);
        slab(kBefore + deck, 1.8f, sizes_.track, side, up);
        via(at(kBefore - 0.75f), kCareful, Way::Both, true, Wait::Board, index);
        via(at(kBefore + (deck * 0.5f)), kCareful, Way::Both, true, Wait::Leave, index);
        advance(kBefore + deck + 1.8f, up, side);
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
                                         .camera = mm(middle + (glm::vec3{0.35f, 1.25f, 1.05f} * reach)),
                                         .target = mm(middle),
                                         .marble = s_.course.level.start});
    }

    Random random_;
    std::uint8_t difficulty_;
    Sizes sizes_;
    std::size_t dropped_;
    std::uint32_t sections_ = 0; // in the whole course, the finish included
    State s_;
    SectionKind section_ = SectionKind::Start;
    float descent_ = 18.0f; // m, how long the next long descent is at least
    float push_ = kCarefulPush; // of the full push, by a careful player here
};

} // namespace

std::uint32_t most_skipped(std::uint32_t section, std::uint32_t sections) noexcept
{
    // The last quarter is always played: no fall skips into it.
    return section > sections - std::max(sections / 4U, 2U) ? 0U : sections / 6U;
}

GeneratedCourse generate_course(const CourseRecipe& recipe)
{
    const CourseRecipe valid{.difficulty = std::clamp<std::uint8_t>(recipe.difficulty, 1, kMaxCourseDifficulty),
                             .seed = recipe.seed};
    // A layout that ran into itself is dropped and the next one tried, with a section fewer after every kTries, so a
    // course always comes out of it.
    constexpr std::uint32_t kTries = 30;
    // Courses of a difficulty differ in length: from about half of its sections to all of them (user, 2026-12-28).
    const auto most = static_cast<std::uint32_t>(kContents[valid.difficulty - 1U].size());
    const std::uint32_t least = (most / 2U) + 1U;
    const std::uint32_t left_out = Random{hash32(valid.seed) ^ valid.difficulty}.below(most - least + 1U);
    std::uint32_t runs_dropped = 0;
    std::vector<RunSection> plan; // the same for every layout, so hard ones to fit aren't rarer
    if (valid.difficulty == kRunsDifficulty) {
        plan = plan_runs(plan_random(valid)).sections;
    }
    for (std::uint32_t layout = 0;; ++layout) {
        const std::uint32_t seed = hash32(valid.seed ^ (std::uint32_t{valid.difficulty} << 24U)) + (layout * 0x632be5abU);
        if (!plan.empty()) {
            std::optional<GeneratedCourse> course = Builder{valid, seed, 0, 1.0f}.build(plan);
            if (course && level_pieces(course->level) > kMaxLevelPieces) {
                course.reset();
            }
            if (!course && layout % kTries == kTries - 1 && plan.size() > 2) {
                plan.pop_back(); // no place for the last one
                ++runs_dropped;
            }
            if (!course) {
                continue;
            }
            course->level.name = course_name(valid);
            course->level.difficulty = valid.difficulty;
            course->layouts = layout + 1;
            course->dropped = runs_dropped;
            return std::move(*course);
        }
        // Once it is as short as it should get, it gets more room instead, and shorter still only if that doesn't help.
        const std::uint32_t drop = left_out + (layout / kTries);
        const std::uint32_t too_many = drop > most - least ? drop - (most - least) : 0U;
        const float room = 1.0f + (kMoreRoom * static_cast<float>(layout % kTries)) + (0.25f * static_cast<float>(too_many));
        if (std::optional<GeneratedCourse> course = Builder{valid, seed, drop - too_many + (too_many / 5U), room}.build()) {
            course->level.name = course_name(valid);
            course->level.difficulty = valid.difficulty;
            course->layouts = layout + 1;
            course->dropped = std::min(drop - too_many + (too_many / 5U), most - 1U) - left_out;
            return std::move(*course);
        }
    }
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
    constexpr std::array<std::string_view, 40> kNames{
        "start",  "corner", "checkpoint", "descent", "peg-descent", "climb",   "loop",   "bridge", "plank",   "gate",  "slalom",
        "pegs",   "gap",    "bump",       "fork",    "shuttle",     "ferry",   "lift",   "spinner",
        "long-descent", "halfpipe", "kicker", "hole", "hurdles", "pads", "weave", "hills", "chute", "curve",
        "shuttle-hop", "skipping-rope", "plank-run", "narrow-s", "walls", "peg-field",
        "rolling-climb", "spiral", "big-drop", "wide-fork", "finish"};
    return kNames[static_cast<std::size_t>(section)];
}

std::optional<CourseTheme> course_theme(const CourseRecipe& recipe, std::uint32_t version)
{
    Random random = plan_random(recipe);
    return recipe.difficulty == kRunsDifficulty ? std::optional{draw_theme(random, version)} : std::nullopt;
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
