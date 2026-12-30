#pragma once

// A test driver for generated courses (PLAN Step 15): it rolls a real marble (Jolt, the game's push, brake and
// resistance, no window) along a course's route and says whether it reached the finish line. It proves that a course can
// be finished, not that it is fun.

#include "course_generator.hpp"

#include <glm/vec3.hpp>

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>

namespace taw {

inline constexpr float kSlowSpeed = 3.0f; // m/s: below it a course feels like crawling (PLAN 15.4)

struct DriveResult {
    bool finished = false;
    double seconds = 0.0;
    SectionKind section = SectionKind::Start; // where it first fell, or got stuck
    glm::vec3 position{0.0f};                 // there, the last it touched
    double metres = 0.0;                      // how far the marble went
    double slow_seconds = 0.0;                // the time it spent below kSlowSpeed, waits included
    float top_speed = 0.0f;                   // m/s
    std::uint32_t falls = 0;                  // how often it had to go back and try again
};

// Drives `level` along `route`, waiting for its movers and spinners and jumping where the route says; an error when the
// physics world can't be built. Where it falls or gets stuck it goes back a few seconds and drives a little differently, as a
// player does who tries until it works. Stops at the finish, at a place it can't get past, or after four minutes of course time.
[[nodiscard]] std::expected<DriveResult, std::string> drive_course(const Level& level,
                                                                    std::span<const RoutePoint> route);

// A fall or jump that skips part of a course: where the marble left the route, and the later piece it came down on.
struct Skip {
    glm::vec3 from{0.0f};
    glm::vec3 to{0.0f};
    std::uint32_t from_section = 0;
    std::uint32_t to_section = 0;
    bool checkpoint = false; // it passes a checkpoint without taking it
    float speed = 0.0f;      // m/s it set off at
    bool jumped = false;
};

// Rolls a marble at full speed off the track in every direction, from all along both routes, and jumps it at several
// speeds, at once or at the edge. Returns the first one that comes down further on than most_skipped() allows, or past a
// checkpoint it didn't take; none when nothing skips that much. Movers are left out.
[[nodiscard]] std::expected<std::optional<Skip>, std::string> find_skip(const GeneratedCourse& course);

// Generates and drives `count` courses, seeds from `first_seed` on, difficulties in turn or `only` one, both routes, on all cores.
// Checks too that each reads back from its file text unchanged and that no fall skips a section. Logs every failure and,
// per difficulty, how long, fast and varied the courses are, as table rows for docs/PERF.md; true when none failed.
[[nodiscard]] bool sweep_courses(std::uint32_t first_seed, std::uint32_t count,
                                 std::optional<std::uint8_t> only = std::nullopt);

} // namespace taw
