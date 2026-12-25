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
    float slope;         // of descents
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
};
constexpr std::array<Sizes, kMaxCourseDifficulty> kSizes{{
    {.track = 3.2f, .bridge = 1.8f, .plank = 0.9f, .gate = 1.7f, .slope = 0.25f, .gap = 1.0f, .obstacle_step = 3.6f,
     .corner = 3.4f, .shuttle_width = 2.8f, .shuttle_dwell = 1.4f, .shuttle_leg = 2.2f, .ride_dwell = 1.8f, .ride_leg = 2.6f,
     .spinner_speed = 50.0f, .checkpoints = 1},
    {.track = 2.8f, .bridge = 1.5f, .plank = 0.7f, .gate = 1.45f, .slope = 0.30f, .gap = 1.3f, .obstacle_step = 3.2f,
     .corner = 3.0f, .shuttle_width = 2.6f, .shuttle_dwell = 1.2f, .shuttle_leg = 1.9f, .ride_dwell = 1.7f, .ride_leg = 2.5f,
     .spinner_speed = 55.0f, .checkpoints = 1},
    {.track = 2.4f, .bridge = 1.25f, .plank = 0.55f, .gate = 1.25f, .slope = 0.36f, .gap = 1.7f, .obstacle_step = 2.9f,
     .corner = 2.6f, .shuttle_width = 2.3f, .shuttle_dwell = 0.9f, .shuttle_leg = 1.7f, .ride_dwell = 1.6f, .ride_leg = 2.4f,
     .spinner_speed = 65.0f, .checkpoints = 2},
    {.track = 2.2f, .bridge = 1.1f, .plank = 0.45f, .gate = 1.15f, .slope = 0.42f, .gap = 2.0f, .obstacle_step = 2.6f,
     .corner = 2.4f, .shuttle_width = 2.0f, .shuttle_dwell = 0.7f, .shuttle_leg = 1.5f, .ride_dwell = 1.4f, .ride_leg = 2.3f,
     .spinner_speed = 80.0f, .checkpoints = 2},
    {.track = 2.0f, .bridge = 1.0f, .plank = 0.38f, .gate = 1.1f, .slope = 0.46f, .gap = 2.2f, .obstacle_step = 2.4f,
     .corner = 2.2f, .shuttle_width = 1.8f, .shuttle_dwell = 0.55f, .shuttle_leg = 1.4f, .ride_dwell = 1.3f, .ride_leg = 2.2f,
     .spinner_speed = 95.0f, .checkpoints = 3},
}};

// What a course of each difficulty is made of, in a random order: difficulty is mostly this, not widths, since static
// track can be crawled whatever its width (GAME_DESIGN §4).
constexpr std::array kVeryEasy{SectionKind::Descent, SectionKind::Descent, SectionKind::Bump, SectionKind::Bridge,
                               SectionKind::Slalom,  SectionKind::Fork,    SectionKind::Gate,
                               SectionKind::Plank};
constexpr std::array kEasy{SectionKind::Descent, SectionKind::Descent, SectionKind::Gap,    SectionKind::Shuttle,
                           SectionKind::Fork,    SectionKind::Fork,    SectionKind::Slalom, SectionKind::Pegs,
                           SectionKind::Plank,   SectionKind::Plank};
constexpr std::array kIntermediate{SectionKind::Descent, SectionKind::PegDescent, SectionKind::Gap,
                                   SectionKind::Shuttle, SectionKind::Spinner,    SectionKind::Lift,
                                   SectionKind::Ferry,   SectionKind::Fork,       SectionKind::Fork,
                                   SectionKind::Slalom,  SectionKind::Gate,       SectionKind::Plank,
                                   SectionKind::Plank};
constexpr std::array kExpert{SectionKind::PegDescent, SectionKind::PegDescent, SectionKind::Gap,     SectionKind::Gap,
                             SectionKind::Shuttle,    SectionKind::Shuttle,    SectionKind::Spinner, SectionKind::Lift,
                             SectionKind::Ferry,      SectionKind::Fork,       SectionKind::Fork,    SectionKind::Gate,
                             SectionKind::Slalom,     SectionKind::Plank,      SectionKind::Plank};
constexpr std::array kInsane{SectionKind::PegDescent, SectionKind::PegDescent, SectionKind::PegDescent, SectionKind::Gap,
                             SectionKind::Gap,        SectionKind::Shuttle,    SectionKind::Shuttle,    SectionKind::Shuttle,
                             SectionKind::Spinner,    SectionKind::Spinner,    SectionKind::Lift,       SectionKind::Ferry,
                             SectionKind::Fork,       SectionKind::Fork,       SectionKind::Gate,       SectionKind::Slalom,
                             SectionKind::Plank,      SectionKind::Plank,      SectionKind::Plank};
