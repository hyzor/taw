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
#include <numeric>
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
    std::uint32_t curve_pegs; // in ten curves, how many have one or two
    std::uint32_t curve_holes; // and how many have holes instead
    float hole_clear; // m, from the way through a board with holes to the nearest one
    float board;      // how wide such a board is
    float disk;       // a turning disk's radius
    float disk_speed; // degrees per second
    float bank_low; // degrees, how far a curve leans in and a twist to either side
    float bank_high;
    float deck; // a shuttle's length
    float shuttle_dwell; // how long it stays at each side
    float shuttle_leg;   // and how long it takes across
    float ride_dwell;    // the same for lifts and ferries
    float ride_leg;
    float sweep_dwell; // and for blocks that sweep a lane, and how long a wall is up or down
    float sweep_leg;
    float spinner_speed; // degrees per second
    std::uint32_t rope_speed; // a skipping rope's, at least
    std::uint32_t runs;
    std::uint32_t sections; // of a run, before the course's time adds or drops some
    float shortest; // s, for the test driver
    float longest;
    MarbleTuning marble{}; // how the marble handles
};
constexpr std::array<Sizes, kMaxCourseDifficulty> kSizes{{
    {.track = 3.6f, .slope_low = 0.16f, .slope_high = 0.20f, .pace = 4.5f, .gap = 0.61f, .push = 0.4f, .plank = 1.3f, .open = 2.1f,
     .narrow = 0.43f, .bend_low = 7.0f, .bend_high = 10.0f, .rows = 6.0f, .more_rows = 0, .peg_low = 0.6f,
     .peg_high = 0.6f, .curve_pegs = 4,
     .curve_holes = 0, .hole_clear = 0.80f, .board = 4.6f, .disk = 2.4f, .disk_speed = 35.0f,
     .bank_low = 12.0f, .bank_high = 20.0f, .deck = 3.2f, .shuttle_dwell = 0.6f, .shuttle_leg = 3.0f,
     .ride_dwell = 1.8f, .ride_leg = 2.6f,
     .sweep_dwell = 1.2f, .sweep_leg = 2.2f, .spinner_speed = 48.0f, .rope_speed = 60, .runs = 2, .sections = 2,
     .shortest = 30.0f, .longest = 40.0f},
    {.track = 3.3f, .slope_low = 0.22f, .slope_high = 0.28f, .pace = 5.5f, .gap = 0.79f, .push = 0.5f, .plank = 1.1f, .open = 1.9f,
     .narrow = 0.43f, .bend_low = 6.0f, .bend_high = 9.0f, .rows = 6.0f, .more_rows = 0, .peg_low = 0.6f,
     .peg_high = 0.6f, .curve_pegs = 6,
     .curve_holes = 1, .hole_clear = 0.68f, .board = 4.4f, .disk = 2.3f, .disk_speed = 55.0f,
     .bank_low = 15.0f, .bank_high = 25.0f, .deck = 2.8f, .shuttle_dwell = 0.5f, .shuttle_leg = 2.7f,
     .ride_dwell = 1.7f, .ride_leg = 2.5f,
     .sweep_dwell = 1.0f, .sweep_leg = 1.9f, .spinner_speed = 62.0f, .rope_speed = 75, .runs = 3, .sections = 1,
     .shortest = 35.0f, .longest = 45.0f},
    {.track = 3.0f, .slope_low = 0.28f, .slope_high = 0.36f, .pace = 6.5f, .gap = 1.0f, .push = 0.6f, .plank = 0.9f, .open = 1.7f,
     .narrow = 0.43f, .bend_low = 5.5f, .bend_high = 8.5f, .rows = 6.0f, .more_rows = 0, .peg_low = 0.5f,
     .peg_high = 0.6f, .curve_pegs = 7,
     .curve_holes = 2, .hole_clear = 0.52f, .board = 4.2f, .disk = 2.2f, .disk_speed = 80.0f,
     .bank_low = 20.0f, .bank_high = 30.0f, .deck = 2.4f, .shuttle_dwell = 0.4f, .shuttle_leg = 2.4f,
     .ride_dwell = 1.6f, .ride_leg = 2.4f,
     .sweep_dwell = 0.9f, .sweep_leg = 1.6f, .spinner_speed = 78.0f, .rope_speed = 90, .runs = 3, .sections = 2,
     .shortest = 45.0f, .longest = 60.0f},
    {.track = 2.1f, .slope_low = 0.36f, .slope_high = 0.46f, .pace = 8.2f, .gap = 1.0f, .push = 0.9f, .plank = 0.42f, .open = 1.4f,
     .narrow = 0.36f, .bend_low = 4.0f, .bend_high = 6.0f, .rows = 6.2f, .more_rows = 2, .peg_low = 0.3f,
     .peg_high = 0.55f, .curve_pegs = 8,
     .curve_holes = 3, .hole_clear = 0.38f, .board = 3.8f, .disk = 2.0f, .disk_speed = 140.0f,
     .bank_low = 24.0f, .bank_high = 34.0f, .deck = 1.9f, .shuttle_dwell = 0.2f, .shuttle_leg = 1.6f,
     .ride_dwell = 1.3f, .ride_leg = 2.1f,
     .sweep_dwell = 0.75f, .sweep_leg = 1.3f, .spinner_speed = 135.0f, .rope_speed = 125, .runs = 4, .sections = 2,
     .shortest = 55.0f, .longest = 75.0f},
    // Meant to be too much: hardly wider than the marble, and leaning further than it can roll straight on.
    {.track = 1.6f, .slope_low = 0.44f, .slope_high = 0.58f, .pace = 11.0f, .gap = 1.0f, .push = 0.95f, .plank = 0.3f,
     .open = 1.25f,
     .narrow = 0.36f, .bend_low = 3.5f, .bend_high = 5.0f, .rows = 4.8f, .more_rows = 3, .peg_low = 0.3f,
     .peg_high = 0.5f, .curve_pegs = 7,
     .curve_holes = 4, .hole_clear = 0.26f, .board = 2.3f, .disk = 1.9f, .disk_speed = 280.0f,
     .bank_low = 38.0f, .bank_high = 50.0f, .deck = 1.6f, .shuttle_dwell = 0.1f, .shuttle_leg = 0.9f,
     .ride_dwell = 1.2f, .ride_leg = 1.9f,
     .sweep_dwell = 0.42f, .sweep_leg = 0.62f, .spinner_speed = 260.0f, .rope_speed = 210, .runs = 4, .sections = 2,
     .shortest = 60.0f, .longest = 90.0f,
     // About 10 m/s on the flat; so much of the push as assist that the rest keeps its grip.
     .marble = {.push_acceleration = 7.0f, .push_top_speed = 11.0f, .assist_acceleration = 2.5f, .cornering = 3.0f}},
}};

constexpr float kThickness = 0.3f;
constexpr float kBlockHeight = 0.6f;
constexpr float kBlockDepth = 0.4f;
// New track keeps this far from older track beside it, or this far above or below it.
constexpr float kBeside = 0.9f;
constexpr float kAbove = 2.1f;

// A course folds, so later track lies below or beside older track, in reach of a fall. How much one may skip is limited
// (most_skipped(), HANDBOOK G-116): beyond that a piece stays out of reach of a marble leaving at kLeaveSpeed.
constexpr float kLeaveSpeed = kPushTopSpeed; // the ordinary marble's, as the other speeds across here (Reach)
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
constexpr float kRailWidth = kBendRailWidth;

// What a course's marble can do. The speeds above were seen with the ordinary one; a faster one's go with its top speed.
struct Reach {
    explicit constexpr Reach(const MarbleTuning& tuning) noexcept
        : marble{tuning}, faster{tuning.push_top_speed / kPushTopSpeed}, stronger{tuning.push_acceleration / kPushAcceleration}
    {
    }

    MarbleTuning marble;
    float faster;   // times as fast
    float stronger; // times the push
    float leave = kLeaveSpeed * faster;
    float climb_leave = kClimbLeaveSpeed * faster;
    float throw_speed = kThrowSpeed * faster;
    float throw_jump_speed = kThrowJumpSpeed * faster;
    float clip_speed = kClipSpeed * faster;
};

// How fast a marble that comes at `speed` is after `length` metres that fall by `drop`, with `share` of the full push.
float rolled(const MarbleTuning& marble, float speed, float length, float drop, float share) noexcept
{
    constexpr float kStep = 0.1f;
    const float downhill = kDownhill * 0.5f * drop / length;
    float squared = speed * speed;
    const auto steps = static_cast<int>(std::ceil(length / kStep));
    for (int step = 0; step < steps; ++step) {
        const float v = std::sqrt(squared);
        const float pushed = share * marble.push_acceleration * std::max(1.0f - (v / marble.push_top_speed), 0.0f);
        squared = std::max(squared + (2.0f * kStep * (pushed + downhill - kRollingResistance - (kRollingDrag * v))), 1.0f);
    }
    return cm(std::sqrt(squared));
}

// rolled() for several stretches that start at the same speed, eight side by side: a long wire rail's took most of the time
// a course takes to generate.
struct Stretch {
    float length = 0.0f;
    float drop = 0.0f;
};
std::vector<float> rolled_each(const MarbleTuning& marble, float speed, std::span<const Stretch> stretches, float share)
{
    constexpr float kStep = 0.1f;
    constexpr std::size_t kLanes = 8;
    std::vector<float> result(stretches.size());
    for (std::size_t first = 0; first < stretches.size(); first += kLanes) {
        const std::size_t count = std::min(kLanes, stretches.size() - first);
        std::array<float, kLanes> downhill{};
        std::array<float, kLanes> squared{};
        std::array<int, kLanes> steps{};
        int most = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const Stretch& stretch = stretches[first + i];
            downhill[i] = kDownhill * 0.5f * stretch.drop / stretch.length;
            squared[i] = speed * speed;
            steps[i] = static_cast<int>(std::ceil(stretch.length / kStep));
            most = std::max(most, steps[i]);
        }
        for (int step = 0; step < most; ++step) {
            for (std::size_t i = 0; i < kLanes; ++i) {
                const float v = std::sqrt(squared[i]);
                const float pushed = share * marble.push_acceleration * std::max(1.0f - (v / marble.push_top_speed), 0.0f);
                const float next = std::max(squared[i] + (2.0f * kStep * (pushed + downhill[i] - kRollingResistance - (kRollingDrag * v))), 1.0f);
                squared[i] = step < steps[i] ? next : squared[i];
            }
        }
        for (std::size_t i = 0; i < count; ++i) {
            result[first + i] = cm(std::sqrt(squared[i]));
        }
    }
    return result;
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
    float speed = 0.0f;        // the fastest a marble gets here along `way`: more than Reach::leave after a descent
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
bool gets_round(const Reach& marble, const Bounds& a, const Bounds& b, const CourseLine& line, float reach, float rise,
                float speed, bool throws) noexcept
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
                 (throws && !passes_line(line, from, to, kThrowJumpRise, marble.throw_jump_speed, false)))) {
                return true;
            }
        }
    }
    return false;
}

