#include "course_driver.hpp"

#include "bumper.hpp"
#include "marble.hpp"

#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <format>
#include <iterator>
#include <limits>
#include <span>
#include <thread>
#include <utility>
#include <vector>

namespace taw {
namespace {

constexpr float kDt = 1.0f / 240.0f; // the game's tick
constexpr double kTimeLimit = 240.0;
// How hard the driver counts on braking (m/s^2): well below what the marble can do, on a descent too.
constexpr float kBraking = 2.0f;
constexpr float kSteering = 2.5f; // push per m/s of wrong velocity
constexpr float kFallen = 5.0f; // m below all of the route near it: it won't land any more
constexpr std::uint32_t kTries = 200; // to get past one place

glm::vec2 ground_plane(const glm::vec3& v) noexcept
{
    return {v.x, v.z};
}

bool is_spinner(SectionKind section) noexcept
{
    return section == SectionKind::Spinner || section == SectionKind::SpinnerRow || section == SectionKind::SkippingRope;
}

// Movers in the way, not ones to ride.
bool is_obstacle(SectionKind section) noexcept
{
    return section == SectionKind::Sliders || section == SectionKind::Gates;
}

// How it drives for a while, to get past a place where it fell: as a player tries again a little differently.
struct Manner {
    float pace = 1.0f;  // times the route's speeds
    float aside = 0.0f; // m, to the right of the route
    float late = 0.0f;  // m, how far past a point to jump at it jumps, or before it
    float hold = 0.0f;  // s, it first holds back for, so what moves ahead has turned further when it gets there
};

// The `attempt`th other way to drive. Every second time it only hesitates and then goes on as the route says, as what turns or
// slides one after another opens for a marble at that pace; else it is slower, faster, to one side, jumping sooner or later, and
// mixtures of them.
Manner manner_of(std::uint32_t attempt) noexcept
{
    constexpr std::array kPaces{0.92f, 1.08f, 0.84f, 1.16f, 0.75f, 1.0f, 1.25f, 0.65f, 0.96f, 1.04f, 0.88f};
    constexpr std::array kAsides{0.0f, 0.0f, 0.15f, -0.15f, 0.0f, 0.3f, -0.3f};
    constexpr std::array kLates{0.0f, 0.15f, -0.25f, 0.0f, -0.6f};
    constexpr std::array kHolds{0.3f, 0.6f, 0.9f, 0.15f, 0.45f, 0.75f, 1.05f, 1.2f};
    if (attempt % 2 == 1) {
        return {.hold = kHolds.at((attempt / 2) % kHolds.size())};
    }
    const std::uint32_t other = attempt / 2;
    const std::uint32_t round = other / 5; // each from all the places to go back to
    return {.pace = kPaces.at(round % kPaces.size()), .aside = kAsides.at(other % kAsides.size()),
            .late = kLates.at((other + round) % kLates.size())};
}

// The route as the driver follows it: which leg it is on, where to go and how fast from there, and when to wait.
class Follower {
public:
    Follower(const Level& level, std::span<const RoutePoint> route) : level_{&level}, route_{route} {}

    // From `now` seconds of run time on.
    void drive(const Manner& manner, double now) noexcept
    {
        manner_ = manner;
        hold_until_ = now + static_cast<double>(manner.hold);
    }
    [[nodiscard]] std::size_t leg() const noexcept { return leg_; }

    // The velocity to have at `position`, moving at `speed`, at `now` seconds of run time.
    [[nodiscard]] glm::vec2 wanted(const glm::vec2& position, float speed, double now)
    {
        now_ = now;
        // On to the next leg once this one's end is passed, unless there is something to wait for there.
        while (leg_ + 2 < route_.size() && !waiting_at(leg_ + 1) && along(position) >= leg_length(leg_)) {
            ++leg_;
            if (route_[leg_].jump && jumped_ != leg_) {
                jump_at_ = leg_;
            }
        }
        // Early while still on the leg to that point, late once past it.
        if (jump_at_ != 0 && glm::dot(position - place(jump_at_), direction(jump_at_ - 1)) >= std::max(manner_.late, 0.0f)) {
            jump_at_ = 0;
            jump_ = true;
        }
        if (manner_.late < 0.0f && route_[leg_ + 1].jump && jumped_ != leg_ + 1 && !waiting_at(leg_ + 1) &&
            along(position) >= leg_length(leg_) + manner_.late) {
            jumped_ = leg_ + 1;
            jump_ = true;
        }
        if (waiting_at(leg_ + 1)) {
            const glm::vec2 way = place(leg_ + 1) - position;
            const float distance = glm::length(way);
            if (distance < 0.35f && speed < 0.6f && clear_from(leg_ + 1)) {
                released_ = ++leg_;
                jump_ = jump_ || route_[leg_].jump;
            } else {
                const float target =
                    std::min({route_[leg_ + 1].speed, std::sqrt(2.0f * kBraking * distance), 3.0f * distance});
                return distance > 1e-3f ? way * (target / distance) : glm::vec2{0.0f};
            }
        }
        const float here = std::clamp(along(position), 0.0f, leg_length(leg_));
        // As fast as the leg allows, and slow enough to brake for every point ahead.
        float target = route_[leg_ + 1].speed * manner_.pace;
        float distance = leg_length(leg_) - here;
        for (std::size_t i = leg_ + 1; i < route_.size(); ++i) {
            if (route_[i].looped) {
                break; // what comes after it can wait
            }
            const float limit = waiting_at(i) ? 0.0f : route_[i].speed * manner_.pace;
            target = std::min(target, std::max(std::sqrt((limit * limit) + (2.0f * kBraking * distance)), 0.3f));
            distance += i + 1 < route_.size() ? leg_length(i) : 0.0f;
        }
        if (now < hold_until_) {
            target = std::min(target, 0.5f);
        }
        // Steer for a point on the route a little ahead, further at speed, but never past a place to wait,
        // nor to the way on from a loop, which is beside the way in: turning to it would cost the speed that gets it round.
        float ahead = here + 0.35f + (0.2f * speed);
        std::size_t leg = leg_;
        while (leg + 2 < route_.size() && ahead > leg_length(leg) && !waiting_at(leg + 1) && !route_[leg + 2].looped) {
            ahead -= leg_length(leg);
            ++leg;
        }
        const glm::vec2 to = direction(leg);
        const glm::vec2 way = place(leg) + (to * ahead) + (glm::vec2{-to.y, to.x} * manner_.aside) - position;
        const float length = glm::length(way);
        return length > 1e-3f ? way * (target / length) : glm::vec2{0.0f};
    }

    // On the way round a loop: how to push there, only sideways, as pushing ahead would brake it upside down.
    [[nodiscard]] std::optional<glm::vec2> round_loop(const glm::vec3& centre, const glm::vec3& velocity)
    {
        if (!route_[leg_ + 1].looped) {
            turned_ = 0.0f;
            return std::nullopt;
        }
        const Loop& loop = level_->loops[route_[leg_ + 1].piece];
        const glm::vec3 right = glm::normalize(loop_place(loop, 0.0f, 1.0f) - loop_place(loop, 0.0f));
        const glm::vec3 ahead = glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, right);
        const glm::vec3 from = centre - loop.position;
        const float angle = glm::degrees(std::atan2(glm::dot(from, ahead), loop.radius - from.y));
        turned_ += angle - turned_ - (360.0f * std::round((angle - turned_) / 360.0f));
        if (turned_ > 350.0f) {
            ++leg_;
            return std::nullopt;
        }
        const float off = glm::dot(loop_place(loop, std::clamp(turned_ + 20.0f, 0.0f, 360.0f)) - centre, right);
        return ground_plane(right) * std::clamp((3.0f * off) - (1.2f * glm::dot(velocity, right)), -1.0f, 1.0f);
    }