constexpr std::array<std::span<const SectionKind>, kMaxCourseDifficulty> kContents{kVeryEasy, kEasy, kIntermediate, kExpert,
                                                                                   kInsane};

constexpr float kThickness = 0.3f;
constexpr float kBlockHeight = 0.6f;
constexpr float kBlockDepth = 0.4f;
constexpr float kPegOffset = 0.6f;   // either side of the middle: a straight line down it hits every peg
constexpr float kGapDrop = 0.8f;     // from a gap's edge to its landing
constexpr float kForkDrop = 2.6f;    // from a fork's hole to the path below
constexpr float kMostSideways = 16.0f; // a course stays this near its start line sideways, so it folds instead of leaving


// New track keeps this far from older track beside it, or this far above or below it.
constexpr float kBeside = 0.9f;
constexpr float kAbove = 2.5f;

// Falling off must never skip a section (a course folds, so later track can lie below or beside earlier track): a piece
// two or more sections on stays out of reach of a marble leaving at kLeaveSpeed. Reaching the next section early is
// fine: a small shortcut (HANDBOOK G-099).
constexpr float kLeaveSpeed = kPushTopSpeed;
constexpr float kHop = 0.25f;         // m, how much higher than the edge it may be: a bump, or its round underside
constexpr float kLandingEdge = 0.5f; // m, how far short of a piece its middle can be and still climb onto its edge

// The route's speeds (m/s): what a careful player manages, not the fastest line.
constexpr float kFast = 6.0f;
constexpr float kCruise = 4.0f;
constexpr float kCareful = 2.6f;
constexpr float kPlankSpeed = 2.0f;
constexpr float kCorner = 1.6f;
constexpr float kDropSpeed = 1.3f;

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

