#include "course_generator.hpp"

#include "hash.hpp"
#include "marble.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <utility>

namespace taw {
namespace {

// Everything is laid out in whole centimetres, so the rounding of float arithmetic can't make two machines' courses
// differ, and the files read like hand-made ones.
float cm(float metres) noexcept
{
    return std::round(metres * 100.0f) / 100.0f;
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

// The numbers of one difficulty (GAME_DESIGN §4; metres, slopes as rise over length).
struct Sizes {
    float track;         // the ordinary width
    float bridge;        // a narrow bridge's width
    float gate;          // between a gate's blocks
    float descent;       // slopes: 12, 15, 18, 21, 24 degrees
    float climb;         // 10, 14, 18, 22, 26 degrees
    float landing;       // flat track after a descent, to brake on
    float gap;           // the widest jump; none on the easiest courses
    float obstacle_step; // between a slalom's rows; pegs stand a little closer
    float turn_pad;      // a jog's square corner pads
    int sections_per_rest;
};
constexpr std::array<Sizes, kMaxCourseDifficulty> kSizes{{
    {.track = 3.6f, .bridge = 2.0f, .gate = 1.9f, .descent = 0.21f, .climb = 0.18f, .landing = 3.0f, .gap = 0.0f,
     .obstacle_step = 4.0f, .turn_pad = 3.0f, .sections_per_rest = 1},
    {.track = 3.2f, .bridge = 1.7f, .gate = 1.7f, .descent = 0.27f, .climb = 0.25f, .landing = 2.6f, .gap = 1.0f,
     .obstacle_step = 3.6f, .turn_pad = 2.6f, .sections_per_rest = 2},
    {.track = 2.9f, .bridge = 1.4f, .gate = 1.4f, .descent = 0.32f, .climb = 0.32f, .landing = 2.2f, .gap = 1.4f,
     .obstacle_step = 3.2f, .turn_pad = 2.2f, .sections_per_rest = 2},
    {.track = 2.6f, .bridge = 1.2f, .gate = 1.2f, .descent = 0.38f, .climb = 0.40f, .landing = 1.8f, .gap = 1.7f,
     .obstacle_step = 2.9f, .turn_pad = 2.0f, .sections_per_rest = 3},
    {.track = 2.4f, .bridge = 1.0f, .gate = 1.1f, .descent = 0.44f, .climb = 0.48f, .landing = 1.5f, .gap = 2.0f,
     .obstacle_step = 2.6f, .turn_pad = 1.8f, .sections_per_rest = 4},
}};

struct Extent {
    float metres;
    std::size_t checkpoints;
};
constexpr std::array<Extent, 3> kExtents{
    {{.metres = 50.0f, .checkpoints = 0}, {.metres = 90.0f, .checkpoints = 1}, {.metres = 140.0f, .checkpoints = 2}}};

constexpr float kThickness = 0.3f;
constexpr float kBlockHeight = 0.6f;
constexpr float kBlockDepth = 0.4f;
constexpr float kFinishLength = 5.0f; // of the start pad and finish pad, room on both sides of the line
// The surface stays between these, the start at 0: a fall is over soon anywhere (the kill height lies below the lowest
// piece).
constexpr float kLowest = -9.0f;
constexpr float kHighestClimbStart = -1.5f;
constexpr float kWidest = 6.0f; // jogs turn back towards the middle past this
constexpr float kDrop = 0.8f;   // from a gap's edge to its landing
constexpr float kPegOffset = 0.6f; // either side of the middle: a straight line down it hits every peg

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

// Lays a course section by section. The cursor is the middle of the track's far edge, on the surface: each section starts
// there and moves it on, along -Z and, in a jog, sideways, so a course never crosses itself.
class Builder {
public:
    explicit Builder(const CourseRecipe& recipe)
        : random_{recipe.seed ^ (std::uint32_t{recipe.difficulty} << 24U) ^
                  (static_cast<std::uint32_t>(recipe.length) << 28U)},
          difficulty_{recipe.difficulty}, sizes_{kSizes[recipe.difficulty - 1U]},
          extent_{kExtents[static_cast<std::size_t>(recipe.length)]}
    {
    }

    [[nodiscard]] GeneratedCourse build()
    {
        start();
        int since_rest = 0;
        SectionKind last = SectionKind::Start;
        while (travelled_ < extent_.metres) {
            // Checkpoints split the course evenly, each on a rest pad.
            const std::size_t taken = course_.level.checkpoints.size();
            const float next_checkpoint =
                extent_.metres * static_cast<float>(taken + 1) / static_cast<float>(extent_.checkpoints + 1);
            if (taken < extent_.checkpoints && travelled_ >= next_checkpoint) {
                rest(true);
                since_rest = 0;
                continue;
            }
            if (since_rest >= sizes_.sections_per_rest) {
                rest(false);
                since_rest = 0;
                continue;
            }
            last = pick(last);
            lay(last);
            ++since_rest;
        }
        finish();
        add_overview();
        return std::move(course_);
    }

private:
    [[nodiscard]] bool allowed(SectionKind kind, SectionKind last) const noexcept
    {
        if (kind == last) {
            return false;
        }
        const float y = cursor_.y;
        if (last == SectionKind::Start) { // the first section is an easy one
            return kind == SectionKind::Descent || kind == SectionKind::Bridge || kind == SectionKind::Bump;
        }
        switch (kind) {
        case SectionKind::Descent:
            return y > kLowest + 3.5f && last != SectionKind::Climb;
        case SectionKind::Climb:
            return y < kHighestClimbStart && last != SectionKind::Descent;
        case SectionKind::Gap:
            return sizes_.gap > 0.0f && y > kLowest + kDrop;
        case SectionKind::Pegs:
        case SectionKind::Hole:
        case SectionKind::Jog:
            return difficulty_ >= 2;
        default:
            return true;
        }
    }

    [[nodiscard]] SectionKind pick(SectionKind last) noexcept
    {
        // Descents twice: speed is what the other sections ask about (GAME_DESIGN §4). Jogs twice: without them the
        // course is one straight line.
        constexpr std::array kChoices{SectionKind::Descent, SectionKind::Descent, SectionKind::Climb,
                                      SectionKind::Bridge,  SectionKind::Gate,    SectionKind::Slalom,
                                      SectionKind::Pegs,    SectionKind::Hole,    SectionKind::Gap,
                                      SectionKind::Bump,    SectionKind::Jog,     SectionKind::Jog};
        while (true) { // a bridge or a gate is always allowed after anything else
            const SectionKind kind = kChoices[random_.below(static_cast<std::uint32_t>(kChoices.size()))];
            if (allowed(kind, last)) {
                return kind;
            }
        }
    }

    void lay(SectionKind kind)
    {
        begin(kind);
        switch (kind) {
        case SectionKind::Descent:
            descent();
            break;
        case SectionKind::Climb:
            climb();
            break;
        case SectionKind::Bridge:
            bridge();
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
        case SectionKind::Hole:
            hole();
            break;
        case SectionKind::Gap:
            gap();
            break;
        case SectionKind::Bump:
            bump();
            break;
        case SectionKind::Jog:
            jog();
            break;
        case SectionKind::Start:
        case SectionKind::Rest:
        case SectionKind::Finish:
            break; // laid by build()
        }
    }

    // ---- Pieces, from the cursor ------------------------------------------------------------------------------------

    void begin(SectionKind kind)
    {
        section_ = kind;
        // A view of every section, from about where the player sees it.
        std::vector<View>& views = course_.level.views;
        views.push_back({.name = std::format("{:02}-{}", views.size(), section_name(kind)),
                         .camera = cursor_ + glm::vec3{1.5f, 4.5f, 6.0f},
                         .target = cursor_ + glm::vec3{0.0f, 0.0f, -3.5f},
                         .marble = cursor_ + glm::vec3{0.0f, 0.0f, 0.6f}});
    }

    // A point of the route, `ahead` of the cursor and `side` metres to its right.
    void via(float ahead, float speed, float side = 0.0f)
    {
        course_.route.push_back({.position = cursor_ + glm::vec3{side, 0.0f, -ahead}, .speed = speed, .section = section_});
    }

    // A platform with its near edge `ahead` of the cursor; the cursor stays.
    void slab(float ahead, float length, float width, float side = 0.0f)
    {
        course_.level.platforms.push_back(
            {.position = place(side, ahead + (length * 0.5f)), .size = {cm(width), kThickness, cm(length)}});
    }

    void block(float ahead, float side, const glm::vec3& size)
    {
        course_.level.blocks.push_back({.position = place(side, ahead), .size = size});
    }

    [[nodiscard]] glm::vec3 place(float side, float ahead) const noexcept
    {
        // Half centimetres occur (a middle between two edges), so positions keep millimetres.
        const auto mm = [](float v) { return std::round(v * 1000.0f) / 1000.0f; };
        return {mm(cursor_.x + side), mm(cursor_.y), mm(cursor_.z - ahead)};
    }

    void advance(float length, float rise = 0.0f)
    {
        cursor_.z = cm(cursor_.z - length);
        cursor_.y = cm(cursor_.y + rise);
        travelled_ += length;
    }

    // ---- Sections ---------------------------------------------------------------------------------------------------

    void start()
    {
        cursor_ = {0.0f, 0.0f, 3.0f};
        section_ = SectionKind::Start;
        slab(0.0f, kFinishLength + 1.0f, std::max(sizes_.track, 3.2f));
        course_.level.start = place(0.0f, 1.5f);
        via(1.5f, kCruise);
        advance(kFinishLength + 1.0f);
        via(0.0f, kCruise);
    }

    void rest(bool checkpoint)
    {
        begin(SectionKind::Rest);
        const float length = checkpoint ? 4.0f : random_.between(2.5f, 3.5f);
        slab(0.0f, length, sizes_.track + 0.6f);
        if (checkpoint) {
            const Platform& platform = course_.level.platforms.back();
            course_.level.checkpoints.push_back({.position = platform.position,
                                                 .half_length = platform.size.x * 0.5f,
                                                 .room = platform.size.z * 0.5f});
        }
        via(length * 0.5f, kCruise);
        advance(length);
        via(0.0f, kCruise);
    }

    void descent()
    {
        const float length = random_.between(5.0f, 7.5f);
        const float drop = cm(length * sizes_.descent);
        course_.level.ramps.push_back({.position = place(0.0f, length) - glm::vec3{0.0f, drop, 0.0f},
                                       .width = sizes_.track,
                                       .length = length,
                                       .rise = drop,
                                       .thickness = kThickness,
                                       .direction = Direction::Back});
        advance(length, -drop);
        via(0.0f, kFast);
        slab(0.0f, sizes_.landing, sizes_.track);
        advance(sizes_.landing);
        via(0.0f, kFast);
    }

    void climb()
    {
        const float length = random_.between(3.0f, 5.0f);
        const float rise = cm(length * sizes_.climb);
        // Room to run up: the section before may end in a corner.
        const float approach = random_.between(1.5f, 2.5f);
        slab(0.0f, approach, sizes_.track);
        advance(approach);
        via(0.0f, kFast);
        course_.level.ramps.push_back({.position = place(0.0f, 0.0f),
                                       .width = sizes_.track,
                                       .length = length,
                                       .rise = rise,
                                       .thickness = kThickness,
                                       .direction = Direction::Forward});
        advance(length, rise);
        via(0.0f, kCruise);
        slab(0.0f, 1.5f, sizes_.track);
        advance(1.5f);
        via(0.0f, kCruise);
    }

    void bridge()
    {
        const float length = random_.between(4.0f, 8.0f);
        slab(0.0f, length, sizes_.bridge);
        via(0.0f, kCareful);
        advance(length);
        via(0.0f, kCareful);
    }

    void gate()
    {
        const float width = cm(sizes_.track + 0.8f);
        const std::uint32_t gates = difficulty_ >= 3 ? 1 + random_.below(2) : 1;
        const float spacing = cm(sizes_.obstacle_step + 0.4f);
        const float length = cm(3.0f + (static_cast<float>(gates - 1) * spacing) + 1.5f);
        slab(0.0f, length, width);
        // Off the middle, so a straight line doesn't pass; both walls stay thick enough to see.
        const float most = cm((width * 0.5f) - (sizes_.gate * 0.5f) - 0.4f);
        float side = random_.sign();
        for (std::uint32_t i = 0; i < gates; ++i) {
            const float at = cm(3.0f + (static_cast<float>(i) * spacing));
            const float offset = side * random_.between(most * 0.5f, most);
            const float left_wall = cm(offset - (sizes_.gate * 0.5f) + (width * 0.5f));
            const float right_wall = cm((width * 0.5f) - offset - (sizes_.gate * 0.5f));
            block(at, (left_wall - width) * 0.5f, {left_wall, kBlockHeight, kBlockDepth});
            block(at, (width - right_wall) * 0.5f, {right_wall, kBlockHeight, kBlockDepth});
            via(at - 0.9f, kCareful, offset);
            via(at + 0.5f, kCareful, offset);
            side = -side;
        }
        advance(length);
        via(0.0f, kCruise);
    }

    void slalom()
    {
        const float width = cm(sizes_.track + 0.6f);
        const float lane = cm(sizes_.gate + 0.25f);
        const std::uint32_t rows = 2 + random_.below(difficulty_ >= 3 ? 3 : 2);
        const float length = cm(2.5f + (static_cast<float>(rows - 1) * sizes_.obstacle_step) + 2.0f);
        slab(0.0f, length, width);
        float side = random_.sign(); // the open side
        for (std::uint32_t i = 0; i < rows; ++i) {
            const float at = cm(2.5f + (static_cast<float>(i) * sizes_.obstacle_step));
            block(at, -side * lane * 0.5f, {cm(width - lane), kBlockHeight, kBlockDepth});
            const float open = side * (width - lane) * 0.5f;
            via(at - 0.5f, kCareful, open);
            via(at + 0.5f, kCareful, open);
            side = -side;
        }
        advance(length);
        via(0.0f, kCruise);
    }

    void pegs()
    {
        const float width = cm(std::max(sizes_.track + 0.8f, 3.4f));
        const float step = cm(sizes_.obstacle_step - 0.4f);
        const std::uint32_t count = 3 + random_.below(3);
        const float length = cm(2.0f + (static_cast<float>(count - 1) * step) + 1.5f);
        slab(0.0f, length, width);
        float side = random_.sign();
        for (std::uint32_t i = 0; i < count; ++i) {
            const float at = cm(2.0f + (static_cast<float>(i) * step));
            course_.level.pegs.push_back({.position = place(side * kPegOffset, at)});
            via(at, kCareful, -side * 0.4f);
            side = -side;
        }
        advance(length);
        via(0.0f, kCruise);
    }

    // A platform with a hole: a ledge as wide as a bridge on one side, a narrower, straighter one on the other.
    void hole()
    {
        const float safe = cm(std::max(sizes_.bridge, 1.1f));
        const float risky = 0.95f;
        const float hole_width = random_.between(1.0f, 1.4f);
        const float hole_length = random_.between(1.5f, 3.0f);
        const float width = cm(safe + hole_width + risky);
        const float side = random_.sign(); // of the safe ledge
        const float before = 2.0f;
        slab(0.0f, before, width);
        const float safe_middle = side * (width - safe) * 0.5f;
        slab(before, hole_length, safe, safe_middle);
        slab(before, hole_length, risky, -side * (width - risky) * 0.5f);
        slab(before + hole_length, 1.5f, width);
        via(before - 0.4f, kSlow, safe_middle);
        via(before + hole_length + 0.4f, kSlow, safe_middle);
        advance(before + hole_length + 1.5f);
        via(0.0f, kCruise);
    }

    void gap()
    {
        const float across = random_.between(sizes_.gap * 0.75f, sizes_.gap);
        const float fall_seconds = std::sqrt(2.0f * kDrop / 9.81f);
        const float needed = across / fall_seconds;
        // Reachable from a standstill on the pad itself, so stopping before the jump never strands the marble.
        const float length = cm(run_up(needed * 1.15f) + 1.0f);
        slab(0.0f, length, sizes_.track);
        via(length - 0.1f, std::min((needed * 1.2f) + 0.4f, kFast));
        advance(length + across, -kDrop);
        // Long enough to land on at any speed, and to brake.
        const float landing = cm((kPushTopSpeed * fall_seconds) - across + 2.5f);
        slab(0.0f, landing, sizes_.track + 0.4f);
        via(1.0f, kFast);
        advance(landing);
        via(0.0f, kCruise);
    }

    void bump()
    {
        const std::uint32_t bumps = 1 + random_.below(3);
        const float length = cm(2.0f + (static_cast<float>(bumps - 1) * 2.0f) + 1.5f);
        const float width = cm((sizes_.track + sizes_.bridge) * 0.5f);
        slab(0.0f, length, width);
        for (std::uint32_t i = 0; i < bumps; ++i) {
            block(2.0f + (static_cast<float>(i) * 2.0f), 0.0f, {width, 0.18f, 0.3f});
        }
        via(0.0f, kCruise);
        advance(length);
        via(0.0f, kCruise);
    }

    // Two corner pads and a bridge across between them.
    void jog()
    {
        const float pad = sizes_.turn_pad;
        const float across = random_.between(2.0f, 4.5f);
        const float width = cm(std::max(sizes_.bridge + 0.2f, 1.2f));
        const float sign = cursor_.x > kWidest ? -1.0f : cursor_.x < -kWidest ? 1.0f : random_.sign();
        const float shift = sign * (pad + across);
        slab(0.0f, pad, pad);
        course_.level.platforms.push_back(
            {.position = place(shift * 0.5f, pad * 0.5f), .size = {across, kThickness, width}});
        slab(0.0f, pad, pad, shift);
        via(pad * 0.5f, kCorner);
        via(pad * 0.5f, kCorner, shift);
        cursor_.x = cm(cursor_.x + shift);
        travelled_ += std::abs(shift);
        advance(pad);
        via(0.0f, kCareful);
    }

    void finish()
    {
        begin(SectionKind::Finish);
        slab(0.0f, kFinishLength, sizes_.track + 0.2f);
        const Platform& platform = course_.level.platforms.back();
        course_.level.goal = {.position = platform.position,
                              .half_length = platform.size.x * 0.5f,
                              .room = platform.size.z * 0.5f};
        via(kFinishLength * 0.5f, kCruise);
        advance(kFinishLength);
        via(0.2f, kCruise);
    }

    // The whole course from its side.
    void add_overview()
    {
        const glm::vec3 middle = cursor_ * 0.5f;
        const float length = std::abs(cursor_.z);
        course_.level.views.insert(course_.level.views.begin(),
                                   View{.name = "overview",
                                        .camera = middle + glm::vec3{length * 0.6f, length * 0.5f, length * 0.35f},
                                        .target = middle,
                                        .marble = course_.level.start});
    }

    // The route's speeds (m/s): what a careful player manages, not the fastest line.
    static constexpr float kFast = 6.0f;
    static constexpr float kCruise = 4.5f;
    static constexpr float kCareful = 3.0f;
    static constexpr float kSlow = 2.2f;
    static constexpr float kCorner = 1.4f;

    Random random_;
    std::uint8_t difficulty_;
    Sizes sizes_;
    Extent extent_;
    GeneratedCourse course_;
    glm::vec3 cursor_{0.0f};
    float travelled_ = 0.0f;
    SectionKind section_ = SectionKind::Start;
};

constexpr std::array<std::string_view, 3> kLengthNames{"short", "medium", "long"};

} // namespace

GeneratedCourse generate_course(const CourseRecipe& recipe)
{
    CourseRecipe valid = recipe;
    valid.difficulty = std::clamp<std::uint8_t>(recipe.difficulty, 1, kMaxCourseDifficulty);
    GeneratedCourse course = Builder{valid}.build();
    course.level.name = course_name(valid);
    course.level.difficulty = valid.difficulty;
    return course;
}

std::string_view length_name(CourseLength length) noexcept
{
    return kLengthNames[static_cast<std::size_t>(length)];
}

std::optional<CourseLength> parse_length(std::string_view text) noexcept
{
    for (std::size_t i = 0; i < kLengthNames.size(); ++i) {
        if (text == kLengthNames[i]) {
            return static_cast<CourseLength>(i);
        }
    }
    return std::nullopt;
}

std::string_view section_name(SectionKind section) noexcept
{
    constexpr std::array<std::string_view, 13> kNames{"start", "rest", "descent", "climb", "bridge", "gate", "slalom",
                                                      "pegs",  "hole", "gap",     "bump",  "jog",    "finish"};
    return kNames[static_cast<std::size_t>(section)];
}

std::string course_name(const CourseRecipe& recipe)
{
    return std::format("Random {} · {} · {}", recipe.difficulty, length_name(recipe.length), recipe.seed);
}

} // namespace taw
