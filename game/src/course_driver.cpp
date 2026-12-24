#include "course_driver.hpp"

#include "marble.hpp"

#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <format>
#include <span>
#include <thread>
#include <vector>

namespace taw {
namespace {

constexpr float kDt = 1.0f / 240.0f; // the game's tick
constexpr double kTimeLimit = 120.0;
// How hard the driver counts on braking (m/s^2): well below what the marble can do, on a descent too.
constexpr float kBraking = 2.0f;
constexpr float kSteering = 2.5f; // push per m/s of wrong velocity

glm::vec2 ground_plane(const glm::vec3& v) noexcept
{
    return {v.x, v.z};
}

// The route as the driver follows it: which leg it is on, and where to go and how fast from there.
class Follower {
public:
    explicit Follower(std::span<const RoutePoint> route) : route_{route} {}

    // The velocity to have at `position`.
    [[nodiscard]] glm::vec2 wanted(const glm::vec2& position, float speed)
    {
        // On to the next leg once this one's end is passed.
        while (leg_ + 2 < route_.size() && along(position) >= leg_length(leg_)) {
            ++leg_;
        }
        const float here = std::clamp(along(position), 0.0f, leg_length(leg_));
        // As fast as the leg allows, and slow enough to brake for every point ahead.
        float target = route_[leg_ + 1].speed;
        float distance = leg_length(leg_) - here;
        for (std::size_t i = leg_ + 1; i < route_.size(); ++i) {
            const float limit = route_[i].speed;
            target = std::min(target, std::sqrt((limit * limit) + (2.0f * kBraking * distance)));
            distance += i + 1 < route_.size() ? leg_length(i) : 0.0f;
        }
        // Steer for a point on the route a little ahead, further at speed.
        float ahead = here + 0.35f + (0.2f * speed);
        std::size_t leg = leg_;
        while (leg + 2 < route_.size() && ahead > leg_length(leg)) {
            ahead -= leg_length(leg);
            ++leg;
        }
        const glm::vec2 from = ground_plane(route_[leg].position);
        const glm::vec2 aim = from + (direction(leg) * ahead);
        const glm::vec2 way = aim - position;
        const float length = glm::length(way);
        return length > 1e-3f ? way * (target / length) : glm::vec2{0.0f};
    }

    [[nodiscard]] SectionKind section() const noexcept { return route_[leg_ + 1].section; }

private:
    [[nodiscard]] float leg_length(std::size_t leg) const
    {
        return glm::distance(ground_plane(route_[leg].position), ground_plane(route_[leg + 1].position));
    }
    [[nodiscard]] glm::vec2 direction(std::size_t leg) const
    {
        const glm::vec2 way = ground_plane(route_[leg + 1].position) - ground_plane(route_[leg].position);
        const float length = glm::length(way);
        return length > 1e-4f ? way / length : glm::vec2{0.0f, -1.0f};
    }
    [[nodiscard]] float along(const glm::vec2& position) const
    {
        return glm::dot(position - ground_plane(route_[leg_].position), direction(leg_));
    }

    std::span<const RoutePoint> route_;
    std::size_t leg_ = 0; // from point leg_ to the next
};

// One recipe's outcome: empty when the course was driven to its finish and its file reads back unchanged.
std::string check_course(const CourseRecipe& recipe, double& seconds)
{
    const GeneratedCourse course = generate_course(recipe);
    const std::string text = serialize_level(course.level, "");
    auto read = parse_level(text, "generated");
    if (!read) {
        return "its file doesn't load: " + read.error();
    }
    if (serialize_level(*read, "") != text) {
        return "its file reads back as another level";
    }
    // The course as the game plays it: read from its file.
    auto driven = drive_course({.level = std::move(*read), .route = course.route});
    if (!driven) {
        return driven.error();
    }
    seconds = driven->seconds;
    if (!driven->finished) {
        return std::format("not finished: {} at ({:.2f}, {:.2f}, {:.2f}) after {:.1f} s",
                           section_name(driven->section), driven->position.x, driven->position.y, driven->position.z,
                           driven->seconds);
    }
    return {};
}

} // namespace

std::expected<DriveResult, std::string> drive_course(const GeneratedCourse& course)
{
    const LevelGeometry geometry = build_level(course.level);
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
    glm::vec3 last = course.level.start + glm::vec3{0.0f, kMarbleRadius, 0.0f};
    auto marble = add_marble(*world, last);
    if (!marble) {
        return std::unexpected("marble: " + marble.error());
    }
    const float mass = world->mass(*marble);
    Follower follower{course.route};
    DriveResult result;
    for (std::uint64_t tick = 1; result.seconds < kTimeLimit; ++tick) {
        const std::optional<Ground> ground = ground_contact(*world, *marble);
        const glm::vec3 velocity = relative_velocity(*world, *marble, ground);
        const glm::vec2 moving = ground_plane(velocity);
        glm::vec2 input = (follower.wanted(ground_plane(last), glm::length(moving)) - moving) * kSteering;
        if (const float length = glm::length(input); length > 1.0f) {
            input /= length; // no harder than a player can push
        }
        const Push p = push(input, mass, velocity, ground.has_value());
        world->add_force(*marble, p.force);
        world->add_torque(*marble, p.torque);
        apply_rolling_resistance(*world, *marble, mass, kDt, false);
        world->step(kDt);
        const glm::vec3 position = world->position(*marble);
        result.seconds = static_cast<double>(tick) * static_cast<double>(kDt);
        result.section = follower.section();
        result.position = position;
        if (crosses_line(course.level.goal, last, position, kMarbleRadius)) {
            result.finished = true;
            break;
        }
        if (position.y < geometry.kill_height) {
            break;
        }
        last = position;
    }
    return result;
}

bool sweep_courses(std::uint32_t first_seed, std::uint32_t count)
{
    struct Outcome {
        CourseRecipe recipe;
        std::string failure;
        double seconds = 0.0;
    };
    std::vector<Outcome> outcomes(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        // Every difficulty at every length within any 15 in a row.
        outcomes[i].recipe = {.seed = first_seed + i,
                              .difficulty = static_cast<std::uint8_t>((i % kMaxCourseDifficulty) + 1),
                              .length = static_cast<CourseLength>((i / kMaxCourseDifficulty) % 3)};
    }
    std::atomic<std::size_t> next{0};
    const auto work = [&] {
        for (std::size_t i = next++; i < outcomes.size(); i = next++) {
            outcomes[i].failure = check_course(outcomes[i].recipe, outcomes[i].seconds);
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
    double total = 0.0;
    for (const Outcome& outcome : outcomes) {
        total += outcome.seconds;
        if (!outcome.failure.empty()) {
            ++failures;
            kiln::log::error("Generated course --generate {} --difficulty {} --length {}: {}", outcome.recipe.seed,
                             outcome.recipe.difficulty, length_name(outcome.recipe.length), outcome.failure);
        }
    }
    kiln::log::info("Generator sweep: {} courses, {} failed; {:.1f} s of course time on average", count, failures,
                    total / std::max(static_cast<double>(count), 1.0));
    return failures == 0;
}

} // namespace taw