    // The lowest of the route's next few points.
    [[nodiscard]] float lowest_ahead() const noexcept
    {
        float lowest = route_[leg_].position.y;
        for (std::size_t i = leg_ + 1; i < std::min(leg_ + 6, route_.size()); ++i) {
            lowest = std::min(lowest, route_[i].position.y);
        }
        return lowest;
    }
    [[nodiscard]] SectionKind section() const noexcept { return route_[leg_ + 1].section; }
    // Whether it passed a point to jump at since the last call.
    [[nodiscard]] bool take_jump() noexcept { return std::exchange(jump_, false); }

private:
    [[nodiscard]] bool waiting_at(std::size_t i) const noexcept { return route_[i].wait != Wait::None && i > released_; }

    // A point on a ride moves with it.
    [[nodiscard]] glm::vec2 place(std::size_t i) const
    {
        const RoutePoint& point = route_[i];
        const glm::vec3 moved = point.wait == Wait::Leave ? mover_offset(level_->movers[point.piece], now_) : glm::vec3{0.0f};
        return ground_plane(point.position + moved);
    }
    [[nodiscard]] float leg_length(std::size_t leg) const { return glm::distance(place(leg), place(leg + 1)); }
    [[nodiscard]] glm::vec2 direction(std::size_t leg) const
    {
        const glm::vec2 way = place(leg + 1) - place(leg);
        const float length = glm::length(way);
        return length > 1e-4f ? way / length : glm::vec2{0.0f};
    }
    [[nodiscard]] float along(const glm::vec2& position) const
    {
        return glm::dot(position - place(leg_), direction(leg_));
    }

    // Whether setting off now from the wait at route point `i` gets past what is waited for.
    [[nodiscard]] bool clear_from(std::size_t i) const
    {
        const RoutePoint& point = route_[i];
        const auto parked = [&](const glm::vec3& offset, float seconds) {
            const Mover& mover = level_->movers[point.piece];
            return glm::distance(mover_offset(mover, now_), offset) < 0.02f &&
                   glm::distance(mover_offset(mover, now_ + static_cast<double>(seconds)), offset) < 0.02f;
        };
        switch (point.wait) {
        case Wait::None:
            return true;
        case Wait::Board:
            return parked(glm::vec3{0.0f}, 0.8f);
        case Wait::Leave:
            return parked(level_->movers[point.piece].travel, 0.8f);
        case Wait::Cross:
            break;
        }
        // Along the next points as the marble will roll there, checked every few ticks.
        glm::vec2 position = ground_plane(point.position);
        float speed = 0.0f;
        double seconds = 0.0;
        float airborne = -1.0f; // s since it jumped
        float reach = 5.0f; // m from here, past all of it: the way may come back beside it later
        for (std::uint32_t piece = point.piece; piece < point.piece + point.pieces; ++piece) {
            const glm::vec3& place = is_spinner(point.section) ? level_->spinners[piece].position : level_->movers[piece].position;
            reach = std::max(reach, glm::distance(ground_plane(place), position) + 5.0f);
        }
        for (std::size_t next = i + 1; next < route_.size() && route_[next].section == point.section;) {
            constexpr float kStep = 0.02f;
            const glm::vec2 way = ground_plane(route_[next].position) - position;
            const float distance = glm::length(way);
            speed = std::min(speed + (push_gain(speed, level_->marble) * kStep), route_[next].speed);
            if (distance <= speed * kStep) {
                airborne = route_[next].jump ? 0.0f : airborne;
                ++next;
                continue;
            }
            position += way * (speed * kStep / distance);
            if (glm::distance(position, ground_plane(point.position)) > reach) {
                break;
            }
            seconds += static_cast<double>(kStep);
            float height = 0.0f; // under the marble
            if (airborne >= 0.0f) {
                airborne += kStep;
                height = std::max((std::sqrt(2.0f * 9.81f * kJumpHeight) * airborne) - (0.5f * 9.81f * airborne * airborne), 0.0f);
            }
            for (std::uint32_t piece = point.piece; piece < point.piece + point.pieces; ++piece) {
                if (blocked(point.section, piece, position, height, now_ + seconds)) {
                    return false;
                }
            }
        }
        return true;
    }

    [[nodiscard]] bool blocked(SectionKind section, std::uint32_t piece, const glm::vec2& position, float height, double seconds) const
    {
        if (is_spinner(section)) {
            const Spinner& spinner = level_->spinners[piece];
            if (height > kSpinnerClearance + spinner.height + 0.05f) {
                return false; // over it
            }
            const glm::vec2 arm =
                ground_plane(spinner_rotation(spinner, seconds) * glm::vec3{1.0f, 0.0f, 0.0f});
            const glm::vec2 from_hub = position - ground_plane(spinner.position);
            const float reach = std::clamp(glm::dot(from_hub, arm), spinner.arms == 2 ? -spinner.length : 0.0f, spinner.length);
            // The faster the arm is there, the further off: the marble may be a little early or late.
            constexpr float kEarly = 0.025f; // s
            const float moves = spinner.arms == 1 ? glm::radians(spinner.speed) * std::abs(reach) * kEarly : 0.0f; // a rope leaves no time to spare
            return glm::distance(from_hub, arm * reach) < kMarbleRadius + (spinner.width * 0.5f) + std::max(0.2f, moves);
        }
        const Mover& mover = level_->movers[piece];
        if (is_obstacle(section)) {
            const glm::vec3 now = mover.position + mover_offset(mover, seconds);
            const glm::vec2 past = glm::max(glm::abs(position - ground_plane(now)) - (ground_plane(mover.size) * 0.5f),
                                            glm::vec2{0.0f});
            constexpr float kSunk = 0.02f; // m over its lowest: a wall that is down
            const bool down = mover.travel.y != 0.0f && mover_offset(mover, seconds).y < kSunk;
            return !down && glm::length(past) < kMarbleRadius + 0.2f;
        }
        // A shuttle: over the gap, the marble's middle must be well inside its deck.
        const glm::vec2 from_deck = glm::abs(position - ground_plane(mover.position + mover_offset(mover, seconds)));
        const glm::vec2 half = ground_plane(mover.size) * 0.5f;
        const bool slides_along_x = std::abs(mover.travel.x) > std::abs(mover.travel.z);
        const bool over_gap = slides_along_x ? from_deck.y < half.y + 0.1f : from_deck.x < half.x + 0.1f;
        return over_gap && (slides_along_x ? from_deck.x > half.x - 0.25f : from_deck.y > half.y - 0.25f);
    }