// A piece's space: the box it takes (a mover's, all along its travel) and how its top slopes along X or Z.
struct Space {
    glm::vec3 low{0.0f};
    glm::vec3 high{0.0f};
    glm::vec3 rise{0.0f}; // per metre along x and z (one of them, or none), from the corner where the top is lowest
    std::size_t unit = 0;      // the section it belongs to, counting corners
    std::uint32_t section = 0; // the same, not counting corners and checkpoints
    bool moving = false;       // a mover's whole travel: kept clear, but not a wall in front of the camera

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

// Whether a marble rolling off `from` at kLeaveSpeed, steering on in the air, can come down on `to`. Track between them
// that would stop it is ignored.
bool can_fall_onto(const Space& from, const Space& to) noexcept
{
    const auto reaches = [](const Bounds& a, const Bounds& b) {
        const float drop = a.max.y - b.min.y + kHop;
        if (drop <= 0.0f) {
            return false;
        }
        const float seconds = std::sqrt(2.0f * drop / 9.81f);
        const float reach = (kLeaveSpeed * seconds) + (0.5f * kAssistAcceleration * seconds * seconds) + kLandingEdge;
        const float x = std::max({a.min.x - b.max.x, b.min.x - a.max.x, 0.0f});
        const float z = std::max({a.min.z - b.max.z, b.min.z - a.max.z, 0.0f});
        return (x * x) + (z * z) < reach * reach;
    };
    const auto parts = [](const Space& space) { return space.rise == glm::vec3{0.0f} ? 1 : 8; };
    // The whole pieces first: most are far apart.
    if (!reaches({.min = from.low, .max = from.high}, {.min = to.low, .max = to.high})) {
        return false;
    }
    for (int i = 0; i < parts(from); ++i) {
        for (int j = 0; j < parts(to); ++j) {
            if (reaches(top_part(from, i, parts(from)), top_part(to, j, parts(to)))) {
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
    glm::vec3 cursor{0.0f};         // the middle of the track's far edge, on the surface
    Direction heading = Direction::Forward;
    std::size_t units = 0;
    std::uint32_t sections = 0;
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
    // `dropped`: how many of the difficulty's sections to leave out.
    Builder(const CourseRecipe& recipe, std::uint32_t seed, std::size_t dropped)
        : random_{seed}, difficulty_{recipe.difficulty}, sizes_{kSizes[recipe.difficulty - 1U]}, dropped_{dropped}
    {
    }

    // None when the layout ran into itself with no way on.
    [[nodiscard]] std::optional<GeneratedCourse> build()
    {
        start();
        const std::span<const SectionKind> contents = kContents[difficulty_ - 1U];
        std::vector<SectionKind> left{contents.begin(), contents.end()};
        const std::size_t count = left.size() - std::min(dropped_, left.size() - 1);
        SectionKind last = SectionKind::Start;
        int straight = 0; // sections since the last turn
        for (std::size_t laid = 0; laid < count; ++laid) {
            const std::size_t checkpoints = s_.course.level.checkpoints.size();
            if (checkpoints < sizes_.checkpoints && laid >= ((checkpoints + 1) * count) / (sizes_.checkpoints + 1) &&
                !attempt([&] { checkpoint(); })) {
                return std::nullopt;
            }
            bool placed = false;
            for (int tries = 0; tries < 30 && !placed; ++tries) {
                const std::size_t pick = random_.below(static_cast<std::uint32_t>(left.size()));
                const SectionKind kind = left[pick];
                const bool repeated = kind == last && tries < 15;
                if (repeated || (last == SectionKind::Start && !gentle(kind))) {
                    continue;
                }
                const bool turn = laid > 0 && (straight >= 2 || random_.below(4) != 0);
                const float side = random_.sign();
                placed = attempt([&] {
                    if (turn) {
                        corner(side);
                    }
                    lay(kind);
                });
                if (placed) {
                    left.erase(left.begin() + static_cast<std::ptrdiff_t>(pick));
                    last = kind;
                    straight = turn || kind == SectionKind::Fork ? 0 : straight + 1; // a fork turns by itself
                }
            }
            if (!placed) {
                return std::nullopt;
            }
        }
        if (!attempt([&] { finish(); })) {
            return std::nullopt;
        }
        add_overview();
        return std::move(s_.course);
    }

private:
    // The first section shows the controls before anything can go wrong fast.
    [[nodiscard]] static bool gentle(SectionKind kind) noexcept
    {
        return kind == SectionKind::Descent || kind == SectionKind::Slalom || kind == SectionKind::Gate ||
               kind == SectionKind::Bridge || kind == SectionKind::Bump;
    }

    // Lays something and keeps it only if it fits.
    template <class Lay>
    [[nodiscard]] bool attempt(const Lay& lay)
    {
        State before = s_;
        lay();
        if (fits(before)) {
            return true;
        }
        s_ = std::move(before);
        return false;
    }

    [[nodiscard]] bool fits(const State& before) const noexcept
    {
        for (std::size_t i = before.spaces.size(); i < s_.spaces.size(); ++i) {
            const Space& space = s_.spaces[i];
            if (space.low.x < -kMostSideways || space.high.x > kMostSideways) {
                return false;
            }
            for (std::size_t j = 0; j < before.spaces.size(); ++j) {
                const Space& other = s_.spaces[j];
                // Pieces that join, and those round a corner from each other, may touch but not overlap.
                const bool joined = other.unit + 2 >= space.unit;
                const float beside = joined ? -0.02f : kBeside;
                const bool near = space.low.x < other.high.x + beside && other.low.x < space.high.x + beside &&
                                  space.low.z < other.high.z + beside && other.low.z < space.high.z + beside;
                if (near && space.low.y < other.high.y + kAbove && other.low.y < space.high.y + kAbove) {
                    return false;
                }
                if (space.section >= other.section + 2 && can_fall_onto(other, space)) {
                    return false;
                }
            }
        }
        for (std::size_t i = 0; i < s_.watched.size(); ++i) {
            // Old places against the new pieces, new ones against all.
            const std::size_t from = i < before.watched.size() ? before.spaces.size() : 0;
            if (hidden(s_.watched[i], std::span{s_.spaces}.subspan(from))) {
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
            ride(random_.sign() * random_.between(2.6f, 3.4f), 0.0f);
            break;
        case SectionKind::Lift:
            ride(0.0f, random_.between(1.8f, 2.4f));
            break;
        case SectionKind::Spinner:
            spinner();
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

    enum class Way : std::uint8_t { Both, Safe, Bold };

    // A point of the route; `seen`: the camera must see the marble there and on the way there.
    void via(const glm::vec3& position, float speed, Way way = Way::Both, bool seen = true, Wait wait = Wait::None,
             std::size_t piece = 0)
    {
        const RoutePoint point{.position = position, .speed = speed, .section = section_, .wait = wait,
                               .piece = static_cast<std::uint32_t>(piece)};
        std::vector<RoutePoint>& route = way == Way::Bold ? s_.course.bold_route : s_.course.safe_route;
        if (seen) {
            s_.watched.push_back(position);
            if (!route.empty()) {
                s_.watched.push_back((position + route.back().position) * 0.5f);
            }
        }
        route.push_back(point);
        if (way == Way::Both) {
            s_.course.bold_route.push_back(point);
        }
    }

    void take_space(const glm::vec3& top_centre, const glm::vec3& size, const glm::vec3& travel = {})
    {
        const glm::vec3 half{size.x * 0.5f, 0.0f, size.z * 0.5f};
        const glm::vec3 low = top_centre - half - glm::vec3{0.0f, size.y, 0.0f};
        const glm::vec3 high = top_centre + half;
        s_.spaces.push_back({.low = glm::min(low, low + travel), .high = glm::max(high, high + travel), .unit = s_.units,
                             .section = s_.sections, .moving = travel != glm::vec3{0.0f}});
    }

    // A platform whose near edge is `ahead` of the cursor.
    void slab(float ahead, float length, float width, float side = 0.0f, float up = 0.0f)
    {
        const glm::vec3 size = extents(cm(width), kThickness, cm(length));
        const glm::vec3 position = at(ahead + (length * 0.5f), side, up);
        s_.course.level.platforms.push_back({.position = position, .size = size});
        s_.course.platform_sections.push_back(s_.sections);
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
        const glm::vec3 half = extents(width, 0.0f, length) * 0.5f;
        const glm::vec3 centre = at(ahead + (length * 0.5f), side, up);
        s_.spaces.push_back({.low = centre - half - glm::vec3{0.0f, drop + kThickness, 0.0f},
                             .high = centre + half,
                             .rise = ahead_axis() * (-drop / length),
                             .unit = s_.units, .section = s_.sections});
    }

    void block(float ahead, float side, float width, float height, float depth)
    {
        s_.course.level.blocks.push_back({.position = at(ahead, side), .size = extents(cm(width), height, depth)});
    }

    // A low wall along the edge of a pad, `length` long, across the course or along it.
    void wall(const glm::vec3& position, float length, bool across)
    {
        const bool along_z = (s_.heading == Direction::Forward || s_.heading == Direction::Back) != across;
        s_.course.level.rails.push_back({.position = position, .length = length, .height = 0.4f, .width = 0.12f,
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

    // A square pad, left by the side `side` points to. The easier courses have low walls to roll against.
    void corner(float side)
    {
        begin(SectionKind::Corner);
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
        via(s_.cursor, kCareful);
    }

    void checkpoint()
    {
        begin(SectionKind::Checkpoint);
        slab(0.0f, 3.4f, sizes_.track + 0.6f);
        s_.course.level.checkpoints.push_back(line());
        via(at(1.7f), kCruise);
        advance(3.4f);
        via(at(0.0f), kCruise);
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
        const float ramp_width = std::min(sizes_.track, pad);
        ramp_down(0.0f, aside, drop_aside, ramp_width);
        via(at(aside, 0.0f, -drop_aside), kCorner, Way::Safe);
        slab(aside, pad, pad, 0.0f, -drop_aside);
        via(at(aside + (pad * 0.5f), 0.0f, -drop_aside), kCorner, Way::Safe);
        // And back.
        s_.cursor = at(aside + (pad * 0.5f), side * pad * 0.5f, -drop_aside);
        s_.heading = turned(s_.heading, side);
        ramp_down(0.0f, back_length, drop_back, ramp_width);
        via(at(back_length, 0.0f, -drop_back), kCorner, Way::Safe);
        // On from the meeting pad, away from the hole.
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

    void finish()
    {
        begin(SectionKind::Finish);
        slab(0.0f, 5.0f, sizes_.track + 0.6f);
        s_.course.level.goal = line();
        via(at(2.5f), kCruise);
        via(at(4.6f), kCruise);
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
    State s_;
    SectionKind section_ = SectionKind::Start;
};

} // namespace

GeneratedCourse generate_course(const CourseRecipe& recipe)
{
    const CourseRecipe valid{.difficulty = std::clamp<std::uint8_t>(recipe.difficulty, 1, kMaxCourseDifficulty),
                             .seed = recipe.seed};
    // A layout that ran into itself is dropped and the next one tried, with a section fewer after every kTries, so a
    // course always comes out of it.
    constexpr std::uint32_t kTries = 1000;
    for (std::uint32_t layout = 0;; ++layout) {
        const std::uint32_t seed = hash32(valid.seed ^ (std::uint32_t{valid.difficulty} << 24U)) + (layout * 0x632be5abU);
        if (std::optional<GeneratedCourse> course = Builder{valid, seed, layout / kTries}.build()) {
            course->level.name = course_name(valid);
            course->level.difficulty = valid.difficulty;
            course->layouts = layout + 1;
            course->dropped = layout / kTries;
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
    constexpr std::array<std::string_view, 18> kNames{
        "start", "corner", "checkpoint", "descent", "peg-descent", "bridge", "plank",   "gate",    "slalom",
        "pegs",  "gap",    "bump",       "fork",    "shuttle",     "ferry",  "lift",    "spinner", "finish"};
    return kNames[static_cast<std::size_t>(section)];
}

std::string course_name(const CourseRecipe& recipe)
{
    return std::format("Random {} · {}", recipe.difficulty, recipe.seed);
}

} // namespace taw
