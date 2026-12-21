#pragma once

// The shipped courses (PLAN 10.3d), in play order: course one is always unlocked, each later course once the
// previous is finished (10.3e's saved progress). The playground and benchmark levels are not courses.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace taw {

struct Course {
    std::string_view id;   // the level file's stem: also its progress key (PLAN 10.3e)
    std::string_view file; // in the levels directory next to the executable
    // The layout's revision: bump it when a redesign makes old times incomparable, or to wipe every record (a best
    // and the ghost set on another revision are dropped when they load; the course stays finished, so nothing
    // relocks).
    std::uint32_t revision = 1;
};

inline constexpr std::array<Course, 5> kCourses{{
    // Every revision +1 on 2026-12-19: every record wiped (user decision, G-108).
    // Every revision +1 again on 2026-12-20 (PLAN 10.8a): the finish and checkpoints became lines, so old finish and
    // checkpoint times don't compare.
    {.id = "level1", .file = "level1.toml", .revision = 3},
    {.id = "level2", .file = "level2.toml", .revision = 3},
    {.id = "level3", .file = "level3.toml", .revision = 4}, // 2: the 10.1c rework (PR #109)
    {.id = "level4", .file = "level4.toml", .revision = 4}, // 2: the v3 "Full Tilt" rework (speed sections first)
    {.id = "level5", .file = "level5.toml", .revision = 4}, // 4: one-arm spinner two, 4.2 m jump gap
}};

// The index of the course with this id (a level file's stem), if any.
[[nodiscard]] constexpr std::optional<std::size_t> find_course(std::string_view id) noexcept
{
    for (std::size_t i = 0; i < kCourses.size(); ++i) {
        if (kCourses[i].id == id) {
            return i;
        }
    }
    return std::nullopt;
}

} // namespace taw