    const Level* level_; // copied to go back to
    Manner manner_;
    double hold_until_ = 0.0;
    std::span<const RoutePoint> route_;
    std::size_t leg_ = 0;      // from point leg_ to the next
    std::size_t released_ = 0; // waits up to this point are over
    float turned_ = 0.0f; // degrees round the loop it is on
    double now_ = 0.0;
    bool jump_ = false;
    std::size_t jump_at_ = 0; // the point it has passed and is to jump after
    std::size_t jumped_ = 0;  // the point it jumped before
};

// Round all of its planks' insides.
Bounds halfpipe_bounds(const Halfpipe& pipe)
{
    const auto side = [&](float angle) { return pipe.radius * std::sin(angle); };
    const auto up = [&](float angle) { return pipe.radius * (1.0f - std::cos(angle)); };
    const float reach = std::max(std::abs(side(pipe.from)), std::abs(side(pipe.to)));
    const bool along_x = pipe.direction == Direction::Left || pipe.direction == Direction::Right;
    const float ahead = pipe.direction == Direction::Forward || pipe.direction == Direction::Left ? -pipe.length : pipe.length;
    const glm::vec3 end = pipe.position + (along_x ? glm::vec3{ahead, -pipe.drop, 0.0f} : glm::vec3{0.0f, -pipe.drop, ahead});
    const glm::vec3 half = along_x ? glm::vec3{0.0f, 0.0f, reach} : glm::vec3{reach, 0.0f, 0.0f};
    return {.min = glm::min(pipe.position, end) - half,
            .max = glm::max(pipe.position, end) + half + glm::vec3{0.0f, std::max(up(pipe.from), up(pipe.to)), 0.0f}};
}

// Round all of its boards.
Bounds bend_bounds(const Bend& bend)
{
    Bounds bounds = kEmptyBounds;
    constexpr int kParts = 24;
    for (int i = 0; i <= kParts; ++i) {
        for (const float side : {-0.5f, 0.5f}) {
            const glm::vec3 edge =
                bend_place(bend, bend.angle * static_cast<float>(i) / static_cast<float>(kParts), side * bend.width).position;
            bounds = {.min = glm::min(bounds.min, edge - glm::vec3{0.0f, kCurvedThickness, 0.0f}), .max = glm::max(bounds.max, edge)};
        }
    }
    return bounds;
}
Bounds twist_bounds(const Twist& twist)
{
    Bounds bounds = kEmptyBounds;
    const int parts = twist.rolls * 8;
    for (int i = 0; i <= parts; ++i) {
        for (const float side : {-0.5f, 0.5f}) {
            const glm::vec3 edge = twist_place(twist, twist.length * static_cast<float>(i) / static_cast<float>(parts),
                                               side * twist.width);
            bounds = {.min = glm::min(bounds.min, edge - glm::vec3{0.0f, kCurvedThickness, 0.0f}),
                      .max = glm::max(bounds.max, edge)};
        }
    }
    return bounds;
}
Bounds board_bounds(const Board& board)
{
    const Halfpipe along{.position = board.position, .radius = board.width * 0.5f, .length = board.length,
                         .drop = board.drop,
                         .from = glm::radians(-90.0f), .to = glm::radians(90.0f), .direction = board.direction};
    Bounds bounds = halfpipe_bounds(along);
    bounds.min.y = board.position.y - board.drop - kCurvedThickness;
    bounds.max.y = board.position.y;
    return bounds;
}
Bounds wire_bounds(const WireRail& rail)
{
    Bounds bounds = kEmptyBounds;
    constexpr int kParts = 48;
    for (int i = 0; i <= kParts; ++i) {
        const glm::vec3 place = wire_place(rail,
                                           wire_length(rail) * static_cast<float>(i) / static_cast<float>(kParts)).position;
        bounds = {.min = glm::min(bounds.min, place - 0.5f), .max = glm::max(bounds.max, place + 0.5f)};
    }
    return bounds;
}
Bounds hill_bounds(const Hill& hill)
{
    const Halfpipe along{.position = hill.position, .radius = hill.width * 0.5f, .length = hill.length, .drop = 0.0f,
                         .from = glm::radians(-90.0f), .to = glm::radians(90.0f), .direction = hill.direction};
    Bounds bounds = halfpipe_bounds(along);
    bounds.min.y = hill.position.y - kCurvedThickness;
    bounds.max.y = hill.position.y + hill.rise;
    return bounds;
}

// How many times the route turns by more than 60 degrees: corner pads, and the turns inside forks and loops.
std::uint32_t sharp_turns(std::span<const RoutePoint> route)
{
    std::uint32_t turns = 0;
    glm::vec2 heading{0.0f};
    for (std::size_t i = 1; i < route.size(); ++i) {
        const glm::vec2 way = ground_plane(route[i].position - route[i - 1].position);
        const float length = glm::length(way);
        if (length < 0.05f) {
            continue;
        }
        const glm::vec2 next = way / length;
        turns += heading != glm::vec2{0.0f} && glm::dot(heading, next) < 0.5f ? 1U : 0U;
        heading = next;
    }
    return turns;
}

// How much of the way has nothing to do on it, and its longest stretch, in metres: no peg, block, board, spinner, mover or
// jump within kNear, and neither a slanted or winding piece nor a narrow one underneath.
struct Bare {
    float metres = 0.0f;
    float longest = 0.0f;
};
Bare bare_track(const GeneratedCourse& course)
{
    constexpr float kNear = 3.0f;
    constexpr float kStep = 0.5f;
    constexpr float kLevels = 2.4f; // above or below: other track
    const Level& level = course.level;
    // The ordinary track's width: the finish's is a little wider.
    const float usual = (level.goal.half_length * 2.0f) - 0.6f;
    const auto busy = [&](const glm::vec3& point) {
        // `size`: the piece's own, round `place`.
        const auto near = [&](const glm::vec3& place, float size = 0.0f) {
            return std::abs(place.y - point.y) < kLevels &&
                   glm::distance(ground_plane(place), ground_plane(point)) < kNear + size;
        };
        const auto touches = [&](const glm::vec3& nearest) { return glm::distance(nearest, point) < 0.3f; };
        const auto on = [&](const Bounds& bounds) {
            return glm::distance(point, glm::clamp(point, bounds.min - glm::vec3{0.0f, 0.5f, 0.0f}, bounds.max)) < 0.2f;
        };
        const auto near_block = [&](const Block& block) {
            return near(block.position, std::max(block.size.x, block.size.z) * 0.5f);
        };
        const auto near_mover = [&](const Mover& mover) {
            return near(mover.position + (mover.travel * 0.5f), glm::length(mover.travel) * 0.5f);
        };
        const auto on_wire = [&](const WireRail& rail) {
            return touches(wire_place(rail, nearest_along_wire(rail, point)).position);
        };
        const auto on_busy_bend = [&](const Bend& bend) {
            return (bend.bank != 0.0f || !bend.holes.empty() || bend.width < usual * 0.8f) &&
                   touches(nearest_on_bend(bend, point));
        };
        return std::ranges::any_of(level.pegs, [&](const Peg& peg) { return near(peg.position); }) ||
               std::ranges::any_of(level.bumpers, [&](const Bumper& bumper) { return near(bumper.position); }) ||
               std::ranges::any_of(level.blocks, near_block) ||
               std::ranges::any_of(level.spinners, [&](const Spinner& each) { return near(each.position, each.length); }) ||
               std::ranges::any_of(level.movers, near_mover) ||
               std::ranges::any_of(course.safe_route, [&](const RoutePoint& at) { return at.jump && near(at.position); }) ||
               std::ranges::any_of(level.halfpipes, [&](const Halfpipe& pipe) { return on(halfpipe_bounds(pipe)); }) ||
               std::ranges::any_of(level.hills, [&](const Hill& hill) { return on(hill_bounds(hill)); }) ||
               std::ranges::any_of(level.boards,
                                   [&](const Board& each) { return touches(nearest_on_board(each, point)); }) ||
               std::ranges::any_of(level.wires, on_wire) ||
               std::ranges::any_of(level.loops, [&](const Loop& loop) { return near(loop.position, 2.0f); }) ||
               std::ranges::any_of(level.twists,
                                   [&](const Twist& each) { return touches(nearest_on_twist(each, point)); }) ||
               std::ranges::any_of(level.bends, on_busy_bend) ||
               std::ranges::any_of(level.platforms, [&](const Platform& platform) {
                   const glm::vec3 half = platform.size * 0.5f;
                   return std::min(platform.size.x, platform.size.z) < usual * 0.8f &&
                       on({.min = platform.position - half, .max = platform.position + half});
               }) ||
               std::ranges::any_of(level.ramps, [&](const Ramp& ramp) {
                   const bool along_x = ramp.direction == Direction::Left || ramp.direction == Direction::Right;
                   const float ahead = ramp.direction == Direction::Forward || ramp.direction == Direction::Left
                       ? -ramp.length : ramp.length;
                   const glm::vec3 end = ramp.position + (along_x ? glm::vec3{ahead, ramp.rise, 0.0f}
                                                          : glm::vec3{0.0f, ramp.rise, ahead});
                   const glm::vec3 half = (along_x ? glm::vec3{0.0f, 0.0f, 0.5f} : glm::vec3{0.5f, 0.0f, 0.0f}) * ramp.width;
                   return ramp.width < usual * 0.8f &&
                       on({.min = glm::min(ramp.position, end) - half, .max = glm::max(ramp.position, end) + half});
               });
    };
    Bare bare;
    float now = 0.0f;
    for (std::size_t i = 1; i < course.safe_route.size(); ++i) {
        const glm::vec3 from = course.safe_route[i - 1].position;
        const glm::vec3 to = course.safe_route[i].position;
        const float metres = glm::distance(from, to);
        const auto steps = std::max(static_cast<int>(std::ceil(metres / kStep)), 1);
        const float each = metres / static_cast<float>(steps);
        for (int step = 0; step < steps; ++step) {
            const bool empty = !busy(glm::mix(from, to, (static_cast<float>(step) + 0.5f) / static_cast<float>(steps)));
            bare.metres += empty ? each : 0.0f;
            now = empty ? now + each : 0.0f;
            bare.longest = std::max(bare.longest, now);
        }
    }
    return bare;
}

// The share of their sections two courses have in common, whatever the order: 1 when they hold the same ones.
double shared_sections(std::span<const SectionKind> a, std::span<const SectionKind> b)
{
    std::array<int, static_cast<std::size_t>(SectionKind::Finish) + 1> left{};
    for (const SectionKind kind : a) {
        ++left[static_cast<std::size_t>(kind)];
    }
    std::size_t shared = 0;
    for (const SectionKind kind : b) {
        shared += left[static_cast<std::size_t>(kind)]-- > 0 ? 1U : 0U;
    }
    return static_cast<double>(shared) / static_cast<double>(std::max<std::size_t>({a.size(), b.size(), 1}));
}

// What the sweep keeps of one course.
struct Outcome {
    CourseRecipe recipe;
    std::string failure;
    DriveResult safe; // the drive along the safe route
    std::vector<SectionKind> sections;
    std::uint32_t turns = 0;
    float away = 0.0f; // m, from the start to the finish as the crow flies
    Bare bare;
    std::uint32_t layouts = 0;
    std::uint32_t dropped = 0;
    std::uint32_t falls = 0; // on both ways, before it got through
    double generate_ms = 0.0;
};

// Fills in the outcome of its recipe and returns what failed: empty when the course was driven to its finish and its file
// reads back unchanged.
std::string check_course(Outcome& outcome)
{
    const auto before = std::chrono::steady_clock::now();
    const GeneratedCourse course = generate_course(outcome.recipe);
    outcome.generate_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count();
    outcome.sections = course.sections;
    outcome.turns = sharp_turns(course.safe_route);
    outcome.away = glm::distance(ground_plane(course.level.start), ground_plane(course.level.goal.position));
    outcome.bare = bare_track(course);
    outcome.layouts = course.layouts;
    outcome.dropped = course.dropped;
    const std::string text = serialize_level(course.level, "");
    auto read = parse_level(text, "generated");
    if (!read) {
        return "its file doesn't load: " + read.error();
    }
    if (serialize_level(*read, "") != text) {
        return "its file reads back as another level";
    }
    auto skip = find_skip(course);
    if (!skip) {
        return skip.error();
    }
    if (*skip) {
        const Skip& s = **skip;
        return std::format("a {} at {:.1f} m/s skips {}from section {} at ({:.2f}, {:.2f}, {:.2f}) to section {} at ({:.2f}, {:.2f}, {:.2f})",
                           s.jumped ? "jump" : "fall", s.speed, s.checkpoint ? "a checkpoint " : "", s.from_section, s.from.x, s.from.y, s.from.z, s.to_section, s.to.x, s.to.y, s.to.z);
    }
    // The course as the game plays it: read from its file. Both ways through, the safe one timed.
    for (const bool bold : {true, false}) {
        auto driven = drive_course(*read, bold ? course.bold_route : course.safe_route);
        if (!driven) {
            return driven.error();
        }
        outcome.falls += driven->falls;
        outcome.safe = *driven; // the safe route is the last one
        if (!driven->finished) {
            return std::format("{} route not finished: {} at ({:.2f}, {:.2f}, {:.2f}) after {:.1f} s",
                               bold ? "bold" : "safe", section_name(driven->section), driven->position.x,
                               driven->position.y, driven->position.z, driven->seconds);
        }
    }
    return {};
}

} // namespace