// Whether a marble leaving `from` at its fastest, rolling or jumping and steering on in the air, can come down on `to`;
// with `clipping`, off an edge of the track between them too. Track that would stop it is ignored. With `line`, only
// ways that miss that checkpoint count.
bool can_reach(const Reach& marble, const Space& from, const Space& to, bool clipping, const CourseLine* line = nullptr) noexcept
{
    // How far it gets in the air.
    const auto flight = [&](float speed, float seconds) {
        return (speed * seconds) + (0.5f * marble.marble.assist_acceleration * seconds * seconds);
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
        // It is faster than on the flat only the way the course goes.
        const bool along_x = from.way.x != 0.0f;
        const bool ahead = along_x ? (from.way.x > 0.0f ? b.max.x > a.min.x : b.min.x < a.max.x) && x >= z
                                   : (from.way.z > 0.0f ? b.max.z > a.min.z : b.min.z < a.max.z) && z >= x;
        const float speed = (ahead || from.uneven ? from.speed : marble.leave) + from.drift; // round a curve every way is ahead
        // Up a kicker it loses what the climb takes.
        const float lost = kDownhill * (from.high.y - from.low.y - kThickness);
        const float jump_speed = from.climb > 0.0f ? std::max(marble.climb_leave, std::sqrt(std::max((speed * speed) - lost, 0.0f))) : speed;
        const float jump_rise = (jump_speed * from.climb) + kJumpRise + from.lift;
        float reach = std::max(thrown(speed * from.climb, speed), thrown(jump_rise, jump_speed));
        if (clipping) {
            const float clipped = thrown(kClipRise, marble.clip_speed);
            reach = std::max({reach, clipped > 0.0f ? kClipAway + clipped : 0.0f, thrown(kThrowRise, marble.throw_speed)});
        }
        if (from.throws) {
            reach = std::max(reach, thrown(kThrowJumpRise, marble.throw_jump_speed, kBlockHeight)); // off a block's top
        }
        if (from.rim > 0.0f) {
            reach = std::max(reach, thrown(kRimRise, kRimSpeed, from.rim)); // swung up its wall and over
        }
        if (reach <= 0.0f) {
            return false; // `to` is too high
        }
        reach += kLandingEdge;
        return (x * x) + (z * z) < reach * reach &&
               (past == nullptr || gets_round(marble, a, b, *past, reach, jump_rise, jump_speed, from.throws));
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
    float speed = 0.0f;        // the fastest a marble gets here
    float pace = 0.0f;         // and what a careful player has here: a run's gaps are made for it
    // For each section, the most sections all falls on the way to it can skip together.
    std::vector<std::uint32_t> skipped{0};
};

// One section of a course of runs, planned before it is laid.
struct RunSection {
    SectionKind kind;
    bool new_run = false; // behind a pad to settle on, a turn and, most often, a checkpoint
    bool checkpoint = false;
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
    static constexpr std::array kGentleSpeedRun{Hills, Chute, Weave, Curve, SpinnerRow, Curve, Sliders, Labyrinth,
                                                Wires, Wires, Wires};
    static constexpr std::array kGentleJumpsRun{Hole, Hurdles, Pads, Hole, Hills, Curve, SpinnerRow, Gates, Disks, Wires,
                                                Wires};
    static constexpr std::array kSpeedRun{Pipe, Kicker, LongDescent, Curve, Hills, Chute, Weave, Curve, SpinnerRow,
                                          Sliders, Loop, Loop, Labyrinth, Wires, Wires, Wires, Wires};
    static constexpr std::array kJumpsRun{Hole, Hurdles, Pads, Kicker, Weave, Hills, Curve, SpinnerRow, Gates, Disks,
                                          Loop, Wires, Wires, Wires};
    static constexpr std::array kTimingRun{ShuttleHop, SkippingRope, SpinnerRow, Spinner, Sliders, Gates, Disks, Disks,
                                           Gates, Ferry, Lift, Wires, Wires, Wires};
    static constexpr std::array kPrecisionRun{PlankRun, NarrowS, Walls, PegField, PlankRun, Weave, SpinnerRow, Sliders,
                                              Labyrinth, Labyrinth, Wires, Wires, Wires};
    static constexpr std::array kHeightRun{RollingClimb, Spiral, BigDrop, WideFork, RollingClimb, Curve, BigDrop, Lift,
                                           Curve, Gates, Loop, Labyrinth, Wires, Wires, Wires, Wires};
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
        const float descent = slow || difficulty == 1 ? 9.0f : (difficulty == 5 ? 11.0f : 18.0f);
        // Insane has one only, halfway.
        plan.push_back({.kind = LongDescent, .new_run = run > 0, .checkpoint = difficulty == 5 ? run == runs / 2 : run > 0,
                        .descent = descent});
        const std::uint32_t count = (sections / runs) + (run < sections % runs ? 1U : 0U);
        const auto rides = [](SectionKind kind) { return kind == Ferry || kind == Lift; };
        bool ridden = false; // a ride stops the run: at most one
        bool spiralled = false;
        for (std::uint32_t laid = 0; laid < count;) {
            const SectionKind kind = kinds[draw.below(static_cast<std::uint32_t>(kinds.size()))];
            const bool often_enough = (kind == Pipe && pipes == (runs > 2 ? 1U : 2U)) || (ridden && rides(kind)) ||
                                      (kind == WideFork && forked) || (kind == Spiral && spiralled);
            const bool too_slow = kind == Loop && difficulty < 4; // it takes more speed than an easier course has
            const bool last = laid + 1 == count;
            if (kind == plan.back().kind || often_enough || too_slow || (kind == Spiral && last)) {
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
    static constexpr std::size_t kLists = 37;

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
        visit(s.course.twist_sections);
        visit(s.course.twist_legs);
        visit(s.course.level.twists);
        visit(s.course.board_sections);
        visit(s.course.board_legs);
        visit(s.course.level.boards);
        visit(s.course.level.loops);
        visit(s.course.wire_sections);
        visit(s.course.wire_legs);
        visit(s.course.level.wires);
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
        : random_{seed}, difficulty_{recipe.difficulty}, sizes_{kSizes[recipe.difficulty - 1U]}, reach_{sizes_.marble}, push_{sizes_.push}
    {
        s_.speed = reach_.leave;
        s_.course.level.marble = sizes_.marble;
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
                        turn_off({Turn::Quarter, Turn::Quarter, Turn::Half, Turn::Zigzag}, false,
                                 random_.between(2.0f, 3.0f));
                        if (section.checkpoint) {
                            checkpoint(rolled(s_.pace, 3.5f, 0.0f, sizes_.push), rolled(s_.pace, 7.0f, 0.0f, sizes_.push));
                            s_.pace = rolled(s_.pace, 7.0f, 0.0f, sizes_.push);
                        }
                        if (random_.below(3) != 0) {
                            turn_off({Turn::Quarter}, false);
                        }
                    }
                    descent_ = section.descent;
                    lay(section.kind);
                    if (!ends_in_curve(section.kind) && random_.below(3) != 0) {
                        turn_off({Turn::Quarter, Turn::Half, Turn::S, Turn::Corkscrew, Turn::Zigzag}, random_.below(2) == 0);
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
            if (can_reach(reach_, from, to, to.section > from.section + 1, line)) {
                return false;
            }
        }
        // Nothing leads past a spiral but its own ramp.
        const std::span<const SectionKind> kinds{s_.course.sections};
        const auto between = [&] { // section n is kinds[n - 1]
            const std::size_t end = std::min<std::size_t>(to.section - 1U, kinds.size());
            return from.section < end && std::ranges::contains(kinds.subspan(from.section, end - from.section), SectionKind::Spiral);
        };
        if (to.section > from.section && (from.below_spiral || between()) && can_reach(reach_, from, to, false)) {
            return false;
        }
        if (to.section < from.section + 2) {
            return true;
        }
        const std::uint32_t skips = to.section - from.section - 1;
        const std::uint32_t most = most_skipped(to.section, sections_);
        if (skips > most) {
            return !can_reach(reach_, from, to, skips > most + 1);
        }
        if (can_reach(reach_, from, to, false)) {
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
            const bool on_line = space.low.x <= marble.x && space.high.x >= marble.x && space.high.y >= marble.y &&
                                 space.high.z >= marble.z && space.low.z <= marble.z + to_eye.z;
            if (space.moving || space.air || !on_line) {
                continue;
            }
            // A leaning piece is as high as its box along one edge only: over most of it the marble shows.
            const float lower = space.uneven ? 0.5f * (space.high.y - space.low.y - kThickness) : 0.0f;
            for (int step = 2; step < kSteps; ++step) {
                const glm::vec3 p = marble + (to_eye * (static_cast<float>(step) / static_cast<float>(kSteps)));
                if (p.z >= space.low.z && p.z <= space.high.z && p.y >= space.low.y &&
                    p.y <= space.top_at(p.x, p.z) - lower) {
                    return true;
                }
            }
        }
        return false;
    }

    // Lays one section. Those with something to wait for or to aim at are come to slowly; the others take the speed there is.
    void lay(SectionKind kind)
    {
        begin(kind);
        switch (kind) {
        // Rides and what turns or slides: slow down first.
        case SectionKind::Ferry:
            slow_down();
            ride(random_.sign() * random_.between(2.6f, 3.4f), 0.0f);
            break;
        case SectionKind::Lift:
            slow_down();
            ride(0.0f, random_.between(2.9f, 3.6f)); // high enough to pass over older track
            break;
        case SectionKind::Spinner:
            slow_down_to_wait();
            spinner();
            break;
        case SectionKind::SpinnerRow:
            slow_down_to_wait();
            spinner_row();
            break;
        case SectionKind::Sliders:
            slow_down_to_wait();
            sliders();
            break;
        case SectionKind::Gates:
            slow_down_to_wait();
            gates();
            break;
        case SectionKind::Disks:
            slow_down();
            disks();
            break;
        // Taken at speed, or at their own pace.
        case SectionKind::Labyrinth:
            pits(4 + random_.below(3), 0.0f); // 4 to 6 turns
            run_flat(2.0f); // to straighten out on
            break;
        case SectionKind::Loop:
            loop();
            break;
        case SectionKind::Wires:
            wires();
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
        static constexpr std::array kThrowing{
            SectionKind::Hurdles,    SectionKind::LongDescent, SectionKind::Weave,   SectionKind::Chute,
            SectionKind::SpinnerRow, SectionKind::Walls,       SectionKind::Sliders, SectionKind::Gates,
            SectionKind::Labyrinth,  SectionKind::PegField,    SectionKind::SkippingRope};
        space.throws = std::ranges::contains(kThrowing, section_);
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
        s_.speed = std::sqrt(std::max((s_.speed * s_.speed) - (kDownhill * rise), reach_.leave * reach_.leave));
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
        const float pad_length = cm(7.0f * reach_.faster * reach_.faster);
        slab(0.0f, pad_length, sizes_.track + 0.6f);
        s_.course.level.checkpoints.push_back(line());
        via(at(pad_length * 0.5f), speed);
        if (difficulty_ == 5) {
            const float side = random_.sign();
            const float offset = peg_offset();
            peg(pad_length - 3.5f, side * offset);
            via(at(pad_length - 3.5f, side * past_peg(offset)), speed);
        }
        advance(pad_length);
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

    // How fast the course's marble is after some track (the free rolled()).
    [[nodiscard]] float rolled(float speed, float length, float drop, float share) const noexcept
    {
        return taw::rolled(sizes_.marble, speed, length, drop, share);
    }
    // One of difficulty 3's paces, at this one.
    [[nodiscard]] float paced(float speed) const noexcept { return cm(speed * sizes_.pace / kShapePace); }

    // Between rows of pegs or walls to weave through; down a steep slope the fast ones need more.
    [[nodiscard]] float rows_apart(float slope = 0.0f) const noexcept
    {
        if (slope <= 0.0f || difficulty_ < 4) {
            return sizes_.rows;
        }
        if (difficulty_ == 4) {
            return cm(paced(6.0f) * 0.85f);
        }
        // On Insane by how fast it may come to the second: with less time than this it can't get to the other side.
        constexpr float kSeconds = 0.55f;
        const float closest = paced(6.0f) * 0.75f;
        const float comes = std::sqrt((s_.speed * s_.speed) + (kDownhill * 2.0f * closest * slope));
        return cm(std::clamp(kSeconds * comes, closest, 1.4f * closest));
    }
    // How far off the middle the next peg stands, and how far to pass it on its other side.
    [[nodiscard]] float peg_offset() noexcept { return random_.between(sizes_.peg_low, sizes_.peg_high); }
    [[nodiscard]] float past_peg(float offset) const noexcept
    {
        const float touching = offset - kMarbleRadius - 0.15f;
        const float room = touching + (sizes_.track * 0.5f); // to the edge
        return touching - std::min(0.55f, 0.4f * room);
    }

    // How fast it leaves an edge: Insane's marble hardly ever gets to the pace its route asks for before a gap.
    [[nodiscard]] float leaving_pace() const noexcept { return difficulty_ == 5 ? std::min(s_.pace, 8.8f) : s_.pace; }
    // How wide a gap is, as a share of a careful jump: on Insane it takes a good one.
    [[nodiscard]] float gap_share(float low, float high) noexcept
    {
        return random_.between(low, high) + (difficulty_ == 5 ? 0.16f : 0.0f);
    }

    // Where the marble waits for what moves ahead, `piece` and the `pieces` after it. On Insane there is no waiting: it comes at
    // speed, and has to see its way through while it rolls.
    void wait_at(const glm::vec3& position, std::size_t piece, std::uint32_t pieces = 1)
    {
        if (difficulty_ == 5) {
            via(position, s_.pace);
            return;
        }
        via(position, kCareful, Way::Both, true, Wait::Cross, piece);
        s_.course.safe_route.back().pieces = pieces;
        s_.course.bold_route.back().pieces = pieces;
    }
    // And how fast it goes past it.
    [[nodiscard]] float passing_pace() const noexcept
    {
        constexpr float kLeast = 6.0f; // on Insane it speeds up to this after a ride: nobody crawls past those arms
        return difficulty_ == 5 ? std::clamp(s_.pace, kLeast, paced(kPadsPace)) : std::min(paced(kTimingPace), 5.5f * std::sqrt(reach_.stronger));
    }

    // The fastest that still gets `aside` to the side within `along` metres.
    [[nodiscard]] float weave_pace(float along, float aside) const noexcept
    {
        return along * std::sqrt(sizes_.marble.push_acceleration / (4.0f * std::max(aside, 0.05f)));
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
        s_.speed = std::max(rolled(s_.speed, length, 0.0f, 1.0f), reach_.leave);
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
        s_.speed = std::max(rolled(s_.speed, length, drop, 1.0f), reach_.leave);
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
        const float most = rise > 0.0f ? kJumpPace * reach_.faster : paced(kJumpPace);
        const float seconds = air_time(up, down);
        float length = std::max((s_.speed * seconds) - across + 1.5f, difficulty_ == 1 ? 8.0f : 5.0f);
        if (difficulty_ > 3 || random_.below(3) != 0) {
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
        Boards,  // aslant from one edge and then the other: they push a marble over to the open side
        Twist,   // rolling to one side and then the other
        Holes,   // to fall through
        Sweepers, // blocks sliding across it: nobody can stop on a slope
    };

    using Rails = RailSides;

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
        } else {
            all.insert(all.end(), {Shape::Twist, Shape::Twist});
        }
        all.insert(all.end(), {Shape::Boards, Shape::Holes, Shape::Holes});
        if (difficulty_ == 5) {
            all.insert(all.end(), {Shape::Sweepers, Shape::Sweepers, Shape::Sweepers});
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
        if (shape == Shape::Holes) {
            return pits(2 + random_.below(3), std::min(slope, 0.3f)); // steeper, there'd be no stopping before a hole
        }
        switch (shape) {
        case Shape::Holes:
            break;
        case Shape::Sweepers: {
            const float lane = 2.4f;
            constexpr float kWide = 1.2f;
            constexpr float kDeep = 0.6f;
            constexpr float kHigh = 1.0f; // no jump gets over it
            const float apart = rows_apart(slope);
            const std::uint32_t count = 2 + random_.below(2);
            const float first = first_row(slope);
            length = cm(first + (static_cast<float>(count - 1) * apart) + 2.5f);
            piece(0.0f, length, lane);
            const float period = cm(2.0f * (sizes_.sweep_dwell + sizes_.sweep_leg));
            for (std::uint32_t i = 0; i < count; ++i) {
                const float along = cm(first + (static_cast<float>(i) * apart));
                const float over = 0.05f + (0.5f * kDeep * slope); // clear of the slope behind it
                const Mover mover{.position = at(along, turn * (lane + kWide) * 0.5f, kHigh + over - down(along)),
                                  .size = extents(kWide, kHigh, kDeep),
                                  .travel = mm(-turn * (lane + kWide) * side_axis()),
                                  .period = period,
                                  .dwell = sizes_.sweep_dwell,
                                  .phase = cm(random_.between(0.0f, period))};
                s_.course.level.movers.push_back(mover);
                take_space(mover.position, mover.size, mover.travel);
                s_.spaces.back().air = true; // nothing to stand on
                pass(along, 0.0f);
                turn = -turn;
            }
            break;
        }
        case Shape::Pegs:
        case Shape::Gates: {
            const bool gates = shape == Shape::Gates;
            const float apart = rows_apart(slope);
            const float first = first_row(slope);
            const float half_gate = difficulty_ == 5 ? 0.88f : 1.1f;
            // A faster marble flies off the end of a longer slope and over what comes after it.
            const std::uint32_t most = slope > 0.0f && reach_.faster > 1.0f ? 4 : std::numeric_limits<std::uint32_t>::max();
            const std::uint32_t rows = std::min(2 + random_.below(2 + sizes_.more_rows), most);
            length = first + (static_cast<float>(rows - 1) * apart) + 2.0f;
            piece(0.0f, length, gates ? std::max(sizes_.track + 0.8f, (2.0f * half_gate) + 1.4f) : sizes_.track);
            for (std::uint32_t i = 0; i < rows; ++i) {
                const float along = first + (static_cast<float>(i) * apart);
                if (gates) {
                    peg(along, (turn * 0.5f) - half_gate, slope);
                    peg(along, (turn * 0.5f) + half_gate, slope);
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
            const float lanes = std::round(random_.between(4.0f, 7.0f));
            const bool walled = slope == 0.0f && random_.below(2) == 0;
            const bool bare = difficulty_ == 5 && !walled; // no rail, and only its middle has to stay on
            const float lane = bare ? 0.8f : cm(std::max(sizes_.track * 0.5f, difficulty_ == 5 ? 1.15f : 1.4f)); // beside a wall too
            constexpr float kBetween = 1.0f;
            const float width = (2.0f * lane) + kBetween;
            const float middle = (lane + kBetween) * 0.5f; // of a lane
            const float lead = first_row(slope) - 0.5f;
            length = lead + lanes + 2.5f;
            if (walled) {
                piece(0.0f, length, width);
                block(lead + (lanes * 0.5f), 0.0f, kBetween, kBlockHeight, lanes);
            } else {
                piece(0.0f, lead, width);
                piece(lead, lanes, lane, -middle, bare ? Rails::None : Rails::Left);
                piece(lead, lanes, lane, middle, bare ? Rails::None : Rails::Right);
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
            const float between = cm(rows_apart(slope) * (difficulty_ == 5 ? 1.0f : difficulty_ == 4 ? 0.85f : 0.75f));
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
            const bool steep = slope > 0.45f; // stepping aside is enough to do there
            const float plate = cm(rows_apart(slope) * (steep ? 0.62f : 5.0f / 6.0f));
            const float step = cm(sizes_.track * 0.43f);
            const std::uint32_t plates = (steep ? 4 : 3) + random_.below(2);
            for (std::uint32_t i = 0; i < plates; ++i) {
                piece(length, plate, sizes_.track, aside);
                if (!steep && (i > 0 || slope == 0.0f)) { // not where it may still be in the air
                    const float offset = peg_offset();
                    const float side = random_.sign();
                    const float along = cm(length + (plate * 0.55f));
                    const float up = slope > 0.0f ? (-along * slope) - 0.08f : 0.0f;
                    s_.course.level.pegs.push_back({.position = at(along, aside + (side * offset), up), .height = 0.9f});
                    pass(along, aside + (side * past_peg(offset)));
                }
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
        case Shape::Boards: {
            const float wide = sizes_.track + 0.6f;
            const float apart = rows_apart(slope);
            const float first = first_row(slope);
            constexpr float kAslant = 35.0f; // degrees off the way ahead
            const float across = wide - sizes_.open;
            const float ahead = cm(across / std::tan(glm::radians(kAslant)));
            const std::uint32_t rows = 2 + random_.below(2 + (sizes_.more_rows / 2));
            length = first + (static_cast<float>(rows - 1) * apart) + 2.5f;
            piece(0.0f, length, wide);
            for (std::uint32_t i = 0; i < rows; ++i) {
                const float along = first + (static_cast<float>(i) * apart); // where its inner end is
                const float middle = along - (ahead * 0.5f);
                const float yaw = yaw_of(s_.heading) - (turn * kAslant);
                s_.course.level.rails.push_back({.position = at(middle, -turn * sizes_.open * 0.5f, -middle * slope),
                                                 .length = cm(across / std::sin(glm::radians(kAslant))),
                                                 .height = kRailHeight,
                                                 .width = kRailWidth, .yaw = glm::radians(yaw), .rise = cm(-ahead * slope)});
                pass(along - (ahead * 0.5f), turn * (wide - sizes_.open) * 0.5f);
                pass(along + 0.4f, turn * (wide - sizes_.open) * 0.5f);
                turn = -turn;
            }
            break;
        }
        case Shape::Twist: {
            const int rolls = 2 + static_cast<int>(random_.below(3));
            const float each = random_.between(3.6f, 5.0f);
            length = cm(static_cast<float>(rolls) * each);
            const bool holed = random_.below(10) < sizes_.curve_holes;
            const Holes way = holed ? holes_in(length) : Holes{};
            // Degrees; slower on the flat, it slides further on each roll.
            const float most_rolled = holed ? most_leaning_holed() : (slope > 0.0f ? 40.0f : 28.0f);
            const Twist twist{.position = s_.cursor, .width = holed ? way.width : std::max(sizes_.track, 1.9f),
                              .length = length, .drop = down(length),
                              .bank = turn * std::min(bank(), most_rolled), .rolls = rolls, .direction = s_.heading,
                              .holes = way.holes};
            s_.course.level.twists.push_back(twist);
            s_.course.twist_sections.push_back(s_.sections);
            s_.course.twist_legs.push_back(leg());
            const int parts = rolls * 2;
            const float part = length / static_cast<float>(parts);
            for (int i = 0; i < parts; ++i) {
                Bounds box = kEmptyBounds;
                for (const float side : {-0.5f, 0.5f}) {
                    for (int j = 0; j <= 4; ++j) {
                        const glm::vec3 edge = twist_place(twist,
                                                           part * (static_cast<float>(i) + (static_cast<float>(j) * 0.25f)), side * twist.width);
                        box = {.min = glm::min(box.min, edge), .max = glm::max(box.max, edge)};
                    }
                }
                s_.speed = std::sqrt((fastest * fastest) + (kDownhill * down(part * static_cast<float>(i))));
                add_space({.low = box.min - glm::vec3{0.0f, kThickness, 0.0f}, .high = box.max,
                           .climb = 0.6f * std::tan(glm::radians(std::abs(twist.bank))), .uneven = true});
                pass(part * static_cast<float>(i + 1), way.pass(part * static_cast<float>(i + 1)));
            }
            break;
        }
        case Shape::Break: {
            const float before = 7.5f + faster_room(1.5f); // it may have flown onto the slope
            constexpr float kSeconds = 2.0f * kJumpRise / 9.81f; // in the air, seen from the slope
            piece(0.0f, before, sizes_.track);
            s_.pace = std::min(rolled(s_.pace, before, down(before), sizes_.push), paced(kJumpPace));
            const float across = cm(s_.pace * kSeconds * sizes_.gap * (gap_share(0.58f, 0.74f) - faster_room(0.06f)));
            jump_at(at(before - 0.25f, 0.0f, -down(before - 0.25f)));
            const float landing = cm(std::max((s_.speed * kSeconds) - across + 1.5f, 5.0f));
            piece(before + across, landing, sizes_.track);
            length = cm(before + across + landing);
            advance(length, -down(length));
            s_.speed = std::max(rolled(fastest, length, down(length), 1.0f), reach_.leave);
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

    static constexpr float kTooFast = 7.5f; // m/s, to get past a single peg out of nowhere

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
                length += turn_off({Turn::Quarter, Turn::S, Turn::Half, Turn::Corkscrew}, true);
            } else if (length > 0.0f && random_.below(2) == 0) {
                run_railed(random_.between(3.0f, 4.0f));
            }
            length += stretch(take(left), slope);
        }
        if (difficulty_ < 4) {
            run_flat(4.5f); // it bounces where the slope ends
            return;
        }
        // Past it on the side it comes down: it is too fast to cross over.
        const float comes = glm::dot(s_.course.bold_route.back().position - s_.cursor, side_axis());
        const float either = random_.sign();
        const float side = std::abs(comes) < 0.05f ? either : -std::copysign(1.0f, comes);
        const float offset = 0.95f; // hardly a step aside: it is still bouncing
        const bool pegged = s_.pace < kTooFast * std::sqrt(reach_.stronger);
        if (pegged) {
            peg(5.5f, side * offset);
        }
        const float straight = cm(2.0f + (5.0f * (reach_.faster - 1.0f))); // a faster marble bounces further
        slab(0.0f, 5.5f + straight, std::max(sizes_.track, 2.4f));
        advance(5.5f);
        keep_rolling(5.5f, 0.0f);
        if (pegged) {
            s_.course.safe_route.back().position = at(0.0f, side * past_peg(offset));
            s_.course.bold_route.back().position = s_.course.safe_route.back().position;
        }
        advance(straight);
        keep_rolling(straight, 0.0f);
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
        int pegs = 0;      // to steer round, spread along it
        bool holed = false;
    };
    // Holes along a curve or twist, at one edge or the other, and where to pass them.
    struct Holes {
        std::vector<Hole> holes;
        float width = 0.0f; // that leaves room beside them

        [[nodiscard]] float pass(float along) const noexcept
        {
            constexpr float kBefore = 0.9f; // m, from its edge
            const auto hole = std::ranges::find_if(holes,
                                                   [&](const Hole& each) { return std::abs(each.ahead - along) < each.radius + kBefore; });
            return hole == holes.end() ? 0.0f : std::copysign((2.0f * hole->radius + (2.0f * kHoleRim)) * 0.5f, -hole->side);
        }
    };
    [[nodiscard]] Holes holes_in(float length)
    {
        const float radius = hole_radius();
        Holes result{.holes = {}, .width = std::max(sizes_.track, cm((2.0f * radius) + (difficulty_ == 5 ? 0.75f : 1.5f)))};
        const float apart = difficulty_ == 5 ? random_.between(3.6f, 4.4f) : random_.between(4.0f, 5.5f);
        float side = random_.sign();
        const float first = random_.between(3.0f, 4.0f);
        const auto count = static_cast<int>(std::ceil((length - 2.5f - first) / apart)); // none if negative
        for (int i = 0; i < count; ++i) {
            const float ahead = first + (static_cast<float>(i) * apart);
            result.holes.push_back({.ahead = cm(ahead),
                                    .side = cm(side * ((result.width * 0.5f) - radius - (2.0f * kHoleRim) - 0.01f)),
                                    .radius = radius});
            side = random_.below(3) == 0 && difficulty_ < 5 ? side : -side; // on 5 always to be steered round
        }
        return result;
    }
    // Degrees: any more and it slides into them, a slow marble sooner.
    [[nodiscard]] float most_leaning_holed() const noexcept { return difficulty_ > 3 ? 24.0f : 16.0f; }
    static constexpr float kMostLeaningPegged = 34.0f;
    [[nodiscard]] float hole_radius() noexcept { return random_.between(0.6f, 0.75f); }

    // A wide board with a winding way through holes and, on harder courses, pegs, as in a wooden labyrinth game: `rows`
    // turns of the way. Returns its length.
    float pits(std::uint32_t rows, float slope)
    {
        const float half = sizes_.board * 0.5f;
        const bool slalom = difficulty_ == 5; // a hole beside every turn, on one side and then the other: no straight way through
        const float apart = slalom ? 3.0f : 2.0f + (sizes_.hole_clear * 1.5f);
        constexpr float kEnds = 2.4f;
        const float length = cm((2.0f * kEnds) + (static_cast<float>(rows - 1) * apart));
        // The way through: (side, ahead).
        std::vector<glm::vec2> way{{0.0f, 0.0f}};
        float side = 0.0f;
        for (std::uint32_t i = 0; i < rows; ++i) {
            const float most = half - 0.6f;
            const float turn = side > most * 0.5f ? -1.0f : (side < -most * 0.5f ? 1.0f : random_.sign());
            side = slalom ? cm((side == 0.0f ? turn : -std::copysign(1.0f, side)) * random_.between(0.5f, 0.6f))
                          : cm(std::clamp(side + (turn * random_.between(0.9f, 1.7f)), -most, most));
            way.emplace_back(side, cm(kEnds + (static_cast<float>(i) * apart)));
        }
        way.emplace_back(0.0f, length);
        const auto off_way = [&](const glm::vec2& place) {
            float least = std::numeric_limits<float>::max();
            for (std::size_t i = 1; i < way.size(); ++i) {
                const glm::vec2 leg = way[i] - way[i - 1];
                const float share = std::clamp(glm::dot(place - way[i - 1], leg) / glm::dot(leg, leg), 0.0f, 1.0f);
                least = std::min(least, glm::distance(place, way[i - 1] + (leg * share)));
            }
            return least;
        };
        std::vector<Hole> holes;
        const auto add_hole = [&](const Hole& hole) {
            const float radius = hole.radius;
            const bool free = std::ranges::none_of(holes, [&](const Hole& other) {
                const float least = radius + other.radius + (2.0f * kHoleRim) + 0.01f;
                return std::abs(hole.side - other.side) < least && std::abs(hole.ahead - other.ahead) < least;
            });
            if (free && off_way({hole.side, hole.ahead}) > radius + sizes_.hole_clear) {
                holes.push_back(hole);
            }
        };
        const auto edge_of = [](float radius) { return radius + (2.0f * kHoleRim) + 0.01f; };
        if (slalom) {
            for (std::size_t i = 1; i + 1 < way.size(); ++i) {
                const float radius = hole_radius();
                holes.push_back({.ahead = way[i].y, .side = -std::copysign(half - edge_of(radius), way[i].x), .radius = radius});
            }
        }
        constexpr int kDarts = 90; // thrown at it: those that miss the way and the others stay
        for (int dart = 0; dart < kDarts; ++dart) {
            const float radius = hole_radius();
            const float edge = edge_of(radius);
            const float ahead = random_.between(edge, length - edge);
            add_hole({.ahead = ahead, .side = random_.between(edge - half, half - edge), .radius = radius});
        }
        const std::uint32_t pegs = difficulty_ < 3 ? 0U : rows * (difficulty_ - 2U);
        const auto on_board = [&](const glm::vec2& place) { return at(place.y, place.x, -place.y * slope); };
        std::vector<glm::vec2> standing;
        for (std::uint32_t dart = 0; dart < 120 && standing.size() < pegs; ++dart) {
            constexpr float kPeg = 0.15f;
            constexpr float kApart = 1.35f; // from one to the next: the marble fits between, and no two look like one
            const glm::vec2 place{random_.between(0.3f - half, half - 0.3f), random_.between(1.5f, length - 0.5f)};
            const bool stands = std::ranges::none_of(holes, [&](const Hole& hole) {
                return glm::distance(place, glm::vec2{hole.side, hole.ahead}) < hole.radius + kPeg + 0.05f;
            }) && off_way(place) > kMarbleRadius + kPeg + (sizes_.hole_clear * 0.6f);
            const bool clear = std::ranges::none_of(
                standing, [&](const glm::vec2& other) { return glm::distance(place, other) < kApart; });
            if (stands && clear) {
                standing.push_back(place);
                const glm::vec3 sunk{0.0f, slope > 0.0f ? 0.08f : 0.0f, 0.0f};
                s_.course.level.pegs.push_back({.position = mm(on_board(place) - sunk), .height = 0.8f});
            }
        }
        const float drop = cm(length * slope);
        s_.course.level.boards.push_back({.position = s_.cursor, .width = sizes_.board, .length = length, .drop = drop,
                                          .direction = s_.heading, .holes = std::move(holes)});
        s_.course.board_sections.push_back(s_.sections);
        s_.course.board_legs.push_back(leg());
        const glm::vec3 a = at(0.0f, -half, -drop - kThickness);
        const glm::vec3 b = at(length, half);
        const float fastest = s_.speed;
        s_.speed = std::sqrt((fastest * fastest) + (kDownhill * drop));
        const glm::vec3 rise = drop > 0.0f ? ahead_axis() * (-drop / length) : glm::vec3{0.0f};
        add_space({.low = glm::min(a, b), .high = glm::max(a, b), .rise = rise});
        const float pace = std::min(s_.pace, slalom ? weave_pace(apart, 0.9f)
                                                    : 2.6f + (0.25f * static_cast<float>(difficulty_)));
        for (std::size_t i = 1; i < way.size(); ++i) {
            via(on_board(way[i]), pace);
        }
        advance(length, -drop);
        s_.pace = pace;
        return length;
    }

    // How far curved track leans, in whole degrees.
    [[nodiscard]] float bank() noexcept { return std::round(random_.between(sizes_.bank_low, sizes_.bank_high)); }

    // A bend from the cursor on. The cursor is at its end after, still in the old heading.
    void bend(const Arc& arc, float yaw, float pace, float width, Way way = Way::Both)
    {
        const float metres = glm::radians(std::abs(arc.angle)) * arc.radius;
        const Holes holes = arc.holed ? holes_in(metres) : Holes{};
        const float weaving = difficulty_ > 3 ? 0.85f : 0.75f; // of what the curve alone allows
        pace *= arc.holed ? weaving : 1.0f;
        constexpr float kPegged = 2.0f; // m: past a peg on a lean
        width = std::max({width, holes.width, arc.pegs > 0 ? kPegged : 0.0f});
        const Bend piece{.position = s_.cursor, .radius = arc.radius, .angle = arc.angle, .width = width, .yaw = yaw,
                         .drop = arc.drop, .bank = arc.bank, .rails = arc.rails, .rail_height = kRailHeight,
                         .holes = holes.holes};
        s_.course.level.bends.push_back(piece);
        s_.course.bend_sections.push_back(s_.sections);
        s_.course.bend_legs.push_back(leg());
        glm::vec3 low = s_.cursor;
        glm::vec3 high = s_.cursor;
        const auto parts = static_cast<int>(std::ceil(std::abs(arc.angle) / 15.0f));
        const float step = arc.angle / static_cast<float>(parts);
        const int peg_from = arc.pegs > 0 ? static_cast<int>(random_.below(2)) : 0;
        float peg_side = arc.pegs > 0 ? random_.sign() : 0.0f;
        int pegs = 0;
        for (int i = 0; i < parts; ++i) {
            const float to = step * static_cast<float>(i + 1);
            for (const float side : {-0.5f, 0.5f}) {
                for (const float along : {to - step, to - (step * 0.5f), to}) {
                    const glm::vec3 edge = bend_place(piece, along, side * width).position;
                    low = glm::min(low, edge);
                    high = glm::max(high, edge);
                }
            }
            const bool pegged = pegs < arc.pegs && i == ((parts * (pegs + 1)) / (arc.pegs + 1)) - 1 + peg_from;
            const float edge = arc.bank > 0.0f ? (width * 0.5f) - 0.25f : 0.0f; // a leaning curve leaves less room to steer
            const float offset = pegged ? std::max(peg_offset(), edge) : 0.0f;
            if (pegged) {
                ++pegs;
                const glm::vec3 foot = mm(bend_place(piece, to, peg_side * offset).position);
                // So it meets the slope all round.
                const float sunk = cm((arc.drop > 0.0f ? 0.08f : 0.0f) + (0.15f * std::tan(glm::radians(arc.bank))));
                s_.course.level.pegs.push_back({.position = foot - glm::vec3{0.0f, sunk, 0.0f}, .height = 0.8f + sunk});
            }
            via(mm(bend_place(piece, to, pegged ? peg_side * past_peg(offset)
                              : holes.pass(metres * std::abs(to / arc.angle))).position), pace, way);
            peg_side = pegged ? -peg_side : peg_side;
            if ((i + 1) % 3 == 0 || i + 1 == parts) { // not one box, which would fill the bend's inside
                add_space({.low = low - glm::vec3{0.0f, kThickness, 0.0f}, .high = high,
                           .climb = 0.6f * std::tan(glm::radians(arc.bank)), .uneven = true}); // flying off its outside at a slant
                s_.spaces.back().pegged = arc.pegs > 0;
                low = glm::vec3{std::numeric_limits<float>::max()};
                high = glm::vec3{std::numeric_limits<float>::lowest()};
                if (arc.rails == Rails::None) { // a faster one has left it by now
                    s_.speed = std::min(s_.speed, std::max(bend_pace(arc.radius, arc.bank) * 1.25f, reach_.leave));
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
        s_.speed = reach_.leave;
    }
    // What the push and the bank hold round a bend, with some to spare.
    [[nodiscard]] float bend_pace(float radius, float bank = 0.0f) const noexcept
    {
        constexpr float kPushShare = 0.72f;
        constexpr float kBankShare = 0.7f; // its ends are level
        const float rolling = (kDownhill * 0.5f) * std::sin(glm::radians(bank)); // what a slope gives a rolling marble
        return std::sqrt(radius * ((kPushShare * sizes_.marble.push_acceleration) + (kBankShare * rolling)));
    }

    // How a course turns between its stretches.
    enum class Turn : std::uint8_t {
        Quarter,
        Half,   // and back beside the way here
        S,
        Zigzag, // a quarter one way, then the other
        Corkscrew, // three quarters round and down, under the way in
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
                                 : choice.turn == Turn::Corkscrew ? at(-r, choice.side * (r - kOn))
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
        const bool round = turn == Turn::Corkscrew;
        const float slope = falling || round ? random_.between(0.05f, sizes_.slope_low * 0.6f) : 0.0f;
        const bool steep = random_.below(4) != 0 || round;
        const bool banked = steep || difficulty_ > 3;
        constexpr float kSlow = 5.0f; // m/s: slower, it slides off the inside of the steepest ones
        constexpr float kMostLeaningSlow = 38.0f;
        constexpr float kGentle = 18.0f; // some take little room in height, or a course finds no place
        const float most_leaning = !steep ? kGentle : (s_.pace < kSlow ? kMostLeaningSlow : 90.0f);
        const float leaning = banked ? std::min(bank(), most_leaning) : 0.0f;
        const bool wide = turn == Turn::Quarter || turn == Turn::Half || round;
        const float pace = std::min(s_.pace, bend_pace(radius, wide ? leaning : 0.0f));
        const float before = s_.pace > pace + 1.0f ? 3.0f + faster_room(1.0f) : 1.5f; // to slow down on
        run_railed(before);
        float length = before;
        const auto arc = [&](float angle) {
            const float metres = glm::radians(std::abs(angle)) * radius;
            length += metres;
            const Rails rails = banked && difficulty_ > 1 ? Rails::None : curve_rails(angle, wide);
            const bool pegged = wide && (!banked || difficulty_ > 3) && random_.below(10) < sizes_.curve_pegs;
            const bool holed = wide && !pegged && random_.below(10) < sizes_.curve_holes;
            constexpr float kUnder = 2.6f; // m, from track to track where it passes under the way in
            const float most = holed ? most_leaning_holed() : (pegged ? kMostLeaningPegged : 90.0f);
            return Arc{.radius = radius,
                       .angle = angle,
                       .rails = rails,
                       .drop = cm(std::max(metres * slope, round ? kUnder : 0.0f)),
                       .bank = std::min(wide ? leaning : std::round(leaning * 0.6f), most),
                       .pegs = pegged ? static_cast<int>(std::lround(std::abs(angle) / 90.0f)) : 0,
                       .holed = holed};
        };
        switch (turn) {
        case Turn::Quarter:
        case Turn::Half:
        case Turn::Corkscrew:
            quarters(arc(side * (round ? 270.0f : (turn == Turn::Half ? 180.0f : 90.0f))), pace);
            break;
        case Turn::S: {
            const float yaw = yaw_of(s_.heading);
            const float angle = side * static_cast<float>(45U + (5U * random_.below(6)));
            bend(arc(angle), yaw, pace, sizes_.track);
            bend(arc(-angle), yaw - angle, pace, sizes_.track);
            s_.cursor = {cm(s_.cursor.x), s_.cursor.y, cm(s_.cursor.z)};
            s_.speed = reach_.leave;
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
            turn_off({Turn::Quarter, Turn::Half, Turn::S, Turn::Zigzag, Turn::Corkscrew}, falling);
            if (difficulty_ > 1 && random_.below(2) == 0) {
                stretch(Shape::Twist, falling ? random_.between(0.08f, sizes_.slope_low * 0.6f) : 0.0f);
            }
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
            const float side = random_.sign();
            const float crest = difficulty_ == 5 ? 1.8f : cm(sizes_.track * random_.between(0.67f, 1.0f)); // its width
            // at speed it has to be on its way past already
            via(at(0.0f, difficulty_ == 5 ? side * -0.4f : difficulty_ == 4 ? side * -0.25f : 0.0f), s_.pace);
            if (difficulty_ > 1 && s_.pace < kTooFast * std::sqrt(reach_.stronger)) {
                peg(1.6f, side * ((crest * 0.5f) - 0.2f)); // near one edge
            }
            run_flat(2.5f, crest);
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
        s_.speed = std::max(rolled(fastest, kBefore, 0.0f, 1.0f), reach_.leave);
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

    // The same where it waits on every difficulty but Insane.
    void slow_down_to_wait()
    {
        if (difficulty_ < 5) {
            slow_down();
        }
    }
    // The fastest a marble is after `length` metres past something it waited for or, on Insane, came through at speed.
    [[nodiscard]] float speed_past(float length) const noexcept
    {
        return difficulty_ == 5 ? std::max(rolled(s_.speed, length, 0.0f, 1.0f), reach_.leave) : reach_.leave;
    }

    // Room to slow down in before something to wait for.
    void slow_down()
    {
        slab(0.0f, 5.0f, sizes_.track);
        const float side = random_.sign();
        const float offset = peg_offset();
        peg(3.0f, side * offset);
        via(at(3.0f, side * past_peg(offset)), std::min(s_.pace, kCruise));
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
                            .length = difficulty_ == 5 ? 2.5f : 3.0f, // any longer and there's no time between two arms
                            .width = 0.3f,
                            .height = 0.3f,
                            .speed = static_cast<float>(sizes_.rope_speed + (10U * random_.below(4))),
                            .clockwise = side < 0.0f,
                            .angle = static_cast<float>(random_.below(360)),
                            .arms = 2});
        wait_at(at(1.5f), spinners.size() - 1);
        s_.pace = difficulty_ == 5 ? passing_pace() : paced(kTimingPace);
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
        s_.speed = std::max(rolled(s_.speed, length, 0.0f, 1.0f), reach_.leave);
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
        s_.pace = std::min({s_.pace, paced(kShapePace), weave_pace(apart, 1.6f) / reach_.faster});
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
            s_.speed = std::max(rolled(s_.speed, before + kHole, cm((before + kHole) * slope), 1.0f), reach_.leave);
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
        s_.pace = rolled(std::min(s_.pace, kKickerPace * std::sqrt(reach_.faster)), kLength, -kRise, sizes_.push);
        const float pace = s_.pace;
        s_.pace += 1.0f; // told the lip's own speed, the driver would brake up the ramp
        jump_at(at(-0.2f));
        s_.pace = pace - (0.4f * reach_.faster * reach_.faster); // it stays a little under what it is told
        // The lowest landing that leaves room between how far the fastest one rolls off and a careful one jumps.
        float down = 1.0f;
        float least = 0.0f;
        float most = 0.0f;
        for (int lower = 0; lower <= 17; ++lower) {
            down = 1.0f - (0.1f * static_cast<float>(lower));
            const float up = s_.speed * kSlope;
            const float seconds = (up * up) + (2.0f * 9.81f * (down + kLift)) > 0.0f ? air_time(up, down + kLift) : 0.0f;
            least = (s_.speed * seconds) + (0.5f * sizes_.marble.assist_acceleration * seconds * seconds) + kMargin;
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
        const float across = cm(leaving_pace() * air_time(kJumpRise, kDown) * sizes_.gap * gap_share(0.6f, 0.76f));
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
        s_.speed = reach_.leave;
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
        const float pads_pace = paced(kPadsPace);
        // Long enough to brake on after something fast.
        const float braking = ((s_.pace * s_.pace) - (pads_pace * pads_pace)) / 7.0f;
        run_up_to_edge(cm(std::max(4.0f + faster_room(2.0f), braking)), pads_pace);
        const float jump = leaving_pace() * 0.64f;
        const std::uint32_t count = 2 + random_.below(2);
        for (std::uint32_t i = 0; i < count; ++i) {
            advance(cm(jump * sizes_.gap * gap_share(0.55f, 0.68f)));
            const float pad = random_.between(3.4f, 4.2f) + faster_room(0.4f);
            const float aside = random_.sign() * random_.between(0.0f, 0.8f);
            advance(0.0f, 0.0f, aside);
            slab(0.0f, pad, cm(sizes_.track * random_.between(0.73f, 1.0f)));
            via(at(0.8f), s_.pace);
            advance(pad);
            jump_at(at(-0.25f));
        }
        land(cm(jump * sizes_.gap * (difficulty_ == 5 ? 0.78f : 0.6f)), 0.0f);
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
        wait_at(at(0.6f), spinners.size() - 1);
        const float across = kCruise * reach_.faster;
        via(at(hub - 1.0f, side), across);
        via(at(hub + 1.0f, side), across);
        via(at(hub + (kPad * 0.5f) + 0.5f), kCareful);
        advance(kBefore + kPad + kAfter);
        via(at(0.0f), kCareful);
    }

    // A marble set off from rest or, on Insane, at its pace, at 0 s, `along` the way: when it gets to each place further on.
    struct SetOff {
        float along = 0.0f;
        float speed = 0.0f;
        float seconds = 0.0f;

        float reaches(const MarbleTuning& marble, float place, float pace) noexcept
        {
            constexpr float kStep = 0.01f; // s
            while (along < place) {
                speed = std::min(speed + (push_gain(speed, marble) * kStep), pace);
                along += speed * kStep;
                seconds += kStep;
            }
            return seconds;
        }
    };

    // Things to wait for one after another on a lane, first from `first` metres on: `place(along, phase)` puts one
    // there that is out of the way when a marble that set off at the right moment comes.
    template <class Place>
    void moving_row(float lane, float length, std::uint32_t count, float first, float apart, float dwell, float leg,
                    const Place& place)
    {
        constexpr float kFrom = 2.0f; // m, where it waits
        const float pace = passing_pace();
        wait_at(at(kFrom), s_.course.level.movers.size(), count);
        SetOff set_off = set_off_from(kFrom, pace);
        const float period = cm(2.0f * (dwell + leg));
        for (std::uint32_t i = 0; i < count; ++i) {
            const float along = cm(first + (static_cast<float>(i) * apart));
            const float phase = (dwell * 0.5f) - set_off.reaches(sizes_.marble, along, pace) + random_.between(-0.08f, 0.08f);
            place(along,
                  Mover{.period = period, .dwell = dwell, .phase = cm(phase - (period * std::floor(phase / period)))});
        }
        s_.pace = pace;
        via(at(length), pace);
        advance(length);
        s_.speed = speed_past(length);
        run_flat(2.0f, std::max(lane, sizes_.track));
    }

    [[nodiscard]] SetOff set_off_from(float along, float pace) const noexcept
    {
        return {.along = along, .speed = difficulty_ == 5 ? std::min(s_.pace, pace) : 0.0f};
    }

    // Blocks that sweep across a lane, out over one side of it and back over the other.
    void sliders()
    {
        const float lane = cm(std::max(sizes_.track * 1.1f, 2.4f));
        constexpr float kWide = 1.2f;
        constexpr float kHigh = 1.0f; // no jump gets over it
        const std::uint32_t count = 2 + random_.below(difficulty_ > 2 ? 3 : 2);
        const float apart = random_.between(3.6f, 4.6f);
        const float first = difficulty_ == 5 ? 3.2f : 4.5f;
        const float length = cm(first + (static_cast<float>(count - 1) * apart) + 2.0f);
        slab(0.0f, length, lane);
        float side = random_.sign();
        moving_row(lane, length, count, first, apart, sizes_.sweep_dwell, sizes_.sweep_leg, [&](float along, Mover mover) {
            const float aside = side * ((lane + kWide) * 0.5f);
            mover.position = at(along, aside, kHigh);
            mover.size = extents(kWide, kHigh - 0.05f, 0.6f);
            mover.travel = mm(-2.0f * aside * side_axis());
            s_.course.level.movers.push_back(mover);
            take_space(mover.position, mover.size, mover.travel);
            s_.spaces.back().air = true; // nothing to stand on
            side = -side;
        });
    }

    // Turning disks one after another, each carrying the marble off to its side; on harder courses a peg goes round near
    // their middle.
    void disks()
    {
        const float radius = sizes_.disk;
        const std::uint32_t count = 2 + random_.below(2);
        constexpr float kGap = 0.04f;
        constexpr float kPlate = 1.4f; // between two, to get straight on
        const float plate = std::max(sizes_.track, 2.8f); // it comes off to the side
        constexpr float kBefore = 1.0f;
        slab(0.0f, kBefore, sizes_.track);
        advance(kBefore);
        // A turning disk pushes the marble aside, the more the faster it rolls: as fast as it can still steer against that.
        const float pace = std::min(4.8f, 3.4f * std::sqrt(reach_.stronger) / ((2.0f / 7.0f) * glm::radians(sizes_.disk_speed)));
        bool clockwise = random_.below(2) == 0;
        for (std::uint32_t i = 0; i < count; ++i) {
            const float middle = cm(kGap + radius);
            const float speed = std::round(sizes_.disk_speed * random_.between(0.8f, 1.05f));
            s_.course.level.spinners.push_back({.position = at(middle), .length = radius, .speed = speed,
                                                .clockwise = clockwise,
                                                .angle = static_cast<float>(random_.below(360)), .arms = 0});
            take_space(at(middle), extents(2.0f * radius, kThickness, 2.0f * radius));
            s_.spaces.back().moving = true;
            s_.spaces.back().drift = 0.3f * glm::radians(speed) * radius;
            float aside = clockwise ? -0.45f : 0.45f; // where it turns the way ahead
            if (difficulty_ == 3 || difficulty_ == 4) { // the hardest ones turn too fast to pass one on
                peg(middle + 0.3f, 0.0f); // off the axis, so that it is seen to go round
                aside *= 2.25f;           // clear of it wherever it is
            }
            via(at(middle * 0.5f, aside * 0.6f), pace);
            via(at(middle, aside), pace);
            via(at(middle * 1.5f, aside * 0.6f), pace);
            advance(cm(2.0f * (radius + kGap)));
            if (i + 1 < count) {
                slab(0.0f, kPlate, plate);
                via(at(kPlate * 0.5f), pace);
                advance(kPlate);
            }
            clockwise = random_.below(4) == 0 ? clockwise : !clockwise;
        }
        s_.pace = pace;
        s_.speed = reach_.leave;
        run_flat(4.0f, plate);
    }

    // How a wire rail runs: its arcs in degrees, to one side and, negative, the other. Together they turn it by quarters, as
    // everything after it lies along an axis.
    [[nodiscard]] std::vector<float> wire_arcs()
    {
        const auto gentle = static_cast<float>(40U + (10U * random_.below(5)));
        switch (random_.below(difficulty_ < 3 ? 7 : 11)) {
        case 0:
            return {}; // a ramp
        case 1:
            return {gentle, -gentle};
        case 2:
            return {90.0f * static_cast<float>(1U + random_.below(2))};
        case 3: // round and round
        case 4:
            return {90.0f * static_cast<float>(4U + random_.below(3))};
        case 5: // a snake
            return {gentle, -2.0f * gentle, 2.0f * gentle, -gentle};
        case 6: // hairpins
            return {180.0f, -180.0f, 180.0f};
        case 7: // an eight
            return {270.0f, -270.0f};
        case 8: // under itself, and off to the other side
            return {270.0f, -180.0f};
        case 9: // one way round, then the other
            return {360.0f, -360.0f};
        default: // a hairpin into a spiral
            return {-180.0f, 450.0f};
        }
    }
    // How far it must drop to pass well under itself, and under the track it comes from, wherever it crosses them.
    [[nodiscard]] static float drop_to_cross(const WireRail& rail)
    {
        constexpr float kUnder = 3.2f;
        constexpr int kBefore = 14;    // m of the track before it
        constexpr float kWide = 1.7f;    // between the middles of two ways that don't cross
        WireRail unit = rail;
        unit.drop = 1.0f;
        const glm::vec3 first = wire_place(unit, 0.0f).position;
        const glm::vec3 back = first - wire_place(unit, 1.0f).position; // it starts level
        std::vector<glm::vec3> way;
        for (int metres = kBefore; metres > 0; --metres) {
            way.push_back(first + (back * static_cast<float>(metres)));
        }
        for (int i = 0; i <= static_cast<int>(wire_length(unit)); ++i) {
            way.push_back(wire_place(unit, static_cast<float>(i)).position);
        }
        float drop = 0.0f;
        constexpr std::size_t kApart = 6; // m along it: nearer, it is the same way still
        for (std::size_t a = 0; a < way.size(); ++a) {
            for (std::size_t b = a + kApart; b < way.size(); ++b) {
                const glm::vec3 between = way[a] - way[b];
                if (glm::length(glm::vec2{between.x, between.z}) < kWide) {
                    drop = std::max(drop, kUnder / std::max(between.y, 0.01f));
                }
            }
        }
        return drop;
    }

    // Down two steel wires, as in a pinball machine: a ramp, or arcs that wind over and under each other. They guide the
    // marble, so this is where it gets its speed back; what follows takes it at that speed.
    void wires()
    {
        const float before = cm(std::clamp(s_.pace * 0.45f, 2.0f, 5.0f)); // to get to the middle on
        constexpr float kLeadIn = kWireMouth + 2.0f;
        const float board = std::max(sizes_.track, 2.8f); // under the funnel
        slab(0.0f, before + kWireMouth, board);
        via(at(before), s_.pace);
        advance(before);

        const float mouth = cm(board - 0.2f);
        if (difficulty_ == 5) {
            broken_wire(mouth, kLeadIn);
        } else {
            const float side = random_.sign();
            std::vector<float> arcs = wire_arcs();
            const float ramp = std::round(random_.between(11.0f, 17.0f));
            wire({.arcs = std::move(arcs), .side = side, .ramp = ramp, .mouth = mouth, .lead_in = kLeadIn});
        }
        constexpr float kStepOut = 0.03f; // the wires end on the boards after them
        constexpr float kOnBoards = 0.3f;
        s_.cursor.y = cm(s_.cursor.y - kStepOut);
        s_.cursor = at(-kOnBoards);
        run_flat(4.0f + faster_room(1.5f), difficulty_ == 5 ? sizes_.track : std::max(sizes_.track, 2.4f));
    }

    // Short rails with gaps between them to jump, each off a straight end onto a straight start: the wires hold the marble
    // wherever along them it lands, but it has to come down between them.
    void broken_wire(float mouth, float lead_in)
    {
        const std::uint32_t pieces = 2 + random_.below(2);
        std::uint32_t before = 3; // the shape of the one before
        for (std::uint32_t i = 0; i < pieces; ++i) {
            std::uint32_t shape = random_.below(3);
            shape = shape == before ? (shape + 1) % 3 : shape;
            before = shape;
            const auto gentle = static_cast<float>(40U + (10U * random_.below(3)));
            std::vector<float> arcs;
            if (shape == 1) {
                arcs = {gentle, -gentle};
            } else if (shape == 2) {
                arcs = {90.0f};
            }
            constexpr float kLeadOut = 4.0f; // to see the gap coming
            constexpr float kMostDrop = 2.0f;
            constexpr float kFastest = 11.0f; // m/s: hardly any is faster on a short one, and then the wires hold it still
            wire({.arcs = std::move(arcs), .side = random_.sign(), .ramp = cm(lead_in + kLeadOut + 2.0f), .mouth = mouth,
                  .lead_in = lead_in, .lead_out = kLeadOut, .most_drop = kMostDrop, .fastest = kFastest});
            if (i + 1 == pieces) {
                break;
            }
            constexpr float kDown = 0.3f;
            const float seconds = air_time(kJumpRise, kDown);
            const float across = cm(leaving_pace() * seconds * gap_share(0.56f, 0.68f));
            for (std::vector<RoutePoint>* route : {&s_.course.safe_route, &s_.course.bold_route}) {
                route->back().position = at(-0.3f); // the rail's last point: one more behind it would turn the way round
                route->back().jump = true;
            }
            advance(across, -kDown);
            // Straight for as far as the fastest one flies.
            const float flown = (s_.speed * seconds) + (0.5f * sizes_.marble.assist_acceleration * seconds * seconds);
            lead_in = cm(std::max(flown - across, 0.0f) + 1.5f);
            mouth = 0.0f;
        }
    }

    struct WireLay {
        std::vector<float> arcs; // degrees, to `side` or, negative, the other; none: a ramp
        float side = 1.0f;
        float ramp = 11.0f; // m, a ramp's length
        float mouth = 0.0f;
        float lead_in = 2.0f; // m, straight before the arcs
        float lead_out = 3.0f;
        float most_drop = 6.0f;
        float fastest = std::numeric_limits<float>::max(); // m/s: its arcs are made for this at most
    };
    // One rail from the cursor on, which is at its end after.
    void wire(WireLay lay_out)
    {
        WireRail rail{.position = s_.cursor, .yaw = yaw_of(s_.heading), .mouth = lay_out.mouth, .legs = {}};
        const float side = lay_out.side;
        std::vector<float>& arcs = lay_out.arcs;
        const float slope = sizes_.slope_low * (arcs.empty() ? 0.9f : 0.55f);
        const float least = std::max(random_.between(sizes_.bend_low, sizes_.bend_high), 4.5f);
        constexpr float kBetween = 2.0f; // two arcs, to lean over
        // Its arcs with that radius, and the drop they need: a long one falls less steeply, or it would get too fast.
        const auto lay = [&](float radius) {
            rail.legs = {{.length = arcs.empty() ? lay_out.ramp : lay_out.lead_in}};
            for (std::size_t i = 0; i < arcs.size(); ++i) {
                if (i > 0) {
                    rail.legs.push_back({.length = kBetween});
                }
                rail.legs.push_back({.length = cm(glm::radians(std::abs(arcs[i])) * radius), .angle = side * arcs[i]});
            }
            if (!arcs.empty()) {
                rail.legs.push_back({.length = lay_out.lead_out});
            }
            rail.drop = cm(std::max(std::min(wire_length(rail) * slope, lay_out.most_drop), drop_to_cross(rail)));
            return std::min(rolled(s_.pace, wire_length(rail), rail.drop, 1.0f), lay_out.fastest); // how fast it leaves
        };
        // Wide enough for the speed it has at the end, which depends on how long that makes it.
        float radius = least;
        const auto widen = [&] {
            constexpr float kHeld = 1.3f * 9.81f; // m/s^2, sideways: well under what lifts it out
            constexpr float kWidest = 14.0f;
            radius = least;
            for (int i = 0; i < 8; ++i) {
                const float fast = lay(radius);
                const float needed = cm(fast * fast / kHeld);
                if (needed <= radius) {
                    return true;
                }
                radius = needed;
                if (radius > kWidest) {
                    return false;
                }
            }
            return false;
        };
        if (!arcs.empty() && !widen()) {
            arcs = {60.0f, -60.0f}; // too fast for that one
            if (!widen()) {
                arcs.clear();
            }
        }
        lay(radius);
        const float length = wire_length(rail);
        // For the speed it has by the end: the wires hold a slower one too.
        const float leaving = rolled(s_.pace, length, rail.drop, 1.0f);
        const float leaning = glm::degrees(std::atan(leaving * leaving / (radius * 9.81f)));
        rail.bank = std::round(std::clamp(leaning, 10.0f, kMaxWireBank));

        // Off the outside of an arc it flies up, as off a banked curve's.
        const float slant = arcs.empty() ? 0.0f : 0.6f * std::tan(glm::radians(rail.bank));
        constexpr float kPart = 2.0f; // m
        const auto parts = static_cast<int>(std::ceil(length / kPart));
        const float fastest = s_.speed;
        const float pace = s_.pace;
        std::vector<Stretch> stretches;
        std::vector<glm::vec3> places;
        for (int i = 1; i <= parts; ++i) {
            const float along = length * static_cast<float>(i) / static_cast<float>(parts);
            places.push_back(wire_place(rail, along).position);
            stretches.push_back({.length = along, .drop = std::max(s_.cursor.y - places.back().y, 0.0f)});
        }
        const std::vector<float> fast = rolled_each(sizes_.marble, fastest, stretches, 1.0f);
        const std::vector<float> careful = rolled_each(sizes_.marble, pace, stretches, sizes_.push);
        glm::vec3 last = s_.cursor;
        for (std::size_t i = 0; i < places.size(); ++i) {
            const glm::vec3& place = places[i];
            s_.speed = std::max(fast[i], reach_.leave);
            constexpr glm::vec3 kAround{0.55f, 0.0f, 0.55f};
            // `moving`: two wires hide nothing from the camera.
            add_space({.low = glm::min(last, place) - kAround - glm::vec3{0.0f, kThickness, 0.0f},
                       .high = glm::max(last, place) + kAround,
                       .climb = slant, .uneven = true, .moving = true});
            s_.pace = careful[i];
            via(mm(place), s_.pace);
            last = place;
        }
        s_.course.wire_sections.push_back(s_.sections);
        s_.course.wire_legs.push_back(leg());
        const float turn = std::accumulate(arcs.begin(), arcs.end(), 0.0f);
        for (int i = 0; i < static_cast<int>(std::lround(std::abs(turn) / 90.0f)); ++i) {
            s_.heading = turned(s_.heading, std::copysign(side, side * turn));
        }
        s_.course.level.wires.push_back(std::move(rail));
        s_.cursor = glm::vec3{cm(last.x), last.y, cm(last.z)}; // its height as it is: rounded once, by what follows
        ++s_.units;
    }

    // Down a slope, round a vertical loop and on beside the way in. Seen from its side: from behind, its back would
    // hide the marble.
    void loop()
    {
        if (s_.heading == Direction::Forward || s_.heading == Direction::Back) {
            const float side = random_.sign();
            const float radius = std::round(sizes_.bend_high);
            s_.pace = std::min(s_.pace, bend_pace(radius, sizes_.bank_low));
            quarters({.radius = radius, .angle = side * 90.0f, .bank = std::round(sizes_.bank_low)}, s_.pace);
            ++s_.units;
        }
        push_ = kKickerPush;
        run_down(9.0f, 0.5f);
        run_down(3.0f, 0.22f); // a gentler end: a sharp one would take its speed
        run_flat(4.0f, cm(std::max(sizes_.track, 2.0f))); // to get straight
        push_ = sizes_.push;
        // As high as that speed gets it round with some to spare.
        const float inside = std::clamp((s_.pace * s_.pace) / (3.86f * 9.81f * 1.9f), 1.2f, 1.9f);
        const float width = cm(std::max(sizes_.track, 2.0f));
        const Loop piece{.position = s_.cursor, .radius = cm(inside + kMarbleRadius), .width = width,
                         .shift = cm(random_.sign() * (width + 0.3f)), .direction = s_.heading};
        s_.course.level.loops.push_back(piece);
        glm::vec3 low = s_.cursor;
        glm::vec3 high = s_.cursor;
        for (int turned_by = 0; turned_by <= 360; turned_by += 15) {
            for (const float side : {-0.5f, 0.5f}) {
                const glm::vec3 edge = loop_place(piece, static_cast<float>(turned_by), side * width);
                low = glm::min(low, edge);
                high = glm::max(high, edge);
            }
        }
        // `moving`: no wall in front of the camera either.
        add_space({.low = low - glm::vec3{0.0f, kThickness, 0.0f}, .high = high + glm::vec3{0.0f, kThickness, 0.0f},
                   .moving = true});
        advance(0.0f, 0.0f, piece.shift);
        s_.pace = cm(s_.pace * 0.75f);
        via(at(0.1f), s_.pace, Way::Both, true, Wait::None, s_.course.level.loops.size() - 1);
        s_.course.safe_route.back().looped = true;
        s_.course.bold_route.back().looped = true;
        run_flat(5.0f, width + 0.4f); // it may come off to one side
    }

    // Walls right across a lane that rise out of it and sink again.
    void gates()
    {
        const float lane = cm(std::max(sizes_.track, 2.2f));
        constexpr float kDeep = 0.3f;
        constexpr float kSlit = 0.34f;
        constexpr float kHigh = 0.9f;
        const std::uint32_t count = 2 + random_.below(difficulty_ > 2 ? 3 : 2);
        const float apart = random_.between(3.6f, 4.6f);
        const float first = 4.5f;
        const float length = cm(first + (static_cast<float>(count - 1) * apart) + 2.0f);
        float laid = 0.0f;
        for (std::uint32_t i = 0; i <= count; ++i) { // the lane, with a slit for each
            const float slit = i < count ? cm(first + (static_cast<float>(i) * apart) - (kSlit * 0.5f)) : length;
            slab(laid, cm(slit - laid), lane);
            laid = cm(slit + kSlit);
        }
        moving_row(lane, length, count, first, apart, sizes_.sweep_dwell, std::max(sizes_.sweep_leg * 0.35f, 0.26f),
                   [&](float along, Mover mover) {
            mover.position = at(along, 0.0f, -0.02f);
            mover.size = extents(lane, kHigh, kDeep);
            mover.travel = {0.0f, kHigh, 0.0f};
            s_.course.level.movers.push_back(mover);
        });
    }

    // One-armed spinners one after another, on posts beside a lane or down the middle of a wide one, each arm sweeping all of
    // the way past it. They turn equally fast, so the way through opens once a turn: every arm points away from a marble that
    // set off at the right moment.
    void spinner_row()
    {
        constexpr float kFrom = 2.5f;   // m, where it waits
        const bool middle = difficulty_ > 1 && random_.below(3) == 0;
        const float lane = middle ? 4.6f : cm(std::max(sizes_.track * 0.9f, difficulty_ == 5 ? 1.8f : 2.2f));
        const float pace = passing_pace();
        const std::uint32_t count = 3 + random_.below(difficulty_ > 3 ? 3 : 2);
        const float apart = random_.between(4.2f, 5.4f);
        const float first = difficulty_ == 5 ? 7.0f : 6.5f; // to come to it a little sooner or later, too
        const float length = cm(first + (static_cast<float>(count - 1) * apart) + 3.0f);
        const float speed = std::round(sizes_.spinner_speed * random_.between(0.9f, 1.05f));
        const float aside = middle ? random_.sign() * (difficulty_ == 5 ? 1.7f : 1.35f) : 0.0f; // of the way through
        slab(0.0f, length, lane);
        std::vector<Spinner>& spinners = s_.course.level.spinners;
        if (difficulty_ < 5) {
            via(at(0.6f), kCareful);
        }
        wait_at(at(kFrom, aside), spinners.size(), count);
        float side = random_.sign();
        const bool alternate = random_.below(3) != 0;
        SetOff set_off = set_off_from(kFrom, pace);
        for (std::uint32_t i = 0; i < count; ++i) {
            const float along = cm(first + (static_cast<float>(i) * apart));
            const float post = middle ? 0.0f : side * ((lane * 0.5f) + 0.45f);
            if (!middle) {
                slab(along - 0.6f, 1.2f, 1.2f, side * ((lane * 0.5f) + 0.6f));
            }
            // When a marble that set off at 0 s passes it, and the arm's direction then: away from it, roughly.
            const float seconds = set_off.reaches(sizes_.marble, along, pace);
            const glm::vec3 away = (middle ? -aside : side) * side_axis();
            const bool clockwise = random_.below(2) == 0;
            const float then = glm::degrees(std::atan2(-away.z, away.x)) + random_.between(-10.0f, 10.0f);
            const float turned_by = speed * seconds * (clockwise ? -1.0f : 1.0f);
            const float angle = std::round(then - turned_by);
            spinners.push_back({.position = at(along, post),
                                .length = middle ? (difficulty_ == 5 ? 1.9f : 2.1f)
                                : cm(0.45f + (lane * (difficulty_ == 1 ? 0.75f : (difficulty_ == 5 ? 0.75f : 0.95f)))),
                                .speed = speed,
                                .clockwise = clockwise,
                                .angle = angle - (360.0f * std::floor(angle / 360.0f))});
            side = alternate ? -side : side;
        }
        s_.pace = pace;
        via(at(length, aside), pace);
        advance(length);
        s_.speed = speed_past(length);
        run_flat(3.0f, lane); // it may come from the side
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
    Reach reach_;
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

// About when the test driver, which takes a little longer than a careful player, gets to each point of the safe way.
std::vector<float> route_times(const GeneratedCourse& course)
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
    std::vector<float> times(route.size());
    float seconds = 0.0f;
    for (std::size_t i = 1; i < route.size(); ++i) {
        const float metres = glm::distance(route[i - 1].position, route[i].position);
        seconds += metres / std::max((speeds[i - 1] + speeds[i]) * 0.5f, 0.5f);
        // What it waits on average, measured with the driver; to cross something, hardly longer than it takes to stop, and before
        // a row of spinners not even that.
        seconds += route[i].looped ? 1.5f : 0.0f;
        const bool rides = route[i].wait == Wait::Board || route[i].wait == Wait::Leave;
        seconds += rides ? 0.7f : (route[i].pieces > 1 ? -2.5f : 0.0f);
        times[i] = seconds;
    }
    return times;
}

// The ways the track falls along: the safe one at the test driver's times, going round every loop, and the bold one, whose own
// lanes take as long as the safe ones beside them.
Collapse collapse_of(const GeneratedCourse& course)
{
    std::vector<float> times = route_times(course);
    for (std::size_t i = 1; i < times.size(); ++i) {
        times[i] = std::max(times[i], times[i - 1]); // a row of spinners counts as less than its way
    }
    const std::span<const RoutePoint> safe{course.safe_route};
    const std::span<const RoutePoint> bold{course.bold_route};
    // The driver takes steel rails at 9.5 m/s, half as fast again as the rest; a player has to steer to stay on them (playtest).
    constexpr float kRailSlack = 0.5f; // more time there
    float slack = 0.0f;
    for (std::size_t i = 1; i < times.size(); ++i) {
        const float took = times[i] - (times[i - 1] - slack);
        slack += safe[i].section == SectionKind::Wires ? kRailSlack * took : 0.0f;
        times[i] += slack;
    }
    Collapse collapse;
    std::vector<TimedPlace>& way = collapse.ways.emplace_back();
    for (std::size_t i = 0; i < safe.size(); ++i) {
        if (safe[i].looped && i > 0) {
            const Loop& loop = course.level.loops[safe[i].piece];
            constexpr int kRound = 16;
            for (int step = 0; step <= kRound; ++step) {
                const float share = static_cast<float>(step) / static_cast<float>(kRound);
                way.push_back({.position = mm(loop_place(loop, 360.0f * share)),
                               .seconds = std::lerp(times[i - 1], times[i], 0.2f + (0.6f * share))});
            }
        }
        way.push_back({.position = safe[i].position, .seconds = times[i]});
    }
    // Where the two part, up to where they meet again.
    std::size_t met = 0; // the last point of the safe way that is on both
    for (std::size_t i = 1; i < bold.size(); ++i) {
        const auto on_safe = [&](const RoutePoint& point) {
            const auto found = std::ranges::find(safe.subspan(met), point.position, &RoutePoint::position);
            return found == safe.subspan(met).end() ? safe.size()
                                                    : met + static_cast<std::size_t>(found - safe.subspan(met).begin());
        };
        if (const std::size_t same = on_safe(bold[i]); same < safe.size()) {
            met = same;
            continue;
        }
        std::vector<glm::vec3> lane{bold[i - 1].position};
        std::size_t end = i;
        std::size_t meets = safe.size();
        for (; end < bold.size() && meets == safe.size(); ++end) {
            lane.push_back(bold[end].position);
            meets = on_safe(bold[end]);
        }
        float length = 0.0f;
        for (std::size_t j = 1; j < lane.size(); ++j) {
            length += glm::distance(lane[j - 1], lane[j]);
        }
        const float from = times[met];
        const float to = meets < safe.size() ? times[meets] : times.back();
        std::vector<TimedPlace>& aside = collapse.ways.emplace_back();
        float along = 0.0f;
        for (std::size_t j = 0; j < lane.size(); ++j) {
            along += j > 0 ? glm::distance(lane[j - 1], lane[j]) : 0.0f;
            aside.push_back({.position = lane[j], .seconds = std::lerp(from, to, length > 0.0f ? along / length : 0.0f)});
        }
        met = meets < safe.size() ? meets : met;
        i = end - 1;
    }
    return collapse;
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
    constexpr std::uint32_t kMost = 60; // and those that don't fit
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
    const float pace = 5.0f * std::sqrt(sizes.marble.push_top_speed / kPushTopSpeed); // m/s, about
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
    for (; (fitting < kFits && layout < kMost) || !nearest; ++layout) {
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
        course->seconds = route_times(*course).back();
        const float over = course->seconds - wanted;
        // Of those near enough in time, one whose finish isn't far from its start.
        const float beyond = std::max(start_to_finish(*course) - (kFar * pace * course->seconds), 0.0f);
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
    if (valid.difficulty == kMaxCourseDifficulty) { // PLAN 15.4e3: on Insane first
        nearest->level.collapse = collapse_of(*nearest);
        nearest->level.collapse->tuning = {.pace = 0.9f}; // a little slower than the test driver, but it catches up
    }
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
    constexpr std::array<std::string_view, 33> kNames{
        "start", "checkpoint", "ferry", "lift", "spinner", "spinner-row", "sliders", "gates", "disks", "labyrinth",
        "loop", "wires", "long-descent", "halfpipe", "kicker", "hole", "hurdles",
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
