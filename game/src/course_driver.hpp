#pragma once

// A test driver for generated courses (PLAN Step 15): it rolls a real marble (Jolt, the game's push, brake and
// resistance, no window) along a course's route and says whether it reached the finish line. It proves that a course can
// be finished, not that it is fun.

#include "course_generator.hpp"

#include <glm/vec3.hpp>

#include <cstdint>
#include <expected>
#include <span>
#include <string>

namespace taw {

struct DriveResult {
    bool finished = false;
    double seconds = 0.0;
    SectionKind section = SectionKind::Start; // where it first fell, or got stuck
    glm::vec3 position{0.0f};                 // there
};

// Drives `level` along `route`, waiting for its movers and spinners; an error when the physics world can't be built. Stops at the finish, the first fall, or after
// four minutes of course time.
[[nodiscard]] std::expected<DriveResult, std::string> drive_course(const Level& level,
                                                                    std::span<const RoutePoint> route);

// Generates and drives `count` courses, seeds from `first_seed` on, difficulties in turn, both routes, on all cores.
// Checks too that each reads back from its file text unchanged. Logs every failure and a summary; true when none failed.
[[nodiscard]] bool sweep_courses(std::uint32_t first_seed, std::uint32_t count);

} // namespace taw