std::expected<DriveResult, std::string> drive_course(const Level& level, std::span<const RoutePoint> route)
{
    const LevelGeometry geometry = build_level(level);
    auto world = kiln::physics::World::create();
    if (!world) {
        return std::unexpected("physics: " + world.error());
    }
    if (auto body = add_level_body(*world, geometry); !body) {
        return std::unexpected("level collision: " + body.error());
    }
    if (auto pegs = add_peg_body(*world, geometry); !pegs) {
        return std::unexpected("peg collision: " + pegs.error());
    }
    if (auto bumpers = add_bumper_body(*world, geometry); !bumpers) {
        return std::unexpected("bumper collision: " + bumpers.error());
    }
    if (!level.wires.empty()) {
        if (auto wires = add_wire_body(*world, level.wires); !wires) {
            return std::unexpected("wire rail collision: " + wires.error());
        }
    }
    std::vector<kiln::physics::BodyId> movers;
    for (std::size_t i = 0; i < level.movers.size(); ++i) {
        auto body = add_mover_body(*world, level.movers[i], geometry.movers[i]);
        if (!body) {
            return std::unexpected("mover: " + body.error());
        }
        movers.push_back(*body);
    }
    std::vector<kiln::physics::BodyId> spinners;
    for (std::size_t i = 0; i < level.spinners.size(); ++i) {
        auto body = add_spinner_body(*world, level.spinners[i], geometry.spinners[i]);
        if (!body) {
            return std::unexpected("spinner: " + body.error());
        }
        spinners.push_back(*body);
    }
    struct DiskPegs {
        kiln::physics::BodyId body;
        std::size_t disk = 0;
    };
    std::vector<DiskPegs> disk_pegs;
    for (std::size_t i = 0; i < level.spinners.size(); ++i) {
        auto body = add_disk_peg_body(*world, level.spinners[i], i, geometry);
        if (!body) {
            return std::unexpected("pegs on a disk: " + body.error());
        }
        if (*body) {
            disk_pegs.push_back({.body = **body, .disk = i});
        }
    }
    glm::vec3 last = level.start + glm::vec3{0.0f, kMarbleRadius, 0.0f};
    auto marble = add_marble(*world, last);
    if (!marble) {
        return std::unexpected("marble: " + marble.error());
    }
    const float mass = world->mass(*marble);

    // What it takes to go back to a moment and drive on from there: everything else that moves depends on the time only.
    struct Moment {
        Follower follower;
        JumpControl jump_control;
        DriveResult result;
        glm::vec3 last{0.0f};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 velocity{0.0f};
        glm::vec3 spin{0.0f};
        std::uint64_t tick = 1;
    };
    constexpr std::uint64_t kEvery = 60; // ticks from one moment kept to the next
    std::vector<Moment> moments;
    Follower follower{level, route};
    JumpControl jump_control;
    DriveResult result;
    std::uint64_t tick = 1;
    // Where it last fell for good, and how often it tried to get past that.
    std::size_t hard_leg = 0;
    std::uint32_t tries = 0;
    std::vector<Moment> before_fall; // the moments up to that fall
    std::uint64_t leg_since = 1;
    std::size_t leg_before = 0;
    // Goes back and drives differently from there; false when it has tried everything.
    const auto try_again = [&] {
        const std::size_t leg = follower.leg();
        if (tries == 0 || leg > hard_leg + 1) {
            hard_leg = leg;
            tries = 0;
            before_fall = moments;
        }
        if (tries >= kTries || before_fall.empty()) {
            return false;
        }
        const std::uint32_t attempt = tries++;
        // Nearest first: most falls come of the last second or two.
        constexpr std::array<std::size_t, 5> kBack{4, 7, 11, 17, 26};
        const std::size_t back = kBack.at(attempt / 2 % kBack.size());
        const std::size_t keep = before_fall.size() > back ? before_fall.size() - back : 1;
        moments.assign(before_fall.begin(), before_fall.begin() + static_cast<std::ptrdiff_t>(keep));
        const Moment moment = moments.back();
        const std::uint32_t falls = result.falls + 1;
        follower = moment.follower;
        jump_control = moment.jump_control;
        result = moment.result;
        result.falls = falls;
        last = moment.last;
        tick = moment.tick;
        leg_since = tick;
        leg_before = follower.leg();
        follower.drive(manner_of(attempt), result.seconds);
        world->reset(*marble, last, moment.rotation);
        world->set_linear_velocity(*marble, moment.velocity);
        world->set_angular_velocity(*marble, moment.spin);
        const double now = static_cast<double>(tick - 1) * static_cast<double>(kDt);
        for (std::size_t i = 0; i < movers.size(); ++i) {
            world->reset(movers[i], level.movers[i].position + mover_offset(level.movers[i], now), {1.0f, 0.0f, 0.0f, 0.0f});
        }
        for (std::size_t i = 0; i < spinners.size(); ++i) {
            world->reset(spinners[i], level.spinners[i].position, spinner_rotation(level.spinners[i], now));
        }
        for (const DiskPegs& each : disk_pegs) {
            const Spinner& disk = level.spinners[each.disk];
            world->reset(each.body, disk.position, spinner_rotation(disk, now));
        }
        return true;
    };
    for (; result.seconds < kTimeLimit; ++tick) {
        if (tick % kEvery == 0) {
            moments.push_back({.follower = follower, .jump_control = jump_control, .result = result, .last = last,
                               .rotation = world->rotation(*marble), .velocity = world->linear_velocity(*marble),
                               .spin = world->angular_velocity(*marble), .tick = tick});
        }
        if (follower.leg() != leg_before) {
            leg_before = follower.leg();
            leg_since = tick;
        }
        if (tries > 0 && follower.leg() > hard_leg + 1) {
            follower.drive({}, result.seconds); // past it
            tries = 0;
        }
        const std::optional<Ground> ground = ground_contact(*world, *marble);
        const glm::vec3 velocity = relative_velocity(*world, *marble, ground);
        const glm::vec2 moving = ground_plane(world->linear_velocity(*marble));
        const std::optional<glm::vec2> looping = follower.round_loop(last, world->linear_velocity(*marble));
        glm::vec2 input = looping ? *looping
            : (follower.wanted(ground_plane(last), glm::length(ground_plane(velocity)), result.seconds) -
                           moving) * kSteering;
        if (const float length = glm::length(input); length > 1.0f) {
            input /= length; // no harder than a player can push
        }
        const Push p = push(guided_push(level.wires, last, input), mass, velocity, world->angular_velocity(*marble),
                            ground.has_value(), level.marble);
        world->add_force(*marble, p.force);
        world->add_torque(*marble, p.torque);
        jump_control.update(*world, *marble, follower.take_jump(), kDt, kJumpHeight);
        apply_rolling_resistance(*world, *marble, mass, kDt, glm::length(input) < 0.05f, level.marble);
        drag_round(*world, *marble, kDt);
        // As TawGame::move_movers(): to where each is at the end of this tick.
        const double end_time = static_cast<double>(tick) * static_cast<double>(kDt);
        for (std::size_t i = 0; i < movers.size(); ++i) {
            const Mover& mover = level.movers[i];
            world->move_kinematic(movers[i], mover.position + mover_offset(mover, end_time), {1.0f, 0.0f, 0.0f, 0.0f}, kDt);
        }
        for (std::size_t i = 0; i < spinners.size(); ++i) {
            const Spinner& spinner = level.spinners[i];
            world->move_kinematic(spinners[i], spinner.position, spinner_rotation(spinner, end_time), kDt);
        }
        for (const DiskPegs& each : disk_pegs) {
            const Spinner& disk = level.spinners[each.disk];
            world->move_kinematic(each.body, disk.position, spinner_rotation(disk, end_time), kDt);
        }
        const glm::vec3 velocity_before = world->linear_velocity(*marble);
        world->step(kDt);
        kick_off_bumpers(*world, *marble, velocity_before, level.bumpers);
        const glm::vec3 position = world->position(*marble);
        const float speed = glm::length(world->linear_velocity(*marble));
        result.metres += static_cast<double>(glm::distance(last, position));
        result.slow_seconds += speed < kSlowSpeed ? static_cast<double>(kDt) : 0.0;
        result.top_speed = std::max(result.top_speed, speed);
        result.seconds = end_time;
        if (ground) { // where a fall began, not where it ended
            result.section = follower.section();
            result.position = position;
        }
        if (crosses_line(level.goal, last, position, kMarbleRadius)) {
            result.finished = true;
            break;
        }
        constexpr std::uint64_t kStuck = std::uint64_t{240} * 20;
        if (position.y < geometry.kill_height || position.y < follower.lowest_ahead() - kFallen || tick - leg_since > kStuck) {
            if (!try_again()) {
                break;
            }
            continue;
        }
        last = position;
    }
    return result;
}

