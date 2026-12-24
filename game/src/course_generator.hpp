#pragma once

// The course generator (PLAN Step 15): a course built from a seed, a difficulty and a length, as a Level like any level
// file's (HANDBOOK G-008). A pure function: the same recipe gives the same course on every machine. A course is a start
// pad, a chain of sections (each one move from the hand-made courses, sized by GAME_DESIGN §4's difficulty table) and a
// finish pad. The route through it comes along for the test driver (course_driver.hpp), which proves it can be finished.

#include "level.hpp"

#include <glm/vec3.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace taw {

// Bump it when a change makes the same recipe give another course.
inline constexpr std::uint32_t kGeneratorVersion = 1;

enum class CourseLength : std::uint8_t { Short, Medium, Long }; // about 50, 90 and 140 m of track

inline constexpr std::uint8_t kMaxCourseDifficulty = 5; // 1 to 5, as difficulty_name()

struct CourseRecipe {
    std::uint32_t seed = 0;
    std::uint8_t difficulty = 3;
    CourseLength length = CourseLength::Medium;
};

enum class SectionKind : std::uint8_t {
    Start,
    Rest,
    Descent,
    Climb,
    Bridge,
    Gate,
    Slalom,
    Pegs,
    Hole,
    Gap,
    Bump,
    Jog,
    Finish,
};

// A point of the way through a course, on the surface, and the speed to pass it at.
struct RoutePoint {
    glm::vec3 position{0.0f};
    float speed = 0.0f; // m/s
    SectionKind section = SectionKind::Start;
};

struct GeneratedCourse {
    Level level;
    std::vector<RoutePoint> route; // from the start to past the finish line
};

[[nodiscard]] GeneratedCourse generate_course(const CourseRecipe& recipe);

// "short", "medium" or "long", and back.
[[nodiscard]] std::string_view length_name(CourseLength length) noexcept;
[[nodiscard]] std::optional<CourseLength> parse_length(std::string_view text) noexcept;
[[nodiscard]] std::string_view section_name(SectionKind section) noexcept;

// The course's name in the game: "Random 3 · medium · 48213".
[[nodiscard]] std::string course_name(const CourseRecipe& recipe);

} // namespace taw
