#pragma once

// The shipped courses (PLAN 10.3d), in play order: course one is always unlocked, each later course once the
// previous is finished (10.3e's saved progress). The playground and benchmark levels are not courses.
// Each course's revision lives in its level file (`revision`, PLAN 10.9), so a redesign changes only level data.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

namespace taw {

struct Course {
    std::string_view id;   // the level file's stem: also its progress key (PLAN 10.3e)
    std::string_view file; // in the levels directory next to the executable
};

inline constexpr std::array<Course, 5> kCourses{{
    {.id = "level1", .file = "level1.toml"},
    {.id = "level2", .file = "level2.toml"},
    {.id = "level3", .file = "level3.toml"},
    {.id = "level4", .file = "level4.toml"},
    {.id = "level5", .file = "level5.toml"},
}};

// The tutorial (PLAN 17.4), beside the courses and not one of them.
inline constexpr std::string_view kTutorialFile = "tutorial.toml";

// Each course's layout revision, indexed like kCourses: a best and the ghost set on another revision are dropped when
// they load (the course stays finished, so nothing relocks). None for a course whose file couldn't be read: its
// records are kept untouched, as a newer build's are, and it can't be played anyway.
using CourseRevisions = std::array<std::optional<std::uint32_t>, kCourses.size()>;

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

// Reads every course's `revision` from its level file in `levels_dir` (once, at startup: progress is checked against
// them before any course loads). A file that doesn't load leaves its course's revision empty, with one warning.
[[nodiscard]] CourseRevisions read_course_revisions(const std::filesystem::path& levels_dir);

} // namespace taw