std::expected<std::optional<Skip>, std::string> find_skip(const GeneratedCourse& course)
{
    const MarbleTuning& tuning = course.level.marble;
    const float top_speed = tuning.push_top_speed;
    const float full_speed = flat_top_speed(tuning); // launched above a descent it gains more
    constexpr int kDirections = 16;
    constexpr int kLongest = 4 * 240;     // ticks
    constexpr int kSetOffTicks = 240 / 2; // by then a marble that hardly moves is stuck
    const LevelGeometry geometry = build_level(course.level);
    // One world to roll in, and one of the track alone to ask what the marble touches (in the first it finds itself).
    auto world = kiln::physics::World::create();
    auto track = kiln::physics::World::create();
    if (!world || !track) {
        return std::unexpected("physics: " + (world ? track.error() : world.error()));
    }
    for (kiln::physics::World* each : {&*world, &*track}) {
        if (auto body = add_level_body(*each, geometry); !body) {
            return std::unexpected("level collision: " + body.error());
        }
        if (auto pegs = add_peg_body(*each, geometry); !pegs) {
            return std::unexpected("peg collision: " + pegs.error());
        }
        if (auto bumpers = add_bumper_body(*each, geometry); !bumpers) {
            return std::unexpected("bumper collision: " + bumpers.error());
        }
        if (course.level.wires.empty()) {
            continue;
        }
        if (auto wires = add_wire_body(*each, course.level.wires); !wires) {
            return std::unexpected("wire rail collision: " + wires.error());
        }
    }
    auto marble = add_marble(*world, course.level.start + glm::vec3{0.0f, kMarbleRadius, 0.0f});
    if (!marble) {
        return std::unexpected("marble: " + marble.error());
    }
    const float mass = world->mass(*marble);
    // Platforms and ramps, which the level has first, then halfpipes, bends, hills, twists, boards and wires.
    const std::size_t flat_pieces = course.platform_sections.size() + course.ramp_sections.size();
    const std::size_t first_bend = flat_pieces + course.pipe_sections.size();
    const std::size_t first_hill = first_bend + course.bend_sections.size();
    const std::size_t first_twist = first_hill + course.hill_sections.size();
    const std::size_t first_board = first_twist + course.twist_sections.size();
    const std::size_t first_wire = first_board + course.board_sections.size();
    const std::size_t pieces = first_wire + course.wire_sections.size();
    std::vector<Bounds> piece_bounds{geometry.piece_bounds.begin(),
                                     geometry.piece_bounds.begin() + static_cast<std::ptrdiff_t>(flat_pieces)};
    std::vector<std::uint32_t> sections = course.platform_sections;
    std::vector<std::uint32_t> piece_legs = course.platform_legs;
    sections.append_range(course.ramp_sections);
    sections.append_range(course.pipe_sections);
    sections.append_range(course.bend_sections);
    sections.append_range(course.hill_sections);
    sections.append_range(course.twist_sections);
    sections.append_range(course.board_sections);
    sections.append_range(course.wire_sections);
    piece_legs.append_range(course.ramp_legs);
    piece_legs.append_range(course.pipe_legs);
    piece_legs.append_range(course.bend_legs);
    piece_legs.append_range(course.hill_legs);
    piece_legs.append_range(course.twist_legs);
    piece_legs.append_range(course.board_legs);
    piece_legs.append_range(course.wire_legs);
    for (std::size_t i = 0; i < course.pipe_sections.size(); ++i) {
        piece_bounds.push_back(halfpipe_bounds(course.level.halfpipes[i]));
    }
    std::ranges::transform(course.level.bends, std::back_inserter(piece_bounds), bend_bounds);
    std::ranges::transform(course.level.hills, std::back_inserter(piece_bounds), hill_bounds);
    std::ranges::transform(course.level.twists, std::back_inserter(piece_bounds), twist_bounds);
    std::ranges::transform(course.level.boards, std::back_inserter(piece_bounds), board_bounds);
    std::ranges::transform(course.level.wires, std::back_inserter(piece_bounds), wire_bounds);
    const auto section_of = [&](std::size_t piece) { return sections[piece]; };
    const auto leg_of = [&](std::size_t piece) { return piece_legs[piece]; };
    const auto is_checkpoint = [&](std::size_t piece) {
        return piece < course.level.platforms.size() &&
               std::ranges::contains(course.level.checkpoints, course.level.platforms[piece].position, &CourseLine::position);
    };
    // The piece nearest to `point`, where a marble touches it or a block, rail or peg standing on it. A
    // touch can be a little off a rounded edge; pieces that don't join are further apart than kNear.
    const auto piece_at = [&](const glm::vec3& point) -> std::optional<std::size_t> {
        constexpr float kStanding = 0.8f; // as high as anything stands
        constexpr float kNear = 0.3f;
        std::optional<std::size_t> piece;
        float nearest = kNear;
        for (std::size_t i = 0; i < pieces; ++i) {
            const Bounds& bounds = piece_bounds[i];
            glm::vec3 low = bounds.min;
            glm::vec3 high = bounds.max;
            if (glm::distance(point, glm::clamp(point, low, high + glm::vec3{0.0f, kStanding, 0.0f})) >= nearest) {
                continue; // so the winding ones are looked at closely only there
            }
            if (i >= first_wire) {
                const WireRail& rail = course.level.wires[i - first_wire];
                high = wire_place(rail, nearest_along_wire(rail, point)).position;
                const glm::vec3 around{kWireGauge * 0.5f, 0.0f, kWireGauge * 0.5f};
                low = high - around - glm::vec3{0.0f, 0.2f, 0.0f};
                high += around;
            } else if (i >= first_board) {
                high = nearest_on_board(course.level.boards[i - first_board], point);
                low = high - glm::vec3{0.0f, kCurvedThickness, 0.0f};
            } else if (i >= first_twist) {
                high = nearest_on_twist(course.level.twists[i - first_twist], point);
                low = high - glm::vec3{0.0f, kCurvedThickness, 0.0f};
            } else if (i >= first_hill) {
                const Hill& hill = course.level.hills[i - first_hill];
                const bool along_x = hill.direction == Direction::Left || hill.direction == Direction::Right;
                const float along = along_x ? std::abs(point.x - hill.position.x) : std::abs(point.z - hill.position.z);
                high.y = hill.position.y + hill_height(hill, std::min(along, hill.length));
                low.y = high.y - kCurvedThickness;
            } else if (i >= first_bend) {
                high = nearest_on_bend(course.level.bends[i - first_bend], point);
                low = high - glm::vec3{0.0f, kCurvedThickness, 0.0f};
            } else if (i >= flat_pieces) {
                // Between its floor at `point` and its rim there.
                const Halfpipe& pipe = course.level.halfpipes[i - flat_pieces];
                const bool along_x = pipe.direction == Direction::Left || pipe.direction == Direction::Right;
                const float along = along_x ? std::abs(point.x - pipe.position.x) : std::abs(point.z - pipe.position.z);
                const float fallen = pipe.drop * std::min(along / pipe.length, 1.0f);
                low.y = pipe.position.y - fallen;
                high.y = bounds.max.y - fallen;
            } else if (const std::size_t platforms = course.platform_sections.size(); i >= platforms) {
                // A ramp's own height at `point`: track may pass over its low end.
                const Ramp& ramp = course.level.ramps[i - platforms];
                const bool along_x = ramp.direction == Direction::Left || ramp.direction == Direction::Right;
                const float along = along_x ? std::abs(point.x - ramp.position.x) : std::abs(point.z - ramp.position.z);
                high.y = ramp.position.y + (ramp.rise * std::min(along / ramp.length, 1.0f));
                low.y = high.y - ramp.thickness;
            }
            high.y += kStanding;
            if (const float distance = glm::distance(point, glm::clamp(point, low, high)); distance < nearest) {
                nearest = distance;
                piece = i;
            }
        }
        return piece;
    };
    const std::uint32_t last = course.platform_sections.back();
    const auto skips_too_much = [&](std::uint32_t from, std::uint32_t to) {
        return to > from + 1 + most_skipped(to, last);
    };
    // How a marble sets off: rolling on at the flat's top speed, or jumping, slow or as fast as the push gets it.
    enum class Jump : std::uint8_t { None, AtOnce, AtEdge, Already };
    struct Launch {
        float speed;
        Jump jump;
        glm::vec3 carried{0.0f}; // the velocity of the deck it leaves
    };
    const std::array launches{Launch{.speed = full_speed, .jump = Jump::None},
                                   Launch{.speed = 5.0f, .jump = Jump::AtOnce},
                                   Launch{.speed = 5.0f, .jump = Jump::AtEdge},
                                   Launch{.speed = top_speed, .jump = Jump::AtOnce},
                                   Launch{.speed = top_speed, .jump = Jump::AtEdge}};
    constexpr std::array kJumps{Jump::None, Jump::AtOnce, Jump::AtEdge};
    // Whether a whole spiral lies between two sections: none may be jumped past. Section n is sections[n - 1].
    const auto past_spiral = [&](std::uint32_t from, std::uint32_t to) {
        const std::span<const SectionKind> kinds{course.sections};
        const std::size_t end = std::min<std::size_t>(std::max(to, 1U) - 1U, kinds.size());
        return from < end && std::ranges::contains(kinds.subspan(from, end - from), SectionKind::Spiral);
    };
    // Whether a marble from `section`, with `leg` checkpoints taken, mustn't come down on `piece`.
    const auto forbidden = [&](std::uint32_t section, std::uint32_t leg, std::size_t piece) {
        const std::uint32_t to = section_of(piece);
        return leg_of(piece) > leg || skips_too_much(section, to) || past_spiral(section, to);
    };
    // The lowest underside of those pieces, for each section and leg.
    const std::size_t legs = course.level.checkpoints.size() + 1;
    std::vector<float> lowest((last + 2U) * legs, std::numeric_limits<float>::max());
    for (std::uint32_t section = 0; section < last + 2U; ++section) {
        for (std::uint32_t leg = 0; leg < legs; ++leg) {
            for (std::size_t i = 0; i < pieces; ++i) {
                if (forbidden(section, leg, i)) {
                    float& low = lowest[(section * legs) + leg];
                    low = std::min(low, piece_bounds[i].min.y);
                }
            }
        }
    }
    const auto launch = [&](const glm::vec3& from, std::uint32_t section, std::uint32_t leg, const glm::vec2& direction,
                            const Launch& how) -> std::optional<Skip> {
        world->reset(*marble, from + glm::vec3{0.0f, kMarbleRadius + 0.01f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f});
        const glm::vec3 ahead{direction.x, 0.0f, direction.y};
        glm::vec3 left = from;
        glm::vec3 before = world->position(*marble);
        float falling = 0.0f; // its vertical speed a tick ago
        bool kicked = false;
        bool jumped = false;
        JumpControl jump_control;
        // Along the surface: down a slope it follows the slope, not flies off it.
        glm::vec3 velocity_along = ahead * how.speed;
        if (const std::optional<Ground> below = ground_contact(*world, *marble, 0.1f)) {
            const glm::vec3 along = ahead - (below->normal * glm::dot(ahead, below->normal));
            velocity_along = glm::normalize(along) * how.speed;
        }
        if (how.jump == Jump::Already) { // off a deck, which isn't in this world
            velocity_along = (ahead * how.speed) + glm::vec3{0.0f, std::sqrt(2.0f * 9.81f * kJumpHeight), 0.0f};
            jumped = true;
        }
        velocity_along += how.carried;
        world->set_linear_velocity(*marble, velocity_along);
        world->set_angular_velocity(*marble,
                                    glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, ahead) * (how.speed / kMarbleRadius));
        for (int tick = 0; tick < kLongest; ++tick) {
            const std::optional<Ground> ground = ground_contact(*world, *marble);
            const glm::vec3 centre = world->position(*marble);
            const glm::vec3 velocity = world->linear_velocity(*marble);
            if (leg + 1 < legs && crosses_line(course.level.checkpoints[leg], before, centre, kMarbleRadius)) {
                ++leg;
            }
            before = centre;
            std::optional<glm::vec3> touched;
            bool on_top = ground.has_value();
            if (ground) {
                touched = ground->point;
            } else if (std::abs(velocity.y - (falling - (9.81f * kDt))) > 0.02f) {
                // Something other than gravity changed its fall: an edge or a block, which the ray under it misses. (The
                // query is far slower than the ray, so not on every tick.)
                if (const auto contact = track->collide_sphere(centre, kMarbleRadius, 0.05f)) {
                    touched = contact->point;
                    on_top = contact->normal.y > 0.7f; // it bounced
                }
            }
            falling = velocity.y;
            if (touched) {
                const auto piece = piece_at(*touched);
                const std::uint32_t landed = piece ? section_of(*piece) : 0;
                if (piece && leg + 1 < legs && leg_of(*piece) == leg && is_checkpoint(*piece)) {
                    ++leg; // flown over its line onto its platform: it can go back
                }
                if (piece && on_top && forbidden(section, leg, *piece)) {
                    return Skip{.from = left, .to = *touched, .from_section = section, .to_section = landed,
                                .checkpoint = leg_of(*piece) > leg, .speed = how.speed, .jumped = jumped};
                }
                if (landed > section && on_top) {
                    return std::nullopt; // as far as a fall may take it
                }
                if (landed <= section) {
                    left = *touched;
                }
                // An edge of later track, or an obstacle that throws it up, may take it one section further, once.
                const bool later = landed > section && !skips_too_much(section, landed);
                if (!kicked && !ground && ((later && !on_top) || velocity.y > 1.0f)) {
                    kicked = true;
                    ++section;
                }
            }
            // As high as it can still get in the air: on the ground it may climb.
            const float rising = std::max(velocity.y, 0.0f);
            const float highest = centre.y + (rising * rising / (2.0f * 9.81f)) +
                                  (how.jump == Jump::None || jumped ? 0.0f : kJumpHeight);
            if ((!ground && highest < lowest[(section * legs) + leg]) ||
                (ground && tick > kSetOffTicks && glm::length(velocity) < 0.5f)) {
                break; // below every piece it could skip to, or stopped by a block
            }
            const Push p = push(guided_push(course.level.wires, centre, direction), mass,
                                relative_velocity(*world, *marble, ground), world->angular_velocity(*marble),
                                ground.has_value(), tuning);
            world->add_force(*marble, p.force);
            world->add_torque(*marble, p.torque);
            const bool press = !jumped && (how.jump == Jump::AtOnce ? tick == 0 : how.jump == Jump::AtEdge && tick > 2 && !ground);
            if (jump_control.update(*world, *marble, press, kDt, kJumpHeight)) {
                jumped = true;
                falling = world->linear_velocity(*marble).y; // not a kick
            }
            apply_rolling_resistance(*world, *marble, mass, kDt, false, tuning);
            drag_round(*world, *marble, kDt);
            const glm::vec3 velocity_before = world->linear_velocity(*marble);
            world->step(kDt);
            kick_off_bumpers(*world, *marble, velocity_before, course.level.bumpers);
        }
        return std::nullopt;
    };
    // Whether a piece it mustn't reach lies anywhere near the marble's straight way, as far as it could get.
    const auto worth_it = [&](const glm::vec3& from, std::uint32_t section, std::uint32_t leg, const glm::vec2& direction) {
        constexpr float kFar = 20.0f;
        constexpr float kStray = 1.5f; // knocked aside by a peg or a block
        for (std::size_t i = 0; i < pieces; ++i) {
            if (!forbidden(section, leg, i)) {
                continue;
            }
            const glm::vec2 middle = ground_plane((piece_bounds[i].min + piece_bounds[i].max) * 0.5f);
            const glm::vec2 half = ground_plane(piece_bounds[i].max - piece_bounds[i].min) * 0.5f;
            const glm::vec2 way = middle - ground_plane(from);
            const float ahead = glm::dot(way, direction);
            const float aside = std::abs((way.x * direction.y) - (way.y * direction.x));
            const float radius = glm::length(half);
            if (ahead > -radius && ahead < kFar + radius && aside < radius + kStray) {
                return true;
            }
        }
        return false;
    };
    for (const std::vector<RoutePoint>* route : {&course.safe_route, &course.bold_route}) {
        glm::vec3 previous = course.level.start;
        std::uint32_t deck_section = 0;
        std::uint32_t deck_leg = 0;
        for (const RoutePoint& point : *route) {
            const glm::vec2 come = ground_plane(point.position - std::exchange(previous, point.position));
            const glm::vec2 way = come / std::max(glm::length(come), 1e-3f);
            const bool shared = route == &course.bold_route &&
                                std::ranges::contains(course.safe_route, point.position, &RoutePoint::position);
            const auto piece = piece_at(point.position);
            if (piece) {
                deck_section = section_of(*piece);
                deck_leg = std::min(leg_of(*piece) + (is_checkpoint(*piece) ? 1U : 0U), static_cast<std::uint32_t>(legs - 1));
            }
            if (!shared && !is_spinner(point.section) && !is_obstacle(point.section) &&
                (point.wait == Wait::Cross || point.wait == Wait::Leave)) {
                // Off the moving deck itself, wherever it is on its way.
                const Mover& mover = course.level.movers[point.piece];
                struct Place {
                    float along; // its way
                    float speed; // share of its peak, there or back
                };
                constexpr std::array kPlaces{
                    Place{.along = 0.0f, .speed = 0.0f},  Place{.along = 0.25f, .speed = 0.9f}, Place{.along = 0.25f, .speed = -0.9f},
                    Place{.along = 0.5f, .speed = 1.0f},  Place{.along = 0.5f, .speed = -1.0f}, Place{.along = 0.75f, .speed = 0.9f},
                    Place{.along = 0.75f, .speed = -0.9f}, Place{.along = 1.0f, .speed = 0.0f}};
                const glm::vec3 peak = glm::normalize(mover.travel) * mover_peaks(mover).speed;
                for (const Place& place : kPlaces) {
                    const glm::vec3 middle = mover.position + (mover.travel * place.along);
                    for (int i = 0; i < kDirections; ++i) {
                        const float angle = glm::radians(360.0f * static_cast<float>(i) / static_cast<float>(kDirections));
                        const glm::vec2 direction{std::cos(angle), std::sin(angle)};
                        const glm::vec3 edge = middle + (glm::vec3{direction.x, 0.0f, direction.y} * mover.size * 0.5f);
                        if (!worth_it(edge, deck_section, deck_leg, direction)) {
                            continue;
                        }
                        for (const Jump jump : {Jump::None, Jump::Already}) {
                            for (const float speed : {5.0f, top_speed}) {
                                if (auto skip = launch(edge, deck_section, deck_leg, direction, {.speed = speed, .jump = jump, .carried = peak * place.speed})) {
                                    return skip;
                                }
                            }
                        }
                    }
                }
            }
            if (shared || !piece || point.wait == Wait::Leave) {
                continue; // launched from already, over a hole, or on a mover
            }
            const std::uint32_t section = section_of(*piece);
            // On a checkpoint's own platform it has taken it, or can go back to.
            const std::uint32_t leg = std::min(leg_of(*piece) + (is_checkpoint(*piece) ? 1U : 0U), static_cast<std::uint32_t>(legs - 1));
            for (int i = 0; i < kDirections; ++i) {
                const float angle = glm::radians(360.0f * static_cast<float>(i) / static_cast<float>(kDirections));
                const glm::vec2 direction{std::cos(angle), std::sin(angle)};
                if (!worth_it(point.position, section, leg, direction)) {
                    continue;
                }
                for (const Launch& how : launches) {
                    if (auto skip = launch(point.position, section, leg, direction, how)) {
                        return skip;
                    }
                }
                // Off a descent it is faster, but only the way it came.
                if (point.fastest > top_speed && glm::dot(direction, way) > 0.9f) {
                    for (const Jump jump : kJumps) {
                        if (auto skip = launch(point.position, section, leg, direction, {.speed = point.fastest, .jump = jump})) {
                            return skip;
                        }
                    }
                }
            }
        }
    }
    return std::nullopt;
}

bool sweep_courses(std::uint32_t first_seed, std::uint32_t count, std::optional<std::uint8_t> only)
{
    std::vector<Outcome> outcomes(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        outcomes[i].recipe = {.difficulty = only.value_or(static_cast<std::uint8_t>((i % kMaxCourseDifficulty) + 1)),
                              .seed = first_seed + i};
    }
    std::atomic<std::size_t> next{0};
    const auto work = [&] {
        for (std::size_t i = next++; i < outcomes.size(); i = next++) {
            outcomes[i].failure = check_course(outcomes[i]);
        }
    };
    {
        std::vector<std::jthread> threads;
        for (unsigned i = 1; i < std::min<unsigned>(count, std::thread::hardware_concurrency()); ++i) {
            threads.emplace_back(work);
        }
        work();
    }
    std::size_t failures = 0;
    for (const Outcome& outcome : outcomes) {
        if (!outcome.failure.empty()) {
            ++failures;
            kiln::log::error("Generated course --generate {}: {}", recipe_text(outcome.recipe), outcome.failure);
        }
    }
    kiln::log::info("Generator sweep: {} courses, {} failed. Averages per course, over those that didn't fail:", count,
                    failures);
    kiln::log::info("| Difficulty | Courses | Time (shortest to longest) | Length | Average speed | Top speed (highest) | Time below {:.0f} m/s | "
                    "Sharp turns | Start to finish (furthest) | Bare track (longest) | Sections | Shared with the next course | Generating | Layouts tried (most) | Shortened | Falls |",
                    kSlowSpeed);
    for (std::uint8_t difficulty = 1; difficulty <= kMaxCourseDifficulty; ++difficulty) {
        DriveResult sum; // its top speed: the highest of all
        double top_speeds = 0.0;
        double shortest = std::numeric_limits<double>::max(); // seconds
        double longest = 0.0;
        double shared = 0.0;
        double generate_ms = 0.0;
        std::size_t courses = 0;
        std::size_t pairs = 0;
        std::size_t sections = 0;
        std::uint32_t turns = 0;
        double away = 0.0;
        float furthest = 0.0f;
        double bare = 0.0;
        float barest = 0.0f;
        std::uint32_t layouts = 0;
        std::uint32_t most_layouts = 0;
        std::uint32_t shortened = 0;
        double falls = 0.0;
        const Outcome* previous = nullptr;
        for (const Outcome& outcome : outcomes) {
            if (outcome.recipe.difficulty != difficulty || !outcome.failure.empty()) {
                continue;
            }
            ++courses;
            sum.seconds += outcome.safe.seconds;
            shortest = std::min(shortest, outcome.safe.seconds);
            longest = std::max(longest, outcome.safe.seconds);
            sum.metres += outcome.safe.metres;
            sum.slow_seconds += outcome.safe.slow_seconds;
            sum.top_speed = std::max(sum.top_speed, outcome.safe.top_speed);
            top_speeds += static_cast<double>(outcome.safe.top_speed);
            generate_ms += outcome.generate_ms;
            sections += outcome.sections.size();
            turns += outcome.turns;
            away += static_cast<double>(outcome.away);
            furthest = std::max(furthest, outcome.away);
            bare += static_cast<double>(outcome.bare.metres) / outcome.safe.metres;
            barest = std::max(barest, outcome.bare.longest);
            layouts += outcome.layouts;
            most_layouts = std::max(most_layouts, outcome.layouts);
            shortened += outcome.dropped > 0 ? 1U : 0U;
            falls += static_cast<double>(outcome.falls);
            if (previous != nullptr) {
                ++pairs;
                shared += shared_sections(previous->sections, outcome.sections);
            }
            previous = &outcome;
        }
        if (courses == 0) {
            continue;
        }
        const auto each = [n = static_cast<double>(courses)](auto total) { return static_cast<double>(total) / n; };
        kiln::log::info("| {} | {} | {:.1f} ({:.0f} to {:.0f}) s | {:.0f} m | {:.2f} m/s | {:.1f} ({:.1f}) m/s | {:.0f}% | {:.1f} | {:.0f} ({:.0f}) m | {:.0f}% ({:.0f} m) | {:.1f} | {} | "
                        "{:.0f} ms | {:.1f} ({}) | {} | {:.1f} |",
                        difficulty, courses, each(sum.seconds), shortest, longest, each(sum.metres), sum.metres / sum.seconds, each(top_speeds),
                        sum.top_speed, 100.0 * sum.slow_seconds / sum.seconds, each(turns), each(away), furthest,
                            100.0 * each(bare), barest, each(sections),
                        pairs > 0 ? std::format("{:.0f}%", 100.0 * shared / static_cast<double>(pairs)) : "-",
                        each(generate_ms), each(layouts), most_layouts, shortened, each(falls));
    }
    return failures == 0;
}

} // namespace taw
